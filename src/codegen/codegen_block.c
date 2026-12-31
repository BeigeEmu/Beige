#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/cpu_lock.h>
#include <beige/mem.h>
#include <beige/plat_unused.h>
#include <beige/timer.h>

#include "x86.h"
#include "x86_flags.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x87_sf.h"
#include "x87.h"

#include "386_common.h"

#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_allocator.h"
#include "codegen_backend.h"
#include "codegen_ops_sse.h"
#include "codegen_ir.h"
#include "codegen_link.h"
#include "codegen_reg.h"
#include "codegen_ops_mmx_shift.h" /* Beige: Phase 2g's table set-up */
#include "codegen_ops_3dnow.h"

/*Blocks made since start: BEIGE_SMP_STATS shows the rate (cpu_smp.c).*/
uint64_t codegen_blocks_made;

uint8_t *block_write_data = NULL;

int      codegen_v86_64k;
int      mmx_ebx_ecx_loaded;
int      codegen_flags_changed = 0;
int      codegen_fpu_entered   = 0;
int      codegen_fpu_es_check  = 0;
int      codegen_mmx_entered   = 0;
int      codegen_sse_entered   = 0;
int      codegen_in_place_end  = 0;
uint8_t  codegen_fpu_tag_valid = 0;
uint8_t  codegen_fpu_tag_empty = 0;
int      codegen_fpu_loaded_iq[8];
x86seg  *op_ea_seg;
int      op_ssegs;
uint32_t op_old_pc;

uint32_t recomp_page = -1;

int        block_current = 0;
static int block_num;
int        block_pos;

uint32_t codegen_endpc;

int        codegen_block_cycles;

#ifdef DEBUG_EXTRA
uint32_t instr_counts[256 * 256];
#endif

static uint32_t block_free_list;
static void     delete_block(codeblock_t *block);
static void     delete_dirty_block(codeblock_t *block);

/*Temporary list of code blocks that have recently been evicted. This allows for
  some historical state to be kept when a block is the target of self-modifying
  code.

  The size of this list is limited to DIRTY_LIST_MAX_SIZE blocks. When this is
  exceeded the oldest entry will be moved to the free list.*/
static uint32_t block_dirty_list_head;
static uint32_t block_dirty_list_tail;
static int      dirty_list_size = 0;
#define DIRTY_LIST_MAX_SIZE 64

/*Earlier compiled versions of byte-mask blocks that read their immediates from
  memory (CODEBLOCK_NO_IMMEDIATES). Code that flips one of its opcodes back and
  forth, such as a clc/stc used as a switch, dirties its block on every flip,
  and no compile mode covers a changed opcode. When such a block is
  invalidated its compiled code is kept with the code bytes it was compiled
  from; when the block is next run, a kept version whose bytes match guest
  memory again is put back instead of compiling the same bytes again. It is
  put back only on the terms any cached block is run on: the same code bytes,
  status and FPU top-of-stack, and the same page for its second chunk. The
  bytes are read where instructions are fetched from (_mem_exec), and that
  mapping must be the one the version was compiled under: a version reads its
  immediates through pointers into it, and ROM and shadow RAM at one address
  can differ.*/
#define BLOCK_VERSION_NR        8192
#define BLOCK_VERSION_PER_BLOCK 16

enum {
    BLOCK_VERSION_FREE = 0,
    BLOCK_VERSION_CURRENT,
    BLOCK_VERSION_KEPT
};

typedef struct block_version_t {
    struct mem_block_t *head_mem_block;
    const uint8_t      *exec, *exec_2; /*_mem_exec[] of each chunk's page when compiled*/
    uint64_t            page_mask, page_mask2;
    uint32_t            phys_2;
    uint32_t            owner; /*Number of the code block*/
    uint16_t            cs_sel; /*CS selector: x87 code stores it as the FPU CS*/
    uint16_t            status;
    uint16_t            flags; /*CODEBLOCK_HAS_FPU and CODEBLOCK_STATIC_TOP of this version*/
    uint16_t            next;  /*Next older kept version of the owner, or the next free one*/
    uint8_t             TOP;
    uint8_t             state;
    uint8_t             code[128]; /*The first 64-byte chunk, then the second*/
} block_version_t;

/*Index 0 is not used: 0 means none*/
static block_version_t block_versions[BLOCK_VERSION_NR + 1];
static uint16_t        block_version_free_list;
static uint16_t        block_version_hand = 1;
/*Version of the code a block holds now, and its newest kept version*/
static uint16_t block_version_cur[BLOCK_SIZE];
static uint16_t block_version_kept[BLOCK_SIZE];
/*The block's two chunks as fetched when its compile started. A version is
  recorded only if they are unchanged at the end: the compile pass runs the
  block, and not every change to code bytes or to the second chunk's mapping
  marks them dirty (page table accessed bits, writes through a direct write
  lookup, a CR3 load). Each instruction is also checked as it is compiled
  (codegen_block_version_check_ins()), since a change can be undone again
  before the end.*/
static int            block_version_start_ok;
static const uint8_t *block_version_start_exec, *block_version_start_exec_2;
static uint32_t       block_version_start_phys_2;
static uint16_t       block_version_start_cs;
static uint8_t        block_version_start_code[128];

static void
block_version_owner_sync(uint32_t block_nr)
{
    codegen_allocator_owner(block_nr, codeblock[block_nr].head_mem_block || block_version_kept[block_nr]);
}

static void
block_versions_init(void)
{
    memset(block_versions, 0, sizeof(block_versions));
    memset(block_version_cur, 0, sizeof(block_version_cur));
    memset(block_version_kept, 0, sizeof(block_version_kept));
    for (int c = 1; c <= BLOCK_VERSION_NR; c++)
        block_versions[c].next = (c < BLOCK_VERSION_NR) ? (c + 1) : 0;
    block_version_free_list = 1;
    block_version_hand      = 1;
}

static void
block_version_free(uint16_t nr)
{
    block_version_t *v = &block_versions[nr];

    if ((v->state == BLOCK_VERSION_KEPT) && v->head_mem_block)
        codegen_allocator_free_version(v->head_mem_block);
    v->head_mem_block       = NULL;
    v->state                = BLOCK_VERSION_FREE;
    v->next                 = block_version_free_list;
    block_version_free_list = nr;
}

/*Unlink a kept version from its owner's list and free it*/
static void
block_version_drop_kept(uint16_t nr)
{
    uint16_t *link = &block_version_kept[block_versions[nr].owner];

    while (*link && (*link != nr))
        link = &block_versions[*link].next;
    if (*link)
        *link = block_versions[nr].next;
    block_version_free(nr);
    block_version_owner_sync(block_versions[nr].owner);
}

static uint16_t
block_version_alloc(void)
{
    uint16_t nr;

    if (!block_version_free_list) {
        /*Every record in use: free the next kept version round the pool*/
        for (int c = 0; c < BLOCK_VERSION_NR; c++) {
            nr                 = block_version_hand;
            block_version_hand = (block_version_hand % BLOCK_VERSION_NR) + 1;
            if (block_versions[nr].state == BLOCK_VERSION_KEPT) {
                block_version_drop_kept(nr);
                break;
            }
        }
        if (!block_version_free_list)
            return 0;
    }
    nr                      = block_version_free_list;
    block_version_free_list = block_versions[nr].next;
    block_versions[nr].next = 0;
    return nr;
}

/*The block is being freed: its current version's memory goes with the block,
  its kept versions' memory goes here.*/
static void
block_versions_free_all(uint32_t block_nr)
{
    if (block_version_cur[block_nr]) {
        block_version_free(block_version_cur[block_nr]);
        block_version_cur[block_nr] = 0;
    }
    while (block_version_kept[block_nr]) {
        uint16_t nr                  = block_version_kept[block_nr];
        block_version_kept[block_nr] = block_versions[nr].next;
        block_version_free(nr);
    }
    block_version_owner_sync(block_nr);
}

/*Copy the 64-byte chunk at phys, as fetched, into code and return the
  mapping it came from; NULL if code there is not fetched from host memory.*/
static const uint8_t *
block_version_read_chunk(uint32_t phys, uint8_t *code)
{
    const uint8_t *exec = _mem_exec[phys >> MEM_GRANULARITY_BITS];

    if (exec)
        memcpy(code, &exec[(phys & MEM_GRANULARITY_MASK) & ~0x3f], 64);
    return exec;
}

static int
block_version_chunk_matches(uint32_t phys, const uint8_t *exec, uint64_t mask, const uint8_t *code)
{
    const uint8_t *fetch = _mem_exec[phys >> MEM_GRANULARITY_BITS];

    if (!fetch || (fetch != exec))
        return 0;
    fetch = &fetch[(phys & MEM_GRANULARITY_MASK) & ~0x3f];
    for (int c = 0; c < 64; c++) {
        if ((mask & ((uint64_t) 1 << c)) && (fetch[c] != code[c]))
            return 0;
    }
    return 1;
}

#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
const int codegen_has_block_link = 1;

/*cpu_dyn_block_link as of the last codegen_init()/codegen_reset(). Both free
  every block, so no block runs under a mode other than the one it was
  compiled for: a block compiled without links returns garbage.*/
int codegen_block_link = 1;

/*Beige: test switches for block links, read once. Both backends link with
  two processors or more (arm64 since 2026-12-11: its link routine tests the
  running processor's own TSC, timer target and IRR bit, as x86-64's
  two-processor one). BEIGE_NO_LINK_SMP=1 turns links off with two processors
  or more, BEIGE_NO_LINK=1 with any number.*/
static int
codegen_link_env(const char *name)
{
    const char *e = getenv(name);

    return (e != NULL) && (atoi(e) != 0);
}

extern int cpu_smp_count; /* cpu_smp.c */

static int
codegen_link_allowed(void)
{
    static int no_link = -1;
    static int no_link_smp;

    if (no_link < 0) {
        no_link     = codegen_link_env("BEIGE_NO_LINK");
        no_link_smp = codegen_link_env("BEIGE_NO_LINK_SMP");
        if (no_link || no_link_smp)
            pclog("Codegen: block links off%s (BEIGE_NO_LINK%s)\n", no_link ? "" : " with two processors", no_link ? "" : "_SMP");
    }
    if (no_link)
        return 0;
    return (cpu_smp_count < 2) || !no_link_smp;
}

/*Last link_gen handed out. Values only grow between wraps, so a block never
  gets back a value a slot may still hold for it.*/
static uint32_t link_gen_last = 0;

