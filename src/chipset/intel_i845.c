/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of the Intel 82845 Memory Controller Hub (MCH)
 *          for SDR SDRAM: device 0 (host-hub interface bridge and DRAM
 *          controller) and, through pci_bridge.c, device 1 (the AGP bridge).
 *
 *          From the 82845 MCH for SDR datasheet (290725-002), chapter 3.
 *          The memory is always decoded as the machine has it: the DRAM
 *          Row Boundary/Attribute, timing and controller mode registers are
 *          stored, the BIOS sizes the DIMMs from their SPD EEPROMs, and the
 *          special SDRAM command modes (DRC SMS) do not change what the
 *          processor reads. Error detection is not implemented: ERRSTS
 *          never sets, there is no ECC, and ESMRAMC's E_SMERR never
 *          sets. The memory-mapped register space (3.4) is not
 *          implemented either: its BAR (14h) is invisible, reading 0
 *          and ignoring writes, so nothing can reach the space. SKPD
 *          (3.5.39) has no effect on the MCH and does not make the BAR
 *          visible.
 *
 * Authors: Beige contributors.
 *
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

typedef struct i845_t {
    uint8_t    pci_slot;
    uint8_t    svid_lck;
    uint8_t    regs[256];
    uint8_t    mem_state[256];
    smram_t   *smram_low;  /* the A and B segments */
    smram_t   *smram_tseg; /* TSEG, at the top of memory */
    smram_t   *smram_hseg; /* the A and B segments at FEDA0000h */
    agpgart_t *agpgart;
} i845_t;

#ifdef ENABLE_I845_LOG
int i845_do_log = ENABLE_I845_LOG;

