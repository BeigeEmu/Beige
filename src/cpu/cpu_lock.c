/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The big lock and the code lock (Info\MTTCG plan, phase 3).
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>
#ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#else
#    include <sched.h>
#endif
#include <beige/beige.h>
#include <beige/cpu_lock.h>
#include "cpu.h"
#include "cpu_smp.h"

int              cpu_lock_active;
CPU_LOCK_TLS int bql_depth;
CPU_LOCK_TLS int bql_owned;
CPU_LOCK_TLS int codegen_lock_depth;
CPU_LOCK_TLS int codegen_lock_owned;
CPU_LOCK_TLS int cpu_lock_in_turn;

static int bql_word;
static int codegen_word;

/* A test-and-test-and-set lock that yields its host core after a while:
   the holder is another processor's thread in the middle of a device
   access or a compile, which is short. */
static void
spin_acquire(int *word)
{
    int spins = 0;

    while (__atomic_exchange_n(word, 1, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(word, __ATOMIC_RELAXED)) {
            if (++spins < 200) {
#if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#elif defined(__aarch64__)
                __asm__ volatile("yield");
#endif
            } else {
#ifdef _WIN32
                SwitchToThread();
#else
                sched_yield();
#endif
            }
        }
    }
}

static void
spin_release(int *word)
{
    __atomic_store_n(word, 0, __ATOMIC_RELEASE);
}

void
bql_acquire(void)
{
    spin_acquire(&bql_word);
    bql_owned = 1;
}

void
bql_release(void)
{
    bql_owned = 0;
    spin_release(&bql_word);
}

/* Beige (MTTCG phase 4b): with processors at the same time, a processor
   finds and runs a block that is compiled and clean without the code lock
   (exec386_dynarec_dyn()), inside codegen_in_block[] set. Whoever takes the
   lock keeps such lookups out (codegen_mutating) and waits for the ones
   under way to end -- their blocks are short -- so that nothing it changes
   or frees is in use. A processor that needs the lock from inside such a
   block gives up its mark first. codegen_mutating is a count: a holder
   letting go must not let the others in while a processor runs alone
   (cpu_exclusive_begin()). */
codegen_mark_t codegen_in_block[CPU_SMP_MAX];
int            codegen_mutating __attribute__((aligned(64)));
static int     codegen_mutating_pad[15] __attribute__((unused));

static void
codegen_wait_blocks(void)
{
    int depth = -1;

    __atomic_add_fetch(&codegen_mutating, 1, __ATOMIC_SEQ_CST);
    for (int n = 0; n < CPU_SMP_MAX; n++) {
        int spins = 0;

        while (__atomic_load_n(&codegen_in_block[n].v, __ATOMIC_SEQ_CST)) {
            /* the block may be waiting for the big lock */
            if ((depth < 0) && bql_depth)
                depth = bql_drop();
            if (++spins < 2000) {
#if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#endif
            } else {
#ifdef _WIN32
                SwitchToThread();
#else
                sched_yield();
#endif
            }
        }
    }
    if (depth >= 0)
        bql_retake(depth);
}

void
codegen_lock_acquire(void)
{
    /* Inside a block (code it calls) the lock would let go of this
       processor's mark while it still runs that block, and the holder may
       then free or change it under it. Nothing does so today: this says so
       if something starts to. */
    if (cpu_atomic_active && inrecomp) {
        static int reported;

        if (!reported)
            cpu_lock_report(&reported, "code lock taken inside a block", __FILE__, __LINE__);
    }
    if (cpu_atomic_active)
        __atomic_store_n(&codegen_in_block[cpu_state.pc_index].v, 0, __ATOMIC_SEQ_CST);
    spin_acquire(&codegen_word);
    codegen_lock_owned = 1;
    if (cpu_atomic_active)
        codegen_wait_blocks();
}

void
codegen_lock_release(void)
{
    codegen_lock_owned = 0;
    if (cpu_atomic_active)
        __atomic_sub_fetch(&codegen_mutating, 1, __ATOMIC_SEQ_CST);
    spin_release(&codegen_word);
}

#ifdef _WIN32
/* Beige: TLS slot `slot` of every thread's TEB taken for this process
   (cpu_cur, cpu.h), before any other thread runs: TlsAlloc() hands out the
   lowest free slot, so the ones below it are taken on the way and given
   back. 1 when it is ours. */
