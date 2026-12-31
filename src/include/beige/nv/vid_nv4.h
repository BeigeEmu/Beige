/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NVIDIA RIVA TNT (NV4) and RIVA TNT2 (NV5) -- shared state.
 *
 *          One nv4_t per chip; every block takes the chip it acts on, so
 *          two boards can coexist. The blocks live in src/video/nv/nv4/:
 *          the device shell (nv4_core.c), the legacy VGA path (nv4_vga.c)
 *          and one file per chip unit under subsystems/.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef VIDEO_NV4_H
#define VIDEO_NV4_H

#include <stdatomic.h>

/* ------------------------------------------------------------------ */
/* Chips and boards.                                                   */
/* ------------------------------------------------------------------ */
#define NV4_PCI_VENDOR           0x10de
#define NV4_PCI_DEVICE_TNT       0x0020 /* RIVA TNT (NV4) */
#define NV4_PCI_DEVICE_TNT2      0x0028 /* RIVA TNT2 / TNT2 Pro (NV5) */
#define NV4_PCI_DEVICE_TNT2_U    0x0029 /* RIVA TNT2 Ultra (NV5) */
#define NV4_PCI_DEVICE_VANTA     0x002c /* Vanta (NV5, 64-bit memory) */
#define NV4_PCI_DEVICE_TNT2_M64  0x002d /* RIVA TNT2 M64 (NV5, 64-bit memory) */
#define NV4_PCI_DEVICE_GF256     0x0100 /* GeForce 256 (NV10, SDR) */
#define NV4_PCI_DEVICE_GF256_DDR 0x0101 /* GeForce DDR (NV10, DDR) */

typedef enum nv4_chip_e {
    NV4_CHIP_TNT  = 4, /* NV4 */
    NV4_CHIP_TNT2 = 5, /* NV5 and its 64-bit variants */
    NV4_CHIP_NV10 = 10 /* GeForce 256: the NV5 units plus Celsius */
} nv4_chip_t;

/* ------------------------------------------------------------------ */
/* BAR0: the 16 MB register space.                                     */
/* ------------------------------------------------------------------ */
#define NV4_MMIO_SIZE            0x01000000

#define NV4_PMC_START            0x000000
#define NV4_PBUS_START           0x001000
#define NV4_PFIFO_START          0x002000
#define NV4_PFIFO_END            0x003fff
#define NV4_PRM_START            0x004000 /* real-mode trace */
#define NV4_PRM_END              0x005fff
#define NV4_PRMIO_START          0x007000 /* real-mode access registers */
#define NV4_PRMIO_END            0x007fff
#define NV4_PTIMER_START         0x009000
#define NV4_PTIMER_END           0x009fff
#define NV4_PRMVGA_START         0x0a0000 /* the VGA memory window */
#define NV4_PRMVGA_END           0x0bffff
#define NV4_PRMVIO_START         0x0c0000 /* VGA sequencer and graphics controller ports */
#define NV4_PRMVIO_END           0x0c7fff
#define NV4_PFB_START            0x100000
#define NV4_PFB_END              0x100fff
#define NV4_PEXTDEV_START        0x101000
#define NV4_PEXTDEV_END          0x101fff
#define NV4_PME_START            0x200000
#define NV4_PME_END              0x200fff
#define NV4_PROM_START           0x300000 /* the video BIOS, 64 KB */
#define NV4_PROM_END             0x30ffff
#define NV4_PGRAPH_START         0x400000
#define NV4_PGRAPH_END           0x401fff
#define NV4_PCRTC_START          0x600000
#define NV4_PCRTC_END            0x600fff
#define NV4_PRMCIO_START         0x601000 /* VGA CRTC and attribute ports */
#define NV4_PRMCIO_END           0x601fff
#define NV4_PVIDEO_START         0x680000
#define NV4_PVIDEO_END           0x6802ff
#define NV10_PVIDEO_START        0x008000 /* the GeForce 256's overlay */
#define NV10_PVIDEO_END          0x008fff
#define NV4_PRAMDAC_START        0x680300
#define NV4_PRAMDAC_END          0x680fff
#define NV4_PRMDIO_START         0x681000 /* VGA DAC ports */
#define NV4_PRMDIO_END           0x681fff
#define NV4_PRAMIN_START         0x700000 /* instance memory window, 1 MB */
#define NV4_PRAMIN_END           0x7fffff
#define NV4_USER_START           0x800000 /* FIFO channels */
#define NV4_USER_END             0xffffff

/* PMC */
#define NV4_PMC_BOOT_0           0x000000
#define NV4_PMC_INTR_0           0x000100
#define NV4_PMC_INTR_EN_0        0x000140
#define NV4_PMC_INTR_READ_0      0x000160
#define NV4_PMC_ENABLE           0x000200

#define NV4_PMC_INTR_PMEDIA      (1u << 4)
#define NV4_PMC_INTR_PFIFO       (1u << 8)
#define NV4_PMC_INTR_PGRAPH      (1u << 12)
#define NV4_PMC_INTR_PVIDEO      (1u << 16)
#define NV4_PMC_INTR_PTIMER      (1u << 20)
#define NV4_PMC_INTR_PCRTC       (1u << 24)
#define NV4_PMC_INTR_PBUS        (1u << 28)
#define NV4_PMC_INTR_SOFTWARE    (1u << 31)

/* PBUS */
#define NV4_PBUS_DEBUG_0         0x001080
#define NV4_PBUS_DEBUG_1         0x001084
#define NV4_PBUS_DEBUG_2         0x001088
#define NV4_PBUS_DEBUG_3         0x00108c
#define NV4_PBUS_INTR_0          0x001100
#define NV4_PBUS_INTR_EN_0       0x001140
#define NV4_PBUS_ROM_CONFIG      0x001200
#define NV4_PBUS_PCI_START       0x001800 /* PCI configuration space, mirrored */
#define NV4_PBUS_PCI_END         0x0018ff

/* PTIMER */
#define NV4_PTIMER_INTR_0        0x009100
#define NV4_PTIMER_INTR_EN_0     0x009140
#define NV4_PTIMER_NUMERATOR     0x009200
#define NV4_PTIMER_DENOMINATOR   0x009210
#define NV4_PTIMER_TIME_0        0x009400
#define NV4_PTIMER_TIME_1        0x009410
#define NV4_PTIMER_ALARM_0       0x009420

/* PFB */
#define NV4_PFB_BOOT_0           0x100000
#define NV4_PFB_DEBUG_0          0x100080
#define NV4_PFB_GREEN_0          0x1000c0
#define NV4_PFB_CONFIG_0         0x100200
#define NV4_PFB_CONFIG_1         0x100204
#define NV4_PFB_RTL              0x100300

/* PFB_BOOT_0 RAM_AMOUNT (bits 1:0) */
#define NV4_PFB_RAM_32MB         0 /* NV5; the NV4 resman calls this code 2MB */
#define NV4_PFB_RAM_4MB          1
#define NV4_PFB_RAM_8MB          2
#define NV4_PFB_RAM_16MB         3

/* PEXTDEV */
#define NV4_PEXTDEV_BOOT_0       0x101000
#define NV10_PFB_CFG0            0x100200
#define NV10_PFB_CFG1            0x100204
#define NV10_PFB_CSTATUS         0x10020c /* memory size in bytes */
#define NV10_PFB_TILE            0x100240 /* 8 tile regions: TILE, TLIMIT, TSIZE, TSTATUS */
#define NV10_PGRAPH_TILE         0x400b00 /* PGRAPH's own copy of them */
#define NV10_TILE_REGIONS        8

