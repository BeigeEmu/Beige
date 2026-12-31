#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/mem.h>
#include <beige/mem_tso.h>
#include <beige/gdbstub.h>
#include <beige/cpu_lock.h>
#include <beige/nmi.h>
#include <beige/plat_unused.h>

#include "x86.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "386_common.h"
#include "x86_flags.h"
#include "x86_interrupt.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_rep.h"

/*do_mmut_r*() and do_mmut_w*() of an element inside a run (rep_run_room()):
  the segment bases are known not to be 0xffffffff, and pg is CR0.PG, which
  no element can change. Like them, they leave the entry used in hit and
  its virtual page in hit_page, and MMUT_UNWALKED in a64[0] when they used
  an entry.*/
#define REP_MMUT(pg, lookup, hit, hit_page, lin, a64, num, write)           \
    do {                                                                    \
        const uint32_t lin_ = (lin);                                        \
        uintptr_t      e_;                                                  \
                                                                            \
        (hit) = (uintptr_t) LOOKUP_INV;                                     \
        if ((pg) || cpu_dr_armed) {                                         \
            e_ = *(volatile uintptr_t *) &(lookup)[lin_ >> 12];             \
            if ((e_ == (uintptr_t) LOOKUP_INV) || (lin_ & ((num) - 1)))     \
                do_mmutranslate(lin_, a64, num, write);                     \
            else {                                                          \
                (hit)      = e_;                                            \
                (hit_page) = lin_ >> 12;                                    \
                (a64)[0]   = MMUT_UNWALKED;                                 \
            }                                                               \
        }                                                                   \
    } while (0)

/*One element of each REP MOVS/STOS form, written as the loop body of the
  interpreter's REP handlers in x86_ops_rep_dyn.h, for the loops below.
  Inside a run (run non-zero) the segment checks are known to pass and are
  left out. Returns non-zero if the element faulted.*/
#define REP_ELEM_OPS(size, SRC_REG, DEST_REG)                                                  \
    static __attribute__((always_inline)) __inline int                                          \
    rep_movsb_##size(x86seg *seg, int run, int pg)                                              \
    {                                                                                           \
        addr64 = addr64_2 = 0x00000000;                                                         \
        do {                                                                                    \
            uint8_t temp;                                                                       \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_READ_REP(seg);                                                        \
                CHECK_READ_REP(seg, SRC_REG, SRC_REG);                                          \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, readlookup2, mmut_hit_r, mmut_hit_r_page, seg->base + SRC_REG, &addr64, 1, 0);                  \
            } else {                                                                            \
                do_mmut_rb(seg->base, SRC_REG, &addr64);                                        \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                         \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, writelookup2, mmut_hit_w, mmut_hit_w_page, es + DEST_REG, &addr64_2, 1, 1);                     \
            } else {                                                                            \
                do_mmut_wb(es, DEST_REG, &addr64_2);                                            \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            temp = readmemb_n(seg->base, SRC_REG, addr64);                                      \
            writememb_n(es, DEST_REG, addr64_2, temp);                                          \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
    static __attribute__((always_inline)) __inline int                                          \
    rep_movsw_##size(x86seg *seg, int run, int pg)                                              \
    {                                                                                           \
        addr64a[0] = addr64a[1] = 0x00000000;                                                   \
        addr64a_2[0] = addr64a_2[1] = 0x00000000;                                               \
        do {                                                                                    \
            uint16_t temp;                                                                      \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_READ_REP(seg);                                                        \
                CHECK_READ_REP(seg, SRC_REG, SRC_REG + 1UL);                                    \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, readlookup2, mmut_hit_r, mmut_hit_r_page, seg->base + SRC_REG, addr64a, 2, 0);                  \
            } else {                                                                            \
                do_mmut_rw(seg->base, SRC_REG, addr64a);                                        \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                   \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, writelookup2, mmut_hit_w, mmut_hit_w_page, es + DEST_REG, addr64a_2, 2, 1);                     \
            } else {                                                                            \
                do_mmut_ww(es, DEST_REG, addr64a_2);                                            \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            temp = readmemw_n(seg->base, SRC_REG, addr64a);                                     \
            writememw_n(es, DEST_REG, addr64a_2, temp);                                         \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
    static __attribute__((always_inline)) __inline int                                          \
    rep_movsl_##size(x86seg *seg, int run, int pg)                                              \
    {                                                                                           \
        addr64a[0] = addr64a[1] = addr64a[2] = addr64a[3] = 0x00000000;                        \
        addr64a_2[0] = addr64a_2[1] = addr64a_2[2] = addr64a_2[3] = 0x00000000;                \
        do {                                                                                    \
            uint32_t temp;                                                                      \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_READ_REP(seg);                                                        \
                CHECK_READ_REP(seg, SRC_REG, SRC_REG + 3UL);                                    \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, readlookup2, mmut_hit_r, mmut_hit_r_page, seg->base + SRC_REG, addr64a, 4, 0);                  \
            } else {                                                                            \
                do_mmut_rl(seg->base, SRC_REG, addr64a);                                        \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                   \
            }                                                                                   \
            high_page = 0;                                                                      \
            if (run) {                                                                          \
                REP_MMUT(pg, writelookup2, mmut_hit_w, mmut_hit_w_page, es + DEST_REG, addr64a_2, 4, 1);                     \
            } else {                                                                            \
                do_mmut_wl(es, DEST_REG, addr64a_2);                                            \
            }                                                                                   \
            if (cpu_state.abrt)                                                                 \
                break;                                                                          \
                                                                                                \
            temp = readmeml_n(seg->base, SRC_REG, addr64a);                                     \
            writememl_n(es, DEST_REG, addr64a_2, temp);                                         \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
                                                                                                \
    static __attribute__((always_inline)) __inline int                                          \
    rep_stosb_##size(UNUSED(x86seg *seg), int run, UNUSED(int pg))                              \
    {                                                                                           \
        do {                                                                                    \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG);                         \
            }                                                                                   \
            writememb(es, DEST_REG, AL);                                                        \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
    static __attribute__((always_inline)) __inline int                                          \
    rep_stosw_##size(UNUSED(x86seg *seg), int run, UNUSED(int pg))                              \
    {                                                                                           \
        do {                                                                                    \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 1UL);                   \
            }                                                                                   \
            writememw(es, DEST_REG, AX);                                                        \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }                                                                                           \
    static __attribute__((always_inline)) __inline int                                          \
    rep_stosl_##size(UNUSED(x86seg *seg), int run, UNUSED(int pg))                              \
    {                                                                                           \
        do {                                                                                    \
            if (!run) {                                                                         \
                SEG_CHECK_WRITE_REP(&cpu_state.seg_es);                                         \
                CHECK_WRITE_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + 3UL);                   \
            }                                                                                   \
            writememl(es, DEST_REG, EAX);                                                       \
        } while (0);                                                                            \
        return cpu_state.abrt;                                                                  \
    }

