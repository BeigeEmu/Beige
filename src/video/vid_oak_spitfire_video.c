/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Oak Spitfire family: the video side -- the multimedia port that
 *          takes the board's SAA7110A/SAA7111 into the frame buffer and the
 *          hardware window that shows it -- and the TV parts on the I2C bus.
 *
 *          The 64111 has no register book: what is here was read out of
 *          Oak's Windows 3.1 drivers (OAKVGA.DRV 2.403, whose escape
 *          services OAKCAP.DRV and the DCI provider call) and checked
 *          against what they write. Memory mapped, all of it:
 *
 *          Capture port 0 (port 1 at A8h-AFh has nothing on it here):
 *            9Ch-9Eh  buffer address, in dwords
 *            9Fh      line pitch, in units of 16 bytes
 *            A0h-A2h  width - 1 (bits 11:0) and height - 1 (23:12)
 *            A3h      bit 0 capture on, 2:1 horizontal and 4:3 vertical
 *                     decimation (1, 2, 4, 8)
 *          Video windows 0 (B0h-BFh) and 1 (C0h-CFh), shown over the
 *          graphics where those have the colour key:
 *            +0, +2   left, top
 *            +4       width - 1;  +6  (height - 1) XOR 7FFh
 *            +8..+A   start address, in quadwords;  +B  pitch, 16 bytes
 *            +C..+E   bits 8:0 the horizontal and 20:12 the vertical
 *                     source step in 1/512 (0 = 1:1; windows only scale
 *                     up), bit 23 window on
 *            +F       quadwords fetched per line
 *          D0h-D2h / D4h-D6h the windows' colour keys, D3h the pixel format
 *          (90h UYVY, 98h YUY2, B0h YV12, 20h 5:6:5).
 *          The 64107 book's window (80h-87h, 96h bit 0) is not what these
 *          drivers use on the 64111; 80h-94h are the hardware cursor's.
 *
 *          Extended I/O: A0h the video interrupt, C8h-CFh indexed 16-bit
 *          registers (see below). BEIGE_SPITFIRE_LOG=3 logs every write.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/i2c.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv.h>
#include <beige/vid_tv_i2c.h>
#include <beige/debug_cmd.h>
#include <beige/plat_unused.h>
#include "vid_oak_spitfire.h"

#define MM16(o) ((uint16_t) (spf->mm[(o)] | (spf->mm[(o) + 1] << 8)))
#define MM24(o) ((uint32_t) (spf->mm[(o)] | (spf->mm[(o) + 1] << 8) | (spf->mm[(o) + 2] << 16)))

typedef struct spitfire_win_t {
    int      ena;
    int      x, y, w, h;
    uint32_t addr;
    int      pitch;
    int      fetch; /* source pixels a line */
    int      hstep, vstep;
    int      keymode; /* SPITFIRE_KEY_* */
    int      srckey;  /* the key is on the video's pixels, not the graphics' */
    uint32_t key;
} spitfire_win_t;

/* How a window is keyed, from its control bits (OAKDD32's UpdateOverlay, the
   1997 Win95 one and GM6431's alike, and OAKVGA.DRV 2.403): bit 22 (BEh bit 6)
   is set with DDOVER_KEYDESTOVERRIDE, the key in D0h-D2h: the window shows only
   where the graphics pixel equals the key. Bit 10 (BDh bit 2) is set instead
   when the key's low and high values differ: D0h-D2h then hold the top four
   bits of each channel, the low key in bits 11:0 (R 11:8, G 7:4, B 3:0) and
   the high in 23:12. Bit 11 (BDh bit 3) goes with DDOVER_KEYSRCOVERRIDE, a key
   on the video's own pixels, together with bit 22 or 10 for the way it is
   compared: the pixels that match are not shown. The key is then in RGB, for a
   YUV window too: OAKDD32 converts the YUV key first (spitfire_yuv_key), so the
   compare is taken to come after the chip's own conversion (inferred from the
   driver; no book).
   With none of them the window is shown over whatever the graphics hold: MCI's
   Indeo playback on the 64111 sets only bit 23. Every UpdateOverlay rewrites
   bits 22:16 and clears them; Windows 3.1's OAKVGA.DRV always sets bit 22. */
