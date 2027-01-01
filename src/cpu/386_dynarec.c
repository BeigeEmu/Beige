#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#if defined(__APPLE__) && defined(__aarch64__)
#    include <pthread.h>
#endif
#include <wchar.h>
#include <math.h>
#ifndef INFINITY
#    define INFINITY (__builtin_inff())
#endif

#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/cpu_lock.h>
/* Beige (MTTCG phase 4): per processor, in cpu_state. */
#define cpu_smp_turn_ints cpu_state.pc_turn_ints
#define link_from         (*(codegen_link_slot_t **) &cpu_state.pc_link_from)

#include <beige/thread.h>
#include "cpu_smp.h"
#include "cpu_profile.h"
#include "cpu_fx.h"
#include "x86.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x87_sf.h"
#include "x87.h"
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/nmi.h>
#include <beige/pic.h>
#include <beige/timer.h>
#include <beige/fdd.h>
#include <beige/fdc.h>
#include <beige/machine.h>
#include <beige/plat_fallthrough.h>
#include <beige/plat_unused.h>
#include <beige/gdbstub.h>
#include <beige/automation.h>
#ifdef USE_DYNAREC
#    include "codegen.h"
#    include "codegen_backend.h"
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        include "codegen_link.h"
#    endif
#endif

#ifdef IS_DYNAREC
#    undef IS_DYNAREC
#endif

#include "386_common.h"
#include <beige/debug_cmd.h>
#include "x86_interrupt.h"

#if defined(__APPLE__) && defined(__aarch64__)
#    include <pthread.h>
#endif

#define CPU_BLOCK_END() cpu_block_end = 1


#ifdef ENABLE_386_DYNAREC_LOG
int x386_dynarec_do_log = ENABLE_386_DYNAREC_LOG;

void
x386_dynarec_log(const char *fmt, ...)
{
    va_list ap;

    if (x386_dynarec_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define x386_dynarec_log(fmt, ...)
#endif

static __inline void
fetch_ea_32_long(uint32_t rmdat)
{
    eal_r = eal_w = NULL;
    easeg         = cpu_state.ea_seg->base;
    if (cpu_rm == 4) {
        uint8_t sib = rmdat >> 8;

        switch (cpu_mod) {
            case 0:
                cpu_state.eaaddr = cpu_state.regs[sib & 7].l;
                cpu_state.pc++;
                break;
            case 1:
                cpu_state.pc++;
                cpu_state.eaaddr = ((uint32_t) (int8_t) getbyte()) + cpu_state.regs[sib & 7].l;
                break;
            case 2:
                cpu_state.eaaddr = (fastreadl(cs + cpu_state.pc + 1)) + cpu_state.regs[sib & 7].l;
                cpu_state.pc += 5;
                break;
        }
        /*SIB byte present*/
        if ((sib & 7) == 5 && !cpu_mod)
            cpu_state.eaaddr = getlong();
        else if ((sib & 6) == 4 && !cpu_state.ssegs) {
            easeg            = ss;
            cpu_state.ea_seg = &cpu_state.seg_ss;
        }
        if (((sib >> 3) & 7) != 4)
            cpu_state.eaaddr += cpu_state.regs[(sib >> 3) & 7].l << (sib >> 6);
    } else {
        cpu_state.eaaddr = cpu_state.regs[cpu_rm].l;
        if (cpu_mod) {
            if (cpu_rm == 5 && !cpu_state.ssegs) {
                easeg            = ss;
                cpu_state.ea_seg = &cpu_state.seg_ss;
            }
            if (cpu_mod == 1) {
                cpu_state.eaaddr += ((uint32_t) (int8_t) (rmdat >> 8));
                cpu_state.pc++;
            } else {
                cpu_state.eaaddr += getlong();
            }
        } else if (cpu_rm == 5) {
            cpu_state.eaaddr = getlong();
        }
    }
    /* A misaligned operand while alignment checking is on goes through the
       memory helpers, which raise #AC. */
    if (easeg != 0xFFFFFFFF && ((easeg + cpu_state.eaaddr) & 0xFFF) <= 0xFFC &&
        (!((easeg + cpu_state.eaaddr) & 3) || !CPU_AC_ARMED())) {
        uint32_t addr = easeg + cpu_state.eaaddr;
        if (readlookup2[addr >> 12] != (uintptr_t) -1)
            eal_r = (uint32_t *) (readlookup2[addr >> 12] + addr);
        if (writelookup2[addr >> 12] != (uintptr_t) -1)
            eal_w = (uint32_t *) (writelookup2[addr >> 12] + addr);
    }
}

static __inline void
fetch_ea_16_long(uint32_t rmdat)
{
    eal_r = eal_w = NULL;
    easeg         = cpu_state.ea_seg->base;
    if (!cpu_mod && cpu_rm == 6) {
        cpu_state.eaaddr = getword();
    } else {
        switch (cpu_mod) {
            case 0:
                cpu_state.eaaddr = 0;
                break;
            case 1:
                cpu_state.eaaddr = (uint16_t) (int8_t) (rmdat >> 8);
                cpu_state.pc++;
                break;
            case 2:
                cpu_state.eaaddr = getword();
                break;
        }
        cpu_state.eaaddr += MOD1_EA(cpu_rm);
        if (mod1_ss[cpu_rm] && !cpu_state.ssegs) {
            easeg            = ss;
            cpu_state.ea_seg = &cpu_state.seg_ss;
        }
        cpu_state.eaaddr &= 0xFFFF;
    }
    /* A misaligned operand while alignment checking is on goes through the
       memory helpers, which raise #AC. */
    if (easeg != 0xFFFFFFFF && ((easeg + cpu_state.eaaddr) & 0xFFF) <= 0xFFC &&
        (!((easeg + cpu_state.eaaddr) & 3) || !CPU_AC_ARMED())) {
        uint32_t addr = easeg + cpu_state.eaaddr;
        if (readlookup2[addr >> 12] != (uintptr_t) -1)
            eal_r = (uint32_t *) (readlookup2[addr >> 12] + addr);
        if (writelookup2[addr >> 12] != (uintptr_t) -1)
            eal_w = (uint32_t *) (writelookup2[addr >> 12] + addr);
    }
}

#define fetch_ea_16(rmdat)       \
    cpu_state.pc++;              \
    cpu_mod = (rmdat >> 6) & 3;  \
    cpu_reg = (rmdat >> 3) & 7;  \
    cpu_rm  = rmdat & 7;         \
    if (cpu_mod != 3) {          \
        fetch_ea_16_long(rmdat); \
        if (cpu_state.abrt)      \
            return 1;            \
    }
#define fetch_ea_32(rmdat)       \
    cpu_state.pc++;              \
    cpu_mod = (rmdat >> 6) & 3;  \
    cpu_reg = (rmdat >> 3) & 7;  \
    cpu_rm  = rmdat & 7;         \
    if (cpu_mod != 3) {          \
        fetch_ea_32_long(rmdat); \
    }                            \
    if (cpu_state.abrt)          \
    return 1

#include "x86_flags.h"

#define PREFETCH_RUN(instr_cycles, bytes, modrm, reads, reads_l, writes, writes_l, ea32)      \
    do {                                                                                      \
        if (cpu_prefetch_cycles)                                                              \
            prefetch_run_inline(instr_cycles, bytes, modrm, reads, reads_l, writes, writes_l, ea32); \
    } while (0)

#define PREFETCH_PREFIX()        \
    do {                         \
        if (cpu_prefetch_cycles) \
            prefetch_prefixes++; \
    } while (0)
#define PREFETCH_FLUSH() prefetch_flush()

#define OP_TABLE(name)   ops_##name
#if 0
#    define CLOCK_CYCLES(c)               \
        {                                 \
            if (fpu_cycles > 0) {         \
                fpu_cycles -= (c);        \
                if (fpu_cycles < 0) {     \
                    cycles += fpu_cycles; \
                }                         \
            } else {                      \
                cycles -= (c);            \
            }                             \
        }
#    define CLOCK_CYCLES_FPU(c)   cycles -= (c)
#    define CONCURRENCY_CYCLES(c) fpu_cycles = (c)
#else
#    define CLOCK_CYCLES(c)     cycles -= (c)
#    define CLOCK_CYCLES_FPU(c) cycles -= (c)
#    define CONCURRENCY_CYCLES(c)
#endif
#define CLOCK_CYCLES_ALWAYS(c) cycles -= (c)

#include "386_ops.h"

/* ES flat at the block's start, while no ES load has been compiled: its
   limit checks are left out (both recompilers) */

/* Beige: ACPI clock control (cpu.h, acpi.c).  A break event, which returns
   the processor from C2/C3 to C0, is a request on INTR whether or not IF is
   set, NMI or SMI# (ACPI 1.0 figure 4-13, p. 4-55; PIIX4 11.2.1, p. 204).  An
   interrupt it brings is then taken, or not, as from C0. */
static __inline int
cpu_break_event(void)
{
    return smi_line || NMI_TAKEABLE() || x86_external_interrupt_pending();
}

/* After an instruction or a block, and while stopped: a pending break event
   ends C2/C3 and, where it does, the throttling. */
static __inline void
cpu_clock_control_check(void)
{
    if ((cpu_stpclk || (cpu_throttle_run && cpu_throttle_break)) && cpu_break_event()) {
        cpu_stpclk = 0;
        if (cpu_throttle_break)
            cpu_throttle_run = 0;
    }
}

/* STPCLK# held: time passes to the next timer event (or the end of the
   slice) without an instruction. Also the F00F hang (cpu_bus_hung), which
   is not counted as STPCLK# time. */
static __inline void
cpu_stpclk_idle(void)
{
    int64_t idle = (int64_t) (timer_target - (uint64_t) tsc) + 1;

    if (idle > cycles)
        idle = cycles;
    if (idle < 1)
        idle = 1;

    cycles -= (int32_t) idle;
    /* Beige: time does not move in an AP's turn (cpu_smp.c) -- but for its
       own TSC with the processors at the same time (no timer runs there). */
    if (cpu_smp_ap_turn) {
        if (cpu_atomic_active)
            cpu_tsc += idle;
        return;
    }
    tsc += idle;
    if (!cpu_bus_hung)
        cpu_stpclk_cycles += idle;

    if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
        timer_process();
}

/* Throttling: for every ran cycles the processor ran, STPCLK# holds it
   (period - run) / run more, as the duty cycle has it.  The remainder is
   kept, so that short blocks are not rounded away. */
static __inline void
cpu_throttle_stall(int32_t ran)
{
    /* Beige: each processor thread keeps its own remainder, and reads the
       duty once: the chipset may end the throttling between two reads, and
       a second read of 0 was a division by zero. */
    static CPU_LOCK_TLS int64_t rem = 0;
    const int                   run    = cpu_throttle_run;
    const int                   period = cpu_throttle_period;
    int64_t                     acc;
    int32_t                     stall;

    if ((ran <= 0) || (run <= 0) || (run >= period))
        return;

    acc   = ((int64_t) ran * (period - run)) + rem;
    stall = (int32_t) (acc / run);
    rem   = acc % run;

    cycles -= stall;
    cpu_throttle_cycles += stall;
}

#ifdef USE_DYNAREC
/* Compiled blocks hold no debug-register checks. Data and I/O breakpoints can
   fire on any access, so they still disable the recompiler outright; an
   execution breakpoint only blocks the block covering it, and a block spans at
   most two pages. Out of line, as it only runs with a breakpoint armed. */
static __attribute__((noinline)) int
dr_blocks_cache(void)
{
    uint32_t page = (cs + cpu_state.pc) >> 12;

    for (uint8_t i = 0; i < 4; i++) {
        /* Neither Ln nor Gn set - slot is disabled. */
        if (!((cpu_dr[7] >> (i << 1)) & 0x03))
            continue;

        /* RW 00 is execution; DR0-3 and cs + pc are both linear. */
        if ((cpu_dr[7] >> (16 + (i << 2))) & 0x03)
            return 1;

        if (((cpu_dr[i] >> 12) == page) || ((cpu_dr[i] >> 12) == (page + 1)))
            return 1;
    }

    return 0;
}

/* dbg is a constant in the dispatch loop (exec386_dynarec_common()), so that
   with the option off the per-block test is not compiled in. With alignment
   checking on, code is interpreted: generated code does misaligned accesses
   inline, without the #AC check the memory helpers make. */
#define CACHE_ON_DBG(dbg) (!(cr0 & (1 << 30)) && !CPU_AC_ARMED() && !(cpu_state.flags & T_FLAG) && !((dbg) && cpu_dr_armed && dr_blocks_cache()))
#define CACHE_ON()        CACHE_ON_DBG(cpu_debug_regs_486)

#    ifndef CPU_FX /* the CPU_FX copy shares the data (cpu_fx.c) */
int32_t         cycles_main = 0;
#    endif
/* Beige: interrupts an AP took in its turn (cpu_smp_turn_done). */
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
/* The block link routine does the loop-top stores itself. */
#    else
#    endif
#    ifndef CPU_FX
static int dynarec_executing; /* the emulation thread is in exec386_dynarec() */
#    endif

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
/* Slot pair returned by the last compiled block, while the loop has run
   nothing else since; NULL otherwise. */
#    endif


int
codegen_mmx_enter(void)
{
    MMX_ENTER();
    return 0;
}

int
codegen_femms(void)
{
    if (!cpu_has_feature(CPU_FEATURE_MMX)) {
        x86illegal();
        return 1;
    }
    /* As MMX_ENTER: CR0.EM makes it invalid, CR0.TS only unavailable */
    if (cr0 & 0x4) {
        x86illegal();
        return 1;
    }
    if (cr0 & 0x8) {
        x86_int(7);
        return 1;
    }
    if (fpu_softfloat) {
        FPU_check_pending_exceptions();
    } else if (x87_legacy_pending())
        return 1;

    x87_emms();
    return 0;
}

/* The interpreter's MMX_ENTER, for both recompilers: CR0.EM makes an MMX
   instruction invalid, CR0.TS only unavailable. */
void
codegen_mmx_unavailable(void)
{
    x86_int((cr0 & 0x4) ? 6 : 7);
}

int
codegen_fp_enter(void)
{
    FP_ENTER();
    return 0;
}

/* A waiting legacy x87 instruction, compiled: the pending exception the
   interpreter takes before it (x87_legacy_pending_entry). Called only with
   ES set (codegen_fp_pending_check). */
int
codegen_fp_pending(void)
{
    return x87_legacy_pending_entry();
}

/* x87_dyn_fdiv with an extended-denormal register operand (TAG_DENORMAL):
   the divide as the softfloat core's FDIV handlers do it (sf_FDIV_st0_stj,
   sf_FDIV_sti_st0, sf_FDIV/sf_FDIVR of the sf_FPU forms), on the legacy
   registers as x87_denormal_sf hands them over, so a compiled FDIV and an
   interpreted one agree. The memory operand is the double the block loaded,
   from a single (kind 1), a double (2) or an integer (0). A single that
   reads as a NaN is read again, from the address the block read it at: the
   double has a signaling NaN quiet already, and its invalid operation would
   be lost. An empty register operand is left to x87_legacy_divide's stack
   fault. */
static int
x87_dyn_fdiv_denormal(uint32_t imm)
{
    const int                 dest = imm & 7;
    const int                 n    = (imm >> 3) & 7;
    const int                 q    = (imm >> 6) & 7;
    const int                 kind = (imm >> 11) & 3;
    const double              m    = cpu_state.x87_operand;
    extFloat80_t              a;
    extFloat80_t              b;
    extFloat80_t              result;
    struct softfloat_status_t status;
    int                       is_nan = 0;
    int                       ret;

    x87_legacy_to_sf();
    clear_C1();
    status = i387cw_to_softfloat_status_word(i387_get_control_word());
    if (imm & 0x600) {
        /* The register operand is ST(0) */
        const extFloat80_t r = FPU_read_regi(0);
        extFloat80_t       mem = r;
        float32            m32;
        float64            m64;
        float              f;

        if (kind == 1) {
            if (isnan(m)) {
                /* The segment register's number from bit 14 (ES CS SS DS
                   FS GS); the block has just read these four bytes, so
                   this cannot fault, and has paid for them */
                x86seg *const segs[6] = { &cpu_state.seg_es, &cpu_state.seg_cs, &cpu_state.seg_ss,
                                          &cpu_state.seg_ds, &cpu_state.seg_fs, &cpu_state.seg_gs };
                const uint32_t base    = segs[((imm >> 14) & 7) % 6]->base;
                const int      cycs    = cycles;

                m32    = readmeml(base, cpu_state.eaaddr);
                cycles = cycs;
            } else {
                f = (float) m;
                memcpy(&m32, &f, sizeof(m32));
            }
            is_nan = FPU_handle_NaN32(r, m32, &result, &status);
            if (!is_nan)
                mem = f32_to_extF80(m32, &status);
        } else if (kind == 2) {
            memcpy(&m64, &m, sizeof(m64));
            is_nan = FPU_handle_NaN64(r, m64, &result, &status);
            if (!is_nan)
                mem = f64_to_extF80(m64, &status);
        } else
            mem = i32_to_extF80((int32_t) m);
        a = (imm & 0x200) ? mem : r;
        b = (imm & 0x400) ? mem : r;
    } else {
        a = FPU_read_regi(n);
        b = FPU_read_regi(q);
    }
    if (!is_nan)
        result = extF80_div(a, b, &status);
    ret = FPU_exception(0, status.softfloat_exceptionFlags, 0) ? 1 : 0;
    if (!ret)
        FPU_save_regi(result, dest);
    x87_sf_to_legacy();
    return ret;
}

/* The compiled FDIV family of the legacy FPU (codegen_ops_fpu_arith.c):
   the quotient as the interpreter forms it, x87_legacy_divide's exceptions
   and all, then rounded to the precision control and tagged. imm: bits 0-2
   the destination, 3-5 the numerator, 6-8 the denominator (ST indices);
   bit 9: the numerator is the memory operand (cpu_state.x87_operand), bit
   10: the denominator is; bits 11-12: the memory operand was a single (1)
   or a double (2), for its denormal check; bits 14-16: a single's segment
   register (x87_dyn_fdiv_denormal). Answers 1 on an unmasked
   exception that suppresses the result, which leaves the destination, its
   tag and TOP alone: the block ends there, its PC past the instruction. An
   unmasked precision exception alone stores and tags the rounded result
   and answers 0 with ES set; the block goes on, and its next waiting
   instruction checks for the pending exception. */
int
x87_dyn_fdiv(uint32_t imm)
{
    const int dest = imm & 7;
    const int n    = (imm >> 3) & 7;
    const int q    = (imm >> 6) & 7;
    const int kind = (imm >> 11) & 3;
    double   *dst  = &cpu_state.ST[(cpu_state.TOP + dest) & 7];
    double    num  = (imm & 0x200) ? cpu_state.x87_operand : cpu_state.ST[(cpu_state.TOP + n) & 7];
    double    den  = (imm & 0x400) ? cpu_state.x87_operand : cpu_state.ST[(cpu_state.TOP + q) & 7];
    int       flags;

    /* An extended-denormal register operand (TAG_DENORMAL, which an empty
       register never has): the divide as the softfloat core's FDIV does it
       (sf_FDIV*, x87_denormal_sf), on the operand's own value */
    if (((!(imm & 0x200) && X87_ST_DENORMAL(n)) || (!(imm & 0x400) && X87_ST_DENORMAL(q))) &&
        !((!(imm & 0x200) && X87_ST_EMPTY(n)) || (!(imm & 0x400) && X87_ST_EMPTY(q))))
        return x87_dyn_fdiv_denormal(imm);

    if (imm & 0x600) {
        const double m        = cpu_state.x87_operand;
        const int    denormal = (kind != 0) && (m != 0.0) && (fabs(m) < ((kind == 1) ? 0x1p-126 : 0x1p-1022));

        flags = X87_ST_EMPTY(0) | (denormal << 1);
    } else
        flags = X87_ST_EMPTY(n) || X87_ST_EMPTY(q);

    if (x87_legacy_divide(dst, num, den, flags))
        return 1;
    if (!(cpu_state.npxc & 0x300))
        *dst = x87_round_pc24(*dst); /* Beige: as FP_ROUND_PC */
    cpu_state.tag[(cpu_state.TOP + dest) & 7] = TAG_VALID;
    return 0;
}

/* The compiled FTST of the legacy FPU found ST(0) unordered (a NaN): the
   invalid operation the interpreter raises with it ("#IA ... operand is a
   NaN", SDM 1999, FTST), ES with it when unmasked */
int
x87_dyn_ftst_nan(UNUSED(uint32_t imm))
{
    cpu_state.npxs |= FPU_SW_Invalid;
    if (!(cpu_state.npxc & FPU_SW_Invalid)) {
        const int was_es = cpu_state.npxs & FPU_SW_Summary;

        cpu_state.npxs |= 0x8080;
        x87_ferr_raised(was_es, FPU_SW_Invalid, x87_op);
    }
    return 0;
}

void
update_tsc(void)
{
    int      cycdiff;
    uint64_t delta;

    /* Beige: time does not move in an AP's turn (cpu_smp.c) -- but for its
       own TSC, which its cycles move on (no timer runs there: they are the
       BSP's), in turns as with the processors at the same time: without
       block links (Force interpretation, BEIGE_NO_LINK_SMP) nothing else moves it, and
       the AP read the same TSC for a whole turn. */
    if (cpu_smp_ap_turn) {
        cycdiff = cpu_state._cycles_old - cycles;
        delta   = cpu_tsc - cpu_state._tsc_old;
        if (delta > 0)
            cycdiff -= delta;
        if (cycdiff > 0)
            cpu_tsc += cycdiff;
        return;
    }

    cycdiff = cpu_state._cycles_old - cycles;

    delta = cpu_tsc - cpu_state._tsc_old;
    if (delta > 0) {
        /* TSC has changed, this means interim timer processing has happened,
           see how much we still need to add. */
        cycdiff -= delta;
    }

    if (cycdiff > 0)
        tsc += cycdiff;

    if (cycdiff > 0) {
        /* Beige: RDTSC and device reads come here from a processor's turn,
           which runs without the big lock (cpu_lock.h). */
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc)) {
            bql_lock();
            timer_process();
            bql_unlock();
        }
    }
}

