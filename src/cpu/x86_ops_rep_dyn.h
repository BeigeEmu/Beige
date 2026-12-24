/*Beige (dynarec Phase 1b): REP INS, REP OUTS and REP CMPS run their
  elements in one call, up to the cycle budget, as REP MOVS/STOS/LODS/SCAS do,
  instead of one element per call (each a block exit and a dispatch). Each
  element is the one-element handler's: the same I/O permission check, the
  same cycles, the same fault with the registers at the faulting element.
  BEIGE_REP_IO_LOOP=0 keeps one element per call (read once).*/
#include "x86_interrupt.h"

static int rep_io_loop_on = -1;

static __inline int
rep_io_loop(void)
{
    if (rep_io_loop_on < 0)
        rep_io_loop_on = (getenv("BEIGE_REP_IO_LOOP") == NULL) || (atoi(getenv("BEIGE_REP_IO_LOOP")) != 0);
    return rep_io_loop_on;
}

/*Events that end the loop with elements left, so that the dispatch loop
  takes them after the same element as when each element was a call of its
  own: an SMI, an NMI, a reset, a stopped clock, a trap, a numeric exception,
  an external interrupt with IF set, or a timer event that is due (the time
  the dispatch loop will count for the block so far, as it counts it after
  the block; an AP's turn runs no timers)*/
static __inline int
rep_loop_event(void)
{
    if (smi_line || NMI_TAKEABLE() || x86_was_reset || cpu_init || new_ne || cpu_stpclk || cpu_trap)
        return 1;
    if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending())
        return 1;
    if (!cpu_smp_current) {
        uint64_t now = cpu_state._tsc_old + (uint64_t) (int64_t) (cpu_state._cycles_old - cycles);

        if ((int64_t) (tsc - now) > 0)
            now = tsc;
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, now))
            return 1;
    }
    return 0;
}

/*What an element's I/O can change that the block depends on, as for a
  compiled IN or OUT (dynarec_io_call() in 386_dynarec_ops.c): the memory
  map (A20, shadow RAM, SMRAM), the block key's status bits, the processor
  model, a CR4.DE I/O breakpoint; ports 22h/23h and F0h-FFh always; or what
  io_op_end() answers (a reset, SMI, NMI, a stopped clock). Ends the loop,
  and the block even when the count ran out on that element.*/
static __inline int
rep_io_changed(uint32_t gen, uint16_t status, const CPU *s, int trap, uint16_t port)
{
    return (mem_map_gen != gen) || (cpu_cur_status != status) || (cpu_s != s) || (cpu_trap != trap) ||
           ((port & 0xfffe) == 0x0022) || ((port & 0xfff0) == 0x00f0) || x86_was_reset || cpu_stpclk ||
           smi_line || NMI_TAKEABLE();
}

/*The loop's state: the cycle count it stops below (one element with the
  trap flag set or the loop switched off) and what rep_io_changed() compares*/
#define REP_IO_LOOP_BEGIN()                                                                                       \
    const int      rep_on     = rep_io_loop();                                                                    \
    int            cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                               \
    const uint32_t rep_gen    = mem_map_gen;                                                                      \
    const uint16_t rep_status = cpu_cur_status;                                                                   \
    const CPU     *rep_s      = cpu_s;                                                                            \
    const int      rep_trap   = cpu_trap;                                                                         \
    if (cpu_trap || !rep_on)                                                                                      \
        cycles_end = cycles + 1

#define REP_IO_LOOP_STOP() \
    ((cycles < cycles_end) || rep_loop_event() || rep_io_changed(rep_gen, rep_status, rep_s, rep_trap, DX))

/*Elements left: restart the instruction. Otherwise go on with the block,
  unless the last element raised an SMI or changed what the block depends on*/
#define REP_IO_LOOP_END(CNT_REG)                                                                                  \
    if (CNT_REG > 0) {                                                                                            \
        CPU_BLOCK_END();                                                                                          \
        cpu_state.pc = cpu_state.oldpc;                                                                           \
        return 1;                                                                                                 \
    }                                                                                                             \
    if (cpu_state.abrt || smi_line)                                                                               \
        return 1;                                                                                                 \
    if (rep_on && rep_io_changed(rep_gen, rep_status, rep_s, rep_trap, DX)) {                                     \
        CPU_BLOCK_END();                                                                                          \
        return 1;                                                                                                 \
    }                                                                                                             \
    return 0