enum {
    SPITFIRE_KEY_NONE = 0,
    SPITFIRE_KEY_EQUAL,
    SPITFIRE_KEY_RANGE
};

static void
spitfire_win_get(spitfire_t *spf, int n, spitfire_win_t *win)
{
    const int      b    = 0xb0 + (n << 4);
    const uint32_t ctl  = MM24(b + 0x0c);
    const int      warp = (spf->chip == SPITFIRE_64317);

    win->ena   = !!(ctl & 0x800000);
    win->x     = (int16_t) MM16(b);
    /* With 24 and 32 bpp graphics the 64317 shows a window three pixels before
       its register: OAKDD32 (GM6431), on chips from 217h up and only at those
       depths, adds three to the left edge (or, at the screen's edge, to the
       width and the source's start). */
    if (warp && (spf->svga.bpp >= 24))
        win->x -= 3;
    win->y     = (int16_t) MM16(b + 2);
    win->w     = (MM16(b + 4) & 0xfff) + 1;
    win->h     = ((MM16(b + 6) ^ 0x7ff) & 0x7ff) + 1;
    win->addr  = MM24(b + 8) << 3;
    /* OAKVGA.DRV doubles the pitch and takes one off the fetch count on chips
       after the 64112 */
    win->pitch = spf->mm[b + 0x0b] * (warp ? 8 : 16);
    win->fetch = (spf->mm[b + 0x0f] + (warp ? 1 : 0)) * 4;
    if ((spf->mm[0xd3] & 0xf8) == 0xb0)
        win->fetch <<= 1; /* YV12: a quadword is 8 pixels of luma */
    win->hstep = ctl & 0x1ff;
    win->vstep = (ctl >> 12) & 0x1ff;
    if (!win->hstep)
        win->hstep = 512;
    if (!win->vstep)
        win->vstep = 512;
    win->key = MM24(0xd0 + (n << 2));
    win->srckey = !!(ctl & 0x800);
    if (ctl & 0x400)
        win->keymode = SPITFIRE_KEY_RANGE;
    else if (ctl & 0x400000)
        win->keymode = SPITFIRE_KEY_EQUAL;
    else
        win->keymode = SPITFIRE_KEY_NONE;
}

/* A key range: each channel's top four bits between the low and the high
   key's (see above). */
static int
spitfire_key_range(uint32_t pix, uint32_t key)
{
    for (int c = 0; c < 3; c++) {
        const int v  = (pix >> (20 - c * 8)) & 0x0f;
        const int lo = (key >> (8 - c * 4)) & 0x0f;
        const int hi = (key >> (20 - c * 4)) & 0x0f;

        if ((v < lo) || (v > hi))
            return 0;
    }
    return 1;
}

/* A YUV pixel as the source key sees it: OAKDD32's own sums for the key, so
   that a pixel of the key's colour gives the key's exact value. */
static uint32_t
spitfire_yuv_key(int y, int u, int v)
{
    const int a = (149 * y) / 64;
    int       r = (a + (51 * v) / 16 - 445) / 2;
    int       g = (a - (25 * u) / 32 - (13 * v) / 8 + 271) / 2;
    int       b = (a + (129 * u) / 32 - 553) / 2;

    r = (r < 0) ? 0 : ((r > 255) ? 255 : r);
    g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    b = (b < 0) ? 0 : ((b > 255) ? 255 : b);
    return (r << 16) | (g << 8) | b;
}

/* A 16-bit pixel as the source key sees it: OAKDD32 makes the key from 5:5:5,
   the low three bits of each channel 0, on every chip. */
static uint32_t
spitfire_rgb_key(uint16_t c)
{
    return ((uint32_t) (c & 0x7c00) << 9) | ((uint32_t) (c & 0x03e0) << 6) | ((uint32_t) (c & 0x001f) << 3);
}

