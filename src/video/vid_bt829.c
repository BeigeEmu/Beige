/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Brooktree (Rockwell, Conexant) Bt829 / Bt829A / Bt829B
 *          "VideoStream II" video decoder, as ATI's All-in-Wonder boards
 *          carry it: an I2C slave at 88h/8Ah (I2CCS low/high) whose
 *          registers (Bt829A/827A and Bt829B data sheets, register map
 *          table 13) set the input, the standard, cropping, scaling and the
 *          picture adjustments; the decoded field leaves on its video port
 *          as 4:2:2 YCrCb, where the board's capture unit takes it.
 *
 *          Subaddresses 00h-1Eh, 1Fh (SRESET: any write resets) and 3Fh
 *          (P_IO). A write's first byte after the address is the
 *          subaddress, the following bytes go to successive registers; a
 *          read returns registers from the last subaddress on.
 *
 *          The picture geometry is the Bt848's (the same decoder core:
 *          register n here is the Bt848's byte register n x 4 for 00h-14h),
 *          so the mapping from HDELAY/HSCALE and VDELAY/VSCALE onto the
 *          720-pixel source mirrors vid_bt848.c. Unlike the Bt848, one set
 *          of geometry registers serves both fields.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/i2c.h>
#include <beige/plat_unused.h>
#include <beige/vid_vinput.h>
#include <beige/vid_bt829.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

#define BT829_STATUS    0x00
#define BT829_IFORM     0x01
#define BT829_TDEC      0x02
#define BT829_CROP      0x03
#define BT829_VDELAY_LO 0x04
#define BT829_VACTIVE_LO 0x05
#define BT829_HDELAY_LO 0x06
#define BT829_HACTIVE_LO 0x07
#define BT829_HSCALE_HI 0x08
#define BT829_HSCALE_LO 0x09
#define BT829_BRIGHT    0x0a
#define BT829_CONTROL   0x0b
#define BT829_CONTRAST_LO 0x0c
#define BT829_SAT_U_LO  0x0d
#define BT829_SAT_V_LO  0x0e
#define BT829_HUE       0x0f
#define BT829_OFORM     0x12
#define BT829_VSCALE_HI 0x13
#define BT829_VSCALE_LO 0x14
#define BT829_IDCODE    0x17
#define BT829_ADC       0x1a
#define BT829_SRESET    0x1f
#define BT829_P_IO      0x3f

struct bt829_t {
    void   *i2c;
    uint8_t addr;
    int     variant;

    uint8_t regs[0x40];
    uint8_t sub;      /* the subaddress pointer */
    int     pos;      /* byte of the current write: 0 the subaddress */
    uint8_t pio_in;   /* what the board drives onto VD[7:4] */

    int present;
    int pal_in;       /* the source's standard */
    int odd;

    int dec_acc;
    int dec_drop;
};

/* BEIGE_TV_LOG=1 logs the decoder's register writes. */
static void
bt829_log(const char *fmt, ...)
{
    static int on = -1;
    va_list    ap;

    if (on < 0)
        on = getenv("BEIGE_TV_LOG") != NULL;
    if (on) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static const uint8_t bt829_defaults[0x20] = {
    /* 00 */ 0x00, 0x58, 0x00, 0x12, 0x16, 0xe0, 0x78, 0x80,
    /* 08 */ 0x02, 0xac, 0x00, 0x20, 0xd8, 0xfe, 0xb4, 0x00,
    /* 10 */ 0x00, 0xcf, 0x06, 0x60, 0x00, 0x01, 0x00, 0x00,
    /* 18 */ 0x68, 0x5d, 0x82, 0x00, 0x00, 0x00, 0x7f, 0x00
};

/* PART_ID 1110b for all three; the revision nibble is not documented per
   part (the data sheets say "current revision"): these are guesses. */
static const uint8_t bt829_idcode[BT829_COUNT] = {
    [BT829_BT829]  = 0xe0,
    [BT829_BT829A] = 0xe2,
    [BT829_BT829B] = 0xe3
};

void
bt829_reset(bt829_t *dev)
{
    memset(dev->regs, 0, sizeof(dev->regs));
    memcpy(dev->regs, bt829_defaults, sizeof(bt829_defaults));
    dev->regs[BT829_IDCODE] = bt829_idcode[dev->variant];
    dev->sub      = 0;
    dev->pos      = 0;
    dev->dec_acc  = 0;
    dev->dec_drop = 0;
}

int
bt829_is_pal(const bt829_t *dev)
{
    const int fmt = dev->regs[BT829_IFORM] & 0x07;

    if (fmt == 0)
        return dev->pal_in;

    return (fmt == 3) || (fmt == 5) || (fmt == 6) || (fmt == 7);
}

static uint8_t
bt829_status(const bt829_t *dev)
{
    const int xtsel = (dev->regs[BT829_IFORM] >> 3) & 3;
    uint8_t   s     = dev->regs[BT829_STATUS] & 0x03; /* LOF, COF: latched */

    if (dev->present)
        s |= 0xc0; /* PRES, HLOC */
    if (!dev->odd)
        s |= 0x20; /* FIELD: 0 odd, 1 even */
    if (dev->present ? dev->pal_in : bt829_is_pal(dev))
        s |= 0x10; /* NUML: 625 lines */
    if ((xtsel == 2) || ((xtsel == 3) && bt829_is_pal(dev)))
        s |= 0x08; /* CSEL: XT1 */
    return s;
}

static uint8_t
bt829_reg_read(bt829_t *dev, uint8_t r)
{
    switch (r) {
        case BT829_STATUS:
            return bt829_status(dev);
        case BT829_P_IO:
            /* IN[3:0] from VD[7:4] (8-bit mode), OUT[3:0] as written */
            return (dev->pio_in << 4) | (dev->regs[BT829_P_IO] & 0x0f);
        case BT829_SRESET:
            return 0x00;
        default:
            return (r < 0x20) ? dev->regs[r] : 0xff;
    }
}

static void
bt829_reg_write(bt829_t *dev, uint8_t r, uint8_t v)
{
    bt829_log("Bt829: [%02X] = %02X\n", r, v);
    switch (r) {
        case BT829_STATUS:
            /* writing clears LOF/COF; the rest is read-only */
            dev->regs[BT829_STATUS] = 0x00;
            break;
        case BT829_IDCODE:
            break;
        case BT829_SRESET:
            bt829_reset(dev);
            break;
        case BT829_P_IO:
            dev->regs[BT829_P_IO] = v & 0x0f;
            break;
        default:
            if (r < 0x1f)
                dev->regs[r] = v;
            break;
    }
}

static uint8_t
bt829_i2c_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    bt829_t *dev = (bt829_t *) priv;

    if (!read)
        dev->pos = 0;
    return 1;
}

