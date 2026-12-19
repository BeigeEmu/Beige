/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          The TR6/TR7 TLB test registers of the 386 and 486 class and of
 *          the Cyrix 6x86, 6x86MX and MediaGX.
 *
 *          386 and 486 layout: four ways of eight entries, the set chosen by
 *          linear address bits 14-12, each entry a tag (linear address
 *          31-12, V, D, U, W) and data (physical address 31-12; PCD and PWT
 *          on the 486 class). Writing TR6 runs the command in its bit 0: 0
 *          writes an entry from TR6 and TR7, 1 looks the TR6 tag up and
 *          reports the entry in TR7 (and its attribute pairs in TR6). The
 *          MediaGX keeps the 486 layout without PCD and PWT (TR7 11:10
 *          reserved, 0).
 *
 *          6x86 (and 6x86L): a 128-entry direct-mapped main TLB (linear
 *          address bits 18-12), an 8-entry victim TLB and 8 cells of the
 *          variable-size paging mechanism (VSPM), reached by the 3-bit
 *          command in TR6 2-0. TR6 adds A/A# (4/3); TR7 holds the physical
 *          address (or a VSPM mask), PCD, PWT, the cell index BI (9-7) and
 *          the hit bits HV (victim), HD (main) and HB (VSPM) (5-3).
 *
 *          6x86MX (and MII): a 16-entry direct-mapped L1 TLB (bits 15-12)
 *          and a 6-way, 64-set L2 TLB (bits 17-12), written and read by
 *          index. TR6: linear address, V, D, PG, U, W, A (11, 10, 9, 8, 6,
 *          4), CMD (2-0); TR7: physical address, PCD, PWT, SET (9-7), H1
 *          (5), H2 (4), HSET (2-0).
 *
 *          Sources: Intel 80386 Programmer's Reference Manual (1986), 10.6;
 *          Intel486 Microprocessor Family Programmer's Reference Manual
 *          (1992), 10.6; Cyrix Cx486SLC (1992) and Cx486DLC (1992) Data
 *          Sheets, 2.3.2.6 (the 486 layout on a Cyrix part); Cyrix 6x86
 *          Processor data book (1996), 2.6.4.2 and 2.6.5; Cyrix 6x86MX
 *          Processor data book (1998), 2.12.4.1.
 *
 *          Inferred where the books are silent: a 6x86 main TLB write that
 *          replaces a valid entry of another page sends it to the victim TLB
 *          (as the book says replacements do), the victim TLB filling in
 *          turn; the 6x86 VSPM cells survive CR3 loads and INVLPG (they are
 *          set up by software, not filled from the page tables); a 6x86MX
 *          L2 SET of 6 or 7 selects no entry. The 6x86 book's attribute pair
 *          table gives the pairs an effect on lookups, its text says lookups
 *          do not use them; the text is followed.
 *
 *          This is the TLB as the test registers see it. The emulator's own
 *          address translation does not go through it: page walks do not
 *          fill it and its entries translate nothing. Loading CR3 clears
 *          every V bit and INVLPG the entries of its page, as on the chips,
 *          so tests of those find what they expect.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "cpu_tr_tlb.h"

int tr_tlb_kind = TR_TLB_NONE;

/* One TLB for the machine: no board with these processors runs two. */
static uint32_t tr_tlb_tag[8][4];
static uint32_t tr_tlb_data[8][4];
static uint8_t  tr_tlb_lru[8];

/* 6x86: main TLB, victim TLB and VSPM cells. Tags hold TR6's linear address,
   V and the true bits of D, U, W and A; data TR7's address, PCD and PWT. */
static uint32_t m1_main_tag[128];
static uint32_t m1_main_data[128];
static uint32_t m1_vic_tag[8];
static uint32_t m1_vic_data[8];
static int      m1_vic_next;
static uint32_t m1_vspm_tag[8];
static uint32_t m1_vspm_data[8];
static uint32_t m1_vspm_mask[8];

/* 6x86MX: L1 and L2 TLBs, tags in TR6's layout (V, D, PG, U, W, A). */
static uint32_t m2_l1_tag[16];
static uint32_t m2_l1_data[16];
static uint32_t m2_l2_tag[64][6];
static uint32_t m2_l2_data[64][6];