/* Beige (MTTCG phase 4b): a LOCK'd instruction, or XCHG with memory, while
   processors run at the same time: its operand goes through a copy put
   back with a host compare-and-swap (mem_atomic_begin/end(), mem.c). The
   registers, flags, EIP and the rest of the state before the
   _smbase field are kept, and put back if the swap finds another
   processor's store came between, before the instruction runs again; a
   case the copy cannot take runs plainly. */
#    ifndef CPU_FX
cpu_atomic_count_t cpu_atomic_count[CPU_SMP_MAX];
#    endif

int
cpu_atomic_run(int (*op)(uint32_t), uint32_t fetchdat)
{
    uint8_t snap[offsetof(cpu_state_t, _smbase)];
    int     ret;

    memcpy(snap, &cpu_state, sizeof(snap));
    /* A LOCK'd instruction is a full barrier on x86: on an arm64 host the
       swap's own acquire and release do not keep a later load from passing
       its store (mem_tso.h) */
    mem_tso_fence();
    for (int tries = 0;; tries++) {
        int r;

        mem_atomic_begin();
        ret = op(fetchdat);
        r   = mem_atomic_end();
        if (r == 0) {
            mem_tso_fence();
            cpu_atomic_count[cpu_state.pc_index].runs++;
            return ret;
        }
        {
            /* what other processors set meanwhile stays */
            const uint8_t keep_smi = cpu_state._smi_line;
            const int     keep_smm = cpu_state._in_smm;

            memcpy(&cpu_state, snap, sizeof(snap));
            cpu_state._smi_line = keep_smi;
            cpu_state._in_smm   = keep_smm;
        }
        if ((r == 2) || (tries >= 1000)) {
            /* with the other processors out of guest code meanwhile */
            const int excl = cpu_exclusive_begin();

            cpu_atomic_count[cpu_state.pc_index].plain++;
            ret = op(fetchdat);
            mem_tso_fence();
            cpu_exclusive_end(excl);
            return ret;
        }
        cpu_atomic_count[cpu_state.pc_index].retries++;
    }
}

/* The compiled code's hand-over of such an instruction: the handler is the
   one the compiler registered, its index stored in cpu_state just before.
   One table for both copies of the CPU core (cpu_fx.c). */
#    ifdef CPU_FX
extern int (*cpu_atomic_ops[])(uint32_t);
#    else
int (*cpu_atomic_ops[512])(uint32_t);
static int cpu_atomic_nops;

int
cpu_atomic_op_index(int (*op)(uint32_t))
{
    for (int i = 0; i < cpu_atomic_nops; i++) {
        if (cpu_atomic_ops[i] == op)
            return i;
    }
    if (cpu_atomic_nops >= (int) (sizeof(cpu_atomic_ops) / sizeof(cpu_atomic_ops[0])))
        return -1;
    __atomic_store_n(&cpu_atomic_ops[cpu_atomic_nops], op, __ATOMIC_RELEASE);
    return cpu_atomic_nops++;
}
#    endif

int
cpu_atomic_call(uint32_t fetchdat)
{
    return cpu_atomic_run(__atomic_load_n(&cpu_atomic_ops[cpu_state.pc_atomic_op], __ATOMIC_ACQUIRE), fetchdat);
}

/* The TSC is about to be set to new_tsc (WRMSR), after update_tsc(). The
   block-start value moves by the same step, so that tsc - tsc_old stays the
   cycles already counted and the rest of the block's cycles are added to the
   new count, whichever way it moved. */
void
update_tsc_write(uint64_t new_tsc)
{
    cpu_state._tsc_old += new_tsc - cpu_tsc;
}

/* dbg is a constant, cpu_debug_regs_486 as the block starts: each caller below
   gets a copy of the loop, and with the option off the debug register
   handling is not compiled in at all. */
