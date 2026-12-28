/*
 * Beige    An emulator of x86-based PCs.
 *
 *          NVIDIA RIVA 128 / 128 ZX on the data-book VGA core
 *          (vid_vga_core.c): the card's extended CRTC registers, its
 *          scan-out of the frame buffer, cursor and overlay through the
 *          core's hooks. The old core's path is nv3_recalc_timings(),
 *          nv3_svga_read/write() and nv3_draw_cursor() in nv3_core.c,
 *          chosen at init (nv3->core).
 *
 *          The rules are in Reports\VGA core - NVIDIA data-book rules
 *          2026-12-22.md: the RIVA 128 datasheet's CRTC extension
 *          registers and Linux's rivafb (riva_hw.c).
 *
 * Authors: Marcos Alves (Beige)
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/plat_unused.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/nv/vid_nv.h>
#include <beige/nv/vid_nv3.h>

#define CORE3() ((vgacore_t *) nv3->nvbase.svga.vgacore)

/* ------------------------------------------------------------------ */
/* Timing.                                                             */
/* ------------------------------------------------------------------ */
/* The dot clock: clock selects 2 and 3 are the PRAMDAC's VPLL, 0 and 1
   the VGA's two. */
static double
nv3_core_clock(UNUSED(svga_t *svga), int sel)
{
    if (sel & 2) {
        nv3_pramdac_set_pixel_clock();
        nv3_pramdac_set_core_clock();
        if (nv3->nvbase.pixel_clock_frequency > 0.0)
            return nv3->nvbase.pixel_clock_frequency;
    }
    return (sel & 1) ? 28322000.0 : 25175000.0;
}

/* The start address: CR19 4:0 are its bits 20:16 (in dwords). In the
   extended formats it is a byte address of the frame buffer. */
static void
nv3_core_start(void)
{
    svga_t        *svga = &nv3->nvbase.svga;
    vgacore_t     *c    = CORE3();
    const uint8_t *cr   = svga->crtc;
    uint32_t       hi   = (uint32_t) (cr[NV3_CRTC_REGISTER_RPC0] & 0x1f) << 16;

    c->ext.start_hi = hi;
    if (c->ext.fb)
        c->ext.fb_start = (hi | ((uint32_t) cr[0x0c] << 8) | cr[0x0d]) << 2;
}

/* The CRTC's extensions (CR19, CR1A, CR25, CR28, CR2D) and the frame
   buffer of the extended formats. */