REP_ELEM_OPS(a16, SI, DI)
REP_ELEM_OPS(a32, ESI, EDI)

/*Whether the routine would copy the element at the given offsets itself:
  aligned, with direct lookups for its pages*/
static __inline int
rep_direct(x86seg *seg, int is_stos, int shift, uint32_t src, uint32_t dst)
{
    uint32_t dst_lin = es + dst;

    if ((dst_lin & ((1 << shift) - 1)) || (writelookup2[dst_lin >> 12] == (uintptr_t) LOOKUP_INV))
        return 0;
    if (!is_stos) {
        uint32_t src_lin = seg->base + src;

        if ((src_lin & ((1 << shift) - 1)) || (readlookup2[src_lin >> 12] == (uintptr_t) LOOKUP_INV))
            return 0;
    }
    return 1;
}

/*How many elements, from the one at offset off of segment s and stepping
  down if down is set, pass the limit checks of CHECK_READ_REP and
  CHECK_WRITE_REP and neither cross a page nor wrap the offset past mask; 0
  if the first one does not. The sums are 64-bit, so the last byte of an
  element at the top of the offset space keeps its carry.*/
static __inline uint32_t
rep_room(const x86seg *s, uint32_t off, uint32_t mask, int shift, int down)
{
    const uint32_t size = 1 << shift;
    const uint64_t last = (uint64_t) off + size - 1;
    const uint32_t pos  = (s->base + off) & 0xfff;
    uint64_t       lim;
    uint64_t       page;

    if ((last > mask) || (off < s->limit_low) || (last > s->limit_high) || ((pos + size - 1) > 0xfff))
        return 0;
    if (down) {
        lim  = ((uint64_t) off - s->limit_low) >> shift;
        page = pos >> shift;
    } else {
        lim  = (((s->limit_high < mask) ? (uint64_t) s->limit_high : (uint64_t) mask) - last) >> shift;
        page = (0xfff - (pos + size - 1)) >> shift;
    }
    return (uint32_t) (((lim < page) ? lim : page) + 1);
}

/*The number of elements from the current ones that run with the checks of
  the element left out: those that stay inside both segment limits and one
  page of each side, without wrapping an offset, up to the count; 0 when a
  check that does not depend on the offset fails, a debug register is armed
  or the count is 0, for the element to run its checks itself. No element
  changes a segment, CR0 or EFLAGS.VM, so the checks hold for the run.*/
static __inline uint32_t
rep_run_room(x86seg *seg, int is_stos, int shift, uint32_t mask, uint32_t cnt, uint32_t src, uint32_t dst)
{
    const int    down = !!(cpu_state.flags & D_FLAG);
    const x86seg *s_es = &cpu_state.seg_es;
    const int    np    = (msw & 1) && !(cpu_state.eflags & VM_FLAG);
    uint32_t     n     = cnt;
    uint32_t     room;

    if (!n || cpu_dr_armed)
        return 0;
    if ((s_es->base == 0xffffffff) || SEG_NOT_WRITABLE(s_es) || (np && !(s_es->access & 0x80)))
        return 0;
    room = rep_room(s_es, dst, mask, shift, down);
    if (room < n)
        n = room;
    if (!is_stos) {
        if ((seg->base == 0xffffffff) || (np && !(seg->access & 0x80)))
            return 0;
        room = rep_room(seg, src, mask, shift, down);
        if (room < n)
            n = room;
    }
    return n;
}

/*REP MOVSD elements of a page-run, from the one at offsets src and dst, that
  go to a device whose mapping takes runs of dword writes (write_l_run): the
  device takes up to n of them in one call, and the number it took is
  returned (0 when the destination is not such a device). The element before
  translated the destination page, and nothing the device does writes guest
  memory, so the translation, and the Accessed and Dirty bits it set, hold
  for the rest of the page.*/
