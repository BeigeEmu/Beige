/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Matrox Mystique/G100/G200 -- the 3D trapezoids' GPU lane
 *          ("Draw 3D on the host GPU (Vulkan)", vid_mga_gpu.c).
 *
 *          vid_mga.c walks a Gouraud/Z (TRAP) or texture-mapped
 *          (TEXTURE_TRAP) trapezoid's rows on the CPU, as blit_trap() and
 *          blit_texture_trap() do, leaving the drawing registers as they
 *          would, and hands the lane one state per trapezoid and one span
 *          per row with the row's start values. The lane batches them;
 *          a Vulkan kernel (vid_mga_gpu.comp) shades a batch at a flush,
 *          one invocation per pixel, and writes the bytes the CPU would.
 *
 *          Both records are read by the kernel as they are: every field
 *          4 bytes, the order the kernel's structs have.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef VID_MGA_GPU_H
#define VID_MGA_GPU_H

/* mga_gpu_state_t.flags */
#define MGA_GS_TEX     (1u << 0)  /* TEXTURE_TRAP, else TRAP */
#define MGA_GS_ZWRITE  (1u << 1)  /* ATYPE ZI */
#define MGA_GS_ZWIDTH  (1u << 2)  /* 32-bit Z */
#define MGA_GS_DEST32  (1u << 3)  /* 32 bpp, else 16 */
#define MGA_GS_G100    (1u << 4)  /* the G100's alpha and fog */
#define MGA_GS_FOGEN   (1u << 5)  /* MACCESS FOGEN */
#define MGA_GS_PITCHLIN (1u << 6) /* (unused by the kernel: tex_pitch says it) */
#define MGA_GS_2D      (1u << 7)  /* TRAP with ATYPE RPL, RSTR or BLK: fcol/bcol by the pattern */
#define MGA_GS_RSTR    (1u << 8)  /* ... RSTR: the BOP of the source and the destination */
#define MGA_GS_TRANSC  (1u << 9)  /* ... TRANSC: the pattern's zero bits leave the pixel */

typedef struct {
    uint32_t flags, zmode, dither, plnwt;
    uint32_t dz_lo, dz_hi;   /* Z step a pixel: dr[2], or extended_dr[2] with 32-bit Z */
    uint32_t dr, dg, db;     /* dr[6], dr[10], dr[14] */
    uint32_t d_s, d_t, d_q;  /* tmr[0], tmr[2], tmr[4] (not ds: cpu.h has it) */
    uint32_t dfog, dalpha;   /* fogxinc, alphaxinc */
    uint32_t texctl, texorg, texwidth, texheight, textrans, texfilter;
    int32_t  ta_key, ta_mask;
    uint32_t alphactrl, fogcol, tex_pitch, pal;
    /* MGA_GS_2D: the colours, the BOP (DWGCTRL 19:16), the pattern's x
       offset and its 8 rows of 16 bits (two rows a word) */
    uint32_t fcol, bcol, bop, xoff;
    uint32_t pat[4];
} mga_gpu_state_t;

typedef struct {
    uint32_t state;
    uint32_t ydst_lin;    /* the row's first pixel, in pixels */
    uint32_t zrow;        /* the Z row's byte address */
    int32_t  x_l, x_r;    /* the walk, x_l towards x_r (exclusive); MGA_GS_2D: x_l up */
    int32_t  cx0, cx1;    /* the pixels that pass the clip: [cx0, cx1] */
    uint32_t trans;       /* trans_masks bits for x & 3 */
    uint32_t selline;
    uint32_t z_lo, z_hi;  /* dr[0], or extended_dr[0] with 32-bit Z;
                             MGA_GS_2D: z_lo the pattern row */
    uint32_t r, g, b;     /* dr[4], dr[8], dr[12] */
    uint32_t s, t, q;     /* tmr[6], tmr[7], tmr[8] */
    uint32_t fog, alpha;  /* fogstart, alphastart */
    uint32_t row;         /* (the lane's: the span's row) */
} mga_gpu_span_t;

typedef struct mga_gpu_t mga_gpu_t;

/* Draws the trapezoids <snap> holds (n of them, each <snap_size> bytes,
   as vid_mga.c recorded them) on the CPU into <vram>: the serial
   drawing MGA_GPU_VERIFY compares a batch with. */
typedef void (*mga_gpu_replay_t)(void *priv, uint8_t *vram, const uint8_t *snap, int n);

/* NULL (logged) when the lane cannot run. <vram> is &svga.vram (it may
   move: VRAM imported for the GPU), <vram_alloc> what svga allocated. */
extern mga_gpu_t *mga_gpu_init(uint8_t **vram, size_t vram_alloc, uint32_t vram_size, svga_t *svga,
                               mga_gpu_replay_t replay, void *priv, size_t snap_size);
extern void       mga_gpu_close(mga_gpu_t *g);
extern int        mga_gpu_verifying(const mga_gpu_t *g);

/* One trapezoid: its state, its palette (768 bytes, r g b; used by 4/8-bit
   textures), the texture's bytes [tlo, thi) (thi 0: none), its spans and,
   when verifying, its snapshot for the replay. 1 when batched; 0 when it
   cannot be (its rows alias, or too many): the caller draws it on the CPU
   after mga_gpu_sync_all(). */
extern int  mga_gpu_add(mga_gpu_t *g, const mga_gpu_state_t *st, const uint8_t *lut, uint32_t tlo, uint32_t thi,
                        const mga_gpu_span_t *sp, int nsp, const void *snap);
/* Send the batch to the GPU (FIFO idle) */
extern void mga_gpu_submit(mga_gpu_t *g);
/* The batch sent and every batch finished, their bytes in VRAM */
extern void mga_gpu_sync_all(mga_gpu_t *g);
/* The same if a batch writes page <page> (or, <write>: reads it) */
extern uint8_t *mga_gpu_touch(mga_gpu_t *g);
static inline void
mga_gpu_access(mga_gpu_t *g, uint32_t addr, int write)
{
    const uint8_t t = mga_gpu_touch(g)[(addr >> 12) & 0xfff];

    if (t & (write ? 3 : 1))
        mga_gpu_sync_all(g);
}
/* Why a trapezoid stayed on the CPU (counted, logged at the first one) */
extern void mga_gpu_cpu(mga_gpu_t *g, int why);

enum {
    MGA_GPU_CPU_ATYPE,    /* not I/ZI/RPL/RSTR/BLK; a TEXTURE_TRAP not I/ZI */
    MGA_GPU_CPU_PWIDTH,   /* 8 or 24 bpp */
    MGA_GPU_CPU_TEXFMT,   /* texture format 5-7 */
    MGA_GPU_CPU_TEXCTL,   /* an unsupported TEXCTL mode combination */
    MGA_GPU_CPU_SHIFT,    /* texture width/height past 20 bits */
    MGA_GPU_CPU_FOGCOL,   /* fog colour above 24 bits */
    MGA_GPU_CPU_ZALIGN,   /* Z rows misaligned or past VRAM */
    MGA_GPU_CPU_WRAP,     /* rows wrap around VRAM */
    MGA_GPU_CPU_ALIAS,    /* the trapezoid's own rows alias */
    MGA_GPU_CPU_BIG,      /* more rows than a batch holds */
    MGA_GPU_CPU_XWRAP,    /* RPL/RSTR/BLK: a row's x walks past 32767 (the CPU's int16_t wraps) */
    MGA_GPU_CPU_COUNT
};

#endif
