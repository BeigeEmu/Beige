/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Matrox Millennium, Mystique, Millennium II, Productiva
 *          G100 and G200 on the new VGA core (vid_vga_core.c): the hooks
 *          that give the core the card's clock, its CRTC extensions, the
 *          Power Graphic display, the pointers and the backend scaler.
 *          Included by vid_mga.c, whose state and helpers it uses; the old
 *          code's renderers are left as they are for the old core.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */

static inline int
mystique_has_tvp(const mystique_t *mystique)
{
    return (mystique->type == MGA_2064W) || (mystique->type == MGA_2164W);
}

static inline int
mystique_core_mgamode(const mystique_t *mystique)
{
    return !!(mystique->crtcext_regs[3] & CRTCX_R3_MGAMODE);
}

/* XZOOMCTRL: each pixel on 1, 2 or 4 dots; the 2064W and 2164W have none. */
static int
mystique_core_zoom(const mystique_t *mystique)
{
    if (mystique_has_tvp(mystique))
        return 1;
    return ((mystique->xzoomctrl & 3) == 1) ? 2 : (((mystique->xzoomctrl & 3) == 3) ? 4 : 1);
}

static double
mystique_core_clock(svga_t *svga, int sel)
{
    return svga->getclock(sel & 3, svga->clock_gen);
}

/* Power Graphic mode's start address and pitch in bytes, from CRTC0C/0D/13 and CRTCEXT0, in the
   units the old code found for each chip (mystique_recalctimings()). */
static void
mystique_core_scan(mystique_t *mystique)
{
    const svga_t  *svga  = &mystique->svga;
    vgacore_t     *c     = (vgacore_t *) svga->vgacore;
    const uint8_t *cr    = svga->crtc;
    const uint8_t  ext0  = mystique->crtcext_regs[0];
    uint32_t       start = ((uint32_t) (ext0 & CRTCX_R0_STARTADD_MASK) << 16) | (cr[0x0c] << 8) | cr[0x0d];
    uint32_t       step  = cr[0x13] | ((uint32_t) (ext0 & CRTCX_R0_OFFSET_MASK) << 4);

    if (mystique_interleave(mystique)) {
        start <<= 1;
        step <<= 1;
    }
    if (mystique->type == MGA_G200) {
        start = mystique_g200_startadd(mystique);
        step <<= 1;
    }
    if ((mystique->type >= MGA_1064SG) && (mystique->type < MGA_2164W)) {
        start <<= 1;
        step <<= 1;
    }
    c->ext.fb_start = start << 2;
    c->ext.fb_step  = step << 3;
    /* Interlaced, the offset is programmed doubled: the register holds the step between two
       lines of a field. */
    if (ext0 & 0x80)
        c->ext.fb_step >>= 1;
}