static __inline uint32_t
rep_movsl_block(x86seg *seg, uint32_t src, uint32_t dst, uint32_t n)
{
    const uint32_t dst_lin = es + dst;
    const uint32_t src_lin = seg->base + src;
    mem_mapping_t *map;
    uintptr_t      e;
    uint32_t       phys;

    if ((mmut_hit_w != (uintptr_t) LOOKUP_INV) || cpu_state.abrt || high_page || mem_held_num
        || ((dst_lin | src_lin) & 3) || mem_page_lookup(dst_lin >> 12))
        return 0;
    /* Beige: the mapping and the device's handler under the big lock, as
       writememll()'s (a processor's turn runs without it, cpu_lock.h). */
    BQL_SCOPE();
    if (cr0 >> 31)
        phys = ((addr64a_2[0] & ~0xfff) | (dst_lin & 0xfff)) & rammask;
    else
        phys = dst_lin & rammask;
    map = write_mapping[phys >> MEM_GRANULARITY_BITS];
    if (!map || !map->write_l || !map->write_l_run)
        return 0;
    e = *(volatile uintptr_t *) &readlookup2[src_lin >> 12];
    if (e == (uintptr_t) LOOKUP_INV)
        return 0;

    return map->write_l_run(phys, (const uint32_t *) (e + (uintptr_t) src_lin), n, map->priv);
}

/*What the translate step of a dword at lin leaves: that of a walk that would
  find w, or, with w NULL, that of the lookup entry e*/
static __inline void
rep_translated(const mem_walk_t *w, uintptr_t e, uint32_t lin, uintptr_t *hit, uint32_t *hit_page, uint32_t *a64)
{
    if (w) {
        *hit = (uintptr_t) LOOKUP_INV;
        mem_walk_again(w, lin, a64);
    } else {
        *hit      = e;
        *hit_page = lin >> 12;
        a64[0]    = MMUT_UNWALKED;
        a64[1] = a64[2] = a64[3] = 0;
    }
}

/*Up to n more REP MOVSD elements of a page-run after one that is done, the
  next at offsets src and dst, stepping by step: what the loop below does for
  each of them, except that a page behind a handler, or one of misaligned
  elements, has its page table entries looked up once (mem_walk_keep()) and
  only compared after that. Returns how many it did, with their cycles taken
  off; it stops where the loop would, and before an element it has no
  translation for. No entry is held for a page of the run (mem_held_num): the
  element before has moved it into the table. If cpu_state.abrt is set, the
  one after those faulted.
  Beige: with several processors the entries compared before each element are
  the page tables themselves, so one another processor changes meanwhile is
  walked anew, sooner than a TLB would.*/
static uint32_t
rep_movsl_again(const x86seg *seg, uint32_t src, uint32_t dst, uint32_t n, int32_t step, int32_t cycles_end, int elem_cycles)
{
    uint32_t             src_lin  = seg->base + src;
    uint32_t             dst_lin  = es + dst;
    const int            src_walk = (src_lin & 3) || (readlookup2[src_lin >> 12] == (uintptr_t) LOOKUP_INV);
    const int            dst_walk = (dst_lin & 3) || (writelookup2[dst_lin >> 12] == (uintptr_t) LOOKUP_INV);
    uint32_t             k        = 0;
    mem_walk_t           src_w;
    mem_walk_t           dst_w;
    const mem_mapping_t *map;

    if ((!src_walk && !dst_walk) || (src_walk && !mem_walk_keep(&src_w, src_lin, 0))
        || (dst_walk && !mem_walk_keep(&dst_w, dst_lin, 1)))
        return 0;

    /*Such a device takes them in one call (rep_movsl_block())*/
    map = dst_walk ? write_mapping[(dst_w.pte & rammask) >> MEM_GRANULARITY_BITS] : NULL;
    if (map && map->write_l_run)
        return 0;

    while ((k < n) && (cycles >= cycles_end) && !smi_line) {
        const uintptr_t src_e = *(volatile uintptr_t *) &readlookup2[src_lin >> 12];
        const uintptr_t dst_e = *(volatile uintptr_t *) &writelookup2[dst_lin >> 12];
        uint32_t        val;

        if (GDBSTUB_WATCHED(dst_lin))
            break;
        if (src_walk ? ((!(src_lin & 3) && (src_e != (uintptr_t) LOOKUP_INV)) || !mem_walk_holds(&src_w))
                     : (src_e == (uintptr_t) LOOKUP_INV))
            break;
        if (dst_walk ? ((!(dst_lin & 3) && (dst_e != (uintptr_t) LOOKUP_INV)) || mem_page_lookup(dst_lin >> 12) || !mem_walk_holds(&dst_w))
                     : (dst_e == (uintptr_t) LOOKUP_INV))
            break;

        rep_translated(src_walk ? &src_w : NULL, src_e, src_lin, &mmut_hit_r, &mmut_hit_r_page, addr64a);
        rep_translated(dst_walk ? &dst_w : NULL, dst_e, dst_lin, &mmut_hit_w, &mmut_hit_w_page, addr64a_2);

        val = readmeml_n(src_lin, 0, addr64a);
        map = write_mapping[(addr64a_2[0] & rammask) >> MEM_GRANULARITY_BITS];
        if (dst_walk && !(dst_lin & 3) && map && map->write_l && !cpu_state.abrt) {
            /*As writememll_no_mmut()'s: the order of stores, and the
              handler under the big lock*/
            mem_tso_store_fence();
            BQL_SCOPE();
            mem_logical_addr = dst_lin;
            map->write_l(addr64a_2[0] & rammask, val, map->priv);
        } else
            writememl_n(dst_lin, 0, addr64a_2, val);
        if (cpu_state.abrt)
            break;

        src_lin += step;
        dst_lin += step;
        cycles -= elem_cycles;
        k++;
    }
    return k;
}