#define TAG_MASK   0xfffffd40 /* linear address, V, D, U, W */
#define TAG_MATCH  0xfffff800 /* linear address and V compare as one */
#define TAG_V      0x00000800
#define TR7_HT     0x00000010 /* HT on the 386, PL on the 486 */
#define TR7_REP    0x0000000c
#define TR7_LRU    0x00000380
#define TR6_PAIRS  0x000007e0 /* D/D#, U/U#, W/W# */
#define TR_ADDR    0xfffff000
#define TR7_DATA   0xfffffc00 /* physical address, PCD, PWT */

/* 6x86 */
#define M1_TAG     0xfffffd50 /* linear address, V, D, U, W, A */
#define M1_PAIRS   0x000007f8 /* D/D#, U/U#, W/W#, A/A# */
#define M1_BI      0x00000380
#define M1_HV      0x00000020
#define M1_HD      0x00000010
#define M1_HB      0x00000008

/* 6x86MX */
#define M2_TAG     0xffffff50 /* linear address, V, D, PG, U, W, A */
#define M2_PG      0x00000200
#define M2_SET     0x00000380
#define M2_H1      0x00000020
#define M2_H2      0x00000010
#define M2_HSET    0x00000007

void
tr_tlb_reset(void)
{
    memset(tr_tlb_tag, 0x00, sizeof(tr_tlb_tag));
    memset(tr_tlb_data, 0x00, sizeof(tr_tlb_data));
    memset(tr_tlb_lru, 0x00, sizeof(tr_tlb_lru));

    memset(m1_main_tag, 0x00, sizeof(m1_main_tag));
    memset(m1_main_data, 0x00, sizeof(m1_main_data));
    memset(m1_vic_tag, 0x00, sizeof(m1_vic_tag));
    memset(m1_vic_data, 0x00, sizeof(m1_vic_data));
    m1_vic_next = 0;
    memset(m1_vspm_tag, 0x00, sizeof(m1_vspm_tag));
    memset(m1_vspm_data, 0x00, sizeof(m1_vspm_data));
    memset(m1_vspm_mask, 0x00, sizeof(m1_vspm_mask));

    memset(m2_l1_tag, 0x00, sizeof(m2_l1_tag));
    memset(m2_l1_data, 0x00, sizeof(m2_l1_data));
    memset(m2_l2_tag, 0x00, sizeof(m2_l2_tag));
    memset(m2_l2_data, 0x00, sizeof(m2_l2_data));
}

/* A CR3 load: "All V bits are cleared by writing to the CR3 register"; pge:
   CR4's PGE bit is set. */
void
tr_tlb_flush(int pge)
{
    switch (tr_tlb_kind) {
        default:
            break;

        case TR_TLB_386:
        case TR_TLB_486:
        case TR_TLB_GX:
            for (int set = 0; set < 8; set++)
                for (int ent = 0; ent < 4; ent++)
                    tr_tlb_tag[set][ent] &= ~TAG_V;
            break;

        case TR_TLB_6X86:
            /* "The TLB ... is flushed whenever the CR3 register is loaded":
               main and victim; the VSPM is software's own (inferred). */
            for (int i = 0; i < 128; i++)
                m1_main_tag[i] &= ~TAG_V;
            for (int i = 0; i < 8; i++)
                m1_vic_tag[i] &= ~TAG_V;
            break;

        case TR_TLB_6X86MX:
            /* "Both the L1 and L2 TLBs are flushed whenever the CR3 register
               is loaded", but with CR4's PGE set "global pages are not
               flushed from TLB on a task switch or write to CR3". */
            for (int i = 0; i < 16; i++)
                if (!(pge && (m2_l1_tag[i] & M2_PG)))
                    m2_l1_tag[i] &= ~TAG_V;
            for (int set = 0; set < 64; set++)
                for (int way = 0; way < 6; way++)
                    if (!(pge && (m2_l2_tag[set][way] & M2_PG)))
                        m2_l2_tag[set][way] &= ~TAG_V;
            break;
    }
}