static void
spitfire_video_update(spitfire_t *spf)
{
    svga_t *svga = &spf->svga;
    int     top  = 0x7fff;
    int     bot  = -0x8000;

    for (int n = 0; n < 2; n++) {
        spitfire_win_t win;

        spitfire_win_get(spf, n, &win);
        if (!win.ena)
            continue;
        if (win.y < top)
            top = win.y;
        if (win.y + win.h > bot)
            bot = win.y + win.h;
    }
    if (bot > top) {
        svga->overlay.ena       = 1;
        svga->overlay.x         = 0;
        svga->overlay.y         = (top < 0) ? 0 : top;
        svga->overlay.yoff      = 0;
        svga->overlay.xoff      = 0;
        svga->overlay.cur_ysize = bot - svga->overlay.y;
        svga->overlay.cur_xsize = 0;
    } else
        svga->overlay.ena = 0;
}

void
spitfire_video_mm_write(spitfire_t *spf, uint8_t addr, uint8_t val)
{
    const uint8_t old = spf->mm[addr];

    spf->vid_regs[addr] = val;
    spf->mm[addr]       = val;
    if ((addr >= 0xb0) && (addr <= 0xcf)) {
        spitfire_video_update(spf);
        if (((addr & 0x0f) == 0x0e) && (val & 0x80) && !(old & 0x80)) {
            spitfire_win_t win;

            spitfire_win_get(spf, (addr >> 4) == 0x0c, &win);
            spitfire_log(1, "Spitfire: video window %d on: %d,%d %dx%d from %06x pitch %d, %d pixels a line, steps %d/%d, "
                            "key %06x format %02x\n",
                         (addr >> 4) == 0x0c, win.x, win.y, win.w, win.h, win.addr, win.pitch, win.fetch, win.hstep,
                         win.vstep, win.key, spf->mm[0xd3]);
        }
    }
    if ((addr == 0xa3) && (val & 1) && !(old & 1))
        spitfire_log(1, "Spitfire: capture on: %dx%d at %06x pitch %d, A3h %02x, format %02x\n",
                     (MM24(0xa0) & 0xfff) + 1, ((MM24(0xa0) >> 12) & 0xfff) + 1, MM24(0x9c) << 2, spf->mm[0x9f] * 16,
                     val, spf->mm[0xd3]);
}

uint8_t
spitfire_video_mm_read(spitfire_t *spf, uint8_t addr)
{
    if (addr == 0x95) {
        /* bit 0 MMVRSETn (low in the decoder's vertical reset: taken as the
           display's blanking), bit 1 the field the decoder sends now */
        uint8_t ret = spf->mm[0x95] & 0xc0;

        if (spf->cap_field)
            ret |= 0x02;
        if (spf->svga.dispon)
            ret |= 0x01;
        return ret;
    }
    if ((addr == 0xfe) || (addr == 0xff)) {
        /* The scan line counter, read as a word: bits 10:0 the line the CRTC
           is on (Oak's Win 3.1 OAKVGA.DRV compares it with a blit's rows),
           bit 15 the vertical retrace (OAKDD32.DLL's retrace wait for chips up
           to 112h polls only this; it never ends without it). */
        const svga_t  *svga = &spf->svga;
        const int      ret  = spf->core ? vgacore_vretrace(&spf->svga) : !!(svga->cgastat & 0x08);
        const uint16_t w    = (svga->vc & 0x7ff) | (ret ? 0x8000 : 0);
        return (addr == 0xfe) ? (w & 0xff) : (w >> 8);
    }
    return spf->mm[addr];
}

/* The 64111's indexed video registers. Only what OAKCAP.DRV reads is known:
   181h and 182h (10 bits) are counts of the decoder's line and field, from
   which it takes the capture size as ((181h - 184h low) / 2) & ~7 by
   182h - 184h high; 184h it also uses as a scratch register to see that the
   registers are there. The rest is a store. */
void
spitfire_vx_write(spitfire_t *spf, uint16_t idx, uint16_t val)
{
    spitfire_log(3, "Spitfire: VX%03x <- %04x\n", idx, val);
    spf->vx[idx & 0x3ff] = val;
}

uint16_t
spitfire_vx_read(spitfire_t *spf, uint16_t idx)
{
    uint16_t ret = spf->vx[idx & 0x3ff];

    switch (idx) {
        case 0x181:
            ret = (uint16_t) (vinput_width(spf->vin) + (spf->vx[0x184] & 0xff));
            break;
        case 0x182:
            ret = (uint16_t) (vinput_field_lines(spf->vin) + (spf->vx[0x184] >> 8));
            break;
        default:
            break;
    }
    spitfire_log(3, "Spitfire: VX%03x -> %04x\n", idx, ret);
    return ret;
}

