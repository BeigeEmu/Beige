/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          PowerVR PCX2 -- the GPU lane (vid_powervr_pcx_gpu.c): a frame's
 *          tiles drawn by a Vulkan compute kernel instead of
 *          pcxr_render_tiles(), pixel for pixel the same.
 *
 *          Like the renderer it uses nothing of the card, so tests link it
 *          with vid_powervr_pcx_render.c alone.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef VID_POWERVR_PCX_GPU_H
#define VID_POWERVR_PCX_GPU_H

#include <stdint.h>
#include "vid_powervr_pcx_render.h"

/* Texture memory as the lane mirrors it: 4 MB in 4 KB pages. */
#define PCX_GPU_TEX_BYTES  0x00400000
#define PCX_GPU_PAGE_SHIFT 12
#define PCX_GPU_PAGES      (PCX_GPU_TEX_BYTES >> PCX_GPU_PAGE_SHIFT)

typedef struct pcx_gpu_t pcx_gpu_t;

/* NULL (logged) when there is no Vulkan device or no Vulkan in the build.
   PCX_3D_VERIFY=1 in the environment draws every GPU frame again on the
   CPU and logs the pixels that differ. */
pcx_gpu_t *pcx_gpu_open(void);
void       pcx_gpu_close(pcx_gpu_t *g); /* logs the totals; NULL is fine */

/* Copy the texture pages marked in dirty (a bit per page, PCX_GPU_PAGES
   bits) into the lane's snapshot and clear the marks. Frames are drawn
   from the snapshot, so call it before each frame, with the renderer
   idle; the first call must mark every page. */
void pcx_gpu_snapshot(pcx_gpu_t *g, const uint8_t *tex, uint32_t *dirty);

/* Draw a job pcxr_prepare() made from f into rgb (PCXR_MAX_W x PCXR_MAX_H,
   all zeroes, as each frame starts): 1 when drawn,
   0 when the frame cannot go to the GPU (the reason is counted, and
   logged the first time) and pcxr_render_tiles() must draw it. With
   verify on, f->tex is pointed at the snapshot for the check and put
   back. */
int pcx_gpu_draw(pcx_gpu_t *g, pcxr_job_t *job, pcxr_frame_t *f, uint32_t *rgb);

/* The totals pcx_gpu_close() logs, for tests. */
typedef struct {
    uint64_t frames, empty, spans, fallbacks;
    uint64_t verified, bad_frames, bad_pixels;
} pcx_gpu_stats_t;
void pcx_gpu_get_stats(const pcx_gpu_t *g, pcx_gpu_stats_t *s);

#endif
