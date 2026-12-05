/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Intel 740 3D engine -- the rasteriser (vid_intel_i740_3d.c),
 *          shared by the card (vid_intel_i740.c) and its test.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef VID_INTEL_I740_3D_H
#define VID_INTEL_I740_3D_H

#include <stdint.h>

/* Addresses below this are local memory, anything above it system (AGP). */
#define I740_3D_LOCAL 0x01000000

/* The 3D engine's state as the instructions set it (see the 3D section of
   vid_intel_i740.c). `tris` must stay last: a draw state is the bytes
   before it. */
typedef struct i740_3d_t {
    uint32_t state[128]; /* 2SSxVVVVh states below 80h */
    uint32_t tex[16];    /* 2080h: levels, format, sizes, level addresses */
    uint32_t dst_addr;   /* 2081h: the colour buffer */
    uint32_t dst_desc;
    uint32_t z_addr;     /* 2083h: the Z buffer */
    uint32_t z_pitch;    /* QWords */
    uint32_t fog_color;  /* 2084h */
    uint32_t ckey;
    uint16_t pal[256];   /* 4001xxxxh: the texture palette (RGB 565) */
    uint32_t tris;
} i740_3d_t;

/* A D3DTLVERTEX as the engine takes it. */
typedef struct i740_vtx_t {
    float x, y, z, w;
    float c[4]; /* B, G, R, A */
    float s[4]; /* specular B, G, R, fog */
    float u, v;
} i740_vtx_t;

/* The engine: the CPU rasteriser and, with "Draw 3D on the host GPU", the
   batches the Vulkan lane shades. It starts with the bytes of local
   memory a batch not yet written back draws into or reads, so a CPU
   access can test them inline (I740_3D_TOUCH). */
typedef struct i740_3d_eng_t {
    uint32_t busy_lo, busy_hi; /* [lo, hi), empty when lo >= hi */
} i740_3d_eng_t;

/* Marks local memory at addr changed (the display redraws it). */
typedef void (*i740_3d_mark_t)(void *priv, uint32_t addr);

extern int i740_tile_col; /* I740_TILE_COL: 8 (the layout found), 16 (the old one) */

extern i740_3d_eng_t *i740_3d_eng_init(uint8_t *vram, uint32_t vram_size, i740_3d_mark_t mark, void *priv, int gpu);
extern void           i740_3d_eng_close(i740_3d_eng_t *e);
extern void           i740_3d_vertex(const uint32_t *p, i740_vtx_t *v);
/* One triangle with draw state s: drawn now, or queued for the GPU.
   Returns its pixels (those inside it, as the timing counts them). */
extern uint32_t i740_3d_draw(i740_3d_eng_t *e, i740_3d_t *s, const i740_vtx_t *v0, const i740_vtx_t *v1, const i740_vtx_t *v2);
/* The CPU is about to access local memory [lo, hi): a batch drawing
   there is finished and written back first. */
extern void i740_3d_touch_slow(i740_3d_eng_t *e, uint32_t lo, uint32_t hi);
#define I740_3D_TOUCH(e, lo, hi)                                                                        \
    do {                                                                                                \
        if ((e) && ((uint32_t) (lo) < (e)->busy_hi) && ((uint32_t) (hi) > (e)->busy_lo))                \
            i740_3d_touch_slow((e), (lo), (hi));                                                        \
    } while (0)
/* Everything queued drawn and written back. */
extern void i740_3d_sync(i740_3d_eng_t *e);
/* The parser has stopped: guest code may run before it goes on, and
   change the textures (they are copied again at their next use). A
   batch big enough is handed to the GPU now. */
extern void i740_3d_idle(i740_3d_eng_t *e);
/* The engine wrote system memory (a BLT, a parser store): textures the
   batch has copied are copied again at their next use. */
extern void i740_3d_mem_written(i740_3d_eng_t *e);
/* The lane's statistics, for debug_cmd "dev". */
extern void i740_3d_stats(i740_3d_eng_t *e);
extern int  i740_3d_gpu_on(const i740_3d_eng_t *e);

/* For debug_cmd "dev texdump": a texel of the live state, and a byte. */
extern void    i740_3d_texel_live(i740_3d_eng_t *e, const i740_3d_t *s, int lvl, int x, int y, uint8_t *out, uint32_t *raw);
extern uint8_t i740_3d_rb_live(i740_3d_eng_t *e, uint32_t a);

#endif
