/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of the Intel 82815 family Graphics and Memory
 *          Controller Hub (GMCH), device 0 (host-hub interface bridge
 *          and DRAM controller), with, through pci_bridge.c, device 1
 *          (the AGP bridge).
 *
 *          From the 82815 GMCH datasheet (June 2000), chapter 3. The
 *          internal graphics device (device 2) is vid_intel_i81x.c: on
 *          the 82815EP (i815ep_device) there is none -- APCONT's GFX AGP
 *          Select reads 0, the AGP bridge is always there, the capability
 *          register says so; the 82815 (i815e_device) has it, selected by
 *          APCONT bit 0 and GMS (Beige). The 82810 family is
 *          intel_i810.c.
 *
 *          The memory is always decoded as the machine has it (as the
 *          440BX here): the DRAM Row Population registers are stored, the
 *          BIOS sizes the DIMMs from their SPD EEPROMs.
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
#include <beige/agpgart.h>
#include <beige/vid_i81x.h>

/* Beige: the parts (device_t local). */
enum {
    GMCH_I815EP = 0,
    GMCH_I815E
};

typedef struct i815_t {
    uint8_t    pci_slot;
    int        type;
    uint8_t    d_lck;
    uint8_t    regs[256];
    uint8_t    mem_state[256];
    smram_t   *smram_low;  /* the A and B segments */
    smram_t   *smram_tseg; /* TSEG, at the top of memory */
    smram_t   *smram_hseg; /* HSEG, the A and B segments at FEEA0000h */
    agpgart_t *agpgart;
    void      *agp_bridge;
    int        gfx; /* the 82815/815E: internal graphics (device 2) */
    uint32_t   stolen_base; /* the graphics block taken from the CPU's map */
    uint32_t   stolen_size;
} i815_t;

#ifdef ENABLE_I815_LOG
int i815_do_log = ENABLE_I815_LOG;

