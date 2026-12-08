/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Hauppauge WinTV-Celebrity: an ISA TV card that keys its video
 *          window into the VGA picture coming in on its loop cable.
 *
 *          AuraVision VxP500 video windowing controller (no data book: the
 *          register set is recovered from Hauppauge's PCVID32.DLL, see
 *          Reports\WinTV-Celebrity emulation 2026-12-08.md), a frame buffer
 *          of dual-ported VRAM, a Brooktree Bt812 decoder on its parallel
 *          MPU port, a Philips tuner, a TEA6300 sound processor and a
 *          TDA8444 DAC giving the colour key's comparator thresholds, the
 *          last three on the VxP500's I2C pins.
 *
 *          I/O at base (default 51Ch):
 *            base-6  Bt812 control register data (auto-increment)
 *            base-5  Bt812 address register
 *            base-2  board latch 0 / board ID (7:6 crystal: 00 NTSC, 01 PAL)
 *            base-1  board latch 1
 *            base+0  VxP500 index
 *            base+1  VxP500 data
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
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/i2c.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/plat_unused.h>
#include <beige/video.h>
#include <beige/vid_vinput.h>
#include <beige/vid_capture.h>
#include <beige/vid_tv.h>
#include <beige/sound.h>

#define CEL_VRAM_PIX (2048 * 1024) /* pixel slots, more than any layout needs */

#define CEL_AOUT_NONE 0
#define CEL_AOUT_CD   1
#define CEL_AOUT_HOST 2

/* PCVID32's tables, by pixel format (VxP 18h bits 2:0) and memory
   organisation (73h bits 1:0): pixels per 24-bit VRAM unit, and the frame
   buffer's width and height in pixels. */
static const uint8_t  cel_ppu[8]       = { 2, 3, 4, 2, 3, 2, 2, 2 };
static const uint16_t cel_fb_w[5][4]   = { { 1024, 512, 512, 512 },
                                           { 1536, 768, 768, 384 },
                                           { 2048, 1024, 1024, 512 },
                                           { 1024, 512, 512, 512 },
                                           { 1536, 768, 768, 384 } };
static const uint16_t cel_fb_h[5][4]   = { { 512, 512, 1024, 512 },
                                           { 512, 512, 1024, 512 },
                                           { 512, 512, 1024, 512 },
                                           { 512, 512, 1024, 512 },
                                           { 512, 512, 1024, 256 } };

typedef struct celeb_t {
    uint16_t base;
    int      pal;

    /* VxP500 */
    uint8_t idx;
    uint8_t vxp[256];

    /* Bt812 */
    uint8_t bt_addr;
    uint8_t bt[256];

    uint8_t latch[2];

    /* the VxP500's I2C pins and what hangs on them */
    void      *i2c_gpio;
    tvtuner_t *tuner;
    uint8_t    tea[8]; /* TEA6300 at 80h */
    int        tea_pos;
    uint8_t    tea_sub;
    uint8_t    dac[8]; /* TDA8444 at 48h: the colour key's thresholds */
    int        dac_pos;
    uint8_t    dac_sub;

    /* the host's frame buffer window */
    mem_mapping_t aper;
    uint32_t      aper_addr;

    /* VRAM: one Y, U, V triple per pixel slot */
    uint8_t *vram;

    /* host transfers through the window (80h-8Bh read, 38h strobe write) */
    int      xf_mode; /* 0 none, 1 read, 2 write */
    uint32_t xf_base; /* first pixel slot */
    int      xf_w, xf_h, xf_x, xf_y, xf_pitch;
    int      xf_fmt;
    uint16_t xf_word;
    int      xf_half;

    /* video */
    vinput_t      *vin;
    vinput_src_t  *snow;
    tv_chanlist_t *chans;
    tv_chan_t     *tuned;
    int            plan;
    int            signal;
    int            field;
    pc_timer_t     field_timer;
    uint8_t       *frame; /* YUYV, 720 x 576, both fields woven */

    /* overlay */
    uint32_t *saved;
    int       saved_len;
    int       saved_x, saved_y, saved_w, saved_h, saved_on;
    int       skew_x, skew_y; /* screen = VxP window coordinate - skew */
    int       xscale;         /* VGA pixels per VxP clock; 0: by the mode */
    int       key_on;         /* key the window (else the whole window is video) */

    /* audio out */
    int           aout;
    void         *snd;
    vinput_src_t *asrc;
    uint64_t      a_pos;
    double        a_frac;
    int16_t       a_last[2];
    int16_t      *a_buf;
    int           a_buf_len;
} celeb_t;

static int
cel_log_on(void)
{
    static int on = -1;

    if (on < 0) {
        const char *e = getenv("BEIGE_TV_LOG");

        on = e ? atoi(e) : 0;
    }
    return on;
}

