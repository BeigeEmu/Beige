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
 *          With the device's gpu_raster option the triangles are shaded on
 *          the host GPU (Vulkan), to the bit as here: see "The Vulkan lane".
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
#include <beige/vid_vga_core.h>
#include <beige/vid_alliance_3d.h>
#include <beige/plat_unused.h>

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

    uint8_t           *vover; /* the verify replay's copy of VRAM, NULL: svga->vram */
    struct pm3d_gpu_t *gpu;   /* the Vulkan lane, NULL when off */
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
    const uint8_t *vram = p3d->vover ? p3d->vover : p3d->svga->vram;
    uint32_t       val  = 0;

    for (int i = 0; i < bytes; i++)
        val |= vram[(addr + i) & p3d->vram_mask] << (i << 3);
    return val;
}

static void
vram_write(pm3d_t *p3d, uint32_t addr, int bytes, uint32_t val)
{
    svga_t *svga = p3d->svga;

    if (p3d->vover) {
        for (int i = 0; i < bytes; i++)
            p3d->vover[(addr + i) & p3d->vram_mask] = val >> (i << 3);
        return;
    }
    for (int i = 0; i < bytes; i++) {
        const uint32_t a = (addr + i) & p3d->vram_mask;

        svga->vram[a] = val >> (i << 3);
        if (svga->vgacore)
            vgacore_mark(svga, a);
        else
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

/* A triangle's setup, from the vertex stack and the registers: its
   vertices, the planes of its values and the pixels it may cover. The
   GPU lane takes the same setup. */
typedef struct {
    pm3d_vtx_t v[3];
    double     area;
    plane_t    pz, pw, puw, pvw, pl, pa, pf, pr, pg, pb;
    int        persp;
    int        x0, x1, y0, y1;
} pm3d_setup_t;

/* 0 for a triangle with no area. */
static int
pm3d_setup(const pm3d_t *p3d, pm3d_setup_t *st)
{
    const uint32_t c0       = r32(p3d, R_CTRL0);
    const int      width    = back_width[(c0 >> 28) & 7];
    const int      textured = !!(c0 & C0_TEXTURE);
    const int      gouraud  = !textured && (c0 & C0_GOURAUD);
    /* Texture scale (16.17): U (0.8) * factor (8.8) + offset (1.8), in
       texture sizes. */
    const double   ufac     = r16(p3d, R_U_FACTOR) / 65536.0;
    const double   vfac     = r16(p3d, R_V_FACTOR) / 65536.0;
    const double   uoff     = (r16(p3d, R_U_OFFSET) & 0x1ff) / 256.0;
    const double   voff     = (r16(p3d, R_V_OFFSET) & 0x1ff) / 256.0;
    pm3d_vtx_t    *v        = st->v;
    double         val[3];
    double         area;
    double         inv;
    int            x0, x1, y0, y1;

    memset(st, 0, sizeof(*st));
    /* Stack 2 is the oldest vertex: the first of the triangle. */
    for (int i = 0; i < 3; i++)
        vtx_get(p3d, 2 - i, &v[i]);
    area     = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
    st->area = area;
    if (fabs(area) < 1e-9)
        return 0;
    inv = 1.0 / area;

#define PLANE(p, expr)                    \
    do {                                  \
        for (int i = 0; i < 3; i++)       \
            val[i] = (expr);              \
        plane_set(&(p), v, val, inv);     \
    } while (0)

    PLANE(st->pz, v[i].z);
    PLANE(st->pl, v[i].l);
    PLANE(st->pa, v[i].a);
    PLANE(st->pf, v[i].f);
    /* Perspective: U and V are interpolated as U * W and V * W, W linearly
       (the engine's UW/VW registers). All-zero or equal W is affine. */
    st->persp = textured && (v[0].w > 0.0) && (v[1].w > 0.0) && (v[2].w > 0.0) &&
                ((v[0].w != v[1].w) || (v[0].w != v[2].w));
    if (textured) {
        PLANE(st->pw, st->persp ? v[i].w : 1.0);
        PLANE(st->puw, (v[i].u * ufac + uoff) * (st->persp ? v[i].w : 1.0));
        PLANE(st->pvw, (v[i].v * vfac + voff) * (st->persp ? v[i].w : 1.0));
    } else {
        PLANE(st->pr, gouraud ? v[i].w : v[2].w);
        PLANE(st->pg, gouraud ? v[i].u : v[2].u);
        PLANE(st->pb, gouraud ? v[i].v : v[2].v);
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
    st->x0 = x0;
    st->x1 = x1;
    st->y0 = y0;
    st->y1 = y1;
    return 1;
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
    const uint32_t fog      = r32(p3d, R_FOG);
    pm3d_setup_t   st;
    const pm3d_vtx_t *v     = st.v;
    double         area;
    plane_t        pz, pw, puw, pvw, pl, pa, pf, pr, pg, pb;
    int            persp;
    int            x0, x1, y0, y1;
    int            found = 0;

    if (!pm3d_setup(p3d, &st))
        return 0;
    area  = st.area;
    pz    = st.pz;
    pw    = st.pw;
    puw   = st.puw;
    pvw   = st.pvw;
    pl    = st.pl;
    pa    = st.pa;
    pf    = st.pf;
    pr    = st.pr;
    pg    = st.pg;
    pb    = st.pb;
    persp = st.persp;
    x0    = st.x0;
    x1    = st.x1;
    y0    = st.y0;
    y1    = st.y1;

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

/* ------------------------------------------------------------------------- */
/* The Vulkan lane                                                           */
/* ------------------------------------------------------------------------- */

/* With the gpu_raster option, triangles are set up here as for the CPU
   (pm3d_setup) and gathered into a batch that a compute kernel
   (vid_alliance_3d_gpu.comp) shades on the host GPU, in double precision
   and with the CPU's operations in the CPU's order, so the result is the
   CPU renderer's to the bit. Each invocation owns the pixels of one class
   (x mod gx, y mod gy) and shades them triangle by triangle, row by row,
   as the CPU does: pixels that share bytes -- the 64x64 tiled Z buffer
   gives every 64th pixel the same Z word -- fall in one class (gx and gy
   divide 64 then).

   A batch's colour and Z bytes, and the textures it reads, go up before
   it and its colour and Z bytes come back after it. Anything else that
   reads or writes video memory (the host's accesses, the 2D engine, a
   TLUT load, a bounding box check, the display at vsync) first syncs:
   pm3d_sync() submits the batch and waits for it. One batch is in flight
   while the next one is gathered.

   Triangles the kernel cannot take are drawn on the CPU (after a sync),
   and the first of each reason is logged: feed-forward dithering (an error
   carried along the span), bounding box checks (their result is wanted at
   once), the polygon log (debug_cmd), a texture or a Z buffer that shares
   bytes with what the triangle draws, bytes past the end of video memory.
   A triangle whose bytes meet a batch's in another layout (a texture the
   batch draws into, another destination format...) ends that batch first.

   AT3D_GPU_VERIFY=1: every batch is shaded again on the CPU, serially,
   into a copy of video memory taken before it, and the two compared. */

static int  pm3d_gpu_add(pm3d_t *p3d);
static void pm3d_gpu_close(pm3d_t *p3d);

enum {
    G_FB_FFDITHER, /* feed-forward dithering */
    G_FB_BBOX,     /* a bounding box check */
    G_FB_LOG,      /* the polygon log */
    G_FB_SELFTEX,  /* the texture shares bytes with the triangle's colour or Z */
    G_FB_ZCOL,     /* the colour and Z buffers share bytes */
    G_FB_PASTVRAM, /* bytes past the end of video memory */
    G_FB_SUBMIT,   /* vkQueueSubmit failed: the batch shaded on the CPU */
    G_FB_COUNT
};

static const char *const g_fb_name[G_FB_COUNT] = {
    "feed-forward dithering",
    "bounding box check",
    "polygon log",
    "texture shares bytes with the triangle's colour or Z",
    "colour and Z buffers share bytes",
    "bytes past the end of video memory",
    "vkQueueSubmit failed"
};

#ifndef PM3D_GPU_HAVE_VULKAN

static struct pm3d_gpu_t *
pm3d_gpu_init(UNUSED(pm3d_t *p3d))
{
    pclog("AT3D GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return NULL;
}

static void
pm3d_gpu_close(UNUSED(pm3d_t *p3d))
{
}

static int
pm3d_gpu_add(UNUSED(pm3d_t *p3d))
{
    return 0;
}

void
pm3d_sync(UNUSED(pm3d_t *p3d))
{
}

static void
pm3d_gpu_debug(UNUSED(pm3d_t *p3d))
{
}

static void
pm3d_gpu_fb(UNUSED(pm3d_t *p3d), UNUSED(int why))
{
}

#else

#    include <beige/vid_alliance_vk.h>
#    include <beige/alliance_3d_gpu_spv.h>

#    define G_TRIS   4096
#    define G_STATES 256
#    define G_REGS   16    /* colour and Z regions of a batch */
#    define G_TEXR   64    /* texture ranges of a batch */
#    define G_PIXELS (4u << 20) /* bounding box pixels in a batch */

/* Records as the kernel reads them (std430). */
typedef struct {
    uint32_t regs[64];  /* XR300-XR3FF, the vertex stacks zeroed */
    uint32_t tlut[256];
} g_state_t;

typedef struct {
    double  vx[3], vy[3];
    double  pl[30]; /* a, dx, dy of Z, L, A, F, W, UW, VW, R, G, B */
    int32_t state, x0, x1, y0, y1, flags, pad[2];
} g_tri_t;

#    define G_TEXTURED 1
#    define G_PERSP    4
#    define G_POSITIVE 8

_Static_assert(sizeof(g_state_t) == 320 * 4, "g_state_t layout");
_Static_assert(sizeof(g_tri_t) == 320, "g_tri_t layout");

typedef struct {
    uint32_t lo, hi; /* [lo, hi) */
} g_rng_t;

typedef struct {
    int      kind; /* 0 colour, 1 Z */
    uint32_t key[3];
    g_rng_t  r;
} g_reg_t;

typedef struct {
    int      ntris, nstates, tiled;
    uint64_t pixels;
    g_reg_t  reg[G_REGS];
    int      nreg;
    g_rng_t  tex[G_TEXR];
    int      ntex;
    g_rng_t  down[G_REGS];
    int      ndown;
} g_batch_t;

typedef struct pm3d_gpu_t {
    at3d_vk_t  vk;
    int          build;  /* the slot being gathered */
    int          flight; /* the slot in flight, -1 none */
    g_batch_t    b[2];
    uint8_t    (*snap[2])[0x100]; /* each triangle's registers, for the CPU */
    g_state_t   *cstate[2];
    int32_t     *tstate[2];
    g_rng_t      up[G_REGS + G_TEXR];
    VkBufferCopy cp[G_REGS + G_TEXR];
    int          verify;
    uint8_t     *pre; /* verify: video memory before the batch in flight */
    uint64_t     batches, tris, cpu_tris, up_bytes, down_bytes, us_wait, ts_ns;
    uint64_t     verified, bad_batches, bad_bytes;
    uint64_t     fb[G_FB_COUNT];
} pm3d_gpu_t;

static void
pm3d_gpu_fb(pm3d_t *p3d, int why)
{
    pm3d_gpu_t *g = p3d->gpu;

    if (!g)
        return;
    if (!g->fb[why]++)
        pclog("AT3D GPU: %s: drawn on the CPU (first time; counts at close and in \"dev pm 3d\")\n", g_fb_name[why]);
    g->cpu_tris++;
}

static struct pm3d_gpu_t *
pm3d_gpu_init(pm3d_t *p3d)
{
    pm3d_gpu_t            *g = calloc(1, sizeof(pm3d_gpu_t));
    const at3d_vk_desc_t d = {
        .tag          = "AT3D GPU",
        .app_name     = "Beige Alliance AT3D",
        .vram_size    = p3d->vram_mask + 1,
        .tex_arena    = 4096,
        .rec_size     = { sizeof(g_state_t) * G_STATES, sizeof(g_tri_t) * G_TRIS, 256, 256 },
        .spv          = (const uint32_t *) at3d_gpu_spv,
        .spv_size     = sizeof(at3d_gpu_spv),
        .queries      = 2,
        .slots        = 2,
        .push_size    = 16,
        .vram         = NULL,
        .need_float64 = 1
    };
    const char *v = getenv("AT3D_GPU_VERIFY");

    if (!g)
        return NULL;
    if (getenv("AT3D_VK_SLOTS"))
        pclog("AT3D GPU: AT3D_VK_SLOTS is ignored, the lane uses two\n");
    if (!at3d_vk_open(&g->vk, &d)) {
        free(g);
        return NULL;
    }
    if (g->vk.nslots != 2) {
        at3d_vk_log("AT3D GPU: %d slots, the lane needs two: 3D stays on the CPU\n", g->vk.nslots);
        at3d_vk_close(&g->vk);
        free(g);
        return NULL;
    }
    for (int i = 0; i < 2; i++) {
        g->snap[i]   = calloc(G_TRIS, 0x100);
        g->cstate[i] = calloc(G_STATES, sizeof(g_state_t));
        g->tstate[i] = calloc(G_TRIS, sizeof(int32_t));
    }
    g->verify = v && (*v == '1');
    if (g->verify)
        g->pre = malloc(p3d->vram_mask + 1);
    g->flight = -1;
    pclog("AT3D GPU: 3D on the host GPU%s\n", g->verify ? ", every batch verified against the CPU (AT3D_GPU_VERIFY)" : "");
    return g;
}

static int
g_overlap(const g_rng_t *a, const g_rng_t *b)
{
    return (a->lo < b->hi) && (b->lo < a->hi);
}

/* Sort and merge into disjoint ranges (in place); the new count. */
static int
g_merge(g_rng_t *r, int n)
{
    int m = 0;

    for (int i = 1; i < n; i++) {
        const g_rng_t t = r[i];
        int           j = i - 1;

        while ((j >= 0) && (r[j].lo > t.lo)) {
            r[j + 1] = r[j];
            j--;
        }
        r[j + 1] = t;
    }
    for (int i = 0; i < n; i++) {
        if (m && (r[i].lo <= r[m - 1].hi))
            r[m - 1].hi = MAX(r[m - 1].hi, r[i].hi);
        else
            r[m++] = r[i];
    }
    return m;
}

/* Shade slot <s>'s triangles on the CPU, into <vbuf> (NULL: video memory). */
static void
g_replay(pm3d_t *p3d, int s, uint8_t *vbuf)
{
    pm3d_gpu_t *g   = p3d->gpu;
    const int   log = p3d->log;
    uint8_t     regs[0x100];
    uint32_t    tlut[256];

    memcpy(regs, p3d->regs, sizeof(regs));
    memcpy(tlut, p3d->tlut, sizeof(tlut));
    p3d->log   = 0;
    p3d->vover = vbuf;
    for (int i = 0; i < g->b[s].ntris; i++) {
        memcpy(p3d->regs, g->snap[s][i], 0x100);
        memcpy(p3d->tlut, g->cstate[s][g->tstate[s][i]].tlut, sizeof(tlut));
        pm3d_triangle(p3d, 0);
    }
    p3d->vover = NULL;
    p3d->log   = log;
    memcpy(p3d->regs, regs, sizeof(regs));
    memcpy(p3d->tlut, tlut, sizeof(tlut));
}

/* Wait for the batch in flight and copy its bytes back. */
static void
g_complete(pm3d_t *p3d)
{
    pm3d_gpu_t     *g     = p3d->gpu;
    const int       s     = g->flight;
    g_batch_t      *b     = &g->b[s];
    svga_t         *svga  = p3d->svga;
    const uint8_t  *stage = (const uint8_t *) g->vk.b[AT3D_VK_B_VSTAGE].map;
    uint64_t        t0;

    if (s < 0)
        return;
    t0 = at3d_vk_now_us();
    g->vk.vkWaitForFences(g->vk.dev, 1, &g->vk.slot[s].fence, VK_TRUE, UINT64_MAX);
    g->us_wait += at3d_vk_now_us() - t0;
    if (g->vk.slot[s].qpool) {
        uint64_t ts[2];

        if (g->vk.vkGetQueryPoolResults(g->vk.dev, g->vk.slot[s].qpool, 0, 2, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT)
            == VK_SUCCESS)
            g->ts_ns += (uint64_t) ((double) (ts[1] - ts[0]) * g->vk.ts_period);
    }
    for (int i = 0; i < b->ndown; i++) {
        const g_rng_t *r = &b->down[i];

        memcpy(svga->vram + r->lo, stage + r->lo, r->hi - r->lo);
        if (svga->vgacore) {
            /* The new core's marks: one a KB (its buckets are 1 KB or more). */
            for (uint32_t a = r->lo; a < r->hi; a += 0x400)
                vgacore_mark(svga, a);
            vgacore_mark(svga, r->hi - 1);
        } else {
            for (uint32_t pg = r->lo >> 12; pg <= ((r->hi - 1) >> 12); pg++)
                svga->changedvram[pg] = svga->monitor->mon_changeframecount;
        }
        g->down_bytes += r->hi - r->lo;
    }
    if (g->verify && g->pre) {
        uint64_t bad = 0;

        g_replay(p3d, s, g->pre);
        for (int i = 0; i < b->ndown; i++) {
            const g_rng_t *r = &b->down[i];

            for (uint32_t a = r->lo; a < r->hi; a++) {
                if (g->pre[a] != svga->vram[a]) {
                    if ((bad < 8) && (g->bad_batches < 16))
                        pclog("AT3D GPU: verify: batch %llu byte %06X GPU %02X CPU %02X\n", (unsigned long long) g->batches, a,
                              svga->vram[a], g->pre[a]);
                    bad++;
                }
            }
        }
        g->verified++;
        if (bad) {
            g->bad_batches++;
            g->bad_bytes += bad;
            pclog("AT3D GPU: verify: batch %llu (%i triangles) differs in %llu bytes\n", (unsigned long long) g->batches,
                  b->ntris, (unsigned long long) bad);
        } else if (!(g->verified & 255))
            pclog("AT3D GPU: verify: %llu batches checked, %llu differed\n", (unsigned long long) g->verified,
                  (unsigned long long) g->bad_batches);
    }
    memset(b, 0, sizeof(*b));
    g->flight = -1;
}

/* Submit the batch being gathered (after the one in flight is done). */
static void
g_submit(pm3d_t *p3d)
{
    pm3d_gpu_t     *g     = p3d->gpu;
    const int       s     = g->build;
    g_batch_t      *b     = &g->b[s];
    svga_t         *svga  = p3d->svga;
    uint8_t        *stage = (uint8_t *) g->vk.b[AT3D_VK_B_VSTAGE].map;
    at3d_vk_slot_t *sl  = &g->vk.slot[s];
    VkCommandBuffer cb    = sl->cb;
    int             nup   = 0;
    int             ncp;
    uint32_t        pc[4];
    VkBufferCopy    down[G_REGS];

    if (!b->ntris)
        return;
    g_complete(p3d);

    /* bytes up: the regions and the textures; down: the regions */
    for (int i = 0; i < b->nreg; i++) {
        g->up[nup++]      = b->reg[i].r;
        b->down[b->ndown++] = b->reg[i].r;
    }
    for (int i = 0; i < b->ntex; i++)
        g->up[nup++] = b->tex[i];
    nup      = g_merge(g->up, nup);
    b->ndown = g_merge(b->down, b->ndown);
    ncp      = 0;
    for (int i = 0; i < nup; i++) {
        memcpy(stage + g->up[i].lo, svga->vram + g->up[i].lo, g->up[i].hi - g->up[i].lo);
        g->cp[ncp].srcOffset = g->cp[ncp].dstOffset = g->up[i].lo;
        g->cp[ncp].size                             = g->up[i].hi - g->up[i].lo;
        g->up_bytes += g->cp[ncp].size;
        ncp++;
    }
    for (int i = 0; i < b->ndown; i++) {
        down[i].srcOffset = down[i].dstOffset = b->down[i].lo;
        down[i].size                          = b->down[i].hi - b->down[i].lo;
    }
    if (g->verify && g->pre)
        memcpy(g->pre, svga->vram, p3d->vram_mask + 1);

    {
        VkCommandBufferBeginInfo bi    = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si    = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        const VkBufferCopy       rc[2] = { { 0, 0, sizeof(g_state_t) * b->nstates }, { 0, 0, sizeof(g_tri_t) * b->ntris } };
        const uint32_t           gx    = b->tiled ? 64 : 256;

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        if (sl->qpool)
            g->vk.vkCmdResetQueryPool(cb, sl->qpool, 0, 2);
        if (ncp)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[AT3D_VK_B_VSTAGE].buf, g->vk.b[AT3D_VK_B_VRAM].buf, ncp, g->cp);
        for (int i = 0; i < 2; i++)
            g->vk.vkCmdCopyBuffer(cb, sl->rech[i].buf, sl->rec[i].buf, 1, &rc[i]);
        at3d_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        if (sl->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, sl->qpool, 0);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = b->ntris;
        pc[1] = gx;
        pc[2] = gx;
        pc[3] = p3d->vram_mask;
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, gx / 8, gx / 8, 1);
        at3d_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        if (sl->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, sl->qpool, 1);
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[AT3D_VK_B_VRAM].buf, g->vk.b[AT3D_VK_B_VSTAGE].buf, b->ndown, down);
        at3d_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->fence) != VK_SUCCESS) {
            /* the CPU shades the batch, in order */
            g->fb[G_FB_SUBMIT]++;
            if (g->fb[G_FB_SUBMIT] == 1)
                pclog("AT3D GPU: %s: batch shaded on the CPU\n", g_fb_name[G_FB_SUBMIT]);
            g->cpu_tris += b->ntris;
            g_replay(p3d, s, NULL);
            memset(b, 0, sizeof(*b));
            return;
        }
    }
    g->batches++;
    g->tris += b->ntris;
    g->flight = s;
    g->build  = s ^ 1;
}

