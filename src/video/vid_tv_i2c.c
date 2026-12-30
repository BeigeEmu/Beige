/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The I2C TV chips of TV-in/TV-out boards (the Voodoo3 3500
 *          TV's): register stubs, enough for drivers to find them, and
 *          the decoder's output of the card's video input source.
 *
 *          Philips SAA7114 video decoder (datasheet rev 03, 2006):
 *          slave 42h/43h, a subaddress byte then data, auto-increment;
 *          00h chip version (read only), 1Fh decoder status (read only),
 *          60h-62h slicer status, 8Fh scaler status (read only). With no
 *          video source the status says both loops unlocked, not ready
 *          for capture; with one, interlaced, locked, ready for capture,
 *          50 or 60 Hz as the source is. Its image port gives the field
 *          scaled to the active task's output window (task A 9Ch-9Fh if
 *          80h TEA, else task B CCh-CFh if TEB; the whole 720-pixel field
 *          when neither is set), in the byte order 85h ISWP says. The
 *          scaler takes the whole active field: the input window offsets
 *          (94h-9Bh), the FIR filters and the colour controls are kept
 *          but not applied.
 *
 *          Conexant Bt868/Bt869 video encoder (100123B, Sep 2000):
 *          slave 88h/89h, write-only registers by subaddress; a read
 *          returns one status byte chosen by ESTATUS (C4h bits 7:6),
 *          00 = part ID and version (Table 2-2). SRESET and CHECK_STAT
 *          (BAh bits 7/6) clear themselves; no TV is ever detected.
 *
 *          Philips SAA7110A, SAA7111, SAA7111A and SAA7113 video decoders
 *          (data sheets: SAA7110/SAA7110A product specification 1995 Oct
 *          18; SAA7111A preliminary specification 1996 Nov 07; SAA7113
 *          preliminary specification 1998 Mar 04 -- no SAA7111 sheet was
 *          at hand, it is taken as the SAA7111A's register set):
 *          - SAA7110A, slave 9Ch/9Dh: write-only registers 00h-34h by
 *            subaddress; a read returns one byte, the version (01h) or,
 *            with SSTB (0Dh bit 1), the status byte STTC HLCK FIDT GLIM
 *            - WIPA ALTD CODE. 0Dh resets to 7Dh.
 *          - SAA7111/7111A, slave 48h/49h: 00h-1Fh by subaddress, auto-
 *            increment, readable back; 00h the chip version (7111 0xh,
 *            7111A 1xh), 1Ah-1Ch the line-21 slicer (nothing sliced),
 *            1Fh the status STTC HLCK FIDT GLIMT GLIMB WIPA SLTCA CODE.
 *          - SAA7113, slave 4Ah/4Bh: 00h-62h; 00h answers the "1f7113..."
 *            ID nibble written to it, as the SAA7114 does; 1Fh is INTL
 *            HLVLN FIDT GLIMT GLIMB WIPA COPRO RDCAP, or the SAA7111A's
 *            layout with OLDSB (13h bit 4); 60h-62h the slicer.
 *          Status: horizontally locked when the port's source has a
 *          signal (snow and an empty input have none); vertically too when
 *          AUFD (08h bit 7) detects the field rate or FSEL (bit 6) forces
 *          the source's; the colour standard is detected (CODE) when CSTD
 *          (0Eh 6:4) is 000 (PAL B/G or NTSC M, by field rate), which is
 *          what Beige's sources are. STTC follows VTRC (08h bit 3). The
 *          MODE bits (02h 2:0, 3:0 on the 7113) pick the analog input; a
 *          card may switch its port's source on them. The picture leaves
 *          on the output port when locked and OEYC (11h bit 3) is set; the
 *          SAA7110A has no such enable. The colour, gain and scaling
 *          controls are stored, not applied: the card's port takes the
 *          source's 720-pixel ITU-R 601 lines.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define HAVE_STDARG_H
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/i2c.h>
#include <beige/plat_unused.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv_i2c.h>
#include <beige/vid_vpx3225.h>

/* BEIGE_TV_I2C_LOG=1 (or ENABLE_TV_I2C_LOG at build time) logs the chips'
   I2C accesses. */
#ifdef ENABLE_TV_I2C_LOG
int tv_i2c_do_log = ENABLE_TV_I2C_LOG;
#else
int tv_i2c_do_log = -1;
#endif

static void
tv_i2c_log(const char *fmt, ...)
{
    va_list ap;

    if (tv_i2c_do_log < 0) {
        const char *e = getenv("BEIGE_TV_I2C_LOG");
        tv_i2c_do_log = (e && (*e == '1'));
    }
    if (tv_i2c_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

/* ---- SAA7114 ---- */

typedef struct saa7114_t {
    void   *i2c;
    uint8_t addr;
    uint8_t regs[256];
    uint8_t sub;
    uint8_t sub_pending; /* next write byte is the subaddress */
    uint8_t id_index;

    vinput_t *src; /* Beige: the card's video input, NULL for none */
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
        case 0x1f: /* decoder status */
            if (!dev->src) /* HLVLN (loops unlocked), not ready for capture */
                return 0x40;
            /* INTL, loops locked (HLVLN/HLCK 0), FIDT 60 Hz, RDCAP/CODE */
            return 0x81 | (vinput_is_pal(dev->src) ? 0x00 : 0x20);
        case 0x8f: /* scaler status: PRDON copies DPROG (88h bit 4); FIDSCI/FIDSCO the field */
            return ((dev->regs[0x88] & 0x10) >> 1) |
                   ((dev->src && vinput_field(dev->src)) ? 0x03 : 0x00);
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
    else if ((dev->sub != 0x1f) && (dev->sub != 0x8f) && ((dev->sub < 0x60) || (dev->sub > 0x62)))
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
saa7114_set_source(void *priv, vinput_t *src)
{
    saa7114_t *dev = (saa7114_t *) priv;

    dev->src = src;
}

/* The active task's register set: 90h (A) or C0h (B); 0 for none. */
static uint8_t
saa7114_task(const saa7114_t *dev)
{
    if (dev->regs[0x80] & 0x10)
        return 0x90;
    if (dev->regs[0x80] & 0x20)
        return 0xc0;
    return 0;
}

void
saa7114_output_size(void *priv, int *w, int *h)
{
    const saa7114_t *dev  = (saa7114_t *) priv;
    const uint8_t    task = saa7114_task(dev);

    *w = 0;
    *h = 0;
    if (!dev->src)
        return;
    if (task) {
        *w = dev->regs[task + 0x0c] | ((dev->regs[task + 0x0d] & 0x0f) << 8);
        *h = dev->regs[task + 0x0e] | ((dev->regs[task + 0x0f] & 0x0f) << 8);
    }
    if (!*w || !*h) {
        *w = vinput_width(dev->src);
        *h = vinput_field_lines(dev->src);
    }
    if (*w > 1024)
        *w = 1024;
    if (*h > 1024)
        *h = 1024;
    *w &= ~1;
}

/* Line <line> of the scaled field, <w> pixels: 4:2:2 in the 85h ISWP order
   (00 Cb Y0 Cr Y1, 01 Y0 Cb Y1 Cr, 10 Cr Y1 Cb Y0, 11 Y1 Cr Y0 Cb). */
void
saa7114_output_line(void *priv, int line, int w, int h, uint8_t *dst)
{
    const saa7114_t *dev = (saa7114_t *) priv;
    const int        sw  = vinput_width(dev->src);
    const uint8_t   *src = vinput_line(dev->src, (line * vinput_field_lines(dev->src)) / h);
    const int        swp = dev->regs[0x85] >> 6;

    for (int x = 0; x < w; x += 2) {
        const uint8_t *p  = &src[(((x * sw) / w) & ~1) * 2]; /* Y0 U Y1 V */
        const uint8_t  y0 = p[0];
        const uint8_t  cb = p[1];
        const uint8_t  y1 = p[2];
        const uint8_t  cr = p[3];

        switch (swp) {
            case 0:
                dst[0] = cb, dst[1] = y0, dst[2] = cr, dst[3] = y1;
                break;
            case 1:
                dst[0] = y0, dst[1] = cb, dst[2] = y1, dst[3] = cr;
                break;
            case 2:
                dst[0] = cr, dst[1] = y1, dst[2] = cb, dst[3] = y0;
                break;
            default:
                dst[0] = y1, dst[1] = cr, dst[2] = y0, dst[3] = cb;
                break;
        }
        dst += 4;
    }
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

/* ---- SAA7110A / SAA7111 / SAA7111A / SAA7113 ---- */

typedef struct saa711x_t {
    void   *i2c;
    uint8_t addr;
    int     type;
    uint8_t regs[256];
    uint8_t sub;
    uint8_t sub_pending; /* next write byte is the subaddress */
    uint8_t id_index;    /* SAA7113: the last value written to 00h */
    int     input;       /* the MODE bits last reported */

    vinput_t *src;
    void (*input_cb)(void *p, int input);
    void  *input_priv;

    vpx3225_t *vpx; /* SAA711X_VPX*: the VPX model does the work */
} saa711x_t;

/* SAA7113 00h low nibble by the value written there: "1f7113d0e1...". */
static const uint8_t saa7113_id_nibbles[16] = {
    0x1, 0xf, 0x7, 0x1, 0x1, 0x3, 0xd, 0x0, 0xe, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0
};

static int
saa711x_mode(const saa711x_t *dev)
{
    if (dev->type == SAA711X_7110A) {
        /* The SAA7110A selects its inputs through the multiplexers of 20h-22h and
           06h bit 7 (Y/C). Reported as the modes of the usual register sets
           (Linux's saa7110 driver has the same): 20h D9h/D8h mode 0, BAh/B8h
           mode 2, 7Ch/78h mode 4, and 6 for any Y/C set. */
        if (dev->regs[0x06] & 0x80)
            return 6;
        switch (dev->regs[0x20] >> 6) {
            case 3:
                return 0;
            case 1:
                return 4;
            default:
                return 2;
        }
    }
    return dev->regs[0x02] & ((dev->type == SAA711X_7113) ? 0x0f : 0x07);
}

/* Horizontally locked: a source with a signal on the selected input. */
static int
saa711x_hlock(const saa711x_t *dev)
{
    return dev->src && vinput_has_signal(dev->src);
}

/* The field rate the decoder runs at: detected (AUFD) or forced (FSEL). */
static int
saa711x_60hz(const saa711x_t *dev)
{
    if ((dev->type == SAA711X_7110A) || (dev->regs[0x08] & 0x80))
        return dev->src ? !vinput_is_pal(dev->src) : 0;
    return !!(dev->regs[0x08] & 0x40);
}

/* Both loops locked: horizontally, and at the source's field rate. */
static int
saa711x_locked(const saa711x_t *dev)
{
    return saa711x_hlock(dev) && (saa711x_60hz(dev) == !vinput_is_pal(dev->src));
}

/* CODE: the colour standard chosen is the one received. */
static int
saa711x_code(const saa711x_t *dev)
{
    if (!saa711x_locked(dev))
        return 0;
    if (dev->type == SAA711X_7110A)
        return 1;
    return ((dev->regs[0x0e] >> 4) & 7) == 0;
}

static uint8_t
saa711x_status(const saa711x_t *dev)
{
    const int hl   = saa711x_hlock(dev);
    const int lk   = saa711x_locked(dev);
    const int fidt = saa711x_60hz(dev) ? 0x20 : 0x00;
    const int code = saa711x_code(dev);

    switch (dev->type) {
        case SAA711X_7110A: /* STTC HLCK FIDT GLIM - WIPA ALTD CODE */
            return (hl ? 0x00 : 0x40) | fidt | ((code && vinput_is_pal(dev->src)) ? 0x02 : 0x00) | (code ? 0x01 : 0x00);
        case SAA711X_7113:
            if (!(dev->regs[0x13] & 0x10)) /* INTL HLVLN FIDT GLIMT GLIMB WIPA COPRO RDCAP */
                return (lk ? 0x81 : 0x40) | fidt;
            /* OLDSB: INTL HLCK FIDT GLIMT GLIMB WIPA SLTCA CODE */
            return (lk ? 0x80 : 0x00) | (hl ? 0x00 : 0x40) | fidt | (code ? 0x01 : 0x00);
        default: /* SAA7111/7111A: STTC HLCK FIDT GLIMT GLIMB WIPA SLTCA CODE */
            return ((dev->regs[0x08] & 0x08) ? 0x80 : 0x00) | (hl ? 0x00 : 0x40) | fidt | (code ? 0x01 : 0x00);
    }
}

static uint8_t
saa711x_reg_read(saa711x_t *dev, uint8_t reg)
{
    switch (reg) {
        case 0x00:
            if (dev->type == SAA711X_7113)
                return 0x10 | saa7113_id_nibbles[dev->id_index & 0x0f];
            return (dev->type == SAA711X_7111A) ? 0x10 : 0x00; /* ID07-04; 03-00 reserved */
        case 0x1a: /* line-21 slicer: nothing acquired */
        case 0x1b:
        case 0x1c:
            return (dev->type == SAA711X_7113) ? dev->regs[reg] : 0x00;
        case 0x1f:
            return saa711x_status(dev);
        case 0x60: /* SAA7113 slicer status: nothing sliced */
        case 0x61:
        case 0x62:
            return (dev->type == SAA711X_7113) ? 0x00 : dev->regs[reg];
        default:
            return dev->regs[reg];
    }
}

static void
saa711x_input_changed(saa711x_t *dev)
{
    const int mode = saa711x_mode(dev);

    if (mode != dev->input) {
        dev->input = mode;
        tv_i2c_log("SAA711x: input mode %d\n", mode);
        if (dev->input_cb)
            dev->input_cb(dev->input_priv, mode);
    }
}

static uint8_t
saa711x_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    saa711x_t *dev = (saa711x_t *) priv;

    if (!read)
        dev->sub_pending = 1;
    return 1;
}

static uint8_t
saa711x_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    saa711x_t *dev = (saa711x_t *) priv;
    uint8_t    ret;

    if (dev->type == SAA711X_7110A) {
        /* one byte, chosen by SSTB (0Dh bit 1): the version or the status */
        ret = (dev->regs[0x0d] & 0x02) ? saa711x_status(dev) : 0x01;
        tv_i2c_log("SAA7110A: read = %02X\n", ret);
        return ret;
    }
    ret = saa711x_reg_read(dev, dev->sub);
    tv_i2c_log("SAA711x: read(%02X) = %02X\n", dev->sub, ret);
    dev->sub++;
    return ret;
}

static uint8_t
saa711x_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    saa711x_t *dev = (saa711x_t *) priv;

    if (dev->sub_pending) {
        dev->sub         = data;
        dev->sub_pending = 0;
        return 1;
    }

    tv_i2c_log("SAA711x: write(%02X, %02X)\n", dev->sub, data);
    if ((dev->type == SAA711X_7113) && (dev->sub == 0x00))
        dev->id_index = data;
    else if ((dev->sub != 0x1f) && !((dev->type == SAA711X_7113) && (dev->sub >= 0x60) && (dev->sub <= 0x62)))
        dev->regs[dev->sub] = data;
    if (dev->sub == 0x02)
        saa711x_input_changed(dev);
    dev->sub++;
    return 1;
}

static void
saa711x_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    saa711x_t *dev = (saa711x_t *) priv;

    dev->sub_pending = 0;
}

void
saa711x_reset(void *priv)
{
    saa711x_t *dev = (saa711x_t *) priv;

    if (!dev || dev->vpx)
        return;
    memset(dev->regs, 0, sizeof(dev->regs));
    if (dev->type == SAA711X_7110A)
        dev->regs[0x0d] = 0x7d; /* reset values: 0Dh 7Dh, 0Eh and 31h 00h */
    else
        dev->regs[0x08] = 0x80; /* undefined at power-on: AUFD on, the field rate detected */
    dev->sub         = 0;
    dev->sub_pending = 0;
    dev->id_index    = 0;
    dev->input       = 0;
}

void *
saa711x_init(void *i2c, int type)
{
    saa711x_t *dev;

    if ((type <= SAA711X_NONE) || (type > SAA711X_VPX3225D))
        return NULL;

    dev       = (saa711x_t *) calloc(1, sizeof(saa711x_t));
    dev->i2c  = i2c;
    if ((type == SAA711X_VPX3220A) || (type == SAA711X_VPX3225D)) {
        dev->type = type;
        dev->vpx  = vpx32xx_init(i2c, VPX3225_I2C_ADDR, NULL, (type == SAA711X_VPX3220A) ? VPX_3220A : VPX_3225D);
        return dev;
    }
    if (type == SAA711X_7110A_9E) {
        type      = SAA711X_7110A;
        dev->addr = SAA7110_I2C_ADDR + 1;
    }
    dev->type = type;
    switch (type) {
        case SAA711X_7110A:
            if (!dev->addr)
                dev->addr = SAA7110_I2C_ADDR;
            break;
        case SAA711X_7113:
            dev->addr = SAA7113_I2C_ADDR;
            break;
        default:
            dev->addr = SAA7111_I2C_ADDR;
            break;
    }
    saa711x_reset(dev);
    i2c_sethandler(dev->i2c, dev->addr, 1, saa711x_start, saa711x_read, saa711x_write, saa711x_stop, dev);

    return dev;
}

void *
saa711x_init_config(void *i2c)
{
    return saa711x_init(i2c, device_get_config_int("vin_decoder"));
}

void
saa711x_close(void *priv)
{
    saa711x_t *dev = (saa711x_t *) priv;

    if (!dev)
        return;
    if (dev->vpx)
        vpx3225_close(dev->vpx);
    else
        i2c_removehandler(dev->i2c, dev->addr, 1, saa711x_start, saa711x_read, saa711x_write, saa711x_stop, dev);
    free(dev);
}

void
saa711x_set_source(void *priv, vinput_t *src)
{
    saa711x_t *dev = (saa711x_t *) priv;

    if (!dev)
        return;
    dev->src = src;
    if (dev->vpx)
        vpx3225_set_source(dev->vpx, src);
}

void
saa711x_set_input_handler(void *priv, void (*cb)(void *p, int input), void *p)
{
    saa711x_t *dev = (saa711x_t *) priv;

    if (!dev)
        return;
    dev->input_cb   = cb;
    dev->input_priv = p;
}

int
saa711x_input(void *priv)
{
    const saa711x_t *dev = (saa711x_t *) priv;

    return (dev && !dev->vpx) ? saa711x_mode(dev) : 0;
}

int
saa711x_output_ready(void *priv)
{
    const saa711x_t *dev = (saa711x_t *) priv;

    if (!dev)
        return 1;
    if (dev->vpx)
        return vpx3225_has_signal(dev->vpx) || (dev->src && vinput_is_snow(dev->src) && vpx3225_port_active(dev->vpx));
    if (!saa711x_locked(dev)) {
        /* from 86Box: snow comes out of a decoder that is not locked, at the
           field rate it is set to */
        if (!dev->src || !vinput_is_snow(dev->src))
            return 0;
        if (dev->type == SAA711X_7110A) {
            const int hz60 = (dev->regs[0x0f] & 0x80) ? !vinput_is_pal(dev->src) : !!(dev->regs[0x0f] & 0x40);

            return ((dev->regs[0x0e] & 0x18) == 0x18) && (hz60 == !vinput_is_pal(dev->src)); /* OEHV, OEYC */
        }
        if (saa711x_60hz(dev) != !vinput_is_pal(dev->src))
            return 0;
    }
    if (dev->type == SAA711X_7110A)
        return 1;
    return !!(dev->regs[0x11] & 0x08); /* OEYC */
}

int
saa711x_gpsw(void *priv)
{
    const saa711x_t *dev = (saa711x_t *) priv;

    return (dev && (dev->type == SAA711X_7110A)) ? (dev->regs[0x0e] & 0x01) : 0;
}

int
saa7110_width(void *priv)
{
    const saa711x_t *dev = (saa711x_t *) priv;

    return (dev->src && vinput_is_pal(dev->src)) ? 768 : 640;
}

static uint8_t
saa7110_clip(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : (uint8_t) v);
}