static void
tr_tlb_drop(uint32_t *tag, uint32_t addr)
{
    if (!((*tag ^ addr) & TR_ADDR))
        *tag &= ~TAG_V;
}

/* INVLPG (486 class and later): the entries translating the page go. */
void
tr_tlb_invlpg(uint32_t addr)
{
    switch (tr_tlb_kind) {
        default:
            break;

        case TR_TLB_386:
        case TR_TLB_486:
        case TR_TLB_GX:
            for (int ent = 0; ent < 4; ent++)
                tr_tlb_drop(&tr_tlb_tag[(addr >> 12) & 7][ent], addr);
            break;

        case TR_TLB_6X86:
            tr_tlb_drop(&m1_main_tag[(addr >> 12) & 0x7f], addr);
            for (int i = 0; i < 8; i++)
                tr_tlb_drop(&m1_vic_tag[i], addr);
            break;

        case TR_TLB_6X86MX:
            tr_tlb_drop(&m2_l1_tag[(addr >> 12) & 0xf], addr);
            for (int way = 0; way < 6; way++)
                tr_tlb_drop(&m2_l2_tag[(addr >> 12) & 0x3f][way], addr);
            break;
    }
}

/* The 486's pseudo-LRU, three bits a set as in its cache: B0 set when ways
   0/1 were used last, B1 the less recently used of 0/1 (0: way 0), B2 of 2/3.
   An access makes the way the most recently used. */
static void
tr_tlb_touch(int set, int ent)
{
    if (ent < 2)
        tr_tlb_lru[set] = (tr_tlb_lru[set] & 4) | 1 | ((ent ^ 1) << 1);
    else
        tr_tlb_lru[set] = (tr_tlb_lru[set] & 2) | ((ent ^ 3) << 2);
}

/* The 486's internal pointer: an invalid way first, as the 486's cache
   replaces, else the pseudo-LRU's choice. */
static int
tr_tlb_victim(int set)
{
    for (int ent = 0; ent < 4; ent++) {
        if (!(tr_tlb_tag[set][ent] & TAG_V))
            return ent;
    }

    if (tr_tlb_lru[set] & 1)
        return 2 | ((tr_tlb_lru[set] >> 2) & 1);

    return (tr_tlb_lru[set] >> 1) & 1;
}

/* The 386 and 486 layouts (the MediaGX's is the 486's without PCD/PWT). */
static void
tr_tlb_command_486(uint32_t *tr6, uint32_t *tr7)
{
    const uint32_t val  = *tr6;
    const int      set  = (val >> 12) & 7;
    const int      i486 = (tr_tlb_kind != TR_TLB_386);
    int            ent;

    if (val & 1) {
        /* Lookup: "if one and only one TLB entry matches". */
        int hit = -1;

        for (ent = 0; ent < 4; ent++) {
            const uint32_t tag   = tr_tlb_tag[set][ent];
            int            match = !((tag ^ val) & TAG_MATCH);

            /* Each pair: 01 matches a clear bit, 10 a set one, 11 either;
               00 matches nothing (the 486's table; undefined on the 386). */
            for (int bit = 6; bit <= 10; bit += 2) {
                const int pair = (val >> (bit - 1)) & 3;

                if (!pair || ((pair != 3) && (((tag ^ val) >> bit) & 1)))
                    match = 0;
            }

            if (match) {
                if (hit != -1) {
                    hit = -2;
                    break;
                }
                hit = ent;
            }
        }

        if (hit < 0) {
            /* A miss: HT/PL clear; the rest is undefined but for the 486's
               LRU bits, which report the set's state. */
            *tr7 &= ~TR7_HT;
            if (i486)
                *tr7 = (*tr7 & ~TR7_LRU) | ((uint32_t) tr_tlb_lru[set] << 7);
            return;
        }

        ent = hit;
        /* "The rest of the fields of the TR6 and TR7 registers are set from
           the matching TLB entry": each attribute as its true/complement pair. */
        *tr6 &= ~TR6_PAIRS;
        for (int bit = 6; bit <= 10; bit += 2)
            *tr6 |= (tr_tlb_tag[set][ent] & (1 << bit)) ? (1u << bit) : (1u << (bit - 1));

        /* The 486 reports the LRU bits as they were before the lookup. */
        *tr7 = tr_tlb_data[set][ent] | TR7_HT | ((uint32_t) ent << 2);
        if (i486) {
            *tr7 |= (uint32_t) tr_tlb_lru[set] << 7;
            tr_tlb_touch(set, ent);
        }
        return;
    }

    /* Write. The 386 always takes REP (its HT must be set); the 486 takes
       REP with PL set, else its internal pointer. */
    if (!i486 || (*tr7 & TR7_HT))
        ent = (*tr7 & TR7_REP) >> 2;
    else
        ent = tr_tlb_victim(set);

    /* Each attribute takes the pair's true bit (01 clears, 10 sets; 00 and
       11 are undefined). */
    tr_tlb_tag[set][ent]  = val & TAG_MASK;
    tr_tlb_data[set][ent] = *tr7 & ((tr_tlb_kind == TR_TLB_486) ? TR7_DATA : TR_ADDR);
    if (i486)
        tr_tlb_touch(set, ent);
}

