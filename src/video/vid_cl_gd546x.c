/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Cirrus Logic Laguna family: CL-GD5464 (PCI, 1013:00D4) and
 *          CL-GD5465 (AGP or PCI, 1013:00D6). The CL-GD5462 (00D0) has no
 *          BIOS in hand and is not offered.
 *
 *          References: the CL-GD546X Hardware and Software Technical
 *          Reference Manuals (September 1996), the CL-GD5465 data book
 *          (May 1997), and the XFree86/Xorg "lg" driver.
 *
 *          The chip is a VGA core with a few Cirrus extensions (SR6/SR7,
 *          GR9-GRB, CR19-CR1E) and everything else in a 32 KB memory-mapped
 *          register space (BAR 0): the VGA CRTC/palette mirrors at 00h-AFh,
 *          the video pipeline (format, windows, hardware cursor, tiling) at
 *          B0h-FFh, the V-Port, the Rambus interface (200h-240h), DDC at 280h,
 *          a copy of PCI configuration space at 300h-3FFh and the 2D engine at
 *          400h-FFFh; 4000h-7FFFh is the 3D engine.
 *          Each half is four 4 KB apertures with no, word or dword byte swap.
 *          BAR 1 is the frame buffer: four 8 MB apertures with the same swaps.
 *          The 5465 swapped them: BAR 0 the frame buffer, BAR 1 the
 *          registers (its BIOS remaps BAR 1 into A0000h/B0000h itself). Its
 *          2D engine adds a clip rectangle (590h-597h, DRAWDEF bit 11) and
 *          keeps the tiling controls in TileCtrl (2C4h).
 *
 *          The engine's registers are double buffered: a blit latches them
 *          when it starts (bltp), as the Windows driver programs the next
 *          operation before it sends a host blit's data.
 *
 *          BEIGE_LAGUNA_LOG=1 logs MMIO writes below 400h, Rambus transactions
 *          and every blit; 2 also 2D/3D register writes and display list
 *          starts; 3 the clipped rows, display list instructions and 3D draws;
 *          4 register reads. debug_cmd "dev log N" changes it while running,
 *          "dev state" logs the display list engine and video registers.
 *
 *          Second stage: the prefetch unit runs display lists from host memory
 *          at once when a BRANCH/CALL reaches PF_INST_3D (the 5465 driver,
 *          CLGDD32.DLL, does DirectDraw through them: 2D blits through the
 *          COMMAND port 480h, resize BitBLTs, and retires lists by the
 *          sequence it leaves in PF_CTL_3D 15:8); the 3D engine draws the
 *          DRAW_POLY/LINE/POINT instructions (spans from the main slope,
 *          Gouraud, Z, tiled host textures, quadratic perspective, lighting,
 *          alpha); resize BitBLTs with format conversion (UYVY to RGB) and the
 *          chroma key; the CR11 vertical interrupt and the prefetch engine's
 *          on INTA#.
 *
 *          Third stage: the TLUT (TLUT_LOAD, 9Ch), texture filtering, the
 *          5465's 4:4:4:4 texels and texel alpha, dither/pattern/stipple from
 *          PATTERN_RAM, colour compares and pixel masks, CONTROL_MASK_3D,
 *          Z collision, host-memory colour/Z buffers, and Y_COUNT as both
 *          chips' drivers use it (Area 1: 10:0 + 1 lines).
 *
 *          Memory model: RDRAM is organised in 2 KB pages that the hardware
 *          maps as tiles (128x16 or 256x8 bytes) with bank interleave; the
 *          translation is transparent to the linear aperture, the 2D engine
 *          and the display, so the emulation keeps VRAM in the linear
 *          (logical) layout, twice the RDRAM in size (a partial last group
 *          of tile rows reaches past a linear RDRAM's end: see
 *          laguna_init()). Only the hardware cursor address is physical: it
 *          is translated back through the tiling formulas of the Xorg driver.
 *
 *          The BIOS sizes memory through the Rambus registers: emulated
 *          RDRAM devices (2 MB, 16 Mbit, 8 bits) answer DeviceId, Mode and
 *          DeviceType and the SIN/SOUT chain that lets the BIOS number them.
 *
 *          The 2D engine works in bytes: X coordinates written through the
 *          OPn_opRDRAM and BLTEXT registers are converted with the pixel size
 *          on write. Three operands (OP0 destination, OP1 source, OP2
 *          pattern/mask) from RDRAM, the operand SRAMs, the host (HOSTDATA)
 *          or a colour fill, monochrome expansion (LSB first), 8x8 patterns
 *          (PATOFF), ternary ROPs, BITMASK, colour and monochrome
 *          transparency, and results to RDRAM, the SRAMs or the host.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <wchar.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/dma.h>
#include <beige/debug_cmd.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/plat.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv_i2c.h>

#define LAGUNA_5462 0
#define LAGUNA_5464 1
#define LAGUNA_5465 2

#define LAGUNA_FLAG_PCI 0x100 /* a GD5465 on a PCI card */

#define ROM_GD5462_147A     "roms/video/laguna/Cirrus Logic GD5462 1.47a (Teknor TEK935).bin"
#define ROM_GD5464_163A     "roms/video/laguna/Cirrus Logic GD5464 1.63a.vbi"
#define ROM_GD5464_145A     "roms/video/laguna/Cirrus Logic GD5464 1.45a 5934-1.bin"
#define ROM_GD5464_WIZARD3D "roms/video/laguna/DSystems Wizard 3D (GD5464) 1.44a.vbi"
#define ROM_GD5465_170D     "roms/video/laguna/Cirrus Logic GD546x 1.70d.bin"
#define ROM_GD5465_CHAINTECH "roms/video/laguna/Chaintech (GD5465) 1.62c.vbi"
#define ROM_GD5465_PINE     "roms/video/laguna/PINE PT-5965 (GD5465) 1.71e.bin"
#define ROM_GD5465_IMAGEACCEL3 "roms/video/laguna/Cornerstone ImageAccel 3 (GD5465).bin"

/* VS_CONTROL (PCIFC) */
#define VSC_EXT_DISP (1u << 28)
#define VSC_MEM_CFG  (1u << 0)

/* Rambus device registers (REG_ADR[5:2]) */
#define RD_DEVTYPE 0
#define RD_DEVID   1
#define RD_DELAY   2
#define RD_MODE    3
#define RD_MANUF   9
#define RD_MODE_DE 0x02

/* BLTDEF operand sources */
#define OPS_SRAM       0
#define OPS_RDRAM      1
#define OPS_HOST       2
#define OPS_SRAM_MONO  4
#define OPS_RDRAM_MONO 5
#define OPS_HOST_MONO  6
#define OPS_FILL       7

#define LAGUNA_MAX_ROW 8192

typedef struct rdram_t {
    uint32_t reg[16];
} rdram_t;

typedef struct laguna_t {
    svga_t svga;

    rom_t         bios_rom;
    mem_mapping_t mmio_mapping;
    mem_mapping_t lfb_mapping;

    int     chip;
    int     agp;
    uint8_t pci_slot;
    uint8_t pci_regs[256];
    uint8_t revision;
    uint16_t device_id;

    uint32_t mmio_base;
    uint32_t lfb_base;
    uint32_t vram_size; /* the logical (linear) space, twice the RDRAM: see laguna_init() */
    uint32_t vram_mask;
    uint32_t phys_size; /* the RDRAM fitted */

    uint32_t vs_control;
    uint32_t vga_shadow;
    uint16_t subsys_vendor;
    uint16_t subsys_id;

    /* Raw storage for registers without side effects. */
    uint8_t mmio[0x8000];

    /* Video pipeline */
    uint8_t  pal_state;
    uint16_t format;
    uint16_t cursor_x;
    uint16_t cursor_y;
    uint16_t cursor_preset;
    uint16_t misc_ctrl;
    uint16_t cursor_addr;
    uint16_t dttc;
    uint16_t tile_ctrl65; /* 5465: 2C4h */
    uint8_t  bclk;
    uint16_t ssa;
    uint8_t  mbuf_ctrl;

    /* Cursor and border colours (Palette State bit 3) */
    uint8_t  extpal[16][3];
    uint32_t extpallook[16];
    int      ext_addr_w;
    int      ext_addr_r;
    int      ext_pos;
    uint8_t  ext_rgb[3];

    /* Cursor address translation cache */
    int      cursor_cache_valid;
    uint32_t cursor_cache_key[4];
    uint32_t cursor_line[64];

    /* Rambus */
    uint16_t rif_ctrl;
    uint16_t rac_ctrl;
    uint16_t rambus_trans;
    int      n_rdram;
    rdram_t  rdram[8];

    /* DDC */
    uint16_t serial;
    void    *i2c;
    void    *ddc;

    /* 2D engine: blt the registers as written, bltp a copy latched when a
       blit starts (the engine's registers are double buffered: drivers set
       up the next operation while the host data of a blit still comes). */
    struct laguna_blt_t {
        uint16_t control;
        uint8_t  offset_2d;
        uint8_t  timeout;
        uint8_t  tile_ctrl;
        uint32_t op_x[3]; /* bytes (colour) or bits (monochrome) */
        uint16_t op_y[3];
        uint16_t op_sram[3];
        uint16_t op_msram[3];
        uint16_t patoff;
        uint16_t drawdef;
        uint16_t bltdef;
        uint16_t monoqw;
        uint32_t fgcolor;
        uint32_t bgcolor;
        uint32_t bitmask;
        uint16_t clip_ul_x; /* 5465: 590h-597h, DRAWDEF bit 11 */
        uint16_t clip_ul_y;
        uint16_t clip_lr_x;
        uint16_t clip_lr_y;
        uint16_t ext_x; /* bytes */
        uint16_t ext_y;

        /* A blit waiting for host data */
        int      host_active;
        int      host_row;
        int      host_rows;
        int      host_dwords;  /* per row */
        int      host_fill;    /* dwords received for the current row */
        int      host_pattern; /* the host data is one 8x8 pattern, not rows */
        uint8_t  host_line[LAGUNA_MAX_ROW + 64];

        /* Host read queue (result to host) */
        uint32_t *rdq;
        int       rdq_size;
        int       rdq_count;
        int       rdq_pos;

        /* The blit's parameters, latched at start */
        int      bpp_bytes;
        int      wb;     /* width in bytes */
        int      wpix;   /* width in pixels */
        int      ydir;
        int      rop;
    } blt, bltp;

    uint8_t sram[3][128];
    int     stretch_last; /* STRETCH_CNTL written after LNCNTL */

    /* 3D register file (4000h-4FFFh) */
    uint8_t regs3d[0x1000];

    /* Interrupts: INTA# state, PF_STATUS_3D event latches. */
    uint8_t  irq_state;
    uint8_t  pf_irq;         /* the prefetch engine's interrupt (INTA#) */
    uint8_t  pf_status_irq;  /* PF_STATUS_3D bit 14, cleared by a read */
    uint8_t  z_compare_flag; /* PF_STATUS_3D bit 4 */

    /* Prefetch unit / execution engine */
    int      pf_mode;
    int      pf_running;
    uint32_t pf_pc;
    uint32_t pf_ret;
    int      pf_cflag;
    uint32_t pf_wait;
    uint32_t pf_int_en;

    /* HOST_3D_DATA_PORT instruction assembly */
    uint32_t hp_inst;
    int      hp_have;
    int      hp_need;
    uint32_t hp_params[64];
    uint8_t  line_cmp_flag;  /* PF_STATUS_3D bit 2 */
    uint8_t  mbuf_pending;   /* PF_STATUS_3D bit 3: a display buffer switch armed */
    uint8_t  mbuf_vs_read;   /* bit 6 (VSYNC) read since the retrace began: reads 0 until the next */
    uint8_t  mbuf_bsd_wait;  /* frames left before another buffer switch (Buffer Switch Delay, bits 5:4) */

    /* 3D texture cache */
    int      tex_valid;
    uint32_t tex_key[4];
    uint8_t *tex_cache; /* LAGUNA_TEX_CACHE bytes */
    uint32_t tex_lo;    /* the RDRAM lines the cached map came from */
    uint32_t tex_hi;
    int      tex_host;  /* the cached map came from host memory */

    uint32_t tlut[256]; /* texture lookup table, loaded through TLUT_LOAD (9Ch) */
    uint32_t tlut_loads;     /* TLUT_LOAD writes, for `dev state` */
    uint32_t tex_prims[16];  /* textured primitives by TX_CTL0_3D texel mode, for `dev state` */
    uint32_t tex_prims_tlut; /* of those, with Texel_Lookup_En */
    uint8_t  zc_status; /* STATUS0_3D bit 0, cleared by a read */
    uint32_t tex_gen;   /* texture cache loads, for the GPU lane's copies */
    uint32_t tlut_gen;  /* TLUT_LOAD writes, likewise */

    /* the GPU lane's batch (NULL without the "gpu_raster" option) */
    struct laguna_b3_t *b3;
    int                 b3rec; /* the primitive being set up goes into the batch */

    /* 5465 video windows (MMIO 8000h-8FFFh: window n at 8000h + n * 100h) */
    uint32_t mmio_mask; /* 7FFFh, or FFFFh on the 5465 (a 64 KB register BAR) */
    uint8_t  vwregs[0x1000];
    uint8_t  vw_pending; /* windows with a register load (80E4h bit 0) waiting for vertical blank */

    /* 5462/5464 auto-BitBLTs (RESIZEA-C_opRDRAM 408h/40Ch/410h, windows 1-3) */
    uint8_t  ab_armed;   /* bit n: window n + 1 armed (RESIZE bit 30), waiting for its safe time */
    uint32_t ab_count;   /* auto-BitBLTs run, for `dev state` */
    uint8_t  ab_vport;   /* window 2 armed by a captured field (RESIZEB ARM clear) */
    uint8_t  ab_vport_y; /* that field's header line offset: an even field takes RESIZEB Y + 1 */

    /* 5464 V-Port capture (100h-118h) from Beige's video input */
    vinput_t  *vin;
    void      *decoder; /* Beige: an SAA711x on the I2C pins (option vin_decoder) */
    pc_timer_t vin_timer;
    uint8_t    vp_buffer;   /* the buffer the next field goes to */
    uint8_t    vp_status;   /* 110h bits 11:10 as read: odd field, buffer of the last field */
    uint8_t    vp_ext_irq;  /* 110h bit 17, the external VSYNC latch */
    uint64_t   vp_vsync_end;
    uint8_t    vp_frame_odd; /* interlaced capture: an odd field has started the frame */

    /* Signature generator (SR18-SR1A) */
    uint8_t  sg_state;  /* 0 idle, 1 waiting for VSYNC, 2 accumulating */
    uint16_t sg_sig;

    /* Beige: the new VGA core (vid_vga_core.c), unless Preferences > Cores asks for the old one */
    int        core;
    int        core_frame; /* the frame the cursor below was taken over in */
    int        core_irq;   /* the core's vertical retrace interrupt is out */
    int        core_fmt;   /* the format register's YUV 4:2:2 (1) or AccuPak (2): drawn by the pointer hook */
    hwcursor_t core_cur;   /* the cursor as this frame shows it */
    uint32_t   core_start_held; /* CR1A bit 1: the start address as the last CR0D write left it */
} laguna_t;

#define LAGUNA_TEX_CACHE (1 << 20)

static void laguna_3d_sync(laguna_t *dev);

static video_timings_t timing_laguna_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_laguna_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 20, .read_w = 20, .read_l = 35 };

static int laguna_log_count = 0;
static int laguna_pix_line = -1; /* debug_cmd "dev pix x y": log how one pixel is displayed */
static int laguna_pix_x    = 0;
static int laguna_pix3d_x  = -1; /* debug_cmd "dev pix3d x y": log the 3D pixels drawn there */
static int laguna_pix3d_y  = -1;
static int laguna_log_level = -1;

static void
laguna_log(const char *fmt, ...)
{
    va_list    ap;

    if (laguna_log_level < 0)
        laguna_log_level = getenv("BEIGE_LAGUNA_LOG") ? atoi(getenv("BEIGE_LAGUNA_LOG")) : 0;
    if (!laguna_log_level || (laguna_log_count > 400000))
        return;
    laguna_log_count++;

    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);
}

static void laguna_recalc_mapping(laguna_t *dev);
static void laguna_blt_start(laguna_t *dev, int byte_extent);
static void laguna_hostdata_write(laguna_t *dev, uint32_t val);

/* ------------------------------------------------------------------------ */
/* Helpers                                                                  */
/* ------------------------------------------------------------------------ */

static inline int
laguna_bpp_bytes(const laguna_t *dev)
{
    return ((dev->blt.control >> 13) & 3) + 1;
}

static uint32_t laguna_pitch(const laguna_t *dev);

/* Whether a logical address past the RDRAM's linear end is in the partial
   last group of tile rows (see laguna_init()): the first tiles across of
   that group, which a real card has. */
static int
laguna_partial_ok(const laguna_t *dev, uint32_t a)
{
    int tiled = !!(((dev->chip == LAGUNA_5465) ? dev->tile_ctrl65 : dev->dttc) & 0x80);
    uint32_t tw, th, tpl, nil, per, y, yt0;

    if (!tiled)
        return 0;
    tw  = (dev->blt.control & 0x0800) ? 256 : 128;
    th  = 2048 / tw;
    tpl = dev->blt.tile_ctrl & 0x3f;
    nil = 1 << ((dev->blt.tile_ctrl >> 6) & 3);
    if (!tpl)
        return 0;
    if (nil > 4)
        nil = 4;
    per = (dev->phys_size >> 11) / nil; /* tile numbers (5464) or pages (5465) per bank */
    yt0 = (per / tpl) * nil;            /* the first tile row of the partial group */
    y   = a / (tpl * tw);
    return ((y / th) >= yt0) && ((y / th) < (yt0 + nil)) && (((a % (tpl * tw)) / tw) < (per % tpl));
}

/* A logical address to the emulation's VRAM: the linear layout up to the
   RDRAM's size, the partial last tile-row group's tiles past it, and
   anything else past it wrapped, as before. */
static inline uint32_t
laguna_va(const laguna_t *dev, uint32_t a)
{
    a &= dev->vram_mask;
    if ((a >= dev->phys_size) && !laguna_partial_ok(dev, a))
        a -= dev->phys_size;
    return a;
}

/* The 2D engine's line pitch in bytes: tiles per line times the tile width. */
static uint32_t
laguna_pitch(const laguna_t *dev)
{
    uint32_t tpl = dev->blt.tile_ctrl & 0x3f;
    uint32_t tw  = (dev->blt.control & 0x0800) ? 256 : 128;

    if (!tpl)
        tpl = 8;
    return tpl * tw;
}

static inline uint32_t
laguna_lin(const laguna_t *dev, uint32_t xbytes, uint32_t y)
{
    return laguna_va(dev, (y + (dev->blt.offset_2d << 4)) * laguna_pitch(dev) + xbytes);
}

static inline uint16_t
laguna_r16(laguna_t *dev, int reg)
{
    return dev->mmio[reg & 0x7ffe] | (dev->mmio[(reg & 0x7ffe) + 1] << 8);
}

static inline void
laguna_s16(laguna_t *dev, int reg, uint16_t val)
{
    dev->mmio[reg & 0x7ffe]       = val;
    dev->mmio[(reg & 0x7ffe) + 1] = val >> 8;
}

static inline void
laguna_mark(laguna_t *dev, uint32_t addr)
{
    dev->svga.changedvram[(addr & dev->vram_mask) >> 12] = dev->svga.monitor->mon_changeframecount;
    if (dev->core)
        vgacore_mark(&dev->svga, addr & dev->vram_mask);
    if ((addr >= dev->tex_lo) && (addr < dev->tex_hi))
        dev->tex_valid = 0; /* the cached texture map was written */
}

/* A register of the card's own that changes the display: on the new core
   the beam's line so far is drawn the old way first. */
static void
laguna_recalc(laguna_t *dev)
{
    if (dev->core)
        vgacore_catch_up(&dev->svga);
    svga_recalctimings(&dev->svga);
}

/* ------------------------------------------------------------------------ */
/* Hardware cursor                                                          */
/* ------------------------------------------------------------------------ */

/* The physical (RIF) address of a tile, from the Xorg driver's formulas. */
static uint32_t
laguna_tile_phys(const laguna_t *dev, uint32_t xt, uint32_t yt, uint32_t tpl, uint32_t nil)
{
    if (dev->chip == LAGUNA_5465) {
        uint32_t page = (yt / nil) * tpl + xt;
        uint32_t bank = ((xt + yt) % nil) + page / (512 * nil);

        page &= 0x1ff;
        return bank * 0x100000 + page * 2048;
    } else {
        uint32_t bank   = ((xt % nil) + (yt % nil)) % nil;
        uint32_t tileno = (yt / nil) * tpl + xt;

        return (tileno * nil + bank) * 2048;
    }
}