/* Recompiler-only state for the K5's REP CMPS loop entry. The op ends the
   block after every iteration and re-enters it, so the credit is set at
   the re-entry site and consumed by the next iteration's cost: an
   iteration that did not arrive by re-entering is the first of its
   execution and pays RCMP_K5_ENTRY; the rest pay nothing.
   Beige (Phase 1b): REP CMPS runs its elements in one call, up to the cycle
   budget, so the elements after the first in a call are not re-entries the
   timing model prices as one-instruction blocks: each pays RCMP_K5_ITER
   (the part's slope, x86_ops_rep_timing.h) and leaves the credit set for the
   next; an execution that ends clears it. One K5 per machine: not per
   processor. */
static int k5_rep_cmps_credit = 0;

static inline int
k5_rep_cmps_cost(void)
{
    int cost = RCMP_K5_ENTRY - k5_rep_cmps_credit;

    k5_rep_cmps_credit = RCMP_K5_ENTRY;
    return RCMP_K5_ITER + cost;
}

#define REP_OPS(size, CNT_REG, SRC_REG, DEST_REG)                                                                 \
    static int opREP_INSB_##size(UNUSED(uint32_t fetchdat))                                                       \
    {                                                                                                             \
        REP_IO_LOOP_BEGIN();                                                                                      \
                                                                                                                  \
        while (CNT_REG > 0) {                                                                                     \
            uint8_t temp;                                                                                         \
                                                                                                                  \
            addr64 = 0x00000000;                                                                                  \
            check_io_perm(DX, 1);                                                                                 \
                                                                                                                  \
            SEG_CHECK_WRITE(&cpu_state.seg_es);                                                                   \
            CHECK_WRITE(&cpu_state.seg_es, DEST_REG, DEST_REG);                                                   \
            high_page = 0;                                                                                        \
            do_mmut_wb(es, DEST_REG, &addr64);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            const uint32_t dr6 = cpu_dr[6];                                                                           \
            const int      tr  = cpu_trap;                                                                            \
            temp = inb(DX);                                                                                       \
            writememb_n(es, DEST_REG, addr64, temp);                                                              \
            if (cpu_state.abrt) {                                                                                 \
                /* The store faulted, so the instruction did not execute and its port                             \
                   read takes no I/O breakpoint trap (Intel 1999 vol. 3 p. 15-9). */                              \
                cpu_dr[6] = dr6;                                                                                      \
                cpu_trap  = tr;                                                                                       \
                return 1;                                                                                         \
            }                                                                                                     \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG--;                                                                                       \
            else                                                                                                  \
                DEST_REG++;                                                                                       \
            CNT_REG--;                                                                                            \
            cycles -= 15;                                                                                         \
            if (REP_IO_LOOP_STOP())                                                                               \
                break;                                                                                            \
        }                                                                                                         \
        REP_IO_LOOP_END(CNT_REG);                                                                                 \
    }                                                                                                             \
    static int opREP_INSW_##size(UNUSED(uint32_t fetchdat))                                                       \
    {                                                                                                             \
        REP_IO_LOOP_BEGIN();                                                                                      \
                                                                                                                  \
        while (CNT_REG > 0) {                                                                                     \
            uint16_t temp;                                                                                        \
                                                                                                                  \
            addr64a[0] = addr64a[1] = 0x00000000;                                                                 \
            check_io_perm(DX, 2);                                                                                 \
                                                                                                                  \
            SEG_CHECK_WRITE(&cpu_state.seg_es);                                                                   \
            CHECK_WRITE(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                             \
            high_page = 0;                                                                                        \
            do_mmut_ww(es, DEST_REG, addr64a);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            const uint32_t dr6 = cpu_dr[6];                                                                           \
            const int      tr  = cpu_trap;                                                                            \
            temp = inw(DX);                                                                                       \
            writememw_n(es, DEST_REG, addr64a, temp);                                                             \
            if (cpu_state.abrt) {                                                                                 \
                /* The store faulted, so the instruction did not execute and its port                             \
                   read takes no I/O breakpoint trap (Intel 1999 vol. 3 p. 15-9). */                              \
                cpu_dr[6] = dr6;                                                                                      \
                cpu_trap  = tr;                                                                                       \
                return 1;                                                                                         \
            }                                                                                                     \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 2;                                                                                    \
            else                                                                                                  \
                DEST_REG += 2;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= IO_STR_CYCLES(DX, 15);                                                                      \
            if (REP_IO_LOOP_STOP())                                                                               \
                break;                                                                                            \
        }                                                                                                         \
        REP_IO_LOOP_END(CNT_REG);                                                                                 \
    }                                                                                                             \
    static int opREP_INSL_##size(UNUSED(uint32_t fetchdat))                                                       \
    {                                                                                                             \
        REP_IO_LOOP_BEGIN();                                                                                      \
                                                                                                                  \
        while (CNT_REG > 0) {                                                                                     \
            uint32_t temp;                                                                                        \
                                                                                                                  \
            addr64a[0] = addr64a[1] = addr64a[2] = addr64a[3] = 0x00000000;                                       \
            check_io_perm(DX, 4);                                                                                 \
                                                                                                                  \
            SEG_CHECK_WRITE(&cpu_state.seg_es);                                                                   \
            CHECK_WRITE(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                             \
            high_page = 0;                                                                                        \
            do_mmut_wl(es, DEST_REG, addr64a);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            const uint32_t dr6 = cpu_dr[6];                                                                           \
            const int      tr  = cpu_trap;                                                                            \
            temp = inl(DX);                                                                                       \
            writememl_n(es, DEST_REG, addr64a, temp);                                                             \
            if (cpu_state.abrt) {                                                                                 \
                /* The store faulted, so the instruction did not execute and its port                             \
                   read takes no I/O breakpoint trap (Intel 1999 vol. 3 p. 15-9). */                              \
                cpu_dr[6] = dr6;                                                                                      \
                cpu_trap  = tr;                                                                                       \
                return 1;                                                                                         \
            }                                                                                                     \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 4;                                                                                    \
            else                                                                                                  \
                DEST_REG += 4;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= IO_STR_CYCLES(DX, 15);                                                                      \
            if (REP_IO_LOOP_STOP())                                                                               \
                break;                                                                                            \
        }                                                                                                         \
        REP_IO_LOOP_END(CNT_REG);                                                                                 \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_OUTSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        REP_IO_LOOP_BEGIN();                                                                                      \
                                                                                                                  \
        while (CNT_REG > 0) {                                                                                     \
            uint8_t temp;                                                                                         \
                                                                                                                  \
            addr64 = 0x00000000;                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG);                                                       \
            high_page = 0;                                                                                        \
            do_mmut_rb(cpu_state.ea_seg->base, SRC_REG, &addr64);                                                 \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            check_io_perm(DX, 1);                                                                                 \
                                                                                                                  \
            temp = readmemb_n(cpu_state.ea_seg->base, SRC_REG, addr64);                                           \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            outb(DX, temp);                                                                                       \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG--;                                                                                        \
            else                                                                                                  \
                SRC_REG++;                                                                                        \
            CNT_REG--;                                                                                            \
            cycles -= 14;                                                                                         \
            if (REP_IO_LOOP_STOP())                                                                               \
                break;                                                                                            \
        }                                                                                                         \
        REP_IO_LOOP_END(CNT_REG);                                                                                 \
    }                                                                                                             \
    static int opREP_OUTSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        REP_IO_LOOP_BEGIN();                                                                                      \
                                                                                                                  \
        while (CNT_REG > 0) {                                                                                     \
            uint16_t temp;                                                                                        \
                                                                                                                  \
            addr64a[0] = addr64a[1] = 0x00000000;                                                                 \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG + 1UL);                                                 \
            high_page = 0;                                                                                        \
            do_mmut_rw(cpu_state.ea_seg->base, SRC_REG, addr64a);                                                 \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            check_io_perm(DX, 2);                                                                                 \
                                                                                                                  \
            temp = readmemw_n(cpu_state.ea_seg->base, SRC_REG, addr64a);                                          \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            outw(DX, temp);                                                                                       \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG -= 2;                                                                                     \
            else                                                                                                  \
                SRC_REG += 2;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= IO_STR_CYCLES(DX, 14);                                                                      \
            if (REP_IO_LOOP_STOP())                                                                               \
                break;                                                                                            \
        }                                                                                                         \
        REP_IO_LOOP_END(CNT_REG);                                                                                 \
    }                                                                                                             \
    static int opREP_OUTSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        REP_IO_LOOP_BEGIN();                                                                                      \
                                                                                                                  \
        while (CNT_REG > 0) {                                                                                     \
            uint32_t temp;                                                                                        \
                                                                                                                  \
            addr64a[0] = addr64a[1] = addr64a[2] = addr64a[3] = 0x00000000;                                       \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG + 3UL);                                                 \
            high_page = 0;                                                                                        \
            do_mmut_rl(cpu_state.ea_seg->base, SRC_REG, addr64a);                                                 \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            check_io_perm(DX, 4);                                                                                 \
                                                                                                                  \
            temp = readmeml_n(cpu_state.ea_seg->base, SRC_REG, addr64a);                                          \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
            outl(DX, temp);                                                                                       \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG -= 4;                                                                                     \
            else                                                                                                  \
                SRC_REG += 4;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= IO_STR_CYCLES(DX, 14);                                                                      \
            if (REP_IO_LOOP_STOP())                                                                               \
                break;                                                                                            \
        }                                                                                                         \
        REP_IO_LOOP_END(CNT_REG);                                                                                 \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_MOVSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        addr64 = addr64_2 = 0x00000000;                                                                           \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            uint8_t temp;                                                                                         \
                                                                                                                  \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG);                                                   \
            high_page = 0;                                                                                        \
            do_mmut_rb(cpu_state.ea_seg->base, SRC_REG, &addr64);                                                 \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                                               \
            high_page = 0;                                                                                        \
            do_mmut_wb(es, DEST_REG, &addr64_2);                                                                  \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            temp = readmemb_n(cpu_state.ea_seg->base, SRC_REG, addr64);                                           \
            writememb_n(es, DEST_REG, addr64_2, temp);                                                            \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG--;                                                                                       \
                SRC_REG--;                                                                                        \
            } else {                                                                                              \
                DEST_REG++;                                                                                       \
                SRC_REG++;                                                                                        \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RMOV(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_MOVSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        addr64a[0] = addr64a[1] = 0x00000000;                                                                     \
        addr64a_2[0] = addr64a_2[1] = 0x00000000;                                                                 \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            uint16_t temp;                                                                                        \
                                                                                                                  \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG + 1UL);                                             \
            high_page = 0;                                                                                        \
            do_mmut_rw(cpu_state.ea_seg->base, SRC_REG, addr64a);                                                 \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                         \
            high_page = 0;                                                                                        \
            do_mmut_ww(es, DEST_REG, addr64a_2);                                                                  \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            temp = readmemw_n(cpu_state.ea_seg->base, SRC_REG, addr64a);                                          \
            writememw_n(es, DEST_REG, addr64a_2, temp);                                                           \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG -= 2;                                                                                    \
                SRC_REG -= 2;                                                                                     \
            } else {                                                                                              \
                DEST_REG += 2;                                                                                    \
                SRC_REG += 2;                                                                                     \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RMOV(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_MOVSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        addr64a[0] = addr64a[1] = addr64a[2] = addr64a[3] = 0x00000000;                                           \
        addr64a_2[0] = addr64a_2[1] = addr64a_2[2] = addr64a_2[3] = 0x00000000;                                   \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            uint32_t temp;                                                                                        \
                                                                                                                  \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG + 3UL);                                             \
            high_page = 0;                                                                                        \
            do_mmut_rl(cpu_state.ea_seg->base, SRC_REG, addr64a);                                                 \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                         \
            high_page = 0;                                                                                        \
            do_mmut_wl(es, DEST_REG, addr64a_2);                                                                  \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            temp = readmeml_n(cpu_state.ea_seg->base, SRC_REG, addr64a);                                          \
            writememl_n(es, DEST_REG, addr64a_2, temp);                                                           \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG -= 4;                                                                                    \
                SRC_REG -= 4;                                                                                     \
            } else {                                                                                              \
                DEST_REG += 4;                                                                                    \
                SRC_REG += 4;                                                                                     \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RMOV(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_STOSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                                               \
            writememb(es, DEST_REG, AL);                                                                          \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG--;                                                                                       \
            else                                                                                                  \
                DEST_REG++;                                                                                       \
            CNT_REG--;                                                                                            \
            cycles -= RSTS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_STOSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                         \
            writememw(es, DEST_REG, AX);                                                                          \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 2;                                                                                    \
            else                                                                                                  \
                DEST_REG += 2;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= RSTS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_STOSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
                                                                                                                  \
            SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                                               \
            CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                         \
            writememl(es, DEST_REG, EAX);                                                                         \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 4;                                                                                    \
            else                                                                                                  \
                DEST_REG += 4;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= RSTS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_LODSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG);                                                   \
            uint8_t new_AL = readmemb(cpu_state.ea_seg->base, SRC_REG);                                           \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            AL = new_AL; CLOCK_CYCLES(RDRAM(SRC_REG));                                                                                          \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG--;                                                                                        \
            else                                                                                                  \
                SRC_REG++;                                                                                        \
            CNT_REG--;                                                                                            \
            cycles -= RLDS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_LODSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG + 1UL);                                             \
            uint16_t new_AX = readmemw(cpu_state.ea_seg->base, SRC_REG);                                          \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            AX = new_AX; CLOCK_CYCLES(RDRAM(SRC_REG));                                                                                          \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG -= 2;                                                                                     \
            else                                                                                                  \
                SRC_REG += 2;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RLDS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_LODSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        while (CNT_REG > 0) {                                                                                     \
            SEG_CHECK_READ_REP(cpu_state.ea_seg);                                                                 \
            CHECK_READ_REP(cpu_state.ea_seg, SRC_REG, SRC_REG + 3UL);                                             \
            uint32_t new_EAX = readmeml(cpu_state.ea_seg->base, SRC_REG);                                         \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            EAX = new_EAX; CLOCK_CYCLES(RDRAM(SRC_REG));                                                                                        \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG)                                                                         \
                SRC_REG -= 4;                                                                                     \
            else                                                                                                  \
                SRC_REG += 4;                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RLDS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if (CNT_REG > 0) {                                                                                        \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }

