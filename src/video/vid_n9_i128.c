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
 *          Not emulated yet: the 3D engine (LINE_3D, TRIAN_3D, textures), the
 *          display list processor, the AGP/PCI bus-master DMA of the T2R4, the
 *          YUV colour space conversion of the memory windows, interlace,
 *          the virtual buffer (one frame buffer serves both).
 *
 * Authors: Claude (Anthropic) for the Beige project.
 *
 *          Copyright 2026 The Beige authors.
 */
#include <stdarg.h>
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
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/plat_unused.h>

#define N9_T2R  0
#define N9_T2R4 1

#define BIOS_T2R_SGRAM  "roms/video/numbernine/Number Nine Revolution 3D 4MB SGRAM (T2R) 3.03.04.vbi"
#define BIOS_T2R_WRAM   "roms/video/numbernine/Number Nine Revolution 3D WRAM PCI (T2R) 3.03.03.bin"
#define BIOS_T2R4_30600 "roms/video/numbernine/Number Nine Revolution IV (T2R4) 3.06.00.vbi"
#define BIOS_T2R4_30604 "roms/video/numbernine/Number Nine Revolution IV (T2R4) 3.06.04 30604.rom"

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

    int line_last_x;
    int line_last_y;
    int pat_ptr; /* line pattern position, in pattern bits * scale */

    void *i2c;
    void *ddc_dev;
} n9_t;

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

/* The VGA core drives the DAC: VGA_CTRL vid_mux (bit 2) on the Series 3; on
   the Series 4 its vga_mux (bit 0) switches memory and video together. */
static inline int
n9_vga_shown(const n9_t *n9)
{
    return !!(n9->vga_ctrl & ((n9->type == N9_T2R4) ? VC_MEM_MUX : VC_VID_MUX));
}
static void n9_recalc_mw(n9_t *n9, int idx);
static void n9_update_irq(n9_t *n9);

/* ------------------------------------------------------------------------ */
/* RAMDAC: the 16 register selects of the chip's DAC port.                   */
/* ------------------------------------------------------------------------ */
static const uint16_t n9_dac_port[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };

static void
n9_dac_write(n9_t *n9, int rs, uint8_t val)
{
    svga_t *svga = &n9->svga;

    rs &= 0x0f;
    if (rs >= 8)
        return; /* The IBM DAC decodes three register selects. */
    ibm_rgb528_ramdac_out(n9_dac_port[rs & 3], rs & 4, val, svga->ramdac, svga);
}

