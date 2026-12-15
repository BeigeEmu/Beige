/*
 * Beige       A hypervisor and IBM PC system emulator.
 *
 *             The Cirrus Logic CL-PD6729 PCI-to-PCMCIA host adapter: the
 *             82365SL-compatible register set of pcic_pd6722.c (its registers
 *             and interrupt pins are there), two sockets, behind a relocatable PCI I/O BAR.  The PC Card slots of the
 *             IBM ThinkPad 380D, among other laptops, and of PCI PC Card
 *             adapters.
 *
 * ---------------------------------------------------------------------------
 *
 * Sources: the CL-PD6729 Preliminary Data Sheet v2.0 (January 1997), and
 * a physical ThinkPad 380D (PCI configuration space, Linux 2.4 and Windows
 * 98 SE boot logs).  Where a choice rests on neither, it says so.
 *
 * PCI configuration space (data sheet chapter 5; the 380D's agrees):
 *
 *   00  1013h:1100h       08  revision 07h (the 380D's), class 060500h
 *   04  command: I/O (bit 0) and memory (bit 1) space enables gate the
 *       Operation registers and every window; bits 6 and 8 kept; bit 7
 *       (stepping) reads 1.  Status reads 0400h: slow DEVSEL
 *   10  Base Address 0: four I/O ports, Index at +0 and Data at +1; +2 and
 *       +3 are ignored
 *   3C  interrupt line kept, pin 01h (INTA#)
 *
 * What it adds to the 82365SL register set (data sheet chapters 7-10):
 *
 *   00h  Chip Revision 82h: memory and I/O interface, revision 2
 *   01h  Interface Status bit 7 always reads 1
 *   03h  bit 4 (Manage Int Enable) set: no management interrupts
 *   16h  Misc Control 1: kept; bits 6:5 are scratchpad, *not* the 82365
 *        software interrupt.  (Consistent with the 380D: its Linux 2.4
 *        i82365 probe found no status change IRQ, polled, and listed
 *        the default ISA IRQs.)
 *   1Fh  Chip Information bits 5:0 = 21h, the revision that has the
 *        identification registers behind 2Fh (data sheet: 21h/E1h).
 *        Inference: the 380D's chip (PCI revision 07h) is that late.
 *   36h  Card I/O Map 0-1 offsets
 *   2Fh, behind 2Eh (Extended Index, 8 bits):
 *     03h  Extension Control 1: bit 0 VCC Power locked, bit 1 VCC Power
 *          kept when a card is removed (else cleared), bits 3 and 4
 *          card and management IRQ outputs active-low open-drain (PCI
 *          INT#) instead of active-high (ISA IRQ), bit 5 card detect and
 *          voltage sense pull-ups off
 *     05h-09h  memory windows 0-4, A31-A24
 *     0Ah  socket B only (6Fh): External Data, the voltage sense pins.
 *          Every card here reads as a 5 V card, VS1 and VS2 open (high),
 *          as an empty socket does; with the pull-ups off, low
 *          (inference)
 *     25h  Misc Control 3, kept
 *     34h-37h  read-only: mask revision (07h: data sheet, the PCI revision
 *          for revision E and later), product ID 20h, capabilities 21h, 00h
 *     38h-3Bh  Device Implementation bytes, read/write, chip-wide, reset
 *          to the data sheet's 09h, 53h, 04h, 00h
 *   Other extended indexes below 40h are kept per socket; at and above it
 *   they read FFh and ignore writes, logged.
 *
 * Interrupts.  Ten pins, IRQ3/INTA#, IRQ4/INTB#, IRQ5/INTC#, IRQ7/INTD#,
 * IRQ9-12, IRQ14 and IRQ15, each steered to by its level in 03h (card) and
 * 05h (management).  How they are wired is the board's ("Interrupt
 * wiring"):
 *
 *   - ISA IRQs, the default, as on the 380D (its PCI interrupt line is
 *     unassigned, Linux found it with ISA IRQs and Windows 98 used them):
 *     each pin is its ISA IRQ.  Windows 98's in-box driver assumes this:
 *     it steers cards to ISA levels and never sets Extension Control 1
 *     (emulation, Windows 98 SE on a P2B-LS).  A pin made open-drain on an
 *     ISA line is not modelled: logged, no interrupt.
 *   - PCI INTA#, as on an add-in card: only IRQ3/INTA# is connected, to
 *     the slot's INTA#.  Open-drain, an active output asserts it.  Left
 *     active-high, the pin drives the line low -- asserts it -- while the
 *     output is inactive (inference from the pin types), logged.
 *
 * From 86Box, on Beige's socket core.
 *
 * Not modelled: suspend and the low-power modes, ring indicate and
 * speaker, timing registers (kept), ATA mode, Zoomed Video (Misc Control
 * 1 bit 0, Misc Control 3).
 *
 * Authors:    Dizzy O'Malley-Morrison
 *
 *             Copyright 2026 Dizzy O'Malley-Morrison.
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

#define PD6729_VENDOR   0x1013
#define PD6729_DEVICE   0x1100

#define CMD_IO          0x01
#define CMD_MEM         0x02
#define CMD_RW_LOW      0x43 /* I/O, memory, parity error response */
#define CMD_STEPPING    0x80

