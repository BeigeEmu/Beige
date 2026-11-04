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
#ifndef EMU_CPU_LOCK_H
#define EMU_CPU_LOCK_H

#include <stdint.h>

/* Two locks, for when each processor runs on its own host thread:

   - The big lock (BQL): everything that is not a processor -- port I/O,
     memory-mapped device handlers, the timers, the PIC/APIC bus, memory
     map changes. A processor runs guest code without it and takes it
     around each access that leaves the TLB's RAM (io.c, mem.c) and around
     the loop's machine-wide steps (timers, interrupt acknowledge, SMI,
     resets); the emulation thread holds it everywhere else.
   - The code lock: the recompiler's blocks (lookup, compile, free,
     invalidate). Compiling runs the block's instructions, which may do
     I/O, so the order is the code lock first, then the big lock, never
     the other way.

   Both are recursive per thread (a depth in TLS) and are only really taken
   while cpu_lock_active is set (two or more processors): with one, a lock
   is a thread-local count. Until the processors have threads of their own
   (phase 4) they never contend; cpu_lock_in_turn marks a processor's turn,
   and the checks below report, once per site, what a turn reaches without
   the lock it needs. */

#ifdef __cplusplus
#    define CPU_LOCK_TLS thread_local
#else
#    define CPU_LOCK_TLS _Thread_local
#endif

extern int              cpu_lock_active;
extern CPU_LOCK_TLS int bql_depth;
extern CPU_LOCK_TLS int bql_owned;
extern CPU_LOCK_TLS int codegen_lock_depth;
extern CPU_LOCK_TLS int codegen_lock_owned;
extern CPU_LOCK_TLS int cpu_lock_in_turn;

extern void bql_acquire(void);
extern void bql_release(void);
extern void codegen_lock_acquire(void);
extern void codegen_lock_release(void);
extern void cpu_lock_report(int *reported, const char *what, const char *file, int line);
extern void codegen_lock_order_check(const char *file, int line);

static inline void
bql_lock(void)
{
    if (!bql_depth++ && cpu_lock_active)
        bql_acquire();
}

static inline void
bql_unlock(void)
{
    if (!--bql_depth && bql_owned)
        bql_release();
}

/* The whole depth let go (a processor's turn about to run guest code), and
   taken back after. */
static inline int
bql_drop(void)
{
    const int d = bql_depth;

    bql_depth = 0;
    if (bql_owned)
        bql_release();
    return d;
}

static inline void
bql_retake(int d)
{
    if (d && cpu_lock_active)
        bql_acquire();
    bql_depth = d;
}

static inline void
bql_unlock_scope(int *unused)
{
    (void) unused;
    bql_unlock();
}

/* The big lock until the end of the enclosing block, every return included. */
#define BQL_SCOPE() \
    int bql_scope_ __attribute__((cleanup(bql_unlock_scope), unused)) = (bql_lock(), 0)

static inline void
codegen_lock_at(const char *file, int line)
{
    if (!codegen_lock_depth++) {
        if (cpu_lock_in_turn && bql_depth)
            codegen_lock_order_check(file, line);
        if (cpu_lock_active)
            codegen_lock_acquire();
    }
}
#define codegen_lock() codegen_lock_at(__FILE__, __LINE__)

static inline void
codegen_unlock(void)
{
    if (!--codegen_lock_depth && codegen_lock_owned)
        codegen_lock_release();
}

/* A processor's turn reaches machine state that needs the big lock. */
#define BQL_ASSERT(what)                                                                \
    do {                                                                                \
        static int bql_rep_;                                                            \
        if (cpu_lock_in_turn && !bql_depth && !bql_rep_)                                \
            cpu_lock_report(&bql_rep_, "big lock not held: " what, __FILE__, __LINE__); \
    } while (0)

/* A processor's turn changes the recompiler's blocks without the code lock. */
#define CODEGEN_LOCK_ASSERT(what)                                                         \
    do {                                                                                  \
        static int code_rep_;                                                             \
        if (cpu_lock_in_turn && !codegen_lock_depth && !code_rep_)                        \
            cpu_lock_report(&code_rep_, "code lock not held: " what, __FILE__, __LINE__); \
    } while (0)

#endif /*EMU_CPU_LOCK_H*/