/* PCRTC */
#define NV4_PCRTC_INTR_0         0x600100
#define NV4_PCRTC_INTR_EN_0      0x600140
#define NV4_PCRTC_START_ADDR     0x600800
#define NV4_PCRTC_CONFIG         0x600804
#define NV4_PCRTC_RASTER         0x600808

/* PRAMDAC */
#define NV4_PRAMDAC_CU_START_POS     0x680300
#define NV4_PRAMDAC_NVPLL_COEFF      0x680500
#define NV4_PRAMDAC_MPLL_COEFF       0x680504
#define NV4_PRAMDAC_VPLL_COEFF       0x680508
#define NV4_PRAMDAC_PLL_COEFF_SELECT 0x68050c
#define NV4_PRAMDAC_PLL_SETUP_CTRL   0x680510
#define NV4_PRAMDAC_PLL_TEST_COUNTER 0x680514
#define NV4_PRAMDAC_PALETTE_TEST     0x680518
#define NV4_PRAMDAC_GENERAL_CONTROL  0x680600
#define NV4_PRAMDAC_TEST_CONTROL     0x680608
#define NV4_PRAMDAC_CHECKSUM         0x68060c

#define NV4_PRAMDAC_GC_ALT_MODE      (1u << 12) /* 565 at 16 bpp */
#define NV4_PRAMDAC_GC_BPC_8BITS     (1u << 20) /* 8 bits per palette component */

/* PRMIO: real-mode access through I/O 3D0-3D3 */
#define NV4_PRMIO_RMA_ID         0x007100
#define NV4_PRMIO_RMA_PTR        0x007104
#define NV4_PRMIO_RMA_DATA       0x007108
#define NV4_PRMIO_RMA_DATA32     0x00710c
#define NV4_RMA_ID_CODE          0x2b16d065

/* Extended CRTC indexes (unlocked by writing 0x57 to CR1F) */
#define NV4_CR_RPC0              0x19 /* start address 20:16, row offset 10:8 */
#define NV4_CR_RPC1              0x1a
#define NV4_CR_FF                0x1b
#define NV4_CR_ENH               0x1c
#define NV4_CR_PAGE0             0x1d /* write page */
#define NV4_CR_PAGE1             0x1e /* read page */
#define NV4_CR_LOCK              0x1f
#define NV4_CR_FFLWM             0x20
#define NV4_CR_SHADOW_LOCK       0x21
#define NV4_CR_FAB_ID            0x23
#define NV4_CR_LSR               0x25
#define NV4_CR_CHIP_ID           0x27
#define NV4_CR_PIXEL             0x28
#define NV4_CR_PAGE_OVFL         0x29
#define NV4_CR_HEB               0x2d
#define NV4_CR_HCUR_ADDR2        0x2f
#define NV4_CR_HCUR_ADDR0        0x30
#define NV4_CR_HCUR_ADDR1        0x31
#define NV4_CR_RL0               0x34
#define NV4_CR_RL1               0x35
#define NV4_CR_SP1_STATUS        0x36 /* NV5: second serial port, in */
#define NV4_CR_SP1_WR            0x37 /* NV5: second serial port, out */
#define NV4_CR_RMA               0x38
#define NV4_CR_ILACE             0x39
#define NV4_CR_DDC_STATUS        0x3e
#define NV4_CR_DDC_WR            0x3f
#define NV4_CR_PCI_TO            0x40

#define NV4_CR_LOCK_RW           0x57
#define NV4_CR_LOCK_RO           0x75
#define NV4_CR_LOCK_LOCK         0x99

/* ------------------------------------------------------------------ */
/* PFIFO.                                                              */
/* ------------------------------------------------------------------ */
#define NV4_CHANNELS    32 /* 16 on the TNT/TNT2, 32 on the NV10 */
#define NV4_SUBCHANNELS 8
#define NV4_CACHE1_SIZE 32 /* entries; PIO channels see 124 bytes free */

/* RAMHT engines */
#define NV4_ENGINE_SW       0
#define NV4_ENGINE_GRAPHICS 1
#define NV4_ENGINE_DVD      2

/* What an engine did with a method the puller handed it. */
typedef enum nv4_mthd_result_e {
    NV4_MTHD_DONE,  /* taken (executed, or trapped to the driver) */
    NV4_MTHD_STALL  /* not taken: the engine is held; retry later */
} nv4_mthd_result_t;

typedef struct nv4_pfifo_s {
    uint32_t delay_0;
    uint32_t dma_timeslice;
    uint32_t pio_timeslice;
    uint32_t timeslice;
    uint32_t next_channel;
    uint32_t intr;
    uint32_t intr_en;
    uint32_t ramht;
    uint32_t ramfc;
    uint32_t ramro;
    uint32_t caches;       /* REASSIGN */
    uint32_t mode;         /* bit per channel: DMA */
    uint32_t dma;          /* bit per channel: DMA work pending */
    uint32_t size;
    uint32_t runout_put;
    uint32_t runout_get;

    /* CACHE0: one entry, used by the driver to resend a method */
    uint32_t c0_push0;
    uint32_t c0_push1;
    uint32_t c0_pull0;
    uint32_t c0_pull1;
    uint32_t c0_hash;
    uint32_t c0_put;
    uint32_t c0_get;
    uint32_t c0_engine;
    uint32_t c0_method;
    uint32_t c0_data;

    /* CACHE1 and its channel's DMA pusher */
    uint32_t c1_push0;
    uint32_t c1_push1;     /* CHID 3:0 (NV10 4:0), MODE 8 */
    uint32_t c1_ref;       /* NV10 reference counter (CACHE1_REF, RAMFC 08h) */
    uint32_t c1_dma_push;  /* ACCESS 0, STATE 4, BUFFER 8, STATUS 12 */
    uint32_t c1_dma_fetch;
    uint32_t c1_dma_put;
    uint32_t c1_dma_get;
    uint32_t c1_dma_dcount;
    uint32_t c1_dma_jmp_shadow;
    uint32_t c1_dma_rsvd_shadow;
    uint32_t c1_dma_data_shadow;
    uint32_t c1_dma_state; /* METHOD 12:2, SUBCH 15:13, COUNT 28:18, ERROR 31:30 */
    uint32_t c1_dma_instance;
    uint32_t c1_dma_ctl;
    uint32_t c1_dma_limit;
    uint32_t c1_dma_tlb_tag;
    uint32_t c1_dma_tlb_pte;
    uint32_t c1_pull0;     /* ACCESS 0, HASH failed 4, DEVICE software 8 */
    uint32_t c1_pull1;     /* ENGINE 1:0 */
    uint32_t c1_hash;
    uint32_t c1_put;       /* entry index */
    uint32_t c1_get;
    uint32_t c1_engine;    /* 2 bits per subchannel, 4 apart */
    uint32_t c1_method[NV4_CACHE1_SIZE];
    uint32_t c1_data[NV4_CACHE1_SIZE];

    int busy;              /* the run loop is active (no reentry) */
} nv4_pfifo_t;

