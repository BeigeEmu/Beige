/*
 * Beige: NVIDIA NV1 / SGS-Thomson STG2000 (Diamond Edge 3D).
 *
 * Stage 1: the PCI functions, the VGA core, the native register map in BAR0,
 * the real-mode register window the VGA BIOS uses, and native scan-out.
 * No PFIFO/PGRAPH engine yet: their registers are a store.
 *
 * Sources (Info\Specs\Video\NVIDIA\NV1 (STG2000)):
 *  - SGS-Thomson STG2000 datasheets (PCI configuration, appendix A; VGA, D/E).
 *  - XFree86 3.3.6's NV1 driver (nv1ref.h, nv1driver.c, nv1setup.c; MIT).
 *  - envytools (rnndb and hwdocs, MIT): the MMIO map, PFB, PDAC, PRM, RAMIN.
 *  - The Edge 3D BIOS 1.00 itself (its real-mode window, below).
 *
 * The chip is two PCI functions (datasheet A): function 0 the VGA emulation
 * (device chip << 3 | 0 = 0008h, class 030000h, no BARs) and function 1 the NV
 * engine (0009h, class 048000h, BAR0 a 32 MB prefetchable block). The vendor
 * is 10DEh on NVIDIA's NV1 (VRAM boards: Edge 3D 3xxx) and 104Ah on
 * SGS-Thomson's STG2000 (DRAM: Edge 3D 2xxx). The ROM BAR (4 MB aligned) is
 * shared by both functions.
 *
 * On real hardware the VGA is emulated: PRM logs the VGA register accesses
 * and the BIOS's timer tick (INT 1Ch) replays them into the native display
 * (PFB/PDAC), the text being drawn by PRM's renderer into a shadow
 * framebuffer at VRAM 40000h (envytools nv1-vram). Here the VGA is Beige's
 * VGA core, shown while the native display is not in use (nv1_native()).
 *
 * The BIOS reaches the native registers in real mode through B0000h-B3FFFh
 * (its code at C000:1448 and on): B0000h-B1FFFh is PRM's first 8 KB
 * (6C0000h-6C1FFFh), the dword at B1E40h (PRM 6C1E40h) selects an 8 KB page
 * of NV space, and B2000h-B3FFFh is that page. B1E04h gets "GoNV"/"NoNV"
 * around its use (stored only). Decoded while the VGA memory map does not
 * cover B0000h (GR06 map 1 or 3).
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/debug_cmd.h>
#include <beige/device.h>
#include <beige/gameport.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>

#include "cpu.h"

#include "nv1.h"

static nv1_t *nv1_debug;

static const video_timings_t nv1_timing = { VIDEO_PCI, 2, 2, 1, 20, 20, 21 };

#ifdef ENABLE_NV1_LOG
int nv1_do_log = ENABLE_NV1_LOG;
static void
nv1_log(const char *fmt, ...)
{
    va_list ap;
    if (nv1_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define nv1_log(fmt, ...)
#endif

static void    nv1_vga_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t nv1_vga_in(uint16_t addr, void *priv);
static void    nv1_decode(nv1_t *nv1);

/* ------------------------------------------------------------------------ */
/* Display                                                                  */
/* ------------------------------------------------------------------------ */

static uint32_t
nv1_pfb(const nv1_t *nv1, uint32_t reg)
{
    return nv1->r_pfb[reg >> 2];
}

/* VESA 100h, 101h and 103h (the BIOS's only modes past 64 KB): PFB shows the
   VGA function's memory itself, a byte a pixel, from START on, although the
   access log is on. The BIOS sets PFB up so for every chain-4 256-colour mode
   (C000:08B0: START is four times the CRTC's start); 13h has CONFIG_0 bit 20
   set (320 pixels doubled) and stays with the VGA core, which draws it the
   same. */
static int
nv1_vbe256(const nv1_t *nv1)
{
    const svga_t  *svga = &nv1->svga;
    const uint32_t cfg  = nv1_pfb(nv1, PFB_CONFIG_0);

    return (svga->gdcreg[6] & 1) && (svga->gdcreg[5] & 0x40) && (svga->seqregs[4] & 0x08) && !(cfg & 0x00100000)
        && (((cfg >> 8) & 3) == 1);
}

/* Which picture is shown: the native one unless the VGA is being emulated --
   PRM's text renderer on (CONFIG_0 bit 0) or its access log on (TRACE, ALOG
   bit 0: the BIOS's timer tick then replays VGA accesses and points PFB at a
   picture of its own, here the VGA core's) -- or PFB has no display yet.
   XFree86's native mode writes TRACE 0 and CONFIG_0 without TEXT. Inferred;
   see the header. */
static int
nv1_native(const nv1_t *nv1)
{
    if (nv1->view)
        return nv1->view == 2;
    if (nv1->r_prm[PRM_CONFIG_0 >> 2] & 1)
        return 0;
    if ((nv1->r_prm[PRM_TRACE >> 2] & 1) && !nv1_vbe256(nv1))
        return 0;
    if (nv1_pfb(nv1, PFB_HOR_DISP_WIDTH) < 320 || nv1_pfb(nv1, PFB_VER_DISP_WIDTH) < 200)
        return 0;
    return 1;
}

/* The DAC's 32x32 hardware cursor (nv1ref.h, XFree86 nv1cursor.c): CTRL_A
   (20h) bits 1:0 pick the type, X/Y at 22h-25h are the top-left corner as
   signed 16-bit, colours 1-3 at 50h/54h/58h. Plane 0 at 100h, plane 1 at
   180h, 4 bytes a row; the pixel value is plane1 << 1 | plane0. XFree86
   loads plane 1 with the AND/mask and plane 0 with the source. Bit 0 is
   the leftmost pixel (bit 7 first mirrored the Windows arrow). */
static void
nv1_cursor_draw(const nv1_t *nv1, uint32_t *pixel, int line, int width)
{
    const uint8_t *d    = nv1->dac_ext;
    int            type = d[DAC_CURSOR_CTRL_A] & 3;
    if (!type)
        return;
    int cx = (int16_t) (d[DAC_CURSOR_X_LO] | (d[DAC_CURSOR_X_HI] << 8));
    int cy = (int16_t) (d[DAC_CURSOR_Y_LO] | (d[DAC_CURSOR_Y_HI] << 8));
    int row = line - cy;
    if (row < 0 || row >= 32)
        return;

    uint32_t clr[4];
    for (int i = 1; i < 4; i++) {
        const uint8_t *c = &d[DAC_CURSOR_COLOUR + (i - 1) * 4];
        clr[i]           = (c[0] << 16) | (c[1] << 8) | c[2];
    }

    for (int x = 0; x < 32; x++) {
        int px = cx + x;
        if (px < 0 || px >= width)
            continue;
        int     byte = row * 4 + (x >> 3);
        int     bit  = x & 7;
        uint8_t v    = ((d[DAC_CURSOR_PLANE_0 + byte] >> bit) & 1) | (((d[DAC_CURSOR_PLANE_1 + byte] >> bit) & 1) << 1);
        switch (type) {
            case 1: /* three colour */
                if (v)
                    pixel[px] = clr[v];
                break;
            case 2: /* Windows: 0, 1 colours, 2 transparent, 3 inverted */
                if (v == 3)
                    pixel[px] ^= 0xffffff;
                else if (v != 2)
                    pixel[px] = clr[v + 1];
                break;
            default: /* X Windows: 2, 3 colours */
                if (v & 2)
                    pixel[px] = clr[v];
                break;
        }
    }
}

static void
nv1_render(svga_t *svga)
{
    const nv1_t *nv1 = svga->priv;
    int          y   = svga->displine + svga->y_add;
    if (y < 0 || y >= 2048 || !svga->monitor->target_buffer)
        return;

    uint32_t      *pixel = &svga->monitor->target_buffer->line[y][svga->x_add];
    uint32_t       addr  = nv1->frame + nv1->pitch * svga->displine;
    const uint8_t *ram   = svga->vram;
    uint32_t       vmask = nv1->vram_size - 1;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    for (int x = 0; x < svga->hdisp; x++) {
        uint32_t a = addr & vmask;
        switch (svga->bpp) {
            case 8:
                pixel[x] = svga->map8[ram[a] & svga->dac_mask];
                addr++;
                break;
            case 15:
            case 16:
                {
                    uint16_t c = ram[a] | ((uint16_t) ram[(a + 1) & vmask] << 8);
                    pixel[x]   = (svga->bpp == 15 ? video_15to32 : video_16to32)[c];
                    addr += 2;
                    break;
                }
            default:
                {
                    /* D1X1R10G10B10 (envytools nv1/pgraph.rst); bit 31 is the
                       DAC LUT bypass, taken as a linear ramp here. */
                    uint32_t c = ram[a] | ((uint32_t) ram[(a + 1) & vmask] << 8) | ((uint32_t) ram[(a + 2) & vmask] << 16) | ((uint32_t) ram[(a + 3) & vmask] << 24);
                    pixel[x]   = (((c >> 22) & 0xff) << 16) | (((c >> 12) & 0xff) << 8) | ((c >> 2) & 0xff);
                    addr += 4;
                    break;
                }
        }
    }

    nv1_cursor_draw(nv1, pixel, svga->displine, svga->hdisp);
}

/* PRM 1E10h, not in any document found; read out of the Edge 3D 3000 and
   2000 BIOSes. VBE 4F05h (C000:5959, 0751h) writes the bank there as a whole
   dword, "and dx,7", and reads it back (077Eh): bits 2:0 move the A0000h
   window by 64 KB each. A mode set writes 1000h (06E4h): bit 12 is the BIOS's
   own flag, for its timer tick (C000:1509) to point PFB START at four times
   the CRTC's start address; a bank write clears it, and START then stays as
   VBE 4F07h (081Ah) wrote it. */
static void
nv1_update_bank(nv1_t *nv1)
{
    uint32_t bank = (nv1->r_prm[PRM_BANK >> 2] & 7) << 16;

    if (nv1->core && (nv1->svga.write_bank != bank))
        vgacore_catch_up(&nv1->svga);
    nv1->svga.read_bank = nv1->svga.write_bank = bank;
}

