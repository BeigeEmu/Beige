/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The ITE IT8888F PCI-to-ISA bridge, which gives boards whose
 *          chipset has no ISA bus (the Intel ICH family) their ISA slots.
 *
 *          Its PCI configuration space, from ITE's IT8888F specification
 *          (V0.9): 40h-4Fh the Distributed DMA slave channels, with the
 *          PC/PCI DMA channel enables at 48h; 50h ROM and ISA spaces and
 *          timing (bit 0 subtractive decode, which also makes the class
 *          code an ISA bridge's); 54h retry and discard timers; 58h-6Fh six
 *          I/O and 70h-7Fh four memory windows decoded positively.
 *
 *          The registers keep what is written, and nothing more: ISA cards
 *          answer whatever the bridge decodes, and their DMA channels are
 *          the chipset's 8237, so the bridge's DDMA slaves, its PC/PCI
 *          channel enables and its decode windows have no effect here. Its
 *          subtractive decode is told to the chipset, which otherwise holds
 *          back the cycles it does not pass to LPC.
 *
 *          The bridge's IDSEL is AD22 (device 6), which the ICH's HIDE_ISA
 *          bit holds back: with it set the bridge answers no configuration
 *          cycle, so that an operating system sees one ISA bridge only.
 *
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
#include <beige/device.h>
#include <beige/pci.h>
#include <beige/chipset.h>
#include <beige/plat_unused.h>

#ifdef ENABLE_IT8888_LOG
int it8888_do_log = ENABLE_IT8888_LOG;

static void
it8888_log(const char *fmt, ...)
{
    va_list ap;

    if (it8888_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define it8888_log(fmt, ...)
#endif

typedef struct it8888_t {
    uint8_t regs[256];
    uint8_t pci_slot;
    int   (*hidden)(void *priv); /* whether the chipset holds IDSEL back */
    void   *hidden_priv;
    void  (*subtractive)(void *priv, int on); /* tells the chipset of 50h bit 0 */
    void   *subtractive_priv;
} it8888_t;

/* The writable bits of 40h-7Fh. */
static const uint8_t it8888_wmask[0x40] = {
    0xf9, 0xff, 0xf9, 0xff, 0xf9, 0xff, 0xf9, 0xff, /* DDMA channels 0-3 */
    0xff, 0xff, 0xf9, 0xff, 0xf9, 0xff, 0xf9, 0xff, /* PC/PCI, Type F, DDMA channels 5-7 */
    0xeb, 0xff, 0xff, 0xff, 0xbf, 0xbf, 0xfa, 0xff, /* 50h, 54h */
    0xff, 0xff, 0x00, 0xf7, 0xff, 0xff, 0x00, 0xf7, /* I/O windows */
    0xff, 0xff, 0x00, 0xf7, 0xff, 0xff, 0x00, 0xf7,
    0xff, 0xff, 0x00, 0xf7, 0xff, 0xff, 0x00, 0xf7,
    0xc0, 0xff, 0xff, 0xe7, 0xc0, 0xff, 0xff, 0xe7, /* memory windows */
    0xc0, 0xff, 0xff, 0xe7, 0xc0, 0xff, 0xff, 0xe7
};

static uint8_t
it8888_read(int func, int addr, UNUSED(int len), void *priv)
{
    const it8888_t *dev = (it8888_t *) priv;

    if ((func != 0) || (dev->hidden && dev->hidden(dev->hidden_priv)))
        return 0xff;

    addr &= 0xff;
    /* An ISA bridge with subtractive decode on, else another bridge. */
    if (addr == 0x0a)
        return (dev->regs[0x50] & 0x01) ? 0x01 : 0x80;

    return dev->regs[addr];
}

static void
it8888_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    it8888_t *dev = (it8888_t *) priv;

    addr &= 0xff;
    if ((func != 0) || (dev->hidden && dev->hidden(dev->hidden_priv)))
        return;

    it8888_log("IT8888: [W] %02X = %02X\n", addr, val);

    switch (addr) {
        case 0x04: /* parity error response; I/O, memory and master are always on */
            dev->regs[addr] = (val & 0x40) | 0x07;
            break;
        case 0x05: /* SERR# enable */
            dev->regs[addr] = val & 0x01;
            break;
        case 0x2c ... 0x2f: /* the subsystem IDs, unlocked by 56h bit 6 */
            if (dev->regs[0x56] & 0x40)
                dev->regs[addr] = val;
            break;
        case 0x40 ... 0x7f:
            dev->regs[addr] = (dev->regs[addr] & ~it8888_wmask[addr - 0x40]) | (val & it8888_wmask[addr - 0x40]);
            if ((addr == 0x50) && dev->subtractive)
                dev->subtractive(dev->subtractive_priv, dev->regs[0x50] & 0x01);
            break;
        default:
            break;
    }
}

/* Set by the board: asks the chipset whether it hides the bridge. */
void
it8888_set_hidden_hook(void *priv, int (*hidden)(void *priv), void *hidden_priv)
{
    it8888_t *dev = (it8888_t *) priv;

    dev->hidden      = hidden;
    dev->hidden_priv = hidden_priv;
}

/* Set by the board: told whenever the subtractive decode is turned on or off. */
void
it8888_set_subtractive_hook(void *priv, void (*subtractive)(void *priv, int on), void *subtractive_priv)
{
    it8888_t *dev = (it8888_t *) priv;

    dev->subtractive      = subtractive;
    dev->subtractive_priv = subtractive_priv;
}

static void
it8888_reset(void *priv)
{
    it8888_t *dev = (it8888_t *) priv;

    memset(dev->regs, 0x00, sizeof(dev->regs));
    dev->regs[0x00] = 0x83; /* ITE */
    dev->regs[0x01] = 0x12;
    dev->regs[0x02] = 0x88; /* IT8888 */
    dev->regs[0x03] = 0x88;
    dev->regs[0x04] = 0x07;
    dev->regs[0x06] = 0x80; /* fast back-to-back capable */
    dev->regs[0x07] = 0x02; /* medium DEVSEL# timing */
    dev->regs[0x08] = 0x03;
    dev->regs[0x0b] = 0x06; /* bridge */
    dev->regs[0x48] = 0xff; /* every PC/PCI DMA channel on */
    dev->regs[0x4a] = 0x02; /* channels 5-7 are 16 bits wide */
    dev->regs[0x4c] = 0x02;
    dev->regs[0x4e] = 0x02;
    dev->regs[0x50] = 0x20;
    dev->regs[0x51] = 0xf0;
    dev->regs[0x52] = 0xff;
    dev->regs[0x53] = 0x01;
    dev->regs[0x54] = 0x3f;
    dev->regs[0x55] = 0x3f;
    dev->regs[0x57] = 0x8c;
    if (dev->subtractive)
        dev->subtractive(dev->subtractive_priv, 0);
}

static void
it8888_close(void *priv)
{
    free(priv);
}

static void *
it8888_init(UNUSED(const device_t *info))
{
    it8888_t *dev = (it8888_t *) calloc(1, sizeof(it8888_t));

    pci_add_card(PCI_ADD_BRIDGE, it8888_read, it8888_write, dev, &dev->pci_slot);
    it8888_reset(dev);

    return dev;
}

const device_t it8888_device = {
    .name          = "ITE IT8888F PCI-to-ISA Bridge",
    .internal_name = "it8888",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = it8888_init,
    .close         = it8888_close,
    .reset         = it8888_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
