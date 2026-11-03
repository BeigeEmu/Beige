/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The Intel 82092AA PCI to PCMCIA/Enhanced-IDE Controller
 *             (PPEC) as a PCI card: its PCI-PCMCIA bridge, function 0
 *             (8086:1221, class 0605h), with two sockets (mode 0) or four
 *             (mode 1), on the 82365SL socket core of pcic_pd6722.c.
 *
 *             From the data sheet, "82092AA PCI to PCMCIA/Enhanced-IDE
 *             Controller (PPEC)", Advance Information, December 1993
 *             (section 3.1.1 the PCI configuration registers, 3.2 the socket
 *             registers):
 *
 *               04h  PCICMD: I/O space (the index/data ports), memory space
 *                    (the memory windows), parity and SERR# enables kept
 *               10h  PBBA: the index port in I/O space, any dword boundary;
 *                    data at +1, +2 and +3 not decoded
 *               3Ch  interrupt line, 3Dh INTA#
 *               40h  PCICON: bit 0 the PCI clock (25/33 MHz), bits 2:1 the
 *                    socket configuration (read only: 00 two sockets, 10
 *                    four), bits 3/4 the post-write and prefetch buffers
 *                    (kept: the emulation has none), bit 5 enhanced timing
 *                    (lets the memory windows' timing bits be written)
 *               50h  PPIRR: for each socket, its status change interrupt
 *                    (bit 2s) and its card's (2s + 1) on INTA# instead of
 *                    the ISA IRQ the socket registers choose
 *
 *             Windows 98 knows the chip (PCMCIA.INF, "Intel 82092AA PCI to
 *             PCMCIA Bridge", the PCIC socket services: verified, a 3C589D in
 *             socket B (two sockets) or C (four) works with its in-box driver) and Linux has
 *             i82092.c.  A card's ISA IRQs are driven as the chip drives its
 *             ten IRQ pins (on an add-in card, through its IRQ cable).
 *
 *             Not emulated: the PCI-IDE function (function 1, 8086:1222) --
 *             its two IDE interfaces share socket A's pins (mode 0) or the
 *             common socket bus (mode 1), and the cards that carry the chip
 *             only for PC Cards leave it unused; function 1 does not answer,
 *             as for absent hardware.  The posted-write and prefetch buffers
 *             and the PCMCIA cycle timings are not modelled either.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/pci.h>
#include <beige/pcmcia.h>
#include <beige/plat_unused.h>
#include "pcic.h"

typedef struct i82092aa_t {
    pcic_t  *pcic;
    int      sockets;
    uint8_t  slot;
    uint8_t  irq_state;
    uint8_t  conf[0x100];
} i82092aa_t;

static void
i82092aa_inta(void *priv, int level)
{
    i82092aa_t *dev = (i82092aa_t *) priv;

    if (level)
        pci_set_irq(dev->slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->slot, PCI_INTA, &dev->irq_state);
}

/* The index/data ports where PBBA puts them, while I/O space is on; the
   memory windows while memory space is. */
static void
i82092aa_update(i82092aa_t *dev)
{
    const uint32_t bar  = dev->conf[0x10] | (dev->conf[0x11] << 8) | (dev->conf[0x12] << 16) | ((uint32_t) dev->conf[0x13] << 24);
    const uint32_t base = bar & 0xfffffffc;

    pcic_set_ports(dev->pcic, base & 0xffff, (dev->conf[0x04] & 0x01) && base && (base < 0x10000));
    pcic_set_mem_enable(dev->pcic, dev->conf[0x04] & 0x02);
    pcic_set_enhanced_timing(dev->pcic, dev->conf[0x40] & 0x20);
    pcic_set_pci_route(dev->pcic, dev->conf[0x50], i82092aa_inta, dev);
}

/* Defaults from 3.1.1; every register not listed reads 0. */
static void
i82092aa_conf_reset(i82092aa_t *dev)
{
    memset(dev->conf, 0x00, sizeof(dev->conf));
    dev->conf[0x00] = 0x86; /* 8086h Intel */
    dev->conf[0x01] = 0x80;
    dev->conf[0x02] = 0x21; /* 1221h, the PCI-PCMCIA bridge */
    dev->conf[0x03] = 0x12;
    dev->conf[0x06] = 0x80; /* fast back-to-back capable */
    dev->conf[0x07] = 0x04; /* DEVSEL# slow */
    dev->conf[0x08] = 0x01; /* the initial revision */
    dev->conf[0x0a] = 0x05; /* 0605h, a PCMCIA bridge */
    dev->conf[0x0b] = 0x06;
    dev->conf[0x0e] = 0x80; /* multi-function, layout 0 */
    dev->conf[0x10] = 0x01; /* I/O space */
    dev->conf[0x3d] = 0x01; /* INTA# */
    dev->conf[0x40] = (dev->sockets > 2) ? 0x04 : 0x00;
}

static uint8_t
i82092aa_read(int func, int addr, UNUSED(int len), void *priv)
{
    const i82092aa_t *dev = (i82092aa_t *) priv;

    /* Function 1, the PCI-IDE interface, is not emulated; 2-7 never answer. */
    if (func > 0)
        return 0xff;
    return dev->conf[addr];
}

static void
i82092aa_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    i82092aa_t *dev = (i82092aa_t *) priv;

    if (func > 0)
        return;

    switch (addr) {
        /* I/O and memory space, parity error response; SERR# enable. */
        case 0x04:
            dev->conf[addr] = val & 0x43;
            i82092aa_update(dev);
            break;
        case 0x05:
            dev->conf[addr] = val & 0x01;
            break;

        /* Status: signaled target abort, signaled system error and
           detected parity error clear by writing 1s (none is ever set). */
        case 0x07:
            dev->conf[addr] &= ~(val & 0xc8);
            break;

        /* PBBA: bits 31:2, bit 0 reads 1 (I/O space). */
        case 0x10:
            dev->conf[addr] = (val & 0xfc) | 0x01;
            i82092aa_update(dev);
            break;
        case 0x11 ... 0x13:
            dev->conf[addr] = val;
            i82092aa_update(dev);
            break;

        case 0x3c:
            dev->conf[addr] = val;
            break;

        /* PCICON: the socket configuration (bits 2:1) is the pins'. */
        case 0x40:
            dev->conf[addr] = (val & 0x39) | (dev->conf[addr] & 0x06);
            i82092aa_update(dev);
            break;

        case 0x50:
            dev->conf[addr] = val;
            i82092aa_update(dev);
            break;

        default:
            break;
    }
}