static void
nv1_recalctimings(svga_t *svga)
{
    nv1_t *nv1 = svga->priv;

    if (nv1->batch) /* a new mode: what the engine batched goes now */
        nv1_batch_flush(nv1);
    nv1->native = nv1_native(nv1);
    if (!nv1->native)
        return;

    int bpp;
    switch ((nv1_pfb(nv1, PFB_CONFIG_0) >> 8) & 3) {
        case 2:
            bpp = 15;
            break;
        case 3:
            bpp = 32;
            break;
        default:
            bpp = 8;
            break;
    }

    /* the drivers write the back porches 3 too long; the BIOS's widths add up
       to the VGA's own totals (101h: 800 by 525) */
    int over   = (nv1->r_prm[PRM_TRACE >> 2] & 1) ? 0 : 3;
    int hdisp  = nv1_pfb(nv1, PFB_HOR_DISP_WIDTH) & 0xfff;
    int vdisp  = nv1_pfb(nv1, PFB_VER_DISP_WIDTH) & 0xfff;
    /* XFree86's nv1driver.c: front = sync start - display + 1, sync = end -
       start + 1, back = total - sync end + 1. */
    int htotal = hdisp + (nv1_pfb(nv1, PFB_HOR_FRONT_PORCH) & 0xfff) + (nv1_pfb(nv1, PFB_HOR_SYNC_WIDTH) & 0xfff) + (nv1_pfb(nv1, PFB_HOR_BACK_PORCH) & 0xfff) - over;
    int vfront = nv1_pfb(nv1, PFB_VER_FRONT_PORCH) & 0xfff;
    int vtotal = vdisp + vfront + (nv1_pfb(nv1, PFB_VER_SYNC_WIDTH) & 0xfff) + (nv1_pfb(nv1, PFB_VER_BACK_PORCH) & 0xfff) - over;
    if (htotal <= hdisp)
        htotal = hdisp + 160;
    if (vtotal <= vdisp)
        vtotal = vdisp + 45;

    nv1->frame = nv1_pfb(nv1, PFB_START) & (nv1->vram_size - 1);
    nv1->pitch = hdisp * ((bpp + 7) / 8);

    svga->render = nv1_render;
    svga->bpp    = bpp;
    svga->hdisp = svga->hdisp_time = hdisp;
    svga->htotal                   = htotal;
    svga->hblankstart              = hdisp - 1;
    svga->hblank_end_val           = htotal - 1;
    svga->hblank_end_mask          = 0xfff;
    svga->dots_per_clock           = 1;
    svga->dispend = svga->vblankstart = vdisp;
    svga->vsyncstart                  = vdisp + (vfront ? vfront - 1 : 0);
    svga->vtotal                      = vtotal;

    /* VPLL: fout = N / (M * P) * 12.096 MHz (nv1driver.c). */
    double hz = 0.0;
    uint8_t m = nv1->dac_ext[DAC_VPLL_M], n = nv1->dac_ext[DAC_VPLL_N], p = nv1->dac_ext[DAC_VPLL_P];
    if (m && n && p)
        hz = 12096000.0 * n / ((double) m * p);
    double refresh = hz / ((double) htotal * vtotal);
    if (refresh < 40.0 || refresh > 200.0)
        hz = 60.0 * htotal * vtotal;
    svga->clock = (cpuclock * (double) (1ULL << 32)) / hz;

    svga->char_width = 1;
    svga->interlace = svga->linedbl = svga->rowcount = 0;
    svga->split                                      = 0x1000;
    svga->monitor->mon_overscan_x = svga->monitor->mon_overscan_y = 0;
}

/* ------------------------------------------------------------------------ */
/* The data-book VGA core (Beige, vid_vga_core.c): nv1->core                 */
/* ------------------------------------------------------------------------ */

/* The VGA memory and DAC ports, on whichever core runs. */
static uint8_t
nv1_vmem_read(nv1_t *nv1, uint32_t addr)
{
    return nv1->core ? vgacore_read(addr, &nv1->svga) : svga_read(addr, &nv1->svga);
}

static void
nv1_vmem_write(nv1_t *nv1, uint32_t addr, uint8_t val)
{
    if (nv1->core)
        vgacore_write(addr, val, &nv1->svga);
    else
        svga_write(addr, val, &nv1->svga);
}

static uint8_t
nv1_vport_in(nv1_t *nv1, uint16_t addr)
{
    return nv1->core ? vgacore_in(addr, &nv1->svga) : svga_in(addr, &nv1->svga);
}

static void
nv1_vport_out(nv1_t *nv1, uint16_t addr, uint8_t val)
{
    if (nv1->core)
        vgacore_out(addr, val, &nv1->svga);
    else
        svga_out(addr, val, &nv1->svga);
}

/* PFB CONFIG_0 bit 0: in vertical blank (the old core's 3DAh bit 3). */
static int
nv1_in_vblank(nv1_t *nv1)
{
    return nv1->core ? vgacore_vretrace(&nv1->svga) : !!(nv1->svga.cgastat & 8);
}

/* The core's timing hook. The VGA's own timing is the IBM VGA's (the chip
   emulates it: datasheet D); the native display (nv1_native()) is a frame
   buffer from PFB_START at the width's pitch, timed by PFB's display widths
   and porches (in pixels) and the VPLL, with no border, as nv1_recalctimings()
   lays it out for the old core. */
static void
nv1_core_timing(svga_t *svga)
{
    nv1_t     *nv1 = (nv1_t *) svga->priv;
    vgacore_t *c   = (vgacore_t *) svga->vgacore;

    if (nv1->batch) /* a new mode: what the engine batched goes now */
        nv1_batch_flush(nv1);
    nv1->native = nv1_native(nv1);
    svga->disable_blink = nv1->native;
    if (!nv1->native)
        return;

    int bpp;
    switch ((nv1_pfb(nv1, PFB_CONFIG_0) >> 8) & 3) {
        case 2:
            bpp = 15;
            break;
        case 3:
            bpp = 32;
            break;
        default:
            bpp = 8;
            break;
    }

    /* the drivers write the back porches 3 too long; the BIOS's widths add up
       to the VGA's own totals (101h: 800 by 525) */
    int over   = (nv1->r_prm[PRM_TRACE >> 2] & 1) ? 0 : 3;
    int hdisp  = nv1_pfb(nv1, PFB_HOR_DISP_WIDTH) & 0xfff;
    int vdisp  = nv1_pfb(nv1, PFB_VER_DISP_WIDTH) & 0xfff;
    int hfront = nv1_pfb(nv1, PFB_HOR_FRONT_PORCH) & 0xfff;
    int hsync  = nv1_pfb(nv1, PFB_HOR_SYNC_WIDTH) & 0xfff;
    int htotal = hdisp + hfront + hsync + (nv1_pfb(nv1, PFB_HOR_BACK_PORCH) & 0xfff) - over;
    int vfront = nv1_pfb(nv1, PFB_VER_FRONT_PORCH) & 0xfff;
    int vsyncw = nv1_pfb(nv1, PFB_VER_SYNC_WIDTH) & 0xfff;
    int vtotal = vdisp + vfront + vsyncw + (nv1_pfb(nv1, PFB_VER_BACK_PORCH) & 0xfff) - over;
    if (htotal <= hdisp)
        htotal = hdisp + 160;
    if (vtotal <= vdisp)
        vtotal = vdisp + 45;

    nv1->frame = nv1_pfb(nv1, PFB_START) & (nv1->vram_size - 1);
    nv1->pitch = hdisp * ((bpp + 7) / 8);
    svga->bpp  = bpp;

    /* VPLL: fout = N / (M * P) * 12.096 MHz (nv1driver.c). */
    double  hz = 0.0;
    uint8_t m = nv1->dac_ext[DAC_VPLL_M], n = nv1->dac_ext[DAC_VPLL_N], p = nv1->dac_ext[DAC_VPLL_P];
    if (m && n && p)
        hz = 12096000.0 * n / ((double) m * p);
    double refresh = hz / ((double) htotal * vtotal);
    if (refresh < 40.0 || refresh > 200.0)
        hz = 60.0 * htotal * vtotal;

    int hd = hdisp >> 3;
    int ht = htotal >> 3;
    if (hd < 1)
        hd = 1;
    if (ht <= hd)
        ht = hd + 1;
    int hss = (hdisp + (hfront ? hfront - 1 : 0)) >> 3;
    int hse = hss + ((hsync + 7) >> 3);
    if (hss >= ht)
        hss = ht - 1;
    if (hse <= hss)
        hse = hss + 1;

    c->dot_clock       = hz;
    c->dots            = 8;
    c->dot_div         = 1;
    c->skew            = 0;
    svga->clock        = (cpuclock * (double) (1ULL << 32)) / hz;
    c->htotal          = ht;
    c->hdispend        = hd;
    c->hblank_start    = hd;
    c->hblank_end      = 0;
    c->hblank_end_mask = 0xffff;
    c->hsync_start     = hss;
    c->hsync_end       = hse & 0x1f;

    int vss = vdisp + (vfront ? vfront - 1 : 0);
    int vse = vss + (vsyncw ? vsyncw : 1);
    if (vss >= vtotal)
        vss = vtotal - 1;
    c->vtotal          = vtotal;
    c->vdispend        = vdisp;
    /* the core counts its blanking "minus 1": it starts and ends a line after */
    c->vblank_start    = vdisp - 1;
    c->vblank_end      = vtotal - 1;
    c->vblank_end_mask = 0xffff;
    c->vsync_start     = vss;
    c->vsync_end       = vse & 0x0f;
    c->line_compare    = 0xffff;
    c->dscan           = 0;

    c->ext.fb          = 1;
    c->ext.spare_disp  = 1;
    c->ext.fb_start    = nv1->frame;
    c->ext.fb_step     = nv1->pitch;
    c->ext.pix8        = 3;
    c->ext.no_pas      = 1; /* PFB scans out by itself: the emulated VGA's
                                attribute controller has no say */
    /* 15: X1R5G5B5 straight to the screen; 32 is D1X1R10G10B10, which the
       pointer hook draws (the core's 32 is 8-8-8-x) */
    c->ext.hicolor     = (bpp > 8) ? bpp : 0;
    c->ext.hicolor_lut = 0;
    c->ext.ilace       = 0;
}

/* Dot d of the display line, or NULL. */
static uint32_t *
nv1_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* The bytes of the native line the core is on: its address counter holds
   where it starts. */
static uint32_t
nv1_core_line_addr(svga_t *svga)
{
    const vgacore_t *c = (const vgacore_t *) svga->vgacore;

    return ((uint32_t) c->ma_row << 2) | (uint32_t) c->line_pan;
}

/* Did the engine or the frame buffer window (which mark changedvram, as
   for the old core) write the bytes of this native line? */
static int
nv1_core_changed(nv1_t *nv1)
{
    svga_t  *svga = &nv1->svga;
    uint32_t lo;
    uint32_t hi;

    if (svga->fullchange)
        return 1;
    if (!nv1->native)
        return 0;
    lo = nv1_core_line_addr(svga);
    hi = lo + nv1->pitch;
    for (uint32_t pg = lo >> 12; pg <= (hi >> 12); pg++) {
        if (svga->changedvram[pg & ((nv1->vram_size - 1) >> 12)])
            return 1;
    }
    return 0;
}

static int
nv1_cursor_on_line(const nv1_t *nv1, int line)
{
    const uint8_t *d = nv1->dac_ext;
    int            cy;

    if (!(d[DAC_CURSOR_CTRL_A] & 3))
        return 0;
    cy = (int16_t) (d[DAC_CURSOR_Y_LO] | (d[DAC_CURSOR_Y_HI] << 8));
    return (line >= cy) && (line < cy + 32);
}

/* The core's pointer hook: on the native display, the 32 bpp pixels and
   then the DAC's cursor over the finished line, as nv1_render() draws them
   for the old core. */
