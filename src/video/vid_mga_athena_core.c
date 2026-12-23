/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The MGA-Atlas and MGA-Athena boards (Matrox Ultima, Ultima Plus,
 *          Impression) on the new VGA core (vid_vga_core.c): the VGA with
 *          its auxiliary registers, the Power Graphic display and the
 *          RAMDACs' cursors. Included by vid_mga.c after vid_mga_core.c,
 *          whose helpers it uses.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */

static double
mga_athena_core_clock(svga_t *svga, int sel)
{
    return svga->getclock(sel & 3, svga->clock_gen);
}

/* Power Graphic mode's start address and offset count pixels whatever the depth: 8 and 16 of them a unit. */
static void
mga_athena_core_scan(mystique_t *mystique)
{
    svga_t        *svga  = &mystique->svga;
    vgacore_t     *c     = (vgacore_t *) svga->vgacore;
    const uint8_t *cr    = svga->crtc;
    const uint32_t bytes = (uint32_t) ((svga->bpp + 7) >> 3);

    c->ext.fb_start = (((uint32_t) (mystique->athena.aux[0x0a] & 0x03) << 16) | (cr[0x0c] << 8) | cr[0x0d]) * bytes * 8;
    c->ext.fb_step  = cr[0x13] * bytes * 16;
}

static void
mga_athena_core_timing(svga_t *svga)
{
    mystique_t    *mystique = (mystique_t *) svga->priv;
    vgacore_t     *c        = (vgacore_t *) svga->vgacore;
    const uint8_t *cr       = svga->crtc;
    const uint8_t *aux      = mystique->athena.aux;

    if (mystique->athena.ramdac == ATHENA_RAMDAC_TVP3020)
        tvp3020_recalctimings(svga->ramdac, svga);
    else
        bt48x_recalctimings(svga->ramdac, svga);

    if (mga_athena_vgaen(mystique)) {
        const int hr256 = (aux[0x01] & 0x08) && (svga->gdcreg[5] & 0x40);

        /* Extended page enable : address bits 16 and 17 take the place of 0 and 1. */
        c->ext.c4_a16 = aux[0x01] & 0x01;
        /* CRTC extended address enable : without it 256 KB can be reached, as IBM's. */
        if (aux[0x0a] & 0x10) {
            c->ext.start_hi  = (uint32_t) (aux[0x0a] & 0x03) << 16;
            c->ext.cursor_hi = (uint32_t) (aux[0x0a] & 0x0c) << 14;
        } else
            c->ext.mem_256k = 1;
        /* HR256: 256 colours at a pixel a dot. */
        if (hr256) {
            c->ext.pix8  = 1;
            c->ext.dword = 1;
        }
        /* Interlace : the offset register holds two lines ("the logical horizontal line
           size must be double the display size"), and an inverted address bit is the odd field's line. */
        if (aux[0x0d] & 0x40) {
            c->ext.ilace    = 1;
            c->ext.row_step = cr[0x13];
        }
        return;
    }

    /* Power Graphic mode : the CRTC counts 8 pixels, zoomed or not (the zoom in X is the
       clock generator's, in Y the maximum scan line's); the VRAM's serial port feeds the RAMDAC. */
    c->dots         = 8;
    c->dot_div      = 1;
    c->skew         = 0;
    c->dscan        = !!(cr[0x09] & 0x80);
    c->ext.gfx      = 1;
    c->ext.no_pas   = 1;
    c->ext.fb_rep   = (cr[0x09] & 0x1f) + 1;
    c->ext.fb_split = 1;
    c->ext.ilace    = !!((mystique->athena.crtc_ctrl >> 3) & 3);
    if (svga->bpp == 4)
        c->ext.fb = 2;
    else {
        c->ext.fb      = 1;
        c->ext.pix8    = 3;
        c->ext.hicolor = (svga->bpp > 8) ? svga->bpp : 0;
    }
    mga_athena_core_scan(mystique);
    c->ext.chain4 = 1;
    c->ext.packed = 1;

    /* The blanking the drivers program ends in the next line (CR03 = 0): the display's inverse here. */
    c->ext.spare_disp  = 1;
    c->ext.no_border   = 1;
    c->hblank_start    = c->hdispend;
    c->hblank_end      = 0;
    c->hblank_end_mask = 0xffff;
    c->vblank_start    = c->vdispend - 1;
    c->vblank_end      = c->vtotal - 1;
    c->vblank_end_mask = 0xffff;
}

/* The I/O ports and their copy in the window: 3B4h-3BBh or 3D4h-3DBh by Misc Output bit 0, the
   auxiliary registers at 3DEh/3DFh in both (mystique_core_port()). */