/*Elements the compiled routine does not copy itself, each one as a pass of
  the interpreter's loop in x86_ops_rep_dyn.h: the element, then the steps of
  the registers, the count and the cycles. Carries on while the count is not
  zero, the cycle count is not below cycles_end, no SMI is pending and the
  next element is also one the routine would not copy, so that a string to a
  page without a direct lookup (video memory, MMIO) does not go back to the
  routine for each element. The elements go in runs (rep_run_room()) whose
  checks are made once; an element no run takes makes its own. Inside a run
  going up, REP MOVSD hands the elements that would follow with no stop
  between them to a device that takes them in one call (rep_movsl_block()),
  all but the last of them, which runs as the others did: the elements on
  each side make the translate steps, so the state after the last one is the
  same. With paging on, the other REP MOVSD elements of a run go to
  rep_movsl_again() until it takes none. Returns non-zero if an element
  faulted, with the registers left at that element.*/
#define REP_RUN_OP(name, size, CNT_REG, SRC_REG, DEST_REG, is_stos, shift, mask)                   \
    static int rep_run_##name##_##size(x86seg *seg, int32_t cycles_end)                            \
    {                                                                                              \
        const int     elem_cycles = (is_stos) ? (is486 ? 4 : 5) : (is486 ? 3 : 4);                 \
        const int32_t step        = (cpu_state.flags & D_FLAG) ? -(1 << (shift)) : (1 << (shift)); \
        const int     pg          = cr0 >> 31;                                                     \
                                                                                                   \
        for (;;) {                                                                                 \
            const uint32_t run   = rep_run_room(seg, is_stos, shift, mask, CNT_REG, SRC_REG, DEST_REG); \
            uint32_t       left  = run ? run : 1;                                                  \
            int            again = pg;                                                             \
                                                                                                   \
            do {                                                                                   \
                if (rep_##name##_##size(seg, run != 0, pg))                                        \
                    return 1;                                                                      \
                if (!(is_stos))                                                                    \
                    SRC_REG += step;                                                               \
                DEST_REG += step;                                                                  \
                CNT_REG--;                                                                         \
                cycles -= elem_cycles;                                                             \
                if (!(is_stos) && ((shift) == 2) && again && (left > 1) && CNT_REG) {              \
                    const uint32_t n = (CNT_REG < (left - 1)) ? CNT_REG : (left - 1);              \
                    const uint32_t k = rep_movsl_again(seg, SRC_REG, DEST_REG, n, step, cycles_end, elem_cycles); \
                                                                                                   \
                    SRC_REG += k * step;                                                           \
                    DEST_REG += k * step;                                                          \
                    CNT_REG -= k;                                                                  \
                    left -= k;                                                                     \
                    again = (k != 0);                                                              \
                    if (cpu_state.abrt)                                                            \
                        return 1;                                                                  \
                }                                                                                  \
                if (!CNT_REG || (cycles < cycles_end) || smi_line                                  \
                    || rep_direct(seg, is_stos, shift, SRC_REG, DEST_REG))                         \
                    return 0;                                                                      \
                if (!(is_stos) && ((shift) == 2) && run && (step > 0) && (left > 3)) {             \
                    uint32_t more = (uint32_t) (cycles - cycles_end) / elem_cycles + 1;            \
                                                                                                   \
                    if (more > (left - 1))                                                         \
                        more = left - 1;                                                           \
                    if (more > CNT_REG)                                                            \
                        more = CNT_REG;                                                            \
                    if (more > 2) {                                                                \
                        const uint32_t k = rep_movsl_block(seg, SRC_REG, DEST_REG, more - 1);      \
                                                                                                   \
                        SRC_REG += k << 2;                                                         \
                        DEST_REG += k << 2;                                                        \
                        CNT_REG -= k;                                                              \
                        cycles -= (int) k * elem_cycles;                                           \
                        left -= k;                                                                 \
                    }                                                                              \
                }                                                                                  \
            } while (--left);                                                                      \
        }                                                                                          \
    }

#define REP_RUN_OPS(size, CNT_REG, SRC_REG, DEST_REG, mask)         \
    REP_RUN_OP(movsb, size, CNT_REG, SRC_REG, DEST_REG, 0, 0, mask) \
    REP_RUN_OP(movsw, size, CNT_REG, SRC_REG, DEST_REG, 0, 1, mask) \
    REP_RUN_OP(movsl, size, CNT_REG, SRC_REG, DEST_REG, 0, 2, mask) \
    REP_RUN_OP(stosb, size, CNT_REG, SRC_REG, DEST_REG, 1, 0, mask) \
    REP_RUN_OP(stosw, size, CNT_REG, SRC_REG, DEST_REG, 1, 1, mask) \
    REP_RUN_OP(stosl, size, CNT_REG, SRC_REG, DEST_REG, 1, 2, mask)

REP_RUN_OPS(a16, CX, SI, DI, 0xffff)
REP_RUN_OPS(a32, ECX, ESI, EDI, 0xffffffff)

int (*const codegen_rep_run[2][3][2])(x86seg *seg, int32_t cycles_end) = {
    {
        { rep_run_movsb_a16, rep_run_movsb_a32 },
        { rep_run_movsw_a16, rep_run_movsw_a32 },
        { rep_run_movsl_a16, rep_run_movsl_a32 },
    },
    {
        { rep_run_stosb_a16, rep_run_stosb_a32 },
        { rep_run_stosw_a16, rep_run_stosw_a32 },
        { rep_run_stosl_a16, rep_run_stosl_a32 },
    },
};

#if defined __aarch64__ || defined _M_ARM64 || defined __amd64__ || defined _M_X64
/*The routine runs the whole instruction and leaves the guest registers and
  the cycle count in cpu_state, so they are reloaded after it. The cycle
  figures are the interpreter's, and do not change while compiled blocks
  exist. cpu_state.pc is the next instruction for an SMI raised by the last
  element, which leaves the block there.*/
static uint32_t
rep_string(ir_data_t *ir, int is_stos, int shift, uint32_t op_32, uint32_t op_pc)
{
    int      a32         = (op_32 & 0x200) ? 1 : 0;
    uint32_t seg_offset  = 0;
    uint32_t cycle_limit = (is386 && cpu_use_dynarec) ? 1000 : 100;
    uint32_t elem_cycles = is_stos ? (is486 ? 4 : 5) : (is486 ? 3 : 4);

    /*The AMD-K5 pays 4 or 5 cycles an element by the count's low bit
      (x86_ops_rep_timing.h), which one figure for every element cannot
      give, so its REP op runs in the interpreter*/
    if (is_k5)
        return 0;

    if (!is_stos) {
        seg_offset = (uint32_t) ((uintptr_t) op_ea_seg - (uintptr_t) &cpu_state);
        if (seg_offset > 0xfff)
            return 0;
    }

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    codegen_accumulate_flush(ir);
    uop_CALL_REP_STRING(ir, codegen_rep_rout[is_stos][shift][a32], seg_offset | (cycle_limit << 12) | (elem_cycles << 24));
    uop_MOV_REG_PTR(ir, IREG_ECX, &ECX);
    if (!is_stos)
        uop_MOV_REG_PTR(ir, IREG_ESI, &ESI);
    uop_MOV_REG_PTR(ir, IREG_EDI, &EDI);
    uop_MOV_REG_PTR(ir, IREG_cycles, &cpu_state._cycles);

    return op_pc;
}
#else
static uint32_t
rep_string(UNUSED(ir_data_t *ir), UNUSED(int is_stos), UNUSED(int shift), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    return 0;
}
#endif

uint32_t
ropREP_MOVSB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 0, 0, op_32, op_pc);
}
uint32_t
ropREP_MOVSW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 0, 1, op_32, op_pc);
}
uint32_t
ropREP_MOVSL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 0, 2, op_32, op_pc);
}
uint32_t
ropREP_STOSB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 1, 0, op_32, op_pc);
}
uint32_t
ropREP_STOSW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 1, 1, op_32, op_pc);
}
uint32_t
ropREP_STOSL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    return rep_string(ir, 1, 2, op_32, op_pc);
}