/* Extended I/O A0h, the video port's interrupt: OAKCAP.DRV turns it on with
   |= 38h, off with &= D8h and answers it with 18h. Taken as bit 5 the enable
   and bits 4:3 the events, cleared by writing 1 (a guess). */
void
spitfire_video_xio_a0_write(spitfire_t *spf, uint8_t val)
{
    uint8_t st = spf->xio_raw[0xa0] & 0x18;

    st &= ~(val & 0x18);
    spf->xio_raw[0xa0] = (val & ~0x18) | st;
    spitfire_update_irq(spf);
}

static inline uint32_t
yuv_rgb(int y, int u, int v)
{
    const int c = (y - 16) * 298;
    const int d = u - 128;
    const int e = v - 128;
    int       r = (c + 409 * e + 128) >> 8;
    int       g = (c - 100 * d - 208 * e + 128) >> 8;
    int       b = (c + 516 * d + 128) >> 8;

    r = (r < 0) ? 0 : ((r > 255) ? 255 : r);
    g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    b = (b < 0) ? 0 : ((b > 255) ? 255 : b);
    return (r << 16) | (g << 8) | b;
}

/* The graphics pixel the key is compared with, as the screen shows it. */
static uint32_t
spitfire_key_colour(svga_t *svga, uint32_t key)
{
    switch (svga->bpp) {
        case 15:
            return video_15to32[key & 0x7fff];
        case 16:
            return video_16to32[key & 0xffff];
        case 24:
        case 32:
            return key & 0xffffff;
        default:
            return svga->pallook[key & 0xff];
    }
}

int
spitfire_windows_on(spitfire_t *spf, int line, int *keyed)
{
    int on = 0;

    for (int n = 0; n < 2; n++) {
        spitfire_win_t win;

        spitfire_win_get(spf, n, &win);
        if (!win.ena || (line < win.y) || (line >= (win.y + win.h)))
            continue;
        on = 1;
        if ((win.keymode == SPITFIRE_KEY_EQUAL) && !win.srckey)
            *keyed = 1;
    }
    return on;
}

