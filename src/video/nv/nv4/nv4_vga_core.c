/*
 * Beige    An emulator of x86-based PCs.
 *
 *          NVIDIA RIVA TNT / TNT2 / Vanta / GeForce 256 on the data-book
 *          VGA core (vid_vga_core.c): the card's extended CRTC registers,
 *          its scan-out of the frame buffer, cursor and overlay through the
 *          core's hooks. The old core's path is in nv4_vga.c and
 *          nv4_pcrtc.c, chosen at init (nv4->core).
 *
 *          The CRTC extension registers are as the XFree86 nv driver
 *          programs them.
 *
 * Authors: Marcos Alves (Beige)
 *
 *          Copyright 2026 Marcos Alves.
 */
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
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/nv/vid_nv4.h>

#define CORE(nv4) ((vgacore_t *) (nv4)->svga.vgacore)

/* ------------------------------------------------------------------ */
/* Timing.                                                             */
/* ------------------------------------------------------------------ */
/* The dot clock: the VPLL once it is programmed, else the VGA's two. */
static double
nv4_core_clock(svga_t *svga, int sel)
{
    const nv4_t *nv4 = (const nv4_t *) svga->priv;

    if (nv4->vclk_hz > 0.0)
        return nv4->vclk_hz;
    return (sel & 1) ? 28322000.0 : 25175000.0;
}

/* The CRTC's extensions (CR19, CR1A, CR1C, CR25, CR28, CR2D, CR39) and
   the frame buffer of the extended formats. */
static void
nv4_core_timing(svga_t *svga)
{
    nv4_t         *nv4    = (nv4_t *) svga->priv;
    vgacore_t     *c      = (vgacore_t *) svga->vgacore;
    const uint8_t *cr     = svga->crtc;
    const uint8_t  format = cr[NV4_CR_PIXEL] & 0x03;
    const uint8_t  lsr    = cr[NV4_CR_LSR];
    const uint8_t  heb    = cr[NV4_CR_HEB];
    const int      vmul   = (cr[0x17] & 0x04) ? 2 : 1;
    const uint32_t vga_s  = ((uint32_t) cr[0x0c] << 8) | cr[0x0d];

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
    if (!(cr[NV4_CR_RPC1] & 0x04)) {
        c->hblank_end      = (c->hblank_end & 0x3f) | ((lsr & 0x10) << 2);
        c->hblank_end_mask = 0x7f;
    }
    /* The offset: CR19 7:5 bits 10:8, CR25 bit 5 bit 11. */
    c->ext.row_hi = ((uint32_t) (cr[NV4_CR_RPC0] & 0xe0) << 3) | ((lsr & 0x20) ? 0x800 : 0);

    /* Line compare has no bit 10: the drivers' "no split" 3FFh would cut a
       screen taller than 1024 lines. */
    if ((c->line_compare >= 0x3ff * vmul) && (c->vdispend > 0x400))
        c->line_compare = 0x7fffffff;
    /* CR1A bit 2 clear (large screen) turns line compare off. */
    if (!(cr[NV4_CR_RPC1] & 0x04))
        c->line_compare = 0x7fffffff;

    /* CR39 is the half-line point of an interlaced frame, FFh none; the
       vertical registers count a field's lines. */
    c->ext.ilace = (cr[NV4_CR_ILACE] != 0xff);

    /* CR1A bits 7/6: the syncs off (DPMS). */
    svga->dpms = !!(cr[NV4_CR_RPC1] & 0xc0);

    /* CR1C bit 2, or any extended format: chain 4 packed, byte for byte. */
    c->ext.packed = !!(cr[NV4_CR_ENH] & 0x04) || format;

    if (format) {
        int bpp;

        switch (format) {
            case 1:
                bpp = 8;
                break;
            case 2:
                bpp = (nv4->general_control & NV4_PRAMDAC_GC_ALT_MODE) ? 16 : 15;
                break;
            default:
                bpp = 32;
                break;
        }
        /* The frame buffer from the PCRTC start, the attribute controller
           out of the path; direct colour through the palette as a gamma
           ramp, which each 5/6-bit field indexes widened to 8 bits by
           repeating its top bits (a field of all ones reads entry 255), as
           on the NV3. */
        c->ext.fb          = 1;
        c->ext.fb_start    = nv4->pcrtc_start;
        c->ext.fb_step     = ((uint32_t) cr[0x13] | c->ext.row_hi) << 3;
        c->ext.fb_split    = 1; /* the VGA CRTC's own line compare */
        c->ext.pix8        = 3;
        c->ext.hicolor     = (bpp > 8) ? bpp : 0;
        c->ext.hicolor_lut = (bpp > 8) ? 2 : 0;
        c->dots            = 8;
        /* The BIOSes' extended modes start blanking at the last displayed
           character (CR02 = CR01: 101h, 111h...); the old code showed the
           whole display, as the drivers' monitors do. So does the core. */
        c->ext.spare_disp  = 1;
        svga->bpp          = bpp;
        /* 320 pixels wide on 400 lines (10Fh, 10Eh...): each pixel shown
           twice, as the old code does for the picture's shape; the line
           keeps its time. */
        if (!disable_doubling && (c->hdispend == 40) && (c->vdispend >= 400) && (c->dot_div == 1)) {
            c->dot_div   = 2;
            c->dot_clock *= 2.0;
            svga->clock /= 2.0;
        }
    } else {
        svga->bpp = 8;
        /* The planar extended modes (102h, 104h, 106h) do the same; the
           standard modes blank past their display, so it changes nothing
           there. */
        c->ext.spare_disp = 1;
        /* The start is the latch PCRTC_START and the CRTC start registers
           share: what it holds past (or apart from) CR0C/CR0D. */
        c->ext.start_add = (nv4->pcrtc_start >> 2) - vga_s;
        /* CR1A bit 0: the CRTC wraps at 256 KB. */
        if (cr[NV4_CR_RPC1] & 0x01)
            c->ext.ma_mask = c->ext.packed ? 0x3ffff : 0xffff;
    }
}

