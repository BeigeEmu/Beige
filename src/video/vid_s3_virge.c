/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          S3 ViRGE emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2018 Miran Grca.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdbool.h>
#include <stdatomic.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/dma.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/plat.h>
#include <beige/plat_unused.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_xga.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_s3_clkgen.h>
#include <beige/vid_s3_lpb.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv_i2c.h>
#include <beige/vid_tv.h>
#include <beige/debug_cmd.h>

#ifdef MIN
    #undef MIN
#endif
#ifdef MAX
    #undef MAX
#endif
#ifdef CLAMP
    #undef CLAMP
#endif

static int dither[4][4] = {
    { 0, 4, 1, 5 },
    { 6, 2, 7, 3 },
    { 1, 5, 0, 4 },
    { 7, 3, 6, 2 }
};

#define ROM_VIRGE_325                 "roms/video/s3virge/86c325.bin"
#define ROM_DIAMOND_STEALTH3D_2000    "roms/video/s3virge/s3virge.bin"
#define ROM_MIROCRYSTAL_3D            "roms/video/s3virge/miro Crystal 3D 1.02.bin"
#define ROM_DIAMOND_STEALTH3D_3000    "roms/video/s3virge/diamondstealth3000.vbi"
#define ROM_STB_VELOCITY_3D           "roms/video/s3virge/stb_velocity3d_110.BIN"
#define ROM_ELSA_WINNER_2000AVI_3D    "roms/video/s3virge/ELSA Winner 2000AVI-3D (S3 ViRGE-VX PCI).bin"
#define ROM_VIRGE_DX                  "roms/video/s3virge/86c375_1.bin"
#define ROM_DIAMOND_STEALTH3D_2000PRO "roms/video/s3virge/virgedxdiamond.vbi"
#define ROM_VIRGE_GX                  "roms/video/s3virge/86c375_4.bin"
#define ROM_VIRGE_GX2                 "roms/video/s3virge/flagpoint.VBI"
#define ROM_DIAMOND_STEALTH3D_4000    "roms/video/s3virge/DS3D4K v1.03 Brightness bug fix.bin"
#define ROM_TRIO3D2X                  "roms/video/s3virge/TRIO3D2X_8mbsdr.VBI"
#define ROM_STB_SYMMETRY_3D           "roms/video/s3virge/stb_symmetry3d_m5_17_14.rom"
#define ROM_VIRGE_MX                  "roms/video/s3virge/s3_virge_mx_3.05.01-26.rom"
#define ROM_SPECTRAH_LD_S500          "roms/video/s3virge/spectrah_ld-s500_a1.3a.bin"

#define RB_SIZE 256
#define RB_MASK (RB_SIZE - 1)

#define S3D_RENDER_THREADS_MAX 4

/* How the lanes may draw a queued triangle (see "Parallel S3D rendering"). */
#define S3D_TRI_BARRIER 0x01 /* Not before every lane has finished the triangles ahead of it. */
#define S3D_TRI_SOLO    0x02 /* Lane 0 draws all of it. */

/* When to wake sleeping render threads: the first one once this many
   triangles are waiting for it (or as soon as the FIFO thread stops queuing
   them), the others for a triangle of at least this many lines or once
   their lane is this many triangles behind. */
#define S3D_WAKE_BATCH   16
#define S3D_WAKE_LINES   64
#define S3D_WAKE_BACKLOG 32

#define FIFO_SIZE 65536
#define FIFO_MASK (FIFO_SIZE - 1)
#define FIFO_ENTRY_SIZE (1 << 31)

#define FIFO_ENTRIES (virge->fifo_write_idx - virge->fifo_read_idx)
#define FIFO_FULL ((virge->fifo_write_idx - virge->fifo_read_idx) >= FIFO_SIZE)
#define FIFO_EMPTY (virge->fifo_read_idx == virge->fifo_write_idx)

#define FIFO_TYPE 0xff000000
#define FIFO_ADDR 0x00ffffff

enum {
    S3_VIRGE_325,
    S3_DIAMOND_STEALTH3D_2000,
    S3_MIROCRYSTAL_3D,
    S3_DIAMOND_STEALTH3D_3000,
    S3_STB_VELOCITY_3D,
    S3_ELSA_WINNER_2000AVI_3D,
    S3_VIRGE_DX,
    S3_DIAMOND_STEALTH3D_2000PRO,
    S3_VIRGE_GX,
    S3_VIRGE_GX2,
    S3_DIAMOND_STEALTH3D_4000,
    S3_TRIO_3D2X,
    S3_STB_SYMMETRY_3D,
    S3_VIRGE_MX,
    S3_SPECTRAH_LD_S500,
    S3_VIRGE_USE_CONFIG_BIOS
};

enum {
    S3_VIRGE,
    S3_VIRGEVX,
    S3_VIRGEDX,
    S3_VIRGEGX2,
    S3_VIRGEMX, /* 86C260: the GX2 core plus a second CRTC (IGA2) for flat panels and TV */
    S3_TRIO3D2X
};

enum {
    FIFO_INVALID     = (0x00 << 24),
    FIFO_WRITE_BYTE  = (0x01 << 24),
    FIFO_WRITE_WORD  = (0x02 << 24),
    FIFO_WRITE_DWORD = (0x03 << 24)
};

#define VIRGE_IS_GX2_CORE(v) (((v)->chip == S3_VIRGEGX2) || ((v)->chip == S3_VIRGEMX))

typedef struct {
    uint32_t addr_type;
    uint32_t val;
} fifo_entry_t;

typedef struct s3d_t {
    uint32_t cmd_set;
    int      clip_l;
    int      clip_r;
    int      clip_t;
    int      clip_b;

    uint32_t dest_base;
    uint32_t dest_str;

    uint32_t z_base;
    uint32_t z_str;

    uint32_t tex_base;
    uint32_t tex_str;
    uint32_t tex_bdr_clr;
    uint32_t color0;
    uint32_t color1;
    int      extended; /* ViRGE/DX and later: their own mode, not the ViRGE's */
    int      log_d;    /* Own mode: the mip level is L0 minus 0: nothing (level = D), 1: log2 D, 2: 2 log2 D, 3: 1.5 log2 D */
    uint32_t l0;
    uint32_t tbv;
    uint32_t tbu;
    int32_t  TdVdX;
    int32_t  TdUdX;
    int32_t  TdVdY;
    int32_t  TdUdY;
    uint32_t tus;
    uint32_t tvs;

    int32_t  TdZdX;
    int32_t  TdZdY;
    uint32_t tzs;

    int32_t  TdWdX;
    int32_t  TdWdY;
    uint32_t tws;

    int32_t  TdDdX;
    int32_t  TdDdY;
    uint32_t tds;

    int16_t  TdGdX;
    int16_t  TdBdX;
    int16_t  TdRdX;
    int16_t  TdAdX;
    int16_t  TdGdY;
    int16_t  TdBdY;
    int16_t  TdRdY;
    int16_t  TdAdY;
    uint32_t tgs;
    uint32_t tbs;
    uint32_t trs;
    uint32_t tas;

    uint32_t TdXdY12;
    uint32_t txend12;
    uint32_t TdXdY01;
    uint32_t txend01;
    uint32_t TdXdY02;
    uint32_t txs;
    uint32_t tys;
    int      ty01;
    int      ty12;
    int      tlr;

    int lxend0; /* 3D line */
    int lxend1;

    uint8_t fog_r;
    uint8_t fog_g;
    uint8_t fog_b;
} s3d_t;

/* One lane of the parallel S3D renderer: the scanlines with the same
   (y & (lanes - 1)). */
typedef struct s3d_lane_t {
    atomic_uint read_idx; /* Next ring buffer entry to draw. */
    atomic_int  claimed;  /* A render thread is drawing this lane. */
    int         pixel_count;
    uint8_t     pad[52];  /* Keeps the lanes on separate cache lines. */
} s3d_lane_t;

/* What the FIFO thread and the render threads share. This lives outside
   virge_t because a reset copies all of virge_t back from reset_state,
   which would wipe out the state of threads that are asleep. */
typedef struct s3d_render_t {
    atomic_uint write_idx;                      /* Next ring buffer entry to fill. */
    atomic_uint done_idx;                       /* write_idx at the last INT_S3D_DONE. */
    atomic_int  barrier_blocked;                /* A thread went to sleep at a barrier. */
    atomic_int  asleep[S3D_RENDER_THREADS_MAX]; /* Thread waits, or is about to wait, for its event. */
    uint8_t     pad[36];
    s3d_lane_t  lane[S3D_RENDER_THREADS_MAX];
} s3d_render_t;

/* The triangles the lanes may be drawing at the same time. Only the FIFO
   thread uses this. */
typedef struct s3d_batch_t {
    int      open; /* Triangles can still join. */
    int      pixel_bytes;
    int      use_z;
    uint32_t dest_base;
    uint32_t dest_str;
    uint32_t z_base;
    uint32_t z_str;
    int      min_x;
    int      max_x;
    int      min_y;
    int      max_y;
    uint64_t dest_start;
    uint64_t dest_end;
    uint64_t z_start;
    uint64_t z_end;
} s3d_batch_t;

struct virge_t;

typedef struct s3d_thread_arg_t {
    struct virge_t *virge;
    int             thread;
} s3d_thread_arg_t;

typedef struct virge_t {
    struct virge_t *reset_state;
    mem_mapping_t linear_mapping;
    mem_mapping_t mmio_mapping;
    mem_mapping_t new_mmio_mapping;

    rom_t bios_rom;

    svga_t svga;

    uint8_t bank;
    uint8_t vse_3c3; /* Video Subsystem Enable, 3C3h bit 0 */

    uint8_t virge_id;
    uint8_t virge_id_high;
    uint8_t virge_id_low;
    uint8_t virge_rev;

    /* ViRGE/MX: the second CRTC (IGA2, flat panel/TV), as far as it reads back. */
    uint8_t crtc_iga2[256];

    uint32_t linear_base;
    uint32_t linear_size;

    uint8_t pci_regs[256];
    uint8_t pci_slot;

    uint8_t type;
    int chip;

    int bilinear_enabled;
    int dithering_enabled;
    int memory_size;

    int tri_count;

    int              render_threads;
    thread_t        *render_thread[S3D_RENDER_THREADS_MAX];
    s3d_thread_arg_t render_thread_arg[S3D_RENDER_THREADS_MAX];
    event_t         *wake_render_thread[S3D_RENDER_THREADS_MAX];
    event_t         *wake_main_thread;
    event_t         *not_full_event;

    uint32_t hwc_fg_col;
    uint32_t hwc_bg_col;
    int      hwc_col_stack_pos;

    struct {
        uint32_t src_base;
        uint32_t dest_base;
        int      clip_l;
        int      clip_r;
        int      clip_t;
        int      clip_b;
        int      dest_str;
        int      src_str;
        uint32_t mono_pat_0;
        uint32_t mono_pat_1;
        uint32_t pat_bg_clr;
        uint32_t pat_fg_clr;
        uint32_t src_bg_clr;
        uint32_t src_fg_clr;
        uint32_t cmd_set;
        int      r_width;
        int      r_height;
        int      rsrc_x;
        int      rsrc_y;
        int      rdest_x;
        int      rdest_y;

        int      lxend0;
        int      lxend1;
        int32_t  ldx;
        uint32_t lxstart;
        uint32_t lystart;
        int      lycnt;
        int      line_dir;

        int     src_x;
        int     src_y;
        int     dest_x;
        int     dest_y;
        int     w;
        int     h;
        uint8_t rop;

        int      data_left_count;
        int      data_skip; /* Bits to leave out of the next doubleword */
        uint32_t data_left;

        uint32_t pattern_8[8 * 8];
        uint32_t pattern_16[8 * 8];
        uint32_t pattern_24[8 * 8];
        uint32_t pattern_32[8 * 8];

        uint32_t prdx;
        uint32_t prxstart;
        uint32_t pldx;
        uint32_t plxstart;
        uint32_t pystart;
        uint32_t pycnt;
        uint32_t dest_l;
        uint32_t dest_r;
    } s3d;

    s3d_t s3d_tri;

    s3d_t         s3d_buffer[RB_SIZE];
    uint8_t       s3d_flags[RB_SIZE]; /* S3D_TRI_* */
    uint8_t       s3d_lanes[RB_SIZE]; /* Bit n set: lane n has lines to draw. */
    s3d_batch_t   s3d_batch;
    int           s3d_wake_pending; /* Triangles queued without waking the first render thread. */
    s3d_render_t *s3d_render;

    struct s3d_gpu_t *gpu; /* Beige: the GPU lane ("Draw 3D on the host GPU"), or NULL */

    struct {
        uint32_t pri_ctrl;
        uint32_t chroma_ctrl;
        uint32_t sec_ctrl;
        uint32_t chroma_upper_bound;
        uint32_t sec_filter;
        uint32_t blend_ctrl;
        uint32_t pri_fb0, pri_fb1;
        uint32_t pri_stride;
        uint32_t buffer_ctrl;
        uint32_t sec_fb0, sec_fb1;
        uint32_t sec_stride;
        uint32_t overlay_ctrl;
        int32_t  k1_vert_scale;
        int32_t  k2_vert_scale;
        int32_t  dda_vert_accumulator;
        int32_t  k1_horiz_scale;
        int32_t  k2_horiz_scale;
        int32_t  dda_horiz_accumulator;
        uint32_t fifo_ctrl;
        uint32_t pri_start;
        uint32_t pri_size;
        uint32_t sec_start;
        uint32_t sec_size;

        int sdif;

        int pri_x;
        int pri_y;
        int pri_w;
        int pri_h;
        int pri_off; /* The primary stream's window is outside the picture */
        int org_x;   /* Stream coordinates of the first displayed pixel */
        int org_y;
        int disp_w; /* Displayed width - 1 */
        int sec_x;
        int sec_y;
        int sec_w;
        int sec_h;
        int evf; /* MM81E8 bit 15: vertical filtering */
    } streams;

    /* Secondary stream line being drawn: source pixels (RGB and stored YUV bytes), the source pixels of the next line
       for vertical filtering, and the source pixel of each output pixel. */
    uint32_t ovl_pix[2056];
    uint32_t ovl_pix2[2056];
    uint32_t ovl_key[2056];
    int16_t  ovl_map[2056];
    int      ovl_line; /* last output line of the window drawn */
    int      ovl_k;    /* output lines since the last source line step */
    int      ovl_sy;   /* source line */

    s3_clkgen_t clkgen;

    fifo_entry_t fifo[FIFO_SIZE];
    /* The FIFO thread writes fifo_read_idx and the emulation thread writes
       fifo_write_idx once per entry. On arm64 hosts the two are kept 128
       bytes apart, so they do not share a cache line of up to 128 bytes
       (the size on Apple silicon). Other hosts keep them adjacent: the
       padding made the queue slower on x86-64. */
#if defined(__aarch64__) || defined(_M_ARM64)
    ATOMIC_INT   fifo_read_idx;
    uint8_t      fifo_read_idx_pad[124];
    ATOMIC_INT   fifo_write_idx;
    uint8_t      fifo_write_idx_pad[124];
#else
    ATOMIC_INT   fifo_read_idx, fifo_write_idx;
#endif
    ATOMIC_INT   fifo_thread_run, render_thread_run;

    thread_t *fifo_thread;
    event_t  *wake_fifo_thread;
    event_t  *fifo_not_full_event;

    ATOMIC_INT   virge_busy;
    ATOMIC_INT   engine_reset;   /* Set by the CPU thread, cleared by the FIFO thread when it is done */
    ATOMIC_INT   host_data_wait; /* The running BitBLT still needs image data from the CPU */
    ATOMIC_UINT  irq_pending;

    uint32_t mem_port[4]; /* MM8200, MM8204, MM8208 and MM820C */

    uint8_t subsys_stat;
    uint8_t subsys_cntl;

    struct virge_lpb_t *lpb; /* Beige: the Local Peripheral Bus (kept out of the reset copy) */

    int local;

    uint8_t serialport;

    uint8_t irq_state;
    uint8_t advfunc_cntl;

    void *i2c, *ddc;

    int onboard;
    int fifo_slots_num;

    uint32_t vram_mask;

    uint8_t reg6b;
    uint8_t lfb_bios;
    uint8_t int_line;
    uint8_t cmd_dma;

    uint32_t cmd_dma_base;
    uint32_t cmd_dma_buf_size;
    uint32_t cmd_dma_buf_size_mask;
    uint32_t cmd_base_addr;
    uint32_t cmd_dma_write_ptr_reg;
    uint32_t cmd_dma_write_ptr_update;
    uint32_t cmd_dma_read_ptr_reg;
    uint32_t dma_val;
    uint32_t dma_dbl_words;
    uint32_t dma_mmio_addr;
    uint32_t dma_data_type;

    bool color_key_enabled;

    int pci;
    int is_agp;

    pc_timer_t irq_timer;

    /* Beige: on the new VGA core (vid_vga_core.c). */
    int    core;
    int    core_vint; /* the core's vertical retrace interrupt is out */
    /* The display's pixels (s3_virge_core_format()). */
    struct {
        int    bpp;  /* 8, 15, 16, 24 or 32 */
        int    hmul; /* the core's ext: dots a character clock / 8 */
        int    pix8;
        int    skip; /* dots a pixel lasts (byte-a-dot paths) */
        double mul;  /* the dot rate over the DCLK */
    } fmt;
    /* The pointer's registers as the frame in progress took them. */
    struct {
        int      frame;
        int      ena;
        int      x, y, xoff, yoff, x11;
        uint32_t addr;
        uint32_t fg, bg;
    } shown;
} virge_t;

/* Something but the CPU's writes and the VGA's registers changed the picture. */
static inline void
s3_virge_fullchange(virge_t *virge)
{
    if (virge->core)
        vgacore_invalidate(&virge->svga);
    else
        virge->svga.fullchange = virge->svga.monitor->mon_changeframecount;
}

/* The drawing engines (and the LPB) wrote vram[] at a behind the display's back. */
static inline void
s3_virge_mark(virge_t *virge, uint32_t a)
{
    a &= virge->vram_mask;
    if (virge->core)
        vgacore_mark(&virge->svga, a);
    else
        virge->svga.changedvram[a >> 12] = virge->svga.monitor->mon_changeframecount;
}

/* ... n bytes of it: one mark a KB, the core's buckets being 1 KB or more. */
static void
s3_virge_mark_range(virge_t *virge, uint32_t a, uint32_t n)
{
    if (!n)
        return;
    if (!virge->core) {
        for (uint32_t page = (a & virge->vram_mask) >> 12; page <= (((a + n - 1) & virge->vram_mask) >> 12); page++)
            virge->svga.changedvram[page] = virge->svga.monitor->mon_changeframecount;
        return;
    }
    s3_virge_mark(virge, a);
    for (uint32_t o = 0x400 - (a & 0x3ff); o < n; o += 0x400)
        s3_virge_mark(virge, a + o);
    s3_virge_mark(virge, a + n - 1);
}

static __inline void
wake_fifo_thread(virge_t *virge)
{
    /* Wake up FIFO thread if moving from idle */
    thread_set_event(virge->wake_fifo_thread);
}

/* The ring buffer is full when the slowest lane is a whole ring behind. */
static __inline int
s3d_ring_full(virge_t *virge)
{
    s3d_render_t  *render    = virge->s3d_render;
    const uint32_t write_idx = atomic_load(&render->write_idx);

    for (int lane = 0; lane < virge->render_threads; lane++)
        if ((write_idx - atomic_load(&render->lane[lane].read_idx)) >= RB_SIZE)
            return 1;

    return 0;
}

static int  s3d_gpu_busy(virge_t *virge);
static void s3d_gpu_flush(virge_t *virge);
static void s3d_gpu_drop(virge_t *virge);
static int  s3d_gpu_idle(virge_t *virge, int timed_out);
static int  s3d_gpu_pending(virge_t *virge);

/* Busy until every lane has drawn everything that was queued (and the GPU
   lane its batch: asking makes the FIFO thread shade it). */
static __inline int
s3d_engine_busy(virge_t *virge)
{
    s3d_render_t  *render    = virge->s3d_render;
    const uint32_t write_idx = atomic_load(&render->write_idx);

    if (virge->gpu && s3d_gpu_busy(virge))
        return 1;

    for (int lane = 0; lane < virge->render_threads; lane++)
        if (atomic_load(&render->lane[lane].read_idx) != write_idx)
            return 1;

    /* The lanes were looked at one after another, so this only was a moment
       of rest if nothing got queued meanwhile. */
    return atomic_load(&render->write_idx) != write_idx;
}

/* MM8504 bit 13. A BitBLT that waits for image data is not finished, as on the Trio64V+ (9AE8h bit 9).
   Only for the status: CPU accesses to video memory must not wait for such a command. */
static __inline int
s3_virge_status_busy(virge_t *virge)
{
    return virge->virge_busy || !FIFO_EMPTY || virge->host_data_wait || s3d_engine_busy(virge);
}

/* Beige: the Local Peripheral Bus (ViRGE data book DB019-B, section 11 and
   B.9, MMFF00-MMFF5C). Its video input is the card's video input source, as
   a Philips digitizer on the LPB would send it: Video 8 In (MMFF00 3:1 = 010,
   Y0 U01 Y1 V01 a byte per LCLK) or Video 16 (001, a pixel per LCLK), a
   field per VSYNC. Each field: the vertical offset (MMFF28 24:16) and
   horizontal offset (11:0, in LCLKs) clip, the line mask (MMFF30) and byte
   mask (MMFF2C) decimate -- a 1 discards, as on the GX2 (the
   ViRGE book inverts the line mask's sense, which its power-on default of
   0 contradicts) --, the window (MMFF24) bounds it, and the data go to the
   LPB input buffer (MMFF0C/MMFF10 by MM81CC bit 4) at the line stride
   (MMFF34; contiguous when 0), byte-swapped in pairs unless CBS (MMFF00
   bit 6). Skip Frames (bit 5) writes every other one. At its end: End of
   Frame and End of Line status (MMFF08, interrupt through MM8504 bit 7
   and CR32 bit 4), MM81CC bit 5 (load) and bit 6 (toggle) move the input
   buffer, and the secondary stream follows it when MM81CC 2:1 = 1x.
   Pass-through mode (100) sends the CPU's dwords (MMFF40-MMFF5C) through
   the same masks to the buffer, CPU HSYNC/VSYNC/load-base (bits 12/11/13)
   driving it. There is no Scenic/MX2: its register accesses do nothing and
   the output FIFO is always empty.
   S3's TV tuner board (S3 Live; from 86Box) plugs on it with the option
   tv_board: an SAA7110A at 9Eh, an Alps TSBH1 tuner at C2h, the channel list
   of vid_tvchan.c and an audio-out (vid_tvmod.c). */
typedef struct virge_lpb_t {
    struct {
        uint32_t mode;   /* FF00 */
        uint32_t intr;   /* FF08 */
        uint32_t fb[2];  /* FF0C, FF10 */
        uint32_t direct_addr; /* FF14 */
        uint32_t direct_data; /* FF18 */
        uint32_t gpio;   /* FF1C */
        uint32_t window; /* FF24 */
        uint32_t offsets; /* FF28 */
        uint32_t hmask;  /* FF2C */
        uint32_t vmask;  /* FF30 */
        uint32_t stride; /* FF34 */

        int      pending_sel; /* MM81CC bit 5: bit 4 at the end of the next frame */
        int      frames;      /* Skip Frames count */
        uint32_t line_start;  /* pass-through write pointer */
        uint32_t addr;
        int      line;
        int      dword;
        int      bytes;       /* bytes written this line, for the swap */
        uint8_t  swap_hold;
    } r;

    vinput_t  *vin;
    void      *decoder; /* an SAA711x on the serial port (option vin_decoder), NULL for none */
    pc_timer_t timer;

    tv_module_t  *tv;       /* the S3 Live board's TV part, NULL without the board */
    vinput_src_t *vin_test; /* what vin_source puts on its composite socket */
} virge_lpb_t;

#define LPB_ENABLE      (1 << 0)
#define LPB_MODE(v)     (((v)->lpb->r.mode >> 1) & 7)
#define LPB_MODE_SCENIC 0
#define LPB_MODE_V16    1
#define LPB_MODE_V8     2
#define LPB_MODE_PASS   4
#define LPB_RESET       (1 << 4)
#define LPB_SKIP_FRAMES (1 << 5)
#define LPB_NO_SWAP     (1 << 6)
#define LPB_CPU_VSYNC   (1 << 11)
#define LPB_CPU_HSYNC   (1 << 12)
#define LPB_LOAD_BASE   (1 << 13)

#define LPB_INT_FIFO_EMPTY (1 << 0)
#define LPB_INT_LINE       (1 << 1)
#define LPB_INT_FRAME      (1 << 2)

static uint32_t s3_virge_sec_addr(const virge_t *virge);

/* Up to the ViRGE/DX, CR67 bits 3-2 = 11b selects full Streams Processor operation (DB019/DB025). On the GX2, bit 2 (SM)
   alone enables it and bit 3 (PSRC) only selects MM81C0/MM81C4/MM81CC for the primary stream start. */
static int
s3_virge_streams_on(const virge_t *virge)
{
    if (virge->chip >= S3_VIRGEGX2)
        return !!(virge->svga.crtc[0x67] & 0x04);

    return (virge->svga.crtc[0x67] & 0x0c) == 0x0c;
}

static video_timings_t timing_diamond_stealth3d_2000_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 28, .read_w = 28, .read_l = 45 };
static video_timings_t timing_diamond_stealth3d_3000_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 26, .read_w = 26, .read_l = 42 };
static video_timings_t timing_virge_dx_pci               = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 28, .read_w = 28, .read_l = 45 };
static video_timings_t timing_virge_agp                  = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 28, .read_w = 28, .read_l = 45 };

static void queue_triangle(virge_t *virge);
static void s3d_wake_pending_flush(virge_t *virge);
static void s3d_finish(virge_t *virge);

static void s3_virge_recalctimings(svga_t *svga);
static void s3_virge_updatemapping(virge_t *virge);

static void s3_virge_bitblt(virge_t *virge, int count, uint32_t cpu_dat);

static void s3_virge_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t s3_virge_in(uint16_t addr, void *priv);

static uint8_t  s3_virge_mmio_read(uint32_t addr, void *priv);
static uint16_t s3_virge_mmio_read_w(uint32_t addr, void *priv);
static uint32_t s3_virge_mmio_read_l(uint32_t addr, void *priv);
static void     s3_virge_mmio_write(uint32_t addr, uint8_t val, void *priv);
static void     s3_virge_mmio_write_w(uint32_t addr, uint16_t val, void *priv);
static void     s3_virge_mmio_write_l(uint32_t addr, uint32_t val, void *priv);

static void s3_virge_queue(virge_t *virge, uint32_t addr, uint32_t val, uint32_t type);
static void s3_virge_engine_reset(virge_t *virge);

enum {
    CMD_SET_AE = 1,
    CMD_SET_HC = (1 << 1),

    CMD_SET_FORMAT_MASK = (7 << 2),
    CMD_SET_FORMAT_8    = (0 << 2),
    CMD_SET_FORMAT_16   = (1 << 2),
    CMD_SET_FORMAT_24   = (2 << 2),

    CMD_SET_DE  = (1 << 5),
    CMD_SET_MS  = (1 << 6),
    CMD_SET_IDS = (1 << 7),
    CMD_SET_MP  = (1 << 8),
    CMD_SET_TP  = (1 << 9),

    CMD_SET_ITA_MASK  = (3 << 10),
    CMD_SET_ITA_BYTE  = (0 << 10),
    CMD_SET_ITA_WORD  = (1 << 10),
    CMD_SET_ITA_DWORD = (2 << 10),

    CMD_SET_FDO_MASK = (3 << 12),

    CMD_SET_ZUP = (1 << 23),

    CMD_SET_ZB_MODE     = (3 << 24),
    CMD_SET_ZB_MUX_Z    = (1 << 24), /* MUX buffering, Z-buffer pass */
    CMD_SET_ZB_MUX_DRAW = (2 << 24), /* MUX buffering, draw buffer pass */
    CMD_SET_ZB_NONE     = (3 << 24),

    CMD_SET_XP = (1 << 25),
    CMD_SET_YP = (1 << 26),

    CMD_SET_COMMAND_MASK = (15 << 27)
};

#define CMD_SET_FE         (1 << 17)
#define CMD_SET_ABC_SRC    (1 << 18)
#define CMD_SET_ABC_ENABLE (1 << 19)
#define CMD_SET_TWE        (1 << 26)

enum {
    CMD_SET_COMMAND_BITBLT   = (0 << 27),
    CMD_SET_COMMAND_RECTFILL = (2 << 27),
    CMD_SET_COMMAND_LINE     = (3 << 27),
    CMD_SET_COMMAND_POLY     = (5 << 27),
    CMD_SET_COMMAND_NOP      = (15 << 27)
};

#define INT_VSY         (1 << 0)
#define INT_S3D_DONE    (1 << 1)
#define INT_FIFO_OVF    (1 << 2)
#define INT_FIFO_EMP    (1 << 3)
#define INT_HOST_DONE   (1 << 4)
#define INT_CMD_DONE    (1 << 5)
#define INT_3DF_EMP     (1 << 6)
#define INT_MASK        0xff

#define SERIAL_PORT_SCW (1 << 0)
#define SERIAL_PORT_SDW (1 << 1)
#define SERIAL_PORT_SCR (1 << 2)
#define SERIAL_PORT_SDR (1 << 3)

static void
s3_virge_update_irqs(virge_t *virge)
{
    /* Beige: MM8504 bit 7 is the LPB's (MMFF08 status under its masks) */
    if (virge->lpb && (virge->lpb->r.intr & (virge->lpb->r.intr >> 16) & 0x0f))
        virge->subsys_stat |= 0x80;
    else
        virge->subsys_stat &= ~0x80;

    if ((virge->svga.crtc[0x32] & 0x10) &&
        ((virge->subsys_stat & virge->subsys_cntl & 0x7f) || (virge->subsys_stat & 0x80) ||
         (virge->core ? virge->core_vint : svga_vert_int_active(&virge->svga))))
        pci_set_irq(virge->pci_slot, PCI_INTA, &virge->irq_state);
    else
        pci_clear_irq(virge->pci_slot, PCI_INTA, &virge->irq_state);
}

static void
s3_virge_vert_int_update(svga_t *svga)
{
    s3_virge_update_irqs((virge_t *) svga->priv);
}

static void
s3_virge_update_irq_timer(void *priv)
{
    virge_t *virge = (virge_t *) priv;

    if (virge->irq_pending) {
        virge->irq_pending--;
        s3_virge_update_irqs(virge);
    }

    timer_on_auto(&virge->irq_timer, 100.);
}


static void
s3_virge_serialport_ddc_write(virge_t *virge, uint8_t *reg, uint8_t val)
{
    /* Bit 4 = 0 leaves both lines alone, and they go high. */
    if (val & 0x10)
        i2c_gpio_set(virge->i2c, !!(val & SERIAL_PORT_SCW), !!(val & SERIAL_PORT_SDW));
    else if (*reg & 0x10)
        i2c_gpio_set(virge->i2c, 1, 1);
    *reg = val & ~(SERIAL_PORT_SCR | SERIAL_PORT_SDR);
}

static uint8_t
s3_virge_serialport_ddc_read(virge_t *virge, uint8_t reg)
{
    uint8_t temp;

    /* Bits 2 and 3 are the state of the pins, whether bit 4 lets this register drive them or not. */
    temp = reg;
    if (i2c_gpio_get_scl(virge->i2c) && (!(reg & 0x10) || (reg & SERIAL_PORT_SCW)))
        temp |= SERIAL_PORT_SCR;
    if (i2c_gpio_get_sda(virge->i2c) && (!(reg & 0x10) || (reg & SERIAL_PORT_SDW)))
        temp |= SERIAL_PORT_SDR;
    return temp;
}

/* ViRGE/MX CRTC registers that Controller 1 and Controller 2 each have (some only in
   part; whole registers here): CR0-CR9, CRC, CRD, CR10-CR13 (CR12 per SR26's read
   select), CR15-CR17, CR33, CR35, CR3B, CR3C, CR42,
   CR51, CR5D, CR5E, CR63, CR65, CR67, CR69, CR71, CR90, CR91. */
static int
s3_virge_mx_paired(uint8_t reg)
{
    switch (reg) {
        case 0x00 ... 0x09:
        case 0x0c:
        case 0x0d:
        case 0x10 ... 0x13:
        case 0x15 ... 0x17:
        case 0x33:
        case 0x35:
        case 0x3b:
        case 0x3c:
        case 0x42:
        case 0x51:
        case 0x5d:
        case 0x5e:
        case 0x63:
        case 0x65:
        case 0x67:
        case 0x69:
        case 0x71:
        case 0x90:
        case 0x91:
            return 1;
        default:
            return 0;
    }
}

/* 3C3h bit 0 (VGA ENB) is a read/write VGA enable on the ViRGE and ViRGE/VX (DB019 and DB025 p. 16-4). On the
   ViRGE/DX and GX it is ORed with MM8510 bit 0, and on the ViRGE/GX2 it is a write-only enable of the whole chip.
   Neither is emulated, so the later chips are left always enabled. */
static bool
s3_virge_has_vse_3c3(const virge_t *virge)
{
    return (virge->chip == S3_VIRGE) || (virge->chip == S3_VIRGEVX);
}

static bool
s3_virge_vga_enabled(const virge_t *virge)
{
    return !s3_virge_has_vse_3c3(virge) || virge->vse_3c3;
}

/* CR33 bits 1, 4 and 6 and CR35 bits 5-4 write-protect standard VGA registers (DB019 pp. 18-4 and 18-6, and the same
   registers on the later ones). The Trio3D/2X is not known to have them and is left without the locks. */
static bool
s3_virge_has_locks(const virge_t *virge)
{
    return virge->chip != S3_TRIO3D2X;
}

/* The bits of a CRTC register that CR35 bit 5 (LOCK HTMG) and bit 4 (LOCK VTMG) lock. */
static uint8_t
s3_virge_crtc_lock(const virge_t *virge, uint8_t reg)
{
    const uint8_t cr35 = virge->svga.crtc[0x35];

    if (!s3_virge_has_locks(virge))
        return 0x00;

    if (cr35 & 0x20) {
        /* CR1 has a lock of its own on the ViRGE/GX2 (CR35 bit 6), which is not emulated. */
        if ((reg <= 0x05) && ((reg != 0x01) || (virge->chip < S3_VIRGEGX2)))
            return 0xff;
        if (reg == 0x17)
            return 0x04;
    }
    if (cr35 & 0x10) {
        switch (reg) {
            case 0x06:
            case 0x10:
            case 0x15:
            case 0x16:
                return 0xff;
            case 0x07:
                return 0xad; /* Bits 7, 5, 3, 2 and 0 */
            case 0x09:
                return 0x20;
            case 0x11:
                return 0x0f;
            default:
                break;
        }
    }

    return 0x00;
}

/* Display start address bits 16 and up. A non-zero CR69 overrides the older CR31 bits 5-4 and CR51 bits 1-0 fields,
   and writing those does not change it. */
static uint32_t
s3_virge_ma_ext(const virge_t *virge)
{
    const svga_t *svga = &virge->svga;

    if (svga->crtc[0x69] & 0x1f)
        return svga->crtc[0x69] & 0x1f;

    return ((svga->crtc[0x31] & 0x30) >> 4) | ((svga->crtc[0x51] & 0x03) << 2);
}

/* A non-zero CR6A selects the CPU bank and overrides the older CR35 bits 3-0 and
   CR51 bits 3-2 fields. With CR6A at zero, the older fields are in effect.
   CR31 bit 0 (CPUA BASE) at zero disables them all. The Trio3D/2X is not known to
   have that enable, and is left without it. */
static void
s3_virge_update_bank(virge_t *virge, int chain4)
{
    svga_t *svga = &virge->svga;

    virge->bank = 0;
    if ((svga->crtc[0x31] & 0x01) || (virge->chip == S3_TRIO3D2X)) {
        virge->bank = svga->crtc[0x6a] & 0x7f;
        if (!virge->bank)
            virge->bank = (svga->crtc[0x35] & 0x0f) | ((svga->crtc[0x51] & 0x0c) << 2);
    }

    if (chain4)
        svga->write_bank = svga->read_bank = virge->bank << 16;
    else
        svga->write_bank = svga->read_bank = virge->bank << 14;
}

/* The PLLs multiply the board's crystal: 14.318 MHz, but 27 MHz on the Spectrah LD-S500. Its BIOS sets 25.18 and
   28.35 MHz in SR22-SR25, 65.05 MHz for a 1024 x 768 panel at 60 Hz and 85.2 MHz for the memory, all from 27 MHz. */
static double
s3_virge_pll(const virge_t *virge, int n, int r, int m)
{
    const double crystal = (virge->type == S3_SPECTRAH_LD_S500) ? 27000000.0 : 14318184.0;

    return (((double) m + 2) / (((double) n + 2) * (double) (1 << r))) * crystal;
}

/* The clock that SR12 and SR13 give. */
static double
s3_virge_dclk_pll(const virge_t *virge)
{
    const uint8_t *seqregs = virge->svga.seqregs;
    int            r;

    if (virge->chip >= S3_VIRGEGX2)
        r = ((seqregs[0x12] >> 6) & 0x03) | ((seqregs[0x29] & 0x01) << 2);
    else if ((virge->chip == S3_VIRGEVX) || (virge->chip == S3_VIRGEDX))
        r = (seqregs[0x12] >> 5) & 0x07;
    else
        r = (seqregs[0x12] >> 5) & 0x03;

    return s3_virge_pll(virge, seqregs[0x12] & 0x1f, r, seqregs[0x13] & 0x7f);
}

/* The VX, the GX2 and the MX take the 25.175 and 28.322 MHz clocks from SR22-SR25 (not emulated: the clocks are
   fixed here), so 3C2h leaves SR12 and SR13 alone. */
static int
s3_virge_has_vga_clock_regs(const virge_t *virge)
{
    return (virge->chip == S3_VIRGEVX) || VIRGE_IS_GX2_CORE(virge);
}

/* SR10-SR15, SR29 or 3C2h was written: load the PLLs if that asks for it. How the Trio3D/2X loads its
   PLLs is not known: its clock follows SR12 and SR13 directly. */
static void
s3_virge_load_clocks(virge_t *virge, uint8_t miscout)
{
    const uint8_t *seqregs = virge->svga.seqregs;
    int            clk_sel = (miscout >> 2) & 3;

    /* ViRGE/MX: SR1B bit 7 takes SR12 and SR13 whatever 3C2h selects (the BIOS sets it for a flat panel). */
    if ((virge->chip == S3_VIRGEMX) && (seqregs[0x1b] & 0x80))
        clk_sel = 3;

    if (virge->chip == S3_TRIO3D2X)
        return;

    s3_clkgen_load(&virge->clkgen, seqregs, (clk_sel == 2) ? 0 : clk_sel, s3_virge_dclk_pll(virge),
                   s3_virge_pll(virge, seqregs[0x10] & 0x1f, (seqregs[0x10] >> 5) & 0x03, seqregs[0x11] & 0x7f),
                   s3_virge_has_vga_clock_regs(virge));
}

/* Decode the I/O ports as PCI COMMAND bit 0 and 3C3h select. With the VGA disabled, 3C3h stays decoded so that it
   can be enabled again. The serial port is not a VGA port and has only its own enable. */
static void
s3_virge_update_io(virge_t *virge)
{
    const svga_t *svga = &virge->svga;

    io_removehandler(0x03a0, 0x0040, s3_virge_in, NULL, NULL, s3_virge_out, NULL, NULL, virge);
    io_removehandler(0x00e2, 0x0002, s3_virge_in, NULL, NULL, s3_virge_out, NULL, NULL, virge);
    io_removehandler(0x00e8, 0x0002, s3_virge_in, NULL, NULL, s3_virge_out, NULL, NULL, virge);

    if (!(virge->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
        return;

    if (s3_virge_vga_enabled(virge)) {
        if (virge->core || !(svga->miscout & 0x01)) /* the core decodes 3Bxh itself */
            io_sethandler(0x03a0, 0x0020, s3_virge_in, NULL, NULL, s3_virge_out, NULL, NULL, virge);
        io_sethandler(0x03c0, 0x0020, s3_virge_in, NULL, NULL, s3_virge_out, NULL, NULL, virge);
    } else
        io_sethandler(0x03c3, 0x0001, s3_virge_in, NULL, NULL, s3_virge_out, NULL, NULL, virge);

    if (!(svga->crtc[0x6f] & 0x04))
        io_sethandler((svga->crtc[0x6f] & 0x02) ? 0x00e2 : 0x00e8, 0x0002, s3_virge_in, NULL, NULL, s3_virge_out, NULL, NULL, virge);
}

static void
s3_virge_out(uint16_t addr, uint8_t val, void *priv)
{
    virge_t *virge = (virge_t *) priv;
    svga_t  *svga  = &virge->svga;
    uint8_t  old;
    uint8_t  lock;
    uint32_t cursoraddr;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c4:
            if (virge->core) {
                /* The S3's own registers past SR04: the index takes all of its bits. */
                svga->seqaddr = val;
                return;
            }
            break;

        case 0x3c2:
            if (virge->core)
                vgacore_catch_up(svga);
            if ((virge->chip != S3_TRIO3D2X) && !s3_virge_has_vga_clock_regs(virge))
                s3_clkgen_fixed_values(svga->seqregs, (val >> 2) & 3);
            s3_virge_load_clocks(virge, val);
            if (virge->core) {
                /* The core maps the window anew for miscellaneous output bit 1, from GR06 alone as well. */
                old = svga->miscout;
                vgacore_out(addr, val, svga);
                if ((old ^ val) & 0x02)
                    s3_virge_updatemapping(virge);
                return;
            }
            break;

        case 0x3c0:
        case 0x3c1:
            /* CR33 bit 6 (LOCK PLTW) locks the palette, AR00-AR0F. A locked write still toggles the flip-flop. */
            if (s3_virge_has_locks(virge) && (svga->crtc[0x33] & 0x40) && svga->attrff && ((svga->attraddr & 0x1f) < 0x10)) {
                svga->attrff ^= 1;
                return;
            }
            break;

        case 0x3c3:
            if (s3_virge_has_vse_3c3(virge) && (virge->vse_3c3 != (val & 0x01))) {
                virge->vse_3c3 = val & 0x01;
                s3_virge_update_io(virge);
                s3_virge_updatemapping(virge);
            }
            break;

        case 0x3c5:
            /* SR09 up take writes only with SR08 = x6h (ViRGE data book, section 17). What a
               locked read returns is not known: here it returns the register. Nor is it known of the
               Trio3D/2X, which is left without the lock. */
            if ((svga->seqaddr >= 0x09) && ((svga->seqregs[0x08] & 0x0f) != 0x06) && (virge->chip != S3_TRIO3D2X))
                return;
            if (virge->core && (svga->seqaddr > 4))
                vgacore_catch_up(svga);
            if (svga->seqaddr >= 0x10) {
                s3_clkgen_count(&virge->clkgen, svga->seqregs);
                svga->seqregs[svga->seqaddr] = val;
                if ((svga->seqaddr <= 0x15) || (svga->seqaddr == 0x29) ||
                    ((svga->seqaddr == 0x1b) && (virge->chip == S3_VIRGEMX)))
                    s3_virge_load_clocks(virge, svga->miscout);
                /* The Trio3D/2X: SR1B bit 4 is the DAC's 8-bit mode (the old code takes it in
                   s3_virge_recalctimings()). */
                if (virge->core && (virge->chip == S3_TRIO3D2X) && (svga->seqaddr == 0x1b))
                    vgacore_set_ramdac_type(svga, (val & 0x10) ? RAMDAC_8BIT : RAMDAC_6BIT);
                svga_recalctimings(svga);
                return;
            }
            if (svga->seqaddr == 4) { /*Chain-4 - update banking*/
                s3_virge_update_bank(virge, val & 8);
            } else if (svga->seqaddr == 0x08) {
                svga->seqregs[svga->seqaddr] = val & 0x0f;
                return;
            } else if ((svga->seqaddr == 0x0d) && (svga->seqregs[0x08] == 0x06)) {
                svga->seqregs[svga->seqaddr] = val;
                svga->dpms                   = (svga->seqregs[0x0d] & 0x50) || (svga->crtc[0x56] & 0x06);
                svga_recalctimings(svga);
                return;
            }
            break;

        case 0x3c6 ... 0x3c9:
            /* CR33 bit 4 (LOCK DACW) locks the RAMDAC. */
            if (s3_virge_has_locks(virge) && (svga->crtc[0x33] & 0x10))
                return;
            break;

        case 0x3cf:
            /* svga_out() and vgacore_out() map the VGA window from GR06 alone. Let CR31, CR53, CR58 and 3C3h have their say. */
            if ((svga->gdcaddr & 0x0f) == 0x06) {
                old = svga->gdcreg[6];
                if (virge->core)
                    vgacore_out(addr, val, svga);
                else
                    svga_out(addr, val, svga);
                if ((old ^ val) & 0x0c)
                    s3_virge_updatemapping(virge);
                return;
            }
            break;

        case 0x3d4:
            svga->crtcreg = val;
            return;
        case 0x3d5:
            /* ViRGE/MX: the paired registers (s3_virge_mx_paired) exist once per CRT
               controller; SR26 bit 3 disables writes to Controller 1's, bit 2 enables
               writes to Controller 2's (40h C1, 44h both, 4Eh/4Fh C2 only). Only
               Controller 1 is displayed (the CRT DAC source with no panel), Controller 2's
               set is kept for reading back. */
            if ((virge->chip == S3_VIRGEMX) && s3_virge_mx_paired(svga->crtcreg)) {
                if ((svga->crtcreg >= 0x40) && ((svga->crtc[0x39] & 0xe0) != 0xa0))
                    return;
                if (svga->seqregs[0x26] & 0x04)
                    virge->crtc_iga2[svga->crtcreg] = val;
                if (svga->seqregs[0x26] & 0x08)
                    return;
            }
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80)) {
                /* CR33 bit 1 (DIS VDE) releases bits 1 and 6. */
                const uint8_t writable = (s3_virge_has_locks(virge) && (svga->crtc[0x33] & 0x02)) ? 0x52 : 0x10;

                val = (svga->crtc[7] & ~writable) | (val & writable);
            }
            if ((svga->crtcreg >= 0x20) && (svga->crtcreg < 0x40) &&
                (svga->crtcreg != 0x36) && (svga->crtcreg != 0x38) &&
                (svga->crtcreg != 0x39) && ((svga->crtc[0x38] & 0xcc) != 0x48))
                return;
            if ((svga->crtcreg >= 0x40) && ((svga->crtc[0x39] & 0xe0) != 0xa0))
                return;
            if ((svga->crtcreg == 0x36) && (svga->crtc[0x39] != 0xa5))
                return;
            /* The same lock is on the other strapping registers. The Trio3D/2X is not known to have it. */
            if (((svga->crtcreg == 0x37) || (svga->crtcreg == 0x68) || (svga->crtcreg == 0x6f)) && (svga->crtc[0x39] != 0xa5) && (virge->chip != S3_TRIO3D2X))
                return;
            /* Bits 1-0 are read only (the bus type, on the MX the interrupt pin), but the ViRGE/GX2 has other bits there. */
            if ((svga->crtcreg == 0x36) && ((virge->chip < S3_VIRGEGX2) || (virge->chip == S3_VIRGEMX)))
                val = (val & 0xfc) | (svga->crtc[0x36] & 0x03);
            old  = svga->crtc[svga->crtcreg];
            lock = s3_virge_crtc_lock(virge, svga->crtcreg);
            val  = (old & lock) | (val & ~lock);
            if (virge->core) {
                if (svga->crtcreg <= 0x18) {
                    const uint8_t old13 = svga->crtc[0x13];

                    /* CR33 bit 1 opens two bits of CR7 in the core's own write protection too. */
                    ((vgacore_t *) svga->vgacore)->cr07_open = (s3_virge_has_locks(virge) && (svga->crtc[0x33] & 0x02)) ? 0x42 : 0x00;

                    /* The VGA's own: the core times and latches them. */
                    vgacore_out((svga->miscout & 1) ? 0x3d5 : 0x3b5, val, svga);
                    /* The core takes CR13 without working the timing out again, but the timing
                       hook reads it too (an offset of 0 is 256; the 24 bpp and GX2 stream pitches). */
                    if ((svga->crtcreg == 0x13) && (svga->crtc[0x13] != old13))
                        svga_recalctimings(svga);
                    return;
                }
                vgacore_catch_up(svga);
            }

            svga->crtc[svga->crtcreg] = val;

            switch (svga->crtcreg) {
                case 0x11:
                    svga_vert_int_crtc_write(svga);
                    /* The interrupt bits don't affect the timings */
                    if ((val & ~0x30) == (old & ~0x30))
                        old = val;
                    break;
                case 0x31:
                    /* Bit 0 enables the bank registers. */
                    s3_virge_update_bank(virge, svga->chain4);
                    /* Bit 3 selects the enhanced (64k at A0000) window or the GR06-mapped one, see s3_out(). */
                    s3_virge_updatemapping(virge);
                    break;
                case 0x32:
                    s3_virge_update_irqs(virge);
                    break;

                case 0x35:
                case 0x51:
                case 0x6a:
                    s3_virge_update_bank(virge, svga->chain4);
                    break;

                case 0x45:
                    svga->hwcursor.ena = val & 1;
                    break;
                case 0x46:
                case 0x47:
                case 0x48:
                case 0x49:
                case 0x4c:
                case 0x4d:
                case 0x4e:
                case 0x4f:
                    svga->hwcursor.x    = ((svga->crtc[0x46] << 8) | svga->crtc[0x47]) & 0x7ff;
                    svga->hwcursor.y    = ((svga->crtc[0x48] << 8) | svga->crtc[0x49]) & 0x7ff;
                    svga->hwcursor.xoff = svga->crtc[0x4e] & 0x3f;
                    svga->hwcursor.yoff = svga->crtc[0x4f] & 0x3f;
                    cursoraddr          = (virge->memory_size == 8) ? 0x1fff : 0x0fff;
                    svga->hwcursor.addr = ((((svga->crtc[0x4c] << 8) |
                                          svga->crtc[0x4d]) & cursoraddr) * 1024) + (svga->hwcursor.yoff * 16);
                    break;

                case 0x4a:
                    switch (virge->hwc_col_stack_pos) {
                        case 0:
                            virge->hwc_fg_col = (virge->hwc_fg_col & 0xffff00) | val;
                            break;
                        case 1:
                            virge->hwc_fg_col = (virge->hwc_fg_col & 0xff00ff) | (val << 8);
                            break;
                        case 2:
                            virge->hwc_fg_col = (virge->hwc_fg_col & 0x00ffff) | (val << 16);
                            break;

                        default:
                            break;
                    }
                    virge->hwc_col_stack_pos = (virge->hwc_col_stack_pos + 1) & 3;
                    break;
                case 0x4b:
                    switch (virge->hwc_col_stack_pos) {
                        case 0:
                            virge->hwc_bg_col = (virge->hwc_bg_col & 0xffff00) | val;
                            break;
                        case 1:
                            virge->hwc_bg_col = (virge->hwc_bg_col & 0xff00ff) | (val << 8);
                            break;
                        case 2:
                            virge->hwc_bg_col = (virge->hwc_bg_col & 0x00ffff) | (val << 16);
                            break;

                        default:
                            break;
                    }
                    virge->hwc_col_stack_pos = (virge->hwc_col_stack_pos + 1) & 3;
                    break;

                case 0x53:
                case 0x58:
                case 0x59:
                case 0x5a:
                    s3_virge_updatemapping(virge);
                    break;

                case 0x55:
                    /* CLUT Access Alignment (ViRGE/VX book p. 18-20, reserved on the ViRGE). */
                    if ((virge->chip == S3_VIRGEVX) && virge->core)
                        vgacore_set_ramdac_type(svga, (val & 0x40) ? RAMDAC_8BIT : RAMDAC_6BIT);
                    else if (virge->chip == S3_VIRGEVX)
                        svga_set_ramdac_type(svga, (val & 0x40) ? RAMDAC_8BIT : RAMDAC_6BIT);
                    break;

                case 0x56:
                    svga->dpms = (svga->seqregs[0x0d] & 0x50) || (svga->crtc[0x56] & 0x06);
                    old        = ~val; /* force recalc */
                    break;

                case 0x5c:
                    if ((val & 0xa0) == 0x80)
                        i2c_gpio_set(virge->i2c, !!(val & 0x40), !!(val & 0x10));
                    break;

                case 0x66:
                    if (val & ~old & 0x02)
                        s3_virge_engine_reset(virge);
                    break;

                case 0x67:
                    switch (val >> 4) {
                        case 0x02:
                        case 0x03:
                            svga->bpp = 15;
                            break;
                        case 0x04:
                        case 0x05:
                            svga->bpp = 16;
                            break;
                        case 0x07:
                            svga->bpp = 24;
                            break;
                        case 0x0d:
                            svga->bpp = (virge->chip == S3_VIRGEVX) ? 24 : 32;
                            break;
                        default:
                            svga->bpp = 8;
                            break;
                    }
                    break;

                case 0xaa:
                    if (virge->chip >= S3_VIRGEGX2)
                        s3_virge_serialport_ddc_write(virge, &svga->crtc[0xaa], val);
                    break;

                default:
                    break;
            }
            if (virge->core) {
                /* The pointer's registers are taken once a frame (s3_virge_core_pointer()). */
                if ((old != val) && ((svga->crtcreg < 0x45) || (svga->crtcreg > 0x4f)))
                    svga_recalctimings(svga);
                return;
            }
            if (old != val) {
                if (svga->crtcreg < 0xe || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) +
                                           ((svga->crtc[8] & 0x60) >> 5);
                        /* The GX2 keeps the primary start in the CRTC registers (PSRC is not emulated). */
                        if (!s3_virge_streams_on(virge) || (virge->chip >= S3_VIRGEGX2))
                            svga->memaddr_latch |= (s3_virge_ma_ext(virge) << 16);
                    } else {
                        s3_virge_fullchange((virge_t *) svga->priv);
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        case 0xe2:
        case 0xe8:
            s3_virge_serialport_ddc_write(virge, &virge->serialport, val);
            break;

        default:
            break;
    }
    if (virge->core) {
        if ((addr == 0x3c5) && (svga->seqaddr > 4)) {
            /* The S3's sequencer registers the code above leaves: kept as written. */
            if (svga->seqregs[svga->seqaddr] != val) {
                svga->seqregs[svga->seqaddr] = val;
                svga_recalctimings(svga);
            }
            return;
        }
        if ((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && !(svga->miscout & 1))
            addr ^= 0x60; /* back to the port the CPU wrote */
        vgacore_out(addr, val, svga);
    } else
        svga_out(addr, val, svga);
}

/* The VGA's own ports on the in side: the core's for a card on it (from the port the CPU read,
   which s3_virge_in() swapped for the mono or colour one), else the old code's. */
static uint8_t
s3_virge_vga_in(virge_t *virge, uint16_t addr)
{
    svga_t *svga = &virge->svga;

    if (!virge->core)
        return svga_in(addr, svga);
    if ((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && !(svga->miscout & 1))
        addr ^= 0x60;
    return vgacore_in(addr, svga);
}

static uint8_t
s3_virge_in(uint16_t addr, void *priv)
{
    virge_t *virge = (virge_t *) priv;
    svga_t  *svga  = &virge->svga;
    uint8_t  ret;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c1:
            if ((svga->attraddr & 0x1f) > 0x14) /* the core keeps bit 5 (PAS) in it */
                ret = 0xff;
            else
                ret = s3_virge_vga_in(virge, addr);
            break;

        case 0x3c2:
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x4e)
                ret = 0;
            else
                ret = 0x10;
            if (virge->core ? virge->core_vint : svga->vert_int)
                ret |= 0x80;
            break;

        case 0x3c3:
            if (s3_virge_has_vse_3c3(virge))
                ret = virge->vse_3c3;
            else
                ret = s3_virge_vga_in(virge, addr);
            break;

        case 0x3c5:
            if ((virge->chip == S3_VIRGEMX) && (svga->seqaddr == 0x46))
                /* Flat panel power sequencing status: bit 6 = powered down, which with no
                   panel is at once once SR31 bit 4 turns the panel off (S3's own MX BIOS
                   waits for it). */
                ret = (svga->seqregs[0x46] & ~0x40) | ((svga->seqregs[0x31] & 0x10) ? 0x00 : 0x40);
            else if (((svga->seqaddr == 0x16) || (svga->seqaddr == 0x17)) && (virge->chip != S3_TRIO3D2X))
                ret = s3_clkgen_count_read(&virge->clkgen, svga->seqregs, svga->seqaddr);
            else if (svga->seqaddr >= 8)
                ret = svga->seqregs[svga->seqaddr];
            else if (svga->seqaddr <= 4)
                ret = s3_virge_vga_in(virge, addr);
            else
                ret = 0xff;
            break;

        case 0x3d4:
            ret = svga->crtcreg;
            break;
        case 0x3d5:
            /* SR26 bit 1: all paired reads from Controller 2; bit 0: those of CR0-7,
               CR10-12 and CR15-16. */
            if ((virge->chip == S3_VIRGEMX) && s3_virge_mx_paired(svga->crtcreg) &&
                ((svga->seqregs[0x26] & 0x02) ||
                 ((svga->seqregs[0x26] & 0x01) && ((svga->crtcreg <= 0x07) ||
                  ((svga->crtcreg >= 0x10) && (svga->crtcreg <= 0x12)) || (svga->crtcreg == 0x15) || (svga->crtcreg == 0x16))))) {
                ret = virge->crtc_iga2[svga->crtcreg];
                break;
            }
            switch (svga->crtcreg) {
                case 0x2d:
                    ret = virge->virge_id_high;
                    break; /*Extended chip ID*/
                case 0x2e:
                    ret = virge->virge_id_low;
                    break; /*New chip ID*/
                case 0x2f:
                    ret = virge->virge_rev;
                    break;
                case 0x30:
                    ret = (((svga->crtc[0x38] & 0xcc) == 0x48) ||
                           ((svga->crtc[0x39] & 0xe0) == 0xa0)) ? virge->virge_id : 0xff; /*Chip ID*/
                    break; /*Chip ID*/
                case 0x33:
                    ret = (svga->crtc[0x33] | 0x04);
                    break;
                case 0x45:
                    virge->hwc_col_stack_pos = 0;
                    ret                      = svga->crtc[0x45];
                    break;
                case 0x5c: /* General Output Port Register */
                    ret = svga->crtc[0x5c];
                    if ((ret & 0xa0) == 0xa0) {
                        ret &= ~0x50;
                        if ((svga->crtc[0x5c] & 0x40) && i2c_gpio_get_scl(virge->i2c))
                            ret |= 0x40;
                        if ((svga->crtc[0x5c] & 0x10) && i2c_gpio_get_sda(virge->i2c))
                            ret |= 0x10;
                    }
                    break;
                case 0x69:
                    ret = svga->crtc[0x69] & 0x1f;
                    break;

                case 0xaa: /* DDC */
                    if (virge->chip >= S3_VIRGEGX2) {
                        ret = s3_virge_serialport_ddc_read(virge, svga->crtc[0xaa]);
                        break;
                    } else
                        ret = svga->crtc[0xaa];
                    break;

                default:
                    ret = svga->crtc[svga->crtcreg];
                    break;
            }
            break;

        case 0xe2:
        case 0xe3:
        case 0xe8:
        case 0xe9:
            ret = s3_virge_serialport_ddc_read(virge, virge->serialport);
            break;

        case 0x3da:
            /* The STB BIOS gives up on waiting for vertical retrace after 65536 reads of this
               port. That must take longer than one frame, or it skips the first half of its
               monitor test and detects a monochrome one. 20 PCI clocks (0.6 us) is an estimate
               from other PCI and AGP devices. */
            if (virge->type == S3_STB_VELOCITY_3D)
                cycles -= (int) (pci_timing * 20.0);
            ret = s3_virge_vga_in(virge, addr);
            break;

        default:
            ret = s3_virge_vga_in(virge, addr);
            break;
    }

    return ret;
}

/* Whether the GX2 and later show the secondary stream. Drivers hide it in window mode with Kp = 8, Ks = 0 (only the
   primary stream). XFree86 writes both as 0 to stop the video. */
static bool
s3_virge_gx2_sec_shown(const virge_t *virge)
{
    const int  ks    = (virge->streams.blend_ctrl >> 2) & 0xf;
    const int  kp    = (virge->streams.blend_ctrl >> 10) & 0xf;
    const bool keyed = !!(virge->streams.chroma_ctrl & (3 << 29));

    return ks || (kp && (keyed || (kp < 8)));
}

/* 2x stretch of the primary stream (MM8180 30-28): 001 replicates the pixels, 010 interpolates them. */
static bool
s3_virge_pri_stretch(const virge_t *virge)
{
    const int psfc = (virge->streams.pri_ctrl >> 28) & 7;

    return (virge->chip < S3_VIRGEGX2) && ((psfc == 1) || (psfc == 2));
}

static void s3_virge_render_pri_stretch(svga_t *svga);

/* SR15 bit 4 divides DCLK by 2, which halves the pixel rate. In the clock-doubled 8-bit mode (SR18 bit 7 set),
   DCLK / 2 is VCLK and the undivided DCLK clocks the pixels out, so the pixel rate stays at DCLK. The same as
   s3_dclk_div2() in vid_s3.c. The Trio3D/2X is not known to have it. */
static bool
s3_virge_dclk_div2(const virge_t *virge)
{
    const svga_t *svga = &virge->svga;

    return (virge->chip != S3_TRIO3D2X) && (((svga->miscout >> 2) & 3) == 3) && (svga->seqregs[0x15] & 0x10) && !(svga->seqregs[0x18] & 0x80);
}

static void
s3_virge_recalctimings(svga_t *svga)
{
    virge_t *virge = (virge_t *) svga->priv;
    int   enhanced_8bpp_modes = 0;

    svga->hdisp = svga->hdisp_old;

    if (virge->chip >= S3_TRIO3D2X) {
        svga_set_ramdac_type(svga, (svga->seqregs[0x1b] & 0x10) ? RAMDAC_8BIT : RAMDAC_6BIT);
        svga->lut_map = !!(svga->seqregs[0x1b] & 0x8);
    }

    if (!svga->scrblank) {
        if ((svga->crtc[0x33] & 0x20) || s3_virge_streams_on(virge))
            /* In this mode, the dots per clock are always 8 or 16, never 9 or 18. */
                svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;

        /* Beige: CR43 bit 7 doubles the horizontal counts (see s3_virge_core_format()), on top of all that. */
        if (svga->crtc[0x43] & 0x80)
            svga->dots_per_clock <<= 1;
    }
    if (svga->crtc[0x43] & 0x80)
        svga->char_width <<= 1; /* the line's length in time */

    svga->htotal = svga->crtc[0] + ((svga->crtc[0x5d] & 0x01) ? 0x100 : 0);
    /* +5 has been verified by Sergi to be correct - +6 must have been an off by one error. */
    svga->htotal += 5; /*+5 is required for Tyrian*/

    svga->hdisp = svga->crtc[1] + ((svga->crtc[0x5d] & 0x02) ? 0x100 : 0);
    if (svga->crtc[1] & 0x01)
        svga->hdisp++;

    svga->hdisp_time = svga->hdisp;

    svga->hdisp *= svga->dots_per_clock;

    svga->vtotal = svga->crtc[6];
    if (svga->crtc[7] & 0x01)
        svga->vtotal |= 0x100;
    if (svga->crtc[7] & 0x20)
        svga->vtotal |= 0x200;
    if (svga->crtc[0x5e] & 0x01)
        svga->vtotal |= 0x400;

    svga->vtotal += 2;

    svga->dispend = svga->crtc[0x12];
    if (svga->crtc[7] & 0x02)
        svga->dispend |= 0x100;
    if (svga->crtc[7] & 0x40)
        svga->dispend |= 0x200;
    if (svga->crtc[0x5e] & 0x02)
        svga->dispend |= 0x400;

    svga->dispend++;

    svga->vblankstart = svga->crtc[0x15];
    if (svga->crtc[7] & 0x08)
        svga->vblankstart |= 0x100;
    if (svga->crtc[9] & 0x20)
        svga->vblankstart |= 0x200;
    if (svga->crtc[0x5e] & 0x04)
        svga->vblankstart |= 0x400;

    svga->vblankstart++;

    svga->vsyncstart = svga->crtc[0x10];
    if (svga->crtc[7] & 0x04)
        svga->vsyncstart |= 0x100;
    if (svga->crtc[7] & 0x80)
        svga->vsyncstart |= 0x200;
    if (svga->crtc[0x5e] & 0x10)
        svga->vsyncstart |= 0x400;

    svga->vsyncstart++;

    svga->split = svga->crtc[0x18];
    if (svga->crtc[7] & 0x10)
        svga->split |= 0x100;
    if (svga->crtc[9] & 0x40)
        svga->split |= 0x200;
    if (svga->crtc[0x5e] & 0x40)
        svga->split |= 0x400;

    svga->split++;
    svga->interlace = !!(svga->crtc[0x42] & 0x20);

    if (virge->chip != S3_TRIO3D2X)
        svga->clock = (cpuclock * (float) (1ULL << 32)) / virge->clkgen.dclk;
    else if (((svga->miscout >> 2) & 0x03) == 0x03)
        svga->clock = (cpuclock * (float) (1ULL << 32)) / s3_virge_dclk_pll(virge);
    if (s3_virge_dclk_div2(virge))
        svga->clock *= 2.0;

    if ((svga->crtc[0x33] & 0x20) || s3_virge_streams_on(virge)) {
        /* The S3 version of the Cirrus' special blanking mode, with identical behavior. */
        svga->hblankstart = (((svga->crtc[0x5d] & 0x02) >> 1) << 8) + svga->crtc[1]/* +
                            ((svga->crtc[3] >> 5) & 3) + 1*/;
        svga->hblank_end_val = svga->htotal - 1 /* + ((svga->crtc[3] >> 5) & 3)*/;

        svga->monitor->mon_overscan_y = 0;
        svga->monitor->mon_overscan_x = 0;

        /* Also make sure vertical blanking starts on display end. */
        svga->vblankstart = svga->dispend;

        svga->hblank_ext     = (svga->crtc[0x5d] & 0x08) ? 64 : 0;
        svga->hsync_ext      = (svga->crtc[0x5d] & 0x20) ? 32 : 0;

        video_force_resize_set_monitor(1, svga->monitor);
    } else {
        svga->hblankstart = (((svga->crtc[0x5d] & 0x04) >> 2) << 8) + svga->crtc[2];

        /*
           What does does, is simple: extend by 64 or 32 cycles, but the comparison
           is not affected.
         */
        svga->hblank_end_val = (svga->crtc[3] & 0x1f) | (((svga->crtc[5] & 0x80) >> 7) << 5);

        svga->hblank_ext     = (svga->crtc[0x5d] & 0x08) ? 64 : 0;
        svga->hsync_ext      = (svga->crtc[0x5d] & 0x20) ? 32 : 0;

        video_force_resize_set_monitor(1, svga->monitor);
    }

    /* An end of 0 that isn't reached before the line wraps blanks until the end of the line, as in
       s3_trio64v_recalctimings(). */
    const int last_char = (svga->htotal & 0x7fff) - 1;

    if (!(svga->hblank_end_val & 0x3f) && (((svga->hblankstart + 0x3f) & ~0x3f) > last_char))
        svga->hblank_end_val = last_char;

    if (!s3_virge_streams_on(virge)) { /*VGA mode*/
        /* No secondary stream without Streams Processor operation (CR67 in DB019/DB025; the GX2 too). The
           secondary stream over a VGA background (CR67 bits 3-2 = 01b up to the DX) is not emulated here. */
        svga->overlay.ena = 0;

        svga->memaddr_latch |= (s3_virge_ma_ext(virge) << 16);
        if (svga->crtc[0x51] & 0x30)
            svga->rowoffset |= (svga->crtc[0x51] & 0x30) << 4;
        else if (svga->crtc[0x43] & 0x04)
            svga->rowoffset |= 0x100;
        if (!svga->rowoffset)
            svga->rowoffset = 0x100;

        /* CR3A bit 4 alone selects the 8, 16 and 24 bpp modes, whatever GR05 bit 6 says, as on the Trio64V+. */
        svga->lowres = !(svga->crtc[0x3a] & 0x10);
        if (svga->crtc[0x3a] & 0x10) {
            //pclog("BPP=%d, hdisp=%d, cr67=%02x, cr5d=%02x, cr1=%02x, cr43 bit 7=%02x, sr15=%02x, sr18=%02x, cr17 bit 2=%02x, sr1=%02x, srb=%02x, cr33=%02x.\n", svga->bpp, svga->hdisp, svga->crtc[0x67], svga->crtc[0x5d], svga->crtc[1], svga->crtc[0x43] & 0x80, svga->seqregs[0x15], svga->seqregs[0x18], svga->crtc[0x17] & 0x04, svga->seqregs[1], svga->seqregs[0x0b], svga->crtc[0x33]);
            switch (svga->bpp) {
                case 8:
                    svga->render = svga_render_8bpp_highres;
                    if (VIRGE_IS_GX2_CORE(virge)) {
                        if (svga->seqregs[0x18] & 0x80) {
                            svga->hdisp <<= 1;
                            svga->dots_per_clock <<= 1;
                            svga->clock *= 2.0;
                        }
                    }
                    break;
                case 15:
                    svga->render = svga_render_15bpp_highres;
                    if ((virge->chip == S3_VIRGE) ||
                        (virge->chip == S3_VIRGEDX)) {
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        svga->clock /= 2.0;
                    }
                    break;
                case 16:
                    svga->render = svga_render_16bpp_highres;
                    if ((virge->chip == S3_VIRGE) ||
                        (virge->chip == S3_VIRGEDX)) {
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        svga->clock /= 2.0;
                    }
                    break;
                case 24:
                    svga->render = svga_render_24bpp_highres;
                    if ((virge->chip == S3_VIRGE) ||
                        (virge->chip == S3_VIRGEDX))
                        svga->rowoffset = (svga->rowoffset * 3) >> 2; /*Hack*/
                    break;
                case 32:
                    svga->render = svga_render_32bpp_highres;
                    break;

                default:
                    break;
            }

            /* ViRGE/MX low-resolution VESA modes (320x200 to 512x384) halve the dot clock
               (SR01 bit 3): each pixel is shown twice. */
            if ((virge->chip == S3_VIRGEMX) && (svga->seqregs[1] & 0x08)) {
                if (svga->render == svga_render_8bpp_highres)
                    svga->render = svga_render_8bpp_lowres;
                else if (svga->render == svga_render_15bpp_highres)
                    svga->render = svga_render_15bpp_lowres;
                else if (svga->render == svga_render_16bpp_highres)
                    svga->render = svga_render_16bpp_lowres;
                else if (svga->render == svga_render_24bpp_highres)
                    svga->render = svga_render_24bpp_lowres;
                else if (svga->render == svga_render_32bpp_highres)
                    svga->render = svga_render_32bpp_lowres;
            }
        }
        svga->vram_display_mask = (!(svga->crtc[0x31] & 0x08) && (svga->crtc[0x32] & 0x40)) ? 0x3ffff : virge->vram_mask;
    } else { /*Streams mode*/
        if (virge->chip < S3_VIRGEGX2) {
            if (virge->streams.buffer_ctrl & 1)
                svga->memaddr_latch = virge->streams.pri_fb1 >> 2;
            else
                svga->memaddr_latch = virge->streams.pri_fb0 >> 2;

            const int pri_format = (virge->streams.pri_ctrl >> 24) & 0x7;
            int       crtc_w     = svga->hdisp;

            /* The CRTC counts two clocks for a 15/16 bpp pixel there. */
            if ((virge->chip != S3_VIRGEVX) && ((pri_format == 3) || (pri_format == 5)))
                crtc_w >>= 1;

            /* Normally the primary stream fills the picture. Programs that only show the secondary stream,
               e.g. to scale their picture, move the primary one off the screen. */
            virge->streams.pri_off = (virge->streams.pri_x > crtc_w) || (virge->streams.pri_y > svga->dispend);
            if (virge->streams.pri_off) {
                svga->hdisp          = crtc_w;
                virge->streams.org_x = 1;
                virge->streams.org_y = 1;
            } else {
                svga->hdisp = virge->streams.pri_w + 1;
                if (virge->streams.pri_h < svga->dispend)
                    svga->dispend = virge->streams.pri_h;
                virge->streams.org_x = virge->streams.pri_x;
                virge->streams.org_y = virge->streams.pri_y;
            }
            virge->streams.disp_w = svga->hdisp - 1;

            svga->overlay.x = virge->streams.sec_x - virge->streams.org_x;
            svga->overlay.y = virge->streams.sec_y - virge->streams.org_y;
        } else {
            svga->memaddr_latch |= (s3_virge_ma_ext(virge) << 16);
            if (svga->crtc[0x51] & 0x30)
                svga->rowoffset |= (svga->crtc[0x51] & 0x30) << 4;
            else if (svga->crtc[0x43] & 0x04)
                svga->rowoffset |= 0x100;
            if (!svga->rowoffset)
                svga->rowoffset = 256;

            /* MM81F8 holds the screen pixel and line + 1. */
            svga->overlay.x = virge->streams.sec_x - 1;
            svga->overlay.y = virge->streams.sec_y - 1;
        }

        svga->overlay.cur_ysize = virge->streams.sec_h;

        svga->overlay.addr = s3_virge_sec_addr(virge);

        svga->overlay.ena   = (svga->overlay.x >= 0);
        svga->overlay.h_acc = virge->streams.dda_horiz_accumulator;
        svga->overlay.v_acc = virge->streams.dda_vert_accumulator;

        if (virge->chip < S3_VIRGEGX2)
            svga->rowoffset = virge->streams.pri_stride >> 3;

        if ((virge->chip <= S3_VIRGEDX) && svga->overlay.ena) {
            /* 001b (primary stream on top) shows the secondary stream only outside the primary stream window, which
               is not displayed here (the picture is the primary stream window); 100b and 111b are reserved. */
            const int compose = (virge->streams.blend_ctrl >> 24) & 7;

            svga->overlay.ena = (compose != 0b001) && (compose != 0b100) && (compose != 0b111);
        } else if (virge->chip >= S3_VIRGEGX2 && svga->overlay.ena) {
            svga->overlay.ena = s3_virge_gx2_sec_shown(virge);
        }

        if (virge->chip >= S3_VIRGEGX2) {
            switch (svga->bpp) {
                case 8:
                    svga->render = svga_render_8bpp_highres;
                    break;
                case 15:
                    svga->render = svga_render_15bpp_highres;
                    break;
                case 16:
                    svga->render = svga_render_16bpp_highres;
                    break;
                case 24:
                    svga->render = svga_render_24bpp_highres;
                    break;
                case 32:
                    svga->render = svga_render_32bpp_highres;
                    break;

                default:
                    break;
            }
        } else {
            switch ((virge->streams.pri_ctrl >> 24) & 0x7) {
                case 0: /*RGB-8 (CLUT)*/
                    svga->render = svga_render_8bpp_highres;
                    break;
                case 3: /*KRGB-16 (1.5.5.5)*/
                    svga->render = svga_render_15bpp_highres;
                    if (virge->chip != S3_VIRGEVX)
                        svga->clock /= 2.0;
                    break;
                case 5: /*RGB-16 (5.6.5)*/
                    svga->render = svga_render_16bpp_highres;
                    if (virge->chip != S3_VIRGEVX)
                        svga->clock /= 2.0;
                    break;
                case 6: /*RGB-24 (8.8.8)*/
                    svga->render = svga_render_24bpp_highres;
                    break;
                case 7: /*XRGB-32 (X.8.8.8)*/
                    svga->render = svga_render_32bpp_highres;
                    break;
            }
            if (s3_virge_pri_stretch(virge)) {
                /* MM81F4 holds the size after the stretch. */
                svga->render  = s3_virge_render_pri_stretch;
                svga->linedbl = 1;
            }
            if (virge->streams.pri_off)
                svga->render = svga_render_blank;
        }
        svga->vram_display_mask = virge->vram_mask;
    }

    enhanced_8bpp_modes = !!((svga->crtc[0x3a] & 0x10) && !svga->lowres);

    const int is_vga_mode = ((svga->bpp <= 8) || ((svga->gdcreg[5] & 0x60) <= 0x20));
    svga->hoverride = !is_vga_mode;

    if (is_vga_mode) {
        /* A blank end of 0 at the line rollover is handled above. */
        svga->hoverride = enhanced_8bpp_modes;
    } else
        svga->hoverride = 1;

    if (svga->render == svga_render_2bpp_lowres)
        svga->render = svga_render_2bpp_s3_lowres;
    else if (svga->render == svga_render_2bpp_highres)
        svga->render = svga_render_2bpp_s3_highres;
}

static bool
s3_virge_regions_overlap(uint32_t base1, uint32_t size1, uint32_t base2, uint32_t size2)
{
    return size1 && size2 && (base1 < (base2 + size2)) && (base2 < (base1 + size1));
}

static void
s3_virge_updatemapping(virge_t *virge)
{
    svga_t  *svga     = &virge->svga;
    xga_t   *xga      = (xga_t *) svga->xga;
    uint32_t vga_base = 0; /* The VGA window as mapped below, size 0 with the VGA disabled */
    uint32_t vga_size = 0;

    if (!(virge->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&virge->linear_mapping);
        mem_mapping_disable(&virge->mmio_mapping);
        mem_mapping_disable(&virge->new_mmio_mapping);
        return;
    }

    /*Banked framebuffer*/
    if (!s3_virge_vga_enabled(virge))
        mem_mapping_disable(&svga->mapping);
    else {
        if (svga->crtc[0x31] & 0x08) { /*Enhanced mode forces 64kb at 0xa0000*/
            vga_base = 0xa0000;
            vga_size = 0x10000;
        } else
            switch (svga->gdcreg[6] & 0xc) { /*VGA mapping*/
                case 0x0: /*128k at A0000*/
                    vga_base = 0xa0000;
                    vga_size = 0x20000;
                    break;
                case 0x4: /*64k at A0000*/
                    vga_base = 0xa0000;
                    vga_size = 0x10000;
                    break;
                case 0x8: /*32k at B0000*/
                    vga_base = 0xb0000;
                    vga_size = 0x08000;
                    break;
                case 0xC: /*32k at B8000*/
                    vga_base = 0xb8000;
                    vga_size = 0x08000;
                    break;

                default:
                    break;
            }

        mem_mapping_set_addr(&svga->mapping, vga_base, vga_size);
        svga->banked_mask = (vga_size == 0x08000) ? 0x7fff : 0xffff;
        if ((vga_size == 0x10000) && xga_active && (svga->xga != NULL) && !virge->core) {
            xga->on = 0;
            mem_mapping_set_handler(&svga->mapping, svga->read, svga->readw, svga->readl, svga->write, svga->writew, svga->writel);
        }
    }

    virge->linear_base = (svga->crtc[0x5a] << 16) | (svga->crtc[0x59] << 24);

    if ((svga->crtc[0x58] & 0x10) || (virge->advfunc_cntl & 0x10)) { /*Linear framebuffer*/
        /*Linear framebuffer*/
        /* It takes A0000h-AFFFFh from the VGA (DB019 p. 18-20), but leaves a window at B0000h or B8000h. */
        if (s3_virge_regions_overlap(vga_base, vga_size, 0xa0000, 0x10000))
            mem_mapping_disable(&svga->mapping);

        switch (svga->crtc[0x58] & 7) {
            case 0: /*64k*/
                virge->linear_size = 0x10000;
                break;
            case 1: /*1mb*/
                virge->linear_size = 0x100000;
                break;
            case 2: /*2mb*/
                virge->linear_size = 0x200000;
                break;
            case 3: /*4mb on other than ViRGE/VX, 8mb on ViRGE/VX*/
                if ((virge->chip == S3_VIRGEVX) || (virge->chip == S3_TRIO3D2X))
                    virge->linear_size = 0x800000;
                else
                    virge->linear_size = 0x400000;
                break;
            case 7:
                virge->linear_size = 0x800000;
                break;
        }
        virge->linear_base &= ~(virge->linear_size - 1);
        //pclog("CR58 & 7=%x, base=%08x.\n", svga->crtc[0x58] & 7, virge->linear_base);
        if ((virge->linear_base == 0xa0000) || (virge->linear_size == 0x10000)) {
            mem_mapping_disable(&virge->linear_mapping);
            if (!(svga->crtc[0x53] & 0x10) && s3_virge_vga_enabled(virge)) {
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                vga_base          = 0xa0000;
                vga_size          = 0x10000;
            }
        } else {
            if (virge->linear_base)
                mem_mapping_set_addr(&virge->linear_mapping, virge->linear_base, virge->linear_size);
            else
                mem_mapping_disable(&virge->linear_mapping);
        }
        svga->fb_only = 1;
    } else {
        mem_mapping_disable(&virge->linear_mapping);
        svga->fb_only = 0;
    }

    if ((svga->crtc[0x53] & 0x10) || (virge->advfunc_cntl & 0x20)) { /*Old MMIO*/
        /* It takes A0000h-AFFFFh from the VGA, or B8000h-BFFFFh with CR53 bit 5 (DB019 15.1.1). */
        const uint32_t mmio_base = (svga->crtc[0x53] & 0x20) ? 0xb8000 : 0xa0000;
        const uint32_t mmio_size = (svga->crtc[0x53] & 0x20) ? 0x08000 : 0x10000;

        if (s3_virge_regions_overlap(vga_base, vga_size, mmio_base, mmio_size))
            mem_mapping_disable(&svga->mapping);
        mem_mapping_set_addr(&virge->mmio_mapping, mmio_base, mmio_size);
    } else
        mem_mapping_disable(&virge->mmio_mapping);

    if (svga->crtc[0x53] & 0x08) { /*New MMIO*/
        if (virge->linear_base)
            mem_mapping_set_addr(&virge->new_mmio_mapping, virge->linear_base + 0x1000000, 0x10000);
        else
            mem_mapping_disable(&virge->new_mmio_mapping);
    } else
        mem_mapping_disable(&virge->new_mmio_mapping);
}

/* Beige: the secondary stream buffer MM81CC 2:1 chooses: 0x fixed, 1x the
   one paired with the LPB input buffer (bit 4): 10 the same, 11 the other. */
static uint32_t
s3_virge_sec_addr(const virge_t *virge)
{
    int idx = (virge->streams.buffer_ctrl >> 1) & 1;

    if (virge->streams.buffer_ctrl & 4)
        idx ^= (virge->streams.buffer_ctrl >> 4) & 1;
    return idx ? virge->streams.sec_fb1 : virge->streams.sec_fb0;
}

static uint32_t
s3_virge_lpb_read(virge_t *virge, uint32_t addr)
{
    const virge_lpb_t *lpb = virge->lpb;

    switch (addr) {
        case 0xff00:
            return lpb->r.mode & ~(LPB_CPU_VSYNC | LPB_CPU_HSYNC | LPB_LOAD_BASE);
        case 0xff04: /* output FIFO: 8 slots free, empty; both video FIFOs empty */
            return 0x08 | (1 << 12) | (1 << 21) | (1 << 30);
        case 0xff08:
            return lpb->r.intr;
        case 0xff0c:
            return lpb->r.fb[0];
        case 0xff10:
            return lpb->r.fb[1];
        case 0xff14:
            return lpb->r.direct_addr;
        case 0xff18:
            return lpb->r.direct_data;
        case 0xff1c: /* GOP as written; the GIP lines read high */
            return (lpb->r.gpio & 0x0f) | 0xf0;
        case 0xff24:
            return lpb->r.window;
        case 0xff28:
            return lpb->r.offsets;
        case 0xff2c:
            return lpb->r.hmask;
        case 0xff30:
            return lpb->r.vmask;
        case 0xff34:
            return lpb->r.stride;
        default:
            return 0;
    }
}

static void
s3_virge_lpb_store(virge_t *virge, uint8_t val)
{
    virge_lpb_t *lpb  = virge->lpb;
    svga_t      *svga = &virge->svga;
    uint32_t     a;

    /* Without CBS the bytes of each pair change places on the way in. */
    if (!(lpb->r.mode & LPB_NO_SWAP)) {
        if (!(lpb->r.bytes++ & 1)) {
            lpb->r.swap_hold = val;
            return;
        }
        a = lpb->r.addr & svga->vram_mask;
        svga->vram[a]                = val;
        s3_virge_mark((virge_t *) svga->priv, a);
        val = lpb->r.swap_hold;
        lpb->r.addr++;
    }
    a = lpb->r.addr++ & svga->vram_mask;
    svga->vram[a]                = val;
    s3_virge_mark((virge_t *) svga->priv, a);
}

/* HSYNC: the next line starts a stride on (contiguous with a stride of 0). */
static void
s3_virge_lpb_hsync(virge_t *virge)
{
    virge_lpb_t *lpb = virge->lpb;

    if (lpb->r.stride & 0xfff)
        lpb->r.line_start += lpb->r.stride & 0xfff;
    else
        lpb->r.line_start = lpb->r.addr;
    lpb->r.addr  = lpb->r.line_start;
    lpb->r.bytes = 0;
    lpb->r.dword = 0;
    lpb->r.line++;
}

static void
s3_virge_lpb_load_base(virge_t *virge)
{
    virge_lpb_t *lpb = virge->lpb;

    lpb->r.line_start = lpb->r.fb[(virge->streams.buffer_ctrl >> 4) & 1] & 0x7ffff8;
    lpb->r.addr       = lpb->r.line_start;
    lpb->r.bytes      = 0;
    lpb->r.dword      = 0;
    lpb->r.line       = 0;
}

/* VSYNC: the end of a frame. */
static void
s3_virge_lpb_frame_end(virge_t *virge)
{
    virge_lpb_t *lpb  = virge->lpb;
    svga_t      *svga = &virge->svga;

    if (lpb->r.pending_sel) {
        virge->streams.buffer_ctrl = (virge->streams.buffer_ctrl & ~0x10) | ((lpb->r.pending_sel - 1) << 4);
        lpb->r.pending_sel         = 0;
    } else if (virge->streams.buffer_ctrl & 0x40)
        virge->streams.buffer_ctrl ^= 0x10;
    if (s3_virge_streams_on(virge))
        svga->overlay.addr = s3_virge_sec_addr(virge);
    s3_virge_fullchange((virge_t *) svga->priv);

    lpb->r.intr |= LPB_INT_FRAME;
    s3_virge_update_irqs(virge);
    s3_virge_lpb_load_base(virge);
}

static void
s3_virge_lpb_write(virge_t *virge, uint32_t addr, uint32_t val, uint32_t mask)
{
    virge_lpb_t *lpb = virge->lpb;

    switch (addr) {
        case 0xff00:
            if (val & LPB_RESET) {
                lpb->r.frames      = 0;
                lpb->r.pending_sel = 0;
                lpb->r.intr &= ~0x0f;
            }
            lpb->r.mode = val & 0x0767fff7;
            if ((mask & 0xff00) && (val & LPB_LOAD_BASE))
                s3_virge_lpb_load_base(virge);
            if ((mask & 0xff00) && (val & LPB_CPU_HSYNC)) {
                s3_virge_lpb_hsync(virge);
                lpb->r.intr |= LPB_INT_LINE;
            }
            if ((mask & 0xff00) && (val & LPB_CPU_VSYNC))
                s3_virge_lpb_frame_end(virge);
            s3_virge_update_irqs(virge);
            break;
        case 0xff08: /* status bits 3:0 clear by writing 1; masks 19:16; SPW 24 */
            lpb->r.intr = (lpb->r.intr & ~(val & 0x0f) & 0x0f) | (val & 0x010f0000);
            s3_virge_update_irqs(virge);
            break;
        case 0xff0c:
            lpb->r.fb[0] = val & 0x3fffff;
            break;
        case 0xff10:
            lpb->r.fb[1] = val & 0x3fffff;
            break;
        case 0xff14:
            lpb->r.direct_addr = val & 0xffffff;
            break;
        case 0xff18: /* no Scenic/MX2 answers */
            lpb->r.direct_data = val;
            break;
        case 0xff1c:
            lpb->r.gpio = val & 0x0f;
            break;
        case 0xff24:
            lpb->r.window = val & 0x01ff0fff;
            break;
        case 0xff28:
            lpb->r.offsets = val & 0x01ff0fff;
            break;
        case 0xff2c:
            lpb->r.hmask = val;
            break;
        case 0xff30:
            lpb->r.vmask = val;
            break;
        case 0xff34:
            lpb->r.stride = val & 0xfff;
            break;
        case 0xff40 ... 0xff5c: /* the output FIFO: in pass-through mode, to the video FIFO */
            if ((mask == 0xffffffff) && (lpb->r.mode & LPB_ENABLE) && (LPB_MODE(virge) == LPB_MODE_PASS) &&
                !((lpb->r.vmask >> (lpb->r.line & 31)) & 1)) {
                if (!((lpb->r.hmask >> (lpb->r.dword & 31)) & 1)) {
                    for (int i = 0; i < 4; i++)
                        s3_virge_lpb_store(virge, val >> (i << 3));
                }
                lpb->r.dword++;
            }
            lpb->r.intr |= LPB_INT_FIFO_EMPTY; /* drained at once */
            s3_virge_update_irqs(virge);
            break;
        default:
            break;
    }
}

/* A field's lines into the buffer: `lines` of `linelen` bytes, `unit` bytes a clock. */
static void
s3_virge_lpb_take_field(virge_t *virge, int unit, int lines, int linelen,
                        const uint8_t *(*get_line)(void *priv, int line, uint8_t *buf), void *priv)
{
    virge_lpb_t *lpb     = virge->lpb;
    const int    width   = ((lpb->r.window & 0xfff) + 2) * unit;
    const int    height  = ((lpb->r.window >> 16) & 0x1ff) + 1;
    const int    hoff    = (lpb->r.offsets & 0xfff) * unit;
    const int    voff    = (lpb->r.offsets >> 16) & 0x1ff;
    int          written = 0;
    uint8_t      line[2048];
    uint8_t      out[2048];

    s3_virge_lpb_load_base(virge);

    if (!(lpb->r.mode & LPB_SKIP_FRAMES) || !(lpb->r.frames++ & 1)) {
        for (int l = voff; (l < lines) && (written < height); l++) {
            if ((lpb->r.vmask >> (l & 31)) & 1)
                continue; /* the line mask counts from VSYNC */

            const uint8_t *src = get_line(priv, l, line);

            if (lpb->r.mode & S3_LPB_NEW_HDECIM) {
                const int n = s3_lpb_new_hdecim(src, hoff, width, linelen, lpb->r.hmask, out);

                for (int b = 0; b < n; b++)
                    s3_virge_lpb_store(virge, out[b]);
            } else {
                for (int b = 0; (b < width) && ((hoff + b) < linelen); b++) {
                    if (!((lpb->r.hmask >> ((b / unit) & 31)) & 1))
                        s3_virge_lpb_store(virge, src[hoff + b]);
                }
            }
            written++;
            s3_virge_lpb_hsync(virge);
        }
        if (written)
            lpb->r.intr |= LPB_INT_LINE;
    }

    s3_virge_lpb_frame_end(virge);
}

static const uint8_t *
s3_virge_lpb_vin_line(void *priv, int line, uint8_t *buf)
{
    return vinput_line_hum(((virge_lpb_t *) priv)->vin, line, buf);
}

/* S3 Live: the line as the SAA7110A sends it. */
static const uint8_t *
s3_virge_lpb_saa7110_line(void *priv, int line, uint8_t *buf)
{
    virge_lpb_t *lpb = (virge_lpb_t *) priv;
    uint8_t      hum[2048];

    saa7110_line(lpb->decoder, vinput_line_hum(lpb->vin, line, hum), buf);
    return buf;
}

/* S3 Live: the input its RFMK2V.DLL selects. S-Video sets the decoder's Y/C mode (06h bit 7), and without that its
   switch output (0Eh bit 0) is 1 for the composite socket and 0 for the tuner. */
static int
s3_virge_tv_input(const virge_lpb_t *lpb)
{
    if (saa711x_input_svideo(lpb->decoder))
        return TV_INPUT_SVIDEO;
    return saa711x_gpsw(lpb->decoder) ? TV_INPUT_COMPOSITE : TV_INPUT_TUNER;
}

/* S3 Live's audio-out: the tuner's sound, or the sockets' while one of them is selected. */
static double
s3_virge_tv_audio(void *priv, int *src, UNUSED(int *matrix), double *right)
{
    *src   = (s3_virge_tv_input((virge_lpb_t *) priv) == TV_INPUT_TUNER) ? MSP_SRC_TUNER : MSP_SRC_SCART;
    *right = 1.0;
    return 1.0;
}

/* A field of the video input arrives on the LPB (Video 8 In / Video 16). */
static void
s3_virge_lpb_timer(void *priv)
{
    virge_t     *virge = (virge_t *) priv;
    virge_lpb_t *lpb   = virge->lpb;

    timer_on_auto(&lpb->timer, vinput_field_period(lpb->vin));
    if (lpb->tv)
        tv_module_update(lpb->tv, s3_virge_tv_input(lpb));
    vinput_next_field(lpb->vin);

    if (!(lpb->r.mode & LPB_ENABLE) || ((LPB_MODE(virge) != LPB_MODE_V8) && (LPB_MODE(virge) != LPB_MODE_V16)))
        return;
    /* with a decoder, only what it sends: locked and its outputs on */
    if (!saa711x_output_ready(lpb->decoder))
        return;

    s3_virge_lpb_take_field(virge, (LPB_MODE(virge) == LPB_MODE_V16) ? 2 : 1, vinput_field_lines(lpb->vin),
                            (lpb->tv ? saa7110_width(lpb->decoder) : vinput_width(lpb->vin)) * 2,
                            lpb->tv ? s3_virge_lpb_saa7110_line : s3_virge_lpb_vin_line, lpb);
}

static void
s3_virge_vblank_start(svga_t *svga)
{
    virge_t *virge = (virge_t *) svga->priv;

    if (virge->irq_pending)
        virge->irq_pending--;
    virge->subsys_stat |= INT_VSY;
    s3_virge_update_irqs(virge);
}

static void
s3_virge_wait_fifo_idle(virge_t *virge)
{
    while (!FIFO_EMPTY) {
        wake_fifo_thread(virge);
        thread_wait_event(virge->fifo_not_full_event, 1);
    }
}

/* MM8504 bits 15-14 = 10b, or CR66 bit 1: S3d Engine software reset. The FIFO thread owns the queue and the
   engine, so it stops the running command and drops what is queued (s3_virge_engine_reset_fifo()). Wait for
   it here, so that nothing the guest writes after the reset is dropped with it. */
static void
s3_virge_engine_reset(virge_t *virge)
{
    /* There is no book of the Trio3D/2X. */
    if (virge->chip == S3_TRIO3D2X)
        return;

    virge->engine_reset = 1;
    while (virge->engine_reset || virge->virge_busy) {
        wake_fifo_thread(virge);
        thread_wait_event(virge->fifo_not_full_event, 1);
    }
}

static void
s3_virge_subsys_cntl_write(virge_t *virge, uint8_t val)
{
    virge->subsys_cntl = val;
    if ((val & 0xc0) == 0x80)
        s3_virge_engine_reset(virge);
}

/*
 * The S3d FIFO has 16 slots, fewer than the registers of a triangle, so on
 * the chip a program is never more than about a triangle ahead of the
 * engine when it next touches video memory. Beige queues up to 256
 * triangles, so let the CPU's own frame buffer accesses wait for them.
 */
static void
s3_virge_cpu_vram_sync(virge_t *virge)
{
    if (FIFO_EMPTY && !virge->virge_busy && !s3d_engine_busy(virge))
        return;

    s3_virge_wait_fifo_idle(virge);
    /* The FIFO thread resets and waits on this event; only wait on it here. */
    while (virge->virge_busy || s3d_engine_busy(virge))
        thread_wait_event(virge->not_full_event, 1);
}

/* ---- Beige: the linear aperture's CPU accesses on the new VGA core, as the old code's
   svga_*_linear() do them: the offset in the memory, the core's write and read paths. ---- */

static __inline int32_t
s3_virge_core_off(const svga_t *svga, uint32_t addr)
{
    addr &= svga->decode_mask;
    return (addr >= svga->vram_max) ? -1 : (int32_t) (addr & svga->vram_mask);
}

#define VIRGE_CORE_RW(suf, type, ff, rd, wr)                                         \
    static type s3_virge_core_read##suf(svga_t *svga, uint32_t addr)                 \
    {                                                                                \
        const int32_t off = s3_virge_core_off(svga, addr);                           \
                                                                                     \
        vgacore_take_cycles(video_timing_get(&svga->timing)->rd);                    \
        return (off < 0) ? (type) ff : vgacore_read##suf##_at(svga, off);            \
    }                                                                                \
    static void s3_virge_core_write##suf(svga_t *svga, uint32_t addr, type val)      \
    {                                                                                \
        const int32_t off = s3_virge_core_off(svga, addr);                           \
                                                                                     \
        vgacore_take_cycles(video_timing_get(&svga->timing)->wr);                    \
        if (off >= 0)                                                                \
            vgacore_write##suf##_at(svga, off, val);                                 \
    }

VIRGE_CORE_RW(, uint8_t, 0xff, read_b, write_b)
VIRGE_CORE_RW(w, uint16_t, 0xffff, read_w, write_w)
VIRGE_CORE_RW(l, uint32_t, 0xffffffff, read_l, write_l)

static uint8_t
s3_virge_read_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    s3_virge_cpu_vram_sync((virge_t *) svga->priv);
    if (((virge_t *) svga->priv)->core)
        return s3_virge_core_read(svga, addr);
    return svga_read_linear(addr, priv);
}

static uint16_t
s3_virge_readw_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    s3_virge_cpu_vram_sync((virge_t *) svga->priv);
    if (((virge_t *) svga->priv)->core)
        return s3_virge_core_readw(svga, addr);
    return svga_readw_linear(addr, priv);
}

static uint32_t
s3_virge_readl_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    s3_virge_cpu_vram_sync((virge_t *) svga->priv);
    if (((virge_t *) svga->priv)->core)
        return s3_virge_core_readl(svga, addr);
    return svga_readl_linear(addr, priv);
}

static void
s3_virge_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    s3_virge_cpu_vram_sync((virge_t *) svga->priv);
    if (((virge_t *) svga->priv)->core)
        s3_virge_core_write(svga, addr, val);
    else
        svga_write_linear(addr, val, priv);
}

static void
s3_virge_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    s3_virge_cpu_vram_sync((virge_t *) svga->priv);
    if (((virge_t *) svga->priv)->core)
        s3_virge_core_writew(svga, addr, val);
    else
        svga_writew_linear(addr, val, priv);
}

static void
s3_virge_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    s3_virge_cpu_vram_sync((virge_t *) svga->priv);
    if (((virge_t *) svga->priv)->core)
        s3_virge_core_writel(svga, addr, val);
    else
        svga_writel_linear(addr, val, priv);
}

/* The memory port controller registers: FIFO control, MIU control and the two timeout registers (DB019 and DB025
   section 21). They are stored and read back only, the memory arbitration they control is not emulated. The ViRGE/DX
   and GX keep them (booklet section 4), the ViRGE/GX2 and the ViRGE/MX don't have them. */
static bool
s3_virge_has_mem_port(const virge_t *virge)
{
    return virge->chip < S3_VIRGEGX2;
}

static void
s3_virge_mem_port_write(virge_t *virge, uint32_t addr, uint32_t val, uint32_t mask)
{
    uint32_t *reg = &virge->mem_port[(addr >> 2) & 3];

    if (!s3_virge_has_mem_port(virge))
        return;

    /* ViRGE/DX & GX: MM8204 bit 31 starts an SGRAM mode programming cycle and clears itself after it. */
    if ((virge->chip == S3_VIRGEDX) && (reg == &virge->mem_port[1]))
        val &= 0x7fffffff;
    *reg = (*reg & ~mask) | (val & mask);
}

static uint8_t
s3_virge_mmio_read(uint32_t addr, void *priv)
{
    virge_t *virge = (virge_t *) priv;
    uint8_t  ret;

    /* Add wait states for MMIO reads to prevent excessive polling */
    cycles -= video_timing_get(&virge->svga.timing)->read_b;

    switch (addr & 0xffff) {
        case 0x8200 ... 0x820f:
            if (!s3_virge_has_mem_port(virge))
                break;
            return virge->mem_port[(addr >> 2) & 3] >> ((addr & 3) << 3);

        case 0x8504:
            if (!virge->virge_busy)
                wake_fifo_thread(virge);

            ret = virge->subsys_stat;
            return ret;
        case 0x8505:
            ret = 0xc0;
            if (s3_virge_status_busy(virge))
                ret |= 0x10;
            else
                ret |= 0x30;

            if (!virge->virge_busy)
                wake_fifo_thread(virge);
            return ret;

        case 0x850c:
            ret = virge->advfunc_cntl & 0x3f;
            ret |= virge->fifo_slots_num << 6;
            ret &= 0xff;
            return ret;
        case 0x850d:
            ret = virge->fifo_slots_num >> 2;
            return ret;

        case 0x83b0 ... 0x83df:
            return s3_virge_in(addr & 0x3ff, priv);

        case 0x859c:
            return virge->cmd_dma;

        case 0xff20:
        case 0xff21:
            ret = s3_virge_serialport_ddc_read(virge, virge->serialport);
            return ret;

        case 0xff00 ... 0xff1f:
        case 0xff24 ... 0xff5f:
            return s3_virge_lpb_read(virge, addr & 0xfffc) >> ((addr & 3) << 3);
    }
    return 0xff;
}

static uint16_t
s3_virge_mmio_read_w(uint32_t addr, void *priv)
{
    virge_t *virge = (virge_t *) priv;
    uint16_t ret;

    /* Add wait states for MMIO reads to prevent excessive polling */
    cycles -= video_timing_get(&virge->svga.timing)->read_w;

    switch (addr & 0xfffe) {
        case 0x8504:
            ret = 0xc000;
            if (s3_virge_status_busy(virge))
                ret |= 0x1000;
            else
                ret |= 0x3000;

            ret |= virge->subsys_stat;
            if (!virge->virge_busy)
                wake_fifo_thread(virge);
            return ret;

        case 0x850c:
            ret = virge->advfunc_cntl & 0x3f;
            ret |= virge->fifo_slots_num << 6;
            return ret;

        case 0x859c:
            return virge->cmd_dma;

        default:
            return s3_virge_mmio_read(addr, priv) | (s3_virge_mmio_read(addr + 1, priv) << 8);
    }
    return 0xffff;
}

static uint32_t
s3_virge_mmio_read_l(uint32_t addr, void *priv)
{
    virge_t *virge = (virge_t *) priv;
    uint32_t ret   = 0xffffffff;

    /* Add wait states for MMIO reads to prevent excessive polling */
    cycles -= video_timing_get(&virge->svga.timing)->read_l;

    switch (addr & 0xfffc) {
        case 0x8180:
            ret = virge->streams.pri_ctrl;
            break;
        case 0x8184:
            ret = virge->streams.chroma_ctrl;
            break;
        case 0x8190:
            ret = virge->streams.sec_ctrl;
            break;
        case 0x8194:
            ret = virge->streams.chroma_upper_bound;
            break;
        case 0x8198:
            ret = virge->streams.sec_filter;
            break;
        case 0x81a0:
            ret = virge->streams.blend_ctrl;
            break;
        case 0x81c0:
            ret = virge->streams.pri_fb0;
            break;
        case 0x81c4:
            ret = virge->streams.pri_fb1;
            break;
        case 0x81c8:
            ret = virge->streams.pri_stride;
            break;
        case 0x81cc:
            ret = virge->streams.buffer_ctrl;
            break;
        case 0x81d0:
            ret = virge->streams.sec_fb0;
            break;
        case 0x81d4:
            ret = virge->streams.sec_fb1;
            break;
        case 0x81d8:
            ret = virge->streams.sec_stride;
            break;
        case 0x81dc:
            ret = virge->streams.overlay_ctrl;
            break;
        case 0x81e0:
            ret = virge->streams.k1_vert_scale;
            break;
        case 0x81e4:
            ret = virge->streams.k2_vert_scale;
            break;
        case 0x81e8:
            ret = virge->streams.dda_vert_accumulator;
            break;
        case 0x81ec:
            ret = virge->streams.fifo_ctrl;
            break;
        case 0x81f0:
            ret = virge->streams.pri_start;
            break;
        case 0x81f4:
            ret = virge->streams.pri_size;
            break;
        case 0x81f8:
            ret = virge->streams.sec_start;
            break;
        case 0x81fc:
            ret = virge->streams.sec_size;
            break;

        case 0x8200 ... 0x820f:
            if (s3_virge_has_mem_port(virge))
                ret = virge->mem_port[(addr >> 2) & 3];
            break;

        case 0x8504:
            ret = 0x0000c000;
            if (s3_virge_status_busy(virge))
                ret |= 0x00001000;
            else
                ret |= 0x00003000;

            ret |= virge->subsys_stat;
            if (!virge->virge_busy)
                wake_fifo_thread(virge);
            break;

        case 0x850c:
            ret = virge->advfunc_cntl & 0x3f;
            ret |= virge->fifo_slots_num << 6;
            break;

        case 0x8590:
            ret = virge->cmd_dma_base;
            break;
        case 0x8594:
            ret = virge->cmd_dma_write_ptr_reg;
            break;
        case 0x8598:
            ret = virge->cmd_dma_read_ptr_reg;
            if (ret > virge->cmd_dma_write_ptr_reg)
                ret = virge->cmd_dma_write_ptr_reg;
            break;
        case 0x859c:
            ret = 0; /*To prevent DMA overflows.*/
            break;

        case 0xff00 ... 0xff1f:
        case 0xff24 ... 0xff5f:
            ret = s3_virge_lpb_read(virge, addr & 0xfffc);
            break;

        case 0xa4d4:
        case 0xa8d4:
        case 0xacd4:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.src_base;
            break;
        case 0xa4d8:
        case 0xa8d8:
        case 0xacd8:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.dest_base;
            break;
        case 0xa4dc:
        case 0xa8dc:
        case 0xacdc:
            s3_virge_wait_fifo_idle(virge);
            ret = (virge->s3d.clip_l << 16) | virge->s3d.clip_r;
            break;
        case 0xa4e0:
        case 0xa8e0:
        case 0xace0:
            s3_virge_wait_fifo_idle(virge);
            ret = (virge->s3d.clip_t << 16) | virge->s3d.clip_b;
            break;
        case 0xa4e4:
        case 0xa8e4:
        case 0xace4:
            s3_virge_wait_fifo_idle(virge);
            ret = (virge->s3d.dest_str << 16) | virge->s3d.src_str;
            break;
        case 0xa4e8:
        case 0xace8:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.mono_pat_0;
            break;
        case 0xa4ec:
        case 0xacec:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.mono_pat_1;
            break;
        case 0xa4f0:
        case 0xacf0:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.pat_bg_clr;
            break;
        case 0xa4f4:
        case 0xa8f4:
        case 0xacf4:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.pat_fg_clr;
            break;
        case 0xa4f8:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.src_bg_clr;
            break;
        case 0xa4fc:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.src_fg_clr;
            break;
        case 0xa500:
        case 0xa900:
        case 0xad00:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.cmd_set;
            break;
        case 0xa504:
            s3_virge_wait_fifo_idle(virge);
            ret = (virge->s3d.r_width << 16) | virge->s3d.r_height;
            break;
        case 0xa508:
            s3_virge_wait_fifo_idle(virge);
            ret = (virge->s3d.rsrc_x << 16) | virge->s3d.rsrc_y;
            break;
        case 0xa50c:
            s3_virge_wait_fifo_idle(virge);
            ret = (virge->s3d.rdest_x << 16) | virge->s3d.rdest_y;
            break;
        case 0xa96c:
            s3_virge_wait_fifo_idle(virge);
            ret = (virge->s3d.lxend0 << 16) | virge->s3d.lxend1;
            break;
        case 0xa970:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.ldx;
            break;
        case 0xa974:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.lxstart;
            break;
        case 0xa978:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.lystart;
            break;
        case 0xa97c:
            s3_virge_wait_fifo_idle(virge);
            ret = (virge->s3d.line_dir << 31) | virge->s3d.lycnt;
            break;
        case 0xad68:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.prdx;
            break;
        case 0xad6c:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.prxstart;
            break;
        case 0xad70:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.pldx;
            break;
        case 0xad74:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.plxstart;
            break;
        case 0xad78:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.pystart;
            break;
        case 0xad7c:
            s3_virge_wait_fifo_idle(virge);
            ret = virge->s3d.pycnt;
            break;

        default:
            ret = s3_virge_mmio_read_w(addr, priv) | (s3_virge_mmio_read_w(addr + 2, priv) << 16);
            break;
    }

    // pclog("MMIO ReadL=%04x, ret=%08x.\n", addr & 0xfffc, ret);
    return ret;
}

static void
s3_virge_mmio_write_fifo_l(virge_t *virge, uint32_t addr, uint32_t val)
{
    switch (addr) {
        case 0xa000 ... 0xa1fc:
            {
                int      x = addr & 4;
                int      y = (addr >> 3) & 7;
                int      color;
                int      byte;
                uint32_t newaddr                    = addr;
                virge->s3d.pattern_8[y * 8 + x]     = val & 0xff;
                virge->s3d.pattern_8[y * 8 + x + 1] = val >> 8;
                virge->s3d.pattern_8[y * 8 + x + 2] = val >> 16;
                virge->s3d.pattern_8[y * 8 + x + 3] = val >> 24;

                x                                    = (addr >> 1) & 6;
                y                                    = (addr >> 4) & 7;
                virge->s3d.pattern_16[y * 8 + x]     = val & 0xffff;
                virge->s3d.pattern_16[y * 8 + x + 1] = val >> 16;

                newaddr &= 0x00ff;
                for (uint8_t xx = 0; xx < 4; xx++) {
                    x     = ((newaddr + xx) / 3) % 8;
                    y     = ((newaddr + xx) / 24) % 8;
                    color = ((newaddr + xx) % 3) << 3;
                    byte  = (xx << 3);
                    virge->s3d.pattern_24[y * 8 + x] &= ~(0xff << color);
                    virge->s3d.pattern_24[y * 8 + x] |= ((val >> byte) & 0xff) << color;
                }

                x                                = (addr >> 2) & 7;
                y                                = (addr >> 5) & 7;
                virge->s3d.pattern_32[y * 8 + x] = val & 0xffffff;
            }
            break;

        /* A register used by several drawing commands is one register with an address per command, also
           between the 2D and the 3D commands (ViRGE and ViRGE/VX books p. 19-1). */
        case 0xa4d4:
        case 0xa8d4:
        case 0xacd4:
        case 0xb0d4:
        case 0xb4d4:
            virge->s3d.src_base   = val & ((virge->memory_size == 8) ? (val & 0x7ffff8) : (val & 0x3ffff8));
            virge->s3d_tri.z_base = virge->s3d.src_base;
            break;
        case 0xa4d8:
        case 0xa8d8:
        case 0xacd8:
        case 0xb0d8:
        case 0xb4d8:
            virge->s3d.dest_base     = val & ((virge->memory_size == 8) ? (val & 0x7ffff8) : (val & 0x3ffff8));
            virge->s3d_tri.dest_base = virge->s3d.dest_base;
            break;
        case 0xa4dc:
        case 0xa8dc:
        case 0xacdc:
        case 0xb0dc:
        case 0xb4dc:
            virge->s3d.clip_l     = (val >> 16) & 0x7ff;
            virge->s3d.clip_r     = val & 0x7ff;
            virge->s3d_tri.clip_l = virge->s3d.clip_l;
            virge->s3d_tri.clip_r = virge->s3d.clip_r;
            break;
        case 0xa4e0:
        case 0xa8e0:
        case 0xace0:
        case 0xb0e0:
        case 0xb4e0:
            virge->s3d.clip_t     = (val >> 16) & 0x7ff;
            virge->s3d.clip_b     = val & 0x7ff;
            virge->s3d_tri.clip_t = virge->s3d.clip_t;
            virge->s3d_tri.clip_b = virge->s3d.clip_b;
            break;
        case 0xa4e4:
        case 0xa8e4:
        case 0xace4:
        case 0xb0e4:
        case 0xb4e4:
            virge->s3d.dest_str     = (val >> 16) & 0xff8;
            virge->s3d.src_str      = val & 0xff8;
            virge->s3d_tri.dest_str = virge->s3d.dest_str;
            virge->s3d_tri.tex_str  = virge->s3d.src_str;
            break;
        case 0xa4e8:
        case 0xace8:
        case 0xb0e8:
        case 0xb4e8:
            virge->s3d.mono_pat_0 = val;
            virge->s3d_tri.z_str  = val & 0xff8;
            break;
        case 0xa4ec:
        case 0xacec:
        case 0xb4ec:
            virge->s3d.mono_pat_1   = val;
            virge->s3d_tri.tex_base = val & ((virge->memory_size == 8) ? (val & 0x7ffff8) : (val & 0x3ffff8));
            break;
        case 0xa4f0:
        case 0xacf0:
        case 0xb4f0:
            virge->s3d.pat_bg_clr      = val;
            virge->s3d_tri.tex_bdr_clr = val & 0xffffff;
            break;
        case 0xa4f4:
        case 0xa8f4:
        case 0xacf4:
        case 0xb0f4:
        case 0xb4f4:
            virge->s3d.pat_fg_clr = val;
            virge->s3d_tri.fog_b  = val & 0xff;
            virge->s3d_tri.fog_g  = (val >> 8) & 0xff;
            virge->s3d_tri.fog_r  = (val >> 16) & 0xff;
            break;
        case 0xa4f8:
        case 0xb4f8:
            virge->s3d.src_bg_clr = val;
            virge->s3d_tri.color0 = val & 0xffffff;
            break;
        case 0xa4fc:
        case 0xb4fc:
            virge->s3d.src_fg_clr = val;
            virge->s3d_tri.color1 = val & 0xffffff;
            break;
        case 0xa500:
        case 0xa900:
        case 0xad00:
            virge->s3d.cmd_set = val;
            if (!(val & CMD_SET_AE))
                s3_virge_bitblt(virge, -1, 0);
            break;
        case 0xa504:
            virge->s3d.r_width  = (val >> 16) & 0x7ff;
            virge->s3d.r_height = val & 0x7ff;
            break;
        case 0xa508:
            virge->s3d.rsrc_x = (val >> 16) & 0x7ff;
            virge->s3d.rsrc_y = val & 0x7ff;
            break;
        case 0xa50c:
            virge->s3d.rdest_x = (val >> 16) & 0x7ff;
            virge->s3d.rdest_y = val & 0x7ff;
            if (virge->s3d.cmd_set & CMD_SET_AE)
                s3_virge_bitblt(virge, -1, 0);
            break;
        case 0xa96c:
            virge->s3d.lxend0 = (val >> 16) & 0x7ff;
            virge->s3d.lxend1 = val & 0x7ff;
            break;
        case 0xa970:
            virge->s3d.ldx = (int32_t) val;
            break;
        case 0xa974:
            virge->s3d.lxstart = val;
            break;
        case 0xa978:
            virge->s3d.lystart = val & 0x7ff;
            break;
        case 0xa97c:
            virge->s3d.lycnt    = val & 0x7ff;
            virge->s3d.line_dir = val >> 31;
            if (virge->s3d.cmd_set & CMD_SET_AE)
                s3_virge_bitblt(virge, -1, 0);
            break;

        case 0xad68:
            virge->s3d.prdx = val;
            break;
        case 0xad6c:
            virge->s3d.prxstart = val;
            break;
        case 0xad70:
            virge->s3d.pldx = val;
            break;
        case 0xad74:
            virge->s3d.plxstart = val;
            break;
        case 0xad78:
            virge->s3d.pystart = val & 0x7ff;
            break;
        case 0xad7c:
            virge->s3d.pycnt = val & 0x300007ff;
            if (virge->s3d.cmd_set & CMD_SET_AE)
                s3_virge_bitblt(virge, -1, 0);
            break;

        case 0xb100:
        case 0xb500:
            virge->s3d_tri.cmd_set = val;
            if (!(val & CMD_SET_AE))
                queue_triangle(virge);
            break;
        case 0xb504:
            virge->s3d_tri.tbv = val & 0xfffff;
            virge->s3d_tri.l0  = val >> 22;
            break;
        case 0xb508:
            virge->s3d_tri.tbu = val & 0xfffff;
            /* The ViRGE/DX and later power on compatible with the ViRGE. Bit 31 selects their own mode
               (ViRGE/DX and GX booklet p. 3-7). */
            virge->s3d_tri.extended = (virge->chip >= S3_VIRGEDX) && (val >> 31);
            virge->s3d_tri.log_d    = virge->s3d_tri.extended ? ((val >> 29) & 3) : 0;
            break;
        case 0xb50c:
            virge->s3d_tri.TdWdX = val;
            break;
        case 0xb510:
            virge->s3d_tri.TdWdY = val;
            break;
        case 0xb514:
            virge->s3d_tri.tws = val;
            break;
        case 0xb518:
            virge->s3d_tri.TdDdX = val;
            break;
        case 0xb51c:
            virge->s3d_tri.TdVdX = val;
            break;
        case 0xb520:
            virge->s3d_tri.TdUdX = val;
            break;
        case 0xb524:
            virge->s3d_tri.TdDdY = val;
            break;
        case 0xb528:
            virge->s3d_tri.TdVdY = val;
            break;
        case 0xb52c:
            virge->s3d_tri.TdUdY = val;
            break;
        case 0xb530:
            virge->s3d_tri.tds = val;
            break;
        case 0xb534:
            virge->s3d_tri.tvs = val;
            break;
        case 0xb538:
            virge->s3d_tri.tus = val;
            break;
        case 0xb53c:
            virge->s3d_tri.TdGdX = val >> 16;
            virge->s3d_tri.TdBdX = val & 0xffff;
            break;
        case 0xb540:
            virge->s3d_tri.TdAdX = val >> 16;
            virge->s3d_tri.TdRdX = val & 0xffff;
            break;
        case 0xb144:
        case 0xb544:
            virge->s3d_tri.TdGdY = val >> 16;
            virge->s3d_tri.TdBdY = val & 0xffff;
            break;
        case 0xb148:
        case 0xb548:
            virge->s3d_tri.TdAdY = val >> 16;
            virge->s3d_tri.TdRdY = val & 0xffff;
            break;
        case 0xb14c:
        case 0xb54c:
            virge->s3d_tri.tgs = (val >> 16) & 0xffff;
            virge->s3d_tri.tbs = val & 0xffff;
            break;
        case 0xb150:
        case 0xb550:
            virge->s3d_tri.tas = (val >> 16) & 0xffff;
            virge->s3d_tri.trs = val & 0xffff;
            break;

        case 0xb554:
            virge->s3d_tri.TdZdX = val;
            break;
        case 0xb158:
        case 0xb558:
            virge->s3d_tri.TdZdY = val;
            break;
        case 0xb15c:
        case 0xb55c:
            virge->s3d_tri.tzs = val;
            break;
        case 0xb560:
            virge->s3d_tri.TdXdY12 = val;
            break;
        case 0xb564:
            virge->s3d_tri.txend12 = val;
            break;
        case 0xb568:
            virge->s3d_tri.TdXdY01 = val;
            break;
        case 0xb56c:
            virge->s3d_tri.txend01 = val;
            break;
        case 0xb170:
        case 0xb570:
            virge->s3d_tri.TdXdY02 = val;
            break;
        case 0xb174:
        case 0xb574:
            virge->s3d_tri.txs = val;
            break;
        case 0xb178:
            virge->s3d_tri.tys = val & 0x7ff;
            break;
        case 0xb578:
            virge->s3d_tri.tys = val;
            break;
        case 0xb16c:
            virge->s3d_tri.lxend0 = (val >> 16) & 0x7ff;
            virge->s3d_tri.lxend1 = val & 0x7ff;
            break;
        case 0xb17c:
            virge->s3d_tri.ty01 = val & 0x7ff;
            virge->s3d_tri.ty12 = 0;
            virge->s3d_tri.tlr  = val >> 31;
            if (virge->s3d_tri.cmd_set & CMD_SET_AE)
                queue_triangle(virge);
            break;
        case 0xb57c:
            virge->s3d_tri.ty01 = (val >> 16) & 0x7ff;
            virge->s3d_tri.ty12 = val & 0x7ff;
            virge->s3d_tri.tlr  = val >> 31;
            if (virge->s3d_tri.cmd_set & CMD_SET_AE)
                queue_triangle(virge);
            break;
    }
}

/* The engine reset, on the FIFO thread. The registers keep their values: what the reset does to them is not in
   the books. */
static void
s3_virge_engine_reset_fifo(virge_t *virge)
{
    virge->fifo_read_idx = virge->fifo_write_idx;
    if (virge->gpu)
        s3d_gpu_drop(virge); /* The GPU lane's batch, not drawn yet. */
    s3d_finish(virge); /* The lanes skip what they have left. */
    virge->s3d.h               = 0;
    virge->s3d.data_left_count = 0;
    virge->s3d.data_skip       = 0;
    virge->host_data_wait      = 0;
    virge->engine_reset        = 0;
}

static void
fifo_thread(void *param)
{
    virge_t *virge = (virge_t *) param;

    while (virge->fifo_thread_run) {
        int timed_out;

        thread_set_event(virge->fifo_not_full_event);
        /* Beige: with a GPU batch waiting, wake after a millisecond to shade it */
        timed_out = thread_wait_event(virge->wake_fifo_thread, s3d_gpu_pending(virge) ? 1 : -1);
        thread_reset_event(virge->wake_fifo_thread);
        if (timed_out && FIFO_EMPTY && !virge->engine_reset) {
            if (virge->gpu)
                s3d_gpu_idle(virge, 1);
            continue;
        }
        virge->virge_busy = 1;
        while (!FIFO_EMPTY && !virge->engine_reset) {
            fifo_entry_t *fifo = &virge->fifo[virge->fifo_read_idx & FIFO_MASK];
            uint32_t      val  = fifo->val;

            switch (fifo->addr_type & FIFO_TYPE) {
                case FIFO_WRITE_BYTE:
                    if (((fifo->addr_type & FIFO_ADDR) & 0xffff) < 0x8000)
                        s3_virge_bitblt(virge, 8, val);
                    break;
                case FIFO_WRITE_WORD:
                    if (((fifo->addr_type & FIFO_ADDR) & 0xfffe) < 0x8000) {
                        if (virge->s3d.cmd_set & CMD_SET_MS)
                            s3_virge_bitblt(virge, 16, ((val >> 8) | (val << 8)) << 16);
                        else
                            s3_virge_bitblt(virge, 16, val);
                    }
                    break;
                case FIFO_WRITE_DWORD:
                    if (((fifo->addr_type & FIFO_ADDR) & 0xfffc) < 0x8000) {
                        if (virge->s3d.cmd_set & CMD_SET_MS)
                            s3_virge_bitblt(virge, 32,
                                            ((val & 0xff000000) >> 24) | ((val & 0x00ff0000) >> 8) |
                                            ((val & 0x0000ff00) << 8) | ((val & 0x000000ff) << 24));
                        else
                            s3_virge_bitblt(virge, 32, val);
                    } else
                        s3_virge_mmio_write_fifo_l(virge, (fifo->addr_type & FIFO_ADDR) & 0xfffc, val);
                    break;
            }

            /* Scrub the slot before freeing it: once fifo_read_idx moves,
               s3_virge_queue() may refill it. On x86 ATOMIC_INT is a plain
               volatile, so only the fence keeps the store ahead of the increment. */
            fifo->addr_type = FIFO_INVALID;
            atomic_thread_fence(memory_order_release);
            virge->fifo_read_idx++;

            if (FIFO_ENTRIES > 0xe000)
                thread_set_event(virge->fifo_not_full_event);
        }
        if (virge->engine_reset)
            s3_virge_engine_reset_fifo(virge);
        s3d_wake_pending_flush(virge);
        if (virge->gpu)
            s3d_gpu_idle(virge, 0);
        virge->virge_busy = 0;
        virge->subsys_stat |= (INT_FIFO_EMP | INT_3DF_EMP);
        if (virge->cmd_dma)
            virge->subsys_stat |= (INT_HOST_DONE | INT_CMD_DONE);

        virge->irq_pending++;
    }
}

static void
s3_virge_queue(virge_t *virge, uint32_t addr, uint32_t val, uint32_t type)
{
    fifo_entry_t *fifo  = &virge->fifo[virge->fifo_write_idx & FIFO_MASK];
    int           limit = 0;

    if (type == FIFO_WRITE_DWORD) {
        switch (addr & 0xfffc) {
            case 0xa500:
                if (val & CMD_SET_AE)
                    limit = 1;
                break;
            default:
                break;
        }
    }

    /* Wait in a loop: the FIFO thread signals fifo_not_full_event per entry
       it frees near the full mark, so a signal can land after the reset below
       and end the wait with the queue still full. */
    if (limit) {
        while (FIFO_ENTRIES >= 16) {
            thread_reset_event(virge->fifo_not_full_event);
            if (FIFO_ENTRIES >= 16)
                thread_wait_event(virge->fifo_not_full_event, -1); /*Wait for room in ringbuffer*/
        }
    } else {
        while (FIFO_FULL) {
            thread_reset_event(virge->fifo_not_full_event);
            if (FIFO_FULL)
                thread_wait_event(virge->fifo_not_full_event, -1); /*Wait for room in ringbuffer*/
        }
    }

    fifo->val       = val;
    fifo->addr_type = (addr & FIFO_ADDR) | type;

    virge->fifo_write_idx++;

    if (FIFO_ENTRIES > 0xe000)
        wake_fifo_thread(virge);
    if (FIFO_ENTRIES > 0xe000 || FIFO_ENTRIES < 8)
        wake_fifo_thread(virge);
}

/* A run of dwords to the image transfer port, queued as the single writes
   would queue them: the same entries in the same order, published in chunks
   of what the queue has room for. */
static uint32_t
s3_virge_mmio_write_l_run(uint32_t addr, const uint32_t *src, uint32_t n, void *priv)
{
    virge_t *virge = (virge_t *) priv;
    uint32_t done  = 0;

    if (((addr & 0xffff) >= 0x8000) || (((addr & 0xffff) + (n << 2)) > 0x8000))
        return 0;

    while (done < n) {
        uint32_t widx;
        uint32_t k;

        while (FIFO_FULL) {
            thread_reset_event(virge->fifo_not_full_event);
            if (FIFO_FULL)
                thread_wait_event(virge->fifo_not_full_event, -1); /*Wait for room in ringbuffer*/
        }

        widx = virge->fifo_write_idx;
        k    = FIFO_SIZE - FIFO_ENTRIES;
        if (k > (n - done))
            k = n - done;
        for (uint32_t i = 0; i < k; i++) {
            fifo_entry_t *fifo = &virge->fifo[(widx + i) & FIFO_MASK];

            fifo->val       = src[done + i];
            fifo->addr_type = ((addr + ((done + i) << 2)) & FIFO_ADDR) | FIFO_WRITE_DWORD;
        }
        atomic_thread_fence(memory_order_release);
        virge->fifo_write_idx += k;
        done += k;

        /* Always wake after publishing: while the chunk was being filled
           the FIFO thread may have emptied the queue and gone to sleep, so
           the count seen before the chunk says nothing about whether it is
           awake now, and the counts the single writes test may never be
           seen. This covers every wake the single writes would make. */
        wake_fifo_thread(virge);
    }

    return n;
}

static void
s3_virge_mmio_write(uint32_t addr, uint8_t val, void *priv)
{
    virge_t *virge = (virge_t *) priv;

    if ((addr & 0xffff) < 0x8000)
        s3_virge_queue(virge, addr, val, FIFO_WRITE_BYTE);
    else {
        switch (addr & 0xffff) {
            default:
            case 0x83b0 ... 0x83df:
                s3_virge_out(addr & 0x3ff, val, priv);
                break;

            case 0x8200 ... 0x820f:
                {
                    const int sh = (addr & 3) << 3;

                    s3_virge_mem_port_write(virge, addr, (uint32_t) val << sh, 0xffu << sh);
                }
                break;

            case 0x8504:
                virge->subsys_stat &= ~val;
                s3_virge_update_irqs(virge);
                break;
            case 0x8505:
                s3_virge_subsys_cntl_write(virge, val);
                s3_virge_update_irqs(virge);
                break;

            case 0xff20:
                s3_virge_serialport_ddc_write(virge, &virge->serialport, val);
                break;

            case 0xff00 ... 0xff1f:
            case 0xff24 ... 0xff5f:
                {
                    const int      sh  = (addr & 3) << 3;
                    const uint32_t old = s3_virge_lpb_read(virge, addr & 0xfffc);

                    s3_virge_lpb_write(virge, addr & 0xfffc, (old & ~(0xffu << sh)) | ((uint32_t) val << sh), 0xffu << sh);
                }
                break;
        }
    }
}

static void
s3_virge_mmio_write_w(uint32_t addr, uint16_t val, void *priv)
{
    virge_t *virge = (virge_t *) priv;

    if ((addr & 0xfffe) < 0x8000)
        s3_virge_queue(virge, addr, val, FIFO_WRITE_WORD);
    else {
        switch (addr & 0xfffe) {
            default:
            case 0x83d4:
                s3_virge_mmio_write(addr, val, priv);
                s3_virge_mmio_write(addr + 1, val >> 8, priv);
                break;

            case 0xff20:
                s3_virge_mmio_write(addr, val, priv);
                break;
        }
    }
}

/* Signed register field of the given width in the low bits of val. */
static int
s3_virge_sfield(uint32_t val, int bits)
{
    const uint32_t sign = 1u << (bits - 1);

    return (int) ((val & ((sign << 1) - 1)) ^ sign) - (int) sign;
}

static void
s3_virge_mmio_write_l(uint32_t addr, uint32_t val, void *priv)
{
    virge_t *virge = (virge_t *) priv;
    svga_t  *svga  = &virge->svga;
    /* The ViRGE/VX scaling fields are one bit wider than the ViRGE's, GX2's and MX's (DB025 vs DB019), except
       K2 vertical: DB025 gives it 13 bits, but a real VX ignores bit 12 and S3's Windows 98 driver writes
       it as a 12-bit value. */
    const int wide = (virge->chip == S3_VIRGEVX);

    if ((addr & 0xfffc) < 0x8000)
        s3_virge_queue(virge, addr, val, FIFO_WRITE_DWORD);
    else if ((addr & 0xe000) == 0xa000)
        s3_virge_queue(virge, addr, val, FIFO_WRITE_DWORD);
    else {
        switch (addr & 0xfffc) {
            case 0x8180:
                virge->streams.pri_ctrl = val;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x8184:
                virge->streams.chroma_ctrl = val;
                if (virge->chip >= S3_VIRGEGX2) {
                    /* The keying mode (bits 30-29) also decides whether the secondary stream is shown. */
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                }
                break;
            case 0x8190:
                virge->streams.sec_ctrl              = val;
                virge->streams.dda_horiz_accumulator = s3_virge_sfield(val, wide ? 13 : 12);

                virge->streams.sdif = (val >> 24) & 7;
                break;
            case 0x8194:
                virge->streams.chroma_upper_bound = val;
                break;
            case 0x8198:
                virge->streams.sec_filter     = val;
                virge->streams.k1_horiz_scale = s3_virge_sfield(val, wide ? 12 : 11);
                virge->streams.k2_horiz_scale = s3_virge_sfield(val >> 16, wide ? 12 : 11);

                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81a0:
                virge->streams.blend_ctrl = val;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81c0:
                virge->streams.pri_fb0 = val & ((virge->memory_size == 8) ?
                                                (val & 0x7fffff) : (val & 0x3fffff));
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81c4:
                virge->streams.pri_fb1 = ((virge->memory_size == 8) ?
                                          (val & 0x7fffff) : (val & 0x3fffff));
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81c8:
                virge->streams.pri_stride = val & 0xfff;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81cc:
                /* Beige: bit 4 (the LPB input buffer) takes effect at once, or
                   with bit 5 at the end of the next LPB frame */
                if ((val & 0x20) && virge->lpb) {
                    virge->lpb->r.pending_sel = 1 + ((val >> 4) & 1);
                    val = (val & ~0x10) | (virge->streams.buffer_ctrl & 0x10);
                }
                virge->streams.buffer_ctrl = val;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;

            case 0xff00 ... 0xff1f:
            case 0xff24 ... 0xff5f:
                s3_virge_lpb_write(virge, addr & 0xfffc, val, 0xffffffff);
                break;
            case 0x81d0:
                virge->streams.sec_fb0 = ((virge->memory_size == 8) ?
                                          (val & 0x7fffff) : (val & 0x3fffff));
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81d4:
                virge->streams.sec_fb1 = ((virge->memory_size == 8) ?
                                          (val & 0x7fffff) : (val & 0x3fffff));
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81d8:
                virge->streams.sec_stride = val & 0xfff;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81dc:
                virge->streams.overlay_ctrl = val;
                break;
            case 0x81e0:
                virge->streams.k1_vert_scale = s3_virge_sfield(val, wide ? 12 : 11);
                break;
            case 0x81e4:
                virge->streams.k2_vert_scale = s3_virge_sfield(val, wide ? 12 : 11);
                break;
            case 0x81e8:
                virge->streams.dda_vert_accumulator = s3_virge_sfield(val, wide ? 13 : 12);
                virge->streams.evf                  = !!(val & 0x8000);

                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81ec:
                virge->streams.fifo_ctrl = val;
                break;
            case 0x81f0:
                virge->streams.pri_start = val;
                virge->streams.pri_x     = (val >> 16) & 0x7ff;
                virge->streams.pri_y     = val & 0x7ff;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81f4:
                virge->streams.pri_size = val;
                virge->streams.pri_w    = (val >> 16) & 0x7ff;
                virge->streams.pri_h    = val & 0x7ff;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81f8:
                virge->streams.sec_start = val;
                virge->streams.sec_x     = (val >> 16) & 0x7ff;
                virge->streams.sec_y     = val & 0x7ff;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;
            case 0x81fc:
                virge->streams.sec_size = val;
                virge->streams.sec_w    = (val >> 16) & 0x7ff;
                virge->streams.sec_h    = val & 0x7ff;
                svga_recalctimings(svga);
                s3_virge_fullchange((virge_t *) svga->priv);
                break;

            case 0x8200 ... 0x820f:
                s3_virge_mem_port_write(virge, addr, val, 0xffffffff);
                break;

            case 0x8504:
                virge->subsys_stat &= ~(val & 0xff);
                s3_virge_subsys_cntl_write(virge, val >> 8);
                s3_virge_update_irqs(virge);
                break;

            case 0x850c:
                virge->advfunc_cntl = val & 0xff;
                s3_virge_updatemapping(virge);
                break;

            case 0x8590:
                virge->cmd_dma_base          = val;
                virge->cmd_dma_buf_size      = (val & 2) ? 0x10000 : 0x1000;
                virge->cmd_dma_buf_size_mask = virge->cmd_dma_buf_size - 1;
                virge->cmd_base_addr         = (val & 2) ? (val & 0xffff0000) : (val & 0xfffff000);
                break;

            case 0x8594:
                virge->cmd_dma_write_ptr_update = val & (1 << 16);
                if (virge->cmd_dma_write_ptr_update) {
                    virge->cmd_dma_write_ptr_reg = (virge->cmd_dma_buf_size == 0x10000) ? (val & 0xffff) : (val & 0xfff);
                    virge->dma_dbl_words         = 0;
                    virge->dma_data_type         = 0;
                    virge->dma_val               = 0;
                    if (virge->cmd_dma) {
                        while (virge->cmd_dma_read_ptr_reg != virge->cmd_dma_write_ptr_reg) {
                            virge->cmd_dma_write_ptr_update = 0;
                            dma_bm_read(virge->cmd_base_addr + virge->cmd_dma_read_ptr_reg, (uint8_t *) &virge->dma_val, 4, 4);
                            if (!virge->dma_dbl_words) {
                                virge->dma_dbl_words = (virge->dma_val & 0xffff);
                                virge->dma_data_type = !!(virge->dma_val & (1 << 31));
                                if (virge->dma_data_type)
                                    virge->dma_mmio_addr = 0;
                                else
                                    virge->dma_mmio_addr = ((virge->dma_val >> 16) << 2) & 0xfffc;
                            } else {
                                s3_virge_mmio_write_l(virge->dma_mmio_addr, virge->dma_val, virge);
                                virge->dma_dbl_words--;
                                virge->dma_mmio_addr = (virge->dma_mmio_addr + 4) & 0xfffc;
                            }
                            virge->cmd_dma_read_ptr_reg = (virge->cmd_dma_read_ptr_reg + 4) & (virge->cmd_dma_buf_size_mask - 3);
                        }
                    }
                }
                break;

            case 0x8598:
                virge->cmd_dma_read_ptr_reg = (virge->cmd_dma_buf_size == 0x10000) ? (val & 0xffff) : (val & 0xfff);
                break;

            case 0x859c:
                virge->cmd_dma               = val & 1;
                virge->cmd_dma_write_ptr_reg = 0;
                virge->cmd_dma_read_ptr_reg  = 0;
                break;

            case 0xff20:
                s3_virge_mmio_write(addr, val, priv);
                break;
        }
    }
}

#define READ(addr, val)                                                          \
    do {                                                                         \
        switch (bpp) {                                                           \
            case 0: /*8 bpp*/                                                    \
                val = vram[addr & virge->vram_mask];                             \
                break;                                                           \
            case 1: /*16 bpp*/                                                   \
                val = *(uint16_t *) &vram[addr & virge->vram_mask];              \
                break;                                                           \
            case 2: /*24 bpp*/                                                   \
                val = (*(uint32_t *) &vram[addr & virge->vram_mask]) & 0xffffff; \
                break;                                                           \
        }                                                                        \
    } while (0)

#define Z_READ(addr) *(uint16_t *) &vram[addr & virge->vram_mask]

#define Z_WRITE(addr, val) *(uint16_t *) &vram[addr & virge->vram_mask] = val

#define CLIP(x, y)                                             \
    do {                                                       \
        if ((virge->s3d.cmd_set & CMD_SET_HC) &&               \
            (x < virge->s3d.clip_l || x > virge->s3d.clip_r || \
             y < virge->s3d.clip_t || y > virge->s3d.clip_b))  \
             update = 0;                                       \
        if (!(virge->s3d.cmd_set & CMD_SET_DE))                \
             update = 0;                                       \
    } while (0)

#define CLIP_3D(x, y)                                                  \
    do {                                                               \
        if ((s3d_tri->cmd_set & CMD_SET_HC) && (x < s3d_tri->clip_l || \
            x > s3d_tri->clip_r || y < s3d_tri->clip_t ||              \
            y > s3d_tri->clip_b))                                      \
            update = 0;                                                \
        } while (0)

#define Z_CLIP(Zzb, Zs)                         \
    do {                                        \
        switch ((s3d_tri->cmd_set >> 20) & 7) { \
                case 0:                         \
                update = 0;                     \
                break;                          \
            case 1:                             \
                if (Zs <= Zzb)                  \
                    update = 0;                 \
                else                            \
                    Zzb = Zs;                   \
                break;                          \
            case 2:                             \
                if (Zs != Zzb)                  \
                    update = 0;                 \
                else                            \
                    Zzb = Zs;                   \
                break;                          \
            case 3:                             \
                if (Zs < Zzb)                   \
                    update = 0;                 \
                else                            \
                    Zzb = Zs;                   \
                break;                          \
            case 4:                             \
                if (Zs >= Zzb)                  \
                    update = 0;                 \
                else                            \
                    Zzb = Zs;                   \
                break;                          \
            case 5:                             \
                if (Zs == Zzb)                  \
                    update = 0;                 \
                else                            \
                    Zzb = Zs;                   \
                break;                          \
            case 6:                             \
                if (Zs > Zzb)                   \
                    update = 0;                 \
                else                            \
                    Zzb = Zs;                   \
                break;                          \
            case 7:                             \
                update = 1;                     \
                Zzb    = Zs;                    \
                break;                          \
        }                                       \
    } while (0)

#define ROPMIX(R, D, P, S, out)                    \
    {                                              \
        switch (R) {                               \
            case 0x00:                             \
                out = 0;                           \
                break;                             \
            case 0x01:                             \
                out = ~(D | (P | S));              \
                break;                             \
            case 0x02:                             \
                out = D & ~(P | S);                \
                break;                             \
            case 0x03:                             \
                out = ~(P | S);                    \
                break;                             \
            case 0x04:                             \
                out = S & ~(D | P);                \
                break;                             \
            case 0x05:                             \
                out = ~(D | P);                    \
                break;                             \
            case 0x06:                             \
                out = ~(P | ~(D ^ S));             \
                break;                             \
            case 0x07:                             \
                out = ~(P | (D & S));              \
                break;                             \
            case 0x08:                             \
                out = S & (D & ~P);                \
                break;                             \
            case 0x09:                             \
                out = ~(P | (D ^ S));              \
                break;                             \
            case 0x0a:                             \
                out = D & ~P;                      \
                break;                             \
            case 0x0b:                             \
                out = ~(P | (S & ~D));             \
                break;                             \
            case 0x0c:                             \
                out = S & ~P;                      \
                break;                             \
            case 0x0d:                             \
                out = ~(P | (D & ~S));             \
                break;                             \
            case 0x0e:                             \
                out = ~(P | ~(D | S));             \
                break;                             \
            case 0x0f:                             \
                out = ~P;                          \
                break;                             \
            case 0x10:                             \
                out = P & ~(D | S);                \
                break;                             \
            case 0x11:                             \
                out = ~(D | S);                    \
                break;                             \
            case 0x12:                             \
                out = ~(S | ~(D ^ P));             \
                break;                             \
            case 0x13:                             \
                out = ~(S | (D & P));              \
                break;                             \
            case 0x14:                             \
                out = ~(D | ~(P ^ S));             \
                break;                             \
            case 0x15:                             \
                out = ~(D | (P & S));              \
                break;                             \
            case 0x16:                             \
                out = P ^ (S ^ (D & ~(P & S)));    \
                break;                             \
            case 0x17:                             \
                out = ~(S ^ ((S ^ P) & (D ^ S)));  \
                break;                             \
            case 0x18:                             \
                out = (S ^ P) & (P ^ D);           \
                break;                             \
            case 0x19:                             \
                out = ~(S ^ (D & ~(P & S)));       \
                break;                             \
            case 0x1a:                             \
                out = P ^ (D | (S & P));           \
                break;                             \
            case 0x1b:                             \
                out = ~(S ^ (D & (P ^ S)));        \
                break;                             \
            case 0x1c:                             \
                out = P ^ (S | (D & P));           \
                break;                             \
            case 0x1d:                             \
                out = ~(D ^ (S & (P ^ D)));        \
                break;                             \
            case 0x1e:                             \
                out = P ^ (D | S);                 \
                break;                             \
            case 0x1f:                             \
                out = ~(P & (D | S));              \
                break;                             \
            case 0x20:                             \
                out = D & (P & ~S);                \
                break;                             \
            case 0x21:                             \
                out = ~(S | (D ^ P));              \
                break;                             \
            case 0x22:                             \
                out = D & ~S;                      \
                break;                             \
            case 0x23:                             \
                out = ~(S | (P & ~D));             \
                break;                             \
            case 0x24:                             \
                out = (S ^ P) & (D ^ S);           \
                break;                             \
            case 0x25:                             \
                out = ~(P ^ (D & ~(S & P)));       \
                break;                             \
            case 0x26:                             \
                out = S ^ (D | (P & S));           \
                break;                             \
            case 0x27:                             \
                out = S ^ (D | ~(P ^ S));          \
                break;                             \
            case 0x28:                             \
                out = D & (P ^ S);                 \
                break;                             \
            case 0x29:                             \
                out = ~(P ^ (S ^ (D | (P & S))));  \
                break;                             \
            case 0x2a:                             \
                out = D & ~(P & S);                \
                break;                             \
            case 0x2b:                             \
                out = ~(S ^ ((S ^ P) & (P ^ D)));  \
                break;                             \
            case 0x2c:                             \
                out = S ^ (P & (D | S));           \
                break;                             \
            case 0x2d:                             \
                out = P ^ (S | ~D);                \
                break;                             \
            case 0x2e:                             \
                out = P ^ (S | (D ^ P));           \
                break;                             \
            case 0x2f:                             \
                out = ~(P & (S | ~D));             \
                break;                             \
            case 0x30:                             \
                out = P & ~S;                      \
                break;                             \
            case 0x31:                             \
                out = ~(S | (D & ~P));             \
                break;                             \
            case 0x32:                             \
                out = S ^ (D | (P | S));           \
                break;                             \
            case 0x33:                             \
                out = ~S;                          \
                break;                             \
            case 0x34:                             \
                out = S ^ (P | (D & S));           \
                break;                             \
            case 0x35:                             \
                out = S ^ (P | ~(D ^ S));          \
                break;                             \
            case 0x36:                             \
                out = S ^ (D | P);                 \
                break;                             \
            case 0x37:                             \
                out = ~(S & (D | P));              \
                break;                             \
            case 0x38:                             \
                out = P ^ (S & (D | P));           \
                break;                             \
            case 0x39:                             \
                out = S ^ (P | ~D);                \
                break;                             \
            case 0x3a:                             \
                out = S ^ (P | (D ^ S));           \
                break;                             \
            case 0x3b:                             \
                out = ~(S & (P | ~D));             \
                break;                             \
            case 0x3c:                             \
                out = P ^ S;                       \
                break;                             \
            case 0x3d:                             \
                out = S ^ (P | ~(D | S));          \
                break;                             \
            case 0x3e:                             \
                out = S ^ (P | (D & ~S));          \
                break;                             \
            case 0x3f:                             \
                out = ~(P & S);                    \
                break;                             \
            case 0x40:                             \
                out = P & (S & ~D);                \
                break;                             \
            case 0x41:                             \
                out = ~(D | (P ^ S));              \
                break;                             \
            case 0x42:                             \
                out = (S ^ D) & (P ^ D);           \
                break;                             \
            case 0x43:                             \
                out = ~(S ^ (P & ~(D & S)));       \
                break;                             \
            case 0x44:                             \
                out = S & ~D;                      \
                break;                             \
            case 0x45:                             \
                out = ~(D | (P & ~S));             \
                break;                             \
            case 0x46:                             \
                out = D ^ (S | (P & D));           \
                break;                             \
            case 0x47:                             \
                out = ~(P ^ (S & (D ^ P)));        \
                break;                             \
            case 0x48:                             \
                out = S & (D ^ P);                 \
                break;                             \
            case 0x49:                             \
                out = ~(P ^ (D ^ (S | (P & D))));  \
                break;                             \
            case 0x4a:                             \
                out = D ^ (P & (S | D));           \
                break;                             \
            case 0x4b:                             \
                out = P ^ (D | ~S);                \
                break;                             \
            case 0x4c:                             \
                out = S & ~(D & P);                \
                break;                             \
            case 0x4d:                             \
                out = ~(S ^ ((S ^ P) | (D ^ S)));  \
                break;                             \
            case 0x4e:                             \
                out = P ^ (D | (S ^ P));           \
                break;                             \
            case 0x4f:                             \
                out = ~(P & (D | ~S));             \
                break;                             \
            case 0x50:                             \
                out = P & ~D;                      \
                break;                             \
            case 0x51:                             \
                out = ~(D | (S & ~P));             \
                break;                             \
            case 0x52:                             \
                out = D ^ (P | (S & D));           \
                break;                             \
            case 0x53:                             \
                out = ~(S ^ (P & (D ^ S)));        \
                break;                             \
            case 0x54:                             \
                out = ~(D | ~(P | S));             \
                break;                             \
            case 0x55:                             \
                out = ~D;                          \
                break;                             \
            case 0x56:                             \
                out = D ^ (P | S);                 \
                break;                             \
            case 0x57:                             \
                out = ~(D & (P | S));              \
                break;                             \
            case 0x58:                             \
                out = P ^ (D & (S | P));           \
                break;                             \
            case 0x59:                             \
                out = D ^ (P | ~S);                \
                break;                             \
            case 0x5a:                             \
                out = D ^ P;                       \
                break;                             \
            case 0x5b:                             \
                out = D ^ (P | ~(S | D));          \
                break;                             \
            case 0x5c:                             \
                out = D ^ (P | (S ^ D));           \
                break;                             \
            case 0x5d:                             \
                out = ~(D & (P | ~S));             \
                break;                             \
            case 0x5e:                             \
                out = D ^ (P | (S & ~D));          \
                break;                             \
            case 0x5f:                             \
                out = ~(D & P);                    \
                break;                             \
            case 0x60:                             \
                out = P & (D ^ S);                 \
                break;                             \
            case 0x61:                             \
                out = ~(D ^ (S ^ (P | (D & S))));  \
                break;                             \
            case 0x62:                             \
                out = D ^ (S & (P | D));           \
                break;                             \
            case 0x63:                             \
                out = S ^ (D | ~P);                \
                break;                             \
            case 0x64:                             \
                out = S ^ (D & (P | S));           \
                break;                             \
            case 0x65:                             \
                out = D ^ (S | ~P);                \
                break;                             \
            case 0x66:                             \
                out = D ^ S;                       \
                break;                             \
            case 0x67:                             \
                out = S ^ (D | ~(P | S));          \
                break;                             \
            case 0x68:                             \
                out = ~(D ^ (S ^ (P | ~(D | S)))); \
                break;                             \
            case 0x69:                             \
                out = ~(P ^ (D ^ S));              \
                break;                             \
            case 0x6a:                             \
                out = D ^ (P & S);                 \
                break;                             \
            case 0x6b:                             \
                out = ~(P ^ (S ^ (D & (P | S))));  \
                break;                             \
            case 0x6c:                             \
                out = S ^ (D & P);                 \
                break;                             \
            case 0x6d:                             \
                out = ~(P ^ (D ^ (S & (P | D))));  \
                break;                             \
            case 0x6e:                             \
                out = S ^ (D & (P | ~S));          \
                break;                             \
            case 0x6f:                             \
                out = ~(P & ~(D ^ S));             \
                break;                             \
            case 0x70:                             \
                out = P & ~(D & S);                \
                break;                             \
            case 0x71:                             \
                out = ~(S ^ ((S ^ D) & (P ^ D)));  \
                break;                             \
            case 0x72:                             \
                out = S ^ (D | (P ^ S));           \
                break;                             \
            case 0x73:                             \
                out = ~(S & (D | ~P));             \
                break;                             \
            case 0x74:                             \
                out = D ^ (S | (P ^ D));           \
                break;                             \
            case 0x75:                             \
                out = ~(D & (S | ~P));             \
                break;                             \
            case 0x76:                             \
                out = S ^ (D | (P & ~S));          \
                break;                             \
            case 0x77:                             \
                out = ~(D & S);                    \
                break;                             \
            case 0x78:                             \
                out = P ^ (D & S);                 \
                break;                             \
            case 0x79:                             \
                out = ~(D ^ (S ^ (P & (D | S))));  \
                break;                             \
            case 0x7a:                             \
                out = D ^ (P & (S | ~D));          \
                break;                             \
            case 0x7b:                             \
                out = ~(S & ~(D ^ P));             \
                break;                             \
            case 0x7c:                             \
                out = S ^ (P & (D | ~S));          \
                break;                             \
            case 0x7d:                             \
                out = ~(D & ~(P ^ S));             \
                break;                             \
            case 0x7e:                             \
                out = (S ^ P) | (D ^ S);           \
                break;                             \
            case 0x7f:                             \
                out = ~(D & (P & S));              \
                break;                             \
            case 0x80:                             \
                out = D & (P & S);                 \
                break;                             \
            case 0x81:                             \
                out = ~((S ^ P) | (D ^ S));        \
                break;                             \
            case 0x82:                             \
                out = D & ~(P ^ S);                \
                break;                             \
            case 0x83:                             \
                out = ~(S ^ (P & (D | ~S)));       \
                break;                             \
            case 0x84:                             \
                out = S & ~(D ^ P);                \
                break;                             \
            case 0x85:                             \
                out = ~(P ^ (D & (S | ~P)));       \
                break;                             \
            case 0x86:                             \
                out = D ^ (S ^ (P & (D | S)));     \
                break;                             \
            case 0x87:                             \
                out = ~(P ^ (D & S));              \
                break;                             \
            case 0x88:                             \
                out = D & S;                       \
                break;                             \
            case 0x89:                             \
                out = ~(S ^ (D | (P & ~S)));       \
                break;                             \
            case 0x8a:                             \
                out = D & (S | ~P);                \
                break;                             \
            case 0x8b:                             \
                out = ~(D ^ (S | (P ^ D)));        \
                break;                             \
            case 0x8c:                             \
                out = S & (D | ~P);                \
                break;                             \
            case 0x8d:                             \
                out = ~(S ^ (D | (P ^ S)));        \
                break;                             \
            case 0x8e:                             \
                out = S ^ ((S ^ D) & (P ^ D));     \
                break;                             \
            case 0x8f:                             \
                out = ~(P & ~(D & S));             \
                break;                             \
            case 0x90:                             \
                out = P & ~(D ^ S);                \
                break;                             \
            case 0x91:                             \
                out = ~(S ^ (D & (P | ~S)));       \
                break;                             \
            case 0x92:                             \
                out = D ^ (P ^ (S & (D | P)));     \
                break;                             \
            case 0x93:                             \
                out = ~(S ^ (P & D));              \
                break;                             \
            case 0x94:                             \
                out = P ^ (S ^ (D & (P | S)));     \
                break;                             \
            case 0x95:                             \
                out = ~(D ^ (P & S));              \
                break;                             \
            case 0x96:                             \
                out = D ^ (P ^ S);                 \
                break;                             \
            case 0x97:                             \
                out = P ^ (S ^ (D | ~(P | S)));    \
                break;                             \
            case 0x98:                             \
                out = ~(S ^ (D | ~(P | S)));       \
                break;                             \
            case 0x99:                             \
                out = ~(D ^ S);                    \
                break;                             \
            case 0x9a:                             \
                out = D ^ (P & ~S);                \
                break;                             \
            case 0x9b:                             \
                out = ~(S ^ (D & (P | S)));        \
                break;                             \
            case 0x9c:                             \
                out = S ^ (P & ~D);                \
                break;                             \
            case 0x9d:                             \
                out = ~(D ^ (S & (P | D)));        \
                break;                             \
            case 0x9e:                             \
                out = D ^ (S ^ (P | (D & S)));     \
                break;                             \
            case 0x9f:                             \
                out = ~(P & (D ^ S));              \
                break;                             \
            case 0xa0:                             \
                out = D & P;                       \
                break;                             \
            case 0xa1:                             \
                out = ~(P ^ (D | (S & ~P)));       \
                break;                             \
            case 0xa2:                             \
                out = D & (P | ~S);                \
                break;                             \
            case 0xa3:                             \
                out = ~(D ^ (P | (S ^ D)));        \
                break;                             \
            case 0xa4:                             \
                out = ~(P ^ (D | ~(S | P)));       \
                break;                             \
            case 0xa5:                             \
                out = ~(P ^ D);                    \
                break;                             \
            case 0xa6:                             \
                out = D ^ (S & ~P);                \
                break;                             \
            case 0xa7:                             \
                out = ~(P ^ (D & (S | P)));        \
                break;                             \
            case 0xa8:                             \
                out = D & (P | S);                 \
                break;                             \
            case 0xa9:                             \
                out = ~(D ^ (P | S));              \
                break;                             \
            case 0xaa:                             \
                out = D;                           \
                break;                             \
            case 0xab:                             \
                out = D | ~(P | S);                \
                break;                             \
            case 0xac:                             \
                out = S ^ (P & (D ^ S));           \
                break;                             \
            case 0xad:                             \
                out = ~(D ^ (P | (S & D)));        \
                break;                             \
            case 0xae:                             \
                out = D | (S & ~P);                \
                break;                             \
            case 0xaf:                             \
                out = D | ~P;                      \
                break;                             \
            case 0xb0:                             \
                out = P & (D | ~S);                \
                break;                             \
            case 0xb1:                             \
                out = ~(P ^ (D | (S ^ P)));        \
                break;                             \
            case 0xb2:                             \
                out = S ^ ((S ^ P) | (D ^ S));     \
                break;                             \
            case 0xb3:                             \
                out = ~(S & ~(D & P));             \
                break;                             \
            case 0xb4:                             \
                out = P ^ (S & ~D);                \
                break;                             \
            case 0xb5:                             \
                out = ~(D ^ (P & (S | D)));        \
                break;                             \
            case 0xb6:                             \
                out = D ^ (P ^ (S | (D & P)));     \
                break;                             \
            case 0xb7:                             \
                out = ~(S & (D ^ P));              \
                break;                             \
            case 0xb8:                             \
                out = P ^ (S & (D ^ P));           \
                break;                             \
            case 0xb9:                             \
                out = ~(D ^ (S | (P & D)));        \
                break;                             \
            case 0xba:                             \
                out = D | (P & ~S);                \
                break;                             \
            case 0xbb:                             \
                out = D | ~S;                      \
                break;                             \
            case 0xbc:                             \
                out = S ^ (P & ~(D & S));          \
                break;                             \
            case 0xbd:                             \
                out = ~((S ^ D) & (P ^ D));        \
                break;                             \
            case 0xbe:                             \
                out = D | (P ^ S);                 \
                break;                             \
            case 0xbf:                             \
                out = D | ~(P & S);                \
                break;                             \
            case 0xc0:                             \
                out = P & S;                       \
                break;                             \
            case 0xc1:                             \
                out = ~(S ^ (P | (D & ~S)));       \
                break;                             \
            case 0xc2:                             \
                out = ~(S ^ (P | ~(D | S)));       \
                break;                             \
            case 0xc3:                             \
                out = ~(P ^ S);                    \
                break;                             \
            case 0xc4:                             \
                out = S & (P | ~D);                \
                break;                             \
            case 0xc5:                             \
                out = ~(S ^ (P | (D ^ S)));        \
                break;                             \
            case 0xc6:                             \
                out = S ^ (D & ~P);                \
                break;                             \
            case 0xc7:                             \
                out = ~(P ^ (S & (D | P)));        \
                break;                             \
            case 0xc8:                             \
                out = S & (D | P);                 \
                break;                             \
            case 0xc9:                             \
                out = ~(S ^ (P | D));              \
                break;                             \
            case 0xca:                             \
                out = D ^ (P & (S ^ D));           \
                break;                             \
            case 0xcb:                             \
                out = ~(S ^ (P | (D & S)));        \
                break;                             \
            case 0xcc:                             \
                out = S;                           \
                break;                             \
            case 0xcd:                             \
                out = S | ~(D | P);                \
                break;                             \
            case 0xce:                             \
                out = S | (D & ~P);                \
                break;                             \
            case 0xcf:                             \
                out = S | ~P;                      \
                break;                             \
            case 0xd0:                             \
                out = P & (S | ~D);                \
                break;                             \
            case 0xd1:                             \
                out = ~(P ^ (S | (D ^ P)));        \
                break;                             \
            case 0xd2:                             \
                out = P ^ (D & ~S);                \
                break;                             \
            case 0xd3:                             \
                out = ~(S ^ (P & (D | S)));        \
                break;                             \
            case 0xd4:                             \
                out = S ^ ((S ^ P) & (P ^ D));     \
                break;                             \
            case 0xd5:                             \
                out = ~(D & ~(P & S));             \
                break;                             \
            case 0xd6:                             \
                out = P ^ (S ^ (D | (P & S)));     \
                break;                             \
            case 0xd7:                             \
                out = ~(D & (P ^ S));              \
                break;                             \
            case 0xd8:                             \
                out = P ^ (D & (S ^ P));           \
                break;                             \
            case 0xd9:                             \
                out = ~(S ^ (D | (P & S)));        \
                break;                             \
            case 0xda:                             \
                out = D ^ (P & ~(S & D));          \
                break;                             \
            case 0xdb:                             \
                out = ~((S ^ P) & (D ^ S));        \
                break;                             \
            case 0xdc:                             \
                out = S | (P & ~D);                \
                break;                             \
            case 0xdd:                             \
                out = S | ~D;                      \
                break;                             \
            case 0xde:                             \
                out = S | (D ^ P);                 \
                break;                             \
            case 0xdf:                             \
                out = S | ~(D & P);                \
                break;                             \
            case 0xe0:                             \
                out = P & (D | S);                 \
                break;                             \
            case 0xe1:                             \
                out = ~(P ^ (D | S));              \
                break;                             \
            case 0xe2:                             \
                out = D ^ (S & (P ^ D));           \
                break;                             \
            case 0xe3:                             \
                out = ~(P ^ (S | (D & P)));        \
                break;                             \
            case 0xe4:                             \
                out = S ^ (D & (P ^ S));           \
                break;                             \
            case 0xe5:                             \
                out = ~(P ^ (D | (S & P)));        \
                break;                             \
            case 0xe6:                             \
                out = S ^ (D & ~(P & S));          \
                break;                             \
            case 0xe7:                             \
                out = ~((S ^ P) & (P ^ D));        \
                break;                             \
            case 0xe8:                             \
                out = S ^ ((S ^ P) & (D ^ S));     \
                break;                             \
            case 0xe9:                             \
                out = ~(D ^ (S ^ (P & ~(D & S)))); \
                break;                             \
            case 0xea:                             \
                out = D | (P & S);                 \
                break;                             \
            case 0xeb:                             \
                out = D | ~(P ^ S);                \
                break;                             \
            case 0xec:                             \
                out = S | (D & P);                 \
                break;                             \
            case 0xed:                             \
                out = S | ~(D ^ P);                \
                break;                             \
            case 0xee:                             \
                out = D | S;                       \
                break;                             \
            case 0xef:                             \
                out = S | (D | ~P);                \
                break;                             \
            case 0xf0:                             \
                out = P;                           \
                break;                             \
            case 0xf1:                             \
                out = P | ~(D | S);                \
                break;                             \
            case 0xf2:                             \
                out = P | (D & ~S);                \
                break;                             \
            case 0xf3:                             \
                out = P | ~S;                      \
                break;                             \
            case 0xf4:                             \
                out = P | (S & ~D);                \
                break;                             \
            case 0xf5:                             \
                out = P | ~D;                      \
                break;                             \
            case 0xf6:                             \
                out = P | (D ^ S);                 \
                break;                             \
            case 0xf7:                             \
                out = P | ~(D & S);                \
                break;                             \
            case 0xf8:                             \
                out = P | (D & S);                 \
                break;                             \
            case 0xf9:                             \
                out = P | ~(D ^ S);                \
                break;                             \
            case 0xfa:                             \
                out = D | P;                       \
                break;                             \
            case 0xfb:                             \
                out = D | (P | ~S);                \
                break;                             \
            case 0xfc:                             \
                out = P | S;                       \
                break;                             \
            case 0xfd:                             \
                out = P | (S | ~D);                \
                break;                             \
            case 0xfe:                             \
                out = D | (P | S);                 \
                break;                             \
            case 0xff:                             \
                out = ~0;                          \
                break;                             \
        }                                          \
    }

#define MIX()                                                      \
    do {                                                           \
        ROPMIX(virge->s3d.rop & 0xFF, dest, pattern, source, out); \
        out &= 0xFFFFFF;                                           \
    } while (0)

#define WRITE(addr, val)                                                         \
    do {                                                                         \
        switch (bpp) {                                                           \
            case 0: /*8 bpp*/                                                    \
                vram[addr & virge->vram_mask] = val;                             \
                s3_virge_mark(virge, addr);                                              \
                break;                                                           \
            case 1: /*16 bpp*/                                                   \
                 *(uint16_t *)&vram[addr & virge->vram_mask] = val;              \
                s3_virge_mark(virge, addr);                                              \
                break;                                                           \
            case 2: /*24 bpp*/                                                   \
                *(uint32_t *)&vram[addr & virge->vram_mask] = (val & 0xffffff) | \
                    (vram[(addr + 3) & virge->vram_mask] << 24);                 \
                s3_virge_mark(virge, addr);                                              \
                break;                                                           \
        }                                                                        \
    } while (0)

/* A BitBLT that only copies source to destination (ROP 0xCC, no host data,
   no transparency) between areas that do not overlap gives the same VRAM as
   the pixel loop when each row is copied at once. Returns 0, changing
   nothing, when the command needs the pixel loop. */
static int
s3_virge_bitblt_copy_rows(virge_t *virge, int x_mul, int x_inc, int y_inc)
{
    uint8_t *vram  = virge->svga.vram;
    uint32_t mask  = virge->vram_mask;
    int      w     = virge->s3d.r_width + 1;
    int      h     = virge->s3d.r_height;
    int      len   = w * x_mul;
    int      sx    = (x_inc > 0) ? virge->s3d.rsrc_x : (virge->s3d.rsrc_x - (w - 1));
    int      dx    = (x_inc > 0) ? virge->s3d.rdest_x : (virge->s3d.rdest_x - (w - 1));
    int      sy    = virge->s3d.rsrc_y;
    int      dy    = virge->s3d.rdest_y;
    int      sy_lo = (y_inc > 0) ? sy : (sy - (h - 1));
    int      dy_lo = (y_inc > 0) ? dy : (dy - (h - 1));
    uint32_t s_lo  = 0xffffffff;
    uint32_t s_hi  = 0;
    uint32_t d_lo  = 0xffffffff;
    uint32_t d_hi  = 0;

    if (!(virge->s3d.cmd_set & CMD_SET_DE) || (virge->s3d.cmd_set & (CMD_SET_IDS | CMD_SET_TP)) || (virge->s3d.rop != 0xcc) || (x_mul > 2) || (h <= 0))
        return 0;
    /* The pixel loop wraps x at 0x7ff and never wraps y. */
    if ((sx < 0) || (dx < 0) || ((sx + w - 1) > 0x7ff) || ((dx + w - 1) > 0x7ff) || (sy_lo < 0) || (dy_lo < 0))
        return 0;
    if ((virge->s3d.cmd_set & CMD_SET_HC) &&
        ((dx < virge->s3d.clip_l) || ((dx + w - 1) > virge->s3d.clip_r) ||
         (dy_lo < virge->s3d.clip_t) || ((dy_lo + h - 1) > virge->s3d.clip_b)))
        return 0;

    /* Each row must stay inside VRAM without wrapping, and the source and
       destination spans must be disjoint. */
    for (int i = 0; i < h; i++) {
        uint32_t s = (virge->s3d.src_base + (sx * x_mul) + ((sy_lo + i) * virge->s3d.src_str)) & mask;
        uint32_t d = (virge->s3d.dest_base + (dx * x_mul) + ((dy_lo + i) * virge->s3d.dest_str)) & mask;

        if (((s + len - 1) > mask) || ((d + len - 1) > mask))
            return 0;
        if (s < s_lo)
            s_lo = s;
        if ((s + len) > s_hi)
            s_hi = s + len;
        if (d < d_lo)
            d_lo = d;
        if ((d + len) > d_hi)
            d_hi = d + len;
    }
    if ((s_lo < d_hi) && (d_lo < s_hi))
        return 0;

    /* Rows go in the pixel loop's order: destination rows may overlap each
       other when the stride is shorter than a row. */
    for (int i = 0; i < h; i++) {
        uint32_t s = (virge->s3d.src_base + (sx * x_mul) + ((sy + (i * y_inc)) * virge->s3d.src_str)) & mask;
        uint32_t d = (virge->s3d.dest_base + (dx * x_mul) + ((dy + (i * y_inc)) * virge->s3d.dest_str)) & mask;

        memcpy(&vram[d], &vram[s], len);
        /* The pixel loop marks the page each pixel starts in. */
        s3_virge_mark_range(virge, d, len - x_mul + 1);
    }

    /* Leave the engine where the pixel loop would. */
    virge->s3d.src_x  = virge->s3d.rsrc_x;
    virge->s3d.dest_x = virge->s3d.rdest_x;
    virge->s3d.w      = virge->s3d.r_width;
    virge->s3d.src_y  = sy + (y_inc * h);
    virge->s3d.dest_y = dy + (y_inc * h);
    virge->s3d.h      = 0;
    return 1;
}

static void
s3_virge_bitblt(virge_t *virge, int count, uint32_t cpu_dat)
{
    uint8_t  *vram = virge->svga.vram;
    uint32_t  mono_pattern[64];
    int       count_mask;
    int       x_inc = (virge->s3d.cmd_set & CMD_SET_XP) ? 1 : -1;
    int       y_inc = (virge->s3d.cmd_set & CMD_SET_YP) ? 1 : -1;
    int       bpp;
    int       x_mul;
    int       cpu_dat_shift;
    uint32_t *pattern_data;
    uint32_t  src_fg_clr;
    uint32_t  src_bg_clr;

    /* Beige: the GPU lane's batch draws before the 2D engine touches memory */
    if (virge->gpu)
        s3d_gpu_flush(virge);

    /* Not for image data, that belongs to a command that has begun. */
    if (count == -1) {
        s3d_finish(virge);
        virge->host_data_wait = 0;
    }

    switch (virge->s3d.cmd_set & CMD_SET_FORMAT_MASK) {
        case CMD_SET_FORMAT_8:
            bpp           = 0;
            x_mul         = 1;
            cpu_dat_shift = 8;
            pattern_data  = virge->s3d.pattern_8;
            src_fg_clr    = virge->s3d.src_fg_clr & 0xff;
            src_bg_clr    = virge->s3d.src_bg_clr & 0xff;
            break;
        case CMD_SET_FORMAT_16:
            bpp           = 1;
            x_mul         = 2;
            cpu_dat_shift = 16;
            pattern_data  = virge->s3d.pattern_16;
            src_fg_clr    = virge->s3d.src_fg_clr & 0xffff;
            src_bg_clr    = virge->s3d.src_bg_clr & 0xffff;
            break;
        case CMD_SET_FORMAT_24:
        default:
            bpp           = 2;
            x_mul         = 3;
            cpu_dat_shift = 24;
            pattern_data  = virge->s3d.pattern_24;
            src_fg_clr    = virge->s3d.src_fg_clr;
            src_bg_clr    = virge->s3d.src_bg_clr;
            break;
    }
    if (virge->s3d.cmd_set & CMD_SET_MP)
        pattern_data = mono_pattern;

    switch (virge->s3d.cmd_set & CMD_SET_ITA_MASK) {
        case CMD_SET_ITA_BYTE:
            count_mask = ~0x7;
            break;
        case CMD_SET_ITA_WORD:
            /* Rows of mono data are packed by the byte here too, unlike the books say (measured on a ViRGE/VX).
               ELSA's OS/2 driver counts on it. */
            count_mask = (virge->s3d.cmd_set & CMD_SET_MS) ? ~0x7 : ~0xf;
            break;
        case CMD_SET_ITA_DWORD:
        default:
            count_mask = ~0x1f;
            break;
    }
    if (virge->s3d.cmd_set & CMD_SET_MP) {
        int x;
        int y;
        for (y = 0; y < 4; y++) {
            for (x = 0; x < 8; x++) {
                if (virge->s3d.mono_pat_0 & (1 << (x + y * 8)))
                    mono_pattern[y * 8 + (7 - x)] = virge->s3d.pat_fg_clr;
                else
                    mono_pattern[y * 8 + (7 - x)] = virge->s3d.pat_bg_clr;
                if (virge->s3d.mono_pat_1 & (1 << (x + y * 8)))
                    mono_pattern[(y + 4) * 8 + (7 - x)] = virge->s3d.pat_fg_clr;
                else
                    mono_pattern[(y + 4) * 8 + (7 - x)] = virge->s3d.pat_bg_clr;
            }
        }
    }
    switch (virge->s3d.cmd_set & CMD_SET_COMMAND_MASK) {
        case CMD_SET_COMMAND_NOP:
            break;

        case CMD_SET_COMMAND_BITBLT:
            if (count == -1) {
                virge->s3d.src_x           = virge->s3d.rsrc_x;
                virge->s3d.src_y           = virge->s3d.rsrc_y;
                virge->s3d.dest_x          = virge->s3d.rdest_x;
                virge->s3d.dest_y          = virge->s3d.rdest_y;
                virge->s3d.w               = virge->s3d.r_width;
                virge->s3d.h               = virge->s3d.r_height;
                virge->s3d.rop             = (virge->s3d.cmd_set >> 17) & 0xff;
                virge->s3d.data_left_count = 0;
                virge->s3d.data_skip       = (virge->s3d.cmd_set & CMD_SET_FDO_MASK) >> 9;

                if (virge->s3d.cmd_set & CMD_SET_IDS) {
                    virge->host_data_wait = !!virge->s3d.h;
                    return;
                }
                if (s3_virge_bitblt_copy_rows(virge, x_mul, x_inc, y_inc))
                    return;
            }
            if (!virge->s3d.h)
                return;
            /* First Doubleword Offset: the image data starts at byte 0 to 3 of the first doubleword. */
            if (virge->s3d.data_skip && (count == 32)) {
                count -= virge->s3d.data_skip;
                if (virge->s3d.cmd_set & CMD_SET_MS)
                    cpu_dat <<= virge->s3d.data_skip;
                else {
                    cpu_dat >>= virge->s3d.data_skip;
                    if (count < cpu_dat_shift) {
                        virge->s3d.data_left       = cpu_dat;
                        virge->s3d.data_left_count = count;
                        count                      = 0;
                    }
                }
                virge->s3d.data_skip = 0;
            }
            while (count && !virge->engine_reset) {
                uint32_t src_addr  = virge->s3d.src_base + (virge->s3d.src_x * x_mul) +
                                     (virge->s3d.src_y * virge->s3d.src_str);
                uint32_t dest_addr = virge->s3d.dest_base + (virge->s3d.dest_x * x_mul) +
                                     (virge->s3d.dest_y * virge->s3d.dest_str);
                uint32_t source    = 0;
                uint32_t dest      = 0;
                uint32_t pattern;
                uint32_t out    = 0;
                int      update = 1;

                switch (virge->s3d.cmd_set & (CMD_SET_MS | CMD_SET_IDS)) {
                    case 0:
                    case CMD_SET_MS:
                        READ(src_addr, source);
                        if ((virge->s3d.cmd_set & CMD_SET_TP) && (source == src_fg_clr))
                            update = 0;
                        break;
                    case CMD_SET_IDS:
                        if (virge->s3d.data_left_count) {
                            /*Handle shifting for 24-bit data*/
                            source = virge->s3d.data_left;
                            source |= ((cpu_dat << virge->s3d.data_left_count) & ~0xff000000);
                            cpu_dat >>= (cpu_dat_shift - virge->s3d.data_left_count);
                            count -= (cpu_dat_shift - virge->s3d.data_left_count);
                            virge->s3d.data_left_count = 0;
                            if (count < cpu_dat_shift) {
                                virge->s3d.data_left       = cpu_dat;
                                virge->s3d.data_left_count = count;
                                count                      = 0;
                            }
                        } else {
                            source = cpu_dat;
                            cpu_dat >>= cpu_dat_shift;
                            count -= cpu_dat_shift;
                            if (count < cpu_dat_shift) {
                                virge->s3d.data_left       = cpu_dat;
                                virge->s3d.data_left_count = count;
                                count                      = 0;
                            }
                        }
                        if ((virge->s3d.cmd_set & CMD_SET_TP) && (source == src_fg_clr))
                            update = 0;
                        break;
                    case CMD_SET_IDS | CMD_SET_MS:
                        source = (cpu_dat & (1 << 31)) ? src_fg_clr : src_bg_clr;
                        if ((virge->s3d.cmd_set & CMD_SET_TP) && !(cpu_dat & (1 << 31)))
                            update = 0;
                        cpu_dat <<= 1;
                        count--;
                        break;
                }

                CLIP(virge->s3d.dest_x, virge->s3d.dest_y);

                if (update) {
                    READ(dest_addr, dest);
                    pattern = pattern_data[(virge->s3d.dest_y & 7) * 8 + (virge->s3d.dest_x & 7)];
                    MIX();

                    WRITE(dest_addr, out);
                }

                virge->s3d.src_x += x_inc;
                virge->s3d.src_x &= 0x7ff;
                virge->s3d.dest_x += x_inc;
                virge->s3d.dest_x &= 0x7ff;
                if (!virge->s3d.w) {
                    virge->s3d.src_x  = virge->s3d.rsrc_x;
                    virge->s3d.dest_x = virge->s3d.rdest_x;
                    virge->s3d.w      = virge->s3d.r_width;

                    virge->s3d.src_y += y_inc;
                    virge->s3d.dest_y += y_inc;
                    virge->s3d.h--;

                    switch (virge->s3d.cmd_set & (CMD_SET_MS | CMD_SET_IDS)) {
                        case CMD_SET_IDS:
                            cpu_dat >>= (count - (count & count_mask));
                            count &= count_mask;
                            virge->s3d.data_left_count = 0;
                            /* Colour data has the offset in every row (measured on a ViRGE/VX). */
                            virge->s3d.data_skip = (virge->s3d.cmd_set & CMD_SET_FDO_MASK) >> 9;
                            break;

                        case CMD_SET_IDS | CMD_SET_MS:
                            cpu_dat <<= (count - (count & count_mask));
                            count &= count_mask;
                            break;
                    }
                    if (!virge->s3d.h) {
                        virge->host_data_wait = 0;
                        return;
                    }
                } else
                    virge->s3d.w--;
            }
            break;

        case CMD_SET_COMMAND_RECTFILL:
            /*No source, pattern = pat_fg_clr*/
            if (count == -1) {
                virge->s3d.src_x  = virge->s3d.rsrc_x;
                virge->s3d.src_y  = virge->s3d.rsrc_y;
                virge->s3d.dest_x = virge->s3d.rdest_x;
                virge->s3d.dest_y = virge->s3d.rdest_y;
                virge->s3d.w      = virge->s3d.r_width;
                virge->s3d.h      = virge->s3d.r_height;
                virge->s3d.rop    = (virge->s3d.cmd_set >> 17) & 0xff;
            }

            while (count && virge->s3d.h && !virge->engine_reset) {
                uint32_t dest_addr = virge->s3d.dest_base + (virge->s3d.dest_x * x_mul) + (virge->s3d.dest_y * virge->s3d.dest_str);
                uint32_t source    = virge->s3d.pat_fg_clr;
                uint32_t dest      = 0;
                uint32_t pattern   = virge->s3d.pat_fg_clr;
                uint32_t out       = 0;
                int      update    = 1;

                CLIP(virge->s3d.dest_x, virge->s3d.dest_y);

                if (update) {
                    READ(dest_addr, dest);

                    MIX();

                    WRITE(dest_addr, out);
                }

                virge->s3d.src_x += x_inc;
                virge->s3d.src_x &= 0x7ff;
                virge->s3d.dest_x += x_inc;
                virge->s3d.dest_x &= 0x7ff;
                if (!virge->s3d.w) {
                    virge->s3d.src_x  = virge->s3d.rsrc_x;
                    virge->s3d.dest_x = virge->s3d.rdest_x;
                    virge->s3d.w      = virge->s3d.r_width;

                    virge->s3d.src_y += y_inc;
                    virge->s3d.dest_y += y_inc;
                    virge->s3d.h--;
                    if (!virge->s3d.h)
                        return;
                } else
                    virge->s3d.w--;
                count--;
            }
            break;

        case CMD_SET_COMMAND_LINE:
            /* Lines are drawn from the bottom scanline up. LXSTART (S11.20) is where
               each scanline's run ends -- x1 + XDELTA/2 for X-major lines (rounded up
               when going left), x1 for Y-major ones -- and steps by XDELTA per scanline.
               A scanline draws on from the previous run's end to its own, at least one
               pixel; the first starts at END0 and the last ends at END1, which may leave
               either empty ("last pixel off"). The run's end is LXSTART's integer part
               (truncated): with that, XFree86 3.3's S3V line code (tuned on the chip)
               gives exactly X11's zero-width lines. */
            if (count == -1) {
                virge->s3d.dest_x = virge->s3d.lxstart;
                virge->s3d.dest_y = virge->s3d.lystart;
                virge->s3d.h      = virge->s3d.lycnt;
                virge->s3d.rop    = (virge->s3d.cmd_set >> 17) & 0xff;
            }
            /* Each line of pixels ends at the line's X for that Y and starts next to where the one below it
               ended. END0 replaces the first start and END1 the last end. */
            {
                const int x_dir  = virge->s3d.line_dir ? 1 : -1;
                int       prev_x = 0;

                while (virge->s3d.h && !virge->engine_reset) {
                    const int cur_x = (int32_t) virge->s3d.dest_x >> 20;
                    int       x     = (cur_x == prev_x) ? cur_x : (prev_x + x_dir);
                    int       xend  = cur_x;

                    if (virge->s3d.h == virge->s3d.lycnt)
                        x = virge->s3d.lxend0;
                    if (virge->s3d.h == 1)
                        xend = virge->s3d.lxend1;

                    for (; ((xend - x) * x_dir) >= 0; x += x_dir) {
                        uint32_t dest_addr = virge->s3d.dest_base + (x * x_mul) +
                                             (virge->s3d.dest_y * virge->s3d.dest_str);
                        uint32_t source    = virge->s3d.pat_fg_clr;
                        uint32_t dest      = 0;
                        uint32_t pattern   = virge->s3d.pat_fg_clr;
                        uint32_t out       = 0;
                        int      update    = 1;

                        CLIP(x, virge->s3d.dest_y);

                        if (update) {
                            READ(dest_addr, dest);

                            MIX();

                            WRITE(dest_addr, out);
                        }
                    }

                    prev_x = cur_x;
                    virge->s3d.dest_x += virge->s3d.ldx;
                    virge->s3d.dest_y--;
                    virge->s3d.h--;
                }
            }
            break;

        case CMD_SET_COMMAND_POLY:
            /*No source*/
            if (virge->s3d.pycnt & (1 << 28))
                virge->s3d.dest_r = virge->s3d.prxstart;
            if (virge->s3d.pycnt & (1 << 29))
                virge->s3d.dest_l = virge->s3d.plxstart;
            virge->s3d.h   = virge->s3d.pycnt & 0x7ff;
            virge->s3d.rop = (virge->s3d.cmd_set >> 17) & 0xff;
            /* Every part of a polygon starts at Y START, unlike the books say (measured on a ViRGE/VX). */
            virge->s3d.dest_y = virge->s3d.pystart;
            while (virge->s3d.h && !virge->engine_reset) {
                int x    = (int32_t) virge->s3d.dest_l >> 20;
                int xend = (int32_t) virge->s3d.dest_r >> 20;
                int y    = virge->s3d.dest_y;
                int xdir = (x < xend) ? 1 : -1;

                /* The right-hand pixel of the two edges isn't drawn. */
                if (xdir < 0) {
                    x--;
                    xend--;
                }
                while (x != xend) {
                    uint32_t dest_addr = virge->s3d.dest_base + (x * x_mul) + (y * virge->s3d.dest_str);
                    uint32_t source    = 0;
                    uint32_t dest      = 0;
                    uint32_t pattern;
                    uint32_t out    = 0;
                    int      update = 1;

                    CLIP(x, y);

                    if (update) {
                        READ(dest_addr, dest);
                        source = pattern = pattern_data[(y & 7) * 8 + (x & 7)];

                        MIX();

                        WRITE(dest_addr, out);
                    }

                    x += xdir;
                }

                virge->s3d.dest_l += virge->s3d.pldx;
                virge->s3d.dest_r += virge->s3d.prdx;
                virge->s3d.h--;
                virge->s3d.dest_y = (virge->s3d.dest_y - 1) & 0x7ff;
            }
            break;

        default:
            /* A guest can write any of these, NetBSD on the Amiga writes 0111
               for a NOP (1111). */
            break;
    }
}

#define RGB15_TO_24(val, r, g, b)                           \
        b = ((val & 0x001f) << 3) | ((val & 0x001f) >> 2);  \
        g = ((val & 0x03e0) >> 2) | ((val & 0x03e0) >> 7);  \
        r = ((val & 0x7c00) >> 7) | ((val & 0x7c00) >> 12);

#define RGB24_TO_24(val, r, g, b)  \
        b = val & 0xff;            \
        g = (val & 0xff00) >> 8;   \
        r = (val & 0xff0000) >> 16

#define RGB15(r, g, b, dest, x, y)                  \
        if (virge->dithering_enabled) {             \
                int add = dither[(y) & 3][(x) & 3]; \
                int _r = (r > 248) ? 248 : r + add; \
                int _g = (g > 248) ? 248 : g + add; \
                int _b = (b > 248) ? 248 : b + add; \
                dest = ((_b >> 3) & 0x1f) |         \
                       (((_g >> 3) & 0x1f) << 5) |  \
                       (((_r >> 3) & 0x1f) << 10);  \
        } else                                      \
                dest = ((b >> 3) & 0x1f) |          \
                       (((g >> 3) & 0x1f) << 5) |   \
                       (((r >> 3) & 0x1f) << 10)

#define RGB24(r, g, b) ((b) | ((g) << 8) | ((r) << 16))

typedef struct rgba_t {
    int r;
    int g;
    int b;
    int a;
} rgba_t;

struct s3d_state_t;

typedef void (*s3d_tex_fetch_func_t)(const struct s3d_state_t *state, int level, int32_t u, int32_t v, int count, uint64_t *out);
typedef void (*s3d_tex_sample_func_t)(struct s3d_state_t *state);
typedef void (*s3d_dest_pixel_func_t)(struct s3d_state_t *state);

typedef struct s3d_state_t {
    int32_t r;
    int32_t g;
    int32_t b;
    int32_t a;
    int32_t u;
    int32_t v;
    int32_t d;
    int32_t w;

    int32_t base_r;
    int32_t base_g;
    int32_t base_b;
    int32_t base_a;
    int32_t base_u;
    int32_t base_v;
    int32_t base_d;
    int32_t base_w;

    uint32_t base_z;

    uint32_t tbu;
    uint32_t tbv;

    uint32_t cmd_set;
    int      max_d;
    int      log_d;
    uint32_t l0;

    uint8_t *vram;
    uint32_t vram_mask;
    uint32_t texture[10];    /* Address of each mip level */
    uint32_t tex_stride[10]; /* Bytes per line of each mip level */
    int      tex_nowrap;

    uint32_t tex_bdr_clr;

    int      blend4;
    uint32_t color0;
    uint32_t color1;

    int32_t x1;
    int32_t x2;

    int y;

    rgba_t dest_rgba;

    s3d_tex_fetch_func_t  tex_fetch;
    s3d_tex_sample_func_t tex_sample;
    s3d_dest_pixel_func_t dest_pixel;

    int pixel_count;
} s3d_state_t;

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))

/* a = 0: y. a = 255: 255/256 of x and 1/256 of y. Measured on a ViRGE/VX. */
#define S3D_BLEND(x, y, a) ((((x) * (a)) + ((y) * (256 - (a)))) >> 8)

/*
 * Texture sampling. The rules are those of a real ViRGE/VX (compared pixel by pixel):
 * - The nearest filter rounds U and V, and the mip level where only one is used.
 * - The other filters are steps between two texels with 7 bits of the position: first along U, then
 *   along V, then between two mip levels.
 * - A flat texture has lines of DEST_SRC_STR bits 11-0 bytes (ViRGE/VX book p. 19-26). The levels of
 *   a mipmap follow each other.
 * - Without wrapping the texture shows only once, where the 4 wrap bits of U and V are 1000b.
 *   Everything else has the border colour.
 *
 * A texel is kept in one 64-bit word, 16 bits per channel, so that a step handles all four at once.
 */
#define TEXEL(r, g, b, a) ((uint64_t) (r) | ((uint64_t) (g) << 16) | ((uint64_t) (b) << 32) | ((uint64_t) (a) << 48))

static __inline uint64_t
tex_lerp(uint64_t a, uint64_t b, int pos)
{
    return (((a * (uint64_t) (128 - pos)) + (b * (uint64_t) pos)) >> 7) & 0x00ff00ff00ff00ffULL;
}

static __inline uint64_t
tex_decode(int format, uint32_t val)
{
    switch (format) {
        case 0: /* ARGB8888 */
            return TEXEL((val >> 16) & 0xff, (val >> 8) & 0xff, val & 0xff, val >> 24);
        case 1: /* ARGB4444 */
            return TEXEL(((val >> 8) & 0xf) * 0x11, ((val >> 4) & 0xf) * 0x11, (val & 0xf) * 0x11, ((val >> 12) & 0xf) * 0x11);
        case 2: /* ARGB1555 */
            return TEXEL(((val & 0x7c00) >> 7) | ((val & 0x7000) >> 12), ((val & 0x03e0) >> 2) | ((val & 0x0380) >> 7),
                         ((val & 0x001f) << 3) | ((val & 0x001c) >> 2), (val & 0x8000) ? 0xff : 0);
        case 3: /* Alpha4/Blend4: the position between COLOR0 and COLOR1, the colour is made after the filter */
            return TEXEL((val & 0xf) * 0x11, 0, 0, ((val >> 4) & 0xf) * 0x11);
        case 4: /* Blend4, low nibble */
            return TEXEL((val & 0xf) * 0x11, 0, 0, 0xff);
        case 5: /* Blend4, high nibble */
            return TEXEL(((val >> 4) & 0xf) * 0x11, 0, 0, 0xff);
        case 6: /* Palettised: the index passes through */
            return TEXEL(0, 0, val & 0xff, 0xff);
        default: /* YU/YV, passes through as well */
            return TEXEL(0, (val >> 8) & 0xff, val & 0xff, 0xff);
    }
}

static __inline uint64_t
tex_load(const s3d_state_t *state, int format, uint32_t addr)
{
    const uint8_t *p = &state->vram[addr & state->vram_mask];

    if (format == 0)
        return tex_decode(format, *(const uint32_t *) p);
    if ((format >= 3) && (format <= 6))
        return tex_decode(format, *p);
    return tex_decode(format, *(const uint16_t *) p);
}

/* The texel at u, v (count = 1), or also its neighbours along U, V and both (count = 4). */
static __inline void
tex_fetch(const s3d_state_t *state, int format, int level, int32_t u, int32_t v, int count, uint64_t *out)
{
    const int      bytes = (format == 0) ? 4 : (((format >= 3) && (format <= 6)) ? 1 : 2);
    const int      shift = 18 + (9 - level);
    const int32_t  u1    = u + (1 << shift);
    const int32_t  v1    = v + (1 << shift);
    const uint32_t x0    = ((u & 0x7fc0000) >> shift) * bytes;
    const uint32_t x1    = ((u1 & 0x7fc0000) >> shift) * bytes;
    const uint32_t row0  = state->texture[level] + (((v & 0x7fc0000) >> shift) * state->tex_stride[level]);
    const uint32_t row1  = state->texture[level] + (((v1 & 0x7fc0000) >> shift) * state->tex_stride[level]);

    out[0] = tex_load(state, format, row0 + x0);
    if (count == 4) {
        out[1] = tex_load(state, format, row0 + x1);
        out[2] = tex_load(state, format, row1 + x0);
        out[3] = tex_load(state, format, row1 + x1);
    }

    if (state->tex_nowrap) {
        const uint64_t border = tex_decode(format, state->tex_bdr_clr);
        const int      in_u0  = ((uint32_t) (u - (int32_t) state->tbu) >> 27) == 8;
        const int      in_u1  = ((uint32_t) (u1 - (int32_t) state->tbu) >> 27) == 8;
        const int      in_v0  = ((uint32_t) (v - (int32_t) state->tbv) >> 27) == 8;
        const int      in_v1  = ((uint32_t) (v1 - (int32_t) state->tbv) >> 27) == 8;

        if (!in_u0 || !in_v0)
            out[0] = border;
        if (count == 4) {
            if (!in_u1 || !in_v0)
                out[1] = border;
            if (!in_u0 || !in_v1)
                out[2] = border;
            if (!in_u1 || !in_v1)
                out[3] = border;
        }
    }
}

#define TEX_FETCH(format)                                                                                \
    static void tex_fetch_##format(const s3d_state_t *state, int level, int32_t u, int32_t v, int count, \
                                   uint64_t *out)                                                        \
    {                                                                                                    \
        if (count == 4)                                                                                  \
            tex_fetch(state, format, level, u, v, 4, out);                                               \
        else                                                                                             \
            tex_fetch(state, format, level, u, v, 1, out);                                               \
    }

TEX_FETCH(0)
TEX_FETCH(1)
TEX_FETCH(2)
TEX_FETCH(3)
TEX_FETCH(4)
TEX_FETCH(5)
TEX_FETCH(6)
TEX_FETCH(7)

static const s3d_tex_fetch_func_t tex_fetchers[8] = {
    tex_fetch_0, tex_fetch_1, tex_fetch_2, tex_fetch_3, tex_fetch_4, tex_fetch_5, tex_fetch_6, tex_fetch_7
};

static __inline uint64_t
tex_nearest(const s3d_state_t *state, int level, int32_t u, int32_t v)
{
    const int32_t half = 1 << (17 + (9 - level));
    uint64_t      texel;

    state->tex_fetch(state, level, u + half, v + half, 1, &texel);
    return texel;
}

static __inline uint64_t
tex_bilinear(const s3d_state_t *state, int level, int32_t u, int32_t v)
{
    const int shift = 18 + (9 - level);
    const int du    = (u >> (shift - 7)) & 0x7f;
    const int dv    = (v >> (shift - 7)) & 0x7f;
    uint64_t  texels[4];

    state->tex_fetch(state, level, u, v, 4, texels);
    return tex_lerp(tex_lerp(texels[0], texels[1], du), tex_lerp(texels[2], texels[3], du), dv);
}

/* V2TPP, for YU/YV: two texels above each other. */
static __inline uint64_t
tex_vertical(const s3d_state_t *state, int level, int32_t u, int32_t v)
{
    const int32_t half = 1 << (17 + (9 - level));

    return tex_lerp(tex_nearest(state, level, u, v - half), tex_nearest(state, level, u, v + half),
                    (v >> (18 + (9 - level) - 7)) & 0x7f);
}

/*
 * ViRGE/DX and later, own mode: the mip level from the interpolated D, as S4.27.
 * The books give the formulas (ViRGE/DX and GX booklet p. 3-7), S3's GX2 and Trio3D Windows 95 drivers the
 * formats: D is loaded with W (S12.19), L0 is 5.5.
 * Their log2 is the exponent plus the mantissa taken as a fraction.
 */
static __inline int32_t
tex_log_d(const s3d_state_t *state)
{
    int64_t log2_d;
    int64_t d;

    if (state->d <= 0)
        return INT32_MAX;

    {
        const int exponent = 31 - __builtin_clz((uint32_t) state->d);

        log2_d = ((int64_t) (exponent - 19) << 27) + ((((int64_t) state->d << 27) >> exponent) - (1 << 27));
    }

    if (state->log_d == 2)
        log2_d *= 2;
    else if (state->log_d == 3)
        log2_d += log2_d >> 1;

    d = ((int64_t) state->l0 << 22) - log2_d;

    return (d < 0) ? 0 : ((d > INT32_MAX) ? INT32_MAX : (int32_t) d);
}

/* persp_shift: 0 = no perspective correction. filter: CMD_SET bits 14-12. */
static __inline void
tex_sample(s3d_state_t *state, int persp_shift, int filter)
{
    int32_t  u = state->u;
    int32_t  v = state->v;
    uint64_t texel;

    if (persp_shift) {
        /* (1 << 46) / w. The quotient of two doubles rounds down to the same integer here: 1 << 46 is exact and
           the rounding error is far smaller than 1 / w. */
        const int32_t w = state->w ? (int32_t) (int64_t) (70368744177664.0 / (double) state->w) : 0;

        u = (int32_t) (((int64_t) u * (int64_t) w) >> (persp_shift + state->max_d));
        v = (int32_t) (((int64_t) v * (int64_t) w) >> (persp_shift + state->max_d));
    }
    u += state->tbu;
    v += state->tbv;

    if (filter & 4) {
        if (filter == 4)
            texel = tex_nearest(state, state->max_d, u, v);
        else if (filter == 5)
            texel = tex_vertical(state, state->max_d, u, v);
        else
            texel = tex_bilinear(state, state->max_d, u, v);
    } else {
        /* M1TPP and M4TPP take the nearest mip level, M2TPP and M8TPP blend two. */
        const int32_t d      = state->log_d ? tex_log_d(state) : ((state->d < 0) ? 0 : state->d);
        const int     lower  = (filter & 1) ? (d >> 27) : (int) (((uint32_t) d + (1 << 26)) >> 27);
        const int     weight = (filter & 1) ? ((d >> 20) & 0x7f) : 0;
        const int     level  = MAX(state->max_d - lower, 0);
        const int     next   = MAX(level - 1, 0);

        texel = (filter & 2) ? tex_bilinear(state, level, u, v) : tex_nearest(state, level, u, v);
        if (weight)
            texel = tex_lerp(texel, (filter & 2) ? tex_bilinear(state, next, u, v) : tex_nearest(state, next, u, v), weight);
    }

    state->dest_rgba.a = (texel >> 48) & 0xff;
    if (state->blend4) {
        const int t = texel & 0xff;

        state->dest_rgba.r = S3D_BLEND((state->color1 >> 16) & 0xff, (state->color0 >> 16) & 0xff, t);
        state->dest_rgba.g = S3D_BLEND((state->color1 >> 8) & 0xff, (state->color0 >> 8) & 0xff, t);
        state->dest_rgba.b = S3D_BLEND(state->color1 & 0xff, state->color0 & 0xff, t);
    } else {
        state->dest_rgba.r = texel & 0xff;
        state->dest_rgba.g = (texel >> 16) & 0xff;
        state->dest_rgba.b = (texel >> 32) & 0xff;
    }
}

#define TEX_SAMPLERS(name, persp_shift)                                                             \
    static void tex_sample_##name##_0(s3d_state_t *state) { tex_sample(state, persp_shift, 0); }    \
    static void tex_sample_##name##_1(s3d_state_t *state) { tex_sample(state, persp_shift, 1); }    \
    static void tex_sample_##name##_2(s3d_state_t *state) { tex_sample(state, persp_shift, 2); }    \
    static void tex_sample_##name##_3(s3d_state_t *state) { tex_sample(state, persp_shift, 3); }    \
    static void tex_sample_##name##_4(s3d_state_t *state) { tex_sample(state, persp_shift, 4); }    \
    static void tex_sample_##name##_5(s3d_state_t *state) { tex_sample(state, persp_shift, 5); }    \
    static void tex_sample_##name##_6(s3d_state_t *state) { tex_sample(state, persp_shift, 6); }    \
    static const s3d_tex_sample_func_t tex_samplers_##name[8] = {                                   \
        tex_sample_##name##_0, tex_sample_##name##_1, tex_sample_##name##_2, tex_sample_##name##_3, \
        tex_sample_##name##_4, tex_sample_##name##_5, tex_sample_##name##_6, tex_sample_##name##_6  \
    };

TEX_SAMPLERS(flat, 0)
TEX_SAMPLERS(persp, 12)
TEX_SAMPLERS(persp_375, 8)

#define CLAMP(x)                      \
    do {                              \
        if ((x) & ~0xff)              \
            x = ((x) < 0) ? 0 : 0xff; \
    } while (0)

#define CLAMP_RGBA(r, g, b, a)    \
    if ((r) & ~0xff)              \
        r = ((r) < 0) ? 0 : 0xff; \
    if ((g) & ~0xff)              \
        g = ((g) < 0) ? 0 : 0xff; \
    if ((b) & ~0xff)              \
        b = ((b) < 0) ? 0 : 0xff; \
    if ((a) & ~0xff)              \
        a = ((a) < 0) ? 0 : 0xff;

#define CLAMP_RGB(r, g, b) \
    do {                   \
        if ((r) < 0)       \
            r = 0;         \
        if ((r) > 0xff)    \
            r = 0xff;      \
        if ((g) < 0)       \
            g = 0;         \
        if ((g) > 0xff)    \
            g = 0xff;      \
        if ((b) < 0)       \
            b = 0;         \
        if ((b) > 0xff)    \
            b = 0xff;      \
    } while (0)

static void
dest_pixel_gouraud_shaded_triangle(s3d_state_t *state)
{
    state->dest_rgba.r = state->r >> 7;
    CLAMP(state->dest_rgba.r);

    state->dest_rgba.g = state->g >> 7;
    CLAMP(state->dest_rgba.g);

    state->dest_rgba.b = state->b >> 7;
    CLAMP(state->dest_rgba.b);

    state->dest_rgba.a = state->a >> 7;
    CLAMP(state->dest_rgba.a);
}

static void
dest_pixel_unlit_texture_triangle(s3d_state_t *state)
{
    state->tex_sample(state);

    if (state->cmd_set & CMD_SET_ABC_SRC)
        state->dest_rgba.a = state->a >> 7;
}

static void
dest_pixel_lit_texture_decal(s3d_state_t *state)
{
    int r = state->r >> 7;
    int g = state->g >> 7;
    int b = state->b >> 7;
    int a = state->a >> 7;

    state->tex_sample(state);

    /* The texture covers the lit colour by its alpha. */
    CLAMP_RGBA(r, g, b, a);
    state->dest_rgba.r = S3D_BLEND(state->dest_rgba.r, r, state->dest_rgba.a);
    state->dest_rgba.g = S3D_BLEND(state->dest_rgba.g, g, state->dest_rgba.a);
    state->dest_rgba.b = S3D_BLEND(state->dest_rgba.b, b, state->dest_rgba.a);

    if (state->cmd_set & CMD_SET_ABC_SRC)
        state->dest_rgba.a = state->a >> 7;
}

static void
dest_pixel_lit_texture_reflection(s3d_state_t *state)
{
    state->tex_sample(state);

    state->dest_rgba.r += (state->r >> 7);
    state->dest_rgba.g += (state->g >> 7);
    state->dest_rgba.b += (state->b >> 7);
    if (state->cmd_set & CMD_SET_ABC_SRC)
        state->dest_rgba.a = state->a >> 7;

    CLAMP_RGBA(state->dest_rgba.r, state->dest_rgba.g, state->dest_rgba.b, state->dest_rgba.a);
}

static void
dest_pixel_lit_texture_modulate(s3d_state_t *state)
{
    int r = state->r >> 7;
    int g = state->g >> 7;
    int b = state->b >> 7;
    int a = state->a >> 7;

    state->tex_sample(state);

    CLAMP_RGBA(r, g, b, a);

    state->dest_rgba.r = ((state->dest_rgba.r) * r) >> 8;
    state->dest_rgba.g = ((state->dest_rgba.g) * g) >> 8;
    state->dest_rgba.b = ((state->dest_rgba.b) * b) >> 8;

    if (state->cmd_set & CMD_SET_ABC_SRC)
        state->dest_rgba.a = a;
}

/* Z buffer test of a pixel. z is 16.16. Returns 0 if the pixel is not drawn. */
static __inline int
s3d_z_test(virge_t *virge, const s3d_t *s3d_tri, uint32_t z_addr, uint32_t z)
{
    uint8_t *vram   = virge->svga.vram;
    int      update = 1;
    uint16_t src_z  = Z_READ(z_addr);

    switch (s3d_tri->cmd_set & CMD_SET_ZB_MODE) {
        case 0:
            Z_CLIP(src_z, z >> 16);
            if (update && (s3d_tri->cmd_set & CMD_SET_ZUP))
                Z_WRITE(z_addr, src_z);
            break;
        case CMD_SET_ZB_MUX_Z:
            /* Bit 15 = 1 marks a Z value, then 15 bits of Z. A colour is always replaced. */
            if (src_z & 0x8000) {
                src_z &= 0x7fff;
                Z_CLIP(src_z, z >> 17);
            }
            if (update && (s3d_tri->cmd_set & CMD_SET_ZUP))
                Z_WRITE(z_addr, (z >> 17) | 0x8000);
            update = 0; /* This pass draws no colours. */
            break;
        case CMD_SET_ZB_MUX_DRAW:
            update = (src_z == ((z >> 17) | 0x8000));
            break;
        default:
            break;
    }

    return update;
}

/* Colours and writes a pixel that passed the Z test. */
static __inline void
s3d_draw_pixel(virge_t *virge, const s3d_t *s3d_tri, s3d_state_t *state, uint32_t dest_addr, int x, int y)
{
    uint8_t  *vram = virge->svga.vram;
    const int bpp  = (s3d_tri->cmd_set >> 2) & 7;
    uint32_t  dest_col;

    dest_addr &= virge->vram_mask; /* a picture that runs past the end of memory goes round, as on the GPU */
    state->dest_pixel(state);

    /* Gouraud shaded triangles aren't fogged (ViRGE/VX book p. 19-32). */
    if ((s3d_tri->cmd_set & CMD_SET_FE) && ((s3d_tri->cmd_set >> 27) & 7)) {
        int a = state->a >> 7;
        CLAMP(a);
        state->dest_rgba.r = S3D_BLEND(state->dest_rgba.r, s3d_tri->fog_r, a);
        state->dest_rgba.g = S3D_BLEND(state->dest_rgba.g, s3d_tri->fog_g, a);
        state->dest_rgba.b = S3D_BLEND(state->dest_rgba.b, s3d_tri->fog_b, a);
    }

    /* Beige: no blending into an 8 bpp palettized destination (data book 15.4.8.1). */
    if ((s3d_tri->cmd_set & CMD_SET_ABC_ENABLE) && (bpp != 0)) {
        uint32_t src_col;
        int      src_r = 0;
        int      src_g = 0;
        int      src_b = 0;

        switch (bpp) {
            case 1: /*16 bpp*/
                src_col = *(uint16_t *) &vram[dest_addr & virge->vram_mask];
                RGB15_TO_24(src_col, src_r, src_g, src_b);
                break;
            case 2: /*24 bpp*/
                src_col = (*(uint32_t *) &vram[dest_addr & virge->vram_mask]) & 0xffffff;
                RGB24_TO_24(src_col, src_r, src_g, src_b);
                break;
        }

        state->dest_rgba.r = S3D_BLEND(state->dest_rgba.r, src_r, state->dest_rgba.a);
        state->dest_rgba.g = S3D_BLEND(state->dest_rgba.g, src_g, state->dest_rgba.a);
        state->dest_rgba.b = S3D_BLEND(state->dest_rgba.b, src_b, state->dest_rgba.a);
    }

    switch (bpp) {
        case 0: /*8 bpp*/
            /* Beige: palettized - the index, which a palettized texel gives in its blue
               channel; other sources give their low (blue) byte, as the colour
               registers hold the CLUT index in 8 bpp. */
            vram[dest_addr] = state->dest_rgba.b;
            break;
        case 1: /*16 bpp*/
            RGB15(state->dest_rgba.r, state->dest_rgba.g, state->dest_rgba.b, dest_col, x, y);
            *(uint16_t *) &vram[dest_addr] = dest_col;
            break;
        case 2: /*24 bpp*/
            dest_col                          = RGB24(state->dest_rgba.r, state->dest_rgba.g, state->dest_rgba.b);
            *(uint8_t *) &vram[dest_addr]     = dest_col & 0xff;
            *(uint8_t *) &vram[dest_addr + 1] = (dest_col >> 8) & 0xff;
            *(uint8_t *) &vram[dest_addr + 2] = (dest_col >> 16) & 0xff;
            break;
    }
}

/* 3D line: the pixels of a 2D line. Colours and Z advance with every pixel (measured on a ViRGE/VX). */
static void
s3d_line(virge_t *virge, const s3d_t *s3d_tri, s3d_state_t *state)
{
    const int x_dir  = s3d_tri->tlr ? 1 : -1;
    const int bpp    = (s3d_tri->cmd_set >> 2) & 7;
    const int use_z  = ((s3d_tri->cmd_set & CMD_SET_ZB_MODE) != CMD_SET_ZB_NONE);
    uint32_t  x_pos  = s3d_tri->txs;
    uint32_t  z      = state->base_z << 1;
    int       y      = s3d_tri->tys;
    int       prev_x = 0;

    state->r = state->base_r;
    state->g = state->base_g;
    state->b = state->base_b;
    state->a = state->base_a;

    for (int line = 0; line < s3d_tri->ty01; line++) {
        const int cur_x = (int32_t) x_pos >> 20;
        int       x     = (cur_x == prev_x) ? cur_x : (prev_x + x_dir);
        int       xend  = cur_x;

        if (line == 0)
            x = s3d_tri->lxend0;
        if (line == (s3d_tri->ty01 - 1))
            xend = s3d_tri->lxend1;

        for (; ((xend - x) * x_dir) >= 0; x += x_dir) {
            const uint32_t dest_addr = (s3d_tri->dest_base + (y * s3d_tri->dest_str) + (x * (bpp + 1))) & virge->vram_mask;
            const uint32_t z_addr    = s3d_tri->z_base + (y * s3d_tri->z_str) + (x << 1);
            int            update    = 1;

            CLIP_3D(x, y);

            if (update && (!use_z || s3d_z_test(virge, s3d_tri, z_addr, z))) {
                s3d_draw_pixel(virge, s3d_tri, state, dest_addr, x, y);
                s3_virge_mark(virge, dest_addr);
            }

            z += (uint32_t) s3d_tri->TdZdY << 1;
            state->r += s3d_tri->TdRdY;
            state->g += s3d_tri->TdGdY;
            state->b += s3d_tri->TdBdY;
            state->a += s3d_tri->TdAdY;
            state->pixel_count++;
        }

        prev_x = cur_x;
        x_pos += s3d_tri->TdXdY02;
        y--;
    }
}

static void
tri(virge_t *virge, s3d_t *s3d_tri, s3d_state_t *state, int yc, int32_t dx1, int32_t dx2,
    int render_lane, int render_lanes)
{
    int      x_dir   = s3d_tri->tlr ? 1 : -1;
    int      use_z   = ((s3d_tri->cmd_set & CMD_SET_ZB_MODE) != CMD_SET_ZB_NONE);
    int      y_count = yc;
    int      bpp     = (s3d_tri->cmd_set >> 2) & 7;
    uint32_t dzdx    = (uint32_t) s3d_tri->TdZdX << 1; /* S16.15 like the start value, z counts in 16.16 */
    uint32_t dest_offset;
    uint32_t z_offset;

    dest_offset = s3d_tri->dest_base + (state->y * s3d_tri->dest_str);
    z_offset    = s3d_tri->z_base + (state->y * s3d_tri->z_str);

    if (s3d_tri->cmd_set & CMD_SET_HC) {
        if (state->y < s3d_tri->clip_t)
            return;
        if (state->y > s3d_tri->clip_b) {
            int diff_y = state->y - s3d_tri->clip_b;

            if (diff_y > y_count)
                diff_y = y_count;

            state->base_u += (s3d_tri->TdUdY * diff_y);
            state->base_v += (s3d_tri->TdVdY * diff_y);
            state->base_z += (s3d_tri->TdZdY * diff_y);
            state->base_r += (s3d_tri->TdRdY * diff_y);
            state->base_g += (s3d_tri->TdGdY * diff_y);
            state->base_b += (s3d_tri->TdBdY * diff_y);
            state->base_a += (s3d_tri->TdAdY * diff_y);
            state->base_d += (s3d_tri->TdDdY * diff_y);
            state->base_w += (s3d_tri->TdWdY * diff_y);
            state->x1 += (dx1 * diff_y);
            state->x2 += (dx2 * diff_y);
            state->y -= diff_y;
            dest_offset -= s3d_tri->dest_str * diff_y;
            z_offset -= s3d_tri->z_str * diff_y;
            y_count -= diff_y;
        }
        if ((state->y - y_count) < s3d_tri->clip_t)
            y_count = (state->y - s3d_tri->clip_t) + 1;
    }

    for (; y_count > 0; y_count--) {
        int      x;
        int      xe;
        uint32_t z;

        /* Another lane draws this line. */
        if (((unsigned int) state->y & (unsigned int) (render_lanes - 1)) != (unsigned int) render_lane)
            goto tri_skip_line;

        x  = (state->x1 + ((1 << 20) - 1)) >> 20;
        xe = (state->x2 + ((1 << 20) - 1)) >> 20;
        z  = (state->base_z > 0) ? (state->base_z << 1) : 0;

        if (x_dir < 0) {
            x--;
            xe--;
        }

        if (x != xe && ((x_dir > 0 && x < xe) || (x_dir < 0 && x > xe))) {
            uint32_t dest_addr;
            uint32_t z_addr;
            /* Distance from the edge to the first pixel, in 1/32 pixel */
            int      dx        = (x_dir > 0) ? ((x << 5) - (state->x1 >> 15)) : ((state->x1 >> 15) - (x << 5));
            int      x_offset  = x_dir * (bpp + 1);
            int      xz_offset = x_dir << 1;

            state->r = state->base_r + ((s3d_tri->TdRdX * dx) >> 5);
            state->g = state->base_g + ((s3d_tri->TdGdX * dx) >> 5);
            state->b = state->base_b + ((s3d_tri->TdBdX * dx) >> 5);
            state->a = state->base_a + ((s3d_tri->TdAdX * dx) >> 5);
            state->u = state->base_u + ((s3d_tri->TdUdX * dx) >> 5);
            state->v = state->base_v + ((s3d_tri->TdVdX * dx) >> 5);
            state->w = state->base_w + ((s3d_tri->TdWdX * dx) >> 5);
            state->d = state->base_d + ((s3d_tri->TdDdX * dx) >> 5);
            z += (uint32_t) (((int64_t) s3d_tri->TdZdX * dx) >> 4);

            if (s3d_tri->cmd_set & CMD_SET_HC) {
                if (x_dir > 0) {
                    if (x > s3d_tri->clip_r)
                        goto tri_skip_line;
                    if (xe < s3d_tri->clip_l)
                        goto tri_skip_line;
                    if (xe > s3d_tri->clip_r)
                        xe = s3d_tri->clip_r + 1;
                    if (x < s3d_tri->clip_l) {
                        int diff_x = s3d_tri->clip_l - x;

                        z += (dzdx * diff_x);
                        state->u += (s3d_tri->TdUdX * diff_x);
                        state->v += (s3d_tri->TdVdX * diff_x);
                        state->r += (s3d_tri->TdRdX * diff_x);
                        state->g += (s3d_tri->TdGdX * diff_x);
                        state->b += (s3d_tri->TdBdX * diff_x);
                        state->a += (s3d_tri->TdAdX * diff_x);
                        state->d += (s3d_tri->TdDdX * diff_x);
                        state->w += (s3d_tri->TdWdX * diff_x);

                        x = s3d_tri->clip_l;
                    }
                } else {
                    if (x < s3d_tri->clip_l)
                        goto tri_skip_line;
                    if (xe > s3d_tri->clip_r)
                        goto tri_skip_line;
                    if (xe < s3d_tri->clip_l)
                        xe = s3d_tri->clip_l - 1;
                    if (x > s3d_tri->clip_r) {
                        int diff_x = x - s3d_tri->clip_r;

                        z += (dzdx * diff_x);
                        state->u += (s3d_tri->TdUdX * diff_x);
                        state->v += (s3d_tri->TdVdX * diff_x);
                        state->r += (s3d_tri->TdRdX * diff_x);
                        state->g += (s3d_tri->TdGdX * diff_x);
                        state->b += (s3d_tri->TdBdX * diff_x);
                        state->a += (s3d_tri->TdAdX * diff_x);
                        state->d += (s3d_tri->TdDdX * diff_x);
                        state->w += (s3d_tri->TdWdX * diff_x);

                        x = s3d_tri->clip_r;
                    }
                }
            }

            /* Lanes share these pages: writing only on a change keeps the
               cache line from bouncing between the render threads. */
            if (virge->core)
                vgacore_mark(&virge->svga, dest_offset & virge->vram_mask);
            else if (virge->svga.changedvram[(dest_offset & virge->vram_mask) >> 12] != virge->svga.monitor->mon_changeframecount)
                virge->svga.changedvram[(dest_offset & virge->vram_mask) >> 12] = virge->svga.monitor->mon_changeframecount;

            dest_addr = dest_offset + (x * (bpp + 1));
            z_addr    = z_offset + (x << 1);

            x &= 0xfff;
            xe &= 0xfff;

            for (; x != xe; x = (x + x_dir) & 0xfff) {
                if (!use_z || s3d_z_test(virge, s3d_tri, z_addr, z)) {
                    s3d_draw_pixel(virge, s3d_tri, state, dest_addr, x, state->y);
                }

                z += dzdx;
                state->u += s3d_tri->TdUdX;
                state->v += s3d_tri->TdVdX;
                state->r += s3d_tri->TdRdX;
                state->g += s3d_tri->TdGdX;
                state->b += s3d_tri->TdBdX;
                state->a += s3d_tri->TdAdX;
                state->d += s3d_tri->TdDdX;
                state->w += s3d_tri->TdWdX;
                dest_addr += x_offset;
                z_addr += xz_offset;
                state->pixel_count++;
            }
        }

tri_skip_line:
        state->x1 += dx1;
        state->x2 += dx2;
        state->base_u += s3d_tri->TdUdY;
        state->base_v += s3d_tri->TdVdY;
        state->base_z += s3d_tri->TdZdY;
        state->base_r += s3d_tri->TdRdY;
        state->base_g += s3d_tri->TdGdY;
        state->base_b += s3d_tri->TdBdY;
        state->base_a += s3d_tri->TdAdY;
        state->base_d += s3d_tri->TdDdY;
        state->base_w += s3d_tri->TdWdY;
        state->y--;
        dest_offset -= s3d_tri->dest_str;
        z_offset -= s3d_tri->z_str;
    }
}

static int tex_size[8] = { 4 * 2, 2 * 2, 2 * 2, 1 * 2, 2 / 1, 2 / 1, 1 * 2, 1 * 2 };

/*
 * Parallel S3D rendering.
 *
 * Scanlines are dealt out to lanes: lane L owns every line whose Y has
 * (y & (lanes - 1)) == L, and draws its lines of each queued triangle in
 * queue order. As long as lines of different lanes cannot touch the same
 * bytes of video memory, the lanes need no coordination and the result is
 * the same as drawing the triangles whole, one after another.
 *
 * The FIFO thread makes sure of that when it queues a triangle. Triangles
 * that draw into the same rectangle of one destination (and Z) buffer, and
 * read no texture from inside it, form a batch. A triangle that does not
 * fit the batch gets a barrier: no lane starts it before every lane has
 * finished the triangles ahead of it. A triangle whose own lines could
 * collide is drawn whole by lane 0, with a barrier before and after.
 *
 * Render threads are not tied to lanes. A thread claims a lane, draws what
 * is queued for it, lets go and looks for the next lane with work. One
 * thread can therefore serve every lane while the load is light, a lane
 * stopped at a barrier holds nobody up, and a thread only sleeps when
 * there is nothing it could draw. The FIFO thread wakes the first render
 * thread for whatever it queues, and the others only for a big triangle or
 * a lane that falls behind. Nothing here spins: a host with fewer free
 * cores than render threads just draws more slowly.
 */

/* What a triangle draws to and reads from. */
typedef struct s3d_footprint_t {
    int      min_x;
    int      max_x;
    int      min_y;
    int      max_y;
    int      pixel_bytes;
    int      use_z;
    int      textured;
    uint64_t tex_start;
    uint64_t tex_end;
} s3d_footprint_t;

/*
 * Destination rectangle of a triangle that is drawn without hardware
 * clipping, found by walking its edges the way tri() does. An empty
 * rectangle means that nothing is drawn. Returns 0 if a line leaves the
 * 4096 x 4096 coordinate space, where tri() wraps around.
 */
static int
s3d_triangle_extent(const s3d_t *s3d_tri, s3d_footprint_t *fp)
{
    const int x_dir = s3d_tri->tlr ? 1 : -1;
    uint32_t  x1    = s3d_tri->txs;
    uint32_t  x2    = s3d_tri->txend01;
    int       y     = (int32_t) s3d_tri->tys;

    fp->min_x = 4096;
    fp->max_x = -1;
    fp->min_y = 4096;
    fp->max_y = -1;

    for (int half = 0; half < 2; half++) {
        const int      line_count = half ? s3d_tri->ty12 : s3d_tri->ty01;
        const uint32_t dx2        = half ? s3d_tri->TdXdY12 : s3d_tri->TdXdY01;

        if (half)
            x2 = s3d_tri->txend12;

        for (int line = 0; line < line_count; line++) {
            int x  = ((int32_t) (x1 + ((1 << 20) - 1))) >> 20;
            int xe = ((int32_t) (x2 + ((1 << 20) - 1))) >> 20;

            if (x_dir < 0) {
                x--;
                xe--;
            }

            if ((x_dir > 0) ? (x < xe) : (x > xe)) {
                const int line_min = (x_dir > 0) ? x : (xe + 1);
                const int line_max = (x_dir > 0) ? (xe - 1) : x;

                if ((line_min < 0) || (line_max > 4095) || (y < 0) || (y > 4095))
                    return 0;

                if (line_min < fp->min_x)
                    fp->min_x = line_min;
                if (line_max > fp->max_x)
                    fp->max_x = line_max;
                if (y < fp->min_y)
                    fp->min_y = y;
                if (y > fp->max_y)
                    fp->max_y = y;
            }

            x1 += s3d_tri->TdXdY02;
            x2 += dx2;
            y   = (int32_t) ((uint32_t) y - 1);
        }
    }

    return 1;
}

/* Returns 0 if there is no telling where the triangle draws. */
static int
s3d_triangle_footprint(virge_t *virge, const s3d_t *s3d_tri, s3d_footprint_t *fp)
{
    const int render_command = (s3d_tri->cmd_set >> 27) & 0xf;

    fp->pixel_bytes = ((s3d_tri->cmd_set >> 2) & 7) + 1;
    fp->use_z       = ((s3d_tri->cmd_set & CMD_SET_ZB_MODE) != CMD_SET_ZB_NONE);
    fp->textured    = (render_command == 1) || (render_command == 2) ||
                      (render_command == 5) || (render_command == 6);
    fp->tex_start   = 0;
    fp->tex_end     = 0;

    if ((fp->pixel_bytes > 3) || (render_command == 8))
        return 0;

    if (s3d_tri->cmd_set & CMD_SET_HC) {
        /* tri() draws nothing outside the clipping rectangle, provided
           that it is one. */
        if ((s3d_tri->clip_l > s3d_tri->clip_r) || (s3d_tri->clip_t > s3d_tri->clip_b))
            return 0;

        fp->min_x = s3d_tri->clip_l;
        fp->max_x = s3d_tri->clip_r;
        fp->min_y = s3d_tri->clip_t;
        fp->max_y = s3d_tri->clip_b;
    } else if (!s3d_triangle_extent(s3d_tri, fp))
        return 0;

    if (fp->textured) {
        const int max_d       = (s3d_tri->cmd_set >> 8) & 15;
        const int format      = (s3d_tri->cmd_set >> 5) & 7;
        const int texel_bytes = (format == 0) ? 4 : (((format >= 3) && (format <= 6)) ? 1 : 2);
        uint64_t  level_start = s3d_tri->tex_base;

        if (max_d > 9)
            return 0;

        /* The mip levels follow each other as in s3_virge_triangle(). */
        fp->tex_start = level_start;
        fp->tex_end   = level_start;
        for (int level = max_d; level >= 0; level--) {
            const uint64_t texels = (uint64_t) 1 << (level * 2);

            if ((level_start + (texels * texel_bytes)) > fp->tex_end)
                fp->tex_end = level_start + (texels * texel_bytes);
            level_start += (texels * tex_size[format]) / 2;
        }
        if (s3d_tri->cmd_set & (1 << 14)) /* Flat texture */
            fp->tex_end = fp->tex_start + ((uint64_t) s3d_tri->tex_str << max_d) + ((uint64_t) texel_bytes << max_d);

        if (fp->tex_end > ((uint64_t) virge->vram_mask + 1))
            return 0;
    }

    return 1;
}

static __inline int
s3d_ranges_overlap(uint64_t start_a, uint64_t end_a, uint64_t start_b, uint64_t end_b)
{
    return (start_a < end_b) && (start_b < end_a);
}

/*
 * Works out the memory a batch covers. Returns 0 if lines of different
 * lanes could share bytes: a stride shorter than the lines, a Z buffer on
 * top of the destination, or a buffer that runs past the video memory and
 * wraps around.
 */
static int
s3d_batch_set_ranges(virge_t *virge, s3d_batch_t *batch)
{
    const uint64_t vram_size = (uint64_t) virge->vram_mask + 1;
    const uint64_t line_end  = (uint64_t) batch->max_x + 1;

    if ((line_end * batch->pixel_bytes) > batch->dest_str)
        return 0;

    batch->dest_start = batch->dest_base + ((uint64_t) batch->min_y * batch->dest_str) +
                        ((uint64_t) batch->min_x * batch->pixel_bytes);
    batch->dest_end   = batch->dest_base + ((uint64_t) batch->max_y * batch->dest_str) +
                        (line_end * batch->pixel_bytes);
    if (batch->dest_end > vram_size)
        return 0;

    if (batch->use_z) {
        if ((line_end * 2) > batch->z_str)
            return 0;

        batch->z_start = batch->z_base + ((uint64_t) batch->min_y * batch->z_str) +
                         ((uint64_t) batch->min_x * 2);
        batch->z_end   = batch->z_base + ((uint64_t) batch->max_y * batch->z_str) +
                         (line_end * 2);
        if ((batch->z_end > vram_size) ||
            s3d_ranges_overlap(batch->dest_start, batch->dest_end, batch->z_start, batch->z_end))
            return 0;
    }

    return 1;
}

/* A texture inside the buffers of a batch would change while it is read. */
static int
s3d_batch_texture_outside(const s3d_batch_t *batch, const s3d_footprint_t *fp)
{
    if (!fp->textured)
        return 1;

    if (s3d_ranges_overlap(fp->tex_start, fp->tex_end, batch->dest_start, batch->dest_end))
        return 0;

    return !batch->use_z ||
           !s3d_ranges_overlap(fp->tex_start, fp->tex_end, batch->z_start, batch->z_end);
}

/* Can the lanes draw the triangle alongside what the batch already has? */
static int
s3d_batch_accepts(const s3d_batch_t *batch, const s3d_t *s3d_tri, const s3d_footprint_t *fp)
{
    if (!batch->open || (fp->pixel_bytes != batch->pixel_bytes) ||
        (s3d_tri->dest_base != batch->dest_base) || (s3d_tri->dest_str != batch->dest_str))
        return 0;

    if ((fp->min_x < batch->min_x) || (fp->max_x > batch->max_x) ||
        (fp->min_y < batch->min_y) || (fp->max_y > batch->max_y))
        return 0;

    if (fp->use_z && (!batch->use_z || (s3d_tri->z_base != batch->z_base) ||
                      (s3d_tri->z_str != batch->z_str)))
        return 0;

    return s3d_batch_texture_outside(batch, fp);
}

/*
 * Starts a new batch with a triangle. Returns 0 if the lanes cannot share
 * the triangle at all.
 */
static int
s3d_batch_start(virge_t *virge, const s3d_t *s3d_tri, const s3d_footprint_t *fp)
{
    s3d_batch_t *batch = &virge->s3d_batch;
    s3d_batch_t  next  = { 0 };

    next.open        = 1;
    next.pixel_bytes = fp->pixel_bytes;
    next.dest_base   = s3d_tri->dest_base;
    next.dest_str    = s3d_tri->dest_str;
    next.min_x       = fp->min_x;
    next.max_x       = fp->max_x;
    next.min_y       = fp->min_y;
    next.max_y       = fp->max_y;
    next.use_z       = fp->use_z;
    if (fp->use_z) {
        next.z_base = s3d_tri->z_base;
        next.z_str  = s3d_tri->z_str;
    }

    /*
     * The usual reasons for a new batch are a page flip, a rectangle that
     * grew, or the first triangle that uses the Z buffer. While the frame
     * keeps its shape, carry the rectangle and the Z buffer of the last
     * batch over, so that the triangles to come do not each end up with a
     * barrier until the batch covers the whole frame again.
     */
    if ((batch->pixel_bytes == next.pixel_bytes) && (batch->dest_str == next.dest_str)) {
        s3d_batch_t wide = next;

        wide.min_x = MIN(wide.min_x, batch->min_x);
        wide.max_x = MAX(wide.max_x, batch->max_x);
        wide.min_y = MIN(wide.min_y, batch->min_y);
        wide.max_y = MAX(wide.max_y, batch->max_y);
        if (!wide.use_z && batch->use_z) {
            wide.use_z  = 1;
            wide.z_base = batch->z_base;
            wide.z_str  = batch->z_str;
        }

        if (s3d_batch_set_ranges(virge, &wide) && s3d_batch_texture_outside(&wide, fp)) {
            *batch = wide;
            return 1;
        }
    }

    if (s3d_batch_set_ranges(virge, &next) && s3d_batch_texture_outside(&next, fp)) {
        *batch = next;
        return 1;
    }

    batch->open = 0;
    return 0;
}

/* The lanes that own a line between two Y coordinates. */
static uint8_t
s3d_lanes_between(int lanes, int64_t min_y, int64_t max_y)
{
    uint8_t mask = 0;

    if ((max_y - min_y) >= (lanes - 1))
        return (1 << lanes) - 1;

    for (int64_t y = min_y; y <= max_y; y++)
        mask |= 1 << (y & (lanes - 1));

    return mask;
}

/*
 * Decides how the lanes may draw the triangle that is about to be queued.
 * Returns its S3D_TRI_ flags, and in *lanes the lanes that have lines of it.
 */
static uint8_t
s3d_triangle_plan(virge_t *virge, const s3d_t *s3d_tri, uint8_t *lanes)
{
    s3d_footprint_t fp;
    int64_t         min_y;
    int64_t         max_y;

    *lanes = 1;

    if (virge->render_threads == 1)
        return 0;

    if (!s3d_triangle_footprint(virge, s3d_tri, &fp)) {
        virge->s3d_batch.open = 0;
        return S3D_TRI_BARRIER | S3D_TRI_SOLO;
    }

    /* Of the rectangle, only the lines the triangle itself has count. */
    max_y = (int32_t) s3d_tri->tys;
    min_y = max_y - (s3d_tri->ty01 + s3d_tri->ty12) + 1;
    if (min_y < fp.min_y)
        min_y = fp.min_y;
    if (max_y > fp.max_y)
        max_y = fp.max_y;

    *lanes = s3d_lanes_between(virge->render_threads, min_y, max_y);
    if (!*lanes)
        return 0; /* Nothing to draw, and so nothing to keep apart. */

    if (s3d_batch_accepts(&virge->s3d_batch, s3d_tri, &fp))
        return 0;

    if (s3d_batch_start(virge, s3d_tri, &fp))
        return S3D_TRI_BARRIER;

    *lanes = 1;
    return S3D_TRI_BARRIER | S3D_TRI_SOLO;
}

static void
s3_virge_triangle(virge_t *virge, s3d_t *s3d_tri, int render_lane, int render_lanes)
{
    s3d_state_t state;

    uint32_t tex_base;
    int      c;

    state.pixel_count = 0;

    state.tbu = s3d_tri->tbu << 11;
    state.tbv = s3d_tri->tbv << 11;

    state.max_d = (s3d_tri->cmd_set >> 8) & 15;
    state.log_d = s3d_tri->log_d;
    state.l0    = s3d_tri->l0;

    state.tex_bdr_clr = s3d_tri->tex_bdr_clr;

    state.vram       = virge->svga.vram;
    state.vram_mask  = virge->vram_mask;
    state.tex_nowrap = !(s3d_tri->cmd_set & CMD_SET_TWE) && !s3d_tri->extended;
    state.tex_fetch  = tex_fetchers[(s3d_tri->cmd_set >> 5) & 7];
    state.blend4     = (((s3d_tri->cmd_set >> 5) & 7) >= 3) && (((s3d_tri->cmd_set >> 5) & 7) <= 5);
    state.color0     = s3d_tri->color0;
    state.color1     = s3d_tri->color1;

    state.cmd_set = s3d_tri->cmd_set;

    state.base_u = s3d_tri->tus;
    state.base_v = s3d_tri->tvs;
    state.base_z = s3d_tri->tzs;
    state.base_r = (int32_t) s3d_tri->trs;
    state.base_g = (int32_t) s3d_tri->tgs;
    state.base_b = (int32_t) s3d_tri->tbs;
    state.base_a = (int32_t) s3d_tri->tas;
    state.base_d = s3d_tri->tds;
    state.base_w = s3d_tri->tws;

    tex_base = s3d_tri->tex_base;
    for (c = 9; c >= 0; c--) {
        state.texture[c]    = tex_base;
        state.tex_stride[c] = (s3d_tri->cmd_set & (1 << 14)) ? s3d_tri->tex_str :
                                                               ((tex_size[(s3d_tri->cmd_set >> 5) & 7] << c) >> 1);
        if (c <= state.max_d)
            tex_base += ((1 << (c * 2)) * tex_size[(s3d_tri->cmd_set >> 5) & 7]) / 2;
    }

    switch ((s3d_tri->cmd_set >> 27) & 0xf) {
        case 0:
            state.dest_pixel = dest_pixel_gouraud_shaded_triangle;
            break;
        case 1:
        case 5:
            switch ((s3d_tri->cmd_set >> 15) & 0x3) {
                case 0:
                    state.dest_pixel = dest_pixel_lit_texture_reflection;
                    break;
                case 1:
                    state.dest_pixel = dest_pixel_lit_texture_modulate;
                    break;
                case 2:
                    state.dest_pixel = dest_pixel_lit_texture_decal;
                    break;
                default:
                    return;
            }
            break;
        case 2:
        case 6:
            state.dest_pixel = dest_pixel_unlit_texture_triangle;
            break;
        case 8:
            state.dest_pixel = dest_pixel_gouraud_shaded_triangle;
            s3d_line(virge, s3d_tri, &state);
            virge->s3d_render->lane[render_lane].pixel_count += state.pixel_count;
            return;
        default:
            return;
    }

    {
        int filter = (s3d_tri->cmd_set >> 12) & 7;

        /* V2TPP is Fast Bilinear there. */
        if ((filter == 5) && (virge->chip >= S3_VIRGEDX))
            filter = 6;
        if (!virge->bilinear_enabled)
            filter &= ~2;
        if (!(s3d_tri->cmd_set & (1 << 29)))
            state.tex_sample = tex_samplers_flat[filter];
        else if (s3d_tri->extended)
            state.tex_sample = tex_samplers_persp_375[filter];
        else
            state.tex_sample = tex_samplers_persp[filter];
    }

    state.y  = s3d_tri->tys;
    state.x1 = s3d_tri->txs;
    state.x2 = s3d_tri->txend01;
    tri(virge, s3d_tri, &state, s3d_tri->ty01, s3d_tri->TdXdY02, s3d_tri->TdXdY01,
        render_lane, render_lanes);
    state.x2 = s3d_tri->txend12;
    tri(virge, s3d_tri, &state, s3d_tri->ty12, s3d_tri->TdXdY02, s3d_tri->TdXdY12,
        render_lane, render_lanes);

    virge->s3d_render->lane[render_lane].pixel_count += state.pixel_count;
}

/* Has every lane drawn all the triangles ahead of this ring buffer entry? */
static __inline int
s3d_lanes_reached(virge_t *virge, uint32_t idx)
{
    s3d_render_t *render = virge->s3d_render;

    for (int lane = 0; lane < virge->render_threads; lane++)
        if ((int32_t) (atomic_load(&render->lane[lane].read_idx) - idx) < 0)
            return 0;

    return 1;
}

#define S3D_LANE_IDLE    0 /* Nothing queued. */
#define S3D_LANE_BLOCKED 1 /* At a barrier that another lane has yet to reach. */
#define S3D_LANE_READY   2

static int
s3d_lane_state(virge_t *virge, int lane)
{
    s3d_render_t  *render   = virge->s3d_render;
    const uint32_t read_idx = atomic_load(&render->lane[lane].read_idx);

    if (read_idx == atomic_load(&render->write_idx))
        return S3D_LANE_IDLE;

    if ((virge->s3d_flags[read_idx & RB_MASK] & S3D_TRI_BARRIER) &&
        !s3d_lanes_reached(virge, read_idx))
        return S3D_LANE_BLOCKED;

    return S3D_LANE_READY;
}

/* Is there a lane that the calling thread could draw right now? */
static int
s3d_work_waiting(virge_t *virge)
{
    for (int lane = 0; lane < virge->render_threads; lane++)
        if (!atomic_load(&virge->s3d_render->lane[lane].claimed) &&
            (s3d_lane_state(virge, lane) == S3D_LANE_READY))
            return 1;

    return 0;
}

/* Wakes a render thread, unless it is awake or is being woken already. */
static __inline void
s3d_wake_thread(virge_t *virge, int thread)
{
    s3d_render_t *render = virge->s3d_render;

    if (atomic_load(&render->asleep[thread]) && atomic_exchange(&render->asleep[thread], 0))
        thread_set_event(virge->wake_render_thread[thread]);
}

/* A lane is done with one more ring buffer entry. */
static void
s3d_lane_advance(virge_t *virge, int lane, uint32_t read_idx)
{
    s3d_render_t *render = virge->s3d_render;
    uint32_t      write_idx;
    unsigned int  done_idx;

    atomic_store(&render->lane[lane].read_idx, read_idx);
    write_idx = atomic_load(&render->write_idx);

    /* The FIFO thread waits while a lane is a whole ring behind. Let it
       continue once that lane has caught up by half, not at every entry. */
    if ((write_idx - read_idx) == (RB_SIZE / 2))
        thread_set_event(virge->not_full_event);

    /* The engine is done when the last lane reaches the end of the queue.
       Several lanes can see that happen; the first one reports it. */
    if ((read_idx == write_idx) && !s3d_engine_busy(virge)) {
        done_idx = atomic_load(&render->done_idx);
        if ((done_idx != write_idx) &&
            atomic_compare_exchange_strong(&render->done_idx, &done_idx, write_idx)) {
            /* What an engine reset dropped is not done. */
            if (!virge->engine_reset) {
                virge->subsys_stat |= INT_S3D_DONE;
                virge->irq_pending++;
            }
            thread_set_event(virge->not_full_event); /* See s3d_finish(). */
        }
    }
}

/*
 * Draws what is queued for a lane that the calling thread has claimed, up
 * to the end of the queue or to a barrier that is still closed. Returns
 * nonzero if that got the lane any further.
 */
static int
s3d_lane_run(virge_t *virge, int lane, int *blocked)
{
    s3d_render_t *render = virge->s3d_render;
    int           drawn  = 0;

    while (virge->render_thread_run) {
        const uint32_t read_idx = atomic_load(&render->lane[lane].read_idx);
        const int      slot     = read_idx & RB_MASK;
        const int      state    = s3d_lane_state(virge, lane);
        uint8_t        flags;

        if (state != S3D_LANE_READY) {
            if (state == S3D_LANE_BLOCKED)
                *blocked = 1;
            break;
        }

        flags = virge->s3d_flags[slot];

        /* A barrier has opened: threads that ran out of work because of
           it can come back. */
        if ((flags & S3D_TRI_BARRIER) && atomic_load(&render->barrier_blocked) &&
            atomic_exchange(&render->barrier_blocked, 0)) {
            for (int thread = 0; thread < virge->render_threads; thread++)
                s3d_wake_thread(virge, thread);
        }

        if ((virge->s3d_lanes[slot] & (1 << lane)) && !virge->engine_reset)
            s3_virge_triangle(virge, &virge->s3d_buffer[slot], lane,
                              (flags & S3D_TRI_SOLO) ? 1 : virge->render_threads);
        if (lane == 0)
            virge->tri_count++;

        s3d_lane_advance(virge, lane, read_idx + 1);
        drawn = 1;
    }

    return drawn;
}

static void
s3d_render_thread(void *param)
{
    const s3d_thread_arg_t *arg    = (const s3d_thread_arg_t *) param;
    virge_t                *virge  = arg->virge;
    const int               thread = arg->thread;
    const int               lanes  = virge->render_threads;
    s3d_render_t           *render = virge->s3d_render;

    while (virge->render_thread_run) {
        int drawn   = 0;
        int blocked = 0;

        /* This thread's own lane first, then any other nobody is drawing. */
        for (int i = 0; i < lanes; i++) {
            const int   lane = (thread + i) & (lanes - 1);
            s3d_lane_t *l    = &render->lane[lane];
            int         state;

            if (atomic_load(&l->claimed))
                continue;

            state = s3d_lane_state(virge, lane);
            if (state == S3D_LANE_BLOCKED)
                blocked = 1;
            if ((state != S3D_LANE_READY) || atomic_exchange(&l->claimed, 1))
                continue;

            drawn |= s3d_lane_run(virge, lane, &blocked);
            atomic_store(&l->claimed, 0);
        }

        if (drawn)
            continue;

        /*
         * Nothing to draw. Sleep until the FIFO thread, or a thread that
         * opened a barrier, sets the event. They look at the flags below
         * after they have changed the queue, and the flags go up here
         * before the last look at the queue, so one side always notices
         * the other and no wake-up is lost. Only the first render thread
         * is owed one for every triangle: whichever threads are awake
         * draw for all the lanes.
         */
        thread_reset_event(virge->wake_render_thread[thread]);
        atomic_store(&render->asleep[thread], 1);
        if (blocked)
            atomic_store(&render->barrier_blocked, 1);
        if (virge->render_thread_run && !s3d_work_waiting(virge))
            thread_wait_event(virge->wake_render_thread[thread], -1);
        atomic_store(&render->asleep[thread], 0);
    }
}

static void
s3d_render_init(virge_t *virge)
{
    virge->s3d_render        = (s3d_render_t *) calloc(1, sizeof(s3d_render_t));
    virge->render_thread_run = 1;
    for (int thread = 0; thread < virge->render_threads; thread++)
        virge->wake_render_thread[thread] = thread_create_event();
    virge->wake_main_thread = thread_create_event();
    virge->not_full_event   = thread_create_event();
    for (int thread = 0; thread < virge->render_threads; thread++) {
        virge->render_thread_arg[thread].virge  = virge;
        virge->render_thread_arg[thread].thread = thread;
        virge->render_thread[thread]            = thread_create_named(s3d_render_thread,
                                                                      &virge->render_thread_arg[thread],
                                                                      "s3_virge_render");
    }
}

static void
s3d_render_close(virge_t *virge)
{
    virge->render_thread_run = 0;
    for (int thread = 0; thread < virge->render_threads; thread++)
        thread_set_event(virge->wake_render_thread[thread]);
    for (int thread = 0; thread < virge->render_threads; thread++)
        thread_wait(virge->render_thread[thread]);
    thread_destroy_event(virge->not_full_event);
    thread_destroy_event(virge->wake_main_thread);
    for (int thread = 0; thread < virge->render_threads; thread++)
        thread_destroy_event(virge->wake_render_thread[thread]);
    free(virge->s3d_render);
}

/*
 * Wakes the first render thread for triangles that were queued without
 * doing so. The FIFO thread has to call this whenever it stops queuing
 * triangles: before it waits for room in the ring buffer, and when its own
 * FIFO has run empty.
 */
static void
s3d_wake_pending_flush(virge_t *virge)
{
    if (virge->s3d_wake_pending) {
        virge->s3d_wake_pending = 0;
        s3d_wake_thread(virge, 0);
    }
}

/* ---------------------------------------------------------------- GPU lane */

/*
 * Beige: the "Draw 3D on the host GPU (Vulkan)" option (gpu_raster, or
 * VIRGE_GPU=1). Triangles are not queued for the render threads: the FIFO
 * thread gathers them in a batch and a Vulkan compute kernel
 * (vid_s3_virge_gpu.comp) shades it, tri() and its pixel functions ported
 * operation for operation, so it writes the bytes the CPU would.
 *
 * A batch is what the render threads' lanes may draw side by side (one
 * destination and one Z buffer, rows that share no bytes, no texture read
 * from inside them: s3d_batch_*), so a pixel's bytes belong to one row and
 * one column only. The CPU walks each triangle's lines as tri() does and
 * records a span per line drawn; the kernel gives each pixel of a row one
 * invocation, which walks the row's spans in submission order.
 *
 * The GPU keeps a mirror of VRAM. A flush copies the batch's buffers and
 * textures in, runs the kernel, waits for it and copies the buffers back,
 * storing only the bytes the GPU changed (the CPU may have written others
 * meanwhile, as it may while the render threads draw). A batch is flushed
 * when the next triangle does not fit it, before the 2D engine runs, when
 * the guest asks whether the engine is busy, and once the FIFO thread has
 * had nothing to do for a millisecond. A triangle the kernel cannot take
 * (no telling where it draws, or rows that would alias) is drawn by the CPU
 * on the FIFO thread, after the batch, and the reason is logged.
 *
 * Vulkan is opened at run time (vid_s3_virge_vk.c, the ViRGE's own copy of
 * the plumbing), so a host without it logs that the lane is off and the
 * render threads draw as before. VIRGE_3D_VERIFY=1 shades every batch on
 * the CPU too, serially, keeps the CPU's bytes and logs any difference.
 */
#ifndef VIRGE_GPU_HAVE_VULKAN

static struct s3d_gpu_t *
s3d_gpu_init(UNUSED(virge_t *virge))
{
    pclog("S3 ViRGE GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return NULL;
}

static void
s3d_gpu_close(UNUSED(virge_t *virge))
{
}

static int
s3d_gpu_busy(UNUSED(virge_t *virge))
{
    return 0;
}

static void
s3d_gpu_flush(UNUSED(virge_t *virge))
{
}

static void
s3d_gpu_drop(UNUSED(virge_t *virge))
{
}

static void
s3d_gpu_queue(UNUSED(virge_t *virge))
{
}

static int
s3d_gpu_idle(UNUSED(virge_t *virge), UNUSED(int timed_out))
{
    return 0;
}

static int
s3d_gpu_pending(UNUSED(virge_t *virge))
{
    return 0;
}

#else

#    include <beige/vid_s3_virge_vk.h>
#    include <beige/virge_3d_gpu_spv.h>

#    define S3D_GPU_TRIS  4096
#    define S3D_GPU_SPANS (128 * 1024)
#    define S3D_GPU_ROWS  4096
#    define S3D_GPU_TEXR  64

/* Records as the kernel reads them (std430, every field 4 bytes). */
enum {
    S3D_GPU_A_U,
    S3D_GPU_A_V,
    S3D_GPU_A_Z,
    S3D_GPU_A_R,
    S3D_GPU_A_G,
    S3D_GPU_A_B,
    S3D_GPU_A_A,
    S3D_GPU_A_D,
    S3D_GPU_A_W,
    S3D_GPU_NATTR
};

#    define S3D_GPU_F_NOWRAP  0x001 /* the texture shows once (TWE off, the ViRGE's own mode) */
#    define S3D_GPU_F_BLEND4  0x002 /* Alpha4/Blend4: COLOR0 to COLOR1 */
#    define S3D_GPU_F_FOG     0x004 /* FE on a textured triangle */
#    define S3D_GPU_F_ABC_SRC 0x010
#    define S3D_GPU_F_ABC_EN  0x040
#    define S3D_GPU_F_USE_Z   0x080
#    define S3D_GPU_F_ZUP     0x100
#    define S3D_GPU_F_DITHER  0x200
#    define S3D_GPU_F_XPOS    0x400

enum {
    S3D_GPU_M_GOURAUD,
    S3D_GPU_M_REFLECT,
    S3D_GPU_M_MODULATE,
    S3D_GPU_M_DECAL, /* lit decal: the texture over the lit colour by its alpha */
    S3D_GPU_M_UNLIT
};

/* The kernel's sampler, as s3_virge_triangle() picks tex_sample: filter is
   CMD_SET bits 14-12 after the DX's V2TPP and the bilinear option (7 is 6),
   pshift 0 (flat), 12 (ViRGE) or 8 (own mode). */
typedef struct {
    uint32_t dest_base, dest_str, z_base, z_str;
    int32_t  mode, tfmt, flags, bpp, zfunc, max_d, pshift, filter;
    int32_t  zbmode, log_d, l0, pad0;
    uint32_t tbu, tbv, bdr, fog, color0, color1, pad1, pad2;
    uint32_t lvl[10];
    uint32_t stride[10];
    uint32_t s[S3D_GPU_NATTR];
    int32_t  dx[S3D_GPU_NATTR];
    int32_t  dy[S3D_GPU_NATTR];
} s3d_gpu_tri_t;

/* Pixels [lo, hi) of row y, line n of triangle tri, counted from the
   unclipped first pixel x0, which lies dx 1/32 pixels from the edge. */
typedef struct {
    int32_t lo, hi, tri, n, x0, dx, y, pad;
} s3d_gpu_span_t;

typedef struct {
    uint32_t first, count;
} s3d_gpu_row_t;

_Static_assert(sizeof(s3d_gpu_tri_t) == 71 * 4, "s3d_gpu_tri_t layout");
_Static_assert(sizeof(s3d_gpu_span_t) == 8 * 4, "s3d_gpu_span_t layout");

/* Why a triangle went to the CPU */
enum {
    S3D_GPU_FB_FOOTPRINT, /* no telling where it draws */
    S3D_GPU_FB_ALIAS,     /* its rows would share bytes, or it reads a texture it draws into */
    S3D_GPU_FB_RANGE,     /* a line outside 0-4095 */
    S3D_GPU_FB_SUBMIT,    /* vkQueueSubmit failed */
    S3D_GPU_FB_COUNT
};

static const char *const s3d_gpu_fb_name[S3D_GPU_FB_COUNT] = {
    "no telling where it draws (a 3D line, no clipping rectangle and a line off the 4096 x 4096 space, a texture past VRAM, 32 bpp, or more than 10 mip levels)",
    "its rows would share bytes (stride under a line, Z on top of the destination, past VRAM) or it reads a texture from its own buffers",
    "a line outside 0-4095",
    "vkQueueSubmit failed"
};

typedef struct s3d_gpu_t {
    virge_vk_t vk;
    atomic_int  busy;      /* a batch is waiting to be shaded */
    atomic_int  flush_req; /* the guest asked whether the engine is busy */
    int         verify;

    /* the batch */
    int            ntris, nspans, ntex;
    s3d_t          tri[S3D_GPU_TRIS]; /* for VIRGE_3D_VERIFY */
    s3d_gpu_tri_t  gtri[S3D_GPU_TRIS];
    s3d_gpu_span_t span[S3D_GPU_SPANS];
    uint32_t       tlo[S3D_GPU_TEXR], thi[S3D_GPU_TEXR];
    uint32_t       row_count[S3D_GPU_ROWS], row_first[S3D_GPU_ROWS];
    uint8_t       *snap; /* the bytes the batch's buffers had when they went in */

    /* statistics */
    uint64_t batches, tris, spans, cpu_tris, up_bytes, down_bytes, changed_bytes, us_flush;
    uint64_t fb[S3D_GPU_FB_COUNT];
    uint64_t v_flushes, v_bad;
} s3d_gpu_t;

static struct s3d_gpu_t *
s3d_gpu_init(virge_t *virge)
{
    const uint32_t         vram_size = virge->vram_mask + 1;
    s3d_gpu_t             *g         = (s3d_gpu_t *) calloc(1, sizeof(s3d_gpu_t));
    const virge_vk_desc_t d         = {
                .tag       = "S3 ViRGE GPU",
                .app_name  = "Beige S3 ViRGE",
                .vram_size = vram_size,
                .tex_arena = 4096,
                .rec_size  = { 16, sizeof(s3d_gpu_tri_t) * S3D_GPU_TRIS, sizeof(s3d_gpu_span_t) * S3D_GPU_SPANS,
                               sizeof(s3d_gpu_row_t) * S3D_GPU_ROWS },
                .spv       = (const uint32_t *) virge_gpu_spv,
                .spv_size  = sizeof(virge_gpu_spv),
                .queries   = 0,
                .slots     = 1,
                .push_size = 12,
                .vram      = NULL
    };
    const char *v = getenv("VIRGE_3D_VERIFY");

    if (!g)
        return NULL;
    g->snap = (uint8_t *) malloc(vram_size);
    if (!g->snap || !virge_vk_open(&g->vk, &d)) {
        free(g->snap);
        free(g);
        return NULL;
    }
    g->verify = v && (*v == '1');
    pclog("S3 ViRGE GPU: 3D on the host GPU%s\n", g->verify ? ", every batch compared with the CPU's (VIRGE_3D_VERIFY)" : "");
    return g;
}

static int
s3d_gpu_busy(virge_t *virge)
{
    s3d_gpu_t *g = virge->gpu;

    if (!atomic_load(&g->busy))
        return 0;
    atomic_store(&g->flush_req, 1);
    wake_fifo_thread(virge);
    return 1;
}

static int
s3d_gpu_pending(virge_t *virge)
{
    return virge->gpu && atomic_load(&virge->gpu->busy);
}

/* The engine is done with everything queued: INT_S3D_DONE, as the last
   render lane reports it. */
static void
s3d_gpu_done(virge_t *virge)
{
    virge->subsys_stat |= INT_S3D_DONE;
    virge->irq_pending++;
}

static void
s3d_gpu_fallback(virge_t *virge, int why)
{
    s3d_gpu_t *g = virge->gpu;

    if (!g->fb[why]++)
        virge_vk_log("S3 ViRGE GPU: a triangle drawn on the CPU: %s\n", s3d_gpu_fb_name[why]);
    virge_vk_fallback(&g->vk, (why == S3D_GPU_FB_SUBMIT) ? VIRGE_VK_FB_SUBMIT : VIRGE_VK_FB_NOREGION);
}

/* [lo, hi) of the batch's write ranges, rounded out to dwords and kept in VRAM. */
static int
s3d_gpu_write_ranges(virge_t *virge, uint32_t *lo, uint32_t *hi)
{
    const s3d_batch_t *b    = &virge->s3d_batch;
    const uint64_t     size = (uint64_t) virge->vram_mask + 1;
    int                n    = 0;

    lo[n] = (uint32_t) (b->dest_start & ~3ULL);
    hi[n] = (uint32_t) MIN((b->dest_end + 3) & ~3ULL, size);
    n++;
    if (b->use_z) {
        lo[n] = (uint32_t) (b->z_start & ~3ULL);
        hi[n] = (uint32_t) MIN((b->z_end + 3) & ~3ULL, size);
        n++;
    }
    return n;
}

/* The bytes [lo, hi) of VRAM the GPU changed, copied back from the
   staging buffer; the pages they are in are redrawn. */
static uint64_t
s3d_gpu_store(virge_t *virge, const uint8_t *stage, uint32_t lo, uint32_t hi)
{
    s3d_gpu_t *g       = virge->gpu;
    uint8_t   *vram    = virge->svga.vram;
    uint64_t   changed = 0;

    for (uint32_t a = lo; a < hi; a += 8) {
        uint64_t n, o;

        if ((hi - a) >= 8) {
            memcpy(&n, stage + a, 8);
            memcpy(&o, g->snap + a, 8);
            if (n == o)
                continue;
        }
        for (uint32_t i = a; (i < a + 8) && (i < hi); i++) {
            if (stage[i] != g->snap[i]) {
                vram[i] = stage[i];
                changed++;
                s3_virge_mark(virge, i);
            }
        }
    }
    return changed;
}

/* [*lo, *hi) less [lo2, hi2), which lies wholly before or after its middle */
static void
s3d_gpu_trim(uint32_t *lo, uint32_t *hi, uint32_t lo2, uint32_t hi2)
{
    if ((*lo >= hi2) || (*hi <= lo2))
        return;
    if (*lo < lo2)
        *hi = lo2;
    else
        *lo = MIN(hi2, *hi);
}

/* The texture ranges made disjoint */
static void
s3d_gpu_tex_merge(s3d_gpu_t *g)
{
    int merged;

    do {
        merged = 0;
        for (int i = 0; i < g->ntex; i++) {
            for (int j = i + 1; j < g->ntex; j++) {
                if ((g->tlo[j] <= g->thi[i]) && (g->thi[j] >= g->tlo[i])) {
                    g->tlo[i] = MIN(g->tlo[i], g->tlo[j]);
                    g->thi[i] = MAX(g->thi[i], g->thi[j]);
                    g->tlo[j] = g->tlo[--g->ntex];
                    g->thi[j] = g->thi[g->ntex];
                    merged    = 1;
                    j--;
                }
            }
        }
    } while (merged);
}

/* Shade the batch (on the FIFO thread) and wait for it. */
static void
s3d_gpu_flush(virge_t *virge)
{
    s3d_gpu_t        *g  = virge->gpu;
    virge_vk_slot_t *sl = &g->vk.slot[0];
    uint8_t          *stage;
    uint8_t          *vram = virge->svga.vram;
    s3d_gpu_span_t   *gsp;
    s3d_gpu_row_t    *gr;
    VkCommandBuffer   cb;
    VkBufferCopy      up[S3D_GPU_TEXR + 2], down[2];
    uint32_t          wlo[2], whi[2];
    uint32_t          nrows = 0, at = 0, pc[3];
    int               nw, nup = 0, xmax = 0, chunks;
    uint64_t          t0;

    atomic_store(&g->flush_req, 0);
    if (!g->ntris) {
        atomic_store(&g->busy, 0);
        return;
    }
    t0 = virge_vk_now_us();
    if (!g->nspans)
        goto done;

    stage = (uint8_t *) g->vk.b[VIRGE_VK_B_VSTAGE].map;
    gsp   = (s3d_gpu_span_t *) sl->rech[VIRGE_VK_R_SPANS].map;
    gr    = (s3d_gpu_row_t *) sl->rech[VIRGE_VK_R_ROWS].map;
    cb    = sl->cb;

    memcpy(sl->rech[VIRGE_VK_R_TRIS].map, g->gtri, sizeof(s3d_gpu_tri_t) * g->ntris);

    /* the spans grouped by row, each row in submission order */
    memset(g->row_count, 0, sizeof(g->row_count));
    for (int i = 0; i < g->nspans; i++)
        g->row_count[g->span[i].y]++;
    for (int y = 0; y < S3D_GPU_ROWS; y++) {
        g->row_first[y] = at;
        if (g->row_count[y]) {
            gr[nrows].first = at;
            gr[nrows].count = g->row_count[y];
            nrows++;
        }
        at += g->row_count[y];
    }
    for (int i = 0; i < g->nspans; i++) {
        gsp[g->row_first[g->span[i].y]++] = g->span[i];
        if (g->span[i].hi > xmax)
            xmax = g->span[i].hi;
    }
    chunks = (xmax + 63) / 64;

    /* in: the buffers (also kept to compare with) and the textures, no two
       copies to the same bytes (rounded to dwords, they may touch) */
    nw = s3d_gpu_write_ranges(virge, wlo, whi);
    if (nw == 2) {
        s3d_gpu_trim(&wlo[1], &whi[1], wlo[0], whi[0]);
        if (wlo[1] >= whi[1])
            nw = 1;
    }
    s3d_gpu_tex_merge(g);
    for (int i = 0; i < g->ntex; i++)
        for (int w = 0; w < nw; w++)
            s3d_gpu_trim(&g->tlo[i], &g->thi[i], wlo[w], whi[w]);
    for (int i = 0; i < nw; i++) {
        memcpy(stage + wlo[i], vram + wlo[i], whi[i] - wlo[i]);
        memcpy(g->snap + wlo[i], stage + wlo[i], whi[i] - wlo[i]);
        up[nup].srcOffset = up[nup].dstOffset = wlo[i];
        up[nup].size                          = whi[i] - wlo[i];
        down[i]                               = up[nup];
        g->up_bytes += up[nup].size;
        nup++;
    }
    for (int i = 0; i < g->ntex; i++) {
        if (g->tlo[i] >= g->thi[i])
            continue;
        memcpy(stage + g->tlo[i], vram + g->tlo[i], g->thi[i] - g->tlo[i]);
        up[nup].srcOffset = up[nup].dstOffset = g->tlo[i];
        up[nup].size                          = g->thi[i] - g->tlo[i];
        g->up_bytes += up[nup].size;
        nup++;
    }

    {
        VkCommandBufferBeginInfo bi    = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si    = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             rc[3] = {
            { 0, 0, sizeof(s3d_gpu_tri_t) * g->ntris },
            { 0, 0, sizeof(s3d_gpu_span_t) * g->nspans },
            { 0, 0, sizeof(s3d_gpu_row_t) * nrows }
        };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[VIRGE_VK_B_VSTAGE].buf, g->vk.b[VIRGE_VK_B_VRAM].buf, nup, up);
        for (int i = 0; i < 3; i++)
            g->vk.vkCmdCopyBuffer(cb, sl->rech[VIRGE_VK_R_TRIS + i].buf, sl->rec[VIRGE_VK_R_TRIS + i].buf, 1, &rc[i]);
        virge_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = nrows;
        pc[1] = 0;
        pc[2] = virge->vram_mask;
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, nrows, chunks, 1);
        virge_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[VIRGE_VK_B_VRAM].buf, g->vk.b[VIRGE_VK_B_VSTAGE].buf, nw, down);
        virge_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->fence) != VK_SUCCESS) {
            /* the CPU draws the batch */
            for (int i = 0; i < g->ntris; i++) {
                s3d_gpu_fallback(virge, S3D_GPU_FB_SUBMIT);
                s3_virge_triangle(virge, &g->tri[i], 0, 1);
                g->cpu_tris++;
            }
            goto done;
        }
        g->vk.vkWaitForFences(g->vk.dev, 1, &sl->fence, VK_TRUE, UINT64_MAX);
    }

    if (g->verify) {
        /* serial CPU shading over the same bytes; the CPU's result is kept */
        uint64_t bad = 0, len = 0;
        uint32_t first = 0;

        for (int i = 0; i < g->ntris; i++)
            s3_virge_triangle(virge, &g->tri[i], 0, 1);
        for (int i = 0; i < nw; i++) {
            for (uint32_t a = wlo[i]; a < whi[i]; a++) {
                if (vram[a] != stage[a]) {
                    if (!bad)
                        first = a;
                    bad++;
                }
            }
            len += whi[i] - wlo[i];
        }
        g->v_flushes++;
        if (bad) {
            g->v_bad++;
            if (g->v_bad <= 32)
                pclog("S3 ViRGE 3D verify: batch %llu: %llu of %llu bytes differ (first at %06X: GPU %02X, CPU %02X), %d triangles, %d spans\n",
                      (unsigned long long) g->v_flushes, (unsigned long long) bad, (unsigned long long) len, first,
                      stage[first], vram[first], g->ntris, g->nspans);
        }
        if (!(g->v_flushes & 1023) || (bad && (g->v_bad <= 32)))
            pclog("S3 ViRGE 3D verify: %llu batches compared, %llu differed\n", (unsigned long long) g->v_flushes,
                  (unsigned long long) g->v_bad);
    } else {
        for (int i = 0; i < nw; i++) {
            g->changed_bytes += s3d_gpu_store(virge, stage, wlo[i], whi[i]);
            g->down_bytes += whi[i] - wlo[i];
        }
    }
    g->batches++;
    g->spans += g->nspans;

done:
    g->tris += g->ntris;
    virge->tri_count += g->ntris;
    g->ntris = g->nspans = g->ntex = 0;
    g->us_flush += virge_vk_now_us() - t0;
    atomic_store(&g->busy, 0);
    s3d_gpu_done(virge);
}

/* An engine reset: forget the batch, nothing of it is in the memory yet. */
static void
s3d_gpu_drop(virge_t *virge)
{
    s3d_gpu_t *g = virge->gpu;

    g->ntris = g->nspans = g->ntex = 0;
    atomic_store(&g->flush_req, 0);
    atomic_store(&g->busy, 0);
}

/* The FIFO thread has run dry (or slept <timed_out> a millisecond with
   nothing to do): shade the batch if that is the time. Returns nonzero
   while one is waiting, for the thread to wake in a millisecond. */
static int
s3d_gpu_idle(virge_t *virge, int timed_out)
{
    s3d_gpu_t *g = virge->gpu;

    if (g->ntris && (timed_out || atomic_load(&g->flush_req)))
        s3d_gpu_flush(virge);
    else if (!g->ntris)
        atomic_store(&g->flush_req, 0);
    return g->ntris != 0;
}

/* tri()'s walk over a triangle's lines, recording a span for each line it
   draws (as the kernel's s3d_gpu_span_t). 0 if a line leaves the space the
   kernel's rows cover; nothing is kept then. */
static int
s3d_gpu_spans(s3d_gpu_t *g, const s3d_t *t, int ti)
{
    const int x_dir = t->tlr ? 1 : -1;
    const int hc    = !!(t->cmd_set & CMD_SET_HC);
    const int start = g->nspans;
    uint32_t  x1    = t->txs;
    uint32_t  x2;
    int       y = (int) t->tys;
    int       n = 0;

    for (int half = 0; half < 2; half++) {
        int            yc  = half ? t->ty12 : t->ty01;
        const uint32_t dx1 = t->TdXdY02;
        const uint32_t dx2 = half ? t->TdXdY12 : t->TdXdY01;

        x2 = half ? t->txend12 : t->txend01;
        if (hc) {
            if (y < t->clip_t)
                return 1;
            if (y > t->clip_b) {
                int diff_y = y - t->clip_b;

                if (diff_y > yc)
                    diff_y = yc;
                x1 += dx1 * (uint32_t) diff_y;
                x2 += dx2 * (uint32_t) diff_y;
                y -= diff_y;
                n += diff_y;
                yc -= diff_y;
            }
            if ((y - yc) < t->clip_t)
                yc = (y - t->clip_t) + 1;
        }

        for (; yc > 0; yc--) {
            int x  = ((int32_t) (x1 + ((1 << 20) - 1))) >> 20;
            int xe = ((int32_t) (x2 + ((1 << 20) - 1))) >> 20;

            if (x_dir < 0) {
                x--;
                xe--;
            }

            if ((x != xe) && (((x_dir > 0) && (x < xe)) || ((x_dir < 0) && (x > xe)))) {
                const int       dx  = (x_dir > 0) ? ((x << 5) - (((int32_t) x1) >> 15)) : ((((int32_t) x1) >> 15) - (x << 5));
                const int       x0  = x;
                s3d_gpu_span_t *sp;

                if (hc) {
                    if (x_dir > 0) {
                        if ((x > t->clip_r) || (xe < t->clip_l))
                            goto skip_line;
                        if (xe > t->clip_r)
                            xe = t->clip_r + 1;
                        if (x < t->clip_l)
                            x = t->clip_l;
                    } else {
                        if ((x < t->clip_l) || (xe > t->clip_r))
                            goto skip_line;
                        if (xe < t->clip_l)
                            xe = t->clip_l - 1;
                        if (x > t->clip_r)
                            x = t->clip_r;
                    }
                }

                sp      = &g->span[g->nspans];
                sp->lo  = (x_dir > 0) ? x : (xe + 1);
                sp->hi  = (x_dir > 0) ? xe : (x + 1);
                sp->tri = ti;
                sp->n   = n;
                sp->x0  = x0;
                sp->dx  = dx;
                sp->y   = y;
                sp->pad = 0;
                if ((sp->lo < 0) || (sp->hi > 4096) || (y < 0) || (y >= S3D_GPU_ROWS)) {
                    g->nspans = start;
                    return 0;
                }
                if (sp->lo < sp->hi)
                    g->nspans++;
            }

skip_line:
            x1 += dx1;
            x2 += dx2;
            y--;
            n++;
        }
    }
    return 1;
}

/* The kernel's record of a triangle, as s3_virge_triangle() sets up its
   state. Returns 0 for one that draws nothing. */
static int
s3d_gpu_pack(virge_t *virge, const s3d_t *t, s3d_gpu_tri_t *o)
{
    const uint32_t cmd     = t->cmd_set;
    const int      command = (cmd >> 27) & 0xf;
    const int      fmt     = (cmd >> 5) & 7;
    int            filter  = (cmd >> 12) & 7;
    uint32_t       tex_base;

    memset(o, 0, sizeof(*o));
    switch (command) {
        case 0:
        case 8: /* a 3D line: its footprint sends it to the CPU */
            o->mode = S3D_GPU_M_GOURAUD;
            break;
        case 1:
        case 5:
            switch ((cmd >> 15) & 3) {
                case 0:
                    o->mode = S3D_GPU_M_REFLECT;
                    break;
                case 1:
                    o->mode = S3D_GPU_M_MODULATE;
                    break;
                case 2:
                    o->mode = S3D_GPU_M_DECAL;
                    break;
                default:
                    return 0;
            }
            break;
        case 2:
        case 6:
            o->mode = S3D_GPU_M_UNLIT;
            break;
        default:
            return 0;
    }

    o->dest_base = t->dest_base;
    o->dest_str  = t->dest_str;
    o->z_base    = t->z_base;
    o->z_str     = t->z_str;
    o->tfmt      = fmt;
    if (!(cmd & CMD_SET_TWE) && !t->extended)
        o->flags |= S3D_GPU_F_NOWRAP;
    if ((fmt >= 3) && (fmt <= 5))
        o->flags |= S3D_GPU_F_BLEND4;
    if ((cmd & CMD_SET_FE) && ((cmd >> 27) & 7))
        o->flags |= S3D_GPU_F_FOG;
    if (cmd & CMD_SET_ABC_SRC)
        o->flags |= S3D_GPU_F_ABC_SRC;
    if (cmd & CMD_SET_ABC_ENABLE)
        o->flags |= S3D_GPU_F_ABC_EN;
    if ((cmd & CMD_SET_ZB_MODE) != CMD_SET_ZB_NONE)
        o->flags |= S3D_GPU_F_USE_Z;
    if (cmd & CMD_SET_ZUP)
        o->flags |= S3D_GPU_F_ZUP;
    if (virge->dithering_enabled)
        o->flags |= S3D_GPU_F_DITHER;
    if (t->tlr)
        o->flags |= S3D_GPU_F_XPOS;
    o->bpp    = (cmd >> 2) & 7;
    o->zfunc  = (cmd >> 20) & 7;
    o->zbmode = (cmd >> 24) & 3;
    o->max_d  = (cmd >> 8) & 15;
    o->log_d  = t->log_d;
    o->l0     = (int32_t) t->l0;

    /* as s3_virge_triangle() picks the sampler */
    if ((filter == 5) && (virge->chip >= S3_VIRGEDX))
        filter = 6;
    if (!virge->bilinear_enabled)
        filter &= ~2;
    o->filter = (filter == 7) ? 6 : filter;
    if (!(cmd & (1 << 29)))
        o->pshift = 0;
    else
        o->pshift = t->extended ? 8 : 12;

    o->tbu    = t->tbu << 11;
    o->tbv    = t->tbv << 11;
    o->bdr    = t->tex_bdr_clr;
    o->fog    = (t->fog_r << 16) | (t->fog_g << 8) | t->fog_b;
    o->color0 = t->color0;
    o->color1 = t->color1;

    tex_base = t->tex_base;
    for (int c = 9; c >= 0; c--) {
        o->lvl[c]    = tex_base;
        o->stride[c] = (cmd & (1 << 14)) ? t->tex_str : ((tex_size[fmt] << c) >> 1);
        if (c <= o->max_d)
            tex_base += ((1 << (c * 2)) * tex_size[fmt]) / 2;
    }

    o->s[S3D_GPU_A_U]  = t->tus;
    o->s[S3D_GPU_A_V]  = t->tvs;
    o->s[S3D_GPU_A_Z]  = t->tzs;
    o->s[S3D_GPU_A_R]  = t->trs;
    o->s[S3D_GPU_A_G]  = t->tgs;
    o->s[S3D_GPU_A_B]  = t->tbs;
    o->s[S3D_GPU_A_A]  = t->tas;
    o->s[S3D_GPU_A_D]  = t->tds;
    o->s[S3D_GPU_A_W]  = t->tws;
    o->dx[S3D_GPU_A_U] = t->TdUdX;
    o->dx[S3D_GPU_A_V] = t->TdVdX;
    o->dx[S3D_GPU_A_Z] = t->TdZdX;
    o->dx[S3D_GPU_A_R] = t->TdRdX;
    o->dx[S3D_GPU_A_G] = t->TdGdX;
    o->dx[S3D_GPU_A_B] = t->TdBdX;
    o->dx[S3D_GPU_A_A] = t->TdAdX;
    o->dx[S3D_GPU_A_D] = t->TdDdX;
    o->dx[S3D_GPU_A_W] = t->TdWdX;
    o->dy[S3D_GPU_A_U] = t->TdUdY;
    o->dy[S3D_GPU_A_V] = t->TdVdY;
    o->dy[S3D_GPU_A_Z] = t->TdZdY;
    o->dy[S3D_GPU_A_R] = t->TdRdY;
    o->dy[S3D_GPU_A_G] = t->TdGdY;
    o->dy[S3D_GPU_A_B] = t->TdBdY;
    o->dy[S3D_GPU_A_A] = t->TdAdY;
    o->dy[S3D_GPU_A_D] = t->TdDdY;
    o->dy[S3D_GPU_A_W] = t->TdWdY;
    return 1;
}

/* A texture's bytes join the batch's uploads. 0 if there is no room. */
static int
s3d_gpu_add_tex(s3d_gpu_t *g, uint32_t lo, uint32_t hi)
{
    lo &= ~3u;
    hi = (hi + 3) & ~3u;
    for (int i = 0; i < g->ntex; i++) {
        if ((lo <= g->thi[i]) && (hi >= g->tlo[i])) {
            /* overlapping or touching: one range (merging may make it meet another: harmless) */
            g->tlo[i] = MIN(g->tlo[i], lo);
            g->thi[i] = MAX(g->thi[i], hi);
            return 1;
        }
    }
    if (g->ntex >= S3D_GPU_TEXR)
        return 0;
    g->tlo[g->ntex] = lo;
    g->thi[g->ntex] = hi;
    g->ntex++;
    return 1;
}

/* The triangle in s3d_tri: into the batch, or drawn by the CPU. */
static void
s3d_gpu_queue(virge_t *virge)
{
    s3d_gpu_t      *g = virge->gpu;
    const s3d_t    *t = &virge->s3d_tri;
    s3d_footprint_t fp;
    s3d_gpu_tri_t   gt;
    int             why;

    if (!s3d_gpu_pack(virge, t, &gt)) {
        virge->tri_count++; /* draws nothing (as s3_virge_triangle() returns at once) */
        return;
    }
    if (!s3d_triangle_footprint(virge, t, &fp)) {
        why = S3D_GPU_FB_FOOTPRINT;
        goto cpu;
    }
    if (!s3d_batch_accepts(&virge->s3d_batch, t, &fp)) {
        s3d_gpu_flush(virge);
        if (!s3d_batch_start(virge, t, &fp)) {
            why = S3D_GPU_FB_ALIAS;
            goto cpu;
        }
    }
    if ((g->ntris >= S3D_GPU_TRIS) || ((g->nspans + t->ty01 + t->ty12) > S3D_GPU_SPANS) ||
        (fp.textured && (g->ntex >= S3D_GPU_TEXR)))
        s3d_gpu_flush(virge);
    if (!s3d_gpu_spans(g, t, g->ntris)) {
        why = S3D_GPU_FB_RANGE;
        goto cpu;
    }
    if (fp.textured)
        s3d_gpu_add_tex(g, (uint32_t) fp.tex_start, (uint32_t) fp.tex_end);
    g->gtri[g->ntris] = gt;
    g->tri[g->ntris]  = *t;
    g->ntris++;
    atomic_store(&g->busy, 1);
    return;

cpu:
    s3d_gpu_flush(virge);
    s3d_gpu_fallback(virge, why);
    s3_virge_triangle(virge, &virge->s3d_tri, 0, 1);
    virge->tri_count++;
    g->cpu_tris++;
    s3d_gpu_done(virge);
}

static void
s3d_gpu_close(virge_t *virge)
{
    s3d_gpu_t *g = virge->gpu;

    if (!g)
        return;
    s3d_gpu_flush(virge);
    virge_vk_log("S3 ViRGE GPU: %llu triangles in %llu batches on the GPU (%llu spans), %llu on the CPU; %llu KB up, %llu KB back "
               "(%llu KB changed), %llu us flushing\n",
               (unsigned long long) (g->tris - g->cpu_tris), (unsigned long long) g->batches, (unsigned long long) g->spans,
               (unsigned long long) g->cpu_tris, (unsigned long long) (g->up_bytes >> 10), (unsigned long long) (g->down_bytes >> 10),
               (unsigned long long) (g->changed_bytes >> 10), (unsigned long long) g->us_flush);
    for (int i = 0; i < S3D_GPU_FB_COUNT; i++)
        if (g->fb[i])
            virge_vk_log("S3 ViRGE GPU: %llu triangles on the CPU: %s\n", (unsigned long long) g->fb[i], s3d_gpu_fb_name[i]);
    if (g->verify)
        virge_vk_log("S3 ViRGE 3D verify: %llu batches compared, %llu differed\n", (unsigned long long) g->v_flushes,
                   (unsigned long long) g->v_bad);
    virge_vk_close(&g->vk);
    free(g->snap);
    free(g);
    virge->gpu = NULL;
}

#endif

/* The engine draws one command after the other: lets the FIFO thread wait until all triangles are drawn. */
static void
s3d_finish(virge_t *virge)
{
    while (s3d_engine_busy(virge)) {
        s3d_wake_pending_flush(virge);
        thread_reset_event(virge->not_full_event);
        if (s3d_engine_busy(virge))
            thread_wait_event(virge->not_full_event, -1);
    }
}

static void
queue_triangle(virge_t *virge)
{
    s3d_render_t  *render    = virge->s3d_render;
    const uint32_t write_idx = atomic_load(&render->write_idx);
    const int      slot      = write_idx & RB_MASK;
    uint8_t        flags;
    int            big;

    /* Beige: the GPU lane gathers triangles in its batch */
    if (virge->gpu) {
        s3d_gpu_queue(virge);
        return;
    }

    while (s3d_ring_full(virge)) {
        s3d_wake_pending_flush(virge);
        thread_reset_event(virge->not_full_event);
        if (s3d_ring_full(virge))
            thread_wait_event(virge->not_full_event, -1); /*Wait for room in ringbuffer*/
    }

    flags                   = s3d_triangle_plan(virge, &virge->s3d_tri, &virge->s3d_lanes[slot]);
    virge->s3d_flags[slot]  = flags;
    virge->s3d_buffer[slot] = virge->s3d_tri;
    atomic_store(&render->write_idx, write_idx + 1);

    /*
     * The first render thread draws for every lane while the others sleep.
     * If it is asleep too, let a few triangles come together before waking
     * it: a thread that is woken for each one spends more time on that than
     * on drawing when the host has no core to spare. An awake thread finds
     * the triangle by itself.
     */
    if (!atomic_load(&render->asleep[0]))
        virge->s3d_wake_pending = 0;
    else if (++virge->s3d_wake_pending >= S3D_WAKE_BATCH)
        s3d_wake_pending_flush(virge);

    /* The others join in for a big triangle, or when their lane falls behind. */
    big = !(flags & S3D_TRI_SOLO) && ((virge->s3d_tri.ty01 + virge->s3d_tri.ty12) >= S3D_WAKE_LINES);
    for (int thread = 1; thread < virge->render_threads; thread++)
        if (big || (((write_idx + 1) - atomic_load(&render->lane[thread].read_idx)) >= S3D_WAKE_BACKLOG))
            s3d_wake_thread(virge, thread);
}

static void
s3_virge_hwcursor_draw(svga_t *svga, int displine)
{
    virge_t *virge = (virge_t *) svga->priv;
    int      x;
    uint16_t dat[2] = { 0, 0 };
    int      xx;
    int      offset = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    uint32_t fg;
    uint32_t bg;
    uint32_t vram_mask = virge->vram_mask;

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;

    switch (svga->bpp) {
        default:
            if (!VIRGE_IS_GX2_CORE(virge)) {
                fg = svga->pallook[virge->hwc_fg_col & 0xff];
                bg = svga->pallook[virge->hwc_bg_col & 0xff];
                break;
            }
            fallthrough;

        case 15:
            if (!VIRGE_IS_GX2_CORE(virge)) {
                fg = video_15to32[virge->hwc_fg_col & 0xffff];
                bg = video_15to32[virge->hwc_bg_col & 0xffff];
                break;
            }
            fallthrough;

        case 16:
            if (!VIRGE_IS_GX2_CORE(virge)) {
                fg = video_16to32[virge->hwc_fg_col & 0xffff];
                bg = video_16to32[virge->hwc_bg_col & 0xffff];
                break;
            }
            fallthrough;

        case 24:
        case 32:
            fg = virge->hwc_fg_col;
            bg = virge->hwc_bg_col;
            break;
    }

    for (x = 0; x < 64; x += 16) {
        dat[0] = (svga->vram[svga->hwcursor_latch.addr & vram_mask] << 8) |
                 svga->vram[(svga->hwcursor_latch.addr + 1) & vram_mask];
        dat[1] = (svga->vram[(svga->hwcursor_latch.addr + 2) & vram_mask] << 8) |
                 svga->vram[(svga->hwcursor_latch.addr + 3) & vram_mask];

        if (svga->crtc[0x55] & 0x10) {
            /*X11*/
            for (xx = 0; xx < 16; xx++) {
                if (offset >= svga->hwcursor_latch.x) {
                    if (VIRGE_IS_GX2_CORE(virge))
                        dat[0] ^= 0x8000;

                    if (dat[0] & 0x8000)
                        svga->monitor->target_buffer->line[displine][offset + svga->x_add] = (dat[1] & 0x8000) ? fg : bg;
                }

                offset++;

                dat[0] <<= 1;
                dat[1] <<= 1;
            }
        } else {
            /*Windows*/
            for (xx = 0; xx < 16; xx++) {
                if (offset >= svga->hwcursor_latch.x) {
                    if (!(dat[0] & 0x8000))
                        svga->monitor->target_buffer->line[displine][offset + svga->x_add] = (dat[1] & 0x8000) ? fg : bg;
                    else if (dat[1] & 0x8000)
                        svga->monitor->target_buffer->line[displine][offset + svga->x_add] ^= 0xffffff;
                }

                offset++;

                dat[0] <<= 1;
                dat[1] <<= 1;
            }
        }

        svga->hwcursor_latch.addr += 4;
    }

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;
}

/* The stored Y, U/Cb and V/Cr bytes of a pixel, laid out like the chroma key registers, for chroma keying (the 16-bit
   RGB formats keep their stored value there for the key bit, XRGB-32 its X byte). */
#define YUV_RAW(i, y, u, v) kyuv[i] = ((uint32_t) (y) << 16) | ((uint32_t) (u) << 8) | (uint32_t) (v)

#define YUV_PIXEL(i, y, dr, dg, db)     \
    do {                                \
        b[i] = ((y) + (dr) + 128) >> 8; \
        CLAMP(b[i]);                    \
        g[i] = ((y) - (dg) + 128) >> 8; \
        CLAMP(g[i]);                    \
        r[i] = ((y) + (db) + 128) >> 8; \
        CLAMP(r[i]);                    \
    } while (0)

/* YCbCr-16 (4:2:2), 16-240 input range: Y0 Cb Y1 Cr, ITU-R BT.601 studio range (as measured on a ViRGE/VX).
   x256: luma 1.164, Cr to red 1.596, Cb and Cr to green 0.392 and 0.813, Cb to blue 2.017. */
#define DECODE_YCbCr()                                    \
    do {                                                  \
        for (uint8_t c = 0; c < 2; c++) {                 \
            int y0 = 298 * (src[0] - 16);                 \
            int cb = src[1] - 128;                        \
            int y1 = 298 * (src[2] - 16);                 \
            int cr = src[3] - 128;                        \
            YUV_RAW(x_write, src[0], src[1], src[3]);     \
            YUV_RAW(x_write + 1, src[2], src[1], src[3]); \
            src += 4;                                     \
                                                          \
            YUV_PIXEL(x_write, y0, 409 * cr,              \
                      100 * cb + 208 * cr, 516 * cb);     \
            YUV_PIXEL(x_write + 1, y1, 409 * cr,          \
                      100 * cb + 208 * cr, 516 * cb);     \
                                                          \
            x_write = (x_write + 2) & 7;                  \
        }                                                 \
    } while (0)

/* YUV (2:1:1): Y0 U Y2 V for four pixels, each luma sample shown on two pixels, U and V as in YUV-16 (as measured on a
   ViRGE/VX). */
#define DECODE_YUV211()                                                 \
    do {                                                                \
        int y0 = src[0] << 8;                                           \
        int u  = (int8_t) src[1];                                       \
        int y2 = src[2] << 8;                                           \
        int v  = (int8_t) src[3];                                       \
        YUV_RAW(x_write, src[0], src[1], src[3]);                       \
        YUV_RAW(x_write + 1, src[0], src[1], src[3]);                   \
        YUV_RAW(x_write + 2, src[2], src[1], src[3]);                   \
        YUV_RAW(x_write + 3, src[2], src[1], src[3]);                   \
        src += 4;                                                       \
                                                                        \
        YUV_PIXEL(x_write, y0, 359 * v, 88 * u + 183 * v, 454 * u);     \
        YUV_PIXEL(x_write + 1, y0, 359 * v, 88 * u + 183 * v, 454 * u); \
        YUV_PIXEL(x_write + 2, y2, 359 * v, 88 * u + 183 * v, 454 * u); \
        YUV_PIXEL(x_write + 3, y2, 359 * v, 88 * u + 183 * v, 454 * u); \
                                                                        \
        x_write = (x_write + 4) & 7;                                    \
    } while (0)

/* YUV-16 (4:2:2): Y0 U Y1 V, full-range luma and signed U and V ("-128 to 127 input range" in the ViRGE book), BT.601
   matrix (as measured on a ViRGE/VX). x256: V to red 1.402, U and V to green 0.344 and 0.714, U to blue 1.772. */
#define DECODE_YUV422()                                   \
    do {                                                  \
        for (uint8_t c = 0; c < 2; c++) {                 \
            int y0 = src[0] << 8;                         \
            int u  = (int8_t) src[1];                     \
            int y1 = src[2] << 8;                         \
            int v  = (int8_t) src[3];                     \
            YUV_RAW(x_write, src[0], src[1], src[3]);     \
            YUV_RAW(x_write + 1, src[2], src[1], src[3]); \
            src += 4;                                     \
                                                          \
            YUV_PIXEL(x_write, y0, 359 * v,               \
                      88 * u + 183 * v, 454 * u);         \
            YUV_PIXEL(x_write + 1, y1, 359 * v,           \
                      88 * u + 183 * v, 454 * u);         \
                                                          \
            x_write = (x_write + 2) & 7;                  \
        }                                                 \
    } while (0)

#define DECODE_RGB555()                                                         \
    do {                                                                        \
        for (uint8_t c = 0; c < 4; c++) {                                       \
            uint16_t dat;                                                       \
                                                                                \
            dat = *(uint16_t *) src;                                            \
            src += 2;                                                           \
                                                                                \
            r[x_write + c]    = ((dat & 0x001f) << 3) | ((dat & 0x001f) >> 2);  \
            g[x_write + c]    = ((dat & 0x03e0) >> 2) | ((dat & 0x03e0) >> 7);  \
            b[x_write + c]    = ((dat & 0x7c00) >> 7) | ((dat & 0x7c00) >> 12); \
            kyuv[x_write + c] = dat;                                            \
        }                                                                       \
        x_write = (x_write + 4) & 7;                                            \
    } while (0)

#define DECODE_RGB565()                                                         \
    do {                                                                        \
        for (uint8_t c = 0; c < 4; c++) {                                       \
            uint16_t dat;                                                       \
                                                                                \
            dat = *(uint16_t *) src;                                            \
            src += 2;                                                           \
                                                                                \
            r[x_write + c]    = ((dat & 0x001f) << 3) | ((dat & 0x001f) >> 2);  \
            g[x_write + c]    = ((dat & 0x07e0) >> 3) | ((dat & 0x07e0) >> 9);  \
            b[x_write + c]    = ((dat & 0xf800) >> 8) | ((dat & 0xf800) >> 13); \
            kyuv[x_write + c] = dat;                                            \
        }                                                                       \
        x_write = (x_write + 4) & 7;                                            \
    } while (0)

#define DECODE_RGB888()                   \
    do {                                  \
        for (uint8_t c = 0; c < 4; c++) { \
            r[x_write + c] = src[0];      \
            g[x_write + c] = src[1];      \
            b[x_write + c] = src[2];      \
            src += 3;                     \
        }                                 \
        x_write = (x_write + 4) & 7;      \
    } while (0)

#define DECODE_XRGB8888()                 \
    do {                                  \
        for (uint8_t c = 0; c < 4; c++) { \
            r[x_write + c]    = src[0];   \
            g[x_write + c]    = src[1];   \
            b[x_write + c]    = src[2];   \
            kyuv[x_write + c] = src[3];   \
            src += 4;                     \
        }                                 \
        x_write = (x_write + 4) & 7;      \
    } while (0)

#define OVERLAY_SAMPLE()               \
    do {                               \
        switch (virge->streams.sdif) { \
            case 1:                    \
                DECODE_YCbCr();        \
                break;                 \
            case 2:                    \
                DECODE_YUV422();       \
                break;                 \
            case 3:                    \
                DECODE_RGB555();       \
                break;                 \
            case 4:                    \
                DECODE_YUV211();       \
                break;                 \
            case 5:                    \
                DECODE_RGB565();       \
                break;                 \
            case 6:                    \
                DECODE_RGB888();       \
                break;                 \
            case 7:                    \
            default:                   \
                DECODE_XRGB8888();     \
                break;                 \
        }                              \
    } while (0)

/* Blend modes (MM81A0 26-24 = 010b, 011b): (Pp x Kp + Ps x Ks) / 8 per colour. */
static uint32_t
s3_virge_blend(uint32_t pri, uint32_t sec, int kp, int ks)
{
    uint32_t out = 0;

    for (int sh = 0; sh < 24; sh += 8) {
        int c = ((((pri >> sh) & 0xff) * kp) + (((sec >> sh) & 0xff) * ks)) >> 3;

        out |= (uint32_t) MIN(c, 0xff) << sh;
    }

    return out;
}

static uint32_t
s3_virge_pri_pixel(const virge_t *virge, uint32_t addr)
{
    svga_t        *svga = (svga_t *) &virge->svga;
    const uint32_t mask = virge->vram_mask;
    const uint32_t b0   = svga->vram[addr & mask];
    const uint32_t b1   = svga->vram[(addr + 1) & mask];
    const uint32_t b2   = svga->vram[(addr + 2) & mask];

    switch ((virge->streams.pri_ctrl >> 24) & 7) {
        case 0: /* RGB-8 (CLUT) */
            return virge->core ? (svga->pallook[b0 & svga->dac_mask] & 0xffffff) : svga->map8[b0 & svga->dac_mask];
        case 3: /* KRGB-16 (1.5.5.5) */
            return virge->core ? (video_15to32[b0 | (b1 << 8)] & 0xffffff) : svga->conv_16to32(svga, b0 | (b1 << 8), 15);
        case 5: /* RGB-16 (5.6.5) */
            return virge->core ? (video_16to32[b0 | (b1 << 8)] & 0xffffff) : svga->conv_16to32(svga, b0 | (b1 << 8), 16);
        default: /* RGB-24 (8.8.8), XRGB-32 (X.8.8.8) */
            return b0 | (b1 << 8) | (b2 << 16);
    }
}

/* One line of a primary stream stretched by 2: every stored pixel on two output pixels, or with interpolation the stored
   pixel and its average with the next one (as measured on a ViRGE/VX); n output pixels from the stored ones at addr
   (Beige: for either core). */
static void
s3_virge_pri_stretch_line(const virge_t *virge, uint32_t *p, uint32_t addr, int n)
{
    static const uint8_t bytes[8] = { 1, 1, 1, 2, 1, 2, 3, 4 };
    const int            bpp      = bytes[(virge->streams.pri_ctrl >> 24) & 7];
    const bool           interp   = ((virge->streams.pri_ctrl >> 28) & 7) == 2;
    uint32_t             px       = s3_virge_pri_pixel(virge, addr);

    for (int x = 0; x < n; x += 2) {
        const uint32_t next = s3_virge_pri_pixel(virge, addr + ((x >> 1) + 1) * bpp);

        p[x] = px;
        if ((x + 1) < n)
            p[x + 1] = interp ? s3_virge_blend(px, next, 4, 4) : px;
        px = next;
    }
}

/* linedbl shows every stored line twice. */
static void
s3_virge_render_pri_stretch(svga_t *svga)
{
    static const uint8_t bytes[8] = { 1, 1, 1, 2, 1, 2, 3, 4 };
    const virge_t       *virge    = (const virge_t *) svga->priv;
    const int            bpp      = bytes[(virge->streams.pri_ctrl >> 24) & 7];
    const uint32_t       addr     = svga->memaddr;
    const uint32_t       last     = addr + (((uint32_t) svga->hdisp >> 1) * bpp);
    const int            y        = svga->displine + svga->y_add;
    bitmap_t            *target   = svga->monitor->target_buffer;
    bool                 changed  = !!svga->fullchange;

    if ((target == NULL) || (y < 0) || (y >= target->h) || (target->line[y] == NULL))
        return;

    for (uint32_t page = addr >> 12; page <= (last >> 12); page++)
        changed |= !!svga->changedvram[page & (svga->vram_display_mask >> 12)];
    if (!changed)
        return;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    s3_virge_pri_stretch_line(virge, &target->line[y][svga->x_add], addr, MIN(svga->hdisp, target->w - svga->x_add));
}

/* Beige: where the displayed primary stream starts and its bytes a line, as whichever core draws it has them (the new
   one's: s3_virge_core_timing()). */
static uint32_t
s3_virge_pri_base(const virge_t *virge, uint32_t *stride)
{
    const svga_t *svga = &virge->svga;

    if (virge->core) {
        const vgacore_t *c = (const vgacore_t *) svga->vgacore;

        *stride = (virge->chip < S3_VIRGEGX2) ? virge->streams.pri_stride : (((uint32_t) svga->crtc[0x13] | c->ext.row_hi) << 3);
        if (!*stride)
            *stride = 0x100 << 3;
        if (c->ext.fb) /* the ViRGE to the DX's own stream, the GX2's MM81C0/MM81C4 */
            return c->ext.fb_start;
        return ((((uint32_t) svga->crtc[0x0c] << 8) | svga->crtc[0x0d]) | ((uint32_t) s3_virge_ma_ext(virge) << 16)) << 2;
    }
    *stride = (virge->chip < S3_VIRGEGX2) ? virge->streams.pri_stride : (svga->rowoffset << 3);
    return svga->memaddr_latch << 2;
}

/* Colour key or key bit on the primary stream up to the DX/GX: true shows the secondary stream. */
static bool
s3_virge_colorkey(virge_t* virge, uint32_t x, uint32_t y)
{
    svga_t* svga = &virge->svga;
    uint8_t comp_r = 0, comp_g = 0, comp_b = 0;
    uint8_t r = 0, g = 0, b = 0;
    uint8_t bytes_per_pel = 1;
    uint8_t shift = ((virge->streams.chroma_ctrl >> 24) & 7) ^ 7;
    bool is15bpp = false;

    uint32_t stride;
    uint32_t base_addr = s3_virge_pri_base(virge, &stride);

    /* Format as in MM8180 26-24. */
    const int format = (virge->streams.pri_ctrl >> 24) & 7;

    bool alpha_key = false;

    if (!virge->color_key_enabled)
        return true;

    if (y > 2048)
        return true;
    if (s3_virge_pri_stretch(virge)) {
        x >>= 1;
        y >>= 1;
    }

    if (!(virge->streams.chroma_ctrl & (1 << 28))) {
        /* Key disabled: a ViRGE/VX has no key bit on the primary stream and always shows it (measured; DB025 has no
           KRGB-16). On the others the K bit of a KRGB-16 pixel decides, 0 shows the secondary stream (DB019); the top bit
           of an RGB-16 pixel or an 8 bpp index works the same way on a Trio64V+. */
        if (virge->chip == S3_VIRGEVX)
            return false;
        if ((format == 3) || (format == 5))
            return !(svga->vram[(base_addr + (stride * y) + x * 2 + 1) & svga->vram_mask] & 0x80);
        if (format == 0)
            return !(svga->vram[(base_addr + (stride * y) + x) & svga->vram_mask] & 0x80);
        return true;
    }

    comp_r = (virge->streams.chroma_ctrl >> 16) & 0xFF;
    comp_g = (virge->streams.chroma_ctrl >> 8) & 0xFF;
    comp_b = (virge->streams.chroma_ctrl) & 0xFF;

    if (format == 7)
        bytes_per_pel = 4;
    else if (format == 6)
        bytes_per_pel = 3;
    else if ((format == 5) || (format == 3)) {
        bytes_per_pel = 2;
        is15bpp       = (format == 3);
    }

    if (virge->chip >= S3_VIRGEDX && bytes_per_pel == 1) {
        /* Note for DX/GX:
            If Bit 28 of Color/Chroma Key Control is 1:
                Bit 29 = 0: Select color keying
                Bit 29 = 1: Select alpha keying (lowest 8 bits of register used for compare)
        */
        uint8_t index = virge->streams.chroma_ctrl & 0xFF;
        alpha_key     = !!(virge->streams.chroma_ctrl & (1 << 29));

        if (alpha_key)
            comp_r = comp_g = comp_b = index;
    }

    if (alpha_key) {
        uint8_t index = svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
        return !!((index >> shift) == (comp_r >> shift));
    } else {
        switch (bytes_per_pel) {
            case 1: {
                uint8_t index = svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
                /* With the 8-bit CLUT (VX CR55 bit 6) the entries already hold 8 bits. */
                const int sh = (svga->ramdac_type == RAMDAC_8BIT) ? 0 : 2;

                r = svga->vgapal[index].r << sh;
                g = svga->vgapal[index].g << sh;
                b = svga->vgapal[index].b << sh;
                break;
            }
            case 2: {
                uint16_t col = *(uint16_t*)&svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
                if (is15bpp) {
                    r = ((col >> 10) & 0x1f) << 3;
                    g = ((col >> 5) & 0x1f) << 3;
                    b = (col & 0x1f) << 3;
                } else {
                    r = ((col >> 11) & 0x1f) << 3;
                    g = ((col >> 5) & 0x3f) << 2;
                    b = (col & 0x1f) << 3;
                }
                break;
            }
            case 3: {
                uint8_t *col = &svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
                b            = col[0];
                g            = col[1];
                r            = col[2];
                break;
            }
            case 4: {
                uint32_t col = *(uint32_t*)&svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
                r = (col >> 16) & 0xFF;
                g = (col >> 8) & 0xFF;
                b = col & 0xFF;
                break;
            }
        }

        r >>= shift;
        g >>= shift;
        b >>= shift;
        comp_r >>= shift;
        comp_g >>= shift;
        comp_b >>= shift;

        return (r == comp_r) && (g == comp_g) && (b == comp_b);
    }

    return true;
}

/* Colour or chroma key on the secondary stream (MM81A0 26-24 = 110b): a YUV or YCbCr pixel matches when its stored
   bytes lie within MM8184 and MM8194 (inclusive, the precision field is not used), an RGB pixel when it equals the
   colour in MM8184 in the bits the precision field selects.
   With the key disabled (MM8184 bit 28 = 0) the K bit of a KRGB-16 pixel decides: 0 shows the primary stream (DB019).
   The other 16-bit formats have the bit in the same place: the top bit of red in RGB-16, of U/Cb for the first and V/Cr
   for the second pixel of a 4:2:2 pair (as measured on a Trio64V+). A ViRGE/VX takes the bit from fewer pixels: pixel 0
   of 4 for the even ones and pixel 2 for the odd ones, and from XRGB-32 the top bit of green of the first pixel of a pair
   (measured; DB025 has no KRGB-16). i = source pixel, ns = source pixels decoded. */
static int
s3_virge_sec_key(const virge_t *virge, uint32_t sec, int i, int ns)
{
    const uint32_t yuv  = virge->ovl_key[i];
    const uint32_t lo   = virge->streams.chroma_ctrl;
    const uint32_t hi   = virge->streams.chroma_upper_bound;
    const int      sdif = virge->streams.sdif;

    if (!virge->color_key_enabled)
        return 0;

    if (!(lo & (1 << 28))) {
        if (virge->chip == S3_VIRGEVX) {
            if ((sdif == 1) || (sdif == 2) || (sdif == 3) || (sdif == 5))
                return !(virge->ovl_key[MIN((i & ~3) + ((i & 1) << 1), ns - 1)] & 0x8000);
            if (sdif == 7)
                return !(virge->ovl_pix[i & ~1] & 0x8000);
        } else {
            if ((sdif == 3) || (sdif == 5))
                return !(yuv & 0x8000);
            if ((sdif == 1) || (sdif == 2))
                return !(yuv & ((i & 1) ? 0x0080 : 0x8000));
        }
        return 0;
    }

    if ((sdif == 1) || (sdif == 2) || (sdif == 4)) {
        for (int sh = 0; sh < 24; sh += 8) {
            const uint32_t c = (yuv >> sh) & 0xff;

            if ((c < ((lo >> sh) & 0xff)) || (c > ((hi >> sh) & 0xff)))
                return 0;
        }
        return 1;
    }

    const int      shift = ((lo >> 24) & 7) ^ 7;
    const uint32_t mask  = ((0xffu >> shift) << shift) * 0x010101u;

    return (sec & mask) == (lo & mask);
}

/* The GX2 and later's primary stream depth. */
static int
s3_virge_pri_bpp(const virge_t *virge)
{
    return virge->core ? virge->fmt.bpp : virge->svga.bpp;
}

/* Stored primary stream pixel at screen position x, y, for keying on the GX2 and later: the index at 8 bpp, else RGB
   padded with zeros to 8 bits per colour; alpha = K bit (15 bpp) or X byte (32 bpp). */
static uint32_t
s3_virge_gx2_pri_pixel(const virge_t *virge, uint32_t x, uint32_t y, uint32_t *alpha)
{
    const svga_t  *svga  = &virge->svga;
    const int      bpp   = s3_virge_pri_bpp(virge);
    const uint32_t bytes = (bpp + 7) >> 3;
    uint32_t       stride;
    const uint32_t base = s3_virge_pri_base(virge, &stride);
    const uint32_t addr = base + (stride * y) + (x * bytes);
    uint32_t       dat  = 0;

    for (uint32_t c = 0; c < bytes; c++)
        dat |= (uint32_t) svga->vram[(addr + c) & svga->vram_mask] << (c << 3);

    *alpha = 0;
    switch (bpp) {
        case 15:
            *alpha = dat >> 15;
            return ((dat & 0x7c00) << 9) | ((dat & 0x03e0) << 6) | ((dat & 0x001f) << 3);
        case 16:
            return ((dat & 0xf800) << 8) | ((dat & 0x07e0) << 5) | ((dat & 0x001f) << 3);
        case 32:
            *alpha = dat >> 24;
            return dat & 0xffffff;
        default:
            return dat;
    }
}

/* Keying and blending on the GX2 and later (MM8184 and MM81A0 are laid out differently from the ViRGE).
   MM8184 30-29 selects window (00b), alpha (01b), colour (10b) or chroma keying (11b), bit 31 the stream the key comes
   from. Where the key matches, and everywhere in window mode, the streams are blended as (Pp x Kp + Ps x Ks) / 8. Where
   it doesn't, colour keying shows the keyed stream and alpha keying the other one. yuv = ovl_key of the source pixel. */
static uint32_t
s3_virge_gx2_mix(const virge_t *virge, uint32_t pri, uint32_t sec, uint32_t yuv, uint32_t x, uint32_t y)
{
    const uint32_t lo       = virge->streams.chroma_ctrl;
    const uint32_t hi       = virge->streams.chroma_upper_bound;
    const bool     from_sec = !!(lo & (1u << 31)); /* key from the secondary stream */
    const int      sdif     = virge->streams.sdif;
    const int      mode     = (lo >> 29) & 3;
    uint32_t       alpha    = 0;
    uint32_t       key;

    if (mode != 0) {
        if (!virge->color_key_enabled || (y > 2048))
            return sec;

        if (mode == 3) { /* Chroma: the primary stream where the stored Y, U/Cb and V/Cr lie within MM8184 and MM8194 */
            for (int sh = 0; sh < 24; sh += 8) {
                const uint32_t c = (yuv >> sh) & 0xff;

                if ((c < ((lo >> sh) & 0xff)) || (c > ((hi >> sh) & 0xff)))
                    return sec;
            }
            return pri;
        }

        if (from_sec) {
            key = sec;
            if (sdif == 3)
                alpha = (yuv >> 15) & 1;
            else if (sdif == 7)
                alpha = yuv;
        } else
            key = s3_virge_gx2_pri_pixel(virge, x, y, &alpha);

        if (mode == 1) { /* Alpha: K bit against bit 0, X byte against bits 7-0 */
            const bool k1 = from_sec ? (sdif == 3) : (s3_virge_pri_bpp(virge) == 15);

            if (alpha != (lo & (k1 ? 0x01 : 0xff)))
                return from_sec ? pri : sec;
        } else {
            const int      shift = ((lo >> 24) & 7) ^ 7;
            const uint32_t mask  = ((0xffu >> shift) << shift) * 0x010101u;

            if ((key & mask) != (lo & mask))
                return from_sec ? sec : pri;
        }
    }

    return s3_virge_blend(pri, sec, (virge->streams.blend_ctrl >> 10) & 0xf, (virge->streams.blend_ctrl >> 2) & 0xf);
}

/* Decodes the secondary stream pixels of one line: pix[i] (RGB) and key[i] (stored YUV bytes) for source pixel i, and
   map[x], the source pixel of output pixel x from the horizontal DDA (Bresenham from the initial value
   2(W0-1) - (W1-1): test, then add 2 K2 and go to the next source pixel, or add 2 K1). Includes the source pixel after
   the last one shown. key and map may be NULL. Returns the number of source pixels decoded. */
static int
s3_virge_overlay_fetch(virge_t *virge, uint8_t *src, int x_size, uint32_t *pix, uint32_t *key, int16_t *map)
{
    int      r[8];
    int      g[8];
    int      b[8];
    uint32_t kyuv[8] = { 0 };
    int      x_read  = 4;
    int      x_write = 4;
    int      acc     = virge->streams.dda_horiz_accumulator;
    int      n       = 0;

    OVERLAY_SAMPLE();
    pix[0] = r[x_read] | (g[x_read] << 8) | (b[x_read] << 16);
    if (key)
        key[0] = kyuv[x_read];

    for (int x = 0; x < x_size; x++) {
        if (map)
            map[x] = n;
        if (acc >= 0) {
            if ((x_read ^ (x_read + 1)) & ~3)
                OVERLAY_SAMPLE();

            x_read = (x_read + 1) & 7;
            n++;
            pix[n] = r[x_read] | (g[x_read] << 8) | (b[x_read] << 16);
            if (key)
                key[n] = kyuv[x_read];

            acc += 2 * virge->streams.k2_horiz_scale;
        } else
            acc += 2 * virge->streams.k1_horiz_scale;
    }

    return n + 1;
}

/* Weight in eighths of the next source pixel (lo = 0) or line (lo = 3) for output position k of a run of n output
   pixels or lines showing the same source pixel or line: about 8k/n, at most 5, as measured on a ViRGE/VX for runs of
   1 to 4 (horizontal bi-linear filter: 0, 4; 0, 3, 5; 0, 2, 4, 5; vertical filter: the same with 3, 4, 5 for n = 4). */
static int
s3_virge_run_weight(int k, int n, int lo)
{
    if (!k)
        return 0;

    return MIN(MAX((16 * k + n) / (2 * n), lo), 5);
}

/* Weighted sum (weights in eighths, total 8) of up to five pixels per colour. */
static uint32_t
s3_virge_filter(const uint32_t *px, const int *w, int taps)
{
    uint32_t out = 0;

    for (int sh = 0; sh < 24; sh += 8) {
        int c = 0;

        for (int t = 0; t < taps; t++)
            c += ((px[t] >> sh) & 0xff) * w[t];

        out |= (uint32_t) MIN(c >> 3, 0xff) << sh;
    }

    return out;
}

/* The secondary stream's line over the display row whose first dot is at row[0] (y: the row of
   the picture, for the colour key). */
static void
s3_virge_overlay_line(svga_t *svga, uint32_t *row, int y)
{
    virge_t       *virge = (virge_t *) svga->priv;
    int            offset;
    int            x_size;
    uint32_t      *p;
    uint32_t      *pix  = virge->ovl_pix;
    const int16_t *map  = virge->ovl_map;
    const int      mode = (virge->streams.blend_ctrl >> 24) & 7;
    const int      kp   = (virge->streams.blend_ctrl >> 10) & 7;
    const int      ks   = (virge->streams.blend_ctrl >> 2) & 7;
    /* Horizontal filters (MM8190 30-28) up to the DX; vertical filtering (MM81E8 bit 15) on the VX and DX. */
    const int sfc  = (virge->chip <= S3_VIRGEDX) ? ((virge->streams.sec_ctrl >> 28) & 7) : 0;
    const int evf  = (virge->chip == S3_VIRGEVX || virge->chip == S3_VIRGEDX) && virge->streams.evf;
    /* Beige: the new core does not count overlay_on, it gives the line of the picture. */
    const int line = virge->core ? (y - svga->overlay_latch.y) : (svga->overlay_latch.cur_ysize - svga->overlay_on);
    int       vw   = 0;
    int       ns;

    if (virge->chip < S3_VIRGEGX2)
        /* Both start registers hold X + 1 (DB019/DB025 MM81F0/MM81F8), so their difference is the screen position. */
        offset = virge->streams.sec_x - virge->streams.org_x;
    else
        offset = virge->streams.sec_x - 1;

    p = &row[offset];

    if (virge->chip < S3_VIRGEGX2) {
        if ((offset + virge->streams.sec_w) > virge->streams.disp_w)
            x_size = (virge->streams.disp_w - offset) + 1;
        else
            x_size = virge->streams.sec_w + 1;
    } else
        x_size = virge->streams.sec_w + 1;
    x_size = MIN(x_size, 2048);

    /* Output lines since the last source line step, for the vertical filter. */
    if ((line == 0) || (line != virge->ovl_line + 1)) {
        int acc = virge->streams.dda_vert_accumulator;

        virge->ovl_k  = 0;
        virge->ovl_sy = 0;
        for (int l = 0; l < line; l++) {
            acc += 2 * virge->streams.k1_vert_scale;
            if (acc >= 0) {
                acc += 2 * (virge->streams.k2_vert_scale - virge->streams.k1_vert_scale);
                virge->ovl_k = 0;
                virge->ovl_sy++;
            } else
                virge->ovl_k++;
        }
    }
    virge->ovl_line = line;

    if (evf && (virge->ovl_sy < virge->streams.k1_vert_scale)) {
        /* Run length: lines before this one, this one, and the lines until the next source line step. */
        int acc = svga->overlay_latch.v_acc;
        int n   = virge->ovl_k + 1;

        if (virge->streams.k1_vert_scale > 0)
            while (n < 2048) {
                acc += 2 * virge->streams.k1_vert_scale;
                if (acc >= 0)
                    break;
                n++;
            }
        vw = s3_virge_run_weight(virge->ovl_k, n, 3);
    }

    if (x_size > 0) {
        ns = s3_virge_overlay_fetch(virge, &svga->vram[svga->overlay_latch.addr & virge->vram_mask], x_size, pix,
                                    virge->ovl_key, virge->ovl_map);

        if (vw) {
            /* Vertical filter: blend in the same source pixels of the next line. */
            s3_virge_overlay_fetch(virge, &svga->vram[(svga->overlay_latch.addr + virge->streams.sec_stride) & virge->vram_mask],
                                   x_size, virge->ovl_pix2, NULL, NULL);
            for (int i = 0; i < ns; i++)
                pix[i] = s3_virge_blend(pix[i], virge->ovl_pix2[i], 8 - vw, vw);
        }

        int run_start = 0;
        int run_len   = 0;

        for (int x = 0; x < x_size; x++) {
            const int i = map[x];
            uint32_t  sec;
            uint32_t  px[5];

            switch (sfc) {
                case 1: /* linear 0-2-4-2-0 over the replicated pixels */
                    {
                        static const int w[3] = { 2, 4, 2 };

                        px[0] = pix[map[MAX(x - 1, 0)]];
                        px[1] = pix[i];
                        px[2] = pix[map[MIN(x + 1, x_size - 1)]];
                        sec   = s3_virge_filter(px, w, 3);
                    }
                    break;
                case 2: /* bi-linear: weight of the next source pixel by the position in the run */
                    if ((x == 0) || (i != map[x - 1])) {
                        run_start = x;
                        run_len   = 1;
                        while (((x + run_len) < x_size) && (map[x + run_len] == i))
                            run_len++;
                    }
                    {
                        const int vwx = s3_virge_run_weight(x - run_start, run_len, 0);

                        sec = s3_virge_blend(pix[i], pix[MIN(i + 1, ns - 1)], 8 - vwx, vwx);
                    }
                    break;
                case 3: /* linear 1-2-2-2-1 over the replicated pixels */
                    {
                        static const int w[5] = { 1, 2, 2, 2, 1 };

                        for (int t = 0; t < 5; t++)
                            px[t] = pix[map[MIN(MAX(x + t - 2, 0), x_size - 1)]];
                        sec = s3_virge_filter(px, w, 5);
                    }
                    break;
                default:
                    sec = pix[i];
                    break;
            }

            if (virge->chip >= S3_VIRGEGX2) {
                *p = s3_virge_gx2_mix(virge, *p, sec, virge->ovl_key[i], offset + x, y);
            } else
                switch (mode) {
                    case 0b010: /* Dissolve: the 3-bit weight 8 - Kp is 0 for Kp = 0 (black on a ViRGE/VX) */
                        *p = s3_virge_blend(*p, sec, kp, (8 - kp) & 7);
                        break;
                    case 0b011: /* Fade */
                        *p = s3_virge_blend(*p, sec, kp, ks);
                        break;
                    case 0b110: /* Key on the secondary stream: on a match the primary stream pixel stays */
                        if (!s3_virge_sec_key(virge, sec, i, ns))
                            *p = sec;
                        break;
                    case 0b101: /* Colour key on the primary stream */
                        if (s3_virge_colorkey(virge, offset + x, y))
                            *p = sec;
                        break;
                    default: /* 000: opaque, the key is only compared in 101 and 110 (DB019 10.3.3) */
                        *p = sec;
                        break;
                }
            p++;
        }
    }

    /* From the initial value -(H1-1): add 2 K1, then on >= 0 add 2 (K2 - K1) and go to the next source line. */
    svga->overlay_latch.v_acc += 2 * virge->streams.k1_vert_scale;
    if (svga->overlay_latch.v_acc >= 0) {
        svga->overlay_latch.v_acc += 2 * (virge->streams.k2_vert_scale - virge->streams.k1_vert_scale);
        svga->overlay_latch.addr += virge->streams.sec_stride;
        virge->ovl_k = 0;
        virge->ovl_sy++;
    } else
        virge->ovl_k++;
}

static void
s3_virge_overlay_draw(svga_t *svga, int displine)
{
    s3_virge_overlay_line(svga, &((uint32_t *) svga->monitor->target_buffer->line[displine])[svga->x_add],
                          displine - svga->y_add);
}

/* ---- Beige: the new VGA core (vid_vga_core.c). The VGA part is the core's; the ViRGE's
   extended CRTC registers, its enhanced modes (CR3A bit 4 with GR05 bit 6), the streams
   processor's primary stream (CR67 bits 2-3; before the GX2 a frame buffer of its own) and the
   pointer (CR45-CR4F) are laid on top. ---- */

static int
s3_virge_core_streams(const virge_t *virge)
{
    /* The GX2 and the MX: CR67 bit 2 alone (bit 3 picks the primary's address); the chips before
       them: bits 3-2 = 11 (01 is the overlay on a VGA picture, which nothing here draws). */
    if (VIRGE_IS_GX2_CORE(virge))
        return !!(virge->svga.crtc[0x67] & 0x04);
    return (virge->svga.crtc[0x67] & 0x0c) == 0x0c;
}

/* The enhanced modes: 256 colours and up at a byte (or more) a dot. */
static int
s3_virge_core_enh(const virge_t *virge)
{
    const svga_t *svga = &virge->svga;

    return !!(svga->crtc[0x3a] & 0x10);
}

/* The primary stream from its own registers (the chips before the GX2). */
static int
s3_virge_core_own_stream(const virge_t *virge)
{
    return s3_virge_core_streams(virge) && (virge->chip < S3_VIRGEGX2);
}

/* A primary stream stretched by 2, on the screen. */
static int
s3_virge_core_stretch(const virge_t *virge)
{
    return s3_virge_core_own_stream(virge) && !virge->streams.pri_off && s3_virge_pri_stretch(virge);
}

/* The format of the display's pixels: virge->fmt. A character clock is 8 DCLKs, 16 with CR43
   bit 7, which doubles all the horizontal counts (CR00 to CR05) in every mode. Documented for the
   ViRGE and the VX (DB019-B and DB025-A, table 14-1 and CR43): CR33 bit 5 only picks the blanking,
   and neither it nor the streams processor is an exception. The DX/GX book's list of changes from
   the ViRGE doesn't name CR43; inferred for the Trio3D/2X, the same for the GX2 and the MX. A DCLK carries a pixel, two (the GX2's and MX's SR18 bit 7 at 8 bpp) or half of one
   (15/16 bpp on the ViRGE and the DX: a byte a DCLK, as the old code halves their width). In that
   last case the byte clock is twice the PLL's: the BIOSes' 15/16 bpp modes (VESA 110h-111h, 640
   wide, 200 character clocks a line) give the PLL 25 MHz and run at 60 Hz on the real cards, as
   the old code shows them; at the PLL's rate they would be 30 Hz. The books do not say. */
static void
s3_virge_core_format(virge_t *virge)
{
    static const int fmt_bpp[8] = { 8, 8, 8, 15, 8, 16, 24, 32 };
    const svga_t    *svga       = &virge->svga;
    const int        streams    = s3_virge_core_streams(virge);
    const int        base       = (svga->crtc[0x43] & 0x80) ? 16 : 8;
    int              bpp;
    int              ppd2; /* pixels a DCLK, times 2 */

    memset(&virge->fmt, 0, sizeof(virge->fmt));
    virge->fmt.bpp  = 8;
    virge->fmt.hmul = base / 8;
    virge->fmt.mul  = 1.0;
    if (s3_virge_core_own_stream(virge)) {
        bpp  = fmt_bpp[(virge->streams.pri_ctrl >> 24) & 7];
        ppd2 = (((bpp == 15) || (bpp == 16)) && (virge->chip != S3_VIRGEVX)) ? 1 : 2;
    } else if (streams || s3_virge_core_enh(virge)) {
        bpp  = svga->bpp;
        ppd2 = 2;
        if (!streams) {
            /* The clock doubled mode, 2 pixels a VCLK at 8 bpp. On the ViRGE to the GX (CR67 = 0001
               with SR15 bit 4 and SR18 bit 7) the CRTC still counts characters of 8 pixels and the
               PLL runs at the pixel rate: the BIOSes' 107h (1280x1024, 78.75 MHz, CR01 = 9Fh) is
               plain 8 bpp to the display, as the old code has it. On the GX2 and the MX, SR18 bit 7
               makes a character 16 pixels (the old code's reading, which their BIOSes follow). */
            if ((bpp == 8) && VIRGE_IS_GX2_CORE(virge) && (svga->seqregs[0x18] & 0x80))
                ppd2 = 4;
            else if (((bpp == 15) || (bpp == 16)) && ((virge->chip == S3_VIRGE) || (virge->chip == S3_VIRGEDX)))
                ppd2 = 1;
        }
    } else
        return;

    virge->fmt.bpp = bpp;
    if (ppd2 == 1) {
        /* A byte a dot: a pixel lasts two of them. */
        virge->fmt.pix8 = 1;
        virge->fmt.skip = 2;
        virge->fmt.hmul = base / 8;
        virge->fmt.mul  = 2.0;
    } else {
        virge->fmt.pix8 = (bpp > 8) ? 3 : 1;
        virge->fmt.hmul = (base * ppd2) / 16;
        virge->fmt.mul  = (ppd2 == 4) ? 1.0 : (ppd2 / 2.0);
    }
}

static double
s3_virge_core_clock(svga_t *svga, int sel)
{
    virge_t *virge = (virge_t *) svga->priv;
    double   hz;

    /* What SR15 and 3C2h loaded into the PLL (s3_virge_load_clocks()). */
    if (virge->chip != S3_TRIO3D2X)
        hz = virge->clkgen.dclk;
    else if (sel == 3)
        hz = s3_virge_dclk_pll(virge);
    else
        hz = (sel & 1) ? 28322000.0 : 25175000.0;
    if (s3_virge_dclk_div2(virge))
        hz /= 2.0;
    s3_virge_core_format(virge);
    return hz * virge->fmt.mul;
}

static void s3_virge_core_overlay_setup(virge_t *virge);

/* ViRGE/MX: with the flat panel on (SR31 bit 4) and shown by Controller 1, SR60-SR6F time every mode: the
   panel's own totals, at its clock. The CRTC still says what is shown, and smaller modes are centered.
   Here the mode's lines and characters are kept, and take the panel's frame time together. */
static void
s3_virge_core_panel(virge_t *virge)
{
    svga_t          *svga   = &virge->svga;
    const vgacore_t *c      = (const vgacore_t *) svga->vgacore;
    const uint8_t   *sr     = svga->seqregs;
    const int        htotal = (sr[0x60] | ((sr[0x66] & 0x01) << 8)) + 5;
    const int        vtotal = (sr[0x68] | ((sr[0x6e] & 0x07) << 8)) + 2;
    const int        vde    = (sr[0x69] | ((sr[0x6e] & 0x70) << 4)) + 1;
    const int        hde    = (sr[0x61] | ((sr[0x66] & 0x02) << 7)) + 1;
    double           mode;

    if ((virge->chip != S3_VIRGEMX) || ((sr[0x31] & 0x13) != 0x10))
        return;
    /* The panel's registers or its clock not set yet. */
    if ((htotal <= hde) || (vtotal <= vde) || !((sr[0x1b] & 0x80) || ((svga->miscout & 0x0c) == 0x0c)))
        return;
    mode = (double) (c->htotal * c->ext.hmul * c->dots * c->dot_div) * (double) c->vtotal;
    if (mode > 0.0)
        svga->clock = ((cpuclock * (double) (1ULL << 32)) / virge->clkgen.dclk) * ((double) (htotal * 8) * (double) vtotal) / mode;
}

static void
s3_virge_core_timing(svga_t *svga)
{
    virge_t       *virge   = (virge_t *) svga->priv;
    vgacore_t     *c       = (vgacore_t *) svga->vgacore;
    const uint8_t *cr      = svga->crtc;
    const int      vmul    = (cr[0x17] & 0x04) ? 2 : 1;
    const int      streams = s3_virge_core_streams(virge);
    const int      pix     = streams || s3_virge_core_enh(virge);

    /* Start address bits 16 and up: CR31 bits 4-5 and CR51 bits 0-1, or CR69. */
    c->ext.start_hi = (uint32_t) s3_virge_ma_ext(virge) << 16;

    /* CR5D and CR5E: bit 8 of the horizontal counts and bit 10 of the vertical ones. */
    if (cr[0x5d] & 0x01)
        c->htotal += 0x100;
    if (cr[0x5d] & 0x02)
        c->hdispend += 0x100;
    if (cr[0x5d] & 0x04)
        c->hblank_start += 0x100;
    if (cr[0x5d] & 0x10)
        c->hsync_start += 0x100;
    if (cr[0x5d] & 0x08)
        /* EHB+64: the BLANK pulse 64 DCLKs longer, 8 of the characters shown (ext.hmul has made two
           of each with CR43 bit 7). */
        c->ext.hblank_more = 8;
    if (cr[0x5e] & 0x01)
        c->vtotal += 0x400 * vmul;
    if (cr[0x5e] & 0x02)
        c->vdispend += 0x400 * vmul;
    if (cr[0x5e] & 0x04)
        c->vblank_start += 0x400 * vmul;
    if (cr[0x5e] & 0x10)
        c->vsync_start += 0x400 * vmul;
    if (cr[0x5e] & 0x40)
        c->line_compare += 0x400 * vmul;
    /* The offset's bits 8-9: CR51 bits 4-5, else CR43 bit 2 (bit 8). An offset of 0 is 256, as
       the old code has it. */
    c->ext.row_hi = (cr[0x51] & 0x30) ? ((cr[0x51] & 0x30) << 4) : (VIRGE_IS_GX2_CORE(virge) ? 0 : ((cr[0x43] & 0x04) << 6));
    if (!(cr[0x13] | c->ext.row_hi))
        c->ext.row_step = 0x100 * c->ext.row_mul;

    /* CR31 bit 3: the enhanced memory map, doubleword addressing whatever CR14 and CR17 say. */
    c->ext.dword = !!(cr[0x31] & 0x08);
    /* CR32 bit 6 in the VGA's own modes: the picture stays in the 256 KB it starts in (ViRGE book, VGA
       FXPG), as on IBM's VGA. */
    if ((cr[0x32] & 0x40) && !pix && !(cr[0x31] & 0x08))
        c->ext.ma_wrap = 2;
    /* CR42 bit 5: interlaced. */
    c->ext.ilace = !!(cr[0x42] & 0x20);
    /* The linear aperture (CR58 bit 4, MM850C bit 4) is a plain array of bytes, as the old
       code's fb_only: chain 4 for the CPU whatever SR04 says. */
    if ((cr[0x58] & 0x10) || (virge->advfunc_cntl & 0x10))
        c->ext.chain4 = 1;

    c->ext.hmul = virge->fmt.hmul;
    if (pix) {
        c->ext.pix8     = virge->fmt.pix8;
        c->ext.gfx      = 1;
        c->ext.hicolor  = (virge->fmt.bpp > 8) ? virge->fmt.bpp : 0;
        c->ext.dot_skip = virge->fmt.skip;
        /* The ViRGE and the DX at 24 bpp: the old code's offset of three quarters of CR13's. */
        if (!streams && (virge->fmt.bpp == 24) && ((virge->chip == S3_VIRGE) || (virge->chip == S3_VIRGEDX)))
            c->ext.row_step = ((uint32_t) ((cr[0x13] | c->ext.row_hi) ? (cr[0x13] | c->ext.row_hi) : 0x100) * c->ext.row_mul * 3) >> 2;
    }
    /* The Trio3D/2X: SR1B bit 3 puts the high colour pixels through the palette. */
    if ((virge->chip == S3_TRIO3D2X) && (svga->seqregs[0x1b] & 0x08) && (virge->fmt.bpp > 8))
        c->ext.hicolor_lut = 1;

    virge->streams.pri_off = 0;
    if (s3_virge_core_own_stream(virge)) {
        /* The primary stream is a frame buffer of its own; the CRTC times it. */
        const int dpp = virge->fmt.skip ? virge->fmt.skip : 1; /* dots a pixel */
        int       crtcw;                                       /* pixels the CRTC shows */

        /* CR43 bit 7: the counts doubled here, for the window's width below is in 8 dots whatever it
           says. (The blanking is worked out from the window.) */
        c->htotal *= c->ext.hmul;
        c->hdispend *= c->ext.hmul;
        c->hsync_start *= c->ext.hmul;
        c->hsync_end *= c->ext.hmul;
        c->skew *= c->ext.hmul;
        c->ext.hmul = 1;
        crtcw       = (c->hdispend * 8) / dpp;

        c->ext.fb       = 1;
        c->ext.fb_start = (virge->streams.buffer_ctrl & 1) ? virge->streams.pri_fb1 : virge->streams.pri_fb0;
        c->ext.fb_step  = virge->streams.pri_stride;
        c->ext.dword    = 0;
        c->ext.row_step = 0;
        c->dots         = 8;
        svga->bpp       = virge->fmt.bpp;
        /* Programs that only show the secondary stream (to scale their picture) move the primary
           one off the screen: black, but for the video window. */
        virge->streams.pri_off = (virge->streams.pri_x > crtcw) || (virge->streams.pri_y > (c->vdispend / vmul));
        if (virge->streams.pri_off) {
            virge->streams.org_x  = 1;
            virge->streams.org_y  = 1;
            virge->streams.disp_w = crtcw - 1;
        } else {
            c->hdispend = ((virge->streams.pri_w + 1) * dpp + 7) >> 3;
            if (virge->streams.pri_h < c->vdispend)
                c->vdispend = virge->streams.pri_h;
            virge->streams.org_x  = virge->streams.pri_x;
            virge->streams.org_y  = virge->streams.pri_y;
            virge->streams.disp_w = virge->streams.pri_w;
        }
    }

    /* The GX2 and the MX with CR67 bit 3: the primary stream's address from MM81C0 or MM81C4
       (MM81CC bit 0), its stride still CR13's. */
    if (streams && VIRGE_IS_GX2_CORE(virge) && (cr[0x67] & 0x08)) {
        const uint32_t off = (cr[0x13] | c->ext.row_hi) ? (cr[0x13] | c->ext.row_hi) : 0x100;

        c->ext.fb       = 1;
        c->ext.fb_start = (virge->streams.buffer_ctrl & 1) ? virge->streams.pri_fb1 : virge->streams.pri_fb0;
        c->ext.fb_step  = off << 3;
        c->ext.dword    = 0;
        c->ext.row_step = 0;
    }

    /* As the other S3s: the BIOS modes start blanking at the last displayed character (CR02 =
       CR01) and end the vertical blank with CR16 = 0; the raster keeps every display line and
       character. */
    c->ext.spare_disp = 1;
    if (c->hblank_start == (c->hdispend - 1))
        c->hblank_start++;

    if ((cr[0x33] & 0x20) || streams) {
        /* CR33 bit 5 (and the streams processor): blanking is the display enable's inverse, no
           border; 8 dots a character. */
        c->hblank_start    = c->hdispend;
        c->hblank_end      = 0;
        c->hblank_end_mask = 0xffff;
        c->vblank_start    = c->vdispend - 1;
        c->vblank_end      = (c->vtotal / vmul) - 1;
        c->vblank_end_mask = 0xffff;
        c->ext.no_border   = 1;
        c->dots            = 8;
    }

    s3_virge_core_panel(virge);
    s3_virge_core_overlay_setup(virge);
}

/* The video window (the secondary stream), as the old code sets it up. */
static void
s3_virge_core_overlay_setup(virge_t *virge)
{
    svga_t *svga = &virge->svga;

    if (!s3_virge_core_streams(virge)) {
        svga->overlay.ena = 0;
        return;
    }
    if (virge->chip < S3_VIRGEGX2) {
        svga->overlay.x = virge->streams.sec_x - virge->streams.org_x;
        svga->overlay.y = virge->streams.sec_y - virge->streams.org_y;
    } else {
        /* MM81F8 holds the screen pixel and line + 1. */
        svga->overlay.x = virge->streams.sec_x - 1;
        svga->overlay.y = virge->streams.sec_y - 1;
    }
    svga->overlay.cur_ysize = virge->streams.sec_h;
    svga->overlay.addr      = s3_virge_sec_addr(virge);
    svga->overlay.h_acc     = virge->streams.dda_horiz_accumulator;
    svga->overlay.v_acc     = virge->streams.dda_vert_accumulator;
    svga->overlay.ena       = (svga->overlay.x >= 0);
    if (svga->overlay.ena) {
        if (virge->chip <= S3_VIRGEDX) {
            /* 001b (the primary stream on top) and the reserved 100b and 111b show nothing of it, as the old code has it. */
            const int compose = (virge->streams.blend_ctrl >> 24) & 7;

            svga->overlay.ena = (compose != 1) && (compose != 4) && (compose != 7);
        } else
            svga->overlay.ena = s3_virge_gx2_sec_shown(virge);
    }
}

/* Dot d of the display line, or NULL. */
static uint32_t *
s3_virge_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* The dots a pixel of the display takes. */
static int
s3_virge_core_dpp(const virge_t *virge)
{
    const vgacore_t *c = (const vgacore_t *) virge->svga.vgacore;

    return (c->ext.dot_skip > 1) ? c->ext.dot_skip : 1;
}

/* The video window's line over the display (and the black of a primary stream moved off the
   screen, or one stretched by 2, which the core itself doesn't draw): drawn on a line of pixels, then put on the dots. */
static void
s3_virge_core_video(virge_t *virge, int line, int video)
{
    static uint32_t  buf[4352];
    svga_t          *svga = &virge->svga;
    const vgacore_t *c    = (const vgacore_t *) svga->vgacore;
    const int        dpp  = s3_virge_core_dpp(virge);
    const int        w    = (c->hdispend * c->dots * c->dot_div) / dpp;
    const int        n    = (w < 4096) ? w : 4096;

    if (s3_virge_core_stretch(virge))
        s3_virge_pri_stretch_line(virge, buf, c->ext.fb_start + (uint32_t) (line >> 1) * virge->streams.pri_stride, n);
    else
        for (int x = 0; x < n; x++) {
            const uint32_t *o = s3_virge_core_dot(svga, x * dpp);

            buf[x] = (o && !virge->streams.pri_off) ? *o : 0;
        }
    if (video)
        s3_virge_overlay_line(svga, buf, line);
    for (int x = 0; x < n; x++) {
        for (int j = 0; j < dpp; j++) {
            uint32_t *o = s3_virge_core_dot(svga, x * dpp + j);

            if (o)
                *o = buf[x] & 0xffffff;
        }
    }
}

static void
s3_virge_core_new_frame(virge_t *virge, int frame)
{
    svga_t        *svga = &virge->svga;
    const uint8_t *cr   = svga->crtc;

    virge->shown.frame = frame;
    virge->shown.ena   = cr[0x45] & 0x01;
    virge->shown.x     = ((cr[0x46] << 8) | cr[0x47]) & 0x7ff;
    virge->shown.y     = ((cr[0x48] << 8) | cr[0x49]) & 0x7ff;
    virge->shown.xoff  = cr[0x4e] & 0x3f;
    virge->shown.yoff  = cr[0x4f] & 0x3f;
    virge->shown.x11   = !!(cr[0x55] & 0x10);
    virge->shown.addr  = (((cr[0x4c] << 8) | cr[0x4d]) & ((virge->memory_size == 8) ? 0x1fff : 0x0fff)) << 10;
    virge->shown.fg    = virge->hwc_fg_col;
    virge->shown.bg    = virge->hwc_bg_col;
    svga->overlay_latch = svga->overlay;
}

/* The colour of the pointer's foreground or background: a palette index at 8 bpp, a pixel of
   the display's format at 15/16 bpp, RGB above; the GX2 and the MX take RGB at every depth. */
static uint32_t
s3_virge_core_cursor_rgb(virge_t *virge, uint32_t col)
{
    if (VIRGE_IS_GX2_CORE(virge))
        return col & 0xffffff;
    switch (virge->fmt.bpp) {
        case 15:
            return video_15to32[col & 0xffff] & 0xffffff;
        case 16:
            return video_16to32[col & 0xffff] & 0xffffff;
        case 24:
        case 32:
            return col & 0xffffff;
        default:
            return virge->svga.pallook[col & 0xff];
    }
}

/* The pointer: 64 x 64 of two planes in 16-bit words, AND then XOR (CR55 bit 4: X11's logic,
   whose AND plane the GX2 and the MX take inverted). */
static void
s3_virge_core_cursor(virge_t *virge, int row)
{
    svga_t        *svga = &virge->svga;
    const int      dpp  = s3_virge_core_dpp(virge);
    const uint32_t fg   = s3_virge_core_cursor_rgb(virge, virge->shown.fg);
    const uint32_t bg   = s3_virge_core_cursor_rgb(virge, virge->shown.bg);
    const uint32_t a    = virge->shown.addr + (uint32_t) row * 16;
    const int      inv  = VIRGE_IS_GX2_CORE(virge) && virge->shown.x11;

    for (int px = virge->shown.xoff; px < 64; px++) {
        const uint32_t q   = a + ((px >> 4) << 2);
        const int      sh  = 15 - (px & 15);
        const int      and = ((((svga->vram[q & virge->vram_mask] << 8) | svga->vram[(q + 1) & virge->vram_mask]) >> sh) & 1) ^ inv;
        const int      xor = (((svga->vram[(q + 2) & virge->vram_mask] << 8) | svga->vram[(q + 3) & virge->vram_mask]) >> sh) & 1;
        const int      d0  = (virge->shown.x + px - virge->shown.xoff) * dpp;

        for (int i = 0; i < dpp; i++) {
            uint32_t *o = s3_virge_core_dot(svga, d0 + i);

            if (o == NULL)
                continue;
            if (virge->shown.x11) {
                if (and)
                    *o = xor ? fg : bg;
            } else if (!and)
                *o = xor ? fg : bg;
            else if (xor)
                *o ^= 0xffffff;
        }
    }
}

static int
s3_virge_core_pointer(svga_t *svga, int line, int draw)
{
    virge_t         *virge = (virge_t *) svga->priv;
    const vgacore_t *c     = (const vgacore_t *) svga->vgacore;
    int              cursor;
    int              video;
    int              row;

    if (virge->shown.frame != c->frame)
        s3_virge_core_new_frame(virge, c->frame);

    row    = line - virge->shown.y + virge->shown.yoff;
    cursor = virge->shown.ena && (line >= virge->shown.y) && (row < 64);
    video  = s3_virge_core_streams(virge) && svga->overlay_latch.ena && (line >= svga->overlay_latch.y) &&
             (line < (svga->overlay_latch.y + svga->overlay_latch.cur_ysize));
    if (draw) {
        if (video || virge->streams.pri_off || s3_virge_core_stretch(virge))
            s3_virge_core_video(virge, line, video);
        if (cursor)
            s3_virge_core_cursor(virge, row);
    }
    return cursor || video || virge->streams.pri_off || s3_virge_core_stretch(virge);
}

static void
s3_virge_core_irq(svga_t *svga, int out)
{
    virge_t *virge = (virge_t *) svga->priv;

    virge->core_vint = out;
    s3_virge_update_irqs(virge);
}

static void
s3_virge_core_init(virge_t *virge)
{
    svga_t    *svga = &virge->svga;
    vgacore_t *c;

    /* INTA is the vertical retrace interrupt (CR32 bit 4 with CR11) and the engines'. */
    vgacore_init(svga, VGACORE_PACKED_C4 | VGACORE_IRQ_LEVEL);
    c              = (vgacore_t *) svga->vgacore;
    c->irq_hook    = s3_virge_core_irq;
    c->clock_hz    = s3_virge_core_clock;
    c->timing_hook = s3_virge_core_timing;
    c->pointer     = s3_virge_core_pointer;
    c->card        = virge;
    virge->shown.frame = -1;
    svga_recalctimings(svga);
}

static uint8_t
s3_virge_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const virge_t *virge = (virge_t *) priv;
    const svga_t  *svga  = &virge->svga;
    uint8_t        ret   = 0;

    switch (addr) {
        case 0x00:
            ret = 0x33;
            break; /*'S3'*/
        case 0x01:
            ret = 0x53;
            break;

        case 0x02:
            ret = virge->virge_id_low;
            break;
        case 0x03:
            ret = virge->virge_id_high;
            break;

        case PCI_REG_COMMAND:
            ret = virge->pci_regs[PCI_REG_COMMAND] & 0x27;
            break;

        case 0x06:
            ret = (virge->chip >= S3_VIRGEGX2) ? PCI_STATUS_L_CAPAB : 0x00;
            break;

        case 0x07:
            ret = virge->pci_regs[0x07] & 0x36;
            break;

        case 0x08:
            ret = virge->virge_rev;
            break; /*Revision ID*/
        case 0x09:
            ret = 0;
            break; /*Programming interface*/

        case 0x0a:
            ret = 0x00;
            break; /*Supports VGA interface*/
        case 0x0b:
            ret = 0x03;
            break;

        case 0x0d:
            ret = virge->pci_regs[0x0d] & 0xf8;
            break;

        case 0x10:
            ret = 0x00;
            break; /*Linear frame buffer address*/
        case 0x11:
            ret = 0x00;
            break;
        case 0x12:
            ret = 0x00;
            break;
        case 0x13:
            /* 64 MB: address bits 31-26 (ViRGE/VX DB025-A p. 25-5 too). The Trio3D/2X has no book. */
            ret = svga->crtc[0x59] & ((virge->chip == S3_TRIO3D2X) ? 0xfe : 0xfc);
            break;

        case 0x2c:
            if (virge->chip >= S3_VIRGEDX)
                ret = svga->crtc[0x81];
            else
                ret = 0x33;
            break; /* Subsystem vendor ID */
        case 0x2d:
            if (virge->chip >= S3_VIRGEDX)
                ret = svga->crtc[0x82];
            else
                ret = 0x53;
            break;
        case 0x2e:
            if (virge->chip >= S3_VIRGEDX)
                ret = svga->crtc[0x83];
            else
                ret = virge->virge_id_low;
            break;
        case 0x2f:
            if (virge->chip >= S3_VIRGEDX)
                ret = svga->crtc[0x84];
            else
                ret = virge->virge_id_high;
            break;

        case 0x30:
            ret = (!virge->onboard) ? (virge->pci_regs[0x30] & 0x01) : 0x00;
            break; /*BIOS ROM address*/
        case 0x31:
            ret = 0x00;
            break;
        case 0x32:
            ret = (!virge->onboard) ? virge->pci_regs[0x32] : 0x00;
            break;
        case 0x33:
            ret = (!virge->onboard) ? virge->pci_regs[0x33] : 0x00;
            break;

        case 0x34:
            ret = (virge->chip >= S3_VIRGEGX2) ? 0xdc : 0x00;
            break;

        case 0x3c:
            ret = virge->pci_regs[0x3c];
            break;

        case 0x3d:
            ret = PCI_INTA;
            break; /*INTA*/

        case 0x3e:
            ret = 0x04;
            break;
        case 0x3f:
            ret = 0xff;
            break;

        case 0x80:
            ret = 0x02;
            break; /* AGP capability */
        case 0x81:
            ret = 0x00;
            break;
        case 0x82:
            ret = 0x10;
            break; /* assumed AGP 1.0 */

        case 0x84:
            ret = (virge->chip >= S3_TRIO3D2X) ? 0x03 : 0x01;
            break;
        case 0x87:
            ret = 0x1f;
            break;

        case 0x88:
            ret = virge->pci_regs[0x88];
            break;
        case 0x89:
            ret = virge->pci_regs[0x89];
            break;
        case 0x8a:
            ret = virge->pci_regs[0x8a];
            break;
        case 0x8b:
            ret = virge->pci_regs[0x8b];
            break;

        case 0xdc:
            ret = 0x01;
            break; /* PCI Power Management capability */
        case 0xdd:
            ret = virge->is_agp ? 0x80 : 0x00;
            break;
        case 0xde:
            ret = 0x21;
            break;

        case 0xe0:
            ret = virge->pci_regs[0xe0];
            break;
        case 0xe1:
            ret = virge->pci_regs[0xe1];
            break;
        case 0xe2:
            ret = virge->pci_regs[0xe2];
            break;
        case 0xe3:
            ret = virge->pci_regs[0xe3];
            break;

        default:
            break;
    }
    return ret;
}

static void
s3_virge_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    virge_t *virge = (virge_t *) priv;
    svga_t  *svga  = &virge->svga;
    switch (addr) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x08:
        case 0x09:
        case 0x0a:
        case 0x0b:
        case 0x3d:
        case 0x3e:
        case 0x3f:
            return;

        case PCI_REG_COMMAND:
            virge->pci_regs[PCI_REG_COMMAND] = val & 0x27;
            s3_virge_update_io(virge);
            s3_virge_updatemapping(virge);
            return;
        case 0x07:
            virge->pci_regs[0x07] &= ~(val & 0x30);
            return;
        case 0x0d:
            virge->pci_regs[0x0d] = val & 0xf8;
            return;

        case 0x13:
            if (virge->chip == S3_TRIO3D2X)
                svga->crtc[0x59] = (svga->crtc[0x59] & 0x01) | (val & 0xfe);
            else
                svga->crtc[0x59] = (svga->crtc[0x59] & 0x03) | (val & 0xfc);

            s3_virge_updatemapping(virge);
            return;

        case 0x30:
        case 0x32:
        case 0x33:
            if (virge->onboard)
                return;
            virge->pci_regs[addr] = val;
            if (virge->pci_regs[0x30] & 0x01) {
                uint32_t biosaddr = (virge->pci_regs[0x32] << 16) | (virge->pci_regs[0x33] << 24);
                if (VIRGE_IS_GX2_CORE(virge))
                    mem_mapping_set_addr(&virge->bios_rom.mapping, biosaddr, 0x10000);
                else
                    mem_mapping_set_addr(&virge->bios_rom.mapping, biosaddr, 0x8000);
            } else {
                mem_mapping_disable(&virge->bios_rom.mapping);
            }
            return;
        case 0x3c:
            virge->pci_regs[0x3c] = val;
            return;

        /* Beige: the AGP command register takes only what the status
           register offers (AGP 2.0 6.1.10: reserved and unimplemented fields
           read 0) -- the rates of 84h; no 4G (5) nor sideband (9). */
        case 0x88:
            virge->pci_regs[0x88] = val & ((virge->chip >= S3_TRIO3D2X) ? 0x03 : 0x01);
            return;

        case 0x89:
            virge->pci_regs[0x89] = val & 0x01;
            return;

        case 0x8b:
        case 0xe1:
        case 0xe3:
            virge->pci_regs[addr] = val;
            return;

        case 0xe0:
            virge->pci_regs[0xe0] = val & 0x03;
            return;

        case 0xe2:
            virge->pci_regs[0xe2] = val & 0xc0;
            return;

        default:
            break;
    }
}

/* Power-on values (DB019 pp. 21-2 to 21-5). DB025 has the same, but gives MM8204 as undefined. */
static void
s3_virge_mem_port_reset(virge_t *virge)
{
    virge->mem_port[0] = 0x00010400;
    virge->mem_port[1] = 0x00000000;
    virge->mem_port[2] = 0x00000808;
    virge->mem_port[3] = 0x08080810;

    /* ViRGE/DX & GX booklet p. 4-3: TRRD (bit 29) and the reserved bit 30 default to 1. */
    if (virge->chip == S3_VIRGEDX)
        virge->mem_port[1] = 0x60000000;
}

static void
s3_virge_disable_handlers(virge_t *dev)
{
    io_removehandler(0x03a0, 0x0040, s3_virge_in, NULL, NULL,
                     s3_virge_out, NULL, NULL, dev);

    mem_mapping_disable(&dev->linear_mapping);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_disable(&dev->new_mmio_mapping);
    mem_mapping_disable(&dev->svga.mapping);
    mem_mapping_disable(&dev->bios_rom.mapping);

    /* Save all the mappings and the timers because they are part of linked lists. */
    dev->reset_state->linear_mapping   = dev->linear_mapping;
    dev->reset_state->mmio_mapping     = dev->mmio_mapping;
    dev->reset_state->new_mmio_mapping = dev->new_mmio_mapping;
    dev->reset_state->svga.mapping     = dev->svga.mapping;
    dev->reset_state->bios_rom.mapping = dev->bios_rom.mapping;

    dev->reset_state->svga.timer     = dev->svga.timer;
    svga_reset_keep_attached(&dev->reset_state->svga, &dev->svga);
    dev->reset_state->irq_timer      = dev->irq_timer;
}

static void
s3_virge_reset(void *priv)
{
    virge_t *dev = (virge_t *) priv;

    if (dev->reset_state != NULL) {
        /* Let both queues run dry first: the FIFO and render threads must
           not be in the middle of them when the state is put back. */
        s3_virge_wait_fifo_idle(dev);
        while (s3d_engine_busy(dev)) {
            thread_reset_event(dev->not_full_event);
            if (s3d_engine_busy(dev))
                thread_wait_event(dev->not_full_event, 1);
        }

        s3_virge_disable_handlers(dev);
        dev->virge_busy       = 0;
        dev->host_data_wait        = 0;
        dev->fifo_write_idx   = 0;
        dev->fifo_read_idx    = 0;
        dev->reset_state->pci_slot = dev->pci_slot;

        *dev = *dev->reset_state;

        /* Beige: the LPB registers back to their power-on values */
        memset(&dev->lpb->r, 0, sizeof(dev->lpb->r));
        saa711x_reset(dev->lpb->decoder);
        tv_module_reset(dev->lpb->tv);
        if (dev->core) {
            /* Beige: the core draws from the registers as they are now. */
            dev->shown.frame = -1;
            vgacore_invalidate(&dev->svga);
            svga_recalctimings(&dev->svga);
        }
    }
}

/* Debug dump for tests (debug_cmd "dev"): the CRTC and sequencer registers
   and the timings worked out from them. */
static virge_t *virge_debug;

static void
s3_virge_debug_hook(UNUSED(const char *args))
{
    const virge_t *virge = virge_debug;
    const svga_t  *svga;
    char           line[128];

    if (virge == NULL)
        return;
    svga = &virge->svga;
    for (int bank = 0; bank < ((virge->chip == S3_VIRGEMX) ? 3 : 2); bank++) {
        const uint8_t *regs = (bank == 2) ? virge->crtc_iga2 : (bank ? svga->seqregs : svga->crtc);

        for (int row = 0; row < ((bank == 2) ? 0x80 : 256); row += 16) {
            int pos = sprintf(line, "%s%02X:", (bank == 2) ? "IGA2 CR" : (bank ? "SR" : "CR"), row);

            for (int i = 0; i < 16; i++)
                pos += sprintf(line + pos, " %02x", regs[row + i]);
            always_log("virge: %s\n", line);
        }
    }
    always_log("virge: misc %02x hdisp %d htotal %d dispend %d vtotal %d vsyncstart %d vblankstart %d "
               "interlace %d bpp %d rowoffset %d ma_latch %06x clock %.0f Hz\n",
               svga->miscout, svga->hdisp, svga->htotal, svga->dispend, svga->vtotal, svga->vsyncstart,
               svga->vblankstart, svga->interlace, svga->bpp, svga->rowoffset, svga->memaddr_latch,
               (virge->chip != S3_TRIO3D2X) ? virge->clkgen.dclk : s3_virge_dclk_pll(virge));
    always_log("virge: streams pri_ctrl %08x pri_fb0 %08x pri_stride %08x pri_w %d pri_h %d blend %08x\n",
               virge->streams.pri_ctrl, virge->streams.pri_fb0, virge->streams.pri_stride,
               virge->streams.pri_w, virge->streams.pri_h, virge->streams.blend_ctrl);
}

/* The S3 Live board (option tv_board): its tuner is an NTSC one, so the port is 60 Hz. vin_source feeds the composite
   socket in place of the channel list's entry for it. */
static void
s3_virge_tv_init(virge_t *virge)
{
    virge_lpb_t *lpb    = virge->lpb;
    void        *bus    = i2c_gpio_get_bus(virge->i2c);
    const int    source = device_get_config_int("vin_source");
    const int    plan   = (device_get_config_int("tv_plan") == (TV_PLAN_NTSC_AIR + 1)) ? TV_PLAN_NTSC_AIR : TV_PLAN_NTSC_CABLE;

    lpb->vin = vinput_init_port(0);
    lpb->tv  = tv_module_init("S3 Live", lpb->vin, plan, device_get_config_string("tv_channels"),
                              device_get_config_int("tv_audio_out"));
    tv_module_add_tuner(lpb->tv, bus, 0x61, TUNER_ALPS_TSBH1);
    tv_module_set_audio_proc(lpb->tv, s3_virge_tv_audio, lpb);
    if ((source == VINPUT_BARS) || (source == VINPUT_FILE)) {
        const char *fn = (source == VINPUT_FILE) ? device_get_config_string("vin_file") : NULL;

        lpb->vin_test = vinput_src_open((fn && fn[0]) ? fn : "bars:", 0);
        tv_module_set_socket(lpb->tv, TV_INPUT_COMPOSITE, lpb->vin_test);
    }
    lpb->decoder = saa711x_init(bus, SAA711X_7110A_9E);
}

static void *
s3_virge_init(const device_t *info)
{
    const char *bios_fn = NULL;
    virge_t    *virge   = (virge_t *) calloc(1, sizeof(virge_t));
    uint32_t    local   = info->local;

    if (local == S3_VIRGE_USE_CONFIG_BIOS)
        local = device_get_bios_local(info, device_get_config_bios("bios"));

    virge->type = (local & 0xff);

    const uint64_t bios_flags = (info->local == S3_VIRGE_USE_CONFIG_BIOS) ?
                                device_get_bios_flags(info, device_get_config_bios("bios")) :
                                0x0000000000000000ULL;

    virge->bilinear_enabled  = device_get_config_int("bilinear");
    virge->dithering_enabled = device_get_config_int("dithering");
    virge->render_threads    = device_get_config_int("render_threads");
    if ((virge->render_threads != 1) && (virge->render_threads != 2) &&
        (virge->render_threads != 4))
        virge->render_threads = 4;
    if (virge->type >= S3_VIRGE_GX2)
        virge->memory_size = 4;
    else if (virge->type == S3_VIRGE_325 && local & 0x100)
        virge->memory_size = 2;
    else if (virge->type == S3_VIRGE_DX && local & 0x100)
        virge->memory_size = 2;
    else
        virge->memory_size = device_get_config_int("memory");

    video_clamp_vram(bios_flags, &virge->memory_size);

    virge->color_key_enabled = !!device_get_config_int("colorkey");
    virge->onboard = !!(local & 0x100);

    if (!virge->onboard)
        switch (virge->type) {
            case S3_VIRGE_325:
                bios_fn = ROM_VIRGE_325;
                break;
            case S3_DIAMOND_STEALTH3D_2000:
                bios_fn = ROM_DIAMOND_STEALTH3D_2000;
                break;
            case S3_MIROCRYSTAL_3D:
                bios_fn = ROM_MIROCRYSTAL_3D;
                break;
            case S3_DIAMOND_STEALTH3D_3000:
                bios_fn = ROM_DIAMOND_STEALTH3D_3000;
                break;
            case S3_STB_VELOCITY_3D:
                bios_fn = ROM_STB_VELOCITY_3D;
                break;
            case S3_ELSA_WINNER_2000AVI_3D:
                bios_fn = ROM_ELSA_WINNER_2000AVI_3D;
                break;
            case S3_VIRGE_DX:
                bios_fn = ROM_VIRGE_DX;
                break;
            case S3_DIAMOND_STEALTH3D_2000PRO:
                bios_fn = ROM_DIAMOND_STEALTH3D_2000PRO;
                break;
            case S3_VIRGE_GX:
                bios_fn = ROM_VIRGE_GX;
                break;
            case S3_VIRGE_GX2:
                bios_fn = ROM_VIRGE_GX2;
                break;
            case S3_DIAMOND_STEALTH3D_4000:
                bios_fn = ROM_DIAMOND_STEALTH3D_4000;
                break;
            case S3_TRIO_3D2X:
                bios_fn = ROM_TRIO3D2X;
                break;
            case S3_STB_SYMMETRY_3D:
                bios_fn = ROM_STB_SYMMETRY_3D;
                break;
            case S3_VIRGE_MX:
                bios_fn = ROM_VIRGE_MX;
                break;
            case S3_SPECTRAH_LD_S500:
                bios_fn = ROM_SPECTRAH_LD_S500;
                break;
            default:
                free(virge);
                return NULL;
        }

    virge->core = !vgacore_legacy_forced();
    svga_init(info, &virge->svga, virge, virge->memory_size << 20,
              virge->core ? NULL : s3_virge_recalctimings,
              s3_virge_in, s3_virge_out,
              virge->core ? NULL : s3_virge_hwcursor_draw,
              virge->core ? NULL : s3_virge_overlay_draw);
    virge->svga.hwcursor.cur_ysize = 64;
    virge->svga.conv_16to32        = tvp3026_conv_16to32;

    if (bios_fn != NULL) {
        /* The GX2's BIOS is 64 KB, the ViRGE/MX's 47 KB (5Eh/5Fh 512-byte blocks). */
        if ((virge->type == S3_VIRGE_GX2) || (virge->type == S3_STB_SYMMETRY_3D) || (virge->type == S3_VIRGE_MX) ||
            (virge->type == S3_SPECTRAH_LD_S500))
            rom_init(&virge->bios_rom, bios_fn, 0xc0000, 0x10000, 0xffff, 0, MEM_MAPPING_EXTERNAL);
        else
            rom_init(&virge->bios_rom, bios_fn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

        mem_mapping_disable(&virge->bios_rom.mapping);
    }

    mem_mapping_add(&virge->linear_mapping, 0, 0,
                    s3_virge_read_linear,
                    s3_virge_readw_linear,
                    s3_virge_readl_linear,
                    s3_virge_write_linear,
                    s3_virge_writew_linear,
                    s3_virge_writel_linear,
                    NULL,
                    MEM_MAPPING_EXTERNAL,
                    &virge->svga);
    mem_mapping_add(&virge->mmio_mapping, 0, 0,
                    s3_virge_mmio_read,
                    s3_virge_mmio_read_w,
                    s3_virge_mmio_read_l,
                    s3_virge_mmio_write,
                    s3_virge_mmio_write_w,
                    s3_virge_mmio_write_l,
                    NULL,
                    MEM_MAPPING_EXTERNAL,
                    virge);
    mem_mapping_add(&virge->new_mmio_mapping, 0, 0,
                    s3_virge_mmio_read,
                    s3_virge_mmio_read_w,
                    s3_virge_mmio_read_l,
                    s3_virge_mmio_write,
                    s3_virge_mmio_write_w,
                    s3_virge_mmio_write_l,
                    NULL,
                    MEM_MAPPING_EXTERNAL,
                    virge);
    mem_mapping_set_write_l_run(&virge->mmio_mapping, s3_virge_mmio_write_l_run);
    mem_mapping_set_write_l_run(&virge->new_mmio_mapping, s3_virge_mmio_write_l_run);

    io_sethandler(0x03a0, 0x0040, s3_virge_in, NULL, NULL, s3_virge_out, NULL, NULL, virge);

    virge->pci_regs[PCI_REG_COMMAND] = 7;
    virge->pci_regs[0x05]            = 0;
    virge->pci_regs[0x06]            = 0;
    virge->pci_regs[0x07]            = 2;
    virge->pci_regs[0x32]            = 0x0c;
    virge->pci_regs[0x3d]            = 1;
    virge->pci_regs[0x3e]            = 4;
    virge->pci_regs[0x3f]            = 0xff;

    virge->virge_rev = 0;
    virge->virge_id  = 0xe1;
    virge->is_agp    = !!(info->flags & DEVICE_AGP);

    switch (virge->type) {
        case S3_VIRGE_325:
        case S3_DIAMOND_STEALTH3D_2000:
        case S3_MIROCRYSTAL_3D:
            virge->fifo_slots_num   = 8;
            virge->svga.decode_mask = (4 << 20) - 1;
            virge->virge_id_high    = 0x56;
            virge->virge_id_low     = 0x31;
            virge->svga.crtc[0x59]  = 0x70;
            virge->chip             = S3_VIRGE;
            video_inform_card(&virge->svga.timing, &timing_diamond_stealth3d_2000_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_STEALTH3D_3000:
        case S3_STB_VELOCITY_3D:
        case S3_ELSA_WINNER_2000AVI_3D:
            virge->fifo_slots_num   = 8;
            virge->svga.decode_mask = (8 << 20) - 1;
            virge->virge_id_high    = 0x88;
            virge->virge_id_low     = 0x3d;
            virge->svga.crtc[0x59]  = 0x70;
            virge->chip             = S3_VIRGEVX;
            video_inform_card(&virge->svga.timing, &timing_diamond_stealth3d_3000_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_VIRGE_GX2:
        case S3_DIAMOND_STEALTH3D_4000:
            virge->fifo_slots_num    = 16;
            virge->svga.decode_mask  = (4 << 20) - 1;
            virge->virge_id_high     = 0x8a;
            virge->virge_id_low      = 0x10;
            virge->svga.crtc[0x6c]   = 1;
            virge->svga.crtc[0x59]   = 0x70;
            virge->chip              = S3_VIRGEGX2;
            video_inform_card(&virge->svga.timing, virge->is_agp ? &timing_virge_agp : &timing_virge_dx_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;

        case S3_STB_SYMMETRY_3D:
        case S3_VIRGE_MX:
        case S3_SPECTRAH_LD_S500:
            /* ViRGE/MX (M5): 8C01h; the M5+ is 8C03h. The STB BIOS (1.0B0, built from
               S3's M5 3.05.01-17) holds its sign-on for 20-25 s (a GateTimer of
               0AFFFh PIT wraps, an STB test left in that build): genuine. */
            virge->fifo_slots_num    = 16;
            virge->svga.decode_mask  = (4 << 20) - 1;
            virge->virge_id_high     = 0x8c;
            virge->virge_id_low      = (virge->type == S3_SPECTRAH_LD_S500) ? 0x03 : 0x01;
            virge->svga.crtc[0x6c]   = 1;
            virge->svga.crtc[0x59]   = 0x70;
            virge->svga.vblank_start = s3_virge_vblank_start;
            virge->chip              = S3_VIRGEMX;
            video_inform_card(&virge->svga.timing, virge->is_agp ? &timing_virge_agp : &timing_virge_dx_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;

        case S3_TRIO_3D2X:
            virge->fifo_slots_num    = 16;
            virge->svga.decode_mask  = (8 << 20) - 1;
            virge->virge_id_high     = 0x8a;
            virge->virge_id_low      = 0x13;
            virge->virge_rev         = 0x01;
            virge->svga.crtc[0x6c]   = 1;
            virge->svga.crtc[0x59]   = 0x70;
            virge->chip              = S3_TRIO3D2X;
            video_inform_card(&virge->svga.timing, virge->is_agp ? &timing_virge_agp : &timing_virge_dx_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;

        case S3_VIRGE_GX:
            virge->virge_rev = 0x01;
            fallthrough;

        default:
            virge->fifo_slots_num    = 8;
            virge->svga.decode_mask  = (4 << 20) - 1;
            virge->virge_id_high     = 0x8a;
            virge->virge_id_low      = 0x01;
            virge->svga.crtc[0x6c]   = 1;
            virge->svga.crtc[0x59]   = 0x70;
            virge->chip              = S3_VIRGEDX;
            video_inform_card(&virge->svga.timing, &timing_virge_dx_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
    }

    s3_virge_mem_port_reset(virge);

    virge->svga.vblank_start    = s3_virge_vblank_start;
    virge->svga.vert_int_update = s3_virge_vert_int_update;

    if (VIRGE_IS_GX2_CORE(virge)) {
        virge->vram_mask       = (4 << 20) - 1;
        virge->svga.vram_mask  = (4 << 20) - 1;
        virge->svga.vram_max   = 4 << 20;
        if (virge->chip == S3_VIRGEMX)
            /* CR36: 7-6 = 01 4 MB (11 = 2 MB), 3-2 = 11 SGRAM; the BIOS sizes and rewrites it. */
            virge->svga.crtc[0x36] = (1 << 6) | (3 << 2) | 2;
        else
            virge->svga.crtc[0x36] = 2 | (2 << 2) | (1 << 4) | (1 << 5);
    } else {
        switch (virge->memory_size) {
            case 2:
                virge->vram_mask      = (2 << 20) - 1;
                virge->svga.vram_mask = (2 << 20) - 1;
                virge->svga.vram_max  = 2 << 20;
                if (virge->chip == S3_VIRGEVX) {
                    virge->svga.crtc[0x36] = (0 << 5);
                } else
                    virge->svga.crtc[0x36] = 2 | (0 << 2) | (1 << 4) | (4 << 5);
                break;
            case 8:
                virge->vram_mask      = (8 << 20) - 1;
                virge->svga.vram_mask = (8 << 20) - 1;
                virge->svga.vram_max  = 8 << 20;
                if (virge->chip == S3_TRIO3D2X)
                    virge->svga.crtc[0x36] = 2 | (2 << 2) | (1 << 4) | (0 << 5);
                else
                    virge->svga.crtc[0x36] = (3 << 5);
                break;
            case 4:
                virge->vram_mask      = (4 << 20) - 1;
                virge->svga.vram_mask = (4 << 20) - 1;
                virge->svga.vram_max  = 4 << 20;
                if (virge->chip == S3_VIRGEVX)
                    virge->svga.crtc[0x36] = (1 << 5);
                else if (virge->chip == S3_TRIO3D2X)
                    virge->svga.crtc[0x36] = 2 | (2 << 2) | (1 << 4) | (2 << 5);
                else
                    virge->svga.crtc[0x36] = 2 | (0 << 2) | (1 << 4) | (0 << 5);
                break;

            default:
                break;
        }
        if (virge->type == S3_VIRGE_GX) {
            virge->svga.crtc[0x36] |= (1 << 2);
            virge->svga.crtc[0x6f] |= 1;
        }
    }

    if (virge->chip != S3_TRIO3D2X) {
        s3_clkgen_init(&virge->clkgen, virge->svga.seqregs);
        if (VIRGE_IS_GX2_CORE(virge))
            virge->svga.seqregs[0x10] = virge->svga.seqregs[0x11] = 0x00; /* They read 0 after a reset. */
        else if (virge->chip != S3_VIRGEVX)
            s3_clkgen_fixed_values(virge->svga.seqregs, 0);
    }

    virge->svga.crtc[0x37] = 1 | (7 << 5);
    if (virge->chip < S3_VIRGEGX2)
        virge->svga.crtc[0x40] = 0x30;
    virge->svga.crtc[0x53] = 8;
    /* RAMDAC access through MMIO. The BIOS is to turn it off (DB019-B p. 18-24). The ViRGE/VX and the ViRGE/GX2 and
       later don't have this bit. */
    if ((virge->chip == S3_VIRGE) || (virge->chip == S3_VIRGEDX))
        virge->svga.crtc[0x65] = 0x04;
    /* 3C3h is 00h at power-on in the books. The card comes up enabled here, as the Trio64V+ in vid_s3.c does. */
    virge->vse_3c3 = 1;

    if (bios_fn == NULL)
        pci_add_card(virge->is_agp ? PCI_ADD_AGP : PCI_ADD_VIDEO, s3_virge_pci_read, s3_virge_pci_write, virge, &virge->pci_slot);
    else
        pci_add_card(virge->is_agp ? PCI_ADD_AGP : PCI_ADD_NORMAL, s3_virge_pci_read, s3_virge_pci_write, virge, &virge->pci_slot);

    virge->i2c = i2c_gpio_init("ddc_s3_virge");
    virge->ddc = ddc_init(i2c_gpio_get_bus(virge->i2c));

    virge->svga.force_old_addr = 1;

    s3d_render_init(virge);

    /* Beige: the GPU lane, if asked for and Vulkan is there */
    if (device_get_config_int("gpu_raster") || (getenv("VIRGE_GPU") && (*getenv("VIRGE_GPU") == '1')))
        virge->gpu = s3d_gpu_init(virge);

    virge->fifo_thread_run     = 1;
    virge->wake_fifo_thread    = thread_create_event();
    virge->fifo_not_full_event = thread_create_event();
    virge->fifo_thread         = thread_create(fifo_thread, virge);

    timer_add(&virge->irq_timer, s3_virge_update_irq_timer, virge, 1);

    virge->local = local;

    /* Beige: the LPB and the video input on it; none by default */
    virge->lpb      = calloc(1, sizeof(virge_lpb_t));
    if (device_get_config_int("tv_board"))
        s3_virge_tv_init(virge);
    else {
        virge->lpb->vin = vinput_init();
        /* and the decoder a capture driver programs over the serial port (I2C) */
        virge->lpb->decoder = saa711x_init_config(i2c_gpio_get_bus(virge->i2c));
    }
    if (virge->lpb->vin) {
        timer_add(&virge->lpb->timer, s3_virge_lpb_timer, virge, 0);
        timer_on_auto(&virge->lpb->timer, vinput_field_period(virge->lpb->vin));
    }
    saa711x_set_source(virge->lpb->decoder, virge->lpb->vin);

    virge_debug = virge;
    debug_cmd_set_device_hook(s3_virge_debug_hook);

    if (virge->core)
        s3_virge_core_init(virge);

    virge->reset_state = malloc(sizeof(*virge->reset_state));
    *virge->reset_state = *virge;

    return virge;
}

static void
s3_virge_close(void *priv)
{
    virge_t *virge = (virge_t *) priv;

    if (virge_debug == virge) {
        debug_cmd_set_device_hook(NULL);
        virge_debug = NULL;
    }
    virge->fifo_thread_run = 0;
    thread_set_event(virge->wake_fifo_thread);
    thread_wait(virge->fifo_thread);
    thread_destroy_event(virge->fifo_not_full_event);
    thread_destroy_event(virge->wake_fifo_thread);

    s3d_gpu_close(virge);
    s3d_render_close(virge);

    vgacore_close(&virge->svga);
    svga_close(&virge->svga);

    saa711x_close(virge->lpb->decoder);
    tv_module_close(virge->lpb->tv); /* before its bus and its port */
    ddc_close(virge->ddc);
    i2c_gpio_close(virge->i2c);

    if (virge->lpb->vin) {
        timer_disable(&virge->lpb->timer);
        vinput_close(virge->lpb->vin);
    }
    vinput_src_close(virge->lpb->vin_test);
    free(virge->lpb);

    free(virge->reset_state);

    free(virge);
}

static int
s3_virge_385_available(void)
{
    return rom_present(ROM_VIRGE_GX);
}

static int
s3_virge_357_available(void)
{
    return rom_present(ROM_VIRGE_GX2);
}

static int
s3_stb_symmetry3d_available(void)
{
    return rom_present(ROM_STB_SYMMETRY_3D);
}

static int
s3_virge_mx_available(void)
{
    return rom_present(ROM_VIRGE_MX);
}

static int
s3_virge_mx_plus_available(void)
{
    return rom_present(ROM_SPECTRAH_LD_S500);
}

static int
s3_trio3d2x_available(void)
{
    return rom_present(ROM_TRIO3D2X);
}

static void
s3_virge_speed_changed(void *priv)
{
    virge_t *virge = (virge_t *) priv;

    svga_recalctimings(&virge->svga);
}

static void
s3_virge_force_redraw(void *priv)
{
    virge_t *virge = (virge_t *) priv;

    s3_virge_fullchange(virge);
}

#define S3_VIRGE_RENDER_THREADS_CONFIG                               \
    {                                                                \
        .name           = "render_threads",                          \
        .description    = "Render threads",                          \
        .type           = CONFIG_SELECTION,                          \
        .default_string = NULL,                                      \
        .default_int    = 4,                                         \
        .file_filter    = NULL,                                      \
        .spinner        = { 0 },                                     \
        .selection      = {                                          \
            { .description = "1", .value = 1 },                      \
            { .description = "2", .value = 2 },                      \
            { .description = "4", .value = 4 },                      \
            { .description = ""              }                       \
        },                                                           \
        .bios = { { 0 } }                                            \
    }

#define S3_VIRGE_GPU_RASTER_CONFIG                            \
    {                                                         \
        .name           = "gpu_raster",                       \
        .description    = "Draw 3D on the host GPU (Vulkan)", \
        .type           = CONFIG_BINARY,                      \
        .default_string = NULL,                               \
        .default_int    = 0,                                  \
        .file_filter    = NULL,                               \
        .spinner        = { 0 },                              \
        .selection      = { { 0 } },                          \
        .bios           = { { 0 } }                           \
    }

/* S3's TV tuner board, for the ViRGE cards with its connector */
#define S3_VIRGE_TV_CONFIG                                                                  \
    {                                                                                       \
        .name           = "tv_board",                                                       \
        .description    = "S3 Live TV tuner board (SAA7110A, Alps TSBH1)",                  \
        .type           = CONFIG_BINARY,                                                    \
        .default_string = NULL,                                                             \
        .default_int    = 0,                                                                \
        .file_filter    = NULL,                                                             \
        .spinner        = { 0 },                                                            \
        .selection      = { { 0 } },                                                        \
        .bios           = { { 0 } }                                                         \
    },                                                                                      \
    {                                                                                       \
        .name           = "tv_channels",                                                    \
        .description    = "S3 Live: channel list (M3U)",                                    \
        .type           = CONFIG_FNAME,                                                     \
        .default_string = NULL,                                                             \
        .default_int    = 0,                                                                \
        .file_filter    = "Channel lists (*.m3u *.m3u8)|*.m3u,*.m3u8",                      \
        .spinner        = { 0 },                                                            \
        .selection      = { { 0 } },                                                        \
        .bios           = { { 0 } }                                                         \
    },                                                                                      \
    {                                                                                       \
        .name           = "tv_plan",                                                        \
        .description    = "S3 Live: channel plan",                                          \
        .type           = CONFIG_SELECTION,                                                 \
        .default_string = NULL,                                                             \
        .default_int    = TV_PLAN_NTSC_CABLE + 1,                                           \
        .file_filter    = NULL,                                                             \
        .spinner        = { 0 },                                                            \
        .selection      = {                                                                 \
            { .description = "NTSC cable (1-125)",    .value = TV_PLAN_NTSC_CABLE + 1 },    \
            { .description = "NTSC broadcast (2-69)", .value = TV_PLAN_NTSC_AIR + 1   },    \
            { .description = ""                                                       }     \
        },                                                                                  \
        .bios           = { { 0 } }                                                         \
    },                                                                                      \
    {                                                                                       \
        .name           = "tv_audio_out",                                                   \
        .description    = "S3 Live: audio-out cable",                                       \
        .type           = CONFIG_SELECTION,                                                 \
        .default_string = NULL,                                                             \
        .default_int    = TV_AOUT_LINE,                                                     \
        .file_filter    = NULL,                                                             \
        .spinner        = { 0 },                                                            \
        .selection      = {                                                                 \
            { .description = "To the sound card's line input", .value = TV_AOUT_LINE },     \
            { .description = "To the sound card's CD input",   .value = TV_AOUT_CD   },     \
            { .description = "Straight to the host",           .value = TV_AOUT_HOST },     \
            { .description = "None",                           .value = TV_AOUT_NONE },     \
            { .description = ""                                                      }      \
        },                                                                                  \
        .bios           = { { 0 } }                                                         \
    }

static const device_config_t s3_virge_config[] = {
    // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithering",
        .description    = "Dithering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    S3_VIRGE_RENDER_THREADS_CONFIG,
    S3_VIRGE_GPU_RASTER_CONFIG,
    VINPUT_CONFIG, /* Beige: the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    S3_VIRGE_TV_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t s3_virge_pci_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "virge325_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth 3D 2000",
                .internal_name = "stealth3d_2000_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH3D_2000 | (325 << 16),
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH3D_2000, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "virge325_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_VIRGE_325 | (325 << 16),
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_VIRGE_325, "" }
            },
            {
                .name          = "miroCRYSTAL 3D",
                .internal_name = "mirocrystal_3d_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROCRYSTAL_3D | (325 << 16),
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_MIROCRYSTAL_3D, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithering",
        .description    = "Dithering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    S3_VIRGE_RENDER_THREADS_CONFIG,
    S3_VIRGE_GPU_RASTER_CONFIG,
    VINPUT_CONFIG, /* Beige: the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    S3_VIRGE_TV_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t s3_virge_onboard_config[] = {
    // clang-format off
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithering",
        .description    = "Dithering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    S3_VIRGE_RENDER_THREADS_CONFIG,
    S3_VIRGE_GPU_RASTER_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t s3_virge_vx_pci_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "stealth3d_3000_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth 3D 3000",
                .internal_name = "stealth3d_3000_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH3D_3000 | (988 << 16),
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (4 << 8),
                .files         = { ROM_DIAMOND_STEALTH3D_3000, "" }
            },
            {
                .name          = "ELSA Winner 2000AVI/3D",
                .internal_name = "elsawin2kavi3d_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ELSA_WINNER_2000AVI_3D | (988 << 16),
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (4 << 8),
                .files         = { ROM_ELSA_WINNER_2000AVI_3D, "" }
            },
            {
                .name          = "STB Velocity 3D",
                .internal_name = "stb_velocity3d_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_STB_VELOCITY_3D | (988 << 16),
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_STB_VELOCITY_3D, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithering",
        .description    = "Dithering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    S3_VIRGE_RENDER_THREADS_CONFIG,
    S3_VIRGE_GPU_RASTER_CONFIG,
    VINPUT_CONFIG, /* Beige: the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    S3_VIRGE_TV_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t s3_virge_dx_pci_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "virge375_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth 3D 2000 Pro",
                .internal_name = "stealth3d_2000pro_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH3D_2000PRO | (375 << 16),
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH3D_2000PRO, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "virge375_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_VIRGE_DX | (375 << 16),
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_VIRGE_DX, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithering",
        .description    = "Dithering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    S3_VIRGE_RENDER_THREADS_CONFIG,
    S3_VIRGE_GPU_RASTER_CONFIG,
    VINPUT_CONFIG, /* Beige: the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    S3_VIRGE_TV_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t s3_virge_gx2_pci_config[] = {
    // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithering",
        .description    = "Dithering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    S3_VIRGE_RENDER_THREADS_CONFIG,
    S3_VIRGE_GPU_RASTER_CONFIG,
    VINPUT_CONFIG, /* Beige: the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t s3_virge_gx2_agp_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "virge357_agp",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth 3D 4000",
                .internal_name = "stealth3d_4000_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH3D_4000 | (357 << 16),
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH3D_4000, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "virge357_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_VIRGE_GX2 | (357 << 16),
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_VIRGE_GX2, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithering",
        .description    = "Dithering",
        .type           = CONFIG_BINARY,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    S3_VIRGE_RENDER_THREADS_CONFIG,
    S3_VIRGE_GPU_RASTER_CONFIG,
    VINPUT_CONFIG, /* Beige: the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t s3_trio3d2x_config[] = {
    // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bilinear",
        .description    = "Bilinear filtering",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "dithering",
        .description    = "Dithering",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    S3_VIRGE_RENDER_THREADS_CONFIG,
    S3_VIRGE_GPU_RASTER_CONFIG,
    /* Beige: the Trio3D family keeps the LPB (86C365 product overview: "S3 Local
       Peripheral Bus/Video Interface Port", 16 bits on the PQFP part, 8 on the
       BGA; boards can have a 34-pin VIP/LPB header, LD/LCLK/VREQ/CREQ
       shared with the VIP pins; STB's
       GX3/Trio3D NT miniport drives the GX2's MM81CC LPB double buffering, plus
       VIP, bi/quadlinear decimation and mirroring the GX2 lacks). The GX2's
       MMFF00-FF5C layout is assumed; the VIP mode and the extra decimation
       bits are not modelled. */
    VINPUT_CONFIG,
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t s3_virge_pci_device = {
    .name          = "S3 ViRGE PCI",
    .internal_name = "virge_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_VIRGE_USE_CONFIG_BIOS,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = NULL,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_virge_pci_config
};

const device_t s3_virge_325_onboard_pci_device = {
    .name          = "S3 ViRGE (325) On-Board PCI",
    .internal_name = "virge325_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_VIRGE_325 | 0x100,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = NULL,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_virge_onboard_config
};

const device_t s3_virge_vx_pci_device = {
    .name          = "S3 ViRGE/VX PCI",
    .internal_name = "virge_vx_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_VIRGE_USE_CONFIG_BIOS,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = NULL,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_virge_vx_pci_config
};

const device_t s3_virge_dx_pci_device = {
    .name          = "S3 ViRGE/DX PCI",
    .internal_name = "virge_dx_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_VIRGE_USE_CONFIG_BIOS,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = NULL,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_virge_dx_pci_config
};

const device_t s3_virge_375_onboard_pci_device = {
    .name          = "S3 ViRGE/DX (375) On-Board PCI",
    .internal_name = "virge375_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_VIRGE_DX | 0x100,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = NULL,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_virge_onboard_config
};

const device_t s3_virge_gx_pci_device = {
    .name          = "S3 ViRGE/GX PCI",
    .internal_name = "virge385_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_VIRGE_GX,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = s3_virge_385_available,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_virge_config
};

const device_t s3_virge_gx2_pci_device = {
    .name          = "S3 ViRGE/GX2 PCI",
    .internal_name = "virge357_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_VIRGE_GX2,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = s3_virge_357_available,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_virge_gx2_pci_config
};

const device_t s3_virge_gx2_agp_device = {
    .name          = "S3 ViRGE/GX2 AGP",
    .internal_name = "virge_gx2_agp",
    .flags         = DEVICE_AGP,
    .local         = S3_VIRGE_USE_CONFIG_BIOS,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = NULL,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_virge_gx2_agp_config
};

const device_t s3_virge_mx_pci_device = {
    .name          = "S3 ViRGE/MX (STB Symmetry 3D) PCI",
    .internal_name = "virge_mx_stb_symmetry3d",
    .flags         = DEVICE_PCI,
    .local         = S3_STB_SYMMETRY_3D,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = s3_stb_symmetry3d_available,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = &s3_virge_gx2_pci_config[1] /* the GX2's options but the memory size: 4 MB */
};

/* An unbranded AGP card ("S3 VIRGE/MX 260 Rev 1.1") with S3's own BIOS 3.05.01-26 (11/18/98). */
const device_t s3_virge_mx_agp_device = {
    .name          = "S3 ViRGE/MX AGP",
    .internal_name = "virge_mx_agp",
    .flags         = DEVICE_AGP,
    .local         = S3_VIRGE_MX,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = s3_virge_mx_available,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = &s3_virge_gx2_pci_config[1] /* the GX2's options but the memory size: 4 MB */
};

/* ViRGE/MX+ (86C280, 8C03h: the MX with a TV encoder), Spectrah LD-S500: AGP, with a
   SiI140 for its digital flat panel port (not emulated); BIOS A1.3A (12/16/98). */
const device_t s3_virge_mx_plus_agp_device = {
    .name          = "S3 ViRGE/MX+ (Spectrah LD-S500) AGP",
    .internal_name = "virge_mx_plus_spectrah_ld_s500",
    .flags         = DEVICE_AGP,
    .local         = S3_SPECTRAH_LD_S500,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = s3_virge_mx_plus_available,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = &s3_virge_gx2_pci_config[1] /* the GX2's options but the memory size: 4 MB */
};

const device_t s3_trio3d2x_pci_device = {
    .name          = "S3 Trio3D/2X (362) PCI",
    .internal_name = "trio3d2x",
    .flags         = DEVICE_PCI,
    .local         = S3_TRIO_3D2X,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = s3_trio3d2x_available,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_trio3d2x_config
};

const device_t s3_trio3d2x_agp_device = {
    .name          = "S3 Trio3D/2X (362) AGP",
    .internal_name = "trio3d2x_agp",
    .flags         = DEVICE_AGP,
    .local         = S3_TRIO_3D2X,
    .init          = s3_virge_init,
    .close         = s3_virge_close,
    .reset         = s3_virge_reset,
    .available     = s3_trio3d2x_available,
    .speed_changed = s3_virge_speed_changed,
    .force_redraw  = s3_virge_force_redraw,
    .config        = s3_trio3d2x_config
};