void
pm3d_sync(pm3d_t *p3d)
{
    pm3d_gpu_t *g = p3d->gpu;

    if (!g)
        return;
    if (g->b[g->build].ntris)
        g_submit(p3d);
    if (g->flight >= 0)
        g_complete(p3d);
}

/* A region of the batch the triangle's bytes meet in another way. */
static int
g_conflict(const g_batch_t *b, int kind, const uint32_t *key, const g_rng_t *r)
{
    for (int i = 0; i < b->nreg; i++) {
        const g_reg_t *e = &b->reg[i];

        if (g_overlap(&e->r, r) && ((kind < 0) || (e->kind != kind) || memcmp(e->key, key, sizeof(e->key))))
            return 1;
    }
    /* what the triangle draws must not be a texture the batch reads */
    for (int i = 0; (kind >= 0) && (i < b->ntex); i++) {
        if (g_overlap(&b->tex[i], r))
            return 1;
    }
    return 0;
}

static int
g_add_reg(g_batch_t *b, int kind, const uint32_t *key, const g_rng_t *r)
{
    for (int i = 0; i < b->nreg; i++) {
        g_reg_t *e = &b->reg[i];

        if ((e->kind == kind) && !memcmp(e->key, key, sizeof(e->key))) {
            e->r.lo = MIN(e->r.lo, r->lo);
            e->r.hi = MAX(e->r.hi, r->hi);
            return 1;
        }
    }
    if (b->nreg >= G_REGS)
        return 0;
    b->reg[b->nreg].kind = kind;
    memcpy(b->reg[b->nreg].key, key, sizeof(b->reg[0].key));
    b->reg[b->nreg].r = *r;
    b->nreg++;
    return 1;
}

