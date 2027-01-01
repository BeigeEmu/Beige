/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          More processors (up to CPU_SMP_MAX), run in turns with the
 *          first or on host threads of their own.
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
#include <beige/timer.h>
#include <beige/nmi.h>
#include "cpu_smp.h"
#include <beige/cpu_lock.h>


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
    cpu_state_t state; /* all of the processor's own (MTTCG phase 4) */

    int run_state;
    /* Woken from waiting for a STARTUP by an SMI (cpu_smp_smi_wake): RSM
       puts it back to waiting (cpu_smp_smm_left). */
    int smi_from_wait;
} cpu_smp_ctx_t;

int cpu_smp_count     = 1;
int cpu_smp_requested = 1;

/* Beige: the local APIC ID each processor takes at RESET, where the board
   wires it otherwise than processor n = ID n (the ALR 6X6: two cards of
   three, the second on APIC cluster 1). Set by the machine's init
   (cpu_smp_set_apic_ids()); machine_init_ex() goes back to n = n. */
static uint8_t cpu_smp_apic_ids[CPU_SMP_MAX];
static int     cpu_smp_apic_ids_n;

void
cpu_smp_set_apic_ids(const uint8_t *ids, int n)
{
    if ((ids == NULL) || (n < 0))
        n = 0;
    if (n > CPU_SMP_MAX)
        n = CPU_SMP_MAX;
    for (int i = 0; i < n; i++)
        cpu_smp_apic_ids[i] = ids[i];
    cpu_smp_apic_ids_n = n;
}

uint8_t
cpu_smp_apic_id(int n)
{
    if ((n >= 0) && (n < cpu_smp_apic_ids_n))
        return cpu_smp_apic_ids[n];
    return (uint8_t) n;
}

static cpu_smp_ctx_t cpu_smp_ctx[CPU_SMP_MAX];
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
    c->state = cpu_state;
}

/* Beige (MTTCG phase 4): BEIGE_SMP_THREADS, decided with the machine's
   configuration (cpu_smp_config()): each AP runs on a host thread of its
   own (386_dynarec.c), and every processor's state stays at home in
   cpu_states[n]. Without it the running processor's state is in place
   (cpu_state) and the others' in their contexts. */
int cpu_smp_threads;
int cpu_smp_mode  = CPU_SMP_MODE_TURNS;
int cpu_smp_lag   = 8;
int cpu_smp_ahead = 8;

/* Whether the processors may run at the same time (BEIGE_SMP_THREADS=2):
   none in SMM (SMRAM's visibility follows the running processor), and every
   running one with paging on, so an operating system runs them. The BIOS's
   start-up of the APs, in real mode, stays in turns: its code shares memory
   between the processors in ways only a fixed order of turns has kept
   apart so far. */
/* Beige: whether the processors run at the same time now (set by the BSP
   as it starts a period with the APs on their threads, cleared once their
   queued turns have ended), and whether one of them held an SMI back
   meanwhile (cpu_smp_smi_hold()). An SMI is taken only in turns: entering
   SMM maps SMRAM in for every processor (smram_recalc_all() changes the
   one memory map), so an AP running on meanwhile would read and write
   SMRAM where it means video memory or RAM (A0000h-BFFFFh), and the
   processor in SMM could see the map put back under it. */
int cpu_smp_together;
int cpu_smp_smi_held;

/* An SMI is pending on the running processor while the processors run at
   the same time: 1 when it must wait for turns. Its turn ends (cycles 0)
   and the next period goes to turns (cpu_smp_any_smm()), where it is
   taken. */
int
cpu_smp_smi_hold(void)
{
    if (!__atomic_load_n(&cpu_smp_together, __ATOMIC_ACQUIRE))
        return 0;
    __atomic_store_n(&cpu_smp_smi_held, 1, __ATOMIC_RELEASE);
    return 1;
}

/* SMM entered or left (non-nested) on a processor's own thread: the memory
   map now shows SMRAM as that processor sees it, which the next thread to
   start a turn compares with its own (cpu_smp_thread_enter()). Without it
   the BSP took the map an AP left in SMM at the end of its turn for its
   own, and wrote video memory into SMRAM. */
static int cpu_smp_view_smm; /* in_smm of the processor the SMRAM mapping follows */

void
cpu_smp_smm_view(int smm)
{
    cpu_smp_view_smm = smm;
}