#    ifdef CODEGEN_BACKEND_HAS_LINK_SETS
codegen_link_set_t codegen_link_sets[CODEGEN_LINK_SETS] __attribute__((aligned(64)));

/*The orders of e[0..2], most recently used first: 012 021 102 120 201 210*/
const uint8_t codegen_link_set_mtf[6][4] = {
    { 0, 2, 4 },
    { 1, 2, 4 },
    { 0, 2, 5 },
    { 0, 3, 5 },
    { 1, 3, 4 },
    { 1, 3, 5 }
};
/*The least recently used entry of each order*/
static const uint8_t link_set_lru[6] = { 2, 1, 2, 0, 1, 0 };

uint16_t        codegen_link_site_set[BLOCK_SIZE * CODEGEN_LINK_SLOTS];
static uint16_t link_set_free[CODEGEN_LINK_SETS];
static int      link_set_free_nr;

static void
link_sets_reset(void)
{
    memset(codegen_link_site_set, 0, sizeof(codegen_link_site_set));
    link_set_free_nr = 0;
    for (int c = CODEGEN_LINK_SETS - 1; c > 0; c--)
        link_set_free[link_set_free_nr++] = c;
}

static void
link_site_release(int site)
{
    if (codegen_link_site_set[site] && (codegen_link_site_set[site] != CODEGEN_LINK_SET_ONE))
        link_set_free[link_set_free_nr++] = codegen_link_site_set[site];
    codegen_link_site_set[site] = 0;
}

/*The slot is about to be filled for a target at another key: keep the record
  it holds in its set, in the entry that holds that target if one does (as
  the routine would have swapped it), else in the least recently used one.
  With no set yet, the slot gets one the second time its target changes.*/
static void
link_set_keep(codegen_link_slot_t *slot)
{
    const int           site = ((uintptr_t) slot - (uintptr_t) codegen_link_slots) / sizeof(codegen_link_slot_t);
    codegen_link_set_t *set;
    int                 n;

    if (!codegen_link_site_set[site]) {
        codegen_link_site_set[site] = CODEGEN_LINK_SET_ONE;
        return;
    }
    if (codegen_link_site_set[site] == CODEGEN_LINK_SET_ONE) {
        if (!link_set_free_nr)
            return;
        codegen_link_site_set[site] = link_set_free[--link_set_free_nr];
        set                         = &codegen_link_sets[codegen_link_site_set[site]];
        memset(set, 0, sizeof(codegen_link_set_t));
#        if defined(__aarch64__) || defined(_M_ARM64)
        slot->set = set->e[1].set = set->e[2].set = codegen_link_site_set[site];
#        endif
        set->e[0] = *slot;
        return;
    }
    set = &codegen_link_sets[codegen_link_site_set[site]];
    for (n = 0; n < 3; n++) {
        if ((set->e[n].exit_pc == cpu_state.pc) && (set->e[n].exit_cs == cs))
            break;
    }
    if (n == 3)
        n = link_set_lru[set->order];
    set->e[n]  = *slot;
    set->order = codegen_link_set_mtf[set->order][n];
}
#    endif

void
codegen_link_reset(void)
{
    memset(codegen_link_slots, 0, sizeof(codegen_link_slots));
#    ifdef CODEGEN_BACKEND_HAS_LINK_JCACHE
    memset(codegen_link_jcache, 0, sizeof(codegen_link_jcache));
#    endif
#    ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    link_sets_reset();
#    endif
}

void
codegen_link_block_changed(codeblock_t *block)
{
    if (!codegen_block_link)
        return;

    link_gen_last++;
    if (!link_gen_last) {
        /*Wrapped. Empty every slot and renumber every block, so no value
          given out before the wrap can come back to the same block.*/
        codegen_link_reset();
        for (int c = 0; c < BLOCK_SIZE; c++)
            codeblock[c].link_gen = ++link_gen_last;
        link_gen_last++;
    }
    block->link_gen = link_gen_last;
}

/*Empty the slots used by the block's own exits.*/
static void
link_slots_clear(codeblock_t *block)
{
#    ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    for (int c = 0; c < CODEGEN_LINK_SLOTS; c++)
        link_site_release(get_block_nr(block) * CODEGEN_LINK_SLOTS + c);
#    endif
    memset(codegen_link_slots[get_block_nr(block)], 0, sizeof(codegen_link_slots[0]));
}

/*Beige (Phase 4a): the link routine takes a slot's translation while
  mem_xlat_gen has not moved (codegen_link_slot_t::xlat_gen); 0 leaves it
  to readlookup2 alone (BEIGE_LINK_XLAT_GEN=0). Read before the routine is
  built.*/
int codegen_link_xlat_gen = 1;

/*Beige (4b): a set hit trades records with the slot (codegen_link.h)*/
int codegen_link_set_trade = 0;

void
codegen_link_patch(codegen_link_slot_t *from, codeblock_t *block, uint32_t phys)
{
    CODEGEN_LOCK_ASSERT("codegen_link_patch");
    JSTAT(JSTAT_LINK_PATCH);
    const uint32_t       virt     = cs + cpu_state.pc;
    uintptr_t            xlat     = 0;
    uintptr_t            xlat_val = 0;
    codegen_link_slot_t *slot;
    uint8_t              two_page = !!block->page_mask2;
    /*The two bits npxc decides are always the same, so status and npxc
      together are never 0*/
    const uint16_t       status   = (cpu_cur_status & ~CPU_STATUS_FPU_RC_NZ) | CPU_STATUS_FPU_PC24;

    /*Only a compiled block the hash already points to.*/
    if ((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) != CODEBLOCK_WAS_RECOMPILED)
        return;
    if (codeblock_hash[BLOCK_HASH(phys, block->status)] != get_block_nr(block))
        return;
    if (cr0 >> 31) {
        /*The routine can only redo the translation from readlookup2: the
          running processor's, so the slot keeps the entry's offset in it*/
        xlat     = (uintptr_t) (virt >> 12) * sizeof(uintptr_t);
        xlat_val = readlookup2[virt >> 12];
        if ((int) xlat_val == -1) {
            JSTAT(JSTAT_LINK_PATCH_NOXLAT);
            return;
        }
    }
    /*phys may have come from get_phys()'s one-entry cache, which can be
      stale. Only fill if a fresh translation gives the same page.*/
    if (cr0 >> 31) {
        if ((((uint32_t) ((xlat_val + (virt & ~0xfff)) - (uintptr_t) ram)) & ~0xfff) != (phys & ~0xfff)) {
            JSTAT(JSTAT_LINK_PATCH_STALE);
            return;
        }
    } else if (((virt & rammask) & ~0xfff) != (phys & ~0xfff)) {
        JSTAT(JSTAT_LINK_PATCH_STALE);
        return;
    }

    /*Beige (Phase 4a): the second page's translation as the link routine
      makes it (from the address the C loop takes from the block's pc), from
      readlookup2 as that routine reads it: if it is phys_2 now, it holds while
      the first page's does (codegen_link_slot_t::xlat_gen)*/
#    if defined __amd64__ || defined _M_X64
    if (two_page && codegen_link_xlat_gen && (cr0 >> 31) && (block->phys_2 != (uint32_t) -1)) {
        const uint32_t  pc_2 = block->pc + ((block->flags & CODEBLOCK_BYTE_MASK) ? 0x40 : 0x400);
        const uintptr_t e    = readlookup2[pc_2 >> 12];

        if (((int) e != -1) && (((((uint32_t) ((e + (pc_2 & ~0xfff)) - (uintptr_t) ram)) ^ block->phys_2) & ~0xfff) == 0))
            two_page |= 2;
    }
#    endif

    /*The exit's own slot, whatever it held*/
    slot = from;

    /*Beige (Phase 1c): most returns that reach here are a link that missed for
      time or an interrupt, with the slot already holding this very target:
      every store below would write what is there. Nothing to do then.*/
    if (slot->entry && (slot->block == block) && (slot->gen == block->link_gen) && (slot->exit_pc == cpu_state.pc)
        && (slot->exit_cs == cs) && (slot->status == status) && (slot->npxc == (uint16_t) (cpu_state.npxc & 0x0f00))
        && (slot->cr0_bits == (cr0 & 0xc0000000)) && (slot->virt == virt) && (slot->phys_page == (phys & ~0xfff))
        && (slot->rammask == ((cr0 >> 31) ? codegen_link_xlat_key() : rammask)) && (slot->xlat == xlat) && (slot->xlat_val == xlat_val)
        && (slot->mem_exec == &_mem_exec[phys >> MEM_GRANULARITY_BITS]) && (slot->hash == &codeblock_hash[BLOCK_HASH(phys, block->status)])
        && (slot->block_nr == (uint32_t) get_block_nr(block))
        && (slot->top_mask == ((block->flags & CODEBLOCK_STATIC_TOP) ? 7 : 0))
        && (slot->top == (uint8_t) ((block->flags & CODEBLOCK_STATIC_TOP) ? block->TOP : 0))
        && (slot->two_page == two_page) && (slot->page_mask == block->page_mask)
        && (slot->dirty_mask == block->dirty_mask)
        && (slot->entry == &block->data[BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET])) {
        JSTAT(JSTAT_LINK_PATCH_SAME);
        return;
    }
#    ifdef CODEGEN_BACKEND_HAS_LINK_SETS
    if (slot->entry && ((slot->exit_pc != cpu_state.pc) || (slot->exit_cs != cs)))
        link_set_keep(slot);
#    endif

    slot->entry      = NULL;
    slot->exit_pc    = cpu_state.pc;
    slot->exit_cs    = cs;
    slot->block      = block;
    slot->gen        = block->link_gen;
    slot->status     = status;
    slot->npxc       = cpu_state.npxc & 0x0f00;
    slot->cr0_bits   = cr0 & 0xc0000000;
    slot->virt       = virt;
    slot->phys_page  = phys & ~0xfff;
    slot->rammask    = (cr0 >> 31) ? codegen_link_xlat_key() : rammask;
    slot->xlat       = xlat;
    slot->xlat_val   = xlat_val;
    slot->mem_exec   = &_mem_exec[phys >> MEM_GRANULARITY_BITS];
    slot->hash       = &codeblock_hash[BLOCK_HASH(phys, block->status)];
    slot->block_nr   = get_block_nr(block);
    slot->top_mask   = (block->flags & CODEBLOCK_STATIC_TOP) ? 7 : 0;
    slot->top        = (block->flags & CODEBLOCK_STATIC_TOP) ? block->TOP : 0;
    slot->two_page   = two_page;
    slot->page_mask  = block->page_mask;
    slot->dirty_mask = block->dirty_mask;
    slot->entry      = &block->data[BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET];
#    ifdef CODEGEN_BACKEND_HAS_LINK_JCACHE
    /*Beige: and for every other exit that comes to go there. The code lock is
      held, so no processor is in the link routine*/
    if (codegen_link_jcache_on)
        codegen_link_jcache[CODEGEN_LINK_JCACHE_HASH(cpu_state.pc)] = *slot;
#    endif
}
#else
const int codegen_has_block_link = 0;
#endif