static int
nv1_core_pointer(svga_t *svga, int line, int draw)
{
    static uint32_t  buf[VGACORE_LINE_MAX];
    nv1_t           *nv1 = (nv1_t *) svga->priv;
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    int              d32;
    int              cursor;

    if (!nv1->native || !c->ext.fb)
        return 0;
    d32    = (svga->bpp == 32);
    cursor = nv1_cursor_on_line(nv1, line);
    if (draw && (d32 || cursor)) {
        int w = c->hdispend * c->dots * c->dot_div;

        if (w > VGACORE_LINE_MAX)
            w = VGACORE_LINE_MAX;
        if (d32) {
            /* D1X1R10G10B10 (envytools nv1/pgraph.rst); bit 31 is the DAC
               LUT bypass, taken as a linear ramp here */
            const uint8_t *ram   = svga->vram;
            uint32_t       vmask = nv1->vram_size - 1;
            uint32_t       a     = nv1_core_line_addr(svga);

            for (int x = 0; x < w; x++, a += 4) {
                uint32_t v = ram[a & vmask] | ((uint32_t) ram[(a + 1) & vmask] << 8) | ((uint32_t) ram[(a + 2) & vmask] << 16)
                           | ((uint32_t) ram[(a + 3) & vmask] << 24);

                buf[x] = (((v >> 22) & 0xff) << 16) | (((v >> 12) & 0xff) << 8) | ((v >> 2) & 0xff);
            }
        } else {
            for (int x = 0; x < w; x++) {
                const uint32_t *o = nv1_core_dot(svga, x);

                buf[x] = o ? *o : 0;
            }
        }
        if (cursor)
            nv1_cursor_draw(nv1, buf, line, w);
        for (int x = 0; x < w; x++) {
            uint32_t *o = nv1_core_dot(svga, x);

            if (o)
                *o = buf[x] & 0xffffff;
        }
    }
    /* At 32 bpp the core cannot draw a line itself (its 32 is 8-8-8-x): every
       line is ours. (A line the cursor leaves the core draws again itself.) */
    return d32 || cursor || nv1_core_changed(nv1);
}

/* Vertical sync: the marks of memory the core did not write itself age by
   a frame, as the old core's do. */
static void
nv1_core_vsync(svga_t *svga)
{
    nv1_t *nv1 = (nv1_t *) svga->priv;

    for (uint32_t pg = 0; pg <= ((nv1->vram_size - 1) >> 12); pg++) {
        if (svga->changedvram[pg])
            svga->changedvram[pg]--;
    }
    if (svga->fullchange)
        svga->fullchange--;
}

static void
nv1_redraw(void *priv)
{
    nv1_t *nv1           = priv;
    nv1->svga.fullchange = nv1->svga.monitor->mon_changeframecount;
    if (nv1->core)
        vgacore_invalidate(&nv1->svga);
}

/* The DAC's palette width (RGB_PAL_CTRL bit 7: 1 = 6 bits) and the VGA
   ports' conversion (PRM CONFIG_0 bit 4: 0 = 6-bit data, shifted). */
static void
nv1_update_palette_mode(nv1_t *nv1)
{
    svga_t *svga = &nv1->svga;
    int     type = (nv1->dac_ext[DAC_RGB_PAL_CTRL] & 0x80) ? RAMDAC_6BIT : RAMDAC_8BIT;
    if (nv1->core) {
        vgacore_set_ramdac_type(svga, type);
        return;
    }
    if (svga->ramdac_type != type) {
        svga->ramdac_type = type;
        for (int i = 0; i < 256; i++) {
            if (type == RAMDAC_8BIT)
                svga->pallook[i] = makecol32(svga->vgapal[i].r, svga->vgapal[i].g, svga->vgapal[i].b);
            else
                svga->pallook[i] = makecol32(video_6to8[svga->vgapal[i].r & 0x3f], video_6to8[svga->vgapal[i].g & 0x3f], video_6to8[svga->vgapal[i].b & 0x3f]);
        }
        svga->fullchange = svga->monitor->mon_changeframecount;
    }
}

static void
nv1_set_vga_shift(nv1_t *nv1, int shift)
{
    if (shift)
        nv1->svga.adv_flags |= FLAG_RAMDAC_SHIFT;
    else
        nv1->svga.adv_flags &= ~FLAG_RAMDAC_SHIFT;
}

static int
nv1_vga_port_shift(const nv1_t *nv1)
{
    /* VGA data is 6-bit unless PRM says full width; shifted only into an
       8-bit palette. */
    return !(nv1->r_prm[PRM_CONFIG_0 >> 2] & 0x10) && (nv1->svga.ramdac_type == RAMDAC_8BIT);
}

/* ------------------------------------------------------------------------ */
/* PDAC                                                                     */
/* ------------------------------------------------------------------------ */

/* The digital game port's eight channels, read through the DAC's indexed
   registers as NVRM.VXD 4.02.101 does (C00594F3h, used by NVJOY.VXD): channels
   0-3 the analog axes, 4-7 the buttons; a bit per channel in 3Eh and 3Fh and a
   16-bit count in 40h-4Fh. The driver takes the count while the channel's 3Eh
   bit is clear. With it set, a set 3Fh bit gives 0 (a button pressed), a clear
   one FFFFh (nothing connected); 3Eh 3:0 all set with 3Fh 0 is "no joystick".
   Writes from 30Bh re-arm it (ignored: the counts are always
   current). The count unit is not documented: microseconds of the 555
   one-shot, as the 201h port times them, which NVJOY calibrates against. */
static uint8_t
nv1_dgp_read(uint16_t idx)
{
    int     us[4];
    uint8_t st = gameport_snapshot(us);
    if (idx == 0x3e)
        return st ^ 0xf0; /* buttons active-high here, unlike 201h: NASCAR's
                             menus only take presses this way */
    if (idx == 0x3f)
        return (st ^ 0xf0) & 0xf0; /* never an axis: with its bit set, NASCAR takes a
                                      missing second stick for one held hard over */
    int ch = (idx - 0x40) >> 1;
    int v  = (ch < 4 && us[ch] >= 0) ? us[ch] : 0xffff; /* absent: never times out */
    return (idx & 1) ? (v >> 8) : (v & 0xff);
}

static uint8_t
nv1_dac_read(nv1_t *nv1, uint32_t reg)
{
    uint16_t idx;
    uint8_t  ret;
    switch (reg & 0x1c) {
        case 0x00: /* WRITE_PALETTE */
            return nv1_vport_in(nv1, 0x3c8);
        case 0x04: /* COLOUR_DATA: the DAC's own width, no conversion */
            nv1_set_vga_shift(nv1, 0);
            ret = nv1_vport_in(nv1, 0x3c9);
            return ret;
        case 0x08:
            return nv1_vport_in(nv1, 0x3c6);
        case 0x0c:
            return nv1_vport_in(nv1, 0x3c7);
        case 0x10:
            return nv1->dac_index_lo;
        case 0x14:
            return nv1->dac_index_hi;
        case 0x18:
            idx = nv1->dac_index_lo | (nv1->dac_index_hi << 8);
            ret = (idx < DAC_EXT_SIZE) ? nv1->dac_ext[idx] : 0x00;
            if (idx >= 0x3e && idx < 0x50)
                ret = nv1_dgp_read(idx);
            if (idx == DAC_SATURN_A || idx == DAC_SATURN_B)
                ret = nv1_saturn_read(nv1, idx == DAC_SATURN_B);
            /* The cursor planes read back at 500h/580h. */
            if (idx >= 0x500 && idx < 0x600)
                ret = nv1->dac_ext[idx - 0x400];
            if (++nv1->dac_index_lo == 0)
                nv1->dac_index_hi++;
            return ret;
        case 0x1c: /* GAME_PORT: the ISA-style port at 201h (datasheet app. B) */
            return inb(0x201);
        default:
            return 0xff;
    }
}