/* ------------------------------------------------------------------ */
/* PGRAPH.                                                             */
/* ------------------------------------------------------------------ */
#define NV4_PGRAPH_DEBUG_0         0x400080
#define NV4_PGRAPH_DEBUG_1         0x400084
#define NV4_PGRAPH_DEBUG_2         0x400088
#define NV4_PGRAPH_DEBUG_3         0x40008c
#define NV4_PGRAPH_INTR            0x400100
#define NV4_PGRAPH_NSTATUS         0x400104
#define NV4_PGRAPH_NSOURCE         0x400108
#define NV4_PGRAPH_INTR_EN         0x400140
#define NV4_PGRAPH_CTX_SWITCH1     0x400160 /* class, flags, operation */
#define NV4_PGRAPH_CTX_SWITCH2     0x400164 /* mono/color format, notify DMA */
#define NV4_PGRAPH_CTX_SWITCH3     0x400168 /* DMA objects A and B */
#define NV4_PGRAPH_CTX_SWITCH4     0x40016c /* object instance */
#define NV4_PGRAPH_CTX_CONTROL     0x400170
#define NV4_PGRAPH_CTX_USER        0x400174 /* subchannel 15:13, channel 27:24 */
#define NV4_PGRAPH_CTX_CACHE1      0x400180 /* 8 each, one per subchannel */
#define NV4_PGRAPH_CTX_CACHE2      0x4001a0
#define NV4_PGRAPH_CTX_CACHE3      0x4001c0
#define NV4_PGRAPH_CTX_CACHE4      0x4001e0
#define NV4_PGRAPH_SOURCE_COLOR    0x40050c
#define NV4_PGRAPH_UCLIP_MIN       0x40053c /* x, y */
#define NV4_PGRAPH_UCLIP_MAX       0x400544 /* x, y */
#define NV4_PGRAPH_UCLIPA_MIN      0x400560 /* x, y: the image classes' own clip */
#define NV4_PGRAPH_UCLIPA_MAX      0x400568 /* x, y */
#define NV4_PGRAPH_MONO_COLOR0     0x400600
#define NV4_PGRAPH_ROP3            0x400604
#define NV4_PGRAPH_BETA_AND        0x400608
#define NV4_PGRAPH_BETA_PREMULT    0x40060c
#define NV4_PGRAPH_BOFFSET         0x400640 /* 6 surfaces */
#define NV4_PGRAPH_BBASE           0x400658
#define NV4_PGRAPH_BPITCH          0x400670 /* 5 */
#define NV4_PGRAPH_BLIMIT          0x400684 /* 6; bit 31: no surface */
#define NV4_PGRAPH_BSWIZZLE2       0x40069c
#define NV4_PGRAPH_BSWIZZLE5       0x4006a0
#define NV4_PGRAPH_STATUS          0x400700
#define NV4_PGRAPH_TRAPPED_ADDR    0x400704
#define NV4_PGRAPH_TRAPPED_DATA    0x400708
#define NV4_PGRAPH_SURFACE         0x40070c
#define NV4_PGRAPH_STATE           0x400710
#define NV4_PGRAPH_NOTIFY          0x400714
#define NV4_PGRAPH_FIFO            0x400720
#define NV4_PGRAPH_BPIXEL          0x400724 /* 4 bits per surface */
#define NV4_PGRAPH_FFINTFC_ST2     0x400754
#define NV4_PGRAPH_FFINTFC_ST2_D   0x400758
#define NV4_PGRAPH_PATT_COLOR0     0x400800
#define NV4_PGRAPH_PATT_COLOR1     0x400804
#define NV4_PGRAPH_PATTERN         0x400808 /* 2: the 8x8 mono pattern */
#define NV4_PGRAPH_PATTERN_SHAPE   0x400810 /* shape 1:0, color select 4 */
#define NV4_PGRAPH_CHROMA          0x400814
#define NV4_PGRAPH_STORED_FMT      0x400830 /* formats of mono, pattern, chroma */
#define NV4_PGRAPH_PATT_COLORRAM   0x400900 /* 64: the color pattern, X8R8G8B8 */

#define NV4_PGRAPH_INTR_NOTIFY         (1u << 0)
#define NV4_PGRAPH_INTR_MISSING_HW     (1u << 4)
#define NV4_PGRAPH_INTR_CONTEXT_SWITCH (1u << 12)
#define NV4_PGRAPH_INTR_BUFFER_NOTIFY  (1u << 16)

/* NSOURCE: why a NOTIFY interrupt was raised */
#define NV4_NSOURCE_NOTIFICATION   (1u << 0)
#define NV4_NSOURCE_DATA_ERROR     (1u << 1)
#define NV4_NSOURCE_PROTECTION     (1u << 2)
#define NV4_NSOURCE_ILLEGAL_MTHD   (1u << 6)
#define NV4_NSOURCE_STATE_INVALID  (1u << 11)
#define NV4_NSOURCE_DOUBLE_NOTIFY  (1u << 12)

/* Surfaces, as PGRAPH numbers them */
#define NV4_SURF_DST   0
#define NV4_SURF_SRC   1
#define NV4_SURF_COLOR 2
#define NV4_SURF_ZETA  3
#define NV4_SURF_SWZ   5

/* What a class method did. */
#define NV4_GR_OK      0
#define NV4_GR_ILLEGAL 1 /* not a method of the class: the driver emulates it */
#define NV4_GR_MISSING 2 /* a software method */

/* Per-channel progress of primitives and transfers: what a method stream
   leaves half done (vertices, image data). Object state proper lives in
   the PGRAPH registers, which the driver saves and restores on a channel
   switch. */
typedef struct nv4_gr_chan_s {
    uint32_t color;            /* solid primitives, GDI color 1 */
    uint32_t color0;           /* GDI color 0 */
    int32_t  vx[3], vy[3];     /* lines and triangles */
    int      nvtx;

    /* image transfers: IFC, SIFC, IIFC, GDI blocks C/E */
    int32_t  img_x, img_y;     /* top left */
    int32_t  img_dx, img_dy;   /* SIFC: 12.20 output step per input pixel */
    int32_t  img_fx, img_fy;   /* SIFC: 12.4 output origin */
    uint32_t in_w, in_h;
    uint32_t out_w, out_h;
    uint32_t tfc_cx, tfc_cy;   /* TFC: the clip's left and top (its right and bottom in out_w, out_h) */
    uint32_t pos;              /* pixels received */
    uint32_t sifc_size;        /* SIFC input size, latched until the point */
    int      img_kind;         /* which GDI block or class is streaming */
    uint32_t iifc_pal;         /* IIFC palette offset */
    uint32_t iifc_fmt;         /* IIFC index format */
    uint32_t font;             /* GDI blocks F/G: pitch 31:28, offset 27:0 */

    /* blit */
    int32_t  blit_sx, blit_sy, blit_dx, blit_dy;

    /* M2MF */
    uint32_t m2mf_in, m2mf_out;
    int32_t  m2mf_pitch_in, m2mf_pitch_out;
    uint32_t m2mf_len, m2mf_count, m2mf_fmt;

    /* SIFM */
    int32_t  sifm_x, sifm_y;
    uint32_t sifm_w, sifm_h;
    int32_t  sifm_dudx, sifm_dvdy;
    uint32_t sifm_in_size, sifm_in_fmt, sifm_in_off;

    /* DVD subpicture: the output rectangle, then the image and the
       overlay, each a scaled source in its own DMA object */
    int32_t  dvd_x, dvd_y;
    uint32_t dvd_w, dvd_h;
    struct {
        int32_t  dudx, dvdy;
        uint32_t size, fmt, off, point;
    } dvd[2];
} nv4_gr_chan_t;