static uint8_t
n9_dac_read(n9_t *n9, int rs)
{
    svga_t *svga = &n9->svga;

    rs &= 0x0f;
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
                        svga->fullchange = changeframecount;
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
    if (n9->type == N9_T2R) {
        /* The RGB526's pixel port width, Misc Control 1 bits 1:0 (VRAM size):
           the BIOS leaves 32 bits on SGRAM boards, Number Nine's Windows
           driver selects 64 on either. */
        switch (ibm_rgb528_ramdac_get_indexed(n9->svga.ramdac, 0x70) & 3) {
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

/* 8 bpp from the CRT controller: linear, through the DAC's palette. */
static void
n9_render_8bpp(svga_t *svga)
{
    uint32_t *p;
    uint32_t  addr = svga->memaddr;

    if ((svga->displine + svga->y_add) < 0)
        return;

    if (svga->changedvram[(addr & svga->vram_display_mask) >> 12] || svga->changedvram[((addr + svga->hdisp) & svga->vram_display_mask) >> 12] ||
        svga->fullchange) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        for (int x = 0; x < svga->hdisp; x++)
            p[x] = svga->pallook[svga->vram[(addr + x) & svga->vram_display_mask] & svga->dac_mask];
    }
    svga->memaddr = (addr + svga->hdisp) & svga->vram_display_mask;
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

    bpp = ibm_rgb528_ramdac_get_port_bpp(svga->ramdac);
    if (bpp < 8)
        bpp = 8;
    ppc = n9_pixels_per_vclk(n9, bpp);

    hac  = g[G_CRT_HAC >> 2] & 0x3fff;
    hbl  = g[G_CRT_HBL >> 2] & 0x3fff;
    vac  = g[G_CRT_VAC >> 2] & 0xfff;
    vbl  = g[G_CRT_VBL >> 2] & 0xfff;
    zoom = g[G_CRT_ZOOM >> 2] & 0x0f;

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
    svga->htotal         = hac + hbl;
    svga->hdisp_time     = hac;
    svga->hdisp          = hac * ppc;
    svga->vtotal         = vac + vbl;
    svga->dispend        = vac;
    svga->vblankstart    = vac;
    svga->vsyncstart     = vac + (g[G_CRT_VFP >> 2] & 0xfff);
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
            svga->fullchange = changeframecount;
        }
    }

    switch (bpp) {
        default:
            svga->map8   = svga->pallook;
            svga->render = n9_render_8bpp;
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

    n9_log("N9: native %ix%i bpp %i ppc %i pitch %i start %06X %f MHz/vclk misc1 %02X\n",
           svga->hdisp, vac, bpp, ppc, svga->rowoffset, svga->memaddr_latch, freq / 1000000.0,
           ibm_rgb528_ramdac_get_indexed(svga->ramdac, 0x70));
}

static void
n9_vblank_start(svga_t *svga)
{
    n9_t *n9 = (n9_t *) svga->priv;

    /* Display start address and source select are taken at vertical blank. */
    if (n9->db_adr_pending) {
        n9->db_adr_pending = 0;
        if (!n9_vga_shown(n9))
            svga->memaddr_latch = n9->gregs[G_DB_ADR >> 2] & 0x1fffff0;
    }

    if (n9_do_log) {
        static int fc;

        if (!(++fc % 600))
            n9_log("N9: frame: render %s map8 %s pallook[6] %06X pal6 %02X%02X%02X dac_type %i mask %02X bpp %i\n",
                   (svga->render == n9_render_8bpp) ? "8bpp" : "other",
                   (svga->map8 == svga->pallook) ? "pallook" : "other", svga->pallook[6],
                   svga->vgapal[6].r, svga->vgapal[6].g, svga->vgapal[6].b, svga->ramdac_type, svga->dac_mask, svga->bpp);
        if (!(fc % 600) && (svga->monitor->target_buffer != NULL) && (svga->hdisp > 400) && (svga->dispend > 300))
            n9_log("N9: frame: line 300: vram %02X target %08X x_add %i y_add %i\n",
                   svga->vram[(svga->memaddr_latch + 300 * svga->rowoffset + 400) & n9->vram_mask],
                   svga->monitor->target_buffer->line[300 + svga->y_add][400 + svga->x_add], svga->x_add, svga->y_add);
    }

    n9->gintp |= 0x01; /* VB_INT */
    n9_update_irq(n9);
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
    n9->svga.changedvram[(addr & n9->vram_mask) >> 12] = changeframecount;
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

static void
n9_mw_writeb(uint32_t addr, uint8_t val, void *priv)
{
    n9_mw_t *mw   = (n9_mw_t *) priv;
    n9_t    *n9   = mw->n9;
    uint32_t hdf  = n9_mw_hdf(mw);
    uint32_t a;
    uint32_t mask = n9->wregs[((mw->idx ? 0x28 : 0x00) + 0x24) >> 2];
    uint8_t  m;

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

    if ((n9->pci_regs[0x04] & PCI_COMMAND_MEM) && (n9->config1 & en) && base) {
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
                uint32_t bitn  = (size ? 0 : (sx & 7)) + col;
                uint32_t a     = n9->dregs[DE_SORG >> 2] + (uint32_t) sy * (n9->dregs[DE_SPTCH >> 2] & 0xffff) +
                             (size ? 0 : (sx >> 3)) + row * rowb + (bitn >> 3);
                int      bit   = (n9->svga.vram[a & n9->vram_mask] >> (bitn & 7)) & 1;

                if (!bit && (style & 0x02))
                    continue;
                src = bit ? fore : back;
            } else if (apat) {
                int size = (apat == 1) ? 8 : 32;

                /* Colour area pattern: taken as packed like the stipple
                   ones, its rows one after another from the start of
                   row sy (a guess; not seen from a driver yet). */
                uint32_t a = n9->dregs[DE_SORG >> 2] + (uint32_t) sy * (n9->dregs[DE_SPTCH >> 2] & 0xffff) +
                             (uint32_t) (((y & (size - 1)) * size) + (x & (size - 1))) * bpp;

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

static void
n9_de_execute(n9_t *n9)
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
        default:
            n9_log("N9: unhandled drawing command %02X\n", opc);
            break;
    }

    n9->dregs[DE_INTP >> 2] |= 1;
    n9_update_irq(n9);
}

static uint32_t
n9_de_read(n9_t *n9, uint32_t off)
{
    off &= 0x1fc;

    switch (off) {
        case DE_FLOW:
            /* PRV during a write transfer: the cache can take data. */
            return n9->xfer.active ? (n9->xfer.read ? 0x01 : 0x09) : 0x00;
        case DE_BUSY:
            return 0;
        case DE_DL_ADR:
        case DE_DL_ADR + 0x100:
            return n9->dregs[DE_DL_ADR >> 2]; /* never busy */
        case DE_DL_CNTRL:
        case DE_DL_CNTRL + 0x100: {
            /* Read back: OVD 7, DLF 8, SEN 9, STOP 10 (the list ran to its end:
               it runs whole as it is triggered). */
            uint32_t c = n9->dregs[DE_DL_CNTRL >> 2];

            return ((c >> 21) & 0x100) | ((c >> 21) & 0x200) | 0x400;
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

static inline uint32_t
n9_vram_l(n9_t *n9, uint32_t addr)
{
    return n9_px_read(n9, addr, 4);
}

/* Display list processor: runs the list from its current address to the end
   address, at once. */
static void
n9_dlp_run(n9_t *n9, uint32_t end)
{
    uint32_t cntrl = n9->dregs[DE_DL_CNTRL >> 2];
    int      fmt1  = !!(cntrl & 0x20000000);
    int      count = 0;

    if (n9_do_log > 1)
        n9_log("N9: DLP %06X-%06X fmt %i\n", n9->dl_ptr, end, fmt1);

    while ((n9->dl_ptr != end) && (count++ < 0x100000)) {
        uint32_t a  = n9->dl_ptr;
        uint32_t w0 = n9_vram_l(n9, a);
        uint32_t w1 = n9_vram_l(n9, a + 4);
        uint32_t w2 = n9_vram_l(n9, a + 8);
        uint32_t w3 = n9_vram_l(n9, a + 12);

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
            n9_log("N9: DLP DMA instruction %08X %08X %08X %08X (not emulated)\n", w0, w1, w2, w3);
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
            n9->dl_ptr                = val & 0x1fffff0;
            return;
        case DE_DL_CNTRL:
        case DE_DL_CNTRL + 0x100:
            n9->dregs[DE_DL_CNTRL >> 2] = val;
            if (!(val & 0x80000000))
                n9_dlp_run(n9, val & 0x1fffff0);
            return;
        case DE_3D_TRIG:
            n9_log("N9: 3D trigger, opcode %02X (not emulated)\n", n9->dregs[DE_CMD_OPC >> 2]);
            n9->dregs[DE_INTP >> 2] |= 1;
            n9_update_irq(n9);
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

static void
n9_xy_writel(UNUSED(uint32_t addr), uint32_t val, void *priv)
{
    n9_xfer_write((n9_t *) priv, val);
}

static void
n9_xy_writew(uint32_t addr, uint16_t val, void *priv)
{
    n9_t *n9 = (n9_t *) priv;

    /* Host data is taken a dword at a time; pair word writes. */
    static uint32_t lo;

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

    acc = (acc & ~(0xffu << ((addr & 3) << 3))) | ((uint32_t) val << ((addr & 3) << 3));
    if ((addr & 3) == 3)
        n9_xfer_write(n9, acc);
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
            /* Memory window 1, shadowed. */
            ret = n9->wregs[(0x28 + (off - 0x40)) >> 2];
            break;
        case 0x68 ... 0x74:
            ret = n9->bios_scratch[(off - 0x68) >> 2];
            break;
        case 0x80 ... 0xbc:
            ret = n9_dac_read(n9, (off - 0x80) >> 2);
            break;
        case 0xd0 ... 0xec:
            ret = n9->dma_regs[(off - 0xd0) >> 2];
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

    n9_log("N9: IO[%02X] = %08X\n", off, val);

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
            n9->dma_regs[(off - 0xd0) >> 2] = val;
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
        case G_DB_PTCH:
            if (!n9_vga_shown(n9))
                svga->rowoffset = val & 0xfffff0;
            svga->fullchange = changeframecount;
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
            return n9->wregs[off >> 2] & ~0x100; /* never busy */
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
            return n9->dma_regs[(off - 0xd0) >> 2];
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
            n9->dma_regs[(off - 0xd0) >> 2] = (n9->dma_regs[(off - 0xd0) >> 2] & ~bmask) | (val & bmask);
            n9_log("N9: DMA[%02X] = %08X (not emulated)\n", off, n9->dma_regs[(off - 0xd0) >> 2]);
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
    return (addr >= 0xa0000) && (addr < 0xc0000) && (n9->vga_ctrl & VC_VGA_EN) && (n9->vga_ctrl & VC_MEM_EN);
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
    b->enabled = (n9->pci_regs[0x04] & PCI_COMMAND_MEM) && (n9->config1 & enable) && b->base;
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
    if (mem && (n9->config1 & C1_EXA) && n9->xy_base)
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

    n9->type = info->local & 0xff;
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

    video_inform(VIDEO_FLAG_TYPE_SPECIAL, n9->agp ? &timing_n9_agp : &timing_n9_pci);

    svga_init(info, &n9->svga, n9, n9->vram_size, n9_recalctimings, n9_vga_in, n9_vga_out, NULL, NULL);
    svga                    = &n9->svga;
    svga->decode_mask       = n9->vram_mask;
    svga->vram_display_mask = n9->vram_mask;
    svga->vblank_start      = n9_vblank_start;
    svga->ramdac            = device_add(&ibm_rgb528_ramdac_device);
    svga->clock_gen         = svga->ramdac;
    svga->getclock          = ibm_rgb528_getclock;
    svga->dac_hwcursor_draw = ibm_rgb528_hwcursor_draw;
    ibm_rgb528_ramdac_set_ref_clock(svga->ramdac, svga, (n9->type == N9_T2R4) ? 37500000.0f : 25175000.0f);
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
    else
        subsys = (memory >= 8) ? 0x04 : 0x00;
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
    } else {
        /* BAR0/1 32 MB windows, BAR2 4 MB XY window, BAR3 reserved, BAR4 64 KB
           registers, BAR5 256 bytes of I/O, 32 KB expansion ROM. */
        n9->bar_mask[0] = 0xfe000000;
        n9->bar_mask[1] = 0xfe000000;
        n9->bar_mask[2] = 0xffc00000;
        n9->bar_mask[3] = 0;
        n9->bar_mask[4] = 0xffff0000;
        n9->bar_mask[5] = 0xffffff00;
        n9->bar[5]      = 0x01;
        n9->bar_reg     = 4;
        n9->bar_io      = 5;
    }

    /* Straps. ID: BASE0/BASE1 32 MB, DDEN per memory, banks, ROM size, VGA
       class, EPROM enabled, interrupt capable. */
    if (n9->type == N9_T2R4) {
        n9->id = 0x0003 /* rev */ | (3 << 6) | (2 << 8) | (3 << 11) | (1 << 21) | (1 << 27) | (1u << 30);
        n9->config2 = 0x00000002 | 0x00000f00 | 0x00030000 | 0x00100000;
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

    n9_update_mappings(n9);

    n9_log("N9: %s, %i MB %s\n", info->name, memory, n9->wram ? "WRAM" : "SGRAM");

    return n9;
}

static void
n9_close(void *priv)
{
    n9_t *n9 = (n9_t *) priv;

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

    n9->svga.fullchange = changeframecount;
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
