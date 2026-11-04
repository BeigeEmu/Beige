/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A second processor, run in turns with the first.
 *
 *          The CPU core keeps one processor's state in its globals
 *          (cpu_state and the rest). Each processor here has a context
 *          holding a copy of them, and a switch swaps one context out
 *          and the other in, at a block boundary: both run on the one
 *          emulation thread, so a LOCKed instruction is atomic for free
 *          and every run is the same run again.
 *
 *          The BSP's turn moves time (the TSC, the timers). An AP's turn
 *          that follows runs in the same stretch of time, frozen at its
 *          end: the AP never sees time go backwards against the devices,
 *          and the timers never run twice for one stretch.
 *
 *          RESET reaches every processor; an AP comes out of it, and out
 *          of INIT, waiting for a STARTUP IPI (MP spec 1.4, B.4), and the
 *          STARTUP puts it in real mode at vector << 12.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/plat.h>
#include "cpu.h"
#include "x86.h"
#include "x86seg_common.h"
#include "x87_sf.h"
#include "x87.h"
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/smram.h>
#include <beige/nmi.h>
#include "cpu_smp.h"

extern uint32_t cpu_lapic_irr_link_mask; /* cpu_lapic.c, x86_interrupt.h */

#ifdef ENABLE_CPU_SMP_LOG
int cpu_smp_do_log = ENABLE_CPU_SMP_LOG;