static void
nv3_core_timing(svga_t *svga)
{
    vgacore_t     *c      = (vgacore_t *) svga->vgacore;
    const uint8_t *cr     = svga->crtc;
    const uint8_t  format = cr[NV3_CRTC_REGISTER_PIXELMODE] & 0x03;
    const uint8_t  lsr    = cr[NV3_CRTC_REGISTER_FORMAT];
    const uint8_t  heb    = cr[NV3_CRTC_REGISTER_HEB];
    const int      vmul   = (cr[0x17] & 0x04) ? 2 : 1;
    const uint32_t gc     = nv3->pramdac.general_control;

    /* CR25: bit 10 of the vertical values. */
    if (lsr & 0x01)
        c->vtotal += 0x400 * vmul;
    if (lsr & 0x02)
        c->vdispend += 0x400 * vmul;
    if (lsr & 0x04)
        c->vsync_start += 0x400 * vmul;
    if (lsr & 0x08)
        c->vblank_start += 0x400 * vmul;
    /* CR2D: bit 8 of the horizontal values. */
    if (heb & 0x01)
        c->htotal += 0x100;
    if (heb & 0x02)
        c->hdispend += 0x100;
    if (heb & 0x04)
        c->hblank_start += 0x100;
    if (heb & 0x08)
        c->hsync_start += 0x100;
    /* CR1A bit 2 clear: CR25 bit 4 is bit 6 of the horizontal blank end. */
    if (!(cr[NV3_CRTC_REGISTER_RPC1] & 0x04)) {
        c->hblank_end      = (c->hblank_end & 0x3f) | ((lsr & 0x10) << 2);
        c->hblank_end_mask = 0x7f;
    }
    /* The offset: CR19 7:5 bits 10:8, CR25 bit 5 bit 11. */
    c->ext.row_hi = ((uint32_t) (cr[NV3_CRTC_REGISTER_RPC0] & 0xe0) << 3) | ((lsr & 0x20) ? 0x800 : 0);

    /* Line compare has no bit 10: the drivers' "no split" 3FFh would cut a
       screen taller than 1024 lines. */
    if ((c->line_compare >= 0x3ff * vmul) && (c->vdispend > 0x400))
        c->line_compare = 0x7fffffff;

    /* CR1A bits 7/6: the syncs off (DPMS). */
    svga->dpms = !!(cr[NV3_CRTC_REGISTER_RPC1] & 0xc0);

    /* The extended formats scan out linearly: chain 4 packed. */
    c->ext.packed = (format != NV3_CRTC_REGISTER_PIXELMODE_VGA);

    if (format != NV3_CRTC_REGISTER_PIXELMODE_VGA) {
        int bpp;

        switch (format) {
            case NV3_CRTC_REGISTER_PIXELMODE_8BPP:
                bpp = 8;
                break;
            case NV3_CRTC_REGISTER_PIXELMODE_16BPP:
                /* X1R5G5B5; the PRAMDAC's alternate mode selects R5G6B5 */
                bpp = ((gc >> NV3_PRAMDAC_GENERAL_CONTROL_565_MODE) & 1) ? 16 : 15;
                break;
            default:
                bpp = 32;
                break;
        }
        c->ext.fb          = 1;
        c->ext.fb_step     = ((uint32_t) cr[0x13] | c->ext.row_hi) << 3;
        c->ext.fb_split    = 1; /* the VGA CRTC's own line compare */
        c->ext.pix8        = 3;
        c->ext.hicolor     = (bpp > 8) ? bpp : 0;
        /* Direct colour goes through the CLUT as a gamma ramp unless
           GENERAL_CONTROL IDC_MODE selects index; each field indexes it
           widened to 8 bits by repeating its top bits (a field of all ones
           reads entry 255), as the old code's svga_conv_16to32 does. */
        c->ext.hicolor_lut = ((bpp > 8) && !((gc >> NV3_PRAMDAC_GENERAL_CONTROL_IDC_MODE) & 1)) ? 2 : 0;
        c->dots            = 8;
        /* The BIOS's extended modes start blanking at the last displayed
           character (CR02 = CR01); the old code showed the whole display. */
        c->ext.spare_disp  = 1;
        svga->bpp          = bpp;
        /* 320 pixels wide on 400 lines: each pixel shown twice, as the old
           code does; the line keeps its time. */
        if (!disable_doubling && (c->hdispend == 40) && (c->vdispend >= 400) && (c->dot_div == 1)) {
            c->dot_div   = 2;
            c->dot_clock *= 2.0;
            svga->clock /= 2.0;
        }
    } else {
        svga->bpp         = 8;
        c->ext.spare_disp = 1;
        /* CR1A bit 0: the CRTC wraps at 256 KB. */
        if (cr[NV3_CRTC_REGISTER_RPC1] & 0x01)
            c->ext.ma_mask = 0xffff;
    }
    nv3_core_start();
}