static void
mga_athena_core_out(mystique_t *mystique, uint16_t addr, uint8_t val)
{
    svga_t        *svga = &mystique->svga;
    const uint16_t port = addr;
    uint8_t        old;

    if (!mystique_core_port(mystique, &addr))
        return;

    switch (addr) {
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            mga_athena_ramdac_out(mystique, addr - 0x3c8 + ((addr < 0x3c8) ? 4 : 0), val);
            break;

        case 0x3c2:
            /* The ICD2061A's serial interface is on the clock select lines: bit 2 clock, bit 3 data. */
            old = svga->miscout;
            vgacore_out(port, val, svga);
            if ((old ^ val) & 0x02)
                mga_athena_recalc_mapping(mystique);
            vgacore_catch_up(svga);
            icd2061_write(svga->clock_gen, (val >> 2) & 3);
            vgacore_recalctimings(svga);
            break;

        case 0x3cf:
            old = svga->gdcreg[6];
            vgacore_out(port, val, svga);
            if (old != svga->gdcreg[6])
                mga_athena_recalc_mapping(mystique);
            else if ((svga->gdcaddr & 15) == 5) {
                mga_athena_recalc_banks(mystique);
                vgacore_recalctimings(svga); /* HR256 goes by GR05 bit 6 */
            }
            break;

        case 0x3d5:
            vgacore_out(port, val, svga);
            if (!mga_athena_vgaen(mystique) &&
                ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d) || (svga->crtcreg == 0x13)))
                mga_athena_core_scan(mystique);
            break;

        case 0x3de:
            mystique->athena.aux_idx = val & 0x0f;
            break;
        case 0x3df:
            mga_athena_aux_write(mystique, mystique->athena.aux_idx, val);
            break;

        default:
            vgacore_out(port, val, svga);
            break;
    }
}

static uint8_t
mga_athena_core_in(mystique_t *mystique, uint16_t addr)
{
    svga_t        *svga = &mystique->svga;
    const uint16_t port = addr;

    if (!mystique_core_port(mystique, &addr))
        return 0xff;

    switch (addr) {
        case 0x3c1:
            return ((svga->attraddr & 0x1f) >= 0x15) ? 0x00 : vgacore_in(port, svga);
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            return mga_athena_ramdac_in(mystique, addr - 0x3c8 + ((addr < 0x3c8) ? 4 : 0));
        case 0x3de:
            return mystique->athena.aux_idx;
        case 0x3df:
            return mga_athena_aux_read(mystique, mystique->athena.aux_idx);
        default:
            return vgacore_in(port, svga);
    }
}

/* The Bt485's or TVP3020's cursor, taken once a frame, over the VGA's picture and the Power Graphic one. */
static int
mga_athena_core_pointer(svga_t *svga, int line, int draw)
{
    mystique_t      *mystique = (mystique_t *) svga->priv;
    const vgacore_t *c        = (const vgacore_t *) svga->vgacore;
    uint32_t         buf[64];
    int              size;
    int              row;
    int              on;

    if (mystique->core_frame != c->frame) {
        mystique->core_frame     = c->frame;
        svga->dac_hwcursor_latch = svga->dac_hwcursor;
    }
    size = svga->dac_hwcursor_latch.cur_xsize;
    row  = line - svga->dac_hwcursor_latch.y;
    on   = svga->dac_hwcursor_latch.ena && (size > 0) && (size <= 64) && (row >= 0) && (row < svga->dac_hwcursor_latch.cur_ysize);
    if (!draw)
        return on || (c->ext.fb && mystique_core_changed(svga, c));
    if (on) {
        mystique_core_get(svga, svga->dac_hwcursor_latch.x, buf, size);
        if (mystique->athena.ramdac == ATHENA_RAMDAC_TVP3020)
            tvp3020_cursor_line(svga, row, 0, buf, size);
        else
            bt48x_cursor_line(svga, row, 0, buf, size);
        mystique_core_put(svga, svga->dac_hwcursor_latch.x, buf, size);
    }
    return 1;
}

static void
mga_athena_core_init(mystique_t *mystique)
{
    svga_t    *svga = &mystique->svga;
    vgacore_t *c;

    vgacore_init(svga, VGACORE_NO_IRQ);
    c                    = (vgacore_t *) svga->vgacore;
    c->clock_hz          = mga_athena_core_clock;
    c->timing_hook       = mga_athena_core_timing;
    c->pointer           = mga_athena_core_pointer;
    c->card              = mystique;
    svga->vsync_callback = mystique_core_age; /* what the engine and the VRAM window wrote */
    mystique->core_frame = -1;
    mystique->core       = 1;
    svga->miscout        = 1;
    svga_recalctimings(svga);
}