static void
mystique_core_timing(svga_t *svga)
{
    mystique_t    *mystique = (mystique_t *) svga->priv;
    vgacore_t     *c        = (vgacore_t *) svga->vgacore;
    const uint8_t *cr       = svga->crtc;
    const uint8_t *ext      = mystique->crtcext_regs;
    const int      vmul     = (cr[0x17] & 0x04) ? 2 : 1;
    int            zoom;

    if (ext[1] & CRTCX_R1_HTOTAL8)
        c->htotal += 0x100;
    if (ext[1] & CRTCX_R1_HBLKSTRT8)
        c->hblank_start += 0x100;
    if (ext[1] & 0x04)
        c->hsync_start += 0x100;
    if (ext[2] & CRTCX_R2_VTOTAL10)
        c->vtotal += 0x400 * vmul;
    if (ext[2] & CRTCX_R2_VTOTAL11)
        c->vtotal += 0x800 * vmul;
    if (ext[2] & CRTCX_R2_VDISPEND10)
        c->vdispend += 0x400 * vmul;
    if (ext[2] & CRTCX_R2_VBLKSTR10)
        c->vblank_start += 0x400 * vmul;
    if (ext[2] & CRTCX_R2_VBLKSTR11)
        c->vblank_start += 0x800 * vmul;
    if (ext[2] & CRTCX_R2_VSYNCSTR10)
        c->vsync_start += 0x400 * vmul;
    if (ext[2] & CRTCX_R2_VSYNCSTR11)
        c->vsync_start += 0x800 * vmul;
    if (ext[2] & CRTCX_R2_LINECOMP10)
        c->line_compare += 0x400 * vmul;

    if (mystique_has_tvp(mystique))
        tvp3026_recalctimings(svga->ramdac, svga);

    /* The chip's bit alone: the TVP3026's (CCR bit 6) tells its cursor what the CRTC does. */
    c->ext.ilace = !!(ext[0] & 0x80);
    /* CRTCEXT1 bits 4 and 5: no horizontal or vertical retrace: the monitor sleeps. */
    c->ext.blank = !!(ext[1] & 0x30);

    if (!mystique_core_mgamode(mystique)) {
        c->ext.start_hi = (uint32_t) (ext[0] & CRTCX_R0_STARTADD_MASK) << 16;
        svga->lut_map   = 0;
        if (mystique->type >= MGA_1064SG)
            svga->bpp = 8;
        return;
    }

    /* Power Graphic mode: a plain frame buffer, past the attribute controller. */
    if (mystique->type >= MGA_1064SG && (mystique->type != MGA_2164W)) {
        static const uint8_t depth_bpp[8] = { 8, 15, 16, 24, 32, 8, 15, 32 };

        svga->bpp     = depth_bpp[mystique->xmulctrl & XMULCTRL_DEPTH_MASK];
        svga->lut_map = !!(mystique->xmiscctrl & XMISCCTRL_RAMCS);
    }
    c->dots        = 8;
    c->dot_div     = 1;
    c->skew        = 0;
    c->dscan       = !!(cr[0x09] & 0x80);
    c->ext.gfx     = 1;
    c->ext.no_pas  = 1;
    c->ext.fb_rep  = (cr[0x09] & 0x1f) + 1;
    if (svga->bpp == 4) /* the TVP3026 before a driver has set its depth */
        c->ext.fb = 2;
    else {
        c->ext.fb      = 1;
        c->ext.pix8    = 3;
        c->ext.hicolor = (svga->bpp > 8) ? svga->bpp : 0;
        /* The palette as three gamma ramps. The TVP3026 takes a 5- or 6-bit field as the index's
           top bits, Matrox's own DAC as the index itself. */
        if (c->ext.hicolor && svga->lut_map)
            c->ext.hicolor_lut = (mystique_has_tvp(mystique) || (svga->bpp >= 24)) ? 1 : 3;
    }
    mystique_core_scan(mystique);
    /* The CPU's window is the frame buffer's bytes in order. */
    c->ext.chain4 = 1;
    c->ext.packed = 1;

    /* Zoomed horizontally, the DAC repeats each pixel and the memory address counts up more slowly.
       The CRTC counts the dots shown: here fewer characters of wider pixels, and the line keeps its
       length. */
    zoom = mystique_core_zoom(mystique);
    if (zoom > 1) {
        c->dot_div      = zoom;
        c->ext.line_adj = (c->htotal % zoom) * 8;
        c->htotal /= zoom;
        c->hdispend /= zoom;
        c->hsync_start /= zoom;
    }

    /* Power Graphic mode has no overscan: blanking is the display's inverse. */
    c->ext.spare_disp  = 1;
    c->ext.no_border   = 1;
    c->hblank_start    = c->hdispend;
    c->hblank_end      = 0;
    c->hblank_end_mask = 0xffff;
    c->vblank_start    = c->vdispend - 1;
    c->vblank_end      = c->vtotal - 1;
    c->vblank_end_mask = 0xffff;
}

/* CRTCEXT4: the CPU window's page, 64 KB each, or 128 KB with the window that size. */
static void
mystique_core_banks(mystique_t *mystique)
{
    svga_t *svga = &mystique->svga;
    uint8_t mask = (mystique->type >= MGA_2164W) ? 0xff : 0x7f;

    if (!(svga->gdcreg[6] & 0x0c))
        mask &= 0xfe;
    svga->read_bank = svga->write_bank = (uint32_t) (mystique->crtcext_regs[4] & mask) << 16;
}