int
cpu_smp_any_smm(void)
{
    if (__atomic_load_n(&cpu_smp_smi_held, __ATOMIC_ACQUIRE))
        return 1;
    for (int n = 0; n < cpu_smp_count; n++) {
        const cpu_state_t *s = cpu_smp_threads ? &cpu_states[n] : ((n == cpu_smp_current) ? &cpu_state : &cpu_smp_ctx[n].state);

        if (s->_in_smm)
            return 1;
        if ((cpu_smp_ctx[n].run_state == CPU_SMP_RUNNING) && !(s->CR0.l & 0x80000000))
            return 1;
    }
    return 0;
}

/* Where processor n's state is now. */
static cpu_state_t *
cpu_smp_home(int n)
{
    if (cpu_smp_threads)
        return &cpu_states[n];
    return (n == cpu_smp_current) ? &cpu_state : &cpu_smp_ctx[n].state;
}

cpu_state_t *
cpu_smp_state_of(int n)
{
    return cpu_smp_home(n);
}

/* A state copied from another processor's (the reset state is the BSP's):
   what in it belongs to the processor it came from is put right. */
static void
cpu_smp_fix_copied(cpu_state_t *s, int n)
{
    /* ea_seg points at one of the state's own segment registers: at the
       copy's, where the processor runs (its home on its own thread, the
       BSP's place when the processors take turns there). Copies come from
       the state at cpu_states[0]. */
    {
        cpu_state_t    *runs_at = cpu_smp_threads ? &cpu_states[n] : &cpu_states[0];
        const uintptr_t off     = (uintptr_t) s->ea_seg - (uintptr_t) &cpu_states[0];

        if (off < sizeof(cpu_state_t))
            s->ea_seg = (x86seg *) ((uint8_t *) runs_at + off);
        else
            s->ea_seg = &runs_at->seg_ds;
    }
    s->pc_index         = n;
    s->pc_tscp          = n ? &cpu_states[n].pc_tsc_own : &tsc;
    s->pc_timer_targetp = n ? &cpu_states[n].pc_timer_target_own : &timer_target;
    s->_irr_link_mask   = 1u << n;
    s->pc_link_from   = NULL;
    s->pc_pccache     = 0xffffffff;
    s->pc_pccache2    = (uint8_t *) 0xffffffff;
    s->_get_phys_phys = 0xffffffff;
    s->_xlat_gen      = 0; /* not the copied processor's: mem_tlb_select(n) gives it its own */
    /* Its TLB tables are put back by mem_tlb_select(n) before it runs. */
    s->_readlookup2   = NULL;
    s->_writelookup2  = NULL;
    s->_page_lookup   = NULL;
    s->_readlookup2_hi  = NULL;
    s->_writelookup2_hi = NULL;
}

static void
cpu_smp_load(const cpu_smp_ctx_t *c)
{
    cpu_state = c->state;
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

    /* cpu_s may point at a copy of the entry (cpu_bus_switch(), cpu_select_clock()). */
    for (int c = 0; cpu_f->cpus[c].cpu_type; c++) {
        if (cpu_s == &cpu_f->cpus[c])
            return cpu_smp_cpu_type_capable(cpu_f, c);
    }
    return cpu_smp_cpu_type_capable(cpu_f, cpu_effective);
}

int
cpu_smp_lab_dual(void)
{
    const char *env = getenv("BEIGE_SMP_LAB_DUAL");

    return (env != NULL) && atoi(env);
}

int
cpu_smp_machine_max(int m)
{
    const int max = machine_max_cpus(m);

    if ((max > 1) && (getenv("BEIGE_SMP_ANY_MACHINE") != NULL) && atoi(getenv("BEIGE_SMP_ANY_MACHINE")))
        return CPU_SMP_MAX;
    /* Lab: two on any board, to see whether its BIOS builds an MP table
       for them (machine.c adds an 82093AA where the board has no I/O APIC). */
    if ((max < 2) && cpu_smp_lab_dual())
        return 2;
    return max;
}

/* At each hard reset: what the settings ask for, what the machine and its
   processor allow. */