/* A tag's true attribute bits as TR6 pairs: bit set gives 10, clear 01. */
static uint32_t
tr_tlb_pairs(uint32_t tag, uint32_t pairs)
{
    uint32_t out = 0;

    for (int bit = 4; bit <= 10; bit += 2) {
        if (pairs & (1u << bit))
            out |= (tag & (1u << bit)) ? (1u << bit) : (1u << (bit - 1));
    }

    return out;
}

/* 6x86. CMD 0x0 writes the main TLB, 0x1 looks up all three arrays, 100
   writes a VSPM cell's mask, 110 its linear and physical address, 101 reads
   its mask and linear address, 111 its physical and linear address. */
static void
tr_tlb_command_6x86(uint32_t *tr6, uint32_t *tr7)
{
    const uint32_t val = *tr6;
    const int      bi  = (*tr7 & M1_BI) >> 7;

    switch (val & 7) {
        default:
        case 0:
        case 2: {
            /* Main TLB write, the entry chosen by bits 18-12. */
            const int idx = (val >> 12) & 0x7f;

            if ((m1_main_tag[idx] & TAG_V) && ((m1_main_tag[idx] ^ val) & TR_ADDR)) {
                /* The replaced entry goes to the victim TLB (inferred for a
                   test write; the book says it of replacements). */
                m1_vic_tag[m1_vic_next]  = m1_main_tag[idx];
                m1_vic_data[m1_vic_next] = m1_main_data[idx];
                m1_vic_next              = (m1_vic_next + 1) & 7;
            }
            m1_main_tag[idx]  = val & M1_TAG;
            m1_main_data[idx] = *tr7 & TR7_DATA;
            break;
        }

        case 1:
        case 3: {
            /* Lookup by linear address in every array; "the D, U, W, D#, U#
               and W# bits are not used". */
            const int idx   = (val >> 12) & 0x7f;
            int       hits  = 0;
            uint32_t  tag   = 0;
            uint32_t  data  = 0;
            int       cell  = 0;
            uint32_t  flags = 0;

            if ((m1_main_tag[idx] & TAG_V) && !((m1_main_tag[idx] ^ val) & TR_ADDR)) {
                hits++;
                flags |= M1_HD;
                tag  = m1_main_tag[idx];
                data = m1_main_data[idx];
            }
            for (int i = 0; i < 8; i++) {
                if ((m1_vic_tag[i] & TAG_V) && !((m1_vic_tag[i] ^ val) & TR_ADDR)) {
                    hits++;
                    flags |= M1_HV;
                    tag  = m1_vic_tag[i];
                    data = m1_vic_data[i];
                    cell = i;
                }
            }
            for (int i = 0; i < 8; i++) {
                /* The mask takes linear address bits out of the compare. */
                if ((m1_vspm_tag[i] & TAG_V) && !((m1_vspm_tag[i] ^ val) & TR_ADDR & ~m1_vspm_mask[i])) {
                    hits++;
                    flags |= M1_HB;
                    tag  = m1_vspm_tag[i];
                    data = m1_vspm_data[i];
                    cell = i;
                }
            }

            *tr7 = (*tr7 & ~(M1_HV | M1_HD | M1_HB)) | flags;
            /* One match: the rest from the entry. More: only the hit bits
               are valid. */
            if (hits == 1) {
                *tr6 = (*tr6 & ~M1_PAIRS) | tr_tlb_pairs(tag, M1_PAIRS);
                *tr7 = (*tr7 & ~(TR7_DATA | M1_BI)) | data | ((uint32_t) cell << 7);
            }
            break;
        }

        case 4:
            /* VSPM mask; A is written too, the rest left undefined. */
            m1_vspm_mask[bi] = *tr7 & TR_ADDR;
            m1_vspm_tag[bi]  = (m1_vspm_tag[bi] & ~0x10u) | (val & 0x10);
            break;

        case 6:
            m1_vspm_tag[bi]  = val & M1_TAG;
            m1_vspm_data[bi] = *tr7 & TR7_DATA;
            break;

        case 5:
            *tr6 = (*tr6 & 7) | (m1_vspm_tag[bi] & (TR_ADDR | TAG_V)) | tr_tlb_pairs(m1_vspm_tag[bi], M1_PAIRS);
            *tr7 = (*tr7 & ~TR_ADDR) | m1_vspm_mask[bi];
            break;

        case 7:
            *tr6 = (*tr6 & 7) | (m1_vspm_tag[bi] & (TR_ADDR | TAG_V)) | tr_tlb_pairs(m1_vspm_tag[bi], M1_PAIRS);
            *tr7 = (*tr7 & ~TR7_DATA) | m1_vspm_data[bi];
            break;
    }
}