static void
mystique_core_ext_out(mystique_t *mystique, uint8_t val)
{
    svga_t    *svga = &mystique->svga;
    vgacore_t *c    = (vgacore_t *) svga->vgacore;
    const int  idx  = mystique->crtcext_idx;
    uint8_t    old;

    if (idx >= ((mystique->type == MGA_G200) ? 8 : 6))
        return;
    old = mystique->crtcext_regs[idx];
    if (idx == 4) {
        mystique->crtcext_regs[idx] = val;
        mystique_core_banks(mystique);
        return;
    }
    vgacore_catch_up(svga);
    mystique->crtcext_regs[idx] = val;
    if ((idx == 0) && mystique_core_mgamode(mystique)) {
        if ((old ^ val) & 0x80)
            vgacore_recalctimings(svga);
        else {
            mystique_core_scan(mystique);
            if ((old ^ val) & CRTCX_R0_OFFSET_MASK)
                vgacore_invalidate(svga);
        }
        /* From the 1064SG on the new start address is the next line's, so pages can be flipped at
           any line; the 2064W takes it at the vertical retrace. */
        if (mystique->type >= MGA_1064SG)
            c->fb_latch = c->ext.fb_start;
        return;
    }
    if (old == val)
        return;
    if (idx == 1)
        svga->dpms = !!(val & 0x30);
    if (idx != 5)
        vgacore_recalctimings(svga);
}

/* The TVP3026's registers (2064W, 2164W). */
static void
mystique_core_tvp_out(mystique_t *mystique, uint16_t addr, int rs2, int rs3, uint8_t val)
{
    svga_t   *svga = &mystique->svga;
    const int rs   = (addr & 3) | (rs2 << 2) | (rs3 << 3);
    const int type = svga->ramdac_type;

    vgacore_catch_up(svga);
    tvp3026_ramdac_out(addr, rs2, rs3, val, svga->ramdac, svga);
    if (svga->ramdac_type != type) {
        /* Index 1Eh bit 3, stored by the DAC's code: the core has the palette to convert. */
        const int now = svga->ramdac_type;

        svga->ramdac_type = type;
        vgacore_set_ramdac_type(svga, now);
    }
    if (rs == 0x00)
        mystique->core_tvp_idx = val;
    else if (rs == 0x05)
        vgacore_invalidate(svga);
    else if (rs == 0x0a) {
        switch (mystique->core_tvp_idx) {
            case 0x06: /* the cursor's control, */
            case 0x2a: /* ... the monitor's DDC lines, */
            case 0x2b:
            case 0x2c: /* ... the PLLs' index */
            case 0x3a:
            case 0x3e:
                break;
            default:
                vgacore_recalctimings(svga);
                break;
        }
    }
}

/* A VGA register by its colour address (3D4h...), as the control aperture has them. */
static void
mystique_core_reg_out(mystique_t *mystique, uint16_t addr, uint8_t val)
{
    svga_t        *svga = &mystique->svga;
    vgacore_t     *c    = (vgacore_t *) svga->vgacore;
    const uint16_t port = (((addr & 0x3f0) == 0x3d0) && !(svga->miscout & 1)) ? (addr ^ 0x60) : addr;
    uint8_t        old;

    switch (addr) {
        case 0x3c8:
            mystique->xreg_idx = val;
            fallthrough;
        case 0x3c6:
        case 0x3c7:
        case 0x3c9:
            if (mystique_has_tvp(mystique))
                mystique_core_tvp_out(mystique, addr, 0, 0, val);
            else
                vgacore_out(addr, val, svga);
            break;

        case 0x3c2:
            /* The core maps the memory window itself: put the PCI bits' say back. */
            old = svga->miscout;
            vgacore_out(addr, val, svga);
            if ((old ^ val) & 0x02)
                mystique_recalc_mapping(mystique);
            break;

        case 0x3cf:
            old = svga->gdcreg[6];
            vgacore_out(addr, val, svga);
            if (old != svga->gdcreg[6])
                mystique_recalc_mapping(mystique);
            break;

        case 0x3d5:
            vgacore_out(port, val, svga);
            switch (svga->crtcreg) {
                case 0x0c:
                case 0x0d:
                    /* From the 1064SG on the start address counts once CRTCEXT0 is written. */
                    if (mystique_core_mgamode(mystique) && (mystique->type < MGA_1064SG))
                        mystique_core_scan(mystique);
                    break;
                case 0x13:
                    if (mystique_core_mgamode(mystique)) {
                        const uint32_t start = c->ext.fb_start;

                        mystique_core_scan(mystique);
                        c->ext.fb_start = start;
                    }
                    break;
                case 0x11:
                    if (!(val & 0x10))
                        mystique->status &= ~STATUS_VSYNCPEN;
                    mystique_update_irqs(mystique);
                    break;
                default:
                    break;
            }
            break;

        case 0x3de:
            mystique->crtcext_idx = val;
            break;
        case 0x3df:
            mystique_core_ext_out(mystique, val);
            break;

        default:
            vgacore_out(port, val, svga);
            break;
    }
}

