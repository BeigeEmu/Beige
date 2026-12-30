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
 *          Hauppauge WinTV-Prism (same driver family, Win/TV 3.8x for
 *          Windows 3.x): an AuraVision VxP202 with a 16-bit index at base+0/1
 *          and data at base+2 (index 7FFFh: a word port for host transfers),
 *          a Philips SAA7151B digital decoder and an SAA5246 teletext chip
 *          (a stub) on its I2C pins, the tuner, and a 32 KB memory window.
 *          Its register meanings are inferred from PCVIDEO.DLL (see
 *          Reports\WinTV-Prism 2026-12-08.md); the overlay keys the window
 *          set in B0h-BDh onto the colour key.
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
#include <beige/vid_svga.h>
#include <beige/vid_vinput.h>
#include <beige/vid_vbi.h>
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
    int      prism; /* WinTV-Prism: VxP202, SAA7151B */

    /* WinTV-Prism: the VxP202's 16-bit index (base+0/1; bits 15:8 also the
       memory window's VRAM bank), its memory window, the SAA7151B, the
       SAA5246 and the clock counter (27h/28h) */
    uint16_t      pidx;
    mem_mapping_t win;
    uint32_t      win_addr;
    uint8_t       saa[32];
    int           saa_pos;
    uint8_t       saa_sub;
    int           clk_done;
    uint16_t      clk_count;
    uint8_t       ttx_reg[12];        /* SAA5246A R0-R11 */
    uint8_t       ttx_mem[8][32][40]; /* its page memory: chapter, row, column */
    uint8_t       ttx_req[8][8];      /* page requests, per chapter (R2 bank + circuit) */
    uint8_t       ttx_reqd;           /* chapters with a request written */
    uint8_t       ttx_cap[8];         /* the magazine + 1 a chapter is taking rows of */
    uint8_t       ttx_dq;             /* this field carried teletext */
    int           ttx_pos;
    uint8_t       ttx_sub;
    int           key_index; /* digital key: the VGA pixel index (-1: by 9Ch) */
    uint8_t       st61;      /* WinTV-Prism: 61h's event bits, set at each field */
    uint8_t       ext[16];   /* WinTV-Prism: external registers (index 01xxh) */
    int           pot;       /* WinTV-Prism: the volume pot's wiper, 0-31 */
    uint8_t      *pframe;    /* WinTV-Prism: the picture the overlay shows */

    /* VxP500 */
    uint8_t idx;
    uint8_t vxp[256];

    /* Bt812 */
    uint8_t bt_addr;
    uint8_t bt[256];

    uint8_t latch[2];

    /* the SmartLock PLL, a 56-bit word shifted in on latch 1 (bit 1 data,
       bit 0 clock, bit 2 on the last bit) */
    uint64_t pll_shift;
    int      pll_n; /* VxP clocks per VGA line; 0 until programmed */
    int      pll_bits;

    /* the VxP500's I2C pins and what hangs on them */
    void      *i2c_gpio;
    tvtuner_t *tuner;
    uint8_t    tea[8]; /* TEA6300 at 80h */
    int        tea_pos;
    uint8_t    tea_sub;
    uint8_t    dac[8]; /* TDA8444 at 48h: the colour key's thresholds */
    int        dac_pos;
    uint8_t    dac_sub;
    uint8_t    key_pass[3][256]; /* per channel and 8-bit level: inside the window */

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
    int       adj_x, adj_y; /* user trim of the window, VGA pixels/lines */
    int       xscale;       /* VGA pixels per VxP clock; 0: from the PLL */
    int       key_on;       /* key the window (else the whole window is video) */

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

static void cel_key_update(celeb_t *dev);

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

static int prism_step(const celeb_t *dev);

static void
cel_capture_size(const celeb_t *dev, int *w, int *h)
{
    int aw;
    int ah;

    /* WinTV-Prism: the VxP202 scales the acquisition to the overlay window,
       B0h-BDh (prism_overlay()), and shows it 1:1 -- WinTV reads back
       exactly that rectangle plus a line (80h = 05h, 84h-87h: 320x241 for
       its 320x240 window). 5Ch-5Fh are a filter table here (5Dh-5Fh written
       in long loops), not the Celebrity's vertical scale. */
    if (dev->prism) {
        const int xs = dev->vxp[0xb0] | (((dev->vxp[0xb5] >> 5) & 7) << 8);
        const int xe = dev->vxp[0xb4] | ((dev->vxp[0xb5] & 7) << 8);
        const int ys = dev->vxp[0xb8] | (((dev->vxp[0xbd] >> 6) & 3) << 8);
        const int ye = dev->vxp[0xbc] | ((dev->vxp[0xbd] & 3) << 8);

        *w = (xe - xs + 1) * prism_step(dev);
        *h = ye - ys + 2;
        return;
    }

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

    if ((!dev->prism && (dev->vxp[0x39] & 0x08)) || (dev->xf_mode == 2) || !dev->vin)
        return;
    /* WinTV-Prism: acquisition runs with 97h bit 5 and 38h bit 3 (see
       cel_field(); its 39h ends up CCh, bit 3 is no freeze there);
       stopped, VRAM keeps the frozen picture */
    if (dev->prism && (!(dev->vxp[0x97] & 0x20) || !(dev->vxp[0x38] & 0x08)))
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

            /* WinTV-Prism: C8h-CAh are not the Celebrity's picture
               controls there (its overlay shows the picture as it comes) */
            if (!dev->prism)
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
        /* WinTV-Prism: 84h counts groups of three 12-bit words, four
           pixels (PCVIDEO.DLL 9:0147h: width * 3 / 4 - 1; 15:03ADh packs
           four words into six bytes) */
        if (dev->prism)
            dev->xf_w = ((dev->vxp[0x84] | (dev->vxp[0x85] << 8)) + 1) * 4 / 3;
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
        cel_key_update(dev);
        if (!(dev->dac_sub & 0xf0))
            dev->dac_sub = (dev->dac_sub & 0xf8) | ((dev->dac_sub + 1) & 7);
    }
    return 1;
}

/* --- Video source -------------------------------------------------------- */

/* The channel list's n-th composite input (0 Ext-1, 1 Ext-2); a list with
   one composite entry feeds it to both sockets. */
static tv_chan_t *
cel_composite(celeb_t *dev, int n)
{
    tv_chan_t *ch = tv_chanlist_input_nth(dev->chans, TV_INPUT_COMPOSITE, n);

    return ch ? ch : tv_chanlist_input(dev->chans, TV_INPUT_COMPOSITE);
}

/* Bt812 register 0: PCVID32 (10007006h) writes the source (0-3) into both
   bits 6:5 and 4:3. VID0 is Ext-1 (composite 1), VID1 Ext-2 (composite 2),
   VID2 the tuner. S-Video is VID0 with register 5 bit 7 (Y/C) set
   (10006FCCh, the decoder table's S-Video entry; WinTV 4.32's "S Video"). */
static void
cel_tv_update(celeb_t *dev)
{
    const int     mux = (dev->bt[0] >> 5) & 3;
    tv_chan_t    *ch  = NULL;
    int           off = 0;
    vinput_src_t *src;

    if (dev->bt[5] & 0x80)
        ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO);
    else if (mux == 2) {
        ch = tv_chanlist_find(dev->chans, TV_BAND_TV, tvtuner_freq(dev->tuner), &off);
        tvtuner_set_afc(dev->tuner, off, ch != NULL);
    } else
        ch = cel_composite(dev, mux & 1);

    if (ch)
        src = tv_chan_source(dev->chans, ch);
    else
        src = (mux >= 2) ? dev->snow : NULL;
    if (ch != dev->tuned) {
        if (ch)
            pclog("WinTV-Celebrity: %s (%s)\n", ch->name, ch->url);
        dev->tuned = ch;
    }
    vinput_set_source(dev->vin, src);
    dev->signal = vinput_has_signal(dev->vin);
}

/* WinTV-Prism: the source is switched by the SAA7151B's general purpose
   outputs GPSW2/GPSW1, set by subaddress 0Ch bits 6:5 (GPSI2/GPSI1, FSAU
   bit 7 clear): PCVIDEO.DLL 3.83 leaves 40h there for the tuner (its
   default VideoSource 2), so the two bits are taken as the source number
   (0 Ext-1, 1 Ext-2, 2 the tuner). Subaddress 0Eh bit 2 (CHRS, chrominance
   from the separate input) is the Y/C path: S-Video. Inferred from the
   DLL's writes; the board's schematic is not at hand. */
