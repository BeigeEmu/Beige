/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Memory handling and MMU.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2017-2020 Fred N. van Kempen.
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/version.h>
#include "cpu.h"
#include "cpu_smp.h"
#include "x86_ops.h"
#include "x86.h"
#include "x86seg_common.h"
#include <beige/machine.h>
#include <beige/m_xt_xi8088.h>
#include <beige/config.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/cpu_lock.h>
#include <beige/plat.h>
#include <beige/rom.h>
#include <beige/gdbstub.h>
#include <beige/thread.h>
#include <beige/mem_tso.h>
#ifdef USE_DYNAREC
#    include "codegen_public.h"
#else
#    define PAGE_MASK_SHIFT 6
#    define PAGE_MASK_MASK 63
#endif
#if (!defined(USE_DYNAREC))
#    define BLOCK_PC_INVALID 0xffffffff
#    define BLOCK_INVALID    0
#endif

/* Beige (MTTCG phase 4b): the processor's side of the memory -- paging and the
   guest's accesses through it -- is compiled a second time, with cpu_state at
   a fixed address (CPU_FX, cpu_fx.c). The rest, and all the data, is not:
   the copy uses this one's. */
#ifndef CPU_FX
mem_mapping_t ram_low_mapping;       /* 0..640K mapping */
mem_mapping_t ram_mid_mapping;       /* 640..1024K mapping */
mem_mapping_t ram_mid_mapping2;      /* 640..1024K mapping, second part, for SiS 471 in relocate mode  */
mem_mapping_t ram_remapped_mapping;  /* 640..1024K mapping */
mem_mapping_t ram_remapped_mapping2; /* 640..1024K second mapping, for SiS 471 mode */
mem_mapping_t ram_high_mapping;      /* 1024K+ mapping */
mem_mapping_t ram_split_mapping;
mem_mapping_t bios_mapping;
mem_mapping_t bios_high_mapping;

page_t  *pages;       /* RAM page table */
uint32_t pages_sz;    /* #pages in table */

uint8_t *ram;  /* the virtual RAM */
uint8_t  page_ff[4096];
uint32_t rammask;

/* IN530 INIT reset path. */
int mem_a20_reset_vector_bypass = 0;

void
mem_a20_reset_vector_bypass_once(void)
{
    mem_a20_reset_vector_bypass = 1;
}
uint32_t addr_space_size;

uint8_t *rom; /* the virtual ROM */
uint32_t biosmask;
uint32_t biosaddr;


uintptr_t  old_rl2;
#endif /* CPU_FX */

/* The translation of linear pages behind a handler (a video card's memory and
   registers), which the lookup tables never hold. As theirs, an entry stays
   until a flush, and one for writes is made by a write's walk, which set the
   dirty bit. Only pages that any CPL may write, so that a hit needs no check
   of CPL or CR0.WP. The access still goes to the handler. */
#define MEM_HP_ENTRIES 64
#define MEM_HP_VALID   0x00100000
/* A card's register blocks lie at powers of two from each other. */
#define MEM_HP_INDEX(addr) ((((addr) >> 12) ^ ((addr) >> 18)) & (MEM_HP_ENTRIES - 1))

typedef struct mem_hp_entry_t {
    uint32_t tag;  /* linear page | MEM_HP_VALID */
    uint32_t phys; /* bus page */
} mem_hp_entry_t;

/* Beige: each processor's TLB (Info\MTTCG plan, phase 2): its lookup tables
   (readlookup2, writelookup2, page_lookup: pointers in cpu_state, macros in
   cpu.h, so C code and the compiled code reach the running processor's)
   and the rings of the entries filled in them. The BSP's tables are static;
   an AP's are allocated when it first runs. A switch is a pointer change
   (mem_tlb_select()). */
typedef struct mem_tlb_t {
    uintptr_t *read;       /* readlookup2: 2 << 20 entries, set 1 from 1048576 */
    uintptr_t *write;      /* writelookup2 */
    page_t   **page;       /* page_lookup */
    /* Upstream PR 8996 (entries held out of the tables while in ring 3,
       mem_held_*()), per processor here: per page (read: per set), the
       slot + 1 of the entry held (2 << 20 and 1 << 20 entries), then per
       slot whether it holds one and what it holds. */
    uint16_t  *rl_held;    /* readlookup_held */
    uint16_t  *wl_held;    /* writelookup_held */
    /* Upstream PR 8996 (code fetches through the read table), per
       processor here: whether a code fetch may take the read entry of each
       page (1 << 20 entries, set 0 only). */
    /* Upstream PR 9314 (readlookup_flags[]), per processor here: what each
       read entry may be used for besides reads (READLOOKUP_FETCH: a code
       fetch may take it; READLOOKUP_MOVED: its RAM page is not its bus page,
       so get_phys() walks), 1 << 20 entries, set 0 only. */
    uint8_t   *rl_fetch;   /* readlookup_flags (cpu_state, mem_tlb_point()) */
    int        rl[512];    /* readlookup: the read ring, 256 a set */
    int        rl_next[2]; /* readlnext */
    int        rl_used[2]; /* readl_used: slots filled since the last flush */
    int        wl[256];    /* writelookup */
    int        wl_next;    /* writelnext */
    int        wl_used;    /* writel_used */
    uint32_t   gen;        /* mem_tlb_gen when the processor last ran */
    int        stale;      /* to be emptied before it runs again */
    /* Upstream PR 8707 (flushmmucache_ring3()), per processor here: whether
       ring 3 may use each entry, the slots of those it may not use added
       since the last flush (one more than the size: overflowed), and the
       page and user/writable bits of this processor's last page walk. */
    uint8_t    rl_ring3[512];
    uint8_t    wl_ring3[256];
    uint16_t   rl_ring0[512];
    int        rl_ring0_num;
    uint8_t    wl_ring0[256];
    int        wl_ring0_num;
    uint32_t   walk_page;
    uint32_t   walk_flags;
    uint32_t   walk_prev_page;  /* mmu_walk_prev_page: the walk before the last */
    uint32_t   walk_prev_flags; /* mmu_walk_prev_flags */
    uint64_t   walk_frame;      /* mmu_walk_frame: the bus page of the last walk */
    uint64_t   walk_prev_frame; /* mmu_walk_prev_frame */
    uint8_t    rl_held_slot[512];
    uint8_t    wl_held_slot[256];
    uintptr_t  rl_held_ptr[512];
    uintptr_t  wl_held_ptr[256];
    page_t    *wl_held_page[256];
    uint16_t   held_list[64]; /* mem_held_list: the held slots (write slots from 512) */
    int        held_list_num; /* mem_held_list_num */
    int        held_mode;     /* mem_held_mode */
    uintptr_t  held_hit;      /* mem_held_hit */
    /* Upstream PR 8917 (mem_flush_write_page()), per processor here, as the
       write ring it describes: a bit for each wl[] slot that may be in use,
       so that mem_flush_write_page() visits only those (set when a slot is
       filled; a slot emptied elsewhere keeps its bit until
       mem_flush_write_page() or a flush of the whole ring finds it empty).
       Then a bit for each 4 KiB page that mem_flush_write_page() may find
       an entry of this processor to change for: wl_direct by the RAM page a
       writelookup2[] or held pointer writes, set where such a pointer is
       made, and wl_tracked by the page a page_lookup[] or held page entry
       points to. Every such pointer or entry made since
       mem_flush_write_page() last went through the page has its bit; one it
       went through is in the form it leaves, which it would not change
       again. Only the processor itself sets or clears them; a bit left set
       costs only a scan. */
    uint64_t   wl_used_bits[4];        /* writelookup_used */
    uint64_t   wl_direct[1 << 14];     /* writelookup_direct */
    uint64_t   wl_tracked[1 << 14];    /* writelookup_tracked */
    /* The pages behind a handler, [0] for reads and [1] for writes, and
       whether any entry was made since the last flush. They go with the
       read and the write table: whatever empties one of those empties its
       half here, also when another processor asked for it (stale). */
    mem_hp_entry_t hp[2][MEM_HP_ENTRIES]; /* mem_hp */
    int            hp_used[2];            /* mem_hp_used */
    /* readlookup2_hi and writelookup2_hi (LOOKUP_HI_FIRST, mem.h): NULL until
       a compiled access uses such a table (mem_lookup_hi_start()), so DOS
       programs need not pay for them. 1 << 20 entries each. */
    uintptr_t *read_hi;
    uintptr_t *write_hi;
} mem_tlb_t;

#ifdef CPU_FX
extern mem_tlb_t mem_tlbs[CPU_SMP_MAX];
extern int       mem_a20_reset_vector_bypass;
extern int       cachesize;
#else
static uintptr_t mem_tlb0_read[2097152];
static uintptr_t mem_tlb0_write[1048576];
static page_t   *mem_tlb0_page[1048576];
static uint16_t  mem_tlb0_rl_held[2097152];
static uint16_t  mem_tlb0_wl_held[1048576];
static uint8_t   mem_tlb0_rl_fetch[1048576];

mem_tlb_t  mem_tlbs[CPU_SMP_MAX] = { { mem_tlb0_read, mem_tlb0_write, mem_tlb0_page, mem_tlb0_rl_held, mem_tlb0_wl_held, mem_tlb0_rl_fetch } };
#endif
/* The running processor's: its number is in cpu_state (phase 4). */
#define mem_tlb (&mem_tlbs[cpu_state.pc_index])

/* Beige: a thread that runs a processor (the emulation thread, or an AP's
   turn on its own thread), where the processor's own state is cpu_state;
   upstream's is_cpu_thread. */
#define mem_on_cpu_thread() (is_cpu_thread || cpu_lock_in_turn)

#define readlookup  (mem_tlb->rl)
#define readlnext   (mem_tlb->rl_next)
#define readl_used  (mem_tlb->rl_used)
#define writelookup (mem_tlb->wl)
#define writelnext  (mem_tlb->wl_next)
#define writel_used (mem_tlb->wl_used)
#define readlookup_ring3      (mem_tlb->rl_ring3)
#define writelookup_ring3     (mem_tlb->wl_ring3)
#define readlookup_ring0      (mem_tlb->rl_ring0)
#define readlookup_ring0_num  (mem_tlb->rl_ring0_num)
#define writelookup_ring0     (mem_tlb->wl_ring0)
#define writelookup_ring0_num (mem_tlb->wl_ring0_num)
#define mmu_walk_page         (mem_tlb->walk_page)
#define mmu_walk_flags        (mem_tlb->walk_flags)
#define mmu_walk_prev_page    (mem_tlb->walk_prev_page)
#define mmu_walk_prev_flags   (mem_tlb->walk_prev_flags)
#define mmu_walk_frame        (mem_tlb->walk_frame)
#define mmu_walk_prev_frame   (mem_tlb->walk_prev_frame)
#define readlookup_held       (mem_tlb->rl_held)
#define writelookup_held      (mem_tlb->wl_held)
#define readlookup_held_slot  (mem_tlb->rl_held_slot)
#define writelookup_held_slot (mem_tlb->wl_held_slot)
#define readlookup_held_ptr   (mem_tlb->rl_held_ptr)
#define writelookup_held_ptr  (mem_tlb->wl_held_ptr)
#define writelookup_held_page (mem_tlb->wl_held_page)
#define mem_held_list         (mem_tlb->held_list)
#define mem_held_list_num     (mem_tlb->held_list_num)
#define mem_held_mode         (mem_tlb->held_mode)
#define mem_held_hit          (mem_tlb->held_hit)
#define writelookup_used      (mem_tlb->wl_used_bits)
#define writelookup_direct    (mem_tlb->wl_direct)
#define writelookup_tracked   (mem_tlb->wl_tracked)
#define mem_hp                (mem_tlb->hp)
#define mem_hp_used           (mem_tlb->hp_used)

/* Every change of a lookup2 entry goes through these, which make it in the
   processor's _hi tables too. A read index from 1048576 up is the compare
   set. Within a host-atomic instruction readlookup2 and writelookup2 are the
   empty tables: nothing goes into the _hi ones then either. */
static __inline void
readlookup2_set(uint32_t index, uintptr_t ptr)
{
#ifdef LOOKUP_HI_FIRST
    if ((mem_tlb->read_hi != NULL) && ((index - LOOKUP_HI_FIRST) < (1048576 - LOOKUP_HI_FIRST)) && (readlookup2 == mem_tlb->read))
        mem_tlb->read_hi[index] = ptr;
#endif
    readlookup2[index] = ptr;
}

static __inline void
readlookup2_clear(uint32_t index)
{
    readlookup2[index] = LOOKUP_INV;
#ifdef LOOKUP_HI_FIRST
    if ((mem_tlb->read_hi != NULL) && (index < 1048576))
        mem_tlb->read_hi[index] = LOOKUP_INV;
#endif
}

static __inline void
writelookup2_set(uint32_t page, uintptr_t ptr)
{
#ifdef LOOKUP_HI_FIRST
    if ((mem_tlb->write_hi != NULL) && (page >= LOOKUP_HI_FIRST) && (writelookup2 == mem_tlb->write))
        mem_tlb->write_hi[page] = ptr;
#endif
    writelookup2[page] = ptr;
}

static __inline void
writelookup2_clear(uint32_t page)
{
    writelookup2[page] = LOOKUP_INV;
#ifdef LOOKUP_HI_FIRST
    if (mem_tlb->write_hi != NULL)
        mem_tlb->write_hi[page] = LOOKUP_INV;
#endif
}

#define WL_TEST(map, pg)  ((map)[(pg) >> 6] & ((uint64_t) 1 << ((pg) & 63)))
#define WL_SET(map, pg)   ((map)[(pg) >> 6] |= ((uint64_t) 1 << ((pg) & 63)))
#define WL_CLEAR(map, pg) ((map)[(pg) >> 6] &= ~((uint64_t) 1 << ((pg) & 63)))

#ifndef CPU_FX



int shadowbios = 0;
int shadowbios_write;
int readlnum  = 0;
int writelnum = 0;
int cachesize = 256;


int mem_a20_key     = 0;
int mem_a20_alt     = 0;
int mem_a20_chipset = 0;
int mem_a20_state   = 0;

int mmuflush        = 0;
/* Beige: bumped by every flush of the lookup tables (flushmmucache*): an A20
   change, a memory mapping recalculated, SMRAM or shadowing switched. The
   recompiler's compiled IN and OUT leave the block when a port access
   changed it (dynarec_io_call, 386_dynarec_ops.c). */
uint32_t mem_map_gen = 0;

static void mem_xlat_bump(void); /* Beige (Phase 4a) */
#ifdef USE_DYNAREC
extern void codegen_link_xlat_wrap(void); /* codegen_block.c */
#endif

uint64_t *byte_dirty_mask;
uint64_t *byte_code_present_mask;

uint32_t purgable_page_list_head = 0;
int      purgeable_page_count    = 0;


mem_mapping_t        *read_mapping[MEM_MAPPINGS_NO];
mem_mapping_t        *write_mapping[MEM_MAPPINGS_NO];

uint8_t              *_mem_exec[MEM_MAPPINGS_NO];

/* Moves on whenever the map is rebuilt: a pointer mem_phys_ptr gave holds
   while it is unchanged. */
_Atomic uint32_t mem_mapping_gen;
uint32_t         mem_mapping_seq;

/* Device threads (a video card's FIFO or command processor) rebuild their
   own mappings from their own threads, so two rebuilds can run at once.
   Their slot walks must not interleave. */
static mutex_t *mem_mapping_mutex;

static mem_mapping_t *base_mapping;
static mem_mapping_t *last_mapping;
static mem_mapping_t *read_mapping_bus[MEM_MAPPINGS_NO];
static mem_mapping_t *write_mapping_bus[MEM_MAPPINGS_NO];
static uint8_t       _mem_wp[MEM_MAPPINGS_NO];
static uint8_t       _mem_wp_bus[MEM_MAPPINGS_NO];
static mem_state_t    _mem_state[MEM_MAPPINGS_NO];
static uint32_t       remap_start_addr;
static uint32_t       remap_start_addr2;
static size_t         ram_size = 0;

/* The bytes of guest RAM behind ram[]. */
size_t
mem_ram_size(void)
{
    return ram_size;
}

#ifdef ENABLE_MEM_LOG
int mem_do_log = ENABLE_MEM_LOG;