static void
laguna_cursor_update_lines(laguna_t *dev)
{
    uint32_t phys  = (dev->cursor_addr & 0x7ffc) << 8;
    /* The 5465 keeps the tiling controls in TileCtrl (2C4h); its DTTC
       counts 128-byte fetches. */
    int      tiled = !!(((dev->chip == LAGUNA_5465) ? dev->tile_ctrl65 : dev->dttc) & 0x80);
    uint32_t key[4];

    key[0] = phys;
    key[1] = dev->dttc | (dev->tile_ctrl65 << 16);
    key[2] = dev->blt.tile_ctrl;
    key[3] = dev->blt.control & 0x1800;
    if (dev->cursor_cache_valid && !memcmp(key, dev->cursor_cache_key, sizeof(key)))
        return;
    memcpy(dev->cursor_cache_key, key, sizeof(key));
    dev->cursor_cache_valid = 1;

    if (!tiled) {
        for (int l = 0; l < 64; l++)
            dev->cursor_line[l] = (phys + l * 16) & dev->vram_mask;
        return;
    }

    uint32_t tw    = (dev->blt.control & 0x0800) ? 256 : 128;
    uint32_t th    = 2048 / tw;
    uint32_t tpl   = dev->blt.tile_ctrl & 0x3f;
    uint32_t nil   = 1 << ((dev->blt.tile_ctrl >> 6) & 3);
    uint32_t pitch = tpl * tw;
    uint32_t page  = phys & ~2047;
    int      found = 0;
    uint32_t tx = 0, ty = 0;

    if (!tpl)
        tpl = 1;
    if (nil > 4)
        nil = 4;

    uint32_t rows = (dev->vram_size / (tpl * 2048)) + 2;
    for (uint32_t yt = 0; (yt < rows) && !found; yt++) {
        for (uint32_t xt = 0; xt < tpl; xt++) {
            if (laguna_tile_phys(dev, xt, yt, tpl, nil) == page) {
                tx    = xt;
                ty    = yt;
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        laguna_log("Laguna: cursor address %06x matches no tile\n", phys);
        tx = (phys / 2048) % tpl;
        ty = (phys / 2048) / tpl;
    }

    for (int l = 0; l < 64; l++) {
        uint32_t off = (phys & 2047) + l * 16;
        uint32_t row = (off / tw) & (th - 1);
        uint32_t col = off % tw;

        dev->cursor_line[l] = ((ty * th + row) * pitch + tx * tw + col) & dev->vram_mask;
    }
}

static void
laguna_update_cursor(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    svga->hwcursor.ena       = (dev->misc_ctrl & 1) && (dev->vs_control & VSC_EXT_DISP);
    svga->hwcursor.x         = dev->cursor_x & 0xfff;
    svga->hwcursor.y         = dev->cursor_y & 0xfff;
    svga->hwcursor.xoff      = (dev->cursor_preset >> 8) & 0x7f;
    svga->hwcursor.yoff      = dev->cursor_preset & 0x7f;
    svga->hwcursor.cur_xsize = 64;
    svga->hwcursor.cur_ysize = 64;
    if (svga->hwcursor.yoff >= 64)
        svga->hwcursor.ena = 0;
    svga->hwcursor.addr = svga->hwcursor.yoff; /* the cursor line being drawn */
}

static void
laguna_hwcursor_draw(svga_t *svga, int displine)
{
    laguna_t *dev = (laguna_t *) svga->priv;
    int       l   = svga->hwcursor_latch.addr;
    uint32_t  base;
    uint32_t *p;
    uint32_t  c0;
    uint32_t  c1;
    int       x;

    svga->hwcursor_latch.addr++;
    if ((l < 0) || (l >= 64))
        return;

    laguna_cursor_update_lines(dev);
    base = dev->cursor_line[l];
    c0   = dev->extpallook[0x00];
    c1   = dev->extpallook[0x0f];
    p    = svga->monitor->target_buffer->line[displine];
    x    = svga->hwcursor_latch.x + svga->x_add;

    for (int ix = svga->hwcursor_latch.xoff; ix < 64; ix++, x++) {
        uint8_t p0 = svga->vram[laguna_va(dev, base + (ix >> 3))];
        uint8_t p1 = svga->vram[laguna_va(dev, base + 8 + (ix >> 3))];
        int     b0 = (p0 >> (ix & 7)) & 1;
        int     b1 = (p1 >> (ix & 7)) & 1;

        if (x < 0)
            continue;
        if (x >= 2048)
            break;

        switch ((b1 << 1) | b0) {
            case 1:
                p[x] ^= 0xffffff;
                break;
            case 2:
                p[x] = c0;
                break;
            case 3:
                p[x] = c1;
                break;
            default:
                break;
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Display                                                                  */
/* ------------------------------------------------------------------------ */

static void
laguna_recalc_banking(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    /* GRB bit 5: 16 KB offset granularity, as on the CL-GD543x (not in the
       Laguna manual, but its BIOS's VBE 4F05h sets it and writes the bank
       times four). */
    int shift = (svga->gdcreg[0x0b] & 0x20) ? 14 : 12;

    svga->extra_banks[0] = svga->gdcreg[0x09] << shift;
    if (svga->gdcreg[0x0b] & 0x01)
        svga->extra_banks[1] = svga->gdcreg[0x0a] << shift;
    else
        svga->extra_banks[1] = svga->extra_banks[0] + 0x8000;

    if (svga->seqregs[0x07] & 0x01) {
        svga->write_bank = svga->read_bank = 0;
    } else {
        svga->write_bank = svga->read_bank = svga->extra_banks[0];
    }
}

/* ------------------------------------------------------------------------ */
/* Interrupts and vertical events                                           */
/* ------------------------------------------------------------------------ */

/* INTA#: the VGA vertical interrupt (CR11 bits 4/5, pending in 3C2h bit 7),
   and the prefetch engine's (PF_CTL_3D bit 2, see the 3D engine). */
static void
laguna_update_irq(laguna_t *dev)
{
    int irq;

    /* V-Port Mode bit 19: the external (decoder) VSYNC latch drives INTA#
       instead of the CRTC's vertical interrupt (HRM 6.10) */
    if (dev->mmio[0x112] & 0x08)
        irq = dev->vp_ext_irq || dev->pf_irq;
    else
        irq = (dev->core ? dev->core_irq : svga_vert_int_active(&dev->svga)) || dev->pf_irq;

    if (irq)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

static void
laguna_vert_int_update(svga_t *svga)
{
    laguna_update_irq((laguna_t *) svga->priv);
}

static void laguna_autoblt_poll(laguna_t *dev, int line);
static void laguna_sg_write(laguna_t *dev, uint8_t val);
static void laguna_sg_line(laguna_t *dev, uint32_t memaddr, const uint32_t *p);

/* The start of vertical blanking: a display buffer switch armed through the
   secondary start address takes effect, unless the Buffer Switch Delay (148h
   bits 5:4, frames after a switch before the next) still holds it. */
static void
laguna_vblank_start(svga_t *svga)
{
    laguna_3d_sync((laguna_t *) svga->priv);
    laguna_t *dev = (laguna_t *) svga->priv;

    dev->mbuf_vs_read = 0;
    if (dev->mbuf_bsd_wait)
        dev->mbuf_bsd_wait--;
    else if (dev->mbuf_pending) {
        dev->mbuf_pending = 0;
        dev->mbuf_ctrl &= ~0x01;
        dev->mbuf_bsd_wait = (dev->mbuf_ctrl >> 4) & 3;
        laguna_recalc(dev);
    }
    /* video window register loads complete at vertical blank; while a
       window is on every line is drawn again (its source changes) */
    for (int w = 0; w < 8; w++) {
        if (dev->vw_pending & (1 << w))
            dev->vwregs[(w << 8) + 0xe4] &= ~0x01;
        if (dev->vwregs[(w << 8) + 0xe4] & 0x02)
            svga->fullchange = svga->monitor->mon_changeframecount;
    }
    dev->vw_pending = 0;
    /* the lines of vertical blank render nothing: their auto-BitBLT safe
       times are looked at here */
    laguna_autoblt_poll(dev, svga->dispend);
}

static void laguna_pf_crt_event(laguna_t *dev, uint32_t ev);

/* Vertical sync: the CRT events of the display list engine. */
static void
laguna_vsync(svga_t *svga)
{
    laguna_t *dev = (laguna_t *) svga->priv;

    dev->line_cmp_flag = 0;
    laguna_pf_crt_event(dev, 0x0b);

    /* the signature generator runs from one VSYNC to the next */
    if (dev->sg_state == 1) {
        dev->sg_state = 2;
        dev->sg_sig   = 0;
    } else if (dev->sg_state == 2) {
        dev->sg_state             = 0;
        svga->seqregs[0x18]      &= ~0x01;
        svga->seqregs[0x19]       = dev->sg_sig & 0xff;
        svga->seqregs[0x1a]       = dev->sg_sig >> 8;
    }
}

/* The YUV graphics formats of the format register (C0h 11:9, HRM 5.5):
   YUV 4:2:2 at 16 bpp (byte order U Y0 V Y1, as the 5465's resize BitBLTs
   and video window take it -- inferred for the display) and AccuPak at 8 bpp
   (four pixels a dword: Y0-Y3 5 bits each in 16:12, 21:17, 26:22, 31:27,
   U in 11:6, V in 5:0, excess 128 -- the CL-GD5446's definition, which the
   Laguna's manual names without spelling out). */
static inline int laguna_clamp255(int v);

static inline uint32_t
laguna_yuv_rgb(int y, int u, int v)
{
    y = (298 * (y - 16)) >> 8;
    u -= 128;
    v -= 128;
    return (laguna_clamp255(y + ((409 * v) >> 8)) << 16) | (laguna_clamp255(y - ((100 * u + 208 * v) >> 8)) << 8) |
           laguna_clamp255(y + ((516 * u) >> 8));
}

static void
laguna_render_yuv422(svga_t *svga)
{
    uint32_t *p;
    uint32_t  m = svga->vram_display_mask;

    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;
    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    for (int x = 0; x <= svga->hdisp; x += 2) {
        const uint8_t *s = &svga->vram[(svga->memaddr + (x << 1)) & m & ~3];

        p[x]     = laguna_yuv_rgb(s[1], s[0], s[2]);
        p[x + 1] = laguna_yuv_rgb(s[3], s[0], s[2]);
    }
    svga->memaddr = (svga->memaddr + (svga->hdisp << 1)) & m;
}

static void
laguna_render_accupak(svga_t *svga)
{
    uint32_t *p;
    uint32_t  m = svga->vram_display_mask;

    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;
    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    for (int x = 0; x <= svga->hdisp; x += 4) {
        uint32_t pk = *(uint32_t *) &svga->vram[(svga->memaddr + x) & m & ~3];
        int      u  = (pk >> 4) & 0xfc;
        int      v  = (pk << 2) & 0xfc;

        for (int c = 0; c < 4; c++)
            p[x + c] = laguna_yuv_rgb(((pk >> (12 + 5 * c)) & 0x1f) << 3, u, v);
    }
    svga->memaddr = (svga->memaddr + svga->hdisp) & m;
}

static void
laguna_recalctimings(svga_t *svga)
{
    laguna_t *dev      = (laguna_t *) svga->priv;
    int       graphics = (svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1);
    int       clocksel = (svga->miscout >> 2) & 3;
    int       n;
    int       d;
    double    freq;

    if (svga->crtc[0x1e] & 0x80)
        svga->htotal += 0x100;
    if (svga->crtc[0x1e] & 0x40)
        svga->hdisp += 0x100 * svga->dots_per_clock;
    if (svga->crtc[0x1e] & 0x20)
        svga->hblankstart += 0x100;
    if (svga->crtc[0x1e] & 0x08)
        svga->vtotal += 0x400;
    if (svga->crtc[0x1e] & 0x04)
        svga->dispend += 0x400;
    if (svga->crtc[0x1e] & 0x02)
        svga->vblankstart += 0x400;
    if (svga->crtc[0x1e] & 0x01)
        svga->vsyncstart += 0x400;

    if (svga->crtc[0x1b] & 0xa0) {
        svga->hblank_end_val  = (svga->crtc[3] & 0x1f) | ((svga->crtc[5] & 0x80) ? 0x20 : 0x00) |
                                (((svga->crtc[0x1a] >> 4) & 3) << 6);
        svga->hblank_end_mask = 0xff;
        if (svga->crtc[0x1b] & 0x20) {
            /* CR1B bit 5: the DAC blanks on display enable; the blank
               registers are left to the window logic (the BIOS's 1024x768
               values end the blank past the horizontal total). */
            svga->hblankstart    = svga->crtc[1];
            svga->hblank_end_val = svga->htotal - 1;
            svga->monitor->mon_overscan_y = 0;
            svga->monitor->mon_overscan_x = 0;
            svga->vblankstart             = svga->dispend;
        }
    }

    svga->interlace = graphics ? (svga->crtc[0x1a] & 0x01) : 0;
    /* CR1A bits 3-2: static HSYNC, VSYNC (TRM65 4.2); either powers the DAC down. */
    svga->dpms = !!(svga->crtc[0x1a] & 0x0c);

    svga->rowoffset = svga->crtc[0x13] | ((svga->crtc[0x1b] & 0x10) << 4) | ((svga->crtc[0x1d] & 0x01) << 9);

    svga->memaddr_latch = ((svga->crtc[0x0c] << 8) | svga->crtc[0x0d]) | ((svga->crtc[0x1b] & 0x01) << 16) |
                          ((svga->crtc[0x1b] & 0x0c) << 15) | ((svga->crtc[0x1d] & 0x18) << 16);
    svga->memaddr_latch += (svga->crtc[8] & 0x60) >> 5;
    /* The secondary start address counts 1 KB (256 dwords): Windows 98's
       cirruslg.drv writes 0D98h for a back buffer at 366000h, Cirrus 1.71's
       0D70h for one at 35C000h. */
    if ((dev->chip != LAGUNA_5462) && (dev->mbuf_ctrl & 0x02))
        svga->memaddr_latch = (uint32_t) dev->ssa << 8;

    n = svga->seqregs[0x1b + clocksel] & 0x7f;
    d = (svga->seqregs[0x0b + clocksel] >> 1) & 0x7f;
    if (n && d) {
        freq = 14318180.0 * (double) n / (double) d;
        if (svga->seqregs[0x0b + clocksel] & 1)
            freq /= 2.0;
        if ((dev->vs_control & VSC_EXT_DISP) && (dev->format & 0x4000))
            freq *= 2.0;
        svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;
    }

    svga->vram_display_mask = (svga->crtc[0x1b] & 0x02) ? dev->vram_mask : 0x3ffff;

    /* The pixel format register drives the display in the extended display
       modes, and in the 256-colour shift mode whenever it names more than
       8 bpp: the BIOS's banked VBE hi-colour modes leave EXT_DISP clear
       (16 bpp with GR5 bit 6, 24 bpp with SR7 bit 0). */
    int use_format = (dev->vs_control & VSC_EXT_DISP) ||
                     (((svga->gdcreg[5] & 0x40) || (svga->seqregs[0x07] & 0x01)) && (((dev->format >> 12) & 3) != 0));

    /* In the extended display modes the pixels go from the display FIFO
       through the format register to the palette: the VGA attribute
       controller (blink, plane enables) and the CRTC's address substitution
       are bypassed (inferred: NT4's cl546x miniport sets its modes leaving
       the text mode's AR10 = 0Ch, blink on, and the generic paletted
       renderer then XORed 88h into every 8 bpp pixel -- its desktop showed
       palette entry 8Eh for 06h). */
    svga->native_crtc = !!(dev->vs_control & VSC_EXT_DISP);

    if (graphics && !svga->scrblank && svga->attr_palette_enable) {
        if (use_format) {
            int depth = (dev->format >> 12) & 3;
            int fmt   = (dev->format >> 9) & 7;

            svga->vram_display_mask = dev->vram_mask;
            switch (depth) {
                case 0:
                    svga->bpp    = 8;
                    svga->map8   = (fmt == 1) ? video_8togs : svga->pallook;
                    svga->render = (fmt == 4) ? laguna_render_accupak : svga_render_8bpp_highres;
                    break;
                case 1:
                    if (fmt == 3) {
                        svga->bpp    = 15;
                        svga->render = svga_render_15bpp_highres;
                    } else if (fmt == 5) {
                        svga->bpp    = 16;
                        svga->render = laguna_render_yuv422;
                    } else {
                        svga->bpp    = 16;
                        svga->render = svga_render_16bpp_highres;
                    }
                    break;
                case 2:
                    svga->bpp    = 24;
                    svga->render = svga_render_24bpp_highres;
                    break;
                default:
                    svga->bpp    = 32;
                    svga->render = svga_render_32bpp_highres;
                    break;
            }
            /* The 8 bit palette: the gamma bit in 8 bpp palettized mode. */
            svga_set_ramdac_type(svga, ((depth == 0) && (dev->format & 0x0100)) ? RAMDAC_8BIT : RAMDAC_6BIT);

            /* Tiled display: the pitch is the tile row. */
            if (((dev->chip == LAGUNA_5465) ? dev->tile_ctrl65 : dev->dttc) & 0x80) {
                uint32_t pitch;

                if (dev->chip == LAGUNA_5465)
                    pitch = ((dev->tile_ctrl65 >> 8) & 0x3f) * ((dev->tile_ctrl65 & 0x40) ? 256 : 128);
                else
                    pitch = ((dev->dttc >> 8) & 0x3f) * ((dev->dttc & 0x40) ? 256 : 128);
                if (pitch)
                    svga->rowoffset = pitch >> 3;
            }
        } else if ((svga->seqregs[0x07] & 0x01) || (svga->gdcreg[5] & 0x40)) {
            /* Also the VGA's own 256-colour modes: the generic code chose
               their renderer from svga->bpp, which still held the last
               extended depth (Windows 95's shutdown screen, 320x400 set by
               LOGO.SYS after Cirrus's 1.30 driver ran True Color, was drawn
               as 24 bpp: three narrow copies in coloured dots). */
            svga->bpp  = 8;
            svga->map8 = svga->pallook;
            if (svga->lowres)
                svga->render = svga_render_8bpp_lowres;
            else
                svga->render = svga_render_8bpp_highres;
            svga_set_ramdac_type(svga, RAMDAC_6BIT);
        } else {
            svga->bpp = 8;
            svga_set_ramdac_type(svga, RAMDAC_6BIT);
        }
    }
}

static inline uint32_t laguna_vw32(const laguna_t *dev, int w, int r);
static void            laguna_overlays(laguna_t *dev, uint32_t memaddr, uint32_t *p, int line, int poll);
static inline uint32_t laguna_vw16(const laguna_t *dev, int w, int r);

/* ------------------------------------------------------------------------ */
/* The new VGA core (vid_vga_core.c)                                        */
/* ------------------------------------------------------------------------ */

/* The format register drives the display: in the extended display modes,
   and in the 256-colour shift mode when it names more than 8 bpp (the BIOS's
   banked VBE hi-colour modes). */
static int
laguna_use_format(const laguna_t *dev)
{
    const svga_t *svga = &dev->svga;

    return (dev->vs_control & VSC_EXT_DISP) ||
           (((svga->gdcreg[5] & 0x40) || (svga->seqregs[0x07] & 0x01)) && (((dev->format >> 12) & 3) != 0));
}

/* VCLK from SR0B-0E (denominator, bit 0 a divide by 2) and SR1B-1E
   (numerator) for Misc Output bits 3:2. The 5462/5464 double it with format
   bit 14 in the extended display modes; on the 5465 format 15:14 is a
   postscale (/1, /2, /4, /8: TRM65 C0h). */
static double
laguna_core_clock(svga_t *svga, int sel)
{
    const laguna_t *dev = (laguna_t *) svga->priv;
    const int       n   = svga->seqregs[0x1b + sel] & 0x7f;
    const int       d   = (svga->seqregs[0x0b + sel] >> 1) & 0x7f;
    double          hz;

    if (!n || !d)
        return sel ? 28322000.0 : 25175000.0;
    hz = 14318180.0 * (double) n / (double) d;
    if (svga->seqregs[0x0b + sel] & 1)
        hz /= 2.0;
    if (dev->vs_control & VSC_EXT_DISP) {
        if (dev->chip == LAGUNA_5465)
            hz /= (double) (1 << ((dev->format >> 14) & 3));
        else if (dev->format & 0x4000)
            hz *= 2.0;
    }
    return hz;
}

/* The CRTC start address: CR0C/CR0D and CR1B bits 0, 3:2, CR1D bits 4:3
   (bits 16, 18:17, 20:19). CR1A bit 1: a new start address waits for a
   write to CR0D, its last part (the core takes CR0C/CR0D at each vertical
   sync, so it is given what those lack). */
static uint32_t
laguna_core_start(laguna_t *dev, int last)
{
    svga_t        *svga = &dev->svga;
    const uint8_t *cr   = svga->crtc;
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    uint32_t       hi   = ((uint32_t) (cr[0x1b] & 0x01) << 16) | ((uint32_t) (cr[0x1b] & 0x0c) << 15) |
                          ((uint32_t) (cr[0x1d] & 0x18) << 16);
    uint32_t       ma   = hi | ((uint32_t) cr[0x0c] << 8) | cr[0x0d];

    if (last || !(cr[0x1a] & 0x02))
        dev->core_start_held = ma;
    if (c) {
        c->ext.start_hi  = hi;
        c->ext.start_add = (int) dev->core_start_held - (int) ma;
    }
    return dev->core_start_held;
}

static void
laguna_core_timing(svga_t *svga)
{
    laguna_t      *dev  = (laguna_t *) svga->priv;
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    const uint8_t *cr   = svga->crtc;
    const uint8_t  cr1a = cr[0x1a];
    const uint8_t  cr1b = cr[0x1b];
    const uint8_t  cr1e = cr[0x1e];
    const int      gfx  = (svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1);
    const int      vmul = (cr[0x17] & 0x04) ? 2 : 1;
    uint32_t       start;

    /* CR1A bits 3-2: static HSYNC, VSYNC (TRM65 4.2); either powers the DAC down. */
    svga->dpms = !!(cr1a & 0x0c);

    /* CR1E: bit 8 of the horizontal counts (total 7, display end 6, blank
       start 5, sync start 4) and bit 10 of the vertical ones (total 3,
       display end 2, blank start 1, sync start 0). */
    if (cr1e & 0x80)
        c->htotal += 0x100;
    if (cr1e & 0x40)
        c->hdispend += 0x100;
    if (cr1e & 0x20)
        c->hblank_start += 0x100;
    if (cr1e & 0x10)
        c->hsync_start += 0x100;
    if (cr1e & 0x08)
        c->vtotal += 0x400 * vmul;
    if (cr1e & 0x04)
        c->vdispend += 0x400 * vmul;
    if (cr1e & 0x02)
        c->vblank_start += 0x400 * vmul;
    if (cr1e & 0x01)
        c->vsync_start += 0x400 * vmul;

    /* The memory: SR07 bit 0 packed pixels; CR1B bit 1 more than 256 KB
       (clear: a 16-bit character counter). */
    if (svga->seqregs[0x07] & 0x01) {
        c->flags |= VGACORE_PACKED_C4;
        if (!(cr1b & 0x02))
            c->ext.ma_mask = 0xffff;
    } else {
        c->flags &= ~VGACORE_PACKED_C4;
        if (cr1b & 0x02)
            c->ext.c4_a16 = 1;
        else
            c->ext.mem_256k = 1;
    }
    c->ext.row_hi = ((cr1b & 0x10) << 4) | ((cr[0x1d] & 0x01) << 9);
    start         = laguna_core_start(dev, 0);

    /* Blanking. CR1B bit 5: by display enable (no border); else CR1B bit 7
       (or 5) adds CR1A 5:4 and 7:6 to the blanking ends. */
    if (cr1b & 0x20) {
        c->ext.no_border   = 1;
        c->hblank_start    = c->hdispend + c->skew;
        c->hblank_end      = c->skew;
        c->hblank_end_mask = 0x3ff;
        c->vblank_start    = c->vdispend - vmul;
        c->vblank_end      = c->vtotal / vmul - 1;
        c->vblank_end_mask = 0xfff;
    } else if (cr1b & 0x80) {
        c->hblank_end |= (cr1a & 0x30) << 2;
        c->hblank_end_mask = 0xff;
        c->vblank_end |= (cr1a & 0xc0) << 2;
        c->vblank_end_mask = 0x3ff;
    }

    /* CR1A bit 0: interlaced (graphics only: text has its syncs interlaced). */
    c->ext.ilace = gfx && (cr1a & 0x01);

    svga->vram_display_mask = (cr1b & 0x02) ? dev->vram_mask : 0x3ffff;
    dev->core_fmt           = 0;
    svga->bpp               = 8;

    if (gfx && laguna_use_format(dev)) {
        const int depth = (dev->format >> 12) & 3;
        const int fmt   = (dev->format >> 9) & 7;
        uint32_t  step  = (uint32_t) (cr[0x13] | c->ext.row_hi) << 3;
        uint32_t  tile  = (dev->chip == LAGUNA_5465) ? dev->tile_ctrl65 : dev->dttc;

        /* Tiled display: the pitch is the tile row. */
        if (tile & 0x80) {
            uint32_t pitch = ((tile >> 8) & 0x3f) * ((tile & 0x40) ? 256 : 128);

            if (pitch)
                step = pitch;
        }
        /* The secondary start address counts 1 KB (Windows 98's cirruslg.drv
           writes 0D98h for a back buffer at 366000h). */
        if ((dev->chip != LAGUNA_5462) && (dev->mbuf_ctrl & 0x02))
            c->ext.fb_start = (uint32_t) dev->ssa << 10;
        else
            c->ext.fb_start = (start + ((cr[0x08] & 0x60) >> 5)) << 2;
        c->ext.fb_start &= dev->vram_mask;
        c->ext.fb_step    = step;
        c->ext.fb         = 1;
        c->ext.pix8       = 3;
        c->ext.no_pas     = 1;
        c->ext.spare_disp = 1;
        c->dots           = 8;
        c->dot_div        = 1;
        svga->vram_display_mask = dev->vram_mask;
        switch (depth) {
            case 0:
                c->ext.hicolor     = (fmt == 1) ? 8 : 0;
                c->ext.hicolor_rgb = (fmt == 1);
                if (fmt == 4)
                    dev->core_fmt = 2;
                break;
            case 1:
                c->ext.hicolor = (fmt == 3) ? 15 : 16;
                if (fmt == 5)
                    dev->core_fmt = 1;
                break;
            case 2:
                c->ext.hicolor = 24;
                break;
            default:
                c->ext.hicolor = 32;
                break;
        }
        svga->bpp = (depth == 0) ? 8 : ((c->ext.hicolor == 15) ? 15 : c->ext.hicolor);
        /* The 8 bit palette: the gamma bit in 8 bpp palettized mode. */
        vgacore_set_ramdac_type(svga, ((depth == 0) && (dev->format & 0x0100)) ? RAMDAC_8BIT : RAMDAC_6BIT);
    } else
        vgacore_set_ramdac_type(svga, RAMDAC_6BIT);
}

/* A display dot d of the line (one pixel in the extended modes), or NULL. */
static uint32_t *
laguna_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* The hardware cursor (E0h-E8h, HRM 5.16): latched once a frame, 64x64,
   two planes of a qword each a line, bits LSB first. */
static void
laguna_core_cursor(laguna_t *dev, int row)
{
    svga_t          *svga = &dev->svga;
    const vgacore_t *c    = (const vgacore_t *) svga->vgacore;
    const hwcursor_t *h   = &dev->core_cur;
    uint32_t          base = dev->cursor_line[row];
    const uint32_t    c0   = dev->extpallook[0x00];
    const uint32_t    c1   = dev->extpallook[0x0f];

    for (int ix = h->xoff; ix < 64; ix++) {
        const int x  = h->x + ix - h->xoff;
        const int b0 = (svga->vram[laguna_va(dev, base + (ix >> 3))] >> (ix & 7)) & 1;
        const int b1 = (svga->vram[laguna_va(dev, base + 8 + (ix >> 3))] >> (ix & 7)) & 1;

        if (!b0 && !b1)
            continue;
        for (int d = x * c->dot_div; d < (x + 1) * c->dot_div; d++) {
            uint32_t *o = laguna_core_dot(svga, d);

            if (o == NULL)
                continue;
            switch ((b1 << 1) | b0) {
                case 1:
                    *o ^= 0xffffff;
                    break;
                case 2:
                    *o = c0;
                    break;
                default:
                    *o = c1;
                    break;
            }
        }
    }
}

/* Is line within the 5465's video window w, or the 5462/5464's window 2? */
static int
laguna_core_window_line(laguna_t *dev, int line)
{
    if (dev->chip == LAGUNA_5465) {
        uint32_t ctl = laguna_vw32(dev, 0, 0xe4);
        int      y0  = laguna_vw16(dev, 0, 0x10) & 0xfff;
        int      y1  = laguna_vw16(dev, 0, 0x12) & 0xfff;

        return (ctl & 0x02) && (line >= y0) && (line <= y1);
    }
    if (((dev->mmio[0xd4] & 0xc0) == 0xc0) && (dev->vs_control & VSC_EXT_DISP)) {
        int y0 = laguna_r16(dev, 0xce) & 0xfff;
        int y1 = laguna_r16(dev, 0xd2) & 0xfff;

        if (y0 == y1)
            return 0;
        return (y0 < y1) ? ((line >= y0) && (line < y1)) : ((line >= y0) || (line < y1));
    }
    return 0;
}

/* The pointer hook: the cursor, the YUV/AccuPak graphics formats, the video
   windows and the signature generator are all drawn over the core's line,
   which is then never skipped as unchanged; the auto-BitBLT safe times are
   looked at as each line starts. */
static int
laguna_core_pointer(svga_t *svga, int line, int draw)
{
    laguna_t        *dev = (laguna_t *) svga->priv;
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    int              row = -1;
    int              w;
    uint32_t         addr;
    uint32_t        *buf;

    if (dev->core_frame != c->frame) {
        dev->core_frame = c->frame;
        laguna_update_cursor(dev);
        dev->core_cur = svga->hwcursor;
        if (dev->core_cur.ena)
            laguna_cursor_update_lines(dev);
    }
    if (dev->core_cur.ena && (line >= dev->core_cur.y) && ((line - dev->core_cur.y + dev->core_cur.yoff) < 64))
        row = line - dev->core_cur.y + dev->core_cur.yoff;

    if (!draw) {
        laguna_autoblt_poll(dev, line);
        return (row >= 0) || dev->core_fmt || (dev->sg_state == 2) || laguna_core_window_line(dev, line);
    }

    /* The picture, a pixel a dot: what the format register makes of the
       line's bytes, and the windows over it. */
    w = svga->hdisp;
    if (c->ext.fb && (w > 0) && (dev->core_fmt || (dev->sg_state == 2) || laguna_core_window_line(dev, line))) {
        buf = (uint32_t *) malloc(w * sizeof(uint32_t));
        if (buf) {
            addr = (vgacore_char_addr(svga, 0) << 2) & dev->vram_mask;
            for (int x = 0; x < w; x++) {
                const uint32_t *o = laguna_core_dot(svga, x);

                buf[x] = o ? *o : 0;
            }
            if (dev->core_fmt == 1) {
                for (int x = 0; x < w; x += 2) {
                    const uint8_t *s = &svga->vram[(addr + (x << 1)) & dev->vram_mask & ~3];

                    buf[x] = laguna_yuv_rgb(s[1], s[0], s[2]);
                    if ((x + 1) < w)
                        buf[x + 1] = laguna_yuv_rgb(s[3], s[0], s[2]);
                }
            } else if (dev->core_fmt == 2) {
                for (int x = 0; x < w; x += 4) {
                    uint32_t pk = *(uint32_t *) &svga->vram[(addr + x) & dev->vram_mask & ~3];
                    int      u  = (pk >> 4) & 0xfc;
                    int      v  = (pk << 2) & 0xfc;

                    for (int k = 0; (k < 4) && ((x + k) < w); k++)
                        buf[x + k] = laguna_yuv_rgb(((pk >> (12 + 5 * k)) & 0x1f) << 3, u, v);
                }
            }
            laguna_overlays(dev, addr, buf, line, 0);
            for (int x = 0; x < w; x++) {
                uint32_t *o = laguna_core_dot(svga, x);

                if (o)
                    *o = buf[x];
            }
            free(buf);
        }
    } else if (dev->sg_state == 2)
        laguna_overlays(dev, (vgacore_char_addr(svga, 0) << 2) & dev->vram_mask, NULL, line, 0);

    if (row >= 0)
        laguna_core_cursor(dev, row);
    return 1;
}

/* The core's vertical retrace interrupt (CR11 bits 4/5): INTA#. */
static void
laguna_core_irq(svga_t *svga, int out)
{
    laguna_t *dev = (laguna_t *) svga->priv;

    dev->core_irq = out;
    laguna_update_irq(dev);
}

/* The beam, for the status registers: the scan line, vertical blank (from
   the end of the display to the next frame) and vertical sync. */
static int
laguna_scanline(laguna_t *dev)
{
    int hc, vc;

    if (!dev->core)
        return dev->svga.vc;
    vgacore_beam(&dev->svga, &hc, &vc);
    return vc;
}

static int
laguna_in_vblank(laguna_t *dev)
{
    int hc, vc;

    if (!dev->core)
        return !dev->svga.dispon;
    vgacore_beam(&dev->svga, &hc, &vc);
    return vc >= ((vgacore_t *) dev->svga.vgacore)->vdispend;
}

static int
laguna_in_vsync(laguna_t *dev)
{
    if (!dev->core)
        return !!(dev->svga.cgastat & 0x08);
    return vgacore_vretrace(&dev->svga);
}

/* ------------------------------------------------------------------------ */
/* VGA I/O                                                                  */
/* ------------------------------------------------------------------------ */

static void
laguna_ext_dac_write(laguna_t *dev, uint16_t addr, uint8_t val)
{
    svga_t *svga = &dev->svga;

    switch (addr) {
        case 0x3c7:
            dev->ext_addr_r = val & 0x0f;
            dev->ext_pos    = 0;
            break;
        case 0x3c8:
            dev->ext_addr_w = val & 0x0f;
            dev->ext_pos    = 0;
            break;
        case 0x3c9:
            dev->ext_rgb[dev->ext_pos++] = val;
            if (dev->ext_pos == 3) {
                int i = dev->ext_addr_w & 0x0f;

                memcpy(dev->extpal[i], dev->ext_rgb, 3);
                if (svga->ramdac_type == RAMDAC_8BIT)
                    dev->extpallook[i] = makecol32(dev->ext_rgb[0], dev->ext_rgb[1], dev->ext_rgb[2]);
                else
                    dev->extpallook[i] = makecol32(video_6to8[dev->ext_rgb[0] & 0x3f], video_6to8[dev->ext_rgb[1] & 0x3f],
                                                   video_6to8[dev->ext_rgb[2] & 0x3f]);
                dev->ext_pos    = 0;
                dev->ext_addr_w = (dev->ext_addr_w + 1) & 0x0f;
            }
            break;
        default:
            break;
    }
}

static uint8_t
laguna_ext_dac_read(laguna_t *dev)
{
    uint8_t ret = dev->extpal[dev->ext_addr_r & 0x0f][dev->ext_pos];

    if (++dev->ext_pos == 3) {
        dev->ext_pos    = 0;
        dev->ext_addr_r = (dev->ext_addr_r + 1) & 0x0f;
    }
    return ret;
}

static void
laguna_update_shadow(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    dev->vga_shadow = (dev->vga_shadow & ~0x1f00) | (((svga->gdcaddr & 0x0f) == 6) ? 0x1000 : 0) |
                      ((svga->gdcreg[6] & 0x0c) << 8) | ((svga->miscout & 0x02) ? 0x200 : 0) |
                      ((svga->miscout & 0x01) ? 0x100 : 0);
}

/* The VGA ports on the new core: the standard registers are the core's
   (given the port as the CPU wrote it, as the core decodes 3Bx/3Dx itself),
   the extended ones the card's. The indexes keep all their bits. */
static void
laguna_core_out(laguna_t *dev, uint16_t raw, uint8_t val)
{
    svga_t   *svga = &dev->svga;
    uint16_t  addr = raw;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    if ((addr == 0x3c0) && svga->attrff && ((svga->attraddr & 0x1f) == 0x13) && (val & 0x0f))
        laguna_log("Laguna: AR13 <- %02x @%04x:%08x\n", val, CS, cpu_state.pc);

    switch (addr) {
        case 0x3c2:
            vgacore_out(raw, val, svga);
            laguna_update_shadow(dev);
            return;

        case 0x3c4:
            svga->seqaddr = val;
            return;

        case 0x3c5:
            if (svga->seqaddr < 0x05)
                break;
            switch (svga->seqaddr) {
                case 0x06: /* read only: 12h */
                    return;
                case 0x07:
                    vgacore_catch_up(svga);
                    svga->seqregs[0x07] = val & 0x01;
                    svga->packed_chain4 = val & 0x01;
                    laguna_recalc_banking(dev);
                    vgacore_path_changed(svga);
                    laguna_recalc(dev);
                    return;
                case 0x0b:
                case 0x0c:
                case 0x0d:
                case 0x0e:
                case 0x1b:
                case 0x1c:
                case 0x1d:
                case 0x1e:
                    vgacore_catch_up(svga);
                    svga->seqregs[svga->seqaddr] = val;
                    laguna_recalc(dev);
                    return;
                case 0x18:
                    laguna_sg_write(dev, val);
                    return;
                case 0x19:
                case 0x1a:
                    return;
                default:
                    svga->seqregs[svga->seqaddr] = val;
                    return;
            }

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (dev->pal_state & 0x08) {
                vgacore_catch_up(svga);
                laguna_ext_dac_write(dev, addr, val);
                return;
            }
            break;

        case 0x3ce:
            svga->gdcaddr = val;
            laguna_update_shadow(dev);
            return;

        case 0x3cf:
            if (svga->gdcaddr >= 0x09) {
                if (svga->gdcaddr <= 0x0b) {
                    svga->gdcreg[svga->gdcaddr] = val;
                    laguna_recalc_banking(dev);
                    vgacore_path_changed(svga);
                }
                return;
            }
            vgacore_out(raw, val, svga);
            if (svga->gdcaddr == 6) {
                laguna_recalc_mapping(dev);
                laguna_update_shadow(dev);
            }
            return;

        case 0x3d4:
            svga->crtcreg = val;
            return;

        case 0x3d5:
            if (svga->crtcreg <= 0x18) {
                uint8_t old = svga->crtc[0x11];

                vgacore_out(raw, val, svga);
                if ((svga->crtcreg == 0x11) && ((old ^ svga->crtc[0x11]) & 0x30))
                    laguna_log("Laguna: CR11 %02x -> %02x @%04x:%08x\n", old, svga->crtc[0x11], CS, cpu_state.pc);
                if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d)) {
                    laguna_core_start(dev, svga->crtcreg == 0x0d);
                    if (((vgacore_t *) svga->vgacore)->ext.fb)
                        laguna_recalc(dev);
                }
                return;
            }
            if ((svga->crtcreg == 0x22) || (svga->crtcreg == 0x24) || (svga->crtcreg == 0x26))
                return;
            if (svga->crtc[svga->crtcreg] != val) {
                vgacore_catch_up(svga);
                svga->crtc[svga->crtcreg] = val;
                if (svga->crtcreg < 0x20)
                    laguna_recalc(dev);
            }
            return;

        default:
            break;
    }

    vgacore_out(raw, val, svga);
}

static uint8_t
laguna_core_in(laguna_t *dev, uint16_t raw)
{
    svga_t   *svga = &dev->svga;
    uint16_t  addr = raw;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c4:
            return svga->seqaddr;
        case 0x3c5:
            if (svga->seqaddr == 0x06)
                return 0x12;
            if (svga->seqaddr >= 0x05)
                return svga->seqregs[svga->seqaddr];
            break;
        case 0x3c9:
            if (dev->pal_state & 0x08)
                return laguna_ext_dac_read(dev);
            break;
        case 0x3ce:
            return svga->gdcaddr;
        case 0x3cf:
            if ((svga->gdcaddr >= 0x09) && (svga->gdcaddr <= 0x0b))
                return svga->gdcreg[svga->gdcaddr];
            if (svga->gdcaddr > 0x0b)
                return 0xff;
            break;
        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            if ((svga->crtcreg > 0x18) && (svga->crtcreg != 0x22) && (svga->crtcreg != 0x24) && (svga->crtcreg != 0x26))
                return svga->crtc[svga->crtcreg];
            if (svga->crtcreg > 0x3f)
                return svga->crtc[svga->crtcreg];
            break;
        default:
            break;
    }
    return vgacore_in(raw, svga);
}

static void
laguna_out(uint16_t addr, uint8_t val, void *priv)
{
    laguna_t *dev  = (laguna_t *) priv;
    svga_t   *svga = &dev->svga;
    uint8_t   old;

    if (dev->core) {
        laguna_core_out(dev, addr, val);
        return;
    }

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    /* AR13 (pixel panning): logged, to catch the intermittent 3-pixel
       display shift (a 16/24/32 bpp display reads AR13 6-8 as 3 pixels). */
    if ((addr == 0x3c0) && svga->attrff && ((svga->attraddr & 0x1f) == 0x13) && (val & 0x0f))
        laguna_log("Laguna: AR13 <- %02x @%04x:%08x\n", val, CS, cpu_state.pc);

    switch (addr) {
        case 0x3c2:
            svga_out(addr, val, svga);
            laguna_update_shadow(dev);
            laguna_recalc(dev);
            return;

        case 0x3c5:
            if (svga->seqaddr >= 0x05) {
                switch (svga->seqaddr) {
                    case 0x06: /* read only: 12h */
                        return;
                    case 0x07:
                        svga->seqregs[0x07] = val & 0x01;
                        svga->packed_chain4 = val & 0x01;
                        laguna_recalc_banking(dev);
                        laguna_recalc(dev);
                        return;
                    case 0x0b:
                    case 0x0c:
                    case 0x0d:
                    case 0x0e:
                    case 0x1b:
                    case 0x1c:
                    case 0x1d:
                    case 0x1e:
                        svga->seqregs[svga->seqaddr] = val;
                        laguna_recalc(dev);
                        return;
                    case 0x18:
                        laguna_sg_write(dev, val);
                        return;
                    case 0x19:
                    case 0x1a:
                        return;
                    default:
                        svga->seqregs[svga->seqaddr] = val;
                        return;
                }
            }
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (dev->pal_state & 0x08) {
                laguna_ext_dac_write(dev, addr, val);
                return;
            }
            break;

        case 0x3ce:
            svga_out(addr, val, svga);
            laguna_update_shadow(dev);
            return;

        case 0x3cf:
            if (svga->gdcaddr >= 0x09) {
                if (svga->gdcaddr <= 0x0b) {
                    svga->gdcreg[svga->gdcaddr] = val;
                    laguna_recalc_banking(dev);
                }
                return;
            }
            svga_out(addr, val, svga);
            if (svga->gdcaddr == 6) {
                laguna_recalc_mapping(dev);
                laguna_update_shadow(dev);
            }
            return;

        case 0x3d4:
            svga->crtcreg = val;
            return;

        case 0x3d5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            if ((svga->crtcreg == 0x22) || (svga->crtcreg == 0x24) || (svga->crtcreg == 0x26))
                return;
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (svga->crtcreg == 0x11) {
                if ((old ^ val) & 0x30)
                    laguna_log("Laguna: CR11 %02x -> %02x @%04x:%08x\n", old, val, CS, cpu_state.pc);
                svga_vert_int_crtc_write(svga);
            }
            if (old != val) {
                if ((svga->crtcreg < 0x0e) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d)) {
                        svga->fullchange = 3;
                        laguna_recalc(dev);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        laguna_recalc(dev);
                    }
                }
            }
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
laguna_in(uint16_t addr, void *priv)
{
    laguna_t *dev  = (laguna_t *) priv;
    svga_t   *svga = &dev->svga;
    uint8_t   ret;

    if (dev->core)
        return laguna_core_in(dev, addr);

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            /* Monitor sense: a monitor is attached. */
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x4e)
                ret = 0;
            else
                ret = 0x10;
            /* Bit 7: the vertical interrupt is pending (CR11). */
            if (svga->vert_int)
                ret |= 0x80;
            break;

        case 0x3c5:
            if (svga->seqaddr == 0x06)
                ret = 0x12;
            else if (svga->seqaddr >= 0x05)
                ret = svga->seqregs[svga->seqaddr];
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3c9:
            if (dev->pal_state & 0x08)
                ret = laguna_ext_dac_read(dev);
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3cf:
            if ((svga->gdcaddr >= 0x09) && (svga->gdcaddr <= 0x0b))
                ret = svga->gdcreg[svga->gdcaddr];
            else if ((svga->gdcaddr > 0x0b) && (svga->gdcaddr < 0xf8))
                ret = 0xff;
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3d4:
            ret = svga->crtcreg;
            break;

        case 0x3d5:
            switch (svga->crtcreg) {
                case 0x22:
                    ret = svga->latch.b[svga->gdcreg[4] & 3];
                    break;
                case 0x24:
                    ret = svga->attrff << 7;
                    break;
                case 0x26:
                    ret = svga->attraddr | (svga->attr_palette_enable ? 0x20 : 0x00);
                    break;
                default:
                    ret = svga->crtc[svga->crtcreg];
                    break;
            }
            break;

        default:
            ret = svga_in(addr, svga);
            break;
    }

    return ret;
}

/* ------------------------------------------------------------------------ */
/* VGA aperture                                                             */
/* ------------------------------------------------------------------------ */

/* Packed pixels through A0000h: SR7 bit 0 (8 bpp), and every extended display
   mode (VS_CONTROL EXT_DISP) -- the BIOS's banked VBE modes above 8 bpp. */
static inline int
laguna_packed(svga_t *svga)
{
    const laguna_t *dev = (const laguna_t *) svga->priv;

    return (svga->seqregs[0x07] & 0x01) || (dev->vs_control & VSC_EXT_DISP);
}

static inline uint32_t
laguna_packed_addr(svga_t *svga, uint32_t addr)
{
    addr &= svga->banked_mask;
    return (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
}

static void
laguna_vga_write(uint32_t addr, uint8_t val, void *priv)
{
    laguna_3d_sync((laguna_t *) ((svga_t *) priv)->priv);
    svga_t *svga = (svga_t *) priv;

    const laguna_t *dev = (const laguna_t *) svga->priv;

    if (dev->vs_control & VSC_EXT_DISP) {
        /* Extended display: the window goes straight to the frame buffer. */
        uint32_t a = laguna_packed_addr(svga, addr) & dev->vram_mask;

        cycles -= video_timing_get(&svga->timing)->write_b;
        svga->vram[a] = val;
        svga->changedvram[a >> 12] = svga->monitor->mon_changeframecount;
        if (dev->core)
            vgacore_mark(svga, a);
    } else if (laguna_packed(svga)) {
        if (dev->core) {
            cycles -= video_timing_get(&svga->timing)->write_b;
            vgacore_write_at(svga, laguna_packed_addr(svga, addr), val);
        } else
            svga_write_linear(laguna_packed_addr(svga, addr), val, svga);
    } else if (dev->core)
        vgacore_write(addr, val, svga);
    else
        svga_write(addr, val, svga);
}

static void
laguna_vga_writew(uint32_t addr, uint16_t val, void *priv)
{
    laguna_3d_sync((laguna_t *) ((svga_t *) priv)->priv);
    svga_t *svga = (svga_t *) priv;

    if (laguna_packed(svga)) {
        laguna_vga_write(addr, val & 0xff, priv);
        laguna_vga_write(addr + 1, val >> 8, priv);
    } else if (((const laguna_t *) svga->priv)->core)
        vgacore_writew(addr, val, svga);
    else
        svga_writew(addr, val, svga);
}

static void
laguna_vga_writel(uint32_t addr, uint32_t val, void *priv)
{
    laguna_3d_sync((laguna_t *) ((svga_t *) priv)->priv);
    svga_t *svga = (svga_t *) priv;

    if (laguna_packed(svga)) {
        laguna_vga_writew(addr, val & 0xffff, priv);
        laguna_vga_writew(addr + 2, val >> 16, priv);
    } else if (((const laguna_t *) svga->priv)->core)
        vgacore_writel(addr, val, svga);
    else
        svga_writel(addr, val, svga);
}

static uint8_t
laguna_vga_read(uint32_t addr, void *priv)
{
    laguna_3d_sync((laguna_t *) ((svga_t *) priv)->priv);
    svga_t *svga = (svga_t *) priv;

    const laguna_t *dev = (const laguna_t *) svga->priv;

    if (dev->vs_control & VSC_EXT_DISP) {
        cycles -= video_timing_get(&svga->timing)->read_b;
        return svga->vram[laguna_packed_addr(svga, addr) & dev->vram_mask];
    }
    if (laguna_packed(svga)) {
        if (dev->core) {
            cycles -= video_timing_get(&svga->timing)->read_b;
            return vgacore_read_at(svga, laguna_packed_addr(svga, addr));
        }
        return svga_read_linear(laguna_packed_addr(svga, addr), svga);
    }
    if (dev->core)
        return vgacore_read(addr, svga);
    return svga_read(addr, svga);
}

static uint16_t
laguna_vga_readw(uint32_t addr, void *priv)
{
    laguna_3d_sync((laguna_t *) ((svga_t *) priv)->priv);
    svga_t *svga = (svga_t *) priv;

    if (laguna_packed(svga))
        return laguna_vga_read(addr, priv) | (laguna_vga_read(addr + 1, priv) << 8);
    if (((const laguna_t *) svga->priv)->core)
        return vgacore_readw(addr, svga);
    return svga_readw(addr, svga);
}

static uint32_t
laguna_vga_readl(uint32_t addr, void *priv)
{
    laguna_3d_sync((laguna_t *) ((svga_t *) priv)->priv);
    svga_t *svga = (svga_t *) priv;

    if (laguna_packed(svga))
        return laguna_vga_readw(addr, priv) | (laguna_vga_readw(addr + 2, priv) << 16);
    if (((const laguna_t *) svga->priv)->core)
        return vgacore_readl(addr, svga);
    return svga_readl(addr, svga);
}

/* ------------------------------------------------------------------------ */
/* Linear frame buffer (BAR 1)                                              */
/* ------------------------------------------------------------------------ */

static inline uint32_t
laguna_swap_ap(uint32_t ap, uint32_t *addr, int size)
{
    if (ap == 1) {
        if (size == 1)
            *addr ^= 1;
    } else if (ap >= 2) {
        if (size == 1)
            *addr ^= 3;
        else if (size == 2)
            *addr ^= 2;
    }
    return ap;
}

static inline uint16_t
laguna_swap16(uint32_t ap, uint16_t v)
{
    return ap ? (uint16_t) ((v >> 8) | (v << 8)) : v;
}

static inline uint32_t
laguna_swap32(uint32_t ap, uint32_t v)
{
    if (ap == 1)
        return ((v & 0x00ff00ff) << 8) | ((v >> 8) & 0x00ff00ff);
    if (ap >= 2)
        return (v >> 24) | ((v >> 8) & 0xff00) | ((v << 8) & 0xff0000) | (v << 24);
    return v;
}

/* An LFB access of `size` bytes at `off` that misses the VRAM: past the
   RDRAM, outside the partial tile-row group. */
static inline int
laguna_lfb_out(const laguna_t *dev, uint32_t off, int size)
{
    if ((off + size) <= dev->phys_size)
        return 0;
    return (off >= dev->phys_size) ? !(((off + size) <= dev->vram_size) && laguna_partial_ok(dev, off)) : 1;
}

static void
laguna_lfb_writeb(uint32_t addr, uint8_t val, void *priv)
{
    laguna_3d_sync((laguna_t *) priv);
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    laguna_swap_ap(ap, &off, 1);
    if (laguna_lfb_out(dev, off, 1))
        return;
    cycles -= video_timing_get(&dev->svga.timing)->write_b;
    dev->svga.vram[off] = val;
    laguna_mark(dev, off);
}

static void
laguna_lfb_writew(uint32_t addr, uint16_t val, void *priv)
{
    laguna_3d_sync((laguna_t *) priv);
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    laguna_swap_ap(ap, &off, 2);
    val = laguna_swap16(ap, val);
    if (laguna_lfb_out(dev, off, 2)) {
        laguna_lfb_writeb(addr, val & 0xff, priv);
        laguna_lfb_writeb(addr + 1, val >> 8, priv);
        return;
    }
    cycles -= video_timing_get(&dev->svga.timing)->write_w;
    *(uint16_t *) &dev->svga.vram[off] = val;
    laguna_mark(dev, off);
}

static void
laguna_lfb_writel(uint32_t addr, uint32_t val, void *priv)
{
    laguna_3d_sync((laguna_t *) priv);
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    val = laguna_swap32(ap, val);
    if (laguna_lfb_out(dev, off, 4))
        return;
    cycles -= video_timing_get(&dev->svga.timing)->write_l;
    *(uint32_t *) &dev->svga.vram[off] = val;
    laguna_mark(dev, off);
}

static uint8_t
laguna_lfb_readb(uint32_t addr, void *priv)
{
    laguna_3d_sync((laguna_t *) priv);
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    laguna_swap_ap(ap, &off, 1);
    cycles -= video_timing_get(&dev->svga.timing)->read_b;
    if (laguna_lfb_out(dev, off, 1))
        return 0xff;
    return dev->svga.vram[off];
}

static uint16_t
laguna_lfb_readw(uint32_t addr, void *priv)
{
    laguna_3d_sync((laguna_t *) priv);
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    laguna_swap_ap(ap, &off, 2);
    cycles -= video_timing_get(&dev->svga.timing)->read_w;
    if (laguna_lfb_out(dev, off, 2))
        return 0xffff;
    return laguna_swap16(ap, *(uint16_t *) &dev->svga.vram[off]);
}

static uint32_t
laguna_lfb_readl(uint32_t addr, void *priv)
{
    laguna_3d_sync((laguna_t *) priv);
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    cycles -= video_timing_get(&dev->svga.timing)->read_l;
    if (laguna_lfb_out(dev, off, 4))
        return 0xffffffff;
    return laguna_swap32(ap, *(uint32_t *) &dev->svga.vram[off]);
}

/* ------------------------------------------------------------------------ */
/* Rambus                                                                   */
/* ------------------------------------------------------------------------ */

static int
laguna_rdram_find(laguna_t *dev, int devaddr)
{
    for (int i = 0; i < dev->n_rdram; i++) {
        /* SIN/SOUT: a device takes part once the one before it is enabled. */
        if ((i > 0) && !(dev->rdram[i - 1].reg[RD_MODE] & RD_MODE_DE))
            break;
        if (((dev->rdram[i].reg[RD_DEVID] >> 2) & 0x0f) == (uint32_t) devaddr)
            return i;
    }
    return -1;
}

static void
laguna_rdram_ack(laguna_t *dev, int found)
{
    /* The 5462/5464 return the acknowledge in RIF bits 15:14 (01 Okay, 00
       nonexistent); on the 5465 these bits select the RDRAM type and read
       back as written. */
    if (dev->chip != LAGUNA_5465)
        dev->rif_ctrl = (dev->rif_ctrl & 0x3fff) | (found ? 0x4000 : 0x0000);
}

static void
laguna_rambus_write(laguna_t *dev, uint32_t val)
{
    int reg = dev->rambus_trans & 0x0f;
    int adr = (dev->rambus_trans >> 8) & 0x0f;

    laguna_log("Laguna: Rambus write %04x <- %08x\n", dev->rambus_trans, val);

    if (dev->rambus_trans & 0x8000) {
        for (int i = 0; i < dev->n_rdram; i++) {
            if (reg != RD_DEVTYPE)
                dev->rdram[i].reg[reg] = val;
        }
        laguna_rdram_ack(dev, 1);
        return;
    }

    int i = laguna_rdram_find(dev, adr);
    if (i >= 0) {
        if (reg != RD_DEVTYPE && reg != RD_MANUF)
            dev->rdram[i].reg[reg] = val;
    }
    laguna_rdram_ack(dev, i >= 0);
}

static uint32_t
laguna_rambus_read(laguna_t *dev)
{
    int      reg = dev->rambus_trans & 0x0f;
    int      adr = (dev->rambus_trans >> 8) & 0x0f;
    int      i   = laguna_rdram_find(dev, adr);
    uint32_t ret = 0;

    if (i >= 0)
        ret = dev->rdram[i].reg[reg];
    laguna_rdram_ack(dev, i >= 0);
    laguna_log("Laguna: Rambus read %04x -> %08x\n", dev->rambus_trans, ret);
    return ret;
}

static void
laguna_rdram_reset(laguna_t *dev)
{
    memset(dev->rdram, 0, sizeof(dev->rdram));
    for (int i = 0; i < dev->n_rdram; i++) {
        dev->rdram[i].reg[RD_DEVTYPE] = 0x00001000; /* 16 Mbit, 8 bits wide */
        dev->rdram[i].reg[RD_DEVID]   = 0x3c;
        dev->rdram[i].reg[RD_MANUF]   = 0x00050000;
    }
}

/* ------------------------------------------------------------------------ */
/* PCI configuration                                                        */
/* ------------------------------------------------------------------------ */

static uint8_t
laguna_cfg_read(laguna_t *dev, int addr)
{
    uint8_t ret = 0x00;

    switch (addr) {
        case 0x00:
            ret = 0x13;
            break;
        case 0x01:
            ret = 0x10;
            break;
        case 0x02:
            ret = dev->device_id & 0xff;
            break;
        case 0x03:
            ret = dev->device_id >> 8;
            break;
        case 0x04:
            ret = dev->pci_regs[0x04] & ((dev->chip == LAGUNA_5462) ? 0x23 : 0x27);
            break;
        case 0x06:
            ret = 0x80 | (dev->agp ? 0x10 : 0x00);
            break;
        case 0x07:
            ret = dev->pci_regs[0x07] & 0x38;
            break;
        case 0x08:
            ret = dev->revision;
            break;
        case 0x0b:
            ret = 0x03;
            break;
        case 0x0d:
            ret = (dev->chip != LAGUNA_5462) ? (dev->pci_regs[0x0d] & 0xf8) : 0x00;
            break;
        case 0x10 ... 0x17: {
            /* The 5465 swapped them (Xorg's lg driver): BAR 0 the frame
               buffer, BAR 1 the registers. */
            int is_mmio = ((addr < 0x14) != (dev->chip == LAGUNA_5465));

            switch (addr & 3) {
                case 1:
                    ret = (is_mmio && (dev->chip != LAGUNA_5465)) ? ((dev->mmio_base >> 8) & 0x80) : 0x00;
                    break;
                case 2:
                    ret = is_mmio ? (dev->mmio_base >> 16) : 0x00;
                    break;
                case 3:
                    ret = is_mmio ? (dev->mmio_base >> 24) : ((dev->lfb_base >> 24) & 0xfe);
                    break;
                default:
                    break;
            }
            break;
        }
        case 0x2c:
            ret = dev->subsys_vendor & 0xff;
            break;
        case 0x2d:
            ret = dev->subsys_vendor >> 8;
            break;
        case 0x2e:
            ret = dev->subsys_id & 0xff;
            break;
        case 0x2f:
            ret = dev->subsys_id >> 8;
            break;
        case 0x30:
            ret = dev->pci_regs[0x30] & 0x01;
            break;
        case 0x31:
            ret = dev->pci_regs[0x31] & 0x80;
            break;
        case 0x32:
        case 0x33:
            ret = dev->pci_regs[addr];
            break;
        case 0x34:
            ret = dev->agp ? 0x80 : 0x00;
            break;
        case 0x3c:
            ret = dev->pci_regs[0x3c];
            break;
        case 0x3d:
            ret = PCI_INTA;
            break;

        /* 5465 AGP 1.0 capability: 1x and 2x, no sideband. */
        case 0x80:
            ret = dev->agp ? 0x02 : 0x00;
            break;
        case 0x82:
            ret = dev->agp ? 0x10 : 0x00;
            break;
        case 0x84:
            ret = dev->agp ? 0x03 : 0x00;
            break;
        case 0x87:
            ret = dev->agp ? 0x07 : 0x00;
            break;
        case 0x88:
        case 0x89:
        case 0x8a:
        case 0x8b:
            ret = dev->agp ? dev->pci_regs[addr] : 0x00;
            break;

        /* 5465 PCIEC: the power-up configuration latches. */
        case 0xec:
            ret = (dev->chip == LAGUNA_5465) ? (dev->agp ? 0x70 : 0x50) : 0x00;
            break;
        case 0xed:
            ret = 0x00;
            break;
        case 0xee:
            ret = (dev->chip == LAGUNA_5465) ? 0x86 : 0x00; /* VGA_EN (23); TV_PRESENT_N (18) and VPORT_PRESENT_N (17) high: no TV, no V-Port (5465 TRM 5-21) */
            break;
        case 0xef:
            ret = (dev->chip == LAGUNA_5465) ? 0x06 : 0x00; /* INT_EN, ROM_EN */
            break;

        case 0xf8:
        case 0xf9:
        case 0xfa:
        case 0xfb:
            laguna_update_shadow(dev);
            ret = dev->vga_shadow >> ((addr & 3) << 3);
            break;
        case 0xfc:
        case 0xfd:
        case 0xfe:
        case 0xff:
            ret = dev->vs_control >> ((addr & 3) << 3);
            break;

        default:
            break;
    }

    return ret;
}

static void
laguna_cfg_write(laguna_t *dev, int addr, uint8_t val)
{
    svga_t *svga = &dev->svga;

    switch (addr) {
        case 0x04:
            dev->pci_regs[0x04] = val & 0x27;
            io_removehandler(0x03c0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
            /* The old svga remaps 3B0h-3BFh at every Misc Output write; the core decodes
               the range itself by Misc bit 0, so there it stays installed. */
            if (dev->core)
                io_removehandler(0x03a0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
            if (val & PCI_COMMAND_IO) {
                io_sethandler(0x03c0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
                if (dev->core)
                    io_sethandler(0x03a0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
            }
            laguna_recalc_mapping(dev);
            break;
        case 0x07:
            dev->pci_regs[0x07] &= ~(val & 0x38);
            break;
        case 0x0d:
            dev->pci_regs[0x0d] = val & 0xf8;
            break;
        case 0x10 ... 0x17: {
            int is_mmio = ((addr < 0x14) != (dev->chip == LAGUNA_5465));

            if (is_mmio) {
                switch (addr & 3) {
                    case 1:
                        if (dev->chip != LAGUNA_5465)
                            dev->mmio_base = (dev->mmio_base & 0xffff0000) | ((val & 0x80) << 8);
                        break;
                    case 2:
                        dev->mmio_base = (dev->mmio_base & 0xff00ffff) | (val << 16);
                        break;
                    case 3:
                        dev->mmio_base = (dev->mmio_base & 0x00ffffff) | (val << 24);
                        break;
                    default:
                        return;
                }
            } else if ((addr & 3) == 3)
                dev->lfb_base = (val & 0xfe) << 24;
            else
                return;
            laguna_recalc_mapping(dev);
            break;
        }
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            dev->pci_regs[addr] = val;
            laguna_recalc_mapping(dev);
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* The 5465's BIOS writes the subsystem IDs through MMIO 32Ch
               with VS_CONTROL bit 1 set. */
            if ((dev->chip == LAGUNA_5465) && (dev->vs_control & 0x02)) {
                if (addr < 0x2e) {
                    int sh = (addr & 1) << 3;
                    dev->subsys_vendor = (dev->subsys_vendor & ~(0xff << sh)) | (val << sh);
                } else {
                    int sh = (addr & 1) << 3;
                    dev->subsys_id = (dev->subsys_id & ~(0xff << sh)) | (val << sh);
                }
            }
            break;
        case 0x3c:
            dev->pci_regs[0x3c] = val;
            break;
        case 0x88:
            if (dev->agp)
                dev->pci_regs[0x88] = val & 0x03;
            break;
        case 0x89:
            if (dev->agp)
                dev->pci_regs[0x89] = val & 0x01;
            break;
        case 0x8b:
            if (dev->agp)
                dev->pci_regs[0x8b] = val;
            break;
        case 0xf8:
        case 0xf9:
        case 0xfa:
        case 0xfb:
            break;
        case 0xfc:
        case 0xfd:
        case 0xfe:
        case 0xff: {
            uint32_t old = dev->vs_control;
            int      sh  = (addr & 3) << 3;

            dev->vs_control = (dev->vs_control & ~(0xffu << sh)) | ((uint32_t) val << sh);
            /* TQFREE (23:20) reads the free transaction queue entries. */
            dev->vs_control = (dev->vs_control & ~0x00f00000) | 0x00800000;
            if ((old ^ dev->vs_control) & VSC_EXT_DISP) {
                laguna_update_cursor(dev);
                svga->fullchange = svga->monitor->mon_changeframecount;
                laguna_recalc(dev);
            }
            break;
        }
        default:
            break;
    }
}

static uint8_t
laguna_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    return laguna_cfg_read((laguna_t *) priv, addr);
}

static void
laguna_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    laguna_cfg_write((laguna_t *) priv, addr, val);
}

static void
laguna_recalc_mapping(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    if (!(dev->pci_regs[0x04] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&dev->mmio_mapping);
        mem_mapping_disable(&dev->lfb_mapping);
        mem_mapping_disable(&dev->bios_rom.mapping);
        return;
    }

    switch (svga->gdcreg[6] & 0x0c) {
        case 0x00:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
            svga->banked_mask = 0xffff;
            break;
        case 0x04:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
            svga->banked_mask = 0xffff;
            break;
        case 0x08:
            mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;
        default:
            mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;
    }

    if (dev->mmio_base)
        mem_mapping_set_addr(&dev->mmio_mapping, dev->mmio_base, dev->mmio_mask + 1);
    else
        mem_mapping_disable(&dev->mmio_mapping);

    if (dev->lfb_base)
        mem_mapping_set_addr(&dev->lfb_mapping, dev->lfb_base, 0x2000000);
    else
        mem_mapping_disable(&dev->lfb_mapping);

    if (dev->pci_regs[0x30] & 0x01) {
        uint32_t addr = ((dev->pci_regs[0x32] << 16) | (dev->pci_regs[0x33] << 24)) |
                        ((dev->pci_regs[0x31] & 0x80) << 8);

        mem_mapping_set_addr(&dev->bios_rom.mapping, addr, 0x8000);
    } else
        mem_mapping_disable(&dev->bios_rom.mapping);
}

/* ------------------------------------------------------------------------ */
/* 2D engine                                                                */
/* ------------------------------------------------------------------------ */

static inline uint8_t
laguna_rop3(uint8_t rop, uint8_t p, uint8_t s, uint8_t d)
{
    switch (rop) {
        case 0x00:
            return 0x00;
        case 0xff:
            return 0xff;
        case 0xcc:
            return s;
        case 0xf0:
            return p;
        case 0xaa:
            return d;
        case 0x55:
            return ~d;
        case 0x33:
            return ~s;
        case 0x0f:
            return ~p;
        case 0x66:
            return s ^ d;
        case 0x5a:
            return p ^ d;
        case 0x88:
            return s & d;
        case 0xee:
            return s | d;
        case 0xbb:
            return ~s | d;
        case 0x44:
            return s & ~d;
        case 0x22:
            return ~s & d;
        case 0x99:
            return ~(s ^ d);
        case 0x11:
            return ~(s | d);
        case 0x77:
            return ~(s & d);
        case 0xdd:
            return s | ~d;
        case 0xb8:
            return (p & ~s) | (d & s);
        case 0xe2:
            return (d & ~s) | (p & s);
        case 0xa0:
            return p & d;
        case 0xfa:
            return p | d;
        default:
            break;
    }

    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (rop & (1 << i))
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
    }
    return r;
}

static inline uint8_t
laguna_swizzle(uint8_t v)
{
    v = ((v & 0xf0) >> 4) | ((v & 0x0f) << 4);
    v = ((v & 0xcc) >> 2) | ((v & 0x33) << 2);
    v = ((v & 0xaa) >> 1) | ((v & 0x55) << 1);
    return v;
}

static inline uint8_t
laguna_color_byte(laguna_t *dev, uint32_t color, int k)
{
    (void) dev;
    return color >> ((k & 3) << 3);
}

/* Fetch one row of an operand (OP1 or OP2, op = 1/2) as colour bytes; for
   monochrome sources also the per-pixel bits. */
static void
laguna_fetch(laguna_t *dev, int op, int type, int pattern, int r, int dy, uint8_t *out, uint8_t *mono)
{
    int      Bpp   = dev->bltp.bpp_bytes;
    int      wb    = dev->bltp.wb;
    int      wpix  = dev->bltp.wpix;
    int      sat   = (op == 1) ? !!(dev->bltp.drawdef & 0x8000) : !!(dev->bltp.drawdef & 0x4000);
    uint32_t x     = dev->bltp.op_x[op];
    int      sy    = dev->bltp.op_y[op] + (dev->bltp.ydir ? -r : r);
    int      px0   = (dev->bltp.op_x[0] / Bpp) + (dev->bltp.patoff & 7);
    int      py    = (dy + ((dev->bltp.patoff >> 8) & 7)) & 7;
    const uint8_t *host = dev->blt.host_line;

    switch (type) {
        case OPS_SRAM:
            if (pattern) {
                for (int b = 0; b < wb; b++) {
                    int px = ((b / Bpp) + px0) & 7;
                    out[b] = dev->sram[op][(dev->bltp.op_sram[op] + (py * 8 + px) * Bpp + (b % Bpp)) & 127];
                }
            } else {
                for (int b = 0; b < wb; b++)
                    out[b] = dev->sram[op][(dev->bltp.op_sram[op] + b) & 127];
            }
            break;

        case OPS_RDRAM:
            if (pattern) {
                for (int b = 0; b < wb; b++) {
                    int      px = ((b / Bpp) + px0) & 7;
                    uint32_t a;

                    if (Bpp <= 2)
                        a = laguna_lin(dev, x + (py * 8 + px) * Bpp + (b % Bpp), dev->bltp.op_y[op]);
                    else
                        a = laguna_lin(dev, x + ((py & 3) * 8 + px) * Bpp + (b % Bpp), dev->bltp.op_y[op] + (py >> 2));
                    out[b] = dev->svga.vram[a];
                }
            } else {
                uint32_t a = laguna_lin(dev, x, sy);

                for (int b = 0; b < wb; b++)
                    out[b] = dev->svga.vram[laguna_va(dev, a + b)];
            }
            break;

        case OPS_HOST: {
            int phase = dev->bltp.op_x[op] & 3;

            if (pattern) {
                for (int b = 0; b < wb; b++) {
                    int px = ((b / Bpp) + px0) & 7;
                    out[b] = host[(py * 8 + px) * Bpp + (b % Bpp)];
                }
            } else {
                for (int b = 0; b < wb; b++)
                    out[b] = host[phase + b];
            }
            break;
        }

        case OPS_SRAM_MONO:
        case OPS_RDRAM_MONO:
        case OPS_HOST_MONO: {
            uint32_t fg = sat ? 0xffffffff : dev->bltp.fgcolor;
            uint32_t bg = sat ? 0x00000000 : dev->bltp.bgcolor;

            for (int p = 0; p < wpix; p++) {
                int bit;

                if (pattern) {
                    int     px = (p + px0) & 7;
                    uint8_t row;

                    if (type == OPS_SRAM_MONO)
                        row = dev->sram[op][((dev->bltp.op_msram[op] >> 3) + py) & 127];
                    else if (type == OPS_RDRAM_MONO)
                        row = dev->svga.vram[laguna_lin(dev, (x >> 3) + py, dev->bltp.op_y[op])];
                    else
                        row = host[py & 7];
                    bit = (row >> px) & 1;
                } else if (type == OPS_SRAM_MONO) {
                    uint32_t bi = dev->bltp.op_msram[op] + p;
                    bit = (dev->sram[op][(bi >> 3) & 127] >> (bi & 7)) & 1;
                } else if (type == OPS_RDRAM_MONO) {
                    uint32_t bi = x + p;
                    bit = (dev->svga.vram[laguna_lin(dev, bi >> 3, sy)] >> (bi & 7)) & 1;
                } else {
                    uint32_t bi = (dev->bltp.op_x[op] & 31) + p;
                    bit = (host[bi >> 3] >> (bi & 7)) & 1;
                }
                if (mono)
                    mono[p] = bit;
                for (int k = 0; k < Bpp; k++)
                    out[p * Bpp + k] = laguna_color_byte(dev, bit ? fg : bg, k);
            }
            break;
        }

        case OPS_FILL:
        default:
            for (int b = 0; b < wb; b++)
                out[b] = laguna_color_byte(dev, dev->bltp.bgcolor, b % Bpp);
            break;
    }
}

static void
laguna_rdq_push(laguna_t *dev, uint32_t v)
{
    if (dev->blt.rdq_count >= dev->blt.rdq_size) {
        int ns = dev->blt.rdq_size ? (dev->blt.rdq_size * 2) : 4096;

        dev->blt.rdq      = (uint32_t *) realloc(dev->blt.rdq, ns * sizeof(uint32_t));
        dev->blt.rdq_size = ns;
    }
    dev->blt.rdq[dev->blt.rdq_count++] = v;
}

/* Process one row of the current blit. */
static void
laguna_blt_row(laguna_t *dev, int r)
{
    laguna_3d_sync(dev);
    static uint8_t D[LAGUNA_MAX_ROW], S[LAGUNA_MAX_ROW], P[LAGUNA_MAX_ROW], R[LAGUNA_MAX_ROW];
    static uint8_t monoP[LAGUNA_MAX_ROW];
    int            Bpp    = dev->bltp.bpp_bytes;
    int            wb     = dev->bltp.wb;
    int            wpix   = dev->bltp.wpix;
    uint8_t        rop    = dev->bltp.rop;
    int            op1    = (dev->bltp.bltdef >> 4) & 7;
    int            op2    = dev->bltp.bltdef & 7;
    int            pat1   = !!(dev->bltp.bltdef & 0x0080);
    int            pat2   = !!(dev->bltp.bltdef & 0x0008);
    int            res    = (dev->bltp.bltdef >> 12) & 7;
    int            trans  = !!(dev->bltp.drawdef & 0x0100);
    int            transne = !!(dev->bltp.drawdef & 0x0200);
    int            dy     = dev->bltp.op_y[0] + (dev->bltp.ydir ? -r : r);
    int            need_d = ((rop >> 1) ^ rop) & 0x55;
    int            need_s = ((rop >> 2) ^ rop) & 0x33;
    int            need_p = ((rop >> 4) ^ rop) & 0x0f;
    uint32_t       bm     = dev->bltp.bitmask;
    int            clip   = (dev->chip == LAGUNA_5465) && (dev->bltp.drawdef & 0x0800);
    int            px0    = dev->bltp.op_x[0] / Bpp;

    if (wb > LAGUNA_MAX_ROW)
        wb = LAGUNA_MAX_ROW;

    /* Fast paths: solid fill and plain copies into the frame buffer. */
    if (clip && (laguna_log_level >= 3))
        laguna_log("Laguna: clip row %d dy %d px0 %d wpix %d res %d\n", r, dy, px0, wpix, res);
    if (clip && (res == 1)) {
        if ((dy < dev->bltp.clip_ul_y) || (dy >= dev->bltp.clip_lr_y))
            return;
    }

    if ((res == 1) && !trans && !clip && (bm == 0xffffffff) && !pat1 && !pat2) {
        uint32_t da = laguna_lin(dev, dev->bltp.op_x[0], dy);

        if ((da + wb) <= dev->phys_size) {
            if ((rop == 0xcc) && (op1 == OPS_FILL)) {
                for (int b = 0; b < wb; b++)
                    dev->svga.vram[da + b] = laguna_color_byte(dev, dev->bltp.bgcolor, b % Bpp);
                laguna_mark(dev, da);
                laguna_mark(dev, da + wb - 1);
                return;
            }
            if ((rop == 0xf0) && (op2 == OPS_FILL)) {
                for (int b = 0; b < wb; b++)
                    dev->svga.vram[da + b] = laguna_color_byte(dev, dev->bltp.bgcolor, b % Bpp);
                laguna_mark(dev, da);
                laguna_mark(dev, da + wb - 1);
                return;
            }
            if (((rop == 0xcc) && (op1 == OPS_RDRAM)) || ((rop == 0xf0) && (op2 == OPS_RDRAM))) {
                int      op = (rop == 0xcc) ? 1 : 2;
                uint32_t sa = laguna_lin(dev, dev->bltp.op_x[op], dev->bltp.op_y[op] + (dev->bltp.ydir ? -r : r));

                if ((sa + wb) <= dev->phys_size) {
                    memmove(&dev->svga.vram[da], &dev->svga.vram[sa], wb);
                    laguna_mark(dev, da);
                    laguna_mark(dev, da + wb - 1);
                    return;
                }
            }
            if ((rop == 0x00) || (rop == 0xff)) {
                memset(&dev->svga.vram[da], rop, wb);
                laguna_mark(dev, da);
                laguna_mark(dev, da + wb - 1);
                return;
            }
        }
    }

    if (need_s || (op1 == OPS_HOST) || (op1 == OPS_HOST_MONO))
        laguna_fetch(dev, 1, op1, pat1, r, dy, S, NULL);
    if (need_p || trans)
        laguna_fetch(dev, 2, op2, pat2, r, dy, P, monoP);

    if (need_d) {
        if (dev->bltp.bltdef & 0x0100) {
            uint32_t a = laguna_lin(dev, dev->bltp.op_x[0], dy);

            for (int b = 0; b < wb; b++)
                D[b] = dev->svga.vram[laguna_va(dev, a + b)];
        } else {
            for (int b = 0; b < wb; b++)
                D[b] = dev->sram[0][(dev->bltp.op_sram[0] + b) & 127];
        }
    }

    for (int b = 0; b < wb; b++)
        R[b] = laguna_rop3(rop, P[b], S[b], D[b]);

    switch (res) {
        case 1: { /* frame buffer */
            uint32_t a = laguna_lin(dev, dev->bltp.op_x[0], dy);

            for (int p = 0; p < wpix; p++) {
                if (clip && (((px0 + p) < dev->bltp.clip_ul_x) || ((px0 + p) >= dev->bltp.clip_lr_x)))
                    continue;
                if (trans) {
                    int eq;

                    if ((op2 >= OPS_SRAM_MONO) && (op2 <= OPS_HOST_MONO))
                        eq = !monoP[p];
                    else {
                        eq = 1;
                        for (int k = 0; k < Bpp; k++) {
                            if (P[p * Bpp + k] != laguna_color_byte(dev, dev->bltp.bgcolor, k)) {
                                eq = 0;
                                break;
                            }
                        }
                    }
                    if (transne ? !eq : eq)
                        continue;
                }
                for (int k = 0; k < Bpp; k++) {
                    int      b  = p * Bpp + k;
                    uint32_t da = laguna_va(dev, a + b);
                    uint8_t  m  = bm >> ((da & 3) << 3);

                    dev->svga.vram[da] = (dev->svga.vram[da] & ~m) | (R[b] & m);
                }
            }
            /* Bytes past the last whole pixel (byte extents) */
            for (int b = wpix * Bpp; b < wb; b++) {
                uint32_t da = laguna_va(dev, a + b);
                uint8_t  m  = bm >> ((da & 3) << 3);

                dev->svga.vram[da] = (dev->svga.vram[da] & ~m) | (R[b] & m);
            }
            laguna_mark(dev, a);
            laguna_mark(dev, a + wb - 1);
            break;
        }

        case 2: { /* host */
            int     phase = dev->bltp.op_x[0] & 7;
            int     n     = ((wb + phase + 7) >> 3) << 3;
            uint8_t buf[LAGUNA_MAX_ROW + 16];

            memset(buf, 0, n);
            memcpy(buf + phase, R, wb);
            for (int i = 0; i < n; i += 4)
                laguna_rdq_push(dev, buf[i] | (buf[i + 1] << 8) | (buf[i + 2] << 16) | ((uint32_t) buf[i + 3] << 24));
            break;
        }

        case 4:
        case 5:
        case 6:
        case 7:
            for (int b = 0; b < wb; b++) {
                int o = (dev->bltp.op_x[0] + b) & 127;

                if (res == 7) {
                    dev->sram[1][o] = R[b];
                    dev->sram[2][o] = R[b];
                } else
                    dev->sram[res - 4][o] = R[b];
            }
            break;

        default:
            break;
    }
}

static void
laguna_blt_finish_host(laguna_t *dev)
{
    if (dev->blt.host_active) {
        laguna_log("Laguna: host blit cut short at row %d of %d\n", dev->blt.host_row, dev->blt.host_rows);
        dev->blt.host_active = 0;
    }
}

static void
laguna_blt_start(laguna_t *dev, int byte_extent)
{
    laguna_3d_sync(dev);
    int op1  = (dev->blt.bltdef >> 4) & 7;
    int op2  = dev->blt.bltdef & 7;
    int Bpp  = laguna_bpp_bytes(dev);
    int host = (op1 == OPS_HOST) || (op1 == OPS_HOST_MONO) || (op2 == OPS_HOST) || (op2 == OPS_HOST_MONO);
    int mono = (op1 == OPS_HOST_MONO) || ((op2 == OPS_HOST_MONO) && (op1 != OPS_HOST));

    (void) byte_extent;

    laguna_blt_finish_host(dev);

    dev->blt.bpp_bytes = Bpp;
    dev->blt.wb        = dev->blt.ext_x & 0x1fff;
    dev->blt.wpix      = dev->blt.wb / Bpp;
    dev->blt.ydir      = !!(dev->blt.bltdef & 0x8000);
    dev->blt.rop       = dev->blt.drawdef & 0xff;
    if (dev->blt.wb > LAGUNA_MAX_ROW)
        dev->blt.wb = LAGUNA_MAX_ROW;

    memcpy(&dev->bltp, &dev->blt, offsetof(struct laguna_blt_t, host_active));
    dev->bltp.bpp_bytes = dev->blt.bpp_bytes;
    dev->bltp.wb        = dev->blt.wb;
    dev->bltp.wpix      = dev->blt.wpix;
    dev->bltp.ydir      = dev->blt.ydir;
    dev->bltp.rop       = dev->blt.rop;

    laguna_log("Laguna: BLT bltdef %04x drawdef %04x op0 %x,%d op1 %x,%d op2 %x,%d ext %dx%d fg %08x bg %08x ctl %04x tile %02x clip %d,%d-%d,%d\n",
               dev->blt.bltdef, dev->blt.drawdef, dev->blt.op_x[0], dev->blt.op_y[0], dev->blt.op_x[1], dev->blt.op_y[1],
               dev->blt.op_x[2], dev->blt.op_y[2], dev->blt.ext_x, dev->blt.ext_y, dev->blt.fgcolor, dev->blt.bgcolor,
               dev->blt.control, dev->blt.tile_ctrl, dev->blt.clip_ul_x, dev->blt.clip_ul_y, dev->blt.clip_lr_x, dev->blt.clip_lr_y);

    if (((dev->blt.bltdef >> 12) & 7) == 2) {
        /* A new read: whatever was left unread goes. */
        dev->blt.rdq_count = 0;
        dev->blt.rdq_pos   = 0;
    }

    if (!dev->blt.ext_y || !dev->blt.wb)
        return;

    if (host) {
        int phase;

        if (mono) {
            int op = (op1 == OPS_HOST_MONO) ? 1 : 2;

            phase                = dev->blt.op_x[op] & 31;
            dev->blt.host_dwords = (dev->blt.wpix + phase + 31) >> 5;
        } else {
            int op = (op1 == OPS_HOST) ? 1 : 2;

            phase                = dev->blt.op_x[op] & 3;
            dev->blt.host_dwords = (dev->blt.wb + phase + 3) >> 2;
        }
        if (((op1 == OPS_HOST_MONO) || (op2 == OPS_HOST_MONO)) && ((op1 & 4) != (op2 & 4)) &&
            ((op1 == OPS_HOST) || (op2 == OPS_HOST)))
            laguna_log("Laguna: mixed colour and mono host operands\n");
        dev->blt.host_active  = 1;
        dev->blt.host_row     = 0;
        dev->blt.host_rows    = dev->blt.ext_y;
        dev->blt.host_fill    = 0;
        dev->blt.host_pattern = 0;

        /* A host operand used as a pattern (BLTDEF bit 7 for OP1, bit 3 for
           OP2) is sent once: 8 bytes for a monochrome pattern, 8x8 pixels for
           a colour one. The blit then runs all its rows. Cirrus's Windows 9x
           driver brushes this way (PATINVERT with BLTDEF 110Eh and 2 dwords
           of host data): waiting for a row of host data per line drew a drag
           outline's first rows at most, and left the rest on the screen. */
        {
            int hop  = ((op1 == OPS_HOST) || (op1 == OPS_HOST_MONO)) ? 1 : 2;
            int hpat = (hop == 1) ? !!(dev->blt.bltdef & 0x0080) : !!(dev->blt.bltdef & 0x0008);

            if (hpat) {
                dev->blt.host_pattern = 1;
                dev->blt.host_rows    = 1;
                dev->blt.host_dwords  = mono ? 2 : (16 * Bpp);
            }
        }
        return;
    }

    for (int r = 0; r < dev->blt.ext_y; r++)
        laguna_blt_row(dev, r);
}

/* ------------------------------------------------------------------------ */
/* Resize (stretch/shrink) BitBLTs                                          */
/* ------------------------------------------------------------------------ */

/* The resize engine's registers (2D programmer's guide's register file and
   the 5465 driver's command stream): MIN_Y 500h, MAJ_Y 502h, ACCUM_Y 504h,
   MIN_X 508h, MAJ_X 50Ah, ACCUM_X 50Ch, LNCNTL 50Eh, STRETCH_CNTL 510h,
   CHROMA_CNTL 512h, SRCX 580h, SHRINKINC 582h, CHROMA_LOWER/UPPER 5F0h/5F4h. */
#define SF_8BIT    0x0
#define SF_RGB555  0x1
#define SF_RGB565  0x2
#define SF_RGB888  0x3
#define SF_RGBA888 0x4
#define SF_YUV411  0x8
#define SF_YUV422  0x9
#define SF_YUV444  0xa
#define SF_YUVA444 0xb

/* LNCNTL's three-bit format in STRETCH_CNTL's terms (software manual
   table 4-1). */
static const uint8_t laguna_ln_format[8] = { SF_8BIT, SF_RGB555, SF_RGB565, SF_YUV422, SF_RGBA888, SF_RGB888, SF_YUV411, SF_8BIT };

static int
laguna_sf_bytes(int f)
{
    switch (f) {
        case SF_RGB555:
        case SF_RGB565:
        case SF_YUV422:
            return 2;
        case SF_RGB888:
        case SF_YUV444:
            return 3;
        case SF_RGBA888:
        case SF_YUVA444:
            return 4;
        default:
            return 1;
    }
}

typedef struct laguna_px_t {
    int c[3]; /* R, G, B or Y, U, V, 0-255 */
    int a;
} laguna_px_t;

/* One source pixel; YUV 4:2:2 is U Y0 V Y1 (UYVY), as the CL-GD5446's. */
static void
laguna_px_fetch(laguna_t *dev, int fmt, uint32_t row, int x, laguna_px_t *px)
{
    const uint8_t *v = dev->svga.vram;
    uint32_t       a;
    uint16_t       w;

    px->a = 0xff;
    switch (fmt) {
        case SF_RGB555:
            a        = row + x * 2;
            w        = v[laguna_va(dev, a)] | (v[laguna_va(dev, a + 1)] << 8);
            px->c[0] = ((w >> 10) & 0x1f) << 3;
            px->c[1] = ((w >> 5) & 0x1f) << 3;
            px->c[2] = (w & 0x1f) << 3;
            px->a    = (w & 0x8000) ? 0xff : 0;
            break;
        case SF_RGB565:
            a        = row + x * 2;
            w        = v[laguna_va(dev, a)] | (v[laguna_va(dev, a + 1)] << 8);
            px->c[0] = (w >> 11) << 3;
            px->c[1] = ((w >> 5) & 0x3f) << 2;
            px->c[2] = (w & 0x1f) << 3;
            break;
        case SF_RGB888:
        case SF_YUV444:
            a        = row + x * 3;
            px->c[2] = v[laguna_va(dev, a)];
            px->c[1] = v[laguna_va(dev, a + 1)];
            px->c[0] = v[laguna_va(dev, a + 2)];
            break;
        case SF_RGBA888:
        case SF_YUVA444:
            a        = row + x * 4;
            px->c[2] = v[laguna_va(dev, a)];
            px->c[1] = v[laguna_va(dev, a + 1)];
            px->c[0] = v[laguna_va(dev, a + 2)];
            px->a    = v[laguna_va(dev, a + 3)];
            break;
        case SF_YUV422:
            a        = row + (x & ~1) * 2;
            px->c[1] = v[laguna_va(dev, a)];
            px->c[0] = v[laguna_va(dev, a + ((x & 1) ? 3 : 1))];
            px->c[2] = v[laguna_va(dev, a + 2)];
            break;
        default: /* 8 bpp, AccuPak taken as grey */
            px->c[0] = px->c[1] = px->c[2] = v[laguna_va(dev, row + x)];
            break;
    }
}

static inline int
laguna_clamp255(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

static void
laguna_yuv_to_rgb(laguna_px_t *px)
{
    int y = (298 * (px->c[0] - 16)) >> 8;
    int u = px->c[1] - 128;
    int v = px->c[2] - 128;

    px->c[0] = laguna_clamp255(y + ((409 * v) >> 8));
    px->c[1] = laguna_clamp255(y - ((100 * u + 208 * v) >> 8));
    px->c[2] = laguna_clamp255(y + ((516 * u) >> 8));
}

static void
laguna_px_store(laguna_t *dev, int fmt, uint32_t a, const laguna_px_t *px, uint32_t pair_u, uint32_t pair_v, int x)
{
    uint8_t *v = dev->svga.vram;
    uint16_t w;

    switch (fmt) {
        case SF_RGB555:
            w = ((px->c[0] >> 3) << 10) | ((px->c[1] >> 3) << 5) | (px->c[2] >> 3) | ((px->a & 0x80) << 8);
            v[laguna_va(dev, a)] = w;
            v[laguna_va(dev, a + 1)] = w >> 8;
            break;
        case SF_RGB565:
            w = ((px->c[0] >> 3) << 11) | ((px->c[1] >> 2) << 5) | (px->c[2] >> 3);
            v[laguna_va(dev, a)] = w;
            v[laguna_va(dev, a + 1)] = w >> 8;
            break;
        case SF_RGB888:
        case SF_YUV444:
            v[laguna_va(dev, a)] = px->c[2];
            v[laguna_va(dev, a + 1)] = px->c[1];
            v[laguna_va(dev, a + 2)] = px->c[0];
            break;
        case SF_RGBA888:
        case SF_YUVA444:
            v[laguna_va(dev, a)] = px->c[2];
            v[laguna_va(dev, a + 1)] = px->c[1];
            v[laguna_va(dev, a + 2)] = px->c[0];
            v[laguna_va(dev, a + 3)] = px->a;
            break;
        case SF_YUV422:
            /* a is the pixel's own address: Y at +1, the pair's U/V */
            v[laguna_va(dev, a + 1)] = px->c[0];
            if (!(x & 1))
                v[laguna_va(dev, a)] = pair_u;
            else
                v[laguna_va(dev, a)] = pair_v;
            break;
        default:
            v[laguna_va(dev, a)] = px->c[0];
            break;
    }
}

/* The chroma key comparator (CHROMA_CNTL, software manual 4.5): true writes
   the pixel. */
static int
laguna_chroma_pass(laguna_t *dev, const laguna_px_t *raw, const laguna_px_t *conv)
{
    uint16_t cc = laguna_r16(dev, 0x512);
    uint32_t lo = laguna_r16(dev, 0x5f0) | (laguna_r16(dev, 0x5f2) << 16);
    uint32_t hi = laguna_r16(dev, 0x5f4) | (laguna_r16(dev, 0x5f6) << 16);
    const laguna_px_t *p = (cc & 0x4000) ? conv : raw;
    int      res = -1;

    if (!(cc & 0x8000))
        return 1;
    /* channels: bit 6 R (byte 2), 5 G (byte 1), 4 B (byte 0) */
    for (int ch = 0; ch < 3; ch++) {
        int sh = 16 - ch * 8;
        int v  = p->c[ch];
        int in;

        if (!(cc & (0x40 >> ch)))
            continue;
        in = (v >= ((lo >> sh) & 0xff)) && (v <= ((hi >> sh) & 0xff));
        if (!(cc & (0x04 >> ch)))
            in = !in;
        if (res < 0)
            res = in;
        else if (cc & 0x0200)
            res = res || in;
        else
            res = res && in;
    }
    return (res < 0) ? 1 : res;
}

/* A resize BitBLT: OP1 (source) to OP0 (destination) through the X and Y
   DDAs, with format conversion (STRETCH_CNTL) or in the frame buffer's
   format (LNCNTL), quarter-phase interpolation, the chroma key and OP2
   transparency. */
static void
laguna_resize_blt(laguna_t *dev, int byte_extent)
{
    laguna_3d_sync(dev);
    uint16_t lncntl = laguna_r16(dev, 0x50e);
    uint16_t sc     = laguna_r16(dev, 0x510);
    uint16_t ctl    = dev->stretch_last ? sc : lncntl;
    int      sfmt   = dev->stretch_last ? (sc >> 12) : laguna_ln_format[(lncntl >> 4) & 7];
    int      dfmt   = dev->stretch_last ? ((sc >> 8) & 0xf) : sfmt;
    int      sbpp   = laguna_sf_bytes(sfmt);
    int      dbpp   = laguna_sf_bytes(dfmt);
    int      xinterp = ctl & 1, yinterp = !!(ctl & 2);
    int      xshrink = !!(ctl & 4), yshrink = !!(ctl & 8);
    int      min_y = (int16_t) laguna_r16(dev, 0x500), maj_y = laguna_r16(dev, 0x502), accum_y = laguna_r16(dev, 0x504);
    int      min_x = (int16_t) laguna_r16(dev, 0x508), maj_x = laguna_r16(dev, 0x50a), accum_x = laguna_r16(dev, 0x50c);
    uint16_t shrinkinc = laguna_r16(dev, 0x582);
    int      srcx   = laguna_r16(dev, 0x580);
    int      dw     = (dev->blt.ext_x & 0x1fff) / dbpp;
    int      dh     = dev->blt.ext_y;
    int      swpix  = srcx / sbpp;
    int      to_rgb = ((sfmt & 8) && !(dfmt & 8));
    int      trans  = !!(dev->blt.drawdef & 0x0100);
    int      op2    = dev->blt.bltdef & 7;
    int      sy     = 0;
    int      acc_y  = accum_y;
    static laguna_px_t row0[LAGUNA_MAX_ROW], row1[LAGUNA_MAX_ROW];

    (void) byte_extent;

    laguna_log("Laguna: RESIZE %s %x->%x ctl %04x op0 %x,%d op1 %x,%d ext %dx%d srcx %d X %d/%d/%d Y %d/%d/%d inc %04x chroma %04x drawdef %04x bltdef %04x\n",
               dev->stretch_last ? "STRETCH" : "LNCNTL", sfmt, dfmt, ctl, dev->blt.op_x[0], dev->blt.op_y[0],
               dev->blt.op_x[1], dev->blt.op_y[1], dw, dh, srcx, accum_x, min_x, maj_x, accum_y, min_y, maj_y,
               shrinkinc, laguna_r16(dev, 0x512), dev->blt.drawdef, dev->blt.bltdef);

    if ((dw <= 0) || (dh <= 0) || (swpix <= 0) || (maj_x <= 0) || (maj_y <= 0))
        return;
    if (dw > LAGUNA_MAX_ROW)
        dw = LAGUNA_MAX_ROW;
    if (swpix > LAGUNA_MAX_ROW - 1)
        swpix = LAGUNA_MAX_ROW - 1;

    for (int r = 0; r < dh; r++) {
        int      qy   = 0;
        uint32_t srow = laguna_lin(dev, dev->blt.op_x[1], dev->blt.op_y[1] + sy);
        uint32_t srow1 = laguna_lin(dev, dev->blt.op_x[1], dev->blt.op_y[1] + sy + 1);
        uint32_t drow = laguna_lin(dev, dev->blt.op_x[0], dev->blt.op_y[0] + r);
        int      sx   = 0;
        int      acc_x = accum_x;

        if (yinterp && !yshrink) {
            qy = ((maj_y - 1 - acc_y) * 4) / maj_y;
            if (qy < 0)
                qy = 0;
            if (qy > 3)
                qy = 3;
        }
        for (int x = 0; x <= swpix; x++) {
            laguna_px_fetch(dev, sfmt, srow, (x < swpix) ? x : (swpix - 1), &row0[x]);
            if (qy)
                laguna_px_fetch(dev, sfmt, srow1, (x < swpix) ? x : (swpix - 1), &row1[x]);
        }

        for (int x = 0; x < dw; x++) {
            laguna_px_t p, raw;
            int         i0 = (sx < swpix) ? sx : (swpix - 1);
            int         i1 = (i0 + 1 < swpix) ? (i0 + 1) : i0;
            int         qx = 0;

            if (xinterp && !xshrink) {
                qx = ((maj_x - 1 - acc_x) * 4) / maj_x;
                if (qx < 0)
                    qx = 0;
                if (qx > 3)
                    qx = 3;
            }
            for (int c = 0; c < 3; c++) {
                int a = row0[i0].c[c] * (4 - qx) + row0[i1].c[c] * qx;

                if (qy) {
                    int b = row1[i0].c[c] * (4 - qx) + row1[i1].c[c] * qx;

                    a = (a * (4 - qy) + b * qy) >> 2;
                }
                p.c[c] = a >> 2;
            }
            p.a = row0[i0].a;
            raw = p;
            if (to_rgb)
                laguna_yuv_to_rgb(&p);

            if (laguna_chroma_pass(dev, &raw, &p)) {
                int write = 1;

                if (trans && ((op2 == OPS_RDRAM_MONO) || (op2 == OPS_SRAM_MONO))) {
                    uint32_t bi = dev->blt.op_x[2] + x;
                    int      bit = (dev->svga.vram[laguna_lin(dev, bi >> 3, dev->blt.op_y[2] + r)] >> (bi & 7)) & 1;

                    write = (dev->blt.drawdef & 0x0200) ? bit : !bit;
                }
                if (write) {
                    if (dfmt == SF_YUV422) {
                        laguna_px_t pu = p;

                        laguna_px_store(dev, dfmt, drow + x * 2, &pu, pu.c[1], pu.c[2], x);
                    } else
                        laguna_px_store(dev, dfmt, drow + x * dbpp, &p, 0, 0, x);
                }
            }

            /* X DDA */
            if (xshrink) {
                sx += (shrinkinc & 0xff) + (xinterp ? 1 : 0);
                acc_x += min_x;
                if (acc_x < 0) {
                    acc_x += maj_x;
                    sx++;
                }
            } else {
                acc_x += min_x;
                if (acc_x < 0) {
                    acc_x += maj_x;
                    sx++;
                }
            }
        }
        laguna_mark(dev, drow);
        laguna_mark(dev, drow + dw * dbpp - 1);

        /* Y DDA */
        if (yshrink) {
            sy += shrinkinc >> 8;
            acc_y += min_y;
            if (acc_y < 0) {
                acc_y += maj_y;
                sy++;
            }
        } else {
            acc_y += min_y;
            if (acc_y < 0) {
                acc_y += maj_y;
                sy++;
            }
        }
    }
}

static void
laguna_hostdata_write(laguna_t *dev, uint32_t val)
{
    laguna_3d_sync(dev);
    if (!dev->blt.host_active)
        return;

    if (dev->bltp.control & 0x0400) {
        val = laguna_swizzle(val & 0xff) | (laguna_swizzle((val >> 8) & 0xff) << 8) |
              (laguna_swizzle((val >> 16) & 0xff) << 16) | ((uint32_t) laguna_swizzle(val >> 24) << 24);
    }

    int i = dev->blt.host_fill * 4;
    if (i + 4 <= (int) sizeof(dev->blt.host_line)) {
        dev->blt.host_line[i]     = val;
        dev->blt.host_line[i + 1] = val >> 8;
        dev->blt.host_line[i + 2] = val >> 16;
        dev->blt.host_line[i + 3] = val >> 24;
    }
    if (++dev->blt.host_fill >= dev->blt.host_dwords) {
        if (dev->blt.host_pattern) {
            dev->blt.host_active = 0;
            for (int r = 0; r < dev->bltp.ext_y; r++)
                laguna_blt_row(dev, r);
            return;
        }
        laguna_blt_row(dev, dev->blt.host_row);
        dev->blt.host_fill = 0;
        if (++dev->blt.host_row >= dev->blt.host_rows)
            dev->blt.host_active = 0;
    }
}

static uint32_t
laguna_hostdata_read(laguna_t *dev)
{
    laguna_3d_sync(dev);
    if (dev->blt.rdq_pos < dev->blt.rdq_count) {
        uint32_t v = dev->blt.rdq[dev->blt.rdq_pos++];

        if (dev->blt.rdq_pos >= dev->blt.rdq_count)
            dev->blt.rdq_count = dev->blt.rdq_pos = 0;
        return v;
    }
    return 0xffffffff;
}

/* ------------------------------------------------------------------------ */
/* 2D register file                                                         */
/* ------------------------------------------------------------------------ */

/* A 16-bit write to the 2D engine (reg 400h-7FFh, even). */
/* Auto-BitBLTs (5462/5464; HRM 8.28 and appendix C2 4.4-4.5, SRM 4.6-4.7,
   5465 TRM 14.8.4). RESIZEA/B/C_opRDRAM (windows 1, 2, 3) point at a header
   in RDRAM (X in bytes, Y in lines) holding the registers of one BitBLT, laid
   out as the 5465 TRM's table 14-5 gives them for each chip (the 5464's is
   the SRM's autoblt_regs): halfwords 0 STRETCH_CNTL (5464) or LNCNTL (5462),
   1 SHRINKINC, 2-3 DRAWDEF/BLTDEF, 4-7 FG/BGCOLOR, 8-9 OP0, A MAJ_Y, B MIN_Y,
   C-D OP1, E ACCUM_Y, F PATOFF, 10-11 OP2, 12 MAJ_X, 13 MIN_X, 14-15
   BLTEXT, 16 ACCUM_X, 17 OP0_opSRAM, 18 SRCX, 19 OP2_opSRAM, 1A-1B
   NEXT_HEAD; the 5464 adds 1C-1F CHROMA_LOWER/UPPER and 20 CHROMA_CNTL (68
   bytes, 17 dwords), the 5462 stops at NEXT_HEAD (56 bytes, 14 dwords).
   The first halfword makes it a resize BitBLT (STRETCH_CNTL bit 6, LNCNTL
   bit 8 AUTO) and chains to NEXT_HEAD's header (STRETCH_CNTL bit 7, LNCNTL
   bit 9 CHAIN). X pointer/extent values are converted to bytes as they load
   (TRM 14.8.4): by the resize formats in a resize header (STRETCH_CNTL's
   source format for OP1, its destination format for the rest; LNCNTL's one
   format on the 5462), else by CONTROL's pixel depth. Nothing runs unless
   CONTROL bit 8 (AUTO_BLT_EN) is set. */
static void
laguna_autoblt_run(laguna_t *dev, int win, int yadd)
{
    laguna_3d_sync(dev);
    uint32_t hx    = laguna_r16(dev, 0x408 + win * 4);
    uint32_t hy    = (laguna_r16(dev, 0x40a + win * 4) & 0x3fff) + yadd;
    int      is62  = (dev->chip == LAGUNA_5462);
    int      hsize = is62 ? 56 : 68;

    if (!(dev->blt.control & 0x0100))
        return;

    /* a chain is bounded: a header pointing at itself would never end */
    for (int n = 0; n < 64; n++) {
        uint8_t  h[68];
        uint32_t a = laguna_lin(dev, hx, hy);
        uint16_t sc;
        int      sb, db, resize, chain;

        for (int i = 0; i < hsize; i++)
            h[i] = dev->svga.vram[laguna_va(dev, a + i)];
#define LAGUNA_HW(o) ((uint16_t) (h[o] | (h[(o) + 1] << 8)))
        sc = LAGUNA_HW(0);
        if (is62) {
            resize = !!(sc & 0x0100);
            chain  = !!(sc & 0x0200);
            sb = db = resize ? laguna_sf_bytes(laguna_ln_format[(sc >> 4) & 7]) : laguna_bpp_bytes(dev);
        } else {
            resize = !!(sc & 0x0040);
            chain  = !!(sc & 0x0080);
            sb     = resize ? laguna_sf_bytes(sc >> 12) : laguna_bpp_bytes(dev);
            db     = resize ? laguna_sf_bytes((sc >> 8) & 0x0f) : laguna_bpp_bytes(dev);
        }

        laguna_blt_finish_host(dev);
        if (is62) {
            laguna_s16(dev, 0x50e, sc);
            dev->stretch_last = 0;
        } else {
            laguna_s16(dev, 0x510, sc);
            dev->stretch_last = 1;
        }
        laguna_s16(dev, 0x582, LAGUNA_HW(2));
        dev->blt.drawdef = LAGUNA_HW(4);
        dev->blt.bltdef  = LAGUNA_HW(6);
        dev->blt.fgcolor = LAGUNA_HW(8) | ((uint32_t) LAGUNA_HW(10) << 16);
        dev->blt.bgcolor = LAGUNA_HW(12) | ((uint32_t) LAGUNA_HW(14) << 16);
        dev->blt.op_x[0] = (LAGUNA_HW(16) & 0x1fff) * db;
        dev->blt.op_y[0] = LAGUNA_HW(18) & 0x3fff;
        laguna_s16(dev, 0x502, LAGUNA_HW(20));
        laguna_s16(dev, 0x500, LAGUNA_HW(22));
        dev->blt.op_x[1] = (LAGUNA_HW(24) & 0x1fff) * sb;
        dev->blt.op_y[1] = LAGUNA_HW(26) & 0x3fff;
        laguna_s16(dev, 0x504, LAGUNA_HW(28));
        dev->blt.patoff  = LAGUNA_HW(30) & 0x0707;
        dev->blt.op_x[2] = (LAGUNA_HW(32) & 0x1fff) * db;
        dev->blt.op_y[2] = LAGUNA_HW(34) & 0x3fff;
        laguna_s16(dev, 0x50a, LAGUNA_HW(36));
        laguna_s16(dev, 0x508, LAGUNA_HW(38));
        dev->blt.ext_x = ((LAGUNA_HW(40) & 0xfff) * db) & 0x1fff;
        dev->blt.ext_y = LAGUNA_HW(42) & 0x1fff;
        laguna_s16(dev, 0x50c, LAGUNA_HW(44));
        dev->blt.op_sram[0] = LAGUNA_HW(46) & 0x7f;
        laguna_s16(dev, 0x580, LAGUNA_HW(48));
        dev->blt.op_sram[2] = LAGUNA_HW(50) & 0x7f;
        if (!is62) {
            laguna_s16(dev, 0x5f0, LAGUNA_HW(56));
            laguna_s16(dev, 0x5f2, LAGUNA_HW(58));
            laguna_s16(dev, 0x5f4, LAGUNA_HW(60));
            laguna_s16(dev, 0x5f6, LAGUNA_HW(62));
            laguna_s16(dev, 0x512, LAGUNA_HW(64));
        }
        dev->ab_count++;

        laguna_log("Laguna: auto-BitBLT window %d header %x,%d %s %04x\n", win + 1, hx, hy,
                   is62 ? "lncntl" : "stretch", sc);
        if (resize)
            laguna_resize_blt(dev, 1);
        else {
            int op1 = (dev->blt.bltdef >> 4) & 7, op2 = dev->blt.bltdef & 7;

            /* host data cannot come into an auto-BitBLT */
            if ((op1 != OPS_HOST) && (op1 != OPS_HOST_MONO) && (op2 != OPS_HOST) && (op2 != OPS_HOST_MONO) &&
                (((dev->blt.bltdef >> 12) & 7) != 2))
                laguna_blt_start(dev, 1);
        }
        if (!chain)
            break;
        hx = LAGUNA_HW(52);
        hy = LAGUNA_HW(54) & 0x3fff;
#undef LAGUNA_HW
    }
}

/* An armed auto-BitBLT runs once the display reaches its window's safe time:
   START_BLT_n 5:0 to STOP_BLT_n 5:0, in units of 64 lines (wrapping past the
   frame end when START > STOP), with ENABLE_n (START_BLT bit 7) set. It runs
   once per arming (inferred: the HRM says the CRT controller starts it; the
   V-Port's field arming is not modelled). */
static void
laguna_autoblt_poll(laguna_t *dev, int line)
{
    static const uint16_t start_reg[3] = { 0xde, 0xd4, 0xca };
    int                   band         = (line >> 6) & 0x3f;

    if ((!dev->ab_armed && !dev->ab_vport) || (dev->chip == LAGUNA_5465))
        return;
    for (int w = 0; w < 3; w++) {
        uint8_t st  = dev->mmio[start_reg[w]], sp = dev->mmio[start_reg[w] + 1] & 0x3f;
        int     s   = st & 0x3f, in;
        int     ext = (w == 1) && dev->ab_vport;

        if ((!(dev->ab_armed & (1 << w)) && !ext) || !(st & 0x80) || (s == sp))
            continue;
        in = (s < sp) ? ((band >= s) && (band < sp)) : ((band >= s) || (band < sp));
        if (in) {
            if (ext) {
                dev->ab_vport = 0;
                laguna_autoblt_run(dev, w, dev->ab_vport_y);
            } else {
                dev->ab_armed &= ~(1 << w);
                laguna_s16(dev, 0x40a + w * 4, laguna_r16(dev, 0x40a + w * 4) & ~0x4000);
                laguna_autoblt_run(dev, w, 0);
            }
        }
    }
}

/* The 5464's V-Port (HRM chapter 6, appendix C2) fed by Beige's video input
   (vid_vinput.c: YUYV fields, odd first). A field is stored when the DCLK
   mode (110h 7:6) is not 00b (feature connector) and the capture mode (3:2)
   takes it: 11b both fields, 10b even only, 01b odd only, 00b interlaced
   (odd lines at buffer Y + 1, even at Y, every other line). Buffers 0/1 are
   X 100h/102h (12:8, 256-byte units) and Y 104h/106h (lines of the display
   pitch, HRM 6.3), alternating
   with double buffering (bit 8). The capture window 108h-10Eh is in PCLK
   cycles (two a pixel on an 8-bit bus clocked on one edge) and field lines;
   a stop of 0 takes the whole field (inferred: the decoder's own active
   video). Data is stored as YUV 4:2:2 in the Laguna's U Y0 V Y1 order; X
   decimation (bit 13) keeps every other pixel, teletext capture (bit 24)
   only Y below Video Y Start (114h). Each field sets the external IRQ latch
   (bit 17; INTA# with bit 19) and arms window 2's auto-BitBLT when RESIZEB's
   ARM bit is clear, the even field from the header line after (SRM 4.8). */
static void
laguna_vport_field(void *priv)
{
    laguna_3d_sync((laguna_t *) priv);
    laguna_t *dev  = (laguna_t *) priv;
    uint32_t  mode = dev->mmio[0x110] | (dev->mmio[0x111] << 8) | (dev->mmio[0x112] << 16) | ((uint32_t) dev->mmio[0x113] << 24);
    int       dclk = (mode >> 6) & 3, cm = (mode >> 2) & 3;
    int       odd, cpp, width, lines, xs, xe, ys, ye, vys, b, interl;
    uint32_t  bx, by;

    timer_on_auto(&dev->vin_timer, vinput_field_period(dev->vin));
    vinput_next_field(dev->vin);
    odd = (vinput_field(dev->vin) == 0) ^ !!(mode & 0x1000);

    /* DCLK mode 00b is the feature connector (HRM 6.10, appendix C2 3.2):
       the V-Port pins are the VGA feature connector's, the decoder's ENABLE
       pin (143, ESYNC# there) is not driven, so its outputs stay off and
       its VREF (EDCLK#) never reaches the chip: no external VSYNC, latch or
       IRQ, nothing captured (inferred from the pin table). */
    if (!dclk)
        return;

    dev->vp_ext_irq   = 1;
    dev->vp_vsync_end = tsc + (uint64_t) (TIMER_USEC * 190.0);
    laguna_update_irq(dev);

    if (((cm == 1) && !odd) || ((cm == 2) && odd))
        return;
    /* with a decoder, only what it sends: locked and its outputs on */
    if (!saa711x_output_ready(dev->decoder))
        return;
    interl = (cm == 0);
    if (interl) {
        if (odd)
            dev->vp_frame_odd = 1;
        else if (!dev->vp_frame_odd)
            return; /* interlaced capture starts with an odd field */
    }

    b  = (mode & 0x100) ? dev->vp_buffer : 0;
    bx = laguna_r16(dev, 0x100 + b * 2) & 0x1f00;
    by = laguna_r16(dev, 0x104 + b * 2) & 0x3fff;
    if (interl && odd)
        by++;

    cpp   = ((mode & 0x10) || (dclk == 3)) ? 1 : 2;
    width = vinput_width(dev->vin);
    lines = vinput_field_lines(dev->vin);
    xs    = (laguna_r16(dev, 0x108) & 0x3ff) / cpp;
    xe    = (laguna_r16(dev, 0x10a) & 0x3ff) / cpp;
    ys    = laguna_r16(dev, 0x10c) & 0x1ff;
    ye    = laguna_r16(dev, 0x10e) & 0x1ff;
    vys   = laguna_r16(dev, 0x114) & 0x1ff;
    if (!xe || (xe > width))
        xe = width;
    if (!ye || (ye > lines))
        ye = lines;
    xs &= ~1;

    for (int l = ys; l < ye; l++) {
        const uint8_t *src  = vinput_line(dev->vin, l); /* Y0 U Y1 V */
        int            ttx  = (mode & 0x1000000) && vys && (l < vys);
        int            dec  = (mode & 0x2000) && !ttx;
        uint32_t       a    = (by + (l - ys) * (interl ? 2 : 1)) * (dev->svga.rowoffset << 3) + bx;
        int            step = dec ? 4 : 2;

        laguna_mark(dev, a);
        for (int x = xs; (x + 1) < xe; x += step) {
            const uint8_t *p  = &src[x * 2];
            uint8_t        y1 = (dec && ((x + 2) < xe)) ? src[(x + 2) * 2] : p[2];

            if (ttx) {
                dev->svga.vram[laguna_va(dev, a++)] = p[0];
                dev->svga.vram[laguna_va(dev, a++)] = p[2];
            } else {
                dev->svga.vram[laguna_va(dev, a++)] = p[1];
                dev->svga.vram[laguna_va(dev, a++)] = p[0];
                dev->svga.vram[laguna_va(dev, a++)] = p[3];
                dev->svga.vram[laguna_va(dev, a++)] = y1;
            }
        }
        laguna_mark(dev, a);
    }
    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;

    dev->vp_status = (odd ? 0x08 : 0x00) | (b ? 0x04 : 0x00);
    if ((mode & 0x100) && (!interl || !odd))
        dev->vp_buffer ^= 1;
    if (interl && !odd)
        dev->vp_frame_odd = 0;

    if ((dev->mmio[0xd4] & 0x80) && !(laguna_r16(dev, 0x40e) & 0x4000) && (!interl || !odd)) {
        dev->ab_vport   = 1;
        dev->ab_vport_y = (!odd && !interl && !(laguna_r16(dev, 0x40e) & 1)) ? 1 : 0;
    }
}

/* The signature generator (SR18-SR1A, HRM 4.22-4.23 and appendix B4): SR18
   bit 1 resets it, bit 0 starts it at the next VSYNC; it accumulates one bit
   of every displayed pixel (byte 7:6, bit 4:2) for a frame, then clears
   bit 0 and leaves a 16-bit signature in SR19/SR1A. The pixel bus is the
   pixel as stored in packed modes (the index at 8 bpp: the HRM calls bit 22
   useless there) and the DAC index in VGA modes (found back from the
   palette). Inferred: the signature register is a CRC-16 (x^16 + x^12 + x^5
   + 1) shifting in one bit a pixel from 0. No Cirrus manual gives its taps
   or reset value (checked 2026-12-13: the GD546x HRM and 5465 TRM, the
   GD542x/543x/5446/5480 TRMs -- the 5446's appendix B6 only calls it "a
   feedback shift register" -- and the GD755x SRM), no driver or utility
   found uses it, and no known-good signature was found to fit one against,
   so values will not match a real card's. */
static void
laguna_sg_write(laguna_t *dev, uint8_t val)
{
    svga_t *svga = &dev->svga;

    if (val & 0x02) {
        dev->sg_state       = 0;
        dev->sg_sig         = 0;
        svga->seqregs[0x18] = val & ~0x01;
        return;
    }
    if ((val & 0x01) && !dev->sg_state)
        dev->sg_state = 1;
    else if (!(val & 0x01))
        dev->sg_state = 0;
    svga->seqregs[0x18] = val;
}

static void
laguna_sg_line(laguna_t *dev, uint32_t memaddr, const uint32_t *p)
{
    svga_t  *svga   = &dev->svga;
    int      bitpos = ((svga->seqregs[0x18] >> 6) & 3) * 8 + ((svga->seqregs[0x18] >> 2) & 7);
    int      packed = (dev->vs_control & VSC_EXT_DISP) || (svga->seqregs[0x07] & 0x01);
    int      bpp    = (svga->bpp + 7) >> 3;
    uint16_t sig    = dev->sg_sig;

    if (bpp < 1)
        bpp = 1;
    for (int x = 0; x < svga->hdisp; x++) {
        uint32_t px = 0;
        int      bit;

        if (packed) {
            uint32_t a = memaddr + x * bpp;

            for (int k = 0; k < bpp; k++)
                px |= svga->vram[(a + k) & svga->vram_display_mask] << (8 * k);
        } else if (p) {
            for (int i = 0; i < 256; i++) {
                if ((svga->pallook[i] & 0xffffff) == (p[x] & 0xffffff)) {
                    px = i;
                    break;
                }
            }
        }
        bit = (px >> bitpos) & 1;
        sig = (sig << 1) ^ ((((sig >> 15) ^ bit) & 1) ? 0x1021 : 0);
    }
    dev->sg_sig = sig;
}

static void
laguna_2d_write16(laguna_t *dev, int reg, uint16_t val)
{
    int Bpp = laguna_bpp_bytes(dev);

    switch (reg) {
        case 0x400: /* STATUS: read only */
            return;
        case 0x402:
            dev->blt.control = val & 0x7d0f;
            laguna_s16(dev, reg, dev->blt.control);
            dev->cursor_cache_valid = 0;
            return;
        case 0x404:
            dev->blt.offset_2d = val >> 8;
            break;
        case 0x406:
            dev->blt.timeout   = val & 0x7f;
            dev->blt.tile_ctrl = val >> 8;
            dev->cursor_cache_valid = 0;
            break;

        case 0x520:
        case 0x540:
        case 0x560:
            val = (val & 0x1fff) * Bpp;
            dev->blt.op_x[((reg - 0x520) >> 5) & 3] = val;
            laguna_s16(dev, reg, val);
            laguna_s16(dev, reg + 4, val);
            return;
        case 0x524:
        case 0x544:
        case 0x564:
            dev->blt.op_x[((reg - 0x520) >> 5) & 3] = val;
            laguna_s16(dev, reg, val);
            laguna_s16(dev, reg - 4, val);
            return;
        case 0x522:
        case 0x542:
        case 0x562:
        case 0x526:
        case 0x546:
        case 0x566:
            val &= 0x3fff;
            dev->blt.op_y[((reg - 0x520) >> 5) & 3] = val;
            laguna_s16(dev, (reg & ~4), val);
            laguna_s16(dev, (reg | 4), val);
            return;
        case 0x528:
        case 0x548:
        case 0x568:
            val = (val & 0x7f) * Bpp;
            dev->blt.op_sram[((reg - 0x520) >> 5) & 3] = val & 0x7f;
            break;
        case 0x54a:
        case 0x56a:
            dev->blt.op_msram[((reg - 0x520) >> 5) & 3] = val & 0x1fff;
            break;
        case 0x52a:
            dev->blt.patoff = val & 0x0707;
            break;
        case 0x590:
            dev->blt.clip_ul_x = val;
            break;
        case 0x592:
            dev->blt.clip_ul_y = val;
            break;
        case 0x594:
            dev->blt.clip_lr_x = val;
            break;
        case 0x596:
            dev->blt.clip_lr_y = val;
            break;
        case 0x584:
            dev->blt.drawdef = val;
            break;
        case 0x586:
            dev->blt.bltdef = val;
            break;
        case 0x588:
            dev->blt.monoqw = val & 0x3f;
            break;
        case 0x5e0:
            dev->blt.fgcolor = (dev->blt.fgcolor & 0xffff0000) | val;
            break;
        case 0x5e2:
            dev->blt.fgcolor = (dev->blt.fgcolor & 0x0000ffff) | (val << 16);
            break;
        case 0x5e4:
            dev->blt.bgcolor = (dev->blt.bgcolor & 0xffff0000) | val;
            break;
        case 0x5e6:
            dev->blt.bgcolor = (dev->blt.bgcolor & 0x0000ffff) | (val << 16);
            break;
        case 0x5e8:
            dev->blt.bitmask = (dev->blt.bitmask & 0xffff0000) | val;
            break;
        case 0x5ea:
            dev->blt.bitmask = (dev->blt.bitmask & 0x0000ffff) | (val << 16);
            break;

        /* RESIZEA-C_opRDRAM (5462/5464): X in 408h/40Ch/410h, Y and the
           TRIGGER (31) / ARM (30) bits in the high halves. */
        case 0x40a:
        case 0x40e:
        case 0x412:
            if (dev->chip != LAGUNA_5465) {
                int w = (reg - 0x40a) >> 2;

                laguna_s16(dev, reg, val & 0x7fff);
                if (val & 0x4000)
                    dev->ab_armed |= 1 << w;
                else
                    dev->ab_armed &= ~(1 << w);
                if (val & 0x8000)
                    laguna_autoblt_run(dev, w, 0);
                return;
            }
            break;

        case 0x50e: /* LNCNTL */
            dev->stretch_last = 0;
            break;
        case 0x510: /* STRETCH_CNTL */
            dev->stretch_last = 1;
            break;

        /* Extents: _XEX start on the X half, _EX on the Y half; the R
           forms (608h/708h, 628h/728h) are resize BitBLTs. */
        case 0x600:
        case 0x604:
        case 0x608:
            dev->blt.ext_x = (val & 0xfff) * Bpp;
            laguna_s16(dev, reg, dev->blt.ext_x);
            if (reg == 0x608)
                laguna_resize_blt(dev, 0);
            else
                laguna_blt_start(dev, 0);
            return;
        case 0x620:
        case 0x628:
            dev->blt.ext_x = val & 0x1fff;
            laguna_s16(dev, reg, val);
            if (reg == 0x628)
                laguna_resize_blt(dev, 1);
            else
                laguna_blt_start(dev, 1);
            return;
        case 0x700:
        case 0x704:
        case 0x708:
            dev->blt.ext_x = (val & 0xfff) * Bpp;
            laguna_s16(dev, reg, dev->blt.ext_x);
            return;
        case 0x720:
        case 0x728:
            dev->blt.ext_x = val & 0x1fff;
            break;
        case 0x602:
        case 0x606:
        case 0x60a:
        case 0x622:
        case 0x62a:
            dev->blt.ext_y = val & 0x1fff;
            break;
        case 0x702:
        case 0x706:
        case 0x70a:
        case 0x722:
        case 0x72a:
            dev->blt.ext_y = val & 0x1fff;
            laguna_s16(dev, reg, val);
            if ((reg & ~0x20) == 0x70a)
                laguna_resize_blt(dev, (reg & 0x20) != 0);
            else
                laguna_blt_start(dev, (reg & 0x20) != 0);
            return;

        default:
            break;
    }
    laguna_s16(dev, reg, val);
}

static uint16_t
laguna_2d_read16(laguna_t *dev, int reg)
{
    switch (reg) {
        case 0x400:
            return (dev->blt.rdq_pos < dev->blt.rdq_count) ? 0x8000 : 0x0000;
        case 0x402:
            return dev->blt.control;
        case 0x404:
            return 0x19 | (dev->blt.offset_2d << 8);
        case 0x406:
            return dev->blt.timeout | (dev->blt.tile_ctrl << 8);
        default:
            return laguna_r16(dev, reg);
    }
}

/* ------------------------------------------------------------------------ */
/* Low MMIO registers (000h-3FFh)                                           */
/* ------------------------------------------------------------------------ */

static void
laguna_low_write8(laguna_t *dev, int reg, uint8_t val)
{
    svga_t *svga = &dev->svga;

    if (reg < 0x80) {
        if (!(reg & 3)) {
            uint8_t idx = reg >> 2;

            svga->crtcreg = idx;
            laguna_out(0x3d5, val, dev);
        }
        return;
    }

    switch (reg) {
        case 0x80:
            laguna_out(0x3c2, val, dev);
            return;
        case 0x84:
            svga->seqregs[0x0e] = val;
            laguna_recalc(dev);
            return;
        case 0x88:
            svga->seqregs[0x1e] = val;
            laguna_recalc(dev);
            return;
        case 0x8c:
            dev->bclk = val;
            return;
        case 0x90:
            laguna_sg_write(dev, val);
            return;
        case 0xa0:
            laguna_out(0x3c6, val, dev);
            return;
        case 0xa4:
            laguna_out(0x3c7, val, dev);
            return;
        case 0xa8:
            laguna_out(0x3c8, val, dev);
            return;
        case 0xac:
            laguna_out(0x3c9, val, dev);
            return;
        case 0xb0:
            dev->pal_state = val & 0xc8;
            dev->ext_pos   = 0;
            return;
        default:
            break;
    }

    if ((reg >= 0x300) && (reg < 0x400)) {
        laguna_cfg_write(dev, reg & 0xff, val);
        return;
    }

    /* The 5465 moved the scanline counter, the secondary start address and
       the multi-buffer control to C4h, D8h and ECh (its DirectDraw driver,
       CLGDD32.DLL; the 5462/5464 have them at 140h, 144h and 148h). */
    if (dev->chip == LAGUNA_5465) {
        if ((reg & ~1) == 0xd8)
            reg = 0x144 | (reg & 1);
        else if (reg == 0xec)
            reg = 0x148;
    }

    dev->mmio[reg] = val;

    switch (reg & ~1) {
        case 0xc0:
            dev->format = laguna_r16(dev, 0xc0);
            svga->fullchange = svga->monitor->mon_changeframecount;
            laguna_recalc(dev);
            laguna_update_cursor(dev);
            break;
        case 0xe0:
            dev->cursor_x = laguna_r16(dev, 0xe0);
            laguna_update_cursor(dev);
            break;
        case 0xe2:
            dev->cursor_y = laguna_r16(dev, 0xe2);
            laguna_update_cursor(dev);
            break;
        case 0xe4:
            dev->cursor_preset = laguna_r16(dev, 0xe4);
            laguna_update_cursor(dev);
            break;
        case 0xe6:
            dev->misc_ctrl = laguna_r16(dev, 0xe6);
            laguna_update_cursor(dev);
            break;
        case 0xe8:
            dev->cursor_addr = laguna_r16(dev, 0xe8);
            break;
        case 0xea:
            dev->dttc = laguna_r16(dev, 0xea);
            laguna_recalc(dev);
            break;
        case 0x144:
            /* The secondary start address takes effect at the next vertical
               sync (PF_STATUS_3D bit 3 until then). */
            dev->ssa = laguna_r16(dev, 0x144);
            dev->mbuf_ctrl |= 0x01;
            dev->mbuf_pending = 1;
            break;
        case 0x148:
            /* bit 0, SSA_ARM, may be written directly (HRM 4.36): it is the
               switch PF_STATUS_3D bit 3 and WAIT_ON_!ARM see, cleared at VBLANK */
            dev->mbuf_ctrl    = (dev->mbuf_ctrl & 0xc0) | (dev->mmio[0x148] & 0x33);
            dev->mbuf_pending = dev->mbuf_ctrl & 0x01;
            laguna_recalc(dev);
            break;
        case 0x112:
            /* V-Port Mode 23:16: bit 18 a strobe clearing the external
               IRQ, 17/16 read only */
            if (reg == 0x112) {
                if (val & 0x04)
                    dev->vp_ext_irq = 0;
                dev->mmio[0x112] = val & 0xf8;
                laguna_update_irq(dev);
            }
            break;
        case 0x200:
            dev->rif_ctrl = laguna_r16(dev, 0x200);
            break;
        case 0x202:
            dev->rac_ctrl = laguna_r16(dev, 0x202) & ~0x0100;
            break;
        case 0x204:
            dev->rambus_trans = laguna_r16(dev, 0x204);
            break;
        case 0x280:
            dev->serial = laguna_r16(dev, 0x280);
            i2c_gpio_set(dev->i2c, !!(dev->serial & 0x80), !!(dev->serial & 0x01));
            break;
        case 0x2c0:
            if (dev->chip == LAGUNA_5465)
                dev->bclk = dev->mmio[0x2c0];
            break;
        case 0x2c4:
            dev->tile_ctrl65 = laguna_r16(dev, 0x2c4);
            laguna_recalc(dev);
            break;
        default:
            break;
    }
}

static uint8_t
laguna_low_read8(laguna_t *dev, int reg)
{
    svga_t *svga = &dev->svga;

    if (reg < 0x80) {
        if (!(reg & 3)) {
            svga->crtcreg = reg >> 2;
            return laguna_in(0x3d5, dev);
        }
        return 0x00;
    }

    if (dev->chip == LAGUNA_5465) {
        if ((reg & ~1) == 0xc4)
            reg = 0x140 | (reg & 1);
        else if ((reg & ~1) == 0xd8)
            reg = 0x144 | (reg & 1);
        else if (reg == 0xec)
            reg = 0x148;
    }

    switch (reg) {
        case 0x80:
            return svga->miscout;
        case 0x84:
            return svga->seqregs[0x0e];
        case 0x88:
            return svga->seqregs[0x1e];
        case 0x8c:
            return dev->bclk;
        case 0x90:
            return svga->seqregs[0x18];
        case 0x94:
            return svga->seqregs[0x19];
        case 0x98:
            return svga->seqregs[0x1a];
        case 0xa0:
            return laguna_in(0x3c6, dev);
        case 0xa4:
            return laguna_in(0x3c7, dev);
        case 0xa8:
            return laguna_in(0x3c8, dev);
        case 0xac:
            return laguna_in(0x3c9, dev);
        case 0xb0:
            return dev->pal_state | ((svga->dac_pos) & 3);
        case 0x140:
            return laguna_scanline(dev) & 0xff;
        case 0x141:
            return (laguna_scanline(dev) >> 8) & 0x0f;
        case 0x148: {
            /* bit 7 VBLANK (from the end of the display to the next frame);
               bit 6 VSYNC, set by its leading edge and cleared by its end or
               by reading this register (HRM 4.36) */
            uint8_t ret = (dev->mbuf_ctrl & 0x33) | (laguna_in_vblank(dev) ? 0x80 : 0x00);
            if (laguna_in_vsync(dev) && !dev->mbuf_vs_read) {
                ret |= 0x40;
                dev->mbuf_vs_read = 1;
            }
            return ret;
        }
        case 0x1fe: /* GPIO configuration (RA[6:4] straps, HRM 10.4): 011b, GPIO disabled */
            return 0x03;
        case 0x1ff:
            return 0x00;
        case 0x1fc: /* GPIO timing: read/write */
        case 0x1fd:
            return dev->mmio[reg];
        case 0x110:
            /* V-Port Mode: bit 5 reads PRESENT#, low with a decoder (the
               video input) on the V-Port (5464 only: the 5465 has no 110h) */
            if (dev->chip != LAGUNA_5464)
                return dev->mmio[0x110];
            return (dev->mmio[0x110] & ~0x20) | ((dev->vin || dev->decoder) ? 0x00 : 0x20);
        case 0x111:
            return (dev->mmio[0x111] & ~0x0c) | dev->vp_status;
        case 0x112:
            return dev->mmio[0x112] | (dev->vp_ext_irq ? 0x02 : 0x00) | ((tsc < dev->vp_vsync_end) ? 0x01 : 0x00);
        case 0x200:
            return dev->rif_ctrl & 0xff;
        case 0x201:
            return dev->rif_ctrl >> 8;
        case 0x202:
            return (dev->rac_ctrl | 0x0100) & 0xff;
        case 0x203:
            return (dev->rac_ctrl | 0x0100) >> 8;
        case 0x204:
            return dev->rambus_trans & 0xff;
        case 0x205:
            return dev->rambus_trans >> 8;
        case 0x280:
            return (dev->serial & 0x81);
        case 0x281: {
            uint8_t ret = 0;

            if (i2c_gpio_get_scl(dev->i2c) && (dev->serial & 0x80))
                ret |= 0x80;
            if (i2c_gpio_get_sda(dev->i2c) && (dev->serial & 0x01))
                ret |= 0x01;
            return ret;
        }
        case 0x2c0:
            return dev->bclk;
        default:
            break;
    }

    if ((reg >= 0x300) && (reg < 0x400))
        return laguna_cfg_read(dev, reg & 0xff);
    /* GPIO data (180h-1FBh): the port is strapped off and nothing answers
       (inferred: a floating bus) */
    if ((reg >= 0x180) && (reg < 0x1fc))
        return 0xff;

    return dev->mmio[reg];
}

/* ------------------------------------------------------------------------ */
/* Prefetch unit and execution engine (display lists)                       */
/* ------------------------------------------------------------------------ */

static void     laguna_reg_write(laguna_t *dev, int reg, uint32_t val, int size);
static uint32_t laguna_reg_read(laguna_t *dev, int reg, int size);

#define PF_MODE_IDLE 0
#define PF_MODE_RUN  1
#define PF_MODE_WAIT 2

#define LAGUNA_PF_BUDGET 262144 /* instructions per run before yielding */

static inline uint32_t
laguna_r3d32(const laguna_t *dev, int r)
{
    r &= 0xffc;
    return dev->regs3d[r] | (dev->regs3d[r + 1] << 8) | (dev->regs3d[r + 2] << 16) | ((uint32_t) dev->regs3d[r + 3] << 24);
}

static inline void
laguna_s3d32(laguna_t *dev, int r, uint32_t v)
{
    r &= 0xffc;
    dev->regs3d[r]     = v;
    dev->regs3d[r + 1] = v >> 8;
    dev->regs3d[r + 2] = v >> 16;
    dev->regs3d[r + 3] = v >> 24;
}

/* Host memory as the prefetch engine sees it: PF_BASE_ADDR_3D bit 0 picks a
   4 KB page table of physical page addresses, else a contiguous buffer. */
static uint32_t
laguna_pf_phys(laguna_t *dev, uint32_t off)
{
    uint32_t base = laguna_r3d32(dev, 0x400);

    off &= 0x3ffffc;
    if (base & 1) {
        uint32_t pte;

        dma_bm_read((base & ~0xfff) + ((off >> 12) << 2), (uint8_t *) &pte, 4, 4);
        return (pte & ~0xfff) | (off & 0xfff);
    }
    return (base & ~0xfff) + off;
}

static uint32_t
laguna_pf_swap(laguna_t *dev, uint32_t v)
{
    switch ((laguna_r3d32(dev, 0x440) >> 8) & 3) {
        case 1:
            return ((v & 0x00ff00ff) << 8) | ((v >> 8) & 0x00ff00ff);
        case 2:
        case 3:
            return (v >> 24) | ((v >> 8) & 0xff00) | ((v << 8) & 0xff0000) | (v << 24);
        default:
            return v;
    }
}

static uint32_t
laguna_pf_read(laguna_t *dev, uint32_t off)
{
    uint32_t v;

    dma_bm_read(laguna_pf_phys(dev, off), (uint8_t *) &v, 4, 4);
    return laguna_pf_swap(dev, v);
}

static void
laguna_pf_write(laguna_t *dev, uint32_t off, uint32_t v)
{
    v = laguna_pf_swap(dev, v);
    dma_bm_write(laguna_pf_phys(dev, off), (uint8_t *) &v, 4, 4);
}

/* The events TEST and WAIT look at (EVENT_MASK, 3D Programmer's Guide
   table 3-42). Everything runs at once, so the engines are never busy. */
static uint32_t
laguna_pf_events(laguna_t *dev)
{
    uint32_t ev = 0;

    if (laguna_in_vsync(dev))
        ev |= 0x003; /* CRT_VSYNC, CRT_EVSYNC */
    if (dev->line_cmp_flag)
        ev |= 0x004;
    if (!dev->mbuf_pending)
        ev |= 0x008; /* the display buffer switch has happened */
    if (dev->z_compare_flag)
        ev |= 0x010;
    if (dev->regs3d[0x425] & 0x04)
        ev |= 0x400; /* DISPLAY_LIST_SWITCH (PF_STATUS_3D bit 10) */
    /* The engine events 5-9 (command FIFO, BitBLT, HostXY, execution and
       polygon engines) read true when idle: the 5465 driver ends its lists
       with WAIT_AND 3E0h to wait for every engine to finish. */
    ev |= 0x3e0;
    /* Bit 11: the 5465's event mask is 12 bits wide (its driver polls and
       waits on 0BE0h); 3DMark 99 hung at "loading" on a list waiting for it.
       Taken as one more engine-idle event (inferred). */
    ev |= 0x800;
    return ev;
}

static int
laguna_pf_cond(laguna_t *dev, uint32_t inst)
{
    uint32_t mask = inst & 0xfff;
    uint32_t ev   = laguna_pf_events(dev) & mask;
    int      and  = !!(inst & (1u << 25));
    int      not  = !!(inst & (1u << 24));
    int      r;

    if (not)
        ev = ~ev & mask;
    if (and)
        r = (ev == mask);
    else
        r = (ev != 0);
    return r;
}

static void
laguna_pf_irq(laguna_t *dev)
{
    dev->pf_status_irq = 1;
    if (laguna_r3d32(dev, 0x404) & 0x04) {
        dev->pf_irq = 1;
        laguna_update_irq(dev);
    }
}

/* A register in another unit, for WRITE_DEV_REGS and READ_DEV_REGS: the
   module (table 3-43) and the byte address within it -- the register's
   MMIO offset (the 5465 driver writes the 2D COMMAND port as module 5,
   address 480h, and MBLTEXTR_EX as 728h). */
static int
laguna_pf_dev_reg(laguna_t *dev, int module, int addr, uint32_t *fb)
{
    *fb = 0;
    switch (module) {
        case 0: /* VGAMEM: the low register block (VGA, pipeline, cursor) */
            return addr & 0x3fc;
        case 2: /* VPORT */
            return 0x100 | (addr & 0xfc);
        case 4: /* MISC: Rambus, serial, GPIO */
            return 0x200 | (addr & 0x1fc);
        case 5: /* ENG2D */
            return 0x400 | (addr & 0x3fc);
        case 6: /* HD: the 2D host data port */
            return 0x800;
        case 9: /* ENG3D */
            return 0x4000 | (addr & 0x1fc);
        case 10: /* HOST_XY */
            return 0x4200 | (addr & 0xfc);
        case 11: /* HDATA_3D */
            return 0x4800;
        case 7: /* FB: PF_FB_SEG_3D selects a 2 KB segment */
            *fb = 1;
            laguna_3d_sync(dev);
            return ((laguna_r3d32(dev, 0x40c) & 0x7ff) << 11) | (addr & 0x7fc);
        default:
            return -1;
    }
}

static void laguna_3d_draw(laguna_t *dev, uint32_t inst);
static void laguna_3d_load_params(laguna_t *dev, uint32_t inst, const uint32_t *p, int n);

/* Executes one instruction with its parameter words. Returns 0 to go on, 1
   when the engine stops (IDLE), 2 when it waits for an event. */
static int
laguna_pf_exec(laguna_t *dev, uint32_t inst, const uint32_t *p, int n, int from_list)
{
    int op = inst >> 27;

    if (laguna_log_level >= 3)
        laguna_log("Laguna: PF %06x: %08x (%d words)\n", dev->pf_pc, inst, n);

    switch (op) {
        case 0x00: /* DRAW_POINT */
        case 0x01: /* DRAW_LINE */
        case 0x02: /* DRAW_POLY */
            laguna_3d_load_params(dev, inst, p, n);
            laguna_3d_draw(dev, inst);
            break;

        case 0x03: { /* WRITE_REGISTER */
            int base = (inst & 0x1000) ? 0x100 : 0x000;
            int addr = base + (((inst >> 6) & 0x3f) << 2);

            for (int i = 0; i < n; i++)
                laguna_reg_write(dev, 0x4000 | ((addr + (i << 2)) & 0xffc), p[i], 4);
            break;
        }

        case 0x05: { /* WRITE_DEV_REGS */
            int      module = (inst >> 21) & 0x1f;
            int      be     = ~(inst >> 17) & 0x0f; /* active low, as C/BE# */
            int      addr   = (inst >> 6) & 0x7ff;
            uint32_t fb;

            for (int i = 0; i < n; i++) {
                int reg = laguna_pf_dev_reg(dev, module, addr + ((module == 6 || module == 11) ? 0 : (i << 2)), &fb);

                if (laguna_log_level >= 3)
                    laguna_log("Laguna: PF WRITE_DEV_REGS module %d reg %04x <- %08x be %x\n", module, reg, p[i], be);
                if (reg < 0)
                    continue;
                if (fb) {
                    for (int k = 0; k < 4; k++)
                        if (be & (1 << k))
                            dev->svga.vram[laguna_va(dev, reg + k)] = p[i] >> (k * 8);
                    laguna_mark(dev, reg);
                } else if (be == 0x0f)
                    laguna_reg_write(dev, reg, p[i], 4);
                else {
                    for (int k = 0; k < 4; k++)
                        if (be & (1 << k))
                            laguna_reg_write(dev, reg + k, (p[i] >> (k * 8)) & 0xff, 1);
                }
            }
            break;
        }

        case 0x04:   /* READ_REGISTER */
        case 0x06: { /* READ_DEV_REGS */
            int      module = (op == 0x04) ? 9 : ((inst >> 21) & 0x1f);
            int      addr   = (op == 0x04) ? (((inst & 0x1000) ? 0x100 : 0) + (((inst >> 6) & 0x3f) << 2)) : ((inst >> 6) & 0x7ff);
            int      cnt    = (op == 0x04) ? (inst & 0x3f) : 1;
            uint32_t fb;

            if (!cnt)
                cnt = 1;
            for (int i = 0; i < cnt; i++) {
                int      reg = laguna_pf_dev_reg(dev, module, addr + (i << 2), &fb);
                uint32_t v   = 0;
                uint32_t d   = laguna_r3d32(dev, 0x408);

                if (fb)
                    v = *(uint32_t *) &dev->svga.vram[laguna_va(dev, reg) & ~3];
                else if (reg >= 0)
                    v = (reg == 0x4404) ? laguna_r3d32(dev, 0x404) : laguna_reg_read(dev, reg, 4);
                laguna_pf_write(dev, d & 0x3ffffc, v);
                if (laguna_log_level >= 3)
                    laguna_log("Laguna: PF READ_DEV_REGS module %d reg %04x = %08x -> host %06x\n", module, reg, v, d & 0x3ffffc);
                if (!(d & 1))
                    laguna_s3d32(dev, 0x408, (d & ~0x3ffffc) | ((d + 4) & 0x3ffffc));
            }
            break;
        }

        case 0x07: /* BRANCH */
            dev->pf_pc = inst & 0x3ffffc;
            break;
        case 0x08: /* C_BRANCH */
            if (dev->pf_cflag)
                dev->pf_pc = inst & 0x3ffffc;
            break;
        case 0x09: /* NC_BRANCH */
            if (!dev->pf_cflag)
                dev->pf_pc = inst & 0x3ffffc;
            break;
        case 0x0a: /* CALL */
            dev->pf_ret = dev->pf_pc;
            dev->pf_pc  = inst & 0x3ffffc;
            break;
        case 0x0b: /* WRITE_DEST_ADDR */
            laguna_s3d32(dev, 0x408, inst & 0x3fffff);
            break;

        case 0x0d: /* IDLE, IDLE_INT, NOP, RETURN, RETURN_INT, CLEAR */
            switch ((inst >> 22) & 0x0f) {
                case 0x0: /* IDLE */
                    return 1;
                case 0x1: /* IDLE_INT */
                    laguna_pf_irq(dev);
                    return 1;
                case 0x3: /* RETURN */
                case 0x4: /* RETURN_INT */
                    dev->pf_pc = dev->pf_ret;
                    break;
                case 0x5: /* CLEAR: the execution engine's registers */
                    memset(&dev->regs3d[0x000], 0, 0x100);
                    break;
                default: /* NOP */
                    break;
            }
            break;

        case 0x0e: /* WAIT */
            if (!laguna_pf_cond(dev, inst)) {
                if (laguna_log_level >= 1)
                    laguna_log("Laguna: PF WAIT %08x at %06x, events %03x\n", inst, dev->pf_pc, laguna_pf_events(dev));
                dev->pf_wait = inst;
                return 2;
            }
            break;

        case 0x0f: /* CLEAR_INT / SET_INT: event interrupt enables */
            if (inst & (1u << 25))
                dev->pf_int_en |= inst & 0x1f;
            else
                dev->pf_int_en &= ~(inst & 0x1f);
            break;

        case 0x10: /* TEST */
            dev->pf_cflag = laguna_pf_cond(dev, inst);
            break;

        case 0x11: /* WRITE_PREFETCH_CONTROL: PF_CTL_3D or PF_FB_SEG_3D */
            if (inst & (1u << 25))
                laguna_s3d32(dev, 0x40c, inst & 0x7ff);
            else
                laguna_s3d32(dev, 0x404, (laguna_r3d32(dev, 0x404) & 0xffff0000) | (inst & 0xffff));
            break;

        default:
            laguna_log("Laguna: PF unknown instruction %08x at %06x\n", inst, dev->pf_pc);
            if (from_list)
                return 1;
            break;
    }
    return 0;
}

/* The number of parameter words after an instruction. */
static inline int
laguna_pf_nparams(uint32_t inst)
{
    switch (inst >> 27) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x05:
            return inst & 0x3f;
        case 0x0d:
            /* NOP with a count: the 5465 driver puts data in its lists
               behind 6880000Bh (eleven words of pattern and clip values)
               and runs on past them -- taken as words the NOP skips
               (inferred; the HRM's NOP has 21:0 zero). 3DMark 99 ran the
               data as instructions and hung on a WAIT it made. */
            return (((inst >> 22) & 0x0f) == 2) ? (inst & 0x3f) : 0;
        default:
            return 0;
    }
}

/* Runs the display list from PF_INST_ADDR until it idles or waits. */
static void
laguna_pf_run(laguna_t *dev)
{
    uint32_t p[64];

    if (dev->pf_mode == PF_MODE_WAIT) {
        if (!laguna_pf_cond(dev, dev->pf_wait))
            return;
        dev->pf_mode = PF_MODE_RUN;
    }
    if (dev->pf_running)
        return; /* reentered from an instruction (WRITE_DEV_REGS) */
    dev->pf_running = 1;

    for (int budget = LAGUNA_PF_BUDGET; budget > 0; budget--) {
        uint32_t inst = laguna_pf_read(dev, dev->pf_pc);
        int      n    = laguna_pf_nparams(inst);
        int      r;

        for (int i = 0; i < n; i++)
            p[i] = laguna_pf_read(dev, dev->pf_pc + 4 + (i << 2));
        dev->pf_pc = (dev->pf_pc + 4 + (n << 2)) & 0x3ffffc;
        r          = laguna_pf_exec(dev, inst, p, n, 1);
        if (r == 1) {
            dev->pf_mode = PF_MODE_IDLE;
            break;
        }
        if (r == 2) {
            dev->pf_mode = PF_MODE_WAIT;
            break;
        }
    }
    laguna_s3d32(dev, 0x420, dev->pf_pc);
    dev->pf_running = 0;
    if (dev->pf_mode == PF_MODE_RUN)
        laguna_log("Laguna: display list still running at %06x after %d instructions\n", dev->pf_pc, LAGUNA_PF_BUDGET);
}

/* An instruction written to PF_INST_3D in coprocessor mode. */
static void
laguna_pf_inst_write(laguna_t *dev, uint32_t inst)
{
    int op = inst >> 27;

    if ((op >= 0x07) && (op <= 0x0a)) {
        if (!(laguna_r3d32(dev, 0x404) & 1))
            return; /* Enable_Instruction_Fetch clear */
        if (laguna_log_level >= 2)
            laguna_log("Laguna: display list start %08x base %08x\n", inst, laguna_r3d32(dev, 0x400));
        if (dev->tex_host)
            dev->tex_valid = 0; /* host texture maps may have been rewritten */
        dev->pf_pc   = 0;
        dev->pf_mode = PF_MODE_RUN;
        laguna_pf_exec(dev, inst, NULL, 0, 0);
        laguna_pf_run(dev);
        return;
    }
    if ((op == 0x0d) && (((inst >> 22) & 0x0f) <= 1)) {
        dev->pf_mode = PF_MODE_IDLE;
        if (inst & 0x00400000)
            laguna_pf_irq(dev);
        return;
    }
    laguna_pf_exec(dev, inst, NULL, 0, 0);
}

/* HOST_3D_DATA_PORT (4800h-4BFFh): instructions and their parameters from
   the host, in coprocessor mode. */
static void
laguna_3d_port_write(laguna_t *dev, uint32_t val)
{
    if (!dev->hp_need) {
        dev->hp_inst = val;
        dev->hp_have = 0;
        dev->hp_need = laguna_pf_nparams(val);
        if (!dev->hp_need) {
            laguna_pf_exec(dev, val, NULL, 0, 0);
            return;
        }
        return;
    }
    dev->hp_params[dev->hp_have++] = val;
    if (dev->hp_have >= dev->hp_need) {
        dev->hp_need = 0;
        laguna_pf_exec(dev, dev->hp_inst, dev->hp_params, dev->hp_have, 0);
    }
}

/* CRT events: a waiting display list may go on. */
static void
laguna_pf_crt_event(laguna_t *dev, uint32_t ev)
{
    if (dev->pf_int_en & ev & 0x1f)
        laguna_pf_irq(dev);
    if (dev->pf_mode == PF_MODE_WAIT)
        laguna_pf_run(dev);
}

/* CONTROL_MASK_3D (4100h): each bit write-protects fields of the control
   registers (HRM 9.2.1's list; it names TX_CTL0 bit 5 for mask bit 3, read
   here as bit 3, Tex_U_Ovf_Sat_En -- bits 6:4 are mask bit 4's). */
static uint32_t
laguna_3d_protected(uint32_t cm, int reg)
{
    static const struct {
        uint16_t reg;
        uint8_t  bit;
        uint32_t mask;
    } map[] = {
        { 0x160, 31, 0x80000000 }, { 0x164, 31, 0x80000000 },
        { 0x104, 28, 0x70000000 }, { 0x120, 28, 0xf0000000 },
        { 0x128, 27, 0x08000000 }, { 0x128, 26, 0x04000000 },
        { 0x104, 25, 0x06000000 }, { 0x128, 25, 0x02000000 },
        { 0x104, 24, 0x01000000 }, { 0x108, 24, 0xff000000 }, { 0x10c, 24, 0xff000000 },
        { 0x110, 24, 0xff000000 }, { 0x114, 24, 0x0f000000 }, { 0x120, 24, 0x03000000 },
        { 0x128, 24, 0x01000000 },
        { 0x120, 22, 0x00400000 }, { 0x120, 21, 0x00200000 },
        { 0x104, 20, 0x00f00000 }, { 0x120, 20, 0x00100000 },
        { 0x120, 19, 0x00080000 }, { 0x120, 18, 0x00040000 }, { 0x120, 17, 0x00020000 },
        { 0x104, 16, 0x00010000 }, { 0x114, 16, 0x000f0000 }, { 0x118, 16, 0x1fe00000 },
        { 0x120, 16, 0x00010000 }, { 0x124, 16, 0x1ff00000 }, { 0x160, 16, 0x07ff0000 },
        { 0x164, 16, 0x07ff0000 },
        { 0x104, 15, 0x00008000 }, { 0x114, 15, 0x00008000 }, { 0x160, 15, 0x00008000 },
        { 0x164, 15, 0x00008000 },
        { 0x114, 14, 0x00004000 },
        { 0x104, 13, 0x00006000 }, { 0x114, 13, 0x00002000 },
        { 0x104, 11, 0x00001800 },
        { 0x104, 10, 0x00000400 }, { 0x104, 9, 0x00000200 },
        { 0x104, 8, 0x00000100 }, { 0x120, 8, 0x00000700 },
        { 0x104, 7, 0x00000080 }, { 0x120, 7, 0x00000080 },
        { 0x104, 6, 0x00000040 }, { 0x104, 5, 0x00000020 },
        { 0x104, 4, 0x00000010 }, { 0x120, 4, 0x00000070 }, { 0x168, 4, 0x00000070 },
        { 0x120, 3, 0x00000008 },
        { 0x104, 0, 0x00000007 }, { 0x108, 0, 0x00ffffff }, { 0x10c, 0, 0x00ffffff },
        { 0x110, 0, 0x000000ff }, { 0x114, 0, 0x00001fc0 }, { 0x118, 0, 0x00001fe0 },
        { 0x120, 0, 0x00000007 }, { 0x124, 0, 0x00001fe0 }, { 0x128, 0, 0x00ffffff },
        { 0x12c, 0, 0x00ffffff }, { 0x130, 0, 0x00ffffff }, { 0x134, 0, 0x00ffffff },
        { 0x138, 0, 0x0000ffff }, { 0x160, 0, 0x000007ff }, { 0x164, 0, 0x000007ff },
    };
    uint32_t prot = 0;

    if (!cm)
        return 0;
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if ((map[i].reg == reg) && (cm & (1u << map[i].bit)))
            prot |= map[i].mask;
    }
    return prot;
}

static void
laguna_3d_reg_write(laguna_t *dev, int r, uint32_t val, int size)
{
    if (r >= 0x800) {
        if ((r < 0xc00) && (size == 4))
            laguna_3d_port_write(dev, val);
        return; /* HOST_TEXTURE_DATA_PORT: not yet */
    }

    if ((r >= 0x104) && (r < 0x16c)) {
        uint32_t prot = laguna_3d_protected(laguna_r3d32(dev, 0x100), r & ~3);

        if (prot) {
            uint32_t old = laguna_r3d32(dev, r & ~3);
            uint32_t nv  = old;

            for (int i = 0; i < size; i++) {
                int sh = ((r & 3) + i) << 3;

                nv = (nv & ~(0xffu << sh)) | (((val >> (i * 8)) & 0xff) << sh);
            }
            laguna_s3d32(dev, r & ~3, (nv & ~prot) | (old & prot));
            r &= ~3;
            size = 4;
            val  = laguna_r3d32(dev, r);
            goto stored;
        }
    }

    for (int i = 0; i < size; i++)
        dev->regs3d[(r + i) & 0xfff] = val >> (i * 8);
stored:

    switch (r & ~3) {
        case 0x210: /* HXY_BASE1_*: a host texture map may have moved or changed */
        case 0x214:
        case 0x218:
        case 0x21c:
            if (dev->tex_host)
                dev->tex_valid = 0;
            break;
        case 0x0fc: /* OPCODE_3D: start the execution engine */
            if ((r & 3) + size >= 4)
                laguna_3d_draw(dev, laguna_r3d32(dev, 0x0fc));
            break;
        case 0x424: /* PF_STATUS_3D: only Display_List_Switch is writable */
            if (dev->pf_mode == PF_MODE_WAIT)
                laguna_pf_run(dev);
            break;
        case 0x480: /* PF_INST_3D */
            if ((r & 3) + size >= 4)
                laguna_pf_inst_write(dev, laguna_r3d32(dev, 0x480));
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------ */
/* 3D engine                                                                */
/* ------------------------------------------------------------------------ */

/* DRAW_POLYGON's parameter order (3D Programmer's Guide table 3-56): the
   execution engine registers, and the conditions that skip them. */
#define SK_MAPPED  0x01 /* CLUT mapped colour: no green or blue */
#define SK_SHADE   0x02 /* no Gouraud shading: no colour deltas */
#define SK_Z       0x04 /* Z off */
#define SK_WIDTH   0x08 /* no initial width */
#define SK_TEX     0x10 /* texture off */
#define SK_PERSP   0x20 /* perspective off */
#define SK_ALPHA   0x40 /* ALPHA_LOAD off */
#define SK_POINT   0x80 /* not used by DRAW_POINT */

static const struct {
    uint8_t reg;
    uint8_t skip;
} laguna_poly_params[] = {
    { 0x00, 0 },                             /* X_3D */
    { 0x04, 0 },                             /* Y_3D */
    { 0x08, 0 },                             /* R_3D */
    { 0x0c, SK_MAPPED },                     /* G_3D */
    { 0x10, SK_MAPPED },                     /* B_3D */
    { 0x14, SK_POINT },                      /* DX_MAIN_3D */
    { 0x18, SK_POINT },                      /* Y_COUNT_3D */
    { 0x1c, SK_POINT | SK_WIDTH },           /* WIDTH1_3D */
    { 0x20, SK_POINT | SK_WIDTH },           /* WIDTH2_3D */
    { 0x24, SK_POINT },                      /* DWIDTH1_3D */
    { 0x28, SK_POINT },                      /* DWIDTH2_3D */
    { 0x2c, SK_POINT | SK_SHADE },           /* DR_MAIN_3D */
    { 0x30, SK_POINT | SK_SHADE | SK_MAPPED }, /* DG_MAIN_3D */
    { 0x34, SK_POINT | SK_SHADE | SK_MAPPED }, /* DB_MAIN_3D */
    { 0x38, SK_POINT | SK_SHADE },           /* DR_ORTHO_3D */
    { 0x3c, SK_POINT | SK_SHADE | SK_MAPPED }, /* DG_ORTHO_3D */
    { 0x40, SK_POINT | SK_SHADE | SK_MAPPED }, /* DB_ORTHO_3D */
    { 0x44, SK_Z },                          /* Z_3D */
    { 0x48, SK_POINT | SK_Z },               /* DZ_MAIN_3D */
    { 0x4c, SK_POINT | SK_Z },               /* DZ_ORTHO_3D */
    { 0x50, SK_TEX },                        /* V_3D */
    { 0x54, SK_TEX },                        /* U_3D */
    { 0x58, SK_POINT | SK_TEX },             /* DV_MAIN_3D */
    { 0x5c, SK_POINT | SK_TEX },             /* DU_MAIN_3D */
    { 0x60, SK_POINT | SK_TEX },             /* DV_ORTHO_3D */
    { 0x64, SK_POINT | SK_TEX },             /* DU_ORTHO_3D */
    { 0x68, SK_POINT | SK_TEX | SK_PERSP },  /* D2V_MAIN_3D */
    { 0x6c, SK_POINT | SK_TEX | SK_PERSP },  /* D2U_MAIN_3D */
    { 0x70, SK_POINT | SK_TEX | SK_PERSP },  /* D2V_ORTHO_3D */
    { 0x74, SK_POINT | SK_TEX | SK_PERSP },  /* D2U_ORTHO_3D */
    { 0x78, SK_POINT | SK_TEX | SK_PERSP },  /* DV_ORTHO_ADD_3D */
    { 0x7c, SK_POINT | SK_TEX | SK_PERSP },  /* DU_ORTHO_ADD_3D */
    { 0xc0, SK_ALPHA },                      /* A_3D */
    { 0xc4, SK_POINT | SK_ALPHA },           /* DA_MAIN_3D */
    { 0xc8, SK_POINT | SK_ALPHA },           /* DA_ORTHO_3D */
};

static void
laguna_3d_load_params(laguna_t *dev, uint32_t inst, const uint32_t *p, int n)
{
    int      op    = inst >> 27;
    int      first = ((inst >> 6) & 0x3f) << 2;
    uint32_t ctl0  = laguna_r3d32(dev, 0x104); /* CONTROL0_3D */
    uint8_t  skip  = 0;
    int      k     = 0;

    if (!(ctl0 & 7))
        skip |= SK_MAPPED;
    if (!(inst & 0x1000) || (op == 0))
        skip |= SK_SHADE;
    if (!(inst & 0x2000))
        skip |= SK_Z;
    if (!(inst & 0x01000000))
        skip |= SK_WIDTH;
    if (!(inst & 0x00030000))
        skip |= SK_TEX;
    if (((inst >> 16) & 3) != 3)
        skip |= SK_PERSP;
    if (!(inst & 0x00400000))
        skip |= SK_ALPHA;
    if (op == 0)
        skip |= SK_POINT;

    for (size_t i = 0; (i < sizeof(laguna_poly_params) / sizeof(laguna_poly_params[0])) && (k < n); i++) {
        if (laguna_poly_params[i].reg < first)
            continue;
        if (laguna_poly_params[i].skip & skip)
            continue;
        laguna_s3d32(dev, laguna_poly_params[i].reg, p[k++]);
    }
    if (k < n)
        laguna_log("Laguna: 3D %08x: %d parameters left over\n", inst, n - k);
}

/* The 3D engine's state for one primitive. Everything is 16.16 fixed point:
   X, Y, the colours, Z (16 bits of integer), alpha and the texture
   coordinates. */
typedef struct laguna_3d_t {
    uint32_t inst;
    uint32_t ctl0, ctl1, cmin, cmax, base0, base1;
    uint32_t tx0, txbase, tx1, tx2, col0, col1, clipx, clipy;
    uint32_t pat[8];
    int      bpp;       /* bytes per colour buffer pixel */
    int      pmode;     /* CONTROL0 pixel mode */
    uint32_t pitch;
    uint32_t cx_off;    /* colour buffer X byte offset */
    uint32_t cy_off;    /* colour buffer Y line offset */
    uint32_t zy_off;    /* Z buffer Y line offset */
    int      host_color, host_z; /* BASE0_ADDR_3D bits 13/14 */
    uint32_t host_pitch;
    int      tex;       /* texture mapping: 0 off, 2 linear, 3 perspective */
    int      tw, th;    /* texture size */
    int      tmode;     /* texel mode */
    int      tbpp;
    const uint8_t *tdata;
    int      tlut;      /* Texel_Lookup_En */
    int      tlut_off;  /* Texture Lookup Offset << 4 */
    int      filter;    /* 0 point, 1 the 5464's quarter-texel merge, 2 bilinear */
    int      pat_x, pat_y;
    int      stipple, pattern, dither, fetch, color_off;
    uint32_t zmask;     /* CONTROL1_3D: the bits a Z collision compares */
    const uint32_t *tlutp;      /* the TLUT the primitive reads (dev->tlut, or a batch's copy) */
    uint32_t da_main, da_ortho; /* DA_MAIN_3D / DA_ORTHO_3D: alpha mode 0's constants */
    /* the span interpolators' steps (16.16; d2u/d2v added to the 8.24
       texture steps, 0 without perspective) */
    int32_t  dco[3], dzo, dao, d2uo, d2vo;
} laguna_3d_t;

/* One span of a primitive (one pixel for points and lines): nx = xb - xa + 1
   pixels walked from x0 by step, the interpolators' values at x0. */
typedef struct laguna_span_t {
    int      y, xa, xb, x0, step;
    int      skip_l, skip_r; /* the edge disables: drop pixel xa / xb */
    int      n;              /* the pixel's number along a line, -1 in polygons */
    int      prim;           /* a batch's state */
    int32_t  c[3], z, a;
    int64_t  u, v, du, dv;   /* 8.24 texture coordinates and their steps */
} laguna_span_t;

/* The instruction modifiers (3D Programmer's Guide table 3-41). */
#define IM_GOURAUD   0x00001000
#define IM_Z_ON      0x00002000
#define IM_COLOR_OFF 0x00008000 /* color off; table 3-41 calls 15:14 reserved */
#define IM_TEXTURE   0x00030000
#define IM_LIGHTING  0x00040000
#define IM_STIPPLE   0x00080000
#define IM_PATTERN   0x00100000
#define IM_DITHER    0x00200000
#define IM_ALPHA     0x00400000
#define IM_FETCH     0x00800000
#define IM_WIDTH     0x01000000

static int
laguna_texel_bytes(int mode)
{
    /* TX_CTL0_3D 10:8: 0 4-bpp TLUT, 1 reserved, 2 8-bpp TLUT, 3 3:3:2,
       4 5:6:5, 5 a:5:5:5, 6 a:8:8:8 */
    switch (mode) {
        case 0:
            return 0; /* 4 bpp, two per byte */
        case 1:
        case 2:
        case 3:
            return 1;
        case 4:
        case 5:
        case 12:
            return 2;
        default:
            return 4;
    }
}

/* The texture cache: the whole map, fetched once from RDRAM or host memory
   and kept until a texture register is written, the RDRAM it came from is
   written, or (host maps) a new display list starts. */
static void
laguna_3d_tex_load(laguna_t *dev, laguna_3d_t *s)
{
    uint32_t key[4];
    uint32_t size;

    /* The 5465 widens Texel_Mode to bits 11:8: its driver (CLVMD3D.DLL)
       gives 4:4:4:4 textures mode 12. */
    s->tmode = (s->tx0 >> 8) & ((dev->chip == LAGUNA_5465) ? 0x0f : 0x07);
    s->tw    = 16 << (s->tx0 & 7);
    s->th    = 16 << ((s->tx0 >> 4) & 7);
    if (s->tw > 1024)
        s->tw = 1024;
    if (s->th > 1024)
        s->th = 1024;
    s->tbpp = laguna_texel_bytes(s->tmode);
    size    = s->tbpp ? (s->tw * s->tbpp * s->th) : (s->tw * s->th / 2);

    key[0] = s->tx0 & 0x0fff07ff; /* the map's size and format */
    key[1] = s->txbase;
    key[2] = (s->base0 & 0x8000) ? (laguna_r3d32(dev, 0x210) + laguna_r3d32(dev, 0x214)) : s->pitch;
    key[3] = s->base0 & 0x8000;
    if (dev->tex_valid && !memcmp(key, dev->tex_key, sizeof(key))) {
        s->tdata = dev->tex_cache;
        return;
    }
    memcpy(dev->tex_key, key, sizeof(key));
    dev->tex_valid = 1;
    dev->tex_gen++;
    dev->tex_lo    = dev->tex_hi = 0;
    if (size > LAGUNA_TEX_CACHE)
        size = LAGUNA_TEX_CACHE;

    if (s->base0 & 0x8000) {
        /* Host memory: HXY_BASE1_ADDRESS_PTR + Linear_Offset0. */
        uint32_t base = laguna_r3d32(dev, 0x210);
        uint32_t off  = laguna_r3d32(dev, 0x214) & 0x3ffffc;

        static uint8_t raw[LAGUNA_TEX_CACHE];
        uint32_t       rowb = s->tbpp ? (s->tw * s->tbpp) : (s->tw / 2);

        if (base & 1) {
            for (uint32_t o = 0; o < size; o += 4096) {
                uint32_t pte;
                uint32_t a = off + o;

                dma_bm_read((base & ~0xfff) + ((a >> 12) << 2), (uint8_t *) &pte, 4, 4);
                dma_bm_read((pte & ~0xfff) | (a & 0xfff), &raw[o], (size - o < 4096) ? (size - o) : 4096, 4);
            }
        } else
            dma_bm_read((base & ~0xfff) + off, raw, size, 4);
        /* Host maps are tiled in 64-byte tiles, 16 bytes by 4 lines, the
           tiles row after row (worked out from the DxDiag cube's texture:
           the 64-byte fetches HXY_BASE1_LENGTH_3D speaks of). */
        for (uint32_t v = 0; v < (uint32_t) s->th; v++) {
            for (uint32_t b = 0; b < rowb; b += 16) {
                uint32_t tile = (v >> 2) * (rowb >> 4) + (b >> 4);
                uint32_t src  = tile * 64 + (v & 3) * 16;
                uint32_t dst  = v * rowb + b;
                uint32_t n    = (rowb - b < 16) ? (rowb - b) : 16;

                if ((src + n <= size) && (dst + n <= size))
                    memcpy(&dev->tex_cache[dst], &raw[src], n);
            }
        }
        dev->tex_host = 1;
    } else {
        /* RDRAM: TX_XYBASE's X byte offset (12:5) and Y line (28:20, 16s) */
        uint32_t xb   = ((s->txbase >> 5) & 0xff) << 5;
        uint32_t yb   = ((s->txbase >> 20) & 0x1ff) << 4;
        uint32_t rowb = s->tbpp ? (s->tw * s->tbpp) : (s->tw / 2);

        for (int v = 0; v < s->th; v++) {
            uint32_t a = laguna_va(dev, (yb + v) * s->pitch + xb);

            for (uint32_t b = 0; b < rowb; b++)
                dev->tex_cache[(v * rowb + b) % LAGUNA_TEX_CACHE] = dev->svga.vram[laguna_va(dev, a + b)];
        }
        /* RDRAM writes into the map's bytes drop the cache (laguna_mark):
           from its X byte offset, which can reach past the line, to its
           last row's end; a map that wraps past the RDRAM, anywhere */
        dev->tex_lo = yb * s->pitch + xb;
        dev->tex_hi = dev->tex_lo + (s->th - 1) * s->pitch + rowb;
        if (dev->tex_hi > dev->phys_size) {
            dev->tex_lo = 0;
            dev->tex_hi = dev->vram_size;
        }
        dev->tex_host = 0;
    }
    s->tdata = dev->tex_cache;
}

/* Component expansion to 8 bits by replication, as the colour unpacking
   logic does (HRM COLOR_MIN_BOUNDS_3D, tables 9-4 to 9-6). */
static inline int
laguna_x5(uint32_t v)
{
    v &= 0x1f;
    return (v << 3) | (v >> 2);
}

static inline int
laguna_x6(uint32_t v)
{
    v &= 0x3f;
    return (v << 2) | (v >> 4);
}

static inline int
laguna_x3(uint32_t v)
{
    v &= 7;
    return (v << 5) | (v << 2) | (v >> 1);
}

/* One texel at integer coordinates: its colour (8 bits a component) and
   mask bit. */
static inline void
laguna_texel_at(laguna_t *dev, const laguna_3d_t *s, int u, int v, int *rgb, int *mask, int *alpha)
{
    uint32_t t;
    uint32_t i;

    if (s->tx0 & 0x08)
        u = (u < 0) ? 0 : ((u >= s->tw) ? (s->tw - 1) : u);
    else
        u &= s->tw - 1;
    if (s->tx0 & 0x80)
        v = (v < 0) ? 0 : ((v >= s->th) ? (s->th - 1) : v);
    else
        v &= s->th - 1;
    i = v * s->tw + u;

    *mask  = 0;
    *alpha = 255;
    switch (s->tmode) {
        case 0: /* 4 bpp TLUT */
        case 1:
        case 2: /* 8 bpp TLUT */
            if (s->tmode == 0) {
                uint8_t b = s->tdata[i >> 1];

                t = (u & 1) ? (b >> 4) : (b & 15);
            } else
                t = s->tdata[i];
            if (s->tlut) {
                /* TLUT address = texel + (Texture_Lookup_Offset << 4) */
                uint32_t e = s->tlutp[(t + s->tlut_off) & 0xff];

                rgb[0] = (e >> 16) & 0xff;
                rgb[1] = (e >> 8) & 0xff;
                rgb[2] = e & 0xff;
                *mask  = e & 1; /* bit 0 from the TLUT */
            } else {
                /* the index itself, as an 8-bpp mapped colour buffer takes it */
                if (s->tmode == 0)
                    t *= 17;
                rgb[0] = rgb[1] = rgb[2] = t;
                *mask                    = t & 1;
            }
            break;
        case 3:
            t      = s->tdata[i];
            rgb[0] = laguna_x3(t >> 5);
            rgb[1] = laguna_x3(t >> 2);
            rgb[2] = (t & 3) * 0x55;
            break;
        case 4:
            t      = s->tdata[i * 2] | (s->tdata[i * 2 + 1] << 8);
            rgb[0] = laguna_x5(t >> 11);
            rgb[1] = laguna_x6(t >> 5);
            rgb[2] = laguna_x5(t);
            break;
        case 5:
            t      = s->tdata[i * 2] | (s->tdata[i * 2 + 1] << 8);
            rgb[0] = laguna_x5(t >> 10);
            rgb[1] = laguna_x5(t >> 5);
            rgb[2] = laguna_x5(t);
            *mask  = !!(t & 0x8000);
            *alpha = *mask ? 255 : 0;
            break;
        case 12: /* 5465: 4:4:4:4 */
            t      = s->tdata[i * 2] | (s->tdata[i * 2 + 1] << 8);
            rgb[0] = ((t >> 8) & 15) * 17;
            rgb[1] = ((t >> 4) & 15) * 17;
            rgb[2] = (t & 15) * 17;
            *alpha = (t >> 12) * 17;
            *mask  = !!(t & 0x8000);
            break;
        default: {
            const uint8_t *p = &s->tdata[i * 4];

            rgb[0] = p[2];
            rgb[1] = p[1];
            rgb[2] = p[0];
            *alpha = p[3];
            *mask  = !!(p[3] & 0x80);
            break;
        }
    }
}

/* The 5465's bilinear filter weight for one axis (TRM 10.2.11, TX_CTL2_3D
   26:24 and 28:27): Tex_Fractional_Mask n picks the mask 3Fh >> n (00h from
   6 up), and the 8-bit sub-texel fraction falls in the left/upper region
   when its bits above the mask are all 0 (texel A or C alone), in the
   right/lower one when they are all 1 (B or D alone), else in the middle,
   where the texels are interpolated by the fraction. Mask 3Fh makes the
   regions quarters; 7 is true bilinear filtering. En_Smooth_Bilinear remaps
   the middle half as (4 frac - 1) / 2 so the regions join without a step
   (meant for n = 0); En_Step_Bilinear masks the fraction with the mask
   instead, a step function (no regions then: inferred). These are the
   TextureJet levels: CLVMD3D.DLL (Cirrus 2.00) sets them from its "Speed
   Control" level 0-9 (the 3D property page's TextureJet slider) at each
   context: 0-3 smooth with n = 0, 4 (the default) regions with n = 3, 5-9
   n = 7; system.ini [CL_WINACCEL] BilinearMode 3 selects the step mode.
   Returns the weight of B (or C) in 256ths. */
static inline int
laguna_tj_frac(uint32_t tx2, int f)
{
    int n = (tx2 >> 24) & 7;
    int m = (n < 6) ? (0x3f >> n) : 0;

    if (tx2 & 0x10000000)
        return f & ~m & 0xff;
    if (!(f & ~m & 0xff))
        return 0;
    if ((f | m) == 0xff)
        return 256;
    if (tx2 & 0x08000000) {
        f = 2 * f - 128;
        return (f < 0) ? 0 : ((f > 256) ? 256 : f);
    }
    return f;
}

/* The texel colour at 16.16 coordinates, filtered as TX_CTL0_3D Fil_Tex_En
   says. On the 5464 the sub-texel position picks one texel, half of two or
   (in the middle) half of A and D (HRM 9.2.8's drawing); the 5465 does
   bilinear filtering ("FilterJet", the data book) around the texel centres
   (inferred) in TX_CTL2's regions (laguna_tj_frac()), with full 8-bit
   weights (inferred). *mask_any is set when the texel is written under the
   mask: on the 5464 when any texel used has its mask bit equal to the
   polarity; on the 5465 when the mask bits (FFh where equal, 0 where not),
   interpolated like the colour and ORed with Filtered_Mask_Threshold's mask
   (TX_CTL2 31:29: 7Fh >> n), give FFh (TRM 10.2.11). *mask_all is set when
   every texel used has it. */
static void
laguna_texel(laguna_t *dev, const laguna_3d_t *s, int32_t u, int32_t v, int *rgb, int *mbit, int *mask_all,
             int *mask_any, int *alpha)
{
    int pol = !!(s->tx0 & 0x100000);
    int iu  = u >> 16, iv = v >> 16;

    if (!s->filter) {
        laguna_texel_at(dev, s, iu, iv, rgb, mbit, alpha);
        *mask_all = *mask_any = (*mbit == pol);
        return;
    }

    if (s->filter == 2) {
        /* bilinear around the texel centres */
        int32_t uu = u - 0x8000, vv = v - 0x8000;
        int     fu = laguna_tj_frac(s->tx2, (uu >> 8) & 0xff), fv = laguna_tj_frac(s->tx2, (vv >> 8) & 0xff);
        int     c[4][3], m[4], al[4];
        int     w[4], mi = 0;

        iu = uu >> 16;
        iv = vv >> 16;
        laguna_texel_at(dev, s, iu, iv, c[0], &m[0], &al[0]);
        laguna_texel_at(dev, s, iu + 1, iv, c[1], &m[1], &al[1]);
        laguna_texel_at(dev, s, iu, iv + 1, c[2], &m[2], &al[2]);
        laguna_texel_at(dev, s, iu + 1, iv + 1, c[3], &m[3], &al[3]);
        w[0] = (256 - fu) * (256 - fv);
        w[1] = fu * (256 - fv);
        w[2] = (256 - fu) * fv;
        w[3] = fu * fv;
        for (int k = 0; k < 3; k++)
            rgb[k] = (c[0][k] * w[0] + c[1][k] * w[1] + c[2][k] * w[2] + c[3][k] * w[3]) >> 16;
        *alpha    = (al[0] * w[0] + al[1] * w[1] + al[2] * w[2] + al[3] * w[3]) >> 16;
        *mask_all = 1;
        *mbit     = m[0];
        for (int i = 0; i < 4; i++) {
            if (!w[i])
                continue;
            if (m[i] != pol)
                *mask_all = 0;
            else
                mi += 255 * w[i];
        }
        *mask_any = (((mi >> 16) | (0x7f >> ((s->tx2 >> 29) & 7))) == 0xff);
        return;
    }

    {
        /* the 5464: 0.25 <= fraction < 0.75 merges two texels */
        int fu = (u >> 14) & 3, fv = (v >> 14) & 3; /* quarters */
        int du = (fu == 0) ? 0 : ((fu == 3) ? 1 : -1);
        int dv = (fv == 0) ? 0 : ((fv == 3) ? 1 : -1);
        int a[3], b[3], ma, mb, aa, ab;

        if ((du >= 0) && (dv >= 0)) {
            laguna_texel_at(dev, s, iu + du, iv + dv, rgb, mbit, alpha);
            *mask_all = *mask_any = (*mbit == pol);
            return;
        }
        if ((du < 0) && (dv < 0)) { /* the middle: half of A and half of D */
            laguna_texel_at(dev, s, iu, iv, a, &ma, &aa);
            laguna_texel_at(dev, s, iu + 1, iv + 1, b, &mb, &ab);
        } else if (du < 0) { /* between A and B (or C and D) */
            laguna_texel_at(dev, s, iu, iv + dv, a, &ma, &aa);
            laguna_texel_at(dev, s, iu + 1, iv + dv, b, &mb, &ab);
        } else { /* between A and C (or B and D) */
            laguna_texel_at(dev, s, iu + du, iv, a, &ma, &aa);
            laguna_texel_at(dev, s, iu + du, iv + 1, b, &mb, &ab);
        }
        for (int k = 0; k < 3; k++)
            rgb[k] = (a[k] + b[k]) >> 1;
        *alpha = (aa + ab) >> 1;
        *mbit     = ma;
        *mask_all = (ma == pol) && (mb == pol);
        *mask_any = (ma == pol) || (mb == pol);
    }
}

static inline void
laguna_3d_unpack(const laguna_3d_t *s, uint32_t d, int *rgb)
{
    switch (s->pmode) {
        case 1:
            rgb[0] = laguna_x3(d >> 5);
            rgb[1] = laguna_x3(d >> 2);
            rgb[2] = (d & 3) * 0x55;
            break;
        case 2:
            rgb[0] = laguna_x5(d >> 11);
            rgb[1] = laguna_x6(d >> 5);
            rgb[2] = laguna_x5(d);
            break;
        case 3:
            rgb[0] = laguna_x5(d >> 10);
            rgb[1] = laguna_x5(d >> 5);
            rgb[2] = laguna_x5(d);
            break;
        case 4:
        case 5:
            rgb[0] = (d >> 16) & 0xff;
            rgb[1] = (d >> 8) & 0xff;
            rgb[2] = d & 0xff;
            break;
        default:
            rgb[0] = rgb[1] = rgb[2] = d & 0xff;
            break;
    }
}

/* Dithering (the DITHER modifier): PATTERN_RAM holds an 8x8 matrix of 4-bit
   values (HRM table 9-12). The manual does not say how a value is applied;
   taken here as a fraction of 8 of the component's least significant kept
   bit, added before the low bits are dropped -- the 5465 driver loads a
   matrix of 0-7 (inferred). */
static inline int
laguna_dither_add(int c, int d, int dropped)
{
    if (dropped <= 0)
        return c;
    c += (d << dropped) >> 3;
    return (c > 255) ? 255 : c;
}

static inline uint32_t
laguna_3d_pack(const laguna_3d_t *s, int *rgb, uint32_t old, int d)
{
    if (d >= 0) {
        switch (s->pmode) {
            case 1:
                rgb[0] = laguna_dither_add(rgb[0], d, 5);
                rgb[1] = laguna_dither_add(rgb[1], d, 5);
                rgb[2] = laguna_dither_add(rgb[2], d, 6);
                break;
            case 2:
                rgb[0] = laguna_dither_add(rgb[0], d, 3);
                rgb[1] = laguna_dither_add(rgb[1], d, 2);
                rgb[2] = laguna_dither_add(rgb[2], d, 3);
                break;
            case 3:
                for (int k = 0; k < 3; k++)
                    rgb[k] = laguna_dither_add(rgb[k], d, 3);
                break;
            default:
                break;
        }
    }
    switch (s->pmode) {
        case 1:
            return (rgb[0] & 0xe0) | ((rgb[1] >> 3) & 0x1c) | (rgb[2] >> 6);
        case 2:
            return ((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3);
        case 3:
            return (old & 0x8000) | ((rgb[0] >> 3) << 10) | ((rgb[1] >> 3) << 5) | (rgb[2] >> 3);
        case 4:
        case 5:
            return (old & 0xff000000) | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
        default:
            return rgb[0] & 0xff;
    }
}

static inline int
laguna_z_pass(uint32_t mode, uint32_t znew, uint32_t zold)
{
    switch (mode) {
        case 0:
            return znew >= zold;
        case 1:
            return znew > zold;
        case 2:
            return znew <= zold;
        case 3:
            return znew < zold;
        case 4:
            return znew != zold;
        case 5:
            return znew == zold;
        default:
            return 1;
    }
}

/* Colour range compare of an 8-bit-per-component colour: 1 when every
   enabled component lies within [min, max]. */
static inline int
laguna_in_bounds(const int *rgb, int en, uint32_t mn, uint32_t mx)
{
    for (int k = 0; k < 3; k++) {
        int sh = 16 - k * 8;

        if (!(en & (1 << k)))
            continue;
        if ((rgb[k] < (int) ((mn >> sh) & 0xff)) || (rgb[k] > (int) ((mx >> sh) & 0xff)))
            return 0;
    }
    return 1;
}

/* Host memory colour and Z buffers (BASE0_ADDR_3D bits 13/14): XY bitmaps
   at HXY_BASE0_ADDRESS_PTR_3D (physical, or through its translation table)
   with HXY_HOST_CTRL_3D's Host YPitch (HRM 9.4). */
static uint32_t
laguna_host_pitch(uint32_t ctrl)
{
    static const uint16_t tab[64] = {
        [0x11] = 128,  [0x15] = 256,  [0x16] = 512,  [0x19] = 384,  [0x1a] = 768,  [0x1d] = 640,
        [0x21] = 1024, [0x22] = 2048, [0x23] = 4096, [0x25] = 1152, [0x26] = 2304, [0x27] = 4608,
        [0x29] = 1280, [0x2a] = 2560, [0x2b] = 5120, [0x2d] = 1536, [0x2e] = 3072, [0x2f] = 6144,
    };

    return tab[(ctrl >> 8) & 0x3f];
}

static uint32_t
laguna_hxy_phys(laguna_t *dev, uint32_t off)
{
    uint32_t base = laguna_r3d32(dev, 0x200);

    if (base & 1) {
        uint32_t pte;

        dma_bm_read((base & ~0xfff) + (((off >> 12) & 0x3ff) << 2), (uint8_t *) &pte, 4, 4);
        return (pte & ~0xfff) | (off & 0xfff);
    }
    return (base & ~0xfff) + off;
}

static uint32_t
laguna_buf_read(laguna_t *dev, int host, uint32_t addr, int n)
{
    uint32_t v = 0;

    if (host)
        dma_bm_read(laguna_hxy_phys(dev, addr), (uint8_t *) &v, n, 4);
    else {
        for (int i = 0; i < n; i++)
            v |= dev->svga.vram[laguna_va(dev, addr + i)] << (i * 8);
    }
    return v;
}

static void
laguna_buf_write(laguna_t *dev, int host, uint32_t addr, uint32_t v, int n)
{
    if (host)
        dma_bm_write(laguna_hxy_phys(dev, addr), (uint8_t *) &v, n, 4);
    else {
        for (int i = 0; i < n; i++)
            dev->svga.vram[laguna_va(dev, addr + i)] = v >> (i * 8);
        laguna_mark(dev, addr);
    }
}

/* One pixel: clipping, stipple, Z, the source colour (interpolated,
   patterned or texel), lighting, alpha blending, the destination compares,
   dithering and the write (HRM 9.2.2/9.2.8, 3D Programmer's Guide 3.3). n is
   the pixel's number along a line (the line mask pattern), -1 in polygons. */
static void
laguna_3d_pixel(laguna_t *dev, const laguna_3d_t *s, int x, int y, const int32_t *c, uint32_t z, int32_t a,
                int32_t u, int32_t v, int n)
{
    uint32_t inst = s->inst;
    int      src[3];
    uint32_t addr, zaddr = 0, old = 0;
    uint32_t zmode = (s->ctl0 >> 28) & 7;
    int      write_z = 0, have_old = 0;
    int      xp = x + s->pat_x, yp = y + s->pat_y;
    int      talpha = 255; /* the texel's alpha */

    if ((x == laguna_pix3d_x) && (y == laguna_pix3d_y))
        pclog("Laguna: pix3d %d,%d inst %08x ctl0 %08x ctl1 %08x tx0 %08x tx1 %08x tx2 %08x txbase %08x base %08x/%08x c %06x/%06x/%06x z %08x a %08x u %08x v %08x\n",
                   x, y, inst, s->ctl0, s->ctl1, s->tx0, s->tx1, s->tx2, s->txbase, s->base0, s->base1,
                   c[0] >> 8, c[1] >> 8, c[2] >> 8, z, a, u, v);

    /* clipping */
    if ((s->clipx & 0x80000000) && (x > (int) ((s->clipx >> 16) & 0x7ff)))
        return;
    if ((s->clipx & 0x8000) && (x < (int) (s->clipx & 0x7ff)))
        return;
    if ((s->clipy & 0x80000000) && (y > (int) ((s->clipy >> 16) & 0x7ff)))
        return;
    if ((s->clipy & 0x8000) && (y < (int) (s->clipy & 0x7ff)))
        return;
    if ((x < 0) || (y < 0))
        return;

    /* stipple: a 16x16 bit mask (HRM table 9-11); on lines the line mask
       pattern, one bit a pixel from the register Pattern_Y_Offset selects
       (table 9-13). A 0 bit leaves the pixel alone (inferred). */
    if (s->stipple) {
        int bit;

        if (n >= 0)
            bit = (s->pat[s->pat_y & 7] >> (n & 31)) & 1;
        else
            bit = (s->pat[(yp >> 1) & 7] >> (((yp & 1) << 4) + (xp & 15))) & 1;
        if (!bit)
            return;
    }

    if (s->host_color)
        addr = (y + s->cy_off) * s->host_pitch + s->cx_off + x * s->bpp;
    else
        addr = laguna_va(dev, (y + s->cy_off) * s->pitch + s->cx_off + x * s->bpp);

    /* Z */
    if (inst & IM_Z_ON) {
        int      z8    = !!(s->ctl0 & 0x10000); /* Z_Stride_Control: Z in the pixel's top byte */
        uint32_t zold, znew = (z >> 16) & 0xffff;
        int      pass;

        if (z8) {
            zaddr = addr + 3;
            zold  = laguna_buf_read(dev, s->host_color, zaddr, 1);
            znew >>= 8;
        } else {
            /* HRM 9.2.6-9.2.7: the Z buffer has a Y offset only; its X is
               the pixel's (the colour X offset is not added -- NT4's OpenGL
               MCD keeps its back buffer at X 640 bytes and Z at X 0) */
            if (s->host_z)
                zaddr = (y + s->zy_off) * s->host_pitch + x * 2;
            else
                zaddr = laguna_va(dev, (y + s->zy_off) * s->pitch + x * 2);
            zold = laguna_buf_read(dev, s->host_z, zaddr, 2);
        }
        pass = laguna_z_pass((s->ctl0 >> 20) & 0xf, znew, zold);

        /* Z collision: any true compare of the bits CONTROL1_3D leaves
           (3D Programmer's Guide 3.3.7); STATUS0_3D bit 0 and Z_COLLIDE_3D
           record it. */
        if ((s->ctl0 & 0x01000000) || (zmode == 4)) {
            uint32_t zm = z8 ? (s->zmask >> 8) : s->zmask;

            if (laguna_z_pass((s->ctl0 >> 20) & 0xf, znew & zm, zold & zm)) {
                dev->z_compare_flag = 1;
                dev->zc_status      = 1;
                laguna_s3d32(dev, 0x138, zold & 0xffff); /* Z_COLLIDE_3D */
            }
        }
        switch (zmode) {
            case 0: /* Z_Normal */
                if (!pass)
                    return;
                write_z = 1;
                break;
            case 1: /* Z_Mask: compare, no Z write */
                if (!pass)
                    return;
                break;
            case 2: /* Z_Always */
                write_z = 1;
                break;
            case 3: /* Z_Only: Z by the compare, no colour */
                if (pass)
                    laguna_buf_write(dev, z8 ? s->host_color : s->host_z, zaddr, znew, z8 ? 1 : 2);
                return;
            default: /* Z_Hit: nothing written */
                return;
        }
    }

    /* source colour */
    if (s->pattern) {
        /* XY colour pattern: a 16x16 bit map choosing COLOR_REG1_3D (1) or
           COLOR_REG0_3D (0) (inferred polarity) */
        int      bit = (s->pat[(yp >> 1) & 7] >> (((yp & 1) << 4) + (xp & 15))) & 1;
        uint32_t cc  = bit ? s->col1 : s->col0;

        src[0] = (cc >> 16) & 0xff;
        src[1] = (cc >> 8) & 0xff;
        src[2] = cc & 0xff;
    } else {
        for (int k = 0; k < 3; k++)
            src[k] = laguna_clamp255(c[k] >> 16);
    }

    if (s->tex) {
        int t[3], mbit, mall, many, use_tex, ta;
        int mask_en = !!(s->tx0 & 0x200000), mask_fn = !!(s->tx0 & 0x400000);
        int as_src  = !!(s->tx0 & 0x20000);
        int pol     = !!(s->tx0 & 0x100000);

        laguna_texel(dev, s, u, v, t, &mbit, &mall, &many, &ta);
        if ((x == laguna_pix3d_x) && (y == laguna_pix3d_y))
            pclog("Laguna: pix3d %d,%d texel %02x%02x%02x a %02x mask %d/%d\n", x, y, t[0], t[1], t[2], ta, mbit, many);
        (void) mall;

        /* SOURCE_RGB (HRM 9.2.8, the Tex_Mask_En table) */
        if (!mask_en)
            use_tex = !as_src;
        else if (!mask_fn) {
            /* the mask bit controls the write */
            if (!many)
                return;
            use_tex = !as_src;
        } else
            use_tex = (mbit == pol); /* decal: the mask bit picks the source */

        /* texture colour compare (TX_CTL1_3D 27:24, bounds in TX_CTL1/2):
           transparent texels; inclusive masks the texels inside the bounds
           (inferred from "for transparent texture effects") */
        if (use_tex && (s->tx1 & 0x07000000)) {
            int in = laguna_in_bounds(t, (s->tx1 >> 24) & 7, s->tx1, s->tx2);

            if ((s->tx1 & 0x08000000) ? in : !in)
                return;
        }
        if (use_tex) {
            memcpy(src, t, sizeof(src));
            talpha = ta;
        }
    }

    if (inst & IM_LIGHTING) { /* SOURCE_RGB times LIGHT_RGB */
        int lsel = (s->ctl0 >> 25) & 3;
        int light[3];

        if (lsel == 1)
            light[0] = light[1] = light[2] = laguna_clamp255(a >> 16);
        else if (lsel == 2) {
            light[0] = (s->col1 >> 16) & 0xff;
            light[1] = (s->col1 >> 8) & 0xff;
            light[2] = s->col1 & 0xff;
        } else {
            for (int k = 0; k < 3; k++)
                light[k] = laguna_clamp255(c[k] >> 16);
        }
        if (s->tex || s->pattern || (lsel != 0)) {
            for (int k = 0; k < 3; k++)
                src[k] = (src[k] * (light[k] + 1)) >> 8;
        }
    }

    if (s->color_off) {
        if (write_z)
            laguna_buf_write(dev, s->host_z, zaddr, (z >> 16) & 0xffff, 2);
        return;
    }

    /* the destination: read for blending, the compares and the masks, and
       for the bits a pixel mode keeps */
    if ((s->ctl0 & 0x87b0) || (s->pmode == 3) || (s->pmode >= 4) || s->fetch) {
        old      = laguna_buf_read(dev, s->host_color, (s->bpp == 4) ? (addr & ~3) : addr, s->bpp);
        have_old = 1;
    }

    if (have_old && s->fetch) {
        /* Pixel_Mask_En: the destination's mask bit (a:5:5:5 bit 15,
           a:8:8:8 bit 31) against Pixel_Mask_Polarity */
        if ((s->ctl0 & 0x10) && ((s->pmode == 3) || (s->pmode == 4))) {
            int m = (s->pmode == 3) ? !!(old & 0x8000) : !!(old & 0x80000000);

            if (m != !!(s->ctl0 & 0x20))
                return;
        }
    }
    if (have_old && (s->ctl0 & 0x380)) {
        /* destination colour compare (3D Programmer's Guide 3.3.8):
           inclusive masks the pixels within the bounds */
        int d[3], in;

        laguna_3d_unpack(s, old, d);
        in = laguna_in_bounds(d, (s->ctl0 >> 7) & 7, s->cmin, s->cmax);
        if ((s->ctl0 & 0x400) ? in : !in)
            return;
    }

    /* alpha blending */
    if (s->ctl0 & 0x8000) {
        int amode = (s->ctl0 >> 11) & 3;
        int sa, da, dst[3];
        int dsel = (s->ctl0 >> 13) & 3;

        if (amode == 0) {
            sa = (s->da_main >> 16) & 0x1ff;
            da = (s->da_ortho >> 16) & 0x1ff;
        } else if (amode == 2) {
            sa = laguna_clamp255(a >> 16) + 1;
            da = 256 - sa + 1;
        } else if (amode == 1) {
            /* reserved on the 5464; on the 5465 taken as the texel's alpha
               (inferred: its 4:4:4:4 and a:8:8:8 textures need a source) */
            sa = talpha + 1;
            da = 257 - sa;
        } else {
            sa = (s->pmode >= 4) ? ((old >> 24) + 1) : 256;
            da = 257 - sa;
        }
        if (sa > 256)
            sa = 256;
        if (da > 256)
            da = 256;
        if (dsel == 1) {
            dst[0] = (s->col0 >> 16) & 0xff;
            dst[1] = (s->col0 >> 8) & 0xff;
            dst[2] = s->col0 & 0xff;
        } else if (dsel == 2) {
            for (int k = 0; k < 3; k++)
                dst[k] = laguna_clamp255(c[k] >> 16);
        } else
            laguna_3d_unpack(s, old, dst);
        if ((x == laguna_pix3d_x) && (y == laguna_pix3d_y))
            pclog("Laguna: pix3d %d,%d blend mode %d sa %d da %d dsel %d lit %02x%02x%02x dst %02x%02x%02x\n", x, y, amode, sa,
                  da, dsel, src[0], src[1], src[2], dst[0], dst[1], dst[2]);
        for (int k = 0; k < 3; k++)
            src[k] = laguna_clamp255((src[k] * sa + dst[k] * da) >> 8);
    }

    /* 8-bpp mapped: Color_Saturate_En clamps the index to the bounds */
    if ((s->pmode == 0) && (s->ctl0 & 0x40)) {
        int mn = s->cmin >> 24, mx = s->cmax >> 24;

        if (src[0] < mn)
            src[0] = mn;
        if (src[0] > mx)
            src[0] = mx;
    }

    {
        int      d  = s->dither ? (int) ((s->pat[yp & 7] >> ((xp & 7) << 2)) & 0xf) : -1;
        uint32_t px = laguna_3d_pack(s, src, old, d);

        if ((x == laguna_pix3d_x) && (y == laguna_pix3d_y))
            pclog("Laguna: pix3d %d,%d written %08x (src %02x%02x%02x old %08x)\n", x, y, px, src[0], src[1], src[2], old);

        if (s->bpp == 4)
            laguna_buf_write(dev, s->host_color, addr & ~3, px, 4);
        else
            laguna_buf_write(dev, s->host_color, addr, px, s->bpp);
    }
    if (write_z) {
        if (s->ctl0 & 0x10000)
            laguna_buf_write(dev, s->host_color, zaddr, (z >> 24) & 0xff, 1);
        else
            laguna_buf_write(dev, s->host_z, zaddr, (z >> 16) & 0xffff, 2);
    }
}

static inline int32_t
laguna_sx(uint32_t v, int bits)
{
    /* sign-extend a field of 'bits' bits */
    return (int32_t) (v << (32 - bits)) >> (32 - bits);
}

/* One span on the CPU: its pixels in walking order, the interpolators
   stepped as the engine steps them. */
static void
laguna_3d_span(laguna_t *dev, const laguna_3d_t *s, const laguna_span_t *sp)
{
    int32_t cc[3] = { sp->c[0], sp->c[1], sp->c[2] };
    int32_t zz = sp->z, aa = sp->a;
    int64_t uu = sp->u, vv = sp->v, dus = sp->du, dvs = sp->dv;
    int     nx = sp->xb - sp->xa + 1;
    int     x  = sp->x0;

    for (int k = 0; k < nx; k++, x += sp->step) {
        if (!((sp->skip_l && (x == sp->xa)) || (sp->skip_r && (x == sp->xb))))
            laguna_3d_pixel(dev, s, x, sp->y, cc, zz, aa, (int32_t) (uu >> 8), (int32_t) (vv >> 8), sp->n);
        for (int q = 0; q < 3; q++)
            cc[q] += s->dco[q];
        zz += s->dzo;
        aa += s->dao;
        uu += dus;
        vv += dvs;
        dus += s->d2uo;
        dvs += s->d2vo;
    }
}

/* ------------------------------------------------------------------------ */
/* GPU lane ("Draw 3D on the host GPU (Vulkan)", or LAGUNA_GPU=1)           */
/* ------------------------------------------------------------------------ */

/* With the lane on, primitives are not drawn at once: their setup runs on
   the CPU into a state and spans (laguna_3d_draw), kept in a batch, and the
   batch is drawn at a flush -- before anything else reads or writes the
   RDRAM (CPU frame buffer and VGA window access, 2D/resize/auto-BitBLTs,
   display list frame buffer writes, V-Port capture), at vertical blank, and
   when it is full. The kernel (vid_cl_gd546x_3d_gpu.comp) shades each row
   of pixels walking that row's spans in submission order, so the bytes are
   the CPU's; a batch it cannot take is replayed on the CPU span by span.
   Primitives the lane never takes are drawn at once on the CPU, after a
   flush (host memory colour/Z buffers, Z collision, maps over 1 MB, debug
   pix3d). Every batch shares one colour/Z geometry (pitch, offsets, pixel
   size), so a pixel's bytes belong to one row. LAGUNA_3D_VERIFY=1 replays
   every GPU batch on the CPU and compares the bytes. */

#define LG_B3_PRIMS 8192
#define LG_B3_SPANS 131072
#define LG_B3_ARENA (8u << 20)
#define LG_B3_ROWS  8192

enum {
    /* primitives drawn at once on the CPU */
    LG_FB_PIX3D,
    LG_FB_HOSTBUF,
    LG_FB_ZCOLLIDE,
    LG_FB_ZQUIRK,
    LG_FB_BIGTEX,
    LG_FB_BIGPRIM,
    /* batches replayed on the CPU */
    LG_FB_NOGPU,
    LG_FB_PASTRDRAM,
    LG_FB_PASTPITCH,
    LG_FB_ALIAS,
    LG_FB_ROWS,
    LG_FB_SUBMIT,
    LG_FB_COUNT
};

static const char *laguna_fb_name[LG_FB_COUNT] = {
    "debug pix3d on (primitive)",
    "host memory colour/Z buffer (primitive)",
    "Z collision or Z_Hit (primitive)",
    "8-bit Z below 32 bpp or with COLOR_OFF (primitive)",
    "texture map over 1 MB (primitive)",
    "more spans than a batch holds (primitive)",
    "no GPU (batch)",
    "lines past the RDRAM (batch)",
    "pixels past the line pitch (batch)",
    "colour and Z lines meet (batch)",
    "rows past 8191 (batch)",
    "vkQueueSubmit failed (batch)"
};

typedef struct laguna_b3_t {
    int            nprims, nspans;
    laguna_3d_t   *prims;
    laguna_span_t *spans;
    uint8_t       *arena; /* texture maps and TLUTs of the batch's primitives */
    uint32_t       arena_used;
    int            have_tex, have_tlut;
    uint32_t       tex_gen, tex_off;   /* the texture load last copied in, and where */
    uint32_t       tlut_gen, tlut_off;
    /* the geometry every primitive of the batch shares */
    uint32_t       pitch, cx_off, cy_off, zy_off;
    int            bpp, z8, zused;
    int            ymin, ymax, xmax; /* of the spans that can draw */
    int            verify;
    struct laguna_gpu_t *gpu;
    uint64_t       fb[LG_FB_COUNT];
    uint64_t       batches, gpu_batches, prims_total, spans_total;
    uint64_t       v_flushes, v_bad;
} laguna_b3_t;

static int  laguna_gpu_run(laguna_t *dev);
static int  laguna_gpu_init(laguna_t *dev);
static void laguna_gpu_close(laguna_t *dev);

static void
laguna_b3_fallback(laguna_b3_t *b, int why)
{
    if (!b->fb[why]++)
        pclog("Laguna GPU: on the CPU: %s\n", laguna_fb_name[why]);
}

/* The texture map's bytes, as laguna_3d_tex_load() sizes them */
static uint32_t
laguna_b3_tex_size(const laguna_t *dev, const laguna_3d_t *s, int *th)
{
    int tmode = (s->tx0 >> 8) & ((dev->chip == LAGUNA_5465) ? 0x0f : 0x07);
    int tw    = 16 << (s->tx0 & 7);
    int tbpp  = laguna_texel_bytes(tmode);

    *th = 16 << ((s->tx0 >> 4) & 7);
    if (tw > 1024)
        tw = 1024;
    if (*th > 1024)
        *th = 1024;
    return tbpp ? (tw * tbpp * *th) : (tw * *th / 2);
}

/* Whether [lo, hi) of the RDRAM meets the lines the batch draws into */
static int
laguna_b3_meets(const laguna_t *dev, const laguna_b3_t *b, uint32_t lo, uint32_t hi)
{
    uint32_t clo, chi;

    if (b->ymin > b->ymax)
        return 0;
    if (hi > dev->phys_size)
        return 1; /* wraps: anywhere */
    clo = (b->ymin + b->cy_off) * b->pitch;
    chi = (b->ymax + b->cy_off + 1) * b->pitch;
    if ((chi > dev->phys_size) || ((lo < chi) && (hi > clo)))
        return 1;
    if (b->zused) {
        clo = (b->ymin + b->zy_off) * b->pitch;
        chi = (b->ymax + b->zy_off + 1) * b->pitch;
        if ((chi > dev->phys_size) || ((lo < chi) && (hi > clo)))
            return 1;
    }
    return 0;
}

/* Draw what is batched (GPU, else CPU) and empty the batch. */
static void
laguna_b3_flush(laguna_t *dev)
{
    laguna_b3_t *b = dev->b3;

    if (!b || !b->nprims || dev->b3rec)
        return;
    b->batches++;
    b->prims_total += b->nprims;
    b->spans_total += b->nspans;
    if (!b->gpu || !laguna_gpu_run(dev)) {
        if (!b->gpu)
            laguna_b3_fallback(b, LG_FB_NOGPU);
        for (int i = 0; i < b->nspans; i++)
            laguna_3d_span(dev, &b->prims[b->spans[i].prim], &b->spans[i]);
    }
    b->nprims = b->nspans = 0;
    b->arena_used         = 0;
    b->have_tex = b->have_tlut = 0;
    b->zused                   = 0;
}

/* The CPU or the engine is about to read or write the RDRAM. */
static void
laguna_3d_sync(laguna_t *dev)
{
    if (dev->b3 && dev->b3->nprims && !dev->b3rec)
        laguna_b3_flush(dev);
}

/* A primitive is starting (its state set up, its texture not yet loaded):
   decide whether it goes into the batch (dev->b3rec) or is drawn at once,
   flushing what it must be drawn after. */
static void
laguna_b3_begin(laguna_t *dev, const laguna_3d_t *s, int nspans)
{
    laguna_b3_t *b     = dev->b3;
    uint32_t     zmode = (s->ctl0 >> 28) & 7;
    int          z8    = !!(s->ctl0 & 0x10000);
    int          zon   = !!(s->inst & IM_Z_ON);
    uint32_t     tsize = 0, tlo = 0, thi = 0;
    int          why   = -1;

    if (laguna_pix3d_x >= 0)
        why = LG_FB_PIX3D;
    else if (s->host_color || s->host_z)
        why = LG_FB_HOSTBUF;
    else if (zon && ((s->ctl0 & 0x01000000) || (zmode == 4)))
        why = LG_FB_ZCOLLIDE;
    else if (zon && z8 && (s->color_off || (s->bpp != 4)))
        why = LG_FB_ZQUIRK; /* Z at the pixel's byte 3 lands in a later pixel: drawn in order only on the CPU */
    else if (nspans > LG_B3_SPANS)
        why = LG_FB_BIGPRIM;
    if ((why < 0) && s->tex) {
        int th;

        tsize = laguna_b3_tex_size(dev, s, &th);
        if (tsize > LAGUNA_TEX_CACHE)
            why = LG_FB_BIGTEX;
        else if (!(s->base0 & 0x8000)) {
            /* the bytes laguna_3d_tex_load() reads: its X byte offset can
               reach past the line, into the lines below */
            tlo = ((s->txbase >> 20) & 0x1ff) * 16 * s->pitch + (((s->txbase >> 5) & 0xff) << 5);
            thi = tlo + (th - 1) * s->pitch + tsize / th;
        }
    }
    if (why >= 0) {
        laguna_b3_flush(dev);
        laguna_b3_fallback(b, why);
        return;
    }

    if (b->nprims
        && ((s->pitch != b->pitch) || (s->bpp != b->bpp) || (s->cx_off != b->cx_off) || (s->cy_off != b->cy_off)
            || (s->zy_off != b->zy_off) || (z8 != b->z8) || (b->nprims >= LG_B3_PRIMS) || ((b->nspans + nspans) > LG_B3_SPANS)
            || ((b->arena_used + tsize + 1024 + 8) > LG_B3_ARENA)))
        laguna_b3_flush(dev);
    /* a map read from lines the batch draws into: the batch first, as the
       CPU would have drawn it */
    if (b->nprims && (tlo < thi) && laguna_b3_meets(dev, b, tlo, thi))
        laguna_b3_flush(dev);
    if (!b->nprims) {
        b->pitch  = s->pitch;
        b->bpp    = s->bpp;
        b->cx_off = s->cx_off;
        b->cy_off = s->cy_off;
        b->zy_off = s->zy_off;
        b->z8     = z8;
        b->zused  = 0;
        b->ymin   = INT_MAX;
        b->ymax   = INT_MIN;
        b->xmax   = -1;
    }
    if (zon && !z8)
        b->zused = 1;
    dev->b3rec = 1;
}

/* The primitive's state into the batch, with copies of its map and TLUT. */
static void
laguna_b3_state(laguna_t *dev, const laguna_3d_t *s)
{
    laguna_b3_t *b = dev->b3;
    laguna_3d_t *o = &b->prims[b->nprims++];

    *o = *s;
    if (!s->tex)
        return;
    if (!b->have_tex || (b->tex_gen != dev->tex_gen)) {
        uint32_t size = s->tbpp ? (s->tw * s->tbpp * s->th) : (s->tw * s->th / 2);

        b->tex_off = b->arena_used;
        memcpy(b->arena + b->tex_off, dev->tex_cache, size);
        b->arena_used += (size + 3) & ~3;
        b->tex_gen  = dev->tex_gen;
        b->have_tex = 1;
    }
    o->tdata = b->arena + b->tex_off;
    if (s->tlut && (s->tmode <= 2)) {
        if (!b->have_tlut || (b->tlut_gen != dev->tlut_gen)) {
            b->tlut_off = b->arena_used;
            memcpy(b->arena + b->tlut_off, dev->tlut, sizeof(dev->tlut));
            b->arena_used += sizeof(dev->tlut);
            b->tlut_gen  = dev->tlut_gen;
            b->have_tlut = 1;
        }
        o->tlutp = (const uint32_t *) (b->arena + b->tlut_off);
    }
}

/* Whether a span can draw anything: its row and some of its pixels inside
   the clip rectangle and the positive quadrant. x0, x1: those pixels. */
static int
laguna_span_live(const laguna_3d_t *s, const laguna_span_t *sp, int *x0, int *x1)
{
    int a = sp->xa, e = sp->xb;

    if (sp->y < 0)
        return 0;
    if ((s->clipy & 0x80000000) && (sp->y > (int) ((s->clipy >> 16) & 0x7ff)))
        return 0;
    if ((s->clipy & 0x8000) && (sp->y < (int) (s->clipy & 0x7ff)))
        return 0;
    if (a < 0)
        a = 0;
    if ((s->clipx & 0x8000) && (a < (int) (s->clipx & 0x7ff)))
        a = s->clipx & 0x7ff;
    if ((s->clipx & 0x80000000) && (e > (int) ((s->clipx >> 16) & 0x7ff)))
        e = (s->clipx >> 16) & 0x7ff;
    *x0 = a;
    *x1 = e;
    return a <= e;
}

static void
laguna_3d_emit(laguna_t *dev, const laguna_3d_t *s, laguna_span_t *sp)
{
    laguna_b3_t *b;
    int          x0, x1;

    if (!dev->b3rec) {
        laguna_3d_span(dev, s, sp);
        return;
    }
    b        = dev->b3;
    sp->prim = b->nprims - 1;
    b->spans[b->nspans++] = *sp;
    if (laguna_span_live(s, sp, &x0, &x1)) {
        if (sp->y < b->ymin)
            b->ymin = sp->y;
        if (sp->y > b->ymax)
            b->ymax = sp->y;
        if (x1 > b->xmax)
            b->xmax = x1;
    }
}

static void
laguna_3d_draw(laguna_t *dev, uint32_t inst)
{
    laguna_3d_t   s;
    laguna_span_t sp;
    int           op   = (inst >> 27) & 3;
    uint32_t      xr   = laguna_r3d32(dev, 0x00);
    uint32_t      yr   = laguna_r3d32(dev, 0x04);
    int32_t       xm   = xr & 0x07ffffff;
    int32_t       y0   = (yr >> 16) & 0x7ff;
    int32_t       dx   = laguna_sx(laguna_r3d32(dev, 0x14), 29);
    uint32_t      yc   = laguna_r3d32(dev, 0x18);
    int           left = !!(xr & 0x80000000);
    int           n1 = yc & 0x7ff, n2 = (yc >> 16) & 0x7ff;
    /* without INITIAL_WIDTH the width accumulator starts from WIDTH1_3D as
       it stands: the drivers keep it at 1.0 (one pixel) between polygons */
    int32_t       w    = (int32_t) (laguna_r3d32(dev, 0x1c) & 0x07ffffff);
    int32_t       w2   = (int32_t) (laguna_r3d32(dev, 0x20) & 0x07ffffff);
    int32_t       dw1  = laguna_sx(laguna_r3d32(dev, 0x24), 29);
    int32_t       dw2  = laguna_sx(laguna_r3d32(dev, 0x28), 29);
    int           gour = !!(inst & IM_GOURAUD);
    int32_t       c[3], dcm[3], dco[3];
    uint32_t      z    = laguna_r3d32(dev, 0x44);
    int32_t       dzm  = laguna_r3d32(dev, 0x48), dzo = laguna_r3d32(dev, 0x4c);
    int32_t       a    = (laguna_r3d32(dev, 0xc0) & 0xffff00) << 0;
    int32_t       dam  = laguna_sx(laguna_r3d32(dev, 0xc4), 25), dao = laguna_sx(laguna_r3d32(dev, 0xc8), 25);
    int32_t       v    = laguna_r3d32(dev, 0x50), u = laguna_r3d32(dev, 0x54);
    int32_t       dvm  = laguna_r3d32(dev, 0x58), dum = laguna_r3d32(dev, 0x5c);
    int32_t       dvo  = laguna_r3d32(dev, 0x60), duo = laguna_r3d32(dev, 0x64);
    int32_t       d2vm = laguna_r3d32(dev, 0x68), d2um = laguna_r3d32(dev, 0x6c);
    int32_t       d2vo = laguna_r3d32(dev, 0x70), d2uo = laguna_r3d32(dev, 0x74);
    int32_t       dvoa = laguna_r3d32(dev, 0x78), duoa = laguna_r3d32(dev, 0x7c);
    int           persp;

    /* UV_Precision (5465 TX_CTL0_3D bit 23, TRM 10.2.8): with it the
       second-order texture deltas (D2*, *_ORTHO_ADD) are s.7.24, without it
       s.9.16, as they always are on the 5462/5464 (HRM 9.1.27-9.1.32, bit 23
       reserved there). They are kept with 24 fraction bits here (the 5465
       driver always sets the bit); s.9.16 ones are widened, saturating past
       s.7.24's range (more than 128 texels a pixel squared). */
    if (!((dev->chip == LAGUNA_5465) && (laguna_r3d32(dev, 0x120) & 0x800000))) {
        int32_t *d2[6] = { &d2vm, &d2um, &d2vo, &d2uo, &dvoa, &duoa };

        for (int i = 0; i < 6; i++) {
            int64_t w = (int64_t) laguna_sx((uint32_t) *d2[i], 26) * 256;

            *d2[i] = (w > INT32_MAX) ? INT32_MAX : ((w < INT32_MIN) ? INT32_MIN : (int32_t) w);
        }
    }

    if (laguna_log_level >= 3)
        laguna_log("Laguna: 3D draw %08x X %08x Y %08x DX %08x YC %08x W %08x/%08x DW %08x/%08x A %08x DA %08x/%08x ctl0 %08x tx0 %08x tx1 %08x tx2 %08x\n",
                   inst, xr, yr, laguna_r3d32(dev, 0x14), yc, laguna_r3d32(dev, 0x1c), w2, dw1, dw2,
                   laguna_r3d32(dev, 0xc0), laguna_r3d32(dev, 0xc4), laguna_r3d32(dev, 0xc8), laguna_r3d32(dev, 0x104), laguna_r3d32(dev, 0x120), laguna_r3d32(dev, 0x128), laguna_r3d32(dev, 0x12c));

    memset(&s, 0, sizeof(s));
    s.inst   = inst;
    s.ctl0   = laguna_r3d32(dev, 0x104);
    s.cmin   = laguna_r3d32(dev, 0x108);
    s.cmax   = laguna_r3d32(dev, 0x10c);
    s.ctl1   = laguna_r3d32(dev, 0x110);
    s.base0  = laguna_r3d32(dev, 0x114);
    s.base1  = laguna_r3d32(dev, 0x118);
    s.tx0    = laguna_r3d32(dev, 0x120);
    s.txbase = laguna_r3d32(dev, 0x124);
    s.tx1    = laguna_r3d32(dev, 0x128);
    s.tx2    = laguna_r3d32(dev, 0x12c);
    s.col0   = laguna_r3d32(dev, 0x130);
    s.col1   = laguna_r3d32(dev, 0x134);
    s.clipx  = laguna_r3d32(dev, 0x160);
    s.clipy  = laguna_r3d32(dev, 0x164);
    for (int i = 0; i < 8; i++)
        s.pat[i] = laguna_r3d32(dev, 0x140 + (i << 2));
    s.pmode  = s.ctl0 & 7;
    s.bpp    = (s.pmode <= 1) ? 1 : ((s.pmode <= 3) ? 2 : 4);
    s.pitch  = laguna_pitch(dev);
    s.cx_off = ((s.base0 >> 6) & 0x7f) << 6;
    s.cy_off = ((s.base1 >> 5) & 0xff) << 5;
    s.zy_off = ((s.base1 >> 21) & 0xff) << 5;
    s.pat_x  = (s.base0 >> 24) & 0x0f;
    s.pat_y  = (s.base0 >> 16) & 0x0f;
    s.host_color = !!(s.base0 & 0x2000);
    s.host_z     = !!(s.base0 & 0x4000);
    if (s.host_color || s.host_z)
        s.host_pitch = laguna_host_pitch(laguna_r3d32(dev, 0x240));
    s.zmask     = ~(((s.ctl1 >> 24) << 8) | (s.ctl1 & 0xff)) & 0xffff;
    s.stipple   = !!(inst & IM_STIPPLE);
    s.pattern   = !!(inst & IM_PATTERN);
    s.dither    = !!(inst & IM_DITHER) && (s.pmode >= 1) && (s.pmode <= 3);
    s.fetch     = !!(inst & IM_FETCH);
    s.color_off = !!(inst & IM_COLOR_OFF);
    s.tex       = (inst >> 16) & 3;
    s.tlutp     = dev->tlut;
    s.da_main   = laguna_r3d32(dev, 0xc4);
    s.da_ortho  = laguna_r3d32(dev, 0xc8);
    persp       = (s.tex == 3);

    c[0] = laguna_r3d32(dev, 0x08) & 0xffffff;
    c[1] = laguna_r3d32(dev, 0x0c) & 0xffffff;
    c[2] = laguna_r3d32(dev, 0x10) & 0xffffff;
    if (!(s.ctl0 & 7)) /* mapped colour: the red interpolator */
        c[1] = c[2] = c[0];
    for (int k = 0; k < 3; k++) {
        dcm[k] = gour ? (int32_t) laguna_r3d32(dev, 0x2c + k * 4) : 0;
        dco[k] = gour ? (int32_t) laguna_r3d32(dev, 0x38 + k * 4) : 0;
        if (!(s.ctl0 & 7)) {
            dcm[k] = gour ? (int32_t) laguna_r3d32(dev, 0x2c) : 0;
            dco[k] = gour ? (int32_t) laguna_r3d32(dev, 0x38) : 0;
        }
        s.dco[k] = dco[k];
    }
    s.dzo  = dzo;
    s.dao  = dao;
    s.d2uo = persp ? d2uo : 0;
    s.d2vo = persp ? d2vo : 0;

    /* Y_COUNT_3D: Area 1 is a count + 1 lines, Area 2 a count of lines
       (HRM 9.1.7). The HRM puts Area 1's count in 26:16; the drivers of
       both chips (Windows 98's cirruslg.drv on the 5464, the 5465's
       CLVMD3D.DLL) put it in 10:0 and Area 2's in 26:16 -- the shapes only
       close that way. The + 1: Tomb Raider II's 256-line background tiles
       come as Y_COUNT 0FFh and the next row of tiles starts 256 lines down;
       cirruslg.drv's triangles reach their opposite vertex after it. */
    if (op == 2)
        n1++;

    /* the GPU lane: batched, or drawn at once after the batch */
    if (dev->b3)
        laguna_b3_begin(dev, &s, (op == 0) ? 1 : ((op == 1) ? ((n1 ? n1 : n2) + 1) : (n1 + n2)));

    if (s.tex) {
        laguna_3d_tex_load(dev, &s);
        s.tlut     = !!(s.tx0 & 0x10000);
        s.tlut_off = ((s.tx0 >> 28) & 0x0f) << 4;
        dev->tex_prims[s.tmode & 0x0f]++;
        if (s.tlut)
            dev->tex_prims_tlut++;
        if (s.tx0 & 0x40000)
            s.filter = (dev->chip == LAGUNA_5465) ? 2 : 1;
    }
    if (dev->b3rec)
        laguna_b3_state(dev, &s);

    memset(&sp, 0, sizeof(sp));
    sp.step = 1;

    if (op == 0) { /* DRAW_POINT */
        sp.x0 = sp.xa = sp.xb = xm >> 16;
        sp.y  = y0;
        sp.n  = -1;
        memcpy(sp.c, c, sizeof(sp.c));
        sp.z = z;
        sp.a = a;
        sp.u = (int64_t) u << 8;
        sp.v = (int64_t) v << 8;
        laguna_3d_emit(dev, &s, &sp);
        dev->b3rec = 0;
        return;
    }

    if (op == 1) {
        /* DRAW_LINE (3D Programmer's Guide table 3-51): every step adds
           DX_MAIN_3D to X and DWIDTH2_3D (DY_MAIN) to Y -- one of them
           +-1.0 --, the colours, Z, alpha and texture their _MAIN deltas. */
        int     cnt = n1 ? n1 : n2;
        int32_t yy  = yr & 0x07ffffff;
        int32_t dy  = laguna_sx(laguna_r3d32(dev, 0x28), 29);
        int64_t ul = (int64_t) u << 8, vl = (int64_t) v << 8;
        int64_t dul = (int64_t) dum << 8, dvl = (int64_t) dvm << 8;

        for (int i = 0; i <= cnt; i++) {
            sp.x0 = sp.xa = sp.xb = xm >> 16;
            sp.y  = yy >> 16;
            sp.n  = i;
            memcpy(sp.c, c, sizeof(sp.c));
            sp.z = z;
            sp.a = a;
            sp.u = ul;
            sp.v = vl;
            laguna_3d_emit(dev, &s, &sp);
            xm += dx;
            yy += dy;
            for (int k = 0; k < 3; k++)
                c[k] += dcm[k];
            z += dzm;
            a += dam;
            ul += dul;
            vl += dvl;
            if (persp) {
                dul += d2um;
                dvl += d2vm;
            }
        }
        dev->b3rec = 0;
        return;
    }

    /* DRAW_POLY: area 1 then area 2, a span per scanline from the main
       slope towards X_3D bit 31's side. */
    {
        /* Texture coordinates with 24 bits of fraction: the first-order
           deltas are 16.16, the second-order ones (D2*, *_ORTHO_ADD) 8.24
           -- the 5465 driver's values only add up across a face that way. */
        int64_t vm = (int64_t) v << 8, um = (int64_t) u << 8;
        int64_t dvo_l = (int64_t) dvo << 8, duo_l = (int64_t) duo << 8;
        int64_t dvm_l = (int64_t) dvm << 8, dum_l = (int64_t) dum << 8;
        int     lines = n1 + n2;

        sp.n = -1;
        for (int i = 0; i < lines; i++) {
            int     y = y0 + i;
            int32_t ww;
            int     xa, xb;

            /* Area 2 starts at WIDTH2 (the 5465 driver's triangles); the
               5462/5464 load it only with INITIAL_WIDTH, else the width
               runs on */
            if ((i == n1) && ((dev->chip == LAGUNA_5465) || (inst & IM_WIDTH)))
                w = w2 ? w2 : w;
            ww = w;

            /* WIDTH is the span's pixel count, not its extent: 1.0 is one
               pixel, the main slope's (the SRM's sample code keeps WIDTH1_3D
               at 1.0 between flat-topped polygons, "reset initial width back
               to 1"). The span covers X .. X + W - 1, its pixels from
               int(X) to int(X + W - 1). CLVMD3D.DLL's triangles depend on it:
               two triangles sharing an edge meet at the same real X, and with
               the Right Edge Disable it sets on all of them every pixel is
               drawn once (Forsaken's 320x200 video mesh: exactly 64000
               pixels; one more each, as before, drew the shared edges twice,
               bright lines under its additive blend). */
            if (left) {
                xb = xm >> 16; /* the main slope's pixel is the rightmost */
                xa = (xm - ww + 0x10000) >> 16;
            } else {
                xa = xm >> 16;
                xb = (xm + ww - 0x10000) >> 16;
            }
            if (!((i == 0) && (yr & 0x40000000)) && !((i == lines - 1) && (yr & 0x20000000)) && (xb >= xa)) {
                /* the edge disables drop the span's leftmost / rightmost
                   pixel; the interpolators still step through it */
                sp.y      = y;
                sp.xa     = xa;
                sp.xb     = xb;
                sp.x0     = left ? xb : xa;
                sp.step   = left ? -1 : 1;
                sp.skip_l = !!(xr & 0x40000000);
                sp.skip_r = !!(xr & 0x20000000);
                memcpy(sp.c, c, sizeof(sp.c));
                sp.z  = z;
                sp.a  = a;
                sp.u  = um;
                sp.v  = vm;
                sp.du = duo_l;
                sp.dv = dvo_l;
                laguna_3d_emit(dev, &s, &sp);
            }

            /* step the main slope */
            xm += dx;
            w += (i < n1) ? dw1 : dw2;
            if (w < 0)
                w = 0;
            for (int k = 0; k < 3; k++)
                c[k] += dcm[k];
            z += dzm;
            a += dam;
            vm += dvm_l;
            um += dum_l;
            if (persp) {
                dvm_l += d2vm;
                dum_l += d2um;
                dvo_l += dvoa;
                duo_l += duoa;
            }
        }
    }
    dev->b3rec = 0;
}

/* ------------------------------------------------------------------------ */
/* GPU lane: Vulkan                                                          */
/* ------------------------------------------------------------------------ */

#ifndef LAGUNA_GPU_HAVE_VULKAN
static int
laguna_gpu_init(UNUSED(laguna_t *dev))
{
    pclog("Laguna GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return 0;
}

static void
laguna_gpu_close(UNUSED(laguna_t *dev))
{
}

static int
laguna_gpu_run(UNUSED(laguna_t *dev))
{
    return 0;
}
#else
#    include <beige/vid_cl_gd546x_vk.h>
#    include <beige/laguna_3d_gpu_spv.h>

/* The kernel's records (vid_cl_gd546x_3d_gpu.comp): every field 4 bytes */
typedef struct {
    uint32_t inst, ctl0, cmin, cmax, tx0, tx1, tx2, col0, col1, clipx, clipy;
    uint32_t pat[8];
    int32_t  bpp, pmode, pitch, cx_off, cy_off, zy_off;
    int32_t  tex, tw, th, tmode, tbpp, toff, tlut, tlut_off, tlutw, filter;
    int32_t  pat_x, pat_y, stipple, pattern, dither, fetch, color_off;
    uint32_t da_main, da_ortho;
    int32_t  dco[3], dzo, dao, d2uo, d2vo, pad;
} laguna_gpu_state_t;

typedef struct {
    int32_t  y, xa, xb, x0, step, skip, n, prim;
    int32_t  c[3], z, a;
    uint32_t u[2], v[2], du[2], dv[2];
    int32_t  pad;
} laguna_gpu_span_t;

typedef struct {
    uint32_t first, count;
} laguna_gpu_row_t;

_Static_assert(sizeof(laguna_gpu_state_t) == 52 * 4, "laguna_gpu_state_t layout");
_Static_assert(sizeof(laguna_gpu_span_t) == 22 * 4, "laguna_gpu_span_t layout");

#    define LG_GPU_UPS 4096

typedef struct laguna_gpu_t {
    laguna_vk_t   vk;
    uint8_t      *shadow;    /* what the GPU's mirror of the RDRAM holds */
    uint8_t      *shadow_ok; /* per 4 KB page: shadow valid */
    uint32_t      row_count[LG_B3_ROWS], row_first[LG_B3_ROWS];
    VkBufferCopy  up[LG_GPU_UPS];
    int           nup;
    uint64_t      up_bytes, down_bytes, us_total;
} laguna_gpu_t;

static int
laguna_gpu_init(laguna_t *dev)
{
    laguna_gpu_t          *g = (laguna_gpu_t *) calloc(1, sizeof(laguna_gpu_t));
    const laguna_vk_desc_t d = {
        .tag       = "Laguna GPU",
        .app_name  = "Beige Cirrus Laguna3D",
        .vram_size = dev->phys_size,
        .tex_arena = LG_B3_ARENA,
        .rec_size  = { sizeof(laguna_gpu_state_t) * LG_B3_PRIMS, 16, sizeof(laguna_gpu_span_t) * LG_B3_SPANS,
                       sizeof(laguna_gpu_row_t) * LG_B3_ROWS },
        .spv       = (const uint32_t *) laguna_gpu_spv,
        .spv_size  = sizeof(laguna_gpu_spv),
        .queries   = 0,
        .slots     = 1,
        .push_size = 8,
        .vram      = NULL
    };

    if (!g)
        return 0;
    g->shadow    = (uint8_t *) malloc(dev->phys_size);
    g->shadow_ok = (uint8_t *) calloc(1, (dev->phys_size >> 12) + 1);
    if (!g->shadow || !g->shadow_ok || !laguna_vk_open(&g->vk, &d)) {
        free(g->shadow);
        free(g->shadow_ok);
        free(g);
        return 0;
    }
    dev->b3->gpu = g;
    pclog("Laguna GPU: 3D on the host GPU%s\n", dev->b3->verify ? ", every batch verified on the CPU" : "");
    return 1;
}

static void
laguna_gpu_close(laguna_t *dev)
{
    laguna_gpu_t *g = dev->b3 ? dev->b3->gpu : NULL;

    if (!g)
        return;
    laguna_vk_log("Laguna GPU: %llu KB up, %llu KB down, %llu us in GPU batches\n", (unsigned long long) (g->up_bytes >> 10),
               (unsigned long long) (g->down_bytes >> 10), (unsigned long long) g->us_total);
    laguna_vk_close(&g->vk);
    free(g->shadow);
    free(g->shadow_ok);
    free(g);
    dev->b3->gpu = NULL;
}

/* The pages of [lo, hi) whose bytes differ from the mirror's: into the
   staging buffer, and a copy to the mirror. */
static int
laguna_gpu_upload(laguna_t *dev, uint32_t lo, uint32_t hi)
{
    laguna_gpu_t *g     = dev->b3->gpu;
    uint8_t      *stage = (uint8_t *) g->vk.b[LAGUNA_VK_B_VSTAGE].map;

    for (uint32_t pg = lo >> 12; pg <= ((hi - 1) >> 12); pg++) {
        uint32_t a = pg << 12, n = 0x1000;

        if ((a + n) > dev->phys_size)
            n = dev->phys_size - a;
        if (g->shadow_ok[pg] && !memcmp(g->shadow + a, dev->svga.vram + a, n))
            continue;
        memcpy(g->shadow + a, dev->svga.vram + a, n);
        memcpy(stage + a, dev->svga.vram + a, n);
        g->shadow_ok[pg] = 1;
        g->up_bytes += n;
        if (g->nup && ((g->up[g->nup - 1].srcOffset + g->up[g->nup - 1].size) == a))
            g->up[g->nup - 1].size += n;
        else {
            if (g->nup >= LG_GPU_UPS)
                return 0;
            g->up[g->nup].srcOffset = g->up[g->nup].dstOffset = a;
            g->up[g->nup].size                                = n;
            g->nup++;
        }
    }
    return 1;
}

/* Draw the batch on the GPU: 1, or 0 to leave it to the CPU (RDRAM
   untouched). With LAGUNA_3D_VERIFY the CPU draws it too and keeps its
   bytes; the two are compared. */
static int
laguna_gpu_run(laguna_t *dev)
{
    laguna_b3_t        *b  = dev->b3;
    laguna_gpu_t       *g  = b->gpu;
    laguna_vk_slot_t   *sl = &g->vk.slot[0];
    laguna_gpu_state_t *grs = (laguna_gpu_state_t *) sl->rech[LAGUNA_VK_R_STATES].map;
    laguna_gpu_span_t  *gp = (laguna_gpu_span_t *) sl->rech[LAGUNA_VK_R_SPANS].map;
    laguna_gpu_row_t   *gr = (laguna_gpu_row_t *) sl->rech[LAGUNA_VK_R_ROWS].map;
    VkCommandBuffer     cb = sl->cb;
    VkBufferCopy        down[2];
    int                 ndown = 0, nrows = 0, nlive = 0, chunks;
    uint32_t            at = 0, pc[2];
    uint64_t            t0 = laguna_vk_now_us();
    int                 why;

    if (b->ymin > b->ymax) {
        /* nothing can draw: nothing to do (the CPU would only step) */
        return 1;
    }
    if (b->ymax >= LG_B3_ROWS) {
        why = LG_FB_ROWS;
        goto fallback;
    }
    /* each pixel's bytes in its own row's lines */
    if (((b->cx_off + (uint32_t) (b->xmax + 1) * b->bpp) > b->pitch) || (b->zused && ((uint32_t) (b->xmax + 1) * 2 > b->pitch))) {
        why = LG_FB_PASTPITCH;
        goto fallback;
    }
    down[ndown].srcOffset = down[ndown].dstOffset = (b->ymin + b->cy_off) * b->pitch;
    down[ndown].size                              = (b->ymax - b->ymin + 1) * b->pitch;
    ndown++;
    if (b->zused) {
        down[ndown].srcOffset = down[ndown].dstOffset = (b->ymin + b->zy_off) * b->pitch;
        down[ndown].size                              = (b->ymax - b->ymin + 1) * b->pitch;
        if ((down[1].srcOffset < (down[0].srcOffset + down[0].size)) && (down[0].srcOffset < (down[1].srcOffset + down[1].size))) {
            why = LG_FB_ALIAS;
            goto fallback;
        }
        ndown++;
    }
    for (int i = 0; i < ndown; i++) {
        if ((down[i].srcOffset + down[i].size) > dev->phys_size) {
            why = LG_FB_PASTRDRAM;
            goto fallback;
        }
    }

    /* the records */
    for (int i = 0; i < b->nprims; i++) {
        const laguna_3d_t  *s = &b->prims[i];
        laguna_gpu_state_t *o = &grs[i];

        o->inst  = s->inst;
        o->ctl0  = s->ctl0;
        o->cmin  = s->cmin;
        o->cmax  = s->cmax;
        o->tx0   = s->tx0;
        o->tx1   = s->tx1;
        o->tx2   = s->tx2;
        o->col0  = s->col0;
        o->col1  = s->col1;
        o->clipx = s->clipx;
        o->clipy = s->clipy;
        memcpy(o->pat, s->pat, sizeof(o->pat));
        o->bpp       = s->bpp;
        o->pmode     = s->pmode;
        o->pitch     = s->pitch;
        o->cx_off    = s->cx_off;
        o->cy_off    = s->cy_off;
        o->zy_off    = s->zy_off;
        o->tex       = s->tex;
        o->tw        = s->tw;
        o->th        = s->th;
        o->tmode     = s->tmode;
        o->tbpp      = s->tbpp;
        o->toff      = s->tex ? (int32_t) (s->tdata - b->arena) : 0;
        o->tlut      = s->tlut;
        o->tlut_off  = s->tlut_off;
        o->tlutw     = (s->tex && s->tlut && (s->tmode <= 2)) ? (int32_t) (((const uint8_t *) s->tlutp - b->arena) >> 2) : 0;
        o->filter    = s->filter;
        o->pat_x     = s->pat_x;
        o->pat_y     = s->pat_y;
        o->stipple   = s->stipple;
        o->pattern   = s->pattern;
        o->dither    = s->dither;
        o->fetch     = s->fetch;
        o->color_off = s->color_off;
        o->da_main   = s->da_main;
        o->da_ortho  = s->da_ortho;
        for (int k = 0; k < 3; k++)
            o->dco[k] = s->dco[k];
        o->dzo  = s->dzo;
        o->dao  = s->dao;
        o->d2uo = s->d2uo;
        o->d2vo = s->d2vo;
        o->pad  = 0;
    }

    /* the live spans grouped by row, each row in submission order */
    memset(g->row_count, 0, sizeof(g->row_count));
    for (int i = 0; i < b->nspans; i++) {
        int x0, x1;

        if (laguna_span_live(&b->prims[b->spans[i].prim], &b->spans[i], &x0, &x1))
            g->row_count[b->spans[i].y]++;
    }
    for (int y = b->ymin; y <= b->ymax; y++) {
        g->row_first[y] = at;
        if (g->row_count[y]) {
            gr[nrows].first = at;
            gr[nrows].count = g->row_count[y];
            nrows++;
        }
        at += g->row_count[y];
    }
    for (int i = 0; i < b->nspans; i++) {
        const laguna_span_t *sp = &b->spans[i];
        laguna_gpu_span_t   *o;
        int                  x0, x1;

        if (!laguna_span_live(&b->prims[sp->prim], sp, &x0, &x1))
            continue;
        o       = &gp[g->row_first[sp->y]++];
        o->y    = sp->y;
        o->xa   = sp->xa;
        o->xb   = sp->xb;
        o->x0   = sp->x0;
        o->step = sp->step;
        o->skip = sp->skip_l | (sp->skip_r << 1);
        o->n    = sp->n;
        o->prim = sp->prim;
        for (int k = 0; k < 3; k++)
            o->c[k] = sp->c[k];
        o->z     = sp->z;
        o->a     = sp->a;
        o->u[0]  = (uint32_t) sp->u;
        o->u[1]  = (uint32_t) ((uint64_t) sp->u >> 32);
        o->v[0]  = (uint32_t) sp->v;
        o->v[1]  = (uint32_t) ((uint64_t) sp->v >> 32);
        o->du[0] = (uint32_t) sp->du;
        o->du[1] = (uint32_t) ((uint64_t) sp->du >> 32);
        o->dv[0] = (uint32_t) sp->dv;
        o->dv[1] = (uint32_t) ((uint64_t) sp->dv >> 32);
        o->pad   = 0;
        nlive++;
    }
    chunks = (b->xmax + 1 + 63) / 64;
    if (!nrows || (chunks <= 0))
        return 1;

    /* the lines in (only the pages that changed since the mirror had them) */
    g->nup = 0;
    for (int i = 0; i < ndown; i++) {
        if (!laguna_gpu_upload(dev, (uint32_t) down[i].srcOffset, (uint32_t) (down[i].srcOffset + down[i].size))) {
            /* no room: forget the mirror */
            memset(g->shadow_ok, 0, (dev->phys_size >> 12) + 1);
            why = LG_FB_SUBMIT;
            goto fallback;
        }
    }
    if (b->arena_used)
        memcpy(g->vk.b[LAGUNA_VK_B_TSTAGE].map, b->arena, b->arena_used);

    {
        VkCommandBufferBeginInfo bi    = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si    = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             rc[4] = {
            { 0, 0, sizeof(laguna_gpu_state_t) * b->nprims },
            { 0, 0, 0 },
            { 0, 0, sizeof(laguna_gpu_span_t) * nlive },
            { 0, 0, sizeof(laguna_gpu_row_t) * nrows }
        };
        VkBufferCopy tc = { 0, 0, b->arena_used };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        if (g->nup)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[LAGUNA_VK_B_VSTAGE].buf, g->vk.b[LAGUNA_VK_B_VRAM].buf, g->nup, g->up);
        if (tc.size)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[LAGUNA_VK_B_TSTAGE].buf, g->vk.b[LAGUNA_VK_B_TEX].buf, 1, &tc);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                g->vk.vkCmdCopyBuffer(cb, sl->rech[i].buf, sl->rec[i].buf, 1, &rc[i]);
        laguna_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = nrows;
        pc[1] = dev->phys_size;
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, nrows, chunks, 1);
        laguna_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[LAGUNA_VK_B_VRAM].buf, g->vk.b[LAGUNA_VK_B_VSTAGE].buf, ndown, down);
        laguna_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->fence) != VK_SUCCESS) {
            /* the uploads never happened */
            memset(g->shadow_ok, 0, (dev->phys_size >> 12) + 1);
            why = LG_FB_SUBMIT;
            goto fallback;
        }
        g->vk.vkWaitForFences(g->vk.dev, 1, &sl->fence, VK_TRUE, UINT64_MAX);
    }

    /* the lines out: the GPU's bytes are now the mirror's */
    {
        const uint8_t *stage = (const uint8_t *) g->vk.b[LAGUNA_VK_B_VSTAGE].map;

        if (b->verify) {
            uint32_t bad = 0, first = 0, fa = 0;

            for (int i = 0; i < b->nspans; i++)
                laguna_3d_span(dev, &b->prims[b->spans[i].prim], &b->spans[i]);
            for (int i = 0; i < ndown; i++) {
                for (uint32_t k = (uint32_t) down[i].srcOffset; k < (uint32_t) (down[i].srcOffset + down[i].size); k++) {
                    if (stage[k] != dev->svga.vram[k]) {
                        if (!bad++)
                            fa = k;
                    }
                }
            }
            b->v_flushes++;
            if (bad) {
                first = fa;
                b->v_bad++;
                pclog("Laguna 3D verify (GPU): batch %llu: %u bytes differ (first at %06X: GPU %02X, CPU %02X), %d primitives, %d spans\n",
                      (unsigned long long) b->batches, bad, first, stage[first], dev->svga.vram[first], b->nprims, b->nspans);
            }
            if (!(b->v_flushes % 500) || (bad && (b->v_bad <= 20)))
                pclog("Laguna 3D verify (GPU): %llu batches compared, %llu differed\n", (unsigned long long) b->v_flushes,
                      (unsigned long long) b->v_bad);
        }
        for (int i = 0; i < ndown; i++) {
            uint32_t lo = (uint32_t) down[i].srcOffset, n = (uint32_t) down[i].size;

            memcpy(g->shadow + lo, stage + lo, n);
            if (!b->verify) {
                memcpy(dev->svga.vram + lo, stage + lo, n);
                for (uint32_t a = lo & ~0xfffu; a < lo + n; a += 0x1000)
                    dev->svga.changedvram[a >> 12] = dev->svga.monitor->mon_changeframecount;
                if (dev->core) /* written behind the core's back */
                    vgacore_invalidate(&dev->svga);
                if ((lo < dev->tex_hi) && ((lo + n) > dev->tex_lo))
                    dev->tex_valid = 0;
            }
            g->down_bytes += n;
        }
    }
    b->gpu_batches++;
    g->us_total += laguna_vk_now_us() - t0;
    return 1;

fallback:
    laguna_b3_fallback(b, why);
    return 0;
}
#endif