/* PCIRST#: configuration space and the socket registers to their defaults,
   so no ports, no windows and INTA# released. */
static void
i82092aa_reset(void *priv)
{
    i82092aa_t *dev = (i82092aa_t *) priv;

    i82092aa_conf_reset(dev);
    i82092aa_update(dev);
    pcic_regs_reset(dev->pcic);
}

static void
i82092aa_close(void *priv)
{
    i82092aa_t *dev = (i82092aa_t *) priv;

    pcic_destroy(dev->pcic);
    free(dev);
}

static void *
i82092aa_init(const device_t *info)
{
    i82092aa_t *dev = (i82092aa_t *) calloc(1, sizeof(i82092aa_t));

    dev->sockets = (int) info->local;
    dev->pcic    = pcic_create(PCIC_CHIP_I82092AA, dev->sockets);
    if (!dev->pcic) {   /* another controller came first */
        free(dev);
        return NULL;
    }

    i82092aa_conf_reset(dev);
    pci_add_card(PCI_ADD_NORMAL, i82092aa_read, i82092aa_write, dev, &dev->slot);
    i82092aa_update(dev);

    return dev;
}

const device_t i82092aa_device = {
    .name          = "Intel 82092AA PCI to PCMCIA bridge (2 sockets)",
    .internal_name = "i82092aa",
    .flags         = DEVICE_PCI,
    .local         = 2,
    .init          = i82092aa_init,
    .close         = i82092aa_close,
    .reset         = i82092aa_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i82092aa_4_device = {
    .name          = "Intel 82092AA PCI to PCMCIA bridge (4 sockets)",
    .internal_name = "i82092aa_4",
    .flags         = DEVICE_PCI,
    .local         = 4,
    .init          = i82092aa_init,
    .close         = i82092aa_close,
    .reset         = i82092aa_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
