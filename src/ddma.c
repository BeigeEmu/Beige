/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Distributed DMA emulation.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2020 Miran Grca.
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
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/io.h>
#include <beige/pci.h>
#include <beige/pic.h>
#include <beige/timer.h>
#include <beige/keyboard.h>
#include <beige/nvr.h>
#include <beige/pit.h>
#include <beige/dma.h>
#include <beige/ddma.h>
#include <beige/plat_unused.h>

#ifdef ENABLE_DDMA_LOG
uint8_t ddma_do_log = ENABLE_DDMA_LOG;

static void
ddma_log(const char *fmt, ...)
{
    va_list ap;

    if (ddma_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ddma_log(fmt, ...)
#endif

/* Beige: the chipset's DDMA channel registers name where the slave's DMA
   registers are: a real DDMA master forwards the legacy 8237 accesses of
   that channel there and never decodes the slave's base itself. The
   handlers below stand in for a slave on cards that have none emulated;
   on a card that decodes its own (the ESS Solo-1's DDMA) they must keep
   off, or both answer: reads were ANDed with the 8237 channel's count --
   the base count the driver wrote, as that channel never moves -- and
   writes went to the 8237 too. ESS's Windows 9x driver then read the
   Solo-1's count as 055Fh & 0ABFh = 001Fh at every other interrupt and
   copied the half of its ring still being recorded (WAVs spliced every
   62 ms at 22 kHz). */
#define DDMA_REAL_SLAVES 4
static uint16_t ddma_real_slave[DDMA_REAL_SLAVES];

/* the chipset's DDMA master, if the machine has one. */
static ddma_t *ddma_master = NULL;

int
ddma_channel_is_mapped(uint8_t ch, uint16_t base)
{
    if ((ddma_master == NULL) || (ch >= 8) || (base == 0x0000))
        return 0;

    return ddma_master->channels[ch].enable && (ddma_master->channels[ch].io_base == base);
}

int (*pcpci_route_hook)(void *priv, uint8_t ch) = NULL;
void *pcpci_route_priv                          = NULL;

int
pcpci_channel_is_routed(uint8_t ch)
{
    if (ch >= 8)
        return 0;

    return (pcpci_route_hook == NULL) || pcpci_route_hook(pcpci_route_priv, ch);
}

void
ddma_claim_slave(uint16_t base, int claim)
{
    int free_slot = -1;

    base &= 0xfff0;
    if (base == 0x0000)
        return;

    for (int i = 0; i < DDMA_REAL_SLAVES; i++) {
        if (ddma_real_slave[i] == base) {
            if (!claim)
                ddma_real_slave[i] = 0x0000;
            return;
        }
        if ((ddma_real_slave[i] == 0x0000) && (free_slot < 0))
            free_slot = i;
    }

    if (claim && (free_slot >= 0))
        ddma_real_slave[free_slot] = base;
}

static int
ddma_slave_is_real(uint16_t addr)
{
    addr &= 0xfff0;

    for (int i = 0; i < DDMA_REAL_SLAVES; i++) {
        if (ddma_real_slave[i] == addr)
            return 1;
    }

    return 0;
}

/* Beige: a DDMA slave's registers for 8237 channel ch, as the stand-in
   below answers them; also for devices that decode a slave of their own
   (the Yamaha DS-1) and keep the channel itself in the 8237. */
uint8_t
ddma_slave_read(uint8_t ch, uint16_t addr)
{
    uint8_t ret  = 0xff;
    uint8_t dmab = (ch >= 4) ? 0xc0 : 0x00;
    uint8_t dmas = (ch >= 4) ? 0x01 : 0x00;

    ch &= 7;

    switch (addr & 0x0f) {
        case 0x00:
            ret = dma[ch].ac & 0xff;
            break;
        case 0x01:
            ret = (dma[ch].ac >> 8) & 0xff;
            break;
        case 0x02:
            ret = dma[ch].page;
            break;
        case 0x04:
            ret = dma[ch].cc & 0xff;
            break;
        case 0x05:
            ret = (dma[ch].cc >> 8) & 0xff;
            break;
        case 0x08:
            ret = inb(dmab + (0x08 << dmas));
            break;

        default:
            break;
    }

    ddma_log("DDMA: [R] ch %i %04X = %02X\n", ch, addr, ret);

    return ret;
}

static uint8_t
ddma_reg_read(uint16_t addr, void *priv)
{
    const ddma_channel_t *dev = (ddma_channel_t *) priv;

    if (ddma_slave_is_real(addr))
        return 0xff; /* Beige: the device's own slave answers */

    return ddma_slave_read(dev->channel, addr);
}

void
ddma_slave_write(uint8_t ch, uint16_t addr, uint8_t val)
{
    uint8_t page_regs[4] = { 7, 3, 1, 2 };
    uint8_t dmab         = (ch >= 4) ? 0xc0 : 0x00;
    uint8_t dmas         = (ch >= 4) ? 0x01 : 0x00;

    ch &= 7;

    switch (addr & 0x0f) {
        case 0x00:
            dma[ch].ab = (dma[ch].ab & 0xffff00) | val;
            dma[ch].ac = dma[ch].ab;
            break;
        case 0x01:
            dma[ch].ab = (dma[ch].ab & 0xff00ff) | (val << 8);
            dma[ch].ac = dma[ch].ab;
            break;
        case 0x02:
            if (ch >= 4)
                outb(0x88 + page_regs[ch & 3], val);
            else
                outb(0x80 + page_regs[ch & 3], val);
            break;
        case 0x04:
            dma[ch].cb = (dma[ch].cb & 0xffff00) | val;
            dma[ch].cc = dma[ch].cb;
            break;
        case 0x05:
            dma[ch].cb = (dma[ch].cb & 0xff00ff) | (val << 8);
            dma[ch].cc = dma[ch].cb;
            break;
        case 0x08:
            outb(dmab + (0x08 << dmas), val);
            break;
        case 0x09:
            outb(dmab + (0x09 << dmas), val);
            break;
        case 0x0a:
            outb(dmab + (0x0a << dmas), val);
            break;
        case 0x0b:
            outb(dmab + (0x0b << dmas), val);
            break;
        case 0x0d:
            outb(dmab + (0x0d << dmas), val);
            break;
        case 0x0e:
            outb(dmab + (0x0e << dmas), val);
            break;
        case 0x0f:
            outb(dmab + (0x0f << dmas), val);
            break;

        default:
            break;
    }
}

static void
ddma_reg_write(uint16_t addr, uint8_t val, void *priv)
{
    const ddma_channel_t *dev = (ddma_channel_t *) priv;

    if (ddma_slave_is_real(addr))
        return; /* Beige: for the device's own slave only */

    ddma_slave_write(dev->channel, addr, val);
}

void
ddma_update_io_mapping(ddma_t *dev, uint8_t ch, uint8_t base_l, uint8_t base_h, uint8_t enable)
{
    if (ch >= 8)
        return;

    if (dev->channels[ch].enable && (dev->channels[ch].io_base != 0x0000))
        io_removehandler(dev->channels[ch].io_base, 0x10, ddma_reg_read, NULL, NULL, ddma_reg_write, NULL, NULL, &dev->channels[ch]);

    dev->channels[ch].io_base = base_l | (base_h << 8);
    dev->channels[ch].enable  = enable;

    ddma_log("DDMA: chipset channel %i -> slave %04X, %sabled\n", ch, dev->channels[ch].io_base, enable ? "en" : "dis");

    if (dev->channels[ch].enable && (dev->channels[ch].io_base != 0x0000))
        io_sethandler(dev->channels[ch].io_base, 0x10, ddma_reg_read, NULL, NULL, ddma_reg_write, NULL, NULL, &dev->channels[ch]);
}

static void
ddma_close(void *priv)
{
    ddma_t *dev = (ddma_t *) priv;

    if (ddma_master == dev)
        ddma_master = NULL;
    free(dev);
}

static void *
ddma_init(UNUSED(const device_t *info))
{
    ddma_t *dev;

    dev = (ddma_t *) calloc(1, sizeof(ddma_t));
    if (dev == NULL)
        return (NULL);

    for (uint8_t i = 0; i < 8; i++)
        dev->channels[i].channel = i;

    ddma_master = dev;

    return dev;
}

const device_t ddma_device = {
    .name          = "Distributed DMA",
    .internal_name = "ddma",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = ddma_init,
    .close         = ddma_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