/* The 3D classes' state, as the methods gave it, per channel: the
   driver never touches it, so a channel switch needs no save. */
typedef struct nv4_d3d_vtx_s {
    float    sx, sy, sz, rhw;
    uint32_t color;    /* A8R8G8B8 */
    uint32_t specular; /* fog 31:24, R8G8B8 */
    float    tu[2], tv[2];
    float    tr[2];    /* NV10: a cube map's third coordinate */
} nv4_d3d_vtx_t;

typedef struct nv4_d3d_s {
    uint32_t      color_key;
    uint32_t      offset[2];
    uint32_t      format[2];
    uint32_t      filter[2];
    uint32_t      blend;
    uint32_t      control[3];     /* DX5: [0] only */
    uint32_t      fog_color;
    uint32_t      comb_alpha[2];  /* DX6 */
    uint32_t      comb_color[2];
    uint32_t      comb_factor;
    nv4_d3d_vtx_t vtx[16];
    int           state;          /* index of the derived draw state in the batch, -1: none */
} nv4_d3d_t;

struct nv4_3d_batch_s;

/* NV10 Celsius (class 56h), per channel: the methods as written (by
   method / 4), and the primitive being assembled. A vertex after the
   transform engine: clip-space position (or, passed through, window x,
   y, z and 1/w), colours 0-1 (secondary alpha: the fog factor) and two
   texture coordinates. */
#define NV10_CEL_REGS 0x800
typedef struct nv10_cvtx_s {
    float c[4];
    float col0[4], col1[4];
    float tex[2][3]; /* s, t, r (r: cube maps) */
    int   pass;
    int   has_win;     /* win[] holds the engine's exact window position */
    float win[4];      /* x, y, z after the divide and viewport, 1/w */
    int   edge;        /* the edge from it to the next vertex is a boundary (EDGEFLAG) */
} nv10_cvtx_t;

/* the current ("immediate") attributes: position, colours, two texture
   coordinate sets, normal, fog, weight */
typedef struct nv10_attr_s {
    float pos[4], col0[4], col1[4], tex[2][4], nrm[3], fog, wgt;
} nv10_attr_t;

/* one vertex out of it: the window position as fp32 bits (x, y, z,
   1/w), clip space for the clipper, 8-bit colours, texture coordinates
   (s/q, t/q, r/q, and s, t, r, q before the divide for a cube map), the
   fog distance and polynomial */
typedef struct nv10_xf_out_s {
    uint32_t pos[4];
    float    clip[4];
    uint8_t  col0[4], col1[4];
    float    tex[2][3];
    float    texraw[2][4];
    float    fog, fogd;
} nv10_xf_out_t;

/* the last vertices through the transform engine, by their attributes'
   bits: indexed primitives send the same vertex again and again, and its
   result depends on nothing else while the state stays (nv10_xf.c) */
#define NV10_XF_VCACHE 128
typedef struct nv10_xf_vc_s {
    nv10_attr_t   a;
    nv10_xf_out_t o;
    uint32_t      gen; /* the nv10_xf_t vc_gen it was made under */
    uint32_t      pend; /* Beige: 1 + the queued vertex computing o (nv10_celsius.c's T&L queue), 0: o holds it */
} nv10_xf_vc_t;

/* the transform engine's state as the chip holds it (nv10_xf.c): the
   vec4 file, the lighting vec3 file and scalars (lighting floats), the
   two mode words; rebuilt from the methods when one changes */
typedef struct nv10_xf_s {
    uint32_t xfrm[0x3c][4];
    uint32_t lv[0x30][4]; /* x, y, z; the fourth word 0 (four-lane loads) */
    uint32_t sa[4], sb[20], sc[12], sd[12];
    uint32_t misc_a, misc_b;
    int      built;
    /* worked out from the mode words by nv10_xf_build(), so that
       nv10_xf_vertex() computes only what reaches its outputs */
    uint8_t  light, weight, fog_mode, eye_local;
    uint8_t  need_nrm, need_epos, need_epos3, need_ev, need_refl;
    uint8_t  tg[2][4];           /* texgen mode per unit and coordinate */
    uint8_t  nl, li[8], lm[8];   /* the lights the lighting loop reaches, their modes */
    uint32_t spot_k[8][4];       /* the spot vectors in lighting floats */
    uint32_t xt[9][4][4];        /* the matrices (vec4 slots 0-23h) by column */
    uint8_t  xt_special[9];      /* a matrix holds an infinity or NaN */
    /* kept by nv10_xf_build(), which only moves vc_gen on (it clears
       everything above): an entry of an older generation is empty */
    uint32_t     vc_gen;
    nv10_xf_vc_t vc[NV10_XF_VCACHE];
} nv10_xf_t;

typedef struct nv10_cel_s {
    uint32_t    r[NV10_CEL_REGS];
    int         prim;      /* nv10_begin_end, 0: none */
    int         nv;        /* vertices so far in the primitive */
    uint32_t    w[32];     /* an inline vertex's words being gathered */
    int         nw;
    int         inline_total; /* Beige: an inline vertex's words for the formats (0: work it out again) */
    nv10_cvtx_t first;     /* fans and polygons pivot on it */
    nv10_cvtx_t hist[4];   /* the last vertices, by index mod 4 */
    nv10_attr_t cur;
    int         edge;      /* the current edge flag (EDGEFLAG) */
    int         state;     /* its draw state in the batch, -1: none */
    nv10_xf_t   xf;
} nv10_cel_t;

/* ------------------------------------------------------------------ */
/* Board options.                                                      */
/* ------------------------------------------------------------------ */
typedef struct nv4_board_s {
    const char *name;         /* its "bios" option value */
    const char *rom_path;
    uint16_t    device_id;
    nv4_chip_t  chip;
    uint8_t     revision;     /* PCI revision and PMC_BOOT_0 revision */
    uint8_t     mem_64bit;    /* 64-bit memory bus (M64, Vanta) */
    uint8_t     sgram;        /* SGRAM rather than SDRAM */
    uint8_t     crystal_14m;  /* 14.318 MHz crystal rather than 13.5 MHz */
    uint8_t     ddr;          /* DDR memory (NV10) */
    uint8_t     tv_pal;       /* TV mode strapped to PAL rather than disabled (NV10) */
} nv4_board_t;

