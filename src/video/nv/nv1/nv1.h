/*
 * Beige: NVIDIA NV1 / SGS-Thomson STG2000 -- shared definitions of the
 * device (nv1_core.c) and its engine (nv1_engine.c: PFIFO and PGRAPH).
 */
#ifndef BEIGE_NV1_H
#define BEIGE_NV1_H

#define NV1_ROM_3000 "roms/video/nvidia/nv1/Diamond Edge 3D 3000 (NV1) 1.00.bin"
#define NV1_ROM_2000 "roms/video/nvidia/nv1/Diamond Edge 3D 2000 (STG2000) 1.00.bin"
#define NV1_ROM_SIZE 0x8000

#define NV1_BAR_SIZE 0x2000000

enum {
    NV1_CHIP_NV1 = 0, /* NVIDIA, VRAM */
    NV1_CHIP_STG2000  /* SGS-Thomson, DRAM */
};

/* Engine ranges (envytools nv1-mmio). */
#define NV1_PMC      0x000000
#define NV1_PFIFO    0x002000
#define NV1_PDMA     0x100000
#define NV1_PTIMER   0x101000
#define NV1_PAUDIO   0x300000
#define NV1_CODEC    0x300500 /* AD1848-class codec: index, data, status, PIO at +0/10h/20h/30h */
#define NV1_PGRAPH   0x400000
#define NV1_PFB      0x600000
#define NV1_PRAM     0x602000
#define NV1_PSTRAPS  0x608000
#define NV1_PDAC     0x609000
#define NV1_PEEPROM  0x60a000
#define NV1_PROM     0x610000
#define NV1_PALT     0x618000
#define NV1_PRAMHT   0x640000
#define NV1_PRAMFC   0x648000
#define NV1_PRAMRO   0x650000
#define NV1_PRM      0x6c0000
#define NV1_PRMIO    0x6d0000
#define NV1_PRMFB    0x6e0000
#define NV1_PRAMIN   0x700000
#define NV1_USER     0x800000
#define NV1_FB       0x1000000

/* PFB (nv1ref.h, envytools nv1-pfb). */
#define PFB_BOOT_0          0x000
#define PFB_GREEN_0         0x0c0
#define PFB_CONFIG_0        0x200
#define PFB_START           0x400
#define PFB_HOR_FRONT_PORCH 0x500
#define PFB_HOR_SYNC_WIDTH  0x510
#define PFB_HOR_BACK_PORCH  0x520
#define PFB_HOR_DISP_WIDTH  0x530
#define PFB_VER_FRONT_PORCH 0x540
#define PFB_VER_SYNC_WIDTH  0x550
#define PFB_VER_BACK_PORCH  0x560
#define PFB_VER_DISP_WIDTH  0x570

/* PRM. */
#define PRM_INTR        0x0100
#define PRM_INTR_EN     0x0140
#define PRM_CONFIG_0    0x0200
#define PRM_RM_FLAG     0x1e04 /* "GoNV"/"NoNV" (the BIOS's) */
#define PRM_BANK        0x1e10 /* the VBE bank (the BIOS's; nv1_update_bank()) */
#define PRM_RM_WINDOW   0x1e40 /* real-mode window: the NV address shown at B2000h */
#define PRM_TRACE       0x1f00 /* ALOG_CONFIG */
#define PRM_SIZE        0x8000

/* PDAC indexed registers (STG1732/1764). */
#define DAC_COMPANY_ID   0x00
#define DAC_DEVICE_ID    0x01
#define DAC_REVISION     0x02
#define DAC_CONF_0       0x04
#define DAC_CONF_1       0x05
#define DAC_RGB_PAL_CTRL 0x09
#define DAC_MPLL_M       0x10
#define DAC_VPLL_M       0x18
#define DAC_VPLL_N       0x19
#define DAC_VPLL_O       0x1a
#define DAC_VPLL_P       0x1b
#define DAC_CURSOR_CTRL_A 0x20
#define DAC_CURSOR_X_LO  0x22
#define DAC_CURSOR_X_HI  0x23
#define DAC_CURSOR_Y_LO  0x24
#define DAC_CURSOR_Y_HI  0x25
#define DAC_CURSOR_COLOUR 0x50
#define DAC_CURSOR_PLANE_0 0x100
#define DAC_CURSOR_PLANE_1 0x180
#define DAC_EXT_SIZE     0x600
#define DAC_SATURN_A     0x300 /* data; 301h mode */
#define DAC_SATURN_B     0x302 /* data; 303h mode */

/* Sega Saturn controller ports (nv1_saturn.c) */
enum {
    NV1_SAT_NONE = 0,
    NV1_SAT_PAD,
    NV1_SAT_ANALOG,
    NV1_SAT_STICK,
    NV1_SAT_RACER,
    NV1_SAT_MULTITAP
};

