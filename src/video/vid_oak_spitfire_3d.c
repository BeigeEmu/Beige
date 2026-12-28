/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Oak Warp 5 (OTI-64317): the 3D engine, at BAR 0 + 1000h.
 *
 *          How it is used was read from what Oak's Windows driver of
 *          February 1998 (OAKDD32.DLL, OAK3D.VXD) sends. The CPU does the
 *          set-up. The chip gets a list of edges, polygon by polygon in the
 *          order the program drew them, and a 64-byte record of planes for
 *          each polygon. There is no Z buffer: the "scanner" finds which
 *          polygons show in each pixel, in 8 parts of it, and the "span
 *          processor" then colours only those.
 *
 *          Not known, and chosen here (marked "Assumed" below): where the 8
 *          parts lie in the pixel, the factors that turn a texture's
 *          brightness and colour back into RGB, whether its colour is
 *          smoothed, the fog curve and the engine's speed.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/dma.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/plat.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include "vid_oak_spitfire.h"

#define W5_POLYS     16384
#define W5_MAX_EDGES 31
#define W5_STRIP     8 /* lines: a row of the chip's 8x8 tiles */
#define W5_MAX_W     2048
#define W5_MAX_H     2048
#define W5_STRIPS    (W5_MAX_H / W5_STRIP)
#define W5_THREADS   4 /* with the caller */

/* 110h (enable) and 114h (status) */
#define W5_INT_EOS1  0x001 /* the scanner came to the end of the list */
#define W5_INT_EOSP  0x002 /* the span processor finished the picture */
#define W5_INT_EDGE0 0x040 /* edge buffer 0 loaded */
#define W5_INT_EDGE1 0x080 /* edge buffer 1 loaded */
#define W5_INT_NEXT  0x100 /* ready for the next block of edges */

/* Assumed: 50 million pixels a second, 1 us a polygon. */
#define W5_US_PIXEL   0.02
#define W5_US_POLYGON 1.0

#define REG(a) (e->regs[(a) >> 2])

/* An edge: f = a * y + b * x + c in 1/16 pixels, inside where f > 0. */
typedef struct w5_edge_t {
    int64_t c;
    int32_t a;
    int32_t b;
} w5_edge_t;

/* A polygon in the list. */
typedef struct w5_item_t {
    uint32_t first; /* its first edge */
    uint16_t num;
    uint8_t  count;
    int16_t  y0; /* lines it can touch: w5_extent() */
    int16_t  y1;
} w5_item_t;

/* A polygon record, unpacked. */
typedef struct w5_poly_t {
    float    w0, wx, wy;
    float    u0, ux, uy;
    float    v0, vx, vy;
    int32_t  c0[3], cx[3], cy[3]; /* 2048 = one level */
    uint32_t tex;
    int8_t   lw, lh;
    uint8_t  format, filter, mode;
    uint8_t  mask;
    uint8_t  wrap_u, wrap_v;
    uint8_t  transparent; /* the mask counts */
    uint8_t  tex_alpha;   /* the texture has holes */
    uint8_t  depth;       /* compared by depth, and fogged */
    uint8_t  opaque_at, clear_at;
    float    bias;
} w5_poly_t;

typedef struct w5_pixel_t {
    float   w;
    int16_t item;  /* -1: nothing yet */
    int16_t split; /* >= 0: the pixel's 8 parts differ */
} w5_pixel_t;

typedef struct w5_split_t {
    float   w[8];
    int16_t item[8];
} w5_split_t;

/* One strip's working memory: one per thread. */
typedef struct w5_lane_t {
    w5_pixel_t px[W5_STRIP][W5_MAX_W];
    w5_split_t split[W5_STRIP * W5_MAX_W];
    int        splits;
    uint32_t   covered;
} w5_lane_t;

typedef struct w5_frame_t {
    uint32_t target;
    uint32_t pitch;
    int      bpp8;
    int      left, top, right, bottom; /* inclusive */
    int      func;
    int      dither;
    int      fog;
    float    fog1, fog2;
    int      fog_rgb[3];
    int      lanes;
} w5_frame_t;

typedef struct w5_t {
    spitfire_t *spf;
    uint32_t    regs[1024];
    uint32_t    status;

    pc_timer_t scan_timer;
    pc_timer_t draw_timer;
    int        scan_buf;  /* the edge buffer being read, or -1 */
    uint32_t   scan_ints; /* the interrupts its end raises */

    /* The list the scanner builds. The other one waits for a page flip: the driver
       has the next list read while the flip is still to come. */
    w5_edge_t *edges;
    uint32_t   num_edges;
    uint32_t   max_edges;
    w5_item_t *items;
    int        num_items;
    int        list_done;
    struct {
        w5_edge_t *edges;
        uint32_t   num_edges;
        uint32_t   max_edges;
        w5_item_t *items;
        int        num_items;
        int        list_done;
    } other;
    uint8_t    part[4 + W5_MAX_EDGES * 8]; /* a polygon that is not all here yet */
    int        part_len;

    /* the picture being drawn */
    w5_poly_t *polys; /* by polygon number */
    int32_t   *next;  /* chains of a strip's items: see bin[] */
    int32_t   *bins;
    uint32_t   num_bins, max_bins;
    int32_t    bin_head[W5_STRIPS];
    int32_t    bin_tail[W5_STRIPS];
    w5_frame_t f;
    w5_lane_t *lane[W5_THREADS];
    atomic_int next_strip;
    int        last_strip;
    thread_t  *thread[W5_THREADS];
    event_t   *wake[W5_THREADS];
    event_t   *done[W5_THREADS];
    atomic_int quit;
    uint32_t   frames;
} w5_t;

typedef struct w5_start_t {
    w5_t *e;
    int   n;
} w5_start_t;

/* Assumed: where the 8 parts lie, in 1/16 pixels. No two share a line or a column. */
static const int8_t w5_sub_x[8] = { 9, 3, 13, 5, 11, 1, 15, 7 };
static const int8_t w5_sub_y[8] = { 1, 3, 5, 7, 9, 11, 13, 15 };

/* The driver's table of masks for a polygon's alpha; taken for a texture's too. */
static const uint8_t w5_masks[9] = { 0x00, 0x20, 0x03, 0x0b, 0x2b, 0x1f, 0x3f, 0x7f, 0xff };

static const uint8_t w5_bayer[4][4] = {
    { 0,  8,  2,  10 },
    { 12, 4,  14, 6  },
    { 3,  11, 1,  9  },
    { 15, 7,  13, 5  }
};

