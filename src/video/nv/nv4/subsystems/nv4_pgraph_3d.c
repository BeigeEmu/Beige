/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NVIDIA RIVA TNT / TNT2 -- PGRAPH Direct3D classes.
 *
 *          The DX5 textured triangle (0x54) and the DX6 multitexture
 *          triangle (0x55): transformed and lit vertices, state, and
 *          DrawPrimitive words naming two triangles by vertex index.
 *
 *          The work is split the way the Rage 128's is, so the per-pixel
 *          part can later run on worker threads or a GPU kernel:
 *
 *            state    Methods set per-channel raw state. Before a triangle
 *                     it is derived into a draw state: resolved surfaces,
 *                     clip, texture levels and modes. Draw states are
 *                     immutable once made; a triangle names the one it was
 *                     submitted under.
 *            setup    On the submitting thread: vertices snapped to the
 *                     chip's 12.4 fixed point, culled, cut into one span
 *                     per row with exact integer edge functions (top-left
 *                     rule), attributes turned into plane equations.
 *            shading  Per span, at flush: texture fetch, texture blend or
 *                     combiners, specular, fog, alpha test, stencil, depth,
 *                     framebuffer blend, dither, write masks.
 *
 *          A batch is flushed before anything that must see its pixels:
 *          another class's method, a notifier, CPU access (linear or the
 *          VGA window) to bytes it draws into or samples, the start of
 *          vertical blank (so a frame is on screen by the next one), a
 *          full batch. With the GPU lane a flush only submits; nv4_3d_sync
 *          also waits for the pixels, for the classes that touch VRAM
 *          themselves, the framebuffer windows and the 2D classes wait
 *          only for batches whose rows they reach (nv4_3d_touch), and
 *          vertical blank waits when the batch draws into the displayed
 *          bytes. Not when the FIFO runs dry: the driver moves PUT every
 *          few triangles, and small batches cost the GPU lane a dispatch
 *          each.
 *
 *          With the "Render threads" option above 1 a flush shades on
 *          worker threads. Every worker walks the whole span list in
 *          submission order and shades only the rows it owns (y mod n),
 *          so no two threads write the same bytes and each pixel sees
 *          the writes in the serial order: the output is bit-exact with
 *          one thread. That holds while every row of the batch maps to
 *          its own bytes, so a batch is flushed first when the render
 *          target's layout changes or a texture would read bytes the
 *          batch has written, and a batch whose surfaces alias rows
 *          (zero pitch, depth rows narrower than color rows, a swizzled
 *          target) is shaded serially. The GPU lane (nv4_pgraph_3d_gpu.c)
 *          takes a batch under the same rules, one workgroup per row,
 *          and one whose rows alias as a single workgroup walking its
 *          spans in submission order (else the CPU). NV4_3D_VERIFY=1
 *          in the environment shades every parallel batch twice, in
 *          parallel and serially, and logs any byte that differs.
 *
 *          Method layouts follow envytools (hwtest pgraph_class_d3d56;
 *          MIT) and the public nv32 class definitions; the per-pixel
 *          arithmetic follows Direct3D's definitions of each operation,
 *          as the chip's own is not documented.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stddef.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/agpgart.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/nv/vid_nv4.h>

#define GR(a) NV4_GR(nv4, a)

#include "nv4_pgraph_3d.h"

/* ------------------------------------------------------------------ */
/* Small helpers.                                                      */
/* ------------------------------------------------------------------ */
static float
f32(uint32_t v)
{
    union {
        uint32_t u;
        float    f;
    } c = { v };

    return c.f;
}

