/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of PCI-PCI and host-AGP bridges.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/machine.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/pic.h>
#include <beige/mem.h>
#include <beige/device.h>
#include <beige/pci.h>
#include <beige/plat_fallthrough.h>
#include <beige/plat_unused.h>

#define PCI_BRIDGE_DEC_21150   0x10110022
#define PCI_BRIDGE_DEC_21152   0x10110024
#define AGP_BRIDGE_ALI_M5243   0x10b95243
#define AGP_BRIDGE_ALI_M5247   0x10b95247
#define AGP_BRIDGE_INTEL_440LX 0x80867181
#define AGP_BRIDGE_INTEL_440BX 0x80867191
#define AGP_BRIDGE_INTEL_440GX 0x808671a1
#define AGP_BRIDGE_INTEL_I815  0x80861131
#define AGP_BRIDGE_INTEL_845   0x80861a31
/* Beige: the ICH2's hub interface to PCI bridge (82801BA D30:F0): a plain
   PCI-to-PCI bridge, not an AGP one, despite its Intel vendor ID. */
#define PCI_BRIDGE_INTEL_ICH2  0x8086244e
/* Beige: the ICH's (82801AA) and ICH0's (82801AB), the same bridge less
   BRIDGE_CNT2 (290655 7.1); the ICH0's has no parity. */
#define PCI_BRIDGE_INTEL_ICH   0x80862418
#define PCI_BRIDGE_INTEL_ICH0  0x80862428
#define PCI_BRIDGE_INTEL_HUB(x) (((x) == PCI_BRIDGE_INTEL_ICH2) || ((x) == PCI_BRIDGE_INTEL_ICH) || \
                                 ((x) == PCI_BRIDGE_INTEL_ICH0))
#define AGP_BRIDGE_VIA_597     0x11068597
#define AGP_BRIDGE_VIA_598     0x11068598
#define AGP_BRIDGE_VIA_691     0x11068691
#define AGP_BRIDGE_VIA_8601    0x11068601
#define AGP_BRIDGE_SIS_5XXX    0x10390001

#define AGP_BRIDGE_ALI(x)      (((x) >> 16) == 0x10b9)
#define AGP_BRIDGE_INTEL(x)    ((((x) >> 16) == 0x8086) && !PCI_BRIDGE_INTEL_HUB(x))
#define AGP_BRIDGE_VIA(x)      (((x) >> 16) == 0x1106)
#define AGP_BRIDGE_SIS(x)      (((x) >> 16) == 0x1039)
#define AGP_BRIDGE(x)          (((x) >= AGP_BRIDGE_SIS_5XXX) && !PCI_BRIDGE_INTEL_HUB(x))

typedef struct pci_bridge_t {
    uint32_t local;
    uint8_t  type;
    uint8_t  ctl;

    uint8_t regs[256];
    uint8_t bus_index;
    uint8_t slot;
    uint8_t hidden; /* Beige: no device there (the 815's device 1 in GFX mode) */
} pci_bridge_t;

#ifdef ENABLE_PCI_BRIDGE_LOG
int pci_bridge_do_log = ENABLE_PCI_BRIDGE_LOG;