typedef struct nv1_saturn_t {
    int      type;
    int      joy;     /* joystick_state[0][joy] */
    uint8_t  out;     /* TH (40h), TR (20h) as last written */
    uint8_t  resp;    /* TL (10h), D3-D0 */
    int      pos;     /* handshake nibble */
    int      tl;
    uint8_t  in;
    uint16_t buttons; /* active low */
    uint8_t  x, y, z;
    int      tap_type; /* a multi-tap's devices */
    uint8_t  nib[96];  /* the report latched as TH fell */
    int      nlen;
} nv1_saturn_t;

/* The "Draw 3D on the host GPU" lane (nv1_engine.c batches, nv1_gpu.c
   draws them). Records as the kernel (nv1_gpu.comp) reads them, std430,
   every field 4 bytes. */
typedef struct {
    uint32_t opts;       /* PGRAPH_CTX_SWITCH */
    uint32_t cfg0;       /* PFB CONFIG_0 */
    uint32_t canvas_cfg; /* PGRAPH_CANVAS_CFG */
    uint32_t pat_shape;
    uint32_t pat_bitmap[2];
    uint32_t pat_rgb[2];
    uint32_t pat_a[2];
    uint32_t rop;  /* PGRAPH_ROP */
    uint32_t rop8; /* xlat_rop() of it for the object's operation */
    uint32_t debug_a;
    uint32_t chroma;
    uint32_t plane;
    uint32_t clip_cfg;
    uint32_t clip_min[2];
    uint32_t clip_max[2];
    uint32_t vram_size;
} nv1_gpu_state_t;

typedef struct {
    uint32_t state;
    uint32_t r, g, b, a, i, mode; /* the source colour (nv1_color_t) */
    uint32_t beta;                /* PGRAPH_BETA */
} nv1_gpu_prim_t;

typedef struct {
    int32_t y, x0, x1, prim; /* pixels [x0, x1) of row y, absolute */
} nv1_gpu_span_t;

#define NV1_GPU_STATES 256
#define NV1_GPU_PRIMS  32768
#define NV1_GPU_SPANS  131072
#define NV1_GPU_ROWS   4096

struct nv1_gpu_t;
struct nv1_batch_t;

typedef struct nv1_t {
    svga_t svga;

    rom_t         bios;
    mem_mapping_t mmio;
    mem_mapping_t rmwin;
    mem_mapping_t rombar;

    int      chip;
    uint16_t vendor;
    uint32_t vram_size;
    uint8_t  pci_slot;

    uint8_t  command[2];
    uint8_t  status_hi[2];
    uint32_t bar0;
    uint32_t rom_bar;
    uint8_t  irq_line[2];

    /* PMC */
    uint32_t pmc_boot0;
    uint32_t pmc_intr;
    uint32_t pmc_enable;

    /* Register files: everything not handled specially is stored. */
    uint32_t r_pmc[0x4000 / 4];    /* PMC, PBUS, PFIFO */
    uint32_t r_pdma[0x2000 / 4];   /* PDMA, PTIMER */
    uint32_t r_paudio[0x1000 / 4]; /* PAUDIO */
    uint8_t  codec_idx;      /* R0: index, MCE (bit 6), TRD (bit 5) */
    uint8_t  codec_regs[32]; /* indirect registers I0-I31 */
    uint32_t r_pgraph[0x1000 / 4]; /* PGRAPH */
    uint32_t r_pfb[0x10000 / 4];   /* PFB .. PALT */
    uint32_t r_prm[PRM_SIZE / 4];  /* PRM */
    uint32_t r_ramht[0x8000 / 4];
    uint32_t r_ramfc[0x4000 / 4];
    uint32_t r_ramro[0x4000 / 4];

    /* PDAC */
    uint8_t  dac_index_lo;
    uint8_t  dac_index_hi;
    uint8_t  dac_ext[DAC_EXT_SIZE];

    int      native;
    uint32_t frame;
    uint32_t pitch;
    uint64_t time_base;
    uint64_t time_offset;
    pc_timer_t alarm_timer;
    uint8_t  irq_state;

    int pci_log;  /* BEIGE_NV1_PCI_LOG=1: PCI configuration writes */
    int rm_live;  /* the real-mode window is live ("GoNV") */
    int log_left;  /* debug_cmd "dev log N": the next N register writes */
    int vlog_left; /* "dev vlog N": the next N VGA port writes */
    int rlog_left; /* "dev rlog N": the next N register reads */
    int view;      /* "dev view": 0 auto, 1 VGA, 2 native */
    int core;      /* Beige: the data-book VGA core (vid_vga_core.c) runs the display */

    /* The engine (nv1_engine.c). PFIFO's registers, CACHE1's entries among
       them, live in r_pmc; PGRAPH's in r_pgraph. This is what has no
       register of its own. */
    struct {
        uint32_t point;      /* IFC/BITMAP: destination, size, size in */
        uint32_t size_out;
        uint32_t size_in;
        uint32_t color[2];   /* BITMAP colours */
        uint32_t blit_in;    /* BLIT source */
        uint32_t blit_out;
        uint32_t rect_xy;    /* RECT: the pending position */
        uint32_t line_xy;    /* LINE/LIN: the pending first point */
        uint32_t poly_xy;
        int      poly_have;
        uint32_t tri[3];
        int      tri_n;      /* TRIMESH: vertices held (0-3) */
        int32_t  tri32[6];   /* TRIANGLE32/TRIMESH32 */
        uint32_t tri_color;  /* CTRIANGLE/CTRIMESH colour */
        int      pix;        /* IFC/BITMAP: pixels done in the current upload */
        int      upload_done;
        uint32_t subdivide;  /* TEXLIN/TEXQUAD */
        uint32_t vtx[9];
        uint32_t vtx_fract[9];
        uint16_t vtx_beta[10]; /* TEXLINBETA/TEXQUADBETA, 1.15 */
        int      beta_class;
        int      mlog_left;  /* debug_cmd "dev mlog N": the next N methods */
        int      unknown_logs;
        uint32_t itm_point;  /* ITM: rectangle, pitch */
        uint32_t itm_size;
        uint32_t itm_pitch;
    } eng;

    nv1_saturn_t saturn[2];

    void *audio; /* PAUDIO's engine (nv1_audio.c) */

    struct nv1_batch_t *batch; /* the GPU lane's batch (option gpu_raster), or NULL */
} nv1_t;