/*Beige (dynarec Phase 2h): REP CMPS and REP SCAS compiled as a call of a
  routine that runs the whole instruction, as the interpreter's handlers in
  x86_ops_rep_dyn.h do, without leaving the block. The elements are compared
  in host loops over runs that stay inside one page of each operand, both
  with direct lookups, aligned, inside both segment limits, without wrapping
  an offset and inside the cycle budget, so a run does exactly what the
  handler's fast path does for each of its elements (the CMPS destination and
  the SCAS operand through the read lookups, the CMPS source through the
  compare lookups, as readmem*_n2). Any other element is the handler's own,
  checks, translation and faults included. The flags are those of the last
  element compared (setsub*), the registers step per element, the cycles are
  the handler's per element, and the instruction ends at the same element on
  the cycle budget or the trap flag; it also ends early, to be restarted, on
  a pending SMI, NMI or external interrupt, checked after each run.
  BEIGE_REP_CMP_JIT=0 leaves REP CMPS/SCAS to the interpreter's handler.*/
#if defined __amd64__ || defined _M_X64
static int
codegen_rep_cmp_jit(void)
{
    static int on = -1;

    if (on < 0)
        on = (getenv("BEIGE_REP_CMP_JIT") == NULL) || (atoi(getenv("BEIGE_REP_CMP_JIT")) != 0);
    return on;
}

/*The number of elements from the current ones that a host loop compares:
  each operand (one for SCAS) aligned, in a page with a direct lookup, and
  passing the checks rep_room() makes and those of SEG_CHECK_READ and
  CHECK_READ that do not depend on the offset; 0 for the element to run
  itself*/
static __inline uint32_t
rep_cmp_room(const x86seg *seg, int is_scas, int shift, uint32_t mask, uint32_t cnt, uint32_t src, uint32_t dst)
{
    const int     down = !!(cpu_state.flags & D_FLAG);
    const x86seg *s_es = &cpu_state.seg_es;
    const int     np   = (msw & 1) && !(cpu_state.eflags & VM_FLAG);
    uint32_t      n    = cnt;
    uint32_t      room;
    uint32_t      lin;

    if (!n || cpu_dr_armed)
        return 0;
    if ((s_es->base == 0xffffffff) || (np && (((s_es->access & 10) == 8) || !(s_es->access & 0x80))))
        return 0;
    lin = s_es->base + dst;
    if ((lin & ((1 << shift) - 1)) || (readlookup2[lin >> 12] == (uintptr_t) LOOKUP_INV))
        return 0;
    room = rep_room(s_es, dst, mask, shift, down);
    if (room < n)
        n = room;
    if (!is_scas) {
        if ((seg->base == 0xffffffff) || (np && (((seg->access & 10) == 8) || !(seg->access & 0x80))))
            return 0;
        lin = seg->base + src;
        if ((lin & ((1 << shift) - 1)) || (readlookup2[1048576 | (lin >> 12)] == (uintptr_t) LOOKUP_INV))
            return 0;
        room = rep_room(seg, src, mask, shift, down);
        if (room < n)
            n = room;
    }
    return n;
}

