/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Number Nine Imagine 128 Series 3 (Revolution 3D, "Ticket to Ride",
 *          T2R, 105D:493D) and Series 4 (Revolution IV, "SilverHammer", T2R4,
 *          105D:5348).
 *
 *          The register usage, the RAMDAC programming and the memory size
 *          straps are as XFree86/X.Org's i128 driver has them.
 *
 *          The chip: PCI configuration registers whose base address writes are
 *          shadowed into the chip's own decode registers; an I/O block of
 *          configuration registers (RBASE_x, ID, CONFIG1/2, SGRAM, soft switch,
 *          DDC, VGA control, a shadow of memory window 1, BIOS scratch, the
 *          RAMDAC's 16 register selects); four memory mapped blocks (global:
 *          RAMDAC and CRT timing; memory windows; drawing engine; global
 *          interrupts); two linear memory windows onto the frame buffer; the XY
 *          window through which host data passes the drawing engine; the
 *          internal VGA core (here Beige's generic one) with its own memory and
 *          video multiplexers.
 *
 *          The RAMDAC is an IBM RGB52x (T2R: an RGB526 on the board; T2R4: the
 *          internal "SilverHammer" DAC, which X.Org programs as an RGB52x with a
 *          37.5 MHz reference) driven through Beige's RGB528 model.
 *
 *          Also: the display list processor (with its wait for vertical
 *          blank), the 3D setup engine (TRIAN_3D, LINE_3D, textures, fog,
 *          blending, Z), the T2R4's host DMA, the 2D cache and the YUV
 *          conversion of the memory windows.
 *
 *          Not emulated yet: the T2R's PCI DMA, the PCI bus master status
 *          write, interlace, stereo, zoom, the virtual buffer (one frame
 *          buffer serves both).
 *
 * Authors: Claude (Anthropic) for the Beige project.
 *
 *          Copyright 2026 The Beige authors.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/dma.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/plat_unused.h>
#include <beige/debug_cmd.h>
#include "cpu.h"

#define N9_T2R  0
#define N9_T2R4 1
#define N9_I128 2 /* Beige: Imagine 128 Series 1 (105D:2309): CL-GD5424 VGA, TVP3025 */
#define N9_I128_2 3 /* Beige: Imagine 128 Series 2 (105D:2339): internal VGA, IBM RGB526/528 */

#define BIOS_T2R_SGRAM  "roms/video/numbernine/Number Nine Revolution 3D 4MB SGRAM (T2R) 3.03.04.vbi"
#define BIOS_T2R_WRAM   "roms/video/numbernine/Number Nine Revolution 3D WRAM PCI (T2R) 3.03.03.bin"
#define BIOS_T2R4_30600 "roms/video/numbernine/Number Nine Revolution IV (T2R4) 3.06.00.vbi"
#define BIOS_T2R4_30604 "roms/video/numbernine/Number Nine Revolution IV (T2R4) 3.06.04 30604.rom"
#define BIOS_I128_10204 "roms/video/numbernine/Number Nine Imagine 128 1.02.04.vbi"
#define BIOS_I128_2_30201 "roms/video/numbernine/Number Nine Imagine 128 Series 2 3.02.01.BIN"
#define BIOS_I128_2_30103 "roms/video/numbernine/Number Nine Imagine 128 Series 2 (CL-GD5424) 3.01.03.BIN"

/* Beige: device local flag, the Series 2 board with a CL-GD5424 for its VGA ("I2 EXTVGA"). */
#define N9_EXTVGA 0x100

/* BIOS choice flags (device_get_bios_local). */
#define N9_BIOS_WRAM 0x100

/* VGA_CTRL bits. */
#define VC_MEM_MUX 0x01
#define VC_VGA_EN  0x02
#define VC_VID_MUX 0x04
#define VC_MEM_EN  0x08
#define VC_VDE     0x80

/* CONFIG1 decoder enables. */
#define C1_EG  (1 << 8)
#define C1_EW  (1 << 9)
#define C1_ED  (1 << 10)
#define C1_EC  (1 << 11)
#define C1_EI  (1 << 12)
#define C1_EE  (1 << 13)
#define C1_EW0 (1 << 16)
#define C1_EW1 (1 << 17)
#define C1_EXA (1 << 20)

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

/* Global block (RBASE_G). */
#define G_INT_VCNT 0x20
#define G_INT_HCNT 0x24
#define G_DB_ADR   0x28
#define G_DB_PTCH  0x2c
#define G_CRT_HAC  0x30
#define G_CRT_HBL  0x34
#define G_CRT_HFP  0x38
#define G_CRT_HS   0x3c
#define G_CRT_VAC  0x40
#define G_CRT_VBL  0x44
#define G_CRT_VFP  0x48
#define G_CRT_VS   0x4c
#define G_CRT_LCNT 0x50
#define G_CRT_ZOOM 0x54
#define G_CRT_1CON 0x58
#define G_CRT_2CON 0x5c
#define G_DB_ADR2  0x60

enum {
    OP_NOOP    = 0x00,
    OP_BITBLT  = 0x01,
    OP_LINE    = 0x02,
    OP_ELINE   = 0x03,
    OP_PLINE   = 0x05,
    OP_RXFER   = 0x06,
    OP_WXFER   = 0x07,
    OP_LINE3D  = 0x08,
    OP_TRIAN3D = 0x09,
    OP_TEXINV  = 0x0a,
    OP_LOADPAL = 0x0b
};

struct n9_t;

typedef struct n9_mw_t {
    struct n9_t  *n9;
    int           idx;
    mem_mapping_t mapping;
} n9_mw_t;

typedef struct n9_blk_t {
    struct n9_t  *n9;
    int           blk; /* 0 global, 1 windows, 2 drawing engine, 3 "C", 4 interrupts */
    int           enabled;
    uint32_t      base;
    uint32_t      size;
    mem_mapping_t mapping;
} n9_blk_t;

typedef struct n9_t {
    svga_t svga;

    int type;
    int agp;
    int wram;

    rom_t bios_rom;

    uint8_t pci_regs[256];
    uint8_t slot;
    uint8_t irq_state;
    int     irq_line_state;

    uint32_t bar[6];
    uint32_t bar_mask[6];
    uint32_t rom_base;
    uint32_t rom_size;
    int      bar_io;  /* index of the I/O BAR */
    int      bar_reg; /* index of the register BAR */
    uint32_t io_base;
    int      io_mapped;
    int      vga_io_mapped;

    uint32_t vram_size;
    uint32_t vram_mask;

    /* I/O configuration registers. */
    uint32_t rbase_g;
    uint32_t rbase_w;
    uint32_t rbase_d;
    uint32_t rbase_c;
    uint32_t rbase_i;
    uint32_t rbase_e;
    uint32_t id;
    uint32_t config1;
    uint32_t config2;
    uint32_t sgram;
    uint32_t soft_sw;
    uint32_t ddc;
    uint32_t vga_ctrl;
    uint32_t bios_scratch[4];
    uint32_t io_misc[0x40]; /* everything else, by dword */

    uint32_t gregs[0x100 / 4];
    uint32_t wregs[0x100 / 4];
    uint32_t dregs[0x200 / 4];
    uint32_t gintp;
    uint32_t gintm;
    uint32_t dma_regs[8];
    uint32_t bm_last; /* Series 4 bus master status, last seen (edges) */

    /* Display output stage extras: the renderer they wrap, the horizontal
       zoom (CRT_ZOOM HSFT) and line sequential stereo (CRT_1CON SM). */
    void (*render_base)(struct svga_t *svga);
    int      hzoom;
    int      stereo;

    uint32_t db_adr_pending; /* written, not yet taken at vblank */

    n9_blk_t blk[5];
    n9_mw_t  mw[2];
    mem_mapping_t xy_mapping;
    uint32_t      xy_base;
    uint32_t      xy_size;

    /* Host transfer through the XY window. */
    struct {
        int      active;
        int      read;
        int      x;
        int      y;
        int      w;
        int      h;
        int      cx;
        int      cy;
        int      offset;
        int      first;
        int      stipple;
        int      pad8;
        uint32_t org;
        uint32_t pitch;
    } xfer;

    uint32_t dl_ptr; /* display list processor's next instruction */
    uint8_t  cache2d[0x1000]; /* the drawing engine's 2D cache (BUF_CTRL SEN 3) */
    /* Lists waiting behind an instruction that waits for vertical blank:
       start/end pairs, run in order at the next vblank. */
    struct {
        uint32_t start;
        uint32_t end;
        int      fmt1;
    } dl_q[64];
    int      dl_qn;
    int      dl_wait;     /* stopped before an instruction with WV set */
    int      dl_vb;       /* the vertical blank it waited for has come */
    int      dl_newstart; /* DL_ADR written since the last end address */
    uint32_t dl_pending;  /* that start address */

    int line_last_x;
    int line_last_y;
    int pat_ptr; /* line pattern position, in pattern bits * scale */

    void *i2c;
    void *ddc_dev;

    /* Imagine 128 Series 1: the board's CL-GD5424 (VGA modes, through the
       TVP3025's VGA port) and its svga. */
    void   *cl;
    svga_t *clsvga;

    /* Beige: the Series 2 "EXTVGA" board (BIOS 3.01.03): the Series 2 chip and RGB526 with
       a CL-GD5424 as its VGA, as on the Series 1. */
    int extvga;

    /* Beige: the DAC is an RGB528 (else an RGB526). */
    int dac528;
} n9_t;

/* Beige: CONFIG1's decoder enables (EG..EI, EW0/EW1, EXA). The Imagine 128 Series 1 and 2
   decode their blocks and windows whatever those bits say (inferred): the Series 2 BIOS
   3.02.01 clears bits 8-12, 16, 17 and 20 at every VGA mode set (C000:5F91), and I2.DRV's
   display reset callback sets mode 3 through INT 10h, then goes on using the blocks and
   windows without setting the bits again (I2.VXD never writes them either). Without the
   gate, a window the BIOS's BAR sizing put at the top of the address space (all ones
   written) is left undecoded, or it would cover the system BIOS. */
static inline int
n9_c1_en(const n9_t *n9, uint32_t en, uint32_t base, uint32_t size)
{
    /* Beige: but a block or window in the first megabyte follows its enable (inferred): the
       Series 2 BIOS moves RBASE_G to A0000h for a moment at each mode set (C000:64E1, EG set
       at 64FC and cleared at 650F), and its banked modes put memory window 1 at A0000h with
       EW1 (6C99). Decoded whatever the enables said, window 1 stayed over A0000h after the
       first banked mode and hid the global block from the next mode set, which then left the
       previous mode's CRT timings and pitch. */
    if (((n9->type == N9_I128) || (n9->type == N9_I128_2)) && (base < 0x100000))
        return !!(n9->config1 & en);
    if ((n9->type == N9_I128) || (n9->type == N9_I128_2))
        return ((uint64_t) base + size) <= 0xfffe0000ULL;
    return !!(n9->config1 & en);
}

static video_timings_t timing_n9_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 15, .read_w = 15, .read_l = 18 };
static video_timings_t timing_n9_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 15, .read_w = 15, .read_l = 18 };

static int n9_do_log = -1;

static void
n9_log(const char *fmt, ...)
{
    va_list ap;

    if (n9_do_log < 0) {
        const char *e = getenv("BEIGE_N9_LOG");
        n9_do_log     = e ? atoi(e) : 0;
    }
    if (n9_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static void n9_update_mappings(n9_t *n9);

static n9_t *n9_dbg;
static inline int n9_vga_shown(const n9_t *n9);

/* debug_cmd "dev log <n>": the log level (BEIGE_N9_LOG) while running;
   "dev dac": the RAMDAC's state. */
static void
n9_debug_hook(const char *args)
{
    int l;

    if (args && (sscanf(args, "log %i", &l) == 1)) {
        n9_do_log = l;
        pclog("N9: log level %i\n", l);
    } else if (args && !strncmp(args, "dac", 3) && n9_dbg && (n9_dbg->type == N9_I128)) {
        /* Series 1: the TVP3025's mode registers and which picture shows. */
        svga_t *svga = &n9_dbg->svga;

        pclog("N9: TVP 18 %02X 19 %02X 1A %02X 1B %02X 1E %02X 0F %02X; soft_sw %02X shown %i bpp %i\n",
              tvp3020_get_indexed(svga->ramdac, 0x18), tvp3020_get_indexed(svga->ramdac, 0x19),
              tvp3020_get_indexed(svga->ramdac, 0x1a), tvp3020_get_indexed(svga->ramdac, 0x1b),
              tvp3020_get_indexed(svga->ramdac, 0x1e), tvp3020_get_indexed(svga->ramdac, 0x0f),
              n9_dbg->soft_sw, n9_vga_shown(n9_dbg), svga->bpp);
    } else if (args && !strncmp(args, "dac", 3) && n9_dbg) {
        /* The RAMDAC's mode registers and palette, the VGA DAC state. */
        svga_t *svga = &n9_dbg->svga;

        pclog("N9: DAC 0A %02X 0B %02X 0C %02X 0D %02X 0E %02X 07 %02X 70 %02X 71 %02X 72 %02X; dac_mask %02X type %i vga_ctrl %08X shown %i\n",
              ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x0a), ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x0b),
              ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x0c), ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x0d),
              ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x0e), ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x07),
              ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x70), ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x71),
              ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x72), svga->dac_mask, svga->ramdac_type, n9_dbg->vga_ctrl,
              n9_vga_shown(n9_dbg));
        pclog("N9: svga render %s bpp %i hdisp %i dispend %i vtotal %i latch %06X rowoffset %i dpms %i override %i "
              "fullchange %i lowres %i crtc17 %02X scrblank %02X attr_pal %02X 1CON %08X 2CON %08X\n",
              (svga->render == svga_render_blank) ? "blank" : ((svga->render == svga_render_15bpp_highres) ? "15" : "other"),
              svga->bpp, svga->hdisp, svga->dispend, svga->vtotal, svga->memaddr_latch, svga->rowoffset, svga->dpms,
              svga->override, svga->fullchange, svga->lowres, svga->crtc[0x17], svga->scrblank, svga->attr_palette_enable,
              n9_dbg->gregs[G_CRT_1CON >> 2], n9_dbg->gregs[G_CRT_2CON >> 2]);
        for (int i = 0; i < 256; i += 64) {
            pclog("N9: pal %02X:", i);
            for (int j = 0; j < 16; j += 4)
                pclog(" %02X%02X%02X", ibm_rgb528_ramdac_get_palette(svga->ramdac, 0, i + j),
                      ibm_rgb528_ramdac_get_palette(svga->ramdac, 1, i + j), ibm_rgb528_ramdac_get_palette(svga->ramdac, 2, i + j));
            pclog("\n");
        }
    }
}

/* The VGA core drives the DAC: VGA_CTRL vid_mux (bit 2) on the Series 3; on
   the Series 4 its vga_mux (bit 0) switches memory and video together. */
static inline int
n9_vga_shown(const n9_t *n9)
{
    /* Series 1: the TVP3025 in VGA pass-through shows the CL-GD5424. */
    if (n9->type == N9_I128)
        return !n9->svga.ramdac || tvp3020_vga_passthrough(n9->svga.ramdac);
    /* Series 2 EXTVGA: the RGB526's PORT SEL (71h bit 0) alone. Its BIOS writes VGA_CTRL = 8Ah
       once at POST (C000:4BF9, VID_MUX clear) and clears PORT SEL (C000:4B6A), so the
       CL-GD5424's picture comes in through the RGB526's VGA port (inferred). */
    if (n9->extvga)
        return !n9->svga.ramdac || !(ibm_rgb528_ramdac_get_indexed(n9->svga.ramdac, 0x71) & 0x01);
    /* Series 2: the BIOS's VGA mode sets leave VGA_CTRL at EFh, and I2.DRV sets mode 3
       through INT 10h before programming its own mode, never writing VGA_CTRL again:
       the RGB526's PORT SEL (71h bit 0, which the driver sets) picks the pixel port
       (inferred). */
    if ((n9->type == N9_I128_2) && n9->svga.ramdac && (ibm_rgb528_ramdac_get_indexed(n9->svga.ramdac, 0x71) & 0x01))
        return 0;
    return !!(n9->vga_ctrl & ((n9->type == N9_T2R4) ? VC_MEM_MUX : VC_VID_MUX));
}
static void n9_recalc_mw(n9_t *n9, int idx);
static void n9_update_irq(n9_t *n9);
static void n9_dlp_vblank(n9_t *n9);
static uint32_t n9_w_read(n9_t *n9, uint32_t off);

/* ------------------------------------------------------------------------ */
/* RAMDAC: the 16 register selects of the chip's DAC port.                   */
/* ------------------------------------------------------------------------ */
static const uint16_t n9_dac_port[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };

/* Series 1: the TVP3025's register selects RS2-0 (RBASE_G +00h-1Ch, and the
   VGA's 3C6h-3C9h with SOFT_SW bit 6 as RS2). Its palette is the one both
   pictures go through, so the palette ports' traffic also reaches the
   CL-GD5424's svga, which draws the VGA modes with it. */
static void
n9_tvp_write(n9_t *n9, int rs, uint8_t val)
{
    rs &= 7;
    if (n9_do_log > 1)
        n9_log("N9: TVP rs %i = %02X at %04X:%08X\n", rs, val, CS, cpu_state.pc);
    tvp3020_ramdac_out(rs, val, n9->svga.ramdac, &n9->svga);
    if ((rs < 4) && n9->clsvga)
        svga_out(n9_dac_port[rs], val, n9->clsvga);
}

static uint8_t
n9_tvp_read(n9_t *n9, int rs)
{
    rs &= 7;
    if ((rs < 4) && n9->clsvga)
        (void) svga_in(n9_dac_port[rs], n9->clsvga);
    return tvp3020_ramdac_in(rs, n9->svga.ramdac, &n9->svga);
}

/* Series 1: 3B0h-3DFh go to the CL-GD5424 but for the DAC's ports. Which
   RS2 the board drives for them is SOFT_SW bit 6: the BIOS sets it to reach
   the TVP3025's index (3C6h) and data (3C7h) registers (C000:0315, 2391h,
   23A4h; inferred from the BIOS, no documentation). */
static void
n9_s1_vga_out(uint16_t addr, uint8_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    if ((addr >= 0x3c6) && (addr <= 0x3c9)) {
        static const int rs[4] = { 2, 3, 0, 1 };

        n9_tvp_write(n9, rs[addr - 0x3c6] | ((n9->soft_sw & 0x40) ? 4 : 0), val);
        return;
    }
    gd54xx_companion_out(addr, val, n9->cl);
}

static uint8_t
n9_s1_vga_in(uint16_t addr, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    if ((addr >= 0x3c6) && (addr <= 0x3c9)) {
        static const int rs[4] = { 2, 3, 0, 1 };

        return n9_tvp_read(n9, rs[addr - 0x3c6] | ((n9->soft_sw & 0x40) ? 4 : 0));
    }
    return gd54xx_companion_in(addr, n9->cl);
}

/* Series 2 EXTVGA: 3B0h-3DFh go to the CL-GD5424 but for 3C6h-3C9h, the RGB526's VGA
   palette ports (its RS2 low). The GD5424's own DAC is not in the picture: its pixels reach
   the RGB526's VGA port, whose palette is the one shown, so the palette traffic also goes to
   the GD5424's svga, which draws the VGA modes with it (as on the Series 1; inferred -- the
   BIOS, a Cirrus GD54xx BIOS with Number Nine's code added, programs the palette at 3C8h/3C9h
   only, and VGA_CTRL's VDE bit, set at POST, is taken as always on). */
static void
n9_s2x_vga_out(uint16_t addr, uint8_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    if (n9_do_log > 2)
        n9_log("N9: VGA out %03X = %02X at %04X:%08X\n", addr, val, CS, cpu_state.pc);
    if ((addr >= 0x3c6) && (addr <= 0x3c9)) {
        ibm_rgb528_ramdac_out(addr, 0, val, n9->svga.ramdac, &n9->svga);
        svga_out(addr, val, n9->clsvga);
        return;
    }
    gd54xx_companion_out(addr, val, n9->cl);
}

static uint8_t
n9_s2x_vga_in(uint16_t addr, void *priv)
{
    n9_t   *n9 = (n9_t *) priv;
    uint8_t ret;

    if ((addr >= 0x3c6) && (addr <= 0x3c9)) {
        (void) svga_in(addr, n9->clsvga);
        ret = ibm_rgb528_ramdac_in(addr, 0, n9->svga.ramdac, &n9->svga);
    } else
        ret = gd54xx_companion_in(addr, n9->cl);
    if (n9_do_log > 2)
        n9_log("N9: VGA in  %03X = %02X at %04X:%08X\n", addr, ret, CS, cpu_state.pc);
    return ret;
}

static void
n9_dac_write(n9_t *n9, int rs, uint8_t val)
{
    svga_t *svga = &n9->svga;

    rs &= 0x0f;
    if (n9->type == N9_I128) {
        n9_tvp_write(n9, rs, val);
        return;
    }
    if (rs >= 8)
        return; /* The IBM DAC decodes three register selects. */
    if (n9_do_log && (rs >= 4))
        n9_log("N9: DAC rs %i = %02X (index lo %02X hi %02X) at %04X:%08X\n", rs, val,
               ibm_rgb528_ramdac_get_indexed_index(svga->ramdac) & 0xff, ibm_rgb528_ramdac_get_indexed_index(svga->ramdac) >> 8,
               CS, cpu_state.pc);
    if ((n9->type == N9_I128_2) && (rs == 6) && ((ibm_rgb528_ramdac_get_indexed_index(svga->ramdac) & 0x7ff) == 0x71)) {
        ibm_rgb528_ramdac_out(n9_dac_port[rs & 3], rs & 4, val, svga->ramdac, svga);
        svga_recalctimings(svga); /* PORT SEL picks the picture (n9_vga_shown()) */
        return;
    }
    ibm_rgb528_ramdac_out(n9_dac_port[rs & 3], rs & 4, val, svga->ramdac, svga);
}

static uint8_t
n9_dac_read(n9_t *n9, int rs)
{
    svga_t *svga = &n9->svga;

    rs &= 0x0f;
    if (n9->type == N9_I128)
        return n9_tvp_read(n9, rs);
    if (rs >= 8)
        return 0xff;
    return ibm_rgb528_ramdac_in(n9_dac_port[rs & 3], rs & 4, svga->ramdac, svga);
}

/* ------------------------------------------------------------------------ */
/* VGA core.                                                                 */
/* ------------------------------------------------------------------------ */
static void
n9_vga_out(uint16_t addr, uint8_t val, void *priv)
{
    n9_t   *n9   = (n9_t *) priv;
    svga_t *svga = &n9->svga;
    uint8_t old;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (!(n9->vga_ctrl & VC_VDE))
                return;
            ibm_rgb528_ramdac_out(addr, 0, val, svga->ramdac, svga);
            return;

        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3d5:
            if (svga->crtcreg & 0x20)
                return;
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (old != val) {
                if ((svga->crtcreg < 0xe) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        if (n9_vga_shown(n9))
                            svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);

    /* The core moves the A0000 window on GDC 6 by itself: keep it gated by
       VGA_CTRL. */
    if ((addr == 0x3cf) && (svga->gdcaddr == 6))
        n9_update_mappings(n9);
}

static uint8_t
n9_vga_in(uint16_t addr, void *priv)
{
    n9_t   *n9   = (n9_t *) priv;
    svga_t *svga = &n9->svga;
    uint8_t ret;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (!(n9->vga_ctrl & VC_VDE))
                return 0xff;
            ret = ibm_rgb528_ramdac_in(addr, 0, svga->ramdac, svga);
            break;
        case 0x3d4:
            ret = svga->crtcreg;
            break;
        case 0x3d5:
            if (svga->crtcreg & 0x20)
                ret = 0xff;
            else
                ret = svga->crtc[svga->crtcreg];
            break;
        default:
            ret = svga_in(addr, svga);
            break;
    }

    return ret;
}

