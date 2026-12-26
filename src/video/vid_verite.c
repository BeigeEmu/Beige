/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/debug_cmd.h>
#include <beige/device.h>
#include <beige/dma.h>
#include <beige/i2c.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_ddc.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_vga.h>
#include <beige/vid_vinput.h>
#include <beige/vid_vpx3225.h>

#include "cpu.h"
#include "verite/core.h"

#define VERITE_ROM "roms/video/verite/phx49.rom"
#define V2100_ROM  "roms/video/verite/v2100_s220_136a.rom"
#define V2200_ROM  "roms/video/verite/v2200_qdi_144.rom"
/* Beige: the other boards' BIOSes (2026-11-23), as the ROM set names them. */
#define V1000_CANOPUS_ROM   "roms/video/verite/Canopus Total3D (V1000) CAN76.rom"
#define V1000_MIRO_ROM      "roms/video/verite/Hercules Thriller 3D V1000 MIR379 (from MIR379.EXE).rom"
#define V1000_I3D_74_ROM    "roms/video/verite/Intergraph Intense 3D 100 (V1000) 74.rom"
#define V1000_I3D_103A_ROM  "roms/video/verite/Intergraph Intense 3D 100 (V1000) 1.03a.rom"
#define V1000_2105_ROM      "roms/video/verite/Intergraph Intense 3D 100 (V1000) phx2105.rom"
#define V2100_135_ROM       "roms/video/verite/Diamond Stealth II S220 (V2100) PHX4135B 1.35.rom"
#define V2100_131_ROM       "roms/video/verite/Diamond Stealth II S220 (V2100) PHX4131 1.31.rom"
#define V2200_HERC_8N_ROM   "roms/video/verite/Hercules Thriller 3D (V2200) 1.41 FT141_8N.rom"
#define V2200_HERC_8P_ROM   "roms/video/verite/Hercules Thriller 3D (V2200) 1.41 FT141_8P.rom"
#define V2200_HERC_4_ROM    "roms/video/verite/Hercules Thriller 3D (V2200) 1.41 (from thb141_4.exe).rom"
#define V2200_161_ROM       "roms/video/verite/Rendition V2200 Phoenix 01_07_99 AxlePCI.vbi"
#define ROM_SIZE   0x8000 /* the x86 image, and the V1000's ROM */
/* Beige: Creative's 3D Blaster PCI (CT6240; upstream PR 9693): its 128 KB flash,
   Creative's x86 BIOS 1.10.03P3 in the first 32 KB, the CGL loader the V1000
   reads at FFF10000h, the reset loop at 1FFF0h. Built from Creative's BIOS with
   upstream's tools/rendition/creative_cgl (CT6240 entry in CLAUDE.md). */
#define CT6240_ROM    "roms/video/creative_ct6240/ct6240-cgl-rev3.rom"
#define CT6240_FLASH  0x20000
#define CT6240_LOADER 0x10000
/* Beige: where Creative's Win9x driver (3DBPCI.DRV 1998-07) looks for the board's
   signature: it has the RISC load the bytes at FFF11000h one by one through the
   debug port and compares the first 8 with "htaKlaka" (its data at 039Eh), or
   Windows reports the adapter type incorrect. The NT 4 driver (3DBPCI.DLL
   4.03.00.2101) also wants an "i" at FFF1100Bh, or it refuses every mode but
   640x480 in 256 colours. Upstream's image leaves that area
   erased (the original flash is not dumped); the bytes are put there when it is. */
#define CT6240_SIGNATURE 0x11000
#define BAR_SIZE   0x1000000
#define MMIO_SIZE  0x40000
#define TICK_US    50
#define MODE_VESA  0x01 /* Mode register: A0000h window in native mode */
#define MODE_VGA   0x02 /* Mode register: VGA mode, else native */

enum {
    CRTC_CTL    = 0x84,
    CRTC_HORZ   = 0x88,
    CRTC_VERT   = 0x8c,
    FRAME_BASE  = 0x94,
    CRTC_OFFSET = 0x98,
    CRTC_STATUS = 0x9c,
    MEM_CTL     = 0xa0,
    CURSOR_BASE = 0xac,
    RAMDAC      = 0xb0,
    PCLK_PLL    = 0xc0,
    SUBSYSTEM   = 0xe0, /* Beige: the V2x00's sub-vendor ID, as the RISC stores it */
    PCI_66MHZ   = 0xe4, /* Beige: the V2x00's 66 MHz bit (FFE00704h bit 0) */
    VIN_EVEN    = 0xd0, /* Beige: the V2200's video input */
    VIN_ODD     = 0xd4
};

/* The boards (device_t local). */
enum {
    VERITE_V1000,
    VERITE_V2100,
    VERITE_V2200,
    VERITE_CT6240 /* Beige: a V1000 (`chip`) on Creative's board (`creative`) */
};

typedef struct {
    vga_t         vga;
    rom_t         bios;
    mem_mapping_t linear;
    mem_mapping_t banked;
    mem_mapping_t mmio;
    int           chip;
    int           creative; /* Beige: the CT6240 */
    uint32_t      vram_size, rom_size, mmio_base, subsystem, pci_66mhz;
    pc_timer_t    timer;
    verite_core  *core;
    void         *ramdac;
    uint8_t       regs[256];
    uint8_t       pci_slot, irq_state, irq_line, irq_asserted, command;
    uint8_t       bar_hi, io_hi, io_installed, endian, pci_control, mode;
    uint32_t      rom_bar, bank, frame, pitch;
    uint64_t      time_ns;
    uint64_t      io_log; /* debug_cmd "dev io N": host register writes left to log */
    void         *i2c, *ddc; /* the V2x00's DDC lines, CRTCCtl bits 7:5 */
    uint32_t      frame_flags;
    uint32_t      v1k_shift, v1k_pll; /* Beige: the V1000's serial clock chip: the bits coming in, the latched word */
    /* The V2200's video input port, fed by a VPX 3225D on the DDC lines
       (the Hercules Thriller 3D's capture), and the source it decodes. */
    vinput_t     *vin;
    vpx3225_t    *vpx;
    pc_timer_t    vin_timer;
    uint8_t       vin_line[VPX3225_MAX_LINE];
    /* Beige: on the VGA core (vid_vga_core.c) unless the old one is forced. */
    int           on_core;
    int           core_native;    /* the native CRTC drives the display (verite_core_timing()) */
    int           core_vsync_end; /* the line its vertical sync ends at */
    int           core_h[4];      /* its horizontal sections in characters: active, front porch, sync, back porch */
    int           core_v[4];      /* ... and vertical ones in lines */
    int           core_frame;     /* the frame the pointer's registers were taken in */
} verite_t;

static const uint16_t dac_ports[] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };

static const video_timings_t verite_timing = { VIDEO_PCI, 2, 2, 1, 20, 20, 21 };

static uint32_t
verite_reg(const verite_t *v, uint8_t reg)
{
    return v->regs[reg] | ((uint32_t) v->regs[reg + 1] << 8) | ((uint32_t) v->regs[reg + 2] << 16) | ((uint32_t) v->regs[reg + 3] << 24);
}

static void
verite_render(svga_t *svga)
{
    const verite_t *v = svga->priv;
    int             y = svga->displine + svga->y_add;
    if (y < 0 || y >= 2048 || !svga->monitor->target_buffer)
        return;

    uint32_t      *pixel = &svga->monitor->target_buffer->line[y][svga->x_add];
    uint32_t       addr  = v->frame + v->pitch * (svga->displine >> !!(verite_reg(v, CRTC_CTL) & 0x20000));
    const uint8_t *ram   = svga->vram;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    uint32_t vmask = v->vram_size - 1;
    for (int x = 0; x < svga->hdisp; x++) {
        uint32_t a = addr & vmask;
        switch (svga->bpp) {
            case 8:
                pixel[x] = svga->map8[ram[a ^ 3] & svga->dac_mask];
                addr++;
                break;
            case 15:
            case 16:
                {
                    /* Beige: the RISC's half-word at A is the little-endian one at
                       A ^ 2 (verite_core.c); it was read the other way round, so
                       Windows 98's 16 bpp desktop came out in the wrong colours. */
                    uint16_t color = ram[a ^ 2] | ((uint16_t) ram[(a ^ 2) + 1] << 8);
                    pixel[x]       = (svga->bpp == 15 ? video_15to32 : video_16to32)[color];
                    addr += 2;
                    break;
                }
            default:
                pixel[x] = ((uint32_t) ram[(a + 2) & vmask] << 16) | ((uint32_t) ram[(a + 1) & vmask] << 8) | ram[a];
                addr += 4;
                break;
        }
    }
}