void
cpu_smp_config(void)
{
    int count = cpu_smp_requested;
    int max;

    if ((count < 1) || (machine < 0))
        count = 1;
    if (count > CPU_SMP_MAX)
        count = CPU_SMP_MAX;
    max = (machine < 0) ? 1 : cpu_smp_machine_max(machine);
    if ((count > 1) && !cpu_smp_cpu_capable()) {
        always_log("CPU: %i processors asked for; this processor takes one\n", count);
        count = 1;
    } else if (count > max) {
        always_log("CPU: %i processors asked for; this machine takes %i\n", count, max);
        count = max;
    }
    if ((max > machine_max_cpus(machine)) && (count > 1)) {
        if (machine_max_cpus(machine) < 2)
            always_log("CPU: BEIGE_SMP_LAB_DUAL: two processors on a one-processor board\n");
        else
            always_log("CPU: BEIGE_SMP_ANY_MACHINE: up to %i processors on any board that takes two\n", CPU_SMP_MAX);
    }

    if (count != cpu_smp_count)
        always_log("CPU: %i processor%s\n", count, (count > 1) ? "s" : "");
    cpu_smp_count = count;
    /* The configured mode; BEIGE_SMP_THREADS, BEIGE_SMP_LAG and
       BEIGE_SMP_AHEAD override it, for measurements. */
    if ((cpu_smp_mode < 0) || (cpu_smp_mode > CPU_SMP_MODE_MAX))
        cpu_smp_mode = CPU_SMP_MODE_TURNS;
    cpu_smp_threads = (cpu_smp_mode >= CPU_SMP_MODE_BARRIER) ? 2 : cpu_smp_mode;
    cpu_smp_lag     = (cpu_smp_mode == CPU_SMP_MODE_BARRIER) ? 0 : ((cpu_smp_mode == CPU_SMP_MODE_CONCURRENT_4) ? 4 : 8);
    cpu_smp_ahead   = cpu_smp_lag;
    if (getenv("BEIGE_SMP_THREADS") != NULL)
        cpu_smp_threads = atoi(getenv("BEIGE_SMP_THREADS"));
    if (getenv("BEIGE_SMP_LAG") != NULL)
        cpu_smp_lag = atoi(getenv("BEIGE_SMP_LAG"));
    if (getenv("BEIGE_SMP_AHEAD") != NULL)
        cpu_smp_ahead = atoi(getenv("BEIGE_SMP_AHEAD"));
    if ((count < 2) || (cpu_smp_threads < 0) || (cpu_smp_threads > 2))
        cpu_smp_threads = 0;
#if !(defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64))
    /* Only the x86-64 and arm64 backends reach the running processor's state
       from the block's caller (and arm64 keeps the guest's x86 memory order:
       mem_tso.h): elsewhere the processors take turns on the emulation
       thread. */
    if (cpu_smp_threads) {
        always_log("CPU: processors on host threads of their own need an x86-64 or arm64 host; taking turns\n");
        cpu_smp_threads = 0;
    }
#endif
    if (cpu_smp_lag < 0)
        cpu_smp_lag = 0;
    if (cpu_smp_ahead < 0)
        cpu_smp_ahead = 0;
    if (count > 1)
        always_log("CPU: processor threads mode %i (threads %i, lag %i, ahead %i)\n", cpu_smp_mode, cpu_smp_threads, cpu_smp_lag, cpu_smp_ahead);
    cpu_atomic_active = (cpu_smp_threads == 2);
    if (count > 1)
        mem_atomic_init(); /* its empty tables also stand in for a processor's _hi ones (mem.c) */
    for (int n = 0; n < CPU_SMP_MAX; n++) {
        cpu_states[n].pc_index        = n;
        cpu_smp_ctx[n].state.pc_index = n;
    }
    /* The locks are taken with two processors or more (cpu_lock.h). */
    cpu_lock_active = (count > 1) && !getenv("BEIGE_NO_CPU_LOCKS"); /* the second: for measurements */
}