static void
pci_bridge_log(const char *fmt, ...)
{
    va_list ap;

    if (pci_bridge_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pci_bridge_log(fmt, ...)
#endif

void
pci_bridge_set_ctl(void *priv, uint8_t ctl)
{
    pci_bridge_t *dev = (pci_bridge_t *) priv;

    dev->ctl = ctl;
}

uint8_t
pci_bridge_get_bus_index(void *priv)
{
    pci_bridge_t *dev = (pci_bridge_t *) priv;

    return dev->bus_index;
}

/* Beige: the bridge's configuration space answers as an empty slot (all
   ones, writes ignored): the 82815's AGP bridge while the GMCH is in GFX
   mode (APCONT bit 0). */
void
pci_bridge_set_hidden(void *priv, int hidden)
{
    pci_bridge_t *dev = (pci_bridge_t *) priv;

    if (dev != NULL)
        dev->hidden = !!hidden;
}

static void
pci_bridge_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    pci_bridge_t *dev = (pci_bridge_t *) priv;

    pci_bridge_log("PCI Bridge %d: write(%d, %02X, %02X)\n", dev->bus_index, func, addr, val);

    if ((func > 0) || dev->hidden)
        return;

    if ((dev->local == AGP_BRIDGE_ALI_M5247) && (addr >= 0x40))
        return;

    /* Beige: the ICH2's hub interface to PCI bridge (82801BA datasheet 8.1):
       only the registers below are writable, every other one is read-only
       (reserved ones read 0). */
    if (PCI_BRIDGE_INTEL_HUB(dev->local)) {
        const int parity = (dev->local != PCI_BRIDGE_INTEL_ICH0);

        switch (addr) {
            case 0x04:
                /* 8.1.3 CMD: IOE, MSE, BME, Parity Error Response (bits 0-2, 6;
                   Beige: no PER on the ICH0, 290655 7.1.3). */
                val &= parity ? 0x47 : 0x07;
                break;
            case 0x05:
                /* 8.1.3 CMD: SERR_EN (bit 8). */
                val &= 0x01;
                break;
            case 0x07:
                /* 8.1.4 PD_STS: bits 15-11 and 8 are R/WC (Beige: the ICH0's
                   DPE and DPD are read-only 0, 290655 7.1.4). */
                dev->regs[addr] &= ~(val & (parity ? 0xf9 : 0x78));
                return;
            case 0x19:
                /* 8.1.11 SBUS_NUM. */
                pci_bridge_log("PCI Bridge %d: remapping from bus %02X to %02X\n", dev->bus_index, dev->regs[addr], val);
                pci_remap_bus(dev->bus_index, val);
                break;
            case 0x1a:
                /* 8.1.12 SUB_BUS_NUM. */
                break;
            case 0x1b:
                /* 8.1.13 SMLT: bits 7-3. */
                val &= 0xf8;
                break;
            case 0x1c:
            case 0x1d:
                /* 8.1.14/8.1.15 IOBASE/IOLIM: bits 3-0 hardwired to 0 (16-bit I/O only). */
                val &= 0xf0;
                break;
            case 0x1f:
                /* 8.1.16 SECSTS: bits 15-12 and 8 are R/WC (bit 11 is RO 0;
                   Beige: no DPE or DPD on the ICH0). */
                dev->regs[addr] &= ~(val & (parity ? 0xf1 : 0x70));
                return;
            case 0x20:
            case 0x22:
            case 0x24:
            case 0x26:
                /* 8.1.17-8.1.20 MEMBASE/MEMLIM/PREF_MEM_BASE/PREF_MEM_MLT: bits 3-0
                   reserved, read-only 0 (no 64-bit prefetchable window). */
                val &= 0xf0;
                break;
            case 0x21:
            case 0x23:
            case 0x25:
            case 0x27:
                break;
            case 0x3e:
                /* 8.1.24 BRIDGE_CNT: bits 0-3 and 5 (Master Abort Mode;
                   Beige: the ICH0 has no PERE, bit 0). */
                val &= parity ? 0x2f : 0x2e;
                break;
            case 0x40:
                /* 8.1.25 BRIDGE_CNT2: PCI_DAC_EN (bit 0). Beige: the ICH2's
                   alone (reserved on the ICH, 290655 7.1). */
                if (dev->local != PCI_BRIDGE_INTEL_ICH2)
                    return;
                val &= 0x01;
                break;
            case 0x50:
                /* 8.1.26 CNF: 32-Clock Retry Enable (bit 1), Discard Timer Mode (bit 2). */
                val &= 0x06;
                break;
            case 0x51:
                /* 8.1.26 CNF: Hole Enable (bit 8), HP_PCI_EN (bit 9). */
                val &= 0x03;
                break;
            case 0x70:
                /* 8.1.27 MTT: bits 7-3. */
                val &= 0xf8;
                break;
            case 0x82:
                /* 8.1.28 PCI_MAST_STS: R/WC. */
                dev->regs[addr] &= ~val;
                return;
            case 0x90:
                /* 8.1.29 ERR_CMD: SERR_DTT_EN (bit 1), SERR_RTA_EN (bit 2). */
                val &= 0x06;
                break;
            case 0x92:
                /* 8.1.30 ERR_STS: SERR_DTT (bit 1), SERR_RTA (bit 2), cleared by writing 1. */
                dev->regs[addr] &= ~(val & 0x06);
                return;
            default:
                /* 0Ch, 0Dh (PMLT), 18h (PBUS_NUM), 28h-33h, 38h-3Ch (INT_LINE),
                   3Fh and the rest: read-only. */
                return;
        }

        dev->regs[addr] = val;
        return;
    }

    /* Beige: the 82845's AGP bridge (datasheet Table 10): only the
       registers below are writable; reserved ones (09h, 0Ch, 0F-17h,
       18h, 28-3Dh, 3Fh, 41-4Fh, 60-FFh) ignore writes and read 0. */
    if (dev->local == AGP_BRIDGE_INTEL_845) {
        switch (addr) {
            case 0x04:
            case 0x05:
            case 0x07:
            case 0x0d:
            case 0x19:
            case 0x1a:
            case 0x1b:
            case 0x1c:
            case 0x1d:
            case 0x1f:
            case 0x20 ... 0x27:
            case 0x3c: /* INT_LINE: reserved in Table 10, but BIOS writes
                          and reads it back for IRQ routing */
            case 0x3e:
            case 0x40:
            case 0x50 ... 0x5f:
                break;
            default:
                return;
        }
    }

    switch (addr) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x06:
        case 0x08:
        case 0x09:
        case 0x0a:
        case 0x0b:
        case 0x0e:
        case 0x0f:
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
        case 0x1e:
        case 0x34:
        case 0x3d:
        case 0x67:
        case 0xdc:
        case 0xdd:
        case 0xde:
        case 0xdf:
            return;

        case 0x04:
            if (AGP_BRIDGE_INTEL(dev->local)) {
                /* Beige: the 440GX's PCICMD1 is the 440BX's (82443GX datasheet). */
                if (dev->local == AGP_BRIDGE_INTEL_845)
                    val &= 0x07; /* Beige: 82845 datasheet 3.6.3, IOE/MSE/BME alone */
                else if ((dev->local == AGP_BRIDGE_INTEL_440BX) || (dev->local == AGP_BRIDGE_INTEL_440GX) ||
                         (dev->local == AGP_BRIDGE_INTEL_I815))
                    val &= 0x1f;
            } else if (dev->local == AGP_BRIDGE_ALI_M5243)
                val |= 0x02;
            else if (dev->local == AGP_BRIDGE_ALI_M5247)
                val &= 0xc3;
            else if (AGP_BRIDGE_SIS(dev->local))
                val &= 0x27;
            else if (AGP_BRIDGE_VIA(dev->local))
                /* Beige: VIA's bridges have no VGA palette snoop (bit 5 reads 0). */
                val &= 0x47;
            else
                val &= 0x67;
            break;

        case 0x05:
            if (AGP_BRIDGE_INTEL(dev->local))
                val &= 0x01;
            else if (AGP_BRIDGE_ALI(dev->local))
                val &= 0x01;
            else if (AGP_BRIDGE_VIA(dev->local))
                /* Beige: bits 9-8 are read-only 0 on VIA's bridges. */
                val = 0x00;
            else
                val &= 0x03;
            break;

        case 0x07:
            if (dev->local == AGP_BRIDGE_INTEL_440LX)
                dev->regs[addr] &= ~(val & 0x40);
            else if (dev->local == AGP_BRIDGE_ALI_M5243)
                dev->regs[addr] &= ~(val & 0xf8);
            else if (dev->local == AGP_BRIDGE_ALI_M5247)
                dev->regs[addr] &= ~(val & 0xc0);
            else if (dev->local == AGP_BRIDGE_INTEL_845)
                dev->regs[addr] &= ~(val & 0x40); /* Beige: PCISTS1 SSE1, R/WC (3.6.4) */
            return;

        case 0x0c:
        case 0x18:
            /* Parent bus number (0x18) is always 0 on AGP bridges. */
            if (AGP_BRIDGE(dev->local))
                return;
            break;

        case 0x0d:
            if (AGP_BRIDGE_VIA(dev->local))
                return;
            else if (AGP_BRIDGE_INTEL(dev->local))
                val &= 0xf8;
            else if (AGP_BRIDGE_ALI(dev->local))
                val &= 0xf8;
            break;

        case 0x1b:
            /* Beige: the 82845's SMLT1 counter is bits 7:3 (3.6.13). */
            if (dev->local == AGP_BRIDGE_INTEL_845)
                val &= 0xf8;
            break;

        case 0x19:
            /* Set our bus number. */
            pci_bridge_log("PCI Bridge %d: remapping from bus %02X to %02X\n", dev->bus_index, dev->regs[addr], val);
            pci_remap_bus(dev->bus_index, val);
            break;

        case 0x1f:
            if (AGP_BRIDGE_INTEL(dev->local)) {
                if (dev->local == AGP_BRIDGE_INTEL_440LX)
                    dev->regs[addr] &= ~(val & 0xf1);
                else if ((dev->local == AGP_BRIDGE_INTEL_440BX) || (dev->local == AGP_BRIDGE_INTEL_440GX))
                    dev->regs[addr] &= ~(val & 0xf0);
                else if (dev->local == AGP_BRIDGE_INTEL_845)
                    dev->regs[addr] &= ~(val & 0xb0); /* Beige: SSTS1 bits 15, 13, 12 R/WC (3.6.16) */
            } else if (AGP_BRIDGE_ALI(dev->local))
                dev->regs[addr] &= ~(val & 0xf0);
            return;

        case 0x1c:
        case 0x1d:
        case 0x20:
        case 0x22:
        case 0x24:
        case 0x26:
            /* SiS datasheets say 0Fh for 1Ch but that's clearly an erratum since the
               definition of the bits is identical to the other vendors' AGP bridges.
               Beige: bits 3-0 are read-only (PCI-to-PCI Bridge Architecture: the I/O
               window's 16/32-bit and the prefetchable window's 32/64-bit type; the
               memory window's are reserved), so a write keeps them. */
            val = (val & 0xf0) | (dev->regs[addr] & 0x0f);
            break;

        case 0x35:
        case 0x36:
        case 0x37:
            /* Reserved and read 0 on the ALi M5243 (35-3Bh). */
            if (dev->local == AGP_BRIDGE_ALI_M5243)
                return;
            break;

        case 0x38:
        case 0x39:
        case 0x3a:
        case 0x3b:
            /* The Intel AGP bridges and the ALi M5243 have no expansion ROM
               base address: 38-3Bh are reserved and read 0. */
            if (AGP_BRIDGE_INTEL(dev->local) || (dev->local == AGP_BRIDGE_ALI_M5243))
                return;
            break;

        case 0x3c:
            if (!(dev->ctl & 0x80))
                return;
            break;

        case 0x3e:
            if (AGP_BRIDGE_VIA(dev->local))
                val &= 0x0c;
            else if (AGP_BRIDGE_SIS(dev->local))
                val &= 0x0e;
            else if (AGP_BRIDGE_ALI(dev->local))
                val &= 0x0f;
            else if (AGP_BRIDGE(dev->local)) {
                /* Beige: on the 440BX/GX only bits 3, 2 and 0 are read-write, bit 7
                   (fast back-to-back) is hardwired to 1 (82443BX/GX datasheets, BCTRL). */
                if ((dev->local == AGP_BRIDGE_INTEL_440BX) || (dev->local == AGP_BRIDGE_INTEL_440GX))
                    val = (val & 0x0d) | 0x80;
                else if (dev->local == AGP_BRIDGE_INTEL_845)
                    val &= 0x0d; /* Beige: BCTRL1 VGA_EN1/ISA_EN/PER_EN (3.6.21) */
                else
                    val &= 0x0f;
            } else if (dev->local == PCI_BRIDGE_DEC_21150)
                val &= 0xef;
            break;

        case 0x3f:
            if (dev->local == AGP_BRIDGE_INTEL_440LX) {
                dev->regs[addr] = ((dev->regs[addr] & 0x04) | (val & 0x02)) & ~(val & 0x04);
                return;
            } else if (dev->local == AGP_BRIDGE_ALI_M5247)
                return;
            else if (dev->local == AGP_BRIDGE_ALI_M5243)
                val &= 0x06;
            else if (AGP_BRIDGE(dev->local))
                return;
            else if (dev->local == PCI_BRIDGE_DEC_21150)
                val &= 0x0f;
            break;

        case 0x40:
            if (dev->local == AGP_BRIDGE_INTEL_845)
                val &= 0x01; /* Beige: ERRCMD1 SERTA alone (3.6.22) */
            else if (dev->local == PCI_BRIDGE_DEC_21150)
                val &= 0x32;
            else if (dev->local == PCI_BRIDGE_DEC_21152)
                val &= 0x12;
            break;

        case 0x41:
            if (AGP_BRIDGE_VIA(dev->local))
                val &= 0x7e;
            else if ((dev->local == PCI_BRIDGE_DEC_21150) || 
                     (dev->local == PCI_BRIDGE_DEC_21152))
                val &= 0x07;
            break;

        case 0x42:
            if (AGP_BRIDGE_VIA(dev->local))
                val &= 0xfe;
            break;

        case 0x43:
            if ((dev->local == PCI_BRIDGE_DEC_21150) || 
                (dev->local == PCI_BRIDGE_DEC_21152))
                val &= 0x03;
            break;

        case 0x50 ... 0x5f:
            /* Beige: the 82845's DWTC/DRTC (3.6.23/24) hold bits 40:0 of
               each 64-bit register; the rest is reserved. The thermal
               management itself does nothing here. */
            if (dev->local == AGP_BRIDGE_INTEL_845) {
                if ((addr == 0x55) || (addr == 0x5d))
                    val &= 0x01;
                else if ((addr == 0x56) || (addr == 0x57) || (addr == 0x5e) || (addr == 0x5f))
                    return;
            }
            break;

        case 0x64:
            if ((dev->local == PCI_BRIDGE_DEC_21150) || 
                (dev->local == PCI_BRIDGE_DEC_21152))
                val &= 0x7e;
            break;

        case 0x69:
            if (dev->local == PCI_BRIDGE_DEC_21150)
                val &= 0x3f;
            else if (dev->local == PCI_BRIDGE_DEC_21152)
                val = (val & 0x01) | 0x3e;
            break;

        case 0x86:
            if (AGP_BRIDGE_ALI(dev->local))
                val &= 0x3f;
            break;

        case 0x87:
            if (AGP_BRIDGE_ALI(dev->local))
                val &= 0x60;
            break;

        case 0x88:
            if (AGP_BRIDGE_ALI(dev->local))
                val &= 0x8c;
            break;

        case 0x8b:
            if (AGP_BRIDGE_ALI(dev->local))
                val &= 0x0f;
            break;

        case 0x8c:
            if (AGP_BRIDGE_ALI(dev->local))
                val &= 0x83;
            break;

        case 0x8d:
            if (AGP_BRIDGE_ALI(dev->local))
                return;
            break;

        case 0xe0:
            if (AGP_BRIDGE_ALI(dev->local)) {
                if (!(dev->ctl & 0x20))
                    return;
            } else if (dev->local == PCI_BRIDGE_DEC_21152)
                val &= 0x03;
            else
                return;
            break;

        case 0xe1:
            if (AGP_BRIDGE_ALI(dev->local)) {
                if (!(dev->ctl & 0x20))
                    return;
            } else
                return;
            break;

        case 0xe2:
            if (AGP_BRIDGE_ALI(dev->local)) {
                if (dev->ctl & 0x20)
                    val &= 0x3f;
                else
                    return;
            } else
                return;
            break;
        case 0xe3:
            if (AGP_BRIDGE_ALI(dev->local)) {
                if (dev->ctl & 0x20)
                    val &= 0xfe;
                else
                    return;
            } else
                return;
            break;

        case 0xe4:
            if (AGP_BRIDGE_ALI(dev->local)) {
                if (dev->ctl & 0x20)
                    val &= 0x03;
                else
                    return;
            }
            break;
        case 0xe5:
            if (AGP_BRIDGE_ALI(dev->local)) {
                if (!(dev->ctl & 0x20))
                    return;
            }
            break;

        case 0xe6:
            if (AGP_BRIDGE_ALI(dev->local)) {
                if (dev->ctl & 0x20)
                    val &= 0xc0;
                else
                    return;
            }
            break;

        case 0xe7:
            if (AGP_BRIDGE_ALI(dev->local)) {
                if (!(dev->ctl & 0x20))
                    return;
            }
            break;

        default:
            break;
    }

    dev->regs[addr] = val;
}