static void
cpu_smp_log(const char *fmt, ...)
{
    va_list ap;

    if (cpu_smp_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cpu_smp_log(fmt, ...)
#endif

/* The processor's own state: everything the core keeps for the processor
   running, as opposed to the board's. What lives only inside one
   instruction (the ModR/M decode, eal_r/eal_w, oldcs...) needs no copy:
   a switch comes between blocks. The fetch cache and the TLB are flushed
   at each switch instead (they follow CR3 and the code segment). */
typedef struct cpu_smp_ctx_t {
    cpu_state_t  state;
    fpu_state_t  fpu;
    cpu_sse_t    sse;
    msr_t        msr;
    cpu_events_t events;
    uint16_t     cur_status;

    uint32_t cr2;
    uint32_t cr3;
    uint32_t cr4;
    uint32_t dr[8];
    uint32_t tr_regs[8];
    x86seg   gdt;
    x86seg   ldt;
    x86seg   idt;
    x86seg   tr;

    uint32_t use32;
    int      stack32;
    int      cpl_override;
    int      cgate16;
    int      cgate32;
    int      trap;
    int      nmi;
    int      nmi_enable;
    int      smi_latched;
    int      smm_in_hlt;
    int      smi_block;
    int      cache_int_enabled;
    int      old_paging;


    uint32_t x87_pc_off;
    uint32_t x87_op_off;
    uint16_t x87_pc_seg;
    uint16_t x87_op_seg;
    int      fpu_ferr;
    int      fpu_ignne;

    int run_state;
} cpu_smp_ctx_t;

int cpu_smp_count     = 1;
int cpu_smp_requested = 1;
int cpu_smp_current   = 0;
int cpu_smp_ap_turn   = 0;

static cpu_smp_ctx_t cpu_smp_ctx[CPU_SMP_MAX];
/* Each processor's TLB while another runs (mem_tlb_save()). */
static mem_tlb_t cpu_smp_tlb[CPU_SMP_MAX];
/* Every processor's state as RESET leaves it: the BSP's, taken at the end
   of each hard reset, before the BSP runs a single instruction. */
static cpu_smp_ctx_t cpu_smp_reset_ctx;
static int           cpu_smp_reset_valid;
/* A reset an AP's turn raised (a triple fault, the keyboard controller's
   pulse while it ran): done on the BSP once the turn is over. 1 soft,
   2 hard. */
static int cpu_smp_pending_reset;

static void
cpu_smp_save(cpu_smp_ctx_t *c)
{
    c->state      = cpu_state;
    c->fpu        = fpu_state;
    c->sse        = cpu_sse;
    c->msr        = msr;
    c->events     = cpu_events;
    c->cur_status = cpu_cur_status;

    c->cr2 = cr2;
    c->cr3 = cr3;
    c->cr4 = cr4;
    memcpy(c->dr, dr, sizeof(c->dr));
    memcpy(c->tr_regs, _tr, sizeof(c->tr_regs));
    c->gdt = gdt;
    c->ldt = ldt;
    c->idt = idt;
    c->tr  = tr;

    c->use32             = use32;
    c->stack32           = stack32;
    c->cpl_override      = cpl_override;
    c->cgate16           = cgate16;
    c->cgate32           = cgate32;
    c->trap              = trap;
    c->nmi               = nmi;
    c->nmi_enable        = nmi_enable;
    c->smi_latched       = smi_latched;
    c->smm_in_hlt        = smm_in_hlt;
    c->smi_block         = smi_block;
    c->cache_int_enabled = cpu_cache_int_enabled;
    c->old_paging        = cpu_old_paging;


    c->x87_pc_off = x87_pc_off;
    c->x87_op_off = x87_op_off;
    c->x87_pc_seg = x87_pc_seg;
    c->x87_op_seg = x87_op_seg;
    c->fpu_ferr   = fpu_ferr;
    c->fpu_ignne  = fpu_ignne;
}

static void
cpu_smp_load(const cpu_smp_ctx_t *c)
{
    /* The settings are the machine's, not the processor's. */
    const int32_t force_interpreter = cpu_force_interpreter;
    const int32_t override_dynarec  = cpu_override_dynarec;

    cpu_state      = c->state;
    fpu_state      = c->fpu;
    cpu_sse        = c->sse;
    msr            = c->msr;
    cpu_events     = c->events;
    cpu_cur_status = c->cur_status;

    cpu_force_interpreter = force_interpreter;
    cpu_override_dynarec  = override_dynarec;

    cr2 = c->cr2;
    cr3 = c->cr3;
    cr4 = c->cr4;
    memcpy(dr, c->dr, sizeof(c->dr));
    memcpy(_tr, c->tr_regs, sizeof(c->tr_regs));
    gdt = c->gdt;
    ldt = c->ldt;
    idt = c->idt;
    tr  = c->tr;

    use32                 = c->use32;
    stack32               = c->stack32;
    cpl_override          = c->cpl_override;
    cgate16               = c->cgate16;
    cgate32               = c->cgate32;
    trap                  = c->trap;
    nmi                   = c->nmi;
    nmi_enable            = c->nmi_enable;
    smi_latched           = c->smi_latched;
    smm_in_hlt            = c->smm_in_hlt;
    smi_block             = c->smi_block;
    cpu_cache_int_enabled = c->cache_int_enabled;
    cpu_old_paging        = c->old_paging;


    x87_pc_off = c->x87_pc_off;
    x87_op_off = c->x87_op_off;
    x87_pc_seg = c->x87_pc_seg;
    x87_op_seg = c->x87_op_seg;
    fpu_ferr   = c->fpu_ferr;
    fpu_ignne  = c->fpu_ignne;
}

/* Two processors only where the processor can share a bus with another:
   Intel's P54C and P55C (dual processor mode, Pentium Vol. 1, 18.3) and
   its P6 family. Settings asks this too, for a family and speed row. */
int
cpu_smp_cpu_type_capable(const cpu_family_t *family, int cpu)
{
    uint32_t type;

    if ((family == NULL) || strcmp(family->manufacturer, "Intel"))
        return 0;
    /* The 60/66 MHz P5 has no local APIC, and the OverDrives have no dual
       processor mode. */
    if (!strcmp(family->internal_name, "pentium_p5") || strstr(family->internal_name, "_od"))
        return 0;

    type = family->cpus[cpu].cpu_type;
    return (type == CPU_PENTIUM) || (type == CPU_PENTIUMMMX) || (type >= CPU_PENTIUMPRO);
}

static int
cpu_smp_cpu_capable(void)
{
    if ((cpu_f == NULL) || (cpu_s == NULL))
        return 0;

    return cpu_smp_cpu_type_capable(cpu_f, (int) (cpu_s - cpu_f->cpus));
}

/* At each hard reset: what the settings ask for, what the machine and its
   processor allow. */
void
cpu_smp_config(void)
{
    int count = cpu_smp_requested;

    if ((count < 1) || (machine < 0))
        count = 1;
    if (count > CPU_SMP_MAX)
        count = CPU_SMP_MAX;
    if ((count > 1) && (!machine_has_flags_64(machine, MACHINE_DUAL) || !cpu_smp_cpu_capable())) {
        always_log("CPU: %i processors asked for; this machine or processor takes one\n", count);
        count = 1;
    }

    if (count != cpu_smp_count)
        always_log("CPU: %i processor%s\n", count, (count > 1) ? "s" : "");
    cpu_smp_count = count;
}

int
cpu_smp_active(void)
{
    return cpu_smp_count > 1;
}

int
cpu_smp_state(int n)
{
    if ((n <= 0) || (n >= cpu_smp_count))
        return CPU_SMP_RUNNING;

    return cpu_smp_ctx[n].run_state;
}

/* Whether AP n, switched out, stopped in HLT with no SMI or INIT waiting:
   its turn would only run HLT again unless its local APIC has an interrupt
   for it (the caller asks that). */
int
cpu_smp_halted(int n)
{
    const cpu_smp_ctx_t *c;

    if ((n <= 0) || (n >= cpu_smp_count))
        return 0;

    c = &cpu_smp_ctx[n];
    return c->events.halted && !c->events.init && !c->smi_latched && !c->state._smi_line &&
           !(c->nmi && c->nmi_enable);
}

/* NMI to processor n: the APIC's (LINT1, an LVT, an NMI IPI or an I/O APIC
   NMI entry, apic set: port 70h does not gate it) or, with apic clear, the
   board's pin, which is the BSP's. Pending in its own state, as SMI is. */
void
cpu_smp_nmi_to(int n, int apic)
{
    if ((cpu_smp_count < 2) || (n == cpu_smp_current)) {
        cpu_nmi_raise_core(apic);
        return;
    }
    if ((n < 0) || (n >= cpu_smp_count) || (cpu_smp_ctx[n].run_state != CPU_SMP_RUNNING))
        return;

    cpu_smp_ctx[n].nmi |= apic ? 3 : 1;
}

/* SMI# to processor n. Its line is in its own state, in the globals while
   it runs and in its context while it does not; an AP waiting for a
   STARTUP takes none. With one processor, the processor's. */
void
cpu_smp_smi_to(int n)
{
    if ((cpu_smp_count < 2) || (n == cpu_smp_current)) {
        cpu_smi_raise_direct();
        return;
    }
    if ((n < 0) || (n >= cpu_smp_count) || (cpu_smp_ctx[n].run_state != CPU_SMP_RUNNING))
        return;

    cpu_smp_ctx[n].state._smi_line = 1;
}

/* BEIGE_SMP_STATS: each processor's first SMM entries, and its SMBASE
   whenever it changes (the BIOS relocating it). */
void
cpu_smp_smm_entered(uint32_t base)
{
    static uint32_t last_base[CPU_SMP_MAX] = { 0xffffffff, 0xffffffff };
    static uint32_t entries[CPU_SMP_MAX];
    int             n = cpu_smp_current;

    if ((getenv("BEIGE_SMP_STATS") == NULL) || (n < 0) || (n >= CPU_SMP_MAX))
        return;

    entries[n]++;
    if ((base != last_base[n]) || (entries[n] <= 4) || !(entries[n] & (entries[n] - 1))) {
        always_log("CPU %i: SMI #%u, SMBASE %08X\n", n, entries[n], base);
        last_base[n] = base;
    }
}

/* The board's SMI# (chipset, APM, ACPI): one line to every processor's pin,
   so each enters SMM, at its own SMBASE (Pentium Pro Vol. 3, 11.5; MP spec
   1.4, B.2: the BIOS relocates each processor's SMBASE at POST). */
void
cpu_smp_smi_board(void)
{
    for (int n = 0; n < cpu_smp_count; n++)
        cpu_smp_smi_to(n);
}

/* Puts processor n's state in the globals. */
void
cpu_smp_switch(int n)
{
    int was_in_smm;

    if ((n == cpu_smp_current) || (n < 0) || (n >= cpu_smp_count))
        return;

    was_in_smm = in_smm;
    cpu_smp_save(&cpu_smp_ctx[cpu_smp_current]);
    /* Each processor keeps its own TLB: the outgoing one's entries are put
       aside and the incoming one's back, unless anything invalidated TLB
       entries meanwhile (mem_tlb_gen), when it starts empty. Refilling it
       at every switch was the largest cost of two processors (page walks,
       about a tenth of the host time with both busy). */
    mem_tlb_save(&cpu_smp_tlb[cpu_smp_current]);
    cpu_smp_load(&cpu_smp_ctx[n]);
    cpu_smp_current = n;
    /* The block link routine's interrupt test: this processor's IRR. */
    cpu_lapic_irr_link_mask = 1u << n;
    mem_tlb_load(&cpu_smp_tlb[n]);

    /* The fetch cache and the recompiler's translation cache follow the
       outgoing processor's CR3 and segments. */
    flushmmucache_pc();

    /* SMRAM is visible to the processor in SMM: one going in while the
       other is out (the BIOS relocating each processor's SMBASE in turn)
       changes what memory shows. */
    if (was_in_smm != in_smm) {
        smram_recalc_all(!in_smm);
        if (cpu_smm_change_hook != NULL)
            cpu_smm_change_hook(cpu_smm_change_priv);
    }
}

/* Processor n out of RESET (hard) or INIT: the reset state, waiting for a
   STARTUP. Its local APIC went through the reset on its own side
   (lapic.c). INIT leaves SMBASE as it was (Pentium Pro Vol. 3, 11.11: only
   RESET sets it to 30000h), as the BSP's soft reset does (reset_common):
   the BIOS relocates it once at POST, and the operating system's INIT and
   STARTUP must not undo that, or the next SMI would enter SMM in ordinary
   memory at 38000h. */
static void
cpu_smp_ap_reset(int n, int hard)
{
    uint32_t base = cpu_smp_ctx[n].state._smbase;

    if (!cpu_smp_reset_valid)
        return;

    cpu_smp_ctx[n]           = cpu_smp_reset_ctx;
    cpu_smp_ctx[n].run_state = CPU_SMP_WAIT_SIPI;
    cpu_smp_tlb[n].valid     = 0;
    if (!hard)
        cpu_smp_ctx[n].state._smbase = base;
    cpu_smp_log("CPU: AP %i waits for a STARTUP\n", n);
}

/* The end of a reset of the BSP (reset_common): RESET goes to every
   processor, and so does the INIT the board raises (the keyboard
   controller, port 92h): on these boards INIT# is common to both. */
extern void lapic_index_board_reset(uint8_t index);

void
cpu_smp_board_reset(int hard)
{
    if (cpu_smp_current != 0)
        return;

    if (hard || !cpu_smp_reset_valid) {
        cpu_smp_save(&cpu_smp_reset_ctx);
        cpu_smp_reset_valid = 1;
    }

    cpu_smp_pending_reset = 0;
    for (int n = 1; n < cpu_smp_count; n++) {
        cpu_smp_ap_reset(n, hard);
        lapic_index_board_reset((uint8_t) n);
    }
}

/* An INIT IPI to processor n (lapic_delivery.c). The BSP's INIT is the
   reset path's. */
void
cpu_smp_init_signal(int n)
{
    if ((n <= 0) || (n >= cpu_smp_count))
        return;

    if (n == cpu_smp_current) {
        /* An AP sending itself INIT: the rest of its turn would run on
           from the state about to go. Its context is written at the
           switch back, so take the reset state in place. */
        cpu_smp_ctx[n].state._smbase = smbase;
        cpu_smp_ap_reset(n, 0);
        cpu_smp_load(&cpu_smp_ctx[n]);
        flushmmucache();
        return;
    }

    cpu_smp_ap_reset(n, 0);
}

/* A STARTUP IPI to processor n, waiting for one: real mode, CS = vector
   << 8, IP 0 (MP spec 1.4, B.4.2). 1 when it started. */
int
cpu_smp_startup(int n, uint8_t vector)
{
    cpu_smp_ctx_t *c;
    x86seg        *seg;

    if ((n <= 0) || (n >= cpu_smp_count) || (n == cpu_smp_current))
        return 0;

    c = &cpu_smp_ctx[n];
    if (c->run_state != CPU_SMP_WAIT_SIPI)
        return 0;

    seg          = &c->state.seg_cs;
    seg->seg     = (uint16_t) (vector << 8);
    seg->base    = (uint32_t) vector << 12;
    c->state.pc  = 0;
    c->run_state = CPU_SMP_RUNNING;
    always_log("CPU: processor %i started at %04X:0000\n", n, vector << 8);

    return 1;
}

/* A reset raised while an AP's state is in the globals (reset_common):
   it is the board's, done on the BSP at the end of the turn. 1 when it
   was taken here. */
int
cpu_smp_reset_from_ap(int hard)
{
    if (cpu_smp_current == 0)
        return 0;

    if ((hard + 1) > cpu_smp_pending_reset)
        cpu_smp_pending_reset = hard + 1;

    return 1;
}

/* BEIGE_SMP_STATS set: every 2 s of emulated time, what each AP did with
   its turns (the BSP's turns count the time); and every 5 s of host time
   where each processor is and how many blocks the recompiler made, which
   shows where a slow stretch is spent. */
extern uint64_t codegen_blocks_made;
static int      cpu_smp_stats = -1;
static uint64_t cpu_smp_stat_turns[CPU_SMP_MAX];
static uint64_t cpu_smp_stat_halted[CPU_SMP_MAX];
static uint64_t cpu_smp_stat_ints[CPU_SMP_MAX];

void
cpu_smp_turn_done(int n, int halted, int took_int)
{
    static uint64_t bsp_turns;

    if (cpu_smp_stats < 0) {
        cpu_smp_stats = getenv("BEIGE_SMP_STATS") != NULL;
        if (cpu_smp_stats)
            always_log("CPU: statistics every 2 s (BEIGE_SMP_STATS)\n");
    }
    if (!cpu_smp_stats)
        return;

    if (n == 0) {
        static uint32_t wall_last;
        static uint64_t wall_blocks;

        if (!(bsp_turns & 4095)) {
            uint32_t now = plat_get_ticks();

            if (!wall_last)
                wall_last = now;
            else if ((now - wall_last) >= 5000) {
                always_log("CPU: 5 s of host time: CPU 0 at %04X:%08X, CPU 1 at %04X:%08X%s, %llu blocks made\n",
                           CS, cpu_state.pc, cpu_smp_ctx[1].state.seg_cs.seg, cpu_smp_ctx[1].state.pc,
                           cpu_smp_ctx[1].events.halted ? " (halted)" : "",
                           (unsigned long long) (codegen_blocks_made - wall_blocks));
                wall_last   = now;
                wall_blocks = codegen_blocks_made;
            }
        }
        if (++bsp_turns < 400000)
            return;
        bsp_turns = 0;
        for (int i = 1; i < cpu_smp_count; i++) {
            const cpu_smp_ctx_t *c = &cpu_smp_ctx[i];

            always_log("CPU %i: %s, %llu turns, %llu%% halted, %llu interrupts, at %04X:%08X%s\n",
                       i, (c->run_state == CPU_SMP_RUNNING) ? "running" : "waiting for STARTUP",
                       (unsigned long long) cpu_smp_stat_turns[i],
                       cpu_smp_stat_turns[i] ? (unsigned long long) (cpu_smp_stat_halted[i] * 100 / cpu_smp_stat_turns[i]) : 0ULL,
                       (unsigned long long) cpu_smp_stat_ints[i],
                       c->state.seg_cs.seg, c->state.pc, (c->state.CR0.l & 1) ? " (protected)" : "");
            cpu_smp_stat_turns[i] = cpu_smp_stat_halted[i] = cpu_smp_stat_ints[i] = 0;
        }
        return;
    }

    cpu_smp_stat_turns[n]++;
    cpu_smp_stat_halted[n] += !!halted;
    cpu_smp_stat_ints[n] += took_int;
}

int
cpu_smp_take_pending_reset(void)
{
    int r = cpu_smp_pending_reset;

    cpu_smp_pending_reset = 0;
    return r;
}

void
cpu_smp_close(void)
{
    if (cpu_smp_current != 0)
        cpu_smp_switch(0);

    cpu_smp_reset_valid   = 0;
    cpu_smp_pending_reset = 0;
    for (int i = 0; i < CPU_SMP_MAX; i++)
        cpu_smp_tlb[i].valid = 0;
}