static int
g_add_tex(g_batch_t *b, const g_rng_t *r)
{
    for (int i = 0; i < b->ntex; i++) {
        if ((r->lo <= b->tex[i].hi) && (b->tex[i].lo <= r->hi)) {
            b->tex[i].lo = MIN(b->tex[i].lo, r->lo);
            b->tex[i].hi = MAX(b->tex[i].hi, r->hi);
            return 1;
        }
    }
    if (b->ntex >= G_TEXR)
        return 0;
    b->tex[b->ntex++] = *r;
    return 1;
}

/* The triangle in the stack into the batch: 1 when taken (or when it draws
   nothing), 0 to draw it on the CPU (the reason counted). */
static int
pm3d_gpu_add(pm3d_t *p3d)
{
    pm3d_gpu_t    *g        = p3d->gpu;
    const uint32_t c0       = r32(p3d, R_CTRL0);
    const int      fmt      = (c0 >> 12) & 7;
    const int      bpp      = dst_bytes(fmt);
    const int      width    = back_width[(c0 >> 28) & 7];
    const uint64_t pitch    = (uint64_t) width * bpp;
    const uint64_t base     = r32(p3d, R_BACK_BASE) & 0xffffff;
    const uint64_t zbase    = r32(p3d, R_Z_BASE) & 0xffffff;
    const int      textured = !!(c0 & C0_TEXTURE);
    const int      zuse     = !!(c0 & (C0_Z_READ | C0_Z_WRITE));
    const int      tiled    = zuse && (c0 & C0_Z_TILED);
    /* Z on the colour buffer itself (Alliance's driver leaves Z writes on
       with Z at 0 when an application has no Z buffer, and then draws
       every other frame at 0): each pixel's Z word is its own colour word,
       which one invocation owns and handles in the CPU's order, so the
       colour region stands for both. */
    const int      zalias   = zuse && !tiled && (bpp == 2) && (zbase == base);
    const uint64_t vsize    = (uint64_t) p3d->vram_mask + 1;
    const uint32_t ckey[3]  = { (uint32_t) base, (uint32_t) fmt, (uint32_t) width };
    const uint32_t zkey[3]  = { (uint32_t) zbase, (uint32_t) tiled, (uint32_t) width };
    pm3d_setup_t   st;
    g_batch_t     *b;
    g_state_t      ns;
    g_tri_t       *t;
    uint64_t       lo, hi;
    g_rng_t        col, z = { 0, 0 }, tex = { 0, 0 };

    if (p3d->log > 0) {
        pm3d_gpu_fb(p3d, G_FB_LOG);
        return 0;
    }
    if (textured && (c0 & C0_DITHER) && (c0 & C0_DITHER_FF)) {
        pm3d_gpu_fb(p3d, G_FB_FFDITHER);
        return 0;
    }
    if (!pm3d_setup(p3d, &st) || (st.x0 >= st.x1) || (st.y0 >= st.y1))
        return 1;

    lo = base + st.y0 * pitch + (uint64_t) st.x0 * bpp;
    hi = base + (st.y1 - 1) * pitch + (uint64_t) st.x1 * bpp;
    if (hi > vsize) {
        pm3d_gpu_fb(p3d, G_FB_PASTVRAM);
        return 0;
    }
    col.lo = lo;
    col.hi = hi;
    if (zuse) {
        if (tiled) {
            lo = zbase;
            hi = zbase + 64 * 64 * 2;
        } else {
            lo = zbase + ((uint64_t) st.y0 * width + st.x0) * 2;
            hi = zbase + ((uint64_t) (st.y1 - 1) * width + st.x1) * 2;
        }
        if (hi > vsize) {
            pm3d_gpu_fb(p3d, G_FB_PASTVRAM);
            return 0;
        }
        z.lo = lo;
        z.hi = hi;
        if (!zalias && g_overlap(&z, &col)) {
            pm3d_gpu_fb(p3d, G_FB_ZCOL);
            return 0;
        }
    }
    if (textured) {
        const uint16_t tf = r16(p3d, R_TEX_FMT);
        const uint64_t tw = 8 << MIN((tf >> 5) & 7, 5);
        const uint64_t th = 8 << MIN((tf >> 8) & 7, 5);
        uint64_t       n  = tw * th;

        switch (tf & 7) {
            case 1:
                n >>= 1;
                break;
            case 2:
                break;
            case 3:
            case 4:
            case 5:
                n *= 2;
                break;
            default:
                n *= 4;
                break;
        }
        lo = r32(p3d, R_TEX_BASE) & 0xffffff;
        hi = lo + n;
        if (hi > vsize) {
            pm3d_gpu_fb(p3d, G_FB_PASTVRAM);
            return 0;
        }
        tex.lo = lo;
        tex.hi = hi;
        if (g_overlap(&tex, &col) || (zuse && g_overlap(&tex, &z))) {
            pm3d_gpu_fb(p3d, G_FB_SELFTEX);
            return 0;
        }
    }

    /* the triangle's state */
    memcpy(ns.regs, p3d->regs, sizeof(ns.regs));
    memset((uint8_t *) ns.regs + R_STACK0, 0, 0x60);
    memcpy(ns.tlut, p3d->tlut, sizeof(ns.tlut));

    b = &g->b[g->build];
    if (b->ntris && ((b->ntris >= G_TRIS) || (b->pixels >= G_PIXELS) || g_conflict(b, 0, ckey, &col)
                     || (zuse && !zalias && g_conflict(b, 1, zkey, &z)) || (textured && g_conflict(b, -1, NULL, &tex))
                     || ((b->nreg + 2) > G_REGS) || (b->ntex >= G_TEXR)
                     || ((b->nstates >= G_STATES) && memcmp(&g->cstate[g->build][b->nstates - 1], &ns, sizeof(ns))))) {
        g_submit(p3d);
        b = &g->b[g->build];
    }
    g_add_reg(b, 0, ckey, &col);
    if (zuse && !zalias)
        g_add_reg(b, 1, zkey, &z);
    if (textured)
        g_add_tex(b, &tex);
    b->tiled |= tiled;
    b->pixels += (uint64_t) (st.x1 - st.x0) * (st.y1 - st.y0);
    if (!b->nstates || memcmp(&g->cstate[g->build][b->nstates - 1], &ns, sizeof(ns))) {
        g->cstate[g->build][b->nstates] = ns;
        memcpy((g_state_t *) g->vk.slot[g->build].rech[AT3D_VK_R_STATES].map + b->nstates, &ns, sizeof(ns));
        b->nstates++;
    }

    t = (g_tri_t *) g->vk.slot[g->build].rech[AT3D_VK_R_TRIS].map + b->ntris;
    {
        g_tri_t        o;
        const plane_t *pl[10] = { &st.pz, &st.pl, &st.pa, &st.pf, &st.pw, &st.puw, &st.pvw, &st.pr, &st.pg, &st.pb };

        memset(&o, 0, sizeof(o));
        for (int i = 0; i < 3; i++) {
            o.vx[i] = st.v[i].x;
            o.vy[i] = st.v[i].y;
        }
        for (int i = 0; i < 10; i++) {
            o.pl[i * 3]     = pl[i]->a;
            o.pl[i * 3 + 1] = pl[i]->dx;
            o.pl[i * 3 + 2] = pl[i]->dy;
        }
        o.state = b->nstates - 1;
        o.x0    = st.x0;
        o.x1    = st.x1;
        o.y0    = st.y0;
        o.y1    = st.y1;
        o.flags = (textured ? G_TEXTURED : 0) | (st.persp ? G_PERSP : 0) | ((st.area > 0.0) ? G_POSITIVE : 0);
        memcpy(t, &o, sizeof(o));
    }
    memcpy(g->snap[g->build][b->ntris], p3d->regs, 0x100);
    g->tstate[g->build][b->ntris] = b->nstates - 1;
    b->ntris++;
    return 1;
}