static uint8_t
pci_bridge_read(int func, int addr, UNUSED(int len), void *priv)
{
    const pci_bridge_t *dev = (pci_bridge_t *) priv;
    uint8_t             ret;

    if ((func > 0) || dev->hidden)
        ret = 0xff;
    else
        ret = dev->regs[addr];

    pci_bridge_log("PCI Bridge %d: read(%d, %02X) = %02X\n", dev->bus_index, func, addr, ret);
    return ret;
}

static void
pci_bridge_reset(void *priv)
{
    pci_bridge_t *dev = (pci_bridge_t *) priv;

    pci_bridge_log("PCI Bridge %d: reset()\n", dev->bus_index);

    memset(dev->regs, 0, sizeof(dev->regs));

    /* IDs */
    dev->regs[0x00] = dev->local >> 16;
    dev->regs[0x01] = dev->local >> 24;
    dev->regs[0x02] = dev->local;
    dev->regs[0x03] = dev->local >> 8;

    /* command and status */
    switch (dev->local) {
        case PCI_BRIDGE_DEC_21152:
            dev->regs[0x08] = 0x03;
            dev->regs[0x34] = 0xdc;
            dev->regs[0x69] = 0x3e;
            dev->regs[0xdc] = 0x01;
            dev->regs[0xde] = 0x01;
            dev->regs[0xe2] = 0x80;
            fallthrough;
        case PCI_BRIDGE_DEC_21150:
            dev->regs[0x06] = 0x80;
            dev->regs[0x07] = 0x02;
            break;

        case AGP_BRIDGE_ALI_M5243:
            dev->regs[0x04] = 0x06;
            dev->regs[0x07] = 0x04;
            dev->regs[0x0d] = 0x20;
            dev->regs[0x19] = 0x01;
            dev->regs[0x1b] = 0x20;
            dev->regs[0x34] = 0xe0;
            dev->regs[0x89] = 0x20;
            dev->regs[0x8a] = 0xa0;
            dev->regs[0x8e] = 0x20;
            dev->regs[0x8f] = 0x20;
            dev->regs[0xe0] = 0x01;
            pci_remap_bus(dev->bus_index, 0x01);
            break;

        case AGP_BRIDGE_ALI_M5247:
            dev->regs[0x04] = 0x03;
            dev->regs[0x08] = 0x01;
            break;

        case AGP_BRIDGE_INTEL_440LX:
            dev->regs[0x06] = 0xa0;
            dev->regs[0x07] = 0x02;
            dev->regs[0x08] = 0x03;
            break;

        case AGP_BRIDGE_INTEL_440BX:
        case AGP_BRIDGE_INTEL_440GX:
            dev->regs[0x06] = 0x20;
            dev->regs[0x07] = dev->regs[0x08] = 0x02;
            dev->regs[0x3e] = 0x80;
            break;

        case AGP_BRIDGE_INTEL_I815:
            /* Beige: 82815 GMCH datasheet 3.5: PCISTS1 0020h, RID1 02h. */
            dev->regs[0x06] = 0x20;
            dev->regs[0x08] = 0x02;
            break;

        case AGP_BRIDGE_INTEL_845:
            /* Beige: 82845 MCH for SDR datasheet 3.6: PCISTS1 00A0h, RID1 03h (A3). */
            dev->regs[0x06] = 0xa0;
            dev->regs[0x08] = 0x03;
            break;

        case PCI_BRIDGE_INTEL_ICH2:
            /* Beige: the 82801BA's D30:F0, as the ICH4 datasheet's (8.1,
               the same bridge): PCICMD 0001h, PCISTS 0080h, secondary
               status 0280h; revision 05h (the ICH2's B5 stepping, per the
               specification update's revision ID table; B1 is 02h).
               8.1: IOBASE F0h, IOLIM 00h, MEMBASE and PREF_MEM_BASE FFF0h,
               the limits 0000h (set after the generic defaults below);
               MTT 20h. */
            dev->regs[0x04] = 0x01;
            dev->regs[0x06] = 0x80;
            dev->regs[0x08] = 0x05;
            dev->regs[0x70] = 0x20;
            break;

        case PCI_BRIDGE_INTEL_ICH:
        case PCI_BRIDGE_INTEL_ICH0:
            /* Beige: the 82801AA/AB's D30:F0 (290655 7.1): PCICMD 0001h,
               PCISTS 0080h, MTT 00h; revision 02h, the B-1 stepping
               (specification update 290677-014, documentation change 1). */
            dev->regs[0x04] = 0x01;
            dev->regs[0x06] = 0x80;
            dev->regs[0x08] = 0x02;
            break;

        case AGP_BRIDGE_VIA_597:
        case AGP_BRIDGE_VIA_598:
        case AGP_BRIDGE_VIA_691:
        case AGP_BRIDGE_VIA_8601:
            dev->regs[0x04] = 0x07;
            dev->regs[0x06] = 0x20;
            dev->regs[0x07] = 0x02;
            break;

        default:
            break;
    }

    /* class */
    dev->regs[0x0a] = 0x04; /* PCI-PCI bridge */
    dev->regs[0x0b] = 0x06; /* bridge device */
    dev->regs[0x0e] = 0x01; /* bridge header */

    /* IO BARs */
    if (AGP_BRIDGE(dev->local) || PCI_BRIDGE_INTEL_HUB(dev->local))
        dev->regs[0x1c] = 0xf0;
    else
        dev->regs[0x1c] = dev->regs[0x1d] = 0x01;

    if (dev->local == AGP_BRIDGE_ALI_M5247)
        dev->regs[0x1e] = 0x20;
    else if ((dev->local == AGP_BRIDGE_ALI_M5243) || AGP_BRIDGE_SIS(dev->local))
        /* Beige: their secondary status reads 0000h (M1541 and SiS datasheets). */
        ;
    else if (!AGP_BRIDGE_VIA(dev->local)) {
        dev->regs[0x1e] = AGP_BRIDGE(dev->local) ? 0xa0 : 0x80;
        dev->regs[0x1f] = 0x02;
    }

    /* prefetchable memory limits */
    if (AGP_BRIDGE(dev->local) || PCI_BRIDGE_INTEL_HUB(dev->local)) {
        dev->regs[0x20] = dev->regs[0x24] = 0xf0;
        dev->regs[0x21] = dev->regs[0x25] = 0xff;
    } else {
        dev->regs[0x24] = dev->regs[0x26] = 0x01;
    }

    /* power management */
    if (dev->local == PCI_BRIDGE_DEC_21150) {
        dev->regs[0x34] = 0xdc;
        dev->regs[0x43] = 0x02;
        dev->regs[0xdc] = dev->regs[0xde] = 0x01;
    }
}