/* Beige: the Bt485 shows its cursor on VGA port data only while CDE is
   asserted (Bt485A data sheet, CDE/CBLANK* table). Windows 98's rend.drv
   leaves the cursor on when it hands the card to a full-screen DOS box, so in
   VGA mode the V1000 must hold CDE low (inferred): no cursor there. */
static void
verite_hwcursor_draw(svga_t *svga, int displine)
{
    const verite_t *v = svga->priv;
    if (!(verite_reg(v, CRTC_CTL) & 0x1000) || (v->mode & MODE_VGA))
        return;
    if (v->chip != VERITE_V1000) {
        /* Beige: the V2x00's cursor is 64 x 64, in its memory at CursorBase:
           a line's two planes, 8 bytes each and the left pixel in
           the top bit (big-endian, as the RISC addresses them), the bottom line
           first. The integrated palette draws it as a Bt485 would. */
        uint8_t       *cd   = bt48x_cursor64_data(v->ramdac);
        const uint8_t *ram  = svga->vram;
        uint32_t       base = verite_reg(v, CURSOR_BASE) & 0xfffc00;
        int            row  = displine - svga->dac_hwcursor_latch.y;
        if (row >= 0 && row < 64) {
            for (int k = 0; k < 8; k++) {
                uint32_t a            = base + 16 * (63 - row) + k;
                cd[row * 8 + k]       = ram[(a ^ 3) & (v->vram_size - 1)];
                cd[512 + row * 8 + k] = ram[((a + 8) ^ 3) & (v->vram_size - 1)];
            }
        }
        svga->dac_hwcursor_latch.cur_xsize = svga->dac_hwcursor_latch.cur_ysize = 64;
    }
    bt48x_hwcursor_draw(svga, displine);
}

/* Beige: the V1000's 16-bit pixels are 5:6:5 (16) only when both CRTCCtl (bpp)
   and its Bt485 (command register 1 bit 3) say so, else 5:5:5 (15). XFree86
   sets both alike, but two of the DOS libraries don't, and both draw 1555:
   - Speedy3D (Scorched Planet): CRTCCtl at 565 (4), the Bt485 at 555;
   - Creative's CGL (Battle Arena Toshinden): CRTCCtl at 1555 (6), the Bt485
     at 565 through its palette, with the green loaded doubled to drop the
     sixth bit.
   Shown as 565, both came out pink and olive. */
static int
verite_v1000_bpp(verite_t *v, int bpp)
{
    return ((bpp == 16) && (bt48x_ramdac_in(0x3c8, 0, 1, v->ramdac, &v->vga.svga) & 0x08)) ? 16 : 15;
}

/* Beige: the V1000's pixel clock, from the clock chip beside it. 20 bits go in one by one through
   C0h, the highest first, and a read of C0h latches them: M - 2 in bits 17:10, P in 9:8, N - 2 in
   6:0, for 14.318 MHz * 2 * M / N / 2^P (as XFree86's rendition driver has it); the Bt485's x2 doubles
   it. A refresh rate outside 40-200 Hz, or no word yet, keeps 60 Hz. */
static double
verite_v1000_clock(const verite_t *v, double total)
{
    if (v->v1k_pll) {
        double hz = 14318180.0 * 2.0 * (((v->v1k_pll >> 10) & 0xff) + 2) / ((v->v1k_pll & 0x7f) + 2) / (1 << ((v->v1k_pll >> 8) & 3));

        if (bt48x_clock_doubled(v->ramdac))
            hz *= 2.0;
        if ((hz / total >= 40.0) && (hz / total <= 200.0))
            return hz;
    }
    return 60.0 * total;
}

static void
verite_recalctimings(svga_t *svga)
{
    verite_t *v   = svga->priv;
    uint32_t  ctl = verite_reg(v, CRTC_CTL);
    if (!(ctl & 0x1000) || (v->mode & MODE_VGA)) {
        /* Beige: in VGA mode the card drives the Bt485's PORTSEL to its VGA
           path, whatever pixel port mode CR1/CR2 hold (Windows 98's rend.drv
           leaves them at 16 bpp, and the BIOS never resets them). */
        if (svga->bpp != 8) {
            svga->bpp = 8;
            svga_recalctimings(svga);
        }
        return;
    }

    int bpp;
    switch (ctl & 15) {
        case 1:
        case 2:
            bpp = 8;
            break;
        case 4:
            bpp = 16;
            break;
        case 6:
            bpp = 15;
            break;
        case 12:
            bpp = 32;
            break;
        default:
            return;
    }
    if ((v->chip == VERITE_V1000) && ((bpp == 15) || (bpp == 16))) {
        bpp = verite_v1000_bpp(v, bpp);
    }

    uint32_t horz  = verite_reg(v, CRTC_HORZ);
    uint32_t vert  = verite_reg(v, CRTC_VERT);
    int      width = ((horz & 0xff) + 1) * 8;
    int      total = width + 8 * (3 + ((horz >> 9) & 63) + ((horz >> 16) & 31) + ((horz >> 21) & 7));
    int      lines = (vert & 0x7ff) + 1;
    int      front = ((vert >> 20) & 63) + 1;
    int      sync  = ((vert >> 17) & 7) + 1;
    int      back  = ((vert >> 11) & 63) + 1;
    unsigned bytes = width * ((bpp + 7) / 8);
    unsigned fifo  = (v->chip != VERITE_V1000 && (ctl & 0x800000)) ? 256 : ((ctl & 0x10) ? 128 : 64);

    v->frame = verite_reg(v, FRAME_BASE) & 0xffffff;
    v->pitch = ((bytes - !(v->frame & 7)) / fifo * fifo) + (verite_reg(v, CRTC_OFFSET) & 0xffff);
    if (v->pitch < bytes)
        v->pitch = bytes;

    svga->render = verite_render;
    svga->bpp    = bpp;
    svga->hdisp = svga->hdisp_time = width;
    svga->htotal                   = total;
    svga->hblankstart              = width - 1;
    svga->hblank_end_val           = total - 1;
    svga->hblank_end_mask          = 0xfff;
    svga->dots_per_clock           = 1;
    svga->dispend = svga->vblankstart = lines;
    svga->vsyncstart                  = lines + front;
    svga->vtotal                      = lines + front + sync + back;
    svga->clock                       = (cpuclock * (double) (1ULL << 32)) / (60.0 * total * svga->vtotal);
    if (v->chip == VERITE_V1000)
        svga->clock = (cpuclock * (double) (1ULL << 32)) / verite_v1000_clock(v, (double) total * svga->vtotal);
    else {
        /* Beige: the V2x00's pixel clock PLL: 14.318 MHz * M / N
           / P (M 8:0, P 12:9, N 18:13), halved by ExtraDiv2, doubled by
           DoubleClock; a refresh rate outside 40-200 Hz keeps 60 Hz. */
        uint32_t pll = verite_reg(v, PCLK_PLL);
        unsigned m = pll & 0x1ff, p = (pll >> 9) & 15, n = (pll >> 13) & 63;
        if (m && n && p) {
            double hz = 14318180.0 * m / n / p;
            if (pll & 0x200000)
                hz /= 2.0;
            if (pll & 0x4000000)
                hz *= 2.0;
            double refresh = hz / ((double) total * svga->vtotal);
            if (refresh >= 40.0 && refresh <= 200.0)
                svga->clock = (cpuclock * (double) (1ULL << 32)) / hz;
        }
    }
    /* Beige: the timings above are in pixels. The SVGA core multiplies a line by
       the VGA character width (and doubles it for SR01 bit 3), which ran native
       modes at 60/9 Hz. */
    svga->char_width = 1;
    if (svga->seqregs[1] & 8)
        svga->clock /= 2.0;
    svga->interlace = svga->linedbl = svga->rowcount = 0;
    svga->split                                      = 0x1000;
    svga->monitor->mon_overscan_x = svga->monitor->mon_overscan_y = 0;
}

/* ------------------------------------------------------------------------- */
/* Beige: the VGA core's hooks (vid_vga_core.c).                             */
/* ------------------------------------------------------------------------- */

