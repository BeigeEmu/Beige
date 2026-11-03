/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of the HEADLAND AT286 chipset.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *          Original by GreatPsycho for PCem.
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2010-2019 Sarah Walker.
 *          Copyright 2017-2019 Fred N. van Kempen.
 *          Copyright 2017-2019 Miran Grca.
 *          Copyright 2017-2019 GreatPsycho.
 */
#ifdef ENABLE_HEADLAND_LOG
#include <stdarg.h>
#endif
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifdef ENABLE_HEADLAND_LOG
#define HAVE_STDARG_H
#endif
#include <beige/beige.h>
#include "cpu.h"
#include "x86.h"
#include <beige/timer.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/device.h>
#include <beige/fdd.h>
#include <beige/fdc.h>
#include <beige/plat_unused.h>
#include <beige/port_92.h>
#include <beige/chipset.h>
#include <beige/log.h>

#ifdef ENABLE_HEADLAND_LOG
int headland_do_log = ENABLE_HEADLAND_LOG;

static void
headland_log(void *priv, const char *fmt, ...)
{
    if (headland_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define headland_log(fmt, ...)
#endif

enum {
    HEADLAND_GC103    = 0x00,
    HEADLAND_GC113    = 0x10,
    HEADLAND_HT18_A   = 0x11,
    HEADLAND_HT18_B   = 0x12,
    HEADLAND_HT18_C   = 0x18,
    HEADLAND_HT21_C_D = 0x31,
    HEADLAND_HT21_E   = 0x32,
};

#define HEADLAND_REV_MASK  0x0F

#define HEADLAND_HAS_CRI   0x10
#define HEADLAND_HAS_SLEEP 0x20

typedef struct headland_mr_t {
    uint8_t  valid;
    uint8_t  enabled;
    uint16_t mr;
    uint32_t virt_base;

    struct headland_t *headland;
} headland_mr_t;

/* Beige: a DRAM bank layout (HT18 p. 69-73, HT21 p. 69-71): what MA0-MA10 carry on RAS
   and CAS for each bank, as the chip drives them or as the installed DRAM decodes them. */
#define HL_BK0 (-1) /* The bank's own number, bit 0 (BK0) */
#define HL_BK1 (-2) /* and bit 1 (BK1) */

typedef struct hl_ma_t {
    int8_t cas[11]; /* For each MA line: the address bit (A1-A13, T14-T22), BK0/BK1 or 0 */
    int8_t ras[11];
    int8_t sel[2];  /* The address bits that pick the bank within an interleave */
} hl_ma_t;

typedef struct hl_layout_t {
    uint8_t        banks;
    uint8_t        bits[4]; /* Device address bits: 8 = 64K, 9 = 256K, 10 = 1M, 11 = 4M */
    uint8_t        il[4];   /* Interleave of the bank: 0, 2 or 4 */
    uint32_t       base[4];
    uint32_t       size[4];
    const hl_ma_t *ma[4];
} hl_layout_t;

typedef struct headland_t {
    uint8_t revision;
    uint8_t has_cri;
    uint8_t  has_sleep;

    uint8_t     alias;     /* The written bank layout is not the installed one */
    hl_layout_t written;   /* The layout CR0/CR1/CR6 select */
    hl_layout_t installed; /* The DRAM on the board */

    uint8_t cri;
    uint8_t cr[7];

    uint8_t indx;
    uint8_t regs[256];

    uint8_t ems_mar;

    headland_mr_t null_mr;
    headland_mr_t ems_mr[64];

    mem_mapping_t low_mapping;
    mem_mapping_t ems_mapping[64];
    mem_mapping_t mid_mapping;
    mem_mapping_t high_mapping;
    mem_mapping_t shadow_mapping[2];
    mem_mapping_t upper_mapping[24];

    void * log; /* New logging system */
} headland_t;

/*
   The DRAM type bits (CR0 bits 7:5, CR1 bit 6, Rev C's CR6 bit 0) always read back the
   configuration of the installed memory, by 512 KB: the bank tables of the HT18 (p. 72 Rev
   A/B, p. 73 Rev C) and HT21 (p. 72) datasheets. The BIOSes depend on that: AMI's (AMA-932J,
   F000:1138) and Phoenix's (Tandy 1000 RSX, F000:F184) read CR0 and keep its bank count and
   type, so the bits cannot read back what was written. What is written is used, though
   (HT18/HT21; the GC10x keep the installed layout): a layout other than the installed one
   makes the chip address the DRAM as if that were installed, and the CPU then sees the
   installed DRAM through it, aliased -- hl_alias(). Both BIOSes write one: CR0 04h (one
   256K bank) for a moment, then, with CR1 bit 6 (and the Tandy's CR6 bit 0) clear, they
   map EMS pages beyond the banks' 256K/1M size and look for aliasing to decide those bits
   -- so a mixed board (3 MB: 256K, 256K, 1M; the Tandy's 9 MB: 256K, 256K, 4M) is sized
   by the aliasing (it came up as 1.5 MB at 3 MB before). The written bits start as the
   installed ones, as they read. CR3: hl_ext_top().
 */
static const int mem_conf_cr0[41] = {
    0x00, 0x00, 0x20, 0x40, 0x60, 0xA0, 0x40, 0xE0,
    0xA0, 0xC0, 0xE0, 0xE0, 0xC0, 0xE0, 0xE0, 0xE0,
    0xE0, 0x20, 0x40, 0x40, 0xA0, 0xC0, 0xE0, 0xE0,
    0xC0, 0xE0, 0xE0, 0xE0, 0xE0, 0xE0, 0xE0, 0xE0,
    0x20, 0x40, 0x60, 0x60, 0xC0, 0xE0, 0xE0, 0xE0,
    0xE0
};
static const int mem_conf_cr1[41] = {
    0x00, 0x40, 0x00, 0x00, 0x00, 0x40, 0x40, 0x40,
    0x00, 0x40, 0x40, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x40, 0x40, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40,
    0x00, 0x00, 0x40, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x40
};

#define HL_NO_DRAM 0xffffffff

/*
   The MA multiplexing tables: what each of MA0-MA10 carries on RAS and on CAS, by DRAM
   type and interleave. Rev A/B (and the HT21, its p. 69-70): word interleave (HT18 p. 69)
   or page interleave (p. 70) by CR4 bit 1; Rev C: page interleave only (p. 71), where the
   RASA column is the address bit that picks the bank of an interleaved pair and RASB
   (BK1) the pair. A bit missing from a table picks the bank of an interleave (A1/A2 word,
   A11/A12 page). BK0/BK1 are the bank's number (in an interleave the bank the address
   would fall in without it, as A[19:23] decode it). Datasheet errors taken as meant: Rev
   C's "BL0" is BK0, and the Rev A/B page 4-way 256K row's T21/T22 are BK0/BK1 (as T21/T22
   they would leave T19/T20 on MA9 only, which 256K devices do not have, and the four
   banks fall within 2 MB).
 */
static const hl_ma_t hl_ma_word[3][3] = {
    { /* 256K (mixed with 1M or not) */
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 19 }, { 10, 11, 12, 13, 14, 15, 16, 17, 18, 20 }, { 0, 0 } },
      { { 10, 2, 3, 4, 5, 6, 7, 8, 9, 19 }, { HL_BK0, 11, 12, 13, 14, 15, 16, 17, 18, 20 }, { 1, 0 } },
      { { 10, 11, 3, 4, 5, 6, 7, 8, 9, 19 }, { HL_BK0, HL_BK1, 12, 13, 14, 15, 16, 17, 18, 20 }, { 1, 2 } } },
    { /* 1M */
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }, { 19, 11, 12, 13, 14, 15, 16, 17, 18, 20 }, { 0, 0 } },
      { { 11, 2, 3, 4, 5, 6, 7, 8, 9, 10 }, { HL_BK0, 19, 12, 13, 14, 15, 16, 17, 18, 20 }, { 1, 0 } },
      { { 11, 12, 3, 4, 5, 6, 7, 8, 9, 10 }, { HL_BK0, HL_BK1, 19, 13, 14, 15, 16, 17, 18, 20 }, { 1, 2 } } },
    { /* 256K with 64K (640K): no interleave */
      { { 1, 2, 3, 4, 5, 6, 7, 8, 17, 19 }, { 10, 11, 12, 13, 14, 15, 16, 9, 18, 20 }, { 0, 0 } } }
};

