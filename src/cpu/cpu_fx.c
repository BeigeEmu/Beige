/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The CPU core's second copy (MTTCG phase 4b).
 *
 *          cpu_state is *cpu_cur, the running thread's processor (cpu.h): a
 *          read of a TLS slot in every function that touches it, which cost
 *          every one-processor machine 4-7% against a fixed address. The
 *          emulation thread's processor is always cpu_states[0] -- an AP
 *          runs on a thread of its own, or in turns with its state swapped
 *          into cpu_states[0] -- so the hot CPU code (the dispatch loop and
 *          the interpreter, the opcode handlers, interrupts and segments,
 *          paging and the guest's memory accesses: CPU_FX_SOURCES in
 *          src/cpu/CMakeLists.txt) is compiled a second time with cpu_cur
 *          fixed at &cpu_states[0] (CPU_FX), every global name it defines
 *          given an _fx twin (cmake/CpuFxNames.cmake), and the emulation
 *          thread runs that copy. The data is not copied: the copy uses
 *          the slot copy's (the build stops when a copy would hold its own).
 *
 *          Compiled code is shared by every processor. With no AP on a
 *          thread of its own (one processor, or turns on one thread) it
 *          calls the CPU_FX copy too: the backend maps each call's target
 *          (cpu_fx_call_target()) and the shared routines built at start
 *          are re-pointed at each hard reset (codegen_backend_fx_update()).
 *          Otherwise it calls the slot copy, which works on any thread.
 *
 *          BEIGE_NO_FX=1 runs the slot copy alone, for measurements.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include "cpu.h"
#include "x86_ops.h"
#include "cpu_smp.h"
#include "cpu_fx.h"
#include "x87_sf.h"
#include "x87.h"

int cpu_fx_on = 1;
int cpu_fx_blocks;

/* The opcode tables the CPU_FX copy dispatches through, its twins of the
   pointers cpu_set() sets (cpu.c). */
#define CPU_FX_FN(n)
#define CPU_FX_TAB(n)
#define CPU_FX_DATA(n)
#define CPU_FX_PTR(n) const OpFn *n##_fx;
#include "cpu_fx_list.h"
#undef CPU_FX_FN
#undef CPU_FX_TAB
#undef CPU_FX_DATA
#undef CPU_FX_PTR

/* Both copies of each name, by their symbols (no header has the copy's). */
#define CPU_FX_STR2(x) #x
#define CPU_FX_STR(x)  CPU_FX_STR2(x)
#define CPU_FX_SYM(n)  CPU_FX_STR(__USER_LABEL_PREFIX__) #n
#define CPU_FX_FN(n)                                                \
    extern const char cpu_fx_s_##n[] __asm__(CPU_FX_SYM(n));       \
    extern const char cpu_fx_f_##n[] __asm__(CPU_FX_SYM(n##_fx));
#define CPU_FX_TAB(n)  CPU_FX_FN(n)
#define CPU_FX_DATA(n) CPU_FX_FN(n)
#define CPU_FX_PTR(n)
#include "cpu_fx_list.h"
#undef CPU_FX_FN
#undef CPU_FX_TAB
#undef CPU_FX_DATA
#undef CPU_FX_PTR

typedef struct cpu_fx_table_t {
    const void *slot;
    const void *fx;
    size_t      n; /* OpFn entries, for the dispatch tables compiled code calls through */
} cpu_fx_table_t;

static const cpu_fx_table_t cpu_fx_tables[] = {
#define CPU_FX_FN(n)
#define CPU_FX_TAB(n)  { cpu_fx_s_##n, cpu_fx_f_##n, sizeof(n) / sizeof(OpFn) },
#define CPU_FX_DATA(n) { cpu_fx_s_##n, cpu_fx_f_##n, 0 },
#define CPU_FX_PTR(n)
#include "cpu_fx_list.h"
#undef CPU_FX_FN
#undef CPU_FX_TAB
#undef CPU_FX_DATA
#undef CPU_FX_PTR
};

static const void *const cpu_fx_fns[][2] = {
#define CPU_FX_FN(n) { cpu_fx_s_##n, cpu_fx_f_##n },
#define CPU_FX_TAB(n)
#define CPU_FX_DATA(n)
#define CPU_FX_PTR(n)
#include "cpu_fx_list.h"
#undef CPU_FX_FN
#undef CPU_FX_TAB
#undef CPU_FX_DATA
#undef CPU_FX_PTR
};

/* A table's twin in the copy; the table itself if it has none (one the copy
   does not compile: its handlers then run as they are, correctly, at the
   slot copy's speed). */
static const OpFn *
cpu_fx_table(const OpFn *t)
{
    if (t == NULL)
        return NULL;
    for (size_t i = 0; i < (sizeof(cpu_fx_tables) / sizeof(cpu_fx_tables[0])); i++) {
        if (cpu_fx_tables[i].slot == (const void *) t)
            return (const OpFn *) cpu_fx_tables[i].fx;
    }
    return t;
}

/* The copy's pointers follow cpu.c's (cpu_set() and the FPU's choices),
   from exec386_dynarec() before every run of the copy: it is a compare
   each when nothing changed. */