/* ------------------------------------------------------------------ */
/* Cursor and overlay.                                                 */
/* ------------------------------------------------------------------ */
static void
nv4_core_new_frame(nv4_t *nv4, int frame)
{
    svga_t  *svga   = &nv4->svga;
    uint32_t cfg    = nv4->pcrtc_nv10[(NV10_PCRTC_CURSOR_CONFIG - 0x600800) >> 2];
    int      format = svga->crtc[NV4_CR_PIXEL] & 0x03;

    nv4->shown.frame = frame;
    nv4->shown.ena   = (svga->crtc[NV4_CR_HCUR_ADDR1] & 0x01) && format;
    nv4->shown.x     = svga->hwcursor.x;
    nv4->shown.y     = svga->hwcursor.y;
    nv4->shown.size  = nv4_cursor_size(nv4);
    nv4->shown.bpp   = nv4_cursor_bpp(nv4);
    nv4->shown.in_fb = !!(svga->crtc[NV4_CR_HCUR_ADDR0] & 0x80);
    nv4->shown.blend = 0;
    nv4->shown.addr  = ((uint32_t) svga->crtc[NV4_CR_HCUR_ADDR2] << 24)
                    | ((svga->crtc[NV4_CR_HCUR_ADDR0] & 0x7f) << 17)
                    | ((svga->crtc[NV4_CR_HCUR_ADDR1] & 0xfc) << 9);
    if ((nv4->chip == NV4_CHIP_NV10) && cfg) {
        nv4->shown.addr  = nv4->pcrtc_nv10[(NV10_PCRTC_CURSOR - 0x600800) >> 2];
        nv4->shown.in_fb = !!(cfg & (1u << 8));
        nv4->shown.blend = !!(cfg & (1u << 28));
    }
    nv4->shown.ovl_ena = svga->overlay.ena;
    nv4->shown.ovl_x   = svga->overlay.x;
    nv4->shown.ovl_y   = svga->overlay.y;
    nv4->shown.ovl_w   = svga->overlay.cur_xsize;
    nv4->shown.ovl_h   = svga->overlay.cur_ysize;
}

/* Row r of the cursor over the line: A1R5G5B5 (a set alpha bit replaces
   the screen, a clear one XORs it), or the NV10's A8R8G8B8 (blended with
   CURSOR_CONFIG bit 28, else opaque replaces, transparent XORs). */
