/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          S3 Savage3D and Savage4 on the new VGA core (vid_vga_core.c):
 *          the hooks that give the core the card's clock, its extended
 *          CRTC, the enhanced and streams displays (tiled scan-out through
 *          fb_map), the hardware cursor and the secondary stream. Included
 *          by vid_s3_savage.c, whose state and helpers it uses; the old
 *          code's renderers are left as they are for the old core.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */

/* The enhanced display: packed pixels past the attribute controller (GR05 bit 6 with CR3A
   bit 4, as s3_savage_recalctimings() takes it). */
static int
savage_core_enh(const savage_t *dev)
{
    return (dev->svga.gdcreg[5] & 0x40) && (dev->svga.crtc[0x3a] & 0x10);
}

/* The display's depth and how the CRTC counts it: CR67 7:4, or MM8180 26:24 (PSIDF) once a
   driver wrote it: on the Savage4 with the streams processor on (CR67 3:2 = 01 or 11, the old
   code's reading), on the Savage3D with full streams (CR67 3:2 = 11: CR67's
   colour field holds only with streams off). The Savage3D's CR67 20h/40h count two clocks a
   pixel at 15/16 bpp (the BIOS doubles the horizontal timings for 640x480x16), 30h/50h one: as
   the ViRGE's, the dot clock runs at twice the PLL's and a pixel is two of its dots. */
static void
savage_core_format(savage_t *dev)
{
    svga_t *svga = &dev->svga;

    if (dev->ps_ctrl_set && (dev->chip != SAVAGE_2000) && ((dev->chip == SAVAGE_4) ? (svga->crtc[0x67] & 0x04) : ((svga->crtc[0x67] & 0x0c) == 0x0c))) {
        static const int psidf_bpp[8] = { 8, 32, 8, 15, 8, 16, 24, 32 };

        svga->bpp = psidf_bpp[(SREG(dev, 0x8180) >> 24) & 7];
    }
    dev->core_bpp     = svga->bpp;
    dev->core_two_clk = savage_core_enh(dev) && ((svga->bpp == 15) || (svga->bpp == 16)) && (dev->chip < SAVAGE_4) &&
                        (((svga->crtc[0x67] >> 4) == 0x02) || ((svga->crtc[0x67] >> 4) == 0x04));
    dev->core_mul     = dev->core_two_clk ? 2.0 : 1.0;
}

static double
savage_core_clock(svga_t *svga, int sel)
{
    savage_t *dev = (savage_t *) svga->priv;
    double    hz;

    if (sel == 3) {
        savage_dclk(dev);
        hz = dev->clock.freq;
    } else
        hz = (sel & 1) ? 28322000.0 : 25175000.0;
    savage_core_format(dev);
    return hz * dev->core_mul;
}

/* The tiled scan-out: the 32-bit word of vram[] the display reads for the linear word address
   ma, counted from the frame's start at core_step bytes a line (2 KB tiles of 8x8-pixel blocks,
   savage_tiled_addr()). */
static uint32_t
savage_core_fb_map(svga_t *svga, uint32_t ma)
{
    const savage_t  *dev   = (const savage_t *) svga->priv;
    const uint32_t   delta = (ma << 2) - dev->core_line_fb;
    const uint32_t   y     = delta / dev->core_step;
    const uint32_t   xb    = delta - y * dev->core_step;

    return savage_dev_tiled_addr(dev, dev->core_line_fb, dev->disp_tiles ? dev->disp_tiles : 1, xb, y, dev->core_bytespp) >> 2;
}

/* ... and how many words from ma on follow each other: to the end of the block's line, which is 8
   pixels on the Savage2000 and two groups of 4 on the others. */
static int
savage_core_fb_run(svga_t *svga, uint32_t ma)
{
    const savage_t *dev   = (const savage_t *) svga->priv;
    const uint32_t  delta = (ma << 2) - dev->core_line_fb;
    const uint32_t  xb    = delta % dev->core_step;
    const uint32_t  run   = (uint32_t) dev->core_bytespp << ((dev->chip == SAVAGE_2000) ? 3 : 2);
    const uint32_t  left  = MIN(run - (xb & (run - 1)), dev->core_step - xb);

    return ((delta & 3) || (left < 8)) ? 1 : (int) (left >> 2);
}

/* The dots a pixel of the display takes in the core's line: two at two clocks a pixel, twice
   that again for a doubled low resolution mode. */