/* ---- Records ---------------------------------------------------------------- */

static inline float
w5_float(uint32_t v)
{
    float f;

    v &= 0xffffff00;
    memcpy(&f, &v, 4);
    return isfinite(f) ? f : 0.0f;
}

static inline int32_t
w5_sext19(uint32_t v)
{
    return (int32_t) (v << 13) >> 13;
}

static void
w5_unpack(w5_poly_t *p, const uint32_t *r)
{
    p->mask  = r[0] & 0xff;
    p->w0    = w5_float(r[0]);
    p->wx    = w5_float(r[2]);
    p->wy    = w5_float(r[3]);
    p->u0    = w5_float(r[6]);
    p->ux    = w5_float(r[11]);
    p->uy    = w5_float(r[9]);
    p->v0    = w5_float(r[13]);
    p->vx    = w5_float(r[10]);
    p->vy    = w5_float(r[8]);
    p->c0[0] = (int32_t) (r[1] >> 22) << 10;
    p->cy[0] = w5_sext19(r[1]);
    p->cx[0] = w5_sext19(r[5]);
    p->c0[1] = (int32_t) (r[7] >> 22) << 10;
    p->cy[1] = w5_sext19(r[7]);
    p->cx[1] = w5_sext19((r[6] & 0xff) | ((r[9] & 0xff) << 8) | (((r[7] >> 19) & 7) << 16));
    p->c0[2] = (int32_t) (r[12] >> 22) << 10;
    p->cy[2] = w5_sext19(r[12]);
    p->cx[2] = w5_sext19((r[8] & 0xff) | ((r[13] & 0xff) << 8) | (((r[12] >> 19) & 7) << 16));

    p->wrap_u    = (r[1] >> 19) & 1;
    p->wrap_v    = (r[1] >> 20) & 1;
    p->format    = r[2] & 7;
    p->filter    = (r[2] >> 3) & 7;
    p->tex_alpha = (r[2] >> 6) & 1;
    p->tex       = (r[4] >> 16) << 8;
    p->lw        = r[11] & 0x0f;
    p->lh        = (r[11] >> 4) & 0x0f;
    if (p->lw > 9)
        p->lw = 9;
    if (p->lh > 9)
        p->lh = 9;
    /* the driver's level bias is 6 for none and 6 more a level */
    p->bias        = (float) (6 - (int) ((r[5] >> 19) & 0x1f)) / 6.0f;
    p->mode        = (r[5] >> 24) & 7;
    p->transparent = (r[5] >> 27) & 1;
    p->depth       = (r[5] >> 28) & 1;
    p->opaque_at   = r[14] & 0xff;
    p->clear_at    = r[15] & 0xff;
    if (p->mode == 5)
        p->tex_alpha = 0;
}

/* ---- Textures --------------------------------------------------------------- */

static inline uint32_t
w5_swizzle(int x, int y, int lw)
{
    const uint32_t block = ((uint32_t) (y >> 4) << ((lw > 4) ? (lw - 4) : 0)) + (x >> 4);

    return (block << 8) | (x & 3) | ((y & 1) << 2) | ((x & 0x0c) << 1) | ((y & 0x0e) << 4);
}

/* A level's place depends on its larger side and, from 32 texels on, on how many
   256-byte blocks the levels below it take. */
static void
w5_level_find(int lw, int lh, uint32_t *y, uint32_t *c)
{
    static const uint16_t small_y[5] = { 0x80, 0x82, 0x88, 0x90, 0x200 };
    static const uint16_t small_c[5] = { 0, 0x180, 0x182, 0x188, 0x190 };
    const int             n          = (lw > lh) ? lw : lh;
    uint32_t              at         = 0x200;
    uint32_t              size       = 0x100;

    if (n <= 4) {
        *y = small_y[n];
        *c = small_c[n];
        return;
    }
    for (int k = 5; k <= n; k++) {
        const int w = lw - (n - k);
        const int h = lh - (n - k);

        *c   = at + size;
        at  += 2 * size;
        size = 0x100 << (((w > 4) ? (w - 4) : 0) + ((h > 4) ? (h - 4) : 0));
    }
    *y = at;
}

typedef struct w5_texel_t {
    int y;  /* 0 to 255 */
    int cr; /* 0 to 15 */
    int cb;
    int a; /* 0 to 255: what the transparency limits are compared with */
} w5_texel_t;

static inline int
w5_wrap(int v, int size, int wrap)
{
    if (wrap)
        return v & (size - 1);
    return (v < 0) ? 0 : ((v >= size) ? (size - 1) : v);
}

static inline void
w5_fetch(const uint8_t *vram, uint32_t mask, const w5_poly_t *p, uint32_t ya, uint32_t ca, int lw, int lh, int x, int y,
         w5_texel_t *t)
{
    uint8_t v;
    uint8_t c;

    x = w5_wrap(x, 1 << lw, p->wrap_u);
    y = w5_wrap(y, 1 << lh, p->wrap_v);
    v = vram[(p->tex + ya + w5_swizzle(x, y, lw)) & mask];
    c = ca ? vram[(p->tex + ca + w5_swizzle(x >> 1, y >> 1, lw ? (lw - 1) : 0)) & mask] : 0x88;
    if (p->format == 7) {
        const int l = v & 0x1f;

        t->y = (l << 3) | (l >> 2);
        /* The limits the driver gives such textures are 80h for clear and FFh
           for opaque. */
        t->a = 0x80 + (((v >> 5) * 127 + 3) / 7);
    } else {
        t->y = v;
        t->a = v;
    }
    t->cr = c >> 4;
    t->cb = c & 0x0f;
}