static void
mem_log(const char *fmt, ...)
{
    va_list ap;

    if (mem_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define mem_log(fmt, ...)
#endif

int
mem_addr_is_ram(uint32_t addr)
{
    const mem_mapping_t *mapping = read_mapping[addr >> MEM_GRANULARITY_BITS];

    return (mapping == &ram_low_mapping) || (mapping == &ram_high_mapping) || (mapping == &ram_mid_mapping) ||
           (mapping == &ram_mid_mapping2) || (mapping == &ram_remapped_mapping);
}

/* Beige (MTTCG phase 4b): an invalidation of TLB entries, made in the
   running processor's own tables, reaches the others' as a flag each
   honours when it next enters a turn (mem_tlb_select()): with processors
   on threads of their own, a counter compared at a switch would miss one
   made while the other ran. */
static void
mem_tlb_others_stale(void)
{
    mem_tlb_gen++;
    for (int n = 0; n < CPU_SMP_MAX; n++) {
        if (n != cpu_state.pc_index)
            __atomic_store_n(&mem_tlbs[n].stale, 1, __ATOMIC_RELEASE);
    }
}

/* Beige: one processor's TLB emptied whole, tables and rings. */
static void
mem_tlb_reset(mem_tlb_t *t)
{
    mem_xlat_bump();
    memset(t->page, 0x00, (1 << 20) * sizeof(page_t *));
    memset(t->read, 0xff, (2 << 20) * sizeof(uintptr_t));
    memset(t->write, 0xff, (1 << 20) * sizeof(uintptr_t));
    if (t->read_hi != NULL) {
        memset(t->read_hi, 0xff, (1 << 20) * sizeof(uintptr_t));
        memset(t->write_hi, 0xff, (1 << 20) * sizeof(uintptr_t));
    }
    for (uint16_t c = 0; c < 512; c++) {
        t->rl[c] = 0xffffffff;
        if (c < 256)
            t->wl[c] = 0xffffffff;
    }
    t->rl_next[0] = t->rl_next[1] = 0;
    t->rl_used[0] = t->rl_used[1] = 0;
    t->wl_next = t->wl_used = 0;
    memset(t->wl_used_bits, 0, sizeof(t->wl_used_bits));
    t->stale   = 0;
    t->rl_ring0_num = t->wl_ring0_num = 0;
    t->walk_page    = 0xffffffff;
    /* No entry held: a page's held slot counts only while the slot is
       marked (readlookup_held_at()), so the per-page tables need no
       clearing. The processor's mem_held_num may stay up until it next
       leaves ring 3, which costs only the test. */
    t->walk_prev_page = 0xffffffff;
    t->walk_frame = t->walk_prev_frame = 0xffffffffffffffffULL;
    memset(t->rl_fetch, 0x00, 1 << 20);
    memset(t->rl_held_slot, 0x00, sizeof(t->rl_held_slot));
    memset(t->wl_held_slot, 0x00, sizeof(t->wl_held_slot));
    t->held_list_num = 0;
    memset(t->hp, 0x00, sizeof(t->hp));
    t->hp_used[0] = t->hp_used[1] = 0;
}

extern uintptr_t *mem_atomic_inv_lookup;

/* Beige: a processor without _hi tables of its own has empty ones, whose
   accesses all take the slow path, until it makes its own. With one
   processor there are none, and no code uses them before it has its own. */
static void
mem_tlb_point_hi(void)
{
    cpu_state._readlookup2_hi  = (mem_tlb->read_hi != NULL) ? mem_tlb->read_hi : mem_atomic_inv_lookup;
    cpu_state._writelookup2_hi = (mem_tlb->write_hi != NULL) ? mem_tlb->write_hi : mem_atomic_inv_lookup;
}

/* Beige: the running processor's tables in cpu_state, where the C code's
   macros (cpu.h) and the compiled code find them. */
static void
mem_tlb_point(void)
{
    cpu_state._readlookup2  = mem_tlb->read;
    cpu_state._writelookup2 = mem_tlb->write;
    cpu_state._page_lookup  = mem_tlb->page;
    cpu_state._readlookup_flags = mem_tlb->rl_fetch;
    mem_tlb_point_hi();
    /* No string instruction's lookup entry (386_common.h) survives a change
       of tables; this also gives a processor's state its first values, which
       are not 0 (a valid entry). */
    mmut_hit_r  = (uintptr_t) LOOKUP_INV;
    mmut_hit_r2 = (uintptr_t) LOOKUP_INV;
    mmut_hit_w  = (uintptr_t) LOOKUP_INV;
}

void
resetreadlookup(void)
{
    mem_tlb_others_stale();
    /* Every processor's TLB: an AP's tables, once allocated, too. */
    for (int n = 0; n < CPU_SMP_MAX; n++) {
        if (mem_tlbs[n].read != NULL)
            mem_tlb_reset(&mem_tlbs[n]);
    }
    mem_tlb_point();

    pccache       = 0xffffffff;
    high_page     = 0;
}

/* Beige: bumped by every invalidation of TLB entries (the flushes,
   mem_flush_write_page(), resetreadlookup()), so a processor's TLB is kept
   at a switch (mem_tlb_select()) only if nothing was invalidated since it
   last ran. Filling entries (addreadlookup(), addwritelookup()) does not
   bump it: that only evicts the running processor's own. */
uint32_t mem_tlb_gen;

/* Beige (Phase 4a): mem_xlat_gen (cpu_state) takes a new value at every
   invalidation of the running processor's translations: the read table
   emptied (CR3 load, INVLPG, the flushes, a mapping or A20 change, another
   processor's invalidation honoured), a TLB reset, a switch to another
   processor's TLB. Not by entering ring 3, which empties the tables only
   because their entries carry no user bit (flushmmucache_ring3()), nor by
   an entry the ring evicts. A block link keeps the translation of its
   target's page while this has not moved, as an instruction TLB would
   (codegen_link_patch()).
   The links are every processor's, and each has its own translations: with
   processors at the same time, one that found its value in a link another
   filled would run that one's page at this address, another program's code.
   So each has its own value, and all come from this one count: no two
   processors ever have the same. */
static uint32_t mem_xlat_last __attribute__((aligned(64)));

/* 31 bits: bit 31 marks a link key filled outside ring 3 (codegen_link.h) */
static void
mem_xlat_bump(void)
{
    uint32_t gen;

    do {
        gen = (cpu_atomic_active ? __atomic_add_fetch(&mem_xlat_last, 1, __ATOMIC_RELAXED) : ++mem_xlat_last) & 0x7fffffff;
#ifdef USE_DYNAREC
        if (!gen)
            codegen_link_xlat_wrap();
#endif
    } while (!gen); /* 0 is no processor's */
    mem_xlat_gen = gen;
}

#endif /* CPU_FX */

/* Beige: from here to mem_held_promote() in both copies of the CPU core
   (cpu_fx.c): the accesses and the walks use them. */

/* The bus pages those two walks translated to: mmu_walk_frame and
   mmu_walk_prev_frame, the processor's own (mem_tlb_t). */

/* An access that reaches memory without a walk that records (the 386 loop's
   walks, the walk that raises nothing, physical accesses) leaves no frame,
   so an entry its read handler makes proves nothing from an older walk. */
void
mmu_walk_forget(void)
{
    mmu_walk_frame      = 0xffffffffffffffffULL;
    mmu_walk_prev_frame = 0xffffffffffffffffULL;
}

static __inline uint64_t
mmu_walk_frame_of(uint32_t virt)
{
    if (mmu_walk_page == (virt >> 12))
        return mmu_walk_frame;
    if (mmu_walk_prev_page == (virt >> 12))
        return mmu_walk_prev_frame;
    return 0xffffffffffffffffULL;
}

/* Whether the page's own walk, when it is one of the last two, found it
   without the bits in need. */
static __inline int
mmu_walk_denies(uint32_t virt, uint32_t need)
{
    if (!(cr0 & 0x80000000))
        return 0;
    if (mmu_walk_page == (virt >> 12))
        return (mmu_walk_flags & need) != need;
    if (mmu_walk_prev_page == (virt >> 12))
        return (mmu_walk_prev_flags & need) != need;
    return 0;
}

/* The bus page of a naturally aligned access at linear addr, with what its
   walk leaves behind, or NULL for the walk to run. */
static __inline const mem_hp_entry_t *
mem_hp_lookup(uint32_t addr, int rw)
{
    const mem_hp_entry_t *e = &mem_hp[rw][MEM_HP_INDEX(addr)];

    if ((e->tag != ((addr >> 12) | MEM_HP_VALID)) || cpu_state.abrt || cpu_dr_armed || GDBSTUB_WATCHED(addr))
        return NULL;
    mmu_walk_prev_page  = mmu_walk_page;
    mmu_walk_prev_flags = mmu_walk_flags;
    mmu_walk_prev_frame = mmu_walk_frame;
    mmu_walk_page       = addr >> 12;
    mmu_walk_flags      = 6;
    mmu_walk_frame      = e->phys;
    mem_logical_addr    = addr;
    high_page           = 0;
    return e;
}

/* After the walk of an access at linear addr that ends at a handler, at bus
   address phys (before the A20 mask). */
static __inline void
mem_hp_fill(uint32_t addr, uint32_t phys, int rw)
{
    mem_hp_entry_t *e = &mem_hp[rw][MEM_HP_INDEX(addr)];

    if (!(cr0 >> 31) || (_mem_exec[phys >> MEM_GRANULARITY_BITS] != NULL) || (mmu_walk_page != (addr >> 12)) || (mmu_walk_flags != 6) || !mem_on_cpu_thread())
        return;
    e->phys         = phys & ~0xfff;
    e->tag          = (addr >> 12) | MEM_HP_VALID;
    mem_hp_used[rw] = 1;
}

#define MMU_WALK_WP_EXEMPT 8

/* MMU_WALK_WP_EXEMPT for a walk of a write that passes with R/W clear
   while CR0.WP is set, which only an exempt cpl_override kind gets past. */
static __inline uint32_t
mmu_walk_wp_exempt(int rw, uint64_t flags)
{
    return (rw && (cpl_override & cpl_override_wp_exempt) && !(flags & 2) && (cr0 & WP_FLAG)) ? MMU_WALK_WP_EXEMPT : 0;
}

/* Whether the page's own walk, when it is one of the last two, let the
   write that is now being made through only because of its kind. */
static __inline int
mmu_walk_wp_exempted(uint32_t virt)
{
    if (!(cpl_override & cpl_override_wp_exempt))
        return 0;
    if (mmu_walk_page == (virt >> 12))
        return !!(mmu_walk_flags & MMU_WALK_WP_EXEMPT);
    if (mmu_walk_prev_page == (virt >> 12))
        return !!(mmu_walk_prev_flags & MMU_WALK_WP_EXEMPT);
    return 0;
}

static __inline void
mem_held_listed(int slot)
{
    if (mem_held_list_num < 64)
        mem_held_list[mem_held_list_num] = slot;
    if (mem_held_list_num <= 64)
        mem_held_list_num++;
}

/* The slot of the entry held for a read index or a write page, or -1. */
static __inline int
readlookup_held_at(uint32_t index)
{
    int slot = (int) readlookup_held[index] - 1;

    if ((slot < 0) || !readlookup_held_slot[slot] || (readlookup[slot] != (int) (index & 0xfffff)) ||
        ((uint32_t) (slot >> 8) != (index >> 20)))
        return -1;
    return slot;
}

static __inline int
writelookup_held_at(uint32_t page)
{
    int slot = (int) writelookup_held[page] - 1;

    if ((slot < 0) || !writelookup_held_slot[slot] || (writelookup[slot] != (int) page))
        return -1;
    return slot;
}

static void mem_held_promote_read(int slot);
static void mem_held_promote_write(int slot);

/* Taken by the move of a held entry into the tables and by a flush while
   it clears the slots. A flush may come from a device thread
   (mem_mapping_recalc()): it has either cleared the slot before the move
   looks at it, and nothing goes in, or it finds the entry in the table. */
#ifdef CPU_FX
extern atomic_flag mem_held_lock;
#else
atomic_flag mem_held_lock = ATOMIC_FLAG_INIT; /* Beige: one for every processor's TLB */
#endif

static __inline void
mem_held_lock_take(void)
{
    while (atomic_flag_test_and_set_explicit(&mem_held_lock, memory_order_acquire))
        ;
}

static __inline void
mem_held_lock_drop(void)
{
    atomic_flag_clear_explicit(&mem_held_lock, memory_order_release);
}

/* How the caller would have used the entry before calling, had it been in
   the table. The memory macros and the recompiler's ordinary routines
   (MEM_HELD_MACRO) use it for an aligned access and call for the rest.
   MEM_HELD_CALLED: the call is made whatever the tables hold (a segment
   base of FFFFFFFFh, an access with no test before it). The operand
   pointer rule (fetch_ea's eal_r and eal_w, the recompiler's routines of
   that name) uses it up to page offset FFCh, aligned or not, and past that
   the macro's rule applies (MEM_HELD_PTR_MACRO, geteab(), seteab() and
   their like). */
enum {
    MEM_HELD_MACRO = 0,
    MEM_HELD_CALLED,
    MEM_HELD_PTR_MACRO
};
/* Beige: mem_held_mode is the processor's own (mem_tlb_t). */

static __inline int
mem_held_before_call(uint32_t addr, uint32_t mask)
{
    switch (mem_held_mode) {
        case MEM_HELD_MACRO:
            return !(addr & mask);
        case MEM_HELD_CALLED:
            return 0;
        default:
            return ((addr & 0xfff) <= 0xffc) || !(addr & mask);
    }
}

/* What the last test for a held entry found: mem_held_hit, the
   processor's own (mem_tlb_t). */

/* What readlookup2 / writelookup2 would hold for addr, from the entry held:
   for an access the entry is held for, and for a ring 3 access when the
   page tables as they are now let ring 3 make it. That one is the table's
   hit like any other, and the entry goes into the table: it is looked at
   with the walk that writes nothing and raises nothing, and only that
   walk's refusal keeps it held: a frame above 4 GB is an answer. */
static __inline uintptr_t
mem_held_r(uint32_t addr)
{
    uintptr_t ptr;
    int       slot;

    /* Beige: a host-atomic instruction reaches memory through
       mem_atomic_access() alone (mem_atomic_begin()). */
    if ((CPL != 3) || cpu_state.pc_atomic_rmw)
        return (uintptr_t) LOOKUP_INV;
    slot = readlookup_held_at((is_compare ? 1048576 : 0) | (addr >> 12));
    if (slot < 0)
        return (uintptr_t) LOOKUP_INV;
    ptr = readlookup_held_ptr[slot];
    if (!cpl_override) {
        if (mmutranslate_noabrt(addr, 0) == 0xffffffffffffffffULL)
            return (uintptr_t) LOOKUP_INV;
        mem_held_promote_read(slot);
    }
    return ptr;
}

static __inline uintptr_t
mem_held_w(uint32_t addr)
{
    uintptr_t ptr;
    int       slot;

    /* Beige: a host-atomic instruction reaches memory through
       mem_atomic_access() alone (mem_atomic_begin()). */
    if ((CPL != 3) || cpu_state.pc_atomic_rmw)
        return (uintptr_t) LOOKUP_INV;
    slot = writelookup_held_at(addr >> 12);
    if (slot < 0)
        return (uintptr_t) LOOKUP_INV;
    ptr = writelookup_held_ptr[slot];
    if (!cpl_override) {
        if (mmutranslate_noabrt(addr, 1) == 0xffffffffffffffffULL)
            return (uintptr_t) LOOKUP_INV;
        mem_held_promote_write(slot);
    }
    return ptr;
}

uintptr_t
mem_held_read(uint32_t addr)
{
    return mem_held_r(addr);
}

page_t *
mem_held_write_page(uint32_t page)
{
    page_t *pl;
    int     slot;

    if ((CPL != 3) || cpu_state.pc_atomic_rmw)
        return NULL;
    slot = writelookup_held_at(page);
    if (slot < 0)
        return NULL;
    pl = writelookup_held_page[slot];
    if (pl && !cpl_override) {
        if (mmutranslate_noabrt(page << 12, 1) == 0xffffffffffffffffULL)
            return NULL;
        mem_held_promote_write(slot);
    }
    return pl;
}

/* The entry a slot holds, if it still does, into the tables; with
   mem_held_lock taken, so the slot's page is read once and stays. */
static void
mem_held_promote_read_locked(int slot)
{
    uint32_t index;

    if (!readlookup_held_slot[slot])
        return;
    readlookup_held_slot[slot] = 0;
    if (readlookup[slot] == (int) 0xffffffff)
        return;
    index = ((slot & 256) ? 1048576 : 0) | (uint32_t) readlookup[slot];
    if (readlookup_held[index] == (slot + 1)) {
        mem_tlb->read[index]   = readlookup_held_ptr[slot]; /* Beige: the own table, also within a host-atomic instruction */
#ifdef LOOKUP_HI_FIRST
        if ((mem_tlb->read_hi != NULL) && ((index - LOOKUP_HI_FIRST) < (1048576 - LOOKUP_HI_FIRST)))
            mem_tlb->read_hi[index] = readlookup_held_ptr[slot];
#endif
        readlookup_held[index] = 0;
    }
}

static void
mem_held_promote_write_locked(int slot)
{
    uint32_t page;

    if (!writelookup_held_slot[slot])
        return;
    writelookup_held_slot[slot] = 0;
    if (writelookup[slot] == (int) 0xffffffff)
        return;
    page = (uint32_t) writelookup[slot];
    if (writelookup_held[page] == (slot + 1)) {
        if (writelookup_held_page[slot])
            mem_tlb->page[page] = writelookup_held_page[slot];
        if (writelookup_held_ptr[slot] != (uintptr_t) LOOKUP_INV) {
            mem_tlb->write[page] = writelookup_held_ptr[slot];
#ifdef LOOKUP_HI_FIRST
            if ((mem_tlb->write_hi != NULL) && (page >= LOOKUP_HI_FIRST))
                mem_tlb->write_hi[page] = writelookup_held_ptr[slot];
#endif
        }
        writelookup_held[page] = 0;
    }
}

static void
mem_held_promote_read(int slot)
{
    mem_held_lock_take();
    mem_held_promote_read_locked(slot);
    mem_held_lock_drop();
}

static void
mem_held_promote_write(int slot)
{
    mem_held_lock_take();
    mem_held_promote_write_locked(slot);
    mem_held_lock_drop();
}

/* The CPU has left ring 3: every entry held goes into the tables, which
   are from here on what they would be had nothing been held. No walk and
   no charge: the slots were taken and charged when the entries were added. */
void
mem_held_promote(void)
{
    mem_held_lock_take();
    if (mem_held_list_num > 64) {
        for (int c = 0; c < 512; c++)
            mem_held_promote_read_locked(c);
        for (int c = 0; c < 256; c++)
            mem_held_promote_write_locked(c);
    } else {
        for (int c = 0; c < mem_held_list_num; c++) {
            if (mem_held_list[c] >= 512)
                mem_held_promote_write_locked(mem_held_list[c] - 512);
            else
                mem_held_promote_read_locked(mem_held_list[c]);
        }
    }
    mem_held_lock_drop();
    mem_held_list_num = 0;
    mem_held_num      = 0;
}

#ifndef CPU_FX


static void
mem_hp_clear(int rw)
{
    if (mem_hp_used[rw]) {
        memset(mem_hp[rw], 0x00, sizeof(mem_hp[rw]));
        mem_hp_used[rw] = 0;
    }
}

#ifdef LOOKUP_HI_FIRST
/* Set once a compiled access uses the _hi tables. Blocks are shared by the
   processors, so each makes its own then: the one that compiles at once,
   another at its next turn or flush (mem_tlb_point_hi() until then). */
static _Atomic int lookup_hi_used;

/* The running processor's _hi tables, from its others */
static void
mem_lookup_hi_make(void)
{
    mem_tlb_t *t     = mem_tlb;
    uintptr_t *read  = (uintptr_t *) malloc((1 << 20) * sizeof(uintptr_t));
    uintptr_t *write = (uintptr_t *) malloc((1 << 20) * sizeof(uintptr_t));

    if ((read == NULL) || (write == NULL))
        fatal("mem_lookup_hi_make: no memory for processor %i's tables\n", cpu_state.pc_index);
    mem_held_lock_take();
    memset(read, 0xff, LOOKUP_HI_FIRST * sizeof(uintptr_t));
    memset(write, 0xff, LOOKUP_HI_FIRST * sizeof(uintptr_t));
    memcpy(&read[LOOKUP_HI_FIRST], &t->read[LOOKUP_HI_FIRST], ((1 << 20) - LOOKUP_HI_FIRST) * sizeof(uintptr_t));
    memcpy(&write[LOOKUP_HI_FIRST], &t->write[LOOKUP_HI_FIRST], ((1 << 20) - LOOKUP_HI_FIRST) * sizeof(uintptr_t));
    t->read_hi  = read;
    t->write_hi = write;
    mem_held_lock_drop();
    mem_tlb_point_hi();
}

/* On the CPU thread, before the first block that uses the _hi tables runs */
void
mem_lookup_hi_start(void)
{
    if (mem_tlb->read_hi == NULL)
        mem_lookup_hi_make();
    lookup_hi_used = 1;
}
#endif

static void
clear_read_lookup(void)
{
#ifdef LOOKUP_HI_FIRST
    if (UNLIKELY(lookup_hi_used && (mem_tlb->read_hi == NULL)) && mem_on_cpu_thread())
        mem_lookup_hi_make();
#endif
    mem_xlat_bump();
    mem_hp_clear(0);
    /* The page tables may have changed (CR3 load, INVLPG), so the last walk
       no longer describes them. */
    mmu_walk_page        = 0xffffffff;
    mmu_walk_prev_page   = 0xffffffff;
    readlookup_ring0_num = 0;
    if (mem_on_cpu_thread()) {
        mmut_hit_r  = (uintptr_t) LOOKUP_INV;
        mmut_hit_r2 = (uintptr_t) LOOKUP_INV;
    }

    mem_held_lock_take();
    for (int set = 0; set < 2; set++) {
        for (int c = set << 8; c < ((set << 8) + readl_used[set]); c++) {
            if (readlookup[c] != (int) 0xffffffff) {
                readlookup2_clear(readlookup[c]);
                readlookup2_clear(readlookup[c] | 1048576);
                readlookup_flags[readlookup[c]] = 0;
                readlookup[c]                   = 0xffffffff;
            }
        }
        readl_used[set] = 0;
        readlnext[set]  = 0;
    }
    mem_held_lock_drop();
}

static void
clear_write_lookup(void)
{
    vga_window_drop();
    vga_window.map = NULL;
    mem_hp_clear(1);
    writelookup_ring0_num = 0;
    if (mem_on_cpu_thread())
        mmut_hit_w = (uintptr_t) LOOKUP_INV;

    mem_held_lock_take();
    for (int c = 0; c < writel_used; c++) {
        if (writelookup[c] != (int) 0xffffffff) {
            page_lookup[writelookup[c]] = NULL;
            writelookup2_clear(writelookup[c]);
            writelookup[c] = 0xffffffff;
        }
    }
    memset(writelookup_used, 0, sizeof(writelookup_used));
    writel_used = 0;
    writelnext  = 0;
    mem_held_lock_drop();
}

static void
flush_read_lookup(void)
{
    clear_read_lookup();
    mem_tlb_others_stale();
}

static void
flush_write_lookup(void)
{
    clear_write_lookup();
    mem_tlb_others_stale();
}

/* Beige: processor n's TLB becomes the running one, at a switch
   (cpu_smp.c, after its cpu_state is in place). The outgoing processor's
   tables are left as they are: every invalidation made while it ran was
   made in them, so they are current as of mem_tlb_gen. The incoming one's
   are emptied if anything invalidated entries since it last ran
   (mem_tlb_gen moved: a flush or a page written to that holds code, by the
   other processor) or it was reset; its tables are allocated the first time
   it runs. */
void
mem_tlb_leave(void)
{
    mem_tlb->gen = mem_tlb_gen;
}

void
mem_tlb_select(int n)
{
    mem_tlb_t *t = &mem_tlbs[n];

    if (t != mem_tlb)
        fatal("mem_tlb_select: processor %i's TLB entered from processor %i's state\n", n, cpu_state.pc_index);
    if (t->read == NULL) {
        t->read  = (uintptr_t *) malloc((2 << 20) * sizeof(uintptr_t));
        t->write = (uintptr_t *) malloc((1 << 20) * sizeof(uintptr_t));
        t->page  = (page_t **) malloc((1 << 20) * sizeof(page_t *));
        t->rl_held = (uint16_t *) calloc(2 << 20, sizeof(uint16_t));
        t->wl_held = (uint16_t *) calloc(1 << 20, sizeof(uint16_t));
        t->rl_fetch = (uint8_t *) calloc(1 << 20, sizeof(uint8_t));
        if ((t->read == NULL) || (t->write == NULL) || (t->page == NULL) || (t->rl_held == NULL) || (t->wl_held == NULL) || (t->rl_fetch == NULL))
            fatal("mem_tlb_select: no memory for processor %i's TLB\n", n);
        mem_tlb_reset(t);
        t->gen = mem_tlb_gen;
    }
    mem_tlb_point();
#ifdef LOOKUP_HI_FIRST
    if (lookup_hi_used && (t->read_hi == NULL))
        mem_lookup_hi_make();
#endif
    if (__atomic_exchange_n(&t->stale, 0, __ATOMIC_ACQ_REL)) {
        clear_read_lookup();
        clear_write_lookup();
    }
    t->gen = mem_tlb_gen;
    mem_xlat_bump(); /* another processor's translations (Phase 4a) */
}

/* Beige: whether another processor made the running one's TLB stale
   (mem_tlb_check_stale()). */
int
mem_tlb_is_stale(void)
{
    return __atomic_load_n(&mem_tlb->stale, __ATOMIC_ACQUIRE);
}

/* Beige (MTTCG phase 4b): with processors at the same time, an
   invalidation another made (a flush, a page that now holds code) reaches
   the running processor's TLB at its next block, not its next turn: a
   write through a stale entry to a code page would go unseen. */
void
mem_tlb_check_stale(void)
{
    mem_tlb_t *t = mem_tlb;

    if (__atomic_load_n(&t->stale, __ATOMIC_ACQUIRE) && __atomic_exchange_n(&t->stale, 0, __ATOMIC_ACQ_REL)) {
        clear_read_lookup();
        clear_write_lookup();
        pccache  = 0xffffffff;
        pccache2 = (uint8_t *) 0xffffffff;
#ifdef USE_DYNAREC
        codegen_flush();
#endif
    }
}

/* Beige: processor n's TLB is emptied before it next runs (a reset of the
   processor, the end of a machine). */
void
mem_tlb_invalidate(int n)
{
    mem_tlb_t *t = &mem_tlbs[n];

    if (t == mem_tlb) {
        /* The running processor's own: an AP that sent itself INIT
           (cpu_smp_init_signal) has just taken the reset state in place,
           whose table pointers cpu_smp_fix_copied() cleared. They point at
           this TLB again before it is emptied through them (the Acer X3's
           BIOS, at POST checkpoint 8Dh). */
        mem_tlb_point();
        clear_read_lookup();
        clear_write_lookup();
    } else
        __atomic_store_n(&t->stale, 1, __ATOMIC_RELEASE);
}

void
flushmmucache(void)
{
    mem_map_gen++;
    flush_read_lookup();
    flush_write_lookup();
    mmuflush++;

    pccache  = (uint32_t) 0xffffffff;
    pccache2 = (uint8_t *) 0xffffffff;
    mem_prefetch_hold_end();

#ifdef USE_DYNAREC
    codegen_flush();
#endif
}

void
flushmmucache_write(void)
{
    mem_map_gen++;
    flush_write_lookup();
    mmuflush++;
}

void
flushmmucache_pc(void)
{
    mem_map_gen++;
    mmuflush++;

    pccache  = (uint32_t) 0xffffffff;
    pccache2 = (uint8_t *) 0xffffffff;
    mem_prefetch_hold_end();

#ifdef USE_DYNAREC
    codegen_flush();
#endif
}

void
flushmmucache_nopc(void)
{
    mem_map_gen++;
    flush_read_lookup();
    flush_write_lookup();
}

static void
drop_ring0_read_entry(int c)
{
    const uint32_t page = (uint32_t) readlookup[c];

    if ((page < 1048576) && !readlookup_ring3[c]) {
        readlookup2_clear(page);
        readlookup_flags[page] = 0;
        readlookup2_clear(page | 1048576);
        readlookup[c] = 0xffffffff;
    }
}

static void
drop_ring0_write_entry(int c)
{
    if ((writelookup[c] != (int) 0xffffffff) && !writelookup_ring3[c]) {
        page_lookup[writelookup[c]] = NULL;
        writelookup2_clear(writelookup[c]);
        writelookup[c] = 0xffffffff;
    }
}

/* Entering ring 3. The lookup tables carry no user/supervisor bit, and an
   entry added in ring 0 skipped the ring 3 checks of the page walk, so it
   must not be used from ring 3 unless the page allows it: user, and also
   writable for a write entry. Upstream PR 8707 keeps those entries, as a
   processor's TLB does: Windows 9x maps nearly everything as user pages and
   enters ring 3 for every V86 call, every return to an application and
   every CLI or STI a DOS extender traps on, so flushing all entries there
   made each switch start from empty tables.
   Beige (2026-11-28): the read entries ring 3 may use are kept, but every
   write entry goes. OS/2 (ArcaOS 5.0's OS2KRNL) clears a page's Dirty bit,
   and at times its User bit with it, with no INVLPG or CR3 load after; a
   write entry kept from before let ring 3 write the page on, the Dirty bit
   never set again, and OS/2 took the page for clean (seen with a check of
   every kept entry at each entry to ring 3: translations always right, but
   write entries alive over PTEs with D clear, the PTE changed by kernel
   code at FFF1624Dh). The installer then failed in most runs: RPM/YUM's
   unzip CRC errors, stalls in the copy, OS2KRNL traps. With the write
   entries flushed here a write from ring 3 walks again and sets D, as
   a real processor's small TLB presumably does by evicting the entry;
   ArcaOS installs every time. Quake under Windows 98 SE: 297% -> 327% of
   real time on 290fb7bbe (334% keeping both); on 31f354b54, after the
   recompiler work of 2026-11-28, 334% flushing both and 336% keeping the
   reads: the gain is gone there.
   BEIGE_RING3_KEEP=0 empties both tables (as from 2026-11-13 to now),
   =1 keeps the write entries too (PR 8707 as upstream has it: breaks
   ArcaOS). Report: Reports\PR 8707 RING3_KEEP retest 2026-11-28.md;
   the first one: Reports\ArcaOS regression - PR 8707 2026-11-13.md. */
void
flushmmucache_ring3(void)
{
    mmut_hit_r  = (uintptr_t) LOOKUP_INV;
    mmut_hit_r2 = (uintptr_t) LOOKUP_INV;
    mmut_hit_w  = (uintptr_t) LOOKUP_INV;
    static int keep = -1;

    if (keep < 0) {
        /* 0: flush both tables, 1: keep both (PR 8707), 2: keep the reads (default) */
        const char *e = getenv("BEIGE_RING3_KEEP");
        keep          = e ? atoi(e) : 2;
    }
    if (!keep) {
        /* No translation changes: a link's target keeps its own (Phase 4a) */
        const uint32_t xlat_gen = mem_xlat_gen;

        flushmmucache_nopc();
        mem_xlat_gen = xlat_gen;
        return;
    }
    if (readlookup_ring0_num > 512) {
        for (int set = 0; set < 2; set++) {
            for (int c = set << 8; c < ((set << 8) + readl_used[set]); c++)
                drop_ring0_read_entry(c);
        }
    } else {
        for (int i = 0; i < readlookup_ring0_num; i++)
            drop_ring0_read_entry(readlookup_ring0[i]);
    }
    readlookup_ring0_num = 0;

    if (keep != 1)
        flush_write_lookup();
    else if (writelookup_ring0_num > 256) {
        for (int c = 0; c < writel_used; c++)
            drop_ring0_write_entry(c);
    } else {
        for (int i = 0; i < writelookup_ring0_num; i++)
            drop_ring0_write_entry(writelookup_ring0[i]);
    }
    writelookup_ring0_num = 0;
}

void
mem_flush_write_page(uint32_t addr, UNUSED(uint32_t virt))
{
    const page_t *page_target = &pages[addr >> 12];
    /* Where the page is stored, if not at ram[addr] (remapped RAM). */
    const uint8_t *mem        = ((page_target->mem != NULL) && (page_target->mem != page_ff)) ? page_target->mem : NULL;
    uint32_t       mem_ram_page = 0xffffffff;

    /* Beige: another processor's saved TLB may map the page too. */
    mem_tlb_others_stale();
    mmut_hit_w = (uintptr_t) LOOKUP_INV;

    if ((mem != NULL) && (mem >= ram) && ((size_t) (mem - ram) < ((size_t) mem_size << 10)))
        mem_ram_page = (uint32_t) ((mem - ram) >> 12);
    if (!WL_TEST(writelookup_direct, addr >> 12) && !WL_TEST(writelookup_tracked, addr >> 12) &&
        ((mem_ram_page == 0xffffffff) || !WL_TEST(writelookup_direct, mem_ram_page)))
        return;

    for (int w = 0; w < 4; w++) {
        uint64_t bits = writelookup_used[w];

        while (bits) {
            int c = (w << 6) | __builtin_ctzll(bits);

            bits &= bits - 1;
            if (writelookup[c] == (int) 0xffffffff) {
                writelookup_used[w] &= ~((uint64_t) 1 << (c & 63));
                continue;
            }
            /* Match every virtual alias of the physical page, not only the
               one being compiled, as each holds its own RAM offset. */
            uintptr_t     virt_page = (uintptr_t) (uint32_t) writelookup[c] << 12;
            uintptr_t     target    = (uintptr_t) &ram[(uintptr_t) (addr & ~0xfff) - virt_page];
            uintptr_t     w2        = writelookup2[writelookup[c]];
            const page_t *pl        = page_lookup[writelookup[c]];
            int           held      = mem_held_num ? writelookup_held_at(writelookup[c]) : -1;

            /* An entry held counts as what it would have put in the tables. */
            if (held >= 0) {
                if (pl == NULL)
                    pl = writelookup_held_page[held];
                if (w2 == (uintptr_t) LOOKUP_INV)
                    w2 = writelookup_held_ptr[held];
            }
            /* The translation stays where it is, as the processor's TLB
               keeps it: dropping it would make the next write walk the
               page tables again. Writes through it take the page's
               tracked path instead, the form an entry made for a page
               holding code has. */
            if ((w2 == target) || ((mem != NULL) && (w2 == ((uintptr_t) mem - virt_page))) || (pl == page_target)) {
                if ((writelookup2[writelookup[c]] != (uintptr_t) LOOKUP_INV) || (page_lookup[writelookup[c]] != NULL)) {
                    writelookup2_clear(writelookup[c]);
                    page_lookup[writelookup[c]] = (page_t *) page_target;
                }
                if (held >= 0) {
                    writelookup_held_page[held] = (page_t *) page_target;
                    writelookup_held_ptr[held]  = LOOKUP_INV;
                }
            }
        }
    }

    WL_CLEAR(writelookup_direct, addr >> 12);
    WL_CLEAR(writelookup_tracked, addr >> 12);
    if (mem_ram_page != 0xffffffff)
        WL_CLEAR(writelookup_direct, mem_ram_page);
}

/* The 486's reset line window (mem_a20_reset_line_close() and the comment
   above it, below): Beige keeps its data and its opening here, out of the
   CPU_FX copy, which may hold no data of its own. */
int mem_a20_reset_line       = 0;
int mem_a20_reset_line_fetch = 0;

void
mem_a20_reset_line_arm(int open)
{
    if (open) {
        mem_a20_reset_line = 1;
        cpu_override_dynarec |= CPU_OVERRIDE_RESET_LINE;
        /* No translation made before may serve the line. */
        flush_read_lookup();
        pccache = (uint32_t) 0xffffffff;
    } else if (mem_a20_reset_line) {
        mem_a20_reset_line = 0;
        cpu_override_dynarec &= ~CPU_OVERRIDE_RESET_LINE;
        pccache = (uint32_t) 0xffffffff;
    }
}

/* Beige: the processor's prefetched line, kept across a remap of the code it
   runs. A P6 (and every x86 with a prefetch queue) has the bytes after the
   instruction it executes already inside: when that instruction changes the
   memory map under its own code -- an OUT to the chipset's PAM registers
   switching the BIOS segment from ROM to shadow DRAM -- the rest of the
   aligned 16-byte line it was fetched from still runs from the old bytes,
   and the next line is fetched from the new mapping. Award's resume code
   relies on both: its last PAM write (PCI 51h on the i810) is followed in
   the same line by a RET that the shadow copy has 8 bytes further on, and
   the code it returns to must come from the shadow copy.

   Beige kept serving the whole 4 KB page from the old mapping (pccache
   survives mem_mapping_recalc()), so the ROM's code ran on past the line.
   Now an I/O write that recalculated the map (mem_map_exec_gen moved) while
   the processor ran from a cached page arms the hold (io.c): the 16 bytes
   of the line holding the next instruction are copied from the old page,
   pccache is dropped, and getpccache() answers NULL for that line, so its
   fetches come through the read path (readmem*l_fetch, readmemb_fetch,
   386_common.h) and take the held bytes. The first fetch outside the line
   ends the hold, as do a serializing flush (flushmmucache*). While it is
   held the loop interprets (CPU_OVERRIDE_PREFETCH). Only the current line
   is modelled: the P6 may have prefetched further, but no code seen needs
   it. */
int             mem_prefetch_hold = 0;
uint32_t        mem_map_exec_gen  = 0;
static uint32_t mem_prefetch_hold_line;
static void    *mem_prefetch_hold_owner;
static uint8_t  mem_prefetch_hold_bytes[16];

/* BEIGE_PREFETCH_HOLD=0 turns the hold off, BEIGE_PREFETCH_LOG=1 logs each
   one (for telling its effects apart). */
static int mem_prefetch_hold_mode = -1;

void
mem_prefetch_hold_arm(uint32_t next, const uint8_t *old)
{
    uint32_t line = next & 0xfffffff0U;
    int      i;

    if (mem_prefetch_hold_mode < 0) {
        const char *e = getenv("BEIGE_PREFETCH_HOLD");
        const char *l = getenv("BEIGE_PREFETCH_LOG");

        mem_prefetch_hold_mode = ((e && (e[0] == '0')) ? 0 : 1) | ((l && (l[0] == '1')) ? 2 : 0);
    }
    if (!(mem_prefetch_hold_mode & 1)) {
        if (mem_prefetch_hold_mode & 2)
            pclog("Prefetch hold: off, line %08X not held (%04X:%08X)\n", line, CS, cpu_state.pc);
        return;
    }
    for (i = 0; i < 16; i++)
        mem_prefetch_hold_bytes[i] = *((const uint8_t *) (((uintptr_t) &old[line + i] & 0x00000000ffffffffULL) |
                                                          ((uintptr_t) &old[0] & 0xffffffff00000000ULL)));
    mem_prefetch_hold_line  = line;
    mem_prefetch_hold_owner = (void *) &cpu_state;
    mem_prefetch_hold       = 1;
    cpu_override_dynarec |= CPU_OVERRIDE_PREFETCH;
    if (mem_prefetch_hold_mode & 2) {
        char hex[16 * 3 + 1];

        for (i = 0; i < 16; i++)
            sprintf(hex + i * 3, " %02x", mem_prefetch_hold_bytes[i]);
        pclog("Prefetch hold: line %08X at %04X:%08X, held%s\n", line, CS, cpu_state.pc, hex);
    }
    pccache  = (uint32_t) 0xffffffff;
    pccache2 = (uint8_t *) 0xffffffff;
}

void
mem_prefetch_hold_end(void)
{
    if (mem_prefetch_hold) {
        mem_prefetch_hold = 0;
        cpu_override_dynarec &= ~CPU_OVERRIDE_PREFETCH;
    }
}

/* A fetch of the running processor outside its held line ends the hold. */
void
mem_prefetch_hold_leave(void)
{
    if (mem_prefetch_hold_owner == (void *) &cpu_state)
        mem_prefetch_hold_end();
}

/* Whether linear address a is in the held line of the running processor. */
int
mem_prefetch_hold_in(uint32_t a)
{
    return mem_prefetch_hold && (mem_prefetch_hold_owner == (void *) &cpu_state) &&
           ((a & 0xfffffff0U) == mem_prefetch_hold_line);
}

/* A code fetch of n (1, 2 or 4) bytes at linear a: the held bytes inside the
   line, the read path past it. */
uint32_t
mem_prefetch_hold_read(uint32_t a, int n)
{
    uint32_t val = 0;
    int      i;

    for (i = 0; i < n; i++) {
        uint32_t b = a + i;
        uint8_t  v;

        if (mem_prefetch_hold_in(b))
            v = mem_prefetch_hold_bytes[b & 0x0f];
        else
            v = readmembl_nh(b);
        val |= ((uint32_t) v) << (i << 3);
    }

    return val;
}

#endif /* CPU_FX */

#define mmutranslate_read(addr)  mmutranslatereal(addr, 0)
#define mmutranslate_write(addr) mmutranslatereal(addr, 1)

/* A page-table walk can legitimately land on a physical page with no RAM behind it:
   `_mem_exec[]` is explicitly NULL both for addresses beyond installed RAM and for
   MMIO-style mappings that have no exec pointer. The old macros cast that NULL and
   indexed it, so a guest that merely pointed CR3 somewhere unbacked terminated the
   emulator - observed as an access violation at the `rammap(addr2)` in
   mmutranslatereal_normal() below, with an Intel Inboard 386/PC and Intel's own
   INBRDPC.SYS, which does exactly that. Hardware has no notion of "absent" here; it
   reads the bus and gets floating high bits. So substitute a shared page of 0xFF,
   matching this file's own convention that an unmapped read returns 0xFF.

   This keeps both macros usable as lvalues, which matters because several callers do
   `rammap(x) |= ...` to set accessed/dirty bits. Those writes land in the scratch page
   and are discarded, which is correct for memory that is not there - and the page stays
   all-ones because the only writes are ORs of a few bits, so it cannot drift into
   handing back a bogus present entry later. */
#ifdef CPU_FX
extern uint8_t mem_unbacked_pt_page[MEM_GRANULARITY_SIZE];
#else
uint8_t mem_unbacked_pt_page[MEM_GRANULARITY_SIZE];
#endif

#define rammap_backing(x)        (_mem_exec[(x) >> MEM_GRANULARITY_BITS] ? _mem_exec[(x) >> MEM_GRANULARITY_BITS] : mem_unbacked_pt_page)
#define rammap(x)                ((uint32_t *) rammap_backing(x))[((x) >> 2) & MEM_GRANULARITY_QMASK]
#define rammap64(x)              ((uint64_t *) rammap_backing(x))[((x) >> 3) & MEM_GRANULARITY_PMASK]

/* Beige (MTTCG phase 4b): the Accessed/Dirty bits a walk sets, as the
   processor sets them, with a locked read-modify-write of the entry it read
   (`seen`): another processor may rewrite a paging entry between the walk's
   read and this write (an OS unmapping or remapping a page), and a plain
   `|=` would put the old entry back. Nothing is written when the bits are
   already set. 0 when the entry changed in more than those bits: the walk
   is made again (MMU_WALK_AGAIN). */
#define MMU_WALK_AGAIN 0xfffffffffffffffeULL

static inline int
mmu_set_bits32(uint32_t *p, uint32_t seen, uint32_t bits)
{
    uint32_t cur = __atomic_load_n(p, __ATOMIC_ACQUIRE);

    for (;;) {
        if ((cur & ~0x60u) != (seen & ~0x60u))
            return 0;
        if ((cur & bits) == bits)
            return 1;
        if (__atomic_compare_exchange_n(p, &cur, cur | bits, 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE))
            return 1;
    }
}

static inline int
mmu_set_bits64(uint64_t *p, uint64_t seen, uint64_t bits)
{
    uint64_t cur = __atomic_load_n(p, __ATOMIC_ACQUIRE);

    for (;;) {
        if ((cur & ~0x60ull) != (seen & ~0x60ull))
            return 0;
        if ((cur & bits) == bits)
            return 1;
        if (__atomic_compare_exchange_n(p, &cur, cur | bits, 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE))
            return 1;
    }
}

/* The PAE page-directory-pointer table entries, loaded with CR3 and kept
   until CR3 is loaded again (Pentium Pro vol. 3, 3.8). */

/* A CR3 load with PAE on: #GP(0) for a present entry with reserved bits
   set (answers 1), otherwise the four entries are loaded. */
int
pae_check_load(uint32_t cr3_val)
{
    uint64_t entries[4];

    for (int i = 0; i < 4; i++) {
        entries[i] = rammap64((cr3_val & ~0x1f) + (i << 3));
        if ((entries[i] & 1) && (entries[i] & 0xfffffff0000001e6ULL))
            return 1;
    }
    for (int i = 0; i < 4; i++)
        pae_pdpte[i] = entries[i];
    return 0;
}

void
pae_load_pdptes(void)
{
    for (int i = 0; i < 4; i++)
        pae_pdpte[i] = rammap64((cr3 & ~0x1f) + (i << 3));
}

/* Whether ring 3 may use a lookup entry for virt, needing the bits in need.
   Without paging there is nothing to check. With paging, only a walk of
   this very page tells; any other entry is treated as supervisor only. */
static __inline uint8_t
mmu_ring3_may_use(uint32_t virt, uint32_t need)
{
    return !(cr0 & 0x80000000) || ((mmu_walk_page == (virt >> 12)) && ((mmu_walk_flags & need) == need));
}

/* With PSE-36 (36-bit physical addresses), bits 16:13 of a 4 MiB PDE hold
   address bits 35:32 and bits 21:17 are reserved: setting one gives #PF
   with the RSVD error code bit. */
#define PSE36_PDE_RSVD 0x003e0000

static __inline uint64_t
mmutranslatereal_normal(uint32_t addr, int rw)
{
    uint32_t temp;
    uint32_t temp2;
    uint32_t temp3;
    uint32_t addr2;

    if (cpu_state.abrt)
        return 0xffffffffffffffffULL;

    addr2 = ((cr3 & ~0xfff) + ((addr >> 20) & 0xffc));
    temp = temp2 = rammap(addr2);
    if (!(temp & 1)) {
        cr2 = addr;
        temp &= 1;
        if (CPL == 3)
            temp |= 4;
        if (rw)
            temp |= 2;
        cpu_state.abrt = ABRT_PF;
        abrt_error     = temp;
        return 0xffffffffffffffffULL;
    }

    if ((temp & 0x80) && (cr4 & CR4_PSE)) {
        /*4MB page*/
        if ((temp & PSE36_PDE_RSVD) && (cpu_features & CPU_FEATURE_PSE36)) {
            cr2  = addr;
            temp = 9;
            if (CPL == 3)
                temp |= 4;
            if (rw)
                temp |= 2;
            cpu_state.abrt = ABRT_PF;
            abrt_error     = temp;
            return 0xffffffffffffffffULL;
        }
        if (((CPL == 3) && !(temp & 4) && !cpl_override) || (rw && !(cpl_override & cpl_override_wp_exempt) && !(temp & 2) && (((CPL == 3) && !cpl_override) || ((is486 || isibm486) && (cr0 & WP_FLAG))))) {
            cr2 = addr;
            temp &= 1;
            if (CPL == 3)
                temp |= 4;
            if (rw)
                temp |= 2;
            cpu_state.abrt = ABRT_PF;
            abrt_error     = temp;

            return 0xffffffffffffffffULL;
        }

        if (!mmu_set_bits32(&rammap(addr2), temp, rw ? 0x60 : 0x20))
            return MMU_WALK_AGAIN;
        mmu_walk_prev_page  = mmu_walk_page;
        mmu_walk_prev_flags = mmu_walk_flags;
        mmu_walk_prev_frame = mmu_walk_frame;
        mmu_walk_page  = addr >> 12;
        mmu_walk_flags = (temp & 6) | mmu_walk_wp_exempt(rw, temp);

        uint64_t page = temp & ~0x3fffff;
        if (cpu_features & CPU_FEATURE_PSE36)
            page |= (uint64_t) (temp & 0x1e000) << 19;
        mmu_walk_frame = page + (addr & 0x3ff000);
        return page + (addr & 0x3fffff);
    }

    const uint32_t addr_pte = (temp & ~0xfff) + ((addr >> 10) & 0xffc);
    temp  = rammap(addr_pte);
    temp3 = temp & temp2;
    if (!(temp & 1) || ((CPL == 3) && !(temp3 & 4) && !cpl_override) || (rw && !(cpl_override & cpl_override_wp_exempt) && !(temp3 & 2) && (((CPL == 3) && !cpl_override) || ((is486 || isibm486) && (cr0 & WP_FLAG))))) {
        cr2 = addr;
        temp &= 1;
        if (CPL == 3)
            temp |= 4;
        if (rw)
            temp |= 2;
        cpu_state.abrt = ABRT_PF;
        abrt_error     = temp;
        return 0xffffffffffffffffULL;
    }

    if (!mmu_set_bits32(&rammap(addr2), temp2, 0x20) || !mmu_set_bits32(&rammap(addr_pte), temp, rw ? 0x60 : 0x20))
        return MMU_WALK_AGAIN;
    mmu_walk_prev_page  = mmu_walk_page;
    mmu_walk_prev_flags = mmu_walk_flags;
    mmu_walk_prev_frame = mmu_walk_frame;
    mmu_walk_page  = addr >> 12;
    mmu_walk_flags = (temp3 & 6) | mmu_walk_wp_exempt(rw, temp3);
    mmu_walk_frame = temp & ~0xfff;

    return (uint64_t) ((temp & ~0xfff) + (addr & 0xfff));
}

/* Keep the PAE walk out of the common non-PAE translation hot path. */
static __attribute__((noinline)) uint64_t
mmutranslatereal_pae(uint32_t addr, int rw)
{
    uint64_t temp;
    uint64_t temp2;
    uint64_t temp3;
    uint64_t temp4;
    uint64_t addr3;
    uint64_t addr4;

    if (cpu_state.abrt)
        return 0xffffffffffffffffULL;

    temp = temp2 = pae_pdpte[(addr >> 30) & 3] & 0x000000ffffffffffULL;
    if (!(temp & 1)) {
        cr2 = addr;
        temp &= 1;
        if (CPL == 3)
            temp |= 4;
        if (rw)
            temp |= 2;
        cpu_state.abrt = ABRT_PF;
        abrt_error     = temp;
        return 0xffffffffffffffffULL;
    }

    addr3 = (temp & ~0xfffULL) + ((addr >> 18) & 0xff8);
    const uint64_t raw3 = rammap64(addr3);
    temp = temp4 = raw3 & 0x000000ffffffffffULL;
    temp3        = temp & temp2;
    if (!(temp & 1)) {
        cr2 = addr;
        temp &= 1;
        if (CPL == 3)
            temp |= 4;
        if (rw)
            temp |= 2;
        cpu_state.abrt = ABRT_PF;
        abrt_error     = temp;
        return 0xffffffffffffffffULL;
    }

    if (temp & 0x80) {
        /*2MB page*/
        if (((CPL == 3) && !(temp & 4) && !cpl_override) || (rw && !(cpl_override & cpl_override_wp_exempt) && !(temp & 2) && (((CPL == 3) && !cpl_override) || (cr0 & WP_FLAG)))) {
            cr2 = addr;
            temp &= 1;
            if (CPL == 3)
                temp |= 4;
            if (rw)
                temp |= 2;
            cpu_state.abrt = ABRT_PF;
            abrt_error     = temp;

            return 0xffffffffffffffffULL;
        }
        if (!mmu_set_bits64(&rammap64(addr3), raw3, rw ? 0x60 : 0x20))
            return MMU_WALK_AGAIN;
        mmu_walk_prev_page  = mmu_walk_page;
        mmu_walk_prev_flags = mmu_walk_flags;
        mmu_walk_prev_frame = mmu_walk_frame;
        mmu_walk_page  = addr >> 12;
        mmu_walk_flags = (uint32_t) (temp & 6) | mmu_walk_wp_exempt(rw, temp);
        mmu_walk_frame = ((temp & ~0x1fffffULL) + (addr & 0x1ff000ULL)) & 0x000000ffffffffffULL;

        return ((temp & ~0x1fffffULL) + (addr & 0x1fffffULL)) & 0x000000ffffffffffULL;
    }

    addr4 = (temp & ~0xfffULL) + ((addr >> 9) & 0xff8);
    const uint64_t raw4 = rammap64(addr4);
    temp  = raw4 & 0x000000ffffffffffULL;
    temp3 = temp & temp4;
    if (!(temp & 1) || ((CPL == 3) && !(temp3 & 4) && !cpl_override) || (rw && !(cpl_override & cpl_override_wp_exempt) && !(temp3 & 2) && (((CPL == 3) && !cpl_override) || (cr0 & WP_FLAG)))) {
        cr2 = addr;
        temp &= 1;
        if (CPL == 3)
            temp |= 4;
        if (rw)
            temp |= 2;
        cpu_state.abrt = ABRT_PF;
        abrt_error     = temp;
        return 0xffffffffffffffffULL;
    }

    if (!mmu_set_bits64(&rammap64(addr3), raw3, 0x20) || !mmu_set_bits64(&rammap64(addr4), raw4, rw ? 0x60 : 0x20))
        return MMU_WALK_AGAIN;
    mmu_walk_prev_page  = mmu_walk_page;
    mmu_walk_prev_flags = mmu_walk_flags;
    mmu_walk_prev_frame = mmu_walk_frame;
    mmu_walk_page  = addr >> 12;
    mmu_walk_flags = (uint32_t) (temp3 & 6) | mmu_walk_wp_exempt(rw, temp3);
    mmu_walk_frame = temp & ~0xfffULL;

    return ((temp & ~0xfffULL) + ((uint64_t) (addr & 0xfff))) & 0x000000ffffffffffULL;
}

uint64_t
mmutranslatereal(uint32_t addr, int rw)
{
    /* Fast path to return invalid without any call if an exception has occurred beforehand. */
    if (cpu_state.abrt)
        return 0xffffffffffffffffULL;

    for (;;) {
        const uint64_t a = (cr4 & CR4_PAE) ? mmutranslatereal_pae(addr, rw) : mmutranslatereal_normal(addr, rw);

        /* Another processor changed an entry the walk read: walk again */
        if (a != MMU_WALK_AGAIN)
            return a;
    }
}

/* This is needed because the old recompiler calls this to check for page fault. */
uint32_t
mmutranslatereal32(uint32_t addr, int rw)
{
    /* Fast path to return invalid without any call if an exception has occurred beforehand. */
    if (cpu_state.abrt)
        return (uint32_t) 0xffffffffffffffffULL;

    return (uint32_t) mmutranslatereal(addr, rw);
}

static __inline uint64_t
mmutranslate_noabrt_normal(uint32_t addr, int rw)
{
    uint32_t temp;
    uint32_t temp2;
    uint32_t temp3;
    uint32_t addr2;

    if (cpu_state.abrt)
        return 0xffffffffffffffffULL;

    addr2 = ((cr3 & ~0xfff) + ((addr >> 20) & 0xffc));
    temp = temp2 = rammap(addr2);

    if (!(temp & 1))
        return 0xffffffffffffffffULL;

    if ((temp & 0x80) && (cr4 & CR4_PSE)) {
        /*4MB page*/
        if ((temp & PSE36_PDE_RSVD) && (cpu_features & CPU_FEATURE_PSE36))
            return 0xffffffffffffffffULL;
        if (((CPL == 3) && !(temp & 4) && !cpl_override) || (rw && !cpl_override && !(temp & 2) && ((CPL == 3) || (cr0 & WP_FLAG))))
            return 0xffffffffffffffffULL;

        uint64_t page = temp & ~0x3fffff;
        if (cpu_features & CPU_FEATURE_PSE36)
            page |= (uint64_t) (temp & 0x1e000) << 19;
        return page + (addr & 0x3fffff);
    }

    temp  = rammap((temp & ~0xfff) + ((addr >> 10) & 0xffc));
    temp3 = temp & temp2;

    if (!(temp & 1) || ((CPL == 3) && !(temp3 & 4) && !cpl_override) || (rw && !cpl_override && !(temp3 & 2) && ((CPL == 3) || (cr0 & WP_FLAG))))
        return 0xffffffffffffffffULL;

    return (uint64_t) ((temp & ~0xfff) + (addr & 0xfff));
}

static __inline uint64_t
mmutranslate_noabrt_pae(uint32_t addr, int rw)
{
    uint64_t temp;
    uint64_t temp2;
    uint64_t temp3;
    uint64_t temp4;
    uint64_t addr3;
    uint64_t addr4;

    if (cpu_state.abrt)
        return 0xffffffffffffffffULL;

    temp = temp2 = pae_pdpte[(addr >> 30) & 3] & 0x000000ffffffffffULL;

    if (!(temp & 1))
        return 0xffffffffffffffffULL;

    addr3 = (temp & ~0xfffULL) + ((addr >> 18) & 0xff8);
    temp = temp4 = rammap64(addr3) & 0x000000ffffffffffULL;
    temp3        = temp & temp2;

    if (!(temp & 1))
        return 0xffffffffffffffffULL;

    if (temp & 0x80) {
        /*2MB page*/
        if (((CPL == 3) && !(temp & 4) && !cpl_override) || (rw && !cpl_override && !(temp & 2) && ((CPL == 3) || (cr0 & WP_FLAG))))
            return 0xffffffffffffffffULL;

        return ((temp & ~0x1fffffULL) + (addr & 0x1fffff)) & 0x000000ffffffffffULL;
    }

    addr4 = (temp & ~0xfffULL) + ((addr >> 9) & 0xff8);
    temp  = rammap64(addr4) & 0x000000ffffffffffULL;

    temp3 = temp & temp4;

    if (!(temp & 1) || ((CPL == 3) && !(temp3 & 4) && !cpl_override) || (rw && !cpl_override && !(temp3 & 2) && ((CPL == 3) || (cr0 & WP_FLAG))))
        return 0xffffffffffffffffULL;

    return ((temp & ~0xfffULL) + ((uint64_t) (addr & 0xfff))) & 0x000000ffffffffffULL;
}

uint64_t
mmutranslate_noabrt(uint32_t addr, int rw)
{
    mmu_walk_forget();

    /* Fast path to return invalid without any call if an exception has occurred beforehand. */
    if (cpu_state.abrt)
        return 0xffffffffffffffffULL;

    if (cr4 & CR4_PAE)
        return mmutranslate_noabrt_pae(addr, rw);
    else
        return mmutranslate_noabrt_normal(addr, rw);
}

uint8_t
mem_addr_range_match(uint32_t addr, uint32_t start, uint32_t len)
{
    if (addr < start)
        return 0;
    else if (addr >= (start + len))
        return 0;
    else
        return 1;
}

uint32_t
mem_addr_translate(uint32_t addr, uint32_t chunk_start, uint32_t len)
{
    uint32_t mask = len - 1;

    return chunk_start + (addr & mask);
}

/* For RAM the processor sees at bus address phys but which is stored at
   ram[ram_addr], as addwritelookup_remapped(). */
void
addreadlookup_remapped(uint32_t virt, uint32_t phys, uint32_t ram_addr)
{
    uint32_t large_offset = is_compare ? 1048576 : 0;
    uint32_t small_offset = is_compare ? 256 : 0;
    uint32_t index        = large_offset | (virt >> 12);
    int *    rln          = &(readlnext[is_compare]);
    int      cur_rln      = *rln | (int) small_offset;
    int      held         = -1;
    uintptr_t ptr;

    /* Nothing goes in while a debug register breakpoint is armed, so that
       every access is checked (cpu_dr7_update()). Nothing goes in from a
       device thread either: its physical reads have no linear address,
       mem_logical_addr then holds the CPU thread's current one, and the
       table is the CPU thread's alone. */
    if (!mem_on_cpu_thread() || (virt == 0xffffffff) || cpu_dr_armed)
        return;

    if (GDBSTUB_WATCHED(virt))
        return;

    if (readlookup2[index] != (uintptr_t) LOOKUP_INV)
        return;

    /* Held: the page is in already. An access that is not one of those the
       entry is held for has passed its own walk and lets it into the table. */
    if (mem_held_num)
        held = readlookup_held_at(index);
    if (held >= 0) {
        if (!cpl_override || (CPL != 3))
            mem_held_promote_read(held);
        return;
    }

    if (readlookup[cur_rln] != (int) 0xffffffff) {
        /* An entry a string instruction saved for this page goes with it
           (386_common.h). */
        if (mem_on_cpu_thread() && ((uint32_t) readlookup[cur_rln] == (is_compare ? mmut_hit_r2_page : mmut_hit_r_page)))
            *(is_compare ? &mmut_hit_r2 : &mmut_hit_r) = (uintptr_t) LOOKUP_INV;
        readlookup2_clear(large_offset | readlookup[cur_rln]);
        if (!large_offset)
            readlookup_flags[readlookup[cur_rln]] = 0;
        if (mem_held_num)
            readlookup_held[large_offset | readlookup[cur_rln]] = 0;
    }

    /* Held when the page's own walk says ring 3 may not read it; the bit
       below, from the last walk alone, stays what it was. */
    ptr = (uintptr_t) &ram[(uintptr_t) (ram_addr & ~0xFFF) - (uintptr_t) (virt & ~0xfff)];
    if (!large_offset) {
        if ((phys ^ ram_addr) & ~0xfff)
            readlookup_flags[index] = READLOOKUP_MOVED;
        else if ((cr0 >> 31) && (mmu_walk_frame_of(virt) == (uint64_t) ((ptr + (virt & ~0xfff)) - (uintptr_t) ram)))
            readlookup_flags[index] = READLOOKUP_FETCH;
        else
            readlookup_flags[index] = 0;
    }
    if (cpl_override && (CPL == 3) && mmu_walk_denies(virt, 4)) {
        readlookup_held_ptr[cur_rln]  = ptr;
        readlookup_held[index]        = cur_rln + 1;
        readlookup_held_slot[cur_rln] = 1;
        if (mem_held_num < INT_MAX)
            mem_held_num++;
        mem_held_listed(cur_rln);
    } else {
        readlookup2_set(index, ptr);
        if (mem_held_num)
            readlookup_held_slot[cur_rln] = 0;
    }

    readlookup[cur_rln]       = virt >> 12;
    readlookup_ring3[cur_rln] = mmu_ring3_may_use(virt, 4);
    if (!readlookup_ring3[cur_rln] && (readlookup_ring0_num <= 512)) {
        if (readlookup_ring0_num < 512)
            readlookup_ring0[readlookup_ring0_num] = cur_rln;
        readlookup_ring0_num++;
    }
    *rln                = (*rln + 1) & (cachesize - 1);
    if (readl_used[is_compare] < cachesize)
        readl_used[is_compare]++;

    cycles -= 9;
}

void
addreadlookup(uint32_t virt, uint32_t phys)
{
    addreadlookup_remapped(virt, phys, phys);
}

void
addwritelookup(uint32_t virt, uint32_t phys)
{
    addwritelookup_remapped(virt, phys, phys);
}

/* For RAM the processor sees at bus address phys but which is stored at
   ram[ram_addr]: code is tracked by bus address, so phys picks the page the
   check for code is made on, and ram_addr where the writes go. */
void
addwritelookup_remapped(uint32_t virt, uint32_t phys, uint32_t ram_addr)
{
    page_t   *pl    = NULL;
    uintptr_t ptr   = (uintptr_t) LOOKUP_INV;
    uintptr_t carry = (uintptr_t) LOOKUP_INV;
    int       held  = -1;

    /* As in addreadlookup(), device threads included: a device-thread
       physical write has no linear address, mem_logical_addr then holds the
       CPU thread's current one, and the table is the CPU thread's alone.
       The RAM write handlers mark code pages dirty themselves, so
       page_lookup is not needed for that meanwhile. */
    if (!mem_on_cpu_thread() || (virt == 0xffffffff) || cpu_dr_armed)
        return;

    if (GDBSTUB_WATCHED(virt))
        return;

    if (page_lookup[virt >> 12])
        return;

    /* No entry for a write that its walk let through only because its kind
       is exempt from CR0.WP, on a processor where descriptor and stack
       writes are not: the entry would let those through without a walk. */
    if (!(cpl_override_wp_exempt & CPL_OVERRIDE_ON) && mmu_walk_wp_exempted(virt))
        return;

    /* Held, as in addreadlookup(). Only page_lookup ends the call above, so
       a page held for writelookup2 alone gets a new entry as one in that
       table does; what it holds for writelookup2 stays with it. */
    if (mem_held_num)
        held = writelookup_held_at(virt >> 12);
    if (held >= 0) {
        if (!cpl_override || (CPL != 3)) {
            mem_held_promote_write(held);
            if (page_lookup[virt >> 12])
                return;
        } else if (writelookup_held_page[held])
            return;
        else
            carry = writelookup_held_ptr[held];
    }

    if (writelookup[writelnext] != -1) {
        /* An entry a string instruction saved for this page goes with it
           (386_common.h). */
        if (mem_on_cpu_thread() && ((uint32_t) writelookup[writelnext] == mmut_hit_w_page))
            mmut_hit_w = (uintptr_t) LOOKUP_INV;
        page_lookup[writelookup[writelnext]] = NULL;
        writelookup2_clear(writelookup[writelnext]);
        if (mem_held_num)
            writelookup_held[writelookup[writelnext]] = 0;
    }
    if ((carry != (uintptr_t) LOOKUP_INV) && (writelookup_held_at(virt >> 12) < 0))
        carry = (uintptr_t) LOOKUP_INV;

    /* A page holds code not only when a block starts in it (block) but also
       when a block crossing a page boundary ends in it (block_2). Writes to
       such a page must take the tracked page_lookup path, or self-modifying
       code in the second page never invalidates the spanning block. */
#ifdef USE_DYNAREC
    if (pages[phys >> 12].block || pages[phys >> 12].block_2 || (phys & ~0xfff) == recomp_page) {
#else
    if (pages[phys >> 12].block || pages[phys >> 12].block_2) {
#endif
        pl = &pages[phys >> 12];
        WL_SET(writelookup_tracked, phys >> 12);
    } else {
        ptr = (uintptr_t) &ram[(uintptr_t) (ram_addr & ~0xFFF) - (uintptr_t) (virt & ~0xfff)];
        WL_SET(writelookup_direct, ram_addr >> 12);
    }

    /* Held when the page's own walk says ring 3 may not write it. */
    if (cpl_override && (CPL == 3) && mmu_walk_denies(virt, 6)) {
        writelookup_held_page[writelnext] = pl;
        writelookup_held_ptr[writelnext]  = pl ? carry : ptr;
        writelookup_held[virt >> 12]      = writelnext + 1;
        writelookup_held_slot[writelnext] = 1;
        if (mem_held_num < INT_MAX)
            mem_held_num++;
        mem_held_listed(512 + writelnext);
    } else {
        if (pl) {
            page_lookup[virt >> 12] = pl;
            if (carry != (uintptr_t) LOOKUP_INV)
                writelookup2_set(virt >> 12, carry);
        } else
            writelookup2_set(virt >> 12, ptr);
        if (mem_held_num) {
            writelookup_held_slot[writelnext] = 0;
            writelookup_held[virt >> 12]      = 0;
        }
    }

    writelookup_ring3[writelnext] = mmu_ring3_may_use(virt, 6);
    if (!writelookup_ring3[writelnext] && (writelookup_ring0_num <= 256)) {
        if (writelookup_ring0_num < 256)
            writelookup_ring0[writelookup_ring0_num] = writelnext;
        writelookup_ring0_num++;
    }
    writelookup_used[writelnext >> 6] |= (uint64_t) 1 << (writelnext & 63);
    writelookup[writelnext++] = virt >> 12;
    writelnext &= (cachesize - 1);
    if (writel_used < cachesize)
        writel_used++;

    cycles -= 9;
}

/* The first code fetch after RESET on the Intel486 and the Am486DX/DX2:
   A20M# is inactive at the falling edge of RESET, masks A20 no sooner than
   4 clocks after it is asserted, and does not mask a prefetch already under
   way (Intel486 data book 241731-002, p172 and p179-180; Am486DX/DX2
   hardware reference manual 1993, p120 and p125). The first prefetch, the
   line at FFFFFFF0h that holds the reset jump, therefore reaches the ROM
   whatever the A20 gate says, opcodes and immediates alike.

   The window is open from RESET until the first code fetch outside that
   line. While it is open:
   - no fetch of the line is cached (getpccache returns NULL), so every
     fetch comes back to the closing test, and the caller's read goes
     through the read handlers inside a fetch bracket (readmembl_fetch and
     the others, 386_common.h: mem_a20_reset_line_fetch set for that one
     call), which leaves the line unmasked (mem_read_rammask); an immediate
     the interpreter reads through the data path is bracketed the same way
     (readmemb_fetch);
   - a data read of the line is masked: "If A20M# is asserted after the
     ADS# of a data cycle, the A20 address signal is not masked during this
     cycle but is masked in the next cycle" (p172), and the first bus cycle
     is the code fetch (p180). Writes stay masked;
   - the CPU loop interprets (CPU_OVERRIDE_RESET_LINE in
     cpu_override_dynarec), so no block is compiled or looked up under the
     masked physical address, even if the code clears CR0.CD. */
static void
mem_a20_reset_line_close(void)
{
    mem_a20_reset_line = 0;
    cpu_override_dynarec &= ~CPU_OVERRIDE_RESET_LINE;
    pccache = (uint32_t) 0xffffffff;
}

/* rammask for a read of linear address addr. */
static __inline uint32_t
mem_read_rammask(uint32_t addr)
{
    if (mem_a20_reset_line_fetch && mem_a20_reset_line && !(cr0 >> 31) && ((addr & 0xfffffff0U) == 0xfffffff0U))
        return 0xffffffff;

    return rammask;
}

/* The charge for a misaligned read of linear address addr. A fetch of the
   line in the window comes here although getpccache would otherwise serve it
   from the page, where a fetch is charged no misaligned access. */
static __inline int
mem_read_misaligned_cycles(uint32_t addr)
{
    if (mem_a20_reset_line_fetch && mem_a20_reset_line && !(cr0 >> 31) && ((addr & 0xfffffff0U) == 0xfffffff0U) &&
        _mem_exec[addr >> MEM_GRANULARITY_BITS])
        return 0;

    return timing_misaligned;
}

/* addreadlookup_remapped() for an entry the processor did not make. */
void
addreadlookup_quiet(uint32_t virt, uint32_t phys, uint32_t ram_addr)
{
    const int fresh = (readlookup2[virt >> 12] == (uintptr_t) LOOKUP_INV) && !is_compare;

    addreadlookup_remapped(virt, phys, ram_addr);
    if (fresh)
        readlookup_flags[virt >> 12] &= ~READLOOKUP_FETCH;
}

/* A code fetch has walked linear addr to bus address phys: the page's entry
   may serve fetches from now on if its RAM page is that bus page. */
void
mem_fetch_walked(uint32_t addr, uint64_t phys)
{
    uintptr_t e = readlookup2[addr >> 12];

    if ((e != (uintptr_t) LOOKUP_INV) && !(phys >> 32) && !(readlookup_flags[addr >> 12] & READLOOKUP_MOVED) &&
        !((((uint32_t) ((e + addr) - (uintptr_t) ram)) ^ (uint32_t) phys) & ~0xfff))
        readlookup_flags[addr >> 12] |= READLOOKUP_FETCH;
}

/* The physical address a code fetch at linear addr takes from the lookup
   tables, or from an entry held, as get_phys() does before it walks; -1 when
   neither has an entry READLOOKUP_FETCH allows, which walks as before. */
uint64_t
mem_fetch_lookup(uint32_t addr)
{
    uintptr_t e = readlookup2[addr >> 12];

    if (!(readlookup_flags[addr >> 12] & READLOOKUP_FETCH))
        return 0xffffffffffffffffULL;
    if ((e == (uintptr_t) LOOKUP_INV) && mem_held_num)
        e = mem_held_read(addr);
    if (e == (uintptr_t) LOOKUP_INV)
        return 0xffffffffffffffffULL;
    return (uint32_t) ((e + addr) - (uintptr_t) ram);
}

uint8_t *
getpccache(uint32_t a)
{
    uint64_t a64 = (uint64_t) a;
    uint8_t *p;
    uint32_t a2;

    a2 = a;

    /* Beige: the line prefetched before its code was remapped
       (mem_prefetch_hold_arm()) is read through the fetch path. */
    if (mem_prefetch_hold) {
        if (mem_prefetch_hold_in(a)) {
            cpu_fetch_device = 1;
            return NULL;
        }
        mem_prefetch_hold_leave();
    }

    if (mem_a20_reset_line) {
        if (!(cr0 >> 31) && ((a & 0xfffffff0U) == 0xfffffff0U)) {
            /* The prefetch timing the code below selects, for the mapping
               the line is read from, and as often: once per load of the
               page, which the fetch helpers ask for again only after pccache
               is dropped (0xffffffff). Meanwhile pccache holds a value no
               page has, so every fetch of the line still comes here. */
            if (_mem_exec[a >> MEM_GRANULARITY_BITS] && (pccache != 0xfffffffeU)) {
                if (is286) {
                    if (read_mapping[a >> MEM_GRANULARITY_BITS] && (read_mapping[a >> MEM_GRANULARITY_BITS]->flags & MEM_MAPPING_ROM_WS))
                        cpu_prefetch_cycles = cpu_rom_prefetch_cycles;
                    else
                        cpu_prefetch_cycles = cpu_mem_prefetch_cycles;
                }
                pccache = 0xfffffffeU;
            }
            cpu_fetch_device = 1;
            return NULL;
        }
        mem_a20_reset_line_close();
    }

    if (cr0 >> 31) {
        /* A page in the lookup tables is the TLB's hit: no walk. */
        a64 = mem_fetch_lookup(a);
        if (a64 == 0xffffffffffffffffULL) {
            a64 = mmutranslate_read(a);
            if (a64 != 0xffffffffffffffffULL)
                mem_fetch_walked(a, a64);
        }

        if (a64 == 0xffffffffffffffffULL)
            return ram;
    }
    if (mem_a20_reset_vector_bypass &&
        ((a & 0xfffff000U) == 0xfffff000U))
        mem_a20_reset_vector_bypass = 0;
    else
        a64 &= rammask;

    if (_mem_exec[a64 >> MEM_GRANULARITY_BITS]) {
        if (is286) {
            int pc98_cycles = cpu_pc98_prefetch_cycles((uint32_t) a64);
            if (pc98_cycles)
                cpu_prefetch_cycles = pc98_cycles;
            else if (read_mapping[a64 >> MEM_GRANULARITY_BITS] && (read_mapping[a64 >> MEM_GRANULARITY_BITS]->flags & MEM_MAPPING_ROM_WS))
                cpu_prefetch_cycles = cpu_rom_prefetch_cycles;
            else
                cpu_prefetch_cycles = cpu_mem_prefetch_cycles;
        }

        p = &_mem_exec[a64 >> MEM_GRANULARITY_BITS][(uintptr_t) (a64 & MEM_GRANULARITY_PAGE) - (uintptr_t) (a2 & ~0xfff)];
        return (uint8_t *) (((uintptr_t) p & 0x00000000ffffffffULL) | ((uintptr_t) &_mem_exec[a64 >> MEM_GRANULARITY_BITS][0] & 0xffffffff00000000ULL));
    }

    /* No RAM or ROM behind the page (video memory, a device's buffer): the
       fetch is an ordinary bus read, which the caller does through the read
       handlers. The recompiler must not keep a block built from it, since
       nothing tracks writes to device memory. */
    cpu_fetch_device = 1;

    return NULL;
}

uint8_t
read_mem_b(uint32_t addr)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;
    uint8_t        ret        = 0xff;

    mmu_walk_forget();
    mem_logical_addr = addr;
    addr &= rammask;

    map = read_mapping[addr >> MEM_GRANULARITY_BITS];
    if (map && map->read_b)
        ret = map->read_b(addr, map->priv);

    return ret;
}

uint16_t
read_mem_w(uint32_t addr)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;
    uint16_t       ret        = 0xffff;

    mmu_walk_forget();
    mem_logical_addr = addr;
    addr &= rammask;

    if (addr & 1)
        ret = read_mem_b(addr) | (read_mem_b(addr + 1) << 8);
    else {
        map = read_mapping[addr >> MEM_GRANULARITY_BITS];

        if (map && map->read_w)
            ret = map->read_w(addr, map->priv);
        else if (map && map->read_b)
            ret = map->read_b(addr, map->priv) | (map->read_b(addr + 1, map->priv) << 8);
    }

    return ret;
}

void
write_mem_b(uint32_t addr, uint8_t val)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;

    mem_logical_addr = addr;
    addr &= rammask;

    map = write_mapping[addr >> MEM_GRANULARITY_BITS];
    if (map && map->write_b)
        map->write_b(addr, val, map->priv);
}