/*Ends the instruction with elements left, for the dispatch loop to take an
  event that came meanwhile*/
static __inline int
rep_cmp_event(void)
{
    return smi_line || NMI_TAKEABLE() || cpu_trap || ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending());
}

/*One element of CMPS, as in opREP_CMPS* (x86_ops_rep_dyn.h); non-zero if it faulted*/
#    define REP_CMPS_ELEM(tag, T, n, rd_mmut, rd_mmut2, rd, rd2, setsub, a1, a2, b1, b2, CNT_REG, SRC_REG, DEST_REG) \
        static __attribute__((always_inline)) __inline int                                                  \
        rep_cmps##n##_elem_##tag(x86seg *seg, int *tempz)                                               \
        {                                                                                                   \
            T temp;                                                                                         \
            T temp2;                                                                                        \
                                                                                                            \
            addr64 = addr64_2 = 0x00000000;                                                                 \
            addr64a[0] = addr64a[1] = addr64a[2] = addr64a[3] = 0x00000000;                                 \
            addr64a_2[0] = addr64a_2[1] = addr64a_2[2] = addr64a_2[3] = 0x00000000;                         \
            SEG_CHECK_READ(&cpu_state.seg_es);                                                              \
            CHECK_READ(&cpu_state.seg_es, DEST_REG, DEST_REG + (n - 1UL));                                  \
            high_page = 0;                                                                                  \
            rd_mmut(es, DEST_REG, a1);                                                                      \
            if (cpu_state.abrt)                                                                             \
                return 1;                                                                                   \
            SEG_CHECK_READ(seg);                                                                            \
            CHECK_READ(seg, SRC_REG, SRC_REG + (n - 1UL));                                                  \
            high_page = 0;                                                                                  \
            rd_mmut2(seg->base, SRC_REG, a2);                                                               \
            if (cpu_state.abrt)                                                                             \
                return 1;                                                                                   \
            temp       = rd(es, DEST_REG, b1);                                                              \
            is_compare = 1;                                                                                 \
            temp2      = rd2(seg->base, SRC_REG, b2);                                                       \
            is_compare = 0;                                                                                 \
            if (cpu_state.flags & D_FLAG) {                                                                 \
                DEST_REG -= n;                                                                              \
                SRC_REG -= n;                                                                               \
            } else {                                                                                        \
                DEST_REG += n;                                                                              \
                SRC_REG += n;                                                                               \
            }                                                                                               \
            CNT_REG--;                                                                                      \
            cycles -= is486 ? 7 : 9;                                                                        \
            setsub(temp2, temp);                                                                            \
            *tempz = (ZF_SET()) ? 1 : 0;                                                                    \
            return 0;                                                                                       \
        }

/*One element of SCAS, as in opREP_SCAS*'s loop body, which breaks on a fault*/
#    define REP_SCAS_ELEM(tag, T, n, rdm, setsub, ACC, CNT_REG, DEST_REG)                                    \
        static __attribute__((always_inline)) __inline int                                              \
        rep_scas##n##_elem_##tag(UNUSED(x86seg *seg), int *tempz)                                   \
        {                                                                                               \
            do {                                                                                        \
                SEG_CHECK_READ_REP(&cpu_state.seg_es);                                                  \
                CHECK_READ_REP(&cpu_state.seg_es, DEST_REG, DEST_REG + (n - 1UL));                      \
                T temp = rdm(es, DEST_REG);                                                             \
                if (cpu_state.abrt)                                                                     \
                    break;                                                                              \
                                                                                                        \
                setsub(ACC, temp);                                                                      \
                *tempz = (ZF_SET()) ? 1 : 0;                                                            \
                if (cpu_state.flags & D_FLAG)                                                           \
                    DEST_REG -= n;                                                                      \
                else                                                                                    \
                    DEST_REG += n;                                                                      \
                CNT_REG--;                                                                              \
                cycles -= is486 ? 5 : 8;                                                                \
            } while (0);                                                                                \
            return cpu_state.abrt;                                                                      \
        }

#    define REP_CMP_ELEMS(tag, CNT_REG, SRC_REG, DEST_REG)                                                                      \
        REP_CMPS_ELEM(tag, uint8_t, 1, do_mmut_rb, do_mmut_rb2, readmemb_n, readmemb_n2, setsub8, &addr64, &addr64_2, addr64,  \
                      addr64_2, CNT_REG, SRC_REG, DEST_REG)                                                              \
        REP_CMPS_ELEM(tag, uint16_t, 2, do_mmut_rw, do_mmut_rw2, readmemw_n, readmemw_n2, setsub16, addr64a, addr64a_2,       \
                      addr64a, addr64a_2, CNT_REG, SRC_REG, DEST_REG)                                                    \
        REP_CMPS_ELEM(tag, uint32_t, 4, do_mmut_rl, do_mmut_rl2, readmeml_n, readmeml_n2, setsub32, addr64a, addr64a_2,       \
                      addr64a, addr64a_2, CNT_REG, SRC_REG, DEST_REG)                                                    \
        REP_SCAS_ELEM(tag, uint8_t, 1, readmemb, setsub8, AL, CNT_REG, DEST_REG)                                               \
        REP_SCAS_ELEM(tag, uint16_t, 2, readmemw, setsub16, AX, CNT_REG, DEST_REG)                                             \
        REP_SCAS_ELEM(tag, uint32_t, 4, readmeml, setsub32, EAX, CNT_REG, DEST_REG)