int
cpu_smp_running(void)
{
    return cpu_smp_current;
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

/* Beige: whether processor n (the BSP too) is running rather than halted,
   for displays of processor activity (the ALR 6X6's front panel). Read
   without a lock: a moment's staleness does not matter there. */
int
cpu_smp_not_halted(int n)
{
    if ((n < 0) || (n >= cpu_smp_count))
        return 0;
    return !cpu_smp_home(n)->_events.halted;
}

/* Whether AP n, switched out, stopped in HLT with no SMI or INIT waiting:
   its turn would only run HLT again unless its local APIC has an interrupt
   for it (the caller asks that). */
int
cpu_smp_halted(int n)
{
    if ((n <= 0) || (n >= cpu_smp_count))
        return 0;

    {
        const cpu_state_t *s = cpu_smp_home(n);

        return s->_events.halted && !s->_events.init && !s->pc_smi_latched && !s->_smi_line &&
               !(s->_nmi && s->_nmi_enable);
    }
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

    cpu_smp_home(n)->_nmi |= apic ? 3 : 1;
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

    cpu_smp_home(n)->_smi_line = 1;
}

/* An SMI IPI to an AP waiting for a STARTUP (after INIT): it leaves the
   wait, enters SMM at its SMBASE, and RSM puts it back to waiting
   (cpu_smp_smm_left). P6 BIOSes relocate each AP's SMBASE this way -- the
   Acer X3's sends each one an SMI IPI straight after INIT and waits for its
   handler's mark (POST checkpoint 75h). Only the IPI wakes it here: the
   board's SMI still passes a waiting AP by (cpu_smp_smi_board). 1 when it
   woke. */
int
cpu_smp_smi_wake(int n)
{
    if ((n <= 0) || (n >= cpu_smp_count) || (n == cpu_smp_current) ||
        (cpu_smp_ctx[n].run_state != CPU_SMP_WAIT_SIPI))
        return 0;

    cpu_smp_park(n);
    cpu_smp_ctx[n].smi_from_wait = 1;
    cpu_smp_home(n)->_smi_line   = 1;
    cpu_smp_ctx[n].run_state     = CPU_SMP_RUNNING;
    cpu_smp_log("CPU: AP %i woken from waiting for a STARTUP by an SMI\n", n);
    return 1;
}

/* RSM (leave_smm): an AP an SMI woke from waiting for a STARTUP waits again,
   from the state RSM restored, and its turn ends there. */
void
cpu_smp_smm_left(void)
{
    const int n = cpu_smp_current;

    if ((n <= 0) || (n >= cpu_smp_count) || !cpu_smp_ctx[n].smi_from_wait)
        return;

    cpu_smp_ctx[n].smi_from_wait = 0;
    cpu_smp_ctx[n].run_state     = CPU_SMP_WAIT_SIPI;
    cpu_block_end                = 1;
    cycles                       = 0;
}

/* BEIGE_SMP_STATS: each processor's first SMM entries, and its SMBASE
   whenever it changes (the BIOS relocating it). */
void
cpu_smp_smm_entered(uint32_t base)
{
    static uint32_t last_base[CPU_SMP_MAX]; /* the SMBASE last logged, plus one */
    static uint32_t entries[CPU_SMP_MAX];
    int             n = cpu_smp_current;

    if ((getenv("BEIGE_SMP_STATS") == NULL) || (n < 0) || (n >= CPU_SMP_MAX))
        return;

    entries[n]++;
    if (((base + 1) != last_base[n]) || (entries[n] <= 4) || !(entries[n] & (entries[n] - 1))) {
        always_log("CPU %i: SMI #%u, SMBASE %08X\n", n, entries[n], base);
        last_base[n] = base + 1;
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
    /* The outgoing TLB is current as of now (mem_tlb_gen). */
    mem_tlb_leave();
    cpu_smp_save(&cpu_smp_ctx[cpu_smp_current]);
    cpu_smp_load(&cpu_smp_ctx[n]);
    cpu_smp_current = n;
    /* The block link routine's interrupt test: this processor's IRR. */
    cpu_lapic_irr_link_mask = 1u << n;
    /* Each processor keeps its own TLB tables, in place: the switch points
       cpu_state at the incoming one's, emptied if anything invalidated TLB
       entries since it last ran (mem_tlb_gen). Refilling them at every
       switch was the largest cost of two processors (page walks, about a
       tenth of the host time with both busy), and copying them in and out
       the next (about 7%). */
    mem_tlb_select(n);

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

/* Beige (MTTCG phase 4): the start and end of processor n's turn on a
   thread that runs it (cpu_cur is n there; BEIGE_SMP_THREADS): its own
   TLB, emptied if anything was invalidated since it ran, the fetch cache
   flushed, and SMRAM as it sees it. The big lock is taken for the memory
   map, if it changes. */
void
cpu_smp_thread_enter(int n)
{
    /* ea_seg must point at this processor's own segment registers: a state
       copied before the mode was known (the reset state) points at the
       BSP's. */
    {
        const uintptr_t at = (uintptr_t) cpu_state.ea_seg - (uintptr_t) cpu_states;

        if (((uintptr_t) cpu_state.ea_seg - (uintptr_t) &cpu_state) >= sizeof(cpu_state_t)) {
            if (at < CPU_SMP_MAX * sizeof(cpu_state_t))
                cpu_state.ea_seg = (x86seg *) ((uint8_t *) &cpu_state + (at % sizeof(cpu_state_t)));
            else
                cpu_state.ea_seg = &cpu_state.seg_ds;
        }
    }
    mem_tlb_select(n);
    cpu_lapic_irr_link_mask = 1u << n;
    flushmmucache_pc();
    if (in_smm != cpu_smp_view_smm) {
        bql_lock();
        smram_recalc_all(!in_smm);
        if (cpu_smm_change_hook != NULL)
            cpu_smm_change_hook(cpu_smm_change_priv);
        cpu_smp_view_smm = in_smm;
        bql_unlock();
    }
}

void
cpu_smp_thread_leave(void)
{
    mem_tlb_leave();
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
    cpu_state_t   *s;
    uint32_t       base;
    uint64_t       flushed;

    if (!cpu_smp_reset_valid)
        return;
    cpu_smp_park(n); /* not while its own thread runs it */
    s       = cpu_smp_home(n);
    base    = s->_smbase;
    flushed = s->pc_cache_flush_tsc;

    *s = cpu_smp_reset_ctx.state;
    cpu_smp_fix_copied(s, n); /* the reset state is the BSP's */
    /* RESET empties its caches, INIT keeps them (opWBINVD). */
    s->pc_cache_flush_tsc = hard ? CPU_CACHE_EMPTY : flushed;
    cpu_smp_ctx[n].run_state     = CPU_SMP_WAIT_SIPI;
    cpu_smp_ctx[n].smi_from_wait = 0;
    mem_tlb_invalidate(n);
    if (!hard)
        s->_smbase = base;
    cpu_smp_log("CPU: AP %i waits for a STARTUP\n", n);
}

/* The end of a reset of the BSP (reset_common): RESET goes to every
   processor, and so does the INIT the board raises (the keyboard
   controller, port 92h): on these boards INIT# is common to both. */
extern void lapic_index_board_reset(uint8_t index);

/* The processors the BIOS may start now: cpu_smp_lab_open(), below. */
static int cpu_smp_bios_max = CPU_SMP_MAX;
static int cpu_smp_bios_logged;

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
    cpu_smp_bios_max      = machine_max_cpus(machine);
    /* BEIGE_SMP_LAB_DUAL: the BIOS is the one being tested, so it may
       start the second processor itself. */
    if ((cpu_smp_bios_max < 2) && cpu_smp_lab_dual())
        cpu_smp_bios_max = 2;
    cpu_smp_bios_logged   = 0;
    for (int n = 1; n < cpu_smp_count; n++) {
        cpu_smp_ap_reset(n, hard);
        lapic_index_board_reset((uint8_t) n);
    }
}

/* BEIGE_SMP_ANY_MACHINE: from each reset until the BIOS has built its MP
   table, only the processors the board takes answer a STARTUP. A BIOS made
   for one AP starts its APs with a broadcast and runs them all on one stack
   (the P/I-P65UP5's: SS = CS = 5000h, SP = 0200h): three at once, as they
   run with the processors on host threads, overwrote each other's return
   addresses, and one went off into stray code. The others wait for the
   operating system, which starts each from the lab MP table on a stack of
   its own. */

void
cpu_smp_lab_open(void)
{
    cpu_smp_bios_max = CPU_SMP_MAX;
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
        cpu_smp_ap_reset(n, 0); /* in place: its home is cpu_state */
        mem_tlb_select(n);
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
    if (n >= cpu_smp_bios_max) {
        if (!(cpu_smp_bios_logged & (1 << n))) {
            cpu_smp_bios_logged |= 1 << n;
            always_log("CPU: processor %i is beyond the %i the board takes: not started until the BIOS lists it (BEIGE_SMP_ANY_MACHINE)\n", n, cpu_smp_bios_max);
        }
        return 0;
    }

    cpu_smp_park(n);
    seg          = &cpu_smp_home(n)->seg_cs;
    seg->seg     = (uint16_t) (vector << 8);
    seg->base    = (uint32_t) vector << 12;
    cpu_smp_home(n)->pc = 0;
    /* Out of RESET its caches are empty from here on, as it ran nothing
       waiting (opWBINVD); its TSC is the machine's plus its offset. */
    if (cpu_smp_home(n)->pc_cache_flush_tsc == CPU_CACHE_EMPTY)
        cpu_smp_home(n)->pc_cache_flush_tsc = tsc + cpu_smp_home(n)->pc_tsc_offset;
    c->run_state     = CPU_SMP_RUNNING;
    c->smi_from_wait = 0;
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
#ifdef USE_DYNAREC
extern uint64_t codegen_blocks_made;
#else
/* Without the recompiler there is one processor (cpu_set()): what the
   recompiler's files define for two, empty. */
uint64_t           codegen_blocks_made;
cpu_atomic_count_t cpu_atomic_count[CPU_SMP_MAX];

void
cpu_smp_park(int n)
{
    (void) n;
}
#endif
static int      cpu_smp_stats = -1;
/* Every AP's turns, and those of them that ended in HLT: a processor's load
   as it sees it (cpu_smp_turn_counts()), steadier than its halted flag read
   from another thread (HLT runs again at each block, the flag cleared). */
static volatile uint32_t cpu_smp_turns_all[CPU_SMP_MAX];
static volatile uint32_t cpu_smp_turns_halted[CPU_SMP_MAX];
static uint64_t cpu_smp_stat_turns[CPU_SMP_MAX];
static uint64_t cpu_smp_stat_halted[CPU_SMP_MAX];
static uint64_t cpu_smp_stat_ints[CPU_SMP_MAX];

void
cpu_smp_turn_done(int n, int halted, int took_int)
{
    static uint64_t bsp_turns;

    if ((n > 0) && (n < CPU_SMP_MAX)) {
        cpu_smp_turns_all[n]++;
        cpu_smp_turns_halted[n] += !!halted;
    }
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
                always_log("CPU: 5 s of host time: CPU 0 at %04X:%08X, %llu blocks made\n",
                           CS, cpu_state.pc, (unsigned long long) (codegen_blocks_made - wall_blocks));
                for (int i = 1; i < cpu_smp_count; i++)
                    always_log("CPU %i at %04X:%08X%s\n", i, cpu_smp_home(i)->seg_cs.seg, cpu_smp_home(i)->pc,
                               cpu_smp_home(i)->_events.halted ? " (halted)" : "");
                if (cpu_atomic_active) {
                    for (int i = 0; i < cpu_smp_count; i++)
                        always_log("CPU %i: %llu locked instructions made atomic, %llu run again, %llu run plainly\n", i,
                                   (unsigned long long) cpu_atomic_count[i].runs, (unsigned long long) cpu_atomic_count[i].retries,
                                   (unsigned long long) cpu_atomic_count[i].plain);
                }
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
                       cpu_smp_home(i)->seg_cs.seg, cpu_smp_home(i)->pc, (cpu_smp_home(i)->CR0.l & 1) ? " (protected)" : "");
            cpu_smp_stat_turns[i] = cpu_smp_stat_halted[i] = cpu_smp_stat_ints[i] = 0;
        }
        return;
    }

    cpu_smp_stat_turns[n]++;
    cpu_smp_stat_halted[n] += !!halted;
    cpu_smp_stat_ints[n] += took_int;
}

/* Beige: the PAUSEs processor n ran so far (it wraps; read without a lock). */
uint32_t
cpu_smp_pause_count(int n)
{
    if ((n < 0) || (n >= cpu_smp_count))
        return 0;
    return *(volatile uint32_t *) &cpu_smp_home(n)->pc_pause_count;
}

/* Beige: AP n's turns so far and those that ended halted (both wrap). */
void
cpu_smp_turn_counts(int n, uint32_t *turns, uint32_t *halted)
{
    if ((n <= 0) || (n >= CPU_SMP_MAX)) {
        *turns = *halted = 0;
        return;
    }
    *turns  = cpu_smp_turns_all[n];
    *halted = cpu_smp_turns_halted[n];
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
        mem_tlb_invalidate(i);
}