static void
nv1_dac_write(nv1_t *nv1, uint32_t reg, uint8_t val)
{
    uint16_t idx;
    if ((reg & 0x1c) == 0x1c) { /* GAME_PORT: a write fires the axis one-shots */
        outb(0x201, val);
        return;
    }
    switch (reg & 0x1c) {
        case 0x00:
            nv1_vport_out(nv1, 0x3c8, val);
            break;
        case 0x04:
            nv1_set_vga_shift(nv1, 0);
            nv1_vport_out(nv1, 0x3c9, val);
            break;
        case 0x08:
            nv1_vport_out(nv1, 0x3c6, val);
            break;
        case 0x0c:
            nv1_vport_out(nv1, 0x3c7, val);
            break;
        case 0x10:
            nv1->dac_index_lo = val;
            break;
        case 0x14:
            nv1->dac_index_hi = val;
            break;
        case 0x18:
            idx = nv1->dac_index_lo | (nv1->dac_index_hi << 8);
            if (idx < DAC_EXT_SIZE && idx > DAC_REVISION)
                nv1->dac_ext[idx] = val;
            if (idx == DAC_SATURN_A || idx == DAC_SATURN_B)
                nv1_saturn_write(nv1, idx == DAC_SATURN_B, val);
            if (++nv1->dac_index_lo == 0)
                nv1->dac_index_hi++;
            if (idx == DAC_RGB_PAL_CTRL)
                nv1_update_palette_mode(nv1);
            if (idx == DAC_CONF_0 || idx == DAC_CONF_1 || (idx >= DAC_VPLL_M && idx <= DAC_VPLL_P))
                svga_recalctimings(&nv1->svga);
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------ */
/* NV space                                                                 */
/* ------------------------------------------------------------------------ */

/* RAMIN grows from the end of VRAM in reversed dwords (envytools nv1-vram);
   double buffer mode (PFB CONFIG_0 bit 12) interleaves the halves. */
uint32_t
nv1_ramin_to_vram(const nv1_t *nv1, uint32_t addr)
{
    /* Every bit but the low two flipped: dwords stored from the end, in
       reverse ("flip all bits of address, except the low 2"). */
    addr ^= ~3u;
    if (nv1_pfb(nv1, PFB_CONFIG_0) & 0x1000) {
        uint32_t half = nv1->vram_size >> 1;
        uint32_t buf  = (addr >> 8) & 1;
        addr          = (addr & 0xff) | ((addr >> 1) & ~0xffu);
        return (addr % half) + half * buf;
    }
    return addr & (nv1->vram_size - 1);
}

/* The audio codec behind PAUDIO. The STG2000 datasheet (section 6): "supports
   the Analog Devices AD1848 or equivalent", 8-bit data and two address bits.
   NVRM reaches the four registers at PAUDIO 500h/510h/520h/530h (index, data,
   status, PIO data; the stride inferred from its index/data accesses). Enough
   of the AD1848/CS4231 register file for the driver's probe: INIT always clear
   (calibration is instant), I12 reads the ID (0Ah) and a writable MODE2 bit
   (40h, CS4231), I25 the CS4231 version. Samples are not played yet. */
static uint8_t
nv1_codec_read(nv1_t *nv1, int reg)
{
    switch (reg & 3) {
        case 0:
            return nv1->codec_idx & 0x7f;
        case 1:
            {
                int i = nv1->codec_idx & ((nv1->codec_regs[12] & 0x40) ? 0x1f : 0x0f);
                if (i == 11)
                    return nv1->codec_regs[11] & ~0x20; /* ACI: calibration done */
                if (i == 12)
                    return 0x8a | (nv1->codec_regs[12] & 0x40);
                if (i == 25)
                    return 0xa0;
                return nv1->codec_regs[i];
            }
        case 2:
            return 0x02; /* PRDY: the playback PIO register is ready */
        default:
            return 0x80;
    }
}

static void
nv1_codec_write(nv1_t *nv1, int reg, uint8_t val)
{
    switch (reg & 3) {
        case 0:
            nv1->codec_idx = val & 0x7f;
            break;
        case 1:
            {
                int i = nv1->codec_idx & ((nv1->codec_regs[12] & 0x40) ? 0x1f : 0x0f);
                if (i == 12)
                    val &= 0x40;
                nv1->codec_regs[i] = val;
                break;
            }
        default: /* status writes clear the interrupt; PIO data has no consumer yet */
            break;
    }
}

/* Interrupts. Each engine has INTR registers (write 1 to clear) with an
   enable beside them at +40h; PMC INTR_0 (100h) gathers them (nv1ref.h:
   PAUDIO bit 0, PDMA 4, PFIFO 8, PGRAPH 12, PRM 16, PTIMER 20, PFB 24,
   SOFTWARE 28), and PMC 140h enables INTA: bit 0 the hardware ones, bit 1 the
   software one (envytools pmc-intr-enable-host). The engines' INTR/INTR_EN
   pairs are the ones NVRM.VXD reads at start-up (envytools rnndb). */
static const struct {
    uint32_t intr;
    int      bit;
    uint32_t mask;
} nv1_intr_src[] = {
    { 0x300100, 0, ~0u },  { 0x300104, 0, ~0u },                      /* PAUDIO INTR_0, INTR_1 */
    { 0x100100, 4, ~0u },  { 0x100108, 4, ~0u },  { 0x100110, 4, ~0u }, /* PDMA */
    { 0x002100, 8, ~0u },                                             /* PFIFO */
    { 0x400100, 12, ~0x100u }, { 0x400104, 12, ~0u },                 /* PGRAPH INTR, INVALID */
    { 0x6c0100, 16, ~0u },                                            /* PRM */
    { 0x101100, 20, ~0u },                                            /* PTIMER */
    { 0x400100, 24, 0x100u },                                         /* PGRAPH VBLANK: PFB's line (envytools) */
};

static uint32_t *
nv1_store(nv1_t *nv1, uint32_t addr)
{
    if (addr < 0x4000)
        return &nv1->r_pmc[addr >> 2];
    if (addr >= NV1_PDMA && addr < NV1_PDMA + 0x2000)
        return &nv1->r_pdma[(addr - NV1_PDMA) >> 2];
    if (addr >= NV1_PAUDIO && addr < NV1_PAUDIO + 0x1000)
        return &nv1->r_paudio[(addr - NV1_PAUDIO) >> 2];
    if (addr >= NV1_PGRAPH && addr < NV1_PGRAPH + 0x1000)
        return &nv1->r_pgraph[(addr - NV1_PGRAPH) >> 2];
    if (addr >= NV1_PRM && addr < NV1_PRM + PRM_SIZE)
        return &nv1->r_prm[(addr - NV1_PRM) >> 2];
    return NULL;
}

static int
nv1_intr_index(uint32_t addr)
{
    for (unsigned i = 0; i < sizeof(nv1_intr_src) / sizeof(nv1_intr_src[0]); i++)
        if (nv1_intr_src[i].intr == addr)
            return i;
    return -1;
}

static uint32_t
nv1_pmc_intr(nv1_t *nv1)
{
    uint32_t pending = 0;
    for (unsigned i = 0; i < sizeof(nv1_intr_src) / sizeof(nv1_intr_src[0]); i++) {
        uint32_t *intr = nv1_store(nv1, nv1_intr_src[i].intr);
        uint32_t *en   = nv1_store(nv1, nv1_intr_src[i].intr + 0x40);
        if (*intr & *en & nv1_intr_src[i].mask)
            pending |= 1u << nv1_intr_src[i].bit;
    }
    return pending | (nv1->pmc_intr & 0x10000000);
}

static void
nv1_update_irq(nv1_t *nv1)
{
    uint32_t intr = nv1_pmc_intr(nv1);
    uint32_t en   = nv1->r_pmc[0x140 >> 2];
    int      line = ((en & 1) && (intr & 0x0fffffff)) || ((en & 2) && (intr & 0x10000000));
    if (line)
        pci_set_irq(nv1->pci_slot, PCI_INTA, &nv1->irq_state);
    else
        pci_clear_irq(nv1->pci_slot, PCI_INTA, &nv1->irq_state);
}

void
nv1_raise(nv1_t *nv1, uint32_t intr_reg, uint32_t bits)
{
    *nv1_store(nv1, intr_reg) |= bits;
    nv1_update_irq(nv1);
}

/* PTIMER (envytools ptimer, NV1:NV3 at 101000h): TIME_LOW 400h, TIME_HIGH
   404h, ALARM 410h, INTR 100h bit 0 when TIME_LOW passes ALARM. Kept in
   nanoseconds (CLOCK_DIV/MUL are stored only). */
#define NV1_PTIMER_INTR  (NV1_PTIMER + 0x100)
#define NV1_PTIMER_LOW   (NV1_PTIMER + 0x400)
#define NV1_PTIMER_HIGH  (NV1_PTIMER + 0x404)
#define NV1_PTIMER_ALARM (NV1_PTIMER + 0x410)

static uint64_t
nv1_ptimer_now(nv1_t *nv1)
{
    return nv1->time_offset + (uint64_t) ((double) (tsc - nv1->time_base) * 1000000000.0 / cpuclock);
}

uint64_t
nv1_ptimer_ns(nv1_t *nv1)
{
    return nv1_ptimer_now(nv1);
}

static void
nv1_ptimer_set(nv1_t *nv1, uint64_t t)
{
    nv1->time_base   = tsc;
    nv1->time_offset = t;
}

static void
nv1_ptimer_schedule(nv1_t *nv1)
{
    uint32_t now   = (uint32_t) nv1_ptimer_now(nv1);
    uint32_t delta = nv1->r_pdma[(NV1_PTIMER_ALARM - NV1_PDMA) >> 2] - now;
    timer_disable(&nv1->alarm_timer);
    timer_set_delay_u64(&nv1->alarm_timer, ((uint64_t) delta * TIMER_USEC) / 1000 + 1);
}

static void
nv1_ptimer_alarm(void *priv)
{
    nv1_t *nv1 = priv;
    nv1_raise(nv1, NV1_PTIMER_INTR, 1);
}

/* PGRAPH INTR_0 bit 8: vertical blank (nv1ref.h). */
static void
nv1_vsync(svga_t *svga)
{
    nv1_t *nv1 = svga->priv;
    if (nv1->batch) /* the frame's drawing reaches the screen */
        nv1_batch_flush(nv1);
    if (nv1->core)
        nv1_core_vsync(svga);
    nv1_raise(svga->priv, NV1_PGRAPH + 0x100, 0x100);
}

static uint8_t nv1_pci_read(int func, int addr, int len, void *priv);
static void    nv1_pci_write(int func, int addr, int len, uint8_t value, void *priv);

/* PBUS (1000h) +800h/+900h: the PCI configuration of functions 0 and 1
   (Beige: inferred from NV3's PBUS mirror at 1800h; Diamond's DOS support
   RM.EXE reads both functions' interrupt lines at 183Ch/193Ch and clears
   SERR# enable in 1904h). */
static int
nv1_pbus_pci(uint32_t addr)
{
    return addr >= 0x1800 && addr < 0x1a00;
}

static uint32_t
nv1_reg_read_raw(nv1_t *nv1, uint32_t addr)
{
    uint32_t off;

    if (addr >= 0x2000 && addr < 0x4000 && nv1_pfifo_read(nv1, addr, &off))
        return off;
    if (addr >= NV1_PGRAPH && addr < NV1_PGRAPH + 0x1000 && nv1_pgraph_read(nv1, addr, &off))
        return off;
    if (addr >= NV1_USER && addr < NV1_FB)
        return nv1_user_read(nv1, addr);
    if (nv1_pbus_pci(addr)) {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++)
            v |= (uint32_t) nv1_pci_read((addr >> 8) & 1, (addr & 0xfc) + i, 1, nv1) << (i * 8);
        return v;
    }
    if (addr < 0x4000) {
        switch (addr) {
            case 0x000:
                return nv1->pmc_boot0;
            case 0x100:
                return nv1_pmc_intr(nv1);
            case 0x200:
                return nv1->pmc_enable;
            default:
                return nv1->r_pmc[addr >> 2];
        }
    }
    if (addr >= NV1_PDMA && addr < NV1_PDMA + 0x2000) {
        off = addr - NV1_PDMA;
        if (addr == NV1_PTIMER_LOW)
            return (uint32_t) nv1_ptimer_now(nv1) & ~0x1fu;
        if (addr == NV1_PTIMER_HIGH)
            return (uint32_t) (nv1_ptimer_now(nv1) >> 32) & 0x1fffffff;
        return nv1->r_pdma[off >> 2];
    }
    if (addr >= NV1_PROM && addr < NV1_PROM + NV1_ROM_SIZE) {
        off = addr - NV1_PROM;
        return nv1->bios.rom[off] | (nv1->bios.rom[off + 1] << 8) | (nv1->bios.rom[off + 2] << 16) | ((uint32_t) nv1->bios.rom[off + 3] << 24);
    }
    if (addr >= NV1_CODEC && addr < NV1_CODEC + 0x40)
        return nv1_codec_read(nv1, (addr - NV1_CODEC) >> 4);
    if (addr >= NV1_PAUDIO && addr < NV1_PAUDIO + 0x1000)
        return nv1->r_paudio[(addr - NV1_PAUDIO) >> 2];
    if (addr >= NV1_PGRAPH && addr < NV1_PGRAPH + 0x1000) {
        if (addr == 0x4006b0) /* STATUS: idle */
            return 0;
        return nv1->r_pgraph[(addr - NV1_PGRAPH) >> 2];
    }
    if (addr >= NV1_PFB && addr < NV1_PFB + 0x10000) {
        off = addr - NV1_PFB;
        if (off == PFB_CONFIG_0) {
            /* bit 0: in vertical blank */
            uint32_t v = nv1->r_pfb[off >> 2] & ~1u;
            if (nv1_in_vblank(nv1))
                v |= 1;
            return v;
        }
        if (addr >= NV1_PDAC && addr < NV1_PDAC + 0x1000)
            return nv1_dac_read(nv1, addr - NV1_PDAC);
        if (addr >= NV1_PEEPROM && addr < NV1_PEEPROM + 0x1000)
            return 0;
        return nv1->r_pfb[off >> 2];
    }
    if (addr >= NV1_PRAMHT && addr < NV1_PRAMHT + 0x8000)
        return nv1->r_ramht[(addr - NV1_PRAMHT) >> 2];
    if (addr >= NV1_PRAMFC && addr < NV1_PRAMFC + 0x4000)
        return nv1->r_ramfc[(addr - NV1_PRAMFC) >> 2];
    if (addr >= NV1_PRAMRO && addr < NV1_PRAMRO + 0x4000)
        return nv1->r_ramro[(addr - NV1_PRAMRO) >> 2];
    if (addr >= NV1_PRM && addr < NV1_PRM + PRM_SIZE)
        return nv1->r_prm[(addr - NV1_PRM) >> 2];
    if (addr >= NV1_PRAMIN && addr < NV1_USER) {
        uint32_t v = nv1_ramin_to_vram(nv1, addr - NV1_PRAMIN);
        nv1_batch_touch(nv1, v & ~3u, 4);
        return *(uint32_t *) &nv1->svga.vram[v & ~3u];
    }
    return 0;
}

static uint32_t
nv1_reg_read(nv1_t *nv1, uint32_t addr)
{
    uint32_t ret = nv1_reg_read_raw(nv1, addr);
    if (nv1->rlog_left > 0) {
        nv1->rlog_left--;
        pclog("NV1: read  %06X = %08X (%04X:%08X)\n", addr, ret, CS, cpu_state.pc);
    }
    return ret;
}

static void
nv1_reg_write(nv1_t *nv1, uint32_t addr, uint32_t val)
{
    uint32_t off;

    if (nv1->log_left > 0) {
        nv1->log_left--;
        pclog("NV1: write %06X = %08X (%04X:%08X)\n", addr, val, CS, cpu_state.pc);
    }

    /* Engine interrupt status: write 1 to clear; their enables at +40h. */
    if (nv1_intr_index(addr) >= 0) {
        *nv1_store(nv1, addr) &= ~val;
        nv1_update_irq(nv1);
        return;
    }
    if (nv1_intr_index(addr - 0x40) >= 0) {
        *nv1_store(nv1, addr) = val;
        nv1_update_irq(nv1);
        return;
    }

    if (addr >= 0x2000 && addr < 0x4000 && nv1_pfifo_write(nv1, addr, val))
        return;
    if (addr >= NV1_PGRAPH && addr < NV1_PGRAPH + 0x1000 && nv1_pgraph_write(nv1, addr, val))
        return;
    if (addr >= 0x410000 && addr < 0x5f0000) { /* UBETA..UTEXQUADBETA */
        nv1_pgraph_direct(nv1, addr, val);
        return;
    }
    if (addr >= NV1_USER && addr < NV1_FB) {
        nv1_user_write(nv1, addr, val);
        return;
    }
    if (nv1_pbus_pci(addr)) {
        for (int i = 0; i < 4; i++)
            nv1_pci_write((addr >> 8) & 1, (addr & 0xfc) + i, 1, val >> (i * 8), nv1);
        return;
    }
    if (addr < 0x4000) {
        switch (addr) {
            case 0x000:
                return;
            case 0x100:
                /* Only SOFTWARE (bit 28) is written here. */
                nv1->pmc_intr = val & 0x10000000;
                nv1_update_irq(nv1);
                return;
            case 0x140:
                nv1->r_pmc[addr >> 2] = val;
                nv1_update_irq(nv1);
                return;
            case 0x200:
                nv1->pmc_enable = val;
                return;
            default:
                nv1->r_pmc[addr >> 2] = val;
                return;
        }
    }
    if (addr >= NV1_PDMA && addr < NV1_PDMA + 0x2000) {
        uint64_t now = nv1_ptimer_now(nv1);
        switch (addr) {
            case NV1_PTIMER_LOW:
                nv1_ptimer_set(nv1, (now & 0xffffffff00000000ULL) | (val & ~0x1fu));
                nv1_ptimer_schedule(nv1);
                return;
            case NV1_PTIMER_HIGH:
                nv1_ptimer_set(nv1, (now & 0xffffffffULL) | ((uint64_t) (val & 0x1fffffff) << 32));
                return;
            default:
                break;
        }
        nv1->r_pdma[(addr - NV1_PDMA) >> 2] = val;
        if (addr == NV1_PTIMER_ALARM)
            nv1_ptimer_schedule(nv1);
        return;
    }
    if (addr >= NV1_CODEC && addr < NV1_CODEC + 0x40) {
        nv1_codec_write(nv1, (addr - NV1_CODEC) >> 4, val);
        return;
    }
    if (addr >= NV1_PAUDIO && addr < NV1_PAUDIO + 0x1000) {
        nv1->r_paudio[(addr - NV1_PAUDIO) >> 2] = val;
        return;
    }
    if (addr >= NV1_PGRAPH && addr < NV1_PGRAPH + 0x1000) {
        nv1->r_pgraph[(addr - NV1_PGRAPH) >> 2] = val;
        return;
    }
    if (addr >= NV1_PFB && addr < NV1_PFB + 0x10000) {
        off = addr - NV1_PFB;
        if (addr >= NV1_PDAC && addr < NV1_PDAC + 0x1000) {
            nv1_dac_write(nv1, addr - NV1_PDAC, val);
            return;
        }
        if ((addr >= NV1_PROM && addr < NV1_PALT) || (addr >= NV1_PSTRAPS && addr < NV1_PDAC))
            return;
        nv1->r_pfb[off >> 2] = val;
        if (off == PFB_CONFIG_0 || off == PFB_START || (off >= PFB_HOR_FRONT_PORCH && off <= PFB_VER_DISP_WIDTH))
            svga_recalctimings(&nv1->svga);
        return;
    }
    if (addr >= NV1_PRAMHT && addr < NV1_PRAMHT + 0x8000) {
        nv1->r_ramht[(addr - NV1_PRAMHT) >> 2] = val;
        return;
    }
    if (addr >= NV1_PRAMFC && addr < NV1_PRAMFC + 0x4000) {
        nv1->r_ramfc[(addr - NV1_PRAMFC) >> 2] = val;
        return;
    }
    if (addr >= NV1_PRAMRO && addr < NV1_PRAMRO + 0x4000) {
        nv1->r_ramro[(addr - NV1_PRAMRO) >> 2] = val;
        return;
    }
    if (addr >= NV1_PRM && addr < NV1_PRM + PRM_SIZE) {
        off                  = addr - NV1_PRM;
        nv1->r_prm[off >> 2] = val;
        if (off == PRM_BANK)
            nv1_update_bank(nv1);
        if (off == PRM_CONFIG_0 || off == PRM_TRACE) {
            nv1_set_vga_shift(nv1, nv1_vga_port_shift(nv1));
            svga_recalctimings(&nv1->svga);
        }
        return;
    }
    if (addr >= NV1_PRAMIN && addr < NV1_USER) {
        uint32_t v = nv1_ramin_to_vram(nv1, addr - NV1_PRAMIN);
        nv1_batch_touch(nv1, v & ~3u, 4);
        *(uint32_t *) &nv1->svga.vram[v & ~3u] = val;
        nv1->svga.changedvram[v >> 12]         = nv1->svga.monitor->mon_changeframecount;
        return;
    }
}

/* VRAM through the FB range. With PFB BOOT_0 set to more memory than the
   board has, the missing banks read nothing: the BIOS sizes VRAM that way
   (C000:16F1: BOOT_0 = 4 MB, then "B1VN" written at FB 0, 4 and 8; 8 read
   back means 4 MB, 4 means 2 MB, else 1 MB). The memory is one to four
   1 MB banks, interleaved (STG2000 datasheet 5.1, figure 13), so dword bank
   (addr >> 2) & (configured MB - 1) exists below the installed MB (the
   interleave unit inferred from the BIOS's probe). */
static int
nv1_fb_present(const nv1_t *nv1, uint32_t addr)
{
    uint32_t cfg_mb  = 1u << (nv1->r_pfb[PFB_BOOT_0 >> 2] & 3);
    uint32_t inst_mb = nv1->vram_size >> 20;
    if (cfg_mb > 4)
        cfg_mb = 4;
    if (cfg_mb <= inst_mb)
        return 1;
    return ((addr >> 2) & (cfg_mb - 1)) < inst_mb;
}

static uint8_t
nv1_fb_readb(nv1_t *nv1, uint32_t addr)
{
    if (!nv1_fb_present(nv1, addr))
        return 0x00;
    nv1_batch_touch(nv1, addr & (nv1->vram_size - 1), 1);
    return nv1->svga.vram[addr & (nv1->vram_size - 1)];
}

static void
nv1_fb_writeb(nv1_t *nv1, uint32_t addr, uint8_t val)
{
    if (!nv1_fb_present(nv1, addr))
        return;
    addr &= nv1->vram_size - 1;
    nv1_batch_touch(nv1, addr, 1);
    nv1->svga.vram[addr]               = val;
    nv1->svga.changedvram[addr >> 12] = nv1->svga.monitor->mon_changeframecount;
}

/* An access anywhere in NV space; addr is the offset in BAR0. */
static uint8_t
nv1_space_readb(nv1_t *nv1, uint32_t addr)
{
    addr &= NV1_BAR_SIZE - 1;
    if (addr >= NV1_FB)
        return nv1_fb_readb(nv1, addr - NV1_FB);
    if (addr >= NV1_PRMIO && addr < NV1_PRMIO + 0x1000)
        return ((addr & 0xfff) >= 0x3b0 && (addr & 0xfff) < 0x3e0) ? nv1_vga_in(addr & 0xfff, nv1)
                                                                   : (((addr & 0xfff) == 0x201) ? inb(0x201) : nv1_prm_isa_prmio_read(nv1, addr & 0xfff));
    if (addr >= NV1_PRMFB && addr < NV1_PRMFB + 0x20000) {
        if (nv1->batch)
            nv1_batch_flush(nv1);
        return nv1_vmem_read(nv1, 0xa0000 + (addr - NV1_PRMFB));
    }
    if (addr >= NV1_PDAC && addr < NV1_PDAC + 0x1000)
        return (addr & 3) ? 0 : nv1_dac_read(nv1, addr - NV1_PDAC);
    return nv1_reg_read(nv1, addr & ~3u) >> ((addr & 3) * 8);
}

static uint32_t
nv1_space_readl(nv1_t *nv1, uint32_t addr)
{
    addr &= NV1_BAR_SIZE - 1;
    if (addr >= NV1_FB || (addr >= NV1_PRMIO && addr < NV1_PRMFB + 0x20000))
        return nv1_space_readb(nv1, addr) | (nv1_space_readb(nv1, addr + 1) << 8) | (nv1_space_readb(nv1, addr + 2) << 16) | ((uint32_t) nv1_space_readb(nv1, addr + 3) << 24);
    return nv1_reg_read(nv1, addr & ~3u);
}

static void
nv1_space_writeb(nv1_t *nv1, uint32_t addr, uint8_t val)
{
    addr &= NV1_BAR_SIZE - 1;
    if (addr >= NV1_FB) {
        nv1_fb_writeb(nv1, addr - NV1_FB, val);
        return;
    }
    if (addr >= NV1_PRMIO && addr < NV1_PRMIO + 0x1000) {
        if ((addr & 0xfff) >= 0x3b0 && (addr & 0xfff) < 0x3e0)
            nv1_vga_out(addr & 0xfff, val, nv1);
        else if ((addr & 0xfff) == 0x201) /* PRM forwards the game port (envytools prm.rst) */
            outb(0x201, val);
        else
            nv1_prm_isa_prmio_write(nv1, addr & 0xfff, val);
        return;
    }
    if (addr >= NV1_PRMFB && addr < NV1_PRMFB + 0x20000) {
        if (nv1->batch)
            nv1_batch_flush(nv1);
        nv1_vmem_write(nv1, 0xa0000 + (addr - NV1_PRMFB), val);
        return;
    }
    if (addr >= NV1_PDAC && addr < NV1_PDAC + 0x1000) {
        /* An 8-bit bus: only the low byte of a register reaches the DAC. */
        if (!(addr & 3))
            nv1_reg_write(nv1, addr, val);
        return;
    }
    uint32_t a     = addr & ~3u;
    int      shift = (addr & 3) * 8;
    uint32_t cur   = nv1_reg_read(nv1, a);
    nv1_reg_write(nv1, a, (cur & ~(0xffu << shift)) | ((uint32_t) val << shift));
}

static void
nv1_space_writel(nv1_t *nv1, uint32_t addr, uint32_t val)
{
    addr &= NV1_BAR_SIZE - 1;
    if (addr >= NV1_FB || (addr >= NV1_PRMIO && addr < NV1_PRMFB + 0x20000)) {
        for (int i = 0; i < 4; i++)
            nv1_space_writeb(nv1, addr + i, val >> (i * 8));
        return;
    }
    if (addr & 3) {
        for (int i = 0; i < 4; i++)
            nv1_space_writeb(nv1, addr + i, val >> (i * 8));
        return;
    }
    nv1_reg_write(nv1, addr, val);
}

/* BAR0 */
static uint8_t
nv1_mmio_readb(uint32_t addr, void *priv)
{
    nv1_t *nv1 = priv;
    return nv1_space_readb(nv1, addr - nv1->bar0);
}

static uint16_t
nv1_mmio_readw(uint32_t addr, void *priv)
{
    nv1_t *nv1 = priv;
    addr -= nv1->bar0;
    if (addr >= NV1_FB || (addr & 3) == 3)
        return nv1_space_readb(nv1, addr) | (nv1_space_readb(nv1, addr + 1) << 8);
    return nv1_space_readl(nv1, addr & ~3u) >> ((addr & 2) * 8);
}

static uint32_t
nv1_mmio_readl(uint32_t addr, void *priv)
{
    nv1_t *nv1 = priv;
    return nv1_space_readl(nv1, addr - nv1->bar0);
}

static void
nv1_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    nv1_t *nv1 = priv;
    nv1_space_writeb(nv1, addr - nv1->bar0, val);
}

