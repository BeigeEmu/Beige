/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          3dfx Voodoo Rush (SST-96) 3D core: the interface its 2D
 *          partner chip (vid_alliance_promotion.c) drives it through.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef VIDEO_VOODOO_RUSH_H
#define VIDEO_VOODOO_RUSH_H

typedef struct voodoo_rush_t voodoo_rush_t;

/* The PUMA address space (8 MB map): the
   frame buffer below 4 MB, the 3D registers at 4 MB, texture memory at
   6 MB. The 2D chip's aperture passes 4-8 MB on to the 3D chip. */
#define VOODOO_RUSH_REGS_BASE 0x400000
#define VOODOO_RUSH_PUMA_SIZE 0x800000

voodoo_rush_t *voodoo_rush_init(uint8_t *vram, uint32_t vram_mask, uint8_t *changedvram, int texture_mb);
void           voodoo_rush_close(voodoo_rush_t *rush);
void           voodoo_rush_reset(voodoo_rush_t *rush);

/* A 32-bit access to PUMA address 4 MB-8 MB (the only width the SST-96
   decodes). */
uint32_t voodoo_rush_readl(voodoo_rush_t *rush, uint32_t addr, int vsync);
void     voodoo_rush_writel(voodoo_rush_t *rush, uint32_t addr, uint32_t val);

/* The host wrote len bytes of frame buffer at addr: the CMDFIFO counts the
   quadwords written into its pages. */
void voodoo_rush_fb_written(voodoo_rush_t *rush, uint32_t addr, int len);

/* The status register (also the 2D chip's serial input). */
uint32_t voodoo_rush_status(voodoo_rush_t *rush, int vsync);
int      voodoo_rush_busy(voodoo_rush_t *rush);
int      voodoo_rush_swap_pending(voodoo_rush_t *rush);

/* The 2D chip's vertical sync: pending swaps complete here. Returns the
   number of swaps done so far (the 2D chip steps its tile sequence by the
   difference). */
uint32_t voodoo_rush_vsync(voodoo_rush_t *rush);

void voodoo_rush_debug(voodoo_rush_t *rush, const char *args);

#ifdef VIDEO_VOODOO_COMMON_H
/* Queued register writes of the Rush's own (bit 23 of the FIFO address). */
#    define VOODOO_RUSH_REG (1 << 23)
void voodoo_rush_fifo_reg_writel(voodoo_t *voodoo, uint32_t reg, uint32_t val);
#endif

#endif /*VIDEO_VOODOO_RUSH_H*/