/* nv1_engine.c */
extern void     nv1_engine_reset(nv1_t *nv1);
extern uint32_t nv1_user_read(nv1_t *nv1, uint32_t addr);
extern void     nv1_user_write(nv1_t *nv1, uint32_t addr, uint32_t val);
extern int      nv1_pfifo_read(nv1_t *nv1, uint32_t addr, uint32_t *val);
extern int      nv1_pfifo_write(nv1_t *nv1, uint32_t addr, uint32_t val);
extern int      nv1_pgraph_read(nv1_t *nv1, uint32_t addr, uint32_t *val);
extern int      nv1_pgraph_write(nv1_t *nv1, uint32_t addr, uint32_t val);
extern void     nv1_pgraph_direct(nv1_t *nv1, uint32_t addr, uint32_t val);
extern void     nv1_engine_dump(nv1_t *nv1);
/* The GPU lane: nv1_batch_init() when the option is on (NULL if Vulkan is
   not there); nv1_batch_flush() draws what is batched; nv1_batch_touch()
   before VRAM bytes [a, a + len) are read or written from outside the
   engine (draws the batch first if it covers them). */
extern void     nv1_batch_init(nv1_t *nv1);
extern void     nv1_batch_close(nv1_t *nv1);
extern void     nv1_batch_flush(nv1_t *nv1);
extern void     nv1_batch_touch_slow(nv1_t *nv1, uint32_t a, uint32_t len);
static inline void
nv1_batch_touch(nv1_t *nv1, uint32_t a, uint32_t len)
{
    if (nv1->batch)
        nv1_batch_touch_slow(nv1, a, len);
}

/* nv1_gpu.c: Vulkan, opened at run time */
extern struct nv1_gpu_t *nv1_gpu_init(uint32_t vram_size);
extern void              nv1_gpu_close(struct nv1_gpu_t *g);
/* Draw a batch: VRAM ranges [lo[i], hi[i]) are read from src, drawn and
   written to dst (src and dst may be the same). 0 (and *why, NV_GPU_FB_*)
   if it could not: dst untouched. */
extern int nv1_gpu_draw(struct nv1_gpu_t *g, const nv1_gpu_state_t *st, int nst, const nv1_gpu_prim_t *pr, int npr,
                        const nv1_gpu_span_t *sp, int nsp, const uint8_t *src, uint8_t *dst, const uint32_t *lo,
                        const uint32_t *hi, int nr, int *why);

/* nv1_saturn.c */
extern void    nv1_saturn_init(nv1_t *nv1);
extern uint8_t nv1_saturn_read(nv1_t *nv1, int port);
extern void    nv1_saturn_write(nv1_t *nv1, int port, uint8_t val);

/* nv1_audio.c */
extern void nv1_audio_init(nv1_t *nv1);
extern void nv1_audio_close(nv1_t *nv1);
extern void nv1_audio_debug(nv1_t *nv1, const char *args);

/* nv1_prm_isa.c */
extern void nv1_prm_isa_init(nv1_t *nv1);
extern void nv1_prm_isa_debug(nv1_t *nv1, const char *args);
extern uint8_t nv1_prm_isa_prmio_read(nv1_t *nv1, uint16_t port);
extern void    nv1_prm_isa_prmio_write(nv1_t *nv1, uint16_t port, uint8_t val);

/* nv1_core.c */
extern void     nv1_raise(nv1_t *nv1, uint32_t intr_reg, uint32_t bits);
extern uint32_t nv1_ramin_to_vram(const nv1_t *nv1, uint32_t addr);
extern uint64_t nv1_ptimer_ns(nv1_t *nv1);

/* BUS_MASTER in the NV function's PCI command: without it the chip generates
   no PCI accesses, so none of its DMA objects can be read or written. */
static inline int
nv1_bus_master(const nv1_t *nv1)
{
    return (nv1->command[1] & 0x04) != 0;
}

#endif