/* From 86Box's SAA7110: the source has the levels the chip gives with the
   reference gain and offset of its usual start-up table (contrast 46h,
   brightness 8Bh, saturation 40h). */
void
saa7110_line(void *priv, const uint8_t *src, uint8_t *dst)
{
    const saa711x_t *dev        = (saa711x_t *) priv;
    const int        width      = saa7110_width(priv);
    const int        srcw       = 720;
    const int        contrast   = (int8_t) dev->regs[0x13];
    const int        brightness = dev->regs[0x19] - 0x8b;
    /* SECAM decoding (0Dh bit 0) of a PAL or NTSC signal has no colour, unless forced on (0Ch bit 7) */
    const int        colour     = !(dev->regs[0x0d] & 0x01) || (dev->regs[0x0c] & 0x80);
    const double     sat        = colour ? ((int8_t) dev->regs[0x12] / 64.0) : 0.0;
    const double     hue        = (width == 640) ? ((int8_t) dev->regs[0x07] * (3.14159265358979323846 / 128.0)) : 0.0;
    const double     sc         = sat * cos(hue);
    const double     ss         = sat * sin(hue);

    for (int x = 0; x < width; x += 2) {
        const int s0 = (x * srcw) / width;
        const int s1 = ((x + 1) * srcw) / width;
        const int c  = s0 & ~1;
        const int u  = src[c * 2 + 1] - 128;
        const int v  = src[c * 2 + 3] - 128;

        dst[x * 2]     = saa7110_clip((src[s0 * 2] - 16) * contrast / 0x46 + 16 + brightness);
        dst[x * 2 + 1] = saa7110_clip((int) lround(u * sc - v * ss) + 128);
        dst[x * 2 + 2] = saa7110_clip((src[s1 * 2] - 16) * contrast / 0x46 + 16 + brightness);
        dst[x * 2 + 3] = saa7110_clip((int) lround(u * ss + v * sc) + 128);
    }
}

