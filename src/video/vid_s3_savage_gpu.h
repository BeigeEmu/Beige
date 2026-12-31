/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          S3 Savage GPU lane: the records vid_s3_savage.c makes and the
 *          lane (vid_s3_savage_gpu.c) hands to the Vulkan kernel
 *          (vid_s3_savage_gpu.comp). Every field is 4 bytes, in the
 *          kernel's order (std430), so the C structures are its buffers.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef VID_S3_SAVAGE_GPU_H
#define VID_S3_SAVAGE_GPU_H

#include <stdint.h>

/* A texture as savage_tex_t has it, and where the kernel reads it: the VRAM
   mirror (masked as savage_3d_read masks), or the arena, where the lane
   copied system (AGP) memory from (addr & ~7) on. The palette likewise. */
typedef struct savage_gpu_tex_t {
    int32_t  fmt, wlog, hlog, levels;
    int32_t  umode, vmode, filter, mip;
    int32_t  bias, key, transp, used;
    uint32_t xpr;
    uint32_t base;     /* VRAM: (addr & ~7); arena: byte offset of the copy */
    uint32_t in_arena;
    uint32_t pal;      /* VRAM: the palette address; arena: byte offset */
    uint32_t pal_arena;
    float    tw, th;
    uint32_t mip_off[12];
} savage_gpu_tex_t;

#define SAVAGE_GPU_REG0  0x18 /* regs[] are 3D registers 18h-3Fh */
#define SAVAGE_GPU_NREGS 0x28

typedef struct savage_gpu_state_t {
    uint32_t         chip; /* 0 Savage3D, 1 Savage4 */
    uint32_t         vram_mask;
    uint32_t         regs[SAVAGE_GPU_NREGS];
    savage_gpu_tex_t tex[2];
} savage_gpu_state_t;

/* flags */
#define SAVAGE_GPU_TL0    0x01 /* top-left edges, as savage_edge_top_left */
#define SAVAGE_GPU_TL1    0x02
#define SAVAGE_GPU_TL2    0x04
#define SAVAGE_GPU_ZFROMW 0x08 /* Savage4: s4_z_from_w */
#define SAVAGE_GPU_LOD    0x10 /* Savage3D: do_lod */
#define SAVAGE_GPU_ICTR   0x20 /* Savage4: pixel centres at integer coordinates */

/* A triangle after the CPU's set-up (winding, flat colours, W, the
   Savage3D's texture wrap), with its edge functions' binary64 terms:
   e_i = A_i (py - ay_i) - B_i (px - ax_i). */
typedef struct savage_gpu_tri_t {
    uint32_t state;
    int32_t  minx, maxx, miny, maxy;
    uint32_t flags;
    uint32_t area[2]; /* binary64, low word first */
    uint32_t ea[3][2];
    uint32_t eb[3][2];
    float    ax[3], ay[3];
    float    w[3], z[3];
    float    u[3], v[3], u1[3], v1[3];
    uint32_t diff[3], spec[3];
} savage_gpu_tri_t;

/* The Savage2000's records (vid_s3_savage2000_gpu.comp). A texture unit: */
typedef struct savage2000_gpu_unit_t {
    int32_t  on, minl, magl, mip, key, levels, umode, vmode;
    int32_t  set, wlog, hlog, fmt, kind, lod_used; /* kind: savage2000_tiles[] */
    uint32_t keyval, pal;
    float    lod, su, sv; /* lod: what is added to the logarithm */
    uint32_t addr[10];
} savage2000_gpu_unit_t;

typedef struct savage2000_gpu_state_t {
    uint32_t vram_mask;
    int32_t  second, dot, nocolour, need_spec;
    int32_t  pair[2], twin[2];
    int32_t  need[4], lod_set[4];
    int32_t  d32, dtiles, dither;
    uint32_t dbase;
    int32_t  z32, ztiles, zuse, zwrite, sten, wbuf, zbias;
    uint32_t zbase;
    float    wscale;
    uint32_t dtest, stencil, blend, last, factor, fog;
    uint32_t dith[4], fogtab[16];
    uint32_t arg[8], scale; /* savage2000_gpu_arg() */
    uint32_t less_c[2], less_a[2], mul_c, mul_a;
    savage2000_gpu_unit_t tex[4];
} savage2000_gpu_state_t;

#define SAVAGE2000_GPU_FILL 0x08 /* flags: a rectangle of one colour */
#define SAVAGE2000_GPU_COPY 0x10 /* ... or copied from the same place in another surface */

/* A triangle, or a rectangle, which has only tc[]: 0 the colour, 1 bytes a
   pixel, 2 the memory mask, 3-5 the target's base, tiles a row (0 linear)
   and bytes a row, 6-8 the source's. */
typedef struct savage2000_gpu_tri_t {
    uint32_t state;
    int32_t  minx, maxx, miny, maxy;
    uint32_t flags;
    uint32_t area[2];
    uint32_t ex[3][2], ey[3][2];
    uint32_t step[2][3][2];
    float    ax[3], ay[3];
    float    z[3], w[3];
    uint32_t diff[3], spec[3];
    uint32_t tc[24]; /* floats: [set][vertex][u, v] */
} savage2000_gpu_tri_t;