/* Colour of the texture at u, v (texels of level 0), 0 to 255 each. */
static void
w5_sample_level(const uint8_t *vram, uint32_t mask, const w5_poly_t *p, float u, float v, int level, int smooth, float *out)
{
    const int  big = (p->lw > p->lh) ? p->lw : p->lh;
    int        lw;
    int        lh;
    uint32_t   ya;
    uint32_t   ca;
    w5_texel_t t[4];
    float      scale;
    float      y, cr, cb, a;

    if (level > big)
        level = big;
    lw    = (p->lw > level) ? (p->lw - level) : 0;
    lh    = (p->lh > level) ? (p->lh - level) : 0;
    ya    = 0;
    ca    = 0;
    w5_level_find(lw, lh, &ya, &ca);
    scale = 1.0f / (float) (1 << level);
    u *= scale;
    v *= scale;
    if (smooth) {
        int   ix, iy;
        float fx, fy;
        float k[4];

        u -= 0.5f;
        v -= 0.5f;
        ix = (int) floorf(u);
        iy = (int) floorf(v);
        fx = u - (float) ix;
        fy = v - (float) iy;
        w5_fetch(vram, mask, p, ya, ca, lw, lh, ix, iy, &t[0]);
        w5_fetch(vram, mask, p, ya, ca, lw, lh, ix + 1, iy, &t[1]);
        w5_fetch(vram, mask, p, ya, ca, lw, lh, ix, iy + 1, &t[2]);
        w5_fetch(vram, mask, p, ya, ca, lw, lh, ix + 1, iy + 1, &t[3]);
        k[0] = (1.0f - fx) * (1.0f - fy);
        k[1] = fx * (1.0f - fy);
        k[2] = (1.0f - fx) * fy;
        k[3] = fx * fy;
        y = cr = cb = a = 0.0f;
        for (int i = 0; i < 4; i++) {
            y  += k[i] * (float) t[i].y;
            cr += k[i] * (float) t[i].cr;
            cb += k[i] * (float) t[i].cb;
            a  += k[i] * (float) t[i].a;
        }
    } else {
        w5_fetch(vram, mask, p, ya, ca, lw, lh, (int) floorf(u), (int) floorf(v), &t[0]);
        y  = (float) t[0].y;
        cr = (float) t[0].cr;
        cb = (float) t[0].cb;
        a  = (float) t[0].a;
    }
    /* Assumed: the inverse of the conversion the driver does. */
    cr     = cr * 16.0f - 128.0f;
    cb     = cb * 16.0f - 128.0f;
    out[0] = y + 1.596f * cr;
    out[1] = y - 0.813f * cr - 0.392f * cb;
    out[2] = y + 2.017f * cb;
    out[3] = a;
}

static inline float
w5_log2(float v)
{
    union {
        float    f;
        uint32_t i;
    } x = { .f = v };

    return (float) x.i * (1.0f / 8388608.0f) - 126.94f; /* within 0.06 */
}

/* The texture under a pixel: out[] red, green, blue and what the limits see. */
static void
w5_texture(const w5_t *e, const w5_poly_t *p, float x, float y, float *out)
{
    const svga_t  *svga = &e->spf->svga;
    const uint8_t *vram = svga->vram;
    const uint32_t mask = e->spf->vram_size - 1;
    const float    w    = p->w0 + p->wx * x + p->wy * y;
    const float    inv  = (fabsf(w) > 1e-12f) ? (1.0f / w) : 0.0f;
    const float    su   = (float) (1 << p->lw);
    const float    sv   = (float) (1 << p->lh);
    float          u    = (p->u0 + p->ux * x + p->uy * y) * inv;
    float          v    = (p->v0 + p->vx * x + p->vy * y) * inv;
    int            level;
    float          lod;

    /* bits 0 and 1 the kind, bit 2 without smaller levels */
    if (!(p->filter & 4)) {
        const float dux = (p->ux - u * p->wx) * inv * su;
        const float duy = (p->uy - u * p->wy) * inv * su;
        const float dvx = (p->vx - v * p->wx) * inv * sv;
        const float dvy = (p->vy - v * p->wy) * inv * sv;
        const float rx  = dux * dux + dvx * dvx;
        const float ry  = duy * duy + dvy * dvy;
        const float r   = (rx > ry) ? rx : ry;

        lod = ((r > 1e-12f) ? (0.5f * w5_log2(r)) : -20.0f) + p->bias;
    } else
        lod = 0.0f;
    if (!(lod > 0.0f))
        lod = 0.0f;
    if (lod > 9.0f)
        lod = 9.0f;

    u *= su;
    v *= sv;
    if (!(fabsf(u) < 1e6f))
        u = 0.0f;
    if (!(fabsf(v) < 1e6f))
        v = 0.0f;

    if (p->filter == 3) {
        const float frac = lod - (float) (int) lod;

        level = (int) lod;
        w5_sample_level(vram, mask, p, u, v, level, 1, out);
        if (frac > 0.02f) {
            float o2[4];

            w5_sample_level(vram, mask, p, u, v, level + 1, 1, o2);
            for (int i = 0; i < 4; i++)
                out[i] += (o2[i] - out[i]) * frac;
        }
        return;
    }
    level = (int) (lod + 0.5f);
    w5_sample_level(vram, mask, p, u, v, level, (p->filter == 2) || (p->filter == 5), out);
}

/* The parts of a pixel a texture leaves covered. The limits can lie either way
   round: the driver has textures that are clear where they are bright. */
static uint8_t
w5_texture_mask(const w5_t *e, const w5_poly_t *p, float x, float y)
{
    float     t[4];
    float     k;
    const int range = (int) p->opaque_at - (int) p->clear_at;

    w5_texture(e, p, x, y, t);
    if (!range)
        return (t[3] >= (float) p->opaque_at) ? 0xff : 0x00;
    k = (t[3] - (float) p->clear_at) / (float) range;
    if (k <= 0.0f)
        return 0x00;
    if (k >= 1.0f)
        return 0xff;
    return w5_masks[(int) (k * 8.0f + 0.5f)];
}

/* ---- The scanner ------------------------------------------------------------ */

/* The depth compares, by the driver's codes. W is 1/z: nearer is larger. */
static inline int
w5_nearer(int func, float w, float old)
{
    switch (func) {
        case 0:
            return 0;
        case 1:
            return w >= old;
        case 2:
            return w == old;
        case 3:
            return w > old;
        case 4:
            return w <= old;
        case 5:
            return w != old;
        case 6:
            return w < old;
        default:
            return 1;
    }
}

static inline int
w5_wins(int func, const w5_poly_t *p, float w, float old, int old_item)
{
    return (old_item < 0) || !p->depth || w5_nearer(func, w, old);
}

static void
w5_put(w5_lane_t *l, w5_pixel_t *px, int func, const w5_poly_t *p, int item, float w, uint8_t parts)
{
    w5_split_t *s;

    if (px->split < 0) {
        if (!w5_wins(func, p, w, px->w, px->item))
            return;
        if (parts == 0xff) {
            px->w    = w;
            px->item = (int16_t) item;
            return;
        }
        px->split = (int16_t) l->splits;
        s         = &l->split[l->splits++];
        for (int i = 0; i < 8; i++) {
            s->w[i]    = px->w;
            s->item[i] = px->item;
        }
    }
    s = &l->split[px->split];
    for (int i = 0; i < 8; i++) {
        if ((parts & (1 << i)) && w5_wins(func, p, w, s->w[i], s->item[i])) {
            s->w[i]    = w;
            s->item[i] = (int16_t) item;
        }
    }
}

