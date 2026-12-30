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
#include <beige/vid_vga_core.h>
#include <beige/vid_svga_render.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/plat_unused.h>
#include <beige/debug_cmd.h>
#include <beige/vid_n9_i128_3d.h>
#include "cpu.h"

/* N9_T2R and N9_T2R4 are in vid_n9_i128_3d.h */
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
    uint16_t vga_io_base; /* the VGA's ports while mapped: 3C0h-3DFh, on the new core 3B0h-3DFh */
    uint16_t vga_io_len;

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
    /* The vertical sync as the guest sees it (cgastat bit 3): its first line
       on the line counter, wrapped into the frame, and its length. */
    int      vs_line;
    int      vs_lines;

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
    /* The processor's drawing engine writes held behind a list that waits
       for vertical blank (the hardware holds the access), run in order once
       it goes on. */
    struct {
        uint32_t off;
        uint32_t val;
        uint32_t bmask;
    } wq[2048];
    int wq_n;

    int line_last_x;
    int line_last_y;
    int vb_fields; /* Series 3: vertical blanks since the last VB_INT */

    /* Beige: the Series 3's command times (e3d.timing), in tsc. */
    uint64_t busy_until; /* the end of all that was started */
    uint64_t list_start; /* the last display list's turn */
    int      dl_running; /* a list is running: it books its time as a whole */
    int      spin;       /* status reads in a row that found it busy */
    uint64_t spin_tsc;

    /* Series 2 shaded span command (op 08): the point the colour and Z
       start values refer to, taken at the first command after one of them
       was written. */
    int s2_ref_x;
    int s2_ref_y;
    int s2_ref_new;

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

    n9_3d_ctx_t e3d; /* the 3D engine (vid_n9_i128_3d.c) */

    /* Beige: on the new VGA core (vid_vga_core.c), with its hooks below. */
    int      core;
    uint32_t core_pitch;   /* DB_PTCH as the frame's lines step */
    int      core_zoom;    /* CRT_ZOOM's line repeat (lines a buffer row shows, less 1) */
    int      core_cursor;  /* the DAC's pointer, latched with the frame: on */
    int      core_frame;   /* the core's frame the pointer was latched for */
    uint32_t core_lat_adr; /* the frame's start (DB_ADR), for stereo and the line repeat */
} n9_t;

static inline n9_3d_ctx_t *n9_3d(n9_t *n9);
static inline void n9_3d_done(n9_t *n9);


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

int n9_do_log = -1;

void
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
static void n9_dlp_flush(n9_t *n9);

/* The processor reaches the frame buffer or the XY window: drawing writes
   held behind a waiting display list go first (the hardware would hold this
   access behind them). */
static inline void
n9_cpu_sync(n9_t *n9)
{
    if (n9->wq_n)
        n9_dlp_flush(n9);
}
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
        vgacore_pal_out(n9_dac_port[rs], val, n9->clsvga);
}

static uint8_t
n9_tvp_read(n9_t *n9, int rs)
{
    rs &= 7;
    if ((rs < 4) && n9->clsvga)
        (void) vgacore_pal_in(n9_dac_port[rs], n9->clsvga);
    return tvp3020_ramdac_in(rs, n9->svga.ramdac, &n9->svga);
}

/* Series 1: 3B0h-3DFh go to the CL-GD5424 but for the DAC's ports. Which
   RS2 the board drives for them is SOFT_SW bit 6: the BIOS sets it to reach
   the TVP3025's index (3C6h) and data (3C7h) registers (C000:0315, 2391h,
   23A4h; inferred from the BIOS, no documentation).
   With CONFIG1 bit 0 clear they stay with the CL-GD5424's own DAC: the BIOS
   sets the bit around each access to the TVP3025 (C000:22D2) and clears it
   around those to the GD5424's extended palette and hidden DAC register
   (C000:226A, with SR12 bit 1 set), where it keeps the monitor's power state
   and the registers to put back. Read from the TVP3025 instead, the desktop's
   palette passed for that state: the VBE/PM "on" call the Windows 3.1x driver
   makes as it leaves then copied it over the BIOS's stack. */
static int
n9_s1_own_dac(const n9_t *n9)
{
    return !(n9->config1 & 1) && n9->clsvga && (n9->clsvga->seqregs[0x12] & 0x02);
}

static void
n9_s1_vga_out(uint16_t addr, uint8_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    if ((addr >= 0x3c6) && (addr <= 0x3c9) && !n9_s1_own_dac(n9)) {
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

    if ((addr >= 0x3c6) && (addr <= 0x3c9) && !n9_s1_own_dac(n9)) {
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
        vgacore_pal_out(addr, val, n9->clsvga);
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
        (void) vgacore_pal_in(addr, n9->clsvga);
        ret = ibm_rgb528_ramdac_in(addr, 0, n9->svga.ramdac, &n9->svga);
    } else
        ret = gd54xx_companion_in(addr, n9->cl);
    if (n9_do_log > 2)
        n9_log("N9: VGA in  %03X = %02X at %04X:%08X\n", addr, ret, CS, cpu_state.pc);
    return ret;
}

static void n9_pictures(n9_t *n9);

/* On the new VGA core, after a DAC write: the DAC's width (RGB52x Misc Control 2 bit 2, TVP3025
   MCCR 1Eh bit 3) holds from the next palette write on, not from the next mode calculation. The
   palette's index needs nothing here: the RGB52x model keeps it for the core. */
static void
n9_core_dac(n9_t *n9, int rs)
{
    svga_t *svga = &n9->svga;

    if (rs >= 4) {
        if (n9->type == N9_I128)
            n9_pictures(n9);
        else
            vgacore_set_ramdac_type(svga, (ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x71) & 0x04) ? RAMDAC_8BIT : RAMDAC_6BIT);
    }
}

