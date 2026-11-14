/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The ICS950227 CK-408 clock synthesizer ("Programmable Timing
 *          Control Hub for P4", datasheet 0641D, 2003-07) at SMBus 69h:
 *          bytes 0-23, reached by index block reads and writes (the host
 *          sends the first byte's index as the command; a write then sends
 *          the count and the bytes, a read returns byte 8's count and the
 *          bytes from the index on). The frequency it is asked to make is
 *          recorded, not applied: the bus speed stays the machine's. Its
 *          registers keep their values through system resets.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/i2c.h>
#include "cpu.h"
#include <beige/clock.h>
#include <beige/plat_unused.h>

#ifdef ENABLE_ICS950227_LOG
int ics950227_do_log = ENABLE_ICS950227_LOG;

static void
ics950227_log(const char *fmt, ...)
{
    va_list ap;

    if (ics950227_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ics950227_log(fmt, ...)
#endif

#define ICS950227_REGS 24

typedef struct ics950227_t {
    uint8_t regs[ICS950227_REGS];
    uint8_t index;
    uint8_t pos;  /* bytes of this transfer so far */
    uint8_t read; /* the transfer is a read */
    uint8_t wrote; /* a byte was written in this transfer */
    double  bus;   /* the CPU clock last made */
    void  (*bus_hook)(double hz);
} ics950227_t;

/* Power-on defaults (the datasheet's PWD column; X = latched or ROM table). */
static const uint8_t ics950227_defaults[ICS950227_REGS] = {
    0x18, /* 0: FS2-0 readback (set at reset), PCI_STOP# and CPU_STOP# high */
    0x07, /* 1: CPU0-2 enabled */
    0x7f, /* 2: PCICLK0-6 enabled */
    0xc7, /* 3: 48 MHz DOT/USB, PCICLK_F0-2 enabled */
    0x3f, /* 4: 3V66 outputs enabled */
    0x00, /* 5: edge rates medium */
    0xff, /* 6: vendor and revision ID */
    0x01, /* 7: device ID */
    0x0f, /* 8: byte count, 15 */
    0x0a, /* 9: watchdog 10 x 290 ms */
    0x00, /* 10: M/N and watchdog off */
    0x00, 0x00, 0x00, 0x00, /* 11-14: M/N and spread, latched */
    0x00, 0x00, 0x00, /* 15-17: dividers */
    0x04, /* 18: CPU skew */
    0x20, /* 19: PCI skew */
    0x40, /* 20: 3V66 skew */
    0x55, 0x55, 0x40 /* 21-23: slew rates medium */
};

/* Bits a write leaves alone: byte 0's readbacks, 1's MULTSEL0 and the IDs. */
static const uint8_t ics950227_ro[ICS950227_REGS] = {
    [0] = 0x17, [1] = 0x80, [6] = 0xff, [7] = 0xff
};

static uint8_t
ics950227_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    ics950227_t *dev = (ics950227_t *) priv;

    dev->pos   = 0;
    dev->read  = read;
    dev->wrote = 0;

    return 1;
}

/* The CPU clock: with M/NEN (byte 10 bit 7) the VCO, 14.318 MHz x (N + 8) /
   (M + 2) (N in byte 11 bit 7 and byte 12, M in byte 11 bits 6:0), through
   the CPU divider of byte 15 bits 3:0, the CK-408 "2-3-5-7" combination
   (bits 1:0 divide by 2, 3, 5 or 7, bits 3:2 multiply that by 1, 2, 4 or 8);
   without it the FS2-0 pins' frequency. The P4B's BIOS writes N 1B7h, M 0Eh
   and divider 1 for 133.33 MHz, N 1BBh and divider 4 for its 100 MHz
   setting (the datasheet's divider table, its Table 3, is not in the copy
   at hand: the two agree with this reading). */
static double
ics950227_cpu_clock(const ics950227_t *dev)
{
    static const double fs[4] = { 66666667.0, 100000000.0, 200000000.0, 133333333.0 };
    static const int    div[4] = { 2, 3, 5, 7 };

    if (dev->regs[10] & 0x80) {
        const int n    = ((dev->regs[11] & 0x80) << 1) | dev->regs[12];
        const int m    = dev->regs[11] & 0x7f;
        const int code = dev->regs[15] & 0x0f;

        return 14318180.0 * (n + 8) / (m + 2) / (div[code & 3] << ((code >> 2) & 3));
    }

    return fs[dev->regs[0] & 0x03];
}

static void
ics950227_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    ics950227_t *dev = (ics950227_t *) priv;
    double       hz;

    if (!dev->wrote)
        return;
    dev->wrote = 0;

    hz = ics950227_cpu_clock(dev);
    if ((hz != dev->bus) && dev->bus_hook) {
        ics950227_log("ICS950227: CPU clock %.2f MHz\n", hz / 1000000.0);
        dev->bus_hook(hz);
    }
    dev->bus = hz;
}

static uint8_t
ics950227_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    ics950227_t *dev = (ics950227_t *) priv;
    uint8_t      ret;

    if (dev->pos < 2) {
        /* The count first: byte 8's. */
        ret      = dev->regs[8];
        dev->pos = 2;
    } else {
        ret = (dev->index < ICS950227_REGS) ? dev->regs[dev->index] : 0xff;
        dev->index++;
    }

    ics950227_log("ICS950227: read %02X\n", ret);

    return ret;
}