/* The native CRTC (CRTCCtl bit 12, outside VGA mode): CRTCHorz in characters of 8 pixels --
   display (7:0), back porch (14:9), sync (20:16), front porch (23:21), each "count - 1"
   (XFree86 vmodes.c; the old code only sums them) --
   and CRTCVert in lines -- display (10:0), back porch (16:11), sync (19:17), front porch
   (25:20) -- as verite_recalctimings() has them; the frame at FrameBase, the pitch from the
   FIFO size and CRTCOffset, pixels big-endian in the RISC's words. */
static void
verite_core_native(verite_t *v, vgacore_t *c, uint32_t ctl)
{
    svga_t  *svga = &v->vga.svga;
    int      bpp;
    switch (ctl & 15) {
        case 1:
        case 2:
            bpp = 8;
            break;
        case 4:
            bpp = 16;
            break;
        case 6:
            bpp = 15;
            break;
        case 12:
            bpp = 32;
            break;
        default:
            v->core_native = 0;
            return;
    }
    if ((v->chip == VERITE_V1000) && ((bpp == 15) || (bpp == 16)))
        bpp = verite_v1000_bpp(v, bpp);

    uint32_t horz  = verite_reg(v, CRTC_HORZ);
    uint32_t vert  = verite_reg(v, CRTC_VERT);
    int      hdisp = (int) (horz & 0xff) + 1;
    int      hbp   = (int) ((horz >> 9) & 63) + 1;
    int      hsw   = (int) ((horz >> 16) & 31) + 1;
    int      hfp   = (int) ((horz >> 21) & 7) + 1;
    int      lines = (int) (vert & 0x7ff) + 1;
    int      front = (int) ((vert >> 20) & 63) + 1;
    int      sync  = (int) ((vert >> 17) & 7) + 1;
    int      back  = (int) ((vert >> 11) & 63) + 1;
    int      width = hdisp * 8;
    int      total = hdisp + hfp + hsw + hbp;
    int      vtot  = lines + front + sync + back;
    unsigned bytes = width * ((bpp + 7) / 8);
    unsigned fifo  = (v->chip != VERITE_V1000 && (ctl & 0x800000)) ? 256 : ((ctl & 0x10) ? 128 : 64);
    double   hz    = 60.0 * total * 8 * vtot;

    v->frame = verite_reg(v, FRAME_BASE) & 0xffffff;
    v->pitch = ((bytes - !(v->frame & 7)) / fifo * fifo) + (verite_reg(v, CRTC_OFFSET) & 0xffff);
    if (v->pitch < bytes)
        v->pitch = bytes;

    if (v->chip == VERITE_V1000)
        hz = verite_v1000_clock(v, (double) total * 8 * vtot);
    else {
        /* The V2x00's pixel clock PLL, as verite_recalctimings(). */
        uint32_t pll = verite_reg(v, PCLK_PLL);
        unsigned m = pll & 0x1ff, p = (pll >> 9) & 15, n = (pll >> 13) & 63;
        if (m && n && p) {
            double f = 14318180.0 * m / n / p;
            if (pll & 0x200000)
                f /= 2.0;
            if (pll & 0x4000000)
                f *= 2.0;
            double refresh = f / ((double) total * 8 * vtot);
            if (refresh >= 40.0 && refresh <= 200.0)
                hz = f;
        }
    }
    c->dot_clock = hz;
    svga->clock  = (cpuclock * (double) (1ULL << 32)) / hz;
    c->dots      = 8;
    c->dot_div   = 1;
    c->skew      = 0;

    c->htotal          = total;
    c->hdispend        = hdisp;
    c->hblank_start    = hdisp;
    c->hblank_end      = 0;
    c->hblank_end_mask = 0xffff;
    c->hsync_start     = hdisp + hfp;
    c->hsync_end       = (hdisp + hfp + hsw) & 0x1f;
    c->vtotal          = vtot;
    c->vdispend        = lines;
    c->vblank_start    = lines - 1;
    c->vblank_end      = vtot - 1;
    c->vblank_end_mask = 0xffff;
    c->vsync_start     = lines + front;
    c->vsync_end       = (lines + front + sync) & 0x0f;
    c->line_compare    = 0xffff;
    /* CRTCCtl bit 17: every line shown twice (the old renderer's displine >> 1). */
    c->dscan           = !!(ctl & 0x20000);

    c->ext.fb          = 1;
    c->ext.spare_disp  = 1;
    c->ext.fb_start    = v->frame;
    c->ext.fb_step     = v->pitch;
    c->ext.fb_swap     = (bpp == 8) ? 3 : ((bpp == 32) ? 0 : 2);
    c->ext.pix8        = 3;
    c->ext.hicolor     = (bpp > 8) ? bpp : 0;
    c->ext.own_border  = 1;
    c->ext.no_pas      = 1;
    c->ext.border_rgb  = 0;
    svga->bpp          = bpp;
    v->core_native     = 1;
    v->core_vsync_end  = lines + front + sync;
    v->core_h[0] = hdisp, v->core_h[1] = hfp, v->core_h[2] = hsw, v->core_h[3] = hbp;
    v->core_v[0] = lines, v->core_v[1] = front, v->core_v[2] = sync, v->core_v[3] = back;
}

static void
verite_core_timing(svga_t *svga)
{
    verite_t  *v   = (verite_t *) svga->priv;
    vgacore_t *c   = (vgacore_t *) svga->vgacore;
    uint32_t   ctl = verite_reg(v, CRTC_CTL);

    v->core_native = 0;
    /* In VGA mode the card drives the Bt485's VGA path, whatever pixel port mode it holds. */
    svga->bpp = 8;
    if ((ctl & 0x1000) && !(v->mode & MODE_VGA))
        verite_core_native(v, c, ctl);
}

/* Dot d of the display line, or NULL. */
static uint32_t *
verite_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c = (const vgacore_t *) svga->vgacore;
    uint32_t        *cell;
    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / (c->dots * c->dot_div));
    return cell ? (cell + (d % (c->dots * c->dot_div))) : NULL;
}

/* The Bt485's pointer, only in native mode (verite_hwcursor_draw()): latched once a frame. */
static int
verite_core_pointer(svga_t *svga, int line, int draw)
{
    verite_t        *v = (verite_t *) svga->priv;
    const vgacore_t *c = (const vgacore_t *) svga->vgacore;
    hwcursor_t      *h = &svga->dac_hwcursor_latch;
    int              row;
    int              size;
    uint32_t         buf[64];

    if (v->core_frame != c->frame) {
        v->core_frame = c->frame;
        *h            = svga->dac_hwcursor;
        if (v->chip != VERITE_V1000)
            h->cur_xsize = h->cur_ysize = 64;
    }
    row = line - h->y;
    if (!v->core_native || !h->ena || (row < 0) || (row >= h->cur_ysize))
        return 0;
    if (!draw)
        return 1;
    size = h->cur_xsize;
    if ((size <= 0) || (size > 64))
        return 1;
    if (v->chip != VERITE_V1000) {
        /* The V2x00's cursor in its memory at CursorBase, as verite_hwcursor_draw(). */
        uint8_t       *cd   = bt48x_cursor64_data(v->ramdac);
        const uint8_t *ram  = svga->vram;
        uint32_t       base = verite_reg(v, CURSOR_BASE) & 0xfffc00;
        for (int k = 0; k < 8; k++) {
            uint32_t a            = base + 16 * (63 - row) + k;
            cd[row * 8 + k]       = ram[(a ^ 3) & (v->vram_size - 1)];
            cd[512 + row * 8 + k] = ram[((a + 8) ^ 3) & (v->vram_size - 1)];
        }
    }
    for (int i = 0; i < size; i++) {
        const uint32_t *o = verite_core_dot(svga, h->x + i);
        buf[i]            = o ? *o : 0;
    }
    bt48x_cursor_line(svga, row, 0, buf, size);
    for (int i = 0; i < size; i++) {
        uint32_t *o = verite_core_dot(svga, h->x + i);
        if (o)
            *o = buf[i];
    }
    return 1;
}

