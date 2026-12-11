/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          x86's memory order on a weakly ordered host (arm64), for the
 *          guest's accesses while processors run at the same time on host
 *          threads of their own (cpu_atomic_active, cpu_smp.c).
 *
 *          x86 is TSO: a load is never passed by a later load or store, a
 *          store never passes an earlier load or store; only a store may
 *          be passed by a later load. arm64 promises none of that for
 *          plain accesses. The mapping (the one FEX and others use):
 *          every guest load an acquire (LDAPR, or LDAR), every guest store
 *          a release (STLR); a release followed by an acquire may be
 *          reordered, which TSO allows. What cannot be one instruction --
 *          an access that is not naturally aligned, the C slow paths
 *          (mem.c) -- takes barriers instead: DMB ISHLD after a load, DMB
 *          ISH before a store. MFENCE and LOCK'd instructions are full
 *          barriers (DMB ISH).
 *
 *          Compiled code has its own copy of the load and store routines
 *          (codegen_backend_arm64.c); this is the C side: the interpreter's
 *          inline accesses (386_common.h), mem.c's slow paths and physical
 *          accesses, the atomic path and MFENCE.
 *
 *          Elsewhere -- x86 hosts, which are TSO themselves, and arm64
 *          with one processor or with processors taking turns, whose
 *          hand-overs are synchronized -- these are plain accesses.
 */
#ifndef EMU_MEM_TSO_H
#define EMU_MEM_TSO_H

#include <stdint.h>
#include <string.h>

#if defined(__aarch64__) || defined(_M_ARM64)
#    define MEM_TSO_HOST 1
#    ifdef __cplusplus
extern "C" {
#    endif
extern int cpu_atomic_active;
#    ifdef __cplusplus
}
#    endif
#    define MEM_TSO_ON() __builtin_expect(cpu_atomic_active, 0)
#else
#    define MEM_TSO_HOST 0
#    define MEM_TSO_ON() 0
#endif

/* A full barrier (DMB ISH): MFENCE, around LOCK'd instructions, and at the
   start of a physical access (devices against the processors). */
static __inline void
mem_tso_fence(void)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON())
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

/* After a plain load (DMB ISHLD): nothing after it goes before it. */
static __inline void
mem_tso_load_fence(void)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON())
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}

/* Before a plain store (DMB ISH): nothing before it goes after it. */
static __inline void
mem_tso_store_fence(void)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON())
        __atomic_thread_fence(__ATOMIC_RELEASE);
#endif
}

/* The guest's loads and stores through a host pointer (a lookup table's
   entry plus the address, or eal_r/eal_w). Acquire and release are single
   instructions only when aligned; eal_r/eal_w may not be. */
#if MEM_TSO_HOST
#    define MEM_TSO_LD(type, p)                                                      \
        do {                                                                         \
            if (!((uintptr_t) (p) & (sizeof(type) - 1)))                             \
                return __atomic_load_n((const type *) (p), __ATOMIC_ACQUIRE);       \
            type v_;                                                                 \
            memcpy(&v_, (const void *) (p), sizeof(type));                           \
            __atomic_thread_fence(__ATOMIC_ACQUIRE);                                 \
            return v_;                                                               \
        } while (0)
#    define MEM_TSO_ST(type, p, v)                                                   \
        do {                                                                         \
            if (!((uintptr_t) (p) & (sizeof(type) - 1))) {                           \
                __atomic_store_n((type *) (p), (v), __ATOMIC_RELEASE);               \
                return;                                                              \
            }                                                                        \
            type v_ = (v);                                                           \
            __atomic_thread_fence(__ATOMIC_RELEASE);                                 \
            memcpy((void *) (p), &v_, sizeof(type));                                 \
        } while (0)

static __attribute__((noinline, unused)) uint8_t
mem_tso_ld8_o(uintptr_t p)
{
    MEM_TSO_LD(uint8_t, p);
}
static __attribute__((noinline, unused)) uint16_t
mem_tso_ld16_o(uintptr_t p)
{
    MEM_TSO_LD(uint16_t, p);
}
static __attribute__((noinline, unused)) uint32_t
mem_tso_ld32_o(uintptr_t p)
{
    MEM_TSO_LD(uint32_t, p);
}
static __attribute__((noinline, unused)) uint64_t
mem_tso_ld64_o(uintptr_t p)
{
    MEM_TSO_LD(uint64_t, p);
}
static __attribute__((noinline, unused)) void
mem_tso_st8_o(uintptr_t p, uint8_t v)
{
    MEM_TSO_ST(uint8_t, p, v);
}
static __attribute__((noinline, unused)) void
mem_tso_st16_o(uintptr_t p, uint16_t v)
{
    MEM_TSO_ST(uint16_t, p, v);
}
static __attribute__((noinline, unused)) void
mem_tso_st32_o(uintptr_t p, uint32_t v)
{
    MEM_TSO_ST(uint32_t, p, v);
}
static __attribute__((noinline, unused)) void
mem_tso_st64_o(uintptr_t p, uint64_t v)
{
    MEM_TSO_ST(uint64_t, p, v);
}
#    undef MEM_TSO_LD
#    undef MEM_TSO_ST
#endif

static __inline uint8_t
mem_tso_ld8(uintptr_t p)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON())
        return mem_tso_ld8_o(p);
#endif
    return *(const uint8_t *) p;
}
static __inline uint16_t
mem_tso_ld16(uintptr_t p)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON())
        return mem_tso_ld16_o(p);
#endif
    return *(const uint16_t *) p;
}
static __inline uint32_t
mem_tso_ld32(uintptr_t p)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON())
        return mem_tso_ld32_o(p);
#endif
    return *(const uint32_t *) p;
}
static __inline uint64_t
mem_tso_ld64(uintptr_t p)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON())
        return mem_tso_ld64_o(p);
#endif
    return *(const uint64_t *) p;
}
static __inline void
mem_tso_st8(uintptr_t p, uint8_t v)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON()) {
        mem_tso_st8_o(p, v);
        return;
    }
#endif
    *(uint8_t *) p = v;
}
static __inline void
mem_tso_st16(uintptr_t p, uint16_t v)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON()) {
        mem_tso_st16_o(p, v);
        return;
    }
#endif
    *(uint16_t *) p = v;
}
static __inline void
mem_tso_st32(uintptr_t p, uint32_t v)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON()) {
        mem_tso_st32_o(p, v);
        return;
    }
#endif
    *(uint32_t *) p = v;
}
static __inline void
mem_tso_st64(uintptr_t p, uint64_t v)
{
#if MEM_TSO_HOST
    if (MEM_TSO_ON()) {
        mem_tso_st64_o(p, v);
        return;
    }
#endif
    *(uint64_t *) p = v;
}

#endif /* EMU_MEM_TSO_H */