/* ------------------------------------------------------------------ */
/* Chip state.                                                         */
/* ------------------------------------------------------------------ */
typedef struct nv4_s {
    svga_t             svga;
    const nv4_board_t *board;
    nv4_chip_t         chip;
    int                is_agp;

    /* PCI */
    uint8_t  pci_regs[256];
    uint8_t  pci_slot;
    uint8_t  irq_state;
    uint32_t mmio_base;     /* BAR0 */
    uint32_t lfb_base;      /* BAR1 */
    uint32_t lfb_size;      /* 16 MB (NV4) or 32 MB (NV5) */
    uint16_t subsys_vendor;
    uint16_t subsys_id;

    /* Memory */
    uint32_t vram_size;
    uint32_t vram_mask;
    uint32_t ramin_flip;    /* PRAMIN offset ^ ramin_flip = VRAM offset */

    rom_t         bios_rom;
    /* Beige: the BIOS is an SST 29EE010 flash chip (nv4_flash_*): its
       command state, the page being loaded and whether anything was
       written (then saved as flash_nvr in the machine's nvr folder). */
    uint8_t       flash_cycle;
    uint8_t       flash_id;
    uint8_t       flash_loading;
    uint8_t       flash_dirty;
    int32_t       flash_page;
    uint8_t       flash_buf[128];
    uint8_t       flash_loaded[128];
    char          flash_nvr[64];
    mem_mapping_t mmio_mapping;
    mem_mapping_t lfb_mapping;

    /* PMC */
    uint32_t pmc_intr;      /* software interrupt bit only; the rest is gathered */
    uint32_t pmc_intr_en;
    uint32_t pmc_enable;

    /* PBUS */
    uint32_t pbus_debug[4];
    uint32_t pbus_intr;
    uint32_t pbus_intr_en;
    uint32_t pbus_rom_config;
    uint32_t pbus_pci_nv20; /* ROM shadow */
    uint32_t pbus_pci_nv22; /* scratch */
    uint32_t pbus_pci_nv23;

    /* PTIMER (counts nanoseconds of guest time) */
    uint32_t   ptimer_intr;
    uint32_t   ptimer_intr_en;
    uint32_t   ptimer_num;
    uint32_t   ptimer_den;
    uint64_t   ptimer_time;
    uint32_t   ptimer_alarm;
    uint64_t   ptimer_last_tsc;
    double     ptimer_frac;
    pc_timer_t ptimer_timer;

    /* Engine time: the puller hands PGRAPH a method only once the
       work before it is done in guest time (nv4_pfifo.c) */
    uint64_t   eng_tsc;   /* when PGRAPH finishes what it was given */
    uint64_t   eng_bytes; /* framebuffer bytes moved by the current method */
    uint64_t   eng_px3d;  /* 3D pixels drawn by the current method */
    pc_timer_t eng_timer;
    pc_timer_t kick_timer; /* the pullers resumed after a register write */
    /* TSC ticks per method, per byte and per 3D pixel, for the clocks in
       eng_clk (nvclk, mclk, CPU) */
    double     eng_k_base, eng_k_byte, eng_k_px;
    double     eng_clk[3];
    uint64_t   eng_base_ticks;  /* (uint64_t) eng_k_base: a method that moved nothing */
    uint64_t   eng_slack_ticks; /* NV4_ENG_SLACK_US in TSC ticks at eng_slack_clk */
    uint64_t   eng_reset_ticks; /* floor(2 x cpuclock): a busy time past it means the TSC was reset */
    double     eng_slack_clk;

    /* PFB and PEXTDEV */
    uint32_t pfb_boot_0;
    uint32_t pfb_debug_0;
    uint32_t pfb_green_0;
    uint32_t pfb_config_0;
    uint32_t pfb_config_1;
    uint32_t pfb_rtl;
    uint32_t straps;        /* PEXTDEV_BOOT_0 as strapped */
    uint32_t straps_ovr;    /* as overwritten by software (bit 11 set; NV10 bit 31) */
    uint32_t pfb_nv10[0x400 >> 2]; /* NV10 PFB 100000h-1003ffh: CFG, timings, tiles */
    uint32_t nv10_tile_log;        /* tile register writes still logged (debug_cmd "dev tiles") */
    uint32_t nv10_bad_rt;          /* the last Celsius RT_FORMAT logged as not drawn */
    uint32_t pcrtc_nv10[0x40];     /* NV10 PCRTC 600800h-6008ffh the TNT has not (CURSOR_CONFIG 810h) */

    /* PCRTC */
    uint32_t pcrtc_intr;
    uint32_t pcrtc_intr_en;
    uint32_t pcrtc_start;
    int      pcrtc_start_vga; /* the VGA registers set the start, not PCRTC_START */
    uint32_t pcrtc_config;
    /* 15/16 bpp scan-out through the palette as a gamma ramp: a table
       per format, built for the palette in gamma_clut */
    uint32_t gamma_table[2][65536]; /* [0] X1R5G5B5, [1] R5G6B5 */
    uint32_t gamma_clut[256];
    int      gamma_valid[2];

    /* PRAMDAC */
    uint32_t cursor_pos;
    uint32_t nvpll;
    uint32_t mpll;
    uint32_t vpll;
    uint32_t pll_select;
    uint32_t pll_setup;
    uint32_t pll_test;
    uint32_t palette_test;
    uint32_t general_control;
    uint32_t test_control;
    uint32_t tv_regs[8];    /* TV_SETUP .. TV_TEST_CONTROL */
    double   nvclk_hz;
    double   mclk_hz;
    double   vclk_hz;

    /* Legacy VGA extensions */
    uint8_t  cr_lock;       /* 0 locked, 1 read-only, 3 read/write */
    uint8_t  rma_mode;      /* CR38 */
    uint32_t rma_ptr;
    uint32_t rma_data32;    /* coalescing buffer of RMA DATA32 */
    uint8_t  pci_to;        /* CR40 */

    /* DDC */
    void *i2c;
    void *ddc;
    void *i2c1; /* NV5's second serial port (SPSCL1/SPSDA1), nothing on it */

    nv4_pfifo_t pfifo;

    /* PGRAPH: the register file is the engine's state */
    uint32_t      pgraph_regs[0x2000 / 4];
    uint32_t      pgraph_nv10[0x2000 / 4]; /* NV10 registers the TNT has not (by NV10 address) */
    nv4_gr_chan_t gr_chan[NV4_CHANNELS];
    nv4_d3d_t     d3d[NV4_CHANNELS];
    nv10_cel_t   *cel;            /* NV10: NV4_CHANNELS of them */
    struct nv10_tlq_s *tlq;       /* NV10: vertices waiting for T&L on worker threads (nv10_celsius.c) */
    const nv10_cel_t *cel_cur;    /* the channel's Celsius state a triangle is drawn with */
    struct nv4_3d_batch_s *batch3d; /* triangles set up, not yet drawn */
    int           render_threads;     /* 3D span shading threads, 1 = inline */
    int           gpu_raster;         /* 3D span shading on the host GPU */
    uint32_t      dbg_cls_count[256]; /* methods per class, for the debug hook */
    /* what the guest asked for that is not modeled (nv4_gap) */
    struct {
        uint8_t     cls;
        uint16_t    mthd;
        const char *what;
        uint32_t    count;
    } dbg_gap[64];
    int           dbg_gaps;
    /* channel control area accesses, for the debug hook */
    struct {
        uint32_t reads, writes, last_off, last_val;
    } dbg_user[NV4_CHANNELS];
    uint32_t      dbg_trace;          /* methods left to log */
    int           dbg_trace_ch;       /* only this channel's, or -1 */
    int           dbg_trace_novtx;    /* methods and binds only, no 3D vertices or pushes */
    int           dbg_log_cls;        /* log every method of this class ("dev logclass", NV4_LOGCLASS), or -1 */
    uint32_t      dbg_regtrace;       /* register writes left to log */
    int           dbg_regtrace_reads; /* and the register reads (but PTIMER's) */
    /* "dev reads N": the registers read most over the next N reads */
    uint32_t      dbg_reads_left;
    uint32_t      dbg_read_addr[64], dbg_read_count[64];
    uint32_t      dbg_vblanks;        /* vertical blanks, for "dev 3d" */
    uint32_t      vblank_count;       /* vertical blanks since power-on */
    /* DMA into system memory, for the debug hook: the last writes and
       the translations through a page table entry not marked present */
    struct {
        uint32_t inst, offset, addr, len;
    } dbg_sysw[8];
    uint32_t      dbg_sysw_n;
    uint32_t      dbg_dma_np, dbg_np_inst, dbg_np_offset, dbg_np_pte;
    /* 2D pixels with a plain store gathered into a run on one row, to
       join the 3D batch as a fill (nv4_pgraph_2d.c) */
    struct {
        int      n;
        uint32_t base, pitch, lim, v;
        int      bpp;
        int32_t  y, x0, x1;
    } run2d;

    /* PVIDEO (nv4_pvideo.c): the overlay's registers, its interrupt
       and the buffer being scanned out */
    uint32_t pvideo_regs[0x300 / 4];
    uint32_t pvideo_intr, pvideo_intr_en;
    uint32_t pvideo_shown;
    /* the GeForce 256's own overlay, 008000h-008FFFh: its registers,
       whether a buffer has been taken since the last STOP, and how many
       writes are left to log */
    uint32_t pvideo_nv10[0x1000 / 4];
    int      pvideo_nv10_on;
    int      pvideo_nv10_log;

    /* PME (nv4_pme.c), INTR_0 and INTR_EN_0 among them; with the media
       port idle the engine changes none of them */
    uint32_t pme_regs[0x1000 / 4];

    /* The new VGA core (nv4_vga_core.c): in use (Preferences > Cores),
       the CRTC index with all its 8 bits (the core keeps 6), and the
       cursor and overlay as the frame being drawn shows them. */
    int     core;
    uint8_t cr_idx;
    struct {
        int      frame;
        int      ena;
        int      x, y;
        int      size;
        int      bpp;
        int      in_fb;
        int      blend;
        uint32_t addr;
        int      ovl_ena;
        int      ovl_x, ovl_y;
        int      ovl_w, ovl_h;
    } shown;
} nv4_t;