void
write_mem_w(uint32_t addr, uint16_t val)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;

    mem_logical_addr = addr;
    addr &= rammask;

    if (addr & 1) {
        write_mem_b(addr, val);
        write_mem_b(addr + 1, val >> 8);
    } else {
        map = write_mapping[addr >> MEM_GRANULARITY_BITS];
        if (map) {
            if (map->write_w)
                map->write_w(addr, val, map->priv);
            else if (map->write_b) {
                map->write_b(addr, val, map->priv);
                map->write_b(addr + 1, val >> 8, map->priv);
            }
        }
    }
}

/* Beige (MTTCG phase 4b): LOCK'd instructions with processors at the same
   time (BEIGE_SMP_THREADS=2). Each runs as the interpreter has it, but with
   its processor's TLB tables swapped for empty ones (mem_atomic_begin()), so
   every access to its operand comes here: the first takes a copy of the
   aligned quadword holding it with one atomic load, the instruction reads
   and writes that copy, and mem_atomic_end() puts it back with one host
   compare-and-swap. If another processor stored into the quadword meanwhile
   (a plain MOV releasing a spinlock, say) the swap fails and the
   instruction runs again (cpu_atomic_run(), 386_dynarec.c). What cannot be
   done so -- an operand that crosses its quadword, memory that is not plain
   RAM, debug registers armed -- gives up, and the instruction runs as
   before, but alone: the other processors kept out of guest code meanwhile
   (cpu_exclusive_begin(), cpu_lock.c). */