static void
cel_log(const char *fmt, ...)
{
    va_list ap;

    if (cel_log_on()) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static double
cel_now_us(void)
{
    /* TIMER_USEC is CPU clocks per microsecond << 32 */
    return (double) tsc * 4294967296.0 / (double) TIMER_USEC;
}

/* --- Geometry ------------------------------------------------------------ */

static int
cel_fmt(const celeb_t *dev)
{
    int f = dev->vxp[0x18] & 7;
    return (f > 4) ? 4 : f;
}

static int
cel_fbw(const celeb_t *dev)
{
    return cel_fb_w[cel_fmt(dev)][dev->vxp[0x73] & 3];
}

static uint32_t
cel_reg24(const celeb_t *dev, int r)
{
    return dev->vxp[r] | (dev->vxp[r + 1] << 8) | ((dev->vxp[r + 2] & 3) << 16);
}

static int
cel_reg16(const celeb_t *dev, int r)
{
    return dev->vxp[r] | (dev->vxp[r + 1] << 8);
}

/* the scaler's output for an input of n: 10-bit factor in 1/1024ths, 0 = 1:1 */
static int
cel_scaled(int n, int s)
{
    if (!s || (n < 2))
        return n;
    return (s * (n - 1)) / 1024 + 1;
}

/* the acquisition window (40h-4Dh) in input pixels/frame lines */
static void
cel_acq(const celeb_t *dev, int *w, int *h)
{
    const int x0 = cel_reg16(dev, 0x40) & 0x3ff;
    const int x1 = cel_reg16(dev, 0x44) & 0x3ff;
    const int y0 = cel_reg16(dev, 0x48) & 0x3fe;
    const int y1 = cel_reg16(dev, 0x4c) & 0x3fe;

    *w = (x1 > x0) ? (x1 - x0 + 1) : (dev->pal ? 768 : 640);
    *h = (y1 > y0) ? (y1 - y0 + 1) : (dev->pal ? 576 : 480);
}

static void
cel_capture_size(const celeb_t *dev, int *w, int *h)
{
    int aw;
    int ah;

    cel_acq(dev, &aw, &ah);
    *w = cel_scaled(aw, (dev->vxp[0x55] << 2) | (dev->vxp[0x54] >> 6));
    *h = cel_scaled(ah, (dev->vxp[0x5d] << 2) | (dev->vxp[0x5c] >> 6));
}

/* --- Frame buffer --------------------------------------------------------- */

static inline uint8_t *
cel_px(celeb_t *dev, uint32_t slot)
{
    return &dev->vram[(slot % CEL_VRAM_PIX) * 3];
}

static int
cel_clamp(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

/* VxP C8h-CAh: brightness (signed), contrast, saturation (08h = 1.0: the
   driver's default; it blanks the picture while tuning with C8h = 80h,
   C9h = 00h) */
static void
cel_adjust(const celeb_t *dev, int *y, int *u, int *v)
{
    const int b = (int8_t) dev->vxp[0xc8];
    const int c = dev->vxp[0xc9];
    const int s = dev->vxp[0xca];

    *y = cel_clamp(((*y - 16) * c) / 8 + 16 + b);
    *u = cel_clamp(((*u - 128) * s) / 8 + 128);
    *v = cel_clamp(((*v - 128) * s) / 8 + 128);
}

/* Each field: the decoder's picture, cropped and scaled as 40h-5Dh say,
   into VRAM at the capture address (70h-72h), unless acquisition is
   frozen (39h bit 3) or the host is the source. */
static void
cel_capture(celeb_t *dev)
{
    const int pal   = dev->pal;
    const int srcw  = 720;
    const int srch  = pal ? 576 : 480;
    int       w, h;
    uint32_t  base;
    int       pitch;

    if ((dev->vxp[0x39] & 0x08) || (dev->xf_mode == 2) || !dev->vin)
        return;
    cel_capture_size(dev, &w, &h);
    if ((w <= 0) || (h <= 0) || (w > 2048) || (h > 1024))
        return;
    pitch = cel_fbw(dev);
    if (w > pitch)
        w = pitch;
    if (h > cel_fb_h[cel_fmt(dev)][dev->vxp[0x73] & 3])
        h = cel_fb_h[cel_fmt(dev)][dev->vxp[0x73] & 3];
    base = cel_reg24(dev, 0x70) * cel_ppu[cel_fmt(dev)];

    for (int y = 0; y < h; y++) {
        const int      sy  = (y * srch) / h;
        const uint8_t *src = &dev->frame[sy * srcw * 2];
        uint32_t       row = base + (uint32_t) y * pitch;

        for (int x = 0; x < w; x++) {
            const int      sx = (x * srcw) / w;
            const uint8_t *p  = &src[(sx & ~1) * 2];
            int            yy = src[sx * 2];
            int            u  = p[1];
            int            v  = p[3];
            uint8_t       *d  = cel_px(dev, row + x);

            cel_adjust(dev, &yy, &u, &v);
            d[0] = yy;
            d[1] = u;
            d[2] = v;
        }
    }
}

/* --- Host transfers ------------------------------------------------------ */

/* 80h C0h: the rectangle 81h-87h streams out of the window, a word a pixel:
   formats 0-2 Y in the low byte and two bits each of U and V in bits 11:8
   (four pixels make a U/V pair), formats 3-4 Y and U or V (4:2:2). */
static void
cel_xf_setup(celeb_t *dev, int mode)
{
    const int fmt = cel_fmt(dev);
    const int ppu = cel_ppu[fmt];

    dev->xf_fmt   = fmt;
    dev->xf_pitch = cel_fbw(dev);
    dev->xf_x     = 0;
    dev->xf_y     = 0;
    dev->xf_half  = 0;
    dev->xf_mode  = mode;
    if (mode == 1) {
        dev->xf_base = cel_reg24(dev, 0x81) * ppu;
        dev->xf_w    = ((dev->vxp[0x84] | (dev->vxp[0x85] << 8)) + 1) * ppu;
        dev->xf_h    = (dev->vxp[0x86] | (dev->vxp[0x87] << 8)) + 1;
    } else {
        int aw, ah;

        cel_acq(dev, &aw, &ah);
        dev->xf_base = cel_reg24(dev, 0x70) * ppu;
        dev->xf_w    = aw;
        dev->xf_h    = ah;
    }
    cel_log("WinTV-Celebrity: host %s, slot %06X, %ix%i, format %i\n", (mode == 1) ? "read" : "write",
            dev->xf_base, dev->xf_w, dev->xf_h, fmt);
}

static uint8_t *
cel_xf_pixel(celeb_t *dev, int dx)
{
    return cel_px(dev, dev->xf_base + (uint32_t) dev->xf_y * dev->xf_pitch + dev->xf_x + dx);
}

static void
cel_xf_advance(celeb_t *dev)
{
    if (++dev->xf_x >= dev->xf_w) {
        dev->xf_x = 0;
        if (++dev->xf_y >= dev->xf_h)
            dev->xf_y = 0;
    }
}

static int
cel_uv_signed(const celeb_t *dev)
{
    /* bit 0 set: U/V two's complement; clear (the default): offset binary,
       which PCVID32 turns signed itself (10007979h, 10004417h) */
    return dev->vxp[0x96] & 0x01;
}

static uint16_t
cel_xf_read(celeb_t *dev)
{
    const uint8_t *p = cel_xf_pixel(dev, 0);
    const int      fl = cel_uv_signed(dev) ? 0x80 : 0x00;
    uint16_t       w;

    if (dev->xf_fmt <= 2) {
        /* the group of four this pixel is in */
        const int      g  = dev->xf_x & 3;
        const uint8_t *g0 = cel_xf_pixel(dev, -g);
        int            u  = 0;
        int            v  = 0;

        for (int i = 0; i < 4; i++) {
            u += g0[i * 3 + 1];
            v += g0[i * 3 + 2];
        }
        u = (u / 4) ^ fl;
        v = (v / 4) ^ fl;
        w = p[0] | ((((u >> (6 - 2 * g)) & 3) << 10) | (((v >> (6 - 2 * g)) & 3) << 8));
    } else
        w = p[0] | ((((dev->xf_x & 1) ? p[2] : p[1]) ^ fl) << 8);
    cel_xf_advance(dev);
    return w;
}

static void
cel_xf_write(celeb_t *dev, uint16_t w)
{
    uint8_t  *p  = cel_xf_pixel(dev, 0);
    const int fl = cel_uv_signed(dev) ? 0x80 : 0x00;

    p[0] = w & 0xff;
    if (dev->xf_fmt > 2) {
        const int c = ((w >> 8) ^ fl) & 0xff;

        if (dev->xf_x & 1) {
            p[2]     = c;
            p[-3 + 2] = c;
        } else {
            p[1] = c;
            p[4] = c;
        }
    }
    cel_xf_advance(dev);
}

static uint16_t
cel_aper_readw(UNUSED(uint32_t addr), void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    return (dev->xf_mode == 1) ? cel_xf_read(dev) : 0xffff;
}

static uint8_t
cel_aper_readb(uint32_t addr, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    if (dev->xf_mode != 1)
        return 0xff;
    if (!(addr & 1))
        dev->xf_word = cel_xf_read(dev);
    return (addr & 1) ? (dev->xf_word >> 8) : (dev->xf_word & 0xff);
}

static uint32_t
cel_aper_readl(uint32_t addr, void *priv)
{
    return cel_aper_readw(addr, priv) | (cel_aper_readw(addr + 2, priv) << 16);
}

static void
cel_aper_writew(UNUSED(uint32_t addr), uint16_t val, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    if (dev->xf_mode == 2)
        cel_xf_write(dev, val);
}

static void
cel_aper_writeb(uint32_t addr, uint8_t val, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    if (!(addr & 1))
        dev->xf_word = val;
    else
        cel_aper_writew(addr, dev->xf_word | (val << 8), priv);
}

static void
cel_aper_writel(uint32_t addr, uint32_t val, void *priv)
{
    cel_aper_writew(addr, val & 0xffff, priv);
    cel_aper_writew(addr + 2, val >> 16, priv);
}

/* 14h-16h: the window's address, 16 KB granularity (14h = A21:14, 15h bits
   1:0 = A23:22, bit 2 enable); 32 KB */
static void
cel_aper_update(celeb_t *dev)
{
    const uint32_t a = ((uint32_t) dev->vxp[0x14] << 14) | ((uint32_t) (dev->vxp[0x15] & 3) << 22);

    if (!(dev->vxp[0x15] & 0x04) || !a) {
        if (dev->aper_addr)
            mem_mapping_disable(&dev->aper);
        dev->aper_addr = 0;
        return;
    }
    if (a != dev->aper_addr) {
        cel_log("WinTV-Celebrity: frame buffer window at %06X\n", a);
        mem_mapping_set_addr(&dev->aper, a, 0x8000);
        dev->aper_addr = a;
    }
}

/* --- I2C: TEA6300 and TDA8444 ------------------------------------------- */

static uint8_t
cel_tea_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), void *priv)
{
    ((celeb_t *) priv)->tea_pos = 0;
    return 1;
}

