/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Oak Spitfire family: the memory-mapped registers -- the
 *          co-processor (10h-7Fh), the hardware cursor and window (80h-A3h)
 *          -- and the extended I/O block's indexed registers.
 *
 *          The co-processor is the OTI-64107 specification's chapter 7.4.7:
 *          four pixel maps (mask, A, B, C), PxBlt and its inverting, area
 *          fill, text and pattern variants, Bresenham lines and draw-and-step,
 *          a foreground and a background ROP (4-bit, chosen per pixel by the
 *          pattern), colour compare, pixel bit mask and the mask map.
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
#include <beige/vid_svga_render.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv.h>
#include "vid_oak_spitfire.h"

/* ---- Extended I/O indexed registers --------------------------------------- */

void
spitfire_xr_write(spitfire_t *spf, uint8_t idx, uint8_t val)
{
    switch (idx) {
        default:
            break;
    }
    (void) val;
    (void) spf;
}

uint8_t
spitfire_xr_read(spitfire_t *spf, uint8_t idx)
{
    uint8_t ret = spf->xio[idx];

    spitfire_log(3, "Spitfire: XR%02x -> %02x\n", idx, ret);
    return ret;
}

/* ---- Co-processor ----------------------------------------------------------- */

#define MM16(o) ((uint16_t) (spf->mm[(o)] | (spf->mm[(o) + 1] << 8)))
#define MM32(o) ((uint32_t) (MM16(o) | ((uint32_t) MM16((o) + 2) << 16)))

static int
map_bpp(const spitfire_cop_map_t *m)
{
    switch (m->format & 7) {
        case 2: /* not in the 64107's book: Oak's Windows 95 driver for the Warp 5 at True
                   Color (24 bit). Widths and X positions then count bytes (1152 pixels are
                   a width of 3455), operation sizes pixels, and an operation going left
                   starts at its first pixel's last byte. */
            return m->rgb24 ? 24 : 1;
        case 3:
            return 8;
        case 4:
            return 16;
        case 5:
            return 32;
        default:
            return 1;
    }
}

/* X positions a pixel takes, and the first one of the pixel at x. */
static int
map_step(const spitfire_cop_map_t *m)
{
    return (map_bpp(m) == 24) ? 3 : 1;
}

static int
map_first(const spitfire_cop_map_t *m, int x)
{
    const int n = map_step(m);

    return (x >= 0) ? (x - (x % n)) : (x - ((n - ((-x) % n)) % n));
}

static uint32_t
map_pitch(const spitfire_cop_map_t *m)
{
    const int bpp = map_bpp(m);

    if (bpp == 1)
        return (m->width + 8) >> 3;
    if (bpp == 24)
        return m->width + 1;
    return (m->width + 1) * (bpp >> 3);
}

static uint32_t
cop_read_pixel(spitfire_t *spf, const spitfire_cop_map_t *m, int x, int y)
{
    svga_t        *svga = &spf->svga;
    const int      bpp  = map_bpp(m);
    const uint32_t mask = svga->vram_mask;
    uint32_t       addr;

    if ((m->format & 0x80) && spf->host.ready) {
        addr = (uint32_t) y * map_pitch(m) + (x >> 3);
        return (addr < sizeof(spf->host.data)) ? ((spf->host.data[addr] >> (7 - (x & 7))) & 1) : 0;
    }
    if (m->format & 0x80) {
        static int logged;
        if (!logged++)
            spitfire_log(1, "Spitfire: co-processor map in system memory (format %02x)\n", m->format);
        return 0;
    }

    addr = m->base + (uint32_t) y * map_pitch(m);
    switch (bpp) {
        case 1: {
            uint8_t b;
            addr += x >> 3;
            b = svga->vram[addr & mask];
            if (m->format & 8)
                return (b >> (7 - (x & 7))) & 1;
            return (b >> (x & 7)) & 1;
        }
        case 8:
            return svga->vram[(addr + x) & mask];
        case 16:
            addr += x << 1;
            return svga->vram[addr & mask] | (svga->vram[(addr + 1) & mask] << 8);
        case 24:
            addr += x;
            return svga->vram[addr & mask] | (svga->vram[(addr + 1) & mask] << 8) |
                   (svga->vram[(addr + 2) & mask] << 16);
        default:
            addr += x << 2;
            return svga->vram[addr & mask] | (svga->vram[(addr + 1) & mask] << 8) |
                   (svga->vram[(addr + 2) & mask] << 16) | ((uint32_t) svga->vram[(addr + 3) & mask] << 24);
    }
}