#ifdef CPU_FX
extern uintptr_t *mem_atomic_inv_lookup;
extern page_t   **mem_atomic_inv_page;
#else
uintptr_t *mem_atomic_inv_lookup; /* 2M entries of LOOKUP_INV, for both read and write */
page_t   **mem_atomic_inv_page;   /* 1M NULLs */

void
mem_atomic_init(void)
{
    if (!mem_atomic_inv_lookup) {
        mem_atomic_inv_lookup = (uintptr_t *) malloc((2 << 20) * sizeof(uintptr_t));
        memset(mem_atomic_inv_lookup, 0xff, (2 << 20) * sizeof(uintptr_t));
        mem_atomic_inv_page = (page_t **) calloc(1 << 20, sizeof(page_t *));
    }
    mem_tlb_point_hi();
}
#endif

void
mem_atomic_begin(void)
{
    cpu_state.pc_atomic_save_read  = readlookup2;
    cpu_state.pc_atomic_save_write = writelookup2;
    cpu_state.pc_atomic_save_page  = page_lookup;
    readlookup2                    = mem_atomic_inv_lookup;
    writelookup2                   = mem_atomic_inv_lookup;
    page_lookup                    = mem_atomic_inv_page;
    cpu_state.pc_atomic_state      = 0;
    cpu_state.pc_atomic_wr         = 0;
    cpu_state.pc_atomic_rmw        = 1;
}

/* The quadword's code marks, as mem_write_raml_page() makes them */
static void
mem_atomic_mark(uint32_t phys)
{
    page_t *page = &pages[phys >> 12];

    for (uint32_t addr = phys; addr < (phys + 8); addr += 4) {
        uint64_t mask        = (uint64_t) 1 << ((addr >> PAGE_MASK_SHIFT) & PAGE_MASK_MASK);
        int      byte_offset = (addr >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;
        uint64_t byte_mask   = (uint64_t) 0xf << (addr & PAGE_BYTE_MASK_MASK);

        __atomic_fetch_or(&page->dirty_mask, mask, __ATOMIC_RELAXED);
        __atomic_fetch_or(&page->byte_dirty_mask[byte_offset], byte_mask, __ATOMIC_RELAXED);
        if (!page_in_evict_list(page) && ((page->code_present_mask & mask) || (page->byte_code_present_mask[byte_offset] & byte_mask)))
            page_add_to_evict_list(page);
    }
}

/* 0 committed (or nothing to write, or the instruction faulted), 1 another
   processor's store came between: run it again, 2 given up: run it plainly */
int
mem_atomic_end(void)
{
    readlookup2             = cpu_state.pc_atomic_save_read;
    writelookup2            = cpu_state.pc_atomic_save_write;
    page_lookup             = cpu_state.pc_atomic_save_page;
    cpu_state.pc_atomic_rmw = 0;
    if (cpu_state.pc_atomic_state == 2)
        return 2;
    if (cpu_state.abrt || (cpu_state.pc_atomic_state != 1) || (cpu_state.pc_atomic_cur == cpu_state.pc_atomic_old))
        return 0;
    uint64_t expected = cpu_state.pc_atomic_old;
    if (!__atomic_compare_exchange_n((uint64_t *) &ram[cpu_state.pc_atomic_phys], &expected, cpu_state.pc_atomic_cur, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        return 1;
    mem_atomic_mark(cpu_state.pc_atomic_phys);
    return 0;
}

/* The first few are logged: a locked instruction that runs alone stops the
   other processors meanwhile (slow if frequent). */
static uint64_t
mem_atomic_give_up(uint32_t addr, const char *why)
{
    static int logged;

    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 32)
        always_log("CPU %i: a locked instruction at %04X:%08X runs alone (%s, address %08X)\n",
                   cpu_state.pc_index, CS, cpu_state.oldpc, why, addr);
    cpu_state.pc_atomic_state = 2;
    return 0;
}

static uint64_t
mem_atomic_access(uint32_t addr, int n, int write, uint64_t val)
{
    const uint32_t lin = addr & ~7;
    const int      off = addr & 7;
    uint64_t       r   = 0;

    if ((cpu_state.pc_atomic_state == 2) || cpu_state.abrt)
        return 0;
    if ((off + n) > 8)
        return mem_atomic_give_up(addr, "crosses its quadword");
    if (cpu_state.pc_atomic_state == 0) {
        uint64_t       a = addr;
        mem_mapping_t *rm;
        mem_mapping_t *wm;

        if (cpu_dr_armed)
            return mem_atomic_give_up(addr, "debug registers armed");
        if (cr0 >> 31) {
            a = mmutranslatereal(addr, write);
            if (cpu_state.abrt)
                return 0;
            if (a > 0xffffffffULL)
                return mem_atomic_give_up(addr, "translates above 4 GB");
        }
        a &= rammask;
        rm = read_mapping[a >> MEM_GRANULARITY_BITS];
        wm = write_mapping[a >> MEM_GRANULARITY_BITS];
        if (!rm || !wm || (rm->read_l != mem_read_raml) || (wm->write_l != mem_write_raml) || ((a >> 12) >= pages_sz))
            return mem_atomic_give_up(addr, "not plain RAM");
        cpu_state.pc_atomic_lin   = lin;
        cpu_state.pc_atomic_phys  = (uint32_t) a & ~7;
        cpu_state.pc_atomic_old   = __atomic_load_n((uint64_t *) &ram[cpu_state.pc_atomic_phys], __ATOMIC_SEQ_CST);
        cpu_state.pc_atomic_cur   = cpu_state.pc_atomic_old;
        cpu_state.pc_atomic_wr    = write;
        cpu_state.pc_atomic_state = 1;
    } else if (lin != cpu_state.pc_atomic_lin)
        return mem_atomic_give_up(addr, "a second quadword");
    if (write && !cpu_state.pc_atomic_wr) {
        if (cr0 >> 31) {
            mmutranslatereal(addr, 1);
            if (cpu_state.abrt)
                return 0;
        }
        cpu_state.pc_atomic_wr = 1;
    }
    if (write)
        memcpy(((uint8_t *) &cpu_state.pc_atomic_cur) + off, &val, n);
    else
        memcpy(&r, ((uint8_t *) &cpu_state.pc_atomic_cur) + off, n);
    return r;
}

/* Before a guest access goes to a handler of map: any but the VGA window's
   own can change what the window's writes do. Not needed on a mem_hp hit:
   those are with paging on, when vga_window is never set. Nor where
   codegen_ops_rep.c calls a handler itself: with paging off, the element
   before has been here with the same mapping. */
static __inline mem_mapping_t *
mem_handler_map(mem_mapping_t *map)
{
    if (map != vga_window.map)
        vga_window_drop();

    return map;
}

/* A write of 1, 2 or 4 bytes to physical addr by the handlers of map, in
   smaller parts if it has none of that size. */
static __attribute__((noinline)) void
mem_handler_write(const mem_mapping_t *map, uint32_t addr, uint32_t val, int size)
{
    if ((size == 4) && map->write_l)
        map->write_l(addr, val, map->priv);
    else if ((size > 1) && map->write_w) {
        map->write_w(addr, val, map->priv);
        if (size == 4)
            map->write_w(addr + 2, val >> 16, map->priv);
    } else if (map->write_b) {
        for (int i = 0; i < size; i++)
            map->write_b(addr + i, val >> (i << 3), map->priv);
    }
}

/* The first write to A0000-AFFFF by a handler of map, and the second since
   the last drop, which has the window looked at. The first does not: programs
   that write one byte for each port access would only lose by it. If the card
   takes the window, this write changes nothing it looked at. The map cannot
   change without a flush, which clears vga_window.map. Never with more than
   one processor (vga_window_t, cpu.h). */
static __attribute__((noinline)) void
mem_vga_window_write(const mem_mapping_t *map, uint32_t addr, uint32_t val, int size)
{
    if (map != vga_window.map) {
        vga_window.map   = map;
        vga_window.whole = 1;
        for (uint32_t c = 0xa0000; c < 0xb0000; c += MEM_GRANULARITY_SIZE)
            vga_window.whole &= (write_mapping[c >> MEM_GRANULARITY_BITS] == map);
    }
    if ((++vga_window.seen == 2) && vga_window.whole && mem_vga_window_set && !cpu_lock_active && mem_on_cpu_thread())
        mem_vga_window_set(map);

    mem_handler_write(map, addr, val, size);
}

/* The short way for an aligned guest write that only has to go to a handler:
   a mem_hp hit, or paging off and no RAM page. Returns 0 with nothing done if
   it is of another kind. The caller holds the big lock. */
static inline __attribute__((always_inline)) int
mem_write_direct(uint32_t addr, uint32_t val, const int size)
{
    const mem_mapping_t *map;

    if (addr & (size - 1))
        return 0;

    if (cr0 >> 31) {
        const mem_hp_entry_t *hp = mem_hp_lookup(addr, 1);

        if (hp == NULL)
            return 0;
        addr = (hp->phys | (addr & 0xfff)) & rammask;
        map  = write_mapping[addr >> MEM_GRANULARITY_BITS];
        if (!map)
            return 1;
    } else {
        if (cpu_dr_armed || mem_held_num || mem_page_lookup(addr >> 12) || GDBSTUB_WATCHED(addr))
            return 0;
        mem_logical_addr = addr;
        high_page        = 0;
        addr &= rammask;
        map = write_mapping[addr >> MEM_GRANULARITY_BITS];
        if (!map)
            return 1;
        if ((map == vga_window.map) && (vga_window.seen != 1))
            vga_window.seen++;
        else if ((addr >> 16) == 0x000a) {
            mem_vga_window_write(map, addr, val, size);
            return 1;
        } else
            vga_window_drop();
    }

    if ((size == 4) && map->write_l)
        map->write_l(addr, val, map->priv);
    else if ((size == 2) && map->write_w)
        map->write_w(addr, val, map->priv);
    else if ((size == 1) && map->write_b)
        map->write_b(addr, val, map->priv);
    else
        mem_handler_write(map, addr, val, size);
    return 1;
}

/* Beige: with processors at the same time, an access that misses the lookup
   tables but ends in plain RAM goes without the big lock: the walk, the
   tables and what an access leaves behind are the processor's own, and the
   RAM handlers do nothing else but mark a code page dirty, which is atomic
   and has the evict list's own lock. An OS that empties its TLB at each
   system call makes millions of them a second. Only the common kind: aligned,
   paging on, no entry held, no breakpoint, and not a page known to be behind
   a handler, which needs the lock from the start. */
static __inline int
mem_lock_free(uint32_t addr, uint32_t size, int rw)
{
    return cpu_atomic_active && !(addr & (size - 1)) && (cr0 >> 31) && !cpu_dr_armed && !mem_held_num &&
           (mem_hp[rw][MEM_HP_INDEX(addr)].tag != ((addr >> 12) | MEM_HP_VALID)) && !is_pcjr;
}

/* Whether bus address addr is in a mapping of table whose handler is the one
   of plain RAM, without the big lock. Not while mem_mapping_recalc() rebuilds
   the table on another thread: RAM may show there before what covers it is
   put back. A map another processor changes just after is seen in time: it
   marks this one's tables stale once the change is complete, so the entry
   this access makes goes before this processor's next block. (A device
   thread, which moves only its own card's mappings, never had the big
   lock.) */
#define mem_map_is_ram(table, addr, member, handler)                                       \
    __extension__({                                                                        \
        const uint32_t       seq_ = __atomic_load_n(&mem_mapping_seq, __ATOMIC_ACQUIRE);   \
        const mem_mapping_t *map_ = __atomic_load_n(&(table)[(addr) >> MEM_GRANULARITY_BITS], __ATOMIC_RELAXED); \
        const int            ram_ = (map_ != NULL) && (map_->member == (handler));         \
                                                                                           \
        __atomic_thread_fence(__ATOMIC_ACQUIRE);                                           \
        ram_ && !(seq_ & 1) && (__atomic_load_n(&mem_mapping_seq, __ATOMIC_RELAXED) == seq_); \
    })

static uint8_t
readmembl_o(uint32_t addr)
{
    if (UNLIKELY(cpu_state.pc_atomic_rmw))
        return (uint8_t) mem_atomic_access(addr, 1, 0, 0);
    BQL_SCOPE_UNLESS(mem_lock_free(addr, 1, 0)); /* Beige */
    mem_mapping_t *map;
    uint64_t       a;
    const mem_hp_entry_t *hp;

    if (((hp = mem_hp_lookup(addr, 0)) != NULL)) {
        const uint32_t hp_addr = (hp->phys | (addr & 0xfff)) & mem_read_rammask(addr);

        map = read_mapping[hp_addr >> MEM_GRANULARITY_BITS];
        if (map && map->read_b)
            return map->read_b(hp_addr, map->priv);
    }

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 0) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
        return *(uint8_t *) (mem_held_hit + addr);

    GDBSTUB_MEM_ACCESS(addr, GDBSTUB_MEM_READ, 1);
    if (cpu_dr_armed)
        mem_debug_check_addr(addr, cpu_read_type);

    addr64           = (uint64_t) addr;
    mem_logical_addr = addr;

    high_page = 0;

    if (cr0 >> 31) {
        a      = mmutranslate_read(addr);
        addr64 = (uint32_t) a;

        if (a > 0xffffffffULL)
            return 0xff;
    }
    addr = (uint32_t) (addr64 & mem_read_rammask(addr));

    if (!bql_scope_) {
        if (mem_map_is_ram(read_mapping, addr, read_b, mem_read_ram))
            return mem_read_ram(addr, NULL);
        BQL_SCOPE_TAKE();
    }
    map = mem_handler_map(read_mapping[addr >> MEM_GRANULARITY_BITS]);
    if (map && map->read_b) {
        mem_hp_fill(mem_logical_addr, addr64, 0);
        return map->read_b(addr, map->priv);
    }

    return 0xff;
}

/* Beige: nothing after the load goes before it (mem_tso.h) */
uint8_t
readmembl(uint32_t addr)
{
    const uint8_t v = readmembl_o(addr);

    mem_tso_load_fence();
    return v;
}

void
writemembl(uint32_t addr, uint8_t val)
{
    mem_tso_store_fence(); /* Beige: nothing before the store goes after it (mem_tso.h) */
    if (UNLIKELY(cpu_state.pc_atomic_rmw)) {
        mem_atomic_access(addr, 1, 1, val);
        return;
    }
    BQL_SCOPE_UNLESS(mem_lock_free(addr, 1, 1)); /* Beige */
    mem_mapping_t *map;
    uint64_t       a;

    if (mem_write_direct(addr, val, 1))
        return;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 0) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
        *(uint8_t *) (mem_held_hit + addr) = val;
        return;
    }

    GDBSTUB_MEM_ACCESS(addr, GDBSTUB_MEM_WRITE, 1);
    if (cpu_dr_armed)
        mem_debug_check_addr(addr, 2);

    addr64           = (uint64_t) addr;
    mem_logical_addr = addr;

    high_page = 0;

    if (mem_page_lookup(addr >> 12) && mem_page_lookup(addr >> 12)->write_b) {
        if (mem_page_lookup(addr >> 12)->write_b != mem_write_ramb_page)
            BQL_SCOPE_TAKE();
        mem_page_lookup(addr >> 12)->write_b(addr, val, mem_page_lookup(addr >> 12));
        return;
    }

    if (cr0 >> 31) {
        a      = mmutranslate_write(addr);
        addr64 = (uint32_t) a;

        if (a > 0xffffffffULL)
            return;
    }
    addr = (uint32_t) (addr64 & rammask);

    if (!bql_scope_) {
        if (mem_map_is_ram(write_mapping, addr, write_b, mem_write_ram)) {
            mem_write_ram(addr, val, NULL);
            return;
        }
        BQL_SCOPE_TAKE();
    }
    map = mem_handler_map(write_mapping[addr >> MEM_GRANULARITY_BITS]);
    if (map && map->write_b) {
        mem_hp_fill(mem_logical_addr, addr64, 1);
        map->write_b(addr, val, map->priv);
    }
}

/* The physical address of an aligned access whose translate step walked
   nothing (MMUT_UNWALKED) and whose entry is gone: a flush or an eviction on
   the CPU thread came between the two, such as an I/O read handler's that
   remaps memory. No such handler changes the page tables, so the walk finds
   what the translate step's entry stood for; the access then goes through
   the memory map as it is now. A fault leaves cpu_state.abrt set: the access
   is not made, and the instruction stops there as it would at a fault of
   its translate step. */
static uint32_t
mem_no_mmut_walk(uint32_t addr, int write)
{
    const uint64_t a = mmutranslatereal(addr, write);

    if (cpu_state.abrt)
        return MMUT_UNWALKED;
    high_page = high_page || (a > 0xffffffffULL);
    return (uint32_t) a;
}

/* Non-zero if the walk faulted. */
static __inline int
mem_no_mmut_walk_n(uint32_t addr, uint32_t *a64, int num, int write)
{
    if ((cr0 >> 31) && (a64[0] == MMUT_UNWALKED) && !(addr & (num - 1))) {
        const uint32_t a = mem_no_mmut_walk(addr, write);

        if (cpu_state.abrt)
            return 1;
        for (int i = 0; i < num; i++)
            a64[i] = a + i;
    }
    return 0;
}

/* Read a byte from memory without MMU translation - result of previous MMU translation passed as value. */
static uint8_t
readmembl_no_mmut_body(uint32_t addr, uint32_t a64)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;

    GDBSTUB_MEM_ACCESS(addr, GDBSTUB_MEM_READ, 1);

    mem_logical_addr = addr;

    if (cr0 >> 31) {
        if (cpu_state.abrt || high_page)
            return 0xff;

        addr = a64 & rammask;
    } else
        addr &= mem_read_rammask(addr);

    map = mem_handler_map(read_mapping[addr >> MEM_GRANULARITY_BITS]);
    if (map && map->read_b)
        return map->read_b(addr, map->priv);

    return 0xff;
}

static uint8_t
readmembl_no_mmut_o(uint32_t addr, uint32_t a64)
{
    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 0) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
        return *(uint8_t *) (mem_held_hit + addr);

    if ((cr0 >> 31) && (a64 == MMUT_UNWALKED)) {
        a64 = mem_no_mmut_walk(addr, 0);
        if (cpu_state.abrt)
            return 0xff;
    }

    return readmembl_no_mmut_body(addr, a64);
}

/* Beige: nothing after the load goes before it (mem_tso.h) */
uint8_t
readmembl_no_mmut(uint32_t addr, uint32_t a64)
{
    const uint8_t v = readmembl_no_mmut_o(addr, a64);

    mem_tso_load_fence();
    return v;
}

/* Write a byte to memory without MMU translation - result of previous MMU translation passed as value. */
static void
writemembl_no_mmut_body(uint32_t addr, uint32_t a64, uint8_t val)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;

    GDBSTUB_MEM_ACCESS(addr, GDBSTUB_MEM_WRITE, 1);

    mem_logical_addr = addr;

    if (mem_page_lookup(addr >> 12) && mem_page_lookup(addr >> 12)->write_b) {
        mem_page_lookup(addr >> 12)->write_b(addr, val, mem_page_lookup(addr >> 12));
        return;
    }

    if (cr0 >> 31) {
        if (cpu_state.abrt || high_page)
            return;

        addr = a64 & rammask;
    } else
        addr &= rammask;

    map = mem_handler_map(write_mapping[addr >> MEM_GRANULARITY_BITS]);
    if (map && map->write_b)
        map->write_b(addr, val, map->priv);
}

void
writemembl_no_mmut(uint32_t addr, uint32_t a64, uint8_t val)
{
    mem_tso_store_fence(); /* Beige: nothing before the store goes after it (mem_tso.h) */
    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 0) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
        *(uint8_t *) (mem_held_hit + addr) = val;
        return;
    }

    if ((cr0 >> 31) && (a64 == MMUT_UNWALKED)) {
        a64 = mem_no_mmut_walk(addr, 1);
        if (cpu_state.abrt)
            return;
    }

    writemembl_no_mmut_body(addr, a64, val);
}

/* #AC (Pentium Vol. 3, 14.17, Interrupt 17): with CR0.AM and EFLAGS.AC
   set, a misaligned data access at CPL 3 faults with error code 0 before
   any of it is done. Misaligned accesses always reach the helpers below
   (the inline fast paths take aligned ones only). cpl_override marks the
   implicit supervisor accesses (descriptor tables, TSS) and the debugger's,
   which are never checked. */
static __attribute__((noinline, cold)) int
mem_ac_fault_check(void)
{
    if (!(cpu_state.eflags & AC_FLAG) || cpl_override || cpu_state.abrt ||
        ((CPL != 3) && !(cpu_state.eflags & VM_FLAG)))
        return 0;

    cpu_state.abrt = ABRT_AC;
    abrt_error     = 0;
    return 1;
}

static __inline int
mem_ac_fault(uint32_t addr, uint32_t mask)
{
    if (UNLIKELY((addr & mask) && (cr0 & AM_FLAG)))
        return mem_ac_fault_check();

    return 0;
}

static uint16_t
readmemwl_o(uint32_t addr)
{
    if (UNLIKELY(cpu_state.pc_atomic_rmw))
        return (uint16_t) mem_atomic_access(addr, 2, 0, 0);
    BQL_SCOPE_UNLESS(mem_lock_free(addr, 2, 0)); /* Beige */
    mem_mapping_t *map;
    uint64_t       a;
    const mem_hp_entry_t *hp;

    if (!(addr & 1) && ((hp = mem_hp_lookup(addr, 0)) != NULL)) {
        const uint32_t hp_addr = (hp->phys | (addr & 0xfff)) & mem_read_rammask(addr);

        map = read_mapping[hp_addr >> MEM_GRANULARITY_BITS];
        if (map && map->read_w)
            return map->read_w(hp_addr, map->priv);
    }

    if (mem_ac_fault(addr, 1))
        return 0xffff;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 1) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
        return *(uint16_t *) (mem_held_hit + addr);

    addr64a[0] = addr;
    addr64a[1] = addr + 1;
    if (cpu_dr_armed) {
        mem_debug_check_addr(addr, cpu_read_type);
        mem_debug_check_addr(addr + 1, cpu_read_type);
    }
    GDBSTUB_MEM_ACCESS_FAST(addr64a, GDBSTUB_MEM_READ, 2);

    mem_logical_addr = addr;

    high_page = 0;

    if (addr & 1) {
        uint32_t       large_offset = is_compare ? 1048576 : 0;
        uintptr_t     *rl2 = &(readlookup2[large_offset | (addr >> 12)]);

        if (!cpu_cyrix_alignment || (addr & 7) == 7)
            cycles -= mem_read_misaligned_cycles(addr);
        if ((addr & 0xfff) > 0xffe) {
            if (cr0 >> 31) {
                for (uint8_t i = 0; i < 2; i++) {
                    a          = mmutranslate_read(addr + i);
                    addr64a[i] = (uint32_t) a;

                    if (a > 0xffffffffULL)
                        return 0xffff;
                }
            }

            return readmembl_no_mmut_body(addr, addr64a[0]) | (((uint16_t) readmembl_no_mmut_body(addr + 1, addr64a[1])) << 8);
        } else if (*rl2 != (uintptr_t) LOOKUP_INV)
            return *(uint16_t *) (*rl2 + addr);
        else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
            return *(uint16_t *) (mem_held_hit + addr);
    }

    if (cr0 >> 31) {
        a          = mmutranslate_read(addr);
        addr64a[0] = (uint32_t) a;

        if (a > 0xffffffffULL)
            return 0xffff;
    } else
        addr64a[0] = (uint64_t) addr;

    addr = addr64a[0] & mem_read_rammask(addr);

    if (!bql_scope_) {
        if (mem_map_is_ram(read_mapping, addr, read_w, mem_read_ramw))
            return mem_read_ramw(addr, NULL);
        BQL_SCOPE_TAKE();
    }
    map = mem_handler_map(read_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->read_w) {
        mem_hp_fill(mem_logical_addr, addr64a[0], 0);
        return map->read_w(addr, map->priv);
    }

    if (map && map->read_b) {
        return map->read_b(addr, map->priv) | ((uint16_t) (map->read_b(addr + 1, map->priv)) << 8);
    }

    return 0xffff;
}

