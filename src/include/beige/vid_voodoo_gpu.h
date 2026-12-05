/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          3dfx Voodoo -- the GPU lane ("Draw 3D on the host GPU").
 *
 *          The records the CPU setup (voodoo_gpu_setup() in
 *          vid_voodoo_render.c) fills and the Vulkan kernel
 *          (vid_voodoo_gpu.comp) reads; vid_voodoo_gpu.c batches them.
 *          Every field is 4 or 8 bytes, the 8-byte ones first, so the
 *          kernel's std430 structs have the same layout.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef VIDEO_VOODOO_GPU_H
#define VIDEO_VOODOO_GPU_H

/* voodoo_gpu_tri_t.flags */
#define VGPU_F_BILINEAR   (1u << 0) /* voodoo->bilinear_enabled */
#define VGPU_F_DITHERSUB  (1u << 1) /* voodoo->dithersub_enabled */
#define VGPU_F_DUAL_TMUS  (1u << 2)
#define VGPU_F_TREX_TMUCF (1u << 3) /* trexInit1[0] bit 18: TMU config read through the texture path */
#define VGPU_F_LOD_PARTS  (1u << 4) /* perspective LOD per 8-pixel part of a span */
#define VGPU_F_COL_TILED  (1u << 5)
#define VGPU_F_AUX_TILED  (1u << 6)
#define VGPU_F_XDIR_NEG   (1u << 7) /* spans run right to left */

#define VGPU_LODS 10 /* LOD_MAX + 2 */

/* One triangle: its registers and what the setup derived */
typedef struct voodoo_gpu_tri_t {
    int64_t  dSdX[2], dTdX[2], dWdX[2]; /* per TMU */
    int64_t  dWdX_fbi;                  /* params->dWdX */
    int32_t  dRdX, dGdX, dBdX, dAdX, dZdX;
    uint32_t fbzMode, fbzColorPath, fogMode, alphaMode, zaColor, color0, color1;
    uint32_t textureMode[2], tLOD[2];
    int32_t  chroma_r, chroma_g, chroma_b;
    uint32_t fogColor; /* b | g << 8 | r << 16 */
    int32_t  detail_max[2], detail_bias[2], detail_scale[2];
    int32_t  lod_min[2], lod_max[2]; /* 8.8 */
    int32_t  tri_lod[2];             /* the triangle's LOD (8.8) without perspective parts */
    uint32_t tex_base[2];            /* word offset of the texture cache entry in the arena */
    int32_t  tex_w_mask[2][VGPU_LODS], tex_h_mask[2][VGPU_LODS], tex_lod[2][VGPU_LODS];
    uint32_t fog_table[64]; /* fog | dfog << 8 */
    uint32_t flags;
    int32_t  tmuConfig;
    uint32_t stipple;
    int32_t  pad;
} voodoo_gpu_tri_t;

/* One span: a row of one triangle, its first pixel's values */
typedef struct voodoo_gpu_span_t {
    int64_t  s0, t0, w0, s1, t1, w1, w;
    int32_t  ir, ig, ib, ia, z;
    int32_t  tri;
    int32_t  xs, xe; /* first and last pixel, in drawing order */
    int32_t  real_y;
    uint32_t fb_row, aux_row; /* byte offsets in the frame buffer */
    uint32_t stip_base;       /* the triangle's pixels before this span (stipple rotation), mod 32 */
    uint32_t lod_idx;         /* its first perspective part's LOD pair in the LOD pool */
    int32_t  pad;
} voodoo_gpu_span_t;

_Static_assert(sizeof(voodoo_gpu_tri_t) % 8 == 0, "voodoo_gpu_tri_t size");
_Static_assert(sizeof(voodoo_gpu_span_t) == 112, "voodoo_gpu_span_t size");

/* What voodoo_gpu_setup() makes of one triangle */
typedef struct voodoo_gpu_setup_t {
    voodoo_gpu_tri_t   tri;
    voodoo_gpu_span_t *spans;
    int                nspans, maxspans;
    int32_t           *lods; /* pairs: TMU 0, TMU 1 */
    int                nlods, maxlods;
    uint32_t           pixels; /* pixels the spans cover */
    int                texels; /* texels a pixel counts */
} voodoo_gpu_setup_t;

/* vid_voodoo_render.c: the triangle walk of voodoo_triangle(), spans
   out instead of pixels. 0 when out of memory. */
extern int voodoo_gpu_setup(voodoo_t *voodoo, voodoo_params_t *params, voodoo_gpu_setup_t *o);

/* vid_voodoo_render.c: draw one triangle on the CPU */
extern void voodoo_triangle(voodoo_t *voodoo, voodoo_params_t *params, int odd_even);

/* vid_voodoo_gpu.c */
extern void voodoo_gpu_init(voodoo_t *voodoo);
extern void voodoo_gpu_close(voodoo_t *voodoo);
extern void voodoo_gpu_queue(voodoo_t *voodoo, const voodoo_params_t *params);
extern void voodoo_gpu_flush(voodoo_t *voodoo);

#endif