/* ------------------------------------------------------------------ */
/* Cursor and overlay.                                                 */
/* ------------------------------------------------------------------ */
static void
nv3_core_new_frame(int frame)
{
    svga_t *svga   = &nv3->nvbase.svga;
    int     format = svga->crtc[NV3_CRTC_REGISTER_PIXELMODE] & 0x03;

    nv3->shown.frame   = frame;
    nv3->shown.ena     = (svga->crtc[NV3_CRTC_REGISTER_CURSOR_ADDR1] & 0x01) && (format != NV3_CRTC_REGISTER_PIXELMODE_VGA);
    nv3->shown.x       = ((int32_t) nv3->pramdac.cursor_start.x ^ 0x800) - 0x800;
    nv3->shown.y       = ((int32_t) nv3->pramdac.cursor_start.y ^ 0x800) - 0x800;
    nv3->shown.addr    = ((svga->crtc[NV3_CRTC_REGISTER_CURSOR_ADDR0] & 0x7f) << 16)
                       | ((svga->crtc[NV3_CRTC_REGISTER_CURSOR_ADDR1] & 0xf8) << 8);
    nv3->shown.ovl_ena = svga->overlay.ena;
    nv3->shown.ovl_x   = svga->overlay.x;
    nv3->shown.ovl_y   = svga->overlay.y;
    nv3->shown.ovl_w   = svga->overlay.cur_xsize;
    nv3->shown.ovl_h   = svga->overlay.cur_ysize;
}

/* Row r of the 32x32 A1R5G5B5 cursor over the line: a set alpha bit
   replaces the screen pixel, a clear one XORs it (0 = transparent). */
static void
nv3_core_cursor(uint32_t *buf, int r, int w)
{
    uint32_t addr = nv3->shown.addr + (uint32_t) r * NV3_PRAMDAC_CURSOR_SIZE_X * 2;

    for (int x = 0; x < NV3_PRAMDAC_CURSOR_SIZE_X; x++, addr += 2) {
        int      px    = nv3->shown.x + x;
        uint16_t pixel;
        uint32_t rgb;

        if ((px < 0) || (px >= w))
            continue;
        pixel = nv3_ramin_read16(addr, nv3);
        rgb   = ((pixel & 0x7C00) << 9) | ((pixel & 0x7000) << 4)
              | ((pixel & 0x03E0) << 6) | ((pixel & 0x0380) << 1)
              | ((pixel & 0x001F) << 3) | ((pixel & 0x001C) >> 2);
        if (pixel & 0x8000)
            buf[px] = rgb;
        else
            buf[px] ^= rgb;
    }
}

/* The colour of displayed dot d of the line, as the core drew it. */
static uint32_t *
nv3_core_dot(svga_t *svga, int d)
{
    vgacore_t *c   = (vgacore_t *) svga->vgacore;
    int        dpc = c->dots * c->dot_div;

    return vgacore_char_cell(svga, d / dpc) + (d % dpc);
}

/* Did the CPU or an engine change the bytes this line shows? (The engines
   write VRAM without the core's write path: they mark changedvram.) */
static int
nv3_core_changed(svga_t *svga)
{
    vgacore_t *c = (vgacore_t *) svga->vgacore;
    uint32_t   lo, hi, bytes;

    if (svga->fullchange)
        return 1;
    bytes = c->ext.fb ? (uint32_t) ((svga->bpp + 7) >> 3) : 1;
    lo    = c->ext.fb ? (c->ma_row << 2) | c->line_pan : (c->ma_row << 2);
    hi    = lo + (uint32_t) c->hdispend * 8 * bytes;
    for (uint32_t p = lo >> 12; p <= (hi >> 12); p++)
        if (svga->changedvram[p & (svga->vram_mask >> 12)])
            return 1;
    return 0;
}