/* LAGUNA_GPU=1 or the "gpu_raster" option: the batch, and the GPU behind it
   when Vulkan opens. */
static void
laguna_b3_init(laguna_t *dev, int gpu)
{
    laguna_b3_t *b;
    const char  *v = getenv("LAGUNA_3D_VERIFY");

    if (getenv("LAGUNA_GPU"))
        gpu = (*getenv("LAGUNA_GPU") == '1');
    if (!gpu)
        return;
    b         = (laguna_b3_t *) calloc(1, sizeof(laguna_b3_t));
    b->prims  = (laguna_3d_t *) calloc(LG_B3_PRIMS, sizeof(laguna_3d_t));
    b->spans  = (laguna_span_t *) calloc(LG_B3_SPANS, sizeof(laguna_span_t));
    b->arena  = (uint8_t *) calloc(1, LG_B3_ARENA);
    b->verify = v && (*v == '1');
    if (!b->prims || !b->spans || !b->arena) {
        free(b->prims);
        free(b->spans);
        free(b->arena);
        free(b);
        return;
    }
    dev->b3 = b;
    if (!laguna_gpu_init(dev)) {
        /* no Vulkan: the CPU draws everything at once, as without the option */
        pclog("Laguna GPU: Vulkan not available, 3D stays on the CPU\n");
        free(b->prims);
        free(b->spans);
        free(b->arena);
        free(b);
        dev->b3 = NULL;
    }
}

