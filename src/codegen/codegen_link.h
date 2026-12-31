#ifndef _CODEGEN_LINK_H_
#define _CODEGEN_LINK_H_

#ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK

/*Block linking. A block that ends normally branches to a shared routine
  with the exit's own slot in the return register (x0 on arm64, RAX on
  x86-64). If cpu_state.pc and the CS base match the slot, the routine repeats, inline,
  every check exec386_dynarec() and exec386_dynarec_dyn() would make between
  this block and the next one, and if they all pass it does their stores and
  jumps to the next block's link entry, skipping its register saves.
  Anything else returns to C as before, still returning the slots
  (codegen_exit_rout returns NULL).

  A slot never needs cutting to stay correct: it is checked on every use,
  and link_gen changes whenever the target block is freed, recompiled or has
  any field below changed.*/

/*Three per block, one each for its end and two mid-block exits; a fourth
  exit shares the first.*/
#define CODEGEN_LINK_SLOTS 3

typedef struct codegen_link_slot_t {
    uint32_t     exit_pc;     /*cpu_state.pc at the exit*/
    uint32_t     exit_cs;     /*CS base at the exit*/
    uint8_t     *entry;       /*Link entry of the target; NULL = empty slot*/
    codeblock_t *block;       /*Target block*/
    uint32_t     gen;         /*block->link_gen when the slot was filled*/
    uint16_t     status;      /*cpu_cur_status, with FPU_PC24 set and FPU_RC_NZ clear:
                                npxc says what they are*/
    uint16_t     npxc;        /*cpu_state.npxc & 0x0f00*/
    uint32_t     cr0_bits;    /*cr0 & 0xc0000000 (CD can only be clear here)*/
    uint32_t     virt;        /*exit_cs + exit_pc*/
    uint32_t     phys_page;   /*get_phys(virt) & ~0xfff*/
    /*Beige (Phase 4a): with paging on, the translation (phys_page) holds
      while mem_xlat_gen has not moved, whatever readlookup2 holds now: the
      slot keeps mem_xlat_gen as it was, with bit 31 set if it was filled
      outside ring 3, where the entry it came from had no user check, so it
      is not taken from ring 3 (codegen_link_xlat_key())*/
    union {
        uint32_t rammask;     /*rammask, compared when paging is off*/
        uint32_t xlat_gen;    /*the key, compared when paging is on*/
    };
    uintptr_t    xlat;        /*(virt >> 12) * 8, the entry's offset in readlookup2, compared when paging is on*/
    uintptr_t    xlat_val;    /*readlookup2[virt >> 12], never (int)-1*/
    uint8_t    **mem_exec;    /*&_mem_exec[phys >> MEM_GRANULARITY_BITS]*/
    uint32_t    *hash;        /*&codeblock_hash[BLOCK_HASH(phys, status)]*/
#if defined(__aarch64__) || defined(_M_ARM64)
    /*Fits 16 bits there (BLOCK_SIZE 0x10000); the arm64 routine loads it with
      the three fields after it as one word*/
    uint16_t     block_nr;    /*get_block_nr(block)*/
#else
    uint32_t     block_nr;    /*get_block_nr(block)*/
#endif
    uint8_t      top_mask;    /*7 if the block has a static TOP, otherwise 0*/
    uint8_t      top;         /*block->TOP if top_mask is 7, otherwise 0*/
    uint8_t      two_page;    /*1 if block->page_mask2 is set; Beige (Phase 4a, x86-64): 3 if the
                                second page's translation was block->phys_2 when the slot was
                                filled, so it holds with the first's (xlat_gen)*/
#if defined(CODEGEN_BACKEND_HAS_LINK_SETS) && (defined(__aarch64__) || defined(_M_ARM64))
    /*In the padding of the word block_nr starts, which the routine's hit
      path tests only below bit 33. Every slot record of a set holds the
      set's number, so a record keeps it right wherever it is copied. There
      is no room for it on x86-64, whose routine reads
      codegen_link_site_set.*/
    uint16_t     set;         /*the exit's set in codegen_link_sets, 0 = none*/
#endif
    uint64_t     page_mask;   /*block->page_mask*/
    uint64_t    *dirty_mask;  /*block->dirty_mask*/
} codegen_link_slot_t;

/*Beige (Phase 4a): codegen_block.c*/
extern int codegen_link_xlat_gen;
/*Beige (4b): 1 = a key found in the slot's set trades records with the slot
  (BEIGE_LINK_SET_TRADE=1, as before); 0 = the routine goes on with the
  set's entry where it is. Read before the routine is built.*/