static void
cop_write_pixel(spitfire_t *spf, const spitfire_cop_map_t *m, int x, int y, uint32_t val)
{
    svga_t        *svga = &spf->svga;
    const int      bpp  = map_bpp(m);
    const uint32_t mask = svga->vram_mask;
    uint32_t       addr;

    if (m->format & 0x80)
        return;

    addr = m->base + (uint32_t) y * map_pitch(m);
    switch (bpp) {
        case 1: {
            uint8_t bit;
            addr += x >> 3;
            bit = (m->format & 8) ? (0x80 >> (x & 7)) : (1 << (x & 7));
            if (val & 1)
                svga->vram[addr & mask] |= bit;
            else
                svga->vram[addr & mask] &= ~bit;
            break;
        }
        case 8:
            addr += x;
            svga->vram[addr & mask] = val;
            break;
        case 16:
            addr += x << 1;
            svga->vram[addr & mask]       = val;
            svga->vram[(addr + 1) & mask] = val >> 8;
            break;
        case 24:
            addr += x;
            svga->vram[addr & mask]       = val;
            svga->vram[(addr + 1) & mask] = val >> 8;
            svga->vram[(addr + 2) & mask] = val >> 16;
            break;
        default:
            addr += x << 2;
            svga->vram[addr & mask]       = val;
            svga->vram[(addr + 1) & mask] = val >> 8;
            svga->vram[(addr + 2) & mask] = val >> 16;
            svga->vram[(addr + 3) & mask] = val >> 24;
            break;
    }
    spitfire_mark(spf, addr, (bpp + 7) >> 3);
}

static uint32_t
cop_rop(int f, uint32_t s, uint32_t d)
{
    uint32_t r = 0;

    if (f & 1)
        r |= ~s & ~d;
    if (f & 2)
        r |= ~s & d;
    if (f & 4)
        r |= s & ~d;
    if (f & 8)
        r |= s & d;
    return r;
}

typedef struct cop_op_t {
    uint32_t           pixop;
    spitfire_cop_map_t *src, *dst, *pat, *msk;
    int                 pat_mode; /* 0: map, 1: always foreground, 2: from source */
    int                 invert;
    int                 mask_mode;
    int                 mask_x, mask_y;
    uint32_t            fg, bg, cc, pbm;
    int                 cc_cond;
    int                 cc_src;  /* 4Ah bit 3: compare the source */
    uint32_t            cc_mask;
    int                 fg_src, bg_src; /* 2: source map, else the colour */
} cop_op_t;

/* One pixel of an operation: pattern at (px,py), source at (sx,sy), destination (dx,dy). */
static void
cop_pixel(spitfire_t *spf, cop_op_t *op, int sx, int sy, int px, int py, int dx, int dy, int force_pat)
{
    const spitfire_cop_map_t *d = op->dst;
    int                       pat;
    uint32_t                  s;
    uint32_t                  dv;
    uint32_t                  r;
    uint32_t                  bmask;
    const int                 bpp = map_bpp(d);

    if ((dx < 0) || (dy < 0) || (dx > d->width) || (dy > d->height))
        return;

    if (op->mask_mode) {
        const int mx = dx - op->mask_x;
        const int my = dy - op->mask_y;

        if ((mx < 0) || (my < 0) || (mx > op->msk->width) || (my > op->msk->height))
            return;
        if ((op->mask_mode == 2) && !cop_read_pixel(spf, op->msk, mx, my))
            return;
    }

    if (force_pat >= 0)
        pat = force_pat;
    else if (op->pat_mode == 1)
        pat = 1;
    else if (op->pat_mode == 2)
        pat = !!cop_read_pixel(spf, op->src, sx % (op->src->width + 1), sy % (op->src->height + 1));
    else
        pat = cop_read_pixel(spf, op->pat, px % (op->pat->width + 1), py % (op->pat->height + 1)) & 1;
    if (op->invert)
        pat ^= 1;

    if ((pat ? op->fg_src : op->bg_src) == 2)
        s = cop_read_pixel(spf, op->src, sx % (op->src->width + 1), sy % (op->src->height + 1));
    else
        s = pat ? op->fg : op->bg;

    dv = cop_read_pixel(spf, d, dx, dy);

    /* The 64107 book's table is garbled (000 always inhibit, 011 dest = value,
       110 dest <> value, "always false" and a default of 06h without their
       rows). Oak's Windows driver leaves 06h in it for every ordinary
       operation, so 06h is taken as the reset state, compare off.
       010 is "equal", as on the XGA, and bit 3 compares the source pixel
       instead of the destination: Oak's GM6431 OAKDD32.DLL does its
       source colour-keyed blits (DDBLT_KEYSRC, DirectDraw sprites) with
       4Ah = 0Ah and the key in 4Ch. */
    switch (op->cc_cond) {
        case 0:
            return;
        case 2:
            if ((((op->cc_src ? s : dv) ^ op->cc) & op->cc_mask) == 0)
                return;
            break;
        case 3:
            if (dv == op->cc)
                return;
            break;
        default:
            break;
    }

    r     = cop_rop(pat ? (spf->mm[0x48] >> 4) : (spf->mm[0x48] & 0x0f), s, dv);
    bmask = (bpp == 32) ? 0xffffffff : ((1u << bpp) - 1);
    bmask &= op->pbm;
    r = (r & bmask) | (dv & ~bmask);
    cop_write_pixel(spf, d, dx, dy, r);
}