static int
savage_core_dpp(const vgacore_t *c)
{
    return ((c->ext.dot_skip > 1) ? c->ext.dot_skip : 1) * c->dot_div;
}

/* Dot d of the display line, or NULL. */
static uint32_t *
savage_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

static void savage_core_pri2x_line(svga_t *svga);

static void
savage_core_timing(svga_t *svga)
{
    savage_t      *dev  = (savage_t *) svga->priv;
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    const uint8_t *cr   = svga->crtc;
    const int      vmul = (cr[0x17] & 0x04) ? 2 : 1;
    const int      x2   = (cr[0x43] & 0x80) ? 2 : 1;
    const int      enh  = savage_core_enh(dev);
    const int      bpp  = dev->core_bpp;
    int            pix_w;

    dev->core_enh   = enh;
    dev->core_fb    = 0;
    dev->core_tiled = 0;
    dev->core_pri2x = 0;
    c->line_render  = NULL;

    /* Start address bits 16 and up: CR31 bits 4-5, CR51 bits 0-1, or CR69 (bits 4:0 on the
       Savage3D's 8 MB, 6:0 on the Savage4's 32 MB). */
    c->ext.start_hi = (uint32_t) (dev->ma_ext & ((dev->chip >= SAVAGE_4) ? 0x7f : 0x1f)) << 16;

    /* CR5D and CR5E: bit 8 of the horizontal counts and bit 10 of the vertical ones; CR5D bit 3
       is bit 6 of the horizontal blanking's end (the old code's reading). */
    if (cr[0x5d] & 0x01)
        c->htotal += 0x100;
    if (cr[0x5d] & 0x02)
        c->hdispend += 0x100;
    if (cr[0x5d] & 0x04)
        c->hblank_start += 0x100;
    if (cr[0x5d] & 0x10)
        c->hsync_start += 0x100;
    /* CR5F: bits 10:9 of the same four, for modes over 2048 characters. */
    c->htotal += (cr[0x5f] & 0x03) << 9;
    c->hdispend += ((cr[0x5f] >> 2) & 0x03) << 9;
    c->hblank_start += ((cr[0x5f] >> 4) & 0x03) << 9;
    c->hsync_start += ((cr[0x5f] >> 6) & 0x03) << 9;
    c->hblank_end      = (c->hblank_end & 0x3f) | ((cr[0x5d] & 0x08) << 3);
    c->hblank_end_mask = 0x7f;
    /* CR43 bit 7 doubles the horizontal counts in every mode, as on the other S3s: a character clock of 16
       dots, here two characters of 8 (not ext.hmul: the stream's window below is in pixels whatever it says). */
    if (x2 > 1) {
        c->htotal *= x2;
        c->hdispend *= x2;
        c->hblank_start *= x2;
        c->hblank_end *= x2;
        c->hblank_end_mask = ((c->hblank_end_mask + 1) * x2) - 1;
        c->hsync_start *= x2;
        c->hsync_end *= x2;
        c->skew *= x2;
    }
    if (cr[0x5e] & 0x01)
        c->vtotal += 0x400 * vmul;
    if (cr[0x5e] & 0x02)
        c->vdispend += 0x400 * vmul;
    if (cr[0x5e] & 0x04)
        c->vblank_start += 0x400 * vmul;
    if (cr[0x5e] & 0x10)
        c->vsync_start += 0x400 * vmul;
    if (cr[0x5e] & 0x40)
        c->line_compare += 0x400 * vmul;
    /* The offset's bits 8-9: CR51 bits 5:4 (CR51 bit 6 and CR43 bit 2, the old
       code's, are reserved). An offset of 0 is 256. */
    c->ext.row_hi = (cr[0x51] & 0x30) << 4;
    if (!(cr[0x13] | c->ext.row_hi))
        c->ext.row_step = 0x100 * c->ext.row_mul;

    /* CR31 bit 3: the enhanced memory map, doubleword addressing whatever CR14 and CR17 say
       -- in graphics modes only: the STB Nitro 3200 BIOS leaves it set in its
       132-column text modes (109h, 10Ah), which show only if the text is fetched as in VGA (an
       inference; the old code never let CR31 address the display, force_old_addr). */
    c->ext.dword = (cr[0x31] & 0x08) && (svga->gdcreg[6] & 0x01);
    /* CR32 bit 6 in the VGA's own modes: the picture stays in the 256 KB it starts in, as on IBM's
       VGA. */
    if ((cr[0x32] & 0x40) && !enh && !(cr[0x31] & 0x08))
        c->ext.ma_wrap = 2;
    /* CR42 bit 5: interlaced. */
    c->ext.ilace = !!(cr[0x42] & 0x20);
    /* CR58 bit 4: the linear aperture alone, a plain array of bytes (the old code's fb_only). */
    if (cr[0x58] & 0x10)
        c->ext.chain4 = 1;

    /* The old code's pixel helpers (the 2x stretch's) take SR1B bit 3 from lut_map. */
    svga->lut_map = !!(svga->seqregs[0x1b] & 0x08);

    if (enh) {
        c->dots            = 8;
        c->ext.gfx         = 1;
        c->ext.hicolor     = (bpp > 8) ? bpp : 0;
        /* SR1B bit 3: high colour through the palette (the old code's lut_map). */
        /* As a palette index each 15/16 bpp field is widened by repeating its top bits: S3's
           driver loads an identity ramp with SR1B = 18h, and white is then 255 (the old code's
           svga_lookup_lut_ram() on the expanded pixel). */
        c->ext.hicolor_lut = ((bpp > 8) && (svga->seqregs[0x1b] & 0x08)) ? 2 : 0;
        if (dev->core_two_clk) {
            /* A byte a dot: a pixel lasts two of them. */
            c->ext.pix8     = 1;
            c->ext.dot_skip = 2;
        } else
            c->ext.pix8 = (bpp > 8) ? 3 : 1;
        dev->core_bytespp = (bpp == 15) ? 2 : ((bpp + 7) >> 3);
        dev->core_step    = (uint32_t) ((cr[0x13] | c->ext.row_hi) ? (cr[0x13] | c->ext.row_hi) : 0x100) << 3;

        if (savage_primary_mmio(dev)) {
            /* CR69 bit 7 (Savage2000: CR67 bit 3): the primary stream's start and stride from
               MM81C0-81C8, tiled or not. */
            const uint32_t stride = savage_primary_stride(dev);
            const uint32_t start  = savage_primary_start(dev);
            int            tiled;

            if (stride & savage_stride_mask(dev))
                dev->core_step = stride & savage_stride_mask(dev) & ~7u;
            tiled = savage_display_tiling(dev, stride, start) && ((bpp == 15) || (bpp == 16) || (bpp == 32));
            if (tiled && !dev->core_step)
                dev->core_step = (uint32_t) (dev->disp_tiles * savage_tile_w(dev->core_bytespp) * dev->core_bytespp);
            c->ext.fb        = 1;
            c->ext.fb_start  = start;
            c->ext.fb_step   = dev->core_step;
            c->ext.fb_mapped = tiled;
            c->ext.dword     = 0;
            c->ext.row_step  = 0;
            if (!dev->core_two_clk)
                c->ext.pix8 = 3;
            dev->core_fb    = 1;
            dev->core_tiled = tiled;
            if (!dev->core_line_fb)
                dev->core_line_fb = start;
        }

        /* CR67 3:2 = 11: what is shown is the primary stream's window (MM81F4 width - 1 26:16,
           height 10:0); drivers lengthen CR01 by a few characters for the streams pipeline. Not on
           the Savage2000, whose bits 3 and 2 turn on the two streams' registers. */
        if (((cr[0x67] & 0x0c) == 0x0c) && (dev->chip != SAVAGE_2000)) {
            const int dpp   = c->ext.dot_skip ? c->ext.dot_skip : 1;
            const int pri_w = ((SREG(dev, 0x81f4) >> 16) & 0x7ff) + 1;
            const int pri_h = SREG(dev, 0x81f4) & 0x7ff;

            if ((pri_w > 1) && (pri_w < ((c->hdispend * 8) / dpp)))
                c->hdispend = (pri_w * dpp + 7) >> 3;
            if ((pri_h > 0) && (pri_h < c->vdispend))
                c->vdispend = pri_h;

            /* MM8180 30:28 (PSFC) 1 and 2: the primary stream stretched 2x (both chips). */
            if (((((SREG(dev, 0x8180) >> 28) & 7) == 1) || (((SREG(dev, 0x8180) >> 28) & 7) == 2))) {
                dev->core_pri2x  = 1;
                dev->pri2x_tiled = dev->core_tiled;
                c->line_render   = savage_core_pri2x_line;
            }
        }

        /* A double-scanned low resolution mode (320 pixels on 400 or more lines, or 400 on 600
           scanned twice) shows each pixel twice, as the old code does for the picture's shape;
           the line keeps its time. */
        pix_w = (c->hdispend * 8) / (c->ext.dot_skip ? c->ext.dot_skip : 1);
        if (!disable_doubling && !svga->override && !dev->core_pri2x && (c->dot_div == 1) &&
            (((pix_w == 320) && (c->vdispend >= 400)) ||
             ((pix_w == 400) && (c->vdispend >= 600) && (((cr[0x09] & 0x1f) == 1) || (cr[0x09] & 0x80))))) {
            c->dot_div   = 2;
            c->dot_clock = c->dot_clock * 2.0;
            svga->clock /= 2.0;
        }

        dev->core_lbytes = (uint32_t) c->hdispend * 8 * (((c->ext.pix8 == 3) && (bpp > 8)) ? (uint32_t) dev->core_bytespp : 1);
    }

    /* As the other S3s: the BIOS modes start blanking at the last displayed character (CR02 =
       CR01) and end the vertical blank with CR16 = 0; the raster keeps every display line and
       character. */
    c->ext.spare_disp = 1;
    if (c->hblank_start == (c->hdispend - x2))
        c->hblank_start += x2;

    if ((cr[0x33] & 0x20) || (enh && (cr[0x67] & 0x0c))) {
        /* CR33 bit 5 (and the streams processor): blanking is the display enable's inverse, no
           border. */
        c->hblank_start    = c->hdispend;
        c->hblank_end      = 0;
        c->hblank_end_mask = 0xffff;
        c->vblank_start    = c->vdispend - 1;
        c->vblank_end      = (c->vtotal / vmul) - 1;
        c->vblank_end_mask = 0xffff;
        c->ext.no_border   = 1;
    }
}

