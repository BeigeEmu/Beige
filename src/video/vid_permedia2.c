/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          3Dlabs/TI Permedia 2 (TVP4020) emulation: the STB GLyder MAX-2+.
 *
 *          The chip has a VGA core of its own, with two extension registers
 *          (SR05 VGAControlReg, GR09 Mode640Reg), and a hi-res video timing
 *          generator (VTG) in its control register space that takes over the
 *          display once the VGA core is switched off. The RAMDAC and its
 *          clock synthesisers are TI TVP4020 style, built in: reached through
 *          control space 0x4000 or, from the VGA ports, through SR05's DAC
 *          address bits. A real mode BIOS reaches the rest of control space
 *          through PCI configuration registers F8h (address) and FCh (data).
 *
 *          Graphics processor (GLINT core): register file, input FIFO
 *          parsing (tag/data words, hold/increment/indexed), Sync, and the
 *          2D paths the display drivers use. The rasterizer's fragment rules
 *          follow the Permedia 2 model in the ES40 emulator
 *          (https://github.com/ES40-Emu/es40, src/graphics/Permedia2.cpp,
 *          Copyright (C) 2026 gdwnldsKSC, BSD-1-Clause).
 *
 *          Video streams unit: Stream A capture from a video decoder and
 *          Stream B output to a TV encoder, with their buffers, windows,
 *          scaling and interrupts; both serial buses' monitors. A board
 *          can have the decoder and encoder of the Voodoo3 3500 TV
 *          (option "vivo"), the decoder seeing Beige's video input
 *          source; by default the bus is empty and the streams are never
 *          clocked, as on the boards emulated.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/plat.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv_i2c.h>
#include <beige/plat_unused.h>
#include <beige/debug_cmd.h>
#ifdef P2_GPU_HAVE_VULKAN
#    include <beige/vid_permedia2_vk.h>
#    include <beige/permedia2_gpu_spv.h>
#endif

#define P2_ROM_DIR "roms/video/3dlabs/permedia2/"

#define P2_CTRL_SIZE 0x20000 /* 64 KB of registers, then a byte-swapped mirror. */
#define P2_APERTURE_SIZE 0x800000

/* Control space. */
#define P2_RESET_STATUS   0x0000
#define P2_INT_ENABLE     0x0008
#define P2_INT_FLAGS      0x0010
#define P2_IN_FIFO_SPACE  0x0018
#define P2_OUT_FIFO_WORDS 0x0020
#define P2_DMA_ADDRESS    0x0028
#define P2_DMA_COUNT      0x0030
#define P2_ERROR_FLAGS    0x0038
#define P2_VCLK_CTL       0x0040
#define P2_TEST_REGISTER  0x0048
#define P2_APERTURE_ONE   0x0050
#define P2_APERTURE_TWO   0x0058
#define P2_DMA_CONTROL    0x0060
#define P2_FIFO_DISCON    0x0068
#define P2_CHIP_CONFIG    0x0070
#define P2_OUT_DMA_ADDR   0x0080
#define P2_OUT_DMA_COUNT  0x0088
#define P2_AGP_TEX_BASE   0x0090 /* P2A: host texture base (TextureBaseAddress bit 30). */
#define P2_BYDMA_ADDRESS  0x00a0 /* P2A bypass DMA controller. */
#define P2_BYDMA_STRIDE   0x00b8
#define P2_BYDMA_MEMADDR  0x00c0
#define P2_BYDMA_SIZE     0x00c8
#define P2_BYDMA_BYTEMASK 0x00d0
#define P2_BYDMA_CONTROL  0x00d8
#define P2_BYDMA_COMPLETE 0x00e8

#define P2_REBOOT         0x1000
#define P2_MEM_CONTROL    0x1040
#define P2_BOOT_ADDRESS   0x1080
#define P2_MEM_CONFIG     0x10c0
#define P2_BYPASS_MASK    0x1100
#define P2_FB_WRITE_MASK  0x1140
#define P2_MCLK_COUNT     0x1180

/* Video timing generator, 0x3000 + 8 * index. */
enum {
    VTG_SCREEN_BASE = 0,
    VTG_SCREEN_STRIDE,
    VTG_H_TOTAL,
    VTG_HG_END,
    VTG_HB_END,
    VTG_HS_START,
    VTG_HS_END,
    VTG_V_TOTAL,
    VTG_VB_END,
    VTG_VS_START,
    VTG_VS_END,
    VTG_VIDEO_CONTROL,
    VTG_INTERRUPT_LINE,
    VTG_DISPLAY_DATA,
    VTG_LINE_COUNT,
    VTG_FIFO_CONTROL,
    VTG_SCREEN_BASE_RIGHT,
    VTG_NUM
};

/* Serial buses: DisplayData (VTG, the monitor's DDC) and VSSerialBusControl
   (the video streams' bus to a TV encoder or decoder), XFree86's glint bits.
   The inputs read the wired-AND of the outputs and the devices. */
#define P2_VS_SERIAL_BUS 0x5810
#define P2_I2C_DATA_IN   0x01
#define P2_I2C_CLK_IN    0x02
#define P2_I2C_DATA_OUT  0x04
#define P2_I2C_CLK_OUT   0x08
/* The bus monitor: what the bus did, for a second master. */
#define P2_I2C_LATCHED   0x10
#define P2_I2C_VALID     0x20 /* LatchedData holds a bit; write 1 to clear. */
#define P2_I2C_START     0x40 /* Passed through a start; write 1 to clear. */
#define P2_I2C_STOP      0x80 /* Passed through a stop; write 1 to clear. */
#define P2_I2C_WAIT      0x100

/* Video streams unit: 5000h-57FFh the GP bus, 5800h-5FFFh its registers.
   Stream A (5900h) takes digital video in, Stream B (5A00h) sends it out;
   both are slaves of the external chips' timing. */
#define P2_VS_CONFIG 0x5800
#define P2_VS_STATUS 0x5808
#define P2_VSA_BASE  0x5900
#define P2_VSB_BASE  0x5a00

/* A stream's registers, from its base. The VBI set is the video set + 50h. */
#define VS_CONTROL     0x00
#define VS_INTERRUPT   0x08
#define VS_CURRENT     0x10
#define VS_HOST        0x18
#define VS_INDEX       0x20
#define VS_ADDRESS     0x28 /* 0-2, 8 bytes apart */
#define VS_STRIDE      0x40
#define VS_START_LINE  0x48
#define VS_END_LINE    0x50
#define VS_START_DATA  0x58
#define VS_END_DATA    0x60
#define VS_VBI         0x50
#define VS_FIFO        0xb8

/* VSConfiguration. */
#define VSCFG_UNIT_MODE     0x00000007
#define VSCFG_USE_FIELD_A   0x00001000
#define VSCFG_VACTIVE_VBI_A 0x00008000
#define VSCFG_INTERLACE_A   0x00010000
#define VSCFG_REVERSE_A     0x00020000
#define VSCFG_USE_FIELD_B   0x00200000
#define VSCFG_VACTIVE_VBI_B 0x01000000
#define VSCFG_INTERLACE_B   0x02000000
#define VSCFG_DOUBLE_EDGE_B 0x10000000

/* VSAControl / VSBControl. */
#define VSC_VIDEO   0x0001
#define VSC_VBI     0x0002
#define VSC_TRIPLE  0x0004
#define VSAC_MIRROR_X 0x0080
#define VSAC_MIRROR_Y 0x0100
#define VSAC_COMBINE  0x0800
#define VSAC_LOCK     0x1000
#define VSBC_COMBINE  0x0008
#define VSBC_RGB      0x0800
#define VSBC_LOCK     0x2000

/* The decoder and encoder of a video in/out board (the Voodoo3 3500 TV's
   pair): an ITU-R BT.601 field, VRef at its first line, active video (and
   VActive) from line 22 (NTSC) or 24 (PAL). */
#define P2_VS_ACTIVE_NTSC 22
#define P2_VS_ACTIVE_PAL  24
#define P2_TV_WIDTH       720
#define P2_TV_HEIGHT      576

#define VC_ENABLE      0x00000001
#define VC_LINE_DOUBLE 0x00000004
#define VC_DATA64      0x00010000

#define INT_DMA      0x01
#define INT_SYNC     0x02
#define INT_ERROR    0x08
#define INT_VRETRACE 0x10
#define INT_SCANLINE 0x20
#define INT_TEX_INVALID 0x40
#define INT_BYPASS_DMA  0x80
#define INT_VS_B        0x100
#define INT_VS_A        0x200
#define INT_VS_SERIAL   0x400
#define INT_DDC         0x800

/* TVP4020 indexed registers. */
#define TVP_CURSOR_CONTROL 0x06
#define TVP_COLOR_MODE     0x18
#define TVP_MODE_CONTROL   0x19
#define TVP_PALETTE_PAGE   0x1c
#define TVP_MISC_CONTROL   0x1e
#define TVP_PIXCLK_A1      0x20
#define TVP_PIXCLK_STATUS  0x29
#define TVP_MEMCLK_1       0x30
#define TVP_MEMCLK_STATUS  0x33

/* Host-readable output FIFO. The real one is 8 words and stalls the
   rasterizer; here a primitive runs to the end at once, so a whole upload
   (and the Sync after it) must fit. */
#define P2_OUT_FIFO 16384
/* An upload stalls once this many words wait to be read. */
#define P2_OUT_STALL 4096
/* Register writes held back while a primitive is stalled. */
#define P2_HOLD_QUEUE 65536

/* Graphics processor tags (register = 0x8000 + 8 * tag). */
#define GP_TAGS 0x1000

/* A primitive in progress (it may wait for host data). */
typedef struct p2_raster_t {
    int      active;
    uint32_t command;
    uint32_t prim;
    int      bpp;
    int      texture_block;
    int      origin_x;
    int      origin_y;
    uint32_t columns;
    uint32_t rows;
    uint32_t col;
    uint32_t row;
    int64_t  xdom;
    int64_t  xsub;
    int64_t  y;
    int64_t  dxdom;
    int64_t  dxsub;
    int64_t  dy;
    uint32_t payload;
    uint32_t payload_left;
    uint32_t payload_tag;
    int      shade;        /* Gouraud colour interpolation. */
    int64_t  color[3];     /* R, G, B in 9.11 fixed point. */
    int64_t  dcolor_dx[3];
    int64_t  dcolor_dy[3];
    uint32_t alpha;
    int      use3d;      /* Fragments through the texture, depth and blend units. */
    int      host3d;     /* Host data with 3D state: Texel0 words go through those units. */
    int      host_texel; /* p2_fragment_3d: texel from the host (Texel0) in `texel`. */
    uint32_t texel;
    int      frag_x;     /* The fragment in the 3D units (LUT DirectIndex). */
    int      frag_y;
    int64_t  z;          /* 17.11 */
    int64_t  dz_dx;
    int64_t  dz_dy;
    int64_t  tex[3];     /* S, T (texels at bit 20), Q (one at bit 30). */
    int64_t  dtex_dx[3];
    int64_t  dtex_dy[3];
    int64_t  k[3];       /* Fog, Ks, Kd: 2.16. */
    int64_t  dk_dx[3];
    int64_t  dk_dy[3];
    int      out_wait;   /* An upload waiting for output FIFO space. */
    uint32_t mask_skip;  /* Block fills: rows the scissor kept out of the mask stream. */
    uint32_t snap_row1;  /* Packed copies: row + 1 of the span's source snapshot. */
    int64_t  snap_lo;    /* Its first source pixel and length. */
    int64_t  snap_n;
    int      rel_offset; /* Last: kept from one primitive to the next. */
} p2_raster_t;

/* A video stream's timing, as its external chip clocks it. */
typedef struct p2_vs_stream_t {
    pc_timer_t timer;
    int        running; /* The unit mode has the stream out of reset. */
    int        pal;
    double     line_period; /* microseconds */
    int        line;        /* Of the field, from VRef. */
    int        field;       /* 0 field one, 1 field two. */
    int        width;       /* Active pixels a line. */
    int        height;      /* Active (VActive) lines a field. */
    int        rows[2];     /* Video and VBI lines met this field. */
    int        vrows;       /* Video rows the field stores (MirrorY). */
} p2_vs_stream_t;

typedef struct p2_t {
    svga_t svga;

    rom_t         bios_rom;
    mem_mapping_t ctrl_mapping;
    mem_mapping_t ap_mapping[2];

    uint8_t pci_slot;
    int     is_agp;
    int     tdlabs_id;
    uint8_t revision;
    uint8_t irq_state;
    uint8_t pci_regs[256];

    uint32_t vram_size;
    uint32_t vram_mask;

    uint32_t cfg_indirect_addr;
    uint32_t cfg_indirect_f4;

    /* Control registers. */
    uint32_t int_enable;
    uint32_t int_flags;
    uint32_t error_flags;
    uint32_t vclk_ctl;
    uint32_t test_register;
    uint32_t aperture[2];
    int      flash_cycle;   /* JEDEC command bytes seen (ROM access). */
    int      flash_id_mode; /* Software ID mode: the flash part's IDs at 0/1. */
    uint32_t dma_address;
    uint32_t dma_count;
    uint32_t dma_control;
    uint32_t out_dma_address;
    uint32_t out_dma_cursor;
    uint32_t out_dma_count;
    uint32_t fifo_discon;
    uint32_t chip_config;
    uint32_t agp_tex_base;
    uint32_t bydma[10];          /* 0xA0-0xE8 in 8-byte steps (bypass DMA). */
    uint32_t bydma_x;            /* Aperture auto addressing cursor. */
    uint32_t bydma_y;
    int      tex_invalid;        /* TextureID/TexelLUTID loaded an invalid handle: halted. */
    uint32_t tex_invalid_tag;
    uint32_t tex_invalid_val;
    uint32_t mem_control;
    uint32_t boot_address;
    uint32_t mem_config;
    uint32_t bypass_mask;
    uint32_t fb_write_mask;
    uint32_t vs_regs[0x400];     /* 0x5000-0x5fff, kept for read back. */
    uint32_t ext_brd[2];
    uint32_t vtg[VTG_NUM];

    void *i2c_ddc; /* DisplayData: the monitor's EDID. */
    void *ddc;
    void *i2c_vs;  /* VSSerialBusControl: the video in/out board's chips, if any. */
    uint8_t bus_lines[2]; /* Monitor: SCL (bit 1) and SDA (bit 0) of DDC, VS. */

    /* Video streams unit. */
    int            vivo;    /* A video in/out board: decoder and encoder fitted. */
    void          *saa7114; /* Its decoder (Stream A) and encoder (Stream B). */
    void          *bt869;
    vinput_t      *vin;     /* What the decoder digitizes (NULL: no signal). */
    p2_vs_stream_t vsa;
    p2_vs_stream_t vsb;
    uint8_t        vs_line[2048 * 2];
    uint32_t      *tv_frame; /* What Stream B sent the encoder (debug "dev p2 tv"). */

    /* TVP4020 RAMDAC. */
    uint8_t  dac_index;
    uint8_t  dac_regs[0x50];
    uint8_t  cursor_ram[1024];
    uint8_t  cursor_col_addr;
    uint8_t  cursor_col_pos;
    uint8_t  cursor_col[3][3];
    uint32_t cursor_pal[3];
    uint16_t cursor_x;
    uint16_t cursor_y;

    /* Graphics processor. */
    uint32_t    gp[GP_TAGS];
    uint32_t    tag_count[GP_TAGS]; /* Debug: writes per tag ("dev p2 tags"). */
    int         mode_log;           /* Debug: "dev p2 modes" logs each new 3D mode set. */
    int         modes_seen;
    uint32_t    modes[256][9];
    uint32_t    dl_start; /* Debug: the current texture download. */
    uint32_t    dl_words;
    int         range_logged;
    uint32_t    texel_lut[256];
    p2_raster_t raster;
    double      vtx[3][16];      /* Delta vertex parameters (see p2_delta_vertex). */
    uint32_t    delta_cmd;       /* The last DrawTriangle/DrawLine, for the Repeat commands. */
    int         delta_line10;    /* The last line ran from vertex 1 to 0. */
    int         suspended;       /* SuspendUntilFrameBlank: waiting for the next blank. */
    int         base_pending;    /* A host ScreenBase not yet in use (BypassPending). */
    uint32_t    suspend_base;
    uint32_t fifo_hdr_count;     /* Data words still owed to the current header. */
    uint32_t fifo_hdr_tag;
    uint32_t fifo_hdr_mode;
    uint32_t fifo_hdr_mask;
    uint32_t out_fifo[P2_OUT_FIFO];
    int      out_rd;
    int      out_wr;
    int      out_count;
    uint32_t *hold_tag;
    uint32_t *hold_val;
    int       hold_rd;
    int       hold_wr;
    int       hold_count;
    int       in_resume;
    int       hold_overflow;
    uint8_t  *snap;      /* Packed copies: the current span's source. */
    size_t    snap_cap;
    uint32_t  lfb_writes; /* Debug ("dev p2 tags"): aperture writes since the last call. */
    struct p2_gpu_t *gpu;   /* The GPU lane (device option gpu_raster), or NULL. */
    int       gpu_pending;  /* Its batch holds spans VRAM does not have yet. */

    /* The new VGA core (vid_vga_core.c), unless the old one is forced. */
    int     core;
    int     core_irq;      /* the core's CR11 retrace interrupt is out */
    uint8_t seq_idx;       /* 3C4h and 3CEh as written: the core keeps 3 and 4 bits */
    uint8_t gr_idx;
    struct {
        int      frame;    /* the frame these were taken for */
        int      mode;     /* TVP cursor control bits 1:0 */
        int      size;
        int      x;        /* the cursor's top left */
        int      y;
        uint32_t base;     /* its first row in the cursor RAM */
    } shown;
} p2_t;

#ifdef P2_GPU_HAVE_VULKAN
static void p2_gpu_flush(p2_t *p2);
/* Anything that touches VRAM first runs the GPU lane's batch. */
#    define P2_GPU_SYNC(p2) do { if ((p2)->gpu_pending) p2_gpu_flush(p2); } while (0)
#else
#    define P2_GPU_SYNC(p2) do { } while (0)
#endif

static video_timings_t timing_p2_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 10, .read_w = 10, .read_l = 10 };
static video_timings_t timing_p2_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 10, .read_w = 10, .read_l = 10 };

#ifdef ENABLE_P2_LOG
int p2_do_log = ENABLE_P2_LOG;
#else
int p2_do_log = 0;
#endif

static void
p2_log(const char *fmt, ...)
{
    va_list ap;

    if (p2_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static void     p2_ctrl_write(p2_t *p2, uint32_t addr, uint32_t val);
static uint32_t p2_ctrl_read(p2_t *p2, uint32_t addr);
static void     p2_gp_write(p2_t *p2, uint32_t tag, uint32_t val);
static void     p2_gp_command(p2_t *p2, uint32_t tag, uint32_t val);
static void     p2_gp_reset(p2_t *p2);
static void     p2_out_space(p2_t *p2);
static void     p2_vtg_write(p2_t *p2, int idx, uint32_t val);
static int      p2_gp_stalled(p2_t *p2);
static int      p2_lb_upload_cmd(p2_t *p2, uint32_t command);
static void     p2_vs_rom_access(p2_t *p2);

/* ------------------------------------------------------------------------- */
/* Interrupts                                                                */
/* ------------------------------------------------------------------------- */

/* IntFlags bit 31: the SVGA unit's interrupt (CR11's retrace interrupt, out
   while SR05 bit 2 enables it). Only the new core raises it. */
static int
p2_svga_irq(const p2_t *p2)
{
    return p2->core && p2->core_irq && (p2->svga.seqregs[5] & 0x04);
}

static void
p2_update_irq(p2_t *p2)
{
    if ((p2->int_flags & p2->int_enable) || p2_svga_irq(p2))
        pci_set_irq(p2->pci_slot, PCI_INTA, &p2->irq_state);
    else
        pci_clear_irq(p2->pci_slot, PCI_INTA, &p2->irq_state);
}

static void
p2_raise_int(p2_t *p2, uint32_t flag)
{
    p2->int_flags |= flag;
    p2_update_irq(p2);
}

/* The graphics pipeline is on screen while the VTG runs (VideoControl, which
   the STB VDD's EnableVGA clears) and the RAMDAC takes graphics pixels rather
   than the VGA core's (colour mode bit 4, which the BIOS mode set clears). */
static int
p2_vtg_active(p2_t *p2)
{
    return (p2->vtg[VTG_VIDEO_CONTROL] & VC_ENABLE) && (p2->dac_regs[TVP_COLOR_MODE] & 0x10);
}

static void
p2_vsync_callback(svga_t *svga)
{
    p2_t *p2 = (p2_t *) svga->priv;

    /* The frame shows what the GPU lane drew. */
    P2_GPU_SYNC(p2);

    /* The border follows the palette entry, which the BIOS loads after AR11. */
    svga->overscan_color = p2_vtg_active(p2) ? 0x000000 : svga->pallook[svga->attrregs[0x11]];

    /* A ScreenBase the host wrote is in use from this frame on. */
    p2->base_pending = 0;

    if (p2->suspended) {
        /* SuspendUntilFrameBlank: the new frame is shown from this blank on,
           and the graphics processor goes on with what was held back. */
        p2->suspended = 0;
        p2_vtg_write(p2, VTG_SCREEN_BASE, p2->suspend_base);
        if (p2->core) {
            /* The core took this frame's start before calling us. */
            vgacore_t *c = (vgacore_t *) svga->vgacore;

            if (p2_vtg_active(p2)) {
                c->fb_latch = c->ext.fb_start;
                vgacore_invalidate(svga);
            }
        } else if (p2_vtg_active(p2)) {
            /* The SVGA core latched this frame's start before calling us: the
               new page must show from this frame on, or the drivers (released
               now) draw into the page still on screen. */
            if (svga->interlace && svga->oddeven)
                svga->memaddr = svga->memaddr_backup = svga->memaddr_latch + (svga->rowoffset << 1) + svga->hblank_sub;
            else
                svga->memaddr = svga->memaddr_backup = svga->memaddr_latch + svga->hblank_sub;
            if (!(svga->adv_flags & FLAG_NO_SHIFT3)) {
                svga->memaddr <<= 2;
                svga->memaddr_backup <<= 2;
            }
        }
        p2_out_space(p2);
    }

    p2_raise_int(p2, INT_VRETRACE);
}

/* InterruptLine (VTG 3060h): the scanline interrupt at the start of that
   line, counted as LineCount counts. */
static void
p2_line_callback(svga_t *svga)
{
    p2_t *p2 = (p2_t *) svga->priv;

    if (p2_vtg_active(p2) && (svga->vc == (int) (p2->vtg[VTG_INTERRUPT_LINE] & 0x7ff)))
        p2_raise_int(p2, INT_SCANLINE);
}

/* ------------------------------------------------------------------------- */
/* Output FIFO (host reads, filled by Sync and readback tags)                */
/* ------------------------------------------------------------------------- */

static uint32_t
p2_out_fifo_pop(p2_t *p2)
{
    uint32_t val;

    if (!p2->out_count)
        return 0;
    val        = p2->out_fifo[p2->out_rd];
    p2->out_rd = (p2->out_rd + 1) & (P2_OUT_FIFO - 1);
    p2->out_count--;
    return val;
}

static uint32_t
p2_dma_swap(p2_t *p2, uint32_t v)
{
    if (p2->dma_control & 0x10)
        v = (v << 24) | ((v & 0xff00) << 8) | ((v >> 8) & 0xff00) | (v >> 24);
    return v;
}

/* Output DMA: while OutDMACount runs, the output FIFO drains into system
   memory (completion is polled through OutDMACount). */
static void
p2_out_dma_run(p2_t *p2)
{
    while (p2->out_dma_count && p2->out_count) {
        mem_writel_phys(p2->out_dma_cursor, p2_dma_swap(p2, p2_out_fifo_pop(p2)));
        p2->out_dma_cursor += 4;
        p2->out_dma_count--;
    }
}

static void
p2_out_fifo_push(p2_t *p2, uint32_t val)
{
    if (p2->out_count >= P2_OUT_FIFO)
        return;
    p2->out_fifo[p2->out_wr] = val;
    p2->out_wr               = (p2->out_wr + 1) & (P2_OUT_FIFO - 1);
    p2->out_count++;
    p2_out_dma_run(p2);
}

/* ------------------------------------------------------------------------- */
/* TVP4020 RAMDAC                                                            */
/* ------------------------------------------------------------------------- */

/* Pixel clock synthesiser n (0-2 = A-C): Fvco = 14.31818 MHz * M / N, Fout = Fvco >> P. */
static double
p2_pixclk(p2_t *p2, int n)
{
    const uint8_t m = p2->dac_regs[TVP_PIXCLK_A1 + n * 3];
    const uint8_t d = p2->dac_regs[TVP_PIXCLK_A1 + n * 3 + 1];
    const uint8_t p = p2->dac_regs[TVP_PIXCLK_A1 + n * 3 + 2];

    if (!m || !d || !(p & 0x08))
        return (n == 1) ? 28322000.0 : 25175000.0;

    return (14318180.0 * m / d) / (double) (1 << (p & 7));
}

/* Memory clock synthesiser (MCLK, 30h-32h), the same layout (BIOSes leave
   its P bit 3 clear: ELSA's 7Bh/0Bh/01h is 80 MHz). */
static double
p2_memclk(p2_t *p2)
{
    const uint8_t m = p2->dac_regs[TVP_MEMCLK_1];
    const uint8_t d = p2->dac_regs[TVP_MEMCLK_1 + 1];
    const uint8_t p = p2->dac_regs[TVP_MEMCLK_1 + 2];

    if (!m || !d)
        return 70000000.0;

    return (14318180.0 * m / d) / (double) (1 << (p & 7));
}

static void
p2_update_cursor_pal(p2_t *p2)
{
    for (int i = 0; i < 3; i++)
        p2->cursor_pal[i] = makecol32(p2->cursor_col[i][0], p2->cursor_col[i][1], p2->cursor_col[i][2]);
}

static uint16_t
p2_cursor_ram_addr(p2_t *p2)
{
    return ((p2->dac_regs[TVP_CURSOR_CONTROL] & 0x0c) << 6) | p2->dac_index;
}

static void
p2_cursor_ram_advance(p2_t *p2)
{
    uint16_t a = (p2_cursor_ram_addr(p2) + 1) & 0x3ff;

    p2->dac_index                         = a & 0xff;
    p2->dac_regs[TVP_CURSOR_CONTROL] = (p2->dac_regs[TVP_CURSOR_CONTROL] & ~0x0c) | ((a >> 6) & 0x0c);
}

static void
p2_update_cursor(p2_t *p2)
{
    svga_t *svga = &p2->svga;
    int     size = (p2->dac_regs[TVP_CURSOR_CONTROL] & 0x40) ? 64 : 32;

    svga->dac_hwcursor.ena       = !!(p2->dac_regs[TVP_CURSOR_CONTROL] & 0x03);
    svga->dac_hwcursor.cur_xsize = size;
    svga->dac_hwcursor.cur_ysize = size;
    /* The position registers hold the cursor's bottom right corner. */
    svga->dac_hwcursor.x    = (int) p2->cursor_x - size;
    svga->dac_hwcursor.y    = (int) p2->cursor_y - size;
    svga->dac_hwcursor.xoff = 0;
    svga->dac_hwcursor.yoff = (svga->dac_hwcursor.y < 0) ? -svga->dac_hwcursor.y : 0;
    if (svga->dac_hwcursor.yoff > size)
        svga->dac_hwcursor.yoff = size;
    svga->dac_hwcursor.addr = svga->dac_hwcursor.yoff * 8;
}

static void
p2_dac_index_write(p2_t *p2, uint8_t idx, uint8_t val)
{
    svga_t *svga = &p2->svga;

    if (idx >= sizeof(p2->dac_regs))
        return;

    switch (idx) {
        case TVP_PIXCLK_STATUS:
        case TVP_MEMCLK_STATUS:
            return;

        default:
            break;
    }

    p2->dac_regs[idx] = val;

    switch (idx) {
        case TVP_CURSOR_CONTROL:
            p2_update_cursor(p2);
            break;
        case TVP_MISC_CONTROL:
            if (p2->core)
                vgacore_set_ramdac_type(svga, (val & 0x02) ? RAMDAC_8BIT : RAMDAC_6BIT);
            else
                svga_set_ramdac_type(svga, (val & 0x02) ? RAMDAC_8BIT : RAMDAC_6BIT);
            svga_recalctimings(svga);
            break;
        case TVP_COLOR_MODE:
        case TVP_MODE_CONTROL:
        case TVP_PIXCLK_A1 ... TVP_PIXCLK_A1 + 8:
            svga_recalctimings(svga);
            break;
        default:
            break;
    }
}

static uint8_t
p2_dac_index_read(p2_t *p2, uint8_t idx)
{
    if (idx >= sizeof(p2->dac_regs))
        return 0x00;

    switch (idx) {
        case TVP_PIXCLK_STATUS:
        case TVP_MEMCLK_STATUS:
            return 0x10; /* Always locked. */
        default:
            return p2->dac_regs[idx];
    }
}

/* The VGA's own ports, through whichever core runs it. */
static void
p2_vga_out(p2_t *p2, uint16_t addr, uint8_t val)
{
    if (p2->core)
        vgacore_out(addr, val, &p2->svga);
    else
        svga_out(addr, val, &p2->svga);
}

static uint8_t
p2_vga_in(p2_t *p2, uint16_t addr)
{
    return p2->core ? vgacore_in(addr, &p2->svga) : svga_in(addr, &p2->svga);
}

/* The 16 direct registers: 0-3 are the VGA DAC's own (write address, data, mask, read address). */
static void
p2_dac_write(p2_t *p2, int reg, uint8_t val)
{
    if (((reg & 0x0f) >= 4) || ((reg & 0x0f) == 0))
        p2_log("P2: dac write %X = %02X (index %02X)\n", reg & 0x0f, val, p2->dac_index);
    switch (reg & 0x0f) {
        case 0x00:
            p2->dac_index = val;
            p2_vga_out(p2, 0x3c8, val);
            break;
        case 0x01:
            p2_vga_out(p2, 0x3c9, val);
            break;
        case 0x02:
            p2_vga_out(p2, 0x3c6, val);
            break;
        case 0x03:
            p2->dac_index = val;
            p2_vga_out(p2, 0x3c7, val);
            break;
        case 0x04:
            p2->cursor_col_addr = val;
            p2->cursor_col_pos  = 0;
            break;
        case 0x05:
            if ((p2->cursor_col_addr >= 1) && (p2->cursor_col_addr <= 3)) {
                p2->cursor_col[p2->cursor_col_addr - 1][p2->cursor_col_pos] = val;
                p2_update_cursor_pal(p2);
            }
            if (++p2->cursor_col_pos == 3) {
                p2->cursor_col_pos = 0;
                p2->cursor_col_addr++;
            }
            break;
        case 0x0a:
            p2_dac_index_write(p2, p2->dac_index, val);
            break;
        case 0x0b:
            p2->cursor_ram[p2_cursor_ram_addr(p2)] = val;
            p2_cursor_ram_advance(p2);
            break;
        case 0x0c:
            p2->cursor_x = (p2->cursor_x & 0x0f00) | val;
            p2_update_cursor(p2);
            break;
        case 0x0d:
            p2->cursor_x = (p2->cursor_x & 0x00ff) | ((val & 0x0f) << 8);
            p2_update_cursor(p2);
            break;
        case 0x0e:
            p2->cursor_y = (p2->cursor_y & 0x0f00) | val;
            p2_update_cursor(p2);
            break;
        case 0x0f:
            p2->cursor_y = (p2->cursor_y & 0x00ff) | ((val & 0x0f) << 8);
            p2_update_cursor(p2);
            break;
        default:
            break;
    }
}

static uint8_t
p2_dac_read(p2_t *p2, int reg)
{
    uint8_t ret  = 0x00;

    switch (reg & 0x0f) {
        case 0x00:
            ret = p2->dac_index;
            break;
        case 0x01:
            ret = p2_vga_in(p2, 0x3c9);
            break;
        case 0x02:
            ret = p2_vga_in(p2, 0x3c6);
            break;
        case 0x03:
            ret = p2_vga_in(p2, 0x3c7);
            break;
        case 0x04:
            ret = p2->cursor_col_addr;
            break;
        case 0x05:
            if ((p2->cursor_col_addr >= 1) && (p2->cursor_col_addr <= 3))
                ret = p2->cursor_col[p2->cursor_col_addr - 1][p2->cursor_col_pos];
            if (++p2->cursor_col_pos == 3) {
                p2->cursor_col_pos = 0;
                p2->cursor_col_addr++;
            }
            break;
        case 0x0a:
            ret = p2_dac_index_read(p2, p2->dac_index);
            break;
        case 0x0b:
            ret = p2->cursor_ram[p2_cursor_ram_addr(p2)];
            p2_cursor_ram_advance(p2);
            break;
        case 0x0c:
            ret = p2->cursor_x & 0xff;
            break;
        case 0x0d:
            ret = p2->cursor_x >> 8;
            break;
        case 0x0e:
            ret = p2->cursor_y & 0xff;
            break;
        case 0x0f:
            ret = p2->cursor_y >> 8;
            break;
        default:
            break;
    }

    return ret;
}

static void
p2_hwcursor_draw(svga_t *svga, int displine)
{
    p2_t          *p2     = (p2_t *) svga->priv;
    const int      size   = svga->dac_hwcursor_latch.cur_xsize;
    const int      plane  = 0x200;
    const int      mode   = p2->dac_regs[TVP_CURSOR_CONTROL] & 0x03;
    const uint8_t *cd     = p2->cursor_ram;
    uint32_t       base   = svga->dac_hwcursor_latch.addr;
    int            offset = svga->dac_hwcursor_latch.x;
    uint32_t      *p      = svga->monitor->target_buffer->line[displine];

    /* The RAM always holds two 64x64 planes, 8 bytes a row, MSB first; a
       32x32 cursor is one quadrant of them. */
    if (size == 32) {
        const int sel = (p2->dac_regs[TVP_CURSOR_CONTROL] >> 4) & 3;

        base += (sel & 1) * 4 + (sel >> 1) * 256;
    }

    for (int x = 0; x < size; x += 8) {
        const uint8_t b0 = cd[(base + (x >> 3)) & 0x3ff];
        const uint8_t b1 = cd[(base + plane + (x >> 3)) & 0x3ff];

        for (int xx = 0; xx < 8; xx++, offset++) {
            const int comb  = ((b0 >> (7 - xx)) & 1) | (((b1 >> (7 - xx)) & 1) << 1);
            const int x_pos = (offset + svga->x_add) & 2047;

            if (offset < 0)
                continue;

            switch (mode) {
                case 1: /* Three colours. */
                    if (comb)
                        p[x_pos] = p2->cursor_pal[comb - 1];
                    break;
                case 2: /* XGA. */
                    if (comb == 0)
                        p[x_pos] = p2->cursor_pal[0];
                    else if (comb == 1)
                        p[x_pos] = p2->cursor_pal[1];
                    else if (comb == 3)
                        p[x_pos] ^= 0xffffff;
                    break;
                case 3: /* X Windows. */
                    if (comb == 2)
                        p[x_pos] = p2->cursor_pal[0];
                    else if (comb == 3)
                        p[x_pos] = p2->cursor_pal[1];
                    break;
                default:
                    break;
            }
        }
    }

    svga->dac_hwcursor_latch.addr += 8;
}

/* ------------------------------------------------------------------------- */
/* VGA core                                                                  */
/* ------------------------------------------------------------------------- */

static int
p2_dac_port_reg(uint16_t addr)
{
    switch (addr) {
        case 0x3c8:
            return 0;
        case 0x3c9:
            return 1;
        case 0x3c6:
            return 2;
        default: /* 0x3c7 */
            return 3;
    }
}

/* The new core, with Mode640 on: BankA for A0000h-AFFFFh, BankB for
   B0000h-BFFFFh (GR09), each a 64 KB window of its own. The core adds this to
   the offset in the map GR06 selects, counted from the map's base. */
static uint32_t
p2_core_bank(svga_t *svga, uint32_t a, UNUSED(int write))
{
    const uint8_t gr9 = svga->gdcreg[9];
    uint32_t      base;

    if (a < 0x10000)
        return (uint32_t) (gr9 & 0x07) << 16;
    switch (svga->gdcreg[6] & 0x0c) {
        case 0x08:
            base = 0xb0000;
            break;
        case 0x0c:
            base = 0xb8000;
            break;
        default:
            base = 0xa0000;
            break;
    }
    return ((uint32_t) ((gr9 >> 3) & 0x07) << 16) + base - 0xb0000;
}

static void
p2_update_banks(p2_t *p2)
{
    svga_t *svga = &p2->svga;

    if (svga->gdcreg[9] & 0x80) {
        svga->write_bank = (svga->gdcreg[9] & 0x07) << 16;
        svga->read_bank  = svga->write_bank;
    } else {
        svga->write_bank = 0;
        svga->read_bank  = 0;
    }
    if (p2->core) {
        vgacore_t *c   = (vgacore_t *) svga->vgacore;
        const int  on = !!(svga->gdcreg[9] & 0x80);

        if (on != (c->cpu_bank != NULL)) {
            c->cpu_bank = on ? p2_core_bank : NULL;
            vgacore_path_changed(svga);
        }
    }
}

static void p2_core_out(p2_t *p2, uint16_t addr, uint8_t val);
static uint8_t p2_core_in(p2_t *p2, uint16_t addr);

static void
p2_out(uint16_t addr, uint8_t val, void *priv)
{
    p2_t   *p2   = (p2_t *) priv;
    svga_t *svga = &p2->svga;
    uint8_t old;

    if (p2->core) {
        p2_core_out(p2, addr, val);
        return;
    }

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c5:
            if (svga->seqaddr == 0x05) {
                old              = svga->seqregs[5];
                svga->seqregs[5] = val;
                if ((old ^ val) & 0x48)
                    svga_recalctimings(svga);
                return;
            }
            if (svga->seqaddr > 0x05)
                return; /* No other extended sequencer registers. */
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (svga->seqregs[5] & 0x30) {
                p2_dac_write(p2, ((svga->seqregs[5] & 0x30) >> 2) | p2_dac_port_reg(addr), val);
                return;
            }
            if (addr == 0x3c8 || addr == 0x3c7)
                p2->dac_index = val;
            break;

        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3d5:
            if (svga->crtcreg > 0x18)
                return;
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (old != val) {
                if ((svga->crtcreg < 0x0e) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d)) {
                        svga->fullchange    = 3;
                        svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                        if (svga->gdcreg[9] & 0x80)
                            svga->memaddr_latch |= (svga->gdcreg[9] & 0x40) << 10;
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            return;

        case 0x3cf:
            if (svga->gdcaddr == 0x09) {
                old              = svga->gdcreg[9];
                svga->gdcreg[9]  = val;
                p2_update_banks(p2);
                if ((old ^ val) & 0xc0)
                    svga_recalctimings(svga);
                return;
            }
            if (svga->gdcaddr > 0x09)
                return;
            break;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
p2_in(uint16_t addr, void *priv)
{
    p2_t   *p2   = (p2_t *) priv;
    svga_t *svga = &p2->svga;

    if (p2->core)
        return p2_core_in(p2, addr);

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c5:
            if (svga->seqaddr == 0x05)
                return svga->seqregs[5];
            if (svga->seqaddr > 0x05)
                return 0xff;
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (svga->seqregs[5] & 0x30)
                return p2_dac_read(p2, ((svga->seqregs[5] & 0x30) >> 2) | p2_dac_port_reg(addr));
            break;

        case 0x3cf:
            if (svga->gdcaddr == 0x09)
                return svga->gdcreg[9];
            if (svga->gdcaddr > 0x09)
                return 0xff;
            break;

        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            if (svga->crtcreg > 0x18)
                return 0xff;
            return svga->crtc[svga->crtcreg];

        default:
            break;
    }

    return svga_in(addr, svga);
}

/* ------------------------------------------------------------------------- */
/* Display                                                                   */
/* ------------------------------------------------------------------------- */

static int
p2_bpp(p2_t *p2)
{
    const uint8_t cm = p2->dac_regs[TVP_COLOR_MODE];

    if (!(cm & 0x10))
        return 8;

    switch (cm & 0x0f) {
        case 0x04:
            return 15;
        case 0x05:
        case 0x06:
            return 16;
        case 0x08:
            return 32;
        case 0x09:
            return 24;
        default:
            return 8;
    }
}

static void
p2_recalctimings(svga_t *svga)
{
    p2_t *p2 = (p2_t *) svga->priv;

    svga->border_override = 0;
    /* The attribute controller's blink bit is the VGA core's: the graphics
       pipeline never blinks (the drivers pass through a text mode on each
       mode switch and leave AR10 bit 3 set). */
    svga->disable_blink = p2_vtg_active(p2);

    if (!p2_vtg_active(p2) && (svga->bpp != 8)) {
        /* Back from the VTG: its depth is no VGA mode's (Windows 98's
           shutdown screen came out at 15 bpp). Work the timings out again. */
        svga->bpp = 8;
        svga_recalctimings(svga);
        return;
    }

    if (!p2_vtg_active(p2)) {
        /* The VGA core drives the display, if SR05 lets it. */
        const int    sel  = (svga->miscout >> 2) & 3;
        const double freq = p2_pixclk(p2, (sel > 2) ? 2 : sel);

        svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;

        /* The BIOS runs most VGA modes from a doubled pixel clock with SR01's
           divide by two on (TVP4020DivClk): that is a normal width picture,
           not a 40 column/320 pixel one. A real low resolution mode keeps
           the 25/28 MHz clock. */
        if ((svga->seqregs[1] & 0x08) && (freq > 40000000.0) && !svga->scrblank) {
            if (svga->render == svga_render_text_40)
                svga->render = svga_render_text_80;
            else if (svga->render == svga_render_4bpp_lowres)
                svga->render = svga_render_4bpp_highres;
            else if (svga->render == svga_render_2bpp_lowres)
                svga->render = svga_render_2bpp_highres;
            svga->hdisp >>= 1;
            svga->dots_per_clock >>= 1;
        }

        if (svga->gdcreg[9] & 0x80) {
            /* Mode640: start address bit 16; packed 256-colour at one byte per pixel. */
            svga->memaddr_latch |= (svga->gdcreg[9] & 0x40) << 10;
            if ((svga->attrregs[0x10] & 0x40) && (svga->render != svga_render_blank) &&
                (svga->gdcreg[6] & 1)) {
                /* 8 bit colour with chain 4 (GR05 has no 256 colour shift
                   here): one byte per pixel, two dot clocks each. */
                svga->map8           = svga->pallook;
                svga->render         = svga_render_8bpp_highres;
                svga->hdisp >>= 1;
                svga->dots_per_clock = 4;
            }
        }
        if (!(svga->seqregs[5] & 0x08))
            svga->render = svga_render_blank;
        return;
    }

    /* The video timing generator drives the display. */
    const uint32_t vc       = p2->vtg[VTG_VIDEO_CONTROL];
    const int      bpp      = p2_bpp(p2);
    const int      unitbits = (vc & VC_DATA64) ? 64 : 32;
    const int      htotal   = (p2->vtg[VTG_H_TOTAL] & 0x7ff) + 1;
    const int      hbend    = p2->vtg[VTG_HB_END] & 0x7ff;
    const int      vtotal   = (p2->vtg[VTG_V_TOTAL] & 0x7ff) + 1;
    const int      vbend    = p2->vtg[VTG_VB_END] & 0x7ff;
    const int      bits     = (bpp == 15) ? 16 : bpp;
    int            hdisp    = ((htotal - hbend) * unitbits) / bits;
    int            htot_px  = (htotal * unitbits) / bits;
    int            vdisp    = vtotal - vbend;

    if (hdisp <= 0 || vdisp <= 0 || htot_px <= 0) {
        hdisp   = 640;
        htot_px = 800;
        vdisp   = 480;
    }

    svga->clock = (cpuclock * (double) (1ULL << 32)) / p2_pixclk(p2, ((p2->vclk_ctl & 3) == 3) ? 2 : (p2->vclk_ctl & 3));

    svga->vtotal      = vtotal;
    svga->dispend     = vdisp;
    svga->vblankstart = vdisp;
    svga->vsyncstart  = vdisp + (p2->vtg[VTG_VS_START] & 0x7ff);
    if (svga->vsyncstart >= vtotal)
        svga->vsyncstart = vtotal - 1;
    svga->split = 0x7ff + 1;

    svga->hdisp          = hdisp;
    svga->hdisp_time     = hdisp >> 3;
    svga->htotal         = htot_px >> 3;
    svga->char_width     = 8;
    svga->dots_per_clock = 8;
    svga->hblankstart    = svga->htotal;
    svga->hblank_sub     = 0;

    svga->rowoffset     = p2->vtg[VTG_SCREEN_STRIDE] & 0xfff;
    svga->memaddr_latch = (p2->vtg[VTG_SCREEN_BASE] & 0xfffff) << 1;
    svga->rowcount      = 0;
    svga->linedbl       = !!(vc & VC_LINE_DOUBLE);
    svga->lowres        = 0;
    svga->interlace     = 0;
    svga->bpp           = bpp;

    svga->border_override = 1;
    svga->border_left     = 0;
    svga->border_top      = 0;
    svga->monitor->mon_overscan_x = 0;
    svga->monitor->mon_overscan_y = 0;

    /* Syncs forced low (bits 4:3, 6:5 = 2) is the drivers' DPMS blanking. */
    if ((((vc >> 3) & 3) == 2) || (((vc >> 5) & 3) == 2)) {
        svga->render = svga_render_blank;
        return;
    }

    switch (bpp) {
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
            svga->map8   = svga->pallook;
            svga->render = svga_render_8bpp_highres;
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* The new VGA core (vid_vga_core.c)                                         */
/* ------------------------------------------------------------------------- */

static double
p2_core_clock(svga_t *svga, int sel)
{
    return p2_pixclk((p2_t *) svga->priv, (sel > 2) ? 2 : sel);
}

/* The core's timing hook. The VGA unit: SR01's divide by two from a clock
   above 40 MHz is a normal width picture (TVP4020DivClk), Mode640's start
   bit 16 and byte per pixel 256 colours, SR05 bit 3 the VGA's picture. The
   VTG: a frame buffer from ScreenBase (64-bit units, latched at the vertical
   retrace) at the RAMDAC's depth, its raster from the VTG's registers as the
   drivers program them (HbEnd and VbEnd the blank's length, vsync VsStart + 1
   lines past the display). */
static void
p2_core_timing(svga_t *svga)
{
    p2_t      *p2 = (p2_t *) svga->priv;
    vgacore_t *c  = (vgacore_t *) svga->vgacore;

    svga->disable_blink = p2_vtg_active(p2);

    if (!p2_vtg_active(p2)) {
        const int    sel  = (svga->miscout >> 2) & 3;
        const double freq = p2_pixclk(p2, (sel > 2) ? 2 : sel);

        svga->bpp = 8;
        /* SR01 bit 3 with a clock above 40 MHz is the DAC's divider (TVP4020DivClk):
           the VGA sees half the clock, a dot a pixel. Timing unchanged. */
        if ((svga->seqregs[1] & 0x08) && (freq > 40000000.0)) {
            c->dot_div   = 1;
            c->dot_clock = freq / 2.0;
            svga->clock *= 2.0;
        }
        if (svga->gdcreg[9] & 0x80) {
            c->ext.start_hi = (uint32_t) (svga->gdcreg[9] & 0x40) << 10;
            /* 8 bit colour with chain 4 (GR05 has no 256 colour shift here):
               one byte a pixel, two dots each at the doubled clock (VESA 101h
               programs 160 characters for 640 pixels): show one of each pair. */
            if ((svga->attrregs[0x10] & 0x40) && (svga->gdcreg[6] & 1)) {
                c->ext.col8      = 1;
                c->ext.half_dots = 1;
            }
        }
        if (!(svga->seqregs[5] & 0x08))
            c->ext.blank = 1;
        return;
    }

    const uint32_t vc       = p2->vtg[VTG_VIDEO_CONTROL];
    const int      bpp      = p2_bpp(p2);
    const int      unitbits = (vc & VC_DATA64) ? 64 : 32;
    const int      bits     = (bpp == 15) ? 16 : bpp;
    const int      htotal   = (p2->vtg[VTG_H_TOTAL] & 0x7ff) + 1;
    const int      hbend    = p2->vtg[VTG_HB_END] & 0x7ff;
    const int      vtotal   = (p2->vtg[VTG_V_TOTAL] & 0x7ff) + 1;
    const int      vbend    = p2->vtg[VTG_VB_END] & 0x7ff;
    int            hdisp    = ((htotal - hbend) * unitbits) / bits;
    int            htot_px  = (htotal * unitbits) / bits;
    int            vdisp    = vtotal - vbend;
    int            vtot     = vtotal;
    int            hd;
    int            ht;
    int            hss;
    int            hse;
    int            vss;
    int            vse;
    double         hz;

    if ((hdisp <= 0) || (vdisp <= 0) || (htot_px <= 0) || (hdisp > htot_px)) {
        hdisp   = 640;
        htot_px = 800;
        vdisp   = 480;
        vtot    = 525;
    }
    hd = hdisp >> 3;
    ht = htot_px >> 3;
    if (hd < 1)
        hd = 1;
    if (ht <= hd)
        ht = hd + 1;

    hz = p2_pixclk(p2, ((p2->vclk_ctl & 3) == 3) ? 2 : (p2->vclk_ctl & 3));
    c->dot_clock = hz;
    c->dots      = 8;
    c->dot_div   = 1;
    c->skew      = 0;
    svga->clock  = (cpuclock * (double) (1ULL << 32)) / hz;

    /* The syncs, counted in units from the start of the blank. */
    hss = hd + ((int) (p2->vtg[VTG_HS_START] & 0x7ff) * unitbits / bits) / 8;
    hse = hd + ((int) (p2->vtg[VTG_HS_END] & 0x7ff) * unitbits / bits) / 8;
    if (hss >= ht)
        hss = ht - 1;
    c->htotal          = ht;
    c->hdispend        = hd;
    c->hblank_start    = hd;
    c->hblank_end      = 0;
    c->hblank_end_mask = 0xffff;
    c->hsync_start     = hss;
    c->hsync_end       = ((hse > hss) ? hse : (hss + 1)) & 0x1f;

    vss = vdisp + (int) (p2->vtg[VTG_VS_START] & 0x7ff) + 1;
    vse = vdisp + (int) (p2->vtg[VTG_VS_END] & 0x7ff) + 1;
    if (vss >= vtot)
        vss = vtot - 1;
    if (vse <= vss)
        vse = vss + 1;
    c->vtotal          = vtot;
    c->vdispend        = vdisp;
    /* The core counts its blanking "minus 1": it starts and ends a line after. */
    c->vblank_start    = vdisp - 1;
    c->vblank_end      = vtot - 1;
    c->vblank_end_mask = 0xffff;
    c->vsync_start     = vss;
    c->vsync_end       = vse & 0x0f;
    c->line_compare    = 0xffff;
    c->dscan           = !!(vc & VC_LINE_DOUBLE);

    c->ext.fb          = 1;
    c->ext.spare_disp  = 1;
    c->ext.fb_start    = (p2->vtg[VTG_SCREEN_BASE] & 0xfffff) << 3;
    c->ext.fb_step     = (p2->vtg[VTG_SCREEN_STRIDE] & 0xfffff) << 3;
    c->ext.pix8        = 3;
    c->ext.hicolor     = (bpp > 8) ? bpp : 0;
    /* The VGA attribute controller is not in this path, and the VTG has no
       border: what is not display is blanked. */
    c->ext.no_pas      = 1;
    c->ext.own_border  = 1;
    c->ext.border_rgb  = 0x000000;
    /* Syncs forced low (bits 4:3, 6:5 = 2) is the drivers' DPMS blanking. */
    if ((((vc >> 3) & 3) == 2) || (((vc >> 5) & 3) == 2))
        c->ext.blank = 1;
    svga->bpp = bpp;
}

/* The core's retrace interrupt (CR11): IntFlags bit 31 and INTA, with SR05
   bit 2. */
static void
p2_core_irq(svga_t *svga, int out)
{
    p2_t *p2 = (p2_t *) svga->priv;

    if (p2->core_irq != out) {
        p2->core_irq = out;
        p2_update_irq(p2);
    }
}

/* The cursor as the frame being drawn shows it. */
static void
p2_core_new_frame(p2_t *p2, int frame)
{
    const uint8_t cc   = p2->dac_regs[TVP_CURSOR_CONTROL];
    const int     size = (cc & 0x40) ? 64 : 32;

    p2->shown.frame = frame;
    p2->shown.mode  = cc & 0x03;
    p2->shown.size  = size;
    /* The position registers hold the cursor's bottom right corner. */
    p2->shown.x    = (int) p2->cursor_x - size;
    p2->shown.y    = (int) p2->cursor_y - size;
    /* The RAM always holds two 64x64 planes, 8 bytes a row, MSB first; a
       32x32 cursor is one quadrant of them. */
    p2->shown.base = 0;
    if (size == 32) {
        const int sel = (cc >> 4) & 3;

        p2->shown.base = (sel & 1) * 4 + (sel >> 1) * 256;
    }
}

/* Dot d of the display line, or NULL. */
static uint32_t *
p2_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* The core's pointer hook: the TVP4020's cursor over the finished line. */
static int
p2_core_pointer(svga_t *svga, int line, int draw)
{
    p2_t            *p2 = (p2_t *) svga->priv;
    const vgacore_t *c  = (const vgacore_t *) svga->vgacore;
    const uint8_t   *cd = p2->cursor_ram;
    int              r;
    int              w;
    uint32_t         base;

    if (p2->shown.frame != c->frame)
        p2_core_new_frame(p2, c->frame);
    r = line - p2->shown.y;
    if (!p2->shown.mode || (r < 0) || (r >= p2->shown.size))
        return 0;
    if (!draw)
        return 1;

    w    = c->hdispend * c->dots * c->dot_div;
    base = p2->shown.base + r * 8;
    for (int x = 0; x < p2->shown.size; x++) {
        const int      px   = p2->shown.x + x;
        const uint8_t  b0   = cd[(base + (x >> 3)) & 0x3ff];
        const uint8_t  b1   = cd[(base + 0x200 + (x >> 3)) & 0x3ff];
        const int      comb = ((b0 >> (7 - (x & 7))) & 1) | (((b1 >> (7 - (x & 7))) & 1) << 1);
        uint32_t      *o;

        if ((px < 0) || (px >= w))
            continue;
        o = p2_core_dot(svga, px);
        if (!o)
            continue;
        switch (p2->shown.mode) {
            case 1: /* Three colours. */
                if (comb)
                    *o = p2->cursor_pal[comb - 1];
                break;
            case 2: /* XGA. */
                if (comb == 0)
                    *o = p2->cursor_pal[0];
                else if (comb == 1)
                    *o = p2->cursor_pal[1];
                else if (comb == 3)
                    *o ^= 0xffffff;
                break;
            case 3: /* X Windows. */
                if (comb == 2)
                    *o = p2->cursor_pal[0];
                else if (comb == 3)
                    *o = p2->cursor_pal[1];
                break;
            default:
                break;
        }
    }
    return 1;
}

/* The VGA ports on the new core: no 3Bx/3Dx remap (the core decodes them by
   Misc bit 0), the card's own SR05 and GR09, its 8-bit index registers. */
static void
p2_core_out(p2_t *p2, uint16_t addr, uint8_t val)
{
    svga_t *svga = &p2->svga;
    uint8_t old;

    switch (addr) {
        case 0x3c4:
            p2->seq_idx = val;
            break;
        case 0x3c5:
            if (p2->seq_idx == 0x05) {
                old = svga->seqregs[5];
                if (old == val)
                    return;
                vgacore_catch_up(svga);
                svga->seqregs[5] = val;
                if ((old ^ val) & 0x48)
                    svga_recalctimings(svga);
                if ((old ^ val) & 0x04)
                    p2_update_irq(p2);
                return;
            }
            if (p2->seq_idx > 0x04)
                return; /* No other extended sequencer registers. */
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (svga->seqregs[5] & 0x30) {
                p2_dac_write(p2, ((svga->seqregs[5] & 0x30) >> 2) | p2_dac_port_reg(addr), val);
                return;
            }
            if ((addr == 0x3c8) || (addr == 0x3c7))
                p2->dac_index = val;
            break;

        case 0x3ce:
            p2->gr_idx = val;
            break;
        case 0x3cf:
            if (p2->gr_idx == 0x09) {
                old = svga->gdcreg[9];
                if (old == val)
                    return;
                vgacore_catch_up(svga);
                svga->gdcreg[9] = val;
                p2_update_banks(p2);
                vgacore_path_changed(svga);
                if ((old ^ val) & 0xc0)
                    svga_recalctimings(svga);
                return;
            }
            if (p2->gr_idx > 0x08)
                return;
            break;

        default:
            break;
    }

    vgacore_out(addr, val, svga);
}

static uint8_t
p2_core_in(p2_t *p2, uint16_t addr)
{
    svga_t *svga = &p2->svga;

    switch (addr) {
        case 0x3c4:
            return p2->seq_idx;
        case 0x3c5:
            if (p2->seq_idx == 0x05)
                return svga->seqregs[5] & 0x7f;
            if (p2->seq_idx > 0x04)
                return 0xff;
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (svga->seqregs[5] & 0x30)
                return p2_dac_read(p2, ((svga->seqregs[5] & 0x30) >> 2) | p2_dac_port_reg(addr));
            break;

        case 0x3ce:
            return p2->gr_idx;
        case 0x3cf:
            if (p2->gr_idx == 0x09)
                return svga->gdcreg[9];
            if (p2->gr_idx > 0x08)
                return 0xff;
            break;

        case 0x3b5:
        case 0x3d5:
            if (svga->crtcreg > 0x18)
                return 0xff;
            break;

        default:
            break;
    }

    return vgacore_in(addr, svga);
}

/* ------------------------------------------------------------------------- */
/* Linear framebuffer apertures                                              */
/* ------------------------------------------------------------------------- */

static inline void
p2_vram_changed(p2_t *p2, uint32_t addr)
{
    p2->svga.changedvram[addr >> 12] = p2->svga.monitor->mon_changeframecount;
    if (p2->core)
        vgacore_mark(&p2->svga, addr);
}

static uint8_t
p2_lfb_readb(uint32_t addr, void *priv)
{
    const p2_t *p2 = (p2_t *) priv;

    P2_GPU_SYNC((p2_t *) p2);

    return p2->svga.vram[addr & p2->vram_mask];
}

/* Unaligned words and dwords (the DIB engine reads 16 bpp sources at odd
   pixels as dwords) reach the card as aligned PCI cycles with byte enables:
   the bytes at the address asked for, each through its own byte lane. */
static uint16_t
p2_lfb_readw(uint32_t addr, void *priv)
{
    const p2_t *p2 = (p2_t *) priv;

    P2_GPU_SYNC((p2_t *) p2);

    if (addr & 1)
        return p2_lfb_readb(addr, priv) | (p2_lfb_readb(addr + 1, priv) << 8);
    return *(uint16_t *) &p2->svga.vram[addr & p2->vram_mask];
}

static uint32_t
p2_lfb_readl(uint32_t addr, void *priv)
{
    const p2_t *p2 = (p2_t *) priv;

    P2_GPU_SYNC((p2_t *) p2);

    if (addr & 3)
        return p2_lfb_readw(addr, priv) | ((uint32_t) p2_lfb_readw(addr + 2, priv) << 16);
    return *(uint32_t *) &p2->svga.vram[addr & p2->vram_mask];
}


static void
p2_lfb_writeb(uint32_t addr, uint8_t val, void *priv)
{
    p2_t          *p2   = (p2_t *) priv;
    const uint8_t  mask = p2->bypass_mask >> ((addr & 3) << 3);

    P2_GPU_SYNC(p2);

    addr &= p2->vram_mask;
    p2->lfb_writes++;
    p2->svga.vram[addr] = (p2->svga.vram[addr] & ~mask) | (val & mask);
    p2_vram_changed(p2, addr);
}

static void
p2_lfb_writew(uint32_t addr, uint16_t val, void *priv)
{
    p2_t          *p2   = (p2_t *) priv;
    const uint16_t mask = p2->bypass_mask >> ((addr & 2) << 3);
    uint16_t      *v;

    P2_GPU_SYNC(p2);

    if (addr & 1) {
        p2_lfb_writeb(addr, val, priv);
        p2_lfb_writeb(addr + 1, val >> 8, priv);
        return;
    }
    addr &= p2->vram_mask;
    p2->lfb_writes++;
    v  = (uint16_t *) &p2->svga.vram[addr];
    *v = (*v & ~mask) | (val & mask);
    p2_vram_changed(p2, addr);
}

static void
p2_lfb_writel(uint32_t addr, uint32_t val, void *priv)
{
    p2_t     *p2 = (p2_t *) priv;
    uint32_t *v;

    P2_GPU_SYNC(p2);

    if (addr & 3) {
        p2_lfb_writew(addr, val, priv);
        p2_lfb_writew(addr + 2, val >> 16, priv);
        return;
    }
    addr &= p2->vram_mask;
    p2->lfb_writes++;
    v  = (uint32_t *) &p2->svga.vram[addr];
    *v = (*v & ~p2->bypass_mask) | (val & p2->bypass_mask);
    p2_vram_changed(p2, addr);
}

/* ApertureOne/Two bit 9 (ROM access): that aperture reaches the expansion ROM
   instead of memory. ELSA's drivers read the board's ID block (the word at 0Ah
   points to it) and identify the flash part through it, with the JEDEC
   software ID commands; the part reported is an Atmel AT29C257 (32 KB) or
   AT29C512 (64 KB), as the image's size calls for. Programming is ignored. */
static inline int
p2_ap_rom(const p2_t *p2, int n)
{
    return (p2->aperture[n] & 0x200) && (p2->bios_rom.rom != NULL);
}

/* The expansion ROM BAR: a ROM access, as through an aperture. */
static uint8_t
p2_exp_rom_readb(uint32_t addr, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    p2_vs_rom_access(p2);
    return rom_read(addr, &p2->bios_rom);
}

static uint16_t
p2_exp_rom_readw(uint32_t addr, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    p2_vs_rom_access(p2);
    return rom_readw(addr, &p2->bios_rom);
}

static uint32_t
p2_exp_rom_readl(uint32_t addr, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    p2_vs_rom_access(p2);
    return rom_readl(addr, &p2->bios_rom);
}

static uint8_t
p2_ap_rom_readb(const p2_t *p2, uint32_t addr)
{
    addr &= p2->bios_rom.sz - 1;
    if (p2->flash_id_mode && (addr < 2))
        return addr ? ((p2->bios_rom.sz > 0x8000) ? 0x5d : 0xdc) : 0x1f;

    return p2->bios_rom.rom[addr];
}

static void
p2_ap_rom_writeb(p2_t *p2, uint32_t addr, uint8_t val)
{
    static const uint16_t cmd_addr[2] = { 0x5555, 0x2aaa };
    static const uint8_t  cmd_val[2]  = { 0xaa, 0x55 };

    addr &= 0x7fff;
    if (val == 0xf0) {
        p2->flash_id_mode = 0;
        p2->flash_cycle   = 0;
    } else if (p2->flash_cycle < 2) {
        p2->flash_cycle = ((addr == cmd_addr[p2->flash_cycle]) && (val == cmd_val[p2->flash_cycle])) ? (p2->flash_cycle + 1) : 0;
    } else {
        if (addr == 0x5555) {
            if (val == 0x90)
                p2->flash_id_mode = 1;
        }
        p2->flash_cycle = 0;
    }
}

static uint32_t
p2_ap_read(p2_t *p2, int n, uint32_t addr, int size)
{
    uint32_t ret = 0;

    if (!p2_ap_rom(p2, n)) {
        switch (size) {
            case 1:
                return p2_lfb_readb(addr, p2);
            case 2:
                return p2_lfb_readw(addr, p2);
            default:
                return p2_lfb_readl(addr, p2);
        }
    }

    p2_vs_rom_access(p2);
    for (int i = 0; i < size; i++)
        ret |= (uint32_t) p2_ap_rom_readb(p2, addr + i) << (i << 3);
    return ret;
}

static int p2_bypass_aperture(p2_t *p2, int n, uint32_t val, int size);

static void
p2_ap_write(p2_t *p2, int n, uint32_t addr, uint32_t val, int size)
{
    if (p2_bypass_aperture(p2, n, val, size))
        return;
    if (!p2_ap_rom(p2, n)) {
        switch (size) {
            case 1:
                p2_lfb_writeb(addr, val, p2);
                break;
            case 2:
                p2_lfb_writew(addr, val, p2);
                break;
            default:
                p2_lfb_writel(addr, val, p2);
                break;
        }
        return;
    }

    p2_vs_rom_access(p2);
    for (int i = 0; i < size; i++)
        p2_ap_rom_writeb(p2, addr + i, val >> (i << 3));
}

static uint8_t
p2_ap0_readb(uint32_t addr, void *priv)
{
    return p2_ap_read((p2_t *) priv, 0, addr, 1);
}

static uint16_t
p2_ap0_readw(uint32_t addr, void *priv)
{
    return p2_ap_read((p2_t *) priv, 0, addr, 2);
}

static uint32_t
p2_ap0_readl(uint32_t addr, void *priv)
{
    return p2_ap_read((p2_t *) priv, 0, addr, 4);
}

static void
p2_ap0_writeb(uint32_t addr, uint8_t val, void *priv)
{
    p2_ap_write((p2_t *) priv, 0, addr, val, 1);
}

static void
p2_ap0_writew(uint32_t addr, uint16_t val, void *priv)
{
    p2_ap_write((p2_t *) priv, 0, addr, val, 2);
}

static void
p2_ap0_writel(uint32_t addr, uint32_t val, void *priv)
{
    p2_ap_write((p2_t *) priv, 0, addr, val, 4);
}

static uint8_t
p2_ap1_readb(uint32_t addr, void *priv)
{
    return p2_ap_read((p2_t *) priv, 1, addr, 1);
}

static uint16_t
p2_ap1_readw(uint32_t addr, void *priv)
{
    return p2_ap_read((p2_t *) priv, 1, addr, 2);
}

static uint32_t
p2_ap1_readl(uint32_t addr, void *priv)
{
    return p2_ap_read((p2_t *) priv, 1, addr, 4);
}

static void
p2_ap1_writeb(uint32_t addr, uint8_t val, void *priv)
{
    p2_ap_write((p2_t *) priv, 1, addr, val, 1);
}

static void
p2_ap1_writew(uint32_t addr, uint16_t val, void *priv)
{
    p2_ap_write((p2_t *) priv, 1, addr, val, 2);
}

static void
p2_ap1_writel(uint32_t addr, uint32_t val, void *priv)
{
    p2_ap_write((p2_t *) priv, 1, addr, val, 4);
}

/* ------------------------------------------------------------------------- */
/* Control space                                                             */
/* ------------------------------------------------------------------------- */

static void
p2_fifo_write(p2_t *p2, uint32_t val)
{
    if (!p2->fifo_hdr_count) {
        /* A tag word: [8:0] tag, [15:14] mode, [31:16] count - 1 or the indexed mask. */
        p2->fifo_hdr_tag  = val & 0x3ff;
        p2->fifo_hdr_mode = (val >> 14) & 3;
        if (p2->fifo_hdr_mode == 2) {
            p2->fifo_hdr_mask  = val >> 16;
            p2->fifo_hdr_tag   = val & 0x3f0;
            p2->fifo_hdr_count = 0;
            for (int i = 0; i < 16; i++)
                p2->fifo_hdr_count += (p2->fifo_hdr_mask >> i) & 1;
        } else
            p2->fifo_hdr_count = (val >> 16) + 1;
        return;
    }

    switch (p2->fifo_hdr_mode) {
        case 1: /* Increment. */
            p2_gp_write(p2, p2->fifo_hdr_tag, val);
            p2->fifo_hdr_tag = (p2->fifo_hdr_tag + 1) & 0x3ff;
            break;
        case 2: /* Indexed. */
            for (int i = 0; i < 16; i++) {
                if (p2->fifo_hdr_mask & (1 << i)) {
                    p2->fifo_hdr_mask &= ~(1 << i);
                    p2_gp_write(p2, p2->fifo_hdr_tag | i, val);
                    break;
                }
            }
            break;
        default: /* Hold. */
            p2_gp_write(p2, p2->fifo_hdr_tag, val);
            break;
    }

    p2->fifo_hdr_count--;
}

/* ------------------------------------------------------------------------- */
/* Bypass unit (P2A): host data straight into Permedia memory, by its own    */
/* DMA master or written through an aperture, laid out as a texture (data    */
/* size, pitch from partial products, X/Y offsets). Patch layouts are kept   */
/* linear like everywhere else here.                                         */
/* ------------------------------------------------------------------------- */

static uint32_t p2_pitch(uint32_t mode);
static void     p2_fb_write(p2_t *p2, int64_t addr, int bpp, uint32_t val, uint32_t hwmask);

/* One data item (bypass data format: 8/16/32 bits, 4 bits, YUV planes) at
   item X, Y of the transfer. */
static void
p2_bypass_store(p2_t *p2, uint32_t x, uint32_t y, uint32_t v)
{
    const uint32_t ctl   = p2->bydma[(P2_BYDMA_CONTROL - P2_BYDMA_ADDRESS) >> 3];
    const uint32_t fmt   = (ctl >> 3) & 7;
    const uint32_t pitch = p2_pitch(ctl >> 8);
    const int64_t  base  = p2->bydma[(P2_BYDMA_MEMADDR - P2_BYDMA_ADDRESS) >> 3] & 0xffffff;
    const int64_t  tx    = x + ((ctl >> 17) & 31);
    const int64_t  ty    = y + ((ctl >> 22) & 31);
    const int64_t  texel = base + ty * pitch + tx;

    switch (fmt) {
        case 0:
            p2_fb_write(p2, texel, 1, v, 0xffffffff);
            break;
        case 1:
            p2_fb_write(p2, texel * 2, 2, v, 0xffffffff);
            break;
        case 2:
            p2_fb_write(p2, texel * 4, 4, v, 0xffffffff);
            break;
        case 3: {
            /* 4 bits, the low nibble first. */
            const uint32_t m = (texel & 1) ? 0xf0 : 0x0f;

            p2_fb_write(p2, texel >> 1, 1, (texel & 1) ? (v << 4) : v, m * 0x01010101);
            break;
        }
        case 4: /* Y plane into YUV 4:2:2 texels (byte 0). */
            p2_fb_write(p2, texel * 2, 1, v, 0xffffffff);
            break;
        case 5: /* U plane: byte 1 of the even texel of each pair. */
        case 6: /* V plane: byte 1 of the odd one. */
        {
            const int64_t t = base + ty * pitch + tx * 2 + (fmt == 6);

            p2_fb_write(p2, t * 2 + 1, 1, v, 0xffffffff);
            break;
        }
        default:
            break;
    }
}

static uint32_t
p2_bypass_swap(uint32_t ctl, uint32_t w)
{
    switch ((ctl >> 27) & 3) {
        case 1:
            return (w << 24) | ((w & 0xff00) << 8) | ((w >> 8) & 0xff00) | (w >> 24);
        case 2:
            return (w << 16) | (w >> 16);
        default:
            return w;
    }
}

/* One host dword of a transfer: the data items it holds, the scanline's
   edge byte masks applied to its first and last dwords. */
static void
p2_bypass_word(p2_t *p2, uint32_t w, uint32_t *x, uint32_t y, uint32_t width, int first)
{
    const uint32_t ctl   = p2->bydma[(P2_BYDMA_CONTROL - P2_BYDMA_ADDRESS) >> 3];
    const uint32_t mask  = p2->bydma[(P2_BYDMA_BYTEMASK - P2_BYDMA_ADDRESS) >> 3];
    const uint32_t fmt   = (ctl >> 3) & 7;
    const int      bits  = (fmt == 1) ? 16 : ((fmt == 2) ? 32 : ((fmt == 3) ? 4 : 8));
    const int      items = 32 / bits;
    const int      last  = (*x + items) >= width;

    w = p2_bypass_swap(ctl, w);
    for (int i = 0; (i < items) && (*x < width); i++) {
        const int byte = (i * bits) >> 3;

        /* Set mask bits leave that byte of the edge dword alone. */
        if (!((first && ((mask >> byte) & 1)) || (last && ((mask >> (16 + byte)) & 1))))
            p2_bypass_store(p2, *x, y, (bits == 32) ? w : ((w >> (i * bits)) & ((1u << bits) - 1)));
        (*x)++;
    }
}

static void p2_tex_restart(p2_t *p2);

/* ByDMAControl mode 1: the whole transfer from host memory at once. */
static void
p2_bypass_dma(p2_t *p2)
{
    const uint32_t ctl    = p2->bydma[(P2_BYDMA_CONTROL - P2_BYDMA_ADDRESS) >> 3];
    const uint32_t size   = p2->bydma[(P2_BYDMA_SIZE - P2_BYDMA_ADDRESS) >> 3];
    const uint32_t width  = size & 0xfff;
    const uint32_t height = (size >> 16) & 0xfff;
    const uint32_t fmt    = (ctl >> 3) & 7;
    const int      bits   = (fmt == 1) ? 16 : ((fmt == 2) ? 32 : ((fmt == 3) ? 4 : 8));
    const uint32_t words  = (width * bits + 31) / 32;
    uint32_t       src    = p2->bydma[0];

    for (uint32_t y = 0; y < height; y++) {
        uint32_t x = 0;
        uint32_t a = src;

        for (uint32_t i = 0; i < words; i++, a += 4)
            p2_bypass_word(p2, mem_readl_phys(a), &x, y, width, i == 0);
        src += p2->bydma[(P2_BYDMA_STRIDE - P2_BYDMA_ADDRESS) >> 3];
    }
    p2_raise_int(p2, INT_BYPASS_DMA);
    if (ctl & 4)
        p2_tex_restart(p2);
}

/* ByDMAControl modes 2/3: host writes to aperture 1/2 land at the transfer's
   next position, whatever their address. Returns 1 if the write was taken. */
static int
p2_bypass_aperture(p2_t *p2, int n, uint32_t val, int size)
{
    const uint32_t ctl    = p2->bydma[(P2_BYDMA_CONTROL - P2_BYDMA_ADDRESS) >> 3];
    const uint32_t sz     = p2->bydma[(P2_BYDMA_SIZE - P2_BYDMA_ADDRESS) >> 3];
    const uint32_t width  = sz & 0xfff;
    const uint32_t height = (sz >> 16) & 0xfff;

    if (((ctl & 3) != (uint32_t) (2 + n)) || (p2->bydma_y >= height) || !width)
        return 0;
    if (size < 4)
        val &= (1u << (size * 8)) - 1;
    p2_bypass_word(p2, val, &p2->bydma_x, p2->bydma_y, width, !p2->bydma_x);
    if (p2->bydma_x >= width) {
        p2->bydma_x = 0;
        if (++p2->bydma_y >= height) {
            p2_raise_int(p2, INT_BYPASS_DMA);
            if (ctl & 4)
                p2_tex_restart(p2);
        }
    }
    return 1;
}

/* Input DMA: feeds the input FIFO from system memory. DMACount counts words
   moved into the FIFO, not executed ones: behind a stalled graphics processor
   it goes on until the 256-entry FIFO is full (p2_out_space resumes it). */
static void
p2_dma_run(p2_t *p2)
{
    if (!p2->dma_count)
        return;
    while (p2->dma_count && (p2->hold_count < 256)) {
        p2_fifo_write(p2, p2_dma_swap(p2, mem_readl_phys(p2->dma_address)));
        p2->dma_address += 4;
        p2->dma_count--;
    }
    if (!p2->dma_count)
        p2_raise_int(p2, INT_DMA);
}

/* A write to DisplayData (bus 0, the DDC) or VSSerialBusControl (bus 1):
   DataOut/ClkOut drive the lines, and the bus monitor records what the bus
   then did -- a start (which raises the bus's interrupt), a stop, and the
   data bit at each rising clock. Its status bits clear by writing 1; Wait
   (and the DDC's monitor ID bits) are kept. */
static uint32_t
p2_i2c_write(p2_t *p2, int bus, uint32_t old, uint32_t val)
{
    void          *i2c    = bus ? p2->i2c_vs : p2->i2c_ddc;
    const uint32_t keep   = bus ? P2_I2C_WAIT : 0xe300; /* DDC: also UseMonitorID, MonitorIDOut */
    const uint32_t status = P2_I2C_VALID | P2_I2C_START | P2_I2C_STOP;
    const uint8_t  prev   = p2->bus_lines[bus];
    uint32_t       reg;
    uint8_t        lines;

    reg = (old & (P2_I2C_LATCHED | status)) & ~(val & status);
    reg |= val & (P2_I2C_CLK_OUT | P2_I2C_DATA_OUT | keep);
    i2c_gpio_set(i2c, !!(val & P2_I2C_CLK_OUT), !!(val & P2_I2C_DATA_OUT));

    lines = (i2c_gpio_get_scl(i2c) ? 2 : 0) | (i2c_gpio_get_sda(i2c) ? 1 : 0);
    if ((lines & 2) && (prev & 2)) {
        if ((prev & 1) && !(lines & 1)) {
            reg |= P2_I2C_START;
            p2_raise_int(p2, bus ? INT_VS_SERIAL : INT_DDC);
        } else if (!(prev & 1) && (lines & 1))
            reg |= P2_I2C_STOP;
    } else if ((lines & 2) && !(prev & 2))
        reg = (reg & ~P2_I2C_LATCHED) | ((lines & 1) ? P2_I2C_LATCHED : 0) | P2_I2C_VALID;
    p2->bus_lines[bus] = lines;

    return reg;
}

static uint32_t
p2_i2c_read(void *i2c, uint32_t val)
{
    val &= ~(P2_I2C_DATA_IN | P2_I2C_CLK_IN);
    if (i2c_gpio_get_scl(i2c))
        val |= P2_I2C_CLK_IN;
    if (i2c_gpio_get_sda(i2c))
        val |= P2_I2C_DATA_IN;
    return val;
}

/* Both buses released at reset. */
static void
p2_i2c_reset(p2_t *p2)
{
    p2->bus_lines[0] = p2->bus_lines[1] = 3;
    p2->vtg[VTG_DISPLAY_DATA] = p2_i2c_write(p2, 0, 0, P2_I2C_CLK_OUT | P2_I2C_DATA_OUT);
    p2->vs_regs[(P2_VS_SERIAL_BUS & 0xfff) >> 2] = p2_i2c_write(p2, 1, 0, P2_I2C_CLK_OUT | P2_I2C_DATA_OUT);
}

/* ------------------------------------------------------------------------- */
/* Video streams unit                                                        */
/* ------------------------------------------------------------------------- */

static uint32_t p2_yuv_to_rgb(uint32_t c);
static void     p2_unpack(uint32_t v, int fmt, int rgb, int shift_color, int shift_alpha, uint32_t c[4]);

#define VSR(p2, a) ((p2)->vs_regs[((a) & 0xfff) >> 2])

static int
p2_vs_unit_mode(const p2_t *p2)
{
    const int mode = VSR(p2, P2_VS_CONFIG) & VSCFG_UNIT_MODE;

    return (mode > 4) ? 0 : mode; /* 5-7: mode 0 */
}

/* Stream A runs in modes 1 (with the GP bus), 3 and 4 (16 bits wide);
   Stream B in modes 2 (16 bits wide) and 3. Otherwise it is held in
   reset. */
static int
p2_vs_enabled(const p2_t *p2, int b)
{
    const int mode = p2_vs_unit_mode(p2);

    return b ? ((mode == 2) || (mode == 3)) : ((mode == 1) || (mode == 3) || (mode == 4));
}

static void
p2_vs_vram_write(p2_t *p2, uint32_t addr, const uint8_t *src, int n)
{
    P2_GPU_SYNC(p2);
    for (int i = 0; i < n; i++) {
        const uint32_t a = (addr + i) & p2->vram_mask;

        p2->svga.vram[a] = src[i];
        p2_vram_changed(p2, a);
    }
}

/* The address of a stream's buffer row: the base and stride registers count
   64-bit words. */
static uint32_t
p2_vs_row_addr(const p2_t *p2, uint32_t base, int kind, int row)
{
    const uint32_t idx  = VSR(p2, base + kind + VS_INDEX) & 3;
    const uint32_t addr = (VSR(p2, base + kind + VS_ADDRESS + 8 * MIN(idx, 2)) & 0xfffff) << 3;

    return addr + (uint32_t) row * ((VSR(p2, base + kind + VS_STRIDE) & 0xfffff) << 3);
}

/* After a frame the stream moves to its next buffer, but never onto the one
   the host holds -- or, locked to the other stream, the one that stream is
   using. */
static void
p2_vs_next_buffer(p2_t *p2, uint32_t base, int kind, int lock)
{
    const uint32_t ctl   = VSR(p2, base + VS_CONTROL);
    const uint32_t nbuf  = (ctl & VSC_TRIPLE) ? 3 : 2;
    const uint32_t other = (base == P2_VSA_BASE) ? P2_VSB_BASE : P2_VSA_BASE;
    const uint32_t limit = lock ? VSR(p2, other + kind + VS_INDEX) : VSR(p2, base + kind + VS_HOST);
    const uint32_t next  = ((VSR(p2, base + kind + VS_INDEX) & 3) + 1) % nbuf;

    if (next != (limit & 3))
        VSR(p2, base + kind + VS_INDEX) = next;
}

/* VSStatus FieldOne0-2: the last three fields, newest in bit 0. */
static void
p2_vs_field_status(p2_t *p2, int b, int field_one)
{
    const int      shift = b ? 17 : 9;
    const uint32_t mask  = 7 << shift;
    uint32_t       st    = VSR(p2, P2_VS_STATUS);
    uint32_t       f     = (st & mask) >> shift;

    f  = ((f << 1) | !!field_one) & 7;
    st = (st & ~mask) | (f << shift);
    VSR(p2, P2_VS_STATUS) = st;
}

/* Lines of a field: NTSC 263 + 262, PAL 313 + 312. */
static int
p2_vs_field_lines(const p2_vs_stream_t *s)
{
    return (s->pal ? 313 : 263) - s->field;
}

static int
p2_vs_active_first(const p2_vs_stream_t *s)
{
    return s->pal ? P2_VS_ACTIVE_PAL : P2_VS_ACTIVE_NTSC;
}

static int
p2_vs_line_active(const p2_vs_stream_t *s, int line)
{
    const int first = p2_vs_active_first(s);

    return (line >= first) && (line < (first + s->height));
}

/* A line is VBI data when it is in the VBI window; the video window then
   does not see it. */
static int
p2_vs_line_is_vbi(const p2_t *p2, uint32_t base, int line)
{
    return (line >= (int) (VSR(p2, base + VS_VBI + VS_START_LINE) & 0x7ff)) &&
           (line < (int) (VSR(p2, base + VS_VBI + VS_END_LINE) & 0x7ff));
}

static int
p2_vs_line_is_video(const p2_t *p2, uint32_t base, const p2_vs_stream_t *s, int line)
{
    return p2_vs_line_active(s, line) && !p2_vs_line_is_vbi(p2, base, line) &&
           (line >= (int) (VSR(p2, base + VS_START_LINE) & 0x7ff)) &&
           (line < (int) (VSR(p2, base + VS_END_LINE) & 0x7ff));
}

/* The bytes of a line's data window. Each clock carries a byte, or two in
   the 16-bit wide modes; a 4:2:2 pixel pair is 4 bytes. */
static void
p2_vs_window(const p2_t *p2, uint32_t base, int kind, int wide, int len, int *start, int *end)
{
    const int bpc = wide ? 2 : 1;

    *start = (int) (VSR(p2, base + kind + VS_START_DATA) & 0x7ff) * bpc;
    *end   = (int) (VSR(p2, base + kind + VS_END_DATA) & 0x7ff) * bpc;
    *end   = MIN(*end, len) & ~3;
    *start &= ~3;
}

/* Stream A: one line of the decoder's field into memory. */
static void
p2_vsa_line(p2_t *p2)
{
    p2_vs_stream_t *s     = &p2->vsa;
    const uint32_t  cfg   = VSR(p2, P2_VS_CONFIG);
    const uint32_t  ctl   = VSR(p2, P2_VSA_BASE + VS_CONTROL);
    const int       wide  = (p2_vs_unit_mode(p2) == 4);
    const int       inter = !!(cfg & (VSCFG_INTERLACE_A | VSCFG_USE_FIELD_A));
    const int       field = inter ? s->field : 0;
    const int       line  = s->line;
    const int       act   = p2_vs_line_active(s, line);
    uint8_t        *buf   = p2->vs_line;
    uint8_t         out[2048 * 2];
    int             start;
    int             end;
    int             row;

    /* The decoder sends the picture on active lines and black on the rest. */
    if (act)
        saa7114_output_line(p2->saa7114, line - p2_vs_active_first(s), s->width, s->height, buf);
    else {
        for (int i = 0; i < (s->width * 2); i += 2) {
            buf[i]     = 0x80;
            buf[i + 1] = 0x10;
        }
    }

    if (p2_vs_line_is_vbi(p2, P2_VSA_BASE, line)) {
        /* VBI data: neither scaled nor mirrored. */
        if (!(ctl & VSC_VBI) || (!act && (cfg & VSCFG_VACTIVE_VBI_A)))
            return;
        row = s->rows[1]++;
        if ((ctl & VSAC_COMBINE) && inter)
            row = (row << 1) + field;
        p2_vs_window(p2, P2_VSA_BASE, VS_VBI, wide, s->width * 2, &start, &end);
        if (end > start)
            p2_vs_vram_write(p2, p2_vs_row_addr(p2, P2_VSA_BASE, VS_VBI, row), &buf[start], end - start);
        return;
    }

    if (!(ctl & VSC_VIDEO) || !p2_vs_line_is_video(p2, P2_VSA_BASE, s, line))
        return;
    if (inter && ((((ctl >> 9) & 3) == 1 && !field) || (((ctl >> 9) & 3) == 2 && field)))
        return; /* Discard FieldOne / FieldTwo */

    {
        const int sx = (ctl >> 3) & 3;
        const int sy = (ctl >> 5) & 3;
        const int n  = s->rows[0]++;
        int       pairs;

        if (n & ((1 << sy) - 1))
            return; /* Y scaling drops lines. */
        row = n >> sy;
        if (ctl & VSAC_MIRROR_Y)
            row = s->vrows - 1 - row;
        if ((ctl & VSAC_COMBINE) && inter)
            row = (row << 1) + ((ctl & VSAC_MIRROR_Y) ? !field : field);

        p2_vs_window(p2, P2_VSA_BASE, 0, wide, s->width * 2, &start, &end);
        pairs = ((end - start) >> 2) >> sx;
        for (int i = 0; i < pairs; i++) {
            /* X scaling averages: Y of the pixels of each output pixel, U and
               V of the pairs of each output pair. The stored order is YUYV
               (ReverseDataA takes UYVY in). */
            const int span = 1 << sx;
            const int rev  = !!(cfg & VSCFG_REVERSE_A);
            int       y[2] = { 0, 0 };
            int       u    = 0;
            int       v    = 0;
            const int o    = (ctl & VSAC_MIRROR_X) ? (pairs - 1 - i) : i;
            uint8_t  *d    = &out[o << 2];

            for (int j = 0; j < span; j++) {
                const uint8_t *p = &buf[start + ((i * span + j) << 2)];

                /* Pixels 2j and 2j + 1 of the span feed output pixel
                   (2j) / span and (2j + 1) / span. */
                y[(j << 1) / span] += p[rev];
                y[((j << 1) + 1) / span] += p[2 + rev];
                u += p[!rev];
                v += p[2 + !rev];
            }
            y[0] /= span;
            y[1] /= span;
            u /= span;
            v /= span;
            if (ctl & VSAC_MIRROR_X) {
                const int t = y[0];

                y[0] = y[1];
                y[1] = t;
            }
            d[0] = y[0];
            d[1] = u;
            d[2] = y[1];
            d[3] = v;
        }
        if (pairs > 0)
            p2_vs_vram_write(p2, p2_vs_row_addr(p2, P2_VSA_BASE, 0, row), out, pairs << 2);
    }
}

/* Stream B: one line of video from memory to the encoder, in any of the
   stream's colour formats (or YUV 4:2:2), 8, 16 or 32 bits a pixel. A TV is
   not shown anywhere: the picture is kept for "dev p2 tv". GammaCorrect is
   kept but not applied (its curve is not known), and VBI lines are read by
   nothing. */
static void
p2_vsb_line(p2_t *p2)
{
    p2_vs_stream_t *s     = &p2->vsb;
    const uint32_t  cfg   = VSR(p2, P2_VS_CONFIG);
    const uint32_t  ctl   = VSR(p2, P2_VSB_BASE + VS_CONTROL);
    const int       inter = !!(cfg & (VSCFG_INTERLACE_B | VSCFG_USE_FIELD_B));
    const int       field = inter ? s->field : 0;
    const int       line  = s->line;
    const int       fmt   = (ctl >> 4) & 31;
    const int       rgb   = !!(ctl & VSBC_RGB);
    const int       bpp   = 1 << ((ctl >> 9) & 3); /* bytes */
    /* Clocks a pixel: 4:2:2 or 565 on 8 bits takes two, unless both edges
       carry data or the port is 16 bits wide (mode 2). */
    const int cpp = ((p2_vs_unit_mode(p2) == 2) || (cfg & VSCFG_DOUBLE_EDGE_B)) ? 1 : 2;
    uint32_t  addr;
    int       first;
    int       last;
    int       tv_row;
    int       row;

    if (p2_vs_line_is_vbi(p2, P2_VSB_BASE, line)) {
        if ((ctl & VSC_VBI) && (p2_vs_line_active(s, line) || !(cfg & VSCFG_VACTIVE_VBI_B)))
            s->rows[1]++;
        return;
    }
    if (!(ctl & VSC_VIDEO) || !p2_vs_line_is_video(p2, P2_VSB_BASE, s, line))
        return;

    row = s->rows[0]++;
    if ((ctl & VSBC_COMBINE) && inter)
        row = (row << 1) + field;
    P2_GPU_SYNC(p2);
    addr   = p2_vs_row_addr(p2, P2_VSB_BASE, 0, row);
    tv_row = ((line - p2_vs_active_first(s)) << 1) + s->field;
    first  = (int) (VSR(p2, P2_VSB_BASE + VS_START_DATA) & 0x7ff) / cpp;
    last   = MIN((int) (VSR(p2, P2_VSB_BASE + VS_END_DATA) & 0x7ff) / cpp, P2_TV_WIDTH);
    if (!p2->tv_frame || (tv_row >= P2_TV_HEIGHT))
        return;

    for (int x = first; x < last; x++) {
        const int i = x - first;
        uint32_t  v = 0;
        uint32_t  c[4];

        for (int b = 0; b < bpp; b++)
            v |= (uint32_t) p2->svga.vram[(addr + i * bpp + b) & p2->vram_mask] << (b << 3);
        if (fmt == 19) {
            /* YUV 4:2:2: Y in each pixel's low byte, U with the even pixel
               and V with the odd one. */
            const uint32_t w = p2->svga.vram[(addr + (i ^ 1) * bpp + 1) & p2->vram_mask];
            const uint32_t u = (i & 1) ? w : ((v >> 8) & 0xff);
            const uint32_t r = (i & 1) ? ((v >> 8) & 0xff) : w;
            const uint32_t q = p2_yuv_to_rgb((v & 0xff) | (u << 8) | (r << 16));

            p2->tv_frame[tv_row * P2_TV_WIDTH + x] = ((q & 0xff) << 16) | (q & 0xff00) | ((q >> 16) & 0xff);
            continue;
        }
        if ((fmt == 11) || (fmt == 12)) {
            /* The Offset formats are 64 above the value. */
            v = (((v >> ((fmt == 12) ? 8 : 0)) & 0xff) - 64) & 0xff;
            p2_unpack(v, 11, rgb, 0, 0, c);
        } else
            p2_unpack(v, fmt, rgb, 0, 0, c);
        p2->tv_frame[tv_row * P2_TV_WIDTH + x] = (c[0] << 16) | (c[1] << 8) | c[2];
    }
}

static void
p2_vs_field_start(p2_t *p2, int b)
{
    p2_vs_stream_t *s    = b ? &p2->vsb : &p2->vsa;
    const uint32_t  base = b ? P2_VSB_BASE : P2_VSA_BASE;
    const uint32_t  ctl  = VSR(p2, base + VS_CONTROL);
    const int       inter = !!(VSR(p2, P2_VS_CONFIG) &
                         (b ? (VSCFG_INTERLACE_B | VSCFG_USE_FIELD_B) : (VSCFG_INTERLACE_A | VSCFG_USE_FIELD_A)));
    int             n    = 0;

    if (!b) {
        s->field = vinput_field(p2->vin);
        saa7114_output_size(p2->saa7114, &s->width, &s->height);
        s->width  = MIN(s->width, 2048);
        s->height = MIN(s->height, vinput_field_lines(p2->vin));
    }
    /* Without a field signal or interlace timing every field is field one. */
    p2_vs_field_status(p2, b, !inter || !s->field);
    s->rows[0] = s->rows[1] = 0;

    for (int l = 0; l < p2_vs_field_lines(s); l++)
        n += p2_vs_line_is_video(p2, base, s, l);
    s->vrows = b ? n : ((n + (1 << ((ctl >> 5) & 3)) - 1) >> ((ctl >> 5) & 3));
}

/* VRef: the field is over. A frame is a field, or both fields of an
   interlaced frame being combined. */
static void
p2_vs_field_end(p2_t *p2, int b)
{
    p2_vs_stream_t *s       = b ? &p2->vsb : &p2->vsa;
    const uint32_t  base    = b ? P2_VSB_BASE : P2_VSA_BASE;
    const uint32_t  ctl     = VSR(p2, base + VS_CONTROL);
    const int       inter   = !!(VSR(p2, P2_VS_CONFIG) &
                            (b ? (VSCFG_INTERLACE_B | VSCFG_USE_FIELD_B) : (VSCFG_INTERLACE_A | VSCFG_USE_FIELD_A)));
    const int       combine = inter && (ctl & (b ? VSBC_COMBINE : VSAC_COMBINE));
    const int       lock    = !!(ctl & (b ? VSBC_LOCK : VSAC_LOCK));
    const int       discard = b ? 0 : ((ctl >> 9) & 3);

    if (combine && !s->field)
        return;
    if (ctl & VSC_VIDEO) {
        /* A field Stream A discarded is no frame. */
        if (combine || !inter || !(((discard == 1) && !s->field) || ((discard == 2) && s->field)))
            p2_vs_next_buffer(p2, base, 0, lock);
    }
    if (ctl & VSC_VBI)
        p2_vs_next_buffer(p2, base, VS_VBI, lock);
}

/* A stream's line clock, from its decoder or encoder. */
static void
p2_vs_timer(p2_t *p2, int b)
{
    p2_vs_stream_t *s    = b ? &p2->vsb : &p2->vsa;
    const uint32_t  base = b ? P2_VSB_BASE : P2_VSA_BASE;

    timer_on_auto(&s->timer, s->line_period);

    if (!s->line)
        p2_vs_field_start(p2, b);
    VSR(p2, base + VS_CURRENT) = s->line;
    if (s->line == (int) (VSR(p2, base + VS_INTERRUPT) & 0x7ff))
        p2_raise_int(p2, b ? INT_VS_B : INT_VS_A);
    if (b)
        p2_vsb_line(p2);
    else
        p2_vsa_line(p2);

    if (++s->line >= p2_vs_field_lines(s)) {
        p2_vs_field_end(p2, b);
        s->line = 0;
        if (b)
            s->field ^= 1;
        else
            vinput_next_field(p2->vin);
    }
}

static void
p2_vsa_timer(void *priv)
{
    p2_vs_timer((p2_t *) priv, 0);
}

static void
p2_vsb_timer(void *priv)
{
    p2_vs_timer((p2_t *) priv, 1);
}

/* A stream runs while it is out of reset and its chip clocks it: Stream A
   with the decoder seeing a source, Stream B with an encoder. Leaving reset
   it waits for the next field. */
static void
p2_vs_update(p2_t *p2)
{
    for (int b = 0; b < 2; b++) {
        p2_vs_stream_t *s   = b ? &p2->vsb : &p2->vsa;
        const int       run = p2_vs_enabled(p2, b) && (b ? (p2->bt869 != NULL) : (p2->vin != NULL));

        if (run == s->running)
            continue;
        s->running = run;
        if (run) {
            s->line  = 0;
            s->field = 0;
            timer_on_auto(&s->timer, s->line_period);
        } else
            timer_disable(&s->timer);
    }
}

/* A ROM access takes the pins over: mode 0, both streams in reset until the
   host sets the mode again. */
static void
p2_vs_rom_access(p2_t *p2)
{
    if (p2_vs_unit_mode(p2)) {
        VSR(p2, P2_VS_CONFIG) &= ~VSCFG_UNIT_MODE;
        p2_vs_update(p2);
    }
}

/* Register write masks, by offset from the stream's base. */
static uint32_t
p2_vs_mask(uint32_t off, int b)
{
    switch (off) {
        case VS_CONTROL:
            return b ? 0x3fff : 0x1fff;
        case VS_INTERRUPT:
        case VS_CURRENT:
        case VS_START_LINE:
        case VS_END_LINE:
        case VS_START_DATA:
        case VS_END_DATA:
        case VS_VBI + VS_START_LINE:
        case VS_VBI + VS_END_LINE:
        case VS_VBI + VS_START_DATA:
        case VS_VBI + VS_END_DATA:
            return 0x7ff;
        case VS_HOST:
        case VS_INDEX:
        case VS_VBI + VS_HOST:
        case VS_VBI + VS_INDEX:
            return 3;
        case VS_ADDRESS:
        case VS_ADDRESS + 8:
        case VS_ADDRESS + 16:
        case VS_STRIDE:
        case VS_VBI + VS_ADDRESS:
        case VS_VBI + VS_ADDRESS + 8:
        case VS_VBI + VS_ADDRESS + 16:
        case VS_VBI + VS_STRIDE:
            return 0xfffff;
        case VS_FIFO:
            return 0xffff;
        default:
            return 0;
    }
}

static void
p2_vs_write(p2_t *p2, uint32_t addr, uint32_t val)
{
    if (addr < P2_VS_CONFIG) {
        /* The GP bus (mode 1): no device answers, so the access times
           out. Outside mode 1 the bus is off. */
        if (p2_vs_unit_mode(p2) == 1)
            VSR(p2, P2_VS_STATUS) |= 1;
        return;
    }

    switch (addr) {
        case P2_VS_CONFIG:
            VSR(p2, addr) = val & 0x1fffffff;
            p2_vs_update(p2);
            return;
        case P2_VS_STATUS:
            /* GPBusTimeOut, FifoOverflowA, FifoUnderflowB: write 1 to clear. */
            VSR(p2, addr) &= ~(val & 0x00010101);
            return;
        case P2_VS_SERIAL_BUS:
            VSR(p2, addr) = p2_i2c_write(p2, 1, VSR(p2, addr), val);
            return;
        default:
            break;
    }

    if ((addr >= P2_VSA_BASE) && (addr <= (P2_VSB_BASE + VS_FIFO))) {
        const int      b    = addr >= P2_VSB_BASE;
        const uint32_t off  = addr - (b ? P2_VSB_BASE : P2_VSA_BASE);
        const uint32_t mask = p2_vs_mask(off, b);

        if (mask)
            VSR(p2, addr) = val & mask;
    }
}

static uint32_t
p2_vs_read(p2_t *p2, uint32_t addr)
{
    if (addr < P2_VS_CONFIG) {
        if (p2_vs_unit_mode(p2) == 1)
            VSR(p2, P2_VS_STATUS) |= 1;
        return 0;
    }
    if (addr == P2_VS_SERIAL_BUS)
        return p2_i2c_read(p2->i2c_vs, VSR(p2, addr));
    if ((addr == P2_VS_CONFIG) || (addr == P2_VS_STATUS) ||
        ((addr >= P2_VSA_BASE) && (addr <= (P2_VSB_BASE + VS_FIFO))))
        return VSR(p2, addr);
    return 0;
}

static void
p2_vs_reset(p2_t *p2)
{
    memset(p2->vs_regs, 0, sizeof(p2->vs_regs));
    VSR(p2, P2_VS_CONFIG) = 0x000001f0; /* ROMPulse 31 */
    /* The host index starts at 2 for Stream A, the stream's own at 2 for B. */
    VSR(p2, P2_VSA_BASE + VS_HOST)          = 2;
    VSR(p2, P2_VSA_BASE + VS_VBI + VS_HOST) = 2;
    VSR(p2, P2_VSB_BASE + VS_INDEX)          = 2;
    VSR(p2, P2_VSB_BASE + VS_VBI + VS_INDEX) = 2;
    p2_vs_update(p2);
}

static void
p2_vtg_write(p2_t *p2, int idx, uint32_t val)
{
    svga_t *svga = &p2->svga;

    switch (idx) {
        case VTG_LINE_COUNT:
            return;
        case VTG_DISPLAY_DATA:
            p2->vtg[idx] = p2_i2c_write(p2, 0, p2->vtg[idx], val);
            return;
        case VTG_SCREEN_BASE:
            p2->vtg[idx] = val;
            if (p2->core) {
                /* Latched at the next vertical retrace. */
                if (p2_vtg_active(p2))
                    ((vgacore_t *) svga->vgacore)->ext.fb_start = (val & 0xfffff) << 3;
                return;
            }
            if (p2_vtg_active(p2))
                svga->memaddr_latch = (val & 0xfffff) << 1;
            svga->fullchange = 3;
            return;
        default:
            break;
    }

    if (p2->vtg[idx] != val) {
        p2->vtg[idx] = val;
        if (idx <= VTG_VIDEO_CONTROL)
            svga_recalctimings(svga);
    }
}

static void
p2_ctrl_write_int(p2_t *p2, uint32_t addr, uint32_t val)
{
    svga_t *svga = &p2->svga;

    addr &= 0xfffc;

    if (addr >= 0x8000) {
        p2_gp_write(p2, (addr - 0x8000) >> 3, val);
        return;
    }

    switch (addr & 0xf000) {
        case 0x2000:
            p2_fifo_write(p2, val);
            return;

        case 0x3000:
            if (!(addr & 7) && ((addr & 0xfff) >> 3) < VTG_NUM) {
                p2_vtg_write(p2, (addr & 0xfff) >> 3, val);
                /* BypassPending until the frame blank takes the new base
                   (BufferSwapCtl SyncOnFrameBlank or LimitToFrameRate). */
                if ((((addr & 0xfff) >> 3) == VTG_SCREEN_BASE) && p2_vtg_active(p2) &&
                    (((p2->vtg[VTG_VIDEO_CONTROL] >> 9) & 3) != 1))
                    p2->base_pending = 1;
            }
            return;

        case 0x4000:
            /* The RAMDAC's registers are byte 0 of each 8-byte slot; a write
               to the rest of the slot reaches nothing. The ELSA Win9x driver
               writes a cursor position register as two words (the value at
               +0, zero at +2), and the zero wiped the position: the pointer
               sat off screen at 0,0. */
            if (!(addr & 7))
                p2_dac_write(p2, (addr >> 3) & 0x0f, val & 0xff);
            return;

        case 0x5000:
            p2_vs_write(p2, addr, val);
            return;

        case 0x6000:
            if ((addr & 0xffe0) == 0x63c0) {
                /* The VGA registers, byte for byte at 0x3c0 + offset. */
                p2_out(0x3c0 + (addr & 0x1f), val & 0xff, p2);
                p2_out(0x3c1 + (addr & 0x1f), (val >> 8) & 0xff, p2);
                return;
            }
            if (addr < 0x6010)
                p2->ext_brd[(addr >> 3) & 1] = val;
            return;

        default:
            break;
    }

    switch (addr) {
        case P2_RESET_STATUS:
            p2_gp_reset(p2);
            break;
        case P2_INT_ENABLE:
            p2->int_enable = val;
            p2_update_irq(p2);
            break;
        case P2_INT_FLAGS:
            p2->int_flags &= ~val;
            p2_update_irq(p2);
            break;
        case P2_DMA_ADDRESS:
            p2->dma_address = val;
            break;
        case P2_DMA_COUNT:
            p2->dma_count = val & 0xffff;
            p2_dma_run(p2);
            break;
        case P2_ERROR_FLAGS:
            p2->error_flags &= ~val;
            break;
        case P2_OUT_DMA_ADDR:
            p2->out_dma_address = val & ~3;
            break;
        case P2_OUT_DMA_COUNT:
            p2->out_dma_count  = val & 0xffff;
            p2->out_dma_cursor = p2->out_dma_address;
            p2_out_dma_run(p2);
            p2_out_space(p2);
            break;
        case P2_VCLK_CTL:
            p2->vclk_ctl = val;
            svga_recalctimings(svga);
            break;
        case P2_TEST_REGISTER:
            p2->test_register = val;
            break;
        case P2_APERTURE_ONE:
            p2->aperture[0] = val;
            break;
        case P2_APERTURE_TWO:
            p2->aperture[1] = val;
            break;
        case P2_DMA_CONTROL:
            p2->dma_control = val;
            break;
        case P2_FIFO_DISCON:
            p2->fifo_discon = val;
            break;
        case P2_AGP_TEX_BASE:
            p2->agp_tex_base = val;
            break;
        case P2_BYDMA_ADDRESS:
        case P2_BYDMA_STRIDE:
        case P2_BYDMA_MEMADDR:
        case P2_BYDMA_SIZE:
        case P2_BYDMA_BYTEMASK:
            p2->bydma[(addr - P2_BYDMA_ADDRESS) >> 3] = val;
            break;
        case P2_BYDMA_CONTROL:
            p2->bydma[(addr - P2_BYDMA_ADDRESS) >> 3] = val;
            p2->bydma_x = p2->bydma_y = 0;
            p2_log("P2: bypass ctl %08X src %08X stride %08X mem %08X size %08X mask %08X\n", val, p2->bydma[0],
                   p2->bydma[(P2_BYDMA_STRIDE - P2_BYDMA_ADDRESS) >> 3], p2->bydma[(P2_BYDMA_MEMADDR - P2_BYDMA_ADDRESS) >> 3],
                   p2->bydma[(P2_BYDMA_SIZE - P2_BYDMA_ADDRESS) >> 3], p2->bydma[(P2_BYDMA_BYTEMASK - P2_BYDMA_ADDRESS) >> 3]);
            if ((val & 3) == 1)
                p2_bypass_dma(p2);
            break;
        case P2_BYDMA_COMPLETE:
            p2_tex_restart(p2);
            break;
        case P2_CHIP_CONFIG:
            p2->chip_config = (p2->chip_config & 0x00000200) | (val & ~0x00000200);
            break;

        case P2_REBOOT:
            break;
        case P2_MEM_CONTROL:
            p2->mem_control = val;
            break;
        case P2_BOOT_ADDRESS:
            p2->boot_address = val;
            break;
        case P2_MEM_CONFIG:
            p2->mem_config = val;
            break;
        case P2_BYPASS_MASK:
            p2->bypass_mask = val;
            break;
        case P2_FB_WRITE_MASK:
            p2->fb_write_mask = val;
            break;

        default:
            p2_log("P2: unhandled control write %04X = %08X\n", addr, val);
            break;
    }
}

static uint32_t
p2_ctrl_read_int(p2_t *p2, uint32_t addr)
{
    svga_t  *svga = &p2->svga;
    uint32_t ret  = 0x00000000;

    addr &= 0xfffc;

    if (addr >= 0x8000)
        return p2->gp[((addr - 0x8000) >> 3) & (GP_TAGS - 1)];

    switch (addr & 0xf000) {
        case 0x2000:
            ret = p2_out_fifo_pop(p2);
            p2_out_space(p2);
            return ret;

        case 0x3000:
            if (!(addr & 7) && ((addr & 0xfff) >> 3) < VTG_NUM) {
                if (((addr & 0xfff) >> 3) == VTG_LINE_COUNT)
                    return svga->vc;
                if (((addr & 0xfff) >> 3) == VTG_DISPLAY_DATA)
                    return p2_i2c_read(p2->i2c_ddc, p2->vtg[VTG_DISPLAY_DATA]);
                if (((addr & 0xfff) >> 3) == VTG_VIDEO_CONTROL)
                    /* BypassPending, GPPending (a SuspendUntilFrameBlank's
                       base waiting); RightFrame stays 0 (no stereo). */
                    return (p2->vtg[VTG_VIDEO_CONTROL] & 0x00011e7f) | (p2->base_pending ? 0x80 : 0) |
                           (p2->suspended ? 0x100 : 0);
                return p2->vtg[(addr & 0xfff) >> 3];
            }
            return 0;

        case 0x4000:
            return (addr & 7) ? 0 : p2_dac_read(p2, (addr >> 3) & 0x0f);

        case 0x5000:
            return p2_vs_read(p2, addr);

        case 0x6000:
            if ((addr & 0xffe0) == 0x63c0)
                return p2_in(0x3c0 + (addr & 0x1f), p2) | (p2_in(0x3c1 + (addr & 0x1f), p2) << 8);
            if (addr < 0x6010)
                return p2->ext_brd[(addr >> 3) & 1];
            return 0;

        default:
            break;
    }

    switch (addr) {
        case P2_RESET_STATUS:
            ret = 0; /* Never busy resetting. */
            break;
        case P2_INT_ENABLE:
            ret = p2->int_enable;
            break;
        case P2_INT_FLAGS:
            ret = p2->int_flags | (p2_svga_irq(p2) ? 0x80000000 : 0);
            break;
        case P2_IN_FIFO_SPACE:
            /* Empty: 256 entries and two more in the input stage. ELSA's NT
               driver waits for 258 before it touches the core. */
            ret = 258;
            if (p2->hold_count)
                /* Words held behind a stall fill the FIFO: the host waits. */
                ret = (p2->hold_count >= 256) ? 0 : (256 - p2->hold_count);
            break;
        case P2_OUT_FIFO_WORDS:
            /* The real FIFO holds 8 words: drivers read as many as this says
               into buffers sized for the transfer (3Dlabs' 3dextdd). */
            ret = MIN(p2->out_count, 8);
            break;
        case P2_DMA_ADDRESS:
            ret = p2->dma_address;
            break;
        case P2_DMA_COUNT:
            ret = p2->dma_count;
            break;
        case P2_ERROR_FLAGS:
            ret = p2->error_flags;
            break;
        case P2_VCLK_CTL:
            ret = p2->vclk_ctl;
            break;
        case P2_TEST_REGISTER:
            ret = p2->test_register;
            break;
        case P2_APERTURE_ONE:
            ret = p2->aperture[0];
            break;
        case P2_APERTURE_TWO:
            ret = p2->aperture[1];
            break;
        case P2_DMA_CONTROL:
            ret = p2->dma_control;
            break;
        case P2_OUT_DMA_ADDR:
            ret = p2->out_dma_address;
            break;
        case P2_OUT_DMA_COUNT:
            ret = p2->out_dma_count;
            break;
        case P2_FIFO_DISCON:
            ret = p2->fifo_discon;
            break;
        case P2_AGP_TEX_BASE:
            ret = p2->agp_tex_base;
            break;
        case P2_BYDMA_ADDRESS:
        case P2_BYDMA_STRIDE:
        case P2_BYDMA_MEMADDR:
        case P2_BYDMA_SIZE:
        case P2_BYDMA_BYTEMASK:
        case P2_BYDMA_CONTROL:
            ret = p2->bydma[(addr - P2_BYDMA_ADDRESS) >> 3];
            break;
        case P2_BYDMA_COMPLETE:
            ret = p2->tex_invalid ? 1 : 0; /* The texture invalid flag. */
            break;
        case P2_CHIP_CONFIG:
            ret = p2->chip_config;
            break;
        case P2_MEM_CONTROL:
            ret = p2->mem_control;
            break;
        case P2_BOOT_ADDRESS:
            ret = p2->boot_address;
            break;
        case P2_MEM_CONFIG:
            ret = p2->mem_config;
            break;
        case P2_BYPASS_MASK:
            ret = p2->bypass_mask;
            break;
        case P2_FB_WRITE_MASK:
            ret = p2->fb_write_mask;
            break;
        case P2_MCLK_COUNT:
            /* Free-running MClk cycle count: drivers time loops and
               measure the clock with it (ELSA's waits on it at boot). */
            ret = (uint32_t) (uint64_t) ((double) tsc * 4294967296.0 / (double) TIMER_USEC * (p2_memclk(p2) / 1000000.0));
            break;
        default:
            p2_log("P2: unhandled control read %04X\n", addr);
            break;
    }

    return ret;
}

/* Level 2 logging traces every control space access (not the GP's). */
static void
p2_ctrl_write(p2_t *p2, uint32_t addr, uint32_t val)
{
    if ((p2_do_log >= 2) && ((addr & 0xfffc) < 0x8000) && ((addr & 0xf000) != 0x2000))
        pclog("P2: W %04X = %08X\n", addr & 0xfffc, val);
    p2_ctrl_write_int(p2, addr, val);
}

static uint32_t
p2_ctrl_read(p2_t *p2, uint32_t addr)
{
    uint32_t ret = p2_ctrl_read_int(p2, addr);

    if ((p2_do_log >= 2) && ((addr & 0xfffc) != P2_IN_FIFO_SPACE) && ((addr & 0xfffc) != 0x3070))
        pclog("P2: R %04X = %08X\n", addr & 0xfffc, ret);
    return ret;
}

static uint8_t
p2_mmio_readb(uint32_t addr, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    addr &= 0xffff;
    if ((addr & 0xffe0) == 0x63c0)
        return p2_in(0x3c0 + (addr & 0x1f), p2);
    return p2_ctrl_read(p2, addr) >> ((addr & 3) << 3);
}

static uint16_t
p2_mmio_readw(uint32_t addr, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    addr &= 0xffff;
    if ((addr & 0xffe0) == 0x63c0)
        return p2_in(0x3c0 + (addr & 0x1f), p2) | (p2_in(0x3c1 + (addr & 0x1f), p2) << 8);
    return p2_ctrl_read(p2, addr) >> ((addr & 2) << 3);
}

static uint32_t
p2_mmio_readl(uint32_t addr, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    return p2_ctrl_read(p2, addr & 0xffff);
}

static void
p2_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    addr &= 0xffff;
    if ((addr & 0xffe0) == 0x63c0)
        p2_out(0x3c0 + (addr & 0x1f), val, p2);
    else if ((addr & 0xf000) == 0x4000) {
        if (!(addr & 7))
            p2_dac_write(p2, (addr >> 3) & 0x0f, val);
    } else
        p2_ctrl_write(p2, addr, val);
}

static void
p2_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    addr &= 0xffff;
    if ((addr & 0xffe0) == 0x63c0) {
        p2_out(0x3c0 + (addr & 0x1f), val & 0xff, p2);
        p2_out(0x3c1 + (addr & 0x1f), val >> 8, p2);
    } else if (((addr & 0xf000) == 0x4000) && (addr & 7)) {
        /* The upper half of a RAMDAC slot holds nothing (the control
           space handler would take it as a write of the whole register). */
    } else
        p2_ctrl_write(p2, addr, val);
}

static void
p2_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    p2_ctrl_write(p2, addr & 0xffff, val);
}

/* ------------------------------------------------------------------------- */
/* Graphics processor                                                        */
/* ------------------------------------------------------------------------- */

#define TAG_FILTER_MODE        0x180
#define TAG_SYNC               0x188
#define TAG_SUSPEND_FRAMEBLANK 0x18f

/* The input FIFO is not drained while an upload waits for the host or a
   page flip waits for the frame blank. */
static int
p2_gp_stalled(p2_t *p2)
{
    return (p2->raster.active && p2->raster.out_wait) || p2->suspended || p2->tex_invalid;
}

static void
p2_gp_reset(p2_t *p2)
{
    p2->fifo_hdr_count = 0;
    p2->out_rd = p2->out_wr = p2->out_count = 0;
    p2->hold_rd = p2->hold_wr = p2->hold_count = 0;
    p2->raster.active   = 0;
    p2->raster.out_wait = 0;
    p2->suspended       = 0;
    p2->tex_invalid     = 0;
}

static void
p2_gp_write(p2_t *p2, uint32_t tag, uint32_t val)
{
    tag &= GP_TAGS - 1;

    /* Behind a stalled upload or a frame blank wait, later writes wait in the input FIFO. */
    if (p2_gp_stalled(p2) || (p2->hold_count && !p2->in_resume)) {
        if (p2->hold_count >= P2_HOLD_QUEUE) {
            if (!p2->hold_overflow++)
                pclog("P2: input FIFO hold queue overflow (tag %03X)\n", tag);
        } else {
            p2->hold_tag[p2->hold_wr] = tag;
            p2->hold_val[p2->hold_wr] = val;
            p2->hold_wr               = (p2->hold_wr + 1) & (P2_HOLD_QUEUE - 1);
            p2->hold_count++;
        }
        return;
    }

    if (p2_do_log >= 3)
        pclog("P2: GP %03X = %08X\n", tag, val);
    p2->tag_count[tag]++;

    switch (tag) {
        case TAG_SYNC:
            /* Everything before it has finished: tell the host. */
            if (p2->gp[TAG_FILTER_MODE] & (1 << 10))
                p2_out_fifo_push(p2, TAG_SYNC);
            if (p2->gp[TAG_FILTER_MODE] & (1 << 11))
                p2_out_fifo_push(p2, val);
            if (val & (1 << 31))
                p2_raise_int(p2, INT_SYNC);
            break;

        case TAG_SUSPEND_FRAMEBLANK:
            /* Page flip: hold everything after it until the next frame blank,
               which shows the frame at this address (VTG ScreenBase units). */
            p2->gp[tag]        = val;
            p2->suspend_base   = val;
            p2->suspended      = 1;
            break;

        default:
            p2->gp[tag] = val;
            p2_gp_command(p2, tag, val);
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Rasterizer and framebuffer units (the 2D paths)                           */
/*                                                                           */
/* The fragment rules follow the Permedia 2 model in ES40's                  */
/* src/graphics/Permedia2.cpp (Copyright (C) 2026 gdwnldsKSC,                */
/* BSD-1-Clause): packed DWORD groups widened to native pixels, separate     */
/* source (FBReadMode) and destination (FBWriteConfig) pitches, the 64-bit   */
/* block fill pattern, bit mask and host data streams.                       */
/* ------------------------------------------------------------------------- */

#define TAG_START_X_DOM         0x000
#define TAG_DX_DOM              0x001
#define TAG_START_X_SUB         0x002
#define TAG_DX_SUB              0x003
#define TAG_START_Y             0x004
#define TAG_DY                  0x005
#define TAG_COUNT               0x006
#define TAG_RENDER              0x007
#define TAG_CONTINUE_NEW_LINE   0x008
#define TAG_CONTINUE_NEW_DOM    0x009
#define TAG_CONTINUE_NEW_SUB    0x00a
#define TAG_CONTINUE            0x00b
#define TAG_BIT_MASK_PATTERN    0x00d
#define TAG_RASTERIZER_MODE     0x014
#define TAG_Y_LIMITS            0x015
#define TAG_X_LIMITS            0x019
#define TAG_RECT_ORIGIN         0x01a
#define TAG_RECT_SIZE           0x01b
#define TAG_PACKED_DATA_LIMITS  0x02a
#define TAG_SCISSOR_MODE        0x030
#define TAG_SCISSOR_MIN         0x031
#define TAG_SCISSOR_MAX         0x032
#define TAG_SCREEN_SIZE         0x033
#define TAG_AREA_STIPPLE_MODE   0x034
#define TAG_WINDOW_ORIGIN       0x039
#define TAG_AREA_STIPPLE_PAT    0x040
#define TAG_S_START             0x071
#define TAG_DS_DX               0x072
#define TAG_T_START             0x074
#define TAG_TEXTURE_BASE        0x0b0
#define TAG_TEXTURE_MAP_FORMAT  0x0b1
#define TAG_TEXTURE_DATA_FORMAT 0x0b2
#define TAG_DS_DY_DOM           0x073
#define TAG_DT_DX               0x075
#define TAG_DT_DY_DOM           0x076
#define TAG_TEXEL_LUT_INDEX     0x098
#define TAG_TEXEL_LUT_DATA      0x099
#define TAG_TEXEL0              0x0c0
#define TAG_TEXEL_LUT_MODE      0x0cf
#define TAG_TEXEL_LUT0          0x1d0
#define TAG_TEXTURE_READ_MODE   0x0ce
#define TAG_R_START             0x0f0
#define TAG_A_START             0x0f9
#define TAG_COLOR_DDA_MODE      0x0fc
#define TAG_CONSTANT_COLOR      0x0fd
#define TAG_COLOR               0x0fe
#define TAG_DITHER_MODE         0x103
#define TAG_FB_SOFT_WRITE_MASK  0x104
#define TAG_LOGICAL_OP_MODE     0x105
#define TAG_FB_WRITE_DATA       0x106
#define TAG_TEXTURE_DATA        0x11d
#define TAG_TEXTURE_DL_OFFSET   0x11e
#define TAG_FB_READ_MODE        0x150
#define TAG_FB_SOURCE_OFFSET    0x151
#define TAG_FB_PIXEL_OFFSET     0x152
#define TAG_FB_COLOR            0x153
#define TAG_FB_DATA             0x154
#define TAG_FB_SOURCE_DATA      0x155
#define TAG_FB_WINDOW_BASE      0x156
#define TAG_FB_WRITE_MODE       0x157
#define TAG_FB_HW_WRITE_MASK    0x158
#define TAG_FB_BLOCK_COLOR      0x159
#define TAG_FB_READ_PIXEL       0x15a
#define TAG_FB_WRITE_CONFIG     0x15d
#define TAG_FB_BLOCK_COLOR_U    0x18d
#define TAG_FB_BLOCK_COLOR_L    0x18e
#define TAG_FB_SOURCE_BASE      0x1b0
#define TAG_FB_SOURCE_DELTA     0x1b1
#define TAG_CONFIG              0x1b2

/* 3D units. */
#define TAG_TEXTURE_ADDR_MODE   0x070
#define TAG_Q_START             0x077
#define TAG_DQ_DX               0x078
#define TAG_DQ_DY_DOM           0x079
#define TAG_TEXTURE_COLOR_MODE  0x0d0
#define TAG_FOG_MODE            0x0d2
#define TAG_FOG_COLOR           0x0d3
#define TAG_F_START             0x0d4
#define TAG_DF_DX               0x0d5
#define TAG_DF_DY_DOM           0x0d6
#define TAG_KS_START            0x0d9
#define TAG_DKS_DX              0x0da
#define TAG_DKS_DY_DOM          0x0db
#define TAG_KD_START            0x0dc
#define TAG_DKD_DX              0x0dd
#define TAG_DKD_DY_DOM          0x0de
#define TAG_ALPHA_BLEND_MODE    0x102
#define TAG_LB_READ_MODE        0x110
#define TAG_LB_READ_FORMAT      0x111
#define TAG_LB_SOURCE_OFFSET    0x112
#define TAG_LB_WINDOW_BASE      0x117
#define TAG_LB_WRITE_MODE       0x118
#define TAG_LB_WRITE_FORMAT     0x119
#define TAG_WINDOW              0x130
#define TAG_STENCIL_MODE        0x131
#define TAG_STENCIL_DATA        0x132
#define TAG_STENCIL             0x133
#define TAG_DEPTH_MODE          0x134
#define TAG_DEPTH               0x135
#define TAG_Z_START_U           0x136
#define TAG_Z_START_L           0x137
#define TAG_DZ_DX_U             0x138
#define TAG_DZ_DX_L             0x139
#define TAG_DZ_DY_DOM_U         0x13a
#define TAG_DZ_DY_DOM_L         0x13b
#define TAG_YUV_MODE            0x1e0
#define TAG_CHROMA_UPPER        0x1e1
#define TAG_CHROMA_LOWER        0x1e2
#define TAG_ALPHA_MAP_UPPER     0x1e3
#define TAG_ALPHA_MAP_LOWER     0x1e4
#define TAG_TEXEL_LUT_ADDRESS   0x09a
#define TAG_TEXEL_LUT_TRANSFER  0x09b
#define TAG_LB_DATA             0x113
#define TAG_LB_STENCIL          0x115
#define TAG_LB_DEPTH            0x116
#define TAG_TEXTURE_ID          0x1ee
#define TAG_TEXEL_LUT_ID        0x1ef
/* Delta unit: three vertices of 16 parameters, fixed point then float. */
#define TAG_V0_FIXED            0x200
#define TAG_V0_FLOAT            0x230
#define TAG_DELTA_MODE          0x260
#define TAG_DRAW_TRIANGLE       0x261
#define TAG_REPEAT_TRIANGLE     0x262
#define TAG_DRAW_LINE01         0x263
#define TAG_DRAW_LINE10         0x264
#define TAG_REPEAT_LINE         0x265

#define RENDER_AREA_STIPPLE  (1 << 0)
#define RENDER_FAST_FILL     (1 << 3)
#define RENDER_PRIM_MASK     0xc0
#define RENDER_SYNC_BITMASK  (1 << 11)
#define RENDER_SYNC_HOSTDATA (1 << 12)
#define RENDER_TEXTURE       (1 << 13)
#define RENDER_FOG           (1 << 14)
#define RENDER_SUBPIXEL      (1 << 16)
#define RENDER_REUSE_BITMASK (1 << 17)
#define RENDER_X_POSITIVE    (1 << 21)
#define RENDER_Y_POSITIVE    (1 << 22)

#define PRIM_LINE  0x00
#define PRIM_TRAP  0x40
#define PRIM_POINT 0x80
#define PRIM_RECT  0xc0

#define FBRM_SRC_ENABLE (1 << 9)
#define FBRM_DST_ENABLE (1 << 10)
#define FBRM_DATA_TYPE  (1 << 15)
#define FBRM_ORIGIN_BOT (1 << 16)
#define FBRM_PACKED     (1 << 19)

static int
p2_sext(uint32_t v, int bits)
{
    return (int32_t) (v << (32 - bits)) >> (32 - bits);
}

/* The integer part of a 16.16 DDA value, rounding towards minus infinity. */
static int64_t
p2_fixed_int(int64_t v)
{
    return (v >= 0) ? (v / 65536) : -((-v + 65535) / 65536);
}

/* Partial products: three 3-bit codes, each 0 or 32 << (code - 1) pixels. */
static uint32_t
p2_pitch(uint32_t mode)
{
    uint32_t pitch = 0;

    for (int i = 0; i < 9; i += 3) {
        const uint32_t pp = (mode >> i) & 7;

        if (pp)
            pitch += 1 << (pp + 4);
    }

    return pitch;
}

static int
p2_fb_bpp(p2_t *p2)
{
    switch (p2->gp[TAG_FB_READ_PIXEL] & 7) {
        case 0:
            return 1;
        case 1:
            return 2;
        case 4:
            return 3;
        default:
            return 4;
    }
}

static uint32_t
p2_fb_read(p2_t *p2, int64_t addr, int bpp)
{
    const uint8_t *vram = p2->svga.vram;
    uint32_t       v    = 0;

    P2_GPU_SYNC(p2);
    if ((addr < 0) || (addr > (int64_t) p2->vram_size - bpp))
        return 0;
    for (int i = 0; i < bpp; i++)
        v |= (uint32_t) vram[addr + i] << (i << 3);
    return v;
}

static void
p2_fb_write(p2_t *p2, int64_t addr, int bpp, uint32_t val, uint32_t hwmask)
{
    uint8_t *vram = p2->svga.vram;

    P2_GPU_SYNC(p2);
    if ((addr < 0) || (addr > (int64_t) p2->vram_size - bpp))
        return;
    for (int i = 0; i < bpp; i++) {
        const uint32_t a = (uint32_t) addr + i;
        const uint8_t  m = hwmask >> ((a & 3) << 3);

        vram[a] = (vram[a] & ~m) | ((val >> (i << 3)) & m);
    }
    p2_vram_changed(p2, (uint32_t) addr);
    p2_vram_changed(p2, (uint32_t) addr + bpp - 1);
}

static uint32_t
p2_logic_op(int op, uint32_t s, uint32_t d)
{
    switch (op & 15) {
        case 0:
            return 0;
        case 1:
            return s & d;
        case 2:
            return s & ~d;
        case 3:
            return s;
        case 4:
            return ~s & d;
        case 5:
            return d;
        case 6:
            return s ^ d;
        case 7:
            return s | d;
        case 8:
            return ~(s | d);
        case 9:
            return ~(s ^ d);
        case 10:
            return ~d;
        case 11:
            return s | ~d;
        case 12:
            return ~s;
        case 13:
            return ~s | d;
        case 14:
            return ~(s & d);
        default:
            return 0xffffffff;
    }
}

/* Colour formats of the texture, alpha blend and dither units: R, G, B and A
   widths and the lowest bit (the "Back" formats sit in the upper half). In
   BGR order red is packed lowest, in RGB order blue. */
typedef struct p2_color_fmt_t {
    uint8_t r, g, b, a, base;
} p2_color_fmt_t;

static const p2_color_fmt_t p2_color_fmts[32] = {
    [0] = { 8, 8, 8, 8, 0 },  [1] = { 5, 5, 5, 1, 0 },  [2] = { 4, 4, 4, 4, 0 },
    [5] = { 3, 3, 2, 0, 0 },  [6] = { 3, 3, 2, 0, 8 },  [9] = { 2, 3, 2, 1, 0 },
    [10] = { 2, 3, 2, 1, 8 }, [11] = { 2, 3, 2, 0, 0 }, [12] = { 2, 3, 2, 0, 8 },
    [13] = { 5, 5, 5, 1, 16 }, [16] = { 5, 6, 5, 0, 0 }, [17] = { 5, 6, 5, 0, 16 },
};

static uint32_t p2_pack_abgr(const uint32_t c[4]);
static void     p2_unpack_abgr(uint32_t v, uint32_t c[4]);

/* An internal AABBGGRR colour in the framebuffer's format (the dither unit,
   DitherMode: every format of its table, Front/Back and CI values replicated
   across the pixel, Offset formats +64, ordered dither, ForceAlpha). */
static uint32_t
p2_format_color(p2_t *p2, uint32_t v, int x, int y)
{
    const uint32_t        dm  = p2->gp[TAG_DITHER_MODE];
    const uint32_t        fmt = ((dm >> 2) & 15) | ((dm >> 12) & 16);
    const int             rgb = !!(dm & 0x400);
    const p2_color_fmt_t *f   = &p2_color_fmts[fmt];
    uint32_t              c[4];
    uint32_t              packed;
    int                   pos;

    if (!(dm & 1))
        return v;
    if (fmt == 14) {
        /* Colour index, in every byte. */
        v &= 0xff;
        return v * 0x01010101;
    }
    p2_unpack_abgr(v, c);
    if ((dm >> 12) & 3)
        c[3] = (((dm >> 12) & 3) == 1) ? 0 : 0xf8;

    if (!f->r) {
        /* 8888. */
        return rgb ? (c[2] | (c[1] << 8) | (c[0] << 16) | (c[3] << 24)) : p2_pack_abgr(c);
    }

    if (dm & 2) {
        /* 2x2 ordered dither before truncation, a quarter step of each width. */
        static const uint8_t dither[2][2] = { { 0, 2 }, { 3, 1 } };
        const uint32_t       d            = dither[(y + (dm >> 8)) & 1][(x + (dm >> 6)) & 1];
        const int            w[3]         = { f->r, f->g, f->b };

        for (int i = 0; i < 3; i++)
            c[i] = MIN(255, c[i] + ((d << (8 - w[i])) >> 2));
    }

    /* Lowest field first: red in BGR order, blue in RGB order. */
    {
        const uint32_t vals[3]  = { rgb ? c[2] : c[0], c[1], rgb ? c[0] : c[2] };
        const int      width[3] = { rgb ? f->b : f->r, f->g, rgb ? f->r : f->b };

        packed = 0;
        pos    = 0;
        for (int i = 0; i < 3; i++) {
            packed |= (vals[i] >> (8 - width[i])) << pos;
            pos += width[i];
        }
        if (f->a)
            packed |= (c[3] >> (8 - f->a)) << pos;
        pos += f->a;
    }
    if ((fmt == 11) || (fmt == 12))
        packed += 64; /* Offset formats. */

    /* Front and Back formats carry the value in both halves. */
    if (pos <= 8)
        return (packed | (packed << 8)) * 0x00010001;
    if (pos <= 16)
        return packed | (packed << 16);
    return packed;
}

static int
p2_clipped(p2_t *p2, int64_t x, int64_t y, int packed_limits)
{
    const uint32_t sm = p2->gp[TAG_SCISSOR_MODE];

    if (sm & 1) {
        const uint32_t mn = p2->gp[TAG_SCISSOR_MIN];
        const uint32_t mx = p2->gp[TAG_SCISSOR_MAX];

        if ((x < p2_sext(mn, 16)) || (y < p2_sext(mn >> 16, 16)) ||
            (x >= p2_sext(mx, 16)) || (y >= p2_sext(mx >> 16, 16)))
            return 1;
    }
    if (sm & 2) {
        const uint32_t ss = p2->gp[TAG_SCREEN_SIZE];

        if ((x < 0) || (y < 0) || (x >= (int64_t) (ss & 0xffff)) || (y >= (int64_t) (ss >> 16)))
            return 1;
    }
    if (packed_limits && (p2->gp[TAG_FB_READ_MODE] & FBRM_PACKED)) {
        /* Native pixel edges, in either order. */
        const int a = p2_sext(p2->gp[TAG_PACKED_DATA_LIMITS] >> 16, 12);
        const int b = p2_sext(p2->gp[TAG_PACKED_DATA_LIMITS], 12);

        if ((x < MIN(a, b)) || (x >= MAX(a, b)))
            return 1;
    }

    return 0;
}

static uint32_t
p2_block_color(p2_t *p2, int x, int y)
{
    const int      bpp   = p2->raster.bpp;
    const int64_t  sign  = (p2->gp[TAG_FB_WRITE_CONFIG] & FBRM_ORIGIN_BOT) ? -1 : 1;
    const int64_t  pixel = (int64_t) p2->gp[TAG_FB_WINDOW_BASE] + p2->gp[TAG_FB_PIXEL_OFFSET] + x +
                          (int64_t) y * p2_pitch(p2->gp[TAG_FB_WRITE_CONFIG]) * sign;
    const uint32_t lutm  = p2->gp[TAG_TEXEL_LUT_MODE];
    uint64_t       pat   = p2->gp[TAG_FB_BLOCK_COLOR_L] | ((uint64_t) p2->gp[TAG_FB_BLOCK_COLOR_U] << 32);

    if ((lutm & 3) == 3) {
        /* LUT DirectIndex block fills: Y's low 3 bits pick the pattern row,
           8 >> PixelsPerEntry entries long, and two consecutive entries from
           it make the lower and upper halves of the block colour. A 64-bit
           block holds half a row at 16 bpp, so the 3Dlabs drivers fill a
           colour brush in two passes (LUTOffset 0 and 2, the second 4 pixels
           on, through a reused bit mask); with a fixed two-entry row only
           8 bpp brushes came out right. */
        const uint32_t i = ((y & 7) * (8 >> ((lutm >> 10) & 3)) + ((lutm >> 2) & 0xff)) & 0xff;

        const uint32_t j = (i + 1) & 0xff;

        pat = ((i < 16) ? p2->gp[TAG_TEXEL_LUT0 + i] : p2->texel_lut[i]) |
              ((uint64_t) ((j < 16) ? p2->gp[TAG_TEXEL_LUT0 + j] : p2->texel_lut[j]) << 32);
    }
    if (bpp == 3)
        return p2->gp[TAG_FB_BLOCK_COLOR];
    return (uint32_t) (pat >> ((((uint64_t) pixel * bpp) & 7) * 8));
}

/* One fragment through stipple, the write address, logic ops and masks. */
static void
p2_emit_pixel(p2_t *p2, int x, int y, uint32_t value, int raw)
{
    p2_raster_t   *r    = &p2->raster;
    const int      fast = !!(r->command & RENDER_FAST_FILL);
    const uint32_t lop  = p2->gp[TAG_LOGICAL_OP_MODE];
    const uint32_t wc   = p2->gp[TAG_FB_WRITE_CONFIG];
    const int      bpp  = r->bpp;
    int64_t        addr;
    uint32_t       old;

    if (p2_clipped(p2, x, y, !fast))
        return;

    if ((r->command & RENDER_AREA_STIPPLE) && (p2->gp[TAG_AREA_STIPPLE_MODE] & 1)) {
        /* 8x8 pattern. */
        const uint32_t am = p2->gp[TAG_AREA_STIPPLE_MODE];
        uint32_t       ax = (x + (am >> 7)) & 7;
        uint32_t       ay = (y + (am >> 12)) & 7;
        int            bit;

        if (am & (1 << 18))
            ax = 7 - ax;
        if (am & (1 << 19))
            ay = 7 - ay;
        bit = (p2->gp[TAG_AREA_STIPPLE_PAT + ay] >> ax) & 1;
        if (am & (1 << 17))
            bit = !bit;
        if (!bit) {
            if (!(am & (1 << 20)))
                return;
            value = p2->gp[TAG_TEXEL0];
            raw   = 1;
        }
    }

    if (!(p2->gp[TAG_FB_WRITE_MODE] & 1))
        return;

    addr = ((int64_t) p2->gp[TAG_FB_WINDOW_BASE] + p2->gp[TAG_FB_PIXEL_OFFSET] + x +
            (int64_t) y * p2_pitch(wc) * ((wc & FBRM_ORIGIN_BOT) ? -1 : 1)) * bpp;

    if (!fast && (lop & 0x20)) {
        /* UseConstantFBWriteData: packed fragments take their byte lane. */
        value = p2->gp[TAG_FB_WRITE_DATA];
        if (p2->gp[TAG_FB_READ_MODE] & FBRM_PACKED)
            value >>= ((uint32_t) addr & 3) << 3;
    } else if (!raw)
        value = p2_format_color(p2, value, x, y);

    old = p2_fb_read(p2, addr, bpp);
    if (!fast) {
        const uint32_t dst = (p2->gp[TAG_FB_READ_MODE] & FBRM_DST_ENABLE) ? old : 0;
        const uint32_t swm = p2->gp[TAG_FB_SOFT_WRITE_MASK];

        if (lop & 1)
            value = p2_logic_op(lop >> 1, value, dst);
        value = (value & swm) | (dst & ~swm);
    }
    p2_fb_write(p2, addr, bpp, value, p2->gp[TAG_FB_HW_WRITE_MASK]);
}

static int
p2_packed_trap(p2_t *p2, uint32_t command)
{
    return ((command & RENDER_PRIM_MASK) == PRIM_TRAP) && !(command & RENDER_FAST_FILL) &&
           (p2->gp[TAG_FB_READ_MODE] & FBRM_PACKED);
}

/* Reads back to the host (FBReadMode DataType with destination reads). */
static int
p2_upload_cmd(p2_t *p2, uint32_t command)
{
    return !(command & RENDER_FAST_FILL) &&
           ((p2->gp[TAG_FB_READ_MODE] & (FBRM_DATA_TYPE | FBRM_DST_ENABLE)) == (FBRM_DATA_TYPE | FBRM_DST_ENABLE));
}

static void
p2_set_span(p2_t *p2)
{
    p2_raster_t *r = &p2->raster;

    if (r->prim != PRIM_TRAP) {
        r->columns = 1;
        return;
    }
    {
        const int64_t a = p2_fixed_int(r->xdom);
        const int64_t b = p2_fixed_int(r->xsub);
        const int64_t w = (a > b) ? (a - b) : (b - a);

        r->columns = (uint32_t) MIN(w, 65535);
    }
    if (p2_packed_trap(p2, r->command))
        r->columns *= 4 / r->bpp;
}

/* The DDAs' step along the dominant edge to the next scanline. */
static void
p2_step_interpolants(p2_raster_t *r)
{
    if (r->shade) {
        for (int i = 0; i < 3; i++)
            r->color[i] += r->dcolor_dy[i];
    }
    if (r->use3d || r->host3d) {
        r->z += r->dz_dy;
        for (int i = 0; i < 3; i++) {
            r->tex[i] += r->dtex_dy[i];
            r->k[i] += r->dk_dy[i];
        }
    }
}

static void
p2_next_fragment(p2_t *p2)
{
    p2_raster_t *r = &p2->raster;

    if (++r->col < r->columns)
        return;
    r->col = 0;
    if (r->texture_block)
        r->payload_left = 0;
    if (++r->row >= r->rows) {
        r->active = 0;
        return;
    }
    p2_step_interpolants(r);
    if (r->prim != PRIM_RECT) {
        r->xdom += r->dxdom;
        r->xsub += r->dxsub;
        r->y += r->dy;
        p2_set_span(p2);
    }
    /* Host data, and bit masks with BitMaskPacking set, restart each span on a new word. */
    if ((r->command & RENDER_SYNC_HOSTDATA) ||
        ((r->command & RENDER_SYNC_BITMASK) && (p2->gp[TAG_RASTERIZER_MODE] & 0x200)))
        r->payload_left = 0;
}

/* A block fill's mask from texture memory: one texel per texel-size pixels
   (TextureMapFormat TexelSize 8, 16, 24 or 32 bits). The 3Dlabs drivers
   cache glyphs with the smallest size that holds a row; 17-24 pixel wide
   glyphs use 24-bit texels, which were read as bytes (8 columns of each). */
static void
p2_load_texture_mask(p2_t *p2)
{
    static const int texel_bytes[8] = { 1, 2, 4, 1, 3, 4, 4, 4 };
    p2_raster_t     *r      = &p2->raster;
    const int        tbytes = texel_bytes[(p2->gp[TAG_TEXTURE_MAP_FORMAT] >> 19) & 7];
    const int        bits   = tbytes * 8;
    const int64_t    blocks = (r->columns + bits - 1) / bits;
    const int64_t    block  = (int64_t) (r->row - r->mask_skip) * blocks + r->col / bits;
    const int64_t  s      = (int64_t) p2_sext(p2->gp[TAG_S_START], 32) / 0x100000 +
                      block * ((int64_t) p2_sext(p2->gp[TAG_DS_DX], 32) / 0x100000);
    const int64_t  width  = (int64_t) 1 << ((p2->gp[TAG_TEXTURE_READ_MODE] >> 9) & 15);
    const int64_t  texel  = ((s % width) + width) % width;
    uint32_t       mask   = p2_fb_read(p2, ((p2->gp[TAG_TEXTURE_BASE] & 0xffffff) + texel) * tbytes, tbytes);

    if (p2->gp[TAG_TEXTURE_DATA_FORMAT] & 0x200) {
        /* SpanFormat mirrors each byte. */
        mask = ((mask & 0x55555555) << 1) | ((mask >> 1) & 0x55555555);
        mask = ((mask & 0x33333333) << 2) | ((mask >> 2) & 0x33333333);
        mask = ((mask & 0x0f0f0f0f) << 4) | ((mask >> 4) & 0x0f0f0f0f);
    }
    r->payload      = mask;
    r->payload_left = MIN((uint32_t) bits, r->columns - r->col);
}

static int64_t
p2_tex_wrap(int64_t v, int bits, int mode)
{
    const int64_t size = (int64_t) 1 << bits;

    switch (mode & 3) {
        case 1: /* Repeat. */
            return ((v % size) + size) % size;
        case 2: /* Mirror. */
            v = ((v % (2 * size)) + 2 * size) % (2 * size);
            return (v < size) ? v : (2 * size - 1 - v);
        default: /* Clamp. */
            return MAX(0, MIN(size - 1, v));
    }
}

/* ------------------------------------------------------------------------- */
/* YUV unit: video playback                                                  */
/*                                                                           */
/* The chip has no overlay scaler: its video streams unit (control space     */
/* 5000h-5FFFh) is the VMI capture port and the TV encoder port, and neither */
/* reaches the monitor. Drivers show video by texture-mapping YUV surfaces   */
/* onto the screen (DirectDraw FourCC stretch blits: YUY2, Y411), with the   */
/* YUV unit converting to RGB and its chroma test giving the colour key.     */
/* ------------------------------------------------------------------------- */

#define TEXFMT_YUV444 18
#define TEXFMT_YUV422 19

/* A YUV texel as an internal colour: Y in the red byte, U in green, V in
   blue (the BGR column of the TextureDataFormat table). YUV 4:2:2 texels are
   16 bits, luma and one chroma sample each, U in the even texel of a pair
   and V in the odd one; ColorOrder swaps the bytes (YUY2 / UYVY). */
static uint32_t
p2_texel_yuv(p2_t *p2, int fmt, int64_t tex, uint32_t v, int rgb_order)
{
    uint32_t y;
    uint32_t u;
    uint32_t w;

    if (fmt == TEXFMT_YUV444) {
        if (rgb_order)
            v = (v & 0xff00ff00) | ((v >> 16) & 0xff) | ((v & 0xff) << 16);
        return v;
    }

    w = p2_fb_read(p2, (tex ^ 1) * 2, 2);
    if (rgb_order) {
        y = (v >> 8) & 0xff;
        u = v & 0xff;
        w &= 0xff;
    } else {
        y = v & 0xff;
        u = (v >> 8) & 0xff;
        w = (w >> 8) & 0xff;
    }
    if (tex & 1) {
        const uint32_t tmp = u; /* This texel carries V, its partner U. */

        u = w;
        w = tmp;
    }
    return y | (u << 8) | (w << 16) | 0xff000000;
}

static uint8_t
p2_clamp8(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

/* ITU-R BT.601 (CCIR 601) YCbCr to RGB, Y 16-235, in 16.16 fixed point. */
static uint32_t
p2_yuv_to_rgb(uint32_t c)
{
    const int y = ((int) (c & 0xff) - 16) * 76284;
    const int u = (int) ((c >> 8) & 0xff) - 128;
    const int v = (int) ((c >> 16) & 0xff) - 128;
    const int r = (y + 104595 * v + 32768) >> 16;
    const int g = (y - 25690 * u - 53281 * v + 32768) >> 16;
    const int b = (y + 132186 * u + 32768) >> 16;

    return p2_clamp8(r) | (p2_clamp8(g) << 8) | (p2_clamp8(b) << 16) | (c & 0xff000000);
}

/* Each byte of a colour within ChromaLowerBound..ChromaUpperBound. */
static int
p2_chroma_in_bounds(p2_t *p2, uint32_t c)
{
    const uint32_t lo = p2->gp[TAG_CHROMA_LOWER];
    const uint32_t hi = p2->gp[TAG_CHROMA_UPPER];

    for (int i = 0; i < 32; i += 8) {
        const uint32_t b = (c >> i) & 0xff;

        if ((b < ((lo >> i) & 0xff)) || (b > ((hi >> i) & 0xff)))
            return 0;
    }
    return 1;
}

/* YUVMode: bit 0 converts the texel to RGB; bits 2:1 test it against the
   chroma bounds (1 passes texels inside, 2 rejects them -- the source colour
   key); bit 3 tests the converted colour rather than the texel; bit 5 keeps
   the texel out of the fragment's colour, which then comes from the colour
   DDA or the framebuffer source as without texturing (the 3Dlabs driver's
   overlay emulation: it marks the destination colour key's pixels with the
   5551 alpha bit, then copies the converted overlay onto the marked ones).
   Returns 0 when the fragment is rejected. */
static int
p2_yuv_unit(p2_t *p2, uint32_t *color)
{
    const uint32_t mode = p2->gp[TAG_YUV_MODE];
    const uint32_t in   = *color;
    int            pass = 1;

    if (mode & 1)
        *color = p2_yuv_to_rgb(in);
    switch ((mode >> 1) & 3) {
        case 1:
            pass = p2_chroma_in_bounds(p2, (mode & 8) ? *color : in);
            break;
        case 2:
            pass = !p2_chroma_in_bounds(p2, (mode & 8) ? *color : in);
            break;
        default:
            break;
    }
    return pass;
}

static int
p2_texel_test_only(p2_t *p2)
{
    return !!(p2->gp[TAG_YUV_MODE] & 0x20);
}

/* A texel for texture copies: nearest sampling of S/T (integer at bit 20),
   stepped per pixel (d?dx) and per scanline (d?dyDom). Returns an internal
   AABBGGRR colour (*raw clear) or, for indexes without the LUT, the index
   itself (*raw set). */
static uint32_t
p2_texture_color(p2_t *p2, int *raw)
{
    p2_raster_t   *r    = &p2->raster;
    const uint32_t trm  = p2->gp[TAG_TEXTURE_READ_MODE];
    const uint32_t tmf  = p2->gp[TAG_TEXTURE_MAP_FORMAT];
    const uint32_t tdf  = p2->gp[TAG_TEXTURE_DATA_FORMAT];
    const uint32_t lutm = p2->gp[TAG_TEXEL_LUT_MODE];
    const int      fmt  = (tdf & 15) | ((tdf >> 2) & 16);
    const int64_t  ss   = (int64_t) p2_sext(p2->gp[TAG_S_START], 32) + (int64_t) r->col * p2_sext(p2->gp[TAG_DS_DX], 32) +
                       (int64_t) r->row * p2_sext(p2->gp[TAG_DS_DY_DOM], 32);
    const int64_t  tt   = (int64_t) p2_sext(p2->gp[TAG_T_START], 32) + (int64_t) r->col * p2_sext(p2->gp[TAG_DT_DX], 32) +
                       (int64_t) r->row * p2_sext(p2->gp[TAG_DT_DY_DOM], 32);
    const int64_t  s    = p2_tex_wrap(p2_fixed_int(ss / 16), (trm >> 9) & 15, (trm >> 1) & 3);
    const int64_t  t    = p2_tex_wrap(p2_fixed_int(tt / 16), (trm >> 13) & 15, (trm >> 3) & 3);
    const int64_t  tex  = (int64_t) (p2->gp[TAG_TEXTURE_BASE] & 0xffffff) + t * p2_pitch(tmf) + s;
    uint32_t       v;
    uint32_t       rr;
    uint32_t       gg;
    uint32_t       bb;
    uint32_t       aa = 0xff;

    *raw = 0;
    if ((lutm & 3) == 3) {
        /* LUT DirectIndex: an 8x8 pattern by the fragment's position, no
           texture read. The 2D drivers load a colour brush as framebuffer
           pixels, PixelsPerEntry of them in an entry (16 bpp: two), and
           fill packed rectangles with it; each pixel takes its part of the
           entry. */
        const int ppe = (lutm >> 10) & 3;
        const int sub = r->frag_x & ((1 << ppe) - 1);

        v = (uint32_t) (((r->frag_y & 7) * (8 >> ppe)) + ((r->frag_x & 7) >> ppe));
        v = (v + ((lutm >> 2) & 0xff)) & 0xff;
        v = (v < 16) ? p2->gp[TAG_TEXEL_LUT0 + v] : p2->texel_lut[v];
        if (ppe)
            v >>= sub * (32 >> ppe);
        *raw = 1;
        return v;
    }
    switch ((tmf >> 19) & 7) {
        case 1:
            v = p2_fb_read(p2, tex * 2, 2);
            break;
        case 2:
            v = p2_fb_read(p2, tex * 4, 4);
            break;
        case 3: /* 4 bits a texel, the low nibble first. */
            v = (p2_fb_read(p2, tex >> 1, 1) >> ((tex & 1) << 2)) & 15;
            break;
        case 4:
            v = p2_fb_read(p2, tex * 3, 3);
            break;
        default:
            v = p2_fb_read(p2, tex, 1);
            break;
    }

    if ((fmt == TEXFMT_YUV444) || (fmt == TEXFMT_YUV422))
        return p2_texel_yuv(p2, fmt, tex, v, !!(tdf & 0x20));
    if ((fmt == 14) || (fmt == 15)) {
        if (!(lutm & 1)) {
            *raw = 1;
            return v;
        }
        /* CI4 indexes count from TexelLUTIndex (without DirectIndex): the
           3Dlabs Win9x driver loads a 4-bit DIB's 16 colours at 80h and
           sets TexelLUTIndex back to 80h before each CI4 draw, LUTOffset 0;
           its CI8 draws leave TexelLUTIndex wherever the last load left it. */
        if ((fmt == 15) && !(lutm & 2))
            v += p2->gp[TAG_TEXEL_LUT_INDEX];
        v = (v + ((lutm >> 2) & 0xff)) & 0xff;
        return (v < 16) ? p2->gp[TAG_TEXEL_LUT0 + v] : p2->texel_lut[v];
    }

    switch (fmt) {
        case 1: /* 5551 */
            rr = (v & 0x1f) << 3;
            gg = ((v >> 5) & 0x1f) << 3;
            bb = ((v >> 10) & 0x1f) << 3;
            aa = (v & 0x8000) ? 0xff : 0;
            break;
        case 2: /* 4444 */
            rr = (v & 0xf) << 4;
            gg = ((v >> 4) & 0xf) << 4;
            bb = ((v >> 8) & 0xf) << 4;
            aa = ((v >> 12) & 0xf) << 4;
            break;
        case 16: /* 565 */
            rr = (v & 0x1f) << 3;
            gg = ((v >> 5) & 0x3f) << 2;
            bb = ((v >> 11) & 0x1f) << 3;
            break;
        default: /* 8888 */
            return v;
    }
    if (tdf & 0x20) {
        /* RGB order: red in the high bits. */
        const uint32_t tmp = rr;

        rr = bb;
        bb = tmp;
    }
    return rr | (gg << 8) | (bb << 16) | (aa << 24);
}

/* ------------------------------------------------------------------------- */
/* 3D units: texture address/read, texture application, fog, stencil/depth  */
/* (localbuffer) and alpha blending (      */
/* Manual, chapter 5, and its register reference).                         */
/* ------------------------------------------------------------------------- */

static uint32_t
p2_expand(uint32_t v, int bits, int shift)
{
    if (!bits)
        return 0;
    v &= (1u << bits) - 1;
    if (shift)
        return v << (8 - bits);
    return (v * 255 + ((1u << bits) - 1) / 2) / ((1u << bits) - 1);
}

/* A packed pixel to R, G, B, A (0-255). Formats without alpha read 0xFF. */
static void
p2_unpack(uint32_t v, int fmt, int rgb, int shift_color, int shift_alpha, uint32_t c[4])
{
    const p2_color_fmt_t *f = &p2_color_fmts[fmt & 31];
    int                   pos;

    if (!f->r) {
        /* 8888 (and anything unknown). */
        c[rgb ? 2 : 0] = v & 0xff;
        c[1]           = (v >> 8) & 0xff;
        c[rgb ? 0 : 2] = (v >> 16) & 0xff;
        c[3]           = v >> 24;
        return;
    }
    v >>= f->base;
    pos = 0;
    if (rgb) {
        c[2] = p2_expand(v, f->b, shift_color);
        pos += f->b;
        c[1] = p2_expand(v >> pos, f->g, shift_color);
        pos += f->g;
        c[0] = p2_expand(v >> pos, f->r, shift_color);
        pos += f->r;
    } else {
        c[0] = p2_expand(v, f->r, shift_color);
        pos += f->r;
        c[1] = p2_expand(v >> pos, f->g, shift_color);
        pos += f->g;
        c[2] = p2_expand(v >> pos, f->b, shift_color);
        pos += f->b;
    }
    c[3] = f->a ? p2_expand(v >> pos, f->a, shift_alpha) : 0xff;
}

static uint32_t
p2_pack_abgr(const uint32_t c[4])
{
    return c[0] | (c[1] << 8) | (c[2] << 16) | (c[3] << 24);
}

static void
p2_unpack_abgr(uint32_t v, uint32_t c[4])
{
    for (int i = 0; i < 4; i++)
        c[i] = (v >> (i * 8)) & 0xff;
}

static uint32_t
p2_clamp255(int64_t v)
{
    return (uint32_t) MAX(0, MIN(255, v));
}

/* Texture memory: in the framebuffer, or (TextureBaseAddress bit 30) in
   host memory, read across the bus. */
static uint32_t
p2_tex_read(p2_t *p2, int64_t addr, int bytes)
{
    uint32_t v = 0;

    if (p2->gp[TAG_TEXTURE_BASE] & (1 << 30)) {
        for (int i = 0; i < bytes; i++)
            v |= (uint32_t) mem_readb_phys((uint32_t) (p2->agp_tex_base + addr + i)) << (i * 8);
        return v;
    }
    return p2_fb_read(p2, addr, bytes);
}

/* The YUV unit's conversion on unpacked R/G/B/A (Y, U, V in R, G, B). */
static void
p2_yuv_to_rgb_c(uint32_t c[4])
{
    p2_unpack_abgr(p2_yuv_to_rgb(p2_pack_abgr(c)), c);
}

static int
p2_in_bounds(const uint32_t c[4], uint32_t lower, uint32_t upper)
{
    for (int i = 0; i < 4; i++) {
        const uint32_t lo = (lower >> (i * 8)) & 0xff;
        const uint32_t hi = (upper >> (i * 8)) & 0xff;

        if ((c[i] < lo) || (c[i] > hi))
            return 0;
    }
    return 1;
}

/* One texel at integer S, T after the wrap modes; 0 if the alpha map
   rejected it. */
static int
p2_texel(p2_t *p2, int64_t s, int64_t t, uint32_t c[4])
{
    const uint32_t trm  = p2->gp[TAG_TEXTURE_READ_MODE];
    const uint32_t tmf  = p2->gp[TAG_TEXTURE_MAP_FORMAT];
    const uint32_t tdf  = p2->gp[TAG_TEXTURE_DATA_FORMAT];
    const uint32_t lutm = p2->gp[TAG_TEXEL_LUT_MODE];
    const int      fmt  = (tdf & 15) | ((tdf >> 2) & 16);
    const int      rgb  = !!(tdf & 0x20);
    int64_t        tex;
    uint32_t       v;

    s   = p2_tex_wrap(s, (trm >> 9) & 15, (trm >> 1) & 3);
    t   = p2_tex_wrap(t, (trm >> 13) & 15, (trm >> 3) & 3);
    tex = (int64_t) (p2->gp[TAG_TEXTURE_BASE] & 0xffffff) + t * p2_pitch(tmf) * ((tmf & (1 << 16)) ? -1 : 1) + s;

    switch ((tmf >> 19) & 7) {
        case 1:
            v = p2_tex_read(p2, tex * 2, 2);
            break;
        case 2:
            v = p2_tex_read(p2, tex * 4, 4);
            break;
        case 3:
            v = (p2_tex_read(p2, tex >> 1, 1) >> ((tex & 1) << 2)) & 15;
            break;
        case 4:
            v = p2_tex_read(p2, tex * 3, 3);
            break;
        default:
            v = p2_tex_read(p2, tex, 1);
            break;
    }

    if ((fmt == 14) || (fmt == 15)) {
        /* Colour index through the texel LUT (entries are BGR 888, no alpha:
           the texel is opaque). */
        if (lutm & 1) {
            if (lutm & 2) {
                /* DirectIndex: an 8x8 pattern by the fragment's position,
                   PixelsPerEntry pixels to an entry. */
                const int ppe = (lutm >> 10) & 3;

                v = (uint32_t) (((p2->raster.frag_y & 7) * (8 >> ppe)) + ((p2->raster.frag_x & 7) >> ppe));
            }
            else if (fmt == 15) /* CI4 counts from TexelLUTIndex (see p2_texture_color). */
                v += p2->gp[TAG_TEXEL_LUT_INDEX];
            v = (v + ((lutm >> 2) & 0xff)) & 0xff;
            v = (v < 16) ? p2->gp[TAG_TEXEL_LUT0 + v] : p2->texel_lut[v];
        } else
            v = v | (v << 8) | (v << 16);
        p2_unpack(v | 0xff000000, 0, 0, 0, 0, c);
    } else if ((fmt == 18) || (fmt == 19)) {
        /* YUV, left unconverted here (Y, U, V in R, G, B): the YUV unit
           converts after filtering. */
        if (fmt == 19) {
            /* 4:2:2: 16-bit texels of luma and one chroma sample, U in the
               even texel of a pair and V in the odd; ColorOrder swaps bytes. */
            const uint32_t w   = p2_tex_read(p2, (tex ^ 1) * 2, 2);
            const uint32_t own = rgb ? (v & 0xff) : ((v >> 8) & 0xff);
            const uint32_t oth = rgb ? (w & 0xff) : ((w >> 8) & 0xff);

            c[0] = rgb ? ((v >> 8) & 0xff) : (v & 0xff);
            c[1] = (tex & 1) ? oth : own;
            c[2] = (tex & 1) ? own : oth;
            c[3] = 0xff;
        } else
            p2_unpack(v, 0, rgb, 0, 0, c);
    } else
        p2_unpack(v, fmt, rgb, 0, 0, c);

    if (tdf & 0x10)
        c[3] = 0xff; /* No alpha buffer. */

    if (tdf & 0x180) {
        /* Alpha map, a colour key before filtering: Include passes
           texels inside the bounds, Exclude fails them. A failed
           texel's alpha becomes 0 and its colour takes no part in the
           filter; a passed one keeps its alpha. */
        const int in = p2_in_bounds(c, p2->gp[TAG_ALPHA_MAP_LOWER], p2->gp[TAG_ALPHA_MAP_UPPER]);

        if (((tdf >> 7) & 3) == 1 ? !in : in) {
            c[3] = 0;
            return 0;
        }
    }
    return 1;
}

/* The texture colour for the current fragment; 0 if the chroma test drops
   the fragment, 2 if it leaves the fragment untextured. */
static int
p2_texture_3d(p2_t *p2, int64_t ss, int64_t tt, int64_t qq, uint32_t c[4])
{
    const uint32_t trm = p2->gp[TAG_TEXTURE_READ_MODE];
    const uint32_t yuv = p2->gp[TAG_YUV_MODE];
    double         s;
    double         t;

    if (p2->gp[TAG_TEXTURE_ADDR_MODE] & 2) {
        /* Perspective correction: S/Q, T/Q. */
        if (!qq)
            qq = 1;
        s = (double) ss * 1024.0 / (double) qq;
        t = (double) tt * 1024.0 / (double) qq;
    } else {
        s = (double) ss / 1048576.0;
        t = (double) tt / 1048576.0;
    }
    s = MAX(-1048576.0, MIN(1048576.0, s));
    t = MAX(-1048576.0, MIN(1048576.0, t));

    if (trm & (1 << 17)) {
        /* Bilinear: the four texels around the sample, by 8-bit weights. */
        const double  fs = s - 0.5;
        const double  ft = t - 0.5;
        const int64_t s0 = (int64_t) floor(fs);
        const int64_t t0 = (int64_t) floor(ft);
        const int     ws = (int) ((fs - (double) s0) * 256.0);
        const int     wt = (int) ((ft - (double) t0) * 256.0);
        uint32_t      c00[4];
        uint32_t      c10[4];
        uint32_t      c01[4];
        uint32_t      c11[4];

        const int     k00 = p2_texel(p2, s0, t0, c00);
        const int     k10 = p2_texel(p2, s0 + 1, t0, c10);
        const int     k01 = p2_texel(p2, s0, t0 + 1, c01);
        const int     k11 = p2_texel(p2, s0 + 1, t0 + 1, c11);
        const int     w00 = (256 - ws) * (256 - wt);
        const int     w10 = ws * (256 - wt);
        const int     w01 = (256 - ws) * wt;
        const int     w11 = ws * wt;
        /* Colour over the texels the alpha map passed, alpha over all four. */
        const int     wc  = k00 * w00 + k10 * w10 + k01 * w01 + k11 * w11;

        for (int i = 0; i < 3; i++)
            c[i] = wc ? (uint32_t) (((int64_t) c00[i] * k00 * w00 + (int64_t) c10[i] * k10 * w10 +
                                     (int64_t) c01[i] * k01 * w01 + (int64_t) c11[i] * k11 * w11) / wc)
                      : 0;
        c[3] = (uint32_t) ((c00[3] * w00 + c10[3] * w10 + c01[3] * w01 + c11[3] * w11) >> 16);
    } else
        p2_texel(p2, (int64_t) floor(s), (int64_t) floor(t), c);

    {
        /* YUV unit: BT.601 conversion, then the chroma test on the texel
           (TestData: on the converted colour). */
        const int fmt = (p2->gp[TAG_TEXTURE_DATA_FORMAT] & 15) | ((p2->gp[TAG_TEXTURE_DATA_FORMAT] >> 2) & 16);
        uint32_t  pre[4];

        memcpy(pre, c, sizeof(pre));
        if ((yuv & 1) && ((fmt == 18) || (fmt == 19)))
            p2_yuv_to_rgb_c(c);
        if (yuv & 6) {
            const uint32_t *k    = (yuv & 8) ? c : pre;
            const int       in   = p2_in_bounds(k, p2->gp[TAG_CHROMA_LOWER], p2->gp[TAG_CHROMA_UPPER]);
            const int       pass = (((yuv >> 1) & 3) == 1) ? in : !in;

            if (!pass)
                return (yuv & 0x10) ? 2 : 0;
        }
        if (yuv & 0x20)
            return 2; /* TexelDisableUpdate: the texel is only tested. */
    }
    return 1;
}

/* Texture application (TextureColorMode); k[] = Ks, Kd in 0..2 (x256). */
static void
p2_apply_texture(p2_t *p2, uint32_t f[4], const uint32_t t[4], int ks, int kd)
{
    const uint32_t tcm = p2->gp[TAG_TEXTURE_COLOR_MODE];
    const int      mode = (tcm >> 1) & 7;

    if (tcm & 0x10) {
        /* Ramp (QuickDraw 3D): decal, then modulate by Kd, then highlight Ks. */
        if (mode & 1) {
            for (int i = 0; i < 3; i++)
                f[i] = (t[i] * t[3] + f[i] * (255 - t[3])) / 255;
        } else {
            for (int i = 0; i < 3; i++)
                f[i] = t[i];
            f[3] = t[3] * f[3] / 255;
        }
        if (mode & 2) {
            for (int i = 0; i < 4; i++)
                f[i] = p2_clamp255(((int64_t) f[i] * kd) >> 8);
        }
        if (mode & 4) {
            for (int i = 0; i < 4; i++)
                f[i] = p2_clamp255(f[i] + ((ks * 255) >> 8));
        }
        return;
    }

    switch (mode & 3) {
        case 0: /* Modulate. */
            for (int i = 0; i < 4; i++)
                f[i] = (t[i] * f[i] + 127) / 255;
            break;
        case 1: /* Decal. */
            for (int i = 0; i < 3; i++)
                f[i] = (t[i] * t[3] + f[i] * (255 - t[3]) + 127) / 255;
            break;
        default: /* Copy. */
            for (int i = 0; i < 4; i++)
                f[i] = t[i];
            break;
    }
    if (mode & 4) {
        /* Highlight: add the specular term. */
        for (int i = 0; i < 3; i++)
            f[i] = p2_clamp255(f[i] + ((ks * 255) >> 8));
    }
}

static int
p2_compare(int func, uint32_t frag, uint32_t src)
{
    switch (func & 7) {
        case 0:
            return 0;
        case 1:
            return frag < src;
        case 2:
            return frag == src;
        case 3:
            return frag <= src;
        case 4:
            return frag > src;
        case 5:
            return frag != src;
        case 6:
            return frag >= src;
        default:
            return 1;
    }
}

static uint32_t
p2_stencil_op(int op, uint32_t s, uint32_t ref, uint32_t max)
{
    switch (op & 7) {
        case 1:
            return 0;
        case 2:
            return ref;
        case 3:
            return (s < max) ? s + 1 : max;
        case 4:
            return s ? s - 1 : 0;
        case 5:
            return ~s & max;
        default:
            return s;
    }
}

/* Stencil and depth tests against the localbuffer (16-bit pixels: 16 or 15
   bits of depth, the top bit stencil with 15) and its update. Returns 0 if
   the fragment is dropped. */
static int
p2_lb_fragment(p2_t *p2, int x, int y, int64_t z)
{
    const uint32_t dm    = p2->gp[TAG_DEPTH_MODE];
    const uint32_t sm    = p2->gp[TAG_STENCIL_MODE];
    const uint32_t win   = p2->gp[TAG_WINDOW];
    const uint32_t lrm   = p2->gp[TAG_LB_READ_MODE];
    const uint32_t rfmt  = p2->gp[TAG_LB_READ_FORMAT];
    const uint32_t wfmt  = p2->gp[TAG_LB_WRITE_FORMAT];
    const uint32_t sd    = p2->gp[TAG_STENCIL_DATA];
    const int      depth = dm & 1;
    const int      sten  = sm & 1;
    const int      force = !!(win & 8);
    const uint32_t rdmax = ((rfmt & 3) == 3) ? 0x7fff : 0xffff;
    const uint32_t wdmax = ((wfmt & 3) == 3) ? 0x7fff : 0xffff;
    const int      wsten = (((wfmt >> 2) & 3) == 3) && (wdmax == 0x7fff);
    const int64_t  addr  = ((int64_t) (p2->gp[TAG_LB_WINDOW_BASE] & 0xffffff) +
                          (int64_t) y * p2_pitch(lrm) * ((lrm & (1 << 18)) ? -1 : 1) + x) * 2;
    uint32_t       old;
    uint32_t       src_z;
    uint32_t       src_s;
    uint32_t       frag_z;
    uint32_t       new_z;
    uint32_t       new_s;
    int            spass = 1;
    int            zpass = 1;

    if (!depth && !sten && !force)
        return 1;

    old   = p2_fb_read(p2, addr, 2);
    src_z = old & rdmax;
    src_s = (((rfmt >> 2) & 3) == 3) && (rdmax == 0x7fff) ? (old >> 15) & 1 : 0;

    switch ((dm >> 2) & 3) {
        case 1: /* LBData (copies). */
        case 3: /* LBSourceData. */
            frag_z = p2_fb_read(p2, addr + (int64_t) p2_sext(p2->gp[TAG_LB_SOURCE_OFFSET], 24) * 2, 2) & rdmax;
            break;
        case 2: /* The Depth register. */
            frag_z = p2->gp[TAG_DEPTH] & wdmax;
            break;
        default:
            z      = z >> 11;
            frag_z = (uint32_t) MAX(0, MIN((int64_t) wdmax, z));
            break;
    }

    if (sten) {
        const uint32_t mask = (sd >> 8) & 0xff;

        spass = p2_compare(sm >> 10, sd & mask, src_s & mask);
    }
    if (depth && spass)
        zpass = p2_compare(dm >> 4, frag_z, src_z);

    new_z = src_z;
    new_s = src_s;
    if (sten) {
        const int op = !spass ? (sm >> 7) : (!zpass ? (sm >> 4) : (sm >> 1));
        uint32_t  ws;

        /* The stencil source: the update method's result, the Stencil
           register, or the source pixel's stencil (LBData / LBSourceData). */
        switch ((sm >> 13) & 3) {
            case 1:
                ws = p2->gp[TAG_STENCIL] & 1;
                break;
            case 2:
            case 3:
                ws = (p2_fb_read(p2, addr + (int64_t) p2_sext(p2->gp[TAG_LB_SOURCE_OFFSET], 24) * 2, 2) >> 15) & 1;
                break;
            default:
                ws = p2_stencil_op(op, src_s, sd & 1, 1);
                break;
        }

        new_s = (ws & (sd >> 16) & 1) | (src_s & ~(sd >> 16) & 1);
    }
    if (depth && spass && zpass && (dm & 2))
        new_z = frag_z;
    if (force) {
        /* Forced update: from the Depth/Stencil registers (clears), or the
           source pixel's raw word (localbuffer copies, LBSourceOffset). */
        if (win & 0x10) {
            new_z = p2->gp[TAG_DEPTH] & wdmax;
            new_s = p2->gp[TAG_STENCIL] & 1;
        } else {
            const uint32_t src = p2_fb_read(p2, addr + (int64_t) p2_sext(p2->gp[TAG_LB_SOURCE_OFFSET], 24) * 2, 2);

            if (p2->gp[TAG_LB_WRITE_MODE] & 1)
                p2_fb_write(p2, addr, 2, src, 0xffffffff);
            return 1;
        }
    }

    if ((p2->gp[TAG_LB_WRITE_MODE] & 1) && !(win & (1 << 18)) &&
        (force || (new_z != src_z) || (new_s != src_s))) {
        const uint32_t v = (new_z & wdmax) | (wsten ? (new_s << 15) : (old & ~wdmax & 0xffff));

        p2_fb_write(p2, addr, 2, v, 0xffffffff);
    }

    return force || (spass && zpass);
}

/* A blend factor (0-256) for one channel. */
static int
p2_blend_factor(int code, int dst_side, const uint32_t s[4], const uint32_t d[4], int i)
{
    const uint32_t sa = s[3] + (s[3] >> 7);
    const uint32_t da = d[3] + (d[3] >> 7);

    switch (code) {
        case 0:
            return 0;
        case 1:
            return 256;
        case 2: /* DST_COLOR for the source, SRC_COLOR for the destination. */
            return dst_side ? (s[i] + (s[i] >> 7)) : (d[i] + (d[i] >> 7));
        case 3:
            return 256 - (dst_side ? (s[i] + (s[i] >> 7)) : (d[i] + (d[i] >> 7)));
        case 4:
            return sa;
        case 5:
            return 256 - sa;
        case 6:
            return da;
        case 7:
            return 256 - da;
        default: /* SRC_ALPHA_SATURATE. */
            return (i == 3) ? 256 : MIN(sa, 256 - da);
    }
}

static int64_t
p2_span_error(const p2_raster_t *r)
{
    /* From the dominant edge (the Delta adds a half pixel less a bit) to the
       centre of the span's first fragment, in the direction of the span. */
    const int     fwd   = r->xdom <= r->xsub;
    const int64_t first = p2_fixed_int(r->xdom) - (fwd ? 0 : 1);
    const int64_t e     = first * 65536 + 65535 - r->xdom;

    return fwd ? e : -e;
}

static int
p2_stipple_pass(p2_t *p2, int x, int y)
{
    const uint32_t am = p2->gp[TAG_AREA_STIPPLE_MODE];
    uint32_t       ax;
    uint32_t       ay;
    int            bit;

    if (!(p2->raster.command & RENDER_AREA_STIPPLE) || !(am & 1))
        return 1;
    ax = (x + (am >> 7)) & 7;
    ay = (y + (am >> 12)) & 7;
    if (am & (1 << 18))
        ax = 7 - ax;
    if (am & (1 << 19))
        ay = 7 - ay;
    bit = (p2->gp[TAG_AREA_STIPPLE_PAT + ay] >> ax) & 1;
    if (am & (1 << 17))
        bit = !bit;
    return bit;
}

/* One fragment of a 3D primitive through every unit to the framebuffer. */
static void
p2_fragment_3d(p2_t *p2, int x, int y)
{
    p2_raster_t   *r     = &p2->raster;
    const uint32_t cmd   = r->command;
    const int      span  = (r->prim == PRIM_TRAP) || (r->prim == PRIM_RECT);
    const int64_t  col   = span ? (int64_t) r->col : 0;
    const int64_t  err   = ((r->prim == PRIM_TRAP) && (cmd & RENDER_SUBPIXEL)) ? p2_span_error(r) : 0;
    const uint32_t cdm   = p2->gp[TAG_COLOR_DDA_MODE];
    const uint32_t abm   = p2->gp[TAG_ALPHA_BLEND_MODE];
    const uint32_t wc    = p2->gp[TAG_FB_WRITE_CONFIG];
    const uint32_t lop   = p2->gp[TAG_LOGICAL_OP_MODE];
    const int      bpp   = r->bpp;
    uint32_t       f[4];
    uint32_t       t[4];
    int64_t        addr;
    uint32_t       old;
    uint32_t       value;
    int            ks = 0;
    int            kd = 256;

#define P2_AT(v, d) ((v) + col * (d) + ((err * (d)) >> 16))

    if (p2_clipped(p2, x, y, 0) || !p2_stipple_pass(p2, x, y))
        return;
    r->frag_x = x;
    r->frag_y = y;

    /* Colour DDA. */
    if (r->shade) {
        for (int i = 0; i < 3; i++)
            f[i] = p2_clamp255(P2_AT(r->color[i], r->dcolor_dx[i]) / 2048);
        f[3] = r->alpha;
    } else
        p2_unpack_abgr((cdm & 1) ? p2->gp[TAG_CONSTANT_COLOR] : p2->gp[TAG_COLOR], f);

    /* Specular and diffuse terms for the texture unit: DDAs or the start registers. */
    {
        const uint32_t tcm = p2->gp[TAG_TEXTURE_COLOR_MODE];

        ks = (int) (((tcm & 0x40) ? P2_AT(r->k[1], r->dk_dx[1]) : p2_sext(p2->gp[TAG_KS_START] >> 6, 18)) >> 8);
        kd = (int) (((tcm & 0x20) ? P2_AT(r->k[2], r->dk_dx[2]) : p2_sext(p2->gp[TAG_KD_START] >> 6, 18)) >> 8);
        ks = MAX(0, MIN(512, ks));
        kd = MAX(0, MIN(512, kd));
    }

    /* Texture. A texel the host sent (Texel0 with SyncOnHostData) takes the
       texture read unit's place: Windows 2000's perm2 draws the pointer with
       its shadow that way (texture read off, the image as Texel0 words, then
       the texture colour and alpha blend units). */
    if (r->host_texel) {
        p2_unpack_abgr(r->texel, t);
        if ((cmd & RENDER_TEXTURE) && (p2->gp[TAG_TEXTURE_COLOR_MODE] & 1))
            p2_apply_texture(p2, f, t, ks, kd);
    } else if ((cmd & RENDER_TEXTURE) && (p2->gp[TAG_TEXTURE_READ_MODE] & 1)) {
        const int res = p2_texture_3d(p2, P2_AT(r->tex[0], r->dtex_dx[0]), P2_AT(r->tex[1], r->dtex_dx[1]),
                                      P2_AT(r->tex[2], r->dtex_dx[2]), t);

        if ((p2_do_log >= 3) && (r->row < 2) && (r->col < 3))
            pclog("P2: frag3d %i,%i s %llX t %llX q %llX res %i texel %02X%02X%02X%02X f %02X%02X%02X%02X\n", x, y,
                  (unsigned long long) P2_AT(r->tex[0], r->dtex_dx[0]), (unsigned long long) P2_AT(r->tex[1], r->dtex_dx[1]),
                  (unsigned long long) P2_AT(r->tex[2], r->dtex_dx[2]), res, t[3], t[2], t[1], t[0], f[3], f[2], f[1], f[0]);
        if (!res)
            return;
        if ((res == 1) && (p2->gp[TAG_TEXTURE_COLOR_MODE] & 1))
            p2_apply_texture(p2, f, t, ks, kd);
    }

    /* Fog: C = f * C + (1 - f) * FogColor. */
    if ((cmd & RENDER_FOG) && (p2->gp[TAG_FOG_MODE] & 1)) {
        const int64_t fog = P2_AT(r->k[0], r->dk_dx[0]);
        const int     fi  = (int) MAX(0, MIN(65536, fog)) >> 8;
        uint32_t      fc[4];

        if ((p2->gp[TAG_FOG_MODE] & 4) && (fog < 0))
            return;
        p2_unpack_abgr(p2->gp[TAG_FOG_COLOR], fc);
        for (int i = 0; i < 3; i++)
            f[i] = (f[i] * fi + fc[i] * (256 - fi)) >> 8;
    }

    /* Stencil and depth. */
    if (!p2_lb_fragment(p2, x, y, P2_AT(r->z, r->dz_dx)))
        return;

#undef P2_AT

    if (!(p2->gp[TAG_FB_WRITE_MODE] & 1))
        return;

    addr = ((int64_t) p2->gp[TAG_FB_WINDOW_BASE] + p2->gp[TAG_FB_PIXEL_OFFSET] + x +
            (int64_t) y * p2_pitch(wc) * ((wc & FBRM_ORIGIN_BOT) ? -1 : 1)) * bpp;
    old  = p2_fb_read(p2, addr, bpp);

    if ((abm & 1) && (((abm >> 1) & 0x7f) != 16)) {
        /* Alpha blend with the framebuffer pixel in AlphaBlendMode's format. */
        const int fmt  = ((abm >> 8) & 15) | ((abm >> 12) & 16);
        const int sfac = (abm >> 1) & 15;
        const int dfac = (abm >> 5) & 7;
        uint32_t  d[4];
        uint32_t  o[4];

        if (fmt == 14)
            p2_unpack_abgr(old * 0x01010101, d);
        else
            p2_unpack(old, fmt, !!(abm & (1 << 13)), !!(abm & (1 << 17)), !!(abm & (1 << 18)), d);
        if (abm & (1 << 12))
            d[3] = 0xff;
        for (int i = 0; i < 4; i++)
            o[i] = p2_clamp255(((int64_t) f[i] * p2_blend_factor(sfac, 0, f, d, i) +
                                (int64_t) d[i] * p2_blend_factor(dfac, 1, f, d, i)) >> 8);
        memcpy(f, o, sizeof(o));
    }

    value = p2_format_color(p2, p2_pack_abgr(f), x, y);
    {
        const uint32_t dst = (p2->gp[TAG_FB_READ_MODE] & FBRM_DST_ENABLE) ? old : 0;
        const uint32_t swm = p2->gp[TAG_FB_SOFT_WRITE_MASK];

        if (lop & 1)
            value = p2_logic_op(lop >> 1, value, dst);
        value = (value & swm) | (old & ~swm);
    }
    p2_fb_write(p2, addr, bpp, value, p2->gp[TAG_FB_HW_WRITE_MASK]);
}

#ifdef P2_GPU_HAVE_VULKAN
/* ------------------------------------------------------------------------- */
/* GPU lane (device option gpu_raster): 3D primitives on the host GPU        */
/*                                                                           */
/* A 3D trapezoid or rectangle is walked here as p2_raster_run() would walk  */
/* it (the raster state ends where the CPU leaves it), but its spans go into */
/* a batch instead of through p2_fragment_3d(). vid_permedia2_gpu.comp runs  */
/* the fragment path for every pixel of a row, the row's spans in the order  */
/* they came, so the result is the CPU's byte for byte. The batch runs when  */
/* anything else touches VRAM (p2_fb_read/write, the apertures, the VGA      */
/* window, the video streams, the frame's end, reset, close): the CPU never  */
/* sees memory behind the GPU. A primitive the lane cannot take (reasons in  */
/* p2g_why_names[]) runs on the CPU as before. P2_GPU_VERIFY=1 runs every    */
/* batch on the CPU too and compares (the CPU's result is kept).             */
/* ------------------------------------------------------------------------- */

#    define P2G_STATE_WORDS 320
#    define P2G_STATES      512
#    define P2G_PRIMS       16384
#    define P2G_SPANS       131072
#    define P2G_CHUNKS      262144
#    define P2G_TEXRANGES   32

typedef struct {
    int64_t  d[10]; /* X steps: R, G, B, Z, S, T, Q, F, Ks, Kd */
    uint32_t state, cmd, shade, alpha;
} p2g_prim_t;

typedef struct {
    int64_t  v[11]; /* 0, then the row's start values (the span error applied) */
    int32_t  y, x0, xs, ncols;
    uint32_t prim, pad;
} p2g_span_t;

typedef struct {
    int32_t y, x0, x1, pad0, first, count, pad1, pad2;
} p2g_chunk_t;

/* The state record's registers, in the shader's S_* order. */
static const uint16_t p2g_state_tags[54] = {
    TAG_SCISSOR_MODE, TAG_SCISSOR_MIN, TAG_SCISSOR_MAX, TAG_SCREEN_SIZE, TAG_AREA_STIPPLE_MODE,
    TAG_AREA_STIPPLE_PAT, TAG_AREA_STIPPLE_PAT + 1, TAG_AREA_STIPPLE_PAT + 2, TAG_AREA_STIPPLE_PAT + 3,
    TAG_AREA_STIPPLE_PAT + 4, TAG_AREA_STIPPLE_PAT + 5, TAG_AREA_STIPPLE_PAT + 6, TAG_AREA_STIPPLE_PAT + 7,
    TAG_COLOR_DDA_MODE, TAG_CONSTANT_COLOR, TAG_COLOR, TAG_TEXTURE_COLOR_MODE, TAG_KS_START, TAG_KD_START,
    TAG_TEXTURE_READ_MODE, TAG_TEXTURE_ADDR_MODE, TAG_YUV_MODE, TAG_TEXTURE_DATA_FORMAT, TAG_TEXTURE_MAP_FORMAT,
    TAG_TEXEL_LUT_MODE, TAG_TEXEL_LUT_INDEX, TAG_TEXTURE_BASE, TAG_ALPHA_MAP_LOWER, TAG_ALPHA_MAP_UPPER,
    TAG_CHROMA_LOWER, TAG_CHROMA_UPPER, TAG_FOG_MODE, TAG_FOG_COLOR, TAG_DEPTH_MODE, TAG_STENCIL_MODE, TAG_WINDOW,
    TAG_LB_READ_MODE, TAG_LB_READ_FORMAT, TAG_LB_WRITE_FORMAT, TAG_STENCIL_DATA, TAG_LB_WINDOW_BASE, TAG_DEPTH,
    TAG_STENCIL, TAG_LB_WRITE_MODE, TAG_FB_WRITE_MODE, TAG_FB_WINDOW_BASE, TAG_FB_PIXEL_OFFSET, TAG_FB_WRITE_CONFIG,
    TAG_ALPHA_BLEND_MODE, TAG_DITHER_MODE, TAG_FB_READ_MODE, TAG_FB_SOFT_WRITE_MASK, TAG_LOGICAL_OP_MODE,
    TAG_FB_HW_WRITE_MASK
};
#    define P2G_LUT 64

/* Why a primitive went to the CPU. */
enum {
    P2G_WHY_PRIM,    /* not a trapezoid or rectangle */
    P2G_WHY_PACKED,  /* packed framebuffer reads */
    P2G_WHY_HOSTTEX, /* texture in host memory */
    P2G_WHY_LBSRC,   /* depth or stencil from the localbuffer source */
    P2G_WHY_PITCH,   /* no pitch, or an odd pixel size */
    P2G_WHY_XRANGE,  /* pixels left of 0 or past the pitch: rows would alias */
    P2G_WHY_STQ,     /* texture coordinates past 2^52 */
    P2G_WHY_OVERLAP, /* its colour, depth and texture bytes meet */
    P2G_WHY_SIZE,    /* too big for one batch */
    P2G_WHY_SUBMIT,  /* the batch could not be submitted (the whole batch) */
    P2G_WHY_COUNT
};

static const char *const p2g_why_names[P2G_WHY_COUNT] = {
    "not a trapezoid or rectangle", "packed framebuffer", "host-memory texture", "localbuffer source data",
    "no pitch or odd pixel size", "pixels outside the pitch", "texture coordinates too large",
    "colour, depth and texture memory overlap", "too big for a batch", "submit failed"
};

typedef struct p2_gpu_t {
    p2_vk_t vk;
    int         verify;
    int         busy;
    uint32_t   *states;
    int         nstates;
    p2g_prim_t *prims;
    int         nprims;
    p2g_span_t *spans;
    int32_t    *vlo; /* each span's visible x range */
    int32_t    *vhi;
    uint64_t   *order;
    int         nspans;
    int64_t     chunk_est;
    int64_t     key[7];
    int64_t     fb_lo, fb_hi; /* bytes the batch draws into (empty: lo >= hi) */
    int64_t     lb_lo, lb_hi;
    int64_t     tex_lo[P2G_TEXRANGES], tex_hi[P2G_TEXRANGES];
    int         ntex;
    uint32_t    st[P2G_STATE_WORDS];
    uint64_t    batches, prims_gpu, spans_gpu, prims_cpu, why[P2G_WHY_COUNT];
    uint64_t    verify_batches, verify_bad_batches, verify_bad_bytes;
    uint64_t    us_run;
} p2_gpu_t;

static int
p2g_meet(int64_t alo, int64_t ahi, int64_t blo, int64_t bhi)
{
    return (alo < ahi) && (blo < bhi) && (alo < bhi) && (blo < ahi);
}

static void
p2g_grow(int64_t *lo, int64_t *hi, int64_t a, int64_t b)
{
    if (a >= b)
        return;
    if (*lo >= *hi) {
        *lo = a;
        *hi = b;
        return;
    }
    *lo = MIN(*lo, a);
    *hi = MAX(*hi, b);
}

static void
p2g_reset_batch(p2_gpu_t *g)
{
    g->nstates = g->nprims = g->nspans = g->ntex = 0;
    g->chunk_est                                  = 0;
    g->fb_lo = g->fb_hi = g->lb_lo = g->lb_hi = 0;
}

/* The bytes the texture unit may read: the whole map after the wrap modes,
   a texel either side (YUV 4:2:2 pairs). */
static void
p2g_tex_range(p2_t *p2, int64_t *lo, int64_t *hi)
{
    const uint32_t trm   = p2->gp[TAG_TEXTURE_READ_MODE];
    const uint32_t tmf   = p2->gp[TAG_TEXTURE_MAP_FORMAT];
    const uint32_t tdf   = p2->gp[TAG_TEXTURE_DATA_FORMAT];
    const int64_t  w     = (int64_t) 1 << ((trm >> 9) & 15);
    const int64_t  h     = (int64_t) 1 << ((trm >> 13) & 15);
    const int64_t  rows  = (h - 1) * (int64_t) p2_pitch(tmf) * ((tmf & (1 << 16)) ? -1 : 1);
    const int64_t  base  = p2->gp[TAG_TEXTURE_BASE] & 0xffffff;
    const int64_t  tmin  = base + MIN(0, rows) - 1;
    const int64_t  tmax  = base + MAX(0, rows) + w; /* last texel + 1 */
    const int      fmt   = (tdf & 15) | ((tdf >> 2) & 16);
    int64_t        a;
    int64_t        b;

    switch ((tmf >> 19) & 7) {
        case 1:
            a = tmin * 2;
            b = (tmax + 1) * 2;
            break;
        case 2:
            a = tmin * 4;
            b = (tmax + 1) * 4;
            break;
        case 3:
            a = tmin >> 1;
            b = (tmax >> 1) + 1;
            break;
        case 4:
            a = tmin * 3;
            b = (tmax + 1) * 3;
            break;
        default:
            a = tmin;
            b = tmax + 1;
            break;
    }
    if (fmt == 19) {
        a = MIN(a, tmin * 2);
        b = MAX(b, (tmax + 1) * 2);
    }
    *lo = MAX(0, a);
    *hi = MIN((int64_t) p2->vram_size, b);
}

enum {
    P2G_TAKEN,
    P2G_FULL, /* not with this batch: run it, then try again */
    P2G_CPU
};

/* Walk the current primitive into the batch. On anything but P2G_TAKEN the
   raster state and the batch are as they were. */
static int
p2g_capture(p2_t *p2, int *why)
{
    p2_gpu_t          *g     = p2->gpu;
    p2_raster_t       *r     = &p2->raster;
    const p2_raster_t  save  = *r;
    const uint32_t    *gp    = p2->gp;
    const uint32_t     cmd   = r->command;
    const uint32_t     dm    = gp[TAG_DEPTH_MODE];
    const uint32_t     sm    = gp[TAG_STENCIL_MODE];
    const uint32_t     win   = gp[TAG_WINDOW];
    const int          uselb = (dm & 1) || (sm & 1) || (win & 8);
    const int          tex   = (cmd & RENDER_TEXTURE) && (gp[TAG_TEXTURE_READ_MODE] & 1);
    const uint32_t     wc    = gp[TAG_FB_WRITE_CONFIG];
    const uint32_t     lrm   = gp[TAG_LB_READ_MODE];
    const int64_t      fpit  = p2_pitch(wc);
    const int64_t      lpit  = p2_pitch(lrm);
    const int64_t      fsign = (wc & FBRM_ORIGIN_BOT) ? -1 : 1;
    const int64_t      lsign = (lrm & (1 << 18)) ? -1 : 1;
    const int64_t      fbase = (int64_t) gp[TAG_FB_WINDOW_BASE] + gp[TAG_FB_PIXEL_OFFSET];
    const int64_t      lbase = gp[TAG_LB_WINDOW_BASE] & 0xffffff;
    const int          bpp   = r->bpp;
    const int64_t      key[7] = { fbase, fpit, fsign, bpp, lbase, lpit, lsign };
    const int64_t      big    = (int64_t) 1 << 40;
    const int64_t      lim    = uselb ? MIN(fpit, lpit) : fpit;
    const uint32_t     scm    = gp[TAG_SCISSOR_MODE];
    const int          n0s = g->nstates, n0p = g->nprims, n0sp = g->nspans;
    const int64_t      ce0 = g->chunk_est;
    int64_t            cx0 = -big, cx1 = big, cy0 = -big, cy1 = big;
    int64_t            flo = 0, fhi = 0, llo = 0, lhi = 0, tlo = 0, thi = 0;
    int                prim = -1;
    int                state;
    int                ret;
    int                fx = 0, fy = 0, have_frag = 0;

    if ((r->prim != PRIM_TRAP) && (r->prim != PRIM_RECT)) {
        *why = P2G_WHY_PRIM;
        return P2G_CPU;
    }
    if (gp[TAG_FB_READ_MODE] & FBRM_PACKED) {
        *why = P2G_WHY_PACKED;
        return P2G_CPU;
    }
    if (tex && (gp[TAG_TEXTURE_BASE] & (1 << 30))) {
        *why = P2G_WHY_HOSTTEX;
        return P2G_CPU;
    }
    if (((dm & 1) && ((((dm >> 2) & 3) == 1) || (((dm >> 2) & 3) == 3))) || ((sm & 1) && (((sm >> 13) & 3) >= 2)) ||
        ((win & 8) && !(win & 0x10))) {
        *why = P2G_WHY_LBSRC;
        return P2G_CPU;
    }
    if ((bpp < 1) || (bpp > 4) || !fpit || (uselb && !lpit)) {
        *why = P2G_WHY_PITCH;
        return P2G_CPU;
    }
    if (g->nspans && memcmp(g->key, key, sizeof(key)))
        return P2G_FULL;

    /* The scissor and screen: what p2_clipped() lets through. */
    if (scm & 1) {
        cx0 = MAX(cx0, p2_sext(gp[TAG_SCISSOR_MIN], 16));
        cy0 = MAX(cy0, p2_sext(gp[TAG_SCISSOR_MIN] >> 16, 16));
        cx1 = MIN(cx1, p2_sext(gp[TAG_SCISSOR_MAX], 16));
        cy1 = MIN(cy1, p2_sext(gp[TAG_SCISSOR_MAX] >> 16, 16));
    }
    if (scm & 2) {
        cx0 = MAX(cx0, 0);
        cy0 = MAX(cy0, 0);
        cx1 = MIN(cx1, (int64_t) (gp[TAG_SCREEN_SIZE] & 0xffff));
        cy1 = MIN(cy1, (int64_t) (gp[TAG_SCREEN_SIZE] >> 16));
    }

    /* The state, shared with the last primitive's when equal. */
    for (int i = 0; i < 54; i++)
        g->st[i] = gp[p2g_state_tags[i]];
    for (int i = 54; i < P2G_LUT; i++)
        g->st[i] = 0;
    for (int i = 0; i < 256; i++)
        g->st[P2G_LUT + i] = (i < 16) ? gp[TAG_TEXEL_LUT0 + i] : p2->texel_lut[i];
    if (g->nstates && !memcmp(&g->states[(g->nstates - 1) * P2G_STATE_WORDS], g->st, sizeof(g->st)))
        state = g->nstates - 1;
    else {
        if (g->nstates >= P2G_STATES)
            return P2G_FULL;
        memcpy(&g->states[g->nstates * P2G_STATE_WORDS], g->st, sizeof(g->st));
        state = g->nstates++;
    }
    if (tex)
        p2g_tex_range(p2, &tlo, &thi);

    while (r->active) {
        int64_t y;
        int64_t x0;
        int64_t xs;
        int64_t n;
        int64_t last;
        int64_t vlo;
        int64_t vhi;

        if (!r->columns) {
            p2_next_fragment(p2);
            continue;
        }
        n = r->columns;
        if (r->prim == PRIM_RECT) {
            xs = (cmd & RENDER_X_POSITIVE) ? 1 : -1;
            x0 = r->origin_x + ((cmd & RENDER_X_POSITIVE) ? 0 : (n - 1));
            y  = r->origin_y + ((cmd & RENDER_Y_POSITIVE) ? (int64_t) r->row : (int64_t) (r->rows - 1 - r->row));
        } else {
            const int64_t xd = p2_fixed_int(r->xdom);

            y  = p2_fixed_int(r->y);
            xs = (r->xsub >= r->xdom) ? 1 : -1;
            x0 = (xs > 0) ? xd : (xd - 1);
        }
        /* draw_step's int casts */
        x0   = (int) x0;
        y    = (int) y;
        last = x0 + xs * (n - 1);
        fx   = (int) last;
        fy   = (int) y;
        have_frag = 1;
        vlo  = MAX(MIN(x0, last), cx0);
        vhi  = MIN(MAX(x0, last) + 1, cx1);

        if ((y >= cy0) && (y < cy1) && (vlo < vhi)) {
            const int64_t err = ((r->prim == PRIM_TRAP) && (cmd & RENDER_SUBPIXEL)) ? p2_span_error(r) : 0;
            const int64_t  dd[10] = { r->dcolor_dx[0], r->dcolor_dx[1], r->dcolor_dx[2], r->dz_dx, r->dtex_dx[0],
                                      r->dtex_dx[1],   r->dtex_dx[2],   r->dk_dx[0],     r->dk_dx[1], r->dk_dx[2] };
            const int64_t  vv[10] = { r->color[0], r->color[1], r->color[2], r->z,    r->tex[0],
                                      r->tex[1],   r->tex[2],   r->k[0],     r->k[1], r->k[2] };
            p2g_span_t    *sp;

            if ((vlo < 0) || (vhi > lim) || (y < -(1 << 24)) || (y >= (1 << 24))) {
                *why = P2G_WHY_XRANGE;
                ret  = P2G_CPU;
                goto undo;
            }
            if ((g->nspans >= P2G_SPANS) || ((g->chunk_est + (vhi - vlo + 63) / 64 + 1) > P2G_CHUNKS)) {
                ret = P2G_FULL;
                goto undo;
            }
            if (prim < 0) {
                p2g_prim_t *pr;

                if (g->nprims >= P2G_PRIMS) {
                    ret = P2G_FULL;
                    goto undo;
                }
                prim = g->nprims++;
                pr   = &g->prims[prim];
                memcpy(pr->d, dd, sizeof(dd));
                pr->state = state;
                pr->cmd   = cmd;
                pr->shade = (r->shade ? 1 : 0) | ((uint32_t) bpp << 8);
                pr->alpha = r->alpha;
            }
            sp       = &g->spans[g->nspans];
            sp->v[0] = 0;
            for (int i = 0; i < 10; i++)
                sp->v[1 + i] = vv[i] + ((err * dd[i]) >> 16);
            if (tex) {
                for (int i = 4; i < 7; i++) {
                    const int64_t a = sp->v[1 + i];
                    const int64_t b = sp->v[1 + i] + (n - 1) * dd[i];
                    const int64_t l = (int64_t) 1 << 52;

                    if ((a >= l) || (a <= -l) || (b >= l) || (b <= -l)) {
                        *why = P2G_WHY_STQ;
                        ret  = P2G_CPU;
                        goto undo;
                    }
                }
            }
            sp->y     = (int32_t) y;
            sp->x0    = (int32_t) x0;
            sp->xs    = (int32_t) xs;
            sp->ncols = (int32_t) n;
            sp->prim  = prim;
            sp->pad   = 0;
            g->vlo[g->nspans] = (int32_t) vlo;
            g->vhi[g->nspans] = (int32_t) vhi;
            g->nspans++;
            g->chunk_est += (vhi - vlo + 63) / 64 + 1;
            {
                const int64_t row = fbase + y * fpit * fsign;

                p2g_grow(&flo, &fhi, (row + vlo) * bpp, (row + vhi) * bpp);
            }
            if (uselb) {
                const int64_t row = lbase + y * lpit * lsign;

                p2g_grow(&llo, &lhi, (row + vlo) * 2, (row + vhi) * 2);
            }
        }
        r->col = r->columns - 1;
        p2_next_fragment(p2);
    }

    /* Bytes that must not meet: within the primitive (the GPU would race),
       or with the batch (run it first). */
    if (p2g_meet(flo, fhi, llo, lhi) || p2g_meet(tlo, thi, flo, fhi) || p2g_meet(tlo, thi, llo, lhi)) {
        *why = P2G_WHY_OVERLAP;
        ret  = P2G_CPU;
        goto undo;
    }
    if (p2g_meet(g->fb_lo, g->fb_hi, llo, lhi) || p2g_meet(g->lb_lo, g->lb_hi, flo, fhi) ||
        p2g_meet(tlo, thi, g->fb_lo, g->fb_hi) || p2g_meet(tlo, thi, g->lb_lo, g->lb_hi)) {
        ret = P2G_FULL;
        goto undo;
    }
    {
        int have = 0;

        for (int i = 0; i < g->ntex; i++) {
            if (p2g_meet(g->tex_lo[i], g->tex_hi[i], flo, fhi) || p2g_meet(g->tex_lo[i], g->tex_hi[i], llo, lhi)) {
                ret = P2G_FULL;
                goto undo;
            }
            if ((tlo >= g->tex_lo[i]) && (thi <= g->tex_hi[i]))
                have = 1;
        }
        if ((tlo < thi) && !have) {
            if (g->ntex >= P2G_TEXRANGES) {
                ret = P2G_FULL;
                goto undo;
            }
            g->tex_lo[g->ntex]   = tlo;
            g->tex_hi[g->ntex++] = thi;
        }
    }
    p2g_grow(&g->fb_lo, &g->fb_hi, flo, fhi);
    p2g_grow(&g->lb_lo, &g->lb_hi, llo, lhi);
    memcpy(g->key, key, sizeof(key));
    if (have_frag) {
        r->frag_x = fx;
        r->frag_y = fy;
    }
    if (prim >= 0)
        g->prims_gpu++;
    p2->gpu_pending = g->nspans != 0;
    return P2G_TAKEN;

undo:
    *r           = save;
    g->nstates   = n0s;
    g->nprims    = n0p;
    g->nspans    = n0sp;
    g->chunk_est = ce0;
    return ret;
}

/* The batch on the CPU, in the order it came (verify mode, or when the GPU
   failed): every span through p2_fragment_3d(), with the registers and LUT
   its primitive saw. */
static void
p2g_replay(p2_t *p2)
{
    p2_gpu_t         *g    = p2->gpu;
    p2_raster_t      *r    = &p2->raster;
    const p2_raster_t save = *r;
    uint32_t          regs[54];
    uint32_t          lut[16];
    uint32_t         *tl   = malloc(sizeof(p2->texel_lut));
    uint32_t          cur  = 0xffffffff;

    for (int i = 0; i < 54; i++)
        regs[i] = p2->gp[p2g_state_tags[i]];
    for (int i = 0; i < 16; i++)
        lut[i] = p2->gp[TAG_TEXEL_LUT0 + i];
    if (tl)
        memcpy(tl, p2->texel_lut, sizeof(p2->texel_lut));

    for (int s = 0; s < g->nspans; s++) {
        const p2g_span_t *sp = &g->spans[s];
        const p2g_prim_t *pr = &g->prims[sp->prim];

        if (pr->state != cur) {
            const uint32_t *st = &g->states[pr->state * P2G_STATE_WORDS];

            cur = pr->state;
            for (int i = 0; i < 54; i++)
                p2->gp[p2g_state_tags[i]] = st[i];
            for (int i = 0; i < 256; i++) {
                if (i < 16)
                    p2->gp[TAG_TEXEL_LUT0 + i] = st[P2G_LUT + i];
                else
                    p2->texel_lut[i] = st[P2G_LUT + i];
            }
        }
        r->prim    = PRIM_RECT; /* no span error: it is in the start values */
        r->command = pr->cmd;
        r->bpp     = pr->shade >> 8;
        r->shade   = pr->shade & 1;
        r->alpha   = pr->alpha;
        for (int i = 0; i < 3; i++) {
            r->color[i]     = sp->v[1 + i];
            r->dcolor_dx[i] = pr->d[i];
            r->tex[i]       = sp->v[5 + i];
            r->dtex_dx[i]   = pr->d[4 + i];
            r->k[i]         = sp->v[8 + i];
            r->dk_dx[i]     = pr->d[7 + i];
        }
        r->z     = sp->v[4];
        r->dz_dx = pr->d[3];
        for (int col = 0; col < sp->ncols; col++) {
            const int x = sp->x0 + sp->xs * col;

            if ((x < g->vlo[s]) || (x >= g->vhi[s]))
                continue; /* p2_clipped() would drop it first */
            r->col = col;
            p2_fragment_3d(p2, x, sp->y);
        }
    }

    for (int i = 0; i < 54; i++)
        p2->gp[p2g_state_tags[i]] = regs[i];
    for (int i = 0; i < 16; i++)
        p2->gp[TAG_TEXEL_LUT0 + i] = lut[i];
    if (tl) {
        memcpy(p2->texel_lut, tl, sizeof(p2->texel_lut));
        free(tl);
    }
    *r = save;
}

static int
p2g_cmp_u64(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *) a;
    const uint64_t y = *(const uint64_t *) b;

    return (x > y) - (x < y);
}

/* Sorted, merged, word-aligned ranges within VRAM. */
static int
p2g_merge(p2_t *p2, int64_t *lo, int64_t *hi, int n, VkBufferCopy *out)
{
    int m = 0;

    for (int i = 0; i < n; i++) {
        lo[i] = MAX(0, lo[i] & ~(int64_t) 3);
        hi[i] = MIN((int64_t) p2->vram_size, (hi[i] + 3) & ~(int64_t) 3);
    }
    for (int i = 1; i < n; i++) {
        for (int j = i; (j > 0) && (lo[j] < lo[j - 1]); j--) {
            int64_t t = lo[j];

            lo[j]     = lo[j - 1];
            lo[j - 1] = t;
            t         = hi[j];
            hi[j]     = hi[j - 1];
            hi[j - 1] = t;
        }
    }
    for (int i = 0; i < n; i++) {
        if (lo[i] >= hi[i])
            continue;
        if (m && (lo[i] <= (int64_t) (out[m - 1].srcOffset + out[m - 1].size))) {
            const int64_t end = MAX((int64_t) (out[m - 1].srcOffset + out[m - 1].size), hi[i]);

            out[m - 1].size = end - out[m - 1].srcOffset;
            continue;
        }
        out[m].srcOffset = out[m].dstOffset = lo[i];
        out[m].size                         = hi[i] - lo[i];
        m++;
    }
    return m;
}

static void
p2g_changed(p2_t *p2, const VkBufferCopy *c, int n)
{
    for (int i = 0; i < n; i++) {
        for (uint64_t a = c[i].srcOffset & ~(uint64_t) 0xfff; a < c[i].srcOffset + c[i].size; a += 0x1000)
            p2_vram_changed(p2, (uint32_t) a);
    }
}

/* The batch on the GPU, waited for; 0 if it could not be submitted. */
static int
p2g_run(p2_t *p2)
{
    p2_gpu_t        *g    = p2->gpu;
    p2_vk_t     *vk   = &g->vk;
    p2_vk_slot_t *sl  = &vk->slot[0];
    VkCommandBuffer  cb   = sl->cb;
    uint8_t         *stage = (uint8_t *) vk->b[P2_VK_B_VSTAGE].map;
    p2g_span_t      *ospan = (p2g_span_t *) sl->rech[P2_VK_R_SPANS].map;
    p2g_chunk_t     *ochk  = (p2g_chunk_t *) sl->rech[P2_VK_R_ROWS].map;
    int64_t          lo[P2G_TEXRANGES + 2];
    int64_t          hi[P2G_TEXRANGES + 2];
    VkBufferCopy     up[P2G_TEXRANGES + 2];
    VkBufferCopy     down[2];
    int              nup;
    int              ndown;
    uint32_t         nchunks = 0;
    uint32_t         pc[4];
    const uint64_t   t0 = p2_vk_now_us();

    /* Spans by row, in their order within a row; chunks of 64 pixels. */
    for (int i = 0; i < g->nspans; i++)
        g->order[i] = ((uint64_t) ((uint32_t) g->spans[i].y + 0x80000000u) << 32) | (uint32_t) i;
    qsort(g->order, g->nspans, sizeof(uint64_t), p2g_cmp_u64);
    for (int i = 0; i < g->nspans;) {
        const int32_t y     = g->spans[(uint32_t) g->order[i]].y;
        const int     first = i;
        int32_t       xmin  = INT32_MAX;
        int32_t       xmax  = INT32_MIN;

        for (; (i < g->nspans) && (g->spans[(uint32_t) g->order[i]].y == y); i++) {
            const uint32_t s = (uint32_t) g->order[i];

            ospan[i] = g->spans[s];
            xmin     = MIN(xmin, g->vlo[s]);
            xmax     = MAX(xmax, g->vhi[s]);
        }
        for (int32_t x = xmin; x < xmax; x += 64) {
            p2g_chunk_t *c = &ochk[nchunks++];

            c->y     = y;
            c->x0    = x;
            c->x1    = MIN(x + 64, xmax);
            c->first = first;
            c->count = i - first;
            c->pad0 = c->pad1 = c->pad2 = 0;
        }
    }
    memcpy(sl->rech[P2_VK_R_STATES].map, g->states, (size_t) g->nstates * P2G_STATE_WORDS * 4);
    memcpy(sl->rech[P2_VK_R_TRIS].map, g->prims, (size_t) g->nprims * sizeof(p2g_prim_t));

    /* VRAM in: what it draws into and reads; out: what it draws into. */
    lo[0] = g->fb_lo;
    hi[0] = g->fb_hi;
    lo[1] = g->lb_lo;
    hi[1] = g->lb_hi;
    for (int i = 0; i < g->ntex; i++) {
        lo[2 + i] = g->tex_lo[i];
        hi[2 + i] = g->tex_hi[i];
    }
    nup = p2g_merge(p2, lo, hi, 2 + g->ntex, up);
    for (int i = 0; i < nup; i++)
        memcpy(stage + up[i].srcOffset, p2->svga.vram + up[i].srcOffset, up[i].size);
    lo[0] = g->fb_lo;
    hi[0] = g->fb_hi;
    lo[1] = g->lb_lo;
    hi[1] = g->lb_hi;
    ndown = p2g_merge(p2, lo, hi, 2, down);
    if (!nchunks || !ndown)
        return 1; /* nothing it could draw */

    {
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        const VkBufferCopy       rc[4] = {
            { 0, 0, (VkDeviceSize) g->nstates * P2G_STATE_WORDS * 4 },
            { 0, 0, (VkDeviceSize) g->nprims * sizeof(p2g_prim_t) },
            { 0, 0, (VkDeviceSize) g->nspans * sizeof(p2g_span_t) },
            { 0, 0, (VkDeviceSize) nchunks * sizeof(p2g_chunk_t) }
        };
        const uint32_t gx = MIN(nchunks, 65535);

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk->vkResetCommandBuffer(cb, 0);
        vk->vkBeginCommandBuffer(cb, &bi);
        if (nup)
            vk->vkCmdCopyBuffer(cb, vk->b[P2_VK_B_VSTAGE].buf, vk->b[P2_VK_B_VRAM].buf, nup, up);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                vk->vkCmdCopyBuffer(cb, sl->rech[i].buf, sl->rec[i].buf, 1, &rc[i]);
        p2_vk_barrier(vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        vk->vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pl, 0, 1, &sl->dset, 0, NULL);
        vk->vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipe);
        pc[0] = nchunks;
        pc[1] = p2->vram_size;
        pc[2] = gx;
        pc[3] = 0;
        vk->vkCmdPushConstants(cb, vk->pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        vk->vkCmdDispatch(cb, gx, (nchunks + gx - 1) / gx, 1);
        p2_vk_barrier(vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        vk->vkCmdCopyBuffer(cb, vk->b[P2_VK_B_VRAM].buf, vk->b[P2_VK_B_VSTAGE].buf, ndown, down);
        p2_vk_barrier(vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        vk->vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        vk->vkResetFences(vk->dev, 1, &sl->fence);
        if (vk->vkQueueSubmit(vk->queue, 1, &si, sl->fence) != VK_SUCCESS) {
            p2_vk_fallback(vk, P2_VK_FB_SUBMIT);
            return 0;
        }
        vk->vkWaitForFences(vk->dev, 1, &sl->fence, VK_TRUE, UINT64_MAX);
    }

    if (g->verify) {
        /* VRAM still holds what the batch started from: draw it on the CPU
           there and compare with the GPU's bytes. */
        uint64_t bad = 0;
        uint8_t  pre[32];

        for (int i = 0; i < 32; i++)
            pre[i] = ndown ? p2->svga.vram[(down[0].srcOffset + i) % p2->vram_size] : 0;
        p2g_replay(p2);
        for (int i = 0; i < ndown; i++) {
            for (uint64_t a = down[i].srcOffset; a < down[i].srcOffset + down[i].size; a++) {
                if (stage[a] != p2->svga.vram[a]) {
                    if (bad < 8)
                        pclog("Permedia 2 GPU verify: batch %llu byte %06llX GPU %02X CPU %02X\n",
                              (unsigned long long) g->batches, (unsigned long long) a, stage[a], p2->svga.vram[a]);
                    bad++;
                }
            }
        }
        g->verify_batches++;
        if (bad) {
            g->verify_bad_batches++;
            g->verify_bad_bytes += bad;
            pclog("Permedia 2 GPU verify: batch %llu: %llu bytes differ (%d primitives, %d spans)\n",
                  (unsigned long long) g->batches, (unsigned long long) bad, g->nprims, g->nspans);
            if ((g->verify_bad_batches <= 2) && getenv("P2_GPU_VERIFY_DUMP")) {
                for (int p = 0; p < MIN(g->nprims, 4); p++) {
                    const p2g_prim_t *pr = &g->prims[p];
                    const uint32_t   *st = &g->states[pr->state * P2G_STATE_WORDS];
                    char              buf[54 * 9 + 1];

                    for (int i = 0; i < 54; i++)
                        sprintf(buf + i * 9, " %08X", st[i]);
                    pclog("Permedia 2 GPU verify: prim %d cmd %08X shade %08X alpha %08X state%s\n", p, pr->cmd, pr->shade,
                          pr->alpha, buf);
                    pclog("Permedia 2 GPU verify: prim %d d %llX %llX %llX %llX %llX %llX %llX %llX %llX %llX\n", p,
                          (long long) pr->d[0], (long long) pr->d[1], (long long) pr->d[2], (long long) pr->d[3],
                          (long long) pr->d[4], (long long) pr->d[5], (long long) pr->d[6], (long long) pr->d[7],
                          (long long) pr->d[8], (long long) pr->d[9]);
                }
                {
                    const p2g_prim_t *pr  = &g->prims[0];
                    const uint32_t   *st  = &g->states[pr->state * P2G_STATE_WORDS];
                    const uint32_t    tb  = (st[26] & 0xffffff) << ((st[23] >> 19) & 3);
                    char              b1[33 * 3 + 1];
                    char              b2[33 * 3 + 1];
                    char              b3[33 * 3 + 1];

                    for (int i = 0; i < 32; i++) {
                        sprintf(b1 + i * 3, " %02X", stage[(down[0].srcOffset + i) % p2->vram_size]);
                        sprintf(b2 + i * 3, " %02X", p2->svga.vram[(down[0].srcOffset + i) % p2->vram_size]);
                        sprintf(b3 + i * 3, " %02X", p2->svga.vram[(tb + i) % p2->vram_size]);
                    }
                    pclog("Permedia 2 GPU verify: at %06llX GPU%s\n", (unsigned long long) down[0].srcOffset, b1);
                    pclog("Permedia 2 GPU verify: at %06llX CPU%s\n", (unsigned long long) down[0].srcOffset, b2);
                    pclog("Permedia 2 GPU verify: tex %06X%s\n", tb, b3);
                    for (int i = 0; i < 32; i++)
                        sprintf(b3 + i * 3, " %02X", pre[i]);
                    pclog("Permedia 2 GPU verify: before%s\n", b3);
                }
                for (int s = 0; s < MIN(g->nspans, 4); s++) {
                    const p2g_span_t *sp = &g->spans[s];

                    pclog("Permedia 2 GPU verify: span %d y %d x0 %d xs %d n %d prim %u v %llX %llX %llX %llX %llX %llX %llX "
                          "%llX %llX %llX\n",
                          s, sp->y, sp->x0, sp->xs, sp->ncols, sp->prim, (long long) sp->v[1], (long long) sp->v[2],
                          (long long) sp->v[3], (long long) sp->v[4], (long long) sp->v[5], (long long) sp->v[6],
                          (long long) sp->v[7], (long long) sp->v[8], (long long) sp->v[9], (long long) sp->v[10]);
                }
            }
        }
    } else {
        for (int i = 0; i < ndown; i++)
            memcpy(p2->svga.vram + down[i].srcOffset, stage + down[i].srcOffset, down[i].size);
    }
    p2g_changed(p2, down, ndown);
    g->batches++;
    g->spans_gpu += g->nspans;
    g->us_run += p2_vk_now_us() - t0;
    return 1;
}

static void
p2_gpu_flush(p2_t *p2)
{
    p2_gpu_t *g = p2->gpu;

    p2->gpu_pending = 0;
    if (!g || g->busy || !g->nspans)
        return;
    g->busy = 1;
    if (!p2g_run(p2)) {
        g->why[P2G_WHY_SUBMIT]++;
        p2g_replay(p2);
    }
    p2g_reset_batch(g);
    g->busy = 0;
}

static void
p2g_cpu(p2_gpu_t *g, int why)
{
    g->prims_cpu++;
    if (!g->why[why]++)
        pclog("Permedia 2 GPU: a primitive on the CPU: %s\n", p2g_why_names[why]);
}

/* A 3D primitive about to run: into the batch if the lane takes it. */
static int
p2_gpu_take(p2_t *p2)
{
    p2_gpu_t *g = p2->gpu;
    int       why = P2G_WHY_SIZE;
    int       res;

    if (g->busy)
        return 0;
    res = p2g_capture(p2, &why);
    if (res == P2G_FULL) {
        p2_gpu_flush(p2);
        res = p2g_capture(p2, &why);
        if (res == P2G_FULL) {
            why = P2G_WHY_SIZE;
            res = P2G_CPU;
        }
    }
    if (res == P2G_CPU) {
        p2g_cpu(g, why);
        return 0;
    }
    return 1;
}

static p2_gpu_t *
p2_gpu_init(p2_t *p2)
{
    p2_gpu_t              *g = (p2_gpu_t *) calloc(1, sizeof(p2_gpu_t));
    const p2_vk_desc_t d = {
        .tag          = "Permedia 2 GPU",
        .app_name     = "Beige Permedia 2",
        .vram_size    = p2->vram_size,
        .tex_arena    = 4096,
        .rec_size     = { (VkDeviceSize) P2G_STATES * P2G_STATE_WORDS * 4, sizeof(p2g_prim_t) * P2G_PRIMS,
                          sizeof(p2g_span_t) * P2G_SPANS, sizeof(p2g_chunk_t) * P2G_CHUNKS },
        .spv          = (const uint32_t *) permedia2_gpu_spv,
        .spv_size     = sizeof(permedia2_gpu_spv),
        .queries      = 0,
        .slots        = 1,
        .push_size    = 16,
        .vram         = NULL,
        .shader_int64 = 1
    };

    if (!g)
        return NULL;
    g->states = malloc((size_t) P2G_STATES * P2G_STATE_WORDS * 4);
    g->prims  = malloc(sizeof(p2g_prim_t) * P2G_PRIMS);
    g->spans  = malloc(sizeof(p2g_span_t) * P2G_SPANS);
    g->vlo    = malloc(sizeof(int32_t) * P2G_SPANS);
    g->vhi    = malloc(sizeof(int32_t) * P2G_SPANS);
    g->order  = malloc(sizeof(uint64_t) * P2G_SPANS);
    if (!g->states || !g->prims || !g->spans || !g->vlo || !g->vhi || !g->order || !p2_vk_open(&g->vk, &d)) {
        pclog("Permedia 2 GPU: not available, 3D stays on the CPU\n");
        free(g->states);
        free(g->prims);
        free(g->spans);
        free(g->vlo);
        free(g->vhi);
        free(g->order);
        free(g);
        return NULL;
    }
    g->verify = getenv("P2_GPU_VERIFY") && (*getenv("P2_GPU_VERIFY") == '1');
    pclog("Permedia 2 GPU: 3D on the host GPU%s\n", g->verify ? ", every batch checked against the CPU (P2_GPU_VERIFY)" : "");
    return g;
}

static void
p2_gpu_close(p2_t *p2)
{
    p2_gpu_t *g = p2->gpu;

    if (!g)
        return;
    p2_gpu_flush(p2);
    p2_vk_log("Permedia 2 GPU: %llu batches, %llu primitives (%llu spans) on the GPU in %llu us, %llu primitives on the CPU\n",
               (unsigned long long) g->batches, (unsigned long long) g->prims_gpu, (unsigned long long) g->spans_gpu,
               (unsigned long long) g->us_run, (unsigned long long) g->prims_cpu);
    for (int i = 0; i < P2G_WHY_COUNT; i++) {
        if (g->why[i])
            p2_vk_log("Permedia 2 GPU:   on the CPU, %s: %llu\n", p2g_why_names[i], (unsigned long long) g->why[i]);
    }
    if (g->verify)
        p2_vk_log("Permedia 2 GPU verify: %llu batches checked, %llu differed (%llu bytes)\n",
                   (unsigned long long) g->verify_batches, (unsigned long long) g->verify_bad_batches,
                   (unsigned long long) g->verify_bad_bytes);
    p2_vk_fallbacks(&g->vk, 1);
    p2_vk_close(&g->vk);
    free(g->states);
    free(g->prims);
    free(g->spans);
    free(g->vlo);
    free(g->vhi);
    free(g->order);
    free(g);
    p2->gpu         = NULL;
    p2->gpu_pending = 0;
}

/* The VGA window's handlers, behind the batch. svga_t is p2_t's first
   member, so the mapping's svga pointer is the card's. */
static uint8_t
p2_gpu_svga_readb(uint32_t addr, void *priv)
{
    P2_GPU_SYNC((p2_t *) priv);
    return ((p2_t *) priv)->core ? vgacore_read(addr, priv) : svga_read(addr, priv);
}

static uint16_t
p2_gpu_svga_readw(uint32_t addr, void *priv)
{
    P2_GPU_SYNC((p2_t *) priv);
    return ((p2_t *) priv)->core ? vgacore_readw(addr, priv) : svga_readw(addr, priv);
}

static uint32_t
p2_gpu_svga_readl(uint32_t addr, void *priv)
{
    P2_GPU_SYNC((p2_t *) priv);
    return ((p2_t *) priv)->core ? vgacore_readl(addr, priv) : svga_readl(addr, priv);
}

static void
p2_gpu_svga_writeb(uint32_t addr, uint8_t val, void *priv)
{
    P2_GPU_SYNC((p2_t *) priv);
    if (((p2_t *) priv)->core)
        vgacore_write(addr, val, priv);
    else
        svga_write(addr, val, priv);
}

static void
p2_gpu_svga_writew(uint32_t addr, uint16_t val, void *priv)
{
    P2_GPU_SYNC((p2_t *) priv);
    if (((p2_t *) priv)->core)
        vgacore_writew(addr, val, priv);
    else
        svga_writew(addr, val, priv);
}

static void
p2_gpu_svga_writel(uint32_t addr, uint32_t val, void *priv)
{
    P2_GPU_SYNC((p2_t *) priv);
    if (((p2_t *) priv)->core)
        vgacore_writel(addr, val, priv);
    else
        svga_writel(addr, val, priv);
}
#endif

/* Whether a primitive needs the 3D fragment path rather than the 2D one. */
static int
p2_need_3d(p2_t *p2, uint32_t cmd)
{
    const uint32_t abm = p2->gp[TAG_ALPHA_BLEND_MODE];

    if (cmd & (RENDER_FAST_FILL | RENDER_SYNC_BITMASK | RENDER_SYNC_HOSTDATA))
        return 0;
    if (p2_upload_cmd(p2, cmd) || p2_lb_upload_cmd(p2, cmd))
        return 0;
    if (p2->gp[TAG_YUV_MODE] & 0x20)
        return 0; /* Texel-test-only copies (overlay emulation) read the framebuffer source. */
    if ((p2->gp[TAG_DEPTH_MODE] & 1) || (p2->gp[TAG_STENCIL_MODE] & 1) ||
        ((p2->gp[TAG_LB_WRITE_MODE] & 1) && (p2->gp[TAG_WINDOW] & 8)))
        return 1;
    if ((abm & 1) && (((abm >> 1) & 0x7f) != 16))
        return 1;
    if ((cmd & RENDER_FOG) && (p2->gp[TAG_FOG_MODE] & 1))
        return 1;
    if (cmd & RENDER_TEXTURE) {
        const uint32_t tcm = p2->gp[TAG_TEXTURE_COLOR_MODE];

        /* YUV conversion and the chroma test alone stay on the 2D path (the
           drivers' video blits and overlay colour keys). */
        if ((p2->gp[TAG_TEXTURE_ADDR_MODE] & 2) || (p2->gp[TAG_TEXTURE_READ_MODE] & (1 << 17)) ||
            (p2->gp[TAG_TEXTURE_DATA_FORMAT] & 0x180))
            return 1;
        if ((tcm & 1) && ((tcm & 0x1e) != 6))
            return 1;
    }
    return 0;
}

/* A fragment's localbuffer word (16-bit pixels from LBWindowBase). */
static int64_t
p2_lb_addr(p2_t *p2, int x, int y)
{
    const uint32_t lrm = p2->gp[TAG_LB_READ_MODE];

    return ((int64_t) (p2->gp[TAG_LB_WINDOW_BASE] & 0xffffff) +
            (int64_t) y * p2_pitch(lrm) * ((lrm & (1 << 18)) ? -1 : 1) + x) * 2;
}

/* Localbuffer uploads: LBReadMode DataType stencil (1) or depth (2) with
   destination reads. */
static int
p2_lb_upload_cmd(p2_t *p2, uint32_t command)
{
    const uint32_t lrm = p2->gp[TAG_LB_READ_MODE];

    return !(command & RENDER_FAST_FILL) && (lrm & (1 << 10)) && ((((lrm >> 16) & 3) == 1) || (((lrm >> 16) & 3) == 2));
}

/* One step of the primitive; 0 when it waits for host data. */
static int
p2_draw_step(p2_t *p2)
{
    p2_raster_t   *r    = &p2->raster;
    const uint32_t cmd  = r->command;
    const int      mask = !!(cmd & RENDER_SYNC_BITMASK);
    const int      host = !!(cmd & RENDER_SYNC_HOSTDATA);
    const int      bpp  = r->bpp;
    const uint32_t rm   = p2->gp[TAG_FB_READ_MODE];
    uint32_t       color;
    int            raw;
    int            draw = 1;
    int            x;
    int            y;

    if (!r->columns) {
        p2_next_fragment(p2);
        return 1;
    }
    if (r->texture_block && !r->col && (r->prim == PRIM_RECT) && (p2->gp[TAG_SCISSOR_MODE] & 1)) {
        /* Rows above or below the user scissor are not rasterized and take
           no texels from the mask stream: the 3Dlabs Win9x driver draws a
           cached glyph whole and leaves the cut to the scissor, so a glyph
           cut at the top showed its first rows in place of the visible ones
           (CARDTEST GDICHK TEXT's clipped run, CLIP's text). */
        const int ry = r->origin_y + ((cmd & RENDER_Y_POSITIVE) ? (int) r->row : (int) (r->rows - 1 - r->row));

        if ((ry < p2_sext(p2->gp[TAG_SCISSOR_MIN] >> 16, 16)) || (ry >= p2_sext(p2->gp[TAG_SCISSOR_MAX] >> 16, 16))) {
            r->mask_skip++;
            r->col = r->columns - 1;
            p2_next_fragment(p2);
            return 1;
        }
    }
    if (r->texture_block && !r->payload_left)
        p2_load_texture_mask(p2);
    if (mask && !host && (cmd & RENDER_REUSE_BITMASK) && !r->payload_left) {
        /* ReuseBitMask: an expired mask starts over instead of waiting. */
        r->payload      = p2->gp[TAG_BIT_MASK_PATTERN];
        r->payload_left = 32;
    }
    if ((mask || host) && !r->payload_left)
        return 0;

    if (r->prim == PRIM_RECT) {
        x = r->origin_x + ((cmd & RENDER_X_POSITIVE) ? (int) r->col : (int) (r->columns - 1 - r->col));
        y = r->origin_y + ((cmd & RENDER_Y_POSITIVE) ? (int) r->row : (int) (r->rows - 1 - r->row));
    } else {
        /* Lines too take the integer part of the DDA (as in ES40). NT4's
           ELSA driver starts them at X + 1/2 - 1/65536 and so draws GDI's
           GIQ lines exactly; the Win9x drivers (3Dlabs and ELSA, one code
           base) start at X + 1 - 1/65536, which puts every minor-axis
           pixel with a fraction below one half a step too far -- on the
           real chip as well, as no one rule can serve both (CARDTEST
           GDICHK LINES on Win98). */
        y = (int) p2_fixed_int(r->y);
        x = (int) p2_fixed_int(r->xdom);
        if (p2_packed_trap(p2, cmd))
            x *= 4 / bpp;
        if (r->prim == PRIM_TRAP)
            x += (r->xsub >= r->xdom) ? (int) r->col : -(int) r->col - 1;
    }
    r->frag_x = x;
    r->frag_y = y;
    if ((p2_do_log >= 4) && (r->prim != PRIM_RECT))
        pclog("P2: frag %i,%i row %u col %u\n", x, y, r->row, r->col);

    if (p2_lb_upload_cmd(p2, cmd)) {
        /* Localbuffer reads to the output FIFO (LBReadMode DataType: depth or
           stencil; FilterMode bits 4/5, 6/7 pass tag and data). */
        if (p2->out_count >= P2_OUT_STALL) {
            r->out_wait = 1;
            return 0;
        }
        if (!p2_clipped(p2, x, y, 0)) {
            const uint32_t v       = p2_fb_read(p2, p2_lb_addr(p2, x, y), 2);
            const int      stencil = (((p2->gp[TAG_LB_READ_MODE] >> 16) & 3) == 1);
            const int      filter  = (p2->gp[TAG_FILTER_MODE] >> (stencil ? 6 : 4)) & 3;
            const uint32_t dmask   = ((p2->gp[TAG_LB_READ_FORMAT] & 3) == 3) ? 0x7fff : 0xffff;

            if (filter & 1)
                p2_out_fifo_push(p2, stencil ? TAG_LB_STENCIL : TAG_LB_DEPTH);
            if (filter & 2)
                p2_out_fifo_push(p2, stencil ? ((v >> 15) & 1) : (v & dmask));
        }
        p2_next_fragment(p2);
        return 1;
    }

    if (p2_upload_cmd(p2, cmd)) {
        /* Framebuffer reads to the output FIFO (FilterMode bits 8/9); the
           rasterizer stalls while the host has not taken the words. */
        if (p2->out_count >= P2_OUT_STALL) {
            r->out_wait = 1;
            return 0;
        }
        const int     packed = !!(rm & FBRM_PACKED);
        const int64_t px     = (int64_t) x * (packed ? 4 / bpp : 1);
        const int     filter = (p2->gp[TAG_FILTER_MODE] >> 8) & 3;

        if (!p2_clipped(p2, px, y, 0)) {
            const int64_t pixel = (int64_t) p2->gp[TAG_FB_WINDOW_BASE] + px + p2->gp[TAG_FB_PIXEL_OFFSET] +
                                  (int64_t) y * p2_pitch(rm) * ((rm & FBRM_ORIGIN_BOT) ? -1 : 1);
            const uint32_t v = p2_fb_read(p2, pixel * bpp, packed ? 4 : bpp);

            if (filter & 1)
                p2_out_fifo_push(p2, TAG_FB_COLOR);
            if (filter & 2)
                p2_out_fifo_push(p2, v);
        }
        p2_next_fragment(p2);
        return 1;
    }

    if (r->use3d) {
        p2_fragment_3d(p2, x, y);
        p2_next_fragment(p2);
        return 1;
    }

    if (r->host3d && (r->payload_tag == TAG_TEXEL0)) {
        r->host_texel = 1;
        r->texel      = r->payload;
        r->payload_left--;
        p2_fragment_3d(p2, x, y);
        r->host_texel = 0;
        p2_next_fragment(p2);
        return 1;
    }

    if ((cmd & RENDER_TEXTURE) && !(cmd & RENDER_FAST_FILL) && p2_clipped(p2, x, y, 0)) {
        p2_next_fragment(p2);
        return 1;
    }

    if (r->shade) {
        /* Colour registers hold signed 9.11 values; X steps run along the span. */
        color = r->alpha << 24;
        for (int i = 0; i < 3; i++) {
            int64_t c = r->color[i] + ((r->prim == PRIM_TRAP) ? (int64_t) r->col * r->dcolor_dx[i] : 0);

            c = MAX(0, MIN(255, c / 2048));
            color |= (uint32_t) c << (i * 8);
        }
        raw = 0;
    } else if (p2->gp[TAG_COLOR_DDA_MODE] & 1) {
        color = p2->gp[TAG_CONSTANT_COLOR];
        raw   = 0;
    } else {
        color = p2->gp[TAG_COLOR];
        raw   = 1;
    }
    if (cmd & RENDER_FAST_FILL) {
        color = p2_block_color(p2, x, y);
        raw   = 1;
    }

    if (r->texture_block) {
        draw = r->payload & 1;
        r->payload >>= 1;
        r->payload_left--;
    } else if ((cmd & RENDER_TEXTURE) && !(cmd & RENDER_FAST_FILL) && !p2_texel_test_only(p2) &&
               !(host && (r->payload_tag == TAG_TEXEL0))) {
        color = p2_texture_color(p2, &raw);
        if (!raw)
            draw = p2_yuv_unit(p2, &color);
    } else if (mask) {
        const uint32_t rmode  = p2->gp[TAG_RASTERIZER_MODE];
        const int      mirror = rmode & 1;
        int            bit    = mirror ? !!(r->payload & 0x80000000) : (r->payload & 1);

        if (rmode & 2)
            bit = !bit;
        if (mirror)
            r->payload <<= 1;
        else
            r->payload >>= 1;
        r->payload_left--;
        if (!bit) {
            if (rmode & 0x40) {
                color = p2->gp[TAG_TEXEL0]; /* ForceBackgroundColor. */
                raw   = 1;
            } else
                draw = 0;
        }
    } else if (host && ((r->payload_tag == TAG_DEPTH) || (r->payload_tag == TAG_STENCIL))) {
        /* Depth / Stencil from the host (the registers hold the value):
           through the stencil/depth unit to the localbuffer only. */
        if (!p2_clipped(p2, x, y, 0))
            p2_lb_fragment(p2, x, y, (int64_t) (p2->gp[TAG_DEPTH] & 0xffff) << 11);
        r->payload_left--;
        draw = 0;
    } else if (host && (r->payload_tag == TAG_TEXEL0)) {
        /* Texel0 from the host (procedural texture): the texel colour. */
        color = r->payload;
        raw   = 0;
        r->payload_left--;
    } else if (host && (r->payload_tag == TAG_LB_DATA)) {
        /* Localbuffer download: the raw depth/stencil word, no framebuffer write. */
        if ((p2->gp[TAG_LB_WRITE_MODE] & 1) && !p2_clipped(p2, x, y, 0))
            p2_fb_write(p2, p2_lb_addr(p2, x, y), 2, r->payload, 0xffffffff);
        r->payload_left--;
        draw = 0;
    } else if (host) {
        const uint32_t abm = p2->gp[TAG_ALPHA_BLEND_MODE];

        color = r->payload;
        raw   = (r->payload_tag != TAG_COLOR);
        if ((r->payload_tag == TAG_FB_DATA) && (abm & 1) && (((abm >> 1) & 0x7f) == 16) && !(rm & FBRM_PACKED)) {
            /* Image download with formatting: AlphaBlendMode's format to the
               internal colour, then DitherMode's. */
            const int fmt = ((abm >> 8) & 15) | ((abm >> 12) & 16);
            uint32_t  c[4];

            if (fmt == 14)
                p2_unpack_abgr((color & 0xff) * 0x01010101, c);
            else
                p2_unpack(color, fmt, !!(abm & (1 << 13)), !!(abm & (1 << 17)), !!(abm & (1 << 18)), c);
            color = p2_pack_abgr(c);
            raw   = 0;
        }
        if (bpp < 4) {
            if (raw || !(p2->gp[TAG_DITHER_MODE] & 1) || (rm & FBRM_PACKED))
                color &= (1u << (bpp * 8)) - 1;
            r->payload >>= bpp * 8;
        }
        r->payload_left--;
        if ((rm & FBRM_PACKED) && ((r->prim == PRIM_RECT) || p2_packed_trap(p2, cmd)))
            x += r->rel_offset;
    } else if (!(cmd & RENDER_FAST_FILL) && (rm & FBRM_SRC_ENABLE)) {
        const int64_t src = (int64_t) p2->gp[TAG_FB_SOURCE_BASE] + x + p2->gp[TAG_FB_PIXEL_OFFSET] +
                            (int64_t) y * p2_pitch(rm) * ((rm & FBRM_ORIGIN_BOT) ? -1 : 1) +
                            p2_sext(p2->gp[TAG_FB_SOURCE_OFFSET], 24) - ((rm & FBRM_PACKED) ? r->rel_offset : 0);

        if (rm & FBRM_PACKED) {
            /* Packed copies move whole dwords: the chip reads each source
               dword before it writes the destination dword, so a span sees
               its source as it was when the span began. The 3Dlabs drivers
               scroll right by a pixel at 16 bpp as a left-to-right packed copy
               with RelativeOffset 1; read pixel by pixel, the first column
               smeared across the row (CARDTEST GDICHK SCROLL, DDCHK OVERLAP). */
            if (r->snap_row1 != r->row + 1) {
                const int     dir   = (r->prim == PRIM_RECT) ? ((cmd & RENDER_X_POSITIVE) ? 1 : -1)
                                                             : ((r->xsub >= r->xdom) ? 1 : -1);
                const int64_t first = src - (int64_t) r->col * dir;
                const int64_t last  = first + (int64_t) (r->columns ? r->columns - 1 : 0) * dir;
                const int64_t n     = ((first > last) ? (first - last) : (last - first)) + 1;

                if ((size_t) (n * bpp) > p2->snap_cap) {
                    p2->snap_cap = (size_t) (n * bpp) + 1024;
                    p2->snap     = realloc(p2->snap, p2->snap_cap);
                }
                r->snap_lo = MIN(first, last);
                r->snap_n  = n;
                for (int64_t i = 0; i < n * bpp; i++)
                    p2->snap[i] = (uint8_t) p2_fb_read(p2, r->snap_lo * bpp + i, 1);
                r->snap_row1 = r->row + 1;
            }
            if ((src >= r->snap_lo) && (src < r->snap_lo + r->snap_n)) {
                color = 0;
                for (int i = 0; i < bpp; i++)
                    color |= (uint32_t) p2->snap[(src - r->snap_lo) * bpp + i] << (i << 3);
            } else
                color = p2_fb_read(p2, src * bpp, bpp);
        } else
            color = p2_fb_read(p2, src * bpp, bpp);
        raw   = 1;
    } else if (!(cmd & RENDER_FAST_FILL) && (rm & FBRM_PACKED) && !r->shade && !(p2->gp[TAG_COLOR_DDA_MODE] & 1)) {
        /* Packed data with neither host data nor a source read is the
           FBSourceData register, a byte lane per pixel: the 3Dlabs Win9x
           driver's disabled (embossed) text XORs a rectangle with the
           colour it writes there. */
        const uint32_t lane = (uint32_t) ((p2->gp[TAG_FB_WINDOW_BASE] + p2->gp[TAG_FB_PIXEL_OFFSET] + x) * bpp) & 3;

        color = p2->gp[TAG_FB_SOURCE_DATA] >> (lane << 3);
        raw   = 1;
    }
    if ((cmd & RENDER_TEXTURE) && !(cmd & RENDER_FAST_FILL) && p2_texel_test_only(p2)) {
        int      texel_raw;
        uint32_t texel = p2_texture_color(p2, &texel_raw);

        if (!texel_raw)
            draw &= p2_yuv_unit(p2, &texel);
    }

    if (draw)
        p2_emit_pixel(p2, x, y, color, raw);
    p2_next_fragment(p2);
    return 1;
}

static void
p2_raster_run(p2_t *p2)
{
    while (p2->raster.active && p2_draw_step(p2))
        ;
}

/* The host made room in the output FIFO: continue a stalled upload, then
   the writes held behind it. */
static void
p2_out_space(p2_t *p2)
{
    if (p2->in_resume)
        return;
    p2->in_resume = 1;
    if (p2->raster.active && p2->raster.out_wait && (p2->out_count < P2_OUT_STALL)) {
        p2->raster.out_wait = 0;
        p2_raster_run(p2);
    }
    while (p2->hold_count && !p2_gp_stalled(p2)) {
        const uint32_t tag = p2->hold_tag[p2->hold_rd];
        const uint32_t val = p2->hold_val[p2->hold_rd];

        p2->hold_rd = (p2->hold_rd + 1) & (P2_HOLD_QUEUE - 1);
        p2->hold_count--;
        p2_gp_write(p2, tag, val);
    }
    p2->in_resume = 0;
    p2_dma_run(p2);
}

static void
p2_raster_start(p2_t *p2, uint32_t command)
{
    p2_raster_t   *r    = &p2->raster;
    const uint32_t rm   = p2->gp[TAG_FB_READ_MODE];
    const int      bias = (p2->gp[TAG_RASTERIZER_MODE] >> 4) & 3;

    /* Up to rel_offset (sizeof() would include the struct's tail padding). */
    memset(r, 0, offsetof(p2_raster_t, rel_offset));
    r->command  = command;
    r->prim     = command & RENDER_PRIM_MASK;
    r->bpp      = p2_fb_bpp(p2);
    if ((p2->gp[TAG_FB_WRITE_CONFIG] & (1 << 18)) && (p2->gp[TAG_TEXTURE_MAP_FORMAT] & 0x1ff)) {
        /* PatchEnable: a texture download through the framebuffer unit
           (the ICD's glTexImage) writes texels of the texture map's size,
           whatever FBReadPixel says (CI8 indices sent as 32-bit colours to
           a byte address). The patch permutation itself is not modelled:
           downloads and texture reads both stay linear. The 2D/D3D drivers'
           Blt loads leave TextureMapFormat at 0 (no partial products: no
           texture) and give the size in FBReadPixel only; taking 8-bit
           texels from it wrote 16-bit textures as bytes at half their
           address, and those textures sampled black (CARDTEST D3DCHK). */
        static const int texel_bytes[8] = { 1, 2, 4, 1, 3, 4, 4, 4 };

        r->bpp = texel_bytes[(p2->gp[TAG_TEXTURE_MAP_FORMAT] >> 19) & 7];
    }
    r->origin_x = p2_sext(p2->gp[TAG_RECT_ORIGIN], 16);
    r->origin_y = p2_sext(p2->gp[TAG_RECT_ORIGIN] >> 16, 16);
    r->xdom     = p2_sext(p2->gp[TAG_START_X_DOM], 32);
    r->xsub     = p2_sext(p2->gp[TAG_START_X_SUB], 32);
    r->y        = p2_sext(p2->gp[TAG_START_Y], 32);
    r->dxdom    = p2_sext(p2->gp[TAG_DX_DOM], 32);
    r->dxsub    = p2_sext(p2->gp[TAG_DX_SUB], 32);
    r->dy       = p2_sext(p2->gp[TAG_DY], 32);

    r->shade = !(command & RENDER_FAST_FILL) && ((p2->gp[TAG_COLOR_DDA_MODE] & 3) == 3);
    if (r->shade) {
        for (int i = 0; i < 3; i++) {
            r->color[i]     = p2_sext(p2->gp[TAG_R_START + i * 3] >> 4, 20);
            r->dcolor_dx[i] = p2_sext(p2->gp[TAG_R_START + i * 3 + 1] >> 4, 20);
            r->dcolor_dy[i] = p2_sext(p2->gp[TAG_R_START + i * 3 + 2] >> 4, 20);
        }
        r->alpha = MAX(0, MIN(255, p2_sext(p2->gp[TAG_A_START] >> 4, 20) / 2048));
    }

    r->use3d  = p2_need_3d(p2, command);
    r->host3d = !r->use3d && ((command & (RENDER_FAST_FILL | RENDER_SYNC_BITMASK | RENDER_SYNC_HOSTDATA)) == RENDER_SYNC_HOSTDATA) &&
                p2_need_3d(p2, command & ~RENDER_SYNC_HOSTDATA);
    if (r->use3d && p2->mode_log) {
        /* Debug ("dev p2 modes"): each new combination of the 3D unit modes once. */
        const uint32_t m[9] = { command, p2->gp[TAG_TEXTURE_COLOR_MODE], p2->gp[TAG_ALPHA_BLEND_MODE], p2->gp[TAG_DEPTH_MODE],
                                p2->gp[TAG_TEXTURE_DATA_FORMAT], p2->gp[TAG_TEXTURE_READ_MODE], p2->gp[TAG_YUV_MODE],
                                p2->gp[TAG_FOG_MODE], p2->gp[TAG_STENCIL_MODE] };
        int            seen = 0;

        for (int i = 0; (i < p2->modes_seen) && !seen; i++)
            seen = !memcmp(p2->modes[i], m, sizeof(m));
        if (!seen && (p2->modes_seen < 256)) {
            memcpy(p2->modes[p2->modes_seen++], m, sizeof(m));
            pclog("P2: 3D render %08X tcm %X abm %X dm %X tdf %X trm %X yuv %X fog %X sm %X | tmf %X lut %X dither %X "
                  "fbrm %X lbrm %X lbf %X win %X cdda %X key %08X-%08X amap %08X-%08X base %X\n",
                  m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], p2->gp[TAG_TEXTURE_MAP_FORMAT],
                  p2->gp[TAG_TEXEL_LUT_MODE], p2->gp[TAG_DITHER_MODE], p2->gp[TAG_FB_READ_MODE],
                  p2->gp[TAG_LB_READ_MODE], p2->gp[TAG_LB_READ_FORMAT], p2->gp[TAG_WINDOW], p2->gp[TAG_COLOR_DDA_MODE],
                  p2->gp[TAG_CHROMA_LOWER], p2->gp[TAG_CHROMA_UPPER], p2->gp[TAG_ALPHA_MAP_LOWER], p2->gp[TAG_ALPHA_MAP_UPPER],
                  p2->gp[TAG_TEXTURE_BASE]);
        }
    }
    if (r->use3d || r->host3d) {
        /* Depth 17.11 (upper: sign and integer, lower: 11 fraction bits at 31:21). */
        r->z     = (int64_t) p2_sext(p2->gp[TAG_Z_START_U], 17) * 2048 + (p2->gp[TAG_Z_START_L] >> 21);
        r->dz_dx = (int64_t) p2_sext(p2->gp[TAG_DZ_DX_U], 17) * 2048 + (p2->gp[TAG_DZ_DX_L] >> 21);
        r->dz_dy = (int64_t) p2_sext(p2->gp[TAG_DZ_DY_DOM_U], 17) * 2048 + (p2->gp[TAG_DZ_DY_DOM_L] >> 21);
        for (int i = 0; i < 3; i++) {
            /* S, T, Q: start, d/dx, d/dyDom at consecutive tags. */
            r->tex[i]     = p2_sext(p2->gp[TAG_S_START + i * 3], 32);
            r->dtex_dx[i] = p2_sext(p2->gp[TAG_S_START + i * 3 + 1], 32);
            r->dtex_dy[i] = p2_sext(p2->gp[TAG_S_START + i * 3 + 2], 32);
        }
        /* Fog, Ks and Kd: signed 2.16 in bits 23:6. */
        {
            static const uint32_t ktag[3] = { TAG_F_START, TAG_KS_START, TAG_KD_START };

            for (int i = 0; i < 3; i++) {
                r->k[i]     = p2_sext(p2->gp[ktag[i]] >> 6, 18);
                r->dk_dx[i] = p2_sext(p2->gp[ktag[i] + 1] >> 6, 18);
                r->dk_dy[i] = p2_sext(p2->gp[ktag[i] + 2] >> 6, 18);
            }
        }
    }

    r->texture_block = ((command & (RENDER_FAST_FILL | RENDER_TEXTURE)) == (RENDER_FAST_FILL | RENDER_TEXTURE)) &&
                       (p2->gp[TAG_TEXTURE_READ_MODE] & 1);

    if (r->prim == PRIM_RECT) {
        r->columns = p2->gp[TAG_RECT_SIZE] & 0xffff;
        r->rows    = p2->gp[TAG_RECT_SIZE] >> 16;
        /* A rectangle leaves the trapezoid registers describing it: Windows
           2000's perm2 uploads an 8x8 brush as a rectangle, then widens it
           with trapezoid copies that set only StartXDom/StartXSub (tooltip
           and balloon backgrounds came out black but for every fourth
           8 pixels). */
        p2->gp[TAG_START_X_DOM] = (uint32_t) r->origin_x << 16;
        p2->gp[TAG_START_X_SUB] = (uint32_t) (r->origin_x + (int) r->columns) << 16;
        p2->gp[TAG_START_Y]     = (uint32_t) r->origin_y << 16;
        p2->gp[TAG_DX_DOM]      = 0;
        p2->gp[TAG_DX_SUB]      = 0;
        p2->gp[TAG_DY]          = 1 << 16;
        p2->gp[TAG_COUNT]       = r->rows;
        /* Packed rectangles count DWORD groups; the framebuffer unit widens them. */
        if ((rm & FBRM_PACKED) && !(command & RENDER_FAST_FILL) && !p2_upload_cmd(p2, command) && (r->bpp != 3)) {
            r->origin_x *= 4 / r->bpp;
            r->columns *= 4 / r->bpp;
        }
    } else {
        const int64_t b = (bias == 1) ? 0x8000 : ((bias == 2) ? 0x7fff : 0);

        r->rows = (r->prim == PRIM_POINT) ? 1 : (p2->gp[TAG_COUNT] & 0xffff);
        r->xdom += b;
        r->xsub += b;
        r->y += b;
        p2_set_span(p2);
    }

    p2_log("P2: render %08X rect %08X %08X tr %08X %08X y %08X d %08X %08X %08X n %i rm %08X wc %08X lop %08X dda %08X cc %08X col %08X blk %08X dm %08X wb %08X sb %08X so %08X po %08X rp %X lim %08X rast %08X sc %X %08X %08X wd %08X t0 %08X wm %08X fs %08X\n",
           command, p2->gp[TAG_RECT_ORIGIN], p2->gp[TAG_RECT_SIZE], p2->gp[TAG_START_X_DOM], p2->gp[TAG_START_X_SUB],
           p2->gp[TAG_START_Y], p2->gp[TAG_DX_DOM], p2->gp[TAG_DX_SUB], p2->gp[TAG_DY], p2->gp[TAG_COUNT], rm,
           p2->gp[TAG_FB_WRITE_CONFIG], p2->gp[TAG_LOGICAL_OP_MODE], p2->gp[TAG_COLOR_DDA_MODE], p2->gp[TAG_CONSTANT_COLOR],
           p2->gp[TAG_COLOR], p2->gp[TAG_FB_BLOCK_COLOR], p2->gp[TAG_DITHER_MODE], p2->gp[TAG_FB_WINDOW_BASE],
           p2->gp[TAG_FB_SOURCE_BASE], p2->gp[TAG_FB_SOURCE_OFFSET], p2->gp[TAG_FB_PIXEL_OFFSET], p2->gp[TAG_FB_READ_PIXEL],
           p2->gp[TAG_PACKED_DATA_LIMITS], p2->gp[TAG_RASTERIZER_MODE], p2->gp[TAG_SCISSOR_MODE], p2->gp[TAG_SCISSOR_MIN],
           p2->gp[TAG_SCISSOR_MAX], p2->gp[TAG_FB_WRITE_DATA], p2->gp[TAG_TEXEL0], p2->gp[TAG_FB_WRITE_MODE],
           p2->gp[TAG_FB_SOURCE_DELTA]);
    if (p2->gp[TAG_FB_WRITE_CONFIG] & (1 << 18))
        p2_log("P2: render patched: tmf %08X bpp %i\n", p2->gp[TAG_TEXTURE_MAP_FORMAT], r->bpp);
    if (command & RENDER_AREA_STIPPLE)
        p2_log("P2: render stipple mode %08X pat %02X %02X %02X %02X %02X %02X %02X %02X\n", p2->gp[TAG_AREA_STIPPLE_MODE],
               p2->gp[TAG_AREA_STIPPLE_PAT] & 0xff, p2->gp[TAG_AREA_STIPPLE_PAT + 1] & 0xff, p2->gp[TAG_AREA_STIPPLE_PAT + 2] & 0xff,
               p2->gp[TAG_AREA_STIPPLE_PAT + 3] & 0xff, p2->gp[TAG_AREA_STIPPLE_PAT + 4] & 0xff, p2->gp[TAG_AREA_STIPPLE_PAT + 5] & 0xff,
               p2->gp[TAG_AREA_STIPPLE_PAT + 6] & 0xff, p2->gp[TAG_AREA_STIPPLE_PAT + 7] & 0xff);
    if (command & RENDER_TEXTURE)
        p2_log("P2: render tex base %08X tmf %08X tdf %08X trm %08X tam %08X tcm %08X lutm %08X lutidx %X s %08X %08X %08X t %08X %08X %08X\n",
               p2->gp[TAG_TEXTURE_BASE], p2->gp[TAG_TEXTURE_MAP_FORMAT], p2->gp[TAG_TEXTURE_DATA_FORMAT],
               p2->gp[TAG_TEXTURE_READ_MODE], p2->gp[TAG_TEXTURE_ADDR_MODE], p2->gp[TAG_TEXTURE_COLOR_MODE],
               p2->gp[TAG_TEXEL_LUT_MODE], p2->gp[TAG_TEXEL_LUT_INDEX], p2->gp[TAG_S_START], p2->gp[TAG_S_START + 1],
               p2->gp[TAG_S_START + 2], p2->gp[TAG_S_START + 3], p2->gp[TAG_S_START + 4], p2->gp[TAG_S_START + 5]);
    if (command & RENDER_TEXTURE)
        p2_log("P2: render tex q %08X %08X %08X rgb %08X %08X %08X a %08X ks %08X kd %08X\n",
               p2->gp[TAG_Q_START], p2->gp[TAG_Q_START + 1], p2->gp[TAG_Q_START + 2], p2->gp[TAG_R_START],
               p2->gp[TAG_R_START + 3], p2->gp[TAG_R_START + 6], p2->gp[TAG_A_START], p2->gp[TAG_KS_START],
               p2->gp[TAG_KD_START]);

    r->active = r->rows && (r->columns || (r->prim == PRIM_TRAP));
#ifdef P2_GPU_HAVE_VULKAN
    if (p2->gpu && r->active && r->use3d && p2_gpu_take(p2))
        return;
#endif
    p2_raster_run(p2);
}

static void
p2_raster_continue(p2_t *p2, uint32_t tag, uint32_t count)
{
    p2_raster_t *r = &p2->raster;

    /* The finished primitive's DDAs take one more step, then reload as asked.
       A primitive with no rows (NT4's ELSA driver starts each span run of a
       filled ellipse as a Count 0 trapezoid, then continues) owes no step:
       taking one dropped a scanline at every join (CARDTEST GDICHK SHAPES). */
    if ((r->prim != PRIM_RECT) && r->rows) {
        r->xdom += r->dxdom;
        r->xsub += r->dxsub;
        r->y += r->dy;
        p2_step_interpolants(r);
    }
    switch (tag) {
        case TAG_CONTINUE_NEW_DOM:
            r->xdom  = p2_sext(p2->gp[TAG_START_X_DOM], 32);
            r->dxdom = p2_sext(p2->gp[TAG_DX_DOM], 32);
            break;
        case TAG_CONTINUE_NEW_SUB:
            r->xsub  = p2_sext(p2->gp[TAG_START_X_SUB], 32);
            r->dxsub = p2_sext(p2->gp[TAG_DX_SUB], 32);
            break;
        case TAG_CONTINUE_NEW_LINE:
            r->dxdom = p2_sext(p2->gp[TAG_DX_DOM], 32);
            r->dy    = p2_sext(p2->gp[TAG_DY], 32);
            break;
        default:
            break;
    }
    r->rows         = count & 0xffff;
    r->row          = 0;
    r->col          = 0;
    r->payload_left = 0;
    p2_set_span(p2);
    r->active = r->rows && (r->columns || (r->prim == PRIM_TRAP));
#ifdef P2_GPU_HAVE_VULKAN
    if (p2->gpu && r->active && r->use3d && p2_gpu_take(p2))
        return;
#endif
    p2_raster_run(p2);
}

/* ------------------------------------------------------------------------- */
/* Delta unit: triangle and line setup from three float or fixed vertices.   */
/* It writes the rasterizer, colour, depth, texture and fog registers and    */
/* issues the render as the host would. The edge and sample rules follow     */
/* ES40's Permedia 2 model.                                                  */
/* ------------------------------------------------------------------------- */

/* Vertex parameters, by the low 4 bits of the tag. */
enum {
    VP_S = 0, VP_T, VP_Q, VP_KS, VP_KD, VP_R, VP_G, VP_B, VP_A, VP_F, VP_X, VP_Y, VP_Z,
    VP_PACKED = 14
};

static double
p2_u2f(uint32_t v)
{
    union {
        uint32_t u;
        float    f;
    } x;

    x.u = v;
    return x.f;
}

static void
p2_delta_vertex(p2_t *p2, uint32_t tag, uint32_t val)
{
    const int      slot  = (tag - TAG_V0_FIXED) >> 4; /* 0-2 fixed, 3-5 float. */
    const int      v     = slot % 3;
    const int      param = tag & 15;
    const uint32_t mode  = p2->gp[TAG_DELTA_MODE];
    double         d;

    if (param == VP_PACKED) {
        /* Packed 8-bit colour, ABGR or (ColorOrder) ARGB. */
        const int rgb = !!(mode & (1 << 18));

        p2->vtx[v][VP_R] = ((val >> (rgb ? 16 : 0)) & 0xff) / 255.0;
        p2->vtx[v][VP_G] = ((val >> 8) & 0xff) / 255.0;
        p2->vtx[v][VP_B] = ((val >> (rgb ? 0 : 16)) & 0xff) / 255.0;
        p2->vtx[v][VP_A] = (val >> 24) / 255.0;
        return;
    }
    if ((param == 13) || (param == 15))
        return;

    if (slot >= 3)
        d = p2_u2f(val);
    else {
        switch (param) {
            case VP_X:
            case VP_Y:
                d = p2_sext(val, 32) / 65536.0;
                break;
            case VP_KS:
            case VP_KD:
                d = (val & 0xffffff) / 4194304.0;
                break;
            case VP_F:
                d = p2_sext(val, 32) / 4194304.0;
                break;
            case VP_S:
            case VP_T:
            case VP_Q:
                d = p2_sext(val, 32) / 1073741824.0;
                break;
            default:
                d = (val & 0x7fffffff) / 1073741824.0;
                break;
        }
    }
    if (!isfinite(d))
        d = 0.0;
    if (param <= VP_Q) {
        if (((mode >> 14) & 3) == 1)
            d = MAX(-1.0, MIN(1.0, d));
    } else if (mode & (1 << 13)) {
        /* ClampEnable: each parameter to its range. */
        const double lo = (param == VP_F) ? -512.0 : (((param == VP_X) || (param == VP_Y)) ? -32768.0 : 0.0);
        const double hi = (param == VP_KS) ? 2.0 : ((param == VP_F) ? 512.0 : (((param == VP_X) || (param == VP_Y)) ? 32767.0 : 1.0));

        d = MAX(lo, MIN(hi, d));
    }
    p2->vtx[v][param] = d;
}

static int64_t
p2_d2fix(double v, double scale, int64_t lo, int64_t hi)
{
    const double f = trunc(v * scale);

    if (!isfinite(f))
        return (f > 0) ? hi : lo;
    return (int64_t) MAX((double) lo, MIN((double) hi, f));
}

/* Rasterizer coordinates: signed 12.15 aligned to 16.16. */
static uint32_t
p2_delta_coord(double x)
{
    return (uint32_t) p2_d2fix(x, 32768.0, -67108864, 67108863) * 2;
}

static int64_t
p2_delta_scanline(double y)
{
    return p2_fixed_int((int64_t) trunc(y * 65536.0) + 0x7fff);
}

/* Interpolant registers: [start, d/dx, d/dyDom] with the formats of the
   colour (9.11 at bit 4), depth (17.11 split), texture (S, T at bit 20, Q
   at bit 30) and fog/Ks/Kd (2.16 at bit 6) DDAs. */
static void
p2_delta_write_param(p2_t *p2, int param, const double v[3], double zscale)
{
    switch (param) {
        case VP_R:
        case VP_G:
        case VP_B: {
            static const uint32_t tag[3] = { TAG_R_START, TAG_R_START + 3, TAG_R_START + 6 };

            for (int i = 0; i < 3; i++)
                p2->gp[tag[param - VP_R] + i] = (uint32_t) p2_d2fix(v[i], 255.0 * 2048.0, -524288, 524287) << 4;
            break;
        }
        case VP_Z: {
            static const uint32_t tag[3] = { TAG_Z_START_U, TAG_DZ_DX_U, TAG_DZ_DY_DOM_U };

            for (int i = 0; i < 3; i++) {
                const int64_t z = p2_d2fix(v[i], zscale, -134217728, 134217727);

                p2->gp[tag[i]]     = (uint32_t) (z >> 11) & 0x1ffff;
                p2->gp[tag[i] + 1] = (uint32_t) (z & 0x7ff) << 21;
            }
            break;
        }
        case VP_S:
        case VP_T:
            for (int i = 0; i < 3; i++)
                p2->gp[TAG_S_START + (param - VP_S) * 3 + i] = (uint32_t) p2_d2fix(v[i], 2147483648.0, INT32_MIN, INT32_MAX);
            break;
        case VP_Q:
            for (int i = 0; i < 3; i++)
                p2->gp[TAG_Q_START + i] = (uint32_t) p2_d2fix(v[i], 1073741824.0, INT32_MIN, INT32_MAX);
            break;
        default: {
            const uint32_t base = (param == VP_F) ? TAG_F_START : ((param == VP_KS) ? TAG_KS_START : TAG_KD_START);

            for (int i = 0; i < 3; i++)
                p2->gp[base + i] = ((uint32_t) p2_d2fix(v[i], 65536.0, -131072, 131071) & 0x3ffff) << 6;
            break;
        }
    }
}

/* The parameters the DeltaMode and the draw command ask for. */
static int
p2_delta_params(p2_t *p2, uint32_t value, int *list)
{
    const uint32_t mode = p2->gp[TAG_DELTA_MODE];
    int            n    = 0;

    if (mode & 0x40) {
        list[n++] = VP_R;
        list[n++] = VP_G;
        list[n++] = VP_B;
    }
    if (mode & 0x80)
        list[n++] = VP_Z;
    if ((mode & 0x20) && (value & RENDER_TEXTURE)) {
        list[n++] = VP_S;
        list[n++] = VP_T;
        list[n++] = VP_Q;
    }
    if ((mode & 0x10) && (value & RENDER_FOG))
        list[n++] = VP_F;
    if (mode & 0x100)
        list[n++] = VP_KS;
    if (mode & 0x200)
        list[n++] = VP_KD;
    return n;
}

/* S, T and Q of the three vertices after TextureParameterMode. */
static void
p2_delta_texparams(p2_t *p2, double p[3][16])
{
    if (((p2->gp[TAG_DELTA_MODE] >> 14) & 3) == 2) {
        /* Normalize: scale all three together into -1..1 (S/Q, T/Q kept). */
        double m = 0.0;

        for (int v = 0; v < 3; v++)
            for (int i = VP_S; i <= VP_Q; i++)
                m = MAX(m, fabs(p[v][i]));
        if (m > 0.0) {
            for (int v = 0; v < 3; v++)
                for (int i = VP_S; i <= VP_Q; i++)
                    p[v][i] /= m;
        }
    }
}

static void
p2_delta_render(p2_t *p2, uint32_t cmd)
{
    p2->gp[TAG_RENDER] = cmd;
    if (!(p2->gp[TAG_DELTA_MODE] & (1 << 12))) /* NoDraw. */
        p2_raster_start(p2, cmd);
}

static void
p2_delta_triangle(p2_t *p2, uint32_t value)
{
    const uint32_t mode       = p2->gp[TAG_DELTA_MODE];
    const uint32_t cmd        = (value & ~(0x80000u | 0x100000u) & ~RENDER_PRIM_MASK) | PRIM_TRAP;
    const int      correction = (value & RENDER_SUBPIXEL) && (mode & 0x400);
    const double   zscale     = (((mode >> 2) & 3) ? 65535.0 : 32767.0) * 2048.0;
    const int      bias       = (p2->gp[TAG_RASTERIZER_MODE] >> 4) & 3;
    const int64_t  b          = (bias == 1) ? 0x8000 : ((bias == 2) ? 0x7fff : 0);
    double         p[3][16];
    const double  *a;
    const double  *bv;
    const double  *c;
    int            order[3] = { 0, 1, 2 };
    int            list[16];
    int            n;
    double         area;

    memcpy(p, p2->vtx, sizeof(p));
    if (p2->mode_log && (p2->range_logged < 16)) {
        /* Debug: vertices beyond the rasterizer's 12.15 range. */
        for (int v = 0; v < 3; v++) {
            if ((fabs(p[v][VP_X]) > 2047.0) || (fabs(p[v][VP_Y]) > 2047.0)) {
                p2->range_logged++;
                pclog("P2: delta vertex out of range: (%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f)\n", p[0][VP_X], p[0][VP_Y],
                      p[1][VP_X], p[1][VP_Y], p[2][VP_X], p[2][VP_Y]);
                break;
            }
        }
    }
    area = (p[1][VP_X] - p[0][VP_X]) * (p[2][VP_Y] - p[0][VP_Y]) - (p[2][VP_X] - p[0][VP_X]) * (p[1][VP_Y] - p[0][VP_Y]);
    if ((area == 0.0) || !isfinite(area))
        return;
    if ((mode & 0x20000) && ((value & 0x100000) ? (area < 0.0) : (area > 0.0)))
        return; /* Back face culled. */
    p2_delta_texparams(p2, p);

    /* Top to bottom (stable). */
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 2 - i; j++)
            if (p[order[j]][VP_Y] > p[order[j + 1]][VP_Y]) {
                const int t  = order[j];
                order[j]     = order[j + 1];
                order[j + 1] = t;
            }
    a  = p[order[0]];
    bv = p[order[1]];
    c  = p[order[2]];

    {
        const double   long_slope   = (c[VP_X] - a[VP_X]) / (c[VP_Y] - a[VP_Y]);
        const double   first_slope  = (bv[VP_Y] == a[VP_Y]) ? 0.0 : (bv[VP_X] - a[VP_X]) / (bv[VP_Y] - a[VP_Y]);
        const double   second_slope = (c[VP_Y] == bv[VP_Y]) ? 0.0 : (c[VP_X] - bv[VP_X]) / (c[VP_Y] - bv[VP_Y]);
        const int64_t  first_y      = p2_delta_scanline(a[VP_Y]);
        const int64_t  middle_y     = p2_delta_scanline(bv[VP_Y]);
        const int64_t  last_y       = p2_delta_scanline(c[VP_Y]);
        const uint32_t first_rows   = (uint32_t) MAX(0, middle_y - first_y);
        const uint32_t second_rows  = (uint32_t) MAX(0, last_y - middle_y);
        const int64_t  start_y      = first_rows ? first_y : middle_y;
        const double   sample_y     = (double) start_y + 0.5;
        const double   error_y      = correction ? sample_y - a[VP_Y] : 0.0;
        const double   xdom         = a[VP_X] + error_y * long_slope;
        const double   xsub         = first_rows ? a[VP_X] + error_y * first_slope
                                                 : bv[VP_X] + (correction ? sample_y - bv[VP_Y] : 0.0) * second_slope;
        const int      split        = first_rows && second_rows;
        const double   knee_x       = bv[VP_X] + (correction ? (double) middle_y + 0.5 - bv[VP_Y] : 0.0) * second_slope;
        const double   det          = (bv[VP_X] - a[VP_X]) * (c[VP_Y] - a[VP_Y]) - (c[VP_X] - a[VP_X]) * (bv[VP_Y] - a[VP_Y]);
        const double   dir          = (det > 0.0) ? 1.0 : -1.0;

        if ((!first_rows && !second_rows) || !isfinite(long_slope) || (det == 0.0))
            return;

        /* Edges; the Delta supplies the (nearly) half pixel bias itself. */
        p2->gp[TAG_START_X_DOM] = p2_delta_coord(xdom) + 0x7fff - (uint32_t) b;
        p2->gp[TAG_START_X_SUB] = p2_delta_coord(xsub) + 0x7fff - (uint32_t) b;
        p2->gp[TAG_START_Y]     = (uint32_t) (start_y * 65536) - (uint32_t) b;
        p2->gp[TAG_DX_DOM]      = p2_delta_coord(long_slope);
        p2->gp[TAG_DX_SUB]      = p2_delta_coord(first_rows ? first_slope : second_slope);
        p2->gp[TAG_DY]          = 65536;
        p2->gp[TAG_COUNT]       = first_rows ? first_rows : second_rows;

        /* Interpolants: plane gradients; d/dyDom walks the dominant edge,
           d/dx steps along the span (away from the dominant edge). */
        n = p2_delta_params(p2, value, list);
        for (int i = 0; i < n; i++) {
            const int    k  = list[i];
            const double gx = ((bv[k] - a[k]) * (c[VP_Y] - a[VP_Y]) - (c[k] - a[k]) * (bv[VP_Y] - a[VP_Y])) / det;
            const double gy = ((bv[VP_X] - a[VP_X]) * (c[k] - a[k]) - (c[VP_X] - a[VP_X]) * (bv[k] - a[k])) / det;
            const double dom = gy + long_slope * gx;
            const double v[3] = { a[k] + error_y * dom, gx * dir, dom };

            p2_delta_write_param(p2, k, v, zscale);
        }
        if (mode & 0x40) {
            /* Alpha is flat across a primitive (not interpolated): the mean. */
            const double alpha = (p[0][VP_A] + p[1][VP_A] + p[2][VP_A]) / 3.0;

            p2->gp[TAG_A_START] = (uint32_t) p2_d2fix(alpha, 255.0 * 2048.0, 0, 524287) << 4;
        }

        p2_delta_render(p2, cmd);
        if (split && !(mode & (1 << 12)) && !p2->raster.active) {
            p2->gp[TAG_START_X_SUB] = p2_delta_coord(knee_x) + 0x7fff;
            p2->gp[TAG_DX_SUB]      = p2_delta_coord(second_slope);
            p2_raster_continue(p2, TAG_CONTINUE_NEW_SUB, second_rows);
        }
    }
}

/* DrawLine01 (from vertex 0 to 1) and DrawLine10. */
static void
p2_delta_line(p2_t *p2, uint32_t value, int from, int to)
{
    const uint32_t mode   = p2->gp[TAG_DELTA_MODE];
    const uint32_t cmd    = (value & ~(0x80000u | 0x100000u) & ~RENDER_PRIM_MASK) | PRIM_LINE;
    const double   zscale = (((mode >> 2) & 3) ? 65535.0 : 32767.0) * 2048.0;
    const int      bias   = (p2->gp[TAG_RASTERIZER_MODE] >> 4) & 3;
    const int64_t  b      = (bias == 1) ? 0x8000 : ((bias == 2) ? 0x7fff : 0);
    double         p[3][16];
    const double  *a;
    const double  *e;
    double         dx;
    double         dy;
    double         steps;
    int            list[16];
    int            n;

    memcpy(p, p2->vtx, sizeof(p));
    p2_delta_texparams(p2, p);
    a     = p[from];
    e     = p[to];
    dx    = e[VP_X] - a[VP_X];
    dy    = e[VP_Y] - a[VP_Y];
    steps = floor(MAX(fabs(dx), fabs(dy)) + 0.5);
    if ((steps < 1.0) || !isfinite(steps))
        return;

    p2->gp[TAG_START_X_DOM] = p2_delta_coord(a[VP_X]) + 0x7fff - (uint32_t) b;
    p2->gp[TAG_START_Y]     = p2_delta_coord(a[VP_Y]) + 0x7fff - (uint32_t) b;
    p2->gp[TAG_DX_DOM]      = p2_delta_coord(dx / steps);
    p2->gp[TAG_DY]          = p2_delta_coord(dy / steps);
    p2->gp[TAG_COUNT]       = (uint32_t) MIN(65535.0, steps);

    n = p2_delta_params(p2, value, list);
    for (int i = 0; i < n; i++) {
        const int    k    = list[i];
        const double v[3] = { a[k], 0.0, (e[k] - a[k]) / steps };

        p2_delta_write_param(p2, k, v, zscale);
    }
    if (mode & 0x40)
        p2->gp[TAG_A_START] = (uint32_t) p2_d2fix(a[VP_A], 255.0 * 2048.0, 0, 524287) << 4;

    p2_delta_render(p2, cmd);
}

/* The host has loaded a texture the graphics processor halted on (bypass
   DMA RestartGP, ByDMAComplete): load the handle again and go on. */
static void
p2_tex_restart(p2_t *p2)
{
    if (!p2->tex_invalid)
        return;
    p2->tex_invalid = 0;
    p2_gp_command(p2, p2->tex_invalid_tag, p2->tex_invalid_val);
    if (!p2->tex_invalid)
        p2_out_space(p2);
}

/* Register side effects and host data. Returns 1 if the write was data for a
   waiting primitive. */
static void
p2_gp_command(p2_t *p2, uint32_t tag, uint32_t val)
{
    p2_raster_t *r = &p2->raster;

    /* A primitive waiting for data is abandoned by anything else. */
    if (r->active && (r->command & (RENDER_SYNC_BITMASK | RENDER_SYNC_HOSTDATA))) {
        const int is_data = (r->command & RENDER_SYNC_BITMASK) ? (tag == TAG_BIT_MASK_PATTERN)
                                                                : ((tag == TAG_COLOR) || (tag == TAG_FB_DATA) || (tag == TAG_FB_SOURCE_DATA) ||
                                                                   (tag == TAG_LB_DATA) || (tag == TAG_DEPTH) || (tag == TAG_STENCIL) ||
                                                                   (tag == TAG_TEXEL0));
        if (is_data) {
            if (r->command & RENDER_SYNC_BITMASK) {
                const uint32_t rmode = p2->gp[TAG_RASTERIZER_MODE];
                const int      swap  = (rmode >> 7) & 3;
                const int      skip  = (rmode >> 10) & 31;

                if (swap & 1)
                    val = ((val & 0x00ff00ff) << 8) | ((val >> 8) & 0x00ff00ff);
                if (swap & 2)
                    val = (val << 16) | (val >> 16);
                if (skip)
                    val = (rmode & 1) ? ((val << skip) | (val >> (32 - skip))) : ((val >> skip) | (val << (32 - skip)));
                r->payload_left = 32;
            } else {
                const int swap = (p2->gp[TAG_RASTERIZER_MODE] >> 15) & 3;

                if (swap & 1)
                    val = ((val & 0x00ff00ff) << 8) | ((val >> 8) & 0x00ff00ff);
                if (swap & 2)
                    val = (val << 16) | (val >> 16);
                r->payload_left = (p2->gp[TAG_FB_READ_MODE] & FBRM_PACKED) ? (4 / r->bpp) : 1;
            }
            r->payload     = val;
            r->payload_tag = tag;
            p2_raster_run(p2);
            return;
        }
        r->active = 0;
    }

    if ((tag >= TAG_V0_FIXED) && (tag < TAG_DELTA_MODE)) {
        p2_delta_vertex(p2, tag, val);
        return;
    }

    switch (tag) {
        case TAG_RENDER:
            p2_raster_start(p2, val);
            break;

        case TAG_DRAW_TRIANGLE:
            p2->delta_cmd = val;
            p2_delta_triangle(p2, val);
            break;
        case TAG_REPEAT_TRIANGLE:
            p2_delta_triangle(p2, p2->delta_cmd);
            break;
        case TAG_DRAW_LINE01:
        case TAG_DRAW_LINE10:
            p2->delta_cmd                = val;
            p2->delta_line10             = (tag == TAG_DRAW_LINE10);
            p2_delta_line(p2, val, (tag == TAG_DRAW_LINE10), (tag != TAG_DRAW_LINE10));
            break;
        case TAG_REPEAT_LINE:
            p2_delta_line(p2, p2->delta_cmd, p2->delta_line10, !p2->delta_line10);
            break;

        case TAG_CONTINUE_NEW_LINE:
        case TAG_CONTINUE_NEW_DOM:
        case TAG_CONTINUE_NEW_SUB:
        case TAG_CONTINUE:
            p2_raster_continue(p2, tag, val);
            break;

        case TAG_FB_READ_MODE:
            p2->gp[TAG_FB_WRITE_CONFIG] = val;
            r->rel_offset               = p2_sext(val >> 20, 3);
            break;
        case TAG_PACKED_DATA_LIMITS:
            r->rel_offset                = p2_sext(val >> 29, 3);
            p2->gp[TAG_FB_READ_MODE]     = (p2->gp[TAG_FB_READ_MODE] & ~0x700000) | ((uint32_t) (r->rel_offset & 7) << 20);
            break;
        case TAG_FB_WINDOW_BASE:
            p2->gp[TAG_FB_SOURCE_BASE] = val;
            break;
        case TAG_FB_SOURCE_DELTA: {
            const uint32_t rm    = p2->gp[TAG_FB_READ_MODE];
            const int64_t  delta = (int64_t) p2_sext(val >> 16, 12) * p2_pitch(rm) * ((rm & FBRM_ORIGIN_BOT) ? -1 : 1) +
                                  p2_sext(val, 12);

            p2->gp[TAG_FB_SOURCE_OFFSET] = (uint32_t) delta & 0xffffff;
            break;
        }
        case TAG_CONFIG:
            p2->gp[TAG_FB_READ_MODE] = (p2->gp[TAG_FB_READ_MODE] & ~(FBRM_SRC_ENABLE | FBRM_DST_ENABLE | FBRM_PACKED)) |
                                       ((val & 1) ? FBRM_SRC_ENABLE : 0) | ((val & 2) ? FBRM_DST_ENABLE : 0) |
                                       ((val & 4) ? FBRM_PACKED : 0);
            p2->gp[TAG_FB_WRITE_MODE]    = (p2->gp[TAG_FB_WRITE_MODE] & ~1) | ((val >> 3) & 1);
            p2->gp[TAG_COLOR_DDA_MODE]   = (p2->gp[TAG_COLOR_DDA_MODE] & ~1) | ((val >> 4) & 1);
            p2->gp[TAG_LOGICAL_OP_MODE]  = (p2->gp[TAG_LOGICAL_OP_MODE] & ~31) | ((val >> 5) & 31);
            break;
        case TAG_FB_BLOCK_COLOR:
            p2->gp[TAG_FB_BLOCK_COLOR_L] = p2->gp[TAG_FB_BLOCK_COLOR_U] = val;
            break;

        case TAG_TEXTURE_ID:
        case TAG_TEXEL_LUT_ID: {
            /* Indirect handles: load TextureBaseAddress / TexelLUTAddress
               from the dword at this address (32-bit units; bit 30 host
               memory). Bit 31 of the loaded value marks it invalid: the
               chip would halt for the host to page the data in. */
            const uint32_t a = (val & 0xffffff) * 4;
            const uint32_t v = (val & (1 << 30)) ? mem_readl_phys(a) : p2_fb_read(p2, a, 4);

            if (v & (1u << 31)) {
                /* Not resident: halt with the texture invalid interrupt
                   until the host loads it (bypass DMA RestartGP or
                   ByDMAComplete), then load the handle again. */
                p2->tex_invalid     = 1;
                p2->tex_invalid_tag = tag;
                p2->tex_invalid_val = val;
                p2_raise_int(p2, INT_TEX_INVALID);
                break;
            }
            p2->gp[(tag == TAG_TEXTURE_ID) ? TAG_TEXTURE_BASE : TAG_TEXEL_LUT_ADDRESS] = v;
            break;
        }
        case TAG_TEXEL_LUT_TRANSFER: {
            /* Load Count entries from TexelLUTAddress (32-bit units, bit 30
               host memory) into the LUT from Index on. */
            const uint32_t la    = p2->gp[TAG_TEXEL_LUT_ADDRESS];
            const uint32_t count = (val >> 8) & 0x1ff;

            for (uint32_t i = 0; i < count; i++) {
                const uint32_t a   = ((la & 0xffffff) + i) * 4;
                const uint32_t e   = (la & (1 << 30)) ? mem_readl_phys(a) : p2_fb_read(p2, a, 4);
                const uint32_t idx = (val + i) & 0xff;

                p2->texel_lut[idx] = e;
                if (idx < 16)
                    p2->gp[TAG_TEXEL_LUT0 + idx] = e;
            }
            break;
        }

        case TAG_TEXEL_LUT_DATA:
            p2->texel_lut[p2->gp[TAG_TEXEL_LUT_INDEX] & 0xff] = val;
            if ((p2->gp[TAG_TEXEL_LUT_INDEX] & 0xff) < 16)
                p2->gp[TAG_TEXEL_LUT0 + (p2->gp[TAG_TEXEL_LUT_INDEX] & 15)] = val;
            p2->gp[TAG_TEXEL_LUT_INDEX] = (p2->gp[TAG_TEXEL_LUT_INDEX] + 1) & 0xff;
            break;

        case TAG_TEXTURE_DL_OFFSET:
            if (p2->mode_log && p2->dl_words)
                pclog("P2: texture download at %06X: %u words\n", p2->dl_start, p2->dl_words);
            p2->gp[TAG_TEXTURE_DL_OFFSET] = val & 0x3fffff;
            p2->dl_start                  = val & 0x3fffff;
            p2->dl_words                  = 0;
            break;
        case TAG_TEXTURE_DATA:
            /* Raw texture download (cached glyph masks, textures): a dword
               at TextureDownloadOffset, past the rendering units, then the
               offset steps. */
            p2_fb_write(p2, (int64_t) (p2->gp[TAG_TEXTURE_DL_OFFSET] & 0x3fffff) * 4, 4, val, p2->gp[TAG_FB_HW_WRITE_MASK]);
            p2->gp[TAG_TEXTURE_DL_OFFSET] = (p2->gp[TAG_TEXTURE_DL_OFFSET] + 1) & 0x3fffff;
            p2->dl_words++;
            break;

        default:
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* PCI                                                                       */
/* ------------------------------------------------------------------------- */

static void
p2_update_mappings(p2_t *p2)
{
    svga_t  *svga = &p2->svga;
    uint32_t base;

    io_removehandler(0x03c0, 0x0020, p2_in, NULL, NULL, p2_out, NULL, NULL, p2);
    if (p2->core)
        io_removehandler(0x03b0, 0x0010, p2_in, NULL, NULL, p2_out, NULL, NULL, p2);
    if (p2->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO) {
        io_sethandler(0x03c0, 0x0020, p2_in, NULL, NULL, p2_out, NULL, NULL, p2);
        /* The core decodes 3Bxh by Misc bit 0 itself. */
        if (p2->core)
            io_sethandler(0x03b0, 0x0010, p2_in, NULL, NULL, p2_out, NULL, NULL, p2);
    }

    if (!(p2->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&p2->ctrl_mapping);
        mem_mapping_disable(&p2->ap_mapping[0]);
        mem_mapping_disable(&p2->ap_mapping[1]);
        return;
    }

    switch (svga->gdcreg[6] & 0x0c) {
        case 0x0:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
            break;
        case 0x4:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
            break;
        case 0x8:
            mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
            break;
        default:
            mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
            break;
    }

    base = (p2->pci_regs[0x11] << 8 | p2->pci_regs[0x12] << 16 | p2->pci_regs[0x13] << 24) & 0xfffe0000;
    if (base)
        mem_mapping_set_addr(&p2->ctrl_mapping, base, P2_CTRL_SIZE);
    else
        mem_mapping_disable(&p2->ctrl_mapping);

    for (int i = 0; i < 2; i++) {
        base = (p2->pci_regs[0x16 + i * 4] << 16 | p2->pci_regs[0x17 + i * 4] << 24) & 0xff800000;
        if (base)
            mem_mapping_set_addr(&p2->ap_mapping[i], base, P2_APERTURE_SIZE);
        else
            mem_mapping_disable(&p2->ap_mapping[i]);
    }
}

static uint8_t
p2_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    p2_t   *p2  = (p2_t *) priv;
    uint8_t ret = 0x00;

    if (func)
        return 0xff;

    switch (addr) {
        case 0xf4 ... 0xf7:
            ret = p2->cfg_indirect_f4 >> ((addr & 3) << 3);
            break;
        case 0xf8 ... 0xfb:
            ret = p2->cfg_indirect_addr >> ((addr & 3) << 3);
            break;
        case 0xfc ... 0xff:
            ret = p2_ctrl_read(p2, p2->cfg_indirect_addr & 0xfffc) >> ((addr & 3) << 3);
            break;
        default:
            ret = p2->pci_regs[addr];
            break;
    }

    if (p2_do_log >= 2)
        pclog("P2: cfg R %02X = %02X\n", addr, ret);
    return ret;
}

static void
p2_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    p2_t   *p2   = (p2_t *) priv;
    svga_t *svga = &p2->svga;
    int     shift;

    if (func)
        return;
    if (p2_do_log >= 2)
        pclog("P2: cfg W %02X = %02X\n", addr, val);

    switch (addr) {
        case PCI_REG_COMMAND:
            p2->pci_regs[addr] = val & 0x27;
            p2_update_mappings(p2);
            break;
        case 0x05:
            p2->pci_regs[addr] = val & 0x01;
            break;
        case 0x07:
            p2->pci_regs[addr] &= ~(val & 0xf8);
            break;
        case 0x0c:
        case 0x0d:
            p2->pci_regs[addr] = val;
            break;

        case 0x11:
            p2->pci_regs[addr] = val & 0x00;
            break;
        case 0x12:
            p2->pci_regs[addr] = val & 0xfe;
            p2_update_mappings(p2);
            break;
        case 0x13:
            p2->pci_regs[addr] = val;
            p2_update_mappings(p2);
            break;
        case 0x16:
        case 0x1a:
            p2->pci_regs[addr] = val & 0x80;
            p2_update_mappings(p2);
            break;
        case 0x17:
        case 0x1b:
            p2->pci_regs[addr] = val;
            p2_update_mappings(p2);
            break;

        case 0x2c ... 0x2f:
            /* Loaded from the ROM at reset (SubsystemFromRom strap): read-only
               then. STB's BIOS writes the same values again at POST; ELSA's
               write zeros, which the real board ignores. */
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            p2->pci_regs[addr] = (addr == 0x30) ? (val & 0x01) : val;
            if (p2->pci_regs[0x30] & 0x01) {
                uint32_t biosaddr = (p2->pci_regs[0x32] << 16) | (p2->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&p2->bios_rom.mapping, biosaddr, 0x10000);
            } else
                mem_mapping_disable(&p2->bios_rom.mapping);
            break;

        case 0x3c:
            p2->pci_regs[addr] = val;
            break;

        case 0x58 ... 0x5b:
            if (p2->is_agp)
                p2->pci_regs[addr] = val;
            break;

        case 0xf4 ... 0xf7:
            shift                = (addr & 3) << 3;
            p2->cfg_indirect_f4 = (p2->cfg_indirect_f4 & ~(0xffu << shift)) | (val << shift);
            break;
        case 0xf8 ... 0xfb:
            shift                  = (addr & 3) << 3;
            p2->cfg_indirect_addr = (p2->cfg_indirect_addr & ~(0xffu << shift)) | (val << shift);
            break;
        case 0xfc ... 0xff:
            /* The BIOS only writes whole dwords here; act on the last byte. */
            shift                = (addr & 3) << 3;
            p2->cfg_indirect_f4 = (p2->cfg_indirect_f4 & ~(0xffu << shift)) | (val << shift);
            if ((addr & 3) == 3)
                p2_ctrl_write(p2, p2->cfg_indirect_addr & 0xfffc, p2->cfg_indirect_f4);
            break;

        default:
            break;
    }

    (void) svga;
}

/* ------------------------------------------------------------------------- */
/* Debug hook ("dev p2 ..." in the BEIGE_DEBUG_CMD file)                 */
/* ------------------------------------------------------------------------- */

static p2_t *p2_dbg;

static void
p2_debug_hook(const char *args)
{
    p2_t   *p2   = p2_dbg;
    svga_t *svga;
    char    line[256];
    int     n;

    if (!p2)
        return;
    svga = &p2->svga;

    if (!strncmp(args, "p2", 2))
        args += 2;
    while (*args == ' ')
        args++;

    if (!strncmp(args, "pal", 3)) {
        for (int i = 0; i < 256; i += 8) {
            n = 0;
            for (int j = i; j < i + 8; j++)
                n += sprintf(line + n, "%02X%02X%02X ", svga->vgapal[j].r, svga->vgapal[j].g, svga->vgapal[j].b);
            pclog("P2: pal %02X: %s\n", i, line);
        }
        pclog("P2: pallook 4 %08X 9 %08X F7 %08X type %i vram(100,450) %02X (300,200) %02X map8 %i\n",
              svga->pallook[4], svga->pallook[9], svga->pallook[0xf7], svga->ramdac_type,
              svga->vram[450 * 640 + 100], svga->vram[200 * 640 + 300], svga->map8 == svga->pallook);
        return;
    }

    if (!strncmp(args, "tags", 4)) {
        /* Tags written since the last "tags", with their current values. */
        for (int i = 0; i < GP_TAGS; i++) {
            if (p2->tag_count[i])
                pclog("P2: tag %03X n %8u = %08X\n", i, p2->tag_count[i], p2->gp[i]);
        }
        memset(p2->tag_count, 0, sizeof(p2->tag_count));
        pclog("P2: aperture writes %u\n", p2->lfb_writes);
        p2->lfb_writes = 0;
        return;
    }

    if (!strncmp(args, "dump ", 5)) {
        /* The whole framebuffer memory to a file (texture layouts etc.). */
        FILE *f;

        P2_GPU_SYNC(p2);
        f = plat_fopen(args + 5, "wb");
        if (f) {
            fwrite(svga->vram, 1, p2->vram_size, f);
            fclose(f);
        }
        pclog("P2: VRAM dump to %s %s\n", args + 5, f ? "done" : "failed");
        return;
    }

    if (!strncmp(args, "vs", 2)) {
        /* The video streams unit. */
        pclog("P2: vs config %08X status %08X serial %08X vivo %i vin %i | A run %i line %i field %i %ix%i | B run %i line %i field %i\n",
              VSR(p2, P2_VS_CONFIG), VSR(p2, P2_VS_STATUS), p2_vs_read(p2, P2_VS_SERIAL_BUS), p2->vivo, p2->vin != NULL,
              p2->vsa.running, p2->vsa.line, p2->vsa.field, p2->vsa.width, p2->vsa.height,
              p2->vsb.running, p2->vsb.line, p2->vsb.field);
        for (int b = 0; b < 2; b++) {
            const uint32_t base = b ? P2_VSB_BASE : P2_VSA_BASE;

            n = 0;
            for (uint32_t off = 0; off <= VS_FIFO; off += 8)
                n += sprintf(line + n, "%X ", VSR(p2, base + off));
            pclog("P2: vs%c %s\n", b ? 'B' : 'A', line);
        }
        return;
    }

    if (!strncmp(args, "tv ", 3)) {
        /* What Stream B last sent the encoder, as a 24-bit BMP. */
        FILE   *f = p2->tv_frame ? plat_fopen(args + 3, "wb") : NULL;
        uint8_t hdr[54] = { 'B', 'M' };

        if (f) {
            const uint32_t img = P2_TV_WIDTH * P2_TV_HEIGHT * 3;

            *(uint32_t *) &hdr[2]  = 54 + img;
            hdr[10]                = 54;
            hdr[14]                = 40;
            *(int32_t *) &hdr[18]  = P2_TV_WIDTH;
            *(int32_t *) &hdr[22]  = -P2_TV_HEIGHT;
            hdr[26]                = 1;
            hdr[28]                = 24;
            *(uint32_t *) &hdr[34] = img;
            fwrite(hdr, 1, sizeof(hdr), f);
            for (int i = 0; i < (P2_TV_WIDTH * P2_TV_HEIGHT); i++)
                fwrite(&p2->tv_frame[i], 1, 3, f);
            fclose(f);
        }
        pclog("P2: TV picture to %s %s\n", args + 3, f ? "done" : "failed (no encoder?)");
        return;
    }

    if (!strncmp(args, "modes", 5)) {
        /* Start (again) logging every new combination of 3D unit modes. */
        p2->mode_log   = 1;
        p2->modes_seen = 0;
        pclog("P2: logging 3D modes\n");
        return;
    }

    if (!strncmp(args, "log ", 4)) {
        p2_do_log = atoi(args + 4);
        pclog("P2: log %i\n", p2_do_log);
        return;
    }

    pclog("P2: misc %02X SR05 %02X GR09 %02X seq %02X %02X %02X %02X %02X gdc5/6 %02X %02X ar10 %02X cmd %02X\n",
          svga->miscout, svga->seqregs[5], svga->gdcreg[9], svga->seqregs[0], svga->seqregs[1], svga->seqregs[2],
          svga->seqregs[3], svga->seqregs[4], svga->gdcreg[5], svga->gdcreg[6], svga->attrregs[0x10], p2->pci_regs[4]);
    n = 0;
    for (int i = 0; i < 0x19; i++)
        n += sprintf(line + n, "%02X ", svga->crtc[i]);
    pclog("P2: crtc %s\n", line);
    pclog("P2: hdisp %i htotal %i dispend %i vtotal %i rowoff %i ma %06X bpp %i clock %f render %p blank %p dacmask %02X scrblank %i palen %i\n",
          svga->hdisp, svga->htotal, svga->dispend, svga->vtotal, svga->rowoffset, svga->memaddr_latch, svga->bpp, svga->clock,
          (void *) svga->render, (void *) svga_render_blank, svga->dac_mask, svga->scrblank, svga->attr_palette_enable);
    n = 0;
    for (int i = 0; i < VTG_NUM; i++)
        n += sprintf(line + n, "%X ", p2->vtg[i]);
    pclog("P2: vtg %s vclk %X\n", line, p2->vclk_ctl);
    n = 0;
    for (int i = 0; i < 0x50; i++)
        n += sprintf(line + n, "%02X", p2->dac_regs[i]);
    pclog("P2: dac %s\n", line);
    {
        int ones = 0;
        int set  = 0;

        for (int i = 0; i < 1024; i++) {
            set += !!p2->cursor_ram[i];
            ones += (p2->cursor_ram[i] == 0xff);
        }
        pclog("P2: cursor ctl %02X x %u y %u ena %i size %i hw x %i y %i, RAM bytes set %i (FF %i), colours %06X %06X %06X\n",
              p2->dac_regs[TVP_CURSOR_CONTROL], p2->cursor_x, p2->cursor_y, svga->dac_hwcursor.ena, svga->dac_hwcursor.cur_xsize,
              svga->dac_hwcursor.x, svga->dac_hwcursor.y, set, ones, p2->cursor_pal[0] & 0xffffff, p2->cursor_pal[1] & 0xffffff,
              p2->cursor_pal[2] & 0xffffff);
    }
    pclog("P2: pal0 %02X %02X %02X pal7 %02X %02X %02X\n", svga->vgapal[0].r, svga->vgapal[0].g, svga->vgapal[0].b,
          svga->vgapal[7].r, svga->vgapal[7].g, svga->vgapal[7].b);
    pclog("P2: filter %08X out %i intf %08X inte %08X fifo hdr %u tag %X active %i cmd %08X left %u\n",
          p2->gp[TAG_FILTER_MODE], p2->out_count, p2->int_flags, p2->int_enable, p2->fifo_hdr_count, p2->fifo_hdr_tag,
          p2->raster.active, p2->raster.command, p2->raster.payload_left);
    pclog("P2: x_add %i left_overscan %i y_add %i mon_overscan %i,%i hblankstart %i hblank_sub %i dpc %i ovc %08X\n",
          svga->x_add, svga->left_overscan, svga->y_add, svga->monitor->mon_overscan_x, svga->monitor->mon_overscan_y,
          svga->hblankstart, svga->hblank_sub, svga->dots_per_clock, svga->overscan_color);
}

/* ------------------------------------------------------------------------- */
/* Device                                                                    */
/* ------------------------------------------------------------------------- */

static void
p2_reset_state(p2_t *p2)
{
    svga_t *svga = &p2->svga;

    p2->int_enable    = 0;
    p2->int_flags     = 0;
    p2->error_flags   = 0;
    p2->vclk_ctl      = 0;
    p2->aperture[0]   = 0;
    p2->aperture[1]   = 0;
    p2->flash_cycle   = 0;
    p2->flash_id_mode = 0;
    p2->dma_count     = 0;
    p2->agp_tex_base  = 0;
    memset(p2->bydma, 0, sizeof(p2->bydma));
    p2->out_dma_count = 0;
    p2->bypass_mask   = 0xffffffff;
    p2->fb_write_mask = 0xffffffff;
    p2->chip_config   = 0x00000006 | (p2->is_agp ? 0x00000200 : 0);
    p2->mem_config    = 0xe6002021;
    memset(p2->vtg, 0, sizeof(p2->vtg));
    p2->vtg[VTG_FIFO_CONTROL] = 0x00001010; /* its reset value */
    p2->base_pending          = 0;
    p2_vs_reset(p2);
    p2_i2c_reset(p2);
    memset(p2->gp, 0, sizeof(p2->gp));
    memset(&p2->raster, 0, sizeof(p2->raster));
    p2->gp[0x104] = 0xffffffff; /* FBSoftwareWriteMask */
    p2->gp[0x158] = 0xffffffff; /* FBHardwareWriteMask */

    memset(p2->dac_regs, 0, sizeof(p2->dac_regs));
    /* Clock synthesisers A and B start at the VGA's 25 and 28 MHz. */
    p2->dac_regs[TVP_PIXCLK_A1]     = 0x1c;
    p2->dac_regs[TVP_PIXCLK_A1 + 1] = 0x02;
    p2->dac_regs[TVP_PIXCLK_A1 + 2] = 0x0b;
    p2->dac_regs[TVP_PIXCLK_A1 + 3] = 0xae;
    p2->dac_regs[TVP_PIXCLK_A1 + 4] = 0x0b;
    p2->dac_regs[TVP_PIXCLK_A1 + 5] = 0x0b;
    p2->dac_regs[TVP_PIXCLK_A1 + 6] = 0x1c;
    p2->dac_regs[TVP_PIXCLK_A1 + 7] = 0x02;
    p2->dac_regs[TVP_PIXCLK_A1 + 8] = 0x0b;
    p2->cursor_x = p2->cursor_y = 0;
    p2_update_cursor(p2);

    p2->cfg_indirect_addr = 0;
    p2->cfg_indirect_f4   = 0;

    p2_gp_reset(p2);

    svga->seqregs[5] = 0x0b;
    svga->gdcreg[9]  = 0x00;
    p2_update_banks(p2);
    svga_set_ramdac_type(svga, RAMDAC_6BIT);
}

static void
p2_init_pci_regs(p2_t *p2)
{
    memset(p2->pci_regs, 0, sizeof(p2->pci_regs));

    if (p2->tdlabs_id) {
        p2->pci_regs[0x00] = 0x3d; /* 3Dlabs */
        p2->pci_regs[0x01] = 0x3d;
        p2->pci_regs[0x02] = 0x07; /* Permedia 2 */
        p2->pci_regs[0x03] = 0x00;
    } else {
        p2->pci_regs[0x00] = 0x4c; /* Texas Instruments */
        p2->pci_regs[0x01] = 0x10;
        p2->pci_regs[0x02] = 0x07; /* TVP4020 (Permedia 2) */
        p2->pci_regs[0x03] = 0x3d;
    }
    p2->pci_regs[PCI_REG_COMMAND] = 0x00;
    p2->pci_regs[0x06] = p2->is_agp ? 0x10 : 0x00;
    p2->pci_regs[0x07] = 0x02;
    p2->pci_regs[0x08] = p2->revision; /* 01h Permedia 2, 11h Permedia 2A */
    p2->pci_regs[0x0b] = 0x03; /* VGA compatible display controller */
    p2->pci_regs[0x16] = 0x00;
    /* Not prefetchable: ELSA's drivers take BAR1 as read for the aperture's
       address (its ROM access reads 8 bytes off with bit 3 set). */
    p2->pci_regs[0x14] = 0x00;
    p2->pci_regs[0x18] = 0x00;
    /* The board's subsystem IDs: the chip loads them from the ROM's last four
       bytes at reset (7FFCh / FFFCh). Some BIOSes (STB's) write them again at
       POST from offset 34h; ELSA's keep a different layout there. */
    if (p2->bios_rom.rom && (p2->bios_rom.sz >= 4)) {
        const uint8_t *ids = &p2->bios_rom.rom[p2->bios_rom.sz - 4];

        p2->pci_regs[0x2c] = ids[0];
        p2->pci_regs[0x2d] = ids[1];
        p2->pci_regs[0x2e] = ids[2];
        p2->pci_regs[0x2f] = ids[3];
    }
    p2->pci_regs[0x30] = 0x00;
    p2->pci_regs[0x32] = 0x0c;
    p2->pci_regs[0x3d] = PCI_INTA;
    p2->pci_regs[0x3e] = 0x03;
    p2->pci_regs[0x3f] = 0x03;

    if (p2->is_agp) {
        p2->pci_regs[0x34] = 0x4c;
        p2->pci_regs[0x4c] = 0x02; /* AGP 1.0, 1x/2x, no sideband */
        p2->pci_regs[0x4d] = 0x00;
        p2->pci_regs[0x4e] = 0x10;
        p2->pci_regs[0x4f] = 0x00;
        p2->pci_regs[0x50] = 0x03;
        p2->pci_regs[0x53] = 0x07;
    }
}

/* ELSA's boards keep their factory data in the flash ROM: 64 words at the
   offset in word 0Ah -- 0: CRC of words 1-63, 1: 4433h, 2: board code,
   6: feature flags, 7 and 8: clocks in 4 kHz units (8: the memory clock),
   14h/15h: a memory timing override (0: the chip's default). BIOS update
   images leave the block blank (the flash tool keeps the board's own), and
   ELSA's drivers refuse a board whose block fails its CRC; give such an
   image the values a board would carry (MCLK 80 MHz, as the BIOS programs). */
static uint16_t
p2_elsa_crc(const uint16_t *words, int n)
{
    uint16_t crc = 0;

    for (int w = 0; w < n; w++) {
        for (int i = 0; i < 16; i++) {
            const int bit = ((words[w] >> i) ^ (crc >> 14) ^ (crc >> 15) ^ (crc >> 1) ^ 1) & 1;

            crc = (crc << 1) | bit;
        }
    }

    return crc;
}

static void
p2_elsa_id_block(p2_t *p2)
{
    uint8_t *rom = p2->bios_rom.rom;
    uint16_t words[64];
    uint32_t ptr;
    int      sum = 0;

    if (!rom || (p2->bios_rom.sz < 0x8000) || (rom[0] != 0x55) || (rom[1] != 0xaa))
        return;
    ptr = rom[0x0a] | (rom[0x0b] << 8);
    if (!ptr || ((ptr + sizeof(words)) > 0x7ff0))
        return;
    for (int i = 0; i < 64; i++)
        words[i] = rom[ptr + i * 2] | (rom[ptr + i * 2 + 1] << 8);
    if ((words[1] != 0x4433) || (words[0] == p2_elsa_crc(&words[1], 63)))
        return;

    for (uint32_t i = 0; i < sizeof(words); i++)
        sum += rom[ptr + i];
    for (int i = 3; i < 64; i++)
        words[i] = 0x0000;
    words[7] = 230000 / 4; /* 230 MHz */
    words[8] = 80000 / 4;  /* 80 MHz */
    words[0] = p2_elsa_crc(&words[1], 63);
    for (int i = 0; i < 64; i++) {
        rom[ptr + i * 2]     = words[i] & 0xff;
        rom[ptr + i * 2 + 1] = words[i] >> 8;
        sum -= rom[ptr + i * 2] + rom[ptr + i * 2 + 1];
    }
    rom[0x7ff0] += sum; /* Padding: the image's checksum stays right. */
}

/* The same chip was sold by 3Dlabs as 3D3D:0007. The BIOS takes either, but
   its PCI data structure must match the device for the system BIOS to run
   it: rewrite the IDs there and keep the 32 KB image's checksum (the file
   holds the image twice; the byte before the trailing subsystem IDs is
   padding). */
static void
p2_patch_bios_id(p2_t *p2)
{
    uint8_t *rom = p2->bios_rom.rom;

    if (!rom || (rom[0] != 0x55) || (rom[1] != 0xaa))
        return;

    for (uint32_t half = 0; (half + 0x8000) <= (uint32_t) p2->bios_rom.sz; half += 0x8000) {
        uint8_t *img  = rom + half;
        uint16_t pcir = img[0x18] | (img[0x19] << 8);
        int      diff;

        if ((pcir > 0x7ff0) || memcmp(&img[pcir], "PCIR", 4))
            continue;
        diff = img[pcir + 4] + img[pcir + 5] + img[pcir + 6] + img[pcir + 7];
        img[pcir + 4] = 0x3d;
        img[pcir + 5] = 0x3d;
        img[pcir + 6] = 0x07;
        img[pcir + 7] = 0x00;
        diff -= img[pcir + 4] + img[pcir + 5] + img[pcir + 6] + img[pcir + 7];
        img[0x7ff0] += diff;
    }
}

static void *
p2_init(const device_t *info)
{
    p2_t   *p2   = calloc(1, sizeof(p2_t));

    p2->hold_tag = calloc(P2_HOLD_QUEUE, sizeof(uint32_t));
    p2->hold_val = calloc(P2_HOLD_QUEUE, sizeof(uint32_t));
    svga_t *svga = &p2->svga;

    p2->is_agp    = !!(info->flags & DEVICE_AGP);
    p2->vram_size = device_get_config_int("memory") << 20;
    p2->vram_mask = p2->vram_size - 1;

    {
        const char    *bios = device_get_config_bios("bios");
        const uint32_t size = device_get_bios_file_size(info, bios);

        p2->revision = device_get_bios_local(info, bios);
        rom_init(&p2->bios_rom, device_get_bios_file(info, bios, 0), 0xc0000, size, size - 1, 0, MEM_MAPPING_EXTERNAL);
    }
    if (p2->bios_rom.rom) {
        mem_mapping_set_handler(&p2->bios_rom.mapping, p2_exp_rom_readb, p2_exp_rom_readw, p2_exp_rom_readl,
                                NULL, NULL, NULL);
        mem_mapping_set_p(&p2->bios_rom.mapping, p2);
    }
    p2_elsa_id_block(p2);
    p2->tdlabs_id = device_get_config_int("chip_id");
    if (p2->tdlabs_id)
        p2_patch_bios_id(p2);
    mem_mapping_disable(&p2->bios_rom.mapping);

    video_inform_card(&p2->svga.timing, p2->is_agp ? &timing_p2_agp : &timing_p2_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    p2->core = !vgacore_legacy_forced();
    svga_init(info, svga, p2, p2->vram_size,
              p2->core ? NULL : p2_recalctimings,
              p2_in, p2_out,
              NULL,
              NULL);
    if (!p2->core)
        svga->dac_hwcursor_draw = p2_hwcursor_draw;
    svga->vsync_callback    = p2_vsync_callback;
    svga->line_callback     = p2_line_callback;
    svga->force_old_addr    = 1;
    svga->decode_mask       = p2->vram_mask;
    svga->vram_display_mask = p2->vram_mask;
    if (p2->core) {
        vgacore_t *c;

        /* Chain 4 packs, as the old path's force_old_addr has it. */
        vgacore_init(svga, VGACORE_PACKED_C4);
        c              = (vgacore_t *) svga->vgacore;
        c->clock_hz    = p2_core_clock;
        c->timing_hook = p2_core_timing;
        c->pointer     = p2_core_pointer;
        c->irq_hook    = p2_core_irq;
        c->card        = p2;
        p2->shown.frame = -1;
    }

    mem_mapping_add(&p2->ctrl_mapping, 0, 0,
                    p2_mmio_readb, p2_mmio_readw, p2_mmio_readl,
                    p2_mmio_writeb, p2_mmio_writew, p2_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, p2);
    mem_mapping_add(&p2->ap_mapping[0], 0, 0,
                    p2_ap0_readb, p2_ap0_readw, p2_ap0_readl,
                    p2_ap0_writeb, p2_ap0_writew, p2_ap0_writel,
                    NULL, MEM_MAPPING_EXTERNAL, p2);
    mem_mapping_add(&p2->ap_mapping[1], 0, 0,
                    p2_ap1_readb, p2_ap1_readw, p2_ap1_readl,
                    p2_ap1_writeb, p2_ap1_writew, p2_ap1_writel,
                    NULL, MEM_MAPPING_EXTERNAL, p2);
    mem_mapping_disable(&p2->ctrl_mapping);
    mem_mapping_disable(&p2->ap_mapping[0]);
    mem_mapping_disable(&p2->ap_mapping[1]);

#ifdef P2_GPU_HAVE_VULKAN
    if (device_get_config_int("gpu_raster")) {
        p2->gpu = p2_gpu_init(p2);
        if (p2->gpu) {
            svga->read   = p2_gpu_svga_readb;
            svga->readw  = p2_gpu_svga_readw;
            svga->readl  = p2_gpu_svga_readl;
            svga->write  = p2_gpu_svga_writeb;
            svga->writew = p2_gpu_svga_writew;
            svga->writel = p2_gpu_svga_writel;
            mem_mapping_set_handler(&svga->mapping, svga->read, svga->readw, svga->readl, svga->write, svga->writew, svga->writel);
        }
    }
#endif

    p2->i2c_ddc = i2c_gpio_init("ddc_permedia2");
    p2->ddc     = ddc_init(i2c_gpio_get_bus(p2->i2c_ddc));
    p2->i2c_vs  = i2c_gpio_init("i2c_permedia2_vs");

    /* A video in/out board: its decoder and encoder on the video streams'
       serial bus, as on the Voodoo3 3500 TV. The decoder feeds Stream A
       while it has a source; the encoder clocks Stream B in the standard
       the board was set for. Without one the bus is empty and both streams
       sit unclocked. */
    p2->vivo = device_get_config_int("vivo");
    timer_add(&p2->vsa.timer, p2_vsa_timer, p2, 0);
    timer_add(&p2->vsb.timer, p2_vsb_timer, p2, 0);
    if (p2->vivo) {
        p2->saa7114 = saa7114_init(i2c_gpio_get_bus(p2->i2c_vs), SAA7114_I2C_ADDR);
        p2->bt869   = bt868_init(i2c_gpio_get_bus(p2->i2c_vs), BT868_I2C_ADDR, BT868_ID_BT869);
        p2->vin     = vinput_init();
        if (p2->vin) {
            saa7114_set_source(p2->saa7114, p2->vin);
            p2->vsa.pal         = vinput_is_pal(p2->vin);
            p2->vsa.line_period = vinput_field_period(p2->vin) * 2.0 / (p2->vsa.pal ? 625.0 : 525.0);
        }
        p2->vsb.pal         = device_get_config_int("vin_standard");
        p2->vsb.line_period = p2->vsb.pal ? 64.0 : (1000000.0 / (525.0 * 30000.0 / 1001.0));
        p2->vsb.width       = P2_TV_WIDTH;
        p2->vsb.height      = p2->vsb.pal ? 288 : 240;
        p2->tv_frame        = calloc(P2_TV_WIDTH * P2_TV_HEIGHT, sizeof(uint32_t));
    }

    p2_init_pci_regs(p2);
    p2_reset_state(p2);

    io_sethandler(0x03c0, 0x0020, p2_in, NULL, NULL, p2_out, NULL, NULL, p2);
    if (p2->core)
        io_sethandler(0x03b0, 0x0010, p2_in, NULL, NULL, p2_out, NULL, NULL, p2);
    p2->pci_regs[PCI_REG_COMMAND] = PCI_COMMAND_IO | PCI_COMMAND_MEM;

    pci_add_card(p2->is_agp ? PCI_ADD_AGP : PCI_ADD_NORMAL, p2_pci_read, p2_pci_write, p2, &p2->pci_slot);

    p2_dbg = p2;
    debug_cmd_set_device_hook(p2_debug_hook);

    return p2;
}

static void
p2_reset(void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    P2_GPU_SYNC(p2);
    p2_init_pci_regs(p2);
    p2_reset_state(p2);
    p2->pci_regs[PCI_REG_COMMAND] = PCI_COMMAND_IO | PCI_COMMAND_MEM;
    p2_update_mappings(p2);
    mem_mapping_disable(&p2->bios_rom.mapping);
    p2->irq_state = 0;
    svga_recalctimings(&p2->svga);
}

static void
p2_close(void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    if (p2_dbg == p2) {
        debug_cmd_set_device_hook(NULL);
        p2_dbg = NULL;
    }
    timer_disable(&p2->vsa.timer);
    timer_disable(&p2->vsb.timer);
    if (p2->saa7114)
        saa7114_close(p2->saa7114);
    if (p2->bt869)
        bt868_close(p2->bt869);
    vinput_close(p2->vin);
    free(p2->tv_frame);
#ifdef P2_GPU_HAVE_VULKAN
    p2_gpu_close(p2); /* before svga_close frees VRAM */
#endif
    if (p2->core)
        vgacore_close(&p2->svga);
    svga_close(&p2->svga);
    ddc_close(p2->ddc);
    i2c_gpio_close(p2->i2c_ddc);
    i2c_gpio_close(p2->i2c_vs);
    free(p2->hold_tag);
    free(p2->hold_val);
    free(p2->snap);
    free(p2);
}

static void
p2_speed_changed(void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    svga_recalctimings(&p2->svga);
}

static void
p2_force_redraw(void *priv)
{
    p2_t *p2 = (p2_t *) priv;

    p2->svga.fullchange = p2->svga.monitor->mon_changeframecount;
    if (p2->core)
        vgacore_invalidate(&p2->svga);
}

static const device_config_t p2_pci_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Board (BIOS)",
        .type           = CONFIG_BIOS,
        .default_string = "stb_glyder_max2",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "STB GLyder MAX-2+ 1.50 (Permedia 2A)",
                .internal_name = "stb_glyder_max2",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x11,
                .size          = 65536,
                .flags         = 0,
                .files         = { P2_ROM_DIR "stbp2a.bin", "" }
            },
            {
                .name          = "ELSA WINNER 2000/Office 7.03.04",
                .internal_name = "elsa_winner2000_70304",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x01,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "w2o70304.pcn", "" }
            },
            {
                .name          = "ELSA WINNER 2000/Office 8.04.01 (Permedia 2A)",
                .internal_name = "elsa_winner2000_80401",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x11,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "w2o80401.pan", "" }
            },
            {
                .name          = "ELSA GLoria Synergy 7.03.04",
                .internal_name = "elsa_synergy_70304",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x01,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "syn70304.pcn", "" }
            },
            {
                .name          = "ELSA GLoria Synergy 8.04.01 (Permedia 2A)",
                .internal_name = "elsa_synergy_80401",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x11,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "syn80401.pan", "" }
            },
            {
                .name          = "ELSA GLoria Synergy 8.07.00 (Permedia 2A)",
                .internal_name = "elsa_synergy_80700",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x11,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "syn80700.pan", "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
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
        .name           = "chip_id",
        .description    = "PCI ID",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Texas Instruments (104C:3D07)", .value = 0 },
            { .description = "3Dlabs (3D3D:0007)",            .value = 1 },
            { .description = ""                                          }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "vivo",
        .description    = "Video in/out (TV out in the video input standard)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",                                     .value = 0 },
            { .description = "SAA7114 video decoder, Bt869 TV encoder", .value = 1 },
            { .description = ""                                                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gpu_raster",
        .description    = "Draw 3D on the host GPU (Vulkan)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    VINPUT_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t p2_agp_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Board (BIOS)",
        .type           = CONFIG_BIOS,
        .default_string = "stb_glyder_max2",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "STB GLyder MAX-2+ 1.50 (Permedia 2A)",
                .internal_name = "stb_glyder_max2",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x11,
                .size          = 65536,
                .flags         = 0,
                .files         = { P2_ROM_DIR "stbp2a.bin", "" }
            },
            {
                .name          = "ELSA WINNER 2000/Office 8.06.02",
                .internal_name = "elsa_winner2000_agp_80602",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x01,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "w2o80602.acn", "" }
            },
            {
                .name          = "ELSA WINNER 2000/Office 8.06.04 (Permedia 2A)",
                .internal_name = "elsa_winner2000_agp_80604",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x11,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "w2o80604.aan", "" }
            },
            {
                .name          = "ELSA GLoria Synergy 8.07.00",
                .internal_name = "elsa_synergy_agp_80700c",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x01,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "syn80700.acn", "" }
            },
            {
                .name          = "ELSA GLoria Synergy 8.07.00 (Permedia 2A)",
                .internal_name = "elsa_synergy_agp_80700a",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0x11,
                .size          = 32768,
                .flags         = 0,
                .files         = { P2_ROM_DIR "syn80700.aan", "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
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
        .name           = "chip_id",
        .description    = "PCI ID",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Texas Instruments (104C:3D07)", .value = 0 },
            { .description = "3Dlabs (3D3D:0007)",            .value = 1 },
            { .description = ""                                          }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "vivo",
        .description    = "Video in/out (TV out in the video input standard)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",                                     .value = 0 },
            { .description = "SAA7114 video decoder, Bt869 TV encoder", .value = 1 },
            { .description = ""                                                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gpu_raster",
        .description    = "Draw 3D on the host GPU (Vulkan)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    VINPUT_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t permedia2_stb_glyder_max2_pci_device = {
    .name          = "3Dlabs Permedia 2 PCI",
    .internal_name = "glyder_max2_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = p2_init,
    .close         = p2_close,
    .reset         = p2_reset,
    .available     = NULL,
    .speed_changed = p2_speed_changed,
    .force_redraw  = p2_force_redraw,
    .config        = p2_pci_config
};

const device_t permedia2_stb_glyder_max2_agp_device = {
    .name          = "3Dlabs Permedia 2 AGP",
    .internal_name = "glyder_max2_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = p2_init,
    .close         = p2_close,
    .reset         = p2_reset,
    .available     = NULL,
    .speed_changed = p2_speed_changed,
    .force_redraw  = p2_force_redraw,
    .config        = p2_agp_config
};