/* floor(n / d), d > 0 */
static inline int64_t
w5_floor_div(int64_t n, int64_t d)
{
    return (n >= 0) ? (n / d) : -((-n + d - 1) / d);
}

/* One polygon's part of a line. */
static void
w5_scan_line(const w5_t *e, w5_lane_t *l, int item, int y, int row)
{
    const w5_item_t *it = &e->items[item];
    const w5_poly_t *p  = &e->polys[it->num];
    const w5_edge_t *ed = &e->edges[it->first];
    int64_t          x0 = e->f.left;
    int64_t          x1 = e->f.right; /* the pixels it touches */
    int64_t          i0 = x0;
    int64_t          i1 = x1; /* the pixels it fills */
    const uint8_t    own = p->transparent ? p->mask : 0xff;
    float            row_w;

    if (!own)
        return;
    for (int i = 0; i < it->count; i++) {
        /* f over the pixel runs from mid - r to mid + r */
        const int64_t a   = ed[i].a;
        const int64_t b   = ed[i].b;
        const int64_t c   = ed[i].c + a * (16 * y + 8) + b * 8;
        const int64_t r   = 8 * (llabs(a) + llabs(b));
        const int64_t b16 = b * 16;

        if (!b16) {
            if (c + r <= 0)
                return;
            if (c - r <= 0)
                i1 = i0 - 1;
        } else if (b16 > 0) {
            const int64_t t = w5_floor_div(-(c + r), b16) + 1; /* first x with f > 0 somewhere */
            const int64_t u = w5_floor_div(-(c - r), b16) + 1; /* first x with f > 0 everywhere */

            if (t > x0)
                x0 = t;
            if (u > i0)
                i0 = u;
        } else {
            const int64_t t = -w5_floor_div(-(c + r), -b16) - 1; /* last x with f > 0 somewhere */
            const int64_t u = -w5_floor_div(-(c - r), -b16) - 1;

            if (t < x1)
                x1 = t;
            if (u < i1)
                i1 = u;
        }
    }
    if (x0 > x1)
        return;

    row_w = p->w0 + p->wy * ((float) y + 0.5f);
    for (int x = (int) x0; x <= (int) x1; x++) {
        const float w     = row_w + p->wx * ((float) x + 0.5f);
        w5_pixel_t *px    = &l->px[row][x];
        uint8_t     parts = own;

        if ((x < i0) || (x > i1)) {
            for (int i = 0; (i < it->count) && parts; i++) {
                for (int s = 0; s < 8; s++) {
                    const int64_t f = ed[i].c + (int64_t) ed[i].a * (16 * y + w5_sub_y[s]) +
                                      (int64_t) ed[i].b * (16 * x + w5_sub_x[s]);

                    /* A part exactly on an edge belongs to one side of it only. */
                    if ((f < 0) || (!f && ((ed[i].b < 0) || (!ed[i].b && (ed[i].a < 0)))))
                        parts &= ~(1 << s);
                }
            }
            if (!parts)
                continue;
        }
        if (p->tex_alpha) {
            /* not worth looking up behind something */
            if ((px->split < 0) && !w5_wins(e->f.func, p, w, px->w, px->item))
                continue;
            parts &= w5_texture_mask(e, p, (float) x + 0.5f, (float) y + 0.5f);
            if (!parts)
                continue;
        }
        w5_put(l, px, e->f.func, p, item, w, parts);
    }
}

/* ---- The span processor ----------------------------------------------------- */

static inline float
w5_clamp255(float v)
{
    return (v > 0.0f) ? ((v < 255.0f) ? v : 255.0f) : 0.0f;
}

static void
w5_shade(const w5_t *e, const w5_poly_t *p, int x, int y, float *rgb)
{
    const float fx = (float) x + 0.5f;
    const float fy = (float) y + 0.5f;

    if (p->mode) {
        for (int i = 0; i < 3; i++) {
            /* 9 bits and a sign before the point: it wraps round there */
            uint32_t c = (uint32_t) p->c0[i] + (uint32_t) p->cx[i] * x + (uint32_t) p->cy[i] * y +
                         (uint32_t) ((p->cx[i] + p->cy[i]) / 2);

            rgb[i] = w5_clamp255((float) ((int32_t) (c << 12) >> 12) * (1.0f / 2048.0f));
        }
    } else
        rgb[0] = rgb[1] = rgb[2] = 255.0f;

    if (p->mode != 5) {
        float t[4];

        w5_texture(e, p, fx, fy, t);
        switch (p->mode) {
            case 7: /* added */
                for (int i = 0; i < 3; i++)
                    rgb[i] = w5_clamp255(w5_clamp255(t[i]) + rgb[i]);
                break;
            case 0: /* the texture alone */
                for (int i = 0; i < 3; i++)
                    rgb[i] = w5_clamp255(t[i]);
                break;
            default: /* multiplied */
                for (int i = 0; i < 3; i++)
                    rgb[i] = w5_clamp255(t[i]) * rgb[i] * (1.0f / 255.0f);
                break;
        }
    }

    if (e->f.fog && p->depth) {
        /* Assumed curve. The driver's factors make v = 16 where fog hides 1 - 1/e
           in each of Direct3D's three modes, and v grows with 1/z. */
        const float w = p->w0 + p->wx * fx + p->wy * fy;
        const float v = e->f.fog1 * w + e->f.fog2;
        const float k = (v > 0.0f) ? expf(-16.0f / v) : 0.0f;

        for (int i = 0; i < 3; i++)
            rgb[i] = (float) e->f.fog_rgb[i] + (rgb[i] - (float) e->f.fog_rgb[i]) * k;
    }
}

static inline uint16_t
w5_pack(const float *rgb, int x, int y, int dither)
{
    const float d = dither ? (((float) w5_bayer[y & 3][x & 3] + 0.5f) / 16.0f) : 0.5f;
    const int   r = (int) (rgb[0] * (31.0f / 255.0f) + d);
    const int   g = (int) (rgb[1] * (63.0f / 255.0f) + d);
    const int   b = (int) (rgb[2] * (31.0f / 255.0f) + d);

    return (uint16_t) ((((r > 31) ? 31 : r) << 11) | (((g > 63) ? 63 : g) << 5) | ((b > 31) ? 31 : b));
}