static uint8_t
cel_tea_read(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(void *priv))
{
    return 0xff;
}

static uint8_t
cel_tea_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    if (dev->tea_pos++ == 0)
        dev->tea_sub = data;
    else {
        dev->tea[dev->tea_sub & 7] = data;
        cel_log("WinTV-Celebrity: TEA6300 %i = %02X\n", dev->tea_sub & 7, data);
        dev->tea_sub++;
    }
    return 1;
}

static void
cel_tea_stop(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(void *priv))
{
}

static uint8_t
cel_dac_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), void *priv)
{
    ((celeb_t *) priv)->dac_pos = 0;
    return 1;
}

static uint8_t
cel_dac_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    /* instruction: 7:4 Fh = no auto-increment, 0 = auto-increment; 3:0 the DAC */
    if (dev->dac_pos++ == 0)
        dev->dac_sub = data;
    else {
        dev->dac[dev->dac_sub & 7] = data & 0x3f;
        cel_log("WinTV-Celebrity: TDA8444 DAC %i = %02X\n", dev->dac_sub & 7, data & 0x3f);
        if (!(dev->dac_sub & 0xf0))
            dev->dac_sub = (dev->dac_sub & 0xf8) | ((dev->dac_sub + 1) & 7);
    }
    return 1;
}