static void *
pci_bridge_init(const device_t *info)
{
    uint8_t interrupts[4] = { 0 };
    uint8_t interrupt_mask;
    uint8_t add_type;
    uint8_t slot_count;

    pci_bridge_t *dev = (pci_bridge_t *) calloc(1, sizeof(pci_bridge_t));

    dev->local     = info->local;
    dev->bus_index = pci_register_bus();
    pci_bridge_log("PCI Bridge %d: init()\n", dev->bus_index);

    pci_bridge_reset(dev);

    interrupt_mask = sizeof(interrupts) - 1;

    if (info->local == PCI_BRIDGE_DEC_21150) {
        slot_count = 9; /* 9 bus masters */
        add_type   = PCI_ADD_NORMAL;
    } else if (info->local == PCI_BRIDGE_DEC_21152) {
        slot_count = 0; /* 4 bus masters, but slots are added by the Dell machines */
        add_type   = PCI_ADD_BRIDGE;
    } else if (PCI_BRIDGE_INTEL_HUB(info->local)) {
        slot_count = 0; /* the board adds its slots */
        add_type   = PCI_ADD_BRIDGE;
    } else {
        slot_count = 1; /* AGP bridges always have 1 slot */
        add_type   = PCI_ADD_AGPBRIDGE;
    }

    pci_add_bridge(add_type, pci_bridge_read, pci_bridge_write, dev, &dev->slot);

    /* dev->slot is only valid after pci_add_bridge(); reading the upstream
       INT routing earlier hits slot 0 (northbridge, all-zero routing) and
       leaves every downstream slot's interrupts unroutable. */
    if (dev->slot < 32) {
        for (uint8_t i = 0; i <= interrupt_mask; i++)
            interrupts[i] = pci_get_int(dev->slot, PCI_INTA + i);
    }
    pci_bridge_log("PCI Bridge %d: upstream bus %02X slot %02X interrupts %02X %02X %02X %02X\n",
                   dev->bus_index, (dev->slot >> 5) & 0xff, dev->slot & 31, interrupts[0],
                   interrupts[1], interrupts[2], interrupts[3]);

    for (uint8_t i = 0; i < slot_count; i++) {
        /* Interrupts for bridge slots are assigned in round-robin: ABCD, BCDA, CDAB and so on. */
        pci_bridge_log("PCI Bridge %d: downstream slot %02X interrupts %02X %02X %02X %02X\n",
                       dev->bus_index, i, interrupts[i & interrupt_mask],
                       interrupts[(i + 1) & interrupt_mask], interrupts[(i + 2) & interrupt_mask],
                       interrupts[(i + 3) & interrupt_mask]);
        pci_register_bus_slot(dev->bus_index, i, AGP_BRIDGE(dev->local) ? PCI_CARD_AGP : PCI_CARD_NORMAL,
                              interrupts[i & interrupt_mask],
                              interrupts[(i + 1) & interrupt_mask],
                              interrupts[(i + 2) & interrupt_mask],
                              interrupts[(i + 3) & interrupt_mask]);
    }

    return dev;
}

