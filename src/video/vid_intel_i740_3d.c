/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Intel 740 3D engine: the rasteriser and its Vulkan lane.
 *
 *          The instructions are decoded in vid_intel_i740.c (see its 3D
 *          section for what is known of them); this file draws the
 *          triangles. Without the GPU lane a triangle is drawn at once,
 *          pixel by pixel, as it always was. With "Draw 3D on the host
 *          GPU (Vulkan)" (device option gpu_raster, or I740_GPU=1) the
 *          triangles are set up here -- draw states frozen, the textures
 *          they sample copied, and every row's covered pixels found, so
 *          the timing model still gets its pixel counts at once -- and
 *          shaded at a flush by vid_intel_i740_3d_gpu.comp, the pixel
 *          code below ported operation for operation: one invocation per
 *          pixel walking its row's spans in submission order.
 *
 *          A flush comes when the CPU touches local memory the batch
 *          draws into (I740_3D_TOUCH), before a BLT, at VSYNC, when a
 *          triangle must be drawn on the CPU (a texture in local memory,
 *          or too big to copy) and, once the parser stops with enough
 *          pixels queued, to let the GPU work while the guest runs. Local
 *          memory goes in and out through the lane's staging buffer by
 *          ranges of rows; a batch whose surfaces alias (two invocations
 *          would write the same bytes) is shaded on the CPU, and every
 *          reason a batch or triangle went to the CPU is logged.
 *
 *          With the lane the level of detail's log2 is i740_log2_det()
 *          on both sides, as the GPU's own is not exact; without it the
 *          C library's log2f as before. I740_3D_VERIFY=1 shades every GPU
 *          batch again on the CPU, serially, and compares the bytes.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/mem.h>
#include <beige/agpgart.h>
#include <beige/plat_unused.h>
#include <beige/vid_intel_i740_3d.h>

int i740_tile_col = 8;

#define I3_STATES 256
#define I3_TRIS   32768
#define I3_SPANS  262144
#define I3_SURFS  8
#define I3_CAP    (8u << 20) /* a batch's texture bytes */
#define I3_LEVELS 12

/* A draw state decoded, as the pixel code reads it. */
typedef struct i740_dec_t {
    uint32_t dst, dpitch, zbase, zpitch;
    int      cw, ch;
    int      zen, zwr, zfunc, tex, gour, blend, atest, afunc, aref, fog, spec, mblend, sfac, dfac, cull;
    uint32_t fog_color, ckey;
    int      ck;
    int      lw, lh, tw, th, maxl, fmin, fmag, mu, mv;
    uint32_t fmt;
    float    lod_bias;
} i740_dec_t;

/* A triangle as set up; the GPU's record is its first part. */
typedef struct i740_tri_t {
    i740_vtx_t v[3];
    float      area, iarea;
    float      dw_dx, dw_dy, duw_dx, duw_dy, dvw_dx, dvw_dy;
    int32_t    ds;
    int32_t    minx, maxx, miny, maxy;
} i740_tri_t;

typedef struct i740_span_t {
    int32_t y, x0, x1, tri;
} i740_span_t;

/* A batch's draw state: the state, decoded, and where its texture levels
   were copied. */
typedef struct i740_ds_t {
    i740_3d_t  s;
    i740_dec_t d;
    uint32_t   off[I3_LEVELS];
} i740_ds_t;

/* A surface a batch draws into: rows ylo..yhi of base + y x pitch,
   wbytes wide. */
typedef struct i740_surf_t {
    uint32_t base, pitch, wbytes;
    int      ylo, yhi;
} i740_surf_t;

struct i740_gpu_t;

typedef struct i740_eng_t {
    i740_3d_eng_t  pub;
    uint8_t       *vram;
    uint32_t       vram_size;
    i740_3d_mark_t mark;
    void          *priv;
    int            det;    /* the lane's log2 (the lane is on) */
    int            verify; /* I740_3D_VERIFY */
    uint32_t       kick;   /* pixels queued that hand a batch over when the parser stops */

    /* the open batch */
    i740_ds_t   *ds;
    int          nds, cur;
    uint32_t     epoch, cur_epoch;
    i740_tri_t  *tris;
    int          ntris;
    i740_span_t *spans;
    int          nspans;
    i740_surf_t  surf[I3_SURFS];
    int          nsurf;
    uint8_t     *cap;
    uint32_t     ncap;
    uint64_t     npix;
    int          why; /* >= 0: the batch goes to the CPU, why */

    struct i740_gpu_t *gpu;
    uint64_t           fb[16];   /* batches (triangles for the per-triangle reasons) left to the CPU */
    uint32_t           fb_logged[16];
    uint32_t           v_flushes, v_bad, v_cap_bad;
} i740_eng_t;

/* Reasons something went to the CPU. */
enum {
    FB_SURFACES,  /* more surfaces than a batch tracks */
    FB_ALIAS,     /* surfaces overlap, or a surface's rows do */
    FB_PASTVRAM,  /* a surface outside local memory or at an odd address */
    FB_TEXLOCAL,  /* a texture in local memory */
    FB_TEXSIZE,   /* a texture too big for the batch's copy */
    FB_TEXLEVELS, /* a mip-mapped texture with no levels */
    FB_SUBMIT,    /* the GPU refused the batch */
    FB_ROWS,      /* nothing to shade or no rows */
    FB_COUNT
};
static const char *fb_name[FB_COUNT] = {
    "more than 8 surfaces in a batch", "surfaces or their rows alias", "a surface outside local memory or at an odd address",
    "a texture in local memory",       "a texture too big to copy",    "a mip-mapped texture without levels",
    "vkQueueSubmit failed",            "no rows to shade"
};

static void
fb_note(i740_eng_t *e, int why)
{
    e->fb[why]++;
    if (e->fb_logged[why] < 4) {
        e->fb_logged[why]++;
        pclog("i740 GPU: left to the CPU: %s\n", fb_name[why]);
    }
}

/* ------------------------------------------------------------- helpers */

/* log2 for the lane's level of detail: the exponent, then atanh's series
   on the mantissa folded into [0.707, 1.414) -- a few ulps, the same
   operations in vid_intel_i740_3d_gpu.comp. Not-normal values give -127
   (the GPU may flush them to zero), infinity and NaN themselves. */
static float
i740_log2_det(float x)
{
    union {
        float    f;
        uint32_t i;
    } u;
    int   e;
    float m, t, r, r2, p;

    u.f = x;
    e   = (int) ((u.i >> 23) & 0xff);
    if (e == 0xff)
        return x;
    if (e == 0)
        return -127.0f;
    e -= 127;
    u.i = (u.i & 0x007fffff) | 0x3f800000;
    m   = u.f;
    if (m > 0x1.6a09e6p+0f) { /* 3FB504F3h */
        m = m * 0.5f;
        e++;
    }
    t  = m - 1.0f;
    r  = t / (t + 2.0f);
    r2 = r * r;
    /* 1/9, 1/7, 1/5, 1/3 and 1/ln 2 as the floats 3DE38E39h, 3E124925h,
       3E4CCCCDh, 3EAAAAABh, 3FB8AA3Bh (the kernel takes the same bits) */
    p  = (((r2 * 0x1.c71c72p-4f + 0x1.24924ap-3f) * r2 + 0x1.99999ap-3f) * r2 + 0x1.555556p-2f) * r2 + 1.0f;
    return (float) e + ((2.0f * r) * p) * 0x1.715476p+0f;
}

/* YUV (BT.601, excess-128 chroma) to B, G, R. */
static inline void
i740_3d_yuv(int y, int u, int v, uint8_t *out)
{
    const int c = (y - 16) * 298;
    const int d = u - 128;
    const int e = v - 128;
    const int r = (c + 409 * e + 128) >> 8;
    const int g = (c - 100 * d - 208 * e + 128) >> 8;
    const int b = (c + 516 * d + 128) >> 8;

    out[0] = (b < 0) ? 0 : ((b > 255) ? 255 : b);
    out[1] = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    out[2] = (r < 0) ? 0 : ((r > 255) ? 255 : r);
}

/* What the pixel code reads: the draw state, and its textures live or as
   a batch copied them. */
typedef struct i740_ctx_t {
    i740_eng_t       *e;
    const i740_3d_t  *s;
    const i740_dec_t *d;
    const uint8_t    *cap; /* NULL: live */
    const uint32_t   *off;
    int               det;
} i740_ctx_t;

static inline uint8_t
tex_rb(const i740_ctx_t *x, int lvl, uint32_t a)
{
    if (x->cap)
        return x->cap[x->off[lvl] + (a - x->s->tex[3 + lvl])];
    if (a < I740_3D_LOCAL)
        return x->e->vram[a & (x->e->vram_size - 1)];
    return mem_readb_phys(a);
}

static inline uint16_t
tex_rw(const i740_ctx_t *x, int lvl, uint32_t a)
{
    if (x->cap) {
        const uint8_t *p = &x->cap[x->off[lvl] + (a - x->s->tex[3 + lvl])];

        return p[0] | (p[1] << 8);
    }
    if (a < I740_3D_LOCAL)
        return *(uint16_t *) &x->e->vram[a & (x->e->vram_size - 2)];
    return mem_readw_phys(a);
}

/* The offset of byte xb of row y in a level: tiled (format bit 8) in
   columns of 8 bytes (a QWord) by 32 rows, side by side along the level's
   width, by bytes whatever the texel size. Found from 3DMark 99's 128x128
   4444 status-screen font as the driver left it in memory (the only layout
   of seven that gives clean glyphs); the second stage's 16-byte columns
   (the Y-major tiling of Intel's later chips) smeared every texture
   horizontally in 8-texel runs, unnoticed on photographic ones.
   I740_TILE_COL=16 brings the old layout back for comparison. */
