/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The two-digit POST code display at SMBus 2Bh that ASUS BIOSes of
 *          2001 drive (the P4B's; the CUSL2-C's, CUV4X-LS's and CUV4X-D's
 *          write it too). The part is not identified: it is emulated from
 *          what the BIOSes do. They write register 00h (FFh) and 08h, 0Ah
 *          and F1h once, then, with each POST code, register 02h the high
 *          digit and 01h the low one as seven-segment patterns (bit 0
 *          segment a ... bit 6 segment g: 3Fh "0", 06h "1", 39h "C") and 03h
 *          and 04h 00h; they read register 00h back. Every register keeps
 *          what was written. The digits shown go to the status bar
 *          ("POST LED: 41") unless a POST card is fitted, which has it.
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
#include <beige/plat_unused.h>
#include <beige/postled.h>

#ifdef ENABLE_ASUS_POSTLED_LOG
int asus_postled_do_log = ENABLE_ASUS_POSTLED_LOG;

static void
asus_postled_log(const char *fmt, ...)
{
    va_list ap;

    if (asus_postled_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define asus_postled_log(fmt, ...)
#endif

typedef struct asus_postled_t {
    uint8_t regs[256];
    uint8_t ptr;
    uint8_t pos;
    char    shown[3];
    char    ui[24];
} asus_postled_t;

extern void ui_sb_bugui(char *str);

/* A seven-segment pattern back to its hex digit, '?' for anything else. */
static char
asus_postled_digit(uint8_t seg)
{
    static const uint8_t pat[16] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07,
                                     0x7f, 0x6f, 0x77, 0x7c, 0x39, 0x5e, 0x79, 0x71 };

    seg &= 0x7f; /* bit 7, the decimal point */
    if (seg == 0x00)
        return ' ';
    for (int i = 0; i < 16; i++)
        if (pat[i] == seg)
            return "0123456789ABCDEF"[i];
    return '?';
}

static void
asus_postled_update(asus_postled_t *dev)
{
    const char hi = asus_postled_digit(dev->regs[0x02]);
    const char lo = asus_postled_digit(dev->regs[0x01]);

    if ((hi == dev->shown[0]) && (lo == dev->shown[1]))
        return;
    dev->shown[0] = hi;
    dev->shown[1] = lo;
    asus_postled_log("ASUS POST LED: %c%c\n", hi, lo);
    if (!postcard_enabled) {
        snprintf(dev->ui, sizeof(dev->ui), "POST LED: %c%c", hi, lo);
        ui_sb_bugui(dev->ui);
    }
}

static uint8_t
asus_postled_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), void *priv)
{
    asus_postled_t *dev = (asus_postled_t *) priv;

    dev->pos = 0;

    return 1;
}

static uint8_t
asus_postled_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    asus_postled_t *dev = (asus_postled_t *) priv;

    return dev->regs[dev->ptr++];
}

static uint8_t
asus_postled_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    asus_postled_t *dev = (asus_postled_t *) priv;

    if (dev->pos++ == 0)
        dev->ptr = data;
    else {
        dev->regs[dev->ptr] = data;
        /* The BIOS writes the high digit, then the low one: the pair is
           shown when the low one arrives. */
        if (dev->ptr == 0x01)
            asus_postled_update(dev);
        dev->ptr++;
    }

    return 1;
}

static void *
asus_postled_init(UNUSED(const device_t *info))
{
    asus_postled_t *dev = (asus_postled_t *) calloc(1, sizeof(asus_postled_t));

    i2c_sethandler(i2c_smbus, 0x2b, 1, asus_postled_start, asus_postled_read, asus_postled_write, NULL, dev);

    return dev;
}

static void
asus_postled_close(void *priv)
{
    asus_postled_t *dev = (asus_postled_t *) priv;

    i2c_removehandler(i2c_smbus, 0x2b, 1, asus_postled_start, asus_postled_read, asus_postled_write, NULL, dev);
    if (!postcard_enabled)
        ui_sb_bugui(NULL);
    free(dev);
}

const device_t asus_postled_device = {
    .name          = "ASUS POST Code Display (SMBus 2Bh)",
    .internal_name = "asus_postled",
    .flags         = 0,
    .local         = 0,
    .init          = asus_postled_init,
    .close         = asus_postled_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
