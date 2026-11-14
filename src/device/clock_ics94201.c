/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The ICS94201 programmable clock synthesizer for 810/810E/815
 *          ("Programmable System Frequency Generator for PII/III",
 *          datasheet 0428B, 2005-11) at SMBus 69h: bytes 0-28, written by
 *          block writes from byte 0 on (the command and count are sent and
 *          ignored), read by block reads that return byte 6's count and the
 *          bytes from byte 0 on.
 *
 *          The CPU clock: byte 0 bit 3 set takes FS4-FS0 from byte 0 (bits
 *          2, 7:4), clear from the pins latched at power-on; each of the 32
 *          settings is a VCO (14.318 MHz x VCO / REF divider) and a VCO to
 *          CPU ratio (6, 2 or 3). Byte 8 bit 7 set takes the VCO from bytes
 *          14-15 instead (REF divider = byte 14 bits 6:0 + 2, VCO divider =
 *          byte 15 and byte 14 bit 7 + 8), at the setting's ratio. Bytes
 *          14-15, 16-17 and 18-20 load only as whole sets. The watchdog
 *          (bytes 8-9) is kept but never fires. The registers keep their
 *          values through system resets.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/i2c.h>
#include "cpu.h"
#include <beige/clock.h>
#include <beige/plat_unused.h>

#ifdef ENABLE_ICS94201_LOG
int ics94201_do_log = ENABLE_ICS94201_LOG;