void
cpu_fx_sync(void)
{
#define CPU_FX_FN(n)
#define CPU_FX_TAB(n)
#define CPU_FX_DATA(n)
#define CPU_FX_PTR(n)                         \
    {                                         \
        static const OpFn *last_##n;          \
        if ((n != last_##n) || (n##_fx == NULL && n != NULL)) { \
            n##_fx  = cpu_fx_table(n);        \
            last_##n = n;                     \
        }                                     \
    }
#include "cpu_fx_list.h"
#undef CPU_FX_FN
#undef CPU_FX_TAB
#undef CPU_FX_DATA
#undef CPU_FX_PTR
}

/* Calls compiled code makes: slot function -> its CPU_FX twin. An open
   hash, built the first time it is needed (under the code lock). */
#define CPU_FX_HASH_BITS 16
#define CPU_FX_HASH_SIZE (1 << CPU_FX_HASH_BITS)

static const void **cpu_fx_hash_key;
static const void **cpu_fx_hash_val;

static uint32_t
cpu_fx_hash(const void *p)
{
    uint64_t v = (uint64_t) (uintptr_t) p;

    v *= 0x9e3779b97f4a7c15ULL;
    return (uint32_t) (v >> (64 - CPU_FX_HASH_BITS));
}

static void
cpu_fx_hash_add(const void *slot, const void *fx)
{
    uint32_t h = cpu_fx_hash(slot);

    if ((slot == NULL) || (fx == NULL) || (slot == fx))
        return;
    for (uint32_t i = 0; i < CPU_FX_HASH_SIZE; i++, h = (h + 1) & (CPU_FX_HASH_SIZE - 1)) {
        if (cpu_fx_hash_key[h] == slot) {
            if (cpu_fx_hash_val[h] != fx)
                fatal("CPU_FX: %p has two twins (%p, %p)\n", slot, cpu_fx_hash_val[h], fx);
            return;
        }
        if (cpu_fx_hash_key[h] == NULL) {
            cpu_fx_hash_key[h] = slot;
            cpu_fx_hash_val[h] = fx;
            return;
        }
    }
    fatal("CPU_FX: call map full\n");
}

extern const sf_jit_op_t *sf_jit_lookup_fx(int (*handler)(uint32_t fetchdat));

static void
cpu_fx_hash_build(void)
{
    int n = 0;

    cpu_fx_hash_key = (const void **) calloc(CPU_FX_HASH_SIZE, sizeof(void *));
    cpu_fx_hash_val = (const void **) calloc(CPU_FX_HASH_SIZE, sizeof(void *));
    if (!cpu_fx_hash_key || !cpu_fx_hash_val)
        fatal("CPU_FX: no memory for the call map\n");
    for (size_t i = 0; i < (sizeof(cpu_fx_fns) / sizeof(cpu_fx_fns[0])); i++)
        cpu_fx_hash_add(cpu_fx_fns[i][0], cpu_fx_fns[i][1]);
    /* The handlers are static: the tables give them, entry by entry (the
       two copies of a table hold the same handlers in the same places). */
    for (size_t i = 0; i < (sizeof(cpu_fx_tables) / sizeof(cpu_fx_tables[0])); i++) {
        const OpFn *s = (const OpFn *) cpu_fx_tables[i].slot;
        const OpFn *f = (const OpFn *) cpu_fx_tables[i].fx;

        for (size_t e = 0; e < cpu_fx_tables[i].n; e++) {
            const sf_jit_op_t *so;
            const sf_jit_op_t *fo;

            cpu_fx_hash_add((const void *) s[e], (const void *) f[e]);
            /* The function a softfloat x87 handler's compiled form calls
               is static too: found by its handler */
            so = s[e] ? sf_jit_lookup(s[e]) : NULL;
            fo = f[e] ? sf_jit_lookup_fx(f[e]) : NULL;
            if (so && fo)
                cpu_fx_hash_add((const void *) so->fn, (const void *) fo->fn);
        }
    }
    for (uint32_t h = 0; h < CPU_FX_HASH_SIZE; h++)
        n += (cpu_fx_hash_key[h] != NULL);
    pclog("CPU_FX: %i calls mapped to the fixed-address copy\n", n);
}

void *
cpu_fx_call_target(void *p)
{
    uint32_t h;

    if (!cpu_fx_blocks || (p == NULL))
        return p;
    if (cpu_fx_hash_key == NULL)
        cpu_fx_hash_build();
    h = cpu_fx_hash(p);
    for (uint32_t i = 0; i < CPU_FX_HASH_SIZE; i++, h = (h + 1) & (CPU_FX_HASH_SIZE - 1)) {
        if (cpu_fx_hash_key[h] == p)
            return (void *) cpu_fx_hash_val[h];
        if (cpu_fx_hash_key[h] == NULL)
            break;
    }
    return p;
}

/* Whether compiled code may call the copy: only the emulation thread runs
   guest code (cpu_smp_config() has run: from codegen_reset() at the hard
   reset). */
int
cpu_fx_blocks_wanted(void)
{
    static int checked;

    if (!checked) {
        const char *e = getenv("BEIGE_NO_FX");

        checked = 1;
        if (e && (atoi(e) != 0)) {
            cpu_fx_on = 0;
            pclog("CPU_FX: off (BEIGE_NO_FX)\n");
        }
    }
    return cpu_fx_on && !((cpu_smp_count > 1) && cpu_smp_threads);
}