static const hl_ma_t hl_ma_page[2][3] = {
    { /* 256K (mixed with 1M) */
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 19 }, { 10, 11, 12, 13, 14, 15, 16, 17, 18, 20 }, { 0, 0 } },
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 19 }, { 10, HL_BK0, 12, 13, 14, 15, 16, 17, 18, 20 }, { 11, 0 } },
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 19 }, { 10, HL_BK0, HL_BK1, 13, 14, 15, 16, 17, 18, 20 }, { 11, 12 } } },
    { /* 1M */
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }, { 19, 11, 12, 13, 14, 15, 16, 17, 18, 20 }, { 0, 0 } },
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }, { 19, HL_BK0, 12, 13, 14, 15, 16, 17, 18, 20 }, { 11, 0 } },
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }, { 19, HL_BK0, HL_BK1, 13, 14, 15, 16, 17, 18, 20 }, { 11, 12 } } }
};

static const hl_ma_t hl_ma_rev_c[3][2] = {
    { /* 256K */
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 19, 21 }, { 10, 11, 12, 13, 14, 15, 16, 17, 18, 20, 22 }, { 0, 0 } },
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 19, 21 }, { HL_BK0, 11, 12, 13, 14, 15, 16, 17, 18, 20, 22 }, { 10, 0 } } },
    { /* 1M */
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 21 }, { 19, 11, 12, 13, 14, 15, 16, 17, 18, 20, 22 }, { 0, 0 } },
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 21 }, { 19, HL_BK0, 12, 13, 14, 15, 16, 17, 18, 20, 22 }, { 11, 0 } } },
    { /* 4M */
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, { 19, 21, 12, 13, 14, 15, 16, 17, 18, 20, 22 }, { 0, 0 } },
      { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, { 19, 21, HL_BK0, 13, 14, 15, 16, 17, 18, 20, 22 }, { 12, 0 } } }
};

/*
   The bank layout CR0 bits 7:5, CR1 bit 6 and (Rev C) CR6 bit 0 select: the tables of
   HT18 p. 72 (Rev A/B, and HT21 p. 71) and p. 73 (Rev C). Combinations those tables leave
   out follow the same rules (the type bit for banks 1-2, CR1 bit 6 the other type for
   banks 3-4, Rev C's CR6 bit 0 4M for them). Rev A/B interleave 2 banks 2-way and 4 banks
   4-way (2-way when the types are mixed); Rev C 2-way pairs of banks 1-2 and 3-4, a pair
   only of one type (its 18M row says 2-way, with 1M in bank 1).
 */
static void
hl_layout_decode(const headland_t *dev, hl_layout_t *l, uint8_t r0, uint8_t r1, uint8_t r6)
{
    uint8_t n    = ((r0 >> 5) & 3) + 1;
    uint8_t mix  = !!(r1 & 0x40);
    uint8_t lo   = (r0 & 0x80) ? 10 : 9;
    uint8_t hi   = mix ? (19 - lo) : lo;
    uint8_t page = !!(dev->cr[4] & 0x02);

    memset(l, 0, sizeof(hl_layout_t));
    l->banks = n;

    if (dev->revision == 8) {
        if (r6 & 0x01) {
            hi = 11;
            if (!mix)
                lo = (r0 & 0x80) ? 10 : 11;
        }
        for (uint8_t b = 0; b < n; b++)
            l->bits[b] = (b < 2) ? lo : hi;
        /* 1M then 4M (the 10M and 18M rows). */
        if ((r6 & 0x01) && !mix && (r0 & 0x80))
            l->bits[1] = l->bits[2] = l->bits[3] = 11;
        for (uint8_t b = 0; b < n; b++) {
            if ((b ^ 1) < n && (l->bits[b] == l->bits[b ^ 1]))
                l->il[b] = 2;
            l->ma[b] = &hl_ma_rev_c[l->bits[b] - 9][l->il[b] ? 1 : 0];
        }
    } else if (mix && !(r0 & 0x80) && (n == 1)) {
        /* 256K in bank 1, 64K in bank 2: 640K. */
        l->banks   = 2;
        l->bits[0] = 9;
        l->bits[1] = 8;
        l->ma[0] = l->ma[1] = &hl_ma_word[2][0];
    } else {
        for (uint8_t b = 0; b < n; b++) {
            l->bits[b] = (b < 2) ? lo : hi;
            if (n == 2)
                l->il[b] = 2;
            else if (n == 4)
                l->il[b] = mix ? 2 : 4;
            if (page)
                l->ma[b] = &hl_ma_page[l->bits[b] - 9][l->il[b] >> 1];
            else
                l->ma[b] = &hl_ma_word[l->bits[b] - 9][l->il[b] >> 1];
        }
    }

    /* Each bank follows the one before it; a 16-bit bank is 2^(2 * device bits + 1). */
    for (uint8_t b = 0; b < l->banks; b++) {
        l->size[b] = 1 << ((l->bits[b] << 1) + 1);
        if (b > 0)
            l->base[b] = l->base[b - 1] + l->size[b - 1];
    }
}