static void
prism_tv_update(celeb_t *dev)
{
    const int     mux = (dev->saa[0x0c] >> 5) & 3;
    tv_chan_t    *ch  = NULL;
    int           off = 0;
    vinput_src_t *src;

    if ((dev->saa[0x0e] & 0x04) && (mux < 2))
        ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO);
    else if (mux >= 2) {
        ch = tv_chanlist_find(dev->chans, TV_BAND_TV, tvtuner_freq(dev->tuner), &off);
        tvtuner_set_afc(dev->tuner, off, ch != NULL);
    } else
        ch = cel_composite(dev, mux & 1);

    if (ch)
        src = tv_chan_source(dev->chans, ch);
    else
        src = (mux >= 2) ? dev->snow : NULL;
    if (ch != dev->tuned) {
        if (ch)
            pclog("WinTV-Prism: %s (%s)\n", ch->name, ch->url);
        dev->tuned = ch;
    }
    vinput_set_source(dev->vin, src);
    dev->signal = vinput_has_signal(dev->vin);
}

static void prism_ttx_field(celeb_t *dev);

static void
cel_field_timer(void *priv)
{
    celeb_t  *dev   = (celeb_t *) priv;
    const int lines = vinput_field_lines(dev->vin);
    const int odd   = !vinput_field(dev->vin);

    timer_on_auto(&dev->field_timer, vinput_field_period(dev->vin));

    if (dev->prism)
        prism_tv_update(dev);
    else
        cel_tv_update(dev);
    vinput_next_field(dev->vin);
    dev->field = vinput_field(dev->vin);
    for (int l = 0; l < lines; l++) {
        const uint8_t *s = vinput_line(dev->vin, l);
        const int      fl = l * 2 + (odd ? 0 : 1);

        if (s && (fl < 576))
            memcpy(&dev->frame[fl * 720 * 2], s, 720 * 2);
    }
    if (dev->prism) {
        prism_ttx_field(dev);
        /* 61h: the DLL clears it and waits for bit 7 (freeze, 7:014Eh), 3
           (unfreeze, 7:019Ch), 4, 2 or 0: taken as events of the next field */
        dev->st61 |= 0x9f;
        /* 97h bit 5 runs the acquisition (set while WinTV shows live video,
           7:00E4h / 7:0128h): without it the overlay keeps its picture.
           38h bit 3 too: 0Ah while live, 02h after WinTV's Stop (freeze) */
        if ((dev->vxp[0x97] & 0x20) && (dev->vxp[0x38] & 0x08))
            memcpy(dev->pframe, dev->frame, 720 * 576 * 2);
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

/* The analogue colour key. Each of the VGA's red, green and blue goes to a
   pair of comparators whose thresholds are TDA8444 DACs (6 bits, 0-3Fh over
   the VGA's 0-0.7 V): a pixel keys -- shows video -- where every channel is
   above its lower and at or below its upper threshold. WinTV 4.32's colour
   key limits dialogs (WINTV432.EXE: frmWinTVGreenport, a second copy with
   the PLL settings) put hsbLimit(n), which DEBUG_SetColorKeyLimit(n, v)
   sends to DAC n, in a grid of Red/Green/Blue rows and Lower/Upper columns:

       DAC 0 green upper     DAC 1 green lower   (latch 0 bit 3: no lower)
       DAC 2 red upper       DAC 4 red lower     (latch 0 bit 2)
       DAC 3 blue upper      DAC 5 blue lower    (latch 0 bit 4)

   The lower limits go from -1 (FFh: off, the latch bit set instead,
   PCVID32 10006625h) to 63, the upper ones 0 to 63. PCVID32's default for
   the magenta key (10018418h, DefaultColorKeyLimits) is 0F FF 3F 3F 0F 0F:
   red and blue above 0Fh, green at or below 0Fh, no lower green limit.
   PCV_DisableColorKey loads 3Fh everywhere with the three lower limits off,
   so the whole window shows video. The level is taken at the middle of a
   DAC step: inside means lower + 1/2 < level <= upper + 1/2. */
static void
cel_key_update(celeb_t *dev)
{
    static const int hi[3]  = { 2, 0, 3 }; /* R, G, B */
    static const int lo[3]  = { 4, 1, 5 };
    static const int off[3] = { 0x04, 0x08, 0x10 };

    for (int c = 0; c < 3; c++) {
        for (int v = 0; v < 256; v++) {
            const double l  = v * 63.0 / 255.0;
            int          in = (l <= dev->dac[hi[c]] + 0.5);

            if (!(dev->latch[0] & off[c]) && (l <= dev->dac[lo[c]] + 0.5))
                in = 0;
            dev->key_pass[c][v] = in;
        }
    }
}

static inline int
cel_keyed(const celeb_t *dev, uint32_t c)
{
    return dev->key_pass[0][(c >> 16) & 0xff] && dev->key_pass[1][(c >> 8) & 0xff] && dev->key_pass[2][c & 0xff];
}

/* Where the window is in the VGA picture. PCVID32 programs B0h-BDh as
   skew + position. The skews are read from the CRTC: x = htotal - hsync
   end (1000AEE5h: CR00/CR04/CR05), y = vtotal - vsync end (1000AF9Dh:
   CR06/CR07/CR10/CR11), x then times HRM/HRD as they stand when it is
   computed (1/1, above 1024 wide 2/15: 10006A17h). The x position is scaled by its
   HighResMode (10005C8Ah, by the desktop's area unless the INI says
   otherwise: 1:1 to 640x480, 4/5 from 450000 pixels, 1/2 from 700000,
   1/3 from 800000). So in the VGA picture: x = (B0h - skew) x pixels a
   step, y = B8h - skew. Seen in Windows 98 on the Riva 128 at 640x480,
   800x600, 1024x768 and 1152x864, matching WinTV's magenta to the pixel
   (1152x864 two pixels left: PCVID32 rounds x/3 down). The SmartLock PLL
   word (Divider x HRM / HRD clocks a line) does not give the step: the DLL
   sends it with either ratio (1024x768: 672 = 1/2 at 16 bpp, 1344 = 1/1 at
   8 bpp, the step 2 both times). A CRTC PCVID32
   misreads, or a mode change while it is loaded, shows as on hardware:
   the magenta border WinTV's Configure > Display "Window X/Y" trims. */
typedef struct cel_geom_t {
    double xs; /* VGA pixels per window step */
    int    bp_x, bp_y;
} cel_geom_t;

static void
cel_geom(const celeb_t *dev, int w, int h, cel_geom_t *g)
{
    const svga_t *svga = svga_get_pri();
    const int     area    = w * h;
    double        ppc     = 8.0;
    int           htot_px = 0;

    /* PCVID32's fallbacks when the CRTC makes no sense: 128 and 32 */
    g->bp_x = 128;
    g->bp_y = 32;
    if (svga) {
        const int hdc  = svga->crtc[1] + 1;
        const int htot = svga->htotal;
        int       hs   = svga->crtc[4];
        int       he   = (hs & ~0x1f) | (svga->crtc[5] & 0x1f);
        int       vs   = svga->vsyncstart - 1;
        int       ve   = (vs & ~0x0f) | (svga->crtc[0x11] & 0x0f);

        if (he < hs)
            he += 0x20;
        if (ve < vs)
            ve += 0x10;
        if (hdc > 0)
            ppc = (double) w / hdc;
        htot_px = (int) (htot * ppc + 0.5);
        if ((htot > he) && (he >= hdc))
            g->bp_x = (int) ((htot - (he + 1)) * ppc + 0.5);
        if ((svga->vtotal > ve) && (ve >= h))
            g->bp_y = svga->vtotal - ve;
    }
    if (dev->xscale)
        g->xs = dev->xscale;
    else
        g->xs = (area >= 800000) ? 3.0 : ((area >= 700000) ? 2.0 : ((area >= 450000) ? 1.25 : 1.0));
    /* the skew is in steps of HRM/HRD pixels, PCVID32's defaults when it
       computes it (10006A17h): 1/1 up to 1024 wide, 2/15 beyond -- the INI
       ratios WinTV saves later (4/5, 1/3) do not reach it (seen on second
       starts at 800x600 and 1280x1024) */
    if (w > 1024)
        g->bp_x = (g->bp_x * 2) / 15;
    (void) htot_px;
}

/* Composite the window, VxP B0h-BDh: x start/end, y start/end in the VxP's
   own timing, counted from the end of the VGA's syncs (cel_geom). 92h: 18h
   display off, 04h on, bit 0 the VxP's own (digital) key compare against
   the VGA's pixel index 9Ch (boards with a digital loop; this one keys
   analogue). The picture comes from VRAM at A0h-A2h, each pixel repeated
   50h times across (the capture is scaled to fit the window by 54h/55h,
   5Ch/5Dh). */

/* WinTV-Prism: screen pixels per window step, the DLL's divisor DS:B0F4h
   (PCVIDEO.DLL 87:0B70h-0DC5h). It picks it from the VGA dot clock it
   measures and writes it into 95h bits 5:3 (seg77): bit 5 clear, 1 step,
   or 2 with 98h bit 7 set (87:0BD2h); bit 5 set, bits 4:3 plus 1 (its
   measuring path 87:0999h-0A77h writes 20h/28h/30h/38h and counts 1-4 for
   them; 87:0CA9h-0D2Dh 1800h 4, 1000h 3, 0800h 2) -- the values for DS:B0F8h = 1, which the
   Riva 128 modes gave (1024x768x16M 38h: 4; 640x480x16M 00h with 98h A0h:
   2; 800x600x16M 38h: 4). The DLL also multiplies the step by 2 or 3 for
   the VGA's "mode type" in 16/256 colours (87:0D9Fh, from D0h/D1h:
   prism_line_clocks()). */
static int
prism_step(const celeb_t *dev)
{
    const uint8_t v95 = dev->vxp[0x95];

    if (!(v95 & 0x20))
        return (dev->vxp[0x98] & 0x80) ? 2 : 1;
    return ((v95 >> 3) & 3) + 1;
}

/* WinTV-Prism: D0h/D1h (bits 10:0), the VGA's line in window steps -- its
   horizontal total over prism_step(). PCVIDEO.DLL adds it to an x start
   below 2 to wrap it (64:0222h), and in the 16- and 256-colour modes
   (87:0662h, 87:06BCh) compares it, times the step, with the screen width:
   under half the width it takes the VGA for one sending a pixel over three
   steps (DS:B0F4h x 3), under the width over two (x 2), else one. That
   B0F4h becomes WinTV's "HighResMode" (WTV_SetHighResMode's default, 6:030Ah)
   and with it the overlay's x scale: read as 0, the 256-colour modes came
   out x 3 (12 at 800x600), whose high bit the DLL sign-extends into a
   15/12 scale, so the window was 1.25 register units a pixel and off the
   magenta. */
static int
prism_line_clocks(const celeb_t *dev)
{
    const svga_t *svga = svga_get_pri();
    int           n;

    /* the line in dot clocks: its display timing over the dot clock's */
    if (!svga || (svga->clock <= 0.0))
        return 0;
    n = (int) ((double) (svga->dispontime + svga->dispofftime) / svga->clock + 0.5) / prism_step(dev);
    return (n > 0x7ff) ? 0x7ff : n;
}

/* WinTV-Prism's window (PCVIDEO.DLL 65:0000h): x start in B0h + B5h bits
   7:5 (bits 10:8), x end in B4h + B5h bits 2:0, y start in B8h + BDh bits
   7:6, y end in BCh + BDh bits 1:0. y is the VGA line; x is (screen x +
   the DLL's offset) / the step (prism_step()). WinTV's offset is its
   Standard X, C7h - 4 = 4 steps (7:04FEh), less one pixel: on the Riva 128
   in WfW 3.11 its magenta starts at (reg - 4) x step + 1 at 640x480,
   800x600 and 1024x768 in 16M colours, also after a WinTV restart. The
   key: video where the VGA's pixel is the key colour -- magenta, or the
   palette entry of the "key_index" option. The picture is the decoder's
   frame scaled to the window (held while 97h bit 5, the acquisition, or
   38h bit 3 is off: WinTV's Stop). */
static void
prism_overlay(celeb_t *dev, bitmap_t *buf, int x, int y, int w, int h)
{
    const svga_t *svga = svga_get_pri();
    const int     xs   = dev->vxp[0xb0] | (((dev->vxp[0xb5] >> 5) & 7) << 8);
    const int     xe   = dev->vxp[0xb4] | ((dev->vxp[0xb5] & 7) << 8);
    const int     ys   = dev->vxp[0xb8] | (((dev->vxp[0xbd] >> 6) & 3) << 8);
    const int     ye   = dev->vxp[0xbc] | ((dev->vxp[0xbd] & 3) << 8);
    const int     step = prism_step(dev);
    const int     ux0  = (xs - 4) * step + 1 + dev->adj_x;
    const int     ux1  = (xe - 3) * step + dev->adj_x;
    const int     uy0  = ys + dev->adj_y;
    const int     uy1  = ye + dev->adj_y;
    const int     uw   = ux1 - ux0 + 1;
    const int     uh   = uy1 - uy0 + 1;
    const int     fh   = vinput_field_lines(dev->vin) * 2;
    uint32_t      key  = 0xff00ff;
    int           wx0 = ux0, wx1 = ux1, wy0 = uy0, wy1 = uy1;

    if ((uw <= 0) || (uh <= 0))
        return;
    if (svga && (dev->key_index >= 0))
        key = svga->pallook[dev->key_index & 0xff] & 0xffffff;
    if (svga && enable_overscan) {
        x += svga->left_overscan;
        y += svga->vertical_linedbl ? (svga->y_add << 1) : svga->y_add;
        w = svga->monitor ? svga->monitor->mon_xsize : w;
        h = svga->monitor ? svga->monitor->mon_ysize : h;
    }
    if (wx0 < 0)
        wx0 = 0;
    if (wy0 < 0)
        wy0 = 0;
    if (wx1 >= w)
        wx1 = w - 1;
    if (wy1 >= h)
        wy1 = h - 1;
    if ((wx1 < wx0) || (wy1 < wy0) || (x + wx1 >= buf->w) || (y + wy1 >= 2048))
        return;
    if (cel_log_on() >= 3) {
        static double lt;

        if (cel_now_us() - lt > 1000000.0) {
            lt = cel_now_us();
            cel_log("WinTV-Prism: window %i-%i, %i-%i (frame %ix%i)\n", ux0, ux1, uy0, uy1, w, h);
        }
    }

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

    for (int r = 0; r < dev->saved_h; r++) {
        uint32_t      *line = &buf->line[dev->saved_y + r][dev->saved_x];
        const int      sy   = ((wy0 - uy0 + r) * fh) / uh;
        const uint8_t *src  = &dev->pframe[sy * 720 * 2];

        for (int c = 0; c < dev->saved_w; c++) {
            const int sx = ((wx0 - ux0 + c) * 720) / uw;
            const int p  = sx & ~1;

            if ((line[c] & 0xffffff) != key)
                continue;
            cel_yuv_rgb(src[sx * 2], src[p * 2 + 1], src[p * 2 + 3], &line[c]);
        }
    }
}

static void
cel_overlay(bitmap_t *buf, int x, int y, int w, int h, int undo, void *priv)
{
    celeb_t      *dev  = (celeb_t *) priv;
    const svga_t *svga = svga_get_pri();
    cel_geom_t    g;
    int           wx0, wx1, wy0, wy1;
    int           fbw;
    uint32_t      base;
    int           n = 0;
    int           key;
    int           digital;
    int           il;
    int           ux0, uy0, uw, uh;
    int           capw, caph;
    int           chroma;
    uint32_t      dkey = 0;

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

    if (!(dev->vxp[0x92] & 0x04) || (dev->vxp[0x92] & 0x10))
        return;
    if (dev->prism) {
        prism_overlay(dev, buf, x, y, w, h);
        return;
    }

    /* the active picture inside the blitted area (it includes the borders
       when overscan is shown) */
    if (svga && enable_overscan) {
        const int ox = svga->left_overscan;
        const int oy = svga->vertical_linedbl ? (svga->y_add << 1) : svga->y_add;

        x += ox;
        y += oy;
        w = svga->monitor ? svga->monitor->mon_xsize : (w - 2 * ox);
        h = svga->monitor ? svga->monitor->mon_ysize : (h - 2 * oy);
    }
    cel_geom(dev, w, h, &g);
    wx0 = (int) (((cel_reg16(dev, 0xb0) & 0x3ff) - g.bp_x) * g.xs + 0.5) + dev->adj_x;
    wx1 = (int) (((cel_reg16(dev, 0xb4) & 0x3ff) - g.bp_x + 1) * g.xs + 0.5) - 1 + dev->adj_x;
    /* 94h bit 0 (PCV_EnableInterlace, also setting B8h bit 0): the VGA is
       interlaced, the VxP counts lines of a field, each two frame lines */
    il  = (dev->vxp[0x94] & 0x01) ? 2 : 1;
    wy0 = ((cel_reg16(dev, 0xb8) & 0x3fe) - g.bp_y) * il + dev->adj_y;
    wy1 = ((cel_reg16(dev, 0xbc) & 0x3ff) - g.bp_y + 1) * il - 1 + dev->adj_y;
    if (cel_log_on() >= 3) {
        static double lt;

        if (cel_now_us() - lt > 1000000.0) {
            lt = cel_now_us();
            cel_log("WinTV-Celebrity: frame %i,%i %ix%i, window %03X-%03X %03X-%03X, %.3f px/clock (PLL %i), origin %i,%i -> "
                    "screen %i-%i, %i-%i\n",
                    x, y, w, h, cel_reg16(dev, 0xb0), cel_reg16(dev, 0xb4), cel_reg16(dev, 0xb8), cel_reg16(dev, 0xbc), g.xs,
                    dev->pll_n, g.bp_x, g.bp_y, wx0, wx1, wy0, wy1);
        }
    }
    /* the window before clipping: the picture (the capture, which the
       scaler made the window's size) is laid out over all of it */
    ux0 = wx0;
    uy0 = wy0;
    uw  = wx1 - wx0 + 1;
    uh  = wy1 - wy0 + 1;
    if (wx0 < 0)
        wx0 = 0;
    if (wy0 < 0)
        wy0 = 0;
    if (wx1 >= w)
        wx1 = w - 1;
    if (wy1 >= h)
        wy1 = h - 1;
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

    key     = dev->key_on;
    digital = (dev->vxp[0x92] & 0x01) && svga;
    if (digital)
        dkey = svga->pallook[(dev->prism && (dev->key_index >= 0)) ? dev->key_index : dev->vxp[0x9c]] & 0xffffff;
    /* The picture across the window: the frame buffer from A0h-A2h, the
       captured rectangle (54h/55h, 5Ch/5Dh) spread over the window. The
       DLL sizes the capture to the window in every mode (1024x768: 221
       pixels for 441 with 50h = 2; after a full-width freeze 443 with
       50h = 1; 800x600: 346-352 for 441 with 50h = 1), so 50h's
       replication is taken as implied by that. */
    /* 96h bit 6 (AV_EnableChromaKey): the VxP's own chroma key, video
       pixels inside the AV_SetChromaRange window D8h-DDh (red low/high,
       green, blue: the order of WinTV 4.32's hidden "Configure Chroma Key"
       form) let the VGA through. Inferred; WinTV never turns it on for
       this board. */
    chroma = !!(dev->vxp[0x96] & 0x40);
    cel_capture_size(dev, &capw, &caph);
    if ((capw <= 0) || (capw > uw * 4))
        capw = uw;
    if ((caph <= 0) || (caph > uh * 4))
        caph = uh;
    fbw  = cel_fbw(dev);
    base = cel_reg24(dev, 0xa0) * cel_ppu[cel_fmt(dev)];
    for (int r = 0; r < dev->saved_h; r++) {
        uint32_t *line = &buf->line[dev->saved_y + r][dev->saved_x];
        const int v    = ((wy0 - uy0 + r) * caph) / uh;
        uint32_t  row  = base + (uint32_t) v * fbw;

        for (int c = 0; c < dev->saved_w; c++) {
            const uint8_t *p;
            int            vy, vu, vv;

            if (key && (digital ? ((line[c] & 0xffffff) != dkey) : !cel_keyed(dev, line[c])))
                continue;
            p  = cel_px(dev, row + ((wx0 - ux0 + c) * capw) / uw);
            vy = p[0];
            vu = p[1];
            vv = p[2];
            if (chroma) {
                uint32_t rgb;

                cel_yuv_rgb(vy, vu, vv, &rgb);
                if ((((rgb >> 16) & 0xff) >= dev->vxp[0xd8]) && (((rgb >> 16) & 0xff) <= dev->vxp[0xd9])
                    && (((rgb >> 8) & 0xff) >= dev->vxp[0xda]) && (((rgb >> 8) & 0xff) <= dev->vxp[0xdb])
                    && ((rgb & 0xff) >= dev->vxp[0xdc]) && ((rgb & 0xff) <= dev->vxp[0xdd]))
                    continue;
                line[c] = rgb;
            } else
                cel_yuv_rgb(vy, vu, vv, &line[c]);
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
   selects input C (04h) for the tuner, A (01h) for Ext-1 and S-Video, B
   (02h) for Ext-2 (seen). */
/* WinTV-Prism: external register 0 (index 0100h; PCVIDEO.DLL 4:007Ah,
   4:0109h): bit 7 audio on, bit 4 the tuner's sound, bit 3 the external
   input's, neither = mute (the mute and source switches); bit 6 clocks the
   volume pot one step up (bit 5 set) or down, 32 steps (the DLL's 0-100
   volume times 31/100). */
static vinput_src_t *
prism_aout_route(celeb_t *dev, double *gain)
{
    const int  r   = dev->ext[0];
    const int  mux = (dev->saa[0x0c] >> 5) & 3;
    tv_chan_t *ch;
    int        off;

    if (!(r & 0x80) || !(r & 0x18) || (dev->pot <= 0))
        return NULL;
    *gain = (dev->pot / 31.0) * (dev->pot / 31.0);
    if (r & 0x10)
        ch = tv_chanlist_find(dev->chans, TV_BAND_TV, tvtuner_freq(dev->tuner), &off);
    else if ((dev->saa[0x0e] & 0x04) && (mux < 2) && tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO))
        ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO);
    else
        ch = cel_composite(dev, mux & 1);
    return ch ? tv_chan_source(dev->chans, ch) : NULL;
}

static void
prism_ext_write(celeb_t *dev, int r, uint8_t val)
{
    r &= 15;
    if ((r == 0) && (val & 0x40) && !(dev->ext[0] & 0x40)) {
        dev->pot += (val & 0x20) ? 1 : -1;
        if (dev->pot < 0)
            dev->pot = 0;
        else if (dev->pot > 31)
            dev->pot = 31;
    }
    if ((r != 0) || ((val ^ dev->ext[0]) & 0x98))
        cel_log("WinTV-Prism: external %i = %02X (volume %i)\n", r, val, dev->pot);
    dev->ext[r] = val;
}

static vinput_src_t *
cel_aout_route(celeb_t *dev, double *gain)
{
    const int sw = dev->tea[5];
    tv_chan_t *ch;
    int        steps;
    int        off;

    *gain = 0.0;
    if (dev->prism)
        return prism_aout_route(dev, gain);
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
    else if ((sw & 0x01) && (dev->bt[5] & 0x80) && tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO))
        ch = tv_chanlist_input(dev->chans, TV_INPUT_SVIDEO); /* the S-Video source's sound on the line input */
    else
        ch = cel_composite(dev, (sw & 0x02) ? 1 : 0);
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

/* --- SmartLock PLL -------------------------------------------------------- */

/* PCVID32 (10006480h, 10006535h) clocks 56 bits into the PLL through latch
   1 (bit 3 set, bit 1 data, a rising bit 0 the clock, bit 2 with the last bit), LSB
   first from byte 0: byte 2 and bit 3 of byte 3 are N - 1, bit 2 of byte 1
   a prescaler (2, or 3 with latch 1 bit 6), the rest the gains (VCOGain,
   PhDetGain, PLLN1, PLLP2). The VxP then makes N x prescaler clocks a VGA
   line: PCVID32 asks for Divider x HRM / HRD (100067BEh). */
static void
cel_pll_clock(celeb_t *dev, uint8_t val)
{
    /* bit 3 selects the PLL (PCVID32 10006480h's argument); the DLL clocks
       other bits through the same lines with it clear (another device) */
    if (!(val & 0x08))
        return;
    dev->pll_shift = (dev->pll_shift >> 1) | ((uint64_t) ((val >> 1) & 1) << 55);
    dev->pll_bits++;
    if (val & 0x04) {
        const uint64_t w   = dev->pll_shift;
        const int      n   = (int) (((w >> 16) & 0xff) | (((w >> 24) & 0x08) << 5)) + 1;
        const int      pre = ((w >> 8) & 0x04) ? ((val & 0x40) ? 3 : 2) : 1;

        if ((dev->pll_n != n * pre) || (dev->pll_bits != 56))
            cel_log("WinTV-Celebrity: PLL %i clocks a line (word %014llX, %i bits)\n", n * pre, (unsigned long long) w, dev->pll_bits);
        dev->pll_n    = n * pre;
        dev->pll_bits = 0;
    }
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
        case 0x61: /* WinTV-Prism: event status */
            if (dev->prism)
                v = (v & 0x60) | dev->st61;
            break;
        case 0x00: /* WinTV-Prism: chip ID; PCVIDEO.DLL 49:0000 wants 2 */
            if (dev->prism)
                v = 0x02;
            break;
        case 0x01: /* WinTV-Prism: revision; the DLL takes 1 or 2 (2 guessed) */
            if (dev->prism)
                v = 0x02;
            break;
        case 0xc6:
        case 0xc7: /* WinTV-Prism: read for WinTV's "Standard" window Y and X + 4
                      (PCVIDEO.DLL 7:04FEh, 7:0526h). C7h = 8 makes the
                      Standard X 4, the value WinTV keeps in its INI; with
                      0 it was -4, which the INI does not keep */
            if (dev->prism) {
                if (r == 0xc7)
                    v = 0x08;
                cel_log("WinTV-Prism: read %02X = %02X\n", r, v);
            }
            break;
        case 0x27: /* WinTV-Prism: the clock counter, bits 7:0 */
            if (dev->prism)
                v = dev->clk_count & 0xff;
            break;
        case 0x28: /* bit 7 done, bits 2:0 the count's bits 10:8 */
            if (dev->prism)
                v = (v & 0x78) | (dev->clk_done ? 0x80 : 0x00) | ((dev->clk_count >> 8) & 7);
            break;
        case 0xd0:
        case 0xd1: /* WinTV-Prism: VxP clocks a VGA line, bits 7:0 and 10:8 */
            if (dev->prism) {
                const int n = prism_line_clocks(dev);

                v = (r == 0xd0) ? (n & 0xff) : ((v & 0xf8) | ((n >> 8) & 7));
                if (cel_log_on() >= 3)
                    cel_log("WinTV-Prism: line %i steps (step %i), read %02X = %02X\n", n,
                            prism_step(dev), r, v);
            }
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
        cel_log("%s: VxP %02X = %02X\n", dev->prism ? "WinTV-Prism" : "WinTV-Celebrity", r, val);

    switch (r) {
        case 0x61: /* WinTV-Prism: a 0 bit clears that event */
            if (dev->prism)
                dev->st61 &= val;
            break;
        case 0x14:
        case 0x15:
        case 0x16:
            if (!dev->prism)
                cel_aper_update(dev);
            break;
        case 0x28:
            /* WinTV-Prism (PCVIDEO 7:06D0h): 20h + source starts the
               counter, the source alone runs it; bit 7 then reads set and
               27h + bits 2:0 hold the memory clocks (MEM_FREQ, 66.67 MHz)
               in 256 periods of the source: bit 6 set the decoder's pixel
               clock (LLC2, 13.5 MHz: the DLL wants 13-14 MHz), clear the
               VGA's dot clock. */
            if (dev->prism) {
                if (val & 0x20)
                    dev->clk_done = 0;
                else {
                    double f = 13500000.0;

                    if (!(val & 0x40)) {
                        const svga_t *svga = svga_get_pri();

                        f = 25175000.0;
                        if (svga && (svga->clock > 0.0))
                            f = cpuclock * 4294967296.0 / svga->clock;
                        if ((f < 9000000.0) || (f > 200000000.0))
                            f = 25175000.0;
                    }
                    dev->clk_count = (uint16_t) (256.0 * 66666667.0 / f);
                    if (dev->clk_count > 0x7ff)
                        dev->clk_count = 0x7ff;
                    dev->clk_done = 1;
                    cel_log("WinTV-Prism: clock counter %s %.3f MHz = %i\n", (val & 0x40) ? "decoder" : "VGA", f / 1e6,
                            dev->clk_count);
                }
            }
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
            /* WinTV-Prism (guessed from PCVIDEO.DLL): 07h arms the host
               port, 05h starts a read of the rectangle 81h-87h (then waits
               for 61h bit 4 and reads the 7FFFh word port with REP INSW) */
            if (dev->prism) {
                if ((val & 0x03) == 0x01) {
                    int cw, ch;

                    cel_xf_setup(dev, 1);
                    cel_capture_size(dev, &cw, &ch);
                    cel_log("WinTV-Prism: host read %ix%i at %06X, capture %ix%i at %06X, pitch %i\n", dev->xf_w,
                            dev->xf_h, dev->xf_base, cw, ch, cel_reg24(dev, 0x70) * cel_ppu[cel_fmt(dev)], dev->xf_pitch);
                }
                else if (dev->xf_mode == 1)
                    dev->xf_mode = 0;
                break;
            }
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
        case 5: {
            const int     l   = port - dev->base + 2;
            const uint8_t old = dev->latch[l];

            if ((old != val) && ((l == 0) || (cel_log_on() >= 4)))
                cel_log("WinTV-Celebrity: latch %i = %02X\n", l, val);
            dev->latch[l] = val;
            if (l == 0)
                cel_key_update(dev);
            else if ((val & 0x01) && !(old & 0x01))
                cel_pll_clock(dev, val);
            break;
        }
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

/* --- WinTV-Prism: VxP202 ports, memory window, SAA7151B ---------------- */

/* The VxP202 (PCVIDEO.DLL 3.83, WTV_HardwarePresent 7:03D8h): base+0/1 a
   16-bit index that reads back (55AAh/AA55h), base+2 the data of register
   (index & FFh) (register 6 a scratch register in the test). Index 7FFFh
   makes base+2 a word port streaming the frame buffer (seg 15/17: four
   12-bit words a group). A word write of (bank << 8) | 16h before each
   frame-buffer access (AV_ReadVideoMemory 23:007Ch) gives the 32 KB memory
   window's VRAM bank in 16 KB units: taken as the index's bits 15:8. */

/* the 12-bit word a pixel slot reads as: Y in bits 7:0, two bits each of
   the U and V of its group of four in bits 11:8 (the VxP500's formats 0-2) */
static uint16_t
prism_enc(celeb_t *dev, uint32_t slot)
{
    const int      g  = slot & 3;
    const int      fl = cel_uv_signed(dev) ? 0x80 : 0x00;
    const uint8_t *p  = cel_px(dev, slot);
    int            u  = 0;
    int            v  = 0;

    for (int i = 0; i < 4; i++) {
        const uint8_t *q = cel_px(dev, slot - g + i);

        u += q[1];
        v += q[2];
    }
    u = (u / 4) ^ fl;
    v = (v / 4) ^ fl;
    return p[0] | ((((u >> (6 - 2 * g)) & 3) << 10) | (((v >> (6 - 2 * g)) & 3) << 8));
}

static uint32_t
prism_win_slot(const celeb_t *dev, uint32_t addr)
{
    return ((uint32_t) (dev->pidx >> 8) << 13) + ((addr & 0x7fff) >> 1);
}

static uint16_t
prism_win_readw(uint32_t addr, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    return prism_enc(dev, prism_win_slot(dev, addr));
}

static uint8_t
prism_win_readb(uint32_t addr, void *priv)
{
    const uint16_t w = prism_win_readw(addr & ~1, priv);

    return (addr & 1) ? (w >> 8) : (w & 0xff);
}

static uint32_t
prism_win_readl(uint32_t addr, void *priv)
{
    return prism_win_readw(addr, priv) | (prism_win_readw(addr + 2, priv) << 16);
}

static void
prism_win_writew(uint32_t addr, uint16_t val, void *priv)
{
    celeb_t       *dev  = (celeb_t *) priv;
    const uint32_t slot = prism_win_slot(dev, addr);
    uint8_t       *p    = cel_px(dev, slot);
    const int      g    = slot & 3;
    const int      fl   = cel_uv_signed(dev) ? 0x80 : 0x00;
    int            u    = p[1] ^ fl;
    int            v    = p[2] ^ fl;

    /* replace this pixel's two bits of its group's U and V */
    p[0] = val & 0xff;
    u    = (u & ~(3 << (6 - 2 * g))) | (((val >> 10) & 3) << (6 - 2 * g));
    v    = (v & ~(3 << (6 - 2 * g))) | (((val >> 8) & 3) << (6 - 2 * g));
    for (int i = 0; i < 4; i++) {
        uint8_t *q = cel_px(dev, slot - g + i);

        q[1] = u ^ fl;
        q[2] = v ^ fl;
    }
}

static void
prism_win_writeb(uint32_t addr, uint8_t val, void *priv)
{
    const uint16_t w = prism_win_readw(addr & ~1, priv);

    prism_win_writew(addr & ~1, (addr & 1) ? ((w & 0xff) | (val << 8)) : ((w & 0xff00) | val), priv);
}

static void
prism_win_writel(uint32_t addr, uint32_t val, void *priv)
{
    prism_win_writew(addr, val & 0xffff, priv);
    prism_win_writew(addr + 2, val >> 16, priv);
}

/* the word port (index 7FFFh): the host transfer set up by 80h, else
   nothing */
static uint16_t
prism_port_readw(celeb_t *dev)
{
    if (dev->xf_mode == 1)
        /* formats 0-2: 12-bit words (Y, two bits each of the group of four's
           U and V, 15:03ADh); format 3, the one WinTV copies with: Y | U << 8
           on even pixels, Y | V << 8 on odd (17:029Ah, 15:0410h) */
        return cel_xf_read(dev);
    return 0xffff;
}

static uint8_t
prism_in(uint16_t port, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;
    uint8_t  ret = 0xff;

    switch (port - dev->base) {
        case 0:
            ret = dev->pidx & 0xff;
            break;
        case 1:
            ret = dev->pidx >> 8;
            break;
        case 2:
            if ((dev->pidx & 0xff) == 0xff) {
                dev->xf_word = prism_port_readw(dev);
                ret          = dev->xf_word & 0xff;
            } else if ((dev->pidx & 0xff00) == 0x0100)
                ret = dev->ext[dev->pidx & 15];
            else
                ret = cel_vxp_read(dev, dev->pidx & 0xff);
            break;
        case 3:
            if ((dev->pidx & 0xff) == 0xff)
                ret = dev->xf_word >> 8;
            break;
        default:
            break;
    }
    if (cel_log_on() >= 4)
        cel_log("WinTV-Prism: in  %03X [%04X] = %02X\n", port, dev->pidx, ret);
    return ret;
}

static uint16_t
prism_inw(uint16_t port, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    if (port == dev->base)
        return dev->pidx;
    if ((port == dev->base + 2) && ((dev->pidx & 0xff) == 0xff))
        return prism_port_readw(dev);
    return prism_in(port, priv) | (prism_in(port + 1, priv) << 8);
}

static void
prism_out(uint16_t port, uint8_t val, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    if (cel_log_on() >= 4)
        cel_log("WinTV-Prism: out %03X [%04X] = %02X\n", port, dev->pidx, val);
    switch (port - dev->base) {
        case 0:
            dev->pidx = (dev->pidx & 0xff00) | val;
            break;
        case 1:
            dev->pidx = (dev->pidx & 0x00ff) | (val << 8);
            break;
        case 2:
            if ((dev->pidx & 0xff) == 0xff) {
                if (dev->xf_mode == 2)
                    dev->xf_half = val;
            } else if ((dev->pidx & 0xff00) == 0x0100)
                prism_ext_write(dev, dev->pidx & 0xff, val);
            else
                cel_vxp_write(dev, dev->pidx & 0xff, val);
            break;
        case 3:
            if (((dev->pidx & 0xff) == 0xff) && (dev->xf_mode == 2))
                cel_xf_write(dev, dev->xf_half | (val << 8));
            break;
        default:
            break;
    }
}

static void
prism_outw(uint16_t port, uint16_t val, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    if (port == dev->base) {
        if (cel_log_on() >= 4)
            cel_log("WinTV-Prism: index %04X\n", val);
        dev->pidx = val;
        return;
    }
    if ((port == dev->base + 2) && ((dev->pidx & 0xff) == 0xff)) {
        if (dev->xf_mode == 2)
            cel_xf_write(dev, val);
        return;
    }
    prism_out(port, val & 0xff, priv);
    prism_out(port + 1, val >> 8, priv);
}

/* port 600h: PCVIDEO writes FFh/00h there around indexes of 8000h and up
   (seg 73:0486h), for another board; only logged */
static void
prism_600_out(UNUSED(uint16_t port), uint8_t val, UNUSED(void *priv))
{
    cel_log("WinTV-Prism: port 600h = %02X\n", val);
}

/* SAA7151B (DMSD2) at 8Ah: subaddresses 00h-12h written with
   auto-increment; reading gives the status byte (Table 5): bit 6 HLCK (1 =
   unlocked), bit 5 FIDT (1 = 60 Hz), bits 2:0 CDET (0 PAL B/G, 5 NTSC-M,
   7 black and white). */
static uint8_t
prism_saa_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), void *priv)
{
    ((celeb_t *) priv)->saa_pos = 0;
    return 1;
}

static uint8_t
prism_saa_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    celeb_t *dev = (celeb_t *) priv;
    uint8_t  st  = dev->pal ? 0x00 : 0x25;

    if (!dev->signal)
        st = 0x47 | (dev->pal ? 0x00 : 0x20);
    if (cel_log_on() >= 2)
        cel_log("WinTV-Prism: SAA7151B status %02X\n", st);
    return st;
}

static uint8_t
prism_saa_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;

    if (dev->saa_pos++ == 0)
        dev->saa_sub = data;
    else {
        if (dev->saa[dev->saa_sub & 0x1f] != data)
            cel_log("WinTV-Prism: SAA7151B %02X = %02X\n", dev->saa_sub & 0x1f, data);
        dev->saa[dev->saa_sub & 0x1f] = data;
        dev->saa_sub++;
    }
    return 1;
}

/* SAA5246A teletext decoder (IVT1.0) at 22h, its I2C side as the data sheet
   (Jan. 1993) has it: R0-R10 written from a subaddress with
   auto-increment (R3, R7 and R11 do not move on), R11 the cursor data --
   the page memory at chapter R8, row R9, column R10, the column moving on
   at each access -- and R11B the device status, read instead of R11 while
   R0 bit 0 is set. A read has no subaddress. Hauppauge's WINTEXT.DLL
   (WTXT_*) works through these alone: R11B's ROM version (bits 6:2),
   page requests in R2/R3, row 25 column 8 bit 4 (PBLF, "page being looked
   for": the DLL sets it with the request, the decoder clears it once the
   page has come in) and reading rows 0-25 (rows 32 and up are the
   chapter + 4: extension packets).
   Acquisition (prism_ttx_field()): each field's teletext packets
   (vid_vbi.c, the channel's built-in pages or its .t42) are taken as the
   chip's four circuits take them from the slicer -- a page header that
   matches a chapter's request (magazine, page tens/units, subcode digits,
   each with its DO CARE bit; HOLD set) starts that page: the chapter is
   erased if C4 says so, row 0 gets the header (column 7 alpha white), row
   25 columns 0-7 the page number, subcode and control bits as Table 1
   lays them out, column 8 the magazine with FOUND (bit 4) clear and column
   9 PBLF clear; rows 1-23 of that magazine then go into the chapter until
   the next header of the magazine (of any magazine with C11, serial mode)
   ends the page. While a chapter still looks for its page every header
   rolls through row 0 (column 7 alpha green), and the time (columns
   32-39) rolls always. 7-bit mode drops characters with a parity error.
   R11B: video present and locked (bit 0) when the source has a signal,
   teletext data (bit 1) when the field carried packets, 525 lines (bit 7)
   on the NTSC plan, ROM 0 (SAA5246AP/E, West European). Our sources carry
   teletext on 625-line channels only. */
#define TTX_COLS 40

static void
prism_ttx_power(celeb_t *dev)
{
    memset(dev->ttx_reg, 0, sizeof(dev->ttx_reg));
    dev->ttx_reg[1] = dev->ttx_reg[5] = dev->ttx_reg[6] = 0x03;
    memset(dev->ttx_mem, 0x20, sizeof(dev->ttx_mem));
    dev->ttx_mem[0][0][7] = 0x07; /* alpha white, the page on hold */
    dev->ttx_sub = 0;
    dev->ttx_pos = 0;
    memset(dev->ttx_req, 0, sizeof(dev->ttx_req));
    memset(dev->ttx_cap, 0, sizeof(dev->ttx_cap));
    dev->ttx_reqd = 0;
    dev->ttx_dq   = 0;
}

static uint8_t *
prism_ttx_cursor(celeb_t *dev)
{
    const int row = dev->ttx_reg[9] & 0x1f;
    const int col = dev->ttx_reg[10] & 0x3f;

    return &dev->ttx_mem[dev->ttx_reg[8] & 7][row][(col < TTX_COLS) ? col : (TTX_COLS - 1)];
}

static void
prism_ttx_advance(celeb_t *dev)
{
    int col = (dev->ttx_reg[10] & 0x3f) + 1;

    if (col >= TTX_COLS) {
        col = 0;
        dev->ttx_reg[9] = (dev->ttx_reg[9] & 0xe0) | ((dev->ttx_reg[9] + 1) & 0x1f);
    }
    dev->ttx_reg[10] = (dev->ttx_reg[10] & 0xc0) | col;
}

static uint8_t
prism_ttx_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), void *priv)
{
    ((celeb_t *) priv)->ttx_pos = 0;
    return 1;
}

