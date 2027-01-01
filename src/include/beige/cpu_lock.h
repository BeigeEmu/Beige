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

/* The same, but without it while free_ holds, until BQL_SCOPE_TAKE(). */
static inline void
bql_unlock_scope_if(int *held)
{
    if (*held)
        bql_unlock();
}
#define BQL_SCOPE_UNLESS(free_) \
    int bql_scope_ __attribute__((cleanup(bql_unlock_scope_if))) = (free_) ? 0 : (bql_lock(), 1)
#define BQL_SCOPE_TAKE()    \
    do {                    \
        if (!bql_scope_) {  \
            bql_lock();     \
            bql_scope_ = 1; \
        }                   \
    } while (0)

/* Both forced inline: every block run not linked takes and lets go of the
   code lock, and GCC kept them out of line in the large dispatch loop (a
   call each, 1% of a one-processor machine's time). */
__attribute__((always_inline)) static inline void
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

__attribute__((always_inline)) static inline void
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

/* Beige (MTTCG phase 4b): with processors at the same time
   (BEIGE_SMP_THREADS=2, cpu_atomic_active), a LOCK'd instruction, and XCHG
   with memory, makes its operand atomic with a host compare-and-swap
   (cpu_atomic_run()); one that cannot runs alone instead
   (cpu_exclusive_begin()). codegen_in_block[n] is set while processor n runs
   guest code without the code lock (a compiled block, or an interpreted
   stretch); codegen_mutating counts who keeps the others out of that (code
   lock holders, a processor running alone). */
extern int              cpu_atomic_active;
typedef struct {
    int v;
    int pad[15];
} __attribute__((aligned(64))) codegen_mark_t; /* one cache line each */
extern codegen_mark_t   codegen_in_block[];
extern int              codegen_mutating;
extern int              cpu_exclusive_begin(void);
extern void             cpu_exclusive_end(int began);
extern int              cpu_exclusive_drop(void);
extern void             cpu_exclusive_retake(int held);

static inline int
cpu_atomic_opcode(uint8_t op, uint32_t fetchdat)
{
    switch (op) {
        case 0xf0:
            return 1;
        case 0x86:
        case 0x87:
            return (fetchdat & 0xc0) != 0xc0;
        case 0x26: case 0x2e: case 0x36: case 0x3e:
        case 0x64: case 0x65: case 0x66: case 0x67:
            /* one prefix before the LOCK or the XCHG */
            return ((fetchdat & 0xff) == 0xf0) || (((fetchdat & 0xfe) == 0x86) && ((fetchdat & 0xc000) != 0xc000));
        default:
            return 0;
    }
}

/* The instruction's operand made atomic with a host compare-and-swap, while
   processors run at the same time (cpu_atomic_run(), 386_dynarec.c) */
extern int cpu_atomic_run(int (*op)(uint32_t), uint32_t fetchdat);
extern int cpu_atomic_op_index(int (*op)(uint32_t));
extern int cpu_atomic_call(uint32_t fetchdat);
typedef struct {
    uint64_t runs, retries, plain;
} __attribute__((aligned(64))) cpu_atomic_count_t;
extern cpu_atomic_count_t cpu_atomic_count[]; /* per processor: no shared line */

#define CPU_DISPATCH(handler, op, fetchdat)                                       \
    do {                                                                          \
        if (UNLIKELY(cpu_atomic_active) && cpu_atomic_opcode((uint8_t) (op), (fetchdat))) \
            cpu_atomic_run((handler), (fetchdat));                                \
        else                                                                      \
            (handler)(fetchdat);                                                  \
    } while (0)

#endif /*EMU_CPU_LOCK_H*/