static spitfire_cop_map_t *
cop_map(spitfire_t *spf, int sel)
{
    return &spf->maps[sel & 3];
}

static void
cop_setup(spitfire_t *spf, cop_op_t *op)
{
    const uint32_t p  = MM32(0x7c);
    const int      pm = (p >> 12) & 0xf;

    memset(op, 0, sizeof(cop_op_t));
    op->pixop  = p;
    op->dst    = cop_map(spf, (p >> 16) & 3);
    op->src    = cop_map(spf, (p >> 20) & 3);
    op->msk    = cop_map(spf, 0);
    op->pat    = cop_map(spf, pm & 3);
    op->pat_mode = (pm == 8) ? 1 : ((pm == 9) ? 2 : 0);
    if ((pm & 0xc) == 0 && !(pm & 3))
        op->pat_mode = 1;
    op->mask_mode = ((p >> 6) & 3);
    if (op->mask_mode == 3)
        op->mask_mode = 0;
    op->mask_x = (int16_t) (MM16(0x6c) << 3) >> 3;
    op->mask_y = (int16_t) (MM16(0x6e) << 3) >> 3;
    op->fg     = MM32(0x58);
    op->bg     = MM32(0x5c);
    if (map_bpp(op->dst) == 24) {
        /* The colours have red in the low byte in this format: the driver gives a
           COLORREF (808000h for the teal desktop, 800000h for a navy title bar),
           while its bitmaps have blue first, as the display reads them. */
        op->fg = ((op->fg & 0xff) << 16) | (op->fg & 0xff00) | ((op->fg >> 16) & 0xff);
        op->bg = ((op->bg & 0xff) << 16) | (op->bg & 0xff00) | ((op->bg >> 16) & 0xff);
    }
    op->cc     = MM32(0x4c);
    op->pbm    = MM32(0x50);
    op->cc_cond = spf->mm[0x4a] & 7;
    op->cc_src  = !!(spf->mm[0x4a] & 8);
    op->fg_src = (p >> 28) & 3;
    op->bg_src = (p >> 30) & 3;
    {
        const int bpp = map_bpp(op->dst);
        op->cc_mask = (bpp < 32) ? ((1u << bpp) - 1) : 0xffffffff;
        op->cc &= op->cc_mask;
    }
}