static void
i845_log(const char *fmt, ...)
{
    va_list ap;

    if (i845_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define i845_log(fmt, ...)
#endif

/* PAM: a 4-bit field per segment, bit 0 RE, bit 1 WE (3.5.21). */
static void
i845_map(i845_t *dev, uint32_t addr, uint32_t size, int state)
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

static void
i845_pam(i845_t *dev, uint8_t reg, uint8_t val)
{
    static const uint32_t seg[7][2] = {
        { 0x00000, 0xf0000 }, { 0xc0000, 0xc4000 }, { 0xc8000, 0xcc000 }, { 0xd0000, 0xd4000 },
        { 0xd8000, 0xdc000 }, { 0xe0000, 0xe4000 }, { 0xe8000, 0xec000 }
    };
    const int i = reg - 0x90;

    if (i == 0) {
        /* PAM0: bits 3:0 reserved, 5:4 the F segment. */
        val &= 0x30;
        if ((dev->regs[reg] ^ val) & 0x30) {
            i845_map(dev, 0xf0000, 0x10000, val >> 4);
            shadowbios = !!(val & 0x10);
        }
    } else {
        val &= 0x33;
        if ((dev->regs[reg] ^ val) & 0x03)
            i845_map(dev, seg[i][0], 0x04000, val & 0x03);
        if ((dev->regs[reg] ^ val) & 0x30)
            i845_map(dev, seg[i][1], 0x04000, val >> 4);
    }

    dev->regs[reg] = val;
}

/* SMRAM (9Dh, 3.5.23) and ESMRAMC (9Eh, 3.5.24): with G_SMRAME the A and B
   segments are SMRAM (D_OPEN shows them outside SMM, D_CLS hides them from
   SMM data accesses); H_SMRAME moves them to FEDA0000h-FEDBFFFFh instead;
   TSEG_EN takes 128 KB-1 MB from the top of memory for SMM alone. */
static void
i845_smram_phase0(i845_t *dev)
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
i845_smram_phase1(i845_t *dev)
{
    const uint8_t smram   = dev->regs[0x9d];
    const uint8_t esmramc = dev->regs[0x9e];
    uint32_t      tom     = (mem_size << 10);
    uint32_t      size;

    if (smram & 0x08) {
        if (esmramc & 0x80)
            smram_enable(dev->smram_hseg, 0xfeda0000, 0x000a0000, 0x20000, 0, 1);
        else if (smram & 0x40) /* D_OPEN */
            smram_enable(dev->smram_low, 0x000a0000, 0x000a0000, 0x20000, 1, 1);
        else {
            smram_enable(dev->smram_low, 0x000a0000, 0x000a0000, 0x20000, 0, 1);
            if (smram & 0x20) /* D_CLS: SMM code only, data goes to the hub interface */
                mem_set_mem_state_smram_ex(1, 0x000a0000, 0x20000, 0x02);
        }

        if (esmramc & 0x01) {
            size = 0x00020000 << ((esmramc >> 1) & 0x03);
            tom -= size;
            smram_enable(dev->smram_tseg, tom, tom, size, !!(smram & 0x40), 1);
            if (!(smram & 0x40))
                mem_set_mem_state_smm(tom, size, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
        }
    }

    flushmmucache();
}

/* APBASE (10h) with APSIZE (B4h): bits 27:22 of the base are writable where
   APSIZE has a 1, so the aperture is 4 MB to 256 MB; ATTBASE (B8h); AGPM
   (51h) bit 1, the global enable. */
static uint32_t
i845_aperture_size(const i845_t *dev)
{
    uint32_t size = 0x00400000;

    /* APSIZE (3.5.29): only 111111b down to 000000b in steps are allowed,
       4 MB to 256 MB; the size follows the run of 0 bits from bit 0, so an
       unlisted combination still gives an aperture APBASE can align to. */
    for (int i = 0; i < 6; i++) {
        if (dev->regs[0xb4] & (1 << i))
            break;
        size <<= 1;
    }

    return size;
}

static void
i845_aperture(i845_t *dev)
{
    uint32_t bar;
    uint32_t size = i845_aperture_size(dev);

    bar = ((uint32_t) dev->regs[0x13] << 24) | ((uint32_t) dev->regs[0x12] << 16);
    bar &= ~(size - 1);
    dev->regs[0x12] = (bar >> 16) & 0xff;
    dev->regs[0x13] = (bar >> 24) & 0xff;

    if (dev->agpgart == NULL)
        return;

    agpgart_set_aperture(dev->agpgart, bar, size, !!(dev->regs[0x51] & 0x02));
    agpgart_set_gart(dev->agpgart, ((uint32_t) dev->regs[0xb9] << 8) | ((uint32_t) dev->regs[0xba] << 16) |
                                   ((uint32_t) dev->regs[0xbb] << 24));
}

/* FDHC (97h) bit 7: the 15-16 MB hole, passed on to the hub interface. */
static void
i845_hole(uint8_t old_val, uint8_t new_val)
{
    if (!((old_val ^ new_val) & 0x80) || ((mem_size << 10) <= 0x00f00000))
        return;

    if (new_val & 0x80)
        mem_set_mem_state_both(0x00f00000, 0x00100000, MEM_READ_EXTANY | MEM_WRITE_EXTANY);
    else
        mem_set_mem_state_both(0x00f00000, 0x00100000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
}

/* Reserved configuration registers (3.1) read 0 here and ignore
   writes. The datasheet says reads return a random value; 0 is the
   stable choice software can rely on, and the P4B BIOS uses reserved
   BAR-range values in its probe decisions. */

/* ERRSTS (3.5.35) never sets: error detection is not implemented.
   ITTEF is defined for AGP accesses, but the aperture translation
   path also serves processor reads, debug lookups and graphics
   worker threads, while agpgart_bus_ptr() reports nothing, so the
   flag cannot be raised accurately from there. */

/* MDAP (MCHCFG bit 5, 3.5.34/4.1.1): with it set, the MDA memory range
   B0000h-B7FFFh goes to the hub interface instead of AGP, and the MDA
   I/O ports follow. Both targets are external in this bus model and
   the adapter that owns the range decodes it either way, so MDAP is
   stored and read back but changes no routing here. Forcing the range
   external with mem_set_mem_state_both() was tried and disturbed the
   VGA text display on the P4B, whose BIOS sets MDAP in normal
   operation. */

/* The memory-mapped register space (3.4) is not implemented: its BAR
   (14h) is invisible, always reading 0 and ignoring writes, so the
   space cannot be reached. SKPD (3.5.39) has no effect on the MCH. */

static void
i845_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    i845_t  *dev  = (i845_t *) priv;
    uint8_t *regs = dev->regs;

    if (func > 0)
        return;

    i845_log("i845: write %02X = %02X\n", addr, val);

    switch (addr) {
        case 0x04:
            /* PCICMD: memory and bus master enables read 1; nothing else. */
            break;
        case 0x05:
            regs[0x05] = val & 0x01; /* PCICMD: SERR enable (8) alone is writable (3.5.3) */
            break;
        case 0x07:
            /* PCISTS: SERR signalled (14), master abort (13), target abort
               received (12): write 1 to clear. */
            regs[0x07] &= ~(val & 0x70);
            break;
        case 0x12:
            regs[0x12] = val & 0xc0;
            i845_aperture(dev);
            break;
        case 0x13:
            regs[0x13] = val;
            i845_aperture(dev);
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* SVID/SID (3.5.11/12): each field is write-once on its own;
               the lock lands with the field's high byte, so a dword write
               to 2Ch still gets all four bytes in. */
            if (!(dev->svid_lck & (addr < 0x2e ? 0x01 : 0x02)))
                regs[addr] = val;
            if (addr == 0x2d)
                dev->svid_lck |= 0x01;
            else if (addr == 0x2f)
                dev->svid_lck |= 0x02;
            break;
        case 0x51:
            regs[0x51] = val & 0x02;
            i845_aperture(dev);
            break;
        case 0x60 ... 0x65: /* DRB0-5 */
            regs[addr] = val;
            if (addr == 0x65)
                regs[0x66] = regs[0x67] = val; /* DRB6/7 must equal DRB5 (3.5.15) */
            break;
        case 0x66:
        case 0x67:
            break; /* DRB6/7 follow DRB5 */
        case 0x70 ... 0x72: /* DRA0-2: two 3-bit fields */
            regs[addr] = val & 0x77;
            break;
        case 0x73:
            break; /* DRA3 must read 0000h (3.5.16) */
        case 0x78: /* DRT (3.5.17): tRP, tRCD, tCL */
            regs[0x78] = val & 0x35;
            break;
        case 0x79: /* DRT: tRAS */
            regs[0x79] = val & 0x06;
            break;
        case 0x7a: /* DRT: idle timer */
            regs[0x7a] = val & 0x07;
            break;
        case 0x7b: /* DRT: reserved */
            break;
        case 0x7c: /* DRC (3.5.18): SMS, RMS; DRAM type (1:0) is read-only 00, SDR */
            regs[0x7c] = val & 0x70;
            break;
        case 0x7d: /* DRC: RMS */
            regs[0x7d] = val & 0x07;
            break;
        case 0x7e: /* DRC: DDIM (active rows 27:24 must read 0000) */
            regs[0x7e] = val & 0x30;
            break;
        case 0x7f:
            regs[0x7f] = val & 0x3f; /* DRC: active rows, dynamic powerdown, IC; revision 00 */
            break;
        case 0x90 ... 0x96:
            i845_pam(dev, addr, val);
            break;
        case 0x97:
            i845_hole(regs[0x97], val & 0x80);
            regs[0x97] = val & 0x80;
            break;
        case 0x9d:
            i845_smram_phase0(dev);
            if (regs[0x9d] & 0x10) {
                /* D_LCK: only D_CLS stays writable; D_OPEN reads 0. */
                regs[0x9d] = (regs[0x9d] & ~0x20) | (val & 0x20);
            } else {
                regs[0x9d] = (val & 0x78) | 0x02;
                if (val & 0x10)
                    regs[0x9d] &= ~0x40;
                /* D_OPEN and D_CLS together are forbidden and undefined
                   (3.5.23); D_OPEN wins and D_CLS reads back 0. */
                if (regs[0x9d] & 0x40)
                    regs[0x9d] &= ~0x20;
            }
            i845_smram_phase1(dev);
            break;
        case 0x9e:
            i845_smram_phase0(dev);
            if (!(regs[0x9d] & 0x10))
                regs[0x9e] = (regs[0x9e] & 0x40) | (val & 0x87) | 0x38;
            regs[0x9e] &= ~(val & 0x40); /* E_SMERR: write 1 to clear */
            i845_smram_phase1(dev);
            break;
        case 0xa8:
            /* AGPCMD: rate (2:0), fast writes (4), AGP enable (8), SBA (9). */
            regs[0xa8] = val & 0x17;
            break;
        case 0xa9:
            regs[0xa9] = val & 0x03;
            break;
        case 0xb0:
            /* GTLBEN 1->0 flushes the GTLB (3.5.28). */
            if ((regs[0xb0] & 0x80) && !(val & 0x80) && (dev->agpgart != NULL))
                agpgart_flush_gtlb(dev->agpgart);
            regs[0xb0] = val & 0x81; /* AGPCTRL (3.5.28): GTLB enable, 4x override */
            /* The override makes AGPSTAT RATE read 001 (1x only). */
            regs[0xa4] = (regs[0xa4] & ~0x07) | ((val & 0x01) ? 0x01 : 0x07);
            break;
        case 0xb4:
            regs[0xb4] = val & 0x3f;
            i845_aperture(dev);
            break;
        case 0xb9:
            regs[0xb9] = val & 0xf0;
            i845_aperture(dev);
            break;
        case 0xba:
        case 0xbb:
            regs[addr] = val;
            i845_aperture(dev);
            break;
        case 0xbc:
        case 0xbd:
            /* AMTT, LPTT: 8-clock granularity */
            regs[addr] = val & 0xf8;
            break;
        case 0xc4:
            regs[0xc4] = val & 0xf0; /* TOM (stored: memory is decoded as fitted) */
            break;
        case 0xc5:
            /* TOM (3.5.33) must be 0100h or more. */
            regs[0xc5] = val ? val : 0x01;
            break;
        case 0xc6:
            /* MCHCFG (3.5.34): MDA present (5), APICDIS (1); IOQD (2) is
               read-only and reads 1, HA7# undriven for a 12-deep queue. */
            regs[0xc6] = (val & 0x22) | 0x04;
            break;
        case 0xc7:
            regs[0xc7] = val & 0x08; /* MCHCFG: system memory frequency (11) */
            break;
        case 0xc8:
        case 0xc9:
            regs[addr] &= ~val; /* ERRSTS: write 1 to clear */
            break;
        case 0xca: /* ERRCMD (3.5.36): bits 6:0 */
            regs[0xca] = val & 0x7f;
            break;
        case 0xcb: /* ERRCMD: LCKERR (9) */
            regs[0xcb] = val & 0x02;
            break;
        case 0xcc: /* SMICMD (3.5.37): ECC error enables */
        case 0xce: /* SCICMD (3.5.38) */
            regs[addr] = val & 0x03;
            break;
        case 0xcd:
        case 0xcf:
            break;
        case 0xde:
        case 0xdf:
            regs[addr] = val; /* SKPD (3.5.39): no effect on the MCH */
            break;
        default:
            break;
    }
}

static uint8_t
i845_read(int func, int addr, UNUSED(int len), void *priv)
{
    i845_t *dev = (i845_t *) priv;

    if (func > 0)
        return 0xff;

    /* The BAR at 14h is invisible and reads 0 (regs[14h-17h] stay 0). */
    return dev->regs[addr];
}

static void
i845_reset(void *priv)
{
    i845_t *dev = (i845_t *) priv;

    for (uint8_t i = 0x90; i <= 0x96; i++)
        i845_pam(dev, i, 0x00);

    i845_hole(dev->regs[0x97], 0x00);
    dev->regs[0x97] = 0x00;

    i845_smram_phase0(dev);
    /* D_LCK (3.5.23) is cleared by a full reset. A CF9h full reset
       reaches this same function through device_reset_all(), so the
       lock is cleared here rather than kept. */
    dev->regs[0x9d] = 0x02;
    dev->regs[0x9e] = 0x38;
    i845_smram_phase1(dev);

    dev->regs[0x05] = 0x00; /* PCICMD SERR enable */
    dev->regs[0x07] = 0x00; /* PCISTS error bits */
    memset(&dev->regs[0x2c], 0x00, 4); /* SVID/SID and their locks */
    dev->svid_lck = 0x00;
    dev->regs[0xde] = dev->regs[0xdf] = 0x00; /* SKPD */

    memset(&dev->regs[0x60], 0x00, 8);
    memset(&dev->regs[0x70], 0x00, 4);
    dev->regs[0x78] = 0x10; /* DRT 00000010h */
    dev->regs[0x79] = dev->regs[0x7a] = dev->regs[0x7b] = 0x00;
    memset(&dev->regs[0x7c], 0x00, 4);
    dev->regs[0x51] = 0x00;
    dev->regs[0xa4] = 0x17; /* AGPSTAT RATE back to 1x/2x/4x */
    dev->regs[0xa8] = dev->regs[0xa9] = 0x00;
    dev->regs[0xb0] = 0x00;
    dev->regs[0xb4] = 0x00;
    dev->regs[0xb8] = dev->regs[0xb9] = dev->regs[0xba] = dev->regs[0xbb] = 0x00;
    dev->regs[0xbc] = dev->regs[0xbd] = 0x00;
    dev->regs[0xc4] = 0x00;
    dev->regs[0xc5] = 0x01; /* TOM 0100h: 16 MB */
    dev->regs[0xc6] = 0x04; /* MCHCFG IOQD reads 1 */
    dev->regs[0xc7] = 0x00;
    memset(&dev->regs[0xc8], 0x00, 8);
    dev->regs[0x10] = 0x08;
    dev->regs[0x11] = dev->regs[0x12] = dev->regs[0x13] = 0x00;
    i845_aperture(dev);
}

static void
i845_close(void *priv)
{
    i845_t *dev = (i845_t *) priv;

    smram_del(dev->smram_hseg);
    smram_del(dev->smram_tseg);
    smram_del(dev->smram_low);

    free(dev);
}

static void *
i845_init(UNUSED(const device_t *info))
{
    i845_t  *dev  = (i845_t *) calloc(1, sizeof(i845_t));
    uint8_t *regs = dev->regs;

    dev->smram_low  = smram_add();
    dev->smram_tseg = smram_add();
    dev->smram_hseg = smram_add();

    regs[0x00] = 0x86;
    regs[0x01] = 0x80; /* Intel */
    regs[0x02] = 0x30;
    regs[0x03] = 0x1a; /* 82845 */
    regs[0x04] = 0x06;
    regs[0x06] = 0x90;
    regs[0x08] = 0x03; /* A3 stepping */
    regs[0x0b] = 0x06;
    regs[0x10] = 0x08;
    regs[0x34] = 0xe4; /* CAPPTR: 3.5.13 says E4h (CAPID); Table 8's A0h is a misprint */
    /* AGP capability: AGP 2.0, 1x/2x/4x, fast writes, sideband, 32 requests. */
    regs[0xa0] = 0x02;
    regs[0xa2] = 0x20;
    regs[0xa4] = 0x17;
    regs[0xa5] = 0x02;
    regs[0xa7] = 0x1f;
    /* CAPID: vendor-specific capability, version 1, 4 bytes, next A0h; SDR
       only, desktop only. */
    regs[0xe4] = 0x09;
    regs[0xe5] = 0xa0;
    regs[0xe6] = 0x04;
    regs[0xe7] = 0x01;

    /* The 400 MHz system bus is a 100 MHz clock: PCI at 33 MHz, AGP at 66 MHz. */
    cpu_set_pci_speed(cpu_busspeed / 3);
    cpu_set_agp_speed(cpu_busspeed / 1.5);

    cpu_cache_ext_enabled = 1;
    cpu_update_waitstates();

    pci_add_card(PCI_ADD_NORTHBRIDGE, i845_read, i845_write, dev, &dev->pci_slot);

    device_add(&i845_agp_device);
    dev->agpgart = device_add(&agpgart_device);

    memset(dev->mem_state, 0xff, sizeof(dev->mem_state));
    for (uint8_t i = 0x90; i <= 0x96; i++)
        dev->regs[i] = 0xff;
    i845_reset(dev);

    return dev;
}

const device_t i845_device = {
    .name          = "Intel 82845",
    .internal_name = "i845",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = i845_init,
    .close         = i845_close,
    .reset         = i845_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