static void
laguna_b3_close(laguna_t *dev)
{
    laguna_b3_t *b = dev->b3;

    if (!b)
        return;
    laguna_b3_flush(dev);
    pclog("Laguna GPU: %llu batches (%llu on the GPU), %llu primitives, %llu spans\n", (unsigned long long) b->batches,
          (unsigned long long) b->gpu_batches, (unsigned long long) b->prims_total, (unsigned long long) b->spans_total);
    for (int i = 0; i < LG_FB_COUNT; i++) {
        if (b->fb[i])
            pclog("Laguna GPU: on the CPU, %s: %llu\n", laguna_fb_name[i], (unsigned long long) b->fb[i]);
    }
    if (b->verify)
        pclog("Laguna 3D verify (GPU): %llu batches compared, %llu differed\n", (unsigned long long) b->v_flushes,
              (unsigned long long) b->v_bad);
    laguna_gpu_close(dev);
    free(b->prims);
    free(b->spans);
    free(b->arena);
    free(b);
    dev->b3 = NULL;
}

/* ------------------------------------------------------------------------ */
/* MMIO dispatch                                                            */
/* ------------------------------------------------------------------------ */

/* 5465 video windows (MMIO 8000h, 100h a window), as CLGDD32.DLL programs
   them: 80E4h is the control (bit 0 a register load the hardware completes,
   bit 1 the window on: the driver takes a window whose bit 1 is clear and
   waits for bit 0 to clear before writing the others). */