/* --- Video source -------------------------------------------------------- */

/* Bt812 register 0 bits 7:5: VID0-3. WinTV 4.32 selects VID0 for Ext-1
   (composite 1), VID2 for the tuner; VID1 is taken as composite 2 (not
   seen); register 4 bit 6 Y/C (S-Video). */
static void
cel_tv_update(celeb_t *dev)
{
    const int  mux = (dev->bt[0] >> 5) & 7;
    tv_chan_t *ch  = NULL;
    int        off = 0;
    vinput_src_t *src;

    if (dev->bt[4] & 0x40)
        ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO);
    else if (mux == 2) {
        ch = tv_chanlist_find(dev->chans, TV_BAND_TV, tvtuner_freq(dev->tuner), &off);
        tvtuner_set_afc(dev->tuner, off, ch != NULL);
    } else
        ch = tv_chanlist_input(dev->chans, TV_INPUT_COMPOSITE);

    if (ch)
        src = tv_chan_source(dev->chans, ch);
    else
        src = (mux == 2) ? dev->snow : NULL;
    if (ch != dev->tuned) {
        if (ch)
            pclog("WinTV-Celebrity: %s (%s)\n", ch->name, ch->url);
        dev->tuned = ch;
    }
    vinput_set_source(dev->vin, src);
    dev->signal = vinput_has_signal(dev->vin);
}

static void
cel_field_timer(void *priv)
{
    celeb_t  *dev   = (celeb_t *) priv;
    const int lines = vinput_field_lines(dev->vin);
    const int odd   = !vinput_field(dev->vin);

    timer_on_auto(&dev->field_timer, vinput_field_period(dev->vin));

    cel_tv_update(dev);
    vinput_next_field(dev->vin);
    dev->field = vinput_field(dev->vin);
    for (int l = 0; l < lines; l++) {
        const uint8_t *s = vinput_line(dev->vin, l);
        const int      fl = l * 2 + (odd ? 0 : 1);

        if (s && (fl < 576))
            memcpy(&dev->frame[fl * 720 * 2], s, 720 * 2);
    }
    if (dev->field)
        cel_capture(dev);
}

/* --- The overlay --------------------------------------------------------- */

static void
cel_yuv_rgb(int y, int u, int v, uint32_t *out)
{
    const double yy = (y - 16) * 1.164;
    const int    r  = cel_clamp((int) (yy + 1.596 * (v - 128)));
    const int    g  = cel_clamp((int) (yy - 0.392 * (u - 128) - 0.813 * (v - 128)));
    const int    b  = cel_clamp((int) (yy + 2.017 * (u - 128)));

    *out = (r << 16) | (g << 8) | b;
}

/* Windows' static colours (the system palette's first and last ten): what
   VxP 9Ch, the key colour's index, means in a mode without a palette. */
static const uint32_t cel_static_pal[20] = {
    0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xc0c0c0, 0xc0dcc0, 0xa6caf0,
    0xfffbf0, 0xa0a0a4, 0x808080, 0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff, 0x00ffff, 0xffffff
};

/* The key. On this board analogue comparators on the VGA's red, green and
   blue decide it, against six thresholds from the TDA8444 (6 bits each).
   WinTV 4.32 with a magenta key loads them 0Fh 3Fh 3Fh 3Fh 0Fh 0Fh, and
   which DAC is which threshold, and of which sense, could not be worked
   out (no schematic; the DLL only copies the INI's ColorKeyLimits). So the
   emulation keys on the colour of key index 9Ch (FDh here) in Windows'
   static palette, within a few steps, the colour the application paints. */