void
spitfire_windows_line(spitfire_t *spf, int line, uint32_t *p, const uint16_t *idx, int w)
{
    svga_t        *svga = &spf->svga;
    const uint32_t mask = svga->vram_mask;
    const uint8_t  fmt  = spf->mm[0xd3];

    for (int n = 0; n < 2; n++) {
        spitfire_win_t win;
        uint32_t       addr;
        uint32_t       keyc;
        int            row;

        spitfire_win_get(spf, n, &win);
        row = line - win.y;
        if (!win.ena || (row < 0) || (row >= win.h))
            continue;
        addr = win.addr + (uint32_t) ((row * win.vstep) >> 9) * win.pitch;
        keyc = spitfire_key_colour(svga, win.key) & 0xffffff;

        for (int i = 0; i < win.w; i++) {
            const int x  = win.x + i;
            int       sx = (i * win.hstep) >> 9;
            uint32_t  a;
            uint32_t  c;
            uint32_t  k;
            int       yy;
            int       uu;
            int       vv;

            if ((x < 0) || (x >= w))
                continue;
            if (!win.srckey && (win.keymode == SPITFIRE_KEY_EQUAL) && (idx ? (idx[x] != (win.key & 0xff)) : ((p[x] & 0xffffff) != keyc)))
                continue;
            if (!win.srckey && (win.keymode == SPITFIRE_KEY_RANGE) && !spitfire_key_range(p[x], win.key))
                continue;
            if (sx >= win.fetch)
                sx = win.fetch - 1;
            if (sx < 0)
                continue;
            if ((fmt & 0xf8) == 0x20) {
                /* 5:6:5; 5:5:5 on the 64317 (OAKDD32 gives its RGB overlay
                   surfaces the 7C00h/3E0h/1Fh masks above chip 112h,
                   F800h/7E0h/1Fh up to it) */
                a = addr + sx * 2;
                a = svga->vram[a & mask] | (svga->vram[(a + 1) & mask] << 8);
                c = (spf->chip == SPITFIRE_64317) ? video_15to32[a & 0x7fff] : video_16to32[a];
                k = spitfire_rgb_key((uint16_t) a);
            } else {
                switch (fmt & 0xf8) {
                    case 0x98: /* YUY2: Y0 U Y1 V */
                        a  = addr + (sx >> 1) * 4;
                        yy = svga->vram[(a + ((sx & 1) << 1)) & mask];
                        uu = svga->vram[(a + 1) & mask];
                        vv = svga->vram[(a + 3) & mask];
                        break;
                    case 0xb0: /* YV12 */
                        yy = svga->vram[(addr + sx) & mask];
                        if (spf->chip == SPITFIRE_64317) {
                            /* OAKDD32 (chips above 112h) puts the chroma planes'
                               addresses in quadwords at 1B8h/1C8h: bits 31:16 the V
                               plane's, 15:0 the U plane's, their bits 19:16 in
                               1BCh/1CCh bits 7:4 (V) and 3:0 (U); the planes'
                               pitch is half the luma's */
                            const int      h  = 0xb8 + (n << 4);
                            const uint32_t d0 = spf->mm_hi[h] | (spf->mm_hi[h + 1] << 8) | (spf->mm_hi[h + 2] << 16) |
                                                ((uint32_t) spf->mm_hi[h + 3] << 24);
                            const uint8_t  d1 = spf->mm_hi[h + 4];
                            const uint32_t va = (((d0 >> 16) & 0xffff) | ((uint32_t) (d1 >> 4) << 16)) << 3;
                            const uint32_t ua = ((d0 & 0xffff) | ((uint32_t) (d1 & 0x0f) << 16)) << 3;
                            const uint32_t co = (uint32_t) (((row * win.vstep) >> 9) >> 1) * (win.pitch >> 1) + (sx >> 1);

                            uu = svga->vram[(ua + co) & mask];
                            vv = svga->vram[(va + co) & mask];
                        } else { /* the 64111's planes' places are not known: luma only */
                            uu = 128;
                            vv = 128;
                        }
                        break;
                    default: /* 90h, UYVY: U Y0 V Y1 */
                        a  = addr + (sx >> 1) * 4;
                        yy = svga->vram[(a + 1 + ((sx & 1) << 1)) & mask];
                        uu = svga->vram[a & mask];
                        vv = svga->vram[(a + 2) & mask];
                        break;
                }
                c = yuv_rgb(yy, uu, vv);
                k = win.srckey ? spitfire_yuv_key(yy, uu, vv) : 0;
            }
            if (win.srckey && (((win.keymode == SPITFIRE_KEY_EQUAL) && (k == win.key)) ||
                               ((win.keymode == SPITFIRE_KEY_RANGE) && spitfire_key_range(k, win.key))))
                continue;
            p[x] = c;
        }
    }
}

void
spitfire_overlay_draw(svga_t *svga, int displine)
{
    if ((displine < 0) || !svga->monitor->target_buffer)
        return;
    spitfire_windows_line((spitfire_t *) svga->priv, displine - svga->y_add,
                          &((uint32_t *) svga->monitor->target_buffer->line[displine])[svga->x_add], NULL, svga->hdisp);
}

void
spitfire_video_vblank(spitfire_t *spf)
{
    /* 64317: ER17h bit 0, the flip latch (see spitfire_ext_read()) */
    if (spf->chip == SPITFIRE_64317) {
        const int flipped = !(spf->regs[0x17] & 0x01);

        spf->regs[0x17] |= 0x01;
        if (flipped)
            spitfire_3d_flipped(spf);
    }
}

static void
spitfire_tv_update(spitfire_t *spf)
{
    const int input = saa711x_input(spf->decoder);

    if (!spf->tv)
        return;
    /* OAKCAP.DRV's sources on the SAA7110A: the tuner with 20h = B8h (mode 2),
       AV with D9h (mode 0), S-Video with 06h bit 7. The SAA7111's (Warp 5)
       inputs are a guess: mode 0 the tuner. */
    if (input == ((spf->chip == SPITFIRE_64317) ? 0 : 2))
        tv_module_update(spf->tv, TV_INPUT_TUNER);
    else
        tv_module_update(spf->tv, saa711x_input_svideo(spf->decoder) ? TV_INPUT_SVIDEO : TV_INPUT_COMPOSITE);
}