/* ------------------------------------------------------------------------ */
/* Display timing.                                                           */
/* ------------------------------------------------------------------------ */

/* Pixels the CRT controller delivers to the DAC per VCLK. */
static int
n9_pixels_per_vclk(n9_t *n9, int bpp)
{
    int bits = 64;

    if (bpp == 15)
        bpp = 16;
    if (n9->type == N9_I128) {
        /* The TVP3025's VCLK is the dot clock divided by its output clock
           select's V field (1Bh bits 4:3), one VCLK per CRT count: XFree86
           programs V4 at every depth and its horizontal values in units of 4
           pixels (iclock 4). */
        return 1 << ((tvp3020_get_indexed(n9->svga.ramdac, 0x1b) >> 3) & 3);
    }
    if ((n9->type == N9_T2R) || (n9->type == N9_I128_2)) {
        /* The RGB52x's pixel port width, Misc Control 1 VRAM SIZE: the BIOS
           leaves 32 bits on SGRAM boards, Number Nine's Windows driver
           selects 64 on either. The RGB526 has bit 0 alone (bit 1 is
           reserved: the Series 2 NT 3.5 driver 2.01.01 writes 03h and
           programs its CRT for 64 bits); the RGB528's 11 is 128 bits. */
        uint8_t misc1 = ibm_rgb528_ramdac_get_indexed(n9->svga.ramdac, 0x70);

        if (!n9->dac528)
            misc1 &= 1;
        switch (misc1 & 3) {
            case 0:
                bits = 32;
                break;
            case 1:
                bits = 64;
                break;
            default:
                bits = 128;
                break;
        }
    }
    if (bpp >= bits)
        return 1;
    return bits / bpp;
}

/* The display stage's extras around the plain renderer: line sequential
   stereo (each output line from DB_ADR or DB_ADR2, row displine / 2) and the
   horizontal zoom (the line drawn hdisp / hzoom wide, then each pixel
   repeated). */
static void
n9_render_ext(svga_t *svga)
{
    n9_t     *n9    = (n9_t *) svga->priv;
    int       hdisp = svga->hdisp;
    uint32_t *p;

    if (n9->stereo) {
        uint32_t base = ((svga->displine & 1) ? n9->gregs[G_DB_ADR2 >> 2] : svga->memaddr_latch) & 0x1fffff0;

        svga->memaddr = (base + (uint32_t) (svga->displine >> 1) * svga->rowoffset) & svga->vram_display_mask;
    }
    if (n9->hzoom > 1)
        svga->hdisp = hdisp / n9->hzoom;
    n9->render_base(svga);
    svga->hdisp = hdisp;
    if (n9->hzoom > 1) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
        for (int x = hdisp - 1; x >= 0; x--)
            p[x] = p[x / n9->hzoom];
    }
}

/* Series 1: the TVP3025's pixel format (multiplex control 1, 18h): pseudo
   colour, or 3025 direct/true colour 555, 565, 888 (XFree86 Ti302X.h). */
static int
n9_tvp_bpp(void *ramdac)
{
    uint8_t mcr1 = tvp3020_get_indexed(ramdac, 0x18);

    if (mcr1 & 0x80)
        return 8;
    switch (mcr1 & 0x07) {
        case 0x04:
            return 15;
        case 0x01:
        case 0x03:
        case 0x05:
            return 16;
        case 0x06:
        case 0x07:
            return 32;
        default:
            return 8;
    }
}

static void
n9_recalctimings(svga_t *svga)
{
    n9_t          *n9 = (n9_t *) svga->priv;
    const uint32_t *g  = n9->gregs;
    int            bpp;
    int            ppc;
    int            hac;
    int            hbl;
    int            vac;
    int            vbl;
    int            zoom;
    double         freq;

    svga->interlace = 0;

    if ((n9->type == N9_I128) || n9->extvga) {
        /* Series 1: one picture reaches the monitor, the CL-GD5424's through
           the TVP3025's VGA port or the I128's; the other svga is kept from
           drawing (override). Series 2 EXTVGA: the same, through the RGB526's
           VGA port. */
        int vga = svga->ramdac ? n9_vga_shown(n9) : 1;

        if (n9->clsvga && (n9->clsvga->override != !vga)) {
            n9->clsvga->override = !vga;
            if (vga)
                n9->clsvga->fullchange = n9->clsvga->monitor->mon_changeframecount;
        }
        if (svga->override != vga) {
            svga->override = vga;
            if (!vga)
                svga->fullchange = svga->monitor->mon_changeframecount;
        }
        if (svga->ramdac && (n9->type == N9_I128))
            svga->ramdac_type = (tvp3020_get_indexed(svga->ramdac, 0x1e) & 0x08) ? RAMDAC_8BIT : RAMDAC_6BIT;
    }

    if (n9_vga_shown(n9)) {
        /* The VGA core drives the DAC. */
        svga->hoverride        = 0;
        svga->native_crtc      = 0;
        svga->fb_only          = 0;
        svga->force_old_addr   = 0;
        svga->adv_flags       &= ~FLAG_NO_SHIFT3;
        svga->vram_display_mask = (n9->vram_size > 0x40000) ? 0x3ffff : n9->vram_mask;
        if (svga->vram_display_mask > n9->vram_mask)
            svga->vram_display_mask = n9->vram_mask;
        return;
    }

    if (!svga->ramdac)
        return; /* svga_init(), before the RAMDAC is there */

    if (n9->type == N9_I128)
        bpp = n9_tvp_bpp(svga->ramdac);
    else
        bpp = ibm_rgb528_ramdac_get_port_bpp(svga->ramdac);
    if (bpp < 8)
        bpp = 8;
    ppc = n9_pixels_per_vclk(n9, bpp);

    hac  = g[G_CRT_HAC >> 2] & 0x3fff;
    hbl  = g[G_CRT_HBL >> 2] & 0x3fff;
    vac  = g[G_CRT_VAC >> 2] & 0xfff;
    vbl  = g[G_CRT_VBL >> 2] & 0xfff;
    zoom = g[G_CRT_ZOOM >> 2] & 0x0f;

    if (n9->type == N9_I128)
        freq = tvp3025_getclock(svga->ramdac);
    else
        freq = ibm_rgb528_getclock(2, svga->clock_gen);
    if (!(freq >= 1000000.0) || (freq > 1000000000.0)) /* PLL not programmed yet (N = 0 gives inf) */
        freq = 25175000.0;
    freq /= (double) ppc;

    svga->hoverride      = 1;
    svga->native_crtc    = 1;
    svga->fb_only        = 1;
    svga->force_old_addr = 1;
    svga->adv_flags     |= FLAG_NO_SHIFT3;
    svga->clock          = (cpuclock * (double) (1ULL << 32)) / freq;
    svga->char_width     = 1;
    svga->dots_per_clock = 1;
    /* CRT_ZOOM 19:16 HSFT shifts every horizontal parameter right
       (divides it by 2/4/8/16); the line then fetches that many fewer
       pixels, each shown hzoom wide (a horizontal zoom when the VCLK is
       divided by as much: inferred). */
    {
        int hsft = (g[G_CRT_ZOOM >> 2] >> 16) & 0x0f;
        int sh   = (hsft >= 0x0f) ? 4 : (hsft >= 0x07) ? 3 : (hsft >= 0x03) ? 2 : (hsft >= 0x01) ? 1 : 0;

        n9->hzoom = 1 << sh;
        hac >>= sh;
        hbl >>= sh;
    }
    svga->htotal         = hac + hbl;
    svga->hdisp_time     = hac;
    svga->hdisp          = hac * ppc * n9->hzoom;
    svga->vtotal         = vac + vbl;
    svga->dispend        = vac;
    svga->vblankstart    = vac;
    svga->vsyncstart     = vac + (g[G_CRT_VFP >> 2] & 0xfff);
    /* CRT_1CON bit 3 INL: the vertical registers count field lines (CRT_VAC
       is "Vertical Field Active"); two fields make a frame of twice the
       lines. Shown as the whole frame, progressively (the woven fields look
       the same; the frame rate halves). Bit 30 SM, line sequential stereo:
       output lines alternate between DB_ADR and DB_ADR2, each buffer's rows
       taken once (n9_render_ext); vertical zoom does not apply. */
    n9->stereo = !!(g[G_CRT_1CON >> 2] & 0x40000000);
    if ((g[G_CRT_1CON >> 2] & 0x08) && !n9->stereo) {
        svga->vtotal      = svga->vtotal * 2 + 1;
        svga->dispend    *= 2;
        svga->vblankstart = svga->dispend;
        svga->vsyncstart *= 2;
    }
    if (n9->stereo)
        zoom = 0;
    svga->split          = 0xffffff;
    svga->rowoffset      = g[G_DB_PTCH >> 2] & 0xfffff0;
    svga->memaddr_latch  = g[G_DB_ADR >> 2] & 0x1fffff0;
    svga->rowcount       = zoom;
    svga->linedbl        = 0;
    svga->lowres         = 0;
    svga->vram_display_mask = n9->vram_mask;
    svga->bpp            = bpp;

    svga->monitor->mon_overscan_x = 16;
    svga->monitor->mon_overscan_y = 16;

    if (!(g[G_CRT_1CON >> 2] & 0x40) || (hac <= 0) || (vac <= 0) || (vbl <= 0) || (hbl <= 0)) {
        svga->render = svga_render_blank;
        if ((hac <= 0) || (vac <= 0) || (vbl <= 0) || (hbl <= 0)) {
            svga->hdisp      = 640;
            svga->hdisp_time = 80;
            svga->htotal     = 100;
            svga->dispend = svga->vblankstart = svga->vsyncstart = 480;
            svga->vtotal = 525;
            svga->clock  = (cpuclock * (double) (1ULL << 32)) / (25175000.0 / 8.0);
        }
        return;
    }

    /* The palette may have been loaded before the DAC was put in 8-bit mode
       (RGB52x Misc Control 2 bit 2): rebuild the lookup from the DAC's
       entries as the DAC now reads them. */
    for (int i = 0; i < 256; i++) {
        uint32_t c;

        if (svga->ramdac_type == RAMDAC_8BIT)
            c = makecol32(svga->vgapal[i].r, svga->vgapal[i].g, svga->vgapal[i].b);
        else
            c = makecol32(video_6to8[svga->vgapal[i].r & 0x3f], video_6to8[svga->vgapal[i].g & 0x3f],
                          video_6to8[svga->vgapal[i].b & 0x3f]);
        if (svga->pallook[i] != c) {
            svga->pallook[i] = c;
            svga->fullchange = svga->monitor->mon_changeframecount;
        }
    }

    switch (bpp) {
        default:
            svga->map8   = svga->pallook;
            /* Beige's shared renderer, now that it ignores the VGA's CRTC and
               attribute state under a native CRTC (svga->native_crtc). */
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
    }

    if ((n9->hzoom > 1) || n9->stereo) {
        n9->render_base = svga->render;
        svga->render    = n9_render_ext;
    }

    n9_log("N9: native %ix%i bpp %i ppc %i pitch %i start %06X %f MHz/vclk misc1 %02X\n",
           svga->hdisp, vac, bpp, ppc, svga->rowoffset, svga->memaddr_latch, freq / 1000000.0,
           (n9->type == N9_I128) ? tvp3020_get_indexed(svga->ramdac, 0x1b) : ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x70));
}

/* Series 4 PCI bus master status write: on an edge
   of a status bit that PCI_BMTM (RBASE_I E4h) leaves unmasked (mask bit 0),
   the chip writes the status dword, bit 31 set, to PCI_BMWA (E0h) in system
   memory. The engine runs synchronously here, so a command is a busy pulse:
   DEB/MCB/PRV/RPB rise and fall around it, DLPB around a list run, the DMA
   idle bit falls and rises around a host DMA. The mask table's bit order is
   taken from its names (its rising/falling descriptions for VBLANK disagree
   with the names). No Win9x driver of Number Nine's programs it. */
#define N9_BM_DEB    0x001
#define N9_BM_MCB    0x002
#define N9_BM_PRV    0x008
#define N9_BM_RPB    0x010
#define N9_BM_DLPB   0x040
#define N9_BM_DMAI   0x100
#define N9_BM_VBLANK 0x800
#define N9_BM_ENGINE (N9_BM_DEB | N9_BM_MCB | N9_BM_PRV | N9_BM_RPB)

static uint32_t
n9_bm_status(n9_t *n9, uint32_t set, uint32_t clr)
{
    uint32_t st = N9_BM_DMAI;

    if (n9->dl_qn)
        st |= N9_BM_DLPB;
    st |= (n9->gintp & 2) << 8; /* HBINT 9 */
    st |= (n9->gintp & 1) << 10; /* VBINT 10 */
    if (n9->svga.cgastat & 8)
        st |= N9_BM_VBLANK;
    return (st | set) & ~clr;
}

static void
n9_bm_update(n9_t *n9, uint32_t st)
{
    /* Mask bit n: status bit, rising (1) or falling (0) edge. */
    static const uint8_t map[21][2] = {
        { 7, 0 }, { 7, 1 }, { 8, 0 }, { 8, 1 }, { 0, 0 }, { 0, 1 }, { 9, 1 }, { 10, 1 }, { 11, 0 }, { 11, 1 }, { 1, 0 },
        { 1, 1 }, { 2, 1 }, { 3, 0 }, { 3, 1 }, { 4, 0 }, { 4, 1 }, { 5, 0 }, { 5, 1 }, { 6, 0 }, { 6, 1 }
    };
    uint32_t old  = n9->bm_last;
    uint32_t mask = n9->dma_regs[(0xe4 - 0xd0) >> 2];
    uint32_t addr = n9->dma_regs[(0xe0 - 0xd0) >> 2] & ~3u;
    int      trig = 0;

    if (n9->type != N9_T2R4)
        return;
    n9->bm_last = st;
    if ((old == st) || ((mask & 0x1fffff) == 0x1fffff))
        return;
    for (int i = 0; i < 21; i++)
        if (!(mask & (1u << i)) && (((map[i][1] ? (st & ~old) : (old & ~st)) >> map[i][0]) & 1))
            trig = 1;
    if (trig && addr && (n9->pci_regs[0x04] & 0x04)) {
        uint32_t v = st | 0x80000000;

        dma_bm_write(addr, (uint8_t *) &v, 4, 4);
        if (n9_do_log > 1)
            n9_log("N9: bus master status %08X -> %08X\n", v, addr);
    }
}

static void
n9_vblank_start(svga_t *svga)
{
    n9_t *n9 = (n9_t *) svga->priv;

    /* Display start address and source select are taken at vertical blank. */
    if (n9->db_adr_pending) {
        n9->db_adr_pending = 0;
        if (!n9_vga_shown(n9)) {
            uint32_t a = n9->gregs[G_DB_ADR >> 2] & 0x1fffff0;

            /* A flip shows lines the change tracking knows nothing of:
               redraw them all, or the other buffer's lines stay. */
            if (a != svga->memaddr_latch)
                svga->fullchange = svga->monitor->mon_changeframecount;
            svga->memaddr_latch = a;
        }
    }

    n9->gintp |= 0x01; /* VB_INT */
    n9_update_irq(n9);
    n9_bm_update(n9, n9_bm_status(n9, N9_BM_VBLANK, 0));

    n9_dlp_vblank(n9);
}

/* The bus master's VBLANK falling edge. */
static void
n9_line_callback(svga_t *svga)
{
    n9_t *n9 = (n9_t *) svga->priv;

    if ((n9->bm_last & N9_BM_VBLANK) && !(svga->cgastat & 8))
        n9_bm_update(n9, n9_bm_status(n9, 0, 0));
}

/* ------------------------------------------------------------------------ */
/* Interrupts.                                                               */
/* ------------------------------------------------------------------------ */
static void
n9_update_irq(n9_t *n9)
{
    uint32_t de    = n9->dregs[DE_INTP >> 2] & n9->dregs[DE_INTM >> 2] & 3;
    int      level = 0;

    if (n9->gintm & 0x10000) {
        if (n9->gintp & n9->gintm & 0x03)
            level = 1;
        if (de)
            level = 1;
    }

    if (level != n9->irq_line_state) {
        n9->irq_line_state = level;
        if (level)
            pci_set_irq(n9->slot, PCI_INTA, &n9->irq_state);
        else
            pci_clear_irq(n9->slot, PCI_INTA, &n9->irq_state);
    }
}

/* ------------------------------------------------------------------------ */
/* Frame buffer access.                                                      */
/* ------------------------------------------------------------------------ */
static inline void
n9_vram_dirty(n9_t *n9, uint32_t addr)
{
    n9->svga.changedvram[(addr & n9->vram_mask) >> 12] = n9->svga.monitor->mon_changeframecount;
}

static inline uint32_t
n9_px_read(n9_t *n9, uint32_t addr, int bpp)
{
    uint8_t *v = n9->svga.vram;
    uint32_t m = n9->vram_mask;

    switch (bpp) {
        case 1:
            return v[addr & m];
        case 2:
            return v[addr & m] | (v[(addr + 1) & m] << 8);
        default:
            return v[addr & m] | (v[(addr + 1) & m] << 8) | (v[(addr + 2) & m] << 16) | ((uint32_t) v[(addr + 3) & m] << 24);
    }
}

static inline void
n9_px_write(n9_t *n9, uint32_t addr, uint32_t val, int bpp)
{
    uint8_t *v = n9->svga.vram;
    uint32_t m = n9->vram_mask;

    v[addr & m] = val;
    if (bpp >= 2)
        v[(addr + 1) & m] = val >> 8;
    if (bpp == 4) {
        v[(addr + 2) & m] = val >> 16;
        v[(addr + 3) & m] = val >> 24;
    }
    n9_vram_dirty(n9, addr);
    n9_vram_dirty(n9, addr + bpp - 1);
}

/* ------------------------------------------------------------------------ */
/* Linear memory windows.                                                    */
/* ------------------------------------------------------------------------ */
static inline uint32_t
n9_mw_size(n9_t *n9, int idx)
{
    uint32_t sz = n9->wregs[(idx ? 0x30 : 0x08) >> 2] & 0x0f;

    if (sz > 0x0d)
        sz = 0x0d;
    return 0x1000u << sz;
}

static inline uint32_t
n9_mw_addr(n9_mw_t *mw, uint32_t addr)
{
    n9_t    *n9   = mw->n9;
    int      base = mw->idx ? 0x28 : 0x00;
    uint32_t size = n9_mw_size(n9, mw->idx);
    uint32_t org  = n9->wregs[(base + 0x10) >> 2];
    uint32_t pge  = n9->wregs[(base + 0x0c) >> 2] & 0x1f;

    return ((pge << 20) + (org & ~(size - 1) & 0x1fff000) + (addr & (size - 1))) & n9->vram_mask;
}

static const uint8_t n9_rev8[256] = {
#define R2(n) n, n + 2 * 64, n + 1 * 64, n + 3 * 64
#define R4(n) R2(n), R2(n + 2 * 16), R2(n + 1 * 16), R2(n + 3 * 16)
#define R6(n) R4(n), R4(n + 2 * 4), R4(n + 1 * 4), R4(n + 3 * 4)
    R6(0), R6(2), R6(1), R6(3)
#undef R2
#undef R4
#undef R6
};

/* MWx_CTRL bits 18:16, the host data format: bit 16 reverses the bits of each
   byte, 17 swaps the bytes of each word, 18 the words of each dword. Number
   Nine's driver loads its glyphs with the bit swap. */
static inline uint32_t
n9_mw_hdf(n9_mw_t *mw)
{
    return (mw->n9->wregs[(mw->idx ? 0x28 : 0x00) >> 2] >> 16) & 7;
}

static uint8_t
n9_mw_readb(uint32_t addr, void *priv)
{
    n9_mw_t *mw  = (n9_mw_t *) priv;
    uint32_t hdf = n9_mw_hdf(mw);
    uint8_t  v;

    if (hdf & 2)
        addr ^= 1;
    if (hdf & 4)
        addr ^= 2;
    v = mw->n9->svga.vram[n9_mw_addr(mw, addr)];
    return (hdf & 1) ? n9_rev8[v] : v;
}

static uint16_t
n9_mw_readw(uint32_t addr, void *priv)
{
    n9_mw_t *mw = (n9_mw_t *) priv;
    uint32_t a  = n9_mw_addr(mw, addr);

    if (((a & 1) == 0) && !n9_mw_hdf(mw))
        return *(uint16_t *) &mw->n9->svga.vram[a];
    return n9_mw_readb(addr, priv) | (n9_mw_readb(addr + 1, priv) << 8);
}

static uint32_t
n9_mw_readl(uint32_t addr, void *priv)
{
    n9_mw_t *mw = (n9_mw_t *) priv;
    uint32_t a  = n9_mw_addr(mw, addr);

    if (((a & 3) == 0) && !n9_mw_hdf(mw))
        return *(uint32_t *) &mw->n9->svga.vram[a];
    return n9_mw_readw(addr, priv) | (n9_mw_readw(addr + 2, priv) << 16);
}

/* MWx_CTRL 20 (CSC_EN): host data is YUV (23: 4:4:4, else 4:2:2 as Y0 U Y1 V;
   22: full range YUV, else YCbCr) and lands converted to the window's PSIZE
   (27:26: 1 16 bpp, 565 with MD16 bit 19 else 555; 2 32 bpp). A 4:2:2 dword is
   two pixels, a 4:4:4 one one; the frame buffer address scales with the
   output size. */