static void
w5_strip(w5_t *e, w5_lane_t *l, int strip)
{
    const w5_frame_t *f    = &e->f;
    svga_t           *svga = &e->spf->svga;
    const uint32_t    mask = e->spf->vram_size - 1;
    int               y0   = strip * W5_STRIP;
    int               y1   = y0 + W5_STRIP - 1;

    if (y0 < f->top)
        y0 = f->top;
    if (y1 > f->bottom)
        y1 = f->bottom;
    if (e->bin_head[strip] < 0)
        return;

    for (int y = y0; y <= y1; y++) {
        w5_pixel_t *px = l->px[y & (W5_STRIP - 1)];

        for (int x = f->left; x <= f->right; x++) {
            px[x].w     = 0.0f;
            px[x].item  = -1;
            px[x].split = -1;
        }
    }
    l->splits = 0;

    for (int32_t b = e->bin_head[strip]; b >= 0; b = e->next[b]) {
        const int item = e->bins[b];
        const int a    = (e->items[item].y0 > y0) ? e->items[item].y0 : y0;
        const int z    = (e->items[item].y1 < y1) ? e->items[item].y1 : y1;

        for (int y = a; y <= z; y++)
            w5_scan_line(e, l, item, y, y & (W5_STRIP - 1));
    }

    for (int y = y0; y <= y1; y++) {
        const w5_pixel_t *px  = l->px[y & (W5_STRIP - 1)];
        const uint32_t    row = f->target + (uint32_t) y * f->pitch;

        for (int x = f->left; x <= f->right; x++) {
            float    rgb[3];
            uint32_t a;

            if (px[x].split < 0) {
                if (px[x].item < 0)
                    continue;
                w5_shade(e, &e->polys[e->items[px[x].item].num], x, y, rgb);
            } else {
                const w5_split_t *s    = &l->split[px[x].split];
                unsigned          left = 0xff;
                int               n    = 0;

                rgb[0] = rgb[1] = rgb[2] = 0.0f;
                for (int i = 0; i < 8; i++) {
                    float part[3];
                    int   k = 0;

                    if (!(left & (1u << i)))
                        continue;
                    for (int j = i; j < 8; j++) {
                        if (s->item[j] == s->item[i]) {
                            left &= ~(1u << j);
                            k++;
                        }
                    }
                    if (s->item[i] < 0)
                        continue;
                    w5_shade(e, &e->polys[e->items[s->item[i]].num], x, y, part);
                    for (int c = 0; c < 3; c++)
                        rgb[c] += part[c] * (float) k;
                    n += k;
                }
                if (!n)
                    continue;
                for (int c = 0; c < 3; c++)
                    rgb[c] /= (float) n;
            }
            if (f->bpp8) {
                a             = (row + x) & mask;
                svga->vram[a] = (uint8_t) (((int) rgb[0] & 0xe0) | (((int) rgb[1] & 0xe0) >> 3) | ((int) rgb[2] >> 6));
            } else {
                const uint16_t v = w5_pack(rgb, x, y, f->dither);

                a                 = (row + x * 2) & mask & ~1u;
                svga->vram[a]     = v & 0xff;
                svga->vram[a + 1] = v >> 8;
            }
        }
    }
}

static void
w5_work(w5_t *e, int n)
{
    int strip;

    while ((strip = atomic_fetch_add(&e->next_strip, 1)) <= e->last_strip)
        w5_strip(e, e->lane[n], strip);
}

static void
w5_thread(void *param)
{
    w5_start_t *st = (w5_start_t *) param;
    w5_t       *e  = st->e;
    const int   n  = st->n;

    free(st);
    while (1) {
        thread_wait_event(e->wake[n], -1);
        thread_reset_event(e->wake[n]);
        if (atomic_load(&e->quit))
            break;
        w5_work(e, n);
        thread_set_event(e->done[n]);
    }
}

/* ---- A picture -------------------------------------------------------------- */

static inline uint32_t
w5_pair(const w5_t *e, uint32_t a)
{
    return (e->regs[a >> 2] & 0xffff) | (e->regs[(a + 4) >> 2] << 16);
}

static uint32_t
w5_vram32(const w5_t *e, uint32_t a)
{
    const uint8_t *p = &e->spf->svga.vram[a & (e->spf->vram_size - 1) & ~3u];

    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
}

/* The records are in system memory, 64 to a page, the pages' addresses in video
   memory. The cache in video memory has the first 256. */