static inline uint32_t
i740_3d_texrel(uint32_t fmt, uint32_t xb, int y, uint32_t pitch)
{
    if (fmt & 0x100) {
        if (i740_tile_col == 16)
            return (y >> 5) * pitch * 32 + (xb >> 4) * 512 + (y & 31) * 16 + (xb & 15);
        return (y >> 5) * pitch * 32 + (xb >> 3) * 256 + (y & 31) * 8 + (xb & 7);
    }
    return y * pitch + xb;
}

/* A level's bytes per row: its own width (the driver packs the levels one
   after the other; bits 25:23 stay 5 whatever the size), 8 at least. */
static inline uint32_t
i740_3d_pitch(uint32_t fmt, int lw, int lvl)
{
    const int rgb  = !!(fmt & 0x40000);
    const int bits = rgb ? 16 : (1 << ((fmt >> 16) & 3));
    uint32_t  p    = ((1u << ((lw > lvl) ? (lw - lvl) : 0)) * bits) >> 3;

    return (p < 8) ? 8 : p;
}

/* A texel as B, G, R, A (0-255); its raw value in *raw (for the colour key:
   the 16-bit texel, or a palettized texel's palette entry).

   The format DWord (gfxdd32.dll's texture creation, the routine at
   b00cf850): bit 18 RGB/YUV, else palettized with bits 17:16 the index size
   (0 one bit, 1 two, 2 four, 3 eight: the driver's palette of 2, 4, 16 or
   256 RGB 565 entries); RGB formats in 21:19: 0 1555 (also what the driver
   gives 555 textures), 1 565, 2 4444, 3 UYVY, 4 YUY2 (FOURCC surfaces);
   bits 25:23 a code 0-6 for 1-64 (log2) from the driver's context, always
   5 so far, meaning unknown; bit 8 tiled. The SDM's compressed AYUV
   0555/1544 formats are not made by this driver. Sub-byte indices: the
   first texel in the high bits, as in a DIB (inferred). */
static void
i740_3d_texel(const i740_ctx_t *xc, int lvl, int x, int y, uint8_t *out, uint32_t *raw)
{
    const i740_3d_t *s     = xc->s;
    const uint32_t   fmt   = s->tex[1];
    const int        rgb   = !!(fmt & 0x40000);
    const int        bits  = rgb ? 16 : (1 << ((fmt >> 16) & 3));
    const int        lw    = s->tex[2] & 0xf;
    const uint32_t   pitch = i740_3d_pitch(fmt, lw, lvl);
    const uint32_t   base  = s->tex[3 + lvl];
    uint32_t         v;

    if (!rgb) {
        const uint32_t xbit = (uint32_t) x * bits;
        const uint8_t  b    = tex_rb(xc, lvl, base + i740_3d_texrel(fmt, xbit >> 3, y, pitch));
        const int      idx  = (bits == 8) ? b : ((b >> (8 - bits - (xbit & 7))) & ((1 << bits) - 1));

        v      = s->pal[idx];
        *raw   = v;
        out[0] = ((v & 0x1f) << 3) | ((v >> 2) & 7);
        out[1] = ((v >> 3) & 0xfc) | ((v >> 9) & 3);
        out[2] = ((v >> 8) & 0xf8) | (v >> 13);
        out[3] = 255;
        return;
    }
    switch ((fmt >> 19) & 7) {
        case 0: /* 1555 */
            v      = tex_rw(xc, lvl, base + i740_3d_texrel(fmt, x * 2, y, pitch));
            out[0] = ((v & 0x1f) << 3) | ((v >> 2) & 7);
            out[1] = ((v >> 2) & 0xf8) | ((v >> 7) & 7);
            out[2] = ((v >> 7) & 0xf8) | ((v >> 12) & 7);
            out[3] = (v & 0x8000) ? 255 : 0;
            break;
        case 2: /* 4444 */
            v      = tex_rw(xc, lvl, base + i740_3d_texrel(fmt, x * 2, y, pitch));
            out[0] = (v & 0x0f) * 17;
            out[1] = ((v >> 4) & 0x0f) * 17;
            out[2] = ((v >> 8) & 0x0f) * 17;
            out[3] = ((v >> 12) & 0x0f) * 17;
            break;
        case 3:   /* UYVY: U Y0 V Y1 */
        case 4: { /* YUY2: Y0 U Y1 V */
            const uint32_t xb = (uint32_t) (x & ~1) * 2;
            const uint16_t lo = tex_rw(xc, lvl, base + i740_3d_texrel(fmt, xb, y, pitch));
            const uint16_t hi = tex_rw(xc, lvl, base + i740_3d_texrel(fmt, xb + 2, y, pitch));
            const uint32_t m  = lo | ((uint32_t) hi << 16);
            int            yy, uu, vv;

            if (((fmt >> 19) & 7) == 3) {
                uu = m & 0xff;
                vv = (m >> 16) & 0xff;
                yy = (x & 1) ? (m >> 24) : ((m >> 8) & 0xff);
            } else {
                uu = (m >> 8) & 0xff;
                vv = m >> 24;
                yy = (x & 1) ? ((m >> 16) & 0xff) : (m & 0xff);
            }
            v = m;
            i740_3d_yuv(yy, uu, vv, out);
            out[3] = 255;
            break;
        }
        default: /* 565 */
            v      = tex_rw(xc, lvl, base + i740_3d_texrel(fmt, x * 2, y, pitch));
            out[0] = ((v & 0x1f) << 3) | ((v >> 2) & 7);
            out[1] = ((v >> 3) & 0xfc) | ((v >> 9) & 3);
            out[2] = ((v >> 8) & 0xf8) | (v >> 13);
            out[3] = 255;
            break;
    }
    *raw = v;
}

static inline int
i740_3d_wrap(int c, int size, int mode)
{
    switch (mode) {
        case 2: /* mirror */
            c &= (size << 1) - 1;
            return (c >= size) ? ((size << 1) - 1 - c) : c;
        case 3: /* clamp */
        case 4:
            return (c < 0) ? 0 : ((c >= size) ? (size - 1) : c);
        default: /* wrap */
            return c & (size - 1);
    }
}

/* One level sampled at (u, v): point or bilinear. Returns 0 for a texel the
   colour key takes out (bilinear: all four). */
static int
i740_3d_sample_level(const i740_ctx_t *xc, int lvl, float u, float v, int linear, uint8_t *out)
{
    const i740_dec_t *d  = xc->d;
    const int         w  = 1 << ((d->lw > lvl) ? (d->lw - lvl) : 0);
    const int         h  = 1 << ((d->lh > lvl) ? (d->lh - lvl) : 0);
    uint32_t          raw;

    if (linear) {
        const float fu    = u * (float) w - 0.5f;
        const float fv    = v * (float) h - 0.5f;
        const int   x0    = (int) floorf(fu);
        const int   y0    = (int) floorf(fv);
        const int   ax    = (int) ((fu - (float) x0) * 256.0f);
        const int   ay    = (int) ((fv - (float) y0) * 256.0f);
        uint8_t     t[4][4];
        int         keyed = 0;

        for (int k = 0; k < 4; k++) {
            i740_3d_texel(xc, lvl, i740_3d_wrap(x0 + (k & 1), w, d->mu), i740_3d_wrap(y0 + (k >> 1), h, d->mv), t[k], &raw);
            if (d->ck && (raw == d->ckey))
                keyed++;
        }
        if (keyed == 4)
            return 0;
        for (int c = 0; c < 4; c++) {
            const int top = t[0][c] * (256 - ax) + t[1][c] * ax;
            const int bot = t[2][c] * (256 - ax) + t[3][c] * ax;

            out[c] = (uint8_t) ((top * (256 - ay) + bot * ay) >> 16);
        }
        return 1;
    }
    i740_3d_texel(xc, lvl, i740_3d_wrap((int) floorf(u * (float) w), w, d->mu), i740_3d_wrap((int) floorf(v * (float) h), h, d->mv), out,
                  &raw);
    return !(d->ck && (raw == d->ckey));
}

/* Samples the texture at (u, v) (0-1 across it) with the level of detail
   lod (log2 of texels per pixel, from the pixel's own derivatives). The
   filters are the D3DFILTER values (states 10h min, 11h mag), as the SDM's
   2.2.5.5/2.2.5.6 describe them: magnification (lod <= 0) samples level 0,
   point or bilinear; minification with NEAREST/LINEAR level 0 too,
   MIPNEAREST/MIPLINEAR the nearest level (point/bilinear), LINEARMIPNEAREST
   and LINEARMIPLINEAR the two nearest levels blended (trilinear). Returns 0
   for a texel the colour key takes out. */