static void
verite_core_init(verite_t *v)
{
    svga_t    *svga = &v->vga.svga;
    vgacore_t *c;

    /* No VGA retrace interrupt: the old code wires none (INTA is the RISC's). */
    /* The V2x00 BIOS's 320-wide modes start blanking at the display's end with a display
       enable skew of one character (CR02 28h, CR03 B0h in mode Dh): the chip shows all 40
       characters, so blanking must spare the skewed display. */
    vgacore_init(svga, VGACORE_NO_IRQ | VGACORE_BLANK_CLIP);
    c              = (vgacore_t *) svga->vgacore;
    c->timing_hook = verite_core_timing;
    c->pointer     = verite_core_pointer;
    c->card        = v;
    v->core_frame  = -1;
    svga_recalctimings(svga);
}

static void
verite_redraw(void *priv)
{
    verite_t *v = priv;
    if (v->on_core) {
        vgacore_invalidate(&v->vga.svga);
        return;
    }
    v->vga.svga.fullchange = v->vga.svga.monitor->mon_changeframecount;
}

static uint32_t
verite_ext_read(void *priv, uint8_t reg, uint8_t len)
{
    verite_t *v      = priv;
    svga_t   *svga   = &v->vga.svga;
    uint32_t  status = 0;
    int       native = svga->render == verite_render;
    /* Beige: CRTCStatus as XFree86's v1kregs.h has it: the vertical state in
       bits 23:22 (01 front porch, 11 sync, 10 back porch), the scan lines left
       in 21:11, the horizontal state in 10:9. Windows 98's rend.drv waits for
       the vertical sync bits before it moves the frame base. */
    if (v->on_core) {
        /* The core's beam: the same states from its counters. */
        const vgacore_t *c = (const vgacore_t *) svga->vgacore;
        int              hc;
        int              vc;
        vgacore_beam(svga, &hc, &vc);
        native = v->core_native;
        if (native) {
            /* CRTCStatus: 7:0 characters left in the current horizontal section, 10:9 its
               state, 21:11 lines left in the current vertical section, 23:22 its state -- 0
               active, 1 front porch, 3 sync, 2 back porch. */
            static const uint32_t state[4] = { 0, 1, 3, 2 };
            int                   h = hc;
            int                   y = vc;
            int                   i;
            for (i = 0; (i < 3) && (h >= v->core_h[i]); i++)
                h -= v->core_h[i];
            status |= ((uint32_t) (v->core_h[i] - h) & 0xff) | (state[i] << 9);
            for (i = 0; (i < 3) && (y >= v->core_v[i]); i++)
                y -= v->core_v[i];
            status |= (((uint32_t) (v->core_v[i] - y) & 0x7ff) << 11) | (state[i] << 22);
        } else {
            if (vgacore_vretrace(svga))
                status = 3u << 22;
            else if (vc >= c->vdispend)
                status = (vc < c->vsync_start ? 1u : 2u) << 22;
            if ((hc >= c->hdispend) || (vc >= c->vdispend))
                status |= 1u << 9;
        }
    } else {
    if (svga->cgastat & 8)
        status = 3u << 22;
    else if (svga->vc >= svga->dispend)
        status = (svga->vc < svga->vsyncstart ? 1u : 2u) << 22;
    if (svga->cgastat & 1)
        status |= 1u << 9;
    if (native && (svga->vc < svga->dispend))
        status |= ((uint32_t) (svga->dispend - svga->vc) & 0x7ff) << 11;
    }

    if (v->chip == VERITE_V1000 && reg == PCLK_PLL && v->v1k_pll != v->v1k_shift) {
        v->v1k_pll = v->v1k_shift;
        svga_recalctimings(svga);
    }

    uint32_t value = 0;
    for (unsigned i = 0; i < len; i++) {
        uint8_t r    = reg + i;
        uint8_t byte = v->regs[r];
        if (r >= RAMDAC && r < RAMDAC + 16)
            byte = bt48x_ramdac_in(dac_ports[r & 3], r & 4, r & 8, v->ramdac, svga);
        else if (r >= CRTC_STATUS && r < CRTC_STATUS + 4)
            byte = status >> (8 * (r - CRTC_STATUS));
        else if (r >= CRTC_CTL && r < CRTC_CTL + 4) {
            /* Bits 14, 16 and 18 are status, read-only: a written 1 does not
               read back (86Box PR 9296). */
            byte = (byte & ~(0x54000u >> (8 * (r - CRTC_CTL)))) | (v->frame_flags >> (8 * (r - CRTC_CTL)));
            /* Beige: the V2x00's DDC pins: the clock (bit 6)
               and, unless driven (bit 5), the data (bit 7) read the bus. */
            if (r == CRTC_CTL && v->i2c) {
                byte = (byte & ~0x40) | (i2c_gpio_get_scl(v->i2c) ? 0x40 : 0);
                if (!(byte & 0x20))
                    byte = (byte & ~0x80) | (i2c_gpio_get_sda(v->i2c) ? 0x80 : 0);
            }
        }
        value |= (uint32_t) byte << (8 * i);
    }
    return value;
}

static void
verite_ext_write(void *priv, uint8_t reg, uint32_t value, uint8_t len)
{
    verite_t *v = priv;
    for (unsigned i = 0; i < len; i++) {
        uint8_t r    = reg + i;
        uint8_t byte = value >> (8 * i);
        if (r >= RAMDAC && r < RAMDAC + 16) {
            bt48x_ramdac_out(dac_ports[r & 3], r & 4, r & 8, byte, v->ramdac, &v->vga.svga);
        } else {
            v->regs[r] = byte;
        }
    }
    if (v->chip == VERITE_V1000 && reg == PCLK_PLL)
        v->v1k_shift = ((v->v1k_shift << 1) | (value & 1)) & 0xfffff;
    if (reg < FRAME_BASE + 4 && reg + len > FRAME_BASE)
        v->frame_flags &= ~0x44000;
    if ((reg < CRTC_STATUS && reg + len > CRTC_CTL) || (v->chip != VERITE_V1000 && reg < PCLK_PLL + 4 && reg + len > PCLK_PLL)) {
        svga_recalctimings(&v->vga.svga);
        verite_redraw(v);
    }
    if (v->chip != VERITE_V1000 && reg == SUBSYSTEM)
        v->subsystem = value;
    if (v->chip != VERITE_V1000 && reg == PCI_66MHZ)
        v->pci_66mhz = value & 1;
    if (v->i2c && reg <= CRTC_CTL && reg + len > CRTC_CTL) {
        /* DDC: writing 0 to bit 6 pulls the clock low, 1 lets it go; bit 7
           drives the data while bit 5 is set. */
        uint8_t ctl = v->regs[CRTC_CTL];
        i2c_gpio_set(v->i2c, !!(ctl & 0x40), (ctl & 0x20) ? !!(ctl & 0x80) : 1);
    }
}

static uint32_t
verite_dma_read(void *priv, uint32_t address)
{
    const verite_t *v = priv;
    uint8_t         data[4];
    if (!(v->command & 4))
        return UINT32_MAX;
    dma_bm_read(address, data, sizeof(data), 4);
    return data[0] | ((uint32_t) data[1] << 8) | ((uint32_t) data[2] << 16) | ((uint32_t) data[3] << 24);
}

static const verite_board board = { verite_ext_read, verite_ext_write, verite_dma_read };

static void
verite_update_bank(verite_t *v)
{
    uint32_t bank = verite_core_bank(v->core) & 0xffe000;
    v->bank       = bank;
    /* Beige: Mode register (72h) as XFree86's v1kregs.h has it: bit 1 VGA
       mode, else native; bit 0 opens the banked A0000h window in native mode
       only. Native mode without bit 0 (XFree86 writes 00h) decodes neither. */
    if (!(v->command & 2) || !(v->mode & (MODE_VGA | MODE_VESA))) {
        mem_mapping_disable(&v->vga.svga.mapping);
        mem_mapping_disable(&v->banked);
    } else if (!(v->mode & MODE_VGA)) {
        mem_mapping_disable(&v->vga.svga.mapping);
        mem_mapping_enable(&v->banked);
    } else {
        mem_mapping_disable(&v->banked);
        mem_mapping_enable(&v->vga.svga.mapping);
    }
}