static uint8_t
prism_ttx_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    celeb_t *dev = (celeb_t *) priv;
    uint8_t  v;

    if (dev->ttx_reg[0] & 0x01) {
        v = (dev->pal ? 0x00 : 0x80) | (dev->ttx_dq ? 0x02 : 0x00) | (dev->signal ? 0x01 : 0x00);
        if (cel_log_on() >= 2)
            cel_log("WinTV-Prism: SAA5246A status %02X\n", v);
    } else {
        v = *prism_ttx_cursor(dev);
        prism_ttx_advance(dev);
    }
    return v;
}

static uint8_t
prism_ttx_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    celeb_t *dev = (celeb_t *) priv;
    uint8_t  r;

    if (dev->ttx_pos++ == 0) {
        dev->ttx_sub = data & 0x0f;
        return 1;
    }
    r = dev->ttx_sub;
    if (r > 11)
        return 1;
    if (r == 11) { /* cursor data: into the page memory */
        *prism_ttx_cursor(dev) = data;
        prism_ttx_advance(dev);
        return 1;
    }
    if (r == 3) { /* page request data, column by column (SC2-SC0) */
        const int circ = (dev->ttx_reg[2] >> 4) & 7;
        const int col  = dev->ttx_reg[2] & 7;

        if (col < 7) {
            dev->ttx_req[circ][col] = data & 0x1f;
            dev->ttx_reqd |= 1 << circ;
            dev->ttx_cap[circ] = 0; /* a new request: look again */
        }
        dev->ttx_reg[2] = (dev->ttx_reg[2] & 0xf8) | ((col + 1) & 7);
        if (cel_log_on() >= 2)
            cel_log("WinTV-Prism: SAA5246A circuit %i request column %i = %02X\n", circ, col, data);
        return 1;
    }
    if ((cel_log_on() >= 2) || ((cel_log_on() >= 1) && (dev->ttx_reg[r] != data)))
        cel_log("WinTV-Prism: SAA5246A R%i = %02X\n", r, data);
    dev->ttx_reg[r] = data;
    if ((r == 8) && (data & 0x08)) { /* CLEAR MEM., self-resetting */
        memset(dev->ttx_mem[data & 7], 0x20, 24 * sizeof(dev->ttx_mem[0][0]));
        dev->ttx_reg[8] &= ~0x08;
    }
    if ((r != 7) && (r != 11))
        dev->ttx_sub++;
    return 1;
}

