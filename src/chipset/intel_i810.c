/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of the Intel 82810, 82810-DC100 and 82810E
 *          Graphics and Memory Controller Hubs (GMCH), device 0
 *          (host-hub interface bridge and DRAM controller). Device 1 is
 *          the internal graphics (vid_intel_i81x.c); there is no AGP.
 *          Device 0 has one PAM byte of 64 KB segments with the D8 and
 *          CD holes and its own DRP encoding; SMRAM, the fixed hole and
 *          the stolen VGA block are as on the 82815 (intel_i815.c).
 *
 *          From the 82810/82810-DC100 GMCH datasheet (290656-002, June
 *          1999) and the 82810E's (290676-002, September 2000), chapters
 *          3 and 4, and their specification updates (290659-003,
 *          290694-003).
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2019-2020 Miran Grca.
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/mem.h>
#include <beige/smram.h>
#include <beige/io.h>
#include <beige/device.h>
#include <beige/pci.h>
#include <beige/plat_unused.h>
#include <beige/chipset.h>
#include <beige/spd.h>
#include <beige/machine.h>
#include <beige/vid_i81x.h>

/* Beige: the parts (device_t local). */
enum {
    GMCH_I810 = 0, /* 82810: 7120h */
    GMCH_I810DC,   /* 82810-DC100: 7122h, the 4 MB display cache */
    GMCH_I810E     /* 82810E: 7124h */
};

typedef struct i810_t {
    uint8_t    pci_slot;
    int        type;
    uint8_t    d_lck;
    uint8_t    regs[256];
    uint8_t    mem_state[256];
    smram_t   *smram_low;  /* the A and B segments */
    smram_t   *smram_tseg; /* TSEG, at the top of memory */
    smram_t   *smram_hseg; /* HSEG, the A and B segments at FEEA0000h */
    uint32_t   tom;         /* Beige: the top of main memory, from DRP */
    uint32_t   stolen_base; /* the graphics block taken from the CPU's map */
    uint32_t   stolen_size;
} i810_t;

#ifdef ENABLE_I810_LOG
int i810_do_log = ENABLE_I810_LOG;