static uint8_t
mystique_core_reg_in(mystique_t *mystique, uint16_t addr)
{
    svga_t        *svga = &mystique->svga;
    const uint16_t port = (((addr & 0x3f0) == 0x3d0) && !(svga->miscout & 1)) ? (addr ^ 0x60) : addr;

    switch (addr) {
        case 0x3c1:
            return ((svga->attraddr & 0x1f) >= 0x15) ? 0 : vgacore_in(addr, svga);

        case 0x3c2:
            /* INSTS0 bit 7 is the pending vertical interrupt, which is STATUS's. */
            return (vgacore_in(addr, svga) & 0x7f) | ((mystique->status & STATUS_VSYNCPEN) ? 0x80 : 0);

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (mystique_has_tvp(mystique))
                return tvp3026_ramdac_in(addr, 0, 0, svga->ramdac, svga);
            return vgacore_in(addr, svga);

        case 0x3d5:
            if ((svga->crtcreg > 0x18) && (svga->crtcreg != 0x22) && (svga->crtcreg != 0x24) && (svga->crtcreg != 0x26))
                return 0;
            return vgacore_in(port, svga);

        case 0x3de:
            return mystique->crtcext_idx;
        case 0x3df:
            return (mystique->crtcext_idx < ((mystique->type == MGA_G200) ? 8 : 6)) ? mystique->crtcext_regs[mystique->crtcext_idx] : 0xff;

        default:
            return vgacore_in(port, svga);
    }
}

/* The I/O ports: 3B4h-3BBh or 3D4h-3DBh by Misc Output bit 0; CRTCEXT is at 3DEh/3DFh in both. */
static int
mystique_core_port(const mystique_t *mystique, uint16_t *addr)
{
    const int colour = mystique->svga.miscout & 1;

    if ((*addr == 0x3de) || (*addr == 0x3df))
        return 1;
    if ((*addr & 0x3f0) == 0x3b0) {
        *addr ^= 0x60;
        return !colour && (*addr < 0x3de);
    }
    if ((*addr & 0x3f0) == 0x3d0)
        return colour;
    return 1;
}

static void
mystique_core_out(mystique_t *mystique, uint16_t addr, uint8_t val)
{
    if (mystique_core_port(mystique, &addr))
        mystique_core_reg_out(mystique, addr, val);
}

static uint8_t
mystique_core_in(mystique_t *mystique, uint16_t addr)
{
    return mystique_core_port(mystique, &addr) ? mystique_core_reg_in(mystique, addr) : 0xff;
}

/* Dot d of the display line, or NULL. */
static uint32_t *
mystique_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* n of the line's dots from x on, out of it and back in. */
static void
mystique_core_get(svga_t *svga, int x, uint32_t *buf, int n)
{
    for (int i = 0; i < n; i++) {
        const uint32_t *o = mystique_core_dot(svga, x + i);

        buf[i] = o ? (*o & 0xffffff) : 0;
    }
}

static void
mystique_core_put(svga_t *svga, int x, const uint32_t *buf, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t *o = mystique_core_dot(svga, x + i);

        if (o)
            *o = buf[i] & 0xffffff;
    }
}

/* The chip's own pointer (XCURCTRL): 64 x 64, two slices of 8 bytes a line, or the G200's six for
   16 colours. Its colours are registers of red, green, blue in that order. Not zoomed. */