static uint8_t
bt829_i2c_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    bt829_t *dev = (bt829_t *) priv;
    uint8_t  v   = bt829_reg_read(dev, dev->sub);

    dev->sub = (dev->sub + 1) & 0x3f;
    return v;
}

static uint8_t
bt829_i2c_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    bt829_t *dev = (bt829_t *) priv;

    if (dev->pos++ == 0) {
        dev->sub = data & 0x3f;
        return 1;
    }
    bt829_reg_write(dev, dev->sub, data);
    dev->sub = (dev->sub + 1) & 0x3f;
    return 1;
}

static void
bt829_i2c_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    bt829_t *dev = (bt829_t *) priv;

    dev->pos = 0;
}

bt829_t *
bt829_init(void *i2c, uint8_t addr, int variant)
{
    bt829_t *dev = calloc(1, sizeof(bt829_t));

    dev->i2c     = i2c;
    dev->addr    = addr;
    dev->variant = (variant >= 0 && variant < BT829_COUNT) ? variant : BT829_BT829;
    bt829_reset(dev);
    if (i2c)
        i2c_sethandler(i2c, addr, 1, bt829_i2c_start, bt829_i2c_read, bt829_i2c_write, bt829_i2c_stop, dev);
    return dev;
}

void
bt829_close(bt829_t *dev)
{
    if (!dev)
        return;
    if (dev->i2c)
        i2c_removehandler(dev->i2c, dev->addr, 1, bt829_i2c_start, bt829_i2c_read, bt829_i2c_write, bt829_i2c_stop, dev);
    free(dev);
}

int
bt829_mux(const bt829_t *dev)
{
    /* MUXSEL: 00 MUX3, 01 MUX2, 10 MUX0, 11 MUX1 */
    static const int map[4] = { 3, 2, 0, 1 };

    return map[(dev->regs[BT829_IFORM] >> 5) & 3];
}

int
bt829_svideo(const bt829_t *dev)
{
    return !!(dev->regs[BT829_CONTROL] & 0x40);
}

uint8_t
bt829_pio_out(const bt829_t *dev)
{
    return dev->regs[BT829_P_IO] & 0x0f;
}

void
bt829_set_pio_in(bt829_t *dev, uint8_t in)
{
    dev->pio_in = in & 0x0f;
}

uint8_t
bt829_reg(const bt829_t *dev, int reg)
{
    return ((reg >= 0) && (reg < 0x40)) ? dev->regs[reg] : 0xff;
}

void
bt829_set_signal(bt829_t *dev, int present, int pal, int odd)
{
    dev->present = present;
    dev->pal_in  = pal;
    dev->odd     = odd;
}

/* Decimation (TDEC): is this field dropped? */
static int
bt829_decimate(bt829_t *dev, int odd)
{
    const uint8_t tdec = dev->regs[BT829_TDEC];
    const int     rat  = tdec & 0x3f;
    const int     base = bt829_is_pal(dev) ? 50 : 60;

    if (!rat)
        return 0;

    if (tdec & 0x80) {
        dev->dec_acc += rat;
        if (dev->dec_acc >= base) {
            dev->dec_acc -= base;
            return 1;
        }
        return 0;
    }

    if (odd) {
        dev->dec_acc += rat;
        dev->dec_drop = 0;
        if (dev->dec_acc >= base) {
            dev->dec_acc -= base;
            dev->dec_drop = 1;
        }
    }
    return dev->dec_drop;
}