static void
ics94201_log(const char *fmt, ...)
{
    va_list ap;

    if (ics94201_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ics94201_log(fmt, ...)
#endif

#define ICS94201_REGS 29

/* The 32 settings (byte 0's table): VCO divider, REF divider, VCO to CPU
   ratio, the CPU clock in kHz as the datasheet gives it, and its PCI
   divider. */
typedef struct ics94201_setting_t {
    uint16_t vco;
    uint8_t  ref;
    uint8_t  ratio;
    uint32_t cpu_khz;
    uint8_t  pci_div;
} ics94201_setting_t;

static const ics94201_setting_t ics94201_settings[32] = {
    { 501, 18, 6,  66430, 2 }, { 352, 14, 6,  60000, 2 }, { 504, 18, 6,  66800, 2 }, { 315, 11, 6,  68330, 2 },
    { 440, 15, 6,  70000, 2 }, { 440, 14, 6,  75000, 2 }, { 503, 15, 6,  80000, 2 }, { 313,  9, 6,  83000, 2 },
    { 515, 37, 2,  99650, 3 }, { 440, 35, 2,  90000, 3 }, { 518, 37, 2, 100230, 3 }, { 446, 31, 2, 103000, 3 },
    { 484, 33, 2, 105000, 3 }, { 507, 33, 2, 110000, 3 }, { 514, 32, 2, 115000, 3 }, { 447, 16, 2, 200000, 3 },
    { 501, 18, 3, 132860, 4 }, { 454, 13, 3, 166670, 4 }, { 504, 18, 3, 133640, 4 }, { 488, 17, 3, 137000, 4 },
    { 440, 15, 3, 140000, 4 }, { 395, 13, 3, 145000, 4 }, { 440, 14, 3, 150000, 4 }, { 503, 15, 3, 160000, 4 },
    { 501, 18, 3, 132860, 4 }, { 454, 13, 3, 166670, 4 }, { 504, 18, 3, 133640, 4 }, { 488, 17, 3, 137000, 4 },
    { 440, 15, 3, 140000, 4 }, { 395, 13, 3, 145000, 4 }, { 440, 14, 3, 150000, 4 }, { 503, 15, 3, 160000, 4 }
};

typedef struct ics94201_t {
    uint8_t  regs[ICS94201_REGS];
    uint8_t  pend[ICS94201_REGS]; /* this transfer's bytes, loaded at its stop */
    uint32_t pend_mask;
    uint8_t  index;
    uint8_t  pos;    /* bytes of this transfer so far */
    uint8_t  read;   /* the transfer is a read */
    uint8_t  fs;     /* FS4-FS0 as latched at power-on */
    double   bus;    /* the CPU clock last made */
    void   (*bus_hook)(double hz);
} ics94201_t;

/* Bits a write leaves alone: the latched FS# readbacks (byte 1 bits 7:5, byte
   4 bits 4 and 2, byte 7) and the IDs (bytes 11-12). */
static const uint8_t ics94201_ro[ICS94201_REGS] = {
    [1] = 0xe0, [4] = 0x14, [7] = 0xff, [11] = 0xff, [12] = 0xff
};

static uint8_t
ics94201_setting(const ics94201_t *dev)
{
    const uint8_t b0 = dev->regs[0];

    if (!(b0 & 0x08))
        return dev->fs;
    /* FS4 bit 2, FS3-FS0 bits 7:4. */
    return ((b0 & 0x04) << 2) | (b0 >> 4);
}

static double
ics94201_cpu_clock(const ics94201_t *dev)
{
    const ics94201_setting_t *s = &ics94201_settings[ics94201_setting(dev)];

    if (dev->regs[8] & 0x80) {
        const int vco = ((dev->regs[15] << 1) | (dev->regs[14] >> 7)) + 8;
        const int ref = (dev->regs[14] & 0x7f) + 2;

        return 14318180.0 * vco / ref / s->ratio;
    }

    return s->cpu_khz * 1000.0;
}

/* Bytes 14-15 read back the dividers of the setting in use until they are
   programmed (byte 8 bit 7). */
static void
ics94201_show_dividers(ics94201_t *dev)
{
    const ics94201_setting_t *s = &ics94201_settings[ics94201_setting(dev)];
    const int                 n = s->vco - 8;

    if (dev->regs[8] & 0x80)
        return;
    dev->regs[14] = ((n & 1) << 7) | (s->ref - 2);
    dev->regs[15] = n >> 1;
}

static void
ics94201_apply(ics94201_t *dev)
{
    const double hz = ics94201_cpu_clock(dev);

    ics94201_show_dividers(dev);
    if (hz == dev->bus)
        return;
    dev->bus = hz;
    ics94201_log("ICS94201: setting %d, CPU clock %.2f MHz\n", ics94201_setting(dev), hz / 1000000.0);
    cpu_set_pci_speed((int) (hz / ics94201_settings[ics94201_setting(dev)].pci_div));
    if (dev->bus_hook)
        dev->bus_hook(hz);
}

static uint8_t
ics94201_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    ics94201_t *dev = (ics94201_t *) priv;

    dev->pos       = 0;
    dev->index     = 0;
    dev->read      = read;
    dev->pend_mask = 0;

    return 1;
}

/* The end of a transfer: its bytes load, the sets 14-15, 16-17 and 18-20 only
   whole. */
static void
ics94201_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    ics94201_t    *dev  = (ics94201_t *) priv;
    const uint32_t mask = dev->pend_mask;

    if (!mask)
        return;
    dev->pend_mask = 0;

    for (uint8_t i = 0; i < ICS94201_REGS; i++) {
        if (!(mask & (1u << i)))
            continue;
        if (((i == 14) || (i == 15)) && ((mask & 0x0000c000) != 0x0000c000))
            continue;
        if (((i == 16) || (i == 17)) && ((mask & 0x00030000) != 0x00030000))
            continue;
        if ((i >= 18) && (i <= 20) && ((mask & 0x001c0000) != 0x001c0000))
            continue;
        dev->regs[i] = (dev->regs[i] & ics94201_ro[i]) | (dev->pend[i] & ~ics94201_ro[i]);
    }

    ics94201_apply(dev);
}

static uint8_t
ics94201_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    ics94201_t *dev = (ics94201_t *) priv;
    uint8_t     ret;

    if (dev->pos < 2) {
        /* The count first (after the command, if one was sent): byte 6's. */
        ret      = dev->regs[6];
        dev->pos = 2;
    } else {
        ret = (dev->index < ICS94201_REGS) ? dev->regs[dev->index] : 0xff;
        dev->index++;
    }

    ics94201_log("ICS94201: read %02X\n", ret);

    return ret;
}

static uint8_t
ics94201_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    ics94201_t *dev = (ics94201_t *) priv;

    if (dev->pos < 2) {
        /* The command code, then the byte count: both ignored. */
        ics94201_log("ICS94201: %s %02X\n", dev->pos ? "count" : "command", data);
        dev->pos++;
    } else {
        if (dev->index < ICS94201_REGS) {
            ics94201_log("ICS94201: byte %d = %02X\n", dev->index, data);
            dev->pend[dev->index] = data;
            dev->pend_mask |= 1u << dev->index;
        }
        dev->index++;
    }

    return 1;
}

