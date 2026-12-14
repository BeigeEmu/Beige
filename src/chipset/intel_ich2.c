/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of the Intel 82801BA I/O Controller Hub 2 (ICH2),
 *          device 31: the LPC bridge with its DMA, timers, RTC, power
 *          management (acpi.c) and GPIOs (function 0), IDE (1), the two
 *          UHCI USB controllers (2 and 4, usb_uhci.c), SMBus (3) and the
 *          AC'97 audio and modem controllers (5 and 6, snd_ac97_ich.c).
 *          Device 30, the hub interface to PCI bridge, is pci_bridge.c's.
 *
 *          There is no ICH2 datasheet among the documents: its registers
 *          are the ICH4 datasheet's (82801DB, May 2002), which grew out of
 *          the ICH2, with the ICH2's own layout where it differs -- the
 *          USB controllers in device 31 (the ICH4 has them in device 29),
 *          GPE0/GPE1 as 16-bit halves (from its boards' FADTs) -- and the
 *          ICH2 IDE Programmer's Reference Manual for function 1. Not
 *          emulated: the LAN controller (device 8 behind the bridge), the
 *          I/O APIC (none of the boards' BIOSes has an MP or MADT table),
 *          the TCO timer and the LPC decode ranges (every LPC device
 *          decodes as it would on ISA).
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/dma.h>
#include <beige/io.h>
#include <beige/device.h>
#include <beige/apm.h>
#include <beige/keyboard.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/timer.h>
#include <beige/nvr.h>
#include <beige/acpi.h>
#include <beige/pci.h>
#include <beige/pic.h>
#include <beige/pit.h>
#include <beige/plat.h>
#include <beige/plat_unused.h>
#include <beige/port_92.h>
#include <beige/hdc.h>
#include <beige/hdc_ide.h>
#include <beige/hdc_ide_sff8038i.h>
#include <beige/usb.h>
#include <beige/usb_next.h>
#include <beige/smbus.h>
#include <beige/snd_ac97.h>
#include <beige/chipset.h>
#include <beige/flash.h>

#define ICH2_REV 0x05 /* B1 stepping */

typedef struct ich2_t {
    uint8_t        pci_slot;
    uint8_t        regs[5][256]; /* functions 0-4; 5 and 6 are the AC'97 controller's */
    uint8_t        freq_strap;   /* GEN_STS 11:8 (D5h 3:0): RTC well, kept across resets */
    uint8_t        gpio[64];
    uint16_t       gpio_base;
    uint16_t       acpi_base;
    uint32_t       gpi_level; /* the board's GPI pins */
    sff8038i_t    *bm[2];
    uhci_t        *uhci[2];
    smbus_piix4_t *smbus;
    acpi_t        *acpi;
    nvr_t         *nvr;
    port_92_t     *port_92;
    void          *ac97;
    void          *ioapic;    /* Beige: the board's I/O APIC, for SCI_IRQ_SEL 100b-111b */
    uint8_t        sci_pin;   /* the I/O APIC input SCI is steered to (20-23), 0 for none */
    uint8_t        sci_level; /* SCI as the ACPI block raises it */
} ich2_t;

#ifdef ENABLE_ICH2_LOG
int ich2_do_log = ENABLE_ICH2_LOG;

static void
ich2_log(const char *fmt, ...)
{
    va_list ap;

    if (ich2_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ich2_log(fmt, ...)
#endif

/* FUNC_DIS (F2h): bit n turns function n of device 31 off, 1-6. */
static int
ich2_func_disabled(const ich2_t *dev, int func)
{
    const uint16_t dis = dev->regs[0][0xf2] | (dev->regs[0][0xf3] << 8);

    return (func >= 1) && (func <= 6) && (dis & (1 << func));
}

/* The SMBus I/O space: decoded with I/O space (PCICMD bit 0) and HST_EN
   (HOSTC bit 0) on, unless FUNC_DIS turns the function off (bit 3) without
   SMB_FOR_BIOS (bit 8), which leaves the I/O space decoded while the
   configuration space stays hidden (ICH2 datasheet 9.1.35; ASUS's BIOSes,
   the P4B's, and Award 6.00PG on the Biostar M6TSL, hide it so and keep
   using it). */
static void
ich2_smbus_remap(ich2_t *dev)
{
    const uint8_t *f3  = dev->regs[3];
    const uint16_t dis = dev->regs[0][0xf2] | (dev->regs[0][0xf3] << 8);

    smbus_piix4_remap(dev->smbus, (f3[0x21] << 8) | (f3[0x20] & 0xf0),
                      (f3[0x04] & 0x01) && (f3[0x40] & 0x01) && (!(dis & 0x0008) || (dis & 0x0100)));
}

/* ------------------------------------------------------------ IDE (F1) --- */

static void
ich2_ide_handlers(ich2_t *dev, int bus)
{
    const uint8_t *fregs = dev->regs[1];
    const int      on    = (fregs[0x04] & 0x01) && !ich2_func_disabled(dev, 1);

    if (bus & 0x01) {
        ide_pri_disable();
        if (on && (fregs[0x41] & 0x80))
            ide_pri_enable();
    }

    if (bus & 0x02) {
        ide_sec_disable();
        if (on && (fregs[0x43] & 0x80))
            ide_sec_enable();
    }
}

static void
ich2_ide_bm_handlers(ich2_t *dev)
{
    const uint16_t base = (dev->regs[1][0x20] & 0xf0) | (dev->regs[1][0x21] << 8);
    const int      on   = (dev->regs[1][0x04] & 0x01) && !ich2_func_disabled(dev, 1);

    sff_bus_master_handler(dev->bm[0], on, base);
    sff_bus_master_handler(dev->bm[1], on, base + 8);
}

/* --------------------------------------------------- RTC and GPIO (F0) --- */

/* The RTC at 70h/71h (aliased at 74h/75h), its upper 128 bytes at 72h/73h
   (76h/77h) with RTC_CONF's U128E; L128LOCK/U128LOCK lock bytes 38h-3Fh of
   each bank (9.1.25). */
static void
ich2_nvr_handlers(ich2_t *dev)
{
    const uint8_t conf = dev->regs[0][0xd8];

    nvr_at_handler(0, 0x0072, dev->nvr);
    nvr_at_handler(0, 0x0076, dev->nvr);
    if (conf & 0x04) {
        nvr_at_handler(1, 0x0072, dev->nvr);
        nvr_at_handler(1, 0x0076, dev->nvr);
    }
    nvr_wp_set(!!(conf & 0x08), 0, dev->nvr);
    nvr_wp_set(!!(conf & 0x10), 1, dev->nvr);
}

/* GPIO registers (9.10, the ICH2's 64-byte block): GPIO_USE_SEL 00h,
   GP_IO_SEL 04h, GP_LVL 0Ch, GPO_BLINK 18h, GPI_INV 2Ch, and the second
   bank's GPIO_USE_SEL2 30h, GP_IO_SEL2 34h, GP_LVL2 38h. An input reads the
   board's level. */
static uint8_t
ich2_gpio_read(uint16_t port, void *priv)
{
    const ich2_t  *dev = (ich2_t *) priv;
    const uint8_t  reg = port & 0x3f;
    uint8_t        ret = dev->gpio[reg];

    if ((reg >= 0x0c) && (reg <= 0x0f)) {
        const uint8_t in = dev->gpio[0x04 + (reg & 3)];

        ret = (ret & ~in) | ((dev->gpi_level >> ((reg & 3) << 3)) & in);
    }

    return ret;
}

static void
ich2_gpio_write(uint16_t port, uint8_t val, void *priv)
{
    ich2_t       *dev = (ich2_t *) priv;
    const uint8_t reg = port & 0x3f;

    switch (reg) {
        case 0x00 ... 0x07:
        case 0x0c ... 0x0f:
        case 0x18 ... 0x1b:
        case 0x2c ... 0x2f:
        case 0x30 ... 0x37:
        case 0x38 ... 0x3b:
            dev->gpio[reg] = val;
            break;
        default:
            break;
    }
}

static void
ich2_gpio_handlers(ich2_t *dev)
{
    if (dev->gpio_base)
        io_removehandler(dev->gpio_base, 0x40, ich2_gpio_read, NULL, NULL, ich2_gpio_write, NULL, NULL, dev);

    dev->gpio_base = (dev->regs[0][0x58] & 0xc0) | (dev->regs[0][0x59] << 8);

    if (dev->gpio_base && (dev->regs[0][0x5c] & 0x10))
        io_sethandler(dev->gpio_base, 0x40, ich2_gpio_read, NULL, NULL, ich2_gpio_write, NULL, NULL, dev);
}

static void
ich2_gpio_reset(ich2_t *dev)
{
    memset(dev->gpio, 0x00, sizeof(dev->gpio));
    /* The ICH4's defaults for the pins the ICH2 has. */
    dev->gpio[0x00] = 0x80;
    dev->gpio[0x01] = 0x31;
    dev->gpio[0x02] = 0x00;
    dev->gpio[0x03] = 0x1a;
    dev->gpio[0x04] = 0xff;
    dev->gpio[0x05] = 0xff;
    dev->gpio[0x0e] = 0x00;
    dev->gpio[0x0f] = 0x1f;
}

/* SCI on I/O APIC inputs 20-23: a level source of its own on that input,
   shared with PIRQE-H, the polarity the OS programs for it. */
static void
ich2_sci_apic_update(ich2_t *dev)
{
    if (dev->ioapic == NULL)
        return;
    for (uint8_t pin = 20; pin <= 23; pin++)
        ioapic_chip_irq(dev->ioapic, pin, dev->sci_level && (pin == dev->sci_pin));
}

static void
ich2_acpi_sci(void *priv, int set)
{
    ich2_t *dev = (ich2_t *) priv;

    dev->sci_level = !!set;
    ich2_sci_apic_update(dev);
}

void
ich2_set_ioapic(void *priv, void *ioapic)
{
    ich2_t *dev = (ich2_t *) priv;

    if (dev == NULL)
        return;
    dev->ioapic = ioapic;
    ich2_sci_apic_update(dev);
}

static void
ich2_acpi_handlers(ich2_t *dev)
{
    const uint8_t *fregs = dev->regs[0];
    const uint8_t  sel   = fregs[0x44] & 0x07;
    static const int sci_irq[4] = { 9, 10, 11, 9 };

    dev->acpi_base = (fregs[0x40] & 0x80) | (fregs[0x41] << 8);
    acpi_update_io_mapping(dev->acpi, dev->acpi_base, !!(fregs[0x44] & 0x10));
    /* SCI_IRQ_SEL (datasheet 290687-002, 9.1.11): 000-010 IRQ 9-11 (011
       reserved), 100-111 IRQ 20-23, the I/O APIC's inputs only: no 8259
       line then. The ASUS P4B's BIOS selects IRQ 22 (110b) and its MADT
       says ISA IRQ 9 -> GSI 22, level low; with the SCI left on IRQ 9
       Windows 2000's ACPI HAL never got it, never carried the PM timer's
       top bit and its performance counter wrapped every 4.7 s. */
    if (sel & 0x04) {
        dev->sci_pin = 20 + (sel & 0x03);
        acpi_set_irq_line(dev->acpi, 0);
    } else {
        dev->sci_pin = 0;
        acpi_set_irq_line(dev->acpi, sci_irq[sel]);
    }
    ich2_sci_apic_update(dev);
}

/* BIOSWE (BIOS_CNTL bit 0) lets writes through to the firmware hub. */
static int
ich2_bios_write_gate(UNUSED(uint32_t addr), void *priv)
{
    const ich2_t *dev = (const ich2_t *) priv;

    return !!(dev->regs[0][0x4e] & 0x01);
}

/* -------------------------------------------------- legacy USB SMIs --- */

static void
ich2_usb1_legacy_smi(void *priv, int event)
{
    ich2_t *dev = (ich2_t *) priv;

    acpi_ich_usb_legacy(dev->acpi, 0, event);
}

static void
ich2_usb2_legacy_smi(void *priv, int event)
{
    ich2_t *dev = (ich2_t *) priv;

    acpi_ich_usb_legacy(dev->acpi, 1, event);
}

/* --------------------------------------------------------- PCI space --- */

static void
ich2_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    ich2_t  *dev = (ich2_t *) priv;
    uint8_t *fregs;

    if (func > 6)
        return;

    ich2_log("ICH2: write %i:%02X = %02X\n", func, addr, val);

    if (ich2_func_disabled(dev, func))
        return;

    if (func >= 5) {
        if (dev->ac97)
            ac97_ich_pci_write(dev->ac97, func - 5, addr, val);
        return;
    }

    if ((func == 2) || (func == 4)) {
        uhci_pci_write(0, addr, 1, val, dev->uhci[func >> 2]);
        return;
    }

    fregs = dev->regs[func];

    if (func == 0)
        switch (addr) {
            case 0x07:
                fregs[0x07] &= ~(val & 0xf9);
                break;
            case 0x40:
                fregs[0x40] = (val & 0x80) | 0x01;
                ich2_acpi_handlers(dev);
                break;
            case 0x41:
                fregs[0x41] = val;
                ich2_acpi_handlers(dev);
                break;
            case 0x44:
                fregs[0x44] = val & 0x17;
                ich2_acpi_handlers(dev);
                break;
            case 0x4e:
                /* BIOS_CNTL: BIOSWE, BLE (write once). */
                fregs[0x4e] = (fregs[0x4e] & 0x02) | (val & 0x03);
                break;
            case 0x54:
                fregs[0x54] = val & 0x8f;
                break;
            case 0x58:
                fregs[0x58] = (val & 0xc0) | 0x01;
                ich2_gpio_handlers(dev);
                break;
            case 0x59:
                fregs[0x59] = val;
                ich2_gpio_handlers(dev);
                break;
            case 0x5c:
                fregs[0x5c] = val & 0x10;
                ich2_gpio_handlers(dev);
                break;
            case 0x60:
            case 0x61:
            case 0x62:
            case 0x63:
            case 0x68:
            case 0x69:
            case 0x6a:
            case 0x6b:
                /* PIRQ[A-D]_ROUT, PIRQ[E-H]_ROUT: IRQEN# (bit 7), IRQ 3-7,
                   9-12, 14, 15. */
                fregs[addr] = val & 0x8f;
                pci_set_irq_routing(PCI_INTA + (addr & 0x03) + ((addr & 0x08) ? 4 : 0),
                                    (val & 0x80) ? PCI_IRQ_DISABLED : (val & 0x0f));
                break;
            case 0x64:
                fregs[0x64] = val & 0xc3;
                break;
            case 0x88:
                fregs[0x88] = val & 0x04;
                break;
            case 0x8a:
                fregs[0x8a] &= ~(val & 0x04);
                break;
            case 0x90:
            case 0x91:
                fregs[addr] = val;
                break;
            case 0xa0:
                fregs[0xa0] = val & 0x7f;
                acpi_ich_set_rates(dev->acpi, fregs[0xa0] & 0x03, fregs[0xa4] >> 6);
                break;
            case 0xa1:
                fregs[0xa1] = val & 0x07;
                break;
            case 0xa2:
                fregs[0xa2] = (fregs[0xa2] & ~(val & 0x1b)) | (val & 0x60);
                break;
            case 0xa4:
                fregs[0xa4] = (fregs[0xa4] & ~(val & 0x02)) | (val & 0xc5);
                acpi_ich_set_rates(dev->acpi, fregs[0xa0] & 0x03, fregs[0xa4] >> 6);
                break;
            case 0xb8:
            case 0xb9:
            case 0xba:
            case 0xbb:
                /* GPI_ROUT: each GPI's GPE1 event to SMI# or SCI (9.8.1.4). */
                fregs[addr] = val;
                acpi_ich_set_gpi_rout(dev->acpi, fregs[0xb8] | (fregs[0xb9] << 8) |
                                                 (fregs[0xba] << 16) | ((uint32_t) fregs[0xbb] << 24));
                break;
            case 0xc0:
            case 0xc4 ... 0xcb:
                fregs[addr] = val;
                break;
            case 0xd0:
                fregs[0xd0] = val & 0xc3;
                /* ALTACC_EN: the read-back of write-only registers. */
                alt_access  = !!(val & 0x40);
                break;
            case 0xd1:
                fregs[0xd1] = val & 0x39;
                break;
            case 0xd2:
            case 0xd3:
                fregs[addr] = val & ((addr == 0xd3) ? 0x03 : 0x0f);
                break;
            case 0xd4:
                fregs[0xd4] = (fregs[0xd4] & 0xfc) | (val & 0x02);
                acpi_ich_set_no_reboot(dev->acpi, !!(fregs[0xd4] & 0x02));
                break;
            case 0xd5:
                /* FREQ_STRAP: in the RTC well, writable only while
                   SAFE_MODE (D4h bit 2) is clear (9.1.23) */
                if (!(fregs[0xd4] & 0x04))
                    dev->freq_strap = val & 0x0f;
                fregs[0xd5] = dev->freq_strap;
                break;
            case 0xd8:
                /* RTC_CONF: the locks are write-once. */
                fregs[0xd8] = (fregs[0xd8] & 0x18) | (val & 0x1c);
                ich2_nvr_handlers(dev);
                break;
            case 0xe0:
                fregs[0xe0] = val & 0x77;
                break;
            case 0xe1:
                fregs[0xe1] = val & 0x13;
                break;
            case 0xe2:
                fregs[0xe2] = val & 0x3b;
                break;
            case 0xe3:
                fregs[0xe3] = val & 0xc0;
                break;
            case 0xe4:
                fregs[0xe4] = val & 0x81;
                break;
            case 0xe5:
                fregs[0xe5] = val;
                break;
            case 0xe6:
                fregs[0xe6] = val;
                break;
            case 0xe7:
                fregs[0xe7] = val & 0x38;
                break;
            case 0xe8 ... 0xeb:
            case 0xee ... 0xef:
                fregs[addr] = val;
                break;
            case 0xec:
                fregs[0xec] = val & 0xf1;
                break;
            case 0xed:
                fregs[0xed] = val;
                break;
            case 0xf0:
                fregs[0xf0] = val & 0x0f;
                break;
            case 0xf2:
                /* FUNC_DIS: IDE (1), USB1 (2), SMBus (3), USB2 (4), AC'97
                   audio (5) and modem (6). */
                fregs[0xf2] = val & 0x7e;
                ich2_ide_handlers(dev, 0x03);
                ich2_ide_bm_handlers(dev);
                if (fregs[0xf2] & 0x04)
                    uhci_pci_write(0, 0x04, 1, 0x00, dev->uhci[0]);
                if (fregs[0xf2] & 0x10)
                    uhci_pci_write(0, 0x04, 1, 0x00, dev->uhci[1]);
                ich2_smbus_remap(dev);
                if (dev->ac97)
                    ac97_ich_set_disabled(dev->ac97, !!(fregs[0xf2] & 0x20), !!(fregs[0xf2] & 0x40));
                break;
            case 0xf3:
                /* FUNC_DIS 15:8: SMB_FOR_BIOS (bit 8) alone */
                fregs[0xf3] = val & 0x01;
                ich2_smbus_remap(dev);
                break;
            default:
                break;
        }
    else if (func == 1)
        switch (addr) {
            case 0x04:
                fregs[0x04] = val & 0x05;
                ich2_ide_handlers(dev, 0x03);
                ich2_ide_bm_handlers(dev);
                break;
            case 0x07:
                fregs[0x07] &= ~(val & 0x38);
                break;
            case 0x0d:
                fregs[0x0d] = val & 0xf0;
                break;
            case 0x20:
                fregs[0x20] = (val & 0xf0) | 0x01;
                ich2_ide_bm_handlers(dev);
                break;
            case 0x2c ... 0x2f:
                /* Subsystem IDs, write-once (bit 0 of FFh remembers). */
                if (!(fregs[0xff] & 0x01))
                    fregs[addr] = val;
                if (addr == 0x2f)
                    fregs[0xff] |= 0x01;
                break;
            case 0x21:
                fregs[0x21] = val;
                ich2_ide_bm_handlers(dev);
                break;
            case 0x40:
            case 0x42:
                fregs[addr] = val;
                break;
            case 0x41:
            case 0x43:
                /* IDETIM: IDE Decode Enable (bit 15). */
                fregs[addr] = val & 0xf3;
                ich2_ide_handlers(dev, 1 << !!(addr & 0x02));
                break;
            case 0x44:
                fregs[0x44] = val;
                break;
            case 0x48:
                fregs[0x48] = val & 0x0f;
                break;
            case 0x4a:
            case 0x4b:
                fregs[addr] = val & 0x33;
                break;
            case 0x54:
                /* IDE_CONFIG: the 66/100 MHz clocks and 80-conductor cable
                   reporting bits (the IDE PRM's 6.1.2). */
                fregs[0x54] = val;
                break;
            case 0x55:
                fregs[0x55] = val & 0xf4;
                break;
            default:
                break;
        }
    else if (func == 3)
        switch (addr) {
            case 0x04:
                fregs[0x04] = val & 0x01;
                ich2_smbus_remap(dev);
                break;
            case 0x07:
                fregs[0x07] &= ~(val & 0x0e);
                break;
            case 0x20:
                fregs[0x20] = (val & 0xf0) | 0x01;
                ich2_smbus_remap(dev);
                break;
            case 0x21:
                fregs[0x21] = val;
                ich2_smbus_remap(dev);
                break;
            case 0x2c ... 0x2f:
                if (!(fregs[0xff] & 0x01))
                    fregs[addr] = val;
                if (addr == 0x2f)
                    fregs[0xff] |= 0x01;
                break;
            case 0x3c:
                fregs[0x3c] = val;
                break;
            case 0x40:
                /* HOSTC: HST_EN (bit 0), SMB_SMI_EN, I2C_EN. */
                fregs[0x40] = val & 0x07;
                ich2_smbus_remap(dev);
                break;
            default:
                break;
        }
}

static uint8_t
ich2_read(int func, int addr, UNUSED(int len), void *priv)
{
    ich2_t *dev = (ich2_t *) priv;
    uint8_t ret = 0xff;

    if ((func > 6) || ich2_func_disabled(dev, func))
        return 0xff;

    if (func >= 5)
        ret = dev->ac97 ? ac97_ich_pci_read(dev->ac97, func - 5, addr) : 0xff;
    else if ((func == 2) || (func == 4))
        ret = uhci_pci_read(0, addr, 1, dev->uhci[func >> 2]);
    else if (((func == 1) || (func == 3)) && (addr == 0xff))
        ret = 0x00; /* reserved; it holds the subsystem IDs' write-once flag */
    else
        ret = dev->regs[func][addr];

    ich2_log("ICH2: read %i:%02X = %02X\n", func, addr, ret);

    return ret;
}

static void
ich2_reset_regs(ich2_t *dev)
{
    static const uint16_t ids[5] = { 0x2440, 0x244b, 0x2442, 0x2443, 0x2444 };
    uint8_t              *fregs;

    for (uint8_t i = 0; i < 5; i++) {
        if ((i == 2) || (i == 4))
            continue;
        memset(dev->regs[i], 0x00, 256);
        dev->regs[i][0x00] = 0x86;
        dev->regs[i][0x01] = 0x80;
        dev->regs[i][0x02] = ids[i] & 0xff;
        dev->regs[i][0x03] = ids[i] >> 8;
        dev->regs[i][0x08] = ICH2_REV;
    }

    /* Function 0: the LPC bridge (9.1). */
    fregs        = dev->regs[0];
    fregs[0x04]  = 0x0f;
    fregs[0x06]  = 0x80;
    fregs[0x07]  = 0x02;
    fregs[0x0a]  = 0x01;
    fregs[0x0b]  = 0x06;
    fregs[0x0e]  = 0x80;
    fregs[0x40]  = 0x01;
    fregs[0x58]  = 0x01;
    fregs[0x60]  = fregs[0x61] = fregs[0x62] = fregs[0x63] = 0x80;
    fregs[0x64]  = 0x10;
    fregs[0x68]  = fregs[0x69] = fregs[0x6a] = fregs[0x6b] = 0x80;
    fregs[0xd4]  = 0x00;
    /* FREQ_STRAP survives every reset but RTCRST# (5.13.8, Table 5-30): the
       P4B's boot block compares it with the processor's ratio and resets
       the machine until they match. */
    fregs[0xd5]  = dev->freq_strap;
    fregs[0xe1]  = 0x00;
    fregs[0xe3]  = 0xff;
    fregs[0xe8]  = 0x33;
    fregs[0xe9]  = 0x22;
    fregs[0xea]  = 0x11;
    fregs[0xeb]  = 0x00;
    fregs[0xee]  = 0x78;
    fregs[0xef]  = 0x56;
    fregs[0xf0]  = 0x0f;

    /* Function 1: IDE, legacy mode only (programming interface 80h), with
       no interrupt line or pin (new with the ICH3, the IDE PRM's 4.1.1):
       Windows 98 gave the secondary channel no resources while the
       function asked for a PCI interrupt. */
    fregs        = dev->regs[1];
    fregs[0x06]  = 0x80;
    fregs[0x07]  = 0x02;
    fregs[0x09]  = 0x80;
    fregs[0x0a]  = 0x01;
    fregs[0x0b]  = 0x01;
    fregs[0x20]  = 0x01;

    /* Function 3: SMBus. */
    fregs        = dev->regs[3];
    fregs[0x06]  = 0x80;
    fregs[0x07]  = 0x02;
    fregs[0x0a]  = 0x05;
    fregs[0x0b]  = 0x0c;
    fregs[0x20]  = 0x01;
    fregs[0x3d]  = 0x02;

    for (uint8_t i = 0; i < 4; i++) {
        pci_set_irq_routing(PCI_INTA + i, PCI_IRQ_DISABLED);
        pci_set_irq_routing(PCI_INTA + 4 + i, PCI_IRQ_DISABLED);
    }

    ich2_gpio_reset(dev);
}

static void
ich2_reset(void *priv)
{
    ich2_t *dev = (ich2_t *) priv;

    ich2_reset_regs(dev);

    alt_access = 0;

    sff_bus_master_reset(dev->bm[0]);
    sff_bus_master_reset(dev->bm[1]);
    ich2_ide_handlers(dev, 0x03);
    ich2_ide_bm_handlers(dev);

    uhci_onboard_reset(dev->uhci[0]);
    uhci_onboard_reset(dev->uhci[1]);

    smbus_piix4_remap(dev->smbus, 0x0000, 0);
    ich2_gpio_handlers(dev);
    ich2_acpi_handlers(dev);
    acpi_ich_set_rates(dev->acpi, 0, 0);
    ich2_nvr_handlers(dev);

    if (dev->ac97)
        ac97_ich_set_disabled(dev->ac97, 0, 0);
}

static void
ich2_close(void *priv)
{
    ich2_t *dev = (ich2_t *) priv;

    if (flash_bios_write_gate_priv == dev) {
        flash_bios_write_gate      = NULL;
        flash_bios_write_gate_priv = NULL;
    }

    if (dev->uhci[1])
        uhci_onboard_close(dev->uhci[1]);
    if (dev->uhci[0])
        uhci_onboard_close(dev->uhci[0]);

    free(dev);
}

static void *
ich2_init(UNUSED(const device_t *info))
{
    ich2_t *dev = (ich2_t *) calloc(1, sizeof(ich2_t));

    dev->freq_strap = 0x0f; /* RTCRST# default: 1111b */

    const usbn_pci_id_t usb1_id = { 0x8086, 0x2442, ICH2_REV, 0x0000, 0x0000 };
    const usbn_pci_id_t usb2_id = { 0x8086, 0x2444, ICH2_REV, 0x0000, 0x0000 };

    pci_add_card(PCI_ADD_SOUTHBRIDGE, ich2_read, ich2_write, dev, &dev->pci_slot);

    flash_bios_write_gate      = ich2_bios_write_gate;
    flash_bios_write_gate_priv = dev;

    /* IDE: legacy IRQ 14 and 15. */
    dev->bm[0] = device_add_inst(&sff8038i_device, 1);
    dev->bm[1] = device_add_inst(&sff8038i_device, 2);
    for (uint8_t i = 0; i < 2; i++) {
        sff_set_slot(dev->bm[i], dev->pci_slot);
        sff_set_irq_pin(dev->bm[i], PCI_INTA);
        sff_set_irq_line(dev->bm[i], 14 + i);
        sff_set_irq_mode(dev->bm[i], IRQ_MODE_LEGACY);
    }

    /* USB: UHCI 1 (function 2) on INTD, UHCI 2 (function 4) on INTC, each
       with its legacy keyboard/mouse support SMIs through SMI_STS. */
    dev->uhci[0] = uhci_onboard_create(&usb1_id, ich2_usb1_legacy_smi, dev);
    uhci_onboard_set_irq(dev->uhci[0], &dev->pci_slot, PCI_INTD);
    dev->uhci[1] = uhci_onboard_create(&usb2_id, ich2_usb2_legacy_smi, dev);
    uhci_onboard_set_irq(dev->uhci[1], &dev->pci_slot, PCI_INTC);

    dev->nvr   = device_add_params(&nvr_at_device, (void *) (uintptr_t) NVR_PIIX4);
    dev->smbus = device_add(&ich_smbus_device);

    dev->acpi = device_add(&acpi_intel_ich2_device);
    acpi_set_slot(dev->acpi, dev->pci_slot);
    acpi_set_nvr(dev->acpi, dev->nvr);
    acpi_set_sci_hook(dev->acpi, ich2_acpi_sci, dev);

    /* AC'97: the audio and modem controllers on INTB. */
    dev->ac97 = device_add(&ac97_ich_device);
    ac97_ich_set_slot(dev->ac97, &dev->pci_slot, PCI_INTB);

    dev->gpi_level = 0xffffffff;

    dev->port_92 = device_add(&port_92_pci_device);

    cpu_set_isa_pci_div(4);
    dma_alias_set();

    nvr_at_handler(0, 0x0072, dev->nvr);
    nvr_at_handler(1, 0x0074, dev->nvr);

    ich2_reset(dev);

    return dev;
}

const device_t ich2_device = {
    .name          = "Intel 82801BA (ICH2)",
    .internal_name = "ich2",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = ich2_init,
    .close         = ich2_close,
    .reset         = ich2_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