static int
cel_keyed(const celeb_t *dev, uint32_t c)
{
    const int      ch[3] = { (c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff };
    const int      k     = dev->vxp[0x9c];
    const uint32_t key   = (k < 10) ? cel_static_pal[k] : ((k >= 246) ? cel_static_pal[k - 236] : 0xff00ff);

    for (int i = 0; i < 3; i++) {
        if (abs(ch[i] - (int) ((key >> (16 - i * 8)) & 0xff)) > 12)
            return 0;
    }
    return 1;
}

/* Composite the window, VxP B0h-BDh: x start/end, y start/end in the VxP's
   VGA timing (the DLL's skew added: x and y counted from the syncs, x in
   VxP clocks). WinTV 4.32 at 1024x768 programs x in clocks of two VGA
   pixels; the skew it adds was measured: 144 clocks, 28 lines. 92h: 18h
   display off, 04h on, bit 0 the VxP's own (digital) key compare. The
   picture comes from VRAM at A0h-A2h, each pixel repeated 50h times across
   (the capture is scaled to fit the window by 54h/55h, 5Ch/5Dh). */
static void
cel_overlay(bitmap_t *buf, int x, int y, int w, int h, int undo, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;
    int      wx0, wx1, wy0, wy1;
    int      xs;
    int      fbw;
    uint32_t base;
    int      n = 0;
    int      key;
    int      zoom;

    if (undo) {
        if (dev->saved_on) {
            for (int r = 0; r < dev->saved_h; r++)
                memcpy(&buf->line[dev->saved_y + r][dev->saved_x], &dev->saved[r * dev->saved_w],
                       dev->saved_w * sizeof(uint32_t));
            dev->saved_on = 0;
        }
        return;
    }
    dev->saved_on = 0;

    if (cel_log_on() >= 3) {
        static double lt0;

        if (cel_now_us() - lt0 > 2000000.0) {
            lt0 = cel_now_us();
            cel_log("WinTV-Celebrity: blit %i,%i %ix%i, 92h %02X\n", x, y, w, h, dev->vxp[0x92]);
        }
    }
    if (!(dev->vxp[0x92] & 0x04) || (dev->vxp[0x92] & 0x10))
        return;

    xs  = dev->xscale ? dev->xscale : ((w >= 1024) ? 2 : 1);
    if (cel_log_on() >= 3) {
        static double lt;

        if (cel_now_us() - lt > 1000000.0) {
            lt = cel_now_us();
            cel_log("WinTV-Celebrity: frame %i,%i %ix%i, window %03X-%03X %03X-%03X\n", x, y, w, h, cel_reg16(dev, 0xb0),
                    cel_reg16(dev, 0xb4), cel_reg16(dev, 0xb8), cel_reg16(dev, 0xbc));
        }
    }
    wx0 = ((cel_reg16(dev, 0xb0) & 0x3ff) - dev->skew_x) * xs;
    wx1 = ((cel_reg16(dev, 0xb4) & 0x3ff) - dev->skew_x + 1) * xs - 1;
    wy0 = (cel_reg16(dev, 0xb8) & 0x3fe) - dev->skew_y;
    wy1 = (cel_reg16(dev, 0xbc) & 0x3ff) - dev->skew_y;
    if (wx0 < 0)
        wx0 = 0;
    if (wy0 < 0)
        wy0 = 0;
    if (wx1 >= w)
        wx1 = w - 1;
    if (wy1 >= h)
        wy1 = h - 1;
    if (cel_log_on() >= 3) {
        static double lt1;

        if (cel_now_us() - lt1 > 1000000.0) {
            lt1 = cel_now_us();
            cel_log("WinTV-Celebrity: window on screen %i-%i, %i-%i (bitmap %ix%i), centre %08X, 9Ch %02X\n", wx0, wx1, wy0, wy1,
                    buf->w, buf->h, buf->line[y + (wy0 + wy1) / 2][x + (wx0 + wx1) / 2], dev->vxp[0x9c]);
        }
    }
    if ((wx1 < wx0) || (wy1 < wy0))
        return;
    if ((x + wx1 >= buf->w) || (y + wy1 >= 2048))
        return;

    dev->saved_x = x + wx0;
    dev->saved_y = y + wy0;
    dev->saved_w = wx1 - wx0 + 1;
    dev->saved_h = wy1 - wy0 + 1;
    if (dev->saved_w * dev->saved_h > dev->saved_len) {
        dev->saved_len = dev->saved_w * dev->saved_h;
        dev->saved     = realloc(dev->saved, dev->saved_len * sizeof(uint32_t));
    }
    for (int r = 0; r < dev->saved_h; r++)
        memcpy(&dev->saved[r * dev->saved_w], &buf->line[dev->saved_y + r][dev->saved_x], dev->saved_w * sizeof(uint32_t));
    dev->saved_on = 1;

    key  = dev->key_on;
    /* 50h: each VRAM pixel shown this many times across (2 while live, the
       capture being half the window's width; 1 for a full-width freeze) */
    zoom = (dev->vxp[0x50] & 3) ? (dev->vxp[0x50] & 3) : 1;
    fbw  = cel_fbw(dev);
    base = cel_reg24(dev, 0xa0) * cel_ppu[cel_fmt(dev)];
    for (int r = 0; r < dev->saved_h; r++) {
        uint32_t *line = &buf->line[dev->saved_y + r][dev->saved_x];
        uint32_t  row  = base + (uint32_t) r * fbw;

        for (int c = 0; c < dev->saved_w; c++) {
            const uint8_t *p;

            if (key && !cel_keyed(dev, line[c]))
                continue;
            p = cel_px(dev, row + c / zoom);
            cel_yuv_rgb(p[0], p[1], p[2], &line[c]);
            n++;
        }
    }
    if (cel_log_on() >= 2) {
        static int last = -1;

        if (n != last)
            cel_log("WinTV-Celebrity: overlay %i,%i %ix%i, %i pixels keyed (key %i, centre %08X)\n", wx0, wy0, dev->saved_w,
                    dev->saved_h, n, key, dev->saved[(dev->saved_h / 2) * dev->saved_w + dev->saved_w / 2]);
        last = n;
    }
}

/* --- Audio out ----------------------------------------------------------- */

/* TEA6300: 0/1 volume left/right (14h-3Fh, 2 dB steps), 4 fader (30h-3Fh),
   5 the switch: input select one-hot in bits 2:0, bit 7 mute. WinTV 4.32
   selects input C (04h) for the tuner, A (01h) for Ext-1; B is taken as
   Ext-2. */
static vinput_src_t *
cel_aout_route(celeb_t *dev, double *gain)
{
    const int sw = dev->tea[5];
    tv_chan_t *ch;
    int        steps;
    int        off;

    *gain = 0.0;
    if ((sw & 0x80) || !(sw & 0x07))
        return NULL;
    steps = (dev->tea[0] & 0x3f) - 0x14 + (dev->tea[4] & 0x0f);
    if (steps <= 0)
        return NULL;
    if (steps > 58)
        steps = 58;
    *gain = (steps / 58.0) * (steps / 58.0);

    if (sw & 0x04)
        ch = tv_chanlist_find(dev->chans, TV_BAND_TV, tvtuner_freq(dev->tuner), &off);
    else
        ch = tv_chanlist_input(dev->chans, TV_INPUT_COMPOSITE);
    return ch ? tv_chan_source(dev->chans, ch) : NULL;
}

static void
cel_aout_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    celeb_t      *dev  = (celeb_t *) priv;
    const int     rate = (sound_sample_rate > 0) ? sound_sample_rate : 48000;
    const double  step = 48000.0 / (double) rate;
    double        gain;
    vinput_src_t *src;
    int           n;
    int64_t       now;

    src = cel_aout_route(dev, &gain);
    if (src != dev->asrc) {
        vinput_src_activate(src, 1);
        vinput_src_activate(dev->asrc, 0);
        dev->asrc = src;
    }
    if (!src)
        return;

    now = (int64_t) (vinput_time_us(dev->vin) * 48 / 1000);
    if (((int64_t) dev->a_pos < now - 9600) || ((int64_t) dev->a_pos > now + 9600))
        dev->a_pos = (uint64_t) now;

    n = (int) (dev->a_frac + (double) len * step);
    if (n + 1 > dev->a_buf_len) {
        dev->a_buf_len = n + 64;
        dev->a_buf     = realloc(dev->a_buf, (size_t) dev->a_buf_len * 4);
    }
    dev->a_buf[0] = dev->a_last[0];
    dev->a_buf[1] = dev->a_last[1];
    if (n > 0) {
        vinput_src_audio(src, dev->a_buf + 2, n, dev->a_pos * 1000 / 48);
        dev->a_pos += n;
    }

    for (int i = 0; i < len; i++) {
        const double pos = dev->a_frac + (double) i * step;
        int          k   = (int) pos;
        const double f   = pos - (double) k;
        int          k1  = k + 1;

        if (k > n)
            k = n;
        if (k1 > n)
            k1 = n;
        for (int c = 0; c < 2; c++) {
            double s = (dev->a_buf[k * 2 + c] * (1.0 - f) + dev->a_buf[k1 * 2 + c] * f) * gain;

            if (dev->aout == CEL_AOUT_CD)
                sound_cd_audio_filter_apply(c, &s);
            if (s > 32767.0)
                s = 32767.0;
            else if (s < -32768.0)
                s = -32768.0;
            buffer[i * 2 + c] += (int32_t) s;
        }
    }
    dev->a_frac    = dev->a_frac + (double) len * step - (double) n;
    dev->a_last[0] = dev->a_buf[n * 2];
    dev->a_last[1] = dev->a_buf[n * 2 + 1];
}

