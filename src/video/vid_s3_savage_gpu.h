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

#endif