static void
cop_pxblt(spitfire_t *spf, int func)
{
    cop_op_t  op;
    const int w   = MM16(0x60) & 0xfff;
    const int h   = MM16(0x62) & 0xfff;
    int       sx0 = MM16(0x70) & 0xfff;
    int       sy0 = MM16(0x72) & 0xfff;
    int       px0 = MM16(0x74) & 0xfff;
    int       py0 = MM16(0x76) & 0xfff;
    int       dx0 = (int16_t) (MM16(0x78) << 3) >> 3;
    int       dy0 = (int16_t) (MM16(0x7a) << 3) >> 3;
    int       xd, yd;
    int       sstep, dstep, pstep;

    cop_setup(spf, &op);
    op.invert = (func == 9);
    xd        = (op.pixop & 4) ? -1 : 1;
    yd        = (op.pixop & 2) ? -1 : 1;
    sstep     = xd * map_step(op.src);
    dstep     = xd * map_step(op.dst);
    pstep     = xd * map_step(op.pat);

    spitfire_log(2, "Spitfire: COP %X op %08x %dx%d src %d,%d pat %d,%d dst %d,%d maps D%x/%06x S%x/%06x fmt %02x/%02x fg %x bg %x rop %02x cc %d, pattern map %06x %dx%d fmt %02x\n",
                 func, op.pixop, w + 1, h + 1, sx0, sy0, px0, py0, dx0, dy0, (op.pixop >> 16) & 3, op.dst->base,
                 (op.pixop >> 20) & 3, op.src->base, op.dst->format, op.src->format, op.fg, op.bg, spf->mm[0x48],
                 op.cc_cond, op.pat->base, op.pat->width + 1, op.pat->height + 1, op.pat->format);

    sx0 = map_first(op.src, sx0);
    dx0 = map_first(op.dst, dx0);

    for (int y = 0; y <= h; y++) {
        int fill = 0;

        for (int x = 0; x <= w; x++) {
            const int sx = sx0 + x * sstep;
            const int sy = sy0 + y * yd;
            const int px = px0 + x * pstep;
            const int py = py0 + y * yd;
            int       force = -1;

            /* Fast Pattern Copy: an 8x8 mono pattern of 8 bytes, one a row,
               at the pattern map's base, tiled from the operation's start.
               Oak's Win9x driver points map C at an 8-byte brush in its
               cache (rotated copies for the brush origin; the map's width and
               height are the cache's, 16 x 4096) and leaves the pattern
               pointers as its last TextBlt set them (0,264, 0,168: glyph
               rows). Taken as a PxBlt, Windows 98's Shut Down dimming read
               glyph rows of the cache and drew next to nothing. Only the
               pointers' low three bits are used (a guess: always 0 seen). */
            if (func == 0xc) {
                const spitfire_cop_map_t *pm = op.pat;
                const uint8_t             b  = spf->svga.vram[(pm->base + ((py0 + y * yd) & 7)) & spf->svga.vram_mask];
                const int                 bx = (px0 + x * xd) & 7;

                force = (pm->format & 8) ? ((b >> (7 - bx)) & 1) : ((b >> bx) & 1);
            }
            if (func == 0xa) {
                /* area fill: the pattern's set bits are the boundary; inside is
                   foreground, outside background (XGA's rule) */
                int b = cop_read_pixel(spf, op.pat, (px < 0) ? 0 : px, (py < 0) ? 0 : py) & 1;
                if (b)
                    fill ^= 1;
                force = fill | b;
            }
            cop_pixel(spf, &op, (sx < 0) ? 0 : sx, (sy < 0) ? 0 : sy, (px < 0) ? 0 : px, (py < 0) ? 0 : py,
                      dx0 + x * dstep, dy0 + y * yd, force);
        }
    }
    /* the pointers move past the rectangle, as the XGA's do */
    spf->mm[0x7a] = (dy0 + (h + 1) * yd) & 0xff;
    spf->mm[0x7b] = ((dy0 + (h + 1) * yd) >> 8) & 0x1f;
}