/* Beige: nothing after the load goes before it (mem_tso.h) */
uint16_t
readmemwl(uint32_t addr)
{
    const uint16_t v = readmemwl_o(addr);

    mem_tso_load_fence();
    return v;
}

void
writememwl(uint32_t addr, uint16_t val)
{
    mem_tso_store_fence(); /* Beige: nothing before the store goes after it (mem_tso.h) */
    if (UNLIKELY(cpu_state.pc_atomic_rmw)) {
        mem_atomic_access(addr, 2, 1, val);
        return;
    }
    BQL_SCOPE_UNLESS(mem_lock_free(addr, 2, 1)); /* Beige */
    mem_mapping_t *map;
    uint64_t       a;

    if (mem_write_direct(addr, val, 2))
        return;

    if (mem_ac_fault(addr, 1))
        return;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 1) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
        *(uint16_t *) (mem_held_hit + addr) = val;
        return;
    }

    addr64a[0] = addr;
    addr64a[1] = addr + 1;
    if (cpu_dr_armed) {
        mem_debug_check_addr(addr, 2);
        mem_debug_check_addr(addr + 1, 2);
    }
    GDBSTUB_MEM_ACCESS_FAST(addr64a, GDBSTUB_MEM_WRITE, 2);

    mem_logical_addr = addr;

    high_page = 0;

    if (addr & 1) {
        if (!cpu_cyrix_alignment || (addr & 7) == 7)
            cycles -= timing_misaligned;
        if ((addr & 0xfff) > 0xffe) {
            if (cr0 >> 31) {
                for (uint8_t i = 0; i < 2; i++) {
                    /* A page with a valid lookup is already translated: take its physical
                       address from the lookup, since writing the first half can recycle
                       the entry and the second half then falls back to addr64a[]. */
                    if (mem_page_lookup((addr + i) >> 12) && mem_page_lookup((addr + i) >> 12)->write_b) {
                        a          = ((uint64_t) (mem_page_lookup((addr + i) >> 12) - pages) << 12) | ((addr + i) & 0xfff);
                        addr64a[i] = (uint32_t) a;
                    } else {
                        a          = mmutranslate_write(addr + i);
                        addr64a[i] = (uint32_t) a;

                        if (a > 0xffffffffULL)
                            return;
                    }
                }
            }

            /* No need to waste precious CPU host cycles on mmutranslate's that were already done, just pass
               their result as a parameter to be used if needed. */
            writemembl_no_mmut_body(addr, addr64a[0], val);
            writemembl_no_mmut_body(addr + 1, addr64a[1], val >> 8);
            return;
        } else if (writelookup2[addr >> 12] != (uintptr_t) LOOKUP_INV) {
            *(uint16_t *) (writelookup2[addr >> 12] + addr) = val;
            return;
        } else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
            *(uint16_t *) (mem_held_hit + addr) = val;
            return;
        }
    }

    if (mem_page_lookup(addr >> 12) && mem_page_lookup(addr >> 12)->write_w) {
        if (mem_page_lookup(addr >> 12)->write_w != mem_write_ramw_page)
            BQL_SCOPE_TAKE();
        mem_page_lookup(addr >> 12)->write_w(addr, val, mem_page_lookup(addr >> 12));
        return;
    }

    if (cr0 >> 31) {
        a          = mmutranslate_write(addr);
        addr64a[0] = (uint32_t) a;

        if (a > 0xffffffffULL)
            return;
    }

    addr = addr64a[0] & rammask;

    if (!bql_scope_) {
        if (mem_map_is_ram(write_mapping, addr, write_w, mem_write_ramw)) {
            mem_write_ramw(addr, val, NULL);
            return;
        }
        BQL_SCOPE_TAKE();
    }
    map = mem_handler_map(write_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->write_w) {
        mem_hp_fill(mem_logical_addr, addr64a[0], 1);
        map->write_w(addr, val, map->priv);
        return;
    }

    if (map && map->write_b) {
        mem_hp_fill(mem_logical_addr, addr64a[0], 1);
        mem_handler_write(map, addr, val, 2);
        return;
    }
}

/* Read a word from memory without MMU translation - results of previous MMU translation passed as array. */
static uint16_t
readmemwl_no_mmut_body(uint32_t addr, uint32_t *a64)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;

    GDBSTUB_MEM_ACCESS(addr, GDBSTUB_MEM_READ, 2);

    mem_logical_addr = addr;

    if (addr & 1) {
        uint32_t       large_offset = is_compare ? 1048576 : 0;
        uintptr_t     *rl2 = &(readlookup2[large_offset | (addr >> 12)]);

        if (!cpu_cyrix_alignment || (addr & 7) == 7)
            cycles -= timing_misaligned;
        if ((addr & 0xfff) > 0xffe) {
            if (cr0 >> 31) {
                if (cpu_state.abrt || high_page)
                    return 0xffff;
            }

            return readmembl_no_mmut_body(addr, a64[0]) | (((uint16_t) readmembl_no_mmut_body(addr + 1, a64[1])) << 8);
        } else if (*rl2 != (uintptr_t) LOOKUP_INV)
            return *(uint16_t *) (*rl2 + addr);
        else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
            return *(uint16_t *) (mem_held_hit + addr);
    }

    if (cr0 >> 31) {
        if (cpu_state.abrt || high_page)
            return 0xffff;

        addr = (uint32_t) (a64[0] & rammask);
    } else
        addr &= mem_read_rammask(addr);

    map = mem_handler_map(read_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->read_w)
        return map->read_w(addr, map->priv);

    if (map && map->read_b) {
        return map->read_b(addr, map->priv) | ((uint16_t) (map->read_b(addr + 1, map->priv)) << 8);
    }

    return 0xffff;
}

static uint16_t
readmemwl_no_mmut_o(uint32_t addr, uint32_t *a64)
{
    if (mem_ac_fault(addr, 1))
        return 0xffff;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 1) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
        return *(uint16_t *) (mem_held_hit + addr);

    if (mem_no_mmut_walk_n(addr, a64, 2, 0))
        return 0xffff;

    return readmemwl_no_mmut_body(addr, a64);
}

/* Beige: nothing after the load goes before it (mem_tso.h) */
uint16_t
readmemwl_no_mmut(uint32_t addr, uint32_t *a64)
{
    const uint16_t v = readmemwl_no_mmut_o(addr, a64);

    mem_tso_load_fence();
    return v;
}

/* Write a word to memory without MMU translation - results of previous MMU translation passed as array. */
static void
writememwl_no_mmut_body(uint32_t addr, uint32_t *a64, uint16_t val)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;

    GDBSTUB_MEM_ACCESS(addr, GDBSTUB_MEM_WRITE, 2);

    mem_logical_addr = addr;

    if (addr & 1) {
        if (!cpu_cyrix_alignment || (addr & 7) == 7)
            cycles -= timing_misaligned;
        if ((addr & 0xfff) > 0xffe) {
            if (cr0 >> 31) {
                if (cpu_state.abrt || high_page)
                    return;
            }

            writemembl_no_mmut_body(addr, a64[0], val);
            writemembl_no_mmut_body(addr + 1, a64[1], val >> 8);
            return;
        } else if (writelookup2[addr >> 12] != (uintptr_t) LOOKUP_INV) {
            *(uint16_t *) (writelookup2[addr >> 12] + addr) = val;
            return;
        } else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
            *(uint16_t *) (mem_held_hit + addr) = val;
            return;
        }
    }

    if (mem_page_lookup(addr >> 12) && mem_page_lookup(addr >> 12)->write_w) {
        mem_page_lookup(addr >> 12)->write_w(addr, val, mem_page_lookup(addr >> 12));
        return;
    }

    if (cr0 >> 31) {
        if (cpu_state.abrt || high_page)
            return;

        addr = (uint32_t) (a64[0] & rammask);
    } else
        addr &= rammask;

    map = mem_handler_map(write_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->write_w) {
        map->write_w(addr, val, map->priv);
        return;
    }

    if (map && map->write_b) {
        map->write_b(addr, val, map->priv);
        map->write_b(addr + 1, val >> 8, map->priv);
        return;
    }
}

void
writememwl_no_mmut(uint32_t addr, uint32_t *a64, uint16_t val)
{
    mem_tso_store_fence(); /* Beige: nothing before the store goes after it (mem_tso.h) */
    if (mem_ac_fault(addr, 1))
        return;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 1) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
        *(uint16_t *) (mem_held_hit + addr) = val;
        return;
    }

    if (mem_no_mmut_walk_n(addr, a64, 2, 1))
        return;

    writememwl_no_mmut_body(addr, a64, val);
}

static uint32_t
readmemll_o(uint32_t addr)
{
    if (UNLIKELY(cpu_state.pc_atomic_rmw))
        return (uint32_t) mem_atomic_access(addr, 4, 0, 0);
    BQL_SCOPE_UNLESS(mem_lock_free(addr, 4, 0)); /* Beige */
    mem_mapping_t *map;
    int            i;
    uint64_t       a = 0x0000000000000000ULL;
    const mem_hp_entry_t *hp;

    if (!(addr & 3) && ((hp = mem_hp_lookup(addr, 0)) != NULL)) {
        const uint32_t hp_addr = (hp->phys | (addr & 0xfff)) & mem_read_rammask(addr);

        map = read_mapping[hp_addr >> MEM_GRANULARITY_BITS];
        if (map && map->read_l)
            return map->read_l(hp_addr, map->priv);
    }

    if (mem_ac_fault(addr, 3))
        return 0xffffffff;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 3) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
        return *(uint32_t *) (mem_held_hit + addr);

    for (i = 0; i < 4; i++)
        addr64a[i] = (uint64_t) (addr + i);
    if (cpu_dr_armed)
        for (i = 0; i < 4; i++)
            mem_debug_check_addr(addr + i, cpu_read_type);
    GDBSTUB_MEM_ACCESS_FAST(addr64a, GDBSTUB_MEM_READ, 4);

    mem_logical_addr = addr;

    high_page = 0;

    if (addr & 3) {
        uint32_t       large_offset = is_compare ? 1048576 : 0;
        uintptr_t     *rl2 = &(readlookup2[large_offset | (addr >> 12)]);

        if (!cpu_cyrix_alignment || (addr & 7) > 4)
            cycles -= mem_read_misaligned_cycles(addr);
        if ((addr & 0xfff) > 0xffc) {
            if (cr0 >> 31) {
                for (i = 0; i < 4; i++) {
                    if (i == 0) {
                        a          = mmutranslate_read(addr + i);
                        addr64a[i] = (uint32_t) a;
                    } else if (!((addr + i) & 0xfff)) {
                        a          = mmutranslate_read(addr + 3);
                        addr64a[i] = (uint32_t) a;
                        if (!cpu_state.abrt) {
                            a          = (a & ~0xfffLL) | ((uint64_t) ((addr + i) & 0xfff));
                            addr64a[i] = (uint32_t) a;
                        }
                    } else {
                        a          = (a & ~0xfffLL) | ((uint64_t) ((addr + i) & 0xfff));
                        addr64a[i] = (uint32_t) a;
                    }

                    if (a > 0xffffffffULL)
                        return 0xffff;
                }
            }

            /* No need to waste precious CPU host cycles on mmutranslate's that were already done, just pass
               their result as a parameter to be used if needed. */
            return readmemwl_no_mmut_body(addr, addr64a) | (((uint32_t) readmemwl_no_mmut_body(addr + 2, &(addr64a[2]))) << 16);
        } else if (*rl2 != (uintptr_t) LOOKUP_INV)
            return *(uint32_t *) (*rl2 + addr);
        else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
            return *(uint32_t *) (mem_held_hit + addr);
    }

    if (cr0 >> 31) {
        a          = mmutranslate_read(addr);
        addr64a[0] = (uint32_t) a;

        if (a > 0xffffffffULL)
            return 0xffffffff;
    }

    addr = addr64a[0] & mem_read_rammask(addr);

    if (!bql_scope_) {
        if (mem_map_is_ram(read_mapping, addr, read_l, mem_read_raml))
            return mem_read_raml(addr, NULL);
        BQL_SCOPE_TAKE();
    }
    map = mem_handler_map(read_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->read_l) {
        mem_hp_fill(mem_logical_addr, addr64a[0], 0);
        return map->read_l(addr, map->priv);
    }

    if (map && map->read_w)
        return map->read_w(addr, map->priv) | ((uint32_t) (map->read_w(addr + 2, map->priv)) << 16);

    if (map && map->read_b)
        return map->read_b(addr, map->priv) | ((uint32_t) (map->read_b(addr + 1, map->priv)) << 8) | ((uint32_t) (map->read_b(addr + 2, map->priv)) << 16) | ((uint32_t) (map->read_b(addr + 3, map->priv)) << 24);

    return 0xffffffff;
}

/* Beige: nothing after the load goes before it (mem_tso.h) */
uint32_t
readmemll(uint32_t addr)
{
    const uint32_t v = readmemll_o(addr);

    mem_tso_load_fence();
    return v;
}

void
writememll(uint32_t addr, uint32_t val)
{
    mem_tso_store_fence(); /* Beige: nothing before the store goes after it (mem_tso.h) */
    if (UNLIKELY(cpu_state.pc_atomic_rmw)) {
        mem_atomic_access(addr, 4, 1, val);
        return;
    }
    BQL_SCOPE_UNLESS(mem_lock_free(addr, 4, 1)); /* Beige */
    mem_mapping_t *map;
    int            i;
    uint64_t       a = 0x0000000000000000ULL;

    if (mem_write_direct(addr, val, 4))
        return;

    if (mem_ac_fault(addr, 3))
        return;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 3) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
        *(uint32_t *) (mem_held_hit + addr) = val;
        return;
    }

    for (i = 0; i < 4; i++)
        addr64a[i] = (uint64_t) (addr + i);
    if (cpu_dr_armed)
        for (i = 0; i < 4; i++)
            mem_debug_check_addr(addr + i, 2);
    GDBSTUB_MEM_ACCESS_FAST(addr64a, GDBSTUB_MEM_WRITE, 4);

    mem_logical_addr = addr;

    high_page = 0;

    if (addr & 3) {
        if (!cpu_cyrix_alignment || (addr & 7) > 4)
            cycles -= timing_misaligned;
        if ((addr & 0xfff) > 0xffc) {
            if (cr0 >> 31) {
                for (i = 0; i < 4; i++) {
                    /* A page with a valid lookup is already translated: take its physical
                       address from the lookup, since writing the first part can recycle
                       the entry and the rest then falls back to addr64a[]. */
                    if (mem_page_lookup((addr + i) >> 12) && mem_page_lookup((addr + i) >> 12)->write_b) {
                        a          = ((uint64_t) (mem_page_lookup((addr + i) >> 12) - pages) << 12) | ((addr + i) & 0xfff);
                        addr64a[i] = (uint32_t) a;
                    } else {
                        if (i == 0) {
                            a          = mmutranslate_write(addr + i);
                            addr64a[i] = (uint32_t) a;
                        } else if (!((addr + i) & 0xfff)) {
                            a          = mmutranslate_write(addr + 3);
                            addr64a[i] = (uint32_t) a;
                            if (!cpu_state.abrt) {
                                a          = (a & ~0xfffLL) | ((uint64_t) ((addr + i) & 0xfff));
                                addr64a[i] = (uint32_t) a;
                            }
                        } else {
                            a          = (a & ~0xfffLL) | ((uint64_t) ((addr + i) & 0xfff));
                            addr64a[i] = (uint32_t) a;
                        }

                        if (a > 0xffffffffULL)
                            return;
                    }
                }
            }

            /* No need to waste precious CPU host cycles on mmutranslate's that were already done, just pass
               their result as a parameter to be used if needed. */
            writememwl_no_mmut_body(addr, &(addr64a[0]), val);
            writememwl_no_mmut_body(addr + 2, &(addr64a[2]), val >> 16);
            return;
        } else if (writelookup2[addr >> 12] != (uintptr_t) LOOKUP_INV) {
            *(uint32_t *) (writelookup2[addr >> 12] + addr) = val;
            return;
        } else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
            *(uint32_t *) (mem_held_hit + addr) = val;
            return;
        }
    }

    if (mem_page_lookup(addr >> 12) && mem_page_lookup(addr >> 12)->write_l) {
        if (mem_page_lookup(addr >> 12)->write_l != mem_write_raml_page)
            BQL_SCOPE_TAKE();
        mem_page_lookup(addr >> 12)->write_l(addr, val, mem_page_lookup(addr >> 12));
        return;
    }

    if (cr0 >> 31) {
        a          = mmutranslate_write(addr);
        addr64a[0] = (uint32_t) a;

        if (a > 0xffffffffULL)
            return;
    }

    addr = addr64a[0] & rammask;

    if (!bql_scope_) {
        if (mem_map_is_ram(write_mapping, addr, write_l, mem_write_raml)) {
            mem_write_raml(addr, val, NULL);
            return;
        }
        BQL_SCOPE_TAKE();
    }
    map = mem_handler_map(write_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->write_l) {
        mem_hp_fill(mem_logical_addr, addr64a[0], 1);
        map->write_l(addr, val, map->priv);
        return;
    }
    if (map) {
        mem_hp_fill(mem_logical_addr, addr64a[0], 1);
        mem_handler_write(map, addr, val, 4);
    }
}

/* Read a long from memory without MMU translation - results of previous MMU translation passed as array. */
static uint32_t
readmemll_no_mmut_body(uint32_t addr, uint32_t *a64)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;

    GDBSTUB_MEM_ACCESS(addr, GDBSTUB_MEM_READ, 4);

    mem_logical_addr = addr;

    if (addr & 3) {
        uint32_t       large_offset = is_compare ? 1048576 : 0;
        uintptr_t     *rl2 = &(readlookup2[large_offset | (addr >> 12)]);

        if (!cpu_cyrix_alignment || (addr & 7) > 4)
            cycles -= timing_misaligned;
        if ((addr & 0xfff) > 0xffc) {
            if (cr0 >> 31) {
                if (cpu_state.abrt || high_page)
                    return 0xffffffff;
            }

            return readmemwl_no_mmut_body(addr, a64) | ((uint32_t) (readmemwl_no_mmut_body(addr + 2, &(a64[2]))) << 16);
        } else if (*rl2 != (uintptr_t) LOOKUP_INV)
            return *(uint32_t *) (*rl2 + addr);
        else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
            return *(uint32_t *) (mem_held_hit + addr);
    }

    if (cr0 >> 31) {
        if (cpu_state.abrt || high_page)
            return 0xffffffff;

        addr = (uint32_t) (a64[0] & rammask);
    } else
        addr &= mem_read_rammask(addr);

    map = mem_handler_map(read_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->read_l)
        return map->read_l(addr, map->priv);

    if (map && map->read_w)
        return map->read_w(addr, map->priv) | ((uint32_t) (map->read_w(addr + 2, map->priv)) << 16);

    if (map && map->read_b)
        return map->read_b(addr, map->priv) | ((uint32_t) (map->read_b(addr + 1, map->priv)) << 8) | ((uint32_t) (map->read_b(addr + 2, map->priv)) << 16) | ((uint32_t) (map->read_b(addr + 3, map->priv)) << 24);

    return 0xffffffff;
}

static uint32_t
readmemll_no_mmut_o(uint32_t addr, uint32_t *a64)
{
    if (mem_ac_fault(addr, 3))
        return 0xffffffff;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 3) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
        return *(uint32_t *) (mem_held_hit + addr);

    if (mem_no_mmut_walk_n(addr, a64, 4, 0))
        return 0xffffffff;

    return readmemll_no_mmut_body(addr, a64);
}

/* Beige: nothing after the load goes before it (mem_tso.h) */
uint32_t
readmemll_no_mmut(uint32_t addr, uint32_t *a64)
{
    const uint32_t v = readmemll_no_mmut_o(addr, a64);

    mem_tso_load_fence();
    return v;
}

/* Write a long to memory without MMU translation - results of previous MMU translation passed as array. */
static void
writememll_no_mmut_body(uint32_t addr, uint32_t *a64, uint32_t val)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;

    GDBSTUB_MEM_ACCESS(addr, GDBSTUB_MEM_WRITE, 4);

    mem_logical_addr = addr;

    if (addr & 3) {
        if (!cpu_cyrix_alignment || (addr & 7) > 4)
            cycles -= timing_misaligned;
        if ((addr & 0xfff) > 0xffc) {
            if (cr0 >> 31) {
                if (cpu_state.abrt || high_page)
                    return;
            }

            writememwl_no_mmut_body(addr, &(a64[0]), val);
            writememwl_no_mmut_body(addr + 2, &(a64[2]), val >> 16);
            return;
        } else if (writelookup2[addr >> 12] != (uintptr_t) LOOKUP_INV) {
            *(uint32_t *) (writelookup2[addr >> 12] + addr) = val;
            return;
        } else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
            *(uint32_t *) (mem_held_hit + addr) = val;
            return;
        }
    }

    if (mem_page_lookup(addr >> 12) && mem_page_lookup(addr >> 12)->write_l) {
        mem_page_lookup(addr >> 12)->write_l(addr, val, mem_page_lookup(addr >> 12));
        return;
    }

    if (cr0 >> 31) {
        if (cpu_state.abrt || high_page)
            return;

        addr = (uint32_t) (a64[0] & rammask);
    } else
        addr &= rammask;

    map = mem_handler_map(write_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->write_l) {
        map->write_l(addr, val, map->priv);
        return;
    }
    if (map && map->write_w) {
        map->write_w(addr, val, map->priv);
        map->write_w(addr + 2, val >> 16, map->priv);
        return;
    }
    if (map && map->write_b) {
        map->write_b(addr, val, map->priv);
        map->write_b(addr + 1, val >> 8, map->priv);
        map->write_b(addr + 2, val >> 16, map->priv);
        map->write_b(addr + 3, val >> 24, map->priv);
        return;
    }
}

void
writememll_no_mmut(uint32_t addr, uint32_t *a64, uint32_t val)
{
    mem_tso_store_fence(); /* Beige: nothing before the store goes after it (mem_tso.h) */
    if (mem_ac_fault(addr, 3))
        return;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 3) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
        *(uint32_t *) (mem_held_hit + addr) = val;
        return;
    }

    if (mem_no_mmut_walk_n(addr, a64, 4, 1))
        return;

    writememll_no_mmut_body(addr, a64, val);
}

static uint64_t
readmemql_o(uint32_t addr)
{
    if (UNLIKELY(cpu_state.pc_atomic_rmw))
        return mem_atomic_access(addr, 8, 0, 0);
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;
    int            i;
    uint64_t       a = 0x0000000000000000ULL;
    const mem_hp_entry_t *hp;

    if (!(addr & 7) && ((hp = mem_hp_lookup(addr, 0)) != NULL)) {
        const uint32_t hp_addr = (hp->phys | (addr & 0xfff)) & rammask;

        map = read_mapping[hp_addr >> MEM_GRANULARITY_BITS];
        if (map && map->read_l)
            return map->read_l(hp_addr, map->priv) | ((uint64_t) map->read_l(hp_addr + 4, map->priv) << 32);
    }

    if (mem_ac_fault(addr, 7))
        return 0xffffffffffffffffULL;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 7) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
        return *(uint64_t *) (mem_held_hit + addr);

    for (i = 0; i < 8; i++)
        addr64a[i] = (uint64_t) (addr + i);
    if (cpu_dr_armed)
        for (i = 0; i < 8; i++)
            mem_debug_check_addr(addr + i, cpu_read_type);
    GDBSTUB_MEM_ACCESS_FAST(addr64a, GDBSTUB_MEM_READ, 8);

    mem_logical_addr = addr;

    high_page = 0;

    if (addr & 7) {
        uint32_t       large_offset = is_compare ? 1048576 : 0;
        uintptr_t     *rl2 = &(readlookup2[large_offset | (addr >> 12)]);

        cycles -= timing_misaligned;
        if ((addr & 0xfff) > 0xff8) {
            if (cr0 >> 31) {
                for (i = 0; i < 8; i++) {
                    if (i == 0) {
                        a          = mmutranslate_read(addr + i);
                        addr64a[i] = (uint32_t) a;
                    } else if (!((addr + i) & 0xfff)) {
                        a          = mmutranslate_read(addr + 7);
                        addr64a[i] = (uint32_t) a;
                        if (!cpu_state.abrt) {
                            a          = (a & ~0xfffLL) | ((uint64_t) ((addr + i) & 0xfff));
                            addr64a[i] = (uint32_t) a;
                        }
                    } else {
                        a          = (a & ~0xfffLL) | ((uint64_t) ((addr + i) & 0xfff));
                        addr64a[i] = (uint32_t) a;
                    }

                    if (a > 0xffffffffULL)
                        return 0xffff;
                }
            }

            /* No need to waste precious CPU host cycles on mmutranslate's that were already done, just pass
               their result as a parameter to be used if needed. */
            return readmemll_no_mmut_body(addr, addr64a) | (((uint64_t) readmemll_no_mmut_body(addr + 4, &(addr64a[4]))) << 32);
        } else if (*rl2 != (uintptr_t) LOOKUP_INV)
            return *(uint64_t *) (*rl2 + addr);
        else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_r(addr)) != (uintptr_t) LOOKUP_INV))
            return *(uint64_t *) (mem_held_hit + addr);
    }

    if (cr0 >> 31) {
        a          = mmutranslate_read(addr);
        addr64a[0] = (uint32_t) a;

        if (a > 0xffffffffULL)
            return 0xffffffffffffffffULL;
    }

    addr = addr64a[0] & rammask;

    map = mem_handler_map(read_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->read_l) {
        mem_hp_fill(mem_logical_addr, addr64a[0], 0);
        return map->read_l(addr, map->priv) |
               ((uint64_t) map->read_l(addr + 4, map->priv) << 32);
    }

    if (map && map->read_w)
        return map->read_w(addr, map->priv) |
               ((uint64_t) map->read_w(addr + 2, map->priv) << 16) |
               ((uint64_t) map->read_w(addr + 4, map->priv) << 32) |
               ((uint64_t) map->read_w(addr + 6, map->priv) << 48);

    if (map && map->read_b)
        return map->read_b(addr, map->priv) |
               ((uint64_t) map->read_b(addr + 1, map->priv) << 8) |
               ((uint64_t) map->read_b(addr + 2, map->priv) << 16) |
               ((uint64_t) map->read_b(addr + 3, map->priv) << 24) |
               ((uint64_t) map->read_b(addr + 4, map->priv) << 32) |
               ((uint64_t) map->read_b(addr + 5, map->priv) << 40) |
               ((uint64_t) map->read_b(addr + 6, map->priv) << 48) |
               ((uint64_t) map->read_b(addr + 7, map->priv) << 56);

    return 0xffffffffffffffffULL;
}

/* Beige: nothing after the load goes before it (mem_tso.h) */
uint64_t
readmemql(uint32_t addr)
{
    const uint64_t v = readmemql_o(addr);

    mem_tso_load_fence();
    return v;
}

void
writememql(uint32_t addr, uint64_t val)
{
    mem_tso_store_fence(); /* Beige: nothing before the store goes after it (mem_tso.h) */
    if (UNLIKELY(cpu_state.pc_atomic_rmw)) {
        mem_atomic_access(addr, 8, 1, val);
        return;
    }
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map;
    int            i;
    uint64_t       a = 0x0000000000000000ULL;
    const mem_hp_entry_t *hp;

    if (!(addr & 7) && ((hp = mem_hp_lookup(addr, 1)) != NULL)) {
        const uint32_t hp_addr = (hp->phys | (addr & 0xfff)) & rammask;

        map = write_mapping[hp_addr >> MEM_GRANULARITY_BITS];
        if (map && map->write_l) {
            map->write_l(hp_addr, val, map->priv);
            map->write_l(hp_addr + 4, val >> 32, map->priv);
            return;
        }
    }

    if (mem_ac_fault(addr, 7))
        return;

    /* A held entry, as the table's hit before the call. */
    if (UNLIKELY(mem_held_num) && mem_held_before_call(addr, 7) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
        *(uint64_t *) (mem_held_hit + addr) = val;
        return;
    }

    for (i = 0; i < 8; i++)
        addr64a[i] = (uint64_t) (addr + i);
    if (cpu_dr_armed)
        for (i = 0; i < 8; i++)
            mem_debug_check_addr(addr + i, 2);
    GDBSTUB_MEM_ACCESS_FAST(addr64a, GDBSTUB_MEM_WRITE, 8);

    mem_logical_addr = addr;

    high_page = 0;

    if (addr & 7) {
        cycles -= timing_misaligned;
        if ((addr & 0xfff) > 0xff8) {
            if (cr0 >> 31) {
                for (i = 0; i < 8; i++) {
                    /* A page with a valid lookup is already translated: take its physical
                       address from the lookup, since writing the first part can recycle
                       the entry and the rest then falls back to addr64a[]. */
                    if (mem_page_lookup((addr + i) >> 12) && mem_page_lookup((addr + i) >> 12)->write_b) {
                        a          = ((uint64_t) (mem_page_lookup((addr + i) >> 12) - pages) << 12) | ((addr + i) & 0xfff);
                        addr64a[i] = (uint32_t) a;
                    } else {
                        if (i == 0) {
                            a          = mmutranslate_write(addr + i);
                            addr64a[i] = (uint32_t) a;
                        } else if (!((addr + i) & 0xfff)) {
                            a          = mmutranslate_write(addr + 7);
                            addr64a[i] = (uint32_t) a;
                            if (!cpu_state.abrt) {
                                a          = (a & ~0xfffLL) | ((uint64_t) ((addr + i) & 0xfff));
                                addr64a[i] = (uint32_t) a;
                            }
                        } else {
                            a          = (a & ~0xfffLL) | ((uint64_t) ((addr + i) & 0xfff));
                            addr64a[i] = (uint32_t) a;
                        }

                        if (a > 0xffffffffULL)
                            return;
                    }
                }
            }

            /* No need to waste precious CPU host cycles on mmutranslate's that were already done, just pass
               their result as a parameter to be used if needed. */
            writememll_no_mmut_body(addr, addr64a, val);
            writememll_no_mmut_body(addr + 4, &(addr64a[4]), val >> 32);
            return;
        } else if (writelookup2[addr >> 12] != (uintptr_t) LOOKUP_INV) {
            *(uint64_t *) (writelookup2[addr >> 12] + addr) = val;
            return;
        } else if (UNLIKELY(mem_held_num) && ((mem_held_hit = mem_held_w(addr)) != (uintptr_t) LOOKUP_INV)) {
            *(uint64_t *) (mem_held_hit + addr) = val;
            return;
        }
    }

    if (mem_page_lookup(addr >> 12) && mem_page_lookup(addr >> 12)->write_l) {
        mem_page_lookup(addr >> 12)->write_l(addr, val, mem_page_lookup(addr >> 12));
        mem_page_lookup(addr >> 12)->write_l(addr + 4, val >> 32, mem_page_lookup(addr >> 12));
        return;
    }

    if (cr0 >> 31) {
        a = mmutranslate_write(addr);
        if (a > 0xffffffffULL)
            return;
        addr64a[0] = (uint32_t) a;
    }

    addr = addr64a[0] & rammask;

    map = mem_handler_map(write_mapping[addr >> MEM_GRANULARITY_BITS]);

    if (map && map->write_l) {
        mem_hp_fill(mem_logical_addr, addr64a[0], 1);
        map->write_l(addr, val, map->priv);
        map->write_l(addr + 4, val >> 32, map->priv);
        return;
    }
    if (map && map->write_w) {
        map->write_w(addr, val, map->priv);
        map->write_w(addr + 2, val >> 16, map->priv);
        map->write_w(addr + 4, val >> 32, map->priv);
        map->write_w(addr + 6, val >> 48, map->priv);
        return;
    }
    if (map && map->write_b) {
        map->write_b(addr, val, map->priv);
        map->write_b(addr + 1, val >> 8, map->priv);
        map->write_b(addr + 2, val >> 16, map->priv);
        map->write_b(addr + 3, val >> 24, map->priv);
        map->write_b(addr + 4, val >> 32, map->priv);
        map->write_b(addr + 5, val >> 40, map->priv);
        map->write_b(addr + 6, val >> 48, map->priv);
        map->write_b(addr + 7, val >> 56, map->priv);
        return;
    }
}