/* --- Registers ----------------------------------------------------------- */

static uint8_t
cel_vxp_read(celeb_t *dev, uint8_t r)
{
    const double t = cel_now_us();
    uint8_t      v = dev->vxp[r];

    switch (r) {
        case 0x34: /* I2C: 1 SCL out, 3 SDA out; 4 SCL in, 5/6 SDA in */
            v = (v & 0x0f) | (i2c_gpio_get_scl(dev->i2c_gpio) ? 0x10 : 0) | (i2c_gpio_get_sda(dev->i2c_gpio) ? 0x60 : 0);
            break;
        case 0x39: /* bit 7: ready for the host's pixels */
            v |= 0x80;
            break;
        case 0x64: /* 0 the field, 4 host transfer ready. Bits 1:0 changing
                      between two reads made with the Bt812 on its second
                      crystal tell the DLL a PAL crystal is fitted: steady */
            v = (dev->field ? 0x01 : 0x00) | (dev->xf_mode ? 0x10 : 0x00);
            break;
        case 0xd3: { /* the VGA input: 0 horizontal sync, 1 vertical retrace (60 Hz) */
            const double fr = fmod(t, 16683.0);
            const double ln = fmod(t, 31.78);

            v = ((fr < 1000.0) ? 0x02 : 0x00) | ((ln < 3.8) ? 0x01 : 0x00);
            break;
        }
        default:
            break;
    }
    return v;
}