static void
laguna_vw_write(laguna_t *dev, int r, uint32_t val, int size)
{
    for (int i = 0; i < size; i++)
        dev->vwregs[(r + i) & 0xfff] = val >> (i * 8);
    if (laguna_log_level >= 1)
        laguna_log("Laguna: VW write %04x <- %08x (%d) @%04x:%08x\n", 0x8000 | r, val, size, CS, cpu_state.pc);
    if (((r & 0xff) <= 0xe4) && (((r & 0xff) + size) > 0xe4)) {
        dev->vw_pending |= 1 << ((r >> 8) & 7);
        dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
    }
}

static uint32_t
laguna_vw_read(laguna_t *dev, int r, int size)
{
    uint32_t ret = 0;

    for (int i = 0; i < size; i++)
        ret |= dev->vwregs[(r + i) & 0xfff] << (i * 8);
    return ret;
}

static inline uint32_t
laguna_vw32(const laguna_t *dev, int w, int r)
{
    const uint8_t *p = &dev->vwregs[(w << 8) + r];

    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
}

static inline uint32_t
laguna_vw16(const laguna_t *dev, int w, int r)
{
    return dev->vwregs[(w << 8) + r] | (dev->vwregs[(w << 8) + r + 1] << 8);
}

static inline uint32_t
laguna_yuv_px(int y, int u, int v)
{
    y = (298 * (y - 16)) >> 8;
    u -= 128;
    v -= 128;
    return (laguna_clamp255(y + ((409 * v) >> 8)) << 16) | (laguna_clamp255(y - ((100 * u + 208 * v) >> 8)) << 8) |
           laguna_clamp255(y + ((516 * u) >> 8));
}