/* A line of the overlay to draw (nv4_pvideo.c): its pixels p[0..hdisp-1]
   at bpp, line sy of the picture whose bytes start at fb (pitch from
   the PCRTC), the overlay's window at ox, oy and w pixels wide. */
typedef struct {
    uint32_t *p;
    int       sy, ox, oy, w, hdisp, bpp;
    uint32_t  fb;
} nv4_ovl_line_t;

/* nv4_core.c */
#ifdef ENABLE_NV4_LOG
extern void nv4_log(const char *fmt, ...);
#else
#    define nv4_log(fmt, ...)
#endif
extern uint32_t nv4_mmio_read(nv4_t *nv4, uint32_t addr, int len);
extern void     nv4_mmio_write(nv4_t *nv4, uint32_t addr, uint32_t val, int len);
extern uint8_t  nv4_pci_cfg_read(nv4_t *nv4, int addr);
extern void     nv4_pci_cfg_write(nv4_t *nv4, int addr, uint8_t val);
extern uint8_t  nv4_rom_read(nv4_t *nv4, uint32_t off);
extern uint32_t nv4_vram_size_code(const nv4_t *nv4);

/* nv4_vga.c */
extern uint8_t nv4_vga_in(uint16_t addr, void *priv);
extern void    nv4_vga_out(uint16_t addr, uint8_t val, void *priv);
extern void    nv4_vga_init(nv4_t *nv4);
extern void    nv4_vga_close(nv4_t *nv4);
extern void    nv4_vga_reset(nv4_t *nv4);
extern void    nv4_vga_update_mapping(nv4_t *nv4);
extern void    nv4_vga_update_banks(nv4_t *nv4);
extern void    nv4_vga_mem_access(nv4_t *nv4, uint32_t addr, int n, int write);
/* nv4_vga_core.c: the new VGA core */
extern void    nv4_core_init(nv4_t *nv4);
extern uint8_t nv4_core_in(nv4_t *nv4, uint16_t addr);
extern void    nv4_core_out(nv4_t *nv4, uint16_t addr, uint8_t val);
extern void    nv4_core_flip(nv4_t *nv4, uint32_t start);
extern int     nv4_core_raster(nv4_t *nv4, int *vblank);
extern void    nv4_core_redraw(nv4_t *nv4);
extern void    nv4_core_scan(nv4_t *nv4, uint32_t *lo, uint32_t *pitch, int *lines);

/* subsystems/nv4_pmc.c */
extern void     nv4_pmc_reset(nv4_t *nv4);
extern uint32_t nv4_pmc_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pmc_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern uint32_t nv4_pmc_pending(nv4_t *nv4);
extern void     nv4_pmc_update_irq(nv4_t *nv4);

/* subsystems/nv4_pbus.c */
extern void     nv4_pbus_reset(nv4_t *nv4);
extern uint32_t nv4_pbus_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pbus_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern uint32_t nv4_prmio_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_prmio_write(nv4_t *nv4, uint32_t addr, uint32_t val);

/* subsystems/nv4_ptimer.c */
extern void     nv4_ptimer_init(nv4_t *nv4);
extern void     nv4_ptimer_reset(nv4_t *nv4);
extern uint32_t nv4_ptimer_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_ptimer_write(nv4_t *nv4, uint32_t addr, uint32_t val);

/* subsystems/nv4_pfb.c */
extern void     nv4_pfb_reset(nv4_t *nv4);
extern uint32_t nv4_pfb_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pfb_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern uint32_t nv10_pgraph_tile_read(nv4_t *nv4, uint32_t addr);
extern void     nv10_pgraph_tile_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern void     nv10_tile_dump(nv4_t *nv4);
extern uint32_t nv4_pextdev_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pextdev_write(nv4_t *nv4, uint32_t addr, uint32_t val);
/* "dev trace N [CH]": log this event of channel <ch>? (counts it) */
#define NV4_TRACE(nv4, ch) \
    ((nv4)->dbg_trace && (((nv4)->dbg_trace_ch < 0) || ((nv4)->dbg_trace_ch == (int) (ch))) && (nv4)->dbg_trace--)

extern uint32_t nv4_straps(const nv4_t *nv4);
extern uint32_t nv4_straps_cur(const nv4_t *nv4);
extern int      nv10_celsius_method(nv4_t *nv4, int chid, uint32_t mthd, uint32_t data);
extern void     nv10_celsius_reset(nv4_t *nv4);
extern void     nv10_tl_drain(nv4_t *nv4);
extern int      nv10_tl_keeps(nv4_t *nv4, int cls, int chid, uint32_t mthd);
extern void     nv10_tl_close(nv4_t *nv4);
extern int      nv10_cel_dbg_tris;
extern int      nv10_pick_x, nv10_pick_y, nv10_pick_n;
extern uint32_t nv10_dbg_idx[3], nv10_dbg_off;
extern void     nv10_xf_build(nv10_cel_t *c);
extern void     nv10_xf_vertex(const nv10_xf_t *x, const nv10_attr_t *a, nv10_xf_out_t *o);
extern void     nv10_xf_compute(const nv10_xf_t *x, const nv10_attr_t *a, nv10_xf_out_t *o);
extern nv10_xf_vc_t *nv10_xf_vc_slot(nv10_xf_t *x, const nv10_attr_t *a);
extern void     nv4_3d_cel_triangle(nv4_t *nv4, int chid, nv10_cel_t *c, const nv4_d3d_vtx_t *v0,
                                    const nv4_d3d_vtx_t *v1, const nv4_d3d_vtx_t *v2);