static void
verite_settle(verite_t *v)
{
    static const uint8_t endian_xor[] = { 0, 3, 1, 2 };
    uint32_t             status       = verite_core_status(v->core);
    v->endian                         = endian_xor[(status >> 8) & 3];
    uint8_t mode                      = verite_core_mode(v->core);
    if ((v->mode ^ mode) & (MODE_VGA | MODE_VESA)) {
        v->mode = mode;
        verite_update_bank(v);
        svga_recalctimings(&v->vga.svga);
        verite_redraw(v);
    }
    if (status & 2)
        verite_redraw(v);
    uint8_t asserted = status & 1;
    if (asserted != v->irq_asserted) {
        v->irq_asserted = asserted;
        pci_irq(v->pci_slot, PCI_INTA, 0, asserted, &v->irq_state);
    }
}

static void
verite_run(verite_t *v)
{
    verite_core_run(v->core, v->time_ns, v->vga.svga.vram, v->vram_size, &board, v);
    verite_settle(v);
}

static void
verite_timer(void *priv)
{
    verite_t *v = priv;
    timer_advance_u64(&v->timer, TICK_US * TIMER_USEC);
    v->time_ns += TICK_US * 1000;
    verite_run(v);
}

static void
verite_vsync(svga_t *svga)
{
    verite_t *v    = svga->priv;
    v->frame_flags = (v->frame_flags ^ 0x10000) | 0x44000;
    if (verite_reg(v, CRTC_CTL) & 0x400) {
        verite_core_retrace(v->core);
        verite_settle(v);
    }
}

/* Beige: a field of the V2200's video input: the decoder's
   active bytes of each line go to VInEvenBase or VInOddBase plus the line
   times VInStride, reordered by VInOrder, scissored to VInStride bytes and
   VInMaxVert lines; then the field's interrupt. VBI capture, the store
   queue reservation and the memory write interrupts are not modelled. */
static void
verite_vin_field(void *priv)
{
    static const uint16_t max_vert[8] = { 240, 263, 287, 313, 540, 590, 720, 788 };
    static const uint16_t strides[8]  = { 1280, 1536, 1600, 2048, 2560, 3072, 3200, 4096 };
    static const uint8_t  orders[4][4] = { { 3, 0, 1, 2 }, { 1, 0, 3, 2 }, { 0, 1, 2, 3 }, { 0, 3, 2, 1 } };
    verite_t *v      = priv;
    double    period = v->vin ? vinput_field_period(v->vin) : 16683.0;
    uint32_t  even   = verite_reg(v, VIN_EVEN);
    uint32_t  odd    = verite_reg(v, VIN_ODD);
    int       field_odd;

    timer_advance_u64(&v->vin_timer, (uint64_t) (period * TIMER_USEC));
    vpx3225_next_field(v->vpx);
    field_odd = !vpx3225_field(v->vpx);
    if (!(odd >> 30))
        return;
    if (!(field_odd && (odd & (1u << 29)))) {
        uint32_t       base   = ((field_odd ? odd : even) & 0x1fffff) << 3;
        uint32_t       stride = strides[(even >> 27) & 7];
        int            lines  = vpx3225_field_lines(v->vpx);
        const uint8_t *order  = orders[(odd >> 24) & 3];
        uint32_t       mask   = v->vram_size - 1;

        for (int l = 0; l < lines; l++) {
            /* The line address moves on every scan line from the end of
               VSync, with or without active data. */
            int      row = vpx3225_line_row(v->vpx, l);
            int      n;
            uint32_t addr;
            if ((row < 0) || (row >= max_vert[(even >> 24) & 7]))
                continue;
            n    = vpx3225_line(v->vpx, l, v->vin_line);
            addr = base + (uint32_t) row * stride;
            if ((uint32_t) n > stride)
                n = (int) stride;
            for (int i = 0; i + 3 < n; i += 4) {
                for (int k = 0; k < 4; k++) {
                    /* Byte addresses as the chip has them: its words are
                       big-endian, kept byte-swapped in vram (the core's
                       mem_write8()). */
                    uint32_t a                         = ((addr + i + order[k]) & mask) ^ 3;
                    v->vga.svga.vram[a]                = v->vin_line[i + k];
                    v->vga.svga.changedvram[a >> 12] = v->vga.svga.monitor->mon_changeframecount;
                    if (v->on_core)
                        vgacore_mark(&v->vga.svga, a);
                }
            }
        }
    }
    verite_run(v);
    verite_core_vin_field(v->core, field_odd);
    verite_settle(v);
}

static uint32_t
verite_port_read(uint16_t port, uint8_t len, verite_t *v)
{
    uint8_t reg = port & 0xff;
    verite_run(v);
    if (reg >= 0x80)
        return verite_ext_read(v, reg, len);
    uint32_t value = verite_core_read(v->core, reg, len, v->vga.svga.vram, v->vram_size);
    verite_settle(v);
    return value;
}

static void
verite_port_write(uint16_t port, uint32_t value, uint8_t len, verite_t *v)
{
    uint8_t reg = port & 0xff;
    if (v->io_log) {
        v->io_log--;
        pclog("[VERITE] host %02X/%d = %08X at %04X:%08X\n", reg, len, value, CS, cpu_state.pc);
    }
    verite_run(v);
    if (reg >= 0x80)
        verite_ext_write(v, reg, value, len);
    else {
        verite_core_write(v->core, reg, value, len, v->vga.svga.vram, v->vram_size, &board, v);
        /* Beige: Debug (48h) bit 5 drives the reset pin of the devices outside the chip (XFree86's
           SOFTXRESET), the V1000's Bt485. The BIOS pulses it in every VGA mode set: without it a
           driver's 8-bit palette stayed on and the text came out a quarter as bright. */
        if ((v->chip == VERITE_V1000) && (reg <= 0x48) && (reg + len > 0x48) && ((value >> (8 * (0x48 - reg))) & 0x20))
            bt48x_reset(v->ramdac, &v->vga.svga);
        if (reg < 0x10)
            verite_run(v);
        if ((reg <= 0x48 && reg + len > 0x48) || (reg < 0x78 && reg + len > 0x72))
            verite_update_bank(v);
        verite_settle(v);
    }
}

static uint8_t
verite_in(uint16_t port, void *priv)
{
    return verite_port_read(port, 1, priv);
}
static uint16_t
verite_inw(uint16_t port, void *priv)
{
    return verite_port_read(port, 2, priv);
}
static uint32_t
verite_inl(uint16_t port, void *priv)
{
    return verite_port_read(port, 4, priv);
}
static void
verite_out(uint16_t port, uint8_t val, void *priv)
{
    verite_port_write(port, val, 1, priv);
}
static void
verite_outw(uint16_t port, uint16_t val, void *priv)
{
    verite_port_write(port, val, 2, priv);
}
static void
verite_outl(uint16_t port, uint32_t val, void *priv)
{
    verite_port_write(port, val, 4, priv);
}

static uint8_t
verite_vga_in(uint16_t port, void *priv)
{
    verite_t *v = priv;
    /* Beige: 3C7h reads the VGA's DAC state (0 after a write index, 3 after a read
       one), not the Bt485's address register, which the chip's own registers still
       give. Inferred from the boards' BIOSes: their save state call (INT 10h, 1C01h)
       takes bit 0 of 3C7h for the mode, and with it set saves the index less one. */
    if (port == 0x3c7)
        return v->vga.svga.dac_status;
    if (port >= 0x3c6 && port <= 0x3c9)
        return bt48x_ramdac_in(port, 0, 0, v->ramdac, &v->vga.svga);
    /* Beige: the V2x00's extended VGA registers: the
       native memory base's bits 31:24 and I/O base's bits 15:8, how its BIOS
       finds the chip's own registers. */
    if ((v->chip != VERITE_V1000 || v->creative) && port == 0x3de)
        return v->bar_hi;
    if ((v->chip != VERITE_V1000 || v->creative) && port == 0x3df)
        return v->io_hi;
    return vga_in(port, &v->vga);
}

static void
verite_vga_out(uint16_t port, uint8_t value, void *priv)
{
    verite_t *v = priv;
    if (port >= 0x3c6 && port <= 0x3c9)
        bt48x_ramdac_out(port, 0, 0, value, v->ramdac, &v->vga.svga);
    else
        vga_out(port, value, &v->vga);
    if (port == 0x3cf && v->vga.svga.gdcaddr == 6)
        verite_update_bank(v);
}

static uint8_t
verite_vram_read(verite_t *v, uint32_t addr)
{
    return v->vga.svga.vram[(addr ^ v->endian) & (v->vram_size - 1)];
}

