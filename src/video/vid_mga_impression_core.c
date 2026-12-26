/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Matrox Impression Plus and NEC's PC-9821A-E11 on the new
 *          VGA core (vid_vga_core.c): the hooks that give the core the
 *          clock, the Athena's CRTC (vid_mga_crtc.h), the RAMDAC and its
 *          cursor. Included by vid_mga_impression.c.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */

static double
athena_core_clock(svga_t *svga, int sel)
{
    const athena_t *athena = (const athena_t *) svga->priv;
    double          hz     = svga->getclock(sel & 3, svga->clock_gen);

    if (athena->is_e11 && bt48x_clock_doubled(svga->ramdac))
        hz *= 2.0;
    return hz;
}

static uint32_t
athena_core_bytes(const athena_t *athena)
{
    return ((athena->crtc_ctrl & 3) == 1) ? 2 : (((athena->crtc_ctrl & 3) == 2) ? 4 : 1);
}

static void
athena_core_timing(svga_t *svga)
{
    athena_t      *athena = (athena_t *) svga->priv;
    vgacore_t     *c      = (vgacore_t *) svga->vgacore;
    const uint32_t bytes  = athena_core_bytes(athena);

    if (athena->is_e11)
        bt48x_recalctimings(svga->ramdac, svga);
    else
        tvp3026_recalctimings(svga->ramdac, svga);

    if (athena->config & CFG_VGAEN) {
        mga_athena_crtc_vga(svga, athena->aux);
        return;
    }
    if ((svga->bpp < 8) || (svga->bpp == 24))
        svga->bpp = (bytes == 4) ? 32 : ((bytes == 2) ? 15 : 8);
    mga_athena_crtc_pg(svga, athena->aux, bytes, athena->crtc_ctrl);
    /* The TVP3026's palette as three gamma ramps. */
    if (!athena->is_e11 && c->ext.hicolor && svga->lut_map)
        c->ext.hicolor_lut = 1;
}

static void
athena_core_ramdac_out(athena_t *athena, uint16_t port, int rs2, int rs3, uint8_t val)
{
    svga_t   *svga = &athena->svga;
    const int rs   = (port & 3) | (rs2 ? 4 : 0) | (rs3 ? 8 : 0);
    const int type = svga->ramdac_type;

    vgacore_catch_up(svga);
    if (athena->is_e11) {
        bt48x_ramdac_out(port, rs2, rs3, val, svga->ramdac, svga);
        return;
    }
    tvp3026_ramdac_out(port, rs2, rs3, val, svga->ramdac, svga);
    if (svga->ramdac_type != type) {
        /* Index 1Eh bit 3, stored by the DAC's code: the core has the palette to convert. */
        const int now = svga->ramdac_type;

        svga->ramdac_type = type;
        vgacore_set_ramdac_type(svga, now);
    }
    if (rs == 0x00)
        athena->core_dac_idx = val;
    else if (rs == 0x05)
        vgacore_invalidate(svga);
    else if ((rs == 0x0a) && (athena->core_dac_idx != 0x06)) /* not for the cursor's control */
        vgacore_recalctimings(svga);
}

/* 3B4h-3BBh or 3D4h-3DBh by Misc Output bit 0, the auxiliary registers at 3DEh/3DFh in both. */
static int
athena_core_port(const athena_t *athena, uint16_t *addr)
{
    const int colour = athena->svga.miscout & 1;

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
athena_core_out(athena_t *athena, uint16_t addr, uint8_t val)
{
    svga_t        *svga = &athena->svga;
    const uint16_t port = addr;
    uint8_t        old;

    if (!athena_core_port(athena, &addr))
        return;

    switch (addr) {
        case 0x3c2:
            /* VATLSXX clocks the E11 synthesizer through Misc Output bits 2 (clock) and 3 (data). */
            if (athena->is_e11) {
                vgacore_catch_up(svga);
                icd2061_write(svga->clock_gen, (val >> 2) & 3);
            }
            old = svga->miscout;
            vgacore_out(port, val, svga);
            if ((old ^ val) & 0x02)
                athena_recalc_mapping(athena);
            vgacore_recalctimings(svga);
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            athena_ramdac_out(athena, addr, 0, 0, val);
            break;

        case 0x3cf:
            old = svga->gdcreg[5];
            vgacore_out(port, val, svga);
            athena_recalc_mapping(athena);
            if ((old ^ svga->gdcreg[5]) & 0x40) /* HR256 goes by it */
                vgacore_recalctimings(svga);
            break;

        case 0x3d5:
            vgacore_out(port, val, svga);
            if (!(athena->config & CFG_VGAEN) &&
                ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d) || (svga->crtcreg == 0x13)))
                mga_athena_crtc_scan(svga, athena->aux, athena_core_bytes(athena));
            break;

        case 0x3de:
            athena->aux_idx = val & 0x0f;
            break;
        case 0x3df:
            vgacore_catch_up(svga);
            athena_aux_out(athena, val);
            break;

        default:
            vgacore_out(port, val, svga);
            break;
    }
}