static void
cel_vxp_write(celeb_t *dev, uint8_t r, uint8_t val)
{
    const uint8_t old = dev->vxp[r];

    dev->vxp[r] = val;
    if ((cel_log_on() >= 4) || ((cel_log_on() >= 1) && (old != val) && (r != 0x34)))
        cel_log("WinTV-Celebrity: VxP %02X = %02X\n", r, val);

    switch (r) {
        case 0x14:
        case 0x15:
        case 0x16:
            cel_aper_update(dev);
            break;
        case 0x34:
            i2c_gpio_set(dev->i2c_gpio, !!(val & 0x02), !!(val & 0x08));
            break;
        case 0x38:
            /* 80h then 40h: the host's pixels start at the capture address */
            if ((val & 0x80) && (dev->vxp[0x30] == 0x44))
                cel_xf_setup(dev, 2);
            break;
        case 0x30:
            if ((dev->xf_mode == 2) && (val != 0x44))
                dev->xf_mode = 0;
            break;
        case 0x80:
            if ((val & 0xc0) == 0xc0)
                cel_xf_setup(dev, 1);
            else if (!val && (dev->xf_mode == 1))
                dev->xf_mode = 0;
            break;
        default:
            break;
    }
}

static uint8_t
cel_bt_status(celeb_t *dev)
{
    return dev->signal ? 0xc0 : 0x08;
}

static uint8_t
cel_in(uint16_t port, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;
    uint8_t  ret = 0xff;

    switch (port - dev->base + 6) {
        case 0: /* Bt812 data */
            ret = (dev->bt_addr == 2) ? cel_bt_status(dev) : dev->bt[dev->bt_addr];
            dev->bt_addr++;
            break;
        case 1:
            ret = dev->bt_addr;
            break;
        case 4: /* board ID: 7:6 the crystal; bit 4 low (a TEA6300 board) */
            ret = dev->pal ? 0x40 : 0x00;
            break;
        case 5:
            ret = dev->latch[1];
            break;
        case 6:
            ret = dev->idx;
            break;
        case 7:
            ret = cel_vxp_read(dev, dev->idx);
            break;
        default:
            break;
    }
    return ret;
}

static void
cel_out(uint16_t port, uint8_t val, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    switch (port - dev->base + 6) {
        case 0:
            if (dev->bt_addr == 0xff) {
                memset(dev->bt, 0, sizeof(dev->bt));
                cel_log("WinTV-Celebrity: Bt812 reset\n");
            } else if (dev->bt_addr == 2)
                dev->bt[2] = val & 0xc0; /* the sticky bits clear */
            else {
                if (dev->bt[dev->bt_addr] != val)
                    cel_log("WinTV-Celebrity: Bt812 %02X = %02X\n", dev->bt_addr, val);
                dev->bt[dev->bt_addr] = val;
            }
            dev->bt_addr++;
            break;
        case 1:
            dev->bt_addr = val;
            break;
        case 4:
        case 5:
            if (dev->latch[port - dev->base + 2] != val)
                cel_log("WinTV-Celebrity: latch %i = %02X\n", port - dev->base + 2, val);
            dev->latch[port - dev->base + 2] = val;
            break;
        case 6:
            dev->idx = val;
            break;
        case 7:
            cel_vxp_write(dev, dev->idx, val);
            break;
        default:
            break;
    }
}

/* --- Device -------------------------------------------------------------- */

static void
cel_reset(void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    memset(dev->vxp, 0, sizeof(dev->vxp));
    memset(dev->bt, 0, sizeof(dev->bt));
    memset(dev->tea, 0, sizeof(dev->tea));
    memset(dev->dac, 0x3f, sizeof(dev->dac));
    dev->tea[5]   = 0x80;
    dev->latch[0] = dev->latch[1] = 0;
    dev->idx      = 0;
    dev->xf_mode  = 0;
    cel_aper_update(dev);
    tvtuner_reset(dev->tuner);
}