/* A field from the decoder arrives on the multimedia port: written into the
   window's buffer, scaled down by 96h, under the mask map if 96h bit 7. */
static void
spitfire_cap_timer(void *priv)
{
    spitfire_t    *spf  = (spitfire_t *) priv;
    svga_t        *svga = &spf->svga;
    const uint32_t mask = svga->vram_mask;
    int            hsc, vsc, width, height, lines, srcw, pitch, il, x0, y0, yuy2, vbi, written = 0;
    uint32_t       base;

    timer_on_auto(&spf->cap_timer, vinput_field_period(spf->vin));
    spitfire_tv_update(spf);
    vinput_next_field(spf->vin);
    spf->cap_field = vinput_field(spf->vin);

    /* a field has ended: the video port's interrupt status (extended I/O A0h bits 4:3;
       on the 64111 also ER0Ah bits 4:3, which Oak's Win9x OAKCAP.DRV 4.04 enables with
       ER0Bh bit 5 and acknowledges by writing ER0Ah with bits 6:3 cleared) */
    spf->xio_raw[0xa0] |= 0x18;
    if (spf->chip == SPITFIRE_64111)
        spf->regs[0x0a] |= 0x18;
    spitfire_update_irq(spf);

    if (!(spf->mm[0xa3] & 0x01))
        return; /* capture off */
    if (!saa711x_output_ready(spf->decoder))
        return;

    hsc    = 1 << ((spf->mm[0xa3] >> 1) & 3);
    vsc    = 1 << ((spf->mm[0xa3] >> 3) & 3);
    width  = (MM24(0xa0) & 0xfff) + 1; /* pixels */
    height = ((MM24(0xa0) >> 12) & 0xfff) + 1;
    lines  = vinput_field_lines(spf->vin);
    srcw   = vinput_width(spf->vin);
    pitch  = spf->mm[0x9f] * 16;
    base   = MM24(0x9c) << 2;
    x0     = spf->vx[0x184] & 0xff;
    y0     = spf->vx[0x184] >> 8;
    /* more lines asked for than a field has: both fields, woven */
    il     = (height > lines + 22 + 16);
    yuy2   = ((spf->mm[0xd3] & 0xf8) == 0x98);
    if (!pitch)
        pitch = width * 2;

    /* The port counts lines from the vertical sync: Oak's driver shows the
       picture from line 19 on (NTSC) or, with every other line dropped, 11
       (PAL), so the lines before the active field are blank ones. */
    vbi = vinput_is_pal(spf->vin) ? 22 : 19;
    for (int l = 0; l < lines; l++) {
        const uint8_t *src = vinput_line(spf->vin, l);
        const int      n   = l + vbi - y0;
        int            out = n / vsc;
        uint32_t       dst;

        if ((n < 0) || (n % vsc))
            continue;

        if (il)
            out = out * 2 + (spf->cap_field ? 1 : 0);
        if (out >= height)
            break;
        dst = base + (uint32_t) out * pitch;
        for (int px = 0; px < width; px += 2) {
            const int      sp = x0 + px * hsc;  /* source pixel */
            const int      pr = (sp & ~1) * 2;  /* its pair: Y0 U Y1 V */
            const uint32_t a  = dst + px * 2;
            uint8_t        ya, yb, u, v;

            if (sp + hsc >= srcw)
                break;
            ya = src[sp * 2];
            yb = src[(sp + hsc) * 2];
            u  = src[pr + 1];
            v  = src[pr + 3];
            if (yuy2) {
                svga->vram[a & mask]       = ya;
                svga->vram[(a + 1) & mask] = u;
                svga->vram[(a + 2) & mask] = yb;
                svga->vram[(a + 3) & mask] = v;
            } else {
                svga->vram[a & mask]       = u;
                svga->vram[(a + 1) & mask] = ya;
                svga->vram[(a + 2) & mask] = v;
                svga->vram[(a + 3) & mask] = yb;
            }
        }
        if (spf->core)
            spitfire_mark(spf, dst, width * 2);
        written++;
    }
    /* the windows show it: redraw (the core always draws a window's lines) */
    svga->fullchange = 2;
    spf->cap_frames++;
    if (!(spf->cap_frames & 63))
        spitfire_log(2, "Spitfire: field %u, %d lines of %d pixels at %06x pitch %d (A3h %02x D3h %02x)\n",
                     spf->cap_frames, written, width, base, pitch, spf->mm[0xa3], spf->mm[0xd3]);
}