int
saa711x_window(void *priv, struct vpx_window_t *w)
{
    const saa711x_t *dev = (saa711x_t *) priv;

    return (dev && dev->vpx) ? vpx3220_window(dev->vpx, w) : 0;
}

int
saa711x_input_svideo(void *priv)
{
    const saa711x_t *dev = (saa711x_t *) priv;
    const int        m   = dev ? saa711x_mode(dev) : 0;

    /* Y/C modes: 4-7 on the SAA7111/7111A, 6-9 on the SAA7113 */
    if (!dev || dev->vpx)
        return 0;
    if (dev->type == SAA711X_7110A)
        return (m >= 6);
    return (dev->type == SAA711X_7113) ? (m >= 6) : (m >= 4);
}

/* ---- Philips TDA8425 stereo audio processor (a stub) ----

   Slave 82h, write-only: a subaddress, then data with auto-increment --
   00h/01h volume left/right, 02h bass, 03h treble, 08h switch functions
   (mute, effects, source). A read address is not acknowledged. Stored; the
   board's sound is not produced. */

typedef struct tda8425_t {
    void   *i2c;
    uint8_t regs[16];
    uint8_t sub;
    uint8_t sub_pending;
} tda8425_t;

static uint8_t
tda8425_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    tda8425_t *dev = (tda8425_t *) priv;

    if (read)
        return 0;
    dev->sub_pending = 1;
    return 1;
}