static void
pm3d_gpu_debug(pm3d_t *p3d)
{
    pm3d_gpu_t *g = p3d->gpu;

    if (!g) {
        pclog("PM3D: GPU lane off\n");
        return;
    }
    pclog("AT3D GPU: %llu batches, %llu triangles on the GPU, %llu on the CPU; %llu KB up, %llu KB down; waited %llu us, "
          "kernel %llu us\n",
          (unsigned long long) g->batches, (unsigned long long) g->tris, (unsigned long long) g->cpu_tris,
          (unsigned long long) (g->up_bytes >> 10), (unsigned long long) (g->down_bytes >> 10), (unsigned long long) g->us_wait,
          (unsigned long long) (g->ts_ns / 1000));
    for (int i = 0; i < G_FB_COUNT; i++)
        if (g->fb[i])
            pclog("AT3D GPU:   on the CPU, %s: %llu\n", g_fb_name[i], (unsigned long long) g->fb[i]);
    if (g->verify)
        pclog("AT3D GPU: verify: %llu batches checked, %llu differed (%llu bytes)\n", (unsigned long long) g->verified,
              (unsigned long long) g->bad_batches, (unsigned long long) g->bad_bytes);
}

static void
pm3d_gpu_close(pm3d_t *p3d)
{
    pm3d_gpu_t *g = p3d->gpu;

    if (!g)
        return;
    pm3d_sync(p3d);
    pm3d_gpu_debug(p3d);
    at3d_vk_close(&g->vk);
    for (int i = 0; i < 2; i++) {
        free(g->snap[i]);
        free(g->cstate[i]);
        free(g->tstate[i]);
    }
    free(g->pre);
    free(g);
    p3d->gpu = NULL;
}