static uint8_t
athena_core_in(athena_t *athena, uint16_t addr)
{
    svga_t        *svga = &athena->svga;
    const uint16_t port = addr;

    if (!athena_core_port(athena, &addr))
        return 0xff;

    switch (addr) {
        case 0x3c7:
            /* Beige: the VGA's DAC state (0 after a write index, 3 after a read one), not the
               RAMDAC's address register, which stays in the RAMDAC's own window. The boards'
               BIOSes save the DAC by its bit 0 (INT 10h, 1C01h). */
            return svga->dac_status;
        case 0x3c6:
        case 0x3c8:
        case 0x3c9:
            return athena_ramdac_in(athena, addr, 0, 0);
        case 0x3de:
            return athena->aux_idx;
        case 0x3df:
            return athena_aux_in(athena);
        default:
            return vgacore_in(port, svga);
    }
}

/* The RAMDAC's cursor and the TVP3026's colour key, taken once a frame. */
static int
athena_core_pointer(svga_t *svga, int line, int draw)
{
    athena_t        *athena = (athena_t *) svga->priv;
    const vgacore_t *c      = (const vgacore_t *) svga->vgacore;
    int              size;
    int              row;
    int              on;
    int              key;

    if (athena->core_frame != c->frame) {
        athena->core_frame       = c->frame;
        svga->dac_hwcursor_latch = svga->dac_hwcursor;
    }
    size = svga->dac_hwcursor_latch.cur_xsize;
    row  = line - svga->dac_hwcursor_latch.y;
    on   = svga->dac_hwcursor_latch.ena && (size > 0) && (size <= 64) && (row >= 0) && (row < svga->dac_hwcursor_latch.cur_ysize);
    key  = (c->ext.fb == 1) && !athena->is_e11 && tvp3026_color_key_active(svga);
    if (!draw)
        return on || key || (c->ext.fb && mga_line_changed(svga, c));
    if (key) {
        uint32_t  buf[2048];
        const int w = c->hdispend * 8;
        const int n = (w > 2048) ? 2048 : w;

        tvp3026_color_key_px(svga, (c->ma_line << 2) + (uint32_t) c->line_pan, buf, n);
        mga_line_put(svga, 0, buf, n);
    }
    if (on) {
        uint32_t buf[64];

        mga_line_get(svga, svga->dac_hwcursor_latch.x, buf, size);
        if (athena->is_e11)
            bt48x_cursor_line(svga, row, 0, buf, size);
        else
            tvp3026_cursor_line(svga, row, 0, buf, size);
        mga_line_put(svga, svga->dac_hwcursor_latch.x, buf, size);
    }
    return 1;
}

static void
athena_core_init(athena_t *athena)
{
    svga_t    *svga = &athena->svga;
    vgacore_t *c;

    vgacore_init(svga, VGACORE_NO_IRQ);
    c                    = (vgacore_t *) svga->vgacore;
    c->clock_hz          = athena_core_clock;
    c->timing_hook       = athena_core_timing;
    c->pointer           = athena_core_pointer;
    c->card              = athena;
    svga->vsync_callback = mga_marks_age;
    athena->core_frame   = -1;
    athena->core         = 1;
    svga_recalctimings(svga);
}