static void
w5_fetch_records(w5_t *e)
{
    const uint32_t table = w5_pair(e, 0x40);
    const uint32_t cache = w5_pair(e, 0x48);
    uint8_t        page[4096];
    int            have = -1;

    for (int i = 0; i < e->num_items; i++) {
        const int num = e->items[i].num;
        uint32_t  r[16];

        if ((num >> 6) != have) {
            const uint32_t at = w5_vram32(e, table + (num >> 6) * 4) & ~0xfffu;

            have = num >> 6;
            if (at)
                dma_bm_read(at, page, 4096, 4);
            else if (num < 256) {
                for (int k = 0; k < 4096; k++)
                    page[k] = e->spf->svga.vram[(cache + have * 4096 + k) & (e->spf->vram_size - 1)];
            } else
                memset(page, 0, sizeof(page));
        }
        memcpy(r, &page[(num & 63) * 64], 64);
        w5_unpack(&e->polys[num], r);
        spitfire_log(4, "Warp5 3D: record %d: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x\n",
                     num, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
    }
}

static void
w5_bin(w5_t *e, int item, int strip)
{
    if (e->num_bins == e->max_bins) {
        const uint32_t n    = e->max_bins ? (e->max_bins * 2) : 65536;
        int32_t       *bins = realloc(e->bins, n * sizeof(int32_t));
        int32_t       *next;

        if (!bins)
            return;
        e->bins = bins;
        next    = realloc(e->next, n * sizeof(int32_t));
        if (!next)
            return;
        e->next     = next;
        e->max_bins = n;
    }
    e->bins[e->num_bins] = item;
    e->next[e->num_bins] = -1;
    if (e->bin_head[strip] < 0)
        e->bin_head[strip] = (int32_t) e->num_bins;
    else
        e->next[e->bin_tail[strip]] = (int32_t) e->num_bins;
    e->bin_tail[strip] = (int32_t) e->num_bins++;
}

/* The lines a polygon can touch: the window, cut down by its edges. */
static void
w5_extent(const w5_t *e, w5_item_t *it)
{
    double p[2][4 + W5_MAX_EDGES][2] = {
        { { e->f.left * 16.0, e->f.top * 16.0 },
          { (e->f.right + 1) * 16.0, e->f.top * 16.0 },
          { (e->f.right + 1) * 16.0, (e->f.bottom + 1) * 16.0 },
          { e->f.left * 16.0, (e->f.bottom + 1) * 16.0 } }
    };
    double lo  = 1e9;
    double hi  = -1e9;
    int    n   = 4;
    int    cur = 0;

    for (int i = 0; (i < it->count) && n; i++) {
        const w5_edge_t *g = &e->edges[it->first + i];
        double(*s)[2]      = p[cur];
        double(*o)[2]      = p[cur ^ 1];
        int    m           = 0;
        double fp          = (double) g->c + (double) g->b * s[n - 1][0] + (double) g->a * s[n - 1][1];

        for (int k = 0; k < n; k++) {
            const double *a = s[k ? (k - 1) : (n - 1)];
            const double *b = s[k];
            const double  f = (double) g->c + (double) g->b * b[0] + (double) g->a * b[1];

            if (((f >= 0.0) != (fp >= 0.0)) && (m < 4 + W5_MAX_EDGES)) {
                o[m][0]   = a[0] + (b[0] - a[0]) * fp / (fp - f);
                o[m++][1] = a[1] + (b[1] - a[1]) * fp / (fp - f);
            }
            if ((f >= 0.0) && (m < 4 + W5_MAX_EDGES)) {
                o[m][0]   = b[0];
                o[m++][1] = b[1];
            }
            fp = f;
        }
        n = m;
        cur ^= 1;
    }
    for (int k = 0; k < n; k++) {
        if (p[cur][k][1] < lo)
            lo = p[cur][k][1];
        if (p[cur][k][1] > hi)
            hi = p[cur][k][1];
    }
    if (n) {
        it->y0 = (int16_t) floor(lo / 16.0 - 0.01);
        it->y1 = (int16_t) floor(hi / 16.0 + 0.01);
    } else {
        it->y0 = 1;
        it->y1 = 0;
    }
}

static float
w5_reg_float(const w5_t *e, uint32_t a)
{
    const uint32_t v = w5_pair(e, a);
    float          f;

    memcpy(&f, &v, 4);
    return isfinite(f) ? f : 0.0f;
}

/* Draws the scanned list. All of it is done here, at once; the guest is told
   after the time it is taken to need. */
static void
w5_draw(w5_t *e)
{
    w5_frame_t    *f    = &e->f;
    const uint32_t ctl  = REG(0x190);
    const uint32_t fogc = w5_pair(e, 0x1b4);
    uint32_t       t0   = plat_get_ticks();
    double         us;
    int            strips;
    int            pixels = 0;

    f->target     = w5_pair(e, 0x70);
    f->pitch      = REG(0x194) & 0xffff;
    f->bpp8       = (ctl >> 1) & 1;
    f->func       = (ctl >> 2) & 7;
    f->dither     = (ctl >> 5) & 1;
    f->fog        = (ctl >> 8) & 1;
    f->fog1       = w5_reg_float(e, 0x1a4);
    f->fog2       = w5_reg_float(e, 0x1ac);
    f->fog_rgb[0] = (fogc >> 16) & 0xff;
    f->fog_rgb[1] = (fogc >> 8) & 0xff;
    f->fog_rgb[2] = fogc & 0xff;
    f->top        = REG(0x180) & 0xffff;
    f->left       = REG(0x184) & 0xffff;
    f->bottom     = REG(0x188) & 0xffff;
    f->right      = REG(0x18c) & 0xffff;
    if (f->right >= W5_MAX_W)
        f->right = W5_MAX_W - 1;
    if (f->bottom >= W5_MAX_H)
        f->bottom = W5_MAX_H - 1;

    if (e->num_items && (f->left <= f->right) && (f->top <= f->bottom)) {
        w5_fetch_records(e);
        for (int i = 0; i < W5_STRIPS; i++)
            e->bin_head[i] = -1;
        e->num_bins = 0;
        for (int i = 0; i < e->num_items; i++) {
            int a;
            int z;

            w5_extent(e, &e->items[i]);
            a = (e->items[i].y0 > f->top) ? e->items[i].y0 : f->top;
            z = (e->items[i].y1 < f->bottom) ? e->items[i].y1 : f->bottom;
            for (int s = a / W5_STRIP; (a <= z) && (s <= z / W5_STRIP); s++)
                w5_bin(e, i, s);
        }
        atomic_store(&e->next_strip, f->top / W5_STRIP);
        e->last_strip = f->bottom / W5_STRIP;
        strips        = e->last_strip - f->top / W5_STRIP + 1;
        f->lanes      = (strips < W5_THREADS) ? 1 : W5_THREADS;
        for (int i = 1; i < f->lanes; i++)
            thread_set_event(e->wake[i]);
        w5_work(e, 0);
        for (int i = 1; i < f->lanes; i++) {
            thread_wait_event(e->done[i], -1);
            thread_reset_event(e->done[i]);
        }
        pixels = (f->right - f->left + 1) * (f->bottom - f->top + 1);
        for (int y = f->top; y <= f->bottom; y++)
            spitfire_mark(e->spf, f->target + (uint32_t) y * f->pitch + (f->left << !f->bpp8),
                          (f->right - f->left + 1) << !f->bpp8);
    }
    us = 10.0 + pixels * W5_US_PIXEL + e->num_items * W5_US_POLYGON;
    if (e->num_items)
        spitfire_log(2, "Warp5 3D: picture %u: %d polygons, %u edges, %d,%d-%d,%d at %06x pitch %u control %03x, %u host ms\n",
                     e->frames, e->num_items, e->num_edges, f->left, f->top, f->right, f->bottom, f->target, f->pitch, ctl,
                     (unsigned) plat_get_ticks() - t0);
    e->frames++;
    e->num_items = 0;
    e->num_edges = 0;
    e->list_done = 0;
    timer_on_auto(&e->draw_timer, us);
}

/* ---- Edges ------------------------------------------------------------------ */

static void
w5_add_polygon(w5_t *e, uint32_t header, const uint8_t *d)
{
    const int  n = (header >> 24) & 0x1f;
    w5_item_t *it;

    if (!n || (e->num_items >= W5_POLYS))
        return;
    if (e->num_edges + n > e->max_edges) {
        const uint32_t m = e->max_edges ? (e->max_edges * 2) : 65536;
        w5_edge_t     *p = realloc(e->edges, m * sizeof(w5_edge_t));

        if (!p)
            return;
        e->edges     = p;
        e->max_edges = m;
    }
    it        = &e->items[e->num_items++];
    it->first = e->num_edges;
    it->num   = header & 0x3fff;
    it->count = n;
    for (int i = 0; i < n; i++) {
        const uint8_t *g    = &d[i * 8];
        const uint8_t *next = &d[((i + 1) % n) * 8];
        int            dist = (int16_t) (g[2] | (g[3] << 8));
        int            a    = (int16_t) (g[4] | (g[5] << 8)); /* dx / length */
        int            b    = (int16_t) (g[6] | (g[7] << 8)); /* -dy / length */
        const uint8_t *up;
        int            cx;
        int            cy;
        w5_edge_t     *o = &e->edges[e->num_edges++];

        /* The distance is taken at a corner of the tile the edge's upper end is
           in: its first end if it goes down, else the next edge's first. */
        up = (b > 0) ? next : g;
        cx = up[0] * 8 + ((((a > 0) && (b > 0)) || ((a < 0) && (b < 0))) ? 0 : 8);
        cy = up[1] * 8 + 8;
        if (a == 32767)
            a = 32768;
        if (b == 32767)
            b = 32768;
        o->a = a;
        o->b = b;
        o->c = (int64_t) dist * 256 - (int64_t) a * (cy * 16) - (int64_t) b * (cx * 16);
    }
}

/* Reads a block of the list. Returns nonzero at the list's end. The blocks are one
   stream: the driver puts a polygon's header at the end of one and its edges at
   the start of the next. */
static int
w5_scan(w5_t *e, uint32_t base, uint32_t len)
{
    if (e->list_done) {
        /* the last one was never drawn */
        e->num_items = 0;
        e->num_edges = 0;
        e->list_done = 0;
    }
    for (uint32_t pos = 0; pos < len; pos++) {
        uint32_t header;

        e->part[e->part_len++] = e->spf->svga.vram[(base + pos) & (e->spf->vram_size - 1)];
        if (e->part_len < 4)
            continue;
        header = e->part[0] | (e->part[1] << 8) | (e->part[2] << 16) | ((uint32_t) e->part[3] << 24);
        if (!(header & 0x1f000000)) { /* no edges: the end, whatever its number */
            e->part_len = 0;
            return 1;
        }
        if (e->part_len == (int) (4 + ((header >> 24) & 0x1f) * 8)) {
            w5_add_polygon(e, header, &e->part[4]);
            e->part_len = 0;
        }
    }
    return 0;
}

/* ---- DMA -------------------------------------------------------------------- */

static void
w5_dma_to_vram(w5_t *e, uint32_t src, uint32_t dst, uint32_t len)
{
    uint8_t buf[4096];

    while (len) {
        const uint32_t n = (len > sizeof(buf)) ? (uint32_t) sizeof(buf) : len;

        dma_bm_read(src, buf, n, 4);
        dst &= e->spf->vram_size - 1;
        if (dst + n > e->spf->vram_size)
            return;
        memcpy(&e->spf->svga.vram[dst], buf, n);
        spitfire_mark(e->spf, dst, (int) n);
        src += n;
        dst += n;
        len -= n;
    }
}

/* Textures: the source is a list of pages, the first with an offset. */
static void
w5_texture_dma(w5_t *e)
{
    uint32_t list = REG(0xfec);
    uint32_t dst  = REG(0xff0);
    uint32_t len  = REG(0xff4) & 0xffffff;

    spitfire_log(3, "Warp5 3D: texture DMA, page list %08x to %06x, %u bytes\n", list, dst, len);
    if (len > e->spf->vram_size)
        len = e->spf->vram_size;
    while (len) {
        uint8_t  b[4];
        uint32_t page;
        uint32_t n;

        dma_bm_read(list, b, 4, 4);
        page = b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t) b[3] << 24);
        n    = 4096 - (page & 0xfff);
        if (n > len)
            n = len;
        w5_dma_to_vram(e, page, dst, n);
        list += 4;
        dst += n;
        len -= n;
    }
}