static uint32_t
hl_ma_src(int8_t src, uint32_t addr, uint8_t bank)
{
    if (src == HL_BK0)
        return bank & 1;
    if (src == HL_BK1)
        return (bank >> 1) & 1;
    if (src > 0)
        return (addr >> src) & 1;
    return 0;
}

/*
   Which bank (RAS) and row and column (MA0-MA10) the chip drives for an address (A1-A13
   and T14-T22) in bank b, as A[19:23] or an EMS map register's bank bits pick it.
 */
static void
hl_layout_cell(const hl_layout_t *l, uint8_t b, uint32_t addr, uint8_t *ras, uint32_t *row, uint32_t *col)
{
    const hl_ma_t *ma = l->ma[b];

    if (l->il[b] == 4)
        *ras = ((addr >> ma->sel[0]) & 1) | (((addr >> ma->sel[1]) & 1) << 1);
    else if (l->il[b] == 2)
        *ras = (b & 2) | ((addr >> ma->sel[0]) & 1);
    else
        *ras = b;

    *row = *col = 0;
    for (uint8_t i = 0; i < 11; i++) {
        *col |= hl_ma_src(ma->cas[i], addr, b) << i;
        *row |= hl_ma_src(ma->ras[i], addr, b) << i;
    }
}

/* The same for a DRAM address, its bank by the layout's bank boundaries. */
static int
hl_layout_fwd(const hl_layout_t *l, uint32_t addr, uint8_t *ras, uint32_t *row, uint32_t *col)
{
    for (uint8_t b = 0; b < l->banks; b++) {
        if ((addr - l->base[b]) < l->size[b]) {
            hl_layout_cell(l, b, addr, ras, row, col);
            return 1;
        }
    }

    return 0;
}

/*
   The DRAM address whose cell is the given bank, row and column in a layout (the row and
   column as wide as its device): the inverse of hl_layout_fwd().
 */
static uint32_t
hl_layout_inv(const hl_layout_t *l, uint8_t ras, uint32_t row, uint32_t col, uint32_t a0)
{
    const hl_ma_t *ma;
    uint32_t       addr;
    uint32_t       mask;
    uint32_t       r;
    uint32_t       c;
    uint8_t        p;
    uint8_t        ok;
    uint8_t        w;

    for (uint8_t b = 0; b < l->banks; b++) {
        if ((l->il[b] == 0) && (b != ras))
            continue;
        if ((l->il[b] == 2) && ((b & 2) != (ras & 2)))
            continue;

        ma   = l->ma[b];
        w    = l->bits[b];
        addr = a0;
        ok   = 1;
        for (uint8_t i = 0; i < w; i++) {
            const int8_t  src[2] = { ma->cas[i], ma->ras[i] };
            const uint8_t val[2] = { (col >> i) & 1, (row >> i) & 1 };

            for (uint8_t j = 0; j < 2; j++) {
                if (src[j] > 0)
                    addr |= ((uint32_t) val[j]) << src[j];
                else if (src[j] == HL_BK0)
                    ok &= (val[j] == (b & 1));
                else if (src[j] == HL_BK1)
                    ok &= (val[j] == ((b >> 1) & 1));
            }
        }
        if (!ok)
            continue;
        if (l->il[b])
            addr |= (ras & 1) << ma->sel[0];
        if (l->il[b] == 4)
            addr |= ((ras >> 1) & 1) << ma->sel[1];

        /* The bits above the bank are its own. */
        addr = l->base[b] + ((addr - l->base[b]) & (l->size[b] - 1));

        mask = (1 << w) - 1;
        if (hl_layout_fwd(l, addr, &p, &r, &c) && (p == ras) && ((r & mask) == row) && ((c & mask) == col))
            return addr;
    }

    return HL_NO_DRAM;
}

/*
   A DRAM address as the written layout addresses it, to the installed DRAM it reaches,
   as an address of the installed layout (the one RAM is kept in): no bank there, or no
   DRAM in the bank, is no DRAM (the reads float); devices smaller than the layout's drop
   the high MA lines, so their DRAM shows more than once; larger ones see what the chip
   drives on them.
 */
static uint32_t
hl_alias_cell(headland_t *dev, uint8_t ras, uint32_t row, uint32_t col, uint32_t a0)
{
    uint32_t mask;

    if (ras >= dev->installed.banks)
        return HL_NO_DRAM;

    mask = (1 << dev->installed.bits[ras]) - 1;
    return hl_layout_inv(&dev->installed, ras, row & mask, col & mask, a0);
}

static uint32_t
hl_alias(headland_t *dev, uint32_t addr)
{
    uint32_t row;
    uint32_t col;
    uint8_t  ras;

    if (!hl_layout_fwd(&dev->written, addr, &ras, &row, &col))
        return HL_NO_DRAM;

    return hl_alias_cell(dev, ras, row, col, addr & 1);
}

static uint8_t
hl_conf_idx(void)
{
    return (mem_size > 640 ? mem_size : mem_size - 128) >> 9;
}