/*Beige (Phase 4a): mem_xlat_gen wrapped (mem.c): no link key given out
  before can come back*/
void
codegen_link_xlat_wrap(void)
{
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_reset();
#endif
}

static void
block_free_list_add(codeblock_t *block)
{
#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        fatal("block_free_list_add: block=%p in dirty list\n", block);
#endif
    if (block_free_list)
        block->next = block_free_list;
    else
        block->next = 0;
    block_free_list = get_block_nr(block);
    block->flags    = CODEBLOCK_IN_FREE_LIST;
    block_versions_free_all(get_block_nr(block));
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
    link_slots_clear(block);
#endif
}

static void
block_dirty_list_add(codeblock_t *block)
{
#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        fatal("block_dirty_list_add: block=%p already in dirty list\n", block);
#endif
    if (block_dirty_list_head != BLOCK_INVALID) {
        codeblock_t *old_head = &codeblock[block_dirty_list_head];

        block->next           = block_dirty_list_head;
        block->prev           = BLOCK_INVALID;
        block_dirty_list_head = old_head->prev = get_block_nr(block);
    } else {
        /*List empty*/
        block->prev = block->next = BLOCK_INVALID;
        block_dirty_list_head = block_dirty_list_tail = get_block_nr(block);
    }
    block->flags |= CODEBLOCK_IN_DIRTY_LIST;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#endif
    dirty_list_size++;
    if (dirty_list_size > DIRTY_LIST_MAX_SIZE) {
        /*Evict oldest block to the free list*/
        codeblock_t *evict_block = &codeblock[block_dirty_list_tail];

#ifndef RELEASE_BUILD
        if (!(evict_block->flags & CODEBLOCK_IN_DIRTY_LIST))
            fatal("block_dirty_list_add: evict_block=%p %x %x not in dirty list\n", evict_block, evict_block->phys, evict_block->flags);
        if (!block_dirty_list_tail)
            fatal("block_dirty_list_add - !block_dirty_list_tail\n");
        if (evict_block->prev == BLOCK_INVALID)
            fatal("block_dirty_list_add - evict_block->prev == BLOCK_INVALID\n");
#endif

        block_dirty_list_tail             = evict_block->prev;
        codeblock[evict_block->prev].next = BLOCK_INVALID;

        dirty_list_size--;
        evict_block->flags &= ~CODEBLOCK_IN_DIRTY_LIST;
        delete_dirty_block(evict_block);
    }
}

static void
block_dirty_list_remove(codeblock_t *block)
{
    codeblock_t *prev_block = &codeblock[block->prev];
    codeblock_t *next_block = &codeblock[block->next];

#ifndef RELEASE_BUILD
    if (!(block->flags & CODEBLOCK_IN_DIRTY_LIST))
        fatal("block_dirty_list_remove: block=%p not in dirty list\n", block);
#endif

    /*Is block head of list*/
    if (block->prev == BLOCK_INVALID)
        block_dirty_list_head = block->next;
    else
        prev_block->next = block->next;

    /*Is block tail of list?*/
    if (block->next == BLOCK_INVALID)
        block_dirty_list_tail = block->prev;
    else
        next_block->prev = block->prev;

    dirty_list_size--;
#ifndef RELEASE_BUILD
    if (dirty_list_size < 0)
        fatal("remove - dirty_list_size < 0!\n");
#endif
    block->flags &= ~CODEBLOCK_IN_DIRTY_LIST;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#endif
}

int
codegen_purge_purgable_list(void)
{
    if (purgable_page_list_head) {
        page_t *page = &pages[purgable_page_list_head];

        if (page->code_present_mask & page->dirty_mask) {
            codegen_check_flush(page, page->dirty_mask, purgable_page_list_head << 12);

            if (block_free_list)
                return 1;
        }
    }
    return 0;
}

static codeblock_t *
block_free_list_get(void)
{
    codeblock_t *block = NULL;

    while (!block_free_list) {
        /*Free list is empty, check the dirty list*/
        if (block_dirty_list_tail) {
#ifndef RELEASE_BUILD
            if (dirty_list_size <= 0)
                fatal("get - dirty_list_size <= 0!\n");
#endif
            /*Reuse oldest block*/
            block = &codeblock[block_dirty_list_tail];

            block_dirty_list_tail = block->prev;
            if (block->prev == BLOCK_INVALID)
                block_dirty_list_head = BLOCK_INVALID;
            else
                codeblock[block->prev].next = BLOCK_INVALID;
            dirty_list_size--;
            block->flags &= ~CODEBLOCK_IN_DIRTY_LIST;
            delete_dirty_block(block);
            block_free_list = get_block_nr(block);
            break;
        }
        /*Free list is empty - free up a block*/
        if (!codegen_purge_purgable_list())
            codegen_delete_random_block(0);
    }

    block           = &codeblock[block_free_list];
    block_free_list = block->next;
    block->flags &= ~CODEBLOCK_IN_FREE_LIST;
    block->next = 0;
    return block;
}

extern int cpu_smp_count;   /* cpu_smp.c */
extern int cpu_smp_threads; /* cpu_smp.c */

/* Beige: BEIGE_JIT_STATS (codegen.h) */
int      codegen_jit_stats;
uint64_t codegen_jstat[JSTAT_NR];

void
codegen_jit_stats_after_block(void *link_slot)
{
    if (link_slot == NULL) {
        codegen_jstat[JSTAT_EXIT_NOLINK]++;
        return;
    }
#ifdef CODEGEN_BACKEND_HAS_LINK_MISS_REASON
    codegen_jstat[codegen_backend_link_miss_reason((const codegen_link_slot_t *) link_slot)]++;
#else
    codegen_jstat[JSTAT_MISS_OTHER]++;
#endif
}

static double
jstat_pct(uint64_t n, uint64_t of)
{
    return of ? (100.0 * (double) n / (double) of) : 0.0;
}

void
codegen_jit_stats_dump(int reset)
{
    static const char *const miss_names[JSTAT_MISS_LAST - JSTAT_MISS_FIRST + 1] = {
        "key", "empty slot", "target changed", "event", "NMI", "trap flag", "IRQ (PIC)", "IRQ (APIC)",
        "status/CW", "TSC moved", "no time used", "timer due", "slice end", "CR0", "translation",
        "not RAM", "dirty", "TOP", "second page", "other"
    };
    const uint64_t *s = codegen_jstat;
    uint64_t        misses = 0;
    uint64_t        runs;

    if (!codegen_jit_stats) {
        always_log("jitstats: dispatcher counts off (start with BEIGE_JIT_STATS=1)\n");
        return;
    }
    for (int i = JSTAT_MISS_FIRST; i <= JSTAT_MISS_LAST; i++)
        misses += s[i];
    runs = s[JSTAT_C_ENTRY] + s[JSTAT_LINK_HIT];
    always_log("jitstats: block runs %llu: %llu from C (%.1f%%), %llu linked (%.1f%%)\n", (unsigned long long) runs,
               (unsigned long long) s[JSTAT_C_ENTRY], jstat_pct(s[JSTAT_C_ENTRY], runs),
               (unsigned long long) s[JSTAT_LINK_HIT], jstat_pct(s[JSTAT_LINK_HIT], runs));
    always_log("jitstats: guest instructions per block entered from C %.2f, per compiled block %.2f\n",
               s[JSTAT_C_ENTRY] ? ((double) s[JSTAT_C_INS] / (double) s[JSTAT_C_ENTRY]) : 0.0,
               s[JSTAT_COMPILE] ? ((double) s[JSTAT_COMPILE_INS] / (double) s[JSTAT_COMPILE]) : 0.0);
    always_log("jitstats: returns to C %llu: no link %llu (%.1f%%), link misses %llu (%.1f%%)\n",
               (unsigned long long) (s[JSTAT_EXIT_NOLINK] + misses), (unsigned long long) s[JSTAT_EXIT_NOLINK],
               jstat_pct(s[JSTAT_EXIT_NOLINK], s[JSTAT_EXIT_NOLINK] + misses), (unsigned long long) misses,
               jstat_pct(misses, s[JSTAT_EXIT_NOLINK] + misses));
    for (int i = JSTAT_MISS_FIRST; i <= JSTAT_MISS_LAST; i++) {
        if (s[i])
            always_log("jitstats:   miss %-15s %12llu (%5.1f%%)\n", miss_names[i - JSTAT_MISS_FIRST],
                       (unsigned long long) s[i], jstat_pct(s[i], misses));
    }
    always_log("jitstats: lookups found in the page tree %llu; first visits (interpreted) %llu; "
               "from device memory %llu\n",
               (unsigned long long) s[JSTAT_LOOKUP_TREE], (unsigned long long) s[JSTAT_MARK],
               (unsigned long long) s[JSTAT_DEVICE_INT]);
    always_log("jitstats: compiles %llu; SMC recompiles %llu, cooldown runs %llu, check_flush %llu; "
               "code memory flushes %llu; resets %llu\n",
               (unsigned long long) s[JSTAT_COMPILE], (unsigned long long) s[JSTAT_SMC_RECOMPILE],
               (unsigned long long) s[JSTAT_SMC_COOLDOWN], (unsigned long long) s[JSTAT_CHECK_FLUSH],
               (unsigned long long) s[JSTAT_ALLOC_FLUSH], (unsigned long long) s[JSTAT_RESET]);
    always_log("jitstats: link patches %llu, already holding the target %llu (%.1f%%)\n",
               (unsigned long long) s[JSTAT_LINK_PATCH], (unsigned long long) s[JSTAT_LINK_PATCH_SAME],
               jstat_pct(s[JSTAT_LINK_PATCH_SAME], s[JSTAT_LINK_PATCH]));
#ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
    if (codegen_link_short == 2)
        always_log("jitstats: checks the links' short way would have missed: %llu (none expected)\n",
                   (unsigned long long) codegen_link_short_wrong);
#endif
    always_log("jitstats: Jcc/LOOP/JCXZ compiled %llu, exit made cold %llu (%.1f%%); cold regions compiled plain %llu\n",
               (unsigned long long) s[JSTAT_JCC], (unsigned long long) s[JSTAT_JCC_COLD],
               jstat_pct(s[JSTAT_JCC_COLD], s[JSTAT_JCC]), (unsigned long long) s[JSTAT_COLD_PLAIN]);
    always_log("jitstats: translation misses with no readlookup2 entry %llu; link patches refused: no entry %llu, stale %llu\n",
               (unsigned long long) s[JSTAT_XLAT_INV], (unsigned long long) s[JSTAT_LINK_PATCH_NOXLAT],
               (unsigned long long) s[JSTAT_LINK_PATCH_STALE]);
    always_log("jitstats: blocks went on through a taken Jcc %llu, through a JMP %llu\n",
               (unsigned long long) s[JSTAT_CONT_JCC], (unsigned long long) s[JSTAT_CONT_JMP]);
    if (reset)
        memset(codegen_jstat, 0, sizeof(codegen_jstat));
}