/* Philips' tuner PLLs also answer the address C2h whatever their address pin
   says ("always valid" in the TSA552x sheets), and Oak's TV application
   looks for a tuner there first, then tells the type by C6h (FI1236) or C4h
   (FI1216). What is sent to C2h goes nowhere here. */
static uint8_t
spitfire_tuner_c2_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), UNUSED(void *priv))
{
    return 1;
}

static uint8_t
spitfire_tuner_c2_read(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(void *priv))
{
    return 0xff;
}

static uint8_t
spitfire_tuner_c2_write(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t data), UNUSED(void *priv))
{
    return 1;
}

static void
spitfire_tuner_c2_stop(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(void *priv))
{
}

/* The board's audio-out through the TEA6320 at 80h, as Oak's OAK6320.DLL
   drives it. Its Audio Control Panel offers LIVE VIDEO, TUNER, MPEG and
   CD AUDIO (dialog IDs 413h-416h, handlers for OAKI2CAUDSETINPUTAUDIOSOURCE
   0-3 = switch 07h-04h = inputs A-D, taken in that order). Its default
   preset is 87h (input A, muted) and Oak's TV application only recalls it
   and unmutes (07h), so input A carries the TV sound: taken as the sound of
   the decoder's selected source (the tuner's, or the audio-in socket's with
   AV / S-Video), B the tuner's, C (MPEG), D (CD) and the mono input
   nothing on this board. */
static double
spitfire_tea6320_out(void *priv, int *src, int *matrix, double *right)
{
    spitfire_t  *spf = (spitfire_t *) priv;
    int          in;
    const double g   = tea6320_output(spf->tea6320, &in, right);
    const int    tun = saa711x_input(spf->decoder) == ((spf->chip == SPITFIRE_64317) ? 0 : 2);

    (void) matrix; /* stereo: the TEA6320 has no matrix of its own */
    if (in == 0)
        *src = tun ? MSP_SRC_TUNER : MSP_SRC_SCART;
    else if (in == 1)
        *src = MSP_SRC_TUNER;
    else
        *src = -1;
    return g;
}

/* debug_cmd "dev": the video registers, decoded. */
static spitfire_t *spitfire_dbg;

static void
spitfire_debug_hook(const char *args)
{
    spitfire_t *spf = spitfire_dbg;

    if (!spf)
        return;
    /* "dev log N": BEIGE_SPITFIRE_LOG's level from now on */
    if (args && !strncmp(args, "log ", 4)) {
        spitfire_set_log_level(atoi(args + 4));
        pclog("Spitfire: log level %d\n", spitfire_log_level());
        return;
    }
    for (int r = 0x80; r < 0x100; r += 16)
        pclog("Spitfire: MM%02x: %02x %02x %02x %02x %02x %02x %02x %02x  %02x %02x %02x %02x %02x %02x %02x %02x\n", r,
              spf->mm[r], spf->mm[r + 1], spf->mm[r + 2], spf->mm[r + 3], spf->mm[r + 4], spf->mm[r + 5], spf->mm[r + 6],
              spf->mm[r + 7], spf->mm[r + 8], spf->mm[r + 9], spf->mm[r + 10], spf->mm[r + 11], spf->mm[r + 12],
              spf->mm[r + 13], spf->mm[r + 14], spf->mm[r + 15]);
    for (int n = 0; n < 2; n++) {
        spitfire_win_t win;

        spitfire_win_get(spf, n, &win);
        pclog("Spitfire: window %d %s: %d,%d %dx%d from %06x pitch %d, %d pixels a line, steps %d/%d, key %06x\n", n,
              win.ena ? "on" : "off", win.x, win.y, win.w, win.h, win.addr, win.pitch, win.fetch, win.hstep, win.vstep,
              win.key);
    }
    pclog("Spitfire: capture %s: %dx%d at %06x pitch %d, A3h %02x, format %02x, %u fields; XIO A0h %02x, VX184 %04x, "
          "XR30 %02x, decoder input %d%s\n",
          (spf->mm[0xa3] & 1) ? "on" : "off", (MM24(0xa0) & 0xfff) + 1, ((MM24(0xa0) >> 12) & 0xfff) + 1,
          MM24(0x9c) << 2, spf->mm[0x9f] * 16, spf->mm[0xa3], spf->mm[0xd3], spf->cap_frames, spf->xio_raw[0xa0],
          spf->vx[0x184], spf->xio[0x30], saa711x_input(spf->decoder),
          saa711x_output_ready(spf->decoder) ? "" : ", output off");
}