static void
i815_log(const char *fmt, ...)
{
    va_list ap;

    if (i815_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define i815_log(fmt, ...)
#endif

static void
i815_map(i815_t *dev, uint32_t addr, uint32_t size, int state)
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

/* PAM: a 4-bit field per segment, bit 0 RE, bit 1 WE (3.4.20). */
static void
i815_pam(i815_t *dev, uint8_t reg, uint8_t val)
{
    static const uint32_t seg[7][2] = {
        { 0x00000, 0xf0000 }, { 0xc0000, 0xc4000 }, { 0xc8000, 0xcc000 }, { 0xd0000, 0xd4000 },
        { 0xd8000, 0xdc000 }, { 0xe0000, 0xe4000 }, { 0xe8000, 0xec000 }
    };
    const int i = reg - 0x59;

    if (i == 0) {
        /* PAM0: bits 3:0 reserved, 7:4 the F segment. */
        val &= 0x30;
        if ((dev->regs[reg] ^ val) & 0x30) {
            i815_map(dev, 0xf0000, 0x10000, val >> 4);
            shadowbios = !!(val & 0x10);
        }
    } else {
        val &= 0x33;
        if ((dev->regs[reg] ^ val) & 0x03)
            i815_map(dev, seg[i][0], 0x04000, val & 0x03);
        if ((dev->regs[reg] ^ val) & 0x30)
            i815_map(dev, seg[i][1], 0x04000, val >> 4);
    }

    dev->regs[reg] = val;
}

/* SMRAM (70h, 3.4.21): LSMM (bits 3:2) maps the A and B segments, USMM (bits
   5:4) TSEG at the top of memory (512 KB or 1 MB) and HSEG, the A and B
   segments seen at FEEA0000h-FEEBFFFFh while LSMM is 00. */
static void
i815_smram_phase0(i815_t *dev)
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
i815_smram_phase1(i815_t *dev)
{
    const uint8_t reg  = dev->regs[0x70];
    const uint8_t lsmm = (reg >> 2) & 0x03;
    const uint8_t usmm = (reg >> 4) & 0x03;
    uint32_t      tom  = mem_size << 10;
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

/* APBASE (10h) with APSIZE (B4h) bit 3: 32 MB (bit 25 read/write) or the
   default 64 MB; ATTBASE (B8h); APCONT (51h) bit 1, the global enable. */
static void
i815_aperture(i815_t *dev)
{
    uint32_t bar;
    uint32_t size = (dev->regs[0xb4] & 0x08) ? 0x02000000 : 0x04000000;

    bar = (dev->regs[0x13] << 24) | (dev->regs[0x12] << 16);
    bar &= ~(size - 1);
    dev->regs[0x12] = (bar >> 16) & 0xff;
    dev->regs[0x13] = (bar >> 24) & 0xff;

    if (dev->agpgart == NULL)
        return;

    agpgart_set_aperture(dev->agpgart, bar, size, !!(dev->regs[0x51] & 0x02));
    agpgart_set_gart(dev->agpgart, ((uint32_t) dev->regs[0xb9] << 8) | ((uint32_t) dev->regs[0xba] << 16) |
                                   ((uint32_t) dev->regs[0xbb] << 24));
}

/* FDHC (58h) bit 7: the 15-16 MB hole, passed on to the hub interface. */
static void
i815_hole(uint8_t old_val, uint8_t new_val)
{
    if (!((old_val ^ new_val) & 0x80) || ((mem_size << 10) <= 0x00f00000))
        return;

    if (new_val & 0x80)
        mem_set_mem_state_both(0x00f00000, 0x00100000, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
    else
        mem_set_mem_state_both(0x00f00000, 0x00100000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
}

/* Beige: the internal graphics device (the 815E's device 2). GFX AGP Select
   (APCONT bit 0) hides the AGP bridge; device 2 is there with GMS (SMRAM
   bits 7:6) not 00, its VGA block "stolen" below TSEG (3.4.21: "Graphics
   memory is stolen AFTER TSEG memory"); MISCC bit 0 is the 32 MB GTT window. */
static void
i815_gfx_update(i815_t *dev)
{
    const int     gfx_mode = dev->gfx && (dev->regs[0x51] & 0x01);
    const uint8_t gms      = dev->regs[0x70] >> 6;
    const uint8_t usmm     = (dev->regs[0x70] >> 4) & 0x03;
    uint32_t      tom      = mem_size << 10;
    uint32_t      size;

    if (!dev->gfx)
        return;

    if (dev->agp_bridge)
        pci_bridge_set_hidden(dev->agp_bridge, gfx_mode);

    if (usmm >= 0x02)
        tom -= (usmm == 0x03) ? 0x00100000 : 0x00080000;
    size = (gms == 0x03) ? 0x00100000 : ((gms == 0x02) ? 0x00080000 : 0);
    if (!gfx_mode)
        size = 0;

    /* The stolen block is the graphics device's: processor and hub accesses
       there no longer reach DRAM (3.4.21), so the BIOS's memory sizing finds
       it gone and leaves it out of the map it gives the OS. */
    if ((dev->stolen_size != size) || (dev->stolen_base != (tom - size))) {
        if (dev->stolen_size) {
            mem_set_mem_state_both(dev->stolen_base, dev->stolen_size,
                                   MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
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

    i81x_gmch_update(gfx_mode && (gms != 0x00), tom - size, size, dev->regs[0x72] & 0x01);
}

static void
i815_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    i815_t  *dev  = (i815_t *) priv;
    uint8_t *regs = dev->regs;

    if (func > 0)
        return;

    i815_log("i815: write %02X = %02X\n", addr, val);

    switch (addr) {
        case 0x04:
            /* PCICMD: only SERR Enable (bit 8) is implemented. */
            break;
        case 0x05:
            regs[0x05] = val & 0x01;
            break;
        case 0x07:
            regs[0x07] &= ~(val & 0x30);
            break;
        case 0x12:
            regs[0x12] = val & 0x02;
            i815_aperture(dev);
            break;
        case 0x13:
            regs[0x13] = val & 0xfc;
            i815_aperture(dev);
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* SVID/SID: write once. */
            if (!(dev->d_lck & 0x80))
                regs[addr] = val;
            if (addr == 0x2f)
                dev->d_lck |= 0x80;
            break;
        case 0x50:
            /* GMCHCFG: bit 4 (local memory frequency) is reserved on parts
               without internal graphics. */
            regs[0x50] = val & 0xcc;
            break;
        case 0x51:
            /* APCONT: GFX AGP Select (bit 0) only with internal graphics,
               read-only once its lock (bit 2) is set; the lock is write-once. */
            if (dev->gfx && !(regs[0x51] & 0x04))
                regs[0x51] = (regs[0x51] & 0x04) | (val & 0x07);
            else
                regs[0x51] = (regs[0x51] & 0x05) | (val & 0x06);
            i815_aperture(dev);
            i815_gfx_update(dev);
            break;
        case 0x52:
        case 0x54:
            /* DRP/DRP2: read-only once D_LCK is set. */
            if (!(regs[0x70] & 0x02))
                regs[addr] = (addr == 0x54) ? (val & 0x0f) : val;
            break;
        case 0x53:
            regs[0x53] = val & 0xf7;
            break;
        case 0x58:
            i815_hole(regs[0x58], val & 0x80);
            regs[0x58] = val & 0x80;
            break;
        case 0x59:
        case 0x5a:
        case 0x5b:
        case 0x5c:
        case 0x5d:
        case 0x5e:
        case 0x5f:
            i815_pam(dev, addr, val);
            break;
        case 0x70:
            i815_smram_phase0(dev);
            if (regs[0x70] & 0x02) {
                /* D_LCK: GMS, USMM, D_LCK and LSMM's high bit are read-only;
                   LSMM's low bit is writable only with the high bit set. */
                if (regs[0x70] & 0x08)
                    regs[0x70] = (regs[0x70] & ~0x04) | (val & 0x04);
            } else
                regs[0x70] = (regs[0x70] & 0x01) | (val & (dev->gfx ? 0xfe : 0x3e));
            /* GMS (bits 7:6): only with internal graphics. */
            regs[0x70] &= ~(val & 0x01); /* E_SMERR: write 1 to clear */
            i815_smram_phase1(dev);
            i815_gfx_update(dev);
            break;
        case 0x72:
            if (!(regs[0x72] & 0x08))
                regs[0x72] = val & 0xfb;
            else
                regs[0x72] = (regs[0x72] & 0xf8) | (val & 0x03);
            i815_gfx_update(dev);
            break;
        case 0x73:
            regs[0x73] = val & 0xa8;
            break;
        case 0x8c:
        case 0x8d:
        case 0x8e:
        case 0x8f:
        case 0x90:
        case 0x91:
        case 0x92:
        case 0x93:
        case 0x94:
        case 0x95:
        case 0x98:
        case 0x99:
        case 0x9a:
        case 0x9b:
        case 0x9c:
        case 0x9d:
        case 0x9e:
        case 0x9f:
            /* Buffer strength, RCOMP and DLL controls: stored. */
            regs[addr] = val;
            break;
        case 0xa8:
            /* AGPCMD: rate (bits 2:0), AGP enable (8), SBA enable (9). */
            regs[0xa8] = val & 0x07;
            break;
        case 0xa9:
            regs[0xa9] = val & 0x03;
            break;
        case 0xb0:
            regs[0xb0] = val & 0x81;
            break;
        case 0xb4:
            regs[0xb4] = val & 0x08;
            i815_aperture(dev);
            break;
        case 0xb8:
            break;
        case 0xb9:
            regs[0xb9] = val & 0xf0;
            i815_aperture(dev);
            break;
        case 0xba:
        case 0xbb:
            regs[addr] = val;
            i815_aperture(dev);
            break;
        case 0xbc:
        case 0xbd:
            regs[addr] = val & 0xf8;
            break;
        case 0xbe:
            regs[0xbe] = (regs[0xbe] & 0x08) | (val & 0x20);
            break;
        case 0xcb:
            regs[0xcb] = val & 0x3f;
            break;
        default:
            break;
    }
}

static uint8_t
i815_read(int func, int addr, UNUSED(int len), void *priv)
{
    const i815_t *dev = (i815_t *) priv;

    if (func > 0)
        return 0xff;

    /* In GFX mode the AGP registers of device 0 read 0 (APBASE, the AGP
       capability, AGPCTRL, APSIZE, ATTBASE), and CAPID ends the list. */
    if (dev->gfx && (dev->regs[0x51] & 0x01)) {
        if (((addr >= 0x10) && (addr <= 0x13)) || ((addr >= 0xa0) && (addr <= 0xbb)))
            return 0x00;
        if (addr == 0x89)
            return 0x00;
    }

    return dev->regs[addr];
}

/* The 810's power-on defaults (290656 Table 3; 290676 Table 3). */
static void
i815_reset(void *priv)
{
    i815_t *dev = (i815_t *) priv;

    for (uint8_t i = 0x59; i <= 0x5f; i++)
        i815_pam(dev, i, 0x00);

    i815_hole(dev->regs[0x58], 0x00);
    dev->regs[0x58] = 0x00;

    i815_smram_phase0(dev);
    dev->regs[0x70] = 0x00;
    i815_smram_phase1(dev);

    dev->regs[0x50] = 0x40 | ((cpu_busspeed > 100000000) ? 0x04 : 0x00);
    dev->regs[0x51] = 0x00;
    dev->regs[0x52] = dev->regs[0x53] = dev->regs[0x54] = 0x00;
    dev->regs[0x72] = dev->regs[0x73] = 0x00;
    dev->regs[0xa8] = dev->regs[0xa9] = 0x00;
    dev->regs[0xb0] = 0x00;
    dev->regs[0xb4] = 0x00;
    dev->regs[0xb8] = dev->regs[0xb9] = dev->regs[0xba] = dev->regs[0xbb] = 0x00;
    dev->regs[0x10] = 0x08;
    dev->regs[0x11] = dev->regs[0x12] = dev->regs[0x13] = 0x00;
    i815_aperture(dev);
    i815_gfx_update(dev);
}

static void
i815_close(void *priv)
{
    i815_t *dev = (i815_t *) priv;

    smram_del(dev->smram_hseg);
    smram_del(dev->smram_tseg);
    smram_del(dev->smram_low);

    free(dev);
}

static void *
i815_init(const device_t *info)
{
    i815_t  *dev  = (i815_t *) calloc(1, sizeof(i815_t));
    uint8_t *regs = dev->regs;

    dev->type = info->local;
    dev->gfx  = (dev->type != GMCH_I815EP);

    dev->smram_low  = smram_add();
    dev->smram_tseg = smram_add();
    dev->smram_hseg = smram_add();

    regs[0x00] = 0x86;
    regs[0x01] = 0x80; /* Intel */
    regs[0x02] = 0x30;
    regs[0x03] = 0x11; /* 82815 */
    regs[0x04] = 0x06;
    regs[0x06] = 0x90;
    regs[0x08] = 0x02; /* A-2 stepping */
    regs[0x0b] = 0x06;
    regs[0x10] = 0x08;
    regs[0x34] = 0x88;
    /* CAPID: 133 MHz and AGP capable; no display cache, no internal graphics
       (the 82815EP). */
    regs[0x88] = 0x09;
    regs[0x89] = 0xa0;
    regs[0x8a] = 0x04;
    regs[0x8b] = 0xa1;
    /* The 82815 (815/815E): internal graphics and the display cache too
       (CAPID F104A009h, 3.4.23). */
    if (dev->gfx)
        regs[0x8b] = 0xf1;
    regs[0x8c] = regs[0x8d] = 0xff;
    regs[0x8e] = regs[0x8f] = regs[0x90] = regs[0x91] = 0xff;
    /* AGP capability: AGP 2.0, 1x/2x/4x, sideband, 32 requests. */
    regs[0xa0] = 0x02;
    regs[0xa2] = 0x20;
    regs[0xa4] = 0x07;
    regs[0xa5] = 0x02;
    regs[0xa7] = 0x1f;
    regs[0xbe] = 0x08; /* AGP VDDQ sensed at 3.3 V */

    /* Memory, PCI and AGP clocks from the FSB: 66, 100 or 133 MHz, PCI at
       33 MHz, AGP at 66 MHz. */
    if (cpu_busspeed > 100000000) {
        cpu_set_pci_speed(cpu_busspeed / 4);
        cpu_set_agp_speed(cpu_busspeed / 2);
    } else if (cpu_busspeed > 66666667) {
        cpu_set_pci_speed(cpu_busspeed / 3);
        cpu_set_agp_speed(cpu_busspeed / 1.5);
    } else {
        cpu_set_pci_speed(cpu_busspeed / 2);
        cpu_set_agp_speed(cpu_busspeed);
    }

    cpu_cache_ext_enabled = 1;
    cpu_update_waitstates();

    pci_add_card(PCI_ADD_NORTHBRIDGE, i815_read, i815_write, dev, &dev->pci_slot);

    dev->agp_bridge = device_add(&i815_agp_device);
    dev->agpgart = device_add(&agpgart_device);

    memset(dev->mem_state, 0xff, sizeof(dev->mem_state));
    for (uint8_t i = 0x59; i <= 0x5f; i++)
        dev->regs[i] = 0xff;
    i815_reset(dev);

    return dev;
}

const device_t i815ep_device = {
    .name          = "Intel 82815EP",
    .internal_name = "i815ep",
    .flags         = DEVICE_PCI,
    .local         = GMCH_I815EP,
    .init          = i815_init,
    .close         = i815_close,
    .reset         = i815_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i815e_device = {
    .name          = "Intel 82815 (815E)",
    .internal_name = "i815e",
    .flags         = DEVICE_PCI,
    .local         = GMCH_I815E,
    .init          = i815_init,
    .close         = i815_close,
    .reset         = i815_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