static inline int
bt829_clamp(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

int
bt829_field(bt829_t *dev, vinput_t *vin, int odd, int uyvy,
            uint8_t *buf, int pitch, int max_w, int max_h, int *w, int *h)
{
    const uint8_t *r    = dev->regs;
    const int      pal  = bt829_is_pal(dev);
    const int      crop = r[BT829_CROP];
    const int      ctl  = r[BT829_CONTROL];
    const int      hd_nom = pal ? 186 : 135;
    const int      ha_nom = pal ? 922 : 754;
    const int      vd_nom = 0x16; /* the data sheet's default for both standards */
    int            hactive = r[BT829_HACTIVE_LO] | ((crop & 0x03) << 8);
    const int      hdelay  = r[BT829_HDELAY_LO] | ((crop & 0x0c) << 6);
    const int      vactive = r[BT829_VACTIVE_LO] | ((crop & 0x30) << 4);
    const int      vdelay  = r[BT829_VDELAY_LO] | ((crop & 0xc0) << 2);
    const int      hscale  = (r[BT829_HSCALE_HI] << 8) | r[BT829_HSCALE_LO];
    const int      vscale  = ((r[BT829_VSCALE_HI] & 0x1f) << 8) | r[BT829_VSCALE_LO];
    const int      contrast = r[BT829_CONTRAST_LO] | ((ctl & 0x04) << 6);
    const int      sat_u    = r[BT829_SAT_U_LO] | ((ctl & 0x02) << 7);
    const int      sat_v    = r[BT829_SAT_V_LO] | ((ctl & 0x01) << 8);
    const int      bright   = (int8_t) r[BT829_BRIGHT];
    const int      full     = !!(r[BT829_OFORM] & 0x80);
    const int      core     = (r[BT829_OFORM] & 0x60) ? (4 << ((r[BT829_OFORM] >> 5) & 3)) : 0;
    const double   hue      = -((int8_t) r[BT829_HUE]) * (90.0 / 128.0) * (M_PI / 180.0);
    const int      hue_cos  = (int) (cos(hue) * 16384.0);
    const int      hue_sin  = (int) (sin(hue) * 16384.0);
    const int      signal   = dev->present && vin;
    static int     xmap[1024];
    int            sr;
    int            n_in;
    int            n_out;
    int            src_lines;

    *w = *h = 0;
    if (bt829_decimate(dev, odd))
        return 0;
    if (!hactive)
        return 0;
    if (hactive > max_w)
        hactive = max_w;

    for (int k = 0; k < hactive; k++) {
        const int64_t clk = ((int64_t) (hdelay + k) * (4096 + hscale)) / 4096;
        const int     x   = (int) (((clk - hd_nom) * 720) / ha_nom);

        xmap[k] = ((x < 0) || (x >= 720)) ? -1 : x;
    }

    sr        = (0x2000 - vscale) & 0x1fff;
    n_in      = vactive >> 1;
    n_out     = (n_in * 512 + (512 + sr) - 1) / (512 + sr);
    src_lines = vin ? vinput_field_lines(vin) : (pal ? 288 : 240);
    if (n_out > max_h)
        n_out = max_h;

    for (int j = 0; j < n_out; j++) {
        const int      sl  = ((vdelay - vd_nom) >> 1) + (j * (512 + sr)) / 512;
        const uint8_t *src = NULL;
        uint8_t       *o   = buf + (size_t) j * pitch;

        if (signal && (sl >= 0) && (sl < src_lines))
            src = vinput_line(vin, sl);

        for (int k = 0; k < hactive; k++) {
            const int x = xmap[k];
            int       y  = 16;
            int       u  = 128;
            int       v  = 128;
            int       yl;
            int       a;
            int       b;
            int       cb;
            int       cr;
            uint8_t   oy;
            uint8_t   oc;

            if (src && (x >= 0)) {
                y = src[x * 2];
                u = src[(x & ~1) * 2 + 1];
                v = src[(x & ~1) * 2 + 3];
            }
            yl = ((y - 16) * contrast) / 216 + bright;
            if ((core > 0) && (yl < core))
                yl = 0;
            a  = ((u - 128) * sat_u) / 254;
            b  = ((v - 128) * sat_v) / 180;
            cb = (a * hue_cos - b * hue_sin) >> 14;
            cr = (a * hue_sin + b * hue_cos) >> 14;
            if (ctl & 0x10) { /* CBSENSE */
                const int t = cb;
                cb          = cr;
                cr          = t;
            }
            oy = full ? bt829_clamp((yl * 255) / 219, 0, 255) : bt829_clamp(yl + 16, 16, 253);
            oc = bt829_clamp(((k & 1) ? cr : cb) + 128, 2, 253);
            if (uyvy) {
                o[k * 2]     = oc;
                o[k * 2 + 1] = oy;
            } else {
                o[k * 2]     = oy;
                o[k * 2 + 1] = oc;
            }
        }
    }

    *w = hactive;
    *h = n_out;
    return 1;
}