void
do_mmutranslate(uint32_t addr, uint32_t *a64, int num, int write)
{
    int      i;
    int      cond = 1;
    uint32_t last_addr = addr + (num - 1);
    uint64_t a         = 0x0000000000000000ULL;

    /* A held entry, as the table's hit that keeps an aligned access from
       coming here. */
    if (UNLIKELY(mem_held_num) && (mem_held_mode != MEM_HELD_CALLED) && ((num == 1) || !(addr & (num - 1))) &&
        ((write ? mem_held_w(addr) : mem_held_r(addr)) != (uintptr_t) LOOKUP_INV)) {
        a64[0] = MMUT_UNWALKED;
        return;
    }

    for (i = 0; i < num; i++)
        a64[i] = (uint64_t) (addr + i);
    if (cpu_dr_armed)
        for (i = 0; i < num; i++)
            mem_debug_check_addr(addr + i, write ? 2 : cpu_read_type);

    if (cr0 >> 31)  for (i = 0; i < num; i++) {
        if (write && ((i == 0) || !(addr & 0xfff)))
            cond = (!mem_page_lookup(addr >> 12) || !mem_page_lookup(addr >> 12)->write_b);

        if (cond) {
            /* If we have encountered at least one page fault, mark all subsequent addresses as
               having page faulted, prevents false negatives in readmem*l_no_mmut. */
            if ((i > 0) && cpu_state.abrt && !high_page)
                a64[i] = a64[i - 1];
            /* If we are on the same page, there is no need to translate again, as we can just
               reuse the previous result. */
            else if (i == 0) {
                a      = mmutranslatereal(addr, write);
                a64[i] = (uint32_t) a;

                high_page = high_page || (!cpu_state.abrt && (a > 0xffffffffULL));
            } else if (!(addr & 0xfff)) {
                a      = mmutranslatereal(last_addr, write);
                a64[i] = (uint32_t) a;

                high_page = high_page || (!cpu_state.abrt && (a > 0xffffffffULL));

                if (!cpu_state.abrt) {
                    a      = (a & 0xfffffffffffff000ULL) | ((uint64_t) (addr & 0xfff));
                    a64[i] = (uint32_t) a;
                }
            } else {
                a      = (a & 0xfffffffffffff000ULL) | ((uint64_t) (addr & 0xfff));
                a64[i] = (uint32_t) a;
            }
        }

        addr++;
    }
}

/* Keeps in w the page table entries that translate addr, if a walk for a read
   or a write at any CPL would pass and set no bit in them; 0 if not, and for
   the large pages and PAE, whose walks are not kept. */
int
mem_walk_keep(mem_walk_t *w, uint32_t addr, int write)
{
    const uint32_t bits = write ? 0x67 : 0x27;
    uint32_t       entry_addr;

    if (!(cr0 >> 31) || (cr4 & CR4_PAE))
        return 0;

    w->gen     = mem_mapping_gen;
    entry_addr = (cr3 & ~0xfff) + ((addr >> 20) & 0xffc);
    if (_mem_exec[entry_addr >> MEM_GRANULARITY_BITS] == NULL)
        return 0;
    w->pde_ptr = &rammap(entry_addr);
    w->pde     = *w->pde_ptr;
    if ((w->pde & 0xa7) != 0x27)
        return 0;

    entry_addr = (w->pde & ~0xfff) + ((addr >> 10) & 0xffc);
    if (_mem_exec[entry_addr >> MEM_GRANULARITY_BITS] == NULL)
        return 0;
    w->pte_ptr = &rammap(entry_addr);
    w->pte     = *w->pte_ptr;
    return (w->pte & bits) == bits;
}

/* Whether a walk would still find what w keeps, and set no bit: the entries,
   and the memory they are in, are as they were. Another processor may write the
   entries at any time. */
int
mem_walk_holds(const mem_walk_t *w)
{
    return (__atomic_load_n(w->pde_ptr, __ATOMIC_RELAXED) == w->pde) && (__atomic_load_n(w->pte_ptr, __ATOMIC_RELAXED) == w->pte)
        && (mem_mapping_gen == w->gen);
}

/* do_mmutranslate() of a dword that lies in the page of w, while that holds:
   what the walk leaves behind. */
void
mem_walk_again(const mem_walk_t *w, uint32_t addr, uint32_t *a64)
{
    const uint32_t frame = w->pte & ~0xfff;

    mmu_walk_prev_page  = mmu_walk_page;
    mmu_walk_prev_flags = mmu_walk_flags;
    mmu_walk_prev_frame = mmu_walk_frame;
    mmu_walk_page       = addr >> 12;
    mmu_walk_flags      = 6;
    mmu_walk_frame      = frame;
    for (int i = 0; i < 4; i++)
        a64[i] = frame + (addr & 0xfff) + i;
}

/* The same accesses for the memory macros when the segment base is
   FFFFFFFFh: they call these whatever the tables hold. */
#define MEM_HELD_NH_R(type, name, params, args) \
    type name##_nh params                       \
    {                                           \
        type ret;                               \
                                                \
        mem_held_mode = MEM_HELD_CALLED;        \
        ret           = name args;              \
        mem_held_mode = MEM_HELD_MACRO;         \
        return ret;                             \
    }
#define MEM_HELD_NH_W(name, params, args) \
    void name##_nh params                 \
    {                                     \
        mem_held_mode = MEM_HELD_CALLED;  \
        name args;                        \
        mem_held_mode = MEM_HELD_MACRO;   \
    }
MEM_HELD_NH_R(uint8_t, readmembl, (uint32_t addr), (addr))
MEM_HELD_NH_R(uint16_t, readmemwl, (uint32_t addr), (addr))
MEM_HELD_NH_R(uint32_t, readmemll, (uint32_t addr), (addr))
MEM_HELD_NH_R(uint64_t, readmemql, (uint32_t addr), (addr))
MEM_HELD_NH_R(uint8_t, readmembl_no_mmut, (uint32_t addr, uint32_t a64), (addr, a64))
MEM_HELD_NH_R(uint16_t, readmemwl_no_mmut, (uint32_t addr, uint32_t *a64), (addr, a64))
MEM_HELD_NH_R(uint32_t, readmemll_no_mmut, (uint32_t addr, uint32_t *a64), (addr, a64))
MEM_HELD_NH_W(writemembl, (uint32_t addr, uint8_t val), (addr, val))
MEM_HELD_NH_W(writememwl, (uint32_t addr, uint16_t val), (addr, val))
MEM_HELD_NH_W(writememll, (uint32_t addr, uint32_t val), (addr, val))
MEM_HELD_NH_W(writememql, (uint32_t addr, uint64_t val), (addr, val))
MEM_HELD_NH_W(writemembl_no_mmut, (uint32_t addr, uint32_t a64, uint8_t val), (addr, a64, val))
MEM_HELD_NH_W(writememwl_no_mmut, (uint32_t addr, uint32_t *a64, uint16_t val), (addr, a64, val))
MEM_HELD_NH_W(writememll_no_mmut, (uint32_t addr, uint32_t *a64, uint32_t val), (addr, a64, val))
MEM_HELD_NH_W(do_mmutranslate, (uint32_t addr, uint32_t *a64, int num, int write), (addr, a64, num, write))

/* For the memory macros that test the second read set (the compare
   operand of CMPS): the caller sets is_compare only for the read itself. */
void
do_mmutranslate_set2(uint32_t addr, uint32_t *a64, int num, int write)
{
    const int compare = is_compare;

    is_compare = 1;
    do_mmutranslate(addr, a64, num, write);
    is_compare = compare;
}

/* For the callers with the operand pointer rule. */
#define MEM_HELD_PTR_R(type, name, suffix, mode) \
    type name##suffix(uint32_t addr)             \
    {                                            \
        type ret;                                \
                                                 \
        mem_held_mode = mode;                    \
        ret           = name(addr);              \
        mem_held_mode = MEM_HELD_MACRO;          \
        return ret;                              \
    }
#define MEM_HELD_PTR_W(type, name)               \
    void name##_eam(uint32_t addr, type val)     \
    {                                            \
        mem_held_mode = MEM_HELD_PTR_MACRO;      \
        name(addr, val);                         \
        mem_held_mode = MEM_HELD_MACRO;          \
    }
MEM_HELD_PTR_R(uint8_t, readmembl, _eam, MEM_HELD_PTR_MACRO)
MEM_HELD_PTR_R(uint16_t, readmemwl, _eam, MEM_HELD_PTR_MACRO)
MEM_HELD_PTR_R(uint32_t, readmemll, _eam, MEM_HELD_PTR_MACRO)
MEM_HELD_PTR_W(uint8_t, writemembl)
MEM_HELD_PTR_W(uint16_t, writememwl)
MEM_HELD_PTR_W(uint32_t, writememll)

#ifndef CPU_FX

/* The len bytes at addr in a mapping's exec memory, for the physical
   paths, or NULL where they would fall past the RAM allocated: a mapping
   added with no size has a full mask, and one in RAM can describe more of
   it than is installed (SCAMP's for a RAMMAP larger than the RAM). The
   mapping's handlers, which check, are used then. */
static __inline uint8_t *
mem_phys_exec(const mem_mapping_t *map, uint32_t addr, uint32_t len)
{
    uint8_t *p;

    if (!cpu_use_exec || (map == NULL) || (map->exec == NULL))
        return NULL;
    p = &map->exec[(addr - map->base) & map->mask];
    if (((uintptr_t) map->exec >= (uintptr_t) ram) && ((uintptr_t) map->exec < ((uintptr_t) ram + ram_size)) &&
        (((uintptr_t) p + len) > ((uintptr_t) ram + ram_size)))
        return NULL;
    return p;
}

/* Where the len bytes at addr are, as the processor would read them, when
   they lie in one granule of plain memory (RAM or ROM behind no handler);
   NULL otherwise, for the caller to read them one at a time. */
const uint8_t *
mem_phys_ptr(uint32_t addr, uint32_t len)
{
    const mem_mapping_t *map = read_mapping_bus[addr >> MEM_GRANULARITY_BITS];
    uint32_t             off;

    if (!len || (len > MEM_GRANULARITY_SIZE) || !cpu_use_exec || (map == NULL) || (map->exec == NULL) ||
        (((addr & MEM_GRANULARITY_MASK) + len) > MEM_GRANULARITY_SIZE))
        return NULL;
    off = (addr - map->base) & map->mask;
    if ((((addr + len - 1) - map->base) & map->mask) != (off + len - 1))
        return NULL; /* a small mirrored mapping wraps inside the granule */
    return mem_phys_exec(map, addr, len);
}

/* The mapping a bus-master read of addr reaches, or NULL. Lets a device
   that masters through another device's aperture (the AGP GART) ask that
   device for a host pointer instead of reading through its handlers. */
const mem_mapping_t *
mem_read_mapping_at(uint32_t addr)
{
    return read_mapping_bus[addr >> MEM_GRANULARITY_BITS];
}

/* A physical read has no linear address and no walk of its own, so on the
   CPU thread it clears both, and a read handler it reaches adds no lookup
   entry from an older walk or access. Device threads (a bus master that
   runs on its own thread) read through here as well. The walk and the
   linear address belong to the CPU thread, which may be in the middle of
   an access when such a read comes, so a device thread leaves them as they
   are, and addreadlookup() adds nothing for it. Beige: "the CPU thread" is
   any thread running a processor (mem_on_cpu_thread(), MTTCG), whose
   walk and linear address are its own cpu_state's. */
static __inline void
mem_phys_read_start(void)
{
    mem_tso_fence(); /* Beige: a device's accesses in x86 order too (mem_tso.h) */
    if (mem_on_cpu_thread()) {
        mmu_walk_forget();
        mem_logical_addr = 0xffffffff;
    }
}

uint8_t
mem_readb_phys(uint32_t addr)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map = read_mapping_bus[addr >> MEM_GRANULARITY_BITS];
    uint8_t        ret = 0xff;

    mem_phys_read_start();

    if (map) {
        const uint8_t *p = mem_phys_exec(map, addr, 1);

        if (p)
            ret = *p;
        else if (map->read_b)
            ret = map->read_b(addr, map->priv);
    }

    return ret;
}

uint16_t
mem_readw_phys(uint32_t addr)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t  *map = read_mapping_bus[addr >> MEM_GRANULARITY_BITS];
    uint16_t        ret;
    const uint16_t *p;

    mem_phys_read_start();

    if (((addr & MEM_GRANULARITY_MASK) <= MEM_GRANULARITY_HBOUND) && (p = (uint16_t *) mem_phys_exec(map, addr, 2))) {
        ret = *p;
    } else if (((addr & MEM_GRANULARITY_MASK) <= MEM_GRANULARITY_HBOUND) && (map && map->read_w))
        ret = map->read_w(addr, map->priv);
    else {
        ret = mem_readb_phys(addr + 1) << 8;
        ret |= mem_readb_phys(addr);
    }

    return ret;
}

uint32_t
mem_readl_phys(uint32_t addr)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t  *map = read_mapping_bus[addr >> MEM_GRANULARITY_BITS];
    uint32_t        ret;
    const uint32_t *p;

    mem_phys_read_start();

    if (((addr & MEM_GRANULARITY_MASK) <= MEM_GRANULARITY_QBOUND) && (p = (uint32_t *) mem_phys_exec(map, addr, 4))) {
        ret = *p;
    } else if (((addr & MEM_GRANULARITY_MASK) <= MEM_GRANULARITY_QBOUND) && (map && map->read_l))
        ret = map->read_l(addr, map->priv);
    else {
        ret = mem_readw_phys(addr + 2) << 16;
        ret |= mem_readw_phys(addr);
    }

    return ret;
}

void
mem_read_phys(void *dest, uint32_t addr, int transfer_size)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    uint8_t  *pb;
    uint16_t *pw;
    uint32_t *pl;

    if (transfer_size == 4) {
        pl  = (uint32_t *) dest;
        *pl = mem_readl_phys(addr);
    } else if (transfer_size == 2) {
        pw  = (uint16_t *) dest;
        *pw = mem_readw_phys(addr);
    } else if (transfer_size == 1) {
        pb  = (uint8_t *) dest;
        *pb = mem_readb_phys(addr);
    }
}

/* Copy straight from memory, stopping at the first page that cannot be read
   directly. Returns the number of bytes copied. */
uint32_t
mem_read_phys_block(void *dest, uint32_t addr, uint32_t len)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    uint8_t *p    = (uint8_t *) dest;
    uint32_t done = 0;

    mem_phys_read_start();

    if (!cpu_use_exec)
        return 0;

    while (done < len) {
        const mem_mapping_t *map   = read_mapping_bus[addr >> MEM_GRANULARITY_BITS];
        uint32_t             chunk = MEM_GRANULARITY_SIZE - (addr & MEM_GRANULARITY_MASK);
        uint32_t             off;

        if (chunk > (len - done))
            chunk = len - done;
        if (!map || !map->exec)
            break;
        off = (addr - map->base) & map->mask;
        if (((map->mask - off) < (chunk - 1)) || !mem_phys_exec(map, addr, chunk))
            break;

        memcpy(p + done, &(map->exec[off]), chunk);
        addr += chunk;
        done += chunk;
    }

    return done;
}

static void mem_phys_written_range(uint32_t addr, uint32_t len);

/* A write of 1 to 4 bytes inside one 64-byte chunk, the device writes that
   come one at a time, marked without the loop: the same dirty bits and the
   same evict list test as mem_phys_written_range(). */
inline void
mem_phys_written(uint32_t addr, uint32_t len)
{
    uint32_t lo = addr & PAGE_BYTE_MASK_MASK;

    if ((len == 0) || (len > 4) || ((lo + len) > (PAGE_BYTE_MASK_MASK + 1))) {
        mem_phys_written_range(addr, len);
        return;
    }
    if ((addr >> 12) < pages_sz) {
        page_t *page = &pages[addr >> 12];

        if ((page->mem != NULL) && (page->mem != page_ff) && (page->byte_dirty_mask != NULL)) {
            uint32_t c     = (addr >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;
            uint64_t mask  = (uint64_t) 1 << c;
            uint64_t bytes = (((uint64_t) 1 << len) - 1) << lo;

            __atomic_fetch_or(&page->dirty_mask, mask, __ATOMIC_RELAXED);
            __atomic_fetch_or(&page->byte_dirty_mask[c], bytes, __ATOMIC_RELAXED);
            if (((page->code_present_mask & mask) || (page->byte_code_present_mask[c] & bytes)) && !page_in_evict_list(page))
                page_add_to_evict_list(page);
        } else if (page->mem == page_ff) {
            uint64_t mask = (uint64_t) 1 << ((addr >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK);

            page->dirty_mask |= mask;
            if ((page->code_present_mask & mask) && !page_in_evict_list(page))
                page_add_to_evict_list(page);
        }
    }
}

/* A physical write has no linear address, so on the CPU thread it drops
   the current one, and a write handler it reaches adds no lookup entry
   from an older access. The linear address belongs to the CPU thread,
   which may be in the middle of an access, so a write made from any
   other thread leaves it as it is, and addwritelookup() adds nothing for
   it. That is the only part of a physical write that is safe off the
   CPU thread: the dirty marking and code invalidation that follow are
   not synchronized, so device writes to guest memory belong on the CPU
   thread. */
static __inline void
mem_phys_write_start(void)
{
    mem_tso_fence(); /* Beige: a device's accesses in x86 order too (mem_tso.h) */
    if (mem_on_cpu_thread())
        mem_logical_addr = 0xffffffff;
}

void
mem_writeb_phys(uint32_t addr, uint8_t val)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map = write_mapping_bus[addr >> MEM_GRANULARITY_BITS];

    mem_phys_write_start();

    if (map) {
        uint8_t *p = mem_phys_exec(map, addr, 1);

        if (p)
            *p = val;
        else if (map->write_b)
            map->write_b(addr, val, map->priv);
        mem_phys_written(addr, 1);
    }
}

void
mem_writew_phys(uint32_t addr, uint16_t val)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map = write_mapping_bus[addr >> MEM_GRANULARITY_BITS];
    uint16_t      *p;

    mem_phys_write_start();

    if (((addr & MEM_GRANULARITY_MASK) <= MEM_GRANULARITY_HBOUND) && (p = (uint16_t *) mem_phys_exec(map, addr, 2))) {
        *p = val;
        mem_phys_written(addr, 2);
    } else if (((addr & MEM_GRANULARITY_MASK) <= MEM_GRANULARITY_HBOUND) && (map && map->write_w)) {
        map->write_w(addr, val, map->priv);
        mem_phys_written(addr, 2);
    } else {
        mem_writeb_phys(addr, val & 0xff);
        mem_writeb_phys(addr + 1, (val >> 8) & 0xff);
    }
}

void
mem_writel_phys(uint32_t addr, uint32_t val)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    mem_mapping_t *map = write_mapping_bus[addr >> MEM_GRANULARITY_BITS];
    uint32_t      *p;

    mem_phys_write_start();

    if (((addr & MEM_GRANULARITY_MASK) <= MEM_GRANULARITY_QBOUND) && (p = (uint32_t *) mem_phys_exec(map, addr, 4))) {
        *p = val;
        mem_phys_written(addr, 4);
    } else if (((addr & MEM_GRANULARITY_MASK) <= MEM_GRANULARITY_QBOUND) && (map && map->write_l)) {
        map->write_l(addr, val, map->priv);
        mem_phys_written(addr, 4);
    } else {
        mem_writew_phys(addr, val & 0xffff);
        mem_writew_phys(addr + 2, (val >> 16) & 0xffff);
    }
}

static __inline int mem_mapping_access_allowed(uint32_t flags, uint16_t access);

/* The mapping the processor reaches at addr with SMM on or off, worked out
   from the mapping list as mem_mapping_recalc() would, for the state the
   tables are not in now. */
static mem_mapping_t *
mem_mapping_find_cpu(uint32_t addr, int smm, int write)
{
    uint32_t       mask  = cpu_16bitbus ? (is6117 ? 0x03ffffff : 0x00ffffff) : 0xffffffff;
    uint32_t       g     = addr >> MEM_GRANULARITY_BITS;
    uint16_t       access;
    mem_mapping_t *found = NULL;

    if (write && _mem_wp[g])
        return NULL;
    access = write ? _mem_state[g].states[smm].w : _mem_state[g].states[smm].r;

    for (mem_mapping_t *map = base_mapping; map != NULL; map = map->next) {
        uint64_t a  = (uint64_t) ((addr & ~(map->base_ignore & mask)) & ~MEM_GRANULARITY_MASK);
        uint64_t lo = (uint64_t) map->base & ~MEM_GRANULARITY_MASK;
        int      has;

        if (!map->enable || (a < lo) || (a >= ((uint64_t) map->base + map->size)))
            continue;
        has = write ? (map->write_b || map->write_w || map->write_l) : (map->read_b || map->read_w || map->read_l);
        if (has && mem_mapping_access_allowed(map->flags, access))
            found = map;
    }

    return found;
}

static mem_mapping_t *
mem_view_mapping(int view, uint32_t addr, int write)
{
    uint32_t g = addr >> MEM_GRANULARITY_BITS;
    int      smm_now = !!in_smm;

    switch (view) {
        case MEM_VIEW_BUS:
            return write ? write_mapping_bus[g] : read_mapping_bus[g];
        case MEM_VIEW_CPU_NORMAL:
        case MEM_VIEW_CPU_SMM:
            if ((view == MEM_VIEW_CPU_SMM) != smm_now)
                return mem_mapping_find_cpu(addr, view == MEM_VIEW_CPU_SMM, write);
            fallthrough;
        default:
            return write ? write_mapping[g] : read_mapping[g];
    }
}

/* An access of 1, 2 or 4 bytes as one side of the machine sees memory: the
   bus (DMA and bus masters, what mem_readb_phys() reads), or the processor,
   as it is now or with SMM on or off. It goes through the mapping's
   handlers, as the processor's own accesses do: a mapping's exec pointer
   with its mask is not right for every address in it (SMRAM's mask is 0,
   say). A wider access the mapping cannot take whole, or one that crosses a
   granule, is split as the CPU would split it. For debuggers and the
   automation socket. */
uint32_t
mem_view_read(int view, uint32_t addr, int width)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    const mem_mapping_t *map = mem_view_mapping(view, addr, 0);
    uint32_t             off = addr & MEM_GRANULARITY_MASK;

    mem_logical_addr = 0xffffffff;

    if (width > 1) {
        int whole = (width == 4) ? (off <= MEM_GRANULARITY_QBOUND) : (off <= MEM_GRANULARITY_HBOUND);

        if (whole && map && (width == 4) && map->read_l)
            return map->read_l(addr, map->priv);
        if (whole && map && (width == 2) && map->read_w)
            return map->read_w(addr, map->priv);

        width >>= 1;
        return mem_view_read(view, addr, width) | (mem_view_read(view, addr + width, width) << (width << 3));
    }

    if (!map)
        return 0xff;
    if (map->read_b)
        return map->read_b(addr, map->priv);
    if (map->exec)
        return map->exec[(addr - map->base) & map->mask];
    return 0xff;
}

void
mem_view_write(int view, uint32_t addr, uint32_t val, int width)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    const mem_mapping_t *map = mem_view_mapping(view, addr, 1);
    uint32_t             off = addr & MEM_GRANULARITY_MASK;

    mem_logical_addr = 0xffffffff;

    if (width > 1) {
        int whole = (width == 4) ? (off <= MEM_GRANULARITY_QBOUND) : (off <= MEM_GRANULARITY_HBOUND);

        if (whole && map && (width == 4) && map->write_l) {
            map->write_l(addr, val, map->priv);
            mem_phys_written(addr, 4);
        } else if (whole && map && (width == 2) && map->write_w) {
            map->write_w(addr, val, map->priv);
            mem_phys_written(addr, 2);
        } else {
            width >>= 1;
            mem_view_write(view, addr, val & ((1u << (width << 3)) - 1), width);
            mem_view_write(view, addr + width, val >> (width << 3), width);
        }
        return;
    }

    /* A mapping with no byte handler (ROM) ignores the write, as it does
       the processor's. */
    if (map && map->write_b) {
        map->write_b(addr, val, map->priv);
        mem_phys_written(addr, 1);
    }
}

void
mem_write_phys(void *src, uint32_t addr, int transfer_size)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    const uint8_t  *pb;
    const uint16_t *pw;
    const uint32_t *pl;

    if (transfer_size == 4) {
        pl = (uint32_t *) src;
        mem_writel_phys(addr, *pl);
    } else if (transfer_size == 2) {
        pw = (uint16_t *) src;
        mem_writew_phys(addr, *pw);
    } else if (transfer_size == 1) {
        pb = (uint8_t *) src;
        mem_writeb_phys(addr, *pb);
    }
}

/* Copy straight to memory, stopping at the first page that cannot be written
   directly. Returns the number of bytes copied. */
uint32_t
mem_write_phys_block(const void *src, uint32_t addr, uint32_t len)
{
    BQL_SCOPE(); /* Beige: a processor's turn runs without it (cpu_lock.h) */
    const uint8_t *p    = (const uint8_t *) src;
    uint32_t       done = 0;

    mem_phys_write_start();

    if (!cpu_use_exec)
        return 0;

    while (done < len) {
        const mem_mapping_t *map   = write_mapping_bus[addr >> MEM_GRANULARITY_BITS];
        uint32_t             chunk = MEM_GRANULARITY_SIZE - (addr & MEM_GRANULARITY_MASK);
        uint32_t             off;

        if (chunk > (len - done))
            chunk = len - done;
        if (!map || !map->exec)
            break;
        off = (addr - map->base) & map->mask;
        if (((map->mask - off) < (chunk - 1)) || !mem_phys_exec(map, addr, chunk))
            break;

        memcpy(&(map->exec[off]), p + done, chunk);
        mem_phys_written_range(addr, chunk);
        addr += chunk;
        done += chunk;
    }

    return done;
}

uint8_t
mem_read_ram(uint32_t addr, UNUSED(void *priv))
{
#ifdef ENABLE_MEM_LOG
    if ((addr >= 0xa0000) && (addr <= 0xbffff))
        mem_log("Read  B       %02X from %08X\n", ram[addr], addr);
#endif

    if (is_pcjr)
        pcjr_waitstates(NULL);

    if (cpu_use_exec)
        addreadlookup(mem_logical_addr, addr);

    return ram[addr];
}

uint16_t
mem_read_ramw(uint32_t addr, UNUSED(void *priv))
{
#ifdef ENABLE_MEM_LOG
    if ((addr >= 0xa0000) && (addr <= 0xbffff))
        mem_log("Read  W     %04X from %08X\n", *(uint16_t *) &ram[addr], addr);
#endif

    if (cpu_use_exec)
        addreadlookup(mem_logical_addr, addr);

    return *(uint16_t *) &ram[addr];
}

uint32_t
mem_read_raml(uint32_t addr, UNUSED(void *priv))
{
#ifdef ENABLE_MEM_LOG
    if ((addr >= 0xa0000) && (addr <= 0xbffff))
        mem_log("Read  L %08X from %08X\n", *(uint32_t *) &ram[addr], addr);
#endif

    if (cpu_use_exec)
        addreadlookup(mem_logical_addr, addr);

    return *(uint32_t *) &ram[addr];
}

static inline int
page_index(page_t *page)
{
    return ((uintptr_t) page - (uintptr_t) pages) / sizeof(page_t);
}