static void
nv1_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    nv1_t *nv1 = priv;
    addr -= nv1->bar0;
    nv1_space_writeb(nv1, addr, val & 0xff);
    nv1_space_writeb(nv1, addr + 1, val >> 8);
}

static void
nv1_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    nv1_t *nv1 = priv;
    nv1_space_writel(nv1, addr - nv1->bar0, val);
}

/* The real-mode window at B0000h-B7FFFh. It is live only between the
   BIOS's "GoNV" and "NoNV" dword writes to B1E04h (inferred from the BIOS:
   its INT 1Ch handler at C000:1448 writes FFFFFFFFh to B1E40h and reads it
   back; 01FFE000h, the window register's bits, means the window is already
   live and it does not write "GoNV" again). Outside, B0000h-B7FFFh is the VGA
   memory, or nothing, and a "GoNV" write there is snooped. */
#define NV1_RM_GO 0x564e6f47 /* "GoNV" */
#define NV1_RM_NO 0x564e6f4e /* "NoNV" */
#define NV1_RM_WINDOW_MASK 0x01ffe000

static int
nv1_vga_maps(const nv1_t *nv1, uint32_t addr)
{
    const mem_mapping_t *m = &nv1->svga.mapping;
    return m->enable && addr >= m->base && addr < m->base + m->size;
}