/* 6x86MX. CMD bit 0 picks the array (0 L1, 1 L2), bit 1 a read, bit 2 the
   read port (X or Y), the same arrays here. */
static void
tr_tlb_command_6x86mx(uint32_t *tr6, uint32_t *tr7)
{
    const uint32_t val  = *tr6;
    const int      l2   = val & 1;
    const int      read = val & 2;
    const int      way  = (*tr7 & M2_SET) >> 7;
    uint32_t      *tag;
    uint32_t      *data;

    if (!l2) {
        const int idx = (val >> 12) & 0xf;

        tag  = &m2_l1_tag[idx];
        data = &m2_l1_data[idx];
    } else {
        const int idx = (val >> 12) & 0x3f;

        /* SET is 0-5; 6 and 7 select nothing (inferred). */
        tag  = (way < 6) ? &m2_l2_tag[idx][way] : NULL;
        data = (way < 6) ? &m2_l2_data[idx][way] : NULL;
    }

    if (!read) {
        if (tag) {
            *tag  = val & M2_TAG;
            *data = *tr7 & TR7_DATA;
        }
        return;
    }

    if (!l2) {
        /* H1: the requested address hit in L1. */
        const int hit = (*tag & TAG_V) && !((*tag ^ val) & TR_ADDR);

        *tr7 = (*tr7 & ~M2_H1) | (hit ? M2_H1 : 0);
    } else {
        /* H2 and HSET: the requested address hit in L2, and in which set. */
        const int idx = (val >> 12) & 0x3f;
        uint32_t  hit = 0;

        for (int w = 0; w < 6; w++) {
            if ((m2_l2_tag[idx][w] & TAG_V) && !((m2_l2_tag[idx][w] ^ val) & TR_ADDR)) {
                hit = M2_H2 | (uint32_t) w;
                break;
            }
        }
        *tr7 = (*tr7 & ~(M2_H2 | M2_HSET)) | hit;
    }

    /* The selected entry's fields, hit or not. */
    if (tag) {
        *tr6 = (*tr6 & 7) | *tag;
        *tr7 = (*tr7 & ~TR7_DATA) | *data;
    }
}

void
tr_tlb_command(uint32_t *tr6, uint32_t *tr7)
{
    switch (tr_tlb_kind) {
        default:
            break;

        case TR_TLB_386:
        case TR_TLB_486:
        case TR_TLB_GX:
            tr_tlb_command_486(tr6, tr7);
            break;

        case TR_TLB_6X86:
            tr_tlb_command_6x86(tr6, tr7);
            break;

        case TR_TLB_6X86MX:
            tr_tlb_command_6x86mx(tr6, tr7);
            break;
    }
}