/* The written and installed layouts; whether they differ. */
static void
hl_layout_update(headland_t *dev)
{
    uint8_t idx = hl_conf_idx();
    uint8_t cr6 = (mem_size > 8192) ? 1 : 0;

    if (dev->revision == 0) {
        dev->alias = 0;
        return;
    }

    hl_layout_decode(dev, &dev->installed, mem_conf_cr0[idx], mem_conf_cr1[idx], cr6);
    hl_layout_decode(dev, &dev->written, dev->cr[0], dev->cr[1], dev->cr[6]);

    dev->alias = ((dev->cr[0] & 0xe0) != mem_conf_cr0[idx]) || ((dev->cr[1] & 0x40) != mem_conf_cr1[idx]) ||
                 ((dev->revision == 8) && ((dev->cr[6] & 0x01) != cr6));

    headland_log(dev->log, "Headland: written bank layout %s\n", dev->alias ? "differs, aliased" : "is the installed one");
}

/* Code runs straight from RAM only while the CPU's addresses reach it unaliased. */
static uint8_t *
hl_exec(headland_t *dev, uint32_t addr)
{
    if (dev->alias || (addr >= (mem_size << 10)))
        return NULL;

    return ram + addr;
}

static uint32_t
get_addr_alias(headland_t *dev, uint32_t addr, headland_mr_t *mr)
{
    uint32_t row;
    uint32_t col;
    uint8_t  bank;
    uint8_t  ras;

    if ((addr >= 0x0e0000) && (addr <= 0x0fffff))
        return hl_alias(dev, addr);
    else if ((addr >= 0xfe0000) && (addr <= 0xffffff))
        return hl_alias(dev, addr & 0x0fffff);

    if (mr && mr->valid && (dev->cr[0] & 2) && (mr->mr & 0x200)) {
        /* The map register gives the bank (D[8:7]) and T14-T20 (D[6:0]; Rev C's D[11:10]
           T21-T22), all of them on the MA lines whatever the bank's size: a BIOS sizes
           the banks by mapping pages beyond what the layout it wrote holds. */
        bank = (mr->mr >> 7) & 3;
        if (bank >= dev->written.banks)
            return HL_NO_DRAM;
        addr = (addr & 0x3fff) | ((mr->mr & 0x7f) << 14);
        if (dev->revision == 8)
            addr |= (mr->mr & 0xc00) << 11;
        hl_layout_cell(&dev->written, bank, addr, &ras, &row, &col);
        return hl_alias_cell(dev, ras, row, col, addr & 1);
    } else if (((mr == NULL) || !mr->valid) && (mem_size >= 1024) && (addr >= 0x100000) && ((dev->cr[0] & 4) == 0))
        addr -= 0x60000;

    return hl_alias(dev, addr);
}

static uint32_t
get_addr(headland_t *dev, uint32_t addr, headland_mr_t *mr)
{
    uint32_t bank_base[4];
    uint32_t bank_shift[4];
    uint32_t shift;
    uint32_t other_shift;
    uint32_t bank;

    if (dev->alias)
        return get_addr_alias(dev, addr, mr);

    if ((addr >= 0x0e0000) && (addr <= 0x0fffff))
        return addr;
    else if ((addr >= 0xfe0000) && (addr <= 0xffffff))
        return addr & 0x0fffff;

    if ((dev->revision == 8) && ((dev->cr[6] & 0x01) == 0x01)) {
        shift       = (dev->cr[0] & 0x80) ? 21 : ((dev->cr[1] & 0x40) ? 19 : 23);
        other_shift = (dev->cr[0] & 0x80) ? 23 : ((dev->cr[1] & 0x40) ? 23 : 23);
    } else {
        shift       = (dev->cr[0] & 0x80) ? 21 : 19;
        other_shift = (dev->cr[0] & 0x80) ? 19 : 21;
    }

    headland_log(dev->log, "Headland shift values: shift = %i, other_shift = %i\n", shift, other_shift);

    /* Bank size = 1 << bank shift (a 16-bit bank of 256K, 1M or 4M devices). */
    bank_shift[0] = bank_shift[1] = shift;

    if ((dev->revision > 0) && (dev->cr[1] & 0x40))
        bank_shift[2] = bank_shift[3] = other_shift;
    else
        bank_shift[2] = bank_shift[3] = shift;

    /* Rev C, CR6 bit 0 set, CR1 bit 6 clear, CR0 bit 7 set: 1M in bank 1, 4M in the
       others (HT18 datasheet, p. 73). */
    if ((dev->revision == 8) && (dev->cr[6] & 0x01) && !(dev->cr[1] & 0x40) && (dev->cr[0] & 0x80))
        bank_shift[1] = bank_shift[2] = bank_shift[3] = 23;

    /* Each bank follows the one before it. */
    bank_base[0] = 0x00000000;
    for (uint8_t i = 1; i < 4; i++)
        bank_base[i] = bank_base[i - 1] + (1 << bank_shift[i - 1]);

    if (mr && mr->valid && (dev->cr[0] & 2) && (mr->mr & 0x200)) {
        addr = (addr & 0x3fff) | ((mr->mr & 0x1F) << 14);

        bank = (mr->mr >> 7) & 3;

        if (bank_shift[bank] >= 21)
            addr |= (mr->mr & 0x060) << 14;

        if ((dev->revision == 8) && (bank_shift[bank] == 23))
            addr |= (mr->mr & 0xc00) << 11;

        addr |= bank_base[(mr->mr >> 7) & 3];
    } else if (((mr == NULL) || !mr->valid) && (mem_size >= 1024) && (addr >= 0x100000) && ((dev->cr[0] & 4) == 0))
        addr -= 0x60000;

    return addr;
}

