/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Korean (KSC 5601) text on the VGA core: a line_render hook for
 *          the cards with a Hangul font ROM (Tseng ET4000 and ATI 28800
 *          based). The old core's counterpart is
 *          svga_render_text_80_ksc5601().
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>

/* One half of a Hangul (or one wide Latin) character's dots on row, from the
   font ROM or the user's characters: hi and lo are its two bytes. */
static uint8_t
ksc5601_dots(const svga_t *svga, uint8_t hi, uint8_t lo, int row)
{
    if (((hi == svga->ksc5601_udc_area_msb[0]) || (hi == svga->ksc5601_udc_area_msb[1])) && (lo > 0xa0) && (lo < 0xff))
        return fontdatksc5601_user[((hi == svga->ksc5601_udc_area_msb[1]) ? 96 : 0) + (lo & 0x7f) - 0x20].chr[row];
    if (!(lo & 0x80))
        return 0xff;
    if ((svga->ksc5601_swap_mode == 1) && (lo > 0xa0) && (lo < 0xff)) {
        if ((hi >= 0x80) && (hi < 0x99))
            hi += 0x30;
        else if ((hi >= 0xb0) && (hi < 0xc9))
            hi -= 0x30;
    }
    return fontdatksc5601[((hi & 0x7f) << 7) | (lo & 0x7f)].chr[row];
}

/* A character cell of the line: its attribute's colours, as the core draws
   text, with the dots given. */
static void
ksc5601_cell(svga_t *svga, int k, uint8_t chr, uint8_t attr, uint8_t dat, int cursor)
{
    const vgacore_t *c  = (const vgacore_t *) svga->vgacore;
    uint32_t        *o  = vgacore_char_cell(svga, k);
    int              fg = attr & 0x0f;
    int              bg = attr >> 4;
    int              last;
    uint32_t         col[2];

    if (o == NULL)
        return;
    if (svga->attrregs[0x10] & 0x08) {
        bg &= 7;
        if ((attr & 0x80) && !c->attr_blink_on)
            fg = bg;
    }
    if (cursor)
        dat = 0xff;
    col[0] = vgacore_text_rgb(svga, bg);
    col[1] = vgacore_text_rgb(svga, fg);
    last   = cursor || ((svga->attrregs[0x10] & 0x04) && ((chr & 0xe0) == 0xc0) && (dat & 1));
    for (int i = 0; i < c->dots; i++) {
        uint32_t v = col[(i < 8) ? ((dat >> (7 - i)) & 1) : last];

        for (int j = 0; j < c->dot_div; j++)
            *o++ = v;
    }
}

void
vgacore_ksc5601_line(svga_t *svga)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    int              row = c->row_scan & 0x0f; /* the font has 16 rows */

    /* Text only, and only where the core drew the display. */
    if (!c->line_active || (svga->gdcreg[0x06] & 0x01) || !(svga->attraddr & 0x20) ||
        (svga->seqregs[1] & 0x20) || !(svga->crtc[0x17] & 0x80))
        return;

    for (int k = 0; k < c->hdispend; k++) {
        uint32_t a    = vgacore_char_addr(svga, k) << 2;
        uint8_t  chr  = svga->vram[a];
        uint8_t  attr = svga->vram[a | 1];
        int      cur  = vgacore_char_cursor(svga, k);

        if ((chr & 0x80) && ((k + 1) < c->hdispend)) {
            uint32_t a2 = vgacore_char_addr(svga, k + 1) << 2;
            uint8_t  lo = svga->vram[a2];

            if ((lo | svga->ksc5601_sbyte_mask) & 0x80) {
                /* Two cells, each with its own attribute; the cursor covers both. */
                ksc5601_cell(svga, k, chr, attr, ksc5601_dots(svga, chr, lo, row), cur);
                ksc5601_cell(svga, k + 1, chr, svga->vram[a2 | 1], ksc5601_dots(svga, chr, lo, row + 16), cur);
                k++;
                continue;
            }
        }
        if ((svga->ksc5601_english_font_type >> 8) == 1)
            ksc5601_cell(svga, k, chr, attr,
                         fontdatksc5601[((svga->ksc5601_english_font_type & 0x7f) << 7) | (chr >> 1)].chr[((chr & 1) << 4) | row], cur);
    }
}
