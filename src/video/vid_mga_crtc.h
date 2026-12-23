/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          What the Matrox cards share on the new VGA core (vid_vga_core.c):
 *          the way to the dots of a line for their pointers, the change
 *          marks of their engines, and the CRTC of the MGA-Atlas and
 *          MGA-Athena (vid_mga.c's boards and vid_mga_impression.c's).
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef VIDEO_MGA_CRTC_H
#define VIDEO_MGA_CRTC_H

/* Dot d of the display line, or NULL. */
static inline uint32_t *
mga_line_dot(svga_t *svga, int d)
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
static inline void
mga_line_get(svga_t *svga, int x, uint32_t *buf, int n)
{
    for (int i = 0; i < n; i++) {
        const uint32_t *o = mga_line_dot(svga, x + i);

        buf[i] = o ? (*o & 0xffffff) : 0;
    }
}

static inline void
mga_line_put(svga_t *svga, int x, const uint32_t *buf, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t *o = mga_line_dot(svga, x + i);

        if (o)
            *o = buf[i] & 0xffffff;
    }
}

/* The engine, the DMA, the video input and the linear aperture mark changedvram (4 KB pages for
   mon_changeframecount frames), not the core's blocks: a line whose pages are marked is drawn again. */
static inline int
mga_line_changed(const svga_t *svga, const vgacore_t *c)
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

/* At vertical retrace the change marks age a frame. In VGA modes what the engine or the linear
   aperture wrote is drawn again in full. */
static inline void
mga_marks_age(svga_t *svga)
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

/* The CPU's page in the VGA window (auxiliary 09h). With HR256 (01h bit 3) or a 256-colour shift mode
   (GR05 bit 6) it is a 64 KB page, whose bit 0 CPU A16 select (01h bit 2) replaces.
   Otherwise 18-bit addressing (0Ah bit 4) makes its bits 3:2 the plane address's 17:16, as
   MGAVESA.COM uses them in mode 104h. */
static inline uint32_t
mga_athena_vga_bank(const svga_t *svga, const uint8_t *aux)
{
    if ((aux[0x01] & 0x08) || (svga->gdcreg[5] & 0x40))
        return (uint32_t) (aux[0x09] & ((aux[0x01] & 0x04) ? 0x0e : 0x0f)) << 16;
    return (aux[0x0a] & 0x10) ? ((uint32_t) (aux[0x09] & 0x0c) << 14) : 0;
}

/* The VGA, with the auxiliary registers' extensions. */
static inline void
mga_athena_crtc_vga(svga_t *svga, const uint8_t *aux)
{
    vgacore_t *c     = (vgacore_t *) svga->vgacore;
    const int  hr256 = (aux[0x01] & 0x08) && (svga->gdcreg[5] & 0x40);

    /* Extended page enable: address bits 16 and 17 take the place of 0 and 1. */
    c->ext.c4_a16 = aux[0x01] & 0x01;
    /* CRTC extended address enable: without it 256 KB can be reached, as IBM's. */
    if (aux[0x0a] & 0x10) {
        c->ext.start_hi  = (uint32_t) (aux[0x0a] & 0x03) << 16;
        c->ext.cursor_hi = (uint32_t) (aux[0x0a] & 0x0c) << 14;
    } else
        c->ext.mem_256k = 1;
    /* HR256: 256 colours at a pixel a dot, the address counter counting 8 of them (its
       bit 7 is 1024 pixels; MGAVESA.COM sets 640 a line with an offset of 28h, and starts by 8). */
    if (hr256) {
        c->ext.pix8        = 1;
        c->ext.dword       = 1;
        c->ext.row_mul     = 4;
        c->ext.start_shift = 1;
    }
    /* MGAVESA.COM's mode 105h starts blanking with its 128th and last character (CR01 = CR02 = 7Fh):
       that one stays shown, as on the later cards (inferred). */
    if (svga->crtc[0x02] == svga->crtc[0x01])
        c->ext.spare_disp = 1;
    /* Interlace: the offset register holds two lines, and an inverted address bit is the odd field's
       line. */
    if (aux[0x0d] & 0x40) {
        c->ext.ilace   = 1;
        c->ext.row_mul = hr256 ? 2 : 1;
    }
}

/* Power Graphic mode's start address and offset count pixels whatever the depth: 8 and 16 of them a unit. */
static inline void
mga_athena_crtc_scan(svga_t *svga, const uint8_t *aux, uint32_t bytes)
{
    vgacore_t     *c  = (vgacore_t *) svga->vgacore;
    const uint8_t *cr = svga->crtc;

    c->ext.fb_start = (((uint32_t) (aux[0x0a] & 0x03) << 16) | (cr[0x0c] << 8) | cr[0x0d]) * bytes * 8;
    c->ext.fb_step  = cr[0x13] * bytes * 16;
}

/* Power Graphic mode: the CRTC counts 8 pixels, zoomed or not (the zoom in X is the
   clock generator's, in Y the maximum scan line's); the VRAM's serial port feeds the RAMDAC. */
static inline void
mga_athena_crtc_pg(svga_t *svga, const uint8_t *aux, uint32_t bytes, uint32_t crtc_ctrl)
{
    vgacore_t     *c  = (vgacore_t *) svga->vgacore;
    const uint8_t *cr = svga->crtc;

    c->dots         = 8;
    c->dot_div      = 1;
    c->skew         = 0;
    c->dscan        = !!(cr[0x09] & 0x80);
    c->ext.gfx      = 1;
    c->ext.no_pas   = 1;
    c->ext.fb_rep   = (cr[0x09] & 0x1f) + 1;
    c->ext.fb_split = 1;
    c->ext.ilace    = !!((crtc_ctrl >> 3) & 3);
    if (svga->bpp == 4)
        c->ext.fb = 2;
    else {
        c->ext.fb      = 1;
        c->ext.pix8    = 3;
        c->ext.hicolor = (svga->bpp > 8) ? svga->bpp : 0;
    }
    mga_athena_crtc_scan(svga, aux, bytes);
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

#endif /*VIDEO_MGA_CRTC_H*/