/* A received character into the page memory: 7 bits with odd parity
   (a parity error leaves the old one), or 8 bits in 8-bit mode (R1 bit 6). */
static void
prism_ttx_char(celeb_t *dev, uint8_t *dst, uint8_t c)
{
    if (dev->ttx_reg[1] & 0x40)
        *dst = c;
    else if (vbi_odd_parity(c) == c)
        *dst = c & 0x7f;
}

static void
prism_ttx_packet(celeb_t *dev, const uint8_t *p)
{
    const int a0 = vbi_unham84(p[0]);
    const int a1 = vbi_unham84(p[1]);
    int       mag;
    int       row;

    if ((a0 < 0) || (a1 < 0))
        return;
    mag = a0 & 7;
    row = (a0 >> 3) | (a1 << 1);

    if (row == 0) {
        int c[8];
        int serial;
        int pu;
        int pt;

        for (int i = 0; i < 8; i++) {
            if ((c[i] = vbi_unham84(p[2 + i])) < 0)
                return;
        }
        pu     = c[0];
        pt     = c[1];
        serial = c[7] & 1; /* C11 */
        for (int ch = 0; ch < 8; ch++) {
            if (dev->ttx_cap[ch] && (serial || ((dev->ttx_cap[ch] - 1) == mag)))
                dev->ttx_cap[ch] = 0; /* the page is complete */
        }
        for (int ch = 0; ch < 8; ch++) {
            const uint8_t *rq = dev->ttx_req[ch];
            uint8_t      (*m)[40] = dev->ttx_mem[ch];
            int            match;

            if (!(dev->ttx_reqd & (1 << ch)))
                continue;
            match = (!(rq[0] & 0x10) || ((rq[0] & 7) == mag)) && (!(rq[1] & 0x10) || ((rq[1] & 0x0f) == pt)) &&
                    (!(rq[2] & 0x10) || ((rq[2] & 0x0f) == pu)) &&
                    (!(rq[3] & 0x10) || ((rq[3] & 0x03) == (c[5] & 0x03))) && /* hours tens: S4 */
                    (!(rq[4] & 0x10) || ((rq[4] & 0x0f) == c[4])) &&          /* hours units: S3 */
                    (!(rq[5] & 0x10) || ((rq[5] & 0x07) == (c[3] & 0x07))) && /* minutes tens: S2 */
                    (!(rq[6] & 0x10) || ((rq[6] & 0x0f) == c[2]));            /* minutes units: S1 */
            if (match && (rq[0] & 0x08)) {
                if (c[3] & 0x08) /* C4: erase page */
                    memset(&m[1][0], 0x20, 24 * 40);
                for (int i = 0; i < 32; i++)
                    prism_ttx_char(dev, &m[0][8 + i], p[10 + i]);
                m[0][7] = 0x07;
                for (int i = 0; i < 8; i++)
                    m[25][i] = (uint8_t) c[i];
                m[25][8] = (uint8_t) mag; /* FOUND (bit 4) low: found */
                m[25][9] = 0x00;          /* PBLF clear */
                if (!dev->ttx_cap[ch])
                    cel_log("WinTV-Prism: SAA5246A chapter %i takes page %i%X%X\n", ch, mag ? mag : 8, pt, pu);
                dev->ttx_cap[ch] = (uint8_t) (mag + 1);
            } else if (!(dev->ttx_reg[0] & 0x08)) { /* DISABLE HDR ROLL clear */
                if ((m[25][8] & 0x10) || (m[25][9] & 0x20)) { /* still looking: the rolling header */
                    for (int i = 0; i < 24; i++)
                        prism_ttx_char(dev, &m[0][8 + i], p[10 + i]);
                    m[0][7] = 0x02;
                }
                for (int i = 24; i < 32; i++) /* the time rolls always */
                    prism_ttx_char(dev, &m[0][8 + i], p[10 + i]);
            }
        }
        return;
    }
    if (row > 23)
        return; /* X/24 and the extension packets are not taken */
    for (int ch = 0; ch < 8; ch++) {
        if (dev->ttx_cap[ch] && ((dev->ttx_cap[ch] - 1) == mag)) {
            for (int i = 0; i < 40; i++)
                prism_ttx_char(dev, &dev->ttx_mem[ch][row][i], p[2 + i]);
        }
    }
}