/* The engines, the GPU lane and the render threads mark changedvram (4 KB pages for
   mon_changeframecount frames), not the core's blocks: an enhanced line whose pages are marked
   is drawn again. A tiled line's bytes are spread over its tile row. */
static int
savage_core_changed(savage_t *dev, const vgacore_t *c)
{
    svga_t  *svga = &dev->svga;
    uint32_t base;
    uint32_t len;
    uint32_t lo;
    uint32_t hi;

    if (!dev->core_enh)
        return 0;
    if (dev->core_tiled) {
        const uint32_t tiles = (uint32_t) (dev->disp_tiles ? dev->disp_tiles : 1);
        const int      s2k   = dev->chip == SAVAGE_2000; /* 4 KB tiles of 32 lines */
        const int      ths   = (s2k || (dev->core_bytespp == 1)) ? 5 : 4;

        base = dev->core_line_fb + ((((uint32_t) dev->core_y >> ths) * tiles) << (11 + s2k));
        len  = tiles << (11 + s2k);
    } else {
        base = dev->core_lin;
        len  = dev->core_lbytes + 64;
    }
    lo = (base & svga->vram_mask) >> 12;
    hi = ((base + len - 1) & svga->vram_mask) >> 12;
    if (hi < lo)
        return 1;
    for (uint32_t pg = lo; pg <= hi; pg++) {
        if (svga->changedvram[pg])
            return 1;
    }
    return 0;
}