static uint8_t
tda8425_read(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(void *priv))
{
    return 0xff;
}

static uint8_t
tda8425_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    tda8425_t *dev = (tda8425_t *) priv;

    if (dev->sub_pending) {
        dev->sub         = data;
        dev->sub_pending = 0;
        return 1;
    }
    tv_i2c_log("TDA8425: write(%02X, %02X)\n", dev->sub, data);
    dev->regs[dev->sub & 0x0f] = data;
    dev->sub++;
    return 1;
}

static void
tda8425_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    tda8425_t *dev = (tda8425_t *) priv;

    dev->sub_pending = 0;
}

void *
tda8425_init(void *i2c)
{
    tda8425_t *dev = (tda8425_t *) calloc(1, sizeof(tda8425_t));

    dev->i2c = i2c;
    i2c_sethandler(dev->i2c, TDA8425_I2C_ADDR, 1, tda8425_start, tda8425_read, tda8425_write, tda8425_stop, dev);
    return dev;
}

void
tda8425_close(void *priv)
{
    tda8425_t *dev = (tda8425_t *) priv;

    if (!dev)
        return;
    i2c_removehandler(dev->i2c, TDA8425_I2C_ADDR, 1, tda8425_start, tda8425_read, tda8425_write, tda8425_stop, dev);
    free(dev);
}

