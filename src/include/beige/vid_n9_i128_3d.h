/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Number Nine Imagine 128 Series 3/4 -- the 3D engine
 *          (vid_n9_i128_3d.c), shared with the card (vid_n9_i128.c) and
 *          the test (tests/video/n9_i128_3d_gpu_test.c).
 *
 *          The engine works on a context, not on the card: its drawing
 *          engine registers, the frame buffer and its dirty pages. With
 *          the "Draw 3D on the host GPU (Vulkan)" option TRIAN_3D only
 *          sets the triangle up on the CPU; it is shaded, in order, at a
 *          flush, on the GPU (vid_n9_i128_gpu.comp) or, where a batch
 *          cannot go there, on the CPU. Everything else that reads or
 *          writes the frame buffer calls n9_3d_touch() first.
 *
 * Authors: Claude (Anthropic) for the Beige project.
 *
 *          Copyright 2026 The Beige authors.
 */
#ifndef VID_N9_I128_3D_H
#define VID_N9_I128_3D_H

#include <stddef.h>
#include <stdint.h>

#define N9_T2R  0
#define N9_T2R4 1

/* Drawing engine registers (byte offsets in the RBASE_D block). */
#define DE_INTP     0x000
#define DE_INTM     0x004
#define DE_FLOW     0x008
#define DE_BUSY     0x00c
#define DE_XYW_AD   0x010
#define DE_BUF_CTRL 0x020
#define DE_PGE      0x024
#define DE_SORG     0x028
#define DE_DORG     0x02c
#define DE_MSRC     0x030
#define DE_TPTCH    0x038
#define DE_ZPTCH    0x03c
#define DE_SPTCH    0x040
#define DE_DPTCH    0x044
#define DE_CMD      0x048
#define DE_CMD_OPC  0x050
#define DE_CMD_ROP  0x054
#define DE_CMD_STY  0x058
#define DE_CMD_PAT  0x05c
#define DE_CMD_CLP  0x060
#define DE_CMD_HDF  0x064
#define DE_FORE     0x068
#define DE_BACK     0x06c
#define DE_MASK     0x070
#define DE_KEY      0x074
#define DE_LPAT     0x078
#define DE_PCTRL    0x07c
#define DE_CLPTL    0x080
#define DE_CLPBR    0x084
#define DE_XY0      0x088
#define DE_XY1      0x08c
#define DE_XY2      0x090
#define DE_XY3      0x094
#define DE_XY4      0x098
#define DE_DL_ADR   0x0f8
#define DE_DL_CNTRL 0x0fc
#define DE_CMD2     0x168
#define DE_3D_TRIG  0x1dc

/* 3D */
#define DE_LOD0_T2R4 0x0d0 /* LOD0_ORG..LOD9_ORG on the Series 4 */
#define DE_LOD0_T2R  0x104 /* LOD0_ORG..LOD4_ORG on the Series 3 */
#define DE_ZORG      0x100
#define DE_TPAL_ORG  0x118
#define DE_HITH      0x11c
#define DE_YON       0x120
#define DE_FOG_COL   0x124
#define DE_ALPHA     0x128
#define DE_TBORD     0x12c
#define DE_FP_COL    0x130 /* V0_A_FP .. V2_B_FP */
#define DE_KEY3D_LO  0x160
#define DE_KEY3D_HI  0x164
#define DE_ACNTRL    0x16c
#define DE_3DCNTRL   0x170
#define DE_TEXCNTRL  0x174
#define DE_CP0       0x178
#define DE_GLBLENDC  0x1e0
#define DE_CP25      0x1e4 /* Series 3, 32-bit Z: start, step in x, step in y, 32.12 in two words each */

struct n9_3d_batch_t;

typedef struct n9_3d_ctx_t {
    int       type;        /* N9_T2R, N9_T2R4 */
    int       authentic;   /* Series 3: filter, dither and blend as the card does (set before n9_3d_gpu_open()) */
    int       timing;      /* Series 3: add each triangle's time on a real card to us */
    double    us;          /* the time of what was drawn since the card last took it, in us */
    uint32_t *dregs;       /* the drawing engine's registers */
    uint8_t  *vram;        /* the frame buffer (svga.vram: refreshed before every call, it can move) */
    uint32_t  vram_size;
    uint32_t  vram_mask;
    uint8_t  *changedvram; /* svga.changedvram, NULL for none */
    int       framecount;  /* the value a changed page gets */
    void     *core;        /* the svga_t, when it is on the new VGA core: changes go to mark() */
    void    (*mark)(void *core, uint32_t addr);
    int       pat_ptr;     /* line pattern position, in pattern bits * scale */
    uint32_t  s3_lpat;     /* Series 3: LPAT and PCTRL as the last PRST found them */
    uint32_t  s3_pctrl;
    int       s3_pos;      /* its place in the pattern, and in the repeats of a bit */
    int       s3_rep;
    int       clipped;     /* Series 3: a pixel of the command fell to the clip rectangle */
    int       moved;       /* Series 3: the command left a place for a PLINE to start at: */
    int       last_x;
    int       last_y;
    int       pending;     /* a batch is being gathered or is in flight */
    struct n9_3d_batch_t *b; /* the batch and the GPU lane, NULL: everything at once on the CPU */
} n9_3d_ctx_t;

/* The card's log (BEIGE_N9_LOG) */
extern int  n9_do_log;
extern void n9_log(const char *fmt, ...);

/* TRIAN_3D, LINE_3D, a write to the FP colour registers */
extern void n9_3d_trian(n9_3d_ctx_t *c);
extern void n9_3d_line(n9_3d_ctx_t *c);
extern void n9_3d_fp_colour(n9_3d_ctx_t *c, uint32_t off, uint32_t val);

/* The line pattern (LPAT, PCTRL): from its start (PRST), and its next bit */
extern void n9_3d_line_pattern_reset(n9_3d_ctx_t *c);
extern int  n9_3d_line_pattern_bit(n9_3d_ctx_t *c);

/* The blender (ACNTRL 10): src and dst ARGB 8888; the Series 3 puts its 2D
   commands through it too. */
extern uint32_t n9_3d_unpack(uint32_t p, int dsize);
extern uint32_t n9_3d_pack(uint32_t argb, int dsize);
extern uint32_t n9_3d_blend(uint32_t ac, uint32_t alpha, uint32_t src, uint32_t dst);
extern uint32_t n9_3d_blend_px(const n9_3d_ctx_t *c, uint32_t ac, uint32_t alpha, uint32_t src, uint32_t dst, int dsize);

/* The batch: shade what is gathered (wait: and wait for it, else it may
   stay in flight), or wait only where [lo, hi) of the frame buffer meets
   it (write: the access writes there). */
extern void n9_3d_flush(n9_3d_ctx_t *c, int wait);
extern void n9_3d_sync(n9_3d_ctx_t *c, uint32_t lo, uint32_t hi, int write);
static inline void
n9_3d_touch(n9_3d_ctx_t *c, uint32_t lo, uint32_t len, int write)
{
    if (c->pending)
        n9_3d_sync(c, lo, lo + len, write);
}

/* The GPU lane: gpu 1 opens it (Vulkan at run time; 0 when it cannot,
   and 3D stays on the CPU, at once). vram: &svga.vram, moved and
   imported when it can be (vram_alloc bytes from svga_init); NULL never. */
extern int  n9_3d_gpu_open(n9_3d_ctx_t *c, int gpu, uint8_t **vram, size_t vram_alloc);
extern void n9_3d_gpu_close(n9_3d_ctx_t *c);

#endif
