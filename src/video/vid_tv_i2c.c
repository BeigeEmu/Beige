/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Register stubs of the I2C TV chips of TV-in/TV-out boards
 *          (the Voodoo3 3500 TV's): enough for drivers to find them.
 *          Nothing is captured or encoded.
 *
 *          Philips SAA7114 video decoder (datasheet rev 03, 2006):
 *          slave 42h/43h, a subaddress byte then data, auto-increment;
 *          00h chip version (read only), 1Fh decoder status (read only),
 *          60h-62h slicer status (read only). With no video source the
 *          status says both loops unlocked, not ready for capture.
 *
 *          Conexant Bt868/Bt869 video encoder (100123B, Sep 2000):
 *          slave 88h/89h, write-only registers by subaddress; a read
 *          returns one status byte chosen by ESTATUS (C4h bits 7:6),
 *          00 = part ID and version (Table 2-2). SRESET and CHECK_STAT
 *          (BAh bits 7/6) clear themselves; no TV is ever detected.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <wchar.h>
#include <beige/beige.h>
#include <beige/i2c.h>
#include <beige/plat_unused.h>
#include <beige/vid_tv_i2c.h>

#ifdef ENABLE_TV_I2C_LOG
int tv_i2c_do_log = ENABLE_TV_I2C_LOG;

static void
tv_i2c_log(const char *fmt, ...)
{
    va_list ap;

    if (tv_i2c_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tv_i2c_log(fmt, ...)
#endif

/* ---- SAA7114 ---- */

typedef struct saa7114_t {
    void   *i2c;
    uint8_t addr;
    uint8_t regs[256];
    uint8_t sub;
    uint8_t sub_pending; /* next write byte is the subaddress */
    uint8_t id_index;
} saa7114_t;

/* Register 00h's low nibble, indexed by the last value written to 00h:
   "1f7114d0e1..." -- what the SAA711x answer there (Linux saa7115.c's
   chip detection reads it). The datasheet documents only 00h[7:4]. */
static const uint8_t saa7114_id_nibbles[16] = {
    0x1, 0xf, 0x7, 0x1, 0x1, 0x4, 0xd, 0x0, 0xe, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0
};

static uint8_t
saa7114_reg_read(saa7114_t *dev, uint8_t reg)
{
    switch (reg) {
        case 0x00: /* chip version CV3-CV0 in 7:4 */
            return 0x10 | saa7114_id_nibbles[dev->id_index & 0x0f];
        case 0x1f: /* decoder status: HLVLN (loops unlocked), not ready for capture */
            return 0x40;
        case 0x60: /* slicer status bytes: nothing sliced */
        case 0x61:
        case 0x62:
            return 0x00;
        default:
            return dev->regs[reg];
    }
}

static uint8_t
saa7114_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    saa7114_t *dev = (saa7114_t *) priv;

    if (!read)
        dev->sub_pending = 1;
    return 1;
}

static uint8_t
saa7114_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    saa7114_t *dev = (saa7114_t *) priv;
    uint8_t    ret = saa7114_reg_read(dev, dev->sub);

    tv_i2c_log("SAA7114: read(%02X) = %02X\n", dev->sub, ret);
    dev->sub++;
    return ret;
}

static uint8_t
saa7114_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    saa7114_t *dev = (saa7114_t *) priv;

    if (dev->sub_pending) {
        dev->sub         = data;
        dev->sub_pending = 0;
        return 1;
    }

    tv_i2c_log("SAA7114: write(%02X, %02X)\n", dev->sub, data);
    if (dev->sub == 0x00)
        dev->id_index = data;
    else if ((dev->sub != 0x1f) && ((dev->sub < 0x60) || (dev->sub > 0x62)))
        dev->regs[dev->sub] = data;
    dev->sub++;
    return 1;
}

static void
saa7114_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    saa7114_t *dev = (saa7114_t *) priv;

    dev->sub_pending = 0;
}

void *
saa7114_init(void *i2c, uint8_t addr)
{
    saa7114_t *dev = (saa7114_t *) calloc(1, sizeof(saa7114_t));

    dev->i2c  = i2c;
    dev->addr = addr;
    i2c_sethandler(dev->i2c, dev->addr, 1, saa7114_start, saa7114_read, saa7114_write, saa7114_stop, dev);

    return dev;
}

void
saa7114_close(void *priv)
{
    saa7114_t *dev = (saa7114_t *) priv;

    i2c_removehandler(dev->i2c, dev->addr, 1, saa7114_start, saa7114_read, saa7114_write, saa7114_stop, dev);
    free(dev);
}

/* ---- Bt868/Bt869 ---- */

#define BT868_REG_RESET   0xba /* SRESET 7, CHECK_STAT 6 */
#define BT868_REG_ESTATUS 0xc4 /* ESTATUS[1:0] 7:6 */

typedef struct bt868_t {
    void   *i2c;
    uint8_t addr;
    uint8_t id;
    uint8_t regs[256];
    uint8_t sub;
    uint8_t sub_pending;
} bt868_t;

static uint8_t
bt868_status(const bt868_t *dev)
{
    switch (dev->regs[BT868_REG_ESTATUS] >> 6) {
        case 0: /* ID[2:0], version 1 */
            return (dev->id << 5) | 0x01;
        default: /* 01: no monitor on any DAC, field 0; 10: no FIFO errors, PAL pin low */
            return 0x00;
    }
}

static uint8_t
bt868_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    bt868_t *dev = (bt868_t *) priv;

    if (!read)
        dev->sub_pending = 1;
    return 1;
}

static uint8_t
bt868_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    const bt868_t *dev = (bt868_t *) priv;
    uint8_t        ret = bt868_status(dev);

    tv_i2c_log("Bt86%c: read = %02X\n", dev->id ? '9' : '8', ret);
    return ret;
}

static uint8_t
bt868_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    bt868_t *dev = (bt868_t *) priv;

    if (dev->sub_pending) {
        dev->sub         = data;
        dev->sub_pending = 0;
        return 1;
    }

    tv_i2c_log("Bt86%c: write(%02X, %02X)\n", dev->id ? '9' : '8', dev->sub, data);
    if (dev->sub == BT868_REG_RESET) {
        if (data & 0x80) /* SRESET: every register to 0 */
            memset(dev->regs, 0, sizeof(dev->regs));
        dev->regs[BT868_REG_RESET] = data & 0x3f;
    } else
        dev->regs[dev->sub] = data;
    dev->sub++;
    return 1;
}

static void
bt868_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    bt868_t *dev = (bt868_t *) priv;

    dev->sub_pending = 0;
}

void *
bt868_init(void *i2c, uint8_t addr, uint8_t id)
{
    bt868_t *dev = (bt868_t *) calloc(1, sizeof(bt868_t));

    dev->i2c  = i2c;
    dev->addr = addr;
    dev->id   = id & 7;
    i2c_sethandler(dev->i2c, dev->addr, 1, bt868_start, bt868_read, bt868_write, bt868_stop, dev);

    return dev;
}

void
bt868_close(void *priv)
{
    bt868_t *dev = (bt868_t *) priv;

    i2c_removehandler(dev->i2c, dev->addr, 1, bt868_start, bt868_read, bt868_write, bt868_stop, dev);
    free(dev);
}