#endif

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

        pm3d_sync(p3d);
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
        int found;

        pm3d_sync(p3d);
        pm3d_gpu_fb(p3d, G_FB_BBOX);
        found = pm3d_triangle(p3d, 1);

        p3d->bbox_result |= (found == 1) ? 2 : ((found == 2) ? 1 : ((found == 3) ? 3 : 0));
        if ((((c0 >> 24) & 3) == 2) && (found & 2))
            return;
        if ((((c0 >> 24) & 3) == 3) && (found == 3))
            return;
        pm3d_triangle(p3d, 0);
        return;
    }
    if (p3d->gpu && pm3d_gpu_add(p3d))
        return;
    pm3d_sync(p3d);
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
    if (!strncmp(args, "gpu", 3)) {
        pm3d_gpu_debug(p3d);
        return;
    }
    pm3d_gpu_debug(p3d);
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
    pm3d_sync(p3d);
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
pm3d_init(svga_t *svga, uint32_t vram_mask, int gpu)
{
    pm3d_t *p3d = calloc(1, sizeof(pm3d_t));

    p3d->svga      = svga;
    p3d->vram_mask = vram_mask;
    pm3d_reset(p3d);
    if (gpu)
        p3d->gpu = pm3d_gpu_init(p3d);
    return p3d;
}

void
pm3d_close(pm3d_t *p3d)
{
    pm3d_gpu_close(p3d);
    free(p3d);
}