void
codegen_init(void)
{
    codegen_check_regs();
    codegen_allocator_init();
    /* Beige: the interpreted-instruction counts (codegen.c) */
    codegen_interp_stats = (getenv("BEIGE_JIT_INTERP_STATS") != NULL);
    /* Beige: the dispatcher's counts; before the link routine is built */
    codegen_jit_stats = (getenv("BEIGE_JIT_STATS") != NULL) && (atoi(getenv("BEIGE_JIT_STATS")) != 0);
    codegen_sse_tables_init(); /* Beige: codegen_ops_sse.c */
    /* Beige (Phase 2g): MMX shifts by register/m64 and the rest of 3DNow!,
       x86-64 only; BEIGE_MMXSHIFT_JIT=0 / BEIGE_3DNOW_JIT=0 leave them out */
    codegen_mmx_shift_tables_init();
    codegen_3dnow_tables_init();
#if defined __amd64__ || defined _M_X64 || defined __aarch64__ || defined _M_ARM64
    /* Beige: x87 arithmetic under RC other than nearest (codegen.c) */
    if (getenv("BEIGE_X87_RC_JIT") != NULL)
        codegen_x87_rc_jit = (atoi(getenv("BEIGE_X87_RC_JIT")) != 0);
#endif
#if defined __amd64__ || defined _M_X64
    /* Beige: which SSE instructions are compiled (codegen_ops_sse.c) */
    if (getenv("BEIGE_SSE_JIT") != NULL)
        codegen_sse_jit = (int) strtol(getenv("BEIGE_SSE_JIT"), NULL, 0);
    /* Beige: RCL/RCR by an immediate or CL, and CMOVcc (codegen.c) */
    if (getenv("BEIGE_RCX_JIT") != NULL)
        codegen_rcx_jit = (atoi(getenv("BEIGE_RCX_JIT")) != 0);
    if (getenv("BEIGE_CMOV_JIT") != NULL)
        codegen_cmov_jit = (atoi(getenv("BEIGE_CMOV_JIT")) != 0);
    /* Beige (Phase 3a): a conditional branch's exit as a cold region (codegen_ops_branch.c) */
    if (getenv("BEIGE_COLD_JCC") != NULL)
        codegen_cold_jcc = (atoi(getenv("BEIGE_COLD_JCC")) != 0);
    /* Beige (Phase 3b): no segment base added for a flat DS/ES/SS */
    if (getenv("BEIGE_FLAT_BASE_JIT") != NULL)
        codegen_flat_base_jit = (atoi(getenv("BEIGE_FLAT_BASE_JIT")) != 0);
#endif
    /* Beige: the most guest instructions in a block (codegen.c) */
    if (getenv("BEIGE_BLOCK_INS") != NULL) {
        codegen_block_max_ins = atoi(getenv("BEIGE_BLOCK_INS"));
        if (codegen_block_max_ins < 1)
            codegen_block_max_ins = 1;
        if (codegen_block_max_ins > MAX_INSTRUCTION_COUNT)
            codegen_block_max_ins = MAX_INSTRUCTION_COUNT;
    }
    /* Beige (Phase 4d): blocks go on through a forward Jcc or JMP on their page (codegen.c) */
    if (getenv("BEIGE_LONG_BLOCKS") != NULL)
        codegen_long_blocks = (atoi(getenv("BEIGE_LONG_BLOCKS")) != 0);
    /* Beige (Phase 1e): PREFETCH, FEMMS and the hint NOPs (codegen.c) */
    if (getenv("BEIGE_HINT_JIT") != NULL)
        codegen_hint_jit = (atoi(getenv("BEIGE_HINT_JIT")) != 0);
    /* Beige: DIV and IDIV (codegen_ops_misc.c) */
    if (getenv("BEIGE_DIV_JIT") != NULL)
        codegen_div_jit = (atoi(getenv("BEIGE_DIV_JIT")) != 0);
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /* Beige: with two processors too: the link routine tests the running
       processor's own IRR (cpu_lapic_irr_link_mask). An AP's
       turn starts its TSC from the machine's only if that is further on
       (exec386_dynarec_ap_turn()). */
    codegen_block_link = cpu_dyn_block_link && codegen_link_allowed();
    /* Beige (Phase 4a): a link keeps its target's translation (mem_xlat_gen) */
    if (getenv("BEIGE_LINK_XLAT_GEN") != NULL)
        codegen_link_xlat_gen = (atoi(getenv("BEIGE_LINK_XLAT_GEN")) != 0);
    /* Beige (4b): a set hit goes on in place, or trades as before */
#ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
    if (getenv("BEIGE_LINK_SHORT") != NULL)
        codegen_link_short = atoi(getenv("BEIGE_LINK_SHORT"));
#endif
    if (getenv("BEIGE_LINK_SET_TRADE") != NULL)
        codegen_link_set_trade = (atoi(getenv("BEIGE_LINK_SET_TRADE")) != 0);
#    ifdef CODEGEN_BACKEND_HAS_LINK_JCACHE
    if (getenv("BEIGE_LINK_JCACHE") != NULL)
        codegen_link_jcache_on = (atoi(getenv("BEIGE_LINK_JCACHE")) != 0);
#    endif
#    if defined __amd64__ || defined _M_X64
    /* Beige (x87 blocks): an x87 MXCSR run spans memory accesses and cold
       branches; FROUND_S casts first */
    if (getenv("BEIGE_X87_RUN_MEM") != NULL)
        codegen_x87_run_mem = (atoi(getenv("BEIGE_X87_RUN_MEM")) != 0);
    if (getenv("BEIGE_LAZY_FP") != NULL)
        codegen_lazy_fp_on = (atoi(getenv("BEIGE_LAZY_FP")) != 0);
    /* Beige (Phase 3c): R12 an allocatable host register */
    if (getenv("BEIGE_HOST_R12") != NULL)
        codegen_host_r12 = (atoi(getenv("BEIGE_HOST_R12")) != 0);
    if (getenv("BEIGE_FROUND_CAST") != NULL) {
        extern int codegen_fround_cast_first;

        codegen_fround_cast_first = (atoi(getenv("BEIGE_FROUND_CAST")) != 0);
    }
    /* Beige (Phase 3e): SSE loops: the XMM registers kept across a memory
       access and a fault check, and an SSE MXCSR run going on through them */
    if (getenv("BEIGE_LAZY_CHECK") != NULL)
        codegen_lazy_check_on = (atoi(getenv("BEIGE_LAZY_CHECK")) != 0);
    if (getenv("BEIGE_FLAGS_ALIAS") != NULL)
        codegen_flags_alias_on = (atoi(getenv("BEIGE_FLAGS_ALIAS")) != 0);
    if (getenv("BEIGE_LAZY_XMM") != NULL)
        codegen_lazy_xmm_on = (atoi(getenv("BEIGE_LAZY_XMM")) != 0);
    if (getenv("BEIGE_SSE_RUN_MEM") != NULL) {
        extern int codegen_sse_run_mem;

        codegen_sse_run_mem = (atoi(getenv("BEIGE_SSE_RUN_MEM")) != 0);
    }
#    endif
#endif

    codegen_backend_init();
    block_versions_init();
    block_free_list = 0;
    for (uint32_t c = 0; c < BLOCK_SIZE; c++)
        block_free_list_add(&codeblock[c]);
    block_dirty_list_head = block_dirty_list_tail = 0;
    dirty_list_size                               = 0;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_reset();
#endif
#ifdef DEBUG_EXTRA
    memset(instr_counts, 0, sizeof(instr_counts));
#endif
}

uint32_t codeblock_chain[1 << CODEBLOCK_CHAIN_BITS];

void
codegen_reset(void)
{
    CODEGEN_LOCK_ASSERT("codegen_reset");
    JSTAT(JSTAT_RESET);
    int c;

    for (c = 1; c < BLOCK_SIZE; c++) {
        codeblock_t *block = &codeblock[c];

        if (block->valid) {
            block->phys   = 0;
            block->phys_2 = 0;
            delete_block(block);
        }
    }

    memset(codeblock, 0, BLOCK_SIZE * sizeof(codeblock_t));
    memset(codeblock_hash, 0, HASH_SIZE * sizeof(uint32_t));
    memset(codeblock_chain, 0, sizeof(codeblock_chain));
    mem_reset_page_blocks();

    block_free_list = 0;
    for (c = 0; c < BLOCK_SIZE; c++) {
        codeblock[c].valid = 0;
        block_free_list_add(&codeblock[c]);
    }
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_reset();
    /* Beige: with two processors too: the link routine tests the running
       processor's own IRR (cpu_lapic_irr_link_mask). An AP's
       turn starts its TSC from the machine's only if that is further on
       (exec386_dynarec_ap_turn()). */
    codegen_block_link = cpu_dyn_block_link && codegen_link_allowed();
#endif
#ifdef CODEGEN_BACKEND_HAS_FX
    /* No block is left: the calls they make may change (cpu_fx.c). */
    codegen_backend_fx_update();
    codegen_backend_link_select();
#endif
}

void
dump_block(void)
{
#if 0
    codeblock_t *block = pages[0x119000 >> 12].block;

    pclog("dump_block:\n");
    while (block) {
        uint32_t start_pc = (block->pc & 0xffc) | (block->phys & ~0xfff);
        uint32_t end_pc = (block->endpc & 0xffc) | (block->phys & ~0xfff);

        pclog(" %p : %08x-%08x  %08x-%08x %p %p\n", (void *)block, start_pc, end_pc,  block->pc, block->endpc, (void *)block->prev, (void *)block->next);

        if (!block->pc)
            fatal("Dead PC=0\n");

        block = block->next;
    }

    pclog("dump_block done\n");*/
#endif
}