static void
nv4_core_cursor(nv4_t *nv4, uint32_t *buf, int r, int w)
{
    svga_t  *svga = &nv4->svga;
    int      size = nv4->shown.size;
    uint32_t addr = nv4->shown.addr + (uint32_t) (r * size * nv4->shown.bpp);

    for (int x = 0; x < size; x++) {
        int      px = nv4->shown.x + x;
        uint32_t rgb;

        if (nv4->shown.bpp == 4) {
            uint32_t pixel = nv4->shown.in_fb ? *(uint32_t *) &svga->vram[(addr + 4 * x) & nv4->vram_mask & ~3]
                                              : nv4_ramin_read32(nv4, addr + 4 * x);
            uint32_t a     = pixel >> 24;

            if ((px < 0) || (px >= w))
                continue;
            if (nv4->shown.blend) {
                uint32_t d  = buf[px];
                uint32_t rr = (((pixel >> 16) & 0xff) * a + ((d >> 16) & 0xff) * (255 - a)) / 255;
                uint32_t g  = (((pixel >> 8) & 0xff) * a + ((d >> 8) & 0xff) * (255 - a)) / 255;
                uint32_t b  = ((pixel & 0xff) * a + (d & 0xff) * (255 - a)) / 255;

                buf[px] = (rr << 16) | (g << 8) | b;
            } else if (a)
                buf[px] = pixel & 0xffffff;
            else
                buf[px] ^= pixel & 0xffffff;
        } else {
            uint16_t pixel = nv4->shown.in_fb ? *(uint16_t *) &svga->vram[(addr + 2 * x) & nv4->vram_mask & ~1]
                                              : nv4_ramin_read16(nv4, addr + 2 * x);

            if ((px < 0) || (px >= w))
                continue;
            rgb = ((pixel & 0x7c00) << 9) | ((pixel & 0x7000) << 4)
                | ((pixel & 0x03e0) << 6) | ((pixel & 0x0380) << 1)
                | ((pixel & 0x001f) << 3) | ((pixel & 0x001c) >> 2);
            if (pixel & 0x8000)
                buf[px] = rgb;
            else
                buf[px] ^= rgb;
        }
    }
}

/* Dot d of the display line, or NULL. */
static uint32_t *
nv4_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* Did the engines or the linear framebuffer (which mark changedvram, as
   for the old core) write the bytes of this frame buffer line? */
static int
nv4_core_changed(nv4_t *nv4, int line)
{
    svga_t          *svga = &nv4->svga;
    const vgacore_t *c    = (const vgacore_t *) svga->vgacore;
    uint32_t         lo;
    uint32_t         hi;

    if (svga->fullchange)
        return 1;
    if (!c->ext.fb)
        return 0;
    (void) line; /* the core's line under way: its address counter holds where it starts (line compare included) */
    lo = ((uint32_t) c->ma_row << 2) | (uint32_t) c->line_pan;
    hi = lo + (uint32_t) c->hdispend * 8 * ((svga->bpp + 7) >> 3);
    for (uint32_t pg = lo >> 12; pg <= (hi >> 12); pg++) {
        if (svga->changedvram[pg & (svga->vram_mask >> 12)])
            return 1;
    }
    return 0;
}

/* The core's pointer hook: the overlay and then the cursor over the
   finished line, as the old core draws them after the graphics. */
static int
nv4_core_pointer(svga_t *svga, int line, int draw)
{
    static uint32_t  buf[VGACORE_LINE_MAX];
    nv4_t           *nv4 = (nv4_t *) svga->priv;
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    int              r;
    int              cursor;
    int              video;

    if (nv4->shown.frame != c->frame)
        nv4_core_new_frame(nv4, c->frame);
    r      = line - nv4->shown.y;
    cursor = nv4->shown.ena && (r >= 0) && (r < nv4->shown.size);
    video  = nv4->shown.ovl_ena && c->ext.fb && (line >= nv4->shown.ovl_y) && (line < nv4->shown.ovl_y + nv4->shown.ovl_h);
    if (draw && (cursor || video)) {
        int w = c->hdispend * c->dots * c->dot_div;

        if (w > VGACORE_LINE_MAX)
            w = VGACORE_LINE_MAX;
        for (int x = 0; x < w; x++) {
            const uint32_t *o = nv4_core_dot(svga, x);

            buf[x] = o ? *o : 0;
        }
        if (video) {
            nv4_ovl_line_t l;

            l.p     = buf;
            l.sy    = line;
            l.ox    = nv4->shown.ovl_x;
            l.oy    = nv4->shown.ovl_y;
            l.w     = nv4->shown.ovl_w;
            l.hdisp = w;
            l.bpp   = svga->bpp;
            l.fb    = ((uint32_t) c->ma_row << 2) | (uint32_t) c->line_pan;
            nv4_pvideo_line(nv4, &l);
        }
        if (cursor)
            nv4_core_cursor(nv4, buf, r, w);
        for (int x = 0; x < w; x++) {
            uint32_t *o = nv4_core_dot(svga, x);

            if (o)
                *o = buf[x] & 0xffffff;
        }
    }
    return cursor || video || nv4_core_changed(nv4, line);
}