__attribute__((always_inline)) static inline void
exec386_dynarec_int_common(const int dbg)
{
    /* Beige (MTTCG): the instruction's bytes are this processor's own. Without
       a local, fetchdat is x86.h's machine-wide rmdat, and with processors at
       the same time one decoded its instruction with the other's ModR/M. */
    uint32_t fetchdat;

    cpu_block_end = 0;
    x86_was_reset = 0;

    if (cpu_trap == 2) {
        /* Handle the T bit in the new TSS first. */
        CPU_BLOCK_END();
        goto block_ended;
    }

    while (!cpu_block_end) {
        oldcs  = CS;
        oldcpl = CPL;
        cpu_state.oldpc = cpu_state.pc;
        cpu_state.op32  = use32;

        cpu_state.ea_seg = &cpu_state.seg_ds;
        cpu_state.ssegs  = 0;

        /* Breakpoint fault has priority over other faults. x86gen() delivers
           #DB right away, so fold any still-pending trap into the same DR6
           image and clear it, otherwise the epilogue raises a second #DB. A
           pending BS is always stale here - trap's TF bit is only set further
           down, once an instruction is about to retire - so it is dropped. */
        if (dbg && cpu_dr_armed && (cpu_state.abrt == 0) && is386 && cpu_386_check_instruction_fault()) {
            if (cpu_trap & 2)
                cpu_dr[6] |= 0x8000;
            if (cpu_trap & 16)
                cpu_dr[6] |= 0x2000;
            cpu_trap = 0;
            /* As the 80386 manual has it, RF is set in the EFLAGS image
               x86gen() pushes, so the handler's IRET resumes the instruction
               instead of faulting on it again. On P6-class CPUs and later the
               image has RF as it is (clear) and the handler sets it, measured
               on AMD and Intel alike. Delivery leaves RF clear either way. */
            if (!is_p6)
                cpu_state.eflags |= RF_FLAG;
            x86gen();
            cpu_state.eflags &= ~RF_FLAG;
            /* No instructions executed at this point. */
            break;
        }

        if (debug_cmd_bp_count)
            debug_cmd_bp_check(cs + cpu_state.pc);
        fetchdat = fastreadl_fetch(cs + cpu_state.pc);
#    ifdef ENABLE_386_DYNAREC_LOG
        if (in_smm)
            x386_dynarec_log("[%04X:%08X] fetchdat = %08X\n", CS, cpu_state.pc, fetchdat);
#    endif

        if (!cpu_state.abrt) {
            /* Temp variables for FPU exception reporting. */
            cpu_state.temp_CS = CS;
            cpu_state.temp_cs = cs;
            cpu_state.temp_pc = cpu_state.pc;

            cpu_opcode = fetchdat & 0xFF;
            fetchdat >>= 8;

            if (dbg)
                cpu_trap = (cpu_trap & ~1) | (!!(cpu_state.flags & T_FLAG));
            else
                cpu_trap = cpu_state.flags & T_FLAG;

            cpu_state.pc++;
            if (dbg)
                cpu_state.eflags &= ~(RF_FLAG);
            CPU_DISPATCH(x86_opcodes[(cpu_opcode | cpu_state.op32) & 0x3ff], cpu_opcode, fetchdat);
        }

        if (cpu_flush_pending == 1)
            cpu_flush_pending++;
        else if (cpu_flush_pending == 2) {
            cpu_flush_pending = 0;
            flushmmucache_pc();
            CPU_BLOCK_END();
        }

        if (dbg && !cpu_state.abrt) {
            if (!rf_flag_no_clear) {
                cpu_state.eflags &= ~RF_FLAG;
            }

            rf_flag_no_clear = 0;
        }

        if (((cs + cpu_state.pc) >> 12) != pccache)
            CPU_BLOCK_END();

        if (cpu_end_block_after_ins) {
            cpu_end_block_after_ins--;
            if (!cpu_end_block_after_ins)
                CPU_BLOCK_END();
        }

        if (cpu_init)
            CPU_BLOCK_END();

        if (cpu_state.abrt)
            CPU_BLOCK_END();
        if (smi_line)
            CPU_BLOCK_END();
        else if (new_ne)
            CPU_BLOCK_END();
        else if (cpu_trap)
            CPU_BLOCK_END();
        else if (NMI_TAKEABLE())
            CPU_BLOCK_END();
        else if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins)
            CPU_BLOCK_END();
        /* Beige: a P_LVL2/P_LVL3 read stopped the processor. */
        if (cpu_stpclk)
            CPU_BLOCK_END();
    }

block_ended:
    if (!cpu_state.abrt && !new_ne && cpu_trap) {
        if (cpu_trap & 2) cpu_dr[6] |= 0x8000;
        if (cpu_trap & 1) cpu_dr[6] |= 0x4000;
        if (cpu_trap & 16) cpu_dr[6] |= 0x2000;

        cpu_trap = 0;
        oldcs = CS;
        cpu_state.oldpc = cpu_state.pc;
        x86_int(1);
    }

    cpu_end_block_after_ins = 0;
}

/* The copy with the debug register handling is kept out of line, so that the
   dispatch loop in exec386_dynarec() is laid out as it would be without it. */
static __attribute__((noinline)) void
exec386_dynarec_int_dbg(void)
{
    exec386_dynarec_int_common(1);
}

static __inline void
exec386_dynarec_int(void)
{
    if (UNLIKELY(cpu_debug_regs_486))
        exec386_dynarec_int_dbg();
    else
        exec386_dynarec_int_common(0);
}

/* Beige (MTTCG phase 4b): with processors at the same time an interpreted
   stretch runs inside the processor's mark, as a block does, so whoever
   keeps the others out of guest code (the code lock, a locked instruction
   run alone: cpu_exclusive_begin()) waits for it too. */
static void
exec386_dynarec_int_marked(void)
{
    if (UNLIKELY(cpu_atomic_active)) {
        int *const mark = &codegen_in_block[cpu_state.pc_index].v;

        for (;;) {
            __atomic_store_n(mark, 1, __ATOMIC_SEQ_CST);
            if (!__atomic_load_n(&codegen_mutating, __ATOMIC_SEQ_CST))
                break;
            __atomic_store_n(mark, 0, __ATOMIC_RELEASE);
            while (__atomic_load_n(&codegen_mutating, __ATOMIC_ACQUIRE)) {
#    if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#    elif defined(__aarch64__) || defined(_M_ARM64)
                __asm__ volatile("yield");
#    endif
            }
        }
        /* A holder waited for may have made a block on a page this
           processor's tables still write directly (exec386_dynarec_dyn()). */
        mem_tlb_check_stale();
        exec386_dynarec_int();
        __atomic_store_n(mark, 0, __ATOMIC_RELEASE);
    } else
        exec386_dynarec_int();
}

/* dbg is the dispatch loop's constant: with the option on, the mark and
   compile passes clear RF before each instruction and after it unless the
   op keeps it (rf_flag_no_clear), as the interpreted loop does; compiled
   code clears it after the first opcode fetch (codegen_generate_call()). */