static void
add_to_block_list(codeblock_t *block)
{
    uint32_t block_prev_nr = pages[block->phys >> 12].block;
    uint32_t block_nr      = get_block_nr(block);

#ifndef RELEASE_BUILD
    if (!block->page_mask)
        fatal("add_to_block_list - mask = 0 %" PRIx64 " %" PRIx64 "\n", block->page_mask, block->page_mask2);
#endif

    if (block_prev_nr) {
        block->next                    = block_prev_nr;
        codeblock[block_prev_nr].prev  = block_nr;
        pages[block->phys >> 12].block = block_nr;
    } else {
        block->next                    = BLOCK_INVALID;
        pages[block->phys >> 12].block = block_nr;
    }
    block->flags |= CODEBLOCK_IN_PAGE_LIST;

    if (block->next) {
#ifndef RELEASE_BUILD
        if (!codeblock[block->next].valid)
            fatal("!block->next->valid %p %p %x %x\n", (void *) &codeblock[block->next], (void *) codeblock, block_current, block_pos);
#endif
    }

    if (block->page_mask2) {
        block->flags |= CODEBLOCK_HAS_PAGE2;

        block_prev_nr = pages[block->phys_2 >> 12].block_2;

        if (block_prev_nr) {
            block->next_2                      = block_prev_nr;
            codeblock[block_prev_nr].prev_2    = block_nr;
            pages[block->phys_2 >> 12].block_2 = block_nr;
        } else {
            block->next_2                      = BLOCK_INVALID;
            pages[block->phys_2 >> 12].block_2 = block_nr;
        }
    }
}

static void
remove_from_block_list(codeblock_t *block, UNUSED(uint32_t pc))
{
    /* Not page_mask: a recompile clears that while the block stays listed,
       and a block given up before its first instruction is marked would be
       freed still on the list, which then loops when it is listed again */
    if (!(block->flags & CODEBLOCK_IN_PAGE_LIST))
        return;
    block->flags &= ~CODEBLOCK_IN_PAGE_LIST;
#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        fatal("remove_from_block_list: in dirty list\n");
#endif
    if (block->prev) {
        codeblock[block->prev].next = block->next;
        if (block->next)
            codeblock[block->next].prev = block->prev;
    } else {
        pages[block->phys >> 12].block = block->next;
        if (block->next)
            codeblock[block->next].prev = BLOCK_INVALID;
        else
            mem_flush_write_page(block->phys, 0);
    }

    if (!(block->flags & CODEBLOCK_HAS_PAGE2)) {
#ifndef RELEASE_BUILD
        if (block->prev_2 || block->next_2)
            fatal("Invalid block_2 %x %p %08x\n", block->flags, block, block->phys);
#endif
        return;
    }
    block->flags &= ~CODEBLOCK_HAS_PAGE2;

    if (block->prev_2) {
        codeblock[block->prev_2].next_2 = block->next_2;
        if (block->next_2)
            codeblock[block->next_2].prev_2 = block->prev_2;
    } else {
        pages[block->phys_2 >> 12].block_2 = block->next_2;
        if (block->next_2)
            codeblock[block->next_2].prev_2 = BLOCK_INVALID;
        else
            mem_flush_write_page(block->phys_2, 0);
    }
}

/*Strike threshold, base cooldown length (in tsc counts), and cap on the
  exponential backoff applied per consecutive strike, for the SMC-thrash
  interpret fallback (see page_t).*/
#define SMC_THRASH_STRIKE_THRESHOLD 3
#define SMC_THRASH_BASE_COOLDOWN    4096
#define SMC_THRASH_MAX_STRIKES      8

static void
invalidate_block(codeblock_t *block)
{
    uint32_t old_pc = block->pc;

#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        fatal("invalidate_block: already in dirty list\n");
    if (!block->valid)
        fatal("Invalidating deleted block\n");
#endif
    /* A block that compiled, then got rewritten before it ran often enough
       from block->data to make up for compiling it, cost more than
       interpreting it would have: count it as a strike against the block.
       One that ran often enough paid for itself, so it clears the block's
       strikes instead. One that was only marked, never compiled, cost
       nothing extra and tells neither. */
    if (block->flags & CODEBLOCK_WAS_RECOMPILED) {
        if (block->runs_left) {
            if (block->smc_strikes < SMC_THRASH_MAX_STRIKES)
                block->smc_strikes++;
            if (block->smc_strikes >= SMC_THRASH_STRIKE_THRESHOLD)
                block->smc_cooldown_until = tsc + ((uint64_t) SMC_THRASH_BASE_COOLDOWN << (block->smc_strikes - SMC_THRASH_STRIKE_THRESHOLD));
        } else
            block->smc_strikes = 0;
    }
    remove_from_block_list(block, old_pc);
    block_dirty_list_add(block);
    if (block->head_mem_block) {
        uint32_t block_nr = get_block_nr(block);
        uint16_t cur      = block_version_cur[block_nr];

        if (cur && (block_versions[cur].head_mem_block == block->head_mem_block)) {
            /*Keep it, newest first, and no more than BLOCK_VERSION_PER_BLOCK*/
            uint16_t nr;
            int      c = 1;

            block_versions[cur].state    = BLOCK_VERSION_KEPT;
            block_versions[cur].next     = block_version_kept[block_nr];
            block_version_kept[block_nr] = cur;
            for (nr = cur; block_versions[nr].next; nr = block_versions[nr].next) {
                if (++c > BLOCK_VERSION_PER_BLOCK) {
                    uint16_t oldest          = block_versions[nr].next;
                    block_versions[nr].next  = 0;
                    block_versions[oldest].next = 0;
                    block_version_free(oldest);
                    break;
                }
            }
        } else {
            if (cur)
                block_version_free(cur);
            codegen_allocator_free_version(block->head_mem_block);
        }
        block_version_cur[block_nr] = 0;
        block->head_mem_block       = NULL;
        block_version_owner_sync(block_nr);
    }
    block->head_mem_block = NULL;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    link_slots_clear(block);
#endif
}

static void
delete_block(codeblock_t *block)
{
    uint32_t old_pc = block->pc;

    if (block == &codeblock[codeblock_hash[BLOCK_HASH(block->phys, block->status)]])
        codeblock_hash[BLOCK_HASH(block->phys, block->status)] = BLOCK_INVALID;

#ifndef RELEASE_BUILD
    if (!block->valid)
        fatal("Deleting deleted block\n");
#endif
    block->valid = 0;

    codeblock_tree_delete(block);
    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        block_dirty_list_remove(block);
    else
        remove_from_block_list(block, old_pc);
    if (block->head_mem_block)
        codegen_allocator_free(block->head_mem_block);
    block->head_mem_block = NULL;
    block_free_list_add(block);
}

static void
delete_dirty_block(codeblock_t *block)
{
    if (block == &codeblock[codeblock_hash[BLOCK_HASH(block->phys, block->status)]])
        codeblock_hash[BLOCK_HASH(block->phys, block->status)] = BLOCK_INVALID;

#ifndef RELEASE_BUILD
    if (!block->valid)
        fatal("Deleting deleted block\n");
#endif
    block->valid = 0;

    codeblock_tree_delete(block);
    block_free_list_add(block);
}

void
codegen_delete_block(codeblock_t *block)
{
    CODEGEN_LOCK_ASSERT("codegen_delete_block");
    if (block->valid)
        delete_block(block);
}

void
codegen_delete_random_block(int required_mem_block)
{
    static int evict_probe = 0;
    int block_nr = evict_probe & BLOCK_MASK;
    int steps    = 0;

    /* A second chance, as a clock: a block run since the sweep last came by
       is passed over once; one full turn clears them all, so the sweep
       ends. Evicting blindly threw out code about to run again. */
    while (1) {
        if (block_nr && block_nr != block_current) {
            codeblock_t *block = &codeblock[block_nr];

            if (block->valid && block->used) {
                block->used = 0;
                block_nr    = (block_nr + 1) & BLOCK_MASK;
                continue;
            }
            if (block->valid && (!required_mem_block || block->head_mem_block)) {
                evict_probe = (block_nr + 1) & BLOCK_MASK;
                delete_block(block);
                return;
            }
        }
        block_nr = (block_nr + 1) & BLOCK_MASK;
        /* Two turns take every second chance: a third finding nothing is
           a cache with no block it may give up. */
        if (++steps > (3 * BLOCK_SIZE))
            fatal("codegen_delete_random_block: no block can be evicted\n");
    }
}

/* Beige (MTTCG phase 4b): the dirty mark a block's dirty_mask points to (the
   page's coarse mask or one of its byte masks), as codegen_check_flush() took
   it */
static inline uint64_t
check_flush_snap(const page_t *page, const uint64_t *p, uint64_t dirty, const uint64_t *bsnap)
{
    if (p == &page->dirty_mask)
        return dirty;
    if (bsnap && (p >= page->byte_dirty_mask) && (p < (page->byte_dirty_mask + 64)))
        return bsnap[p - page->byte_dirty_mask];
    return *p;
}

/* Beige (MTTCG phase 4b): the page's dirty marks are taken (and cleared) at
   once with atomic exchanges before its blocks are looked at: another
   processor writing to the page meanwhile sets them again, for the next
   check. Clearing them after the walk, as before, lost a mark set between
   the walk and the clear, and with it the invalidation: the block went on
   running the old code. */