static void *
cel_init(UNUSED(const device_t *info))
{
    celeb_t  *dev  = calloc(1, sizeof(celeb_t));
    const int plan = device_get_config_int("tv_plan");
    void     *bus;

    dev->base = device_get_config_hex16("base");
    dev->plan = (plan > 0) ? (plan - 1) : TV_PLAN_NTSC_CABLE;
    dev->pal  = (dev->plan != TV_PLAN_NTSC_AIR) && (dev->plan != TV_PLAN_NTSC_CABLE);
    dev->skew_x = device_get_config_int("skew_x");
    dev->skew_y = device_get_config_int("skew_y");
    dev->xscale = device_get_config_int("xscale");
    dev->key_on    = device_get_config_int("key_on");

    dev->vram  = calloc(CEL_VRAM_PIX, 3);
    dev->frame = calloc(720 * 576, 2);
    for (int i = 0; i < CEL_VRAM_PIX; i++) {
        dev->vram[i * 3]     = 16;
        dev->vram[i * 3 + 1] = 128;
        dev->vram[i * 3 + 2] = 128;
    }
    for (int i = 0; i < 720 * 576; i++) {
        dev->frame[i * 2]     = 16;
        dev->frame[i * 2 + 1] = 128;
    }

    dev->vin   = vinput_init_port(dev->pal);
    dev->snow  = vinput_src_open("snow:", dev->pal);
    dev->chans = tv_chanlist_load(device_get_config_string("tv_channels"), dev->plan, dev->pal);
    dev->aout  = device_get_config_int("tv_audio_out");
    if (dev->aout != CEL_AOUT_NONE)
        dev->snd = sound_source_add_stream(I_NORMAL, cel_aout_get_buffer, dev);

    dev->i2c_gpio = i2c_gpio_init("wintv_celebrity_i2c");
    bus           = i2c_gpio_get_bus(dev->i2c_gpio);
    dev->tuner    = tvtuner_init(bus, 0x61, dev->pal ? TUNER_PHILIPS_FI1216 : TUNER_PHILIPS_FI1236);
    i2c_sethandler(bus, 0x40, 1, cel_tea_start, cel_tea_read, cel_tea_write, cel_tea_stop, dev);
    i2c_sethandler(bus, 0x24, 1, cel_dac_start, cel_tea_read, cel_dac_write, cel_tea_stop, dev);

    io_sethandler(dev->base - 6, 8, cel_in, NULL, NULL, cel_out, NULL, NULL, dev);
    mem_mapping_add(&dev->aper, 0, 0, cel_aper_readb, cel_aper_readw, cel_aper_readl, cel_aper_writeb, cel_aper_writew,
                    cel_aper_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->aper);

    timer_add(&dev->field_timer, cel_field_timer, dev, 0);
    cel_reset(dev);
    timer_on_auto(&dev->field_timer, vinput_field_period(dev->vin));

    video_set_overlay(cel_overlay, dev);
    return dev;
}

static void
cel_close(void *priv)
{
    celeb_t *dev = (celeb_t *) priv;
    void    *bus = i2c_gpio_get_bus(dev->i2c_gpio);

    video_set_overlay(NULL, NULL);
    if (dev->snd)
        sound_source_remove(dev->snd);
    vinput_src_activate(dev->asrc, 0);
    free(dev->a_buf);
    vinput_set_source(dev->vin, NULL);
    i2c_removehandler(bus, 0x40, 1, cel_tea_start, cel_tea_read, cel_tea_write, cel_tea_stop, dev);
    i2c_removehandler(bus, 0x24, 1, cel_dac_start, cel_tea_read, cel_dac_write, cel_tea_stop, dev);
    tvtuner_close(dev->tuner);
    tv_chanlist_close(dev->chans);
    vinput_src_close(dev->snow);
    i2c_gpio_close(dev->i2c_gpio);
    vinput_close(dev->vin);
    free(dev->saved);
    free(dev->frame);
    free(dev->vram);
    free(dev);
}

static const device_config_t cel_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x51c,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "51Ch", .value = 0x51c },
            { .description = "53Ch", .value = 0x53c },
            { .description = "55Ch", .value = 0x55c },
            { .description = "57Ch", .value = 0x57c },
            { .description = "59Ch", .value = 0x59c },
            { .description = "5BCh", .value = 0x5bc },
            { .description = "5DCh", .value = 0x5dc },
            { .description = "5FCh", .value = 0x5fc },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_channels",
        .description    = "Channel list (M3U)",
        .type           = CONFIG_FNAME,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = "Channel lists (*.m3u *.m3u8)|*.m3u,*.m3u8",
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_plan",
        .description    = "Channel plan",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The tuner's own (NTSC cable)",            .value = 0 },
            { .description = "PAL B/G (Western Europe: E2-E69, S1-S41)", .value = TV_PLAN_PAL_BG + 1 },
            { .description = "PAL I (UK, Ireland: 21-69)",              .value = TV_PLAN_PAL_I + 1 },
            { .description = "PAL D/K (Eastern Europe: R1-R12, 21-69)", .value = TV_PLAN_PAL_DK + 1 },
            { .description = "NTSC broadcast (2-69)",                   .value = TV_PLAN_NTSC_AIR + 1 },
            { .description = "NTSC cable (1-125)",                      .value = TV_PLAN_NTSC_CABLE + 1 },
            { .description = ""                                                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tv_audio_out",
        .description    = "Audio out cable",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = CEL_AOUT_CD,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "To the sound card's CD input", .value = CEL_AOUT_CD   },
            { .description = "Straight to the host",         .value = CEL_AOUT_HOST },
            { .description = "Not connected",                .value = CEL_AOUT_NONE },
            { .description = ""                                                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "skew_x",
        .description    = "Window alignment, horizontal (VxP clocks)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 144,
        .file_filter    = NULL,
        .spinner        = { .min = -256, .max = 256, .step = 1 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "skew_y",
        .description    = "Window alignment, vertical (lines)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 28,
        .file_filter    = NULL,
        .spinner        = { .min = -256, .max = 256, .step = 1 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "xscale",
        .description    = "VGA pixels per VxP clock",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "By the mode (2 from 1024 wide)", .value = 0 },
            { .description = "1",                             .value = 1 },
            { .description = "2",                             .value = 2 },
            { .description = ""                                          }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "key_on",
        .description    = "Colour key (video only where the VGA shows the key colour)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t wintv_celebrity_device = {
    .name          = "Hauppauge WinTV-Celebrity (ISA, VxP500)",
    .internal_name = "wintv_celebrity",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = cel_init,
    .close         = cel_close,
    .reset         = cel_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = cel_config
};