#if defined(__linux__) && !defined(__clang__)
static inline void __attribute__((optimize("O2")))
#else
/* Inlined into the dispatch loop, which now comes in two copies. */
__attribute__((always_inline)) static inline void
#endif
exec386_dynarec_dyn(const int dbg)
{
    uint32_t fetchdat; /* this processor's own: see exec386_dynarec_int_common() */
    uint32_t start_pc  = 0;
    uint32_t phys_addr = get_phys(cs + cpu_state.pc);
    int      hash;
    codeblock_t *block;
    int valid_block = 0;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /* Only a path that ends in compiled code sets it again. */
    codegen_link_slot_t *from = link_from;

    link_from = NULL;
#    endif

    /* Code in device memory (a BIOS copying a routine into video memory) is
       fetched through the device's read handlers, and nothing tracks writes
       there, so it is interpreted every time rather than kept in a block. */
    if (!cpu_state.abrt && (_mem_exec[phys_addr >> MEM_GRANULARITY_BITS] == NULL)) {
        JSTAT(JSTAT_DEVICE_INT);
        exec386_dynarec_int_marked();
        return;
    }
    cpu_fetch_device = 0;

    /* Refresh before the lookup AND before a fresh compile: the old
       dynarec skips the lookup on an empty hash slot, and the new block
       still takes its key from cpu_cur_status. Stored only when the bits
       differ from npxc's PC and RC fields. ES flatness needs no refresh:
       every write to the ES base or limits sets NOTFLATES as it loads. */
    uint16_t fpu_status = ((cpu_state.npxc & 0x300) ? 0 : CPU_STATUS_FPU_PC24) | ((cpu_state.npxc & 0xc00) ? CPU_STATUS_FPU_RC_NZ : 0) |
                          (((cpu_sse.mxcsr & 0x1f80) != 0x1f80) ? CPU_STATUS_SSE_UNMASKED : 0); /*Beige: SSE's class too*/
    if ((cpu_cur_status & (CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ | CPU_STATUS_SSE_UNMASKED)) != fpu_status)
        cpu_cur_status = (cpu_cur_status & ~(CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ | CPU_STATUS_SSE_UNMASKED)) | fpu_status;

    /* Beige (MTTCG phase 4b): with processors at the same time, a block
       that is compiled and clean is found and run without the code lock,
       inside this processor's codegen_in_block[] mark: whoever takes the lock
       keeps such lookups out (codegen_mutating) and waits for the ones under
       way (cpu_lock.c), so nothing read here changes meanwhile. A holder
       met is waited for a while rather than queued behind: its work is
       short, and joining it would stop this processor's lookups too.
       Anything else takes the lock below. Block linking is off in this
       mode. */
    if (UNLIKELY(cpu_atomic_active) && !cpu_state.abrt) {
        int *const mark = &codegen_in_block[cpu_state.pc_index].v;

        for (int tries = 0; tries < 4; tries++) {
            __atomic_store_n(mark, 1, __ATOMIC_SEQ_CST);
            if (__atomic_load_n(&codegen_mutating, __ATOMIC_SEQ_CST)) {
                int spins = 0;

                __atomic_store_n(mark, 0, __ATOMIC_RELEASE);
                while (__atomic_load_n(&codegen_mutating, __ATOMIC_ACQUIRE) && (++spins < 4000)) {
#    if defined(__x86_64__) || defined(__i386__)
                    __builtin_ia32_pause();
#    elif defined(__aarch64__) || defined(_M_ARM64)
                    __asm__ volatile("yield");
#    endif
                }
                continue;
            }
            /* The dispatch loop looked at this before the mark was set. A
               holder of the code lock since then, waited for above or not
               met at all, may have put the first block on a page that this
               processor's tables still write directly, and such a write
               would leave the block as it was. From here on a holder waits
               for the mark, so looking again now misses none. The address
               is looked up again too, in the emptied tables. */
            if (UNLIKELY(mem_tlb_is_stale())) {
                __atomic_store_n(mark, 0, __ATOMIC_RELEASE);
                mem_tlb_check_stale();
                phys_addr = get_phys(cs + cpu_state.pc);
                if (cpu_state.abrt || (_mem_exec[phys_addr >> MEM_GRANULARITY_BITS] == NULL))
                    break;
                continue;
            }
            hash  = BLOCK_HASH(phys_addr, cpu_cur_status);
            block = &codeblock[codeblock_hash[hash]];
            if (!((block->pc == cs + cpu_state.pc) && (block->_cs == cs) && (block->phys == phys_addr) &&
                  !((block->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) && ((block->status & cpu_cur_status & CPU_STATUS_MASK) == (cpu_cur_status & CPU_STATUS_MASK)))) {
                const page_t *page        = &pages[phys_addr >> 12];
                const uint64_t mask       = (uint64_t) 1 << ((phys_addr >> PAGE_MASK_SHIFT) & PAGE_MASK_MASK);
                const int      byte_off   = (phys_addr >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;
                const uint64_t byte_mask  = 1ULL << (phys_addr & PAGE_BYTE_MASK_MASK);
                codeblock_t   *new_block  = NULL;

                if ((page->code_present_mask & mask) || ((page->mem != page_ff) && (page->byte_code_present_mask[byte_off] & byte_mask)))
                    new_block = codeblock_tree_find(phys_addr, cs, cs + cpu_state.pc);
                if (!new_block || !((new_block->pc == cs + cpu_state.pc) && (new_block->_cs == cs) && (new_block->phys == phys_addr)))
                    break;
                block                = new_block;
                codeblock_hash[hash] = get_block_nr(block);
                JSTAT(JSTAT_LOOKUP_TREE);
            }
            if (((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) != CODEBLOCK_WAS_RECOMPILED) ||
                (block->page_mask & *block->dirty_mask) ||
                ((block->flags & CODEBLOCK_STATIC_TOP) && (block->TOP != (cpu_state.TOP & 7))))
                break;
            if (block->page_mask2) {
                const uint32_t phys_addr_2 = get_phys_noabrt(block->pc + ((block->flags & CODEBLOCK_BYTE_MASK) ? 0x40 : 0x400));

                if (((block->phys_2 ^ phys_addr_2) & ~0xfff) || (block->page_mask2 & *block->dirty_mask2)) {
                    break;
                }
            }
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
            /* The block left by an empty link slot, or one whose target is
               this cs:pc but another block: patched under the lock. A slot
               that leads elsewhere (an exit with several targets: a
               return, an indirect jump) is left as it is -- the link
               routine's sets, which keep several, are not used in this
               mode -- and so is one that already leads here (it missed
               for another reason: time up, an interrupt). */
            if ((from != NULL) && ((from->entry == NULL) ||
                                   ((from->exit_pc == cpu_state.pc) && (from->exit_cs == cs) && (from->block != block))))
                break;
#    endif
            {
                void (*fast_code)(void *) = (void (*)(void *)) & block->data[BLOCK_START];

                /* written only when they change: both processors run the
                   same blocks, and a store would bounce the line between them */
                if (!block->used)
                    block->used = 1;
                if (block->runs_left)
                    block->runs_left >>= 1;
                /* Stored only when set: the link routine reads it as part
                   of a quadword, which a fresh 32-bit store would stall. */
                if (x86_was_reset)
                    x86_was_reset = 0;
                JSTAT(JSTAT_C_ENTRY);
                JSTAT_ADD(JSTAT_C_INS, block->ins);
                inrecomp      = 1;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                /* A link the block left by is patched at the next lookup,
                   under the lock; a processor in a chain of linked blocks
                   keeps its mark the whole way, so no holder of the lock
                   changes any of them meanwhile. */
#        ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
                cpu_state.link_short = 0;
#        endif
                if (codegen_block_link)
                    link_from = ((codegen_link_slot_t * (*) (void *) ) fast_code)((uint8_t *) &cpu_state + 128);
                else
#    endif
                    fast_code((uint8_t *) &cpu_state + 128);
                inrecomp = 0;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                if (UNLIKELY(codegen_jit_stats))
                    codegen_jit_stats_after_block(codegen_block_link ? (void *) link_from : NULL);
#    endif
                __atomic_store_n(mark, 0, __ATOMIC_RELEASE);
                if (x86_was_reset) {
                    codegen_lock();
                    bql_lock();
                    x86_reset_deferred();
                    bql_unlock();
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                    link_from = NULL;
#    endif
                    codegen_reset();
                    codegen_unlock();
                }
                if (dbg && !cpu_state.abrt)
                    rf_flag_no_clear = 0;
                return;
            }
        }
        __atomic_store_n(mark, 0, __ATOMIC_RELEASE);
    }

    /* Beige: the lookup, the checks and a compile are made under the code
       lock (cpu_lock.h), let go only while the block runs. */
    codegen_lock();

    /* As above: the lock may have been waited for. */
    if (UNLIKELY(cpu_atomic_active) && !cpu_state.abrt) {
        if (UNLIKELY(mem_tlb_is_stale())) {
            mem_tlb_check_stale();
            phys_addr = get_phys(cs + cpu_state.pc);
        }
        if (!cpu_state.abrt && UNLIKELY(_mem_exec[phys_addr >> MEM_GRANULARITY_BITS] == NULL)) {
            codegen_unlock();
            JSTAT(JSTAT_DEVICE_INT);
            exec386_dynarec_int_marked();
            return;
        }
    }

    hash  = BLOCK_HASH(phys_addr, cpu_cur_status);
    block = &codeblock[codeblock_hash[hash]];

    if (!cpu_state.abrt)
    {
        page_t *page = &pages[phys_addr >> 12];

        /* Block must match current CS, PC, code segment size,
           and physical address. The physical address check will
           also catch any page faults at this stage */
        valid_block = (block->pc == cs + cpu_state.pc) && (block->_cs == cs) && (block->phys == phys_addr) && !((block->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) && ((block->status & cpu_cur_status & CPU_STATUS_MASK) == (cpu_cur_status & CPU_STATUS_MASK));
        if (!valid_block) {
            /* Walk page tree to see if we find the correct block. Whatever
               the page's code-present bits say: a flush clears them over the
               blocks it puts on the dirty list, which stay in the tree, and
               the hash finds such a block whenever no other one took its
               slot. */
            codeblock_t *new_block = codeblock_tree_find(phys_addr, cs, cs + cpu_state.pc);
            if (new_block) {
                valid_block = (new_block->pc == cs + cpu_state.pc) && (new_block->_cs == cs) && (new_block->phys == phys_addr) && !((new_block->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) && ((new_block->status & cpu_cur_status & CPU_STATUS_MASK) == (cpu_cur_status & CPU_STATUS_MASK));
                if (valid_block) {
                    block = new_block;
                    codeblock_hash[hash] = get_block_nr(block);
                    JSTAT(JSTAT_LOOKUP_TREE);
                }
            }
        }

        /* This block keeps getting its freshly-compiled code rewritten
           before it has run often enough to pay for compiling it (see
           invalidate_block()/codeblock_t::smc_strikes): compiling it again
           would just pay the same cost for nothing again, so interpret it
           instead until the cooldown lapses. The usual interpreter stopping
           conditions apply. Do not use cpu_end_block_after_ins as a length
           limit: it also inhibits pending maskable IRQs. */
        if (valid_block && (block->smc_cooldown_until > tsc) &&
            (((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) != CODEBLOCK_WAS_RECOMPILED) ||
             (block->page_mask & *block->dirty_mask) ||
             (block->page_mask2 && (block->page_mask2 & *block->dirty_mask2)))) {
            /* inside the mark, set while the lock is held, as a block */
            if (UNLIKELY(cpu_atomic_active))
                __atomic_store_n(&codegen_in_block[cpu_state.pc_index].v, 1, __ATOMIC_SEQ_CST);
            codegen_unlock();
            JSTAT(JSTAT_SMC_COOLDOWN);
            exec386_dynarec_int();
            if (UNLIKELY(cpu_atomic_active))
                __atomic_store_n(&codegen_in_block[cpu_state.pc_index].v, 0, __ATOMIC_RELEASE);
            return;
        }

        if (valid_block && (block->page_mask & *block->dirty_mask)) {
            codegen_check_flush(page, page->dirty_mask, phys_addr);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
            /* Covers the flag write just below. */
            codegen_link_block_changed(block);
#        endif
            if (block->valid && (block->flags & CODEBLOCK_IN_DIRTY_LIST))
                block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
            else
            if (!block->valid)
                valid_block = 0;
        }
        if (valid_block && block->page_mask2) {
            /* We don't want the second page to cause a page
               fault at this stage - that would break any
               code crossing a page boundary where the first
               page is present but the second isn't. Instead
               allow the first page to be interpreted and for
               the page fault to occur when the page boundary
               is actually crossed.*/
            uint32_t phys_addr_2 = get_phys_noabrt(block->pc + ((block->flags & CODEBLOCK_BYTE_MASK) ? 0x40 : 0x400));
            page_t *page_2 = &pages[phys_addr_2 >> 12];

            if ((block->phys_2 ^ phys_addr_2) & ~0xfff)
                valid_block = 0;
            else if (block->page_mask2 & *block->dirty_mask2) {
                codegen_check_flush(page_2, page_2->dirty_mask, phys_addr_2);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                /* Covers the flag write just below. */
                codegen_link_block_changed(block);
#        endif
                if (block->valid && (block->flags & CODEBLOCK_IN_DIRTY_LIST))
                    block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
                else
                if (!block->valid)
                    valid_block = 0;
            }
        }
        if (valid_block && (block->flags & CODEBLOCK_IN_DIRTY_LIST)) {
            JSTAT(JSTAT_SMC_RECOMPILE);
            block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
            if (block->flags & CODEBLOCK_BYTE_MASK)
                block->flags |= CODEBLOCK_NO_IMMEDIATES;
            else
                block->flags |= CODEBLOCK_BYTE_MASK;
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
            codegen_link_block_changed(block);
#        endif
        }
        if (valid_block && (block->flags & CODEBLOCK_WAS_RECOMPILED) && (block->flags & CODEBLOCK_STATIC_TOP) && block->TOP != (cpu_state.TOP & 7))
        {
            /* FPU top-of-stack does not match the value this block was compiled
               with, re-compile using dynamic top-of-stack*/
            block->flags &= ~(CODEBLOCK_STATIC_TOP | CODEBLOCK_WAS_RECOMPILED);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
            codegen_link_block_changed(block);
#        endif
        }
        /* A block whose code was rewritten may be back to bytes it was
           compiled from before: put that version back rather than compile
           them again. */
        if (valid_block && (block->flags & CODEBLOCK_IN_DIRTY_LIST) && (block->flags & CODEBLOCK_NO_IMMEDIATES))
            codegen_block_restore_version(block);
    }

    if (valid_block && (block->flags & CODEBLOCK_WAS_RECOMPILED))
    {
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        /* The running processor's &cpu_state + 128: the x86-64 code's RBP. */
        codegen_link_slot_t *(*code)(void *) = (void *) &block->data[BLOCK_START];
        /* Only codegen_init() and codegen_reset() change it. */
        const int link = codegen_block_link;

        /* from may predate the reset that turned linking off. */
        if ((from != NULL) && link)
            codegen_link_patch(from, block, phys_addr);
#    else
        void (*code)(void *) = (void *) &block->data[BLOCK_START];
#    endif

        /* Run: the eviction sweep passes it over once; reached via
           block->data. Written only when that changes them: with processors
           at the same time a store on every run keeps the block's line
           moving between their cores. */
        if (!block->used)
            block->used = 1;
        if (block->runs_left)
            block->runs_left >>= 1;
        /* A reset the slice's timer run raised after the previous block
           left the flag set; the instructions that test it in the block
           (RDTSC, RDMSR, OUT) must see only a reset raised by this one.
           Stored only when set: the link routine reads it as part of a
           quadword, which a fresh 32-bit store would stall. */
        if (x86_was_reset)
            x86_was_reset = 0;
        JSTAT(JSTAT_C_ENTRY);
        JSTAT_ADD(JSTAT_C_INS, block->ins);
        /* Beige (MTTCG phase 4b): the block runs inside this processor's
           mark, set while the lock is still held, so no holder of the lock
           changes or frees it meanwhile (cpu_lock.c); taking the lock again
           below lets it go. */
        if (UNLIKELY(cpu_atomic_active))
            __atomic_store_n(&codegen_in_block[cpu_state.pc_index].v, 1, __ATOMIC_SEQ_CST);
        codegen_unlock();
        inrecomp = 1;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
        cpu_state.link_short = 0; /* C has run since the last link */
#        endif
        /* A block compiled without links returns nothing. */
        if (link)
            link_from = code((uint8_t *) &cpu_state + 128);
        else
            code((uint8_t *) &cpu_state + 128);
        /* Beige: BEIGE_JIT_STATS, before the loop moves anything on */
        if (UNLIKELY(codegen_jit_stats))
            codegen_jit_stats_after_block(link ? (void *) link_from : NULL);
#    else
        code((uint8_t *) &cpu_state + 128);
#    endif
        inrecomp = 0;
        codegen_lock();
        /* Only a reset raised inside the block defers, and it sets
           x86_was_reset as it does (reset_common()). */
        if (x86_was_reset) {
            bql_lock();
            x86_reset_deferred();
            bql_unlock();
        }
        /* An op that ends the block with its answer (INT n through a task
           gate) leaves before its after-op RF handling (dynarec_rf_after_op),
           with RF already as that leaves it: its rf_flag_no_clear is
           consumed here. Every other exit follows that handling. */
        if (dbg && !cpu_state.abrt)
            rf_flag_no_clear = 0;

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        if (x86_was_reset)
            link_from = NULL;
#    endif
        if (x86_was_reset)
            codegen_reset();
    } else if (valid_block && !cpu_state.abrt) {
        start_pc                 = cs + cpu_state.pc;
        const int max_block_size = (block->flags & CODEBLOCK_BYTE_MASK) ? ((128 - 25) - (start_pc & 0x3f)) : 1000;

        cpu_block_end = 0;
        x86_was_reset = 0;
        int record_discarded = 0;

#    if defined(__APPLE__) && defined(__aarch64__)
        if (__builtin_available(macOS 11.0, *)) {
            pthread_jit_write_protect_np(0);
        }
#    endif
        codegen_record_faulted = 0;
        codegen_block_start_recompile(block);
        codegen_in_recompile = 1;

        while (!cpu_block_end) {
            oldcs  = CS;
            oldcpl = CPL;
            cpu_state.oldpc = cpu_state.pc;
            cpu_state.op32  = use32;

            cpu_state.ea_seg = &cpu_state.seg_ds;
            cpu_state.ssegs  = 0;

            fetchdat = fastreadl_fetch(cs + cpu_state.pc);
#    ifdef ENABLE_386_DYNAREC_LOG
            if (in_smm)
                x386_dynarec_log("[%04X:%08X] fetchdat = %08X\n", CS, cpu_state.pc, fetchdat);
#    endif

            if (!cpu_state.abrt) {
                /* Temp variables for FPU exception reporting. */
                cpu_state.temp_CS = CS;
                cpu_state.temp_cs = cs;
                cpu_state.temp_pc = cpu_state.pc;

                cpu_opcode = fetchdat & 0xFF;
                fetchdat >>= 8;

                cpu_state.pc++;

                codegen_fp_rc = 0; /*Beige: nearest until codegen_fpu_rc_nearest() says otherwise*/
                codegen_generate_call(cpu_opcode, x86_opcodes[(cpu_opcode | cpu_state.op32) & 0x3ff], fetchdat, cpu_state.pc, cpu_state.pc - 1);
                codegen_fp_rc = 0;
                codegen_block_version_check_ins(cs + cpu_state.oldpc);

                if (dbg)
                    cpu_state.eflags &= ~(RF_FLAG);
                CPU_DISPATCH(x86_opcodes[(cpu_opcode | cpu_state.op32) & 0x3ff], cpu_opcode, fetchdat);

                if (x86_was_reset)
                    break;

                /* Beige (Phase 4d): a branch compiled to go on at its target
                   (codegen_continue_note()) goes on being recorded there when
                   the interpreter took it to that target. Otherwise the block
                   ends here, with the target as its pc, which is where the
                   compiled path goes. The checks below can still end it. */
                if (codegen_continue_kind) {
                    if (cpu_block_end && !cpu_state.abrt && (cpu_state.pc == codegen_continue_pc) && (CS == oldcs)) {
                        cpu_block_end = 0;
                        JSTAT((codegen_continue_kind == 1) ? JSTAT_CONT_JCC : JSTAT_CONT_JMP);
                    } else
                        CPU_BLOCK_END();
                    codegen_continue_kind = 0;
                }
            }

            if (dbg && !cpu_state.abrt) {
                if (!rf_flag_no_clear)
                    cpu_state.eflags &= ~RF_FLAG;
                rf_flag_no_clear = 0;
            }

                /* Cap source code at 4000 bytes per block; this
                   will prevent any block from spanning more than
                   2 pages. In practice this limit will never be
                   hit, as host block size is only 2kB*/
            if (((cs + cpu_state.pc) - start_pc) >= max_block_size)
                CPU_BLOCK_END();

            if (cpu_init)
                CPU_BLOCK_END();

            if (new_ne)
                CPU_BLOCK_END();
            if ((cpu_state.flags & T_FLAG) || (cpu_trap == 2))
                CPU_BLOCK_END();
            if (smi_line)
                CPU_BLOCK_END();
            if (NMI_TAKEABLE())
                CPU_BLOCK_END();
            if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins)
                CPU_BLOCK_END();
            /* Beige: a P_LVL2/P_LVL3 read stopped the processor. */
            if (cpu_stpclk)
                CPU_BLOCK_END();

            if (cpu_end_block_after_ins) {
                cpu_end_block_after_ins--;
                if (!cpu_end_block_after_ins)
                    CPU_BLOCK_END();
            }

            /* Cut short by an exception delivered as it was recorded: the
               block would keep only the instructions before it for good.
               Not kept; it is recorded afresh next time. */
            if (codegen_record_faulted) {
                codegen_record_faulted = 0;
                codegen_block_remove();
                record_discarded = 1;
                CPU_BLOCK_END();
            }

            /* An instruction ran on into device memory: interpreted, never
               kept. A block already removed above is not removed twice: that
               would put it on the free list twice. */
            if (cpu_fetch_device) {
                if (!record_discarded && (!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)))
                    codegen_block_remove();
                CPU_BLOCK_END();
            }

            if (cpu_state.abrt) {
                if (!record_discarded && !(cpu_state.abrt & ABRT_EXPECTED))
                    codegen_block_remove();
                CPU_BLOCK_END();
            }
        }

        cpu_end_block_after_ins = 0;

        /* #MF can interrupt the interpret-while-compiling pass. The block
           was marked recompiled at entry, but its host code was never
           finalized. Never publish that unfinished allocation. */
        if (new_ne && (!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)) && !x86_was_reset && !cpu_fetch_device && !record_discarded)
            codegen_block_remove();
        else if ((!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)) && !new_ne && !x86_was_reset && !record_discarded &&
                 !cpu_fetch_device)
            codegen_block_end_recompile(block);

        if (x86_was_reset)
            codegen_reset();

        codegen_in_recompile = 0;
#    if defined(__APPLE__) && defined(__aarch64__)
        if (__builtin_available(macOS 11.0, *)) {
            pthread_jit_write_protect_np(1);
        }
#    endif
    } else if (!cpu_state.abrt) {
        /* Mark block but do not recompile */
        start_pc                 = cs + cpu_state.pc;
        const int max_block_size = (block->flags & CODEBLOCK_BYTE_MASK) ? ((128 - 25) - (start_pc & 0x3f)) : 1000;

        cpu_block_end = 0;
        x86_was_reset = 0;
        int record_discarded = 0;

        codegen_record_faulted = 0;
        JSTAT(JSTAT_MARK);
        codegen_block_init(phys_addr);

        while (!cpu_block_end) {
            oldcs  = CS;
            oldcpl = CPL;
            cpu_state.oldpc = cpu_state.pc;
            cpu_state.op32  = use32;

            cpu_state.ea_seg = &cpu_state.seg_ds;
            cpu_state.ssegs  = 0;

            /* The furthest byte this instruction can take: 15 bytes long at
               most (Intel SDM vol. 2, 2.3.11). The mark covers through it, so
               a long last instruction's tail is marked, on whichever page. */
            codegen_endpc = (cs + cpu_state.pc) + 14;

            fetchdat      = fastreadl_fetch(cs + cpu_state.pc);

#    ifdef ENABLE_386_DYNAREC_LOG
            if (in_smm)
                x386_dynarec_log("[%04X:%08X] fetchdat = %08X\n", CS, cpu_state.pc, fetchdat);
#    endif

            if (!cpu_state.abrt) {
                /* Temp variables for FPU exception reporting. */
                cpu_state.temp_CS = CS;
                cpu_state.temp_cs = cs;
                cpu_state.temp_pc = cpu_state.pc;

                cpu_opcode = fetchdat & 0xFF;
                fetchdat >>= 8;

                cpu_state.pc++;

                if (dbg)
                    cpu_state.eflags &= ~(RF_FLAG);
                CPU_DISPATCH(x86_opcodes[(cpu_opcode | cpu_state.op32) & 0x3ff], cpu_opcode, fetchdat);

                if (x86_was_reset)
                    break;
            }

            if (dbg && !cpu_state.abrt) {
                if (!rf_flag_no_clear)
                    cpu_state.eflags &= ~RF_FLAG;
                rf_flag_no_clear = 0;
            }

                /* Cap source code at 4000 bytes per block; this
                   will prevent any block from spanning more than
                   2 pages. In practice this limit will never be
                   hit, as host block size is only 2kB */
            if (((cs + cpu_state.pc) - start_pc) >= max_block_size)
                CPU_BLOCK_END();

            if (cpu_init)
                CPU_BLOCK_END();

            if (new_ne)
                CPU_BLOCK_END();
            if (cpu_state.flags & T_FLAG)
                CPU_BLOCK_END();
            if (smi_line)
                CPU_BLOCK_END();
            if (NMI_TAKEABLE())
                CPU_BLOCK_END();
            if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins)
                CPU_BLOCK_END();
            /* Beige: a P_LVL2/P_LVL3 read stopped the processor. */
            if (cpu_stpclk)
                CPU_BLOCK_END();

            if (cpu_end_block_after_ins) {
                cpu_end_block_after_ins--;
                if (!cpu_end_block_after_ins)
                    CPU_BLOCK_END();
            }

            /* Cut short by an exception delivered as it was recorded: the
               block would keep only the instructions before it for good.
               Not kept; it is recorded afresh next time. */
            if (codegen_record_faulted) {
                codegen_record_faulted = 0;
                codegen_block_remove();
                record_discarded = 1;
                CPU_BLOCK_END();
            }

            /* An instruction ran on into device memory: interpreted, never
               kept. A block already removed above is not removed twice: that
               would put it on the free list twice. */
            if (cpu_fetch_device) {
                if (!record_discarded && (!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)))
                    codegen_block_remove();
                CPU_BLOCK_END();
            }

            if (cpu_state.abrt) {
                if (!record_discarded && !(cpu_state.abrt & ABRT_EXPECTED))
                    codegen_block_remove();
                CPU_BLOCK_END();
            }
        }

        cpu_end_block_after_ins = 0;

        if (new_ne && (!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)) && !x86_was_reset && !cpu_fetch_device && !record_discarded)
            codegen_block_remove();
        else if ((!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)) && !new_ne && !x86_was_reset && !record_discarded &&
                 !cpu_fetch_device)
            codegen_block_end();

        if (x86_was_reset)
            codegen_reset();
    } else
        cpu_state.oldpc = cpu_state.pc;

    codegen_unlock();
}