static void
i810_log(const char *fmt, ...)
{
    va_list ap;

    if (i810_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define i810_log(fmt, ...)
#endif

/* Beige: the top of main memory. The DRAM Row Population register (52h,
   290656 3.4.15, Table 4) gives each DIMM's size; once the BIOS has written it, memory
   above the rows it describes is not DRAM (4.1.1.2: "Main DRAM Address
   Region (0010_0000h to Top of Main Memory)"), and TSEG and the graphics
   block are taken from that top. */
static const uint16_t i810_drp_mb[16] = {
    0, 8, 0 /* not in Table 4 */, 16, 16, 24, 32, 32, 48, 64, 64, 96, 128, 128, 192, 256
};

static uint32_t
i810_drp_tom(const i810_t *dev)
{
    const uint32_t ram = mem_size << 10;
    const uint8_t  drp = dev->regs[0x52];
    uint32_t       tom;

    if (!drp)
        return ram;
    tom = ((uint32_t) i810_drp_mb[drp & 0x0f] + i810_drp_mb[drp >> 4]) << 20;
    return (tom && (tom < ram)) ? tom : ram;
}

static void
i810_map(i810_t *dev, uint32_t addr, uint32_t size, int state)
{
    uint32_t base      = addr >> 12;
    int      states[4] = { MEM_READ_EXTANY | MEM_WRITE_EXTANY, MEM_READ_INTERNAL | MEM_WRITE_EXTANY,
                           MEM_READ_EXTANY | MEM_WRITE_INTERNAL, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL };

    state &= 3;
    if (dev->mem_state[base] != state) {
        mem_set_mem_state_both(addr, size, states[state]);
        dev->mem_state[base] = state;
        flushmmucache_nopc();
        mem_invalidate_range(addr, addr + size - 1);
    }
}

/* SMRAM (70h, 3.4.18): LSMM (bits 3:2) maps the A and B segments, USMM
   (bits 5:4) TSEG at the top of memory (512 KB or 1 MB) and HSEG, the A
   and B segments seen at FEEA0000h-FEEBFFFFh while LSMM is 00. */
static void
i810_smram_phase0(i810_t *dev)
{
    if (smram_enabled(dev->smram_tseg)) {
        /* Give the stolen block back to normal mode while it is remapped. */
        mem_set_mem_state_smm(dev->smram_tseg->ram_base, dev->smram_tseg->size,
                              MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
    }

    smram_disable(dev->smram_low);
    smram_disable(dev->smram_tseg);
    smram_disable(dev->smram_hseg);
}

static void
i810_smram_phase1(i810_t *dev)
{
    const uint8_t reg  = dev->regs[0x70];
    const uint8_t lsmm = (reg >> 2) & 0x03;
    const uint8_t usmm = (reg >> 4) & 0x03;
    uint32_t      tom  = i810_drp_tom(dev);
    uint32_t      size;

    switch (lsmm) {
        case 0x01:
            /* The AB segment as general system RAM: anyone reads and writes it. */
            smram_enable(dev->smram_low, 0x000a0000, 0x000a0000, 0x20000, 1, 1);
            break;
        case 0x02:
            /* SMM code reads only: data goes to the hub interface. */
            smram_enable(dev->smram_low, 0x000a0000, 0x000a0000, 0x20000, 0, 1);
            mem_set_mem_state_smram_ex(1, 0x000a0000, 0x20000, 0x02);
            break;
        case 0x03:
            smram_enable(dev->smram_low, 0x000a0000, 0x000a0000, 0x20000, 0, 1);
            break;
        default:
            break;
    }

    if (usmm >= 0x02) {
        size = (usmm == 0x03) ? 0x00100000 : 0x00080000;
        tom -= size;
        smram_enable(dev->smram_tseg, tom, tom, size, 0, 1);
        mem_set_mem_state_smm(tom, size, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
    }

    if ((usmm != 0x00) && (lsmm == 0x00))
        smram_enable(dev->smram_hseg, 0xfeea0000, 0x000a0000, 0x20000, 0, 1);

    flushmmucache();
}

/* FDHC (58h) bit 7: the 15-16 MB hole, passed on to the hub interface. */
static void
i810_hole(uint8_t old_val, uint8_t new_val)
{
    if (!((old_val ^ new_val) & 0x80) || ((mem_size << 10) <= 0x00f00000))
        return;

    if (new_val & 0x80)
        mem_set_mem_state_both(0x00f00000, 0x00100000, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
    else
        mem_set_mem_state_both(0x00f00000, 0x00100000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
}

/* Beige: the internal graphics device (device 1). It is on whenever GMS
   (SMRAM bits 7:6) is not 00 (290656 3.4.18: "01 = Reserved", but "when
   this field is non-zero, the graphics device ... and all of its memory
   and I/O functions are enabled" with 0, 512 KB or 1 MB of memory); its
   VGA block is "stolen" below TSEG (3.4.18: graphics memory is taken
   after TSEG memory); MISCC bit 0 is the 32 MB GTT window. */
static void
i810_gfx_update(i810_t *dev)
{
    const uint8_t gms  = dev->regs[0x70] >> 6;
    const uint8_t usmm = (dev->regs[0x70] >> 4) & 0x03;
    uint32_t      tom  = i810_drp_tom(dev);
    uint32_t      size;

    if (usmm >= 0x02)
        tom -= (usmm == 0x03) ? 0x00100000 : 0x00080000;
    size = (gms == 0x03) ? 0x00100000 : ((gms == 0x02) ? 0x00080000 : 0);

    /* The stolen block is the graphics device's: processor and hub accesses
       there no longer reach DRAM (3.4.18), so the BIOS's memory sizing finds
       it gone and leaves it out of the map it gives the OS. */
    if ((dev->stolen_size != size) || (dev->stolen_base != (tom - size))) {
        if (dev->stolen_size) {
            /* Back to DRAM, or to the hub when DRP has moved the top of
               memory below it. */
            const int above = (dev->stolen_base >= dev->tom);

            mem_set_mem_state_both(dev->stolen_base, dev->stolen_size,
                                   above ? (MEM_READ_EXTANY | MEM_WRITE_EXTANY) : (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL));
            mem_invalidate_range(dev->stolen_base, dev->stolen_base + dev->stolen_size - 1);
        }
        dev->stolen_base = tom - size;
        dev->stolen_size = size;
        if (size) {
            mem_set_mem_state_both(dev->stolen_base, size, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
            mem_invalidate_range(dev->stolen_base, dev->stolen_base + size - 1);
        }
        flushmmucache();
    }

    i81x_gmch_update(gms != 0x00, tom - size, size, dev->regs[0x72] & 0x01);
}

static void
i810_tom_update(i810_t *dev)
{
    const uint32_t ram = mem_size << 10;
    const uint32_t tom = i810_drp_tom(dev);

    if (tom == dev->tom)
        return;
    if (dev->tom < ram)
        mem_set_mem_state_both(dev->tom, ram - dev->tom, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
    dev->tom = tom;
    if (tom < ram)
        mem_set_mem_state_both(tom, ram - tom, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
    mem_invalidate_range(0x00100000, ram - 1);
    flushmmucache();
}

/* PAMR (51h, 290656 3.4.14): a 2-bit field per 64 KB segment C, D, E and F,
   01 read-only, 10 write-only, 11 read/write (bit 0 reads, bit 1 writes
   DRAM, as the 815's RE/WE). GMCHCFG (50h, 3.4.13) takes the D8 hole
   (D8000h-DFFFFh, D8HEN, bit 1) or the CD hole (DC000h-DFFFFh, CDHEN, bit
   0) to the ICH whatever PAM says. */
static void
i810_pam(i810_t *dev)
{
    const uint8_t pam = dev->regs[0x51];
    const uint8_t cfg = dev->regs[0x50];

    for (uint32_t addr = 0xc0000; addr < 0x100000; addr += 0x4000) {
        int state = (pam >> (((addr - 0xc0000) >> 16) << 1)) & 0x03;

        if ((addr >= 0xd8000) && (addr < 0xe0000) && (cfg & 0x02))
            state = 0;
        if ((addr >= 0xdc000) && (addr < 0xe0000) && (cfg & 0x01))
            state = 0;
        i810_map(dev, addr, 0x4000, state);
    }
    shadowbios = !!(pam & 0x40);
}

static void
i810_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    i810_t  *dev  = (i810_t *) priv;
    uint8_t *regs = dev->regs;

    if (func > 0)
        return;

    i810_log("i810: write %02X = %02X\n", addr, val);

    switch (addr) {
        case 0x05:
            /* PCICMD: SERR Enable (bit 8) alone (3.4.3). */
            regs[0x05] = val & 0x01;
            break;
        case 0x07:
            /* PCISTS: SSE, RMAS and RTAS write 1 to clear (3.4.4). */
            regs[0x07] &= ~(val & 0x70);
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* SVID/SID: write once (3.4.10-11). */
            if (!(dev->d_lck & 0x80))
                regs[addr] = val;
            if (addr == 0x2f)
                dev->d_lck |= 0x80;
            break;
        case 0x50:
            /* GMCHCFG: CLT (6), DPCP (3), D8HEN (1), CDHEN (0); the 82810E's
               LMFS (4) too (290676 3.4.13). Bit 5 is reserved and reads its
               default, 1. */
            regs[0x50] = (regs[0x50] & 0x20) | (val & ((dev->type == GMCH_I810E) ? 0x5b : 0x4b));
            i810_pam(dev);
            break;
        case 0x51:
            regs[0x51] = val;
            i810_pam(dev);
            break;
        case 0x52:
            /* DRP: read-only once D_LCK is set (3.4.15). */
            if (!(regs[0x70] & 0x02)) {
                regs[0x52] = val;
                i810_smram_phase0(dev);
                i810_smram_phase1(dev);
                i810_tom_update(dev);
                i810_gfx_update(dev);
            }
            break;
        case 0x53:
            /* DRAMT (3.4.16): stored. */
            regs[0x53] = val;
            break;
        case 0x58:
            /* FDHC: HEN (bit 7), the 15-16 MB hole (3.4.17). */
            i810_hole(regs[0x58], val & 0x80);
            regs[0x58] = val & 0x80;
            break;
        case 0x70:
            /* SMRAM (3.4.18). */
            i810_smram_phase0(dev);
            if (regs[0x70] & 0x02) {
                if (regs[0x70] & 0x08)
                    regs[0x70] = (regs[0x70] & ~0x04) | (val & 0x04);
            } else
                regs[0x70] = (regs[0x70] & 0x01) | (val & 0xfe);
            regs[0x70] &= ~(val & 0x01); /* E_SMERR: write 1 to clear */
            i810_smram_phase1(dev);
            i810_gfx_update(dev);
            break;
        case 0x72:
            /* MISCC (3.4.19): the power throttle controls (7:4) and P_LCK
               (3) read-only once P_LCK is set; bits 2:1 reserved; bit 0 the
               32 MB graphics window. */
            if (!(regs[0x72] & 0x08))
                regs[0x72] = val & 0xf9;
            else
                regs[0x72] = (regs[0x72] & 0xf8) | (val & 0x01);
            i810_gfx_update(dev);
            break;
        case 0x80:
            /* MISCC2 (3.4.20): Palette Load Select (2), the instruction
               parser's clock gating (1); the 82810E's text immediate blits
               (6) and its reserved bit 7 too (290676 3.4.20). */
            regs[0x80] = val & ((dev->type == GMCH_I810E) ? 0xc6 : 0x06);
            break;
        case 0x92:
        case 0x93:
            /* BUFF_SC (3.4.21): stored. */
            regs[addr] = val;
            break;
        default:
            break;
    }
}

static uint8_t
i810_read(int func, int addr, UNUSED(int len), void *priv)
{
    const i810_t *dev = (i810_t *) priv;

    if (func > 0)
        return 0xff;

    return dev->regs[addr];
}

/* The power-on defaults (290656 Table 3; 290676 Table 3). */
static void
i810_reset(void *priv)
{
    i810_t *dev = (i810_t *) priv;

    dev->regs[0x04] = 0x06;
    dev->regs[0x05] = 0x00;
    dev->regs[0x06] = 0x80;
    dev->regs[0x07] = 0x00;
    dev->regs[0x50] = 0x60;
    dev->regs[0x51] = 0x00;
    i810_pam(dev);
    i810_hole(dev->regs[0x58], 0x00);
    dev->regs[0x58] = 0x00;
    i810_smram_phase0(dev);
    dev->regs[0x70] = 0x00;
    /* DRP is cleared after TSEG is gone: no SMRAM is mapped while TOM
       moves. */
    dev->regs[0x52] = 0x00;
    i810_tom_update(dev);
    i810_smram_phase1(dev);
    dev->regs[0x53] = (dev->type == GMCH_I810E) ? 0x00 : 0x08;
    dev->regs[0x72] = dev->regs[0x73] = 0x00;
    dev->regs[0x80] = 0x00;
    dev->regs[0x92] = dev->regs[0x93] = 0xff;
    i810_gfx_update(dev);
}

static void
i810_close(void *priv)
{
    i810_t *dev = (i810_t *) priv;

    smram_del(dev->smram_hseg);
    smram_del(dev->smram_tseg);
    smram_del(dev->smram_low);

    free(dev);
}

static void *
i810_init(const device_t *info)
{
    static const uint16_t did[3] = { 0x7120, 0x7122, 0x7124 };

    i810_t  *dev  = (i810_t *) calloc(1, sizeof(i810_t));
    uint8_t *regs = dev->regs;

    dev->type = info->local;
    dev->tom  = mem_size << 10;

    dev->smram_low  = smram_add();
    dev->smram_tseg = smram_add();
    dev->smram_hseg = smram_add();

    regs[0x00] = 0x86;
    regs[0x01] = 0x80; /* Intel */
    regs[0x02] = did[dev->type] & 0xff;
    regs[0x03] = did[dev->type] >> 8;
    /* The A3 stepping, the last of each (290659-003, 290694-003:
       "Component Identification via Programming Interface"). */
    regs[0x08] = 0x03;
    regs[0x0b] = 0x06;

    /* 66 or 100 MHz host bus (the G23 strap, 290656 2.10), 133 MHz on
       the 82810E (290676); the memory runs at 100 MHz (4.3.1), PCI at
       33 MHz behind the ICH. */
    if (cpu_busspeed > 100000000)
        cpu_set_pci_speed(cpu_busspeed / 4);
    else if (cpu_busspeed > 66666667)
        cpu_set_pci_speed(cpu_busspeed / 3);
    else
        cpu_set_pci_speed(cpu_busspeed / 2);

    cpu_cache_ext_enabled = 1;
    cpu_update_waitstates();

    pci_add_card(PCI_ADD_NORTHBRIDGE, i810_read, i810_write, dev, &dev->pci_slot);

    memset(dev->mem_state, 0xff, sizeof(dev->mem_state));
    i810_reset(dev);

    return dev;
}

const device_t i810_device = {
    .name          = "Intel 82810",
    .internal_name = "i810",
    .flags         = DEVICE_PCI,
    .local         = GMCH_I810,
    .init          = i810_init,
    .close         = i810_close,
    .reset         = i810_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i810dc_device = {
    .name          = "Intel 82810-DC100",
    .internal_name = "i810dc",
    .flags         = DEVICE_PCI,
    .local         = GMCH_I810DC,
    .init          = i810_init,
    .close         = i810_close,
    .reset         = i810_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i810e_device = {
    .name          = "Intel 82810E",
    .internal_name = "i810e",
    .flags         = DEVICE_PCI,
    .local         = GMCH_I810E,
    .init          = i810_init,
    .close         = i810_close,
    .reset         = i810_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