static void
mystique_core_cursor(mystique_t *mystique, int row)
{
    svga_t        *svga = &mystique->svga;
    const int      mode = mystique->xcurctrl & ((mystique->type == MGA_G200) ? XCURCTRL_CURMODE_G200_MASK : XCURCTRL_CURMODE_MASK);
    const int      size = (mode == XCURCTRL_CURMODE_16COL) ? 48 : 16;
    const uint32_t addr = svga->hwcursor_latch.addr + (uint32_t) (row * size);
    uint64_t       dat[6];
    uint32_t       col[16];

    for (int i = 0; i < (size >> 3); i++)
        dat[i] = *(const uint64_t *) &svga->vram[(addr + (uint32_t) (i << 3)) & svga->vram_mask];
    for (int i = 0; i < 16; i++)
        col[i] = mystique_g200_curcol(svga, (i < 3) ? mystique->cursor.col[i] : mystique->g200.curcol[i]);

    for (int x = 0; x < 64; x++) {
        uint32_t *p   = mystique_core_dot(svga, svga->hwcursor_latch.x + x);
        const int bit = 63 - x;
        const int c   = (int) (((dat[1] >> bit) & 1) << 1) | (int) ((dat[0] >> bit) & 1);

        if (p == NULL)
            continue;
        switch (mode) {
            case XCURCTRL_CURMODE_16COL:
                if (!((dat[5] >> bit) & 1)) {
                    if ((dat[4] >> bit) & 1)
                        *p ^= 0xffffff;
                    else
                        *p = col[(dat[x >> 4] >> ((15 - (x & 15)) << 2)) & 0xf] & 0xffffff;
                }
                break;
            case XCURCTRL_CURMODE_3COL:
                if (c)
                    *p = col[c - 1] & 0xffffff;
                break;
            case XCURCTRL_CURMODE_XGA:
                if (c < 2)
                    *p = col[c] & 0xffffff;
                else if (c == 3)
                    *p ^= 0xffffff;
                break;
            case XCURCTRL_CURMODE_XWIN:
                if (c >= 2)
                    *p = col[c - 2] & 0xffffff;
                break;
            default:
                break;
        }
    }
}

/* The engine, the DMA, the video input and the linear aperture mark changedvram (4 KB pages for
   mon_changeframecount frames), not the core's blocks: a line whose pages are marked is drawn again. */
static int
mystique_core_changed(const svga_t *svga, const vgacore_t *c)
{
    const uint32_t bpp = c->ext.hicolor ? (uint32_t) ((c->ext.hicolor + 7) >> 3) : 1;
    const uint32_t lo  = ((c->ma_line << 2) & svga->vram_mask) >> 12;
    const uint32_t hi  = (((c->ma_line << 2) + (uint32_t) c->hdispend * 8 * bpp + 3) & svga->vram_mask) >> 12;

    if (hi < lo)
        return 1;
    for (uint32_t pg = lo; pg <= hi; pg++) {
        if (svga->changedvram[pg])
            return 1;
    }
    return 0;
}

/* CURPOS and the scaler's window are taken once a frame. */
static void
mystique_core_new_frame(mystique_t *mystique, int frame)
{
    svga_t *svga = &mystique->svga;

    mystique->core_frame     = frame;
    svga->hwcursor_latch     = svga->hwcursor;
    svga->dac_hwcursor_latch = svga->dac_hwcursor;
    if (mystique->type == MGA_G200) {
        mystique_g200_bes_latch(mystique);
        svga->overlay_latch = svga->overlay;
    }
}