/* As exec386_dynarec_int_common(): dbg is cpu_debug_regs_486, a constant, and
   the copy without it carries no debug register test per block. */
/* One processor's turn: blocks until its cycles run out. 1 when the GDB
   stub asked to stop. */
__attribute__((always_inline)) static inline int
exec386_dynarec_turn(const int dbg)
{
    int      vector;
    int      tempi;
    int32_t  cycdiff;
    int32_t  oldcyc;
    int32_t  oldcyc2;
    uint64_t oldtsc;
    uint64_t delta;

        while (cycles > 0) {
            /* Beige: STPCLK# held (C2/C3), no instruction runs. */
            if (cpu_stpclk) {
                bql_lock();
                cpu_clock_control_check();
                if (cpu_stpclk) {
                    cpu_stpclk_idle();
                    bql_unlock();
                    continue;
                }
                bql_unlock();
            }
            /* Beige: the bus locked by the F00F erratum: nothing runs, not
               even an NMI or SMI, until a reset. */
            if (UNLIKELY(cpu_bus_hung)) {
                bql_lock();
                cpu_stpclk_idle();
                bql_unlock();
                continue;
            }

            /* Beige: other processors' invalidations, at each block while
               they run at the same time (mem_tlb_check_stale()). */
            if (UNLIKELY(cpu_atomic_active))
                mem_tlb_check_stale();
            cpu_halted      = 0;
            oldcs           = CS;
            oldcpl          = CPL;
            oldcyc = oldcyc2 = cycles;
            cpu_state._cycles_old       = cycles;
            oldtsc           = cpu_tsc;
            cpu_state._tsc_old          = cpu_tsc;
            /* While a traced interrupt call waits for its return (automation
               inttrace), interpret, so that the return is seen between blocks. */
            if (cpu_force_interpreter || cpu_override_dynarec || cpu_flush_pending || automation_int_pending || (!CACHE_ON_DBG(dbg))) /*Interpret block*/
            {
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                link_from = NULL;
#    endif
                exec386_dynarec_int_marked();
            } else {
                exec386_dynarec_dyn(dbg);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                /* Linked blocks moved the loop-top state on; time is counted
                   from the last link. */
                oldcyc = cpu_state._cycles_old;
#    endif
                /* A CR0 paging toggle ends the block it is in, so it was the
                   last instruction executed. */
                if (cpu_flush_pending == 1)
                    cpu_flush_pending++;
            }
            /* Moved on by linked blocks, and by a TSC write (update_tsc_write()). */
            oldtsc = cpu_state._tsc_old;

            /* Beige: a reset reaches the machine and the recompiler: the
               code lock, then the big lock (cpu_lock.h). */
            if (cpu_init) {
                cpu_init = 0;
                codegen_lock();
                bql_lock();
                resetx86();
                bql_unlock();
                codegen_unlock();
            }

            if (cpu_state.abrt) {
                flags_rebuild();
                tempi          = cpu_state.abrt & ABRT_MASK;
                cpu_state.abrt = 0;
                x86_doabrt(tempi);
                if (cpu_state.abrt) {
                    int second_abrt = cpu_state.abrt & ABRT_MASK;
                    cpu_state.abrt = 0;
                    cpu_state.pc   = cpu_state.oldpc;
                    x86_fault_in_delivery(tempi, second_abrt);
                    if (cpu_state.abrt) {
                        cpu_state.abrt = 0;
                        codegen_lock();
                        bql_lock();
                        softresetx86_from(SOFT_RESET_SHUTDOWN);
                        bql_unlock();
                        codegen_unlock();
                        cpu_set_edx();
#    ifdef ENABLE_386_DYNAREC_LOG
                        x386_dynarec_log("Triple fault - reset\n");
#    endif
                    }
                }
            }

            if (new_ne) {
                oldcs = CS;
                cpu_state.oldpc = cpu_state.pc;
                new_ne = 0;
                x86_int(16);
            }

            /* Beige: a P_LVL2/P_LVL3 read in the block, or throttling.  The
               stall is for everything since the loop top (oldcyc2): linked
               blocks run on without coming back here, and moved oldcyc. */
            if (cpu_stpclk || cpu_throttle_run) {
                bql_lock();
                cpu_clock_control_check();
                cpu_throttle_stall(oldcyc2 - cycles);
                bql_unlock();
            }

            if (smi_line && UNLIKELY(cpu_smp_count > 1) && cpu_smp_smi_hold()) {
                /* Taken in turns (cpu_smp_smi_hold()): the turn ends. */
                cycles = 0;
            } else if (smi_line) {
                const int before = in_smm;

                bql_lock();
                enter_smm_check(0);
                bql_unlock();
                if (in_smm != before)
                    cpu_halted = 0;
            } else if (NMI_TAKEABLE()) {
                /* Beige: each processor's own pending NMI (cpu_smp.c):
                   the board's pin reaches the BSP, an APIC's its own. */
                /* Out of a HLT that left pc on itself: "the saved CS:IP (or
                   CS:EIP) value points to the instruction following the HLT
                   instruction" (Pentium Vol. 3, HLT), NMI included. */
                if (cpu_halted)
                    cpu_state.pc++;
                cpu_halted = 0;
                oldcs = CS;
                cpu_state.oldpc = cpu_state.pc;
                x86_int(2);
                nmi_enable = 0;
#    ifdef OLD_NMI_BEHAVIOR
                if (nmi_auto_clear) {
                    nmi_auto_clear = 0;
                    nmi            = 0;
                }
#    else
                nmi = 0;
#    endif
            } else if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending()) {
                /* Beige: asked without the big lock, acknowledged with it
                   (the PIC or the APICs answer -1 when it went meanwhile). */
                bql_lock();
                vector = x86_external_interrupt_vector();
                bql_unlock();
                if (vector != -1) {
                    cpu_smp_turn_ints++;
                    /* An interrupt that came after the HLT looked: past the
                       HLT, as above. */
                    if (cpu_halted)
                        cpu_state.pc++;
                    oldcs = CS;
                    cpu_state.oldpc = cpu_state.pc;
                    x86_int_external = 1;
                    x86_int(vector);
                    x86_int_external = 0;
                    cpu_halted = 0; /* out of HLT, into the handler */
                }
            }

            /* Beige: an AP's turn runs in the stretch of time the BSP's
               turn just covered: time stays where it is (cpu_smp.c). Its
               own TSC goes on with its cycles, as the BSP's does below,
               without the timers (in turns too: update_tsc()). */
            if (UNLIKELY(cpu_smp_ap_turn)) {
                cycdiff = oldcyc - cycles;
                delta   = cpu_tsc - oldtsc;
                if (delta > 0)
                    cycdiff -= delta;
                if (cycdiff > 0)
                    cpu_tsc += cycdiff;
                continue;
            }

            cycdiff = oldcyc - cycles;
            delta   = tsc - oldtsc;
            if (delta > 0) {
                /* TSC has changed, this means interim timer processing has happened,
                   see how much we still need to add. */
                cycdiff -= delta;
                if (cycdiff > 0)
                    tsc += cycdiff;
            } else {
                /* TSC has not changed. */
                tsc += cycdiff;
            }

            if (cycdiff > 0) {
                if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc)) {
                    bql_lock();
                    timer_process();
                    bql_unlock();
                }
            }