/* A new frame: the pointer's registers and the secondary stream, as they are now. */
static void
savage_core_new_frame(savage_t *dev, int frame)
{
    svga_t        *svga = &dev->svga;
    const uint8_t *cr   = svga->crtc;

    dev->shown.frame = frame;
    dev->shown.ena   = cr[0x45] & 0x01;
    dev->shown.x     = ((cr[0x46] << 8) | cr[0x47]) & 0x7ff;
    dev->shown.y     = ((cr[0x48] << 8) | cr[0x49]) & 0x7ff;
    dev->shown.xoff  = cr[0x4e] & 0x3f;
    dev->shown.yoff  = cr[0x4f] & 0x3f;
    dev->shown.x11   = !!(cr[0x55] & 0x10);
    /* The Savage4's start is 15 bits of 1 KB (32 MB), the Savage3D's 13. */
    dev->shown.addr  = (((uint32_t) (cr[0x4c] << 8) | cr[0x4d]) & savage_cursor_mask(dev)) << 10;
    dev->shown.fg    = (uint32_t) dev->hwc_fg_col;
    dev->shown.bg    = (uint32_t) dev->hwc_bg_col;
    dev->core_base   = ((const vgacore_t *) svga->vgacore)->fb_latch;
    if (dev->core_enh)
        savage_overlay_latch(dev);
    else
        dev->ov.h = 0;
}