static void
cop_line(spitfire_t *spf)
{
    cop_op_t  op;
    int       err  = (int16_t) (MM16(0x20) << 2) >> 2;
    const int k1   = (int16_t) (MM16(0x24) << 2) >> 2;
    const int k2   = (int16_t) (MM16(0x28) << 2) >> 2;
    const int len  = MM16(0x60) & 0xfff;
    int       x    = (int16_t) (MM16(0x78) << 3) >> 3;
    int       y    = (int16_t) (MM16(0x7a) << 3) >> 3;
    int       sx   = MM16(0x70) & 0xfff;
    int       sy   = MM16(0x72) & 0xfff;
    int       px   = MM16(0x74) & 0xfff;
    int       py   = MM16(0x76) & 0xfff;
    const int oct  = MM32(0x7c) & 7;
    int       xd   = (oct & 4) ? -1 : 1;
    const int yd   = (oct & 2) ? -1 : 1;
    const int ymaj = oct & 1;
    const int mode = (MM32(0x7c) >> 4) & 3;

    cop_setup(spf, &op);
    xd *= map_step(op.dst);
    x = map_first(op.dst, x);
    spitfire_log(2, "Spitfire: COP line %d,%d len %d oct %d err %d k1 %d k2 %d fg %x\n", x, y, len, oct, err, k1, k2, op.fg);

    for (int i = 0; i <= len; i++) {
        const int draw = !(((mode == 1) && (i == 0)) || ((mode == 2) && (i == len)));

        if (draw)
            cop_pixel(spf, &op, sx, sy, px, py, x, y, -1);
        if (ymaj)
            y += yd;
        else
            x += xd;
        px++;
        if (err >= 0) {
            if (ymaj)
                x += xd;
            else
                y += yd;
            err += k2;
        } else
            err += k1;
    }
    spf->mm[0x78] = x & 0xff;
    spf->mm[0x79] = (x >> 8) & 0x1f;
    spf->mm[0x7a] = y & 0xff;
    spf->mm[0x7b] = (y >> 8) & 0x1f;
    spf->mm[0x20] = err & 0xff;
    spf->mm[0x21] = (err >> 8) & 0x3f;
}