static void
n9_dac_write(n9_t *n9, int rs, uint8_t val)
{
    svga_t *svga = &n9->svga;

    rs &= 0x0f;
    if (n9->type == N9_I128) {
        n9_tvp_write(n9, rs, val);
        if (n9->core)
            n9_core_dac(n9, rs);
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
    if (n9->core)
        n9_core_dac(n9, rs);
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
/* On the new VGA core: the CRTC index has 6 bits and 20h-3Fh decode nothing (no extended
   CRTC registers: the old code's reading); the DAC's ports only with VGA_CTRL's VDE; the A0000
   window stays gated by VGA_CTRL after a GR06 or Misc Output write. */
static void
n9_core_out(n9_t *n9, uint16_t addr, uint8_t val)
{
    svga_t  *svga = &n9->svga;
    uint16_t a    = addr;

    if (((a & 0xfff0) == 0x3d0 || (a & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        a ^= 0x60;
    switch (a) {
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (!(n9->vga_ctrl & VC_VDE))
                return;
            ibm_rgb528_ramdac_out(a, 0, val, svga->ramdac, svga);
            n9_core_dac(n9, a & 3);
            return;
        case 0x3d4:
            val &= 0x3f;
            break;
        case 0x3d5:
            if (svga->crtcreg & 0x20)
                return;
            break;
        default:
            break;
    }
    vgacore_out(addr, val, svga);
    if (((a == 0x3cf) && (svga->gdcaddr == 6)) || (a == 0x3c2))
        n9_update_mappings(n9);
}

static uint8_t
n9_core_in(n9_t *n9, uint16_t addr)
{
    svga_t  *svga = &n9->svga;
    uint16_t a    = addr;

    if (((a & 0xfff0) == 0x3d0 || (a & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        a ^= 0x60;
    switch (a) {
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (!(n9->vga_ctrl & VC_VDE))
                return 0xff;
            return ibm_rgb528_ramdac_in(a, 0, svga->ramdac, svga);
        case 0x3d5:
            if (svga->crtcreg & 0x20)
                return 0xff;
            break;
        default:
            break;
    }
    return vgacore_in(addr, svga);
}

static void
n9_vga_out(uint16_t addr, uint8_t val, void *priv)
{
    n9_t   *n9   = (n9_t *) priv;
    svga_t *svga = &n9->svga;
    uint8_t old;

    n9_3d_done(n9); /* the VGA's own memory paths do not look at the 3D batch */
    if (n9->core) {
        n9_core_out(n9, addr, val);
        return;
    }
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

    if (n9->core)
        return n9_core_in(n9, addr);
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

/* Whether 15/16/24/32 bpp pixels go through the palette (indirect colour, sparse: each field
   indexes its palette from the top bits, the low ones 0), as the core's hicolor_lut 1 does.
   RGB52x: 16 BPP Control (0Ch) bits 7:6 B16 DCOL 00 with bit 0 SPR/CNT 0, 24 BPP Packed Control
   (0Dh) bit 0 0, 32 BPP Control (0Eh) bits 1:0 B32 DCOL 00 (RGB526 5.5); TVP3025: MCR1 bit 6, true
   colour through the palettes (TVP3020 2.6). Contiguous addressing and dynamic bypass are shown
   direct (open item). Gives the core's hicolor_lut: 1 sparse with the low index bits 0 (ZIB); 2 at
   15/16 bpp with 16 BPP Control bit 2 ZIB/LIN set, which is undefined there: taken as
   the direct path's LIN fill, the top bits repeated (inferred: Number Nine's Win9x driver sets 06h
   with an identity palette, where ZIB would make its white 248,252,248). The T2R4's DAC is its
   own, programmed as an RGB52x but undocumented: at 15/16 bpp it is taken as direct
   whatever 0Ch says (inferred: Number Nine's REV4 driver also sets 06h but loads no ramp, and its
   desktop is right only so -- as the old core shows it). */
static int
n9_core_indirect(n9_t *n9, int bpp)
{
    void *r = n9->svga.ramdac;

    if (n9->type == N9_I128)
        return !!(tvp3020_get_indexed(r, 0x18) & 0x40);
    if (bpp <= 16) {
        const uint8_t v = ibm_rgb528_ramdac_get_indexed(r, 0x0c);

        if ((n9->type == N9_T2R4) || (v & 0xc0) || (v & 0x01))
            return 0;
        return (v & 0x04) ? 2 : 1;
    }
    if (bpp == 24)
        return !(ibm_rgb528_ramdac_get_indexed(r, 0x0d) & 0x01);
    return !(ibm_rgb528_ramdac_get_indexed(r, 0x0e) & 0x03);
}

/* Series 1 and Series 2 EXTVGA: one picture reaches the monitor, the CL-GD5424's through the
   DAC's VGA port or the I128's; the other svga is kept from drawing (override). */
static void
n9_pictures(n9_t *n9)
{
    svga_t *svga = &n9->svga;
    int     vga;

    if ((n9->type != N9_I128) && !n9->extvga)
        return;
    vga = svga->ramdac ? n9_vga_shown(n9) : 1;
    if (n9->clsvga && (n9->clsvga->override != !vga)) {
        n9->clsvga->override = !vga;
        if (vga) {
            n9->clsvga->fullchange = n9->clsvga->monitor->mon_changeframecount;
            if (n9->clsvga->vgacore)
                vgacore_invalidate(n9->clsvga);
        }
    }
    if (svga->override != vga) {
        svga->override = vga;
        if (!vga) {
            svga->fullchange = svga->monitor->mon_changeframecount;
            if (n9->core)
                vgacore_invalidate(svga);
        }
    }
    if (svga->ramdac && (n9->type == N9_I128)) {
        int t = (tvp3020_get_indexed(svga->ramdac, 0x1e) & 0x08) ? RAMDAC_8BIT : RAMDAC_6BIT;

        if (n9->core)
            vgacore_set_ramdac_type(svga, t);
        else
            svga->ramdac_type = t;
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
    n9_pictures(n9);

    if (n9_vga_shown(n9)) {

        /* The VGA core drives the DAC. */
        svga->hoverride        = 0;
        svga->native_crtc      = 0;
        svga->ext_vsync_status = 0;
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
    svga->ext_vsync_status = 1;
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
    /* The vertical sync starts VFP lines into the blank and lasts CRT_VS
       lines. A front porch past the blank (VAC + VFP >= VAC + VBL): the line
       counter runs 0..VAC+VBL-1 and wraps, so the sync comes at line
       VAC + VFP - (VAC + VBL) of the next frame and the monitor sees one
       short first frame, then the usual period (inferred: a
       comparator on a wrapping counter behaves so). Number
       Nine's "Optimized" Win9x drivers 4.16P/4.17P (I2PERF.DRV) program
       1280x1024 with VBL 2, VFP 6, VS 4 (their WHQL I2.DRV has VBL 42): the
       sync at lines 4..7 of the active picture.
       svga ends the frame at vsyncstart (blit, start address reload), so the
       frame's end stays there, or at the last line when the sync wraps; the
       sync the guest sees (cgastat bit 3, port 3DAh) is n9_line_callback's,
       over vs_line..vs_line+vs_lines-1 (svga->ext_vsync_status). The blank
       events (VB_INT, DB_ADR bit 29, the flip latch, the display list's and
       the bus master's VBLANK) stay on the blank on
       the Revolution IV. A sync width of 0 counts as one line (inferred). */
    n9->vs_line  = (svga->vtotal > 0) ? (svga->vsyncstart % svga->vtotal) : 0;
    n9->vs_lines = g[G_CRT_VS >> 2] & 0xfff;
    if (n9->vs_lines < 1)
        n9->vs_lines = 1;
    if (svga->vsyncstart >= svga->vtotal)
        svga->vsyncstart = svga->vtotal - 1;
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
        n9->vs_line      *= 2;
        n9->vs_lines     *= 2;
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
    /* No border where the frame and its overscan would pass the 2048 lines
       or columns of the target buffer (1280x2048, 2048-wide modes). */
    if (svga->dispend > (2048 - 16))
        svga->monitor->mon_overscan_y = 0;
    if (svga->hdisp > (2048 - 16))
        svga->monitor->mon_overscan_x = 0;

    if (!(g[G_CRT_1CON >> 2] & 0x40) || (hac <= 0) || (vac <= 0) || (vbl <= 0) || (hbl <= 0)) {
        svga->render = svga_render_blank;
        if ((hac <= 0) || (vac <= 0) || (vbl <= 0) || (hbl <= 0)) {
            svga->hdisp      = 640;
            svga->hdisp_time = 80;
            svga->htotal     = 100;
            svga->dispend = svga->vblankstart = svga->vsyncstart = 480;
            svga->vtotal = 525;
            n9->vs_line  = 480;
            n9->vs_lines = 2;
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

/* ------------------------------------------------------------------------ */
/* The new VGA core's hooks (vid_vga_core.c).                                */
/* ------------------------------------------------------------------------ */

/* The VGA's dot clocks (Misc Output bits 2-3): the RGB52x's (its PLL, or its
   reference); the Series 1's VGA is the CL-GD5424, this svga never shows it. */
static double
n9_core_clock(svga_t *svga, int sel)
{
    n9_t *n9 = (n9_t *) svga->priv;
    float f;

    if ((n9->type == N9_I128) || !svga->clock_gen)
        return (sel & 1) ? 28322000.0 : 25175000.0;
    f = ibm_rgb528_getclock(sel, svga->clock_gen);
    if (!(f >= 1000000.0f) || (f > 1000000000.0f))
        return (sel & 1) ? 28322000.0 : 25175000.0;
    return f;
}

/* The pixel clock of the I128's own CRT (the DAC's PLL), as the old code. */
static double
n9_core_pixclk(n9_t *n9)
{
    double freq;

    if (n9->type == N9_I128)
        freq = tvp3025_getclock(n9->svga.ramdac);
    else
        freq = ibm_rgb528_getclock(2, n9->svga.clock_gen);
    if (!(freq >= 1000000.0) || (freq > 1000000000.0)) /* PLL not programmed yet */
        freq = 25175000.0;
    return freq;
}

/* The core's timing from the I128's CRT registers (rules report, CRT): the horizontal values
   count VCLKs of n9_pixels_per_vclk() pixels each, the vertical ones lines. The core counts
   8-pixel characters; what a line has past whole characters goes in ext.line_adj. */
static void
n9_core_timing(svga_t *svga)
{
    n9_t           *n9 = (n9_t *) svga->priv;
    vgacore_t      *c  = (vgacore_t *) svga->vgacore;
    const uint32_t *g  = n9->gregs;
    int             bpp;
    int             ppc;
    int             hac;
    int             hbl;
    int             hfp;
    int             hs;
    int             vac;
    int             vbl;
    int             vfp;
    int             vs;
    int             sh;
    int             hsft;
    int             pact;
    int             ptot;
    int             vtot;
    int             vss;
    double          freq;

    if (!svga->ramdac)
        return; /* svga_init(), before the RAMDAC is there */

    n9_pictures(n9);

    /* The DAC's width, as the RGB52x's Misc Control 2 bit 2 sets it (the Series 1's TVP3025:
       n9_pictures()). */
    if (n9->type != N9_I128)
        vgacore_set_ramdac_type(svga, (ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x71) & 0x04) ? RAMDAC_8BIT : RAMDAC_6BIT);

    if (n9_vga_shown(n9))
        return; /* the VGA's CRTC, as IBM's */

    if (n9->type == N9_I128)
        bpp = n9_tvp_bpp(svga->ramdac);
    else
        bpp = ibm_rgb528_ramdac_get_port_bpp(svga->ramdac);
    if (bpp < 8)
        bpp = 8;
    ppc = n9_pixels_per_vclk(n9, bpp);

    hac = g[G_CRT_HAC >> 2] & 0x3fff;
    hbl = g[G_CRT_HBL >> 2] & 0x3fff;
    hfp = g[G_CRT_HFP >> 2] & 0x3fff;
    hs  = g[G_CRT_HS >> 2] & 0x3fff;
    vac = g[G_CRT_VAC >> 2] & 0xfff;
    vbl = g[G_CRT_VBL >> 2] & 0xfff;
    vfp = g[G_CRT_VFP >> 2] & 0xfff;
    vs  = g[G_CRT_VS >> 2] & 0xfff;

    /* CRT_ZOOM 19:16 HSFT: every horizontal value shifted right, each pixel shown that many
       times wide (the old code's reading). The core repeats a dot twice at most: 4x and up
       show 2x (open item). */
    hsft = (g[G_CRT_ZOOM >> 2] >> 16) & 0x0f;
    sh   = (hsft >= 0x0f) ? 4 : (hsft >= 0x07) ? 3 : (hsft >= 0x03) ? 2 : (hsft >= 0x01) ? 1 : 0;
    n9->hzoom = 1 << sh;
    hac >>= sh;
    hbl >>= sh;
    hfp >>= sh;
    hs  >>= sh;

    n9->stereo    = !!(g[G_CRT_1CON >> 2] & 0x40000000);
    n9->core_zoom = n9->stereo ? 0 : (g[G_CRT_ZOOM >> 2] & 0x0f);
    n9->core_pitch = g[G_DB_PTCH >> 2] & 0xfffff0;
    /* A recalculation takes DB_ADR at once, as the old code's (svga->memaddr_latch). */
    n9->core_lat_adr = g[G_DB_ADR >> 2] & 0x1fffff0;

    freq = n9_core_pixclk(n9);
    svga->bpp = bpp;

    if ((hac <= 0) || (vac <= 0) || (vbl <= 0) || (hbl <= 0)) {
        /* No timing yet: a blank 640x480 at 25.175 MHz, as the old code. */
        hac  = 80;
        hbl  = 20;
        hfp  = 2;
        hs   = 12;
        ppc  = 8;
        vac  = 480;
        vbl  = 45;
        vfp  = 10;
        vs   = 2;
        freq = 25175000.0;
        n9->hzoom     = 1;
        n9->stereo    = 0;
        n9->core_zoom = 0;
        c->ext.blank  = 1;
    } else
        c->ext.blank = !(g[G_CRT_1CON >> 2] & 0x40); /* CRT_1CON bit 6: the display on */

    pact = hac * ppc;
    ptot = (hac + hbl) * ppc;
    c->dots       = 8;
    c->dot_div    = (n9->hzoom > 1) ? 2 : 1;
    c->dot_clock  = freq; /* the output dot rate: a zoomed pixel is dot_div dots */
    c->skew       = 0;
    c->ext.hmul   = 0;
    c->htotal     = ptot >> 3;
    c->hdispend   = (pact + 7) >> 3;
    if (c->hdispend > c->htotal)
        c->hdispend = c->htotal;
    c->ext.line_adj  = (ptot - (c->htotal << 3)) * c->dot_div;
    c->hblank_start  = c->hdispend;
    c->hblank_end    = 0;
    c->hblank_end_mask = 0xffff;
    c->hsync_start   = ((hac + hfp) * ppc) >> 3;
    c->hsync_end     = (c->hsync_start + ((hs * ppc) >> 3)) & 0x1f;
    svga->clock      = (cpuclock * (double) (1ULL << 32)) / freq;

    /* Vertical: lines. The sync starts VFP lines into the blank, CRT_VS lines long (the core
       sees 16 at most); a front porch past the frame's end wraps into the next frame (the old
       code's reading). CRT_1CON bit 3 INL: the counts are a field's (CRT_VAC "Vertical Field
       Active"), two fields interleaved. */
    vtot = vac + vbl;
    vss  = vac + vfp;
    if (vss >= vtot)
        vss %= vtot;
    if (vs < 1)
        vs = 1;
    c->vtotal          = vtot;
    c->vdispend        = vac;
    c->vblank_start    = vac - 1; /* the core's VGA blanking starts a line after */
    c->vblank_end      = vtot - 1;
    c->vblank_end_mask = 0xffff;
    c->vsync_start     = vss;
    c->vsync_end       = (vss + vs) & 0x0f;
    c->line_compare    = 0xffff;
    c->ext.ilace       = (g[G_CRT_1CON >> 2] & 0x08) && !n9->stereo;
    c->dscan           = (n9->core_zoom == 1);
    /* The rest of the old code's frame events: n9_line_callback's sync status and HB_INT. */
    n9->vs_line  = vss;
    n9->vs_lines = vs;

    c->ext.fb         = 1;
    c->ext.spare_disp = 1;
    c->ext.fb_start   = n9->core_lat_adr;
    c->ext.fb_step    = n9->core_pitch;
    c->ext.pix8       = 3;
    c->ext.hicolor    = (bpp > 8) ? bpp : 0;
    c->ext.hicolor_lut = (bpp > 8) ? n9_core_indirect(n9, bpp) : 0;
    c->ext.no_pas     = 1;
    c->ext.own_border = 1;
    c->ext.border_rgb = 0;
    svga->vram_display_mask = n9->vram_mask;
}

/* The DAC's pointer (RGB52x, TVP3025), latched once a frame. */
static void
n9_core_cursor(n9_t *n9, int row)
{
    svga_t          *svga = &n9->svga;
    const vgacore_t *c    = (const vgacore_t *) svga->vgacore;
    const int        dpp  = c->dot_div;
    const int        size = svga->dac_hwcursor_latch.cur_xsize;
    uint32_t         buf[64];

    if ((size <= 0) || (size > 64))
        return;
    for (int i = 0; i < size; i++) {
        const int       d    = (svga->dac_hwcursor_latch.x + i) * dpp;
        const uint32_t *cell = (d >= 0) ? vgacore_char_cell(svga, d / (c->dots * c->dot_div)) : NULL;

        buf[i] = cell ? cell[d % (c->dots * c->dot_div)] : 0;
    }
    if (n9->type == N9_I128)
        tvp3020_cursor_line(svga, row, 0, buf, size);
    else
        ibm_rgb528_cursor_line(svga, row, 0, buf, size);
    for (int i = 0; i < size; i++) {
        for (int j = 0; j < dpp; j++) {
            const int d    = (svga->dac_hwcursor_latch.x + i) * dpp + j;
            uint32_t *cell = (d >= 0) ? vgacore_char_cell(svga, d / (c->dots * c->dot_div)) : NULL;

            if (cell)
                cell[d % (c->dots * c->dot_div)] = buf[i];
        }
    }
}

/* Every display line: the DAC's pointer; and in the I128's picture, the line's address for
   CRT_ZOOM's line repeat past 2 and for line sequential stereo (CRT_1CON SM: output lines
   alternate between DB_ADR and DB_ADR2, each buffer's rows taken once), which the core's own
   frame-buffer addressing does not have. */
static int
n9_core_pointer(svga_t *svga, int line, int draw)
{
    n9_t      *n9  = (n9_t *) svga->priv;
    vgacore_t *c   = (vgacore_t *) svga->vgacore;
    int        own = 0;
    int        drow;
    int        cur;

    if (n9->core_frame != c->frame) {
        n9->core_frame              = c->frame;
        svga->dac_hwcursor_latch    = svga->dac_hwcursor;
        n9->core_cursor             = svga->dac_hwcursor_latch.ena;
    }
    if (c->ext.fb && (n9->stereo || (n9->core_zoom > 1))) {
        own = 1;
        if (!draw) {
            uint32_t a;

            if (n9->stereo)
                a = ((c->vc & 1) ? (n9->gregs[G_DB_ADR2 >> 2] & 0x1fffff0) : c->fb_latch) + (uint32_t) (c->vc >> 1) * n9->core_pitch;
            else
                a = c->fb_latch + (uint32_t) (c->vc / (n9->core_zoom + 1)) * n9->core_pitch;
            c->ma_line  = (a & n9->vram_mask) >> 2;
            c->line_pan = a & 3;
        }
    }
    drow = line - svga->dac_hwcursor_latch.y;
    cur  = n9->core_cursor && (drow >= 0) && (drow < svga->dac_hwcursor_latch.cur_ysize);
    if (draw && cur)
        n9_core_cursor(n9, drow);
    return cur || own;
}

/* The display start (DB_ADR) for the frame the core starts next. */
static void
n9_core_start(n9_t *n9, uint32_t a)
{
    vgacore_t *c = (vgacore_t *) n9->svga.vgacore;

    n9->core_lat_adr = a;
    c->ext.fb_start  = a;
}

/* The line the beam is on. */
static int
n9_beam_line(n9_t *n9)
{
    int hc;
    int vc;

    if (!n9->core)
        return n9->svga.vc;
    vgacore_beam(&n9->svga, &hc, &vc);
    return vc;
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

/* Vertical blank, as DB_ADR bit 29 (VS, "Vertical Blank Status": 0 blanked)
   and the bus master's status bit 11 report it:
   from the end of the active lines to the end of the frame. Not the sync,
   which a mode may not have at all (see n9_recalctimings). */
static inline int
n9_in_vblank(const svga_t *svga)
{
    const n9_t *n9 = (const n9_t *) svga->priv;

    if (n9->core) {
        int hc;
        int vc;

        vgacore_beam((svga_t *) svga, &hc, &vc);
        return vc >= svga->dispend;
    }
    return svga->vc >= svga->dispend;
}

static uint32_t
n9_bm_status(n9_t *n9, uint32_t set, uint32_t clr)
{
    uint32_t st = N9_BM_DMAI;

    if (n9->dl_qn)
        st |= N9_BM_DLPB;
    st |= (n9->gintp & 2) << 8; /* HBINT 9 */
    st |= (n9->gintp & 1) << 10; /* VBINT 10 */
    if (n9_in_vblank(&n9->svga))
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

    /* The 3D batch to the GPU once a frame at least (it stays in flight). */
    if (n9->e3d.pending)
        n9_3d_flush(n9_3d(n9), 0);

    /* Display start address and source select are taken at vertical blank. */
    if (n9->db_adr_pending) {
        n9->db_adr_pending = 0;
        if (!n9_vga_shown(n9) && n9->core) {
            /* The core latches ext.fb_start at the sync, which may come before the blank (a
               front porch that wraps): the frame's start is set here as well. */
            n9_core_start(n9, n9->gregs[G_DB_ADR >> 2] & 0x1fffff0);
            ((vgacore_t *) svga->vgacore)->fb_latch = n9->core_lat_adr;
        } else if (!n9_vga_shown(n9)) {
            uint32_t a = n9->gregs[G_DB_ADR >> 2] & 0x1fffff0;

            /* A flip shows lines the change tracking knows nothing of:
               redraw them all, or the other buffer's lines stay. */
            if (a != svga->memaddr_latch)
                svga->fullchange = svga->monitor->mon_changeframecount;
            svga->memaddr_latch = a;
        }
    }

    /* VB_INT; on the Series 3 once every INT_VCNT + 1 blanks. */
    if ((n9->type == N9_T2R) && (n9->vb_fields < (int) (n9->gregs[G_INT_VCNT >> 2] & 0xff)))
        n9->vb_fields++;
    else {
        n9->vb_fields = 0;
        n9->gintp |= 0x01;
    }
    n9_update_irq(n9);
    n9_bm_update(n9, n9_bm_status(n9, N9_BM_VBLANK, 0));

    n9_dlp_vblank(n9);
}

/* Every line: the vertical sync status, HB_INT, the bus master's VBLANK
   falling edge. */
static void
n9_line_callback(svga_t *svga)
{
    n9_t *n9 = (n9_t *) svga->priv;

    /* cgastat bit 3 over the sync's lines, wrapping at the frame's total
       (see n9_recalctimings); svga_poll calls this after counting the line,
       before it wraps vc at vtotal. */
    if (svga->ext_vsync_status && (svga->vtotal > 0)) {
        int vc = svga->vc;
        int d;

        if (vc >= svga->vtotal)
            vc -= svga->vtotal;
        d = vc - n9->vs_line;
        if (d < 0)
            d += svga->vtotal;
        if (d < n9->vs_lines)
            svga->cgastat |= 8;
        else
            svga->cgastat &= ~8;
    }

    /* HB_INT (GINTP bit 1): set at the horizontal blank before line INT_HCNT
       (RBASE_G + 24h, bits 11:0). Number Nine's
       NT4 4.102.26 miniport clears it and spins until it is set again. */
    if (svga->vc == (int) (n9->gregs[G_INT_HCNT >> 2] & 0xfff)) {
        n9->gintp |= 0x02;
        n9_update_irq(n9);
    }

    if ((n9->type == N9_T2R4) && (n9->bm_last & N9_BM_VBLANK) && !n9_in_vblank(svga))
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
    if (n9->core) {
        vgacore_mark(&n9->svga, addr & n9->vram_mask);
        return;
    }
    n9->svga.changedvram[(addr & n9->vram_mask) >> 12] = n9->svga.monitor->mon_changeframecount;
}

/* The 3D engine's changes, for the new VGA core. */
static void
n9_core_mark(void *svga, uint32_t addr)
{
    vgacore_mark((svga_t *) svga, addr);
}

/* The 3D engine's view of the card, as it is now (svga.vram moves when the
   GPU lane imports it). */
static inline n9_3d_ctx_t *
n9_3d(n9_t *n9)
{
    n9_3d_ctx_t *c = &n9->e3d;

    c->vram        = n9->svga.vram;
    c->changedvram = n9->core ? NULL : n9->svga.changedvram;
    c->framecount  = n9->svga.monitor ? n9->svga.monitor->mon_changeframecount : 0;
    c->core        = n9->core ? &n9->svga : NULL;
    c->mark        = n9_core_mark;
    return c;
}

/* Before the frame buffer's [a, a + len) is read or written other than by
   the 3D engine: a 3D batch drawing there (or reading there, for a write)
   is shaded and waited for. */
static inline void
n9_touch(n9_t *n9, uint32_t a, uint32_t len, int write)
{
    if (n9->e3d.pending)
        n9_3d_sync(n9_3d(n9), a, a + len, write);
}

/* Before anything that may touch any of it: the whole batch, done. */
static inline void
n9_3d_done(n9_t *n9)
{
    if (n9->e3d.pending)
        n9_3d_flush(n9_3d(n9), 1);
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

    n9_cpu_sync(mw->n9);
    if (hdf & 2)
        addr ^= 1;
    if (hdf & 4)
        addr ^= 2;
    n9_touch(mw->n9, n9_mw_addr(mw, addr), 1, 0);
    v = mw->n9->svga.vram[n9_mw_addr(mw, addr)];
    return (hdf & 1) ? n9_rev8[v] : v;
}

static uint16_t
n9_mw_readw(uint32_t addr, void *priv)
{
    n9_mw_t *mw = (n9_mw_t *) priv;
    uint32_t a  = n9_mw_addr(mw, addr);

    n9_cpu_sync(mw->n9);
    if (((a & 1) == 0) && !n9_mw_hdf(mw)) {
        n9_touch(mw->n9, a, 2, 0);
        return *(uint16_t *) &mw->n9->svga.vram[a];
    }
    return n9_mw_readb(addr, priv) | (n9_mw_readb(addr + 1, priv) << 8);
}

static uint32_t
n9_mw_readl(uint32_t addr, void *priv)
{
    n9_mw_t *mw = (n9_mw_t *) priv;
    uint32_t a  = n9_mw_addr(mw, addr);

    n9_cpu_sync(mw->n9);
    if (((a & 3) == 0) && !n9_mw_hdf(mw)) {
        n9_touch(mw->n9, a, 4, 0);
        return *(uint32_t *) &mw->n9->svga.vram[a];
    }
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

/* The Series 3's conversion: luma as it is, whatever bit 22 says, and four
   products the chip shows in its YUV table registers (58h/5Ch), red and blue
   in halves of a step, green's two parts in quarters. The formulas give
   all 1024 entries as 86Box PR 10505 read them from a card. */
static inline int
n9_s3_yuv_rv(int v)
{
    return ((v - 128) * 11231 + 2048) >> 12;
}

static inline int
n9_s3_yuv_gv(int v)
{
    return ((v - 128) * 2859 + 512) >> 10;
}

static inline int
n9_s3_yuv_bu(int u)
{
    return ((u - 128) * 14197 + 2048) >> 12;
}

static inline int
n9_s3_yuv_gu(int u)
{
    return ((u - 128) * 22086 + 8192) >> 14;
}

static uint32_t
n9_s3_yuv_rgb(int y, int u, int v)
{
    int r = (y * 2 + 1 + n9_s3_yuv_rv(v)) >> 1;
    int g = y - ((n9_s3_yuv_gv(v) + n9_s3_yuv_gu(u)) >> 2);
    int b = (y * 2 + 1 + n9_s3_yuv_bu(u)) >> 1;

    return (n9_clamp8(r) << 16) | (n9_clamp8(g) << 8) | n9_clamp8(b);
}

static uint32_t
n9_s3_yuv_table(uint32_t li)
{
    int i = li & 0xff;

    if (li & 0x200)
        return ((uint32_t) (n9_s3_yuv_gu(i) & 0x3ff) << 16) | (n9_s3_yuv_bu(i) & 0x3ff);
    return ((uint32_t) (n9_s3_yuv_gv(i) & 0x3ff) << 16) | (n9_s3_yuv_rv(i) & 0x3ff);
}

static uint32_t n9_hdf_swap_by(uint32_t hdf, uint32_t val);

static void
n9_mw_csc_write(n9_mw_t *mw, uint32_t addr, uint32_t val)
{
    n9_t    *n9   = mw->n9;
    uint32_t ctrl = n9->wregs[(mw->idx ? 0x28 : 0x00) >> 2];
    int      psz  = (ctrl >> 26) & 3;
    int      obpp = (psz == 2) ? 4 : ((psz == 1) ? 2 : ((n9->type == N9_T2R) ? 4 : 1));
    int      full = !!(ctrl & 0x400000);
    uint32_t px[2];
    int      n;
    uint32_t base;
    static int logged;

    if (!logged) {
        logged = 1;
        n9_log("N9: MW%i YUV conversion, ctrl %08X\n", mw->idx, ctrl);
    }

    if (n9->type == N9_T2R) {
        /* The host data format first (17: YUY2 from the driver), then U Y0 V Y1,
           or U Y V for 4:4:4. MWC_FCNT (50h) bit 16: U and V have a sign. */
        int sign = (n9->wregs[0x50 >> 2] & 0x10000) ? 0x80 : 0;
        int u, v;

        val   = n9_hdf_swap_by((ctrl >> 16) & 7, val);
        u     = (val & 0xff) ^ sign;
        v     = ((val >> 16) & 0xff) ^ sign;
        px[0] = n9_s3_yuv_rgb((val >> 8) & 0xff, u, v);
        px[1] = n9_s3_yuv_rgb(val >> 24, u, v);
        n     = (ctrl & 0x800000) ? 1 : 2;
        base  = (addr >> 2) * n * obpp;
    } else if (ctrl & 0x800000) { /* 4:4:4, taken as V Y U in the low three bytes */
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
        n9_touch(n9, a, obpp, 1);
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

    n9_cpu_sync(mw->n9);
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

    n9_touch(n9, a, 1, 1);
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

    n9_cpu_sync(mw->n9);
    if (n9->wregs[(mw->idx ? 0x28 : 0x00) >> 2] & 0x100000) {
        n9_mw_csc_write(mw, addr & ~3, val);
        return;
    }
    if (((a & 3) == 0) && (mask == 0xffffffff) && !n9_mw_hdf(mw)) {
        n9_touch(n9, a, 4, 1);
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
n9_de_bpp(const n9_t *n9)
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

/* Beige: the drawing engine reads its source from the 2D cache. BUF_CTRL SEN is
   two bits (3 = cache), on the Revolution IV one (bit 8; 14-9 are reserved):
   its NT driver sends large glyphs through the cache with 1. */
static int
n9_src_cache(const n9_t *n9)
{
    const int sen = (n9->dregs[DE_BUF_CTRL >> 2] >> 8) & 3;

    return (n9->type == N9_T2R4) ? (sen & 1) : (sen == 3);
}

/* Beige: the Series 3's 2D commands as measured on a card for 86Box PR 10559.
   What a command's pixels need of the registers: */
typedef struct n9_s3_draw_t {
    int      bpp;
    int      fmt; /* DSIZE */
    int      style;
    int      apat;
    int      rop;
    int      kc; /* KY_CTRL */
    int      blend;
    int      cache; /* the source is the 2D cache */
    uint32_t pbase; /* the pattern XY0 points at */
    uint32_t pm;    /* the bits of a pixel */
    uint32_t fore, back, mask, key;
    uint32_t sorg, dorg, sptch, dptch;
    int      clp;
    int      x0, y0, x1, y1; /* the clip rectangle */
    int      split;          /* it leaves two pieces, x0 to split0 and split1 to x1 */
    int      split0, split1;
} n9_s3_draw_t;

static void
n9_s3_setup(const n9_t *n9, n9_s3_draw_t *d)
{
    const uint32_t *r   = n9->dregs;
    const uint32_t  xy0 = r[DE_XY0 >> 2];

    d->bpp   = n9_de_bpp(n9);
    d->fmt   = (r[DE_BUF_CTRL >> 2] >> 24) & 3;
    d->style = r[DE_CMD_STY >> 2];
    d->apat  = r[DE_CMD_PAT >> 2] & 3;
    d->rop   = r[DE_CMD_ROP >> 2] & 0x0f;
    d->kc    = r[DE_BUF_CTRL >> 2] & 7;
    d->blend = !!(r[DE_ACNTRL >> 2] & 0x400);
    d->cache = n9_src_cache(n9);
    d->pm    = (d->bpp == 1) ? 0xff : ((d->bpp == 2) ? 0xffff : 0xffffffff);
    d->fore  = r[DE_FORE >> 2] & d->pm;
    d->back  = r[DE_BACK >> 2] & d->pm;
    d->mask  = r[DE_MASK >> 2];
    d->key   = r[DE_KEY >> 2] & d->pm & 0xffffff;
    d->sorg  = r[DE_SORG >> 2];
    d->dorg  = r[DE_DORG >> 2];
    d->sptch = r[DE_SPTCH >> 2] & 0xffff;
    d->dptch = r[DE_DPTCH >> 2] & 0xffff;
    d->clp   = r[DE_CMD_CLP >> 2] & 3;
    /* x counts in 16 bits of bytes */
    d->x0    = (int16_t) ((int16_t) (r[DE_CLPTL >> 2] >> 16) * d->bpp) / d->bpp;
    d->y0    = (int16_t) (r[DE_CLPTL >> 2] & 0xffff);
    d->x1    = (int16_t) ((int16_t) (r[DE_CLPBR >> 2] >> 16) * d->bpp) / d->bpp;
    d->y1    = (int16_t) (r[DE_CLPBR >> 2] & 0xffff);
    d->split = d->split0 = d->split1 = 0;

    if (d->cache && (d->style & 0x0c))
        d->pbase = (int16_t) (xy0 >> 16);
    else {
        d->pbase = d->sorg + (uint32_t) (int16_t) (xy0 & 0xffff) * d->sptch + (uint32_t) ((int16_t) (xy0 >> 16) * d->bpp);
        /* A one-colour pattern begins at a multiple of 16 bytes; bit 3 of XY0's
           x picks the second half for an 8x8 one. */
        if (d->apat && (d->style & 0x0c)) {
            d->pbase &= ~15;
            if ((d->apat == 1) && (xy0 & 0x80000))
                d->pbase += 8;
        }
    }
}

static inline int
n9_s3_inside(const n9_s3_draw_t *d, int x, int y)
{
    int in;

    if (d->clp < 2)
        return 1;
    in = (y >= d->y0) && (y <= d->y1) &&
         (d->split ? (((x >= d->x0) && (x <= d->split0)) || ((x >= d->split1) && (x <= d->x1))) : ((x >= d->x0) && (x <= d->x1)));
    return in != (d->clp == 3);
}

static inline uint32_t
n9_s3_dest(const n9_s3_draw_t *d, int x, int y)
{
    return d->dorg + (uint32_t) y * d->dptch + (uint32_t) (x * d->bpp);
}

/* One pixel, at (x, y) of the screen, in the frame buffer at addr. */
static void
n9_s3_pixel(n9_t *n9, const n9_s3_draw_t *d, int x, int y, uint32_t addr, uint32_t src)
{
    uint32_t dst;
    uint32_t res;

    if (!n9_s3_inside(d, x, y)) {
        n9->e3d.clipped = 1;
        return;
    }
    dst = n9_px_read(n9, addr, d->bpp);

    /* The Series 3's blender is behind every drawing command. */
    if (d->blend)
        src = n9_3d_pack(n9_3d_blend_px(&n9->e3d, n9->dregs[DE_ACNTRL >> 2], n9->dregs[DE_ALPHA >> 2], n9_3d_unpack(src, d->fmt),
                                        n9_3d_unpack(dst, d->fmt), d->fmt), d->fmt);

    /* The colour key: 4 and 5 leave out the source's or the destination's key
       colour, 6 and 7 all others. Its top bit does not count in odd bytes at
       8 bpp, nor bit 15 at 32 bpp. */
    if (d->kc & 4) {
        const uint32_t cmp   = ((d->kc & 1) ? dst : src) ^ d->key;
        const int      equal = !(cmp & ((d->bpp == 1) ? ((addr & 1) ? 0x7f : 0xff) : ((d->bpp == 4) ? 0xff7fff : 0xffff)));

        if (equal != !!(d->kc & 2))
            return;
    }

    res = n9_rop(d->rop, src, dst);
    if (d->mask != 0xffffffff) {
        /* The mask goes by the bytes of a word of memory. */
        const int      lane = (addr & 3) << 3;
        const uint32_t mask = lane ? ((d->mask >> lane) | (d->mask << (32 - lane))) : d->mask;

        res = (dst & ~mask) | (res & mask);
    }
    n9_px_write(n9, addr, res & d->pm, d->bpp);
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

    if (n9->type == N9_T2R) {
        n9_s3_draw_t d;

        n9_s3_setup(n9, &d);
        n9_s3_pixel(n9, &d, x, y, n9_s3_dest(&d, x, y), src);
        return;
    }
    if (n9_clipped(n9, x, y) || (x < 0) || (y < 0))
        return;

    addr = n9->dregs[DE_DORG >> 2] + (uint32_t) y * (n9->dregs[DE_DPTCH >> 2] & 0xffff) + (uint32_t) x * bpp;
    dst  = n9_px_read(n9, addr, bpp);

    switch (kc) {
        /* KY_CTRL: 0xx none. */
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

/* The Series 3 only comes here for a colour copy from the 2D cache; else see n9_s3_bitblt(). */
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

    if (!(style & 0x0d) && !apat && n9_src_cache(n9)) {
        /* Beige: a colour copy from the 2D cache (SEN 3), loaded through the
           XY window: XY0's x a byte offset into it, the rows packed one after
           another, w * bpp bytes each, bits swapped per byte with CMD_HDF bit 0
           (inferred: Number Nine's OS/2 2.15b driver loads each glyph's 13
           bytes so and copies them to its glyph cache line with SEN 3; read
           from the frame buffer instead, every glyph came out garbled). */
        uint32_t rowb = (uint32_t) w * bpp;

        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++) {
                uint32_t src = 0;

                for (int b = 0; b < bpp; b++) {
                    uint8_t v = n9->cache2d[(sx + j * rowb + i * bpp + b) & 0xfff];

                    if (n9->dregs[DE_CMD_HDF >> 2] & 1)
                        v = n9_rev8[v];
                    src |= (uint32_t) v << (b * 8);
                }
                n9_de_pixel(n9, dx + i * xs, dy + j * ys, src, bpp);
            }
        return;
    }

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
                /* Beige: the Series 1 too (Number Nine's OS/2 2.15b driver
                   loads each glyph at a 32-pixel slot of its 8 bpp cache line
                   and gives XY0 that pixel x). */
                int      pxs   = (!size && ((n9->type == N9_I128_2) || (n9->type == N9_I128)));
                uint32_t bitn  = ((size || pxs) ? 0 : (sx & 7)) + col;
                uint32_t a     = n9->dregs[DE_SORG >> 2] + (uint32_t) sy * (n9->dregs[DE_SPTCH >> 2] & 0xffff) +
                             (pxs ? (uint32_t) (sx * bpp) : (size ? 0 : (uint32_t) (sx >> 3))) + row * rowb + (bitn >> 3);
                int      bit;

                if (n9_src_cache(n9)) {
                    /* From the 2D cache (SEN 3), loaded through the XY window
                       while no transfer runs: XY0's x is a byte offset, the
                       rows packed one after another, bits as CMD_HDF has them. */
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

/* ------------------------------------------------------------------------ */
/* Beige: the Series 3's command times (option "timing"), as measured on an  */
/* 8 MB PCI card for 86Box PR 10505. A command is still drawn at once; the   */
/* engine only says it is busy for as long as the card would be. Host        */
/* transfers and 3D lines were not measured and take no time.                */
/* ------------------------------------------------------------------------ */
#define N9_US_LINE     0.39    /* a 2D line, */
#define N9_US_LINE_PX  0.03125 /* each pixel, */
#define N9_US_LINE_Y   0.016   /* each row further, */
#define N9_US_LINE_Y32 0.0293  /* and at 32 bpp */
#define N9_US_LIST     0.245   /* a display list's instruction, */
#define N9_US_LIST_REG 0.095   /* and each register it writes */
#define N9_US_SPIN     5.0     /* the step a waiting loop is moved on by (not the card's) */

enum { N9_2D_FILL = 0, N9_2D_BLOCK, N9_2D_FILL_DST, N9_2D_COPY, N9_2D_COPY_DST, N9_2D_STIPPLE };

/* 2D areas: a start, and for each row a time by its bytes, straight between
   the points measured. */
typedef struct {
    int    bytes;
    double us;
} n9_row_us_t;

static const double n9_2d_start_us[6] = { 0.31, 0.40, 0.31, 0.34, 0.34, 0.47 };

static const n9_row_us_t n9_2d_row_us[6][35] = {
    { /* fill */
      { 0, 0.2501 }, { 160, 0.2511 }, { 176, 0.259 }, { 256, 0.3344 }, { 260, 0.4923 }, { 336, 0.5002 }, { 384, 0.5329 }, { 512, 0.6658 },
      { 516, 0.8127 }, { 592, 0.8228 }, { 768, 0.9955 }, { 832, 1.153 }, { 1024, 1.321 }, { 1152, 1.525 }, { 1280, 1.649 }, { 4096, 5.283 } },
    { /* block fill */
      { 0, 0.2209 }, { 1024, 0.2241 }, { 1152, 0.2299 }, { 2048, 0.3359 }, { 4096, 0.6668 } },
    { /* fill that reads the destination */
      { 0, 0.2503 }, { 64, 0.2532 }, { 68, 0.2821 }, { 80, 0.2821 }, { 84, 0.3124 }, { 96, 0.3124 }, { 128, 0.3765 }, { 132, 0.5354 },
      { 144, 0.5354 }, { 176, 0.5777 }, { 256, 0.7423 }, { 260, 0.9108 }, { 288, 0.9197 }, { 384, 1.105 }, { 388, 1.272 }, { 432, 1.307 },
      { 512, 1.47 }, { 516, 1.64 }, { 560, 1.673 }, { 640, 1.836 }, { 704, 2.07 }, { 768, 2.203 }, { 832, 2.436 }, { 896, 2.565 },
      { 960, 2.801 }, { 1024, 2.931 }, { 4096, 11.69 } },
    { /* copy */
      { 0, 0.5197 }, { 112, 0.5217 }, { 116, 0.7423 }, { 128, 0.7423 }, { 132, 0.9402 }, { 224, 0.9396 }, { 228, 1.158 }, { 240, 1.158 },
      { 244, 1.37 }, { 336, 1.371 }, { 340, 1.569 }, { 352, 1.569 }, { 356, 1.779 }, { 448, 1.78 }, { 452, 1.98 }, { 464, 1.98 },
      { 468, 2.194 }, { 560, 2.198 }, { 592, 2.608 }, { 640, 2.611 }, { 704, 3.02 }, { 768, 3.022 }, { 832, 3.442 }, { 896, 3.445 },
      { 960, 3.851 }, { 1024, 4.057 }, { 1152, 4.685 }, { 1792, 6.76 }, { 2048, 8.015 }, { 4096, 15.48 } },
    { /* copy that reads the destination */
      { 0, 0.5195 }, { 80, 0.519 }, { 96, 0.5335 }, { 112, 0.5825 }, { 116, 0.743 }, { 128, 0.743 }, { 132, 1.129 }, { 208, 1.13 },
      { 224, 1.172 }, { 228, 1.33 }, { 240, 1.33 }, { 244, 1.714 }, { 320, 1.719 }, { 336, 1.76 }, { 352, 1.92 }, { 356, 2.296 },
      { 432, 2.303 }, { 448, 2.35 }, { 464, 2.509 }, { 468, 2.886 }, { 560, 2.936 }, { 576, 3.101 }, { 580, 3.476 }, { 640, 3.479 },
      { 704, 4.059 }, { 768, 4.069 }, { 832, 4.651 }, { 896, 4.704 }, { 960, 5.248 }, { 1024, 5.447 }, { 1152, 6.414 }, { 1792, 9.412 },
      { 2048, 11.13 }, { 4096, 21.72 } },
    { /* stipple */
      { 0, 0.524 }, { 256, 0.544 }, { 512, 0.881 }, { 960, 1.546 }, { 1920, 2.862 }, { 2560, 3.54 }, { 4000, 5.52 } }
};

static double
n9_2d_us(int kind, int bytes, int rows)
{
    const n9_row_us_t *p = n9_2d_row_us[kind];

    while (p[2].bytes && (bytes > p[1].bytes))
        p++;
    return n9_2d_start_us[kind] + rows * (p[0].us + (double) (bytes - p[0].bytes) * (p[1].us - p[0].us) / (p[1].bytes - p[0].bytes));
}

/* BITBLT's time, whatever the clip rectangle leaves of it: h rows of w pixels
   and, of a stipple that ends early, one of last. */
static void
n9_bitblt_time(n9_t *n9, int w, int h, int last)
{
    int style = n9->dregs[DE_CMD_STY >> 2];
    int rop   = n9->dregs[DE_CMD_ROP >> 2] & 0x0f;
    int rsrc  = !(style & 0x0d) && (((rop >> 2) ^ rop) & 3);
    int rdst  = (((rop >> 1) ^ rop) & 5) || (n9->dregs[DE_BUF_CTRL >> 2] & 0x04); /* a colour key reads it too */
    int kind;

    if (!n9->e3d.timing || (w <= 0) || (h < 0) || (!h && !last))
        return;
    if (style & 0x0c)
        kind = N9_2D_STIPPLE;
    else if (rsrc)
        kind = rdst ? N9_2D_COPY_DST : N9_2D_COPY;
    else if (rdst)
        kind = N9_2D_FILL_DST;
    else
        kind = (n9->dregs[DE_BUF_CTRL >> 2] & 0x00800000) ? N9_2D_BLOCK : N9_2D_FILL;
    n9->e3d.us += n9_2d_us(kind, w * n9_de_bpp(n9), h);
    if (last)
        n9->e3d.us += n9_2d_us(kind, last * n9_de_bpp(n9), 1) - n9_2d_start_us[kind];
}

/* Blocks of 16 bytes between the first byte of a row and byte i */
static inline int
n9_s3_blocks(uint32_t addr, int i)
{
    return (int) (((addr & 15) + i) >> 4);
}

/* Commands for which the chip reads no source. (It does for one that changes
   nothing, ROP A.) */
static inline int
n9_s3_no_source(const n9_s3_draw_t *d)
{
    return (d->style & 0x01) || (d->rop == 0x0) || (d->rop == 0x5) || (d->rop == 0xf);
}

/* The byte of a stipple's bit, counted from the pattern XY0 points at. In the
   2D cache (SEN 3, loaded through the XY window while no transfer runs) XY0's x
   is a byte offset and the bits are as CMD_HDF has them: the driver sends
   glyphs MSB first with the bit swap; it falls back to this once DirectDraw took
   its glyph cache in video memory. */
static inline int
n9_s3_stipple(n9_t *n9, const n9_s3_draw_t *d, uint32_t bit)
{
    const uint32_t a = d->pbase + (bit >> 3);
    uint8_t        b;

    if (d->cache) {
        b = n9->cache2d[a & 0xfff];
        if (n9->dregs[DE_CMD_HDF >> 2] & 1)
            b = n9_rev8[b];
    } else
        b = n9->svga.vram[a & n9->vram_mask];
    return (b >> (bit & 7)) & 1;
}

/* A pixel of an 8x8 or 32x32 colour pattern, locked to the screen; at: its first
   byte from the left of the screen. Its rows begin at multiples of 16 bytes, so
   an 8x8 one at 8 bpp has rows of 16 pixels (the drivers put it there twice). */
static uint32_t
n9_s3_tile(n9_t *n9, const n9_s3_draw_t *d, int at, int row)
{
    const int      len = (d->apat == 1) ? MAX(16, 8 * d->bpp) : (32 * d->bpp);
    const uint32_t a   = (d->pbase & ~15) + (uint32_t) (row & ((d->apat == 1) ? 7 : 31)) * d->sptch;
    uint32_t       ret = 0;

    for (int k = 0; k < d->bpp; k++)
        ret |= (uint32_t) n9_px_read(n9, a + ((at + k) & (len - 1)), 1) << (k << 3);
    return ret;
}

/* Authentic rendering: a copy through a stipple in video memory stops early on
   the card, 1024 bits into the stipple, or 1920 where a whole number of rows is
   1024 bits long, less the bits by which it starts inside 16 bytes. Rows of 64
   and 128 bits, and a stipple that starts below row 0, are complete. The bits
   used, 0 for all: */
static int
n9_s3_stipple_limit(int srow, int sx, int sy, int bpp)
{
    const int shift = (sx * bpp * 8) & 127;

    if (sy || !(128 % srow))
        return 0;
    return (((1024 % srow) || shift) ? 1024 : 1920) - shift;
}

/* and how much of a row is drawn then: the last 16 bytes are missing. */
static int
n9_s3_stipple_width(int left, int srow, int w, int x, int bpp)
{
    const int ppw = 16 / bpp;
    const int off = x & (ppw - 1);

    if (left >= srow)
        return w;
    if (left <= 0)
        return 0;
    left = (((off + left) / ppw) - 1) * ppw - off;
    return (left < 0) ? 0 : MIN(left, w);
}

/* A PLINE begins where the last command left the chip's own position: after an
   area where it was going to read next, x in bytes, which moves on so even if
   nothing is read. */
static void
n9_s3_blit_last(n9_t *n9, const n9_s3_draw_t *d, int w, int h, int dir, uint32_t srow, int limit)
{
    const uint32_t xy0   = n9->dregs[DE_XY0 >> 2];
    const uint32_t xy1   = n9->dregs[DE_XY1 >> 2];
    const int      plain = n9_s3_no_source(d);
    const int      rdst  = (((d->rop >> 1) ^ d->rop) & 5) || ((d->kc & 4) && (d->kc != 6));
    const int      row   = (int16_t) (xy1 & 0xffff) + ((dir & 1) ? (1 - h) : (h - 1)); /* the last one */
    int            x     = (int16_t) (xy0 >> 16);
    int            y     = (int16_t) (xy0 & 0xffff);
    int            dx    = (int16_t) (xy1 >> 16);

    if ((w <= 0) || (h <= 0))
        return;
    if (d->style & 0x0c) {
        /* 128 bytes, then 112 for each further turn that is full */
        const uint32_t bytes = (uint32_t) (((uint64_t) srow * h + 7) >> 3);

        x *= d->bpp;
        if (!d->apat && limit)
            x += 128;
        else if (!d->apat && (bytes >= 128))
            x += 128 + ((bytes - 128) / 112) * 112;
    } else {
        int      adj = 0;
        uint32_t daddr;

        if (dir & 2) {
            x -= w - 1;
            dx -= w - 1;
            adj = d->bpp - 1;
        }
        x     = x * d->bpp - adj;
        daddr = n9_s3_dest(d, dx, row) - adj;

        /* Block writes leave it where it is. */
        if ((d->apat != 2) && !(plain && (n9->dregs[DE_BUF_CTRL >> 2] & 0x00800000) && !rdst)) {
            /* Seven blocks of 16 bytes for each turn, and one more at the
               start. In a turn the chip copies 7, changes 8 or fills 16. */
            const int turns = n9_s3_blocks(daddr, w * d->bpp - 1) / ((!plain && !d->apat) ? 7 : (rdst ? 8 : 16)) + 1;
            const int step  = (turns * 7 + ((!d->apat && ((daddr & 15) > (uint32_t) (x & 15))) ? 0 : 1)) << 4;

            x += plain ? (step * h) : step;
        }
        if (d->apat) /* without a source it stays at the first row */
            y += ((int16_t) (xy1 & 0xffff) + (plain ? 0 : (h - 1))) & ((d->apat == 1) ? 7 : 31);
        else if (!plain)
            y += (dir & 1) ? (1 - h) : (h - 1);
    }
    n9->line_last_x = x;
    n9->line_last_y = y;
}

#define N9_S3_AHEAD 256 /* bytes, more than 9 blocks */

/* BITBLT on the Series 3 (measured on a card for 86Box PRs 10505 and 10559). */
static void
n9_s3_bitblt(n9_t *n9)
{
    n9_s3_draw_t d, head, tail;
    int          sx    = (int16_t) (n9->dregs[DE_XY0 >> 2] >> 16);
    int          sy    = (int16_t) (n9->dregs[DE_XY0 >> 2] & 0xffff);
    int          dx    = (int16_t) (n9->dregs[DE_XY1 >> 2] >> 16);
    int          dy    = (int16_t) (n9->dregs[DE_XY1 >> 2] & 0xffff);
    int          w     = (int16_t) (n9->dregs[DE_XY2 >> 2] >> 16);
    int          h     = (int16_t) (n9->dregs[DE_XY2 >> 2] & 0xffff);
    const int    full  = w;
    const int    rows  = h;
    int          dir   = n9->dregs[DE_XY3 >> 2] & 3;
    int          right = 0;
    int          adj   = 0;
    int          last  = 0;
    int          limit = 0;
    int          ys, block, stpl, byte;
    uint32_t     srow;

    if ((w <= 0) || (h <= 0))
        return;
    n9_s3_setup(n9, &d);
    stpl = d.style & 0x0c;
    if ((d.apat || stpl) && (n9_do_log > 1))
        n9_log("N9: BITBLT pattern %i style %02X src %i,%i dst %i,%i %ix%i\n", d.apat, d.style, sx, sy, dx, dy, w, h);

    /* With a right border left of the screen, and a left one that is not, two
       pieces are left: the 16 bytes that hold either border, as far as they lie
       inside of it. */
    if ((d.x1 < 0) && (d.x0 >= 0)) {
        d.split0 = d.x0 | ((16 / d.bpp) - 1);
        d.split1 = d.x1 & ~((16 / d.bpp) - 1);
        d.split  = 1;
    }
    /* A block write that leaves out the clip rectangle does the opposite, and
       only looks at x. */
    block = (n9->dregs[DE_BUF_CTRL >> 2] & 0x00800000) && (d.style & 0x01) && (d.rop == 0xc) && !(d.kc & 4);
    if (block && (d.clp == 3)) {
        d.clp = 2;
        d.y0  = -32768;
        d.y1  = 32767;
    }

    /* Packed (stipple) blits always run left to right, top to bottom. */
    if (stpl)
        dir = 0;
    /* Without a source XY1 is always a left corner, but the direction still
       changes where the rows end (below). */
    if (n9_s3_no_source(&d)) {
        right = dir & 2;
        dir &= 1;
    }
    ys = (dir & 1) ? -1 : 1;
    if (dir & 2) {
        /* XY0 and XY1 are right corners, by their last byte, but the chip still
           works from left to right. */
        sx -= w - 1;
        dx -= w - 1;
        adj = d.bpp - 1;
        if (d.apat) /* a colour pattern's rows begin at the 16 bytes that hold the corner */
            d.pbase -= (w - 1) * d.bpp + adj;
    }
    if (right && !block) {
        /* The last block is filled to where the row began in the first one. */
        const uint32_t first = n9_s3_dest(&d, dx, dy) & 15;

        w = ((n9_s3_blocks(first, w * d.bpp - 1) + (first ? 0 : 1)) << 4) / d.bpp;
    }

    /* A stipple's rows follow each other, padded to 8 (style bits 3:2 = 3) or 32
       bits; the source pitch only finds the first. */
    srow = (stpl == 0x0c) ? ((w + 7) & ~7) : ((w + 31) & ~31);

    /* Going up at 8 bpp, nothing is drawn above the first line. */
    if ((d.bpp == 1) && (dir & 1) && (h > (dy + 1)))
        h = MAX(dy + 1, 0);

    if (n9->e3d.authentic && stpl && !d.apat && !d.cache && (d.rop != 0x0) && (d.rop != 0x5) && (d.rop != 0xf))
        limit = n9_s3_stipple_limit(srow, sx, sy, d.bpp);

    /* Right to left a pixel begins in the middle of one on the screen: of the
       first and the last of those only some bytes are written. */
    byte = adj && ((d.clp >= 2) || d.blend || (d.kc & 4));
    if (byte) {
        head      = d;
        tail      = d;
        head.mask = d.mask & ((d.pm & 0xffffff00) << ((n9_s3_dest(&d, dx - 1, dy) & 3) << 3));
        tail.mask = d.mask & (0xffu << ((n9_s3_dest(&d, dx + w - 1, dy) & 3) << 3));
    }

    for (int j = 0; j < h; j++) {
        const int      y      = dy + j * ys;
        const uint32_t daddr  = n9_s3_dest(&d, dx, y) - adj;
        const uint32_t saddr  = d.sorg + (uint32_t) (sy + j * ys) * d.sptch + (uint32_t) (sx * d.bpp) - adj;
        uint8_t        row[N9_S3_AHEAD]; /* source read ahead */
        int            ahead  = 0;
        int            wrote  = 0; /* blocks of the row, up to the end of this turn */
        int            extra  = 0;
        uint32_t       before = 0;

        if (limit) {
            const int part = n9_s3_stipple_width(limit - j * (int) srow, srow, w, dx, d.bpp);

            if (part < w) {
                h    = j;
                last = w = part;
            }
        }
        for (int i = 0; i < w; i++) {
            const int x = dx + i;
            uint32_t  src;

            if (stpl) {
                uint32_t bit;

                if (d.apat) {
                    /* An 8x8 or 32x32 pattern, 1 or 4 bytes a row, is locked to
                       the screen. Outside the clip rectangle it only draws above
                       and below that, not left or right of it. */
                    if ((d.clp == 3) && ((x < d.x0) || (x > d.x1)))
                        continue;
                    bit = (d.apat == 1) ? (((y & 7) << 3) + (x & 7)) : (((y & 31) << 5) + (x & 31));
                } else
                    bit = (uint32_t) j * srow + i;
                /* A stipple goes before SOLID, which only makes its 0 bits FORE
                   too where they are drawn. */
                if (n9_s3_stipple(n9, &d, bit))
                    src = d.fore;
                else if (d.style & 0x02)
                    continue;
                else
                    src = (d.style & 0x01) ? d.fore : d.back;
            } else if (d.style & 0x01)
                src = d.fore;
            else if (d.apat)
                src = n9_s3_tile(n9, &d, x * d.bpp - adj, dy + j); /* down, whatever the direction */
            else {
                /* The chip writes seven blocks of 16 bytes at a time, and has
                   read their source by then, and one block more unless the
                   source starts at a lower place in its block than the
                   destination. Number Nine's Win9x drivers rely on it: they move
                   the tray clock with overlapping copies from left to right. */
                const int at = i * d.bpp;

                if (!i || (n9_s3_blocks(daddr, at + d.bpp - 1) >= wrote)) {
                    const int old = ahead;

                    if (!i)
                        extra = ((daddr & 15) > (saddr & 15)) ? 0 : 1;
                    wrote += 7;
                    for (; (ahead < (w * d.bpp)) && (n9_s3_blocks(saddr, ahead) < (wrote + extra)); ahead++)
                        row[ahead & (N9_S3_AHEAD - 1)] = n9_px_read(n9, saddr + ahead, 1);
                    /* Of a pixel across the border the first bytes were written
                       before that. */
                    for (int k = 0; i && (k < d.bpp) && (n9_s3_blocks(daddr, at + k) < (wrote - 7)); k++) {
                        const int n = (int) (daddr + at + k - saddr);

                        if ((n >= old) && (n < ahead))
                            row[n & (N9_S3_AHEAD - 1)] = row[(at + k) & (N9_S3_AHEAD - 1)];
                    }
                }
                src = 0;
                for (int k = 0; k < d.bpp; k++)
                    src |= (uint32_t) row[(at + k) & (N9_S3_AHEAD - 1)] << (k << 3);
            }

            if (byte) {
                /* The first byte of a pixel on the screen is the last of one
                   here, and the others belong to the next. Clipping, blending
                   and the colour key see the former. */
                if (!i)
                    before = d.apat ? n9_s3_tile(n9, &d, (x - 1) * d.bpp - adj, dy + j) : (n9_px_read(n9, saddr - 1, 1) << (adj << 3));
                n9_s3_pixel(n9, i ? &d : &head, x - 1, y, daddr + i * d.bpp - 1, (before >> (adj << 3)) | ((src << 8) & d.pm));
                before = src;
                if (i == (w - 1)) {
                    src = d.apat ? n9_s3_tile(n9, &d, (x + 1) * d.bpp - adj, dy + j) : n9_px_read(n9, saddr + w * d.bpp, d.bpp);
                    n9_s3_pixel(n9, &tail, x, y, daddr + w * d.bpp - 1, (before >> (adj << 3)) | ((src << 8) & d.pm));
                }
                continue;
            }
            n9_s3_pixel(n9, &d, x, y, daddr + i * d.bpp, src);
        }
    }

    n9_bitblt_time(n9, full, h, last);
    n9_s3_blit_last(n9, &d, full, (dir & 1) ? rows : (last ? (h + 1) : h), dir, srow, limit && (h < rows));
}

static uint64_t
n9_us_ticks(double us)
{
    return (uint64_t) (us * (double) TIMER_USEC / 4294967296.0);
}

/* What was drawn since the last call takes its time, after what the engine
   still has to do. */
static void
n9_take_time(n9_t *n9, int list)
{
    if (n9->e3d.timing) {
        uint64_t start = (n9->busy_until > tsc) ? n9->busy_until : tsc;

        if (list)
            n9->list_start = start;
        n9->busy_until = start + n9_us_ticks(n9->e3d.us);
    }
    n9->e3d.us = 0.0;
}

/* A status read: busy until then? A program that only asks again gets the
   same answer until then, so after a few reads its time passes in larger
   steps, which spares the host. */
static int
n9_busy(n9_t *n9, uint64_t until)
{
    if (!n9->e3d.timing || (tsc >= until)) {
        n9->spin = 0;
        return 0;
    }
    if ((++n9->spin > 3) && (tsc != n9->spin_tsc)) {
        uint64_t left = until - tsc;
        uint64_t most = n9_us_ticks(N9_US_SPIN);

        cycles -= (int) ((left < most) ? left : most);
        n9->spin_tsc = tsc;
    }
    return 1;
}

static inline int
n9_line_pattern_bit(n9_t *n9)
{
    return n9_3d_line_pattern_bit(&n9->e3d);
}

/* The Series 3's lines, as measured on a card for 86Box PRs 10505 and 10559: on
   an exact tie the step across comes when drawing to the right only, for ELINE
   too. That one brings its own error terms: XY2's x the start, XY3 the major
   axis' (x) and the minor's (y). They count in 16 bits, and so does x in bytes:
   at 32 bpp it starts over after 16384. */
static void
n9_s3_line(n9_t *n9, int eline, int x, int y, int x1, int y1)
{
    n9_s3_draw_t d;
    int          pat   = n9->dregs[DE_CMD_PAT >> 2];
    int          adx   = (int16_t) (x1 - x);
    int          ady   = (int16_t) (y1 - y);
    int          sx    = (adx >= 0) ? 1 : -1;
    int          sy    = (ady >= 0) ? 1 : -1;
    int          steep, major, n, err, imaj, imin;

    n9_s3_setup(n9, &d);
    adx   = abs(adx);
    ady   = abs(ady);
    steep = ady > adx;
    major = steep ? ady : adx;
    n     = major + ((pat & 0x04) ? 0 : 1);
    if (eline) {
        err  = (int16_t) (n9->dregs[DE_XY2 >> 2] >> 16);
        imaj = (int16_t) (n9->dregs[DE_XY3 >> 2] >> 16);
        imin = (int16_t) (n9->dregs[DE_XY3 >> 2] & 0xffff);
    } else {
        err  = (int16_t) -major;
        imaj = major * 2;
        imin = (steep ? adx : ady) * 2;
    }
    if (n9->e3d.timing)
        n9->e3d.us += N9_US_LINE + n * N9_US_LINE_PX + ady * ((d.bpp == 4) ? N9_US_LINE_Y32 : N9_US_LINE_Y);
    if (pat & 0x08)
        n9_3d_line_pattern_reset(&n9->e3d);
    for (int i = 0; i < n; i++) {
        const int px  = (int16_t) (x * d.bpp) / d.bpp;
        const int bit = n9_line_pattern_bit(n9); /* moves on under solid lines too */

        /* CSTOP ends the line at its first clipped pixel, even if it has not
           been inside yet or that pixel is transparent. At 8 bpp a PLINE after
           it goes on from there, but from the end's y. */
        if ((n9->dregs[DE_CMD_CLP >> 2] & 4) && !n9_s3_inside(&d, px, y)) {
            n9->e3d.clipped = 1;
            if (d.bpp == 1)
                x1 = x;
            break;
        }
        if (bit || (d.style & 0x01))
            n9_s3_pixel(n9, &d, px, y, n9_s3_dest(&d, px, y), d.fore);
        else if (!(d.style & 0x02))
            n9_s3_pixel(n9, &d, px, y, n9_s3_dest(&d, px, y), d.back);
        err = (int16_t) (err + imin);
        if ((err > 0) || (!err && (sx > 0))) {
            err = (int16_t) (err - imaj);
            if (steep)
                x += sx;
            else
                y += sy;
        }
        if (steep)
            y += sy;
        else
            x += sx;
    }
    n9->line_last_x = (uint16_t) (x1 * d.bpp) / d.bpp; /* bytes, without a sign */
    n9->line_last_y = y1;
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

    if (n9->type == N9_T2R) {
        n9_s3_line(n9, (n9->dregs[DE_CMD_OPC >> 2] & 0xff) == OP_ELINE, x0, y0, x1, y1);
        return;
    }
    if (n9->dregs[DE_CMD_PAT >> 2] & 0x08)
        n9_3d_line_pattern_reset(&n9->e3d);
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

/* A command has ended: DD_INT, and on the Series 3 CLP_INT when the clip
   rectangle took any of it. */
static void
n9_de_done(n9_t *n9)
{
    if (!n9->dl_running)
        n9_take_time(n9, 0);
    n9->dregs[DE_INTP >> 2] |= ((n9->type == N9_T2R) && n9->e3d.clipped) ? 3 : 1;
    n9_update_irq(n9);
}

static void
n9_xfer_next_line(n9_t *n9)
{
    n9->xfer.cx    = 0;
    n9->xfer.first = 1;
    if (++n9->xfer.cy >= n9->xfer.h) {
        n9->xfer.active = 0;
        if (n9->type == N9_T2R) { /* where a PLINE would start */
            n9->line_last_x = n9->xfer.x;
            n9->line_last_y = n9->xfer.y;
        }
        n9_de_done(n9);
    }
}

static uint32_t
n9_hdf_swap_by(uint32_t hdf, uint32_t val)
{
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

static uint32_t
n9_hdf_swap(n9_t *n9, uint32_t val)
{
    return n9_hdf_swap_by(n9->dregs[DE_CMD_HDF >> 2], val);
}

static inline void
n9_xfer_pixel(n9_t *n9, const n9_s3_draw_t *d, uint32_t src, int bpp)
{
    const int x = n9->xfer.x + n9->xfer.cx;
    const int y = n9->xfer.y + n9->xfer.cy;

    if (n9->type == N9_T2R)
        n9_s3_pixel(n9, d, x, y, n9_s3_dest(d, x, y), src & d->pm);
    else
        n9_de_pixel(n9, x, y, src, bpp);
}

/* Host data for a write transfer: a dword, or (Series 1 byte and word
   writes) the low `bytes` bytes of one. */
static void
n9_xfer_write_n(n9_t *n9, uint32_t val, int bytes)
{
    int          bpp = n9_de_bpp(n9);
    n9_s3_draw_t d; /* Series 3 */

    if (!n9->xfer.active || n9->xfer.read)
        return;
    if (n9->type == N9_T2R)
        n9_s3_setup(n9, &d);

    if (bytes == 4)
        val = n9_hdf_swap(n9, val);
    else {
        /* A byte or a word: the bit order within each byte, and for a word
           the byte order within it. */
        uint32_t hdf = n9->dregs[DE_CMD_HDF >> 2];

        if ((hdf & 2) && (bytes == 2))
            val = ((val >> 8) & 0xff) | ((val << 8) & 0xff00);
        if (hdf & 1) {
            val = ((val >> 1) & 0x5555) | ((val << 1) & 0xaaaa);
            val = ((val >> 2) & 0x3333) | ((val << 2) & 0xcccc);
            val = ((val >> 4) & 0x0f0f) | ((val << 4) & 0xf0f0);
        }
    }

    if (n9->xfer.stipple) {
        uint32_t fore = n9->dregs[DE_FORE >> 2];
        uint32_t back = n9->dregs[DE_BACK >> 2];
        int      trn  = n9->dregs[DE_CMD_STY >> 2] & 0x02;
        int      sol  = (n9->type == N9_T2R) && (n9->dregs[DE_CMD_STY >> 2] & 0x01);
        int      b    = n9->xfer.first ? n9->xfer.offset : 0;

        n9->xfer.first = 0;
        for (; (b < (bytes << 3)) && n9->xfer.active; b++) {
            /* Bits go out least significant first (after CMD_HDF). */
            int bit = (val >> b) & 1;

            if (bit)
                n9_xfer_pixel(n9, &d, fore, bpp);
            else if (!trn)
                n9_xfer_pixel(n9, &d, sol ? fore : back, bpp);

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
        for (; (bytes == 4) ? (b < 4) : ((b + bpp) <= bytes); b += bpp) {
            uint32_t px = (bpp == 1) ? ((val >> (b * 8)) & 0xff) : ((bpp == 2) ? ((val >> (b * 8)) & 0xffff) : val);

            if ((n9->type == N9_T2R) && (n9->dregs[DE_CMD_STY >> 2] & 0x01))
                px = n9->dregs[DE_FORE >> 2];
            n9_xfer_pixel(n9, &d, px, bpp);
            if (++n9->xfer.cx >= n9->xfer.w) {
                n9_xfer_next_line(n9);
                break;
            }
        }
    }
}

static void
n9_xfer_write(n9_t *n9, uint32_t val)
{
    n9_xfer_write_n(n9, val, 4);
}

/* Bytes of the host word now being gathered that the current line still
   takes (1-4): the rest of the word is padding (a line never
   continues in the word that ends the one before). */
static int
n9_xfer_word_need(const n9_t *n9)
{
    int need;

    if (n9->xfer.stipple) {
        if (n9->xfer.pad8)
            return 4;
        need = ((n9->xfer.w - n9->xfer.cx) + (n9->xfer.first ? n9->xfer.offset : 0) + 7) >> 3;
    } else
        need = ((n9->xfer.w - n9->xfer.cx) * n9_de_bpp(n9)) + (n9->xfer.first ? (n9->xfer.offset & 3) : 0);
    return (need > 4) ? 4 : ((need < 1) ? 1 : need);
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

static int
n9_s2_zcmp(int op, uint32_t a, uint32_t b)
{
    switch (op) {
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

/* A Z register: 16.16, or at 32 bpp 32.16 with the top half in the next one. */
static int64_t
n9_s2_z(const n9_t *n9, uint32_t off, int zb)
{
    const uint32_t lo = n9->dregs[off >> 2];

    return (zb == 4) ? (int64_t) (((uint64_t) n9->dregs[(off + 4) >> 2] << 32) | lo) : (int32_t) lo;
}

/* Series 2 op 08, the shaded span command Number Nine's NT4 OpenGL driver
   (4.102.x) draws its triangles with at 16 bpp. No documentation: all of it
   is read from the driver's register writes (BEIGE_N9_LOG=3) and inferred.
     XY1 (08Ch)  x 31:16, y 15:0 of the first line; the write starts it
     XY2 (090h)  the left edge's x on that line, 16.16
     XY3 (094h)  the right edge's x, 16.16
     098h, 09Ch  the left and right edges' x step per line, 16.16
     0A0h        the number of lines
     0B4h, 0BCh, 0C4h            Z start, d/dx, d/dy (16.16; Z the top 16 bits)
     0CCh-0D4h, 0D8h-0E0h, 0E4h-0ECh  three colour channels, start, d/dx, d/dy
   A trapezoid that continues the one before (the triangle's other half)
   writes only the edge it changes: the edges carry on from where the last
   command left them, and the start values keep the point they were given
   for -- the first command's XY1 after a start value was written. The
   channels are in the pixel format's own units (the green channel of
   5:6:5 runs to 63): 0CCh red, 0D8h green, 0E4h blue (inferred: the order of
   red and blue cannot be told from the driver's values). Z: 16 bits in the
   source buffer (SORG, SPTCH; Number Nine puts it in the board's upper
   4 MB). Beige, from Windows 2000's own driver (GLCHK's tests):
     018h       bit 0 Z on, 3:1 the comparison, numbered as the Series 3's ZOP
                (2 less, 3 less or equal, 4 equal ... 7 not equal); 95h-9Fh
                seen, 0 with the depth test off
     0B8h, 0C0h, 0C8h  at 32 bpp the top halves of the Z values, for a 32-bit
                Z buffer (cleared to 7FFFFFFFh; Z 0 starts at 4000:00000000h)
     CMD bit 31 shaded; without it the colour is FORE's
   Pixels at integer x from ceil(left) to before ceil(right). */
static void
n9_s2_span(n9_t *n9)
{
    uint32_t *d     = n9->dregs;
    int       bpp   = n9_de_bpp(n9);
    int       y     = (int16_t) (d[DE_XY1 >> 2] & 0xffff);
    int64_t   xl    = (int32_t) d[DE_XY2 >> 2];
    int64_t   xr    = (int32_t) d[DE_XY3 >> 2];
    int64_t   dxl   = (int32_t) d[0x098 >> 2];
    int64_t   dxr   = (int32_t) d[0x09c >> 2];
    int       lines = d[0x0a0 >> 2] & 0xffff;
    int       fmt15 = (n9->svga.bpp == 15);
    int       zon   = d[0x018 >> 2] & 1;
    int       zop   = (d[0x018 >> 2] >> 1) & 7;
    int       flat  = !(d[DE_CMD >> 2] & 0x80000000);
    uint32_t  zpitch = d[DE_SPTCH >> 2] & 0xffff;
    static const int chan[3] = { 0x0cc, 0x0d8, 0x0e4 };

    if (n9->s2_ref_new) {
        n9->s2_ref_x   = (int16_t) (d[DE_XY1 >> 2] >> 16);
        n9->s2_ref_y   = y;
        n9->s2_ref_new = 0;
    }
    if (lines > 4096)
        lines = 4096;

    for (int l = 0; l < lines; l++, y++) {
        int x0 = (int) ((xl + 0xffff) >> 16);
        int x1 = (int) ((xr + 0xffff) >> 16);
        int ry = y - n9->s2_ref_y;

        for (int x = x0; x < x1; x++) {
            int      rx = x - n9->s2_ref_x;
            int      c[3];
            uint32_t px;

            if ((x < 0) || (y < 0) || n9_clipped(n9, x, y))
                continue;
            if (zon) {
                int      zb    = (bpp == 4) ? 4 : 2;
                int64_t  zv    = n9_s2_z(n9, 0x0b4, zb);
                uint32_t zaddr = d[DE_SORG >> 2] + (uint32_t) y * zpitch + (uint32_t) x * zb;
                uint32_t zmax  = (zb == 4) ? 0xffffffff : 0xffff;
                uint32_t z;

                zv += rx * n9_s2_z(n9, 0x0bc, zb) + ry * n9_s2_z(n9, 0x0c4, zb);
                z = (zv < 0) ? 0 : (((zv >> 16) > zmax) ? zmax : (uint32_t) (zv >> 16));
                if (!n9_s2_zcmp(zop, z, n9_px_read(n9, zaddr, zb)))
                    continue;
                n9_px_write(n9, zaddr, z, zb);
            }
            if (flat) {
                n9_de_pixel(n9, x, y, d[DE_FORE >> 2], bpp);
                continue;
            }
            for (int k = 0; k < 3; k++) {
                int64_t v = (int32_t) d[chan[k] >> 2];

                v += (int64_t) rx * (int32_t) d[(chan[k] + 4) >> 2] + (int64_t) ry * (int32_t) d[(chan[k] + 8) >> 2];
                c[k] = (v < 0) ? 0 : (int) (v >> 16);
            }
            switch (bpp) {
                case 1:
                    px = (c[0] > 255) ? 255 : c[0];
                    break;
                case 2:
                    if (fmt15)
                        px = (MIN(c[0], 31) << 10) | (MIN(c[1], 31) << 5) | MIN(c[2], 31);
                    else
                        px = (MIN(c[0], 31) << 11) | (MIN(c[1], 63) << 5) | MIN(c[2], 31);
                    break;
                default:
                    px = (MIN(c[0], 255) << 16) | (MIN(c[1], 255) << 8) | MIN(c[2], 255);
                    break;
            }
            n9_de_pixel(n9, x, y, px, bpp);
        }
        xl += dxl;
        xr += dxr;
    }
    /* The next half of the triangle carries on from here. */
    d[DE_XY2 >> 2] = (uint32_t) xl;
    d[DE_XY3 >> 2] = (uint32_t) xr;
}

/* The Series 3's 3D commands leave a place for a PLINE too. */
static void
n9_3d_last(n9_t *n9)
{
    if ((n9->type == N9_T2R) && n9->e3d.moved) {
        n9->line_last_x = n9->e3d.last_x;
        n9->line_last_y = n9->e3d.last_y;
        n9->e3d.moved   = 0;
    }
}

static void
n9_de_execute_cmd(n9_t *n9)
{
    int      opc = n9->dregs[DE_CMD_OPC >> 2] & 0xff;
    uint32_t xy0 = n9->dregs[DE_XY0 >> 2];
    uint32_t xy1 = n9->dregs[DE_XY1 >> 2];

    if (n9_do_log > 1)
        n9_log("N9: (line %i) DE op %02X rop %X sty %X pat %X clp %X buf %08X sorg %X dorg %X sp %X dp %X fg %X bg %X msk %X xy0 %08X xy1 %08X xy2 %08X xy3 %X\n",
               n9->svga.vc, opc, n9->dregs[DE_CMD_ROP >> 2], n9->dregs[DE_CMD_STY >> 2], n9->dregs[DE_CMD_PAT >> 2], n9->dregs[DE_CMD_CLP >> 2],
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
    n9->e3d.clipped = 0;

    /* The 2D engine reads and writes the frame buffer anywhere: the 3D
       batch first. */
    if ((opc != OP_TRIAN3D) && (opc != OP_LINE3D) && (opc != OP_NOOP))
        n9_3d_done(n9);

    switch (opc) {
        case OP_NOOP:
            break;
        case OP_BITBLT:
            if ((n9->type == N9_T2R) && ((n9->dregs[DE_CMD_STY >> 2] & 0x0d) || (n9->dregs[DE_CMD_PAT >> 2] & 3) || !n9_src_cache(n9)))
                n9_s3_bitblt(n9);
            else {
                n9_bitblt(n9);
                n9_bitblt_time(n9, (int16_t) (n9->dregs[DE_XY2 >> 2] >> 16), (int16_t) (n9->dregs[DE_XY2 >> 2] & 0xffff), 0);
            }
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
            if (n9->type == N9_I128_2)
                n9_s2_span(n9);
            else
                n9_3d_line(n9_3d(n9));
            n9_3d_last(n9);
            break;
        case OP_TRIAN3D:
            n9_3d_trian(n9_3d(n9));
            n9_3d_last(n9);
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

    n9_de_done(n9);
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
               while a list waits for vertical blank.
               Beige: the Series 1 reads PRV the other way round during a write
               transfer, 0 = the cache can take data (inferred): Number Nine's
               Windows 3.1 driver 2.15 (I128.DRV) feeds a transfer a byte or a
               word at a time, waiting for FLOW bit 3 to clear before each, and
               hung at its first glyph with PRV set. The later drivers write a
               whole transfer with rep movs and never poll. A read transfer
               reads not busy (DEB, MCB clear: the data is there): 2.15 waits
               for FLOW bits 1:0 to clear before it starts one and reads it. */
            if (n9->xfer.active && (n9->type == N9_I128))
                return (n9->xfer.read ? 0x00 : 0x01) | (n9->dl_qn ? 0x01 : 0x00);
            /* CLP (2) on the Series 3: the last command was clipped. */
            return (n9->xfer.active ? (n9->xfer.read ? 0x01 : 0x09) : 0x00) | (n9->dl_qn ? 0x01 : 0x00) |
                   (((n9->type == N9_T2R) && n9->e3d.clipped) ? 0x04 : 0x00);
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
                   ((n9->dregs[DE_CMD_PAT >> 2] & 0xf) << 24) | ((n9->dregs[DE_CMD_HDF >> 2] & 7) << 28) |
                   (n9->dregs[DE_CMD >> 2] & 0x80000000);
        default:
            return n9->dregs[off >> 2];
    }
}

/* Beige: the processor's read of a register: with the Series 3's command times
   the engine shows itself busy (DEB, MCB, PRV and RPB; not during a host
   transfer), a second list waiting (BUSY, DL_ADR 30) and the lists not yet at
   their end (DL_CNTRL's STOP bits clear). */
static uint32_t
n9_de_read_cpu(n9_t *n9, uint32_t off)
{
    uint32_t v = n9_de_read(n9, off);

    if (!n9->e3d.timing)
        return v;
    switch (off & 0x1fc) {
        case DE_FLOW:
            if (!n9->xfer.active && n9_busy(n9, n9->busy_until))
                v |= 0x1b;
            break;
        case DE_BUSY:
            v |= n9_busy(n9, n9->list_start);
            break;
        case DE_DL_ADR:
        case DE_DL_ADR + 0x100:
            if (n9_busy(n9, n9->list_start))
                v |= 0x40000000;
            break;
        case DE_DL_CNTRL:
        case DE_DL_CNTRL + 0x100:
            if (n9_busy(n9, n9->busy_until))
                v &= ~0x80000400;
            break;
        default:
            break;
    }
    return v;
}

static void n9_de_write(n9_t *n9, uint32_t off, uint32_t val, uint32_t bmask);
static void n9_dma_reg_write(n9_t *n9, uint32_t off, uint32_t val);

static inline uint32_t
n9_vram_l(n9_t *n9, uint32_t addr)
{
    n9_touch(n9, addr & n9->vram_mask, 4, 0);
    return n9_px_read(n9, addr, 4);
}

/* Beige: a list's instruction that wrote regs registers (-1: none yet): the
   next command is read while the engine draws, but waits for it. list and eng
   are when the list processor and the engine are done, in us. */
static void
n9_dlp_time(n9_t *n9, int regs, double *list, double *eng)
{
    if (!n9->e3d.timing || (regs < 0))
        return;
    *list += N9_US_LIST + regs * N9_US_LIST_REG;
    if (n9->e3d.us > 0.0) {
        if (*list < *eng)
            *list = *eng;
        *eng       = *list + n9->e3d.us;
        n9->e3d.us = 0.0;
    }
}

/* Display list processor: runs a list from its current address to its end
   address at once, but for an instruction with WV (bit 31, wait for vertical
   blank): there it stops until the next vertical blank, and lists given in
   the meantime queue behind it. Number Nine's Direct3D HAL flips through
   DB_ADR, then puts a WV instruction before the next frame's commands, which
   draw into the buffer shown until then. Returns 0 when it stopped. */
static int
n9_dlp_exec_run(n9_t *n9, uint32_t end, int fmt1, double *list, double *eng)
{
    int count = 0;
    int regs  = -1; /* registers the instruction before wrote */

    if (n9_do_log > 1)
        n9_log("N9: DLP %06X-%06X fmt %i\n", n9->dl_ptr, end, fmt1);

    while ((n9->dl_ptr != end) && (count++ < 0x100000)) {
        uint32_t a  = n9->dl_ptr;

        n9_dlp_time(n9, regs, list, eng);
        regs = -1;

        uint32_t w0 = n9_vram_l(n9, a);
        uint32_t w1 = n9_vram_l(n9, a + 4);
        uint32_t w2 = n9_vram_l(n9, a + 8);
        uint32_t w3 = n9_vram_l(n9, a + 12);

        if (!fmt1 && (w0 & 0x80000000) && !(w0 & 0x02000000) && !n9->dl_vb) {
            n9->dl_wait = 1;
            return 0;
        }
        n9->dl_vb  = 0;
        regs       = 4;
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

            regs = n;

            for (int i = 0; i < n; i++) {
                uint32_t reg = ((w0 >> (i * 8)) & 0xfc) | (((w0 >> (28 + i)) & 1) << 8);

                n9_de_write(n9, reg, data[i], 0xffffffff);
            }
        }
    }
    n9_dlp_time(n9, regs, list, eng);
    return 1;
}

static int
n9_dlp_exec(n9_t *n9, uint32_t end, int fmt1)
{
    double list = 0.0;
    double eng  = 0.0;
    int    outer = n9->dl_running;
    int    ret;

    n9->dl_running = 1;
    ret            = n9_dlp_exec_run(n9, end, fmt1, &list, &eng);
    n9->dl_running = outer;
    if (list > 0.0) {
        n9->e3d.us = (list > eng) ? list : eng;
        n9_take_time(n9, 1);
    }
    return ret;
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

/* The held writes, in order, as long as no list waits again (a held write
   may start a list that stops at its own WV: the rest stay held behind it);
   all of them with force. */
static void
n9_wq_replay(n9_t *n9, int force)
{
    int i = 0;

    while (i < n9->wq_n) {
        if (n9->dl_qn && n9->dl_wait) {
            if (!force)
                break;
            while (n9->dl_qn) {
                n9->dl_wait = 0;
                n9->dl_vb   = 1;
                n9_dlp_resume(n9);
            }
        }
        n9_de_write(n9, n9->wq[i].off, n9->wq[i].val, n9->wq[i].bmask);
        i++;
    }
    if (i) {
        memmove(n9->wq, n9->wq + i, (n9->wq_n - i) * sizeof(n9->wq[0]));
        n9->wq_n -= i;
    }
}

/* Vertical blank: a list waiting for it goes on. */
static void
n9_dlp_vblank(n9_t *n9)
{
    if (n9->dl_wait) {
        n9->dl_wait = 0;
        n9->dl_vb   = 1;
        n9_dlp_resume(n9);
        n9_wq_replay(n9, 0);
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
    n9_wq_replay(n9, 1);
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

    /* Series 2 op 08: a new start value for Z or a colour channel. */
    if ((n9->type == N9_I128_2) && ((off == 0xb4) || (off == 0xcc) || (off == 0xd8) || (off == 0xe4)))
        n9->s2_ref_new = 1;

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
            /* Beige: bit 31, the Series 2's shaded spans. */
            n9->dregs[DE_CMD >> 2] = (n9->type == N9_I128_2) ? (val & 0x80000000) : 0;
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
            n9_3d_fp_colour(&n9->e3d, off, val);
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

    n9_cpu_sync(n9);
    return n9_xfer_read(n9) >> ((addr & 3) << 3);
}

static uint16_t
n9_xy_readw(uint32_t addr, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    n9_cpu_sync(n9);
    return n9_xfer_read(n9) >> ((addr & 2) << 3);
}

static uint32_t
n9_xy_readl(UNUSED(uint32_t addr), void *priv)
{
    n9_cpu_sync((n9_t *) priv);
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

    n9_cpu_sync(n9);
    if (!n9->xfer.active) {
        n9_cache2d_write(n9, addr, val, 4);
        return;
    }
    if (n9_do_log > 2)
        n9_log("N9: XFER dword [%03X] = %08X (line %i px %i)\n", addr & 0xfff, val, n9->xfer.cy, n9->xfer.cx);
    n9_xfer_write(n9, val);
}

static void
n9_xy_writew(uint32_t addr, uint16_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    n9_cpu_sync(n9);
    /* Host data is taken a dword at a time; pair word writes. */
    static uint32_t lo;
    static int      lo_took;

    if (!n9->xfer.active) {
        n9_cache2d_write(n9, addr, val, 2);
        return;
    }
    if (n9_do_log > 2)
        n9_log("N9: XFER word [%03X] = %04X (line %i px %i)\n", addr & 0xfff, val, n9->xfer.cy, n9->xfer.cx);
    /* Beige: the Series 1 takes a word write as two bytes of host data
       (inferred): 2.15 feeds a 9 x 12 stipple as 12 word writes, one a line,
       all to the window's first word. */
    if (n9->type == N9_I128) {
        n9_xfer_write_n(n9, val, 2);
        return;
    }
    /* Beige: a low word that ends the line's data is the whole host word
       (one bus cycle, the rest padding); its high half, if the driver writes
       it, is dropped. Number Nine's Win95 driver 3.09 ends a 23-pixel 16 bpp
       transfer with one word write at 05Ch, and waited for ever on DEB. */
    if (!(addr & 2)) {
        lo      = val;
        lo_took = 0;
        if (n9_xfer_word_need(n9) <= 2) {
            lo_took = 1;
            n9_xfer_write(n9, lo);
        }
    } else if (lo_took)
        lo_took = 0;
    else
        n9_xfer_write(n9, lo | ((uint32_t) val << 16));
}

static void
n9_xy_writeb(uint32_t addr, uint8_t val, void *priv)
{
    n9_t           *n9 = (n9_t *) priv;
    static uint32_t acc;
    static int      took;

    n9_cpu_sync(n9);
    if (!n9->xfer.active) {
        n9_cache2d_write(n9, addr, val, 1);
        return;
    }
    /* Beige: the Series 1 takes a byte write as one byte of host data
       (inferred): Number Nine's Windows 3.1 driver 2.15 feeds its glyphs a
       byte at a time (an 8 x 13 stipple is 13 byte writes, one a line), so
       gathering dwords left the transfer short and the engine busy. */
    if (n9->type == N9_I128) {
        if (n9_do_log > 2)
            n9_log("N9: XFER byte [%03X] = %02X (line %i px %i)\n", addr & 0xfff, val, n9->xfer.cy, n9->xfer.cx);
        n9_xfer_write_n(n9, val, 1);
        return;
    }
    /* As words: a byte that ends the line's data completes the host word;
       the word's later bytes are then dropped. */
    if (!(addr & 3))
        took = 0;
    else if (took)
        return;
    acc = (acc & ~(0xffu << ((addr & 3) << 3))) | ((uint32_t) val << ((addr & 3) << 3));
    if ((addr & 3) == 3)
        n9_xfer_write(n9, acc);
    else if ((int) (addr & 3) + 1 >= n9_xfer_word_need(n9)) {
        took = 1;
        n9_xfer_write(n9, acc);
    }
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
            if (((dst & n9->vram_mask) + n) > n9->vram_size)
                n9_3d_done(n9);
            else
                n9_touch(n9, dst & n9->vram_mask, n, 1);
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
            if (!n9_in_vblank(svga))
                ret |= 0x20000000; /* VS: 1 display active, 0 vertical blank */
            break;
        case G_CRT_LCNT: {
            int vbl = n9->gregs[G_CRT_VBL >> 2] & 0xfff;
            int vac = n9->gregs[G_CRT_VAC >> 2] & 0xfff;
            int vc  = n9_beam_line(n9);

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
        n9_log("N9: G[%02X] = %08X (line %i)\n", off, val, svga->vc);

    switch (off) {
        case G_DB_ADR:
            n9->gregs[off >> 2] = val & 0x1ffffff;
            n9->db_adr_pending  = 1;
            /* Written in the vertical blank before this frame's start address
               reload (svga_poll reloads at vsyncstart): it is the next
               frame's. Held to the next blank's start, it showed a whole
               frame late, and a HAL that flips in the blank then drew into
               the buffer on screen (DDTEST at 16/32 bpp: a row of the
               cleared background across its fills). */
            if (n9->core) {
                /* In the blank before the core's start latch (at the sync): this frame's. */
                int vc = n9_beam_line(n9);

                if (!n9_vga_shown(n9) && (vc >= svga->dispend) && (vc < svga->vsyncstart)) {
                    n9_core_start(n9, val & 0x1fffff0);
                    n9->db_adr_pending = 0;
                }
            } else if (!n9_vga_shown(n9) && (svga->vc >= svga->dispend) && (svga->vc < svga->vsyncstart)) {
                uint32_t a = val & 0x1fffff0;

                if (a != svga->memaddr_latch)
                    svga->fullchange = svga->monitor->mon_changeframecount;
                svga->memaddr_latch = a;
                n9->db_adr_pending  = 0;
            }
            break;
        case G_DB_ADR2:
            n9->gregs[off >> 2] = val & 0x1ffffff;
            svga->fullchange    = svga->monitor->mon_changeframecount;
            if (n9->core) {
                vgacore_catch_up(svga);
                vgacore_invalidate(svga);
            }
            break;
        case G_DB_PTCH:
            if (n9->core) {
                /* The frame buffer's pitch: lines from the next one on. */
                vgacore_catch_up(svga);
                n9->core_pitch = val & 0xfffff0;
                if (!n9_vga_shown(n9))
                    ((vgacore_t *) svga->vgacore)->ext.fb_step = n9->core_pitch;
                vgacore_invalidate(svga);
                break;
            }
            if (!n9_vga_shown(n9))
                svga->rowoffset = val & 0xfffff0;
            svga->fullchange = svga->monitor->mon_changeframecount;
            break;
        case G_CRT_HAC ... G_CRT_VS:
        case G_CRT_ZOOM:
        case G_CRT_1CON:
        case G_CRT_2CON:
            if (old != val) {
                if (n9->core)
                    vgacore_catch_up(svga);
                svga_recalctimings(svga);
            }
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
        case 0x5c:
            return (n9->type == N9_T2R) ? n9_s3_yuv_table(n9->wregs[0x58 >> 2]) : n9->wregs[0x5c >> 2];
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
            /* A write to the low byte clears VB_INT and HB_INT, whatever is
               written: Number Nine's NT4 4.102.2x miniport and display driver
               clear them with "and [GINTP], ~3" (writing 0s) and then wait for
               a bit to come back, so writing 0 must clear; writing 1 clears
               too (inferred). */
            if (bmask & 0xff)
                n9->gintp &= ~3;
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
            return n9_de_read_cpu(n9, off);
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
            /* Held behind a list that waits for vertical blank (the list's
               own DL_ADR/DL_CNTRL writes queue lists, as before, until a
               drawing write is held: then everything after it waits too, in
               order). Number Nine's NT4 4.102.x DirectDraw HAL flips through
               a list with WV and writes the next frame's fills at once,
               without polling DEB: run early, the list flipped mid-frame and
               the fills went into the buffer still on screen (DDTEST: a row
               of background torn across them). */
            if (n9->dl_qn && n9->dl_wait && (off != DE_INTP) && (off != DE_INTM) &&
                (n9->wq_n || (((off & 0xfc) != DE_DL_ADR) && ((off & 0xfc) != DE_DL_CNTRL)))) {
                if (n9->wq_n < (int) (sizeof(n9->wq) / sizeof(n9->wq[0]))) {
                    n9->wq[n9->wq_n].off   = off;
                    n9->wq[n9->wq_n].val   = val;
                    n9->wq[n9->wq_n].bmask = bmask;
                    n9->wq_n++;
                    break;
                }
                n9_dlp_flush(n9);
            } else if (n9->dl_qn && ((off & 0xfc) != DE_DL_ADR) && ((off & 0xfc) != DE_DL_CNTRL) && (off != DE_INTP) && (off != DE_INTM))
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
    int vga = !n9->extvga && (addr >= 0xa0000) && (addr < 0xc0000) && (n9->vga_ctrl & VC_VGA_EN) && (n9->vga_ctrl & VC_MEM_EN);

    if (vga)
        n9_3d_done(n9);
    return vga;
}

static uint8_t
n9_blk_readb(uint32_t addr, void *priv)
{
    n9_t    *n9 = (n9_t *) priv;
    int      hit;
    uint32_t v  = n9_blk_readl_int(n9, addr & ~3, &hit);

    if (!hit)
        return n9_blk_vga(n9, addr) ? (n9->core ? vgacore_read(addr, &n9->svga) : svga_read(addr, &n9->svga)) : 0xff;
    return v >> ((addr & 3) << 3);
}

static uint16_t
n9_blk_readw(uint32_t addr, void *priv)
{
    n9_t    *n9 = (n9_t *) priv;
    int      hit;
    uint32_t v  = n9_blk_readl_int(n9, addr & ~3, &hit);

    if (!hit)
        return n9_blk_vga(n9, addr) ? (n9->core ? vgacore_readw(addr, &n9->svga) : svga_readw(addr, &n9->svga)) : 0xffff;
    return v >> ((addr & 2) << 3);
}

static uint32_t
n9_blk_readl(uint32_t addr, void *priv)
{
    n9_t    *n9 = (n9_t *) priv;
    int      hit;
    uint32_t v  = n9_blk_readl_int(n9, addr & ~3, &hit);

    if (!hit)
        return n9_blk_vga(n9, addr) ? (n9->core ? vgacore_readl(addr, &n9->svga) : svga_readl(addr, &n9->svga)) : 0xffffffff;
    return v;
}

static void
n9_blk_writeb(uint32_t addr, uint8_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;
    int   sh = (addr & 3) << 3;

    if (!n9_blk_write_int(n9, addr & ~3, (uint32_t) val << sh, 0xffu << sh) && n9_blk_vga(n9, addr))
        (n9->core ? vgacore_write : svga_write)(addr, val, &n9->svga);
}

static void
n9_blk_writew(uint32_t addr, uint16_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;
    int   sh = (addr & 2) << 3;

    if (!n9_blk_write_int(n9, addr & ~3, (uint32_t) val << sh, 0xffffu << sh) && n9_blk_vga(n9, addr))
        (n9->core ? vgacore_writew : svga_writew)(addr, val, &n9->svga);
}

static void
n9_blk_writel(uint32_t addr, uint32_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    if (!n9_blk_write_int(n9, addr & ~3, val, 0xffffffff) && n9_blk_vga(n9, addr))
        (n9->core ? vgacore_writel : svga_writel)(addr, val, &n9->svga);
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
        io_removehandler(n9->vga_io_base, n9->vga_io_len, n9_vga_in, NULL, NULL, n9_vga_out, NULL, NULL, n9);
        n9->vga_io_mapped = 0;
    }
    if ((n9->type == N9_I128) || n9->extvga)
        vga = 0; /* Series 1, Series 2 EXTVGA: the CL-GD5424 is the VGA */
    if (io && vga) {
        /* On the new core 3B0h-3BFh too: the core decodes the mono CRTC itself (the old svga
           code moves its own handler at each Misc Output write). */
        n9->vga_io_base = n9->core ? 0x03b0 : 0x03c0;
        n9->vga_io_len  = n9->core ? 0x0030 : 0x0020;
        io_sethandler(n9->vga_io_base, n9->vga_io_len, n9_vga_in, NULL, NULL, n9_vga_out, NULL, NULL, n9);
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
    /* Beige: windows decode their whole BAR, no more: 32 MB, on the Series 1 4 or 8 MB. At 32 MB there they lay over
       the XY windows and the registers when a BIOS put those above them. */
    n9->wregs[0x08 >> 2] = 0;
    while (n9->wregs[0x08 >> 2] < 0x0d && (0x1000u << n9->wregs[0x08 >> 2]) <= ~n9->bar_mask[0])
        n9->wregs[0x08 >> 2]++;
    n9->wregs[0x30 >> 2] = n9->wregs[0x08 >> 2];
    n9->wregs[0x24 >> 2] = 0xffffffff;
    n9->wregs[0x4c >> 2] = 0xffffffff;
    n9->dregs[DE_MASK >> 2] = 0xffffffff;
    n9->xfer.active = 0;
    n9->busy_until  = 0;
    n9->list_start  = 0;
    n9->e3d.us      = 0.0;
    if (n9->type == N9_T2R4) {
        n9->dma_regs[(0xe4 - 0xd0) >> 2] = 0x1fffff; /* bus master: every trigger masked */
        n9->dma_regs[(0xe0 - 0xd0) >> 2] = 0;
    }
}

static void
n9_reset(void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    n9_3d_done(n9);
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

    video_inform_card(&n9->svga.timing, n9->agp ? &timing_n9_agp : &timing_n9_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    n9->core = !vgacore_legacy_forced();
    svga_init(info, &n9->svga, n9, n9->vram_size, n9->core ? NULL : n9_recalctimings, n9_vga_in, n9_vga_out, NULL, NULL);
    svga                    = &n9->svga;
    svga->decode_mask       = n9->vram_mask;
    svga->vram_display_mask = n9->vram_mask;
    svga->vblank_start      = n9_vblank_start;
    svga->line_callback     = n9_line_callback;
    /* CRT_VAC/VBL are 12 bits: 1280x2048 has a vertical total of 2114 lines. */
    svga->vc_mask           = 0xfff;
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
    if (n9->core) {
        /* The new VGA core: the internal VGA (Series 2 to 4; chain 4 packed, as the frame buffer
           the memory windows reach) and the I128's own CRT (its timing hook). No VGA interrupt:
           the chip's INTA is GINTP's and the drawing engine's. */
        vgacore_t *c;

        vgacore_init(svga, VGACORE_NO_IRQ | VGACORE_PACKED_C4);
        c              = (vgacore_t *) svga->vgacore;
        c->clock_hz    = n9_core_clock;
        c->timing_hook = n9_core_timing;
        c->pointer     = n9_core_pointer;
        c->card        = n9;
        n9->core_frame = -1;
    }
    mem_mapping_disable(&svga->mapping);

    /* The 3D engine, and its GPU lane when asked for (it may move
       svga.vram, to import it into Vulkan). */
    n9->e3d.type      = n9->type;
    n9->e3d.dregs     = n9->dregs;
    n9->e3d.vram_size = n9->vram_size;
    n9->e3d.vram_mask = n9->vram_mask;
    n9->e3d.authentic = (n9->type == N9_T2R) && device_get_config_int("authentic");
    n9->e3d.timing    = (n9->type == N9_T2R) && device_get_config_int("timing");
    n9_3d_gpu_open(n9_3d(n9), device_get_config_int("gpu_raster"), &n9->svga.vram, n9->vram_size + 4096 /* svga_init's */);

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
        video_inform_card(&n9->svga.timing, &timing_n9_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
        svga->override = 1;
    } else if (n9->extvga) {
        /* Series 2 EXTVGA: the same CL-GD5424 path (512 KB inferred, as the Series 1's), the
           RGB526 keeping 3C6h-3C9h. */
        n9->cl     = gd5424_companion_add(512);
        n9->clsvga = gd54xx_companion_svga(n9->cl);
        io_sethandler(0x03b0, 0x0030, n9_s2x_vga_in, NULL, NULL, n9_s2x_vga_out, NULL, NULL, n9);
        video_inform_card(&n9->svga.timing, &timing_n9_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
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
    n9_3d_gpu_close(n9_3d(n9)); /* gives svga.vram back if it was imported */
    if (n9->core)
        vgacore_close(&n9->svga);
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
    if (n9->core)
        vgacore_invalidate(&n9->svga);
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
    {
        /* Beige: how the card filters, dithers and blends as measured for 86Box PR 10505, its faults included. */
        .name           = "authentic",
        .description    = "Authentic rendering (as on a real card)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        /* Beige: commands keep the engine busy as long as measured for 86Box PR 10505 (else no time). */
        .name           = "timing",
        .description    = "Drawing speed of a real card",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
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