REP_CMP_ELEMS(a16, CX, SI, DI)
REP_CMP_ELEMS(a32, ECX, ESI, EDI)

/*The routine: imm = the CMPS source segment's offset in cpu_state (bits
  0-11) and the cycle limit (bits 12-23). Returns non-zero to leave the
  block: with cpu_state.pc set back to the instruction when elements are
  left or an element faulted, or past it (the caller's pc) for an SMI*/
#    define REP_CMP_ROUT(tag, name, T, n, shift, is_scas, fv, setsub, ACC, CNT_REG, SRC_REG, DEST_REG, mask)               \
        static int rep_##name##n##_##tag##_##fv(uint32_t imm)                                                   \
        {                                                                                                           \
            x86seg   *seg         = (x86seg *) ((uintptr_t) &cpu_state + (imm & 0xfff));                           \
            const int elem_cycles = (is_scas) ? (is486 ? 5 : 8) : (is486 ? 7 : 9);                                 \
            const int down        = !!(cpu_state.flags & D_FLAG);                                                   \
            int32_t   cycles_end  = cycles - (int32_t) ((imm >> 12) & 0xfff);                                       \
            int       tempz       = fv;                                                                             \
                                                                                                                    \
            if (cpu_trap)                                                                                           \
                cycles_end = cycles + 1; /*One element with the trap flag set*/                                     \
            while ((CNT_REG > 0) && ((fv) == tempz)) {                                                              \
                uint32_t run = rep_cmp_room(seg, is_scas, shift, mask, CNT_REG, SRC_REG, DEST_REG);                 \
                                                                                                                    \
                if (run) {                                                                                          \
                    const int32_t   c      = cycles - cycles_end;                                                   \
                    const uint32_t  budget = (c < 0) ? 1 : ((uint32_t) c / (uint32_t) elem_cycles + 1);             \
                    const uint32_t  dlin   = cpu_state.seg_es.base + DEST_REG;                                      \
                    const T        *pd     = (const T *) (readlookup2[dlin >> 12] + (uintptr_t) dlin);              \
                    const T        *ps     = pd;                                                                    \
                    const ptrdiff_t d      = down ? -1 : 1;                                                         \
                    const T         acc    = (T) ACC;                                                               \
                    uint32_t        k      = 0;                                                                     \
                    int32_t         bytes;                                                                          \
                    T               a;                                                                              \
                    T               b;                                                                              \
                                                                                                                    \
                    if (budget < run)                                                                               \
                        run = budget;                                                                               \
                    if (!(is_scas)) {                                                                               \
                        const uint32_t slin = seg->base + SRC_REG;                                                  \
                                                                                                                    \
                        ps = (const T *) (readlookup2[1048576 | (slin >> 12)] + (uintptr_t) slin);                  \
                    }                                                                                               \
                    do {                                                                                            \
                        a = *pd;                                                                                    \
                        b = (is_scas) ? acc : *ps;                                                                  \
                        k++;                                                                                        \
                        if ((a == b) != (fv))                                                                       \
                            break;                                                                                  \
                        pd += d;                                                                                    \
                        ps += d;                                                                                    \
                    } while (k < run);                                                                              \
                    bytes = (int32_t) (k * n);                                                                      \
                    if (down)                                                                                       \
                        bytes = -bytes;                                                                             \
                    if (!(is_scas))                                                                                 \
                        SRC_REG += bytes;                                                                           \
                    DEST_REG += bytes;                                                                              \
                    CNT_REG -= k;                                                                                   \
                    cycles -= (int32_t) k * elem_cycles;                                                            \
                    setsub(b, a);                                                                                   \
                    tempz = (a == b);                                                                               \
                } else if (rep_##name##n##_elem_##tag(seg, &tempz)) {                                           \
                    cpu_state.pc = cpu_state.oldpc;                                                                 \
                    return 1;                                                                                       \
                }                                                                                                   \
                if ((cycles < cycles_end) || rep_cmp_event())                                                       \
                    break;                                                                                          \
            }                                                                                                       \
            if ((CNT_REG > 0) && ((fv) == tempz)) {                                                                 \
                CPU_BLOCK_END();                                                                                    \
                cpu_state.pc = cpu_state.oldpc;                                                                     \
                return 1;                                                                                           \
            }                                                                                                       \
            return smi_line;                                                                                        \
        }

