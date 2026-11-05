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

void
codegen_lock_acquire(void)
{
    spin_acquire(&codegen_word);
    codegen_lock_owned = 1;
}

void
codegen_lock_release(void)
{
    codegen_lock_owned = 0;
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