/* The FS# readbacks, inverted from the latched pins: byte 1 bits 7, 6, 5
   FS3#, FS0#, FS2#; byte 4 bits 4 and 2 FS4#, FS1#; byte 7 bits 4:0. */
static void
ics94201_latch(ics94201_t *dev)
{
    const uint8_t inv = ~dev->fs & 0x1f;

    dev->regs[1] = (dev->regs[1] & 0x1f) | ((inv & 0x08) << 4) | ((inv & 0x01) << 6) | ((inv & 0x04) << 3);
    dev->regs[4] = (dev->regs[4] & 0xeb) | (inv & 0x10) | ((inv & 0x02) << 1);
    dev->regs[7] = inv;
}

/* Power-on only: the registers live through system resets. */
static void
ics94201_power_on(ics94201_t *dev)
{
    uint32_t best = UINT32_MAX;
    uint8_t  inv;

    /* The FS pins as the board straps them for its bus: the nearest setting
       (the first of equals). */
    dev->fs = 0;
    for (uint8_t i = 0; i < 32; i++) {
        const int32_t  d     = (int32_t) (cpu_busspeed / 1000) - (int32_t) ics94201_settings[i].cpu_khz;
        const uint32_t delta = (uint32_t) ((d < 0) ? -d : d);

        if (delta < best) {
            best    = delta;
            dev->fs = i;
        }
    }

    memset(dev->regs, 0x00, sizeof(dev->regs));
    /* Power-on defaults (the datasheet's PWD column). */
    dev->regs[1]  = 0x1f;
    dev->regs[2]  = 0xff;
    dev->regs[3]  = 0xff;
    dev->regs[4]  = 0xeb;
    dev->regs[5]  = 0xff;
    dev->regs[6]  = 0x06; /* byte count */
    ics94201_latch(dev);
    dev->regs[9]  = 0xff; /* watchdog count */
    dev->regs[11] = 0x01; /* vendor ID 0001 (ICS); device ID not given */
    dev->regs[22] = 0x90; /* 3V66 to PCI skew 2.5 ns */
    dev->regs[23] = 0x07; /* 3V66 to IOAPIC skew 2.5 ns */
    dev->pend_mask = 0;
    dev->index     = 0;
    dev->pos       = 0;
    ics94201_show_dividers(dev);
    dev->bus = ics94201_cpu_clock(dev);
}

static void *
ics94201_init(UNUSED(const device_t *info))
{
    ics94201_t *dev = (ics94201_t *) calloc(1, sizeof(ics94201_t));

    ics94201_power_on(dev);
    i2c_sethandler(i2c_smbus, 0x69, 1, ics94201_start, ics94201_read, ics94201_write, ics94201_stop, dev);

    return dev;
}

static void
ics94201_close(void *priv)
{
    ics94201_t *dev = (ics94201_t *) priv;

    i2c_removehandler(i2c_smbus, 0x69, 1, ics94201_start, ics94201_read, ics94201_write, ics94201_stop, dev);
    free(dev);
}

/* Beige: the FS pins as latched now. */
uint8_t
ics94201_get_fs_pins(void *priv)
{
    const ics94201_t *dev = (ics94201_t *) priv;

    return dev ? dev->fs : 0;
}

/* Beige: new levels on the FS pins, latched as at a power-on (the ASUS
   JumperFree boards drive them through the AS99127F and latch them at each
   reset): the readbacks follow, and in hardware select mode the clock. */
void
ics94201_set_fs_pins(void *priv, uint8_t fs)
{
    ics94201_t *dev = (ics94201_t *) priv;

    if (!dev)
        return;
    ics94201_log("ICS94201: pins %02X\n", fs & 0x1f);
    dev->fs = fs & 0x1f;
    ics94201_latch(dev);
    ics94201_apply(dev);
}

/* Beige: told of each new CPU clock the part is programmed to make. */
void
ics94201_set_bus_hook(void *priv, void (*hook)(double hz))
{
    ics94201_t *dev = (ics94201_t *) priv;

    if (dev)
        dev->bus_hook = hook;
}

const device_t ics94201_device = {
    .name          = "ICS94201 Clock Generator",
    .internal_name = "ics94201",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ics94201_init,
    .close         = ics94201_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