static void
cop_step(spitfire_t *spf)
{
    static const int dirx[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
    static const int diry[8] = { 0, -1, -1, -1, 0, 1, 1, 1 };
    cop_op_t         op;
    int              x  = (int16_t) (MM16(0x78) << 3) >> 3;
    int              y  = (int16_t) (MM16(0x7a) << 3) >> 3;
    int              px = MM16(0x74) & 0xfff;
    const int        py = MM16(0x76) & 0xfff;
    const int        sx = MM16(0x70) & 0xfff;
    const int        sy = MM16(0x72) & 0xfff;

    cop_setup(spf, &op);
    x = map_first(op.dst, x);
    for (int c = 0; c < 4; c++) {
        const uint8_t code = spf->mm[0x2c + c];
        const int     n    = (code & 0x0f) + 1;
        const int     dir  = code >> 5;

        if (!code)
            break;
        for (int i = 0; i < n; i++) {
            if (code & 0x10)
                cop_pixel(spf, &op, sx, sy, px, py, x, y, -1);
            x += dirx[dir] * map_step(op.dst);
            y += diry[dir];
            px++;
        }
    }
    spf->mm[0x78] = x & 0xff;
    spf->mm[0x79] = (x >> 8) & 0x1f;
    spf->mm[0x7a] = y & 0xff;
    spf->mm[0x7b] = (y >> 8) & 0x1f;
}

static void cop_start(spitfire_t *spf);

/* The glyph is complete, or the next command came first. */
static void
cop_host_run(spitfire_t *spf)
{
    spitfire_cop_map_t      *m     = &spf->maps[(MM32(0x7c) >> 12) & 3];
    const spitfire_cop_map_t keep  = *m;
    const int                first = 7 - (MM16(0x74) & 7);
    const int                pitch = (first + (MM16(0x60) & 0xfff) + 8) >> 3;
    uint8_t                  ptr[4];

    if (spf->host.got < spf->host.need)
        memset(&spf->host.data[spf->host.got], 0x00, spf->host.need - spf->host.got);
    memcpy(ptr, &spf->mm[0x74], 4);
    m->width        = pitch * 8 - 1;
    m->height       = MM16(0x62) & 0xfff;
    spf->mm[0x74]   = first;
    spf->mm[0x75]   = spf->mm[0x76] = spf->mm[0x77] = 0;
    spf->host.need  = 0;
    spf->host.ready = 1;
    cop_start(spf);
    spf->host.ready = 0;
    *m              = keep;
    memcpy(&spf->mm[0x74], ptr, 4);
}

/* The 64317's second way to draw text, which Oak's Windows 9x driver takes while a
   Direct3D program has the off-screen memory: with ER22h bit 1 set, a TextBlt whose
   pattern map has format bit 7 waits for the glyph, which the CPU writes to the
   start of the frame buffer aperture. Seen: whole bytes a row, bit 7 first (the
   pattern pointer holds 7), the lot filled up to a multiple of 8 bytes. */
static int
cop_host_begin(spitfire_t *spf, int func)
{
    const spitfire_cop_map_t *m     = &spf->maps[(MM32(0x7c) >> 12) & 3];
    const uint32_t            pitch = (7 - (MM16(0x74) & 7) + (MM16(0x60) & 0xfff) + 8) >> 3;
    const uint32_t            bytes = (pitch * ((MM16(0x62) & 0xfff) + 1) + 7) & ~7u;

    if (spf->host.ready || (func != 0x0b) || (spf->chip != SPITFIRE_64317) || !(spf->regs[0x22] & 0x02) ||
        !(m->format & 0x80) || (map_bpp(m) != 1) || (bytes > sizeof(spf->host.data)))
        return 0;
    spf->host.need = bytes;
    spf->host.got  = 0;
    return 1;
}

void
spitfire_cop_host_write(spitfire_t *spf, uint32_t val, int bytes)
{
    if (!spf->host.need) {
        spitfire_log(1, "Spitfire: %d bytes for no TextBlt (%x)\n", bytes, val);
        return;
    }
    for (int i = 0; (i < bytes) && (spf->host.got < spf->host.need); i++)
        spf->host.data[spf->host.got++] = val >> (i * 8);
    if (spf->host.got == spf->host.need)
        cop_host_run(spf);
}

/* Runs the copies that waited for a picture, in order. */
void
spitfire_cop_release(spitfire_t *spf)
{
    spitfire_cop_map_t maps[4];
    uint8_t            mm[0x70];
    const int          n = spf->num_held;

    if (!n)
        return;
    memcpy(maps, spf->maps, sizeof(maps));
    memcpy(mm, &spf->mm[0x10], sizeof(mm));
    spf->num_held = 0;
    for (int i = 0; i < n; i++) {
        memcpy(spf->maps, spf->held[i].maps, sizeof(maps));
        memcpy(&spf->mm[0x10], spf->held[i].mm, sizeof(mm));
        cop_pxblt(spf, 8);
    }
    memcpy(spf->maps, maps, sizeof(maps));
    memcpy(&spf->mm[0x10], mm, sizeof(mm));
    spf->mm[0x11] |= 0x10;
}

/* Bits 31 and 29 of the pixel operation make a copy wait for the 3D engine: Oak's
   DirectDraw driver sends the copy of a picture to the screen when its polygon list
   has been read, and only then starts the picture. Without a list waiting (it sets
   the bits in every DirectDraw copy) there is nothing to wait for. */
static int
cop_hold(spitfire_t *spf, int func)
{
    if ((func == 8) && ((MM32(0x7c) & 0xa0000000) == 0xa0000000) && spitfire_3d_waiting(spf) &&
        (spf->num_held < SPITFIRE_HELD)) {
        memcpy(spf->held[spf->num_held].maps, spf->maps, sizeof(spf->maps));
        memcpy(spf->held[spf->num_held].mm, &spf->mm[0x10], sizeof(spf->held[0].mm));
        spf->num_held++;
        return 1;
    }
    spitfire_cop_release(spf); /* the engine works in order */
    return 0;
}

static void
cop_start(spitfire_t *spf)
{
    const int func = (MM32(0x7c) >> 24) & 0x0f;

    if (cop_host_begin(spf, func))
        return;
    if (cop_hold(spf, func))
        return;

    spf->cop_ops++;
    switch (func) {
        case 0x4:
        case 0x2:
            cop_step(spf);
            break;
        case 0x5:
        case 0x3:
            cop_line(spf);
            break;
        case 0x8:
        case 0x9:
        case 0xa:
        case 0xb:
        case 0xc:
        case 0xd: /* not in the 64107's book; Oak's 64111 driver uses it as a
                     plain PxBlt from the source map (its software cursor's
                     save and restore) */
            cop_pxblt(spf, func);
            break;
        default:
            spitfire_log(1, "Spitfire: COP function %X (op %08x) not done\n", func, MM32(0x7c));
            break;
    }
    /* operation complete: interrupt status (11h bit 4) */
    spf->mm[0x11] |= 0x10;
    spitfire_update_irq(spf);
}

void
spitfire_cop_init(spitfire_t *spf)
{
    for (int i = 0; i < 4; i++) {
        spf->maps[i].format = 3;
        spf->maps[i].rgb24  = (spf->chip == SPITFIRE_64317);
    }
    spf->mm[0x4a] = 6;
    spf->mm[0x50] = spf->mm[0x51] = spf->mm[0x52] = spf->mm[0x53] = 0xff;
    spf->mm[0x94] = 0x10;
}

/* ---- Hardware cursor ------------------------------------------------------- */

/* 64x64, 16 bytes a line: each 32-pixel half is an XOR dword then an AND
   dword, Windows' own masks as they are (bit 7 of a byte first). Worked out
   from Oak's Windows 3.1 driver (OAKVGA.DRV 2.403), which copies a cursor's
   AND mask to line offset 0Ch and its XOR mask to 08h of lines 32-63 and sets
   the presets 84h/86h to 32: the 64107 book does not give the layout.
   AND 1 XOR 0 is the screen, 0/0 colour 0 (8Ch), 0/1 colour 1 (90h), 1/1 the
   screen inverted. */
void
spitfire_cursor_update(spitfire_t *spf)
{
    svga_t   *svga   = &spf->svga;
    const int packed = !!(spf->regs[0x21] & 0x04);

    svga->hwcursor.ena       = (spf->mm[0x94] & 0x01) && !(spf->mm[0x96] & 0x01);
    svga->hwcursor.x         = (int16_t) MM16(0x80);
    svga->hwcursor.y         = (int16_t) MM16(0x82);
    svga->hwcursor.xoff      = spf->mm[0x84] & 0x3f;
    svga->hwcursor.yoff      = spf->mm[0x86] & 0x3f;
    svga->hwcursor.cur_xsize = 64;
    svga->hwcursor.cur_ysize = 64;
    svga->hwcursor.addr      = (spf->mm[0x88] | (spf->mm[0x89] << 8) | (spf->mm[0x8a] << 16)) * (packed ? 8 : 4);
}

int
spitfire_cursor_on(spitfire_t *spf, int line)
{
    const hwcursor_t *cur = &spf->svga.hwcursor_latch;

    return cur->ena && (line >= cur->y) && (line < (cur->y + 64 - (int) cur->yoff));
}

void
spitfire_cursor_line(spitfire_t *spf, int line, uint32_t *p, int w)
{
    svga_t        *svga = &spf->svga;
    const int      moto = !!(spf->mm[0x94] & 0x04);
    const uint32_t c0   = MM32(0x8c);
    const uint32_t c1   = MM32(0x90);
    const int      row  = svga->hwcursor_latch.yoff + (line - svga->hwcursor_latch.y);
    uint32_t       addr = svga->hwcursor_latch.addr + (uint32_t) row * 16;

    if ((row < 0) || (row > 63))
        return;
    for (int px = svga->hwcursor_latch.xoff; px < 64; px++) {
        const uint32_t h  = addr + ((px >> 5) << 3) + ((px & 31) >> 3);
        const int      sh = moto ? (7 - (px & 7)) : (px & 7); /* Motorola: bit 7 first */
        const int      xr = (svga->vram[h & svga->vram_mask] >> sh) & 1;
        const int      an = (svga->vram[(h + 4) & svga->vram_mask] >> sh) & 1;
        const int      c  = an ? (xr ? 3 : 2) : xr;
        const int     x  = svga->hwcursor_latch.x + px - svga->hwcursor_latch.xoff;

        if ((x < 0) || (x >= w))
            continue;
        switch (c) {
            case 0:
                p[x] = svga->bpp <= 8 ? svga->pallook[c0 & 0xff] : ((svga->bpp == 16) ? video_16to32[c0 & 0xffff] : (svga->bpp == 15 ? video_15to32[c0 & 0x7fff] : (c0 & 0xffffff)));
                break;
            case 1:
                p[x] = svga->bpp <= 8 ? svga->pallook[c1 & 0xff] : ((svga->bpp == 16) ? video_16to32[c1 & 0xffff] : (svga->bpp == 15 ? video_15to32[c1 & 0x7fff] : (c1 & 0xffffff)));
                break;
            case 3:
                p[x] ^= 0xffffff;
                break;
            default:
                break;
        }
    }
}

void
spitfire_hwcursor_draw(svga_t *svga, int displine)
{
    if (svga->monitor->target_buffer)
        spitfire_cursor_line((spitfire_t *) svga->priv, displine - svga->y_add,
                             &((uint32_t *) svga->monitor->target_buffer->line[displine])[svga->x_add], svga->hdisp);
}

/* ---- Register file ---------------------------------------------------------- */

uint8_t
spitfire_mm_read(spitfire_t *spf, uint8_t addr)
{
    uint8_t                   ret;
    const spitfire_cop_map_t *m = &spf->maps[spf->mm[0x12] & 3];

    switch (addr) {
        case 0x10: /* status: never busy */
            ret = 0x08;
            break;
        case 0x13: /* command FIFO free entries */
            ret = 0x0f;
            break;
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
            ret = m->base >> ((addr - 0x14) * 8);
            break;
        case 0x18:
            ret = m->width & 0xff;
            break;
        case 0x19:
            ret = m->width >> 8;
            break;
        case 0x1a:
            ret = m->height & 0xff;
            break;
        case 0x1b:
            ret = m->height >> 8;
            break;
        case 0x1c:
            ret = m->format;
            break;
        default:
            ret = (addr >= 0x80) ? spitfire_video_mm_read(spf, addr) : spf->mm[addr];
            break;
    }
    spitfire_log(4, "Spitfire: MM%02x -> %02x\n", addr, ret);
    return ret;
}

void
spitfire_mm_write(spitfire_t *spf, uint8_t addr, uint8_t val)
{
    spitfire_cop_map_t *m = &spf->maps[spf->mm[0x12] & 3];

    spitfire_log(addr >= 0x80 ? 3 : 4, "Spitfire: MM%02x <- %02x\n", addr, val);

    /* a new command with a glyph still short: draw what there is before the
       registers change */
    if (spf->host.need && (((addr >= 0x30) && (addr < 0x40)) || ((addr >= 0x60) && (addr < 0x80)))) {
        spitfire_log(1, "Spitfire: TextBlt got %u of %u bytes\n", spf->host.got, spf->host.need);
        cop_host_run(spf);
    }

    /* 64317: 30h-3Fh is a short command block, read out of Oak's Win9x driver
       (OAKVGA.DRV of the GM6431 package, for chips above 217h): 30h the pattern
       X/Y pointer (74h), 34h the operation dimensions (60h), 38h the destination
       pointer (78h), 3Ch the pixel operation (7Ch), its top byte starting it.
       Its glyph cache's TextBlts go only through it. */
    if ((spf->chip == SPITFIRE_64317) && (addr >= 0x30) && (addr < 0x40)) {
        static const uint8_t alias[4] = { 0x74, 0x60, 0x78, 0x7c };
        spitfire_mm_write(spf, alias[(addr >> 2) & 3] + (addr & 3), val);
        return;
    }

    switch (addr) {
        case 0x10:
        case 0x13:
            return;
        case 0x11:
            if (!(val & 0x10))
                spf->mm[0x11] &= ~0x10;
            spf->mm[0x11] = (spf->mm[0x11] & 0x10) | (val & 0xcf & ~0x20);
            spitfire_update_irq(spf);
            return;
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17: {
            const int sh = (addr - 0x14) * 8;
            m->base      = (m->base & ~(0xffu << sh)) | ((uint32_t) val << sh);
            break;
        }
        case 0x18:
            m->width = (m->width & 0xff00) | val;
            break;
        case 0x19:
            m->width = (m->width & 0xff) | ((val & 0x0f) << 8);
            break;
        case 0x1a:
            m->height = (m->height & 0xff00) | val;
            break;
        case 0x1b:
            m->height = (m->height & 0xff) | ((val & 0x0f) << 8);
            break;
        case 0x1c:
            m->format = val;
            break;
        case 0x2f:
            spf->mm[addr] = val;
            if (((MM32(0x7c) >> 24) & 0x0f) == 4 || ((MM32(0x7c) >> 24) & 0x0f) == 2)
                cop_step(spf);
            return;
        case 0x7f:
            spf->mm[addr] = val;
            cop_start(spf);
            return;
        default:
            if (addr >= 0x80) {
                spitfire_video_mm_write(spf, addr, val);
                spitfire_cursor_update(spf);
                return;
            }
            break;
    }
    spf->mm[addr] = val;
}