/* ---- Philips TEA6320 sound fader control ----

   Slave 80h: a subaddress, then data with auto-increment (wrapping after
   07h). No data sheet on disk; the layout is Linux's tvaudio.c and what
   Oak's OAK6320.DLL writes (it is the only user here):
     00h volume, bits 5:0 -- 12 (-31 dB) to 63 (+20 dB) in 1 dB steps,
         bit 6 zero-crossing (OAK6320 sets bit 7 too)
     01h-04h faders front right/left, rear right/left: 3Fh 0 dB, taken as
         1 dB a step down, under 30h (-15 dB) muted
     05h bass, 06h treble (stored)
     07h switch: bit 7 general mute, bits 2:0 the input (7 A, 6 B, 5 C, 4 D;
         Philips' part has four stereo inputs and a mono one, taken as
         0-3; OAK6320 only writes 4-7, its default 87h = A muted)
   It powers up muted. Read: one status byte, 00h. */

typedef struct tea6320_t {
    void   *i2c;
    uint8_t regs[8];
    uint8_t sub;
    uint8_t sub_pending;
} tea6320_t;

static uint8_t
tea6320_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    tea6320_t *dev = (tea6320_t *) priv;

    dev->sub_pending = !read;
    return 1;
}

static uint8_t
tea6320_read(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(void *priv))
{
    return 0x00;
}