/* One source pixel of a video window, as 24-bit RGB. Formats (80E4h
   11:8, from CLGDD32.DLL's UpdateOverlay): 0 YUV 4:2:2, 3 CLPL (planar
   4:2:0, U and V at 8028h/802Ch), 8 RGB 5:6:5, 9 RGB 5:5:5 (inferred: the
   driver's FourCC 3), B RGB 8:8:8:8. */
static uint32_t
laguna_vw_pixel(laguna_t *dev, int w, int fmt, uint32_t row, uint32_t pitch, int sy, int sx)
{
    uint8_t *vram = dev->svga.vram;
    uint32_t m    = dev->vram_mask;
    uint32_t t;

    switch (fmt) {
        case 0x8:
            t = vram[(row + sx * 2) & m] | (vram[(row + sx * 2 + 1) & m] << 8);
            return (laguna_x5(t >> 11) << 16) | (laguna_x6(t >> 5) << 8) | laguna_x5(t);
        case 0x9:
            t = vram[(row + sx * 2) & m] | (vram[(row + sx * 2 + 1) & m] << 8);
            return (laguna_x5(t >> 10) << 16) | (laguna_x5(t >> 5) << 8) | laguna_x5(t);
        case 0xb:
            return *(uint32_t *) &vram[(row + sx * 4) & m & ~3] & 0xffffff;
        case 0x3: {
            /* CLPL: Y plane, then quarter-size U and V planes (pitch / 2) */
            uint32_t uo = laguna_vw32(dev, w, 0x28), vo = laguna_vw32(dev, w, 0x2c);
            uint32_t ci = (sy >> 1) * (pitch >> 1) + (sx >> 1);

            return laguna_yuv_px(vram[(row + sx) & m], vram[(uo + ci) & m], vram[(vo + ci) & m]);
        }
        default: {
            /* YUV 4:2:2 as U Y0 V Y1 in RDRAM: the driver gives YUY2 and
               UYVY surfaces the same format, and a YUY2 surface is locked
               through the 16-bit byte-swap aperture (OVLTEST's YUY2 colour
               bars come out right this way) */
            uint32_t a = (row + (sx & ~1) * 2) & m;

            return laguna_yuv_px(vram[(a + ((sx & 1) ? 3 : 1)) & m], vram[a], vram[(a + 2) & m]);
        }
    }
}