/* The pointer's colours: a palette index at 8 bpp, a pixel of the display's format at 15/16
   bpp, RGB above (the old code's). */
static uint32_t
savage_core_cursor_rgb(const savage_t *dev, uint32_t col)
{
    switch (dev->svga.bpp) {
        case 8:
            return dev->svga.pallook[col & 0xff] & 0xffffff;
        case 15:
            return video_15to32[col & 0xffff] & 0xffffff;
        case 16:
            return video_16to32[col & 0xffff] & 0xffffff;
        default:
            return col & 0xffffff;
    }
}

/* The pointer: 64 x 64 of two planes in 16-bit words, AND then XOR (CR55 bit 4: X11's logic). */
static void
savage_core_cursor(savage_t *dev, int row)
{
    svga_t          *svga = &dev->svga;
    const vgacore_t *c    = (const vgacore_t *) svga->vgacore;
    const int        dpp  = savage_core_dpp(c);
    const uint32_t   fg   = savage_core_cursor_rgb(dev, dev->shown.fg);
    const uint32_t   bg   = savage_core_cursor_rgb(dev, dev->shown.bg);
    const uint32_t   a    = dev->shown.addr + (uint32_t) row * 16;

    for (int px = dev->shown.xoff; px < 64; px++) {
        const uint32_t q   = a + ((px >> 4) << 2);
        const int      sh  = 15 - (px & 15);
        const int      and = (((svga->vram[q & svga->vram_mask] << 8) | svga->vram[(q + 1) & svga->vram_mask]) >> sh) & 1;
        const int      xor = (((svga->vram[(q + 2) & svga->vram_mask] << 8) | svga->vram[(q + 3) & svga->vram_mask]) >> sh) & 1;
        const int      d0  = (dev->shown.x + px - dev->shown.xoff) * dpp;

        for (int i = 0; i < dpp; i++) {
            uint32_t *o = savage_core_dot(svga, d0 + i);

            if (o == NULL)
                continue;
            if (dev->shown.x11) {
                if (and)
                    *o = xor ? fg : bg;
            } else if (!and)
                *o = xor ? fg : bg;
            else if (xor)
                *o ^= 0xffffff;
        }
    }
}

/* The secondary stream over the display line: the line's pixels taken from the dots, composed
   as the old code composes a screen line, and put back. */
static void
savage_core_video(savage_t *dev, int line)
{
    static uint32_t  buf[4352];
    svga_t          *svga = &dev->svga;
    const vgacore_t *c    = (const vgacore_t *) svga->vgacore;
    const int        dpp  = savage_core_dpp(c);
    const int        w    = (c->hdispend * c->dots * c->dot_div) / dpp;
    const int        n    = (w < 4096) ? w : 4096;

    for (int x = 0; x < n; x++) {
        const uint32_t *o = savage_core_dot(svga, x * dpp);

        buf[x] = o ? (*o & 0xffffff) : 0;
    }
    savage_overlay_compose(dev, buf, line, n);
    for (int x = 0; x < n; x++) {
        for (int j = 0; j < dpp; j++) {
            uint32_t *o = savage_core_dot(svga, x * dpp + j);

            if (o)
                *o = buf[x] & 0xffffff;
        }
    }
}

/* The Savage4's PSFC 1 and 2: the primary stream stretched 2x both ways, each source line shown
   twice, 2 also interpolating each new pixel from its neighbours (the old code's
   savage_render_pri_2x()); drawn over the line the core drew. */
static void
savage_core_pri2x_line(svga_t *svga)
{
    savage_t        *dev    = (savage_t *) svga->priv;
    const vgacore_t *c      = (const vgacore_t *) svga->vgacore;
    const int        dpp    = savage_core_dpp(c);
    const int        interp = ((SREG(dev, 0x8180) >> 28) & 7) == 2;
    const int        src_w  = ((c->hdispend * c->dots * c->dot_div) / dpp) >> 1;
    const uint32_t   base   = dev->core_fb ? c->fb_latch : (c->start_latch << 2);
    const int        y      = dev->core_line >> 1;

    if (!c->line_active)
        return;
    for (int x = 0; x < src_w; x++) {
        const uint32_t c0 = savage_pri_2x_pixel(svga, dev, base, dev->core_step, x, y);
        uint32_t       c1 = c0;

        if (interp && ((x + 1) < src_w)) {
            const uint32_t n = savage_pri_2x_pixel(svga, dev, base, dev->core_step, x + 1, y);

            c1 = ((((c0 >> 16) & 0xff) + ((n >> 16) & 0xff)) >> 1) << 16 | ((((c0 >> 8) & 0xff) + ((n >> 8) & 0xff)) >> 1) << 8 |
                 (((c0 & 0xff) + (n & 0xff)) >> 1);
        }
        for (int j = 0; j < dpp; j++) {
            uint32_t *o0 = savage_core_dot(svga, (x << 1) * dpp + j);
            uint32_t *o1 = savage_core_dot(svga, ((x << 1) + 1) * dpp + j);

            if (o0)
                *o0 = c0;
            if (o1)
                *o1 = c1;
        }
    }
}