void
spitfire_video_init(spitfire_t *spf)
{
    spitfire_dbg = spf;
    debug_cmd_set_device_hook(spitfire_debug_hook);

    void     *bus  = i2c_gpio_get_bus(spf->i2c);
    const int plan = device_get_config_int("tv_plan");
    const int p    = (plan > 0) ? (plan - 1) : TV_PLAN_PAL_BG;
    const int pal  = (p != TV_PLAN_NTSC_AIR) && (p != TV_PLAN_NTSC_CABLE);

    spf->vin = vinput_init_port(pal);
    spf->tv  = tv_module_init((spf->chip == SPITFIRE_64317) ? "Oak Warp 5" : "Real Vision RV111", spf->vin, p,
                              device_get_config_string("tv_channels"), device_get_config_int("tv_audio_out"));
    /* TVTUNER2.DLL addresses the tuner by its type: FI1236 C6h, FI1216 C4h,
       TSBH C2h */
    if (pal)
        tv_module_add_tuner(spf->tv, bus, 0x62,
                            (spf->chip == SPITFIRE_64317) ? TUNER_PHILIPS_FI1216MK2 : TUNER_PHILIPS_FI1216);
    else
        tv_module_add_tuner(spf->tv, bus, 0x63, TUNER_PHILIPS_FI1236);
    /* TVTUNER2.DLL's scan: a channel is there unless the tuner's ADC reads 4
       or more (FI1216: bit 2 set; FI1236: less than 4 is a station) */
    tvtuner_set_afc_idle(tv_module_tuner(spf->tv), 4);
    i2c_sethandler(bus, 0x61, 1, spitfire_tuner_c2_start, spitfire_tuner_c2_read, spitfire_tuner_c2_write,
                   spitfire_tuner_c2_stop, spf);
    spf->decoder = saa711x_init(bus, (spf->chip == SPITFIRE_64317) ? SAA711X_7111 : SAA711X_7110A);
    saa711x_set_source(spf->decoder, spf->vin);
    spf->tda8425 = tda8425_init(bus);
    /* the audio processor Oak's TV software looks for (OAK6320.DLL) */
    spf->tea6320 = tea6320_init(bus);
    tv_module_set_audio_proc(spf->tv, spitfire_tea6320_out, spf);

    timer_add(&spf->cap_timer, spitfire_cap_timer, spf, 0);
    timer_on_auto(&spf->cap_timer, vinput_field_period(spf->vin));
}

void
spitfire_video_close(spitfire_t *spf)
{
    if (spitfire_dbg == spf) {
        debug_cmd_set_device_hook(NULL);
        spitfire_dbg = NULL;
    }
    timer_disable(&spf->cap_timer);
    if (spf->tv)
        tv_module_close(spf->tv);
    if (spf->vin) {
        vinput_set_source(spf->vin, NULL);
        vinput_close(spf->vin);
    }
    i2c_removehandler(i2c_gpio_get_bus(spf->i2c), 0x61, 1, spitfire_tuner_c2_start, spitfire_tuner_c2_read,
                      spitfire_tuner_c2_write, spitfire_tuner_c2_stop, spf);
    saa711x_close(spf->decoder);
    if (spf->tda8425)
        tda8425_close(spf->tda8425);
    if (spf->tea6320)
        tea6320_close(spf->tea6320);
}