/* The video windows over the primary display, a line at a time (svga's
   dac_render_post, with the primary line already drawn). Registers, as
   CLGDD32.DLL programs window n at 8000h + n * 100h (inferred from its
   UpdateOverlay and OVLTEST's rectangles): 00h/04h X start/end, 06h source
   width (pixels), 08h X step (16-bit fraction), 0Ch X phase, 10h/12h Y
   start/end, 14h Y step, 18h Y phase, 20h source address, 40h source
   pitch, 44h/48h the destination colour key range, E4h control (bit 1 on,
   bit 4 destination colour key, 11:8 format). */
/* One pixel of the 5462/5464's video format (C0h 5:0) at screen pixel x of
   the line at memaddr: depth 5:4 (8/16/24/32 bpp), format 3:1 as the
   graphics field (0 palettized, 1 greyscale, 4 AccuPak at 8 bpp; 3 RGB 5:5:5,
   5 YUV 4:2:2, else 5:6:5 at 16 bpp). A 16 bpp video window in an 8 bpp
   frame buffer shows each pixel for two pixel periods (HRM 5.5). */
static uint32_t
laguna_vfmt_pixel(laguna_t *dev, uint32_t memaddr, int x, int gbytes)
{
    svga_t  *svga  = &dev->svga;
    uint32_t m     = svga->vram_display_mask;
    int      depth = (dev->format >> 4) & 3, fmt = (dev->format >> 1) & 7;
    int      vb    = depth + 1;
    uint32_t a;
    uint32_t t;

    if (vb == gbytes)
        a = memaddr + x * vb;
    else if ((gbytes == 1) && (vb == 2))
        a = memaddr + (x & ~1);
    else
        a = memaddr + x * gbytes;
    a &= m;
    switch (depth) {
        case 0:
            if (fmt == 1)
                return video_8togs[svga->vram[a]] & 0xffffff;
            if (fmt == 4) {
                uint32_t pk = *(uint32_t *) &svga->vram[a & ~3];

                return laguna_yuv_rgb(((pk >> (12 + 5 * (x & 3))) & 0x1f) << 3, (pk >> 4) & 0xfc, (pk << 2) & 0xfc);
            }
            return svga->pallook[svga->vram[a]] & 0xffffff;
        case 1:
            if (fmt == 5) {
                const uint8_t *s = &svga->vram[a & ~3];

                return laguna_yuv_rgb(((a >> 1) & 1) ? s[3] : s[1], s[0], s[2]);
            }
            t = svga->vram[a] | (svga->vram[(a + 1) & m] << 8);
            if (fmt == 3)
                return (laguna_x5(t >> 10) << 16) | (laguna_x5(t >> 5) << 8) | laguna_x5(t);
            return (laguna_x5(t >> 11) << 16) | (laguna_x6(t >> 5) << 8) | laguna_x5(t);
        default:
            return svga->vram[a] | (svga->vram[(a + 1) & m] << 8) | (svga->vram[(a + 2) & m] << 16);
    }
}