/* Vertical sync: the marks of memory the core did not write itself age
   by a frame, as the old core's do. */
static void
nv4_core_vsync(svga_t *svga)
{
    for (uint32_t pg = 0; pg <= (svga->vram_mask >> 12); pg++) {
        if (svga->changedvram[pg])
            svga->changedvram[pg]--;
    }
    if (svga->fullchange)
        svga->fullchange--;
}

/* ------------------------------------------------------------------ */
/* What the rest of the card asks of the display.                     */
/* ------------------------------------------------------------------ */
void
nv4_core_redraw(nv4_t *nv4)
{
    vgacore_invalidate(&nv4->svga);
}

/* The frame's bytes: where it starts, its pitch and lines. */
void
nv4_core_scan(nv4_t *nv4, uint32_t *lo, uint32_t *pitch, int *lines)
{
    const vgacore_t *c = CORE(nv4);

    *lo    = c->ext.fb ? c->fb_latch : (c->start_latch << 2);
    *pitch = c->ext.fb_step ? c->ext.fb_step : (uint32_t) c->hdispend * 8 * ((nv4->svga.bpp + 7) >> 3);
    *lines = c->vdispend;
}

/* A start address that takes effect at once (PCRTC_CONFIG bit 0 clear):
   the lines left of this frame come from the new buffer. */
void
nv4_core_flip(nv4_t *nv4, uint32_t start)
{
    vgacore_t *c = CORE(nv4);

    vgacore_catch_up(&nv4->svga);
    if (c->ext.fb) {
        c->fb_latch     = start;
        c->ext.fb_start = start;
    }
    vgacore_invalidate(&nv4->svga);
}

/* PCRTC_RASTER and CR34/CR35: the line the beam is on, and the vertical
   retrace. */
int
nv4_core_raster(nv4_t *nv4, int *vretrace)
{
    int vc;

    vgacore_beam(&nv4->svga, NULL, &vc);
    if (vretrace)
        *vretrace = vgacore_vretrace(&nv4->svga);
    return vc;
}

