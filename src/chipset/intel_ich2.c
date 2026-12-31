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
 *          Registers from the ICH2 datasheet (82801BA/82801BAM, 290687-002)
 *          and its specification update (298242-027). The I/O APIC is
 *          ioapic.c's (IOAPIC_VARIANT_ICH2, on the boards that describe it:
 *          the P4B), decoded while GEN_CNTL's APIC_EN is set; the TCO timer
 *          and the power management are acpi.c's. The LAN controller
 *          (device 8 behind the bridge, an 82559-compatible MAC) is
 *          net_i8255x.c's ich2_lan_onboard_device, on the boards that have
 *          its PHY (the M6TSL). With POS_DEC_EN the Super I/O ranges LPC_EN
 *          and GEN1/GEN2_DEC leave off float (io_set_floated()); monitors
 *          4-7 without MONn_FWD_EN hold their cycles back; IRQ1LEN/IRQ12LEN
 *          are pic.c's latches, COPR_ERR_EN gates FERR# (fpu_ferr_irq_off),
 *          SIRQEN the serial IRQs (pic_set_serirq_block()); GPI levels set
 *          GPE1_STS (automation "acpi gpi"). Not emulated: the sound, MIDI,
 *          AdLib and game ranges of LPC_EN (a PCI card's legacy ports cannot
 *          be told from an LPC device's), the serial IRQ stream's modes, and
 *          the wake-up packet filters of the LAN controller.
 *
 *          Beige: the ICH (82801AA) and ICH0 (82801AB) are variants of the
 *          same code (ich_variants[]), from their datasheet (290655-003) and
 *          specification update (290677-014): one UHCI, PIRQA-D only, no
 *          TOP_SWAP, second firmware hub range, XAPIC_EN, TRP_FWD_EN or ATA/100,
 *          two I/O monitors instead of the device traps, GPIOs of their own;
 *          the ICH0 also without ATA/66, parity, Alert On LAN or CPU_BIST_EN.
 *          Reports\ICH vs ICH2 register diff 2026-12-15.md
 *          lists every difference.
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
#include <beige/ddma.h>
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

#define ICH2_REV 0x05 /* B5 stepping (spec update: B1 is 02h) */

/* Beige: the parts (device_t local). */
enum {
    ICH_82801BA = 0, /* ICH2 */
    ICH_82801AA,     /* ICH */
    ICH_82801AB      /* ICH0 */
};

typedef struct ich_variant_t {
    uint16_t ids[7];     /* D31:F0-F6; 0: no such function */
    uint8_t  rev;
    int      acpi_type;
    uint8_t  ich2;       /* PIRQE-H, TOP_SWAP, FWH_SEL2/FWH_DEC_EN2, XAPIC_EN,
                            TRP_FWD_EN and monitors 4-7, TMR, the second UHCI,
                            ATA/100, SMBus/IDE subsystem IDs written by the BIOS */
    uint8_t  parity;     /* D31:F0 PER, DPE, DPED */
    uint8_t  gen_sts_hi; /* GEN_STS 13:12 writable: TOP_SWAP, CPU_BIST_EN */
    uint8_t  ide54;      /* IDE_CONFIG 7:0, 15:8, 23:16 write masks */
    uint8_t  ide55;
    uint8_t  ide56;
    uint8_t  gen_cntl_hi; /* GEN_CNTL 31:24: default, write mask */
    uint8_t  gen_cntl_hi_mask;
    uint32_t gpio_def[4];   /* GPIO_USE_SEL, GP_IO_SEL, GP_LVL, GPO_BLINK */
    uint32_t gpio_wmask[4];
    uint32_t gpi_inv_mask;
    uint32_t gpio_core;     /* the core-well outputs a wake from S3 resets */
} ich_variant_t;

static const ich_variant_t ich_variants[3] = {
    [ICH_82801BA] = {
        .ids = { 0x2440, 0x244b, 0x2442, 0x2443, 0x2444, 0x2445, 0x2446 }, .rev = ICH2_REV,
        .acpi_type = ACPI_ICH_82801BA, .ich2 = 1, .parity = 1, .gen_sts_hi = 0x30,
        .ide54 = 0xff, .ide55 = 0xf4, .ide56 = 0x0f, .gen_cntl_hi = 0x00, .gen_cntl_hi_mask = 0x03,
        /* 9.10: USE_SEL 1A003180h, IO_SEL 0000FFFFh, GP_LVL 1B3F0000h, GPO_BLINK
           00040000h (GPIO18, the boot LED, blinks until the BIOS stops it). */
        .gpio_def = { 0x1a003180, 0x0000ffff, 0x1b3f0000, 0x00040000 },
        .gpio_wmask = { 0x0023083f, 0x1b000000, 0x1bff0000, 0x1bff0000 },
        .gpi_inv_mask = 0x000039db, .gpio_core = 0x1b000000
    },
    /* 290655 7.1-13 (IDs), specification update doc change 1 (revision 02h
       for every function: the B-1 stepping); GPIO 8.10, GEN_CNTL 8.1.21,
       IDE_CONFIG 9.1.17. */
    [ICH_82801AA] = {
        .ids = { 0x2410, 0x2411, 0x2412, 0x2413, 0x0000, 0x2415, 0x2416 }, .rev = 0x02,
        .acpi_type = ACPI_ICH_82801AA, .ich2 = 0, .parity = 1, .gen_sts_hi = 0x10,
        .ide54 = 0xff, .ide55 = 0x04, .ide56 = 0x00, .gen_cntl_hi = 0x00, .gen_cntl_hi_mask = 0x03,
        .gpio_def = { 0x00e03060, 0x0000ffff, 0x00200000, 0x00000000 },
        .gpio_wmask = { 0x0f000b83, 0x18000000, 0x1fe30000, 0x1be30000 },
        .gpi_inv_mask = 0x18003fe3, .gpio_core = 0x00e30000
    },
    /* The ICH0: no ATA/66 (IDE_CONFIG reads 0), parity, CPU_BIST_EN; GEN_CNTL
       bit 25 reads 1 (its default 02000000h). */
    [ICH_82801AB] = {
        .ids = { 0x2420, 0x2421, 0x2422, 0x2423, 0x0000, 0x2425, 0x2426 }, .rev = 0x02,
        .acpi_type = ACPI_ICH_82801AB, .ich2 = 0, .parity = 0, .gen_sts_hi = 0x00,
        .ide54 = 0x00, .ide55 = 0x04, .ide56 = 0x00, .gen_cntl_hi = 0x02, .gen_cntl_hi_mask = 0x01,
        .gpio_def = { 0x0ce030e0, 0x0000ffff, 0x00200000, 0x00000000 },
        .gpio_wmask = { 0x03000b03, 0x18000000, 0x1fe30000, 0x1be30000 },
        .gpi_inv_mask = 0x18003fe3, .gpio_core = 0x00e30000
    }
};

/* The device activity monitors' I/O traps (9.8.3.15-17): the four IDE
   drives' command and control blocks, the legacy devices (LPT, COMA, COMB,
   FDC), audio (SB16 and MSS), MIDI, AdLib, the KBC and monitors 4-7. */
#define ICH2_TRAPS 23

struct ich2_t;

typedef struct ich2_trap_t {
    struct ich2_t *dev;
    void          *trap;
    int8_t         which; /* a DEVACT_STS bit, or 16 + monitor */
    int8_t         drive; /* an IDE drive the access must select, or -1 */
    uint16_t       base;
    uint16_t       size;
    uint16_t       mask;  /* a monitor's address bits that are not decoded */
    uint8_t        on;    /* trapping now */
} ich2_trap_t;

typedef struct ich2_t {
    const ich_variant_t *v; /* Beige: the ICH, ICH0 or ICH2 */
    int            type;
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
    uint8_t        gen_sts_hi; /* GEN_STS 13:12 (D5h 5:4): TOP_SWAP (RTC well), CPU_BIST_EN (resume) */
    uint8_t        tco_level;  /* the TCO interrupt as the ACPI block raises it */
    uint8_t        isa_subtractive; /* a PCI-to-ISA bridge takes the cycles nobody claims */
    uint8_t        tco_irq;    /* where it is driven now: an ISA IRQ, an APIC input (20-23), 0 */
    uint8_t        tco_irq_state;
    uint8_t        smbus_irq_state;
    ich2_trap_t    traps[ICH2_TRAPS];
    uint16_t       held_base[4]; /* monitors 4-7: a range whose cycles are held back (not forwarded), */
    uint16_t       held_size[4]; /* its size (0: none) */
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

    /* 72h/73h and 76h/77h are always decoded: the extended bank with U128E,
       else aliases of the standard bank (Table 9-6). */
    nvr_at_handler(0, 0x0072, dev->nvr);
    nvr_at_handler(0, 0x0076, dev->nvr);
    nvr_at_handler(1, 0x0072, dev->nvr);
    nvr_at_handler(1, 0x0076, dev->nvr);
    nvr_at_set_upper_alias(dev->nvr, !(conf & 0x04));
    nvr_wp_set(!!(conf & 0x08), 0, dev->nvr);
    nvr_wp_set(!!(conf & 0x10), 1, dev->nvr);
}

/* GPIO registers (9.10, the ICH2's 64-byte block): GPIO_USE_SEL 00h,
   GP_IO_SEL 04h, GP_LVL 0Ch, GPO_BLINK 18h, GPI_INV 2Ch; the rest is
   reserved (the second bank at 30h is the ICH4's). GPI[13:11, 8:6, 4:3,
   1:0] are fixed inputs, GPO[23:16] fixed outputs, GPIO[28:27, 25:24]
   either. An input reads the board's level. */
/* The write masks: ich_variants[].gpio_wmask -- GPIO_USE_SEL the
   multiplexed pins (9.10.2), GP_IO_SEL GPIO[28:27, 25:24] (9.10.3), GP_LVL
   the outputs (9.10.4), GPO_BLINK (9.10.5). */
static uint8_t
ich2_gpio_read(uint16_t port, void *priv)
{
    const ich2_t  *dev = (ich2_t *) priv;
    const uint8_t  reg = port & 0x3f;
    uint8_t        ret = dev->gpio[reg];

    /* Beige: the ICH/ICH0's GP_LVL bits 15:0 read 0: its inputs are seen
       only through GPE1_STS (290655 8.10.4). */
    if (!dev->v->ich2 && ((reg == 0x0c) || (reg == 0x0d)))
        return 0x00;
    if ((reg >= 0x0c) && (reg <= 0x0f)) {
        const uint8_t in = dev->gpio[0x04 + (reg & 3)];

        ret = (ret & ~in) | ((dev->gpi_level >> ((reg & 3) << 3)) & in);
    }

    return ret;
}

static uint32_t
ich2_gpio_dword(const ich2_t *dev, uint8_t reg)
{
    return dev->gpio[reg] | (dev->gpio[reg + 1] << 8) | (dev->gpio[reg + 2] << 16) | ((uint32_t) dev->gpio[reg + 3] << 24);
}

/* GPE1_STS follows the GPIs (9.8.3.11): GPI[15:0] that are GPIOs (USE_SEL,
   or a pin with no other function) and inputs (GP_IO_SEL), at their active
   level: high, or low with GP_INV set (9.10.6; the ICH4's datasheet says
   the same; the ICH2's GPE1_STS text has it the other way round). */
static void
ich2_gpi_update(ich2_t *dev)
{
    const uint32_t gpi = (ich2_gpio_dword(dev, 0x00) | ~dev->v->gpio_wmask[0]) & ich2_gpio_dword(dev, 0x04);
    uint32_t       act = dev->gpi_level ^ ich2_gpio_dword(dev, 0x2c);

    /* Beige: the ICH/ICH0's GPI is active low, high with GP_INV set
       (290655 8.8.3.9): its boards' pulled-up pins are inactive. */
    if (!dev->v->ich2)
        act = ~act;
    acpi_ich_set_gpi(dev->acpi, (uint16_t) (act & gpi & (dev->v->ich2 ? 0x39db : 0x3be3)));
}

/* A GPI pin driven from outside (automation "acpi gpi <n> <level>"). */
static void
ich2_gpi_pin(void *priv, int n, int level)
{
    ich2_t *dev = (ich2_t *) priv;

    dev->gpi_level = (dev->gpi_level & ~(1u << n)) | ((uint32_t) !!level << n);
    ich2_gpi_update(dev);
}

static void
ich2_gpio_write(uint16_t port, uint8_t val, void *priv)
{
    ich2_t       *dev = (ich2_t *) priv;
    const uint8_t reg = port & 0x3f;

    uint8_t       mask;

    switch (reg) {
        case 0x00 ... 0x07:
        case 0x0c ... 0x0f:
        case 0x18 ... 0x1b:
            mask = dev->v->gpio_wmask[(reg < 0x08) ? (reg >> 2) : ((reg < 0x18) ? 2 : 3)] >> ((reg & 3) << 3);
            dev->gpio[reg] = (dev->gpio[reg] & ~mask) | (val & mask);
            if (reg < 0x08)
                ich2_gpi_update(dev);
            break;
        case 0x2c ... 0x2f:
            /* GPI_INV: the inputs (9.10.6). */
            dev->gpio[reg] = val & (dev->v->gpi_inv_mask >> ((reg & 3) << 3));
            ich2_gpi_update(dev);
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

/* The defaults: ich_variants[].gpio_def. Most of the block is in the resume
   well: a wake from S3 resets only the core-well output levels and blink
   bits (the ICH2's GPIO[28:27, 25:24], the ICH's GPO[23:21, 17:16]). */
static void
ich2_gpio_put(ich2_t *dev, int reg, uint32_t val)
{
    for (int i = 0; i < 4; i++)
        dev->gpio[reg + i] = (val >> (i << 3)) & 0xff;
}

static uint32_t
ich2_gpio_get(const ich2_t *dev, int reg)
{
    return dev->gpio[reg] | (dev->gpio[reg + 1] << 8) | (dev->gpio[reg + 2] << 16) | ((uint32_t) dev->gpio[reg + 3] << 24);
}

static void
ich2_gpio_reset(ich2_t *dev, int wake)
{
    const ich_variant_t *v    = dev->v;
    const uint32_t       core = v->gpio_core;

    if (wake) {
        ich2_gpio_put(dev, 0x0c, (ich2_gpio_get(dev, 0x0c) & ~core) | (v->gpio_def[2] & core));
        ich2_gpio_put(dev, 0x18, ich2_gpio_get(dev, 0x18) & ~core);
        return;
    }
    memset(dev->gpio, 0x00, sizeof(dev->gpio));
    ich2_gpio_put(dev, 0x00, v->gpio_def[0]);
    ich2_gpio_put(dev, 0x04, v->gpio_def[1]);
    ich2_gpio_put(dev, 0x0c, v->gpio_def[2]);
    ich2_gpio_put(dev, 0x18, v->gpio_def[3]);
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

/* GEN_CNTL's APIC_EN (D1h bit 0, 9.1.22): the I/O APIC's window is decoded
   only while it is set; it is 0 at reset. */
static void
ich2_apic_window(ich2_t *dev)
{
    if (dev->ioapic != NULL)
        ioapic_set_window_enabled(dev->ioapic, !!(dev->regs[0][0xd1] & 0x01));
}

/* GEN_CNTL 15:8 (D1h, 9.1.22): IRQ1LEN and IRQ12LEN latch the keyboard
   and mouse interrupts until a read of port 60h; COPR_ERR_EN lets FERR#
   raise IRQ 13 (held until a write to port F0h, which also drives IGNNE#):
   clear, "FERR# will not generate IRQ13 nor IGNNE#". All three are 0 at
   reset. */
static void
ich2_gen_cntl_hi(const ich2_t *dev)
{
    const uint8_t v = dev->regs[0][0xd1];

    pic_kbd_latch(!!(v & 0x10));
    pic_mouse_latch(!!(v & 0x08));
    fpu_ferr_irq_off = !(v & 0x20);
}

/* SERIRQ_CNTL SIRQEN (64h bit 7, 0 at reset, 9.1.15): serial IRQs (the
   Super I/O's: the keyboard, mouse, serial and parallel ports, floppy) are
   only taken while it is set. The ICH2's own sources -- the timer, RTC,
   FERR#, IDE, the PIRQs it steers, SCI and the TCO interrupt -- are not on
   the serial stream: an IRQ line one of those uses is never blocked. */
static void
ich2_serirq_update(const ich2_t *dev)
{
    static const uint8_t sci_irq[4] = { 9, 10, 11, 9 };
    const uint8_t       *fregs      = dev->regs[0];
    uint16_t             block      = 0x0000;

    if (!(fregs[0x64] & 0x80)) {
        static const uint8_t pirq[8] = { 0x60, 0x61, 0x62, 0x63, 0x68, 0x69, 0x6a, 0x6b };

        block = 0x1efa; /* IRQ 1, 3-7, 9-12 */
        for (int i = 0; i < 8; i++) {
            if (!(fregs[pirq[i]] & 0x80))
                block &= ~(1 << (fregs[pirq[i]] & 0x0f));
        }
        if (!(fregs[0x44] & 0x04))
            block &= ~(1 << sci_irq[fregs[0x44] & 0x03]);
        if ((fregs[0x54] & 0x08) && ((fregs[0x54] & 0x07) < 3))
            block &= ~(1 << (9 + (fregs[0x54] & 0x07)));
    }
    pic_set_serirq_block(block);
}

static void
ich2_pirq_activity(void *priv, int pirq)
{
    const ich2_t *dev = (ich2_t *) priv;

    acpi_ich_pirq_activity(dev->acpi, pirq);
}

/* The TCO interrupt (TCO_CNTL 54h, 9.1.13): with TCO_INT_EN, IRQ 9-11 or,
   with the I/O APIC, its inputs 20-23 (shared with PIRQE-H). The ACPI block
   sends it to SCI instead while TCOSCI_EN is set. */
static void
ich2_tco_route(ich2_t *dev)
{
    static const uint8_t sel_irq[8] = { 9, 10, 11, 0, 20, 21, 22, 23 };
    const uint8_t        cntl       = dev->regs[0][0x54];
    uint8_t              irq        = 0;

    if (dev->tco_level && (cntl & 0x08)) {
        irq = sel_irq[cntl & 0x07];
        if ((irq >= 20) && (dev->ioapic == NULL))
            irq = 0;
    }
    if (irq == dev->tco_irq)
        return;
    if ((dev->tco_irq >= 20) && dev->ioapic)
        ioapic_chip_irq(dev->ioapic, dev->tco_irq, 0);
    else if (dev->tco_irq)
        picintclevel(1 << dev->tco_irq, &dev->tco_irq_state);
    dev->tco_irq = irq;
    if (irq >= 20)
        ioapic_chip_irq(dev->ioapic, irq, 1);
    else if (irq)
        picintlevel(1 << irq, &dev->tco_irq_state);
}

static void
ich2_tco_int(void *priv, int level)
{
    ich2_t *dev = (ich2_t *) priv;

    dev->tco_level = !!level;
    ich2_tco_route(dev);
}

/* The SMBus controller's interrupt: INTB of function 3 (INTR_PN 02h), or an
   SMI# with HOSTC's SMB_SMI_EN (12.1.14). */
static void
ich2_smbus_irq(void *priv, int level)
{
    ich2_t *dev = (ich2_t *) priv;

    if (level)
        pci_set_irq(dev->pci_slot, PCI_INTB, &dev->smbus_irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTB, &dev->smbus_irq_state);
}

static void
ich2_smbus_smi(void *priv, int level)
{
    ich2_t *dev = (ich2_t *) priv;

    acpi_ich_smbus_smi(dev->acpi, level);
}

/* ------------------------------------------- device activity monitors --- */

static void
ich2_trap_io(uint16_t size, uint16_t port, uint8_t write, UNUSED(uint8_t val), void *priv)
{
    const ich2_trap_t *trap = (ich2_trap_t *) priv;

    /* IDE activity is per drive: the one the channel has selected. */
    if ((trap->drive >= 0) && ((ide_drives[trap->drive] == NULL) || !ide_drives[trap->drive]->selected))
        return;
    if ((trap->which >= 16) && ((port & ~trap->mask) != (trap->base & ~trap->mask)))
        return;
    acpi_ich_device_trap(trap->dev->acpi, trap->which, port, write, size);
}

static void
ich2_trap_set(ich2_t *dev, int n, int which, int drive, uint16_t base, uint16_t size)
{
    ich2_trap_t *trap = &dev->traps[n];

    if (trap->trap == NULL) {
        trap->dev  = dev;
        trap->trap = io_trap_add(ich2_trap_io, trap);
    }
    trap->which = which;
    trap->drive = drive;
    trap->base  = base;
    trap->size  = size;
    trap->on    = size && acpi_ich_trap_wanted(dev->acpi, which);
    io_trap_remap(trap->trap, trap->on, base, size ? size : 1);
}

static void ich2_lpc_decode(ich2_t *dev);

/* The ranges follow the LPC decode registers (COM_DEC, FDD/LPT_DEC,
   SND_DEC: 9.1.25-27) and the monitors' base and mask (9.8.1.6-7). */
static void
ich2_trap_update(void *priv)
{
    ich2_t              *dev     = (ich2_t *) priv;
    const uint8_t       *fregs   = dev->regs[0];
    static const uint16_t com[8] = { 0x3f8, 0x2f8, 0x220, 0x228, 0x238, 0x2e8, 0x338, 0x3e8 };
    static const uint16_t lpt[4] = { 0x378, 0x278, 0x3bc, 0x000 };
    static const uint16_t mss[4] = { 0x530, 0x604, 0xe80, 0xf40 };
    const uint16_t       fdc     = (fregs[0xe1] & 0x10) ? 0x370 : 0x3f0;
    int                  n       = 0;

    if (dev->acpi == NULL)
        return;

    for (int d = 0; d < 4; d++) {
        const uint16_t cmd = (d < 2) ? 0x1f0 : 0x170;

        ich2_trap_set(dev, n++, d, d, cmd, 8);
        ich2_trap_set(dev, n++, d, d, cmd + 0x206, 1);
    }
    ich2_trap_set(dev, n++, 5, -1, lpt[fregs[0xe1] & 3], lpt[fregs[0xe1] & 3] ? ((fregs[0xe1] & 3) == 2 ? 4 : 8) : 0);
    ich2_trap_set(dev, n++, 5, -1, com[fregs[0xe0] & 7], 8);
    ich2_trap_set(dev, n++, 5, -1, com[(fregs[0xe0] >> 4) & 7], 8);
    ich2_trap_set(dev, n++, 5, -1, fdc, 6);
    ich2_trap_set(dev, n++, 5, -1, fdc + 7, 1);
    ich2_trap_set(dev, n++, 10, -1, 0x220 + ((fregs[0xe2] & 3) << 5), 0x14);
    ich2_trap_set(dev, n++, 10, -1, mss[(fregs[0xe2] >> 4) & 3], 8);
    ich2_trap_set(dev, n++, 11, -1, (fregs[0xe2] & 0x08) ? 0x300 : 0x330, 2);
    ich2_trap_set(dev, n++, 13, -1, 0x388, 4);
    ich2_trap_set(dev, n++, 12, -1, 0x060, 1);
    ich2_trap_set(dev, n++, 12, -1, 0x064, 1);
    /* The ICH2's monitors 4-7 (C4h-CBh, masks CCh-CDh); Beige: the
       ICH/ICH0's I/O monitors 1 and 2 (IO_MON_RNG1/2 at C4h/C6h, masks CCh;
       290655 8.8.1.5-6), which = 16 + 1 + monitor. */
    for (int m = 0; m < (dev->v->ich2 ? 4 : 2); m++) {
        const uint16_t base = fregs[0xc4 + (m << 1)] | (fregs[0xc5 + (m << 1)] << 8);
        const uint16_t mask = ((fregs[0xcc] | (fregs[0xcd] << 8)) >> (m << 2)) & 0x0f;
        uint16_t       size = 1;

        while ((size - 1) < mask)
            size <<= 1;
        dev->traps[n].mask = mask;
        ich2_trap_set(dev, n++, 16 + (dev->v->ich2 ? 4 : 1) + m, -1, base & ~(size - 1), size);
    }
    while (n < ICH2_TRAPS) {
        if (dev->traps[n].trap)
            io_trap_remap(dev->traps[n].trap, 0, 0, 1);
        n++;
    }

    ich2_lpc_decode(dev);
}

/* ------------------------------------------------------- LPC decoding --- */

/* With POS_DEC_EN (GEN_CNTL bit 0) clear, the default, the ICH2 decodes
   subtractively: a cycle no PCI device claims goes to LPC, whatever LPC_EN
   says. With it set, only the ranges LPC_EN (E6h-E7h, 9.1.28), GEN1_DEC
   (E4h: 128 bytes at bits 15:7, 9.1.27) and GEN2_DEC (ECh: 16 bytes at
   15:4, 9.1.29) enable reach LPC, and the rest master-aborts: reads float,
   writes are lost (9.1.22). Beige floats the Super I/O's ranges that are not
   enabled -- the COM, LPT and FDC choices, the KBC, the microcontroller
   (62h/66h) and the configuration ports 2Eh/4Eh. The sound, MIDI, AdLib and
   game ranges are left alone: in Beige a PCI sound card's legacy ports are
   I/O handlers just like an LPC device's, and floating them would silence
   the card that a real one would positively decode. COM ranges 220h/228h/
   238h (an SB16's) are left alone for the same reason.

   A monitor (4-7) whose MONn_FWD_EN (TRP_FWD_EN, C0h) is set always
   forwards its range to LPC, "independent of the POS_DEC_EN bit"; one whose
   bit is clear, with its SMI# enabled in MON_SMI, holds back a cycle to an
   LPC target: SMI# is raised, the cycle is not forwarded (9.8.1.5-6). A
   held read floats. Ports the ICH2 claims for itself (below 100h but the
   KBC, MC and configuration ports; IDE; its own PM and GPIO blocks) are
   never held: "the cycle will complete to the intended target". */
static const struct {
    uint16_t base;
    uint8_t  size;
    uint8_t  sel;  /* 0: always this range; COM: 1 COMA, 2 COMB; 3 LPT; 4 FDC */
    uint16_t en;   /* its LPC_EN bit */
} ich2_lpc_ranges[] = {
    { 0x3f8, 8, 1, 0x0001 }, { 0x2f8, 8, 1, 0x0001 }, { 0x2e8, 8, 1, 0x0001 }, { 0x338, 8, 1, 0x0001 }, { 0x3e8, 8, 1, 0x0001 },
    { 0x378, 8, 3, 0x0004 }, { 0x778, 8, 3, 0x0004 }, { 0x278, 8, 3, 0x0004 }, { 0x678, 8, 3, 0x0004 },
    { 0x3bc, 4, 3, 0x0004 }, { 0x7bc, 4, 3, 0x0004 },
    { 0x3f0, 6, 4, 0x0008 }, { 0x3f7, 1, 4, 0x0008 }, { 0x370, 6, 4, 0x0008 }, { 0x377, 1, 4, 0x0008 },
    { 0x060, 1, 0, 0x0400 }, { 0x064, 1, 0, 0x0400 },
    { 0x062, 1, 0, 0x0800 }, { 0x066, 1, 0, 0x0800 },
    { 0x02e, 2, 0, 0x1000 }, { 0x04e, 2, 0, 0x2000 }
};

/* Whether a range of ich2_lpc_ranges[] is the one its decode register
   selects: COMA/COMB (COM_DEC, E0h), LPT and FDC (FDD/LPT_DEC, E1h). */
static int
ich2_lpc_selected(const ich2_t *dev, int i)
{
    static const uint16_t com[8] = { 0x3f8, 0x2f8, 0x220, 0x228, 0x238, 0x2e8, 0x338, 0x3e8 };
    static const uint16_t lpt[4] = { 0x378, 0x278, 0x3bc, 0x000 };
    const uint8_t        *fregs  = dev->regs[0];
    const uint16_t        base   = ich2_lpc_ranges[i].base;

    switch (ich2_lpc_ranges[i].sel) {
        case 1: {
            const int a = (com[fregs[0xe0] & 7] == base) && (fregs[0xe6] & 0x01);
            const int b = (com[(fregs[0xe0] >> 4) & 7] == base) && (fregs[0xe6] & 0x02);

            return a || b;
        }
        case 3:
            /* LPT_DEC: the port and its ECP registers 400h above. */
            return ((base & 0x3ff) == lpt[fregs[0xe1] & 3]) && (fregs[0xe6] & 0x04);
        case 4:
            return ((base & 0x3f0) == ((fregs[0xe1] & 0x10) ? 0x370 : 0x3f0)) && (fregs[0xe6] & 0x08);
        default:
            return !!((fregs[0xe6] | (fregs[0xe7] << 8)) & ich2_lpc_ranges[i].en);
    }
}

static int
ich2_lpc_in(uint16_t port, uint16_t base, uint16_t size)
{
    return size && (port >= base) && (port < (base + size));
}

/* Ports that are the ICH2's own, never forwarded to LPC (and so never held). */
static int
ich2_port_internal(const ich2_t *dev, uint16_t port)
{
    if (port < 0x100)
        return !((port == 0x2e) || (port == 0x2f) || (port == 0x4e) || (port == 0x4f) ||
                 (port == 0x60) || (port == 0x62) || (port == 0x64) || (port == 0x66));
    if (((port & 0xfff8) == 0x170) || ((port & 0xfff8) == 0x1f0) || (port == 0x376) || (port == 0x3f6) ||
        (port == 0x4d0) || (port == 0x4d1) || ((port & 0xfff8) == 0xcf8))
        return 1;
    if ((dev->regs[0][0x44] & 0x10) && ich2_lpc_in(port, dev->acpi_base, 0x80))
        return 1;
    if ((dev->regs[0][0x5c] & 0x10) && ich2_lpc_in(port, dev->gpio_base, 0x40))
        return 1;
    return 0;
}

/* Whether positive decoding leaves a range of ich2_lpc_ranges[] with nobody
   to answer it. A PCI-to-ISA bridge with subtractive decode on takes what
   the ICH2 does not claim, so a COM, LPT or FDC range that is not selected
   reaches the ISA slots -- with 278h-27Fh the Plug and Play address port,
   279h. */
static int
ich2_lpc_floats(const ich2_t *dev, int i)
{
    if (dev->isa_subtractive && ich2_lpc_ranges[i].sel)
        return 0;
    return !ich2_lpc_selected(dev, i);
}

static void
ich2_lpc_decode(ich2_t *dev)
{
    const uint8_t *fregs = dev->regs[0];
    const int      pos   = fregs[0xd0] & 0x01;
    const uint16_t gen1  = (fregs[0xe4] | (fregs[0xe5] << 8));
    const uint16_t gen2  = (fregs[0xec] | (fregs[0xed] << 8));

    for (size_t i = 0; i < (sizeof(ich2_lpc_ranges) / sizeof(ich2_lpc_ranges[0])); i++)
        io_set_floated(ich2_lpc_ranges[i].base, ich2_lpc_ranges[i].size, 0);
    for (int m = 0; m < 4; m++) {
        if (dev->held_size[m])
            io_set_floated(dev->held_base[m], dev->held_size[m], 0);
        dev->held_size[m] = 0;
    }

    if (pos) {
        for (size_t i = 0; i < (sizeof(ich2_lpc_ranges) / sizeof(ich2_lpc_ranges[0])); i++) {
            if (!ich2_lpc_floats(dev, (int) i))
                continue;
            for (uint16_t p = ich2_lpc_ranges[i].base; p < (ich2_lpc_ranges[i].base + ich2_lpc_ranges[i].size); p++) {
                int fwd = ((gen1 & 0x0001) && ich2_lpc_in(p, gen1 & 0xff80, 0x80)) ||
                          ((gen2 & 0x0001) && ich2_lpc_in(p, gen2 & 0xfff0, 0x10));

                for (int m = 0; (m < 4) && !fwd; m++) {
                    const ich2_trap_t *t = &dev->traps[ICH2_TRAPS - 4 + m];

                    fwd = (fregs[0xc0] & (0x10 << m)) && ich2_lpc_in(p, t->base, t->size) &&
                          ((p & ~t->mask) == (t->base & ~t->mask));
                }
                if (!fwd)
                    io_set_floated(p, 1, 1);
            }
        }
    }

    /* Monitors 4-7 holding their cycles back. */
    for (int m = 0; m < 4; m++) {
        const ich2_trap_t *t = &dev->traps[ICH2_TRAPS - 4 + m];

        if (!t->on || (fregs[0xc0] & (0x10 << m)) || ich2_port_internal(dev, t->base))
            continue;
        dev->held_base[m] = t->base;
        dev->held_size[m] = t->size;
        io_set_floated(t->base, t->size, 1);
    }
}

/* A floated byte cycle (io.c): a held monitor's raises its traps (the
   device ones on the same port too) and stays held; any other floats. */
static int
ich2_float_hook(uint16_t port, uint8_t write, uint8_t val, void *priv)
{
    ich2_t *dev     = (ich2_t *) priv;
    int     in_held = 0;
    int     held    = 0;

    for (int m = 0; m < 4; m++) {
        const ich2_trap_t *t = &dev->traps[ICH2_TRAPS - 4 + m];

        if (ich2_lpc_in(port, dev->held_base[m], dev->held_size[m])) {
            in_held = 1;
            if ((port & ~t->mask) == (t->base & ~t->mask))
                held = 1;
        }
    }
    /* A port of a held block that the monitor's mask does not match is not
       the monitor's: it goes on, unless the LPC decoding floats it too. */
    if (in_held && !held) {
        int floated = 0;

        if (dev->regs[0][0xd0] & 0x01) {
            for (size_t i = 0; i < (sizeof(ich2_lpc_ranges) / sizeof(ich2_lpc_ranges[0])); i++) {
                if (ich2_lpc_in(port, ich2_lpc_ranges[i].base, ich2_lpc_ranges[i].size) && ich2_lpc_floats(dev, (int) i))
                    floated = 1;
            }
        }
        return floated;
    }
    if (held) {
        for (int i = 0; i < ICH2_TRAPS; i++) {
            if (dev->traps[i].on && ich2_lpc_in(port, dev->traps[i].base, dev->traps[i].size))
                ich2_trap_io(1, port, write, val, &dev->traps[i]);
        }
    }
    return 1;
}

/* A PCI-to-ISA bridge on the hub bridge's bus turned its subtractive decode
   on or off (ich2_lpc_floats()). */
void
ich2_set_isa_subtractive(void *priv, int on)
{
    ich2_t *dev = (ich2_t *) priv;

    dev->isa_subtractive = !!on;
    ich2_lpc_decode(dev);
}

/* GEN_CNTL's HIDE_ISA (D3h bit 0): AD22, the IDSEL of a PCI-to-ISA bridge
   behind the hub bridge, is not driven. */
int
ich2_isa_bridge_hidden(void *priv)
{
    const ich2_t *dev = (ich2_t *) priv;

    return !!(dev->regs[0][0xd3] & 0x01);
}

/* PC/PCI DMA: PCI_DMA_CFG (90h-91h, 9.1.21) gives each channel two bits,
   01b PC/PCI and 11b LPC. The request comes on REQ[A]#, or on REQ[B]# with
   PCPCIB_SEL (D3h bit 1); GPIO_USE_SEL bits 0 and 1 turn those pins into
   GPIs instead. Which pair a board's header has is not asked. */
static int
ich2_pcpci_routed(void *priv, uint8_t ch)
{
    const ich2_t  *dev    = (ich2_t *) priv;
    const uint16_t cfg    = dev->regs[0][0x90] | (dev->regs[0][0x91] << 8);
    const int      pair_a = !(dev->gpio[0x00] & 0x01);
    const int      pair_b = !(dev->gpio[0x00] & 0x02) && (dev->regs[0][0xd3] & 0x02);

    return (ch < 8) && (ch != 4) && (((cfg >> (ch << 1)) & 0x03) == 0x01) && (pair_a || pair_b);
}

void
ich2_set_ioapic(void *priv, void *ioapic)
{
    ich2_t *dev = (ich2_t *) priv;

    if (dev == NULL)
        return;
    dev->ioapic = ioapic;
    ich2_apic_window(dev);
    ich2_sci_apic_update(dev);
    ich2_tco_route(dev);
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
        if (dev->uhci[func >> 2])
            uhci_pci_write(0, addr, 1, val, dev->uhci[func >> 2]);
        return;
    }

    fregs = dev->regs[func];

    if (func == 0)
        switch (addr) {
            case 0x04:
                /* PCICMD: I/O, memory and bus master always on; PER (bit 6)
                   and SERR_EN (bit 8) R/W (9.1.3). */
                fregs[0x04] = 0x0f | (val & (dev->v->parity ? 0x40 : 0x00));
                break;
            case 0x05:
                fregs[0x05] = val & 0x01;
                break;
            case 0x07:
                /* Beige: the ICH0 has no DPE or DPED (290655 8.1.4). */
                fregs[0x07] &= ~(val & (dev->v->parity ? 0xf9 : 0x78));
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
                ich2_serirq_update(dev);
                break;
            case 0x4e: {
                /* BIOS_CNTL: BIOSWE, BLE (write once). BIOSWE going 0 to 1
                   with BLE set raises an SMI# with BIOSWR_STS (9.1.12), for
                   the BIOS's handler to clear BIOSWE again if it must. */
                const uint8_t old = fregs[0x4e];

                fregs[0x4e] = (old & 0x02) | (val & 0x03);
                if ((fregs[0x4e] & 0x02) && !(old & 0x01) && (fregs[0x4e] & 0x01))
                    acpi_ich_bios_write(dev->acpi);
                break;
            }
            case 0x54:
                /* TCO_CNTL: TCO_INT_EN, TCO_INT_SEL; 7:4 reserved. */
                fregs[0x54] = val & 0x0f;
                ich2_tco_route(dev);
                ich2_serirq_update(dev);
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
            case 0x68:
            case 0x69:
            case 0x6a:
            case 0x6b:
                /* Beige: PIRQE-H are the ICH2's alone. */
                if (!dev->v->ich2)
                    break;
                fallthrough;
            case 0x60:
            case 0x61:
            case 0x62:
            case 0x63:
                /* PIRQ[A-D]_ROUT, PIRQ[E-H]_ROUT: IRQEN# (bit 7), IRQ 3-7,
                   9-12, 14, 15; 0-2, 8 and 13 are reserved (9.1.14):
                   nothing is routed there. */
                fregs[addr] = val & 0x8f;
                pci_set_irq_routing(PCI_INTA + (addr & 0x03) + ((addr & 0x08) ? 4 : 0),
                                    ((val & 0x80) || ((0x2107 >> (val & 0x0f)) & 1)) ? PCI_IRQ_DISABLED : (val & 0x0f));
                ich2_serirq_update(dev);
                break;
            case 0x64:
                /* SERIRQ_CNTL: SIRQEN, mode, SIRQSZ, SFPW (9.1.15). */
                fregs[0x64] = val;
                ich2_serirq_update(dev);
                break;
            case 0x88:
                /* D31_ERR_CFG: SERR_DTT_EN, SERR_RTA_EN. */
                fregs[0x88] = val & 0x06;
                break;
            case 0x8a:
                fregs[0x8a] &= ~(val & 0x06);
                break;
            case 0x90:
                fregs[0x90] = val;
                break;
            case 0x91:
                /* PCI_DMA_CFG (ich2_pcpci_routed()). */
                fregs[0x91] = val & 0xfc; /* channel 4 (9:8) reserved */
                break;
            case 0xa0:
                /* Beige: the ICH/ICH0 keep CPUSLP_EN (bit 5) alone: no
                   periodic SMI rate (its 1-minute timer) or software SMI
                   rate (64 ms) to choose (290655 8.8.1.1). */
                fregs[0xa0] = val & (dev->v->ich2 ? 0x7f : 0x20);
                acpi_ich_set_rates(dev->acpi, fregs[0xa0] & 0x03, !!(fregs[0xa1] & 0x04));
                break;
            case 0xa1:
                /* GEN_PMCON_1 15:8: SWSMI_RATE_SEL (bit 10) alone; PWRBTN_LVL
                   (bit 9) is read-only (9.8.1.1). */
                fregs[0xa1] = val & (dev->v->ich2 ? 0x04 : 0x00);
                acpi_ich_set_rates(dev->acpi, fregs[0xa0] & 0x03, !!(fregs[0xa1] & 0x04));
                break;
            case 0xa2:
                /* GEN_PMCON_2: PWROK_FLR, MIN_SLP_S4 status, R/WC. */
                /* Beige: PWROK_FLR alone on the ICH/ICH0 (290655 8.8.1.2). */
                fregs[0xa2] &= ~(val & (dev->v->ich2 ? 0x03 : 0x01));
                break;
            case 0xa4:
                /* GEN_PMCON_3: AFTERG3_EN R/W, PWR_FLR and RTC_PWR_STS R/WC
                   (9.8.1.3). */
                fregs[0xa4] = (fregs[0xa4] & ~(val & 0x06)) | (val & 0x01);
                break;
            case 0xb8:
            case 0xb9:
            case 0xba:
            case 0xbb:
                /* GPI_ROUT: each GPI's GPE1 event to SMI# or SCI (9.8.1.4). */
                /* Beige: the ICH/ICH0's GPI 0, 1, 5-9, 11-13 (8.8.1.4). */
                fregs[addr] = val & ((dev->v->ich2 ? 0xffffffff : 0x0fcffc0f) >> ((addr & 3) << 3));
                acpi_ich_set_gpi_rout(dev->acpi, fregs[0xb8] | (fregs[0xb9] << 8) |
                                                 (fregs[0xba] << 16) | ((uint32_t) fregs[0xbb] << 24));
                break;
            case 0xc0:
                /* TRP_FWD_EN: monitors 7:4 (9.8.1.5, ich2_lpc_decode()).
                   Beige: the ICH2's alone. */
                if (dev->v->ich2)
                    fregs[0xc0] = val & 0xf0;
                ich2_trap_update(dev);
                break;
            case 0xc4 ... 0xcb:
                /* MON[4:7]_TRP_RNG (9.8.1.6); Beige: the ICH/ICH0's
                   IO_MON_RNG1/2 at C4h-C7h (290655 8.8.1.5). */
                if (dev->v->ich2 || (addr <= 0xc7)) {
                    fregs[addr] = val;
                    ich2_trap_update(dev);
                }
                break;
            case 0xcc:
            case 0xcd:
                /* MON_TRP_MSK (9.8.1.7); Beige: IO_MON_MSK, CCh alone, on the
                   ICH/ICH0 (290655 8.8.1.6). */
                if (dev->v->ich2 || (addr == 0xcc)) {
                    fregs[addr] = val;
                    ich2_trap_update(dev);
                }
                break;
            case 0xd0:
                /* GEN_CNTL 7:0: XAPIC_EN, ALTACC_EN, DCB_EN, DTE, POS_DEC_EN. */
                /* Beige: no XAPIC_EN (7) on the ICH/ICH0 (290655 8.1.21). */
                fregs[0xd0] = val & (dev->v->ich2 ? 0xc7 : 0x47);
                /* ALTACC_EN: the read-back of write-only registers. */
                alt_access  = !!(val & 0x40);
                /* POS_DEC_EN (ich2_lpc_decode()). */
                ich2_trap_update(dev);
                break;
            case 0xd1:
                /* APIC_EN (bit 8), IRQ12LEN, IRQ1LEN, COPR_ERR_EN. */
                fregs[0xd1] = val & 0x39;
                ich2_apic_window(dev);
                ich2_gen_cntl_hi(dev);
                break;
            case 0xd2:
                break; /* reserved */
            case 0xd3:
                /* PCPCIB_SEL (25), HIDE_MISA (24); Beige: the ICH0's bit 25 is
                   reserved and reads 1. */
                fregs[0xd3] = dev->v->gen_cntl_hi | (val & dev->v->gen_cntl_hi_mask);
                break;
            case 0xd4:
                fregs[0xd4] = (fregs[0xd4] & 0xfc) | (val & 0x02);
                acpi_ich_set_no_reboot(dev->acpi, !!(fregs[0xd4] & 0x02));
                break;
            case 0xd5:
                /* FREQ_STRAP: in the RTC well, writable only while
                   SAFE_MODE (D4h bit 2) is clear (9.1.23). TOP_SWAP (bit
                   13: A16 inverted for the top 128 KB of the BIOS) and
                   CPU_BIST_EN (12) are always writable and survive resets. */
                if (!(fregs[0xd4] & 0x04))
                    dev->freq_strap = val & 0x0f;
                /* Beige: the ICH has CPU_BIST_EN alone, the ICH0 neither
                   (290655 8.1.22). */
                dev->gen_sts_hi = val & dev->v->gen_sts_hi;
                fregs[0xd5]     = dev->freq_strap | dev->gen_sts_hi;
                if (dev->v->ich2)
                    sst_set_top_swap(!!(dev->gen_sts_hi & 0x20));
                break;
            case 0xd8:
                /* RTC_CONF: the locks are write-once. */
                fregs[0xd8] = (fregs[0xd8] & 0x18) | (val & 0x1c);
                ich2_nvr_handlers(dev);
                break;
            case 0xe0:
                fregs[0xe0] = val & 0x77;
                ich2_trap_update(dev);
                break;
            case 0xe1:
                fregs[0xe1] = val & 0x13;
                ich2_trap_update(dev);
                break;
            case 0xe2:
                fregs[0xe2] = val & 0x3b;
                ich2_trap_update(dev);
                break;
            case 0xe3:
                /* FWH_DEC_EN1: bit 7 (the top 512 KB) always on. */
                fregs[0xe3] = 0x80 | (val & 0x7f);
                break;
            case 0xe4:
                fregs[0xe4] = val & 0x81;
                ich2_lpc_decode(dev);
                break;
            case 0xe5:
                fregs[0xe5] = val;
                ich2_lpc_decode(dev);
                break;
            case 0xe6:
                fregs[0xe6] = val;
                ich2_lpc_decode(dev);
                break;
            case 0xe7:
                /* LPC_EN 15:8: CNF2, CNF1, MC, KBC, GAMEH, GAMEL. */
                fregs[0xe7] = val & 0x3f;
                ich2_lpc_decode(dev);
                break;
            case 0xe8 ... 0xea:
                fregs[addr] = val;
                break;
            case 0xee ... 0xef:
                /* FWH_SEL2: Beige: the ICH2's alone. */
                if (dev->v->ich2)
                    fregs[addr] = val;
                break;
            case 0xeb:
                fregs[0xeb] = val & 0x0f; /* FWH_SEL1 31:28 read 0 */
                break;
            case 0xec:
                fregs[0xec] = val & 0xf1;
                ich2_lpc_decode(dev);
                break;
            case 0xed:
                fregs[0xed] = val;
                ich2_lpc_decode(dev);
                break;
            case 0xf0:
                /* FWH_DEC_EN2: Beige: the ICH2's alone. */
                if (dev->v->ich2)
                    fregs[0xf0] = val & 0x0f;
                break;
            case 0xf2:
                /* FUNC_DIS: IDE (1), USB1 (2), SMBus (3), USB2 (4), AC'97
                   audio (5) and modem (6). */
                /* Beige: bit 4 (USB2) is reserved on the ICH/ICH0. */
                fregs[0xf2] = val & (dev->v->ich2 ? 0x7e : 0x6e);
                ich2_ide_handlers(dev, 0x03);
                ich2_ide_bm_handlers(dev);
                if (fregs[0xf2] & 0x04)
                    uhci_pci_write(0, 0x04, 1, 0x00, dev->uhci[0]);
                if ((fregs[0xf2] & 0x10) && dev->uhci[1])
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
            case 0xfd:
            case 0xff:
                /* TMR (spec update, specification changes 3 and 7): DURE
                   (bit 9) and BMEO (bit 25), stored. Beige: the ICH2's. */
                if (dev->v->ich2)
                    fregs[addr] = val & 0x02;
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
                /* RMA (13), STA (11); Beige: bit 12 is reserved (290687
                   10.1.4, 290655 9.1.4), it was cleared too. */
                fregs[0x07] &= ~(val & 0x28);
                break;
            case 0x20:
                fregs[0x20] = (val & 0xf0) | 0x01;
                ich2_ide_bm_handlers(dev);
                break;
            case 0x2c ... 0x2f:
                /* Subsystem IDs, write-once (bit 0 of FFh remembers);
                   Beige: read-only on the ICH/ICH0, 8086h and the IDE
                   function's own ID (290655 9.1.10-11). */
                if (!dev->v->ich2)
                    break;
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
                   reporting bits (the IDE PRM's 6.1.2). Beige: none on the
                   ICH0 (ATA/33, 290655 9.1.17). */
                fregs[0x54] = val & dev->v->ide54;
                break;
            case 0x55:
                /* Beige: WR_PingPong_EN alone on the ICH/ICH0: no ATA/100. */
                fregs[0x55] = val & dev->v->ide55;
                break;
            case 0x56:
                /* PRIM/SEC_SIG_MODE (10.1.17): 00b on a desktop board.
                   Beige: not on the ICH/ICH0. */
                fregs[0x56] = val & dev->v->ide56;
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
                /* STA (11) alone; Beige: DEVT (10:9) were cleared too
                   (290687 12.1.4, 290655 11.1.4). */
                fregs[0x07] &= ~(val & 0x08);
                break;
            case 0x20:
                fregs[0x20] = (val & 0xf0) | 0x01;
                ich2_smbus_remap(dev);
                break;
            case 0x21:
                fregs[0x21] = val;
                ich2_smbus_remap(dev);
                break;
            case 0x3c:
                fregs[0x3c] = val;
                break;
            case 0x40:
                /* HOSTC: HST_EN (bit 0), SMB_SMI_EN, I2C_EN. */
                fregs[0x40] = val & 0x07;
                smbus_piix4_set_hostc(dev->smbus, fregs[0x40]);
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
        ret = dev->uhci[func >> 2] ? uhci_pci_read(0, addr, 1, dev->uhci[func >> 2]) : 0xff;
    else if (((func == 1) || (func == 3)) && (addr == 0xff))
        ret = 0x00; /* reserved; it holds the subsystem IDs' write-once flag */
    else if ((func == 3) && (addr >= 0x2c) && (addr <= 0x2f))
        /* SMBus SVID/SID: the IDE function's (12.1.8); Beige: on the
           ICH/ICH0, 8086h and its own ID (290655 11.1.11-12). */
        ret = dev->v->ich2 ? dev->regs[1][addr] : dev->regs[3][addr];
    else if ((func == 0) && (addr == 0xa1))
        ret = dev->regs[0][0xa1] | 0x02; /* PWRBTN_LVL: the button is up */
    else
        ret = dev->regs[func][addr];

    ich2_log("ICH2: read %i:%02X = %02X\n", func, addr, ret);

    return ret;
}

static void
ich2_reset_regs(ich2_t *dev, int wake)
{
    const ich_variant_t  *v = dev->v;
    uint8_t              *fregs;
    uint8_t               keep[8];

    /* A wake from S3 resets the core well only: GEN_PMCON_2/3 (resume and
       RTC wells) and GPI_ROUT (resume) keep their values (9.8.1). */
    keep[0] = dev->regs[0][0xa2];
    keep[1] = dev->regs[0][0xa4];
    memcpy(&keep[2], &dev->regs[0][0xb8], 4);

    for (uint8_t i = 0; i < 5; i++) {
        if ((i == 2) || (i == 4))
            continue;
        memset(dev->regs[i], 0x00, 256);
        dev->regs[i][0x00] = 0x86;
        dev->regs[i][0x01] = 0x80;
        dev->regs[i][0x02] = v->ids[i] & 0xff;
        dev->regs[i][0x03] = v->ids[i] >> 8;
        dev->regs[i][0x08] = v->rev;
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
    if (v->ich2)
        fregs[0x68] = fregs[0x69] = fregs[0x6a] = fregs[0x6b] = 0x80;
    fregs[0xd3]  = v->gen_cntl_hi;
    fregs[0xd4]  = 0x00;
    /* FREQ_STRAP survives every reset but RTCRST# (5.13.8, Table 5-30): the
       P4B's boot block compares it with the processor's ratio and resets
       the machine until they match. TOP_SWAP and CPU_BIST_EN too. */
    fregs[0xd5]  = dev->freq_strap | dev->gen_sts_hi;
    fregs[0xe0]  = 0x00;
    fregs[0xe1]  = 0x00;
    /* Beige: the ICH/ICH0's FWH_DEC_EN is 80h (290655 8.1.30). */
    fregs[0xe3]  = v->ich2 ? 0xff : 0x80;
    fregs[0xe8]  = 0x33;
    fregs[0xe9]  = 0x22;
    fregs[0xea]  = 0x11;
    fregs[0xeb]  = 0x00;
    if (v->ich2) {
        fregs[0xee] = 0x78;
        fregs[0xef] = 0x56;
        fregs[0xf0] = 0x0f;
    }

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
    if (!v->ich2) {
        /* Beige: hardwired subsystem IDs on the ICH/ICH0. */
        fregs[0x2c] = 0x86;
        fregs[0x2d] = 0x80;
        fregs[0x2e] = v->ids[1] & 0xff;
        fregs[0x2f] = v->ids[1] >> 8;
    }

    /* Function 3: SMBus. */
    fregs        = dev->regs[3];
    fregs[0x06]  = 0x80;
    fregs[0x07]  = 0x02;
    fregs[0x0a]  = 0x05;
    fregs[0x0b]  = 0x0c;
    fregs[0x20]  = 0x01;
    fregs[0x3d]  = 0x02;
    if (!v->ich2) {
        fregs[0x2c] = 0x86;
        fregs[0x2d] = 0x80;
        fregs[0x2e] = v->ids[3] & 0xff;
        fregs[0x2f] = v->ids[3] >> 8;
    }

    for (uint8_t i = 0; i < 4; i++) {
        pci_set_irq_routing(PCI_INTA + i, PCI_IRQ_DISABLED);
        pci_set_irq_routing(PCI_INTA + 4 + i, PCI_IRQ_DISABLED);
    }

    if (wake) {
        dev->regs[0][0xa2] = keep[0];
        dev->regs[0][0xa4] = keep[1];
        memcpy(&dev->regs[0][0xb8], &keep[2], 4);
    }

    ich2_gpio_reset(dev, wake);
}

static void
ich2_reset(void *priv)
{
    ich2_t   *dev  = (ich2_t *) priv;
    const int wake = !!acpi_wake_resetting;

    ich2_reset_regs(dev, wake);

    alt_access = 0;

    sff_bus_master_reset(dev->bm[0]);
    sff_bus_master_reset(dev->bm[1]);
    ich2_ide_handlers(dev, 0x03);
    ich2_ide_bm_handlers(dev);

    uhci_onboard_reset(dev->uhci[0]);
    if (dev->uhci[1])
        uhci_onboard_reset(dev->uhci[1]);

    smbus_piix4_remap(dev->smbus, 0x0000, 0);
    smbus_piix4_set_hostc(dev->smbus, 0x00);
    ich2_gpio_handlers(dev);
    ich2_acpi_handlers(dev);
    acpi_ich_set_rates(dev->acpi, 0, 0);
    /* The ACPI block's copies of D31:F0 registers follow them. */
    acpi_ich_set_gpi_rout(dev->acpi, dev->regs[0][0xb8] | (dev->regs[0][0xb9] << 8) |
                                     (dev->regs[0][0xba] << 16) | ((uint32_t) dev->regs[0][0xbb] << 24));
    acpi_ich_set_no_reboot(dev->acpi, 0);
    ich2_nvr_handlers(dev);
    ich2_apic_window(dev);
    dev->tco_level = 0;
    ich2_tco_route(dev);
    ich2_trap_update(dev);
    ich2_gen_cntl_hi(dev);
    ich2_serirq_update(dev);
    ich2_gpi_update(dev);
    if (dev->v->ich2)
        sst_set_top_swap(!!(dev->gen_sts_hi & 0x20));

    if (dev->ac97)
        ac97_ich_set_disabled(dev->ac97, 0, 0);
}

static void
ich2_close(void *priv)
{
    ich2_t *dev = (ich2_t *) priv;

    for (int i = 0; i < ICH2_TRAPS; i++)
        if (dev->traps[i].trap)
            io_trap_remove(dev->traps[i].trap);

    io_set_float_hook(NULL, NULL);
    for (int m = 0; m < 4; m++) {
        if (dev->held_size[m])
            io_set_floated(dev->held_base[m], dev->held_size[m], 0);
    }
    for (size_t i = 0; i < (sizeof(ich2_lpc_ranges) / sizeof(ich2_lpc_ranges[0])); i++)
        io_set_floated(ich2_lpc_ranges[i].base, ich2_lpc_ranges[i].size, 0);
    fpu_ferr_irq_off = 0;
    pic_set_serirq_block(0x0000);
    if (pci_pirq_activity_priv == dev) {
        pci_pirq_activity_hook = NULL;
        pci_pirq_activity_priv = NULL;
    }
    if (pcpci_route_priv == dev) {
        pcpci_route_hook = NULL;
        pcpci_route_priv = NULL;
    }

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
ich2_init(const device_t *info)
{
    ich2_t *dev = (ich2_t *) calloc(1, sizeof(ich2_t));

    dev->type       = info->local;
    dev->v          = &ich_variants[dev->type];
    dev->freq_strap = 0x0f; /* RTCRST# default: 1111b */

    const usbn_pci_id_t usb1_id = { 0x8086, dev->v->ids[2], dev->v->rev, 0x0000, 0x0000 };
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
    /* Beige: the ICH/ICH0 have one UHCI (290655 10). */
    if (dev->v->ich2) {
        dev->uhci[1] = uhci_onboard_create(&usb2_id, ich2_usb2_legacy_smi, dev);
        uhci_onboard_set_irq(dev->uhci[1], &dev->pci_slot, PCI_INTC);
    }
    /* Their SVID/SID read the IDE function's (11.1.10; the ICH's: 8086h and
       the IDE function's ID, 290655 10.1.9-10). */
    uhci_onboard_set_subsys(dev->uhci[0], &dev->regs[1][0x2c]);
    if (dev->uhci[1])
        uhci_onboard_set_subsys(dev->uhci[1], &dev->regs[1][0x2c]);

    dev->nvr   = device_add_params(&nvr_at_device, (void *) (uintptr_t) NVR_PIIX4);
    dev->smbus = device_add(&ich_smbus_device);
    smbus_piix4_set_irq_hook(dev->smbus, ich2_smbus_irq, dev);
    smbus_piix4_set_smi_hook(dev->smbus, ich2_smbus_smi, dev);
    smbus_piix4_set_no_slave(dev->smbus, !dev->v->ich2);

    dev->acpi = device_add(&acpi_intel_ich2_device);
    acpi_ich_set_type(dev->acpi, dev->v->acpi_type);
    acpi_set_slot(dev->acpi, dev->pci_slot);
    acpi_set_nvr(dev->acpi, dev->nvr);
    acpi_set_sci_hook(dev->acpi, ich2_acpi_sci, dev);
    acpi_ich_set_tco_hook(dev->acpi, ich2_tco_int, dev);
    acpi_set_trap_update(dev->acpi, ich2_trap_update, dev);
    acpi_ich_set_gpi_pin_hook(dev->acpi, ich2_gpi_pin, dev);

    io_set_float_hook(ich2_float_hook, dev);
    pci_pirq_activity_hook = ich2_pirq_activity;
    pci_pirq_activity_priv = dev;
    pcpci_route_hook       = ich2_pcpci_routed;
    pcpci_route_priv       = dev;

    /* AC'97: the audio and modem controllers on INTB. */
    dev->ac97 = device_add(&ac97_ich_device);
    ac97_ich_set_slot(dev->ac97, &dev->pci_slot, PCI_INTB);
    ac97_ich_set_variant(dev->ac97, dev->v->ids[5], dev->v->ids[6], dev->v->rev, dev->v->ich2);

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
    .local         = ICH_82801BA,
    .init          = ich2_init,
    .close         = ich2_close,
    .reset         = ich2_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* Beige: the ICH (82801AA) and ICH0 (82801AB). */
const device_t ich_device = {
    .name          = "Intel 82801AA (ICH)",
    .internal_name = "ich",
    .flags         = DEVICE_PCI,
    .local         = ICH_82801AA,
    .init          = ich2_init,
    .close         = ich2_close,
    .reset         = ich2_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ich0_device = {
    .name          = "Intel 82801AB (ICH0)",
    .internal_name = "ich0",
    .flags         = DEVICE_PCI,
    .local         = ICH_82801AB,
    .init          = ich2_init,
    .close         = ich2_close,
    .reset         = ich2_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