static int
nv3_core_pointer(svga_t *svga, int line, int draw)
{
    static uint32_t buf[VGACORE_LINE_MAX];
    vgacore_t      *c = (vgacore_t *) svga->vgacore;
    int             w = c->act_w;
    int             cursor, video, r;

    if (nv3->shown.frame != (int) c->frame)
        nv3_core_new_frame((int) c->frame);

    r      = line - nv3->shown.y;
    cursor = nv3->shown.ena && (r >= 0) && (r < NV3_PRAMDAC_CURSOR_SIZE_Y);
    video  = nv3->shown.ovl_ena && c->ext.fb && (line >= nv3->shown.ovl_y)
          && (line < nv3->shown.ovl_y + nv3->shown.ovl_h);

    if (draw && (cursor || video) && (w > 0) && (w <= VGACORE_LINE_MAX)) {
        for (int x = 0; x < w; x++)
            buf[x] = *nv3_core_dot(svga, x);
        if (video) {
            nv3_ovl_line_t l;

            l.p     = buf;
            l.sy    = line;
            l.ox    = nv3->shown.ovl_x;
            l.oy    = nv3->shown.ovl_y;
            l.w     = nv3->shown.ovl_w;
            l.hdisp = w;
            l.bpp   = svga->bpp;
            l.fb    = (c->ma_row << 2) | c->line_pan;
            nv3_pvideo_line(&l);
        }
        if (cursor)
            nv3_core_cursor(buf, r, w);
        for (int x = 0; x < w; x++)
            *nv3_core_dot(svga, x) = buf[x] & 0xffffff;
    }
    return cursor || video || nv3_core_changed(svga);
}

/* The frame's end of the engines' change marks, as the old code's. */
static void
nv3_core_vsync(svga_t *svga)
{
    for (uint32_t p = 0; p <= (svga->vram_mask >> 12); p++)
        if (svga->changedvram[p])
            svga->changedvram[p]--;
    if (svga->fullchange)
        svga->fullchange--;
}

/* What the frame being shown scans out (the 3D engine's vblank wait). */
void
nv3_core_scan(uint32_t *lo, uint32_t *pitch, int *lines)
{
    const vgacore_t *c = CORE3();

    *lo    = c->ext.fb ? c->fb_latch : (c->start_latch << 2);
    *pitch = c->ext.fb_step ? c->ext.fb_step : (uint32_t) c->hdispend * 8 * ((nv3->nvbase.svga.bpp + 7) >> 3);
    *lines = c->vdispend;
}

/* The DAC checksum on the core: the raster from the end of horizontal
   blank to its start, the border included (nv3_pramdac_checksum_frame()
   gives the rules). */
void
nv3_core_checksum_geometry(int *width, int *left, int *height, int *top, int *step, int *hdisp, int *dispend)
{
    const vgacore_t *c = CORE3();

    *width   = c->out_w * c->out_rep;
    *left    = c->act_x * c->out_rep;
    *height  = c->out_h;
    *top     = c->act_y;
    *step    = c->dot_div * c->out_rep;
    *hdisp   = c->act_w * c->out_rep;
    *dispend = c->act_h;
}

/* CR34/CR35: the line the beam is on. */
static int
nv3_core_raster(void)
{
    int vc;

    vgacore_beam(&nv3->nvbase.svga, NULL, &vc);
    return vc;
}

/* ------------------------------------------------------------------ */
/* Ports.                                                              */
/* ------------------------------------------------------------------ */
uint8_t
nv3_core_in(uint16_t addr)
{
    svga_t  *svga = &nv3->nvbase.svga;
    uint8_t  idx  = nv3->cr_idx;
    uint16_t a    = addr;

    /* the card swaps 3Bx and 3Dx with the colour/mono bit (the old
       path's rule); the core gets the port as it came */
    if ((((a & 0xfff0) == 0x3d0) || ((a & 0xfff0) == 0x3b0)) && (a < 0x3de) && !(svga->miscout & 1))
        a ^= 0x60;

    switch (a) {
        case NV3_CRTC_REGISTER_INDEX:
            return idx;
        case NV3_CRTC_REGISTER_WTF:
            return 0x08;
        case NV3_CRTC_REGISTER_CURRENT:
            switch (idx) {
                case NV3_CRTC_REGISTER_RL0:
                    return nv3_core_raster() & 0xff;
                case NV3_CRTC_REGISTER_RL1:
                    return (nv3_core_raster() >> 8) & 0x07;
                case NV3_CRTC_REGISTER_I2C:
                    return (i2c_gpio_get_sda(nv3->nvbase.i2c) << 3) | (i2c_gpio_get_scl(nv3->nvbase.i2c) << 2);
                default:
                    if (idx <= 0x18)
                        return vgacore_in(addr, svga);
                    return svga->crtc[idx];
            }
        default:
            return vgacore_in(addr, svga);
    }
}