static void
hl_ems_disable(headland_t *dev, uint8_t mar, uint32_t base_addr, uint8_t indx)
{
    if (base_addr < (mem_size << 10))
        mem_mapping_set_exec(&dev->ems_mapping[mar & 0x3f], hl_exec(dev, base_addr));
    else
        mem_mapping_set_exec(&dev->ems_mapping[mar & 0x3f], NULL);
    mem_mapping_disable(&dev->ems_mapping[mar & 0x3f]);
    if (indx < 24) {
        mem_set_mem_state(base_addr, 0x4000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
        mem_mapping_enable(&dev->upper_mapping[indx]);
    } else
        mem_set_mem_state(base_addr, 0x4000, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
}

static void
hl_ems_update(headland_t *dev, uint8_t mar)
{
    uint32_t base_addr;
    uint32_t virt_addr;
    uint8_t  indx = mar & 0x1f;

    base_addr = (indx + 16) << 14;
    if (indx >= 24)
        base_addr += 0x20000;
    hl_ems_disable(dev, mar, base_addr, indx);
    dev->ems_mr[mar & 0x3f].enabled   = 0;
    dev->ems_mr[mar & 0x3f].virt_base = base_addr;
    if ((dev->cr[0] & 2) && ((dev->cr[0] & 1) == ((mar & 0x20) >> 5)) && (dev->ems_mr[mar & 0x3f].mr & 0x200)) {
        mem_set_mem_state(base_addr, 0x4000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
        virt_addr                         = get_addr(dev, base_addr, &dev->ems_mr[mar & 0x3f]);
        dev->ems_mr[mar & 0x3f].enabled   = 1;
        dev->ems_mr[mar & 0x3f].virt_base = virt_addr;
        if (indx < 24)
            mem_mapping_disable(&dev->upper_mapping[indx]);
        if (virt_addr < (mem_size << 10))
            mem_mapping_set_exec(&dev->ems_mapping[mar & 0x3f], hl_exec(dev, virt_addr));
        else
            mem_mapping_set_exec(&dev->ems_mapping[mar & 0x3f], NULL);
        mem_mapping_enable(&dev->ems_mapping[mar & 0x3f]);
    }

    flushmmucache();
}

static void
set_global_EMS_state(headland_t *dev, UNUSED(int state))
{
    for (uint8_t i = 0; i < 32; i++) {
        hl_ems_update(dev, i | (((dev->cr[0] & 0x01) << 5) ^ 0x20));
        hl_ems_update(dev, i | ((dev->cr[0] & 0x01) << 5));
    }
}

static void
memmap_state_default(headland_t *dev, uint8_t ht_romcs)
{
    mem_mapping_disable(&dev->mid_mapping);

    if (ht_romcs)
        mem_set_mem_state(0x0e0000, 0x10000, MEM_READ_ROMCS | MEM_WRITE_ROMCS);
    else
        mem_set_mem_state(0x0e0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
    mem_set_mem_state(0x0f0000, 0x10000, MEM_READ_ROMCS | MEM_WRITE_ROMCS);
    mem_set_mem_state(0xfe0000, 0x20000, MEM_READ_ROMCS | MEM_WRITE_ROMCS);

    mem_mapping_disable(&dev->shadow_mapping[0]);
    mem_mapping_disable(&dev->shadow_mapping[1]);
}

/*
   CR3, the HT18's and HT21's top of system board memory: the start of the
   expansion RAM on the I/O channel, in 64 KB units (A[23:16]); 0 after reset.
   Extended memory is system board DRAM only below it, and memory accesses at
   or above it go to the I/O channel ("a 10H value in CR3 would cause all
   physical memory accesses above 1MB to be passed on to the I/O bus", HT21
   p. 78; HT18 p. 78, HT21 p. 68 and 76). EMS and shadow RAM are not affected.
   Conventional memory is left alone: the data sheets' example and text are
   about extended memory. The BIOSes set it to the top of the memory they
   found (Tandy 1000 RSX, AMA-932J: CR3 08h at first, then the size), where
   the mappings already end. The GC10x have no CR3.
 */
static void
hl_ext_top(headland_t *dev, uint8_t ht_cr0)
{
    uint32_t top;
    uint32_t end;

    if ((dev->revision == 0) || (mem_size <= 640))
        return;

    top = ((uint32_t) dev->cr[3]) << 16;
    if (top < 0x100000)
        top = 0x100000;

    /* Where extended memory ends: after the 384K relocated above 1 MB, if it
       is, and the memory above 1 MB. */
    if (ht_cr0 & 0x04)
        end = (mem_size > 1024) ? (mem_size << 10) : 0x100000;
    else
        end = 0x100000 + ((mem_size > 1024) ? (0x60000 + ((mem_size - 1024) << 10)) : ((mem_size - 640) << 10));

    /* FE0000-FFFFFF is the BIOS ROM's (or its shadow), whatever CR3 says. */
    if (end > 0xfe0000)
        end = 0xfe0000;

    /* What a lower CR3 gave to the I/O channel before. */
    if (end > 0x100000)
        mem_set_mem_state(0x100000, end - 0x100000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);

    if (top >= end)
        return;

    /* The 384K relocated to 1 MB, then the memory above 1 MB. */
    if (!(ht_cr0 & 0x04)) {
        if (top <= 0x100000)
            mem_mapping_disable(&dev->mid_mapping);
        else if (top < (0x100000 + dev->mid_mapping.size))
            mem_mapping_set_addr(&dev->mid_mapping, 0x100000, top - 0x100000);
    }
    if (mem_size > 1024) {
        if (top <= dev->high_mapping.base)
            mem_mapping_disable(&dev->high_mapping);
        else if (top < (dev->high_mapping.base + dev->high_mapping.size))
            mem_mapping_set_addr(&dev->high_mapping, dev->high_mapping.base, top - dev->high_mapping.base);
    }
    mem_set_mem_state(top, end - top, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
}

static void
memmap_state_update(headland_t *dev)
{
    uint32_t addr;
    uint8_t  ht_cr0   = dev->cr[0];
    uint8_t  ht_romcs = !(dev->cr[4] & 0x01);
    if (dev->revision <= 1)
        ht_romcs = 1;
    if (!(dev->cr[0] & 0x04))
        ht_cr0 &= ~0x18;

    hl_layout_update(dev);
    mem_mapping_set_exec(&dev->low_mapping, hl_exec(dev, 0x00000));

    for (uint8_t i = 0; i < 24; i++) {
        addr = get_addr(dev, 0x40000 + (i << 14), NULL);
        mem_mapping_set_exec(&dev->upper_mapping[i], hl_exec(dev, addr));
    }

    memmap_state_default(dev, ht_romcs);

    headland_log(dev->log, "Headland 384K Remap %sabled\n", ht_cr0 & 0x04 ? "Dis" : "En");
    if (mem_size > 640) {
        if (ht_cr0 & 0x04) {
            mem_mapping_set_addr(&dev->mid_mapping, 0xA0000, 0x40000);
            mem_mapping_set_exec(&dev->mid_mapping, hl_exec(dev, 0xA0000));
            mem_mapping_disable(&dev->mid_mapping);
            if (mem_size > 1024) {
                mem_set_mem_state((mem_size << 10), 0x60000, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
                mem_mapping_set_addr(&dev->high_mapping, 0x100000, (mem_size - 1024) << 10);
                mem_mapping_set_exec(&dev->high_mapping, hl_exec(dev, 0x100000));
            } else if ((mem_size > 640) && (mem_size <=1024)) {
                mem_set_mem_state(0x100000, (mem_size - 640) << 10, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
            }
        } else {
            /* 1 MB - 1 MB + 384k: RAM pointing to A0000-FFFFF
                    1 MB + 384k: Any ram pointing 1 MB onwards. */
            /* First, do the addresses above 1 MB. */
            mem_mapping_set_addr(&dev->mid_mapping, 0x100000, mem_size > 1024 ? 0x60000 : (mem_size - 640) << 10);
            mem_mapping_set_exec(&dev->mid_mapping, hl_exec(dev, 0xA0000));
            if (mem_size > 1024) {
                /* We have ram above 1 MB, we need to relocate that. */
                mem_set_mem_state((mem_size << 10), 0x60000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                mem_mapping_set_addr(&dev->high_mapping, 0x160000, (mem_size - 1024) << 10);
                mem_mapping_set_exec(&dev->high_mapping, hl_exec(dev, 0x100000));
            } else if ((mem_size > 640) && (mem_size <=1024)) {
                mem_set_mem_state(0x100000, (mem_size - 640) << 10, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
            }
        }
    }

    hl_ext_top(dev, ht_cr0);

    headland_log(dev->log, "Headland shadow RAM val = %02X\n", ht_cr0 & 0x18);
    switch (ht_cr0 & 0x18) {
        case 0x18:
            if ((mem_size << 10) > 0xe0000) {
                mem_set_mem_state(0x0e0000, 0x20000, MEM_READ_INTERNAL | MEM_WRITE_DISABLED);
                mem_set_mem_state(0xfe0000, 0x20000, MEM_READ_INTERNAL | MEM_WRITE_DISABLED);

                mem_mapping_set_addr(&dev->shadow_mapping[0], 0x0e0000, 0x20000);
                mem_mapping_set_exec(&dev->shadow_mapping[0], hl_exec(dev, 0xe0000));
                mem_mapping_set_addr(&dev->shadow_mapping[1], 0xfe0000, 0x20000);
                mem_mapping_set_exec(&dev->shadow_mapping[1], hl_exec(dev, 0xe0000));
            } else {
                mem_mapping_disable(&dev->shadow_mapping[0]);
                mem_mapping_disable(&dev->shadow_mapping[1]);
            }
            break;
        case 0x10:
            if ((mem_size << 10) > 0xf0000) {
                mem_set_mem_state(0x0f0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_DISABLED);
                mem_set_mem_state(0xff0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_DISABLED);

                mem_mapping_set_addr(&dev->shadow_mapping[0], 0x0f0000, 0x10000);
                mem_mapping_set_exec(&dev->shadow_mapping[0], hl_exec(dev, 0xf0000));
                mem_mapping_set_addr(&dev->shadow_mapping[1], 0xff0000, 0x10000);
                mem_mapping_set_exec(&dev->shadow_mapping[1], hl_exec(dev, 0xf0000));
            } else {
                mem_mapping_disable(&dev->shadow_mapping[0]);
                mem_mapping_disable(&dev->shadow_mapping[1]);
            }
            break;
        case 0x08:
            if ((mem_size << 10) > 0xe0000) {
                mem_set_mem_state(0x0e0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_DISABLED);
                mem_set_mem_state(0xfe0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_DISABLED);

                mem_mapping_set_addr(&dev->shadow_mapping[0], 0x0e0000, 0x10000);
                mem_mapping_set_exec(&dev->shadow_mapping[0], hl_exec(dev, 0xe0000));
                mem_mapping_set_addr(&dev->shadow_mapping[1], 0xfe0000, 0x10000);
                mem_mapping_set_exec(&dev->shadow_mapping[1], hl_exec(dev, 0xe0000));
            } else {
                mem_mapping_disable(&dev->shadow_mapping[0]);
                mem_mapping_disable(&dev->shadow_mapping[1]);
            }
            break;
        case 0x00:
        default:
            mem_mapping_disable(&dev->shadow_mapping[0]);
            mem_mapping_disable(&dev->shadow_mapping[1]);
            break;
    }

    set_global_EMS_state(dev, ht_cr0 & 3);
}

static void
hl_write(uint16_t addr, uint8_t val, void *priv)
{
    headland_t *dev = (headland_t *) priv;

    headland_log(dev->log, "[%04X:%08X] Headland: [W] addr = %04X, val = %02X\n", CS, cpu_state.pc, addr, val);

    switch (addr) {
        case 0x01ec:
            dev->ems_mr[dev->ems_mar & 0x3f].mr = val | 0xff00;
            hl_ems_update(dev, dev->ems_mar & 0x3f);
            if (dev->ems_mar & 0x80)
                dev->ems_mar++;
            break;

        case 0x01ed:
            if (dev->has_cri)
                dev->cri = val;
            break;

        case 0x01ee:
            dev->ems_mar = val;
            break;

        case 0x01ef:
            switch (dev->cri & 0x07) {
                /* The bank bits as written on the HT18/HT21 (hl_alias()). */
                case 0:
                    if (dev->revision > 0)
                        dev->cr[0] = val;
                    else
                        dev->cr[0] = (val & 0x1f) | mem_conf_cr0[hl_conf_idx()];
                    memmap_state_update(dev);
                    break;

                case 1:
                    if (dev->revision > 0)
                        dev->cr[1] = val;
                    else
                        dev->cr[1] = (val & 0xbf) | mem_conf_cr1[hl_conf_idx()];
                    memmap_state_update(dev);
                    break;

                case 2:
                case 3:
                    dev->cr[dev->cri & 0x07] = val;
                    memmap_state_update(dev);
                    break;

                case 5:
                    if (dev->has_sleep)
                        dev->cr[dev->cri & 0x07] = val;
                    else
                        dev->cr[dev->cri & 0x07] = val & 0x0f;
                    memmap_state_update(dev);
                    break;

                case 4:
                    dev->cr[4] = (dev->cr[4] & 0xf0) | (val & 0x0f);
                    memmap_state_update(dev);
                    break;

                case 6:
                    if (dev->revision == 8) {
                        dev->cr[6] = val;
                        memmap_state_update(dev);
                    }
                    break;

                default:
                    break;
            }
            break;

        default:
            break;
    }
}

static void
hl_writew(uint16_t addr, uint16_t val, void *priv)
{
    headland_t *dev = (headland_t *) priv;

    headland_log(dev->log, "[%04X:%08X] Headland: [W] addr = %04X, val = %04X\n", CS, cpu_state.pc, addr, val);

    switch (addr) {
        case 0x01ec:
            dev->ems_mr[dev->ems_mar & 0x3f].mr = val;
            hl_ems_update(dev, dev->ems_mar & 0x3f);
            if (dev->ems_mar & 0x80)
                dev->ems_mar++;
            break;

        default:
            break;
    }
}

static void
hl_writel(uint16_t addr, uint32_t val, void *priv)
{
    hl_writew(addr, val, priv);
    hl_writew(addr + 2, val >> 16, priv);
}

static uint8_t
hl_read(uint16_t addr, void *priv)
{
    headland_t *dev = (headland_t *) priv;
    uint8_t     ret = 0xff;

    switch (addr) {
        case 0x01ec:
            ret = (uint8_t) dev->ems_mr[dev->ems_mar & 0x3f].mr;
            if (dev->ems_mar & 0x80)
                dev->ems_mar++;
            break;

        case 0x01ed:
            if (dev->has_cri)
                ret = dev->cri;
            break;

        case 0x01ee:
            ret = dev->ems_mar;
            break;

        case 0x01ef:
            switch (dev->cri & 0x07) {
                case 0:
                    ret = (dev->cr[0] & 0x1f) | mem_conf_cr0[hl_conf_idx()];
                    break;

                case 1:
                    ret = (dev->cr[1] & 0xbf) | mem_conf_cr1[hl_conf_idx()];
                    break;

                case 6:
                    if (dev->revision == 8)
                        ret = (dev->cr[6] & 0xfe) | (mem_size > 8192 ? 1 : 0);
                    else
                        ret = 0;
                    break;

                default:
                    ret = dev->cr[dev->cri & 0x07];
                    break;
            }
            break;

        default:
            break;
    }

    headland_log(dev->log, "[%04X:%08X] Headland [R] addr = %04X, val = %02X\n", CS, cpu_state.pc, addr, ret);

    return ret;
}

static uint16_t
hl_readw(uint16_t addr, void *priv)
{
    headland_t *dev = (headland_t *) priv;
    uint16_t    ret = 0xffff;

    switch (addr) {
        case 0x01ec:
            ret = dev->ems_mr[dev->ems_mar & 0x3f].mr | ((dev->cr[4] & 0x80) ? 0xf000 : 0xfc00);
            if (dev->ems_mar & 0x80)
                dev->ems_mar++;
            break;

        default:
            break;
    }

    headland_log(dev->log, "[%04X:%08X] Headland [R] addr = %04X, val = %04X\n", CS, cpu_state.pc, addr, ret);

    return ret;
}

static uint32_t
hl_readl(uint16_t addr, void *priv)
{
    uint32_t ret = 0xffffffff;

    ret = hl_readw(addr, priv);
    ret |= (hl_readw(addr + 2, priv) << 16);

    return ret;
}

static uint8_t
mem_read_b(uint32_t addr, void *priv)
{
    headland_mr_t *mr  = (headland_mr_t *) priv;
    headland_t    *dev = mr->headland;
    uint8_t        ret = 0xff;

    addr = get_addr(dev, addr, mr);
    if (addr < (mem_size << 10))
        ret = ram[addr];

    return ret;
}

static uint16_t
mem_read_w(uint32_t addr, void *priv)
{
    headland_mr_t *mr  = (headland_mr_t *) priv;
    headland_t    *dev = mr->headland;
    uint16_t       ret = 0xffff;

    addr = get_addr(dev, addr, mr);
    if (addr < (mem_size << 10))
        ret = *(uint16_t *) &ram[addr];

    return ret;
}

static uint32_t
mem_read_l(uint32_t addr, void *priv)
{
    headland_mr_t *mr  = (headland_mr_t *) priv;
    headland_t    *dev = mr->headland;
    uint32_t       ret = 0xffffffff;

    addr = get_addr(dev, addr, mr);
    if (addr < (mem_size << 10))
        ret = *(uint32_t *) &ram[addr];

    return ret;
}

static void
mem_write_b(uint32_t addr, uint8_t val, void *priv)
{
    headland_mr_t *mr  = (headland_mr_t *) priv;
    headland_t    *dev = mr->headland;

    addr = get_addr(dev, addr, mr);
    if (addr < (mem_size << 10))
        ram[addr] = val;
}

static void
mem_write_w(uint32_t addr, uint16_t val, void *priv)
{
    headland_mr_t *mr  = (headland_mr_t *) priv;
    headland_t    *dev = mr->headland;

    addr = get_addr(dev, addr, mr);
    if (addr < (mem_size << 10))
        *(uint16_t *) &ram[addr] = val;
}

static void
mem_write_l(uint32_t addr, uint32_t val, void *priv)
{
    headland_mr_t *mr  = (headland_mr_t *) priv;
    headland_t    *dev = mr->headland;

    addr = get_addr(dev, addr, mr);
    if (addr < (mem_size << 10))
        *(uint32_t *) &ram[addr] = val;
}

static void
headland_close(void *priv)
{
    headland_t *dev = (headland_t *) priv;

    if (dev->log != NULL) {
        log_close(dev->log);
        dev->log = NULL;
    }

    free(dev);
}

static void *
headland_init(const device_t *info)
{
    headland_t *dev;
    int         ht386 = 0;

    dev = (headland_t *) calloc(1, sizeof(headland_t));

    dev->has_cri   = (info->local & HEADLAND_HAS_CRI);
    dev->has_sleep = (info->local & HEADLAND_HAS_SLEEP);
    dev->revision  = info->local & HEADLAND_REV_MASK;

    if (dev->revision > 0)
        ht386 = 1;

    dev->cr[0] = 0x04;
    dev->cr[4] = dev->revision << 4;

    /* The bank bits start as the installed layout, as they read. */
    if (dev->revision > 0) {
        dev->cr[0] |= mem_conf_cr0[hl_conf_idx()];
        dev->cr[1] = mem_conf_cr1[hl_conf_idx()];
        if (dev->revision == 8)
            dev->cr[6] = (mem_size > 8192) ? 1 : 0;
    }

    if (ht386)
        device_add(&port_92_inv_device);

    io_sethandler(0x01ec, 4,
                  hl_read, hl_readw, hl_readl, hl_write, hl_writew, hl_writel, dev);

    dev->null_mr.valid    = 0;
    dev->null_mr.mr       = 0xff;
    dev->null_mr.headland = dev;

    for (uint8_t i = 0; i < 64; i++) {
        dev->ems_mr[i].valid    = 1;
        dev->ems_mr[i].mr       = 0x00;
        dev->ems_mr[i].headland = dev;
    }

    dev->log = log_open("Headland");

    /* Turn off mem.c mappings. */
    mem_mapping_disable(&ram_low_mapping);
    mem_mapping_disable(&ram_mid_mapping);
    mem_mapping_disable(&ram_high_mapping);

    mem_mapping_add(&dev->low_mapping, 0, 0x40000,
                    mem_read_b, mem_read_w, mem_read_l,
                    mem_write_b, mem_write_w, mem_write_l,
                    ram, MEM_MAPPING_INTERNAL, &dev->null_mr);

    if (mem_size > 640) {
        mem_mapping_add(&dev->mid_mapping, 0xa0000, 0x60000,
                        mem_read_b, mem_read_w, mem_read_l,
                        mem_write_b, mem_write_w, mem_write_l,
                        ram + 0xa0000, MEM_MAPPING_INTERNAL, &dev->null_mr);
        mem_mapping_disable(&dev->mid_mapping);
    }

    if (mem_size > 1024) {
        mem_mapping_add(&dev->high_mapping, 0x100000, ((mem_size - 1024) * 1024),
                        mem_read_b, mem_read_w, mem_read_l,
                        mem_write_b, mem_write_w, mem_write_l,
                        ram + 0x100000, MEM_MAPPING_INTERNAL, &dev->null_mr);
        mem_mapping_enable(&dev->high_mapping);
    }

    for (uint8_t i = 0; i < 24; i++) {
        mem_mapping_add(&dev->upper_mapping[i],
                        0x40000 + (i << 14), 0x4000,
                        mem_read_b, mem_read_w, mem_read_l,
                        mem_write_b, mem_write_w, mem_write_l,
                        mem_size > (256 + (i << 4)) ? (ram + 0x40000 + (i << 14)) : NULL,
                        MEM_MAPPING_INTERNAL, &dev->null_mr);
        mem_mapping_enable(&dev->upper_mapping[i]);
    }

    mem_mapping_add(&dev->shadow_mapping[0],
                    0xe0000, 0x20000,
                    mem_read_b, mem_read_w, mem_read_l,
                    mem_write_b, mem_write_w, mem_write_l,
                    ((mem_size << 10) > 0xe0000) ? (ram + 0xe0000) : NULL,
                    MEM_MAPPING_INTERNAL, &dev->null_mr);
    mem_mapping_disable(&dev->shadow_mapping[0]);

    mem_mapping_add(&dev->shadow_mapping[1],
                    0xfe0000, 0x20000,
                    mem_read_b, mem_read_w, mem_read_l,
                    mem_write_b, mem_write_w, mem_write_l,
                    ((mem_size << 10) > 0xe0000) ? (ram + 0xe0000) : NULL,
                    MEM_MAPPING_INTERNAL, &dev->null_mr);
    mem_mapping_disable(&dev->shadow_mapping[1]);

    for (uint8_t i = 0; i < 64; i++) {
        dev->ems_mr[i].mr = 0x00;
        mem_mapping_add(&dev->ems_mapping[i],
                        ((i & 31) + ((i & 31) >= 24 ? 24 : 16)) << 14, 0x04000,
                        mem_read_b, mem_read_w, mem_read_l,
                        mem_write_b, mem_write_w, mem_write_l,
                        ram + (((i & 31) + ((i & 31) >= 24 ? 24 : 16)) << 14),
                        MEM_MAPPING_INTERNAL, &dev->ems_mr[i]);
        mem_mapping_disable(&dev->ems_mapping[i]);
    }

    memmap_state_update(dev);

    return dev;
}

const device_t headland_gc10x_device = {
    .name          = "Headland GC101/102/103",
    .internal_name = "headland_gc10x",
    .flags         = 0,
    .local         = HEADLAND_GC103,
    .init          = headland_init,
    .close         = headland_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t headland_gc113_device = {
    .name          = "Headland GC101/102/113",
    .internal_name = "headland_gc113",
    .flags         = 0,
    .local         = HEADLAND_GC113,
    .init          = headland_init,
    .close         = headland_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t headland_ht18a_device = {
    .name          = "Headland HT18 Rev. A",
    .internal_name = "headland_ht18a",
    .flags         = 0,
    .local         = HEADLAND_HT18_A,
    .init          = headland_init,
    .close         = headland_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t headland_ht18b_device = {
    .name          = "Headland HT18 Rev. B",
    .internal_name = "headland_ht18b",
    .flags         = 0,
    .local         = HEADLAND_HT18_B,
    .init          = headland_init,
    .close         = headland_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t headland_ht18c_device = {
    .name          = "Headland HT18 Rev. C",
    .internal_name = "headland_ht18c",
    .flags         = 0,
    .local         = HEADLAND_HT18_C,
    .init          = headland_init,
    .close         = headland_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t headland_ht21c_d_device = {
    .name          = "Headland HT21 Rev. C/D",
    .internal_name = "headland_ht21cd",
    .flags         = 0,
    .local         = HEADLAND_HT21_C_D,
    .init          = headland_init,
    .close         = headland_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t headland_ht21e_device = {
    .name          = "Headland HT21 Rev. E",
    .internal_name = "headland_ht21",
    .flags         = 0,
    .local         = HEADLAND_HT21_E,
    .init          = headland_init,
    .close         = headland_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