static uint8_t
tea6320_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    tea6320_t *dev = (tea6320_t *) priv;

    if (dev->sub_pending) {
        dev->sub         = data & 0x07;
        dev->sub_pending = 0;
        return 1;
    }
    tv_i2c_log("TEA6320: write(%02X, %02X)\n", dev->sub, data);
    if ((dev->sub == 0) || (dev->sub == 7))
        pclog("TEA6320: %s %02X\n", dev->sub ? "switch" : "volume", data);
    dev->regs[dev->sub] = data;
    dev->sub            = (dev->sub + 1) & 0x07;
    return 1;
}

static void
tea6320_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    tea6320_t *dev = (tea6320_t *) priv;

    dev->sub_pending = 0;
}

static double
tea6320_fader(uint8_t v)
{
    v &= 0x3f;
    if (v < 0x30)
        return 0.0;
    return pow(10.0, (double) ((int) v - 0x3f) / 20.0);
}

double
tea6320_output(void *priv, int *input, double *right)
{
    const tea6320_t *dev = (const tea6320_t *) priv;
    int              v;
    double           g;

    *input = -1;
    *right = 0.0;
    if (!dev || (dev->regs[7] & 0x80))
        return 0.0;
    /* 0 = A .. 3 = D, 4 the mono input */
    *input = (dev->regs[7] & 0x04) ? (7 - (dev->regs[7] & 0x07)) : 4;
    v      = dev->regs[0] & 0x3f;
    if (v < 12)
        v = 12;
    g      = pow(10.0, (double) (v - 43) / 20.0);
    /* the front faders; the rear outputs are not the board's audio-out */
    *right = g * tea6320_fader(dev->regs[1]);
    return g * tea6320_fader(dev->regs[2]);
}

