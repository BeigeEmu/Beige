/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Alliance ProMotion-AT3D 3D rendering engine: the interface the
 *          2D core (vid_alliance_promotion.c) drives it through.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef VIDEO_ALLIANCE_3D_H
#define VIDEO_ALLIANCE_3D_H

typedef struct pm3d_t pm3d_t;

/* The engine's registers: XR300-XR3FF. */
#define PM3D_REG_BASE 0x300
#define PM3D_REG_END  0x400

/* The texture look-up table: 256 dwords (00RRGGBBh) at aperture + FFF400h. */
#define PM3D_TLUT_SIZE 0x400

pm3d_t *pm3d_init(svga_t *svga, uint32_t vram_mask, int gpu); /* gpu: the Vulkan lane (gpu_raster) */
void    pm3d_close(pm3d_t *p3d);
void    pm3d_reset(pm3d_t *p3d);
/* Waits for the GPU lane's triangles to be in video memory: before anything
   else reads or writes it (the host, the 2D engine, the display). */
void    pm3d_sync(pm3d_t *p3d);

/* A byte of XR300-XR3FF; pm3d_access_done() ends the host access the bytes
   were part of (a dword write pushes a vertex stack register once, and a
   polygon starts only when all four bytes of XR300 are in). */
uint8_t pm3d_read(pm3d_t *p3d, uint32_t addr);
void    pm3d_write(pm3d_t *p3d, uint32_t addr, uint8_t val);
void    pm3d_access_done(pm3d_t *p3d);

uint8_t pm3d_tlut_read(pm3d_t *p3d, uint32_t off);
void    pm3d_tlut_write(pm3d_t *p3d, uint32_t off, uint8_t val);

/* debug_cmd "dev pm 3d ...". */
void pm3d_debug(pm3d_t *p3d, const char *args);

#endif /*VIDEO_ALLIANCE_3D_H*/