static inline int
n9_clamp8(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

static uint32_t
n9_yuv_rgb(int y, int u, int v, int full)
{
    int r, g, b;

    u -= 128;
    v -= 128;
    if (!full)
        y = ((y - 16) * 298) >> 8;
    r = y + ((359 * v) >> 8);
    g = y - ((88 * u + 183 * v) >> 8);
    b = y + ((454 * u) >> 8);
    return (n9_clamp8(r) << 16) | (n9_clamp8(g) << 8) | n9_clamp8(b);
}

static void
n9_mw_csc_write(n9_mw_t *mw, uint32_t addr, uint32_t val)
{
    n9_t    *n9   = mw->n9;
    uint32_t ctrl = n9->wregs[(mw->idx ? 0x28 : 0x00) >> 2];
    int      psz  = (ctrl >> 26) & 3;
    int      obpp = (psz == 2) ? 4 : ((psz == 1) ? 2 : 1);
    int      full = !!(ctrl & 0x400000);
    uint32_t px[2];
    int      n;
    uint32_t base;
    static int logged;

    if (!logged) {
        logged = 1;
        n9_log("N9: MW%i YUV conversion, ctrl %08X\n", mw->idx, ctrl);
    }

    if (ctrl & 0x800000) { /* 4:4:4, taken as V Y U in the low three bytes */
        px[0] = n9_yuv_rgb((val >> 8) & 0xff, val & 0xff, (val >> 16) & 0xff, full);
        n     = 1;
        base  = (addr >> 2) * obpp;
    } else {
        int y0 = val & 0xff, u = (val >> 8) & 0xff, y1 = (val >> 16) & 0xff, v = val >> 24;

        px[0] = n9_yuv_rgb(y0, u, v, full);
        px[1] = n9_yuv_rgb(y1, u, v, full);
        n     = 2;
        base  = (addr >> 2) * 2 * obpp;
    }
    for (int i = 0; i < n; i++) {
        uint32_t c = px[i];
        uint32_t a = n9_mw_addr(mw, 0) + base + i * obpp;

        if (obpp == 2)
            c = (ctrl & 0x80000) ? (((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 0x1f))
                                 : (((c >> 9) & 0x7c00) | ((c >> 6) & 0x3e0) | ((c >> 3) & 0x1f));
        else if (obpp == 1)
            c = ((c >> 16) & 0xe0) | ((c >> 11) & 0x1c) | ((c >> 6) & 3);
        n9_px_write(n9, a, c, obpp);
    }
}

static void
n9_mw_writeb(uint32_t addr, uint8_t val, void *priv)
{
    n9_mw_t *mw   = (n9_mw_t *) priv;
    n9_t    *n9   = mw->n9;
    uint32_t hdf  = n9_mw_hdf(mw);
    uint32_t a;
    uint32_t mask = n9->wregs[((mw->idx ? 0x28 : 0x00) + 0x24) >> 2];
    uint8_t  m;

    if (n9->wregs[(mw->idx ? 0x28 : 0x00) >> 2] & 0x100000) {
        /* Colour space conversion takes whole dwords: gather the bytes. */
        static uint32_t acc;

        acc = (acc & ~(0xffu << ((addr & 3) << 3))) | ((uint32_t) val << ((addr & 3) << 3));
        if ((addr & 3) == 3)
            n9_mw_csc_write(mw, addr & ~3, acc);
        return;
    }

    if (hdf & 2)
        addr ^= 1;
    if (hdf & 4)
        addr ^= 2;
    if (hdf & 1)
        val = n9_rev8[val];
    a = n9_mw_addr(mw, addr);
    m = mask >> ((a & 3) << 3);

    n9->svga.vram[a] = (n9->svga.vram[a] & ~m) | (val & m);
    n9_vram_dirty(n9, a);
}

static void
n9_mw_writew(uint32_t addr, uint16_t val, void *priv)
{
    n9_mw_writeb(addr, val & 0xff, priv);
    n9_mw_writeb(addr + 1, val >> 8, priv);
}

static void
n9_mw_writel(uint32_t addr, uint32_t val, void *priv)
{
    n9_mw_t *mw = (n9_mw_t *) priv;
    n9_t    *n9 = mw->n9;
    uint32_t a  = n9_mw_addr(mw, addr);
    uint32_t mask = n9->wregs[((mw->idx ? 0x28 : 0x00) + 0x24) >> 2];

    if (n9->wregs[(mw->idx ? 0x28 : 0x00) >> 2] & 0x100000) {
        n9_mw_csc_write(mw, addr & ~3, val);
        return;
    }
    if (((a & 3) == 0) && (mask == 0xffffffff) && !n9_mw_hdf(mw)) {
        *(uint32_t *) &n9->svga.vram[a] = val;
        n9_vram_dirty(n9, a);
        return;
    }
    n9_mw_writew(addr, val & 0xffff, priv);
    n9_mw_writew(addr + 2, val >> 16, priv);
}

static void
n9_recalc_mw(n9_t *n9, int idx)
{
    n9_mw_t *mw   = &n9->mw[idx];
    uint32_t en   = idx ? C1_EW1 : C1_EW0;
    uint32_t ad   = n9->wregs[(idx ? 0x2c : 0x04) >> 2];
    uint32_t size = n9_mw_size(n9, idx);
    uint32_t base = ad & ~(size - 1);

    if ((n9->pci_regs[0x04] & PCI_COMMAND_MEM) && n9_c1_en(n9, en, base, size) && base) {
        mem_mapping_set_addr(&mw->mapping, base, size);
        n9_log("N9: MW%i at %08X, %08X bytes\n", idx, base, size);
    } else
        mem_mapping_disable(&mw->mapping);
}

/* ------------------------------------------------------------------------ */
/* Drawing engine.                                                           */
/* ------------------------------------------------------------------------ */
static inline int
n9_de_bpp(n9_t *n9)
{
    switch ((n9->dregs[DE_BUF_CTRL >> 2] >> 24) & 3) {
        default:
            return 1;
        case 1:
        case 3:
            return 2;
        case 2:
            return 4;
    }
}

static inline uint32_t
n9_rop(int rop, uint32_t s, uint32_t d)
{
    uint32_t r = 0;

    if (rop & 8)
        r |= s & d;
    if (rop & 4)
        r |= s & ~d;
    if (rop & 2)
        r |= ~s & d;
    if (rop & 1)
        r |= ~s & ~d;
    return r;
}

static inline int
n9_clipped(n9_t *n9, int x, int y)
{
    int clp = n9->dregs[DE_CMD_CLP >> 2] & 3;
    int tlx;
    int tly;
    int brx;
    int bry;
    int in;

    if (clp < 2)
        return 0;
    tlx = (int16_t) (n9->dregs[DE_CLPTL >> 2] >> 16);
    tly = (int16_t) (n9->dregs[DE_CLPTL >> 2] & 0xffff);
    brx = (int16_t) (n9->dregs[DE_CLPBR >> 2] >> 16);
    bry = (int16_t) (n9->dregs[DE_CLPBR >> 2] & 0xffff);
    in  = (x >= tlx) && (x <= brx) && (y >= tly) && (y <= bry);
    return (clp == 2) ? !in : in;
}

/* Writes one destination pixel through the ROP, plane mask and colour key. */
static void
n9_de_pixel(n9_t *n9, int x, int y, uint32_t src, int bpp)
{
    uint32_t addr;
    uint32_t dst;
    uint32_t res;
    uint32_t mask = n9->dregs[DE_MASK >> 2];
    uint32_t key  = n9->dregs[DE_KEY >> 2];
    uint32_t pm   = (bpp == 1) ? 0xff : ((bpp == 2) ? 0xffff : 0xffffffff);
    int      rop  = n9->dregs[DE_CMD_ROP >> 2] & 0x0f;
    int      kc   = n9->dregs[DE_BUF_CTRL >> 2] & 7;

    if (n9_clipped(n9, x, y))
        return;
    if ((x < 0) || (y < 0))
        return;

    addr = n9->dregs[DE_DORG >> 2] + (uint32_t) y * (n9->dregs[DE_DPTCH >> 2] & 0xffff) + (uint32_t) x * bpp;
    dst  = n9_px_read(n9, addr, bpp);

    switch (kc) {
        /* KY_CTRL, taken as the same on the Series 3 and 4: 0xx none. */
        case 4: /* source keying, mask on key colour */
            if ((src & pm & 0xffffff) == (key & pm & 0xffffff))
                return;
            break;
        case 5: /* destination keying, mask on key colour */
            if ((dst & pm & 0xffffff) == (key & pm & 0xffffff))
                return;
            break;
        case 6: /* source keying, mask on not key colour */
            if ((src & pm & 0xffffff) != (key & pm & 0xffffff))
                return;
            break;
        case 7: /* destination keying, mask on not key colour */
            if ((dst & pm & 0xffffff) != (key & pm & 0xffffff))
                return;
            break;
        default:
            break;
    }

    res = n9_rop(rop, src, dst);
    res = (dst & ~mask) | (res & mask);
    n9_px_write(n9, addr, res & pm, bpp);
}

static uint32_t
n9_de_src_pixel(n9_t *n9, int x, int y, int bpp)
{
    uint32_t addr = n9->dregs[DE_SORG >> 2] + (uint32_t) y * (n9->dregs[DE_SPTCH >> 2] & 0xffff) + (uint32_t) x * bpp;

    return n9_px_read(n9, addr, bpp);
}

static void
n9_bitblt(n9_t *n9)
{
    int      bpp   = n9_de_bpp(n9);
    uint32_t xy0   = n9->dregs[DE_XY0 >> 2];
    uint32_t xy1   = n9->dregs[DE_XY1 >> 2];
    uint32_t xy2   = n9->dregs[DE_XY2 >> 2];
    int      dir   = n9->dregs[DE_XY3 >> 2] & 3;
    int      sx    = (int16_t) (xy0 >> 16);
    int      sy    = (int16_t) (xy0 & 0xffff);
    int      dx    = (int16_t) (xy1 >> 16);
    int      dy    = (int16_t) (xy1 & 0xffff);
    int      w     = (int16_t) (xy2 >> 16);
    int      h     = (int16_t) (xy2 & 0xffff);
    int      style = n9->dregs[DE_CMD_STY >> 2];
    int      apat  = n9->dregs[DE_CMD_PAT >> 2] & 3;
    int      xs    = (dir & 2) ? -1 : 1;
    int      ys    = (dir & 1) ? -1 : 1;
    uint32_t fore  = n9->dregs[DE_FORE >> 2];
    uint32_t back  = n9->dregs[DE_BACK >> 2];

    if ((w <= 0) || (h <= 0))
        return;

    /* Packed (stipple) blits always scan left to right, top to bottom. */
    if (style & 0x0c)
        xs = ys = 1;

    if ((apat || (style & 0x0c)) && (n9_do_log > 1))
        n9_log("N9: BITBLT pattern %i style %02X src %i,%i dst %i,%i %ix%i\n", apat, style, sx, sy, dx, dy, w, h);

    if (!(style & 0x0d) && !apat && ((uint64_t) w * h <= 0x1000000)) {
        /* A copy from the frame buffer: the whole source is read before
           anything is written. Number Nine's Win9x drivers move the tray
           clock with an overlapping left-to-right copy (XY3 0, the source
           18 pixels left of the destination), which the chip's source
           cache gets right; pixel by pixel it smeared the clock's digits
           ("16:34" became "1E 34"). */
        uint32_t *buf = malloc((size_t) w * h * sizeof(uint32_t));

        if (buf) {
            for (int j = 0; j < h; j++)
                for (int i = 0; i < w; i++)
                    buf[j * w + i] = n9_de_src_pixel(n9, sx + i * xs, sy + j * ys, bpp);
            for (int j = 0; j < h; j++)
                for (int i = 0; i < w; i++)
                    n9_de_pixel(n9, dx + i * xs, dy + j * ys, buf[j * w + i], bpp);
            free(buf);
            return;
        }
    }

    for (int j = 0; j < h; j++) {
        int y  = dy + j * ys;
        int yy = sy + j * ys;

        for (int i = 0; i < w; i++) {
            int      x  = dx + i * xs;
            int      xx = sx + i * xs;
            uint32_t src;

            if (style & 0x01)
                src = fore;
            else if (style & 0x0c) {
                /* Packed stipple from the frame buffer: one bit per pixel,
                   least significant first, from SORG + XY0 (y rows at the
                   source pitch, x in bits); its rows follow one another,
                   each padded to a byte (style bits 3:2 = 3) or a dword (2).
                   An 8x8 or 32x32 area pattern (1 or 4 bytes a row) is
                   locked to the screen. Number Nine's driver keeps glyphs
                   and brushes so. */
                int      size  = apat ? ((apat == 1) ? 8 : 32) : 0;
                int      row   = size ? (y & (size - 1)) : j;
                int      col   = size ? (x & (size - 1)) : i;
                uint32_t rowb  = size ? (size >> 3) : (((style & 0x0c) == 0x0c) ? ((w + 7) >> 3) : (((w + 31) >> 5) << 2));
                /* An area pattern starts at its row's first byte (XY0's x
                   seen only in multiples of 8 so far: taken as a screen
                   alignment, not a bit offset). */
                /* Beige: the Series 2 takes XY0's x in pixels of the buffer's
                   depth, the stipple starting at byte x * bpp (inferred: I2.DRV
                   puts each glyph at a byte offset of its 16 bpp cache row and
                   gives XY0 that offset >> 1). */
                int      pxs   = !size && (n9->type == N9_I128_2);
                uint32_t bitn  = ((size || pxs) ? 0 : (sx & 7)) + col;
                uint32_t a     = n9->dregs[DE_SORG >> 2] + (uint32_t) sy * (n9->dregs[DE_SPTCH >> 2] & 0xffff) +
                             (size ? 0 : (pxs ? (uint32_t) sx * bpp : (uint32_t) (sx >> 3))) + row * rowb + (bitn >> 3);
                int      bit;

                if (((n9->dregs[DE_BUF_CTRL >> 2] >> 8) & 3) == 3) {
                    /* From the 2D cache (SEN 3), loaded through the XY window
                       while no transfer runs: XY0's x is a byte offset, the
                       rows packed one after another, bits as CMD_HDF has them
                       (the Series 3 driver sends glyphs MSB first with the bit
                       swap; it falls back to this once DirectDraw took its
                       glyph cache in video memory). */
                    uint8_t b = n9->cache2d[(sx + row * rowb + (col >> 3)) & 0xfff];

                    if (n9->dregs[DE_CMD_HDF >> 2] & 1)
                        b = n9_rev8[b];
                    bit = (b >> (col & 7)) & 1;
                } else
                    bit = (n9->svga.vram[a & n9->vram_mask] >> (bitn & 7)) & 1;

                if (!bit && (style & 0x02))
                    continue;
                src = bit ? fore : back;
            } else if (apat) {
                int size = (apat == 1) ? 8 : 32;

                /* Beige: colour area pattern: a size x size tile at XY0 in
                   the source, its rows at the source pitch (row n at line
                   sy + n), locked to the screen (inferred: the Windows 3.1
                   I128.DRV 2.32 keeps its 8 bpp brushes so, each row
                   repeated across 16 bytes, at x 0, 16, 32... of line 6545;
                   read as packed rows only lines 2-3 of the desktop's
                   dithered brush came out). */
                uint32_t a = n9->dregs[DE_SORG >> 2] + (uint32_t) (sy + (y & (size - 1))) * (n9->dregs[DE_SPTCH >> 2] & 0xffff) +
                             (uint32_t) (sx + (x & (size - 1))) * bpp;

                src = n9_px_read(n9, a, bpp);
            } else
                src = n9_de_src_pixel(n9, xx, yy, bpp);

            n9_de_pixel(n9, x, y, src, bpp);
        }
    }
}

static int
n9_line_pattern_bit(n9_t *n9)
{
    uint32_t pctrl = n9->dregs[DE_PCTRL >> 2];
    int      plen  = pctrl & 0x1f;
    int      pscl  = ((pctrl >> 5) & 7) + 1;
    int      sptr  = (pctrl >> 8) & 0x1f;
    int      bit;

    if (!plen)
        plen = 32;
    bit = ((n9->pat_ptr / pscl) + sptr) % plen;
    n9->pat_ptr++;
    return (n9->dregs[DE_LPAT >> 2] >> bit) & 1;
}

static void
n9_line(n9_t *n9, int x0, int y0, int x1, int y1)
{
    int      bpp   = n9_de_bpp(n9);
    int      style = n9->dregs[DE_CMD_STY >> 2];
    int      nlst  = !!(n9->dregs[DE_CMD_PAT >> 2] & 0x04);
    uint32_t fore  = n9->dregs[DE_FORE >> 2];
    uint32_t back  = n9->dregs[DE_BACK >> 2];
    int      adx   = abs(x1 - x0);
    int      ady   = abs(y1 - y0);
    int      sx    = (x1 >= x0) ? 1 : -1;
    int      sy    = (y1 >= y0) ? 1 : -1;
    int      n     = ((adx > ady) ? adx : ady) + 1;
    int      x     = x0;
    int      y     = y0;
    int      err;

    if (n9->dregs[DE_CMD_PAT >> 2] & 0x08)
        n9->pat_ptr = 0;
    if (nlst)
        n--;

    if (adx >= ady) {
        err = (2 * ady) - adx - ((sx < 0) ? 0 : 1);
        for (int i = 0; i < n; i++) {
            if (style & 0x01)
                n9_de_pixel(n9, x, y, fore, bpp);
            else if (n9_line_pattern_bit(n9))
                n9_de_pixel(n9, x, y, fore, bpp);
            else if (!(style & 0x02))
                n9_de_pixel(n9, x, y, back, bpp);
            if (err >= 0) {
                y += sy;
                err -= 2 * adx;
            }
            err += 2 * ady;
            x += sx;
        }
    } else {
        err = (2 * adx) - ady - ((sy < 0) ? 0 : 1);
        for (int i = 0; i < n; i++) {
            if (style & 0x01)
                n9_de_pixel(n9, x, y, fore, bpp);
            else if (n9_line_pattern_bit(n9))
                n9_de_pixel(n9, x, y, fore, bpp);
            else if (!(style & 0x02))
                n9_de_pixel(n9, x, y, back, bpp);
            if (err >= 0) {
                x += sx;
                err -= 2 * ady;
            }
            err += 2 * adx;
            y += sy;
        }
    }

    n9->line_last_x = x1;
    n9->line_last_y = y1;
}

static void
n9_xfer_start(n9_t *n9, int read)
{
    uint32_t xy1 = n9->dregs[DE_XY1 >> 2];
    uint32_t xy2 = n9->dregs[DE_XY2 >> 2];
    int      sty = n9->dregs[DE_CMD_STY >> 2];

    n9->xfer.active  = 1;
    n9->xfer.read    = read;
    n9->xfer.x       = (int16_t) (xy1 >> 16);
    n9->xfer.y       = (int16_t) (xy1 & 0xffff);
    n9->xfer.w       = (int16_t) (xy2 >> 16);
    n9->xfer.h       = (int16_t) (xy2 & 0xffff);
    n9->xfer.cx      = 0;
    n9->xfer.cy      = 0;
    n9->xfer.offset  = n9->dregs[DE_XY0 >> 2] & 0x1f;
    n9->xfer.first   = 1;
    n9->xfer.stipple = !read && (sty & 0x0c);
    n9->xfer.pad8    = ((sty & 0x0c) == 0x0c);

    if ((n9->xfer.w <= 0) || (n9->xfer.h <= 0))
        n9->xfer.active = 0;

    n9_log("N9: %cXFER %i,%i %ix%i off %i style %02X hdf %X rop %X bpp %i\n", read ? 'R' : 'W',
           n9->xfer.x, n9->xfer.y, n9->xfer.w, n9->xfer.h, n9->xfer.offset, sty,
           n9->dregs[DE_CMD_HDF >> 2], n9->dregs[DE_CMD_ROP >> 2], n9_de_bpp(n9));
}

static void
n9_xfer_next_line(n9_t *n9)
{
    n9->xfer.cx    = 0;
    n9->xfer.first = 1;
    if (++n9->xfer.cy >= n9->xfer.h) {
        n9->xfer.active = 0;
        n9->dregs[DE_INTP >> 2] |= 1;
        n9_update_irq(n9);
    }
}

static uint32_t
n9_hdf_swap(n9_t *n9, uint32_t val)
{
    uint32_t hdf = n9->dregs[DE_CMD_HDF >> 2];

    if (hdf & 4)
        val = (val >> 16) | (val << 16);
    if (hdf & 2)
        val = ((val >> 8) & 0x00ff00ff) | ((val << 8) & 0xff00ff00);
    if (hdf & 1) {
        val = ((val >> 1) & 0x55555555) | ((val << 1) & 0xaaaaaaaa);
        val = ((val >> 2) & 0x33333333) | ((val << 2) & 0xcccccccc);
        val = ((val >> 4) & 0x0f0f0f0f) | ((val << 4) & 0xf0f0f0f0);
    }
    return val;
}

/* One dword of host data for a write transfer. */
static void
n9_xfer_write(n9_t *n9, uint32_t val)
{
    int bpp = n9_de_bpp(n9);

    if (!n9->xfer.active || n9->xfer.read)
        return;

    val = n9_hdf_swap(n9, val);

    if (n9->xfer.stipple) {
        uint32_t fore = n9->dregs[DE_FORE >> 2];
        uint32_t back = n9->dregs[DE_BACK >> 2];
        int      trn  = n9->dregs[DE_CMD_STY >> 2] & 0x02;
        int      b    = n9->xfer.first ? n9->xfer.offset : 0;

        n9->xfer.first = 0;
        for (; (b < 32) && n9->xfer.active; b++) {
            /* Bits go out least significant first (after CMD_HDF). */
            int bit = (val >> b) & 1;

            if (bit)
                n9_de_pixel(n9, n9->xfer.x + n9->xfer.cx, n9->xfer.y + n9->xfer.cy, fore, bpp);
            else if (!trn)
                n9_de_pixel(n9, n9->xfer.x + n9->xfer.cx, n9->xfer.y + n9->xfer.cy, back, bpp);

            if (++n9->xfer.cx >= n9->xfer.w) {
                n9_xfer_next_line(n9);
                if (!n9->xfer.pad8)
                    break;
                /* Byte-padded lines: the next line starts at the next byte. */
                b = (b | 7);
            }
        }
        return;
    }

    {
        int b = n9->xfer.first ? (n9->xfer.offset & 3) : 0;

        n9->xfer.first = 0;
        for (; b < 4; b += bpp) {
            uint32_t px = (bpp == 1) ? ((val >> (b * 8)) & 0xff) : ((bpp == 2) ? ((val >> (b * 8)) & 0xffff) : val);

            n9_de_pixel(n9, n9->xfer.x + n9->xfer.cx, n9->xfer.y + n9->xfer.cy, px, bpp);
            if (++n9->xfer.cx >= n9->xfer.w) {
                n9_xfer_next_line(n9);
                break;
            }
        }
    }
}

static uint32_t
n9_xfer_read(n9_t *n9)
{
    int      bpp = n9_de_bpp(n9);
    uint32_t ret = 0;
    int      b;

    if (!n9->xfer.active || !n9->xfer.read)
        return 0xffffffff;

    b              = n9->xfer.first ? (n9->xfer.offset & 3) : 0;
    n9->xfer.first = 0;
    for (; b < 4; b += bpp) {
        uint32_t px = n9_de_src_pixel(n9, n9->xfer.x + n9->xfer.cx, n9->xfer.y + n9->xfer.cy, bpp);

        ret |= px << (b * 8);
        if (++n9->xfer.cx >= n9->xfer.w) {
            n9_xfer_next_line(n9);
            break;
        }
    }
    return n9_hdf_swap(n9, ret);
}

/* ------------------------------------------------------------------------ */
/* 3D engine: TRIAN_3D and LINE_3D with full setup (        */
/* appendix A.10-A.11, section 5.8.29-5.8.49, chapter 6.6-6.7).             */
/* ------------------------------------------------------------------------ */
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

typedef struct n9_vtx_t {
    float x, y, z, w, u, v;
    float c[4]; /* a r g b, 0-255 */
    float s[4]; /* f r g b (specular, fog factor in [0]) */
} n9_vtx_t;

static inline float
n9_f(uint32_t v)
{
    float f;

    memcpy(&f, &v, 4);
    return f;
}

static inline uint32_t
n9_dreg(n9_t *n9, uint32_t off)
{
    return n9->dregs[off >> 2];
}

static void
n9_3d_vtx(n9_t *n9, int cp, n9_vtx_t *v)
{
    uint32_t c = n9_dreg(n9, DE_CP0 + (cp + 4) * 4);
    uint32_t s = n9_dreg(n9, DE_CP0 + (cp + 5) * 4);

    v->x = n9_f(n9_dreg(n9, DE_CP0 + cp * 4));
    v->y = n9_f(n9_dreg(n9, DE_CP0 + (cp + 1) * 4));
    v->z = n9_f(n9_dreg(n9, DE_CP0 + (cp + 2) * 4));
    v->w = n9_f(n9_dreg(n9, DE_CP0 + (cp + 3) * 4));
    v->u = n9_f(n9_dreg(n9, DE_CP0 + (cp + 6) * 4));
    v->v = n9_f(n9_dreg(n9, DE_CP0 + (cp + 7) * 4));
    for (int i = 0; i < 4; i++) {
        v->c[i] = (float) ((c >> (24 - i * 8)) & 0xff);
        v->s[i] = (float) ((s >> (24 - i * 8)) & 0xff);
    }
}

static uint32_t n9_expand_calc(int fmt, uint32_t t);

/* 16-bit formats through tables (1555, 565, 4444, 8332), built once. */
static uint32_t *n9_expand_lut[5];

/* Expands a texel of the given TSIZE format (or a palette entry of a
   palettized one's) to ARGB 8888. */
static inline uint32_t
n9_expand(int fmt, uint32_t t)
{
    if ((fmt == 3) || (fmt > 4))
        return t;
    if (!n9_expand_lut[fmt]) {
        uint32_t *l = malloc(65536 * sizeof(uint32_t));

        if (!l)
            return n9_expand_calc(fmt, t);
        for (uint32_t i = 0; i < 65536; i++)
            l[i] = n9_expand_calc(fmt, i);
        n9_expand_lut[fmt] = l;
    }
    return n9_expand_lut[fmt][t & 0xffff];
}

static uint32_t
n9_expand_calc(int fmt, uint32_t t)
{
    uint32_t a = 0xff, r, g, b;

    switch (fmt) {
        case 0: /* 1555 */
            a = (t & 0x8000) ? 0xff : 0;
            r = (t >> 10) & 0x1f;
            g = (t >> 5) & 0x1f;
            b = t & 0x1f;
            r = (r << 3) | (r >> 2);
            g = (g << 3) | (g >> 2);
            b = (b << 3) | (b >> 2);
            break;
        case 1: /* 0565 */
            r = (t >> 11) & 0x1f;
            g = (t >> 5) & 0x3f;
            b = t & 0x1f;
            r = (r << 3) | (r >> 2);
            g = (g << 2) | (g >> 4);
            b = (b << 3) | (b >> 2);
            break;
        case 2: /* 4444 */
            a = ((t >> 12) & 0xf) * 0x11;
            r = ((t >> 8) & 0xf) * 0x11;
            g = ((t >> 4) & 0xf) * 0x11;
            b = (t & 0xf) * 0x11;
            break;
        case 4: /* 8332 */
            a = (t >> 8) & 0xff;
            r = ((t >> 5) & 7) * 0x24 + (((t >> 5) & 7) >> 1);
            g = ((t >> 2) & 7) * 0x24 + (((t >> 2) & 7) >> 1);
            b = (t & 3) * 0x55;
            break;
        default: /* 8888 */
            return t;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/* Bits per texel and the format of the texel or of its palette entry
   (0 1555, 1 565, 2 4444, 3 8888, 4 8332); pal: palettized. */
static int
n9_tex_format(int tsize, int *bits, int *pfmt, int *pal)
{
    *pal = 1;
    switch (tsize) {
        case 0x00: case 0x01: case 0x02: case 0x03: *bits = 1; *pfmt = tsize; return 1;
        case 0x18: *bits = 1; *pfmt = 4; return 1;
        case 0x04: case 0x05: case 0x06: case 0x07: *bits = 2; *pfmt = tsize - 4; return 1;
        case 0x19: *bits = 2; *pfmt = 4; return 1;
        case 0x08: case 0x09: case 0x0a: case 0x0b: *bits = 4; *pfmt = tsize - 8; return 1;
        case 0x0e: *bits = 4; *pfmt = 4; return 1;
        case 0x1a: *bits = 8; *pfmt = 0; return 1;
        case 0x0f: *bits = 8; *pfmt = 1; return 1;
        case 0x1c: *bits = 8; *pfmt = 2; return 1;
        case 0x1d: case 0x3e: case 0x3f: *bits = 8; *pfmt = 3; return 1;
        case 0x1e: *bits = 8; *pfmt = 4; return 1;
        default: break;
    }
    *pal = 0;
    switch (tsize) {
        case 0x0c: *bits = 8; *pfmt = 0x0c; return 1;  /* 1232 */
        case 0x0d: *bits = 8; *pfmt = 0x0d; return 1;  /* 0332 / index */
        case 0x10: *bits = 16; *pfmt = 2; return 1;
        case 0x11: *bits = 16; *pfmt = 0; return 1;
        case 0x12: *bits = 16; *pfmt = 1; return 1;
        case 0x13: *bits = 16; *pfmt = 4; return 1;
        case 0x14: *bits = 32; *pfmt = 3; return 1;
        case 0x20: case 0x21: *bits = (tsize & 1) ? 8 : 4; *pfmt = 0x20; return 1; /* alpha */
        case 0x24: case 0x25: *bits = (tsize & 1) ? 8 : 4; *pfmt = 0x24; return 1; /* luminance */
        case 0x28: *bits = 8; *pfmt = 0x28; return 1;
        case 0x29: *bits = 8; *pfmt = 0x29; return 1;
        case 0x2a: *bits = 16; *pfmt = 0x2a; return 1;
        case 0x2c: case 0x2d: *bits = (tsize & 1) ? 8 : 4; *pfmt = 0x2c; return 1; /* intensity */
        case 0x30: *bits = 8; *pfmt = 0x30; return 1;
        default: break;
    }
    return 0;
}

typedef struct n9_tex_t {
    int      on;
    int      bits;
    int      fmt;
    int      pal;
    int      tsize;
    int      lods;
    int      lw2; /* log2 of LOD0 width/height */
    int      lh2;
    uint32_t org[10];
    uint32_t pitch[10];
    uint32_t palette[256];
    uint32_t border;
    int      clamp_u;
    int      clamp_v;
    int      border_sel;
    int      near_mag;
    int      near_min;
    int      mirror_u;
    int      mirror_v;
    int      key_on;
    int      key_out;
    uint32_t key_lo;
    uint32_t key_hi;
} n9_tex_t;

static uint32_t n9_texel(n9_t *n9, n9_tex_t *t, int lod, int u, int v, int *keyed);

/* BEIGE_N9_TEXDUMP=<dir>: each new texture's LOD0 as <dir>/n9tex_NNN_<org>_<fmt>.ppm and its
   alpha as .pgm, decoded as the 3D engine reads it. */
static void
n9_tex_dump(n9_t *n9, n9_tex_t *t, uint32_t tc)
{
    static int  n;
    const char *dir = getenv("BEIGE_N9_TEXDUMP");
    char        fn[1024];
    int         w = 1 << t->lw2, h = 1 << t->lh2;
    FILE       *f, *fa;

    if (!dir || (n >= 400))
        return;
    snprintf(fn, sizeof(fn), "%s/n9tex_%03i_%06X_%02X_%08X.ppm", dir, n, t->org[0], t->tsize, tc);
    f = fopen(fn, "wb");
    fn[strlen(fn) - 3] = 'p';
    fn[strlen(fn) - 2] = 'g';
    fa = fopen(fn, "wb");
    n++;
    if (f && fa) {
        fprintf(f, "P6\n%i %i\n255\n", w, h);
        fprintf(fa, "P5\n%i %i\n255\n", w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint32_t c = n9_texel(n9, t, 0, x, y, NULL);

                fputc((c >> 16) & 0xff, f);
                fputc((c >> 8) & 0xff, f);
                fputc(c & 0xff, f);
                fputc(c >> 24, fa);
            }
    }
    if (f)
        fclose(f);
    if (fa)
        fclose(fa);
}

static void
n9_3d_tex_setup(n9_t *n9, n9_tex_t *t)
{
    uint32_t tc  = n9_dreg(n9, DE_TEXCNTRL);
    uint32_t c3d = n9_dreg(n9, DE_3DCNTRL);
    uint32_t tptch;
    int      maxlod;
    int      dump = 0;

    t->on = tc & 1;
    if (!t->on)
        return;
    t->tsize = (tc >> 24) & 0x3f;
    if (!n9_tex_format(t->tsize, &t->bits, &t->fmt, &t->pal)) {
        n9_log("N9: 3D texture format %02X not known\n", t->tsize);
        t->bits = 16;
        t->fmt  = 1;
        t->pal  = 0;
    }
    t->lw2 = (tc >> 16) & 0x0f;
    t->lh2 = (tc >> 20) & 0x0f;
    if (t->lw2 > 9)
        t->lw2 = 9;
    if (t->lh2 > 9)
        t->lh2 = 9;
    maxlod  = (n9->type == N9_T2R4) ? 10 : 5;
    t->lods = (tc & 2) ? (((tc >> 12) & 0x0f) + 1) : 1;
    if (t->lods > maxlod)
        t->lods = maxlod;
    if (n9->type == N9_T2R4) {
        t->clamp_u    = !!(tc & 0x100);
        t->clamp_v    = !!(tc & 0x200);
        t->border_sel = !!(tc & 0x80);
        t->near_mag   = !!(tc & 0x04);
        t->near_min   = !!(tc & 0x10);
    } else {
        /* Series 3: one nearest bit (4), mirror in x/y (10/11), number of
           mipmaps 15:13, format 28:24, no clamp. */
        t->near_mag = t->near_min = !!(tc & 0x10);
        t->mirror_u = !!(tc & 0x400);
        t->mirror_v = !!(tc & 0x800);
        t->tsize    = (tc >> 24) & 0x1f;
        n9_tex_format(t->tsize, &t->bits, &t->fmt, &t->pal);
        t->lods     = (tc & 2) ? (((tc >> 13) & 7) + 1) : 1;
        if (t->lods > maxlod)
            t->lods = maxlod;
    }
    /* Texture pitch: TPTCH (38h) on the Series 4; the Series 3 has no TPTCH
       (38h reserved) and REV3DD32.DLL loads the pitch into SPTCH (40h) beside
       LOD0_ORG, each LOD's origin into 104h + 4n. There every level has
       that pitch: the driver lays a mipmap chain out in two dimensions, LOD1
       right of LOD0, LOD2 under LOD1 and so on (128x128 at 16 bpp: pitch 180h,
       LOD1 at +100h, LOD2 at +6000h). On the Series 4 each level has half the
       previous pitch (16-byte aligned). Zero: rows packed. */
    tptch = n9_dreg(n9, (n9->type == N9_T2R4) ? DE_TPTCH : DE_SPTCH) & 0xffff;
    for (int i = 0; i < t->lods; i++) {
        uint32_t p = tptch;
        int      w = t->lw2 - i;

        if (!p)
            p = ((((w < 0) ? 1 : (1 << w)) * t->bits) >> 3);
        else if (n9->type == N9_T2R4)
            p >>= i;
        p = (p + 15) & ~15;
        t->org[i]   = n9_dreg(n9, ((n9->type == N9_T2R4) ? DE_LOD0_T2R4 : DE_LOD0_T2R) + i * 4) & 0x1fffff0;
        t->pitch[i] = (p < 16) ? 16 : p;
    }
    if (tptch)
        t->pitch[0] = tptch;
    if (n9_do_log) {
        /* Each texture set-up once (by control word and origin). */
        static uint32_t seen[512][2];
        static int      nseen;
        int             found = 0;

        for (int i = 0; i < nseen; i++)
            if ((seen[i][0] == tc) && (seen[i][1] == t->org[0]))
                found = 1;
        if (!found && (nseen < 512)) {
            seen[nseen][0]   = tc;
            seen[nseen++][1] = t->org[0];
            n9_log("N9: texture tc %08X fmt %02X %ibpp %ix%i lods %i tptch %04X org %06X %06X %06X pitch %i %i\n", tc,
                   t->tsize, t->bits, 1 << t->lw2, 1 << t->lh2, t->lods, tptch, t->org[0], t->org[1],
                   t->org[2], t->pitch[0], t->pitch[1]);
            dump = 1;
        }
    }
    t->border     = n9_dreg(n9, DE_TBORD);
    t->key_on     = !!(c3d & 0x8000);
    t->key_out    = !!(c3d & 0x4000);
    if (n9->type != N9_T2R4) {
        /* Series 3: 15:14 01 inclusive, 10 exclusive (the Series 4: 15 enable,
           14 exclusive). */
        t->key_on  = (((c3d >> 14) & 3) == 1) || (((c3d >> 14) & 3) == 2);
        t->key_out = ((c3d >> 14) & 3) == 2;
    }
    t->key_lo     = n9_dreg(n9, DE_KEY3D_LO) & 0xffffff;
    t->key_hi     = n9_dreg(n9, DE_KEY3D_HI) & 0xffffff;
    if (t->pal) {
        uint32_t po  = n9_dreg(n9, DE_TPAL_ORG) & 0x1fffff0;
        int      n   = 1 << t->bits;
        int      esz = (t->fmt == 3) ? 4 : 2;

        for (int i = 0; i < n; i++)
            t->palette[i] = n9_expand(t->fmt, n9_px_read(n9, po + i * esz, esz));
    }
    if (dump)
        n9_tex_dump(n9, t, tc);
}

/* One texel, ARGB 8888; *keyed set when it falls in the 3D key range. */
static uint32_t
n9_texel(n9_t *n9, n9_tex_t *t, int lod, int u, int v, int *keyed)
{
    int      w = 1 << ((t->lw2 > lod) ? (t->lw2 - lod) : 0);
    int      h = 1 << ((t->lh2 > lod) ? (t->lh2 - lod) : 0);
    uint32_t addr;
    uint32_t raw;
    uint32_t c;

    if (t->mirror_u && (u & w))
        u = ~u;
    if (t->mirror_v && (v & h))
        v = ~v;
    if ((u < 0) || (u >= w)) {
        if (t->clamp_u) {
            if (t->border_sel)
                return t->border;
            u = (u < 0) ? 0 : (w - 1);
        } else
            u &= w - 1;
    }
    if ((v < 0) || (v >= h)) {
        if (t->clamp_v) {
            if (t->border_sel)
                return t->border;
            v = (v < 0) ? 0 : (h - 1);
        } else
            v &= h - 1;
    }

    addr = t->org[lod] + (uint32_t) v * t->pitch[lod];
    if (t->bits < 8) {
        uint8_t b = n9->svga.vram[(addr + ((u * t->bits) >> 3)) & n9->vram_mask];

        raw = (b >> ((u * t->bits) & 7)) & ((1 << t->bits) - 1);
    } else
        raw = n9_px_read(n9, addr + u * (t->bits >> 3), t->bits >> 3);

    if (t->pal)
        c = t->palette[raw & 0xff];
    else {
        switch (t->fmt) {
            case 0x0c: /* 1232 */
                c = (((raw & 0x80) ? 0xff : 0) << 24) | ((((raw >> 5) & 3) * 0x55) << 16) |
                    ((((raw >> 2) & 7) * 0x24) << 8) | ((raw & 3) * 0x55);
                break;
            case 0x0d: /* 0332 */
                c = 0xff000000 | ((((raw >> 5) & 7) * 0x24) << 16) | ((((raw >> 2) & 7) * 0x24) << 8) | ((raw & 3) * 0x55);
                break;
            case 0x20: /* alpha */
                c = ((t->bits == 4) ? raw * 0x11 : raw) << 24 | 0xffffff;
                break;
            case 0x24: { /* luminance */
                uint32_t l = (t->bits == 4) ? raw * 0x11 : raw;

                c = 0xff000000 | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x28: { /* L4A4 */
                uint32_t l = (raw & 0xf) * 0x11;

                c = (((raw >> 4) * 0x11) << 24) | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x29: { /* L6A2 */
                uint32_t l = ((raw & 0x3f) << 2) | ((raw & 0x3f) >> 4);

                c = (((raw >> 6) * 0x55) << 24) | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x2a: { /* L8A8 */
                uint32_t l = raw & 0xff;

                c = ((raw >> 8) << 24) | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x2c: { /* intensity */
                uint32_t l = (t->bits == 4) ? raw * 0x11 : raw;

                c = (l << 24) | (l << 16) | (l << 8) | l;
                break;
            }
            case 0x30: /* RGBA2 */
                c = ((((raw >> 6) & 3) * 0x55) << 24) | ((((raw >> 4) & 3) * 0x55) << 16) |
                    ((((raw >> 2) & 3) * 0x55) << 8) | ((raw & 3) * 0x55);
                break;
            default:
                c = n9_expand(t->fmt, raw);
                break;
        }
    }

    if (t->key_on && keyed) {
        int in = ((((c >> 16) & 0xff) >= ((t->key_lo >> 16) & 0xff)) && (((c >> 16) & 0xff) <= ((t->key_hi >> 16) & 0xff)) &&
                  (((c >> 8) & 0xff) >= ((t->key_lo >> 8) & 0xff)) && (((c >> 8) & 0xff) <= ((t->key_hi >> 8) & 0xff)) &&
                  ((c & 0xff) >= (t->key_lo & 0xff)) && ((c & 0xff) <= (t->key_hi & 0xff)));

        if (t->key_out ? !in : in)
            *keyed = 1;
    }
    return c;
}

static inline uint32_t
n9_lerp_argb(uint32_t a, uint32_t b, int f) /* f 0-256 */
{
    uint32_t r = 0;

    for (int s = 0; s < 32; s += 8) {
        int ca = (a >> s) & 0xff;
        int cb = (b >> s) & 0xff;

        r |= (uint32_t) ((ca + (((cb - ca) * f) >> 8)) & 0xff) << s;
    }
    return r;
}

/* Samples at texel coordinates (u, v) of LOD lod (texel centres at .5 when
   RSC says so). */
static uint32_t
n9_tex_sample(n9_t *n9, n9_tex_t *t, int lod, float u, float v, int nearest, int rsc, int *keyed)
{
    float scale = 1.0f / (float) (1 << lod);
    int   iu;
    int   iv;

    u *= scale;
    v *= scale;
    if (nearest) {
        iu = (int) floorf(u + (rsc ? 0.0f : 0.5f));
        iv = (int) floorf(v + (rsc ? 0.0f : 0.5f));
        return n9_texel(n9, t, lod, iu, iv, keyed);
    } else {
        float    fu = u - (rsc ? 0.5f : 0.0f);
        float    fv = v - (rsc ? 0.5f : 0.0f);
        int      x0 = (int) floorf(fu);
        int      y0 = (int) floorf(fv);
        int      ffu = (int) ((fu - (float) x0) * 256.0f);
        int      ffv = (int) ((fv - (float) y0) * 256.0f);
        int      k   = 0;
        uint32_t t00;
        uint32_t t10;
        uint32_t t01;
        uint32_t t11;

        /* 3D keying acts on the nearest texel, before filtering. */
        if (t->key_on && keyed) {
            n9_texel(n9, t, lod, x0 + (ffu >= 128), y0 + (ffv >= 128), &k);
            if (k)
                *keyed = 1;
        }
        if ((t->bits == 16) && !t->pal && (t->fmt <= 4) && (x0 >= 0) && (y0 >= 0) &&
            ((x0 + 1) < (1 << ((t->lw2 > lod) ? (t->lw2 - lod) : 0))) &&
            ((y0 + 1) < (1 << ((t->lh2 > lod) ? (t->lh2 - lod) : 0)))) {
            /* The 2x2 block inside the map, 16-bit texels: what n9_texel()
               would read (no wrap, clamp or mirror applies there). */
            uint32_t a0 = t->org[lod] + (uint32_t) y0 * t->pitch[lod] + (uint32_t) x0 * 2;
            uint32_t a1 = a0 + t->pitch[lod];

            t00 = n9_expand(t->fmt, n9_px_read(n9, a0, 2));
            t10 = n9_expand(t->fmt, n9_px_read(n9, a0 + 2, 2));
            t01 = n9_expand(t->fmt, n9_px_read(n9, a1, 2));
            t11 = n9_expand(t->fmt, n9_px_read(n9, a1 + 2, 2));
        } else {
            t00 = n9_texel(n9, t, lod, x0, y0, NULL);
            t10 = n9_texel(n9, t, lod, x0 + 1, y0, NULL);
            t01 = n9_texel(n9, t, lod, x0, y0 + 1, NULL);
            t11 = n9_texel(n9, t, lod, x0 + 1, y0 + 1, NULL);
        }
        return n9_lerp_argb(n9_lerp_argb(t00, t10, ffu), n9_lerp_argb(t01, t11, ffu), ffv);
    }
}

static inline int
n9_cmp(int op, uint32_t a, uint32_t b)
{
    switch (op & 7) {
        case 0: return 0;
        case 1: return 1;
        case 2: return a < b;
        case 3: return a <= b;
        case 4: return a == b;
        case 5: return a >= b;
        case 6: return a > b;
        default: return a != b;
    }
}

static inline uint32_t
n9_pack(uint32_t argb, int dsize)
{
    switch (dsize) {
        case 0: /* 332 */
            return ((argb >> 16) & 0xe0) | ((argb >> 11) & 0x1c) | ((argb >> 6) & 3);
        case 1: /* 1555 */
            return ((argb >> 16) & 0x8000) | ((argb >> 9) & 0x7c00) | ((argb >> 6) & 0x3e0) | ((argb >> 3) & 0x1f);
        case 3: /* 565 */
            return ((argb >> 8) & 0xf800) | ((argb >> 5) & 0x7e0) | ((argb >> 3) & 0x1f);
        default:
            return argb;
    }
}

/* 3D_CNTRL DOP (bit 16): an 8x8 ordered dither before a 332/1555/565 store
   (inferred: the matrix is the usual Bayer one). The value
   added is the threshold scaled to each channel's dropped bits. */
static const uint8_t n9_bayer8[8][8] = {
    { 0, 32, 8, 40, 2, 34, 10, 42 }, { 48, 16, 56, 24, 50, 18, 58, 26 },
    { 12, 44, 4, 36, 14, 46, 6, 38 }, { 60, 28, 52, 20, 62, 30, 54, 22 },
    { 3, 35, 11, 43, 1, 33, 9, 41 }, { 51, 19, 59, 27, 49, 17, 57, 25 },
    { 15, 47, 7, 39, 13, 45, 5, 37 }, { 63, 31, 55, 23, 61, 29, 53, 21 }
};

static inline uint32_t
n9_dither(uint32_t argb, int dsize, int x, int y, int m)
{
    static const uint8_t drop[4][3] = { { 3, 3, 2 }, { 3, 3, 3 }, { 0, 0, 0 }, { 3, 2, 3 } };
    int t = n9_bayer8[y & m][x & m]; /* the 2x2/4x4 Bayer matrices are its corner, scaled */
    uint32_t o = argb & 0xff000000;

    if (dsize == 2)
        return argb;
    for (int i = 0; i < 3; i++) {
        int sh = 16 - i * 8;
        int v  = (int) ((argb >> sh) & 0xff);
        int d  = drop[dsize][i];

        v += t >> (6 - d);
        if (v > 255)
            v = 255;
        o |= (uint32_t) v << sh;
    }
    return o;
}

static inline uint32_t
n9_unpack(uint32_t p, int dsize)
{
    switch (dsize) {
        case 0:
            return 0xff000000 | ((((p >> 5) & 7) * 0x24) << 16) | ((((p >> 2) & 7) * 0x24) << 8) | ((p & 3) * 0x55);
        case 1:
            return n9_expand(0, p);
        case 3:
            return n9_expand(1, p);
        default:
            return p;
    }
}

static inline int
n9_blend_factor(int f, int src, int chan, uint32_t s, uint32_t d, int as, int ad)
{
    /* chan: 24 a, 16 r, 8 g, 0 b. Factors 0-255. */
    int sc = (s >> chan) & 0xff;
    int dc = (d >> chan) & 0xff;

    switch (f & 7) {
        case 0: return 0;
        case 1: return 255;
        case 2: return src ? dc : sc;
        case 3: return 255 - (src ? dc : sc);
        case 4: return as;
        case 5: return 255 - as;
        case 6: return ad;
        default: return 255 - ad;
    }
}

typedef struct n9_plane_t {
    float a, b, c; /* value = a * x + b * y + c */
} n9_plane_t;

static void
n9_plane(n9_plane_t *p, const n9_vtx_t *v0, const n9_vtx_t *v1, const n9_vtx_t *v2, float f0, float f1, float f2, float area)
{
    float dx1 = v1->x - v0->x, dy1 = v1->y - v0->y;
    float dx2 = v2->x - v0->x, dy2 = v2->y - v0->y;
    float d1 = f1 - f0, d2 = f2 - f0;

    p->a = (d1 * dy2 - d2 * dy1) / area;
    p->b = (d2 * dx1 - d1 * dx2) / area;
    p->c = f0 - p->a * v0->x - p->b * v0->y;
}

static inline float
n9_pl(const n9_plane_t *p, float x, float y)
{
    return p->a * x + p->b * y + p->c;
}

typedef struct n9_3d_t {
    n9_t    *n9;
    n9_tex_t tex;
    uint32_t c3d;
    uint32_t tc;
    uint32_t ac;
    int      dsize;
    int      bpp;
    int      zbytes;
    float    zscale;
    int      persp;
    int      uvs;
    uint32_t fore;
    uint32_t back;
    uint32_t fog;
    uint32_t alpha;
    int      rop;
    int      solid;
    int      dmask; /* ordered dither: 0 off, 1 2x2, 3 4x4, 7 8x8 */
    int      afog;  /* Series 3 AMSK: alpha fogged too */
    int      pat;   /* area pattern size (8, 32) or 0 */
    int      stpl;  /* stipple: the pattern is 1 bpp, a screen door */
    int      trnsp; /* stipple 0 bits leave the destination */
} n9_3d_t;

static void
n9_3d_init(n9_t *n9, n9_3d_t *s)
{
    s->n9    = n9;
    s->c3d   = n9_dreg(n9, DE_3DCNTRL);
    s->dmask = (s->c3d & 0x10000) ? 7 : 0;
    s->afog  = 0;
    if (n9->type != N9_T2R4) {
        /* Series 3 3D_CTRL where it differs:
           17:16 DOP, dither 0 off / 1 2x2 / 2 4x4 / 3 8x8 (the Series 4 has DOP
           16 and ABS, alpha blend select, at 17 -- REV3DD32 sets 30000h with
           D3D's dithering, which as ABS inverted every alpha-tested texel);
           21 reserved (SSC on the Series 4), 26 AMSK, alpha fogged (RSC on
           the Series 4); 15:14 3D keying, taken in n9_3d_tex_setup(). */
        static const int dm[4] = { 0, 1, 3, 7 };

        s->dmask = dm[(s->c3d >> 16) & 3];
        s->afog  = !!(s->c3d & 0x4000000);
        s->c3d &= ~(0x30000 | 0x200000 | 0x4000000);
        if (s->dmask)
            s->c3d |= 0x10000;
    }
    s->tc    = n9_dreg(n9, DE_TEXCNTRL);
    s->ac    = n9_dreg(n9, DE_ACNTRL);
    s->dsize = (n9_dreg(n9, DE_BUF_CTRL) >> 24) & 3;
    s->bpp   = n9_de_bpp(n9);
    s->zbytes = (s->bpp == 4) ? 4 : 2;
    s->zscale = (s->c3d & 0x40000000) ? ((s->zbytes == 4) ? 16777215.0f : 65535.0f) : 1.0f;
    s->persp = !!(s->tc & 0x40);
    s->uvs   = !!(s->tc & 0x80000000);
    s->fore  = n9_dreg(n9, DE_FORE);
    s->back  = n9_dreg(n9, DE_BACK);
    s->fog   = n9_dreg(n9, DE_FOG_COL);
    s->alpha = n9_dreg(n9, DE_ALPHA);
    s->rop   = n9_dreg(n9, DE_CMD_ROP) & 0x0f;
    s->solid = n9_dreg(n9, DE_CMD_STY) & 1;
    /* Area pattern and stipple in TRIAN_3D/LINE_3D: CMD PATRN APAT picks an 8x8 or 32x32 pattern at SORG,
       locked to the screen as for BITBLT; with STYLE STPL it is a 1 bpp
       stipple whose 0 bits leave the destination (TRNSP) or draw BACK, else
       a colour tile that takes the place of the shaded colour. The pattern's
       layout is the 2D engine's (n9_bitblt); no driver was seen using it in
       3D, so this is untried by software. */
    {
        int apat = n9_dreg(n9, DE_CMD_PAT) & 3;
        int sty  = n9_dreg(n9, DE_CMD_STY);

        s->pat   = apat ? ((apat == 1) ? 8 : 32) : 0;
        s->stpl  = s->pat && (sty & 0x0c);
        s->trnsp = !!(sty & 0x02);
        if (s->solid)
            s->pat = s->stpl = 0;
    }
    memset(&s->tex, 0, sizeof(s->tex));
    n9_3d_tex_setup(n9, &s->tex);
}

/* Shades, tests and writes one pixel. col/spec ARGB/FRGB as floats 0-255;
   tex: texel already fetched (ARGB), or -1 (none); w_mlf: mipmap linear
   weight 0-256 for composite mode. */
static void
n9_3d_pixel(n9_3d_t *s, int x, int y, float z, const float *col, const float *spec, int have_tex, uint32_t texel, int comp_w)
{
    n9_t    *n9 = s->n9;
    uint32_t c3d = s->c3d;
    int      a, r, g, b;
    uint32_t addr;
    uint32_t dst;
    uint32_t res;
    uint32_t mask = n9_dreg(n9, DE_MASK);
    uint32_t pm   = (s->bpp == 1) ? 0xff : ((s->bpp == 2) ? 0xffff : 0xffffffff);

    if (n9_clipped(n9, x, y) || (x < 0) || (y < 0))
        return;

    if (s->pat) {
        uint32_t org = n9_dreg(n9, DE_SORG);
        int      px  = x & (s->pat - 1);
        int      py  = y & (s->pat - 1);

        if (s->stpl) {
            int bit = (n9->svga.vram[(org + (uint32_t) py * (s->pat >> 3) + (px >> 3)) & n9->vram_mask] >> (px & 7)) & 1;

            if (!bit) {
                if (s->trnsp)
                    return;
                /* Opaque stipple: BACK takes the place of the colour. */
                col      = NULL;
                have_tex = 0;
            }
        } else {
            uint32_t t = n9_px_read(n9, org + (uint32_t) (py * s->pat + px) * s->bpp, s->bpp);

            texel    = n9_unpack(t, s->dsize) | ((s->bpp == 4) ? 0 : 0xff000000);
            have_tex = 0;
            col      = NULL;
            a        = (texel >> 24) & 0xff;
            r        = (texel >> 16) & 0xff;
            g        = (texel >> 8) & 0xff;
            b        = texel & 0xff;
            goto shaded;
        }
    }

    /* Non-texel colour. */
    if (!col) {
        a = (s->back >> 24) & 0xff;
        r = (s->back >> 16) & 0xff;
        g = (s->back >> 8) & 0xff;
        b = s->back & 0xff;
    } else if (s->solid) {
        a = (s->fore >> 24) & 0xff;
        r = (s->fore >> 16) & 0xff;
        g = (s->fore >> 8) & 0xff;
        b = s->fore & 0xff;
    } else {
        a = (int) (col[0] + 0.5f);
        r = (int) (col[1] + 0.5f);
        g = (int) (col[2] + 0.5f);
        b = (int) (col[3] + 0.5f);
    }

    if (have_tex) {
        int ta = (texel >> 24) & 0xff;
        int tr = (texel >> 16) & 0xff;
        int tg = (texel >> 8) & 0xff;
        int tb = texel & 0xff;

        if (!(c3d & 0x80000)) { /* RSL 0: texture RGB */
            if (s->ac & 0x4000000) { /* decal alpha */
                r = (tr * ta + r * (255 - ta)) / 255;
                g = (tg * ta + g * (255 - ta)) / 255;
                b = (tb * ta + b * (255 - ta)) / 255;
            } else if (c3d & 0x40000) { /* texture blend (GL_BLEND) */
                uint32_t bc = n9_dreg(n9, DE_GLBLENDC);

                r = (r * (255 - tr) + (int) ((bc >> 16) & 0xff) * tr) / 255;
                g = (g * (255 - tg) + (int) ((bc >> 8) & 0xff) * tg) / 255;
                b = (b * (255 - tb) + (int) (bc & 0xff) * tb) / 255;
            } else if (s->tc & 0x20) { /* RGB modulation */
                r = r * tr / 255;
                g = g * tg / 255;
                b = b * tb / 255;
            } else {
                r = tr;
                g = tg;
                b = tb;
            }
        }
        if (!(s->ac & 0x1000000)) { /* ASL 0: texture alpha */
            if (c3d & 0x20000) /* alpha blend select */
                a = (a * (255 - ta) + (int) (n9_dreg(n9, DE_GLBLENDC) >> 24) * ta) / 255;
            else if (s->ac & 0x2000000) /* alpha modulation */
                a = a * ta / 255;
            else
                a = ta;
        }
    }

shaded:
    if (c3d & 0x2000000) { /* specular */
        r += (int) spec[1];
        g += (int) spec[2];
        b += (int) spec[3];
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
    }

    if (c3d & 0x8000000) {
        /* Fog, or with mipmap linear the texture composite weight. */
        int f;

        if (s->tc & 0x08)
            f = comp_w * 255 / 256;
        else
            f = (int) (spec[0] + 0.5f);
        if (f < 0) f = 0;
        if (f > 255) f = 255;
        r = (r * f + (int) ((s->fog >> 16) & 0xff) * (255 - f)) / 255;
        g = (g * f + (int) ((s->fog >> 8) & 0xff) * (255 - f)) / 255;
        b = (b * f + (int) (s->fog & 0xff) * (255 - f)) / 255;
        if (s->afog)
            a = (a * f + (int) (s->fog >> 24) * (255 - f)) / 255;
    }

    if (a < 0) a = 0;
    if (a > 255) a = 255;

    /* Alpha test. */
    if ((s->ac & 0x80000) && !n9_cmp((s->ac >> 16) & 7, a, (s->alpha >> 16) & 0xff))
        return;

    addr = n9_dreg(n9, DE_DORG) + (uint32_t) y * (n9_dreg(n9, DE_DPTCH) & 0xffff) + (uint32_t) x * s->bpp;

    /* Z. */
    if (c3d & 1) {
        uint32_t zaddr = (n9_dreg(n9, DE_ZORG) & 0x1fffff0) + (uint32_t) y * (n9_dreg(n9, DE_ZPTCH) & 0xffff) + (uint32_t) x * s->zbytes;
        float    zf    = z * s->zscale;
        uint32_t zmax  = (s->zbytes == 4) ? 0xffffff : 0xffff;
        uint32_t zi;
        uint32_t zold;

        if (zf < 0.0f)
            zf = 0.0f;
        zi = (zf >= (float) zmax) ? zmax : (uint32_t) zf;
        zold = n9_px_read(n9, zaddr, s->zbytes) & zmax;
        if (!n9_cmp((c3d >> 5) & 7, zi, zold))
            return;
        if (((c3d >> 8) & 7) && !n9_cmp((c3d >> 8) & 7, zi, n9_dreg(n9, DE_YON) & zmax))
            return;
        if (((c3d >> 11) & 7) && !n9_cmp((c3d >> 11) & 7, zi, n9_dreg(n9, DE_HITH) & zmax))
            return;
        if (!(c3d & 2))
            n9_px_write(n9, zaddr, (n9_px_read(n9, zaddr, s->zbytes) & ~zmax) | zi, s->zbytes);
    }

    dst = n9_px_read(n9, addr, s->bpp);
    res = ((uint32_t) a << 24) | ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) b;

    /* Blending. */
    if (s->ac & 0x400) {
        uint32_t d  = n9_unpack(dst, s->dsize);
        int      as = (s->ac & 0x100) ? (int) (s->alpha & 0xf8) : a;
        int      ad = (s->ac & 0x200) ? (int) ((s->alpha >> 8) & 0xf8) : (int) (d >> 24);
        uint32_t o  = 0;

        for (int ch = 0; ch < 32; ch += 8) {
            int sf = n9_blend_factor(s->ac & 0x0f, 1, ch, res, d, as, ad);
            int df = n9_blend_factor((s->ac >> 4) & 0x0f, 0, ch, res, d, as, ad);
            int v  = (((res >> ch) & 0xff) * sf + ((d >> ch) & 0xff) * df) / 255;

            if (v > 255)
                v = 255;
            o |= (uint32_t) v << ch;
        }
        res = o;
    }

    if ((c3d & 0x20000000) && have_tex && (s->bpp == 1))
        res = texel & 0xff; /* 8-bit index mode: the index straight to the DAC */
    else {
        if (c3d & 0x10000)
            res = n9_dither(res, s->dsize, x, y, s->dmask);
        res = n9_pack(res, s->dsize);
    }

    res = n9_rop(s->rop, res, dst);
    res = (dst & ~mask) | (res & mask);
    n9_px_write(n9, addr, res & pm, s->bpp);
}

static int
n9_3d_lod(n9_3d_t *s, float dudx, float dvdx, float dudy, float dvdy, int *frac)
{
    float ru = dudx * dudx + dvdx * dvdx;
    float rv = dudy * dudy + dvdy * dvdy;
    float rho = (ru > rv) ? ru : rv;
    float l;
    int   li;

    *frac = 0;
    if (!(rho > 1.0f)) /* NaN too */
        return 0;
    l = 0.5f * log2f(rho);
    if (!(l < (float) (s->tex.lods - 1))) { /* also infinite: (int) inf is INT_MIN */
        *frac = 0;
        return s->tex.lods - 1;
    }
    li = (int) l;
    *frac = (int) ((l - (float) li) * 256.0f);
    if (li >= s->tex.lods - 1) {
        *frac = 0;
        return s->tex.lods - 1;
    }
    return li;
}

static void
n9_trian3d(n9_t *n9)
{
    n9_3d_t    s;
    n9_vtx_t   v[3];
    float      area;
    int        minx, maxx, miny, maxy;
    float      ctr;
    n9_plane_t pz, pc[4], ps[4], pu, pv, pw;
    float      tw, th;
    float      edx[3], edy[3], erow[3] = { 0.0f, 0.0f, 0.0f };
    int        etl[3];
    int        need_col, need_spec;

    n9_3d_init(n9, &s);
    n9_3d_vtx(n9, 1, &v[0]);
    n9_3d_vtx(n9, 9, &v[1]);
    n9_3d_vtx(n9, 17, &v[2]);

    if (n9_do_log > 1)
        n9_log("N9: TRIAN_3D c3d %08X tex %08X ac %08X buf %08X (%.2f,%.2f,%.4f,w%.4f,%08X,u%.3f,v%.3f) (%.2f,%.2f,%.4f,w%.4f,%08X,u%.3f,v%.3f) (%.2f,%.2f,%.4f,w%.4f,%08X,u%.3f,v%.3f)\n",
               s.c3d, s.tc, s.ac, n9_dreg(n9, DE_BUF_CTRL),
               v[0].x, v[0].y, v[0].z, v[0].w, n9_dreg(n9, DE_CP0 + 5 * 4), v[0].u, v[0].v,
               v[1].x, v[1].y, v[1].z, v[1].w, n9_dreg(n9, DE_CP0 + 13 * 4), v[1].u, v[1].v,
               v[2].x, v[2].y, v[2].z, v[2].w, n9_dreg(n9, DE_CP0 + 21 * 4), v[2].u, v[2].v);

    if (n9_do_log) {
        /* Each 3D state once (3D_CNTRL, ACNTRL, TEX_CNTRL's low half and format). */
        static uint32_t seen[256][3];
        static int      nseen;
        int             found = 0;
        uint32_t        k2    = s.tc & 0x1f00ffff;

        for (int i = 0; i < nseen; i++)
            if ((seen[i][0] == s.c3d) && (seen[i][1] == s.ac) && (seen[i][2] == k2))
                found = 1;
        if (!found && (nseen < 256)) {
            seen[nseen][0]   = s.c3d;
            seen[nseen][1]   = s.ac;
            seen[nseen++][2] = k2;
            n9_log("N9: 3D state c3d %08X ac %08X tc %08X buf %08X alpha %08X fog %08X glb %08X style %02X pat %02X\n",
                   s.c3d, s.ac, s.tc, n9_dreg(n9, DE_BUF_CTRL), s.alpha, s.fog, n9_dreg(n9, DE_GLBLENDC),
                   n9_dreg(n9, DE_CMD_STY), n9_dreg(n9, DE_CMD_PAT));
        }
    }

    area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
    if (!(area != 0.0f) || (fabsf(area) > 1e12f))
        return;

    if (s.c3d & 0x800000) {
        /* Backface culling: CW 0 culls clockwise (screen, y down: area > 0). */
        int cw = area > 0.0f;

        if ((s.c3d & 0x400000) ? !cw : cw)
            return;
    }

    if (!s.persp) {
        for (int i = 0; i < 3; i++)
            v[i].w = 1.0f;
    }
    tw = (float) (1 << s.tex.lw2);
    th = (float) (1 << s.tex.lh2);
    if (!s.uvs)
        tw = th = 1.0f;

    n9_plane(&pz, &v[0], &v[1], &v[2], v[0].z, v[1].z, v[2].z, area);
    for (int i = 0; i < 4; i++) {
        n9_plane(&pc[i], &v[0], &v[1], &v[2], v[0].c[i], v[1].c[i], v[2].c[i], area);
        n9_plane(&ps[i], &v[0], &v[1], &v[2], v[0].s[i], v[1].s[i], v[2].s[i], area);
    }
    if (!(s.c3d & 0x1000000)) {
        /* Flat: vertex 0's colour. */
        for (int i = 0; i < 4; i++) {
            pc[i].a = pc[i].b = 0.0f;
            pc[i].c = v[0].c[i];
        }
    }
    /* The vertex W is 1/w (D3D's RHW): u/w, v/w and 1/w are linear. */
    n9_plane(&pu, &v[0], &v[1], &v[2], v[0].u * v[0].w * tw, v[1].u * v[1].w * tw, v[2].u * v[2].w * tw, area);
    n9_plane(&pv, &v[0], &v[1], &v[2], v[0].v * v[0].w * th, v[1].v * v[1].w * th, v[2].v * v[2].w * th, area);
    n9_plane(&pw, &v[0], &v[1], &v[2], v[0].w, v[1].w, v[2].w, area);

    ctr = (s.c3d & 0x200000) ? 0.5f : 0.0f;

    {
        float fminx = fminf(v[0].x, fminf(v[1].x, v[2].x)), fmaxx = fmaxf(v[0].x, fmaxf(v[1].x, v[2].x));
        float fminy = fminf(v[0].y, fminf(v[1].y, v[2].y)), fmaxy = fmaxf(v[0].y, fmaxf(v[1].y, v[2].y));

        if (s.c3d & 0x10000000) {
            /* Rectangle mode: the fourth corner below V1. */
            fminx = fminf(fminx, v[1].x);
            fmaxy = fmaxf(fmaxy, v[2].y);
        }
        minx = (int) ceilf(fminx - ctr);
        maxx = (int) ceilf(fmaxx - ctr) - 1;
        miny = (int) ceilf(fminy - ctr);
        maxy = (int) ceilf(fmaxy - ctr) - 1;
    }
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > 4095) maxx = 4095;
    if (maxy > 4095) maxy = 4095;

    /* Per edge: its deltas and whether a pixel exactly on it is inside
       (top-left rule: a top edge, horizontal with the interior below, or a
       left edge; with the edges oriented so the interior is on the positive
       side, y down, those run +x or -y. The second stage's test took the
       bottom-right edges, the opposite of the bounding box's, which drops the
       last column and row: 3DMark 99's polygon tests showed a 1-pixel grid
       between quads). */
    for (int e = 0; e < 3; e++) {
        const n9_vtx_t *a = &v[e], *b = &v[(e + 1) % 3];
        float           dy = (area > 0.0f) ? (b->y - a->y) : (a->y - b->y);
        float           dx = (area > 0.0f) ? (b->x - a->x) : (a->x - b->x);

        edx[e] = b->x - a->x;
        edy[e] = b->y - a->y;
        etl[e] = (dy == 0.0f && dx > 0.0f) || (dy < 0.0f);
    }
    need_col  = !s.solid;
    need_spec = (s.c3d & 0x2000000) || ((s.c3d & 0x8000000) && !(s.tc & 0x08));

    for (int y = miny; y <= maxy; y++) {
        float py = (float) y + ctr;
        int   xl = minx;
        int   xr = maxx;

        if (!(s.c3d & 0x10000000)) {
            /* Narrow the row to the span the edges allow (a pixel of margin:
               the exact test with the fill rule is below). */
            float sg = (area < 0.0f) ? -1.0f : 1.0f;

            for (int e = 0; e < 3; e++) {
                const n9_vtx_t *a = &v[e], *b = &v[(e + 1) % 3];
                float           d = -(b->y - a->y) * sg;
                float           c = ((b->x - a->x) * (py - a->y) + (b->y - a->y) * a->x) * sg;

                if (d > 0.0f) {
                    float lim = -c / d - ctr;

                    if (lim > (float) xl)
                        xl = (lim > 8192.0f) ? 8192 : ((int) ceilf(lim) - 1);
                } else if (d < 0.0f) {
                    float lim = -c / d - ctr;

                    if (lim < (float) xr)
                        xr = (lim < -8192.0f) ? -8192 : ((int) floorf(lim) + 1);
                } else if (c < 0.0f)
                    xr = xl - 1;
            }
            if (xl < minx)
                xl = minx;
            if (xr > maxx)
                xr = maxx;
        }

        for (int e = 0; e < 3; e++)
            erow[e] = edx[e] * (py - v[e].y);

        for (int x = xl; x <= xr; x++) {
            float px = (float) x + ctr;
            float col[4]  = { 0.0f, 0.0f, 0.0f, 0.0f };
            float spec[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            int   inside;

            if (s.c3d & 0x10000000) {
                float rx0 = fminf(v[0].x, v[1].x), rx1 = fmaxf(v[0].x, v[1].x);

                inside = (px >= rx0) && (px < rx1) && (py >= v[0].y) && (py < v[2].y);
            } else {
                /* Edge functions with the top-left rule. */
                inside = 1;
                for (int e = 0; e < 3; e++) {
                    float ef = erow[e] - edy[e] * (px - v[e].x);

                    if (area < 0.0f)
                        ef = -ef;
                    if ((ef < 0.0f) || ((ef == 0.0f) && !etl[e])) {
                        inside = 0;
                        break;
                    }
                }
            }
            if (!inside)
                continue;

            /* Only what the pixel uses: no colour planes under SOLID, no
               specular/fog planes when neither is on. */
            if (need_col) {
                for (int i = 0; i < 4; i++) {
                    col[i] = n9_pl(&pc[i], px, py);
                    if (col[i] < 0.0f) col[i] = 0.0f;
                    if (col[i] > 255.0f) col[i] = 255.0f;
                }
            }
            if (need_spec) {
                for (int i = 0; i < 4; i++) {
                    spec[i] = n9_pl(&ps[i], px, py);
                    if (spec[i] < 0.0f) spec[i] = 0.0f;
                    if (spec[i] > 255.0f) spec[i] = 255.0f;
                }
            }

            if (s.tex.on) {
                float    rw  = n9_pl(&pw, px, py);
                float    iw  = (rw != 0.0f) ? (1.0f / rw) : 0.0f;
                float    u   = n9_pl(&pu, px, py) * iw;
                float    vv  = n9_pl(&pv, px, py) * iw;
                int      lod = 0, frac = 0, keyed = 0, compw = 256;
                int      rsc = !!(s.c3d & 0x4000000);
                uint32_t t;

                if (s.tex.lods > 1) {
                    /* Derivatives of u, v in texels per pixel. */
                    float rw1 = n9_pl(&pw, px + 1.0f, py), rw2 = n9_pl(&pw, px, py + 1.0f);
                    float u1  = (rw1 != 0.0f) ? n9_pl(&pu, px + 1.0f, py) / rw1 : u;
                    float v1  = (rw1 != 0.0f) ? n9_pl(&pv, px + 1.0f, py) / rw1 : vv;
                    float u2  = (rw2 != 0.0f) ? n9_pl(&pu, px, py + 1.0f) / rw2 : u;
                    float v2  = (rw2 != 0.0f) ? n9_pl(&pv, px, py + 1.0f) / rw2 : vv;
                    float sc  = s.uvs ? 1.0f : 1.0f;

                    lod = n9_3d_lod(&s, (u1 - u) * sc, (v1 - vv) * sc, (u2 - u) * sc, (v2 - vv) * sc, &frac);
                    if (s.tc & 0x08) {
                        /* Mipmap linear: pass 1 the nearer level weighted (1 - f),
                           pass 2 the next weighted f (added by the blender). */
                        if (s.tc & 0x400) {
                            if (lod < (s.tex.lods - 1))
                                lod++;
                            compw = frac;
                        } else
                            compw = 256 - frac;
                    }
                }
                t = n9_tex_sample(n9, &s.tex, lod, u, vv, (lod || frac) ? s.tex.near_min : s.tex.near_mag, rsc, &keyed);
                if (keyed)
                    continue;
                n9_3d_pixel(&s, x, y, n9_pl(&pz, px, py), col, spec, 1, t, compw);
            } else
                n9_3d_pixel(&s, x, y, n9_pl(&pz, px, py), col, spec, 0, 0, 256);
        }
    }
}

static void
n9_line3d(n9_t *n9)
{
    n9_3d_t  s;
    n9_vtx_t a, b;
    float    dx, dy;
    int      n;

    n9_3d_init(n9, &s);
    s.tex.on = 0;
    n9_3d_vtx(n9, 9, &a);
    n9_3d_vtx(n9, 17, &b);

    if (n9_do_log > 1)
        n9_log("N9: LINE_3D c3d %08X (%.2f,%.2f,%.4f,%08X) (%.2f,%.2f,%.4f,%08X)\n", s.c3d,
               a.x, a.y, a.z, n9_dreg(n9, DE_CP0 + 13 * 4), b.x, b.y, b.z, n9_dreg(n9, DE_CP0 + 21 * 4));

    dx = b.x - a.x;
    dy = b.y - a.y;
    n  = (int) ceilf(fmaxf(fabsf(dx), fabsf(dy)));
    if (n > 8192)
        return;
    if (!(s.c3d & 0x1000000))
        b = (n9_vtx_t) { b.x, b.y, b.z, b.w, b.u, b.v, { a.c[0], a.c[1], a.c[2], a.c[3] }, { b.s[0], b.s[1], b.s[2], b.s[3] } };
    for (int i = 0; i <= n; i++) {
        float t = n ? ((float) i / (float) n) : 0.0f;
        float col[4], spec[4];

        if ((i == n) && n && (n9_dreg(n9, DE_CMD_PAT) & 4))
            break; /* no last pixel */
        for (int k = 0; k < 4; k++) {
            col[k]  = a.c[k] + (b.c[k] - a.c[k]) * t;
            spec[k] = a.s[k] + (b.s[k] - a.s[k]) * t;
        }
        n9_3d_pixel(&s, (int) floorf(a.x + dx * t + 0.5f), (int) floorf(a.y + dy * t + 0.5f), a.z + (b.z - a.z) * t, col, spec, 0, 0, 256);
    }
}

/* The floating point colour registers: a vertex's A, R, G or B (0.0-1.0 taken
   as 0-255) into its colour parameter. */
static void
n9_3d_fp_colour(n9_t *n9, uint32_t off, uint32_t val)
{
    int      vtx  = (off - DE_FP_COL) >> 4;
    int      ch   = ((off - DE_FP_COL) >> 2) & 3; /* a r g b */
    uint32_t reg  = DE_CP0 + (5 + vtx * 8) * 4;
    float    f    = n9_f(val);
    int      c;
    int      sh   = 24 - ch * 8;
    static int logged;

    if (logged < 8) {
        logged++;
        n9_log("N9: FP colour v%i ch%i = %f\n", vtx, ch, f);
    }
    if (f <= 1.0f)
        f *= 255.0f;
    c = (int) (f + 0.5f);
    if (c < 0) c = 0;
    if (c > 255) c = 255;
    n9->dregs[reg >> 2] = (n9->dregs[reg >> 2] & ~(0xffu << sh)) | ((uint32_t) c << sh);
}

static void
n9_de_execute_cmd(n9_t *n9)
{
    int      opc = n9->dregs[DE_CMD_OPC >> 2] & 0xff;
    uint32_t xy0 = n9->dregs[DE_XY0 >> 2];
    uint32_t xy1 = n9->dregs[DE_XY1 >> 2];

    if (n9_do_log > 1)
        n9_log("N9: DE op %02X rop %X sty %X pat %X clp %X buf %08X sorg %X dorg %X sp %X dp %X fg %X bg %X msk %X xy0 %08X xy1 %08X xy2 %08X xy3 %X\n",
               opc, n9->dregs[DE_CMD_ROP >> 2], n9->dregs[DE_CMD_STY >> 2], n9->dregs[DE_CMD_PAT >> 2], n9->dregs[DE_CMD_CLP >> 2],
               n9->dregs[DE_BUF_CTRL >> 2], n9->dregs[DE_SORG >> 2], n9->dregs[DE_DORG >> 2], n9->dregs[DE_SPTCH >> 2],
               n9->dregs[DE_DPTCH >> 2], n9->dregs[DE_FORE >> 2], n9->dregs[DE_BACK >> 2], n9->dregs[DE_MASK >> 2],
               xy0, xy1, n9->dregs[DE_XY2 >> 2], n9->dregs[DE_XY3 >> 2]);

    if (n9_do_log == 1) {
        /* Each kind of command once. */
        static uint32_t seen[256];
        static int      nseen;
        uint32_t        key = opc | ((n9->dregs[DE_CMD_ROP >> 2] & 0xff) << 8) | ((n9->dregs[DE_CMD_STY >> 2] & 0x1f) << 16) |
                       ((n9->dregs[DE_CMD_PAT >> 2] & 0xf) << 21) | ((n9->dregs[DE_CMD_CLP >> 2] & 7) << 25) |
                       ((n9->dregs[DE_BUF_CTRL >> 2] & 7) << 28);
        int             found = 0;

        for (int i = 0; i < nseen; i++)
            found |= (seen[i] == key);
        if (!found && (nseen < 256)) {
            seen[nseen++] = key;
            n9_log("N9: new DE kind: op %02X rop %X sty %X pat %X clp %X buf %08X hdf %X sorg %X dorg %X sp %X dp %X fg %X bg %X key %X xy0 %08X xy1 %08X xy2 %08X xy3 %X\n",
                   opc, n9->dregs[DE_CMD_ROP >> 2], n9->dregs[DE_CMD_STY >> 2], n9->dregs[DE_CMD_PAT >> 2], n9->dregs[DE_CMD_CLP >> 2],
                   n9->dregs[DE_BUF_CTRL >> 2], n9->dregs[DE_CMD_HDF >> 2], n9->dregs[DE_SORG >> 2], n9->dregs[DE_DORG >> 2],
                   n9->dregs[DE_SPTCH >> 2], n9->dregs[DE_DPTCH >> 2], n9->dregs[DE_FORE >> 2], n9->dregs[DE_BACK >> 2],
                   n9->dregs[DE_KEY >> 2], xy0, xy1, n9->dregs[DE_XY2 >> 2], n9->dregs[DE_XY3 >> 2]);
        }
    }

    n9->xfer.active = 0;

    switch (opc) {
        case OP_NOOP:
            break;
        case OP_BITBLT:
            n9_bitblt(n9);
            break;
        case OP_LINE:
        case OP_ELINE:
            n9_line(n9, (int16_t) (xy0 >> 16), (int16_t) (xy0 & 0xffff), (int16_t) (xy1 >> 16), (int16_t) (xy1 & 0xffff));
            break;
        case OP_PLINE:
            n9_line(n9, n9->line_last_x, n9->line_last_y, (int16_t) (xy1 >> 16), (int16_t) (xy1 & 0xffff));
            break;
        case OP_WXFER:
            n9_xfer_start(n9, 0);
            return;
        case OP_RXFER:
            n9_xfer_start(n9, 1);
            return;
        case OP_LINE3D:
            n9_line3d(n9);
            break;
        case OP_TRIAN3D:
            n9_trian3d(n9);
            break;
        case OP_TEXINV:
        case OP_LOADPAL:
            /* The texel cache: textures and palettes are read straight from
               the frame buffer at each command. */
            break;
        default:
            n9_log("N9: unhandled drawing command %02X\n", opc);
            break;
    }

    n9->dregs[DE_INTP >> 2] |= 1;
    n9_update_irq(n9);
}

/* A drawing command, a busy pulse for the Series 4 bus master. */
static void
n9_de_execute(n9_t *n9)
{
    if (n9->type == N9_T2R4)
        n9_bm_update(n9, n9_bm_status(n9, N9_BM_ENGINE, 0));
    n9_de_execute_cmd(n9);
    if (n9->type == N9_T2R4)
        n9_bm_update(n9, n9_bm_status(n9, 0, 0));
}

static uint32_t
n9_de_read(n9_t *n9, uint32_t off)
{
    off &= 0x1fc;

    switch (off) {
        case DE_FLOW:
            /* PRV during a write transfer: the cache can take data. DEB
               while a list waits for vertical blank. */
            return (n9->xfer.active ? (n9->xfer.read ? 0x01 : 0x09) : 0x00) | (n9->dl_qn ? 0x01 : 0x00);
        case DE_BUSY:
            return 0;
        case DE_DL_ADR:
        case DE_DL_ADR + 0x100:
            /* BUSY (30) while a list waits for vertical blank. */
            return n9->dregs[DE_DL_ADR >> 2] | (n9->dl_qn ? 0x40000000 : 0);
        case DE_DL_CNTRL:
        case DE_DL_CNTRL + 0x100: {
            /* Read back: OVD 7, DLF 8, SEN 9, STOP 10 (the list ran to its end:
               it runs whole as it is triggered). */
            uint32_t c = n9->dregs[DE_DL_CNTRL >> 2];

            /* DL_STP (31, also 10) once every list has run to its end: Number
               Nine's 16-bit driver waits for bit 31 when it found the engine
               busy. */
            return ((c >> 21) & 0x100) | ((c >> 21) & 0x200) | (n9->dl_qn ? 0 : 0x80000400) | (c & 0x1fffff0);
        }
        case DE_CMD:
        case DE_CMD2:
            return (n9->dregs[DE_CMD_OPC >> 2] & 0xff) | ((n9->dregs[DE_CMD_ROP >> 2] & 0xff) << 8) |
                   ((n9->dregs[DE_CMD_STY >> 2] & 0x1f) << 16) | ((n9->dregs[DE_CMD_CLP >> 2] & 7) << 21) |
                   ((n9->dregs[DE_CMD_PAT >> 2] & 0xf) << 24) | ((n9->dregs[DE_CMD_HDF >> 2] & 7) << 28);
        default:
            return n9->dregs[off >> 2];
    }
}

static void n9_de_write(n9_t *n9, uint32_t off, uint32_t val, uint32_t bmask);
static void n9_dma_reg_write(n9_t *n9, uint32_t off, uint32_t val);

static inline uint32_t
n9_vram_l(n9_t *n9, uint32_t addr)
{
    return n9_px_read(n9, addr, 4);
}

/* Display list processor: runs a list from its current address to its end
   address at once, but for an instruction with WV (bit 31, wait for vertical
   blank): there it stops until the next vertical blank, and lists given in
   the meantime queue behind it. Number Nine's Direct3D HAL flips through
   DB_ADR, then puts a WV instruction before the next frame's commands, which
   draw into the buffer shown until then. Returns 0 when it stopped. */
static int
n9_dlp_exec(n9_t *n9, uint32_t end, int fmt1)
{
    int count = 0;

    if (n9_do_log > 1)
        n9_log("N9: DLP %06X-%06X fmt %i\n", n9->dl_ptr, end, fmt1);

    while ((n9->dl_ptr != end) && (count++ < 0x100000)) {
        uint32_t a  = n9->dl_ptr;
        uint32_t w0 = n9_vram_l(n9, a);
        uint32_t w1 = n9_vram_l(n9, a + 4);
        uint32_t w2 = n9_vram_l(n9, a + 8);
        uint32_t w3 = n9_vram_l(n9, a + 12);

        if (!fmt1 && (w0 & 0x80000000) && !(w0 & 0x02000000) && !n9->dl_vb) {
            n9->dl_wait = 1;
            return 0;
        }
        n9->dl_vb  = 0;
        n9->dl_ptr = (n9->dl_ptr + 16) & n9->vram_mask & ~15;

        if (fmt1) {
            /* XY0, XY2, XY3, XY1 (the trigger). */
            n9_de_write(n9, DE_XY0, w0, 0xffffffff);
            n9_de_write(n9, DE_XY2, w1, 0xffffffff);
            n9_de_write(n9, DE_XY3, w2, 0xffffffff);
            n9_de_write(n9, DE_XY1, w3, 0xffffffff);
            continue;
        }

        if (w0 & 0x02000000) {
            /* Text: one or two glyphs from text tables. */
            for (int c = 0; c < ((w0 & 0x08000000) ? 2 : 1); c++) {
                uint32_t org  = c ? (w2 & 0x1ffffff) : (w0 & 0x1ffffff);
                uint32_t dst  = c ? w3 : w1;
                uint32_t t0   = n9_vram_l(n9, org);
                uint32_t t1   = n9_vram_l(n9, org + 4);
                int      dx   = (int16_t) (dst >> 16);
                int      dy   = (int16_t) (dst & 0xffff);
                int      w    = (t1 >> 8) & 0xff;
                int      h    = t1 & 0xff;
                int      yoff = (int8_t) ((t1 >> 16) & 0xff);
                int      xoff = (int8_t) (t1 >> 24);
                static int logged;

                if (logged < 40) {
                    logged++;
                    n9_log("N9: DLP text org %07X dst %08X entry %08X %08X cmd %08X\n", org, dst, t0, t1, n9_de_read(n9, DE_CMD));
                }

                n9_de_write(n9, DE_SORG, t0 & 0x1ffffff, 0xffffffff);
                n9_de_write(n9, DE_XY3, (t0 >> 28) & 0xf, 0xffffffff);
                n9_de_write(n9, DE_XY2, (w << 16) | h, 0xffffffff);
                n9_de_write(n9, DE_XY1, (((dx + xoff) & 0xffff) << 16) | ((dy - yoff) & 0xffff), 0xffffffff);
            }
            continue;
        }

        if ((w0 & 0x03000000) == 0x01000000) {
            /* DMA: source, destination and a DMA_CMD word (QWORDS 17:0). */
            if (n9_do_log > 1)
                n9_log("N9: DLP DMA %08X %08X %08X %08X\n", w0, w1, w2, w3);
            n9->dma_regs[0] = w1;
            n9->dma_regs[1] = w2;
            n9_dma_reg_write(n9, 0xd8, w3);
            continue;
        }

        {
            /* Up to three register writes: A, B, C. */
            static const int words[4] = { 3, 1, 2, 3 };
            int      n    = words[(w0 >> 26) & 3];
            uint32_t data[3] = { w1, w2, w3 };

            for (int i = 0; i < n; i++) {
                uint32_t reg = ((w0 >> (i * 8)) & 0xfc) | (((w0 >> (28 + i)) & 1) << 8);

                n9_de_write(n9, reg, data[i], 0xffffffff);
            }
        }
    }
    return 1;
}

/* Runs the waiting lists in order until one stops again. */
static void
n9_dlp_resume(n9_t *n9)
{
    while (n9->dl_qn && !n9->dl_wait) {
        if (n9->dl_ptr == n9->dl_q[0].end) {
            n9->dl_qn--;
            memmove(&n9->dl_q[0], &n9->dl_q[1], n9->dl_qn * sizeof(n9->dl_q[0]));
            if (n9->dl_qn)
                n9->dl_ptr = n9->dl_q[0].start;
            continue;
        }
        if (!n9_dlp_exec(n9, n9->dl_q[0].end, n9->dl_q[0].fmt1))
            return;
    }
}

/* An end address written (DL_CNTRL with STOP clear). */
static void n9_dlp_run_list(n9_t *n9, uint32_t end);

static void
n9_dlp_run(n9_t *n9, uint32_t end)
{
    n9_bm_update(n9, n9_bm_status(n9, N9_BM_DLPB, 0));
    n9_dlp_run_list(n9, end);
    n9_bm_update(n9, n9_bm_status(n9, 0, 0));
}

static void
n9_dlp_run_list(n9_t *n9, uint32_t end)
{
    int fmt1 = !!(n9->dregs[DE_DL_CNTRL >> 2] & 0x20000000);

    if (!n9->dl_qn) {
        n9->dl_newstart   = 0;
        n9->dl_q[0].start = n9->dl_ptr;
        n9->dl_q[0].end   = end;
        n9->dl_q[0].fmt1  = fmt1;
        n9->dl_qn         = 1;
        n9_dlp_resume(n9);
        return;
    }
    /* A list is waiting: queue this one (an end address alone extends the
       last list). */
    if (!n9->dl_newstart && (n9->dl_q[n9->dl_qn - 1].fmt1 == fmt1))
        n9->dl_q[n9->dl_qn - 1].end = end;
    else if (n9->dl_qn < (int) (sizeof(n9->dl_q) / sizeof(n9->dl_q[0]))) {
        n9->dl_q[n9->dl_qn].start = n9->dl_pending;
        n9->dl_q[n9->dl_qn].end   = end;
        n9->dl_q[n9->dl_qn].fmt1  = fmt1;
        n9->dl_qn++;
    } else {
        n9_log("N9: DLP queue full, not waiting for vertical blank\n");
        n9->dl_vb   = 1;
        n9->dl_wait = 0;
        n9_dlp_resume(n9);
        n9_dlp_run_list(n9, end);
        return;
    }
    n9->dl_newstart = 0;
}

/* Vertical blank: a list waiting for it goes on. */
static void
n9_dlp_vblank(n9_t *n9)
{
    if (n9->dl_wait) {
        n9->dl_wait = 0;
        n9->dl_vb   = 1;
        n9_dlp_resume(n9);
        n9_bm_update(n9, n9_bm_status(n9, 0, 0));
    }
}

/* The processor writes the drawing engine directly: what the lists still hold
   goes first (the hardware would hold the access). */
static void
n9_dlp_flush(n9_t *n9)
{
    static int logged;

    if (!n9->dl_qn)
        return;
    if (!logged) {
        logged = 1;
        n9_log("N9: drawing engine written while a display list waits for vertical blank: list run first\n");
    }
    while (n9->dl_qn) {
        n9->dl_wait = 0;
        n9->dl_vb   = 1;
        n9_dlp_resume(n9);
    }
}

static void
n9_de_write(n9_t *n9, uint32_t off, uint32_t val, uint32_t bmask)
{
    uint32_t old;

    off &= 0x1fc;
    old = n9_de_read(n9, off);
    val = (old & ~bmask) | (val & bmask);

    if (n9_do_log > 2)
        n9_log("N9: DE[%03X] = %08X\n", off, val);

    switch (off) {
        case DE_INTP:
            n9->dregs[off >> 2] &= ~(val & bmask & 3);
            n9_update_irq(n9);
            return;
        case DE_INTM:
            n9->dregs[off >> 2] = val & 3;
            n9_update_irq(n9);
            return;
        case DE_FLOW:
        case DE_BUSY:
            return;
        case DE_XYW_AD:
            n9->dregs[off >> 2] = val;
            n9_update_mappings(n9);
            return;
        case DE_CMD:
        case DE_CMD2:
            n9->dregs[DE_CMD_OPC >> 2] = val & 0xff;
            n9->dregs[DE_CMD_ROP >> 2] = (val >> 8) & 0xff;
            n9->dregs[DE_CMD_STY >> 2] = (val >> 16) & 0x1f;
            n9->dregs[DE_CMD_CLP >> 2] = (val >> 21) & 7;
            n9->dregs[DE_CMD_PAT >> 2] = (val >> 24) & 0xf;
            n9->dregs[DE_CMD_HDF >> 2] = (val >> 28) & 7;
            return;
        case DE_XY1:
            n9->dregs[off >> 2] = val;
            if (bmask & 0xff000000)
                n9_de_execute(n9);
            return;
        case DE_DL_ADR:
        case DE_DL_ADR + 0x100:
            n9->dregs[DE_DL_ADR >> 2] = val & 0x21fffff0;
            if (n9->dl_qn) {
                /* A list is running (waiting): this starts the pending one. */
                n9->dl_pending  = val & 0x1fffff0;
                n9->dl_newstart = 1;
            } else
                n9->dl_ptr = val & 0x1fffff0;
            return;
        case DE_DL_CNTRL:
        case DE_DL_CNTRL + 0x100:
            n9->dregs[DE_DL_CNTRL >> 2] = val;
            if (!(val & 0x80000000))
                n9_dlp_run(n9, val & 0x1fffff0);
            else {
                /* STOP: every list, the pending ones too. */
                n9->dl_qn   = 0;
                n9->dl_wait = 0;
            }
            return;
        case DE_3D_TRIG:
            if (bmask & 0xff000000)
                n9_de_execute(n9);
            return;
        case DE_FP_COL ... (DE_FP_COL + 0x2c):
            n9_3d_fp_colour(n9, off, val);
            return;
        default:
            n9->dregs[off >> 2] = val;
            /* XY0-XY4 and CP0-CP4 share their storage. */
            if ((off >= 0x178) && (off <= 0x188))
                n9->dregs[(DE_XY0 + (off - 0x178)) >> 2] = val;
            return;
    }
}

/* ------------------------------------------------------------------------ */
/* XY window.                                                                */
/* ------------------------------------------------------------------------ */
static uint8_t
n9_xy_readb(uint32_t addr, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    return n9_xfer_read(n9) >> ((addr & 3) << 3);
}

static uint16_t
n9_xy_readw(uint32_t addr, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    return n9_xfer_read(n9) >> ((addr & 2) << 3);
}

static uint32_t
n9_xy_readl(UNUSED(uint32_t addr), void *priv)
{
    return n9_xfer_read((n9_t *) priv);
}

/* XY window writes with no transfer running land in the 2D cache. */
static void
n9_cache2d_write(n9_t *n9, uint32_t addr, uint32_t val, int bytes)
{
    if (n9_do_log > 1)
        n9_log("N9: XY window [%03X] = %08X (%i)\n", addr & 0xfff, val, bytes);
    for (int i = 0; i < bytes; i++)
        n9->cache2d[(addr + i) & 0xfff] = val >> (i * 8);
}

static void
n9_xy_writel(uint32_t addr, uint32_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    if (!n9->xfer.active) {
        n9_cache2d_write(n9, addr, val, 4);
        return;
    }
    n9_xfer_write(n9, val);
}

static void
n9_xy_writew(uint32_t addr, uint16_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    /* Host data is taken a dword at a time; pair word writes. */
    static uint32_t lo;

    if (!n9->xfer.active) {
        n9_cache2d_write(n9, addr, val, 2);
        return;
    }
    if (!(addr & 2))
        lo = val;
    else
        n9_xfer_write(n9, lo | ((uint32_t) val << 16));
}

static void
n9_xy_writeb(uint32_t addr, uint8_t val, void *priv)
{
    n9_t           *n9 = (n9_t *) priv;
    static uint32_t acc;

    if (!n9->xfer.active) {
        n9_cache2d_write(n9, addr, val, 1);
        return;
    }
    acc = (acc & ~(0xffu << ((addr & 3) << 3))) | ((uint32_t) val << ((addr & 3) << 3));
    if ((addr & 3) == 3)
        n9_xfer_write(n9, acc);
}

/* ------------------------------------------------------------------------ */
/* Host DMA (Series 4: DMA_SRC/DST/CMD, system memory to the frame buffer,  */
/* run at once) and the PCI bus master status write.                        */
/* ------------------------------------------------------------------------ */
static void
n9_dma_reg_write(n9_t *n9, uint32_t off, uint32_t val)
{
    int idx = (off - 0xd0) >> 2;

    n9->dma_regs[idx] = val;
    if ((off == 0xd8) && (n9->type == N9_T2R4)) {
        uint32_t src = n9->dma_regs[0] & ~7u;
        uint32_t dst = n9->dma_regs[1] & 0x3fffff8;
        uint32_t len = (val & 0x3ffff) * 8;
        uint8_t  buf[4096];

        n9_bm_update(n9, n9_bm_status(n9, 0x80, N9_BM_DMAI));

        if (n9_do_log)
            n9_log("N9: DMA %08X -> %07X, %u bytes\n", src, dst, len);
        while (len) {
            uint32_t n = (len > sizeof(buf)) ? sizeof(buf) : len;

            dma_bm_read(src, buf, n, 4);
            for (uint32_t i = 0; i < n; i++)
                n9->svga.vram[(dst + i) & n9->vram_mask] = buf[i];
            for (uint32_t i = 0; i < n; i += 0x1000)
                n9_vram_dirty(n9, dst + i);
            n9_vram_dirty(n9, dst + n - 1);
            src += n;
            dst += n;
            len -= n;
        }
        n9->dma_regs[2] = val & ~0x3ffffu;
        n9_bm_update(n9, n9_bm_status(n9, 0, 0));
    }
}

static uint32_t
n9_dma_reg_read(n9_t *n9, uint32_t off)
{
    uint32_t v = n9->dma_regs[(off - 0xd0) >> 2];

    /* Series 4 DMA_CMD: idle, pipeline free. (The Series 3's DMA block,
       DMA_SRC/DST/CNT/CMD/TRG, is not documented: it reads back as written,
       and its Win9x driver, seeing D8h read 0, does not use it.) */
    if ((off == 0xd8) && (n9->type == N9_T2R4))
        v = (v & ~0x30000000u) | 0x20000000;
    return v;
}

/* ------------------------------------------------------------------------ */
/* I/O configuration registers.                                              */
/* ------------------------------------------------------------------------ */
static uint32_t
n9_cfg_read(n9_t *n9, uint32_t off)
{
    uint32_t ret = 0;

    off &= 0xfc;

    switch (off) {
        case 0x00:
            ret = n9->rbase_g;
            break;
        case 0x04:
            ret = n9->rbase_w;
            break;
        case 0x08:
            ret = n9->rbase_d;
            break;
        case 0x0c:
            ret = n9->rbase_c;
            break;
        case 0x10:
            ret = n9->rbase_i;
            break;
        case 0x14:
            ret = n9->rbase_e;
            break;
        case 0x18:
            ret = n9->id;
            break;
        case 0x1c:
            ret = n9->config1;
            break;
        case 0x20:
            ret = n9->config2;
            break;
        case 0x24:
            ret = n9->sgram & 0x7fffffff;
            break;
        case 0x28:
            ret = n9->soft_sw;
            break;
        case 0x2c:
            ret = n9->ddc & 0x305;
            if (i2c_gpio_get_sda(n9->i2c))
                ret |= 0x02;
            if (i2c_gpio_get_scl(n9->i2c))
                ret |= 0x08;
            break;
        case 0x30:
            ret = n9->vga_ctrl;
            break;
        case 0x40 ... 0x64:
            /* Memory window 1, shadowed -- read as through RBASE_W, so MW1_CTRL
               bit 8 reads as the memory-mapped register does: the T2R BIOS's
               banked VESA code (C000:072F) spins on IN EAX from I/O 40h until
               bit 8 is set before each 4F05h window move; it read 0 here and
               every banked mode hung with a black screen. */
            ret = n9_w_read(n9, 0x28 + (off - 0x40));
            break;
        case 0x68 ... 0x74:
            ret = n9->bios_scratch[(off - 0x68) >> 2];
            break;
        case 0x80 ... 0xbc:
            ret = n9_dac_read(n9, (off - 0x80) >> 2);
            break;
        case 0xd0 ... 0xec:
            ret = n9_dma_reg_read(n9, off);
            break;
        default:
            ret = n9->io_misc[off >> 2];
            break;
    }

    return ret;
}

static void
n9_cfg_write(n9_t *n9, uint32_t off, uint32_t val, uint32_t bmask)
{
    uint32_t old;

    off &= 0xfc;
    old = n9_cfg_read(n9, off);
    if ((off >= 0x80) && (off <= 0xbc)) {
        /* DAC: byte wide, only the low byte matters. */
        if (bmask & 0xff)
            n9_dac_write(n9, (off - 0x80) >> 2, val & 0xff);
        return;
    }
    val = (old & ~bmask) | (val & bmask);

    n9_log("N9: IO[%02X] = %08X at %04X:%08X\n", off, val, CS, cpu_state.pc);

    switch (off) {
        case 0x00:
            n9->rbase_g = val & 0xffffff00;
            n9_update_mappings(n9);
            break;
        case 0x04:
            n9->rbase_w = val & 0xffffff00;
            n9_update_mappings(n9);
            break;
        case 0x08:
            n9->rbase_d = val & 0xffffff00;
            n9_update_mappings(n9);
            break;
        case 0x0c:
            n9->rbase_c = val & 0xffffff00;
            n9_update_mappings(n9);
            break;
        case 0x10:
            n9->rbase_i = val & 0xffffff00;
            n9_update_mappings(n9);
            break;
        case 0x14:
            n9->rbase_e = (n9->rbase_e & 7) | (val & 0xffff8000);
            n9_update_mappings(n9);
            break;
        case 0x1c:
            n9->config1 = val;
            n9_update_mappings(n9);
            break;
        case 0x20:
            /* SGR / EDO and the upper byte are straps. */
            n9->config2 = (n9->config2 & 0xff000006) | (val & 0x00ffff00) | (val & 0xf8);
            break;
        case 0x24:
            n9->sgram = val;
            break;
        case 0x28:
            n9->soft_sw = val & 0xff;
            break;
        case 0x2c:
            n9->ddc = val & 0x305;
            if ((val & 0x300) == 0x200)
                i2c_gpio_set(n9->i2c, !!(val & 0x01), !!(val & 0x04));
            else
                i2c_gpio_set(n9->i2c, 1, 1);
            break;
        case 0x30:
            if ((n9->vga_ctrl ^ val) & 0xff00)
                n9_log("N9: VGA offset %02X\n", (val >> 8) & 0xff);
            n9->vga_ctrl = val & 0xffff;
            n9_update_mappings(n9);
            svga_recalctimings(&n9->svga);
            break;
        case 0x40 ... 0x64:
            n9->wregs[(0x28 + (off - 0x40)) >> 2] = val;
            n9_recalc_mw(n9, 1);
            break;
        case 0x68 ... 0x74:
            n9->bios_scratch[(off - 0x68) >> 2] = val;
            break;
        case 0xd0 ... 0xec:
            n9_dma_reg_write(n9, off, val);
            break;
        default:
            n9->io_misc[off >> 2] = val;
            break;
    }
}

static uint8_t
n9_io_inb(uint16_t port, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    return n9_cfg_read(n9, port & 0xff) >> ((port & 3) << 3);
}

static uint16_t
n9_io_inw(uint16_t port, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    return n9_cfg_read(n9, port & 0xff) >> ((port & 2) << 3);
}

static uint32_t
n9_io_inl(uint16_t port, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    return n9_cfg_read(n9, port & 0xff);
}

static void
n9_io_outb(uint16_t port, uint8_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;
    int   sh = (port & 3) << 3;

    if (((port & 0xfc) >= 0x80) && ((port & 0xfc) <= 0xbc)) {
        if (!(port & 3))
            n9_dac_write(n9, ((port & 0xff) - 0x80) >> 2, val);
        return;
    }
    n9_cfg_write(n9, port & 0xfc, (uint32_t) val << sh, 0xffu << sh);
}

static void
n9_io_outw(uint16_t port, uint16_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;
    int   sh = (port & 2) << 3;

    n9_cfg_write(n9, port & 0xfc, (uint32_t) val << sh, 0xffffu << sh);
}

static void
n9_io_outl(uint16_t port, uint32_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    n9_cfg_write(n9, port & 0xfc, val, 0xffffffff);
}

/* ------------------------------------------------------------------------ */
/* Memory mapped register blocks.                                            */
/* ------------------------------------------------------------------------ */
static uint32_t
n9_g_read(n9_t *n9, uint32_t off)
{
    svga_t *svga = &n9->svga;
    uint32_t ret;

    off &= 0xfc;
    if (off < 0x20)
        return n9_dac_read(n9, off >> 2);
    if ((off >= 0x70) && (off <= 0xac))
        return n9_dac_read(n9, (off - 0x70) >> 2);

    ret = n9->gregs[off >> 2];
    switch (off) {
        case G_DB_ADR:
            ret &= 0x1ffffff;
            if (n9->db_adr_pending)
                ret |= 0x80000000;
            if (!(svga->cgastat & 8))
                ret |= 0x20000000; /* VS: display active */
            break;
        case G_CRT_LCNT: {
            int vbl = n9->gregs[G_CRT_VBL >> 2] & 0xfff;
            int vac = n9->gregs[G_CRT_VAC >> 2] & 0xfff;
            int vc  = svga->vc;

            /* Zero at the start of vertical blank. */
            ret = (vc >= vac) ? (vc - vac) : (vc + vbl);
            break;
        }
        default:
            break;
    }
    return ret;
}

static void
n9_g_write(n9_t *n9, uint32_t off, uint32_t val, uint32_t bmask)
{
    svga_t  *svga = &n9->svga;
    uint32_t old;

    off &= 0xfc;
    if (off < 0x20) {
        if (bmask & 0xff)
            n9_dac_write(n9, off >> 2, val & 0xff);
        return;
    }
    if ((off >= 0x70) && (off <= 0xac)) {
        if (bmask & 0xff)
            n9_dac_write(n9, (off - 0x70) >> 2, val & 0xff);
        return;
    }

    old = n9->gregs[off >> 2];
    val = (old & ~bmask) | (val & bmask);
    n9->gregs[off >> 2] = val;

    if (n9_do_log > 1)
        n9_log("N9: G[%02X] = %08X\n", off, val);

    switch (off) {
        case G_DB_ADR:
            n9->gregs[off >> 2] = val & 0x1ffffff;
            n9->db_adr_pending  = 1;
            break;
        case G_DB_ADR2:
            n9->gregs[off >> 2] = val & 0x1ffffff;
            svga->fullchange    = svga->monitor->mon_changeframecount;
            break;
        case G_DB_PTCH:
            if (!n9_vga_shown(n9))
                svga->rowoffset = val & 0xfffff0;
            svga->fullchange = svga->monitor->mon_changeframecount;
            break;
        case G_CRT_HAC ... G_CRT_VS:
        case G_CRT_ZOOM:
        case G_CRT_1CON:
        case G_CRT_2CON:
            if (old != val)
                svga_recalctimings(svga);
            break;
        default:
            break;
    }
}

static uint32_t
n9_w_read(n9_t *n9, uint32_t off)
{
    off &= 0xfc;

    switch (off) {
        case 0x00:
        case 0x28:
            /* Bit 8 (BSY). The T2R's REV3DD32.DLL spins until it
               reads 1 before every MW0_CTRL write that starts or ends a YUV
               surface (test [regs+2000h],100h / jz), so on the Series 3 it reads
               as "ready". The T2R4 reads the same: its BIOS 3.06.04 (C000:0748)
               spins on IN EAX from MW1_CTRL (I/O 40h) until bit 8 is set
               before each banked VESA window move, just as the T2R BIOS does
               (whatever its name, BSY, suggests); with 0
               every banked mode hung. SHD32.DLL never polls it. */
            return n9->wregs[off >> 2] | 0x100;
        case 0x14:
            return n9->wregs[0x10 >> 2];
        case 0x3c:
            return n9->wregs[0x38 >> 2];
        case 0x54:
            return 0;
        default:
            return n9->wregs[off >> 2];
    }
}

static void
n9_w_write(n9_t *n9, uint32_t off, uint32_t val, uint32_t bmask)
{
    uint32_t old;

    off &= 0xfc;
    if (off == 0x14)
        off = 0x10;
    if (off == 0x3c)
        off = 0x38;
    old = n9->wregs[off >> 2];
    val = (old & ~bmask) | (val & bmask);
    n9->wregs[off >> 2] = val;

    if (n9_do_log > 1)
        n9_log("N9: W[%02X] = %08X\n", off, val);

    if ((off == 0x04) || (off == 0x08))
        n9_recalc_mw(n9, 0);
    else if ((off == 0x2c) || (off == 0x30))
        n9_recalc_mw(n9, 1);
}

static uint32_t
n9_i_read(n9_t *n9, uint32_t off)
{
    off &= 0xfc;

    switch (off) {
        case 0x00:
            return n9->gintp | ((n9->dregs[DE_INTP >> 2] & 3) << 8);
        case 0x04:
            return n9->gintm;
        case 0x80 ... 0xb0:
            return n9_cfg_read(n9, off - 0x80);
        case 0xb4 ... 0xc0:
            return n9->bios_scratch[(off - 0xb4) >> 2];
        case 0xd0 ... 0xec:
            return n9_dma_reg_read(n9, off);
        default:
            return 0;
    }
}

static void
n9_i_write(n9_t *n9, uint32_t off, uint32_t val, uint32_t bmask)
{
    off &= 0xfc;

    switch (off) {
        case 0x00:
            n9->gintp &= ~(val & bmask & 3);
            n9_update_irq(n9);
            break;
        case 0x04:
            n9->gintm = (n9->gintm & ~bmask) | (val & bmask);
            n9_update_irq(n9);
            break;
        case 0x80 ... 0xb0:
            n9_cfg_write(n9, off - 0x80, val, bmask);
            break;
        case 0xb4 ... 0xc0:
            n9->bios_scratch[(off - 0xb4) >> 2] = (n9->bios_scratch[(off - 0xb4) >> 2] & ~bmask) | (val & bmask);
            break;
        case 0xd0 ... 0xec:
            n9_dma_reg_write(n9, off, (n9->dma_regs[(off - 0xd0) >> 2] & ~bmask) | (val & bmask));
            break;
        default:
            break;
    }
}

/* The register blocks decode 256-byte aligned ranges anywhere -- the BIOS
   moves them all into A0000-A04FF to reach them from real mode -- so several
   may share a 4 KB page: every block's mapping goes to one dispatcher. */
static n9_blk_t *
n9_blk_find(n9_t *n9, uint32_t addr)
{
    /* RBASE_C last: Number Nine's driver points it at the interrupt block's
       address (+32 KB), where the interrupt block must answer. */
    static const int order[5] = { 0, 1, 2, 4, 3 };

    for (int j = 0; j < 5; j++) {
        n9_blk_t *b = &n9->blk[order[j]];

        if (b->enabled && (addr >= b->base) && (addr < (b->base + b->size)))
            return b;
    }
    return NULL;
}

static uint32_t
n9_blk_readl_int(n9_t *n9, uint32_t addr, int *hit)
{
    n9_blk_t *b = n9_blk_find(n9, addr);
    uint32_t  off;

    *hit = !!b;
    if (!b)
        return 0xffffffff;
    off = addr - b->base;
    switch (b->blk) {
        case 0:
            return n9_g_read(n9, off);
        case 1:
            return n9_w_read(n9, off);
        case 2:
            return n9_de_read(n9, off);
        case 3:
            return 0; /* RBASE_C: nothing known behind it */
        default:
            return n9_i_read(n9, off);
    }
}

static int
n9_blk_write_int(n9_t *n9, uint32_t addr, uint32_t val, uint32_t bmask)
{
    n9_blk_t *b = n9_blk_find(n9, addr);
    uint32_t  off;

    if (!b)
        return 0;
    off = (addr - b->base) & ~3;
    switch (b->blk) {
        case 0:
            n9_g_write(n9, off, val, bmask);
            break;
        case 1:
            n9_w_write(n9, off, val, bmask);
            break;
        case 2:
            if (n9->dl_qn && ((off & 0xfc) != DE_DL_ADR) && ((off & 0xfc) != DE_DL_CNTRL) && (off != DE_INTP) && (off != DE_INTM))
                n9_dlp_flush(n9);
            n9_de_write(n9, off, val, bmask);
            break;
        case 3:
            break;
        default:
            n9_i_write(n9, off, val, bmask);
            break;
    }
    return 1;
}

/* An address in a register page that no block decodes: VGA memory, if the
   page lies there. */
static int
n9_blk_vga(n9_t *n9, uint32_t addr)
{
    return !n9->extvga && (addr >= 0xa0000) && (addr < 0xc0000) && (n9->vga_ctrl & VC_VGA_EN) && (n9->vga_ctrl & VC_MEM_EN);
}

static uint8_t
n9_blk_readb(uint32_t addr, void *priv)
{
    n9_t    *n9 = (n9_t *) priv;
    int      hit;
    uint32_t v  = n9_blk_readl_int(n9, addr & ~3, &hit);

    if (!hit)
        return n9_blk_vga(n9, addr) ? svga_read(addr, &n9->svga) : 0xff;
    return v >> ((addr & 3) << 3);
}

static uint16_t
n9_blk_readw(uint32_t addr, void *priv)
{
    n9_t    *n9 = (n9_t *) priv;
    int      hit;
    uint32_t v  = n9_blk_readl_int(n9, addr & ~3, &hit);

    if (!hit)
        return n9_blk_vga(n9, addr) ? svga_readw(addr, &n9->svga) : 0xffff;
    return v >> ((addr & 2) << 3);
}

static uint32_t
n9_blk_readl(uint32_t addr, void *priv)
{
    n9_t    *n9 = (n9_t *) priv;
    int      hit;
    uint32_t v  = n9_blk_readl_int(n9, addr & ~3, &hit);

    if (!hit)
        return n9_blk_vga(n9, addr) ? svga_readl(addr, &n9->svga) : 0xffffffff;
    return v;
}

static void
n9_blk_writeb(uint32_t addr, uint8_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;
    int   sh = (addr & 3) << 3;

    if (!n9_blk_write_int(n9, addr & ~3, (uint32_t) val << sh, 0xffu << sh) && n9_blk_vga(n9, addr))
        svga_write(addr, val, &n9->svga);
}

static void
n9_blk_writew(uint32_t addr, uint16_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;
    int   sh = (addr & 2) << 3;

    if (!n9_blk_write_int(n9, addr & ~3, (uint32_t) val << sh, 0xffffu << sh) && n9_blk_vga(n9, addr))
        svga_writew(addr, val, &n9->svga);
}

static void
n9_blk_writel(uint32_t addr, uint32_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    if (!n9_blk_write_int(n9, addr & ~3, val, 0xffffffff) && n9_blk_vga(n9, addr))
        svga_writel(addr, val, &n9->svga);
}

/* ------------------------------------------------------------------------ */
/* Decode.                                                                   */
/* ------------------------------------------------------------------------ */
static void
n9_set_blk(n9_t *n9, int blk, uint32_t base, uint32_t enable)
{
    n9_blk_t *b = &n9->blk[blk];

    uint32_t  start;
    uint32_t  end;

    b->base    = base & 0xffffff00;
    b->enabled = (n9->pci_regs[0x04] & PCI_COMMAND_MEM) && n9_c1_en(n9, enable, b->base & ~0xfff, b->size + 0x1000) && b->base;
    if (b->enabled) {
        start = b->base & ~0xfff;
        end   = (b->base + b->size + 0xfff) & ~0xfff;
        mem_mapping_set_addr(&b->mapping, start, end - start);
    } else
        mem_mapping_disable(&b->mapping);
}

static void
n9_update_mappings(n9_t *n9)
{
    svga_t  *svga = &n9->svga;
    int      io   = !!(n9->pci_regs[0x04] & PCI_COMMAND_IO);
    int      mem  = !!(n9->pci_regs[0x04] & PCI_COMMAND_MEM);
    int      vga  = !!(n9->vga_ctrl & VC_VGA_EN);
    uint32_t xyw  = n9->dregs[DE_XYW_AD >> 2];
    uint32_t xysz;

    /* I/O configuration block. */
    if (n9->io_mapped) {
        io_removehandler(n9->io_base, 0x100, n9_io_inb, n9_io_inw, n9_io_inl, n9_io_outb, n9_io_outw, n9_io_outl, n9);
        n9->io_mapped = 0;
    }
    n9->io_base = n9->bar[n9->bar_io] & 0xff00;
    if (io && n9->io_base) {
        io_sethandler(n9->io_base, 0x100, n9_io_inb, n9_io_inw, n9_io_inl, n9_io_outb, n9_io_outw, n9_io_outl, n9);
        n9->io_mapped = 1;
    }

    /* VGA. */
    if (n9->vga_io_mapped) {
        io_removehandler(0x03c0, 0x0020, n9_vga_in, NULL, NULL, n9_vga_out, NULL, NULL, n9);
        n9->vga_io_mapped = 0;
    }
    if ((n9->type == N9_I128) || n9->extvga)
        vga = 0; /* Series 1, Series 2 EXTVGA: the CL-GD5424 is the VGA */
    if (io && vga) {
        io_sethandler(0x03c0, 0x0020, n9_vga_in, NULL, NULL, n9_vga_out, NULL, NULL, n9);
        n9->vga_io_mapped = 1;
    }
    if (mem && vga && (n9->vga_ctrl & VC_MEM_EN)) {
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
        }
    } else
        mem_mapping_disable(&svga->mapping);

    /* Register blocks. */
    n9_set_blk(n9, 0, n9->rbase_g, C1_EG);
    n9_set_blk(n9, 1, n9->rbase_w, C1_EW);
    n9_set_blk(n9, 2, n9->rbase_d, C1_ED);
    n9_set_blk(n9, 3, n9->rbase_c, C1_EC);
    n9_set_blk(n9, 4, n9->rbase_i, C1_EI);

    /* Memory windows. */
    n9_recalc_mw(n9, 0);
    n9_recalc_mw(n9, 1);

    /* XY window. */
    xysz        = 0x1000u << ((xyw >> 8) & 0x0f);
    n9->xy_base = xyw & 0xfffff000 & ~(xysz - 1);
    n9->xy_size = xysz;
    if (mem && n9_c1_en(n9, C1_EXA, n9->xy_base, xysz) && n9->xy_base)
        mem_mapping_set_addr(&n9->xy_mapping, n9->xy_base, xysz);
    else
        mem_mapping_disable(&n9->xy_mapping);

    /* Expansion ROM. */
    if (mem && (n9->pci_regs[0x30] & 0x01) && n9->rom_base)
        mem_mapping_set_addr(&n9->bios_rom.mapping, n9->rom_base, n9->rom_size);
    else
        mem_mapping_disable(&n9->bios_rom.mapping);
}

/* ------------------------------------------------------------------------ */
/* PCI configuration.                                                        */
/* ------------------------------------------------------------------------ */
static uint8_t
n9_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    n9_t   *n9 = (n9_t *) priv;
    uint8_t ret;

    if (func)
        return 0xff;

    switch (addr) {
        case 0x10 ... 0x27: {
            int bar = (addr - 0x10) >> 2;

            ret = n9->bar[bar] >> ((addr & 3) << 3);
            break;
        }
        case 0x30:
            ret = (n9->rom_base & 0xff) | (n9->pci_regs[0x30] & 1);
            break;
        case 0x31 ... 0x33:
            ret = n9->rom_base >> ((addr & 3) << 3);
            break;
        default:
            ret = n9->pci_regs[addr];
            break;
    }

    return ret;
}

static void
n9_pci_write_bar(n9_t *n9, int bar, int addr, uint8_t val)
{
    int      sh = (addr & 3) << 3;
    uint32_t v  = (n9->bar[bar] & ~(0xffu << sh)) | ((uint32_t) val << sh);
    uint32_t low;

    if (!n9->bar_mask[bar]) {
        n9->bar[bar] = 0;
        return;
    }
    low          = n9->bar[bar] & ~n9->bar_mask[bar]; /* type bits */
    n9->bar[bar] = (v & n9->bar_mask[bar]) | low;

    /* Base address writes are shadowed into the chip's decode registers. */
    if (bar == 0)
        n9->wregs[0x04 >> 2] = n9->bar[0] & 0xfffff000;
    else if (bar == 1)
        n9->wregs[0x2c >> 2] = n9->bar[1] & 0xfffff000;
    else if (bar == 2)
        n9->dregs[DE_XYW_AD >> 2] = (n9->dregs[DE_XYW_AD >> 2] & 0xf00) | (n9->bar[2] & 0xfffff000);
    else if (bar == n9->bar_reg) {
        uint32_t b = n9->bar[bar] & 0xffff0000;

        n9->rbase_g = b;
        n9->rbase_w = b + 0x2000;
        n9->rbase_d = b + 0x4000;
        n9->rbase_c = b + 0x6000;
        n9->rbase_i = b + 0x8000;
    }
}

static void
n9_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    if (func)
        return;

    switch (addr) {
        case 0x04:
            n9->pci_regs[0x04] = val & (n9->type == N9_T2R4 ? 0x27 : 0x23);
            n9_update_mappings(n9);
            break;
        case 0x05:
            n9->pci_regs[0x05] = val & 0x01;
            break;
        case 0x07:
            n9->pci_regs[0x07] &= ~(val & 0xf8);
            break;
        case 0x0c:
        case 0x0d:
            n9->pci_regs[addr] = val;
            break;
        case 0x10 ... 0x27:
            n9_pci_write_bar(n9, (addr - 0x10) >> 2, addr, val);
            n9_update_mappings(n9);
            break;
        case 0x30:
            n9->pci_regs[0x30] = val & 0x01;
            n9_update_mappings(n9);
            break;
        case 0x31 ... 0x33: {
            int sh       = (addr & 3) << 3;
            n9->rom_base = ((n9->rom_base & ~(0xffu << sh)) | ((uint32_t) val << sh)) & ~(n9->rom_size - 1);
            n9->rbase_e  = (n9->rom_base & 0xffff8000) | (n9->rbase_e & 7);
            n9_update_mappings(n9);
            break;
        }
        case 0x3c:
            n9->pci_regs[0x3c] = val;
            break;
        case 0x88 ... 0x8b:
            if (n9->agp)
                n9->pci_regs[addr] = (addr == 0x88) ? (val & 0x03) : ((addr == 0x89) ? (val & 0x03) : ((addr == 0x8b) ? val : 0));
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------ */
/* Device.                                                                   */
/* ------------------------------------------------------------------------ */
static void
n9_reset_regs(n9_t *n9)
{
    n9->vga_ctrl = 0;
    n9->config1  = (n9->config1 & 0x04) | C1_EE;
    n9->gintm    = 0;
    n9->gintp    = 0;
    memset(n9->gregs, 0, sizeof(n9->gregs));
    memset(n9->dregs, 0, sizeof(n9->dregs));
    n9->wregs[0x08 >> 2] = 0x0d; /* windows decode their whole BAR */
    n9->wregs[0x30 >> 2] = 0x0d;
    n9->wregs[0x24 >> 2] = 0xffffffff;
    n9->wregs[0x4c >> 2] = 0xffffffff;
    n9->dregs[DE_MASK >> 2] = 0xffffffff;
    n9->xfer.active = 0;
    if (n9->type == N9_T2R4) {
        n9->dma_regs[(0xe4 - 0xd0) >> 2] = 0x1fffff; /* bus master: every trigger masked */
        n9->dma_regs[(0xe0 - 0xd0) >> 2] = 0;
    }
}

static void
n9_reset(void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    n9->pci_regs[0x04] = 0x20;
    for (int i = 0; i < 6; i++)
        n9->bar[i] &= ~n9->bar_mask[i];
    n9->rom_base       = 0;
    n9->pci_regs[0x30] = 0;
    n9->rbase_g = n9->rbase_w = n9->rbase_d = n9->rbase_c = n9->rbase_i = 0;
    n9_reset_regs(n9);
    n9_update_mappings(n9);
}

static void *
n9_init(const device_t *info)
{
    n9_t       *n9 = calloc(1, sizeof(n9_t));
    svga_t     *svga;
    const char *bios_fn;
    int         memory;
    int         bios_local;
    uint16_t    subsys;

    n9->type   = info->local & 0xff;
    n9->extvga = !!(info->local & N9_EXTVGA);
    n9->agp  = !!(info->flags & DEVICE_AGP);

    bios_fn    = device_get_bios_file(info, device_get_config_bios("bios"), 0);
    bios_local = device_get_bios_local(info, device_get_config_bios("bios"));
    memory     = device_get_config_int("memory");

    n9->wram = (n9->type == N9_T2R) && (bios_local & N9_BIOS_WRAM);

    n9->vram_size = memory << 20;
    n9->vram_mask = n9->vram_size - 1;

    n9->rom_size = (n9->type == N9_T2R4) ? 0x10000 : 0x8000;
    rom_init(&n9->bios_rom, bios_fn, 0xc0000, n9->rom_size, n9->rom_size - 1, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&n9->bios_rom.mapping);

    video_inform_monitor(VIDEO_FLAG_TYPE_SPECIAL, n9->agp ? &timing_n9_agp : &timing_n9_pci, video_monitor_pending);

    svga_init(info, &n9->svga, n9, n9->vram_size, n9_recalctimings, n9_vga_in, n9_vga_out, NULL, NULL);
    svga                    = &n9->svga;
    svga->decode_mask       = n9->vram_mask;
    svga->vram_display_mask = n9->vram_mask;
    svga->vblank_start      = n9_vblank_start;
    if (n9->type == N9_T2R4)
        svga->line_callback = n9_line_callback;
    if (n9->type == N9_I128) {
        /* Series 1: a TI TVP3025 (XFree86's i128 driver: one bank of VRAM ->
           TVP3025, two banks -> IBM RGB528), its index and data registers at
           RBASE_G +18h/+1Ch. */
        svga->ramdac            = device_add(&tvp3025_ramdac_device);
        svga->dac_hwcursor_draw = tvp3020_hwcursor_draw;
    } else {
        /* Series 2: XFree86's i128 takes an IBM RGB528 with two banks of VRAM
           (8 MB), else an RGB526. */
        n9->dac528              = (n9->type == N9_T2R4) || ((n9->type == N9_I128_2) && (memory >= 8));
        svga->ramdac            = device_add(n9->dac528 ? &ibm_rgb528_ramdac_device : &ibm_rgb526_ramdac_device);
        svga->clock_gen         = svga->ramdac;
        svga->getclock          = ibm_rgb528_getclock;
        svga->dac_hwcursor_draw = ibm_rgb528_hwcursor_draw;
        ibm_rgb528_ramdac_set_ref_clock(svga->ramdac, svga, (n9->type == N9_T2R4) ? 37500000.0f : 25175000.0f);
    }
    mem_mapping_disable(&svga->mapping);

    for (int i = 0; i < 5; i++) {
        static const uint32_t sizes[5] = { 0x100, 0x100, 0x200, 0x100, 0x100 };

        n9->blk[i].n9   = n9;
        n9->blk[i].blk  = i;
        n9->blk[i].size = sizes[i];
        mem_mapping_add(&n9->blk[i].mapping, 0, 0, n9_blk_readb, n9_blk_readw, n9_blk_readl,
                        n9_blk_writeb, n9_blk_writew, n9_blk_writel, NULL, MEM_MAPPING_EXTERNAL, n9);
        mem_mapping_disable(&n9->blk[i].mapping);
    }
    for (int i = 0; i < 2; i++) {
        n9->mw[i].n9  = n9;
        n9->mw[i].idx = i;
        mem_mapping_add(&n9->mw[i].mapping, 0, 0, n9_mw_readb, n9_mw_readw, n9_mw_readl,
                        n9_mw_writeb, n9_mw_writew, n9_mw_writel, NULL, MEM_MAPPING_EXTERNAL, &n9->mw[i]);
        mem_mapping_disable(&n9->mw[i].mapping);
    }
    mem_mapping_add(&n9->xy_mapping, 0, 0, n9_xy_readb, n9_xy_readw, n9_xy_readl,
                    n9_xy_writeb, n9_xy_writew, n9_xy_writel, NULL, MEM_MAPPING_EXTERNAL, n9);
    mem_mapping_disable(&n9->xy_mapping);

    /* PCI configuration space. */
    n9->pci_regs[0x00] = 0x5d;
    n9->pci_regs[0x01] = 0x10;
    if (n9->type == N9_T2R4) {
        n9->pci_regs[0x02] = 0x48;
        n9->pci_regs[0x03] = 0x53;
    } else if (n9->type == N9_I128) {
        n9->pci_regs[0x02] = 0x09;
        n9->pci_regs[0x03] = 0x23;
    } else if (n9->type == N9_I128_2) {
        n9->pci_regs[0x02] = 0x39;
        n9->pci_regs[0x03] = 0x23;
    } else {
        n9->pci_regs[0x02] = 0x3d;
        n9->pci_regs[0x03] = 0x49;
    }
    n9->pci_regs[0x04] = 0x20;
    n9->pci_regs[0x06] = (n9->type == N9_T2R4) ? 0xb0 : 0x80;
    n9->pci_regs[0x07] = 0x02;
    n9->pci_regs[0x08] = 0x00; /* revision */
    n9->pci_regs[0x09] = 0x00;
    n9->pci_regs[0x0a] = 0x00; /* VGA */
    n9->pci_regs[0x0b] = 0x03;
    n9->pci_regs[0x3d] = 0x01;

    /* Subsystem: the memory size strap X.Org and the drivers read. */
    if (n9->type == N9_T2R4)
        subsys = ((memory >> 2) - 1) & 7;
    else if (n9->type == N9_I128)
        subsys = 0; /* Series 1: nothing reads it */
    else if (n9->type == N9_I128_2)
        /* Series 2: Number Nine's NT4 miniport (N9I128V2.SYS 4.102.30, I128_dac_type) names the
           DAC from the subsystem ID: 0Ah or 0Bh an RGB528, anything else an RGB526, and programs
           the RGB528's 128-bit pixel port only then. So the 8 MB board (RGB528, XFree86's two-bank
           rule) reports 0Ah and the 4 MB one 0 (the values inferred; what 0Ah/0Bh tell apart is
           unknown). */
        subsys = n9->dac528 ? 0x0a : 0x00;
    else
        /* Bits 2:0 the memory size, bit 4 SGRAM: Windows 2000's n9i3d.sys
           (5.01.104, also Number Nine's own) names the DAC "IBM RGB526
           SGRAM" with bit 4 set and "... WRAM" without (inferred from the
           miniport; Win2000 showed WRAM for the SGRAM board before). */
        subsys = ((memory >= 8) ? 0x04 : 0x00) | ((bios_local & N9_BIOS_WRAM) ? 0x00 : 0x10);
    n9->pci_regs[0x2c] = 0x5d;
    n9->pci_regs[0x2d] = 0x10;
    n9->pci_regs[0x2e] = subsys & 0xff;
    n9->pci_regs[0x2f] = subsys >> 8;

    if (n9->type == N9_T2R4) {
        /* BAR0/1 32 MB windows (prefetchable), BAR2 (18h) 4 KB XY window, 1Ch reserved,
           BAR3 (20h) 64 KB registers, BAR4 (24h) 256 bytes of I/O, 64 KB ROM. */
        n9->bar_mask[0] = 0xfe000000;
        n9->bar_mask[1] = 0xfe000000;
        n9->bar_mask[2] = 0xfffff000;
        n9->bar_mask[3] = 0;
        n9->bar_mask[4] = 0xffff0000;
        n9->bar_mask[5] = 0xffffff00;
        n9->bar[0]      = 0x08;
        n9->bar[1]      = 0x08;
        n9->bar[5]      = 0x01;
        n9->bar_reg     = 4;
        n9->bar_io      = 5;
        if (n9->agp) {
            n9->pci_regs[0x34] = 0x80;
            n9->pci_regs[0x80] = 0x02;
            n9->pci_regs[0x82] = 0x10; /* AGP 1.0 */
            n9->pci_regs[0x84] = 0x03; /* 1x, 2x */
            n9->pci_regs[0x85] = 0x02; /* sideband */
            n9->pci_regs[0x87] = 0x0f;
        } else
            n9->pci_regs[0x06] = 0x80;
    } else if (n9->type == N9_I128) {
        /* Series 1 (VGADOC's IMAGINE.TXT, XFree86's i128 probe): BAR0/1 the
           memory windows, as large as the memory (bits 31:22 for 4 MB), BAR2
           and BAR3 the XY windows A and B (4 MB), BAR4 64 KB registers,
           BAR5 256 bytes of I/O, 32 KB ROM. */
        n9->bar_mask[0] = ~((uint32_t) (memory << 20) - 1);
        n9->bar_mask[1] = ~((uint32_t) (memory << 20) - 1);
        n9->bar_mask[2] = 0xffc00000;
        n9->bar_mask[3] = 0xffc00000;
        n9->bar_mask[4] = 0xffff0000;
        n9->bar_mask[5] = 0xffffff00;
        n9->bar[0]      = 0x08;
        n9->bar[1]      = 0x08;
        n9->bar[5]      = 0x01;
        n9->bar_reg     = 4;
        n9->bar_io      = 5;
    } else {
        /* BAR0/1 32 MB windows, BAR2 4 MB XY window, BAR3 (1Ch) a reserved
           memory BAR that still requests space (XYW_AD[B]: 4-32 MB by CJ[7:6],
           4 MB at CJ 00) and decodes nothing here,
           BAR4 64 KB registers, BAR5 256 bytes of I/O, 32 KB expansion ROM.
           BAR3 must be sized: NT4's VideoPortGetAccessRanges packs the BARs
           it finds, and n9i3d.sys maps ranges 4 and 5 as the registers and
           the I/O -- with BAR3 empty they were range 3 and 4, range 5 was
           empty, VideoPortGetDeviceBase failed and FindAdapter gave up. */
        n9->bar_mask[0] = 0xfe000000;
        n9->bar_mask[1] = 0xfe000000;
        n9->bar_mask[2] = 0xffc00000;
        n9->bar_mask[3] = 0xffc00000;
        n9->bar_mask[4] = 0xffff0000;
        n9->bar_mask[5] = 0xffffff00;
        n9->bar[5]      = 0x01;
        n9->bar_reg     = 4;
        n9->bar_io      = 5;
    }

    /* Straps. ID: BASE0/BASE1 32 MB, DDEN per memory, banks, ROM size, VGA
       class, EPROM enabled, interrupt capable. */
    if (n9->type == N9_T2R4) {
        /* HBT (bit 3) is the host bus strap: 0 AGP, 1 PCI (the
           BIOS signs on "on AGP" with it clear). */
        n9->id = 0x0003 /* rev */ | (n9->agp ? 0 : 0x08) | (3 << 6) | (2 << 8) | (3 << 11) | (1 << 21) | (1 << 27) | (1u << 30);
        n9->config2 = 0x00000002 | 0x00000f00 | 0x00030000 | 0x00100000;
    } else if (n9->type == N9_I128) {
        /* Revision 0 (XFree86: no internal VGA, no VGA_CTL), ID[7:6] the
           windows' size (SuperProbe reads them as the memory size: 0 = 4 MB),
           the memory as Number Nine's Win95 drivers (I128.DRV, 1.04 and
           Windows 95's own) and BIOS 3.02.01 read it: 2 MB, doubled by bit 15
           and again by bit 10 (two banks), so 4 MB is bit 15 alone (with bit
           15 clear Windows 95 showed 2 MB). The rest as the T2R's straps
           (inferred). CONFIG1 bit 2 (ONE28) set: 128-bit pixel bus. */
        n9->id = 0x0000 | (((memory >= 8) ? 1 : 0) << 6) | 0x8000 | ((memory >= 8) ? 0x0400 : 0) | (3 << 11) | (1 << 27) | (1u << 30);
        n9->config2 = 0x00000f00 | 0x00030000 | 0x00100000;
    } else if (n9->type == N9_I128_2) {
        /* Revision 1: an internal VGA (XFree86: ID[2:0] > 0). The memory size
           as BIOS 3.02.01 reads it (C000:6355h): 2 MB, doubled by bit 10
           (two banks) and again by bit 15 -- 4 MB bit 15 alone, so XFree86's
           "bit 10: RGB528" holds; bits 7:6 32 MB windows as the T2R's; VRAM
           (bits 9:8 0). All inferred. */
        n9->id = 0x0001 | (3 << 6) | 0x8000 | ((memory >= 8) ? 0x0400 : 0) | (3 << 11) | (1 << 27) | (1u << 30);
        n9->config2 = 0x10 | 0x00000f00 | 0x00030000 | 0x00100000;
    } else {
        n9->id = 0x0001 /* rev: REV3D.DRV balances its stack only for 0 or 1 */ | (3 << 6) | ((n9->wram ? 1 : 2) << 8) | (3 << 11) | (0 << 13) | (0 << 21) | (1 << 27) | (1u << 30);
        if (memory >= 8)
            n9->id |= 0x0400; /* two banks */
        n9->config2 = (n9->wram ? 0x00000000 : 0x00000002) | 0x10 | 0x00000f00 | 0x00030000 | 0x00100000;
    }
    n9->config1 = 0x04; /* 128-bit pixel bus */
    n9->rbase_e = 0;

    n9->i2c     = i2c_gpio_init("ddc_n9");
    n9->ddc_dev = ddc_init(i2c_gpio_get_bus(n9->i2c));

    n9_reset_regs(n9);

    pci_add_card(n9->agp ? PCI_ADD_AGP : PCI_ADD_NORMAL, n9_pci_read, n9_pci_write, n9, &n9->slot);

    if (n9->type == N9_I128) {
        /* The board's VGA: a CL-GD5424 with 512 KB (the real card's VESA
           report lists no mode needing more), drawing through the TVP3025's
           VGA port; its ports and memory are always decoded here. */
        n9->cl     = gd5424_companion_add(512);
        n9->clsvga = gd54xx_companion_svga(n9->cl);
        io_sethandler(0x03b0, 0x0030, n9_s1_vga_in, NULL, NULL, n9_s1_vga_out, NULL, NULL, n9);
        video_inform_monitor(VIDEO_FLAG_TYPE_SPECIAL, &timing_n9_pci, video_monitor_pending);
        svga->override = 1;
    } else if (n9->extvga) {
        /* Series 2 EXTVGA: the same CL-GD5424 path (512 KB inferred, as the Series 1's), the
           RGB526 keeping 3C6h-3C9h. */
        n9->cl     = gd5424_companion_add(512);
        n9->clsvga = gd54xx_companion_svga(n9->cl);
        io_sethandler(0x03b0, 0x0030, n9_s2x_vga_in, NULL, NULL, n9_s2x_vga_out, NULL, NULL, n9);
        video_inform_monitor(VIDEO_FLAG_TYPE_SPECIAL, &timing_n9_pci, video_monitor_pending);
        svga->override = 1;
    }

    n9_update_mappings(n9);

    n9_log("N9: %s, %i MB %s\n", info->name, memory, n9->wram ? "WRAM" : "SGRAM");
    n9_dbg = n9;
    debug_cmd_set_device_hook(n9_debug_hook);

    return n9;
}

static void
n9_close(void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    debug_cmd_set_device_hook(NULL);
    if (n9_dbg == n9)
        n9_dbg = NULL;
    ddc_close(n9->ddc_dev);
    i2c_gpio_close(n9->i2c);
    svga_close(&n9->svga);
    free(n9);
}

static void
n9_speed_changed(void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    svga_recalctimings(&n9->svga);
}

static void
n9_force_redraw(void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    n9->svga.fullchange = n9->svga.monitor->mon_changeframecount;
}

static int
n9_t2r_available(void)
{
    return rom_present(BIOS_T2R_SGRAM) || rom_present(BIOS_T2R_WRAM);
}

static int
n9_t2r4_available(void)
{
    return rom_present(BIOS_T2R4_30604) || rom_present(BIOS_T2R4_30600);
}

static int
n9_i128_available(void)
{
    return rom_present(BIOS_I128_10204);
}

static const device_config_t n9_i128_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "i128_10204",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "BIOS 1.02.04",
                .internal_name = "i128_10204",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_I128_10204, "" }
            },
            { .files_no = 0 }
        }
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
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static int
n9_i128_2_available(void)
{
    return rom_present(BIOS_I128_2_30201);
}

static const device_config_t n9_i128_2_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "i128_2_30201",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "BIOS 3.02.01",
                .internal_name = "i128_2_30201",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_I128_2_30201, "" }
            },
            { .files_no = 0 }
        }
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
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static int
n9_i128_2x_available(void)
{
    return rom_present(BIOS_I128_2_30103);
}