static int
i740_3d_sample(const i740_ctx_t *xc, float u, float v, float lod, uint8_t *out)
{
    const i740_dec_t *d    = xc->d;
    const int         maxl = d->maxl;
    int               filt;

    if (lod <= 0.0f) {
        filt = d->fmag;
        return i740_3d_sample_level(xc, 0, u, v, (filt == 2) || (filt == 4) || (filt == 6), out);
    }
    filt = d->fmin;
    switch (filt) {
        case 3: /* MIPNEAREST */
        case 4: /* MIPLINEAR */ {
            int lvl = (int) (lod + 0.5f);

            if (lvl > maxl)
                lvl = maxl;
            return i740_3d_sample_level(xc, lvl, u, v, filt == 4, out);
        }
        case 5: /* LINEARMIPNEAREST */
        case 6: /* LINEARMIPLINEAR */ {
            int       l0 = (int) lod;
            const int f  = (int) ((lod - (float) l0) * 256.0f);
            uint8_t   a[4], b[4];
            int       ka, kb;

            if (l0 >= maxl)
                return i740_3d_sample_level(xc, maxl, u, v, filt == 6, out);
            ka = i740_3d_sample_level(xc, l0, u, v, filt == 6, a);
            kb = i740_3d_sample_level(xc, l0 + 1, u, v, filt == 6, b);
            if (!ka && !kb)
                return 0;
            if (!ka)
                memcpy(a, b, 4);
            else if (!kb)
                memcpy(b, a, 4);
            for (int c = 0; c < 4; c++)
                out[c] = (uint8_t) ((a[c] * (256 - f) + b[c] * f) >> 8);
            return 1;
        }
        default: /* NEAREST, LINEAR: no mip map */
            return i740_3d_sample_level(xc, 0, u, v, filt == 2, out);
    }
}

static inline int
i740_3d_cmp(int func, uint32_t a, uint32_t b)
{
    switch (func) {
        case 1:
            return 0;
        case 2:
            return a < b;
        case 3:
            return a == b;
        case 4:
            return a <= b;
        case 5:
            return a > b;
        case 6:
            return a != b;
        case 7:
            return a >= b;
        default:
            return 1;
    }
}

/* A D3DBLEND factor for one channel (0-255 scale) of source s/sa and
   destination d (whose alpha is 255: the 565 colour buffer has none). */
static inline int
i740_3d_factor(int f, int s, int sa, int d)
{
    switch (f) {
        case 1:
            return 0;
        case 3:
            return s;
        case 4:
            return 255 - s;
        case 5:
        case 12:
            return sa;
        case 6:
        case 13:
            return 255 - sa;
        case 7:
            return 255;
        case 8:
            return 0;
        case 9:
            return d;
        case 10:
            return 255 - d;
        case 11:
            return (sa < 255) ? sa : 255;
        default:
            return 255;
    }
}

void
i740_3d_vertex(const uint32_t *p, i740_vtx_t *v)
{
    float    f[8];
    uint32_t c = p[4];
    uint32_t s = p[5];

    memcpy(f, p, sizeof(f));
    v->x    = f[0];
    v->y    = f[1];
    v->z    = f[2];
    v->w    = f[3];
    v->u    = f[6];
    v->v    = f[7];
    v->c[0] = (float) (c & 0xff);
    v->c[1] = (float) ((c >> 8) & 0xff);
    v->c[2] = (float) ((c >> 16) & 0xff);
    v->c[3] = (float) (c >> 24);
    v->s[0] = (float) (s & 0xff);
    v->s[1] = (float) ((s >> 8) & 0xff);
    v->s[2] = (float) ((s >> 16) & 0xff);
    v->s[3] = (float) (s >> 24);
}

static void
i740_3d_decode(const i740_3d_t *r, i740_dec_t *d)
{
    const uint32_t desc = r->dst_desc;
    const int      nlvl = r->tex[0] ? (int) r->tex[0] : 1;

    d->dst       = r->dst_addr;
    d->dpitch    = ((desc >> 17) & 0x1ff) << 3;
    d->cw        = ((desc & 0x1ff) + 1) << 2;
    d->ch        = (((desc >> 9) & 0xff) + 1) << 2;
    d->zbase     = r->z_addr;
    d->zpitch    = r->z_pitch << 3;
    d->zen       = (r->state[0x03] & 0xff) && d->zpitch;
    d->zwr       = d->zen && (r->state[0x04] & 1);
    d->zfunc     = r->state[0x18] & 0xf;
    d->tex       = (r->state[0x0d] & 1) && r->tex[3];
    /* State 1Ch: the attributes shaded flat, a mask (gfxdd32 b00baaee:
       D3DSHADE_FLAT sends 0Fh, D3DSHADE_GOURAUD 0; the SDM: alpha, fog,
       specular and colour are shaded separately). Which bit is which is
       unknown and the driver sends only 0 or 0Fh: any bit is taken as flat
       colour. It was read the other way round, so Gouraud scenes were drawn
       flat (3DMark 99's bump-mapping test faceted in its 25x20 grid). */
    d->gour      = (r->state[0x1c] & 0xf) == 0;
    d->blend     = r->state[0x06] & 1;
    d->atest     = r->state[0x05] & 1;
    d->afunc     = r->state[0x1a] & 0xf;
    d->aref      = r->state[0x19] & 0xff;
    d->fog       = r->state[0x07] & 1;
    d->spec      = r->state[0x08] & 1;
    d->mblend    = r->state[0x12] & 7;
    d->sfac      = r->state[0x15] & 0xf;
    d->dfac      = r->state[0x16] & 0xf;
    d->cull      = r->state[0x17] & 3;
    d->fog_color = r->fog_color;
    d->ckey      = r->ckey;
    d->ck        = r->state[0x22] != 0;
    d->lw        = r->tex[2] & 0xf;
    d->lh        = (r->tex[2] >> 16) & 0xf;
    d->tw        = 1 << d->lw;
    d->th        = 1 << d->lh;
    d->maxl      = ((nlvl > 12) ? 12 : nlvl) - 1;
    d->fmin      = r->state[0x10] & 0xff;
    d->fmag      = r->state[0x11] & 0xff;
    d->mu        = r->state[0x0e] & 7;
    d->mv        = r->state[0x0f] & 7;
    d->fmt       = r->tex[1];
    /* State 13h, the LOD bias: gfxdd32 (b00bca8c) sends trunc((-1 - D3D
       bias) x 16) clamped to -64..63, so the D3D bias is -v/16 - 1 (FFF0h,
       the default, is 0). */
    d->lod_bias = -(float) (int16_t) (r->state[0x13] & 0xffff) / 16.0f - 1.0f;
}

/* A triangle's setup: 0 when it draws nothing (no area, culled, off the
   colour buffer). */
static int
i740_3d_setup(const i740_dec_t *d, const i740_vtx_t *v0, const i740_vtx_t *v1, const i740_vtx_t *v2, i740_tri_t *t)
{
    const float area = (v1->x - v0->x) * (v2->y - v0->y) - (v2->x - v0->x) * (v1->y - v0->y);
    float       iarea;

    if (area == 0.0f)
        return 0;
    /* D3DCULL_CW (2) drops clockwise triangles: in screen space, y down,
       those have a positive area here. */
    if (((d->cull == 2) && (area > 0.0f)) || ((d->cull == 3) && (area < 0.0f)))
        return 0;
    iarea = 1.0f / area;

    t->minx = (int) ceilf(fminf(v0->x, fminf(v1->x, v2->x)));
    t->maxx = (int) floorf(fmaxf(v0->x, fmaxf(v1->x, v2->x)));
    t->miny = (int) ceilf(fminf(v0->y, fminf(v1->y, v2->y)));
    t->maxy = (int) floorf(fmaxf(v0->y, fmaxf(v1->y, v2->y)));
    if (t->minx < 0)
        t->minx = 0;
    if (t->miny < 0)
        t->miny = 0;
    if (t->maxx >= d->cw)
        t->maxx = d->cw - 1;
    if (t->maxy >= d->ch)
        t->maxy = d->ch - 1;
    if ((t->minx > t->maxx) || (t->miny > t->maxy))
        return 0;

    t->v[0]  = *v0;
    t->v[1]  = *v1;
    t->v[2]  = *v2;
    t->area  = area;
    t->iarea = iarea;
    /* Screen-space gradients of W (1/w), U*W and V*W in texels: the pixel's
       level of detail comes from them (see i740_3d_shade). */
    {
        const float ex1 = v1->x - v0->x, ey1 = v1->y - v0->y;
        const float ex2 = v2->x - v0->x, ey2 = v2->y - v0->y;
#define I740_DX(a0, a1, a2) ((((a1) - (a0)) * ey2 - ((a2) - (a0)) * ey1) * iarea)
#define I740_DY(a0, a1, a2) ((((a2) - (a0)) * ex1 - ((a1) - (a0)) * ex2) * iarea)
        t->dw_dx  = I740_DX(v0->w, v1->w, v2->w);
        t->dw_dy  = I740_DY(v0->w, v1->w, v2->w);
        t->duw_dx = I740_DX(v0->u * v0->w, v1->u * v1->w, v2->u * v2->w) * (float) d->tw;
        t->duw_dy = I740_DY(v0->u * v0->w, v1->u * v1->w, v2->u * v2->w) * (float) d->tw;
        t->dvw_dx = I740_DX(v0->v * v0->w, v1->v * v1->w, v2->v * v2->w) * (float) d->th;
        t->dvw_dy = I740_DY(v0->v * v0->w, v1->v * v1->w, v2->v * v2->w) * (float) d->th;
#undef I740_DX
#undef I740_DY
    }
    return 1;
}

/* One edge's side of pixel (px, py), signed so that inside is positive: the
   edge function of a -> b, the same products whichever triangle has the
   edge, so two triangles sharing it get exactly opposite values. 0 (on the
   edge) counts as inside only for a top or left edge. */
static inline int
i740_3d_edge_in(const i740_vtx_t *a, const i740_vtx_t *b, float px, float py, int neg)
{
    float e  = (a->x - px) * (b->y - py) - (b->x - px) * (a->y - py);
    float ex = b->x - a->x;
    float ey = b->y - a->y;

    if (neg) {
        e  = -e;
        ex = -ex;
        ey = -ey;
    }
    if (e != 0.0f)
        return e > 0.0f;
    return (ey < 0.0f) || ((ey == 0.0f) && (ex > 0.0f));
}

