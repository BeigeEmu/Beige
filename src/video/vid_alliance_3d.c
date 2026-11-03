/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Alliance ProMotion-AT3D 3D rendering engine.
 *
 *          The chip takes three vertices (a vertex stack: writing a register of
 *          stack 0 pushes the older values down to stacks 1 and 2) and
 *          draws the triangle when XR300 bit 31 is written, doing its own
 *          setup. Per pixel: perspective-correct texture (UW/W, VW/W) through
 *          the texture look-up table for 4- and 8-bit texels, lighting (L),
 *          fog (F towards the fog colour), vertex and texture alpha against
 *          the back buffer, a 16-bit Z buffer (eight compare modes, front and
 *          back planes, a 64x64 tiled layout) and a clip rectangle. Without
 *          texture, Gouraud shading takes R/G/B from the W/U/V registers.
 *
 *          Some number formats are taken from Alliance's Windows 95 Direct3D
 *          driver (PROMDD32, 4.10.01.2072); they are noted where they are
 *          used.
 *
 *          Texture data dithering (XR300 bits 6/7) and address jitter
 *          (bit 5) are done with patterns of our own: the chip's are not
 *          known. Alliance's driver sets jitter for
 *          linear filtering and dithering for D3DRENDERSTATE_DITHERENABLE.
 *
 *          Not emulated: MIP map levels (XR300 bit 19; the level layout and
 *          selection rule are not known and Alliance's driver never sets
 *          the bit, so the base map is used). Nothing to emulate: the
 *          Gouraud overlap timing, 3D FIFO watermark, hidden spanlet skip
 *          and U/V monotonicity clamp fields of XR304 and gradient
 *          re-interpolation (XR300 bit 23, XR304 bit 7, XR3C8) set the
 *          hardware's timing and the accuracy of its incremental
 *          interpolators; here every value is computed exactly per pixel,
 *          so they are stored only (as are the internal registers
 *          XR310/XR314).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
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
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_alliance_3d.h>

/* Register offsets from XR300. */
#define R_CTRL0      0x00
#define R_CTRL1      0x04
#define R_TEX_BASE   0x08
#define R_TEX_FMT    0x0c
#define R_TEX_OFFSET 0x0e
#define R_INT_INDEX  0x10
#define R_INT_NORECALC 0x12
#define R_INT_DATA   0x14
#define R_Z_BASE     0x18
#define R_Z_FRONT    0x1c
#define R_Z_BACK     0x1e
#define R_XPARENT    0x20
#define R_FOG        0x24
#define R_BACK_BASE  0x28
#define R_CLIP_L     0x30
#define R_CLIP_T     0x32
#define R_CLIP_R     0x34
#define R_CLIP_B     0x36
#define R_STACK0     0x40 /* stack n at 0x40 + 0x20 * n */
#define R_U_FACTOR   0xc0
#define R_U_OFFSET   0xc2
#define R_V_FACTOR   0xc4
#define R_V_OFFSET   0xc6
#define R_REINTERP   0xc8

/* Polygon engine control 0 (XR300). */
#define C0_QUICK_MASK  (3u << 1)
#define C0_QUICK_LIST  (2u << 1)
#define C0_QUICK_STRIP (3u << 1)
#define C0_TLUT_LOAD   (1u << 3)
#define C0_TEXTURE     (1u << 4)
#define C0_JITTER      (1u << 5)
#define C0_DITHER      (1u << 6)
#define C0_DITHER_FF   (1u << 7)
#define C0_XPARENT     (1u << 8)
#define C0_GOURAUD     (1u << 9)
#define C0_LIGHT       (1u << 10)
#define C0_FOG         (1u << 11)
#define C0_VTX_ALPHA   (1u << 15)
#define C0_Z_READ      (1u << 16)
#define C0_Z_WRITE     (1u << 17)
#define C0_Z_TILED     (1u << 18)
#define C0_MIPMAP      (1u << 19)
#define C0_CLIP        (1u << 20)
#define C0_START       (1u << 31)

/* Polygon engine control 1 (XR304). */
#define C1_MIRROR      (1u << 6)
#define C1_CLAMP       (1u << 7)
#define C1_NO_ROUND    (1u << 8)
#define C1_SRC_ALPHA   (1u << 9)
#define C1_ALPHA_POL   (1u << 10)
#define C1_NO_STACK    (1u << 11)

/* The registers of one vertex stack group, by offset within the group:
   X, Y, Z, W, L, A, F, U, V (each register's block, its reserved bytes
   included: Alliance's driver writes X, Y, Z, U and V as dwords, 16.16 with
   the integer in the upper word). */