#    define REP_CMP_ROUTS(tag, CNT_REG, SRC_REG, DEST_REG, mask, fv)                                    \
        REP_CMP_ROUT(tag, cmps, uint8_t, 1, 0, 0, fv, setsub8, AL, CNT_REG, SRC_REG, DEST_REG, mask)     \
        REP_CMP_ROUT(tag, cmps, uint16_t, 2, 1, 0, fv, setsub16, AX, CNT_REG, SRC_REG, DEST_REG, mask)   \
        REP_CMP_ROUT(tag, cmps, uint32_t, 4, 2, 0, fv, setsub32, EAX, CNT_REG, SRC_REG, DEST_REG, mask)  \
        REP_CMP_ROUT(tag, scas, uint8_t, 1, 0, 1, fv, setsub8, AL, CNT_REG, SRC_REG, DEST_REG, mask)     \
        REP_CMP_ROUT(tag, scas, uint16_t, 2, 1, 1, fv, setsub16, AX, CNT_REG, SRC_REG, DEST_REG, mask)   \
        REP_CMP_ROUT(tag, scas, uint32_t, 4, 2, 1, fv, setsub32, EAX, CNT_REG, SRC_REG, DEST_REG, mask)

REP_CMP_ROUTS(a16, CX, SI, DI, 0xffff, 0)
REP_CMP_ROUTS(a16, CX, SI, DI, 0xffff, 1)
REP_CMP_ROUTS(a32, ECX, ESI, EDI, 0xffffffff, 0)
REP_CMP_ROUTS(a32, ECX, ESI, EDI, 0xffffffff, 1)

/*[SCAS][log2 element size][32-bit addressing][REPE]*/
static int (*const rep_cmp_rout[2][3][2][2])(uint32_t imm) = {
    {
        { { rep_cmps1_a16_0, rep_cmps1_a16_1 }, { rep_cmps1_a32_0, rep_cmps1_a32_1 } },
        { { rep_cmps2_a16_0, rep_cmps2_a16_1 }, { rep_cmps2_a32_0, rep_cmps2_a32_1 } },
        { { rep_cmps4_a16_0, rep_cmps4_a16_1 }, { rep_cmps4_a32_0, rep_cmps4_a32_1 } },
    },
    {
        { { rep_scas1_a16_0, rep_scas1_a16_1 }, { rep_scas1_a32_0, rep_scas1_a32_1 } },
        { { rep_scas2_a16_0, rep_scas2_a16_1 }, { rep_scas2_a32_0, rep_scas2_a32_1 } },
        { { rep_scas4_a16_0, rep_scas4_a16_1 }, { rep_scas4_a32_0, rep_scas4_a32_1 } },
    },
};

/*The call stores what the handover would: oldpc, pc past the instruction
  and the cycles so far; the order barrier writes every register back, so a
  fault or the count left at 0 sees the state before the instruction. After
  it ECX, ESI (CMPS), EDI, the four flags words and the cycle count are read
  back, and the flags op is no longer known when compiling.*/
static uint32_t
rep_cmp(ir_data_t *ir, int is_scas, int shift, int fv, uint32_t op_32, uint32_t op_pc)
{
    const int a32         = (op_32 & 0x200) ? 1 : 0;
    uint32_t  seg_offset  = 0;
    uint32_t  cycle_limit = (is386 && cpu_use_dynarec) ? 1000 : 100;

    if (!codegen_rep_cmp_jit())
        return 0;
    if (!is_scas) {
        seg_offset = (uint32_t) ((uintptr_t) op_ea_seg - (uintptr_t) &cpu_state);
        if (seg_offset > 0xfff)
            return 0;
    }

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    codegen_accumulate_flush(ir);
    uop_CALL_REP_STRING(ir, rep_cmp_rout[is_scas][shift][a32][fv], seg_offset | (cycle_limit << 12));
    uop_MOV_REG_PTR(ir, IREG_ECX, &ECX);
    if (!is_scas)
        uop_MOV_REG_PTR(ir, IREG_ESI, &ESI);
    uop_MOV_REG_PTR(ir, IREG_EDI, &EDI);
    uop_MOV_REG_PTR(ir, IREG_flags_op, &cpu_state.flags_op);
    uop_MOV_REG_PTR(ir, IREG_flags_res, &cpu_state.flags_res);
    uop_MOV_REG_PTR(ir, IREG_flags_op1, &cpu_state.flags_op1);
    uop_MOV_REG_PTR(ir, IREG_flags_op2, &cpu_state.flags_op2);
    uop_MOV_REG_PTR(ir, IREG_cycles, &cpu_state._cycles);
    codegen_flags_changed = 0;

    return op_pc;
}
#else
static uint32_t
rep_cmp(UNUSED(ir_data_t *ir), UNUSED(int is_scas), UNUSED(int shift), UNUSED(int fv), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    return 0;
}
#endif

#define ROP_REP_CMP(name, is_scas, shift, fv)                                                                        \
    uint32_t ropREP##name(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), \
                          uint32_t op_32, uint32_t op_pc)                                                            \
    {                                                                                                                \
        return rep_cmp(ir, is_scas, shift, fv, op_32, op_pc);                                                        \
    }

ROP_REP_CMP(E_CMPSB, 0, 0, 1)
ROP_REP_CMP(E_CMPSW, 0, 1, 1)
ROP_REP_CMP(E_CMPSL, 0, 2, 1)
ROP_REP_CMP(E_SCASB, 1, 0, 1)
ROP_REP_CMP(E_SCASW, 1, 1, 1)
ROP_REP_CMP(E_SCASL, 1, 2, 1)
ROP_REP_CMP(NE_CMPSB, 0, 0, 0)
ROP_REP_CMP(NE_CMPSW, 0, 1, 0)
ROP_REP_CMP(NE_CMPSL, 0, 2, 0)
ROP_REP_CMP(NE_SCASB, 1, 0, 0)
ROP_REP_CMP(NE_SCASW, 1, 1, 0)
ROP_REP_CMP(NE_SCASL, 1, 2, 0)