void
codegen_check_flush(page_t *page, UNUSED(uint64_t mask), UNUSED(uint32_t phys_addr))
{
    CODEGEN_LOCK_ASSERT("codegen_check_flush");
    JSTAT(JSTAT_CHECK_FLUSH);
    uint32_t       block_nr               = page->block;
    int            remove_from_evict_list = 0;
    const int      has_bytes              = (page->mem != page_ff) && (page->byte_dirty_mask != NULL);
    uint64_t       bsnap[64];
    /* Beige (Phase 1d): a plain load first, and the locked exchange only for a
       word with a mark in it. A mark set after the load is left for the next
       check, as one set after the exchange always was. */
    const uint64_t dirty = __atomic_load_n(&page->dirty_mask, __ATOMIC_ACQUIRE) ?
                               __atomic_exchange_n(&page->dirty_mask, 0, __ATOMIC_ACQ_REL) : 0;

    if (has_bytes) {
        for (uint8_t c = 0; c < 64; c++)
            bsnap[c] = __atomic_load_n(&page->byte_dirty_mask[c], __ATOMIC_ACQUIRE) ?
                           __atomic_exchange_n(&page->byte_dirty_mask[c], 0, __ATOMIC_ACQ_REL) : 0;
    }

    while (block_nr) {
        codeblock_t *block      = &codeblock[block_nr];
        uint32_t     next_block = block->next;

        if (check_flush_snap(page, block->dirty_mask, dirty, has_bytes ? bsnap : NULL) & block->page_mask) {
            invalidate_block(block);
        }
#ifndef RELEASE_BUILD
        if (block_nr == next_block)
            fatal("Broken 1\n");
#endif
        block_nr = next_block;
    }

    block_nr = page->block_2;

    while (block_nr) {
        codeblock_t *block      = &codeblock[block_nr];
        uint32_t     next_block = block->next_2;

        if (check_flush_snap(page, block->dirty_mask2, dirty, has_bytes ? bsnap : NULL) & block->page_mask2) {
            invalidate_block(block);
        }
#ifndef RELEASE_BUILD
        if (block_nr == next_block)
            fatal("Broken 2\n");
#endif
        block_nr = next_block;
    }

    if (page->code_present_mask & dirty)
        remove_from_evict_list = 1;
    page->code_present_mask &= ~dirty;

    /* A page with no RAM behind it has no byte masks of its own */
    for (uint8_t c = 0; (c < 64) && has_bytes; c++) {
        if (page->byte_code_present_mask[c] & bsnap[c])
            remove_from_evict_list = 0;
        page->byte_code_present_mask[c] &= ~bsnap[c];
    }
    if (remove_from_evict_list)
        page_remove_from_evict_list(page);
}

void
codegen_block_init(uint32_t phys_addr)
{
    CODEGEN_LOCK_ASSERT("codegen_block_init");
    codeblock_t *block;
    page_t      *page = &pages[phys_addr >> 12];

    codegen_blocks_made++;

    if (!page->block)
        mem_flush_write_page(phys_addr, cs + cpu_state.pc);
    block = block_free_list_get();
#ifndef RELEASE_BUILD
    if (!block)
        fatal("codegen_block_init: block_free_list_get() returned NULL\n");
#endif
    block_current = get_block_nr(block);

    block_num                 = BLOCK_HASH(phys_addr, cpu_cur_status);
    codeblock_hash[block_num] = block_current;

    block->valid             = 1;
    block->ins               = 0;
    block->smc_strikes        = 0;
    block->smc_cooldown_until = 0;
    block->pc                = cs + cpu_state.pc;
    block->_cs         = cs;
    block->phys        = phys_addr;
    block->dirty_mask  = &page->dirty_mask;
    block->dirty_mask2 = NULL;
    block->next = block->prev = BLOCK_INVALID;
    block->next_2 = block->prev_2 = BLOCK_INVALID;
    block->page_mask = block->page_mask2 = 0;
    block->flags                         = CODEBLOCK_STATIC_TOP;
    block->status                        = cpu_cur_status;
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#endif

    recomp_page = block->phys & ~0xfff;
    codeblock_tree_add(block);
}

static ir_data_t *ir_data;

ir_data_t *
codegen_get_ir_data(void)
{
    return ir_data;
}

