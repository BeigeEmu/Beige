/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          S3 Savage3D (86C390/86C391) emulation: the STB Nitro 3200;
 *          S3 Savage4 (86C394-397): Manli S3 Savage4 and DH-Savage4, Creative 3D Blaster Savage4;
 *          S3 Savage2000 (86C410): Diamond Viper II Z200, S3 86C410X.
 *
 *          The VGA core and the S3 extended CRTC/sequencer registers follow
 *          the ViRGE line; the 2D engine is the Burst Command Interface (BCI):
 *          command packets written to a FIFO window in the MMIO space.
 *
 *          PCI BAR 0 is a 128 MB window:
 *            0x0000000 - 0x0FFFFFF  linear frame buffer (8 MB of SGRAM)
 *            0x1000000 - 0x107FFFF  MMIO: 0x8000 + port = VGA registers,
 *                                   0x8168/0x816C global bitmap descriptor,
 *                                   0x8180-0x83FF streams processor,
 *                                   0x10000-0x2FFFF BCI FIFO,
 *                                   0x48C00 status, 0x48C40 tiled surfaces
 *            0x2000000 - 0x7FFFFFF  six 16 MB tiled apertures (8 KB stride)
 *
 *          Tiled memory (16 and 32 bpp desktops of the S3 drivers): 2 KB tiles
 *          of 16 lines of 128 bytes, laid out row-major; the tile row length
 *          comes from the tiled surface register, the primary stream stride
 *          register or the bitmap descriptor.
 *
 *          3D: the GX3 engine (DrawPrimitive/DrawIndexedPrimitive, tiled and
 *          S3TC textures, blending, fog, Z), the savage_3d_* functions.
 *
 *          Savage3D video: the Local Peripheral Bus (Video 8 and
 *          VIP capture from vid_vinput.c, savage_lpb_*), mastered image
 *          transfers; the video scaling engine for packed 4:2:2 (what S3's
 *          Win9x driver shrinks an overlay with); motion compensation is
 *          registers that read idle, the TV encoder registers with no TV.
 *
 *          The Savage4 keeps the BCI, the streams processor and
 *          the tiling, with Rev. B's address map 0 (CRB0_7 = 1): BAR 0 is the
 *          512 KB MMIO window above, BAR 1 a 128 MB window with the frame
 *          buffer (32 MB), five tiled apertures at +32 MB and the BCI at
 *          +112 MB. Its 3D engine has its own register set (MM48500-485F0,
 *          BCI 00h-39h): two textures, a texture blending stage each, W or Z
 *          buffering and stencil (the savage4_* functions).
 *
 *          The Savage2000 (86C410) keeps the Savage4's VGA side, streams
 *          processor and BIOS flash, with 64 MB of memory (the bank is CR6A
 *          and CR42 bits 1:0), the DDC port back on CRAA, and five BARs:
 *          BAR 0 the 512 KB MMIO window, BAR 1 the frame buffer, BARs 2-4
 *          64 MB windows (BAR 2 the tiled apertures). So far the card, its
 *          BIOS and the VGA and VESA modes: the BCI takes no commands, and
 *          BARs 2-4 are only registers.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <simde/x86/sse2.h> /* before <beige/plat.h>, whose "fallthrough" macro its attribute checks trip over */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdbool.h>
#include <math.h>
#include <stdatomic.h>
#ifndef _WIN32
#    include <unistd.h>
#endif
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/agpgart.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/nvr.h>
#include <beige/device.h>
#include <beige/plat.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv_i2c.h>
#include <beige/debug_cmd.h>
#include "vid_s3_savage_gpu.h"

#define lookup_lut(val) svga_lookup_lut_ram(svga, val)

#define ROM_STB_NITRO_3200   "roms/video/s3savage/n32_110.rom"
#define ROM_MANLI_SAVAGE4    "roms/video/s3savage/savage4_manli_v2.1d11.bin"
#define ROM_MANLI_DH_SAVAGE4 "roms/video/s3savage/savage4_manli_dh_v2.1d32.bin"
/* Beige: Creative 3D Blaster Savage4 (CT6850), from Creative's DOS flashers SW1024JA/SW1013IA/SV1013IA. */
#define ROM_CREATIVE_SAVAGE4_1024      "roms/video/s3savage/creative_3dblaster_savage4_1.02.4.bin"
#define ROM_CREATIVE_SAVAGE4_1013      "roms/video/s3savage/creative_3dblaster_savage4_1.01.3.bin"
#define ROM_CREATIVE_SAVAGE4_1013_NOSB "roms/video/s3savage/creative_3dblaster_savage4_1.01.3_nosb.bin"
#define ROM_STEALTHIII_S540            "roms/video/s3savage/stealthiii.rom" /* upstream's name */
/* Savage2000: Diamond's Viper II Z200 (one image a board revision, its subsystem ID) and S3's own. */
#define ROM_VIPERII_31C09_5954 "roms/video/s3savage/viperii_z200_3.1c.09_5954.rom"
#define ROM_VIPERII_31C09_5934 "roms/video/s3savage/viperii_z200_3.1c.09_5934.rom"
#define ROM_VIPERII_31C09_5932 "roms/video/s3savage/viperii_z200_3.1c.09_5932.rom"
#define ROM_VIPERII_106C_5954  "roms/video/s3savage/viperii_z200_1.06c_5954.rom"
#define ROM_VIPERII_101C_5932  "roms/video/s3savage/viperii_z200_1.01c_5932.rom"
#define ROM_SAVAGE2000_31C04   "roms/video/s3savage/savage2000_3.1c.04.bin"

/* The Savage4 boards, the "bios" choice of the one Savage4 card (its local):
   each board is its BIOS, and the Creative card's flash also carries
   Creative's reserved data area. */
enum {
    SAVAGE4_MANLI = 1,
    SAVAGE4_MANLI_DH,
    SAVAGE4_CREATIVE,
    SAVAGE4_STEALTHIII_S540
};

#define SAVAGE_VRAM_SIZE   (8 << 20)

enum {
    SAVAGE_3D = 0,
    SAVAGE_4,
    SAVAGE_2000 /* its VGA side is the Savage4's: "chip >= SAVAGE_4" */
};

/* Savage4, address map 0: BAR 1's windows. */
#define S4_BAR0_SIZE       0x00080000
#define S4_BAR1_SIZE       0x08000000
#define S4_LFB_SIZE        0x02000000
#define S4_APERTURE        0x02000000
#define S4_APERTURE_SIZE   0x05000000
#define S4_BCI             0x07000000
#define S4_BCI_SIZE        0x00020000

/* Savage2000: BARs 1-4 are 64 MB each (S3's NT miniport maps them so). BAR 2 is the first two
   tiled surfaces, 32 MB each. */
#define S2K_LFB_SIZE       0x04000000
#define S2K_APERTURE_SIZE  0x04000000
#define S2K_POOLS          4096 /* copies of texture levels */

#define BAR0_SIZE          0x08000000
#define BAR0_MMIO          0x01000000
#define BAR0_MMIO_SIZE     0x00080000
#define BAR0_APERTURE      0x02000000
#define BAR0_APERTURE_SIZE 0x06000000

/* Status word 0: bits 17-22 are the engine idle flags, bits 0-16 the FIFO count. */
#define STATUS0_IDLE 0x007e0000
/* Savage4 Rev. B status word 0: the count is 20:0, BCI/3D/2D/MC idle 25-28,
   master engine idle 30. The alternate status word (MM48C60), documented as
   the old layout, has the count in 20:0 too: the Win9x driver waits for bits
   21-24 and 26 of it, XFree86 for 21 and 23 with 16:0 clear. Bit 27 must
   stay clear there: S3's Windows 2000 driver reads it as busy (DirectDraw
   GetFlipStatus/GetBltStatus return DDERR_WASSTILLDRAWING), and it waits at
   startup for (MM48C60 & 05FFFFFFh) == 05E00000h (86Box PRs 9222, 9284).
   MM48C00 reads exactly 5E000000h idle, as S3's Win9x VxD (S3VDD8.VXD)
   waits for on PBT_APMQUERYSUSPEND. */
#define S4_STATUS0_IDLE     0x5e000000
#define S4_ALT_STATUS0_IDLE 0x05e00000

#define SERIAL_PORT_SCW (1 << 0)
#define SERIAL_PORT_SDW (1 << 1)
#define SERIAL_PORT_SCR (1 << 2)
#define SERIAL_PORT_SDR (1 << 3)

/* BCI 2D command bits. */
#define BCI_CS           0x00008000 /* colors follow */
#define BCI_SRC_TRANSP   0x00000200
#define BCI_PAT_TRANSP   0x00000010
#define BCI_X_POSITIVE   0x01000000
#define BCI_Y_POSITIVE   0x02000000
#define BCI_TEXT_WIDE_HDR 0x04000000 /* text: four-dword glyph header */

enum {
    BD_NONE = -1,
    BD_GBD  = 0,
    BD_PBD  = 1,
    BD_SBD  = 2
};

enum {
    BCI_IDLE = 0,    /* expecting a command */
    BCI_PARAMS,      /* collecting the packet's parameters */
    BCI_HOSTDATA,    /* host source data of a rectangle */
    BCI_CPAT,        /* the 8x8 colour pattern after a rectangle (pattern type 2) */
    BCI_TEXT_XY,     /* text: next glyph's destination (or a new command) */
    BCI_TEXT_HEADER, /* text: glyph width/height */
    BCI_TEXT_DATA,   /* text: glyph bits */
    BCI_SETREG,      /* register writes */
    BCI_3DIDX,       /* indices of an indexed 3D primitive */
    BCI_3DVERTS,     /* vertices of a 3D primitive */
    BCI_SKIP,        /* unknown command: swallow dwords until the next command */
    BCI_SKIPN        /* skip_count dwords of a command that is not done yet */
};

/* Parameter slots in the order the drivers send them. */
enum {
    P_SRC_BD_LO,
    P_SRC_BD_HI,
    P_DST_BD_LO,
    P_DST_BD_HI,
    P_PAT_BD_LO,
    P_PAT_BD_HI,
    P_CLIP_LR,
    P_CLIP_TL,
    P_CLIP_BR,
    P_COLOR0,
    P_COLOR1,
    P_SRC_XY,
    P_DST_XY,
    P_WH,
    P_PAT_XY,
    P_LINE_K,
    P_LINE_E,
    P_PAT0,
    P_PAT1,
    P_MAX
};

typedef struct savage_bd_t {
    uint32_t offset;
    uint32_t hi; /* stride (pixels) 15:0, bpp 23:16, tile format 25:24 */
} savage_bd_t;

/* A texture as the 3D engine samples it (the Savage3D's one, the Savage4's two). */
typedef struct savage_tex_t {
    int      fmt;           /* TexDescr format (the Savage4's numbering, 0-7 as the Savage3D's) */
    int      wlog, hlog;    /* log2 of the size */
    uint32_t addr;          /* bit 0: system memory */
    uint32_t pal, xpr;      /* palette address, transparent colour */
    int      palsys;        /* the palette is in system memory */
    const uint16_t *pal_lut; /* Savage4: the latched on-chip palette (NULL: read TexPalAddr) */
    int      umode, vmode;  /* 0 wrap, 1 clamp, 2 mirror */
    int      filter;        /* 0 point, 1 bilinear, 3 trilinear */
    int      mip, bias;     /* mipmapping on, LOD bias in 1/16 */
    int      key, transp;   /* colour-key compare, texture transparency */
    int      levels;
    uint32_t mip_off[12];
} savage_tex_t;

/* Savage2000 3D (vid_s3_savage2000_3d.c): a vertex, a texture unit, and the drawing state worked out
   from the registers. */
typedef struct {
    float    x, y, z, w;
    uint32_t diff, spec;
    float    tc[4][2];
    float    ez; /* Z in eye space, for the clipping of its transform */
} savage2000_vtx_t;

/* A texture level's address: the texel sizes have their own tiles and their own order inside one. */
typedef struct {
    uint8_t wl, hl;     /* log2 of the largest tile, in texels */
    uint8_t wmin, hmin; /* ... and of the smallest */
    uint8_t low;        /* the lowest address bit used */
    uint8_t xs, xn;     /* the block's x: first bit, bits */
    uint8_t ys, yn;     /* ... and y */
} savage2000_tile_t;

typedef struct {
    int                      on, minl, magl, mip, key, levels, umode, vmode;
    int                      set; /* which of the vertex's coordinate pairs */
    int                      wlog, hlog, fmt;
    float                    lod;
    uint32_t                 keyval, pal;
    uint32_t                 addr[10];
    int                      lod_used; /* something depends on how much it is shrunk */
    const savage2000_tile_t *tile;
} savage2000_tex_t;

/* An input of a combiner: the sources of its colour and its alpha, and four 16-bit lanes (blue, green,
   red, alpha) that say what is kept of each and what is turned round (255 less it). */
typedef struct {
    uint8_t  csrc, asrc, crep; /* crep: the colour's three are its source's alpha */
    uint64_t con, aon, inv;
} savage2000_arg_t;

typedef struct {
    savage2000_tex_t tex[4];
    int              second, dot; /* the second combiner is on; the dot product */
    int              pair[2];     /* a combiner's two units do trilinear filtering together */
    int              d32, dtiles, dither;
    int              z32, ztiles, zuse, zwrite, sten, wbuf;
    uint32_t         dbase, zbase;
    int32_t          zbias;
    float            wscale;
    int              flat, cull, nocolour;
    int              cl, ct, cr, cb;
    int              need[4], lod_set[4]; /* the coordinate sets in use, and those whose steps are */
    int              spec_used;
    float            su[4], sv[4]; /* a unit's sides over its larger side */
    /* the registers the pixels need: 416Dh, 4174h, 4180h, 4181h, 417Ah, 4172h, 41B3h-41B6h, 413Ch-413Fh, 4140h-414Fh */
    uint32_t         dtest, stencil, blend, last, factor, fog, comb[4], dith[4], fogtab[16];
    int              twin[2]; /* a combiner's two units differ in nothing */
    savage2000_arg_t arg[2][4], scale;
    uint64_t         less[2], shift; /* taken off a combiner's sum; the last step's 1, 2, 4 or 8 times */
} savage2000_tri_t;

/* A triangle ready to draw: its corners in clockwise order, their colours and W, the edge functions'
   steps, whether pixels on an edge are in, and the pixels it can cover. */
typedef struct {
    savage2000_vtx_t v[3];
    float            w[3];
    double           cd[3][4], spc[3][4], tc[4][3][2];
    double           area, ex[3], ey[3];
    double           step[2][3]; /* ex and ey over the area */
    int              tl[3];
    int              minx, maxx, miny, maxy;
} savage2000_prim_t;

/* Its transform and lighting (vid_s3_savage2000_tl.c): a light, and all of it, from the registers. */
typedef struct {
    int   type; /* 0 point, 1 spot, 2 directional */
    float pos[3], dir[3], att[3];
    float amb[3], diff[3], spec[3];
    float falloff, theta, phi, range2;
} savage2000_light_t;

typedef struct {
    int                stages, lit, local, specular, nlights;
    float              mv[4][4], nm[3][3], proj[4][4];
    float              vp[5];
    float              base[3], power, view, wmin;
    float              zclip[2];
    uint32_t           alpha;
    savage2000_light_t light[8];
} savage2000_tl_t;

/* A 2D rectangle that goes through the render threads' queue: one colour, or a copy that keeps its rows.
   The corners are inside it; bitmaps as savage_bd_t has them. */
typedef struct {
    int      x0, x1, y0, y1;
    int      bpp, copy, sx, sy; /* sx, sy: how far right and down the source is */
    uint32_t color;
    uint32_t d[2], s[2];    /* target and source: offset, format and stride */
} savage2000_rect_t;

typedef struct {
    const savage2000_tri_t *t; /* one of the queue's states, or NULL: a rectangle */
    union {
        savage2000_prim_t p;
        savage2000_rect_t r;
    };
} savage2000_job_t;

/* One the GPU lane has, with its state's number (none: a rectangle). */
typedef struct {
    int              state;
    savage2000_job_t job;
} savage2000_replay_t;

/* Memory with a layout. The render threads share a surface out by its rows, so everything queued has to
   take the same memory as the same surface. Tiles: across, or the bytes a row of a linear one, negative. */
typedef struct {
    uint32_t base, lo, hi;
    uint32_t last; /* the job after the last one that uses it */
    int      tiles, bpp;
} savage2000_surf_t;

typedef struct savage_t {
    svga_t svga;

    /* Beige: the Savage4's BIOS flash chip (savage4_flash_*) */
    uint8_t flash_cycle, flash_id, flash_loading, flash_dirty;
    int32_t flash_page;
    uint8_t flash_buf[128], flash_loaded[128];
    char    flash_nvr[96];

    rom_t         bios_rom;
    mem_mapping_t linear_mapping;
    mem_mapping_t mmio_mapping;
    mem_mapping_t aperture_mapping;
    mem_mapping_t s2k_aperture_mapping[2]; /* Savage2000: BARs 3 and 4 */
    mem_mapping_t old_mmio_mapping;

    uint8_t  pci_regs[256];
    uint8_t  pci_slot;
    uint8_t  irq_state;
    int      is_agp;
    int      chip;
    int      board; /* Savage4: SAVAGE4_* from the BIOS choice */
    uint16_t device_id;
    uint32_t bar0;
    uint32_t bar1;        /* Savage4 and Savage2000 */
    uint8_t  bar_hi[3];   /* Savage2000: BARs 2-4, bits 31:24 */
    uint32_t mmio_base;   /* where MMIO offset 0 is */
    uint32_t mmio_size;
    uint32_t aperture_base;
    uint32_t status0_idle;
    mem_mapping_t bci_mapping; /* Savage4: BAR 1's BCI window */

    uint16_t bank; /* 64 KB page: 7 bits on the Savage3D, 9 on the Savage4 (CR6A, CR92 bit 5) */
    uint8_t ma_ext;

    int      hwc_fg_col;
    int      hwc_bg_col;
    int      hwc_col_stack_pos;
    uint8_t  serialport;
    void    *i2c;
    void    *ddc;
    void    *i2c1; /* Beige: serial port 1 (CRA0, MMFF20), the LPB's video I2C bus */

    struct {
        int    n, m, r;
        double freq;
    } clock;

    /* Streams processor, MMIO 0x8180-0x83ff. */
    uint32_t streams[0x80];
    uint32_t disp_base; /* primary stream start, latched each frame */
    int      disp_tiles; /* tiled scan-out: width in tiles */
    int      disp_dblx;  /* tiled scan-out: each pixel drawn twice */
    uint32_t disp_row0;  /* tiled scan-out: the CRTC row address at line 0 */

    /* The new VGA core (vid_vga_core.c), unless the old one is chosen: the savage_core_*
       hooks set it up, and the old code's renderers above are not used. */
    int      core;
    int      core_enh;     /* this frame's timing: the enhanced (packed pixel) display */
    int      core_fb;      /* ... from the primary stream's registers (CR69 bit 7): ext.fb */
    int      core_tiled;   /* ... tiled (ext.fb_mapped, savage_core_fb_map()) */
    int      core_pri2x;   /* ... the Savage4's 2x stretch (PSFC 1/2): savage_core_pri2x_line() */
    int      core_bpp;     /* ... its depth (CR67, or PSIDF) */
    int      core_vint;    /* the core's VGA retrace interrupt is out (CR11 4/5, with CR32 bit 4) */
    int      core_two_clk; /* ... two clocks a pixel (the Savage3D's CR67 20h/40h) */
    double   core_mul;     /* ... the dot clock against the PLL's */
    int      core_bytespp; /* ... bytes a pixel */
    uint32_t core_step;    /* ... bytes a line */
    uint32_t core_lbytes;  /* ... bytes a display line reads (linear) */
    uint32_t core_lin;     /* the line being drawn: its first byte (linear), */
    int      core_y;       /* ... its row of the tiled surface, */
    int      core_line;    /* ... its line of the picture, */
    uint32_t core_base;    /* ... and the frame's start */
    uint32_t core_line_fb; /* ... the frame start the current line was set up with (a BCI flip
                              mid-line changes fb_latch, not the line being fetched) */
    struct {
        int      frame, ena, x, y, xoff, yoff, x11;
        uint32_t addr, fg, bg;
    } shown;               /* the pointer as this frame shows it */

    /* Beige (86Box PR 9505): the streams processor's working
       registers. A write lands in streams[] (what reads give back) and
       reaches the display at the next VSYNC -- or, with CR66 bit 4 (primary,
       PLC) / bit 5 (secondary, SLC) set, at the first VSYNC after CR51 bit 7
       (ERL) was written. Savage4 primary: MM81C0/81C4 (bit 26 VS of MM81C0
       loads them at once). Secondary: ss_work[] holds MM8190-8308. */
    uint32_t pri_fb[2];
    int      pri_dirty;
    int      ps_ctrl_set; /* MM8180 written since reset */
    int      pri2x_tiled; /* the 2x primary renderer reads tiles */
    uint32_t ss_work[0x80];
    int      ss_dirty;
    int      erl_pri, erl_sec;

    /* Secondary stream (overlay), latched each frame. */
    void (*primary_render)(struct svga_t *svga);
    struct {
        int      x, y, w, h;   /* window on the screen */
        int      src_w, lines; /* source pixels a line, source lines */
        uint32_t base, stride;
        uint32_t hstep, vstep; /* source step per screen pixel/line, 1.15 */
        uint32_t vinit;                /* Savage4: signed */
        uint32_t hinit;                /* Savage4: MM8198 30:16 */
        int      fmt, hfilter, vfilter;
        uint32_t blend;              /* MM81A0 as this frame uses it */
        uint32_t cb, cr, cbcr_stride; /* Savage4 4:2:0 planar chroma */
        int      loi;                /* luma-only vertical interpolation */
        int      tiled, tile_bpp, tile_w; /* Savage4: MM81D8 bit 31 */
        int      sx0, sy0;           /* Savage2000: where the source starts in a tiled surface */
        int      k[8];               /* Savage2000: the colour matrix, K1-K7 and the offset */
    } ov;

    /* MM8504: interrupt status 7:0 (bit 0 vertical sync), enables 14:8;
       the Savage3D's command overflow buffer threshold enables 25:24. */
    uint8_t subsys_stat;
    uint8_t subsys_cntl;
    uint8_t cob_cntl;

    /* Savage3D status word 1 31:16: TexAddr writes; status word 2 18:11:
       vertical retraces. */
    uint16_t tex_tag;
    uint8_t  vretrace_count;
    uint8_t  s2k_3d_frame; /* Savage2000: ... at the last triangle */

    struct savage_lpb_t *lpb; /* Savage3D: the Local Peripheral Bus (kept out of the reset) */

    /* Savage3D: a BCI wait for a scan line holds the commands after it in
       the command buffer until the display gets there; a page flip (MM81C0)
       is pending until the next frame takes it (status word 0 bit 23). */
    int       bci_stall;      /* 0, or the line waited for + 1 */
    int       flip_pending;
    uint32_t *bci_queue;
    uint32_t  bci_q_size, bci_q_head, bci_q_count;
    uint32_t  bci_dma_left; /* Savage2000: how many of the queue's first dwords are the rest of a command DMA */

    /* BCI / memory port interface. */
    uint32_t write_mask;
    uint32_t read_mask;
    uint32_t bci_ctrl;     /* MM48C18 */
    uint32_t shadow_ctrl;  /* MM48C0C */
    uint32_t buf_thresh;   /* MM48C10 */
    uint32_t cob;          /* MM48C14 */
    uint32_t event_tag;    /* tag 0 15:0, the Savage4's and Savage2000's tag 1 31:16 */
    uint32_t flip_tag;     /* Savage2000: MM48C6C, the tag of the last page flip taken */
    uint32_t flip_tag_next;
    int      flip_tag_wait; /* flip_tag_next becomes flip_tag once the start address written is shown */
    uint32_t s2k_shadow;   /* Savage2000: MM48A30, the shadow status address */
    int      s2k_dma_open; /* Savage2000: the last command DMA ended inside a command's data */
    uint32_t s2k_regs[0x8000]; /* Savage2000: what the BCI's set-register commands wrote, by register number */
    uint32_t s2k_mc_data;  /* Savage2000 motion compensation: the next block's data, */
    int      s2k_mc_sys;   /* in system memory */
    uint8_t         *s2k_pool;      /* copies of textures in system memory (savage2000_pool_get()) */
    uint32_t         s2k_pool_size, s2k_pool_used;
    int              s2k_npool, s2k_pool_own;
    int              s2k_sys;       /* s2k_tri has textures in system memory */
    struct {
        uint32_t addr, size, off;
        int      next;              /* the older one with this hash, -1: none */
    } s2k_pools[S2K_POOLS];
    int              s2k_pool_hash[256];
    int              s2k_look;      /* the textures' memory is to be compared with the copies */
    int              s2k_state_new; /* s2k_tri was made since the render threads were given it */
    int              s2k_3d_dirty; /* a 3D register was written since s2k_tri was made */
    int              s2k_sets;     /* the coordinate sets the vertices have, a bit each */
    savage2000_tri_t s2k_tri;
    int              s2k_tl_dirty; /* a register was written since s2k_tl was made */
    savage2000_tl_t  s2k_tl;
    savage2000_vtx_t s2k_vtx[3];
    uint32_t         s2k_vbuf[20];
    uint32_t tiled_surf[6];
    uint32_t advfunc_cntl; /* MM850C: bit 15 the MS-1 tile mode (Savage4 apertures) */
    uint32_t regs3d[256];

    /* The last BCI dwords, for the debug command file's "dev". */
    uint32_t bci_hist[256];
    uint8_t  bci_hist_state[256];
    uint32_t bci_hist_pos;

    savage_bd_t gbd, pbd, sbd;

    struct {
        int      state;
        uint32_t cmd;
        int      slots[P_MAX];
        int      nslots;
        int      slot;
        int      first_coord; /* slot a repeated packet restarts at */
        uint32_t p[P_MAX];
        uint32_t cpat[64]; /* pattern type 2: the colour pattern, row by row */
        int      cpat_n;   /* bytes of it received */
        int      cpat_left; /* dwords still to come; 0 once it is in */

        int      clip_l, clip_t, clip_r, clip_b;

        /* Host data of the current rectangle or glyph. */
        int      x, y, w, h;
        int      dwords_per_line;
        int      line, dword;
        int      mono;
        int      mono_left, mono_pos; /* mono: dwords of the image still due, bytes of the row taken */
        uint32_t line_buf[2048];

        /* Text glyphs. */
        int      glyph_x, glyph_y, glyph_w, glyph_h;
        int      glyph_bitpacked;
        int      glyph_hdr_n;    /* dwords of a four-dword glyph header taken */
        int32_t  glyph_hdr[4];
        uint32_t glyph_dwords, glyph_pos;
        uint8_t  glyph_buf[8192];

        int      setreg_index, setreg_count;
        int      skip_count;

        /* 3D primitive being received. */
        uint32_t prim_cmd;
        int      prim_vert_dwords;
        int      prim_dword;
        uint32_t prim_buf[10];
    } bci;

    /* 3D: the vertices of the triangle being assembled (strips and fans carry
       two over to the next packet when its continue bit is set). */
    struct {
        float    x, y, z, w;
        uint32_t diff, spec;
        float    u, v;
        float    u1, v1; /* Savage4: texture 1 */
        int      noz;    /* sent without Z (skip bit 0) */
    } vtx[4];
    int      s4_z_from_w; /* Savage4: the triangle's vertices carry no Z, depth is W */
    /* Savage4: the 3D engine's on-chip 256-entry texture palette, loaded from
       TexPalAddr only at a draw after TexDescr's newPal (bit 31) was set */
    uint16_t s4_pal[256];
    int      s4_pal_loaded, s4_pal_dirty;
    uint32_t s4_pal_gen; /* counts the loads (the GPU lane's arena key) */
    int strip_odd;
    int      nvtx;
    int      s2k_more; /* Savage2000: the primitive goes on in the next draw command */
    int      prim_count;
    savage_tex_t tex[2];

    /* The 3D engine's GPU lane ("gpu_raster", vid_s3_savage_gpu.c), and the
       queued triangles as the CPU would draw them: if a batch cannot run,
       and for SAVAGE_3D_VERIFY, which draws every batch both ways. */
    savage_gpu_t *gpu;
    struct savage4_rt_t *rt; /* Savage4 render threads ("gpu_raster" 2), or NULL */
    int           gpu_verify, gpu_replaying;
    uint32_t     *gpu_regs; /* regs3d copies, 256 words each */
    int           gpu_nregs, gpu_regs_cap;
    void         *gpu_rtris; /* savage_gpu_replay_t */
    int           gpu_nrtris, gpu_rtris_cap;
    /* the Savage2000's: its states in gpu_regs' place, the state in use as
       the lane has it, and what that reads */
    savage2000_tri_t      *s2k_rstates;
    savage2000_gpu_state_t s2k_gstate;
    savage_gpu_use_t       s2k_use;
    uint8_t      *gpu_vbuf; /* SAVAGE_3D_VERIFY: the GPU's bytes */
    uint64_t      gpu_vbatches, gpu_vbad, gpu_vbytes;
} savage_t;

typedef __typeof__(((savage_t *) 0)->vtx[0]) savage_vtx_t;

/* A queued triangle, as savage_triangle() got it */
typedef struct {
    int          regs;
    savage_vtx_t v[3];
} savage_gpu_replay_t;

static void savage_gpu_sync(savage_t *dev);
static void savage2000_job(savage_t *dev, const savage2000_job_t *job, const savage2000_tri_t *t, int tid, int nthreads);
static void savage2000_mc_data(savage_t *dev);
static void savage2000_mc_macroblock(savage_t *dev, uint32_t cmd);
static int  savage2000_rt_rect(savage_t *dev);
static void savage2000_rt_show(savage_t *dev);
static void savage2000_raster(savage_t *dev, const savage2000_tri_t *t, const savage2000_prim_t *p, int tid, int nthreads);

/* A Savage4 triangle set up for drawing (savage4_tri_setup()): what
   savage4_raster() and the pixel pipeline read, so that a render thread can
   draw it from a copy. */
typedef struct savage4_tri_t {
    const uint32_t     *regs; /* the 3D registers: dev->regs3d, or a job's copy */
    const savage_tex_t *tex;  /* the two textures: dev->tex, or a job's copy */
    savage_vtx_t        v[3]; /* the vertices, wound counter-clockwise */
    int                 z_from_w;
    double              x0, y0, x1, y1, x2, y2, area;
    double              dx0, dx1, dx2, dy0, dy1, dy2;
    int                 tl0, tl1, tl2;
    int                 minx, miny, maxx, maxy;
    int                 used[2];
    float               cd[3][4], spc[3][4], w[3], tw[2], th[2];
} savage4_tri_t;

static int savage4_rt_band = 2; /* log2 of the rows of a render thread band (SAVAGE_RENDER_BAND) */

/* The Savage3D's Local Peripheral Bus: a digitizer (Video 8: Philips 8-bit
   YUV) or a VIP device writes
   fields into the frame buffer, picture from vid_vinput.c. The registers at
   MMFF00-FFB8 are kept as words, index (address - FF00h) / 4. There is no VIP
   device: its register and FIFO transactions time out, the output FIFO is
   always empty. */
#define LPB_MODE      0x00 /* FF00 */
#define LPB_STATUS    0x01 /* FF04 */
#define LPB_INTR      0x02 /* FF08: status 9:0, masks 25:16 */
#define LPB_FB0       0x03 /* FF0C */
#define LPB_FB1       0x04 /* FF10 */
#define LPB_VIP_CTRL  0x05 /* FF14 */
#define LPB_VIP_DATA  0x06 /* FF18 */
#define LPB_GPIO      0x07 /* FF1C */
#define LPB_SERIAL    0x08 /* FF20: CRA0 */
#define LPB_WINDOW    0x09 /* FF24 */
#define LPB_OFFSETS   0x0a /* FF28 */
#define LPB_HMASK     0x0b /* FF2C */
#define LPB_VMASK     0x0c /* FF30 */
#define LPB_STRIDE    0x0d /* FF34 */
#define LPB_FB2       0x0e /* FF38 */
#define LPB_CAP_VMASK 0x0f /* FF3C */
#define LPB_CAP_START 0x18 /* FF60 */
#define LPB_CAP_MID   0x19 /* FF64 */
#define LPB_CAP_END   0x1a /* FF68 */
#define LPB_BILIN1    0x1c /* FF70: Ws 11:0, Wd 23:12 */
#define LPB_BILIN2    0x1d /* FF74: Ws/Wd, 12.12 */
#define LPB_BILIN3    0x1e /* FF78: start offset 11:0 (fraction), quadlinear 31 */
#define LPB_DSP_HSCL  0x1f /* FF7C: display field Ws/Wd 4.12 */
#define LPB_DSP_VSCL  0x20 /* FF80: display field Hs/Hd 4.12 */
#define LPB_DSP_DIM   0x21 /* FF84: display field Wd - 1, Hd - 1 */
#define LPB_VBI_SEL   0x23 /* FF8C: bit 0 VBI capture */
#define LPB_VIP_XFER  0x28 /* FFA0 */
#define LPB_SKIP      0x2b /* FFAC: display skip 3:0, capture skip 19:16 */
#define LPB_CAP_HSCL  0x2c /* FFB0: capture field Ws/Wd 4.12 */
#define LPB_CAP_VSCL  0x2d /* FFB4: capture field Hs/Hd 4.11 */
#define LPB_CAP_DIM   0x2e /* FFB8 */
#define LPB_NREGS     0x30

/* FF00 */
#define LPBM_ENABLE  (1u << 0)
#define LPBM_RESET   (1u << 4)
#define LPBM_SKIP    (1u << 5)  /* every other frame */
#define LPBM_CBS     (1u << 6)  /* the input is Y, Cb, Y, Cr: no byte swap */
#define LPBM_CHD     (1u << 7)  /* Trio64V2-type decimation: the mask per Y */
#define LPBM_OSA     (1u << 8)  /* no stride: lines follow each other */
#define LPBM_LBA     (1u << 13) /* write only */
#define LPBM_EVD     (1u << 14) /* the video scaling engine decimates */
#define LPBM_HDT     (1u << 15) /* bilinear/quadlinear decimation (FF70-FF78) */
#define LPBM_VCI     (1u << 18) /* capture the even field, display the odd */
#define LPBM_VCE     (1u << 19) /* video capture (conferencing) */
#define LPBM_OEI     (1u << 28) /* read only: the field being processed is even */
#define LPBM_OEII    (1u << 29)
#define LPBM_RIE     (1u << 30) /* reinterlace: both fields into one frame */
#define LPBM_VDM     (1u << 31) /* mirror each line */

/* FF08 status bits (masks 16 above), bit 31 VSYNC */
#define LPBI_FIFO_EMPTY (1u << 0)
#define LPBI_LINE       (1u << 1)
#define LPBI_FRAME      (1u << 2)
#define LPBI_EB0        (1u << 5)
#define LPBI_EB1        (1u << 6)
#define LPBI_VBI        (1u << 7)
#define LPBI_VIP_TIMEOUT (1u << 9)
#define LPBI_STATUS     0x2ffu

typedef struct savage_lpb_t {
    uint32_t regs[LPB_NREGS];

    int      sel;         /* LPB input buffer in use: 0, 1, 2 (FF0C, FF10, FF38) */
    int      sel_pending; /* MM81CC LSL: take the select bits at the next frame end */
    int      fields;      /* fields received, for the skip patterns */
    int      frames;      /* frames received, for Skip Frames */
    int      skip_frame;  /* Skip Frames drops this one */
    int      second;      /* reinterlacing: the frame's first field is in */
    uint32_t cap_ptr;     /* the capture ring's write pointer */

    vinput_t  *vin;
    void      *decoder; /* an SAA711x on serial port 1 (option vin_decoder), NULL for none */
    pc_timer_t timer;
    uint8_t    line[2048 * 2];
    uint8_t    out[2048 * 2];
} savage_lpb_t;

static void    s3_savage_serialport1_write(savage_t *dev, uint8_t val);
static uint8_t s3_savage_serialport1_read(savage_t *dev);

#ifdef ENABLE_S3_SAVAGE_LOG
int s3_savage_do_log = ENABLE_S3_SAVAGE_LOG;

static void
s3_savage_log(const char *fmt, ...)
{
    va_list ap;

    if (s3_savage_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define s3_savage_log(fmt, ...)
#endif

static video_timings_t timing_savage_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 28, .read_w = 28, .read_l = 45 };
static video_timings_t timing_savage_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 28, .read_w = 28, .read_l = 45 };

static void    s3_savage_updatemapping(savage_t *dev);
static int     savage_bci_log;
static int     savage_io_log; /* "dev iolog N": the next N register accesses through the VGA ports */
static int     savage_ap_log; /* "dev aplog N": the next N writes through the tiled apertures */
static void    s3_savage_bci_write(savage_t *dev, uint32_t val);
static void    savage4_command_dma(savage_t *dev, uint32_t qwords_m1);
static void    savage2000_command_dma(savage_t *dev, uint32_t cmd);
static void    savage3d_reg_written(savage_t *dev, int index, uint32_t val);
static void    savage4_reg_written(savage_t *dev, int index, uint32_t val);
static inline uint32_t savage_3d_read(savage_t *dev, int sys, uint32_t addr, int bytes);
static uint8_t s3_savage_in(uint16_t addr, void *priv);
static void    s3_savage_out(uint16_t addr, uint8_t val, void *priv);

/* ------------------------------------------------------------------------ */
/* Tiled memory                                                             */
/* ------------------------------------------------------------------------ */

/* Tiled surfaces are made of 2 KB tiles: 64x32 pixels at 8 bpp, 64x16 at
   16 bpp, 32x16 at 32 bpp. A tile holds 8x8-pixel blocks in rows; a block
   holds two columns 4 pixels wide, each 8 rows top to bottom. (This is the
   layout the Win9x driver's texture code assumes: mip levels are allocated
   in 8x8 blocks, and the smallest levels share one block.) */
static inline int
savage_tile_w(int bytespp)
{
    return (bytespp == 4) ? 32 : 64;
}

static inline int
savage_tile_h(int bytespp)
{
    return (bytespp == 1) ? 32 : 16;
}

/* Offset of pixel (px, y) inside its 8x8 block. */
static inline uint32_t
savage_block_off(int bytespp, uint32_t px, uint32_t y)
{
    return ((((px >> 2) & 1) << 5) + ((y & 7) << 2) + (px & 3)) * bytespp;
}

/* Address of byte xb on line y of a tiled surface with tiles_per_row tiles. */
static inline uint32_t
savage_tiled_addr(uint32_t base, int tiles_per_row, uint32_t xb, uint32_t y, int bytespp)
{
    /* The tile sizes are powers of two: shifts, not divisions (this runs for
       every pixel the display, the 2D and the 3D engines touch). */
    int      shift = (bytespp == 4) ? 2 : (bytespp - 1);
    uint32_t px    = xb >> shift;
    int      tws   = (bytespp == 4) ? 5 : 6;
    int      ths   = (bytespp == 1) ? 5 : 4;
    uint32_t tile  = (y >> ths) * tiles_per_row + (px >> tws);
    uint32_t blk   = (((y & ((1 << ths) - 1)) >> 3) << (tws - 3)) + ((px & ((1 << tws) - 1)) >> 3);

    return base + (tile << 11) + blk * (bytespp << 6) + savage_block_off(bytespp, px, y) + (xb & (bytespp - 1));
}

/* The Savage2000's tiles are 4 KB: 128 bytes by 32 lines at every depth, made of 8x8-pixel blocks
   whose lines follow each other. With an even number of tiles in a row, every other row has its
   tiles swapped in pairs. Both are how S3's drivers lay out textures, which can be drawn into and
   copied like any surface. */
static inline uint32_t
savage2000_tiled_addr(uint32_t base, int tiles_per_row, uint32_t xb, uint32_t y, int bytespp)
{
    int      shift = (bytespp == 4) ? 2 : (bytespp - 1);
    uint32_t px    = xb >> shift;
    int      tws   = 7 - shift;
    uint32_t row   = y >> 5;
    uint32_t tile  = row * tiles_per_row + (px >> tws);
    uint32_t blk   = (((y & 31) >> 3) << (tws - 3)) + ((px & ((1 << tws) - 1)) >> 3);

    if (!(tiles_per_row & 1))
        tile ^= row & 1;
    return base + (tile << 12) + blk * (bytespp << 6) + ((((y & 7) << 3) + (px & 7)) << shift) + (xb & (bytespp - 1));
}

/* savage_tiled_addr() in this chip's tiles. */
static inline uint32_t
savage_dev_tiled_addr(const savage_t *dev, uint32_t base, int tiles_per_row, uint32_t xb, uint32_t y, int bytespp)
{
    if (dev->chip == SAVAGE_2000)
        return savage2000_tiled_addr(base, tiles_per_row, xb, y, bytespp);
    return savage_tiled_addr(base, tiles_per_row, xb, y, bytespp);
}

/* Savage2000 tiled surface registers (MM48C40-48C54): offset in 16-byte units 22:0, width in tiles
   28:23, the aperture's pitch 30:29 (1 = 1024 pixels, 2 = 2048), 32 bpp 31 (else 16). A surface
   takes 32 MB: 0 and 1 in BAR 2, 2 and 3 in BAR 3, 4 and 5 in BAR 4. (S3's Windows 9x driver
   copies pictures from the system's memory through surface 2.) */
static uint32_t
savage2000_aperture_addr(savage_t *dev, uint32_t addr)
{
    uint32_t surf  = addr >> 25;
    uint32_t reg   = (surf < 6) ? dev->tiled_surf[surf] : 0;
    int      tiles = (reg >> 23) & 0x3f;
    int      shift = 9 + ((reg >> 29) & 3) + ((reg & 0x80000000) ? 2 : 1);

    addr &= 0x1ffffff;
    return savage2000_tiled_addr((reg & 0x7fffff) << 4, tiles ? tiles : 64, addr & ((1 << shift) - 1), addr >> shift,
                                 (reg & 0x80000000) ? 4 : 2) & dev->svga.vram_mask;
}

/* Savage4 tiled surface registers (MM48C40-48C50, apertures 0-4): offset in
   32-byte units 19:0, width in tiles 25:20, YF 29, bits per pixel 31:30 (0 =
   4, 1 = 8, 2 = 16, 3 = 32). The line is in aperture address bits 23:13 for 8
   and 32 bpp, 23:12 for 16 bpp and 23:14 for 4 bpp; with YF 23:12 for 32 bpp
   and 23:11 for 16 bpp. A 4 bpp surface (S3TC) is taken as plain rows. */
static uint32_t
savage4_aperture_addr(savage_t *dev, uint32_t addr)
{
    uint32_t surf  = addr >> 24;
    uint32_t reg   = (surf < 5) ? dev->tiled_surf[surf] : 0;
    uint32_t base  = (reg & 0xfffff) << 5;
    int      tiles = (reg >> 20) & 0x3f;
    int      fmt   = reg >> 30;
    /* MM850C bit 15 (the MS-1 tile mode) fixes the pitch at 4 / 8 KB as a
       surface without YF has it (upstream 86Box's engine). */
    int      yf    = !!(reg & 0x20000000) && !(dev->advfunc_cntl & 0x8000);
    int      shift;
    uint32_t y, xb;

    if (!tiles)
        tiles = 1;

    switch (fmt) {
        case 0:
            shift = 14;
            break;
        /* With YF the pitch is the surface width rounded up to a power of
           two, at least 2 KB at 16 bpp and 4 KB at 32 bpp (86Box PR 9222;
           X.Org GetTileAperturePitch2000); without it 4 / 8 KB. */
        case 2:
            shift = yf ? 11 : 12;
            if (yf)
                while ((shift < 13) && ((1u << shift) < (uint32_t) (tiles << 7)))
                    shift++;
            break;
        case 3:
            shift = yf ? 12 : 13;
            if (yf)
                while ((shift < 13) && ((1u << shift) < (uint32_t) (tiles << 7)))
                    shift++;
            break;
        default:
            shift = 13;
            break;
    }

    y  = (addr & 0xffffff) >> shift;
    xb = addr & ((1 << shift) - 1);

    if (fmt == 0)
        return (base + y * (tiles << 5) + xb) & dev->svga.vram_mask;

    return savage_tiled_addr(base, tiles, xb, y, (fmt == 1) ? 1 : ((fmt == 2) ? 2 : 4)) & dev->svga.vram_mask;
}

/* Tiled surface registers (MM48C40-48C54): base 23:0, width in tiles 29:24,
   bits per pixel 31:30 (1 = 8, 2 = 16, 3 = 32). */
static uint32_t
savage_aperture_addr(savage_t *dev, uint32_t addr)
{
    static const int bpp[4] = { 2, 1, 2, 4 };
    uint32_t         surf   = addr >> 24;
    uint32_t         reg    = (surf < 6) ? dev->tiled_surf[surf] : 0;
    int              tiles  = (reg >> 24) & 0x3f;
    uint32_t         y      = (addr >> 13) & 0x7ff;
    uint32_t         xb     = addr & 0x1fff;

    if (dev->chip == SAVAGE_4)
        return savage4_aperture_addr(dev, addr);
    if (dev->chip == SAVAGE_2000)
        return savage2000_aperture_addr(dev, addr);

    if (!tiles)
        tiles = 1;

    return savage_tiled_addr(reg & 0xffffff, tiles, xb, y, bpp[reg >> 30]) & dev->svga.vram_mask;
}

/* An address in the tiled apertures as an offset from the first one. */
static inline uint32_t
savage_aperture_off(const savage_t *dev, uint32_t addr)
{
    if (dev->chip == SAVAGE_2000) {
        for (uint32_t i = 1; i < 3; i++) {
            if (dev->bar_hi[i] && ((addr & ~(S2K_APERTURE_SIZE - 1)) == ((uint32_t) dev->bar_hi[i] << 24)))
                return (i * S2K_APERTURE_SIZE) + (addr & (S2K_APERTURE_SIZE - 1));
        }
    }

    return addr - dev->aperture_base;
}

static uint8_t
s3_savage_aperture_read(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    savage_gpu_sync(dev);

    return dev->svga.vram[savage_aperture_addr(dev, savage_aperture_off(dev, addr))];
}

static uint16_t
s3_savage_aperture_readw(uint32_t addr, void *priv)
{
    return s3_savage_aperture_read(addr, priv) | (s3_savage_aperture_read(addr + 1, priv) << 8);
}

static uint32_t
s3_savage_aperture_readl(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  off = savage_aperture_off(dev, addr);

    savage_gpu_sync(dev);
    if ((off & 3) == 0)
        return *(uint32_t *) &dev->svga.vram[savage_aperture_addr(dev, off)];

    return s3_savage_aperture_readw(addr, priv) | (s3_savage_aperture_readw(addr + 2, priv) << 16);
}

static void
s3_savage_aperture_write(uint32_t addr, uint8_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  va  = savage_aperture_addr(dev, savage_aperture_off(dev, addr));

    savage_gpu_sync(dev);
    if (savage_ap_log > 0) {
        savage_ap_log--;
        pclog("Savage aperture b %08x -> %06x = %02x\n", savage_aperture_off(dev, addr), va, val);
    }
    dev->svga.vram[va]                = val;
    dev->svga.changedvram[va >> 12] = dev->svga.monitor->mon_changeframecount;
}

static void
s3_savage_aperture_writew(uint32_t addr, uint16_t val, void *priv)
{
    s3_savage_aperture_write(addr, val & 0xff, priv);
    s3_savage_aperture_write(addr + 1, val >> 8, priv);
}

static void
s3_savage_aperture_writel(uint32_t addr, uint32_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  off = savage_aperture_off(dev, addr);

    savage_gpu_sync(dev);
    if ((off & 3) == 0) {
        uint32_t va = savage_aperture_addr(dev, off);

        if (savage_ap_log > 0) {
            savage_ap_log--;
            pclog("Savage aperture l %08x -> %06x = %08x\n", off, va, val);
        }
        *(uint32_t *) &dev->svga.vram[va] = val;
        dev->svga.changedvram[va >> 12] = dev->svga.monitor->mon_changeframecount;
    } else {
        s3_savage_aperture_writew(addr, val & 0xffff, priv);
        s3_savage_aperture_writew(addr + 2, val >> 16, priv);
    }
}

/* ------------------------------------------------------------------------ */
/* Display                                                                  */
/* ------------------------------------------------------------------------ */

/* The primary stream's start and stride come from MM81C0-81C8: CR69 bit 7, on the Savage2000 CR67
   bit 3. */
static int
savage_primary_mmio(savage_t *dev)
{
    if (dev->chip == SAVAGE_2000)
        return !!(dev->svga.crtc[0x67] & 0x08);
    return !!(dev->svga.crtc[0x69] & 0x80);
}

/* The stride in bytes, the bits of savage_primary_stride(). */
static uint32_t
savage_stride_mask(const savage_t *dev)
{
    return (dev->chip == SAVAGE_2000) ? 0x3fff : 0x1fff;
}

/* MM81C8, as the Savage3D and Savage4 have it. The Savage2000's has the width in tiles in 9:4 of a
   tiled surface (bit 31). A linear one has the CRTC's offset: there S3's Windows 9x driver writes
   the stride in bytes, its NT driver the low 11 bits of it shifted left by 4, and X.Org 0. */
static uint32_t
savage_primary_stride(savage_t *dev)
{
    uint32_t val = dev->streams[(0x81c8 - 0x8180) >> 2];

    if (dev->chip == SAVAGE_2000) {
        const uint8_t *cr = dev->svga.crtc;
        uint32_t       n  = (val >> 4) & 0x3f;

        if (val & 0x80000000) {
            if (!n)
                n = 64;
            return 0x80000000 | ((n & 0x3f) << 24) | (n << 7);
        }
        return (uint32_t) (cr[0x13] | ((cr[0x51] & 0x30) << 4)) << 3;
    }
    return val;
}

/* The primary stream's start: buffer 0 or 1 (MM81C0/81C4), chosen by MM81C0's
   PBS, bit 23 on the Savage3D (addresses 22:0; MM81CC bit 0 is reserved) and
   bit 25 on the Savage4 (addresses 24:0). */
static uint32_t
savage_primary_start(savage_t *dev)
{
    if (dev->chip == SAVAGE_2000) /* addresses 25:0; no second buffer is known */
        return dev->pri_fb[0] & 0x3fffff8;
    if (dev->chip >= SAVAGE_4)
        return dev->pri_fb[(dev->pri_fb[0] & 0x02000000) ? 1 : 0] & 0x1fffff8;

    return dev->streams[((dev->streams[(0x81c0 - 0x8180) >> 2] & 0x00800000) ? (0x81c4 - 0x8180) : (0x81c0 - 0x8180)) >> 2] & 0x7ffff8;
}

/* Whether the primary stream scans out a tiled surface, and its width in
   tiles (dev->disp_tiles). Two ways to say so (86Box PRs 9222, 9284):
   - MM81C8 bit 31, the width in tiles in bits 29:24; when that is zero, the
     stride in bytes (12:0) rounded up to whole tiles. After a DPMS off/on
     S3's Win9x driver writes the unpadded stride (1600 bytes at 800x600x16)
     with the rounded-up width (13 tiles): the width field is what counts;
   - Savage4: a tiled surface register (MM48C40-48C50: depth 31:30, width in
     tiles 25:20, offset 19:0 in 32-byte units) of the display's depth that
     starts at or below the display start. The Windows 2000 drivers (S3's
     5.12.01.8011 and the one in Windows 2000) set only tiled surface 0 and
     leave MM81C0-81C8 at zero. */
static int
savage_display_tiling(savage_t *dev, uint32_t stride, uint32_t start)
{
    svga_t  *svga = &dev->svga;
    uint32_t best = 0;
    int      fmt;

    dev->disp_tiles = 0;

    if (stride & 0x80000000) {
        dev->disp_tiles = (stride >> 24) & 0x3f;
        if (!dev->disp_tiles)
            dev->disp_tiles = ((stride & savage_stride_mask(dev)) + 0x7f) >> 7;
        if (!dev->disp_tiles)
            dev->disp_tiles = 1;
        return 1;
    }

    if (dev->chip != SAVAGE_4)
        return 0;

    if ((svga->bpp == 15) || (svga->bpp == 16))
        fmt = 2;
    else if (svga->bpp == 32)
        fmt = 3;
    else
        return 0;

    for (int i = 0; i < 5; i++) {
        uint32_t reg   = dev->tiled_surf[i];
        uint32_t base  = (reg & 0xfffff) << 5;
        int      width = (reg >> 20) & 0x3f;

        if (((int) (reg >> 30) != fmt) || !width || (base > start))
            continue;
        if (!dev->disp_tiles || (base >= best)) {
            best            = base;
            dev->disp_tiles = width;
        }
    }

    return !!dev->disp_tiles;
}

static void
savage_render_tiled(svga_t *svga, int bytespp)
{
    savage_t *dev    = (savage_t *) svga->priv;
    int       tiles  = dev->disp_tiles;
    uint32_t  pitch  = svga->rowoffset << 3;
    int       hdisp  = dev->disp_dblx ? (svga->hdisp >> 1) : svga->hdisp;
    int       xend   = dev->disp_dblx ? (hdisp - 1) : (svga->hdisp + svga->scrollcache);
    uint32_t  base;
    int       y      = svga->displine;
    uint32_t *p;

    /* The streams processor takes a new start address (a page flip) at the
       start of a frame, not in the middle of one. */
    if ((svga->displine == 0) && (dev->chip >= SAVAGE_4))
        dev->disp_base = savage_primary_start(dev);
    base = dev->disp_base;
    if (svga->displine == 0)
        dev->disp_row0 = svga->memaddr_backup;

    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (!tiles)
        tiles = 1;

    /* The surface row is the CRTC's row counter, not the scan line: in the
       double-scanned modes (400x300 is 600 scan lines, CR09 bit 7 or a row
       scan count of 1) each row shows on two scan lines (86Box PR 9287).
       The row address advances one CRTC offset per row (two, interlaced). */
    if (pitch)
        y = (int) (((svga->memaddr_backup - dev->disp_row0) & svga->vram_display_mask) / pitch) +
            (svga->interlace ? svga->oddeven : 0);
    else if (svga->interlace)
        y = (y << 1) + svga->oddeven;

    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    for (int x = 0; x <= xend; x++) {
        uint32_t va = savage_dev_tiled_addr(dev, base, tiles, x * bytespp, y, bytespp) & svga->vram_mask;

        /* Past the tile row's end the next tile row would show; past the
           display width, the padding beyond it. */
        if ((x >= (tiles * savage_tile_w(bytespp))) || (x >= hdisp))
            p[x] = 0;
        else if (bytespp == 2)
            p[x] = svga->conv_16to32(svga, *(uint16_t *) &svga->vram[va], (svga->bpp == 15) ? 15 : 16);
        else
            p[x] = lookup_lut(*(uint32_t *) &svga->vram[va] & 0xffffff);
    }

    /* Double-width modes: spread the line out to twice its width, from the
       right end in. */
    if (dev->disp_dblx) {
        for (int x = hdisp - 1; x >= 0; x--)
            p[(x << 1) + 1] = p[x << 1] = p[x];
    }
}

static void
savage_render_tiled_16bpp(svga_t *svga)
{
    savage_render_tiled(svga, 2);
}

static void
savage_render_tiled_32bpp(svga_t *svga)
{
    savage_render_tiled(svga, 4);
}

/* Beige (86Box PR 9505): the Savage4's MM8180 30:28 (PSFC) 1 and 2 stretch
   the primary stream 2x both ways, each source line shown twice; 2 also
   interpolates each new pixel from its neighbours. The display is set up
   for the doubled size, so this draws half its width and height of the
   source, linear or tiled. */
static uint32_t
savage_pri_2x_pixel(svga_t *svga, savage_t *dev, uint32_t base, uint32_t pitch, int x, int y)
{
    int      bpp = (svga->bpp == 15) ? 2 : ((svga->bpp + 7) >> 3);
    uint32_t a;

    if (dev->pri2x_tiled && ((bpp == 2) || (bpp == 4)))
        a = savage_dev_tiled_addr(dev, base, dev->disp_tiles, (uint32_t) x * bpp, y, bpp);
    else
        a = base + (uint32_t) y * pitch + (uint32_t) x * bpp;
    a &= svga->vram_mask;

    switch (svga->bpp) {
        case 8:
            return svga->pallook[svga->vram[a]] & 0xffffff;
        case 15:
        case 16:
            return svga->conv_16to32(svga, *(uint16_t *) &svga->vram[a & ~1], svga->bpp) & 0xffffff;
        case 24:
            return lookup_lut(svga->vram[a] | (svga->vram[(a + 1) & svga->vram_mask] << 8) |
                              (svga->vram[(a + 2) & svga->vram_mask] << 16)) & 0xffffff;
        default:
            return lookup_lut(*(uint32_t *) &svga->vram[a & ~3] & 0xffffff) & 0xffffff;
    }
}

static void
savage_render_pri_2x(svga_t *svga)
{
    savage_t *dev    = (savage_t *) svga->priv;
    int       interp = ((dev->streams[0] /* MM8180 */ >> 28) & 7) == 2;
    int       src_w  = svga->hdisp >> 1;
    uint32_t  base;
    uint32_t *p;

    if (svga->displine == 0)
        dev->disp_base = savage_primary_start(dev);
    base = savage_primary_mmio(dev) ? dev->disp_base : ((uint32_t) svga->memaddr_latch << 2);

    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    for (int x = 0; x < src_w; x++) {
        uint32_t c0 = savage_pri_2x_pixel(svga, dev, base, svga->rowoffset << 3, x, svga->displine >> 1);

        p[x << 1] = c0;
        if (interp && ((x + 1) < src_w)) {
            uint32_t c1 = savage_pri_2x_pixel(svga, dev, base, svga->rowoffset << 3, x + 1, svga->displine >> 1);

            p[(x << 1) + 1] = ((((c0 >> 16) & 0xff) + ((c1 >> 16) & 0xff)) >> 1) << 16 |
                              ((((c0 >> 8) & 0xff) + ((c1 >> 8) & 0xff)) >> 1) << 8 |
                              (((c0 & 0xff) + (c1 & 0xff)) >> 1);
        } else
            p[(x << 1) + 1] = c0;
    }
}

/* ------------------------------------------------------------------------ */
/* Streams processor: the secondary stream (overlay)                        */
/* ------------------------------------------------------------------------ */

/* Secondary stream registers, as S3's DirectDraw driver programs them. The
   scale factors are source steps per screen pixel or line in 1.15 fixed
   point, not the ViRGE's K1/K2 DDA terms. */
#define SS_CKEY_LOW  0x8184 /* key 23:0 (R/Y, G/U, B/V), compared bits 26:24 */
#define SS_CONTROL   0x8190 /* source width 11:0, format 26:24, filter 30:28 */
#define SS_CKEY_HI   0x8194 /* upper bounds of a range key */
#define SS_HSCALE    0x8198
#define SS_COLOR_ADJ 0x819c /* brightness 7:0, contrast 12:8 (1.4), on 15; hue/saturation 20:16, 28:24 (s1.3), on 31 */
#define SS_BLEND     0x81a0 /* Ks 5:2, Kp 13:10, compose 26:24 */
#define SS_DBL_BUF   0x81cc
#define SS_FIFO      0x81ec /* bit 0: horizontal interpolation (the GX3 driver's choice) */ /* primary buffer 0, secondary buffer 2:1 */
#define SS_ADDR0     0x81d0
#define SS_ADDR1     0x81d4
#define SS_STRIDE    0x81d8
#define SS_VSCALE    0x81e0
#define SS_VINIT     0x81e4
#define SS_LINES     0x81e8 /* source lines 11:0, vertical filter 15 */
#define SS_XY        0x81f8 /* x + 1 26:16, y + 1 10:0 */
#define SS_WH        0x81fc /* width - 1 26:16, height 10:0 */

#define SS_ADDR2     0x8308

#define SREG(dev, a) ((dev)->streams[((a) - 0x8180) >> 2])

/* MM81CC: the LPB input buffer the select bits name (double buffering bit 4;
   triple bits 4:3, 00 = 0, 10 = 1, 01 = 2). */
static int
savage_lpb_sel_bits(uint32_t ctrl)
{
    if (!(ctrl & 0x80))
        return (ctrl >> 4) & 1;
    switch ((ctrl >> 3) & 3) {
        case 1:
            return 2;
        case 2:
            return 1;
        default:
            return 0;
    }
}

static const uint32_t savage_ss_addr_regs[3] = { SS_ADDR0, SS_ADDR1, SS_ADDR2 };

/* MM81CC: the secondary stream's buffer, 0-2 (MM81D0, 81D4, 8308). With the
   LPB, it is the buffer the LPB writes into or the one before it. */
static int
savage_ss_buffer_index(savage_t *dev)
{
    uint32_t              ctrl    = SREG(dev, SS_DBL_BUF);
    int                   lpb     = dev->lpb ? dev->lpb->sel : 0;
    int                   n;

    if (ctrl & 0x80) { /* triple buffering, bits 2:0 */
        if (ctrl & 4)
            n = (ctrl & 2) ? ((lpb + 2) % 3) : lpb;
        else
            n = (ctrl & 1) ? 2 : ((ctrl >> 1) & 1);
    } else { /* double buffering, bits 2:1 */
        switch ((ctrl >> 1) & 3) {
            case 1:
                n = 1;
                break;
            case 2:
                n = lpb & 1;
                break;
            case 3:
                n = (lpb & 1) ^ 1;
                break;
            default:
                n = 0;
                break;
        }
    }

    return n;
}


/* Beige (86Box PR 9505): the secondary stream registers that go through a
   shadow and reach the display at VSYNC (CR66 bit 5, MM8190-8308; the same
   for the Savage3D's). The rest (keys, colour
   adjustment, window position and size, MM81CC) act at once. */
static const uint16_t savage_ss_shadowed[] = {
    0x8190, 0x8198, 0x81a0, 0x81d0, 0x81d4, 0x81d8, 0x81e0, 0x81e4, 0x81e8,
    0x8208, 0x820c, 0x8218, 0x8304, 0x8308
};

#define SWREG(dev, a) ((dev)->ss_work[((a) - 0x8180) >> 2])

static int
savage_ss_is_shadowed(uint32_t addr)
{
    for (unsigned i = 0; i < (sizeof(savage_ss_shadowed) / sizeof(savage_ss_shadowed[0])); i++) {
        if (savage_ss_shadowed[i] == addr)
            return 1;
    }
    return 0;
}

/* VSYNC: the working registers take what was written, unless CR66 holds
   them for CR51 bit 7 (ERL). MM81A0's compose mode always moves on. */
static void
savage_streams_vsync(savage_t *dev)
{
    svga_t *svga = &dev->svga;

    if (dev->ss_dirty && (!(svga->crtc[0x66] & 0x20) || dev->erl_sec)) {
        for (unsigned i = 0; i < (sizeof(savage_ss_shadowed) / sizeof(savage_ss_shadowed[0])); i++)
            SWREG(dev, savage_ss_shadowed[i]) = SREG(dev, savage_ss_shadowed[i]);
        dev->ss_dirty = 0;
    } else
        SWREG(dev, SS_BLEND) = (SWREG(dev, SS_BLEND) & ~0x07000000) | (SREG(dev, SS_BLEND) & 0x07000000);

    if ((dev->chip >= SAVAGE_4) && dev->pri_dirty &&
        ((dev->chip == SAVAGE_2000) || !(svga->crtc[0x66] & 0x10) || dev->erl_pri)) {
        dev->pri_fb[0]  = SREG(dev, 0x81c0);
        dev->pri_fb[1]  = SREG(dev, 0x81c4);
        dev->pri_dirty  = 0;
        svga->fullchange = svga->monitor->mon_changeframecount;
        svga_recalctimings(svga);
    }

    /* ERL is a strobe for the one VSYNC after it. */
    dev->erl_pri = 0;
    dev->erl_sec = 0;
}

/* MM81CC: the secondary stream's buffer, from the working registers. */
static uint32_t
savage_ss_work_addr(savage_t *dev)
{
    return SWREG(dev, savage_ss_addr_regs[savage_ss_buffer_index(dev)]);
}

/* The Savage2000's secondary stream: other registers than the Savage4's at the same addresses, as
   S3's Windows 2000 driver and X.Org program them. */
#define S2K_SS_SRC_START 0x818c /* tiled: x 26:16, y 10:0 */
#define S2K_SS_CONTROL   0x8190 /* format 26:24, U first 27, tiled 4:2:0 28, tiled 29, shrink 2^n 18:16 */
#define S2K_SS_MATRIX0   0x8198 /* K1 8:0, K2 24:16 */
#define S2K_SS_MATRIX1   0x819c /* K3, K4 */
#define S2K_SS_HSCALE    0x81a0 /* source / destination in 16.16; flag 24 when shrinking */
#define S2K_SS_SRC_SIZE  0x81a8 /* width 27:16, height 11:0 */
#define S2K_SS_ADDR_Y    0x81d0
#define S2K_SS_ADDR_CB   0x81d4
#define S2K_SS_STRIDE    0x81d8 /* bytes 12:0 (tiled: tiles 9:4), chroma's 28:16 */
#define S2K_SS_MATRIX2   0x81e0 /* K5, K6 */
#define S2K_SS_MATRIX3   0x81e4 /* K7 8:0, offset 31:16 */
#define S2K_SS_VSCALE    0x81e8 /* 17:0 as the horizontal one; flag 18 on lines over 2 KB */
#define S2K_SS_ADDR_CR   0x81ec

static int
savage_sext9(uint32_t v)
{
    return (int) ((v & 0x1ff) ^ 0x100) - 0x100;
}

static void
savage2000_overlay_latch(savage_t *dev)
{
    uint32_t xy   = SREG(dev, SS_XY);
    uint32_t wh   = SREG(dev, SS_WH);
    uint32_t ctrl = SREG(dev, S2K_SS_CONTROL);
    uint32_t size = SREG(dev, S2K_SS_SRC_SIZE);
    uint32_t st   = SREG(dev, S2K_SS_STRIDE);
    uint32_t key  = SREG(dev, SS_CKEY_LOW);
    uint32_t vs   = SREG(dev, S2K_SS_VSCALE);
    int      hdm  = (ctrl >> 16) & 7;
    int      mode = 0;

    memset(&dev->ov, 0, sizeof(dev->ov));
    if (!(dev->svga.crtc[0x67] & 0x04))
        return;

    dev->ov.x     = (int) ((xy >> 16) & 0x7ff);
    dev->ov.y     = (int) (xy & 0x7ff);
    dev->ov.w     = (int) ((wh >> 16) & 0x7ff);
    dev->ov.h     = (int) (wh & 0x7ff);
    dev->ov.src_w = (int) ((size >> 16) & 0xfff);
    dev->ov.lines = (int) (size & 0xfff);
    dev->ov.fmt   = (ctrl >> 24) & 7;
    if ((dev->ov.fmt == 1) && (ctrl & 0x08000000))
        dev->ov.fmt = 0; /* UYVY, the Savage4's format 0 */
    dev->ov.hfilter     = 1;
    dev->ov.vfilter     = !(vs & 0x00040000);
    dev->ov.hstep       = (SREG(dev, S2K_SS_HSCALE) & 0xffffff) >> 1;
    dev->ov.vstep       = (vs & 0x3ffff) >> 1;
    dev->ov.base        = SREG(dev, S2K_SS_ADDR_Y) & dev->svga.vram_mask & ~7;
    dev->ov.cb          = SREG(dev, S2K_SS_ADDR_CB) & dev->svga.vram_mask & ~7;
    dev->ov.cr          = SREG(dev, S2K_SS_ADDR_CR) & dev->svga.vram_mask & ~7;
    dev->ov.stride      = st & 0x1fff;
    dev->ov.cbcr_stride = (st >> 16) & 0x1fff;
    if ((ctrl & 0x20000000) || ((ctrl & 0x10000000) && (dev->ov.fmt == 4))) {
        dev->ov.tiled    = 1;
        dev->ov.tile_bpp = (dev->ov.fmt == 7) ? 4 : 2;
        dev->ov.tile_w   = (st >> 4) & 0x3f;
        if (!dev->ov.tile_w)
            dev->ov.tile_w = 64;
        dev->ov.sx0 = (int) ((SREG(dev, S2K_SS_SRC_START) >> 16) & 0x7ff);
        dev->ov.sy0 = (int) (SREG(dev, S2K_SS_SRC_START) & 0x7ff);
    }

    /* MM8184 31:30: 1 the primary's colour key, 3 the secondary's own, else none. */
    if ((key >> 30) == 1)
        mode = 5;
    else if ((key >> 30) == 3)
        mode = 6;
    dev->ov.blend = ((uint32_t) mode << 24) | (8 << 2);

    dev->ov.k[1] = savage_sext9(SREG(dev, S2K_SS_MATRIX0));
    dev->ov.k[2] = savage_sext9(SREG(dev, S2K_SS_MATRIX0) >> 16);
    dev->ov.k[3] = savage_sext9(SREG(dev, S2K_SS_MATRIX1));
    dev->ov.k[4] = savage_sext9(SREG(dev, S2K_SS_MATRIX1) >> 16);
    dev->ov.k[5] = savage_sext9(SREG(dev, S2K_SS_MATRIX2));
    dev->ov.k[6] = savage_sext9(SREG(dev, S2K_SS_MATRIX2) >> 16);
    dev->ov.k[7] = savage_sext9(SREG(dev, S2K_SS_MATRIX3));
    dev->ov.k[0] = (int16_t) (SREG(dev, S2K_SS_MATRIX3) >> 16);

    if (!dev->ov.src_w)
        dev->ov.src_w = dev->ov.w;
    if (!dev->ov.lines)
        dev->ov.lines = 2048;
    if (!dev->ov.hstep)
        dev->ov.hstep = 0x8000;
    if (!dev->ov.vstep)
        dev->ov.vstep = 0x8000;
    if ((hdm >= 2) && (hdm <= 6))
        dev->ov.hstep <<= hdm;
}

/* Take the overlay registers for the frame about to be shown. */
static void
savage_overlay_latch(savage_t *dev)
{
    uint32_t xy   = SREG(dev, SS_XY);
    uint32_t wh   = SREG(dev, SS_WH);
    uint32_t ctrl = SWREG(dev, SS_CONTROL);

    if (dev->chip == SAVAGE_2000) {
        savage2000_overlay_latch(dev);
        return;
    }

    dev->ov.x       = (int) ((xy >> 16) & 0x7ff) - 1;
    dev->ov.y       = (int) (xy & 0x7ff) - 1;
    dev->ov.w       = (int) ((wh >> 16) & 0x7ff) + 1;
    dev->ov.h       = (int) (wh & 0x7ff);
    dev->ov.src_w   = ctrl & 0xfff;
    dev->ov.fmt     = (ctrl >> 24) & 7;
    dev->ov.hfilter = !!((ctrl >> 28) & 7) || (SREG(dev, SS_FIFO) & 1);
    dev->ov.lines   = SWREG(dev, SS_LINES) & 0xfff;
    dev->ov.vfilter = !!(SWREG(dev, SS_LINES) & 0x8000);
    dev->ov.hstep   = SWREG(dev, SS_HSCALE) & 0x1ffff;
    dev->ov.hinit   = 0;
    dev->ov.vstep   = SWREG(dev, SS_VSCALE) & 0x1ffff;
    dev->ov.vinit   = SWREG(dev, SS_VINIT) & 0x7fff;
    dev->ov.stride  = SWREG(dev, SS_STRIDE) & 0x1fff;
    dev->ov.base    = savage_ss_work_addr(dev) & dev->svga.vram_mask & ~7;
    dev->ov.blend   = SWREG(dev, SS_BLEND);
    dev->ov.loi     = 0;
    dev->ov.tiled   = 0;

    if (dev->chip >= SAVAGE_4) {
        /* 86Box PR 9505: MM8190 bit 31 luma-only interpolation,
           18:16 horizontal downscaling 2^n (n = 2-6) on top of MM8198's
           D.15 ratio (15:0) and initial value (30:16); MM81E0 a 5.15
           ratio; MM81E4 15:0 a signed S.15 initial value; MM81D8 bit 31
           tiled (bit 15 32 bpp, 29:24 the width in tiles); MM81F8 counts
           from the primary window's start (MM81F0). */
        uint32_t hs  = SWREG(dev, SS_HSCALE);
        int      hdm = (ctrl >> 16) & 7;
        uint32_t st  = SWREG(dev, SS_STRIDE);
        uint32_t ps  = SREG(dev, 0x81f0);

        dev->ov.loi   = !!(ctrl & 0x80000000);
        dev->ov.hstep = hs & 0xffff;
        dev->ov.hinit = (hs >> 16) & 0x7fff;
        if ((hdm >= 2) && (hdm <= 6)) {
            dev->ov.hstep = dev->ov.hstep ? (dev->ov.hstep << hdm) : (0x8000u << hdm);
            dev->ov.hinit <<= hdm;
        }
        dev->ov.vstep = SWREG(dev, SS_VSCALE) & 0xfffff;
        dev->ov.vinit = (uint32_t) (int32_t) (int16_t) (SWREG(dev, SS_VINIT) & 0xffff);
        dev->ov.lines = SWREG(dev, SS_LINES) & 0x7ff;
        if (st & 0x80000000) {
            dev->ov.tiled    = 1;
            dev->ov.tile_bpp = (st & 0x8000) ? 4 : 2;
            dev->ov.tile_w   = (st >> 24) & 0x3f;
            if (!dev->ov.tile_w)
                dev->ov.tile_w = ((st & 0x1fff) + 0x7f) >> 7;
            if (!dev->ov.tile_w)
                dev->ov.tile_w = 1;
        }
        dev->ov.cb          = SWREG(dev, 0x8208) & dev->svga.vram_mask & ~7;
        dev->ov.cr          = SWREG(dev, 0x820c) & dev->svga.vram_mask & ~7;
        dev->ov.cbcr_stride = SWREG(dev, 0x8218) & 0x1fff;
        if (!dev->ov.cbcr_stride)
            dev->ov.cbcr_stride = dev->ov.stride >> 1;
        if (((dev->svga.crtc[0x67] & 0x0c) == 0x0c) && ps) {
            dev->ov.x = (int) ((xy >> 16) & 0x7ff) - (int) ((ps >> 16) & 0x7ff);
            dev->ov.y = (int) (xy & 0x7ff) - (int) (ps & 0x7ff);
        }
    }

    if (!dev->ov.src_w)
        dev->ov.src_w = dev->ov.w;
    if (!dev->ov.lines)
        dev->ov.lines = 2048;
    if (!dev->ov.hstep)
        dev->ov.hstep = 0x8000;
    if (!dev->ov.vstep)
        dev->ov.vstep = 0x8000;
}

static inline int
savage_clamp8(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

static inline uint8_t
savage_ov_byte(savage_t *dev, uint32_t addr)
{
    return dev->svga.vram[addr & dev->svga.vram_mask];
}

/* One source pixel's components before conversion: Y/U/V or R/G/B, and the
   KRGB-16 key bit. */
typedef struct savage_ovpx_t {
    int c[3];
    int yuv;
    int kbit;
} savage_ovpx_t;

/* Byte xb of source line sl: linear, or (Savage4, MM81D8 bit 31; Savage2000,
   MM8190 bits 29:28) in the tiles the primary stream uses. */
static inline uint8_t
savage_ov_rd(savage_t *dev, int sl, uint32_t xb)
{
    if (dev->ov.tiled)
        return savage_ov_byte(dev, savage_dev_tiled_addr(dev, dev->ov.base, dev->ov.tile_w, xb, sl, dev->ov.tile_bpp));
    return savage_ov_byte(dev, dev->ov.base + (uint32_t) sl * dev->ov.stride + xb);
}

/* Pixel x of source line sl. Formats, Savage3D: 0 YVYU,
   1 YUY2 (CCIR 601 levels), 2 YUY2 (full range), 3 RGB 1555, 4 Y211, 5 RGB
   565, 6 RGB 888, 7 XRGB 8888. The Savage4 (86Box PR 9505): 0 is
   CbYCrY (UYVY) and 4 YCbCr 4:2:0 planar, Y here and Cb/Cr at MM8208/820C
   with the stride MM8218. */
static void
savage_ov_fetch(savage_t *dev, int sl, int x, savage_ovpx_t *px)
{
    uint32_t c;
    int      s4 = (dev->chip >= SAVAGE_4);

    sl += dev->ov.sy0;
    x += dev->ov.sx0;
    px->yuv  = 0;
    px->kbit = 1;
    switch (dev->ov.fmt) {
        case 3:
            c        = savage_ov_rd(dev, sl, x * 2) | (savage_ov_rd(dev, sl, x * 2 + 1) << 8);
            px->c[0] = (c >> 10) & 0x1f;
            px->c[1] = (c >> 5) & 0x1f;
            px->c[2] = c & 0x1f;
            px->c[0] = (px->c[0] << 3) | (px->c[0] >> 2);
            px->c[1] = (px->c[1] << 3) | (px->c[1] >> 2);
            px->c[2] = (px->c[2] << 3) | (px->c[2] >> 2);
            px->kbit = (c >> 15) & 1;
            return;
        case 5:
            c        = savage_ov_rd(dev, sl, x * 2) | (savage_ov_rd(dev, sl, x * 2 + 1) << 8);
            px->c[0] = (c >> 11) & 0x1f;
            px->c[1] = (c >> 5) & 0x3f;
            px->c[2] = c & 0x1f;
            px->c[0] = (px->c[0] << 3) | (px->c[0] >> 2);
            px->c[1] = (px->c[1] << 2) | (px->c[1] >> 4);
            px->c[2] = (px->c[2] << 3) | (px->c[2] >> 2);
            return;
        case 6:
            px->c[2] = savage_ov_rd(dev, sl, x * 3);
            px->c[1] = savage_ov_rd(dev, sl, x * 3 + 1);
            px->c[0] = savage_ov_rd(dev, sl, x * 3 + 2);
            return;
        case 7:
            px->c[2] = savage_ov_rd(dev, sl, x * 4);
            px->c[1] = savage_ov_rd(dev, sl, x * 4 + 1);
            px->c[0] = savage_ov_rd(dev, sl, x * 4 + 2);
            return;
        case 4:
            px->yuv = 1;
            if (s4) { /* 4:2:0 planar */
                uint32_t co = (uint32_t) (sl >> 1) * dev->ov.cbcr_stride + (uint32_t) (x >> 1);

                px->c[0] = savage_ov_rd(dev, sl, x);
                if (dev->ov.tiled && (dev->chip == SAVAGE_2000)) {
                    /* The chroma planes in tiles too, half as many a row (not seen in use). */
                    int tiles = (dev->ov.tile_w + 1) >> 1;

                    px->c[1] = savage_ov_byte(dev, savage2000_tiled_addr(dev->ov.cb, tiles, x >> 1, sl >> 1, 2));
                    px->c[2] = savage_ov_byte(dev, savage2000_tiled_addr(dev->ov.cr, tiles, x >> 1, sl >> 1, 2));
                    return;
                }
                px->c[1] = savage_ov_byte(dev, dev->ov.cb + co);
                px->c[2] = savage_ov_byte(dev, dev->ov.cr + co);
            } else { /* Y211: Y0 U Y2 V for four pixels */
                uint32_t xb = (x >> 2) << 2;

                px->c[0] = savage_ov_rd(dev, sl, xb + ((x & 2) ? 2 : 0));
                px->c[1] = savage_ov_rd(dev, sl, xb + 1);
                px->c[2] = savage_ov_rd(dev, sl, xb + 3);
            }
            return;
        case 0:
            px->yuv = 1;
            if (s4) { /* U Y0 V Y1 */
                uint32_t xb = (x >> 1) << 2;

                px->c[0] = savage_ov_rd(dev, sl, xb + ((x & 1) ? 3 : 1));
                px->c[1] = savage_ov_rd(dev, sl, xb);
                px->c[2] = savage_ov_rd(dev, sl, xb + 2);
            } else { /* Y0 V Y1 U */
                uint32_t xb = (x >> 1) << 2;

                px->c[0] = savage_ov_rd(dev, sl, xb + ((x & 1) << 1));
                px->c[2] = savage_ov_rd(dev, sl, xb + 1);
                px->c[1] = savage_ov_rd(dev, sl, xb + 3);
            }
            return;
        default: /* Y0 U Y1 V */
            {
                uint32_t xb = (x >> 1) << 2;

                px->yuv  = 1;
                px->c[0] = savage_ov_rd(dev, sl, xb + ((x & 1) << 1));
                px->c[1] = savage_ov_rd(dev, sl, xb + 1);
                px->c[2] = savage_ov_rd(dev, sl, xb + 3);
            }
            return;
    }
}

/* Source line sl where the packed 4:2:2 formats can be read straight from memory (y, u and v: their bytes in each
   four), or NULL: another format, a tiled source or a line past the end of memory. */
static const uint8_t *
savage_ov_packed(savage_t *dev, int sl, int *y, int *u, int *v)
{
    uint64_t a = dev->ov.base + (uint64_t) (sl + dev->ov.sy0) * dev->ov.stride;

    if (dev->ov.tiled || (sl < 0) || (dev->ov.fmt > 2) || ((a + (uint64_t) (dev->ov.src_w + dev->ov.sx0) * 2 + 4) > dev->svga.vram_mask))
        return NULL;
    if (dev->ov.fmt) { /* Y0 U Y1 V */
        *y = 0;
        *u = 1;
        *v = 3;
    } else if (dev->chip >= SAVAGE_4) { /* U Y0 V Y1 */
        *y = 1;
        *u = 0;
        *v = 2;
    } else { /* Y0 V Y1 U */
        *y = 0;
        *u = 3;
        *v = 1;
    }
    return &dev->svga.vram[a];
}

/* Interpolate two source pixels' components, f/256 of the way to b; with
   luma-only interpolation (MM8190 bit 31) U and V stay a's. */
static inline void
savage_ov_lerp(savage_ovpx_t *a, const savage_ovpx_t *b, int f, int loi)
{
    for (int i = 0; i < 3; i++) {
        if (loi && a->yuv && i)
            break;
        a->c[i] = (a->c[i] * (256 - f) + b->c[i] * f) >> 8;
    }
}

/* A source pixel as RGB888. *key gets what a source key compares: Y/U/V
   for the YUV formats (after the colour adjustment), else R/G/B. */
static uint32_t
savage_ov_convert(savage_t *dev, const savage_ovpx_t *px, uint32_t *key)
{
    uint32_t adj = SREG(dev, SS_COLOR_ADJ);
    int      y, u, v, r, g, b;

    if (!px->yuv) {
        uint32_t c = (px->c[0] << 16) | (px->c[1] << 8) | px->c[2];

        *key = c;
        return c;
    }
    y = px->c[0];
    u = px->c[1];
    v = px->c[2];

    /* The Savage2000 has the whole matrix in registers: K1, K4, K5 and the offset in 1/128, K2, K3,
       K6 and K7 in 1/64. */
    if (dev->chip == SAVAGE_2000) {
        const int *k = dev->ov.k;

        *key = (y << 16) | (u << 8) | v;
        u -= 128;
        v -= 128;
        y = y * k[1] + k[0] + 64;
        r = (y + ((k[2] * v + k[3] * u) << 1)) >> 7;
        g = (y + k[4] * v + k[5] * u) >> 7;
        b = (y + ((k[6] * v + k[7] * u) << 1)) >> 7;
        return (savage_clamp8(r) << 16) | (savage_clamp8(g) << 8) | savage_clamp8(b);
    }

    /* Colour adjustment (MM819C): Y' = Y * contrast + brightness; U/V
       rotated and scaled by the hue/saturation factors (8 = unity). */
    if (adj & 0x8000)
        y = savage_clamp8(((y * (int) ((adj >> 8) & 0x1f)) >> 4) + (int8_t) (adj & 0xff));
    if (adj & 0x80000000) {
        int f1 = (int) ((adj >> 16) & 0x1f);
        int f2 = (int) ((adj >> 24) & 0x1f);
        int du = u - 128;
        int dv = v - 128;

        if (f1 >= 16)
            f1 -= 32;
        if (f2 >= 16)
            f2 -= 32;
        u = savage_clamp8(128 + ((f1 * du - f2 * dv) >> 3));
        v = savage_clamp8(128 + ((f2 * du + f1 * dv) >> 3));
    }
    *key = (y << 16) | (u << 8) | v;

    u -= 128;
    v -= 128;
    if (dev->ov.fmt == 2) {
        r = y + ((359 * v) >> 8);
        g = y - ((88 * u + 183 * v) >> 8);
        b = y + ((454 * u) >> 8);
    } else {
        y = 298 * (y - 16);
        r = (y + 409 * v + 128) >> 8;
        g = (y - 100 * u - 208 * v + 128) >> 8;
        b = (y + 516 * u + 128) >> 8;
    }

    return (savage_clamp8(r) << 16) | (savage_clamp8(g) << 8) | savage_clamp8(b);
}

static inline uint32_t
savage_lerp_rgb(uint32_t a, uint32_t b, int f)
{
    uint32_t out = 0;

    for (int sh = 0; sh < 24; sh += 8)
        out |= ((((a >> sh) & 0xff) * (256 - f) + ((b >> sh) & 0xff) * f) >> 8) << sh;

    return out;
}

/* A key compare on the top bits (CKEY_LOW 26:24: 0 compares bit 7 only, 7
   all eight) of each component, against the range CKEY_LOW..CKEY_HI (just
   CKEY_LOW when the upper bound is below it). A YUV source's chroma key
   compares whole bytes: the driver leaves the bit count at 0 for those. */
static int
savage_key_match(uint32_t c, uint32_t lo, uint32_t hi, int whole)
{
    uint8_t mask = whole ? 0xff : (uint8_t) (0xff << (7 - ((lo >> 24) & 7)));

    for (int sh = 0; sh < 24; sh += 8) {
        uint8_t cv = ((c >> sh) & 0xff) & mask;
        uint8_t l  = ((lo >> sh) & 0xff) & mask;
        uint8_t h  = ((hi >> sh) & 0xff) & mask;

        if (h < l)
            h = l;
        if ((cv < l) || (cv > h))
            return 0;
    }

    return 1;
}

static void savage_render_streams(svga_t *svga);

/* The new core: where the primary stream's pixel x of the line being composed is. */
static uint32_t
savage_core_raw_addr(const savage_t *dev, int x, int bpp)
{
    if (dev->core_tiled)
        return savage_dev_tiled_addr(dev, dev->core_base, dev->disp_tiles ? dev->disp_tiles : 1, (uint32_t) x * bpp, (uint32_t) dev->core_y, bpp);
    return dev->core_lin + (uint32_t) x * bpp;
}

/* The primary stream's own bits at screen pixel x of the line being drawn
   (for keys on the index or the KRGB key bit, and 4-bit alpha). */
static uint32_t
savage_primary_raw(savage_t *dev, int x)
{
    svga_t  *svga = &dev->svga;
    int      bpp  = (svga->bpp == 15) ? 2 : ((svga->bpp + 7) >> 3);
    uint32_t a;

    if (dev->core)
        a = savage_core_raw_addr(dev, x, bpp);
    else if ((svga->render == savage_render_streams) &&
        ((dev->primary_render == savage_render_tiled_16bpp) || (dev->primary_render == savage_render_tiled_32bpp))) {
        uint32_t pitch = svga->rowoffset << 3;
        int      y     = pitch ? (int) (((svga->memaddr_backup - dev->disp_row0) & svga->vram_display_mask) / pitch) : 0;

        a = savage_dev_tiled_addr(dev, dev->disp_base, dev->disp_tiles ? dev->disp_tiles : 1, (uint32_t) x * bpp, y, bpp);
    } else
        a = svga->memaddr_backup + (uint32_t) x * bpp;
    a &= svga->vram_mask;

    switch (bpp) {
        case 1:
            return svga->vram[a];
        case 2:
            return svga->vram[a] | (svga->vram[(a + 1) & svga->vram_mask] << 8);
        case 3:
            return svga->vram[a] | (svga->vram[(a + 1) & svga->vram_mask] << 8) |
                   (svga->vram[(a + 2) & svga->vram_mask] << 16);
        default:
            return *(uint32_t *) &svga->vram[a & ~3];
    }
}

/* Compose the secondary stream into the screen line just drawn. Blend
   control 26:24: 0 secondary on primary, 1 primary on secondary, 2 dissolve
   (Kp/8 primary, the rest secondary), 3 fade (Kp/8 primary + Ks/8
   secondary), 4 alpha blending (the Savage4's 4-bit alpha primary format;
   else a dissolve), 5 secondary where the primary matches the key, 6
   secondary except where it matches the key, 7 reserved (no overlay). The
   Savage4's Kp/Ks are 3 bits (12:10, 4:2). Its MM8184 bit 28 (KC) 0 keys on
   a KRGB-16 stream's key bit. MM8184 bit 29 (CKI) keys on an 8 bpp primary's
   index on both (S3's Win98 drivers set it). */
static void
savage_overlay_compose(savage_t *dev, uint32_t *p, int displine, int hdisp)
{
    svga_t  *svga  = &dev->svga;
    int      row   = displine - dev->ov.y;
    uint32_t blend = dev->ov.blend;
    int      s4    = (dev->chip >= SAVAGE_4);
    int      mode  = (blend >> 24) & 7;
    int      kmask = s4 ? 7 : 0xf;
    int      kp    = MIN((blend >> 10) & kmask, 8);
    int      ks    = MIN((blend >> 2) & kmask, 8);
    uint32_t lo    = SREG(dev, SS_CKEY_LOW);
    uint32_t hi    = SREG(dev, SS_CKEY_HI);
    int      s2k   = (dev->chip == SAVAGE_2000);
    int      kc    = !s4 || s2k || (lo & 0x10000000);
    /* The Savage2000's drivers write either an 8 bpp key's index or its colour, with no flag. */
    int      cki   = (s2k ? !(lo & 0xffff00) : !!(lo & 0x20000000)) && (svga->bpp == 8);
    int      pri4a = s4 && !s2k && ((SREG(dev, 0x8180) & 0x07000000) == 0x01000000) && (svga->bpp == 32);
    uint32_t pmask = 0xffffff;
    int64_t  fy;
    int      sl, vf, x0, x1;
    int      oy = 0, ou = 0, ov = 0;

    const uint8_t *line[2];

    if ((row < 0) || (row >= dev->ov.h) || (mode == 1) || (mode == 7) || (dev->ov.x >= hdisp))
        return;

    fy = (s4 ? (int64_t) (int32_t) dev->ov.vinit : (int64_t) dev->ov.vinit) + (int64_t) row * dev->ov.vstep;
    if (fy < 0)
        fy = 0;
    sl = (int) (fy >> 15);
    vf = dev->ov.vfilter ? (int) ((fy >> 7) & 0xff) : 0;
    if (sl >= (dev->ov.lines - 1)) {
        sl = dev->ov.lines - 1;
        vf = 0;
    }

    /* The key compares the primary pixel's own bits, not the screen's
       expansion of them: the driver gives 565 magenta as F800F8. */
    if (svga->bpp == 15)
        pmask = 0xf8f8f8;
    else if (svga->bpp == 16)
        pmask = 0xf8fcf8;
    else if ((svga->bpp == 8) && !(svga->seqregs[0x1b] & 0x10))
        pmask = 0xfcfcfc;

    x0 = MAX(dev->ov.x, 0);
    x1 = MIN(dev->ov.x + dev->ov.w, hdisp);
    line[0] = savage_ov_packed(dev, sl, &oy, &ou, &ov);
    line[1] = vf ? savage_ov_packed(dev, sl + 1, &oy, &ou, &ov) : NULL;

#define OV_FETCH(l, sx, px)                                           \
    do {                                                              \
        if (line[l]) {                                                \
            const uint8_t *b = &line[l][(((sx) + dev->ov.sx0) & ~1) * 2]; \
                                                                      \
            (px).c[0] = b[oy + ((((sx) + dev->ov.sx0) & 1) << 1)];    \
            (px).c[1] = b[ou];                                        \
            (px).c[2] = b[ov];                                        \
            (px).yuv  = 1;                                            \
            (px).kbit = 1;                                            \
        } else                                                        \
            savage_ov_fetch(dev, sl + (l), sx, &(px));                \
    } while (0)

    for (int x = x0; x < x1; x++) {
        uint32_t      fx = dev->ov.hinit + (uint32_t) (x - dev->ov.x) * dev->ov.hstep;
        int           sx = (int) (fx >> 15);
        int           hf = dev->ov.hfilter ? (int) ((fx >> 7) & 0xff) : 0;
        uint32_t      key = 0, dummy, s, pc = p[x] & 0xffffff;
        savage_ovpx_t px, kpx, q;

        if (sx >= (dev->ov.src_w - 1)) {
            sx = dev->ov.src_w - 1;
            hf = 0;
        }

        OV_FETCH(0, sx, px);
        kpx = px;
        if (hf) {
            OV_FETCH(0, sx + 1, q);
            savage_ov_lerp(&px, &q, hf, 0);
        }
        if (vf) {
            savage_ovpx_t q1;

            OV_FETCH(1, sx, q1);
            if (hf) {
                OV_FETCH(1, sx + 1, q);
                savage_ov_lerp(&q1, &q, hf, 0);
            }
            savage_ov_lerp(&px, &q1, vf, dev->ov.loi);
        }
        s = savage_ov_convert(dev, &px, &dummy);

        switch (mode) {
            case 4:
                if (pri4a) {
                    int      a   = (int) ((savage_primary_raw(dev, x) >> 28) & 0xf);
                    uint32_t out = 0;

                    for (int sh = 0; sh < 24; sh += 8)
                        out |= (uint32_t) ((((pc >> sh) & 0xff) * a + ((s >> sh) & 0xff) * (15 - a) + 7) / 15) << sh;
                    s = out;
                    break;
                }
                /* fall through */
            case 2:
            case 3:
                {
                    int      ws  = (mode == 3) ? ks : (8 - kp);
                    uint32_t out = 0;

                    for (int sh = 0; sh < 24; sh += 8)
                        out |= (uint32_t) MIN((((pc >> sh) & 0xff) * kp + ((s >> sh) & 0xff) * ws) >> 3, 255) << sh;
                    s = out;
                }
                break;
            case 5:
                if (!kc && (svga->bpp == 15)) {
                    if (savage_primary_raw(dev, x) & 0x8000)
                        continue;
                } else if (cki) {
                    if ((savage_primary_raw(dev, x) & 0xff) != (lo & 0xff))
                        continue;
                } else if (!savage_key_match(pc & pmask, lo, (s4 && !s2k) ? lo : hi, 0))
                    continue; /* the Savage4's colour key is MM8184 alone */
                break;
            case 6:
                if (!kc && (dev->ov.fmt == 3)) {
                    if (!kpx.kbit)
                        continue;
                    break;
                }
                /* A YUV source keys on the range MM8184..MM8194; on the
                   Savage4 an RGB one on the colour MM8184. */
                savage_ov_convert(dev, &kpx, &key);
                if (savage_key_match(key, lo, (s4 && !s2k && !kpx.yuv) ? lo : hi, kpx.yuv))
                    continue;
                break;
            default:
                break;
        }

        p[x] = s;
    }
#undef OV_FETCH
}

/* The old code: the secondary stream over the screen line just drawn. */
static void
savage_overlay_line(savage_t *dev)
{
    svga_t *svga = &dev->svga;

    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;
    savage_overlay_compose(dev, &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add],
                           svga->displine, svga->hdisp);
}

/* The primary stream's renderer, then the secondary stream over it. While
   an overlay is up every line is redrawn, so that keying always looks at
   the primary stream rather than last frame's mix. */
static void
savage_render_streams(svga_t *svga)
{
    savage_t *dev = (savage_t *) svga->priv;

    if (svga->displine == 0) {
        savage_overlay_latch(dev);
        if ((dev->ov.h > 0) && (dev->ov.x < svga->hdisp) && (dev->ov.y < svga->dispend))
            svga->fullchange = svga->monitor->mon_changeframecount;
    }

    dev->primary_render(svga);

    /* The line renderers work in blocks of 8 pixels and so draw a few past
       the display width; where the right border does not reach, those would
       show the start of the next line. They are border. */
    if (((svga->displine + svga->y_add) >= 0) && (svga->monitor->target_buffer != NULL) &&
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] != NULL)) {
        uint32_t *p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add + svga->hdisp];

        for (int x = 0; x < (svga->scrollcache + 8); x++)
            p[x] = svga->overscan_color;
    }

    if (dev->ov.h > 0)
        savage_overlay_line(dev);
}

/* ------------------------------------------------------------------------ */
/* Interrupts                                                               */
/* ------------------------------------------------------------------------ */

/* MM8504: S3's mini-VDD enables bit 8 for DirectDraw's vertical
   sync interrupt, with CR32 bit 4 as the master enable, reads status bit 0
   and acknowledges by writing the status bits back. Nothing for the GX3
   uses the ViRGE's other sources there (the BCI reports through 48C00).
   The Savage3D's LPB interrupts (MMFF08, status and masks) show as bit 7
   and raise INTA by themselves. */
#define SUBSYS_VSY 0x01
#define SUBSYS_LPB 0x80

static int
savage_lpb_irq(const savage_t *dev)
{
    return dev->lpb && (dev->lpb->regs[LPB_INTR] & (dev->lpb->regs[LPB_INTR] >> 16) & LPBI_STATUS);
}

static void
s3_savage_update_irq(savage_t *dev)
{
    if ((dev->svga.crtc[0x32] & 0x10) && ((dev->subsys_stat & dev->subsys_cntl) || savage_lpb_irq(dev) || (dev->core && dev->core_vint)))
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

static void     savage_bci_drain(savage_t *dev);
static void     savage2000_flip_taken(savage_t *dev);
static uint32_t savage_primary_start(savage_t *dev);

static void
s3_savage_vblank_start(svga_t *svga)
{
    savage_t *dev = (savage_t *) svga->priv;

    /* the frame's triangles land before the next frame is shown */
    if (dev->chip != SAVAGE_2000)
        savage_gpu_sync(dev);
    dev->vretrace_count++;
    savage_streams_vsync(dev);
    savage2000_rt_show(dev);
    savage2000_flip_taken(dev);
    if ((dev->chip == SAVAGE_2000) && dev->bci_stall) { /* a flip held behind this one */
        dev->bci_stall = 0;
        savage_bci_drain(dev);
    }
    dev->subsys_stat |= SUBSYS_VSY;
    s3_savage_update_irq(dev);

    if (dev->chip == SAVAGE_3D) {
        /* The display is past its last line: a wait for a line ends. Then
           the next frame takes the primary stream's start (a page flip),
           and a wait for line 0 ends. */
        if (dev->bci_stall > 1) {
            dev->bci_stall = 0;
            savage_bci_drain(dev);
        }
        dev->disp_base    = savage_primary_start(dev);
        dev->flip_pending = 0;
        if (dev->bci_stall == 1) {
            dev->bci_stall = 0;
            savage_bci_drain(dev);
        }
    }

    /* The core latches the frame's start at the vertical retrace, after this: the flip the
       frame takes (the old code's disp_base). */
    if (dev->core && dev->core_fb)
        ((vgacore_t *) svga->vgacore)->ext.fb_start = savage_primary_start(dev);
}

/* ------------------------------------------------------------------------ */
/* Savage3D Local Peripheral Bus                                            */
/* ------------------------------------------------------------------------ */


static uint32_t
savage_lpb_buffer(const savage_lpb_t *lpb)
{
    static const int reg[3] = { LPB_FB0, LPB_FB1, LPB_FB2 };

    return lpb->regs[reg[lpb->sel]] & 0x7ffff8;
}

/* MM81CC written: the LPB input buffer select takes effect now, or at the
   next frame end (LSL, bit 5). */
static void
savage_lpb_select(savage_t *dev, uint32_t ctrl)
{
    if (!dev->lpb)
        return;
    if (ctrl & 0x20)
        dev->lpb->sel_pending = 1;
    else {
        dev->lpb->sel         = savage_lpb_sel_bits(ctrl);
        dev->lpb->sel_pending = 0;
    }
}

/* A frame is in the frame buffer: a pending select is taken, or with LST
   (bit 6) the select moves on to the next buffer, in MM81CC too. */
static void
savage_lpb_frame_done(savage_t *dev)
{
    savage_lpb_t *lpb  = dev->lpb;
    uint32_t     *ctrl = &SREG(dev, SS_DBL_BUF);

    if (lpb->sel_pending)
        lpb->sel_pending = 0;
    else if ((*ctrl & 0x40) && (!(*ctrl & 0x80) || (*ctrl & 0x20))) {
        if (*ctrl & 0x80) {
            static const uint32_t bits[3] = { 0x00, 0x10, 0x08 };

            *ctrl = (*ctrl & ~0x18) | bits[(lpb->sel + 1) % 3];
        } else
            *ctrl ^= 0x10;
    }
    lpb->sel = savage_lpb_sel_bits(*ctrl);
    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
}

/* One byte to the frame buffer. */
static inline void
savage_lpb_put(savage_t *dev, uint32_t addr, uint8_t val)
{
    savage_gpu_sync(dev);
    addr &= dev->svga.vram_mask;
    dev->svga.vram[addr]               = val;
    dev->svga.changedvram[addr >> 12] = dev->svga.monitor->mon_changeframecount;
}

/* The U (odd = 0) or V (odd = 1) of pixel x's pair in a YUYV line. */
static inline uint8_t
savage_lpb_chroma(const uint8_t *src, int bytes, int x, int odd)
{
    int i = ((x & ~1) << 1) + (odd ? 3 : 1);

    return (i < bytes) ? src[i] : 0x80;
}

/* Decimate one input line (YUYV, bytes of it from src) into lpb->line in
   the order the LPB receives it; the byte count. Display fields go through the horizontal
   mask (MMFF2C, per byte, or per Y with CHD), the bilinear/quadlinear
   decimator (HDT) or the video scaling engine (EVD, Ws/Wd 4.12 in hscale,
   Wd in dst_w). */
static int
savage_lpb_decimate(savage_lpb_t *lpb, const uint8_t *src, int bytes, uint32_t hscale, int dst_w)
{
    uint32_t mode = lpb->regs[LPB_MODE];
    uint8_t *out  = lpb->line;
    int      n    = 0;
    int      pix  = bytes >> 1;

    if ((mode & (LPBM_EVD | LPBM_HDT)) && (pix >= 2)) {
        double step, pos = 0.0;
        int    w;

        if (mode & LPBM_EVD) {
            step = (double) (hscale & 0xffff) / 4096.0;
            w    = dst_w;
        } else {
            uint32_t b2 = lpb->regs[LPB_BILIN2];

            step = (double) ((b2 >> 12) & 0xfff) + (double) (b2 & 0xfff) / 4096.0;
            if (lpb->regs[LPB_BILIN3] & 0x80000000)
                step *= 2.0; /* quadlinear: the factor is (Ws/Wd)/2 */
            pos = (double) (lpb->regs[LPB_BILIN3] & 0xfff) / 4096.0;
            w   = (lpb->regs[LPB_BILIN1] >> 12) & 0xfff;
        }
        if (step <= 0.0)
            step = 1.0;
        w &= ~1;
        for (int x = 0; (x < w) && (n < (int) sizeof(lpb->line) - 1); x++, pos += step) {
            int   sx = (int) pos;
            float f  = (float) (pos - sx);
            int   p0, p1, y;

            if (sx >= pix - 1) {
                sx = pix - 1;
                f  = 0.0f;
            }
            p0 = sx;
            p1 = MIN(sx + 1, pix - 1);
            y  = (int) (src[p0 << 1] * (1.0f - f) + src[p1 << 1] * f + 0.5f);
            /* Y, then the U (even pixels) or V (odd) of the source pair. */
            out[n++] = y;
            out[n++] = savage_lpb_chroma(src, bytes, p0, x & 1);
        }
        return n;
    }

    if (mode & LPBM_CHD) {
        /* A bit per Y of each 32: kept Y's are paired, each pair taking the
           U and V of its first Y. */
        uint32_t mask = lpb->regs[LPB_HMASK];
        int      kept = 0, first = 0;

        for (int x = 0; (x < pix) && (n < (int) sizeof(lpb->line) - 1); x++) {
            if ((mask >> (x & 31)) & 1)
                continue;
            if (!(kept & 1))
                first = x;
            out[n++] = src[x << 1];
            out[n++] = savage_lpb_chroma(src, bytes, first, kept & 1);
            kept++;
        }
        return n;
    }

    for (int b = 0; (b < bytes) && (n < (int) sizeof(lpb->line)); b++) {
        if (!((lpb->regs[LPB_HMASK] >> (b & 31)) & 1))
            out[n++] = src[b];
    }
    return n;
}

/* The decimated line as it goes to memory, into lpb->out: mirrored (VDM:
   pixel pairs in reverse order, each pair's Y's swapped), then the bytes of
   each pair swapped unless the input is Y-first (CBS). */
static int
savage_lpb_order(savage_lpb_t *lpb, int n)
{
    uint32_t mode = lpb->regs[LPB_MODE];

    if (mode & LPBM_VDM) {
        n &= ~3;
        for (int g = 0; g < n; g += 4) {
            const uint8_t *s = &lpb->line[g];
            uint8_t       *d = &lpb->out[n - 4 - g];

            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
            d[3] = s[3];
        }
    } else
        memcpy(lpb->out, lpb->line, n);

    if (!(mode & LPBM_CBS)) {
        for (int i = 0; i + 1 < n; i += 2) {
            uint8_t t      = lpb->out[i];
            lpb->out[i]     = lpb->out[i + 1];
            lpb->out[i + 1] = t;
        }
    }

    return n;
}

/* A field of the video input: the display field into the LPB buffer (with
   reinterlacing, field 1 on the lines between field 0's), the capture field
   into the capture ring at MMFF60-FF68 (EB0 at its midpoint, EB1 at its end).
   The window (MMFF24) starts at the offsets (MMFF28) into the picture;
   lines are dropped by the vertical mask (MMFF30, MMFF3C for the capture
   field), or with the scaling engine (EVD) taken Hs/Hd apart, Hd of them. */
static void
savage_lpb_field(savage_t *dev, int capture, int field)
{
    savage_lpb_t *lpb     = dev->lpb;
    uint32_t      mode    = lpb->regs[LPB_MODE];
    uint32_t      win     = lpb->regs[LPB_WINDOW];
    uint32_t      offs    = lpb->regs[LPB_OFFSETS];
    int           bytes   = (int) (win & 0xfff) + 1;
    int           height  = (int) ((win >> 16) & 0xfff) + 1;
    int           hoff    = (int) (offs & 0xfff);
    int           voff    = (int) ((offs >> 16) & 0xfff);
    int           lines   = vinput_field_lines(lpb->vin);
    int           linelen = vinput_width(lpb->vin) * 2;
    uint32_t      vmask   = lpb->regs[capture ? LPB_CAP_VMASK : LPB_VMASK];
    uint32_t      dim     = lpb->regs[capture ? LPB_CAP_DIM : LPB_DSP_DIM];
    uint32_t      hscale  = lpb->regs[capture ? LPB_CAP_HSCL : LPB_DSP_HSCL];
    uint32_t      vscale  = lpb->regs[capture ? LPB_CAP_VSCL : LPB_DSP_VSCL];
    int           dst_w   = (int) (dim & 0x7ff) + 1;
    int           evd     = !!(mode & LPBM_EVD);
    int           total   = evd ? ((int) ((dim >> 16) & 0x7ff) + 1) : height;
    double        vstep   = evd ? ((double) (vscale & (capture ? 0x7fff : 0xffff)) / (capture ? 2048.0 : 4096.0)) : 1.0;
    uint32_t      stride  = lpb->regs[LPB_STRIDE] & 0xfff;
    uint32_t      beg     = lpb->regs[LPB_CAP_START] & 0x7ffff8;
    uint32_t      mid     = lpb->regs[LPB_CAP_MID] & 0x7ffff8;
    uint32_t      end     = lpb->regs[LPB_CAP_END] & 0x7ffff8;
    uint32_t      addr;
    int           written = 0;

    if (voff)
        voff--; /* the HSYNCs from VSYNC to the first line: at least 1 */
    if (hoff + bytes > linelen)
        bytes = linelen - hoff;
    if ((bytes <= 0) || (vstep <= 0.0))
        return;

    if (capture)
        addr = lpb->cap_ptr;
    else {
        addr = savage_lpb_buffer(lpb);
        if (mode & LPBM_RIE) {
            if (field)
                addr += stride;
            stride <<= 1;
        }
    }

    for (int i = 0; i < total; i++) {
        int l = voff + (evd ? (int) (i * vstep) : i);
        int n;

        if (l >= lines)
            break;
        if (!evd && ((vmask >> (i & 31)) & 1))
            continue; /* the mask counts from the first line */

        n = savage_lpb_decimate(lpb, vinput_line(lpb->vin, l) + hoff, bytes, hscale, dst_w);
        n = savage_lpb_order(lpb, n);

        if (capture) {
            for (int k = 0; k < n; k++) {
                if ((addr < beg) || (addr >= end))
                    addr = beg;
                savage_lpb_put(dev, addr++, lpb->out[k]);
                if (addr == mid)
                    lpb->regs[LPB_INTR] |= LPBI_EB0;
                if (addr == end) {
                    lpb->regs[LPB_INTR] |= LPBI_EB1;
                    addr = beg;
                }
            }
        } else {
            /* Mirrored, the address is the end of the line. */
            uint32_t a = (mode & LPBM_VDM) ? (addr - (uint32_t) n) : addr;

            for (int k = 0; k < n; k++)
                savage_lpb_put(dev, a + k, lpb->out[k]);
            addr += ((mode & LPBM_OSA) || !stride) ? (uint32_t) ((n + 7) & ~7) : stride;
        }
        written++;
    }

    if (written)
        lpb->regs[LPB_INTR] |= LPBI_LINE;
    if (capture)
        lpb->cap_ptr = addr;
}

/* A field of the video input arrives (VSYNC): Video 8 or VIP mode. A frame
   is a field, or two with reinterlacing; Skip Frames and the skip patterns
   (MMFFAC: every #th field) drop some. */
static void
savage_lpb_timer(void *priv)
{
    savage_t     *dev  = (savage_t *) priv;
    savage_lpb_t *lpb  = dev->lpb;
    uint32_t      mode = lpb->regs[LPB_MODE];
    uint32_t      skip = lpb->regs[LPB_SKIP];
    int           field;

    timer_on_auto(&lpb->timer, vinput_field_period(lpb->vin));
    vinput_next_field(lpb->vin);

    if (!(mode & LPBM_ENABLE) || ((((mode >> 1) & 7) != 2) && (((mode >> 1) & 7) != 6)))
        return;
    /* with a decoder, only what it sends: locked and its outputs on */
    if (!saa711x_output_ready(lpb->decoder))
        return;

    field = vinput_field(lpb->vin) ^ !!(mode & LPBM_OEII);
    lpb->fields++;
    lpb->regs[LPB_INTR] |= LPBI_FRAME;
    if (lpb->regs[LPB_VBI_SEL] & 1)
        lpb->regs[LPB_INTR] |= LPBI_VBI; /* live video starts after the VBI lines */

    if ((mode & LPBM_VCE) && (field == !!(mode & LPBM_VCI))) {
        /* The capture field (VCI picks it); the other one is displayed. */
        int n = (skip >> 17) & 7;

        if (!((skip & 0x10000) && n && !(lpb->fields % n)))
            savage_lpb_field(dev, 1, field);
    } else {
        int n = (skip >> 1) & 7;

        if (!((skip & 1) && n && !(lpb->fields % n))) {
            if (!(mode & LPBM_RIE) || !lpb->second)
                lpb->skip_frame = (mode & LPBM_SKIP) && (lpb->frames++ & 1);
            if (!lpb->skip_frame)
                savage_lpb_field(dev, 0, (mode & LPBM_RIE) ? lpb->second : field);
            if ((mode & LPBM_RIE) && !lpb->second)
                lpb->second = 1;
            else {
                lpb->second = 0;
                if (!lpb->skip_frame)
                    savage_lpb_frame_done(dev);
            }
        }
    }

    s3_savage_update_irq(dev);
}

static void
savage_lpb_reset(savage_t *dev)
{
    savage_lpb_t *lpb = dev->lpb;

    memset(lpb->regs, 0, sizeof(lpb->regs));
    lpb->regs[LPB_VIP_XFER] = 0x0000000f;
    lpb->sel                = 0;
    lpb->sel_pending        = 0;
    lpb->fields             = 0;
    lpb->frames             = 0;
    lpb->skip_frame         = 0;
    lpb->second             = 0;
    lpb->cap_ptr            = 0;
}

static uint32_t
savage_lpb_read(savage_t *dev, uint32_t addr)
{
    savage_lpb_t *lpb = dev->lpb;
    int           r   = (addr - 0xff00) >> 2;
    uint32_t      ret;

    if (r >= LPB_NREGS)
        return 0;

    switch (r) {
        case LPB_MODE:
            ret = lpb->regs[r] & ~LPBM_LBA & ~LPBM_OEI;
            if (lpb->vin && (vinput_field(lpb->vin) ^ !!(ret & LPBM_OEII)))
                ret |= LPBM_OEI;
            return ret;
        case LPB_STATUS:
            /* Output FIFO empty with all 8 slots free; no VIP device. */
            return 0x00001008;
        case LPB_INTR:
            ret = lpb->regs[r];
            /* VSYNC: the first lines of each field are its vertical blanking. */
            if (lpb->vin && (lpb->regs[LPB_MODE] & LPBM_ENABLE) &&
                (timer_get_remaining_us(&lpb->timer) > vinput_field_period(lpb->vin) * 0.92))
                ret |= 0x80000000;
            return ret;
        case LPB_GPIO: /* the input port's lines are pulled up; removed on the Savage4 */
            if (dev->chip >= SAVAGE_4)
                return 0;
            return (lpb->regs[r] & 0x0f) | 0xf0;
        case LPB_SERIAL: /* CRA0, serial port 1 */
            return s3_savage_serialport1_read(dev);
        default:
            if ((r >= 0x10) && (r < 0x18)) /* the output FIFO */
                return 0;
            return lpb->regs[r];
    }
}

static void
savage_lpb_write(savage_t *dev, uint32_t addr, uint32_t val)
{
    savage_lpb_t *lpb = dev->lpb;
    int           r   = (addr - 0xff00) >> 2;

    if (r >= LPB_NREGS)
        return;

    switch (r) {
        case LPB_MODE:
            if (val & LPBM_RESET) {
                lpb->fields  = 0;
                lpb->frames  = 0;
                lpb->second  = 0;
                lpb->regs[LPB_INTR] &= ~LPBI_STATUS;
            }
            if (val & LPBM_LBA)
                lpb->second = 0;
            if (dev->chip >= SAVAGE_4) /* 18, 19, 31 reserved (no video conferencing) */
                val &= ~(LPBM_VCI | LPBM_VCE | LPBM_VDM);
            lpb->regs[r] = val & ~(LPBM_LBA | LPBM_OEI);
            break;
        case LPB_STATUS:
            break;
        case LPB_INTR:
            lpb->regs[r] = (lpb->regs[r] & LPBI_STATUS & ~val) | (val & 0x03ff0000);
            break;
        case LPB_VIP_DATA:
            /* No VIP device answers: the transaction times out. Reads
               (VIP_CTRL 13:12 = 1x) latch nothing. */
            lpb->regs[r] = (lpb->regs[LPB_VIP_CTRL] & 0x2000) ? 0xffffffff : val;
            lpb->regs[LPB_INTR] |= LPBI_VIP_TIMEOUT;
            break;
        case LPB_SERIAL:
            s3_savage_serialport1_write(dev, (dev->svga.crtc[0xa0] & ~0x1f) | (val & 0x13));
            break;
        case LPB_CAP_START:
            lpb->regs[r] = val & 0x7ffff8;
            lpb->cap_ptr = lpb->regs[r];
            break;
        default:
            if ((r >= 0x10) && (r < 0x18)) {
                /* The output FIFO drains to nowhere at once. */
                lpb->regs[LPB_INTR] |= LPBI_FIFO_EMPTY;
                break;
            }
            lpb->regs[r] = val;
            break;
    }

    s3_savage_update_irq(dev);
}

/* The DCLK PLL: SR12 = R[1:0] N[5:0], SR13 = M[7:0], and the high bits in SR29:
   R[2] bit 2, M[8] bit 3, N[6] bit 4; on the Savage2000 R[2] bit 0, N[6] bit 1,
   M[8] bit 2 (its BIOS computes them so). */
static void
savage_dclk(savage_t *dev)
{
    const uint8_t *sr = dev->svga.seqregs;
    int            hi = (sr[0x29] >> 2) & 7; /* R[2], M[8], N[6] */

    if (dev->chip == SAVAGE_2000)
        hi = (sr[0x29] & 1) | ((sr[0x29] & 4) >> 1) | ((sr[0x29] & 2) << 1);
    dev->clock.r    = (sr[0x12] >> 6) | ((hi & 1) << 2);
    dev->clock.m    = sr[0x13] | ((hi & 2) << 7);
    dev->clock.n    = (sr[0x12] & 0x3f) | ((hi & 4) << 4);
    dev->clock.freq = (((double) dev->clock.m + 2) / (((double) dev->clock.n + 2) * (double) (1 << dev->clock.r))) * 14318184.0;
}

static void
s3_savage_recalctimings(svga_t *svga)
{
    savage_t *dev = (savage_t *) svga->priv;

    svga_set_ramdac_type(svga, (svga->seqregs[0x1b] & 0x10) ? RAMDAC_8BIT : RAMDAC_6BIT);
    svga->lut_map = !!(svga->seqregs[0x1b] & 0x08);

    /* Beige: blanked (SR01 bit 5, as mode sets do) or in sync reset, the VGA
       core leaves the character clock at 1, which shrank the display width
       to the character count (128 pixels at 1024x768) and resized the
       window; take the clock it picks with the screen on (upstream 86Box
       594bb3fee), and the enhanced-mode clock as ever. */
    if (svga->scrblank || !(svga->crtc[0x17] & 0x80)) {
        if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) {
            if (svga->seqregs[1] & 8)
                svga->dots_per_clock = (svga->seqregs[1] & 1) ? 16 : 18;
            else
                svga->dots_per_clock = (svga->seqregs[1] & 1) ? 8 : 9;
        } else
            svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;
    }
    if (svga->crtc[0x3a] & 0x10)
        svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;
    /* Beige: CR43 bit 7 doubles the horizontal counts in every mode, as on the other S3s: the width and the
       line's length in time. */
    if (svga->crtc[0x43] & 0x80) {
        svga->dots_per_clock <<= 1;
        svga->char_width <<= 1;
    }

    svga->htotal = svga->crtc[0] + ((svga->crtc[0x5d] & 0x01) ? 0x100 : 0) + 5;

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

    if (((svga->miscout >> 2) & 3) == 3) {
        savage_dclk(dev);
        svga->clock     = (cpuclock * (float) (1ULL << 32)) / dev->clock.freq;
    }

    svga->hblankstart     = (((svga->crtc[0x5d] & 0x04) >> 2) << 8) + svga->crtc[2];
    svga->hblank_end_val  = (svga->crtc[3] & 0x1f) | (((svga->crtc[5] & 0x80) >> 7) << 5) |
                            (((svga->crtc[0x5d] & 0x08) >> 3) << 6);
    svga->hblank_end_mask = 0x7f;

    svga->memaddr_latch |= (dev->ma_ext << 16);
    if (svga->crtc[0x51] & 0x70)
        svga->rowoffset |= (svga->crtc[0x51] & 0x70) << 4;
    else if (svga->crtc[0x43] & 0x04)
        svga->rowoffset |= 0x100;

    svga->vram_display_mask = svga->vram_mask;

    if ((svga->gdcreg[5] & 0x40) && (svga->crtc[0x3a] & 0x10)) {
        int tiled = 0;

        svga->lowres = 0;

        /* Beige (86Box PR 9505): with the Savage4's streams processor on
           (CR67 3:2 = 01 or 11) the primary stream's format is MM8180 26:24
           (PSIDF), not CR67 7:4, once a driver has set it. */
        if ((dev->chip == SAVAGE_4) && (svga->crtc[0x67] & 0x04) && dev->ps_ctrl_set) {
            static const int psidf_bpp[8] = { 8, 32, 8, 15, 8, 16, 24, 32 };

            svga->bpp = psidf_bpp[(SREG(dev, 0x8180) >> 24) & 7];
        }

        if (savage_primary_mmio(dev)) {
            uint32_t stride = savage_primary_stride(dev);
            uint32_t start  = savage_primary_start(dev);

            svga->memaddr_latch = start >> 2;
            if (stride & savage_stride_mask(dev))
                svga->rowoffset = (stride & savage_stride_mask(dev)) >> 3;
            tiled = savage_display_tiling(dev, stride, start);
        }

        /* CR67 20h/40h: the CRTC counts bytes, two clocks a pixel (the BIOS
           doubles the horizontal timings, as for 640x480x16); 30h/50h: one
           clock a pixel (1600x1200x16 uses the 8 bpp timings). */
        if (((svga->bpp == 15) || (svga->bpp == 16)) && (dev->chip < SAVAGE_4)) {
            if (((svga->crtc[0x67] >> 4) == 0x02) || ((svga->crtc[0x67] >> 4) == 0x04)) {
                svga->hdisp >>= 1;
                svga->dots_per_clock >>= 1;
                svga->clock /= 2.0;
            }
        }

        switch (svga->bpp) {
            case 8:
                svga->render = svga_render_8bpp_highres;
                break;
            case 15:
                svga->render = tiled ? savage_render_tiled_16bpp : svga_render_15bpp_highres;
                break;
            case 16:
                svga->render = tiled ? savage_render_tiled_16bpp : svga_render_16bpp_highres;
                break;
            case 24:
                svga->render = svga_render_24bpp_highres;
                break;
            case 32:
                svga->render = tiled ? savage_render_tiled_32bpp : svga_render_32bpp_highres;
                break;

            default:
                break;
        }

        /* CR67 bits 3:2 = 11: the streams processor composes the display, and
           what is shown is the primary stream's window (MM81F0 x + 1 / y + 1,
           MM81F4 width - 1 26:16, height 10:0), as on the ViRGE. Drivers lengthen
           CR01 by a few characters in this mode for the streams pipeline (S3's
           Win2000 Savage4 drivers: 1024 wide becomes CR01 81h, 1040 pixels),
           which the screen does not show. The Savage2000 has no such window: its bit 3 is the
           primary stream's address and stride, bit 2 the secondary stream. */
        if (((svga->crtc[0x67] & 0x0c) == 0x0c) && (dev->chip != SAVAGE_2000)) {
            int pri_w = ((dev->streams[(0x81f4 - 0x8180) >> 2] >> 16) & 0x7ff) + 1;
            int pri_h = dev->streams[(0x81f4 - 0x8180) >> 2] & 0x7ff;

            if ((pri_w > 1) && (pri_w < svga->hdisp))
                svga->hdisp = pri_w;
            if ((pri_h > 0) && (pri_h < svga->dispend))
                svga->dispend = pri_h;
        }

        /* Beige (86Box PR 9505): MM8180 30:28 (PSFC) 1/2, the primary stream
           stretched 2x. */
        if ((dev->chip == SAVAGE_4) && ((svga->crtc[0x67] & 0x0c) == 0x0c) &&
            ((((SREG(dev, 0x8180) >> 28) & 7) == 1) || (((SREG(dev, 0x8180) >> 28) & 7) == 2))) {
            dev->pri2x_tiled = tiled;
            svga->render     = savage_render_pri_2x;
        }

        /* The double-scanned low resolution modes, tiled, are drawn twice as
           wide, as svga_recalctimings() does for the linear renderers (which
           it cannot do for these; 86Box PR 9287). */
        dev->disp_dblx = 0;
        if (tiled && ((svga->render == savage_render_tiled_16bpp) || (svga->render == savage_render_tiled_32bpp)) &&
            !svga->override &&
            (((svga->hdisp == 320) && (svga->dispend >= 400)) ||
             ((svga->hdisp == 400) && (svga->dispend >= 600) && ((svga->rowcount == 1) || svga->linedbl)))) {
            dev->disp_dblx = 1;
            svga->hdisp <<= 1;
        }

        if (svga->render != savage_render_streams) {
            dev->primary_render = svga->render;
            svga->render        = savage_render_streams;
        }
    }

    svga->hoverride = 1;

    if (svga->render == svga_render_2bpp_lowres)
        svga->render = svga_render_2bpp_s3_lowres;
    else if (svga->render == svga_render_2bpp_highres)
        svga->render = svga_render_2bpp_s3_highres;
}

static void
s3_savage_hwcursor_draw(svga_t *svga, int displine)
{
    savage_t *dev    = (savage_t *) svga->priv;
    uint16_t  dat[2] = { 0, 0 };
    int       offset = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    uint32_t  fg;
    uint32_t  bg;

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;

    switch (svga->bpp) {
        case 8:
            fg = svga->pallook[dev->hwc_fg_col & 0xff];
            bg = svga->pallook[dev->hwc_bg_col & 0xff];
            break;
        case 15:
            fg = video_15to32[dev->hwc_fg_col & 0xffff];
            bg = video_15to32[dev->hwc_bg_col & 0xffff];
            break;
        case 16:
            fg = video_16to32[dev->hwc_fg_col & 0xffff];
            bg = video_16to32[dev->hwc_bg_col & 0xffff];
            break;
        default:
            fg = dev->hwc_fg_col;
            bg = dev->hwc_bg_col;
            break;
    }

    for (int x = 0; x < 64; x += 16) {
        uint32_t a = svga->hwcursor_latch.addr & svga->vram_mask;

        dat[0] = (svga->vram[a] << 8) | svga->vram[(a + 1) & svga->vram_mask];
        dat[1] = (svga->vram[(a + 2) & svga->vram_mask] << 8) | svga->vram[(a + 3) & svga->vram_mask];

        for (int xx = 0; xx < 16; xx++) {
            if (offset >= svga->hwcursor_latch.x) {
                if (svga->crtc[0x55] & 0x10) {
                    /* X11 */
                    if (dat[0] & 0x8000)
                        svga->monitor->target_buffer->line[displine][offset + svga->x_add] = (dat[1] & 0x8000) ? fg : bg;
                } else {
                    /* Windows */
                    if (!(dat[0] & 0x8000))
                        svga->monitor->target_buffer->line[displine][offset + svga->x_add] = (dat[1] & 0x8000) ? fg : bg;
                    else if (dat[1] & 0x8000)
                        svga->monitor->target_buffer->line[displine][offset + svga->x_add] ^= 0xffffff;
                }
            }

            offset++;
            dat[0] <<= 1;
            dat[1] <<= 1;
        }

        svga->hwcursor_latch.addr += 4;
    }

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;
}

/* ------------------------------------------------------------------------ */
/* VGA / S3 extended registers                                              */
/* ------------------------------------------------------------------------ */

/* Serial port 1 (CRA0 = MMFF20): bit 4 enables, 1:0 drive SDA/SCL low when
   0, 3:2 read the lines. */
static void
s3_savage_serialport1_write(savage_t *dev, uint8_t val)
{
    dev->svga.crtc[0xa0] = val & ~(SERIAL_PORT_SCR | SERIAL_PORT_SDR);
    if (val & 0x10)
        i2c_gpio_set(dev->i2c1, !!(val & SERIAL_PORT_SCW), !!(val & SERIAL_PORT_SDW));
    else
        i2c_gpio_set(dev->i2c1, 1, 1);
}

static uint8_t
s3_savage_serialport1_read(savage_t *dev)
{
    uint8_t ret = dev->svga.crtc[0xa0] & ~(SERIAL_PORT_SCR | SERIAL_PORT_SDR);

    if (ret & 0x10) {
        if (i2c_gpio_get_scl(dev->i2c1) && (ret & SERIAL_PORT_SCW))
            ret |= SERIAL_PORT_SCR;
        if (i2c_gpio_get_sda(dev->i2c1) && (ret & SERIAL_PORT_SDW))
            ret |= SERIAL_PORT_SDR;
    }
    return ret;
}

static void
s3_savage_serialport_write(savage_t *dev, uint8_t *reg, uint8_t val)
{
    *reg = val & ~(SERIAL_PORT_SCR | SERIAL_PORT_SDR);
    if (*reg & 0x10)
        i2c_gpio_set(dev->i2c, !!(*reg & SERIAL_PORT_SCW), !!(*reg & SERIAL_PORT_SDW));
}

static uint8_t
s3_savage_serialport_read(savage_t *dev, uint8_t reg)
{
    uint8_t ret = reg;

    if (reg & 0x10) {
        if (i2c_gpio_get_scl(dev->i2c) && (reg & SERIAL_PORT_SCW))
            ret |= SERIAL_PORT_SCR;
        if (i2c_gpio_get_sda(dev->i2c) && (reg & SERIAL_PORT_SDW))
            ret |= SERIAL_PORT_SDR;
    }

    return ret;
}

/* The hardware cursor's start address (CR4C/CR4D), in KB: all of the memory
   the chip takes. */
static uint32_t
savage_cursor_mask(const savage_t *dev)
{
    if (dev->chip == SAVAGE_2000)
        return 0xffff;
    return (dev->chip == SAVAGE_4) ? 0x7fff : 0x1fff;
}

static void
s3_savage_update_bank(savage_t *dev)
{
    svga_t *svga = &dev->svga;

    if (svga->chain4)
        svga->write_bank = svga->read_bank = dev->bank << 16;
    else
        svga->write_bank = svga->read_bank = dev->bank << 14;
}

/* Beige: the Savage4's BIOS chip is flash, reached through CRA1-CRA3 (a
   20-bit address, raised by one at every CRA4 access) and CRA4 (the data).
   Writes reach the chip only while CR36 bit 3 (the BIOS
   Programmability strap) reads 0 and SR31 bit 0 gives the multiplexed
   pins to the ROM: Creative's flasher (SW1024JA) clears both before it
   writes and puts them back after; the strap reads 1 at reset. The chip is
   an SST 29EE010 (that flasher knows it, with the 39SF010, W29EE011,
   AT29LV512, AT49F512, Am29F010 and MX28F1000), its first 64 KB the BIOS
   window: ID BFh/07h, entered with AAh 55h 80h AAh 55h 60h (or AAh 55h
   90h) at 5555h/2AAAh, left with AAh 55h F0h or a lone F0h; AAh 55h A0h
   opens a page write -- the next bytes into one 128-byte page, written
   (the rest of the page erased) once another page is written or the chip
   is read -- and AAh 55h 80h AAh 55h 10h erases the chip. Without those
   sequences writes are ignored (software data protection). A changed chip
   is kept in the machine's nvr folder (savage4_flash_save()), never in the
   ROM set's image, and read from there at the next start. */
static void
savage4_flash_save(savage_t *dev)
{
    FILE *fp;

    if (!dev->flash_dirty || !dev->bios_rom.rom)
        return;
    fp = nvr_fopen(dev->flash_nvr, "wb");
    if (fp) {
        fwrite(dev->bios_rom.rom, 1, 0x10000, fp);
        fclose(fp);
    }
}

static void
savage4_flash_commit(savage_t *dev)
{
    if (dev->flash_loading && (dev->flash_page >= 0)) {
        uint8_t *page = dev->bios_rom.rom + (dev->flash_page & 0xff80);

        for (int i = 0; i < 128; i++)
            page[i] = dev->flash_loaded[i] ? dev->flash_buf[i] : 0xff;
        if (!dev->flash_dirty)
            pclog("Savage: video BIOS flash written, kept in nvr\\%s\n", dev->flash_nvr);
        dev->flash_dirty = 1;
    }
    dev->flash_loading = 0;
    dev->flash_page    = -1;
}

static uint32_t
savage4_flash_addr(svga_t *svga)
{
    uint32_t a = svga->crtc[0xa1] | (svga->crtc[0xa2] << 8) | ((svga->crtc[0xa3] & 0x0f) << 16);

    /* the next CRA4 access is to the next byte */
    svga->crtc[0xa1] = (a + 1) & 0xff;
    svga->crtc[0xa2] = ((a + 1) >> 8) & 0xff;
    svga->crtc[0xa3] = (svga->crtc[0xa3] & 0xf0) | (((a + 1) >> 16) & 0x0f);
    return a;
}

static uint8_t
savage4_flash_read(savage_t *dev, uint32_t a)
{
    if (dev->flash_loading)
        savage4_flash_commit(dev);
    if (dev->flash_id)
        return (a & 1) ? 0x07 : 0xbf; /* SST, 29EE010 */
    return dev->bios_rom.rom ? dev->bios_rom.rom[a & 0xffff] : 0xff;
}

/* The BIOS window (the PCI ROM BAR) reads the chip: in ID mode its ID,
   which is where Creative's flasher looks for it (it never reads CRA4). */
static uint8_t
savage4_rom_read(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    return savage4_flash_read(dev, addr & dev->bios_rom.mask);
}

static uint16_t
savage4_rom_readw(uint32_t addr, void *priv)
{
    return savage4_rom_read(addr, priv) | (savage4_rom_read(addr + 1, priv) << 8);
}

static uint32_t
savage4_rom_readl(uint32_t addr, void *priv)
{
    return savage4_rom_readw(addr, priv) | (savage4_rom_readw(addr + 2, priv) << 16);
}

static void
savage4_flash_write(savage_t *dev, uint32_t a, uint8_t val)
{
    uint32_t cmd = a & 0x7fff;
    uint32_t off = a & 0xffff;

    if (!dev->bios_rom.rom || (dev->svga.crtc[0x36] & 0x08) || (dev->svga.seqregs[0x31] & 0x01))
        return; /* not programmable, or the pins are the panel's */

    if (dev->flash_loading) {
        if ((dev->flash_page < 0) || ((off & 0xff80) == (uint32_t) dev->flash_page)) {
            if (dev->flash_page < 0) {
                dev->flash_page = off & 0xff80;
                memset(dev->flash_loaded, 0, sizeof(dev->flash_loaded));
            }
            dev->flash_buf[off & 0x7f]    = val;
            dev->flash_loaded[off & 0x7f] = 1;
            return;
        }
        savage4_flash_commit(dev); /* another page: this write is a command */
    }

    switch (dev->flash_cycle) {
        case 0:
        case 3:
            if ((cmd == 0x5555) && (val == 0xaa))
                dev->flash_cycle++;
            else {
                if (val == 0xf0)
                    dev->flash_id = 0;
                dev->flash_cycle = 0;
            }
            break;
        case 1:
        case 4:
            dev->flash_cycle = ((cmd == 0x2aaa) && (val == 0x55)) ? (dev->flash_cycle + 1) : 0;
            break;
        case 2:
            dev->flash_cycle = 0;
            if (cmd != 0x5555)
                break;
            if (val == 0xa0) {
                dev->flash_loading = 1;
                dev->flash_page    = -1;
            } else if (val == 0x80)
                dev->flash_cycle = 3;
            else if (val == 0x90)
                dev->flash_id = 1;
            else if (val == 0xf0)
                dev->flash_id = 0;
            break;
        case 5:
            dev->flash_cycle = 0;
            if (cmd != 0x5555)
                break;
            if (val == 0x10) {
                memset(dev->bios_rom.rom, 0xff, 0x10000);
                if (!dev->flash_dirty)
                    pclog("Savage: video BIOS flash erased, kept in nvr\\%s\n", dev->flash_nvr);
                dev->flash_dirty = 1;
            } else if (val == 0x60)
                dev->flash_id = 1;
            break;
        default:
            dev->flash_cycle = 0;
            break;
    }
}

static void
s3_savage_out(uint16_t addr, uint8_t val, void *priv)
{
    savage_t *dev  = (savage_t *) priv;
    svga_t   *svga = &dev->svga;
    uint8_t   old;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    if (savage_io_log > 0) {
        savage_io_log--;
        pclog("Savage out %03x[%02x] <- %02x @%04x:%08x\n", addr,
              (addr == 0x3d5) ? svga->crtcreg : ((addr == 0x3c5) ? svga->seqaddr : ((addr == 0x3cf) ? svga->gdcaddr : 0)),
              val, CS, cpu_state.pc);
    }

    switch (addr) {
        case 0x3c4:
            if (dev->core) {
                /* The S3's own registers past SR04: the index takes all of its bits. */
                svga->seqaddr = val;
                return;
            }
            break;

        case 0x3c5:
            if (dev->core && (svga->seqaddr > 4))
                vgacore_catch_up(svga);
            if (svga->seqaddr >= 0x08) {
                if (svga->seqaddr == 0x08) {
                    svga->seqregs[0x08] = val & 0x0f;
                    return;
                }
                if ((svga->seqregs[0x08] & 0x0f) != 0x06)
                    return;
                svga->seqregs[svga->seqaddr] = val;
                /* SR1B bit 4: the DAC's 8-bit mode (the old code takes it in
                   s3_savage_recalctimings()). */
                if (dev->core && (svga->seqaddr == 0x1b))
                    vgacore_set_ramdac_type(svga, (val & 0x10) ? RAMDAC_8BIT : RAMDAC_6BIT);
                if (svga->seqaddr == 0x0d)
                    svga->dpms = (svga->seqregs[0x0d] & 0x50) || (svga->crtc[0x56] & 0x06);
                if ((svga->seqaddr >= 0x10) || (svga->seqaddr == 0x0d))
                    svga_recalctimings(svga);
                return;
            }
            if (svga->seqaddr == 4) { /* Chain-4 - update banking */
                svga->seqregs[4] = val;
                svga->chain4     = val & 8;
                s3_savage_update_bank(dev);
            }
            break;

        case 0x3d4:
            svga->crtcreg = val;
            return;

        case 0x3d5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            if ((svga->crtcreg >= 0x20) && (svga->crtcreg < 0x40) &&
                (svga->crtcreg != 0x36) && (svga->crtcreg != 0x38) &&
                (svga->crtcreg != 0x39) && ((svga->crtc[0x38] & 0xcc) != 0x48))
                return;
            if ((svga->crtcreg >= 0x40) && ((svga->crtc[0x39] & 0xe0) != 0xa0))
                return;
            if ((svga->crtcreg == 0x36) && (svga->crtc[0x39] != 0xa5))
                return;
            /* Read-only: chip ID and revision. */
            if ((svga->crtcreg >= 0x2d) && (svga->crtcreg <= 0x30))
                return;
            if ((svga->crtcreg == 0xa4) && (dev->chip >= SAVAGE_4)) {
                svga->crtc[0xa4] = val;
                savage4_flash_write(dev, savage4_flash_addr(svga), val);
                return;
            }
            if (dev->core) {
                if (svga->crtcreg <= 0x18) {
                    const uint8_t old13 = svga->crtc[0x13];

                    /* The VGA's own: the core times and latches them. */
                    vgacore_out((svga->miscout & 1) ? 0x3d5 : 0x3b5, val, svga);
                    /* The core takes CR13 without working the timing out again, but the timing
                       hook reads it too (an offset of 0 is 256, the enhanced line's length). */
                    if ((svga->crtcreg == 0x13) && (svga->crtc[0x13] != old13))
                        svga_recalctimings(svga);
                    return;
                }
                vgacore_catch_up(svga);
            }

            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;

            switch (svga->crtcreg) {
                case 0x31:
                    dev->ma_ext = (dev->ma_ext & 0x7c) | ((val & 0x30) >> 4);
                    s3_savage_updatemapping(dev);
                    break;
                case 0x32:
                    s3_savage_updatemapping(dev);
                    s3_savage_update_irq(dev);
                    break;
                case 0x35:
                    dev->bank = (dev->bank & 0x70) | (val & 0x0f);
                    s3_savage_update_bank(dev);
                    break;
                case 0x51:
                    /* Bit 7 (ERL): the streams registers CR66 holds load at
                       the next VSYNC; it reads back 0 (86Box PR 9505). */
                    if (val & 0x80) {
                        dev->erl_pri = 1;
                        dev->erl_sec = 1;
                        svga->crtc[0x51] &= 0x7f;
                    }
                    dev->bank   = (dev->bank & 0x4f) | ((val & 0x0c) << 2);
                    dev->ma_ext = (dev->ma_ext & ~0x0c) | ((val & 3) << 2);
                    s3_savage_update_bank(dev);
                    break;
                case 0x69:
                    dev->ma_ext = val & 0x7f;
                    break;
                case 0x6a:
                    if (dev->chip == SAVAGE_2000)
                        dev->bank = val | ((svga->crtc[0x42] & 0x03) << 8);
                    else if (dev->chip == SAVAGE_4)
                        dev->bank = val | ((svga->crtc[0x92] & 0x20) << 3);
                    else
                        dev->bank = val & 0x7f;
                    s3_savage_update_bank(dev);
                    break;
                case 0x42: /* Savage2000: the bank's bits 9:8 */
                    if (dev->chip == SAVAGE_2000) {
                        dev->bank = (dev->bank & 0xff) | ((val & 0x03) << 8);
                        s3_savage_update_bank(dev);
                    }
                    break;
                case 0x92:
                    if (dev->chip == SAVAGE_4) {
                        dev->bank = (dev->bank & 0xff) | ((val & 0x20) << 3);
                        s3_savage_update_bank(dev);
                    }
                    break;

                case 0x3a:
                    if (val & 0x10)
                        svga->gdcreg[5] |= 0x40; /* Horrible cheat, as on the ViRGE. */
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
                    /* Beige: the Savage4's start address is 15 bits of 1 KB
                       (CR4C/CR4D bits 14-2 with 4 KB alignment): all
                       of 32 MB. Masked to the Savage3D's 13 bits, a cursor
                       above 8 MB -- Creative's 32 MB 3D Blaster Savage4 driver
                       keeps it near the top -- was read from below 8 MB and
                       showed as a black block. */
                    svga->hwcursor.addr = ((((svga->crtc[0x4c] << 8) | svga->crtc[0x4d]) & savage_cursor_mask(dev)) * 1024) +
                                          (svga->hwcursor.yoff * 16);
                    break;

                case 0x4a:
                    switch (dev->hwc_col_stack_pos) {
                        case 0:
                            dev->hwc_fg_col = (dev->hwc_fg_col & 0xffff00) | val;
                            break;
                        case 1:
                            dev->hwc_fg_col = (dev->hwc_fg_col & 0xff00ff) | (val << 8);
                            break;
                        case 2:
                            dev->hwc_fg_col = (dev->hwc_fg_col & 0x00ffff) | (val << 16);
                            break;
                        default:
                            break;
                    }
                    dev->hwc_col_stack_pos = (dev->hwc_col_stack_pos + 1) & 3;
                    break;
                case 0x4b:
                    switch (dev->hwc_col_stack_pos) {
                        case 0:
                            dev->hwc_bg_col = (dev->hwc_bg_col & 0xffff00) | val;
                            break;
                        case 1:
                            dev->hwc_bg_col = (dev->hwc_bg_col & 0xff00ff) | (val << 8);
                            break;
                        case 2:
                            dev->hwc_bg_col = (dev->hwc_bg_col & 0x00ffff) | (val << 16);
                            break;
                        default:
                            break;
                    }
                    dev->hwc_col_stack_pos = (dev->hwc_col_stack_pos + 1) & 3;
                    break;

                case 0x53:
                case 0x58:
                    s3_savage_updatemapping(dev);
                    break;

                case 0x56:
                    svga->dpms = (svga->seqregs[0x0d] & 0x50) || (svga->crtc[0x56] & 0x06);
                    old        = ~val; /* force recalc */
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
                            svga->bpp = 32;
                            break;
                        default:
                            svga->bpp = 8;
                            break;
                    }
                    break;

                case 0xaa:
                    if (dev->chip != SAVAGE_4)
                        s3_savage_serialport_write(dev, &svga->crtc[0xaa], val);
                    break;
                case 0xa0: /* Beige: serial port 1 */
                    s3_savage_serialport1_write(dev, val);
                    break;
                case 0xb1: /* Savage4: serial port 2, the DDC port */
                    if (dev->chip == SAVAGE_4)
                        s3_savage_serialport_write(dev, &svga->crtc[0xb1], val);
                    break;
                case 0xb0: /* Savage4: the address map strap (bit 7) stays map 0 */
                    if (dev->chip == SAVAGE_4)
                        svga->crtc[0xb0] |= 0x80;
                    break;

                default:
                    break;
            }

            if (dev->core) {
                /* The pointer's registers are taken once a frame (savage_core_pointer()). */
                if ((old != val) && ((svga->crtcreg < 0x45) || (svga->crtcreg > 0x4f)))
                    svga_recalctimings(svga);
                return;
            }
            if (old != val) {
                if ((svga->crtcreg < 0xe) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange    = 3;
                        svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) +
                                              ((svga->crtc[8] & 0x60) >> 5) + (dev->ma_ext << 16);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        default:
            break;
    }

    if (dev->core) {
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
   which s3_savage_in() swapped for the mono or colour one), else the old code's. */
static uint8_t
savage_vga_in(savage_t *dev, uint16_t addr)
{
    svga_t *svga = &dev->svga;

    if (!dev->core)
        return svga_in(addr, svga);
    if ((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && !(svga->miscout & 1))
        addr ^= 0x60;
    return vgacore_in(addr, svga);
}

static uint8_t
s3_savage_in(uint16_t addr, void *priv)
{
    savage_t *dev  = (savage_t *) priv;
    svga_t   *svga = &dev->svga;
    uint8_t   ret;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c1:
            if ((svga->attraddr & 0x1f) > 0x14) /* the core keeps bit 5 (PAS) in it */
                ret = 0xff;
            else
                ret = savage_vga_in(dev, addr);
            break;

        case 0x3c2:
            /* Monitor sense: a monitor is attached. */
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x4e)
                ret = 0;
            else
                ret = 0x10;
            /* Input Status 0 bit 7: the VGA retrace interrupt is pending (the core's; the old
               code has none). */
            if (dev->core && dev->core_vint)
                ret |= 0x80;
            break;

        case 0x3c5:
            if ((dev->chip == SAVAGE_3D) && (svga->seqaddr == 0x1b)) {
                /* The TV DAC sense (SR19 bit 4, the levels in SR79/SR7A on
                   AY/AC with CR3D bit 0): no TV is attached, so a level
                   drives an unterminated line and senses high. */
                ret = svga->seqregs[0x1b] & ~0x06;
                if (((svga->seqregs[0x19] & 0x50) == 0x10) && (svga->crtc[0x3d] & 0x01)) {
                    if (svga->seqregs[0x79])
                        ret |= 0x02;
                    if (svga->seqregs[0x7a])
                        ret |= 0x04;
                }
            } else if ((dev->chip == SAVAGE_3D) && (svga->seqaddr == 0x95))
                ret = 0x00; /* the TV read FIFO: no TV output, nothing queued */
            else if (svga->seqaddr >= 8)
                ret = svga->seqregs[svga->seqaddr];
            else if (svga->seqaddr <= 4)
                ret = savage_vga_in(dev, addr);
            else
                ret = 0xff;
            break;

        case 0x3d4:
            ret = svga->crtcreg;
            break;

        case 0x3d5:
            switch (svga->crtcreg) {
                case 0xa4:
                    if (dev->chip >= SAVAGE_4)
                        ret = savage4_flash_read(dev, savage4_flash_addr(svga));
                    else
                        ret = svga->crtc[0xa4];
                    break;
                case 0x2d:
                    ret = dev->device_id >> 8;
                    break;
                case 0x2e:
                    ret = dev->device_id & 0xff;
                    break;
                case 0x2f:
                    ret = (dev->chip == SAVAGE_4) ? 0x04 : 0x00; /* revision (Savage4: E step; the Savage2000's is not known) */
                    break;
                case 0x30:
                    ret = (((svga->crtc[0x38] & 0xcc) == 0x48) || ((svga->crtc[0x39] & 0xe0) == 0xa0)) ? 0xe1 : 0xff;
                    break;
                case 0x31:
                    ret = (svga->crtc[0x31] & 0xcf) | ((dev->ma_ext & 3) << 4);
                    break;
                case 0x33:
                    ret = svga->crtc[0x33] | 0x04;
                    break;
                case 0x35:
                    ret = (svga->crtc[0x35] & 0xf0) | (dev->bank & 0x0f);
                    break;
                case 0x45:
                    dev->hwc_col_stack_pos = 0;
                    ret                    = svga->crtc[0x45];
                    break;
                case 0x51:
                    ret = (svga->crtc[0x51] & 0xf0) | ((dev->bank >> 2) & 0x0c) | ((dev->ma_ext >> 2) & 3);
                    break;
                case 0x69:
                    ret = (svga->crtc[0x69] & 0x80) | (dev->ma_ext & 0x7f);
                    break;
                case 0x6a:
                    ret = dev->bank & 0xff;
                    break;
                case 0x92: /* Savage4: bit 4 0 only on a Savage4 LT */
                    ret = svga->crtc[0x92] | ((dev->chip == SAVAGE_4) ? 0x10 : 0x00);
                    break;
                case 0xaa:
                    ret = (dev->chip == SAVAGE_4) ? svga->crtc[0xaa] : s3_savage_serialport_read(dev, svga->crtc[0xaa]);
                    break;
                case 0xb1:
                    ret = (dev->chip == SAVAGE_4) ? s3_savage_serialport_read(dev, svga->crtc[0xb1]) : svga->crtc[0xb1];
                    break;
                case 0xa0:
                    /* Serial port 1, the I2C bus of the LPB's video decoder (also
                       MMFF20); the Savage4 BIOS looks for TV encoders there.
                       Nothing on it unless the decoder option puts one. */
                    ret = s3_savage_serialport1_read(dev);
                    break;
                default:
                    ret = svga->crtc[svga->crtcreg];
                    break;
            }
            break;

        default:
            ret = savage_vga_in(dev, addr);
            break;
    }

    if (savage_io_log > 0) {
        savage_io_log--;
        pclog("Savage in  %03x[%02x] -> %02x @%04x:%08x\n", addr,
              (addr == 0x3d5) ? svga->crtcreg : ((addr == 0x3c5) ? svga->seqaddr : ((addr == 0x3cf) ? svga->gdcaddr : 0)),
              ret, CS, cpu_state.pc);
    }

    return ret;
}

/* ------------------------------------------------------------------------ */
/* Memory mapping                                                           */
/* ------------------------------------------------------------------------ */

static void
s3_savage_updatemapping(savage_t *dev)
{
    svga_t *svga = &dev->svga;

    if (!(dev->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&dev->linear_mapping);
        mem_mapping_disable(&dev->mmio_mapping);
        mem_mapping_disable(&dev->aperture_mapping);
        mem_mapping_disable(&dev->s2k_aperture_mapping[0]);
        mem_mapping_disable(&dev->s2k_aperture_mapping[1]);
        mem_mapping_disable(&dev->old_mmio_mapping);
        mem_mapping_disable(&dev->bci_mapping);
        return;
    }

    if (svga->crtc[0x31] & 0x08) { /* Enhanced mode mappings */
        mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
        svga->banked_mask = 0xffff;
    } else {
        switch (svga->gdcreg[6] & 0x0c) {
            case 0x0: /* 128k at A0000 */
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                break;
            case 0x4: /* 64k at A0000 */
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                break;
            case 0x8: /* 32k at B0000 */
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            case 0xC: /* 32k at B8000 */
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            default:
                break;
        }
    }

    /* The PCI aperture is always decoded; CR58 bit 4 only turns the A0000 window off. */
    if (dev->chip >= SAVAGE_4) {
        /* Address map 0: BAR 0 the MMIO registers, BAR 1 the frame buffer,
           the tiled apertures and the BCI (Savage2000: the frame buffer alone, with the
           tiled apertures in BARs 2 to 4). */
        dev->mmio_base     = dev->bar0;
        dev->aperture_base = (dev->chip == SAVAGE_2000) ? ((uint32_t) dev->bar_hi[0] << 24) : (dev->bar1 + S4_APERTURE);
        if (dev->bar0)
            mem_mapping_set_addr(&dev->mmio_mapping, dev->bar0, S4_BAR0_SIZE);
        else
            mem_mapping_disable(&dev->mmio_mapping);
        if (dev->chip == SAVAGE_2000) {
            if (dev->bar1)
                mem_mapping_set_addr(&dev->linear_mapping, dev->bar1, S2K_LFB_SIZE);
            else
                mem_mapping_disable(&dev->linear_mapping);
            if (dev->bar_hi[0]) /* BAR 2 */
                mem_mapping_set_addr(&dev->aperture_mapping, dev->aperture_base, S2K_APERTURE_SIZE);
            else
                mem_mapping_disable(&dev->aperture_mapping);
            for (int i = 0; i < 2; i++) { /* BARs 3 and 4 */
                if (dev->bar_hi[i + 1])
                    mem_mapping_set_addr(&dev->s2k_aperture_mapping[i], (uint32_t) dev->bar_hi[i + 1] << 24, S2K_APERTURE_SIZE);
                else
                    mem_mapping_disable(&dev->s2k_aperture_mapping[i]);
            }
        } else if (dev->bar1) {
            mem_mapping_set_addr(&dev->linear_mapping, dev->bar1, S4_LFB_SIZE);
            mem_mapping_set_addr(&dev->aperture_mapping, dev->bar1 + S4_APERTURE, S4_APERTURE_SIZE);
            mem_mapping_set_addr(&dev->bci_mapping, dev->bar1 + S4_BCI, S4_BCI_SIZE);
        } else {
            mem_mapping_disable(&dev->linear_mapping);
            mem_mapping_disable(&dev->aperture_mapping);
            mem_mapping_disable(&dev->bci_mapping);
        }
    } else if (dev->bar0) {
        dev->mmio_base     = dev->bar0 + BAR0_MMIO;
        dev->aperture_base = dev->bar0 + BAR0_APERTURE;
        mem_mapping_set_addr(&dev->linear_mapping, dev->bar0, BAR0_MMIO);
        mem_mapping_set_addr(&dev->mmio_mapping, dev->bar0 + BAR0_MMIO, BAR0_MMIO_SIZE);
        mem_mapping_set_addr(&dev->aperture_mapping, dev->bar0 + BAR0_APERTURE, BAR0_APERTURE_SIZE);
    } else {
        mem_mapping_disable(&dev->linear_mapping);
        mem_mapping_disable(&dev->mmio_mapping);
        mem_mapping_disable(&dev->aperture_mapping);
    }

    if (svga->crtc[0x58] & 0x10) {
        mem_mapping_disable(&svga->mapping);
        svga->fb_only = 1;
    } else
        svga->fb_only = 0;

    if (svga->crtc[0x53] & 0x10) { /* Old MMIO */
        mem_mapping_disable(&svga->mapping);
        if (svga->crtc[0x53] & 0x20)
            mem_mapping_set_addr(&dev->old_mmio_mapping, 0xb8000, 0x8000);
        else
            mem_mapping_set_addr(&dev->old_mmio_mapping, 0xa0000, 0x10000);
    } else
        mem_mapping_disable(&dev->old_mmio_mapping);
}

/* ------------------------------------------------------------------------ */
/* MMIO                                                                     */
/* ------------------------------------------------------------------------ */

/* Status word 1: the event tag 15:0; on the Savage3D the texture surface
   tag (TexAddr writes) 31:16, on the Savage4 event tag 1. */
static uint32_t
savage_status1(const savage_t *dev)
{
    if (dev->chip == SAVAGE_3D)
        return (dev->event_tag & 0xffff) | ((uint32_t) dev->tex_tag << 16);
    return dev->event_tag;
}

/* Status word 2: the scan line 10:0, the vertical retrace count 18:11, on
   both chips (86Box PR 9505: S3's Windows 2000 Savage4 driver hung
   in ring 0 on a word that never moved while an overlay window moved). */
static uint32_t
savage_status2(savage_t *dev)
{
    int hc;
    int vc = dev->svga.vc;

    if (dev->core)
        vgacore_beam(&dev->svga, &hc, &vc);
    return (vc & 0x7ff) | ((uint32_t) dev->vretrace_count << 11);
}

/* Savage3D: the BCI index of a register at MM48500-48CFF other than the
   status registers, or -1: the 3D engine (00h-38h), motion compensation
   (40h-50h), mastered image transfer (58h-5Eh), the video scaling engine
   (60h-71h, its control again at 48A50), its DVD colours (80h-93h) and the
   BCI power management (5Fh). */
static int
savage3d_mmio_index(uint32_t addr)
{
    if ((addr >= 0x48500) && (addr <= 0x485e0))
        return (addr - 0x48500) >> 2;
    if ((addr >= 0x48900) && (addr <= 0x48940))
        return 0x40 + ((addr - 0x48900) >> 2);
    if ((addr >= 0x48980) && (addr <= 0x48998))
        return 0x58 + ((addr - 0x48980) >> 2);
    if (addr == 0x48a50)
        return 0x6f;
    if ((addr >= 0x48a00) && (addr <= 0x48a44))
        return 0x60 + ((addr - 0x48a00) >> 2);
    if ((addr >= 0x48a80) && (addr <= 0x48acc))
        return 0x80 + ((addr - 0x48a80) >> 2);
    if (addr == 0x48c24)
        return 0x5f;
    return -1;
}

/* Status word 0: on the Savage3D the command buffer's fill 16:0, BCI idle
   (17) only while it is empty, page flip pending (23). */
static uint32_t
savage_status0(const savage_t *dev)
{
    uint32_t ret = dev->status0_idle;

    if (dev->chip != SAVAGE_3D)
        return ret;
    if (dev->bci_q_count)
        ret = (ret & ~0x00020000) | MIN(dev->bci_q_count, 0x1ffff);
    if (dev->flip_pending)
        ret |= 0x00800000;
    return ret;
}

/* Savage2000: MM48C60, the commands waiting (19:0, in four dwords) and two busy flags (20, 23), 0 when
   idle. They only ever wait behind a page flip here. */
static uint32_t
savage2000_status(const savage_t *dev)
{
    return dev->bci_q_count ? (0x00900000 | MIN((dev->bci_q_count + 3) >> 2, 0xfffff)) : 0;
}

static void
s3_savage_update_shadow(savage_t *dev)
{
    uint32_t addr = dev->shadow_ctrl & 0xfffffff8;

    /* The Savage2000 writes the words of MM48C60-48C6C: status, scan line, event tags, the tag
       of the last page flip. */
    if (dev->chip == SAVAGE_2000) {
        addr = dev->s2k_shadow & 0xfffffff0;
        if (!(dev->bci_ctrl & 0x00100000) || !addr)
            return;
        mem_writel_phys(addr, savage2000_status(dev));
        mem_writel_phys(addr + 4, savage_status2(dev));
        mem_writel_phys(addr + 8, dev->event_tag);
        mem_writel_phys(addr + 12, dev->flip_tag);
        return;
    }

    if (!(dev->shadow_ctrl & 1) || !addr)
        return;

    mem_writel_phys(addr, savage_status0(dev));
    mem_writel_phys(addr + 4, savage_status1(dev));
    mem_writel_phys(addr + 8, savage_status2(dev));
}

/* Savage2000: the page flip that was waiting has been taken, so its tag shows. S3's Direct3D
   drivers send it after a new start address when there are three buffers, and wait for the flip
   before the last one, or they draw in the buffer on the screen. */
static void
savage2000_flip_taken(savage_t *dev)
{
    if (!dev->flip_tag_wait || dev->pri_dirty)
        return;
    dev->flip_tag      = dev->flip_tag_next;
    dev->flip_tag_wait = 0;
    s3_savage_update_shadow(dev);
}

static uint32_t
s3_savage_mmio_readl_reg(savage_t *dev, uint32_t addr)
{
    if ((addr >= 0x8180) && (addr < 0x8380))
        return dev->streams[(addr - 0x8180) >> 2];

    switch (addr) {
        case 0x8128:
            return dev->write_mask;
        case 0x812c:
            return dev->read_mask;
        case 0x8168:
            return dev->gbd.offset;
        case 0x8504:
            return dev->subsys_stat | (savage_lpb_irq(dev) ? SUBSYS_LPB : 0) | (dev->subsys_cntl << 8);
        case 0x8508: /* Savage3D: FIFO status, every buffer empty */
            return (dev->chip == SAVAGE_3D) ? 0x1f : 0;
        case 0x850c:
            return dev->advfunc_cntl;
        case 0x816c:
            return dev->gbd.hi;

        case 0x48c00:
            return savage_status0(dev);
        /* The alternate status words. The Savage2000's: the overflow buffer's fill (19:0, in four
           dwords) and busy flags (20, 23), all 0 when idle; the scan line; the event tags. */
        case 0x48c60:
            if (dev->chip == SAVAGE_2000)
                return savage2000_status(dev);
            return (dev->chip == SAVAGE_4) ? S4_ALT_STATUS0_IDLE : 0;
        case 0x48c64:
            if (dev->chip == SAVAGE_2000)
                return savage_status2(dev);
            return (dev->chip == SAVAGE_4) ? (dev->event_tag & 0xffff) : 0;
        case 0x48c68:
            return (dev->chip == SAVAGE_2000) ? dev->event_tag : 0;
        case 0x48c6c:
            return (dev->chip == SAVAGE_2000) ? dev->flip_tag : 0;
        case 0x48c20:
            return dev->regs3d[0x3e];
        case 0x48c04:
            return savage_status1(dev);
        case 0x48c08:
            return savage_status2(dev);
        case 0x48c0c:
            return dev->shadow_ctrl;
        case 0x48c10:
            return dev->buf_thresh;
        case 0x48c14:
            /* Savage3D: 28:12 count the entries in the command buffer, none
               here (the BCI runs each command as it arrives). */
            return (dev->chip == SAVAGE_3D) ? (dev->cob & 0xe0000fff) : dev->cob;
        case 0x48c18:
            /* Savage3D: BE 3, OQE 2; CSU 1 is set by a threshold
               status update, which never happens with an empty buffer; the
               bus FIFO and overflow buffer counts 13:4 read 0. */
            return (dev->chip == SAVAGE_3D) ? (dev->bci_ctrl & 0x0c) : dev->bci_ctrl;
        case 0x48c40:
        case 0x48c44:
        case 0x48c48:
        case 0x48c4c:
        case 0x48c50:
        case 0x48c54:
            return dev->tiled_surf[(addr - 0x48c40) >> 2];

        default:
            if ((addr >= 0xff00) && (addr < 0xffc0) && dev->lpb)
                return savage_lpb_read(dev, addr);
            if (dev->chip == SAVAGE_3D) {
                int idx;

                idx = savage3d_mmio_index(addr);
                if (idx == 0x4e) /* CP 31: no macroblock waits in the first stage */
                    return dev->regs3d[idx] & 0x7fffffff;
                if (idx >= 0)
                    return dev->regs3d[idx];
                break;
            }
            if ((dev->chip == SAVAGE_2000) && (addr == 0x48a30))
                return dev->s2k_shadow;
            /* Savage4: the 3D registers, BCI 1Eh-39h at MM48584-485F0. */
            if ((dev->chip == SAVAGE_4) && (addr >= 0x48584) && (addr <= 0x485f0))
                return dev->regs3d[(addr - 0x4850c) >> 2];
            /* Savage4: the mastered data transfer registers, BCI 50h-57h. */
            if ((dev->chip == SAVAGE_4) && (addr >= 0x48a00) && (addr <= 0x48a1c))
                return dev->regs3d[0x50 + ((addr - 0x48a00) >> 2)];
            break;
    }

    return 0;
}

static void
s3_savage_mmio_writel_reg(savage_t *dev, uint32_t addr, uint32_t val)
{
    svga_t *svga = &dev->svga;

    if (savage_bci_log)
        pclog("MMW %05x %08x\n", addr, val);

    if ((addr >= 0x8180) && (addr < 0x8380)) {
        dev->streams[(addr - 0x8180) >> 2] = val;
        /* Beige (86Box PR 9505): what goes through a shadow to VSYNC. */
        if (savage_ss_is_shadowed(addr))
            dev->ss_dirty = 1;
        if (addr == 0x8180)
            dev->ps_ctrl_set = 1;
        if ((dev->chip >= SAVAGE_4) && ((addr == 0x81c0) || (addr == 0x81c4))) {
            dev->pri_dirty = 1;
            if ((dev->chip == SAVAGE_4) && (SREG(dev, 0x81c0) & 0x04000000)) { /* VS: VSYNC off, at once */
                dev->pri_fb[0] = SREG(dev, 0x81c0);
                dev->pri_fb[1] = SREG(dev, 0x81c4);
                dev->pri_dirty = 0;
            }
        }
        if ((addr == SS_DBL_BUF) && (dev->chip != SAVAGE_2000))
            savage_lpb_select(dev, val);
        if ((dev->chip == SAVAGE_3D) && ((addr == 0x81c0) || (addr == 0x81c4) || (addr == SS_DBL_BUF)))
            dev->flip_pending = (savage_primary_start(dev) != dev->disp_base);
        svga->fullchange                   = svga->monitor->mon_changeframecount;
        svga_recalctimings(svga);
        return;
    }

    switch (addr) {
        case 0x8128:
            dev->write_mask = val;
            break;
        case 0x812c:
            dev->read_mask = val;
            break;
        case 0x8168:
            dev->gbd.offset = val;
            break;
        case 0x850c: /* advanced function control: bit 15 the MS-1 tile mode */
            savage_gpu_sync(dev);
            dev->advfunc_cntl = val;
            break;
        case 0x8504: /* status bits written as 1 are acknowledged; 15:8 are the enables */
            dev->subsys_stat &= ~(val & 0xff);
            /* bit 7 clears the LPB's interrupts (both chips) */
            if ((val & SUBSYS_LPB) && dev->lpb)
                dev->lpb->regs[LPB_INTR] &= ~LPBI_STATUS;
            if (dev->chip == SAVAGE_3D) {
                /* Bit 15 is the 2D engine's software reset, not an enable;
                   25:24 enable those of the overflow buffer thresholds
                   (17:16), never reached. */
                dev->subsys_cntl = (val >> 8) & 0x7f;
                dev->cob_cntl    = (val >> 24) & 3;
            } else
                dev->subsys_cntl = (val >> 8) & 0xff;
            s3_savage_update_irq(dev);
            break;
        case 0x816c:
            /* The low bits are BCI control (enable, endianness, 64-bit BD). */
            dev->gbd.hi = val & ~0x0f;
            break;

        case 0x48c0c:
            dev->shadow_ctrl = val;
            s3_savage_update_shadow(dev);
            break;
        case 0x48c10:
            dev->buf_thresh = val;
            break;
        case 0x48c14:
            dev->cob = val;
            break;
        case 0x48c18:
            dev->bci_ctrl = (dev->chip == SAVAGE_3D) ? (val & 0x0c) : val;
            /* Savage2000: overflow buffer 21, shadow status 20, BCI 19 on, the buffer's place below. */
            if (dev->chip == SAVAGE_2000)
                s3_savage_update_shadow(dev);
            break;
        case 0x48c40:
        case 0x48c44:
        case 0x48c48:
        case 0x48c4c:
        case 0x48c50:
        case 0x48c54:
            if (dev->tiled_surf[(addr - 0x48c40) >> 2] != val) {
                dev->tiled_surf[(addr - 0x48c40) >> 2] = val;
                /* The Savage4 may scan out a tiled surface (Windows 2000). */
                if ((dev->chip == SAVAGE_4) && savage_primary_mmio(dev) && !(savage_primary_stride(dev) & 0x80000000)) {
                    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
                    svga_recalctimings(&dev->svga);
                }
            }
            break;
        case 0x48c20:
            dev->regs3d[0x3e] = val;
            break;

        default:
            if ((addr >= 0xff00) && (addr < 0xffc0) && dev->lpb) {
                savage_lpb_write(dev, addr, val);
                break;
            }
            if (dev->chip == SAVAGE_3D) {
                int idx;

                idx = savage3d_mmio_index(addr);
                if (idx >= 0) {
                    dev->regs3d[idx] = val;
                    savage3d_reg_written(dev, idx, val);
                    break;
                }
                s3_savage_log("MMIO write %05x = %08x\n", addr, val);
                break;
            }
            if ((dev->chip == SAVAGE_2000) && (addr == 0x48a30)) {
                dev->s2k_shadow = val;
                s3_savage_update_shadow(dev);
                break;
            }
            if ((dev->chip == SAVAGE_4) && (addr >= 0x48584) && (addr <= 0x485f0)) {
                savage4_reg_written(dev, (addr - 0x4850c) >> 2, val);
                dev->regs3d[(addr - 0x4850c) >> 2] = val;
                break;
            }
            if ((dev->chip == SAVAGE_4) && (addr >= 0x48a00) && (addr <= 0x48a1c)) {
                dev->regs3d[0x50 + ((addr - 0x48a00) >> 2)] = val;
                /* A command DMA started through MMIO (with the BCI off). */
                if ((addr == 0x48a00) && ((val & 7) == 4))
                    savage4_command_dma(dev, (val >> 3) & 0x3ffff);
                break;
            }
            s3_savage_log("MMIO write %05x = %08x\n", addr, val);
            break;
    }
}

static uint8_t
s3_savage_mmio_read_off(savage_t *dev, uint32_t addr)
{
    if ((addr >= 0x83b0) && (addr < 0x83e0))
        return s3_savage_in(addr & 0x3ff, dev);
    if ((addr >= 0x8000) && (addr < 0x8020)) /* PCI configuration space copy */
        return dev->pci_regs[addr & 0xff];

    return s3_savage_mmio_readl_reg(dev, addr & ~3) >> ((addr & 3) << 3);
}

/* Beige: an enabled ROM BAR inside the MMIO window takes the reads there:
   Creative's Savage4 flasher puts it at BAR0 + 30000h and reads the
   chip's ID through it. */
static int
savage4_rom_hit(savage_t *dev, uint32_t addr)
{
    return (dev->chip >= SAVAGE_4) && (dev->pci_regs[0x30] & 0x01) &&
           ((addr & 0xffff0000) == (((uint32_t) dev->pci_regs[0x32] << 16) | ((uint32_t) dev->pci_regs[0x33] << 24)));
}

static uint8_t
s3_savage_mmio_read(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    if (savage4_rom_hit(dev, addr))
        return savage4_flash_read(dev, addr & 0xffff);
    return s3_savage_mmio_read_off(dev, (addr - dev->mmio_base) & (dev->mmio_size - 1));
}

static uint16_t
s3_savage_mmio_readw(uint32_t addr, void *priv)
{
    return s3_savage_mmio_read(addr, priv) | (s3_savage_mmio_read(addr + 1, priv) << 8);
}

static uint32_t
s3_savage_mmio_readl_off(savage_t *dev, uint32_t addr)
{
    if ((addr >= 0x83b0) && (addr < 0x83e0))
        return s3_savage_mmio_read_off(dev, addr) | (s3_savage_mmio_read_off(dev, addr + 1) << 8) |
               (s3_savage_mmio_read_off(dev, addr + 2) << 16) | (s3_savage_mmio_read_off(dev, addr + 3) << 24);

    return s3_savage_mmio_readl_reg(dev, addr & ~3);
}

static uint32_t
s3_savage_mmio_readl(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    if (savage4_rom_hit(dev, addr))
        return s3_savage_mmio_readw(addr, priv) | (s3_savage_mmio_readw(addr + 2, priv) << 16);
    return s3_savage_mmio_readl_off(dev, (addr - dev->mmio_base) & (dev->mmio_size - 1));
}

static void
s3_savage_mmio_write_off(savage_t *dev, uint32_t addr, uint8_t val)
{
    if ((addr >= 0x83b0) && (addr < 0x83e0)) {
        s3_savage_out(addr & 0x3ff, val, dev);
        return;
    }

    if ((addr >= 0x10000) && (addr < 0x30000)) {
        if (savage_bci_log)
            pclog("BCIB %05x %02x\n", addr, val);
        return; /* The BCI only takes dwords. */
    }

    if (addr == 0x8504) {
        dev->subsys_stat &= ~val;
        s3_savage_update_irq(dev);
        return;
    }
    if (addr == 0x8505) {
        dev->subsys_cntl = (dev->chip == SAVAGE_3D) ? (val & 0x7f) : val;
        s3_savage_update_irq(dev);
        return;
    }
    if ((addr >= 0xff08) && (addr < 0xff0c) && dev->lpb) {
        /* The LPB status bits are written 1 to clear, the masks as they are. */
        int      shift = (addr & 3) << 3;
        uint32_t masks = dev->lpb->regs[LPB_INTR] & 0x03ff0000;

        if (shift >= 16)
            masks &= ~(0xffu << shift);
        savage_lpb_write(dev, 0xff08, masks | ((uint32_t) val << shift));
        return;
    }

    {
        uint32_t reg   = addr & ~3;
        int      shift = (addr & 3) << 3;
        uint32_t cur   = s3_savage_mmio_readl_reg(dev, reg);

        s3_savage_mmio_writel_reg(dev, reg, (cur & ~(0xff << shift)) | (val << shift));
    }
}

static void
s3_savage_mmio_writel_off(savage_t *dev, uint32_t addr, uint32_t val)
{
    if ((addr >= 0x10000) && (addr < 0x30000)) {
        s3_savage_bci_write(dev, val);
        return;
    }

    if ((addr >= 0x83b0) && (addr < 0x83e0)) {
        for (int i = 0; i < 4; i++)
            s3_savage_out((addr + i) & 0x3ff, val >> (i << 3), dev);
        return;
    }

    s3_savage_mmio_writel_reg(dev, addr & ~3, val);
}

static void
s3_savage_mmio_write(uint32_t addr, uint8_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    s3_savage_mmio_write_off(dev, (addr - dev->mmio_base) & (dev->mmio_size - 1), val);
}

static void
s3_savage_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  off = (addr - dev->mmio_base) & (dev->mmio_size - 1);

    if ((off >= 0x10000) && (off < 0x30000)) {
        if (savage_bci_log)
            pclog("BCIW %05x %04x\n", off, val);
        return;
    }

    s3_savage_mmio_write_off(dev, off, val & 0xff);
    s3_savage_mmio_write_off(dev, off + 1, val >> 8);
}

static void
s3_savage_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    s3_savage_mmio_writel_off(dev, (addr - dev->mmio_base) & (dev->mmio_size - 1), val);
}

/* Savage4: BAR 1's BCI window takes dwords only. */
static uint8_t
s3_savage_bci_window_read(UNUSED(uint32_t addr), UNUSED(void *priv))
{
    return 0xff;
}

static uint16_t
s3_savage_bci_window_readw(UNUSED(uint32_t addr), UNUSED(void *priv))
{
    return 0xffff;
}

static uint32_t
s3_savage_bci_window_readl(UNUSED(uint32_t addr), UNUSED(void *priv))
{
    return 0xffffffff;
}

static void
s3_savage_bci_window_write(UNUSED(uint32_t addr), UNUSED(uint8_t val), UNUSED(void *priv))
{
}

static void
s3_savage_bci_window_writew(UNUSED(uint32_t addr), UNUSED(uint16_t val), UNUSED(void *priv))
{
}

static void
s3_savage_bci_window_writel(UNUSED(uint32_t addr), uint32_t val, void *priv)
{
    s3_savage_bci_write((savage_t *) priv, val);
}

/* The old MMIO window: A0000-AFFFF = MMIO 0000-FFFF, B8000-BFFFF = MMIO 8000-FFFF. */
static uint32_t
s3_savage_old_mmio_off(savage_t *dev, uint32_t addr)
{
    if (dev->svga.crtc[0x53] & 0x20)
        return 0x8000 + (addr & 0x7fff);

    return addr & 0xffff;
}

static uint8_t
s3_savage_old_mmio_read(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    return s3_savage_mmio_read_off(dev, s3_savage_old_mmio_off(dev, addr));
}

static uint16_t
s3_savage_old_mmio_readw(uint32_t addr, void *priv)
{
    return s3_savage_old_mmio_read(addr, priv) | (s3_savage_old_mmio_read(addr + 1, priv) << 8);
}

static uint32_t
s3_savage_old_mmio_readl(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    return s3_savage_mmio_readl_off(dev, s3_savage_old_mmio_off(dev, addr));
}

static void
s3_savage_old_mmio_write(uint32_t addr, uint8_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    s3_savage_mmio_write_off(dev, s3_savage_old_mmio_off(dev, addr), val);
}

static void
s3_savage_old_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    s3_savage_old_mmio_write(addr, val & 0xff, priv);
    s3_savage_old_mmio_write(addr + 1, val >> 8, priv);
}

static void
s3_savage_old_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    s3_savage_mmio_writel_off(dev, s3_savage_old_mmio_off(dev, addr), val);
}

/* ------------------------------------------------------------------------ */
/* BCI 2D engine                                                            */
/* ------------------------------------------------------------------------ */

static savage_bd_t *
savage_bd(savage_t *dev, int which)
{
    switch (which) {
        case BD_PBD:
            return &dev->pbd;
        case BD_SBD:
            return &dev->sbd;
        default:
            return &dev->gbd;
    }
}

static inline int
savage_bd_bytespp(const savage_bd_t *bd)
{
    switch ((bd->hi >> 16) & 0xff) {
        case 16:
        case 15:
            return 2;
        case 24:
        case 32:
            return 4;
        default:
            return 1;
    }
}

static inline uint32_t
savage_bd_addr(const savage_t *dev, const savage_bd_t *bd, int x, int y, int bytespp)
{
    uint32_t stride = bd->hi & 0xffff;
    uint32_t tile   = (bd->hi >> 24) & 3;

    if (dev->chip == SAVAGE_2000) { /* format 1 is tiled; a tile is 128 bytes wide */
        if (tile)
            return savage2000_tiled_addr(bd->offset, (int) ((stride * bytespp + 127) >> 7), x * bytespp, y, bytespp) &
                dev->svga.vram_mask;
    } else if (tile >= 2) {
        int tiles = (int) ((stride + savage_tile_w(bytespp) - 1) / savage_tile_w(bytespp));

        return savage_tiled_addr(bd->offset, tiles, x * bytespp, y, bytespp) & dev->svga.vram_mask;
    }

    return (bd->offset + (y * stride + x) * bytespp) & dev->svga.vram_mask;
}

static inline uint32_t
savage_read_pixel(savage_t *dev, uint32_t addr, int bytespp)
{
    switch (bytespp) {
        case 1:
            return dev->svga.vram[addr];
        case 2:
            return *(uint16_t *) &dev->svga.vram[addr & ~1];
        default:
            return *(uint32_t *) &dev->svga.vram[addr & ~3];
    }
}

static inline void
savage_write_pixel(savage_t *dev, uint32_t addr, uint32_t val, int bytespp)
{
    switch (bytespp) {
        case 1:
            dev->svga.vram[addr] = val;
            break;
        case 2:
            *(uint16_t *) &dev->svga.vram[addr & ~1] = val;
            break;
        default:
            *(uint32_t *) &dev->svga.vram[addr & ~3] = val;
            break;
    }
    dev->svga.changedvram[addr >> 12] = dev->svga.monitor->mon_changeframecount;
}

static inline uint32_t
savage_rop(uint8_t rop, uint32_t p, uint32_t s, uint32_t d)
{
    uint32_t r = 0;

    switch (rop) {
        case 0x00:
            return 0;
        case 0xcc:
            return s;
        case 0xf0:
            return p;
        case 0xaa:
            return d;
        case 0xff:
            return 0xffffffff;
        case 0x55:
            return ~d;
        case 0x66:
            return s ^ d;
        case 0x5a:
            return p ^ d;
        case 0x88:
            return s & d;
        case 0xee:
            return s | d;
        case 0x33:
            return ~s;
        default:
            break;
    }

    for (int i = 0; i < 8; i++) {
        if (rop & (1 << i))
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
    }

    return r;
}

static int
savage_src_type(uint32_t cmd)
{
    return (cmd >> 5) & 0x0f;
}

static int
savage_pat_type(uint32_t cmd)
{
    return cmd & 0x0f;
}

static int
savage_dst_type(uint32_t cmd)
{
    return (cmd >> 10) & 7;
}

/* Source 1 = GBD, 2 = host color, 3 = host mono, 4-7 PBD, 8-B SBD; odd above 3 = mono. */
static int
savage_src_is_mono(int src)
{
    return (src == 3) || ((src >= 4) && (src & 1));
}

static int
savage_pat_is_mono(int pat)
{
    return (pat == 3) || ((pat >= 4) && (pat & 1));
}

static int
savage_src_bd(int src)
{
    if (src == 1)
        return BD_GBD;
    if ((src >= 4) && (src <= 7))
        return BD_PBD;
    if ((src >= 8) && (src <= 0x0b))
        return BD_SBD;
    return BD_NONE;
}

static int
savage_src_bd_new(int src)
{
    return (src == 6) || (src == 7) || (src == 0x0a) || (src == 0x0b);
}

static int
savage_dst_bd(uint32_t cmd)
{
    switch (savage_dst_type(cmd)) {
        case 2:
        case 3:
            return BD_PBD;
        case 4:
        case 5:
            return BD_SBD;
        default:
            return BD_GBD;
    }
}

static int
savage_dst_bd_new(uint32_t cmd)
{
    int d = savage_dst_type(cmd);

    return (d == 1) || (d == 3) || (d == 5);
}

/* Pattern pixel (px, py) of the 8x8 pattern. */
static uint32_t
savage_pattern(savage_t *dev, int px, int py, int bytespp, int *opaque)
{
    uint32_t cmd = dev->bci.cmd;
    int      pat = savage_pat_type(cmd);

    *opaque = 1;

    /* No pattern: the pattern is solid, the foreground colour (as upstream
       86Box's engine has it). Windows' greyed (disabled) text is an XOR with
       a solid brush (ROP 5Ah), an AND with the text's mono mask (88h) and the
       XOR again, twice (white one pixel down-right, then grey): with a zero
       pattern the XORs did nothing and the text came out black. */
    if (!pat)
        return dev->bci.p[P_COLOR0];

    /* Host colour pattern: 64 pixels sent after each rectangle (upstream
       86Box's engine, PK_COLOR). */
    if (pat == 2)
        return dev->bci.cpat[(py << 3) | px];

    if (pat == 3) { /* host mono: two dwords, one byte per row */
        uint8_t  row = (dev->bci.p[(py < 4) ? P_PAT0 : P_PAT1] >> ((py & 3) << 3)) & 0xff;
        int      bit = (row >> (7 - px)) & 1;

        if (!bit && (cmd & BCI_PAT_TRANSP))
            *opaque = 0;
        return bit ? dev->bci.p[P_COLOR0] : dev->bci.p[P_COLOR1];
    }

    if (pat >= 4) {
        savage_bd_t *bd = savage_bd(dev, (pat >= 8) ? BD_SBD : BD_PBD);

        if (savage_pat_is_mono(pat)) {
            uint8_t row = dev->svga.vram[(bd->offset + py) & dev->svga.vram_mask];
            int     bit = (row >> (7 - px)) & 1;

            if (!bit && (cmd & BCI_PAT_TRANSP))
                *opaque = 0;
            return bit ? dev->bci.p[P_COLOR0] : dev->bci.p[P_COLOR1];
        } else {
            uint32_t c = savage_read_pixel(dev, savage_bd_addr(dev, bd, px, py, bytespp), bytespp);

            if ((cmd & BCI_PAT_TRANSP) && (c == (dev->bci.p[P_COLOR0] & (bytespp == 4 ? 0xffffffff : ((1u << (bytespp * 8)) - 1)))))
                *opaque = 0;
            return c;
        }
    }

    return 0;
}

static inline int
savage_clipped(savage_t *dev, int x, int y)
{
    switch ((dev->bci.cmd >> 13) & 3) {
        case 0:
            return 0;
        case 2: /* left/right only */
            return (x < dev->bci.clip_l) || (x > dev->bci.clip_r);
        default:
            return (x < dev->bci.clip_l) || (x > dev->bci.clip_r) || (y < dev->bci.clip_t) || (y > dev->bci.clip_b);
    }
}

/* Draws one destination pixel; src is the source value, src_opaque 0 for a transparent source. */
static void
savage_put(savage_t *dev, savage_bd_t *dbd, int bytespp, int x, int y, uint32_t src, int src_opaque)
{
    uint32_t mask = (bytespp == 4) ? 0xffffffff : ((1u << (bytespp * 8)) - 1);
    uint32_t addr;
    uint32_t pat;
    uint32_t d;
    uint32_t r;
    int      pat_opaque;
    uint8_t  rop = (dev->bci.cmd >> 16) & 0xff;

    if ((x < 0) || (y < 0) || savage_clipped(dev, x, y) || !src_opaque)
        return;

    pat = savage_pattern(dev, x & 7, y & 7, bytespp, &pat_opaque);
    if (!pat_opaque)
        return;

    addr = savage_bd_addr(dev, dbd, x, y, bytespp);
    d    = savage_read_pixel(dev, addr, bytespp);
    r    = savage_rop(rop, pat, src, d);
    r    = (r & dev->write_mask) | (d & ~dev->write_mask);

    savage_write_pixel(dev, addr, r & mask, bytespp);
}

static uint32_t
savage_color_mask(int bytespp)
{
    return (bytespp == 4) ? 0xffffffff : ((1u << (bytespp * 8)) - 1);
}

/* Rectangle with a source in video memory or a solid color. */
static void
savage_rect(savage_t *dev)
{
    uint32_t     cmd     = dev->bci.cmd;
    int          src     = savage_src_type(cmd);
    savage_bd_t *dbd     = savage_bd(dev, savage_dst_bd(cmd));
    int          bytespp = savage_bd_bytespp(dbd);
    uint32_t     cmask   = savage_color_mask(bytespp);
    int          w       = dev->bci.p[P_WH] & 0xfff;
    int          h       = (dev->bci.p[P_WH] >> 16) & 0xfff;
    int          dx      = (int16_t) (dev->bci.p[P_DST_XY] & 0xffff);
    int          dy      = (int16_t) (dev->bci.p[P_DST_XY] >> 16);
    int          sx      = (int16_t) (dev->bci.p[P_SRC_XY] & 0xffff);
    int          sy      = (int16_t) (dev->bci.p[P_SRC_XY] >> 16);
    int          xdir    = (cmd & BCI_X_POSITIVE) ? 1 : -1;
    int          ydir    = (cmd & BCI_Y_POSITIVE) ? 1 : -1;
    int          sbd_n   = savage_src_bd(src);
    savage_bd_t *sbd     = (sbd_n != BD_NONE) ? savage_bd(dev, sbd_n) : NULL;
    int          sbpp    = sbd ? savage_bd_bytespp(sbd) : bytespp;

    s3_savage_log("BCI rect %08x src %08x dst %08x wh %08x\n", cmd, dev->bci.p[P_SRC_XY], dev->bci.p[P_DST_XY], dev->bci.p[P_WH]);

    /* A solid fill (the Direct3D driver's clears): what savage_put would
       do, without the pattern, ROP and read of every pixel. */
    if (!sbd && !savage_pat_type(cmd) && (((cmd >> 16) & 0xff) == 0xcc) && ((dev->write_mask & cmask) == cmask)) {
        uint32_t s = dev->bci.p[P_COLOR0] & cmask;

        for (int yy = 0; yy < h; yy++) {
            for (int xx = 0; xx < w; xx++) {
                int x = dx + xx * xdir;
                int y = dy + yy * ydir;

                if ((x >= 0) && (y >= 0) && !savage_clipped(dev, x, y))
                    savage_write_pixel(dev, savage_bd_addr(dev, dbd, x, y, bytespp), s, bytespp);
            }
        }
        return;
    }

    for (int yy = 0; yy < h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            int      x      = dx + xx * xdir;
            int      y      = dy + yy * ydir;
            uint32_t s      = dev->bci.p[P_COLOR0] & cmask;
            int      opaque = 1;

            if (sbd) {
                int ssx = sx + xx * xdir;
                int ssy = sy + yy * ydir;

                if (savage_src_is_mono(src)) {
                    uint32_t stride_bytes = ((sbd->hi & 0xffff) + 7) >> 3;
                    uint8_t  byte         = dev->svga.vram[(sbd->offset + ssy * stride_bytes + (ssx >> 3)) & dev->svga.vram_mask];
                    int      bit          = (byte >> (7 - (ssx & 7))) & 1;

                    s = (bit ? dev->bci.p[P_COLOR0] : dev->bci.p[P_COLOR1]) & cmask;
                    if (!bit && (cmd & BCI_SRC_TRANSP))
                        opaque = 0;
                } else {
                    s = savage_read_pixel(dev, savage_bd_addr(dev, sbd, ssx, ssy, sbpp), sbpp) & cmask;
                    if ((cmd & BCI_SRC_TRANSP) && (s == (dev->bci.p[P_COLOR0] & cmask)))
                        opaque = 0;
                }
            }

            savage_put(dev, dbd, bytespp, x, y, s, opaque);
        }
    }
}

/* One line of host data has arrived. */
static void
savage_host_line(savage_t *dev)
{
    uint32_t     cmd     = dev->bci.cmd;
    savage_bd_t *dbd     = savage_bd(dev, savage_dst_bd(cmd));
    int          bytespp = savage_bd_bytespp(dbd);
    uint32_t     cmask   = savage_color_mask(bytespp);
    int          y       = dev->bci.y + ((cmd & BCI_Y_POSITIVE) ? dev->bci.line : -dev->bci.line);
    const uint8_t *buf   = (const uint8_t *) dev->bci.line_buf;

    for (int xx = 0; xx < dev->bci.w; xx++) {
        uint32_t s;
        int      opaque = 1;

        if (dev->bci.mono) {
            int bit = (buf[xx >> 3] >> (7 - (xx & 7))) & 1;

            s = (bit ? dev->bci.p[P_COLOR0] : dev->bci.p[P_COLOR1]) & cmask;
            if (!bit && (cmd & BCI_SRC_TRANSP))
                opaque = 0;
        } else {
            switch (bytespp) {
                case 1:
                    s = buf[xx];
                    break;
                case 2:
                    s = ((const uint16_t *) buf)[xx];
                    break;
                default:
                    s = ((const uint32_t *) buf)[xx];
                    break;
            }
            if ((cmd & BCI_SRC_TRANSP) && (s == (dev->bci.p[P_COLOR0] & cmask)))
                opaque = 0;
        }

        savage_put(dev, dbd, bytespp, dev->bci.x + xx, y, s, opaque);
    }
}

static void
savage_line(savage_t *dev)
{
    uint32_t     cmd     = dev->bci.cmd;
    savage_bd_t *dbd     = savage_bd(dev, savage_dst_bd(cmd));
    int          bytespp = savage_bd_bytespp(dbd);
    uint32_t     color   = dev->bci.p[P_COLOR0] & savage_color_mask(bytespp);
    int          x       = (int16_t) (dev->bci.p[P_DST_XY] & 0xffff);
    int          y       = (int16_t) (dev->bci.p[P_DST_XY] >> 16);
    int          k1      = (int16_t) (dev->bci.p[P_LINE_K] >> 16);
    int          k2      = (int16_t) (dev->bci.p[P_LINE_K] & 0xffff);
    uint32_t     e_dw    = dev->bci.p[P_LINE_E];
    int          err     = (int16_t) (e_dw >> 16);
    int          len     = e_dw & 0xfff;
    int          xp      = !!(e_dw & 0x4000);
    int          yp      = !!(e_dw & 0x8000);
    int          ymajor  = !!(e_dw & 0x2000);
    int          count   = len + (((cmd >> 24) & 0xfc) == 0x5c ? 1 : 0);

    for (int i = 0; i < count; i++) {
        savage_put(dev, dbd, bytespp, x, y, color, 1);

        if (ymajor) {
            y += yp ? 1 : -1;
            if (err >= 0) {
                x += xp ? 1 : -1;
                err += k2;
            } else
                err += k1;
        } else {
            x += xp ? 1 : -1;
            if (err >= 0) {
                y += yp ? 1 : -1;
                err += k2;
            } else
                err += k1;
        }
    }
}

static void
savage_glyph(savage_t *dev)
{
    uint32_t     cmd     = dev->bci.cmd;
    savage_bd_t *dbd     = savage_bd(dev, savage_dst_bd(cmd));
    int          bytespp = savage_bd_bytespp(dbd);
    uint32_t     cmask   = savage_color_mask(bytespp);
    int          w       = dev->bci.glyph_w;
    int          bpl     = (w + 7) >> 3;

    for (int yy = 0; yy < dev->bci.glyph_h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            uint32_t bitpos = dev->bci.glyph_bitpacked ? (yy * w + xx) : (yy * bpl * 8 + xx);
            uint32_t byte   = bitpos >> 3;
            int      bit;

            if (byte >= sizeof(dev->bci.glyph_buf))
                return;
            bit = (dev->bci.glyph_buf[byte] >> (7 - (bitpos & 7))) & 1;

            if (bit)
                savage_put(dev, dbd, bytespp, dev->bci.glyph_x + xx, dev->bci.glyph_y + yy, dev->bci.p[P_COLOR0] & cmask, 1);
            else if (!(cmd & BCI_SRC_TRANSP))
                savage_put(dev, dbd, bytespp, dev->bci.glyph_x + xx, dev->bci.glyph_y + yy, dev->bci.p[P_COLOR1] & cmask, 1);
        }
    }
}

static int
savage_cmd_class(uint32_t cmd)
{
    return cmd >> 27;
}

/* A rectangle's parameters are complete: draw it or start its host data. */
static void
savage_packet_done(savage_t *dev)
{
    uint32_t cmd = dev->bci.cmd;
    int      cls = savage_cmd_class(cmd);
    int      src = savage_src_type(cmd);

    dev->bci.state = BCI_IDLE;

    switch (cls) {
        case 0x09: /* rectangle */
            /* Pattern type 2: the 8x8 colour pattern follows every rectangle,
               continuations included, as the mono one (type 3) does in P_PAT0/1. */
            if ((savage_pat_type(cmd) == 2) && !dev->bci.cpat_left) {
                int bytespp = savage_bd_bytespp(savage_bd(dev, savage_dst_bd(cmd)));

                dev->bci.cpat_left = (64 * bytespp + 3) >> 2;
                dev->bci.cpat_n    = 0;
                dev->bci.state     = BCI_CPAT;
                return;
            }
            dev->bci.cpat_left = 0;
            if ((src == 2) || (src == 3)) {
                savage_bd_t *dbd     = savage_bd(dev, savage_dst_bd(cmd));
                int          bytespp = savage_bd_bytespp(dbd);

                dev->bci.x    = (int16_t) (dev->bci.p[P_DST_XY] & 0xffff);
                dev->bci.y    = (int16_t) (dev->bci.p[P_DST_XY] >> 16);
                dev->bci.w    = dev->bci.p[P_WH] & 0xfff;
                dev->bci.h    = (dev->bci.p[P_WH] >> 16) & 0xfff;
                dev->bci.mono = (src == 3);
                /* Beige: mono host data is packed as an image across the plane:
                   each scanline starts on the next byte and only the whole image
                   is padded to a dword (upstream 86Box 34ab22f8d, from SciTech
                   SNAP's 20x20 mono rectangle in 15 dwords). A single scanline
                   takes the same dwords either way; a multi-row mono bitmap --
                   Windows' greyed (disabled) text, drawn with DrawState -- read a
                   dword per row ate the commands after it. */
                dev->bci.mono_left = (dev->bci.h * ((dev->bci.w + 7) >> 3) + 3) >> 2;
                dev->bci.mono_pos  = 0;
                if (dev->bci.mono)
                    dev->bci.dwords_per_line = (dev->bci.w + 31) >> 5;
                else
                    dev->bci.dwords_per_line = (dev->bci.w * bytespp + 3) >> 2;
                if (dev->bci.dwords_per_line > (int) (sizeof(dev->bci.line_buf) / 4))
                    dev->bci.dwords_per_line = sizeof(dev->bci.line_buf) / 4;
                dev->bci.line  = 0;
                dev->bci.dword = 0;
                if (savage_bci_log)
                    pclog("BCI host rect %08x: %dx%d at %d,%d, %d bytes/px, %d dwords a line, mono %d (%d dwords)\n", cmd,
                          dev->bci.w, dev->bci.h, dev->bci.x, dev->bci.y, bytespp, dev->bci.dwords_per_line, dev->bci.mono,
                          dev->bci.mono_left);
                if (dev->bci.w && dev->bci.h && dev->bci.dwords_per_line)
                    dev->bci.state = BCI_HOSTDATA;
            } else if (!savage2000_rt_rect(dev))
                savage_rect(dev);
            break;

        case 0x0b: /* line */
            savage_line(dev);
            break;

        case 0x0c:
        case 0x0d: /* text: glyphs follow */
            dev->bci.state = BCI_TEXT_XY;
            break;

        default:
            break;
    }
}

static void
savage_add_slot(savage_t *dev, int slot)
{
    dev->bci.slots[dev->bci.nslots++] = slot;
}

static void
savage_start_command(savage_t *dev, uint32_t cmd)
{
    int cls = savage_cmd_class(cmd);
    int src = savage_src_type(cmd);
    int pat = savage_pat_type(cmd);
    int colors;

    s3_savage_log("BCI cmd %08x\n", cmd);
    dev->bci.cmd    = cmd;
    dev->bci.nslots = 0;
    dev->bci.slot   = 0;

    /* Bitmap descriptors: source, destination, pattern (as both drivers send them). */
    if (savage_src_bd_new(src))
        savage_add_slot(dev, P_SRC_BD_LO), savage_add_slot(dev, P_SRC_BD_HI);
    if (savage_dst_bd_new(cmd))
        savage_add_slot(dev, P_DST_BD_LO), savage_add_slot(dev, P_DST_BD_HI);
    if ((pat == 6) || (pat == 7) || (pat == 0x0a) || (pat == 0x0b))
        savage_add_slot(dev, P_PAT_BD_LO), savage_add_slot(dev, P_PAT_BD_HI);

    if (cls == 0x08) { /* NOP: may only load descriptors */
        dev->bci.first_coord = dev->bci.nslots;
        if (!dev->bci.nslots)
            return;
        dev->bci.state = BCI_PARAMS;
        return;
    }

    /* Lines carry their clip rectangle as rectangles do (S3's Windows 9x drivers). */
    switch ((cmd >> 13) & 3) {
        case 2:
            savage_add_slot(dev, P_CLIP_LR);
            break;
        case 3:
            savage_add_slot(dev, P_CLIP_TL), savage_add_slot(dev, P_CLIP_BR);
            break;
        default:
            break;
    }

    /* A line whose raster operation takes no colour (0, 1, D, not D) has no colour word on the
       Savage4, though its command says so (S3's Windows 98 driver, R2_NOT); the Savage3D's driver
       sends one. */
    const uint8_t rop      = (cmd >> 16) & 0xff;
    const int     no_color = (cls == 0x0b) && (dev->chip == SAVAGE_4) && (rop == ((rop & 3) * 0x55));

    if ((cmd & BCI_CS) && !no_color) {
        if (savage_src_is_mono(src) || savage_pat_is_mono(pat) || (cls == 0x0c) || (cls == 0x0d))
            colors = ((cmd & (BCI_SRC_TRANSP | BCI_PAT_TRANSP)) || (cls == 0x0c) || (cls == 0x0d)) ? 1 : 2;
        else
            colors = 1;
        /* Opaque text sends a background color too. */
        if (((cls == 0x0c) || (cls == 0x0d)) && !(cmd & BCI_SRC_TRANSP))
            colors = 2;
        savage_add_slot(dev, P_COLOR0);
        if (colors == 2)
            savage_add_slot(dev, P_COLOR1);
    }

    /* Savage2000: a pattern in a bitmap has a word of its own: once, before the rectangles, when there
       is no source bitmap; after the destination when there is one. S3's Windows 9x driver always sends
       0 in it, so what it moves is not known (the pattern's origin, from its place). */
    if ((dev->chip == SAVAGE_2000) && (cls == 0x09) && (pat >= 4) && (savage_src_bd(src) == BD_NONE))
        savage_add_slot(dev, P_PAT_XY);

    dev->bci.first_coord = dev->bci.nslots;

    switch (cls) {
        case 0x09: /* rectangle */
            if (savage_src_bd(src) != BD_NONE)
                savage_add_slot(dev, P_SRC_XY);
            savage_add_slot(dev, P_DST_XY);
            if ((dev->chip == SAVAGE_2000) && (pat >= 4) && (savage_src_bd(src) != BD_NONE))
                savage_add_slot(dev, P_PAT_XY);
            savage_add_slot(dev, P_WH);
            if (pat == 3)
                savage_add_slot(dev, P_PAT0), savage_add_slot(dev, P_PAT1);
            break;
        case 0x0b: /* line */
            savage_add_slot(dev, P_DST_XY);
            savage_add_slot(dev, P_LINE_K);
            savage_add_slot(dev, P_LINE_E);
            break;
        default:
            break;
    }

    if (dev->bci.nslots)
        dev->bci.state = BCI_PARAMS;
    else
        savage_packet_done(dev);
}

static void
savage_param(savage_t *dev, uint32_t val)
{
    int slot = dev->bci.slots[dev->bci.slot++];

    dev->bci.p[slot] = val;

    switch (slot) {
        case P_SRC_BD_HI:
            savage_bd(dev, savage_src_bd(savage_src_type(dev->bci.cmd)))->offset = dev->bci.p[P_SRC_BD_LO];
            savage_bd(dev, savage_src_bd(savage_src_type(dev->bci.cmd)))->hi     = val;
            break;
        case P_DST_BD_HI:
            savage_bd(dev, savage_dst_bd(dev->bci.cmd))->offset = dev->bci.p[P_DST_BD_LO];
            savage_bd(dev, savage_dst_bd(dev->bci.cmd))->hi     = val;
            break;
        case P_PAT_BD_HI:
            savage_bd(dev, (savage_pat_type(dev->bci.cmd) >= 8) ? BD_SBD : BD_PBD)->offset = dev->bci.p[P_PAT_BD_LO];
            savage_bd(dev, (savage_pat_type(dev->bci.cmd) >= 8) ? BD_SBD : BD_PBD)->hi     = val;
            break;
        case P_CLIP_LR:
            dev->bci.clip_l = val & 0xfff;
            dev->bci.clip_r = (val >> 16) & 0xfff;
            dev->bci.clip_t = 0;
            dev->bci.clip_b = 0xfff;
            break;
        case P_CLIP_TL:
            dev->bci.clip_l = val & 0xfff;
            dev->bci.clip_t = (val >> 16) & 0xfff;
            break;
        case P_CLIP_BR:
            dev->bci.clip_r = val & 0xfff;
            dev->bci.clip_b = (val >> 16) & 0xfff;
            break;
        default:
            break;
    }

    if (dev->bci.slot >= dev->bci.nslots)
        savage_packet_done(dev);
}

static void
savage_text_dword(savage_t *dev, uint32_t val)
{
    switch (dev->bci.state) {
        case BCI_TEXT_XY:
            dev->bci.glyph_x = (int16_t) (val & 0xffff);
            dev->bci.glyph_y = (int16_t) (val >> 16);
            dev->bci.glyph_hdr_n = 0;
            dev->bci.state   = BCI_TEXT_HEADER;
            break;

        case BCI_TEXT_HEADER:
            if ((dev->chip >= SAVAGE_4) && (dev->bci.cmd & BCI_TEXT_WIDE_HDR)) {
                /* Savage4, command bit 26 (67h, 6Ch): a four-dword glyph
                   header, x offset and y offset (signed; the glyph's top-left
                   pixel is the origin plus the offsets), width and height.
                   S3's Savage4 Windows NT 4 driver sends it besides 63h
                   (86Box PR 9222). Not known for the Savage3D. */
                dev->bci.glyph_hdr[dev->bci.glyph_hdr_n++] = (int32_t) val;
                if (dev->bci.glyph_hdr_n < 4)
                    break;
                dev->bci.glyph_x += dev->bci.glyph_hdr[0];
                dev->bci.glyph_y += dev->bci.glyph_hdr[1];
                dev->bci.glyph_w = dev->bci.glyph_hdr[2] & 0xfff;
                dev->bci.glyph_h = dev->bci.glyph_hdr[3] & 0xfff;
            } else {
                /* The DIB engine's glyph header, as the Win9x driver copies it:
                   x origin, y origin (above the baseline), width, height. */
                dev->bci.glyph_x += (int8_t) (val & 0xff);
                dev->bci.glyph_y -= (int8_t) ((val >> 8) & 0xff);
                dev->bci.glyph_w = (val >> 16) & 0xff;
                dev->bci.glyph_h = (val >> 24) & 0xff;
            }
            dev->bci.glyph_bitpacked = (savage_cmd_class(dev->bci.cmd) == 0x0d);
            if (dev->bci.glyph_bitpacked)
                dev->bci.glyph_dwords = (dev->bci.glyph_w * dev->bci.glyph_h + 31) >> 5;
            else
                dev->bci.glyph_dwords = (((dev->bci.glyph_w + 7) >> 3) * dev->bci.glyph_h + 3) >> 2;
            dev->bci.glyph_pos = 0;
            if (dev->bci.glyph_dwords)
                dev->bci.state = BCI_TEXT_DATA;
            else
                dev->bci.state = BCI_TEXT_XY;
            break;

        case BCI_TEXT_DATA:
            if ((dev->bci.glyph_pos * 4 + 4) <= sizeof(dev->bci.glyph_buf))
                *(uint32_t *) &dev->bci.glyph_buf[dev->bci.glyph_pos * 4] = val;
            if (++dev->bci.glyph_pos >= dev->bci.glyph_dwords) {
                savage_glyph(dev);
                dev->bci.state = BCI_TEXT_XY;
            }
            break;

        default:
            break;
    }
}

static void
savage_set_register(savage_t *dev, int index, uint32_t val)
{
    uint32_t addr;

    /* The streams registers: A0h-BFh are MM8180-81FC on both chips. Then the
       Savage4 (86Box PR 9505) has C0h-C6h MM8200-8218 and C7h-C9h
       MM8300-8308; the Savage3D C0h/C1h MM8200/8204, C2h/C3h
       MM8210/8214 and C4h-C6h MM8300-8308. */
    if ((index >= 0xa0) && (index <= 0xbf))
        addr = 0x8180 + ((index - 0xa0) << 2);
    else if ((dev->chip == SAVAGE_4) && (index >= 0xc0) && (index <= 0xc6))
        addr = 0x8200 + ((index - 0xc0) << 2);
    else if ((dev->chip == SAVAGE_4) && (index >= 0xc7) && (index <= 0xc9))
        addr = 0x8300 + ((index - 0xc7) << 2);
    else if ((dev->chip == SAVAGE_3D) && (index >= 0xc0) && (index <= 0xc6)) {
        static const uint16_t s3d_c0[7] = { 0x8200, 0x8204, 0x8210, 0x8214, 0x8300, 0x8304, 0x8308 };

        addr = s3d_c0[index - 0xc0];
    } else {
        switch (index) {
            /* Beige: background and foreground colours, for commands that send
               none of their own (SciTech SNAP loads them here before its
               fills; upstream 86Box 34ab22f8d). */
            case 0xd5:
                dev->bci.p[P_COLOR1] = val;
                return;
            case 0xd6:
                dev->bci.p[P_COLOR0] = val;
                return;
            case 0xd7:
                addr = 0x8128;
                break;
            case 0xd8:
                addr = 0x812c;
                break;
            case 0xe0:
                dev->gbd.offset = val;
                return;
            case 0xe1:
                dev->gbd.hi = val;
                return;
            case 0xe2:
                dev->pbd.offset = val;
                return;
            case 0xe3:
                dev->pbd.hi = val;
                return;
            case 0xe4:
                dev->sbd.offset = val;
                return;
            case 0xe5:
                dev->sbd.hi = val;
                return;
            default: /* 3D registers (texture, Z, destination, scissors) */
                if (dev->chip == SAVAGE_4)
                    savage4_reg_written(dev, index & 0xff, val);
                dev->regs3d[index & 0xff] = val;
                if (dev->chip == SAVAGE_3D)
                    savage3d_reg_written(dev, index & 0xff, val);
                return;
        }
    }

    s3_savage_mmio_writel_reg(dev, addr, val);
}

/* Savage2000: the registers have 16-bit numbers, the unit in 15:12 and the register's offset in the
   unit's page, in dwords, below. Unit 3 is the 2D engine's page (304Ah is MM8128, the write mask),
   5 the streams processor's (5070h is MM81C0), 4 the 3D engine; the others are in the page of the
   control registers (0308h is MM48C20, 1280h MM48A00). */
static void
savage2000_set_register(savage_t *dev, uint32_t index, uint32_t val)
{
    uint32_t off = (index & 0xfff) << 2;

    dev->s2k_regs[index & 0x7fff] = val;
    if (((index >> 12) == 3) || ((index >> 12) == 5))
        s3_savage_mmio_writel_reg(dev, 0x8000 + off, val);
    else if ((index >> 12) != 4) {
        s3_savage_mmio_writel_reg(dev, 0x48000 + off, val);
        if (index == 0x224a)
            savage2000_mc_macroblock(dev, val);
        else if ((index == 0x1280) && ((val & 3) == 2))
            savage2000_mc_data(dev);
    } else {
        if ((index <= 0x4130) || (index == 0x4164) || (index == 0x416e) || (index == 0x416f) || (index == 0x4181))
            dev->s2k_tl_dirty = 1;
        if (index > 0x4130)
            dev->s2k_3d_dirty = 1;
    }
}

/* ------------------------------------------------------------------------ */
/* Savage3D: mastered image transfer, motion compensation, scaling engine   */
/* ------------------------------------------------------------------------ */

/* Mastered image transfer: the control register (5Eh)
   starts it. TD (bit 31) 0 copies system memory to the frame buffer, 1 the
   frame buffer to system memory; 22:3 count QWords less one, as S3's VxD
   programs it (MIT copies of LPB fields to system memory). The addresses
   are QWord-aligned: an offset in the frame buffer, a bus address in system
   (PCI or AGP) memory. */
static void
savage3d_mit(savage_t *dev)
{
    uint32_t ctrl  = dev->regs3d[0x5e];
    uint32_t src   = dev->regs3d[0x58] & ~7;
    uint32_t dst   = dev->regs3d[0x59] & ~7;
    int      tofb  = !(ctrl & 0x80000000);
    uint32_t count = (((ctrl >> 3) & 0xfffff) + 1) << 1;

    savage_gpu_sync(dev);
    for (uint32_t i = 0; i < count; i++, src += 4, dst += 4) {
        uint32_t v = savage_3d_read(dev, tofb, src, 4);

        if (tofb) {
            uint32_t a = dst & dev->svga.vram_mask & ~3;

            *(uint32_t *) &dev->svga.vram[a] = v;
            dev->svga.changedvram[a >> 12]   = dev->svga.monitor->mon_changeframecount;
        } else
            mem_writel_phys(dst, v);
    }
}

/* The video scaling engine, as far as S3's Win9x driver
   uses it: it shrinks a packed 4:2:2 overlay surface into a second buffer
   and shows that one, the streams processor only enlarging. Writing the
   control register (6Fh) starts it. 66h the source (bit 0: system memory),
   6Dh 15:3 its stride in QWords, 63h 26:16 its lines less one, 6Ah/6Bh 15:0
   Ws/Wd and Hs/Hd (4.12 shrinking, 0.16 enlarging, 6Fh bits 20/19), 6Ch the
   destination's size less one (the driver's values),
   6Fh 14:8 and 6:0 the first position's fraction, 15 and 7 a start at -1.
   The destination is the primary bitmap descriptor: no register of the
   engine names one, and it is what the driver sets for it. Inferred too:
   each result is the mean of the source it covers (the engine takes both
   ratios, so it accumulates and divides). Not done: the other formats, the
   DVD subpicture, tiled and field-mode sources, colour adjustment. */
static uint8_t
savage3d_vse_mean(savage_t *dev, int sys, uint32_t base, uint32_t stride, int step, int64_t x, int64_t y,
                  uint32_t w, uint32_t h, int max_x, int max_y)
{
    uint64_t sum = 0;

    for (int64_t q = y, qn; q < (y + h); q = qn) {
        const int sl = (int) MAX(MIN(q >> 16, max_y), 0);

        qn = MIN(((q >> 16) + 1) * 65536, y + h);
        for (int64_t p = x, pn; p < (x + w); p = pn) {
            const int sx = (int) MAX(MIN(p >> 16, max_x), 0);

            pn = MIN(((p >> 16) + 1) * 65536, x + w);
            sum += (uint64_t) (pn - p) * (uint64_t) (qn - q) *
                   savage_3d_read(dev, sys, base + (uint32_t) sl * stride + (uint32_t) (sx * step), 1);
        }
    }
    return (uint8_t) ((sum + (((uint64_t) w * h) >> 1)) / ((uint64_t) w * h));
}

static void
savage3d_vse(savage_t *dev)
{
    const uint32_t *r      = dev->regs3d;
    const uint32_t  ctrl   = r[0x6f];
    const int       sys    = r[0x66] & 1;
    const uint32_t  src    = sys ? (r[0x66] & ~7u) : (r[0x66] & 0x00fffff8);
    const uint32_t  stride = r[0x6d] & 0xfff8;
    const int       max_y  = (r[0x63] >> 16) & 0x7ff;
    const int       dw     = (r[0x6c] & 0x7ff) + 1;
    const int       dh     = ((r[0x6c] >> 16) & 0x7ff) + 1;
    uint32_t        xs     = r[0x6a] & 0xffff;
    uint32_t        ys     = r[0x6b] & 0xffff;
    const int64_t   x0     = ((int64_t) ((ctrl >> 8) & 0x7f) << 9) - ((ctrl & 0x8000) ? 65536 : 0);
    const int64_t   y0     = ((int64_t) (ctrl & 0x7f) << 9) - ((ctrl & 0x80) ? 65536 : 0);

    if ((((ctrl >> 25) & 3) != 1) || (((ctrl >> 23) & 3) != 1) || (r[0x6d] & 5) || (stride < 4) || !xs || !ys) {
        s3_savage_log("Savage3D: scaled image transfer %08x, stride %08x: not emulated\n", ctrl, r[0x6d]);
        return;
    }
    if (!(ctrl & 0x00100000))
        xs <<= 4;
    if (!(ctrl & 0x00080000))
        ys <<= 4;

    savage_gpu_sync(dev);
    for (int y = 0; y < dh; y++) {
        const int64_t sy = y0 + (int64_t) y * ys;

        for (int x = 0; x < dw; x++) {
            const uint32_t d = savage_bd_addr(dev, &dev->pbd, x, y, 2);

            dev->svga.vram[d] = savage3d_vse_mean(dev, sys, src, stride, 2, x0 + (int64_t) x * xs, sy, xs, ys,
                                                  (int) (stride >> 1) - 1, max_y);
            /* Cb over an even pixel, Cr over an odd one: the pair's span. */
            dev->svga.vram[(d + 1) & dev->svga.vram_mask] =
                savage3d_vse_mean(dev, sys, src + ((x & 1) ? 3 : 1), stride, 4, (x0 >> 1) + (int64_t) (x >> 1) * xs,
                                  sy, xs, ys, (int) (stride >> 2) - 1, max_y);
            dev->svga.changedvram[d >> 12] = dev->svga.monitor->mon_changeframecount;
        }
    }
}

/* A Savage3D register written by the BCI or through MMIO. Motion compensation
   (40h-50h: a macroblock starts with 4Eh) is registers only: its engine is
   not emulated, and reads idle in status word 0. */
static void
savage3d_reg_written(savage_t *dev, int index, uint32_t val)
{
    switch (index) {
        case 0x1a: /* TexAddr: the texture surface tag, status word 1 31:16 */
            dev->tex_tag++;
            break;
        case 0x5e:
            savage3d_mit(dev);
            break;
        case 0x4e:
            s3_savage_log("Savage3D: macroblock %08x (motion compensation not emulated)\n", val);
            break;
        case 0x6f:
            savage3d_vse(dev);
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------ */
/* 3D engine (GX3): DrawPrimitive triangles                                 */
/* ------------------------------------------------------------------------ */

/* 3D register indices (SetRegister). */
#define R3D_TEX_PAL_ADDR 0x18
#define R3D_TEX_XPR_CLR  0x19
#define R3D_TEX_ADDR     0x1a
#define R3D_TEX_DESCR    0x1b
#define R3D_TEX_CTRL     0x1c
#define R3D_DRAW_CTRL    0x31
#define R3D_ZBUF_CTRL    0x32
#define R3D_ZBUF_OFFSET  0x33
#define R3D_DST_CTRL     0x34
#define R3D_SCISSOR_TL   0x35
#define R3D_SCISSOR_BR   0x36

/* Savage4 3D register indices (BCI; MMIO 4850Ch + 4 x index). */
#define S4_DRAW_LOCAL   0x1e
#define S4_TEX_PAL      0x1f
#define S4_TEX_CTRL0    0x20 /* 21h: texture 1 */
#define S4_TEX_ADDR0    0x22 /* 23h: texture 1 */
#define S4_TEX_BLEND0   0x24 /* 25h: stage 1 */
#define S4_TEX_XPR      0x26
#define S4_TEX_DESCR    0x27
#define S4_FOG_TABLE    0x28 /* 28h-2Fh */
#define S4_FOG_CTRL     0x30
#define S4_STENCIL      0x31
#define S4_ZBUF_CTRL    0x32
#define S4_ZBUF_OFFSET  0x33
#define S4_DST_CTRL     0x34
#define S4_DRAW_CTRL0   0x35
#define S4_DRAW_CTRL1   0x36
#define S4_TEX_COLOR    0x39

static inline float
savage_float(uint32_t val)
{
    float f;

    memcpy(&f, &val, sizeof(f));
    return f;
}

static inline uint32_t
savage_565_to_argb(uint32_t c)
{
    uint32_t r = (c >> 11) & 0x1f;
    uint32_t g = (c >> 5) & 0x3f;
    uint32_t b = c & 0x1f;

    return 0xff000000 | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}

static inline uint32_t
savage_1555_to_argb(uint32_t c)
{
    uint32_t r = (c >> 10) & 0x1f;
    uint32_t g = (c >> 5) & 0x1f;
    uint32_t b = c & 0x1f;

    return ((c & 0x8000) ? 0xff000000 : 0) | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
}

static inline uint32_t
savage_4444_to_argb(uint32_t c)
{
    return (((c >> 12) & 0xf) * 0x11000000) | (((c >> 8) & 0xf) * 0x110000) | (((c >> 4) & 0xf) * 0x1100) | ((c & 0xf) * 0x11);
}

/* Texture and palette memory: an offset in video memory, or a bus address in
   system (AGP) memory; or in the Savage2000's copies of that (sys 3). */
static inline uint32_t
savage_3d_read(savage_t *dev, int sys, uint32_t addr, int bytes)
{
    if (sys == 3) {
        const uint8_t *p = &dev->s2k_pool[addr];

        return (bytes == 1) ? *p : ((bytes == 2) ? *(const uint16_t *) p : *(const uint32_t *) p);
    }
    if (sys) {
        switch (bytes) {
            case 1:
                return mem_readb_phys(addr);
            case 2:
                return mem_readw_phys(addr);
            default:
                return mem_readl_phys(addr);
        }
    }

    addr &= dev->svga.vram_mask;
    switch (bytes) {
        case 1:
            return dev->svga.vram[addr];
        case 2:
            return *(const uint16_t *) &dev->svga.vram[addr & ~1];
        default:
            return *(const uint32_t *) &dev->svga.vram[addr & ~3];
    }
}

/* Bytes a texel of a format takes (S3TC: 0), and the bytes of an 8x8 block. */
static int
savage_tex_bytespp(int fmt)
{
    switch (fmt) {
        case 3:
            return 4;
        case 4:
        case 5:
        case 6:
            return 2;
        case 0:
        case 8:
        case 9:
        case 10:
            return 0;
        default:
            return 1;
    }
}

static int
savage_tex_block(int fmt)
{
    switch (fmt) {
        case 0:
        case 10:
            return 32;
        case 8:
        case 9:
            return 64;
        default:
            return savage_tex_bytespp(fmt) << 6;
    }
}

/* Mip levels follow each other, each taking whole 8x8 blocks (32 bytes for
   S3TC); levels of 4x4 and smaller share the last block. */
static void
savage_tex_mip_setup(savage_tex_t *t)
{
    int      w   = 1 << t->wlog;
    int      h   = 1 << t->hlog;
    uint32_t off = 0;

    t->levels = MIN(MAX(t->wlog, t->hlog) + 1, 12);
    for (int i = 0; i < t->levels; i++) {
        t->mip_off[i] = off;
        if ((w > 4) || (h > 4))
            off += ((w + 7) >> 3) * ((h + 7) >> 3) * savage_tex_block(t->fmt);
        w = MAX(1, w >> 1);
        h = MAX(1, h >> 1);
    }
}

/* The Savage3D's one texture: TexDescr (width 3:0, height 11:8, format
   18:16), TexAddr, TexPalAddr, TexCtrl (filter 1:0, bit 2 mipmapping off,
   LOD bias 11:3, wrap 15:14, colour key compare 18, transparency 20). The
   palette is in the texture's memory (MM48560). */
static void
savage3d_tex_setup(savage_t *dev, savage_tex_t *t)
{
    uint32_t descr = dev->regs3d[R3D_TEX_DESCR];
    uint32_t tex   = dev->regs3d[R3D_TEX_CTRL];
    uint32_t bias  = (tex >> 3) & 0x1ff;

    t->wlog   = descr & 0x0f;
    t->hlog   = (descr >> 8) & 0x0f;
    t->fmt    = (descr >> 16) & 7;
    t->addr   = dev->regs3d[R3D_TEX_ADDR];
    t->pal    = dev->regs3d[R3D_TEX_PAL_ADDR] & ~7;
    t->palsys = t->addr & 1;
    t->pal_lut = NULL;
    t->xpr    = dev->regs3d[R3D_TEX_XPR_CLR] & 0xffff;
    t->umode  = (tex >> 14) & 3;
    t->vmode  = t->umode;
    t->filter = tex & 3;
    t->mip    = !(tex & 4);
    t->bias   = (bias & 0x100) ? ((int) (bias & 0xff) - 256) : (int) (bias & 0xff);
    t->key    = !!(tex & 0x40000);
    t->transp = !!(tex & 0x100000);
    savage_tex_mip_setup(t);
}

/* Offset of texel (u, v) in a w x h level. A level filling whole tiles is
   tiled like any surface; a smaller one is a row of blocks as wide as the
   level; 4x4 and smaller levels sit in one block (2x2 in its right column,
   1x1 below that). */
static uint32_t
savage_tex_off(int bytespp, int w, int h, int u, int v)
{
    int m = MAX(w, h);

    if (m <= 4) {
        if (m == 2)
            u += 4;
        else if (m == 1) {
            u += 4;
            v += 4;
        }
        return savage_block_off(bytespp, u, v);
    }

    if ((w >= savage_tile_w(bytespp)) && (h >= savage_tile_h(bytespp)))
        return savage_tiled_addr(0, w / savage_tile_w(bytespp), u * bytespp, v, bytespp);

    return (((v >> 3) * ((w + 7) >> 3) + (u >> 3)) * (bytespp << 6)) + savage_block_off(bytespp, u, v);
}

/* Offset of the 8-byte DXT1 block holding texel (u, v) in a w x h S3TC level:
   8x8 groups of four blocks ((0,0), (0,1), (1,0), (1,1)), in 64x64 tiles when
   the level fills them, else in rows as wide as the level. */
static uint32_t
savage_s3tc_off(int w, int h, int u, int v)
{
    int bx = u >> 2;
    int by = v >> 2;
    int gx = bx >> 1;
    int gy = by >> 1;
    int sub = ((bx & 1) << 4) + ((by & 1) << 3);

    if ((w == h) && (w <= 4))
        return (w == 2) ? 16 : ((w == 1) ? 24 : 0);

    if ((w >= 64) && (h >= 64))
        return (((gy >> 3) * (w >> 6) + (gx >> 3)) << 11) + ((((gy & 7) << 3) + (gx & 7)) << 5) + sub;

    return ((gy * MAX(1, w >> 3) + gx) << 5) + sub;
}

/* DXT1: two 565 colours, then 2-bit indices row by row; with colour 0 <=
   colour 1 index 3 is transparent black. */
static uint32_t
savage_dxt1_texel(uint32_t colors, uint32_t indices, int u, int v, int four)
{
    uint32_t c0 = colors & 0xffff;
    uint32_t c1 = colors >> 16;
    uint32_t a  = savage_565_to_argb(c0);
    uint32_t b  = savage_565_to_argb(c1);
    int      i  = (indices >> ((((v & 3) << 2) + (u & 3)) << 1)) & 3;
    uint32_t out = 0xff000000;

    switch (i) {
        case 0:
            return a;
        case 1:
            return b;
        default:
            if ((c0 <= c1) && !four && (i == 3))
                return 0;
            for (int sh = 0; sh < 24; sh += 8) {
                uint32_t ca = (a >> sh) & 0xff;
                uint32_t cb = (b >> sh) & 0xff;
                uint32_t c;

                if ((c0 > c1) || four)
                    c = (i == 2) ? ((2 * ca + cb) / 3) : ((ca + 2 * cb) / 3);
                else
                    c = (ca + cb) / 2;
                out |= c << sh;
            }
            return out;
    }
}

/* The alpha half of an 8-bit S3TC block: 4-bit explicit alphas (format 8,
   DXT3) or two alphas and 3-bit indices (format 9, DXT5). */
static uint32_t
savage_s3tc_alpha(savage_t *dev, int sys, uint32_t off, int fmt, int u, int v)
{
    int i = ((v & 3) << 2) + (u & 3);

    if (fmt == 8) {
        uint32_t a = (savage_3d_read(dev, sys, off + (i >> 1), 1) >> ((i & 1) << 2)) & 0x0f;

        return a * 0x11;
    } else {
        uint32_t a0  = savage_3d_read(dev, sys, off, 1);
        uint32_t a1  = savage_3d_read(dev, sys, off + 1, 1);
        uint64_t idx = (uint64_t) savage_3d_read(dev, sys, off + 2, 2) | ((uint64_t) savage_3d_read(dev, sys, off + 4, 4) << 16);
        int      k   = (idx >> (i * 3)) & 7;

        if (k == 0)
            return a0;
        if (k == 1)
            return a1;
        if (a0 > a1)
            return ((8 - k) * a0 + (k - 1) * a1) / 7;
        if (k == 6)
            return 0;
        if (k == 7)
            return 255;
        return ((6 - k) * a0 + (k - 1) * a1) / 5;
    }
}

/* A texel of mip level 'level' as ARGB8888; *raw gets the 16-bit colour the
   transparency compare looks at. Bit 0 of the address puts the texture in
   system memory (bit 1: through AGP); a palette address past video memory
   is a bus address too. The Savage3D has formats 0-7; the Savage4 adds 8-15:
   8-bit S3TC with explicit (8) or interpolated (9) alpha, 4-bit S3TC
   luminance (10), and A4L4 (11, 13), L8 (12), I8 (14), A8 (15). */
static uint32_t
savage_3d_texel(savage_t *dev, const savage_tex_t *t, int level, int u, int v, uint32_t *raw)
{
    int      w      = MAX(1, (1 << t->wlog) >> level);
    int      h      = MAX(1, (1 << t->hlog) >> level);
    int      sys    = t->addr & 1;
    uint32_t base   = (t->addr & ~7) + t->mip_off[level];
    int      palsys = t->palsys;
    uint32_t c;

    switch (t->fmt) {
        case 1: /* palettized, 565 palette */
        case 2: /* palettized, 1555 palette */
        case 7: /* palettized, 4444 palette */
            c    = savage_3d_read(dev, sys, base + savage_tex_off(1, w, h, u, v), 1);
            c    = t->pal_lut ? t->pal_lut[c] : savage_3d_read(dev, palsys, t->pal + (c << 1), 2);
            *raw = c;
            switch (t->fmt) {
                case 1:
                    return savage_565_to_argb(c);
                case 2:
                    return savage_1555_to_argb(c);
                default:
                    return savage_4444_to_argb(c);
            }

        case 3: /* ARGB8888 */
            c    = savage_3d_read(dev, sys, base + savage_tex_off(4, w, h, u, v), 4);
            *raw = ((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f);
            return c;

        case 4: /* ARGB1555 */
        case 5: /* ARGB4444 */
        case 6: /* RGB565 */
            c    = savage_3d_read(dev, sys, base + savage_tex_off(2, w, h, u, v), 2);
            *raw = c;
            if (t->fmt == 4)
                return savage_1555_to_argb(c);
            if (t->fmt == 5)
                return savage_4444_to_argb(c);
            return savage_565_to_argb(c);

        case 11: /* A4L4 */
        case 12: /* L8 */
        case 13: /* A4L4 */
        case 14: /* I8 */
        case 15: /* A8 */
            c = savage_3d_read(dev, sys, base + savage_tex_off(1, w, h, u, v), 1);
            switch (t->fmt) {
                case 12:
                    c = 0xff000000 | (c * 0x010101);
                    break;
                case 14:
                    c = c * 0x01010101;
                    break;
                case 15:
                    c = (c << 24) | 0xffffff;
                    break;
                default:
                    c = (((c >> 4) * 0x11) << 24) | (((c & 0x0f) * 0x11) * 0x010101);
                    break;
            }
            *raw = ((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f);
            return c;

        case 8:
        case 9: /* 8-bit S3TC: the alpha half, then a DXT1 colour block */
            {
                uint32_t off = base + (savage_s3tc_off(w, h, u, v) << 1);

                c    = savage_dxt1_texel(savage_3d_read(dev, sys, off + 8, 4), savage_3d_read(dev, sys, off + 12, 4), u, v, 1);
                c    = (c & 0xffffff) | (savage_s3tc_alpha(dev, sys, off, t->fmt, u, v) << 24);
                *raw = ((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f);
                return c;
            }

        default: /* S3TC (DXT1); 10: as luminance */
            {
                uint32_t off = base + savage_s3tc_off(w, h, u, v);

                c = savage_dxt1_texel(savage_3d_read(dev, sys, off, 4), savage_3d_read(dev, sys, off + 4, 4), u, v, 0);
                if (t->fmt == 10)
                    c = (c & 0xff000000) | (((c >> 8) & 0xff) * 0x010101);
                *raw = ((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f);
                return c;
            }
    }
}

static inline uint32_t
savage_mul8(uint32_t a, uint32_t b)
{
    return (a * b + 127) / 255;
}

/* Texture addressing: 0 wrap, 1 clamp, 2 mirror. */
static inline int
savage_3d_wrap(int t, int size, int mode)
{
    switch (mode) {
        case 1:
            return (t < 0) ? 0 : ((t >= size) ? (size - 1) : t);
        case 2:
            t &= (size << 1) - 1;
            return (t >= size) ? ((size << 1) - 1 - t) : t;
        default:
            return t & (size - 1);
    }
}

/* Sample one mip level, point or bilinear. */
static uint32_t
savage_3d_sample_level(savage_t *dev, const savage_tex_t *tx, int level, float u, float v, int bilinear, uint32_t *raw, uint32_t *near_a)
{
    int      tw = MAX(1, (1 << tx->wlog) >> level);
    int      th = MAX(1, (1 << tx->hlog) >> level);
    float    fu = u * (float) tw;
    float    fv = v * (float) th;
    uint32_t t[4], dummy, out;
    int      u0, v0;
    uint32_t a, b;

    out     = savage_3d_texel(dev, tx, level, savage_3d_wrap((int) floorf(fu), tw, tx->umode), savage_3d_wrap((int) floorf(fv), th, tx->vmode), raw);
    *near_a = out >> 24;
    if (!bilinear)
        return out;

    out = 0;
    fu -= 0.5f;
    fv -= 0.5f;
    u0 = (int) floorf(fu);
    v0 = (int) floorf(fv);
    a  = (uint32_t) ((fu - (float) u0) * 256.0f);
    b  = (uint32_t) ((fv - (float) v0) * 256.0f);

    t[0] = savage_3d_texel(dev, tx, level, savage_3d_wrap(u0, tw, tx->umode), savage_3d_wrap(v0, th, tx->vmode), &dummy);
    t[1] = savage_3d_texel(dev, tx, level, savage_3d_wrap(u0 + 1, tw, tx->umode), savage_3d_wrap(v0, th, tx->vmode), &dummy);
    t[2] = savage_3d_texel(dev, tx, level, savage_3d_wrap(u0, tw, tx->umode), savage_3d_wrap(v0 + 1, th, tx->vmode), &dummy);
    t[3] = savage_3d_texel(dev, tx, level, savage_3d_wrap(u0 + 1, tw, tx->umode), savage_3d_wrap(v0 + 1, th, tx->vmode), &dummy);

    for (int sh = 0; sh < 32; sh += 8) {
        uint32_t c0 = (t[0] >> sh) & 0xff, c1 = (t[1] >> sh) & 0xff;
        uint32_t c2 = (t[2] >> sh) & 0xff, c3 = (t[3] >> sh) & 0xff;
        uint32_t top = c0 * (256 - a) + c1 * a;
        uint32_t bot = c2 * (256 - a) + c3 * a;

        out |= (((top * (256 - b) + bot * b) >> 16) & 0xff) << sh;
    }

    return out;
}

/* Sample the texture at (u, v) with level of detail lod (log2 of texels per
   pixel): filter 0 point, 1 bilinear, 3 trilinear, the LOD bias in 1/16.
   *raw is the nearest texel's colour for the colour-key compare, *near_a its
   alpha. */
static uint32_t
savage_3d_sample(savage_t *dev, const savage_tex_t *tx, float u, float v, float lod, uint32_t *raw, uint32_t *near_a)
{
    int      filter = tx->filter;
    int      level;
    float    frac;
    uint32_t t0, t1, dummy, out = 0;

    if (!tx->mip || (tx->levels <= 1))
        return savage_3d_sample_level(dev, tx, 0, u, v, filter != 0, raw, near_a);

    lod += (float) tx->bias / 16.0f;
    if (lod <= 0.0f)
        return savage_3d_sample_level(dev, tx, 0, u, v, filter != 0, raw, near_a);
    if (lod >= (float) (tx->levels - 1))
        return savage_3d_sample_level(dev, tx, tx->levels - 1, u, v, filter != 0, raw, near_a);

    if (filter != 3)
        return savage_3d_sample_level(dev, tx, (int) (lod + 0.5f), u, v, filter != 0, raw, near_a);

    /* Trilinear: blend the two nearest levels. */
    level = (int) lod;
    frac  = lod - (float) level;
    t0    = savage_3d_sample_level(dev, tx, level, u, v, 1, raw, near_a);
    t1    = savage_3d_sample_level(dev, tx, level + 1, u, v, 1, &dummy, &dummy);
    for (int sh = 0; sh < 32; sh += 8) {
        float c = (float) ((t0 >> sh) & 0xff) * (1.0f - frac) + (float) ((t1 >> sh) & 0xff) * frac;

        out |= ((uint32_t) (c + 0.5f) & 0xff) << sh;
    }

    return out;
}

/* Fog (FogCtrl: colour 23:0, table shift 26:24, enable 28, vertex fog 29):
   the factor (255 = no fog) is the specular alpha for vertex fog, else the
   64-entry table at registers 20h-2Fh indexed by Z. */
static void
savage_3d_fog(savage_t *dev, float z, const float *spc, uint32_t *r, uint32_t *g, uint32_t *b)
{
    uint32_t fog = dev->regs3d[0x30];
    uint32_t f;

    if (!(fog & 0x10000000))
        return;

    if (fog & 0x20000000)
        f = (uint32_t) spc[0];
    else {
        float start = 1.0f - 1.0f / (float) (1 << ((fog >> 24) & 7));
        float pos   = (z - start) / (1.0f - start) * 64.0f;
        int   idx   = (pos < 0.0f) ? 0 : ((pos > 63.0f) ? 63 : (int) pos);

        f = (dev->regs3d[0x20 + (idx >> 2)] >> ((idx & 3) << 3)) & 0xff;
    }

    *r = (*r * f + ((fog >> 16) & 0xff) * (255 - f) + 127) / 255;
    *g = (*g * f + ((fog >> 8) & 0xff) * (255 - f) + 127) / 255;
    *b = (*b * f + (fog & 0xff) * (255 - f) + 127) / 255;
}

/* Blend factor for one channel: D3DBLEND - 1, with the source's 2/3 meaning
   DESTCOLOR/INVDESTCOLOR and the destination's SRCCOLOR/INVSRCCOLOR. */
static inline uint32_t
savage_blend_factor(int mode, uint32_t sc, uint32_t dc, uint32_t sa, uint32_t da, int is_src)
{
    switch (mode) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 2:
            return is_src ? dc : sc;
        case 3:
            return 255 - (is_src ? dc : sc);
        case 4:
            return sa;
        case 5:
            return 255 - sa;
        case 6:
            return da;
        default:
            return 255 - da;
    }
}

static int
savage_3d_compare(int func, uint32_t a, uint32_t b)
{
    switch (func) {
        case 0:
            return 0;
        case 1:
            return a < b;
        case 2:
            return a == b;
        case 3:
            return a <= b;
        case 4:
            return a > b;
        case 5:
            return a != b;
        case 6:
            return a >= b;
        default:
            return 1;
    }
}

/* Shade, test, blend and write one pixel. */
static void
savage_3d_pixel(savage_t *dev, int x, int y, float z, float u, float v, float lod, const float *cd, const float *spc)
{
    uint32_t draw  = dev->regs3d[R3D_DRAW_CTRL];
    uint32_t tex   = dev->regs3d[R3D_TEX_CTRL];
    uint32_t zctrl = dev->regs3d[R3D_ZBUF_CTRL];
    uint32_t dst   = dev->regs3d[R3D_DST_CTRL];
    uint32_t dbase = ((dst >> 8) & 0x1fff) << 11;
    int      dtile = dst & 0x7f;
    int      d32   = ((dst >> 28) & 3) == 2; /* DPF: 00 RGB565, 10 XRGB8888 */
    uint32_t daddr;
    uint32_t sr, sg, sb, sa;
    uint32_t dr, dg, db, da;
    uint32_t zaddr = 0, zval = 0;
    int      z32   = 0;
    int      zbuf  = !!(zctrl & 0x20);

    if (!dtile)
        dtile = 1;

    /* Diffuse colour (flat or Gouraud). */
    sa = (uint32_t) cd[0];
    sr = (uint32_t) cd[1];
    sg = (uint32_t) cd[2];
    sb = (uint32_t) cd[3];

    if (tex & 0x10000) {
        uint32_t raw, near_a;
        uint32_t t, ta, tr, tg, tb;

        t = savage_3d_sample(dev, &dev->tex[0], u, v, lod, &raw, &near_a);

        /* Texture transparency (TexCtrl bit 20): texels with alpha 0, or with
           the colour key when the compare (bit 18) is on, are not drawn. */
        if (tex & 0x100000) {
            if ((tex & 0x40000) ? (raw == (dev->regs3d[R3D_TEX_XPR_CLR] & 0xffff)) : (near_a == 0))
                return;
        }

        ta = t >> 24;
        tr = (t >> 16) & 0xff;
        tg = (t >> 8) & 0xff;
        tb = t & 0xff;

        switch ((draw >> 26) & 7) {
            case 1: /* modulate: the texture's alpha */
                sr = savage_mul8(tr, sr);
                sg = savage_mul8(tg, sg);
                sb = savage_mul8(tb, sb);
                sa = ta;
                break;
            case 3: /* modulate alpha */
            case 5: /* modulate mask */
                sr = savage_mul8(tr, sr);
                sg = savage_mul8(tg, sg);
                sb = savage_mul8(tb, sb);
                sa = savage_mul8(ta, sa);
                break;
            case 2: /* decal alpha */
                sr = (tr * ta + sr * (255 - ta) + 127) / 255;
                sg = (tg * ta + sg * (255 - ta) + 127) / 255;
                sb = (tb * ta + sb * (255 - ta) + 127) / 255;
                break;
            case 7: /* add */
                sr = MIN(tr + sr, 255);
                sg = MIN(tg + sg, 255);
                sb = MIN(tb + sb, 255);
                break;
            default: /* decal, decal mask, copy */
                sr = tr;
                sg = tg;
                sb = tb;
                sa = ta;
                break;
        }
    }

    if (draw & 0x40) { /* specular */
        sr = MIN(sr + (uint32_t) spc[1], 255);
        sg = MIN(sg + (uint32_t) spc[2], 255);
        sb = MIN(sb + (uint32_t) spc[3], 255);
    }

    savage_3d_fog(dev, z, spc, &sr, &sg, &sb);

    /* D fraction for alpha (TexCtrl bit 17): the second pass of OpenGL-style
       trilinear filtering blends by the LOD's fraction. */
    if ((tex & 0x30000) == 0x30000) {
        float d = lod + (float) dev->tex[0].bias / 16.0f;

        sa = (d > 0.0f) ? (uint32_t) ((d - floorf(d)) * 255.0f) : 0;
    }

    /* Alpha test: only the 5 MSBs of the reference are used. */
    if ((draw & 0x20000) && !savage_3d_compare((draw >> 14) & 7, sa, (draw >> 18) & 0xf8))
        return;

    /* Z test. ZBufOffset bit 31 selects 32-bit Z: GX3 "1.8.15" floats, the
       top 24 bits of an IEEE single (the driver clears to 007F7FFFh). */
    if (zbuf) {
        uint32_t zoff   = dev->regs3d[R3D_ZBUF_OFFSET];
        int      ztiles = (zoff >> 25) & 0x3f;
        float    zc     = (z < 0.0f) ? 0.0f : ((z > 1.0f) ? 1.0f : z);
        uint32_t zcur;

        z32 = !!(zoff & 0x80000000);
        if (z32) {
            uint32_t bits;

            memcpy(&bits, &zc, 4);
            zval  = bits >> 8;
            zaddr = savage_tiled_addr((zoff & 0x1fff) << 11, ztiles ? ztiles : 1, x << 2, y, 4) & dev->svga.vram_mask & ~3;
            zcur  = *(uint32_t *) &dev->svga.vram[zaddr] & 0xffffff;
        } else {
            zval  = (uint32_t) (zc * 65535.0f);
            zaddr = savage_tiled_addr((zoff & 0x1fff) << 11, ztiles ? ztiles : 1, x << 1, y, 2) & dev->svga.vram_mask & ~1;
            zcur  = *(uint16_t *) &dev->svga.vram[zaddr];
        }
        if (!savage_3d_compare(zctrl & 7, zval, zcur))
            return;
    }

    if (zctrl & 0x08) { /* draw buffer update */
        int src_mode = (draw >> 10) & 7;
        int dst_mode = (draw >> 7) & 7;

        if (d32)
            daddr = savage_tiled_addr(dbase, dtile, x << 2, y, 4) & dev->svga.vram_mask & ~3;
        else
            daddr = savage_tiled_addr(dbase, dtile, x << 1, y, 2) & dev->svga.vram_mask & ~1;

        /* Anything but "source x 1 (or x its own opaque alpha) + destination x 0" reads the destination. */
        if ((dst_mode != 0) || !((src_mode == 1) || ((src_mode == 4) && (sa == 255)))) {
            uint32_t d = d32 ? *(uint32_t *) &dev->svga.vram[daddr] : savage_565_to_argb(*(uint16_t *) &dev->svga.vram[daddr]);
            uint32_t fsr, fsg, fsb, fsa, fdr, fdg, fdb, fda;

            da  = d32 ? (d >> 24) : 255;
            dr  = (d >> 16) & 0xff;
            dg  = (d >> 8) & 0xff;
            db  = d & 0xff;
            fsr = savage_blend_factor(src_mode, sr, dr, sa, da, 1);
            fsg = savage_blend_factor(src_mode, sg, dg, sa, da, 1);
            fsb = savage_blend_factor(src_mode, sb, db, sa, da, 1);
            fsa = savage_blend_factor(src_mode, sa, da, sa, da, 1);
            fdr = savage_blend_factor(dst_mode, sr, dr, sa, da, 0);
            fdg = savage_blend_factor(dst_mode, sg, dg, sa, da, 0);
            fdb = savage_blend_factor(dst_mode, sb, db, sa, da, 0);
            fda = savage_blend_factor(dst_mode, sa, da, sa, da, 0);
            sr  = MIN(savage_mul8(sr, fsr) + savage_mul8(dr, fdr), 255);
            sg  = MIN(savage_mul8(sg, fsg) + savage_mul8(dg, fdg), 255);
            sb  = MIN(savage_mul8(sb, fsb) + savage_mul8(db, fdb), 255);
            sa  = MIN(savage_mul8(sa, fsa) + savage_mul8(da, fda), 255);
        }

        if (d32)
            *(uint32_t *) &dev->svga.vram[daddr] = (sa << 24) | (sr << 16) | (sg << 8) | sb;
        else
            *(uint16_t *) &dev->svga.vram[daddr] = ((sr >> 3) << 11) | ((sg >> 2) << 5) | (sb >> 3);
        dev->svga.changedvram[daddr >> 12] = dev->svga.monitor->mon_changeframecount;
    }

    if (zbuf && (zctrl & 0x10)) {
        if (z32)
            *(uint32_t *) &dev->svga.vram[zaddr] = zval;
        else
            *(uint16_t *) &dev->svga.vram[zaddr] = zval;
        dev->svga.changedvram[zaddr >> 12]   = dev->svga.monitor->mon_changeframecount;
    }
}

static void
savage_3d_unpack_color(uint32_t c, float *out)
{
    out[0] = (float) (c >> 24);
    out[1] = (float) ((c >> 16) & 0xff);
    out[2] = (float) ((c >> 8) & 0xff);
    out[3] = (float) (c & 0xff);
}

/* Edge function, positive inside a triangle wound clockwise on the screen. */
static inline double
savage_edge(double ax, double ay, double bx, double by, double px, double py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

/* Top-left fill rule: pixels on a top or left edge belong to the triangle. */
static inline int
savage_edge_top_left(double ax, double ay, double bx, double by)
{
    return ((ay == by) && (bx > ax)) || (by < ay);
}

/* Perspective-correct U and V at screen barycentrics l0..l2. */
static void
savage_3d_uv_at(savage_t *dev, int i0, int i1, int i2, const float *w, double l0, double l1, double l2, float *u, float *v)
{
    double b0 = l0 * w[0], b1 = l1 * w[1], b2 = l2 * w[2];
    double q  = b0 + b1 + b2;

    if (q == 0.0)
        q = 1.0;
    *u = (float) ((b0 * dev->vtx[i0].u + b1 * dev->vtx[i1].u + b2 * dev->vtx[i2].u) / q);
    *v = (float) ((b0 * dev->vtx[i0].v + b1 * dev->vtx[i1].v + b2 * dev->vtx[i2].v) / q);
}

static void
savage_3d_triangle(savage_t *dev, int i0, int i1, int i2)
{
    uint32_t draw  = dev->regs3d[R3D_DRAW_CTRL];
    uint32_t sc_tl = dev->regs3d[R3D_SCISSOR_TL];
    uint32_t sc_br = dev->regs3d[R3D_SCISSOR_BR];
    int      persp = !(draw & 0x80000000);
    double   x0 = dev->vtx[i0].x, y0 = dev->vtx[i0].y;
    double   x1 = dev->vtx[i1].x, y1 = dev->vtx[i1].y;
    double   x2 = dev->vtx[i2].x, y2 = dev->vtx[i2].y;
    double   area = savage_edge(x0, y0, x1, y1, x2, y2);
    int      cull = (draw >> 2) & 3; /* D3DCULL: 1 none, 2 clockwise, 3 counter-clockwise */
    int      minx, miny, maxx, maxy;
    int      sx0, sy0, sx1, sy1;
    int      tl0, tl1, tl2;
    float    cd[3][4], spc[3][4];
    float    w[3];
    uint32_t tex    = dev->regs3d[R3D_TEX_CTRL];
    int      do_lod = (tex & 0x10000) && !(tex & 4);
    float    tw = 1.0f, th = 1.0f;
    float    save_uv[3][2];
    double   dx0, dx1, dx2, dy0, dy1, dy2;

    if (area == 0.0)
        return;
    if (((cull == 2) && (area > 0.0)) || ((cull == 3) && (area < 0.0)))
        return;

    /* Work with a clockwise triangle. */
    if (area < 0.0) {
        int t = i1;

        i1   = i2;
        i2   = t;
        x1   = dev->vtx[i1].x;
        y1   = dev->vtx[i1].y;
        x2   = dev->vtx[i2].x;
        y2   = dev->vtx[i2].y;
        area = -area;
    }

    for (int i = 0; i < 3; i++) {
        int n = (i == 0) ? i0 : ((i == 1) ? i1 : i2);

        /* Flat shading takes the first vertex's colours. */
        savage_3d_unpack_color(dev->vtx[(draw & 0x20) ? i0 : n].diff, cd[i]);
        savage_3d_unpack_color(dev->vtx[(draw & 0x20) ? i0 : n].spec, spc[i]);
        w[i] = (persp && (dev->vtx[n].w > 0.0f)) ? dev->vtx[n].w : 1.0f;
    }

    if (tex & 0x10000) {
        savage3d_tex_setup(dev, &dev->tex[0]);
        tw = (float) (1 << dev->tex[0].wlog);
        th = (float) (1 << dev->tex[0].hlog);

        /* Direct3D texture wrap (TexCtrl 12 U, 13 V): coordinates go the
           short way round, each within half the texture of vertex 0's. */
        if (tex & 0x3000) {
            for (int i = 0; i < 3; i++) {
                int n = (i == 0) ? i0 : ((i == 1) ? i1 : i2);

                save_uv[i][0] = dev->vtx[n].u;
                save_uv[i][1] = dev->vtx[n].v;
                if ((tex & 0x1000) && (n != i0))
                    dev->vtx[n].u -= floorf(dev->vtx[n].u - dev->vtx[i0].u + 0.5f);
                if ((tex & 0x2000) && (n != i0))
                    dev->vtx[n].v -= floorf(dev->vtx[n].v - dev->vtx[i0].v + 0.5f);
            }
        }
    }

    /* Edge function steps one pixel right and one down. */
    dx0 = -(y2 - y1);
    dx1 = -(y0 - y2);
    dx2 = -(y1 - y0);
    dy0 = x2 - x1;
    dy1 = x0 - x2;
    dy2 = x1 - x0;

    sx0 = sc_tl & 0x7ff;
    sy0 = (sc_tl >> 16) & 0x7ff;
    sx1 = sc_br & 0xfff;
    sy1 = (sc_br >> 16) & 0xfff;

    minx = MAX((int) floor(MIN(x0, MIN(x1, x2))), sx0);
    maxx = MIN((int) ceil(MAX(x0, MAX(x1, x2))), sx1);
    miny = MAX((int) floor(MIN(y0, MIN(y1, y2))), sy0);
    maxy = MIN((int) ceil(MAX(y0, MAX(y1, y2))), sy1);

    tl0 = savage_edge_top_left(x1, y1, x2, y2);
    tl1 = savage_edge_top_left(x2, y2, x0, y0);
    tl2 = savage_edge_top_left(x0, y0, x1, y1);

    for (int y = miny; y <= maxy; y++) {
        double py = y + 0.5;

        for (int x = minx; x <= maxx; x++) {
            double px = x + 0.5;
            double e0 = savage_edge(x1, y1, x2, y2, px, py);
            double e1 = savage_edge(x2, y2, x0, y0, px, py);
            double e2 = savage_edge(x0, y0, x1, y1, px, py);
            float  b0, b1, b2, q, u, v, z, lod = 0.0f;
            float  c[4], s[4];

            if ((e0 < 0.0) || (e1 < 0.0) || (e2 < 0.0))
                continue;
            if (((e0 == 0.0) && !tl0) || ((e1 == 0.0) && !tl1) || ((e2 == 0.0) && !tl2))
                continue;

            /* Barycentric weights, perspective-corrected by the vertices' 1/W. */
            b0 = (float) (e0 / area) * w[0];
            b1 = (float) (e1 / area) * w[1];
            b2 = (float) (e2 / area) * w[2];
            q  = b0 + b1 + b2;
            b0 /= q;
            b1 /= q;
            b2 /= q;

            u = b0 * dev->vtx[i0].u + b1 * dev->vtx[i1].u + b2 * dev->vtx[i2].u;
            v = b0 * dev->vtx[i0].v + b1 * dev->vtx[i1].v + b2 * dev->vtx[i2].v;

            /* Level of detail: log2 of the texels a pixel step covers. */
            if (do_lod) {
                float dudx, dvdx, dudy, dvdy, rho;

                savage_3d_uv_at(dev, i0, i1, i2, w, (e0 + dx0) / area, (e1 + dx1) / area, (e2 + dx2) / area, &dudx, &dvdx);
                savage_3d_uv_at(dev, i0, i1, i2, w, (e0 + dy0) / area, (e1 + dy1) / area, (e2 + dy2) / area, &dudy, &dvdy);
                dudx = (dudx - u) * tw;
                dvdx = (dvdx - v) * th;
                dudy = (dudy - u) * tw;
                dvdy = (dvdy - v) * th;
                rho  = MAX(dudx * dudx + dvdx * dvdx, dudy * dudy + dvdy * dvdy);
                lod  = (rho > 0.0f) ? (0.5f * log2f(rho)) : 0.0f;
            }
            z = (float) ((e0 * dev->vtx[i0].z + e1 * dev->vtx[i1].z + e2 * dev->vtx[i2].z) / area);
            for (int k = 0; k < 4; k++) {
                c[k] = b0 * cd[0][k] + b1 * cd[1][k] + b2 * cd[2][k];
                s[k] = b0 * spc[0][k] + b1 * spc[1][k] + b2 * spc[2][k];
            }

            savage_3d_pixel(dev, x, y, z, u, v, lod, c, s);
        }
    }

    if ((tex & 0x10000) && (tex & 0x3000)) {
        for (int i = 0; i < 3; i++) {
            int n = (i == 0) ? i0 : ((i == 1) ? i1 : i2);

            dev->vtx[n].u = save_uv[i][0];
            dev->vtx[n].v = save_uv[i][1];
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Savage4 3D engine                                                        */
/* ------------------------------------------------------------------------ */

/* Texture n (0 or 1): TexDescr 27h (width/height/format 11:0 for texture 0,
   23:12 for texture 1), TexCtrl 20h/21h (filter 1:0, mipmapping 2, LOD bias
   11:3, U/V address modes 17:16/19:18, colour compare 20, transparency 21),
   TexAddr 22h/23h, the palette 1Fh and the transparent colours 26h. */
static void
savage4_tex_setup(savage_t *dev, int n, savage_tex_t *t)
{
    uint32_t descr = dev->regs3d[S4_TEX_DESCR] >> (n ? 12 : 0);
    uint32_t ctrl  = dev->regs3d[S4_TEX_CTRL0 + n];
    uint32_t bias  = (ctrl >> 3) & 0x1ff;

    t->wlog   = descr & 0x0f;
    t->hlog   = (descr >> 4) & 0x0f;
    t->fmt    = (descr >> 8) & 0x0f;
    t->addr   = dev->regs3d[S4_TEX_ADDR0 + n];
    t->pal    = dev->regs3d[S4_TEX_PAL] & ~7;
    /* the palette is in the texture's memory space (upstream 86Box 5e2b19e8d:
       Unreal Tournament's menus, an AGP texture whose palette address is
       small, read the palette from VRAM) */
    t->palsys = t->addr & 1;
    t->pal_lut = NULL; /* savage4_pal_latch() sets it for a draw */
    t->xpr    = (dev->regs3d[S4_TEX_XPR] >> (n << 4)) & 0xffff;
    t->umode  = (ctrl >> 16) & 3;
    t->vmode  = (ctrl >> 18) & 3;
    t->filter = ctrl & 3;
    t->mip    = !!(ctrl & 4);
    t->bias   = (bias & 0x100) ? ((int) (bias & 0xff) - 256) : (int) (bias & 0xff);
    t->key    = !!(ctrl & 0x100000);
    t->transp = !!(ctrl & 0x200000);
    savage_tex_mip_setup(t);
}

/* The Savage4's texture palette is an on-chip 256-entry SRAM (Mesa's
   savage_3d_reg.h: TexDescr bit 31 newPal, TexPalAddr): it is reloaded from
   TexPalAddr (TexDescr 30:29: 64, 128, 192 or 256 entries) only at a draw
   after newPal was set, and draws with newPal clear reuse it, even with
   textures in the other memory space. A draw's paletted texture takes it here
   (upstream 86Box PR 9434: Unreal Tournament's MeTaL smoke with 8 MB, an AGP
   palette loaded, then a VRAM texture drawn with newPal clear, read the AGP
   address from VRAM). The palette is in the texture's memory space (upstream
   5e2b19e8d), or system memory when its address is past video memory. */
static void
savage4_pal_latch(savage_t *dev, savage_tex_t *t)
{
    uint32_t descr = dev->regs3d[S4_TEX_DESCR];

    if ((t->fmt != 1) && (t->fmt != 2) && (t->fmt != 7))
        return;
    if ((dev->s4_pal_dirty && (descr & 0x80000000)) || !dev->s4_pal_loaded) {
        uint32_t addr = dev->regs3d[S4_TEX_PAL] & ~7;
        int      size = 64 * (((descr >> 29) & 3) + 1);
        int      sys  = t->palsys || (addr > dev->svga.vram_mask);

        for (int i = 0; i < 256; i++)
            dev->s4_pal[i] = (i < size) ? (uint16_t) savage_3d_read(dev, sys, addr + (i << 1), 2) : 0;
        if (!dev->s4_pal_gen)
            pclog("Savage4: first texture palette load (TexPalAddr %08X in %s, %d entries)\n", addr,
                  sys ? "system memory" : "video memory", size);
        dev->s4_pal_loaded = 1;
        dev->s4_pal_dirty  = 0;
        dev->s4_pal_gen++;
    }
    t->pal_lut = dev->s4_pal;
}

/* A Savage4 3D register written (BCI or MMIO): TexDescr with newPal asks for a
   palette load at the next draw, TexDescr without it cancels one not yet done,
   and a new TexPalAddr while newPal is set asks again. */
static void
savage4_reg_written(savage_t *dev, int index, uint32_t val)
{
    if (index == S4_TEX_DESCR)
        dev->s4_pal_dirty = !!(val & 0x80000000);
    else if ((index == S4_TEX_PAL) && (dev->regs3d[S4_TEX_DESCR] & 0x80000000))
        dev->s4_pal_dirty = 1;
}

static inline int
savage_clamp255(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

/* Texture blending stage n (TexBlendCtrl 24h/25h with TexCtrl's argument
   modifiers), D3D-like: result = Mod1 x Mod2 + Add, where Mod1 is argument 1
   (or zero), Mod2 argument 2, the blend alpha, 255 or the pre-modulate value,
   and Add zero, argument 2 or the blend alpha -- scaled by 1 - blend alpha
   when the stage blends, subtracted for "2's complement", less 128 with the
   add bias; then times the diffuse colour, shifted left and clamped.
   Arguments: 1 texture/diffuse/factor/current, 2 current/diffuse/factor/
   specular/texture; the factor is TexBlendColor (39h). */
static uint32_t
savage4_blend_stage(const uint32_t *regs, int n, uint32_t tex, uint32_t cur, uint32_t diff, uint32_t spec)
{
    uint32_t ctrl  = regs[S4_TEX_CTRL0 + n];
    uint32_t tbc   = regs[S4_TEX_BLEND0 + n];
    uint32_t fac   = regs[S4_TEX_COLOR];
    uint32_t arg1[4] = { tex, diff, fac, cur };
    uint32_t arg2[8] = { cur, diff, fac, spec, tex, 0, 0, 0 };
    /* Argument 1 select 2 on stage 1 is the texel (upstream 86Box 67b3ca1ea,
       Mesa's TBC_Blend1/BlendInt1 loop the texture back through stage 1);
       the blend alpha selects (TexCtrl 23:22, 29:28) keep the factor. */
    uint32_t sel1[4] = { tex, diff, n ? tex : fac, cur };
    uint32_t c1    = sel1[tbc & 3];
    uint32_t c2    = arg2[(tbc >> 2) & 7];
    int      a1    = sel1[(tbc >> 16) & 3] >> 24;
    int      a2    = arg2[(tbc >> 18) & 7] >> 24;
    int      ca    = arg1[(ctrl >> 22) & 3] >> 24;
    int      aa    = arg1[(ctrl >> 28) & 3] >> 24;
    int      shift = (tbc >> 30) & 3;
    uint32_t out   = 0;
    int      m1, m2, add, v;

    if (shift == 3)
        shift = 0;
    if (tbc & 0x20) /* invert the blend alpha */
        ca = 255 - ca;
    if (ctrl & 0x01000000) /* copy alpha into argument 1 */
        c1 = (c1 & 0xff000000) | ((c1 >> 24) * 0x010101);
    if (ctrl & 0x02000000)
        c2 = (c2 & 0xff000000) | ((c2 >> 24) * 0x010101);
    if (ctrl & 0x04000000) /* invert the arguments */
        c1 ^= 0x00ffffff;
    if (ctrl & 0x08000000)
        c2 ^= 0x00ffffff;
    if (ctrl & 0x40000000)
        a1 = 255 - a1;
    if (ctrl & 0x80000000)
        a2 = 255 - a2;

    for (int sh = 0; sh < 24; sh += 8) {
        int x1 = (c1 >> sh) & 0xff;
        int x2 = (c2 >> sh) & 0xff;

        m1 = (tbc & 0x100) ? 0 : x1;
        switch ((tbc >> 9) & 3) {
            case 0:
                m2 = (tbc & 0x40) ? (255 - x2) : x2;
                break;
            case 1:
                m2 = ca;
                break;
            case 2:
                m2 = 255;
                break;
            default:
                m2 = (tbc & 0x80) ? (int) (c1 >> 24) : x1;
                break;
        }
        /* add select 1 argument 2, 2 argument 1; doBlend is
           Mod1 x Mod2 + Add x (1 - Mod2) (upstream 86Box 67b3ca1ea, from
           Mesa's TBC_Add 18110C11h and TBC_DecalAlpha 00852A04h) */
        switch ((tbc >> 11) & 3) {
            case 1:
                add = x2;
                break;
            case 2:
                add = x1;
                break;
            case 3:
                add = ca;
                break;
            default:
                add = 0;
                break;
        }
        if (tbc & 0x2000)
            v = (m1 * m2 + add * (255 - m2) + 127) / 255;
        else {
            v = (m1 * m2 + 127) / 255;
            v = (tbc & 0x4000) ? (v - add) : (v + add);
        }
        if (tbc & 0x8000)
            v -= 128;
        if (tbc & 0x20000000)
            v = (savage_clamp255(v) * (int) ((diff >> sh) & 0xff) + 127) / 255;
        out |= (uint32_t) savage_clamp255(v << shift) << sh;
    }

    m1 = (tbc & 0x200000) ? 0 : a1;
    switch ((tbc >> 22) & 3) {
        case 0:
            m2 = a2;
            break;
        case 1:
            m2 = aa;
            break;
        case 2:
            m2 = 255;
            break;
        default:
            m2 = a1;
            break;
    }
    add = (tbc & 0x1000000) ? a2 : 0;
    if (tbc & 0x2000000)
        v = (m1 * m2 + add * (255 - m2) + 127) / 255;
    else {
        v = (m1 * m2 + 127) / 255;
        v = (tbc & 0x4000000) ? (v - add) : (v + add);
    }

    return out | ((uint32_t) savage_clamp255(v) << 24);
}

/* Stencil operations (StencilCtrl: fail 22:20, Z fail 25:23, Z pass 28:26). */
static uint32_t
savage4_stencil_op(int op, uint32_t s, uint32_t ref)
{
    switch (op) {
        case 1:
            return 0;
        case 2:
            return ref;
        case 3:
            return (s < 255) ? (s + 1) : 255;
        case 4:
            return s ? (s - 1) : 0;
        case 5:
            return ~s & 0xff;
        case 6:
            return (s + 1) & 0xff;
        case 7:
            return (s - 1) & 0xff;
        default:
            return s;
    }
}

static inline uint32_t
savage4_pack(const float *c)
{
    return ((uint32_t) savage_clamp255((int) c[0]) << 24) | ((uint32_t) savage_clamp255((int) c[1]) << 16) |
           ((uint32_t) savage_clamp255((int) c[2]) << 8) | (uint32_t) savage_clamp255((int) c[3]);
}

/* A page the 3D engine drew in. Written only when it changes: with render threads every one of them marks
   the same pages, and a write each pixel kept taking the marks' cache line from the others. */
static inline void
savage_3d_mark(savage_t *dev, uint32_t page)
{
    uint8_t *m = &dev->svga.changedvram[page];
    uint8_t  c = dev->svga.monitor->mon_changeframecount;

    if (*m != c)
        *m = c;
}

/* Shade, test, blend and write one pixel. DrawLocalCtrl (1Eh): destination
   and source blend factors 2:0/6:4 (D3DBLEND - 1), destination minus source
   3, draw update 26, Z update 27, flat shading 28, specular 29. */
static void
savage4_pixel(savage_t *dev, const savage4_tri_t *tr, int x, int y, float z, float rhw, const float *uv, const float *lod, const float *cd, const float *spc)
{
    uint32_t dlc   = tr->regs[S4_DRAW_LOCAL];
    uint32_t descr = tr->regs[S4_TEX_DESCR];
    uint32_t zctrl = tr->regs[S4_ZBUF_CTRL];
    uint32_t dst   = tr->regs[S4_DST_CTRL];
    uint32_t dc0   = tr->regs[S4_DRAW_CTRL0];
    uint32_t dc1   = tr->regs[S4_DRAW_CTRL1];
    uint32_t sten  = tr->regs[S4_STENCIL];
    uint32_t diff  = savage4_pack(cd);
    uint32_t spec  = savage4_pack(spc);
    uint32_t cur   = diff;
    uint32_t sr, sg, sb, sa;
    uint32_t zaddr = 0, zval = 0, zcur = 0, scur = 0;
    int      zbuf  = !!(zctrl & 0x20);
    int      z32   = !!(tr->regs[S4_ZBUF_OFFSET] & 0x80000000);
    int      sen   = z32 && (sten & 0x08);
    int      zpass = 1;

    /* The texture stages: stage 0 with texture 0, stage 1 with texture 1 (or
       texture 0 again with the blending loop). */
    for (int n = 0; n < 2; n++) {
        int      ti = n;
        uint32_t t, raw, near_a;

        if (n == 0) {
            if (!(descr & 0x02000000))
                continue;
        } else {
            if (!(descr & 0x04000000)) {
                if (!(descr & 0x03000000) || !(descr & 0x02000000))
                    break;
                ti = 0;
            }
        }

        t = savage_3d_sample(dev, &tr->tex[ti], uv[ti * 2], uv[ti * 2 + 1], lod[ti], &raw, &near_a);
        /* texXprEn (TexCtrl 21) is a colour key: a texel equal to TexXprClr
           gets alpha 0 and goes on, the alpha test and blending decide
           (upstream 86Box 480f463c9 and 88c7118dd). S3's Win9x drivers set it
           on every stage with a key of 0 and Mesa without loading the key:
           dropping the pixel punched holes in black texels, and dropping
           zero-alpha texels lost additive layers (Quake III's banner). */
        if (tr->tex[ti].transp && (raw == tr->tex[ti].xpr))
            t &= 0x00ffffff;
        cur = savage4_blend_stage(tr->regs, n, t, cur, diff, spec);
    }

    sa = cur >> 24;
    sr = (cur >> 16) & 0xff;
    sg = (cur >> 8) & 0xff;
    sb = cur & 0xff;

    if (dlc & 0x20000000) { /* specular */
        sr = MIN(sr + (uint32_t) spc[1], 255);
        sg = MIN(sg + (uint32_t) spc[2], 255);
        sb = MIN(sb + (uint32_t) spc[3], 255);
    }

    /* Fog (FogCtrl 30h as the Savage3D's, a 32-entry table at 28h-2Fh). */
    {
        uint32_t fog = tr->regs[S4_FOG_CTRL];

        if (fog & 0x10000000) {
            uint32_t f;

            if (fog & 0x20000000)
                f = (uint32_t) savage_clamp255((int) spc[0]);
            else {
                float start = 1.0f - 1.0f / (float) (1 << ((fog >> 24) & 7));
                float pos   = (z - start) / (1.0f - start) * 32.0f;
                int   idx   = (pos < 0.0f) ? 0 : ((pos > 31.0f) ? 31 : (int) pos);

                f = (tr->regs[S4_FOG_TABLE + (idx >> 2)] >> ((idx & 3) << 3)) & 0xff;
            }
            sr = (sr * f + ((fog >> 16) & 0xff) * (255 - f) + 127) / 255;
            sg = (sg * f + ((fog >> 8) & 0xff) * (255 - f) + 127) / 255;
            sb = (sb * f + (fog & 0xff) * (255 - f) + 127) / 255;
        }
    }

    /* Alpha test (DrawCtrl1: function 30:28, enable 31; reference DrawCtrl0 31:24). */
    if ((dc1 & 0x80000000) && !savage_3d_compare((dc1 >> 28) & 7, sa, dc0 >> 24))
        return;

    /* Z and stencil. ZBufCtrl 32h: compare 2:0, enable 5, stencil reference
       23:16, float Z 30, Z (not W) buffering 31; ZBufOffset 33h: base 13:0
       (2 KB), width in tiles 30:25, 24-bit Z 31 (stencil in the top byte). */
    if (zbuf) {
        uint32_t zoff   = tr->regs[S4_ZBUF_OFFSET];
        int      ztiles = (zoff >> 25) & 0x3f;
        float    depth  = z;
        float    zc;

        /* Vertices sent without Z: the depth is the eye-space W itself
           (Unreal Tournament's MeTaL renderer; 86Box PR 9292). W buffering:
           the depth from the vertices' 1/W, nearer smaller as with Z. */
        if (tr->z_from_w)
            depth = (rhw > 0.0f) ? (1.0f / rhw) : 3.0e38f;
        else if (!(zctrl & 0x80000000))
            depth = (rhw > 0.0f) ? (1.0f - MIN(rhw, 1.0f)) : 1.0f;
        zc = (depth < 0.0f) ? 0.0f : ((depth > 1.0f) ? 1.0f : depth);

        if (zctrl & 0x40000000) {
            /* floatZEn: an unsigned float (Mesa savagespan.h), 16 bits a
               4-bit exponent and 12-bit mantissa, 32 bits (24 of Z) a 5-bit
               exponent and 19-bit mantissa; exponent e covers
               [2^(e - zExpOffset), 2^(e + 1 - zExpOffset)), zExpOffset in
               ZBufCtrl 14:7. Mesa sends Z in [0, 1] with offsets 16 / 32;
               the MeTaL renderer W (1..65536) with offset 0. */
            uint32_t bits;
            int      e;

            memcpy(&bits, &depth, 4);
            e = (int) (bits >> 23) - 127 + (int8_t) ((zctrl >> 7) & 0xff); /* zExpOffset is signed */
            if (((int32_t) bits <= 0) || (e < 0))
                zval = 0;
            else if (z32)
                zval = (e > 31) ? 0xffffff : (((uint32_t) e << 19) | ((bits >> 4) & 0x7ffff));
            else
                zval = (e > 15) ? 0xffff : (((uint32_t) e << 12) | ((bits >> 11) & 0xfff));
        } else
            zval = (uint32_t) (zc * (z32 ? 16777215.0f : 65535.0f));

        if (z32) {
            zaddr = savage_tiled_addr((zoff & 0x3fff) << 11, ztiles ? ztiles : 1, x << 2, y, 4) & dev->svga.vram_mask & ~3;
            zcur  = *(uint32_t *) &dev->svga.vram[zaddr];
            scur  = zcur >> 24;
            zcur &= 0xffffff;
        } else {
            zaddr = savage_tiled_addr((zoff & 0x3fff) << 11, ztiles ? ztiles : 1, x << 1, y, 2) & dev->svga.vram_mask & ~1;
            zcur  = *(uint16_t *) &dev->svga.vram[zaddr];
        }

        if (sen) {
            uint32_t ref  = (zctrl >> 16) & 0xff;
            uint32_t rmsk = (sten >> 4) & 0xff;
            uint32_t wmsk = (sten >> 12) & 0xff;

            if (!savage_3d_compare(sten & 7, ref & rmsk, scur & rmsk)) {
                scur = (scur & ~wmsk) | (savage4_stencil_op((sten >> 20) & 7, scur, ref) & wmsk);
                *(uint32_t *) &dev->svga.vram[zaddr] = (scur << 24) | zcur;
                savage_3d_mark(dev, zaddr >> 12);
                return;
            }
            zpass = savage_3d_compare(zctrl & 7, zval, zcur);
            scur  = (scur & ~wmsk) | (savage4_stencil_op((sten >> (zpass ? 26 : 23)) & 7, scur, ref) & wmsk);
        } else
            zpass = savage_3d_compare(zctrl & 7, zval, zcur);

        if (!zpass) {
            if (sen) {
                *(uint32_t *) &dev->svga.vram[zaddr] = (scur << 24) | zcur;
                savage_3d_mark(dev, zaddr >> 12);
            }
            return;
        }
    }

    /* DestCtrl 34h: width in tiles 6:0, base 21:8 (2 KB), 32 bpp 31. */
    if (dlc & 0x04000000) {
        uint32_t dbase    = ((dst >> 8) & 0x3fff) << 11;
        int      dtile    = (dst & 0x7f) ? (dst & 0x7f) : 1;
        int      d32      = !!(dst & 0x80000000);
        int      dst_mode = dlc & 7;
        int      src_mode = (dlc >> 4) & 7;
        uint32_t daddr;

        if (d32)
            daddr = savage_tiled_addr(dbase, dtile, x << 2, y, 4) & dev->svga.vram_mask & ~3;
        else
            daddr = savage_tiled_addr(dbase, dtile, x << 1, y, 2) & dev->svga.vram_mask & ~1;

        if ((dst_mode != 0) || (dlc & 0x08) || !((src_mode == 1) || ((src_mode == 4) && (sa == 255)))) {
            uint32_t d  = d32 ? *(uint32_t *) &dev->svga.vram[daddr] : savage_565_to_argb(*(uint16_t *) &dev->svga.vram[daddr]);
            uint32_t da = d32 ? (d >> 24) : 255;
            uint32_t dr = (d >> 16) & 0xff, dg = (d >> 8) & 0xff, db = d & 0xff;
            uint32_t s4[4] = { sr, sg, sb, sa };
            uint32_t d4[4] = { dr, dg, db, da };
            uint32_t r4[4];

            for (int k = 0; k < 4; k++) {
                int fs = savage_mul8(s4[k], savage_blend_factor(src_mode, s4[k], d4[k], sa, da, 1));
                int fd = savage_mul8(d4[k], savage_blend_factor(dst_mode, s4[k], d4[k], sa, da, 0));

                r4[k] = savage_clamp255((dlc & 0x08) ? (fd - fs) : (fs + fd));
            }
            sr = r4[0];
            sg = r4[1];
            sb = r4[2];
            sa = r4[3];
        }

        if (d32)
            *(uint32_t *) &dev->svga.vram[daddr] = (sa << 24) | (sr << 16) | (sg << 8) | sb;
        else
            *(uint16_t *) &dev->svga.vram[daddr] = ((sr >> 3) << 11) | ((sg >> 2) << 5) | (sb >> 3);
        savage_3d_mark(dev, daddr >> 12);
    }

    if (zbuf && ((dlc & 0x08000000) || sen)) {
        if (z32)
            *(uint32_t *) &dev->svga.vram[zaddr] = (sen ? (scur << 24) : (*(uint32_t *) &dev->svga.vram[zaddr] & 0xff000000)) |
                                                   ((dlc & 0x08000000) ? zval : zcur);
        else
            *(uint16_t *) &dev->svga.vram[zaddr] = zval;
        savage_3d_mark(dev, zaddr >> 12);
    }
}

/* Perspective-correct texture coordinates of texture n at screen barycentrics. */
static void
savage4_uv_at(const savage4_tri_t *tr, int n, const float *w, double l0, double l1, double l2, float *u, float *v)
{
    double b0 = l0 * w[0], b1 = l1 * w[1], b2 = l2 * w[2];
    double q  = b0 + b1 + b2;

    if (q == 0.0)
        q = 1.0;
    if (n) {
        *u = (float) ((b0 * tr->v[0].u1 + b1 * tr->v[1].u1 + b2 * tr->v[2].u1) / q);
        *v = (float) ((b0 * tr->v[0].v1 + b1 * tr->v[1].v1 + b2 * tr->v[2].v1) / q);
    } else {
        *u = (float) ((b0 * tr->v[0].u + b1 * tr->v[1].u + b2 * tr->v[2].u) / q);
        *v = (float) ((b0 * tr->v[0].v + b1 * tr->v[1].v + b2 * tr->v[2].v) / q);
    }
}

/* DrawCtrl0 (35h): scissor left 10:0, top 23:12; DrawCtrl1 (36h): right
   10:0, bottom 23:12, cull mode 27:26 (1 none, 2 clockwise, 3 counter-
   clockwise). Flat shading takes the third vertex's colours. */
static int
savage4_tri_setup(savage_t *dev, int i0, int i1, int i2, savage4_tri_t *t)
{
    uint32_t dlc   = dev->regs3d[S4_DRAW_LOCAL];
    uint32_t dc0   = dev->regs3d[S4_DRAW_CTRL0];
    uint32_t dc1   = dev->regs3d[S4_DRAW_CTRL1];
    uint32_t descr = dev->regs3d[S4_TEX_DESCR];
    double   x0 = dev->vtx[i0].x, y0 = dev->vtx[i0].y;
    double   x1 = dev->vtx[i1].x, y1 = dev->vtx[i1].y;
    double   x2 = dev->vtx[i2].x, y2 = dev->vtx[i2].y;
    double   area = savage_edge(x0, y0, x1, y1, x2, y2);
    int      cull = (dc1 >> 26) & 3;
    int      flat = i2;

    dev->s4_z_from_w = dev->vtx[i0].noz && dev->vtx[i1].noz && dev->vtx[i2].noz;

    if (area == 0.0)
        return 0;
    if (((cull == 2) && (area > 0.0)) || ((cull == 3) && (area < 0.0)))
        return 0;

    if (area < 0.0) {
        int s = i1;

        i1   = i2;
        i2   = s;
        x1   = dev->vtx[i1].x;
        y1   = dev->vtx[i1].y;
        x2   = dev->vtx[i2].x;
        y2   = dev->vtx[i2].y;
        area = -area;
    }

    t->regs     = dev->regs3d;
    t->tex      = dev->tex;
    t->z_from_w = dev->s4_z_from_w;
    t->v[0]     = dev->vtx[i0];
    t->v[1]     = dev->vtx[i1];
    t->v[2]     = dev->vtx[i2];
    t->x0       = x0;
    t->y0       = y0;
    t->x1       = x1;
    t->y1       = y1;
    t->x2       = x2;
    t->y2       = y2;
    t->area     = area;

    for (int i = 0; i < 3; i++) {
        int n = (i == 0) ? i0 : ((i == 1) ? i1 : i2);

        savage_3d_unpack_color(dev->vtx[(dlc & 0x10000000) ? flat : n].diff, t->cd[i]);
        savage_3d_unpack_color(dev->vtx[(dlc & 0x10000000) ? flat : n].spec, t->spc[i]);
        t->w[i] = (dev->vtx[n].w > 0.0f) ? dev->vtx[n].w : 1.0f;
    }

    t->used[0] = !!(descr & 0x02000000);
    t->used[1] = !!(descr & 0x04000000);
    for (int n = 0; n < 2; n++) {
        t->tw[n] = 1.0f;
        t->th[n] = 1.0f;
        if (!t->used[n])
            continue;
        savage4_tex_setup(dev, n, &dev->tex[n]);
        savage4_pal_latch(dev, &dev->tex[n]);
        t->tw[n] = (float) (1 << dev->tex[n].wlog);
        t->th[n] = (float) (1 << dev->tex[n].hlog);
    }

    t->dx0 = -(y2 - y1);
    t->dx1 = -(y0 - y2);
    t->dx2 = -(y1 - y0);
    t->dy0 = x2 - x1;
    t->dy1 = x0 - x2;
    t->dy2 = x1 - x0;

    t->minx = MAX((int) floor(MIN(x0, MIN(x1, x2))), (int) (dc0 & 0x7ff));
    t->maxx = MIN((int) ceil(MAX(x0, MAX(x1, x2))), (int) (dc1 & 0x7ff));
    t->miny = MAX((int) floor(MIN(y0, MIN(y1, y2))), (int) ((dc0 >> 12) & 0xfff));
    t->maxy = MIN((int) ceil(MAX(y0, MAX(y1, y2))), (int) ((dc1 >> 12) & 0xfff));

    t->tl0 = savage_edge_top_left(x1, y1, x2, y2);
    t->tl1 = savage_edge_top_left(x2, y2, x0, y0);
    t->tl2 = savage_edge_top_left(x0, y0, x1, y1);

    return 1;
}

/* Draw a set-up triangle. With render threads (nthreads > 1) thread tid
   draws only the bands b of 2^savage4_rt_band rows with b % nthreads == tid,
   so no two threads write one pixel (or its Z) and each pixel sees its
   triangles in order. 4-row bands spread 3DMark 99's small triangles best:
   20 emulated s of its Game 1 took 34 s with them, 41 s with 16-row ones. */
static void
savage4_raster(savage_t *dev, const savage4_tri_t *t, int tid, int nthreads)
{
    double x0 = t->x0, y0 = t->y0, x1 = t->x1, y1 = t->y1, x2 = t->x2, y2 = t->y2;
    double area = t->area;

    for (int y = t->miny; y <= t->maxy; y++) {
        /* Beige: pixel centres at integer coordinates (the Direct3D convention;
           upstream 86Box 88c7118dd): S3's OpenGL ICD subtracts 0.5 from every
           vertex, so a full-screen quad arrives as -0.5..639.5 and centres at
           x + 0.5 left its last row and column on the edges, undrawn. */
        double py = y;

        if ((nthreads > 1) && (((y >> savage4_rt_band) % nthreads) != tid)) {
            y |= (1 << savage4_rt_band) - 1; /* the rest of this band is another thread's */
            continue;
        }

        for (int x = t->minx; x <= t->maxx; x++) {
            double px = x;
            double e0 = savage_edge(x1, y1, x2, y2, px, py);
            double e1 = savage_edge(x2, y2, x0, y0, px, py);
            double e2 = savage_edge(x0, y0, x1, y1, px, py);
            float  uv[4] = { 0.0f, 0.0f, 0.0f, 0.0f }, lod[2] = { 0.0f, 0.0f };
            float  z, rhw, c[4], s[4];

            if ((e0 < 0.0) || (e1 < 0.0) || (e2 < 0.0))
                continue;
            if (((e0 == 0.0) && !t->tl0) || ((e1 == 0.0) && !t->tl1) || ((e2 == 0.0) && !t->tl2))
                continue;

            {
                float b0 = (float) (e0 / area) * t->w[0];
                float b1 = (float) (e1 / area) * t->w[1];
                float b2 = (float) (e2 / area) * t->w[2];
                float q  = b0 + b1 + b2;

                b0 /= q;
                b1 /= q;
                b2 /= q;
                for (int k = 0; k < 4; k++) {
                    c[k] = b0 * t->cd[0][k] + b1 * t->cd[1][k] + b2 * t->cd[2][k];
                    s[k] = b0 * t->spc[0][k] + b1 * t->spc[1][k] + b2 * t->spc[2][k];
                }
            }

            for (int n = 0; n < 2; n++) {
                float du, dv, dudy, dvdy, rho;

                if (!t->used[n])
                    continue;
                savage4_uv_at(t, n, t->w, e0 / area, e1 / area, e2 / area, &uv[n * 2], &uv[n * 2 + 1]);
                if (!t->tex[n].mip)
                    continue;
                savage4_uv_at(t, n, t->w, (e0 + t->dx0) / area, (e1 + t->dx1) / area, (e2 + t->dx2) / area, &du, &dv);
                savage4_uv_at(t, n, t->w, (e0 + t->dy0) / area, (e1 + t->dy1) / area, (e2 + t->dy2) / area, &dudy, &dvdy);
                du   = (du - uv[n * 2]) * t->tw[n];
                dv   = (dv - uv[n * 2 + 1]) * t->th[n];
                dudy = (dudy - uv[n * 2]) * t->tw[n];
                dvdy = (dvdy - uv[n * 2 + 1]) * t->th[n];
                rho  = MAX(du * du + dv * dv, dudy * dudy + dvdy * dvdy);
                lod[n] = (rho > 0.0f) ? (0.5f * log2f(rho)) : 0.0f;
            }

            z   = (float) ((e0 * t->v[0].z + e1 * t->v[1].z + e2 * t->v[2].z) / area);
            rhw = (float) ((e0 * t->w[0] + e1 * t->w[1] + e2 * t->w[2]) / area);

            savage4_pixel(dev, t, x, y, z, rhw, uv, lod, c, s);
        }
    }
}

static void savage4_rt_queue(savage_t *dev, const savage4_tri_t *t);

static void
savage4_triangle(savage_t *dev, int i0, int i1, int i2)
{
    savage4_tri_t t;

    if (!savage4_tri_setup(dev, i0, i1, i2, &t))
        return;
    if (dev->rt)
        savage4_rt_queue(dev, &t);
    else
        savage4_raster(dev, &t, 0, 1);
}

/* ------------------------------------------------------------------------ */
/* GPU lane ("gpu_raster"): the triangles as records for vid_s3_savage_gpu.c */
/* ------------------------------------------------------------------------ */

/* Bytes a mip level takes, as savage_tex_mip_setup() lays them out (levels
   of 4x4 and smaller share one block). */
static uint32_t
savage_gpu_level_bytes(const savage_tex_t *t, int level)
{
    int w = MAX(1, (1 << t->wlog) >> level);
    int h = MAX(1, (1 << t->hlog) >> level);

    if ((w > 4) || (h > 4))
        return ((w + 7) >> 3) * ((h + 7) >> 3) * savage_tex_block(t->fmt);
    return savage_tex_block(t->fmt);
}

/* A texture's record, and the memory its texels and palette come from */
static void
savage_gpu_tex(savage_t *dev, const savage_tex_t *t, savage_gpu_tex_t *o, savage_gpu_use_t *u)
{
    int      last = (t->mip && (t->levels > 1)) ? (t->levels - 1) : 0;
    uint32_t size = t->mip_off[last] + savage_gpu_level_bytes(t, last);
    uint32_t base = t->addr & ~7;

    o->fmt    = t->fmt;
    o->wlog   = t->wlog;
    o->hlog   = t->hlog;
    o->levels = t->levels;
    o->umode  = t->umode;
    o->vmode  = t->vmode;
    o->filter = t->filter;
    o->mip    = t->mip;
    o->bias   = t->bias;
    o->key    = t->key;
    o->transp = t->transp;
    o->used   = 1;
    o->xpr    = t->xpr;
    o->tw     = (float) (1 << t->wlog);
    o->th     = (float) (1 << t->hlog);
    for (int i = 0; i < 12; i++)
        o->mip_off[i] = t->mip_off[i];

    if (t->addr & 1) {
        o->in_arena               = 1;
        u->sys_addr[u->nsys]      = base;
        u->sys_size[u->nsys]      = (size + 3) & ~3;
        u->sys_out[u->nsys++]     = &o->base;
    } else {
        uint32_t lo = base & dev->svga.vram_mask;

        o->base             = base;
        u->rd_lo[u->nrd]    = lo;
        u->rd_hi[u->nrd++]  = lo + size;
    }

    if ((t->fmt == 1) || (t->fmt == 2) || (t->fmt == 7)) {
        if (t->pal_lut) {
            /* the Savage4's latched palette, keyed by its load */
            o->pal_arena          = 1;
            u->sys_addr[u->nsys]  = dev->s4_pal_gen;
            u->sys_size[u->nsys]  = 512;
            u->sys_src[u->nsys]   = t->pal_lut;
            u->sys_out[u->nsys++] = &o->pal;
        } else if (t->palsys) {
            o->pal_arena          = 1;
            u->sys_addr[u->nsys]  = t->pal;
            u->sys_size[u->nsys]  = 512;
            u->sys_out[u->nsys++] = &o->pal;
        } else {
            uint32_t lo = t->pal & dev->svga.vram_mask;

            o->pal             = t->pal;
            u->rd_lo[u->nrd]   = lo;
            u->rd_hi[u->nrd++] = lo + 512;
        }
    }
}

/* A tiled surface the triangle reads and writes: rows miny..maxy of its
   tiles. -1 (a reason) if the lane cannot take it. */
static int
savage_gpu_surface(savage_t *dev, savage_gpu_use_t *u, uint32_t base, int tiles, int bpp, int kind, int maxx, int miny, int maxy)
{
    int      tws = (bpp == 4) ? 5 : 6;
    int      ths = (bpp == 1) ? 5 : 4;
    uint32_t row = (uint32_t) tiles << 11;
    uint32_t lo  = (base + ((uint32_t) (miny >> ths)) * row) & dev->svga.vram_mask;

    /* past the surface's width the tiled addresses wrap into other pixels' */
    if ((maxx >> tws) >= tiles)
        return SAVAGE_GPU_FB_ALIAS;
    u->wr_lo[u->nwr]    = lo;
    u->wr_hi[u->nwr]    = lo + (uint32_t) ((maxy >> ths) - (miny >> ths) + 1) * row;
    u->wr_key[u->nwr++] = ((base & dev->svga.vram_mask) >> 11) | ((uint32_t) tiles << 16) | ((uint32_t) bpp << 23) | ((uint32_t) kind << 26);
    return -1;
}

/* Queue a triangle, closing the batch when the lane says so. 1 if queued,
   0 to draw it on the CPU. */
static int
savage_gpu_queue(savage_t *dev, savage_gpu_state_t *st, const savage_gpu_tri_t *t, const savage_gpu_use_t *u,
                 const savage_vtx_t *v)
{
    for (;;) {
        int r = savage_gpu_add(dev->gpu, st, t, u);

        if (r == SAVAGE_GPU_FLUSH) {
            savage_gpu_sync(dev);
            continue;
        }
        if (r != SAVAGE_GPU_QUEUED)
            return 0;
        break;
    }

    /* the replay record: the registers (when they changed) and vertices */
    if (!dev->gpu_nregs || memcmp(dev->gpu_regs + (dev->gpu_nregs - 1) * 256, dev->regs3d, 256 * 4)) {
        if (dev->gpu_nregs == dev->gpu_regs_cap) {
            dev->gpu_regs_cap = dev->gpu_regs_cap ? (dev->gpu_regs_cap << 1) : 64;
            dev->gpu_regs     = (uint32_t *) realloc(dev->gpu_regs, (size_t) dev->gpu_regs_cap * 256 * 4);
        }
        memcpy(dev->gpu_regs + dev->gpu_nregs * 256, dev->regs3d, 256 * 4);
        dev->gpu_nregs++;
    }
    if (dev->gpu_nrtris == dev->gpu_rtris_cap) {
        dev->gpu_rtris_cap = dev->gpu_rtris_cap ? (dev->gpu_rtris_cap << 1) : 1024;
        dev->gpu_rtris     = realloc(dev->gpu_rtris, (size_t) dev->gpu_rtris_cap * sizeof(savage_gpu_replay_t));
    }
    {
        savage_gpu_replay_t *r = (savage_gpu_replay_t *) dev->gpu_rtris + dev->gpu_nrtris++;

        r->regs = dev->gpu_nregs - 1;
        r->v[0] = v[0];
        r->v[1] = v[1];
        r->v[2] = v[2];
    }
    return 1;
}

static void
savage_gpu_edges(savage_gpu_tri_t *t, double x0, double y0, double x1, double y1, double x2, double y2, double area)
{
    const double ea[3] = { x2 - x1, x0 - x2, x1 - x0 };
    const double eb[3] = { y2 - y1, y0 - y2, y1 - y0 };

    memcpy(t->area, &area, 8);
    for (int i = 0; i < 3; i++) {
        memcpy(t->ea[i], &ea[i], 8);
        memcpy(t->eb[i], &eb[i], 8);
    }
    t->ax[0] = (float) x1;
    t->ay[0] = (float) y1;
    t->ax[1] = (float) x2;
    t->ay[1] = (float) y2;
    t->ax[2] = (float) x0;
    t->ay[2] = (float) y0;
}

/* savage_3d_triangle()'s set-up, its side effects included; 1 if the
   triangle is queued (or draws nothing), 0 for the CPU. */
static int
savage3d_gpu_triangle(savage_t *dev, int i0, int i1, int i2)
{
    uint32_t           draw  = dev->regs3d[R3D_DRAW_CTRL];
    uint32_t           sc_tl = dev->regs3d[R3D_SCISSOR_TL];
    uint32_t           sc_br = dev->regs3d[R3D_SCISSOR_BR];
    int                persp = !(draw & 0x80000000);
    double             x0 = dev->vtx[i0].x, y0 = dev->vtx[i0].y;
    double             x1 = dev->vtx[i1].x, y1 = dev->vtx[i1].y;
    double             x2 = dev->vtx[i2].x, y2 = dev->vtx[i2].y;
    double             area = savage_edge(x0, y0, x1, y1, x2, y2);
    int                cull = (draw >> 2) & 3;
    uint32_t           tex  = dev->regs3d[R3D_TEX_CTRL];
    int                do_lod = (tex & 0x10000) && !(tex & 4);
    float              save_uv[3][2];
    savage_vtx_t       orig[3] = { dev->vtx[i0], dev->vtx[i1], dev->vtx[i2] };
    savage_gpu_state_t st;
    savage_gpu_tri_t   t;
    savage_gpu_use_t   u;
    uint32_t           zctrl = dev->regs3d[R3D_ZBUF_CTRL];
    int                why   = -1;

    if (area == 0.0)
        return 1;
    if (((cull == 2) && (area > 0.0)) || ((cull == 3) && (area < 0.0)))
        return 1;
    if (area < 0.0) {
        int s = i1;

        i1   = i2;
        i2   = s;
        x1   = dev->vtx[i1].x;
        y1   = dev->vtx[i1].y;
        x2   = dev->vtx[i2].x;
        y2   = dev->vtx[i2].y;
        area = -area;
    }

    memset(&st, 0, sizeof(st));
    memset(&t, 0, sizeof(t));
    memset(&u, 0, sizeof(u));
    st.chip      = 0;
    st.vram_mask = dev->svga.vram_mask;
    for (int i = 0; i < SAVAGE_GPU_NREGS; i++)
        st.regs[i] = dev->regs3d[SAVAGE_GPU_REG0 + i];

    if (tex & 0x10000) {
        savage3d_tex_setup(dev, &dev->tex[0]);
        savage_gpu_tex(dev, &dev->tex[0], &st.tex[0], &u);
        if (tex & 0x3000) {
            for (int i = 0; i < 3; i++) {
                int n = (i == 0) ? i0 : ((i == 1) ? i1 : i2);

                save_uv[i][0] = dev->vtx[n].u;
                save_uv[i][1] = dev->vtx[n].v;
                if ((tex & 0x1000) && (n != i0))
                    dev->vtx[n].u -= floorf(dev->vtx[n].u - dev->vtx[i0].u + 0.5f);
                if ((tex & 0x2000) && (n != i0))
                    dev->vtx[n].v -= floorf(dev->vtx[n].v - dev->vtx[i0].v + 0.5f);
            }
        }
    }

    for (int i = 0; i < 3; i++) {
        int n = (i == 0) ? i0 : ((i == 1) ? i1 : i2);

        t.diff[i] = dev->vtx[(draw & 0x20) ? i0 : n].diff;
        t.spec[i] = dev->vtx[(draw & 0x20) ? i0 : n].spec;
        t.w[i]    = (persp && (dev->vtx[n].w > 0.0f)) ? dev->vtx[n].w : 1.0f;
        t.z[i]    = dev->vtx[n].z;
        t.u[i]    = dev->vtx[n].u;
        t.v[i]    = dev->vtx[n].v;
    }

    if ((tex & 0x10000) && (tex & 0x3000)) {
        for (int i = 0; i < 3; i++) {
            int n = (i == 0) ? i0 : ((i == 1) ? i1 : i2);

            dev->vtx[n].u = save_uv[i][0];
            dev->vtx[n].v = save_uv[i][1];
        }
    }

    {
        int sx0 = sc_tl & 0x7ff;
        int sy0 = (sc_tl >> 16) & 0x7ff;
        int sx1 = sc_br & 0xfff;
        int sy1 = (sc_br >> 16) & 0xfff;

        t.minx = MAX((int) floor(MIN(x0, MIN(x1, x2))), sx0);
        t.maxx = MIN((int) ceil(MAX(x0, MAX(x1, x2))), sx1);
        t.miny = MAX((int) floor(MIN(y0, MIN(y1, y2))), sy0);
        t.maxy = MIN((int) ceil(MAX(y0, MAX(y1, y2))), sy1);
    }
    if ((t.minx > t.maxx) || (t.miny > t.maxy))
        return 1;

    t.flags = (savage_edge_top_left(x1, y1, x2, y2) ? SAVAGE_GPU_TL0 : 0) | (savage_edge_top_left(x2, y2, x0, y0) ? SAVAGE_GPU_TL1 : 0)
        | (savage_edge_top_left(x0, y0, x1, y1) ? SAVAGE_GPU_TL2 : 0) | (do_lod ? SAVAGE_GPU_LOD : 0);
    savage_gpu_edges(&t, x0, y0, x1, y1, x2, y2, area);
    u.lod = do_lod;

    if (zctrl & 0x08) {
        uint32_t dst   = dev->regs3d[R3D_DST_CTRL];
        int      dtile = dst & 0x7f;

        why = savage_gpu_surface(dev, &u, ((dst >> 8) & 0x1fff) << 11, dtile ? dtile : 1, (((dst >> 28) & 3) == 2) ? 4 : 2, 0,
                                 t.maxx, t.miny, t.maxy);
    }
    if ((why < 0) && (zctrl & 0x20)) {
        uint32_t zoff   = dev->regs3d[R3D_ZBUF_OFFSET];
        int      ztiles = (zoff >> 25) & 0x3f;

        why = savage_gpu_surface(dev, &u, (zoff & 0x1fff) << 11, ztiles ? ztiles : 1, (zoff & 0x80000000) ? 4 : 2, 1, t.maxx, t.miny,
                                 t.maxy);
    }
    if (why >= 0) {
        savage_gpu_fallback(dev->gpu, why);
        return 0;
    }
    return savage_gpu_queue(dev, &st, &t, &u, orig);
}

/* savage4_triangle()'s set-up, likewise */
static int
savage4_gpu_triangle(savage_t *dev, int i0, int i1, int i2)
{
    uint32_t           dlc   = dev->regs3d[S4_DRAW_LOCAL];
    uint32_t           dc0   = dev->regs3d[S4_DRAW_CTRL0];
    uint32_t           dc1   = dev->regs3d[S4_DRAW_CTRL1];
    uint32_t           descr = dev->regs3d[S4_TEX_DESCR];
    uint32_t           zctrl = dev->regs3d[S4_ZBUF_CTRL];
    double             x0 = dev->vtx[i0].x, y0 = dev->vtx[i0].y;
    double             x1 = dev->vtx[i1].x, y1 = dev->vtx[i1].y;
    double             x2 = dev->vtx[i2].x, y2 = dev->vtx[i2].y;
    double             area = savage_edge(x0, y0, x1, y1, x2, y2);
    int                cull = (dc1 >> 26) & 3;
    int                flat = i2;
    int                used[2];
    savage_vtx_t       orig[3] = { dev->vtx[i0], dev->vtx[i1], dev->vtx[i2] };
    savage_gpu_state_t st;
    savage_gpu_tri_t   t;
    savage_gpu_use_t   u;
    int                why = -1;

    dev->s4_z_from_w = dev->vtx[i0].noz && dev->vtx[i1].noz && dev->vtx[i2].noz;
    if (area == 0.0)
        return 1;
    if (((cull == 2) && (area > 0.0)) || ((cull == 3) && (area < 0.0)))
        return 1;
    if (area < 0.0) {
        int s = i1;

        i1   = i2;
        i2   = s;
        x1   = dev->vtx[i1].x;
        y1   = dev->vtx[i1].y;
        x2   = dev->vtx[i2].x;
        y2   = dev->vtx[i2].y;
        area = -area;
    }

    memset(&st, 0, sizeof(st));
    memset(&t, 0, sizeof(t));
    memset(&u, 0, sizeof(u));
    st.chip      = 1;
    st.vram_mask = dev->svga.vram_mask;
    for (int i = 0; i < SAVAGE_GPU_NREGS; i++)
        st.regs[i] = dev->regs3d[SAVAGE_GPU_REG0 + i];

    for (int i = 0; i < 3; i++) {
        int n = (i == 0) ? i0 : ((i == 1) ? i1 : i2);

        t.diff[i] = dev->vtx[(dlc & 0x10000000) ? flat : n].diff;
        t.spec[i] = dev->vtx[(dlc & 0x10000000) ? flat : n].spec;
        t.w[i]    = (dev->vtx[n].w > 0.0f) ? dev->vtx[n].w : 1.0f;
        t.z[i]    = dev->vtx[n].z;
        t.u[i]    = dev->vtx[n].u;
        t.v[i]    = dev->vtx[n].v;
        t.u1[i]   = dev->vtx[n].u1;
        t.v1[i]   = dev->vtx[n].v1;
    }

    used[0] = !!(descr & 0x02000000);
    used[1] = !!(descr & 0x04000000);
    for (int n = 0; n < 2; n++) {
        if (!used[n])
            continue;
        savage4_tex_setup(dev, n, &dev->tex[n]);
        savage4_pal_latch(dev, &dev->tex[n]);
        savage_gpu_tex(dev, &dev->tex[n], &st.tex[n], &u);
        if (dev->tex[n].mip)
            u.lod = 1;
    }

    t.minx = MAX((int) floor(MIN(x0, MIN(x1, x2))), (int) (dc0 & 0x7ff));
    t.maxx = MIN((int) ceil(MAX(x0, MAX(x1, x2))), (int) (dc1 & 0x7ff));
    t.miny = MAX((int) floor(MIN(y0, MIN(y1, y2))), (int) ((dc0 >> 12) & 0xfff));
    t.maxy = MIN((int) ceil(MAX(y0, MAX(y1, y2))), (int) ((dc1 >> 12) & 0xfff));
    if ((t.minx > t.maxx) || (t.miny > t.maxy))
        return 1;

    t.flags = (savage_edge_top_left(x1, y1, x2, y2) ? SAVAGE_GPU_TL0 : 0) | (savage_edge_top_left(x2, y2, x0, y0) ? SAVAGE_GPU_TL1 : 0)
        | (savage_edge_top_left(x0, y0, x1, y1) ? SAVAGE_GPU_TL2 : 0) | (dev->s4_z_from_w ? SAVAGE_GPU_ZFROMW : 0) | SAVAGE_GPU_ICTR;
    savage_gpu_edges(&t, x0, y0, x1, y1, x2, y2, area);

    if (dlc & 0x04000000) {
        uint32_t dst = dev->regs3d[S4_DST_CTRL];

        why = savage_gpu_surface(dev, &u, ((dst >> 8) & 0x3fff) << 11, (dst & 0x7f) ? (dst & 0x7f) : 1, (dst & 0x80000000) ? 4 : 2, 0,
                                 t.maxx, t.miny, t.maxy);
    }
    if ((why < 0) && (zctrl & 0x20)) {
        uint32_t zoff   = dev->regs3d[S4_ZBUF_OFFSET];
        int      ztiles = (zoff >> 25) & 0x3f;

        why = savage_gpu_surface(dev, &u, (zoff & 0x3fff) << 11, ztiles ? ztiles : 1, (zoff & 0x80000000) ? 4 : 2, 1, t.maxx, t.miny,
                                 t.maxy);
    }
    if (why >= 0) {
        savage_gpu_fallback(dev->gpu, why);
        return 0;
    }
    return savage_gpu_queue(dev, &st, &t, &u, orig);
}

/* Draw the queued triangles on the CPU, from their records */
static void savage2000_gpu_replay(savage_t *dev);

static void
savage_gpu_replay(savage_t *dev)
{
    uint32_t     regs[256];
    savage_vtx_t vtx[4];
    savage_tex_t tex[2];
    int          zw = dev->s4_z_from_w;

    if (dev->chip == SAVAGE_2000) {
        savage2000_gpu_replay(dev);
        return;
    }
    memcpy(regs, dev->regs3d, sizeof(regs));
    memcpy(vtx, dev->vtx, sizeof(vtx));
    memcpy(tex, dev->tex, sizeof(tex));
    dev->gpu_replaying = 1;
    for (int i = 0; i < dev->gpu_nrtris; i++) {
        const savage_gpu_replay_t *r = (const savage_gpu_replay_t *) dev->gpu_rtris + i;

        memcpy(dev->regs3d, dev->gpu_regs + r->regs * 256, sizeof(regs));
        dev->vtx[0] = r->v[0];
        dev->vtx[1] = r->v[1];
        dev->vtx[2] = r->v[2];
        if (dev->chip == SAVAGE_4)
            savage4_triangle(dev, 0, 1, 2);
        else
            savage_3d_triangle(dev, 0, 1, 2);
    }
    dev->gpu_replaying = 0;
    memcpy(dev->regs3d, regs, sizeof(regs));
    memcpy(dev->vtx, vtx, sizeof(vtx));
    memcpy(dev->tex, tex, sizeof(tex));
    dev->s4_z_from_w = zw;
}

/* ------------------------------------------------------------------------ */
/* Render threads ("gpu_raster" 2, multiple host cores): the Savage4's and   */
/* Savage2000's triangles drawn by worker threads, as upstream 86Box's       */
/* Savage4 does                                                              */
/* ------------------------------------------------------------------------ */

/* The emulation thread sets each triangle up (savage4_tri_setup()) and queues
   a copy of what drawing it reads: the triangle, the 3D registers, the two
   textures and the latched palette. Every worker goes through every job and
   draws its own bands of rows of it (savage4_raster()), so the pixels come out
   as the in-order renderer draws them. Whatever touches video memory
   otherwise waits for the queue first: savage_gpu_sync(), at the same points
   as the GPU lane. A triangle that reads what queued ones write (render to
   texture), a texture in system memory (read through the bus, which only the
   emulation thread may) or a surface narrower than the triangle (the tiled
   addresses wrap into other bands) waits for the queue and is drawn on the
   emulation thread. The Savage2000's jobs (savage2000_job_t) go through the
   same ring; savage2000_rt_queue() has what is different for them. */
#define S4RT_MAX  8
#define S4RT_RING 256 /* jobs, a power of two */
#define S2KRT_RING   2048 /* the Savage2000's jobs, and the states they share, powers of two */
#define S2KRT_STATES 256
#define S2KRT_SURF   8  /* surfaces the queued triangles of a Savage2000 may write */

#if defined(__x86_64__) || defined(__i386__)
#    define S4RT_PAUSE() __builtin_ia32_pause()
#else
#    define S4RT_PAUSE() \
        do {             \
        } while (0)
#endif

/* Render threads: SAVAGE_RENDER_THREADS (1-8), else half the host's logical
   processors, from two to four, on the Savage2000 to eight. (On an i7-12700K
   eight were no faster than four on the Savage4, where every thread steps
   through every triangle; the Savage2000's pixels cost more and go on gaining.) */
static int
savage4_rt_threads(const savage_t *dev)
{
    const char *e = getenv("SAVAGE_RENDER_THREADS");
    int         n = 0;

    if (e && (atoi(e) > 0))
        return MIN(atoi(e), S4RT_MAX);
#ifdef _WIN32
    e = getenv("NUMBER_OF_PROCESSORS");
    if (e)
        n = atoi(e);
#else
    n = (int) sysconf(_SC_NPROCESSORS_ONLN);
#endif
    n /= 2;
    return (n < 2) ? 2 : MIN(n, (dev->chip == SAVAGE_2000) ? 8 : 4);
}

typedef struct savage4_rjob_t {
    savage4_tri_t t;
    uint32_t      regs[256];
    savage_tex_t  tex[2];
    uint16_t      pal[256];
} savage4_rjob_t;

struct savage4_rt_t;

typedef struct savage4_rworker_t {
    struct savage4_rt_t *rt;
    int                  tid;
    atomic_uint          head;   /* jobs this thread is done with */
    atomic_int           asleep; /* waits, or is about to wait, on wake */
    event_t             *wake;
    thread_t            *thread;
    char                 pad[64];
} savage4_rworker_t;

typedef struct savage4_rt_t {
    savage_t         *dev;
    int               n;
    uint32_t          ring; /* the jobs' places */
    atomic_uint       tail; /* jobs queued (only the emulation thread writes it) */
    atomic_int        run;
    atomic_int        waiting; /* the emulation thread waits on done */
    event_t          *done;
    savage4_rjob_t   *jobs;
    savage2000_job_t *jobs2k; /* the Savage2000's, in place of jobs */
    savage2000_tri_t *states; /* ... and what they point at */
    uint32_t          state_last[S2KRT_STATES]; /* the job after the last one with a state */
    uint32_t          state;  /* the state in use */
    savage4_rworker_t w[S4RT_MAX];
    /* what the queued triangles write, since the queue was last empty */
    uint32_t          wr_lo, wr_hi;
    /* ... and surface by surface (the Savage2000) */
    savage2000_surf_t surf[S2KRT_SURF];
    int               nsurf;
    int               checked; /* the state in use may read what it reads */
    /* the pages that queued triangles have textures in, a bit each */
    int               nread;
    uint64_t          read[(64 << 20 >> 12) / 64];
    uint64_t          tris, inline_tris, waits;
    uint64_t          why[4]; /* the Savage2000's drawn in order: textures too big to copy, target too narrow, target read, target and depth the same */
    /* SAVAGE_3D_VERIFY: video memory before the first job since the last
       sync and those jobs, drawn again in order at the sync and compared */
    int               verify;
    uint8_t          *vsnap, *vthr;
    savage4_rjob_t   *vjobs;
    savage2000_job_t *vjobs2k;
    savage2000_tri_t *vstates; /* a state for each of them */
    int               nvjobs, vjobs_cap;
    uint64_t          vbatches, vbad, vbytes;
} savage4_rt_t;

/* Point a job's triangle at its own copies. */
static void
savage4_rjob_fix(savage4_rjob_t *job)
{
    for (int n = 0; n < 2; n++)
        if (job->tex[n].pal_lut)
            job->tex[n].pal_lut = job->pal;
    job->t.regs = job->regs;
    job->t.tex  = job->tex;
}

static void
savage4_rt_thread(void *priv)
{
    savage4_rworker_t *w  = (savage4_rworker_t *) priv;
    savage4_rt_t      *rt = w->rt;

    for (;;) {
        uint32_t h = atomic_load(&w->head);

        if (h == atomic_load(&rt->tail)) {
            int spin;

            if (!atomic_load(&rt->run))
                break;
            for (spin = 0; (spin < 4000) && (h == atomic_load(&rt->tail)) && atomic_load(&rt->run); spin++)
                S4RT_PAUSE();
            if (h != atomic_load(&rt->tail))
                continue;
            thread_reset_event(w->wake);
            atomic_store(&w->asleep, 1);
            if ((h == atomic_load(&rt->tail)) && atomic_load(&rt->run))
                thread_wait_event(w->wake, -1);
            atomic_store(&w->asleep, 0);
            continue;
        }

        if (rt->jobs2k) {
            const savage2000_job_t *job = &rt->jobs2k[h & (rt->ring - 1)];

            savage2000_job(rt->dev, job, job->t, w->tid, rt->n);
        } else
            savage4_raster(rt->dev, &rt->jobs[h & (S4RT_RING - 1)].t, w->tid, rt->n);
        atomic_store(&w->head, h + 1);
        if (atomic_load(&rt->waiting))
            thread_set_event(rt->done);
    }
}

/* The job every worker is done with. */
static uint32_t
savage4_rt_head(savage4_rt_t *rt)
{
    uint32_t tail = atomic_load(&rt->tail);
    uint32_t min  = tail;

    for (int i = 0; i < rt->n; i++) {
        uint32_t h = atomic_load(&rt->w[i].head);

        if ((int32_t) (h - min) < 0)
            min = h;
    }
    return min;
}

/* Wait until every worker is done with the jobs before target. */
static void
savage4_rt_wait(savage4_rt_t *rt, uint32_t target)
{
    int spin = 0;

    rt->waits++;
    while ((int32_t) (savage4_rt_head(rt) - target) < 0) {
        if (spin++ < 4000) {
            S4RT_PAUSE();
            continue;
        }
        thread_reset_event(rt->done);
        atomic_store(&rt->waiting, 1);
        if ((int32_t) (savage4_rt_head(rt) - target) < 0)
            thread_wait_event(rt->done, 1);
    }
    atomic_store(&rt->waiting, 0);
}

static int
savage4_rt_pending(savage_t *dev)
{
    return dev->rt && ((savage4_rt_head(dev->rt) != atomic_load(&dev->rt->tail)) || dev->rt->nvjobs);
}

/* Everything queued drawn: before anything else touches video memory. */
static void
savage4_rt_sync(savage_t *dev)
{
    savage4_rt_t *rt = dev->rt;

    if (savage4_rt_pending(dev))
        savage4_rt_wait(rt, atomic_load(&rt->tail));

    if (rt->verify && rt->nvjobs) {
        /* the threads' bytes aside, the jobs again in order over the
           memory they started from; VRAM keeps the in-order result */
        uint32_t lo = rt->wr_lo, hi = MIN(rt->wr_hi, dev->svga.vram_max);
        uint64_t bad = 0;
        int      shown = 0;

        memcpy(rt->vthr + lo, dev->svga.vram + lo, hi - lo);
        memcpy(dev->svga.vram + lo, rt->vsnap + lo, hi - lo);
        for (int i = 0; i < rt->nvjobs; i++) {
            if (rt->jobs2k)
                savage2000_job(dev, &rt->vjobs2k[i], rt->vjobs2k[i].t ? &rt->vstates[i] : NULL, 0, 1);
            else
                savage4_raster(dev, &rt->vjobs[i].t, 0, 1);
        }
        for (uint32_t a = lo; a < hi; a++) {
            if (rt->vthr[a] == dev->svga.vram[a])
                continue;
            if (shown++ < 8)
                pclog("Savage render threads verify: batch %llu, %06x: threads %02x, in order %02x\n",
                      (unsigned long long) rt->vbatches, a, rt->vthr[a], dev->svga.vram[a]);
            bad++;
        }
        if (bad) {
            pclog("Savage render threads verify: batch %llu (%d triangles): %llu bytes differ\n", (unsigned long long) rt->vbatches,
                  rt->nvjobs, (unsigned long long) bad);
            rt->vbad++;
            rt->vbytes += bad;
        }
        rt->vbatches++;
        if (!(rt->vbatches & 4095))
            pclog("Savage render threads verify: %llu batches compared, %llu differed\n", (unsigned long long) rt->vbatches,
                  (unsigned long long) rt->vbad);
        rt->nvjobs = 0;
    }
    rt->wr_lo = rt->wr_hi = 0;
    rt->nsurf = 0;
    if (rt->nread) {
        memset(rt->read, 0, sizeof(rt->read));
        rt->nread = 0;
    }
}

/* [lo, hi) of video memory is read by what is queued. */
static void
savage4_rt_reads(savage4_rt_t *rt, uint32_t lo, uint32_t hi)
{
    for (uint32_t p = lo >> 12; p <= ((hi - 1) >> 12); p++)
        rt->read[p >> 6] |= 1ull << (p & 63);
    rt->nread = 1;
}

/* Whether what is queued reads some of [lo, hi), which is to be written. */
static int
savage4_rt_is_read(const savage4_rt_t *rt, uint32_t lo, uint32_t hi)
{
    if (!rt->nread)
        return 0;
    for (uint32_t p = lo >> 12; p <= ((hi - 1) >> 12); p++) {
        if (rt->read[p >> 6] & (1ull << (p & 63)))
            return 1;
    }
    return 0;
}

/* The bytes a surface's rows miny..maxy take; 0 if the triangle is wider
   than the surface (its tiled addresses would wrap into other rows). */
static int
savage4_rt_surface(savage_t *dev, uint32_t base, int tiles, int bpp, const savage4_tri_t *t, uint32_t *lo, uint32_t *hi)
{
    int      tws = (bpp == 4) ? 5 : 6;
    uint32_t row = (uint32_t) tiles << 11;

    if ((t->maxx >> tws) >= tiles)
        return 0;
    *lo = (base + ((uint32_t) (t->miny >> 4)) * row) & dev->svga.vram_mask;
    *hi = *lo + (uint32_t) ((t->maxy >> 4) - (t->miny >> 4) + 1) * row;
    return 1;
}

/* The ring's next place, once there is room for it; then the job in it to the workers. */
static uint32_t
savage4_rt_slot(savage4_rt_t *rt)
{
    uint32_t tail = atomic_load(&rt->tail);

    if ((tail - savage4_rt_head(rt)) >= rt->ring)
        savage4_rt_wait(rt, tail - rt->ring + (rt->ring >> 2)); /* a quarter free, not a place at a time */
    return tail & (rt->ring - 1);
}

static void
savage4_rt_push(savage4_rt_t *rt)
{
    atomic_store(&rt->tail, atomic_load(&rt->tail) + 1);
    for (int i = 0; i < rt->n; i++)
        if (atomic_load(&rt->w[i].asleep))
            thread_set_event(rt->w[i].wake);
}

static void
savage4_rt_wrote(savage4_rt_t *rt, uint32_t lo, uint32_t hi)
{
    if (rt->wr_hi <= rt->wr_lo) {
        rt->wr_lo = lo;
        rt->wr_hi = hi;
    } else {
        rt->wr_lo = MIN(rt->wr_lo, lo);
        rt->wr_hi = MAX(rt->wr_hi, hi);
    }
}

static void
savage4_rt_queue(savage_t *dev, const savage4_tri_t *t)
{
    savage4_rt_t   *rt   = dev->rt;
    uint32_t        dlc  = t->regs[S4_DRAW_LOCAL];
    uint32_t        lo[2], hi[2];
    int             nw   = 0, ok = 1;
    savage4_rjob_t *job;

    if ((t->minx > t->maxx) || (t->miny > t->maxy))
        return;

    /* what it writes: the destination and the Z buffer */
    if (dlc & 0x04000000) {
        uint32_t dst = t->regs[S4_DST_CTRL];

        ok &= savage4_rt_surface(dev, ((dst >> 8) & 0x3fff) << 11, (dst & 0x7f) ? (dst & 0x7f) : 1, (dst & 0x80000000) ? 4 : 2, t,
                                 &lo[nw], &hi[nw]);
        nw++;
    }
    if (t->regs[S4_ZBUF_CTRL] & 0x20) {
        uint32_t zoff   = t->regs[S4_ZBUF_OFFSET];
        int      ztiles = (zoff >> 25) & 0x3f;

        ok &= savage4_rt_surface(dev, (zoff & 0x3fff) << 11, ztiles ? ztiles : 1, (zoff & 0x80000000) ? 4 : 2, t, &lo[nw], &hi[nw]);
        nw++;
    }

    /* what it reads: textures in video memory, not from what is queued */
    for (int n = 0; ok && (n < 2); n++) {
        const savage_tex_t *tx = &t->tex[n];
        int                 last;
        uint32_t            tlo, thi;

        if (!t->used[n])
            continue;
        if (tx->addr & 1) {
            ok = 0;
            break;
        }
        last = (tx->mip && (tx->levels > 1)) ? (tx->levels - 1) : 0;
        tlo  = (tx->addr & ~7) & dev->svga.vram_mask;
        thi  = tlo + tx->mip_off[last] + savage_gpu_level_bytes(tx, last);
        if ((rt->wr_hi > rt->wr_lo) && (tlo < rt->wr_hi) && (thi > rt->wr_lo))
            savage4_rt_sync(dev); /* render to texture: what it reads first */
        for (int k = 0; k < nw; k++)
            if ((tlo < hi[k]) && (thi > lo[k]))
                ok = 0; /* it reads what it writes */
    }

    if (!ok) {
        savage4_rt_sync(dev);
        rt->inline_tris++;
        savage4_raster(dev, t, 0, 1);
        return;
    }
    for (int k = 0; k < nw; k++) {
        if (savage4_rt_is_read(rt, lo[k], MIN(hi[k], dev->svga.vram_max)))
            savage4_rt_sync(dev); /* render over a texture that queued triangles read */
    }
    for (int n = 0; n < 2; n++) {
        const savage_tex_t *tx   = &t->tex[n];
        int                 last = (tx->mip && (tx->levels > 1)) ? (tx->levels - 1) : 0;
        uint32_t            tlo  = (tx->addr & ~7) & dev->svga.vram_mask;

        if (t->used[n])
            savage4_rt_reads(rt, tlo, MIN(tlo + tx->mip_off[last] + savage_gpu_level_bytes(tx, last), dev->svga.vram_max));
    }

    for (int k = 0; k < nw; k++)
        savage4_rt_wrote(rt, lo[k], hi[k]);

    job    = &rt->jobs[savage4_rt_slot(rt)];
    job->t = *t;
    memcpy(job->regs, t->regs, sizeof(job->regs));
    job->tex[0] = t->tex[0];
    job->tex[1] = t->tex[1];
    for (int n = 0; n < 2; n++)
        if (job->tex[n].pal_lut) {
            memcpy(job->pal, job->tex[n].pal_lut, sizeof(job->pal));
            job->tex[n].pal_lut = job->pal;
        }
    job->t.regs = job->regs;
    job->t.tex  = job->tex;
    rt->tris++;

    if (rt->verify) {
        if (!rt->nvjobs)
            memcpy(rt->vsnap, dev->svga.vram, dev->svga.vram_max); /* before the batch's first job */
        if (rt->nvjobs == rt->vjobs_cap) {
            rt->vjobs_cap = rt->vjobs_cap ? (rt->vjobs_cap * 2) : 256;
            rt->vjobs     = (savage4_rjob_t *) realloc(rt->vjobs, rt->vjobs_cap * sizeof(savage4_rjob_t));
            for (int i = 0; i < rt->nvjobs; i++)
                savage4_rjob_fix(&rt->vjobs[i]);
        }
        rt->vjobs[rt->nvjobs] = *job;
        savage4_rjob_fix(&rt->vjobs[rt->nvjobs++]);
    }

    savage4_rt_push(rt);
}

static savage4_rt_t *
savage4_rt_open(savage_t *dev, int n)
{
    savage4_rt_t *rt = (savage4_rt_t *) calloc(1, sizeof(savage4_rt_t));

    rt->dev  = dev;
    rt->n    = n;
    rt->ring = (dev->chip == SAVAGE_2000) ? S2KRT_RING : S4RT_RING;
    if (dev->chip == SAVAGE_2000) {
        rt->jobs2k = (savage2000_job_t *) calloc(S2KRT_RING, sizeof(savage2000_job_t));
        rt->states = (savage2000_tri_t *) calloc(S2KRT_STATES, sizeof(savage2000_tri_t));
        dev->s2k_state_new = 1;
    } else
        rt->jobs = (savage4_rjob_t *) calloc(S4RT_RING, sizeof(savage4_rjob_t));
    rt->done = thread_create_event();
    {
        const char *v = getenv("SAVAGE_3D_VERIFY");

        rt->verify = v && (*v == '1');
        if (rt->verify) {
            rt->vsnap = (uint8_t *) malloc(dev->svga.vram_max);
            rt->vthr  = (uint8_t *) malloc(dev->svga.vram_max);
            pclog("Savage render threads: SAVAGE_3D_VERIFY: every batch drawn in order too and compared\n");
        }
    }
    atomic_store(&rt->run, 1);
    for (int i = 0; i < n; i++) {
        rt->w[i].rt     = rt;
        rt->w[i].tid    = i;
        rt->w[i].wake   = thread_create_event();
        rt->w[i].thread = thread_create(savage4_rt_thread, &rt->w[i]);
    }
    {
        const char *b = getenv("SAVAGE_RENDER_BAND");

        if (b && (atoi(b) >= 0) && (atoi(b) <= 6))
            savage4_rt_band = atoi(b);
    }
    pclog("Savage%s: 3D on %d render threads\n", (dev->chip == SAVAGE_2000) ? "2000" : "4", n);
    return rt;
}

static void
savage4_rt_close(savage_t *dev)
{
    savage4_rt_t *rt = dev->rt;

    if (!rt)
        return;
    savage4_rt_sync(dev);
    atomic_store(&rt->run, 0);
    for (int i = 0; i < rt->n; i++) {
        thread_set_event(rt->w[i].wake);
        thread_wait(rt->w[i].thread);
        thread_destroy_event(rt->w[i].wake);
    }
    thread_destroy_event(rt->done);
    pclog("Savage render threads: %llu triangles queued, %llu drawn in order, %llu waits\n", (unsigned long long) rt->tris,
          (unsigned long long) rt->inline_tris, (unsigned long long) rt->waits);
    if (rt->verify)
        pclog("Savage render threads: SAVAGE_3D_VERIFY: %llu batches compared, %llu differed (%llu bytes)\n",
              (unsigned long long) rt->vbatches, (unsigned long long) rt->vbad, (unsigned long long) rt->vbytes);
    if (rt->jobs2k)
        pclog("Savage render threads: in order for textures too big to copy %llu, a narrow target %llu, a target it reads %llu, "
              "target and depth in one place %llu\n", (unsigned long long) rt->why[0], (unsigned long long) rt->why[1],
              (unsigned long long) rt->why[2], (unsigned long long) rt->why[3]);
    free(rt->vsnap);
    free(rt->vthr);
    free(rt->vjobs);
    free(rt->vjobs2k);
    free(rt->vstates);
    free(rt->jobs);
    free(rt->jobs2k);
    free(rt->states);
    free(rt);
    dev->rt = NULL;
}

/* Draw the queued triangles: before anything reads or writes VRAM the
   batch may touch. */
static void
savage_gpu_sync(savage_t *dev)
{
    uint32_t lo, hi;
    int      ok;

    if (dev->rt)
        savage4_rt_sync(dev);
    if (!dev->gpu || !savage_gpu_pending(dev->gpu) || dev->gpu_replaying)
        return;

    if (dev->gpu_verify) {
        /* the GPU into a copy, the CPU into VRAM, then compare; the flush
           writes each range it reports whole, so the copy needs no
           filling first */
        if (!dev->gpu_vbuf)
            dev->gpu_vbuf = (uint8_t *) malloc(dev->svga.vram_max);
        ok = savage_gpu_flush(dev->gpu, dev->svga.vram, dev->gpu_vbuf);
        savage_gpu_replay(dev);
        if (ok) {
            uint64_t bad = 0;
            int      shown = 0;

            for (int i = 0; savage_gpu_done(dev->gpu, i, &lo, &hi); i++)
                for (uint32_t a = lo; a < hi; a++) {
                    if (dev->gpu_vbuf[a] == dev->svga.vram[a])
                        continue;
                    if (shown++ < 8)
                        pclog("Savage GPU verify: batch %llu, %06x: GPU %02x, CPU %02x\n", (unsigned long long) dev->gpu_vbatches, a,
                              dev->gpu_vbuf[a], dev->svga.vram[a]);
                    bad++;
                }
            if (bad) {
                pclog("Savage GPU verify: batch %llu (%d triangles): %llu bytes differ\n", (unsigned long long) dev->gpu_vbatches,
                      dev->gpu_nrtris, (unsigned long long) bad);
                dev->gpu_vbad++;
                dev->gpu_vbytes += bad;
            }
            dev->gpu_vbatches++;
            if (!(dev->gpu_vbatches & 4095))
                pclog("Savage GPU verify: %llu batches compared, %llu differed\n", (unsigned long long) dev->gpu_vbatches,
                      (unsigned long long) dev->gpu_vbad);
        } else
            savage_gpu_drop(dev->gpu);
    } else {
        ok = savage_gpu_flush(dev->gpu, dev->svga.vram, dev->svga.vram);
        if (!ok) {
            savage_gpu_drop(dev->gpu);
            savage_gpu_replay(dev);
        }
    }

    for (int i = 0; savage_gpu_done(dev->gpu, i, &lo, &hi); i++)
        for (uint32_t pg = lo >> 12; pg <= ((hi - 1) >> 12); pg++)
            dev->svga.changedvram[pg] = dev->svga.monitor->mon_changeframecount;
    dev->gpu_nrtris = 0;
    dev->gpu_nregs  = 0;
}

static void
savage_triangle(savage_t *dev, int i0, int i1, int i2)
{
    if (dev->gpu && !dev->gpu_replaying) {
        if ((dev->chip == SAVAGE_4) ? savage4_gpu_triangle(dev, i0, i1, i2) : savage3d_gpu_triangle(dev, i0, i1, i2))
            return;
        savage_gpu_sync(dev); /* the CPU draws it after the batch */
    }
    if (dev->chip == SAVAGE_4)
        savage4_triangle(dev, i0, i1, i2);
    else
        savage_3d_triangle(dev, i0, i1, i2);
}

/* The new core: the linear aperture is the core's memory at the offset it stands for, through
   the same data path as the window; the bus time is the card's own (the core's _at() accesses
   charge nothing). */
static int32_t
savage_core_off(svga_t *svga, uint32_t addr)
{
    addr &= svga->decode_mask;
    return (addr >= svga->vram_max) ? -1 : (int32_t) (addr & svga->vram_mask);
}

#define SAVAGE_CORE_RW(suf, type, ff, rd, wr)                                        \
    static type savage_core_read##suf(svga_t *svga, uint32_t addr)                   \
    {                                                                                \
        const int32_t off = savage_core_off(svga, addr);                             \
                                                                                     \
        vgacore_take_cycles(video_timing_get(&svga->timing)->rd);                    \
        return (off < 0) ? (type) ff : vgacore_read##suf##_at(svga, off);            \
    }                                                                                \
    static void savage_core_write##suf(svga_t *svga, uint32_t addr, type val)        \
    {                                                                                \
        const int32_t off = savage_core_off(svga, addr);                             \
                                                                                     \
        vgacore_take_cycles(video_timing_get(&svga->timing)->wr);                    \
        if (off >= 0)                                                                \
            vgacore_write##suf##_at(svga, off, val);                                 \
    }

SAVAGE_CORE_RW(, uint8_t, 0xff, read_b, write_b)
SAVAGE_CORE_RW(w, uint16_t, 0xffff, read_w, write_w)
SAVAGE_CORE_RW(l, uint32_t, 0xffffffff, read_l, write_l)

#define SAVAGE_CORE(svga) (((savage_t *) (svga)->priv)->core)

/* The linear frame buffer and the VGA window: what queued triangles draw
   is there first. */
static uint8_t
s3_savage_linear_read(uint32_t addr, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        return savage_core_read((svga_t *) priv, addr);
    return svga_read_linear(addr, priv);
}

static uint16_t
s3_savage_linear_readw(uint32_t addr, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        return savage_core_readw((svga_t *) priv, addr);
    return svga_readw_linear(addr, priv);
}

static uint32_t
s3_savage_linear_readl(uint32_t addr, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        return savage_core_readl((svga_t *) priv, addr);
    return svga_readl_linear(addr, priv);
}

static void
s3_savage_linear_write(uint32_t addr, uint8_t val, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        savage_core_write((svga_t *) priv, addr, val);
    else
        svga_write_linear(addr, val, priv);
}

static void
s3_savage_linear_writew(uint32_t addr, uint16_t val, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        savage_core_writew((svga_t *) priv, addr, val);
    else
        svga_writew_linear(addr, val, priv);
}

static void
s3_savage_linear_writel(uint32_t addr, uint32_t val, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        savage_core_writel((svga_t *) priv, addr, val);
    else
        svga_writel_linear(addr, val, priv);
}

/* The window: the core's handlers charge the bus time themselves. */
static uint8_t
s3_savage_vga_read(uint32_t addr, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        return vgacore_read(addr, priv);
    return svga_read(addr, priv);
}

static uint16_t
s3_savage_vga_readw(uint32_t addr, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        return vgacore_readw(addr, priv);
    return svga_readw(addr, priv);
}

static uint32_t
s3_savage_vga_readl(uint32_t addr, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        return vgacore_readl(addr, priv);
    return svga_readl(addr, priv);
}

static void
s3_savage_vga_write(uint32_t addr, uint8_t val, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        vgacore_write(addr, val, priv);
    else
        svga_write(addr, val, priv);
}

static void
s3_savage_vga_writew(uint32_t addr, uint16_t val, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        vgacore_writew(addr, val, priv);
    else
        svga_writew(addr, val, priv);
}

static void
s3_savage_vga_writel(uint32_t addr, uint32_t val, void *priv)
{
    savage_gpu_sync((savage_t *) ((svga_t *) priv)->priv);
    if (SAVAGE_CORE((svga_t *) priv))
        vgacore_writel(addr, val, priv);
    else
        svga_writel(addr, val, priv);
}

#include "vid_s3_savage_core.c"

/* A complete vertex: assemble triangles by the primitive type. */
static void
savage_3d_vertex(savage_t *dev, const uint32_t *p, uint32_t cmd)
{
    int      type = (dev->bci.prim_cmd >> 25) & 3; /* 0 list, 1 strip, 2 fan, 3 quad list */
    int      n    = 0;
    int      slot;

    if (type == 3)
        slot = dev->nvtx & 3;
    else if (dev->nvtx < 3)
        slot = dev->nvtx;
    else
        slot = 2;

    /* Unpack X, Y, then the components the command does not switch off. */
    {
        float           x = savage_float(p[n++]);
        float           y = savage_float(p[n++]);
        float           z = (cmd & 0x01) ? 0.0f : savage_float(p[n++]);
        float           w = (cmd & 0x02) ? 1.0f : savage_float(p[n++]);
        uint32_t        d = (cmd & 0x04) ? 0xffffffff : p[n++];
        uint32_t        s = (cmd & 0x08) ? 0x00000000 : p[n++];
        float           u = (cmd & 0x10) ? 0.0f : savage_float(p[n++]);
        float           v = (cmd & 0x20) ? 0.0f : savage_float(p[n++]);
        /* The Savage4's second texture's coordinates (skip bits 6, 7). */
        float           u1 = ((dev->chip != SAVAGE_4) || (cmd & 0x40)) ? 0.0f : savage_float(p[n++]);
        float           v1 = ((dev->chip != SAVAGE_4) || (cmd & 0x80)) ? 0.0f : savage_float(p[n++]);

        if ((dev->nvtx >= 3) && (type != 3)) {
            /* Strip: drop the oldest; fan: keep the centre. */
            if (type == 2)
                dev->vtx[1] = dev->vtx[2];
            else {
                dev->vtx[0] = dev->vtx[1];
                dev->vtx[1] = dev->vtx[2];
            }
        }

        dev->vtx[slot].x  = x;
        dev->vtx[slot].y  = y;
        dev->vtx[slot].z  = z;
        dev->vtx[slot].w  = w;
        dev->vtx[slot].noz = cmd & 0x01;
        dev->vtx[slot].diff = d;
        dev->vtx[slot].spec = s;
        dev->vtx[slot].u  = u;
        dev->vtx[slot].v  = v;
        dev->vtx[slot].u1 = u1;
        dev->vtx[slot].v1 = v1;
    }

    /* Quad list (the Win9x OpenGL ICD's quads): 0-1-2, then 0-2-3. */
    if (type == 3) {
        if (++dev->nvtx == 3) {
            savage_triangle(dev, 0, 1, 2);
            dev->prim_count++;
        } else if (dev->nvtx >= 4) {
            savage_triangle(dev, 0, 2, 3);
            dev->prim_count++;
            dev->nvtx = 0;
        }
        return;
    }

    if (dev->nvtx < 3) {
        dev->nvtx++;
        dev->strip_odd = 0;
    }
    if (dev->nvtx < 3)
        return;

    /* A strip's odd triangles start at their newest vertex (3-2-1, 5-4-3...),
       which is where flat shading takes the colour from: the Win9x OpenGL
       ICD sends a quad as a 4-vertex strip with colours in vertices 0 and 3. */
    if ((type == 1) && dev->strip_odd)
        savage_triangle(dev, 2, 1, 0);
    else
        savage_triangle(dev, 0, 1, 2);
    dev->strip_odd ^= 1;
    dev->prim_count++;

    if (type == 0)
        dev->nvtx = 0;
}

static void
savage_3d_vertex_dword(savage_t *dev, uint32_t val)
{
    dev->bci.prim_buf[dev->bci.prim_dword++] = val;
    if (dev->bci.prim_dword < dev->bci.prim_vert_dwords)
        return;

    dev->bci.prim_dword = 0;
    savage_3d_vertex(dev, dev->bci.prim_buf, dev->bci.prim_cmd);

    if (--dev->bci.skip_count <= 0)
        dev->bci.state = BCI_IDLE;
}

/* DrawPrimitive: vertex count 23:16, continue 24, type 26:25; bits 5:0 switch
   off Z, W, diffuse, specular, U and V. Vertices are D3DTLVERTEX-ordered. */
static void
savage_3d_start(savage_t *dev, uint32_t cmd)
{
    int count = (cmd >> 16) & 0xff;

    dev->bci.prim_cmd         = cmd;
    /* The Savage4 has U1/V1 too, switched off by bits 6 and 7. */
    if (dev->chip == SAVAGE_4)
        dev->bci.prim_vert_dwords = 10 - __builtin_popcount(cmd & 0xff);
    else
        dev->bci.prim_vert_dwords = 8 - __builtin_popcount(cmd & 0x3f);
    dev->bci.prim_dword       = 0;
    dev->bci.skip_count       = count;

    /* Without the continue bit a list, strip or fan starts afresh. */
    if (!(cmd & 0x01000000))
        dev->nvtx = 0;

    if (count)
        dev->bci.state = BCI_3DVERTS;
}

/* An indexed vertex: a whole D3DTLVERTEX (32 bytes) from the vertex buffer
   at VertBufAddr (register 3Eh; bit 0 = system memory, bit 1 = AGP). */
static void
savage_3d_index(savage_t *dev, uint32_t index)
{
    uint32_t vb   = dev->regs3d[0x3e];
    uint32_t v[10];

    /* a vertex buffer in VRAM the queued triangles draw into (unlikely) */
    if (!(vb & 1) && dev->rt) {
        /* the render threads: only if it is in what they draw (32-byte
           Savage3D or up to 40-byte Savage4 vertices) */
        uint32_t lo = ((vb & ~0x1f) + (index << 5)) & dev->svga.vram_mask;
        uint32_t hi = lo + (index << 3) + 72;

        if ((dev->rt->wr_hi > dev->rt->wr_lo) && (lo < dev->rt->wr_hi) && (hi > dev->rt->wr_lo))
            savage4_rt_sync(dev);
    }
    if (!(vb & 1) && dev->gpu && savage_gpu_pending(dev->gpu)) {
        /* the Savage3D's 32-byte vertices, or the Savage4's of up to 40 */
        uint32_t lo = ((vb & ~0x1f) + (index << 5)) & dev->svga.vram_mask;

        if (savage_gpu_writes(dev->gpu, lo, lo + (index << 3) + 72))
            savage_gpu_sync(dev);
    }

    /* Savage4: vertices as the command's skip flags make them. */
    if (dev->chip == SAVAGE_4) {
        int      n    = 10 - __builtin_popcount(dev->bci.prim_cmd & 0xff);
        uint32_t addr = (vb & ~0x1f) + index * (n << 2);

        for (int i = 0; i < n; i++)
            v[i] = savage_3d_read(dev, vb & 1, addr + (i << 2), 4);
        savage_3d_vertex(dev, v, dev->bci.prim_cmd);
        return;
    }

    for (int i = 0; i < 8; i++)
        v[i] = savage_3d_read(dev, vb & 1, (vb & ~3) + (index << 5) + (i << 2), 4);

    savage_3d_vertex(dev, v, 0);
}

static void
savage_3d_index_dword(savage_t *dev, uint32_t val)
{
    savage_3d_index(dev, val & 0xffff);
    if (--dev->bci.skip_count > 0) {
        savage_3d_index(dev, val >> 16);
        dev->bci.skip_count--;
    }
    if (dev->bci.skip_count <= 0)
        dev->bci.state = BCI_IDLE;
}

/* DrawIndexedPrimitive: the first index in bits 15:0, count 23:16, continue
   24, type 26:25; the other indices follow two to a dword. */
static void
savage_3d_start_indexed(savage_t *dev, uint32_t cmd)
{
    int count = (cmd >> 16) & 0xff;

    dev->bci.prim_cmd   = cmd;
    dev->bci.skip_count = count;

    if (!(cmd & 0x01000000))
        dev->nvtx = 0;

    if (!count)
        return;

    /* Savage4: bits 7:0 are skip flags, every index follows the command. */
    if (dev->chip == SAVAGE_4) {
        dev->bci.state = BCI_3DIDX;
        return;
    }

    savage_3d_index(dev, cmd & 0xffff);
    if (--dev->bci.skip_count > 0)
        dev->bci.state = BCI_3DIDX;
}

/* Savage2000: the dwords after a draw command. Type 26:25 (list, strip, fan), continue 24, count
   23:16; bits 10:0 say what the vertices leave out: Z, W, the normal (three values), diffuse,
   specular, two more that no driver sends, and the four texture coordinate pairs (7 is unit 0's).
   X and Y are always there. Indices (88h) come two to a dword. */
static int
savage2000_draw_dwords(uint32_t cmd)
{
    static const uint8_t size[11] = { 1, 1, 3, 1, 1, 1, 1, 2, 2, 2, 2 };
    int                  count    = (cmd >> 16) & 0xff;
    int                  dwords   = 2;

    if ((cmd >> 27) == 0x11)
        return (count + 1) >> 1;
    for (int i = 0; i < 11; i++) {
        if (!(cmd & (1 << i)))
            dwords += size[i];
    }
    return count * dwords;
}

#include "vid_s3_savage2000_3d.c"
#include "vid_s3_savage2000_mc.c"

static void
savage_bci_exec(savage_t *dev, uint32_t val)
{
    dev->bci_hist[dev->bci_hist_pos & 255] = val;
    dev->bci_hist_state[dev->bci_hist_pos & 255] = dev->bci.state;
    dev->bci_hist_pos++;
    if (savage_bci_log)
        pclog("BCI %08x %d\n", val, dev->bci.state);

    /* Anything but 3D state, vertices and indices may touch VRAM (2D, text,
       host data, a flip): the queued triangles land first. */
    if ((dev->gpu && savage_gpu_pending(dev->gpu)) || savage4_rt_pending(dev)) {
        int st   = dev->bci.state;
        int keep = (st == BCI_SETREG) || (st == BCI_3DIDX) || (st == BCI_3DVERTS);
        int s2k  = dev->chip == SAVAGE_2000;

        /* The Savage2000's rectangles may go through the queue, or wait when they are complete
           (savage2000_rt_rect()). */
        if (s2k && (st == BCI_PARAMS)) {
            int slot = dev->bci.slots[dev->bci.slot];

            if ((val & 0xc0000000) && ((slot == P_SRC_XY) || (slot == P_DST_XY) || (slot == P_WH)))
                st = BCI_IDLE; /* the next command */
            else
                keep = savage_cmd_class(dev->bci.cmd) == 0x09;
        }
        if (s2k && (st == BCI_IDLE)) {
            int next = (val & 0xc0000000) ? (int) (val >> 27) : savage_cmd_class(dev->bci.cmd);

            /* a rectangle, a page flip (savage2000_rt_show()), DMA (its own check) */
            keep = (next == 0x09) || (next == 0x14) || (next == 0x16) || (next == 0x1d);
        }

        if (!keep && (st != BCI_PARAMS) && (st != BCI_HOSTDATA) && (st != BCI_CPAT) && (st != BCI_TEXT_HEADER) && (st != BCI_TEXT_DATA)
            && (val & 0xc0000000)) {
            switch (val >> 27) {
                case 0x10: /* draw primitive */
                case 0x11: /* draw indexed primitive */
                case 0x12: /* set registers */
                case 0x13: /* event tag */
                case 0x15: /* command DMA (its own check) */
                case 0x18: /* wait */
                    keep = 1;
                    break;
                default:
                    break;
            }
        }
        if (!keep)
            savage_gpu_sync(dev);
    }

    switch (dev->bci.state) {
        case BCI_PARAMS:
            /* Coordinates never have bits 31:30 set: such a dword where one is
               expected is the next command. The Win9x driver sends a fill's
               command and colour, then a position and size for each clip
               rectangle, so a fill clipped away entirely has none. */
            if (val & 0xc0000000) {
                int slot = dev->bci.slots[dev->bci.slot];

                if ((slot == P_SRC_XY) || (slot == P_DST_XY) || (slot == P_WH))
                    break;
            }
            savage_param(dev, val);
            return;

        case BCI_CPAT: {
            int bytespp = savage_bd_bytespp(savage_bd(dev, savage_dst_bd(dev->bci.cmd)));

            for (int b = 0; b < 4; b++, dev->bci.cpat_n++) {
                int px  = dev->bci.cpat_n / bytespp;
                int sub = dev->bci.cpat_n % bytespp;

                if (px >= 64)
                    break;
                if (!sub)
                    dev->bci.cpat[px] = 0;
                dev->bci.cpat[px] |= ((val >> (b << 3)) & 0xff) << (sub << 3);
            }
            if (--dev->bci.cpat_left <= 0) {
                dev->bci.cpat_left = -1; /* in: the packet runs */
                savage_packet_done(dev);
                dev->bci.cpat_left = 0;
            }
            return;
        }

        case BCI_HOSTDATA:
            if (dev->bci.mono) {
                int row_bytes = (dev->bci.w + 7) >> 3;

                for (int b = 0; b < 4; b++) {
                    if (dev->bci.line >= dev->bci.h)
                        break; /* the image's padding */
                    if (dev->bci.mono_pos < (int) sizeof(dev->bci.line_buf))
                        ((uint8_t *) dev->bci.line_buf)[dev->bci.mono_pos] = val >> (b * 8);
                    if (++dev->bci.mono_pos >= row_bytes) {
                        savage_host_line(dev);
                        dev->bci.mono_pos = 0;
                        dev->bci.line++;
                    }
                }
                if (--dev->bci.mono_left <= 0)
                    dev->bci.state = BCI_IDLE;
                return;
            }
            dev->bci.line_buf[dev->bci.dword++] = val;
            if (dev->bci.dword >= dev->bci.dwords_per_line) {
                savage_host_line(dev);
                dev->bci.dword = 0;
                if (++dev->bci.line >= dev->bci.h)
                    dev->bci.state = BCI_IDLE;
            }
            return;

        case BCI_TEXT_HEADER:
        case BCI_TEXT_DATA:
            savage_text_dword(dev, val);
            return;

        case BCI_TEXT_XY:
            if (!(val & 0xc0000000)) {
                savage_text_dword(dev, val);
                return;
            }
            break;

        case BCI_SETREG:
            if (dev->chip == SAVAGE_2000)
                savage2000_set_register(dev, dev->bci.setreg_index++, val);
            else
                savage_set_register(dev, dev->bci.setreg_index++, val);
            if (--dev->bci.setreg_count <= 0)
                dev->bci.state = BCI_IDLE;
            return;

        case BCI_3DIDX:
            savage_3d_index_dword(dev, val);
            return;

        case BCI_3DVERTS:
            if (dev->chip == SAVAGE_2000)
                savage2000_vertex_dword(dev, val);
            else
                savage_3d_vertex_dword(dev, val);
            return;

        case BCI_SKIP:
            if (!(val & 0xc0000000))
                return;
            break;

        case BCI_SKIPN:
            if (--dev->bci.skip_count <= 0)
                dev->bci.state = BCI_IDLE;
            return;

        default:
            /* A parameter where a command is expected repeats the last 2D packet's coordinates. */
            if (!(val & 0xc0000000)) {
                int cls = savage_cmd_class(dev->bci.cmd);

                if (((cls == 0x09) || (cls == 0x0b)) && (dev->bci.first_coord < dev->bci.nslots)) {
                    dev->bci.slot  = dev->bci.first_coord;
                    dev->bci.state = BCI_PARAMS;
                    savage_param(dev, val);
                }
                /* On the Savage2000 a text's glyphs go on after a register was set among them, as
                   its Windows 9x driver does. */
                if ((dev->chip == SAVAGE_2000) && ((cls == 0x0c) || (cls == 0x0d))) {
                    dev->bci.state = BCI_TEXT_XY;
                    savage_text_dword(dev, val);
                }
                return;
            }
            break;
    }

    dev->bci.state = BCI_IDLE;

    /* The Savage2000's 3D commands are its own. */
    if ((dev->chip == SAVAGE_2000) && (((val >> 27) == 0x10) || ((val >> 27) == 0x11))) {
        savage2000_draw(dev, val);
        return;
    }

    switch (val >> 27) {
        case 0x08 ... 0x0f: /* 2D */
            savage_start_command(dev, val);
            break;

        case 0x10: /* 3D draw primitive: X, Y and the vertex components not switched off */
            savage_3d_start(dev, val);
            break;

        case 0x11: /* 3D draw indexed primitive */
            savage_3d_start_indexed(dev, val);
            break;

        case 0x12: /* set registers */
            dev->bci.setreg_index = val & 0xff;
            dev->bci.setreg_count = (val >> 16) & 0xff;
            if (dev->chip == SAVAGE_2000) { /* the count less one, 16-bit register numbers */
                dev->bci.setreg_index = val & 0xffff;
                dev->bci.setreg_count++;
            }
            if (dev->bci.setreg_count)
                dev->bci.state = BCI_SETREG;
            break;

        case 0x13: /* update the event tag */
            /* The Savage4 has two (status word 1 15:0 and 31:16); bit 22
               picks tag 1, which its Direct3D driver uses to know which
               of its command DMA buffers the engine is done with. */
            /* The Savage2000's bit 24 picks it too: its Windows NT and 2000 drivers
               number their command DMA pages there. */
            if ((dev->chip == SAVAGE_2000) && (val & 0x2000000)) { /* the page flip's */
                dev->flip_tag_next = val & 0xffff;
                dev->flip_tag_wait = 1;
                savage2000_flip_taken(dev);
                break;
            }
            if (((dev->chip >= SAVAGE_4) && (val & 0x400000)) || ((dev->chip == SAVAGE_2000) && (val & 0x1000000)))
                dev->event_tag = (dev->event_tag & 0xffff) | ((val & 0xffff) << 16);
            else
                dev->event_tag = (dev->event_tag & 0xffff0000) | (val & 0xffff);
            s3_savage_update_shadow(dev);
            break;

        case 0x15: /* Savage4: command DMA, (bits 20:0 + 1) QWords of BCI
                      commands from the source address register (51h) */
            if (dev->chip == SAVAGE_4) {
                savage4_command_dma(dev, val & 0x1fffff);
                break;
            }
            if (dev->chip == SAVAGE_2000) {
                savage2000_command_dma(dev, val);
                break;
            }
            s3_savage_log("BCI unknown command %08x\n", val);
            dev->bci.state = BCI_SKIP;
            break;

        case 0x19: /* Savage2000: a scaled copy */
            if (dev->chip == SAVAGE_2000) {
                savage2000_scale(dev);
                break;
            }
            s3_savage_log("BCI unknown command %08x\n", val);
            dev->bci.state = BCI_SKIP;
            break;

        case 0x1d: /* Savage2000: command DMA, whole pages */
            if (dev->chip == SAVAGE_2000) {
                savage2000_command_dma(dev, val);
                break;
            }
            s3_savage_log("BCI unknown command %08x\n", val);
            dev->bci.state = BCI_SKIP;
            break;

        case 0x16: /* Savage2000: its page flip. S3's Direct3D drivers send it plain and wait for the
                      retrace themselves, which takes the new start; S3's MeTaL sets bits 22:21 and
                      goes on at once with the next frame, in the buffer shown until now. */
            if (dev->chip != SAVAGE_2000) {
                s3_savage_log("BCI unknown command %08x\n", val);
                dev->bci.state = BCI_SKIP;
                break;
            }
            /* FALLTHROUGH */
        case 0x14: /* queued page flip: the registers are already set */
            /* The Savage4's parser holds the commands after it until the
               flip is taken at the next frame; this BCI runs them at once,
               so the Direct3D driver's clear of the old front buffer would
               show on the screen being scanned. Take the flip now. */
            if ((dev->chip == SAVAGE_4) || (((val >> 27) == 0x16) && (val & 0x00600000))) {
                /* The flip loads the working MM81C0/81C4 (CR66 bit 4's
                   "or PageFlip command"), PBS included. */
                dev->pri_fb[0] = SREG(dev, 0x81c0);
                dev->pri_fb[1] = SREG(dev, 0x81c4);
                dev->pri_dirty = 0;
                savage2000_flip_taken(dev);
                savage2000_rt_show(dev);
                dev->disp_base = savage_primary_start(dev);
                if (dev->core && dev->core_fb && savage_primary_mmio(dev)) {
                    /* The new core latches the start at VSYNC; this flip, as in the old
                       code, is taken now (the next line shows it). */
                    vgacore_t *c = (vgacore_t *) dev->svga.vgacore;

                    vgacore_catch_up(&dev->svga);
                    svga_recalctimings(&dev->svga);
                    c->fb_latch = c->ext.fb_start;
                } else if (!dev->core && savage_primary_mmio(dev) && ((dev->svga.memaddr_latch << 2) != dev->disp_base)) {
                    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
                    svga_recalctimings(&dev->svga);
                }
            } else if (dev->gpu && (dev->chip == SAVAGE_2000))
                savage_gpu_kick(dev->gpu); /* the picture is wanted at the retrace */
            break;

        case 0x18: /* wait */
            /* Bit 25 (the Savage3D's Win9x driver around page flips, C20001DFh
               then C2000000h at 640x480): wait for the display to reach the
               scan line in 10:0; line 0 is the next frame's start. The rest
               (2D/3D idle) is always met here. */
            if ((dev->chip == SAVAGE_3D) && (val & 0x02000000)) {
                int line = val & 0x7ff;

                if (!line || (dev->svga.vc < line))
                    dev->bci_stall = line + 1;
            }
            break;

        default:
            s3_savage_log("BCI unknown command %08x\n", val);
            dev->bci.state = BCI_SKIP;
            break;
    }
}

static void savage2000_command_dma(savage_t *dev, uint32_t cmd);

/* Room for n more dwords in the queue. */
static void
savage_bci_queue_grow(savage_t *dev, uint32_t n)
{
    uint32_t  size = dev->bci_q_size ? dev->bci_q_size : 4096;
    uint32_t *q;

    if ((dev->bci_q_count + n) <= dev->bci_q_size)
        return;
    while (size < (dev->bci_q_count + n))
        size <<= 1;
    q = (uint32_t *) malloc(size * sizeof(uint32_t));
    for (uint32_t i = 0; i < dev->bci_q_count; i++)
        q[i] = dev->bci_queue[(dev->bci_q_head + i) & (dev->bci_q_size - 1)];
    free(dev->bci_queue);
    dev->bci_queue  = q;
    dev->bci_q_size = size;
    dev->bci_q_head = 0;
}

/* Savage2000: whether the next dword is a new start address that has to wait until the display has
   taken the one before. So it is with three buffers, which S3's Direct3D driver tells the chip by
   numbering them in bits 29:28 of MM81C4: it leaves this order to the chip, and without it draws in
   the buffer on the screen. */
static int
savage2000_flip_held(savage_t *dev)
{
    return (dev->chip == SAVAGE_2000) && (dev->bci.state == BCI_SETREG) && (dev->bci.setreg_index == 0x5070)
        && (SREG(dev, 0x81c4) & 0x30000000) && dev->pri_dirty && (dev->pri_fb[0] != SREG(dev, 0x81c0));
}

/* The next dword from the CPU. */
static void
savage_bci_next(savage_t *dev, uint32_t val)
{
    if (dev->s2k_dma_open) {
        dev->s2k_dma_open = 0;
        if (((val >> 27) == 0x15) || ((val >> 27) == 0x1d)) {
            savage2000_command_dma(dev, val);
            return;
        }
    }
    savage_bci_exec(dev, val);
}

/* Run queued commands until a wait (Savage3D) or a page flip (Savage2000) holds them again. */
static void
savage_bci_drain(savage_t *dev)
{
    while (!dev->bci_stall && dev->bci_q_count) {
        uint32_t val = dev->bci_queue[dev->bci_q_head];

        if (savage2000_flip_held(dev)) {
            dev->bci_stall = 1;
            break;
        }
        dev->bci_q_head = (dev->bci_q_head + 1) & (dev->bci_q_size - 1);
        dev->bci_q_count--;
        if (dev->bci_dma_left) {
            savage_bci_exec(dev, val);
            if (!--dev->bci_dma_left)
                dev->s2k_dma_open = (dev->bci.state != BCI_IDLE);
        } else
            savage_bci_next(dev, val);
    }
    if (!dev->bci_q_count && ((dev->shadow_ctrl & 1) || (dev->chip == SAVAGE_2000)))
        s3_savage_update_shadow(dev);
}

/* A dword written to the BCI: queued behind a wait, or run now. The queue
   (the on-chip FIFO plus the overflow buffer, as the driver sees it in
   status word 0) grows as needed; past 4M dwords the wait gives up. */
static void
s3_savage_bci_write(savage_t *dev, uint32_t val)
{
    int held = 0;

    if (!dev->bci_stall && !dev->bci_q_count) {
        held = savage2000_flip_held(dev);
        if (!held) {
            savage_bci_next(dev, val);
            return;
        }
        dev->bci_stall = 1;
    }

    if (dev->bci_q_count >= (4u << 20)) {
        while (dev->bci_q_count) {
            dev->bci_stall = 0;
            dev->pri_fb[0] = SREG(dev, 0x81c0);
            savage_bci_drain(dev);
        }
        savage_bci_next(dev, val);
        return;
    }
    savage_bci_queue_grow(dev, 1);
    dev->bci_queue[(dev->bci_q_head + dev->bci_q_count) & (dev->bci_q_size - 1)] = val;
    dev->bci_q_count++;
    if (held)
        s3_savage_update_shadow(dev); /* no longer idle */
}

/* Savage4 command DMA: the BCI reads the commands from video or system
   memory (MM48A04: address 31:5, bit 0 system memory, bit 2 AGP) and runs them
   as if written to the FIFO. Commands DMA'd from a DMA'd buffer are not
   nested. */
static void
savage4_command_dma(savage_t *dev, uint32_t qwords_m1)
{
    static int depth;
    uint32_t   src  = dev->regs3d[0x51];
    uint32_t   addr = src & ~0x1f;
    uint32_t   n    = (qwords_m1 + 1) << 1;

    if (depth)
        return;
    if (!(src & 1) && dev->gpu
        && savage_gpu_writes(dev->gpu, addr & dev->svga.vram_mask, (addr & dev->svga.vram_mask) + (n << 2)))
        savage_gpu_sync(dev);
    depth++;
    for (uint32_t i = 0; i < n; i++)
        s3_savage_bci_write(dev, savage_3d_read(dev, src & 1, addr + (i << 2), 4));
    depth--;
}

/* Savage2000 command DMA: the command itself has the 4 KB page of system memory (address bits 31:12
   in 26:7) and the length less one (6:0), in 32 bytes (A8h) or in whole pages (E8h). S3's Windows NT
   and 2000 drivers send all their drawing so, the Windows 9x one the pictures: it sends the whole
   pages, then the rest, wherever that cuts the commands in the buffer. So a DMA command right
   after a DMA that ended inside a command's data is a DMA command, not data. */
static void
savage2000_command_dma(savage_t *dev, uint32_t cmd)
{
    static int depth;
    uint32_t   addr = (cmd & 0x07ffff80) << 5;
    uint32_t   n    = ((cmd & 0x7f) + 1) << ((cmd & 0x40000000) ? 10 : 3);

    if (depth || dev->bci_dma_left)
        return;
    depth++;
    for (uint32_t i = 0; i < n; i++) {
        if (savage2000_flip_held(dev)) {
            /* The rest waits, ahead of what is queued already. */
            n -= i;
            savage_bci_queue_grow(dev, n);
            dev->bci_q_head = (dev->bci_q_head - n) & (dev->bci_q_size - 1);
            for (uint32_t j = 0; j < n; j++)
                dev->bci_queue[(dev->bci_q_head + j) & (dev->bci_q_size - 1)] = savage_3d_read(dev, 1, addr + ((i + j) << 2), 4);
            dev->bci_q_count += n;
            dev->bci_dma_left = n;
            dev->bci_stall    = 1;
            depth--;
            s3_savage_update_shadow(dev);
            return;
        }
        savage_bci_exec(dev, savage_3d_read(dev, 1, addr + (i << 2), 4));
    }
    depth--;
    dev->s2k_dma_open = (dev->bci.state != BCI_IDLE);
}

/* ------------------------------------------------------------------------ */
/* PCI                                                                      */
/* ------------------------------------------------------------------------ */

/* The first of the four CRTC registers that hold the subsystem IDs. */
static int
savage_subsys_cr(const savage_t *dev)
{
    return (dev->chip == SAVAGE_2000) ? 0x95 : 0x81;
}

static uint8_t
s3_savage_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const savage_t *dev = (savage_t *) priv;
    uint8_t         ret = 0x00;

    switch (addr) {
        case 0x00:
            ret = 0x33;
            break;
        case 0x01:
            ret = 0x53;
            break;
        case 0x02:
            ret = dev->device_id & 0xff;
            break;
        case 0x03:
            ret = dev->device_id >> 8;
            break;

        case PCI_REG_COMMAND:
            ret = dev->pci_regs[PCI_REG_COMMAND] & 0x27;
            break;
        case 0x07:
            ret = dev->pci_regs[0x07] & 0x36;
            break;

        case 0x06:
            ret = PCI_STATUS_L_CAPAB | ((dev->chip >= SAVAGE_4) ? 0x20 : 0x00); /* Savage4: 66 MHz */
            break;
        case 0x08:
            ret = (dev->chip == SAVAGE_4) ? 0x04 : 0x00; /* revision, as CR2F */
            break;
        case 0x0b:
            ret = 0x03; /* display controller */
            break;
        case 0x0d:
            ret = dev->pci_regs[0x0d] & 0xf8;
            break;

        case 0x10:
            ret = (dev->chip >= SAVAGE_4) ? 0x00 : 0x08; /* memory, prefetchable on the Savage3D */
            break;
        case 0x12:
            ret = (dev->chip >= SAVAGE_4) ? ((dev->bar0 >> 16) & 0xf8) : 0x00;
            break;
        case 0x13:
            ret = dev->bar0 >> 24;
            break;
        case 0x14:
            ret = (dev->chip >= SAVAGE_4) ? 0x08 : 0x00; /* Savage4 BAR 1: memory, prefetchable */
            break;
        case 0x17:
            ret = (dev->chip >= SAVAGE_4) ? (dev->bar1 >> 24) : 0x00;
            break;
        case 0x18: /* Savage2000 BARs 2-4: memory, prefetchable */
        case 0x1c:
        case 0x20:
            ret = (dev->chip == SAVAGE_2000) ? 0x08 : 0x00;
            break;
        case 0x1b:
        case 0x1f:
        case 0x23:
            ret = (dev->chip == SAVAGE_2000) ? dev->bar_hi[(addr - 0x1b) >> 2] : 0x00;
            break;

        /* The Savage4's subsystem IDs shadow CR81-CR84, the Savage2000's CR95-CR98. */
        case 0x2c:
            ret = (dev->chip >= SAVAGE_4) ? dev->svga.crtc[savage_subsys_cr(dev) + 0] : 0x33;
            break;
        case 0x2d:
            ret = (dev->chip >= SAVAGE_4) ? dev->svga.crtc[savage_subsys_cr(dev) + 1] : 0x53;
            break;
        case 0x2e:
            ret = (dev->chip >= SAVAGE_4) ? dev->svga.crtc[savage_subsys_cr(dev) + 2] : (dev->device_id & 0xff);
            break;
        case 0x2f:
            ret = (dev->chip >= SAVAGE_4) ? dev->svga.crtc[savage_subsys_cr(dev) + 3] : (dev->device_id >> 8);
            break;

        case 0x30:
            ret = dev->pci_regs[0x30] & 0x01;
            break;
        case 0x32:
            ret = dev->pci_regs[0x32];
            break;
        case 0x33:
            ret = dev->pci_regs[0x33];
            break;

        case 0x34:
            ret = 0xdc;
            break;

        case 0x3c:
            ret = dev->pci_regs[0x3c];
            break;
        case 0x3d:
            /* Savage4: no interrupt pin unless CR36 bit 0 (strap). */
            ret = ((dev->chip >= SAVAGE_4) && !(dev->svga.crtc[0x36] & 0x01)) ? 0x00 : PCI_INTA;
            break;
        case 0x3e:
            ret = (dev->chip >= SAVAGE_4) ? 0x40 : 0x04;
            break;
        case 0x3f:
            ret = 0xff;
            break;
        case 0x40:
            ret = (dev->chip >= SAVAGE_4) ? dev->pci_regs[0x40] : 0x00;
            break;

        case 0x80:
            ret = 0x02; /* AGP capability */
            break;
        case 0x82:
            ret = (dev->chip >= SAVAGE_4) ? 0x20 : 0x10; /* AGP 2.0 / 1.0 */
            break;
        case 0x84:
            ret = (dev->chip >= SAVAGE_4) ? 0x07 : 0x03; /* 1x and 2x; the Savage4 also 4x */
            break;
        case 0x87:
            ret = 0x1f;
            break;
        case 0x88:
        case 0x89:
        case 0x8a:
        case 0x8b:
            ret = dev->pci_regs[addr];
            break;

        case 0xdc:
            ret = 0x01; /* power management capability */
            break;
        case 0xdd:
            ret = dev->is_agp ? 0x80 : 0x00;
            break;
        case 0xde:
            ret = 0x21;
            break;
        case 0xdf:
            ret = (dev->chip >= SAVAGE_4) ? 0x06 : 0x00; /* Savage4: D1 and D2 */
            break;
        case 0xe0:
        case 0xe1:
        case 0xe2:
        case 0xe3:
            ret = dev->pci_regs[addr];
            break;

        default:
            break;
    }

    return ret;
}

static void
s3_savage_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    savage_t *dev  = (savage_t *) priv;
    svga_t   *svga = &dev->svga;

    switch (addr) {
        case PCI_REG_COMMAND:
            /* On the core 3B0h-3BFh too: the core decodes them by Misc Output bit 0. */
            io_removehandler(dev->core ? 0x03b0 : 0x03c0, dev->core ? 0x0030 : 0x0020, s3_savage_in, NULL, NULL, s3_savage_out, NULL, NULL, dev);
            if (val & PCI_COMMAND_IO)
                io_sethandler(dev->core ? 0x03b0 : 0x03c0, dev->core ? 0x0030 : 0x0020, s3_savage_in, NULL, NULL, s3_savage_out, NULL, NULL, dev);
            dev->pci_regs[PCI_REG_COMMAND] = val & 0x27;
            s3_savage_updatemapping(dev);
            break;
        case 0x07:
            dev->pci_regs[0x07] &= ~(val & 0x30);
            break;
        case 0x0d:
            dev->pci_regs[0x0d] = val & 0xf8;
            break;

        case 0x12:
            if (dev->chip >= SAVAGE_4) {
                dev->bar0 = (dev->bar0 & 0xff000000) | ((val & 0xf8) << 16);
                s3_savage_updatemapping(dev);
            }
            break;
        case 0x13:
            if (dev->chip >= SAVAGE_4)
                dev->bar0 = (dev->bar0 & 0x00f80000) | (val << 24);
            else {
                dev->bar0        = (val & 0xf8) << 24;
                svga->crtc[0x59] = val & 0xf8;
            }
            s3_savage_updatemapping(dev);
            break;
        case 0x17:
            if (dev->chip >= SAVAGE_4) {
                val &= (dev->chip == SAVAGE_2000) ? 0xfc : 0xf8; /* 64 MB, 128 MB */
                dev->bar1        = (uint32_t) val << 24;
                svga->crtc[0x59] = val;
                s3_savage_updatemapping(dev);
            }
            break;
        case 0x1b: /* Savage2000: BARs 2-4, 64 MB each */
        case 0x1f:
        case 0x23:
            if (dev->chip == SAVAGE_2000) {
                dev->bar_hi[(addr - 0x1b) >> 2] = val & 0xfc;
                s3_savage_updatemapping(dev);
            }
            break;
        case 0x40:
            if (dev->chip >= SAVAGE_4)
                dev->pci_regs[0x40] = val & 0x0f;
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            dev->pci_regs[addr] = val;
            if (dev->pci_regs[0x30] & 0x01) {
                uint32_t biosaddr = (dev->pci_regs[0x32] << 16) | (dev->pci_regs[0x33] << 24);

                mem_mapping_set_addr(&dev->bios_rom.mapping, biosaddr & ~0xffff, 0x10000);
            } else
                mem_mapping_disable(&dev->bios_rom.mapping);
            break;

        case 0x3c:
            dev->pci_regs[0x3c] = val;
            break;

        /* Beige: the AGP command register takes only what the status
           register offers (AGP 2.0 6.1.10: reserved and unimplemented fields
           read 0) -- 1x and 2x; no 4G (5) nor sideband (9). */
        case 0x88:
            dev->pci_regs[0x88] = val & ((dev->chip >= SAVAGE_4) ? 0x07 : 0x03);
            break;
        case 0x89:
            dev->pci_regs[0x89] = val & 0x01;
            break;
        case 0x8b:
        case 0xe1:
        case 0xe3:
            dev->pci_regs[addr] = val;
            break;
        case 0xe0:
            dev->pci_regs[0xe0] = val & 0x03;
            break;
        case 0xe2:
            dev->pci_regs[0xe2] = val & 0xc0;
            break;

        default:
            break;
    }
}

/* ------------------------------------------------------------------------ */
/* Device                                                                   */
/* ------------------------------------------------------------------------ */

static void
s3_savage_reset_regs(savage_t *dev)
{
    svga_t *svga = &dev->svga;

    memset(dev->streams, 0, sizeof(dev->streams));
    memset(dev->ss_work, 0, sizeof(dev->ss_work));
    memset(dev->pri_fb, 0, sizeof(dev->pri_fb));
    dev->pri_dirty   = 0;
    dev->ss_dirty    = 0;
    dev->erl_pri     = 0;
    dev->erl_sec     = 0;
    dev->ps_ctrl_set = 0;
    memset(dev->tiled_surf, 0, sizeof(dev->tiled_surf));
    memset(&dev->bci, 0, sizeof(dev->bci));
    memset(&dev->gbd, 0, sizeof(dev->gbd));
    memset(&dev->pbd, 0, sizeof(dev->pbd));
    memset(&dev->sbd, 0, sizeof(dev->sbd));
    memset(dev->regs3d, 0, sizeof(dev->regs3d));
    dev->s4_pal_loaded = 0;
    dev->s4_pal_dirty  = 0;
    dev->nvtx        = 0;
    dev->s2k_more    = 0;
    dev->write_mask  = 0xffffffff;
    dev->read_mask   = 0xffffffff;
    dev->bci_ctrl    = 0;
    dev->shadow_ctrl = 0;
    dev->s2k_shadow  = 0;
    dev->s2k_dma_open = 0;
    memset(dev->s2k_regs, 0, sizeof(dev->s2k_regs));
    dev->s2k_tl_dirty = 1;
    dev->s2k_3d_dirty = 1;
    dev->event_tag   = 0;
    dev->flip_tag      = 0;
    dev->flip_tag_wait = 0;
    dev->bank        = 0;
    dev->ma_ext      = 0;
    dev->subsys_stat = 0;
    dev->subsys_cntl = 0;
    dev->cob_cntl    = 0;
    dev->bci_stall    = 0;
    dev->bci_q_count  = 0;
    dev->bci_dma_left = 0;
    dev->flip_pending = 0;
    dev->tex_tag     = 0;
    dev->vretrace_count = 0;
    if (dev->lpb) {
        savage_lpb_reset(dev);
        saa711x_reset(dev->lpb->decoder);
    }

    if (dev->chip >= SAVAGE_4) {
        /* CR36 straps: memory size 7:5, the rest 1 (INTA claimed, internal
           MCLK, I/O enabled). */
        svga->crtc[0x36] = ((svga->vram_max >= (32 << 20)) ? 0xa0 : ((svga->vram_max >= (16 << 20)) ? 0x80 : 0x40)) | 0x1f;
        if (svga->vram_max >= (64 << 20)) /* Savage2000 */
            svga->crtc[0x36] = 0xc0 | 0x1f;
        /* CR37: add-in card (AI 0), AGP bus, internal clocks. */
        svga->crtc[0x37] = 0x9f | (dev->is_agp ? 0x40 : 0x00);
        /* CRB0: address map 0, Savage4 Pro, parallel ROM, no panel or TV. */
        svga->crtc[0xb0] = 0xff;
        /* The subsystem IDs the hardware fetches from ROM C0040-C0043 at the
           first configuration read (CR37 SIDS). */
        svga->crtc[savage_subsys_cr(dev) + 0] = dev->bios_rom.rom[0x40];
        svga->crtc[savage_subsys_cr(dev) + 1] = dev->bios_rom.rom[0x41];
        svga->crtc[savage_subsys_cr(dev) + 2] = dev->bios_rom.rom[0x42];
        svga->crtc[savage_subsys_cr(dev) + 3] = dev->bios_rom.rom[0x43];
        svga->crtc[0x59] = dev->bar1 >> 24;
        dev->pci_regs[0x40] = 0x03;
        if (dev->chip == SAVAGE_4)
            dev->regs3d[S4_DRAW_CTRL1] = 0x05000000; /* dither on, no culling */
    } else {
        /* CR36: 8 MB, bits 7:6 are set by the BIOS memory test. */
        svga->crtc[0x36] = 0x00;
        /* CR37 bit 6: AGP bus. */
        svga->crtc[0x37] = 0x01 | (dev->is_agp ? 0x40 : 0x00) | 0x80;
        svga->crtc[0x59] = dev->bar0 >> 24;
    }
    svga->crtc[0x53] = 0x00;

    dev->pci_regs[PCI_REG_COMMAND] = 0x07;
    dev->pci_regs[0x07]            = 0x02;
    dev->pci_regs[0x32]            = 0x0c;
    dev->pci_regs[0x3d]            = 0x01;
}

static savage_t *savage_debug_dev;

/* "dev" in the debug command file: the BCI parser's state and its last dwords. */
static void
s3_savage_debug_hook(const char *args)
{
    savage_t *dev = savage_debug_dev;

    if (!dev)
        return;
    savage_gpu_sync(dev);

    /* "dev texdump <TexAddr> <TexDescr> <file.bmp>": decode a texture as the
       3D engine reads it (the palette from the current TexPalAddr). */
    if (!strncmp(args, "texdump", 7)) {
        uint32_t taddr = 0, descr = 0;
        char     path[512] = "";

        if (sscanf(args + 7, "%x %x %511s", &taddr, &descr, path) == 3) {
            /* Savage4: texture 0's address and description registers. */
            int          ra         = (dev->chip == SAVAGE_4) ? S4_TEX_ADDR0 : R3D_TEX_ADDR;
            int          rd         = (dev->chip == SAVAGE_4) ? S4_TEX_DESCR : R3D_TEX_DESCR;
            uint32_t     save_addr  = dev->regs3d[ra];
            uint32_t     save_descr = dev->regs3d[rd];
            savage_tex_t t;
            int          w, h;
            FILE        *f = plat_fopen(path, "wb");

            dev->regs3d[ra] = taddr;
            dev->regs3d[rd] = descr;
            if (dev->chip == SAVAGE_4)
                savage4_tex_setup(dev, 0, &t);
            else
                savage3d_tex_setup(dev, &t);
            w = 1 << t.wlog;
            h = 1 << t.hlog;
            if (f) {
                uint8_t hdr[54] = { 'B', 'M' };
                uint32_t size   = 54 + w * h * 4;

                memcpy(&hdr[2], &size, 4);
                hdr[10] = 54;
                hdr[14] = 40;
                memcpy(&hdr[18], &w, 4);
                memcpy(&hdr[22], &h, 4);
                hdr[26] = 1;
                hdr[28] = 32;
                fwrite(hdr, 1, 54, f);
                for (int y = h - 1; y >= 0; y--)
                    for (int x = 0; x < w; x++) {
                        uint32_t raw, c = savage_3d_texel(dev, &t, 0, x, y, &raw);

                        fwrite(&c, 1, 4, f);
                    }
                fclose(f);
            }
            dev->regs3d[ra] = save_addr;
            dev->regs3d[rd] = save_descr;
            pclog("Savage: texture %08x/%08x (%dx%d) to %s\n", taddr, descr, w, h, path);
        }
        return;
    }

    /* "dev iolog N": log the next N accesses to the VGA ports. */
    if (!strncmp(args, "iolog", 5)) {
        savage_io_log = atoi(args + 5);
        pclog("Savage: logging %d port accesses\n", savage_io_log);
        return;
    }

    /* "dev aplog N": log the next N writes through the tiled apertures. */
    if (!strncmp(args, "aplog", 5)) {
        savage_ap_log = atoi(args + 5);
        pclog("Savage: logging %d aperture writes\n", savage_ap_log);
        return;
    }

    /* "dev bcilog 1|0": log every BCI dword and MMIO register write. */
    if (!strncmp(args, "bcilog", 6)) {
        savage_bci_log = atoi(args + 6) != 0;
        pclog("Savage: BCI log %s\n", savage_bci_log ? "on" : "off");
        return;
    }

    pclog("Savage BCI: state %d cmd %08x slot %d/%d glyph %dx%d %u/%u host line %d/%d dword %d/%d\n",
          dev->bci.state, dev->bci.cmd, dev->bci.slot, dev->bci.nslots, dev->bci.glyph_w, dev->bci.glyph_h,
          dev->bci.glyph_pos, dev->bci.glyph_dwords, dev->bci.line, dev->bci.h, dev->bci.dword,
          dev->bci.dwords_per_line);
    pclog("Savage GBD %08x %08x PBD %08x %08x SBD %08x %08x\n", dev->gbd.offset, dev->gbd.hi,
          dev->pbd.offset, dev->pbd.hi, dev->sbd.offset, dev->sbd.hi);
    pclog("Savage 3D: %d triangles, TexAddr %08x TexDescr %08x TexCtrl %08x DrawCtrl %08x ZBufCtrl %08x ZBufOffset %08x DstCtrl %08x FogCtrl %08x\n",
          dev->prim_count, dev->regs3d[0x1a], dev->regs3d[0x1b], dev->regs3d[0x1c], dev->regs3d[0x31],
          dev->regs3d[0x32], dev->regs3d[0x33], dev->regs3d[0x34], dev->regs3d[0x30]);
    if (dev->chip == SAVAGE_4)
        pclog("Savage4 3D: DrawLocal %08x TexDescr %08x TexCtrl %08x/%08x TexAddr %08x/%08x TexBlend %08x/%08x ZBufCtrl %08x ZBufOffset %08x DestCtrl %08x DrawCtrl %08x/%08x Stencil %08x VB %08x\n",
              dev->regs3d[S4_DRAW_LOCAL], dev->regs3d[S4_TEX_DESCR], dev->regs3d[S4_TEX_CTRL0], dev->regs3d[S4_TEX_CTRL0 + 1],
              dev->regs3d[S4_TEX_ADDR0], dev->regs3d[S4_TEX_ADDR0 + 1], dev->regs3d[S4_TEX_BLEND0], dev->regs3d[S4_TEX_BLEND0 + 1],
              dev->regs3d[S4_ZBUF_CTRL], dev->regs3d[S4_ZBUF_OFFSET], dev->regs3d[S4_DST_CTRL], dev->regs3d[S4_DRAW_CTRL0],
              dev->regs3d[S4_DRAW_CTRL1], dev->regs3d[S4_STENCIL], dev->regs3d[0x3e]);
    pclog("Savage overlay: %dx%d at %d,%d from %dx%d fmt %d base %06x stride %d hstep %05x vstep %05x filter %d/%d blend %08x key %08x-%08x adj %08x; IRQ stat %02x enable %02x CR32 %02x line %d\n",
          dev->ov.w, dev->ov.h, dev->ov.x, dev->ov.y, dev->ov.src_w, dev->ov.lines, dev->ov.fmt, dev->ov.base,
          dev->ov.stride, dev->ov.hstep, dev->ov.vstep, dev->ov.hfilter, dev->ov.vfilter, SREG(dev, SS_BLEND),
          SREG(dev, SS_CKEY_LOW), SREG(dev, SS_CKEY_HI), SREG(dev, SS_COLOR_ADJ), dev->subsys_stat, dev->subsys_cntl,
          dev->svga.crtc[0x32], dev->pci_regs[0x3c]);
    if (dev->chip == SAVAGE_2000)
        pclog("Savage2000: BCI ctrl %08x shadow %08x tags %08x; primary %08x stride %08x CR67 %02x; tiled surfaces %08x %08x %08x %08x %08x %08x; overlay control %08x stride %08x tiled %d\n",
              dev->bci_ctrl, dev->s2k_shadow, dev->event_tag, SREG(dev, 0x81c0), SREG(dev, 0x81c8), dev->svga.crtc[0x67],
              dev->tiled_surf[0], dev->tiled_surf[1], dev->tiled_surf[2], dev->tiled_surf[3], dev->tiled_surf[4],
              dev->tiled_surf[5], SREG(dev, S2K_SS_CONTROL), SREG(dev, S2K_SS_STRIDE), dev->ov.tiled);
    if (dev->chip == SAVAGE_3D) {
        pclog("Savage3D status: tag %04x tex tag %04x retraces %u COB %08x BCI ctrl %08x; MIT %08x %08x %08x; MC MB %08x data %08x blocks %08x; VSE ctrl %08x\n",
              dev->event_tag & 0xffff, dev->tex_tag, dev->vretrace_count, dev->cob, dev->bci_ctrl,
              dev->regs3d[0x58], dev->regs3d[0x59], dev->regs3d[0x5e], dev->regs3d[0x4e], dev->regs3d[0x4f],
              dev->regs3d[0x50], dev->regs3d[0x6f]);
        if (dev->lpb)
            pclog("Savage3D LPB: mode %08x intr %08x fb %06x/%06x/%06x sel %d window %08x offsets %08x stride %03x masks %08x/%08x capture %06x-%06x-%06x at %06x source %s\n",
                  dev->lpb->regs[LPB_MODE], dev->lpb->regs[LPB_INTR], dev->lpb->regs[LPB_FB0], dev->lpb->regs[LPB_FB1],
                  dev->lpb->regs[LPB_FB2], dev->lpb->sel, dev->lpb->regs[LPB_WINDOW], dev->lpb->regs[LPB_OFFSETS],
                  dev->lpb->regs[LPB_STRIDE], dev->lpb->regs[LPB_HMASK], dev->lpb->regs[LPB_VMASK],
                  dev->lpb->regs[LPB_CAP_START], dev->lpb->regs[LPB_CAP_MID], dev->lpb->regs[LPB_CAP_END],
                  dev->lpb->cap_ptr, dev->lpb->vin ? "on" : "none");
    }
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t n = dev->bci_hist_pos - 256 + i;

        if ((int32_t) n < 0)
            continue;
        pclog("Savage BCI -%3u: %08x (state %d)\n", 256 - i, dev->bci_hist[n & 255], dev->bci_hist_state[n & 255]);
    }
}

static void *
s3_savage_init(const device_t *info)
{
    savage_t *dev = (savage_t *) calloc(1, sizeof(savage_t));

    const char *rom;
    uint32_t    vram;

    dev->is_agp = !!(info->flags & DEVICE_AGP);
    dev->chip   = (int) info->local; /* SAVAGE_* */

    /* Beige: the one Savage4 card is any of its boards, by its BIOS choice; so is the Savage2000 */
    if (dev->chip >= SAVAGE_4) {
        rom        = device_get_bios_file(info, device_get_config_bios("bios"), 0);
        dev->board = (int) device_get_bios_local(info, device_get_config_bios("bios"));
    } else
        rom = ROM_STB_NITRO_3200;

    if (dev->chip == SAVAGE_2000) {
        dev->device_id    = 0x9102; /* 86C410 */
        vram              = device_get_config_int("memory") << 20;
        dev->mmio_size    = S4_BAR0_SIZE;
        dev->status0_idle = 0; /* a busy flag and a fill count, both 0 when idle */
    } else if (dev->chip == SAVAGE_4) {
        dev->device_id    = 0x8a22; /* 86C394-397 */
        vram              = device_get_config_int("memory") << 20;
        dev->mmio_size    = S4_BAR0_SIZE;
        dev->status0_idle = S4_STATUS0_IDLE;
    } else {
        dev->device_id    = 0x8a21; /* 86C390 (the BIOS looks itself up by this ID) */
        vram              = SAVAGE_VRAM_SIZE;
        dev->mmio_size    = BAR0_MMIO_SIZE;
        dev->status0_idle = STATUS0_IDLE;
    }

    rom_init(&dev->bios_rom, rom, 0xc0000, 0x10000, 0xffff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);

    /* Beige: a chip flashed before (savage4_flash_*) is the machine's own
       copy, in its nvr folder; the ROM set's image is only ever read. */
    dev->flash_page = -1;
    if ((dev->chip >= SAVAGE_4) && dev->bios_rom.rom) {
        FILE *fp;
        char  flash_old[96];

        mem_mapping_set_handler(&dev->bios_rom.mapping, savage4_rom_read, savage4_rom_readw, savage4_rom_readl, NULL, NULL, NULL);
        mem_mapping_set_p(&dev->bios_rom.mapping, dev);

        /* nvr\savage4_agp_<bios>_flash.bin; before the boards were one card a
           Manli kept nvr\<card>_flash.bin -- the card's name being its BIOS's
           now -- and the Creative card nvr\savage4_creative_agp_<bios>_flash.bin,
           read when there is no copy under the new name */
        snprintf(dev->flash_nvr, sizeof(dev->flash_nvr), "%s_%s_flash.bin", info->internal_name, device_get_config_bios("bios"));
        if (dev->board == SAVAGE4_CREATIVE)
            snprintf(flash_old, sizeof(flash_old), "savage4_creative_agp_%s_flash.bin", device_get_config_bios("bios"));
        else
            snprintf(flash_old, sizeof(flash_old), "%s_flash.bin", device_get_config_bios("bios"));
        /* A Creative card leaves the factory with a "reserved data area" in the
           flash past its 32 KB BIOS: "savage_4" with each byte plus 1, then the
           subsystem IDs (ROM 40h). Creative's flasher looks for it anywhere in
           the 64 KB and refuses the card without it (ERROR#2); it makes one at
           A800h or after, in a free 16-byte slot, so that is where it goes. */
        if (dev->board == SAVAGE4_CREATIVE) {
            static const uint8_t sig[8] = { 't', 'b', 'w', 'b', 'h', 'f', '`', '5' };

            memcpy(dev->bios_rom.rom + 0xa800, sig, 8);
            memcpy(dev->bios_rom.rom + 0xa808, dev->bios_rom.rom + 0x40, 4);
        }
        fp = nvr_fopen(dev->flash_nvr, "rb");
        if (!fp && (dev->chip == SAVAGE_4) && (fp = nvr_fopen(flash_old, "rb")))
            pclog("Savage4: the flashed copy kept as nvr\\%s before the Savage4 cards became one\n", flash_old);
        if (fp) {
            uint8_t *buf = malloc(0x10000);

            if (fread(buf, 1, 0x10000, fp) == 0x10000) {
                memcpy(dev->bios_rom.rom, buf, 0x10000);
                pclog("Savage: video BIOS from the flashed copy, nvr\\%s\n", dev->flash_nvr);
            }
            free(buf);
            fclose(fp);
        }
    }

    dev->core = !vgacore_legacy_forced();
    svga_init(info, &dev->svga, dev, vram,
              dev->core ? NULL : s3_savage_recalctimings,
              s3_savage_in, s3_savage_out,
              dev->core ? NULL : s3_savage_hwcursor_draw,
              NULL);
    dev->svga.hwcursor.cur_ysize = 64;
    dev->svga.decode_mask        = ((dev->chip == SAVAGE_2000) ? S2K_LFB_SIZE : ((dev->chip == SAVAGE_4) ? S4_LFB_SIZE : BAR0_MMIO)) - 1;
    dev->svga.force_old_addr     = 1;
    dev->svga.vblank_start       = s3_savage_vblank_start;

    /* the VGA window may read what queued triangles draw */
    dev->svga.read   = s3_savage_vga_read;
    dev->svga.readw  = s3_savage_vga_readw;
    dev->svga.readl  = s3_savage_vga_readl;
    dev->svga.write  = s3_savage_vga_write;
    dev->svga.writew = s3_savage_vga_writew;
    dev->svga.writel = s3_savage_vga_writel;
    mem_mapping_set_handler(&dev->svga.mapping, dev->svga.read, dev->svga.readw, dev->svga.readl, dev->svga.write,
                            dev->svga.writew, dev->svga.writel);
    if (dev->core)
        savage_core_init(dev);

    /* "gpu_raster": 0 the 3D engine on the emulation thread, 1 on the host GPU
       (Vulkan), 2 on render threads (the Savage3D has none and draws in order) */
    if ((device_get_config_int("gpu_raster") == 2) && (dev->chip >= SAVAGE_4))
        dev->rt = savage4_rt_open(dev, savage4_rt_threads(dev));
    if (device_get_config_int("gpu_raster") == 1) {
        const char *v = getenv("SAVAGE_3D_VERIFY");

        dev->gpu = savage_gpu_open(vram, (dev->chip == SAVAGE_2000) ? SAVAGE_GPU_2000 : SAVAGE_GPU_OLD, dev->svga.vram);
        if (dev->gpu) {
            dev->gpu_verify = v && (*v == '1');
            if (dev->gpu_verify)
                pclog("Savage GPU: SAVAGE_3D_VERIFY: every batch drawn by the CPU too and compared\n");
        } else if (dev->chip == SAVAGE_2000) {
            pclog("Savage GPU: no Vulkan, 3D on render threads\n");
            dev->rt = savage4_rt_open(dev, savage4_rt_threads(dev));
        } else
            pclog("Savage GPU: no Vulkan, 3D stays on the CPU\n");
    }

    video_inform_card(&dev->svga.timing, dev->is_agp ? &timing_savage_agp : &timing_savage_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    mem_mapping_add(&dev->linear_mapping, 0, 0,
                    s3_savage_linear_read, s3_savage_linear_readw, s3_savage_linear_readl,
                    s3_savage_linear_write, s3_savage_linear_writew, s3_savage_linear_writel,
                    NULL, MEM_MAPPING_EXTERNAL, &dev->svga);
    mem_mapping_add(&dev->mmio_mapping, 0, 0,
                    s3_savage_mmio_read, s3_savage_mmio_readw, s3_savage_mmio_readl,
                    s3_savage_mmio_write, s3_savage_mmio_writew, s3_savage_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->aperture_mapping, 0, 0,
                    s3_savage_aperture_read, s3_savage_aperture_readw, s3_savage_aperture_readl,
                    s3_savage_aperture_write, s3_savage_aperture_writew, s3_savage_aperture_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    for (int i = 0; i < 2; i++) {
        mem_mapping_add(&dev->s2k_aperture_mapping[i], 0, 0,
                        s3_savage_aperture_read, s3_savage_aperture_readw, s3_savage_aperture_readl,
                        s3_savage_aperture_write, s3_savage_aperture_writew, s3_savage_aperture_writel,
                        NULL, MEM_MAPPING_EXTERNAL, dev);
        mem_mapping_disable(&dev->s2k_aperture_mapping[i]);
    }
    mem_mapping_add(&dev->old_mmio_mapping, 0, 0,
                    s3_savage_old_mmio_read, s3_savage_old_mmio_readw, s3_savage_old_mmio_readl,
                    s3_savage_old_mmio_write, s3_savage_old_mmio_writew, s3_savage_old_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->bci_mapping, 0, 0,
                    s3_savage_bci_window_read, s3_savage_bci_window_readw, s3_savage_bci_window_readl,
                    s3_savage_bci_window_write, s3_savage_bci_window_writew, s3_savage_bci_window_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->linear_mapping);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_disable(&dev->aperture_mapping);
    mem_mapping_disable(&dev->old_mmio_mapping);
    mem_mapping_disable(&dev->bci_mapping);

    io_sethandler(dev->core ? 0x03b0 : 0x03c0, dev->core ? 0x0030 : 0x0020, s3_savage_in, NULL, NULL, s3_savage_out, NULL, NULL, dev);

    /* The LPB: Savage3D and Savage4 (without the video conferencing capture
       and MMFF1C) */
    dev->lpb = (savage_lpb_t *) calloc(1, sizeof(savage_lpb_t));
    dev->lpb->vin = vinput_init();
    if (dev->lpb->vin) {
        timer_add(&dev->lpb->timer, savage_lpb_timer, dev, 0);
        timer_on_auto(&dev->lpb->timer, vinput_field_period(dev->lpb->vin));
    }

    s3_savage_reset_regs(dev);

    pci_add_card(dev->is_agp ? PCI_ADD_AGP : PCI_ADD_NORMAL, s3_savage_pci_read, s3_savage_pci_write, dev, &dev->pci_slot);

    dev->i2c = i2c_gpio_init("ddc_s3_savage");
    dev->ddc = ddc_init(i2c_gpio_get_bus(dev->i2c));
    dev->i2c1 = i2c_gpio_init("i2c_s3_savage_port1");
    dev->lpb->decoder = saa711x_init_config(i2c_gpio_get_bus(dev->i2c1));
    saa711x_set_source(dev->lpb->decoder, dev->lpb->vin);

    savage_debug_dev = dev;
    debug_cmd_set_device_hook(s3_savage_debug_hook);

    return dev;
}

static void
s3_savage_close(void *priv)
{
    savage_t *dev = (savage_t *) priv;

    if (savage_debug_dev == dev) {
        debug_cmd_set_device_hook(NULL);
        savage_debug_dev = NULL;
    }

    if (dev->flash_loading)
        savage4_flash_commit(dev);
    savage4_flash_save(dev);

    savage4_rt_close(dev);
    if (dev->gpu) {
        savage_gpu_sync(dev);
        if (dev->gpu_verify)
            pclog("Savage GPU: SAVAGE_3D_VERIFY: %llu batches compared, %llu differed (%llu bytes)\n",
                  (unsigned long long) dev->gpu_vbatches, (unsigned long long) dev->gpu_vbad, (unsigned long long) dev->gpu_vbytes);
        savage_gpu_close(dev->gpu);
        dev->gpu = NULL;
    }
    free(dev->gpu_regs);
    free(dev->gpu_rtris);
    free(dev->s2k_rstates);
    free(dev->gpu_vbuf);
    if (dev->s2k_pool_own)
        free(dev->s2k_pool);

    if (dev->core)
        vgacore_close(&dev->svga);
    svga_close(&dev->svga);

    if (dev->lpb)
        saa711x_close(dev->lpb->decoder);
    i2c_gpio_close(dev->i2c1);
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);

    free(dev->bci_queue);
    if (dev->lpb) {
        if (dev->lpb->vin) {
            timer_disable(&dev->lpb->timer);
            vinput_close(dev->lpb->vin);
        }
        free(dev->lpb);
    }

    free(dev);
}

static void
s3_savage_reset(void *priv)
{
    savage_t *dev = (savage_t *) priv;

    savage_gpu_sync(dev);
    s3_savage_reset_regs(dev);
    s3_savage_updatemapping(dev);
}

static int
s3_savage_available(void)
{
    return rom_present(ROM_STB_NITRO_3200);
}

static void
s3_savage_speed_changed(void *priv)
{
    savage_t *dev = (savage_t *) priv;

    svga_recalctimings(&dev->svga);
}

static void
s3_savage_force_redraw(void *priv)
{
    savage_t *dev = (savage_t *) priv;

    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
}

/* "gpu_raster": on the Savage3D the GPU lane on or off; on the Savage4s
   (below) where the 3D engine draws -- the key and its 1 (the host GPU) kept
   from the binary option, so older configs mean what they did. */
static const device_config_t s3_savage3d_config[] = {
    // clang-format off
    VINPUT_CONFIG, /* the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    {
        .name           = "gpu_raster",
        .description    = "Draw 3D on the host GPU (Vulkan)",
        .type           = CONFIG_BINARY,
        .default_int    = 0
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t s3_savage3d_stb_nitro3200_agp_device = {
    .name          = "S3 Savage3D (STB Nitro 3200) AGP",
    .internal_name = "stb_nitro3200_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = s3_savage_init,
    .close         = s3_savage_close,
    .reset         = s3_savage_reset,
    .available     = s3_savage_available,
    .speed_changed = s3_savage_speed_changed,
    .force_redraw  = s3_savage_force_redraw,
    .config        = s3_savage3d_config
};

const device_t s3_savage3d_stb_nitro3200_pci_device = {
    .name          = "S3 Savage3D (STB Nitro 3200) PCI",
    .internal_name = "stb_nitro3200_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = s3_savage_init,
    .close         = s3_savage_close,
    .reset         = s3_savage_reset,
    .available     = s3_savage_available,
    .speed_changed = s3_savage_speed_changed,
    .force_redraw  = s3_savage_force_redraw,
    .config        = s3_savage3d_config
};

/* Beige: one Savage4 card, the board chosen by its BIOS. The Manli boards'
   BIOS names are their old cards' internal names, so a config that named one
   of those cards migrates to this one with that board (vid_table.c's
   video_cards_migrate); the Creative card's own BIOS choice moves with it
   (config.c). */
static const device_config_t s3_savage4_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Board / BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "savage4_manli_agp",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Manli Savage4 (V2.1D11)",
                .internal_name = "savage4_manli_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = SAVAGE4_MANLI,
                .size          = 65536,
                .files         = { ROM_MANLI_SAVAGE4, "" }
            },
            {
                .name          = "Manli DH-Savage4 (V2.1D32)",
                .internal_name = "savage4_manli_dh_agp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = SAVAGE4_MANLI_DH,
                .size          = 65536,
                .files         = { ROM_MANLI_DH_SAVAGE4, "" }
            },
            {
                .name          = "Creative 3D Blaster Savage4 (1.02.4, 1999-06-09)",
                .internal_name = "creative_savage4_1024",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = SAVAGE4_CREATIVE,
                .size          = 32768,
                .files         = { ROM_CREATIVE_SAVAGE4_1024, "" }
            },
            {
                .name          = "Creative 3D Blaster Savage4 (1.01.3, 1999-04-26)",
                .internal_name = "creative_savage4_1013",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = SAVAGE4_CREATIVE,
                .size          = 32768,
                .files         = { ROM_CREATIVE_SAVAGE4_1013, "" }
            },
            {
                .name          = "Creative 3D Blaster Savage4 (1.01.3, AGP sideband off, 1999-04-26)",
                .internal_name = "creative_savage4_1013_nosb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = SAVAGE4_CREATIVE,
                .size          = 32768,
                .files         = { ROM_CREATIVE_SAVAGE4_1013_NOSB, "" }
            },
            {
                .name          = "Diamond Stealth III S540 (256E4809, 2000-05-16)",
                .internal_name = "stealthiii_s540",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = SAVAGE4_STEALTHIII_S540,
                .size          = 45056,
                .files         = { ROM_STEALTHIII_S540, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_int    = 16,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "8 MB",  .value = 8  },
            { .description = "16 MB", .value = 16 },
            { .description = "32 MB", .value = 32 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gpu_raster",
        .description    = "3D rendering",
        .type           = CONFIG_SELECTION,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "One host core",       .value = 0 },
            { .description = "Multiple host cores", .value = 2 },
            { .description = "Host GPU (Vulkan)",   .value = 1 },
            { .description = ""                              }
        }
    },
    VINPUT_CONFIG, /* Beige: the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t s3_savage4_agp_device = {
    .name          = "S3 Savage4 AGP",
    .internal_name = "savage4_agp",
    .flags         = DEVICE_AGP,
    .local         = 1,
    .init          = s3_savage_init,
    .close         = s3_savage_close,
    .reset         = s3_savage_reset,
    .available     = NULL,
    .speed_changed = s3_savage_speed_changed,
    .force_redraw  = s3_savage_force_redraw,
    .config        = s3_savage4_config
};

/* The Savage2000: one card, the board chosen by its BIOS. */
static const device_config_t s3_savage2000_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Board / BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "viperii_31c09_5954",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Viper II Z200 (3.1C.09, board 5954, 2000-02-25)",
                .internal_name = "viperii_31c09_5954",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 45056,
                .files         = { ROM_VIPERII_31C09_5954, "" }
            },
            {
                .name          = "Diamond Viper II Z200 (3.1C.09, board 5934, 2000-02-25)",
                .internal_name = "viperii_31c09_5934",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 45056,
                .files         = { ROM_VIPERII_31C09_5934, "" }
            },
            {
                .name          = "Diamond Viper II Z200 (3.1C.09, board 5932, 2000-02-25)",
                .internal_name = "viperii_31c09_5932",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 45056,
                .files         = { ROM_VIPERII_31C09_5932, "" }
            },
            {
                .name          = "Diamond Viper II Z200 (1.06C, board 5954, 1999-11-19)",
                .internal_name = "viperii_106c_5954",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 45056,
                .files         = { ROM_VIPERII_106C_5954, "" }
            },
            {
                .name          = "Diamond Viper II Z200 (1.01C, board 5932, 1999-10-06)",
                .internal_name = "viperii_101c_5932",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 45056,
                .files         = { ROM_VIPERII_101C_5932, "" }
            },
            {
                .name          = "S3 86C410X (3.1C.04, 2000-01-07)",
                .internal_name = "savage2000_31c04",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 65536,
                .files         = { ROM_SAVAGE2000_31C04, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_int    = 32,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "16 MB", .value = 16 },
            { .description = "32 MB", .value = 32 },
            { .description = "64 MB", .value = 64 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gpu_raster",
        .description    = "3D rendering",
        .type           = CONFIG_SELECTION,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "One host core",       .value = 0 },
            { .description = "Multiple host cores", .value = 2 },
            { .description = "Host GPU (Vulkan)",   .value = 1 },
            { .description = ""                              }
        }
    },
    VINPUT_CONFIG, /* the LPB's video input */
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t s3_savage2000_agp_device = {
    .name          = "S3 Savage2000 AGP",
    .internal_name = "savage2000_agp",
    .flags         = DEVICE_AGP,
    .local         = 2,
    .init          = s3_savage_init,
    .close         = s3_savage_close,
    .reset         = s3_savage_reset,
    .available     = NULL,
    .speed_changed = s3_savage_speed_changed,
    .force_redraw  = s3_savage_force_redraw,
    .config        = s3_savage2000_config
};