static void
verite_vram_write(verite_t *v, uint32_t addr, uint8_t value)
{
    addr                                = (addr ^ v->endian) & (v->vram_size - 1);
    v->vga.svga.vram[addr]              = value;
    v->vga.svga.changedvram[addr >> 12] = v->vga.svga.monitor->mon_changeframecount;
    if (v->on_core)
        vgacore_mark(&v->vga.svga, addr);
}

static uint8_t
linear_read(uint32_t addr, void *priv)
{
    return verite_vram_read(priv, addr & (BAR_SIZE - 1));
}
static void
linear_write(uint32_t addr, uint8_t val, void *priv)
{
    verite_vram_write(priv, addr & (BAR_SIZE - 1), val);
}

static uint8_t
banked_read(uint32_t addr, void *priv)
{
    verite_t *v = priv;
    return verite_vram_read(v, v->bank + (addr & 0xffff));
}

static void
banked_write(uint32_t addr, uint8_t val, void *priv)
{
    verite_t *v = priv;
    verite_vram_write(v, v->bank + (addr & 0xffff), val);
}

/* Beige: the V2x00's memory-mapped registers: the input and
   output FIFO through its four byte swaps, 32 KB each, then the I/O registers
   from 20000h. */
static uint8_t
mmio_reg(uint32_t addr)
{
    addr &= MMIO_SIZE - 1;
    if (addr < 0x20000)
        return ((addr >> 13) & 0x0c) | (addr & 3);
    return addr & 0xff;
}

static uint8_t
mmio_read(uint32_t addr, void *priv)
{
    return verite_port_read(mmio_reg(addr), 1, priv);
}
static uint16_t
mmio_readw(uint32_t addr, void *priv)
{
    return verite_port_read(mmio_reg(addr), 2, priv);
}
static uint32_t
mmio_readl(uint32_t addr, void *priv)
{
    return verite_port_read(mmio_reg(addr), 4, priv);
}
static void
mmio_write(uint32_t addr, uint8_t val, void *priv)
{
    verite_port_write(mmio_reg(addr), val, 1, priv);
}
static void
mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    verite_port_write(mmio_reg(addr), val, 2, priv);
}
static void
mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    verite_port_write(mmio_reg(addr), val, 4, priv);
}