/* Is pixel (x, y) inside, and its barycentric weights. Inside is decided on
   the three edge functions themselves, with the top-left rule for a pixel
   on an edge: a mesh's shared edges are then watertight. It used to be
   decided on the weights, the third one 1 - b0 - b1, whose rounding left
   pixels on a shared edge out of both triangles (or in both): 3DMark 99
   draws its bump-mapping test and its title screens as screen-space grids
   with vertices on whole pixels, and every grid row and diagonal came out
   as a black line or a hatching of holes (the "stipple" of the title
   screens: grids of 3-pixel cells). The weights are as before (the GPU
   lane computes the same ones). */
static inline int
i740_3d_cover(const i740_tri_t *t, int x, int y, float *pb0, float *pb1, float *pb2)
{
    const i740_vtx_t *v0  = &t->v[0], *v1 = &t->v[1], *v2 = &t->v[2];
    const float       px  = (float) x;
    const float       py  = (float) y;
    const int         neg = t->area < 0.0f;
    float             b0, b1;

    if (!i740_3d_edge_in(v1, v2, px, py, neg) || !i740_3d_edge_in(v2, v0, px, py, neg) || !i740_3d_edge_in(v0, v1, px, py, neg))
        return 0;
    b0   = ((v1->x - px) * (v2->y - py) - (v2->x - px) * (v1->y - py)) * t->iarea;
    b1   = ((v2->x - px) * (v0->y - py) - (v0->x - px) * (v2->y - py)) * t->iarea;
    *pb0 = b0;
    *pb1 = b1;
    *pb2 = 1.0f - b0 - b1;
    return 1;
}

/* One covered pixel: 1 if it wrote local memory (Z or colour). */
static int
i740_3d_shade(const i740_ctx_t *xc, const i740_tri_t *t, int x, int y, float b0, float b1, float b2)
{
    const i740_dec_t *d     = xc->d;
    uint8_t          *vram  = xc->e->vram;
    const uint32_t    vm2   = xc->e->vram_size - 2;
    const i740_vtx_t *v0    = &t->v[0], *v1 = &t->v[1], *v2 = &t->v[2];
    const uint32_t    row   = d->dst + y * (int) d->dpitch;
    const uint32_t    zrow  = d->zbase + y * (int) d->zpitch;
    const uint32_t    a     = row + x * 2;
    int               wrote = 0;
    uint8_t           col[4];
    uint32_t          dd;
    float             zf;
    int               out[4];

    zf = b0 * v0->z + b1 * v1->z + b2 * v2->z;
    if (d->zen) {
        uint32_t z  = (zf <= 0.0f) ? 0 : ((zf >= 1.0f) ? 0xffff : (uint32_t) (zf * 65535.0f));
        uint32_t za = zrow + x * 2;
        uint32_t zo = *(uint16_t *) &vram[za & vm2];

        if (!i740_3d_cmp(d->zfunc, z, zo))
            return 0;
        if (d->zwr) {
            *(uint16_t *) &vram[za & vm2] = z;
            wrote                         = 1;
        }
    }

    /* The vertex colour. */
    if (d->gour) {
        for (int c = 0; c < 4; c++)
            out[c] = (int) (b0 * v0->c[c] + b1 * v1->c[c] + b2 * v2->c[c]);
    } else {
        for (int c = 0; c < 4; c++)
            out[c] = (int) v0->c[c];
    }

    if (d->tex) {
        const float w   = b0 * v0->w + b1 * v1->w + b2 * v2->w;
        const float iw  = (w != 0.0f) ? (1.0f / w) : 0.0f;
        const float u   = (b0 * v0->u * v0->w + b1 * v1->u * v1->w + b2 * v2->u * v2->w) * iw;
        const float vv  = (b0 * v0->v * v0->w + b1 * v1->v * v1->w + b2 * v2->v * v2->w) * iw;
        float       lod = 0.0f;

        {
            /* The level of detail from this pixel's derivatives of the
               perspective-correct texel coordinates (U = UW / W: dU/dx =
               (dUW/dx - U dW/dx) / W), the larger of the two screen axes'
               footprints. */
            const float tu   = u * (float) d->tw;
            const float tv   = vv * (float) d->th;
            const float dudx = (t->duw_dx - tu * t->dw_dx) * iw;
            const float dvdx = (t->dvw_dx - tv * t->dw_dx) * iw;
            const float dudy = (t->duw_dy - tu * t->dw_dy) * iw;
            const float dvdy = (t->dvw_dy - tv * t->dw_dy) * iw;
            const float rx   = dudx * dudx + dvdx * dvdx;
            const float ry   = dudy * dudy + dvdy * dvdy;
            const float rho2 = (rx > ry) ? rx : ry;

            if (xc->det)
                lod = (rho2 > 0.0f) ? (0.5f * i740_log2_det(rho2)) : -1.0f;
            else
                lod = (rho2 > 0.0f) ? (0.5f * log2f(rho2)) : -1.0f;
            lod += d->lod_bias;
        }
        if (!i740_3d_sample(xc, u, vv, lod, col))
            return wrote;
        switch (d->mblend) {
            case 0: /* decal */
            case 4:
                for (int c = 0; c < 3; c++)
                    out[c] = col[c];
                if (d->mblend == 0)
                    out[3] = col[3];
                break;
            case 2: /* decal alpha */
                for (int c = 0; c < 3; c++)
                    out[c] = (col[c] * col[3] + out[c] * (255 - col[3])) / 255;
                break;
            case 3: /* modulate alpha */
                for (int c = 0; c < 4; c++)
                    out[c] = (col[c] * out[c]) / 255;
                break;
            default: /* modulate (1, 5) */
                for (int c = 0; c < 3; c++)
                    out[c] = (col[c] * out[c]) / 255;
                if ((d->mblend == 1) && (d->fmt & 0x40000) && (((d->fmt >> 19) & 7) != 1))
                    out[3] = col[3];
                break;
        }
    }

    if (d->spec) {
        for (int c = 0; c < 3; c++) {
            out[c] += (int) (b0 * v0->s[c] + b1 * v1->s[c] + b2 * v2->s[c]);
            if (out[c] > 255)
                out[c] = 255;
        }
    }
    if (d->fog) {
        const int f = (int) (b0 * v0->s[3] + b1 * v1->s[3] + b2 * v2->s[3]);

        for (int c = 0; c < 3; c++)
            out[c] = (out[c] * f + ((d->fog_color >> (c * 8)) & 0xff) * (255 - f)) / 255;
    }

    if (d->atest && !i740_3d_cmp(d->afunc, out[3] & 0xf8, d->aref & 0xf8))
        return wrote;

    dd = *(uint16_t *) &vram[a & vm2];
    if (d->blend) {
        const int db    = ((dd & 0x1f) << 3) | ((dd >> 2) & 7);
        const int dg    = ((dd >> 3) & 0xfc) | ((dd >> 9) & 3);
        const int dr    = ((dd >> 8) & 0xf8) | (dd >> 13);
        const int dc[3] = { db, dg, dr };
        int       sf    = d->sfac;
        int       df    = d->dfac;

        if (sf == 12) { /* both source alpha */
            df = 6;
        } else if (sf == 13) {
            sf = 6;
            df = 5;
        }
        for (int c = 0; c < 3; c++) {
            const int v = (out[c] * i740_3d_factor(sf, out[c], out[3], dc[c]) + dc[c] * i740_3d_factor(df, out[c], out[3], dc[c])) / 255;

            out[c] = (v > 255) ? 255 : v;
        }
    }
    for (int c = 0; c < 3; c++)
        out[c] = (out[c] < 0) ? 0 : ((out[c] > 255) ? 255 : out[c]);
    *(uint16_t *) &vram[a & vm2] = ((out[2] & 0xf8) << 8) | ((out[1] & 0xfc) << 3) | (out[0] >> 3);
    return 1;
}

/* A triangle drawn at once, as the engine always did. */
static uint32_t
i740_3d_draw_now(i740_eng_t *e, i740_3d_t *s, const i740_dec_t *d, const i740_tri_t *t)
{
    const i740_ctx_t xc   = { e, s, d, NULL, NULL, e->det };
    uint32_t         npix = 0;

    for (int y = t->miny; y <= t->maxy; y++) {
        const uint32_t row = d->dst + y * (int) d->dpitch;
        int            any = 0;

        for (int x = t->minx; x <= t->maxx; x++) {
            float b0, b1, b2;

            if (!i740_3d_cover(t, x, y, &b0, &b1, &b2))
                continue;
            npix++;
            any |= i740_3d_shade(&xc, t, x, y, b0, b1, b2);
        }
        if (any) {
            e->mark(e->priv, (row + t->minx * 2) & (e->vram_size - 1));
            e->mark(e->priv, (row + t->maxx * 2) & (e->vram_size - 1));
        }
    }
    return npix;
}

/* ------------------------------------------------------------ batches */

static void gpu_wait(i740_eng_t *e, uint32_t lo, uint32_t hi);
static int  gpu_shade(i740_eng_t *e);
static void gpu_close(i740_eng_t *e);
static void gpu_busy(i740_eng_t *e, uint32_t *lo, uint32_t *hi);
static struct i740_gpu_t *gpu_init(i740_eng_t *e);
static void               gpu_stats(i740_eng_t *e);