/* Beige (MTTCG phase 4b): with processors at the same time both add pages
   to the evict list from their RAM writes (generated code too), without
   the code lock, and its holder takes them off: the list's own lock. Its
   callers test page_in_evict_list() first, without it, so an add tests
   again under it (two processors' stores to one page met both "not in the
   list" and put it on twice). */
static int evict_lock;

static inline void
evict_list_lock(void)
{
    if (cpu_atomic_active) {
        while (__atomic_exchange_n(&evict_lock, 1, __ATOMIC_ACQUIRE)) {
            while (__atomic_load_n(&evict_lock, __ATOMIC_RELAXED)) {
#if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#endif
            }
        }
    }
}

static inline void
evict_list_unlock(void)
{
    if (cpu_atomic_active)
        __atomic_store_n(&evict_lock, 0, __ATOMIC_RELEASE);
}

void
page_add_to_evict_list(page_t *page)
{
    evict_list_lock();
    if (!page_in_evict_list(page)) {
        pages[purgable_page_list_head].evict_prev = page_index(page);
        page->evict_next                          = purgable_page_list_head;
        page->evict_prev                          = 0;
        purgable_page_list_head                   = pages[purgable_page_list_head].evict_prev;
        purgeable_page_count++;
    }
    evict_list_unlock();
}

void
page_remove_from_evict_list(page_t *page)
{
    evict_list_lock();
    if (!page_in_evict_list(page)) {
        evict_list_unlock();
        fatal("page_remove_from_evict_list: not in evict list!\n");
    }
    if (page->evict_prev)
        pages[page->evict_prev].evict_next = page->evict_next;
    else
        purgable_page_list_head = page->evict_next;
    if (page->evict_next)
        pages[page->evict_next].evict_prev = page->evict_prev;
    page->evict_prev = EVICT_NOT_IN_LIST;
    purgeable_page_count--;
    evict_list_unlock();
}

/* An unchanged value marks nothing dirty, except while a block is compiled:
   the block may be storing into its own code, ahead of where it runs (an
   INT n whose number the instructions before it write). It was compiled from
   the bytes the store leaves, but the next run may store others, after the
   block was found clean and entered, and would then run the old ones.
   Marked, such a block is compiled again, or interpreted, on every run.
   BeOS R5's boot loader calls the BIOS that way. */