static const device_config_t n9_i128_2x_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "i128_2_30103",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "BIOS 3.01.03",
                .internal_name = "i128_2_30103",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_I128_2_30103, "" }
            },
            { .files_no = 0 }
        }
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
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t n9_t2r_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "t2r_30304",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Revolution 3D SGRAM, BIOS 3.03.04",
                .internal_name = "t2r_30304",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_T2R_SGRAM, "" }
            },
            {
                .name          = "Revolution 3D WRAM, BIOS 3.03.03",
                .internal_name = "t2r_wram_30303",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = N9_BIOS_WRAM,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_T2R_WRAM, "" }
            },
            { .files_no = 0 }
        }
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
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t n9_t2r4_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "t2r4_30604",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "BIOS 3.06.04",
                .internal_name = "t2r4_30604",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 65536,
                .flags         = 0,
                .files         = { BIOS_T2R4_30604, "" }
            },
            {
                .name          = "BIOS 3.06.00",
                .internal_name = "t2r4_30600",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 65536,
                .flags         = 0,
                .files         = { BIOS_T2R4_30600, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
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
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t n9_imagine128_pci_device = {
    .name          = "Number Nine Imagine 128",
    .internal_name = "n9_imagine128",
    .flags         = DEVICE_PCI,
    .local         = N9_I128,
    .init          = n9_init,
    .close         = n9_close,
    .reset         = n9_reset,
    .available     = n9_i128_available,
    .speed_changed = n9_speed_changed,
    .force_redraw  = n9_force_redraw,
    .config        = n9_i128_config
};

const device_t n9_imagine128_2_pci_device = {
    .name          = "Number Nine Imagine 128 Series 2",
    .internal_name = "n9_imagine128_2",
    .flags         = DEVICE_PCI,
    .local         = N9_I128_2,
    .init          = n9_init,
    .close         = n9_close,
    .reset         = n9_reset,
    .available     = n9_i128_2_available,
    .speed_changed = n9_speed_changed,
    .force_redraw  = n9_force_redraw,
    .config        = n9_i128_2_config
};

/* Beige: the Series 2 board with a CL-GD5424 VGA ("#9 I2 EXTVGA BIOS 3.01.03"). */
const device_t n9_imagine128_2x_pci_device = {
    .name          = "Number Nine Imagine 128 Series 2 (CL-GD5424 VGA)",
    .internal_name = "n9_imagine128_2x",
    .flags         = DEVICE_PCI,
    .local         = N9_I128_2 | N9_EXTVGA,
    .init          = n9_init,
    .close         = n9_close,
    .reset         = n9_reset,
    .available     = n9_i128_2x_available,
    .speed_changed = n9_speed_changed,
    .force_redraw  = n9_force_redraw,
    .config        = n9_i128_2x_config
};

const device_t n9_revolution3d_pci_device = {
    .name          = "Number Nine Revolution 3D (T2R)",
    .internal_name = "n9_revolution3d",
    .flags         = DEVICE_PCI,
    .local         = N9_T2R,
    .init          = n9_init,
    .close         = n9_close,
    .reset         = n9_reset,
    .available     = n9_t2r_available,
    .speed_changed = n9_speed_changed,
    .force_redraw  = n9_force_redraw,
    .config        = n9_t2r_config
};

const device_t n9_revolution4_pci_device = {
    .name          = "Number Nine Revolution IV (T2R4) PCI",
    .internal_name = "n9_revolution4_pci",
    .flags         = DEVICE_PCI,
    .local         = N9_T2R4,
    .init          = n9_init,
    .close         = n9_close,
    .reset         = n9_reset,
    .available     = n9_t2r4_available,
    .speed_changed = n9_speed_changed,
    .force_redraw  = n9_force_redraw,
    .config        = n9_t2r4_config
};

const device_t n9_revolution4_agp_device = {
    .name          = "Number Nine Revolution IV (T2R4) AGP",
    .internal_name = "n9_revolution4_agp",
    .flags         = DEVICE_AGP,
    .local         = N9_T2R4,
    .init          = n9_init,
    .close         = n9_close,
    .reset         = n9_reset,
    .available     = n9_t2r4_available,
    .speed_changed = n9_speed_changed,
    .force_redraw  = n9_force_redraw,
    .config        = n9_t2r4_config
};