/* B0000h-B1FFFh is PRM; B2000h, B4000h and B6000h are 8 KB pages of NV
   space chosen by PRM 1E40h, 1E50h and 1E60h (Beige: the last two from
   Diamond's DOS support, RM.EXE, which reads the access log and PRM through
   them). */
static uint32_t
nv1_rm_addr(nv1_t *nv1, uint32_t addr)
{
    addr &= 0x7fff;
    if (addr < 0x2000)
        return NV1_PRM + addr;
    return (nv1->r_prm[(PRM_RM_WINDOW + ((addr >> 13) - 1) * 0x10) >> 2] & NV1_RM_WINDOW_MASK) + (addr & 0x1fff);
}

static uint8_t
nv1_rm_readb(uint32_t addr, void *priv)
{
    nv1_t *nv1 = priv;
    if (!nv1->rm_live)
        return nv1_vga_maps(nv1, addr) ? nv1_vmem_read(nv1, addr) : 0xff;
    return nv1_space_readb(nv1, nv1_rm_addr(nv1, addr));
}

static uint16_t
nv1_rm_readw(uint32_t addr, void *priv)
{
    return nv1_rm_readb(addr, priv) | (nv1_rm_readb(addr + 1, priv) << 8);
}

static uint32_t
nv1_rm_readl(uint32_t addr, void *priv)
{
    nv1_t   *nv1 = priv;
    uint32_t a   = nv1_rm_addr(nv1, addr);
    if (nv1->rm_live && !(a & 3)) {
        if (a == NV1_PRM + PRM_RM_WINDOW || a == NV1_PRM + PRM_RM_WINDOW + 0x10 || a == NV1_PRM + PRM_RM_WINDOW + 0x20)
            return nv1->r_prm[(a - NV1_PRM) >> 2] & NV1_RM_WINDOW_MASK;
        return nv1_space_readl(nv1, a);
    }
    return nv1_rm_readw(addr, priv) | ((uint32_t) nv1_rm_readw(addr + 2, priv) << 16);
}

static void
nv1_rm_writeb(uint32_t addr, uint8_t val, void *priv)
{
    nv1_t *nv1 = priv;
    if (!nv1->rm_live) {
        if (nv1_vga_maps(nv1, addr))
            nv1_vmem_write(nv1, addr, val);
        return;
    }
    nv1_space_writeb(nv1, nv1_rm_addr(nv1, addr), val);
}

static void
nv1_rm_writew(uint32_t addr, uint16_t val, void *priv)
{
    nv1_rm_writeb(addr, val & 0xff, priv);
    nv1_rm_writeb(addr + 1, val >> 8, priv);
}

static void
nv1_rm_writel(uint32_t addr, uint32_t val, void *priv)
{
    nv1_t   *nv1 = priv;
    uint32_t a   = nv1_rm_addr(nv1, addr);
    if ((addr & 0x7fff) == PRM_RM_FLAG) {
        if (val == NV1_RM_GO)
            nv1->rm_live = 1;
        else if (val == NV1_RM_NO) {
            nv1_space_writel(nv1, a, val);
            nv1->rm_live = 0;
            return;
        }
    }
    if (nv1->rm_live && !(a & 3)) {
        nv1_space_writel(nv1, a, val);
        return;
    }
    nv1_rm_writew(addr, val & 0xffff, priv);
    nv1_rm_writew(addr + 2, val >> 16, priv);
}

/* The ROM through the ROM BAR. */
static uint8_t
nv1_rombar_readb(uint32_t addr, void *priv)
{
    const nv1_t *nv1 = priv;
    return nv1->bios.rom[addr & (NV1_ROM_SIZE - 1)];
}

static uint16_t
nv1_rombar_readw(uint32_t addr, void *priv)
{
    return nv1_rombar_readb(addr, priv) | (nv1_rombar_readb(addr + 1, priv) << 8);
}

static uint32_t
nv1_rombar_readl(uint32_t addr, void *priv)
{
    return nv1_rombar_readw(addr, priv) | ((uint32_t) nv1_rombar_readw(addr + 2, priv) << 16);
}

/* ------------------------------------------------------------------------ */
/* VGA                                                                      */
/* ------------------------------------------------------------------------ */

static void
nv1_update_rmwin(nv1_t *nv1)
{
    mem_mapping_set_addr(&nv1->rmwin, 0xb0000, 0x8000);
}