#    ifdef USE_GDBSTUB
            bql_lock();
            if (gdbstub_instruction()) {
                bql_unlock();
                return 1;
            }
            bql_unlock();
#    endif
            if (automation_int_pending) {
                bql_lock(); /* Beige: processors may run on their own threads */
                automation_int_check();
                bql_unlock();
            }
        }

    return 0;
}

/* Beige: a processor's turn runs guest code without the big lock, which the
   emulation thread holds everywhere else (cpu_lock.h). */
__attribute__((always_inline)) static inline int
exec386_dynarec_turn_unlocked(const int dbg)
{
    const int depth = bql_drop();
    int       ret;

    cpu_lock_in_turn = 1;
    ret              = exec386_dynarec_turn(dbg);
    cpu_lock_in_turn = 0;
    bql_retake(depth);

    return ret;
}

/* Whether AP n's local APIC holds an interrupt for it, asked from the BSP:
   the APIC code answers for the current processor (cpu_current_lapic_index()),
   and every APIC register it reads is kept per processor, not in the
   globals the switch swaps, so naming n current for the question is enough. */
static int
exec386_dynarec_ap_wakeable(int n)
{
    int pending;

    cpu_smp_current = n;
    pending         = x86_ap_interrupt_pending(n);
    cpu_smp_current = 0;

    return pending;
}

/* Beige: the other processors' turns, each as long as the BSP's was
   (ran cycles), in the same stretch of time (cpu_smp.c). */
extern pc_timer_t *timer_head; /* timer.c */

/* AP n's turn, ran cycles long, in the stretch of time the BSP's just
   covered: on the emulation thread, or on AP n's own host thread. */
__attribute__((always_inline)) static inline void
exec386_dynarec_ap_turn(int n, int32_t ran, const int dbg)
{
    uint64_t frozen = 0;

    /* On its own thread the processor's state is at home already. */
    if (cpu_smp_threads)
        cpu_smp_thread_enter(n);
    else
        cpu_smp_switch(n);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /* A link is from the block the running processor left last. */
    link_from = NULL;
#    endif
    cpu_smp_ap_turn   = 1;
    cpu_smp_turn_ints = 0;
    /* The AP runs on a TSC of its own (cpu_tsc), from the machine's at the
       turn's start, and no timer runs in its turn, so its block links
       check a timer target of their own, out of reach (the link routine
       missed at every exit once the TSC passed the next timer). The
       machine's tsc and timer_target are the BSP's alone. */
    {
        /* Its own TSC ran on with it (update_tsc(), the loop, its links): it
           only goes forward, to the machine's time if that is further on.
           Never back: an AP's turn overruns by its last block, and put back
           to the machine's time its RDTSC stepped backwards at each turn.
           The overrun stays in its cycles, so the next turn is shorter by
           as much and its TSC stays within a block of the machine's. */
        const uint64_t m = tsc + cpu_state.pc_tsc_offset;

        if ((int64_t) (m - cpu_tsc) > 0)
            cpu_tsc = m;
    }
    cpu_timer_target  = cpu_tsc + (1ULL << 62);
    (void) frozen;
    cycles += ran;
    (void) exec386_dynarec_turn_unlocked(dbg);
    cpu_smp_ap_turn = 0;
    cpu_smp_turn_done(n, cpu_halted, cpu_smp_turn_ints);
    if (cpu_smp_threads)
        cpu_smp_thread_leave();
    else
        cpu_smp_switch(0);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    link_from = NULL;
#    endif
}

/* Beige (MTTCG phase 4): BEIGE_SMP_THREADS=1 (cpu_smp_threads) runs each
   AP's turns on a host thread of its own, still strictly in turns with the
   BSP: the emulation thread hands its turn over (smp_pass()) and waits for
   it back (smp_await()), the big lock let go meanwhile, so the AP's I/O
   takes it for real. Each thread runs on its own processor's state
   (cpu_cur_set()), so nothing is copied. A waiting thread spins for a
   while, then sleeps on its event, the passer waking it.

   Shared by both copies of the CPU core (cpu_fx.c): the emulation thread
   runs the CPU_FX copy, the APs' threads this one. */
#    ifdef CPU_FX
extern int      smp_threads;
extern int      smp_go[CPU_SMP_MAX];
extern int32_t  smp_job_ran[CPU_SMP_MAX];
extern int      smp_job_dbg;
extern int      smp_primed[CPU_SMP_MAX];
extern int      smp_sleeping[CPU_SMP_MAX];
extern event_t *smp_wake[CPU_SMP_MAX];
extern int      smp_threads_on(void);
#    else
int      smp_threads = -1;
int      smp_go[CPU_SMP_MAX];          /* AP n's turns to run, each smp_job_ran[n] long; 0: idle */
int32_t  smp_job_ran[CPU_SMP_MAX];
int      smp_job_dbg;
int      smp_primed[CPU_SMP_MAX];      /* AP n was given its turns ahead (smp_ahead()) */
int      smp_sleeping[CPU_SMP_MAX];    /* [0]: the emulation thread waiting for an AP */
event_t *smp_wake[CPU_SMP_MAX];
#    endif

static inline void
smp_pause(void)
{
#    if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#    elif defined(__aarch64__) || defined(_M_ARM64)
    __asm__ volatile("yield");
#    endif
}

/* One more turn for AP n, run on its thread. Every turn queued is as long
   (a period) and from the same loop, so the length and dbg are the same. */
static void
smp_start(int n, int32_t ran, int dbg)
{
    smp_job_ran[n] = ran;
    smp_job_dbg    = dbg;
    __atomic_add_fetch(&smp_go[n], 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&smp_sleeping[n], __ATOMIC_SEQ_CST))
        thread_set_event(smp_wake[n]);
}

/* The emulation thread waits until AP n has at most `left` turns to run:
   0 for its turns to end, more to let it lag behind by that many. */
static void
smp_wait_bound(int n, int left)
{
    int spins = 0;

    while (__atomic_load_n(&smp_go[n], __ATOMIC_ACQUIRE) > left) {
        if (++spins < 20000) {
            smp_pause();
            continue;
        }
        __atomic_store_n(&smp_sleeping[0], 1, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&smp_go[n], __ATOMIC_SEQ_CST) > left)
            (void) thread_wait_event(smp_wake[0], 1);
        __atomic_store_n(&smp_sleeping[0], 0, __ATOMIC_SEQ_CST);
    }
}

/* The emulation thread waits for AP n's turns to end: the turns it was
   given ahead are spent too, and given again when it next runs. */
static void
smp_wait(int n)
{
    smp_wait_bound(n, 0);
    __atomic_store_n(&smp_primed[n], 0, __ATOMIC_RELEASE);
}

#    ifndef CPU_FX /* the APs' threads run this copy, never CPU_FX's */
/* Beige (MTTCG phase 4b): AP n parked: with processors at the same time, a
   change to its whole state (INIT, STARTUP, a reset) waits for the end of
   the turn it runs, with the big lock let go meanwhile (the turn may be
   waiting for it). Called on another processor's thread. */
void
cpu_smp_park(int n)
{
    if ((cpu_smp_threads == 2) && (n > 0) && (n < CPU_SMP_MAX) && (n != cpu_smp_current) && __atomic_load_n(&smp_go[n], __ATOMIC_ACQUIRE)) {
        /* the turn may be waiting for this processor to stop running alone
           (an INIT sent by a locked instruction run so) */
        const int excl  = cpu_exclusive_drop();
        const int depth = bql_drop();

        smp_wait(n);
        bql_retake(depth);
        cpu_exclusive_retake(excl);
    }
}

/* Not inlined into smp_ap_thread(): cpu_cur is read with an asm the compiler
   may move, so nothing that uses cpu_state may share a function with the
   cpu_cur_set() that changes it (cpu.h). */
static __attribute__((noinline)) void
smp_ap_thread_run(int n)
{
    int halted = 0;

    for (;;) {
        /* Halted after its last turn, the processor gets its next one only
           with an interrupt (exec386_dynarec_ap_wakeable()): it sleeps at
           once instead of spinning first (an idle Linux AP's thread spun
           about 5% of a host core away, one 20000-PAUSE spin a turn). */
        int spins = halted ? 20000 : 0;

        while (!__atomic_load_n(&smp_go[n], __ATOMIC_ACQUIRE)) {
            if (++spins < 20000) {
                smp_pause();
                continue;
            }
            __atomic_store_n(&smp_sleeping[n], 1, __ATOMIC_SEQ_CST);
            if (!__atomic_load_n(&smp_go[n], __ATOMIC_SEQ_CST))
                (void) thread_wait_event(smp_wake[n], 1);
            __atomic_store_n(&smp_sleeping[n], 0, __ATOMIC_SEQ_CST);
        }
        if (smp_job_dbg)
            exec386_dynarec_ap_turn(n, smp_job_ran[n], 1);
        else
            exec386_dynarec_ap_turn(n, smp_job_ran[n], 0);
        halted = cpu_smp_halted(n);
        __atomic_sub_fetch(&smp_go[n], 1, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&smp_sleeping[0], __ATOMIC_SEQ_CST))
            thread_set_event(smp_wake[0]);
    }
}

static void
smp_ap_thread(void *priv)
{
    const int n = (int) (intptr_t) priv;

    cpu_cur_set(n);
    if (n == 1)
        cpu_profile_start_ap();
    smp_ap_thread_run(n);
}
#    endif

/* How many periods an AP may lag behind the BSP with the processors at the
   same time: each period the BSP queues one more turn for it and waits only
   while more than this many are left, instead of for every turn's end (that
   barrier had each thread waiting about a fifth of the time: whichever was
   faster that period). 8 and 8 ahead (smp_ahead()): Linux with both
   processors busy, 30.8 s per 60 s against 33.2 s with the barrier.
   4 and 4: 31.0 s, at half the skew between the processors. Settings >
   Machine > Processor threads picks them (cpu_smp_mode, cpu_smp_config());
   BEIGE_SMP_LAG / BEIGE_SMP_AHEAD override them, for measurements. */
static int
smp_lag(void)
{
    return cpu_smp_lag;
}

/* How many periods an AP may run ahead of the BSP: the turns it is given
   when it starts running at the same time, on top of one a period. Its own
   TSC then leads the machine's by up to that much (it only goes forward),
   and an interrupt sent to it lands that much later in its time. */
static int
smp_ahead(void)
{
    return cpu_smp_ahead;
}

/* Every AP's queued turns end (the big lock let go while waiting). */
static void
smp_drain(void)
{
    int busy = 0;

    for (int n = 1; n < cpu_smp_count; n++)
        busy |= __atomic_load_n(&smp_go[n], __ATOMIC_ACQUIRE);
    if (busy) {
        const int depth = bql_drop();

        for (int n = 1; n < cpu_smp_count; n++)
            smp_wait(n);
        bql_retake(depth);
        cpu_smp_thread_enter(0);
    }
}

#    ifndef CPU_FX
/* Before a hard reset (hardresetx86()): the APs' queued turns end, so none
   runs while the machine is rebuilt or the mode changes. The emulation
   thread is not in the CPU loop then; the calling thread keeps its own
   processor. */
void
cpu_smp_threads_drain(void)
{
    if (smp_threads <= 0)
        return;
    {
        const int depth = bql_drop();

        for (int n = 1; n < CPU_SMP_MAX; n++)
            smp_wait(n);
        bql_retake(depth);
    }
}

/* Not static: the CPU_FX copy starts the threads through this one, so that
   they run this copy. */
int
smp_threads_on(void)
{
    if ((smp_threads < 0) && cpu_smp_threads) {
        smp_threads = 1;
        {
            char name[16];

            smp_wake[0] = thread_create_event();
            for (int n = 1; n < CPU_SMP_MAX; n++) {
                smp_wake[n] = thread_create_event();
                snprintf(name, sizeof(name), "cpu%i", n);
                (void) thread_create_named(smp_ap_thread, (void *) (intptr_t) n, name);
            }
            always_log("CPU: each AP runs on a host thread of its own, %s (threads %i)\n", (cpu_smp_threads == 2) ? "at the same time as the BSP" : "in turns", cpu_smp_threads);
        }
    }
    return cpu_smp_threads;
}
#    endif