static uint8_t
ics950227_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    ics950227_t *dev = (ics950227_t *) priv;

    if (dev->pos == 0) {
        dev->index = data;
        dev->pos   = 1;
    } else if ((dev->pos == 1) && !dev->read) {
        dev->pos = 2; /* the count */
    } else {
        if (dev->index < ICS950227_REGS) {
            const uint8_t ro = ics950227_ro[dev->index];

            ics950227_log("ICS950227: byte %d = %02X\n", dev->index, data);
            dev->regs[dev->index] = (dev->regs[dev->index] & ro) | (data & ~ro);
            dev->wrote            = 1;
        }
        dev->index++;
    }

    return 1;
}

/* Power-on only: the registers live through system resets (the reset line
   does not reach the part), which is how the P4B's BIOS tells the reset it
   made to apply a frequency (byte 10 M/NEN still set) from a hang. */
static void
ics950227_power_on(void *priv)
{
    ics950227_t *dev = (ics950227_t *) priv;

    memcpy(dev->regs, ics950227_defaults, sizeof(dev->regs));
    /* FS2-0 as the board straps them for its bus: 100 MHz 001, 133 MHz 011,
       66 MHz 000 (frequency table). */
    if (cpu_busspeed >= 125000000)
        dev->regs[0] |= 0x03;
    else if (cpu_busspeed >= 90000000)
        dev->regs[0] |= 0x01;
    dev->index = 0;
    dev->pos   = 0;
    dev->bus   = ics950227_cpu_clock(dev);
}

static void *
ics950227_init(UNUSED(const device_t *info))
{
    ics950227_t *dev = (ics950227_t *) calloc(1, sizeof(ics950227_t));

    ics950227_power_on(dev);
    i2c_sethandler(i2c_smbus, 0x69, 1, ics950227_start, ics950227_read, ics950227_write, ics950227_stop, dev);

    return dev;
}

static void
ics950227_close(void *priv)
{
    ics950227_t *dev = (ics950227_t *) priv;

    i2c_removehandler(i2c_smbus, 0x69, 1, ics950227_start, ics950227_read, ics950227_write, ics950227_stop, dev);
    free(dev);
}

/* Beige: told of each new CPU clock the part is programmed to make. */
void
ics950227_set_bus_hook(void *priv, void (*hook)(double hz))
{
    ics950227_t *dev = (ics950227_t *) priv;

    if (dev)
        dev->bus_hook = hook;
}

const device_t ics950227_device = {
    .name          = "ICS950227 Clock Generator",
    .internal_name = "ics950227",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ics950227_init,
    .close         = ics950227_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