/* The bytes a surface covers: [lo, hi). */
static inline void
surf_range(const i740_surf_t *sf, uint32_t *lo, uint32_t *hi)
{
    *lo = sf->base + sf->ylo * sf->pitch;
    *hi = sf->base + sf->yhi * sf->pitch + sf->wbytes;
}

static void
eng_busy_update(i740_eng_t *e)
{
    uint32_t lo = 0xffffffff, hi = 0;

    for (int i = 0; i < e->nsurf; i++) {
        uint32_t a, b;

        surf_range(&e->surf[i], &a, &b);
        if (a < lo)
            lo = a;
        if (b > hi)
            hi = b;
    }
    if (e->gpu)
        gpu_busy(e, &lo, &hi);
    e->pub.busy_lo = lo;
    e->pub.busy_hi = hi;
}

static void
surf_add(i740_eng_t *e, uint32_t base, uint32_t pitch, uint32_t wbytes, int ylo, int yhi)
{
    i740_surf_t *sf;

    for (int i = 0; i < e->nsurf; i++) {
        sf = &e->surf[i];
        if ((sf->base == base) && (sf->pitch == pitch)) {
            if (wbytes > sf->wbytes)
                sf->wbytes = wbytes;
            if (ylo < sf->ylo)
                sf->ylo = ylo;
            if (yhi > sf->yhi)
                sf->yhi = yhi;
            return;
        }
    }
    if (e->nsurf >= I3_SURFS) {
        if (e->why < 0)
            e->why = FB_SURFACES;
        return;
    }
    sf         = &e->surf[e->nsurf++];
    sf->base   = base;
    sf->pitch  = pitch;
    sf->wbytes = wbytes;
    sf->ylo    = ylo;
    sf->yhi    = yhi;
}

/* Can the GPU take the batch's surfaces: inside local memory, even, no
   two overlapping, no surface's rows overlapping each other. */
static int
surf_check(i740_eng_t *e)
{
    for (int i = 0; i < e->nsurf; i++) {
        const i740_surf_t *sf = &e->surf[i];
        uint32_t           lo, hi;

        surf_range(sf, &lo, &hi);
        if ((sf->base & 1) || (sf->pitch & 1) || (hi > e->vram_size) || (hi < lo))
            return FB_PASTVRAM;
        if ((sf->pitch < sf->wbytes) && (sf->yhi > sf->ylo))
            return FB_ALIAS;
        for (int j = 0; j < i; j++) {
            uint32_t a, b;

            surf_range(&e->surf[j], &a, &b);
            if ((lo < b) && (hi > a))
                return FB_ALIAS;
        }
    }
    return -1;
}

static void
batch_reset(i740_eng_t *e)
{
    e->nds = e->ntris = e->nspans = e->nsurf = 0;
    e->ncap                                  = 0;
    e->npix                                  = 0;
    e->cur                                   = -1;
    e->why                                   = -1;
}

/* Every page the batch's surfaces cover marked changed. */
static void
batch_mark(i740_eng_t *e)
{
    for (int i = 0; i < e->nsurf; i++) {
        uint32_t lo, hi;

        surf_range(&e->surf[i], &lo, &hi);
        for (uint32_t a = lo & ~0xfffu; a < hi; a += 0x1000)
            e->mark(e->priv, a & (e->vram_size - 1));
    }
}

/* The batch shaded on the CPU, serially (the textures as it copied them). */
static void
batch_shade_cpu(i740_eng_t *e)
{
    int        cur = -1;
    i740_ctx_t xc  = { e, NULL, NULL, e->cap, NULL, e->det };

    for (int i = 0; i < e->nspans; i++) {
        const i740_span_t *sp = &e->spans[i];
        const i740_tri_t  *t  = &e->tris[sp->tri];

        if (t->ds != cur) {
            cur    = t->ds;
            xc.s   = &e->ds[cur].s;
            xc.d   = &e->ds[cur].d;
            xc.off = e->ds[cur].off;
        }
        for (int x = sp->x0; x <= sp->x1; x++) {
            float b0, b1, b2;

            if (i740_3d_cover(t, x, sp->y, &b0, &b1, &b2))
                i740_3d_shade(&xc, t, x, sp->y, b0, b1, b2);
        }
    }
    batch_mark(e);
}

/* The open batch shaded: handed to the GPU, or drawn on the CPU now. */
static void
batch_flush(i740_eng_t *e)
{
    if (!e->ntris) {
        batch_reset(e);
        return;
    }
    if (e->why < 0)
        e->why = surf_check(e);
    if (!(e->gpu && (e->why < 0) && gpu_shade(e))) {
        if (e->why >= 0)
            fb_note(e, e->why);
        if (e->gpu)
            gpu_wait(e, 0, 0xffffffff);
        batch_shade_cpu(e);
    }
    batch_reset(e);
    eng_busy_update(e);
}

/* A texture level's bytes from its base: as far as the last texel's. */
static uint32_t
tex_level_len(const i740_dec_t *d, int lvl)
{
    const int      h     = 1 << ((d->lh > lvl) ? (d->lh - lvl) : 0);
    const uint32_t pitch = i740_3d_pitch(d->fmt, d->lw, lvl);

    return i740_3d_texrel(d->fmt, pitch - 1, h - 1, pitch) + 1;
}

/* Copies the draw state's texture levels into the batch: -1 done, else
   why it cannot. */
static int
tex_capture(i740_eng_t *e, i740_ds_t *ds)
{
    const i740_dec_t *d   = &ds->d;
    const int         mip = (d->fmin >= 3) && (d->fmin <= 6);
    const int         nl  = mip ? (d->maxl + 1) : 1;
    uint32_t          all = 0;

    if (nl < 1)
        return FB_TEXLEVELS;
    for (int l = 0; l < nl; l++) {
        const uint32_t base = ds->s.tex[3 + l];
        const uint32_t len  = tex_level_len(d, l);

        if ((base < I740_3D_LOCAL) || ((base + len) < base))
            return FB_TEXLOCAL;
        /* every level together, as they are stored (DWord aligned) */
        all += (len + 3) & ~3u;
        if ((len > I3_CAP) || (all > I3_CAP) || ((e->ncap + all) > I3_CAP))
            return FB_TEXSIZE;
    }
    for (int l = 0; l < nl; l++) {
        const uint32_t base = ds->s.tex[3 + l];
        const uint32_t len  = tex_level_len(d, l);
        uint8_t       *dst  = e->cap + e->ncap;

        for (uint32_t o = 0; o < len;) {
            const uint32_t a = base + o;
            uint32_t       n = 0x1000 - (a & 0xfff);
            const uint8_t *p;

            if (n > (len - o))
                n = len - o;
            p = agpgart_bus_ptr(a, n);
            if (p)
                memcpy(dst + o, p, n);
            else {
                for (uint32_t i = 0; i < n; i++)
                    dst[o + i] = mem_readb_phys(a + i);
            }
            o += n;
        }
        if (e->verify) {
            /* the copy against what the CPU reads */
            for (uint32_t i = 0; i < len; i++) {
                if (dst[i] != mem_readb_phys(base + i)) {
                    e->v_cap_bad++;
                    pclog("i740 3D verify: texture copy differs at %08X (+%u): %02X, read %02X\n", base + i, i, dst[i],
                          mem_readb_phys(base + i));
                    break;
                }
            }
        }
        ds->off[l] = e->ncap;
        e->ncap += (len + 3) & ~3u;
    }
    return -1;
}

/* The open batch's draw state for s: the last one if s has not changed
   and the parser has not stopped since; else a new one. -1 (with
   *why) when the triangle must be drawn on the CPU. */
static int
batch_state(i740_eng_t *e, const i740_3d_t *s, int *why)
{
    i740_ds_t *ds;
    int        w;

    if ((e->cur >= 0) && (e->cur_epoch == e->epoch) && !memcmp(&e->ds[e->cur].s, s, offsetof(i740_3d_t, tris)))
        return e->cur;
    if (e->nds >= I3_STATES)
        batch_flush(e);
    ds = &e->ds[e->nds];
    memcpy(&ds->s, s, sizeof(i740_3d_t));
    i740_3d_decode(s, &ds->d);
    memset(ds->off, 0, sizeof(ds->off));
    if (ds->d.tex && ((w = tex_capture(e, ds)) >= 0)) {
        if ((w == FB_TEXSIZE) && e->ncap) {
            /* room again in an empty batch */
            batch_flush(e);
            return batch_state(e, s, why);
        }
        *why = w;
        return -1;
    }
    e->cur       = e->nds++;
    e->cur_epoch = e->epoch;
    return e->cur;
}

/* A triangle into the open batch: its covered pixels found row by row.
   0xffffffff when the batch is full (nothing added). */
static uint32_t
batch_add(i740_eng_t *e, int dsi, i740_tri_t *t)
{
    const i740_dec_t *d     = &e->ds[dsi].d;
    uint32_t          npix  = 0;
    const int         ti    = e->ntris;
    const int         first = e->nspans;

    if (e->ntris >= I3_TRIS)
        return 0xffffffff;
    t->ds = dsi;
    for (int y = t->miny; y <= t->maxy; y++) {
        int x0 = -1;

        for (int x = t->minx; x <= (t->maxx + 1); x++) {
            float b0, b1, b2;
            int   in = (x <= t->maxx) && i740_3d_cover(t, x, y, &b0, &b1, &b2);

            if (in) {
                npix++;
                if (x0 < 0)
                    x0 = x;
            } else if (x0 >= 0) {
                i740_span_t *sp;

                if (e->nspans >= I3_SPANS) {
                    e->nspans = first; /* taken back */
                    return 0xffffffff;
                }
                sp      = &e->spans[e->nspans++];
                sp->y   = y;
                sp->x0  = x0;
                sp->x1  = x - 1;
                sp->tri = ti;
                x0      = -1;
            }
        }
    }
    e->tris[e->ntris++] = *t;
    surf_add(e, d->dst, d->dpitch, d->cw * 2, t->miny, t->maxy);
    if (d->zen)
        surf_add(e, d->zbase, d->zpitch, d->cw * 2, t->miny, t->maxy);
    e->npix += npix;
    return npix;
}