__attribute__((always_inline)) static inline void
exec386_dynarec_ap_turns(int32_t ran, const int dbg)
{
    for (int n = 1; n < cpu_smp_count; n++) {
        int reset;

        if (cpu_smp_state(n) != CPU_SMP_RUNNING)
            continue;
        /* Halted with nothing to wake it: the turn would run HLT and
           nothing else, so it is skipped, and with it two switches and
           their TLB flushes. */
        if (cpu_smp_halted(n) && !exec386_dynarec_ap_wakeable(n)) {
            cpu_smp_turn_done(n, 1, 0);
            continue;
        }

        if (UNLIKELY(smp_threads_on())) {
            const int depth = bql_drop();

            cpu_smp_thread_leave();
            smp_start(n, ran, dbg);
            smp_wait(n);
            bql_retake(depth);
            cpu_smp_thread_enter(0);
        } else
            exec386_dynarec_ap_turn(n, ran, dbg);

        /* A reset the AP's turn raised is the board's. */
        reset = cpu_smp_take_pending_reset();
        if (reset == 2)
            resetx86();
        else if (reset == 1)
            softresetx86();
    }
}

__attribute__((always_inline)) static inline void
exec386_dynarec_common(int32_t cycs, const int dbg)
{
    /* Beige: 50 us with one processor: timers and interrupts end a run of
       blocks by themselves, so a turn's end only costs a return to C. With
       more, 5 us, as the turns are how they share the time; 20 us with
       processors at the same time, where each period ends with the BSP
       waiting for the APs (BEIGE_SMP_THREADS=2) */
    const int periods    = (cpu_smp_count < 2) ? 20 : ((cpu_smp_threads == 2) ? 50 : 200);
    int32_t   cyc_period = cycs / (force_10ms ? (periods * 10) : periods);

    cycles_main += cycs;
    while (cycles_main > 0) {
        int32_t cycles_start;
        int32_t ran;

        cycles += cyc_period;
        cycles_start = cycles;

        /* Beige (MTTCG phase 4b): BEIGE_SMP_THREADS=2 runs the APs' turns,
           each a period long, on their threads while the BSP runs its own,
           and waits for them at the end: outside SMM, whose memory view
           follows one running processor. */
        if (UNLIKELY(cpu_smp_count > 1) && (cpu_smp_threads == 2) && smp_threads_on() && !cpu_smp_any_smm()) {
            int started = 0;
            int ret;

            __atomic_store_n(&cpu_smp_together, 1, __ATOMIC_RELEASE);

            for (int n = 1; n < cpu_smp_count; n++) {
                if (cpu_smp_state(n) != CPU_SMP_RUNNING)
                    continue;
                if (cpu_smp_halted(n) && !exec386_dynarec_ap_wakeable(n)) {
                    cpu_smp_turn_done(n, 1, 0);
                    continue;
                }
                if (!__atomic_load_n(&smp_primed[n], __ATOMIC_ACQUIRE)) {
                    __atomic_store_n(&smp_primed[n], 1, __ATOMIC_RELEASE);
                    for (int i = 0; i < smp_ahead(); i++)
                        smp_start(n, cyc_period, dbg);
                }
                smp_start(n, cyc_period, dbg);
                started |= 1 << n;
            }
            ret = exec386_dynarec_turn_unlocked(dbg);
            if (started) {
                const int depth = bql_drop();

                for (int n = 1; n < cpu_smp_count; n++) {
                    if (started & (1 << n))
                        smp_wait_bound(n, smp_lag() + smp_ahead());
                }
                bql_retake(depth);
                /* What the APs invalidated meanwhile reaches the BSP's TLB. */
                cpu_smp_thread_enter(0);
            }
            ran = cycles_start - cycles;
            cycles_main -= ran;
            cpu_smp_turn_done(0, 0, 0);
            {
                const int reset = cpu_smp_take_pending_reset();

                if (reset == 2)
                    resetx86();
                else if (reset == 1)
                    softresetx86();
            }
            if (ret)
                return;
            continue;
        }

        /* Turns in turn again (a processor in SMM): the APs' queued turns
           end first. */
        if (UNLIKELY(cpu_smp_count > 1) && (cpu_smp_threads == 2) && (smp_threads > 0)) {
            smp_drain();
            /* Nothing runs beside the BSP now: an SMI held back is taken. */
            __atomic_store_n(&cpu_smp_together, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&cpu_smp_smi_held, 0, __ATOMIC_RELEASE);
        }

        if (exec386_dynarec_turn_unlocked(dbg))
            return;

        ran = cycles_start - cycles;
        cycles_main -= ran;

        if (UNLIKELY(cpu_smp_count > 1)) {
            cpu_smp_turn_done(0, 0, 0);
            exec386_dynarec_ap_turns(ran, dbg);
        }
    }
}

static __attribute__((noinline)) void
exec386_dynarec_dbg(int32_t cycs)
{
    exec386_dynarec_common(cycs, 1);
}

void
exec386_dynarec(int32_t cycs)
{
#    ifndef CPU_FX
    dynarec_executing = 1;
    /* The emulation thread's processor is cpu_states[0]: the copy with it at
       a fixed address runs it (cpu_fx.c). */
    if (LIKELY(cpu_fx_on)) {
        cpu_fx_sync();
        exec386_dynarec_fx(cycs);
        dynarec_executing = 0;
        return;
    }
#    endif
    if (UNLIKELY(cpu_debug_regs_486))
        exec386_dynarec_dbg(cycs);
    else
        exec386_dynarec_common(cycs, 0);
#    ifndef CPU_FX
    dynarec_executing = 0;
#    endif
}
#endif

/* The rest is not hot enough for a second copy (cpu_fx.c). */
#ifndef CPU_FX
/* Memory handlers can run before the current block's cycles reach the TSC.
   Sample those cycles without advancing timers inside a memory access.
   Beige: with several processors the machine's TSC alone, as the running
   one's may be its own. */
unsigned int cpu_bus_timestamp_users;

uint64_t
cpu_bus_timestamp(void)
{
    if (timer_cb_active)
        return (uint64_t) (timer_cb_ts >> 32);
#ifdef USE_DYNAREC
    if (dynarec_executing && (cpu_smp_count <= 1)) {
        const int elapsed = cpu_state._cycles_old - cycles;

        if (elapsed > 0 && (uint64_t) elapsed > tsc - cpu_state._tsc_old)
            return cpu_state._tsc_old + elapsed;
    }
#endif
    return tsc;
}

int
is_dynarec_active(void)
{
#ifndef USE_DYNAREC
    return false;
#else
    return cpu_exec == exec386_dynarec && cpu_use_dynarec && !( cpu_force_interpreter || cpu_override_dynarec || (!CACHE_ON()));
#endif
}

/* Intel Inboard 386/PC POST fix-ups.

   These are address-gated corrections to this specific 1986 IBM XT BIOS's own POST
   self-tests and to the ATI Mach8 option ROM's self-test, needed because the Inboard's
   accelerated CPU breaks blind, instruction-counted delay loops those routines were
   calibrated against on a genuine 4.77 MHz 8088.

   Kept in ONE function called from BOTH interpreter loops (exec386() here and
   exec386_2386() in 386.c). cpu.c's cpu_set() routes 386DX/386SX-class CPUs to
   exec386_2386() and 486BL/486DLC-class ones to exec386(); when these fix-ups lived only
   in exec386(), selecting a plain 386DX/386SX - the CPU this card was actually sold to
   pair with - meant none of them ran at all, and POST hung in the Mach8 option ROM's PIT
   delay loop before even reaching the RAM count.

   Both call sites are gated on inboard386_present (set only while the card's device is
   instantiated), so on every other machine this costs one predictable branch per
   instruction and nothing here can run. That gate is what makes it safe: the individual
   fix-ups below are address-gated to this BIOS's and this option ROM's own code, but the
   segment-scoped ones (CS==0xC000, CS==0x0EAF) would otherwise be reachable by unrelated
   guests. */
void
inboard_post_fixups(void)
{
    /* Mach8 option-ROM self-test speed fix (2026-07-26, see
       INBOARD_BEIGE_PORT_PLAN.md). `io_waitstates`/`reg_op_waitstates`
       (inboard386.c) exist to make the *system BIOS's* own blind, instruction-
       counted delay loops - calibrated against real 4.77MHz-ISA-bus timing -
       take roughly the same real wall-clock time regardless of the Inboard's
       configured accelerator speed. The Mach8 option ROM's own self-test is a
       different case entirely: once its PIT-readback delay loop is fixed (the
       C000:7B37 fix below) to resolve on the guest's own terms, its remaining
       delays are governed by genuine, correctly-real-time-paced PIT ticks, not
       blind instruction counts - so it needs no compensation at all, and
       applying the same inflation this project needs elsewhere in POST to the
       option ROM's own hundreds of individual I/O operations is exactly what
       was stretching a real-hardware-instant self-test into 65-100+ real
       seconds (confirmed by the user's own real hardware: banner shows
       immediately, no visible delay). Scoped to CS==0xC000 only - restores the
       real values the instant execution leaves the option ROM's own segment,
       so every other POST-timing fix elsewhere in this project (all tuned
       against the real, uncompensated io_waitstates/reg_op_waitstates values)
       is completely unaffected. */
    {
        static int c000_ws_saved        = 0;
        static int saved_io_ws          = 0;
        static int saved_regop_ws       = 0;
        static int saved_prefetch       = 0;
        static int saved_mem_prefetch   = 0;
        static int saved_rom_prefetch   = 0;
        static int saved_cycles_read    = 0;
        static int saved_cycles_read_l  = 0;
        static int saved_cycles_write   = 0;
        static int saved_cycles_write_l = 0;
        static int saved_isa_cycles     = 0;
        if (CS == 0xC000) {
            if (!c000_ws_saved) {
                c000_ws_saved           = 1;
                saved_io_ws             = io_waitstates;
                saved_regop_ws          = reg_op_waitstates;
                saved_prefetch          = cpu_prefetch_cycles;
                saved_mem_prefetch      = cpu_mem_prefetch_cycles;
                saved_rom_prefetch      = cpu_rom_prefetch_cycles;
                saved_cycles_read       = cpu_cycles_read;
                saved_cycles_read_l     = cpu_cycles_read_l;
                saved_cycles_write      = cpu_cycles_write;
                saved_cycles_write_l    = cpu_cycles_write_l;
                saved_isa_cycles        = isa_cycles;
                io_waitstates           = 0;
                reg_op_waitstates       = 0;
                cpu_prefetch_cycles     = 1;
                cpu_mem_prefetch_cycles = 1;
                cpu_rom_prefetch_cycles = 1;
                cpu_cycles_read         = 1;
                cpu_cycles_read_l       = 1;
                cpu_cycles_write        = 1;
                cpu_cycles_write_l      = 1;
                isa_cycles              = 1;
            }
        } else if (c000_ws_saved) {
            c000_ws_saved           = 0;
            io_waitstates           = saved_io_ws;
            reg_op_waitstates       = saved_regop_ws;
            cpu_prefetch_cycles     = saved_prefetch;
            cpu_mem_prefetch_cycles = saved_mem_prefetch;
            cpu_rom_prefetch_cycles = saved_rom_prefetch;
            cpu_cycles_read         = saved_cycles_read;
            cpu_cycles_read_l       = saved_cycles_read_l;
            cpu_cycles_write        = saved_cycles_write;
            cpu_cycles_write_l      = saved_cycles_write_l;
            isa_cycles              = saved_isa_cycles;
        }
    }

    /* Mach8/ATI Graphics Ultra option-ROM PIT-readback delay-loop fix (2026-07-26,
       omitted from PR #7626 - 386_dynarec.c was not part of that submission's file
       list). The option ROM's own self-test does a real PIT-elapsed-ticks busy-wait
       (OUT 43h,0 / IN 40h / IN 40h / SUB / NEG / CMP / JBE) which desyncs from this
       project's CPU-speed/waitstate timing overrides and never resolves on its own.
       Zero blast radius: only touches CS=C000 (the option ROM's own segment) at this
       exact loop's compare instruction, forces the elapsed-ticks register past the
       loop's own target so the guest's own CMP/JBE resolves and exits on its own
       terms - the same as a real, unaccelerated system's PIT eventually ticking past
       the target. 0x7B37/0x7B23 are two previously-encountered ROM revisions; 0x7B16
       is a third, found via live CS:PC tracing against this clone's own ROM copy. */
    if ((CS == 0xC000) && ((cpu_state.pc == 0x7B37) || (cpu_state.pc == 0x7B23) ||
                            (cpu_state.pc == 0x7B16)) && (AX <= BX)) {
        AX = (uint16_t) (BX + 1);
    }

    /* Intel Inboard 386/PC follow-up POST self-test fixes (2026-07-26), omitted from
       the original PR #7626 - 386_dynarec.c was not part of that submission's file list.
       The base PIC-IMR/DMA-refresh timing fix (dma_force_xt/force_xt_imr_timing) makes
       the first of three back-to-back BIOS self-tests pass, but two more chained ones
       were found to still intermittently fail on real timing:
       1. F000:E362-E3AC: the BIOS's own IRQ0-delivery and "no spurious interrupt" checks
          can be contaminated by a genuine, unrelated IRQ1 (keyboard controller's own
          power-on self-test byte) landing during this narrow window, before this BIOS
          ever unmasks interrupts at all - only IRQ1 is suppressed while IRQ0 is verified,
          then both are suppressed during the immediately-following negative check.
       2. F000:E507: the DMA channel-0 (DRAM refresh) status flag is a read-and-clear
          register: something else reads port 8 between the last real refresh cycle and
          this check, consuming the flag before the BIOS's own AND/JNE gets to see it,
          even though refresh itself (PIT channel 1 -> DREQ0) is working correctly. Forces
          the bit the guest's own check consumes, rather than the read that clears it.
       Address-gated to this exact 1986 XT BIOS's own self-test byte ranges - inert on any
       other BIOS content or machine, the same technique already used by this file's
       existing Mach8-specific timing fixes. This self-test's own "test passed" exit can
       land on any of three adjacent addresses (E38E/E3AD/E3AE) depending on a data-
       dependent micro-branch a few instructions earlier; only E3AE proceeds into the
       negative-test phase (2026-08-22 correction - the original port only recognized
       E3AE/E38E, missing E3AD, which left IRQ1 suppressed for the rest of execution
       whenever this exact ROM took that path). */
    {
        static int in_irq_selftest = 0;
        static int in_negative_test = 0;
        if ((CS == 0xF000) && (cpu_state.pc == 0xE362) && !in_irq_selftest) {
            in_irq_selftest = 1;
        }
        /* Safety net: the explicit exit addresses below are reached via a data-dependent
           micro-branch, so the exact one taken varies with POST timing (e.g. whether a
           large video option ROM ran first). If execution leaves this self-test's own
           address range by any path we didn't enumerate, disarm here rather than leave
           IRQ1/IRQ0 suppressed for the rest of the session - a stuck gate silently breaks
           the keyboard for the whole run (observed as a POST keyboard error requiring F1).
           This can only ever shorten suppression, never extend it. */
        if ((in_irq_selftest || in_negative_test) &&
            ((CS != 0xF000) || (cpu_state.pc < 0xE362) || (cpu_state.pc > 0xE3C6))) {
            in_irq_selftest  = 0;
            in_negative_test = 0;
        }
        if (in_irq_selftest) {
            picintc(2); /* IRQ1 (keyboard) only - bit 1. IRQ0 (bit 0) untouched. */
            if ((CS == 0xF000) && ((cpu_state.pc == 0xE3AE) || (cpu_state.pc == 0xE38E)
                                    || (cpu_state.pc == 0xE3AD))) {
                in_irq_selftest  = 0;
                in_negative_test = (cpu_state.pc == 0xE3AE);
            }
        }
        if (in_negative_test) {
            picintc(1);
            picintc(2); /* both IRQ0 and IRQ1 - this test wants total silence. */
            if ((CS == 0xF000) && ((cpu_state.pc == 0xE3C6) || (cpu_state.pc == 0xE38E))) {
                in_negative_test = 0;
            }
        }
    }
    if ((CS == 0xF000) && (cpu_state.pc == 0xE507))
        AL |= 0x01;

    /* Segment-650B/INT-68h wild-jump fix (2026-08-04, Windows 95 boot). VMM32's real-mode
       VxD-loader startup code (segment 0EAF) executes `INT 68h` (a private multiplex-style
       call, AH=function selector) whose IVT vector (offset 0x68*4=0x1A0) is never
       initialized by anything earlier in boot, so the CPU walks off into the raw IVT
       table as code until it coincidentally hits a real CALL FAR into segment 650B -
       legitimate code, but reached with completely bogus calling context, causing erratic
       wild jumping. Pre-initializes the vector to point at an IRET, so INT 68h becomes a
       harmless no-op instead.

       Points at the BIOS's own IRET at F000:FF53, as suggested by Michal Necasek in review
       of this PR, rather than writing a 0xCF stub into IVT slot 0xF0's vector-table entry
       (physical 0x3C0) and pointing there. Verified: the byte at file offset 0x7F53 of the
       U18/F800 chip is 0xCF (IRET) in both 1986 ROM revisions, 09MAY86 and 10JAN86, which
       are the only BIOSes this machine accepts. Strictly better - no injected code, and no
       assumption that INT 0F0h is unused this early in boot.

       Fires the moment CS first becomes 0x0EAF (empirically confirmed reliable trigger -
       firing earlier, e.g. at the very first instruction of boot, gets clobbered by
       ordinary BIOS POST/DOS kernel low-memory init before INT 68h is ever reached). */
    {
        static int patchint68_done = 0;
        if (!patchint68_done && (CS == 0x0EAF)) {
            patchint68_done = 1;
            /* Point INT 68h at the BIOS's own IRET at F000:FF53. No stub is injected. */
            mem_writeb_phys(0x1A0, 0x53); /* INT 68h vector offset lo  = 0xFF53 */
            mem_writeb_phys(0x1A1, 0xFF); /* INT 68h vector offset hi */
            mem_writeb_phys(0x1A2, 0x00); /* INT 68h vector segment lo = 0xF000 */
            mem_writeb_phys(0x1A3, 0xF0); /* INT 68h vector segment hi */
        }
    }

}