void *
tea6320_init(void *i2c)
{
    tea6320_t *dev = (tea6320_t *) calloc(1, sizeof(tea6320_t));

    dev->i2c     = i2c;
    dev->regs[0] = 43; /* 0 dB */
    dev->regs[1] = dev->regs[2] = dev->regs[3] = dev->regs[4] = 0x3f;
    dev->regs[7] = 0x80; /* muted */
    i2c_sethandler(dev->i2c, TEA6320_I2C_ADDR, 1, tea6320_start, tea6320_read, tea6320_write, tea6320_stop, dev);
    return dev;
}

void
tea6320_close(void *priv)
{
    tea6320_t *dev = (tea6320_t *) priv;

    if (!dev)
        return;
    i2c_removehandler(dev->i2c, TEA6320_I2C_ADDR, 1, tea6320_start, tea6320_read, tea6320_write, tea6320_stop, dev);
    free(dev);
}

/* ---- Cirrus Logic CL-PX0002 TV board controller (a stub) ----

   The TVTap boards' (Prolink PixelView ComboTV) controller on the video I2C
   bus at 8Eh, known only from Cirrus's PX0002.DLL: a subaddress byte, then
   data (writes) or a repeated start and data (reads). Register 3 is the
   board ID PX2GetBoardType decodes (bits 7:6 = 00: type 0Eh; 7:6,3:2 =
   11/10,11: 4; 01,11: 8; 11,01: 0Ch). Other registers (interrupt, audio
   source, mute, clock phase, the 4072's reset) are stored and read back. */