static void
nv1_vga_out(uint16_t addr, uint8_t val, void *priv)
{
    nv1_t  *nv1  = priv;
    svga_t *svga = &nv1->svga;
    uint8_t old;

    if (nv1->vlog_left > 0) {
        nv1->vlog_left--;
        pclog("NV1: out %03X = %02X (%04X:%08X)\n", addr, val, CS, cpu_state.pc);
    }

    if (nv1->core) {
        /* the core decodes 3Bx/3Dx by the Misc register itself and gets the
           port as it came */
        uint16_t a = addr;

        if (((a & 0xfff0) == 0x3d0 || (a & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
            a ^= 0x60;
        switch (a) {
            case 0x3c9:
                /* VGA data is 6-bit unless PRM says full width (nv1_vga_port_shift()) */
                vgacore_out(addr, nv1_vga_port_shift(nv1) ? (uint8_t) (val << 2) : val, svga);
                return;
            case 0x3cf:
                vgacore_out(addr, val, svga);
                if (svga->gdcaddr == 6)
                    nv1_update_rmwin(nv1);
                return;
            case 0x3d4: /* five index bits; 00h-18h are the CRTC (datasheet D.3) */
                vgacore_out(addr, val & 0x1f, svga);
                return;
            case 0x3d5:
                if ((svga->crtcreg & 0x1f) > 0x18)
                    return;
                vgacore_out(addr, val, svga);
                return;
            default:
                vgacore_out(addr, val, svga);
                return;
        }
    }

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c9:
            nv1_set_vga_shift(nv1, nv1_vga_port_shift(nv1));
            svga_out(addr, val, svga);
            return;
        case 0x3cf:
            svga_out(addr, val, svga);
            if (svga->gdcaddr == 6)
                nv1_update_rmwin(nv1);
            return;
        /* The CRTC: standard VGA, 00h-18h (datasheet D.3). */
        case 0x3d4:
            svga->crtcreg = val & 0x1f;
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
                if (svga->crtcreg < 0x0e || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d)) {
                        svga->fullchange    = 3;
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
}

static uint8_t
nv1_vga_in(uint16_t addr, void *priv)
{
    nv1_t  *nv1  = priv;
    svga_t *svga = &nv1->svga;

    if (nv1->core) {
        uint16_t a = addr;

        if (((a & 0xfff0) == 0x3d0 || (a & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
            a ^= 0x60;
        switch (a) {
            case 0x3c9:
                {
                    uint8_t v = vgacore_in(addr, svga);

                    return nv1_vga_port_shift(nv1) ? (uint8_t) (v >> 2) : v;
                }
            case 0x3d5:
                if ((svga->crtcreg & 0x1f) > 0x18)
                    return 0xff;
                return vgacore_in(addr, svga);
            default:
                return vgacore_in(addr, svga);
        }
    }

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c9:
            nv1_set_vga_shift(nv1, nv1_vga_port_shift(nv1));
            return svga_in(addr, svga);
        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            return (svga->crtcreg > 0x18) ? 0xff : svga->crtc[svga->crtcreg];
        default:
            return svga_in(addr, svga);
    }
}

/* ------------------------------------------------------------------------ */
/* PCI                                                                      */
/* ------------------------------------------------------------------------ */

static void
nv1_decode(nv1_t *nv1)
{
    svga_t *svga = &nv1->svga;

    /* The VGA function's legacy decode does not follow its command register
       (inferred): the P/I-P54TP4XE's Award BIOS writes 0 there (it enables
       only functions with BARs) and still runs this card's VGA BIOS. */
    io_removehandler(0x3b0, 0x30, nv1_vga_in, NULL, NULL, nv1_vga_out, NULL, NULL, nv1);
    io_sethandler(0x3b0, 0x30, nv1_vga_in, NULL, NULL, nv1_vga_out, NULL, NULL, nv1);

    switch (svga->gdcreg[6] & 0x0c) {
        case 0x0: /* 128k at A0000 */
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
            break;
        case 0x4: /* 64k at A0000 */
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
            break;
        case 0x8: /* 32k at B0000 */
            mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
            break;
        case 0xC: /* 32k at B8000 */
            mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
            break;
        default:
            break;
    }
    nv1_update_rmwin(nv1);

    if ((nv1->command[1] & 2) && nv1->bar0)
        mem_mapping_set_addr(&nv1->mmio, nv1->bar0, NV1_BAR_SIZE);
    else
        mem_mapping_disable(&nv1->mmio);

    if ((nv1->rom_bar & 1) && ((nv1->command[0] | nv1->command[1]) & 2) && (nv1->rom_bar & 0xffc00000))
        mem_mapping_set_addr(&nv1->rombar, nv1->rom_bar & 0xffc00000, NV1_ROM_SIZE);
    else
        mem_mapping_disable(&nv1->rombar);
}

static uint8_t
nv1_pci_read(int func, int addr, int len, void *priv)
{
    const nv1_t *nv1 = priv;
    uint16_t     dev = 0x0008 | (func & 1);
    (void) len;

    if (func > 1)
        return 0xff;

    switch (addr) {
        case 0x00:
            return nv1->vendor & 0xff;
        case 0x01:
            return nv1->vendor >> 8;
        case 0x02:
            return dev & 0xff;
        case 0x03:
            return dev >> 8;
        case 0x04:
            /* The VGA function decodes whatever is written here (see
               nv1_decode()), so its I/O and memory bits read as set: with
               them clear Windows 95 marks the display "disabled in the
               hardware" (Code 29) and never loads the Edge 3D driver. */
            return func ? nv1->command[1] : (nv1->command[0] | 0x03);
        case 0x05:
        case 0x06:
            return 0;
        case 0x07:
            /* DEVSEL timing: medium on the VGA function, fast on NV. */
            return func ? (nv1->status_hi[1] & 0x70) : 0x02;
        case 0x08:
            return nv1->pmc_boot0 & 0xff;
        case 0x09:
            return 0x00;
        case 0x0a:
            return func ? 0x80 : 0x00;
        case 0x0b:
            return func ? 0x04 : 0x03;
        case 0x0e:
            return 0x80;
        case 0x10:
            return func ? 0x08 : 0x00;
        case 0x13:
            return func ? (nv1->bar0 >> 24) : 0x00;
        case 0x30:
            return nv1->rom_bar & 0x01;
        case 0x31:
            return 0x00;
        case 0x32:
            return (nv1->rom_bar >> 16) & 0xc0;
        case 0x33:
            return nv1->rom_bar >> 24;
        case 0x3c:
            return nv1->irq_line[func];
        case 0x3d:
            return PCI_INTA;
        case 0x3e:
            return func ? 0x03 : 0x00;
        case 0x3f:
            return func ? 0x01 : 0x00;
        default:
            return 0x00;
    }
}

static void
nv1_pci_write(int func, int addr, int len, uint8_t value, void *priv)
{
    nv1_t *nv1 = priv;
    (void) len;

    if (func > 1)
        return;

    if (nv1->pci_log)
        pclog("NV1: PCI write func %d [%02X] = %02X (%04X:%08X)\n", func, addr, value, CS, cpu_state.pc);

    switch (addr) {
        case 0x04:
            nv1->command[func] = func ? (value & 0x17) : (value & 0x23);
            break;
        case 0x07:
            if (func)
                nv1->status_hi[1] &= ~(value & 0x70);
            return;
        case 0x13:
            if (!func)
                return;
            nv1->bar0 = (uint32_t) (value & 0xfe) << 24;
            break;
        case 0x30:
            nv1->rom_bar = (nv1->rom_bar & ~1u) | (value & 1);
            break;
        case 0x32:
            nv1->rom_bar = (nv1->rom_bar & ~0x00c00000u) | ((uint32_t) (value & 0xc0) << 16);
            break;
        case 0x33:
            nv1->rom_bar = (nv1->rom_bar & 0x00ffffffu) | ((uint32_t) value << 24);
            break;
        case 0x3c:
            nv1->irq_line[func] = value;
            return;
        default:
            return;
    }
    nv1_decode(nv1);
}

/* ------------------------------------------------------------------------ */
/* Device                                                                   */
/* ------------------------------------------------------------------------ */

static void
nv1_speed_changed(void *priv)
{
    nv1_t *nv1 = priv;
    svga_recalctimings(&nv1->svga);
}

static void
nv1_reset(void *priv)
{
    nv1_t *nv1 = priv;

    memset(nv1->r_pmc, 0, sizeof(nv1->r_pmc));
    memset(nv1->r_pdma, 0, sizeof(nv1->r_pdma));
    memset(nv1->r_paudio, 0, sizeof(nv1->r_paudio));
    memset(nv1->codec_regs, 0, sizeof(nv1->codec_regs));
    nv1->codec_idx = 0;
    memset(nv1->r_pgraph, 0, sizeof(nv1->r_pgraph));
    memset(nv1->r_pfb, 0, sizeof(nv1->r_pfb));
    memset(nv1->r_prm, 0, sizeof(nv1->r_prm));
    memset(nv1->dac_ext, 0, sizeof(nv1->dac_ext));
    memset(nv1->r_ramht, 0, sizeof(nv1->r_ramht));
    memset(nv1->r_ramfc, 0, sizeof(nv1->r_ramfc));
    memset(nv1->r_ramro, 0, sizeof(nv1->r_ramro));
    nv1_engine_reset(nv1);

    /* PMC_BOOT_0 (envytools pmc-id-nv1): NV1, implementation 1, foundry 0 =
       SGS; the low byte is also the PCI revision. Revision 03h = "NV1 Rev.
       B03" in Diamond's NVRM.VXD: the 1.00 driver accepts 1-3, the 4.02.101
       driver only 2 (B02), 3 (B03) and 4 (C01) -- with 01h it reports "Wrong
       NV chip revision" and deadlocks at boot. */
    nv1->pmc_boot0  = 0x00010103;
    nv1->pmc_intr   = 0;
    nv1->pmc_enable = 0;

    /* PFB BOOT_0 bits 1:0: 0 1 MB, 1 2 MB, 2 4 MB. */
    nv1->r_pfb[PFB_BOOT_0 >> 2]   = (nv1->vram_size >= 0x400000) ? 2 : ((nv1->vram_size >= 0x200000) ? 1 : 0);
    nv1->r_pfb[PFB_GREEN_0 >> 2]  = 3; /* MEMORY_DISABLED at reset (nv1ref.h) */
    /* PSTRAPS (608000h): the power-on configuration latched from MD[4:0]
       (STG2000 datasheet 7): bit 4 bus (0 PCI), 3:2 board (01 adapter #1,
       what add-in cards use), 1:0 frame buffer (00 VRAM, 11 DRAM). Where the
       chip shows it is inferred: envytools names PSTRAPS but not its bits. */
    nv1->r_pfb[(NV1_PSTRAPS - NV1_PFB) >> 2] = 0x04 | ((nv1->chip == NV1_CHIP_STG2000) ? 0x03 : 0x00);

    nv1->dac_ext[DAC_COMPANY_ID] = 0x44;
    nv1->dac_ext[DAC_DEVICE_ID]  = (nv1->chip == NV1_CHIP_NV1) ? 0x64 : 0x32;
    nv1->dac_ext[DAC_REVISION]   = 0x00;
    nv1->dac_index_lo = nv1->dac_index_hi = 0;

    nv1->command[0]  = 3;
    nv1->command[1]  = 0;
    nv1->status_hi[1] = 0;
    nv1->bar0        = 0;
    nv1->rom_bar     = 0;
    nv1->irq_line[0] = nv1->irq_line[1] = 0xff;
    nv1->time_base   = tsc;
    nv1->time_offset = 0;
    timer_disable(&nv1->alarm_timer);
    nv1->pmc_intr = 0;
    pci_clear_irq(nv1->pci_slot, PCI_INTA, &nv1->irq_state);
    nv1->rm_live     = 0;
    nv1_update_bank(nv1);

    nv1->svga.ramdac_type = RAMDAC_6BIT;
    nv1_update_palette_mode(nv1);
    nv1_set_vga_shift(nv1, nv1_vga_port_shift(nv1));

    nv1_decode(nv1);
    svga_recalctimings(&nv1->svga);
}

static void
nv1_dump(nv1_t *nv1)
{
    pclog("NV1: native %d, PFB CONFIG_0 %08X START %08X GREEN %08X H %d/%d/%d/%d V %d/%d/%d/%d\n", nv1->native,
          nv1_pfb(nv1, PFB_CONFIG_0), nv1_pfb(nv1, PFB_START), nv1_pfb(nv1, PFB_GREEN_0),
          nv1_pfb(nv1, PFB_HOR_DISP_WIDTH), nv1_pfb(nv1, PFB_HOR_FRONT_PORCH), nv1_pfb(nv1, PFB_HOR_SYNC_WIDTH), nv1_pfb(nv1, PFB_HOR_BACK_PORCH),
          nv1_pfb(nv1, PFB_VER_DISP_WIDTH), nv1_pfb(nv1, PFB_VER_FRONT_PORCH), nv1_pfb(nv1, PFB_VER_SYNC_WIDTH), nv1_pfb(nv1, PFB_VER_BACK_PORCH));
    pclog("NV1: PRM CONFIG_0 %08X INTR %08X/%08X TRACE %08X WINDOW %08X; DAC CONF %02X/%02X PAL %02X VPLL %02X %02X %02X %02X\n",
          nv1->r_prm[PRM_CONFIG_0 >> 2], nv1->r_prm[PRM_INTR >> 2], nv1->r_prm[PRM_INTR_EN >> 2], nv1->r_prm[PRM_TRACE >> 2],
          nv1->r_prm[PRM_RM_WINDOW >> 2], nv1->dac_ext[DAC_CONF_0], nv1->dac_ext[DAC_CONF_1], nv1->dac_ext[DAC_RGB_PAL_CTRL],
          nv1->dac_ext[DAC_VPLL_M], nv1->dac_ext[DAC_VPLL_N], nv1->dac_ext[DAC_VPLL_O], nv1->dac_ext[DAC_VPLL_P]);
    pclog("NV1: svga htotal %d hdisp %d vtotal %d dispend %d clock %f bpp %d crtc0 %02X miscout %02X seq1 %02X\n", nv1->svga.htotal,
          nv1->svga.hdisp, nv1->svga.vtotal, nv1->svga.dispend, nv1->svga.clock, nv1->svga.bpp, nv1->svga.crtc[0], nv1->svga.miscout,
          nv1->svga.seqregs[1]);
    pclog("NV1: PCI cmd %02X/%02X BAR0 %08X ROM %08X PMC ENABLE %08X\n", nv1->command[0], nv1->command[1], nv1->bar0,
          nv1->rom_bar, nv1->pmc_enable);
}

/* debug_cmd "dev": the state; "dev log N": the next N register writes. */
static void
nv1_debug_hook(const char *args)
{
    int n = 0;
    if (!nv1_debug)
        return;
    if (sscanf(args, "log %d", &n) == 1) {
        nv1_debug->log_left = n;
        pclog("debug_cmd: NV1 log %d\n", n);
    } else if (sscanf(args, "vlog %d", &n) == 1) {
        nv1_debug->vlog_left = n;
        pclog("debug_cmd: NV1 vlog %d\n", n);
    } else if (sscanf(args, "mlog %d", &n) == 1) {
        nv1_debug->eng.mlog_left = n;
    } else if (!strncmp(args, "view ", 5)) {
        /* "dev view vga|native|auto": force the picture shown. */
        nv1_debug->view = !strncmp(args + 5, "vga", 3) ? 1 : (!strncmp(args + 5, "native", 6) ? 2 : 0);
        svga_recalctimings(&nv1_debug->svga);
        pclog("debug_cmd: NV1 view %d\n", nv1_debug->view);
    } else if (!strncmp(args, "audio", 5)) {
        nv1_audio_debug(nv1_debug, args + 5);
    } else if (!strncmp(args, "isa", 3)) {
        nv1_prm_isa_debug(nv1_debug, args + 3);
    } else if (sscanf(args, "rlog %d", &n) == 1) {
        nv1_debug->rlog_left = n;
        pclog("debug_cmd: NV1 rlog %d\n", n);
    } else {
        nv1_dump(nv1_debug);
        nv1_engine_dump(nv1_debug);
    }
}

static void *
nv1_init(const device_t *info)
{
    nv1_t      *nv1 = calloc(1, sizeof(nv1_t));
    const char *fn;

    nv1->chip      = (int) info->local;
    nv1->vendor    = (nv1->chip == NV1_CHIP_NV1) ? 0x10de : 0x104a;
    nv1->vram_size = (uint32_t) device_get_config_int("memory") << 20;
    nv1_saturn_init(nv1);
    nv1->pci_log   = getenv("BEIGE_NV1_PCI_LOG") != NULL;
    fn             = (nv1->chip == NV1_CHIP_NV1) ? NV1_ROM_3000 : NV1_ROM_2000;

    if (rom_init(&nv1->bios, fn, 0xc0000, NV1_ROM_SIZE, NV1_ROM_SIZE - 1, 0, MEM_MAPPING_EXTERNAL)) {
        free(nv1);
        return NULL;
    }

    video_inform_card(&nv1->svga.timing, &nv1_timing, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    /* The NV1's game port: the chip decodes I/O 201h (and forwards PRMIO
       201h and PDAC GAME_PORT to it); a joystick is set in the usual place. */
    gameport_add(&gameport_201_device);
    svga_init(info, &nv1->svga, nv1, nv1->vram_size, nv1_recalctimings, nv1_vga_in, nv1_vga_out, NULL, NULL);
    nv1->svga.decode_mask = nv1->vram_size - 1;
    nv1->core             = !vgacore_legacy_forced();
    nv1->svga.packed_chain4 = 1; /* nv1_vbe256() */
    if (nv1->core) {
        vgacore_t *c;

        /* Chain 4 is packed: the BIOS shows it through PFB (nv1_vbe256()). */
        vgacore_init(&nv1->svga, VGACORE_NO_IRQ | VGACORE_PACKED_C4);
        c              = (vgacore_t *) nv1->svga.vgacore;
        c->timing_hook = nv1_core_timing;
        c->pointer     = nv1_core_pointer;
        c->card        = nv1;
    }

    mem_mapping_add(&nv1->mmio, 0, 0, nv1_mmio_readb, nv1_mmio_readw, nv1_mmio_readl,
                    nv1_mmio_writeb, nv1_mmio_writew, nv1_mmio_writel, NULL, MEM_MAPPING_EXTERNAL, nv1);
    mem_mapping_disable(&nv1->mmio);
    mem_mapping_add(&nv1->rmwin, 0, 0, nv1_rm_readb, nv1_rm_readw, nv1_rm_readl,
                    nv1_rm_writeb, nv1_rm_writew, nv1_rm_writel, NULL, MEM_MAPPING_EXTERNAL, nv1);
    mem_mapping_disable(&nv1->rmwin);
    mem_mapping_add(&nv1->rombar, 0, 0, nv1_rombar_readb, nv1_rombar_readw, nv1_rombar_readl,
                    NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, nv1);
    mem_mapping_disable(&nv1->rombar);

    pci_add_card(PCI_ADD_NORMAL, nv1_pci_read, nv1_pci_write, nv1, &nv1->pci_slot);
    timer_add(&nv1->alarm_timer, nv1_ptimer_alarm, nv1, 0);
    nv1->svga.vsync_callback = nv1_vsync;

    nv1_reset(nv1);
    nv1_audio_init(nv1);
    nv1_prm_isa_init(nv1);
    /* "Draw 3D on the host GPU" (or NV1_GPU=1): triangles and texels
       batched and drawn by a Vulkan kernel (nv1_gpu.c) */
    if (device_get_config_int("gpu_raster") || (getenv("NV1_GPU") && (*getenv("NV1_GPU") == '1')))
        nv1_batch_init(nv1);

    nv1_debug = nv1;
    debug_cmd_set_device_hook(nv1_debug_hook);

    return nv1;
}

static void
nv1_close(void *priv)
{
    nv1_t *nv1 = priv;

    if (nv1_debug == nv1) {
        debug_cmd_set_device_hook(NULL);
        nv1_debug = NULL;
    }
    io_removehandler(0x3b0, 0x30, nv1_vga_in, NULL, NULL, nv1_vga_out, NULL, NULL, nv1);
    mem_mapping_disable(&nv1->mmio);
    mem_mapping_disable(&nv1->rmwin);
    mem_mapping_disable(&nv1->rombar);
    timer_disable(&nv1->alarm_timer);
    nv1_batch_close(nv1);
    nv1_audio_close(nv1);
    vgacore_close(&nv1->svga);
    svga_close(&nv1->svga);
    rom_free(&nv1->bios);
    free(nv1);
}

static int
nv1_available(void)
{
    return rom_present(NV1_ROM_3000);
}

static int
stg2000_available(void)
{
    return rom_present(NV1_ROM_2000);
}

static const device_config_t nv1_config[] = {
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
        .name           = "saturn_a",
        .description    = "Saturn port A",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = NV1_SAT_PAD,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",              .value = NV1_SAT_NONE   },
            { .description = "Control Pad",       .value = NV1_SAT_PAD    },
            { .description = "3D Control Pad",    .value = NV1_SAT_ANALOG },
            { .description = "Mission Stick",     .value = NV1_SAT_STICK  },
            { .description = "Arcade Racer",      .value = NV1_SAT_RACER  },
            { .description = "Multi-tap",         .value = NV1_SAT_MULTITAP },
            { .description = ""                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_a_joy",
        .description    = "Saturn port A joystick",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Joystick 1", .value = 0 },
            { .description = "Joystick 2", .value = 1 },
            { .description = "Joystick 3", .value = 2 },
            { .description = "Joystick 4", .value = 3 },
            { .description = ""                       }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_a_tap",
        .description    = "Saturn port A multi-tap devices",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = NV1_SAT_PAD,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Control Pad",       .value = NV1_SAT_PAD    },
            { .description = "3D Control Pad",    .value = NV1_SAT_ANALOG },
            { .description = "Mission Stick",     .value = NV1_SAT_STICK  },
            { .description = "Arcade Racer",      .value = NV1_SAT_RACER  },
            { .description = ""                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_b",
        .description    = "Saturn port B",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = NV1_SAT_NONE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",              .value = NV1_SAT_NONE   },
            { .description = "Control Pad",       .value = NV1_SAT_PAD    },
            { .description = "3D Control Pad",    .value = NV1_SAT_ANALOG },
            { .description = "Mission Stick",     .value = NV1_SAT_STICK  },
            { .description = "Arcade Racer",      .value = NV1_SAT_RACER  },
            { .description = "Multi-tap",         .value = NV1_SAT_MULTITAP },
            { .description = ""                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_b_joy",
        .description    = "Saturn port B joystick",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Joystick 1", .value = 0 },
            { .description = "Joystick 2", .value = 1 },
            { .description = "Joystick 3", .value = 2 },
            { .description = "Joystick 4", .value = 3 },
            { .description = ""                       }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_b_tap",
        .description    = "Saturn port B multi-tap devices",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = NV1_SAT_PAD,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Control Pad",       .value = NV1_SAT_PAD    },
            { .description = "3D Control Pad",    .value = NV1_SAT_ANALOG },
            { .description = "Mission Stick",     .value = NV1_SAT_STICK  },
            { .description = "Arcade Racer",      .value = NV1_SAT_RACER  },
            { .description = ""                                           }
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
};

static const device_config_t stg2000_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_a",
        .description    = "Saturn port A",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = NV1_SAT_PAD,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",              .value = NV1_SAT_NONE   },
            { .description = "Control Pad",       .value = NV1_SAT_PAD    },
            { .description = "3D Control Pad",    .value = NV1_SAT_ANALOG },
            { .description = "Mission Stick",     .value = NV1_SAT_STICK  },
            { .description = "Arcade Racer",      .value = NV1_SAT_RACER  },
            { .description = "Multi-tap",         .value = NV1_SAT_MULTITAP },
            { .description = ""                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_a_joy",
        .description    = "Saturn port A joystick",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Joystick 1", .value = 0 },
            { .description = "Joystick 2", .value = 1 },
            { .description = "Joystick 3", .value = 2 },
            { .description = "Joystick 4", .value = 3 },
            { .description = ""                       }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_a_tap",
        .description    = "Saturn port A multi-tap devices",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = NV1_SAT_PAD,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Control Pad",       .value = NV1_SAT_PAD    },
            { .description = "3D Control Pad",    .value = NV1_SAT_ANALOG },
            { .description = "Mission Stick",     .value = NV1_SAT_STICK  },
            { .description = "Arcade Racer",      .value = NV1_SAT_RACER  },
            { .description = ""                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_b",
        .description    = "Saturn port B",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = NV1_SAT_NONE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",              .value = NV1_SAT_NONE   },
            { .description = "Control Pad",       .value = NV1_SAT_PAD    },
            { .description = "3D Control Pad",    .value = NV1_SAT_ANALOG },
            { .description = "Mission Stick",     .value = NV1_SAT_STICK  },
            { .description = "Arcade Racer",      .value = NV1_SAT_RACER  },
            { .description = "Multi-tap",         .value = NV1_SAT_MULTITAP },
            { .description = ""                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_b_joy",
        .description    = "Saturn port B joystick",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Joystick 1", .value = 0 },
            { .description = "Joystick 2", .value = 1 },
            { .description = "Joystick 3", .value = 2 },
            { .description = "Joystick 4", .value = 3 },
            { .description = ""                       }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "saturn_b_tap",
        .description    = "Saturn port B multi-tap devices",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = NV1_SAT_PAD,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Control Pad",       .value = NV1_SAT_PAD    },
            { .description = "3D Control Pad",    .value = NV1_SAT_ANALOG },
            { .description = "Mission Stick",     .value = NV1_SAT_STICK  },
            { .description = "Arcade Racer",      .value = NV1_SAT_RACER  },
            { .description = ""                                           }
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
};

const device_t nv1_device_pci = {
    .name          = "NVIDIA NV1 (Diamond Edge 3D 3400)",
    .internal_name = "nv1",
    .flags         = DEVICE_PCI | DEVICE_AUDIO_IN, /* Beige: PAUDIO records the host input */
    .local         = NV1_CHIP_NV1,
    .init          = nv1_init,
    .close         = nv1_close,
    .reset         = nv1_reset,
    .available     = nv1_available,
    .speed_changed = nv1_speed_changed,
    .force_redraw  = nv1_redraw,
    .config        = nv1_config
};

const device_t stg2000_device_pci = {
    .name          = "SGS-Thomson STG2000 (Diamond Edge 3D 2200)",
    .internal_name = "stg2000",
    .flags         = DEVICE_PCI | DEVICE_AUDIO_IN, /* Beige: PAUDIO records the host input */
    .local         = NV1_CHIP_STG2000,
    .init          = nv1_init,
    .close         = nv1_close,
    .reset         = nv1_reset,
    .available     = stg2000_available,
    .speed_changed = nv1_speed_changed,
    .force_redraw  = nv1_redraw,
    .config        = stg2000_config
};