void
nv3_core_out(uint16_t addr, uint8_t val)
{
    svga_t  *svga = &nv3->nvbase.svga;
    uint8_t  idx  = nv3->cr_idx;
    uint16_t a    = addr;
    uint8_t  old;

    if ((((a & 0xfff0) == 0x3d0) || ((a & 0xfff0) == 0x3b0)) && (a < 0x3de) && !(svga->miscout & 1))
        a ^= 0x60;

    switch (a) {
        case NV3_CRTC_REGISTER_INDEX:
            vgacore_out(addr, val, svga);
            nv3->cr_idx = val; /* all eight bits: CR19 and up are the card's */
            return;
        case NV3_CRTC_REGISTER_CURRENT:
            old = svga->crtc[idx];
            if (idx <= 0x18) {
                vgacore_out(addr, val, svga);
                if (((idx == 0x0c) || (idx == 0x0d)) && (svga->crtc[idx] != old)) {
                    /* a page flip: what the 3D engine has queued goes to the
                       GPU now, rather than at the vertical blank */
                    nv3_d3d_flush();
                    nv3_core_start();
                }
                return;
            }
            if (old != val)
                vgacore_catch_up(svga);
            svga->crtc[idx] = val;
            switch (idx) {
                case NV3_CRTC_REGISTER_READ_BANK:
                    nv3->nvbase.cio_read_bank = val;
                    svga->read_bank           = nv3->nvbase.cio_read_bank << 15;
                    vgacore_path_changed(svga);
                    break;
                case NV3_CRTC_REGISTER_WRITE_BANK:
                    nv3->nvbase.cio_write_bank = val;
                    svga->write_bank           = nv3->nvbase.cio_write_bank << 15;
                    vgacore_path_changed(svga);
                    break;
                case NV3_CRTC_REGISTER_RMA:
                    nv3->pbus.rma.mode = val & NV3_CRTC_REGISTER_RMA_MODE_MAX;
                    break;
                case NV3_CRTC_REGISTER_I2C_GPIO:
                    i2c_gpio_set(nv3->nvbase.i2c, !!(val & 0x20), !!(val & 0x10));
                    break;
                default:
                    break;
            }
            if (old != val) {
                if (idx == NV3_CRTC_REGISTER_RPC0)
                    nv3_d3d_flush();
                svga_recalctimings(svga);
            }
            return;
        case 0x3c5:
            /* A synchronous sequencer reset (every mode set) restarts the
               blink count, as nv3_svga_write() does for the old core:
               NVIDIA's manufacturing test checksums its text modes with the
               cursor in its off half. */
            if (((svga->seqaddr & 0x0f) == 0) && !(val & 0x02)) {
                vgacore_t *c = CORE3();

                c->frame           = (c->frame | 0x1f) + 1;
                c->cursor_blink_on = 1;
                c->attr_blink_on   = 1;
            }
            vgacore_out(addr, val, svga);
            return;
        default:
            vgacore_out(addr, val, svga);
            return;
    }
}

/* ------------------------------------------------------------------ */
/* Init.                                                               */
/* ------------------------------------------------------------------ */
void
nv3_core_init(void)
{
    svga_t    *svga = &nv3->nvbase.svga;
    vgacore_t *c;

    vgacore_init(svga, VGACORE_NO_IRQ);
    c                    = (vgacore_t *) svga->vgacore;
    c->clock_hz          = nv3_core_clock;
    c->timing_hook       = nv3_core_timing;
    c->pointer           = nv3_core_pointer;
    c->card              = nv3;
    nv3->shown.frame     = -1;
    svga->vsync_callback = nv3_core_vsync;
    svga_recalctimings(svga);
}