uint32_t
i740_3d_draw(i740_3d_eng_t *pe, i740_3d_t *s, const i740_vtx_t *v0, const i740_vtx_t *v1, const i740_vtx_t *v2)
{
    i740_eng_t *e = (i740_eng_t *) pe;
    i740_dec_t  d;
    i740_tri_t  t;
    int         dsi, why = -1;
    uint32_t    n;

    if (!e->gpu) {
        i740_3d_decode(s, &d);
        if (!i740_3d_setup(&d, v0, v1, v2, &t))
            return 0;
        s->tris++;
        return i740_3d_draw_now(e, s, &d, &t);
    }
    dsi = batch_state(e, s, &why);
    if (dsi < 0) {
        /* drawn now, everything before it first */
        fb_note(e, why);
        i740_3d_sync(pe);
        i740_3d_decode(s, &d);
        if (!i740_3d_setup(&d, v0, v1, v2, &t))
            return 0;
        s->tris++;
        return i740_3d_draw_now(e, s, &d, &t);
    }
    if (!i740_3d_setup(&e->ds[dsi].d, v0, v1, v2, &t))
        return 0;
    s->tris++;
    if ((n = batch_add(e, dsi, &t)) == 0xffffffff) {
        /* full: a new batch (its state again: it fitted before) */
        batch_flush(e);
        dsi = batch_state(e, s, &why);
        if ((dsi < 0) || ((n = batch_add(e, dsi, &t)) == 0xffffffff)) {
            fb_note(e, (dsi < 0) ? why : FB_ROWS);
            i740_3d_sync(pe);
            i740_3d_decode(s, &d);
            return i740_3d_draw_now(e, s, &d, &t);
        }
    }
    eng_busy_update(e);
    return n;
}

void
i740_3d_touch_slow(i740_3d_eng_t *pe, uint32_t lo, uint32_t hi)
{
    i740_eng_t *e = (i740_eng_t *) pe;

    for (int i = 0; i < e->nsurf; i++) {
        uint32_t a, b;

        surf_range(&e->surf[i], &a, &b);
        if ((lo < b) && (hi > a)) {
            batch_flush(e);
            break;
        }
    }
    if (e->gpu)
        gpu_wait(e, lo, hi);
    eng_busy_update(e);
}

void
i740_3d_sync(i740_3d_eng_t *pe)
{
    i740_eng_t *e = (i740_eng_t *) pe;

    if (!e)
        return;
    batch_flush(e);
    if (e->gpu)
        gpu_wait(e, 0, 0xffffffff);
    eng_busy_update(e);
}

void
i740_3d_idle(i740_3d_eng_t *pe)
{
    i740_eng_t *e = (i740_eng_t *) pe;

    if (!e || !e->gpu)
        return;
    e->epoch++;
    if (e->ntris && (e->npix >= e->kick))
        batch_flush(e);
}

void
i740_3d_mem_written(i740_3d_eng_t *pe)
{
    i740_eng_t *e = (i740_eng_t *) pe;

    if (e)
        e->epoch++;
}

int
i740_3d_gpu_on(const i740_3d_eng_t *pe)
{
    return pe && (((const i740_eng_t *) pe)->gpu != NULL);
}

void
i740_3d_texel_live(i740_3d_eng_t *pe, const i740_3d_t *s, int lvl, int x, int y, uint8_t *out, uint32_t *raw)
{
    i740_eng_t      *e = (i740_eng_t *) pe;
    i740_dec_t       d;
    const i740_ctx_t xc = { e, s, &d, NULL, NULL, e->det };

    i740_3d_sync(pe);
    i740_3d_decode(s, &d);
    i740_3d_texel(&xc, lvl, x, y, out, raw);
}

uint8_t
i740_3d_rb_live(i740_3d_eng_t *pe, uint32_t a)
{
    i740_eng_t *e = (i740_eng_t *) pe;

    if (a < I740_3D_LOCAL)
        return e->vram[a & (e->vram_size - 1)];
    return mem_readb_phys(a);
}

i740_3d_eng_t *
i740_3d_eng_init(uint8_t *vram, uint32_t vram_size, i740_3d_mark_t mark, void *priv, int gpu)
{
    i740_eng_t *e = (i740_eng_t *) calloc(1, sizeof(i740_eng_t));
    const char *v;

    e->vram      = vram;
    e->vram_size = vram_size;
    e->mark      = mark;
    e->priv      = priv;
    e->pub.busy_lo = 0xffffffff;
    e->pub.busy_hi = 0;
    batch_reset(e);
    v         = getenv("I740_3D_VERIFY");
    e->verify = v && (*v == '1');
    v         = getenv("I740_GPU_KICK");
    e->kick   = (v && *v) ? (uint32_t) strtoul(v, NULL, 0) : 4096;
    if (gpu || (getenv("I740_GPU") && (*getenv("I740_GPU") == '1'))) {
        e->ds    = (i740_ds_t *) calloc(I3_STATES, sizeof(i740_ds_t));
        e->tris  = (i740_tri_t *) calloc(I3_TRIS, sizeof(i740_tri_t));
        e->spans = (i740_span_t *) calloc(I3_SPANS, sizeof(i740_span_t));
        e->cap   = (uint8_t *) calloc(1, I3_CAP);
        if (e->ds && e->tris && e->spans && e->cap)
            e->gpu = gpu_init(e);
        if (e->gpu)
            e->det = 1;
        else {
            free(e->ds);
            free(e->tris);
            free(e->spans);
            free(e->cap);
            e->ds    = NULL;
            e->tris  = NULL;
            e->spans = NULL;
            e->cap   = NULL;
        }
    }
    return &e->pub;
}

void
i740_3d_eng_close(i740_3d_eng_t *pe)
{
    i740_eng_t *e = (i740_eng_t *) pe;

    if (!e)
        return;
    i740_3d_sync(pe);
    if (e->gpu) {
        i740_3d_stats(pe);
        gpu_close(e);
    }
    free(e->ds);
    free(e->tris);
    free(e->spans);
    free(e->cap);
    free(e);
}

void
i740_3d_stats(i740_3d_eng_t *pe)
{
    i740_eng_t *e = (i740_eng_t *) pe;

    if (!e || !e->gpu) {
        pclog("i740 3D: on the CPU\n");
        return;
    }
    gpu_stats(e);
    for (int i = 0; i < FB_COUNT; i++) {
        if (e->fb[i])
            pclog("i740 GPU: %llu x left to the CPU: %s\n", (unsigned long long) e->fb[i], fb_name[i]);
    }
    if (e->verify)
        pclog("i740 3D verify: %u batches compared, %u differed; %u texture copies differed\n", e->v_flushes, e->v_bad, e->v_cap_bad);
}

/* --------------------------------------------------------- the GPU lane */

/* The "Draw 3D on the host GPU" option (or I740_GPU=1), as the Intel
   810/815's: a flushed batch is shaded by a Vulkan compute kernel
   (vid_intel_i740_3d_gpu.comp) instead of the CPU. Setup stays here; the
   kernel takes the same draw states, triangles and spans.

   The GPU keeps a device-local mirror of local memory. A flush copies the
   batch's surfaces in through the staging buffer, except what a batch
   still in flight draws into (the mirror's bytes are newer), and its
   textures into the slot's part of the texture arena; the kernel runs, and
   the surfaces come back the same way when a sync point waits for the
   batch (gpu_wait: oldest first) or its slot is needed again. A flush
   only submits, so the GPU works while the guest goes on.

   Vulkan is opened at run time (vid_intel_i740_vk.c, the Intel 740's own
   copy of the plumbing), so a host without it only logs that the lane is
   off. I740_3D_VERIFY=1 compares every batch with the CPU's result. */

#ifndef I740_GPU_HAVE_VULKAN