static void
verite_decode(verite_t *v, int enable)
{
    if (v->io_installed) {
        io_removehandler((uint16_t) v->io_installed << 8, 0x100,
                         verite_in, verite_inw, verite_inl, verite_out, verite_outw, verite_outl, v);
        v->io_installed = 0;
    }
    io_removehandler(0x3a0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
    io_removehandler(0x3c0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
    if (!enable)
        return;
    v->vga.svga.vga_enabled = !!(v->command & 1);
    if (v->command & 1) {
        io_sethandler(0x3c0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
        /* The old svga remaps 3B0h-3BFh at every Misc Output write; the core decodes the
           range itself by Misc bit 0, so it stays installed there. */
        if (v->on_core || !(v->vga.svga.miscout & 1))
            io_sethandler(0x3a0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
        if (v->io_hi) {
            v->io_installed = v->io_hi;
            io_sethandler((uint16_t) v->io_hi << 8, 0x100,
                          verite_in, verite_inw, verite_inl, verite_out, verite_outw, verite_outl, v);
        }
    }
    if ((v->command & 2) && v->bar_hi)
        mem_mapping_set_addr(&v->linear, (uint32_t) v->bar_hi << 24, BAR_SIZE);
    else
        mem_mapping_disable(&v->linear);
    if (v->chip != VERITE_V1000 && (v->command & 2) && v->mmio_base)
        mem_mapping_set_addr(&v->mmio, v->mmio_base, MMIO_SIZE);
    else
        mem_mapping_disable(&v->mmio);
    verite_update_bank(v);

    if (v->rom_bar & 1) {
        /* Beige: a V2x00's ROM BAR is 128 KB, its x86 image the first 32 KB
           (all that is mapped at C0000h, where the card starts). */
        uint32_t base = v->rom_bar & ~(v->rom_size - 1) & ~1u;
        uint32_t size = (base == 0xc0000) ? ROM_SIZE : v->rom_size;
        mem_mapping_set_addr(&v->bios.mapping, base, size);
    } else
        mem_mapping_disable(&v->bios.mapping);
}

static uint8_t
verite_pci_read(int func, int addr, int len, void *priv)
{
    const verite_t *v = priv;
    (void) len;
    if (func)
        return 0xff;
    if (v->chip != VERITE_V1000) {
        /* Beige: the V2x00's header: device 2000h, the MMIO
           BAR at 18h, the sub-vendor ID at 2Ch, a 128 KB ROM. */
        switch (addr) {
            case 0x02:
                return 0x00;
            case 0x06:
                /* Status: 66 MHz capable once the RISC's reset code says so. */
                return v->pci_66mhz ? 0x20 : 0x00;
            case 0x03:
                return 0x20;
            case 0x08:
                return 0;
            case 0x18:
            case 0x19:
                return 0;
            case 0x1a:
            case 0x1b:
                return v->mmio_base >> ((addr - 0x18) * 8);
            case 0x2c:
            case 0x2d:
            case 0x2e:
            case 0x2f:
                return v->subsystem >> ((addr - 0x2c) * 8);
            default:
                break;
        }
    }
    switch (addr) {
        case 0x00:
            return 0x63;
        case 0x01:
            return 0x11;
        case 0x02:
            return 0x01;
        case 0x04:
            return v->command;
        case 0x07:
            return 2;
        case 0x08:
            /* Beige: the CT6240 is revision 3, for which Creative's BIOS
               1.10.03P3 is made (upstream PR 9693). */
            return v->creative ? 3 : 2;
        case 0x0b:
            return 3;
        case 0x13:
            return v->bar_hi;
        case 0x14:
            return 1;
        case 0x15:
            return v->io_hi;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            return v->rom_bar >> ((addr - 0x30) * 8);
        case 0x3c:
            return v->irq_line;
        case 0x3d:
            return PCI_INTA;
        case 0x50:
            return v->pci_control;
        default:
            return 0;
    }
}

static void
verite_pci_write(int func, int addr, int len, uint8_t value, void *priv)
{
    verite_t *v = priv;
    (void) len;
    if (func)
        return;
    switch (addr) {
        case 0x04:
            v->command = value & 7;
            break;
        case 0x13:
            v->bar_hi = value;
            break;
        case 0x15:
            v->io_hi = value;
            break;
        case 0x1a:
        case 0x1b:
            if (v->chip == VERITE_V1000)
                return;
            {
                unsigned shift = (addr - 0x18) * 8;
                v->mmio_base   = ((v->mmio_base & ~(0xffU << shift)) | ((uint32_t) value << shift)) & ~(MMIO_SIZE - 1);
                break;
            }
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            {
                unsigned shift = (addr - 0x30) * 8;
                uint32_t size  = (v->chip == VERITE_V1000) ? ROM_SIZE : 0x20000;
                v->rom_bar     = ((v->rom_bar & ~(0xffU << shift)) | ((uint32_t) value << shift)) & (~(size - 1) | 1);
                break;
            }
        case 0x3c:
            v->irq_line = value;
            return;
        case 0x50:
            v->pci_control = value;
            return;
        default:
            return;
    }
    verite_decode(v, 1);
}

static void
verite_speed_changed(void *priv)
{
    verite_t *v = priv;
    svga_recalctimings(&v->vga.svga);
}

static void
verite_reset(void *priv)
{
    verite_t *v = priv;
    verite_core_reset(v->core);
    memset(v->regs, 0, sizeof(v->regs));
    v->command = 3;
    v->bar_hi = v->io_hi = v->irq_line = v->pci_control = 0;
    v->rom_bar                                          = 0xc0001;
    v->frame_flags                                      = 0;
    v->mmio_base = v->subsystem = v->pci_66mhz = 0;
    v->v1k_shift = v->v1k_pll = 0;
    if (v->chip != VERITE_V1000) {
        /* Beige: what the V2x00's reset straps leave:
           SGRAM (the Fill Engine's per bit write mask), a 3-cycle latency at
           100 MHz, refresh held to blanking; the clocks for
           100/66.7 MHz, and the VGA's own pixel clock. */
        uint32_t memctl = 0x00002403, pclk = 0x00380000 | (1 << 13) | (2 << 9) | 7;
        for (int i = 0; i < 4; i++) {
            v->regs[MEM_CTL + i]  = memctl >> (8 * i);
            v->regs[PCLK_PLL + i] = pclk >> (8 * i);
        }
        verite_core_write(v->core, 0x68, 70 | (3 << 9) | (2 << 13) | (5 << 17), 4, v->vga.svga.vram, v->vram_size, &board, v);
    }
    v->mode                                             = verite_core_mode(v->core);
    verite_decode(v, 1);
    verite_settle(v);
    verite_speed_changed(v);
}

/* Beige: debug_cmd "dev trace N": the RISC's next N instructions into the
   log (fill and tri instructions with their registers); "dev io N": the
   host's next N register writes. */
static verite_t *verite_debug;

static void
verite_debug_hook(const char *args)
{
    unsigned long long count = 0;
    if (verite_debug && sscanf(args, "trace %llu", &count) == 1) {
        verite_core_trace(verite_debug->core, count);
        pclog("debug_cmd: Verite trace %llu\n", count);
    } else if (verite_debug && sscanf(args, "io %llu", &count) == 1) {
        verite_debug->io_log = count;
        pclog("debug_cmd: Verite io %llu\n", count);
    } else if (verite_debug && !strncmp(args, "state", 5))
        verite_core_dump(verite_debug->core);
    else
        pclog("debug_cmd: dev: Verite: trace N | io N | state\n");
}

/* Beige: the V2x00 BIOS's last 64 bytes, the RISC's reset code
   as Rendition's reference BIOS 1.44 has it (QDI Vision-1): it stores the
   sub-vendor ID 1163:2000 to FFE00700h and FFFF0000h to FFE00704h, then
   spins. An image from a flash file (.vbi) holds only the x86 BIOS and lacks
   it; the flash part keeps it, so such an image gets this one (inferred). */
static const uint32_t v2x00_reset_tail[16] = {
    0x00FEFE70, 0x45FEFE04, 0x76C81163, 0x77C92000, 0x15CAC9C8, 0x7A00CAFE, 0x00FEFE04, 0x77CCFFFF,
    0x7A00CCFE, 0x00000000, 0x00000000, 0x00000000, 0x76FF7FC0, 0x15FFFF08, 0x6FFF00FF, 0x77FEFFFE
};

/* Beige: the BIOS image's size in bytes, 0 if it is missing. */
static long
verite_rom_file_size(const char *fn)
{
    FILE *fp = rom_fopen(fn, "rb");
    long  n  = 0;
    if (fp) {
        if (fseek(fp, 0, SEEK_END) == 0)
            n = ftell(fp);
        fclose(fp);
    }
    return n;
}

/* Beige: the CT6240's flash image (upstream PR 9693's checks): 128 KB, an x86
   BIOS of 32 KB for Verite 1163:0001 whose checksum is 0, and a loader at
   10000h. NULL if it is missing or not that. */
static uint8_t *
ct6240_load_image(void)
{
    static const uint8_t pcir[] = { 'P', 'C', 'I', 'R', 0x63, 0x11, 0x01, 0x00 };
    FILE                *fp     = rom_fopen(CT6240_ROM, "rb");
    uint8_t             *image;
    unsigned             sum = 0, at;
    int                  ok;

    if (!fp)
        return NULL;
    image = malloc(CT6240_FLASH);
    ok    = image && (fread(image, 1, CT6240_FLASH, fp) == CT6240_FLASH) && (fgetc(fp) == EOF);
    fclose(fp);
    if (ok) {
        at = image[0x18] | ((unsigned) image[0x19] << 8);
        for (unsigned i = 0; i < ROM_SIZE; i++)
            sum += image[i];
        ok = (image[0] == 0x55) && (image[1] == 0xaa) && (image[2] == ROM_SIZE / 512) &&
             (at <= ROM_SIZE - sizeof(pcir)) && !memcmp(image + at, pcir, sizeof(pcir)) && !(sum & 0xff) &&
             ((image[CT6240_LOADER] & image[CT6240_LOADER + 1] & image[CT6240_LOADER + 2] & image[CT6240_LOADER + 3]) != 0xff);
    }
    if (!ok) {
        free(image);
        return NULL;
    }
    {
        static const uint8_t sig[8] = { 'h', 't', 'a', 'K', 'l', 'a', 'k', 'a' };
        int erased = 1;
        for (unsigned i = 0; i < sizeof(sig); i++)
            erased &= image[CT6240_SIGNATURE + i] == 0xff;
        if (erased)
            memcpy(image + CT6240_SIGNATURE, sig, sizeof(sig));
        if (erased && (image[CT6240_SIGNATURE + 0x0b] == 0xff))
            image[CT6240_SIGNATURE + 0x0b] = 'i';
    }
    return image;
}

static int
ct6240_available(void)
{
    uint8_t *image = ct6240_load_image();
    free(image);
    return image != NULL;
}

static void *
verite_init(const device_t *info)
{
    verite_t   *v = calloc(1, sizeof(*v));
    const char *fn;
    long        file_size;
    uint8_t    *flash = NULL;
    v->chip = (int) info->local;
    if (v->chip == VERITE_CT6240) {
        v->chip     = VERITE_V1000;
        v->creative = 1;
        flash       = ct6240_load_image();
        if (!flash) {
            free(v);
            return NULL;
        }
    }
    /* Beige: the BIOS is a choice on every board (device_config "bios") but the
       CT6240, whose BIOS is the first 32 KB of its flash image. */
    fn = v->creative ? CT6240_ROM : device_get_bios_file(info, device_get_config_bios("bios"), 0);
    if (!fn)
        fn = (v->chip == VERITE_V2100) ? V2100_ROM : ((v->chip == VERITE_V2200) ? V2200_ROM : VERITE_ROM);
    file_size   = verite_rom_file_size(fn);
    v->rom_size = ROM_SIZE;
    if (v->chip != VERITE_V1000) {
        /* The V2x00's BIOS is the RISC's ROM too: as large as the image, up
           to the 128 KB the ROM BAR decodes. */
        while ((v->rom_size < (uint32_t) file_size) && (v->rom_size < 0x20000))
            v->rom_size <<= 1;
    }
    v->vram_size = (v->chip == VERITE_V1000) ? 0x400000 : ((uint32_t) device_get_config_int("memory") << 20);
    if (rom_init(&v->bios, fn, 0xc0000, v->rom_size, v->rom_size - 1, 0, MEM_MAPPING_EXTERNAL)) {
        free(flash);
        free(v);
        return NULL;
    }

    v->core = verite_core_new();
    if (flash) {
        verite_core_set_flash(v->core, flash, CT6240_FLASH);
        free(flash);
    }
    if (v->chip != VERITE_V1000) {
        uint8_t *risc_rom = malloc(v->rom_size);
        int      blank    = 1;
        memcpy(risc_rom, v->bios.rom, v->rom_size);
        for (uint32_t i = v->rom_size - 64; i < v->rom_size; i++)
            blank &= (risc_rom[i] == 0xff);
        if (blank) {
            for (int i = 0; i < 16; i++) {
                uint32_t w                       = v2x00_reset_tail[i];
                risc_rom[v->rom_size - 64 + 4 * i]     = w;
                risc_rom[v->rom_size - 64 + 4 * i + 1] = w >> 8;
                risc_rom[v->rom_size - 64 + 4 * i + 2] = w >> 16;
                risc_rom[v->rom_size - 64 + 4 * i + 3] = w >> 24;
            }
        }
        verite_core_set_v2x00(v->core, risc_rom, v->rom_size);
        free(risc_rom);
    }
    v->ramdac = device_add(&bt485_ramdac_device);
    video_inform_card(&v->vga.svga.timing, &verite_timing, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    svga_init(info, &v->vga.svga, v, v->vram_size, verite_recalctimings,
              verite_vga_in, verite_vga_out, NULL, NULL);
    if (v->chip != VERITE_V1000) {
        v->vga.svga.dac_hwcursor.cur_xsize = v->vga.svga.dac_hwcursor.cur_ysize = 64;
        v->i2c                                                                  = i2c_gpio_init("ddc_verite");
        v->ddc                                                                  = ddc_init(i2c_gpio_get_bus(v->i2c));
        if ((v->chip == VERITE_V2200) && device_get_config_int("video_decoder")) {
            v->vin = vinput_init();
            v->vpx = vpx3225_init(i2c_gpio_get_bus(v->i2c), VPX3225_I2C_ADDR, v->vin);
        }
    }
    v->vga.svga.ramdac            = v->ramdac;
    v->vga.svga.vsync_callback    = verite_vsync;
    v->on_core                    = !vgacore_legacy_forced();
    if (v->on_core)
        verite_core_init(v);
    else
        v->vga.svga.dac_hwcursor_draw = verite_hwcursor_draw;
    mem_mapping_add(&v->linear, 0, 0, linear_read, NULL, NULL, linear_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, v);
    mem_mapping_add(&v->banked, 0xa0000, 0x10000, banked_read, NULL, NULL, banked_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, v);
    mem_mapping_add(&v->mmio, 0, 0, mmio_read, mmio_readw, mmio_readl, mmio_write, mmio_writew, mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, v);
    mem_mapping_disable(&v->mmio);
    /* Beige: the QDI Vision-1 AGP's V2200 is a 66 MHz PCI device (no AGP
       capability) on the AGP bus. */
    pci_add_card((info->flags & DEVICE_AGP) ? PCI_ADD_AGP : PCI_ADD_NORMAL, verite_pci_read, verite_pci_write, v,
                 &v->pci_slot);
    verite_reset(v);
    verite_debug = v;
    debug_cmd_set_device_hook(verite_debug_hook);
    timer_add(&v->timer, verite_timer, v, 0);
    timer_set_delay_u64(&v->timer, TICK_US * TIMER_USEC);
    if (v->vpx) {
        timer_add(&v->vin_timer, verite_vin_field, v, 0);
        timer_set_delay_u64(&v->vin_timer, (uint64_t) ((v->vin ? vinput_field_period(v->vin) : 16683.0) * TIMER_USEC));
    }
    return v;
}

static void
verite_close(void *priv)
{
    verite_t *v = priv;
    if (verite_debug == v) {
        debug_cmd_set_device_hook(NULL);
        verite_debug = NULL;
    }
    timer_disable(&v->timer);
    if (v->vpx) {
        timer_disable(&v->vin_timer);
        vpx3225_close(v->vpx);
        vinput_close(v->vin);
    }
    timer_disable(&v->vga.svga.timer);
    mem_mapping_disable(&v->vga.svga.mapping);
    verite_decode(v, 0);
    mem_mapping_disable(&v->linear);
    mem_mapping_disable(&v->banked);
    mem_mapping_disable(&v->mmio);
    mem_mapping_disable(&v->bios.mapping);
    if (v->on_core)
        vgacore_close(&v->vga.svga);
    svga_close(&v->vga.svga);
    if (v->ddc)
        ddc_close(v->ddc);
    if (v->i2c)
        i2c_gpio_close(v->i2c);
    verite_core_free(v->core);
    rom_free(&v->bios);
    free(v);
}

static const device_config_t verite_v1000_config[] = {
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "phx49",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Rendition reference (09/11/96)",
                .internal_name = "phx49",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { VERITE_ROM, "" }
            },
            {
                .name          = "Rendition 2.105 (11/11/97)",
                .internal_name = "phx2105",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { V1000_2105_ROM, "" }
            },
            {
                .name          = "Canopus Total3D (12/05/96)",
                .internal_name = "canopus",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { V1000_CANOPUS_ROM, "" }
            },
            {
                .name          = "Intergraph Intense 3D 100 (11/15/96)",
                .internal_name = "i3d100_74",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { V1000_I3D_74_ROM, "" }
            },
            {
                .name          = "Intergraph Intense 3D 100 1.03a (07/30/97)",
                .internal_name = "i3d100_103a",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { V1000_I3D_103A_ROM, "" }
            },
            {
                .name          = "miroCRYSTAL VRX 1.00 (12/18/96)",
                .internal_name = "miro_vrx",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { V1000_MIRO_ROM, "" }
            },
            { .files_no = 0 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t verite_v2100_config[] = {
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "s220_136",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Diamond Stealth II S220 1.36 (02/13/98)",
                .internal_name = "s220_136",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { V2100_ROM, "" }
            },
            {
                .name          = "Diamond Stealth II S220 1.35 (12/12/97)",
                .internal_name = "s220_135",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { V2100_135_ROM, "" }
            },
            {
                .name          = "Diamond Stealth II S220 1.31 (10/06/97)",
                .internal_name = "s220_131",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { V2100_131_ROM, "" }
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
            { .description = "4 MB",  .value = 4 },
            { .description = "8 MB",  .value = 8 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t verite_v2x00_config[] = {
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "qdi_144",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "QDI Vision-1 1.44 (04/08/98)",
                .internal_name = "qdi_144",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 65536,
                .files         = { V2200_ROM, "" }
            },
            {
                .name          = "Rendition 1.61 (01/07/99)",
                .internal_name = "rendition_161",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32256,
                .files         = { V2200_161_ROM, "" }
            },
            {
                .name          = "Hercules Thriller 3D 1.41, 8 MB (03/06/98)",
                .internal_name = "herc_141_8n",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { V2200_HERC_8N_ROM, "" }
            },
            {
                .name          = "Hercules Thriller 3D 1.41, 8 MB, ID 0004 (03/06/98)",
                .internal_name = "herc_141_8p",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { V2200_HERC_8P_ROM, "" }
            },
            {
                .name          = "Hercules Thriller 3D 1.41, 4 MB (03/06/98)",
                .internal_name = "herc_141_4",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { V2200_HERC_4_ROM, "" }
            },
            { .files_no = 0 }
        }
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
            { .description = "4 MB",  .value = 4 },
            { .description = "8 MB",  .value = 8 },
            { .description = "16 MB", .value = 16 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "video_decoder",
        .description    = "Video capture decoder",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",                                         .value = 0 },
            { .description = "ITT VPX 3225D (Hercules Thriller 3D capture)", .value = 1 },
            { .description = ""                                                         }
        },
        .bios           = { { 0 } }
    },
    VINPUT_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t verite_v1000_device = {
    .name          = "Rendition Vérité V1000",
    .internal_name = "verite_v1000",
    .flags         = DEVICE_PCI,
    .local         = VERITE_V1000,
    .init          = verite_init,
    .close         = verite_close,
    .reset         = verite_reset,
    .available     = NULL,
    .speed_changed = verite_speed_changed,
    .force_redraw  = verite_redraw,
    .config        = verite_v1000_config
};

const device_t verite_v2100_device = {
    .name          = "Rendition Vérité V2100 (Diamond Stealth II S220)",
    .internal_name = "verite_v2100",
    .flags         = DEVICE_PCI,
    .local         = VERITE_V2100,
    .init          = verite_init,
    .close         = verite_close,
    .reset         = verite_reset,
    .available     = NULL,
    .speed_changed = verite_speed_changed,
    .force_redraw  = verite_redraw,
    .config        = verite_v2100_config
};

const device_t verite_v2200_device = {
    .name          = "Rendition Vérité V2200 (QDI Vision-1)",
    .internal_name = "verite_v2200",
    .flags         = DEVICE_PCI,
    .local         = VERITE_V2200,
    .init          = verite_init,
    .close         = verite_close,
    .reset         = verite_reset,
    .available     = NULL,
    .speed_changed = verite_speed_changed,
    .force_redraw  = verite_redraw,
    .config        = verite_v2x00_config
};

const device_t verite_v2200_agp_device = {
    .name          = "Rendition Vérité V2200 (QDI Vision-1 AGP)",
    .internal_name = "verite_v2200_agp",
    .flags         = DEVICE_AGP,
    .local         = VERITE_V2200,
    .init          = verite_init,
    .close         = verite_close,
    .reset         = verite_reset,
    .available     = NULL,
    .speed_changed = verite_speed_changed,
    .force_redraw  = verite_redraw,
    .config        = verite_v2x00_config
};

/* Beige: Creative's 3D Blaster PCI (CT6240), a 4 MB V1000 board (upstream PR 9693). */
const device_t creative_ct6240_device = {
    .name          = "Creative 3D Blaster PCI (CT6240)",
    .internal_name = "creative_ct6240",
    .flags         = DEVICE_PCI,
    .local         = VERITE_CT6240,
    .init          = verite_init,
    .close         = verite_close,
    .reset         = verite_reset,
    .available     = ct6240_available,
    .speed_changed = verite_speed_changed,
    .force_redraw  = verite_redraw,
    .config        = NULL
};