/* PCI bridges */
const device_t dec21150_device = {
    .name          = "DEC 21150 PCI Bridge",
    .internal_name = "dec21150",
    .flags         = DEVICE_PCI,
    .local         = PCI_BRIDGE_DEC_21150,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t dec21152_device = {
    .name          = "DEC 21152 PCI Bridge",
    .internal_name = "dec21152",
    .flags         = DEVICE_PCI,
    .local         = PCI_BRIDGE_DEC_21152,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* AGP bridges */
const device_t ali5243_agp_device = {
    .name          = "ALi M5243 AGP Bridge",
    .internal_name = "ali5243_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_ALI_M5243,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* AGP bridges */
const device_t ali5247_agp_device = {
    .name          = "ALi M5247 AGP Bridge",
    .internal_name = "ali5247_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_ALI_M5247,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i440lx_agp_device = {
    .name          = "Intel 82443LX/EX AGP Bridge",
    .internal_name = "i440lx_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_INTEL_440LX,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i440bx_agp_device = {
    .name          = "Intel 82443BX/ZX AGP Bridge",
    .internal_name = "i440bx_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_INTEL_440BX,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ich2_hub_bridge_device = {
    .name          = "Intel 82801BA Hub Interface to PCI Bridge",
    .internal_name = "ich2_hub_bridge",
    .flags         = DEVICE_PCI,
    .local         = PCI_BRIDGE_INTEL_ICH2,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i815_agp_device = {
    .name          = "Intel 82815 AGP Bridge",
    .internal_name = "i815_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_INTEL_I815,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i845_agp_device = {
    .name          = "Intel 82845 AGP Bridge",
    .internal_name = "i845_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_INTEL_845,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i440gx_agp_device = {
    .name          = "Intel 82443GX AGP Bridge",
    .internal_name = "i440gx_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_INTEL_440GX,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_vp3_agp_device = {
    .name          = "VIA Apollo VP3 AGP Bridge",
    .internal_name = "via_vp3_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_VIA_597,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_mvp3_agp_device = {
    .name          = "VIA Apollo MVP3 AGP Bridge",
    .internal_name = "via_mvp3_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_VIA_598,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_apro_agp_device = {
    .name          = "VIA Apollo Pro AGP Bridge",
    .internal_name = "via_apro_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_VIA_691,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_vt8601_agp_device = {
    .name          = "VIA Apollo ProMedia AGP Bridge",
    .internal_name = "via_vt8601_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_VIA_8601,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t sis_5xxx_agp_device = {
    .name          = "SiS 5591/(5)600 AGP Bridge",
    .internal_name = "sis_5xxx_agp",
    .flags         = DEVICE_PCI,
    .local         = AGP_BRIDGE_SIS_5XXX,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ich_hub_bridge_device = {
    .name          = "Intel 82801AA Hub Interface to PCI Bridge",
    .internal_name = "ich_hub_bridge",
    .flags         = DEVICE_PCI,
    .local         = PCI_BRIDGE_INTEL_ICH,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ich0_hub_bridge_device = {
    .name          = "Intel 82801AB Hub Interface to PCI Bridge",
    .internal_name = "ich0_hub_bridge",
    .flags         = DEVICE_PCI,
    .local         = PCI_BRIDGE_INTEL_ICH0,
    .init          = pci_bridge_init,
    .close         = NULL,
    .reset         = pci_bridge_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