extern int codegen_link_set_trade;
#define CODEGEN_LINK_XLAT_RING0 0x80000000u
static inline uint32_t
codegen_link_xlat_key(void)
{
    return mem_xlat_gen | ((CPL == 3) ? 0 : CODEGEN_LINK_XLAT_RING0);
}

/*Loop-top state of exec386_dynarec(), stored by the link routine.*/

/*Indexed by the number of the block whose exit uses them.*/
extern codegen_link_slot_t codegen_link_slots[BLOCK_SIZE][CODEGEN_LINK_SLOTS];

#ifdef CODEGEN_BACKEND_HAS_LINK_SETS
/*A slot whose target changed more than once gets a set holding the three
  records it held most recently before its current one. After a key
  mismatch the routine looks for the target there and, if it is found,
  swaps that record with the slot's and goes on with the same checks; the
  slot always holds the target its exit last went to, so a set changes
  nothing for an exit that matches the slot. Records are only ever made by
  codegen_link_patch() and copied whole, and none of their fields depends on
  where they sit.*/
#    define CODEGEN_LINK_SETS 16384

typedef struct codegen_link_set_t {
    uint8_t             order;   /*codegen_link_set_mtf state*/
    uint8_t             pad[7];
    codegen_link_slot_t e[3];
} codegen_link_set_t;

#if defined(__x86_64__) || defined(_M_X64)
/*Beige: one record per target, whichever exit left it, for the exits whose
  targets are more than their set holds*/
#    define CODEGEN_BACKEND_HAS_LINK_JCACHE
#    define CODEGEN_LINK_JCACHE_BITS 12
#    define CODEGEN_LINK_JCACHE      (1 << CODEGEN_LINK_JCACHE_BITS)
#    define CODEGEN_LINK_JCACHE_MUL  0x9e3779b1u
#    define CODEGEN_LINK_JCACHE_HASH(pc) ((uint32_t) ((uint32_t) (pc) * CODEGEN_LINK_JCACHE_MUL) >> (32 - CODEGEN_LINK_JCACHE_BITS))
extern codegen_link_slot_t codegen_link_jcache[CODEGEN_LINK_JCACHE];
extern int                 codegen_link_jcache_on;
#endif

/*Number 0 is never used*/
extern codegen_link_set_t codegen_link_sets[CODEGEN_LINK_SETS];
/*[order][n]: order after e[n] was used*/
extern const uint8_t codegen_link_set_mtf[6][4];

/*Per slot, indexed as codegen_link_slots[0][]: 0 = its target has not
  changed since it was emptied, CODEGEN_LINK_SET_ONE = once, otherwise the
  number of its set. A target that changes once, and then stays, gets no
  set.*/
#    define CODEGEN_LINK_SET_ONE 0xffff
extern uint16_t codegen_link_site_set[BLOCK_SIZE * CODEGEN_LINK_SLOTS];
#endif

/*Byte offset of the link entry from &block->data[BLOCK_START]: the first
  instruction after the prologue's register saves and after the state
  register is set from the caller's argument (X29 on arm64, RBP on x86-64): a
  linked entry keeps the one it has, since the link routine's X0/RCX is the
  exit's slot, not &cpu_state + 128. The prologues check it.*/
#if defined(__aarch64__) || defined(_M_ARM64)
/*Ten register pair stores and SUB X29, X0, #128*/
#    define CODEGEN_LINK_ENTRY_OFFSET 44
#elif defined(_WIN64)
/*Eight pushes, MOV RBP, RCX, the frame and the XMM6/XMM7 saves*/
#    define CODEGEN_LINK_ENTRY_OFFSET 31
#else
/*Six pushes, MOV RBP, RDI and the frame*/
#    define CODEGEN_LINK_ENTRY_OFFSET 17
#endif

/*Fill a slot of the pair the previous block returned, for the block about
  to run at cs:pc from physical address phys. Does nothing if the block or
  the state does not qualify.*/
extern void codegen_link_patch(codegen_link_slot_t *from, codeblock_t *block, uint32_t phys);
/*Give a block a new link_gen, so no slot links to it any more.*/
extern void codegen_link_block_changed(codeblock_t *block);
/*Empty every slot.*/
extern void codegen_link_reset(void);

#endif

#endif
