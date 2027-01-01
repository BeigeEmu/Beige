/*
 * Beige    The Intel 810/815 internal graphics device (vid_intel_i81x.c) as the
 *          GMCHs (intel_i810.c, intel_i815.c) see it.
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

/* Graphics address ga (through the fences and the GTT), or NULL when
   unmapped; *run: the bytes contiguous from there. */
extern uint8_t *i81x_ga_map(void *priv, uint32_t ga, uint32_t *run);

/* The 3D rendering engine (vid_intel_i81x_3d.c). */
extern void *i81x_3d_init(void *gfx, int threads, int gpu);
extern void  i81x_3d_close(void *p);
extern void  i81x_3d_reset(void *p);
extern void  i81x_3d_cmd(void *p, const uint32_t *c, int n);
extern void  i81x_3d_context(void *p, uint32_t h);
extern void  i81x_3d_buffers(void *p, uint32_t dest_buf, uint32_t z_buf);
extern int   i81x_3d_trace_window(void *p);
extern void  i81x_3d_trace_next(void *p);
extern double i81x_3d_take_clocks(void *p);
/* The batch: shaded now; shaded first if it reaches [ga, ga + len); a
   frame starts on the display. */
extern void i81x_3d_sync(void *p);
extern void i81x_3d_touch(void *p, uint32_t ga, uint32_t len);
extern void i81x_3d_vblank(void *p, uint32_t lo, uint32_t hi);
/* Bytes [lo, hi) written from outside the 3D engine; a flip queued. */
extern void i81x_3d_dirty(void *p, uint32_t lo, uint32_t hi);
extern void i81x_3d_flip(void *p);

#endif