static struct i740_gpu_t *
gpu_init(UNUSED(i740_eng_t *e))
{
    pclog("i740 GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return NULL;
}

static void
gpu_close(UNUSED(i740_eng_t *e))
{
}

static int
gpu_shade(UNUSED(i740_eng_t *e))
{
    return 0;
}

static void
gpu_wait(UNUSED(i740_eng_t *e), UNUSED(uint32_t lo), UNUSED(uint32_t hi))
{
}

static void
gpu_busy(UNUSED(i740_eng_t *e), UNUSED(uint32_t *lo), UNUSED(uint32_t *hi))
{
}

static void
gpu_stats(UNUSED(i740_eng_t *e))
{
}

#else

#    include <beige/vid_intel_i740_vk.h>
#    include <beige/i740_3d_gpu_spv.h>

#    define GPU_ROWS  1024
#    define GPU_ARENA (32u << 20) /* every slot's textures */
#    define GPU_UPS   (I3_SURFS * (1 + I740_VK_SLOTS * I3_SURFS))

/* A draw state as the kernel reads it (std430, every field 4 bytes). */
typedef struct {
    uint32_t dst, dpitch, zbase, zpitch;
    int32_t  zen, zwr, zfunc, tex, gour, blend, atest, afunc, aref, fog, spec, mblend, sfac, dfac;
    uint32_t fog_color, ckey;
    int32_t  ck, lw, lh, tw, th, maxl, fmin, fmag, mu, mv;
    uint32_t fmt;
    int32_t  tcol;
    float    lod_bias;
    uint32_t base[I3_LEVELS], off[I3_LEVELS];
    uint32_t pal[256];
} gpu_state_t;

/* A triangle: i740_tri_t up to its draw state. */
#    define GPU_TRI_SIZE offsetof(i740_tri_t, minx)

typedef struct {
    uint32_t first, count;
} gpu_row_t;

_Static_assert(sizeof(gpu_state_t) == (33 + 2 * I3_LEVELS + 256) * 4, "gpu_state_t layout");
_Static_assert(offsetof(i740_tri_t, minx) == (3 * 14 + 8 + 1) * 4, "i740_tri_t layout");
_Static_assert(sizeof(i740_tri_t) == (3 * 14 + 8 + 1 + 4) * 4, "i740_tri_t size");

/* A batch in flight: the surfaces it draws into, to copy back. */
typedef struct {
    i740_vk_slot_t *vk;
    int               pending;
    uint64_t          seq;
    uint32_t          dlo[I3_SURFS], dhi[I3_SURFS]; /* [lo, hi) */
    int               ndown;
} gpu_slot_t;

typedef struct i740_gpu_t {
    i740_vk_t  vk;
    gpu_slot_t   slot[I740_VK_SLOTS];
    int          next;
    uint64_t     seq;
    uint32_t     arena; /* a slot's part of the arena */
    uint32_t     row_count[GPU_ROWS], row_first[GPU_ROWS];
    VkBufferCopy up[GPU_UPS];
    int          nup;
    uint64_t     batches, tris, spans, rows, pix, up_bytes, down_bytes, tex_bytes, us_up, us_down, us_wait;
    uint64_t     ts_ns[3]; /* on the GPU: uploads, kernel, download */
} i740_gpu_t;

static struct i740_gpu_t *
gpu_init(i740_eng_t *e)
{
    i740_gpu_t            *g = (i740_gpu_t *) calloc(1, sizeof(i740_gpu_t));
    const i740_vk_desc_t d = {
        .tag       = "i740 GPU",
        .app_name  = "Beige Intel 740",
        .vram_size = e->vram_size,
        .tex_arena = GPU_ARENA,
        .rec_size  = { sizeof(gpu_state_t) * I3_STATES, GPU_TRI_SIZE * I3_TRIS, sizeof(i740_span_t) * I3_SPANS,
                       sizeof(gpu_row_t) * GPU_ROWS },
        .spv       = (const uint32_t *) i740_gpu_spv,
        .spv_size  = sizeof(i740_gpu_spv),
        .queries   = 4,
        .push_size = 12,
        .vram      = NULL
    };

    if (!g || !i740_vk_open(&g->vk, &d)) {
        free(g);
        return NULL;
    }
    for (int i = 0; i < g->vk.nslots; i++)
        g->slot[i].vk = &g->vk.slot[i];
    g->arena = (GPU_ARENA / g->vk.nslots) & ~0xfffu;
    if (g->arena < I3_CAP) {
        pclog("i740 GPU: %d batches in flight leave too little texture room, 3D stays on the CPU\n", g->vk.nslots);
        i740_vk_close(&g->vk);
        free(g);
        return NULL;
    }
    pclog("i740 GPU: 3D on the host GPU, %d batches in flight%s\n", g->vk.nslots, e->verify ? ", every batch verified" : "");
    return g;
}

static void
gpu_busy(i740_eng_t *e, uint32_t *lo, uint32_t *hi)
{
    const i740_gpu_t *g = e->gpu;

    for (int s = 0; s < g->vk.nslots; s++) {
        const gpu_slot_t *sl = &g->slot[s];

        for (int i = 0; sl->pending && (i < sl->ndown); i++) {
            if (sl->dlo[i] < *lo)
                *lo = sl->dlo[i];
            if (sl->dhi[i] > *hi)
                *hi = sl->dhi[i];
        }
    }
}

/* Wait for one batch in flight and copy its surfaces back. */
static void
gpu_complete(i740_eng_t *e, gpu_slot_t *sl)
{
    i740_gpu_t    *g     = e->gpu;
    const uint8_t *stage = (const uint8_t *) g->vk.b[I740_VK_B_VSTAGE].map;
    uint64_t       t0    = i740_vk_now_us(), t1;

    g->vk.vkWaitForFences(g->vk.dev, 1, &sl->vk->fence, VK_TRUE, UINT64_MAX);
    t1 = i740_vk_now_us();
    g->us_wait += t1 - t0;
    if (sl->vk->qpool) {
        uint64_t ts[4];

        if (g->vk.vkGetQueryPoolResults(g->vk.dev, sl->vk->qpool, 0, 4, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT)
            == VK_SUCCESS) {
            for (int i = 0; i < 3; i++)
                g->ts_ns[i] += (uint64_t) ((double) (ts[i + 1] - ts[i]) * g->vk.ts_period);
        }
    }
    for (int i = 0; i < sl->ndown; i++) {
        memcpy(e->vram + sl->dlo[i], stage + sl->dlo[i], sl->dhi[i] - sl->dlo[i]);
        for (uint32_t a = sl->dlo[i] & ~0xfffu; a < sl->dhi[i]; a += 0x1000)
            e->mark(e->priv, a);
        g->down_bytes += sl->dhi[i] - sl->dlo[i];
    }
    g->us_down += i740_vk_now_us() - t1;
    sl->pending = 0;
}

/* Complete, oldest first, the batches in flight up to one drawing into
   [lo, hi) (all of them for 0, ~0). */
static void
gpu_wait(i740_eng_t *e, uint32_t lo, uint32_t hi)
{
    i740_gpu_t *g    = e->gpu;
    uint64_t    upto = 0;

    for (int s = 0; s < g->vk.nslots; s++) {
        const gpu_slot_t *sl = &g->slot[s];

        if (!sl->pending || (sl->seq <= upto))
            continue;
        for (int i = 0; i < sl->ndown; i++) {
            if ((lo < sl->dhi[i]) && (hi > sl->dlo[i])) {
                upto = sl->seq;
                break;
            }
        }
    }
    while (upto) {
        gpu_slot_t *old = NULL;

        for (int s = 0; s < g->vk.nslots; s++) {
            if (g->slot[s].pending && (g->slot[s].seq <= upto) && (!old || (g->slot[s].seq < old->seq)))
                old = &g->slot[s];
        }
        if (!old)
            break;
        gpu_complete(e, old);
    }
}

/* Upload [lo, hi), less what a batch in flight draws into. */
static void
gpu_upload(i740_eng_t *e, uint32_t lo, uint32_t hi)
{
    i740_gpu_t *g = e->gpu;

    if (lo >= hi)
        return;
    for (int s = 0; s < g->vk.nslots; s++) {
        const gpu_slot_t *sl = &g->slot[s];

        for (int i = 0; sl->pending && (i < sl->ndown); i++) {
            if ((sl->dlo[i] >= hi) || (sl->dhi[i] <= lo))
                continue;
            gpu_upload(e, lo, (hi < sl->dlo[i]) ? hi : sl->dlo[i]);
            gpu_upload(e, (lo > sl->dhi[i]) ? lo : sl->dhi[i], hi);
            return;
        }
    }
    if (g->nup >= GPU_UPS)
        return; /* cannot happen: at most I3_SURFS x (1 + every slot's) pieces */
    memcpy((uint8_t *) g->vk.b[I740_VK_B_VSTAGE].map + lo, e->vram + lo, hi - lo);
    g->up[g->nup].srcOffset = g->up[g->nup].dstOffset = lo;
    g->up[g->nup].size                                = hi - lo;
    g->nup++;
    g->up_bytes += hi - lo;
}

static void
gpu_pack(gpu_state_t *o, const i740_ds_t *ds, uint32_t arena)
{
    const i740_dec_t *d = &ds->d;

    o->dst       = d->dst;
    o->dpitch    = d->dpitch;
    o->zbase     = d->zbase;
    o->zpitch    = d->zpitch;
    o->zen       = d->zen;
    o->zwr       = d->zwr;
    o->zfunc     = d->zfunc;
    o->tex       = d->tex;
    o->gour      = d->gour;
    o->blend     = d->blend;
    o->atest     = d->atest;
    o->afunc     = d->afunc;
    o->aref      = d->aref;
    o->fog       = d->fog;
    o->spec      = d->spec;
    o->mblend    = d->mblend;
    o->sfac      = d->sfac;
    o->dfac      = d->dfac;
    o->fog_color = d->fog_color;
    o->ckey      = d->ckey;
    o->ck        = d->ck;
    o->lw        = d->lw;
    o->lh        = d->lh;
    o->tw        = d->tw;
    o->th        = d->th;
    o->maxl      = d->maxl;
    o->fmin      = d->fmin;
    o->fmag      = d->fmag;
    o->mu        = d->mu;
    o->mv        = d->mv;
    o->fmt       = d->fmt;
    o->tcol      = i740_tile_col;
    o->lod_bias  = d->lod_bias;
    for (int l = 0; l < I3_LEVELS; l++) {
        o->base[l] = ds->s.tex[3 + l];
        o->off[l]  = arena + ds->off[l];
    }
    for (int k = 0; k < 256; k++)
        o->pal[k] = ds->s.pal[k];
}

/* Submit the batch: 1, or 0 to leave it to the CPU (memory untouched). */
static int
gpu_submit(i740_eng_t *e)
{
    i740_gpu_t     *g  = e->gpu;
    gpu_slot_t     *sl = &g->slot[g->next];
    gpu_state_t    *gs;
    i740_span_t    *gsp;
    gpu_row_t      *gr;
    uint8_t        *gt;
    VkCommandBuffer cb;
    VkBufferCopy    down[I3_SURFS];
    uint32_t        nrows = 0, at = 0, arena;
    int             xmax  = 0, chunks;
    uint32_t        pc[3];
    uint64_t        t0;

    if (!e->nspans) {
        e->why = FB_ROWS;
        return 0;
    }
    /* this slot's last batch (and any older one) first */
    if (sl->pending)
        gpu_wait(e, 0, 0xffffffff);
    arena = (uint32_t) (sl - g->slot) * g->arena;
    gs    = (gpu_state_t *) sl->vk->rech[I740_VK_R_STATES].map;
    gsp   = (i740_span_t *) sl->vk->rech[I740_VK_R_SPANS].map;
    gr    = (gpu_row_t *) sl->vk->rech[I740_VK_R_ROWS].map;
    gt    = (uint8_t *) sl->vk->rech[I740_VK_R_TRIS].map;
    cb    = sl->vk->cb;

    for (int i = 0; i < e->nds; i++)
        gpu_pack(&gs[i], &e->ds[i], arena);
    for (int i = 0; i < e->ntris; i++)
        memcpy(gt + i * GPU_TRI_SIZE, &e->tris[i], GPU_TRI_SIZE);

    /* the spans grouped by row, each row in submission order */
    memset(g->row_count, 0, sizeof(g->row_count));
    for (int i = 0; i < e->nspans; i++)
        g->row_count[e->spans[i].y & (GPU_ROWS - 1)]++;
    for (int y = 0; y < GPU_ROWS; y++) {
        g->row_first[y] = at;
        if (g->row_count[y]) {
            gr[nrows].first = at;
            gr[nrows].count = g->row_count[y];
            nrows++;
        }
        at += g->row_count[y];
    }
    for (int i = 0; i < e->nspans; i++) {
        const i740_span_t *sp = &e->spans[i];

        gsp[g->row_first[sp->y & (GPU_ROWS - 1)]++] = *sp;
        if (sp->x1 > xmax)
            xmax = sp->x1;
    }
    chunks = (xmax + 64) / 64;
    if (!nrows) {
        e->why = FB_ROWS;
        return 0;
    }

    /* surfaces in and out, textures in */
    t0     = i740_vk_now_us();
    g->nup = 0;
    for (int i = 0; i < e->nsurf; i++) {
        uint32_t lo, hi;

        surf_range(&e->surf[i], &lo, &hi);
        gpu_upload(e, lo, hi);
        down[i].srcOffset = down[i].dstOffset = lo;
        down[i].size                          = hi - lo;
    }
    if (e->ncap)
        memcpy((uint8_t *) g->vk.b[I740_VK_B_TSTAGE].map + arena, e->cap, e->ncap);
    g->tex_bytes += e->ncap;
    g->us_up += i740_vk_now_us() - t0;

    {
        VkCommandBufferBeginInfo bi    = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si    = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             tc    = { arena, arena, e->ncap };
        VkBufferCopy             rc[4] = {
            { 0, 0, sizeof(gpu_state_t) * e->nds },
            { 0, 0, GPU_TRI_SIZE * e->ntris },
            { 0, 0, sizeof(i740_span_t) * e->nspans },
            { 0, 0, sizeof(gpu_row_t) * nrows }
        };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        if (sl->vk->qpool) {
            g->vk.vkCmdResetQueryPool(cb, sl->vk->qpool, 0, 4);
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, sl->vk->qpool, 0);
        }
        /* after the batches before it: their kernels and copies */
        i740_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT
                              | VK_ACCESS_SHADER_WRITE_BIT);
        if (g->nup)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[I740_VK_B_VSTAGE].buf, g->vk.b[I740_VK_B_VRAM].buf, g->nup, g->up);
        if (tc.size)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[I740_VK_B_TSTAGE].buf, g->vk.b[I740_VK_B_TEX].buf, 1, &tc);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                g->vk.vkCmdCopyBuffer(cb, sl->vk->rech[i].buf, sl->vk->rec[i].buf, 1, &rc[i]);
        i740_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        if (sl->vk->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, sl->vk->qpool, 1);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->vk->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = nrows;
        pc[1] = e->vram_size - 2;
        pc[2] = 0;
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, nrows, chunks, 1);
        i740_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        if (sl->vk->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, sl->vk->qpool, 2);
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[I740_VK_B_VRAM].buf, g->vk.b[I740_VK_B_VSTAGE].buf, e->nsurf, down);
        if (sl->vk->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, sl->vk->qpool, 3);
        i740_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->vk->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->vk->fence) != VK_SUCCESS) {
            i740_vk_fallback(&g->vk, I740_VK_FB_SUBMIT);
            e->why = FB_SUBMIT;
            return 0;
        }
    }

    sl->pending = 1;
    sl->seq     = ++g->seq;
    sl->ndown   = e->nsurf;
    for (int i = 0; i < e->nsurf; i++) {
        sl->dlo[i] = (uint32_t) down[i].srcOffset;
        sl->dhi[i] = (uint32_t) (down[i].srcOffset + down[i].size);
    }
    g->next = (g->next + 1) % g->vk.nslots;
    g->batches++;
    g->tris += e->ntris;
    g->spans += e->nspans;
    g->rows += nrows;
    g->pix += e->npix;
    return 1;
}