#define WIRING_PCI      0
#define WIRING_ISA      1

typedef struct pd6729_t {
    pcic_t  *pcic;
    uint16_t command;
    uint32_t bar;
    uint8_t  int_line;
    uint8_t  pci_slot;
    uint8_t  irq_state;
} pd6729_t;

static void
pd6729_inta(void *priv, int level)
{
    pd6729_t *dev = (pd6729_t *) priv;

    if (level)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

/* --- PCI ------------------------------------------------------------------ */

/* The Operation registers at Base Address 0 while I/O space is on; every
   window only while its space is. */
static void
pd6729_decode(pd6729_t *dev)
{
    const uint32_t base = dev->bar & 0xfffffffc;

    pcic_set_ports(dev->pcic, base & 0xffff, (dev->command & CMD_IO) && base && (base < 0x10000));
    pcic_set_io_enable(dev->pcic, dev->command & CMD_IO);
    pcic_set_mem_enable(dev->pcic, dev->command & CMD_MEM);
}

static uint8_t
pd6729_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const pd6729_t *dev = (pd6729_t *) priv;

    switch (addr) {
        case 0x00:
            return PD6729_VENDOR & 0xff;
        case 0x01:
            return PD6729_VENDOR >> 8;
        case 0x02:
            return PD6729_DEVICE & 0xff;
        case 0x03:
            return PD6729_DEVICE >> 8;
        case 0x04:
            return (dev->command & CMD_RW_LOW) | CMD_STEPPING;
        case 0x05:
            return dev->command >> 8;
        case 0x07:
            return 0x04;   /* DEVSEL# timing: slow */
        case 0x08:
            return PD6729_REVISION;
        case 0x0a:
            return 0x05;   /* class 060500h: PCI-to-PCMCIA bridge */
        case 0x0b:
            return 0x06;
        case 0x10:
            return (dev->bar & 0xfc) | 0x01;
        case 0x11 ... 0x13:
            return dev->bar >> ((addr & 3) << 3);
        case 0x3c:
            return dev->int_line;
        case 0x3d:
            return PCI_INTA;
        default:
            return 0x00;
    }
}

static void
pd6729_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    pd6729_t *dev = (pd6729_t *) priv;

    switch (addr) {
        case 0x04:
            dev->command = (dev->command & 0x0100) | (val & CMD_RW_LOW);
            pd6729_decode(dev);
            break;
        case 0x05:
            dev->command = (dev->command & 0x00ff) | ((val & 0x01) << 8);
            break;
        case 0x10 ... 0x13: {
            const int shift = (addr & 3) << 3;

            dev->bar = (dev->bar & ~(0xffu << shift)) | ((uint32_t) val << shift);
            dev->bar &= 0xfffffffc;
            pd6729_decode(dev);
            break;
        }
        case 0x3c:
            dev->int_line = val;
            break;
        default:
            break;
    }
}

/* --- Device --------------------------------------------------------------- */

static void
pd6729_reset(void *priv)
{
    pd6729_t *dev = (pd6729_t *) priv;

    dev->command  = 0;
    dev->bar      = 0;
    dev->int_line = 0;
    pd6729_decode(dev);
    pcic_regs_reset(dev->pcic);
}

static void *
pd6729_init(const device_t *info)
{
    pd6729_t *dev = (pd6729_t *) calloc(1, sizeof(pd6729_t));

    dev->pcic = pcic_create(PCIC_CHIP_PD6729, 2);
    if (!dev->pcic) {   /* another controller came first */
        free(dev);
        return NULL;
    }
    pcic_set_pd6729_wiring(dev->pcic, info->local || (device_get_config_int("irq_wiring") == WIRING_ISA), pd6729_inta, dev);
    pd6729_decode(dev);   /* PCI command clear */
    pci_add_card(PCI_ADD_NORMAL, pd6729_pci_read, pd6729_pci_write, dev, &dev->pci_slot);
    return dev;
}

static void
pd6729_close(void *priv)
{
    pd6729_t *dev = (pd6729_t *) priv;

    pcic_destroy(dev->pcic);
    free(dev);
}

static const device_config_t pd6729_config[] = {
    // clang-format off
    {
        .name        = "irq_wiring",
        .description = "Interrupt wiring",
        .type        = CONFIG_SELECTION,
        .default_int = WIRING_ISA,
        .selection   = {
            { .description = "ISA IRQs (laptop)",       .value = WIRING_ISA },
            { .description = "PCI INTA# (add-in card)", .value = WIRING_PCI },
            { .description = ""                                             }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pcic_pd6729_device = {
    .name          = "Cirrus Logic CL-PD6729 PC Card controller",
    .internal_name = "pcic_pd6729",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = pd6729_init,
    .close         = pd6729_close,
    .reset         = pd6729_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pd6729_config
};

/* On a board, its interrupt pins wired to ISA IRQs (the ThinkPad 380D). */
const device_t pcic_pd6729_onboard_device = {
    .name          = "Cirrus Logic CL-PD6729 PC Card controller (on board)",
    .internal_name = "pcic_pd6729_onboard",
    .flags         = DEVICE_PCI,
    .local         = 1,
    .init          = pd6729_init,
    .close         = pd6729_close,
    .reset         = pd6729_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