int
cpu_tls_slot_reserve(int slot)
{
    DWORD taken[TLS_MINIMUM_AVAILABLE];
    int   nr  = 0;
    int   got = 0;

    while (nr < TLS_MINIMUM_AVAILABLE) {
        const DWORD i = TlsAlloc();

        if (i == TLS_OUT_OF_INDEXES)
            break;
        if (i == (DWORD) slot) {
            got = 1;
            break;
        }
        taken[nr++] = i;
        if (i > (DWORD) slot)
            break;
    }
    while (nr > 0)
        TlsFree(taken[--nr]);
    if (got)
        TlsSetValue(slot, NULL);
    return got;
}

void
cpu_tls_slot_set(int slot, uintptr_t value)
{
    TlsSetValue(slot, (void *) value);
}
#endif

int              cpu_atomic_active __attribute__((aligned(64))); /* read by every block: a line of its own */
static int       cpu_atomic_active_pad[15] __attribute__((unused));

/* Beige (MTTCG phase 4b): a locked instruction whose operand the host
   compare-and-swap cannot cover (it crosses its quadword, it is not plain
   RAM, ...) runs alone: every other processor is kept out of guest code
   (codegen_mutating: a block entry, a link, an interpreted stretch waits)
   and the ones in it are waited for. The caller keeps its own mark -- it
   is usually inside a block, which so stays its own -- and a processor
   waiting here to run alone too counts as out (cpu_excl_parked[]), or two
   at once would each wait for the other. The holder of the code lock is
   alone already. 1 when begun (pass it to cpu_exclusive_end()). */
static int              cpu_excl_word;
static codegen_mark_t   cpu_excl_parked[CPU_SMP_MAX];
static CPU_LOCK_TLS int cpu_excl_held;

static void
cpu_excl_wait_others(void)
{
    const int self = cpu_state.pc_index;

    for (int n = 0; n < CPU_SMP_MAX; n++) {
        int spins = 0;

        if (n == self)
            continue;
        while (__atomic_load_n(&codegen_in_block[n].v, __ATOMIC_SEQ_CST) && !__atomic_load_n(&cpu_excl_parked[n].v, __ATOMIC_SEQ_CST)) {
            if (++spins < 2000) {
#if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#endif
            } else {
#ifdef _WIN32
                SwitchToThread();
#else
                sched_yield();
#endif
            }
        }
    }
}

int
cpu_exclusive_begin(void)
{
    const int self = cpu_state.pc_index;
    int       depth;

    if (!cpu_atomic_active || codegen_lock_depth || cpu_excl_held)
        return 0;
    /* the others may be waiting for the big lock to leave their blocks */
    depth = bql_drop();
    __atomic_store_n(&cpu_excl_parked[self].v, 1, __ATOMIC_SEQ_CST);
    spin_acquire(&cpu_excl_word);
    __atomic_store_n(&cpu_excl_parked[self].v, 0, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&codegen_mutating, 1, __ATOMIC_SEQ_CST);
    cpu_excl_wait_others();
    bql_retake(depth);
    cpu_excl_held = 1;
    return 1;
}

void
cpu_exclusive_end(int began)
{
    if (!began)
        return;
    cpu_excl_held = 0;
    __atomic_sub_fetch(&codegen_mutating, 1, __ATOMIC_SEQ_CST);
    spin_release(&cpu_excl_word);
}

/* Let the others run meanwhile (waiting for another processor's turn to
   end, cpu_smp_park()), and be alone again after. */
int
cpu_exclusive_drop(void)
{
    const int held = cpu_excl_held;

    cpu_exclusive_end(held);
    return held;
}

void
cpu_exclusive_retake(int held)
{
    if (held)
        cpu_exclusive_begin();
}

/* Once per site: what a processor's turn reached without its lock. */
void
cpu_lock_report(int *reported, const char *what, const char *file, int line)
{
    const char *base = file;

    *reported = 1;
    for (const char *p = file; *p; p++) {
        if ((*p == '/') || (*p == '\\'))
            base = p + 1;
    }
    pclog("CPU lock: %s (%s:%i, processor %i)\n", what, base, line, cpu_smp_running());
}

/* The code lock taken with the big lock held, in a processor's turn: the
   order is the code lock first (compiling does I/O), or two threads could
   each wait for the other's. */
void
codegen_lock_order_check(const char *file, int line)
{
    static int reported;

    if (!reported)
        cpu_lock_report(&reported, "code lock taken with the big lock held", file, line);
}