enum { V_X, V_Y, V_Z, V_W, V_L, V_A, V_F, V_U, V_V, V_REGS };
static const uint8_t vtx_block[32] = {
    V_X, V_X, V_X, V_X, V_Y, V_Y, V_Y, V_Y, V_Z, V_Z, V_Z, V_Z, V_W, V_W, V_W, V_W,
    V_L, V_L, V_L, V_A, V_F, V_F, V_F, V_F, V_U, V_U, V_U, V_U, V_V, V_V, V_V, V_V
};
static const uint8_t vtx_block_start[V_REGS] = { 0x00, 0x04, 0x08, 0x0c, 0x10, 0x13, 0x14, 0x18, 0x1c };
static const uint8_t vtx_block_len[V_REGS]   = { 4, 4, 4, 4, 3, 1, 4, 4, 4 };

/* Back buffer widths (XR300 bits 30:28). */
static const int back_width[8] = { 320, 640, 800, 512, 1024, 1152, 1280, 1600 };

struct pm3d_t {
    svga_t  *svga;
    uint32_t vram_mask;

    uint8_t  regs[0x100];
    uint32_t tlut[256];
    uint32_t internal[16][8]; /* XR314 through the XR310 index: stored only */

    uint16_t pushed;     /* stack registers pushed in this host access */
    int      start;      /* XR300 bit 31 written in this access */
    int      quick_vtx;  /* vertices since the last quick-started polygon */
    int      quick_pend; /* three vertices in, the polygon waits for its last value */

    uint8_t  bbox_result; /* XR300 bits 27:26, cleared when read */

    int      log; /* polygons left to log */
    uint32_t polys;
};

typedef struct {
    double x, y, z, w, l, a, f, u, v;
} pm3d_vtx_t;

static uint16_t
r16(const pm3d_t *p3d, int r)
{
    return p3d->regs[r] | (p3d->regs[r + 1] << 8);
}

static uint32_t
r32(const pm3d_t *p3d, int r)
{
    return r16(p3d, r) | ((uint32_t) r16(p3d, r + 2) << 16);
}

/* ------------------------------------------------------------------------- */
/* Pixels                                                                    */
/* ------------------------------------------------------------------------- */

static uint32_t
vram_read(const pm3d_t *p3d, uint32_t addr, int bytes)
{
    const uint8_t *vram = p3d->svga->vram;
    uint32_t       val  = 0;

    for (int i = 0; i < bytes; i++)
        val |= vram[(addr + i) & p3d->vram_mask] << (i << 3);
    return val;
}

static void
vram_write(pm3d_t *p3d, uint32_t addr, int bytes, uint32_t val)
{
    svga_t *svga = p3d->svga;

    for (int i = 0; i < bytes; i++) {
        const uint32_t a = (addr + i) & p3d->vram_mask;

        svga->vram[a]              = val >> (i << 3);
        svga->changedvram[a >> 12] = svga->monitor->mon_changeframecount;
    }
}

/* Destination formats (XR300 bits 14:12): 2 = 8-bit indexed, 3 = 8-bit
   direct (3:3:2), 4 = 15, 5 = 16, 7 = 32 bits per pixel (101 for 16 bpp
   as in the display formats, XR80). */
static int
dst_bytes(int fmt)
{
    switch (fmt) {
        case 4:
        case 5:
            return 2;
        case 7:
            return 4;
        default:
            return 1;
    }
}

static void
dst_unpack(int fmt, uint32_t p, int *r, int *g, int *b)
{
    switch (fmt) {
        case 4:
            *r = ((p >> 10) & 0x1f) << 3;
            *g = ((p >> 5) & 0x1f) << 3;
            *b = (p & 0x1f) << 3;
            break;
        case 5:
            *r = ((p >> 11) & 0x1f) << 3;
            *g = ((p >> 5) & 0x3f) << 2;
            *b = (p & 0x1f) << 3;
            break;
        case 7:
            *r = (p >> 16) & 0xff;
            *g = (p >> 8) & 0xff;
            *b = p & 0xff;
            break;
        default:
            *r = p & 0xe0;
            *g = (p << 3) & 0xe0;
            *b = (p << 6) & 0xc0;
            break;
    }
}

static uint32_t
dst_pack(int fmt, int r, int g, int b)
{
    switch (fmt) {
        case 4:
            return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
        case 5:
            return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        case 7:
            return (r << 16) | (g << 8) | b;
        default:
            return (r & 0xe0) | ((g >> 3) & 0x1c) | (b >> 6);
    }
}