/* ------------------------------------------------------------------ */
/* Ports.                                                              */
/* ------------------------------------------------------------------ */
uint8_t
nv4_core_in(nv4_t *nv4, uint16_t addr)
{
    svga_t  *svga = &nv4->svga;
    uint16_t a    = addr;
    uint8_t  idx;

    if (((a & 0xfff0) == 0x3d0 || (a & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        a ^= 0x60;

    switch (a) {
        case 0x3d4:
            return nv4->cr_idx;
        case 0x3d5:
            idx = nv4->cr_idx;
            if (idx == NV4_CR_LOCK)
                return nv4->cr_lock;
            if (idx >= NV4_CR_RPC0) {
                if (!nv4->cr_lock)
                    return 0x00;
                switch (idx) {
                    case NV4_CR_RPC1:
                        return svga->crtc[idx] | 0x28; /* bits 5 and 3 read as one */
                    case NV4_CR_FAB_ID:
                        return 0x00;
                    case NV4_CR_CHIP_ID:
                        return nv4->board->revision;
                    case NV4_CR_RL0:
                        return nv4_core_raster(nv4, NULL) & 0xff;
                    case NV4_CR_RL1:
                        return (nv4_core_raster(nv4, NULL) >> 8) & 0x07;
                    case NV4_CR_RMA:
                        return nv4->rma_mode;
                    case NV4_CR_DDC_STATUS:
                        return (i2c_gpio_get_sda(nv4->i2c) << 3) | (i2c_gpio_get_scl(nv4->i2c) << 2);
                    case NV4_CR_SP1_STATUS:
                        if (nv4->i2c1)
                            return (i2c_gpio_get_sda(nv4->i2c1) << 3) | (i2c_gpio_get_scl(nv4->i2c1) << 2);
                        return svga->crtc[idx];
                    case NV4_CR_PCI_TO:
                        return 0x00; /* write only */
                    default:
                        return svga->crtc[idx];
                }
            }
            return vgacore_in(addr, svga);
        default:
            if ((addr < 0x3b0) || (addr > 0x3df))
                return 0xff;
            return vgacore_in(addr, svga);
    }
}

void
nv4_core_out(nv4_t *nv4, uint16_t addr, uint8_t val)
{
    svga_t  *svga = &nv4->svga;
    uint16_t a    = addr;
    uint8_t  idx;
    uint8_t  old;

    if (((a & 0xfff0) == 0x3d0 || (a & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        a ^= 0x60;

    switch (a) {
        case 0x3d4:
            nv4->cr_idx = val;
            vgacore_out(addr, val, svga);
            return;
        case 0x3d5:
            idx = nv4->cr_idx;
            if (idx == NV4_CR_LOCK) {
                nv4->cr_lock = (val == NV4_CR_LOCK_RW) ? 3 : ((val == NV4_CR_LOCK_RO) ? 1 : 0);
                return;
            }
            if (idx < NV4_CR_RPC0) {
                vgacore_out(addr, val, svga);
                nv4_pcrtc_crtc_start_write(nv4, idx);
                return;
            }
            if (nv4->cr_lock != 3)
                return;
            switch (idx) {
                case NV4_CR_RL0:
                case NV4_CR_RL1:
                case NV4_CR_FAB_ID:
                case NV4_CR_CHIP_ID:
                case NV4_CR_DDC_STATUS:
                    return; /* read only */
                case NV4_CR_RMA:
                    nv4->rma_mode = val & 0x07;
                    return;
                case NV4_CR_DDC_WR:
                    svga->crtc[idx] = val;
                    i2c_gpio_set(nv4->i2c, !!(val & 0x20), !!(val & 0x10));
                    return;
                case NV4_CR_SP1_STATUS:
                    if (nv4->i2c1)
                        return;
                    break;
                case NV4_CR_SP1_WR:
                    if (!nv4->i2c1)
                        break;
                    svga->crtc[idx] = val;
                    i2c_gpio_set(nv4->i2c1, !!(val & 0x20), !!(val & 0x10));
                    return;
                case NV4_CR_PCI_TO:
                    nv4->pci_to = val;
                    return;
                default:
                    break;
            }
            old = svga->crtc[idx];
            if (old != val)
                vgacore_catch_up(svga);
            svga->crtc[idx] = val;
            nv4_pcrtc_crtc_start_write(nv4, idx);
            switch (idx) {
                case NV4_CR_ENH:
                case NV4_CR_PAGE0:
                case NV4_CR_PAGE1:
                case NV4_CR_PAGE_OVFL:
                    nv4_vga_update_banks(nv4);
                    vgacore_path_changed(svga);
                    break;
                default:
                    break;
            }
            if (old != val)
                svga_recalctimings(svga);
            return;
        case 0x3c2:
            old = svga->miscout;
            vgacore_out(addr, val, svga);
            /* the 3Bx decode follows the colour/mono bit (nv4_vga_init) */
            if ((old ^ val) & 0x01) {
                nv4_vga_close(nv4);
                nv4_vga_init(nv4);
            }
            return;
        case 0x3cf:
            vgacore_out(addr, val, svga);
            if ((svga->gdcaddr & 15) == 6)
                nv4_vga_update_mapping(nv4);
            return;
        default:
            if ((addr < 0x3b0) || (addr > 0x3df))
                return;
            vgacore_out(addr, val, svga);
            return;
    }
}

/* ------------------------------------------------------------------ */
/* Init.                                                               */
/* ------------------------------------------------------------------ */
void
nv4_core_init(nv4_t *nv4)
{
    svga_t    *svga = &nv4->svga;
    vgacore_t *c;

    vgacore_init(svga, VGACORE_NO_IRQ);
    c                    = (vgacore_t *) svga->vgacore;
    c->clock_hz          = nv4_core_clock;
    c->timing_hook       = nv4_core_timing;
    c->pointer           = nv4_core_pointer;
    c->card              = nv4;
    nv4->shown.frame     = -1;
    svga->vsync_callback = nv4_core_vsync;
    /* the window's handlers are the card's (instance memory, 3D waits) */
    nv4_vga_update_mapping(nv4);
    svga_recalctimings(svga);
}