/* A tile of 8x8 pixels and its triangles: entries[first .. first + count) */
typedef struct savage_gpu_tile_t {
    uint32_t tx, ty, first, count;
} savage_gpu_tile_t;

/* push constants */
typedef struct savage_gpu_push_t {
    uint32_t ntiles;
    uint32_t log2_n;    /* exceptions */
    uint32_t log2_keys; /* word offsets in the arena */
    uint32_t log2_vals;
} savage_gpu_push_t;

#define SAVAGE_GPU_READS 44 /* four units of ten levels and a palette */

/* What a triangle reads and writes, for the lane's batching: VRAM ranges
   [lo, hi) after masking; a written range's key names its layout (base,
   tiles a row, bytes a pixel, colour or depth). System memory the
   textures read is copied into the arena: its byte offset goes to
   *sys_out (the state's base or pal). With sys_src set the bytes come from
   that host buffer instead (the Savage4's latched palette), sys_addr then
   being only its key. */
typedef struct savage_gpu_use_t {
    uint32_t  rd_lo[SAVAGE_GPU_READS], rd_hi[SAVAGE_GPU_READS];
    int       nrd;
    uint32_t  wr_lo[2], wr_hi[2];
    uint64_t  wr_key[2];
    int       nwr;
    uint32_t  sys_addr[4], sys_size[4];
    uint32_t *sys_out[4];
    const void *sys_src[4];
    int       nsys;
    uint32_t  pool; /* bytes of savage_gpu_pool() in use */
    int       lod;  /* needs the log2f table */
    int       same; /* the state is the last one queued, and so is what it reads */
} savage_gpu_use_t;

/* savage_gpu_add() */
#define SAVAGE_GPU_QUEUED 0
#define SAVAGE_GPU_FLUSH  1 /* draw the batch, then add again */
#define SAVAGE_GPU_CPU    2 /* draw the batch, then this triangle on the CPU */

/* why a triangle went to the CPU */
enum {
    SAVAGE_GPU_FB_LOG2_WAIT,
    SAVAGE_GPU_FB_LOG2_BAD,
    SAVAGE_GPU_FB_PASTVRAM,
    SAVAGE_GPU_FB_ALIAS,
    SAVAGE_GPU_FB_SELF_TEX,
    SAVAGE_GPU_FB_SELF_DZ,
    SAVAGE_GPU_FB_ARENA,
    SAVAGE_GPU_FB_FULL,
    SAVAGE_GPU_FB_SUBMIT,
    SAVAGE_GPU_FB_ROWS,
    SAVAGE_GPU_FB_COUNT
};

typedef struct savage_gpu_t savage_gpu_t;

/* savage_gpu_open()'s kind: which kernel and records */
#define SAVAGE_GPU_OLD  0 /* Savage3D and Savage4 */
#define SAVAGE_GPU_2000 1

/* vram: where the Savage2000's batches may be read from as they are made, so
   it must not change without a flush while one is pending.
   NULL (logged) when the host has no usable Vulkan device */
extern savage_gpu_t *savage_gpu_open(uint32_t vram_size, int kind, const uint8_t *vram);
extern void          savage_gpu_close(savage_gpu_t *g);
/* The Savage2000's: memory for the caller's copies of textures, which the
   batches read at savage_gpu_pool_at() in the arena. What a queued triangle
   uses stays as it is until the flush, then the caller may begin again
   (savage_gpu_pool_reset()). */
extern uint8_t      *savage_gpu_pool(savage_gpu_t *g, uint32_t *size);
extern void          savage_gpu_pool_reset(savage_gpu_t *g);
extern uint32_t      savage_gpu_pool_at(const savage_gpu_t *g);
extern int           savage_gpu_pending(const savage_gpu_t *g);
/* whether the queued batch writes any of [lo, hi) */
extern int  savage_gpu_writes(const savage_gpu_t *g, uint32_t lo, uint32_t hi);
/* st and t: savage_gpu_state_t and savage_gpu_tri_t, or the Savage2000's; no st for its rectangles */
extern int  savage_gpu_add(savage_gpu_t *g, const void *st, const void *t, const savage_gpu_use_t *u);
/* the batch is wanted soon: let the GPU begin with what there is */
extern void savage_gpu_kick(savage_gpu_t *g);
/* draw the batch: reads vram, writes its surfaces' ranges into out; 0 if it
   could not (out untouched, the caller draws its triangles) */
extern int  savage_gpu_flush(savage_gpu_t *g, const uint8_t *vram, uint8_t *out);
/* the ranges the last flush wrote: 0 past the last */
extern int  savage_gpu_done(const savage_gpu_t *g, int i, uint32_t *lo, uint32_t *hi);
extern void savage_gpu_drop(savage_gpu_t *g);
extern void savage_gpu_fallback(savage_gpu_t *g, int why);

#endif
