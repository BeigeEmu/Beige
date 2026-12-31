/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Number Nine Imagine 128 Series 3/4 -- the 3D engine: TRIAN_3D
 *          and LINE_3D with full setup, and its GPU lane.
 *
 *          Moved out of vid_n9_i128.c unchanged in its arithmetic (the
 *          owner's rule: software 3D keeps its exact per-pixel rounding),
 *          but for the state a pixel reads, now taken once per command
 *          (n9_3d_init) instead of from the registers at each pixel: the
 *          same values, as nothing writes a register while a command runs.
 *          A triangle is set up (n9_tri_setup) and then shaded row by row
 *          (n9_tri_row), at once or, with the GPU lane, at a flush.
 *
 * Authors: Claude (Anthropic) for the Beige project.
 *
 *          Copyright 2026 The Beige authors.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/vid_n9_i128_3d.h>

#ifndef MIN
#    define MIN(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef MAX
#    define MAX(a, b) (((a) > (b)) ? (a) : (b))
#endif

/* ------------------------------------------------------------------------ */
/* Frame buffer access, as vid_n9_i128.c's.                                  */
/* ------------------------------------------------------------------------ */
static inline void
n9_vram_dirty(n9_3d_ctx_t *n9, uint32_t addr)
{
    if (n9->core)
        n9->mark(n9->core, addr & n9->vram_mask);
    else if (n9->changedvram)
        n9->changedvram[(addr & n9->vram_mask) >> 12] = n9->framecount;
}

static inline uint32_t
n9_px_read(n9_3d_ctx_t *n9, uint32_t addr, int bpp)
{
    uint8_t *v = n9->vram;
    uint32_t m = n9->vram_mask;

    switch (bpp) {
        case 1:
            return v[addr & m];
        case 2:
            return v[addr & m] | (v[(addr + 1) & m] << 8);
        default:
            return v[addr & m] | (v[(addr + 1) & m] << 8) | (v[(addr + 2) & m] << 16) | ((uint32_t) v[(addr + 3) & m] << 24);
    }
}

static inline void
n9_px_write(n9_3d_ctx_t *n9, uint32_t addr, uint32_t val, int bpp)
{
    uint8_t *v = n9->vram;
    uint32_t m = n9->vram_mask;

    v[addr & m] = val;
    if (bpp >= 2)
        v[(addr + 1) & m] = val >> 8;
    if (bpp == 4) {
        v[(addr + 2) & m] = val >> 16;
        v[(addr + 3) & m] = val >> 24;
    }
    n9_vram_dirty(n9, addr);
    n9_vram_dirty(n9, addr + bpp - 1);
}

static inline int
n9_de_bpp(n9_3d_ctx_t *n9)
{
    switch ((n9->dregs[DE_BUF_CTRL >> 2] >> 24) & 3) {
        default:
            return 1;
        case 1:
        case 3:
            return 2;
        case 2:
            return 4;
    }
}

static inline uint32_t
n9_rop(int rop, uint32_t s, uint32_t d)
{
    uint32_t r = 0;

    if (rop & 8)
        r |= s & d;
    if (rop & 4)
        r |= s & ~d;
    if (rop & 2)
        r |= ~s & d;
    if (rop & 1)
        r |= ~s & ~d;
    return r;
}


/* ------------------------------------------------------------------------ */
/* 3D engine: TRIAN_3D and LINE_3D with full setup.                         */
#define DE_GLBLENDC  0x1e0

typedef struct n9_vtx_t {
    float x, y, z, w, u, v;
    float c[4]; /* a r g b, 0-255 */
    float s[4]; /* f r g b (specular, fog factor in [0]) */
} n9_vtx_t;

static inline float
n9_f(uint32_t v)
{
    float f;

    memcpy(&f, &v, 4);
    return f;
}

static inline uint32_t
n9_dreg(n9_3d_ctx_t *n9, uint32_t off)
{
    return n9->dregs[off >> 2];
}

static void
n9_3d_vtx(n9_3d_ctx_t *n9, int cp, n9_vtx_t *v)
{
    uint32_t c = n9_dreg(n9, DE_CP0 + (cp + 4) * 4);
    uint32_t s = n9_dreg(n9, DE_CP0 + (cp + 5) * 4);

    v->x = n9_f(n9_dreg(n9, DE_CP0 + cp * 4));
    v->y = n9_f(n9_dreg(n9, DE_CP0 + (cp + 1) * 4));
    v->z = n9_f(n9_dreg(n9, DE_CP0 + (cp + 2) * 4));
    v->w = n9_f(n9_dreg(n9, DE_CP0 + (cp + 3) * 4));
    v->u = n9_f(n9_dreg(n9, DE_CP0 + (cp + 6) * 4));
    v->v = n9_f(n9_dreg(n9, DE_CP0 + (cp + 7) * 4));
    for (int i = 0; i < 4; i++) {
        v->c[i] = (float) ((c >> (24 - i * 8)) & 0xff);
        v->s[i] = (float) ((s >> (24 - i * 8)) & 0xff);
    }
}

static uint32_t n9_expand_calc(int fmt, uint32_t t);

/* 16-bit formats through tables (1555, 565, 4444, 8332), built once. */
static uint32_t *n9_expand_lut[5];

/* Expands a texel of the given TSIZE format (or a palette entry of a
   palettized one's) to ARGB 8888. */
static inline uint32_t
n9_expand(int fmt, uint32_t t)
{
    if ((fmt == 3) || (fmt > 4))
        return t;
    if (!n9_expand_lut[fmt]) {
        uint32_t *l = malloc(65536 * sizeof(uint32_t));

        if (!l)
            return n9_expand_calc(fmt, t);
        for (uint32_t i = 0; i < 65536; i++)
            l[i] = n9_expand_calc(fmt, i);
        n9_expand_lut[fmt] = l;
    }
    return n9_expand_lut[fmt][t & 0xffff];
}

static uint32_t
n9_expand_calc(int fmt, uint32_t t)
{
    uint32_t a = 0xff, r, g, b;

    switch (fmt) {
        case 0: /* 1555 */
            a = (t & 0x8000) ? 0xff : 0;
            r = (t >> 10) & 0x1f;
            g = (t >> 5) & 0x1f;
            b = t & 0x1f;
            r = (r << 3) | (r >> 2);
            g = (g << 3) | (g >> 2);
            b = (b << 3) | (b >> 2);
            break;
        case 1: /* 0565 */
            r = (t >> 11) & 0x1f;
            g = (t >> 5) & 0x3f;
            b = t & 0x1f;
            r = (r << 3) | (r >> 2);
            g = (g << 2) | (g >> 4);
            b = (b << 3) | (b >> 2);
            break;
        case 2: /* 4444 */
            a = ((t >> 12) & 0xf) * 0x11;
            r = ((t >> 8) & 0xf) * 0x11;
            g = ((t >> 4) & 0xf) * 0x11;
            b = (t & 0xf) * 0x11;
            break;
        case 4: /* 8332 */
            a = (t >> 8) & 0xff;
            r = ((t >> 5) & 7) * 0x24 + (((t >> 5) & 7) >> 1);
            g = ((t >> 2) & 7) * 0x24 + (((t >> 2) & 7) >> 1);
            b = (t & 3) * 0x55;
            break;
        default: /* 8888 */
            return t;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/* Bits per texel and the format of the texel or of its palette entry
   (0 1555, 1 565, 2 4444, 3 8888, 4 8332); pal: palettized. */
static int
n9_tex_format(int tsize, int *bits, int *pfmt, int *pal)
{
    *pal = 1;
    switch (tsize) {
        case 0x00: case 0x01: case 0x02: case 0x03: *bits = 1; *pfmt = tsize; return 1;
        case 0x18: *bits = 1; *pfmt = 4; return 1;
        case 0x04: case 0x05: case 0x06: case 0x07: *bits = 2; *pfmt = tsize - 4; return 1;
        case 0x19: *bits = 2; *pfmt = 4; return 1;
        case 0x08: case 0x09: case 0x0a: case 0x0b: *bits = 4; *pfmt = tsize - 8; return 1;
        case 0x0e: *bits = 4; *pfmt = 4; return 1;
        case 0x1a: *bits = 8; *pfmt = 0; return 1;
        case 0x0f: *bits = 8; *pfmt = 1; return 1;
        case 0x1c: *bits = 8; *pfmt = 2; return 1;
        case 0x1d: case 0x3e: case 0x3f: *bits = 8; *pfmt = 3; return 1;
        case 0x1e: *bits = 8; *pfmt = 4; return 1;
        default: break;
    }
    *pal = 0;
    switch (tsize) {
        case 0x0c: *bits = 8; *pfmt = 0x0c; return 1;  /* 1232 */
        case 0x0d: *bits = 8; *pfmt = 0x0d; return 1;  /* 0332 / index */
        case 0x10: *bits = 16; *pfmt = 2; return 1;
        case 0x11: *bits = 16; *pfmt = 0; return 1;
        case 0x12: *bits = 16; *pfmt = 1; return 1;
        case 0x13: *bits = 16; *pfmt = 4; return 1;
        case 0x14: *bits = 32; *pfmt = 3; return 1;
        case 0x20: case 0x21: *bits = (tsize & 1) ? 8 : 4; *pfmt = 0x20; return 1; /* alpha */
        case 0x24: case 0x25: *bits = (tsize & 1) ? 8 : 4; *pfmt = 0x24; return 1; /* luminance */
        case 0x28: *bits = 8; *pfmt = 0x28; return 1;
        case 0x29: *bits = 8; *pfmt = 0x29; return 1;
        case 0x2a: *bits = 16; *pfmt = 0x2a; return 1;
        case 0x2c: case 0x2d: *bits = (tsize & 1) ? 8 : 4; *pfmt = 0x2c; return 1; /* intensity */
        case 0x30: *bits = 8; *pfmt = 0x30; return 1;
        default: break;
    }
    return 0;
}

typedef struct n9_tex_t {
    int      on;
    int      bits;
    int      fmt;
    int      pal;
    int      tsize;
    int      lods;
    int      lw2; /* log2 of LOD0 width/height */
    int      lh2;
    uint32_t org[10];
    uint32_t pitch[10];
    uint32_t palette[256];
    uint32_t border;
    int      clamp_u;
    int      clamp_v;
    int      border_sel;
    int      near_mag;
    int      near_min;
    int      mirror_u; /* 1 every other copy, 2 (Series 3) every copy */
    int      mirror_v;
    int      key_on;
    int      key_out;
    uint32_t key_lo;
    uint32_t key_hi;
} n9_tex_t;

static uint32_t n9_texel(n9_3d_ctx_t *n9, n9_tex_t *t, int lod, int u, int v, int *keyed);

/* BEIGE_N9_TEXDUMP=<dir>: each new texture's LOD0 as <dir>/n9tex_NNN_<org>_<fmt>.ppm and its
   alpha as .pgm, decoded as the 3D engine reads it. */
static void
n9_tex_dump(n9_3d_ctx_t *n9, n9_tex_t *t, uint32_t tc)
{
    static int  n;
    const char *dir = getenv("BEIGE_N9_TEXDUMP");
    char        fn[1024];
    int         w = 1 << t->lw2, h = 1 << t->lh2;
    FILE       *f, *fa;

    if (!dir || (n >= 400))
        return;
    snprintf(fn, sizeof(fn), "%s/n9tex_%03i_%06X_%02X_%08X.ppm", dir, n, t->org[0], t->tsize, tc);
    f = fopen(fn, "wb");
    fn[strlen(fn) - 3] = 'p';
    fn[strlen(fn) - 2] = 'g';
    fa = fopen(fn, "wb");
    n++;
    if (f && fa) {
        fprintf(f, "P6\n%i %i\n255\n", w, h);
        fprintf(fa, "P5\n%i %i\n255\n", w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint32_t c = n9_texel(n9, t, 0, x, y, NULL);

                fputc((c >> 16) & 0xff, f);
                fputc((c >> 8) & 0xff, f);
                fputc(c & 0xff, f);
                fputc(c >> 24, fa);
            }
    }
    if (f)
        fclose(f);
    if (fa)
        fclose(fa);
}

static void
n9_3d_tex_setup(n9_3d_ctx_t *n9, n9_tex_t *t)
{
    uint32_t tc  = n9_dreg(n9, DE_TEXCNTRL);
    uint32_t c3d = n9_dreg(n9, DE_3DCNTRL);
    uint32_t tptch;
    int      maxlod;
    int      dump = 0;

    t->on = tc & 1;
    if (!t->on)
        return;
    t->tsize = (tc >> 24) & 0x3f;
    if (!n9_tex_format(t->tsize, &t->bits, &t->fmt, &t->pal)) {
        n9_log("N9: 3D texture format %02X not known\n", t->tsize);
        t->bits = 16;
        t->fmt  = 1;
        t->pal  = 0;
    }
    t->lw2 = (tc >> 16) & 0x0f;
    t->lh2 = (tc >> 20) & 0x0f;
    if (t->lw2 > 9)
        t->lw2 = 9;
    if (t->lh2 > 9)
        t->lh2 = 9;
    maxlod  = (n9->type == N9_T2R4) ? 10 : 5;
    t->lods = (tc & 2) ? (((tc >> 12) & 0x0f) + 1) : 1;
    if (t->lods > maxlod)
        t->lods = maxlod;
    if (n9->type == N9_T2R4) {
        t->clamp_u    = !!(tc & 0x100);
        t->clamp_v    = !!(tc & 0x200);
        t->border_sel = !!(tc & 0x80);
        t->near_mag   = !!(tc & 0x04);
        t->near_min   = !!(tc & 0x10);
    } else {
        /* Series 3: one nearest bit (4), number of mipmaps 15:13, format
           28:24, no clamp. Bit 11 turns every copy of the texture round from
           left to right, bit 10 does nothing (as measured on a card for
           86Box PR 10505; the bits were meant as mirroring in x and y). */
        t->near_mag = t->near_min = !!(tc & 0x10);
        t->mirror_u = (tc & 0x800) ? 2 : 0;
        t->tsize    = (tc >> 24) & 0x1f;
        n9_tex_format(t->tsize, &t->bits, &t->fmt, &t->pal);
        t->lods     = (tc & 2) ? (((tc >> 13) & 7) + 1) : 1;
        if (t->lods > maxlod)
            t->lods = maxlod;
    }
    /* Texture pitch: TPTCH (38h) on the Series 4; the Series 3 has no TPTCH
       (38h reserved) and REV3DD32.DLL loads the pitch into SPTCH (40h) beside
       LOD0_ORG, each LOD's origin into 104h + 4n. There every level has
       that pitch: the driver lays a mipmap chain out in two dimensions, LOD1
       right of LOD0, LOD2 under LOD1 and so on (128x128 at 16 bpp: pitch 180h,
       LOD1 at +100h, LOD2 at +6000h). On the Series 4 each level has half the
       previous pitch (16-byte aligned). Zero: rows packed. */
    tptch = n9_dreg(n9, (n9->type == N9_T2R4) ? DE_TPTCH : DE_SPTCH) & 0xffff;
    for (int i = 0; i < t->lods; i++) {
        uint32_t p = tptch;
        int      w = t->lw2 - i;

        if (!p)
            p = ((((w < 0) ? 1 : (1 << w)) * t->bits) >> 3);
        else if (n9->type == N9_T2R4)
            p >>= i;
        p = (p + 15) & ~15;
        t->org[i]   = n9_dreg(n9, ((n9->type == N9_T2R4) ? DE_LOD0_T2R4 : DE_LOD0_T2R) + i * 4) & 0x1fffff0;
        t->pitch[i] = (p < 16) ? 16 : p;
    }
    if (tptch)
        t->pitch[0] = tptch;
    if (n9_do_log) {
        /* Each texture set-up once (by control word and origin). */
        static uint32_t seen[512][2];
        static int      nseen;
        int             found = 0;

        for (int i = 0; i < nseen; i++)
            if ((seen[i][0] == tc) && (seen[i][1] == t->org[0]))
                found = 1;
        if (!found && (nseen < 512)) {
            seen[nseen][0]   = tc;
            seen[nseen++][1] = t->org[0];
            n9_log("N9: texture tc %08X fmt %02X %ibpp %ix%i lods %i tptch %04X org %06X %06X %06X pitch %i %i\n", tc,
                   t->tsize, t->bits, 1 << t->lw2, 1 << t->lh2, t->lods, tptch, t->org[0], t->org[1],
                   t->org[2], t->pitch[0], t->pitch[1]);
            dump = 1;
        }
    }
    t->border     = n9_dreg(n9, DE_TBORD);
    t->key_on     = !!(c3d & 0x8000);
    t->key_out    = !!(c3d & 0x4000);
    if (n9->type != N9_T2R4) {
        /* Series 3: 15:14 01 inclusive, 10 exclusive (the Series 4: 15 enable,
           14 exclusive). */
        t->key_on  = (((c3d >> 14) & 3) == 1) || (((c3d >> 14) & 3) == 2);
        t->key_out = ((c3d >> 14) & 3) == 2;
    }
    t->key_lo     = n9_dreg(n9, DE_KEY3D_LO) & 0xffffff;
    t->key_hi     = n9_dreg(n9, DE_KEY3D_HI) & 0xffffff;
    if (t->pal) {
        uint32_t po  = n9_dreg(n9, DE_TPAL_ORG) & 0x1fffff0;
        int      n   = 1 << t->bits;
        int      esz = (t->fmt == 3) ? 4 : 2;

        n9_3d_touch(n9, po, (uint32_t) (n * esz), 0); /* a batch drawing there first */
        for (int i = 0; i < n; i++)
            t->palette[i] = n9_expand(t->fmt, n9_px_read(n9, po + i * esz, esz));
    }
    if (dump) {
        n9_3d_flush(n9, 1);
        n9_tex_dump(n9, t, tc);
    }
}

/* One texel, ARGB 8888; *keyed set when it falls in the 3D key range. */
static uint32_t
n9_texel(n9_3d_ctx_t *n9, n9_tex_t *t, int lod, int u, int v, int *keyed)
{
    int      w = 1 << ((t->lw2 > lod) ? (t->lw2 - lod) : 0);
    int      h = 1 << ((t->lh2 > lod) ? (t->lh2 - lod) : 0);
    uint32_t addr;
    uint32_t raw;
    uint32_t c;

    if ((t->mirror_u == 2) || (t->mirror_u && (u & w)))
        u = ~u;
    if (t->mirror_v && (v & h))
        v = ~v;
    if ((u < 0) || (u >= w)) {
        if (t->clamp_u) {
            if (t->border_sel)
                return t->border;
            u = (u < 0) ? 0 : (w - 1);
        } else
            u &= w - 1;
    }
    if ((v < 0) || (v >= h)) {
        if (t->clamp_v) {
            if (t->border_sel)
                return t->border;
            v = (v < 0) ? 0 : (h - 1);
        } else
            v &= h - 1;
    }

    addr = t->org[lod] + (uint32_t) v * t->pitch[lod];
    if (t->bits < 8) {
        uint8_t b = n9->vram[(addr + ((u * t->bits) >> 3)) & n9->vram_mask];

        raw = (b >> ((u * t->bits) & 7)) & ((1 << t->bits) - 1);
    } else
        raw = n9_px_read(n9, addr + u * (t->bits >> 3), t->bits >> 3);

    if (t->pal)
        c = t->palette[raw & 0xff];
    else {
        switch (t->fmt) {
            case 0x0c: /* 1232 */
                c = (((raw & 0x80) ? 0xff : 0) << 24) | ((((raw >> 5) & 3) * 0x55) << 16) |
                    ((((raw >> 2) & 7) * 0x24) << 8) | ((raw & 3) * 0x55);
                break;
            case 0x0d: /* 0332 */
                c = 0xff000000 | ((((raw >> 5) & 7) * 0x24) << 16) | ((((raw >> 2) & 7) * 0x24) << 8) | ((raw & 3) * 0x55);
                break;
            case 0x20: /* alpha */
                c = ((t->bits == 4) ? raw * 0x11 : raw) << 24 | 0xffffff;
                break;
            case 0x24: { /* luminance */
                uint32_t l = (t->bits == 4) ? raw * 0x11 : raw;

                c = 0xff000000 | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x28: { /* L4A4 */
                uint32_t l = (raw & 0xf) * 0x11;

                c = (((raw >> 4) * 0x11) << 24) | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x29: { /* L6A2 */
                uint32_t l = ((raw & 0x3f) << 2) | ((raw & 0x3f) >> 4);

                c = (((raw >> 6) * 0x55) << 24) | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x2a: { /* L8A8 */
                uint32_t l = raw & 0xff;

                c = ((raw >> 8) << 24) | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x2c: { /* intensity */
                uint32_t l = (t->bits == 4) ? raw * 0x11 : raw;

                c = (l << 24) | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x30: /* RGBA2 */
                c = ((((raw >> 6) & 3) * 0x55) << 24) | ((((raw >> 4) & 3) * 0x55) << 16) |
                    ((((raw >> 2) & 3) * 0x55) << 8) | ((raw & 3) * 0x55);
                break;
            default:
                c = n9_expand(t->fmt, raw);
                break;
        }
    }

    if (t->key_on && keyed) {
        int in = ((((c >> 16) & 0xff) >= ((t->key_lo >> 16) & 0xff)) && (((c >> 16) & 0xff) <= ((t->key_hi >> 16) & 0xff)) &&
                  (((c >> 8) & 0xff) >= ((t->key_lo >> 8) & 0xff)) && (((c >> 8) & 0xff) <= ((t->key_hi >> 8) & 0xff)) &&
                  ((c & 0xff) >= (t->key_lo & 0xff)) && ((c & 0xff) <= (t->key_hi & 0xff)));

        if (t->key_out ? !in : in)
            *keyed = 1;
    }
    return c;
}

static inline uint32_t
n9_lerp_argb(uint32_t a, uint32_t b, int f) /* f 0-256 */
{
    uint32_t r = 0;

    for (int s = 0; s < 32; s += 8) {
        int ca = (a >> s) & 0xff;
        int cb = (b >> s) & 0xff;

        r |= (uint32_t) ((ca + (((cb - ca) * f) >> 8)) & 0xff) << s;
    }
    return r;
}

/* Samples at texel coordinates (u, v) of LOD lod (texel centres at .5 when
   RSC says so). */
static uint32_t
n9_tex_sample(n9_3d_ctx_t *n9, n9_tex_t *t, int lod, float u, float v, int nearest, int rsc, int *keyed)
{
    float scale = 1.0f / (float) (1 << lod);
    int   iu;
    int   iv;

    u *= scale;
    v *= scale;
    if (nearest) {
        iu = (int) floorf(u + (rsc ? 0.0f : 0.5f));
        iv = (int) floorf(v + (rsc ? 0.0f : 0.5f));
        return n9_texel(n9, t, lod, iu, iv, keyed);
    } else {
        float    fu = u - (rsc ? 0.5f : 0.0f);
        float    fv = v - (rsc ? 0.5f : 0.0f);
        int      x0 = (int) floorf(fu);
        int      y0 = (int) floorf(fv);
        int      ffu = (int) ((fu - (float) x0) * 256.0f);
        int      ffv = (int) ((fv - (float) y0) * 256.0f);
        int      k   = 0;
        uint32_t t00;
        uint32_t t10;
        uint32_t t01;
        uint32_t t11;

        /* 3D keying acts on the nearest texel, before filtering. */
        if (t->key_on && keyed) {
            n9_texel(n9, t, lod, x0 + (ffu >= 128), y0 + (ffv >= 128), &k);
            if (k)
                *keyed = 1;
        }
        if ((t->bits == 16) && !t->pal && (t->fmt <= 4) && (t->mirror_u != 2) && (x0 >= 0) && (y0 >= 0) &&
            ((x0 + 1) < (1 << ((t->lw2 > lod) ? (t->lw2 - lod) : 0))) &&
            ((y0 + 1) < (1 << ((t->lh2 > lod) ? (t->lh2 - lod) : 0)))) {
            /* The 2x2 block inside the map, 16-bit texels: what n9_texel()
               would read (no wrap, clamp or mirror applies there). */
            uint32_t a0 = t->org[lod] + (uint32_t) y0 * t->pitch[lod] + (uint32_t) x0 * 2;
            uint32_t a1 = a0 + t->pitch[lod];

            t00 = n9_expand(t->fmt, n9_px_read(n9, a0, 2));
            t10 = n9_expand(t->fmt, n9_px_read(n9, a0 + 2, 2));
            t01 = n9_expand(t->fmt, n9_px_read(n9, a1, 2));
            t11 = n9_expand(t->fmt, n9_px_read(n9, a1 + 2, 2));
        } else {
            t00 = n9_texel(n9, t, lod, x0, y0, NULL);
            t10 = n9_texel(n9, t, lod, x0 + 1, y0, NULL);
            t01 = n9_texel(n9, t, lod, x0, y0 + 1, NULL);
            t11 = n9_texel(n9, t, lod, x0 + 1, y0 + 1, NULL);
        }
        return n9_lerp_argb(n9_lerp_argb(t00, t10, ffu), n9_lerp_argb(t01, t11, ffu), ffv);
    }
}

static inline int
n9_cmp(int op, uint32_t a, uint32_t b)
{
    switch (op & 7) {
        case 0: return 0;
        case 1: return 1;
        case 2: return a < b;
        case 3: return a <= b;
        case 4: return a == b;
        case 5: return a >= b;
        case 6: return a > b;
        default: return a != b;
    }
}

static inline uint32_t
n9_pack(uint32_t argb, int dsize)
{
    switch (dsize) {
        case 0: /* 332 */
            return ((argb >> 16) & 0xe0) | ((argb >> 11) & 0x1c) | ((argb >> 6) & 3);
        case 1: /* 1555 */
            return ((argb >> 16) & 0x8000) | ((argb >> 9) & 0x7c00) | ((argb >> 6) & 0x3e0) | ((argb >> 3) & 0x1f);
        case 3: /* 565 */
            return ((argb >> 8) & 0xf800) | ((argb >> 5) & 0x7e0) | ((argb >> 3) & 0x1f);
        default:
            return argb;
    }
}

/* 3D_CNTRL DOP (bit 16): an 8x8 ordered dither before a 332/1555/565 store
   (inferred: the matrix is the usual Bayer one). The value
   added is the threshold scaled to each channel's dropped bits. */
static const uint8_t n9_bayer8[8][8] = {
    { 0, 32, 8, 40, 2, 34, 10, 42 }, { 48, 16, 56, 24, 50, 18, 58, 26 },
    { 12, 44, 4, 36, 14, 46, 6, 38 }, { 60, 28, 52, 20, 62, 30, 54, 22 },
    { 3, 35, 11, 43, 1, 33, 9, 41 }, { 51, 19, 59, 27, 49, 17, 57, 25 },
    { 15, 47, 7, 39, 13, 45, 5, 37 }, { 63, 31, 55, 23, 61, 29, 53, 21 }
};

static inline uint32_t
n9_dither(uint32_t argb, int dsize, int x, int y, int m)
{
    static const uint8_t drop[4][3] = { { 3, 3, 2 }, { 3, 3, 3 }, { 0, 0, 0 }, { 3, 2, 3 } };
    int t = n9_bayer8[y & m][x & m]; /* the 2x2/4x4 Bayer matrices are its corner, scaled */
    uint32_t o = argb & 0xff000000;

    if (dsize == 2)
        return argb;
    for (int i = 0; i < 3; i++) {
        int sh = 16 - i * 8;
        int v  = (int) ((argb >> sh) & 0xff);
        int d  = drop[dsize][i];

        v += t >> (6 - d);
        if (v > 255)
            v = 255;
        o |= (uint32_t) v << sh;
    }
    return o;
}

static inline uint32_t
n9_unpack(uint32_t p, int dsize)
{
    switch (dsize) {
        case 0:
            return 0xff000000 | ((((p >> 5) & 7) * 0x24) << 16) | ((((p >> 2) & 7) * 0x24) << 8) | ((p & 3) * 0x55);
        case 1:
            return n9_expand(0, p);
        case 3:
            return n9_expand(1, p);
        default:
            return p;
    }
}

static inline int
n9_blend_factor(int f, int src, int chan, uint32_t s, uint32_t d, int as, int ad)
{
    /* chan: 24 a, 16 r, 8 g, 0 b. Factors 0-255. */
    int sc = (s >> chan) & 0xff;
    int dc = (d >> chan) & 0xff;

    switch (f & 7) {
        case 0: return 0;
        case 1: return 255;
        case 2: return src ? dc : sc;
        case 3: return 255 - (src ? dc : sc);
        case 4: return as;
        case 5: return 255 - as;
        case 6: return ad;
        default: return 255 - ad;
    }
}

/* A pixel of BUF_CTRL's DSIZE to and from ARGB 8888, for the 2D engine */
uint32_t
n9_3d_unpack(uint32_t p, int dsize)
{
    return n9_unpack(p, dsize);
}

uint32_t
n9_3d_pack(uint32_t argb, int dsize)
{
    return n9_pack(argb, dsize);
}

uint32_t
n9_3d_blend(uint32_t ac, uint32_t alpha, uint32_t src, uint32_t dst)
{
    int      as = (ac & 0x100) ? (int) (alpha & 0xf8) : (int) (src >> 24);
    int      ad = (ac & 0x200) ? (int) ((alpha >> 8) & 0xf8) : (int) (dst >> 24);
    uint32_t o  = 0;

    for (int ch = 0; ch < 32; ch += 8) {
        int sf = n9_blend_factor(ac & 0x0f, 1, ch, src, dst, as, ad);
        int df = n9_blend_factor((ac >> 4) & 0x0f, 0, ch, src, dst, as, ad);
        int v  = (((src >> ch) & 0xff) * sf + ((dst >> ch) & 0xff) * df) / 255;

        if (v > 255)
            v = 255;
        o |= (uint32_t) v << ch;
    }
    return o;
}

/* ------------------------------------------------------------------------ */
/* Beige: "Authentic rendering" (n9_3d_ctx_t.authentic, Series 3 only, an    */
/* option): how the Revolution 3D filters, dithers and blends as measured on */
/* a card for 86Box PR 10505. What is fixed point on the card is integer     */
/* here, so the GPU lane's kernel gives the same bytes.                      */
/* ------------------------------------------------------------------------ */

/* The bits of n9_expand()'s texel that are there: the card only shifts short
   components up. 1555's alpha bit is a half, 565 has none. */
static uint32_t
n9_auth_texmask(int fmt)
{
    switch (fmt) {
        case 0:
            return 0x80f8f8f8;
        case 1:
            return 0x00f8fcf8;
        case 2:
            return 0xf0f0f0f0;
        case 4:
            return 0xffe0e0c0;
        case 0x0c:
            return 0x80c0e0c0;
        case 0x0d:
            return 0x00e0e0c0;
        default:
            return 0xffffffff;
    }
}

/* A blend factor in 1/32; 31 counts as one. other: the other colour's
   component, not widened at 16 bpp, so that white is 31 or 63 of 255. */
static inline uint32_t
n9_auth_factor(uint32_t f, uint32_t other, uint32_t as, uint32_t ad)
{
    uint32_t v;

    switch ((f >> 1) & 3) {
        case 0:
            v = 0;
            break;
        case 1:
            v = other;
            break;
        case 2:
            v = as;
            break;
        default:
            v = ad;
            break;
    }
    if (f & 1)
        v ^= 0xff;
    v >>= 3;
    return v + (v == 31);
}

/* dsize 1-3. Alpha is the pixel's top bit at 16 bpp, at 565 too, where it is
   red's. */
static uint32_t
n9_auth_blend(uint32_t ac, uint32_t alpha, uint32_t src, uint32_t dst, int dsize)
{
    static const uint8_t lost[4][4] = { { 6, 5, 5, 0 }, { 3, 3, 3, 0 }, { 0, 0, 0, 0 }, { 3, 2, 3, 0 } }; /* b g r a */
    uint32_t as  = src >> 24;
    uint32_t ad  = dst >> 24;
    uint32_t out = (dsize == 2) ? 0 : (src & 0xff000000);

    if (dsize == 3) {
        as = (src & 0x00800000) ? 0xff : 0;
        ad = (dst & 0x00800000) ? 0xff : 0;
    } else if (dsize == 1)
        as = (as & 0x80) ? 0xff : 0;
    if (ac & 0x100)
        as = alpha & 0xff;
    if (ac & 0x200)
        ad = (alpha >> 8) & 0xff;
    for (int i = 0; i < ((dsize == 2) ? 4 : 3); i++) {
        int      n = lost[dsize][i];
        uint32_t s = ((src >> (i * 8)) & 0xff) >> n;
        uint32_t d = ((dst >> (i * 8)) & 0xff) >> n;
        uint32_t v = (((s * n9_auth_factor(ac, d, as, ad)) >> 4) + ((d * n9_auth_factor(ac >> 4, s, as, ad)) >> 4)) >> 1;

        if (v > (0xffu >> n))
            v = 0xffu >> n;
        out |= v << (n + i * 8);
    }
    return out;
}

/* The blender for a pixel of format dsize, by the context's option */
uint32_t
n9_3d_blend_px(const n9_3d_ctx_t *c, uint32_t ac, uint32_t alpha, uint32_t src, uint32_t dst, int dsize)
{
    if (c->authentic && dsize)
        return n9_auth_blend(ac, alpha, src, dst, dsize);
    return n9_3d_blend(ac, alpha, src, dst);
}

typedef struct n9_plane_t {
    float a, b, c; /* value = a * x + b * y + c */
} n9_plane_t;

static void
n9_plane(n9_plane_t *p, const n9_vtx_t *v0, const n9_vtx_t *v1, const n9_vtx_t *v2, float f0, float f1, float f2, float area)
{
    float dx1 = v1->x - v0->x, dy1 = v1->y - v0->y;
    float dx2 = v2->x - v0->x, dy2 = v2->y - v0->y;
    float d1 = f1 - f0, d2 = f2 - f0;

    p->a = (d1 * dy2 - d2 * dy1) / area;
    p->b = (d2 * dx1 - d1 * dx2) / area;
    p->c = f0 - p->a * v0->x - p->b * v0->y;
}

static inline float
n9_pl(const n9_plane_t *p, float x, float y)
{
    return p->a * x + p->b * y + p->c;
}

typedef struct n9_3d_t {
    n9_3d_ctx_t *n9;
    n9_tex_t tex;
    uint32_t c3d;
    uint32_t tc;
    uint32_t ac;
    int      dsize;
    int      bpp;
    int      zbytes;
    float    zscale;
    int      persp;
    int      uvs;
    uint32_t fore;
    uint32_t back;
    int      ssize; /* source colour format, as DSIZE */
    uint32_t fog;
    uint32_t alpha;
    int      rop;
    int      solid;
    int      dmask; /* ordered dither: 0 off, 1 2x2, 3 4x4, 7 8x8 */
    int      afog;  /* Series 3: alpha fogged too, after the alpha test */
    int      fade;  /* Series 3: the second pass of a trilinear triangle */
    int      z32;   /* Series 3: 32-bit Z, from CP25 on */
    int64_t  z64;   /* its value at the pixel, 32.12 */
    int      pat;   /* area pattern size (8, 32) or 0 */
    int      stpl;  /* stipple: the pattern is 1 bpp, a screen door */
    int      trnsp; /* stipple 0 bits leave the destination */
    /* the registers a pixel reads, taken with the rest */
    uint32_t mask;
    uint32_t sorg;
    uint32_t dorg;
    uint32_t dptch;
    uint32_t zorg;
    uint32_t zptch;
    uint32_t yon;
    uint32_t hith;
    uint32_t glbc;
    int      clp; /* CMD_CLP 1:0 */
    int      tlx, tly, brx, bry;
    int      auth;  /* authentic rendering */
    uint32_t amask; /* its bits of a texel */
} n9_3d_t;

/* Beige: vertices' colours to 0-255: FORE's without Gouraud shading (the
   pixel's colour), else from the source format's units. */
static void
n9_3d_colours(const n9_3d_t *s, n9_vtx_t *v, int n)
{
    for (int i = 0; i < n; i++) {
        if (!(s->c3d & 0x1000000)) {
            for (int k = 0; k < 4; k++)
                v[i].c[k] = (float) ((s->fore >> (24 - k * 8)) & 0xff);
        } else if (s->ssize & 1) {
            v[i].c[1] *= 255.0f / 31.0f;
            v[i].c[2] *= (s->ssize == 3) ? (255.0f / 63.0f) : (255.0f / 31.0f);
            v[i].c[3] *= 255.0f / 31.0f;
        }
    }
}

static void
n9_3d_init(n9_3d_ctx_t *n9, n9_3d_t *s)
{
    s->n9    = n9;
    s->c3d   = n9_dreg(n9, DE_3DCNTRL);
    s->dmask = (s->c3d & 0x10000) ? 7 : 0;
    s->afog  = 0;
    if (n9->type != N9_T2R4) {
        /* Series 3 3D_CTRL where it differs:
           17:16 DOP, dither 0 off / 1 2x2 / 2 4x4 / 3 8x8 (the Series 4 has DOP
           16 and ABS, alpha blend select, at 17 -- REV3DD32 sets 30000h with
           D3D's dithering, which as ABS inverted every alpha-tested texel);
           21 reserved (SSC on the Series 4), 26 AMSK, alpha kept from the fog
           (RSC on the Series 4); without it the alpha that is stored and
           blended with is fogged at every depth, but the alpha test takes it as
           it was before (measured on a card for 86Box PR 10559); 15:14 3D
           keying, taken in n9_3d_tex_setup(). */
        static const int dm[4] = { 0, 1, 3, 7 };

        s->dmask = dm[(s->c3d >> 16) & 3];
        s->afog  = !(s->c3d & 0x4000000);
        s->c3d &= ~(0x30000 | 0x200000 | 0x4000000);
        if (s->dmask)
            s->c3d |= 0x10000;
    }
    s->tc    = n9_dreg(n9, DE_TEXCNTRL);
    s->ac    = n9_dreg(n9, DE_ACNTRL);
    s->dsize = (n9_dreg(n9, DE_BUF_CTRL) >> 24) & 3;
    s->bpp   = n9_de_bpp(n9);
    s->zbytes = (s->bpp == 4) ? 4 : 2;
    s->fade  = (n9->type == N9_T2R) && (s->tc & 0x08);
    /* Series 3 at 32 bpp: Z has 32 bits, stepped by the driver's own
       numbers, unless 3D_CTRL bit 2 (ZLO) makes it 24. */
    s->z32   = (n9->type == N9_T2R) && (s->bpp == 4) && ((s->c3d & 5) == 1);
    s->z64   = 0;
    s->zscale = (s->c3d & 0x40000000) ? ((s->zbytes == 4) ? 16777215.0f : 65535.0f) : 1.0f;
    s->persp = !!(s->tc & 0x40);
    s->uvs   = !!(s->tc & 0x80000000);
    s->fore  = n9_dreg(n9, DE_FORE);
    s->back  = n9_dreg(n9, DE_BACK);
    /* Beige: BUF_CTRL SSIZE (27:26) is the source colour format of the 3D
       operations on the Series 3 (reserved on the Series 4,
       always 8888). Windows 2000's OpenGL driver sets 565: FORE is then a 565
       pixel and the vertex colours run to 31, 63, 31; Direct3D sets 8888. */
    s->ssize = (n9->type == N9_T2R4) ? 2 : ((n9_dreg(n9, DE_BUF_CTRL) >> 26) & 3);
    if (s->ssize & 1) {
        s->fore = n9_unpack(s->fore, s->ssize);
        s->back = n9_unpack(s->back, s->ssize);
    }
    s->fog   = n9_dreg(n9, DE_FOG_COL);
    s->alpha = n9_dreg(n9, DE_ALPHA);
    s->rop   = n9_dreg(n9, DE_CMD_ROP) & 0x0f;
    s->solid = n9_dreg(n9, DE_CMD_STY) & 1;
    /* Area pattern and stipple in TRIAN_3D/LINE_3D: CMD PATRN APAT picks an 8x8 or 32x32 pattern at SORG,
       locked to the screen as for BITBLT; with STYLE STPL it is a 1 bpp
       stipple whose 0 bits leave the destination (TRNSP) or draw BACK, else
       a colour tile that takes the place of the shaded colour. The pattern's
       layout is the 2D engine's (n9_bitblt); no driver was seen using it in
       3D, so this is untried by software. */
    {
        int apat = n9_dreg(n9, DE_CMD_PAT) & 3;
        int sty  = n9_dreg(n9, DE_CMD_STY);

        s->pat   = apat ? ((apat == 1) ? 8 : 32) : 0;
        s->stpl  = s->pat && (sty & 0x0c);
        s->trnsp = !!(sty & 0x02);
        if (s->solid)
            s->pat = s->stpl = 0;
    }
    s->mask  = n9_dreg(n9, DE_MASK);
    s->sorg  = n9_dreg(n9, DE_SORG);
    s->dorg  = n9_dreg(n9, DE_DORG);
    s->dptch = n9_dreg(n9, DE_DPTCH) & 0xffff;
    s->zorg  = n9_dreg(n9, DE_ZORG) & 0x1fffff0;
    s->zptch = n9_dreg(n9, DE_ZPTCH) & 0xffff;
    s->yon   = n9_dreg(n9, DE_YON);
    s->hith  = n9_dreg(n9, DE_HITH);
    s->glbc  = n9_dreg(n9, DE_GLBLENDC);
    s->clp   = n9_dreg(n9, DE_CMD_CLP) & 3;
    s->tlx   = (int16_t) (n9_dreg(n9, DE_CLPTL) >> 16);
    s->tly   = (int16_t) (n9_dreg(n9, DE_CLPTL) & 0xffff);
    s->brx   = (int16_t) (n9_dreg(n9, DE_CLPBR) >> 16);
    s->bry   = (int16_t) (n9_dreg(n9, DE_CLPBR) & 0xffff);
    memset(&s->tex, 0, sizeof(s->tex));
    n9_3d_tex_setup(n9, &s->tex);
    s->auth  = n9->authentic && (n9->type == N9_T2R);
    s->amask = n9_auth_texmask(s->tex.fmt);
}

/* As vid_n9_i128.c's n9_clipped(), on the command's registers. */
static inline int
n9_3d_clipped(const n9_3d_t *s, int x, int y)
{
    int in;

    if (s->clp < 2)
        return 0;
    in = (x >= s->tlx) && (x <= s->brx) && (y >= s->tly) && (y <= s->bry);
    return (s->clp == 2) ? !in : in;
}

/* The Z and plane tests for Z zi, and the Z write; 0: hidden. */
static int
n9_3d_ztest_i(n9_3d_t *s, int x, int y, uint32_t zi)
{
    n9_3d_ctx_t *n9    = s->n9;
    uint32_t     c3d   = s->c3d;
    uint32_t     zaddr = s->zorg + (uint32_t) y * s->zptch + (uint32_t) x * s->zbytes;
    uint32_t     zmax  = (s->zbytes == 4) ? (s->z32 ? 0xffffffff : 0xffffff) : 0xffff;
    uint32_t     zold;

    if (s->z32) {
        int64_t z64 = s->z64 >> 12;

        zi = (z64 < 0) ? 0 : ((z64 > 0xffffffffLL) ? 0xffffffff : (uint32_t) z64);
    }
    zold = n9_px_read(n9, zaddr, s->zbytes) & zmax;
    if (!n9_cmp((c3d >> 5) & 7, zi, zold))
        return 0;
    if (((c3d >> 8) & 7) && !n9_cmp((c3d >> 8) & 7, zi, s->yon & zmax))
        return 0;
    if (((c3d >> 11) & 7) && !n9_cmp((c3d >> 11) & 7, zi, s->hith & zmax))
        return 0;
    if (!(c3d & 2))
        n9_px_write(n9, zaddr, (n9_px_read(n9, zaddr, s->zbytes) & ~zmax) | zi, s->zbytes);
    return 1;
}

static int
n9_3d_ztest(n9_3d_t *s, int x, int y, float z)
{
    float    zf   = z * s->zscale;
    uint32_t zmax = (s->zbytes == 4) ? (s->z32 ? 0xffffffff : 0xffffff) : 0xffff;

    if (!(s->c3d & 1))
        return 1;
    if (zf < 0.0f)
        zf = 0.0f;
    return n9_3d_ztest_i(s, x, y, (zf >= (float) zmax) ? zmax : (uint32_t) zf);
}

/* Shades, tests and writes one pixel. col/spec ARGB/FRGB as floats 0-255;
   tex: texel already fetched (ARGB), or -1 (none); w_mlf: mipmap linear
   weight 0-256 for composite mode. */
static void
n9_3d_pixel(n9_3d_t *s, int x, int y, float z, const float *col, const float *spec, int have_tex, uint32_t texel, int comp_w)
{
    n9_3d_ctx_t *n9 = s->n9;
    uint32_t c3d = s->c3d;
    int      a, r, g, b;
    uint32_t addr;
    uint32_t dst;
    uint32_t res;
    uint32_t mask = s->mask;
    uint32_t pm   = (s->bpp == 1) ? 0xff : ((s->bpp == 2) ? 0xffff : 0xffffffff);
    int      test; /* the alpha test's */

    if (n9_3d_clipped(s, x, y)) {
        n9->clipped = 1;
        return;
    }
    if ((x < 0) || (y < 0))
        return;

    if (s->pat) {
        uint32_t org = s->sorg;
        int      px  = x & (s->pat - 1);
        int      py  = y & (s->pat - 1);

        if (s->stpl) {
            int bit = (n9->vram[(org + (uint32_t) py * (s->pat >> 3) + (px >> 3)) & n9->vram_mask] >> (px & 7)) & 1;

            if (!bit) {
                if (s->trnsp)
                    return;
                /* Opaque stipple: BACK takes the place of the colour. */
                col      = NULL;
                have_tex = 0;
            }
        } else {
            uint32_t t = n9_px_read(n9, org + (uint32_t) (py * s->pat + px) * s->bpp, s->bpp);

            texel    = n9_unpack(t, s->dsize) | ((s->bpp == 4) ? 0 : 0xff000000);
            have_tex = 0;
            col      = NULL;
            a        = (texel >> 24) & 0xff;
            r        = (texel >> 16) & 0xff;
            g        = (texel >> 8) & 0xff;
            b        = texel & 0xff;
            goto shaded;
        }
    }

    /* Non-texel colour. */
    if (!col) {
        a = (s->back >> 24) & 0xff;
        r = (s->back >> 16) & 0xff;
        g = (s->back >> 8) & 0xff;
        b = s->back & 0xff;
    } else if (s->solid) {
        a = (s->fore >> 24) & 0xff;
        r = (s->fore >> 16) & 0xff;
        g = (s->fore >> 8) & 0xff;
        b = s->fore & 0xff;
    } else {
        a = (int) (col[0] + 0.5f);
        r = (int) (col[1] + 0.5f);
        g = (int) (col[2] + 0.5f);
        b = (int) (col[3] + 0.5f);
    }

    if (have_tex) {
        int ta = (texel >> 24) & 0xff;
        int tr = (texel >> 16) & 0xff;
        int tg = (texel >> 8) & 0xff;
        int tb = texel & 0xff;

        if (!(c3d & 0x80000)) { /* RSL 0: texture RGB */
            if (s->ac & 0x4000000) { /* decal alpha */
                r = (tr * ta + r * (255 - ta)) / 255;
                g = (tg * ta + g * (255 - ta)) / 255;
                b = (tb * ta + b * (255 - ta)) / 255;
            } else if (c3d & 0x40000) { /* texture blend (GL_BLEND) */
                uint32_t bc = s->glbc;

                r = (r * (255 - tr) + (int) ((bc >> 16) & 0xff) * tr) / 255;
                g = (g * (255 - tg) + (int) ((bc >> 8) & 0xff) * tg) / 255;
                b = (b * (255 - tb) + (int) (bc & 0xff) * tb) / 255;
            } else if (s->tc & 0x20) { /* RGB modulation */
                r = r * tr / 255;
                g = g * tg / 255;
                b = b * tb / 255;
            } else {
                r = tr;
                g = tg;
                b = tb;
            }
        }
        if (!(s->ac & 0x1000000)) { /* ASL 0: texture alpha */
            if (c3d & 0x20000) /* alpha blend select */
                a = (a * (255 - ta) + (int) (s->glbc >> 24) * ta) / 255;
            else if (s->ac & 0x2000000) /* alpha modulation */
                a = a * ta / 255;
            else
                a = ta;
        }
    }

shaded:
    if (c3d & 0x2000000) { /* specular */
        r += (int) spec[1];
        g += (int) spec[2];
        b += (int) spec[3];
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
    }

    test = (a < 0) ? 0 : ((a > 255) ? 255 : a);
    if (c3d & 0x8000000) {
        /* Fog, or with mipmap linear the texture composite weight. */
        int f;

        if ((s->tc & 0x08) && !s->fade)
            f = comp_w * 255 / 256;
        else
            f = (int) (spec[0] + 0.5f);
        if (f < 0) f = 0;
        if (f > 255) f = 255;
        r = (r * f + (int) ((s->fog >> 16) & 0xff) * (255 - f)) / 255;
        g = (g * f + (int) ((s->fog >> 8) & 0xff) * (255 - f)) / 255;
        b = (b * f + (int) (s->fog & 0xff) * (255 - f)) / 255;
        if (s->afog)
            a = (a * f + (int) (s->fog >> 24) * (255 - f)) / 255;
    }

    if (a < 0) a = 0;
    if (a > 255) a = 255;

    /* Alpha test. */
    if ((s->ac & 0x80000) && !n9_cmp((s->ac >> 16) & 7, test, (s->alpha >> 16) & 0xff))
        return;

    addr = s->dorg + (uint32_t) y * s->dptch + (uint32_t) x * s->bpp;

    if (!n9_3d_ztest(s, x, y, z))
        return;

    dst = n9_px_read(n9, addr, s->bpp);
    res = ((uint32_t) a << 24) | ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) b;

    /* Blending. */
    if (s->fade) {
        /* The Series 3's second trilinear pass: half of it and half of what
           the first pass left, whatever the distance, in place of the
           blending (measured on a card for 86Box PR 10505). */
        uint32_t d = n9_unpack(dst, s->dsize);

        res = (res & d) + (((res ^ d) & 0xfefefefe) >> 1);
    } else if (s->ac & 0x400)
        res = n9_3d_blend(s->ac, s->alpha, res, n9_unpack(dst, s->dsize));

    if ((c3d & 0x20000000) && have_tex && (s->bpp == 1))
        res = texel & 0xff; /* 8-bit index mode: the index straight to the DAC */
    else {
        if (c3d & 0x10000)
            res = n9_dither(res, s->dsize, x, y, s->dmask);
        res = n9_pack(res, s->dsize);
    }

    res = n9_rop(s->rop, res, dst);
    res = (dst & ~mask) | (res & mask);
    n9_px_write(n9, addr, res & pm, s->bpp);
}

static int
n9_3d_lod(n9_3d_t *s, float dudx, float dvdx, float dudy, float dvdy, int *frac)
{
    float ru = dudx * dudx + dvdx * dvdx;
    float rv = dudy * dudy + dvdy * dvdy;
    float rho = (ru > rv) ? ru : rv;
    float l;
    int   li;

    *frac = 0;
    if (!(rho > 1.0f)) /* NaN too */
        return 0;
    l = 0.5f * log2f(rho);
    if (!(l < (float) (s->tex.lods - 1))) { /* also infinite: (int) inf is INT_MIN */
        *frac = 0;
        return s->tex.lods - 1;
    }
    li = (int) l;
    *frac = (int) ((l - (float) li) * 256.0f);
    if (li >= s->tex.lods - 1) {
        *frac = 0;
        return s->tex.lods - 1;
    }
    return li;
}

/* Authentic rendering: the values a triangle carries, in the card's fixed point:
   W with 16 bits after the point (the low 24 count), W times U and V with 15,
   the colours with 12 (all modulo 2^32), and Z with 28, or 36 at 32 bpp. */
enum { AV_W, AV_U, AV_V, AV_A, AV_R, AV_G, AV_B, AV_F, AV_SR, AV_SG, AV_SB, NAV, AV_Z = NAV, NAVZ };
#define AV_CFRAC 12
#define AV_CONE  (1 << AV_CFRAC)
#define AV_FULL  (255 * AV_CONE + 255 * (AV_CONE >> 8))

typedef struct n9_atri_t {
    int      on;
    int      narrow; /* the colours are still in steps of the source format */
    int      right;  /* the longest edge is on the right, where each row starts then */
    int      steep;  /* a line that goes down more than sideways: 1 to the right, -1 to the left */
    uint32_t d[NAV]; /* the steps to the right */
    int64_t  dd[NAVZ];
    /* down the longest edge: a line, and n pixels to the right */
    int64_t  n, ex;
    int64_t  ev[NAVZ], step[NAVZ];
    /* on the first lines of both parts: x of the longest edge, and of the upper and the lower short one */
    double   x0, x1, x2, slope, slope1, slope2;
    int      top, mid, bottom; /* the parts' first lines, and the one after the last */
    int      end;              /* nothing is drawn from this line on */
    int      lost;
    double   pre;
    /* rectangle mode: value = a * x + b * y + c, in units of 1 / one */
    double   a[NAVZ], b[NAVZ], c[NAVZ], one[NAVZ];
} n9_atri_t;

/* What a span starts with (four of its GPU records) */
typedef struct n9_aspan_t {
    uint32_t v[NAV];
    int32_t  x0; /* the pixel the card starts the row at, before clipping */
    uint32_t z[2];
    uint32_t pad[2];
} n9_aspan_t;

static inline int64_t
n9_auth_fix(double v)
{
    return (v < 4.0e18) ? ((v > -4.0e18) ? (int64_t) v : -4000000000000000000LL) : 4000000000000000000LL;
}

static inline double
n9_auth_trunc(double v, double one)
{
    return trunc(v * one) / one;
}

/* Vertex colours count in the steps of the source format; alpha and fog have
   eight bits. k: AV_A on */
static inline int
n9_auth_shift(int ssize, int k)
{
    if (!(ssize & 1) || (k == AV_A) || (k == AV_F))
        return 0;
    return ((ssize == 3) && ((k == AV_G) || (k == AV_SG))) ? 2 : 3;
}

/* The card's setup engine works in single precision with operators of its own
   (measured for 86Box PR 10559; Number Nine's later design, published as GPLGPU,
   still has them): products are rounded half up, while a sum drops the bits that
   the smaller term loses. */
static float
n9_auth_fmul(float fa, float fb)
{
    uint32_t a, b, e;
    uint64_t m;

    memcpy(&a, &fa, 4);
    memcpy(&b, &fb, 4);
    if (!(a & 0x7f800000) || !(b & 0x7f800000))
        return 0.0f;
    m = (uint64_t) ((a & 0x7fffff) | 0x800000) * ((b & 0x7fffff) | 0x800000);
    e = ((a >> 23) & 0xff) + ((b >> 23) & 0xff);
    if (m >> 47) {
        m >>= 1;
        e++;
    }
    m = (m + 0x400000) >> 23;
    if (m >> 24) {
        m >>= 1;
        e++;
    }
    if (e <= 127)
        return 0.0f;
    e = (e > (127 + 254)) ? 254 : (e - 127);
    a = ((a ^ b) & 0x80000000) | (e << 23) | (uint32_t) (m & 0x7fffff);
    memcpy(&fa, &a, 4);
    return fa;
}

static float
n9_auth_fadd(float fa, float fb)
{
    uint32_t a, b;
    int      ea, eb;
    int32_t  ma, mb;

    if (fabsf(fa) < fabsf(fb)) {
        const float f = fa;

        fa = fb;
        fb = f;
    }
    memcpy(&a, &fa, 4);
    memcpy(&b, &fb, 4);
    ea = (a >> 23) & 0xff;
    eb = (b >> 23) & 0xff;
    if (!eb || ((ea - eb) > 23))
        return fa;
    ma = (a & 0x7fffff) | 0x800000;
    mb = ((b & 0x7fffff) | 0x800000) >> (ea - eb);
    ma += ((a ^ b) & 0x80000000) ? -mb : mb;
    if (!ma)
        return 0.0f;
    if (ma >> 24)
        ma &= ~1; /* one bit too many */
    fa = (float) ma;
    memcpy(&b, &fa, 4);
    ea += (int) (b >> 23) - 150;
    if (ea <= 0)
        return 0.0f;
    a = (a & 0x80000000) | ((uint32_t) ((ea > 254) ? 254 : ea) << 23) | (b & 0x7fffff);
    memcpy(&fa, &a, 4);
    return fa;
}

/* (a * b - c * d) * rec, rec one over the area */
static float
n9_auth_gradient(float a, float b, float c, float d, float rec, int colour)
{
    const float  det = n9_auth_fadd(n9_auth_fmul(a, b), -n9_auth_fmul(c, d));
    const double p   = (double) det * rec;
    float        f   = n9_auth_fmul(det, rec);

    if (colour && (fabs((double) f) > fabs(p))) { /* not rounded up */
        uint32_t i;

        memcpy(&i, &f, 4);
        i--;
        memcpy(&f, &i, 4);
    }
    return f;
}

/* From a corner down to the first line below it. Above the screen it is a line
   too much, unless the corner lies exactly on a line. */
static double
n9_auth_prestep(double y)
{
    const double part = y - floor(y);

    return (part == 0.0) ? 0.0 : ((1.0 - part) + ((y < 0.0) ? 1.0 : 0.0));
}

/* A whole number of lines above the screen, or minus zero: the distance to the
   first line is a zero that the engine does not take for one. */
static inline int
n9_auth_minus_line(float y)
{
    return signbit(y) && (y == floorf(y));
}

/* The edge from a to b: its slope, and x on the first line, both with 16 bits
   after the point. After such a false zero an edge with a slope under a half
   begins at 0, and one under a quarter (2) somewhere far away. */
static double
n9_auth_edge(const n9_vtx_t *a, const n9_vtx_t *b, double pre, double *slope, int *lost)
{
    const float dx = n9_auth_fadd(b->x, -a->x);
    const float dy = n9_auth_fadd(b->y, -a->y);
    const float m  = (dy > 0.0f) ? n9_auth_fmul(dx, (float) (1.0 / (double) dy)) : 0.0f;

    *slope = n9_auth_trunc(m, 65536.0);
    *lost  = 0;
    if (n9_auth_minus_line(a->y) && (m != 0.0f) && (fabsf(m) < 0.5f)) {
        *lost = (fabsf(m) < 0.25f) ? 2 : 1;
        return (*lost == 2) ? ((m > 0.0f) ? 32767.0 : -32768.0) : 0.0;
    }
    return n9_auth_trunc(n9_auth_fadd(n9_auth_fmul(m, (float) pre), a->x), 65536.0);
}

/* Of corners at the same height the later comes first, but at minus zero. */
static inline int
n9_auth_above(const n9_vtx_t *a, const n9_vtx_t *b)
{
    if (a->y != b->y)
        return a->y < b->y;
    if (!signbit(a->y) != !signbit(b->y))
        return !!signbit(a->y);
    return signbit(a->y) ? (a < b) : (a > b);
}

/* The card goes down the longest edge and from there along each line, in fixed
   point: the edges of the triangle v, o its corners from the top. 0: nothing to
   draw. */
static int
n9_auth_edges(n9_atri_t *t, const n9_vtx_t *v, const n9_vtx_t **o)
{
    double f0, f1, y0, y1, y2;
    int    late, neg, early, lost1, lost2;

    memset(t, 0, sizeof(*t));
    for (int i = 0; i < 3; i++) {
        o[i] = &v[i];
        if (!(fabsf(v[i].x) <= 32767.0f) || !(fabsf(v[i].y) <= 32767.0f)) /* NaN too */
            return 0;
    }
    for (int i = 0; i < 3; i++) {
        const int k = (i == 1);

        if (n9_auth_above(o[k + 1], o[k])) {
            const n9_vtx_t *c = o[k];

            o[k]     = o[k + 1];
            o[k + 1] = c;
        }
    }
    y0 = o[0]->y;
    y1 = o[1]->y;
    y2 = o[2]->y;
    if (!(y2 > y0))
        return 0;
    late = (y0 < 0.0) && (y0 == floor(y0));
    neg  = (y0 < 0.0) && !late;
    /* Above the screen, but between two lines: a corner that is further from its
       next line than the first one is takes effect a line early. */
    f0        = ceil(y0) - y0;
    f1        = ceil(y1) - y1;
    early     = neg && (f1 > f0);
    t->pre    = n9_auth_prestep(y0);
    t->top    = (int) ceil(y0) + late;
    t->mid    = (int) ceil(y1) + late - early;
    t->bottom = (int) ceil(y2) + late - (neg && ((ceil(y2) - y2) > f0));
    t->x0     = n9_auth_edge(o[0], o[2], t->pre, &t->slope, &t->lost);
    t->x1     = n9_auth_edge(o[0], o[1], t->pre, &t->slope1, &lost1);
    t->x2     = n9_auth_edge(o[1], o[2], n9_auth_prestep(y1) - ((early && (y1 < 0.0)) ? 1.0 : 0.0), &t->slope2, &lost2);
    t->end    = ((t->lost == 2) || (lost1 == 2)) ? (t->top + 1) : ((lost2 == 2) ? (t->mid + 1) : t->bottom);
    t->right  = o[1]->x < (o[0]->x + (((double) o[2]->x - o[0]->x) / (y2 - y0)) * (y1 - y0));
    t->n      = (int64_t) t->slope;
    t->ex     = (int64_t) floor(t->x0);
    return 1;
}

/* The first and last pixel of row y, before any clipping; 0 for none. */
static int
n9_auth_ends(const n9_atri_t *t, int y, int *pxs, int *pxe)
{
    const double a = t->x0 + t->slope * (y - t->top);
    const double b = (y >= t->mid) ? (t->x2 + t->slope2 * (y - t->mid)) : (t->x1 + t->slope1 * (y - t->top));
    const double l = t->right ? b : a;
    const double r = t->right ? a : b;

    if ((y < t->top) || (y >= t->end) || (r < l))
        return 0;
    *pxs = (int) ceil(l);
    *pxe = (int) ceil(r) - 1;
    return *pxe >= *pxs;
}

/* Too small to count, but not zero. */
static inline int
n9_auth_false_zero(double v)
{
    return (v != 0.0) && (fabs(v) < 0.5);
}

static inline float
n9_auth_finite(float v)
{
    return isfinite(v) ? v : 0.0f;
}

/* A vertex' values: U and V always times W */
static void
n9_auth_values(const n9_3d_t *s, const n9_vtx_t *in, double *v)
{
    v[AV_Z] = n9_auth_finite(in->z);
    v[AV_W] = n9_auth_finite(in->w);
    v[AV_U] = n9_auth_fmul(n9_auth_finite(in->u) * (s->uvs ? (float) (1 << s->tex.lw2) : 1.0f), (float) v[AV_W]);
    v[AV_V] = n9_auth_fmul(n9_auth_finite(in->v) * (s->uvs ? (float) (1 << s->tex.lh2) : 1.0f), (float) v[AV_W]);
    for (int k = 0; k < 4; k++) {
        v[AV_A + k] = in->c[k];
        v[AV_F + k] = in->s[k];
    }
}

static inline double
n9_auth_unit(const n9_3d_t *s, int k)
{
    return (k == AV_Z) ? ((s->zbytes == 4) ? 68719476736.0 : 268435456.0) : ((k == AV_W) ? 65536.0 : ((k < AV_A) ? 32768.0 : (double) AV_CONE));
}

static int
n9_auth_setup(const n9_3d_t *s, n9_atri_t *t, const n9_vtx_t *vin)
{
    const n9_vtx_t *o[3];
    double          v[3][NAVZ], a[3];
    const int       last = (s->c3d & 0x2000000) ? AV_SB : AV_B;
    int             widened = 0;
    int             from    = 0; /* the first vertex' place from the top */

    if (!n9_auth_edges(t, vin, o))
        return 0;
    while (o[from] != &vin[0])
        from++;
    t->on = 1;
    for (int i = 0; i < 3; i++)
        n9_auth_values(s, o[i], v[i]);
    if (s->ssize & 1) {
        /* Where no colour reaches the highest step they can be widened here. */
        t->narrow = !!(s->c3d & 0x8000000);
        for (int i = 0; i < 3; i++)
            for (int k = AV_A; k <= last; k++)
                if ((k != AV_F) && (v[i][k] > ((n9_auth_shift(s->ssize, k) == 2) ? 62.0 : 30.0)))
                    t->narrow = 1;
        widened = !t->narrow;
        for (int i = 0; (i < 3) && widened; i++) {
            for (int k = AV_A; k < NAV; k++)
                v[i][k] *= (double) (1 << n9_auth_shift(s->ssize, k));
            if (s->ssize == 3)
                v[i][AV_A] = 0.0;
        }
    }

    {
        /* Left of the screen the pixel to the right of the start is taken for the
           one to the left, as with the lines above. */
        const float xpre = t->lost ? 0.0f : (float) (trunc(t->x0) - o[0]->x);
        const float ypre = (float) t->pre;
        const float x1   = n9_auth_fadd(o[1]->x, -o[0]->x);
        const float y1   = n9_auth_fadd(o[1]->y, -o[0]->y);
        const float x2   = n9_auth_fadd(o[2]->x, -o[0]->x);
        const float y2   = n9_auth_fadd(o[2]->y, -o[0]->y);
        const float area = n9_auth_fadd(n9_auth_fmul(x2, y1), -n9_auth_fmul(x1, y2));
        const float rec  = (float) (1.0 / (double) area);

        if (!isfinite(rec))
            return 0;
        for (int k = 0; k < NAVZ; k++) {
            const int    col  = (k >= AV_A) && (k < NAV);
            const double one  = n9_auth_unit(s, k);
            const double cut  = (col && widened) ? (one / (double) (1 << n9_auth_shift(s->ssize, k))) : one; /* widened colours keep their fraction */
            const double unit = (k == AV_Z) ? (one / 4096.0) : 1.0;
            const float  v0   = (float) v[0][k];
            const float  d1   = n9_auth_fadd((float) v[1][k], -v0);
            const float  d2   = n9_auth_fadd((float) v[2][k], -v0);
            const float  dx   = n9_auth_gradient(d2, y1, d1, y2, rec, col);
            const float  dy   = n9_auth_gradient(d1, x2, d2, x1, rec, col);
            int          gone = 0;

            /* A false zero can swallow a value, too. */
            if (n9_auth_minus_line(o[0]->y)) {
                gone = n9_auth_false_zero(dy * unit);
                if (t->lost)
                    gone = (gone != n9_auth_false_zero(dx * t->slope * unit)) || n9_auth_false_zero(((dx * t->slope) + dy) * unit);
            }
            if (signbit(o[0]->x) && (o[0]->x == 0.0f) && (xpre == 0.0f) && !t->lost)
                gone |= n9_auth_false_zero(dx * unit);

            a[0]       = gone ? 0.0 : n9_auth_trunc(n9_auth_fadd(v0, n9_auth_fadd(n9_auth_fmul(xpre, dx), n9_auth_fmul(ypre, dy))), cut);
            a[1]       = n9_auth_trunc(n9_auth_fadd(dy, n9_auth_fmul((float) t->n, dx)), cut);
            a[2]       = n9_auth_trunc(dx, cut);
            t->ev[k]   = n9_auth_fix(a[0] * one);
            t->step[k] = n9_auth_fix(a[1] * one);
            t->dd[k]   = n9_auth_fix(a[2] * one);
            if (k < NAV) {
                int64_t d = t->dd[k];

                if (col) /* only its sign counts so far out */
                    d = (d > 0x7fffffffLL) ? 0x7fffffffLL : ((d < -0x7fffffffLL) ? -0x7fffffffLL : d);
                t->d[k] = (uint32_t) d;
            }
            t->one[k] = one;
            t->a[k]   = a[2];
            t->b[k]   = dy;
            t->c[k]   = v[from][k] - a[2] * vin[0].x - (double) dy * vin[0].y;
        }
    }
    return 1;
}

/* floor(u * 2^sh), modulo 2^64: u the coordinate of a pixel, its value c over
   (persp) or just (not) W. The card cuts what enters its divider and the
   reciprocal to 16 significant bits; none of it has a sign, so coordinates
   below zero wrap to the top of the range. */
static uint64_t
n9_auth_coord(uint32_t c, uint32_t w, int persp, int sh)
{
    int      k, e, x;
    uint32_t m, p;

    if (!persp)
        return (uint64_t) (int64_t) ((int32_t) c >> (15 - sh));
    w &= 0xffffff;
    if (!w || !c)
        return 0;
    k = 31 - __builtin_clz(w);
    m = 0x80000000u / ((k > 15) ? (w >> (k - 15)) : (w << (15 - k)));
    e = 31 - __builtin_clz(c);
    x = e + (31 - __builtin_clz(m)) - k;
    e = (e > 15) ? (e - 15) : 0;
    p = (c >> e) * m; /* times 2^(e - 15 - k) */
    if ((c >= 16) && (x <= 9) && ((11 + k - e) > 0) && (((11 + k - e) >= 32) || !(p >> (11 + k - e)))) {
        /* Close to zero (under a sixteenth) the result takes a shift by 32 or
           more, and the chip then shifts by 32 less: a stray texel where a
           coordinate passes through zero. */
        const int s = e + 21 - k;

        p = (s >= 0) ? ((s < 32) ? (p << s) : 0) : (p >> -s);
        return (sh >= 4) ? ((uint64_t) p << (sh - 4)) : (p >> (4 - sh));
    }
    e += sh - 15 - k;
    if (e >= 0)
        return (uint64_t) p << e;
    return (e > -32) ? (p >> -e) : 0;
}

/* The map: only the distance to the pixel before counts, in whole sixteenths of a
   texel, both taken modulo 512 texels (so it is a long way across that border);
   the pixel a row starts with gets the largest map. */
static int
n9_auth_lod(const n9_3d_t *s, const uint32_t *v, const n9_atri_t *a, int first)
{
    int lod  = 0;
    int step = 0;

    if (!(s->tc & 2))
        return 0;
    for (int i = AV_U; (i <= AV_V) && !first; i++) {
        const uint32_t vn = a->right ? (v[i] + a->d[i]) : (v[i] - a->d[i]);
        const uint32_t wn = a->right ? (v[AV_W] + a->d[AV_W]) : (v[AV_W] - a->d[AV_W]);
        const int      n  = abs((int) (n9_auth_coord(vn, wn, s->persp, 4) & 0x1fff) - (int) (n9_auth_coord(v[i], v[AV_W], s->persp, 4) & 0x1fff));

        if (n > step)
            step = n;
    }
    while ((lod < (s->tex.lods - 1)) && (step >= (32 << lod)))
        lod++;
    if (s->fade && (lod < (s->tex.lods - 1))) /* the second trilinear pass */
        lod++;
    return lod;
}

/* Bilinear in eight steps; alpha is the first texel's, not filtered. *tf: the
   colours' fractions in 1/256. The bit that turns the texture round only does
   so to the first texel: the others for a filtered one are still taken from its
   right. */
static uint32_t
n9_auth_sample(n9_3d_t *s, const uint32_t *v, int lod, int nearest, int *keyed, uint32_t *tf)
{
    n9_3d_ctx_t *n9 = s->n9;
    n9_tex_t    *t  = &s->tex;
    const int    st = t->mirror_u ? -1 : 1; /* n9_texel() turns each one round */

    *tf = 0;
    if (nearest) {
        const int iu = (int32_t) ((uint32_t) n9_auth_coord(v[AV_U], v[AV_W], s->persp, 1 - lod) + 1) >> 1;
        const int iv = (int32_t) ((uint32_t) n9_auth_coord(v[AV_V], v[AV_W], s->persp, 1 - lod) + 1) >> 1;

        return n9_texel(n9, t, lod, iu, iv, keyed) & s->amask;
    } else {
        const int32_t  u  = (int32_t) (uint32_t) n9_auth_coord(v[AV_U], v[AV_W], s->persp, 8 - lod);
        const int32_t  w  = (int32_t) (uint32_t) n9_auth_coord(v[AV_V], v[AV_W], s->persp, 8 - lod);
        const int      iu = u >> 8, iv = w >> 8;
        const uint32_t fu = u & 0xe0, fv = w & 0xe0;
        uint32_t       c[4], r;

        if (t->key_on) /* keying acts on the nearest texel */
            n9_texel(n9, t, lod, iu + ((fu >= 128) ? st : 0), iv + (fv >= 128), keyed);
        c[0] = n9_texel(n9, t, lod, iu, iv, NULL) & s->amask;
        c[1] = n9_texel(n9, t, lod, iu + st, iv, NULL) & s->amask;
        c[2] = n9_texel(n9, t, lod, iu, iv + 1, NULL) & s->amask;
        c[3] = n9_texel(n9, t, lod, iu + st, iv + 1, NULL) & s->amask;
        r    = c[0] & 0xff000000;
        for (int i = 0; i < 24; i += 8) {
            const uint32_t top = ((c[0] >> i) & 0xff) * (256 - fu) + ((c[1] >> i) & 0xff) * fu;
            const uint32_t bot = ((c[2] >> i) & 0xff) * (256 - fu) + ((c[3] >> i) & 0xff) * fu;
            const uint32_t q   = (top * (256 - fv) + bot * fv) >> 8;

            r |= (q >> 8) << i;
            *tf |= (q & 0xff) << i;
        }
        return r;
    }
}

/* A colour in the highest of the steps the chip can count to comes out as full or
   as none. That depends on the pixel drawn before: where the colour rises it is
   full if that one was outside the step, where it falls none. The first pixel
   counts as its own neighbour. In a steep line its direction decides instead of
   the colour's. */
static int32_t
n9_auth_top_step(const n9_atri_t *a, int32_t c, int32_t d, int first, int32_t steps)
{
    const int32_t step = a->right ? -d : d;
    const int32_t was  = (int32_t) ((uint32_t) c - (uint32_t) step);
    const int     in   = first || !(((was >> AV_CFRAC) ^ (c >> AV_CFRAC)) & (steps - 1));
    const int     up   = a->steep ? (a->steep > 0) : (step > 0);

    return (in == up) ? 0 : AV_FULL;
}

/* Colours keep their low 8 bits: what is just below zero lies in the highest
   step. narrow: only the low five (or six) bits of a step count; alpha and the
   fog factor keep theirs, but the highest of 32 steps goes wrong for them too. */
static int32_t
n9_auth_level(const n9_atri_t *a, int ssize, int32_t c, int32_t d, int k, int first)
{
    const int32_t i = c >> AV_CFRAC;

    if (a->narrow) {
        const int     up = n9_auth_shift(ssize, k);
        const int32_t n  = (up == 2) ? 64 : 32;

        if (((i & (n - 1)) == (n - 1)) && (up || (i != 255)) && d)
            return n9_auth_top_step(a, c, d, first, n);
        if ((k == AV_A) && (ssize == 3))
            return 0;
        return ((c & (AV_CONE - 1)) + ((i & (up ? (n - 1) : 0xff)) * AV_CONE)) * (1 << up);
    }
    if (((i & 0xff) == 0xff) && (i != 255) && d)
        return n9_auth_top_step(a, c, d, first, 256);
    return c & (256 * AV_CONE - 1);
}

/* The fractions of a colour in 1/256: red and blue have three bits, green four. */
static inline uint32_t
n9_auth_frac(const int32_t *c)
{
    return (uint32_t) ((((c[0] >> (AV_CFRAC - 8)) & 0xe0) << 16) | (((c[1] >> (AV_CFRAC - 8)) & 0xf0) << 8) | ((c[2] >> (AV_CFRAC - 8)) & 0xe0));
}

/* The three colours of c, with their fractions in frac, one by one as 8.8 bits */
#define AV_88(c, frac, i) ((((c) >> (i)) & 0xff) << 8 | (((frac) >> (i)) & 0xff))

/* Before the fog and the blender. The matrix loses every other column; green gets
   twice the offset it should at 565 and half the others' at 1555. */
static uint32_t
n9_auth_dither(uint32_t c, uint32_t frac, int dsize, int m, int x, int y)
{
    const uint32_t th = n9_bayer8[y & m][(x << 1) & m];
    uint32_t       o  = c & 0xff000000;

    for (int i = 0; i < 24; i += 8) {
        uint32_t v = AV_88(c, frac, i);

        if (dsize == 0) /* 8 bpp was not measured */
            v += (th >> 3) << (i ? 10 : 11);
        else
            v += th << (((i == 8) && (dsize == 1)) ? 4 : 5);
        if (v > 0xffff)
            v = 0xffff;
        o |= (v >> 8) << i;
    }
    return o;
}

/* 3D_CTRL bit 3: Z over W. The divider takes 24 bits of Z above the point, and of
   that and the fraction 19 significant ones. Only the low 16 of the result get
   into the buffer, even if that has 24. */
static uint32_t
n9_auth_z_over_w(double z, uint32_t w)
{
    uint64_t i;
    double   q;

    w &= 0xffffff;
    if (!w)
        return 0;
    {
        const int      k = 31 - __builtin_clz(w);
        const uint32_t m = 0x80000000u / ((k > 15) ? (w >> (k - 15)) : (w << (15 - k)));

        q = ldexp((double) m, -k);
    }
    z -= floor(z * (1.0 / 16777216.0)) * 16777216.0;
    memcpy(&i, &z, sizeof(i));
    i &= ~((1ULL << 34) - 1);
    memcpy(&z, &i, sizeof(z));
    z *= q;
    return (z <= 0.0) ? 0 : ((uint32_t) (int64_t) z & 0xffff);
}

/* One pixel. zf, v: its values; a: the steps to the right and the rest; first: the
   card starts the row with it; base: the colour without shading. shade: v's
   colours take its place. */
static void
n9_auth_pixel(n9_3d_t *s, int x, int y, uint64_t zf, const uint32_t *v, const n9_atri_t *a, int first, uint32_t base, int shade, int tex)
{
    n9_3d_ctx_t *n9    = s->n9;
    uint32_t     c     = base;
    uint32_t     alpha = base >> 24;
    uint32_t     frac  = 0;
    int          index = 0;
    int32_t      cv[NAV];
    uint32_t     addr, dst, res;
    uint32_t     pm = (s->bpp == 1) ? 0xff : ((s->bpp == 2) ? 0xffff : 0xffffffff);

    if (n9_3d_clipped(s, x, y)) {
        n9->clipped = 1;
        return;
    }
    if ((x < 0) || (y < 0))
        return;

    for (int k = AV_A; k < NAV; k++)
        cv[k] = n9_auth_level(a, s->ssize, (int32_t) v[k], (int32_t) a->d[k], k, first);
    if (shade) {
        c     = ((uint32_t) (cv[AV_R] >> AV_CFRAC) << 16) | ((uint32_t) (cv[AV_G] >> AV_CFRAC) << 8) | (uint32_t) (cv[AV_B] >> AV_CFRAC);
        alpha = (uint32_t) (cv[AV_A] >> AV_CFRAC);
        frac  = n9_auth_frac(&cv[AV_R]);
    }

    if (tex) {
        int      keyed = 0;
        uint32_t t, tf;

        index = (s->c3d & 0x20000000) && (s->bpp == 1) && !s->tex.pal && (s->tex.fmt == 0x0d);
        t     = n9_auth_sample(s, v, index ? 0 : n9_auth_lod(s, v, a, first), index || s->tex.near_mag, &keyed, &tf);
        if (keyed)
            return;
        if (index) { /* the index straight to the DAC */
            c     = n9_pack(t, 0);
            alpha = 0xff;
        } else {
            const uint32_t ta = t >> 24;

            if (!(s->ac & 0x1000000))
                alpha = (s->ac & 0x2000000) ? ((ta * alpha) >> 8) : ta;
            else if (s->ac & 0x2000000)
                alpha = 0;
            if ((s->tc & 0x20) || (s->ac & 0x4000000)) {
                /* modulation, before decal, which is black where the texel's
                   alpha is 0; both with the fractions */
                uint32_t o = 0, f = 0;

                for (int i = 0; (i < 24) && ((s->tc & 0x20) || ta); i += 8) {
                    const uint32_t q    = AV_88(t, tf, i), cc = AV_88(c, frac, i);
                    const uint32_t keep = (i == 8) ? 0xfff0 : 0xffe0;
                    const uint32_t r    = (s->tc & 0x20) ? ((q * cc) >> 16) : ((((q * ta) >> 8) & keep) + (((cc * (256 - ta)) >> 8) & keep));

                    o |= (r >> 8) << i;
                    f |= (r & 0xff) << i;
                }
                c    = o;
                frac = f;
            } else {
                c    = t;
                frac = tf;
            }
        }
    } else if ((s->ac & 0x3000000) == 0x3000000)
        alpha = 0;
    c = (c & 0xffffff) | (alpha << 24);

    if ((s->c3d & 0x2000000) && !index) { /* specular, with the fractions of both */
        uint32_t o = c & 0xff000000, f = 0;

        for (int i = 0; i < 3; i++) {
            const int at = 16 - i * 8;
            uint32_t  q  = AV_88(c, frac, at) + ((uint32_t) (cv[AV_SR + i] >> (AV_CFRAC - 8)) & ((i == 1) ? 0xfffffff0 : 0xffffffe0));

            if (q > 0xffff)
                q = 0xffff;
            o |= (q >> 8) << at;
            f |= (q & 0xff) << at;
        }
        c    = o;
        frac = f;
    }

    if ((s->ac & 0x80000) && !n9_cmp((s->ac >> 16) & 7, alpha, (s->alpha >> 16) & 0xff))
        return;
    if (s->c3d & 1) {
        const int unit = (s->c3d & 0x40000000) ? 12 : ((s->zbytes == 4) ? 36 : 28);
        uint32_t  zi   = (uint32_t) (zf >> unit) & ((s->zbytes == 4) ? 0xffffff : 0xffff);

        if (s->c3d & 8)
            zi = n9_auth_z_over_w(ldexp((double) (int64_t) zf, -unit), v[AV_W]);
        if (!n9_3d_ztest_i(s, x, y, zi))
            return;
    }

    addr = s->dorg + (uint32_t) y * s->dptch + (uint32_t) x * s->bpp;
    dst  = n9_px_read(n9, addr, s->bpp);
    if (index)
        res = c & 0xff;
    else {
        if (s->dmask && (s->dsize != 2))
            c = n9_auth_dither(c, frac, s->dsize, s->dmask, x, y);
        if (s->c3d & 0x8000000) {
            const uint32_t f = (uint32_t) (cv[AV_F] >> AV_CFRAC);
            uint32_t       o = s->afog ? 0 : (c & 0xff000000);

            for (int i = 0; i < (s->afog ? 32 : 24); i += 8) {
                const uint32_t p = (c >> i) & 0xff, q = (s->fog >> i) & 0xff;

                o |= ((p >= q) ? (q + (((p - q) * f) >> 8)) : (q - (((q - p) * f) >> 8))) << i;
            }
            c = o;
        }
        if (s->fade) {
            const uint32_t q = n9_unpack(dst, s->dsize);

            c = (c & q) + (((c ^ q) & 0xfefefefe) >> 1);
        } else if (s->ac & 0x400)
            c = n9_3d_blend_px(n9, s->ac, s->alpha, c, n9_unpack(dst, s->dsize), s->dsize);
        res = n9_pack(c, s->dsize);
    }
    res = n9_rop(s->rop, res, dst);
    res = (dst & ~s->mask) | (res & s->mask);
    n9_px_write(n9, addr, res & pm, s->bpp);
}

/* The area pattern's part at (x, y): 0 nothing to draw, 1 no pattern or a set
   bit, 2 a colour of its own (*c): BACK's, or a tile's. */
static int
n9_auth_pattern(const n9_3d_t *s, int x, int y, uint32_t *c)
{
    n9_3d_ctx_t *n9 = s->n9;
    const int    px = x & (s->pat - 1);
    const int    py = y & (s->pat - 1);

    if (!s->pat)
        return 1;
    if (s->stpl) {
        if ((n9->vram[(s->sorg + (uint32_t) py * (s->pat >> 3) + (px >> 3)) & n9->vram_mask] >> (px & 7)) & 1)
            return 1;
        *c = s->back;
        return s->trnsp ? 0 : 2;
    }
    *c = n9_unpack(n9_px_read(n9, s->sorg + (uint32_t) (py * s->pat + px) * s->bpp, s->bpp), s->dsize) | ((s->bpp == 4) ? 0 : 0xff000000);
    return 2;
}

/* A triangle set up: what its rows need. */
typedef struct n9_tri_t {
    float      vx[3], vy[3]; /* the vertices */
    float      area;
    int        rect; /* rectangle mode (3D_CNTRL 28) */
    int        minx, maxx, miny, maxy;
    int        zy; /* the first row, before clipping */
    float      ctr;
    n9_plane_t pz, pc[4], ps[4], pu, pv, pw;
    float      edx[3], edy[3];
    int        etl[3];
    int        need_col, need_spec;
    float      rx0, rx1; /* rectangle mode's x bounds */
    n9_atri_t  au;       /* authentic rendering */
} n9_tri_t;

static void
n9_3d_log_state(n9_3d_ctx_t *n9, const n9_3d_t *ps, const n9_vtx_t *v)
{

    if (n9_do_log > 1)
        n9_log("N9: TRIAN_3D c3d %08X tex %08X ac %08X buf %08X (%.2f,%.2f,%.4f,w%.4f,%08X,u%.3f,v%.3f) (%.2f,%.2f,%.4f,w%.4f,%08X,u%.3f,v%.3f) (%.2f,%.2f,%.4f,w%.4f,%08X,u%.3f,v%.3f)\n",
               ps->c3d, ps->tc, ps->ac, n9_dreg(n9, DE_BUF_CTRL),
               v[0].x, v[0].y, v[0].z, v[0].w, n9_dreg(n9, DE_CP0 + 5 * 4), v[0].u, v[0].v,
               v[1].x, v[1].y, v[1].z, v[1].w, n9_dreg(n9, DE_CP0 + 13 * 4), v[1].u, v[1].v,
               v[2].x, v[2].y, v[2].z, v[2].w, n9_dreg(n9, DE_CP0 + 21 * 4), v[2].u, v[2].v);

    if (n9_do_log) {
        /* Each 3D state once (3D_CNTRL, ACNTRL, TEX_CNTRL's low half and format). */
        static uint32_t seen[256][3];
        static int      nseen;
        int             found = 0;
        uint32_t        k2    = ps->tc & 0x1f00ffff;

        for (int i = 0; i < nseen; i++)
            if ((seen[i][0] == ps->c3d) && (seen[i][1] == ps->ac) && (seen[i][2] == k2))
                found = 1;
        if (!found && (nseen < 256)) {
            seen[nseen][0]   = ps->c3d;
            seen[nseen][1]   = ps->ac;
            seen[nseen++][2] = k2;
            n9_log("N9: 3D state c3d %08X ac %08X tc %08X buf %08X alpha %08X fog %08X glb %08X style %02X pat %02X\n",
                   ps->c3d, ps->ac, ps->tc, n9_dreg(n9, DE_BUF_CTRL), ps->alpha, ps->fog, n9_dreg(n9, DE_GLBLENDC),
                   n9_dreg(n9, DE_CMD_STY), n9_dreg(n9, DE_CMD_PAT));
        }
    }
}

/* Sets the triangle in CP1-CP24 up under state s; 0: nothing to draw. */
static int
n9_tri_setup(n9_3d_ctx_t *n9, const n9_3d_t *ps, n9_tri_t *t)
{
    n9_vtx_t      v[3];
    n9_vtx_t      raw[3];
    float         area;
    float         tw, th;

    t->au.on = 0; /* n9_auth_setup() sets it */
    n9_3d_vtx(n9, 1, &v[0]);
    n9_3d_vtx(n9, 9, &v[1]);
    n9_3d_vtx(n9, 17, &v[2]);
    n9_3d_log_state(n9, ps, v);
    if (n9->type == N9_T2R)
        memcpy(raw, v, sizeof(raw));
    n9_3d_colours(ps, v, 3);

    area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
    if (!(area != 0.0f) || (fabsf(area) > 1e12f))
        return 0;

    if (ps->c3d & 0x800000) {
        /* Backface culling: CW 0 culls clockwise (screen, y down: area > 0). */
        int cw = area > 0.0f;

        if ((ps->c3d & 0x400000) ? !cw : cw)
            return 0;
    }

    if (!ps->persp) {
        for (int i = 0; i < 3; i++)
            v[i].w = 1.0f;
    }
    tw = (float) (1 << ps->tex.lw2);
    th = (float) (1 << ps->tex.lh2);
    if (!ps->uvs)
        tw = th = 1.0f;

    t->area = area;
    for (int i = 0; i < 3; i++) {
        t->vx[i] = v[i].x;
        t->vy[i] = v[i].y;
    }
    n9_plane(&t->pz, &v[0], &v[1], &v[2], v[0].z, v[1].z, v[2].z, area);
    for (int i = 0; i < 4; i++) {
        n9_plane(&t->pc[i], &v[0], &v[1], &v[2], v[0].c[i], v[1].c[i], v[2].c[i], area);
        n9_plane(&t->ps[i], &v[0], &v[1], &v[2], v[0].s[i], v[1].s[i], v[2].s[i], area);
    }
    if (!(ps->c3d & 0x1000000)) {
        /* Flat: one colour. */
        for (int i = 0; i < 4; i++) {
            t->pc[i].a = t->pc[i].b = 0.0f;
            t->pc[i].c = v[0].c[i];
        }
    }
    /* The vertex W is 1/w (D3D's RHW): u/w, v/w and 1/w are linear. */
    n9_plane(&t->pu, &v[0], &v[1], &v[2], v[0].u * v[0].w * tw, v[1].u * v[1].w * tw, v[2].u * v[2].w * tw, area);
    n9_plane(&t->pv, &v[0], &v[1], &v[2], v[0].v * v[0].w * th, v[1].v * v[1].w * th, v[2].v * v[2].w * th, area);
    n9_plane(&t->pw, &v[0], &v[1], &v[2], v[0].w, v[1].w, v[2].w, area);

    t->ctr  = (ps->c3d & 0x200000) ? 0.5f : 0.0f;
    t->rect = !!(ps->c3d & 0x10000000);

    {
        float fminx = fminf(v[0].x, fminf(v[1].x, v[2].x)), fmaxx = fmaxf(v[0].x, fmaxf(v[1].x, v[2].x));
        float fminy = fminf(v[0].y, fminf(v[1].y, v[2].y)), fmaxy = fmaxf(v[0].y, fmaxf(v[1].y, v[2].y));

        if (t->rect) {
            /* Rectangle mode: the fourth corner below V1. */
            fminx = fminf(fminx, v[1].x);
            fmaxy = fmaxf(fmaxy, v[2].y);
        }
        t->minx = (int) ceilf(fminx - t->ctr);
        t->maxx = (int) ceilf(fmaxx - t->ctr) - 1;
        t->miny = (int) ceilf(fminy - t->ctr);
        t->maxy = (int) ceilf(fmaxy - t->ctr) - 1;
    }
    t->zy = t->miny;
    if (t->minx < 0) t->minx = 0;
    if (t->miny < 0) t->miny = 0;
    if (t->maxx > 4095) t->maxx = 4095;
    if (t->maxy > 4095) t->maxy = 4095;

    /* Per edge: its deltas and whether a pixel exactly on it is inside
       (top-left rule: a top edge, horizontal with the interior below, or a
       left edge; with the edges oriented so the interior is on the positive
       side, y down, those run +x or -y. The second stage's test took the
       bottom-right edges, the opposite of the bounding box's, which drops the
       last column and row: 3DMark 99's polygon tests showed a 1-pixel grid
       between quads). */
    for (int e = 0; e < 3; e++) {
        const n9_vtx_t *a = &v[e], *b = &v[(e + 1) % 3];
        float           dy = (area > 0.0f) ? (b->y - a->y) : (a->y - b->y);
        float           dx = (area > 0.0f) ? (b->x - a->x) : (a->x - b->x);

        t->edx[e] = b->x - a->x;
        t->edy[e] = b->y - a->y;
        t->etl[e] = (dy == 0.0f && dx > 0.0f) || (dy < 0.0f);
    }
    t->need_col  = !ps->solid;
    t->need_spec = (ps->c3d & 0x2000000) || ((ps->c3d & 0x8000000) && !(ps->tc & 0x08));
    t->rx0       = fminf(v[0].x, v[1].x);
    t->rx1       = fmaxf(v[0].x, v[1].x);
    if (n9->type == N9_T2R) {
        const n9_vtx_t *o[3];
        n9_atri_t       e;

        /* where a PLINE would start after it */
        if (n9_auth_edges(&e, raw, o)) {
            n9->last_x = (int) e.ex;
            n9->last_y = e.top;
            n9->moved  = 1;
        }
    }
    if (ps->auth) {
        int xs, xe, lo = 4096, hi = -1;

        if (!n9_auth_setup(ps, &t->au, raw))
            return 0;
        if (!t->rect) {
            /* its rows and columns are the edges' own */
            t->miny = (t->au.top < 0) ? 0 : t->au.top;
            t->maxy = (t->au.bottom > 4096) ? 4095 : (t->au.bottom - 1);
            for (int y = t->miny; y <= t->maxy; y++)
                if (n9_auth_ends(&t->au, y, &xs, &xe)) {
                    lo = (xs < lo) ? xs : lo;
                    hi = (xe > hi) ? xe : hi;
                }
            t->minx = (lo < 0) ? 0 : lo;
            t->maxx = (hi > 4095) ? 4095 : hi;
        }
    }
    return 1;
}

/* The first and last pixel of row y that are inside, before any clipping
   (the frame's left edge included); 0 for none. */
static int
n9_tri_ends(const n9_tri_t *t, int y, int *pxs, int *pxe)
{
    double py = (double) y + t->ctr;
    double l = -1.0e9, r = 1.0e9;
    int    lin = 1, rin = 0;

    if (t->au.on && !t->rect)
        return n9_auth_ends(&t->au, y, pxs, pxe);
    if (t->rect) {
        l = t->rx0;
        r = t->rx1;
        if ((py < t->vy[0]) || (py >= t->vy[2]))
            return 0;
    } else {
        double sg = (t->area < 0.0f) ? -1.0 : 1.0;

        for (int e = 0; e < 3; e++) {
            double d = -(double) t->edy[e] * sg;
            double c = ((double) t->edx[e] * (py - t->vy[e]) + (double) t->edy[e] * t->vx[e]) * sg;

            if (d > 0.0) {
                double x = -c / d;

                if ((x > l) || ((x == l) && !t->etl[e])) {
                    l   = x;
                    lin = t->etl[e];
                }
            } else if (d < 0.0) {
                double x = -c / d;

                if ((x < r) || ((x == r) && !t->etl[e])) {
                    r   = x;
                    rin = t->etl[e];
                }
            } else if ((c < 0.0) || ((c == 0.0) && !t->etl[e]))
                return 0;
        }
    }
    l -= t->ctr;
    r -= t->ctr;
    if ((r < l) || (l < -1.0e6) || (r > 1.0e6))
        return 0;
    *pxs = (int) ceil(l);
    if (((double) *pxs == l) && !lin)
        (*pxs)++;
    *pxe = (int) floor(r);
    if (((double) *pxe == r) && !rin)
        (*pxe)--;
    return *pxe >= *pxs;
}

/* Row y's pixels to test, [*xl, *xr]: the span the edges allow, a pixel of
   margin (the exact test with the fill rule is the row's). */
static void
n9_tri_span(const n9_tri_t *t, int y, int *pxl, int *pxr)
{
    float py = (float) y + t->ctr;
    int   xl = t->minx;
    int   xr = t->maxx;

    if (t->au.on) { /* exact, from the ends */
        int xs, xe;

        if (!n9_tri_ends(t, y, &xs, &xe)) {
            *pxl = 0;
            *pxr = -1;
            return;
        }
        *pxl = (xs > xl) ? xs : xl;
        *pxr = (xe < xr) ? xe : xr;
        return;
    }
    if (!t->rect) {
        float sg = (t->area < 0.0f) ? -1.0f : 1.0f;

        for (int e = 0; e < 3; e++) {
            const int a = e, b = (e + 1) % 3;
            float     d = -(t->vy[b] - t->vy[a]) * sg;
            float     c = ((t->vx[b] - t->vx[a]) * (py - t->vy[a]) + (t->vy[b] - t->vy[a]) * t->vx[a]) * sg;

            if (d > 0.0f) {
                float lim = -c / d - t->ctr;

                if (lim > (float) xl)
                    xl = (lim > 8192.0f) ? 8192 : ((int) ceilf(lim) - 1);
            } else if (d < 0.0f) {
                float lim = -c / d - t->ctr;

                if (lim < (float) xr)
                    xr = (lim < -8192.0f) ? -8192 : ((int) floorf(lim) + 1);
            } else if (c < 0.0f)
                xr = xl - 1;
        }
        if (xl < t->minx)
            xl = t->minx;
        if (xr > t->maxx)
            xr = t->maxx;
    }
    *pxl = xl;
    *pxr = xr;
}

/* Whether the clip rectangle takes any pixel of the triangle (known here, as
   the pixels may be drawn later). */
static int
n9_tri_clipped(const n9_3d_t *s, const n9_tri_t *t)
{
    if (s->clp < 2)
        return 0;
    if ((s->clp == 2) && (t->minx >= s->tlx) && (t->maxx <= s->brx) && (t->miny >= s->tly) && (t->maxy <= s->bry))
        return 0;
    for (int y = t->miny; y <= t->maxy; y++) {
        const int in = (y >= s->tly) && (y <= s->bry);
        int       xs, xe;

        if (!n9_tri_ends(t, y, &xs, &xe))
            continue;
        if (s->clp == 2) {
            if (!in || (xs < s->tlx) || (xe > s->brx))
                return 1;
        } else if (in && (xs <= s->brx) && (xe >= s->tlx) && (s->tlx <= s->brx))
            return 1;
    }
    return 0;
}

/* Series 3, 32-bit Z: CP25 + n, a signed 32.12 number in two words. */
static int64_t
n9_3d_z64(n9_3d_ctx_t *n9, int n)
{
    uint64_t lo = n9_dreg(n9, DE_CP25 + n * 4);
    uint64_t hi = n9_dreg(n9, DE_CP25 + (n + 1) * 4) & 0xfff;

    return ((int64_t) ((hi << 52) | (lo << 20))) >> 20;
}

/* Authentic rendering: row y's values at pixel x */
static void
n9_auth_span(const n9_tri_t *t, int y, int x, n9_aspan_t *o)
{
    const n9_atri_t *a = &t->au;
    int              xs, xe;
    uint64_t         z;

    memset(o, 0, sizeof(*o));
    if (!n9_tri_ends(t, y, &xs, &xe))
        xs = xe = x;
    o->x0 = a->right ? xe : xs;
    if (t->rect) {
        for (int k = 0; k < NAV; k++)
            o->v[k] = (uint32_t) n9_auth_fix(floor((a->c[k] + (a->b[k] * y) + (a->a[k] * x) + ((k >= AV_A) ? (1.0 / 1024.0) : 0.0)) * a->one[k]));
        z = (uint64_t) n9_auth_fix(floor((a->c[AV_Z] + (a->b[AV_Z] * y) + (a->a[AV_Z] * x)) * a->one[AV_Z]));
    } else {
        const int64_t rows = y - a->top;
        const int64_t at   = x - (a->ex + a->n * rows);

        for (int k = 0; k < NAV; k++)
            o->v[k] = (uint32_t) ((uint64_t) a->ev[k] + (uint64_t) a->step[k] * (uint64_t) rows + (uint64_t) a->dd[k] * (uint64_t) at);
        z = (uint64_t) a->ev[AV_Z] + (uint64_t) a->step[AV_Z] * (uint64_t) rows + (uint64_t) a->dd[AV_Z] * (uint64_t) at;
    }
    o->z[0] = (uint32_t) z;
    o->z[1] = (uint32_t) (z >> 32);
}

/* Its pixels xl..xr, all of them inside */
static void
n9_auth_row(n9_3d_t *s, const n9_tri_t *t, int y, int xl, int xr)
{
    n9_aspan_t sp;
    int        xs = xl, xe;
    int64_t    zrow = 0, zdx = 0;
    uint64_t   z;

    if (xl > xr)
        return;
    n9_auth_span(t, y, xl, &sp);
    if (s->z32) {
        if (!n9_tri_ends(t, y, &xs, &xe))
            return;
        zrow = n9_3d_z64(s->n9, 0) + n9_3d_z64(s->n9, 4) * (y - t->zy);
        zdx  = n9_3d_z64(s->n9, 2);
    }
    z = ((uint64_t) sp.z[1] << 32) | sp.z[0];
    for (int x = xl; x <= xr; x++) {
        uint32_t  c = s->fore;
        const int p = n9_auth_pattern(s, x, y, &c);

        if (s->z32)
            s->z64 = zrow + zdx * (x - xs);
        if (p)
            n9_auth_pixel(s, x, y, z, sp.v, &t->au, x == sp.x0, c, (p == 1) && (s->c3d & 0x1000000) && !s->solid, (p == 1) && s->tex.on);
        for (int k = 0; k < NAV; k++)
            sp.v[k] += t->au.d[k];
        z += (uint64_t) t->au.dd[AV_Z];
    }
}

/* Shades row y's pixels xl..xr that are inside. */
static void
n9_tri_row(n9_3d_ctx_t *n9, n9_3d_t *ps, const n9_tri_t *t, int y, int xl, int xr)
{
    n9_3d_t *const s = ps;
    float          py = (float) y + t->ctr;
    float          erow[3];
    int64_t        zrow = 0, zdx = 0; /* 32-bit Z: the row's first pixel (zx), the step */
    int            zx   = 0;

    if (s->auth) {
        n9_auth_row(s, t, y, xl, xr);
        return;
    }
    for (int e = 0; e < 3; e++)
        erow[e] = t->edx[e] * (py - t->vy[e]);
    if (s->z32) {
        int xe;

        if (!n9_tri_ends(t, y, &zx, &xe))
            return;
        zrow = n9_3d_z64(n9, 0) + n9_3d_z64(n9, 4) * (y - t->zy);
        zdx  = n9_3d_z64(n9, 2);
    }

    for (int x = xl; x <= xr; x++) {
        float px = (float) x + t->ctr;
        float col[4]  = { 0.0f, 0.0f, 0.0f, 0.0f };
        float spec[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        int   inside;

        if (t->rect) {
            inside = (px >= t->rx0) && (px < t->rx1) && (py >= t->vy[0]) && (py < t->vy[2]);
        } else {
            /* Edge functions with the top-left rule. */
            inside = 1;
            for (int e = 0; e < 3; e++) {
                float ef = erow[e] - t->edy[e] * (px - t->vx[e]);

                if (t->area < 0.0f)
                    ef = -ef;
                if ((ef < 0.0f) || ((ef == 0.0f) && !t->etl[e])) {
                    inside = 0;
                    break;
                }
            }
        }
        if (!inside)
            continue;
        if (s->z32)
            s->z64 = zrow + zdx * (x - zx);

        /* Only what the pixel uses: no colour planes under SOLID, no
           specular/fog planes when neither is on. */
        if (t->need_col) {
            for (int i = 0; i < 4; i++) {
                col[i] = n9_pl(&t->pc[i], px, py);
                if (col[i] < 0.0f) col[i] = 0.0f;
                if (col[i] > 255.0f) col[i] = 255.0f;
            }
        }
        if (t->need_spec) {
            for (int i = 0; i < 4; i++) {
                spec[i] = n9_pl(&t->ps[i], px, py);
                if (spec[i] < 0.0f) spec[i] = 0.0f;
                if (spec[i] > 255.0f) spec[i] = 255.0f;
            }
        }

        if (s->tex.on) {
            float    rw  = n9_pl(&t->pw, px, py);
            float    iw  = (rw != 0.0f) ? (1.0f / rw) : 0.0f;
            float    u   = n9_pl(&t->pu, px, py) * iw;
            float    vv  = n9_pl(&t->pv, px, py) * iw;
            int      lod = 0, frac = 0, keyed = 0, compw = 256;
            int      rsc = !!(s->c3d & 0x4000000);
            uint32_t tx;

            if (s->tex.lods > 1) {
                /* Derivatives of u, v in texels per pixel. */
                float rw1 = n9_pl(&t->pw, px + 1.0f, py), rw2 = n9_pl(&t->pw, px, py + 1.0f);
                float u1  = (rw1 != 0.0f) ? n9_pl(&t->pu, px + 1.0f, py) / rw1 : u;
                float v1  = (rw1 != 0.0f) ? n9_pl(&t->pv, px + 1.0f, py) / rw1 : vv;
                float u2  = (rw2 != 0.0f) ? n9_pl(&t->pu, px, py + 1.0f) / rw2 : u;
                float v2  = (rw2 != 0.0f) ? n9_pl(&t->pv, px, py + 1.0f) / rw2 : vv;
                float sc  = s->uvs ? 1.0f : 1.0f;

                lod = n9_3d_lod(s, (u1 - u) * sc, (v1 - vv) * sc, (u2 - u) * sc, (v2 - vv) * sc, &frac);
                if (s->fade) {
                    /* Series 3: the bit alone is the second pass, which adds
                       the next level. */
                    if (lod < (s->tex.lods - 1))
                        lod++;
                } else if ((s->tc & 0x08) && (n9->type != N9_T2R)) {
                    /* Mipmap linear: pass 1 the nearer level weighted (1 - f),
                       pass 2 the next weighted f (added by the blender). */
                    if (s->tc & 0x400) {
                        if (lod < (s->tex.lods - 1))
                            lod++;
                        compw = frac;
                    } else
                        compw = 256 - frac;
                }
            }
            tx = n9_tex_sample(n9, &s->tex, lod, u, vv, (lod || frac) ? s->tex.near_min : s->tex.near_mag, rsc, &keyed);
            if (keyed)
                continue;
            n9_3d_pixel(s, x, y, n9_pl(&t->pz, px, py), col, spec, 1, tx, compw);
        } else
            n9_3d_pixel(s, x, y, n9_pl(&t->pz, px, py), col, spec, 0, 0, 256);
    }
}

static void n9_3d_batch_add(n9_3d_ctx_t *n9, const n9_3d_t *s, const n9_tri_t *t);
static int  n9_3d_batch_takes(n9_3d_ctx_t *n9, const n9_3d_t *s, const n9_tri_t *t);

/* A triangle's time on a Series 3 card, in us, as measured for 86Box PR 10505:
   by its rows and pixels inside the clip rectangle, hidden ones too. The
   texture is not read where the depth test is "never". */
static double
n9_tri_us(const n9_3d_t *s, const n9_tri_t *t)
{
    const int    zen    = s->c3d & 1;
    const int    tex    = (s->tc & 1) && (!zen || (s->c3d & 0xe0));
    const double row    = tex ? 0.635 : (zen ? (0.219 + 0.077) : 0.219);
    const double px     = tex ? (((s->dsize == 2) && (s->ac & 0x400)) ? (0.0355 + 0.004) : 0.0355) : 0.03125;
    int          rows   = 0;
    int          pixels = 0;

    for (int y = t->miny; y <= t->maxy; y++) {
        int xs, xe;

        if (((s->clp == 2) && ((y < s->tly) || (y > s->bry))) || !n9_tri_ends(t, y, &xs, &xe))
            continue;
        if (xs < t->minx)
            xs = t->minx;
        if (xe > t->maxx)
            xe = t->maxx;
        if (s->clp == 2) {
            if (xs < s->tlx)
                xs = s->tlx;
            if (xe > s->brx)
                xe = s->brx;
        }
        if (xe < xs)
            continue;
        rows++;
        pixels += xe - xs + 1;
    }
    return rows * row + pixels * px;
}

static void
n9_trian3d(n9_3d_ctx_t *n9)
{
    n9_3d_t  s;
    n9_tri_t t;

    if (n9->b)
        memset(&s, 0, sizeof(s)); /* compared whole when batched */
    n9_3d_init(n9, &s);
    if (n9->timing)
        n9->us += 1.0; /* any triangle */
    if (!n9_tri_setup(n9, &s, &t))
        return;
    if (n9->timing)
        n9->us += n9_tri_us(&s, &t);
    if (n9_tri_clipped(&s, &t))
        n9->clipped = 1;
    if (n9->b && n9_3d_batch_takes(n9, &s, &t)) {
        n9_3d_batch_add(n9, &s, &t);
        return;
    }
    for (int y = t.miny; y <= t.maxy; y++) {
        int xl, xr;

        n9_tri_span(&t, y, &xl, &xr);
        n9_tri_row(n9, &s, &t, y, xl, xr);
    }
}

/* The Series 3 takes over the pattern and its settings only here: without PRST a
   line goes on with the ones before, wherever they stopped (measured on a card
   for 86Box PR 10505). */
void
n9_3d_line_pattern_reset(n9_3d_ctx_t *c)
{
    c->pat_ptr  = 0;
    c->s3_lpat  = n9_dreg(c, DE_LPAT);
    c->s3_pctrl = n9_dreg(c, DE_PCTRL);
    c->s3_pos   = (c->s3_pctrl >> 8) & 0x1f;
    c->s3_rep   = (c->s3_pctrl >> 13) & 7;
}

int
n9_3d_line_pattern_bit(n9_3d_ctx_t *c)
{
    uint32_t pctrl = n9_dreg(c, DE_PCTRL);
    int      plen  = pctrl & 0x1f;
    int      pscl  = ((pctrl >> 5) & 7) + 1;
    int      sptr  = (pctrl >> 8) & 0x1f;
    int      bit;

    if (c->type == N9_T2R) {
        bit = (c->s3_lpat >> c->s3_pos) & 1;
        if (c->s3_rep == (int) ((c->s3_pctrl >> 5) & 7)) {
            c->s3_rep = 0;
            c->s3_pos = (c->s3_pos + 1) & 0x1f;
            if (c->s3_pos == (int) (c->s3_pctrl & 0x1f))
                c->s3_pos = 0;
        } else
            c->s3_rep = (c->s3_rep + 1) & 7;
        return bit;
    }
    if (!plen)
        plen = 32;
    bit = ((c->pat_ptr / pscl) + sptr) % plen;
    c->pat_ptr++;
    return (n9_dreg(c, DE_LPAT) >> bit) & 1;
}

/* LINE_3D on the Series 3, as measured on a card for 86Box PR 10559. */
static void
n9_s3_line3d(n9_3d_ctx_t *n9)
{
    const uint32_t pat = n9_dreg(n9, DE_CMD_PAT);
    n9_3d_t        s;
    n9_atri_t      t;
    n9_vtx_t       a, b;
    double         va[NAVZ], vb[NAVZ];
    float          rec, len;
    int            x0, y0, x1, y1, dx, dy, sx, sy, xs, ys, major, err, xmajor;

    n9_3d_init(n9, &s);
    s.tex.on = 0; /* textured lines are not supported */
    n9_3d_vtx(n9, 9, &a);
    n9_3d_vtx(n9, 17, &b);
    if (n9_do_log > 1)
        n9_log("N9: LINE_3D c3d %08X (%.2f,%.2f,%.4f,%08X) (%.2f,%.2f,%.4f,%08X)\n", s.c3d,
               a.x, a.y, a.z, n9_dreg(n9, DE_CP0 + 13 * 4), b.x, b.y, b.z, n9_dreg(n9, DE_CP0 + 21 * 4));

    /* Drawn from the top down; of ends at the same height the second comes first. */
    if ((b.y < a.y) || ((b.y == a.y) && (signbit(b.y) ? !signbit(a.y) : !signbit(a.y)))) {
        n9_vtx_t c = a;

        a = b;
        b = c;
    }
    if (!(fabsf(a.x) <= 32767.0f) || !(fabsf(a.y) <= 32767.0f) || !(fabsf(b.x) <= 32767.0f) || !(fabsf(b.y) <= 32767.0f)) /* NaN too */
        return;
    n9_auth_values(&s, &a, va);
    n9_auth_values(&s, &b, vb);
    if (!s.auth) { /* else as the source format has them */
        n9_3d_colours(&s, &a, 1);
        n9_3d_colours(&s, &b, 1);
    }

    x0     = (int) floorf(a.x);
    y0     = (int) floorf(a.y);
    x1     = (int) floorf(b.x);
    y1     = (int) floorf(b.y);
    dx     = abs(x1 - x0);
    dy     = abs(y1 - y0);
    sx     = (x1 >= x0) ? 1 : -1;
    sy     = (y1 >= y0) ? 1 : -1;
    major  = (dx > dy) ? dx : dy;
    err    = -major;
    xs     = x0;
    ys     = y0;
    len    = fmaxf(fabsf(b.x - a.x), fabsf(b.y - a.y));
    xmajor = fabsf(b.x - a.x) >= fabsf(b.y - a.y);
    rec    = major ? (float) (1.0 / fmax(fabs((double) b.x - a.x), fabs((double) b.y - a.y))) : 0.0f;
    s.z64  = n9_3d_z64(n9, 0);

    /* The same arithmetic as in triangles, but the product is not rounded up in a
       colour. */
    memset(&t, 0, sizeof(t));
    t.on     = 1;
    t.narrow = s.ssize & 1;
    t.steep  = xmajor ? 0 : sx;
    for (int k = 0; k < NAVZ; k++) {
        const float d = n9_auth_fadd((float) vb[k], -(float) va[k]);

        t.ev[k] = n9_auth_fix(floor(va[k] * n9_auth_unit(&s, k)));
        t.dd[k] = n9_auth_fix(((k == AV_Z) ? (double) n9_auth_fmul(d, rec) : ((double) d * rec)) * n9_auth_unit(&s, k));
        if (k < NAV)
            t.d[k] = (uint32_t) t.dd[k];
    }

    n9->last_x = (uint16_t) (x1 * s.bpp) / s.bpp; /* bytes, without a sign */
    n9->last_y = y1;
    n9->moved  = 1;
    if (pat & 8)
        n9_3d_line_pattern_reset(n9);
    for (int i = 0; i <= major; i++) {
        int bit, minor = 0;

        if ((i == major) && major && (pat & 4))
            break; /* no last pixel */
        bit = n9_3d_line_pattern_bit(n9); /* moves on under solid lines too */
        if (bit || s.solid || !s.trnsp) { /* a 0 bit is BACK, or nothing */
            /* Values change with x or y, whichever is the longer way. */
            const int n  = xmajor ? abs(x0 - xs) : (y0 - ys);
            const int on = bit || s.solid;

            if (s.auth) {
                const uint32_t raw = n9_dreg(n9, on ? DE_FORE : DE_BACK);
                uint32_t       v[NAV];
                uint32_t       c   = on ? s.fore : s.back;
                const int      p   = on ? n9_auth_pattern(&s, x0, y0, &c) : 2;

                /* A 565 colour's top bit is alpha too: the alpha test sees it. */
                if ((p != 2 || !on) && (s.ssize == 3) && !(raw & 0x8000))
                    c &= 0xffffff;
                for (int k = 0; k < NAV; k++)
                    v[k] = (uint32_t) ((uint64_t) t.ev[k] + (uint64_t) t.dd[k] * (uint64_t) (int64_t) n);
                if (p)
                    n9_auth_pixel(&s, x0, y0, (uint64_t) t.ev[AV_Z] + (uint64_t) t.dd[AV_Z] * (uint64_t) (int64_t) n, v, &t, !i, c,
                                  (p == 1) && (s.c3d & 0x1000000) && !s.solid, 0);
            } else {
                const float f = (len > 0.0f) ? ((float) n / len) : 0.0f;
                float       col[4], spec[4];

                for (int k = 0; k < 4; k++) {
                    col[k]  = a.c[k] + (b.c[k] - a.c[k]) * f;
                    spec[k] = a.s[k] + (b.s[k] - a.s[k]) * f;
                }
                n9_3d_pixel(&s, x0, y0, a.z + (b.z - a.z) * f, on ? col : NULL, spec, 0, 0, 256);
            }
            /* CSTOP ends the line at its first clipped pixel. */
            if ((n9_dreg(n9, DE_CMD_CLP) & 4) && n9_3d_clipped(&s, x0, y0))
                return;
        }

        err += 2 * ((dx < dy) ? dx : dy);
        if ((err > 0) || (!err && (sx > 0))) {
            err -= 2 * major;
            minor = 1;
        }
        /* Every step in x and in y adds its own step in depth. */
        if ((dx >= dy) || minor) {
            x0 += sx;
            s.z64 += sx * n9_3d_z64(n9, 2);
        }
        if ((dx < dy) || minor) {
            y0 += sy;
            s.z64 += n9_3d_z64(n9, 4);
        }
    }
}

static void
n9_line3d(n9_3d_ctx_t *n9)
{
    n9_3d_t  s;
    n9_vtx_t a, b;
    float    dx, dy;
    int      n;

    if (n9->type == N9_T2R) {
        n9_s3_line3d(n9);
        return;
    }
    n9_3d_init(n9, &s);
    s.tex.on = 0;
    n9_3d_vtx(n9, 9, &a);
    n9_3d_vtx(n9, 17, &b);

    if (n9_do_log > 1)
        n9_log("N9: LINE_3D c3d %08X (%.2f,%.2f,%.4f,%08X) (%.2f,%.2f,%.4f,%08X)\n", s.c3d,
               a.x, a.y, a.z, n9_dreg(n9, DE_CP0 + 13 * 4), b.x, b.y, b.z, n9_dreg(n9, DE_CP0 + 21 * 4));

    n9_3d_colours(&s, &a, 1);
    n9_3d_colours(&s, &b, 1);
    dx = b.x - a.x;
    dy = b.y - a.y;
    n  = (int) ceilf(fmaxf(fabsf(dx), fabsf(dy)));
    if (n > 8192)
        return;
    for (int i = 0; i <= n; i++) {
        float t = n ? ((float) i / (float) n) : 0.0f;
        float col[4], spec[4];

        if ((i == n) && n && (n9_dreg(n9, DE_CMD_PAT) & 4))
            break; /* no last pixel */
        for (int k = 0; k < 4; k++) {
            col[k]  = a.c[k] + (b.c[k] - a.c[k]) * t;
            spec[k] = a.s[k] + (b.s[k] - a.s[k]) * t;
        }
        n9_3d_pixel(&s, (int) floorf(a.x + dx * t + 0.5f), (int) floorf(a.y + dy * t + 0.5f), a.z + (b.z - a.z) * t, col, spec, 0, 0, 256);
    }
}

/* The floating point colour registers: a vertex's A, R, G or B (0.0-1.0 taken
   as 0-255) into its colour parameter. */
void
n9_3d_fp_colour(n9_3d_ctx_t *n9, uint32_t off, uint32_t val)
{
    int      vtx  = (off - DE_FP_COL) >> 4;
    int      ch   = ((off - DE_FP_COL) >> 2) & 3; /* a r g b */
    uint32_t reg  = DE_CP0 + (5 + vtx * 8) * 4;
    float    f    = n9_f(val);
    int      c;
    int      sh   = 24 - ch * 8;
    static int logged;

    if (logged < 8) {
        logged++;
        n9_log("N9: FP colour v%i ch%i = %f\n", vtx, ch, f);
    }
    if (f <= 1.0f)
        f *= 255.0f;
    c = (int) (f + 0.5f);
    if (c < 0) c = 0;
    if (c > 255) c = 255;
    n9->dregs[reg >> 2] = (n9->dregs[reg >> 2] & ~(0xffu << sh)) | ((uint32_t) c << sh);
}

void
n9_3d_trian(n9_3d_ctx_t *c)
{
    n9_trian3d(c);
}

void
n9_3d_line(n9_3d_ctx_t *c)
{
    /* drawn at once: what is batched first */
    if (c->pending)
        n9_3d_flush(c, 1);
    n9_line3d(c);
}

/* ------------------------------------------------------------------------ */
/* The batch and the GPU lane ("Draw 3D on the host GPU (Vulkan)", or       */
/* N9_GPU=1).                                                               */
/*                                                                          */
/* With the lane open TRIAN_3D sets the triangle up on the CPU (n9_3d_init, */
/* n9_tri_setup) and records its rows' spans (n9_tri_span) instead of       */
/* shading them. A flush shades the batch on the GPU                        */
/* (vid_n9_i128_gpu.comp: the row and pixel code ported, the same bytes),   */
/* or serially on the CPU (n9_tri_row, as at once) where the GPU cannot.    */
/* The batch keeps the frame buffer ranges it reads and writes: colour and  */
/* Z (each with its origin, pitch and size) and textures. Anything else     */
/* that touches the frame buffer calls n9_3d_touch() first: a read of what  */
/* the batch writes, or a write to anything it uses, shades it and waits.   */
/* A flush at vertical blank only submits; the batch stays in flight (one   */
/* at most) until something meets it or the next one is submitted.         */
/* A triangle whose own ranges meet the batch's in a way the GPU's order   */
/* cannot keep (a texture the batch draws into, colour meeting Z, a buffer  */
/* drawn through another origin or pitch) flushes the batch first; one the */
/* lane cannot take at all (area patterns and stipple, buffers past the end */
/* of the frame buffer, misaligned or with rows that overlap) is drawn at  */
/* once on the CPU, logged by reason.                                       */
/* N9_3D_VERIFY=1 shades every GPU batch on the CPU too and compares.       */
/* ------------------------------------------------------------------------ */
#ifndef N9_GPU_HAVE_VULKAN

int
n9_3d_gpu_open(n9_3d_ctx_t *c, int gpu, uint8_t **vram, size_t vram_alloc)
{
    (void) vram;
    (void) vram_alloc;
    c->b = NULL;
    if (gpu || (getenv("N9_GPU") && (*getenv("N9_GPU") == '1')))
        n9_log("N9 GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return 0;
}

void
n9_3d_gpu_close(n9_3d_ctx_t *c)
{
    c->b = NULL;
}

void
n9_3d_flush(n9_3d_ctx_t *c, int wait)
{
    (void) c;
    (void) wait;
}

void
n9_3d_sync(n9_3d_ctx_t *c, uint32_t lo, uint32_t hi, int write)
{
    (void) c;
    (void) lo;
    (void) hi;
    (void) write;
}

static void
n9_3d_batch_add(n9_3d_ctx_t *n9, const n9_3d_t *s, const n9_tri_t *t)
{
    (void) n9;
    (void) s;
    (void) t;
}

static int
n9_3d_batch_takes(n9_3d_ctx_t *n9, const n9_3d_t *s, const n9_tri_t *t)
{
    (void) n9;
    (void) s;
    (void) t;
    return 0;
}

#else
#    include <beige/vid_n9_i128_vk.h>
#    include <beige/n9_i128_gpu_spv.h>

#    define N9B_STATES 128
#    define N9B_TRI_BITS 13
#    define N9B_TRIS   (1 << N9B_TRI_BITS)
#    define N9B_SPANS  (1 << 19)
#    define N9B_RNG    64
#    define N9B_ROWS   4096
#    define N9_LODT    (256 * 9) /* K = 1..2304: up to ten levels */

enum { RNG_COLOUR, RNG_Z, RNG_TEX };

/* Why a triangle or a batch went to the CPU */
enum {
    N9FB_PATTERN,  /* area pattern or stipple in 3D */
    N9FB_PASTVRAM, /* a buffer or texture past the end of the frame buffer (it wraps) */
    N9FB_ALIGN,    /* a colour or Z buffer not aligned to its pixel size */
    N9FB_PITCH,    /* rows that overlap (a pitch below the width drawn) */
    N9FB_SELF,     /* its colour meets its Z, or its texture its own output */
    N9FB_Z32,      /* the Series 3's 32-bit Z */
    N9FB_PZM,      /* authentic rendering: Z over W */
    N9FB_SUBMIT,   /* vkQueueSubmit failed */
    N9FB_COUNT
};
static const char *const n9fb_name[N9FB_COUNT] = {
    "area pattern or stipple", "a buffer or texture past the end of the frame buffer", "a buffer not aligned to its pixel size",
    "rows that overlap (pitch below the width)", "colour meets Z, or the texture is its own output", "32-bit Z", "Z over W", "vkQueueSubmit failed"
};

typedef struct n9_rng_t {
    uint32_t lo, hi; /* [lo, hi) */
    int      kind;   /* RNG_* */
    uint32_t org, pitch, size; /* colour and Z: how it is addressed */
} n9_rng_t;

typedef struct n9_span_t {
    int32_t y, xl, xr, tri;
} n9_span_t;

/* GPU records: state_t and tri_t in vid_n9_i128_gpu.comp */
typedef struct n9g_state_t {
    uint32_t c3d, tc, ac;
    int32_t  dsize, bpp, zbytes;
    float    zscale;
    int32_t  solid;
    uint32_t fore, back, fog, alpha;
    int32_t  rop, dmask, afog;
    uint32_t mask, dorg, dptch, zorg, zptch, yon, hith, glbc;
    int32_t  clp, tlx, tly, brx, bry;
    int32_t  t_on, t_bits, t_fmt, t_pal, t_lods, t_lw2, t_lh2;
    uint32_t t_org[10], t_pitch[10];
    uint32_t t_border;
    int32_t  t_clamp_u, t_clamp_v, t_border_sel, t_near_mag, t_near_min, t_mirror_u, t_mirror_v, t_key_on, t_key_out;
    uint32_t t_key_lo, t_key_hi;
    int32_t  uvs;
    int32_t  s3, fade;
    int32_t  auth, ssize;
    uint32_t amask;
    uint32_t pal[256];
} n9g_state_t;

typedef struct n9g_tri_t {
    int32_t st, rect, need_col, need_spec;
    float   area, ctr;
    float   vx[3], vy[3], edx[3], edy[3];
    int32_t etl[3];
    float   rx0, rx1;
    float   pl[36];
    int32_t  narrow, right; /* authentic rendering: n9_atri_t's */
    uint32_t d[NAV];
    uint32_t dz[2];
} n9g_tri_t;

_Static_assert(sizeof(n9g_state_t) == (73 + 256) * 4, "n9g_state_t layout");
_Static_assert(sizeof(n9g_tri_t) == 74 * 4, "n9g_tri_t layout");

typedef struct n9_3d_batch_t {
    /* gathering */
    n9_3d_t   *st;
    int        nst;
    n9_tri_t  *tri;
    int       *tri_st;
    int        ntri;
    n9_span_t *sp;
    int        nsp;
    n9_aspan_t *ex; /* authentic rendering: what a span starts with */
    int        nex;
    n9_rng_t   rng[N9B_RNG];
    int        nrng;
    /* in flight */
    int        inflight;
    n9_rng_t   frng[N9B_RNG];
    int        nfrng;
    /* the GPU */
    n9_vk_t vk;
    uint32_t    lodt[N9_LODT];
    uint32_t    row_count[N9B_ROWS], row_first[N9B_ROWS];
    VkBufferCopy up[N9B_RNG], down[N9B_RNG];
    int         verify;
    /* statistics */
    uint64_t batches, cpu_batches, tris, cpu_tris, spans, up_bytes, down_bytes, us_wait, v_flushes, v_bad;
    uint64_t fb[N9FB_COUNT];
} n9_3d_batch_t;

static void n9_gpu_wait(n9_3d_ctx_t *c);

static void
n9_3d_fallback(n9_3d_batch_t *b, int why)
{
    if (!b->fb[why]++)
        n9_vk_log("N9 GPU: to the CPU (first time): %s\n", n9fb_name[why]);
}

static inline int
n9_rng_meets(const n9_rng_t *r, uint32_t lo, uint32_t hi)
{
    return (lo < r->hi) && (hi > r->lo);
}

/* The LOD table: entry K-1 the smallest positive float (as its bits) whose
   floor(128 * log2f()) is at least K -- the CPU's log2f, so the GPU's K is
   the CPU's (n9_3d_lod: K >> 8 the level, K & 255 its fraction) as long as
   log2f does not decrease. */
static void
n9_gpu_lod_table(uint32_t *t)
{
    for (int k = 1; k <= N9_LODT; k++) {
        uint32_t lo = 0x3f800000u, hi = 0x7f800000u; /* 1.0: K 0; infinity: K past all */

        while (lo + 1 < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1);
            float    f;

            memcpy(&f, &mid, 4);
            if ((int) floorf(128.0f * log2f(f)) >= k)
                hi = mid;
            else
                lo = mid;
        }
        t[k - 1] = hi;
    }
}

/* The ranges the triangle uses; 0 (and why) when the lane cannot take it. */
static int
n9_tri_ranges(n9_3d_ctx_t *c, const n9_3d_t *s, const n9_tri_t *t, n9_rng_t *r, int *nr, int *why)
{
    uint64_t lo, hi;

    *nr = 0;
    if (s->pat) {
        *why = N9FB_PATTERN;
        return 0;
    }
    if (s->z32) {
        *why = N9FB_Z32;
        return 0;
    }
    if (s->auth && ((s->c3d & 9) == 9)) {
        *why = N9FB_PZM;
        return 0;
    }
    if ((t->minx > t->maxx) || (t->miny > t->maxy))
        return 1; /* nothing to draw */
    /* colour */
    if ((s->dorg % (uint32_t) s->bpp) || (s->dptch % (uint32_t) s->bpp)) {
        *why = N9FB_ALIGN;
        return 0;
    }
    if ((t->maxy > t->miny) && (s->dptch < (uint32_t) (t->maxx + 1) * (uint32_t) s->bpp)) {
        *why = N9FB_PITCH;
        return 0;
    }
    lo = (uint64_t) s->dorg + (uint64_t) t->miny * s->dptch + (uint64_t) t->minx * s->bpp;
    hi = (uint64_t) s->dorg + (uint64_t) t->maxy * s->dptch + (uint64_t) (t->maxx + 1) * s->bpp;
    if (hi > c->vram_size) {
        *why = N9FB_PASTVRAM;
        return 0;
    }
    r[*nr] = (n9_rng_t) { (uint32_t) lo, (uint32_t) hi, RNG_COLOUR, s->dorg, s->dptch, (uint32_t) s->bpp };
    (*nr)++;
    /* Z */
    if (s->c3d & 1) {
        if (s->zptch % (uint32_t) s->zbytes) {
            *why = N9FB_ALIGN;
            return 0;
        }
        if ((t->maxy > t->miny) && (s->zptch < (uint32_t) (t->maxx + 1) * (uint32_t) s->zbytes)) {
            *why = N9FB_PITCH;
            return 0;
        }
        lo = (uint64_t) s->zorg + (uint64_t) t->miny * s->zptch + (uint64_t) t->minx * s->zbytes;
        hi = (uint64_t) s->zorg + (uint64_t) t->maxy * s->zptch + (uint64_t) (t->maxx + 1) * s->zbytes;
        if (hi > c->vram_size) {
            *why = N9FB_PASTVRAM;
            return 0;
        }
        if (n9_rng_meets(&r[0], (uint32_t) lo, (uint32_t) hi)) {
            *why = N9FB_SELF;
            return 0;
        }
        r[*nr] = (n9_rng_t) { (uint32_t) lo, (uint32_t) hi, RNG_Z, s->zorg, s->zptch, (uint32_t) s->zbytes };
        (*nr)++;
    }
    /* texture levels */
    if (s->tex.on) {
        for (int i = 0; i < s->tex.lods; i++) {
            uint64_t w = 1u << ((s->tex.lw2 > i) ? (s->tex.lw2 - i) : 0);
            uint64_t h = 1u << ((s->tex.lh2 > i) ? (s->tex.lh2 - i) : 0);

            lo = s->tex.org[i];
            hi = lo + (h - 1) * s->tex.pitch[i] + ((w * (uint64_t) s->tex.bits + 7) >> 3);
            if (hi > c->vram_size) {
                *why = N9FB_PASTVRAM;
                return 0;
            }
            for (int k = 0; k < *nr; k++) {
                if ((r[k].kind != RNG_TEX) && n9_rng_meets(&r[k], (uint32_t) lo, (uint32_t) hi)) {
                    *why = N9FB_SELF;
                    return 0;
                }
            }
            r[*nr] = (n9_rng_t) { (uint32_t) lo, (uint32_t) hi, RNG_TEX, 0, 0, 0 };
            (*nr)++;
        }
    }
    return 1;
}

/* The batch's order cannot hold r beside what it has. */
static int
n9_batch_conflicts(const n9_3d_batch_t *b, const n9_rng_t *r)
{
    for (int i = 0; i < b->nrng; i++) {
        const n9_rng_t *o = &b->rng[i];

        if (!n9_rng_meets(o, r->lo, r->hi))
            continue;
        if ((o->kind == RNG_TEX) && (r->kind == RNG_TEX))
            continue;
        if ((o->kind == r->kind) && (o->org == r->org) && (o->pitch == r->pitch) && (o->size == r->size))
            continue; /* the same buffer: each pixel keeps its order */
        return 1;
    }
    return 0;
}

/* The batch's ranges never meet one another: a range of the same buffer
   near or across another is joined to it, and a joined range takes in any
   other it now reaches (so the upload and download copies never overlap,
   as vkCmdCopyBuffer requires, and the verifier reads each byte once). */
static int
n9_batch_add_rng(n9_3d_batch_t *b, const n9_rng_t *r)
{
    int j = -1;

    for (int i = 0; i < b->nrng; i++) {
        n9_rng_t *o = &b->rng[i];

        if ((o->kind == r->kind) && (o->org == r->org) && (o->pitch == r->pitch) && (o->size == r->size) &&
            (r->lo <= o->hi + 4096) && (r->hi + 4096 >= o->lo)) {
            o->lo = MIN(o->lo, r->lo);
            o->hi = MAX(o->hi, r->hi);
            j     = i;
            break;
        }
    }
    if (j < 0) {
        if (b->nrng >= N9B_RNG)
            return 0;
        b->rng[b->nrng++] = *r;
        return 1;
    }
    for (int again = 1; again;) {
        again = 0;
        for (int i = 0; i < b->nrng; i++) {
            n9_rng_t *o = &b->rng[i], *g = &b->rng[j];

            if ((i == j) || (o->kind != g->kind) || (o->org != g->org) || (o->pitch != g->pitch) || (o->size != g->size) ||
                (o->lo > g->hi + 4096) || (o->hi + 4096 < g->lo))
                continue;
            g->lo = MIN(g->lo, o->lo);
            g->hi = MAX(g->hi, o->hi);
            b->rng[i] = b->rng[--b->nrng];
            if (j == b->nrng)
                j = i;
            again = 1;
            break;
        }
    }
    return 1;
}

static int
n9_3d_batch_takes(n9_3d_ctx_t *c, const n9_3d_t *s, const n9_tri_t *t)
{
    n9_3d_batch_t *b = c->b;
    n9_rng_t       r[3 + 10];
    int            nr, why = 0;
    int            rows = t->maxy - t->miny + 1;

    if (!n9_tri_ranges(c, s, t, r, &nr, &why)) {
        n9_3d_fallback(b, why);
        b->cpu_tris++;
        /* drawn at once on the CPU: everything before it first */
        if (c->pending)
            n9_3d_flush(c, 1);
        return 0;
    }
    for (int i = 0; (i < nr) && b->ntri; i++) {
        if (n9_batch_conflicts(b, &r[i])) {
            n9_3d_flush(c, 0);
            break;
        }
    }
    if (b->ntri && (((b->nst + 1) > N9B_STATES) || ((b->ntri + 1) > N9B_TRIS) || ((b->nsp + b->nex * 4 + rows * (s->auth ? 5 : 1)) > N9B_SPANS) ||
                    ((b->nrng + nr) > N9B_RNG)))
        n9_3d_flush(c, 0);
    /* a batch in flight using what the triangle reads or writes: done first
       (the next submit would wait for it anyway) */
    if (b->inflight) {
        for (int i = 0; i < nr; i++) {
            for (int k = 0; k < b->nfrng; k++) {
                if (n9_rng_meets(&b->frng[k], r[i].lo, r[i].hi)) {
                    n9_gpu_wait(c);
                    goto added;
                }
            }
        }
    }
added:
    for (int i = 0; i < nr; i++)
        n9_batch_add_rng(b, &r[i]);
    return 1;
}

static void
n9_3d_batch_add(n9_3d_ctx_t *c, const n9_3d_t *s, const n9_tri_t *t)
{
    n9_3d_batch_t *b = c->b;
    int            ti;

    if (!b->nst || memcmp(&b->st[b->nst - 1], s, sizeof(n9_3d_t)))
        b->st[b->nst++] = *s;
    ti            = b->ntri++;
    b->tri[ti]    = *t;
    b->tri_st[ti] = b->nst - 1;
    for (int y = t->miny; y <= t->maxy; y++) {
        int xl, xr;

        n9_tri_span(t, y, &xl, &xr);
        if (xl > xr)
            continue;
        if (s->auth) {
            /* its start values' place above the triangle's number */
            n9_auth_span(t, y, xl, &b->ex[b->nex]);
            b->sp[b->nsp++] = (n9_span_t) { y, xl, xr, (int32_t) ((uint32_t) ti | ((uint32_t) b->nex++ << N9B_TRI_BITS)) };
        } else
            b->sp[b->nsp++] = (n9_span_t) { y, xl, xr, ti };
    }
    b->tris++;
    c->pending = 1;
}

/* The batch on the CPU, as it would have been drawn at once. */
static void
n9_batch_cpu(n9_3d_ctx_t *c)
{
    n9_3d_batch_t *b = c->b;

    for (int i = 0; i < b->nsp; i++) {
        const n9_span_t *sp = &b->sp[i];

        const int        ti = sp->tri & (N9B_TRIS - 1);

        n9_tri_row(c, &b->st[b->tri_st[ti]], &b->tri[ti], sp->y, sp->xl, sp->xr);
    }
}

static void
n9_gpu_pack_state(n9g_state_t *o, const n9_3d_t *s, int s3)
{
    memset(o, 0, sizeof(*o));
    o->c3d    = s->c3d;
    o->tc     = s->tc;
    o->ac     = s->ac;
    o->dsize  = s->dsize;
    o->bpp    = s->bpp;
    o->zbytes = s->zbytes;
    o->zscale = s->zscale;
    o->solid  = s->solid;
    o->fore   = s->fore;
    o->back   = s->back;
    o->fog    = s->fog;
    o->alpha  = s->alpha;
    o->rop    = s->rop;
    o->dmask  = s->dmask;
    o->afog   = s->afog;
    o->mask   = s->mask;
    o->dorg   = s->dorg;
    o->dptch  = s->dptch;
    o->zorg   = s->zorg;
    o->zptch  = s->zptch;
    o->yon    = s->yon;
    o->hith   = s->hith;
    o->glbc   = s->glbc;
    o->clp    = s->clp;
    o->tlx    = s->tlx;
    o->tly    = s->tly;
    o->brx    = s->brx;
    o->bry    = s->bry;
    o->t_on   = s->tex.on;
    o->t_bits = s->tex.bits;
    o->t_fmt  = s->tex.fmt;
    o->t_pal  = s->tex.pal;
    o->t_lods = s->tex.lods;
    o->t_lw2  = s->tex.lw2;
    o->t_lh2  = s->tex.lh2;
    for (int i = 0; i < 10; i++) {
        o->t_org[i]   = s->tex.org[i];
        o->t_pitch[i] = s->tex.pitch[i];
    }
    o->t_border     = s->tex.border;
    o->t_clamp_u    = s->tex.clamp_u;
    o->t_clamp_v    = s->tex.clamp_v;
    o->t_border_sel = s->tex.border_sel;
    o->t_near_mag   = s->tex.near_mag;
    o->t_near_min   = s->tex.near_min;
    o->t_mirror_u   = s->tex.mirror_u;
    o->t_mirror_v   = s->tex.mirror_v;
    o->t_key_on     = s->tex.key_on;
    o->t_key_out    = s->tex.key_out;
    o->t_key_lo     = s->tex.key_lo;
    o->t_key_hi     = s->tex.key_hi;
    o->uvs          = s->uvs;
    o->s3           = s3;
    o->fade         = s->fade;
    o->auth         = s->auth;
    o->ssize        = s->ssize;
    o->amask        = s->amask;
    if (s->tex.on && s->tex.pal)
        memcpy(o->pal, s->tex.palette, sizeof(o->pal));
}

static void
n9_gpu_pack_tri(n9g_tri_t *o, const n9_tri_t *t, int st)
{
    const n9_plane_t *p[12] = { &t->pz, &t->pc[0], &t->pc[1], &t->pc[2], &t->pc[3], &t->ps[0], &t->ps[1], &t->ps[2], &t->ps[3],
                                &t->pu, &t->pv, &t->pw };

    o->st        = st;
    o->rect      = t->rect;
    o->need_col  = t->need_col;
    o->need_spec = t->need_spec;
    o->area      = t->area;
    o->ctr       = t->ctr;
    for (int e = 0; e < 3; e++) {
        o->vx[e]  = t->vx[e];
        o->vy[e]  = t->vy[e];
        o->edx[e] = t->edx[e];
        o->edy[e] = t->edy[e];
        o->etl[e] = t->etl[e];
    }
    o->rx0 = t->rx0;
    o->rx1 = t->rx1;
    for (int i = 0; i < 12; i++) {
        o->pl[i * 3]     = p[i]->a;
        o->pl[i * 3 + 1] = p[i]->b;
        o->pl[i * 3 + 2] = p[i]->c;
    }
    o->narrow = t->au.narrow;
    o->right  = t->au.right;
    o->dz[0]  = (uint32_t) t->au.dd[AV_Z];
    o->dz[1]  = (uint32_t) ((uint64_t) t->au.dd[AV_Z] >> 32);
    memcpy(o->d, t->au.d, sizeof(o->d));
}

/* The batch in flight done: its bytes back in the frame buffer. */
static void
n9_gpu_wait(n9_3d_ctx_t *c)
{
    n9_3d_batch_t *b = c->b;
    uint64_t       t0;

    if (!b->inflight)
        return;
    t0 = n9_vk_now_us();
    b->vk.vkWaitForFences(b->vk.dev, 1, &b->vk.slot[0].fence, VK_TRUE, UINT64_MAX);
    b->us_wait += n9_vk_now_us() - t0;
    for (int i = 0; i < b->nfrng; i++) {
        const n9_rng_t *r = &b->frng[i];

        if (r->kind == RNG_TEX)
            continue;
        if (!b->vk.vram_import)
            memcpy(c->vram + r->lo, (uint8_t *) b->vk.b[N9_VK_B_VSTAGE].map + r->lo, r->hi - r->lo);
        if (c->core) {
            /* The core's change buckets are 1 KB or more (1024 of them over 1 MB and up). */
            for (uint32_t a = r->lo & ~0x3ffu; a < r->hi; a += 0x400)
                c->mark(c->core, a & c->vram_mask);
        } else if (c->changedvram) {
            for (uint32_t pg = r->lo >> 12; pg <= ((r->hi - 1) >> 12); pg++)
                c->changedvram[pg] = c->framecount;
        }
        b->down_bytes += r->hi - r->lo;
    }
    b->inflight = 0;
    b->nfrng    = 0;
    c->pending  = (b->ntri != 0);
}

/* Submits the batch to the GPU (1), or 0 when it cannot. */
static int
n9_gpu_submit(n9_3d_ctx_t *c)
{
    n9_3d_batch_t    *b  = c->b;
    n9_vk_slot_t *sl = &b->vk.slot[0];
    n9g_state_t      *gs = (n9g_state_t *) sl->rech[N9_VK_R_STATES].map;
    n9g_tri_t        *gt = (n9g_tri_t *) sl->rech[N9_VK_R_TRIS].map;
    n9_span_t        *gsp = (n9_span_t *) sl->rech[N9_VK_R_SPANS].map;
    uint32_t         *gr  = (uint32_t *) sl->rech[N9_VK_R_ROWS].map;
    uint8_t          *stage = (uint8_t *) b->vk.b[N9_VK_B_VSTAGE].map;
    VkCommandBuffer   cb  = sl->cb;
    uint32_t          nrows = 0, at = 0, pc[3];
    int               xmax = 0, chunks, nup = 0, ndown = 0;

    n9_gpu_wait(c);
    for (int i = 0; i < b->nst; i++)
        n9_gpu_pack_state(&gs[i], &b->st[i], c->type == N9_T2R);
    for (int i = 0; i < b->ntri; i++)
        n9_gpu_pack_tri(&gt[i], &b->tri[i], b->tri_st[i]);

    /* the spans grouped by row, each row in submission order */
    memset(b->row_count, 0, sizeof(b->row_count));
    for (int i = 0; i < b->nsp; i++)
        b->row_count[b->sp[i].y]++;
    for (int y = 0; y < N9B_ROWS; y++) {
        b->row_first[y] = at;
        if (b->row_count[y]) {
            gr[nrows * 2]     = at;
            gr[nrows * 2 + 1] = b->row_count[y];
            nrows++;
        }
        at += b->row_count[y];
    }
    for (int i = 0; i < b->nsp; i++) {
        gsp[b->row_first[b->sp[i].y]++] = b->sp[i];
        if ((b->sp[i].xr + 1) > xmax)
            xmax = b->sp[i].xr + 1;
    }
    if (b->nex)
        memcpy(&gsp[b->nsp], b->ex, sizeof(n9_aspan_t) * b->nex); /* after the spans */
    chunks = (xmax + 63) / 64;
    if (!nrows || (chunks <= 0))
        return 0;

    /* every range in (no dirty tracking: the frame buffer is small), the
       colour and Z ranges out */
    for (int i = 0; i < b->nrng; i++) {
        const n9_rng_t *r = &b->rng[i];

        if (!b->vk.vram_import)
            memcpy(stage + r->lo, c->vram + r->lo, r->hi - r->lo);
        b->up[nup++] = (VkBufferCopy) { r->lo, r->lo, r->hi - r->lo };
        b->up_bytes += r->hi - r->lo;
        if (r->kind != RNG_TEX)
            b->down[ndown++] = (VkBufferCopy) { r->lo, r->lo, r->hi - r->lo };
    }
    memcpy(b->vk.b[N9_VK_B_TSTAGE].map, b->lodt, sizeof(b->lodt));

    {
        VkCommandBufferBeginInfo bi    = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si    = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             lc    = { 0, 0, sizeof(b->lodt) };
        VkBufferCopy             rc[4] = {
            { 0, 0, sizeof(n9g_state_t) * b->nst },
            { 0, 0, sizeof(n9g_tri_t) * b->ntri },
            { 0, 0, sizeof(n9_span_t) * b->nsp + sizeof(n9_aspan_t) * b->nex },
            { 0, 0, sizeof(uint32_t) * 2 * nrows }
        };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        b->vk.vkResetCommandBuffer(cb, 0);
        b->vk.vkBeginCommandBuffer(cb, &bi);
        b->vk.vkCmdCopyBuffer(cb, b->vk.b[N9_VK_B_VSTAGE].buf, b->vk.b[N9_VK_B_VRAM].buf, nup, b->up);
        b->vk.vkCmdCopyBuffer(cb, b->vk.b[N9_VK_B_TSTAGE].buf, b->vk.b[N9_VK_B_TEX].buf, 1, &lc);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                b->vk.vkCmdCopyBuffer(cb, sl->rech[i].buf, sl->rec[i].buf, 1, &rc[i]);
        n9_vk_barrier(&b->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        b->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, b->vk.pl, 0, 1, &sl->dset, 0, NULL);
        b->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, b->vk.pipe);
        pc[0] = nrows;
        pc[1] = c->vram_mask;
        pc[2] = (uint32_t) b->nsp;
        b->vk.vkCmdPushConstants(cb, b->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        b->vk.vkCmdDispatch(cb, nrows, (uint32_t) chunks, 1);
        n9_vk_barrier(&b->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        if (ndown)
            b->vk.vkCmdCopyBuffer(cb, b->vk.b[N9_VK_B_VRAM].buf, b->vk.b[N9_VK_B_VSTAGE].buf, ndown, b->down);
        n9_vk_barrier(&b->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        b->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        b->vk.vkResetFences(b->vk.dev, 1, &sl->fence);
        if (b->vk.vkQueueSubmit(b->vk.queue, 1, &si, sl->fence) != VK_SUCCESS) {
            n9_3d_fallback(b, N9FB_SUBMIT);
            return 0;
        }
    }
    b->inflight = 1;
    b->nfrng    = b->nrng;
    memcpy(b->frng, b->rng, sizeof(n9_rng_t) * b->nrng);
    b->batches++;
    b->spans += b->nsp;
    return 1;
}

/* N9_3D_VERIFY=1: the GPU's bytes against the serial CPU's, which are kept. */
static void
n9_gpu_verify(n9_3d_ctx_t *c)
{
    n9_3d_batch_t *b = c->b;
    size_t         len = 0, o;
    uint8_t       *pre, *gpu;
    int            ok;

    n9_gpu_wait(c);
    for (int i = 0; i < b->nrng; i++)
        if (b->rng[i].kind != RNG_TEX)
            len += b->rng[i].hi - b->rng[i].lo;
    pre = (uint8_t *) malloc(len ? len : 1);
    gpu = (uint8_t *) malloc(len ? len : 1);
    if (!pre || !gpu) {
        free(pre);
        free(gpu);
        if (!n9_gpu_submit(c))
            n9_batch_cpu(c);
        return;
    }
    o = 0;
    for (int i = 0; i < b->nrng; i++)
        if (b->rng[i].kind != RNG_TEX) {
            memcpy(pre + o, c->vram + b->rng[i].lo, b->rng[i].hi - b->rng[i].lo);
            o += b->rng[i].hi - b->rng[i].lo;
        }
    ok = n9_gpu_submit(c);
    n9_gpu_wait(c);
    o = 0;
    for (int i = 0; i < b->nrng; i++)
        if (b->rng[i].kind != RNG_TEX) {
            size_t n = b->rng[i].hi - b->rng[i].lo;

            memcpy(gpu + o, c->vram + b->rng[i].lo, n);
            o += n;
        }
    o = 0; /* restored only once every range is read (they never meet, but be safe) */
    for (int i = 0; i < b->nrng; i++)
        if (b->rng[i].kind != RNG_TEX) {
            size_t n = b->rng[i].hi - b->rng[i].lo;

            memcpy(c->vram + b->rng[i].lo, pre + o, n);
            o += n;
        }
    n9_batch_cpu(c);
    if (ok) {
        size_t bad = 0, first = 0, first_o = 0;

        o = 0;
        for (int i = 0; i < b->nrng; i++)
            if (b->rng[i].kind != RNG_TEX) {
                for (uint32_t a = b->rng[i].lo; a < b->rng[i].hi; a++, o++) {
                    if (gpu[o] != c->vram[a]) {
                        if (!bad) {
                            first   = a;
                            first_o = o;
                        }
                        bad++;
                    }
                }
            }
        b->v_flushes++;
        if (bad) {
            b->v_bad++;
            if (b->v_bad <= 32)
            {
                n9_vk_log("N9 3D verify (GPU): flush %llu: %u of %u bytes differ (first at %06X: GPU %02X, CPU %02X, before %02X), %d triangles, %d states, %d ranges\n",
                           (unsigned long long) b->v_flushes, (unsigned) bad, (unsigned) len, (unsigned) first,
                           gpu[first_o], c->vram[first], pre[first_o], b->ntri, b->nst, b->nrng);
                for (int i = 0; i < b->nrng; i++)
                    n9_vk_log("  range %d: %06X-%06X kind %d org %06X pitch %u size %u\n", i, b->rng[i].lo, b->rng[i].hi, b->rng[i].kind,
                              b->rng[i].org, b->rng[i].pitch, b->rng[i].size);
            }
        }
        if (!(b->v_flushes & 1023) || (bad && (b->v_bad <= 32)))
            n9_vk_log("N9 3D verify (GPU): %llu flushes compared, %llu differed\n", (unsigned long long) b->v_flushes,
                       (unsigned long long) b->v_bad);
    }
    free(pre);
    free(gpu);
}

void
n9_3d_flush(n9_3d_ctx_t *c, int wait)
{
    n9_3d_batch_t *b = c->b;

    if (!b)
        return;
    if (b->ntri) {
        if (!b->nsp)
            ; /* nothing covered a pixel */
        else if (b->verify)
            n9_gpu_verify(c);
        else if (!n9_gpu_submit(c)) {
            b->cpu_batches++;
            n9_batch_cpu(c);
        }
        b->nst = b->ntri = b->nsp = b->nex = b->nrng = 0;
    }
    if (wait)
        n9_gpu_wait(c);
    c->pending = b->inflight;
}

void
n9_3d_sync(n9_3d_ctx_t *c, uint32_t lo, uint32_t hi, int write)
{
    n9_3d_batch_t *b = c->b;

    if (!b)
        return;
    {
        uint32_t len = hi - lo;

        lo &= c->vram_mask;
        hi = lo + len;
    }
    for (int i = 0; b->ntri && (i < b->nrng); i++) {
        if ((write || (b->rng[i].kind != RNG_TEX)) && n9_rng_meets(&b->rng[i], lo, hi)) {
            n9_3d_flush(c, 0);
            break;
        }
    }
    for (int i = 0; b->inflight && (i < b->nfrng); i++) {
        if ((write || (b->frng[i].kind != RNG_TEX)) && n9_rng_meets(&b->frng[i], lo, hi)) {
            n9_gpu_wait(c);
            break;
        }
    }
    c->pending = b->inflight || b->ntri;
}

int
n9_3d_gpu_open(n9_3d_ctx_t *c, int gpu, uint8_t **vram, size_t vram_alloc)
{
    n9_3d_batch_t *b;
    const char    *v = getenv("N9_3D_VERIFY");

    c->b = NULL;
    if (!gpu && !(getenv("N9_GPU") && (*getenv("N9_GPU") == '1')))
        return 0;
    b = (n9_3d_batch_t *) calloc(1, sizeof(n9_3d_batch_t));
    if (!b)
        return 0;
    b->st     = (n9_3d_t *) calloc(N9B_STATES, sizeof(n9_3d_t));
    b->tri    = (n9_tri_t *) calloc(N9B_TRIS, sizeof(n9_tri_t));
    b->tri_st = (int *) calloc(N9B_TRIS, sizeof(int));
    b->sp     = (n9_span_t *) calloc(N9B_SPANS, sizeof(n9_span_t));
    if (c->authentic)
        b->ex = (n9_aspan_t *) calloc(N9B_SPANS / 4, sizeof(n9_aspan_t));
    if (b->st && b->tri && b->tri_st && b->sp && (b->ex || !c->authentic)) {
        const n9_vk_desc_t d = {
            .tag        = "N9 GPU",
            .app_name   = "Beige Number Nine Imagine 128",
            .vram_size  = c->vram_size,
            .tex_arena  = sizeof(b->lodt),
            .rec_size   = { sizeof(n9g_state_t) * N9B_STATES, sizeof(n9g_tri_t) * N9B_TRIS, sizeof(n9_span_t) * N9B_SPANS,
                            sizeof(uint32_t) * 2 * N9B_ROWS },
            .spv        = (const uint32_t *) n9_gpu_spv,
            .spv_size   = sizeof(n9_gpu_spv),
            .queries    = 0,
            .slots      = 1,
            .push_size  = 12,
            .vram       = vram,
            .vram_alloc = vram_alloc
        };

        if (n9_vk_open(&b->vk, &d)) {
            n9_gpu_lod_table(b->lodt);
            b->verify = v && (*v == '1');
            c->b      = b;
            if (vram)
                c->vram = *vram;
            n9_vk_log("N9 GPU: 3D on the host GPU%s%s\n", b->vk.vram_import ? ", frame buffer imported" : "",
                       b->verify ? ", every batch verified against the CPU (N9_3D_VERIFY)" : "");
            return 1;
        }
    }
    free(b->st);
    free(b->tri);
    free(b->tri_st);
    free(b->sp);
    free(b->ex);
    free(b);
    return 0;
}

void
n9_3d_gpu_close(n9_3d_ctx_t *c)
{
    n9_3d_batch_t *b = c->b;

    if (!b)
        return;
    n9_3d_flush(c, 1);
    n9_vk_log("N9 GPU: %llu batches on the GPU, %llu on the CPU; %llu triangles batched, %llu drawn at once on the CPU; "
               "%llu spans; %llu KB up, %llu KB down, waiting %llu us\n",
               (unsigned long long) b->batches, (unsigned long long) b->cpu_batches, (unsigned long long) b->tris,
               (unsigned long long) b->cpu_tris, (unsigned long long) b->spans, (unsigned long long) (b->up_bytes >> 10),
               (unsigned long long) (b->down_bytes >> 10), (unsigned long long) b->us_wait);
    for (int i = 0; i < N9FB_COUNT; i++)
        if (b->fb[i])
            n9_vk_log("N9 GPU: %llu to the CPU: %s\n", (unsigned long long) b->fb[i], n9fb_name[i]);
    if (b->verify)
        n9_vk_log("N9 3D verify (GPU): %llu flushes compared, %llu differed\n", (unsigned long long) b->v_flushes,
                   (unsigned long long) b->v_bad);
    n9_vk_close(&b->vk);
    c->b       = NULL;
    c->pending = 0;
    free(b->st);
    free(b->tri);
    free(b->tri_st);
    free(b->sp);
    free(b->ex);
    free(b);
}

#endif