/* The GPU's result compared with the serial CPU's, which is kept. */
static int
gpu_verify(i740_eng_t *e)
{
    size_t   len = 0, at = 0, bad = 0, first = 0, firsti = 0;
    uint8_t *snap, *gpu;

    /* everything before it in memory first */
    gpu_wait(e, 0, 0xffffffff);
    for (int i = 0; i < e->nsurf; i++) {
        uint32_t lo, hi;

        surf_range(&e->surf[i], &lo, &hi);
        len += hi - lo;
    }
    snap = (uint8_t *) malloc(len);
    gpu  = (uint8_t *) malloc(len);
    if (!snap || !gpu) {
        free(snap);
        free(gpu);
        return gpu_submit(e);
    }
    for (int i = 0; i < e->nsurf; i++) {
        uint32_t lo, hi;

        surf_range(&e->surf[i], &lo, &hi);
        memcpy(snap + at, e->vram + lo, hi - lo);
        at += hi - lo;
    }
    if (!gpu_submit(e)) {
        free(snap);
        free(gpu);
        return 0;
    }
    gpu_wait(e, 0, 0xffffffff);
    at = 0;
    for (int i = 0; i < e->nsurf; i++) {
        uint32_t lo, hi;

        surf_range(&e->surf[i], &lo, &hi);
        memcpy(gpu + at, e->vram + lo, hi - lo);
        memcpy(e->vram + lo, snap + at, hi - lo);
        at += hi - lo;
    }
    batch_shade_cpu(e);
    at = 0;
    for (int i = 0; i < e->nsurf; i++) {
        uint32_t lo, hi;

        surf_range(&e->surf[i], &lo, &hi);
        for (uint32_t k = 0; k < (hi - lo); k++, at++) {
            if (e->vram[lo + k] != gpu[at]) {
                if (!bad) {
                    first  = lo + k;
                    firsti = at;
                }
                bad++;
            }
        }
    }
    e->v_flushes++;
    if (bad) {
        e->v_bad++;
        pclog("i740 3D verify (GPU): batch %u: %u of %u bytes differ (first at %06X: GPU %02X, CPU %02X), %d triangles, %d spans\n",
              e->v_flushes, (unsigned) bad, (unsigned) len, (unsigned) first, gpu[firsti], e->vram[first], e->ntris, e->nspans);
    } else if (!(e->v_flushes % 500))
        pclog("i740 3D verify (GPU): %u batches compared, %u differed\n", e->v_flushes, e->v_bad);
    free(snap);
    free(gpu);
    return 1;
}

static int
gpu_shade(i740_eng_t *e)
{
    return e->verify ? gpu_verify(e) : gpu_submit(e);
}

static void
gpu_stats(i740_eng_t *e)
{
    const i740_gpu_t *g = e->gpu;

    i740_vk_log("i740 GPU: %llu batches, %llu triangles, %llu pixels on the GPU; %llu KB up (%llu us), %llu KB textures, %llu KB down "
               "(%llu us), waiting %llu us\n",
               (unsigned long long) g->batches, (unsigned long long) g->tris, (unsigned long long) g->pix,
               (unsigned long long) (g->up_bytes >> 10), (unsigned long long) g->us_up, (unsigned long long) (g->tex_bytes >> 10),
               (unsigned long long) (g->down_bytes >> 10), (unsigned long long) g->us_down, (unsigned long long) g->us_wait);
    i740_vk_log("i740 GPU: on the GPU: uploads %llu us, kernel %llu us, download %llu us; %llu spans in %llu rows\n",
               (unsigned long long) (g->ts_ns[0] / 1000), (unsigned long long) (g->ts_ns[1] / 1000),
               (unsigned long long) (g->ts_ns[2] / 1000), (unsigned long long) g->spans, (unsigned long long) g->rows);
}

static void
gpu_close(i740_eng_t *e)
{
    i740_gpu_t *g = e->gpu;

    gpu_wait(e, 0, 0xffffffff);
    i740_vk_fallbacks(&g->vk, 1);
    i740_vk_close(&g->vk);
    free(g);
    e->gpu = NULL;
}

#endif