static int
clamp255(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

/* Float to int truncating, out of range (and NaN) giving INT_MIN as
   x86 does; the GPU kernel defines it the same way. */
static int
nv4_f2i(float f)
{
    return ((f > -2147483648.0f) && (f < 2147483648.0f)) ? (int) f : INT32_MIN;
}

static int
mul8(int a, int b)
{
    int t = a * b + 0x80;

    return (t + (t >> 8)) >> 8;
}

static int
bpp_of(int sfmt)
{
    if (sfmt >= 2 && sfmt <= 6)
        return 2;
    if (sfmt >= 7 && sfmt <= 0xd)
        return 4;
    return (sfmt == 1) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* Draw state.                                                         */
/* ------------------------------------------------------------------ */
static void
nv4_3d_tex_setup(nv4_t *nv4, nv4_3d_tex_t *t, uint32_t fmt, uint32_t filt, uint32_t off, int dx6)
{
    static const int bpps[8] = { 0, 1, 2, 2, 2, 2, 4, 4 };
    int              dmasel  = fmt & (dx6 ? 0xf : 0x3);
    uint32_t         lo      = 0;

    memset(t, 0, sizeof(*t));
    t->fmt = (fmt >> 8) & 0xf;
    if ((t->fmt < 1) || (t->fmt > 7))
        return;
    t->bpp    = bpps[t->fmt];
    t->dma    = (dmasel == 2) ? (GR(NV4_PGRAPH_CTX_SWITCH3) >> 16) : (GR(NV4_PGRAPH_CTX_SWITCH3) & 0xffff);
    t->offset = off;
    t->wlog   = (fmt >> 16) & 0xf;
    t->hlog   = (fmt >> 20) & 0xf;
    t->levels = (fmt >> 12) & 0xf;
    if (t->wlog > 11)
        t->wlog = 11;
    if (t->hlog > 11)
        t->hlog = 11;
    if (!t->levels)
        t->levels = 1;
    if (t->levels > 12)
        t->levels = 12;
    for (int l = 0; l < t->levels; l++) {
        int wl = t->wlog - l;
        int hl = t->hlog - l;

        t->level_off[l] = lo;
        lo += (uint32_t) t->bpp << (((wl > 0) ? wl : 0) + ((hl > 0) ? hl : 0));
    }
    t->size     = lo;
    t->wrap_u   = (fmt >> 24) & 7;
    t->wrap_v   = (fmt >> 28) & 7;
    /* ORIGIN_FOH: CORNER (2) puts a texel's origin at its corner, so
       its center is at +0.5 and bilinear filtering steps back half a
       texel; NVIDIA's D3D driver (by default) and OpenGL ICD both use
       CORNER and expect the APIs' texel centers. CENTER (1) samples
       from the texel origin as is. */
    t->center   = ((fmt >> 6) & 3) != 1;
    t->ckey     = !dx6 && ((fmt >> 2) & 3) == 1;
    t->min      = (filt >> 24) & 7;
    /* As in envytools: 4 is bilinear in the nearest level, 5 point samples of two levels; nv4_sample
       has them the other way round */
    if ((t->min == 4) || (t->min == 5))
        t->min ^= 1;
    t->mag      = (filt >> 28) & 7;
    t->lod_bias = (float) (int8_t) (filt >> 16) / 8.0f;
    /* The nearest level is the whole part of the level of detail; the rounding is left to the driver.
       Inferred from the drivers: Direct3D (5.32, 21.83, 61.76) and OpenGL (61.76) add a bias of half
       a level (04h) with the two filters that take one level, and none with the two that mix levels.
       OpenGL in 5.32 and 21.83 sends no bias, so its levels change half a level late here. */
    t->mip_round = 0.0f;
    t->on       = t->dma != 0;
}

/* Does the DX6 combiner setup read texture <n>? */
static int
nv4_3d_comb_uses(const nv4_3d_state_t *s, int n)
{
    for (int st = 0; st < 2; st++)
        for (int a = 0; a < 4; a++) {
            int sa = (s->comb_a[st] >> (a * 8 + 2)) & ((a == 3) ? 7 : 0x3f);
            int sc = (s->comb_c[st] >> (a * 8 + 2)) & ((a == 3) ? 7 : 0x3f);

            if ((sa == 5 + n) || (sc == 5 + n))
                return 1;
        }
    return 0;
}

/* Do two VRAM byte ranges meet? */
static int
nv4_3d_meets(uint32_t lo0, uint32_t hi0, uint32_t lo1, uint32_t hi1)
{
    return (lo0 <= hi1) && (lo1 <= hi0);
}

/* Would texture <t> read VRAM the batch has written? */
static int
nv4_3d_tex_hazard(nv4_t *nv4, const nv4_3d_batch_t *b, const nv4_3d_tex_t *t)
{
    if (!t->on || !t->size || !b->nregions)
        return 0;
    if (t->size > 0x400000 || (uint64_t) t->offset + t->size > 0x100000000ull)
        return 1;
    /* Walk only the texture's bytes, split at the DMA window's adjusted
       page boundaries. Offset-aligned pages can miss a noncontiguous PTE. */
    for (uint32_t done = 0; done < t->size;) {
        uint32_t off = t->offset + done;
        uint32_t chunk = nv4_dma_page_left(nv4, t->dma, off);
        uint32_t a;
        int target;

        if (chunk > t->size - done)
            chunk = t->size - done;
        if ((nv4_dma_translate(nv4, t->dma, off, 0, &a, &target) == NV4_DMA_OK) && !target) {
            a &= nv4->vram_mask;
            if ((uint64_t) a + chunk > (uint64_t) nv4->vram_mask + 1)
                return 1;
            for (int r = 0; r < b->nregions; r++)
                if ((b->regions[r].wlo <= b->regions[r].whi)
                    && nv4_3d_meets(a, a + chunk - 1, b->regions[r].wlo, b->regions[r].whi))
                    return 1;
        }
        done += chunk;
    }
    return 0;
}

/* Widen lo..hi to the VRAM bytes texture <t> reads; set *bus when it
   reads (or may read) system memory. Keep mapping bounded to its mip chain. */
static void
nv4_3d_tex_range(nv4_t *nv4, const nv4_3d_tex_t *t, uint32_t *lo, uint32_t *hi, int *bus)
{
    if (!t->on || !t->size)
        return;
    if (t->size > 0x400000 || (uint64_t) t->offset + t->size > 0x100000000ull) {
        *lo = 0;
        *hi = 0xffffffff;
        *bus = 1;
        return;
    }
    for (uint32_t done = 0; done < t->size;) {
        uint32_t off = t->offset + done;
        uint32_t chunk = nv4_dma_page_left(nv4, t->dma, off);
        uint32_t a;
        int target;

        if (chunk > t->size - done)
            chunk = t->size - done;
        if (nv4_dma_translate(nv4, t->dma, off, 0, &a, &target) != NV4_DMA_OK || target)
            *bus = 1;
        else {
            uint32_t end;
            a &= nv4->vram_mask;
            end = a + chunk - 1;
            if ((uint64_t) a + chunk > (uint64_t) nv4->vram_mask + 1) {
                a = 0;
                end = nv4->vram_mask;
            }
            if (a < *lo)
                *lo = a;
            if (end > *hi)
                *hi = end;
        }
        done += chunk;
    }
}

/* The bytes a state can reach through layout base/pitch: its clip's
   rows, or at least one row's pixels. */
static void
nv4_3d_reach(const nv4_3d_state_t *s, uint32_t base, uint32_t pitch, uint32_t *lo, uint32_t *hi)
{
    uint32_t rows = (uint32_t) (s->cy1 - s->cy0) * pitch;
    uint32_t w    = (uint32_t) s->cx1 * s->bpp;

    *lo = base + (uint32_t) s->cy0 * pitch;
    *hi = *lo + ((rows > w) ? rows : w) - 1;
}

/* The batch region with layout base/pitch: its index, -1 when a new one
   can be added, -2 when one would meet another layout's bytes or the
   table is full. */
static int
nv4_3d_region_find(const nv4_3d_batch_t *b, uint32_t base, uint32_t pitch, uint32_t lo, uint32_t hi)
{
    int same = -1;

    for (int r = 0; r < b->nregions; r++)
        if ((b->regions[r].base == base) && (b->regions[r].pitch == pitch)) {
            same = r;
            /* the merged region must still keep off the others */
            if (b->regions[r].lo < lo)
                lo = b->regions[r].lo;
            if (b->regions[r].hi > hi)
                hi = b->regions[r].hi;
        }
    for (int r = 0; r < b->nregions; r++)
        if ((r != same) && nv4_3d_meets(lo, hi, b->regions[r].lo, b->regions[r].hi))
            return -2;
    if (same >= 0)
        return same;
    return (b->nregions < B3D_REGIONS) ? -1 : -2;
}

static int
nv4_3d_region_take(nv4_3d_batch_t *b, uint32_t base, uint32_t pitch, uint32_t lo, uint32_t hi)
{
    int r = nv4_3d_region_find(b, base, pitch, lo, hi);

    if (r < 0) {
        r                  = b->nregions++;
        b->regions[r].base = base;
        b->regions[r].pitch = pitch;
        b->regions[r].lo   = lo;
        b->regions[r].hi   = hi;
        b->regions[r].wlo  = 0xffffffff;
        b->regions[r].whi  = 0;
    } else {
        if (lo < b->regions[r].lo)
            b->regions[r].lo = lo;
        if (hi > b->regions[r].hi)
            b->regions[r].hi = hi;
    }
    return r;
}

/* Put a derived state into the batch, flushing first when it cannot
   share the batch with what is there: the table is full, or, with
   worker threads or the GPU, its rows would meet another layout's bytes
   or its textures read bytes the batch writes. */
static int
nv4_3d_place_state(nv4_t *nv4, nv4_3d_batch_t *b, nv4_3d_state_t *s)
{
    int      flush = b->nstates >= B3D_STATES;
    uint32_t clo = 0, chi = 0, zlo = 0, zhi = 0;

    s->rc = -1;
    s->rz = -1;
    /* a batch is either all swizzled targets or none, so the scene
       around a render to texture keeps its threads or GPU */
    if (b->parallel)
        for (int i = 0; i < b->nstates; i++)
            if (b->states[i].swz != s->swz)
                flush = 1;
    if (b->parallel && s->swz) {
        /* Swizzled rows are not runs of bytes, so the region model does
           not hold: the batch is shaded on one thread, in submission
           order, which also keeps any texture reading these pixels
           right. */
        if (flush)
            nv4_3d_flush(nv4);
        b->serial = 1;
        nv4_3d_tex_range(nv4, &s->tex[0], &b->tex_lo, &b->tex_hi, &b->bus_tex);
        nv4_3d_tex_range(nv4, &s->tex[1], &b->tex_lo, &b->tex_hi, &b->bus_tex);
        b->states[b->nstates] = *s;
        return b->nstates++;
    }
    if (b->parallel) {
        nv4_3d_reach(s, s->col_base, s->col_pitch, &clo, &chi);
        nv4_3d_reach(s, s->z_base, s->z_pitch, &zlo, &zhi);
        if (nv4_3d_region_find(b, s->col_base, s->col_pitch, clo, chi) == -2)
            flush = 1;
        if (s->z_on && (nv4_3d_region_find(b, s->z_base, s->z_pitch, zlo, zhi) == -2))
            flush = 1;
        if (nv4_3d_tex_hazard(nv4, b, &s->tex[0]) || nv4_3d_tex_hazard(nv4, b, &s->tex[1]))
            flush = 1;
    }
    if (flush)
        nv4_3d_flush(nv4);

    if (b->parallel) {
        uint32_t w = (uint32_t) s->cx1 * s->bpp;

        s->rc = nv4_3d_region_take(b, s->col_base, s->col_pitch, clo, chi);
        if (s->z_on) {
            /* depth meeting its own color rows: one thread, below */
            if (nv4_3d_region_find(b, s->z_base, s->z_pitch, zlo, zhi) == -2)
                b->serial = 1;
            else
                s->rz = nv4_3d_region_take(b, s->z_base, s->z_pitch, zlo, zhi);
        }
        /* rows that share bytes must stay on one thread */
        if (!s->col_pitch || (s->col_pitch < w))
            b->serial = 1;
        if (s->z_on) {
            if (!s->z_pitch || (s->z_pitch < w))
                b->serial = 1;
            /* reach() returns inclusive bounds. Using base + height *
               pitch here includes the next surface's first byte when
               color and depth are adjacent (Screamer 4x4). */
            else if (nv4_3d_meets(clo, chi, zlo, zhi))
                b->serial = 1;
        }
    }
    /* (on one thread too: a notify submits what reads system memory) */
    nv4_3d_tex_range(nv4, &s->tex[0], &b->tex_lo, &b->tex_hi, &b->bus_tex);
    nv4_3d_tex_range(nv4, &s->tex[1], &b->tex_lo, &b->tex_hi, &b->bus_tex);
    b->states[b->nstates] = *s;
    return b->nstates++;
}

/* Record the rows a triangle may write (or, for depth, read: the GPU
   lane uploads those too). */
static void
nv4_3d_region_touch(nv4_3d_region_t *g, uint32_t lo, uint32_t hi)
{
    if (lo < g->wlo)
        g->wlo = lo;
    if (hi > g->whi)
        g->whi = hi;
}

static void
nv4_3d_written(nv4_3d_batch_t *b, const nv4_3d_state_t *s, int32_t y0, int32_t y1)
{
    uint32_t w = (uint32_t) s->cx1 * s->bpp;

    if (s->rc >= 0) {
        uint32_t lo = s->col_base + (uint32_t) y0 * s->col_pitch;
        uint32_t n  = (uint32_t) (y1 + 1 - y0) * s->col_pitch;

        nv4_3d_region_touch(&b->regions[s->rc], lo, lo + ((n > w) ? n : w) - 1);
    }
    if (s->rz >= 0) {
        uint32_t lo = s->z_base + (uint32_t) y0 * s->z_pitch;
        uint32_t n  = (uint32_t) (y1 + 1 - y0) * s->z_pitch;

        nv4_3d_region_touch(&b->regions[s->rz], lo, lo + ((n > w) ? n : w) - 1);
    }
}

/* Alternating textures and blend modes need not consume a new state each
   time. Notifications flush bus textures before the driver can replace them,
   so matching states in this batch still refer to the same texture lifetime. */
static int
nv4_3d_find_state(nv4_t *nv4, const nv4_3d_batch_t *b, const nv4_3d_state_t *s)
{
    for (int i = b->nstates - 1; i >= 0; i--) {
        if (memcmp(s, &b->states[i], offsetof(nv4_3d_state_t, rc)))
            continue;
        /* An intervening draw may have rendered into a texture this state
           reads. Placement must flush that dependency before reusing it. */
        if ((i != b->nstates - 1) && b->parallel
            && (nv4_3d_tex_hazard(nv4, b, &s->tex[0]) || nv4_3d_tex_hazard(nv4, b, &s->tex[1])))
            return -1;
        return i;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* NV10 Celsius draw state.                                            */
/* ------------------------------------------------------------------ */
#define CR(m) (c->r[(m) >> 2])

/* GL comparison (200h + n) to the TNT's D3D codes (n + 1) */
static int
nv10_cmp(uint32_t v)
{
    return ((v & 0xfff8) == 0x200) ? (int) (v & 7) + 1 : 8;
}

/* GL blend factor to the TNT's D3D codes; the constant colour factors
   are taken as ONE (not emulated yet) */
static int
nv10_blend(uint32_t v)
{
    switch (v) {
        case 0x0000: return 1;
        case 0x0001: return 2;
        case 0x0300: return 3;
        case 0x0301: return 4;
        case 0x0302: return 5;
        case 0x0303: return 6;
        case 0x0304: return 7;
        case 0x0305: return 8;
        case 0x0306: return 9;
        case 0x0307: return 10;
        case 0x0308: return 11;
        case 0x8001: return 12; /* CONSTANT_COLOR */
        case 0x8002: return 13; /* ONE_MINUS_CONSTANT_COLOR */
        case 0x8003: return 14; /* CONSTANT_ALPHA */
        case 0x8004: return 15; /* ONE_MINUS_CONSTANT_ALPHA */
        default:     return 2;
    }
}

/* BLEND_EQUATION, in OpenGL's codes */
static int
nv10_blend_eq(uint32_t v)
{
    switch (v) {
        case 0x800a: return NV4_BLEND_SUB;
        case 0x800b: return NV4_BLEND_REVSUB;
        case 0x8007: return NV4_BLEND_MIN;
        case 0x8008: return NV4_BLEND_MAX;
        default:     return NV4_BLEND_ADD; /* 8006h */
    }
}

/* GL stencil op to the TNT's D3D codes */
static int
nv10_sop(uint32_t v)
{
    switch (v) {
        case 0x0000: return 2; /* ZERO */
        case 0x1e01: return 3; /* REPLACE */
        case 0x1e02: return 4; /* INCR (saturate) */
        case 0x1e03: return 5; /* DECR (saturate) */
        case 0x150a: return 6; /* INVERT */
        case 0x8507: return 7; /* INCR_WRAP */
        case 0x8508: return 8; /* DECR_WRAP */
        default:     return 1; /* KEEP */
    }
}

/* A texture unit (TEX_FORMAT 220h: DMA 1:0, CUBE_MAP 2, format 11:7,
   level count 15:12, log2 size 23:16, wraps 31:24). Formats: 0-7 the
   TNT's swizzled ones (3 is X1R5G5B5: not in rnndb's list, but NVIDIA's
   driver gives it 16-bit RGB textures); 0Ch/0Eh/0Fh DXT1/3/5, linear in
   4x4 blocks; 10h-13h RECT (A1R5G5B5, R5G6B5, A8R8G8B8, I8): linear, of
   any size (NPOT_SIZE 240h, W 31:16, H 15:0; NPOT_PITCH 230h, 31:16),
   one level, clamped, addressed in texels (Mesa's NV10 driver passes
   GL_TEXTURE_RECTANGLE coordinates unscaled). Levels follow each other,
   a level over 16 bytes at a 64-byte boundary (Mesa's layout); a cube
   map's six faces follow each other, each with its mip chain, 128-byte
   aligned. INDEX8 (0Bh) is left off. */
/* NV10_TEX_DEBUG: logs each texture setup (format, NPOT words, size,
   offset, the DMA object's words 0-2: adjust 31:20, target 17:16) not
   seen lately */
static void
nv10_tex_log(nv4_t *nv4, const nv10_cel_t *c, int n, const nv4_3d_tex_t *t)
{
    static int      dbg = -1;
    static uint32_t seen[64][4];
    static int      nseen;
    uint32_t        k[4] = { CR(0x220 + n * 4), CR(0x240 + n * 4), CR(0x218 + n * 4), CR(0x228 + n * 4) };

    if (dbg < 0)
        dbg = getenv("NV10_TEX_DEBUG") ? 1 : 0;
    if (!dbg)
        return;
    for (int i = 0; i < 64; i++)
        if (!memcmp(seen[i], k, sizeof(k)))
            return;
    memcpy(seen[nseen++ & 63], k, sizeof(k));
    pclog("nv10 tex%d: format %08x enable %08x filter %08x npot %08x/%08x offset %08x -> layout %d dxt %d cube %d "
          "fmt %d %dx%d (%dx%d) levels %d size %x face %x wrap %d/%d min %d mag %d\n",
          n, k[0], CR(0x228 + n * 4), CR(0x248 + n * 4), CR(0x230 + n * 4), k[1], k[2], t->layout, t->dxt, t->cube,
          t->fmt, 1 << t->wlog, 1 << t->hlog, t->rw, t->rh, t->levels, t->size, t->face_size, t->wrap_u, t->wrap_v,
          t->min, t->mag);
    pclog("nv10 tex%d:   DMA %04x: %08x %08x %08x\n", n, t->dma, nv4_ramin_read32(nv4, t->dma << 4),
          nv4_ramin_read32(nv4, (t->dma << 4) + 4), nv4_ramin_read32(nv4, (t->dma << 4) + 8));
    if (t->pal)
        pclog("nv10 tex%d:   INDEX8, palette at %08x through DMA %04x: %08x\n", n, t->pal_off, t->pal_dma,
              nv4_ramin_read32(nv4, t->pal_dma << 4));
}

static void
nv10_cel_tex(nv4_t *nv4, const nv10_cel_t *c, int n, nv4_3d_tex_t *t)
{
    /* L8 I8 A1R5G5B5 X1R5G5B5 A4R4G4B4 R5G6B5 A8R8G8B8 X8R8G8B8 */
    static const int fmts[8]  = { 1, 1, 2, 3, 4, 5, 6, 7 };
    static const int bpps[8]  = { 0, 1, 2, 2, 2, 2, 4, 4 };
    static const int rects[4] = { 2, 5, 6, 1 }; /* 10h-13h */
    uint32_t         en       = CR(0x228 + n * 4);
    uint32_t         tf       = CR(0x220 + n * 4);
    uint32_t         filt     = CR(0x248 + n * 4);
    int              f10      = (tf >> 7) & 0x1f;
    uint32_t         lo       = 0;
    int              maxl;

    (void) nv4;
    memset(t, 0, sizeof(*t));
    if (!(en & (1u << 30)))
        return;
    if (f10 <= 7)
        t->fmt = fmts[f10];
    else if (f10 == 0xb) {
        /* INDEX8: swizzled 8-bit indices; the palette's A8R8G8B8 words
           (21.83's OpenGL ICD, GL_EXT_paletted_texture: PALETTE_OFFSET
           bit 0 clear with the palette in DMA A) */
        uint32_t pv = CR(0x250 + n * 4);

        t->fmt     = 6;
        t->pal     = 1;
        t->pal_dma = ((pv & 1) ? CR(0x188) : CR(0x184)) & 0xffff;
        t->pal_off = pv & ~0x3fu;
    } else if ((f10 == 0xc) || (f10 == 0xe) || (f10 == 0xf)) {
        t->layout = 2;
        t->dxt    = (f10 == 0xc) ? 1 : ((f10 == 0xe) ? 3 : 5);
        t->fmt    = 6;
    } else if ((f10 >= 0x10) && (f10 <= 0x13)) {
        t->layout = 1;
        t->fmt    = rects[f10 - 0x10];
    } else
        return;
    t->bpp    = t->pal ? 1 : bpps[t->fmt];
    t->dma    = ((tf & 2) ? CR(0x188) : CR(0x184)) & 0xffff;
    t->offset = CR(0x218 + n * 4);
    t->min    = (filt >> 24) & 7;
    t->mag    = (filt >> 28) & 7;
    /* NV10's minify codes are GL's order (4 LINEAR_MIPMAP_NEAREST, 5
       NEAREST_MIPMAP_LINEAR); nv4_sample takes 5 as bilinear in the
       nearest level and 4 as point samples of two levels */
    if ((t->min == 4) || (t->min == 5))
        t->min ^= 1;
    /* The GeForce's drivers send no bias with any filter, so the chip rounds to the nearest level
       itself; the TNT does not (nv4_3d_tex_setup) */
    t->mip_round = 0.5f;
    t->center = 1;

    if (t->layout == 1) {
        t->rw     = (CR(0x240 + n * 4) >> 16) & 0x7ff;
        t->rh     = CR(0x240 + n * 4) & 0x7ff;
        t->pitch  = CR(0x230 + n * 4) >> 16;
        t->levels = 1;
        t->wrap_u = t->wrap_v = 3;
        if (!t->rw || !t->rh || (t->pitch < (uint32_t) t->rw * t->bpp))
            return;
        t->size = t->pitch * (uint32_t) (t->rh - 1) + (uint32_t) t->rw * t->bpp;
        t->on   = t->dma != 0;
        nv10_tex_log(nv4, c, n, t);
        nv4_dma_note(nv4, "texture", t->dma);
        return;
    }

    t->wlog = (tf >> 16) & 0xf;
    t->hlog = (tf >> 20) & 0xf;
    if (t->wlog > 11)
        t->wlog = 11;
    if (t->hlog > 11)
        t->hlog = 11;
    /* the level count (hwtest clamps it to the full chain) */
    maxl      = ((t->wlog > t->hlog) ? t->wlog : t->hlog) + 1;
    t->levels = (tf >> 12) & 0xf;
    if (!t->levels)
        t->levels = 1;
    if (t->levels > maxl)
        t->levels = maxl;
    for (int l = 0; l < t->levels; l++) {
        int      wl = (t->wlog - l > 0) ? t->wlog - l : 0;
        int      hl = (t->hlog - l > 0) ? t->hlog - l : 0;
        uint32_t sz;

        if (t->layout == 2)
            sz = (uint32_t) (((1 << wl) + 3) >> 2) * (uint32_t) (((1 << hl) + 3) >> 2) * ((t->dxt == 1) ? 8 : 16);
        else
            sz = (uint32_t) t->bpp << (wl + hl);
        if (sz > 16)
            lo = (lo + 63) & ~63u;
        t->level_off[l] = lo;
        lo += sz;
    }
    t->size = lo;
    if ((tf & 4) && (t->wlog == t->hlog)) {
        t->cube      = 1;
        t->face_size = (lo + 127) & ~127u;
        t->size      = t->face_size * 5 + lo;
    }
    {
        /* TEX_ENABLE's MIPMAP_MIN_LOD (29:26) and MAX_LOD (17:14), whole
           levels: the LOD is clamped to them. 21.83's OpenGL ICD sets
           both to n for GL_TEXTURE_BASE_LEVEL = MAX_LEVEL = n (the NV10
           has no base level), 0 and 15 otherwise. Taken as the texture
           starting at level min with max - min + 1 levels: the sampler
           then works out the LOD against that level's size. (Below the
           minimum it is the magnification filter on level min here,
           where GL would keep the minification filter; they differ only
           for a NEAREST/LINEAR pair that does not match.) */
        int mn = (int) ((en >> 26) & 0xf), mx = (int) ((en >> 14) & 0xf);

        if (mx > t->levels - 1)
            mx = t->levels - 1;
        if (mn > mx)
            mn = mx;
        if (mn > 0) {
            uint32_t base = t->level_off[mn];

            t->offset += base;
            t->size -= base;
            for (int l = 0; l + mn < t->levels; l++)
                t->level_off[l] = t->level_off[l + mn] - base;
            t->wlog = (t->wlog > mn) ? t->wlog - mn : 0;
            t->hlog = (t->hlog > mn) ? t->hlog - mn : 0;
        }
        t->levels = mx - mn + 1;
    }
    t->wrap_u = (tf >> 24) & 0xf;
    t->wrap_v = (tf >> 28) & 0xf;
    if ((t->wrap_u < 1) || (t->wrap_u > 4))
        t->wrap_u = 3;
    if ((t->wrap_v < 1) || (t->wrap_v > 4))
        t->wrap_v = 3;
    /* Beige: a cube map's faces clamp at their edges whatever the
       address mode (inferred: NVIDIA's Crystal Ball sets wrap 1/1 on its
       cube maps, and wrapping drew each face boundary as a dotted line of
       the opposite edge's texels; Direct3D 10 later wrote that rule down) */
    if (t->cube)
        t->wrap_u = t->wrap_v = 3;
    t->on = t->dma != 0;
    nv10_tex_log(nv4, c, n, t);
    nv4_dma_note(nv4, "texture", t->dma);
    if (t->pal)
        nv4_dma_note(nv4, "palette", t->pal_dma);
}

static int nv4_3d_find_state(nv4_t *nv4, const nv4_3d_batch_t *b, const nv4_3d_state_t *s);
static int nv4_3d_place_state(nv4_t *nv4, nv4_3d_batch_t *b, nv4_3d_state_t *s);

/* The eight clip windows (HORIZ 2C0h, VERT 2E0h + 4 * i, in the window
   space biased by 2048), against the target's rectangle already in cx/cy.
   Bits 11 and 27 enable the left/top and right/bottom edges; ForceWare
   71.x fills with only the top edge set (2E0h = 800h). CLIP_MODE (2B4h)
   0 draws inside any of them, 1 outside all of them. A write to window i
   sets the windows after it too (nv10_celsius_method), so a driver that
   knows of one window has eight equal ones. */
static void
nv10_cel_windows(nv4_3d_state_t *s, const nv10_cel_t *c)
{
    int excl = CR(0x2b4) & 1;
    int n    = 0;

    for (int i = 0; i < 8; i++) {
        uint32_t h  = CR(0x2c0 + i * 4), v = CR(0x2e0 + i * 4);
        int32_t  x0 = (int32_t) (h & 0xfff) - 2048;
        int32_t  y0 = (int32_t) (v & 0xfff) - 2048;
        int32_t  x1 = (h & (1u << 27)) ? (int32_t) ((h >> 16) & 0xfff) - 2048 + 1 : s->cx1;
        int32_t  y1 = (v & (1u << 27)) ? (int32_t) ((v >> 16) & 0xfff) - 2048 + 1 : s->cy1;
        int      dup = 0;

        /* a window never set has no edges: it leaves nothing out */
        if (excl && !((h | v) & 0x08000800))
            continue;
        x0 = (x0 < s->cx0) ? s->cx0 : x0;
        y0 = (y0 < s->cy0) ? s->cy0 : y0;
        x1 = (x1 > s->cx1) ? s->cx1 : x1;
        y1 = (y1 > s->cy1) ? s->cy1 : y1;
        if ((x0 >= x1) || (y0 >= y1))
            continue;
        for (int k = 0; k < n; k++)
            dup |= (s->win[k][0] == x0) && (s->win[k][1] == y0) && (s->win[k][2] == x1) && (s->win[k][3] == y1);
        if (dup)
            continue;
        s->win[n][0] = (int16_t) x0;
        s->win[n][1] = (int16_t) y0;
        s->win[n][2] = (int16_t) x1;
        s->win[n][3] = (int16_t) y1;
        n++;
    }
    if (excl) {
        s->nwin     = n;
        s->win_excl = n > 0;
        return;
    }
    if (!n) {
        s->cx1 = s->cx0; /* nothing is inside */
        s->cy1 = s->cy0;
        return;
    }
    /* the windows' bounds; one window is just that */
    s->cx0 = s->win[0][0];
    s->cy0 = s->win[0][1];
    s->cx1 = s->win[0][2];
    s->cy1 = s->win[0][3];
    for (int k = 1; k < n; k++) {
        s->cx0 = (s->win[k][0] < s->cx0) ? s->win[k][0] : s->cx0;
        s->cy0 = (s->win[k][1] < s->cy0) ? s->win[k][1] : s->cy0;
        s->cx1 = (s->win[k][2] > s->cx1) ? s->win[k][2] : s->cx1;
        s->cy1 = (s->win[k][3] > s->cy1) ? s->win[k][3] : s->cy1;
    }
    if (n > 1)
        s->nwin = n;
    else
        memset(s->win, 0, sizeof(s->win));
}

/* The pixels lo..hi (hi exclusive) of row y the clip windows leave, as at
   most nine separate runs in out, left to right: overlapping windows
   draw a pixel once */
static int
nv10_win_runs(const nv4_3d_state_t *s, int y, int lo, int hi, int out[9][2])
{
    int iv[8][2], n = 0, m = 0, o = 0;

    for (int k = 0; k < s->nwin; k++) {
        int x0 = s->win[k][0], x1 = s->win[k][2], j;

        if ((y < s->win[k][1]) || (y >= s->win[k][3]))
            continue;
        x0 = (x0 < lo) ? lo : x0;
        x1 = (x1 > hi) ? hi : x1;
        if (x0 >= x1)
            continue;
        for (j = n++; (j > 0) && (iv[j - 1][0] > x0); j--) {
            iv[j][0] = iv[j - 1][0];
            iv[j][1] = iv[j - 1][1];
        }
        iv[j][0] = x0;
        iv[j][1] = x1;
    }
    for (int k = 0; k < n; k++) {
        if (m && (iv[k][0] <= iv[m - 1][1])) {
            if (iv[k][1] > iv[m - 1][1])
                iv[m - 1][1] = iv[k][1];
        } else {
            iv[m][0]   = iv[k][0];
            iv[m++][1] = iv[k][1];
        }
    }
    if (!s->win_excl) {
        for (int k = 0; k < m; k++) {
            out[k][0] = iv[k][0];
            out[k][1] = iv[k][1];
        }
        return m;
    }
    for (int k = 0; k <= m; k++) {
        int x0 = k ? iv[k - 1][1] : lo;
        int x1 = (k < m) ? iv[k][0] : hi;

        if (x0 < x1) {
            out[o][0]   = x0;
            out[o++][1] = x1;
        }
    }
    return o;
}

/* The draw state for a Celsius primitive, from its methods: the render
   target (DMA_COLOR/ZETA, offsets, RT_PITCH/FORMAT, RT_HORIZ/VERT and the
   viewport clip windows, in the window space biased by 2048), the
   two texture units, the register combiners and the fragment state. */
static int
nv10_cel_make_state(nv4_t *nv4, nv4_3d_batch_t *b, const nv10_cel_t *c)
{
    nv4_3d_state_t st;
    nv4_3d_state_t *s = &st;
    uint32_t        fmt = CR(0x208);
    uint32_t        pitch = CR(0x20c);
    uint32_t        dma, base;
    int             tgt;

    if (!c)
        return -1;
    memset(s, 0, sizeof(*s));
    s->dx6     = 1;
    s->celsius = 1;
    /* the NV4 surface formats: 1/2 X1R5G5B5 with the X bit zero/one, 4/5
       X8R8G8B8 with X zero/one (rnndb names only 3, 5 and 8; NVIDIA's
       21.83 renders Direct3D's X8R8G8B8 into format 4) */
    switch (fmt & 0xf) {
        case 1:
            s->col_fmt = 2; /* X1R5G5B5, X 0 */
            break;
        case 2:
            s->col_fmt = 3; /* X1R5G5B5, X 1 */
            break;
        case 3:
            s->col_fmt = 5; /* R5G6B5 */
            break;
        case 4:
            s->col_fmt = 7; /* X8R8G8B8, X 0 */
            break;
        case 5:
            s->col_fmt = 0xb; /* X8R8G8B8 */
            break;
        case 8:
            s->col_fmt = 0xc; /* A8R8G8B8 */
            break;
        default:
            if (fmt != nv4->nv10_bad_rt) {
                nv4->nv10_bad_rt = fmt;
                pclog("nv10 cel: render target format %08x not drawn\n", fmt);
            }
            b->st_nosurf++;
            return -1;
    }
    s->bpp = bpp_of(s->col_fmt);
    s->swz = ((fmt >> 8) & 0xf) == 2;
    if (s->swz) {
        s->swz_wl = (fmt >> 16) & 0xf;
        s->swz_hl = (fmt >> 24) & 0xf;
    }
    dma = CR(0x194) & 0xffff;
    nv4_dma_note(nv4, "render target", dma);
    if (!dma || (nv4_dma_translate(nv4, dma, CR(0x210), 1, &base, &tgt) != NV4_DMA_OK) || tgt) {
        b->st_nosurf++;
        return -1;
    }
    s->col_base  = base;
    s->col_pitch = pitch & 0xffff;
    s->col_lim   = base + (nv4_dma_limit(nv4, dma) - CR(0x210));
    dma          = CR(0x198) & 0xffff;
    nv4_dma_note(nv4, "depth buffer", dma);
    if (dma && (nv4_dma_translate(nv4, dma, CR(0x214), 1, &base, &tgt) == NV4_DMA_OK) && !tgt) {
        s->z_base  = base;
        s->z_pitch = pitch >> 16;
        s->z_lim   = base + (nv4_dma_limit(nv4, dma) - CR(0x214));
        s->z_on    = s->z_pitch || s->swz;
    }

    /* the render target's rectangle, then the clip windows */
    s->cx0 = CR(0x200) & 0xffff;
    s->cx1 = s->cx0 + (int32_t) (CR(0x200) >> 16);
    s->cy0 = CR(0x204) & 0xffff;
    s->cy1 = s->cy0 + (int32_t) (CR(0x204) >> 16);
    /* A size of 0 sets no limit: ForceWare 61.77 to 71.89's OpenGL in
       Windows 2000 draws with 200h and 204h at 0 and only the clip
       window set (inferred) */
    if (!(CR(0x200) >> 16))
        s->cx1 = 4096;
    if (!(CR(0x204) >> 16))
        s->cy1 = 4096;
    if (s->cx0 < 0)
        s->cx0 = 0;
    if (s->cy0 < 0)
        s->cy0 = 0;
    if (s->swz) {
        if (s->cx1 > (1 << s->swz_wl))
            s->cx1 = 1 << s->swz_wl;
        if (s->cy1 > (1 << s->swz_hl))
            s->cy1 = 1 << s->swz_hl;
    } else if (s->col_pitch && (s->cx1 > (int32_t) (s->col_pitch / s->bpp)))
        s->cx1 = s->col_pitch / s->bpp;
    if (s->cx1 > 4096)
        s->cx1 = 4096;
    if (s->cy1 > 4096)
        s->cy1 = 4096;
    nv10_cel_windows(s, c);
    s->origin = 0.0f; /* D3D pixel centres: the driver's window offset is 2048 - 0.5 */

    nv10_cel_tex(nv4, c, 0, &s->tex[0]);
    nv10_cel_tex(nv4, c, 1, &s->tex[1]);

    /* TEX_ENABLE 3:0 = 3: texels equal to the unit's key (2ACh, 2B0h) are
       not drawn (Direct3D's COLORKEYENABLE; ForceWare 53.04) */
    for (int i = 0; i < 2; i++) {
        if (((CR(0x228 + i * 4) & 0xf) != 3) || s->tex[i].dxt)
            continue;
        s->color_key[i] = CR(0x2ac + i * 4);
        s->tex[i].ckey  = 1;
    }

    for (int i = 0; i < 2; i++) {
        s->rc_in_a[i]  = CR(0x260 + i * 4);
        s->rc_in_c[i]  = CR(0x268 + i * 4);
        s->rc_k[i]     = CR(0x270 + i * 4);
        s->rc_out_a[i] = CR(0x278 + i * 4);
        s->rc_out_c[i] = CR(0x280 + i * 4);
    }
    s->rc_f0 = CR(0x288);
    s->rc_f1 = CR(0x28c);
    /* RC_OUT_RGB(1) 29:28: how many general combiners run (envytools'
       hardware tests take 1 and 2 as the valid values) */
    s->rc_stages = (s->rc_out_c[1] >> 28) & 3;
    if ((s->rc_stages < 1) || (s->rc_stages > 2))
        s->rc_stages = 2;
    /* FOG_COLOR is A8B8G8R8 */
    s->fog_color = (CR(0x2a8) & 0xff00ff00) | ((CR(0x2a8) >> 16) & 0xff) | ((CR(0x2a8) & 0xff) << 16);

    s->persp  = 1;
    s->flat   = CR(0x37c) == 0x1d00;
    s->ablend = !!CR(0x304);
    s->sblend = nv10_blend(CR(0x344));
    s->dblend = nv10_blend(CR(0x348));
    if (s->ablend) {
        s->blend_eq    = nv10_blend_eq(CR(0x350));
        s->blend_color = CR(0x34c); /* A8R8G8B8 */
    }
    s->atest  = !!CR(0x300);
    s->afunc  = nv10_cmp(CR(0x33c));
    s->aref   = CR(0x340) & 0xff;
    s->zen    = CR(0x30c) && s->z_on;
    s->zfunc  = nv10_cmp(CR(0x354));
    s->zwrite = CR(0x35c) && s->z_on;
    /* W-buffering: method 290h bit 16 (21.83 sets it for D3DZB_USEW) */
    s->zfloat = (CR(0x290) & 0x10000) ? 2 : 0;
    s->dither = !!CR(0x310);
    s->wr_b   = !!(CR(0x358) & 0x00000001);
    s->wr_g   = !!(CR(0x358) & 0x00000100);
    s->wr_r   = !!(CR(0x358) & 0x00010000);
    s->wr_a   = !!(CR(0x358) & 0x01000000);
    if (CR(0x308)) {
        /* CULL_FACE (404h front, 405h back) and FRONT_FACE (900h CW,
           901h CCW); a positive area runs clockwise on screen */
        int front_cw = CR(0x3a0) != 0x901;
        int face     = CR(0x39c);

        if (face == 0x405)
            s->cull = front_cw ? 3 : 2;
        else if (face == 0x404)
            s->cull = front_cw ? 2 : 3;
    }
    s->sten      = CR(0x32c) && s->z_on && (s->bpp == 4);
    s->sfunc     = nv10_cmp(CR(0x364));
    s->sref      = CR(0x368) & 0xff;
    s->smask_r   = CR(0x36c) & 0xff;
    s->smask_w   = CR(0x360) & 0xff;
    s->swrite    = s->sten;
    s->sop_fail  = nv10_sop(CR(0x370));
    s->sop_zfail = nv10_sop(CR(0x374));
    s->sop_zpass = nv10_sop(CR(0x378));

    if (!s->zwrite && !s->sten && (!s->zen || s->zfunc == 0 || s->zfunc >= 8)) {
        s->z_on = 0;
        s->zen  = 0;
    }
    int si = nv4_3d_find_state(nv4, b, s);
    return si >= 0 ? si : nv4_3d_place_state(nv4, b, s);
}
#undef CR

static int
nv4_3d_make_state(nv4_t *nv4, nv4_3d_batch_t *b, int cls, const nv4_d3d_t *d)
{
    nv4_3d_state_t *s;
    uint32_t        ctl = d->control[0];
    uint32_t        bl  = d->blend;
    uint32_t        lim;
    int             zfmt;
    nv4_3d_state_t  st;

    if (cls == 0x56)
        return nv10_cel_make_state(nv4, b, nv4->cel_cur);
    s = &st;
    memset(s, 0, sizeof(*s));

    s->dx6     = (cls == 0x55);
    /* Rendering into a texture: the 3D surface's FORMAT type 2 makes
       the color surface swizzled, 2^wl by 2^hl pixels from BSWIZZLE2,
       laid out as textures are. The depth surface is taken to follow
       the same addressing from its own offset (one address generator;
       not checked against the hardware), so its pitch is unused. */
    s->swz     = (GR(NV4_PGRAPH_SURFACE) == 2);
    s->swz_wl  = (GR(NV4_PGRAPH_BSWIZZLE2) >> 16) & 0xf;
    s->swz_hl  = (GR(NV4_PGRAPH_BSWIZZLE2) >> 24) & 0xf;
    s->col_fmt = (GR(NV4_PGRAPH_BPIXEL) >> 8) & 0xf;
    s->bpp     = bpp_of(s->col_fmt);
    s->col_base  = GR(NV4_PGRAPH_BBASE + 2 * 4) + GR(NV4_PGRAPH_BOFFSET + 2 * 4);
    s->col_pitch = GR(NV4_PGRAPH_BPITCH + 2 * 4) & 0xffff;
    lim          = GR(NV4_PGRAPH_BLIMIT + 2 * 4);
    if ((lim & 0x80000000) || !s->bpp) {
        b->st_nosurf++;
        return -1;
    }
    s->col_lim  = GR(NV4_PGRAPH_BBASE + 2 * 4) + (lim & 0x7fffffff);
    s->z_base   = GR(NV4_PGRAPH_BBASE + 3 * 4) + GR(NV4_PGRAPH_BOFFSET + 3 * 4);
    s->z_pitch  = GR(NV4_PGRAPH_BPITCH + 3 * 4) & 0xffff;
    lim         = GR(NV4_PGRAPH_BLIMIT + 3 * 4);
    s->z_on     = !(lim & 0x80000000) && (s->z_pitch || s->swz);
    s->z_lim    = GR(NV4_PGRAPH_BBASE + 3 * 4) + (lim & 0x7fffffff);

    s->cx0 = (int16_t) GR(NV4_PGRAPH_UCLIP_MIN);
    s->cy0 = (int16_t) GR(NV4_PGRAPH_UCLIP_MIN + 4);
    s->cx1 = (int32_t) (GR(NV4_PGRAPH_UCLIP_MAX) << 14) >> 14;
    s->cy1 = (int32_t) (GR(NV4_PGRAPH_UCLIP_MAX + 4) << 14) >> 14;
    if (s->cx0 < 0)
        s->cx0 = 0;
    if (s->cy0 < 0)
        s->cy0 = 0;
    if (s->swz) {
        if (s->cx1 > (1 << s->swz_wl))
            s->cx1 = 1 << s->swz_wl;
        if (s->cy1 > (1 << s->swz_hl))
            s->cy1 = 1 << s->swz_hl;
    } else if (s->col_pitch && (s->cx1 > (int32_t) (s->col_pitch / s->bpp)))
        s->cx1 = s->col_pitch / s->bpp;
    if (s->cx1 > 4096)
        s->cx1 = 4096;
    if (s->cy1 > 4096)
        s->cy1 = 4096;

    s->origin = ((ctl >> 13) & 1) ? 0.5f : 0.0f;
    if (s->dx6) {
        nv4_3d_tex_setup(nv4, &s->tex[0], d->format[0], d->filter[0], d->offset[0], 1);
        nv4_3d_tex_setup(nv4, &s->tex[1], d->format[1], d->filter[1], d->offset[1], 1);
        s->comb_a[0] = d->comb_alpha[0];
        s->comb_a[1] = d->comb_alpha[1];
        s->comb_c[0] = d->comb_color[0];
        s->comb_c[1] = d->comb_color[1];
        s->factor    = d->comb_factor;
        if (!nv4_3d_comb_uses(s, 0))
            s->tex[0].on = 0;
        if (!nv4_3d_comb_uses(s, 1))
            s->tex[1].on = 0;
    } else {
        nv4_3d_tex_setup(nv4, &s->tex[0], d->format[0], d->filter[0], d->offset[0], 0);
        s->texblend = bl & 0xf;
    }
    s->color_key[0] = s->color_key[1] = d->color_key;

    s->flat      = ((bl >> 6) & 3) == 1;
    s->persp     = (bl >> 8) & 0xf;
    s->spec      = (bl >> 12) & 0xf;
    s->fog       = (bl >> 16) & 0xf;
    s->ablend    = (bl >> 20) & 0xf;
    s->sblend    = (bl >> 24) & 0xf;
    s->dblend    = (bl >> 28) & 0xf;
    s->fog_color = d->fog_color;

    s->atest  = (ctl >> 12) & 1;
    s->afunc  = (ctl >> 8) & 0xf;
    s->aref   = ctl & 0xff;
    s->zen    = ((ctl >> 14) & 3) && s->z_on;
    s->zfunc  = (ctl >> 16) & 0xf;
    zfmt      = (ctl >> 30) & 3;
    s->zfloat = (zfmt == 2);
    s->cull   = (ctl >> 20) & 3;
    s->dither = (ctl >> 22) & 1;
    if (s->dx6) {
        s->zwrite = ((ctl >> 24) & 1) && s->z_on;
        s->swrite = (ctl >> 25) & 1;
        s->wr_a   = (ctl >> 26) & 1;
        s->wr_r   = (ctl >> 27) & 1;
        s->wr_g   = (ctl >> 28) & 1;
        s->wr_b   = (ctl >> 29) & 1;
        s->sten      = (d->control[1] & 0xf) && s->z_on && (s->bpp == 4);
        s->sfunc     = (d->control[1] >> 4) & 0xf;
        s->sref      = (d->control[1] >> 8) & 0xff;
        s->smask_r   = (d->control[1] >> 16) & 0xff;
        s->smask_w   = (d->control[1] >> 24) & 0xff;
        s->sop_fail  = d->control[2] & 0xf;
        s->sop_zfail = (d->control[2] >> 4) & 0xf;
        s->sop_zpass = (d->control[2] >> 8) & 0xf;
    } else {
        s->zwrite = ((ctl >> 24) & 0x3f) && s->z_on;
        s->wr_a = s->wr_r = s->wr_g = s->wr_b = 1;
    }
    /* A placeholder depth surface must not serialize otherwise independent
       color rows when neither the depth nor stencil pipeline uses it.
       Compare encodings outside 1..7 are ALWAYS, as in nv4_cmp. */
    if (!s->zwrite && !s->sten && (!s->zen || s->zfunc == 0 || s->zfunc >= 8)) {
        s->z_on = 0;
        s->zen  = 0;
    }
    int si = nv4_3d_find_state(nv4, b, s);
    return si >= 0 ? si : nv4_3d_place_state(nv4, b, s);
}

/* ------------------------------------------------------------------ */
/* Texturing.                                                          */
/* ------------------------------------------------------------------ */
/* Swizzled texel offset: u and v bits interleave, u first, until the
   smaller dimension runs out; the larger one's other bits follow. Only
   the bits below wl and hl count (both are at most 15). The two halves
   do not share bits, so the offset is nv4_swz_u | nv4_swz_v. */
static inline uint32_t
nv4_spread(uint32_t x) /* bits 15:0 to the even bits */
{
    x &= 0xffff;
    x = (x | (x << 8)) & 0x00ff00ff;
    x = (x | (x << 4)) & 0x0f0f0f0f;
    x = (x | (x << 2)) & 0x33333333;
    return (x | (x << 1)) & 0x55555555;
}

static inline uint32_t
nv4_swz_u(uint32_t u, int wl, int hl)
{
    int m = (wl < hl) ? wl : hl;

    u &= (1u << wl) - 1;
    return nv4_spread(u & ((1u << m) - 1)) | ((u >> m) << (2 * m));
}

static inline uint32_t
nv4_swz_v(uint32_t v, int wl, int hl)
{
    int m = (wl < hl) ? wl : hl;

    v &= (1u << hl) - 1;
    return (nv4_spread(v & ((1u << m) - 1)) << 1) | ((v >> m) << (2 * m));
}

static inline uint32_t
nv4_swizzle(uint32_t u, uint32_t v, int wl, int hl)
{
    return nv4_swz_u(u, wl, hl) | nv4_swz_v(v, wl, hl);
}

/* Byte offset of pixel x,y in a 3D surface of <pitch>, or in the
   state's swizzled target. */
static uint32_t
nv4_3d_pix(const nv4_3d_state_t *s, uint32_t pitch, int x, int y)
{
    if (s->swz)
        return nv4_swizzle(x, y, s->swz_wl, s->swz_hl) * s->bpp;
    return (uint32_t) y * pitch + (uint32_t) x * s->bpp;
}

typedef struct {
    uint32_t       page;   /* DMA offset of the cached page, ~0: none */
    uint32_t       addr;   /* its address */
    int            target; /* 0 VRAM, else bus */
    const uint8_t *host;   /* a bus page in system memory, NULL: read it
                              through the bus */
    uint32_t       adj;    /* the window's start in its first page
                              (nv4_dma_page_left), ~0: not read yet */
    uint32_t       blk;    /* NV10 DXT: DMA offset of the decoded block,
                              ~0: none */
    uint32_t       texel[16];
    /* NV10 INDEX8: the palette entries read so far */
    uint32_t       pal[256];
    uint8_t        pal_have[256];
} nv4_3d_tcache_t;

#define NV4_TCACHE_INIT { ~0u, 0, 0, NULL, ~0u, ~0u, { 0 } }

static uint32_t
nv4_3d_tex_read(nv4_t *nv4, const nv4_3d_tex_t *t, nv4_3d_tcache_t *tc, uint32_t off, int bytes)
{
    uint32_t a, in, page;

    /* the window's page of <off> and the byte in it (the window starts
       part way into its first page) */
    if (tc->adj == ~0u)
        tc->adj = (0x1000 - nv4_dma_page_left(nv4, t->dma, 0)) & 0xfff;
    in   = (off + tc->adj) & 0xfff;
    page = off - in;

    if (page != tc->page) {
        uint32_t ra;

        if (nv4_dma_translate(nv4, t->dma, off, 0, &tc->addr, &tc->target) != NV4_DMA_OK)
            return 0;
        tc->addr -= in;
        tc->page = page;
        tc->host = NULL;
        if (tc->target) {
            /* system memory, through the AGP aperture if it points
               there: read it in place */
            ra = tc->addr & ~0xfffu;
            if (!agpgart_resolve(ra, &ra))
                ra = tc->addr & ~0xfffu;
            if ((ra >= 0x100000) && ((uint64_t) ra + 0x1000 <= (uint64_t) mem_size * 1024))
                tc->host = ram + ra;
        }
    }
    a = tc->addr + in;
    if (tc->host && (((tc->addr & 0xfff) + in + bytes) <= 0x1000)) {
        const uint8_t *h = tc->host + (tc->addr & 0xfff) + in;

        if (bytes == 1)
            return h[0];
        if (bytes == 2)
            return h[0] | (h[1] << 8);
        return h[0] | (h[1] << 8) | (h[2] << 16) | ((uint32_t) h[3] << 24);
    }
    if (!tc->target) {
        uint8_t *v = nv4->svga.vram;
        uint32_t m = nv4->vram_mask;

        if ((a & m) + 3 <= m) {
            uint32_t w;

            memcpy(&w, v + (a & m), 4);
            return (bytes == 4) ? w : (w & ((bytes == 2) ? 0xffff : 0xff));
        }
        if (bytes == 1)
            return v[a & m];
        if (bytes == 2)
            return v[a & m] | (v[(a + 1) & m] << 8);
        return v[a & m] | (v[(a + 1) & m] << 8) | (v[(a + 2) & m] << 16) | ((uint32_t) v[(a + 3) & m] << 24);
    }
    if (bytes == 1)
        return mem_readb_phys(a);
    if (bytes == 2)
        return mem_readw_phys(a);
    return mem_readl_phys(a);
}

static uint32_t
nv4_texel_argb(uint32_t v, int fmt)
{
    uint32_t r, g, b, a;

    switch (fmt) {
        case 1: /* Y8 / AY8 */
            return (v << 24) | (v * 0x010101);
        case 2: /* A1R5G5B5 */
        case 3: /* X1R5G5B5 */
            r = (v >> 10) & 0x1f;
            g = (v >> 5) & 0x1f;
            b = v & 0x1f;
            a = (fmt == 3 || (v & 0x8000)) ? 0xff : 0;
            return (a << 24) | ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
        case 4: /* A4R4G4B4 */
            return ((v >> 12) * 0x11u << 24) | (((v >> 8) & 0xf) * 0x11 << 16) | (((v >> 4) & 0xf) * 0x11 << 8)
                | ((v & 0xf) * 0x11);
        case 5: /* R5G6B5 */
            r = (v >> 11) & 0x1f;
            g = (v >> 5) & 0x3f;
            b = v & 0x1f;
            return 0xff000000 | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
        case 6:
            return v;
        default:
            return v | 0xff000000;
    }
}

/* NV10 INDEX8: palette entry <i> (A8R8G8B8), read once per cache */
static uint32_t
nv10_pal_entry(nv4_t *nv4, const nv4_3d_tex_t *t, nv4_3d_tcache_t *tc, uint32_t i)
{
    i &= 0xff;
    if (!tc->pal_have[i]) {
        uint32_t a, v = 0;
        int      target;

        if (nv4_dma_translate(nv4, t->pal_dma, t->pal_off + i * 4, 0, &a, &target) == NV4_DMA_OK) {
            if (!target) {
                uint8_t *m = nv4->svga.vram;
                uint32_t k = nv4->vram_mask;

                v = m[a & k] | (m[(a + 1) & k] << 8) | (m[(a + 2) & k] << 16) | ((uint32_t) m[(a + 3) & k] << 24);
            } else
                v = mem_readl_phys(a);
        }
        tc->pal[i]      = v;
        tc->pal_have[i] = 1;
    }
    return tc->pal[i];
}

static int
nv4_wrap(int i, int n, int mode, int *border)
{
    switch (mode) {
        case 2: /* mirror */
            i &= 2 * n - 1;
            return (i >= n) ? (2 * n - 1 - i) : i;
        case 3: /* clamp */
            return (i < 0) ? 0 : ((i >= n) ? n - 1 : i);
        case 4: /* border */
            if ((i < 0) || (i >= n))
                *border = 1;
            return (i < 0) ? 0 : ((i >= n) ? n - 1 : i);
        default:
            return i & (n - 1);
    }
}

/* The texel at swizzled index <sw> of the level at byte <base> (or
   border: 0); returns 0 with *killed set for a color-keyed texel. */
static inline uint32_t
nv4_texel_at(nv4_t *nv4, const nv4_3d_tex_t *t, nv4_3d_tcache_t *tc, uint32_t base, uint32_t sw, int border,
             uint32_t key, int *killed)
{
    uint32_t raw;

    if (border)
        return 0;
    raw = nv4_3d_tex_read(nv4, t, tc, base + sw * t->bpp, t->bpp);
    if (t->ckey && killed && (raw == (key & ((t->bpp == 4) ? 0xffffffff : ((t->bpp == 2) ? 0xffff : 0xff)))))
        *killed = 1;
    if (t->pal)
        raw = nv10_pal_entry(nv4, t, tc, raw);
    return nv4_texel_argb(raw, t->fmt);
}

static inline uint32_t
nv4_lerp4(uint32_t a, uint32_t b, int f) /* f 0-256 */
{
    /* two channels a multiply: each sum is at most 255 * 256, so none
       carries into the next */
    uint32_t rb = (((a & 0x00ff00ff) * (uint32_t) (256 - f) + (b & 0x00ff00ff) * (uint32_t) f) >> 8) & 0x00ff00ff;
    uint32_t ag = ((((a >> 8) & 0x00ff00ff) * (uint32_t) (256 - f) + ((b >> 8) & 0x00ff00ff) * (uint32_t) f)) & 0xff00ff00;

    return rb | ag;
}

/* ---- NV10 textures: linear (RECT) and DXT layouts, cube maps ---- */

/* R5G6B5 to A8R8G8B8 */
static inline uint32_t
nv10_565(uint32_t c)
{
    uint32_t r = (c >> 11) & 0x1f, g = (c >> 5) & 0x3f, b = c & 0x1f;

    return 0xff000000 | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
}

/* (2a + b) / 3 per channel, or (a + b) / 2 with <half> */
static inline uint32_t
nv10_mix(uint32_t a, uint32_t b, int half)
{
    uint32_t o = 0xff000000;

    for (int sh = 0; sh < 24; sh += 8) {
        uint32_t x = (a >> sh) & 0xff, y = (b >> sh) & 0xff;

        o |= (half ? (x + y) / 2 : (2 * x + y) / 3) << sh;
    }
    return o;
}

/* Decodes a DXT block (8 bytes DXT1, 16 DXT3/5: alpha first) into 16
   A8R8G8B8 texels, row by row. DXT1 with colour0 <= colour1 has three
   colours and transparent black; DXT3/5 colours always have four. */
static void
nv10_dxt_decode(int kind, const uint8_t *b, uint32_t out[16])
{
    const uint8_t *cb = (kind == 1) ? b : b + 8;
    uint32_t       c0 = cb[0] | (cb[1] << 8), c1 = cb[2] | (cb[3] << 8);
    uint32_t       bits = cb[4] | (cb[5] << 8) | (cb[6] << 16) | ((uint32_t) cb[7] << 24);
    uint32_t       pal[4];
    uint32_t       al[8];

    pal[0] = nv10_565(c0);
    pal[1] = nv10_565(c1);
    if ((kind != 1) || (c0 > c1)) {
        pal[2] = nv10_mix(pal[0], pal[1], 0);
        pal[3] = nv10_mix(pal[1], pal[0], 0);
    } else {
        pal[2] = nv10_mix(pal[0], pal[1], 1);
        pal[3] = 0;
    }
    for (int i = 0; i < 16; i++)
        out[i] = pal[(bits >> (2 * i)) & 3];
    if (kind == 3) {
        for (int i = 0; i < 16; i++) {
            uint32_t a = (b[i >> 1] >> ((i & 1) * 4)) & 0xf;

            out[i] = (out[i] & 0xffffff) | ((a * 0x11) << 24);
        }
    } else if (kind == 5) {
        uint64_t ab = 0;

        al[0] = b[0];
        al[1] = b[1];
        if (al[0] > al[1])
            for (int i = 1; i < 7; i++)
                al[1 + i] = ((7 - i) * al[0] + i * al[1]) / 7;
        else {
            for (int i = 1; i < 5; i++)
                al[1 + i] = ((5 - i) * al[0] + i * al[1]) / 5;
            al[6] = 0;
            al[7] = 255;
        }
        for (int i = 0; i < 6; i++)
            ab |= (uint64_t) b[2 + i] << (8 * i);
        for (int i = 0; i < 16; i++)
            out[i] = (out[i] & 0xffffff) | (al[(ab >> (3 * i)) & 7] << 24);
    }
}

/* i wrapped into 0..n-1 for any n (RECT sizes need not be powers of 2) */
static int
nv10_wrap(int i, int n, int mode, int *border)
{
    switch (mode) {
        case 2: /* mirror */
            i %= 2 * n;
            if (i < 0)
                i += 2 * n;
            return (i >= n) ? (2 * n - 1 - i) : i;
        case 3:
            return (i < 0) ? 0 : ((i >= n) ? n - 1 : i);
        case 4:
            if ((i < 0) || (i >= n))
                *border = 1;
            return (i < 0) ? 0 : ((i >= n) ? n - 1 : i);
        default:
            i %= n;
            return (i < 0) ? i + n : i;
    }
}

/* texel x,y of a linear or DXT level at <base>, <w> texels wide */
static uint32_t
nv10_texel(nv4_t *nv4, const nv4_3d_tex_t *t, nv4_3d_tcache_t *tc, uint32_t base, int w, int x, int y, int border)
{
    if (border)
        return 0;
    if (t->layout == 1)
        return nv4_texel_argb(nv4_3d_tex_read(nv4, t, tc, base + (uint32_t) y * t->pitch + (uint32_t) x * t->bpp, t->bpp),
                              t->fmt);
    {
        int      bs  = (t->dxt == 1) ? 8 : 16;
        uint32_t off = base + ((uint32_t) (y >> 2) * (uint32_t) ((w + 3) >> 2) + (uint32_t) (x >> 2)) * bs;

        if (off != tc->blk) {
            uint8_t raw[16];

            for (int i = 0; i < bs; i += 4) {
                uint32_t d = nv4_3d_tex_read(nv4, t, tc, off + i, 4);

                raw[i]     = d;
                raw[i + 1] = d >> 8;
                raw[i + 2] = d >> 16;
                raw[i + 3] = d >> 24;
            }
            nv10_dxt_decode(t->dxt, raw, tc->texel);
            tc->blk = off;
        }
        return tc->texel[((y & 3) << 2) | (x & 3)];
    }
}

static uint32_t
nv10_sample_level(nv4_t *nv4, const nv4_3d_tex_t *t, nv4_3d_tcache_t *tc, int l, float u, float v, int linear)
{
    int      wl   = (t->wlog - l > 0) ? t->wlog - l : 0;
    int      hl   = (t->hlog - l > 0) ? t->hlog - l : 0;
    int      w    = (t->layout == 1) ? t->rw : (1 << wl);
    int      h    = (t->layout == 1) ? t->rh : (1 << hl);
    /* RECT coordinates are in texels already (wlog = hlog = 0) */
    float    fu   = u * (float) (1 << wl);
    float    fv   = v * (float) (1 << hl);
    uint32_t base = t->offset + t->level_off[l];

    if (!linear) {
        int bu = 0, bv = 0;
        int iu = nv10_wrap(nv4_f2i(floorf(fu)), w, t->wrap_u, &bu);
        int iv = nv10_wrap(nv4_f2i(floorf(fv)), h, t->wrap_v, &bv);

        return nv10_texel(nv4, t, tc, base, w, iu, iv, bu | bv);
    }
    if (t->center) {
        fu -= 0.5f;
        fv -= 0.5f;
    }
    {
        int      iu  = nv4_f2i(floorf(fu));
        int      iv  = nv4_f2i(floorf(fv));
        int      au  = nv4_f2i((fu - (float) iu) * 256.0f);
        int      av  = nv4_f2i((fv - (float) iv) * 256.0f);
        int      bu0 = 0, bu1 = 0, bv0 = 0, bv1 = 0;
        int      u0  = nv10_wrap(iu, w, t->wrap_u, &bu0);
        int      u1  = nv10_wrap(iu + 1, w, t->wrap_u, &bu1);
        int      v0  = nv10_wrap(iv, h, t->wrap_v, &bv0);
        int      v1  = nv10_wrap(iv + 1, h, t->wrap_v, &bv1);
        uint32_t t00 = nv10_texel(nv4, t, tc, base, w, u0, v0, bu0 | bv0);
        uint32_t t10 = nv10_texel(nv4, t, tc, base, w, u1, v0, bu1 | bv0);
        uint32_t t01 = nv10_texel(nv4, t, tc, base, w, u0, v1, bu0 | bv1);
        uint32_t t11 = nv10_texel(nv4, t, tc, base, w, u1, v1, bu1 | bv1);

        return nv4_lerp4(nv4_lerp4(t00, t10, au), nv4_lerp4(t01, t11, au), av);
    }
}

static uint32_t
nv4_sample_level(nv4_t *nv4, const nv4_3d_tex_t *t, nv4_3d_tcache_t *tc, int l, float u, float v, int linear,
                 uint32_t key, int *killed)
{
    int      wl   = (t->wlog - l > 0) ? t->wlog - l : 0;
    int      hl   = (t->hlog - l > 0) ? t->hlog - l : 0;
    float    fu   = u * (float) (1 << wl);
    float    fv   = v * (float) (1 << hl);
    uint32_t base = t->offset + t->level_off[l];

    if (t->layout)
        return nv10_sample_level(nv4, t, tc, l, u, v, linear);

    if (!linear) {
        int bu = 0, bv = 0;
        int iu = nv4_wrap(nv4_f2i(floorf(fu)), 1 << wl, t->wrap_u, &bu);
        int iv = nv4_wrap(nv4_f2i(floorf(fv)), 1 << hl, t->wrap_v, &bv);

        return nv4_texel_at(nv4, t, tc, base, nv4_swizzle(iu, iv, wl, hl), bu | bv, key, killed);
    }
    if (t->center) {
        fu -= 0.5f;
        fv -= 0.5f;
    }
    {
        int      iu = nv4_f2i(floorf(fu));
        int      iv = nv4_f2i(floorf(fv));
        int      au = nv4_f2i((fu - (float) iu) * 256.0f);
        int      av = nv4_f2i((fv - (float) iv) * 256.0f);
        /* each axis wraps and swizzles once for the 2x2 footprint */
        int      bu0 = 0, bu1 = 0, bv0 = 0, bv1 = 0;
        uint32_t su0 = nv4_swz_u(nv4_wrap(iu, 1 << wl, t->wrap_u, &bu0), wl, hl);
        uint32_t su1 = nv4_swz_u(nv4_wrap(iu + 1, 1 << wl, t->wrap_u, &bu1), wl, hl);
        uint32_t sv0 = nv4_swz_v(nv4_wrap(iv, 1 << hl, t->wrap_v, &bv0), wl, hl);
        uint32_t sv1 = nv4_swz_v(nv4_wrap(iv + 1, 1 << hl, t->wrap_v, &bv1), wl, hl);
        uint32_t t00 = nv4_texel_at(nv4, t, tc, base, su0 | sv0, bu0 | bv0, key, killed);
        uint32_t t10 = nv4_texel_at(nv4, t, tc, base, su1 | sv0, bu1 | bv0, key, NULL);
        uint32_t t01 = nv4_texel_at(nv4, t, tc, base, su0 | sv1, bu0 | bv1, key, NULL);
        uint32_t t11 = nv4_texel_at(nv4, t, tc, base, su1 | sv1, bu1 | bv1, key, NULL);

        return nv4_lerp4(nv4_lerp4(t00, t10, au), nv4_lerp4(t01, t11, au), av);
    }
}

/* Samples at u,v with level of detail <lod> (log2 texels per pixel). */
static uint32_t
nv4_sample(nv4_t *nv4, const nv4_3d_tex_t *t, nv4_3d_tcache_t *tc, float u, float v, float lod, uint32_t key,
           int *killed)
{
    int filt;

    lod += t->lod_bias;
    if (lod <= 0.0f || t->levels == 1) {
        filt = (lod <= 0.0f) ? t->mag : t->min;
        return nv4_sample_level(nv4, t, tc, 0, u, v, (filt != 1) && (filt != 3) && (filt != 4), key, killed);
    }

    filt = t->min;
    switch (filt) {
        case 3: /* mip nearest */
        case 5: /* linear, mip nearest */
            {
                int l = nv4_f2i(lod + t->mip_round);

                if (l >= t->levels)
                    l = t->levels - 1;
                return nv4_sample_level(nv4, t, tc, l, u, v, filt == 5, key, killed);
            }
        case 4: /* mip linear */
        case 6: /* trilinear */
            {
                int l = nv4_f2i(lod);
                int f = nv4_f2i((lod - (float) l) * 256.0f);

                if (l >= t->levels - 1)
                    return nv4_sample_level(nv4, t, tc, t->levels - 1, u, v, filt == 6, key, killed);
                return nv4_lerp4(nv4_sample_level(nv4, t, tc, l, u, v, filt == 6, key, killed),
                                 nv4_sample_level(nv4, t, tc, l + 1, u, v, filt == 6, key, NULL), f);
            }
        default:
            return nv4_sample_level(nv4, t, tc, 0, u, v, filt == 2, key, killed);
    }
}

/* ------------------------------------------------------------------ */
/* Combining.                                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    int r, g, b, a;
} rgba_t;

static rgba_t
rgba(uint32_t c)
{
    rgba_t r = { (c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff, c >> 24 };

    return r;
}

/* DX5 texture blend, as Direct3D defines it. <mask>: the texel's mask bit,
   for the two mask modes */
static rgba_t
nv4_texblend(int mode, rgba_t t, rgba_t d, int tex_alpha, int mask)
{
    rgba_t o = d;

    switch (mode) {
        case 1: /* decal */
        case 7: /* copy */
            o = t;
            break;
        case 2: /* modulate */
            o.r = mul8(t.r, d.r);
            o.g = mul8(t.g, d.g);
            o.b = mul8(t.b, d.b);
            o.a = tex_alpha ? t.a : d.a;
            break;
        case 3: /* decal alpha */
            o.r = mul8(t.r, t.a) + mul8(d.r, 255 - t.a);
            o.g = mul8(t.g, t.a) + mul8(d.g, 255 - t.a);
            o.b = mul8(t.b, t.a) + mul8(d.b, 255 - t.a);
            o.a = d.a;
            break;
        case 4: /* modulate alpha */
            o.r = mul8(t.r, d.r);
            o.g = mul8(t.g, d.g);
            o.b = mul8(t.b, d.b);
            o.a = mul8(t.a, d.a);
            break;
        case 5: /* decal mask */
            if (mask) {
                o.r = t.r;
                o.g = t.g;
                o.b = t.b;
            }
            break;
        case 6: /* modulate mask */
            if (mask) {
                o.r = mul8(t.r, d.r);
                o.g = mul8(t.g, d.g);
                o.b = mul8(t.b, d.b);
            }
            break;
        case 8: /* add */
            o.r = clamp255(t.r + d.r);
            o.g = clamp255(t.g + d.g);
            o.b = clamp255(t.b + d.b);
            break;
        default:
            break;
    }
    return o;
}

/* One DX6 combiner: four arguments, out = op(a0*a1, a2*a3). <alpha>:
   the alpha combiner (one channel). */
static void
nv4_combine(uint32_t ctl, int alpha, const rgba_t *src, int *out)
{
    int prod[2][3];
    int v[4][3];

    for (int a = 0; a < 4; a++) {
        int    sel = (ctl >> (a * 8 + 2)) & ((a == 3) ? 7 : 0x3f);
        int    inv = (ctl >> (a * 8)) & 1;
        int    rep = ((ctl >> (a * 8 + 1)) & 1) || alpha;
        rgba_t s   = (sel >= 1 && sel <= 7) ? src[sel] : src[1];

        v[a][0] = rep ? s.a : s.r;
        v[a][1] = rep ? s.a : s.g;
        v[a][2] = rep ? s.a : s.b;
        if (inv)
            for (int c = 0; c < 3; c++)
                v[a][c] = 255 - v[a][c];
    }
    for (int c = 0; c < 3; c++) {
        int sum;

        prod[0][c] = mul8(v[0][c], v[1][c]);
        prod[1][c] = mul8(v[2][c], v[3][c]);
        sum        = prod[0][c] + prod[1][c];
        switch (ctl >> 29) {
            case 2:
                sum *= 2;
                break;
            case 3:
                sum *= 4;
                break;
            case 4:
                sum -= 128;
                break;
            case 5: /* mux: the input's alpha picks a product */
                sum = (src[4].a & 0x80) ? prod[1][c] : prod[0][c];
                break;
            case 6:
                sum = 255 - sum;
                break;
            case 7:
                sum = (sum - 128) * 2;
                break;
            default:
                break;
        }
        out[c] = clamp255(sum);
    }
}

static int
nv4_cmp(int func, uint32_t a, uint32_t ref)
{
    switch (func) {
        case 1:
            return 0;
        case 2:
            return a < ref;
        case 3:
            return a == ref;
        case 4:
            return a <= ref;
        case 5:
            return a > ref;
        case 6:
            return a != ref;
        case 7:
            return a >= ref;
        default:
            return 1;
    }
}

/* <c>: the constant colour's channel, <ca> its alpha */
static int
nv4_blend_factor(int f, int c, int ca, int sa, int da, int sc, int dc, int is_alpha)
{
    switch (f) {
        case 1:
            return 0;
        case 3:
            return sc;
        case 4:
            return 255 - sc;
        case 5:
            return sa;
        case 6:
            return 255 - sa;
        case 7:
            return da;
        case 8:
            return 255 - da;
        case 9:
            return dc;
        case 10:
            return 255 - dc;
        case 11:
            return is_alpha ? 255 : ((sa < 255 - da) ? sa : 255 - da);
        case 12:
            return c;
        case 13:
            return 255 - c;
        case 14:
            return ca;
        case 15:
            return 255 - ca;
        default:
            return 255;
    }
}

/* One channel through the blend equation */
static int
nv4_blend_channel(int eq, int s, int sf, int d, int df)
{
    switch (eq) {
        case NV4_BLEND_SUB:
            return clamp255(mul8(s, sf) - mul8(d, df));
        case NV4_BLEND_REVSUB:
            return clamp255(mul8(d, df) - mul8(s, sf));
        case NV4_BLEND_MIN:
            return (s < d) ? s : d;
        case NV4_BLEND_MAX:
            return (s > d) ? s : d;
        default:
            return clamp255(mul8(s, sf) + mul8(d, df));
    }
}

static int
nv4_stencil_op(int op, int s, int ref)
{
    switch (op) {
        case 2:
            return 0;
        case 3:
            return ref;
        case 4:
            return (s < 255) ? s + 1 : 255;
        case 5:
            return (s > 0) ? s - 1 : 0;
        case 6:
            return ~s & 0xff;
        case 7:
            return (s + 1) & 0xff;
        case 8:
            return (s - 1) & 0xff;
        default:
            return s;
    }
}

static const int dither4[4][4] = {
    { 0, 8, 2, 10 },
    { 12, 4, 14, 6 },
    { 3, 11, 1, 9 },
    { 15, 7, 13, 5 }
};

static uint32_t
nv4_pack_color(const nv4_3d_state_t *s, rgba_t c, int x, int y)
{
    if ((s->bpp == 2) && s->dither) {
        int d = dither4[y & 3][x & 3] >> 1; /* 0-7 */

        c.r = clamp255(c.r + d - 4);
        c.g = clamp255(c.g + ((s->col_fmt == 5) ? (d >> 1) - 2 : d - 4));
        c.b = clamp255(c.b + d - 4);
    }
    switch (s->col_fmt) {
        case 2:
        case 3:
            return ((c.r >> 3) << 10) | ((c.g >> 3) << 5) | (c.b >> 3) | ((s->col_fmt == 3) ? 0x8000 : 0);
        case 4:
            return ((c.r >> 3) << 10) | ((c.g >> 3) << 5) | (c.b >> 3) | ((c.a & 0x80) << 8);
        case 5:
            return ((c.r >> 3) << 11) | ((c.g >> 2) << 5) | (c.b >> 3);
        case 9:
        case 0xa:
            return ((uint32_t) (c.a >> 1) << 24) | (c.r << 16) | (c.g << 8) | c.b | ((s->col_fmt == 0xa) ? 0x80000000 : 0);
        case 0xc:
            return ((uint32_t) c.a << 24) | (c.r << 16) | (c.g << 8) | c.b;
        case 0xb:
            return 0xff000000 | (c.r << 16) | (c.g << 8) | c.b;
        default:
            return (c.r << 16) | (c.g << 8) | c.b;
    }
}

static rgba_t
nv4_unpack_color(const nv4_3d_state_t *s, uint32_t v)
{
    rgba_t c;

    switch (s->col_fmt) {
        case 2:
        case 3:
        case 4:
            c.r = ((v >> 10) & 0x1f) * 0x21 >> 2;
            c.g = ((v >> 5) & 0x1f) * 0x21 >> 2;
            c.b = (v & 0x1f) * 0x21 >> 2;
            c.a = (s->col_fmt == 4) ? ((v & 0x8000) ? 255 : 0) : 255;
            break;
        case 5:
            c.r = ((v >> 11) & 0x1f) * 0x21 >> 2;
            c.g = ((v >> 5) & 0x3f) * 0x41 >> 4;
            c.b = (v & 0x1f) * 0x21 >> 2;
            c.a = 255;
            break;
        default:
            c   = rgba(v);
            if (s->col_fmt == 9 || s->col_fmt == 0xa)
                c.a = ((v >> 24) & 0x7f) << 1 | ((v >> 30) & 1);
            else if (s->col_fmt != 0xc)
                c.a = 255;
            break;
    }
    return c;
}

/* ------------------------------------------------------------------ */
/* Shading.                                                            */
/* ------------------------------------------------------------------ */
/* log2 from the float's bits: the exponent plus the mantissa as a
   linear fraction. Unlike log2f, the result is the same on every host
   and in the GPU kernel. */
static float
nv4_log2_bits(float r)
{
    union {
        float    f;
        uint32_t u;
    } c = { r };

    return (float) ((int) (c.u >> 23) - 127) + (float) (c.u & 0x7fffff) * (1.0f / 8388608.0f);
}

static float
nv4_lod(const nv4_3d_tri_t *t, int au, int av, float q, float uq, float vq, int wl, int hl)
{
    float iq   = 1.0f / q;
    float iq2  = iq * iq;
    float dudx = (t->dx[au] * q - uq * t->dx[AT_Q]) * iq2 * (float) (1 << wl);
    float dvdx = (t->dx[av] * q - vq * t->dx[AT_Q]) * iq2 * (float) (1 << hl);
    float dudy = (t->dy[au] * q - uq * t->dy[AT_Q]) * iq2 * (float) (1 << wl);
    float dvdy = (t->dy[av] * q - vq * t->dy[AT_Q]) * iq2 * (float) (1 << hl);
    float rx   = dudx * dudx + dvdx * dvdx;
    float ry   = dudy * dudy + dvdy * dvdy;
    float r    = (rx > ry) ? rx : ry;

    return (r > 0.0f) ? 0.5f * nv4_log2_bits(r) : -16.0f;
}

/* A cube map's face for direction x,y,z (the major axis: +X, -X, +Y,
   -Y, +Z, -Z, as Direct3D and OpenGL number them) */
static int
nv10_cube_face(float x, float y, float z)
{
    float ax = fabsf(x), ay = fabsf(y), az = fabsf(z);

    if ((ax >= ay) && (ax >= az))
        return (x < 0.0f) ? 1 : 0;
    if (ay >= az)
        return (y < 0.0f) ? 3 : 2;
    return (z < 0.0f) ? 5 : 4;
}

/* the face coordinates 0-1 of direction x,y,z on face f */
static void
nv10_cube_st(int f, float x, float y, float z, float *s, float *t)
{
    float sc, tc, ma;

    switch (f) {
        case 0:
            sc = -z, tc = -y, ma = x;
            break;
        case 1:
            sc = z, tc = -y, ma = -x;
            break;
        case 2:
            sc = x, tc = z, ma = y;
            break;
        case 3:
            sc = x, tc = -z, ma = -y;
            break;
        case 4:
            sc = x, tc = -y, ma = z;
            break;
        default:
            sc = -x, tc = -y, ma = -z;
            break;
    }
    if (!(ma > 1e-20f))
        ma = 1e-20f;
    *s = 0.5f * (sc / ma + 1.0f);
    *t = 0.5f * (tc / ma + 1.0f);
}

/* Samples cube map <tx> of unit n at the pixel whose attributes are
   <at> (s, t, r times q: the direction needs no divide), its level of
   detail from the face coordinates one pixel right and down */
static uint32_t
nv10_sample_cube(nv4_t *nv4, const nv4_3d_tex_t *tx, nv4_3d_tcache_t *tc, const nv4_3d_tri_t *t, const float *at, int n)
{
    int          au = n ? AT_U1 : AT_U0, av = n ? AT_V1 : AT_V0, ar = n ? AT_RT1 : AT_RT0;
    int          f  = nv10_cube_face(at[au], at[av], at[ar]);
    float        s0, t0, s1, t1, s2, t2, sz = (float) (1 << tx->wlog);
    float        rx, ry, lod;
    nv4_3d_tex_t face = *tx;

    nv10_cube_st(f, at[au], at[av], at[ar], &s0, &t0);
    nv10_cube_st(f, at[au] + t->dx[au], at[av] + t->dx[av], at[ar] + t->dx[ar], &s1, &t1);
    nv10_cube_st(f, at[au] + t->dy[au], at[av] + t->dy[av], at[ar] + t->dy[ar], &s2, &t2);
    rx  = ((s1 - s0) * (s1 - s0) + (t1 - t0) * (t1 - t0)) * sz * sz;
    ry  = ((s2 - s0) * (s2 - s0) + (t2 - t0) * (t2 - t0)) * sz * sz;
    lod = (rx > ry) ? rx : ry;
    lod = (lod > 0.0f) ? 0.5f * nv4_log2_bits(lod) : -16.0f;
    face.cube = 0;
    face.offset += (uint32_t) f * tx->face_size;
    return nv4_sample(nv4, &face, tc, s0, t0, lod, 0, NULL);
}

/* NV10 register combiners (NVIDIA's NV_register_combiners), at the
   hardware's precision: a register component is signed 9-bit, -255..255
   for -1..1 in 1/255 steps; products round (signed, magnitude-symmetric,
   as mul8), and stage outputs are clamped back to -255..255 after the
   bias (-128, a half) and the scale. Integers only, so the GPU kernel
   (nv4_pgraph_3d_gpu.comp, rc_shade) computes the same bytes.
   Variables: 0 zero, 1/2 constant colours, 3 fog (fog colour, fog
   factor in alpha), 4 primary, 5 secondary, 8/9 textures, 12/13
   spare0/1 (spare0's alpha starts as texture 0's); the final combiner
   also reads 14 (spare0 + secondary) and 15 (E times F). */
typedef struct {
    int r, g, b, a;
} rcv_t;

/* a/255 * b/255 in 1/255 steps */
static int
nv10_rc_mul(int a, int b)
{
    int p = mul8((a < 0) ? -a : a, (b < 0) ? -b : b);

    return ((a < 0) != (b < 0)) ? -p : p;
}

static int
nv10_rc_map(int x, int m)
{
    int p = (x < 0) ? 0 : x;

    switch (m & 7) {
        case 0: /* UNSIGNED_IDENTITY */
            return p;
        case 1: /* UNSIGNED_INVERT */
            return 255 - ((p > 255) ? 255 : p);
        case 2: /* EXPAND_NORMAL */
            return 2 * p - 255;
        case 3: /* EXPAND_NEGATE */
            return 255 - 2 * p;
        case 4: /* HALF_BIAS_NORMAL */
            return p - 128;
        case 5: /* HALF_BIAS_NEGATE */
            return 128 - p;
        case 6: /* SIGNED_IDENTITY */
            return x;
        default: /* SIGNED_NEGATE */
            return -x;
    }
}

/* One input: an 8-bit field of the RC_IN words, variable 3:0, usage 4
   (RGB: replicate alpha; alpha: blue or alpha), mapping 7:5 */
static rcv_t
nv10_rc_in(const rcv_t *reg, uint32_t f, int alpha_portion)
{
    rcv_t v = reg[f & 0xf];
    rcv_t o;
    int   m = (f >> 5) & 7;

    if (alpha_portion) {
        o.a = nv10_rc_map((f & 0x10) ? v.a : v.b, m);
        o.r = o.g = o.b = o.a;
    } else if (f & 0x10) {
        o.r = o.g = o.b = nv10_rc_map(v.a, m);
        o.a = 0;
    } else {
        o.r = nv10_rc_map(v.r, m);
        o.g = nv10_rc_map(v.g, m);
        o.b = nv10_rc_map(v.b, m);
        o.a = 0;
    }
    return o;
}

/* An output: bias (bit 15: -1/2), scale (17:16: x1, x2, x4, x1/2,
   halving toward zero), clamped to [-1, 1] */
static int
nv10_rc_scale(int x, uint32_t out)
{
    if (out & (1u << 15))
        x -= 128;
    switch ((out >> 16) & 3) {
        case 1:
            x *= 2;
            break;
        case 2:
            x *= 4;
            break;
        case 3:
            x = (x < 0) ? -((-x) >> 1) : (x >> 1);
            break;
        default:
            break;
    }
    return (x < -255) ? -255 : ((x > 255) ? 255 : x);
}

static rcv_t
rcv(rgba_t c)
{
    return (rcv_t) { c.r, c.g, c.b, c.a };
}

static rgba_t
nv10_rc_shade(const nv4_3d_state_t *s, rgba_t prim, rgba_t sec, rgba_t t0, rgba_t t1, int fogf)
{
    rcv_t  reg[16];
    rgba_t out;

    memset(reg, 0, sizeof(reg));
    reg[1]    = rcv(rgba(s->rc_k[0]));
    reg[2]    = rcv(rgba(s->rc_k[1]));
    reg[3]    = rcv(rgba(s->fog_color));
    reg[3].a  = fogf;
    reg[4]    = rcv(prim);
    reg[5]    = rcv(sec);
    reg[8]    = rcv(t0);
    reg[9]    = rcv(t1);
    reg[12].a = reg[8].a;

    for (int st = 0; st < s->rc_stages; st++) {
        uint32_t ic = s->rc_in_c[st], ia = s->rc_in_a[st];
        uint32_t oc = s->rc_out_c[st], oa = s->rc_out_a[st];
        rcv_t    A = nv10_rc_in(reg, ic >> 24, 0), B = nv10_rc_in(reg, ic >> 16, 0);
        rcv_t    C = nv10_rc_in(reg, ic >> 8, 0), D = nv10_rc_in(reg, ic, 0);
        int      Aa = nv10_rc_in(reg, ia >> 24, 1).a, Ba = nv10_rc_in(reg, ia >> 16, 1).a;
        int      Ca = nv10_rc_in(reg, ia >> 8, 1).a, Da = nv10_rc_in(reg, ia, 1).a;
        int      mux = reg[12].a >= 128;
        rcv_t    ab, cd, sum;
        int      aba, cda, suma;

        /* RGB portion: products or dot products */
        if (oc & (1u << 13))
            ab.r = ab.g = ab.b = nv10_rc_mul(A.r, B.r) + nv10_rc_mul(A.g, B.g) + nv10_rc_mul(A.b, B.b);
        else {
            ab.r = nv10_rc_mul(A.r, B.r);
            ab.g = nv10_rc_mul(A.g, B.g);
            ab.b = nv10_rc_mul(A.b, B.b);
        }
        if (oc & (1u << 12))
            cd.r = cd.g = cd.b = nv10_rc_mul(C.r, D.r) + nv10_rc_mul(C.g, D.g) + nv10_rc_mul(C.b, D.b);
        else {
            cd.r = nv10_rc_mul(C.r, D.r);
            cd.g = nv10_rc_mul(C.g, D.g);
            cd.b = nv10_rc_mul(C.b, D.b);
        }
        if (oc & (1u << 14))
            sum = mux ? cd : ab;
        else {
            sum.r = ab.r + cd.r;
            sum.g = ab.g + cd.g;
            sum.b = ab.b + cd.b;
        }
        aba  = nv10_rc_mul(Aa, Ba);
        cda  = nv10_rc_mul(Ca, Da);
        suma = (oa & (1u << 14)) ? (mux ? cda : aba) : aba + cda;

        /* every output is computed before any is written */
        {
            int   o_ab = (oc >> 4) & 0xf, o_cd = oc & 0xf, o_sum = (oc >> 8) & 0xf;
            int   a_ab = (oa >> 4) & 0xf, a_cd = oa & 0xf, a_sum = (oa >> 8) & 0xf;
            rcv_t w_ab = { nv10_rc_scale(ab.r, oc), nv10_rc_scale(ab.g, oc), nv10_rc_scale(ab.b, oc), 0 };
            rcv_t w_cd = { nv10_rc_scale(cd.r, oc), nv10_rc_scale(cd.g, oc), nv10_rc_scale(cd.b, oc), 0 };
            rcv_t w_s  = { nv10_rc_scale(sum.r, oc), nv10_rc_scale(sum.g, oc), nv10_rc_scale(sum.b, oc), 0 };
            int   x_ab = nv10_rc_scale(aba, oa), x_cd = nv10_rc_scale(cda, oa), x_s = nv10_rc_scale(suma, oa);

            if (o_ab) {
                reg[o_ab].r = w_ab.r; reg[o_ab].g = w_ab.g; reg[o_ab].b = w_ab.b;
            }
            if (o_cd) {
                reg[o_cd].r = w_cd.r; reg[o_cd].g = w_cd.g; reg[o_cd].b = w_cd.b;
            }
            if (o_sum) {
                reg[o_sum].r = w_s.r; reg[o_sum].g = w_s.g; reg[o_sum].b = w_s.b;
            }
            if (a_ab)
                reg[a_ab].a = x_ab;
            if (a_cd)
                reg[a_cd].a = x_cd;
            if (a_sum)
                reg[a_sum].a = x_s;
        }
    }

    /* final combiner: A*B + (1-A)*C + D in RGB, G in alpha; its inputs
       are unsigned (identity or invert: the hardware keeps only the
       mapping's low bit) */
    {
        rcv_t E = nv10_rc_in(reg, (s->rc_f1 >> 24) & 0x3f, 0);
        rcv_t F = nv10_rc_in(reg, (s->rc_f1 >> 16) & 0x3f, 0);
        rcv_t A, B, C, D;
        int   G;

        reg[15].r = nv10_rc_mul(E.r, F.r);
        reg[15].g = nv10_rc_mul(E.g, F.g);
        reg[15].b = nv10_rc_mul(E.b, F.b);
        reg[14].r = reg[12].r + reg[5].r;
        reg[14].g = reg[12].g + reg[5].g;
        reg[14].b = reg[12].b + reg[5].b;
        if (s->rc_f1 & 0x80) {
            reg[14].r = (reg[14].r > 255) ? 255 : reg[14].r;
            reg[14].g = (reg[14].g > 255) ? 255 : reg[14].g;
            reg[14].b = (reg[14].b > 255) ? 255 : reg[14].b;
        }
        A = nv10_rc_in(reg, (s->rc_f0 >> 24) & 0x3f, 0);
        B = nv10_rc_in(reg, (s->rc_f0 >> 16) & 0x3f, 0);
        C = nv10_rc_in(reg, (s->rc_f0 >> 8) & 0x3f, 0);
        D = nv10_rc_in(reg, s->rc_f0 & 0x3f, 0);
        G = nv10_rc_in(reg, (s->rc_f1 >> 8) & 0x3f, 1).a;
        out.r = clamp255(nv10_rc_mul(A.r, B.r) + nv10_rc_mul(255 - A.r, C.r) + D.r);
        out.g = clamp255(nv10_rc_mul(A.g, B.g) + nv10_rc_mul(255 - A.g, C.g) + D.g);
        out.b = clamp255(nv10_rc_mul(A.b, B.b) + nv10_rc_mul(255 - A.b, C.b) + D.b);
        out.a = clamp255(G);
    }
    return out;
}

static void
nv4_3d_span(nv4_t *nv4, const nv4_3d_state_t *states, const nv4_3d_tri_t *tris, const nv4_3d_span_t *sp)
{
    const nv4_3d_tri_t   *t = &tris[sp->tri];
    const nv4_3d_state_t *s = &states[t->state];
    nv4_3d_tcache_t       tc[2] = { NV4_TCACHE_INIT, NV4_TCACHE_INIT };
    uint8_t              *vram  = nv4->svga.vram;
    uint32_t              vm    = nv4->vram_mask;
    float                 py    = (float) sp->y + s->origin - t->y0;

    for (int x = sp->x0; x < sp->x1; x++) {
        float    px = (float) x + s->origin - t->x0;
        float    at[AT_COUNT];
        rgba_t   d, spec, out, src[8];
        int      killed = 0;
        uint32_t ca     = s->col_base + nv4_3d_pix(s, s->col_pitch, x, sp->y);
        uint32_t za     = s->z_base + nv4_3d_pix(s, s->z_pitch, x, sp->y);
        uint32_t zold   = 0, znew = 0;
        uint32_t depth;
        int      sten   = 0;

        if (ca + s->bpp - 1 > s->col_lim)
            continue;
        if (s->fill) {
            uint32_t fv, kind;

            memcpy(&fv, &t->c[0], 4);
            memcpy(&kind, &t->c[NV4_FILL_KIND], 4);
            if (kind == NV4_FILL_ROP) {
                uint32_t r[7], dv = 0;
                int      k = 0;

                memcpy(r, &t->c[0], sizeof(r));
                if (r[6] & NV4_ROPFILL_PAT) {
                    int pi = ((r[6] & 3) == 1) ? (x & 63) : (((r[6] & 3) == 2) ? (sp->y & 63) : (((sp->y & 7) << 3) | (x & 7)));

                    k = (r[4 + (pi >> 5)] >> (pi & 31)) & 1;
                    if (r[6] & (k ? NV4_ROPFILL_SKIP1 : NV4_ROPFILL_SKIP0))
                        continue;
                }
                for (int i = 0; i < s->bpp; i++)
                    dv |= (uint32_t) vram[(ca + i) & vm] << (i * 8);
                fv = (dv & r[k * 2]) | (~dv & r[k * 2 + 1]);
            }
            for (int i = 0; i < s->bpp; i++)
                vram[(ca + i) & vm] = fv >> (i * 8);
            continue;
        }
        for (int i = 0; i < AT_PLAIN; i++)
            at[i] = t->c[i] + t->dx[i] * px + t->dy[i] * py;
        if (s->tex[0].cube || s->tex[1].cube)
            for (int i = AT_PLAIN; i < AT_COUNT; i++)
                at[i] = t->c[i] + t->dx[i] * px + t->dy[i] * py;
        if (at[AT_Q] <= 0.0f)
            at[AT_Q] = 1e-6f;

        /* depth */
        if (s->zfloat == 2) {
            /* NV10 W-buffer: the depth is w, 1/q; the vertices' 1/w was
               scaled so that w runs 0 to 1 over the buffer's range */
            float w = 1.0f / at[AT_Q];

            w     = (w < 0.0f) ? 0.0f : ((w > 1.0f) ? 1.0f : w);
            depth = (uint32_t) (w * ((s->bpp == 2) ? 65535.0f : 16777215.0f));
        } else if (s->zfloat) {
            float w = 1.0f - at[AT_Q];

            w     = (w < 0.0f) ? 0.0f : ((w > 1.0f) ? 1.0f : w);
            depth = (uint32_t) (w * ((s->bpp == 2) ? 65535.0f : 16777215.0f));
        } else {
            float z = at[AT_Z];

            z     = (z < 0.0f) ? 0.0f : ((z > 1.0f) ? 1.0f : z);
            depth = (uint32_t) (z * ((s->bpp == 2) ? 65535.0f : 16777215.0f));
        }
        if (s->z_on && (za + s->bpp - 1 <= s->z_lim)) {
            if (s->bpp == 2)
                zold = vram[za & vm] | (vram[(za + 1) & vm] << 8);
            else
                zold = vram[za & vm] | (vram[(za + 1) & vm] << 8) | (vram[(za + 2) & vm] << 16)
                    | ((uint32_t) vram[(za + 3) & vm] << 24);
        }
        /* the 32-bit depth buffer holds Z in bits 31:8 and stencil in
           7:0 (NVIDIA's driver reports Z mask 0xffffff00, stencil 0xff) */
        sten = (s->bpp == 4) ? (zold & 0xff) : 0;

        /* colors */
        if (t->cpersp) {
            float cq = 1.0f / at[AT_Q];

            for (int k = AT_R; k <= AT_FOG; k++)
                at[k] *= cq;
        }
        d.r    = clamp255(nv4_f2i(at[AT_R]));
        d.g    = clamp255(nv4_f2i(at[AT_G]));
        d.b    = clamp255(nv4_f2i(at[AT_B]));
        d.a    = clamp255(nv4_f2i(at[AT_A]));
        spec.r = clamp255(nv4_f2i(at[AT_SR]));
        spec.g = clamp255(nv4_f2i(at[AT_SG]));
        spec.b = clamp255(nv4_f2i(at[AT_SB]));
        spec.a = clamp255(nv4_f2i(at[AT_FOG]));

        /* textures */
        for (int n = 0; n < 2; n++) {
            const nv4_3d_tex_t *tx = &s->tex[n];
            float               iq;

            src[5 + n] = (rgba_t) { 255, 255, 255, 255 };
            if (!tx->on)
                continue;
            if (tx->cube) {
                src[5 + n] = rgba(nv10_sample_cube(nv4, tx, &tc[n], t, at, n));
                continue;
            }
            iq = s->persp ? 1.0f / at[AT_Q] : 1.0f;
            {
                int   au  = n ? AT_U1 : AT_U0;
                int   av  = n ? AT_V1 : AT_V0;
                float u   = at[au] * iq;
                float v   = at[av] * iq;
                float lod = nv4_lod(t, au, av, s->persp ? at[AT_Q] : 1.0f, at[au], at[av], tx->wlog, tx->hlog);

                src[5 + n] = rgba(nv4_sample(nv4, tx, &tc[n], u, v, lod, s->color_key[n], &killed));
            }
        }
        if (killed)
            continue;

        if (s->celsius)
            out = nv10_rc_shade(s, d, spec, src[5], src[6], spec.a);
        else if (s->dx6) {
            int    co[3], ao[3];
            rgba_t input = d;

            src[1] = (rgba_t) { 0, 0, 0, 0 };
            src[2] = rgba(s->factor);
            src[3] = d;
            src[7] = (rgba_t) { 0, 0, 0, 0 };
            for (int st = 0; st < 2; st++) {
                src[4] = input;
                nv4_combine(s->comb_c[st], 0, src, co);
                nv4_combine(s->comb_a[st], 1, src, ao);
                input.r = co[0];
                input.g = co[1];
                input.b = co[2];
                input.a = ao[0];
            }
            out = input;
        } else if (s->tex[0].on)
            /* Y8 has no mask bit: NVIDIA's OpenGL driver (21.83) draws GLQuake's Y8 light maps with
               decal mask, and expects every texel of them */
            out = nv4_texblend(s->texblend, src[5], d, s->tex[0].fmt == 2 || s->tex[0].fmt == 4 || s->tex[0].fmt == 6 || s->tex[0].fmt == 1,
                               (s->tex[0].fmt == 1) || (src[5].a & 0x80));
        else
            out = d;

        if (s->spec) {
            out.r = clamp255(out.r + spec.r);
            out.g = clamp255(out.g + spec.g);
            out.b = clamp255(out.b + spec.b);
        }
        if (s->fog) {
            rgba_t fc = rgba(s->fog_color);
            int    f  = spec.a;

            out.r = mul8(out.r, f) + mul8(fc.r, 255 - f);
            out.g = mul8(out.g, f) + mul8(fc.g, 255 - f);
            out.b = mul8(out.b, f) + mul8(fc.b, 255 - f);
        }

        if (s->atest && !nv4_cmp(s->afunc, out.a, s->aref))
            continue;

        /* stencil and depth */
        if (s->sten) {
            int pass = nv4_cmp(s->sfunc, s->sref & s->smask_r, sten & s->smask_r);

            if (!pass) {
                if (s->swrite) {
                    int ns = nv4_stencil_op(s->sop_fail, sten, s->sref);
                    sten   = (sten & ~s->smask_w) | (ns & s->smask_w);
                    zold   = (zold & 0xffffff00) | (uint32_t) sten;
                    for (int i = 0; i < 4; i++)
                        vram[(za + i) & vm] = zold >> (i * 8);
                }
                continue;
            }
        }
        {
            uint32_t zcur = (s->bpp == 2) ? zold : (zold >> 8);
            int      zpass = !s->zen || nv4_cmp(s->zfunc, depth, zcur);

            if (s->sten && s->swrite) {
                int ns = nv4_stencil_op(zpass ? s->sop_zpass : s->sop_zfail, sten, s->sref);
                sten   = (sten & ~s->smask_w) | (ns & s->smask_w);
            }
            znew = (s->bpp == 2) ? depth : ((depth << 8) | (uint32_t) sten);
            if (!zpass) {
                if (s->sten && s->swrite)
                    for (int i = 0; i < 4; i++)
                        vram[(za + i) & vm] = ((zold & 0xffffff00) | (uint32_t) sten) >> (i * 8);
                continue;
            }
            if (s->z_on && (s->zwrite || (s->sten && s->swrite)) && (za + s->bpp - 1 <= s->z_lim)) {
                if (!s->zwrite)
                    znew = (s->bpp == 2) ? zold : ((zold & 0xffffff00) | (uint32_t) sten);
                for (int i = 0; i < s->bpp; i++)
                    vram[(za + i) & vm] = znew >> (i * 8);
            }
        }

        /* framebuffer */
        {
            uint32_t old = 0;
            rgba_t   dst = { 0, 0, 0, 0 };
            uint32_t v;

            if (s->ablend || !(s->wr_r && s->wr_g && s->wr_b && s->wr_a)) {
                for (int i = 0; i < s->bpp; i++)
                    old |= (uint32_t) vram[(ca + i) & vm] << (i * 8);
                dst = nv4_unpack_color(s, old);
            }
            if (s->ablend) {
                rgba_t k = rgba(s->blend_color);
                int sfr = nv4_blend_factor(s->sblend, k.r, k.a, out.a, dst.a, out.r, dst.r, 0);
                int sfg = nv4_blend_factor(s->sblend, k.g, k.a, out.a, dst.a, out.g, dst.g, 0);
                int sfb = nv4_blend_factor(s->sblend, k.b, k.a, out.a, dst.a, out.b, dst.b, 0);
                int sfa = nv4_blend_factor(s->sblend, k.a, k.a, out.a, dst.a, out.a, dst.a, 1);
                int dfr = nv4_blend_factor(s->dblend, k.r, k.a, out.a, dst.a, out.r, dst.r, 0);
                int dfg = nv4_blend_factor(s->dblend, k.g, k.a, out.a, dst.a, out.g, dst.g, 0);
                int dfb = nv4_blend_factor(s->dblend, k.b, k.a, out.a, dst.a, out.b, dst.b, 0);
                int dfa = nv4_blend_factor(s->dblend, k.a, k.a, out.a, dst.a, out.a, dst.a, 1);

                out.r = nv4_blend_channel(s->blend_eq, out.r, sfr, dst.r, dfr);
                out.g = nv4_blend_channel(s->blend_eq, out.g, sfg, dst.g, dfg);
                out.b = nv4_blend_channel(s->blend_eq, out.b, sfb, dst.b, dfb);
                out.a = nv4_blend_channel(s->blend_eq, out.a, sfa, dst.a, dfa);
            }
            if (!s->wr_r)
                out.r = dst.r;
            if (!s->wr_g)
                out.g = dst.g;
            if (!s->wr_b)
                out.b = dst.b;
            if (!s->wr_a)
                out.a = dst.a;
            v = nv4_pack_color(s, out, x, sp->y);
            for (int i = 0; i < s->bpp; i++)
                vram[(ca + i) & vm] = v >> (i * 8);
        }
    }
    if (s->swz) {
        /* a row's pixels spread over the surface */
        for (int x = sp->x0; x < sp->x1; x++)
            nv4->svga.changedvram[((s->col_base + nv4_3d_pix(s, 0, x, sp->y)) & vm) >> 12]
                = nv4->svga.monitor->mon_changeframecount;
    } else {
        uint32_t row = s->col_base + (uint32_t) sp->y * s->col_pitch;
        uint32_t a0  = (row + sp->x0 * s->bpp) & vm;
        uint32_t a1  = (row + sp->x1 * s->bpp) & vm;

        for (uint32_t a = a0 & ~0xfffu; a <= a1; a += 0x1000)
            nv4->svga.changedvram[(a & vm) >> 12] = nv4->svga.monitor->mon_changeframecount;
    }
}

static uint64_t nv4_3d_now_us(void);

static void
nv4_3d_worker(void *priv)
{
    nv4_3d_worker_t *w   = (nv4_3d_worker_t *) priv;
    nv4_t           *nv4 = w->nv4;
    nv4_3d_batch_t  *b   = nv4->batch3d;

    for (;;) {
        thread_wait_event(w->wake, -1);
        thread_reset_event(w->wake);
        if (!b->run)
            break;
        for (int i = 0; i < b->fly.nspans; i++)
            if (((unsigned) b->fly.spans[i].y % (unsigned) b->nthreads) == (unsigned) w->id)
                nv4_3d_span(nv4, b->fly.states, b->fly.tris, &b->fly.spans[i]);
        thread_set_event(w->done);
    }
}

/* Hand the batch being filled to the worker threads */
static void
nv4_3d_fly_start(nv4_3d_batch_t *b)
{
    b->fly.states = b->states;
    b->fly.tris   = b->tris;
    b->fly.spans  = b->spans;
    b->fly.nspans = b->nspans;
    b->fly.busy   = 1;
    for (int i = 0; i < b->nthreads; i++)
        thread_set_event(b->workers[i].wake);
}

/* Wait for the worker threads' batch, if any */
static void
nv4_3d_fly_wait(nv4_3d_batch_t *b, int cause)
{
    uint64_t t0;

    if (!b->fly.busy)
        return;
    t0 = nv4_3d_now_us();
    for (int i = 0; i < b->nthreads; i++)
        thread_wait_event(b->workers[i].done, -1);
    for (int i = 0; i < b->nthreads; i++)
        thread_reset_event(b->workers[i].done);
    b->fly.busy = 0;
    if (cause >= 0) {
        b->st_sync_us[cause] += nv4_3d_now_us() - t0;
        b->st_sync_n[cause]++;
    }
}

/* Does the worker threads' batch read or write any of bytes lo..hi? */
static int
nv4_3d_fly_overlaps(const nv4_3d_batch_t *b, uint32_t lo, uint32_t hi)
{
    for (int i = 0; b->fly.busy && (i < b->fly.nranges); i++)
        if ((lo <= b->fly.hi[i]) && (b->fly.lo[i] <= hi))
            return 1;
    return 0;
}

/* Let the worker threads shade the batch being filled while emulation
   goes on, and fill the other set of arrays meanwhile. Until they are
   done nothing else may touch the bytes it reads or writes: its rows and
   the VRAM its textures read (nv4_3d_touch). Textures in system memory
   are not watched, so such a batch is never handed off this way. */
static void
nv4_3d_shade_async(nv4_3d_batch_t *b)
{
    b->fly.nranges = 0;
    for (int r = 0; r < b->nregions; r++)
        if (b->regions[r].wlo <= b->regions[r].whi) {
            b->fly.lo[b->fly.nranges]   = b->regions[r].wlo;
            b->fly.hi[b->fly.nranges++] = b->regions[r].whi;
        }
    if (b->tex_lo <= b->tex_hi) {
        b->fly.lo[b->fly.nranges]   = b->tex_lo;
        b->fly.hi[b->fly.nranges++] = b->tex_hi;
    }
    nv4_3d_fly_start(b);
    b->set ^= 1;
    b->states = b->set_states[b->set];
    b->tris   = b->set_tris[b->set];
    b->spans  = b->set_spans[b->set];
}

static void
nv4_3d_shade_threaded(nv4_3d_batch_t *b)
{
    nv4_3d_fly_start(b);
    nv4_3d_fly_wait(b, -1);
}

static void
nv4_3d_shade_serial(nv4_t *nv4, nv4_3d_batch_t *b)
{
    for (int i = 0; i < b->nspans; i++)
        nv4_3d_span(nv4, b->states, b->tris, &b->spans[i]);
}

/* Shade on the GPU or the worker threads. 0: neither took the batch,
   VRAM is untouched. */
static int
nv4_3d_shade_parallel(nv4_t *nv4, nv4_3d_batch_t *b)
{
    if (b->gpu) {
        if (nv4_gpu_shade(b->gpu, nv4, b))
            return 1;
        /* the CPU draws it: the GPU's batches in flight first */
        nv4_gpu_wait(b->gpu, nv4);
    }
    /* the threads own rows, which a batch whose rows alias does not
       have; the GPU takes it as one workgroup in order */
    if ((b->nthreads > 1) && !b->serial) {
        nv4_3d_shade_threaded(b);
        return 1;
    }
    return 0;
}

/* Shade in parallel, keep the result, shade the same batch serially
   from the same starting VRAM and compare: the bytes of the batch's
   regions, which are all the parallel paths may write (the GPU copies
   back only those), or all of VRAM every NV4_VERIFY_FULL_EVERY flushes,
   for rows that alias (no regions to go by) and with "full", which also
   catches a write outside them. */
static void
nv4_3d_shade_verify(nv4_t *nv4, nv4_3d_batch_t *b)
{
    uint32_t lo[B3D_REGIONS], hi[B3D_REGIONS];
    int      n     = 0;
    int      full  = b->verify_full || b->serial || !(b->vflushes % NV4_VERIFY_FULL_EVERY);
    uint32_t bad   = 0;
    uint32_t first = 0;

    for (int r = 0; !full && (r < b->nregions); r++) {
        if (b->regions[r].wlo > b->regions[r].whi)
            continue;
        if (b->regions[r].whi >= nv4->vram_size)
            full = 1;
        lo[n]   = b->regions[r].wlo;
        hi[n++] = b->regions[r].whi;
    }
    if (full) {
        lo[0] = 0;
        hi[0] = nv4->vram_size - 1;
        n     = 1;
    }
    for (int i = 0; i < n; i++)
        memcpy(b->vsnap + lo[i], nv4->svga.vram + lo[i], hi[i] - lo[i] + 1);
    if (!nv4_3d_shade_parallel(nv4, b)) {
        nv4_3d_shade_serial(nv4, b);
        return;
    }
    if (b->gpu)
        nv4_gpu_wait(b->gpu, nv4);
    for (int i = 0; i < n; i++) {
        memcpy(b->vres + lo[i], nv4->svga.vram + lo[i], hi[i] - lo[i] + 1);
        memcpy(nv4->svga.vram + lo[i], b->vsnap + lo[i], hi[i] - lo[i] + 1);
    }
    nv4_3d_shade_serial(nv4, b);
    for (int i = 0; i < n; i++) {
        if (!memcmp(b->vres + lo[i], nv4->svga.vram + lo[i], hi[i] - lo[i] + 1))
            continue;
        for (uint32_t a = lo[i]; a <= hi[i]; a++)
            if (b->vres[a] != nv4->svga.vram[a]) {
                if (!bad)
                    first = a;
                bad++;
            }
    }
    b->vflushes++;
    if (full)
        b->vfull++;
    if (bad) {
        b->vbad++;
        pclog("nv4 3D verify: flush %u: %u bytes differ, first at %06x (parallel %02x, serial %02x), %d spans%s\n",
              b->vflushes, bad, first, b->vres[first], nv4->svga.vram[first], b->nspans, b->serial ? ", rows alias" : "");
    }
    if (!(b->vflushes % 1000))
        pclog("nv4 3D verify: %u flushes (%u over all of VRAM), %u differed\n", b->vflushes, b->vfull, b->vbad);
}

/* NV4_3D_RECORD: the batch, the VRAM bytes it can reach (its regions;
   all of VRAM when its rows alias) and its textures' bytes, as they
   are before it is shaded (the format is with NV4_REC_MAGIC). */
static void
nv4_3d_rec_u32(FILE *f, uint32_t v)
{
    fwrite(&v, 4, 1, f);
}

static void
nv4_3d_record(nv4_t *nv4, nv4_3d_batch_t *b)
{
    char  path[600];
    FILE *f;

    if ((b->rec_seen++ % b->rec_every) || (b->rec_done >= b->rec_max))
        return;
    snprintf(path, sizeof(path), "%s/nv4-batch-%06u.bin", b->rec_dir, b->rec_done);
    if (!(f = fopen(path, "wb"))) {
        pclog("nv4 3D: cannot record to %s\n", path);
        b->rec_max = 0;
        return;
    }
    b->rec_done++;
    nv4_3d_rec_u32(f, NV4_REC_MAGIC);
    nv4_3d_rec_u32(f, NV4_REC_VERSION);
    nv4_3d_rec_u32(f, sizeof(nv4_3d_state_t));
    nv4_3d_rec_u32(f, sizeof(nv4_3d_tri_t));
    nv4_3d_rec_u32(f, sizeof(nv4_3d_span_t));
    nv4_3d_rec_u32(f, sizeof(nv4_3d_region_t));
    nv4_3d_rec_u32(f, nv4->vram_size);
    nv4_3d_rec_u32(f, nv4->vram_mask);
    nv4_3d_rec_u32(f, b->nstates);
    nv4_3d_rec_u32(f, b->ntris);
    nv4_3d_rec_u32(f, b->nspans);
    nv4_3d_rec_u32(f, b->nregions);
    nv4_3d_rec_u32(f, b->serial);
    nv4_3d_rec_u32(f, b->parallel);
    nv4_3d_rec_u32(f, b->tex_lo);
    nv4_3d_rec_u32(f, b->tex_hi);
    fwrite(b->states, sizeof(nv4_3d_state_t), b->nstates, f);
    fwrite(b->tris, sizeof(nv4_3d_tri_t), b->ntris, f);
    fwrite(b->spans, sizeof(nv4_3d_span_t), b->nspans, f);
    fwrite(b->regions, sizeof(nv4_3d_region_t), b->nregions, f);

    /* VRAM */
    if (b->serial || !b->parallel) {
        nv4_3d_rec_u32(f, NV4_REC_VRAM);
        nv4_3d_rec_u32(f, 0);
        nv4_3d_rec_u32(f, nv4->vram_size);
        fwrite(nv4->svga.vram, 1, nv4->vram_size, f);
    } else
        for (int r = 0; r < b->nregions; r++) {
            uint32_t lo = b->regions[r].wlo, hi = b->regions[r].whi;

            if ((lo > hi) || (hi >= nv4->vram_size))
                continue;
            nv4_3d_rec_u32(f, NV4_REC_VRAM);
            nv4_3d_rec_u32(f, lo);
            nv4_3d_rec_u32(f, hi - lo + 1);
            fwrite(nv4->svga.vram + lo, 1, hi - lo + 1, f);
        }

    /* textures, a page of their window at a time */
    for (int i = 0; i < b->nstates; i++)
        for (int n = 0; n < 2; n++) {
            const nv4_3d_tex_t *t = &b->states[i].tex[n];

            for (uint32_t done = 0; t->on && (done < t->size);) {
                uint32_t off   = t->offset + done;
                uint32_t left  = nv4_dma_page_left(nv4, t->dma, off);
                uint32_t chunk = left;
                uint32_t addr, ra;
                int      target;
                uint8_t  bytes[0x1000];

                if (!chunk || (chunk > 0x1000))
                    break;
                if (chunk > t->size - done)
                    chunk = t->size - done;
                if (nv4_dma_translate(nv4, t->dma, off, 0, &addr, &target) == NV4_DMA_OK) {
                    if (!target) {
                        for (uint32_t k = 0; k < chunk; k++)
                            bytes[k] = nv4->svga.vram[(addr + k) & nv4->vram_mask];
                    } else {
                        if (agpgart_resolve(addr & ~0xfffu, &ra))
                            addr = ra | (addr & 0xfff);
                        for (uint32_t k = 0; k < chunk; k++)
                            bytes[k] = mem_readb_phys(addr + k);
                    }
                    nv4_3d_rec_u32(f, NV4_REC_TEX);
                    nv4_3d_rec_u32(f, t->dma);
                    nv4_3d_rec_u32(f, off);
                    nv4_3d_rec_u32(f, left);
                    nv4_3d_rec_u32(f, chunk);
                    nv4_3d_rec_u32(f, addr);
                    nv4_3d_rec_u32(f, target);
                    fwrite(bytes, 1, chunk, f);
                }
                done += chunk;
            }
        }
    fclose(f);
    if (b->rec_done == b->rec_max)
        pclog("nv4 3D: recorded %u batches in %s\n", b->rec_done, b->rec_dir);
}

static uint64_t
nv4_3d_now_us(void)
{
    struct timespec ts;

    timespec_get(&ts, TIME_UTC);
    return (uint64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

/* For the debug hook: what the flushes cost on the host. */
void
nv4_3d_stats(nv4_t *nv4)
{
    static uint64_t t_last, tsc_last;
    nv4_3d_batch_t *b   = nv4->batch3d;
    uint64_t        now = nv4_3d_now_us();

    if (!b)
        return;
    /* emulation speed: guest time (CPU cycles) over host time; and the
       guest's frames per host second */
    if (t_last && (now > t_last))
        pclog("nv4 3D: speed %.0f%%, %u vertical blanks in %llu ms (%.1f per second)\n",
              100.0 * ((double) (tsc - tsc_last) / cpuclock) / ((double) (now - t_last) / 1e6), nv4->dbg_vblanks,
              (unsigned long long) ((now - t_last) / 1000), nv4->dbg_vblanks * 1e6 / (double) (now - t_last));
    t_last           = now;
    tsc_last         = tsc;
    nv4->dbg_vblanks = 0;
    pclog("nv4 3D: %d threads%s, %llu flushes, %llu spans, %llu us shading, %llu triangles without a colour surface\n",
          b->nthreads, b->gpu ? " + GPU" : "", (unsigned long long) b->st_flushes, (unsigned long long) b->st_spans,
          (unsigned long long) b->st_us, (unsigned long long) b->st_nosurf);
    if (b->gpu) {
        uint64_t n, f;

        nv4_gpu_counts(b->gpu, &n, &f);
        pclog("nv4 3D: GPU took %llu batches, left %llu to the CPU\n", (unsigned long long) n, (unsigned long long) f);
        for (int i = 0; i < NV4_SYNC_CAUSES; i++)
            if (b->st_sync_n[i])
                pclog("nv4 3D: waited for the GPU %u times, %llu us, for %s %02x\n", b->st_sync_n[i],
                      (unsigned long long) b->st_sync_us[i],
                      (i == NV4_SYNC_LFB) ? "LFB" : ((i == NV4_SYNC_VGA) ? "VGA" : ((i == NV4_SYNC_VBLANK) ? "vblank" : "class")),
                      i & 0xff);
        memset(b->st_sync_us, 0, sizeof(b->st_sync_us));
        memset(b->st_sync_n, 0, sizeof(b->st_sync_n));
    }
    if (b->st_serial)
        pclog("nv4 3D: %llu flushes (%llu spans) whose rows alias\n", (unsigned long long) b->st_serial,
              (unsigned long long) b->st_serial_spans);
    b->st_flushes = b->st_spans = b->st_us = b->st_nosurf = b->st_serial = b->st_serial_spans = 0;
}

/* Finish a queued blit after the batches it reads, before any later
   batch can change its source or sample its destination. */
static void
nv4_3d_copy_wait(nv4_t *nv4)
{
    nv4_3d_batch_t *b = nv4->batch3d;
    if (!b || !b->copy.pending)
        return;
    nv4_3d_fly_wait(b, -1);
    if (b->gpu)
        nv4_gpu_wait(b->gpu, nv4);
    for (uint32_t y = 0; y < b->copy.rows; y++) {
        uint32_t dst = b->copy.dst + y * b->copy.dpitch;
        memcpy(nv4->svga.vram + dst, nv4->svga.vram + b->copy.src + y * b->copy.spitch, b->copy.len);
        for (uint32_t pg = dst >> 12; pg <= ((dst + b->copy.len - 1) >> 12); pg++)
            nv4->svga.changedvram[pg] = nv4->svga.monitor->mon_changeframecount;
    }
    b->copy.pending = 0;
}

static void
nv4_3d_copy_touch(nv4_t *nv4, uint32_t lo, uint32_t hi)
{
    nv4_3d_batch_t *b = nv4->batch3d;
    if (b && b->copy.pending
        && (nv4_3d_meets(lo, hi, b->copy.src, b->copy.shi)
            || nv4_3d_meets(lo, hi, b->copy.dst, b->copy.dhi)))
        nv4_3d_copy_wait(nv4);
}

/* The caller has checked surface bounds and disjoint byte ranges. */
int
nv4_3d_copy(nv4_t *nv4, uint32_t src, uint32_t dst, uint32_t spitch, uint32_t dpitch, uint32_t len, uint32_t rows)
{
    nv4_3d_batch_t *b   = nv4->batch3d;
    uint32_t        shi = src + (rows - 1) * spitch + len - 1;
    uint32_t        dhi = dst + (rows - 1) * dpitch + len - 1;
    if (!b)
        return 0;
    nv4_3d_copy_wait(nv4);
    nv4_3d_flush(nv4);
    if (!nv4_3d_fly_overlaps(b, src, shi) && !nv4_3d_fly_overlaps(b, dst, dhi)
        && !(b->gpu && (nv4_gpu_pending_overlaps(b->gpu, src, shi) || nv4_gpu_pending_overlaps(b->gpu, dst, dhi))))
        return 0;
    /* Beige: only GPU batches touch it: the GPU copies it after them */
    if (b->gpu && !nv4_3d_fly_overlaps(b, src, shi) && !nv4_3d_fly_overlaps(b, dst, dhi)
        && nv4_gpu_copy(b->gpu, nv4, src, dst, spitch, dpitch, len, rows))
        return 1;
    b->copy.src     = src;
    b->copy.dst     = dst;
    b->copy.spitch  = spitch;
    b->copy.dpitch  = dpitch;
    b->copy.len     = len;
    b->copy.rows    = rows;
    b->copy.shi     = shi;
    b->copy.dhi     = dhi;
    b->copy.pending = 1;
    return 1;
}

void
nv4_3d_flush(nv4_t *nv4)
{
    nv4_3d_batch_t *b = nv4->batch3d;
    uint64_t        t0;

    /* NV10 vertices queued for T&L make their triangles first */
    if (nv4->tlq)
        nv10_tl_drain(nv4);
    /* 2D pixels waiting to join come first */
    nv4_pgraph_2d_flush_run(nv4);
    if (!b || (!b->nspans && !b->ntris && !b->nstates))
        return;
    nv4_3d_copy_wait(nv4);
    t0 = nv4_3d_now_us();
    if (b->rec_max)
        nv4_3d_record(nv4, b);
    if (b->parallel && b->serial) {
        b->st_serial++;
        b->st_serial_spans += b->nspans;
    }
    /* one batch in flight at a time, and none while this one is drawn
       any other way */
    nv4_3d_fly_wait(b, -1);
    b->st_flushes++;
    b->st_spans += b->nspans;
    if (b->async && !b->serial && !b->bus_tex && (b->nspans > 1))
        nv4_3d_shade_async(b);
    else if (b->parallel && (!b->serial || b->gpu) && (b->nspans > 1)) {
        if (b->verify)
            nv4_3d_shade_verify(nv4, b);
        else if (!nv4_3d_shade_parallel(nv4, b))
            nv4_3d_shade_serial(nv4, b);
    } else {
        /* the CPU draws into VRAM: the GPU's batch in flight first */
        if (b->gpu)
            nv4_gpu_wait(b->gpu, nv4);
        nv4_3d_shade_serial(nv4, b);
    }
    b->st_us += nv4_3d_now_us() - t0;
    b->nspans   = 0;
    b->ntris    = 0;
    b->nstates  = 0;
    b->nregions = 0;
    b->serial   = 0;
    b->tex_lo   = 0xffffffff;
    b->tex_hi   = 0;
    b->bus_tex  = 0;
    for (int c = 0; c < NV4_CHANNELS; c++) {
        nv4->d3d[c].state = -1;
        if (nv4->cel)
            nv4->cel[c].state = -1;
    }
}

static void nv4_3d_triangle(nv4_t *nv4, int chid, int cls, int i0, int i1, int i2);

/* A Celsius triangle: three vertices in the TNT's TL form, drawn with
   the channel's Celsius draw state through the DX6 triangle setup. The
   DX5/DX6 classes' own vertices and state index are kept aside. */
int nv10_cel_dbg_tris = -1; /* triangles still logged (NV10_CEL_DEBUG, debug_cmd "dev celtris N") */
int nv10_pick_x, nv10_pick_y, nv10_pick_n; /* debug_cmd "dev pick X Y N": the next N triangles over pixel X, Y */
uint32_t nv10_dbg_idx[3], nv10_dbg_off;    /* the last three vertex buffer indices and their offset */

static int
nv10_pick_hit(const nv4_d3d_vtx_t *a, const nv4_d3d_vtx_t *b, const nv4_d3d_vtx_t *c)
{
    float px = nv10_pick_x + 0.5f, py = nv10_pick_y + 0.5f;
    float e0 = (b->sx - a->sx) * (py - a->sy) - (b->sy - a->sy) * (px - a->sx);
    float e1 = (c->sx - b->sx) * (py - b->sy) - (c->sy - b->sy) * (px - b->sx);
    float e2 = (a->sx - c->sx) * (py - c->sy) - (a->sy - c->sy) * (px - c->sx);

    return ((e0 >= 0) && (e1 >= 0) && (e2 >= 0)) || ((e0 <= 0) && (e1 <= 0) && (e2 <= 0));
}

void
nv4_3d_cel_triangle(nv4_t *nv4, int chid, nv10_cel_t *c, const nv4_d3d_vtx_t *v0, const nv4_d3d_vtx_t *v1,
                    const nv4_d3d_vtx_t *v2)
{
    nv4_d3d_t     *d = &nv4->d3d[chid];
    nv4_d3d_vtx_t  keep[3];
    int            saved   = d->state;
    uint64_t       flushes = nv4->batch3d ? nv4->batch3d->st_flushes : 0;

    memcpy(keep, d->vtx, sizeof(keep));
    d->vtx[0]    = *v0;
    d->vtx[1]    = *v1;
    d->vtx[2]    = *v2;
    d->state     = c->state;
    nv4->cel_cur = c;
    nv4_3d_triangle(nv4, chid, 0x56, 0, 1, 2);
    c->state = d->state;
    {
        int dbg;

        if (nv10_cel_dbg_tris < 0)
            nv10_cel_dbg_tris = getenv("NV10_CEL_DEBUG") ? atoi(getenv("NV10_CEL_DEBUG")) : 0;
        dbg = nv10_cel_dbg_tris;
        if ((nv10_pick_n > 0) && nv4->batch3d && (c->state >= 0) && nv10_pick_hit(v0, v1, v2)) {
            const nv4_3d_state_t *s = &nv4->batch3d->states[c->state];

            nv10_pick_n--;
            pclog("nv10 pick: prim %d off %08x idx %u %u %u (%.1f,%.1f %.4f %.4f c%08x s%08x t%.3f,%.3f) (%.1f,%.1f %.4f %.4f c%08x) "
                  "(%.1f,%.1f %.4f %.4f c%08x) z %d/%d/%d blend %d %d/%d tex %08x f %08x\n",
                  c->prim, nv10_dbg_off, nv10_dbg_idx[0], nv10_dbg_idx[1], nv10_dbg_idx[2], v0->sx, v0->sy, v0->sz, v0->rhw,
                  v0->color, v0->specular, v0->tu[0], v0->tv[0], v1->sx, v1->sy, v1->sz, v1->rhw, v1->color, v2->sx, v2->sy,
                  v2->sz, v2->rhw, v2->color, s->z_on, s->zen, s->zwrite, s->ablend, s->sblend, s->dblend, s->tex[0].offset,
                  s->rc_f0);
            pclog("nv10 pick:   r %.3f %.3f %.3f\n", v0->tr[0], v1->tr[0], v2->tr[0]);
            /* the channel's Celsius methods as the triangle saw them */
            for (uint32_t m = 0x180; m < 0xd40; m += 32) {
                int nz = 0;

                for (int k = 0; k < 8; k++)
                    nz |= (c->r[(m >> 2) + k] != 0);
                if (nz)
                    pclog("nv10 pick:   %03x: %08x %08x %08x %08x %08x %08x %08x %08x\n", m, c->r[m >> 2],
                          c->r[(m >> 2) + 1], c->r[(m >> 2) + 2], c->r[(m >> 2) + 3], c->r[(m >> 2) + 4],
                          c->r[(m >> 2) + 5], c->r[(m >> 2) + 6], c->r[(m >> 2) + 7]);
            }
        }
        if ((dbg > 0) && nv4->batch3d && (c->state >= 0)) {
            const nv4_3d_state_t *s = &nv4->batch3d->states[c->state];

            nv10_cel_dbg_tris--;
            pclog("nv10 cel: tri (%.1f,%.1f %.3f %.3f c%08x s%08x t%.3f,%.3f,%.3f) (%.1f,%.1f t%.3f,%.3f,%.3f) (%.1f,%.1f)\n",
                  v0->sx, v0->sy, v0->sz, v0->rhw, v0->color, v0->specular, v0->tu[0], v0->tv[0], v0->tr[0], v1->sx,
                  v1->sy, v1->tu[0], v1->tv[0], v1->tr[0], v2->sx, v2->sy);
            pclog("nv10 cel:   state col %08x pitch %u fmt %x clip %d,%d-%d,%d z %d/%d/%d tex0 %d fmt %d dma %04x off %08x "
                  "%dx%d rc %d in %08x/%08x out %08x/%08x f %08x/%08x cull %d blend %d %d/%d\n",
                  s->col_base, s->col_pitch, s->col_fmt, s->cx0, s->cy0, s->cx1, s->cy1, s->z_on, s->zen, s->zwrite,
                  s->tex[0].on, s->tex[0].fmt, s->tex[0].dma, s->tex[0].offset, 1 << s->tex[0].wlog, 1 << s->tex[0].hlog,
                  s->rc_stages, s->rc_in_c[0], s->rc_in_a[0], s->rc_out_c[0], s->rc_out_a[0], s->rc_f0, s->rc_f1, s->cull,
                  s->ablend, s->sblend, s->dblend);
        }
    }
    /* a flush on the way dropped every state index */
    d->state = (nv4->batch3d && (nv4->batch3d->st_flushes != flushes)) ? -1 : saved;
    memcpy(d->vtx, keep, sizeof(keep));
}

/* Draw the batch and, when the GPU has one in flight, wait for its
   pixels: for anything that reads or writes VRAM itself. */
static void
nv4_3d_gpu_wait(nv4_t *nv4, int cause, uint32_t lo, uint32_t hi)
{
    nv4_3d_batch_t *b  = nv4->batch3d;
    uint64_t        t0 = nv4_3d_now_us();

    if (!nv4_gpu_pending_overlaps(b->gpu, lo, hi))
        return;
    nv4_gpu_wait_range(b->gpu, nv4, lo, hi); /* Beige: only the batches reaching lo..hi */
    b->st_sync_us[cause] += nv4_3d_now_us() - t0;
    b->st_sync_n[cause]++;
}

/* System-memory textures can be changed after a notify without a VRAM
   access to order them. Submit those now to capture their bytes; VRAM
   textures stay protected by the batch's tracked ranges. */
void
nv4_3d_notify(nv4_t *nv4)
{
    /* vertices still queued for T&L may use such a texture too */
    if (nv4->tlq)
        nv10_tl_drain(nv4);
    if (nv4->batch3d && nv4->batch3d->bus_tex)
        nv4_3d_flush(nv4);
}

void
nv4_3d_sync(nv4_t *nv4, int cause)
{
    nv4_3d_flush(nv4);
    nv4_3d_copy_wait(nv4);
    if (nv4->batch3d)
        nv4_3d_fly_wait(nv4->batch3d, cause);
    if (nv4->batch3d && nv4->batch3d->gpu)
        nv4_3d_gpu_wait(nv4, cause, 0, 0xffffffff);
}

/* Vertical blank: the batch is drawn, and waited for only if it draws
   into the scanned-out bytes lo..hi (a back buffer can stay in
   flight). */
void
nv4_3d_vblank(nv4_t *nv4, uint32_t lo, uint32_t hi)
{
    nv4_3d_flush(nv4);
    nv4_3d_copy_touch(nv4, lo, hi);
    if (nv4->batch3d && nv4_3d_fly_overlaps(nv4->batch3d, lo, hi))
        nv4_3d_fly_wait(nv4->batch3d, NV4_SYNC_VBLANK);
    if (nv4->batch3d && nv4->batch3d->gpu && nv4_gpu_pending_overlaps(nv4->batch3d->gpu, lo, hi))
        nv4_3d_gpu_wait(nv4, NV4_SYNC_VBLANK, lo, hi);
}

/* ------------------------------------------------------------------ */
/* Setup.                                                              */
/* ------------------------------------------------------------------ */
static int64_t
floordiv(int64_t a, int64_t b)
{
    int64_t q = a / b;

    if ((a % b) && ((a < 0) != (b < 0)))
        q--;
    return q;
}

/* Plane equation of one attribute over the triangle. */
static void
nv4_plane(nv4_3d_tri_t *t, int at, float a0, float a1, float a2, float x10, float y10, float x20, float y20, float inv)
{
    t->c[at]  = a0;
    t->dx[at] = ((a1 - a0) * y20 - (a2 - a0) * y10) * inv;
    t->dy[at] = ((a2 - a0) * x10 - (a1 - a0) * x20) * inv;
}

/* Are the colours, the specular colour and the fog factor interpolated
   with perspective, as the texture coordinates are? On the GeForce 256
   they are: NVIDIA's OpenGL drivers (5.32 to 71.89) give it a fogged
   floor as two large triangles with a fog factor per vertex, which only
   then comes out as the fog of each pixel's own distance. The TNT family
   does the same by NVIDIA's product overviews of the TNT and the Vanta
   (fog and light are listed as perspective correct per pixel), and
   NVIDIA's open OpenGL driver hands its triangles over with 1/w at every
   vertex, textured or not, and colours and fog as they are. No picture
   of a real card has confirmed it. Linear where it makes no difference
   (one 1/w or one colour), or where the 1/w can't be divided by. */
static int
nv4_3d_colours_persp(const nv4_3d_state_t *s, const nv4_d3d_vtx_t *const *v)
{
    int same_q = (v[0]->rhw == v[1]->rhw) && (v[0]->rhw == v[2]->rhw);
    int same_c = s->flat || ((v[0]->color == v[1]->color) && (v[0]->color == v[2]->color)
                             && !(((v[0]->specular ^ v[1]->specular) | (v[0]->specular ^ v[2]->specular)) & 0xffffff));
    int same_f = !(((v[0]->specular ^ v[1]->specular) | (v[0]->specular ^ v[2]->specular)) >> 24);

    if (!s->persp || same_q || (same_c && same_f))
        return 0;
    for (int i = 0; i < 3; i++)
        if (!((v[i]->rhw > 1e-30f) && (v[i]->rhw < 1e30f)))
            return 0;
    return 1;
}

static void
nv4_3d_triangle(nv4_t *nv4, int chid, int cls, int i0, int i1, int i2)
{
    nv4_3d_batch_t      *b = nv4->batch3d;
    nv4_d3d_t           *d = &nv4->d3d[chid];
    const nv4_3d_state_t *s;
    const nv4_d3d_vtx_t *v[3];
    nv4_3d_tri_t        *t;
    int32_t              X[3], Y[3];
    int64_t              area;
    float                inv, x10, y10, x20, y20;
    int32_t              ymin, ymax;
    int                  off16;
    uint64_t             px = 0;
    int                  runs[9][2], nruns;
    struct {
        int64_t k, c, dc, q, rem, dq, dr, den;
        int     lower;
    } edge[3];

    if (!b)
        return;
    if (d->state < 0) {
        d->state = nv4_3d_make_state(nv4, b, cls, d);
        if (d->state < 0)
            return;
    }
    s    = &b->states[d->state];
    v[0] = &d->vtx[i0];
    v[1] = &d->vtx[i1];
    v[2] = &d->vtx[i2];

    /* 12.4 fixed point */
    for (int i = 0; i < 3; i++) {
        float fx = v[i]->sx * 16.0f;
        float fy = v[i]->sy * 16.0f;

        if (!(fx > -65536.0f && fx < 65536.0f) || !(fy > -65536.0f && fy < 65536.0f))
            return;
        X[i] = (int32_t) lrintf(fx);
        Y[i] = (int32_t) lrintf(fy);
    }
    area = (int64_t) (X[1] - X[0]) * (Y[2] - Y[0]) - (int64_t) (X[2] - X[0]) * (Y[1] - Y[0]);
    if (!area)
        return;
    /* y grows down: a positive area runs clockwise on screen */
    if ((s->cull == 2) && (area > 0))
        return;
    if ((s->cull == 3) && (area < 0))
        return;

    if ((b->ntris >= B3D_TRIS) || (b->nspans + 4096 * (s->nwin ? 9 : 1) > B3D_SPANS)) {
        /* the state must survive the flush */
        nv4_3d_flush(nv4);
        d->state = nv4_3d_make_state(nv4, b, cls, d);
        if (d->state < 0)
            return;
        s = &b->states[d->state];
    }

    t         = &b->tris[b->ntris];
    t->state  = d->state;
    t->cpersp = nv4_3d_colours_persp(s, v);
    t->x0     = X[0] / 16.0f;
    t->y0     = Y[0] / 16.0f;
    x10       = (X[1] - X[0]) / 16.0f;
    y10       = (Y[1] - Y[0]) / 16.0f;
    x20       = (X[2] - X[0]) / 16.0f;
    y20       = (Y[2] - Y[0]) / 16.0f;
    inv       = 1.0f / (x10 * y20 - x20 * y10);

    {
        float a[3][AT_COUNT];

        for (int i = 0; i < 3; i++) {
            const nv4_d3d_vtx_t *vx  = v[i];
            const nv4_d3d_vtx_t *col = s->flat ? v[0] : vx;
            float                q   = s->persp ? vx->rhw : 1.0f;

            a[i][AT_Z]   = vx->sz;
            a[i][AT_Q]   = q;
            a[i][AT_U0]  = vx->tu[0] * q;
            a[i][AT_V0]  = vx->tv[0] * q;
            a[i][AT_U1]  = vx->tu[1] * q;
            a[i][AT_V1]  = vx->tv[1] * q;
            a[i][AT_R]   = (float) ((col->color >> 16) & 0xff);
            a[i][AT_G]   = (float) ((col->color >> 8) & 0xff);
            a[i][AT_B]   = (float) (col->color & 0xff);
            a[i][AT_A]   = (float) (col->color >> 24);
            a[i][AT_SR]  = (float) ((col->specular >> 16) & 0xff);
            a[i][AT_SG]  = (float) ((col->specular >> 8) & 0xff);
            a[i][AT_SB]  = (float) (col->specular & 0xff);
            a[i][AT_FOG] = (float) (vx->specular >> 24);
            a[i][AT_RT0] = vx->tr[0] * q;
            a[i][AT_RT1] = vx->tr[1] * q;
            if (t->cpersp)
                for (int k = AT_R; k <= AT_FOG; k++)
                    a[i][k] = (a[i][k] + 0.5f) * q;
        }
        for (int k = 0; k < AT_COUNT; k++)
            nv4_plane(t, k, a[0][k], a[1][k], a[2][k], x10, y10, x20, y20, inv);
        /* a half pixel more keeps rounding of colors to the nearest */
        if (!t->cpersp)
            for (int k = AT_R; k <= AT_FOG; k++)
                t->c[k] += 0.5f;
    }

    /* Spans: a pixel is in when its sample point is inside all three
       edges, or on a top or left edge. */
    off16 = (int) (s->origin * 16.0f);
    ymin  = Y[0];
    ymax  = Y[0];
    for (int i = 1; i < 3; i++) {
        if (Y[i] < ymin)
            ymin = Y[i];
        if (Y[i] > ymax)
            ymax = Y[i];
    }
    ymin = (int32_t) floordiv(ymin - off16 + 15, 16);
    ymax = (int32_t) floordiv(ymax - off16 - 1, 16);
    if (ymin < s->cy0)
        ymin = s->cy0;
    if (ymax > s->cy1 - 1)
        ymax = s->cy1 - 1;

    /* Solve each integer edge once, then advance its floor quotient
       and remainder per row. This is exactly the top-left test below,
       including negative coordinates, without divisions on every row. */
    for (int e = 0; e < 3; e++) {
        int     a = e, c = (e + 1) % 3;
        int64_t ex = X[c] - X[a], ey = Y[c] - Y[a];
        if (area > 0) {
            ex = -ex;
            ey = -ey;
        }
        int tl        = (ey > 0) || ((ey == 0) && (ex < 0));
        edge[e].k     = ey * 16;
        edge[e].c     = ey * (off16 - X[a]) - ex * ((int64_t) ymin * 16 + off16 - Y[a]);
        edge[e].dc    = -ex * 16;
        edge[e].lower = ey > 0;
        if (ey) {
            int64_t den   = ey > 0 ? ey * 16 : -ey * 16;
            int64_t num   = ey > 0 ? -edge[e].c + den - 1 : edge[e].c - !tl;
            int64_t delta = ey > 0 ? -edge[e].dc : edge[e].dc;
            edge[e].den   = den;
            edge[e].q     = floordiv(num, den);
            edge[e].rem   = num - edge[e].q * den;
            edge[e].dq    = floordiv(delta, den);
            edge[e].dr    = delta - edge[e].dq * den;
        }
    }
    for (int32_t y = ymin; y <= ymax; y++) {
        int64_t lo = s->cx0;
        int64_t hi = s->cx1 - 1;
        for (int e = 0; e < 3; e++) {
            if (edge[e].k) {
                if (edge[e].lower) {
                    if (edge[e].q > lo)
                        lo = edge[e].q;
                } else if (edge[e].q < hi)
                    hi = edge[e].q;
                edge[e].q += edge[e].dq;
                edge[e].rem += edge[e].dr;
                if (edge[e].rem >= edge[e].den) {
                    edge[e].rem -= edge[e].den;
                    edge[e].q++;
                }
            } else {
                /* A horizontal edge is top-left exactly when ex < 0,
                   equivalently its row delta is positive. */
                if (edge[e].dc > 0 ? edge[e].c < 0 : edge[e].c <= 0) {
                    lo = 1;
                    hi = 0;
                }
                edge[e].c += edge[e].dc;
            }
        }
        if (lo < s->cx0)
            lo = s->cx0;
        if (hi > s->cx1 - 1)
            hi = s->cx1 - 1;
        if (lo > hi)
            continue;
        nruns = 1;
        if (s->nwin)
            nruns = nv10_win_runs(s, y, (int) lo, (int) hi + 1, runs);
        else {
            runs[0][0] = (int) lo;
            runs[0][1] = (int) hi + 1;
        }
        if (b->nspans + nruns > B3D_SPANS)
            break;
        for (int k = 0; k < nruns; k++) {
            b->spans[b->nspans].y   = (int16_t) y;
            b->spans[b->nspans].x0  = (int16_t) runs[k][0];
            b->spans[b->nspans].x1  = (int16_t) runs[k][1];
            b->spans[b->nspans].tri = (uint16_t) b->ntris;
            b->nspans++;
            px += (uint64_t) (runs[k][1] - runs[k][0]);
        }
    }
    /* engine time: the twin pipelines draw two single-textured pixels
       a clock, or work as one on a pixel with two textures (counted
       twice); the color write, a depth read and write (the depth
       buffer has the color's depth), the destination read for blending */
    nv4->eng_px3d += (s->tex[1].on && nv4_3d_comb_uses(s, 1)) ? 2 * px : px;
    nv4->eng_bytes += px * (s->bpp + ((s->z_on && s->zen) ? s->bpp : 0) + ((s->z_on && s->zwrite) ? s->bpp : 0)
                            + (s->ablend ? s->bpp : 0));
    if (b->parallel && (ymin <= ymax))
        nv4_3d_written(b, s, ymin, ymax);
    b->ntris++;
    b->had3d  = 1;
    b->last3d = nv4->vblank_count;
}

/* Would a 2D draw into the rows lo..hi of layout base/pitch join the
   batch: does the batch already draw into that layout, with room? */
int
nv4_3d_joins(nv4_t *nv4, uint32_t base, uint32_t pitch, uint32_t lo, uint32_t hi)
{
    nv4_3d_batch_t *b = nv4->batch3d;

    if (!b)
        return 0;
    return ((b->nspans > 0) && (!b->parallel || (nv4_3d_region_find(b, base, pitch, lo, hi) >= 0)))
        || (b->gpu && nv4_gpu_pending_overlaps(b->gpu, lo, hi));
}

/* The CPU is about to read or write VRAM bytes lo..hi (a 2D draw):
   draw the batch first if it reaches them (its rows, or textures it
   samples), and wait for the GPU's batch in flight if its rows do.
   Other bytes need neither. */
void
nv4_3d_touch(nv4_t *nv4, uint32_t lo, uint32_t hi, int cause)
{
    nv4_3d_batch_t *b = nv4->batch3d;
    int             hit = 0;

    if (!b)
        return;
    nv4_3d_copy_touch(nv4, lo, hi);
    if (b->nspans || b->ntris) {
        if (!b->parallel || b->serial)
            hit = 1; /* rows are not (all) tracked */
        for (int r = 0; !hit && (r < b->nregions); r++)
            hit = nv4_3d_meets(lo, hi, b->regions[r].lo, b->regions[r].hi);
        if (!hit && (b->tex_lo <= b->tex_hi))
            hit = nv4_3d_meets(lo, hi, b->tex_lo, b->tex_hi);
        if (hit)
            nv4_3d_flush(nv4);
    }
    /* (after the flush: the batch it handed off may reach them too) */
    if (nv4_3d_fly_overlaps(b, lo, hi))
        nv4_3d_fly_wait(b, cause);
    if (b->gpu && nv4_gpu_pending_overlaps(b->gpu, lo, hi))
        nv4_3d_gpu_wait(nv4, cause, lo, hi);
}

/* The guest's CPU is about to read or write VRAM bytes lo..hi through a
   framebuffer window: the pending 2D run is drawn (it may land there),
   then as for a 2D draw. While the CPU works on other bytes the batch
   keeps growing and the GPU's batches stay in flight. */
void
nv4_3d_access(nv4_t *nv4, uint32_t lo, uint32_t hi, int cause)
{
    nv4_pgraph_2d_flush_run(nv4);
    nv4_3d_touch(nv4, lo, hi, cause);
}

/* A 2D rectangle fill (the 2D engine's clipping done, rows y0..y1-1,
   pixels x0..x1-1 of the layout base/pitch, bytes past <lim> left
   alone), queued with the 3D work instead of drawn now: when it draws
   into rows the batch already draws into (whatever its size: the HUD),
   or when it is large while 3D is being drawn (a frame's color and
   depth clears). Its triangle carries the <nc> words <c> in c[] and
   <kind> in c[NV4_FILL_KIND]. Returns 0 when the caller must draw it. */
static int
nv4_3d_fill_words(nv4_t *nv4, uint32_t base, uint32_t pitch, uint32_t lim, int bpp, int32_t x0, int32_t y0, int32_t x1,
                  int32_t y1, const uint32_t *c, int nc, uint32_t kind)
{
    nv4_3d_batch_t *b = nv4->batch3d;
    nv4_3d_state_t  st;
    nv4_3d_tri_t   *t;
    uint32_t        lo, hi;
    int             si = -1, joins, big;

    if (!b || (x0 >= x1) || (y0 >= y1) || (x0 < 0) || (y0 < 0) || (x1 > 4096) || (y1 > 4096)
        || ((bpp != 1) && (bpp != 2) && (bpp != 4)))
        return 0;

    memset(&st, 0, sizeof(st));
    st.fill      = 1;
    st.col_base  = base;
    st.col_pitch = pitch;
    st.col_lim   = lim;
    st.bpp       = bpp;
    st.cx0       = x0;
    st.cy0       = y0;
    st.cx1       = x1;
    st.cy1       = y1;
    nv4_3d_reach(&st, base, pitch, &lo, &hi);

    /* Stores must follow earlier texture reads before joining their batch. */
    if ((b->tex_lo <= b->tex_hi) && nv4_3d_meets(lo, hi, b->tex_lo, b->tex_hi))
        nv4_3d_flush(nv4);

    big   = b->had3d && ((nv4->vblank_count - b->last3d) <= 2) && ((int64_t) (x1 - x0) * (y1 - y0) >= 65536);
    joins = (b->nspans > 0) && (!b->parallel || (nv4_3d_region_find(b, base, pitch, lo, hi) >= 0));
    if (!joins && b->gpu)
        joins = nv4_gpu_pending_overlaps(b->gpu, lo, hi);
    if (!big && !joins)
        return 0;
    if ((b->ntris >= B3D_TRIS) || (b->nspans + (y1 - y0) > B3D_SPANS))
        nv4_3d_flush(nv4);

    /* one state serves every fill into the same surface */
    for (int i = 0; i < b->nstates; i++) {
        const nv4_3d_state_t *o = &b->states[i];

        if (o->fill && (o->col_base == base) && (o->col_pitch == pitch) && (o->col_lim == lim) && (o->bpp == bpp)) {
            si = i;
            break;
        }
    }
    if ((si >= 0) && b->parallel) {
        if (nv4_3d_region_find(b, base, pitch, lo, hi) < 0)
            si = -1; /* it would grow into another layout: a new state flushes */
        else
            nv4_3d_region_take(b, base, pitch, lo, hi);
    }
    if (si < 0)
        si = nv4_3d_place_state(nv4, b, &st);

    t = &b->tris[b->ntris];
    memset(t, 0, sizeof(*t));
    t->state = si;
    memcpy(&t->c[0], c, nc * 4);
    memcpy(&t->c[NV4_FILL_KIND], &kind, 4);
    for (int32_t y = y0; y < y1; y++) {
        b->spans[b->nspans].y   = (int16_t) y;
        b->spans[b->nspans].x0  = (int16_t) x0;
        b->spans[b->nspans].x1  = (int16_t) x1;
        b->spans[b->nspans].tri = (uint16_t) b->ntris;
        b->nspans++;
    }
    if (b->parallel) {
        /* the rows of this rectangle, whatever the state's first one was */
        nv4_3d_state_t tmp = b->states[si];

        tmp.cx1 = x1;
        nv4_3d_written(b, &tmp, y0, y1 - 1);
    }
    b->ntris++;
    return 1;
}

/* A plain store of <val> */
int
nv4_3d_fill(nv4_t *nv4, uint32_t base, uint32_t pitch, uint32_t lim, int bpp, int32_t x0, int32_t y0, int32_t x1,
            int32_t y1, uint32_t val)
{
    return nv4_3d_fill_words(nv4, base, pitch, lim, bpp, x0, y0, x1, y1, &val, 1, NV4_FILL_STORE);
}

/* A ROP3 with a solid source and no pattern or a mono one: each pixel
   becomes (d & A) | (~d & B), A and B by the pattern bit (nv4_fill) */
int
nv4_3d_fill_rop(nv4_t *nv4, uint32_t base, uint32_t pitch, uint32_t lim, int bpp, int32_t x0, int32_t y0, int32_t x1,
                int32_t y1, const uint32_t rop[7])
{
    return nv4_3d_fill_words(nv4, base, pitch, lim, bpp, x0, y0, x1, y1, rop, 7, NV4_FILL_ROP);
}

/* A DrawPrimitive word: two triangles by vertex index. */
static void
nv4_3d_draw(nv4_t *nv4, int chid, int cls, uint32_t data)
{
    int n = (cls == 0x55) ? 8 : 16;
    int i[6];

    for (int k = 0; k < 6; k++)
        i[k] = (data >> (k * 4)) & 0xf;
    if ((i[0] < n) && (i[1] < n) && (i[2] < n))
        nv4_3d_triangle(nv4, chid, cls, i[0], i[1], i[2]);
    if ((i[3] < n) && (i[4] < n) && (i[5] < n) && ((i[3] != i[4]) || (i[4] != i[5])))
        nv4_3d_triangle(nv4, chid, cls, i[3], i[4], i[5]);
}

/* ------------------------------------------------------------------ */
/* Methods.                                                            */
/* ------------------------------------------------------------------ */
static void
nv4_3d_vertex(nv4_d3d_t *d, int idx, int field, uint32_t data)
{
    nv4_d3d_vtx_t *v = &d->vtx[idx];

    switch (field) {
        case 0:
            v->sx = f32(data);
            break;
        case 1:
            v->sy = f32(data);
            break;
        case 2:
            v->sz = f32(data);
            break;
        case 3:
            v->rhw = f32(data);
            break;
        case 4:
            v->color = data;
            break;
        case 5:
            v->specular = data;
            break;
        case 6:
            v->tu[0] = f32(data);
            break;
        case 7:
            v->tv[0] = f32(data);
            break;
        case 8:
            v->tu[1] = f32(data);
            break;
        case 9:
            v->tv[1] = f32(data);
            break;
        default:
            break;
    }
}

int
nv4_pgraph_3d_method(nv4_t *nv4, int chid, int cls, uint32_t mthd, uint32_t data)
{
    nv4_d3d_t *d   = &nv4->d3d[chid];
    int        dx6 = (cls == 0x55);

    /* vertices and draws */
    if (!dx6 && (mthd >= 0x400) && (mthd < 0x600)) {
        nv4_3d_vertex(d, (mthd - 0x400) >> 5, ((mthd - 0x400) >> 2) & 7, data);
        return NV4_GR_OK;
    }
    if (!dx6 && (mthd >= 0x600) && (mthd < 0x700)) {
        nv4_3d_draw(nv4, chid, cls, data);
        return NV4_GR_OK;
    }
    if (dx6 && (mthd >= 0x400) && (mthd < 0x540)) {
        nv4_3d_vertex(d, (mthd - 0x400) / 0x28, ((mthd - 0x400) % 0x28) >> 2, data);
        return NV4_GR_OK;
    }
    if (dx6 && (mthd >= 0x540) && (mthd < 0x600)) {
        nv4_3d_draw(nv4, chid, cls, data);
        return NV4_GR_OK;
    }

    /* state: a new draw state is derived at the next triangle */
    d->state = -1;
    switch (mthd) {
        case 0x184:
            nv4_pgraph_set_grobj(nv4, 2, 0, 16, data);
            return NV4_GR_OK;
        case 0x188:
            nv4_pgraph_set_grobj(nv4, 2, 16, 16, data);
            return NV4_GR_OK;
        case 0x18c:
            /* unlike the 2D classes' set-context methods, the chip takes
               this one itself on the TNT too */
            nv4_pgraph_set_grobj(nv4, 0, 25, 1, data && ((nv4_ramin_read32(nv4, data << 4) & 0xfff) == 0x53));
            return NV4_GR_OK;
        case 0x200:
            return NV4_GR_MISSING;
        default:
            break;
    }
    if (!dx6) {
        switch (mthd) {
            case 0x300:
                d->color_key = data;
                break;
            case 0x304:
                d->offset[0] = data;
                break;
            case 0x308:
                d->format[0] = data;
                break;
            case 0x30c:
                d->filter[0] = data;
                break;
            case 0x310:
                d->blend = data;
                break;
            case 0x314:
                d->control[0] = data;
                break;
            case 0x318:
                d->fog_color = data;
                break;
            default:
                return NV4_GR_ILLEGAL;
        }
        return NV4_GR_OK;
    }
    switch (mthd) {
        case 0x308:
        case 0x30c:
            d->offset[(mthd - 0x308) >> 2] = data;
            break;
        case 0x310:
        case 0x314:
            d->format[(mthd - 0x310) >> 2] = data;
            break;
        case 0x318:
        case 0x31c:
            d->filter[(mthd - 0x318) >> 2] = data;
            break;
        case 0x320:
            d->comb_alpha[0] = data;
            break;
        case 0x324:
            d->comb_color[0] = data;
            break;
        case 0x32c:
            d->comb_alpha[1] = data;
            break;
        case 0x330:
            d->comb_color[1] = data;
            break;
        case 0x334:
            d->comb_factor = data;
            break;
        case 0x338:
            d->blend = data;
            break;
        case 0x33c:
        case 0x340:
        case 0x344:
            d->control[(mthd - 0x33c) >> 2] = data;
            break;
        case 0x348:
            d->fog_color = data;
            break;
        default:
            return NV4_GR_ILLEGAL;
    }
    return NV4_GR_OK;
}

void
nv4_3d_reset(nv4_t *nv4)
{
    if (nv4->batch3d) {
        nv4_3d_copy_wait(nv4);
        nv4_3d_fly_wait(nv4->batch3d, -1);
        if (nv4->batch3d->gpu)
            nv4_gpu_wait(nv4->batch3d->gpu, nv4);
        nv4->batch3d->nspans   = 0;
        nv4->batch3d->ntris    = 0;
        nv4->batch3d->nstates  = 0;
        nv4->batch3d->nregions = 0;
        nv4->batch3d->serial   = 0;
        nv4->batch3d->tex_lo   = 0xffffffff;
        nv4->batch3d->tex_hi   = 0;
        nv4->batch3d->bus_tex  = 0;
    }
    memset(nv4->d3d, 0, sizeof(nv4->d3d));
    for (int c = 0; c < NV4_CHANNELS; c++)
        nv4->d3d[c].state = -1;
}

void
nv4_3d_init(nv4_t *nv4)
{
    nv4_3d_batch_t *b = calloc(1, sizeof(nv4_3d_batch_t));
    int             n = nv4->render_threads;
    const char     *v = getenv("NV4_3D_VERIFY");
    const char     *a = getenv("NV4_3D_ASYNC");

    /* two sets of arrays: one filled while the threads shade the other */
    for (int s = 0; s < 2; s++) {
        b->set_states[s] = calloc(B3D_STATES, sizeof(nv4_3d_state_t));
        b->set_tris[s]   = calloc(B3D_TRIS, sizeof(nv4_3d_tri_t));
        b->set_spans[s]  = calloc(B3D_SPANS, sizeof(nv4_3d_span_t));
    }
    b->states    = b->set_states[0];
    b->tris      = b->set_tris[0];
    b->spans     = b->set_spans[0];
    nv4->batch3d = b;
    nv4_3d_reset(nv4);
    if (n < 1)
        n = 1;
    if (n > B3D_MAX_WORKERS)
        n = B3D_MAX_WORKERS;
    b->nthreads = n;
    b->run      = 1;
    if (nv4->gpu_raster)
        b->gpu = nv4_gpu_init(nv4);
    b->parallel = (n > 1) || b->gpu;
    if (b->parallel && v && ((*v == '1') || !strcmp(v, "full"))) {
        b->vsnap       = malloc(nv4->vram_size);
        b->vres        = malloc(nv4->vram_size);
        b->verify      = b->vsnap && b->vres;
        b->verify_full = !strcmp(v, "full");
    }
    {
        const char *r = getenv("NV4_3D_RECORD");

        if (r && *r) {
            const char *c = strchr(r, ',');
            size_t      l = c ? (size_t) (c - r) : strlen(r);

            if (l >= sizeof(b->rec_dir))
                l = sizeof(b->rec_dir) - 1;
            memcpy(b->rec_dir, r, l);
            b->rec_dir[l] = 0;
            b->rec_every  = 25;
            b->rec_max    = 100;
            if (c) {
                b->rec_every = (uint32_t) atoi(c + 1);
                if ((c = strchr(c + 1, ',')))
                    b->rec_max = (uint32_t) atoi(c + 1);
            }
            if (!b->rec_every)
                b->rec_every = 1;
            pclog("nv4 3D: recording every %u-th flush, %u at most, in %s\n", b->rec_every, b->rec_max, b->rec_dir);
        }
    }
    /* NV4_3D_ASYNC=0: the threads' batch is waited for at once */
    b->async = (n > 1) && !b->gpu && !b->verify && !b->rec_max && !(a && (*a == '0'));
    for (int i = 0; (n > 1) && (i < n); i++) {
        nv4_3d_worker_t *w = &b->workers[i];

        w->nv4    = nv4;
        w->id     = i;
        w->wake   = thread_create_event();
        w->done   = thread_create_event();
        w->thread = thread_create_named(nv4_3d_worker, w, "nv4_3d");
    }
}

void
nv4_3d_close(nv4_t *nv4)
{
    nv4_3d_batch_t *b = nv4->batch3d;

    if (!b)
        return;
    nv4_3d_copy_wait(nv4);
    nv4_3d_fly_wait(b, -1);
    if (b->verify)
        pclog("nv4 3D verify: %u flushes compared (%u over all of VRAM), %u differed\n", b->vflushes, b->vfull, b->vbad);
    if (b->gpu) {
        uint64_t n, f;

        nv4_gpu_counts(b->gpu, &n, &f);
        pclog("nv4 3D: GPU took %llu batches, left %llu to the CPU\n", (unsigned long long) n, (unsigned long long) f);
    }
    if (b->nthreads > 1) {
        b->run = 0;
        for (int i = 0; i < b->nthreads; i++)
            thread_set_event(b->workers[i].wake);
        for (int i = 0; i < b->nthreads; i++) {
            thread_wait(b->workers[i].thread);
            thread_destroy_event(b->workers[i].wake);
            thread_destroy_event(b->workers[i].done);
        }
    }
    if (b->gpu)
        nv4_gpu_close(b->gpu);
    for (int s = 0; s < 2; s++) {
        free(b->set_states[s]);
        free(b->set_tris[s]);
        free(b->set_spans[s]);
    }
    free(b->vsnap);
    free(b->vres);
    free(b);
    nv4->batch3d = NULL;
}