void
codegen_block_start_recompile(codeblock_t *block)
{
    CODEGEN_LOCK_ASSERT("codegen_block_start_recompile");
    JSTAT(JSTAT_COMPILE);
    page_t *page = &pages[block->phys >> 12];

    if (!page->block)
        mem_flush_write_page(block->phys, cs + cpu_state.pc);

    block_num     = BLOCK_HASH(block->phys, block->status);
    block_current = get_block_nr(block); // block->pnt;

#ifndef RELEASE_BUILD
    if (block->pc != cs + cpu_state.pc || (block->flags & CODEBLOCK_WAS_RECOMPILED))
        fatal("Recompile to used block!\n");
#endif

    if (block_version_cur[block_current]) {
        block_version_free(block_version_cur[block_current]);
        block_version_cur[block_current] = 0;
    }
    /*Only blocks whose second chunk is in the same page get versions: writes
      to the next page during the compile are not tracked (recomp_page covers
      this page only), and a mapping change there can drop page_mask2.*/
    block_version_start_ok = 0;
    if ((block->flags & CODEBLOCK_BYTE_MASK) && (block->flags & CODEBLOCK_NO_IMMEDIATES) && ((block->pc & 0xfff) < 0xfc0)) {
        block_version_start_exec   = block_version_read_chunk(block->phys, block_version_start_code);
        block_version_start_phys_2 = block->phys + 0x40;
        block_version_start_exec_2 = block_version_read_chunk(block_version_start_phys_2, &block_version_start_code[64]);
        block_version_start_cs     = CS;
        block_version_start_ok     = (block_version_start_exec != NULL);
    }
    if (block->head_mem_block) {
        codegen_allocator_free(block->head_mem_block);
        block->head_mem_block = NULL;
    }
    block->head_mem_block = codegen_allocator_allocate(NULL, block_current);
    block->data           = codeblock_allocator_get_ptr(block->head_mem_block);

    /* The NOTFLAT bits stay as the block was marked: a visit with a segment
       flat may compile a block marked with it not flat, and narrowing the
       bits would leave every later non-flat visit a new block. */
    block->status = (cpu_cur_status & ~CPU_STATUS_MASK) | (block->status & CPU_STATUS_MASK);
    block->used   = 1; /* new: not the next thing the eviction sweep takes */
    block->runs_left = SMC_THRASH_RUN_MASK; /* not yet run from block->data */

    block->page_mask = block->page_mask2 = 0;
    block->ins                           = 0;

    cpu_block_end = 0;

    codegen_block_cycles = 0;
    codegen_timing_block_start();
    codegen_continue_kind = 0; /*Beige (Phase 4d)*/

    recomp_page = block->phys & ~0xfff;

    codegen_flags_changed = 0;
    codegen_flags_known_reset();
    codegen_fpu_entered   = 0;
    codegen_fpu_es_check  = 0;
    codegen_mmx_entered   = 0;
    codegen_sse_entered   = 0;
    codegen_sse_class_dirty = 1;
    codegen_in_place_end  = 0;
    codegen_fpu_class_dirty = 0;
    codegen_fp_rc           = 0; /* Beige: codegen_fpu_rc_nearest() */

    codegen_fpu_loaded_iq[0] = codegen_fpu_loaded_iq[1] = codegen_fpu_loaded_iq[2] = codegen_fpu_loaded_iq[3] = codegen_fpu_loaded_iq[4] = codegen_fpu_loaded_iq[5] = codegen_fpu_loaded_iq[6] = codegen_fpu_loaded_iq[7] = 0;

    cpu_state.seg_ds.checked = cpu_state.seg_es.checked = cpu_state.seg_fs.checked = cpu_state.seg_gs.checked = (cr0 & 1) ? 0 : 1;

    block->TOP = cpu_state.TOP & 7;
    block->flags |= CODEBLOCK_WAS_RECOMPILED;
    codegen_page2_walked     = 0;
    codegen_fetch_walk_off   = 0;
    codegen_fetch_walk_defer = 0;

    codegen_flat_ds = !(block->status & CPU_STATUS_NOTFLATDS);
    codegen_flat_ss = !(block->status & CPU_STATUS_NOTFLATSS);
    codegen_flat_es = !(block->status & CPU_STATUS_NOTFLATES);
    codegen_wide_ds = ((block->status & CPU_STATUS_NOTWIDEDS) ? 0 : CODEGEN_WIDE) | ((block->status & CPU_STATUS_NOTWIDE0DS) ? 0 : CODEGEN_WIDE0);
    codegen_wide_ss = ((block->status & CPU_STATUS_NOTWIDESS) ? 0 : CODEGEN_WIDE) | ((block->status & CPU_STATUS_NOTWIDE0SS) ? 0 : CODEGEN_WIDE0);
    codegen_v86_64k = (block->status & CPU_STATUS_V86) && !(block->status & CPU_STATUS_NOT64K);

    if (block->flags & CODEBLOCK_BYTE_MASK) {
        block->dirty_mask  = &page->byte_dirty_mask[(block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK];
        block->dirty_mask2 = NULL;
    }
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
    link_slots_clear(block);
#endif

    ir_data        = codegen_ir_init();
    ir_data->block = block;
#if defined __amd64__ || defined _M_X64
    codegen_reg_no_r12 = !!(block->flags & CODEBLOCK_NO_IMMEDIATES); /*Beige (3c): R12 holds the RAM base*/
#endif
    codegen_reg_reset();
    codegen_accumulate_reset();
    codegen_generate_reset();
}

void
codegen_block_remove(void)
{
    codeblock_t *block = &codeblock[block_current];

    delete_block(block);

    recomp_page = -1;
}

void
codegen_block_generate_end_mask_recompile(void)
{
    codeblock_t *block = &codeblock[block_current];
    page_t      *p;

    p = &pages[block->phys >> 12];
    if (block->flags & CODEBLOCK_BYTE_MASK) {
        int offset = (block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;

        p->byte_code_present_mask[offset] |= block->page_mask;
    } else
        p->code_present_mask |= block->page_mask;

    if ((*(block->dirty_mask) & block->page_mask) && !page_in_evict_list(p))
        page_add_to_evict_list(p);

    block->phys_2 = -1;
    block->next_2 = block->prev_2 = BLOCK_INVALID;
    if (block->page_mask2) {
        /*The second chunk or page is the one the lookup checks
          (386_dynarec.c): the next 64 bytes of a byte-mask block, else the
          next page. Not codegen_endpc, which guesses where the last
          instruction ends from where it starts: one of 11 bytes or more
          marks bytes past the guess, in a chunk or page it doesn't name.*/
        uint32_t pc_2 = block->pc + ((block->flags & CODEBLOCK_BYTE_MASK) ? 0x40 : 0x400);

        block->phys_2 = get_phys_noabrt(pc_2);
        if (block->phys_2 != -1) {
            page_t *page_2 = &pages[block->phys_2 >> 12];

            if (block->flags & CODEBLOCK_BYTE_MASK) {
                int offset = (block->phys_2 >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK;

                page_2->byte_code_present_mask[offset] |= block->page_mask2;
                block->dirty_mask2 = &page_2->byte_dirty_mask[offset];
            } else {
                page_2->code_present_mask |= block->page_mask2;
                block->dirty_mask2 = &page_2->dirty_mask;
            }
            if (((*block->dirty_mask2) & block->page_mask2) && !page_in_evict_list(page_2))
                page_add_to_evict_list(page_2);

            if (!pages[block->phys_2 >> 12].block_2)
                mem_flush_write_page(block->phys_2, pc_2);

#ifndef RELEASE_BUILD
            if (!block->page_mask2)
                fatal("!page_mask2\n");
            if (block->next_2) {
                if (!codeblock[block->next_2].valid)
                    fatal("!block->next_2->valid %p\n", (void *) &codeblock[block->next_2]);
            }
#endif
        } else {
            /*Second page not present. page_mask2 is most likely set only because
              the recompiler didn't know how long the last instruction was, so
              clear it*/
            block->page_mask2 = 0;
        }
    }

    recomp_page = -1;
}

void
codegen_block_generate_end_mask_mark(void)
{
    codeblock_t *block = &codeblock[block_current];
    uint32_t     start_pc;
    uint32_t     end_pc;
    page_t      *p;

#ifndef RELEASE_BUILD
    if (block->flags & CODEBLOCK_BYTE_MASK)
        fatal("codegen_block_generate_end_mask2() - BYTE_MASK\n");
#endif

    block->page_mask = 0;
    start_pc         = (block->pc & 0xfff) & ~63;
    if ((block->pc ^ codegen_endpc) & ~0xfff)
        end_pc = 0xfff & ~63;
    else
        end_pc = (codegen_endpc & 0xfff) & ~63;
    if (end_pc < start_pc)
        end_pc = 0xfff;
    start_pc >>= PAGE_MASK_SHIFT;
    end_pc >>= PAGE_MASK_SHIFT;

    for (; start_pc <= end_pc; start_pc++) {
        block->page_mask |= ((uint64_t) 1 << start_pc);
    }

    p = &pages[block->phys >> 12];
    p->code_present_mask |= block->page_mask;
    if ((p->dirty_mask & block->page_mask) && !page_in_evict_list(p))
        page_add_to_evict_list(p);

    block->phys_2     = -1;
    block->page_mask2 = 0;
    block->next_2 = block->prev_2 = BLOCK_INVALID;
    if ((block->pc ^ codegen_endpc) & ~0xfff) {
        block->phys_2 = get_phys_noabrt(codegen_endpc);
        if (block->phys_2 != -1) {
            page_t *page_2 = &pages[block->phys_2 >> 12];

            start_pc = 0;
            end_pc   = (codegen_endpc & 0xfff) >> PAGE_MASK_SHIFT;
            for (; start_pc <= end_pc; start_pc++)
                block->page_mask2 |= ((uint64_t) 1 << start_pc);

            page_2->code_present_mask |= block->page_mask2;
            if ((page_2->dirty_mask & block->page_mask2) && !page_in_evict_list(page_2))
                page_add_to_evict_list(page_2);

            if (!pages[block->phys_2 >> 12].block_2)
                mem_flush_write_page(block->phys_2, codegen_endpc);

#ifndef RELEASE_BUILD
            if (!block->page_mask2)
                fatal("!page_mask2\n");
            if (block->next_2) {
                if (!codeblock[block->next_2].valid)
                    fatal("!block->next_2->valid %p\n", (void *) &codeblock[block->next_2]);
            }
#endif
            block->dirty_mask2 = &page_2->dirty_mask;
        } else {
            /*Second page not present. page_mask2 is most likely set only because
              the recompiler didn't know how long the last instruction was, so
              clear it*/
            block->page_mask2 = 0;
        }
    }

    recomp_page = -1;
}

void
codegen_block_end(void)
{
    codeblock_t *block = &codeblock[block_current];

    codegen_block_generate_end_mask_mark();
    add_to_block_list(block);
}

void
codegen_block_end_recompile(codeblock_t *block)
{
    uint64_t page_mask2_compiled = block->page_mask2;
    int      drain_from;

    JSTAT_ADD(JSTAT_COMPILE_INS, block->ins);

    codegen_accumulate_record(ACC_END, 0, 0, 0, 0, 0);
    drain_from = codegen_block_cycles;
    codegen_timing_block_end();
    codegen_exit_end_charge_apply(ir_data, codegen_block_cycles - drain_from);
    codegen_accumulate_timing(ir_data);

    if (block->flags & CODEBLOCK_IN_DIRTY_LIST)
        block_dirty_list_remove(block);
    else
        remove_from_block_list(block, block->pc);
    block->next = block->prev = BLOCK_INVALID;
    block->next_2 = block->prev_2 = BLOCK_INVALID;
    codegen_block_generate_end_mask_recompile();
    add_to_block_list(block);

    if (!(block->flags & CODEBLOCK_HAS_FPU))
        block->flags &= ~CODEBLOCK_STATIC_TOP;

    /*The unrolled branch falls through when taken. Only its not-taken
      exit owes the drain and the branch credit.*/
    if (!codegen_ir_unrolling())
        codegen_accumulate_flush(ir_data);
    codegen_ir_compile(ir_data, block);
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_link_block_changed(block);
#endif

    /*Record what this version was compiled from, so it can be kept when the
      guest rewrites the block: the bytes and mappings as at the start of the
      compile, if they are the same now and none of its code bytes is dirty
      (the block may have rewritten them as it ran here).*/
    if (block_version_start_ok && (block->page_mask2 == page_mask2_compiled) &&
        (block->flags & CODEBLOCK_BYTE_MASK) && (block->flags & CODEBLOCK_NO_IMMEDIATES) &&
        !(*block->dirty_mask & block->page_mask) &&
        !(block->page_mask2 && (*block->dirty_mask2 & block->page_mask2))) {
        uint16_t nr = block_version_alloc();

        if (nr) {
            block_version_t *v = &block_versions[nr];

            v->exec   = block_version_start_exec;
            v->exec_2 = block->page_mask2 ? block_version_start_exec_2 : NULL;
            memcpy(v->code, block_version_start_code, sizeof(v->code));
            if (block_version_chunk_matches(block->phys, v->exec, block->page_mask, v->code) &&
                (!block->page_mask2 ||
                 ((block->phys_2 == block_version_start_phys_2) &&
                  block_version_chunk_matches(block->phys_2, v->exec_2, block->page_mask2, &v->code[64])))) {
                v->cs_sel                             = block_version_start_cs;
                v->head_mem_block                     = block->head_mem_block;
                v->page_mask                          = block->page_mask;
                v->page_mask2                         = block->page_mask2;
                v->phys_2                             = block->phys_2;
                v->owner                              = get_block_nr(block);
                v->status                             = block->status;
                v->flags                              = block->flags & (CODEBLOCK_HAS_FPU | CODEBLOCK_STATIC_TOP);
                v->TOP                                = block->TOP;
                v->state                              = BLOCK_VERSION_CURRENT;
                block_version_cur[get_block_nr(block)] = nr;
            } else
                block_version_free(nr);
        }
    }
}

/*Put back a kept version of a block in the dirty list whose code bytes are in
  guest memory again. Returns 1 if the block now holds compiled code.*/
int
codegen_block_restore_version(codeblock_t *block)
{
    uint32_t  block_nr = get_block_nr(block);
    uint16_t *link     = &block_version_kept[block_nr];
    page_t   *page     = &pages[block->phys >> 12];

    while (*link) {
        uint16_t         nr = *link;
        block_version_t *v  = &block_versions[nr];

        if ((v->cs_sel != CS) || ((v->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) ||
            ((v->status & cpu_cur_status & CPU_STATUS_MASK) != (cpu_cur_status & CPU_STATUS_MASK)) ||
            ((v->flags & CODEBLOCK_STATIC_TOP) && (v->TOP != (cpu_state.TOP & 7))) ||
            !block_version_chunk_matches(block->phys, v->exec, v->page_mask, v->code)) {
            link = &v->next;
            continue;
        }
        if (v->page_mask2 && ((v->phys_2 != (block->phys + 0x40)) ||
                              !block_version_chunk_matches(v->phys_2, v->exec_2, v->page_mask2, &v->code[64]))) {
            link = &v->next;
            continue;
        }

        /*Match: it becomes the block's current code, as a compile would*/
        *link                       = v->next;
        v->next                     = 0;
        v->state                    = BLOCK_VERSION_CURRENT;
        block_version_cur[block_nr] = nr;

        if (!page->block)
            mem_flush_write_page(block->phys, cs + cpu_state.pc);
        block_current = block_nr;
        block_dirty_list_remove(block);
        block->next = block->prev = BLOCK_INVALID;
        block->next_2 = block->prev_2 = BLOCK_INVALID;

        block->head_mem_block = v->head_mem_block;
        block->data           = codeblock_allocator_get_ptr(v->head_mem_block);
        block->page_mask      = v->page_mask;
        block->page_mask2     = v->page_mask2;
        block->status         = v->status;
        block->TOP            = v->TOP;
        block->dirty_mask     = &page->byte_dirty_mask[(block->phys >> PAGE_BYTE_MASK_SHIFT) & PAGE_BYTE_MASK_OFFSET_MASK];
        block->dirty_mask2    = NULL;
        block->flags          = (block->flags & ~(CODEBLOCK_HAS_FPU | CODEBLOCK_STATIC_TOP)) | v->flags | CODEBLOCK_WAS_RECOMPILED;
        /* Restoring a kept version is cheap (a few memcmp calls), unlike a
           real recompile: do not let it count as an SMC-thrash strike if
           it gets invalidated again before being run often from block->data. */
        block->runs_left      = 0;
        codegen_block_generate_end_mask_recompile();
        add_to_block_list(block);
        block_version_owner_sync(block_nr);
#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        codegen_link_block_changed(block);
#endif
        return 1;
    }
    return 0;
}

/*Called in the compile pass after an instruction at linear addr is compiled
  and before it runs. The bytes the compiler read must be the start snapshot,
  fetched through the memory it was taken from; else the version is not
  recorded. A write that leaves no dirty bits and is undone before the end of
  the compile is only seen here.*/
void
codegen_block_version_check_ins(uint32_t addr)
{
    const codeblock_t *block = &codeblock[block_current];
    const uint8_t     *fetch;
    uint32_t           offset;
    uint32_t           end;

    if (!block_version_start_ok)
        return;

    offset = addr - (block->pc & ~0x3f);
    if (((addr >> 12) != pccache) || (offset >= 128)) {
        block_version_start_ok = 0;
        return;
    }
    fetch = (const uint8_t *) ((((uintptr_t) &pccache2[addr]) & 0x00000000ffffffffULL) | (((uintptr_t) &pccache2[0]) & 0xffffffff00000000ULL));
    if (fetch != &block_version_start_exec[((block->phys & MEM_GRANULARITY_MASK) & ~0x3f) + offset]) {
        block_version_start_ok = 0;
        return;
    }
    /*To the end of the snapshot: the decoders take any number of prefixes,
      so an instruction is not bounded at 15 bytes here*/
    if (memcmp(fetch, &block_version_start_code[offset], 128 - offset)) {
        block_version_start_ok = 0;
        return;
    }
    /*And it must end inside the snapshot: after its prefixes come at most 0F,
      a second opcode byte, ModR/M, SIB, disp32 and imm32*/
    for (end = offset; end < 128; end++) {
        switch (block_version_start_code[end]) {
            case 0x26: case 0x2e: case 0x36: case 0x3e: case 0x64: case 0x65:
            case 0x66: case 0x67: case 0xf0: case 0xf2: case 0xf3:
                continue;
            default:
                break;
        }
        break;
    }
    if ((end + 12) > 128)
        block_version_start_ok = 0;
}

void
codegen_flush(void)
{
    /*A TLB flush ends get_phys()'s cached translation, as it ends the fetch
      cache: the next block lookup translates again, and its walk sets the
      Accessed bits the fetch would. A real entry is page aligned, so this
      tag never hits, there or in the link routines' compare.*/
    get_phys_phys = 0xffffffff;
}

int      codegen_page2_walked;
int      codegen_fetch_walk_off;
int      codegen_fetch_walk_defer;
uint32_t codegen_fetch_walk_deferred;

/*Compiled code fetches nothing: the walk of the second page the
  interpreter's fetch would make at this point, every time the block gets
  here. A full barrier, so it is safe inside a handler (the temporaries are
  written back), and its exit takes the #PF from this instruction's oldpc.
  The cycles it may leave with are stamped on it (uop_alloc)*/
void
codegen_fetch_walk(uint32_t addr)
{
    ir_data_t *ir = codegen_get_ir_data();

    codegen_page2_walked = 1;
    /*A displacement whose walk is made later (codegen_skip, codegen.c's
      codegen_generate_ea), linear 0 as any other address*/
    if (codegen_fetch_walk_defer) {
        codegen_fetch_walk_deferred = addr | 1;
        return;
    }
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_CALL_INSTRUCTION_FUNC(ir, dynarec_fetch_walk, addr);
}

void
codegen_mark_code_present_multibyte(codeblock_t *block, uint32_t start_pc, int len)
{
    if (len) {
        uint32_t end_pc = start_pc + (len - 1);

        if (block->flags & CODEBLOCK_BYTE_MASK) {
            uint32_t start_pc_masked = start_pc & PAGE_MASK_MASK;
            uint32_t end_pc_masked   = end_pc & PAGE_MASK_MASK;

            if ((start_pc ^ block->pc) & ~0x3f) /*Starts in second page*/
            {
                for (; start_pc_masked <= end_pc_masked; start_pc_masked++)
                    block->page_mask2 |= ((uint64_t) 1 << start_pc_masked);
            } else if (((start_pc + (len - 1)) ^ block->pc) & ~0x3f) /*Crosses both pages*/
            {
                for (; start_pc_masked <= 63; start_pc_masked++)
                    block->page_mask |= ((uint64_t) 1 << start_pc_masked);
                for (start_pc_masked = 0; start_pc_masked <= end_pc_masked; start_pc_masked++)
                    block->page_mask2 |= ((uint64_t) 1 << start_pc_masked);
            } else /*First page only*/
            {
                for (; start_pc_masked <= end_pc_masked; start_pc_masked++)
                    block->page_mask |= ((uint64_t) 1 << start_pc_masked);
            }
        } else {
            uint32_t start_pc_shifted = start_pc >> PAGE_MASK_SHIFT;
            uint32_t end_pc_shifted   = end_pc >> PAGE_MASK_SHIFT;
            start_pc_shifted &= PAGE_MASK_MASK;
            end_pc_shifted &= PAGE_MASK_MASK;

            if ((start_pc ^ block->pc) & ~0xfff) /*Starts in second page*/
            {
                for (; start_pc_shifted <= end_pc_shifted; start_pc_shifted++)
                    block->page_mask2 |= ((uint64_t) 1 << start_pc_shifted);
            } else if (((start_pc + (len - 1)) ^ block->pc) & ~0xfff) /*Crosses both pages*/
            {
                for (; start_pc_shifted <= 63; start_pc_shifted++)
                    block->page_mask |= ((uint64_t) 1 << start_pc_shifted);
                for (start_pc_shifted = 0; start_pc_shifted <= end_pc_shifted; start_pc_shifted++)
                    block->page_mask2 |= ((uint64_t) 1 << start_pc_shifted);
            } else /*First page only*/
            {
                for (; start_pc_shifted <= end_pc_shifted; start_pc_shifted++)
                    block->page_mask |= ((uint64_t) 1 << start_pc_shifted);
            }
        }
    }
}

/* Beige: BEIGE_PROFILE's samples in generated code, by the guest block they
   ran (cpu_profile.c). The profiler's thread calls codegen_profile_sample()
   with the emulation thread suspended, and the block a sample lands in is
   counted under its identity at that moment (physical address, linear pc,
   CS base, status), so a block recompiled or reused later keeps its own
   count. Block 0 is the shared routines (link, exits, memory slow paths).
   codegen_profile_write() adds them to the profile file as "#B" lines, the
   hottest with their guest bytes and host code (tools/jit-block-report.py). */
#define PROF_BLOCKS (1u << 16)

typedef struct prof_block_t {
    uint64_t key;    /* phys << 32 | pc; 0 = empty, 1 = shared routines */
    uint32_t cs_base;
    uint16_t cpu_status;
    uint32_t block_nr; /* the block's number at its last sample */
    uint32_t samples;
} prof_block_t;

static prof_block_t *prof_blocks;
static uint64_t      prof_blocks_lost;
static uint8_t      *prof_rout_chunk[64];
static int           prof_rout_chunks;
static struct {
    const char *name;
    const void *addr;
} prof_rout[64];
static int           prof_routs;
static volatile int  prof_blocks_reset;

/* The shared routines' chunks and entry points, as the backend builds them */
void
codegen_profile_routines(struct mem_block_t *head)
{
    prof_rout_chunks = codegen_allocator_chain(head, prof_rout_chunk, 64);
}

void
codegen_profile_routine(const char *name, const void *addr)
{
    if (addr && (prof_routs < 64)) {
        prof_rout[prof_routs].name = name;
        prof_rout[prof_routs].addr = addr;
        prof_routs++;
    }
}

/* cpu_profile_reset(), on the profiler's thread */
void
codegen_profile_reset(void)
{
    if (prof_blocks)
        memset(prof_blocks, 0, PROF_BLOCKS * sizeof(prof_block_t));
    prof_blocks_lost = 0;
}

int
codegen_profile_sample(uint64_t rip)
{
    const int          nr = codegen_allocator_owner_of((uintptr_t) rip);
    const codeblock_t *b;
    uint64_t           key;
    uint32_t           h;

    if (nr < 0)
        return 0;
    if (!prof_blocks) {
        prof_blocks = calloc(PROF_BLOCKS, sizeof(prof_block_t));
        if (!prof_blocks)
            return 1;
    }
    b   = &codeblock[nr];
    key = (nr == 0) ? 1 : (((uint64_t) b->phys << 32) | b->pc);
    if (key == 0)
        key = 2;
    h = (uint32_t) (((key ^ b->_cs ^ ((uint64_t) b->status << 48)) * 0x9e3779b97f4a7c15ULL) >> 48) & (PROF_BLOCKS - 1);
    for (uint32_t n = 0; n < 256; n++) {
        prof_block_t *p = &prof_blocks[(h + n) & (PROF_BLOCKS - 1)];

        if (!p->key) {
            p->key    = key;
            p->cs_base     = b->_cs;
            p->cpu_status = b->status;
        } else if ((p->key != key) || (p->cs_base != b->_cs) || (p->cpu_status != b->status))
            continue;
        p->block_nr = nr;
        p->samples++;
        return 1;
    }
    prof_blocks_lost++;
    return 1;
}

static int
prof_block_cmp(const void *a, const void *b)
{
    const uint32_t ca = ((const prof_block_t *) a)->samples;
    const uint32_t cb = ((const prof_block_t *) b)->samples;

    return (ca < cb) - (ca > cb);
}

void
codegen_profile_write(FILE *f)
{
    if (!prof_blocks)
        return;
    qsort(prof_blocks, PROF_BLOCKS, sizeof(prof_block_t), prof_block_cmp);
    fprintf(f, "#L blocks lost %llu\n", (unsigned long long) prof_blocks_lost);
    for (int c = 0; c < prof_routs; c++)
        fprintf(f, "#R %s %016llx\n", prof_rout[c].name, (unsigned long long) (uintptr_t) prof_rout[c].addr);
    for (uint32_t i = 0; (i < PROF_BLOCKS) && prof_blocks[i].key; i++) {
        const prof_block_t *p   = &prof_blocks[i];
        const codeblock_t  *b   = &codeblock[p->block_nr];
        const uint32_t      phys = (uint32_t) (p->key >> 32);
        const uint32_t      pc   = (uint32_t) p->key;
        /* still the same block: its code and its guest bytes can be shown */
        const int           same = (p->key > 2) && b->valid && (b->phys == phys) && (b->pc == pc) && (b->_cs == p->cs_base) &&
                                   (b->status == p->cpu_status) && (b->flags & CODEBLOCK_WAS_RECOMPILED);

        fprintf(f, "#B %u %u %08x %08x %08x %04x %u %d", p->samples, p->block_nr, phys, pc, p->cs_base, p->cpu_status, same ? b->ins : 0,
                (p->key == 1) ? -1 : same);
        if ((i < 60) && (same || (p->key == 1))) {
            uint8_t  *chunk[64];
            const int n = (p->key == 1) ? prof_rout_chunks : codegen_allocator_chain(b->head_mem_block, chunk, 16);

            if (p->key == 1)
                memcpy(chunk, prof_rout_chunk, sizeof(chunk));

            fprintf(f, " C");
            for (int c = 0; c < n; c++)
                fprintf(f, "%s%016llx", c ? "," : " ", (unsigned long long) (uintptr_t) chunk[c]);
            if (same && mem_addr_is_ram(phys) && ((uint64_t) phys + 192 <= (uint64_t) mem_size * 1024)) {
                fprintf(f, " G ");
                for (int c = 0; c < 192; c++)
                    fprintf(f, "%02x", ram[phys + c]);
            }
            for (int c = 0; c < n; c++) {
                fprintf(f, " H%d ", c);
                for (int k = 0; k < MEM_BLOCK_BYTES; k++)
                    fprintf(f, "%02x", chunk[c][k]);
            }
        }
        fprintf(f, "\n");
    }
}