#define REP_OPS_CMPS_SCAS(size, CNT_REG, SRC_REG, DEST_REG, FV)                                                   \
    static int opREP_CMPSB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int tempz;                                                                                                \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap || !rep_io_loop())                                                                           \
            cycles_end = cycles + 1; /*One element with the trap flag set*/                                       \
                                                                                                                  \
        tempz = FV;                                                                                               \
        while ((CNT_REG > 0) && (FV == tempz)) {                                                                  \
            uint8_t temp, temp2;                                                                                  \
                                                                                                                  \
            addr64 = addr64_2 = 0x00000000;                                                                       \
            SEG_CHECK_READ(&cpu_state.seg_es);                                                                    \
            CHECK_READ(&cpu_state.seg_es, DEST_REG, DEST_REG);                                                    \
            high_page = 0;                                                                                        \
            do_mmut_rb(es, DEST_REG, &addr64);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG);                                                       \
            high_page = 0;                                                                                        \
            do_mmut_rb2(cpu_state.ea_seg->base, SRC_REG, &addr64_2);                                              \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            temp = readmemb_n(es, DEST_REG, addr64);                                                              \
            is_compare = 1;                                                                                       \
            temp2 = readmemb_n2(cpu_state.ea_seg->base, SRC_REG, addr64_2);                                       \
            is_compare = 0;                                                                                       \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG--;                                                                                       \
                SRC_REG--;                                                                                        \
            } else {                                                                                              \
                DEST_REG++;                                                                                       \
                SRC_REG++;                                                                                        \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RCMP(CNT_REG);                                                                              \
            setsub8(temp2, temp);                                                                                 \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
            if ((cycles < cycles_end) || rep_loop_event())                                                        \
                break;                                                                                            \
        }                                                                                                         \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            if (is_k5)                                                                                            \
                k5_rep_cmps_credit = RCMP_K5_ENTRY;                                                               \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        if (is_k5)                                                                                                \
            k5_rep_cmps_credit = 0;                                                                               \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_CMPSW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int tempz;                                                                                                \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap || !rep_io_loop())                                                                           \
            cycles_end = cycles + 1; /*One element with the trap flag set*/                                       \
                                                                                                                  \
        tempz = FV;                                                                                               \
        while ((CNT_REG > 0) && (FV == tempz)) {                                                                  \
            uint16_t temp, temp2;                                                                                 \
                                                                                                                  \
            addr64a[0] = addr64a[1] = addr64a_2[0] = addr64a_2[1] = 0x00000000;                                   \
            SEG_CHECK_READ(&cpu_state.seg_es);                                                                    \
            CHECK_READ(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                              \
            high_page = 0;                                                                                        \
            do_mmut_rw(es, DEST_REG, addr64a);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG + 1UL);                                                 \
            high_page = 0;                                                                                        \
            do_mmut_rw2(cpu_state.ea_seg->base, SRC_REG, addr64a_2);                                              \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            temp = readmemw_n(es, DEST_REG, addr64a);                                                             \
            is_compare = 1;                                                                                       \
            temp2 = readmemw_n2(cpu_state.ea_seg->base, SRC_REG, addr64a_2);                                      \
            is_compare = 0;                                                                                       \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG -= 2;                                                                                    \
                SRC_REG -= 2;                                                                                     \
            } else {                                                                                              \
                DEST_REG += 2;                                                                                    \
                SRC_REG += 2;                                                                                     \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RCMP(CNT_REG);                                                                              \
            setsub16(temp2, temp);                                                                                \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
            if ((cycles < cycles_end) || rep_loop_event())                                                        \
                break;                                                                                            \
        }                                                                                                         \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            if (is_k5)                                                                                            \
                k5_rep_cmps_credit = RCMP_K5_ENTRY;                                                               \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        if (is_k5)                                                                                                \
            k5_rep_cmps_credit = 0;                                                                               \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_CMPSL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int tempz;                                                                                                \
        int cycles_end = cycles - ((is386 && cpu_use_dynarec) ? 1000 : 100);                                      \
        if (cpu_trap || !rep_io_loop())                                                                           \
            cycles_end = cycles + 1; /*One element with the trap flag set*/                                       \
                                                                                                                  \
        tempz = FV;                                                                                               \
        while ((CNT_REG > 0) && (FV == tempz)) {                                                                  \
            uint32_t temp, temp2;                                                                                 \
                                                                                                                  \
            addr64a[0] = addr64a[1] = addr64a[2] = addr64a[3] = 0x00000000; addr64a_2[0] = addr64a_2[1] = addr64a_2[2] = addr64a_2[3] = 0x00000000;\
            SEG_CHECK_READ(&cpu_state.seg_es);                                                                    \
            CHECK_READ(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                              \
            high_page = 0;                                                                                        \
            do_mmut_rl(es, DEST_REG, addr64a);                                                                    \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            SEG_CHECK_READ(cpu_state.ea_seg);                                                                     \
            CHECK_READ(cpu_state.ea_seg, SRC_REG, SRC_REG + 3UL);                                                 \
            high_page = 0;                                                                                        \
            do_mmut_rl2(cpu_state.ea_seg->base, SRC_REG, addr64a_2);                                              \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            temp = readmeml_n(es, DEST_REG, addr64a);                                                             \
            is_compare = 1;                                                                                       \
            temp2 = readmeml_n2(cpu_state.ea_seg->base, SRC_REG, addr64a_2);                                      \
            is_compare = 0;                                                                                       \
            if (cpu_state.abrt)                                                                                   \
                return 1;                                                                                         \
                                                                                                                  \
            if (cpu_state.flags & D_FLAG) {                                                                       \
                DEST_REG -= 4;                                                                                    \
                SRC_REG -= 4;                                                                                     \
            } else {                                                                                              \
                DEST_REG += 4;                                                                                    \
                SRC_REG += 4;                                                                                     \
            }                                                                                                     \
            CNT_REG--;                                                                                            \
            cycles -= RCMP(CNT_REG);                                                                              \
            setsub32(temp2, temp);                                                                                \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
            if ((cycles < cycles_end) || rep_loop_event())                                                        \
                break;                                                                                            \
        }                                                                                                         \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            if (is_k5)                                                                                            \
                k5_rep_cmps_credit = RCMP_K5_ENTRY;                                                               \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        if (is_k5)                                                                                                \
            k5_rep_cmps_credit = 0;                                                                               \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
                                                                                                                  \
    static int opREP_SCASB_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int tempz;                                                                                                \
        int cycles_end = cycles - 1000;                                                                           \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        tempz = FV;                                                                                               \
        while ((CNT_REG > 0) && (FV == tempz)) {                                                                  \
            SEG_CHECK_READ_REP(&cpu_state.seg_es);                                                                \
            CHECK_READ_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                                                \
            uint8_t temp = readmemb(es, DEST_REG);                                                                \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            setsub8(AL, temp);                                                                                    \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG--;                                                                                       \
            else                                                                                                  \
                DEST_REG++;                                                                                       \
            CNT_REG--;                                                                                            \
            cycles -= RSCS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_SCASW_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int tempz;                                                                                                \
        int cycles_end = cycles - 1000;                                                                           \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        tempz = FV;                                                                                               \
        while ((CNT_REG > 0) && (FV == tempz)) {                                                                  \
            SEG_CHECK_READ_REP(&cpu_state.seg_es);                                                                \
            CHECK_READ_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                                          \
            uint16_t temp = readmemw(es, DEST_REG);                                                               \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            setsub16(AX, temp);                                                                                   \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 2;                                                                                    \
            else                                                                                                  \
                DEST_REG += 2;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= RSCS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }                                                                                                             \
    static int opREP_SCASL_##size(UNUSED(uint32_t fetchdat))                                                      \
    {                                                                                                             \
        int tempz;                                                                                                \
        int cycles_end = cycles - 1000;                                                                           \
        if (cpu_trap)                                                                                                 \
            cycles_end = cycles + 1; /*Force the instruction to end after only one iteration when trap flag set*/ \
        tempz = FV;                                                                                               \
        while ((CNT_REG > 0) && (FV == tempz)) {                                                                  \
            SEG_CHECK_READ_REP(&cpu_state.seg_es);                                                                \
            CHECK_READ_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                                          \
            uint32_t temp = readmeml(es, DEST_REG);                                                               \
            if (cpu_state.abrt)                                                                                   \
                break;                                                                                            \
                                                                                                                  \
            setsub32(EAX, temp);                                                                                  \
            tempz = (ZF_SET()) ? 1 : 0;                                                                           \
            if (cpu_state.flags & D_FLAG)                                                                         \
                DEST_REG -= 4;                                                                                    \
            else                                                                                                  \
                DEST_REG += 4;                                                                                    \
            CNT_REG--;                                                                                            \
            cycles -= RSCS(CNT_REG);                                                                              \
            if ((cycles < cycles_end) || smi_line)                                                                \
                break;                                                                                            \
        }                                                                                                         \
        if ((CNT_REG > 0) && (FV == tempz)) {                                                                     \
            CPU_BLOCK_END();                                                                                      \
            cpu_state.pc = cpu_state.oldpc;                                                                       \
            return 1;                                                                                             \
        }                                                                                                         \
        return cpu_state.abrt || smi_line;                                                                        \
    }

REP_OPS(a16, CX, SI, DI)
REP_OPS(a32, ECX, ESI, EDI)
REP_OPS_CMPS_SCAS(a16_NE, CX, SI, DI, 0)
REP_OPS_CMPS_SCAS(a16_E, CX, SI, DI, 1)
REP_OPS_CMPS_SCAS(a32_NE, ECX, ESI, EDI, 0)
REP_OPS_CMPS_SCAS(a32_E, ECX, ESI, EDI, 1)

static int
opREPNE(uint32_t fetchdat)
{
    fetchdat = fastreadl(cs + cpu_state.pc);
    if (cpu_state.abrt)
        return 1;
    cpu_state.pc++;

    CLOCK_CYCLES(2);
    rep_op = fetchdat & 0xff;
    if (x86_opcodes_REPNE[(fetchdat & 0xff) | cpu_state.op32])
        return x86_opcodes_REPNE[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
    return x86_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
}
static int
opREPE(uint32_t fetchdat)
{
    fetchdat = fastreadl(cs + cpu_state.pc);
    if (cpu_state.abrt)
        return 1;
    cpu_state.pc++;

    CLOCK_CYCLES(2);
    rep_op = fetchdat & 0xff;
    if (x86_opcodes_REPE[(fetchdat & 0xff) | cpu_state.op32])
        return x86_opcodes_REPE[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
    return x86_opcodes[(fetchdat & 0xff) | cpu_state.op32](fetchdat >> 8);
}