void
mem_write_ramb_page(uint32_t addr, uint8_t val, page_t *page)
{
    if (page == NULL)
        return;

    if ((page->mem == NULL) || (page->mem == page_ff) || (val != page->mem[addr & 0xfff]) || codegen_in_recompile) {
        uint64_t mask        = (uint64_t) 1 << ((addr >> PAGE_MASK_SHIFT) & PAGE_MASK_MASK);
        int      byte_offset = (addr >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;
        uint64_t byte_mask   = (uint64_t) 1 << (addr & PAGE_BYTE_MASK_MASK);

        page->mem[addr & 0xfff] = val;
        __atomic_fetch_or(&page->dirty_mask, mask, __ATOMIC_RELAXED);
        if ((page->code_present_mask & mask) && !page_in_evict_list(page))
            page_add_to_evict_list(page);
        __atomic_fetch_or(&page->byte_dirty_mask[byte_offset], byte_mask, __ATOMIC_RELAXED);
        if ((page->byte_code_present_mask[byte_offset] & byte_mask) && !page_in_evict_list(page))
            page_add_to_evict_list(page);
    }
}

void
mem_write_ramw_page(uint32_t addr, uint16_t val, page_t *page)
{
    if (page == NULL)
        return;

    if ((page->mem == NULL) || (page->mem == page_ff) || (val != *(uint16_t *) &page->mem[addr & 0xfff]) || codegen_in_recompile) {
        uint64_t mask        = (uint64_t) 1 << ((addr >> PAGE_MASK_SHIFT) & PAGE_MASK_MASK);
        int      byte_offset = (addr >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;
        uint64_t byte_mask   = (uint64_t) 1 << (addr & PAGE_BYTE_MASK_MASK);

        if ((addr & PAGE_BYTE_MASK_MASK) == PAGE_BYTE_MASK_MASK)
            mask |= (mask << 1);
        *(uint16_t *) &page->mem[addr & 0xfff] = val;
        __atomic_fetch_or(&page->dirty_mask, mask, __ATOMIC_RELAXED);
        if ((page->code_present_mask & mask) && !page_in_evict_list(page))
            page_add_to_evict_list(page);
        if ((addr & PAGE_BYTE_MASK_MASK) == PAGE_BYTE_MASK_MASK) {
            __atomic_fetch_or(&page->byte_dirty_mask[byte_offset + 1], 1, __ATOMIC_RELAXED);
            if ((page->byte_code_present_mask[byte_offset + 1] & 1) && !page_in_evict_list(page))
                page_add_to_evict_list(page);
        } else
            byte_mask |= (byte_mask << 1);

        __atomic_fetch_or(&page->byte_dirty_mask[byte_offset], byte_mask, __ATOMIC_RELAXED);

        if ((page->byte_code_present_mask[byte_offset] & byte_mask) && !page_in_evict_list(page))
            page_add_to_evict_list(page);
    }
}

void
mem_write_raml_page(uint32_t addr, uint32_t val, page_t *page)
{
    if (page == NULL)
        return;

    if ((page->mem == NULL) || (page->mem == page_ff) || (val != *(uint32_t *) &page->mem[addr & 0xfff]) || codegen_in_recompile) {
        uint64_t mask        = (uint64_t) 1 << ((addr >> PAGE_MASK_SHIFT) & PAGE_MASK_MASK);
        int      byte_offset = (addr >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;
        uint64_t byte_mask   = (uint64_t) 0xf << (addr & PAGE_BYTE_MASK_MASK);

        if ((addr & PAGE_BYTE_MASK_MASK) > (PAGE_BYTE_MASK_MASK - 3))
            mask |= (mask << 1);
        *(uint32_t *) &page->mem[addr & 0xfff] = val;
        __atomic_fetch_or(&page->dirty_mask, mask, __ATOMIC_RELAXED);
        __atomic_fetch_or(&page->byte_dirty_mask[byte_offset], byte_mask, __ATOMIC_RELAXED);
        if (!page_in_evict_list(page) && ((page->code_present_mask & mask) || (page->byte_code_present_mask[byte_offset] & byte_mask)))
            page_add_to_evict_list(page);
        if ((addr & PAGE_BYTE_MASK_MASK) > (PAGE_BYTE_MASK_MASK - 3)) {
            uint32_t byte_mask_2 = 0xf >> (4 - (addr & 3));

            __atomic_fetch_or(&page->byte_dirty_mask[byte_offset + 1], byte_mask_2, __ATOMIC_RELAXED);
            if ((page->byte_code_present_mask[byte_offset + 1] & byte_mask_2) && !page_in_evict_list(page))
                page_add_to_evict_list(page);
        }
    }
}

/* A device or the emulator wrote len bytes of RAM at physical addr straight
   to memory, or of device memory a mapping's exec lets code run from: mark
   them dirty as a processor write would, so that code compiled from them is
   not run again. A real processor snoops every write to memory, not only
   its own. */
static void
mem_phys_written_range(uint32_t addr, uint32_t len)
{
    while (len) {
        uint32_t off = addr & 0xfff;
        uint32_t n   = 0x1000 - off;

        if (n > len)
            n = len;
        if ((addr >> 12) < pages_sz) {
            page_t *page = &pages[addr >> 12];

            if ((page->mem != NULL) && (page->mem != page_ff) && (page->byte_dirty_mask != NULL)) {
                uint32_t first = off >> PAGE_BYTE_MASK_SHIFT;
                uint32_t last  = (off + n - 1) >> PAGE_BYTE_MASK_SHIFT;
                int      code  = 0;

                for (uint32_t c = first; c <= last; c++) {
                    uint32_t lo    = (c == first) ? (off & PAGE_BYTE_MASK_MASK) : 0;
                    uint32_t hi    = (c == last) ? ((off + n - 1) & PAGE_BYTE_MASK_MASK) : PAGE_BYTE_MASK_MASK;
                    uint64_t bytes = (UINT64_MAX >> (PAGE_BYTE_MASK_MASK - hi)) & (UINT64_MAX << lo);
                    uint64_t mask  = (uint64_t) 1 << c;

                    __atomic_fetch_or(&page->dirty_mask, mask, __ATOMIC_RELAXED);
                    __atomic_fetch_or(&page->byte_dirty_mask[c], bytes, __ATOMIC_RELAXED);
                    if ((page->code_present_mask & mask) || (page->byte_code_present_mask[c] & bytes))
                        code = 1;
                }
                if (code && !page_in_evict_list(page))
                    page_add_to_evict_list(page);
            } else if (page->mem == page_ff) {
                /* Device memory code runs from (its mapping's exec), which
                   has no byte masks: its blocks go by the 64-byte chunk. */
                uint64_t mask = (UINT64_MAX >> (63 - ((off + n - 1) >> PAGE_BYTE_MASK_SHIFT))) & (UINT64_MAX << (off >> PAGE_BYTE_MASK_SHIFT));

                page->dirty_mask |= mask;
                if ((page->code_present_mask & mask) && !page_in_evict_list(page))
                    page_add_to_evict_list(page);
            }
        }
        addr += n;
        len -= n;
    }
}

/* Whether code was compiled from any of the len bytes of RAM at physical
   addr, in blocks tracked by word or by byte. A device that writes RAM
   straight to memory checks this before mem_phys_written(). */
int
mem_phys_has_code(uint32_t addr, uint32_t len)
{
    while (len) {
        uint32_t off = addr & 0xfff;
        uint32_t n   = 0x1000 - off;

        if (n > len)
            n = len;
        if ((addr >> 12) < pages_sz) {
            const page_t *page = &pages[addr >> 12];

            if ((page->mem != NULL) && (page->mem != page_ff) && (page->byte_code_present_mask != NULL)) {
                uint32_t first = off >> PAGE_BYTE_MASK_SHIFT;
                uint32_t last  = (off + n - 1) >> PAGE_BYTE_MASK_SHIFT;

                for (uint32_t c = first; c <= last; c++) {
                    uint32_t lo    = (c == first) ? (off & PAGE_BYTE_MASK_MASK) : 0;
                    uint32_t hi    = (c == last) ? ((off + n - 1) & PAGE_BYTE_MASK_MASK) : PAGE_BYTE_MASK_MASK;
                    uint64_t bytes = (UINT64_MAX >> (PAGE_BYTE_MASK_MASK - hi)) & (UINT64_MAX << lo);

                    if ((page->code_present_mask & ((uint64_t) 1 << c)) || (page->byte_code_present_mask[c] & bytes))
                        return 1;
                }
            }
        }
        addr += n;
        len -= n;
    }

    return 0;
}

void
mem_write_ram(uint32_t addr, uint8_t val, UNUSED(void *priv))
{
#ifdef ENABLE_MEM_LOG
    if ((addr >= 0xa0000) && (addr <= 0xbffff))
        mem_log("Write B       %02X to   %08X\n", val, addr);
#endif
    if (is_pcjr)
        pcjr_waitstates(NULL);

    if (cpu_use_exec) {
        addwritelookup(mem_logical_addr, addr);
        mem_write_ramb_page(addr, val, &pages[addr >> 12]);
    } else
        ram[addr] = val;
}

void
mem_write_ramw(uint32_t addr, uint16_t val, UNUSED(void *priv))
{
#ifdef ENABLE_MEM_LOG
    if ((addr >= 0xa0000) && (addr <= 0xbffff))
        mem_log("Write W     %04X to   %08X\n", val, addr);
#endif
    if (cpu_use_exec) {
        addwritelookup(mem_logical_addr, addr);
        mem_write_ramw_page(addr, val, &pages[addr >> 12]);
    } else
        *(uint16_t *) &ram[addr] = val;
}

void
mem_write_raml(uint32_t addr, uint32_t val, UNUSED(void *priv))
{
#ifdef ENABLE_MEM_LOG
    if ((addr >= 0xa0000) && (addr <= 0xbffff))
        mem_log("Write L %08X to   %08X\n", val, addr);
#endif
    if (cpu_use_exec) {
        addwritelookup(mem_logical_addr, addr);
        mem_write_raml_page(addr, val, &pages[addr >> 12]);
    } else
        *(uint32_t *) &ram[addr] = val;
}

static uint8_t
mem_read_remapped(uint32_t addr, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xA0000 + (addr - remap_start_addr);
    if (cpu_use_exec)
        addreadlookup_remapped(mem_logical_addr, oldaddr, addr);
    return ram[addr];
}

static uint16_t
mem_read_remappedw(uint32_t addr, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xA0000 + (addr - remap_start_addr);
    if (cpu_use_exec)
        addreadlookup_remapped(mem_logical_addr, oldaddr, addr);
    return *(uint16_t *) &ram[addr];
}

static uint32_t
mem_read_remappedl(uint32_t addr, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xA0000 + (addr - remap_start_addr);
    if (cpu_use_exec)
        addreadlookup_remapped(mem_logical_addr, oldaddr, addr);
    return *(uint32_t *) &ram[addr];
}

static uint8_t
mem_read_remapped2(uint32_t addr, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xD0000 + (addr - remap_start_addr2);
    if (cpu_use_exec)
        addreadlookup_remapped(mem_logical_addr, oldaddr, addr);
    return ram[addr];
}

static uint16_t
mem_read_remappedw2(uint32_t addr, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xD0000 + (addr - remap_start_addr2);
    if (cpu_use_exec)
        addreadlookup_remapped(mem_logical_addr, oldaddr, addr);
    return *(uint16_t *) &ram[addr];
}

static uint32_t
mem_read_remappedl2(uint32_t addr, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xD0000 + (addr - remap_start_addr2);
    if (cpu_use_exec)
        addreadlookup_remapped(mem_logical_addr, oldaddr, addr);
    return *(uint32_t *) &ram[addr];
}

static void
mem_write_remapped(uint32_t addr, uint8_t val, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xA0000 + (addr - remap_start_addr);
    if (cpu_use_exec) {
        addwritelookup_remapped(mem_logical_addr, oldaddr, addr);
        mem_write_ramb_page(addr, val, &pages[oldaddr >> 12]);
    } else
        ram[addr] = val;
}

static void
mem_write_remappedw(uint32_t addr, uint16_t val, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xA0000 + (addr - remap_start_addr);
    if (cpu_use_exec) {
        addwritelookup_remapped(mem_logical_addr, oldaddr, addr);
        mem_write_ramw_page(addr, val, &pages[oldaddr >> 12]);
    } else
        *(uint16_t *) &ram[addr] = val;
}

static void
mem_write_remappedl(uint32_t addr, uint32_t val, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xA0000 + (addr - remap_start_addr);
    if (cpu_use_exec) {
        addwritelookup_remapped(mem_logical_addr, oldaddr, addr);
        mem_write_raml_page(addr, val, &pages[oldaddr >> 12]);
    } else
        *(uint32_t *) &ram[addr] = val;
}

static void
mem_write_remapped2(uint32_t addr, uint8_t val, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xD0000 + (addr - remap_start_addr2);
    if (cpu_use_exec) {
        addwritelookup_remapped(mem_logical_addr, oldaddr, addr);
        mem_write_ramb_page(addr, val, &pages[oldaddr >> 12]);
    } else
        ram[addr] = val;
}

static void
mem_write_remappedw2(uint32_t addr, uint16_t val, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xD0000 + (addr - remap_start_addr2);
    if (cpu_use_exec) {
        addwritelookup_remapped(mem_logical_addr, oldaddr, addr);
        mem_write_ramw_page(addr, val, &pages[oldaddr >> 12]);
    } else
        *(uint16_t *) &ram[addr] = val;
}

static void
mem_write_remappedl2(uint32_t addr, uint32_t val, UNUSED(void *priv))
{
    uint32_t oldaddr = addr;
    addr             = 0xD0000 + (addr - remap_start_addr2);
    if (cpu_use_exec) {
        addwritelookup_remapped(mem_logical_addr, oldaddr, addr);
        mem_write_raml_page(addr, val, &pages[oldaddr >> 12]);
    } else
        *(uint32_t *) &ram[addr] = val;
}

/* Point the page entries of base..base+size-1 at RAM from ram_addr (set), or
   back at their own physical addresses: code a chipset runs from RAM at a
   second address is then tracked for self-modification through that page, as
   long as the mapping's writes go through mem_write_ram*_page(). */
void
mem_set_ram_alias(uint32_t base, uint32_t ram_addr, uint32_t size, int set)
{
    if (!set)
        mem_invalidate_range(base, base + size - 1);

    for (uint32_t c = base >> 12; c < ((base + size) >> 12); c++) {
        const uint32_t alias = ram_addr + ((c << 12) - base);
        uint32_t       addr  = set ? alias : (c << 12);

        if (c >= pages_sz)
            break;

        /* A page left with no RAM keeps the byte masks of the RAM it was an
           alias of, as mem_remap_top() does: its own index is past the end
           of the arrays, and code compiled through the alias can still be
           flushed from it. */
        if (((uint64_t) addr + 0x1000) > ((uint64_t) mem_size << 10)) {
            pages[c].mem = page_ff;
            addr         = (((uint64_t) alias + 0x1000) <= ((uint64_t) mem_size << 10)) ? alias : 0;
        } else
            pages[c].mem = &ram[addr];
        pages[c].write_b                = mem_write_ramb_page;
        pages[c].write_w                = mem_write_ramw_page;
        pages[c].write_l                = mem_write_raml_page;
        pages[c].byte_dirty_mask        = &byte_dirty_mask[(addr >> 12) * 64];
        pages[c].byte_code_present_mask = &byte_code_present_mask[(addr >> 12) * 64];
    }

    if (set)
        mem_invalidate_range(base, base + size - 1);
}

void
mem_invalidate_range(uint32_t start_addr, uint32_t end_addr)
{
    start_addr &= 0xfffff000;
    end_addr &= 0xfffff000;

    page_t *page;

    for (; start_addr <= end_addr; start_addr += 0x1000) {
        if ((start_addr >> 12) >= pages_sz)
            break;

        page = &pages[start_addr >> 12];
        if (page) {
            page->dirty_mask = 0xffffffffffffffffULL;

            if ((page->mem != page_ff) && page->byte_dirty_mask)
                memset(page->byte_dirty_mask, 0xff, 64 * sizeof(uint64_t));

            if (!page_in_evict_list(page))
                page_add_to_evict_list(page);
        }
    }
}

static __inline int
mem_mapping_access_allowed(uint32_t flags, uint16_t access)
{
    int ret = 0;

    if (flags & MEM_MAPPING_CACHE_ONLY)
        return !!(access & ACCESS_CACHE);

    if (!(access & ACCESS_DISABLED)) {
        if (access & ACCESS_CACHE)
            ret = (flags & MEM_MAPPING_CACHE);
        else if (access & ACCESS_SMRAM)
            ret = (flags & MEM_MAPPING_SMRAM);
        else if (!(access & ACCESS_INTERNAL)) {
            if (flags & MEM_MAPPING_IS_ROM) {
                if (access & ACCESS_ROMCS)
                    ret = (flags & MEM_MAPPING_ROMCS);
                else
                    ret = !(flags & MEM_MAPPING_ROMCS);
            } else
                ret = 1;

            ret = ret && !(flags & MEM_MAPPING_INTERNAL) && !(flags & MEM_MAPPING_SMRAM);
        } else
            ret = !(flags & MEM_MAPPING_EXTERNAL) && !(flags & MEM_MAPPING_SMRAM);
    } else {
        /* Still allow SMRAM if access is DISABLED but also has CACHE and/or SMRAM flags set. */
        if (access & ACCESS_CACHE)
            ret = (flags & MEM_MAPPING_CACHE);
        else if (access & ACCESS_SMRAM)
            ret = (flags & MEM_MAPPING_SMRAM);
    }

    return ret;
}

/* The bus's view: a mapping that is the processor's own is not on it. */
static __inline int
mem_mapping_bus_access_allowed(uint32_t flags, uint16_t access)
{
    return !(flags & MEM_MAPPING_CPU_ONLY) && mem_mapping_access_allowed(flags, access);
}

/*
   Where a granule of a mapping starts in its exec memory. A mapping with a
   mask mirrors its memory, which a granule's pointer can only follow if the
   mask leaves every offset within a granule alone; a mask that changes them
   is left to the mapping's handlers.
 */
static __inline uint8_t *
mem_mapping_exec_granule(const mem_mapping_t *map, uint64_t c)
{
    if (map->flags & MEM_MAPPING_NO_CODEGEN)
        return NULL;
    if (map->mask == 0xffffffff)
        return map->exec + (c - map->base);
    if ((map->mask & MEM_GRANULARITY_MASK) != MEM_GRANULARITY_MASK)
        return NULL;
    return map->exec + ((uint32_t) (c - map->base) & map->mask);
}

/* One granule of one mapping, put where an access of each kind will find it. */
static void
mem_mapping_apply_granule(mem_mapping_t *map, uint64_t c, int n)
{
    uint8_t wp = _mem_wp[c >> MEM_GRANULARITY_BITS];

    if (map->exec && mem_mapping_access_allowed(map->flags, _mem_state[c >> MEM_GRANULARITY_BITS].states[n].x))
        _mem_exec[c >> MEM_GRANULARITY_BITS] = mem_mapping_exec_granule(map, c);
    if (!wp && (map->write_b || map->write_w || map->write_l) && mem_mapping_access_allowed(map->flags, _mem_state[c >> MEM_GRANULARITY_BITS].states[n].w))
        write_mapping[c >> MEM_GRANULARITY_BITS] = map;
    if ((map->read_b || map->read_w || map->read_l) && mem_mapping_access_allowed(map->flags, _mem_state[c >> MEM_GRANULARITY_BITS].states[n].r))
        read_mapping[c >> MEM_GRANULARITY_BITS] = map;

    n |= STATE_BUS;
    wp = _mem_wp_bus[c >> MEM_GRANULARITY_BITS];

    if (!wp && (map->write_b || map->write_w || map->write_l) && mem_mapping_bus_access_allowed(map->flags, _mem_state[c >> MEM_GRANULARITY_BITS].states[n].w))
        write_mapping_bus[c >> MEM_GRANULARITY_BITS] = map;
    if ((map->read_b || map->read_w || map->read_l) && mem_mapping_bus_access_allowed(map->flags, _mem_state[c >> MEM_GRANULARITY_BITS].states[n].r))
        read_mapping_bus[c >> MEM_GRANULARITY_BITS] = map;
}

/* The tables cover the 32-bit address space and end at 4 GB. */
#define MEM_ADDR_SPACE_END 0x100000000ULL

/* A mapping placed past 4 GB: what is known about it, then stop. */
static void
mem_mapping_past_4g(uint64_t base, uint64_t size, uint32_t aliases)
{
    const mem_mapping_t *map;

    pclog("MEM: a mapping at %08llX-%09llX (%llu KB), %s%08X, runs past 4 GB; guest at %04X:%08X, CR0 %08X\n",
          (unsigned long long) base, (unsigned long long) (base + size - 1), (unsigned long long) (size >> 10),
          aliases ? "aliased every " : "no aliases ", aliases ? ((~aliases) + 1) : 0, CS, cpu_state.pc, cr0);
    for (map = base_mapping; map != NULL; map = map->next) {
        if (((uint64_t) map->base == base) && ((uint64_t) map->size == size))
            pclog("MEM: mapping %p: priv %p, flags %08X, read_b %p, write_b %p\n",
                  (const void *) map, map->priv, map->flags, (void *) map->read_b, (void *) map->write_b);
    }
    fatal("A device mapped memory at %08llX-%09llX, past 4 GB, where no address lines reach.\n"
          "This is a bug in the device model; the log names the mapping.\n",
          (unsigned long long) base, (unsigned long long) (base + size - 1));
}

void
mem_mapping_recalc(uint64_t base, uint64_t size, uint32_t base_ignore)
{
    BQL_ASSERT("mem_mapping_recalc");
    mem_mapping_t *map;
    int            n;
    uint64_t       c;
    uint8_t        wp;
    uint64_t       mask = (cpu_16bitbus ?
                           ((is6117 || is386ex) ? 0x03ffffffULL : 0x00ffffffULL) :
                           0xffffffffULL);

    if (!size || (base_mapping == NULL))
        return;

    /* The tables are per granule: a range is recalculated in whole granules,
       or the walk below starts a granule at an unaligned address and points
       its exec entry that far into the mapping's memory. */
    size += base & MEM_GRANULARITY_MASK;
    base &= ~((uint64_t) MEM_GRANULARITY_MASK);
    size  = (size + MEM_GRANULARITY_MASK) & ~((uint64_t) MEM_GRANULARITY_MASK);

    /* No address lines reach past 4 GB, and the tables end there: a mapping
       that runs past it, or an alias of one, is a device model's bug. It is
       stopped here, before the walk below indexes off the end of the tables
       and overwrites whatever follows them. */
    if ((base + size + (base_ignore & mask)) > MEM_ADDR_SPACE_END)
        mem_mapping_past_4g(base, size, base_ignore & (uint32_t) mask);

    /* Taken after the check above: that path ends in fatal(), whose shutdown
       closes devices that disable their mappings and so come back here. */
    thread_wait_mutex(mem_mapping_mutex);

    atomic_fetch_add_explicit(&mem_mapping_gen, 1, memory_order_relaxed);
    __atomic_store_n(&mem_mapping_seq, mem_mapping_seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);

    map = base_mapping;

    /* Clear out old mappings. */
    uint64_t o_a   = ((~base_ignore) & 0xffffffffULL) + 0x00000001ULL;
    uint64_t o_s   = 0x00000000ULL;
    uint64_t o_e   = base_ignore & mask;
    uint64_t o_c   = 0x00000000ULL;

    if (o_e == 0x00000000ULL) {
        for (c = base; c < base + size; c += MEM_GRANULARITY_SIZE) {
            _mem_exec[c >> MEM_GRANULARITY_BITS]         = NULL;
            write_mapping[c >> MEM_GRANULARITY_BITS]     = NULL;
            read_mapping[c >> MEM_GRANULARITY_BITS]      = NULL;
            write_mapping_bus[c >> MEM_GRANULARITY_BITS] = NULL;
            read_mapping_bus[c >> MEM_GRANULARITY_BITS]  = NULL;
        }
    } else  for (o_c = o_s; o_c <= o_e; o_c += o_a) {
        for (c = (base + o_c); c < (base + size + o_c); c += MEM_GRANULARITY_SIZE) {
            _mem_exec[c >> MEM_GRANULARITY_BITS]         = NULL;
            write_mapping[c >> MEM_GRANULARITY_BITS]     = NULL;
            read_mapping[c >> MEM_GRANULARITY_BITS]      = NULL;
            write_mapping_bus[c >> MEM_GRANULARITY_BITS] = NULL;
            read_mapping_bus[c >> MEM_GRANULARITY_BITS]  = NULL;
        }
    }

    /* Walk mapping list. */
    while (map != NULL) {
        /* In range? */
        if (map->enable && (uint64_t) map->base < ((uint64_t) base + (uint64_t) size) &&
            ((uint64_t) map->base + (uint64_t) map->size) > (uint64_t) base) {
            uint32_t b_i   = base_ignore & map->base_ignore;
            uint64_t i_a   = ((~b_i) & 0xffffffffULL) + 0x00000001ULL;
            uint64_t i_s   = 0x00000000ULL;
            uint64_t i_e   = b_i & mask;
            uint64_t i_c   = 0x00000000ULL;
            uint64_t start = (map->base > base) ? map->base : base;
            uint64_t end   = (((uint64_t) map->base + (uint64_t) map->size) < (base + size)) ?
                             ((uint64_t) map->base + (uint64_t) map->size) : (base + size);
            if (start < map->base)
                start = map->base;

            if (i_e == 0x00000000ULL) {
                for (c = start; c < end; c += MEM_GRANULARITY_SIZE) {
                    /* CPU */
                    n = !!in_smm;
                    wp = _mem_wp[c >> MEM_GRANULARITY_BITS];

                    if (map->exec && mem_mapping_access_allowed(map->flags,
                                     _mem_state[c >> MEM_GRANULARITY_BITS].states[n].x))
                        _mem_exec[c >> MEM_GRANULARITY_BITS] = mem_mapping_exec_granule(map, c);
                    if (!wp && (map->write_b || map->write_w || map->write_l) &&
                        mem_mapping_access_allowed(map->flags,
                                                   _mem_state[c >> MEM_GRANULARITY_BITS].states[n].w))
                        write_mapping[c >> MEM_GRANULARITY_BITS] = map;
                    if ((map->read_b || map->read_w || map->read_l) &&
                        mem_mapping_access_allowed(map->flags,
                                                   _mem_state[c >> MEM_GRANULARITY_BITS].states[n].r))
                        read_mapping[c >> MEM_GRANULARITY_BITS] = map;

                    /* Bus */
                    n |= STATE_BUS;
                    wp = _mem_wp_bus[c >> MEM_GRANULARITY_BITS];

                    if (!wp && (map->write_b || map->write_w || map->write_l) &&
                        mem_mapping_bus_access_allowed(map->flags,
                                                       _mem_state[c >> MEM_GRANULARITY_BITS].states[n].w))
                        write_mapping_bus[c >> MEM_GRANULARITY_BITS] = map;
                    if ((map->read_b || map->read_w || map->read_l) &&
                        mem_mapping_bus_access_allowed(map->flags,
                                                       _mem_state[c >> MEM_GRANULARITY_BITS].states[n].r))
                        read_mapping_bus[c >> MEM_GRANULARITY_BITS] = map;
                }
            } else  for (i_c = i_s; i_c <= i_e; i_c += i_a) {
                for (c = (start + i_c); c < (end + i_c); c += MEM_GRANULARITY_SIZE) {
                    /* CPU */
                    n = (!!in_smm) || (is_cxsmm && (ccr1 & CCR1_SMAC));
                    wp = _mem_wp[c >> MEM_GRANULARITY_BITS];

                    if (map->exec && mem_mapping_access_allowed(map->flags,
                                                                _mem_state[c >> MEM_GRANULARITY_BITS].states[n].x))
                        _mem_exec[c >> MEM_GRANULARITY_BITS] = mem_mapping_exec_granule(map, c);
                    if (!wp && (map->write_b || map->write_w || map->write_l) &&
                        mem_mapping_access_allowed(map->flags,
                                                   _mem_state[c >> MEM_GRANULARITY_BITS].states[n].w))
                        write_mapping[c >> MEM_GRANULARITY_BITS] = map;
                    if ((map->read_b || map->read_w || map->read_l) &&
                        mem_mapping_access_allowed(map->flags,
                                                   _mem_state[c >> MEM_GRANULARITY_BITS].states[n].r))
                        read_mapping[c >> MEM_GRANULARITY_BITS] = map;

                    /* Bus */
                    n |= STATE_BUS;
                    wp = _mem_wp_bus[c >> MEM_GRANULARITY_BITS];

                    if (!wp && (map->write_b || map->write_w || map->write_l) &&
                        mem_mapping_bus_access_allowed(map->flags,
                                                       _mem_state[c >> MEM_GRANULARITY_BITS].states[n].w))
                        write_mapping_bus[c >> MEM_GRANULARITY_BITS] = map;
                    if ((map->read_b || map->read_w || map->read_l) &&
                        mem_mapping_bus_access_allowed(map->flags,
                                                       _mem_state[c >> MEM_GRANULARITY_BITS].states[n].r))
                        read_mapping_bus[c >> MEM_GRANULARITY_BITS] = map;
                }
            }
        }
        map = map->next;
    }

    /* THE ALIASES OF THE RANGE WERE CLEARED ABOVE, and the walk put back only
       what aliases with it. Whatever else lives under an alias -- the
       machine's RAM sixteen megabytes above an ISA adapter's linear
       aperture, say -- was cleared and never restored, and that memory
       vanished the moment the adapter's aperture was switched on. Put back
       every mapping that does not itself alias, wherever an alias of the
       range crosses it. */
    if (o_e != 0x00000000ULL) {
        for (o_c = o_a; o_c <= o_e; o_c += o_a) {
            uint64_t a_base = base + o_c;
            uint64_t a_end  = base + size + o_c;

            for (map = base_mapping; map != NULL; map = map->next) {
                if (!map->enable || (base_ignore & map->base_ignore))
                    continue;
                uint64_t m_base = (uint64_t) map->base;
                uint64_t m_end  = (uint64_t) map->base + (uint64_t) map->size;
                uint64_t start  = (m_base > a_base) ? m_base : a_base;
                uint64_t end    = (m_end < a_end) ? m_end : a_end;

                for (c = start; c < end; c += MEM_GRANULARITY_SIZE)
                    mem_mapping_apply_granule(map, c, !!in_smm);
            }
        }
    }

    /* Beige: memory traps put their proxies back over what was rebuilt. */
    if (mem_traps_armed)
        mem_trap_recalc();

    /* Beige: the map changed under the code too (mem_prefetch_hold_arm()). */
    mem_map_exec_gen++;

    __atomic_store_n(&mem_mapping_seq, mem_mapping_seq + 1, __ATOMIC_RELEASE);
    flushmmucache_nopc();

#ifdef ENABLE_MEM_LOG
    pclog("\nMemory map:\n");
    mem_mapping_t *write = (mem_mapping_t *) -1, *read = (mem_mapping_t *) -1, *write_bus = (mem_mapping_t *) -1, *read_bus = (mem_mapping_t *) -1;
    for (c = 0; c < (sizeof(write_mapping) / sizeof(write_mapping[0])); c++) {
        if ((write_mapping[c] == write) && (read_mapping[c] == read) && (write_mapping_bus[c] == write_bus) && (read_mapping_bus[c] == read_bus))
            continue;
        write = write_mapping[c];
        read = read_mapping[c];
        write_bus = write_mapping_bus[c];
        read_bus = read_mapping_bus[c];

        pclog("%08X | ", c << MEM_GRANULARITY_BITS);
        if (read) {
            pclog("R%c%c%c %08X+% 8X",
                read->read_b ? 'b' : ' ', read->read_w ? 'w' : ' ', read->read_l ? 'l' : ' ',
                read->base, read->size);
        } else {
            pclog("                      ");
        }
        if (write) {
            pclog(" | W%c%c%c %08X+% 8X",
                write->write_b ? 'b' : ' ', write->write_w ? 'w' : ' ', write->write_l ? 'l' : ' ',
                write->base, write->size);
        } else {
            pclog(" |                       ");
        }
        pclog(" | %c\n", _mem_exec[c] ? 'X' : ' ');

        if ((write != write_bus) || (read != read_bus)) {
            pclog("   ^ bus | ");
            if (read_bus) {
                pclog("R%c%c%c %08X+% 8X",
                    read_bus->read_b ? 'b' : ' ', read_bus->read_w ? 'w' : ' ', read_bus->read_l ? 'l' : ' ',
                    read_bus->base, read_bus->size);
            } else {
                pclog("                      ");
            }
            if (write_bus) {
                pclog(" | W%c%c%c %08X+% 8X",
                    write_bus->write_b ? 'b' : ' ', write_bus->write_w ? 'w' : ' ', write_bus->write_l ? 'l' : ' ',
                    write_bus->base, write_bus->size);
            } else {
                pclog(" |                       ");
            }
            pclog(" |\n");
        }
    }
    pclog("\n");
#endif

    thread_release_mutex(mem_mapping_mutex);
}

/* For a reader that must see the map between rebuilds, not during one. */
void
mem_mapping_lock(void)
{
    thread_wait_mutex(mem_mapping_mutex);
}

void
mem_mapping_unlock(void)
{
    thread_release_mutex(mem_mapping_mutex);
}

void
mem_set_wp(uint64_t base, uint64_t size, uint8_t flags, uint8_t wp)
{
    uint64_t       c;
    uint64_t       end = base + size;

    for (c = base; c < end; c += MEM_GRANULARITY_SIZE) {
        if (flags & ACCESS_BUS)
            _mem_wp_bus[c >> MEM_GRANULARITY_BITS] = wp;
        if (flags & ACCESS_CPU)
            _mem_wp[c >> MEM_GRANULARITY_BITS] = wp;
    }

    mem_mapping_recalc(base, size, 0x00000000);
}

void
mem_mapping_set(mem_mapping_t *map,
                uint32_t       base,
                uint32_t       size,
                uint8_t (*read_b)(uint32_t addr, void *priv),
                uint16_t (*read_w)(uint32_t addr, void *priv),
                uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec,
                uint32_t fl,
                void    *priv)
{
    if (size != 0x00000000)
        map->enable = 1;
    else
        map->enable = 0;
    map->base    = base;
    map->size    = size;
    map->mask    = (map->size ? 0xffffffff : 0x00000000);
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
    map->exec    = exec;
    map->flags   = fl;
    map->priv    = priv;
    map->next    = NULL;

    map->write_l_run = NULL;

    /*
       The ALi M6117 puts the RAM directly onto the internal 32-bit
       address bus but the external address bus is still 24-bit.
     */
    if (is6117 && (fl & MEM_MAPPING_ROMCS))
        map->base_ignore = 0xff000000;

    mem_log("mem_mapping_add(): Linked list structure: %08X -> %08X -> %08X\n", map->prev, map, map->next);

    /* If the mapping is disabled, there is no need to recalc anything. */
    if (size != 0x00000000)
        mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_add(mem_mapping_t *map,
                uint32_t       base,
                uint32_t       size,
                uint8_t (*read_b)(uint32_t addr, void *priv),
                uint16_t (*read_w)(uint32_t addr, void *priv),
                uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec,
                uint32_t fl,
                void    *priv)
{
    /* Do a sanity check */
    if ((base_mapping == NULL) && (last_mapping != NULL)) {
        fatal("mem_mapping_add(): NULL base mapping with non-NULL last mapping\n");
        return;
    } else if ((base_mapping != NULL) && (last_mapping == NULL)) {
        fatal("mem_mapping_add(): Non-NULL base mapping with NULL last mapping\n");
        return;
    } else if ((base_mapping != NULL) && (base_mapping->prev != NULL)) {
        fatal("mem_mapping_add(): Base mapping with a preceding mapping\n");
        return;
    } else if ((last_mapping != NULL) && (last_mapping->next != NULL)) {
        fatal("mem_mapping_add(): Last mapping with a following mapping\n");
        return;
    }

    /* Add mapping to the beginning of the list if necessary.*/
    if (base_mapping == NULL)
        base_mapping = map;

    /* Add mapping to the end of the list.*/
    if (last_mapping == NULL)
        map->prev = NULL;
    else {
        map->prev          = last_mapping;
        last_mapping->next = map;
    }
    last_mapping = map;

    mem_mapping_set(map, base, size, read_b, read_w, read_l,
                    write_b, write_w, write_l, exec, fl, priv);
}

void
mem_mapping_do_recalc(mem_mapping_t *map)
{
    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_set_handler(mem_mapping_t *map,
                        uint8_t (*read_b)(uint32_t addr, void *priv),
                        uint16_t (*read_w)(uint32_t addr, void *priv),
                        uint32_t (*read_l)(uint32_t addr, void *priv),
                        void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                        void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                        void (*write_l)(uint32_t addr, uint32_t val, void *priv))
{
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;

    map->write_l_run = NULL;

    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_set_write_handler(mem_mapping_t *map,
                              void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                              void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                              void (*write_l)(uint32_t addr, uint32_t val, void *priv))
{
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;

    map->write_l_run = NULL;

    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_set_write_l_run(mem_mapping_t *map,
                            uint32_t (*write_l_run)(uint32_t addr, const uint32_t *src, uint32_t n, void *priv))
{
    map->write_l_run = write_l_run;
}

void
mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size)
{
    /* Remove old mapping. */
    map->enable = 0;
    mem_mapping_recalc(map->base, map->size, map->base_ignore);

    /* Set new mapping. */
    map->enable = 1;
    map->base   = base;
    map->size   = size;
    /* A mapping added with no size got a mask of 0, which would fold every
       address onto the first byte of its exec memory; one set explicitly
       with mem_mapping_set_mask() is kept. */
    if (map->mask == 0x00000000)
        map->mask = 0xffffffff;

    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_set_base_ignore(mem_mapping_t *map, uint32_t base_ignore)
{
    /* Remove old mapping. */
    map->enable      = 0;
    mem_mapping_recalc(map->base, map->size, map->base_ignore);

    /* Set new mapping. */
    map->enable      = 1;
    map->base_ignore = base_ignore;

    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec)
{
    map->exec = exec;

    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_set_mask(mem_mapping_t *map, uint32_t mask)
{
    map->mask = mask;

    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_set_p(mem_mapping_t *map, void *priv)
{
    map->priv = priv;
}

void
mem_mapping_disable(mem_mapping_t *map)
{
    map->enable = 0;

    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_mapping_enable(mem_mapping_t *map)
{
    map->enable = 1;

    mem_mapping_recalc(map->base, map->size, map->base_ignore);
}

void
mem_set_access(uint8_t bitmap, int mode, uint32_t base, uint32_t size, uint16_t access)
{
    uint16_t       mask;
    uint16_t       smstate = 0x0000;
    const uint16_t smstates[4] = { 0x0000, (MEM_READ_SMRAM | MEM_WRITE_SMRAM),
                                   MEM_READ_SMRAM_EX, (MEM_READ_DISABLED_EX | MEM_WRITE_DISABLED_EX) };

    if (mode)
        mask = 0x2d6b;
    else
        mask = 0x1084;

    if (mode) {
        if (mode == 1)
            access = !!access;

        if (mode == 3) {
            if (access & ACCESS_SMRAM_X)
                smstate |= MEM_EXEC_SMRAM;
            if (access & ACCESS_SMRAM_R)
                smstate |= MEM_READ_SMRAM_2;
            if (access & ACCESS_SMRAM_W)
                smstate |= MEM_WRITE_SMRAM;
        } else
            smstate = smstates[access & 0x07];
    } else
        smstate = access & 0x6f7b;

    for (uint32_t c = 0; c < size; c += MEM_GRANULARITY_SIZE) {
        for (uint8_t i = 0; i < 4; i++) {
            if (bitmap & (1 << i)) {
                _mem_state[(c + base) >> MEM_GRANULARITY_BITS].vals[i] = (_mem_state[(c + base) >> MEM_GRANULARITY_BITS].vals[i] & mask) | smstate;
            }
        }

#ifdef ENABLE_MEM_LOG
        if (((c + base) >= 0xa0000) && ((c + base) <= 0xbffff)) {
            mem_log("Set mem state for block at %08X to %04X with bitmap %02X\n",
                    c + base, smstate, bitmap);
        }
#endif
    }

    mem_mapping_recalc(base, size, 0x00000000);
}

/* The processor's cache holding base..base+size: the CPU's accesses there, in
   SMM or not, go to the mappings flagged MEM_MAPPING_CACHE_ONLY, and the bus's
   still go to the bus. The other state bits are left as the chipset set them. */
void
mem_set_cache_access(uint32_t base, uint32_t size, int cached)
{
    const uint16_t bits = ACCESS_X_CACHE | ACCESS_W_CACHE | ACCESS_R_CACHE;

    for (uint32_t c = 0; c < size; c += MEM_GRANULARITY_SIZE) {
        for (uint8_t i = 0; i < 2; i++) {
            if (cached)
                _mem_state[(c + base) >> MEM_GRANULARITY_BITS].vals[i] |= bits;
            else
                _mem_state[(c + base) >> MEM_GRANULARITY_BITS].vals[i] &= ~bits;
        }
    }

    mem_mapping_recalc(base, size, 0x00000000);
}

/* Whether nothing answers on the bus anywhere in base..base+size: no RAM, ROM
   or device to read from or write back to. */
int
mem_bus_unbacked(uint32_t base, uint32_t size)
{
    for (uint64_t c = base; c < ((uint64_t) base + size); c += MEM_GRANULARITY_SIZE) {
        if (read_mapping_bus[c >> MEM_GRANULARITY_BITS] || write_mapping_bus[c >> MEM_GRANULARITY_BITS])
            return 0;
    }

    return 1;
}

void
mem_a20_init(void)
{
    if (is286) {
        mem_a20_key = mem_a20_alt = mem_a20_state = 0;
        rammask = cpu_16bitbus ? 0xffffff : 0xffffffff;
        if (is6117 || is386ex)
            rammask |= 0x3000000;
        flushmmucache();
#if 0
        mem_a20_state = mem_a20_key | mem_a20_alt;
#endif
    } else {
        rammask = 0xfffff;
        flushmmucache();
        mem_a20_key = mem_a20_alt = mem_a20_state = 0;
    }
}

/* Close all the memory mappings. */
void
mem_close(void)
{
    mem_mapping_t *map = base_mapping;
    mem_mapping_t *next;

    while (map != NULL) {
        next      = map->next;
        map->prev = map->next = NULL;
        map                   = next;
    }

    base_mapping = last_mapping = 0;
}

static void
mem_add_ram_mapping(mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    mem_mapping_add(mapping, base, size,
                    mem_read_ram, mem_read_ramw, mem_read_raml,
                    mem_write_ram, mem_write_ramw, mem_write_raml,
                    ram + base, MEM_MAPPING_INTERNAL, NULL);
}

static void
mem_init_ram_mapping(mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    mem_set_mem_state_both(base, size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
    mem_add_ram_mapping(mapping, base, size);
}

void
mem_zero(void)
{
    memset(ram, 0x00, ram_size + 16);
}

/* Reset the memory state. */
void
mem_reset(void)
{
    size_t m;
    uint8_t large_mem = 0;

    memset(page_ff, 0xff, sizeof(page_ff));

    if (byte_dirty_mask) {
        free(byte_dirty_mask);
        byte_dirty_mask = NULL;
    }

    if (byte_code_present_mask) {
        free(byte_code_present_mask);
        byte_code_present_mask = NULL;
    }

    /* Free the old pages array, if necessary. */
    if (pages) {
        free(pages);
        pages = NULL;
    }

    if (ram != NULL) {
        plat_munmap(ram, ram_size);
        ram      = NULL;
        ram_size = 0;
    }

    m = 1024UL * (size_t) mem_size;

    ram_size = m;
    /* Allocate 16 extra bytes of RAM to mitigate some dynarec recompiler memory access quirks. */
    ram      = (uint8_t *) plat_mmap(ram_size + 16, 0, &large_mem); /* allocate and clear the RAM block */
    if (ram == NULL) {
        fatal("Failed to allocate RAM block. Make sure you have enough RAM available.\n");
        return;
    }

    if (large_mem)
        pclog("Allocated %.02lf megabytes of large pages for RAM\n", ram_size / (double)(1024 * 1024));

    /*
     * Allocate the page table based on how much RAM we have.
     * We re-allocate the table on each (hard) reset, as the
     * memory amount could have changed.
     */
    if (is286) {
        if (cpu_16bitbus) {
            /* 80286/386SX; maximum address space is 16MB + 16 MB for EMS. */
            m = 8192;
            /* ALi M6117 / Intel 386EX; maximum address space is 64MB. */
            if (is6117 || is386ex)
                m <<= 2;
        } else {
            /* 80386DX+; maximum address space is 4GB. */
            m = 1048576;
        }
    } else {
        /* 8088/86; maximum address space is 1MB. */
        m = 256;
    }

    addr_space_size = m;

    /*
     * Allocate and initialize the (new) page table.
     */
    pages_sz = m;
    pages    = (page_t *) calloc(m, sizeof(page_t));

    /* Every processor's page_lookup pointed into the old pages. */
    for (int n = 0; n < CPU_SMP_MAX; n++) {
        if (mem_tlbs[n].page != NULL)
            memset(mem_tlbs[n].page, 0x00, (1 << 20) * sizeof(page_t *));
    }
    mem_tlb_others_stale();

    byte_dirty_mask = calloc(1, ((size_t) mem_size * 1024) / 8);

    byte_code_present_mask = calloc(1, ((size_t) mem_size * 1024) / 8);

    for (uint32_t c = 0; c < pages_sz; c++) {
        if (((uint64_t) c << 12) >= ((uint64_t) mem_size << 10))
            pages[c].mem = page_ff;
        else {

            pages[c].mem = &ram[c << 12];
        }
        if (c < m) {
            pages[c].write_b = mem_write_ramb_page;
            pages[c].write_w = mem_write_ramw_page;
            pages[c].write_l = mem_write_raml_page;
        }
        pages[c].evict_prev             = EVICT_NOT_IN_LIST;
        pages[c].byte_dirty_mask        = &byte_dirty_mask[c * 64];
        pages[c].byte_code_present_mask = &byte_code_present_mask[c * 64];
    }

    memset(_mem_exec, 0x00, sizeof(_mem_exec));
    /* Reads of absent physical memory return floating high bits - see rammap() above. */
    memset(mem_unbacked_pt_page, 0xff, sizeof(mem_unbacked_pt_page));
    memset(_mem_wp, 0x00, sizeof(_mem_wp));
    memset(_mem_wp_bus, 0x00, sizeof(_mem_wp_bus));
    memset(write_mapping, 0x00, sizeof(write_mapping));
    memset(read_mapping, 0x00, sizeof(read_mapping));
    memset(write_mapping_bus, 0x00, sizeof(write_mapping_bus));
    memset(read_mapping_bus, 0x00, sizeof(read_mapping_bus));

    base_mapping = last_mapping = NULL;

    /* Set the entire memory space as external. */
    memset(_mem_state, 0x00, sizeof(_mem_state));

    /* Set the low RAM space as internal. */
    mem_init_ram_mapping(&ram_low_mapping, 0x000000, (mem_size > 640) ? 0xa0000 : mem_size * 1024);

    if (mem_size > 1024) {
        if (cpu_16bitbus && !(is6117 || is386ex) && (mem_size > 16256))
            mem_init_ram_mapping(&ram_high_mapping, 0x100000, (16256 - 1024) * 1024);
        else if (cpu_16bitbus && (is6117 || is386ex) && (mem_size > 65408))
            mem_init_ram_mapping(&ram_high_mapping, 0x100000, (65408 - 1024) * 1024);
        else
           mem_init_ram_mapping(&ram_high_mapping, 0x100000, (mem_size - 1024) * 1024);
    }

    if (mem_size > 768) {
        mem_add_ram_mapping(&ram_mid_mapping, 0xa0000, 0x60000);

        mem_add_ram_mapping(&ram_mid_mapping2, 0xa0000, 0x60000);
        mem_mapping_disable(&ram_mid_mapping2);
    }

    mem_mapping_add(&ram_remapped_mapping, mem_size * 1024, 256 * 1024,
                    mem_read_remapped, mem_read_remappedw, mem_read_remappedl,
                    mem_write_remapped, mem_write_remappedw, mem_write_remappedl,
                    ram + 0xa0000, MEM_MAPPING_INTERNAL, NULL);
    mem_mapping_disable(&ram_remapped_mapping);

    /* Mapping for SiS 471 relocation which relocates A0000-BFFFF, D0000-EFFFF, which is non-contiguous. */
    mem_mapping_add(&ram_remapped_mapping2, mem_size * 1024, 256 * 1024,
                    mem_read_remapped2, mem_read_remappedw2, mem_read_remappedl2,
                    mem_write_remapped2, mem_write_remappedw2, mem_write_remappedl2,
                    ram + 0xd0000, MEM_MAPPING_INTERNAL, NULL);
    mem_mapping_disable(&ram_remapped_mapping2);

    cpu_car_reset();

    mem_a20_init();

    purgable_page_list_head = 0;
    purgeable_page_count    = 0;
}

void
mem_init(void)
{
    /* Perform a one-time init. */
    ram = rom = NULL;
    pages     = NULL;

    if (mem_mapping_mutex == NULL)
        mem_mapping_mutex = thread_create_mutex();
}

static void
mem_remap_top_ex_common(int kb, uint32_t start, int mid, int extended)
{
    uint32_t   c;
    int        offset;
    int        size = mem_size - 640;
    int        set        = 1;
    static int old_kb     = 0;
    int        sis_mode   = 0;
    uint32_t   start_addr = 0;
    uint32_t   addr = 0;

    mem_log("MEM: remapping top %iKB (mem=%i)\n", kb, mem_size);
    if (mem_size <= 640)
        return;

    /* SiS 471 special mode. */
    if (kb == -256) {
        kb       = 256;
        sis_mode = 1;
    }

    /* Legacy chipset relocation is confined to the 24-bit address space. */
    if (!extended && (kb != 0) && (mem_size >= (16384 - kb)))
        return;

    if (kb == 0) {
        kb  = old_kb;
        set = 0;
    }

    if (size > kb)
        size = kb;

    if (((uint64_t) start + size) > ((uint64_t) pages_sz << 2))
        return;

    if (set)
        old_kb = kb;

    remap_start_addr  = start << 10;
    remap_start_addr2 = (start << 10) + 0x00020000;

    for (c = ((start * 1024) >> 12); c < (((start + size) * 1024) >> 12); c++) {
        offset = c - ((start * 1024) >> 12);
        /* Use A0000-BFFFF, D0000-EFFFF instead of C0000-DFFFF, E0000-FFFFF. */
        addr = 0xa0000 + (offset << 12);
        if (sis_mode) {
            /* A0000-DFFFF -> A0000-BFFFF, D0000-EFFFF */
            if (addr >= 0x000c0000)
                addr += 0x00010000;
        }
        if (start_addr == 0)
            start_addr = addr;
        pages[c].mem     = set ? &ram[addr] : page_ff;
        pages[c].write_b = set ? mem_write_ramb_page : NULL;
        pages[c].write_w = set ? mem_write_ramw_page : NULL;
        pages[c].write_l = set ? mem_write_raml_page : NULL;
        pages[c].byte_dirty_mask        = &byte_dirty_mask[(addr >> 12) * 64];
        pages[c].byte_code_present_mask = &byte_code_present_mask[(addr >> 12) * 64];
    }

    mem_set_mem_state_both(start * 1024, size * 1024, set ? (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL) : (MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL));

    for (c = 0xa0; c < 0xf0; c++) {
        if ((c >= 0xc0) && (c <= 0xcf))
            continue;

        if (sis_mode || ((c << 12) >= (mem_size << 10)))
            pages[c].mem = page_ff;
        else {
            pages[c].mem = &ram[c << 12];
        }
        if (!sis_mode && (c < addr_space_size)) {
            pages[c].write_b = mem_write_ramb_page;
            pages[c].write_w = mem_write_ramw_page;
            pages[c].write_l = mem_write_raml_page;
        } else {
            pages[c].write_b = NULL;
            pages[c].write_w = NULL;
            pages[c].write_l = NULL;
        }
        pages[c].byte_dirty_mask        = &byte_dirty_mask[c * 64];
        pages[c].byte_code_present_mask = &byte_code_present_mask[c * 64];
    }

    if (set) {
        if (sis_mode) {
            mem_mapping_set_addr(&ram_remapped_mapping, start * 1024, 0x00020000);
            mem_mapping_set_exec(&ram_remapped_mapping, ram + 0x000a0000);
            mem_mapping_set_addr(&ram_remapped_mapping2, (start * 1024) + 0x00020000, 0x00020000);
            mem_mapping_set_exec(&ram_remapped_mapping2, ram + 0x000d0000);

            if (mid) {
                mem_mapping_set_addr(&ram_mid_mapping, 0x000c0000, 0x00010000);
                mem_mapping_set_exec(&ram_mid_mapping, ram + 0x000c0000);
                mem_mapping_set_addr(&ram_mid_mapping2, 0x000f0000, 0x00010000);
                mem_mapping_set_exec(&ram_mid_mapping2, ram + 0x000f0000);
            }
        } else {
            mem_mapping_set_addr(&ram_remapped_mapping, start * 1024, size * 1024);
            mem_mapping_set_exec(&ram_remapped_mapping, ram + start_addr);
            mem_mapping_disable(&ram_remapped_mapping2);

            if (mid) {
                mem_mapping_set_addr(&ram_mid_mapping, 0x000a0000, 0x00060000);
                mem_mapping_set_exec(&ram_mid_mapping, ram + 0x000a0000);
                mem_mapping_disable(&ram_mid_mapping2);
            }
        }
    } else {
        mem_mapping_disable(&ram_remapped_mapping);
        mem_mapping_disable(&ram_remapped_mapping2);

        if (mid) {
            mem_mapping_set_addr(&ram_mid_mapping, 0x000a0000, 0x00060000);
            mem_mapping_set_exec(&ram_mid_mapping, ram + 0x000a0000);
            mem_mapping_disable(&ram_mid_mapping2);
        }
    }

    flushmmucache();
}

void
mem_remap_top_ex(int kb, uint32_t start)
{
    mem_remap_top_ex_common(kb, start, 1, 0);
}

void
mem_remap_top_ex_nomid(int kb, uint32_t start)
{
    mem_remap_top_ex_common(kb, start, 0, 0);
}

void
mem_remap_top(int kb)
{
    mem_remap_top_ex(kb, (mem_size >= 1024) ? mem_size : 1024);
}

void
mem_remap_top_extended(int kb)
{
    mem_remap_top_ex_common(kb, (mem_size >= 1024) ? mem_size : 1024,
                            1, !cpu_16bitbus);
}

void
mem_remap_top_nomid(int kb)
{
    mem_remap_top_ex_nomid(kb, (mem_size >= 1024) ? mem_size : 1024);
}

void
mem_reset_page_blocks(void)
{
    if (pages == NULL)
        return;

    for (uint32_t c = 0; c < pages_sz; c++) {
        pages[c].write_b = mem_write_ramb_page;
        pages[c].write_w = mem_write_ramw_page;
        pages[c].write_l = mem_write_raml_page;
        pages[c].block   = BLOCK_INVALID;
        pages[c].block_2 = BLOCK_INVALID;
        pages[c].head    = BLOCK_INVALID;
    }
}

/* A chipset that makes the A20 gate itself: it is told of the requests (the
   keyboard controller's output, port 92h's, its own) as they change, and A20
   follows mem_a20_gate alone. The CS5530 traps the change into an SMI, and
   the handler sets the MediaGX's A20M bit, which sets the gate. */
void  (*mem_a20_trap)(int state, void *priv) = NULL;
void   *mem_a20_trap_priv                    = NULL;
int     mem_a20_gate                         = 1;
static int mem_a20_request                   = -1;

void
mem_a20_recalc(void)
{
    int       state;
    uint32_t *mask;

    if (!is286) {
        rammask = 0xfffff;
        flushmmucache();
        mem_a20_key = mem_a20_alt = mem_a20_state = mem_a20_chipset = 0;

        return;
    }

    state = mem_a20_key | mem_a20_alt | mem_a20_chipset;
    if (mem_a20_trap != NULL) {
        if (state != mem_a20_request) {
            mem_a20_request = state;
            mem_a20_trap(state, mem_a20_trap_priv);
        }
        state = mem_a20_gate;
    }

    /* In SMM with A20 unmasked there, the mask is the one RSM puts back. */
    mask = (in_smm && unmask_a20_in_smm) ? &old_rammask : &rammask;
    if (state && !mem_a20_state) {
        *mask = cpu_16bitbus ? 0xffffff : 0xffffffff;
        if (is6117 || is386ex)
            *mask |= 0x3000000;
        flushmmucache();
    } else if (!state && mem_a20_state) {
        *mask = cpu_16bitbus ? 0xefffff : 0xffefffff;
        if (is6117 || is386ex)
            *mask |= 0x3000000;
        flushmmucache();
    }

    mem_a20_state = state;
}
#endif /* CPU_FX */