static int
savage_core_pointer(svga_t *svga, int line, int draw)
{
    savage_t        *dev = (savage_t *) svga->priv;
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    int              row;
    int              cursor;
    int              video;

    if (dev->shown.frame != c->frame)
        savage_core_new_frame(dev, c->frame);

    row    = line - dev->shown.y + dev->shown.yoff;
    cursor = dev->shown.ena && (line >= dev->shown.y) && (row < 64);
    /* No secondary stream with the streams processor off (CR67 3:2 = 00). */
    video  = dev->core_enh && (svga->crtc[0x67] & 0x0c) && (dev->ov.h > 0) && (line >= dev->ov.y) && (line < (dev->ov.y + dev->ov.h));
    if (!draw) {
        /* The line about to be drawn: where it is, for the change test, the secondary stream's
           keys and the 2x stretch. */
        dev->core_line = line;
        dev->core_lin     = (uint32_t) c->ma_line << 2;
        dev->core_line_fb = c->fb_latch;
        dev->core_y       = (dev->core_tiled && dev->core_step) ? (int) ((dev->core_lin - c->fb_latch) / dev->core_step) : 0;
        return cursor || video || savage_core_changed(dev, c);
    }
    if (video)
        savage_core_video(dev, line);
    if (cursor)
        savage_core_cursor(dev, row);
    return 1;
}

/* The VGA retrace interrupt (CR11 bits 4/5), to INTA with CR32 bit 4 (s3_savage_update_irq()). */
static void
savage_core_irq(svga_t *svga, int out)
{
    savage_t *dev = (savage_t *) svga->priv;

    dev->core_vint = out;
    s3_savage_update_irq(dev);
}

/* The start of vertical retrace: the change marks age a frame (the old core's frame-end step). In
   VGA modes only the core's own writes mark its blocks; what the engines or the linear aperture
   wrote is drawn again in full. */
static void
savage_core_vsync(svga_t *svga)
{
    savage_t      *dev   = (savage_t *) svga->priv;
    const uint32_t pages = (svga->vram_mask >> 12) + 1;
    int            any   = 0;

    for (uint32_t pg = 0; pg < pages; pg++) {
        if (svga->changedvram[pg]) {
            svga->changedvram[pg]--;
            any = 1;
        }
    }
    if (any && !dev->core_enh)
        vgacore_invalidate(svga);
}

static void
savage_core_init(savage_t *dev)
{
    svga_t    *svga = &dev->svga;
    vgacore_t *c;

    /* INTA: the VGA retrace interrupt (CR11 bits 4/5 with CR32 bit 4; the old code had none),
       MM8504's (s3_savage_vblank_start()) and the engines'. */
    vgacore_init(svga, VGACORE_PACKED_C4 | VGACORE_IRQ_LEVEL);
    c                    = (vgacore_t *) svga->vgacore;
    c->irq_hook          = savage_core_irq;
    c->clock_hz          = savage_core_clock;
    c->timing_hook       = savage_core_timing;
    c->pointer           = savage_core_pointer;
    c->fb_map            = savage_core_fb_map;
    c->fb_run            = savage_core_fb_run;
    c->card              = dev;
    svga->vsync_callback = savage_core_vsync;
    dev->shown.frame     = -1;
    /* The window keeps the card's handlers (what queued triangles draw is there first), which
       hand the access to the core's. */
    mem_mapping_set_handler(&svga->mapping, s3_savage_vga_read, s3_savage_vga_readw, s3_savage_vga_readl,
                            s3_savage_vga_write, s3_savage_vga_writew, s3_savage_vga_writel);
    vgacore_set_ramdac_type(svga, (svga->seqregs[0x1b] & 0x10) ? RAMDAC_8BIT : RAMDAC_6BIT);
    svga_recalctimings(svga);
}