static int
mystique_core_pointer(svga_t *svga, int line, int draw)
{
    mystique_t      *mystique = (mystique_t *) svga->priv;
    const vgacore_t *c        = (const vgacore_t *) svga->vgacore;
    const int        w        = c->hdispend * c->dots * c->dot_div;
    int              row;
    int              drow;
    int              cursor;
    int              dac;
    int              video;
    int              key;

    if (mystique->core_frame != c->frame)
        mystique_core_new_frame(mystique, c->frame);

    row    = line - svga->hwcursor_latch.y;
    cursor = c->ext.fb && !mystique_has_tvp(mystique) && svga->hwcursor_latch.ena && (row >= 0) && (row < 64);
    drow   = line - svga->dac_hwcursor_latch.y;
    dac    = mystique_has_tvp(mystique) && svga->dac_hwcursor_latch.ena && (drow >= 0) && (drow < svga->dac_hwcursor_latch.cur_ysize);
    video  = c->ext.fb && (mystique->type == MGA_G200) && svga->overlay_latch.ena && (line >= svga->overlay_latch.y) &&
             (line < (svga->overlay_latch.y + svga->overlay_latch.cur_ysize));
    key    = (c->ext.fb == 1) && mystique_has_tvp(mystique) && tvp3026_color_key_active(svga);
    if (!draw)
        return cursor || dac || video || key || (c->ext.fb && mystique_core_changed(svga, c));

    if (key || video) {
        uint32_t       buf[2048];
        const uint32_t addr = (c->ma_line << 2) + (uint32_t) c->line_pan;

        if (key) {
            const int n = (w > 2048) ? 2048 : w;

            tvp3026_color_key_px(svga, addr, buf, n);
            mystique_core_put(svga, 0, buf, n);
        }
        if (video) {
            const int x = svga->overlay_latch.x;
            int       n = svga->overlay_latch.cur_xsize;

            if (n > (w - x))
                n = w - x;
            if (n > 2048)
                n = 2048;
            if (n > 0) {
                mystique->g200.line_addr = addr;
                mystique_core_get(svga, x, buf, n);
                mystique_g200_bes_row(mystique, line - svga->overlay_latch.y, x, n, buf);
                mystique_core_put(svga, x, buf, n);
            }
        }
    }
    if (cursor)
        mystique_core_cursor(mystique, row);
    if (dac) {
        uint32_t  buf[64];
        const int size = svga->dac_hwcursor_latch.cur_xsize;

        if ((size > 0) && (size <= 64)) {
            mystique_core_get(svga, svga->dac_hwcursor_latch.x, buf, size);
            tvp3026_cursor_line(svga, drow, 0, buf, size);
            mystique_core_put(svga, svga->dac_hwcursor_latch.x, buf, size);
        }
    }
    return 1;
}

/* The end of a line: VLINEPEN where the line counter meets LINECOMP (Power Graphic mode only, and
   no split screen there, as the old code has it). */
static void
mystique_core_line(svga_t *svga)
{
    mystique_t      *mystique = (mystique_t *) svga->priv;
    const vgacore_t *c        = (const vgacore_t *) svga->vgacore;

    if (c->ext.fb && (c->vc == c->line_compare)) {
        mystique->status |= STATUS_VLINEPEN;
        mystique_update_irqs(mystique);
    }
}

/* At vertical retrace the change marks age a frame. In VGA modes what the engine or the linear
   aperture wrote is drawn again in full. */
static void
mystique_core_age(svga_t *svga)
{
    const vgacore_t *c     = (const vgacore_t *) svga->vgacore;
    const uint32_t   pages = (svga->vram_mask >> 12) + 1;
    int              any   = 0;

    for (uint32_t pg = 0; pg < pages; pg++) {
        if (svga->changedvram[pg]) {
            svga->changedvram[pg]--;
            any = 1;
        }
    }
    if (any && !c->ext.fb)
        vgacore_invalidate(svga);
}

/* ... after the old code's step (VSYNCPEN, the GPU lane). */
static void
mystique_core_vsync(svga_t *svga)
{
    mystique_vsync_callback(svga);
    mystique_core_age(svga);
}

static void
mystique_core_init(mystique_t *mystique)
{
    svga_t    *svga = &mystique->svga;
    vgacore_t *c;

    /* The vertical interrupt is the chip's own: it waits in STATUS (VSYNCPEN) until CR11 bit 4 is
       cleared (ICLEAR has no bit for it) and shares INTA with the other sources there. */
    vgacore_init(svga, VGACORE_NO_IRQ);
    c                    = (vgacore_t *) svga->vgacore;
    c->clock_hz          = mystique_core_clock;
    c->timing_hook       = mystique_core_timing;
    c->pointer           = mystique_core_pointer;
    c->card              = mystique;
    svga->vsync_callback = mystique_core_vsync;
    svga->line_callback  = mystique_core_line;
    mystique->core_frame = -1;
    svga_recalctimings(svga);
}