/* Texture data dithering (XR300 bit 6): the texel's colour, after lighting
   and fog, is rounded to the destination's depth with a threshold that
   changes from pixel to pixel instead of being truncated. Random mode
   (bit 7 clear, what Alliance's driver sets for D3DRENDERSTATE_DITHERENABLE)
   takes the threshold from a hash of the pixel's position, standing in for
   the chip's undocumented generator; feed-forward mode (bit 7) carries
   each pixel's rounding error on to the next pixel of the span. */
static int
dst_steps(int fmt, int c)
{
    switch (fmt) {
        case 4:
            return 8;
        case 5:
            return (c == 1) ? 4 : 8;
        case 3:
            return (c == 2) ? 64 : 32;
        default:
            return 1;
    }
}

static void
dither_rgb(int fmt, int ff, int x, int y, int *rgb, int *err)
{
    uint32_t h = ((uint32_t) x * 0x9e3779b1u) ^ ((uint32_t) y * 0x85ebca77u);

    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    for (int c = 0; c < 3; c++) {
        const int step = dst_steps(fmt, c);
        int       v;

        if (step == 1)
            continue;
        if (ff) {
            int q;

            v      = rgb[c] + err[c];
            v      = (v < 0) ? 0 : ((v > 255) ? 255 : v);
            q      = MIN((v + step / 2) & ~(step - 1), 255 & ~(step - 1));
            err[c] = v - q;
            rgb[c] = q;
        } else {
            v      = rgb[c] + (int) ((h >> (c * 8)) & 0xff) * step / 256;
            rgb[c] = (v > 255) ? 255 : v;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Texture                                                                   */
/* ------------------------------------------------------------------------- */

/* One texture coordinate (texels, before wrapping) to a texel index along
   an axis of size n (a power of two): wrap, mirror or clamp (XR304 6/7). */
static int
tex_coord(const pm3d_t *p3d, double t, int n)
{
    const uint32_t c1 = r32(p3d, R_CTRL1);
    int            i  = (int) floor((c1 & C1_NO_ROUND) ? t : (t + 0.5 / 256.0));

    if (c1 & C1_CLAMP)
        return (i < 0) ? 0 : ((i >= n) ? (n - 1) : i);
    if ((c1 & C1_MIRROR) && (i & n))
        return (n - 1) - (i & (n - 1));
    return i & (n - 1);
}

/* The texel at (s, t), in texture widths and heights (U and V after the
   texture scale registers): its colour, alpha and, for the indexed formats,
   the index; returns 0 when texel transparency drops it. jx/jy move the
   sample by that many texels (address jitter). */
static int
tex_fetch(const pm3d_t *p3d, double s, double t, double jx, double jy, int *r, int *g, int *b, int *a, int *index)
{
    const uint16_t fmt  = r16(p3d, R_TEX_FMT);
    const int      w    = 8 << MIN((fmt >> 5) & 7, 5);
    const int      h    = 8 << MIN((fmt >> 8) & 7, 5);
    const int      x    = tex_coord(p3d, s * w + jx, w);
    const int      y    = tex_coord(p3d, t * h + jy, h);
    const uint32_t base = r32(p3d, R_TEX_BASE) & 0xffffff;
    const uint32_t key  = r32(p3d, R_XPARENT) & 0xffffff;
    uint32_t       texel;
    uint32_t       c;

    *a     = 0xff;
    *index = -1;
    switch (fmt & 7) {
        case 1: /* 4 bpp, through the TLUT; texel 0 in the low nibble */
            texel = vram_read(p3d, base + ((y * w + x) >> 1), 1);
            texel = (x & 1) ? (texel >> 4) : (texel & 0x0f);
            break;
        case 2: /* 8 bpp, through the TLUT */
            texel = vram_read(p3d, base + y * w + x, 1);
            break;
        case 3: /* 12 bpp: 4:4:4, alpha in the top nibble */
            texel = vram_read(p3d, base + (y * w + x) * 2, 2);
            break;
        case 4: /* 15 bpp, alpha in bit 15 */
        case 5: /* 16 bpp */
            texel = vram_read(p3d, base + (y * w + x) * 2, 2);
            break;
        default: /* 24 bpp, stored as 32 */
            texel = vram_read(p3d, base + (y * w + x) * 4, 4);
            break;
    }
    if ((r32(p3d, R_CTRL0) & C0_XPARENT) && (texel == (key & (((fmt & 7) <= 2) ? 0xff : 0xffffff))))
        return 0;

    switch (fmt & 7) {
        case 1:
        case 2:
            *index = (texel + p3d->regs[R_TEX_OFFSET]) & 0xff;
            c      = p3d->tlut[*index];
            *r     = (c >> 16) & 0xff;
            *g     = (c >> 8) & 0xff;
            *b     = c & 0xff;
            break;
        case 3:
            *r = ((texel >> 8) & 0x0f) * 0x11;
            *g = ((texel >> 4) & 0x0f) * 0x11;
            *b = (texel & 0x0f) * 0x11;
            *a = (texel >> 12) * 0x11;
            break;
        case 4:
            dst_unpack(4, texel, r, g, b);
            *a = (texel & 0x8000) ? 0xff : 0x00;
            break;
        case 5:
            dst_unpack(5, texel, r, g, b);
            break;
        default:
            dst_unpack(7, texel, r, g, b);
            *a = texel >> 24;
            break;
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Triangles                                                                 */
/* ------------------------------------------------------------------------- */

static void
vtx_get(const pm3d_t *p3d, int n, pm3d_vtx_t *v)
{
    const int g = R_STACK0 + n * 0x20;

    /* X and Y: 12.16 (the integer in bits 27:16). */
    v->x = (double) (((int32_t) (r32(p3d, g + 0x00) << 4)) >> 4) / 65536.0;
    v->y = (double) (((int32_t) (r32(p3d, g + 0x04) << 4)) >> 4) / 65536.0;
    v->z = (double) r32(p3d, g + 0x08) / 65536.0;
    /* W: 0.16 (its upper 0.8 in XR34D); in Gouraud mode, blue. */
    v->w = (double) r16(p3d, g + 0x0c) / 256.0;
    v->l = p3d->regs[g + 0x10];
    v->a = p3d->regs[g + 0x13];
    v->f = p3d->regs[g + 0x14];
    /* U and V: 0.8 in XR35A/XR35E with 16 more bits of fraction below, a
       fraction of the texture's size (texels / 256 here); in Gouraud mode
       green and blue, W red, as Alliance's Direct3D driver loads them. */
    v->u = (double) (r32(p3d, g + 0x18) & 0xffffff) / 65536.0;
    v->v = (double) (r32(p3d, g + 0x1c) & 0xffffff) / 65536.0;
}

/* A value across the triangle: a + dx * x + dy * y. */
typedef struct {
    double a, dx, dy;
} plane_t;

static void
plane_set(plane_t *p, const pm3d_vtx_t *v, const double *val, double inv_area)
{
    const double x1 = v[1].x - v[0].x;
    const double y1 = v[1].y - v[0].y;
    const double x2 = v[2].x - v[0].x;
    const double y2 = v[2].y - v[0].y;
    const double d1 = val[1] - val[0];
    const double d2 = val[2] - val[0];

    p->dx = (d1 * y2 - d2 * y1) * inv_area;
    p->dy = (d2 * x1 - d1 * x2) * inv_area;
    p->a  = val[0] - p->dx * v[0].x - p->dy * v[0].y;
}

static double
plane_at(const plane_t *p, double x, double y)
{
    return p->a + p->dx * x + p->dy * y;
}

static int
z_pass(int mode, uint16_t z, uint16_t old)
{
    switch (mode) {
        case 0:
            return 0;
        case 1:
            return z < old;
        case 2:
            return z == old;
        case 3:
            return z <= old;
        case 4:
            return z > old;
        case 5:
            return z != old;
        case 6:
            return z >= old;
        default:
            return 1;
    }
}

static inline int
clamp255(double v)
{
    return (v <= 0.0) ? 0 : ((v >= 255.0) ? 255 : (int) v);
}

/* Draws the triangle in the vertex stack. With check set, only runs the Z
   test over it for the bounding box check: returns bit 0 for a visible and
   bit 1 for an invisible pixel found. */
static int
pm3d_triangle(pm3d_t *p3d, int check)
{
    const uint32_t c0       = r32(p3d, R_CTRL0);
    const uint32_t c1       = r32(p3d, R_CTRL1);
    const int      fmt      = (c0 >> 12) & 7;
    const int      bpp      = dst_bytes(fmt);
    const int      width    = back_width[(c0 >> 28) & 7];
    const uint32_t pitch    = width * bpp;
    const uint32_t base     = r32(p3d, R_BACK_BASE) & 0xffffff;
    const uint32_t zbase    = r32(p3d, R_Z_BASE) & 0xffffff;
    const int      zmode    = (c1 >> 13) & 7;
    const uint16_t zfront   = r16(p3d, R_Z_FRONT);
    const uint16_t zback    = r16(p3d, R_Z_BACK);
    const int      textured = !!(c0 & C0_TEXTURE);
    const int      gouraud  = !textured && (c0 & C0_GOURAUD);
    /* Texture scale (16.17): U (0.8) * factor (8.8) + offset (1.8), in
       texture sizes. */
    const double   ufac     = r16(p3d, R_U_FACTOR) / 65536.0;
    const double   vfac     = r16(p3d, R_V_FACTOR) / 65536.0;
    const double   uoff     = (r16(p3d, R_U_OFFSET) & 0x1ff) / 256.0;
    const double   voff     = (r16(p3d, R_V_OFFSET) & 0x1ff) / 256.0;
    const uint32_t fog      = r32(p3d, R_FOG);
    pm3d_vtx_t     v[3];
    double         val[3];
    double         area;
    double         inv;
    plane_t        pz, pw, puw, pvw, pl, pa, pf, pr, pg, pb;
    int            persp;
    int            x0, x1, y0, y1;
    int            found = 0;

    /* Stack 2 is the oldest vertex: the first of the triangle. */
    for (int i = 0; i < 3; i++)
        vtx_get(p3d, 2 - i, &v[i]);
    area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
    if (fabs(area) < 1e-9)
        return 0;
    inv = 1.0 / area;

#define PLANE(p, expr)                    \
    do {                                  \
        for (int i = 0; i < 3; i++)       \
            val[i] = (expr);              \
        plane_set(&(p), v, val, inv);     \
    } while (0)

    PLANE(pz, v[i].z);
    PLANE(pl, v[i].l);
    PLANE(pa, v[i].a);
    PLANE(pf, v[i].f);
    /* Perspective: U and V are interpolated as U * W and V * W, W linearly
       (the engine's UW/VW registers). All-zero or equal W is affine. */
    persp = textured && (v[0].w > 0.0) && (v[1].w > 0.0) && (v[2].w > 0.0) &&
            ((v[0].w != v[1].w) || (v[0].w != v[2].w));
    if (textured) {
        PLANE(pw, persp ? v[i].w : 1.0);
        PLANE(puw, (v[i].u * ufac + uoff) * (persp ? v[i].w : 1.0));
        PLANE(pvw, (v[i].v * vfac + voff) * (persp ? v[i].w : 1.0));
    } else {
        PLANE(pr, gouraud ? v[i].w : v[2].w);
        PLANE(pg, gouraud ? v[i].u : v[2].u);
        PLANE(pb, gouraud ? v[i].v : v[2].v);
    }
#undef PLANE

    x0 = (int) floor(MIN(MIN(v[0].x, v[1].x), v[2].x));
    x1 = (int) ceil(MAX(MAX(v[0].x, v[1].x), v[2].x));
    y0 = (int) floor(MIN(MIN(v[0].y, v[1].y), v[2].y));
    y1 = (int) ceil(MAX(MAX(v[0].y, v[1].y), v[2].y));
    x0 = MAX(x0, 0);
    y0 = MAX(y0, 0);
    x1 = MIN(x1, width);
    y1 = MIN(y1, 4096);
    if (c0 & C0_CLIP) {
        x0 = MAX(x0, r16(p3d, R_CLIP_L) & 0xfff);
        y0 = MAX(y0, r16(p3d, R_CLIP_T) & 0xfff);
        x1 = MIN(x1, (r16(p3d, R_CLIP_R) & 0xfff) + 1);
        y1 = MIN(y1, (r16(p3d, R_CLIP_B) & 0xfff) + 1);
    }

    for (int y = y0; y < y1; y++) {
        const double py     = y + 0.5;
        int          err[3] = { 0, 0, 0 }; /* feed-forward dither, per span */

        for (int x = x0; x < x1; x++) {
            const double px = x + 0.5;
            int          inside = 1;
            uint32_t     zaddr;
            uint16_t     z;
            int          r, g, b, a, index;

            /* Edge functions with the top-left rule, either winding. */
            for (int e = 0; (e < 3) && inside; e++) {
                const pm3d_vtx_t *p = &v[e];
                const pm3d_vtx_t *q = &v[(e + 1) % 3];
                const double      ex = q->x - p->x;
                const double      ey = q->y - p->y;
                double            d  = (ex * (py - p->y) - ey * (px - p->x)) * ((area > 0.0) ? 1.0 : -1.0);

                if ((d < 0.0) || ((d == 0.0) && !((ey == 0.0) ? ((area > 0.0) ? (ex < 0.0) : (ex > 0.0)) : ((area > 0.0) ? (ey > 0.0) : (ey < 0.0)))))
                    inside = 0;
            }
            if (!inside)
                continue;

            {
                const double zf = plane_at(&pz, px, py);

                z = (zf <= 0.0) ? 0 : ((zf >= 65535.0) ? 65535 : (uint16_t) zf);
            }
            if ((z < zfront) || (z > zback))
                continue;
            zaddr = (c0 & C0_Z_TILED) ? (zbase + (((y & 63) << 6) + (x & 63)) * 2) : (zbase + (y * width + x) * 2);
            if (c0 & C0_Z_READ) {
                if (!z_pass(zmode, z, vram_read(p3d, zaddr, 2))) {
                    found |= 2;
                    continue;
                }
            }
            found |= 1;
            if (check)
                continue;

            index = -1;
            if (textured) {
                const double w = plane_at(&pw, px, py);
                double       s = plane_at(&puw, px, py);
                double       t = plane_at(&pvw, px, py);

                if (persp && (w > 0.0)) {
                    s /= w;
                    t /= w;
                }
                /* Address jitter (XR300 bit 5; Alliance's driver sets it
                   for linear filtering, the chip having no bilinear
                   unit): each pixel of a 2x2 block samples a quarter of a
                   texel away in its own direction, so neighbouring pixels
                   mix neighbouring texels. The chip's pattern is not
                   known; this one is ours. */
                static const double jit[4][2] = { { -0.25, -0.25 }, { 0.25, 0.25 }, { 0.25, -0.25 }, { -0.25, 0.25 } };
                const int           j        = (c0 & C0_JITTER) ? (((y & 1) << 1) | (x & 1)) : -1;

                if (!tex_fetch(p3d, s, t, (j >= 0) ? jit[j][0] : 0.0, (j >= 0) ? jit[j][1] : 0.0, &r, &g, &b, &a, &index))
                    continue;
                if (!((c1 & C1_SRC_ALPHA) && (p3d->regs[R_TEX_FMT] & 0x08)))
                    a = 0xff;
                if (c0 & C0_LIGHT) {
                    const int l = clamp255(plane_at(&pl, px, py)) + 1;

                    r = (r * l) >> 8;
                    g = (g * l) >> 8;
                    b = (b * l) >> 8;
                }
            } else {
                r = clamp255(plane_at(&pr, px, py));
                g = clamp255(plane_at(&pg, px, py));
                b = clamp255(plane_at(&pb, px, py));
                a = 0xff;
            }
            if (c0 & C0_FOG) {
                const int f = clamp255(plane_at(&pf, px, py));

                r = (r * f + ((fog >> 16) & 0xff) * (255 - f)) / 255;
                g = (g * f + ((fog >> 8) & 0xff) * (255 - f)) / 255;
                b = (b * f + (fog & 0xff) * (255 - f)) / 255;
                index = -1;
            }
            if (c0 & C0_VTX_ALPHA)
                a = (a * clamp255(plane_at(&pa, px, py))) / 255;
            if (c1 & C1_ALPHA_POL)
                a = 255 - a;

            {
                const uint32_t addr = base + y * pitch + x * bpp;
                uint32_t       out;

                if ((a < 255) && (fmt != 2)) {
                    int dr, dg, db;

                    dst_unpack(fmt, vram_read(p3d, addr, bpp), &dr, &dg, &db);
                    r = (r * a + dr * (255 - a)) / 255;
                    g = (g * a + dg * (255 - a)) / 255;
                    b = (b * a + db * (255 - a)) / 255;
                }
                if (textured && (c0 & C0_DITHER) && (index < 0)) {
                    int rgb[3] = { r, g, b };

                    dither_rgb(fmt, !!(c0 & C0_DITHER_FF), x, y, rgb, err);
                    r = rgb[0];
                    g = rgb[1];
                    b = rgb[2];
                }
                /* An 8-bit indexed destination takes a texel's index as it
                   is. */
                out = ((fmt == 2) && (index >= 0)) ? (uint32_t) index : dst_pack(fmt, r, g, b);
                vram_write(p3d, addr, bpp, out);
            }
            if ((c0 & C0_Z_WRITE) && (!(c0 & C0_Z_READ) || (zmode != 0)))
                vram_write(p3d, zaddr, 2, z);
        }
    }

    if (p3d->log > 0) {
        p3d->log--;
        pclog("PM3D: tri %u c0 %08X c1 %08X tex %06X fmt %04X+%02X uv %04X+%04X %04X+%04X back %06X z %06X %s\n",
              p3d->polys, c0, c1, r32(p3d, R_TEX_BASE) & 0xffffff, r16(p3d, R_TEX_FMT), p3d->regs[R_TEX_OFFSET],
              r16(p3d, R_U_FACTOR), r16(p3d, R_U_OFFSET), r16(p3d, R_V_FACTOR), r16(p3d, R_V_OFFSET), base, zbase,
              check ? "(check)" : "");
        for (int i = 0; i < 3; i++)
            pclog("PM3D:   v%i x %.3f y %.3f z %.1f w %.4f l %g a %g f %g u %.4f v %.4f\n", i, v[i].x, v[i].y,
                  v[i].z, v[i].w / 256.0, v[i].l, v[i].a, v[i].f, v[i].u, v[i].v);
    }
    return found;
}

/* XR300 bit 31: draw the stack's triangle, or with bit 3, load the TLUT
   from the texture map (256 dwords of 00RRGGBBh, 16 for 4-bit texels: the
   palette cached off-screen). */
static void
pm3d_start(pm3d_t *p3d)
{
    const uint32_t c0 = r32(p3d, R_CTRL0);

    p3d->polys++;
    if (c0 & C0_TLUT_LOAD) {
        const uint32_t base = r32(p3d, R_TEX_BASE) & 0xffffff;
        const int      n    = ((p3d->regs[R_TEX_FMT] & 7) == 1) ? 16 : 256;

        for (int i = 0; i < n; i++)
            p3d->tlut[i] = vram_read(p3d, base + i * 4, 4) & 0xffffff;
        if (p3d->log > 0) {
            p3d->log--;
            pclog("PM3D: TLUT load from %06X (%i)\n", base, n);
        }
        return;
    }

    /* Bounding box (bits 25:24): 2 = abort if a pixel fails, 3 = abort if
       some pass and some fail. The results (bits 27:26) gather until read:
       2 all visible, 1 all invisible, 3 mixed. */
    if (c0 & (3u << 24)) {
        const int found = pm3d_triangle(p3d, 1);

        p3d->bbox_result |= (found == 1) ? 2 : ((found == 2) ? 1 : ((found == 3) ? 3 : 0));
        if ((((c0 >> 24) & 3) == 2) && (found & 2))
            return;
        if ((((c0 >> 24) & 3) == 3) && (found == 3))
            return;
    }
    pm3d_triangle(p3d, 0);
}

/* ------------------------------------------------------------------------- */
/* Registers                                                                 */
/* ------------------------------------------------------------------------- */

uint8_t
pm3d_read(pm3d_t *p3d, uint32_t addr)
{
    const int r = (addr - PM3D_REG_BASE) & 0xff;
    uint8_t   ret;

    switch (r) {
        case R_CTRL0 + 3:
            /* Bounding box results, cleared by the read; the start bit
               reads back clear (the polygon is done). */
            ret              = (p3d->regs[r] & 0x73) | (p3d->bbox_result << 2);
            p3d->bbox_result = 0;
            break;
        case R_INT_DATA ... R_INT_DATA + 3:
            ret = p3d->internal[(p3d->regs[R_INT_INDEX] >> 4) & 0x0f][p3d->regs[R_INT_INDEX] & 7] >> ((r & 3) << 3);
            break;
        default:
            ret = p3d->regs[r];
            break;
    }
    return ret;
}

void
pm3d_write(pm3d_t *p3d, uint32_t addr, uint8_t val)
{
    const int r = (addr - PM3D_REG_BASE) & 0xff;

    if (p3d->log < 0)
        pclog("PM3D: W %03X = %02X\n", addr, val);

    /* Stack 0: the first byte of a register written in an access pushes
       that register's older values down (unless XR304 bit 11 turns the
       stack off). */
    if ((r >= R_STACK0) && (r < R_STACK0 + 0x20) && !(p3d->regs[R_CTRL1 + 1] & (C1_NO_STACK >> 8))) {
        const int blk = vtx_block[r - R_STACK0];

        if (!(p3d->pushed & (1 << blk))) {
            const int s = R_STACK0 + vtx_block_start[blk];

            p3d->pushed |= 1 << blk;
            if (blk == V_X) {
                /* Quick start: the vertex before this one completed a
                   polygon. */
                if (p3d->quick_pend) {
                    p3d->quick_pend = 0;
                    pm3d_start(p3d);
                }
                p3d->quick_vtx++;
            }
            memcpy(&p3d->regs[s + 0x40], &p3d->regs[s + 0x20], vtx_block_len[blk]);
            memcpy(&p3d->regs[s + 0x20], &p3d->regs[s], vtx_block_len[blk]);
        }
    }

    p3d->regs[r] = val;
    switch (r) {
        case R_CTRL0 + 3:
            if (val & 0x80)
                p3d->start = 1;
            break;
        case R_INT_DATA ... R_INT_DATA + 3: {
            uint32_t *reg = &p3d->internal[(p3d->regs[R_INT_INDEX] >> 4) & 0x0f][p3d->regs[R_INT_INDEX] & 7];

            *reg = (*reg & ~(0xffu << ((r & 3) << 3))) | ((uint32_t) val << ((r & 3) << 3));
            break;
        }
        default:
            break;
    }
}

void
pm3d_access_done(pm3d_t *p3d)
{
    const uint32_t c0 = r32(p3d, R_CTRL0);

    p3d->pushed = 0;
    if (p3d->start) {
        p3d->start      = 0;
        p3d->quick_vtx  = 0;
        p3d->quick_pend = 0;
        p3d->regs[R_CTRL0 + 3] &= 0x7f;
        pm3d_start(p3d);
        return;
    }
    /* Quick start (bits 2:1): lists every third vertex, strips from the
       third on. The polygon is drawn when the next vertex begins or XR300
       is written, so the last vertex has all its values. */
    if ((c0 & C0_QUICK_LIST) && (p3d->quick_vtx >= 3)) {
        p3d->quick_pend = 1;
        if ((c0 & C0_QUICK_MASK) == C0_QUICK_LIST)
            p3d->quick_vtx = 0;
        else
            p3d->quick_vtx = 2;
    }
}

uint8_t
pm3d_tlut_read(pm3d_t *p3d, uint32_t off)
{
    off &= PM3D_TLUT_SIZE - 1;
    return p3d->tlut[off >> 2] >> ((off & 3) << 3);
}

void
pm3d_tlut_write(pm3d_t *p3d, uint32_t off, uint8_t val)
{
    uint32_t *e;

    off &= PM3D_TLUT_SIZE - 1;
    e  = &p3d->tlut[off >> 2];
    *e = (*e & ~(0xffu << ((off & 3) << 3))) | ((uint32_t) val << ((off & 3) << 3));
    *e &= 0xffffff;
}

void
pm3d_debug(pm3d_t *p3d, const char *args)
{
    char line[256];
    int  n;

    while (*args == ' ')
        args++;
    if (!strncmp(args, "log", 3)) {
        p3d->log = atoi(args + 3);
        pclog("PM3D: logging %i polygons%s\n", p3d->log, (p3d->log < 0) ? " (and every register write)" : "");
        return;
    }
    pclog("PM3D: %u polygons\n", p3d->polys);
    for (int row = 0; row < 0x100; row += 0x20) {
        n = 0;
        for (int i = row; i < row + 0x20; i++)
            n += sprintf(line + n, "%02X", p3d->regs[i]);
        pclog("PM3D: XR%03X %s\n", PM3D_REG_BASE + row, line);
    }
    for (int i = 0; i < 256; i += 8)
        pclog("PM3D: TLUT %02X %06X %06X %06X %06X %06X %06X %06X %06X\n", i, p3d->tlut[i], p3d->tlut[i + 1],
              p3d->tlut[i + 2], p3d->tlut[i + 3], p3d->tlut[i + 4], p3d->tlut[i + 5], p3d->tlut[i + 6],
              p3d->tlut[i + 7]);
}

void
pm3d_reset(pm3d_t *p3d)
{
    memset(p3d->regs, 0, sizeof(p3d->regs));
    memset(p3d->internal, 0, sizeof(p3d->internal));
    p3d->regs[R_Z_BACK]     = 0xff;
    p3d->regs[R_Z_BACK + 1] = 0xff;
    p3d->regs[R_REINTERP]   = 0x0f;
    p3d->pushed             = 0;
    p3d->start              = 0;
    p3d->quick_vtx          = 0;
    p3d->quick_pend         = 0;
    p3d->bbox_result        = 0;
}

pm3d_t *
pm3d_init(svga_t *svga, uint32_t vram_mask)
{
    pm3d_t *p3d = calloc(1, sizeof(pm3d_t));

    p3d->svga      = svga;
    p3d->vram_mask = vram_mask;
    pm3d_reset(p3d);
    return p3d;
}

void
pm3d_close(pm3d_t *p3d)
{
    free(p3d);
}
