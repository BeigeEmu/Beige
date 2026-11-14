/*
 * Beige    The Intel 810/815 internal graphics device (vid_intel_i81x.c) as the
 *          GMCH (intel_i815.c) sees it.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef BEIGE_VID_I81X_H
#define BEIGE_VID_I81X_H

/* Device 2 present (GFX mode and GMS not 00), the stolen VGA block, the
   aperture's size (MISCC bit 0: 32 MB). */
extern void i81x_gmch_update(int enabled, uint32_t stolen_base, uint32_t stolen_size, int aperture_32m);

/* The graphics address space through the GTT (the engines' view). */
extern uint8_t  i81x_ga_readb(void *priv, uint32_t ga);
extern void     i81x_ga_writeb(void *priv, uint32_t ga, uint8_t val);
extern uint32_t i81x_ga_readl(void *priv, uint32_t ga);
extern void     i81x_ga_writel(void *priv, uint32_t ga, uint32_t val);

#endif
