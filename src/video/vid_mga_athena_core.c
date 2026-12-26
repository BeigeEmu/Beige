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
 *          RAMDACs' cursors. Included by vid_mga.c after vid_mga_core.c;
 *          the chip's CRTC is in vid_mga_crtc.h.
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

static uint32_t
mga_athena_core_bytes(const mystique_t *mystique)
{
    return (uint32_t) ((mystique->svga.bpp + 7) >> 3);
}

static void
mga_athena_core_timing(svga_t *svga)
{
    const mystique_t *mystique = (const mystique_t *) svga->priv;

    if (mystique->athena.ramdac == ATHENA_RAMDAC_TVP3020)
        tvp3020_recalctimings(svga->ramdac, svga);
    else
        bt48x_recalctimings(svga->ramdac, svga);

    if (mga_athena_vgaen(mystique))
        mga_athena_crtc_vga(svga, mystique->athena.aux);
    else
        mga_athena_crtc_pg(svga, mystique->athena.aux, mga_athena_core_bytes(mystique), mystique->athena.crtc_ctrl);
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
                mga_athena_crtc_scan(svga, mystique->athena.aux, mga_athena_core_bytes(mystique));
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
        case 0x3c7:
            /* Beige: the VGA's DAC state (0 after a write index, 3 after a read one), not the
               RAMDAC's address register, which stays in the RAMDAC's own window. The boards'
               BIOSes save the DAC by its bit 0 (INT 10h, 1C01h). */
            return svga->dac_status;
        case 0x3c6:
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
        return on || (c->ext.fb && mga_line_changed(svga, c));
    if (on) {
        mga_line_get(svga, svga->dac_hwcursor_latch.x, buf, size);
        if (mystique->athena.ramdac == ATHENA_RAMDAC_TVP3020)
            tvp3020_cursor_line(svga, row, 0, buf, size);
        else
            bt48x_cursor_line(svga, row, 0, buf, size);
        mga_line_put(svga, svga->dac_hwcursor_latch.x, buf, size);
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
    svga->vsync_callback = mga_marks_age; /* what the engine and the VRAM window wrote */
    mystique->core_frame = -1;
    mystique->core       = 1;
    svga->miscout        = 1;
    svga_recalctimings(svga);
}