/* ---- Registers -------------------------------------------------------------- */

int
spitfire_3d_irq(const spitfire_t *spf)
{
    const w5_t *e = spf->w5;

    return e && (spf->regs[0x04] & 0x20) && (e->status & e->regs[0x110 >> 2]);
}

/* A list is complete and its picture not yet started. */
int
spitfire_3d_waiting(spitfire_t *spf)
{
    return spf->w5 && spf->w5->list_done && (spf->w5->scan_buf < 0);
}

static void
w5_swap_lists(w5_t *e)
{
    w5_edge_t     *edges     = e->edges;
    w5_item_t     *items     = e->items;
    const uint32_t num_edges = e->num_edges;
    const uint32_t max_edges = e->max_edges;
    const int      num_items = e->num_items;
    const int      list_done = e->list_done;

    e->edges           = e->other.edges;
    e->items           = e->other.items;
    e->num_edges       = e->other.num_edges;
    e->max_edges       = e->other.max_edges;
    e->num_items       = e->other.num_items;
    e->list_done       = e->other.list_done;
    e->other.edges     = edges;
    e->other.items     = items;
    e->other.num_edges = num_edges;
    e->other.max_edges = max_edges;
    e->other.num_items = num_items;
    e->other.list_done = list_done;
}

/* The display start address was written: the finished list is this flip's picture. */
void
spitfire_3d_flip_asked(spitfire_t *spf)
{
    if (!spitfire_3d_waiting(spf) || (spf->regs[0x33] & 0x20) || spf->w5->other.list_done)
        return;
    w5_swap_lists(spf->w5);
    spf->w5->num_items = 0;
    spf->w5->num_edges = 0;
    spf->w5->list_done = 0;
}

/* A new display start address came into use. With ER33h bit 5 clear that starts the
   waiting picture: Oak's DirectDraw driver sets the bit and starts a picture by hand
   (124h) when it copies pictures to the screen, and clears it and only flips when the
   program flips pages. */
void
spitfire_3d_flipped(spitfire_t *spf)
{
    if (!spf->w5 || !spf->w5->other.list_done)
        return;
    w5_swap_lists(spf->w5);
    w5_draw(spf->w5);
    w5_swap_lists(spf->w5);
    spitfire_cop_release(spf);
    spitfire_update_irq(spf);
}