/* Channels: 16 on the TNT/TNT2, 32 on the NV10 (5-bit channel ids in
   PUSH1, RAMHT, CTX_USER and the trapped address). */
static inline int
nv4_nchannels(const nv4_t *nv4)
{
    return (nv4->chip == NV4_CHIP_NV10) ? 32 : 16;
}

/* Surface pitches: 13 bits on the TNT/TNT2 (to 8176 bytes), 16 on the
   NV10, whose driver uses 8192 at 2048x1536x32 */
static inline uint32_t
nv4_pitch_mask(const nv4_t *nv4)
{
    return (nv4->chip == NV4_CHIP_NV10) ? 0xfff0 : 0x1ff0;
}

static inline uint32_t
nv4_chid_mask(const nv4_t *nv4)
{
    return (nv4->chip == NV4_CHIP_NV10) ? 0x1f : 0x0f;
}

/* PGRAPH_TRAPPED_ADDR: the TNT's method 12:2, subchannel 15:13, channel
   27:24; the NV10's method 12:2, subchannel 18:16, channel 24:20. */
/* The NV10's 2D and old 3D classes are the TNT/TNT2's under new numbers,
   with the same methods: 62h the 2D surfaces (42h), 93h the 3D surfaces
   (53h), 9Fh the blit (5Fh), 94h/95h the DX5 and DX6 triangles (54h/55h),
   88h the DVD subpicture (38h), 8Ah the image from CPU with colour
   conversion (the TNT2's 65h), 89h and 63h the scaled image from memory
   with colour conversion (77h). */
static inline int
nv4_class_alias(const nv4_t *nv4, int cls)
{
    if (nv4->chip != NV4_CHIP_NV10)
        return cls;
    switch (cls) {
        case 0x62: return 0x42;
        case 0x93: return 0x53;
        case 0x9f: return 0x5f;
        case 0x94: return 0x54;
        case 0x95: return 0x55;
        case 0x88: return 0x38;
        case 0x8a: return 0x65;
        case 0x89:
        case 0x63: return 0x77;
        default:   return cls;
    }
}

/* The class bound to the current subchannel, as the TNT code knows it. */
#define NV4_GR_CLASS(nv4) nv4_class_alias((nv4), (int) (NV4_GR((nv4), NV4_PGRAPH_CTX_SWITCH1) & 0xff))

/* The hardware cursor: 32x32 A1R5G5B5 on the TNT; on the NV10, set up
   through PCRTC_CURSOR/CURSOR_CONFIG (60080Ch/600810h), 32-bit A8R8G8B8,
   64x64 with CONFIG bit 16, alpha-blended with bit 28. */
#define NV10_PCRTC_CURSOR        0x60080c /* the image address */
#define NV10_PCRTC_CURSOR_CONFIG 0x600810

/* Is the cursor shown? CR31 bit 0 (the TNT; the GeForce 256's earlier
   drivers, 21.83 and 45.23, too), or on the NV10 CURSOR_CONFIG bit 0: the
   71.84 driver leaves CR31 at 0 and uses that bit alone (02000101h shown,
   02000100h while Windows draws the pointer itself, dragging an icon). */
static inline int
nv4_cursor_shown(const nv4_t *nv4)
{
    return (nv4->svga.crtc[NV4_CR_HCUR_ADDR1] & 0x01)
        || ((nv4->chip == NV4_CHIP_NV10) && (nv4->pcrtc_nv10[(NV10_PCRTC_CURSOR_CONFIG - 0x600800) >> 2] & 0x01));
}

static inline int
nv4_cursor_size(const nv4_t *nv4)
{
    return ((nv4->chip == NV4_CHIP_NV10) && (nv4->pcrtc_nv10[(NV10_PCRTC_CURSOR_CONFIG - 0x600800) >> 2] & (1u << 16))) ? 64 : 32;
}

static inline int
nv4_cursor_bpp(const nv4_t *nv4)
{
    /* Beige: set up through PCRTC, the NV10's cursor is 32-bit A8R8G8B8
       with CURSOR_CONFIG CUR_BPP (bit 12) set, or on a 32 bpp display with
       PRAMDAC_GENERAL_CONTROL bit 12 (ALT_MODE) set; else 16-bit A1R5G5B5.
       Inferred, not documented. Both drivers' resource managers (21.83
       nvcore.vxd, 45.23 nv4_mini.sys) share one cursor routine that sets
       CUR_BPP only on chips past the NV10, so a GeForce 256 always gets
       02000100h/04010100h. 21.83 (Win9x) at 32 bpp sets ALT_MODE and writes
       ARGB images; 45.23 (Win2000) at 32 bpp clears it and writes A1R5G5B5
       ones; at 16 bpp (ALT_MODE = 565) 45.23 writes A1R5G5B5 ones too (the
       Bubble demo, 64x64). */
    uint32_t cfg = nv4->pcrtc_nv10[(NV10_PCRTC_CURSOR_CONFIG - 0x600800) >> 2];

    if ((nv4->chip != NV4_CHIP_NV10) || !cfg)
        return 2;
    if (cfg & (1u << 12))
        return 4;
    return ((nv4->svga.bpp == 32) && (nv4->general_control & NV4_PRAMDAC_GC_ALT_MODE)) ? 4 : 2;
}

static inline uint32_t
nv4_trapped_addr(const nv4_t *nv4, uint32_t mthd, int subc, int chid)
{
    if (nv4->chip == NV4_CHIP_NV10)
        return (mthd & 0x1ffc) | ((uint32_t) subc << 16) | ((uint32_t) chid << 20);
    return mthd | ((uint32_t) subc << 13) | ((uint32_t) chid << 24);
}
extern void     nv4_pfifo_ramht_dump(nv4_t *nv4, uint32_t handle);
extern void     nv4_pfifo_objs_dump(nv4_t *nv4);
extern const nv4_board_t *nv4_board_find(const char *name);
extern double   nv4_crystal_hz(const nv4_t *nv4);

/* subsystems/nv4_pramdac.c */
extern void     nv4_pramdac_reset(nv4_t *nv4);
extern uint32_t nv4_pramdac_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pramdac_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern double   nv4_pll_hz(const nv4_t *nv4, uint32_t coeff);

/* subsystems/nv4_pcrtc.c */
extern void     nv4_pcrtc_reset(nv4_t *nv4);
extern uint32_t nv4_pcrtc_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pcrtc_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern void     nv4_recalctimings(svga_t *svga);
extern void     nv4_hwcursor_draw(svga_t *svga, int displine);
extern void     nv4_vblank_start(svga_t *svga);
extern void     nv4_pcrtc_crtc_start_write(nv4_t *nv4, uint8_t idx);