/* The field's teletext packets, as the slicer hands them over. */
static void
prism_ttx_field(celeb_t *dev)
{
    const vinput_vbi_t *vbi = vinput_vbi(dev->vin);

    dev->ttx_dq = dev->signal && (vbi->ttx_n > 0);
    if (!dev->ttx_dq || (dev->ttx_reg[1] & 0x20)) /* ACQ off */
        return;
    for (int i = 0; i < vbi->ttx_n; i++)
        prism_ttx_packet(dev, vbi->ttx[i]);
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
    dev->pll_shift = 0;
    dev->pll_n     = 0;
    dev->tea[5]   = 0x80;
    dev->latch[0] = dev->latch[1] = 0;
    dev->idx      = 0;
    dev->xf_mode  = 0;
    if (dev->prism) {
        /* the analogue key's lower limits off: without the digital key
           (92h bit 0) the whole window shows video */
        dev->latch[0] = 0x1c;
        dev->pidx     = 0;
        dev->clk_done = 0;
        memset(dev->saa, 0, sizeof(dev->saa));
        prism_ttx_power(dev);
    }
    cel_aper_update(dev);
    cel_key_update(dev);
    tvtuner_reset(dev->tuner);
}

static void *
cel_init(const device_t *info)
{
    celeb_t  *dev  = calloc(1, sizeof(celeb_t));
    const int plan = device_get_config_int("tv_plan");
    void     *bus;

    dev->prism = info->local;
    dev->base  = device_get_config_hex16("base");
    dev->plan = (plan > 0) ? (plan - 1) : TV_PLAN_NTSC_CABLE;
    dev->pal  = (dev->plan != TV_PLAN_NTSC_AIR) && (dev->plan != TV_PLAN_NTSC_CABLE);
    dev->adj_x  = device_get_config_int("align_x");
    dev->adj_y  = device_get_config_int("align_y");
    dev->xscale = device_get_config_int("xscale");
    dev->key_on = device_get_config_int("key_on");

    dev->vram  = calloc(CEL_VRAM_PIX, 3);
    dev->frame = calloc(720 * 576, 2);
    dev->pframe = calloc(720 * 576, 2);
    for (int i = 0; i < CEL_VRAM_PIX; i++) {
        dev->vram[i * 3]     = 16;
        dev->vram[i * 3 + 1] = 128;
        dev->vram[i * 3 + 2] = 128;
    }
    for (int i = 0; i < 720 * 576; i++) {
        dev->frame[i * 2]     = 16;
        dev->frame[i * 2 + 1] = 128;
    }
    memcpy(dev->pframe, dev->frame, 720 * 576 * 2);

    dev->vin  = vinput_init_port(dev->pal);
    dev->snow  = vinput_src_open("snow:", dev->pal);
    dev->chans = tv_chanlist_load(device_get_config_string("tv_channels"), dev->plan, dev->pal);
    dev->aout  = device_get_config_int("tv_audio_out");
    if (dev->aout != CEL_AOUT_NONE)
        dev->snd = sound_source_add_stream(I_NORMAL, cel_aout_get_buffer, dev);

    dev->i2c_gpio = i2c_gpio_init(dev->prism ? "wintv_prism_i2c" : "wintv_celebrity_i2c");
    bus           = i2c_gpio_get_bus(dev->i2c_gpio);
    dev->tuner    = tvtuner_init(bus, 0x61, dev->pal ? TUNER_PHILIPS_FI1216 : TUNER_PHILIPS_FI1236);
    i2c_sethandler(bus, 0x40, 1, cel_tea_start, cel_tea_read, cel_tea_write, cel_tea_stop, dev);
    if (dev->prism) {
        i2c_sethandler(bus, 0x45, 1, prism_saa_start, prism_saa_read, prism_saa_write, cel_tea_stop, dev);
        i2c_sethandler(bus, 0x11, 1, prism_ttx_start, prism_ttx_read, prism_ttx_write, cel_tea_stop, dev);
    } else
        i2c_sethandler(bus, 0x24, 1, cel_dac_start, cel_tea_read, cel_dac_write, cel_tea_stop, dev);

    mem_mapping_add(&dev->aper, 0, 0, cel_aper_readb, cel_aper_readw, cel_aper_readl, cel_aper_writeb, cel_aper_writew,
                    cel_aper_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->aper);
    if (dev->prism) {
        io_sethandler(dev->base, 4, prism_in, prism_inw, NULL, prism_out, prism_outw, NULL, dev);
        io_sethandler(0x600, 1, NULL, NULL, NULL, prism_600_out, NULL, NULL, dev);
        dev->win_addr = (uint32_t) device_get_config_hex20("mem") & 0xff800;
        mem_mapping_add(&dev->win, dev->win_addr, 0x8000, prism_win_readb, prism_win_readw, prism_win_readl,
                        prism_win_writeb, prism_win_writew, prism_win_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
        dev->key_index = device_get_config_int("key_index");
    } else
        io_sethandler(dev->base - 6, 8, cel_in, NULL, NULL, cel_out, NULL, NULL, dev);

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
    if (dev->prism) {
        i2c_removehandler(bus, 0x45, 1, prism_saa_start, prism_saa_read, prism_saa_write, cel_tea_stop, dev);
        i2c_removehandler(bus, 0x11, 1, prism_ttx_start, prism_ttx_read, prism_ttx_write, cel_tea_stop, dev);
    } else
        i2c_removehandler(bus, 0x24, 1, cel_dac_start, cel_tea_read, cel_dac_write, cel_tea_stop, dev);
    tvtuner_close(dev->tuner);
    tv_chanlist_close(dev->chans);
    vinput_src_close(dev->snow);
    i2c_gpio_close(dev->i2c_gpio);
    vinput_close(dev->vin);
    free(dev->saved);
    free(dev->frame);
    free(dev->pframe);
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
            { .description = "PAL D/K (China: DS-1 to DS-68)",          .value = TV_PLAN_PAL_DK_CN + 1 },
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
        .name           = "align_x",
        .description    = "Window alignment trim, horizontal (pixels)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { .min = -256, .max = 256, .step = 1 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "align_y",
        .description    = "Window alignment trim, vertical (lines)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 0,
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
            { .description = "From the SmartLock PLL", .value = 0 },
            { .description = "1",                      .value = 1 },
            { .description = "2",                      .value = 2 },
            { .description = "3",                      .value = 3 },
            { .description = ""                                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "key_on",
        .description    = "Colour key (video only where the VGA picture is within the key limits)",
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

static const device_config_t prism_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x500,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "500h", .value = 0x500 },
            { .description = "510h", .value = 0x510 },
            { .description = "520h", .value = 0x520 },
            { .description = "530h", .value = 0x530 },
            { .description = "300h", .value = 0x300 },
            { .description = "310h", .value = 0x310 },
            { .description = "320h", .value = 0x320 },
            { .description = "330h", .value = 0x330 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "mem",
        .description    = "Memory window",
        .type           = CONFIG_HEX20,
        .default_string = NULL,
        .default_int    = 0xc8000,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "C800h", .value = 0xc8000 },
            { .description = "D000h", .value = 0xd0000 },
            { .description = "D800h", .value = 0xd8000 },
            { .description = "E000h", .value = 0xe0000 },
            { .description = ""                        }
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
        .default_int    = TV_PLAN_PAL_BG + 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "The tuner's own (NTSC cable)",            .value = 0 },
            { .description = "PAL B/G (Western Europe: E2-E69, S1-S41)", .value = TV_PLAN_PAL_BG + 1 },
            { .description = "PAL I (UK, Ireland: 21-69)",              .value = TV_PLAN_PAL_I + 1 },
            { .description = "PAL D/K (Eastern Europe: R1-R12, 21-69)", .value = TV_PLAN_PAL_DK + 1 },
            { .description = "PAL D/K (China: DS-1 to DS-68)",          .value = TV_PLAN_PAL_DK_CN + 1 },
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
        .name           = "align_x",
        .description    = "Window alignment trim, horizontal (pixels)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { .min = -256, .max = 256, .step = 1 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "align_y",
        .description    = "Window alignment trim, vertical (lines)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 0,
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
            { .description = "From the SmartLock PLL", .value = 0 },
            { .description = "1",                      .value = 1 },
            { .description = "2",                      .value = 2 },
            { .description = "3",                      .value = 3 },
            { .description = ""                                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "key_on",
        .description    = "Colour key (video only where the VGA picture is within the key limits)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "key_index",
        .description    = "Digital key: VGA palette index (-1: the VxP's 9Ch)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = -1,
        .file_filter    = NULL,
        .spinner        = { .min = -1, .max = 255, .step = 1 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t wintv_prism_device = {
    .name          = "Hauppauge WinTV-Prism (ISA, VxP202)",
    .internal_name = "wintv_prism",
    .flags         = DEVICE_ISA16,
    .local         = 1,
    .init          = cel_init,
    .close         = cel_close,
    .reset         = cel_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = prism_config
};