typedef struct px0002_t {
    void   *i2c;
    uint8_t regs[256];
    uint8_t sub;
    uint8_t sub_pending;
} px0002_t;

static uint8_t
px0002_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    px0002_t *dev = (px0002_t *) priv;

    if (!read)
        dev->sub_pending = 1;
    return 1;
}

static uint8_t
px0002_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    px0002_t *dev = (px0002_t *) priv;
    uint8_t   ret = dev->regs[dev->sub];

    tv_i2c_log("CL-PX0002: read(%02X) = %02X\n", dev->sub, ret);
    dev->sub++;
    return ret;
}

static uint8_t
px0002_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    px0002_t *dev = (px0002_t *) priv;

    if (dev->sub_pending) {
        dev->sub         = data;
        dev->sub_pending = 0;
        return 1;
    }
    tv_i2c_log("CL-PX0002: write(%02X, %02X)\n", dev->sub, data);
    if (dev->sub != 3) /* the board ID is read-only */
        dev->regs[dev->sub] = data;
    dev->sub++;
    return 1;
}

static void
px0002_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    px0002_t *dev = (px0002_t *) priv;

    dev->sub_pending = 0;
}

void *
px0002_init(void *i2c, uint8_t board_id)
{
    px0002_t *dev = (px0002_t *) calloc(1, sizeof(px0002_t));

    dev->i2c      = i2c;
    dev->regs[3]  = board_id;
    i2c_sethandler(dev->i2c, PX0002_I2C_ADDR, 1, px0002_start, px0002_read, px0002_write, px0002_stop, dev);
    return dev;
}

void
px0002_close(void *priv)
{
    px0002_t *dev = (px0002_t *) priv;

    if (!dev)
        return;
    i2c_removehandler(dev->i2c, PX0002_I2C_ADDR, 1, px0002_start, px0002_read, px0002_write, px0002_stop, dev);
    free(dev);
}

/* ---- Philips PCF8574 8-bit I/O expander ----

   No registers: a write sets the eight quasi-bidirectional port pins, a
   read returns them (pins written high are inputs pulled high; nothing is
   wired to them here, so a read gives the last value written, FFh after
   power-on). The TVTap boards keep one at 4Eh (8-bit address) for their
   audio switching (Cirrus's PH8574.DRV), and TVTDRV.DRV takes an ACK there
   for part of the board. */
typedef struct pcf8574_t {
    void   *i2c;
    uint8_t addr;
    uint8_t port;
} pcf8574_t;

static uint8_t
pcf8574_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), UNUSED(void *priv))
{
    return 1;
}

static uint8_t
pcf8574_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    const pcf8574_t *dev = (pcf8574_t *) priv;

    tv_i2c_log("PCF8574: read = %02X\n", dev->port);
    return dev->port;
}

static uint8_t
pcf8574_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    pcf8574_t *dev = (pcf8574_t *) priv;

    tv_i2c_log("PCF8574: write %02X\n", data);
    dev->port = data;
    return 1;
}

void *
pcf8574_init(void *i2c, uint8_t addr)
{
    pcf8574_t *dev = (pcf8574_t *) calloc(1, sizeof(pcf8574_t));

    dev->i2c  = i2c;
    dev->addr = addr;
    dev->port = 0xff;
    i2c_sethandler(dev->i2c, dev->addr, 1, pcf8574_start, pcf8574_read, pcf8574_write, NULL, dev);
    return dev;
}

void
pcf8574_close(void *priv)
{
    pcf8574_t *dev = (pcf8574_t *) priv;

    if (!dev)
        return;
    i2c_removehandler(dev->i2c, dev->addr, 1, pcf8574_start, pcf8574_read, pcf8574_write, NULL, dev);
    free(dev);
}