/* subsystems/nv4_pramin.c */
extern uint8_t  nv4_ramin_read8(nv4_t *nv4, uint32_t off);
extern uint16_t nv4_ramin_read16(nv4_t *nv4, uint32_t off);
extern uint32_t nv4_ramin_read32(nv4_t *nv4, uint32_t off);
extern void     nv4_ramin_write8(nv4_t *nv4, uint32_t off, uint8_t val);
extern void     nv4_ramin_write16(nv4_t *nv4, uint32_t off, uint16_t val);
extern void     nv4_ramin_write32(nv4_t *nv4, uint32_t off, uint32_t val);

/* subsystems/nv4_dma.c: DMA objects */
#define NV4_DMA_OK    0
#define NV4_DMA_FAULT 1 /* bad class, past the limit, or no page */
extern int      nv4_dma_translate(nv4_t *nv4, uint32_t inst, uint32_t offset, int write, uint32_t *addr, int *target);
extern int      nv4_dma_read32(nv4_t *nv4, uint32_t inst, uint32_t offset, uint32_t *val);
extern int      nv4_dma_write32(nv4_t *nv4, uint32_t inst, uint32_t offset, uint32_t val);
extern int      nv4_dma_read(nv4_t *nv4, uint32_t inst, uint32_t offset, uint8_t *buf, uint32_t len);
extern int      nv4_dma_read_page(nv4_t *nv4, uint32_t inst, uint32_t offset, uint8_t *buf, uint32_t len);
extern void     nv4_dma_note(nv4_t *nv4, const char *use, uint32_t inst);
extern int      nv4_dma_write(nv4_t *nv4, uint32_t inst, uint32_t offset, const uint8_t *buf, uint32_t len);
extern uint32_t nv4_dma_class(nv4_t *nv4, uint32_t inst);
extern uint32_t nv4_dma_limit(nv4_t *nv4, uint32_t inst);
extern uint32_t nv4_dma_page_left(nv4_t *nv4, uint32_t inst, uint32_t offset);

/* subsystems/nv4_pfifo.c */
extern void     nv4_pfifo_reset(nv4_t *nv4);
extern uint32_t nv4_pfifo_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pfifo_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern uint32_t nv4_pfifo_pending(nv4_t *nv4);
extern uint32_t nv4_user_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_user_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern void     nv4_pfifo_run(nv4_t *nv4);
extern void     nv4_pfifo_kick(nv4_t *nv4);
extern void     nv4_pfifo_init(nv4_t *nv4);
extern void     nv4_pfifo_close(nv4_t *nv4);
extern int      nv4_pfifo_engine_busy(nv4_t *nv4);

/* subsystems/nv4_pgraph.c: the puller's way in */
extern nv4_mthd_result_t nv4_pgraph_method(nv4_t *nv4, int chid, int subc, uint32_t mthd, uint32_t data);
extern void nv4_gap(nv4_t *nv4, int cls, uint32_t mthd, const char *what);

#define NV4_GR(nv4, addr) ((nv4)->pgraph_regs[((addr) - NV4_PGRAPH_START) >> 2])
extern void     nv4_pgraph_notify_write(nv4_t *nv4, uint32_t index, uint32_t info32);
extern void     nv4_pgraph_blowup(nv4_t *nv4, uint32_t nsource);
extern void     nv4_pgraph_set_grobj(nv4_t *nv4, int word, int shift, int bits, uint32_t val);

/* subsystems/nv4_pgraph_2d.c: the 2D classes */
extern int  nv4_pgraph_2d_method(nv4_t *nv4, nv4_gr_chan_t *ch, int cls, uint32_t mthd, uint32_t data);
extern void nv4_pgraph_2d_reset_chan(nv4_gr_chan_t *ch);

/* subsystems/nv4_pgraph_3d.c: the Direct3D classes */
extern int  nv4_pgraph_3d_method(nv4_t *nv4, int chid, int cls, uint32_t mthd, uint32_t data);
extern void nv4_3d_flush(nv4_t *nv4);
/* Who asks for the 3D pixels (for "dev 3d"): a PGRAPH class 0-255, or */
#define NV4_SYNC_LFB    256
#define NV4_SYNC_VGA    257
#define NV4_SYNC_VBLANK 258
#define NV4_SYNC_CAUSES 259
extern void nv4_3d_sync(nv4_t *nv4, int cause);
extern void nv4_3d_touch(nv4_t *nv4, uint32_t lo, uint32_t hi, int cause);
extern void nv4_3d_access(nv4_t *nv4, uint32_t lo, uint32_t hi, int cause);
extern int  nv4_3d_joins(nv4_t *nv4, uint32_t base, uint32_t pitch, uint32_t lo, uint32_t hi);
extern void nv4_pgraph_2d_flush_run(nv4_t *nv4);
extern int  nv4_3d_fill(nv4_t *nv4, uint32_t base, uint32_t pitch, uint32_t lim, int bpp, int32_t x0, int32_t y0,
                        int32_t x1, int32_t y1, uint32_t val);
/* A ROP fill's words (nv4_3d_fill_rop): A and B for pattern color 0,
   then for color 1, the mono pattern's two words, then the flags: the
   pattern shape (0 8x8, 1 a row of 64, 2 a column of 64) and these */
#define NV4_ROPFILL_SKIP0 0x04 /* pattern color 0 leaves its pixels alone */
#define NV4_ROPFILL_SKIP1 0x08
#define NV4_ROPFILL_PAT   0x10 /* the pattern picks A and B (else color 0's) */
extern int  nv4_3d_fill_rop(nv4_t *nv4, uint32_t base, uint32_t pitch, uint32_t lim, int bpp, int32_t x0, int32_t y0,
                            int32_t x1, int32_t y1, const uint32_t rop[7]);
extern void nv4_3d_vblank(nv4_t *nv4, uint32_t lo, uint32_t hi);
extern void nv4_3d_init(nv4_t *nv4);
extern void nv4_3d_close(nv4_t *nv4);
extern void nv4_3d_reset(nv4_t *nv4);
extern void nv4_3d_stats(nv4_t *nv4);

/* subsystems/nv4_pgraph.c, nv4_pvideo.c, nv4_pme.c */
extern void     nv4_pgraph_reset(nv4_t *nv4);
extern uint32_t nv4_pgraph_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pgraph_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern uint32_t nv4_pgraph_pending(nv4_t *nv4);
extern void     nv4_pvideo_reset(nv4_t *nv4);
extern uint32_t nv4_pvideo_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pvideo_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern uint32_t nv4_pvideo_pending(nv4_t *nv4);
extern void     nv4_pvideo_vblank(nv4_t *nv4);
extern void     nv4_pvideo_draw(svga_t *svga, int displine);
extern void     nv4_pvideo_line(nv4_t *nv4, const nv4_ovl_line_t *l);
extern void     nv4_pvideo_dump(nv4_t *nv4);
extern void     nv4_pme_reset(nv4_t *nv4);
extern uint32_t nv4_pme_read(nv4_t *nv4, uint32_t addr);
extern void     nv4_pme_write(nv4_t *nv4, uint32_t addr, uint32_t val);
extern uint32_t nv4_pme_pending(nv4_t *nv4);

extern void nv4_3d_notify(nv4_t *nv4);
extern int  nv4_3d_copy(nv4_t *nv4, uint32_t src, uint32_t dst, uint32_t spitch, uint32_t dpitch, uint32_t len, uint32_t rows);

#endif /* VIDEO_NV4_H */