static void
w5_scan_done(void *priv)
{
    w5_t *e = (w5_t *) priv;

    e->scan_buf = -1;
    e->status |= e->scan_ints;
    if ((e->scan_ints & W5_INT_EOS1) && !(REG(0x108) & 0xc000) && !(REG(0x124) & 0x02)) {
        w5_draw(e); /* without overlapped pictures drawing follows by itself */
        spitfire_cop_release(e->spf);
    }
    e->scan_ints = 0;
    spitfire_update_irq(e->spf);
}

static void
w5_draw_done(void *priv)
{
    w5_t *e = (w5_t *) priv;

    e->status |= W5_INT_EOSP;
    spitfire_update_irq(e->spf);
}

void
spitfire_3d_reset(spitfire_t *spf)
{
    w5_t *e = spf->w5;

    if (!e)
        return;
    timer_disable(&e->scan_timer);
    timer_disable(&e->draw_timer);
    memset(e->regs, 0, sizeof(e->regs));
    e->status    = 0;
    e->scan_buf  = -1;
    e->scan_ints = 0;
    e->num_items = 0;
    e->num_edges = 0;
    e->list_done = 0;
    e->part_len  = 0;
    e->other.num_items = 0;
    e->other.num_edges = 0;
    e->other.list_done = 0;
    spitfire_cop_release(spf);
    spitfire_update_irq(spf);
}

uint32_t
spitfire_3d_read(spitfire_t *spf, uint32_t addr)
{
    w5_t    *e = spf->w5;
    uint32_t ret;

    addr &= 0xffc;
    ret = e->regs[addr >> 2];
    switch (addr) {
        case 0x114:
            ret = e->status;
            break;
        case 0x118: /* bits 0 and 4: the edge buffers are free */
            ret = 0x11 & ~((e->scan_buf == 0) ? 0x01 : ((e->scan_buf == 1) ? 0x10 : 0x00));
            break;
        case 0xfcc: /* the CPU asks for the edge buffer with bit 1 */
            ret = (ret & 0x02) | ((ret & 0x02) ? 0x01 : 0x00);
            break;
        case 0xfe4:
        case 0xff8: /* DMA is over at once */
            ret = 0;
            break;
        default:
            break;
    }
    spitfire_log(4, "Warp5 3D: R%03x -> %08x\n", addr, ret);
    return ret;
}

void
spitfire_3d_write(spitfire_t *spf, uint32_t addr, uint32_t val, uint32_t mask)
{
    w5_t    *e = spf->w5;
    uint32_t old;

    addr &= 0xffc;
    old = e->regs[addr >> 2];
    val = (old & ~mask) | (val & mask);
    if (addr != 0x114)
        e->regs[addr >> 2] = val;
    spitfire_log(3, "Warp5 3D: R%03x <- %08x\n", addr, val);

    switch (addr) {
        case 0x100:
        case 0x104:
            if (val & 0x8000) {
                const int      buf  = (addr == 0x104);
                const uint32_t base = w5_pair(e, buf ? 0x08 : 0x00);

                /* a block the driver had fetched into the buffer beforehand */
                w5_dma_to_vram(e, REG(0xfc0), REG(0xfc4), REG(0xfc8) & 0x1fff);
                e->status &= ~W5_INT_EOS1;
                e->scan_buf  = buf;
                /* "Ready" comes after a list's last block too: the driver sends the
                   next picture's first one only then. */
                e->scan_ints = (buf ? W5_INT_EDGE1 : W5_INT_EDGE0) | W5_INT_NEXT;
                if (w5_scan(e, base, val & 0x7fff)) {
                    e->list_done = 1;
                    e->scan_ints |= W5_INT_EOS1;
                }
                e->regs[addr >> 2] = val & ~0x8000u;
                timer_on_auto(&e->scan_timer, 5.0 + (val & 0x7fff) * 0.01); /* 100 MB/s */
            }
            break;
        case 0x110:
            /* The driver never acknowledges the scanner's end, only disables it, and
               later waits for the bit to be clear. */
            if ((old & ~val) & W5_INT_EOS1)
                e->status &= ~W5_INT_EOS1;
            break;
        case 0x114:
            e->status &= ~(val & mask);
            break;
        case 0x124:
            if ((val & ~old) & 0x01) {
                e->status &= ~W5_INT_EOS1;
                w5_draw(e);
                spitfire_cop_release(spf);
            }
            break;
        case 0xff8:
            if (val & 0x01)
                w5_texture_dma(e);
            break;
        default:
            break;
    }
    if ((addr >= 0x100) && (addr <= 0x124))
        spitfire_update_irq(spf);
}

/* ---- Device ----------------------------------------------------------------- */

void
spitfire_3d_init(spitfire_t *spf)
{
    w5_t *e = calloc(1, sizeof(w5_t));

    spf->w5     = e;
    e->spf      = spf;
    e->items    = calloc(W5_POLYS, sizeof(w5_item_t));
    e->other.items = calloc(W5_POLYS, sizeof(w5_item_t));
    e->polys    = calloc(W5_POLYS, sizeof(w5_poly_t));
    e->scan_buf = -1;
    timer_add(&e->scan_timer, w5_scan_done, e, 0);
    timer_add(&e->draw_timer, w5_draw_done, e, 0);
    for (int i = 0; i < W5_THREADS; i++) {
        e->lane[i] = calloc(1, sizeof(w5_lane_t));
        if (i) {
            w5_start_t *st = malloc(sizeof(w5_start_t));

            st->e        = e;
            st->n        = i;
            e->wake[i]   = thread_create_event();
            e->done[i]   = thread_create_event();
            e->thread[i] = thread_create(w5_thread, st);
        }
    }
}

void
spitfire_3d_close(spitfire_t *spf)
{
    w5_t *e = spf->w5;

    if (!e)
        return;
    atomic_store(&e->quit, 1);
    for (int i = 0; i < W5_THREADS; i++) {
        if (i) {
            thread_set_event(e->wake[i]);
            thread_wait(e->thread[i]);
            thread_destroy_event(e->wake[i]);
            thread_destroy_event(e->done[i]);
        }
        free(e->lane[i]);
    }
    free(e->edges);
    free(e->items);
    free(e->other.edges);
    free(e->other.items);
    free(e->polys);
    free(e->bins);
    free(e->next);
    free(e);
    spf->w5 = NULL;
}
