/* Packed pixels: 16-colour and text modes are left as they are. */
#define WIDE_LOWRES_PACKED(c) (((c)->ext.pix8 || (c)->ext.hicolor || (c)->ext.fb) && !(c)->ext.pix4p && ((c)->ext.fb != 2))

/* A 320-pixel mode on 400 lines or more goes out twice as wide (vid_vga_core.c, out_rep), checked the same way on every
   card. Call it with the card showing packed pixels, any width on 400 lines or more: the card's own timing hook then
   runs with its display cut to 320 pixels after it, so that the card's own way to its pixels is the one tested. */
#ifndef VID_WIDE_LOWRES_H
#define VID_WIDE_LOWRES_H

#include <stdlib.h>
#include <string.h>

typedef struct {
    int      is_core;   /* the card runs on the new core */
    int      lines;     /* the lines shown */
    int      act_w;     /* the card's own width, */
    int      shown_w;   /* the picture's with doubling on, */
    int      narrow_w;  /* off, */
    int      few_w;     /* and with doubling on but 399 lines */
    int      same_time; /* a line takes as long */
    long     bad;       /* pixels that are not the narrow picture's, twice */
} wide_lowres_t;

static void (*wide_hook_was)(svga_t *svga);
static int wide_from;
static int wide_lines;

static void
wide_lowres_hook(svga_t *svga)
{
    vgacore_t *c = (vgacore_t *) svga->vgacore;

    wide_hook_was(svga);
    c->hdispend        = (c->hdispend * 320) / wide_from;
    c->hblank_start    = c->hdispend + 1; /* a narrow border, however wide the mode was */
    c->hblank_end      = c->htotal - 1;
    c->hblank_end_mask = 0xfff;
    if (c->vdispend < 400) { /* a short test mode */
        c->vdispend     = 480;
        c->vtotal       = 525;
        c->vsync_start  = 490;
        c->vblank_start = 484;
        c->vblank_end   = 520 & c->vblank_end_mask;
    }
    if (wide_lines && (c->vdispend > wide_lines))
        c->vdispend = wide_lines;
}

static void
wide_lowres_run(svga_t *svga, void (*run)(int), wide_lowres_t *r)
{
    vgacore_t *c       = (vgacore_t *) svga->vgacore;
    const int  was_off = disable_doubling;
    uint32_t  *narrow;
    uint64_t   t[2];

    memset(r, 0, sizeof(*r));
    if ((c == NULL) || !WIDE_LOWRES_PACKED(c) || c->ext.ilace)
        return;
    r->is_core       = 1;
    disable_doubling = 0;
    wide_hook_was    = c->timing_hook;
    wide_lines       = 0;
    wide_from        = c->act_w * c->out_rep;
    svga_recalctimings(svga);
    wide_from = c->act_w;
    if ((wide_hook_was != NULL) && (wide_from >= 320)) {
        narrow         = (uint32_t *) calloc(320 * 64, sizeof(uint32_t));
        c->timing_hook = wide_lowres_hook;

        disable_doubling = 1;
        svga_recalctimings(svga);
        vgacore_invalidate(svga);
        run(2);
        r->narrow_w = svga->monitor->mon_xsize;
        t[0]        = c->char_ticks * c->htotal;
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 320; x++)
                narrow[y * 320 + x] = svga->monitor->target_buffer->line[c->act_y + 100 + y][c->act_x + x];

        disable_doubling = 0;
        svga_recalctimings(svga);
        vgacore_invalidate(svga);
        run(2);
        r->act_w     = c->act_w;
        r->lines     = c->vdispend;
        r->shown_w   = svga->monitor->mon_xsize;
        t[1]         = c->char_ticks * c->htotal;
        r->same_time = (llabs((long long) (t[1] - t[0])) <= (long long) (c->htotal * 2));
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 640; x++)
                r->bad += svga->monitor->target_buffer->line[c->act_y + 100 + y][c->act_x * 2 + x] != narrow[y * 320 + (x >> 1)];

        wide_lines = 399;
        svga_recalctimings(svga);
        vgacore_invalidate(svga);
        run(2);
        r->few_w = svga->monitor->mon_xsize;

        c->timing_hook = wide_hook_was;
        free(narrow);
    }
    disable_doubling = was_off;
    svga_recalctimings(svga);
    vgacore_invalidate(svga);
}

#define WIDE_LOWRES_TEST(svga, run, CHECK, name)                                                                         \
    do {                                                                                                                 \
        wide_lowres_t w_;                                                                                                \
                                                                                                                         \
        wide_lowres_run(svga, run, &w_);                                                                                 \
        if (w_.is_core) {                                                                                                \
            CHECK((w_.act_w == 320) || (w_.act_w == 640), "%s: 320 pixels: the card's width is %d", name, w_.act_w);      \
            CHECK(w_.lines >= 400, "%s: 320 pixels: only %d lines", name, w_.lines);                                     \
            CHECK(w_.shown_w == 640, "%s: 320 pixels on %d lines go out %d wide, not 640", name, w_.lines, w_.shown_w);  \
            CHECK(w_.narrow_w == 320, "%s: ... with doubling off %d wide, not 320", name, w_.narrow_w);                  \
            CHECK(w_.few_w == 320, "%s: ... on 399 lines %d wide, not 320", name, w_.few_w);                             \
            CHECK(w_.same_time, "%s: ... the line's time changed", name);                                                \
            CHECK(w_.bad == 0, "%s: ... %ld of 40960 pixels are not the narrow picture's twice", name, w_.bad);          \
        }                                                                                                                \
    } while (0)

#endif /*VID_WIDE_LOWRES_H*/
