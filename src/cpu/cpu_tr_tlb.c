/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          The TR6/TR7 TLB test registers of the 386 and 486 class.
 *
 *          The TLB the test registers reach: four ways of eight entries,
 *          the set chosen by linear address bits 14-12, each entry a tag
 *          (linear address 31-12, V, D, U, W) and data (physical address
 *          31-12; PCD and PWT on the 486 class). Writing TR6 runs the
 *          command in its bit 0: 0 writes an entry from TR6 and TR7, 1 looks
 *          the TR6 tag up and reports the entry in TR7 (and its attribute
 *          pairs in TR6).
 *
 *          Sources: Intel 80386 Programmer's Reference Manual (1986), 10.6;
 *          Intel486 Microprocessor Family Programmer's Reference Manual
 *          (1992), 10.6; Cyrix Cx486SLC Data Sheet (1992), 2.3.2.6 (the
 *          486 layout on a Cyrix part).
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
#include <string.h>

#include "cpu_tr_tlb.h"

int tr_tlb_kind = TR_TLB_NONE;

/* One TLB for the machine: no 386 or 486 board runs two processors. */
static uint32_t tr_tlb_tag[8][4];
static uint32_t tr_tlb_data[8][4];
static uint8_t  tr_tlb_lru[8];

#define TAG_MASK   0xfffffd40 /* linear address, V, D, U, W */
#define TAG_MATCH  0xfffff800 /* linear address and V compare as one */
#define TAG_V      0x00000800
#define TR7_HT     0x00000010 /* HT on the 386, PL on the 486 */
#define TR7_REP    0x0000000c
#define TR7_LRU    0x00000380
#define TR6_PAIRS  0x000007e0 /* D/D#, U/U#, W/W# */

void
tr_tlb_reset(void)
{
    memset(tr_tlb_tag, 0x00, sizeof(tr_tlb_tag));
    memset(tr_tlb_data, 0x00, sizeof(tr_tlb_data));
    memset(tr_tlb_lru, 0x00, sizeof(tr_tlb_lru));
}

/* A CR3 load: "All V bits are cleared by writing to the CR3 register". */
void
tr_tlb_flush(void)
{
    if (tr_tlb_kind == TR_TLB_NONE)
        return;

    for (int set = 0; set < 8; set++)
        for (int ent = 0; ent < 4; ent++)
            tr_tlb_tag[set][ent] &= ~TAG_V;
}

/* INVLPG (486 class): the entry translating the page goes. */
void
tr_tlb_invlpg(uint32_t addr)
{
    const int set = (addr >> 12) & 7;

    if (tr_tlb_kind == TR_TLB_NONE)
        return;

    for (int ent = 0; ent < 4; ent++) {
        if (!((tr_tlb_tag[set][ent] ^ addr) & 0xfffff000))
            tr_tlb_tag[set][ent] &= ~TAG_V;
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

void
tr_tlb_command(uint32_t *tr6, uint32_t *tr7)
{
    const uint32_t val = *tr6;
    const int      set = (val >> 12) & 7;
    const int      i486 = (tr_tlb_kind == TR_TLB_486);
    int            ent;

    if (tr_tlb_kind == TR_TLB_NONE)
        return;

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
    tr_tlb_data[set][ent] = *tr7 & (i486 ? 0xfffffc00 : 0xfffff000);
    if (i486)
        tr_tlb_touch(set, ent);
}