/* As exec386_dynarec_int_common(): dbg is cpu_debug_regs_486, a constant. */
__attribute__((always_inline)) static inline void
exec386_common(int32_t cycs, const int dbg)
{
    uint32_t fetchdat; /* this processor's own: see exec386_dynarec_int_common() */
    int      vector;
    int      tempi;
    int32_t  cycdiff;
    int32_t  oldcyc;
    int32_t  cycle_period;
    int32_t  ins_cycles;
    uint64_t ins_tsc;
    uint32_t addr;

    cycles += cycs;

    while (cycles > 0) {
        cycle_period = (timer_target - (uint64_t) tsc) + 1;

        x86_was_reset = 0;
        cycdiff       = 0;
        oldcyc        = cycles;
        while (cycdiff < cycle_period) {
            int ins_fetch_fault = 0;

            /* Beige: STPCLK# held (C2/C3), no instruction runs. */
            if (cpu_stpclk) {
                cpu_clock_control_check();
                if (cpu_stpclk) {
                    cpu_stpclk_idle();
                    cycdiff = oldcyc - cycles;
                    continue;
                }
            }
            /* Beige: the F00F hang, as above. */
            if (UNLIKELY(cpu_bus_hung)) {
                cpu_stpclk_idle();
                cycdiff = oldcyc - cycles;
                continue;
            }

            ins_cycles = cycles;
            ins_tsc    = tsc;

            oldcs  = CS;
            oldcpl = CPL;
            cpu_state.oldpc = cpu_state.pc;
            cpu_state.op32  = use32;

            cpu_state.ea_seg = &cpu_state.seg_ds;
            cpu_state.ssegs  = 0;

            if (inboard386_present)
                inboard_post_fixups();

            if (dbg && cpu_dr_armed && is386)
                ins_fetch_fault = cpu_386_check_instruction_fault();

            /* Breakpoint fault has priority over other faults. */
            if (dbg && (cpu_state.abrt == 0) & ins_fetch_fault) {
                /* As above: RF set in the pushed image before the P6 only */
                if (!is_p6)
                    cpu_state.eflags |= RF_FLAG;
                x86gen();
                cpu_state.eflags &= ~RF_FLAG;
                ins_fetch_fault = 0;
                /* No instructions executed at this point. */
                goto block_ended;
            }

            fetchdat = fastreadl_fetch(cs + cpu_state.pc);

            if (!cpu_state.abrt) {
                /* Temp variables for FPU exception reporting. */
                cpu_state.temp_CS = CS;
                cpu_state.temp_cs = cs;
                cpu_state.temp_pc = cpu_state.pc;

#ifdef ENABLE_386_LOG
                if (in_smm)
                    x386_dynarec_log("[%04X:%08X] %08X\n", CS, cpu_state.pc, fetchdat);
#endif
                cpu_opcode = fetchdat & 0xFF;
                fetchdat >>= 8;
                if (dbg)
                    cpu_trap = (cpu_trap & ~1) | (!!(cpu_state.flags & T_FLAG));
                else
                    cpu_trap = cpu_state.flags & T_FLAG;

                cpu_state.pc++;
                if (dbg)
                    cpu_state.eflags &= ~(RF_FLAG);
                x86_opcodes[(cpu_opcode | cpu_state.op32) & 0x3ff](fetchdat);
                if (x86_was_reset)
                    break;
            }
#ifdef ENABLE_386_LOG
            else if (in_smm)
                x386_dynarec_log("[%04X:%08X] ABRT\n", CS, cpu_state.pc);
#endif

            if (cpu_flush_pending == 1)
                cpu_flush_pending++;
            else if (cpu_flush_pending == 2) {
                cpu_flush_pending = 0;
                flushmmucache_pc();
            }

            if (cpu_end_block_after_ins)
                cpu_end_block_after_ins--;

block_ended:
            if (cpu_state.abrt) {
#ifdef ENABLE_386_LOG
                uint8_t oop    = cpu_opcode;
#endif
                flags_rebuild();
                tempi          = cpu_state.abrt & ABRT_MASK;
                cpu_state.abrt = 0;
                x86_doabrt(tempi);
                if (cpu_state.abrt) {
                    int second_abrt = cpu_state.abrt & ABRT_MASK;
                    x386_dynarec_log("Double fault - %02X\n", oop);
                    cpu_state.abrt = 0;
                    cpu_state.pc = cpu_state.oldpc;
                    x386_dynarec_log("Double fault\n");
                    x86_fault_in_delivery(tempi, second_abrt);
                    if (cpu_state.abrt) {
                        cpu_state.abrt = 0;
                        codegen_lock();
                        bql_lock();
                        softresetx86_from(SOFT_RESET_SHUTDOWN);
                        bql_unlock();
                        codegen_unlock();
                        cpu_set_edx();
#ifdef ENABLE_386_LOG
                        x386_dynarec_log("Triple fault - reset\n");
#endif
                    }
                }

                if (dbg && is386 && !x86_was_reset && ins_fetch_fault)
                    x86gen();
            } else if (new_ne) {
                flags_rebuild();

                new_ne = 0;
                oldcs = CS;
                cpu_state.oldpc = cpu_state.pc;
                x86_int(16);
            } else if (cpu_trap) {
                flags_rebuild();
                if (dbg) {
                    if (cpu_trap & 2) cpu_dr[6] |= 0x8000;
                    if (cpu_trap & 1) cpu_dr[6] |= 0x4000;
                    if (cpu_trap & 16) cpu_dr[6] |= 0x2000;
                }
                cpu_trap = 0;
                oldcs = CS;
                cpu_state.oldpc = cpu_state.pc;
                x86_int(1);
            }

            /* Beige: a P_LVL2/P_LVL3 read, or throttling. */
            if (cpu_stpclk || cpu_throttle_run) {
                cpu_clock_control_check();
                cpu_throttle_stall(ins_cycles - cycles);
            }

            if (smi_line)
                enter_smm_check(0);
            else if (NMI_TAKEABLE()) {
                oldcs = CS;
                cpu_state.oldpc = cpu_state.pc;
                x86_int(2);
                nmi_enable = 0;
#ifdef OLD_NMI_BEHAVIOR
                if (nmi_auto_clear) {
                    nmi_auto_clear = 0;
                    nmi            = 0;
                }
#else
                nmi = 0;
#endif
            } else if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins) {
                vector = x86_external_interrupt_vector();
                if (vector != -1) {
                    flags_rebuild();
                    if (msw & 1)
                        pmodeint(vector, 0);
                    else if ((vector << 2UL) + 3UL > idt.limit) {
                        /* Beyond the IDT limit: double fault on the 386 to
                           the P5, #GP on the P6 */
                        cpu_state.oldpc = cpu_state.pc;
                        x86_int(is_p6 ? 0x0d : 0x08);
                    } else {
                        if (stack32) {
                            writememw(ss, ESP - 2, cpu_state.flags);
                            writememw(ss, ESP - 4, CS);
                            writememw(ss, ESP - 6, cpu_state.pc);
                            ESP -= 6;
                        } else {
                            writememw(ss, (SP - 2) & 0xFFFF, cpu_state.flags);
                            writememw(ss, (SP - 4) & 0xFFFF, CS);
                            writememw(ss, (SP - 6) & 0xFFFF, cpu_state.pc);
                            SP -= 6;
                        }
                        addr = (vector << 2) + idt.base;
                        cpu_state.flags &= ~I_FLAG;
                        cpu_state.flags &= ~T_FLAG;
                        cpu_state.pc = readmemw(0, addr);
                        loadcs(readmemw(0, addr + 2));
                    }
                }
            }

            ins_cycles -= cycles;
            cpu_bus_retire(ins_cycles, ins_tsc);

            cycdiff = oldcyc - cycles;

            if (timetolive) {
                timetolive--;
                if (!timetolive)
                    fatal("Life expired\n");
            }

            if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
                timer_process();

#ifdef USE_GDBSTUB
            if (gdbstub_instruction())
                return;
#endif
            if (automation_int_pending) {
                bql_lock(); /* Beige: processors may run on their own threads */
                automation_int_check();
                bql_unlock();
            }
        }
    }
}

void
exec386(int32_t cycs)
{
    if (cpu_debug_regs_486)
        exec386_common(cycs, 1);
    else
        exec386_common(cycs, 0);
}
#endif /* CPU_FX */