/* Window 2 of the 5462/5464 (HRM 5.8-5.13, appendix C2): with ENABLE_2 and
   FORMAT_2 (START_BLT_2 D4h bits 7/6) the pixels inside X_START_2..X_END_2,
   Y_START_2..Y_END_2 (end exclusive; a start past the end wraps around the
   screen edge) are shown in the video format, when the overlay control (B4h
   7:6) selects the internal overlay (00b/11b). The 01b/10b external overlay
   takes its pixels from the feature connector (appendix C2 3.2.3 and 4.2.1:
   EVIDEO#/EDCLK# low and the pixel on P[7:0], in window 2, with 10b only
   where the colour key B8h/BCh compares true); nothing in Beige drives the
   connector, whose inputs have pull-ups, so the graphics pixel stays. Windows 1 and 3 can
   only use the video format with 9-bit RDRAMs (a pixel tag): not modelled,
   so they are always graphics. */
static void
laguna_win2_render(laguna_t *dev, uint32_t memaddr, uint32_t *p, int line)
{
    svga_t *svga = &dev->svga;
    uint8_t st2  = dev->mmio[0xd4];
    int     ovl  = dev->mmio[0xb4] >> 6;
    int     x0, x1, y0, y1, inx, iny, gbytes;

    if (((st2 & 0xc0) != 0xc0) || (ovl == 1) || (ovl == 2) || !(dev->vs_control & VSC_EXT_DISP))
        return;
    x0 = laguna_r16(dev, 0xcc) & 0xfff;
    y0 = laguna_r16(dev, 0xce) & 0xfff;
    x1 = laguna_r16(dev, 0xd0) & 0xff8;
    y1 = laguna_r16(dev, 0xd2) & 0xfff;
    if ((x0 == x1) || (y0 == y1))
        return;
    iny = (y0 < y1) ? ((line >= y0) && (line < y1)) : ((line >= y0) || (line < y1));
    if (!iny)
        return;
    gbytes = ((dev->format >> 12) & 3) + 1;
    for (int x = 0; x < svga->hdisp; x++) {
        inx = (x0 < x1) ? ((x >= x0) && (x < x1)) : ((x >= x0) || (x < x1));
        if (inx)
            p[x] = laguna_vfmt_pixel(dev, memaddr, x, gbytes);
    }
}

static void laguna_overlays(laguna_t *dev, uint32_t memaddr, uint32_t *p, int line, int poll);

static void
laguna_vw_render(svga_t *svga, uint32_t memaddr)
{
    laguna_t *dev  = (laguna_t *) svga->priv;
    int       line = svga->displine;
    uint32_t *p;

    if (laguna_pix_line == line) {
        uint32_t *t = svga->monitor->target_buffer->line[line + svga->y_add];
        uint8_t   b = svga->vram[(memaddr + laguna_pix_x) & svga->vram_display_mask];

        pclog("Laguna: pix line %d x %d memaddr %x byte %02x out %06x pallook[b] %06x map8[b] %06x render %p map8 %p pallook %p dac_mask %02x bpp %d x_add %d\n",
              line, laguna_pix_x, memaddr, b, t[svga->x_add + laguna_pix_x] & 0xffffff, svga->pallook[b] & 0xffffff,
              svga->map8[b] & 0xffffff, (void *) svga->render, (void *) svga->map8, (void *) svga->pallook, svga->dac_mask, svga->bpp, svga->x_add);
        pclog("Laguna: pix render8 %d fullchange %d changed %d displine %d y_add %d tb %p\n", svga->render == svga_render_8bpp_highres,
              svga->fullchange, svga->changedvram[memaddr >> 12], svga->displine, svga->y_add, (void *) svga->monitor->target_buffer);
        laguna_pix_line = -1;
    }
    p = (((line + svga->y_add) >= 0) && svga->monitor->target_buffer && svga->monitor->target_buffer->line[line + svga->y_add]) ?
            &svga->monitor->target_buffer->line[line + svga->y_add][svga->x_add] : NULL;
    laguna_overlays(dev, memaddr, p, line, 1);
}

/* What follows the primary line, on both cores: the signature generator, the
   5462/5464's auto-BitBLT safe times (poll: the old core; the new one polls at
   each line's start) and window 2, the 5465's video window. p: the line's
   pixels, svga->hdisp of them (NULL: none). */
static void
laguna_overlays(laguna_t *dev, uint32_t memaddr, uint32_t *p, int line, int poll)
{
    svga_t *svga = &dev->svga;

    if (dev->sg_state == 2)
        laguna_sg_line(dev, memaddr, p);
    if (dev->chip != LAGUNA_5465) {
        if (poll)
            laguna_autoblt_poll(dev, line);
        if (p)
            laguna_win2_render(dev, memaddr, p, line);
        return;
    }
    if (!p)
        return;

    for (int w = 0; w < 1; w++) {
        uint32_t ctl = laguna_vw32(dev, w, 0xe4);
        int      x0, x1, y0, y1, sw, fmt, sy;
        uint32_t xs, ys, pitch, base, row, ylo, yhi;
        int      bpp = (svga->bpp + 7) >> 3;

        if (!(ctl & 0x02))
            continue;
        x0 = laguna_vw16(dev, w, 0x00) & 0xfff;
        x1 = laguna_vw16(dev, w, 0x04) & 0xfff;
        y0 = laguna_vw16(dev, w, 0x10) & 0xfff;
        y1 = laguna_vw16(dev, w, 0x12) & 0xfff;
        if ((line < y0) || (line > y1))
            continue;
        sw    = laguna_vw16(dev, w, 0x06) & 0xfff;
        xs    = laguna_vw32(dev, w, 0x08) & 0x3ffff;
        ys    = laguna_vw32(dev, w, 0x14) & 0x3ffff;
        pitch = laguna_vw16(dev, w, 0x40) & 0x7fff;
        base  = laguna_vw32(dev, w, 0x20);
        fmt   = (ctl >> 8) & 0x0f;
        if (!xs)
            xs = 0x10000;
        if (!ys)
            ys = 0x10000;
        sy  = (int) ((laguna_vw32(dev, w, 0x18) + (uint64_t) (line - y0) * ys) >> 16);
        row = base + sy * pitch;
        ylo = laguna_vw32(dev, w, 0x44);
        yhi = laguna_vw32(dev, w, 0x48);
        if (x1 >= svga->hdisp)
            x1 = svga->hdisp - 1;

        for (int x = x0; x <= x1; x++) {
            uint32_t fx = laguna_vw32(dev, w, 0x0c) + (uint32_t) (x - x0) * xs;
            int      sx = (int) (fx >> 16);

            if (sw && (sx >= sw))
                sx = sw - 1;
            if (ctl & 0x10) {
                /* destination colour key: the primary pixel's own bits */
                uint32_t a  = (memaddr + x * bpp) & svga->vram_display_mask;
                uint32_t pk = svga->vram[a];

                if (bpp >= 2)
                    pk |= svga->vram[(a + 1) & svga->vram_display_mask] << 8;
                if (bpp >= 3)
                    pk |= svga->vram[(a + 2) & svga->vram_display_mask] << 16;
                if ((pk < ylo) || (pk > yhi))
                    continue;
            }
            p[x] = laguna_vw_pixel(dev, w, fmt, row, pitch, sy, sx);
        }
    }
}

static void
laguna_reg_write(laguna_t *dev, int reg, uint32_t val, int size)
{
    if (reg & 0x8000) {
        laguna_vw_write(dev, reg & 0xfff, val, size);
        return;
    }
    if (reg & 0x4000) {
        int r = reg & 0xfff;

        if (laguna_log_level >= 2)
            laguna_log("Laguna: 3D write %03x <- %08x (%d) @%04x:%08x\n", r, val, size, CS, cpu_state.pc);
        laguna_3d_reg_write(dev, r, val, size);
        return;
    }

    reg &= 0xfff;

    if (reg >= 0x800) {
        if (size == 4)
            laguna_hostdata_write(dev, val);
        else if (size == 2)
            laguna_hostdata_write(dev, val & 0xffff);
        return;
    }

    if (reg >= 0x400) {
        if (laguna_log_level >= 2)
            laguna_log("Laguna: 2D write %03x <- %08x (%d) @%04x:%08x\n", reg, val, size, CS, cpu_state.pc);
        /* COMMAND (480h-4FCh): a command code and 16 bits of data pushed
           into the write FIFO -- the code is the 16-bit register's index
           from 400h (the 5465 driver's display lists program the engine
           this way). */
        if ((reg >= 0x480) && (reg < 0x500)) {
            if (size == 4) {
                uint32_t r16 = 0x400 + ((val >> 15) & 0x3fe);

                if (r16 < 0x800)
                    laguna_reg_write(dev, r16, val & 0xffff, 2);
            }
            return;
        }
        if (size == 1) {
            uint16_t v = laguna_r16(dev, reg);

            if (reg & 1)
                v = (v & 0x00ff) | (val << 8);
            else
                v = (v & 0xff00) | (val & 0xff);
            if (reg == 0x404 || reg == 0x405 || reg == 0x406 || reg == 0x407) {
                if (reg == 0x405)
                    dev->blt.offset_2d = val;
                else if (reg == 0x406)
                    dev->blt.timeout = val & 0x7f;
                else if (reg == 0x407) {
                    dev->blt.tile_ctrl      = val;
                    dev->cursor_cache_valid = 0;
                }
                dev->mmio[reg] = val;
                return;
            }
            laguna_2d_write16(dev, reg & ~1, v);
        } else if (size == 2)
            laguna_2d_write16(dev, reg & ~1, val);
        else {
            /* XEX starts on X: give it Y first. */
            if ((reg >= 0x600) && (reg < 0x700)) {
                laguna_2d_write16(dev, reg + 2, val >> 16);
                laguna_2d_write16(dev, reg, val & 0xffff);
            } else {
                laguna_2d_write16(dev, reg, val & 0xffff);
                laguna_2d_write16(dev, reg + 2, val >> 16);
            }
        }
        return;
    }

    if (((((reg & ~3) != 0xac) || (size != 1)) && ((reg & ~3) != 0x9c)) || (laguna_log_level >= 4))
        laguna_log("Laguna: MMIO write %03x <- %08x (%d) @%04x:%08x\n", reg, val, size, CS, cpu_state.pc);

    /* TLUT_LOAD (9Ch): index in 31:24, red 23:16, green 15:8, blue 7:0 --
       the 5465 driver's palette loads (CLVMD3D.DLL) write it that way,
       directly or as WRITE_DEV_REGS to module 0; the HRM's bit list puts
       the index in 23:16 once, its register table in 31:24. Written when
       the index byte arrives. */
    if ((reg & ~3) == 0x9c) {
        for (int i = 0; i < size; i++)
            dev->mmio[(reg + i) & 0x7fff] = val >> (i * 8);
        if ((reg + size) > 0x9f) {
            uint32_t t = dev->mmio[0x9c] | (dev->mmio[0x9d] << 8) | (dev->mmio[0x9e] << 16) | ((uint32_t) dev->mmio[0x9f] << 24);

            dev->tlut[t >> 24] = t & 0xffffff;
            dev->tlut_loads++;
            dev->tlut_gen++;
            if (laguna_log_level >= 3)
                laguna_log("Laguna: TLUT[%02x] = %06x\n", t >> 24, t & 0xffffff);
        }
        return;
    }

    /* Rambus data: one transaction per access. */
    if ((reg & ~3) == 0x240) {
        laguna_rambus_write(dev, val);
        return;
    }

    for (int i = 0; i < size; i++)
        laguna_low_write8(dev, reg + i, val >> (i * 8));
}

/* PF_STATUS_3D (4424h): the engines' busy bits (all idle: everything runs
   at once) and the CRT events the drivers poll -- the DirectDraw driver
   waits on bit 0 (in vertical sync) before a flip and on bit 3 (a display
   buffer switch still armed). */
static uint32_t
laguna_pf_status(laguna_t *dev)
{
    uint32_t ret = 0;

    if (laguna_in_vsync(dev))
        ret |= 0x03;
    if (dev->line_cmp_flag)
        ret |= 0x04;
    if (dev->mbuf_pending)
        ret |= 0x08;
    if (dev->z_compare_flag)
        ret |= 0x10;
    if (dev->regs3d[0x424 + 1] & 0x04)
        ret |= 0x400; /* Display_List_Switch: read/write */
    /* Fetch_Mode while a display list runs or waits; bit 12 otherwise: the
       5465 driver (CLGDD32.DLL) starts a list with a BRANCH only while it
       reads 1 and chains onto the running list's end otherwise. */
    if (dev->pf_mode != PF_MODE_IDLE)
        ret |= 0x800;
    else
        ret |= 0x1000;
    if (dev->pf_status_irq) {
        ret |= 0x4000;
        dev->pf_status_irq = 0;
        if (dev->pf_irq) {
            dev->pf_irq = 0;
            laguna_update_irq(dev);
        }
    }
    return ret;
}

static uint32_t
laguna_reg_read_i(laguna_t *dev, int reg, int size)
{
    uint32_t ret = 0;

    if (reg & 0x8000)
        return laguna_vw_read(dev, reg & 0xfff, size);

    if (reg & 0x4000) {
        int r = reg & 0xfff;

        if ((r & ~3) == 0x13c) { /* STATUS0_3D: idle; the Z collision event */
            ret = dev->zc_status;
            if ((r & 3) == 0)
                dev->zc_status = 0;
            return ret >> ((r & 3) << 3);
        }
        if ((r & ~3) == 0x424) /* PF_STATUS_3D */
            return laguna_pf_status(dev) >> ((r & 3) << 3);
        for (int i = 0; i < size; i++)
            ret |= dev->regs3d[(r + i) & 0xfff] << (i * 8);
        return ret;
    }

    reg &= 0xfff;

    if (reg >= 0x800) {
        if (size == 4)
            return laguna_hostdata_read(dev);
        return laguna_hostdata_read(dev) & ((size == 2) ? 0xffff : 0xff);
    }

    if (reg >= 0x400) {
        if (size == 4)
            return laguna_2d_read16(dev, reg & ~1) | ((uint32_t) laguna_2d_read16(dev, (reg & ~1) + 2) << 16);
        if (size == 2)
            return laguna_2d_read16(dev, reg & ~1);
        return (laguna_2d_read16(dev, reg & ~1) >> ((reg & 1) << 3)) & 0xff;
    }

    if ((reg & ~3) == 0x240) {
        ret = laguna_rambus_read(dev);
        return ret >> ((reg & 3) << 3);
    }

    for (int i = 0; i < size; i++)
        ret |= laguna_low_read8(dev, reg + i) << (i * 8);
    return ret;
}

static uint32_t
laguna_reg_read(laguna_t *dev, int reg, int size)
{
    uint32_t ret = laguna_reg_read_i(dev, reg, size);

    if ((laguna_log_level >= 4) && ((reg & 0x4fff) < 0x800 || (reg & 0x4000)))
        laguna_log("Laguna: read %04x = %08x (%d) @%04x:%08x\n", reg, ret, size, CS, cpu_state.pc);
    return ret;
}

static void
laguna_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & dev->mmio_mask;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0xc000) | (off & 0xfff);

    laguna_swap_ap(ap, &reg, 1);
    laguna_reg_write(dev, reg, val, 1);
}

static void
laguna_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & dev->mmio_mask;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0xc000) | (off & 0xfff);

    laguna_swap_ap(ap, &reg, 2);
    laguna_reg_write(dev, reg, laguna_swap16(ap, val), 2);
}

static void
laguna_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & dev->mmio_mask;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0xc000) | (off & 0xfff);

    laguna_reg_write(dev, reg, laguna_swap32(ap, val), 4);
}

static uint8_t
laguna_mmio_readb(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & dev->mmio_mask;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0xc000) | (off & 0xfff);

    laguna_swap_ap(ap, &reg, 1);
    return laguna_reg_read(dev, reg, 1);
}

static uint16_t
laguna_mmio_readw(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & dev->mmio_mask;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0xc000) | (off & 0xfff);

    laguna_swap_ap(ap, &reg, 2);
    return laguna_swap16(ap, laguna_reg_read(dev, reg, 2));
}

static uint32_t
laguna_mmio_readl(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & dev->mmio_mask;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0xc000) | (off & 0xfff);

    return laguna_swap32(ap, laguna_reg_read(dev, reg, 4));
}

/* ------------------------------------------------------------------------ */
/* Device                                                                   */
/* ------------------------------------------------------------------------ */

static void
laguna_reset_regs(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    memset(dev->mmio, 0, sizeof(dev->mmio));
    memset(dev->regs3d, 0, sizeof(dev->regs3d));
    memset(&dev->sram, 0, sizeof(dev->sram));

    dev->blt.host_active = 0;
    dev->blt.rdq_count   = 0;
    dev->blt.rdq_pos     = 0;
    dev->blt.control     = 0;
    dev->blt.tile_ctrl   = 0x08;
    dev->blt.bitmask     = 0xffffffff;
    dev->blt.offset_2d   = 0;

    dev->pci_regs[0x04] = 0;
    dev->pci_regs[0x3c] = 0xff;
    dev->vs_control     = 0x81000000 | 0x00800000 | 0x000c0000 | 0x3400 | 0x58;
    dev->format         = 0;
    dev->dttc           = 0x0100;
    dev->misc_ctrl      = 0;
    dev->pal_state      = 0;
    dev->mbuf_ctrl      = 0;
    dev->bclk           = 0x12;
    dev->rif_ctrl       = 0x1ac1;
    dev->rac_ctrl       = 0x8000 | 0x0800 | 0x0080;
    dev->cursor_cache_valid = 0;
    dev->mbuf_pending       = 0;
    dev->mbuf_vs_read       = 0;
    dev->mbuf_bsd_wait      = 0;
    dev->line_cmp_flag      = 0;
    dev->pf_irq             = 0;
    dev->pf_status_irq      = 0;
    dev->pf_mode            = PF_MODE_IDLE;
    dev->pf_int_en          = 0;
    dev->hp_need            = 0;
    svga->vert_int          = 0;
    dev->core_irq           = 0;
    dev->core_frame         = -1;

    /* VCLK reset values (HRM 4.24) */
    svga->seqregs[0x0b] = 0x3b;
    svga->seqregs[0x1b] = 0x66;
    svga->seqregs[0x0c] = 0x2f;
    svga->seqregs[0x1c] = 0x5b;
    svga->seqregs[0x0d] = 0x30;
    svga->seqregs[0x1d] = 0x45;
    svga->seqregs[0x0e] = 0x33;
    svga->seqregs[0x1e] = 0x7e;
    svga->seqregs[0x07] = 0;
    svga->packed_chain4 = 0;

    laguna_rdram_reset(dev);
    laguna_update_cursor(dev);
    laguna_recalc_banking(dev);
}

/* debug_cmd "dev": "log N" sets BEIGE_LAGUNA_LOG's level while running,
   "state" logs the display list engine, interrupts and video windows. */
static laguna_t *laguna_debug_dev;

static void
laguna_debug_hook(const char *args)
{
    laguna_t *dev = laguna_debug_dev;

    if (!dev)
        return;
    laguna_3d_sync(dev);
    if (!strncmp(args, "pix3d", 5)) {
        if (sscanf(args + 5, "%d %d", &laguna_pix3d_x, &laguna_pix3d_y) != 2)
            laguna_pix3d_x = laguna_pix3d_y = -1;
    } else if (!strncmp(args, "pix", 3)) {
        if (sscanf(args + 3, "%d %d", &laguna_pix_x, &laguna_pix_line) != 2)
            laguna_pix_line = -1;
        dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
    } else if (!strncmp(args, "log", 3)) {
        laguna_log_level = atoi(args + 3);
        laguna_log_count = 0;
        pclog("Laguna: log level %d\n", laguna_log_level);
    } else {
        pclog("Laguna: PF mode %d pc %06x base %08x ctl %08x dest %08x status %08x int_en %02x irq %d/%d vert_int %d CR11 %02x\n",
              dev->pf_mode, dev->pf_pc, laguna_r3d32(dev, 0x400), laguna_r3d32(dev, 0x404), laguna_r3d32(dev, 0x408),
              laguna_r3d32(dev, 0x424), dev->pf_int_en, dev->pf_irq, dev->irq_state, dev->svga.vert_int, dev->svga.crtc[0x11]);
        pclog("Laguna: TLUT loads %u; textured primitives by texel mode:", dev->tlut_loads);
        for (int i = 0; i < 16; i++)
            if (dev->tex_prims[i])
                pclog(" %d:%u", i, dev->tex_prims[i]);
        pclog("; with TLUT %u\n", dev->tex_prims_tlut);
        pclog("Laguna: format %04x ext_ovl %02x key %02x/%02x vs_control %08x\n", dev->format, dev->mmio[0xb4],
              dev->mmio[0xb8], dev->mmio[0xbc], dev->vs_control);
        if (dev->chip != LAGUNA_5465)
            pclog("Laguna: windows START/STOP 1 %02x/%02x 2 %02x/%02x 3 %02x/%02x win2 %d,%d-%d,%d RESIZE %08x %08x %08x armed %x auto-BitBLTs %u\n",
                  dev->mmio[0xde], dev->mmio[0xdf], dev->mmio[0xd4], dev->mmio[0xd5], dev->mmio[0xca], dev->mmio[0xcb],
                  laguna_r16(dev, 0xcc), laguna_r16(dev, 0xce), laguna_r16(dev, 0xd0), laguna_r16(dev, 0xd2),
                  laguna_r16(dev, 0x408) | (laguna_r16(dev, 0x40a) << 16), laguna_r16(dev, 0x40c) | (laguna_r16(dev, 0x40e) << 16),
                  laguna_r16(dev, 0x410) | (laguna_r16(dev, 0x412) << 16), dev->ab_armed, dev->ab_count);
        pclog("Laguna: CR08 %02x AR13 %02x memaddr_latch %x scrollcache %d x_add %d hdisp %d htotal %d hblank %d-%d ovsc %d\n",
              dev->svga.crtc[8], dev->svga.attrregs[0x13], dev->svga.memaddr_latch, dev->svga.scrollcache,
              dev->svga.x_add, dev->svga.hdisp, dev->svga.htotal, dev->svga.hblankstart, dev->svga.hblank_end_val,
              dev->svga.monitor->mon_overscan_x);
        pclog("Laguna: lfb %08x mmio %08x ramdac %d bpp %d rowoffset %d ma_latch %x tile_ctrl %02x control %04x pitch %u\n",
              dev->lfb_base, dev->mmio_base, dev->svga.ramdac_type, dev->svga.bpp, dev->svga.rowoffset,
              dev->svga.memaddr_latch, dev->blt.tile_ctrl, dev->blt.control, laguna_pitch(dev));
        pclog("Laguna: render %s map8 %s dac_mask %02x AR10 %02x AR14 %02x GR5 %02x SR7 %02x\n",
              (dev->svga.render == svga_render_8bpp_highres) ? "8bpp_highres" :
              (dev->svga.render == svga_render_8bpp_lowres) ? "8bpp_lowres" :
              (dev->svga.render == svga_render_16bpp_highres) ? "16bpp_highres" :
              (dev->svga.render == svga_render_4bpp_highres) ? "4bpp_highres" :
              (dev->svga.render == svga_render_text_80) ? "text_80" : "other",
              (dev->svga.map8 == dev->svga.pallook) ? "pallook" : "other", dev->svga.dac_mask,
              dev->svga.attrregs[0x10], dev->svga.attrregs[0x14], dev->svga.gdcreg[5], dev->svga.seqregs[7]);
        for (int i = 0; i < 16; i++)
            pclog("Laguna: pal %02x = %02x %02x %02x -> %06x\n", i, dev->svga.vgapal[i].r, dev->svga.vgapal[i].g,
                  dev->svga.vgapal[i].b, dev->svga.pallook[i] & 0xffffff);
        for (int w = 0; w < 1; w++)
            pclog("Laguna: video window %d: ctl %08x x %d-%d y %d-%d src w %d step %08x/%08x addr %06x pitch %d key %08x-%08x\n", w,
                  laguna_vw32(dev, w, 0xe4), laguna_vw16(dev, w, 0), laguna_vw16(dev, w, 4), laguna_vw16(dev, w, 0x10),
                  laguna_vw16(dev, w, 0x12), laguna_vw16(dev, w, 6), laguna_vw32(dev, w, 8), laguna_vw32(dev, w, 0x14),
                  laguna_vw32(dev, w, 0x20), laguna_vw16(dev, w, 0x40), laguna_vw32(dev, w, 0x44), laguna_vw32(dev, w, 0x48));
        for (int i = 0x80; i < 0x200; i += 16) {
            pclog("Laguna: %03x:", i);
            for (int j = 0; j < 16; j++)
                pclog(" %02x", dev->mmio[i + j]);
            pclog("\n");
        }
    }
}

static void *
laguna_init(const device_t *info)
{
    laguna_t   *dev = (laguna_t *) calloc(1, sizeof(laguna_t));
    const char *rom;

    laguna_log_level = getenv("BEIGE_LAGUNA_LOG") ? atoi(getenv("BEIGE_LAGUNA_LOG")) : 0;

    dev->tex_cache = (uint8_t *) calloc(1, LAGUNA_TEX_CACHE);
    dev->chip = info->local & 0xff;
    dev->agp  = !!(info->flags & DEVICE_AGP);
    /* The 5465's registers reach past 32 KB: its DirectDraw driver
       (CLGDD32.DLL) keeps the video windows at 8000h and its NT4 miniport
       maps 40 KB (inferred: a 64 KB register BAR). */
    dev->mmio_mask = (dev->chip == LAGUNA_5465) ? 0xffff : 0x7fff;

    rom = device_get_bios_file(info, device_get_config_bios("bios"), 0);

    dev->device_id = (dev->chip == LAGUNA_5465) ? 0x00d6 : ((dev->chip == LAGUNA_5464) ? 0x00d4 : 0x00d0);
    /* Cirrus's Windows 9x drivers (the 1996 546X.drv 1.30 and Windows 98's
       cirruslg.drv) read the PCI revision and refuse a 5462 whose revision
       is 0 (its Enable fails before touching the chip, and Windows falls
       back to VGA). Real boards these drivers support must report more;
       the exact value is not known (inferred: 1). */
    dev->revision  = (dev->chip == LAGUNA_5462) ? 0x01 : 0x00;

    /* The RDRAM is addressed in tiles: a tile row of TILES_PER_LINE tiles
       holds 16 (or 8) lines, and the bank interleave puts 2 or 4 tile rows
       on the same tile numbers, so the last group of rows that fits is
       partial -- only its first few tiles across exist -- but those tiles
       go down all its lines. At 800x600x16 on 4 MB (13 tiles, interleave
       4) lines 2496-2559 exist for X below 640 bytes, which a linear
       layout of 4 MB would have wrapped to the top of the screen at line
       2521: the 1.71 driver's offscreen cache showed at the top of the
       desktop and 3DMark 99's roof texture (line 2544) read the screen.
       The emulation keeps the linear (logical) layout, twice the RDRAM in
       size: laguna_va() keeps the partial group's tiles past the RDRAM's
       end and wraps every other address there by the RDRAM's size (a whole
       tile row past the end aliases the top one on a real card too; the
       aliases of the partial group's missing tiles are not modelled). */
    dev->phys_size = device_get_config_int("memory") << 20;
    dev->vram_size = dev->phys_size << 1;
    dev->vram_mask = dev->vram_size - 1;
    dev->n_rdram   = dev->phys_size >> 21;
    if (dev->n_rdram < 1)
        dev->n_rdram = 1;

    rom_init(&dev->bios_rom, rom, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);
    dev->subsys_vendor = dev->bios_rom.rom[0x7ff8] | (dev->bios_rom.rom[0x7ff9] << 8);
    dev->subsys_id     = dev->bios_rom.rom[0x7ffa] | (dev->bios_rom.rom[0x7ffb] << 8);

    svga_init(info, &dev->svga, dev, dev->vram_size,
              laguna_recalctimings, laguna_in, laguna_out,
              laguna_hwcursor_draw, NULL);
    dev->svga.hwcursor.cur_xsize = 64;
    dev->svga.hwcursor.cur_ysize = 64;
    dev->svga.decode_mask        = dev->vram_mask;
    dev->svga.vram_mask          = dev->vram_mask;
    dev->svga.vram_max           = dev->vram_size;
    dev->svga.force_old_addr     = 1;
    dev->svga.vert_int_update    = laguna_vert_int_update;
    dev->svga.vblank_start       = laguna_vblank_start;
    dev->svga.dac_render_post    = laguna_vw_render;
    dev->svga.vsync_callback     = laguna_vsync;
    /* The new VGA core, unless the old one is asked for (Preferences >
       Cores, BEIGE_VGA_LEGACY_CORE). */
    dev->core = !vgacore_legacy_forced();
    if (dev->core) {
        vgacore_t *c;

        dev->svga.dac_render_post = NULL;
        dev->svga.vert_int_update = NULL;
        vgacore_init(&dev->svga, 0);
        c              = (vgacore_t *) dev->svga.vgacore;
        c->card        = dev;
        c->clock_hz    = laguna_core_clock;
        c->timing_hook = laguna_core_timing;
        c->pointer     = laguna_core_pointer;
        c->irq_hook    = laguna_core_irq;
        dev->core_frame = -1;
        svga_recalctimings(&dev->svga);
    }
    mem_mapping_set_handler(&dev->svga.mapping, laguna_vga_read, laguna_vga_readw, laguna_vga_readl,
                            laguna_vga_write, laguna_vga_writew, laguna_vga_writel);

    video_inform_card(&dev->svga.timing, dev->agp ? &timing_laguna_agp : &timing_laguna_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    mem_mapping_add(&dev->lfb_mapping, 0, 0,
                    laguna_lfb_readb, laguna_lfb_readw, laguna_lfb_readl,
                    laguna_lfb_writeb, laguna_lfb_writew, laguna_lfb_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio_mapping, 0, 0,
                    laguna_mmio_readb, laguna_mmio_readw, laguna_mmio_readl,
                    laguna_mmio_writeb, laguna_mmio_writew, laguna_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->lfb_mapping);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_disable(&dev->svga.mapping);

    laguna_reset_regs(dev);

    pci_add_card(dev->agp ? PCI_ADD_AGP : PCI_ADD_NORMAL, laguna_pci_read, laguna_pci_write, dev, &dev->pci_slot);

    dev->i2c = i2c_gpio_init("ddc_cl_gd546x");
    dev->ddc = ddc_init(i2c_gpio_get_bus(dev->i2c));

    for (int i = 0; i < 16; i++)
        dev->extpallook[i] = 0xff000000;

    /* The V-Port takes Beige's video input (none by default): the 5464's
       (HRM ch. 6) only. The 5462's V-Port Control register is 10Ch (HRM 6.9)
       and the 5465's V-Port is PV-Port/VV-Port/VSM blocks at 8800h-9C00h
       (5465 TRM ch. 12 and 16): neither is modelled. The decoder a capture
       driver programs sits on the I2C/DDC pins. */
    if (dev->chip == LAGUNA_5464)
        dev->vin = vinput_init();
    if (dev->vin) {
        timer_add(&dev->vin_timer, laguna_vport_field, dev, 0);
        timer_on_auto(&dev->vin_timer, vinput_field_period(dev->vin));
    }
    if (dev->chip == LAGUNA_5464)
        dev->decoder = saa711x_init_config(i2c_gpio_get_bus(dev->i2c));
    saa711x_set_source(dev->decoder, dev->vin);

    laguna_debug_dev = dev;
    debug_cmd_set_device_hook(laguna_debug_hook);

    /* the GPU lane (the 3D chips) */
    if (dev->chip != LAGUNA_5462)
        laguna_b3_init(dev, device_get_config_int("gpu_raster"));

    return dev;
}

static void
laguna_close(void *priv)
{
    laguna_t *dev = (laguna_t *) priv;

    if (laguna_debug_dev == dev) {
        laguna_debug_dev = NULL;
        debug_cmd_set_device_hook(NULL);
    }
    laguna_b3_close(dev);
    if (dev->vin) {
        timer_disable(&dev->vin_timer);
        vinput_close(dev->vin);
    }
    saa711x_close(dev->decoder);
    if (dev->core)
        vgacore_close(&dev->svga);
    svga_close(&dev->svga);
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);
    free(dev->blt.rdq);
    free(dev->tex_cache);
    free(dev);
}

static void
laguna_reset(void *priv)
{
    laguna_t *dev = (laguna_t *) priv;

    laguna_3d_sync(dev);
    io_removehandler(0x03c0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
    if (dev->core) {
        io_removehandler(0x03a0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
        vgacore_reset(&dev->svga);
    }
    laguna_reset_regs(dev);
    laguna_recalc_mapping(dev);
    saa711x_reset(dev->decoder); /* Beige */
}

static void
laguna_speed_changed(void *priv)
{
    laguna_t *dev = (laguna_t *) priv;

    svga_recalctimings(&dev->svga);
}

static void
laguna_force_redraw(void *priv)
{
    laguna_t *dev = (laguna_t *) priv;

    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
}

#define LAGUNA_MEMORY_CONFIG(def)                         \
    {                                                     \
        .name           = "memory",                       \
        .description    = "Memory size",                  \
        .type           = CONFIG_SELECTION,               \
        .default_string = NULL,                           \
        .default_int    = def,                            \
        .file_filter    = NULL,                           \
        .spinner        = { 0 },                          \
        .selection      = {                               \
            { .description = "2 MB", .value = 2 },        \
            { .description = "4 MB", .value = 4 },        \
            { .description = "6 MB", .value = 6 },        \
            { .description = "8 MB", .value = 8 },        \
            { .description = ""                 }         \
        },                                                \
        .bios           = { { 0 } }                       \
    }

static const device_config_t gd5462_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "cl_147a",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            { .name = "Cirrus Logic 1.47a (Teknor TEK935)", .internal_name = "cl_147a", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5462_147A, "" } },
            { .files_no = 0 }
        }
    },
    LAGUNA_MEMORY_CONFIG(4),
    /* Beige: no video input: the 5462's V-Port is its own register (HRM 6.9,
       10Ch), not the 5464's (110h-118h, "CL-GD5464 Only"), and is not modelled */
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t gd5464_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "cl_163a",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            { .name = "Cirrus Logic 1.63a", .internal_name = "cl_163a", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5464_163A, "" } },
            { .name = "Cirrus Logic 1.45a (5934-1)", .internal_name = "cl_145a", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5464_145A, "" } },
            { .name = "DSystems Wizard 3D 1.44a", .internal_name = "wizard3d_144a", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5464_WIZARD3D, "" } },
            { .files_no = 0 }
        }
    },
    LAGUNA_MEMORY_CONFIG(4),
    VINPUT_CONFIG, /* the V-Port's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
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
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t gd5465_agp_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "cl_170d",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            { .name = "Cirrus Logic 1.70d", .internal_name = "cl_170d", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_170D, "" } },
            { .name = "Chaintech GA-5465AS 1.62c", .internal_name = "chaintech_162c", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_CHAINTECH, "" } },
            { .name = "PINE PT-5965 1.71e", .internal_name = "pine_171e", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_PINE, "" } },
            { .files_no = 0 }
        }
    },
    LAGUNA_MEMORY_CONFIG(4),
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
    /* Beige: no video input: the 5465's V-Port is PV/VV-Port and VSM blocks
       (TRM ch. 12/16), not the 5464's 100h-118h, and is not modelled */
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t gd5465_pci_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "imageaccel3",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            { .name = "Cornerstone ImageAccel 3 2.00 b1", .internal_name = "imageaccel3", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_IMAGEACCEL3, "" } },
            { .name = "Cirrus Logic 1.70d", .internal_name = "cl_170d", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_170D, "" } },
            { .files_no = 0 }
        }
    },
    LAGUNA_MEMORY_CONFIG(4),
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
    /* Beige: no video input (see the AGP card) */
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t gd5462_pci_device = {
    .name          = "Cirrus Logic GD5462 (Laguna) PCI",
    .internal_name = "cl_gd5462_pci",
    .flags         = DEVICE_PCI,
    .local         = LAGUNA_5462,
    .init          = laguna_init,
    .close         = laguna_close,
    .reset         = laguna_reset,
    .available     = NULL,
    .speed_changed = laguna_speed_changed,
    .force_redraw  = laguna_force_redraw,
    .config        = gd5462_config
};

const device_t gd5464_pci_device = {
    .name          = "Cirrus Logic GD5464 (Laguna3D) PCI",
    .internal_name = "cl_gd5464_pci",
    .flags         = DEVICE_PCI,
    .local         = LAGUNA_5464,
    .init          = laguna_init,
    .close         = laguna_close,
    .reset         = laguna_reset,
    .available     = NULL,
    .speed_changed = laguna_speed_changed,
    .force_redraw  = laguna_force_redraw,
    .config        = gd5464_config
};

const device_t gd5465_agp_device = {
    .name          = "Cirrus Logic GD5465 (Laguna3D) AGP",
    .internal_name = "cl_gd5465_agp",
    .flags         = DEVICE_AGP,
    .local         = LAGUNA_5465,
    .init          = laguna_init,
    .close         = laguna_close,
    .reset         = laguna_reset,
    .available     = NULL,
    .speed_changed = laguna_speed_changed,
    .force_redraw  = laguna_force_redraw,
    .config        = gd5465_agp_config
};

const device_t gd5465_pci_device = {
    .name          = "Cirrus Logic GD5465 (Laguna3D) PCI",
    .internal_name = "cl_gd5465_pci",
    .flags         = DEVICE_PCI,
    .local         = LAGUNA_5465 | LAGUNA_FLAG_PCI,
    .init          = laguna_init,
    .close         = laguna_close,
    .reset         = laguna_reset,
    .available     = NULL,
    .speed_changed = laguna_speed_changed,
    .force_redraw  = laguna_force_redraw,
    .config        = gd5465_pci_config
};
