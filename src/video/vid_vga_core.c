/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The VGA/EGA core: IBM's EGA and VGA from their technical
 *          references (see vid_vga_core.h for what it is and why).
 *
 *          References: IBM PC Technical Reference Options and Adapters
 *          Vol. 2 (EGA, Apr 1984), IBM PS/2 Hardware Interface Technical
 *          Reference (VGA, May 1988), IBM Video Subsystems 42G2193 (1992).
 *          Their rules, with page citations, are in Reports\VGA core - IBM
 *          EGA and VGA rules 2026-12-18.md.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/pic.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_8514a.h>
#include <beige/vid_xga.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include "cpu.h"

#ifdef ENABLE_VGACORE_LOG
int vgacore_do_log = ENABLE_VGACORE_LOG;

static void
vgacore_log(const char *fmt, ...)
{
    va_list ap;

    if (vgacore_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define vgacore_log(fmt, ...)
#endif

#define CORE(s)   ((vgacore_t *) (s)->vgacore)
#define IS_EGA(c) ((c)->flags & VGACORE_EGA)

#define VIS_MAX_H 4096 /* characters per line the visibility tables hold: 9-bit counts, widened by ext.hmul */
#define VIS_MAX_V 4096 /* lines per frame */

/* What the serializer needs that does not change within one draw_chars()
   call: the registers it reads are only written after a catch-up, which ends
   the call (ser_ctx_build() runs at the start of each). */
typedef struct ser_ctx_t {
    int      row;       /* row scan */
    int      cshift;    /* address counter clocked every 2nd/4th character */
    int      sload;     /* SR01 bit 2 shift load */
    int      swap;      /* ... and the second character shows the odd planes */
    int      mode;      /* 0 text, 1 256-colour shift, 2 interleaved, 3 planar */
    int      col8;      /* AR10 bit 6: 8-bit colour */
    int      dots9;
    uint32_t pmask;     /* plane_mask() */
    /* Text. */
    uint32_t font_a;    /* character map offset for attribute bit 3 set */
    uint32_t font_b;    /* ... and clear */
    int      blink_en;
    int      blink_off; /* blinking characters show the background now */
    int      ul_row;    /* this row is the underline row */
    int      cur_row;   /* the cursor shows on this row */
    uint32_t cursor;    /* cursor address */
    int      lg;        /* AR10 bit 2: line graphics ninth dot */
} ser_ctx_t;

/* What a scanline was drawn from, to skip drawing it again when nothing it
   shows has changed (the old core's changed-memory test, made exact). */
#define VC_BUCKETS 1024 /* plane memory in 1024 blocks ... */
#define VC_FONT    64   /* ... and planes 2 and 3 in 64 again, for the character maps */
#define VC_RANGES  4
typedef struct line_rec_t {
    uint64_t gen;      /* line_ctr when drawn, 0: never */
    uint64_t reg_gen;  /* reg_gen then */
    uint64_t font;     /* text: the blocks of planes 2 and 3 its character maps are in */
    uint64_t cur_gen;  /* cur_gen then */
    uint32_t ma_line;
    uint32_t ma_top;   /* ma_hi then */
    uint32_t ma_lo;    /* text: its first and last character's address counter (lo > hi: none) */
    uint32_t ma_hi;
    uint16_t lo[VC_RANGES]; /* the memory blocks it read, from lo to hi */
    uint16_t hi[VC_RANGES];
    uint8_t  ranges;
    uint8_t  fmask;    /* the flags it depends on */
    int      line_y;
    uint8_t  row_scan;
    uint8_t  pan;
    uint8_t  flags;    /* line_active, cursor and attribute blink phases */
    uint8_t  last_idx; /* attribute output of its last dot */
    uint8_t  ptr;      /* the card's pointer was on it */
} line_rec_t;

/* Per-card tables that do not fit the header (sized at init). */
typedef struct vgacore_priv_t {
    line_rec_t lrec[VIS_MAX_V];
    uint64_t   bucket_gen[VC_BUCKETS]; /* line_ctr at the last CPU write into each block */
    uint64_t   font_gen[VC_FONT];      /* ... into its plane 2 or 3 */
    uint64_t   line_ctr;  /* counts scanlines (from 1) */
    uint64_t   reg_gen;   /* counts changes to anything but memory */
    uint64_t   cur_gen;   /* ... to the text cursor's registers, which only its lines show */
    uint64_t   line_cur_gen; /* cur_gen when the current line started */
    int        bucket_shift;
    int        font_shift;
    int        ptr_line;  /* the card's pointer is on the current line */
    int        line_skip; /* the current line is the same as last time: not drawn */
    uint32_t   skip_lo;   /* ... and the memory blocks whose writes can change that, */
    uint32_t   skip_span; /* ... from skip_lo to skip_lo + skip_span */
    int        no_skip;   /* BEIGE_VGA_NO_SKIP: draw every line */
    uint64_t   line_reg_gen; /* reg_gen when the current line started */
    uint8_t    line_attr; /* text: the attributes on the current line ORed (80h when not known) */
    uint64_t   pair[256]; /* two 4-bit pixels' colours, the left one in the low half, for the colours in ... */
    uint32_t   pair_of[16];
    int        pair_ok;
    ser_ctx_t sx;
    uint8_t   ac_lut[16]; /* ac_lookup() of each 4-bit value */
    uint8_t   acg_lut[16]; /* ... for graphics, which may blink */
    int       acg_plain;   /* ... its low nibbles are the values themselves */
    int       vs_lo;      /* vertical retrace, in counter units (CR17 bit 2) */
    int       vs_hi;
    uint8_t hvis[VIS_MAX_H]; /* character h of a line is not blanked */
    uint8_t vvis[VIS_MAX_V]; /* line v of a frame is not blanked */
    int     vrow[VIS_MAX_V]; /* output row of line v, or -1 */
    uint8_t ser[2][16];      /* serializer cache: two characters' attribute outputs */
    int     ser_k[2];        /* which display characters they hold (-1: none) */
    int     last_idx;        /* attribute output of the last dot drawn (Input Status 1 bits 4-5) */
    int     vdouble;         /* EGA 200-line modes (and ext.vdouble): each line output twice (aspect) */
    int     frame_lines;     /* output rows of this frame drawn so far */
    int     blit_pending;
    int     buf_waited;      /* this frame has waited for the screen buffer (see buffer_wait()) */
    uint64_t blit_time;      /* when the last frame was shown */
} vgacore_priv_t;

static vgacore_priv_t *
core_priv(vgacore_t *c)
{
    return (vgacore_priv_t *) c->frame_priv_internal;
}

int
vgacore_env_override(void)
{
    const char *e = getenv("BEIGE_VGA_LEGACY_CORE");

    return ((e == NULL) || (e[0] == '\0')) ? -1 : (e[0] != '0');
}

/* Cards ask when they are made, so the preference takes effect at the next
   hard reset. */
int
vgacore_legacy_forced(void)
{
    int env = vgacore_env_override();

    return (env >= 0) ? env : !!vga_legacy_core;
}

/* ---------------------------------------------------------------------------
   Colours
   ------------------------------------------------------------------------- */

static inline uint32_t border_out(svga_t *svga, vgacore_t *c);

static void
dac_update(svga_t *svga, int idx)
{
    vgacore_t *c = CORE(svga);

    if (svga->ramdac_type == RAMDAC_8BIT)
        svga->pallook[idx] = makecol32(svga->vgapal[idx].r, svga->vgapal[idx].g, svga->vgapal[idx].b);
    else
        svga->pallook[idx] = makecol32(video_6to8[svga->vgapal[idx].r & 0x3f],
                                       video_6to8[svga->vgapal[idx].g & 0x3f],
                                       video_6to8[svga->vgapal[idx].b & 0x3f]);
    c->pal_dirty = 1;
}

/* A DAC that can take 8 bits a colour (RAMDAC_8BIT) or 6. */
void
vgacore_set_ramdac_type(svga_t *svga, int type)
{
    vgacore_t *c = CORE(svga);

    if (svga->ramdac_type == type)
        return;
    vgacore_catch_up(svga);
    svga->ramdac_type = type;
    for (int i = 0; i < 256; i++)
        dac_update(svga, i);
    svga->overscan_color = border_out(svga, c);
    vgacore_invalidate(svga);
}

/* The EGA's six colour outputs (P0-P5: B G R b g r) as the monitor in use
   shows them. A 200-line mode (positive vertical sync, Misc Output bit 7
   clear) makes the Enhanced Color Display act as the Color Display: P4 is
   then the intensity, and colour 6 is brown. */
static void
ega_build_pal(svga_t *svga)
{
    vgacore_t *c      = CORE(svga);
    int        line200 = !(svga->miscout & 0x80) || (c->ega_monitor == VGACORE_MON_CD);

    for (int p = 0; p < 64; p++) {
        int r;
        int g;
        int b;

        if (c->ega_monitor == VGACORE_MON_MD) {
            /* P3 video, P4 intensity. */
            static const uint32_t mono[3][3] = {
                { 0xafb3b0, 0x7a8183, 0xfffded }, /* white: video, intensity only, both */
                { 0x08c72c, 0x048a20, 0x34ff5d }, /* green */
                { 0xef7900, 0xb24d00, 0xffe334 }  /* amber */
            };
            int lvl = (p >> 3) & 3;
            int m   = (c->mono_color >= 0 && c->mono_color <= 2) ? c->mono_color : 0;

            c->ega_pal[p] = lvl ? (mono[m][lvl - 1] | 0xff000000) : makecol32(0, 0, 0);
            continue;
        }
        if (line200) {
            int i = (p >> 4) & 1;

            r = ((p >> 2) & 1) * 0xaa + i * 0x55;
            g = ((p >> 1) & 1) * 0xaa + i * 0x55;
            b = (p & 1) * 0xaa + i * 0x55;
            if ((p & 0x17) == 0x06) /* brown */
                g = 0x55;
        } else {
            r = ((p >> 2) & 1) * 0xaa + ((p >> 5) & 1) * 0x55;
            g = ((p >> 1) & 1) * 0xaa + ((p >> 4) & 1) * 0x55;
            b = (p & 1) * 0xaa + ((p >> 3) & 1) * 0x55;
        }
        c->ega_pal[p] = makecol32(r, g, b);
    }
    /* A card's own monitor (a laptop's panel) in place of IBM's. */
    if (c->ega_pal_src[line200 ? 0 : 1]) {
        for (int p = 0; p < 64; p++)
            c->ega_pal[p] = c->ega_pal_src[line200 ? 0 : 1][p];
    }
    c->pal_dirty = 1;
}

/* An attribute controller output (8-bit DAC index on the VGA, 6 colour
   lines on the EGA) to RGB. */
static inline uint32_t
out_rgb(svga_t *svga, vgacore_t *c, uint8_t idx)
{
    if (IS_EGA(c))
        return c->ega_pal[idx & 0x3f];
    return svga->pallook[c->ext.lut_base + (idx & svga->dac_mask)];
}

/* Bytes a pixel of a high colour DAC takes (ext.hicolor): 32 has a fourth that does not show. */
static inline int
hicolor_bytes(const vgacore_t *c)
{
    return (c->ext.hicolor == 32) ? 4 : ((c->ext.hicolor == 24) ? 3 : ((c->ext.hicolor == 8) ? 1 : 2));
}

/* Are its pixels more than a look-up in video_15to32[] or video_16to32[], or their bytes as they are? */
static inline int
hicolor_odd(const vgacore_t *c)
{
    return c->ext.hicolor_lut || c->ext.hicolor_rgb || c->ext.hicolor_mix || (c->ext.hicolor == 8);
}

/* Its pixel, from those bytes: past the mask, and past the palette unless
   the DAC corrects the gamma with it. */
static inline uint32_t
hicolor_rgb(const svga_t *svga, const vgacore_t *c, const uint8_t *b)
{
    uint16_t v;
    uint8_t  ri;
    uint8_t  gi;
    uint8_t  bi;

    if (c->ext.hicolor == 8)
        return c->ext.hicolor_rgb ? video_8togs[b[0]] : video_8to32[b[0]];
    v = b[0] | (b[1] << 8);
    if (c->ext.hicolor_mix && (v & 0x8000))
        return svga->pallook[c->ext.lut_base + (b[0] & svga->dac_mask)];
    if (!c->ext.hicolor_lut) {
        if (c->ext.hicolor >= 24)
            return (c->ext.hicolor_rgb == 3) ? makecol32(b[3], b[2], b[1])
                   : ((c->ext.hicolor_rgb == 2) ? makecol32(b[1], b[0], b[2])
                                                : (c->ext.hicolor_rgb ? makecol32(b[0], b[1], b[2]) : makecol32(b[2], b[1], b[0])));
        return (c->ext.hicolor == 15) ? video_15to32[v] : video_16to32[v];
    }
    if ((c->ext.hicolor_lut == 3) && (c->ext.hicolor < 24)) {
        /* Each LUT indexed by its field's own value (the Matrox DACs' gamma, XMISCCTRL RAMCS). */
        if (c->ext.hicolor == 16) {
            ri = (v >> 11) & 0x1f;
            gi = (v >> 5) & 0x3f;
        } else {
            ri = (v >> 10) & 0x1f;
            gi = (v >> 5) & 0x1f;
        }
        bi = v & 0x1f;
        return (svga->pallook[ri] & 0xff0000) | (svga->pallook[gi] & 0x00ff00) | (svga->pallook[bi] & 0x0000ff);
    }
    if (c->ext.hicolor >= 24) {
        ri = b[(c->ext.hicolor_rgb == 3) ? 3 : ((c->ext.hicolor_rgb == 2) ? 1 : (c->ext.hicolor_rgb ? 0 : 2))];
        gi = b[(c->ext.hicolor_rgb == 3) ? 2 : ((c->ext.hicolor_rgb == 2) ? 0 : 1)];
        bi = b[(c->ext.hicolor_rgb == 3) ? 1 : (c->ext.hicolor_rgb ? 2 : 0)];
    } else if (c->ext.hicolor == 16) {
        ri = (v >> 8) & 0xf8;
        gi = (v >> 3) & 0xfc;
        bi = (v << 3) & 0xf8;
    } else {
        ri = (v >> 7) & 0xf8;
        gi = (v >> 2) & 0xf8;
        bi = (v << 3) & 0xf8;
    }
    if ((c->ext.hicolor_lut == 2) && (c->ext.hicolor < 24)) {
        /* A 5- or 6-bit field widened to 8 bits by repeating its top bits (the S3 Savage's). */
        ri |= ri >> 5;
        gi |= (c->ext.hicolor == 16) ? (gi >> 6) : (gi >> 5);
        bi |= bi >> 5;
    }
    const uint32_t *pl = svga->pallook + c->ext.lut_base;

    return (pl[ri] & 0xff0000) | (pl[gi] & 0x00ff00) | (pl[bi] & 0x0000ff);
}

/* ---------------------------------------------------------------------------
   Attribute controller
   ------------------------------------------------------------------------- */

/* A 4-bit colour through the palette. */
static inline uint8_t
ac_palette(svga_t *svga, vgacore_t *c, uint8_t v)
{
    uint8_t p = svga->attrregs[v & 0x0f] & 0x3f;

    if (IS_EGA(c))
        return p;
    if (svga->attrregs[0x10] & 0x80)
        p = (p & 0x0f) | ((svga->attrregs[0x14] & 0x03) << 4);
    return p | ((svga->attrregs[0x14] & 0x0c) << 4);
}

/* A 4-bit pixel value through the colour plane enable and the palette. */
static inline uint8_t
ac_lookup(svga_t *svga, vgacore_t *c, uint8_t v)
{
    return ac_palette(svga, c, v & svga->attrregs[0x12]);
}

/* The border (overscan) colour: AR11 itself goes to the DAC (VGA) or the
   monitor (EGA), not through the palette. */
static inline uint8_t
border_idx(svga_t *svga, vgacore_t *c)
{
    if (c->ext.no_border)
        return 0;
    return IS_EGA(c) ? (svga->attrregs[0x11] & 0x3f) : svga->attrregs[0x11];
}

static inline uint32_t
border_out(svga_t *svga, vgacore_t *c)
{
    return c->ext.own_border ? c->ext.border_rgb : out_rgb(svga, c, border_idx(svga, c));
}

/* ---------------------------------------------------------------------------
   Display memory addressing (CRTC side)
   ------------------------------------------------------------------------- */

static inline uint32_t
plane_mask(svga_t *svga)
{
    return ((CORE(svga)->ext.mem_256k ? (256 << 10) : svga->vram_max) >> 2) - 1;
}

/* More memory than IBM's 256 KB. */
static inline int
big_mem(svga_t *svga)
{
    return (svga->vram_max > (256 << 10)) && !CORE(svga)->ext.mem_256k;
}

/* The same for a card with a memory organization of its own (ext.mem_org):
   cpu_offset()'s side is org_chain4() and org_oddeven(). Western Digital's
   tables, WD90C30 data book tables 12-15 and PVGA1A data sheet 8.2. */
static uint32_t
org_maddr(const svga_t *svga, int org, uint32_t ma)
{
    uint8_t cr17 = svga->crtc[0x17];

    if (org == VGACORE_ORG_V7) {
        uint32_t bank = ma & 0x30000;

        if (CORE(svga)->ext.org_v7 & VGACORE_V7_WORD8)
            return ma; /* char_ma() has it doubled */
        if (svga->crtc[0x14] & 0x40)
            return bank | ((ma << 2) & 0xfffc) | ((ma >> ((CORE(svga)->ext.org_v7 & VGACORE_V7_EXT256) ? 14 : 12)) & 3);
        if (!(cr17 & 0x40))
            return bank | ((ma << 1) & 0xfffe) | ((ma >> ((cr17 & 0x20) ? 15 : 13)) & 1);
        return ma;
    }
    if (svga->crtc[0x14] & 0x40) {
        if (CORE(svga)->ext.packed && (org != VGACORE_ORG_IBM))
            return ma;
        switch (org) {
            case VGACORE_ORG_IBM:
                return ((ma << 2) & 0xfffc) | ((ma >> 12) & 3);
            case VGACORE_ORG_WD256:
                return ((ma << 2) & 0xfffc) | ((ma >> 14) & 3);
            case VGACORE_ORG_WD512:
                return ((ma << 2) & 0xfffc) | ((ma >> 14) & 3) | (ma & 0x10000);
            default:
                return ((ma << 2) & 0x3fffc) | ((ma >> 16) & 3);
        }
    }
    if (!(cr17 & 0x40)) {
        switch (org) {
            case VGACORE_ORG_IBM:
                return ((ma << 1) & 0xfffe) | ((ma >> ((cr17 & 0x20) ? 15 : 13)) & 1);
            case VGACORE_ORG_WD256:
                return ((ma << 1) & 0xfffe) | ((ma >> 15) & 1);
            case VGACORE_ORG_WD512:
                return ((ma << 1) & 0xfffe) | ((ma >> 15) & 1) | (ma & 0x10000);
            default:
                return ((ma << 1) & 0x3fffe) | ((ma >> (CORE(svga)->ext.org_a16 ? 15 : 17)) & 1);
        }
    }
    return (org == VGACORE_ORG_IBM) ? (ma & 0xffff) : ma;
}

static uint32_t
org_chain4(const vgacore_t *c, uint32_t off)
{
    if (c->ext.packed && (c->ext.mem_org != VGACORE_ORG_IBM) && (c->ext.mem_org != VGACORE_ORG_V7))
        return off >> 2;
    switch (c->ext.mem_org) {
        case VGACORE_ORG_V7:
            {
                uint32_t lo = (off >> ((c->ext.org_v7 & (VGACORE_V7_EXT256 | VGACORE_V7_SEQ4)) ? 16 : 14)) & 3;

                off = (off & 0xfffc) | ((off >> 2) & 0x30000);
                return (c->ext.org_v7 & VGACORE_V7_SEQ4) ? ((off & 0x30000) | ((off & 0xfffc) >> 2) | (lo << 14)) : (off | lo);
            }
        case VGACORE_ORG_IBM:
            return (off & 0xfffc) | ((off >> 14) & 3);
        case VGACORE_ORG_WD256:
            return (off & 0xfffc) | ((off >> 16) & 3);
        case VGACORE_ORG_WD512:
            return (off & 0xfffc) | ((off >> 16) & 3) | ((off >> 2) & 0x10000);
        default:
            return (off & 0x3fffc) | ((off >> 18) & 3);
    }
}

static uint32_t
org_oddeven(const svga_t *svga, const vgacore_t *c, uint32_t off)
{
    int      org = c->ext.mem_org;
    uint32_t hi  = ((org == VGACORE_ORG_WD1M) && !c->ext.org_a16) ? ((off >> 18) & 1) : ((off >> 16) & 1);

    if (org == VGACORE_ORG_V7) {
        uint32_t bank = (off >> 2) & 0x30000;

        return bank | ((c->ext.org_v7 & VGACORE_V7_SEQ2) ? (((off & 0xfffe) >> 1) | (hi << 15)) : ((off & 0xfffe) | hi));
    }

    if (c->ext.oe_page || ((org == VGACORE_ORG_IBM) && (svga->gdcreg[0x06] & 0x0c)))
        hi = !(svga->miscout & 0x20);
    if (org == VGACORE_ORG_WD1M)
        return (off & 0x3fffe) | hi;
    return (off & 0xfffe) | hi | ((org == VGACORE_ORG_WD512) ? ((off >> 1) & 0x10000) : 0);
}

/* The memory address the CRTC presents for address counter value ma on
   row scan row: word/byte/doubleword mode (CR17 bit 6, CR14 bit 6), the
   address wrap bit (CR17 bit 5) and the CGA/Hercules row scan
   substitutions (CR17 bits 0-1). */
static inline uint32_t
crtc_maddr(svga_t *svga, vgacore_t *c, uint32_t ma, int row)
{
    uint8_t  cr17 = svga->crtc[0x17];
    uint32_t a;

    if (c->ext.fb) {
        if (c->ext.fb_mapped && c->fb_map)
            ma = c->fb_map(svga, ma);
        return ma & (c->ext.fb_mask ? c->ext.fb_mask : plane_mask(svga));
    }
    ma &= c->ext.ma_mask;
    if (c->ext.ma_wrap)
        ma = c->ma_hi | (ma & 0xffff);
    if (c->ext.ma_add)
        ma = (ma + c->ext.ma_add) & (c->ext.ma_19 ? 0x7ffff : 0x3ffff);
    if (c->ext.mem_org)
        a = org_maddr(svga, c->ext.mem_org, ma);
    else if (!IS_EGA(c) && ((svga->crtc[0x14] & 0x40) || c->ext.col8 || c->ext.dword)) {
        if ((c->flags & VGACORE_PACKED_C4) || (c->ext.packed == 1))
            a = ma; /* as chain 4 stores it: chain4_offset() */
        else {
            a = (ma << 2) | ((ma >> 12) & 3);
            /* An SVGA card's memory past 256 KB: the CPU side's chain 4 layout
               (chain4_offset()). */
            if (c->ext.c4_a16)
                a = ((ma & 0x3fff) << 2) | ((ma >> 14) & 3) | (ma & ~0xffffu);
            else if (big_mem(svga))
                a = ((ma & 0x3fff) << 2) | (((ma >> 12) ^ (ma >> 14)) & 3) | (ma & ~0xffffu);
        }
    } else if (!(cr17 & 0x40))
        a = (ma << 1) | ((cr17 & 0x20) ? ((ma >> 15) & 1) : ((ma >> 13) & 1));
    else
        a = ma;

    if (!(cr17 & 0x01))
        a = (a & ~0x2000) | ((row & 1) << 13);
    if (!(cr17 & 0x02))
        a = (a & ~0x4000) | ((row & 2) << 13);
    if (c->ext.ma_wrap == 2)
        a = (((cr17 & 0x40) || (svga->crtc[0x14] & 0x40)) ? c->ma_hi : (c->ma_hi << 1)) | (a & 0xffff);

    return (a + c->ext.disp_add) & plane_mask(svga);
}

static inline uint32_t
vram_planes(svga_t *svga, uint32_t off)
{
    uint32_t v;

    memcpy(&v, &svga->vram[off << 2], 4);
    return v;
}

/* The memory the display reads: vram[], or the card's fb_mem in frame buffer mode. */
static inline const uint8_t *
disp_mem(const svga_t *svga, const vgacore_t *c)
{
    return (c->ext.fb && c->fb_mem) ? c->fb_mem : svga->vram;
}

/* A display read of address off: as vram_planes(), its bytes in the order ext.fb_swap says. */
static inline uint32_t
disp_planes(svga_t *svga, const vgacore_t *c, uint32_t off)
{
    uint32_t v;

    memcpy(&v, &disp_mem(svga, c)[off << 2], 4);

    if (__builtin_expect(c->ext.fb_swap, 0)) {
        if (c->ext.fb_swap & 2)
            v = (v >> 16) | (v << 16);
        if (c->ext.fb_swap & 1)
            v = ((v >> 8) & 0x00ff00ffu) | ((v << 8) & 0xff00ff00u);
    }
    return v;
}

/* ---------------------------------------------------------------------------
   Beam and timing
   ------------------------------------------------------------------------- */

static void vgacore_setup_line(svga_t *svga);

static uint128_t
line_time(vgacore_t *c)
{
    return (uint128_t) c->char_ticks * (uint128_t) (c->htotal > 0 ? c->htotal : 1) + (uint128_t) (int128_t) c->line_extra;
}

/* The character clock the beam is on in the current line. */
static int
beam_hc(svga_t *svga)
{
    vgacore_t *c   = CORE(svga);
    uint128_t  now = timer_get_now_u64();
    uint128_t  dt;
    uint64_t   hc;

    if ((now <= c->line_start_full) || !c->char_ticks)
        return 0;
    dt = now - c->line_start_full;
    /* Within a line dt fits 64 bits: a 64-bit divide, not the 128-bit
       library call (status reads come here at every poll). */
    if (!(uint64_t) (dt >> 64))
        hc = (uint64_t) dt / c->char_ticks;
    else
        hc = (uint64_t) (dt / c->char_ticks);
    if (hc >= (uint64_t) c->htotal)
        hc = c->htotal; /* the line's end event is due */
    return (int) hc;
}

/* The frame buffer's line the beam is on: an interlaced field's are every other one, and
   double scanned (dscan) each shows twice. */
static inline uint32_t
fb_row(const vgacore_t *c)
{
    const uint32_t rep = (c->ext.fb_rep > 1) ? (uint32_t) c->ext.fb_rep : 1;

    if (c->ext.ilace)
        return ((((uint32_t) c->vc << 1) | (uint32_t) c->field) >> (c->ext.fb_half ? 1 : 0)) / rep;
    return ((uint32_t) c->vc >> ((c->dscan || c->ext.fb_half) ? 1 : 0)) / rep;
}

/* The byte address a frame buffer line starts at: from the latched start, or with ext.fb_split from
   0 on the lines after the line compare. */
static inline uint32_t
fb_addr(const vgacore_t *c)
{
    if (c->ext.fb_split && (c->vc > c->line_compare)) {
        uint32_t vc = (uint32_t) (c->vc - c->line_compare - 1);

        if (c->ext.ilace)
            return ((vc << 1) | (uint32_t) c->field) * c->ext.fb_step;
        return ((vc >> (c->dscan ? 1 : 0)) / ((c->ext.fb_rep > 1) ? (uint32_t) c->ext.fb_rep : 1U)) * c->ext.fb_step;
    }
    return c->fb_latch + fb_row(c) * c->ext.fb_step;
}

/* The address counter for display character k of the current line. */
static inline uint32_t
char_ma(const vgacore_t *c, const ser_ctx_t *x, int k)
{
    if (c->ext.pix8 == 3)
        return c->ma_line + (uint32_t) k * ((c->ext.hicolor ? hicolor_bytes(c) : 1) << 1);
    if (c->ext.pix8)
        return (c->ma_line << ((c->ext.org_v7 & VGACORE_V7_WORD8) ? 1 : 0)) + ((c->ext.pix8 == 2) ? (uint32_t) k : ((uint32_t) k << 1));
    if (c->ext.pix2)
        return c->ma_line + ((uint32_t) k >> 1);
    if (x->sload && c->ext.sload_ma && !x->cshift)
        return c->ma_line + ((uint32_t) k >> 1);
    return c->ma_line + ((uint32_t) (x->sload ? (k & ~1) : k) >> x->cshift);
}

uint32_t
vgacore_char_addr(svga_t *svga, int k)
{
    vgacore_t      *c = CORE(svga);

    return crtc_maddr(svga, c, char_ma(c, &core_priv(c)->sx, k), c->row_scan);
}

uint32_t
vgacore_char_ma(svga_t *svga, int k)
{
    vgacore_t *c = CORE(svga);

    return char_ma(c, &core_priv(c)->sx, k);
}

uint32_t *
vgacore_char_cell(svga_t *svga, int k)
{
    vgacore_t      *c = CORE(svga);
    vgacore_priv_t *p = core_priv(c);
    int             h = k + c->skew;
    int             dpc = c->dots * c->dot_div;
    int             col;

    if ((k < 0) || (k >= c->hdispend) || (h < 0) || (h >= c->htotal) || !p->hvis[h])
        return NULL;
    col = (h - c->vis_hstart + c->htotal) % c->htotal;
    if ((col * dpc + dpc) > VGACORE_LINE_MAX)
        return NULL;
    return &c->line_buf[col * dpc];
}

int
vgacore_char_cursor(svga_t *svga, int k)
{
    vgacore_t       *c = CORE(svga);
    const ser_ctx_t *x = &core_priv(c)->sx;

    return x->cur_row && (char_ma(c, x, k) == x->cursor);
}

uint32_t
vgacore_idx_rgb(svga_t *svga, uint8_t idx)
{
    return out_rgb(svga, CORE(svga), idx);
}

uint32_t
vgacore_text_rgb(svga_t *svga, int colour)
{
    vgacore_t *c = CORE(svga);

    return out_rgb(svga, c, core_priv(c)->ac_lut[colour & 0x0f]);
}

void
vgacore_beam(svga_t *svga, int *hc, int *vc)
{
    if (hc)
        *hc = beam_hc(svga);
    if (vc)
        *vc = CORE(svga)->vc;
}

int
vgacore_vretrace(svga_t *svga)
{
    const vgacore_t      *c = CORE(svga);
    const vgacore_priv_t *p = core_priv((vgacore_t *) c);
    const int             n = c->vc / (((svga->crtc[0x17] & 0x04) && !c->ext.fb) ? 2 : 1);

    return (n >= p->vs_lo) && (n < p->vs_hi);
}

/* The first counter value after start (going round total) whose low bits
   (mask) equal endval: where a blank or sync that started at start ends. */
static int
end_after(int start, int endval, int mask, int limit)
{
    int n = start + 1;

    for (int i = 0; i <= mask; i++, n++) {
        if ((n & mask) == (endval & mask))
            return n;
    }
    (void) limit;
    return n;
}

/* Which characters of a line (or lines of a frame) are not blanked: blanking
   starts when the counter equals start and ends when its low bits equal end.
   The counter runs 0..total-1 and blanking can run over into the next line,
   so walk two lines and keep the second. */
static void
blank_table(uint8_t *vis, int total, int start, int endval, int mask)
{
    int blank = 0;

    for (int pass = 0; pass < 2; pass++) {
        for (int n = 0; n < total; n++) {
            if (blank && ((n & mask) == (endval & mask)))
                blank = 0;
            if (n == start)
                blank = 1;
            if (pass)
                vis[n] = !blank;
        }
    }
}

/* ---------------------------------------------------------------------------
   Timings
   ------------------------------------------------------------------------- */

static void
irq_update(svga_t *svga)
{
    vgacore_t *c   = CORE(svga);
    int        out = c->retrace_irq && !(svga->crtc[0x11] & 0x20);

    if (c->flags & VGACORE_NO_IRQ)
        return;
    if (c->irq_hook) {
        c->irq_hook(svga, out);
        return;
    }
    if (c->flags & VGACORE_IRQ_LEVEL) {
        if (out)
            picintlevel(1 << 2, &c->irq_state);
        else
            picintclevel(1 << 2, &c->irq_state);
    } else {
        if (out && !c->irq_state) {
            picint(1 << 2);
            c->irq_state = 1;
        } else if (!out && c->irq_state) {
            picintc(1 << 2);
            c->irq_state = 0;
        }
    }
}

/* The characters to come land elsewhere on the line than those drawn so far
   left room for: black between them, not what an earlier line had there. */
static void
line_relaid(vgacore_t *c, int dpc, int hstart, int htotal)
{
    int at = 0; /* the end of the left border, when some of that is drawn (it comes last) */
    int lo = ((htotal - hstart) % htotal) * dpc;
    int hi = lo + c->drawn_chars * dpc;

    /* Latched with the old number of dots. */
    core_priv(c)->ser_k[0] = core_priv(c)->ser_k[1] = -1;
    if (hstart && (c->drawn_chars > hstart)) {
        at = (c->drawn_chars - hstart) * dpc;
        hi = htotal * dpc;
    }
    if (lo > VGACORE_LINE_MAX)
        lo = VGACORE_LINE_MAX;
    if (at < lo)
        memset(&c->line_buf[at], 0, (lo - at) * sizeof(uint32_t));
    if (hi < VGACORE_LINE_MAX)
        memset(&c->line_buf[hi], 0, (VGACORE_LINE_MAX - hi) * sizeof(uint32_t));
}

void
vgacore_recalctimings(svga_t *svga)
{
    vgacore_t      *c   = CORE(svga);
    vgacore_priv_t *p   = core_priv(c);
    const uint8_t  *cr  = c->timing_regs ? c->timing_regs : svga->crtc;
    int             ega = IS_EGA(c);
    double          hz;
    int             vt;
    int             vde;
    int             vrs;
    int             vbs;
    int             lc;
    int             vmul;
    int             dpc;
    int             old_ox = svga->monitor->mon_overscan_x;
    int             old_oy = svga->monitor->mon_overscan_y;
    int             sel    = (svga->miscout >> 2) & 3;
    int             shift  = 0;
    int             old_dpc = c->dots * c->dot_div;
    int             old_hs  = c->vis_hstart;
    int             old_ht  = c->htotal;
    int             old_fb  = c->ext.fb;

    p->reg_gen++;
    p->line_skip    = 0; /* as vgacore_invalidate(): the rest of this line is drawn the new way */
    if (c->drawn_chars && old_ht) {
        /* Blanked characters are not drawn: black, should the new layout show
           their place in the line, not what an earlier line had there. */
        for (int h = 0; h < c->drawn_chars; h++) {
            int at = ((h - old_hs + old_ht) % old_ht) * old_dpc;

            if (!p->hvis[h] && (at + old_dpc <= VGACORE_LINE_MAX))
                memset(&c->line_buf[at], 0, old_dpc * sizeof(uint32_t));
        }
    }
    /* Stored once, when known: a card's drawing threads mark their writes
       (vgacore_mark()) while the CPU's register writes run this. */
    while (((svga->vram_max >> 2) >> shift) > VC_BUCKETS)
        shift++;
    p->bucket_shift = shift;
    p->font_shift   = shift + 4;
    c->path.vram_max = 0;

    /* Clocks: Misc Output bits 2-3. */
    if (c->clock_hz)
        hz = c->clock_hz(svga, sel);
    else if (ega)
        hz = (sel == 1) ? 16257000.0 : (157500000.0 / 11.0);
    else
        hz = (sel == 1) ? 28322000.0 : 25175000.0;
    /* A clock generator left unprogrammed can give infinity or NaN (a PLL whose
       divider reads 0): each line would then take one tick and the emulation
       would crawl. Keep the last clock (or IBM's), and say so once. */
    if (!isfinite(hz) || (hz > 1000000000.0)) {
        if (!c->bad_clock_logged) {
            pclog("VGA core: clock select %i gives %f Hz; the last clock is kept\n", sel, hz);
            c->bad_clock_logged = 1;
        }
        hz = (c->dot_clock > 0.0) ? c->dot_clock : 25175000.0;
    }
    if (hz < 1000000.0)
        hz = 1000000.0;

    c->dot_clock = hz;
    c->dots      = (svga->seqregs[1] & 0x01) ? 8 : 9;
    c->dot_div   = (svga->seqregs[1] & 0x08) ? 2 : 1;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / hz;
    c->char_ticks = (uint64_t) llround(svga->clock * (double) (c->dots * c->dot_div));
    if (!c->char_ticks)
        c->char_ticks = 1;

    /* Horizontal, in character clocks. */
    c->htotal      = cr[0x00] + (ega ? 2 : 5);
    c->hdispend    = cr[0x01] + 1;
    c->hblank_start = cr[0x02];
    if (ega) {
        c->hblank_end      = cr[0x03] & 0x1f;
        c->hblank_end_mask = 0x1f;
    } else {
        c->hblank_end      = (cr[0x03] & 0x1f) | ((cr[0x05] & 0x80) >> 2);
        c->hblank_end_mask = 0x3f;
    }
    c->skew        = (cr[0x03] >> 5) & 3;
    c->hsync_start = cr[0x04];
    c->hsync_end   = cr[0x05] & 0x1f;

    /* Vertical, in scanlines. */
    vt  = cr[0x06] | ((cr[0x07] & 0x01) << 8);
    vde = cr[0x12] | ((cr[0x07] & 0x02) << 7);
    vrs = cr[0x10] | ((cr[0x07] & 0x04) << 6);
    vbs = cr[0x15] | ((cr[0x07] & 0x08) << 5);
    lc  = cr[0x18] | ((cr[0x07] & 0x10) << 4);
    if (!ega) {
        vt |= (cr[0x07] & 0x20) << 4;
        vde |= (cr[0x07] & 0x40) << 3;
        vrs |= (cr[0x07] & 0x80) << 2;
        vbs |= (cr[0x09] & 0x20) << 4;
        lc |= (cr[0x09] & 0x40) << 3;
    }
    /* CR17 bit 2: the vertical counter counts every other line. */
    vmul = (cr[0x17] & 0x04) ? 2 : 1;

    c->vtotal          = (vt + (ega ? 1 : 2)) * vmul;
    c->vdispend        = (vde + 1) * vmul;
    c->vsync_start     = vrs * vmul;
    c->vsync_end       = cr[0x11] & 0x0f;
    c->vblank_start    = vbs * vmul;
    c->vblank_end      = ega ? (cr[0x16] & 0x1f) : cr[0x16];
    c->vblank_end_mask = ega ? 0x1f : 0xff;
    c->line_compare    = lc * vmul;
    c->dscan           = !ega && (cr[0x09] & 0x80);
    memset(&c->ext, 0, sizeof(c->ext));
    c->ext.ma_mask = 0xffffffff;
    c->ext.row_mul = 2;
    c->ext.hmul    = 1;
    if (c->timing_hook) {
        c->timing_hook(svga);
        if (c->ext.fb) {
            vmul = 1;
            if (!old_fb)
                c->fb_latch = c->ext.fb_start;
        }
        c->char_ticks = (uint64_t) llround(svga->clock * (double) (c->dots * c->dot_div));
        if (!c->char_ticks)
            c->char_ticks = 1;
    }
    c->line_extra = (int64_t) llround(svga->clock * (double) c->ext.line_adj);
    if (c->ext.hmul > 1) {
        /* A character clock of 8 x hmul dots (a power of two), shown as hmul characters
           of 8: the counts and the blanking end's compare widen with it. */
        const int sh = (c->ext.hmul >= 8) ? 3 : ((c->ext.hmul >= 4) ? 2 : 1);

        c->htotal <<= sh;
        c->hdispend <<= sh;
        c->hblank_start <<= sh;
        c->hblank_end <<= sh;
        c->hblank_end_mask = ((c->hblank_end_mask + 1) << sh) - 1;
        c->hsync_start <<= sh;
        c->hsync_end <<= sh;
        c->skew <<= sh;
    }
    if (c->htotal > VIS_MAX_H)
        c->htotal = VIS_MAX_H;
    if (!c->ext.ilace)
        c->field = 0;
    else if (c->vtotal > (VIS_MAX_V / 2))
        c->vtotal = VIS_MAX_V / 2; /* each field has its own half of lrec[] */
    if (c->vtotal > VIS_MAX_V)
        c->vtotal = VIS_MAX_V;
    if (c->vtotal < 1)
        c->vtotal = 1;

    /* Vertical retrace as Input Status 1 bit 3 sees it: [vs_lo, vs_hi) of
       the counter (vc / vmul), ending where its low 4 bits equal CR11's. */
    p->vs_lo = c->vsync_start / vmul;
    p->vs_hi = (p->vs_lo == c->vsync_end) ? (p->vs_lo + 0x10) : end_after(p->vs_lo, c->vsync_end, 0x0f, 0);
    if (c->ext.vstatus)
        p->vs_hi = (c->vtotal + vmul - 1) / vmul; /* 2: brought down to the blanking's end below */

    /* The visible raster: what is not blanked. */
    blank_table(p->hvis, c->htotal, c->hblank_start, c->hblank_end, c->hblank_end_mask);
    if ((c->ext.hblank_more > 0) && (c->htotal <= VIS_MAX_H)) {
        /* Blanking held on for so many characters after its end matches. */
        uint8_t v0[VIS_MAX_H];

        memcpy(v0, p->hvis, c->htotal);
        for (int h = 0; h < c->htotal; h++)
            if (v0[h] && !v0[(h + c->htotal - 1) % c->htotal])
                for (int k = 0; k < c->ext.hblank_more; k++)
                    p->hvis[(h + k) % c->htotal] = 0;
    }
    if (c->flags & VGACORE_BLANK_CLIP) {
        /* Cards whose BIOS tables start blanking at the end of the display
           without the skew, or end it past the line total (the ATI EGA Wonder
           800+): blanking stops at the line's end and spares the display. */
        int blank = 0;
        for (int h = 0; h < c->htotal; h++) {
            if (h == c->hblank_start)
                blank = 1;
            else if (blank && ((h & c->hblank_end_mask) == (c->hblank_end & c->hblank_end_mask)))
                blank = 0;
            p->hvis[h] = !blank || ((h >= c->skew) && (h < c->hdispend + c->skew));
        }
    }
    if (c->ext.spare_disp) {
        for (int h = c->skew; (h < c->hdispend + c->skew) && (h < c->htotal); h++)
            p->hvis[h] = 1;
    }
    blank_table(p->vvis, c->vtotal, c->vblank_start / vmul * vmul, c->vblank_end * vmul, c->vblank_end_mask * vmul + (vmul - 1));
    if (!ega && (c->vtotal > vmul)) {
        /* The VGA's CR15 and CR16 hold the line "minus 1" (IBM's and Western
           Digital's manuals; the EGA's do not), so blanking changes one line
           after the match: mode 12h's 487 and 04h give 8 lines of border below
           and 8 above. */
        uint8_t last[2];

        memcpy(last, p->vvis + c->vtotal - vmul, vmul);
        memmove(p->vvis + vmul, p->vvis, c->vtotal - vmul);
        memcpy(p->vvis, last, vmul);
    }
    if (c->ext.vstatus == 2) {
        int v = p->vs_lo * vmul;

        while ((v < c->vtotal) && !p->vvis[v])
            v++;
        p->vs_hi = (v + vmul - 1) / vmul;
    }
    if (c->ext.spare_disp) {
        for (int v = 0; (v < c->vdispend) && (v < c->vtotal); v++)
            p->vvis[v] = 1;
    }

    /* Output pixels per character; the display halved when it is pixel
       doubled and the user turned doubling off, and when a high colour DAC
       makes a pixel of two dots (but 320x200 stays doubled both ways). */
    c->half_out = c->ext.half_dots || (c->ext.hicolor && (c->ext.pix8 != 3) && !c->ext.dot_skip && !(cr[0x09] & 0x9f)) || (disable_doubling && ((c->dot_div >= 2) || (!ega && !c->ext.pix8 && !c->ext.pix4p && !c->ext.fb && ((svga->attrregs[0x10] & 0x40) || c->ext.col8))));
    dpc         = c->dots * c->dot_div;
    p->vdouble  = !disable_doubling && ((ega && !(svga->miscout & 0x80) && (c->ega_monitor != VGACORE_MON_MD)) ||
                                       (c->ext.vdouble && !c->ext.ilace));

    c->out_div  = c->ext.dot_skip ? c->ext.dot_skip : (c->half_out ? 2 : 1);

    /* A line wider than the output (2048 dots) loses border before picture: the border characters
       at its start, then at its end (the STB Velocity 3D's 1600x1200 blanks only 4 of 70 border
       characters, which cut 80 pixels off the picture's right). */
    for (int guard = 0; guard < c->htotal; guard++) {
        int n = 0, hs = -1, he = -1;

        for (int h = 0; h < c->htotal; h++) {
            n += p->hvis[h];
            if (p->hvis[h] && !p->hvis[(h + c->htotal - 1) % c->htotal] && (hs < 0))
                hs = h;
            if (p->hvis[h] && !p->hvis[(h + 1) % c->htotal])
                he = h;
        }
        if ((((n * dpc) / c->out_div) <= 2048) || (hs < 0))
            break;
        if (!((hs >= c->skew) && (hs < c->hdispend + c->skew)))
            p->hvis[hs] = 0;
        else if ((he >= 0) && !((he >= c->skew) && (he < c->hdispend + c->skew)))
            p->hvis[he] = 0;
        else
            break;
    }

    c->vis_hstart = 0;
    for (int h = 0; h < c->htotal; h++) {
        int prev = (h + c->htotal - 1) % c->htotal;
        if (p->hvis[h] && !p->hvis[prev]) {
            c->vis_hstart = h;
            break;
        }
    }
    c->vis_hchars = 0;
    for (int h = 0; h < c->htotal; h++)
        c->vis_hchars += p->hvis[h];
    if (c->drawn_chars && old_ht && (((c->dots * c->dot_div) != old_dpc) || (c->vis_hstart != old_hs) || (c->htotal != old_ht)))
        line_relaid(c, old_dpc, old_hs, old_ht);

    c->vis_vstart = 0;
    for (int v = 0; v < c->vtotal; v++) {
        int prev = (v + c->vtotal - 1) % c->vtotal;
        if (p->vvis[v] && !p->vvis[prev]) {
            c->vis_vstart = v;
            break;
        }
    }
    c->vis_lines = 0;
    for (int v = 0; v < c->vtotal; v++) {
        int n = (v - c->vis_vstart + c->vtotal) % c->vtotal;
        p->vrow[v] = p->vvis[v] ? n : -1;
        c->vis_lines += p->vvis[v];
    }

    /* The line being drawn takes its row from the new raster. */
    c->line_y = (c->vc < c->vtotal) ? p->vrow[c->vc] : -1;
    if (c->drawn_chars > c->htotal)
        c->drawn_chars = c->htotal;

    c->out_w = (c->vis_hchars * dpc) / c->out_div;
    c->out_h = c->vis_lines << (p->vdouble | c->ext.ilace);
    if (c->out_w > 2048)
        c->out_w = 2048;
    if (c->out_h > 2048)
        c->out_h = 2048;

    /* The active display within it. */
    c->act_x = -1;
    c->act_w = 0;
    for (int k = 0; k < c->hdispend; k++) {
        int h = k + c->skew;
        if ((h >= c->htotal) || !p->hvis[h])
            continue;
        if (c->act_x < 0)
            c->act_x = (h - c->vis_hstart + c->htotal) % c->htotal;
        c->act_w++;
    }
    c->act_y = -1;
    c->act_h = 0;
    for (int v = 0; (v < c->vdispend) && (v < c->vtotal); v++) {
        if (p->vrow[v] < 0)
            continue;
        if (c->act_y < 0)
            c->act_y = p->vrow[v];
        c->act_h++;
    }
    if (c->act_x < 0)
        c->act_x = 0;
    if (c->act_y < 0)
        c->act_y = 0;
    c->out_ph = (c->act_x * dpc) % c->out_div;
    c->act_x  = (c->act_x * dpc) / c->out_div;
    c->act_w  = (c->act_w * dpc) / c->out_div;
    c->act_y <<= p->vdouble | c->ext.ilace;
    c->act_h <<= p->vdouble | c->ext.ilace;
    if (c->act_x + c->act_w > c->out_w)
        c->act_w = c->out_w - c->act_x;
    if (c->act_y + c->act_h > c->out_h)
        c->act_h = c->out_h - c->act_y;

    /* A low resolution mode of a card's own on twice its lines (320 pixels on 400 or more, or 400 on 600
       scanned twice: VESA's and DirectDraw's 320x200, 320x240 and 400x300) goes out twice as wide,
       as mode 13h does and as the old code has it, pointer, video window and border with it. A card that
       draws its pixels twice itself has 640 here already. */
    c->out_rep = (!disable_doubling && !svga->override && !ega && !c->ext.pix4p && (c->ext.fb != 2) &&
                  (c->ext.pix8 || c->ext.hicolor || c->ext.fb) && (c->out_w <= 1024) &&
                  (((c->act_w == 320) && (c->vdispend >= 400)) ||
                   ((c->act_w == 400) && (c->vdispend >= 600) &&
                    (c->dscan || ((cr[0x09] & 0x1f) == 1) || c->ext.fb_half || (c->ext.fb_rep == 2))))) ? 2 : 1;

    if (ega)
        ega_build_pal(svga);

    /* The fields the rest of the emulator reads from an svga_t. */
    svga->htotal           = c->htotal;
    svga->hdisp            = c->act_w;
    svga->hdisp_time       = c->hdispend;
    svga->vtotal           = c->vtotal;
    svga->dispend          = c->vdispend;
    svga->vsyncstart       = c->vsync_start;
    svga->vblankstart      = c->vblank_start;
    svga->split            = c->line_compare;
    svga->rowoffset        = cr[0x13];
    svga->rowcount         = cr[0x09] & 0x1f;
    svga->linedbl          = c->dscan;
    svga->char_width       = c->dots;
    svga->interlace        = c->ext.ilace;
    svga->lowres           = (c->dot_div >= 2) || (!ega && !c->ext.pix8 && !c->ext.pix4p && !c->ext.half_dots && !c->ext.fb && ((svga->attrregs[0x10] & 0x40) || c->ext.col8));
    svga->vertical_linedbl = 0;
    svga->x_add = svga->left_overscan = c->act_x;
    svga->y_add            = c->act_y;
    svga->dispontime       = (uint64_t) c->hdispend * c->char_ticks;
    svga->dispofftime      = (uint64_t) ((c->htotal > c->hdispend) ? (c->htotal - c->hdispend) : 1) * c->char_ticks;
    svga->overscan_color   = border_out(svga, c);
    svga->monitor->mon_overscan_x = (c->out_w - c->act_w) * c->out_rep;
    svga->monitor->mon_overscan_y = c->out_h - c->act_h;
    svga->monitor->mon_interlace  = c->ext.ilace;

    if (enable_overscan && ((svga->monitor->mon_overscan_x != old_ox) || (svga->monitor->mon_overscan_y != old_oy)))
        video_force_resize_set_monitor(1, svga->monitor);

    vgacore_log("vgacore: %ix%i chars %i dots, total %ix%i, visible %ix%i, active %i,%i %ix%i\n",
                c->hdispend, c->vdispend, c->dots, c->htotal, c->vtotal, c->out_w, c->out_h,
                c->act_x, c->act_y, c->act_w, c->act_h);

    /* An 8514/A or XGA may drive the monitor instead. */
    c->path.vram_max = 0; /* timing_hook may have set ext's CPU side */
    if (svga_coproc_recalctimings(svga)) {
        /* Its poll has the timer: the VGA's line is not running (no catch-up
           drawing into the coprocessor's frame); vgacore_set_poll() starts
           it again once the VGA has the monitor back. */
        c->line_running = 0;
        return;
    }
    if ((svga->timer.callback != vgacore_poll) || !timer_is_enabled(&svga->timer))
        vgacore_set_poll(svga);
}

void
vgacore_set_poll(svga_t *svga)
{
    vgacore_t *c = CORE(svga);

    timer_set_callback(&svga->timer, vgacore_poll);
    timer_set_p(&svga->timer, svga);
    if (!timer_is_enabled(&svga->timer) || !c->line_running) {
        c->line_start_full = timer_get_now_u64();
        c->line_running    = 1;
        vgacore_setup_line(svga);
        timer_disable(&svga->timer);
        timer_set_delay_u64(&svga->timer, (uint64_t) line_time(c));
    }
}

/* ---------------------------------------------------------------------------
   Rendering
   ------------------------------------------------------------------------- */

/* The cursor's phase counts in text only, the attribute's in text or where
   graphics blink (AR10 bit 3). The mode is the one last drawn with: a register
   that changes it makes the record old on its own (reg_gen). */
static inline uint8_t
line_flags(const svga_t *svga, vgacore_t *c)
{
    int text = (core_priv(c)->sx.mode == 0);

    return (c->line_active ? 1 : 0) | ((text && c->cursor_blink_on) ? 2 : 0) |
           (((text || (svga->attrregs[0x10] & 0x08)) && c->attr_blink_on) ? 4 : 0);
}

/* The record of the current line: each field of an interlaced picture has
   its own. */
static inline line_rec_t *
line_rec(vgacore_t *c)
{
    return &core_priv(c)->lrec[c->vc + (c->field ? (VIS_MAX_V / 2) : 0)];
}

/* The display line's number in the picture, for a card's pointer. */
static inline int
pointer_line(const vgacore_t *c)
{
    return c->ext.ilace ? ((c->vc << 1) | c->field) : c->vc;
}

/* The cursor address, as the text serializer compares it. */
static inline uint32_t
cursor_addr(const svga_t *svga, const vgacore_t *c)
{
    const uint8_t *cr = svga->crtc;

    return (((uint32_t) cr[0x0e] << 8) | cr[0x0f] | c->ext.cursor_hi) + ((cr[0x0b] >> 5) & 3) + c->ext.cursor_add;
}

/* Nothing line r shows has changed since it was drawn. */
static inline int
line_same(svga_t *svga, vgacore_t *c, vgacore_priv_t *p, line_rec_t *r)
{
    if (!r->gen || r->ptr || (r->reg_gen != p->reg_gen) || (r->ma_line != c->ma_line) ||
        (r->ma_top != c->ma_hi) || (r->line_y != c->line_y) ||
        (r->row_scan != c->row_scan) || (r->pan != c->line_pan) || ((r->flags ^ line_flags(svga, c)) & r->fmask))
        return 0;
    if (r->cur_gen != p->cur_gen) {
        /* The cursor has moved or changed: was it on this line, or is it now? */
        uint32_t cur = cursor_addr(svga, c);

        if ((r->fmask & 2) && (r->ma_lo <= r->ma_hi))
            return 0;
        if ((cur >= r->ma_lo) && (cur <= r->ma_hi))
            return 0;
        r->cur_gen = p->cur_gen;
    }
    for (int i = 0; i < r->ranges; i++) {
        for (int b = r->lo[i]; b <= r->hi[i]; b++) {
            if (p->bucket_gen[b] >= r->gen)
                return 0;
        }
    }
    for (uint64_t m = r->font; m; m &= m - 1) {
        if (p->font_gen[__builtin_ctzll(m)] >= r->gen)
            return 0;
    }
    return 1;
}

static void
vgacore_setup_line(svga_t *svga)
{
    vgacore_t      *c = CORE(svga);
    vgacore_priv_t *p = core_priv(c);

    c->drawn_chars = 0;
    c->line_y      = (c->vc < c->vtotal) ? p->vrow[c->vc] : -1;
    c->line_active = (c->vc < c->vdispend);
    if (c->ext.fb) {
        c->ma_row   = fb_addr(c) >> 2;
        c->row_scan = 0;
    }
    c->ma_line     = c->ma_row;
    if (!IS_EGA(c) && !c->ext.fb)
        c->ma_line += (svga->crtc[0x08] >> 5) & 3; /* byte panning */
    p->ser_k[0] = p->ser_k[1] = -1;

    /* After a line compare, the lower screen may ignore the panning (AR10 bit 5). */
    if (c->ext.fb == 1)
        c->line_pan = fb_addr(c) & 3; /* bytes */
    else if (c->line_cmp_hit && !c->ext.fb && !IS_EGA(c) && (svga->attrregs[0x10] & 0x20))
        c->line_pan = 0;
    else
        c->line_pan = svga->attrregs[0x13] & 0x0f;

    /* Drawn the same last time, from memory no CPU write has touched since? */
    p->line_skip    = 0;
    p->line_reg_gen = p->reg_gen;
    p->line_cur_gen = p->cur_gen;
    p->line_attr    = 0;
    p->ptr_line     = c->pointer && c->line_active && (c->line_y >= 0) && c->pointer(svga, pointer_line(c), 0);
    if ((c->line_y >= 0) && (c->vc < VIS_MAX_V) && !p->no_skip && !c->line_render && !p->ptr_line &&
        !(c->ext.fb && c->fb_mem)) {
        const line_rec_t *r = line_rec(c);

        p->line_skip = line_same(svga, c, p, line_rec(c));
        p->skip_lo   = 0;
        p->skip_span = 0xffffffff;
        if (p->line_skip && !r->font && r->ranges) {
            uint32_t hi = r->hi[0];

            p->skip_lo = r->lo[0];
            for (int i = 1; i < r->ranges; i++) {
                if (r->lo[i] < p->skip_lo)
                    p->skip_lo = r->lo[i];
                if (r->hi[i] > hi)
                    hi = r->hi[i];
            }
            p->skip_span = hi - p->skip_lo;
        }
    }
}

/* Something that changes the picture other than memory: no line is the
   same as when it was last drawn. */
void
vgacore_invalidate(svga_t *svga)
{
    vgacore_t *c = CORE(svga);

    if (c) {
        vgacore_priv_t *p = core_priv(c);

        p->reg_gen++;
        /* The rest of the current line is drawn as it stands now (the line
           is drawn at its end, but for what a catch-up drew already): it
           can no longer be the old one. */
        p->line_skip = 0;
    }
}

/* A card's own border colour in place of AR11's (on), or AR11's again. Its timing hook sets
   ext.own_border and ext.border_rgb as well. */
void
vgacore_set_border(svga_t *svga, int on, uint32_t rgb)
{
    vgacore_t *c = (vgacore_t *) svga->vgacore;

    vgacore_catch_up(svga);
    c->ext.own_border    = on;
    c->ext.border_rgb    = rgb;
    svga->overscan_color = border_out(svga, c);
    vgacore_invalidate(svga);
}

/* Address counter values from ma on whose memory addresses are evenly spaced:
   how many, n at most, with the first address and the step. Whatever moves or
   replaces address bits in crtc_maddr() works on the counter's bits 10 and up
   and puts them above the others or below all of them, so within 1024 counts
   only the shifted low bits change. */
static inline int
addr_run(svga_t *svga, vgacore_t *c, uint32_t ma, int n, int row, uint32_t *a, uint32_t *step)
{
    int left = 0x400 - (ma & 0x3ff);

    if (c->ext.fb && c->ext.fb_mapped) {
        /* a mapped frame buffer: each word where the card says, or a few in a row */
        const uint32_t mask = c->ext.fb_mask ? c->ext.fb_mask : plane_mask(svga);

        left  = (c->fb_map && c->fb_run) ? c->fb_run(svga, ma) : 1;
        *a    = crtc_maddr(svga, c, ma, row);
        *step = 1;
        if (n > left)
            n = left;
        return ((*a + (uint32_t) n - 1) <= mask) ? n : 1;
    }
    if (c->ext.ma_add & 0x3ff)
        left = 1;
    if (n > left)
        n = left;
    *a    = crtc_maddr(svga, c, ma, row);
    *step = (n > 1) ? (crtc_maddr(svga, c, ma + 1, row) - *a) : 1;
    return n;
}

static inline void
rec_range(line_rec_t *r, uint32_t lo, uint32_t hi)
{
    int n = r->ranges;

    if (n && (lo <= r->hi[n - 1] + 1u) && (lo >= r->lo[n - 1])) {
        if (hi > r->hi[n - 1])
            r->hi[n - 1] = hi;
    } else if (n < VC_RANGES) {
        r->lo[n]  = lo;
        r->hi[n]  = hi;
        r->ranges = n + 1;
    } else {
        if (lo < r->lo[n - 1])
            r->lo[n - 1] = lo;
        if (hi > r->hi[n - 1])
            r->hi[n - 1] = hi;
    }
}

/* Which memory blocks the current line reads (CRTC addresses of its
   characters, one more for panning, and in text mode both character maps). */
static void
line_mask(svga_t *svga, vgacore_t *c, vgacore_priv_t *p, line_rec_t *r)
{
    const ser_ctx_t *x  = &p->sx;
    int              sh = p->bucket_shift;
    uint32_t         ma = char_ma(c, x, 0);
    int              n  = (int) (char_ma(c, x, c->hdispend) - ma) + 1 + ((c->ext.pix8 == 3) ? 8 : (c->ext.pix8 ? 1 : 0));

    r->ranges = 0;
    while (n > 0) {
        uint32_t a;
        uint32_t step;
        int      m = addr_run(svga, c, ma, n, c->row_scan, &a, &step);
        uint32_t lo = a >> sh;
        uint32_t hi = (a + (uint32_t) (m - 1) * step) >> sh;

        /* Words past the memory (ext.fb_mask) are no CPU's to write: kept in the table. */
        if (hi >= VC_BUCKETS)
            hi = VC_BUCKETS - 1;
        if (lo > hi)
            lo = hi;
        rec_range(r, lo, hi);
        ma += m;
        n -= m;
    }

    r->font  = 0;
    r->ma_lo = 1;
    r->ma_hi = 0;
    if (x->mode == 0) {
        for (uint32_t o = 0; o < 0x2000; o += (1u << p->font_shift)) {
            r->font |= 1ULL << (((x->font_a + o) & x->pmask) >> p->font_shift);
            r->font |= 1ULL << (((x->font_b + o) & x->pmask) >> p->font_shift);
        }
        r->ma_lo = char_ma(c, x, 0);
        r->ma_hi = char_ma(c, x, c->hdispend); /* one more: panning shows the start of it, its cursor too */
    }
}

/* Pixel bits of a plane byte spread one per byte, the leftmost pixel in the
   low byte: four planes OR together into eight 4-bit pixel values. */
static uint64_t ser_spread[256];

static void
ser_spread_init(void)
{
    if (ser_spread[0x80])
        return;
    for (int b = 0; b < 256; b++) {
        uint64_t v = 0;
        for (int i = 0; i < 8; i++)
            v |= (uint64_t) ((b >> (7 - i)) & 1) << (i << 3);
        ser_spread[b] = v;
    }
}

/* The serializer's view of the registers for this draw_chars() call. */
static void
ser_ctx_build(svga_t *svga, vgacore_t *c, vgacore_priv_t *p)
{
    ser_ctx_t     *x   = &p->sx;
    const uint8_t *gr  = svga->gdcreg;
    const uint8_t *ar  = svga->attrregs;
    const uint8_t *cr  = svga->crtc;
    int            ega = IS_EGA(c);
    int            row = c->row_scan;
    int            blink;

    x->row    = row;
    x->cshift = c->ext.dword ? 0 : (((cr[0x17] & 0x08) ? 1 : 0) + ((!ega && (cr[0x14] & 0x20)) ? 1 : 0));
    /* SR01 bit 2, shift load: the serializers are loaded every other
       character clock and planes 0/1 and 2/3 are chained, so the second
       character shows the odd planes [E 19/102, V 43/436]: the 64 KB EGA's
       odd/even graphics modes. What reaches pixel bits 1 and 3 on the
       second character is not documented; planes 0 and 2 are taken. */
    x->sload  = (svga->seqregs[1] & 0x04) && !(gr[0x05] & 0x40) && !c->ext.col8;
    x->swap   = x->sload && (gr[0x06] & 0x01);
    x->pmask  = plane_mask(svga);
    x->col8   = !ega && ((ar[0x10] & 0x40) || c->ext.col8) && !c->ext.pix4p;
    x->dots9  = (c->dots > 8);

    for (int v = 0; v < 16; v++)
        p->ac_lut[v] = ac_lookup(svga, c, v);

    if (c->ext.fb) {
        x->cshift = x->sload = x->swap = x->col8 = 0;
    } else if (!(gr[0x06] & 0x01) && !c->ext.gfx) {
        /* Alphanumeric. Character map: attribute bit 3 selects map A (SR03
           bits 2-3, 5) or map B (bits 0-1, 4). */
        int sa = ((svga->seqregs[3] >> 2) & 3) | (ega ? 0 : ((svga->seqregs[3] >> 3) & 4));
        int sb = (svga->seqregs[3] & 3) | (ega ? 0 : ((svga->seqregs[3] >> 2) & 4));
        int cur_s = ((cr[0x0a] & 0x1f) + c->ext.cur_add) << c->ext.rows_x2;
        int cur_e = (((cr[0x0b] & 0x1f) + c->ext.cur_add) << c->ext.rows_x2) | c->ext.rows_x2;

        if (!ega && !(svga->seqregs[4] & 0x02)) {
            sa &= 3; /* without extended memory only 16K: map 0 */
            sb &= 3;
        }
        x->mode      = 0;
        x->font_a    = ((sa & 3) << 14) | ((sa >> 2) << 13);
        x->font_b    = ((sb & 3) << 14) | ((sb >> 2) << 13);
        if (c->ext.font_sel)
            x->font_a = x->font_b = (uint32_t) (c->ext.font_sel - 1) << 13;
        x->font_a |= c->ext.font_hi;
        x->font_b |= c->ext.font_hi;
        x->font_a += c->ext.disp_add; /* a multiple of 16 K where it is used, so the row and code still OR in */
        x->font_b += c->ext.disp_add;
        x->blink_en  = ar[0x10] & 0x08;
        x->blink_off = !c->attr_blink_on;
        x->lg        = ar[0x10] & 0x04;
        /* Underline: the row the underline location register names, for a
           blue-on-black attribute (as the monochrome adapter's underline). */
        x->ul_row    = (row == (cr[0x14] & 0x1f));
        /* Cursor: the foreground colour over rows start..end. */
        x->cursor    = cursor_addr(svga, c);
        x->cur_row   = 0;
        if (!(cr[0x0a] & 0x20) && (c->cursor_blink_on || c->ext.cur_steady)) {
            if (ega) {
                /* EGA: rows start..end-1; an end below the start wraps. */
                x->cur_row = (cur_s < cur_e) ? ((row >= cur_s) && (row < cur_e)) : ((row >= cur_s) || (row < cur_e));
            } else
                x->cur_row = (cur_s <= cur_e) && (row >= cur_s) && (row <= cur_e);
        }
        return;
    }

    /* Graphics: the shift register mode (GR05 bits 5-6). */
    if (c->ext.fb)
        x->mode = (c->ext.fb == 2) ? 3 : 1;
    else if (!ega && ((gr[0x05] & 0x40) || c->ext.col8))
        x->mode = 1; /* 256-colour shift: four bits a pixel, planes in turn */
    else if (gr[0x05] & 0x20)
        x->mode = 2; /* interleaved (CGA 4-colour) */
    else
        x->mode = 3; /* planar */
    /* Graphics that blink (AR10 bit 3): a pixel's bit 3 blinks where its plane 3
       is set or left out by AR12, and is 1 where it is clear. So the monochrome
       mode Fh, which shows planes 0 and 2 only, blinks. As the old core, from
       QBASIC's SCREEN 10 and the WYSIWYG add-on of Lotus 1-2-3 2.3; the same on
       the EGA. A frame buffer of the card's own is past it, pixels of two bits
       have no bit 3, and high colour doesn't blink (as the old core). */
    blink        = (ar[0x10] & 0x08) && !c->ext.fb && !c->ext.pix2 && !c->ext.hicolor;
    p->acg_plain = 1;
    for (int v = 0; v < 16; v++) {
        if (blink)
            p->acg_lut[v] = ac_palette(svga, c, (v & ar[0x12] & 7) | (((~v & ar[0x12] & 8) || c->attr_blink_on) ? 8 : 0));
        else
            p->acg_lut[v] = p->ac_lut[v];
        if ((p->acg_lut[v] & 0x0f) != v)
            p->acg_plain = 0;
    }
}

/* The serializer and the attribute controller for display character k of
   the current line: dots attribute outputs (8 or 9) into out. */
static void
serialize_char(svga_t *svga, vgacore_t *c, int k, uint8_t *out)
{
    vgacore_priv_t  *p    = core_priv(c);
    const ser_ctx_t *x    = &p->sx;
    uint32_t         ma   = char_ma(c, x, k);
    uint32_t         addr = crtc_maddr(svga, c, ma, x->row);
    uint32_t         pl   = disp_planes(svga, c, addr);
    uint8_t          p0   = pl & 0xff;
    uint8_t          p1   = (pl >> 8) & 0xff;
    uint8_t          p2   = (pl >> 16) & 0xff;
    uint8_t          p3   = pl >> 24;

    if (c->ext.pix8) {
        uint32_t pl2 = disp_planes(svga, c, crtc_maddr(svga, c, ma + 1, x->row));

        for (int i = 0; i < 4; i++) {
            out[i]     = pl >> (i << 3);
            out[i + 4] = pl2 >> (i << 3);
        }
        out[8] = 0;
        if (c->ext.col8_ar14 && (svga->attrregs[0x10] & 0x80)) {
            for (int i = 0; i < 8; i++)
                out[i] = (out[i] & 0x0f) | ((svga->attrregs[0x14] & 0x0f) << 4);
        }
        return;
    }

    if (c->ext.pix4p) {
        for (int i = 0; i < 4; i++) {
            uint8_t b = pl >> (i << 3);

            out[i << 1]       = (c->ext.pix4p == 2) ? (b >> 4) : (b & 0x0f);
            out[(i << 1) + 1] = (c->ext.pix4p == 2) ? (b & 0x0f) : ((c->ext.pix4p == 3) ? (b >> 4) : (b & 0xf0));
        }
        out[8] = 0;
        return;
    }

    if (x->swap && (k & 1) && (x->mode == 2)) {
        /* Two bits a pixel: the first character takes planes 0 and 1, so the second
           the other two (not documented: Western Digital's 1024x768 mode 5Bh, whose
           pixels its BIOS writes to the four planes in turn). */
        uint8_t t = p0;

        p0 = p2;
        p2 = t;
        t  = p1;
        p1 = p3;
        p3 = t;
    } else if (x->swap && (k & 1)) {
        uint8_t t = p0;
        p0 = p1;
        p1 = t;
        t  = p2;
        p2 = p3;
        p3 = t;
    }

    if (x->mode == 0) {
        /* Alphanumeric. */
        uint8_t  ch     = p0;
        uint8_t  at     = p1;
        uint8_t  fg     = at & 0x0f;
        uint8_t  bg     = at >> 4;
        uint32_t fontoff = (at & 0x08) ? x->font_a : x->font_b;
        int      fplane = 2 + ((c->ext.font_plane >> ((at & 0x08) ? 0 : 1)) & 1);
        uint32_t glyph  = c->ext.font_rows ? (x->font_b | ((uint32_t) (x->row & 0x1f) << 8) | ch) : (fontoff | ((uint32_t) ch << 5) | (x->row & 0x1f));
        uint8_t  font   = svga->vram[((glyph & x->pmask) << 2) | fplane];
        int      on_all = 0;
        int      inv    = 0;
        uint8_t  ofg;
        uint8_t  obg;

        if (x->blink_en) {
            bg &= 7;
            if ((at & 0x80) && x->blink_off)
                fg = bg;
        }
        if (c->ext.xattr == 1) {
            if (x->ul_row)
                font |= p3;
        } else if (c->ext.xattr) {
            if ((p3 & 0x10) && x->blink_off)
                fg = bg;
            if (p3 & 0x40) {
                uint8_t t = fg;

                fg = bg;
                bg = t;
            }
            on_all = ((p3 & 0x80) && x->ul_row) || ((p3 & 0x20) && (x->row == c->ext.ol_row));
        } else if (c->ext.ul_odd) {
            fg &= 7;
            if (x->ul_row && (at & 0x01))
                on_all = 1;
        } else if (x->ul_row && ((at & 0x77) == 0x01))
            on_all = 1;
        if (x->cur_row && (ma == x->cursor)) {
            if (c->ext.cur_xor)
                inv = 1;
            else
                on_all = 1;
        }

        ofg = p->ac_lut[fg];
        obg = p->ac_lut[bg];
        if (inv) {
            uint8_t t = ofg;

            ofg = obg;
            obg = t;
        }
        if (on_all)
            font = 0xff;
        for (int i = 0; i < 8; i++)
            out[i] = (font & (0x80 >> i)) ? ofg : obg;
        if (x->dots9) {
            /* The ninth dot, and those past it of a card's wider characters (up to 16). */
            memset(&out[8], (on_all || (x->lg && ((ch & 0xe0) == 0xc0) && (font & 1))) ? ofg : obg, 8);
        }
        return;
    }

    {
        const uint8_t *lut = p->acg_lut;
        uint64_t       v;

        if (x->mode == 3)
            v = ser_spread[p0] | (ser_spread[p1] << 1) | (ser_spread[p2] << 2) | (ser_spread[p3] << 3);
        else if (x->mode == 1)
            v = (uint64_t) (p0 >> 4) | ((uint64_t) (p0 & 0xf) << 8) | ((uint64_t) (p1 >> 4) << 16) | ((uint64_t) (p1 & 0xf) << 24) |
                ((uint64_t) (p2 >> 4) << 32) | ((uint64_t) (p2 & 0xf) << 40) | ((uint64_t) (p3 >> 4) << 48) | ((uint64_t) (p3 & 0xf) << 56);
        else {
            v = 0;
            for (int i = 0; i < 4; i++) {
                int s = 6 - (i << 1);
                v |= (uint64_t) (((p0 >> s) & 3) | (((p2 >> s) & 3) << 2)) << (i << 3);
                v |= (uint64_t) (((p1 >> s) & 3) | (((p3 >> s) & 3) << 2)) << ((i + 4) << 3);
            }
        }

        if (c->ext.pix2 > 2) {
            uint8_t v1 = (k & 1) ? p1 : p0;
            uint8_t fg = lut[(c->ext.pix2 == 4) ? 7 : 1];

            for (int i = 0; i < 8; i++)
                out[i] = (v1 & (0x80 >> i)) ? fg : lut[0];
        } else if (c->ext.pix2 == 2) {
            uint8_t lo = (k & 1) ? p1 : p0;
            uint8_t hi = (k & 1) ? p3 : p2;

            v = ser_spread[lo] | (ser_spread[hi] << 2);
            for (int i = 0; i < 8; i++)
                out[i] = lut[(v >> (i << 3)) & 0xf];
        } else if (c->ext.pix2) {
            /* 4 colours: the address's first or second four plane columns,
               each two dots. */
            for (int i = 0; i < 4; i++) {
                uint8_t px = (v >> ((i + ((k & 1) << 2)) << 3)) & 0xf;

                out[i << 1]       = lut[px >> 2];
                out[(i << 1) + 1] = lut[px & 3];
            }
        } else if (x->col8) {
            /* 8-bit colour: two 4-bit values a pixel, each pixel two dots. */
            for (int i = 0; i < 8; i += 2) {
                uint8_t px = ((lut[(v >> (i << 3)) & 0xf] & 0x0f) << 4) | (lut[(v >> ((i + 1) << 3)) & 0xf] & 0x0f);
                if (c->ext.col8_ar14 && (svga->attrregs[0x10] & 0x80))
                    px = (px & 0x0f) | ((svga->attrregs[0x14] & 0x0f) << 4);
                out[i] = out[i + 1] = px;
            }
        } else if (svga->ibm_vga && (x->mode == 1)) {
            /* The 256-colour shift without AR10 bit 6: on IBM's VGA every dot
               still sends the DAC two 4-bit values, the one before and its own
               (measured on a PS/2 Model 30 286). A line starts with 0. */
            uint8_t prev = 0;

            if (k > 0)
                prev = lut[(disp_planes(svga, c, crtc_maddr(svga, c, char_ma(c, x, k - 1), x->row)) >> 24) & 0xf] & 0x0f;
            for (int i = 0; i < 8; i++) {
                uint8_t cur = lut[(v >> (i << 3)) & 0xf] & 0x0f;

                out[i] = (prev << 4) | cur;
                prev   = cur;
            }
        } else {
            for (int i = 0; i < 8; i++)
                out[i] = lut[(v >> (i << 3)) & 0xf];
        }
        if (x->dots9)
            memset(&out[8], p->ac_lut[0], 8);
    }
}

static const uint8_t *
ser_get(svga_t *svga, vgacore_t *c, int k)
{
    vgacore_priv_t *p = core_priv(c);
    int             s = k & 1;

    if (p->ser_k[s] != k) {
        serialize_char(svga, c, k, p->ser[s]);
        p->ser_k[s] = k;
    }
    return p->ser[s];
}

/* The short cuts of draw_chars(): characters of 8 dots (text: or 9), not
   panned, straight from memory to the screen's colours, a run at a time. */
enum {
    FAST_NONE = 0,
    FAST_PIX8, /* 256 colours at a dot a pixel (ext.pix8) */
    FAST_PIX4, /* ... in characters of 4 dots (ext.pix8 2), high colour of 2 bytes a pixel too */
    FAST_COL8, /* 256 colours at two dots a pixel (mode 13h), an identity palette */
    FAST_HI,   /* high colour (ext.hicolor) over the bytes of either */
    FAST_PLANAR,
    FAST_TEXT,
    FAST_WIDE, /* high colour at a dot a pixel (ext.pix8 3), panned or not */
    FAST_NIB   /* packed 4-bit pixels, the first in bits 4-7 (ext.pix4p 2) */
};

static inline int
fast_kind(const svga_t *svga, const vgacore_t *c, const vgacore_priv_t *p, int pan, const uint16_t *ib)
{
    const ser_ctx_t *x = &p->sx;

    if (c->ext.pix8 == 3 && c->ext.hicolor)
        return (c->dots == 8) ? FAST_WIDE : FAST_NONE;
    if ((c->ext.pix4p == 2) && !pan && !ib && (c->dots == 8) && (c->dot_div == 1) && x->mode && !x->sload)
        return FAST_NIB;
    if (pan || ib || c->ext.pix4p)
        return FAST_NONE;
    if (c->ext.pix8 == 2)
        return ((c->dot_div == 1) && !c->ext.col8_ar14 && !hicolor_odd(c) && (c->ext.hicolor <= 16)) ? FAST_PIX4 : FAST_NONE;
    if ((c->dots != 8) && ((c->dots != 9) || x->mode || c->ext.pix8))
        return FAST_NONE;
    if (c->ext.col8_ar14 && (svga->attrregs[0x10] & 0x80))
        return FAST_NONE;
    if (c->ext.pix8)
        return c->ext.hicolor ? FAST_HI : ((c->dot_div == 1) ? FAST_PIX8 : FAST_NONE);
    if (c->ext.pix2 || x->sload)
        return FAST_NONE;
    if (!x->mode)
        return (c->ext.hicolor || c->ext.xattr || c->ext.font_plane || c->ext.font_rows) ? FAST_NONE : FAST_TEXT;
    if ((x->mode == 1) && x->col8 && p->acg_plain)
        return c->ext.hicolor ? FAST_HI : FAST_COL8;
    if (c->ext.hicolor)
        return FAST_NONE;
    if ((x->mode == 3) && !x->col8)
        return FAST_PLANAR;
    return FAST_NONE;
}

/* The bytes character k sends to the DAC in the 256-colour layouts: eight
   (ext.pix8) or four. */
static inline void
fast_bytes(svga_t *svga, vgacore_t *c, const ser_ctx_t *x, int k, uint8_t *b)
{
    uint32_t ma = char_ma(c, x, k);
    uint32_t pl = disp_planes(svga, c, crtc_maddr(svga, c, ma, x->row));

    for (int i = 0; i < 4; i++)
        b[i] = pl >> (i << 3);
    if (c->ext.pix8) {
        pl = disp_planes(svga, c, crtc_maddr(svga, c, ma + 1, x->row));
        for (int i = 0; i < 4; i++)
            b[i + 4] = pl >> (i << 3);
    }
}

/* High colour: as the general way in draw_chars() joins the bytes, from
   memory. A pixel of three bytes may begin in the character before and end
   in the one after. */
static inline void
fast_hicolor(svga_t *svga, vgacore_t *c, vgacore_priv_t *p, int k, uint32_t *o)
{
    const ser_ctx_t *x   = &p->sx;
    int              sh  = c->ext.pix8 ? 0 : 1;
    int              bpc = 8 >> sh;
    int              bpp = hicolor_bytes(c);
    int              dpp = (bpp << sh) * c->dot_div;
    int              dpc = 8 * c->dot_div;
    int              off = 0; /* of the character's first byte in its pixel */
    uint8_t          buf[24];
    uint8_t         *b   = &buf[8];

    if ((bpp == 2) && !hicolor_odd(c)) { /* most of them */
        const uint32_t *tab = (c->ext.hicolor == 15) ? video_15to32 : video_16to32;
        uint32_t        ma  = char_ma(c, x, k);
        uint32_t        pl  = 0;

        for (int i = 0; i < (2 - sh); i++) {
            pl = disp_planes(svga, c, crtc_maddr(svga, c, ma + i, x->row));
            for (int j = 0; j < dpp; j += 2)
                o[j] = o[j + 1] = tab[pl & 0xffff];
            o += dpp;
            for (int j = 0; j < dpp; j += 2)
                o[j] = o[j + 1] = tab[pl >> 16];
            o += dpp;
        }
        p->last_idx = pl >> 24;
        return;
    }

    fast_bytes(svga, c, x, k, b);
    if (bpp == 3) {
        off = (k * bpc) % 3;
        if (off)
            fast_bytes(svga, c, x, k - 1, b - bpc);
        if ((off + bpc) % 3)
            fast_bytes(svga, c, x, k + 1, b + bpc);
    }
    p->last_idx = b[bpc - 1];

    b -= off;
    for (int d = -((off << sh) * c->dot_div); d < dpc; d += dpp, b += bpp) {
        uint32_t col = hicolor_rgb(svga, c, b);
        int      e   = (d + dpp < dpc) ? (d + dpp) : dpc;

        for (int j = (d < 0) ? 0 : d; j < e; j++)
            o[j] = col;
    }
}

/* High colour with a pixel on every dot (ext.pix8 3): n characters of 8 pixels
   from display character k on, and the pixels AR13 moves them by. */
static void
draw_wide(svga_t *svga, vgacore_t *c, vgacore_priv_t *p, int k, int n, int pan, uint32_t *o, uint16_t *ib)
{
    const int      bpp = hicolor_bytes(c);
    const int      off = c->ext.fb ? pan : (pan * bpp); /* in bytes */
    uint32_t       buf[256 + 2];
    const uint8_t *b;

    while (n > 0) {
        /* 32 characters of 4 bytes a pixel are 256 addresses. */
        const int m     = (n > 32) ? 32 : n;
        const int want  = (m * bpp) << 1;
        int       words = want;
        int       got   = 0;
        uint32_t  ma    = char_ma(c, &p->sx, k) + (uint32_t) (off >> 2);
        uint32_t  a;
        uint32_t  step;
        int       r;

        if (off & 3)
            words++;
        r = addr_run(svga, c, ma, words, p->sx.row, &a, &step);
        if ((r == words) && (step == 1) && !c->ext.fb_swap)
            b = &disp_mem(svga, c)[a << 2];
        else {
            while (got < words) {
                r = addr_run(svga, c, ma, words - got, p->sx.row, &a, &step);
                for (int i = 0; i < r; i++, a += step)
                    buf[got++] = disp_planes(svga, c, a);
                ma += r;
            }
            b = (const uint8_t *) buf;
        }
        b += off & 3;

        if (ib) {
            for (int i = 0; i < (m << 3); i++) {
                for (int j = 0; j < c->dot_div; j++)
                    *ib++ = b[i * bpp];
            }
        }
        if (hicolor_odd(c)) {
            for (int i = 0; i < (m << 3); i++, b += bpp) {
                /* Four bytes are only there for a pixel of four. */
                const uint32_t col = hicolor_rgb(svga, c, b);

                for (int j = 0; j < c->dot_div; j++)
                    *o++ = col;
            }
        } else if (c->dot_div == 1) {
            if (bpp == 2) {
                const uint32_t *tab = (c->ext.hicolor == 15) ? video_15to32 : video_16to32;

                for (int i = 0; i < (m << 3); i++) {
                    uint16_t v;

                    memcpy(&v, &b[i << 1], 2);
                    o[i] = tab[v];
                }
            } else if (bpp == 4) {
                for (int i = 0; i < (m << 3); i++) {
                    uint32_t v;

                    memcpy(&v, &b[i << 2], 4);
                    o[i] = v & 0xffffff;
                }
            } else {
                for (int i = 0; i < (m << 3); i++)
                    o[i] = b[i * 3] | (b[i * 3 + 1] << 8) | (b[i * 3 + 2] << 16);
            }
            b += m * 8 * bpp;
            o += m << 3;
        } else {
            for (int i = 0; i < (m << 3); i++, b += bpp) {
                const uint32_t col = hicolor_rgb(svga, c, b);

                for (int j = 0; j < c->dot_div; j++)
                    *o++ = col;
            }
        }
        p->last_idx = b[-1];
        k += m;
        n -= m;
    }
}

/* Dots in pairs: one 64-bit store. */
static inline void
put2(uint32_t *o, uint64_t v)
{
    memcpy(o, &v, 8);
}

/* Text: characters k to k + n - 1, as serialize_char() and the palette. */
static void
fast_text(svga_t *svga, vgacore_t *c, vgacore_priv_t *p, int k, int n, uint32_t *o, const uint32_t *pal, uint32_t pm)
{
    static const uint64_t two[4] = { 0, 0xffffffff00000000ULL, 0x00000000ffffffffULL, 0xffffffffffffffffULL };
    const ser_ctx_t      *x      = &p->sx;
    uint32_t              ma     = char_ma(c, x, k);
    uint32_t              font[2] = { x->font_b | (x->row & 0x1f), x->font_a | (x->row & 0x1f) };
    uint32_t              col[16];
    uint8_t               seen = 0;
    uint8_t               ofg = 0;
    uint8_t               obg = 0;
    uint8_t               last = 0;
    int                   dpc  = c->dots * c->dot_div;

    for (int v = 0; v < 16; v++)
        col[v] = pal[p->ac_lut[v] & pm];

    while (n > 0) {
        uint32_t a;
        uint32_t step;
        int      m = x->cshift ? 1 : addr_run(svga, c, ma, n, x->row, &a, &step);

        if (x->cshift) {
            ma   = char_ma(c, x, k);
            a    = crtc_maddr(svga, c, ma, x->row);
            step = 1;
        }
        for (int i = 0; i < m; i++, a += step, o += dpc) {
            uint32_t pl     = vram_planes(svga, a);
            uint8_t  ch     = pl;
            uint8_t  at     = pl >> 8;
            uint8_t  fg     = at & 0x0f;
            uint8_t  bg     = at >> 4;
            uint32_t f      = svga->vram[(((font[fg >> 3] | ((uint32_t) ch << 5)) & x->pmask) << 2) | 2];
            int      on_all = 0;
            uint64_t d;
            uint64_t b;

            seen |= at;
            if (x->blink_en) {
                bg &= 7;
                if ((at & 0x80) && x->blink_off)
                    fg = bg;
            }
            if (c->ext.ul_odd) {
                fg &= 7;
                on_all = x->ul_row && (at & 0x01);
            } else
                on_all = x->ul_row && ((at & 0x77) == 0x01);
            if (x->cur_row && ((ma + (uint32_t) i) == x->cursor)) {
                if (c->ext.cur_xor) {
                    uint8_t t = fg;

                    fg = bg;
                    bg = t;
                } else
                    on_all = 1;
            }
            if (on_all)
                f = 0xff;
            /* The ninth dot: the background, or the eighth again. */
            last = on_all || (x->lg && ((ch & 0xe0) == 0xc0) && (f & 1));
            ofg  = fg;
            obg  = bg;
            b    = col[bg] * 0x0000000100000001ULL;
            d    = (col[fg] ^ col[bg]) * 0x0000000100000001ULL;
            if (c->dot_div == 1) {
                put2(&o[0], b ^ (d & two[f >> 6]));
                put2(&o[2], b ^ (d & two[(f >> 4) & 3]));
                put2(&o[4], b ^ (d & two[(f >> 2) & 3]));
                put2(&o[6], b ^ (d & two[f & 3]));
                if (x->dots9)
                    o[8] = last ? col[fg] : col[bg];
            } else {
                for (int j = 0; j < 8; j++)
                    put2(&o[j << 1], b ^ (d & (0ULL - ((f >> (7 - j)) & 1))));
                if (x->dots9)
                    put2(&o[16], b ^ (d & (0ULL - (uint64_t) last)));
            }
            if (!x->dots9)
                last = f & 1;
        }
        ma += m;
        k += m;
        n -= m;
    }
    p->line_attr |= x->blink_en ? seen : 0;
    p->last_idx = p->ac_lut[last ? ofg : obg];
}

/* Graphics: display characters k to k + n - 1 of a FAST_* kind. */
static void
fast_run(svga_t *svga, vgacore_t *c, vgacore_priv_t *p, int kind, int k, int n, uint32_t *o, const uint32_t *pal, uint32_t pm)
{
    const ser_ctx_t *x    = &p->sx;
    uint32_t         ma   = char_ma(c, x, k);
    uint32_t         buf[256];
    uint32_t         last = 0;
    const uint32_t  *tab  = (c->ext.hicolor == 15) ? video_15to32 : video_16to32;
    int              dpp  = ((kind == FAST_PIX4) ? 2 : (c->ext.pix8 ? 2 : 4)) * ((kind == FAST_PIX4) ? 1 : c->dot_div);

    if (kind == FAST_TEXT) {
        fast_text(svga, c, p, k, n, o, pal, pm);
        return;
    }
    if ((kind == FAST_HI) && ((hicolor_bytes(c) != 2) || hicolor_odd(c))) {
        for (int i = 0; i < n; i++)
            fast_hicolor(svga, c, p, k + i, o + i * 8 * c->dot_div);
        return;
    }

    /* From here on in addresses. */
    if (c->ext.pix8 & 1)
        n <<= 1;
    while (n > 0) {
        uint32_t        a;
        uint32_t        step;
        const uint32_t *src;
        int             m = (n > 256) ? 256 : n;

        if (x->cshift) {
            /* Addresses held for more than one character. */
            int one = c->ext.pix8 & 1;

            for (int i = 0; i < m; i++) {
                int at = one ? (k + (i >> 1)) : (k + i);

                buf[i] = disp_planes(svga, c, crtc_maddr(svga, c, char_ma(c, x, at) + (one ? (i & 1) : 0), x->row));
            }
            k += one ? (m >> 1) : m;
            src = buf;
        } else {
            m = addr_run(svga, c, ma, m, x->row, &a, &step);
            if ((step == 1) && !c->ext.fb_swap)
                src = (const uint32_t *) &disp_mem(svga, c)[a << 2];
            else {
                for (int i = 0; i < m; i++, a += step)
                    buf[i] = disp_planes(svga, c, a);
                src = buf;
            }
            ma += m;
        }
        n -= m;
        last = src[m - 1];

        if (kind == FAST_PLANAR) {
            const uint64_t *pair = p->pair;

            for (int i = 0; i < m; i++) {
                uint32_t pl = src[i];
                uint64_t v  = ser_spread[pl & 0xff] | (ser_spread[(pl >> 8) & 0xff] << 1) | (ser_spread[(pl >> 16) & 0xff] << 2) |
                             (ser_spread[pl >> 24] << 3);

                v |= v >> 4; /* a pair in each even byte */
                if (c->dot_div == 1) {
                    put2(&o[0], pair[v & 0xff]);
                    put2(&o[2], pair[(v >> 16) & 0xff]);
                    put2(&o[4], pair[(v >> 32) & 0xff]);
                    put2(&o[6], pair[(v >> 48) & 0xff]);
                    o += 8;
                } else {
                    for (int j = 0; j < 4; j++, v >>= 16, o += 4) {
                        uint64_t two = pair[v & 0xff];

                        o[0] = o[1] = (uint32_t) two;
                        o[2] = o[3] = two >> 32;
                    }
                }
            }
        } else if (kind == FAST_NIB) {
            for (int i = 0; i < m; i++) {
                uint32_t pl = src[i];

                for (int j = 0; j < 4; j++, pl >>= 8, o += 2) {
                    o[0] = pal[(pl >> 4) & 0x0f & pm];
                    o[1] = pal[pl & 0x0f & pm];
                }
            }
        } else if ((kind == FAST_HI) || c->ext.hicolor) {
            for (int i = 0; i < m; i++, o += dpp << 1) {
                uint64_t lo = tab[src[i] & 0xffff] * 0x0000000100000001ULL;
                uint64_t hi = tab[src[i] >> 16] * 0x0000000100000001ULL;

                for (int j = 0; j < dpp; j += 2) {
                    put2(&o[j], lo);
                    put2(&o[dpp + j], hi);
                }
            }
        } else if (kind == FAST_COL8) {
            int dots = c->dot_div << 1;

            for (int i = 0; i < m; i++) {
                uint32_t pl = src[i];

                for (int j = 0; j < 4; j++, pl >>= 8, o += dots) {
                    uint64_t col = pal[pl & 0xff & pm] * 0x0000000100000001ULL;

                    put2(o, col);
                    if (dots == 4)
                        put2(&o[2], col);
                }
            }
        } else {
            for (int i = 0; i < m; i++, o += 4) {
                uint32_t pl = src[i];

                o[0] = pal[pl & 0xff & pm];
                o[1] = pal[(pl >> 8) & 0xff & pm];
                o[2] = pal[(pl >> 16) & 0xff & pm];
                o[3] = pal[(pl >> 24) & pm];
            }
        }
    }
    if (kind == FAST_PLANAR) /* the last pixel: bit 0 of each plane */
        last = p->acg_lut[(last & 1) | ((last >> 7) & 2) | ((last >> 14) & 4) | ((last >> 21) & 8)];
    else
        last = (last >> 24) & ((kind == FAST_NIB) ? 0x0f : 0xff);
    p->last_idx = last;
}

/* The colours of two 4-bit pixels at once, for the palette as it is. */
static void
pair_build(vgacore_priv_t *p, const uint32_t *pal, uint32_t pm)
{
    uint32_t col[16];

    for (int v = 0; v < 16; v++)
        col[v] = pal[p->acg_lut[v] & pm];
    if (p->pair_ok && !memcmp(col, p->pair_of, sizeof(col)))
        return;
    for (int v = 0; v < 256; v++)
        p->pair[v] = ((uint64_t) col[v >> 4] << 32) | col[v & 0x0f];
    memcpy(p->pair_of, col, sizeof(col));
    p->pair_ok = 1;
}

/* Draw characters [h0, h1) of the current line into its buffer. */
static void
draw_chars(svga_t *svga, int h0, int h1)
{
    vgacore_t      *c   = CORE(svga);
    vgacore_priv_t *p   = core_priv(c);
    int             dpc = c->dots * c->dot_div;
    int             ega = IS_EGA(c);
    /* Screen off (SR01 bit 5), the CRTC held (CR17 bit 7 clear) or a card's blanking (ext.blank): black. */
    int             off = (!(svga->crtc[0x17] & 0x80) && !c->ext.fb) || ((svga->seqregs[1] & 0x20) && !c->ext.no_scroff) || c->ext.blank;
    int             pas = (svga->attraddr & 0x20) || c->ext.no_pas; /* palette address source: the display runs */
    int             pan;
    int             col;
    int             D   = c->dots;
    uint8_t         bidx = border_idx(svga, c);
    /* out_rgb() without the per-dot test */
    const uint32_t *pal = ega ? c->ega_pal : (svga->pallook + c->ext.lut_base);
    uint32_t        pm  = ega ? 0x3f : svga->dac_mask;
    /* The attribute controller outputs too, for a card's line hook. */
    uint16_t       *ib  = c->keep_idx ? c->line_idx : NULL;
    int             fast;

    if (c->line_y < 0)
        return;
    if (h1 > c->htotal)
        h1 = c->htotal;
    if (h0 < h1)
        ser_ctx_build(svga, c, p);

    /* Panning in dots: 9-dot text counts 8, 0-7 as 0, 1-8; 8-bit colour moves in pixels. */
    pan = c->line_pan;
    if (c->dots >= 9)
        pan = (pan >= 8) ? 0 : (pan + 1);
    else
        pan = (pan & 7) % c->dots;
    if (c->ext.fb == 1)
        pan = c->line_pan;
    else if (c->ext.pix8 || p->sx.col8) {
        /* Bytes: AR13 bits 1-2, as in the 256-colour modes of two dots each. */
        pan = c->ext.pan_lo ? (c->line_pan & ((c->ext.pan_lo == 2) ? 7 : 3)) : ((((c->ext.pix8 == 2) ? c->line_pan : pan) & 6) >> 1);
        if (c->ext.pan_off)
            pan = 0;
        else if (c->ext.hicolor && (c->ext.pix8 != 3))
            pan -= pan % hicolor_bytes(c); /* whole pixels */
        else if (!c->ext.pix8)
            pan <<= 1;
    } else if ((c->ext.pix4p == 2) && c->ext.pan_off)
        pan = 0;
    else if (p->sx.mode)
        pan += c->ext.pan_add;
    fast = fast_kind(svga, c, p, pan, ib);
    if (fast == FAST_PLANAR)
        pair_build(p, pal, pm);
    if (!fast)
        p->line_attr = 0x80;

    col = (h0 - c->vis_hstart + c->htotal) % c->htotal;
    for (int h = h0; h < h1; h++, col = (col + 1 == c->htotal) ? 0 : (col + 1)) {
        uint32_t *o;
        int       k = h - c->skew;

        if (!p->hvis[h])
            continue;
        if ((col * dpc + dpc) > VGACORE_LINE_MAX)
            continue;
        o = &c->line_buf[col * dpc];

        if (off) {
            for (int i = 0; i < dpc; i++)
                o[i] = 0;
            if (ib) {
                for (int i = 0; i < dpc; i++)
                    ib[col * dpc + i] = VGACORE_IDX_BLACK;
            }
            /* Screen Off (SR01 bit 5) blanks the picture, but the attribute
               controller still runs and Input Status 1 bits 4-5 still follow
               its output: the PS/2 P70's POST (E000:4FAB) blanks the screen,
               then waits for those bits to toggle over a pattern in the first
               line, and reports 14901 if they never do. A held CRTC (CR17
               bit 7 clear) sends nothing through. */
            if (!(svga->crtc[0x17] & 0x80) && !c->ext.fb)
                p->last_idx = 0;
            else if (!c->line_active || (k < 0) || (k >= c->hdispend) || !pas)
                p->last_idx = bidx;
            else
                p->last_idx = ser_get(svga, c, k)[D - 1];
            continue;
        }
        if (!c->line_active || (k < 0) || (k >= c->hdispend) || !pas) {
            /* Border (or the palette being loaded: IBM shows the overscan colour then). */
            const uint8_t bb[4]  = { bidx, c->ext.border_hi ? (uint8_t) c->ext.border_hi : bidx,
                                     c->ext.border_hi ? (uint8_t) (c->ext.border_hi >> 8) : bidx, bidx };
            uint32_t      col32 = c->ext.hicolor ? hicolor_rgb(svga, c, bb) : (c->ext.no_border ? 0 : pal[bidx & pm]);
            if (c->ext.own_border)
                col32 = c->ext.border_rgb;
            for (int i = 0; i < dpc; i++)
                o[i] = col32;
            if (ib) {
                for (int i = 0; i < dpc; i++)
                    ib[col * dpc + i] = bidx & pm;
            }
            p->last_idx = bidx;
            continue;
        }

        if (fast) {
            /* As many as follow on from this one. */
            int n = h1 - h;

            if (n > (c->hdispend - k))
                n = c->hdispend - k;
            if (n > (c->htotal - col))
                n = c->htotal - col;
            if (n > (VGACORE_LINE_MAX / dpc - col))
                n = VGACORE_LINE_MAX / dpc - col;
            for (int i = 1; i < n; i++) {
                if (!p->hvis[h + i])
                    n = i;
            }
            if ((fast == FAST_TEXT) && (p->ser_k[k & 1] == k)) {
                /* Latched already: the panning showed the start of it. */
                const uint8_t *a = p->ser[k & 1];

                for (int j = 0; j < dpc; j++)
                    o[j] = pal[a[j / c->dot_div] & pm];
                p->last_idx  = a[D - 1];
                p->line_attr = 0x80;
                continue;
            }
            if (fast == FAST_WIDE)
                draw_wide(svga, c, p, k, n, pan, o, ib ? &ib[col * dpc] : NULL);
            else
                fast_run(svga, c, p, fast, k, n, o, pal, pm);
            h += n - 1;
            col += n - 1;
            continue;
        }

        {
            const uint8_t *a = ser_get(svga, c, k);

            if (c->ext.hicolor && ((D == 8) || (c->ext.pix8 == 2))) {
                /* The DAC joins bytes to pixels from the start of the display
                   on; a pixel of three runs over into the next character. */
                int sh  = c->ext.pix8 ? 0 : 1;     /* dots a byte lasts */
                int bpc = D >> sh;                 /* bytes a character */
                int bpp = hicolor_bytes(c);
                int b0  = k * bpc;                 /* the character's first byte */
                int n   = b0 / bpp;                /* the pixel it is in */
                int d   = ((n * bpp - b0) << sh) * c->dot_div;
                int dpp = (bpp << sh) * c->dot_div;

                for (; d < dpc; d += dpp, n++) {
                    uint8_t  b[4] = { 0, 0, 0, 0 };
                    uint32_t col32;

                    for (int i = 0; i < bpp; i++) {
                        int at = n * bpp + pan + i;

                        b[i] = ser_get(svga, c, at / bpc)[(at % bpc) << sh];
                    }
                    col32 = hicolor_rgb(svga, c, b);
                    for (int j = (d < 0) ? 0 : d; (j < d + dpp) && (j < dpc); j++) {
                        o[j] = col32;
                        if (ib)
                            ib[col * dpc + j] = b[0];
                    }
                }
                p->last_idx = ser_get(svga, c, k)[D - 1];
            } else if (!pan) {
                if (c->dot_div == 1) {
                    for (int j = 0; j < D; j++)
                        o[j] = pal[a[j] & pm];
                    if (ib) {
                        for (int j = 0; j < D; j++)
                            ib[col * dpc + j] = a[j] & pm;
                    }
                } else {
                    for (int j = 0; j < dpc; j++)
                        o[j] = pal[a[j / c->dot_div] & pm];
                    if (ib) {
                        for (int j = 0; j < dpc; j++)
                            ib[col * dpc + j] = a[j / c->dot_div] & pm;
                    }
                }
                p->last_idx = a[D - 1];
            } else {
                const uint8_t *b = NULL;
                uint8_t        idx = 0;

                for (int j = 0; j < D; j++) {
                    int s = j + pan;

                    if (s < D)
                        idx = a[s];
                    else {
                        if (!b)
                            b = ser_get(svga, c, k + 1);
                        idx = b[s - D];
                    }
                    for (int i = 0; i < c->dot_div; i++) {
                        o[j * c->dot_div + i] = pal[idx & pm];
                        if (ib)
                            ib[col * dpc + j * c->dot_div + i] = idx & pm;
                    }
                }
                p->last_idx = idx;
            }
        }
    }
    c->drawn_chars = h1;
}

void
vgacore_catch_up(svga_t *svga)
{
    vgacore_t *c = CORE(svga);
    int        hc;

    if (!c || !c->line_running || svga->override)
        return;
    hc = beam_hc(svga);
    if (hc > c->drawn_chars) {
        core_priv(c)->line_skip = 0; /* something looks at it: draw it */
        draw_chars(svga, c->drawn_chars, hc);
    }
}

/* Before the first write of a frame to the screen buffer: wait until the frame
   shown last has been taken from it. A frame that changes nothing doesn't wait. */
static void
buffer_wait(svga_t *svga)
{
    vgacore_priv_t *p = core_priv(CORE(svga));

    if (!p->buf_waited) {
        video_wait_for_buffer_monitor(svga->monitor);
        p->buf_waited = 1;
    }
}

static void
output_line(svga_t *svga)
{
    vgacore_t      *c = CORE(svga);
    vgacore_priv_t *p = core_priv(c);
    monitor_t      *m = svga->monitor;
    int             y;
    int             w = c->out_w * c->out_rep;

    if ((c->line_y < 0) || svga->override || !m || !m->target_buffer)
        return;

    y = c->ext.ilace ? ((c->line_y << 1) | c->field) : (c->line_y << p->vdouble);
    if (y >= 2048)
        return;
    buffer_wait(svga);
    if (w > m->target_buffer->w)
        w = m->target_buffer->w;

    for (int r = 0; r <= p->vdouble; r++) {
        uint32_t *dst = &m->target_buffer->line[(y + r) & 0x7ff][0];

        if (c->out_rep == 2) {
            for (int x = 0; x < w; x++)
                dst[x] = c->line_buf[(x >> 1) * c->out_div + c->out_ph];
        } else if (c->out_div == 2) {
            for (int x = 0; x < w; x++)
                dst[x] = c->line_buf[(x << 1) + c->out_ph];
        } else if (c->out_div > 2) {
            for (int x = 0; x < w; x++)
                dst[x] = c->line_buf[x * c->out_div + c->out_ph];
        } else
            memcpy(dst, c->line_buf, w * sizeof(uint32_t));
    }
    if (c->line_hook)
        c->line_hook(svga, y, p->vdouble + 1, w);
    p->blit_pending = 1;
}

static void
blit_frame(svga_t *svga)
{
    vgacore_t      *c = CORE(svga);
    vgacore_priv_t *p = core_priv(c);
    monitor_t      *m = svga->monitor;
    int             xs;
    int             ys;
    int             ox;
    int             oy;
    int             x_start;
    int             y_start;

    if (svga->override || !m)
        return;
    /* A CRTC not set up yet (all registers 0) runs through hundreds of
       thousands of frames a second. No monitor follows past 500 Hz, and each
       one shown costs the host a whole picture. */
    if ((timer_get_now_u64() - p->blit_time) < (2000ULL * TIMER_USEC))
        return;
    p->blit_time = timer_get_now_u64();
    if (svga->dpms) {
        /* A card's syncs are off: the monitor sleeps, its screen black. */
        p->buf_waited = 0;
        if (!m->mon_dpms) {
            video_wait_for_buffer_monitor(m);
            if (m->target_buffer && m->target_buffer->dat)
                memset(m->target_buffer->dat, 0, (size_t) m->target_buffer->w * m->target_buffer->h * 4);
            video_blit_memtoscreen_monitor(0, 0, m->mon_xsize, m->mon_ysize, m);
            m->mon_dpms = 1;
        }
        p->blit_pending = 0;
        return;
    }
    if (m->mon_dpms) {
        m->mon_dpms = 0;
        p->reg_gen++; /* every line again */
    }
    if (c->frame_done) {
        if (m->target_buffer)
            buffer_wait(svga);
        p->buf_waited = 0;
        c->frame_done(svga, c->frame_priv);
        p->blit_pending = 0;
        return;
    }

    xs = c->act_w * c->out_rep;
    ys = c->act_h;
    if ((xs < 64) || (ys < 32)) {
        /* No usable display (CRTC not set up): show the whole raster. */
        xs = (c->out_w >= 64) ? (c->out_w * c->out_rep) : 640;
        ys = (c->out_h >= 32) ? c->out_h : 200;
    }
    ox = enable_overscan ? (c->out_w * c->out_rep - xs) : 0;
    oy = enable_overscan ? (c->out_h - ys) : 0;
    if (ox < 0)
        ox = 0;
    if (oy < 0)
        oy = 0;
    x_start = enable_overscan ? 0 : (c->act_x * c->out_rep);
    y_start = enable_overscan ? 0 : c->act_y;

    /* A flat panel's controller shows the active display its own way (the NeoMagic). */
    if (svga->panel_blit && m->target_buffer)
        buffer_wait(svga);
    p->buf_waited = 0;
    if (svga->panel_blit && svga->panel_blit(svga, c->act_x * c->out_rep, c->act_y, xs, ys)) {
        p->blit_pending = 0;
        return;
    }

    if ((xs != m->mon_xsize) || (ys != m->mon_ysize) || video_force_resize_get_monitor(m)) {
        p->reg_gen++; /* a new screen buffer size: draw every line again */
        m->mon_xsize = xs;
        m->mon_ysize = ys;
        if ((xs + ox > 2048) || (ys + oy > 2048)) {
            ox = oy = 0;
            m->mon_suppress_overscan = 1;
        } else
            m->mon_suppress_overscan = 0;
        set_screen_size_monitor(xs + ox, ys + oy, m);
        if (video_force_resize_get_monitor(m))
            video_force_resize_set_monitor(0, m);
    }

    video_blit_memtoscreen_monitor(x_start, y_start, xs + ox, ys + oy, m);
    p->blit_pending = 0;
}

/* ---------------------------------------------------------------------------
   The EGA's light pen. The pen sees the dot under it as the beam draws it:
   the address counter's value there goes to CR10/11 and Input Status 1 bit 1
   comes on, until a program clears the latch (3?B). An access to 3?C sets the
   latch by hand.
   ------------------------------------------------------------------------- */

/* At the end of a display line: is the pen on it? */
static void
pen_line(svga_t *svga, vgacore_t *c)
{
    const vgacore_priv_t *p   = core_priv(c);
    int                   dpc = c->dots * c->dot_div;
    double                fx;
    double                fy;
    int                   x;
    int                   y;
    int                   row;

    if (c->pen_hit || c->lightpen_latched || svga->override || !c->line_active || (c->line_y < 0) || (dpc <= 0) ||
        !c->pen_pos(svga, &fx, &fy))
        return;
    /* The window is what blit_frame() shows. */
    x   = enable_overscan ? (int) (fx * (c->out_w - 1)) : (c->act_x + (int) (fx * (c->act_w - 1)));
    y   = enable_overscan ? (int) (fy * (c->out_h - 1)) : (c->act_y + (int) (fy * (c->act_h - 1)));
    row = c->line_y << p->vdouble;
    if ((y < row) || (y > (row + p->vdouble)) || (x < c->act_x) || (x >= (c->act_x + c->act_w)))
        return;
    c->pen_hit = 1;
    c->pen_x   = x;
    c->pen_y   = y;
    c->pen_ma  = vgacore_char_ma(svga, ((x - c->act_x) * c->out_div) / dpc) & 0xffff;
}

/* The frame is drawn: is there light under the pen? */
static void
pen_frame(svga_t *svga, vgacore_t *c)
{
    if (c->pen_hit && !c->lightpen_latched && c->pen_lit && c->pen_lit(svga, c->pen_x, c->pen_y)) {
        c->lightpen_latched = 1;
        c->lightpen         = c->pen_ma;
    }
    c->pen_hit = 0;
}

/* 3?B clears the latch, 3?C sets it where the beam is: reads and writes alike. */
static void
pen_port(svga_t *svga, vgacore_t *c, uint16_t addr)
{
    int k;

    if ((addr & 0x0f) == 0x0b)
        c->lightpen_latched = 0;
    else if (!c->lightpen_latched) {
        k = beam_hc(svga) - c->skew;
        if (k > c->hdispend)
            k = c->hdispend;
        c->lightpen         = vgacore_char_ma(svga, (k < 0) ? 0 : k) & 0xffff;
        c->lightpen_latched = 1;
    }
}

/* ---------------------------------------------------------------------------
   The line and frame sequencing
   ------------------------------------------------------------------------- */

/* One scanline of the picture on. */
static void
step_row(svga_t *svga, vgacore_t *c)
{
    if ((c->ext.dscan34 ? (c->dscan_n < 3) : c->dscan) && !c->dscan_ff) {
        c->dscan_ff = 1;
        return;
    }
    c->dscan_ff = 0;
    c->dscan_n  = (c->dscan_n + 1) & 3;
    if (c->row_scan >= (c->ext.rows_x2 ? (((svga->crtc[0x09] & 0x1f) << 1) | 1) : (svga->crtc[0x09] & 0x1f))) {
        c->row_scan = 0;
        c->ma_row += c->ext.row_step ? c->ext.row_step : ((uint32_t) (svga->crtc[0x13] | c->ext.row_hi) * c->ext.row_mul);
    } else
        c->row_scan = (c->row_scan + 1) & 0x1f;
}

/* Move the row scan and address counters on to the next scanline (two
   scanlines of the picture when interlaced). */
static void
advance_rows(svga_t *svga, vgacore_t *c)
{
    if (c->ext.fb)
        return; /* vgacore_setup_line() works them out */
    if (c->vc == c->line_compare) {
        /* Line compare: the next line starts at address 0, row 0. */
        c->ma_row       = c->ext.split_hi;
        c->ma_hi        = c->ext.split_hi;
        c->row_scan     = 0;
        c->dscan_ff     = 0;
        c->dscan_n      = 0;
        c->line_cmp_hit = 1;
        if (c->field)
            step_row(svga, c);
        return;
    }
    step_row(svga, c);
    if (c->ext.ilace)
        step_row(svga, c);
}

static void
frame_start(svga_t *svga, vgacore_t *c)
{
    c->vc           = 0;
    c->row_scan     = (svga->crtc[0x08] & 0x1f) << c->ext.rows_x2;
    c->dscan_ff     = 0;
    c->dscan_n      = 0;
    c->ma_row       = c->start_latch;
    c->ma_hi        = c->start_latch & ~0xffffu;
    c->line_cmp_hit = 0;
    c->field        = c->ext.ilace ? !c->field : 0;
    if (c->field)
        step_row(svga, c); /* the odd field starts a scanline further on */
    core_priv(c)->frame_lines = 0;
}

void
vgacore_poll(void *priv)
{
    svga_t         *svga = (svga_t *) priv;
    vgacore_t      *c    = CORE(svga);
    vgacore_priv_t *p    = core_priv(c);
    int             last_row;

    /* The end of line vc: finish it, unless it is what it was last time. */
    if (!svga->override) {
        if (p->line_skip) {
            /* The screen buffer still holds it. */
            p->last_idx     = line_rec(c)->last_idx;
            p->blit_pending = 1;
        } else {
            if (c->drawn_chars < c->htotal)
                draw_chars(svga, c->drawn_chars, c->htotal);
            if (c->line_render && (c->line_y >= 0))
                c->line_render(svga);
            /* Not over a blanked screen. */
            if (p->ptr_line && ((svga->crtc[0x17] & 0x80) || c->ext.fb) && (!(svga->seqregs[1] & 0x20) || c->ext.no_scroff) && !c->ext.blank)
                c->pointer(svga, pointer_line(c), 1);
            output_line(svga);
            if ((c->line_y >= 0) && (c->vc < VIS_MAX_V)) {
                line_rec_t *r = line_rec(c);

                if (!r->gen || (r->reg_gen != p->line_reg_gen) || (r->ma_line != c->ma_line) || (r->ma_top != c->ma_hi) ||
                    (r->row_scan != c->row_scan))
                    line_mask(svga, c, p, r);
                r->gen      = p->line_ctr;
                r->reg_gen  = p->line_reg_gen;
                r->ma_line  = c->ma_line;
                r->ma_top   = c->ma_hi;
                r->line_y   = c->line_y;
                r->row_scan = c->row_scan;
                r->pan      = c->line_pan;
                r->flags    = line_flags(svga, c);
                r->last_idx = p->last_idx;
                r->ptr      = p->ptr_line;
                r->cur_gen  = p->line_cur_gen;
                r->fmask    = 7;
                if ((p->sx.mode == 0) && (p->cur_gen == p->line_cur_gen)) {
                    uint32_t cur = cursor_addr(svga, c);

                    if ((cur < r->ma_lo) || (cur > r->ma_hi))
                        r->fmask &= ~2;
                    if (!(p->line_attr & 0x80))
                        r->fmask &= ~4;
                }
            }
        }
    } else
        p->buf_waited = 0; /* another part of the card shows its frames now */
    p->line_ctr++;
    last_row = (c->line_y >= 0) && (c->line_y == (c->vis_lines - 1));

    if (c->pen_pos)
        pen_line(svga, c);

    /* The counters for the next line. */
    if (c->vc < c->vdispend)
        advance_rows(svga, c);
    c->vc++;

    if (c->vc == c->vdispend) {
        /* The end of the active display: the vertical interrupt (unless held
           cleared by CR11 bit 4). */
        if (svga->crtc[0x11] & 0x10) {
            c->retrace_irq = 1;
            irq_update(svga);
        }
        if (svga->vblank_start)
            svga->vblank_start(svga);
    }
    if (c->vc == c->vsync_start) {
        /* The start of vertical retrace: the start address is latched, the
           blink counter moves. */
        c->start_latch = (((uint32_t) svga->crtc[0x0c] << 8) | svga->crtc[0x0d] | c->ext.start_hi) << c->ext.start_shift;
        c->start_latch += c->ext.start_add;
        c->fb_latch = c->ext.fb_start;
        c->frame++;
        c->cursor_blink_on = c->ext.blink_half ? !((c->frame / c->ext.blink_half) & 1) : !(c->frame & (c->ext.cur_slow ? 0x10 : 0x08));
        c->attr_blink_on   = (c->ext.blink_chr && !(svga->gdcreg[0x06] & 0x01))
                                 ? ((c->frame % c->ext.blink_chr) < c->ext.blink_chr_on)
                                 : !(c->frame & 0x10);
        svga->memaddr_latch = c->start_latch;
        if (svga->vsync_callback)
            svga->vsync_callback(svga);
        if (svga->monitor)
            svga->monitor->mon_changeframecount = 2;
    }
    if (c->vc >= c->vtotal)
        frame_start(svga, c);

    if (last_row || (!c->vis_lines && (c->vc == 0))) {
        if (c->pen_pos)
            pen_frame(svga, c);
        blit_frame(svga);
    }

    /* Legacy mirrors. */
    svga->vc       = c->vc;
    svga->scanline = c->row_scan;
    svga->displine = (c->line_y >= 0) ? c->line_y : 0;
    svga->dispon   = c->vc < c->vdispend;
    svga->memaddr  = c->ma_row;
    if (svga->line_callback)
        svga->line_callback(svga);

    /* The next line starts now, at this event's own time: not the last
       start plus a line, which keeps any error for good. A first event that
       came a line early (as after a reset) put the line start a line ahead
       of the CPU's clock, every status read then saw character 0 and, with
       display enable skew 1, never active display (the IBM EGA BIOS's
       display test failed and it skipped sizing its memory). */
    c->line_start_full = timer_get_now_u64();
    vgacore_setup_line(svga);
    timer_advance_u64(&svga->timer, (uint64_t) line_time(c));
}

/* ---------------------------------------------------------------------------
   Status
   ------------------------------------------------------------------------- */

static uint8_t
input_status_1(svga_t *svga)
{
    vgacore_t      *c  = CORE(svga);
    vgacore_priv_t *p  = core_priv(c);
    int             hc_raw = beam_hc(svga);
    int             hc = hc_raw;
    int             vc = c->vc;
    int             disp;
    uint8_t         ret = 0;
    int             vmul = ((svga->crtc[0x17] & 0x04) && !c->ext.fb) ? 2 : 1;
    int             mux;
    int             idx;
    int             n;

    if (hc >= c->htotal) {
        hc = 0;
        vc++;
        if (vc >= c->vtotal)
            vc = 0;
    }
    /* vgacore_catch_up() with the beam position already known. */
    if (c->line_running && !svga->override && (hc_raw > c->drawn_chars)) {
        p->line_skip = 0; /* the diagnostic bits need its dots */
        draw_chars(svga, c->drawn_chars, hc_raw);
    }

    disp = (vc < c->vdispend) && (hc >= c->skew) && (hc < (c->hdispend + c->skew));
    if (!disp)
        ret |= 0x01;
    n = vc / vmul;
    if ((n >= p->vs_lo) && (n < p->vs_hi))
        ret |= 0x08;

    /* Diagnostic bits 4-5: two of the colour outputs, chosen by AR12 bits 4-5. */
    idx = p->last_idx;
    mux = (svga->attrregs[0x12] >> 4) & 3;
    if (!IS_EGA(c)) {
        /* VGA: 00 P2/P0, 01 P5/P4, 10 P3/P1, 11 P7/P6 (bit 5/bit 4). */
        static const uint8_t lo[4] = { 0, 4, 1, 6 };
        static const uint8_t hi[4] = { 2, 5, 3, 7 };

        ret |= ((idx >> lo[mux]) & 1) << 4 | ((idx >> hi[mux]) & 1) << 5;
    } else switch (mux) {
        case 0:
            ret |= ((idx >> 0) & 1) << 4 | ((idx >> 2) & 1) << 5; /* blue, red */
            break;
        case 1:
            ret |= ((idx >> 3) & 1) << 4 | ((idx >> 1) & 1) << 5; /* secondary blue, green */
            break;
        case 2:
            ret |= ((idx >> 5) & 1) << 4 | ((idx >> 4) & 1) << 5; /* secondary red, secondary green */
            break;
        default:
            break;
    }

    svga->cgastat = ret;
    return ret;
}

static uint8_t
input_status_0(svga_t *svga)
{
    vgacore_t *c   = CORE(svga);
    uint8_t    ret = 0;

    if (IS_EGA(c)) {
        int sw = (svga->miscout >> 2) & 3;
        if (c->ega_switches & (8 >> sw))
            ret |= 0x10;
        ret |= 0x60; /* feature inputs FEAT0/FEAT1: nothing on them, pulled up */
    } else {
        /* Switch sense: the monitor's sense comparator against the DAC output. */
        if (svga->cable_connected) {
            if (((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x4e) ||
                (svga->vgapal[0].r >= 0x26) || (svga->vgapal[0].g >= 0x26) ||
                (svga->vgapal[0].b >= 0x26))
                ret = 0;
            else
                ret = 0x10;
        } else {
            /* No monitor on this connector (the PS/55 Display Adapter's or
               the P70 plasma panel's machines): the comparator still trips
               from a level of 10 on any gun, as the old core has it (vid_svga.c);
               the P70's POST reads that to find its panel. */
            if ((svga->vgapal[0].r >= 10) || (svga->vgapal[0].g >= 10) || (svga->vgapal[0].b >= 10))
                ret = 0;
            else
                ret = 0x10;
        }
    }
    if (c->retrace_irq)
        ret |= 0x80;
    return ret;
}

/* ---------------------------------------------------------------------------
   Port I/O
   ------------------------------------------------------------------------- */

static void
update_mapping(svga_t *svga)
{
    switch (svga->gdcreg[0x06] & 0x0c) {
        case 0x00:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
            break;
        case 0x04:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
            break;
        case 0x08:
            mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
            break;
        default:
            mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
            break;
    }
}

/* Is a 3Bx/3Dx port decoded with the Misc Output I/O address select? */
static int
port_decoded(svga_t *svga, uint16_t addr)
{
    if ((addr & 0x3f0) == 0x3b0)
        return !(svga->miscout & 1);
    if ((addr & 0x3f0) == 0x3d0)
        return svga->miscout & 1;
    return 1;
}

static void
crtc_write(svga_t *svga, uint8_t val)
{
    vgacore_t *c   = CORE(svga);
    int        ega = IS_EGA(c);
    int        idx = svga->crtcreg & (ega ? 0x1f : 0x3f);
    uint8_t    old;

    if (idx > 0x18)
        return;
    if (!ega && (svga->crtc[0x11] & 0x80)) {
        /* Write protect: CR00-CR07, but for CR07 bit 4 (line compare bit 8). */
        if (idx < 7)
            return;
        if (idx == 7)
            val = (svga->crtc[7] & ~(0x10 | c->cr07_open)) | (val & (0x10 | c->cr07_open));
    }
    old = svga->crtc[idx];
    if (old == val)
        return;

    vgacore_catch_up(svga);
    svga->crtc[idx] = val;

    switch (idx) {
        case 0x0c:
        case 0x0d:
            /* The start address takes effect at the next vertical retrace. */
            break;
        case 0x0e:
        case 0x0f:
        case 0x0a:
        case 0x0b:
        case 0x14:
            break;
        case 0x13:
            /* Several cards count an offset of 0 as 100h, in their timing hooks. */
            if (!old || !val)
                vgacore_recalctimings(svga);
            break;
        case 0x11:
            if (!(val & 0x10))
                c->retrace_irq = 0; /* bit 4 clear: clears and holds the interrupt */
            irq_update(svga);
            if ((old ^ val) & 0x0f)
                vgacore_recalctimings(svga);
            break;
        default:
            vgacore_recalctimings(svga);
            break;
    }
}

static uint8_t
crtc_read(svga_t *svga)
{
    vgacore_t *c   = CORE(svga);
    int        idx = svga->crtcreg & 0x3f;

    if (IS_EGA(c)) {
        switch (idx & 0x1f) {
            case 0x0c ... 0x0f:
                return svga->crtc[idx & 0x1f];
            case 0x10:
                return c->lightpen >> 8;
            case 0x11:
                return c->lightpen & 0xff;
            default:
                return 0xff;
        }
    }
    switch (idx) {
        case 0x00 ... 0x18:
            return svga->crtc[idx];
        case 0x22:
            return svga->latch.b[svga->gdcreg[0x04] & 0x03];
        case 0x24:
            return svga->attrff ? 0x80 : 0x00;
        case 0x26:
            return svga->attraddr & 0x3f;
        default:
            return 0xff;
    }
}

/* A write that does not change what the lines drawn so far show: no line needs
   drawing again for it. Programs drawing in 16 colours write such registers all
   the time (the index ports, SR02, GR00-GR04, GR08). The cursor's registers are
   counted on their own (cur_gen), the start address is seen in ma_line, and a
   change to anything crtc_write() or the code below calls recalctimings for
   counts there as well. */
static int
port_quiet(svga_t *svga, uint16_t addr, uint8_t val)
{
    vgacore_t     *c   = CORE(svga);
    int            ega = IS_EGA(c);
    int            idx;
    const uint8_t *gr = svga->gdcreg;

    switch (addr) {
        case 0x3b4:
        case 0x3d4:
        case 0x3c4:
        case 0x3ce:
        case 0x3c7:
        case 0x3c8:
            return 1;
        case 0x3b5:
        case 0x3d5:
            idx = svga->crtcreg & (ega ? 0x1f : 0x3f);
            if (idx > 0x18)
                return 0;
            if (svga->crtc[idx] == val)
                return 1;
            if ((idx == 0x0a) || (idx == 0x0b) || (idx == 0x0e) || (idx == 0x0f)) {
                core_priv(c)->cur_gen++;
                core_priv(c)->line_skip = 0;
                return 1;
            }
            return (idx == 0x0c) || (idx == 0x0d);
        case 0x3c0:
            if (!svga->attrff)
                return !((svga->attraddr ^ val) & 0x20);
            return svga->attrregs[svga->attraddr & 0x1f] == val;
        case 0x3c2:
            return svga->miscout == val;
        case 0x3c5:
            return (svga->seqaddr <= 4) && ((svga->seqaddr == 2) || (svga->seqregs[svga->seqaddr] == val));
        case 0x3c6:
            return svga->dac_mask == val;
        case 0x3c9:
            return svga->dac_pos < 2;
        case 0x3cf:
            idx = svga->gdcaddr;
            if (idx > 8)
                return 0;
            if ((gr[idx] == val) || ((idx != 5) && (idx != 6)))
                return 1;
            return !((gr[idx] ^ val) & ((idx == 5) ? 0x60 : 0x01));
        default:
            return 0;
    }
}

void
vgacore_out(uint16_t addr, uint8_t val, svga_t *svga)
{
    vgacore_t *c   = CORE(svga);
    int        ega = IS_EGA(c);
    uint8_t    old;

    if (!port_decoded(svga, addr))
        return;
    if (!port_quiet(svga, addr, val))
        vgacore_invalidate(svga);

    switch (addr) {
        case 0x3b4:
        case 0x3d4:
            svga->crtcreg = val & (ega ? 0x1f : 0x3f);
            break;
        case 0x3b5:
        case 0x3d5:
            crtc_write(svga, val);
            break;
        case 0x3ba:
        case 0x3da:
            /* Feature control: bits 0-1 drive the feature connector; nothing there. */
            c->feature_ctl = val;
            break;
        case 0x3bb ... 0x3bc:
        case 0x3db ... 0x3dc:
            if (ega)
                pen_port(svga, c, addr);
            break;

        case 0x3c0:
        case 0x3c1:
            /* EGA: the manual names 3C0 alone, but IBM's EGA BIOS writes the
               data at 3C1 in its POST tests (C000:0D15, used at 0405-0416 and
               in the memory test), so the card takes writes there as well. */
            if (!svga->attrff) {
                vgacore_catch_up(svga);
                svga->attraddr = val & 0x3f;
                /* Bit 5 clear: the palette is being loaded and the display shows the border. */
            } else {
                int i = svga->attraddr & 0x1f;

                /* The palette registers take writes only while the display
                   does not use them (palette address source clear). */
                if ((i < 0x10) && (svga->attraddr & 0x20) && !ega) {
                    svga->attrff ^= 1;
                    break;
                }
                /* A VGA has no attribute registers past AR14. The Windows
                   3.0 driver of the C&T cards writes AR16, and takes a card
                   that keeps it for another maker's. */
                if ((i > 0x14) && !(svga->adv_flags & FLAG_EXT_AR) && !ega) {
                    svga->attrff ^= 1;
                    break;
                }
                old = svga->attrregs[i];
                if (old != val) {
                    vgacore_catch_up(svga);
                    svga->attrregs[i] = val;
                    if (i == 0x11)
                        svga->overscan_color = border_out(svga, c);
                    if ((i == 0x10) && ((old ^ val) & 0x41))
                        vgacore_recalctimings(svga);
                    if (i < 0x10)
                        svga->egapal[i] = val & 0x3f;
                }
            }
            svga->attrff ^= 1;
            break;

        case 0x3c2:
            old           = svga->miscout;
            vgacore_catch_up(svga);
            svga->miscout = val;
            svga->vidclock = val & 4;
            if ((old ^ val) & 0xcd)
                vgacore_recalctimings(svga);
            if ((old ^ val) & 0x02)
                update_mapping(svga);
            break;

        case 0x3c3:
            if (!ega) {
                ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
                xga_t     *xga = (xga_t *) svga->xga;

                if (xga_active && xga)
                    xga->on = (val & 0x01) ? 0 : 1;
                if (ibm8514_active && dev)
                    dev->on = (val & 0x01) ? 0 : 1;
                c->vga_enable_3c3 = val & 1;
                vgacore_recalctimings(svga);
            }
            break;

        case 0x3c4:
            svga->seqaddr = val & (ega ? 0x07 : 0x07);
            break;
        case 0x3c5:
            if (svga->seqaddr > 4)
                break;
            old = svga->seqregs[svga->seqaddr];
            if (old == val)
                break;
            vgacore_catch_up(svga);
            svga->seqregs[svga->seqaddr] = val;
            switch (svga->seqaddr) {
                case 1:
                    if ((old ^ val) & 0x2d)
                        vgacore_recalctimings(svga);
                    break;
                case 2:
                    svga->writemask = val & 0x0f;
                    break;
                case 4:
                    svga->chain4 = !ega && (val & 0x08);
                    break;
                default:
                    break;
            }
            break;

        case 0x3c6:
            if (!ega && (svga->dac_mask != val)) {
                vgacore_catch_up(svga);
                svga->dac_mask = val;
                svga->overscan_color = border_out(svga, c);
            }
            break;
        case 0x3c7:
            if (!ega) {
                svga->dac_addr   = val;
                svga->dac_pos    = 0;
                svga->dac_status = 0x03; /* read mode */
            }
            break;
        case 0x3c8:
            if (!ega) {
                svga->dac_addr   = val;
                svga->dac_pos    = 0;
                svga->dac_status = 0x00;
            }
            break;
        case 0x3c9:
            if (ega)
                break;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_r = val & ((svga->ramdac_type == RAMDAC_8BIT) ? 0xff : 0x3f);
                    svga->dac_pos++;
                    break;
                case 1:
                    svga->dac_g = val & ((svga->ramdac_type == RAMDAC_8BIT) ? 0xff : 0x3f);
                    svga->dac_pos++;
                    break;
                default:
                    vgacore_catch_up(svga);
                    svga->vgapal[svga->dac_addr & 0xff].r = svga->dac_r;
                    svga->vgapal[svga->dac_addr & 0xff].g = svga->dac_g;
                    svga->vgapal[svga->dac_addr & 0xff].b = val & ((svga->ramdac_type == RAMDAC_8BIT) ? 0xff : 0x3f);
                    dac_update(svga, svga->dac_addr & 0xff);
                    if ((svga->dac_addr & 0xff) == (svga->attrregs[0x11] & svga->dac_mask))
                        svga->overscan_color = border_out(svga, c);
                    svga->dac_addr = (svga->dac_addr + 1) & 0xff;
                    svga->dac_pos  = 0;
                    break;
            }
            break;

        case 0x3ca:
        case 0x3cc:
            /* EGA: graphics 1 and 2 position registers (latched, unused). */
            if (ega)
                c->gpos[(addr >> 1) & 1] = val;
            break;

        case 0x3ce:
            svga->gdcaddr = val & 0x0f;
            break;
        case 0x3cf:
            if (svga->gdcaddr > 8)
                break;
            old = svga->gdcreg[svga->gdcaddr];
            svga->gdcreg[svga->gdcaddr] = val;
            if (old == val)
                break;
            switch (svga->gdcaddr) {
                case 0x05:
                    svga->writemode = val & 3;
                    svga->readmode  = val & 8;
                    if ((old ^ val) & 0x60) {
                        svga->gdcreg[svga->gdcaddr] = old;
                        vgacore_catch_up(svga);
                        svga->gdcreg[svga->gdcaddr] = val;
                    }
                    break;
                case 0x06:
                    if ((old ^ val) & 0x01) {
                        svga->gdcreg[svga->gdcaddr] = old;
                        vgacore_catch_up(svga);
                        svga->gdcreg[svga->gdcaddr] = val;
                    }
                    if ((old ^ val) & 0x0c) {
                        update_mapping(svga);
                        /* An XGA's 64 KB aperture at A0000h gives the window
                           back to the VGA (as the old core's svga_out()). */
                        if (xga_active && svga->xga && ((val & 0x0c) == 0x04)) {
                            ((xga_t *) svga->xga)->on = 0;
                            vgacore_restore_mapping(svga);
                        }
                    }
                    break;
                case 0x02:
                    svga->colourcompare = val;
                    break;
                case 0x04:
                    svga->readplane = val & 3;
                    break;
                case 0x07:
                    svga->colournocare = val;
                    break;
                default:
                    break;
            }
            /* A card's timing_hook may go by the graphics and shift modes. */
            if (c->timing_hook && (((svga->gdcaddr == 0x05) && ((old ^ val) & 0x60)) ||
                                   ((svga->gdcaddr == 0x06) && ((old ^ val) & 0x01))))
                vgacore_recalctimings(svga);
            break;

        default:
            break;
    }
}

uint8_t
vgacore_in(uint16_t addr, svga_t *svga)
{
    vgacore_t *c   = CORE(svga);
    int        ega = IS_EGA(c);
    uint8_t    ret = 0xff;

    if (!port_decoded(svga, addr))
        return 0xff;

    switch (addr) {
        case 0x3b4:
        case 0x3d4:
            if (!ega)
                ret = svga->crtcreg;
            break;
        case 0x3b5:
        case 0x3d5:
            ret = crtc_read(svga);
            break;
        case 0x3ba:
        case 0x3da:
            /* An MCA XGA's BIOS needs the status read to take time (the old
               core's delay, there for every MCA machine). */
            if (xga_active && svga->xga && (((xga_t *) svga->xga)->bus & DEVICE_MCA))
                cycles -= (int) (isa_timing * 8);
            svga->attrff = 0;
            ret          = input_status_1(svga);
            if (ega) {
                /* Light pen: switch open (bit 2), trigger (bit 1). */
                ret |= 0x04;
                if (c->lightpen_latched)
                    ret |= 0x02;
            }
            break;
        case 0x3bb ... 0x3bc:
        case 0x3db ... 0x3dc:
            if (ega)
                pen_port(svga, c, addr);
            break;

        case 0x3c0:
            if (!ega)
                ret = svga->attraddr;
            break;
        case 0x3c1:
            if (!ega)
                ret = svga->attrregs[svga->attraddr & 0x1f];
            break;
        case 0x3c2:
            ret = input_status_0(svga);
            break;
        case 0x3c3:
            if (!ega) {
                ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
                xga_t     *xga = (xga_t *) svga->xga;

                ret = 0x01;
                if ((xga_active && xga && xga->on) || (ibm8514_active && dev && dev->on))
                    ret = 0x00;
            }
            break;
        case 0x3c4:
            if (!ega)
                ret = svga->seqaddr;
            break;
        case 0x3c5:
            if (!ega)
                ret = (svga->seqaddr <= 4) ? svga->seqregs[svga->seqaddr] : 0xff;
            break;
        case 0x3c6:
            if (!ega)
                ret = svga->dac_mask;
            break;
        case 0x3c7:
            if (!ega)
                ret = svga->dac_status;
            break;
        case 0x3c8:
            /* dac_addr is the entry being read or written. The DAC's one address register moves on as
               soon as a read index is written (it fetches that colour), so after one it reads as the
               entry after: the BIOSes' save state call (INT 10h, 1C01h) takes 1 off when 3C7h is 3. */
            if (!ega)
                ret = (svga->dac_addr + (svga->dac_status & 1)) & 0xff;
            break;
        case 0x3c9:
            if (ega)
                break;
            switch (svga->dac_pos) {
                case 0:
                    ret = svga->vgapal[svga->dac_addr & 0xff].r;
                    svga->dac_pos++;
                    break;
                case 1:
                    ret = svga->vgapal[svga->dac_addr & 0xff].g;
                    svga->dac_pos++;
                    break;
                default:
                    ret            = svga->vgapal[svga->dac_addr & 0xff].b;
                    svga->dac_addr = (svga->dac_addr + 1) & 0xff;
                    svga->dac_pos  = 0;
                    break;
            }
            break;
        case 0x3ca:
            if (!ega)
                ret = c->feature_ctl;
            break;
        case 0x3cc:
            if (!ega)
                ret = svga->miscout;
            break;
        case 0x3ce:
            if (!ega)
                ret = svga->gdcaddr;
            break;
        case 0x3cf:
            if (!ega)
                ret = (svga->gdcaddr <= 8) ? svga->gdcreg[svga->gdcaddr] : 0xff;
            break;
        default:
            break;
    }
    return ret;
}

/* ---------------------------------------------------------------------------
   Memory
   ------------------------------------------------------------------------- */

/* The offset in the window the map select decodes, or -1. */
static int32_t
window_offset(const svga_t *svga, uint32_t addr)
{
    uint32_t base = 0xa0000;
    uint32_t size = 0x8000;

    if (!(svga->miscout & 0x02) &&
        ((svga->ven_mem_enabled == NULL) || !svga->ven_mem_enabled(svga->ven_mem_enabled_priv)))
        return -1;
    switch (svga->gdcreg[0x06] & 0x0c) {
        case 0x00:
            size = 0x20000;
            break;
        case 0x04:
            size = 0x10000;
            break;
        case 0x08:
            base = 0xb0000;
            if (CORE(svga)->ext.win_b0_64k)
                size = 0x10000;
            break;
        default:
            base = 0xb8000;
            break;
    }
    if (CORE(svga)->ext.win_a0_128k) {
        base = 0xa0000;
        size = 0x20000;
    }
    return ((addr < base) || (addr >= (base + size))) ? -1 : (int32_t) (addr - base);
}

/* The window offset of a CPU address, or -1 when the map select (GR06 bits
   2-3) does not decode it or the RAM is off (Misc Output bit 1, or the
   card's own enable). An SVGA card's bank (svga->read_bank/write_bank, in
   CPU address units) is added in the A0000h maps, as the old core does. */
static int32_t
cpu_offset(svga_t *svga, uint32_t addr, int write)
{
    if (CORE(svga)->cpu_bank) {
        int32_t off = window_offset(svga, addr);

        return (off < 0) ? off : (int32_t) (off + CORE(svga)->cpu_bank(svga, addr - 0xa0000, write));
    }
    if (!(svga->miscout & 0x02) &&
        ((svga->ven_mem_enabled == NULL) || !svga->ven_mem_enabled(svga->ven_mem_enabled_priv)))
        return -1;
    switch (svga->gdcreg[0x06] & 0x0c) {
        case 0x00:
            if ((addr < 0xa0000) || (addr > 0xbffff))
                return -1;
            return (int32_t) (addr - 0xa0000 + (write ? svga->write_bank : svga->read_bank));
        case 0x04:
            if ((addr < 0xa0000) || (addr > 0xaffff))
                return -1;
            return (int32_t) (addr - 0xa0000 + (write ? svga->write_bank : svga->read_bank));
        case 0x08:
            if ((addr < 0xb0000) || (addr > 0xb7fff))
                return -1;
            return (int32_t) (addr - 0xb0000);
        default:
            if ((addr < 0xb8000) || (addr > 0xbffff))
                return -1;
            return (int32_t) (addr - 0xb8000);
    }
}

static inline uint8_t
rotate8(uint8_t v, int n)
{
    n &= 7;
    return (uint8_t) ((v >> n) | (v << (8 - n)));
}

static inline uint32_t
logic_op(uint32_t d, uint32_t l, int op)
{
    switch (op) {
        default:
        case 0:
            return d;
        case 1:
            return d & l;
        case 2:
            return d | l;
        case 3:
            return d ^ l;
    }
}

/* The plane offset of a CPU access in odd/even mode. A0 picks the map pair
   and is replaced by a higher-order bit (GR06 bit 1). The manuals do not say
   which (rules file 8.4, A8); it must be the bit the CRTC puts on MA0 in word
   mode (CR17 bit 5: MA13 or MA15), or text written by the CPU would not be
   where the CRTC reads it. So: on a 64 KB EGA (MA13) A14 moves down to bit 0;
   otherwise bit 0 is A16 in the 128 KB window and the page bit (Misc Output
   bit 5, "selects between two 64K pages ... in the Odd/Even modes" [E 13/96])
   in the smaller ones -- low page when the bit is 1, as the BIOS's modes
   (miscout 63h/67h/66h) need it. */
static uint32_t
oddeven_offset(svga_t *svga, uint32_t off)
{
    vgacore_t *c = CORE(svga);
    uint32_t   hi;

    if (c->ext.mem_org)
        return org_oddeven(svga, c, off);
    if (IS_EGA(c) && (plane_mask(svga) < 0x4000))
        return ((off & ~0x4001) | ((off >> 14) & 1)) & 0x3fff;
    if (!(svga->gdcreg[0x06] & 0x0c))
        hi = (off >> 16) & 1;
    else
        hi = !(svga->miscout & 0x20);
    return (off & ~1) | hi;
}

/* The plane offset in chain 4: A1-A0 pick the map, and their place in the
   offset is taken by A15-A14. In doubleword mode the CRTC puts MA12-MA13 on
   memory address bits 0-1 [V 65/458], so byte A shows at address counter
   A / 4 only if the CPU side moves the same bits down (rules file 8.4: the
   manuals name no CPU-side rule; this one follows from the CRTC's). */
static inline uint32_t
chain4_offset(svga_t *svga, uint32_t off)
{
    uint32_t p = (off & 0xfffc) | ((off >> 14) & 3);

    if (CORE(svga)->ext.mem_org)
        return org_chain4(CORE(svga), off);
    if ((CORE(svga)->flags & VGACORE_PACKED_C4) || CORE(svga)->ext.packed)
        return off >> 2;
    if (CORE(svga)->ext.c4_a16)
        return (off & 0xfffc) | ((off >> 16) & 3) | ((off >> 2) & ~0xffffu);

    /* More than IBM's 256 KB (an SVGA card's banks): every byte of the
       chain 4 space needs a place of its own. A16-A17 go into the two low
       offset bits the first 64 KB fills from A14-A15 (XORed, so the first
       64 KB stays IBM's), A18 and up above the 64 KB; crtc_maddr() reads
       the doubleword address counter the same way. IBM's 64 KB planes drop
       A16 and up (plane_mask). */
    if (big_mem(svga))
        p ^= ((off >> 16) & 3) | ((off >> 2) & ~0xffffu);
    return p;
}

/* IBM's own VGA with the 128 KB window selected. Measured on a PS/2 Model 30
   286 (doc: upstream 86Box #10017): there each plane is reached whole without
   extended memory too, and A16 takes A0's place only with it (SR04 bit 1) and
   GR06 bit 1 both set; else the window's upper half is its lower half again. */
static inline int
ibm_128k(const svga_t *svga)
{
    return svga->ibm_vga && !(svga->gdcreg[0x06] & 0x0c);
}

/* The plane offset of a CPU access outside chain 4: A0 is replaced when
   GR06 bit 1 (chain odd maps to even) is set -- the EGA's A0 multiplexer
   takes that bit, not the sequencer's -- and without extended memory
   (SR04 bit 1 clear) only the first 16 KB of each plane is reached. odd_even:
   A0 picks the planes. */
static inline uint32_t
cpu_plane_offset(svga_t *svga, uint32_t off, int odd_even)
{
    uint32_t poff;

    if (ibm_128k(svga) && !(svga->seqregs[4] & svga->gdcreg[0x06] & 0x02))
        return off & (odd_even ? 0xfffe : 0xffff);
    poff = (svga->gdcreg[0x06] & 0x02) ? oddeven_offset(svga, off) : off;

    if (CORE(svga)->ext.mem_org == VGACORE_ORG_IBM)
        poff &= 0xffff;
    else if ((CORE(svga)->ext.mem_org == VGACORE_ORG_V7) && !(svga->gdcreg[0x06] & 0x02))
        poff = (off & ((CORE(svga)->ext.org_v7 & VGACORE_V7_LIN128) ? 0x1ffff : 0xffff)) | ((off >> 2) & 0x30000);
    /* Western Digital's banks come after it: the Paradise OEM BIOSes size the
       memory with PR0A in this state, so A14 and A15 alone are dropped. */
    if (!(svga->seqregs[4] & 0x02))
        poff &= CORE(svga)->ext.mem_org ? ~0xc000u : 0x3fff;
    return poff;
}

/* Bit n of a 4-bit value as plane n's byte: 00h or FFh. */
static const uint32_t plane_fill[16] = {
    0x00000000, 0x000000ff, 0x0000ff00, 0x0000ffff, 0x00ff0000, 0x00ff00ff, 0x00ffff00, 0x00ffffff,
    0xff000000, 0xff0000ff, 0xff00ff00, 0xff00ffff, 0xffff0000, 0xffff00ff, 0xffffff00, 0xffffffff
};

static inline int
cpu_chain4(svga_t *svga, const vgacore_t *c)
{
    return !IS_EGA(c) && ((svga->seqregs[4] & 0x08) || c->ext.chain4);
}

/* GR01, GR03 and GR05's write mode as they count (ext.no_sr). */
static inline int
gr_sr_on(const svga_t *svga, const vgacore_t *c)
{
    return c->ext.no_sr ? 0 : (svga->gdcreg[0x01] & 0x0f);
}

static inline int
gr_c4_off(svga_t *svga, const vgacore_t *c)
{
    return (c->ext.no_sr > 1) && cpu_chain4(svga, c);
}

static inline int
gr_fn(svga_t *svga, const vgacore_t *c)
{
    return gr_c4_off(svga, c) ? 0 : (svga->gdcreg[0x03] & 0x1f);
}

static inline int
gr_wm(svga_t *svga, const vgacore_t *c)
{
    const int wm = svga->gdcreg[0x05] & 0x03;

    return ((wm & 2) && gr_c4_off(svga, c)) ? 0 : wm;
}

/* Nothing between the CPU and the memory: write mode 0, no set/reset,
   rotation, logic function or bit mask, all planes enabled. */
static inline int
plain_write(svga_t *svga, const vgacore_t *c)
{
    return !c->ext.expand && !c->ext.mem_map && !c->ext.card_write && ((svga->seqregs[2] & 0x0f) == 0x0f) &&
           !(gr_sr_on(svga, c) | gr_fn(svga, c) | gr_wm(svga, c)) && (svga->gdcreg[0x08] == 0xff);
}

static __attribute__((noinline)) void
mark_line(vgacore_t *c, vgacore_priv_t *p, uint32_t poff, uint8_t planes)
{
    const line_rec_t *r = line_rec(c);
    uint32_t          b = poff >> p->bucket_shift;

    for (int i = 0; i < r->ranges; i++) {
        if ((b >= r->lo[i]) && (b <= r->hi[i])) {
            p->line_skip = 0;
            return;
        }
    }
    if ((planes & 0x0c) && ((r->font >> (poff >> p->font_shift)) & 1))
        p->line_skip = 0;
}

/* The CPU writes at plane offset poff: the lines that show it must be drawn. */
static __attribute__((always_inline)) inline void
mark_write(vgacore_t *c, uint32_t poff, uint8_t planes)
{
    vgacore_priv_t *p = core_priv(c);

    p->bucket_gen[poff >> p->bucket_shift] = p->line_ctr;
    if (planes & 0x0c)
        p->font_gen[poff >> p->font_shift] = p->line_ctr;
    /* Memory the current line shows: it is drawn at its end, so the
       write shows in it. */
    if (p->line_skip && (((poff >> p->bucket_shift) - p->skip_lo) <= p->skip_span))
        mark_line(c, p, poff, planes);
}

static void
write_byte(svga_t *svga, uint32_t off, uint8_t val)
{
    vgacore_t     *c   = CORE(svga);
    const uint8_t *gr  = svga->gdcreg;
    uint8_t        planes = svga->seqregs[2] & 0x0f;
    uint32_t       poff;
    uint32_t       full;
    int            ega = IS_EGA(c);
    int            fn  = gr_fn(svga, c);
    int            op  = fn >> 3;
    int            rot = fn & 7;
    uint32_t       l   = svga->latch.d[0];
    uint32_t       m   = gr[0x08] * 0x01010101u;
    uint32_t       w;
    uint32_t       d;
    uint32_t       old;

    if (cpu_chain4(svga, c) && plain_write(svga, c)) {
        poff = chain4_offset(svga, off) & plane_mask(svga);
        mark_write(c, poff, 1 << (off & 3));
        svga->vram[(poff << 2) | (off & 3)] = val;
        return;
    }
    if (cpu_chain4(svga, c)) {
        /* Chain 4: A0-A1 select the plane. */
        if (!c->ext.expand)
            planes &= 1 << (off & 3);
        poff = chain4_offset(svga, off);
    } else if (!(svga->seqregs[4] & 0x04)) {
        /* Odd/even: A0 selects planes 0/2 or 1/3. */
        planes &= (off & 1) ? 0x0a : 0x05;
        poff = cpu_plane_offset(svga, off, 1);
    } else
        poff = cpu_plane_offset(svga, off, 0);
    if (ega && ((poff & 0xffff) > plane_mask(svga)))
        return; /* past the fitted memory: nothing there (see read_byte) */
    full = poff;
    poff &= plane_mask(svga);
    if (!planes)
        return;
    mark_write(c, poff, planes);
    if (c->ext.card_write) {
        c->mem_write(svga, off, poff, planes, val);
        return;
    }

    /* The four planes at once, a byte each. */
    switch (gr_wm(svga, c)) {
        default:
        case 0:
            w = plane_fill[gr_sr_on(svga, c)];
            d = (plane_fill[gr[0x00] & 0x0f] & w) | ((rotate8(val, rot) * 0x01010101u) & ~w);
            d = logic_op(d, l, op);
            break;
        case 1:
            d = l;
            break;
        case 2:
            d = logic_op(plane_fill[val & 0x0f], l, op);
            break;
        case 3:
            if (ega)
                d = rotate8(val, rot) * 0x01010101u;
            else {
                m &= rotate8(val, rot) * 0x01010101u;
                d = plane_fill[gr[0x00] & 0x0f];
            }
            d = logic_op(d, l, op);
            break;
    }
    d = (d & m) | (l & ~m);
    if (c->ext.expand) {
        /* Bit 3 is the first pixel. */
        for (int i = 0; i < 4; i++) {
            d &= ~(0xffu << (i << 3));
            d |= (uint32_t) ((val & (8 >> i)) ? c->ext.expand_fg : c->ext.expand_bg) << (i << 3);
        }
    }
    if (c->ext.mem_map) {
        for (int i = 0; i < 4; i++) {
            uint32_t a = c->ext.mem_map((full << 2) | i, svga);

            if ((planes & (1 << i)) && (a < svga->vram_max)) {
                mark_write(c, a >> 2, planes);
                svga->vram[a] = d >> (i << 3);
            }
        }
        return;
    }
    w   = plane_fill[planes];
    old = vram_planes(svga, poff);
    d   = (d & w) | (old & ~w);
    memcpy(&svga->vram[poff << 2], &d, 4);
}

static uint8_t
read_byte(svga_t *svga, uint32_t off)
{
    vgacore_t *c   = CORE(svga);
    int        ega = IS_EGA(c);
    uint32_t   poff;
    int        plane;

    if (!ega && ((svga->seqregs[4] & 0x08) || c->ext.chain4)) {
        plane = off & 3;
        poff  = chain4_offset(svga, off);
    } else if (svga->gdcreg[0x05] & 0x10) {
        /* Odd/even read: A0 picks the plane of the pair GR04 bit 1 names. */
        plane = (svga->gdcreg[0x04] & 2) | (off & 1);
        poff  = cpu_plane_offset(svga, off, 1);
    } else {
        plane = svga->gdcreg[0x04] & 3;
        poff  = cpu_plane_offset(svga, off, 0);
    }
    if (ega && ((poff & 0xffff) > plane_mask(svga))) {
        /* EGA: a plane address (16 bits) past the fitted memory (64 KB:
           16 KB a plane) is on the absent memory expansion card, not the
           base memory again: writes go nowhere and reads float. IBM's BIOS
           sizes the memory by this (C000:068F writes AA55h every 16 KB of a
           plane and stops where it does not read back); with the memory
           wrapping round it found every size to be 256 KB and then failed
           its own RAM test. */
        svga->latch.d[0] = 0xffffffff;
    } else if (c->ext.mem_map) {
        for (int i = 0; i < 4; i++) {
            uint32_t a = c->ext.mem_map((poff << 2) | i, svga);

            svga->latch.b[i] = (a < svga->vram_max) ? svga->vram[a] : 0xff;
        }
    } else
        svga->latch.d[0] = vram_planes(svga, poff & plane_mask(svga));
    if (c->mem_read)
        c->mem_read(svga, poff & plane_mask(svga));

    if ((svga->gdcreg[0x05] & 0x08) && !gr_c4_off(svga, c)) {
        /* Read mode 1: colour compare. */
        uint8_t diff = 0;

        for (int i = 0; i < 4; i++) {
            if (!(svga->gdcreg[0x07] & (1 << i)))
                continue;
            diff |= svga->latch.b[i] ^ ((svga->gdcreg[0x02] & (1 << i)) ? 0xff : 0x00);
        }
        return ~diff;
    }
    return svga->latch.b[plane];
}

/* ---- The short cuts: most accesses need little of the above. cpu_path()
   works out once what they need, for the registers as they are. ---- */

enum {
    PATH_SLOW = 0, /* write_byte() and read_byte() */
    PATH_C4,       /* chain 4, IBM's 256 KB */
    PATH_C4X,      /* ... more memory (chain4_offset()) */
    PATH_C4P,      /* ... packed (VGACORE_PACKED_C4) */
    PATH_C4O,      /* ... an organization of the card's (ext.mem_org, ext.c4_a16) */
    PATH_PLANAR,   /* every address a byte in each plane */
    PATH_PLANAR_O, /* ... with ext.mem_org */
    PATH_ODDEVEN   /* A0 the plane pair's */
};

enum {
    DATA_CPU = 0, /* the CPU's byte as it is */
    DATA_FULL     /* the write modes and what goes with them */
};

static void
path_build(svga_t *svga, vgacore_t *c, uint64_t gr64, uint64_t sr64)
{
    vgacore_path_t *t   = &c->path;
    const uint8_t  *gr  = svga->gdcreg;
    int             ega = IS_EGA(c);
    int             on  = (svga->miscout & 0x02) || ((svga->ven_mem_enabled != NULL) && svga->ven_mem_enabled(svga->ven_mem_enabled_priv));

    t->gr       = gr64;
    t->sr       = sr64;
    t->vram_max = svga->vram_max;
    /* With the memory off in Misc Output the card's own enable is asked every time. */
    if (!(svga->miscout & 0x02))
        t->vram_max = 0;

    switch (gr[0x06] & 0x0c) {
        case 0x00:
            t->base = 0xa0000;
            t->size = 0x20000;
            break;
        case 0x04:
            t->base = 0xa0000;
            t->size = 0x10000;
            break;
        case 0x08:
            t->base = 0xb0000;
            t->size = c->ext.win_b0_64k ? 0x10000 : 0x8000;
            break;
        default:
            t->base = 0xb8000;
            t->size = 0x8000;
            break;
    }
    if (c->ext.win_a0_128k) {
        t->base = 0xa0000;
        t->size = 0x20000;
    }
    if (!on)
        t->size = 0;
    t->banked = !(gr[0x06] & 0x08) && !c->cpu_bank;
    t->pmask  = plane_mask(svga);
    /* A bank past the memory the card has reaches no memory: writes are lost
       and reads give FFh, as in the old core: svga_write_common() and
       svga_read_common() take the byte address (the offset, times four
       outside chain 4) through decode_mask and drop it at or above vram_max.
       So a card whose decode_mask is its memory (the C&T 65550/65554: their
       BIOSes size the memory by it wrapping) still wraps. The ELSA Winner
       2000AVI/3D's BIOS sizes its memory with CR6A 7Fh, 5Fh, 3Fh and a walking
       bit at A000:0 (C000:0C95); with the banks wrapping it found 8 MB on a
       4 MB card. Bank 0 keeps the plane mask, as before: IBM's 128 KB map
       reaches 64 KB planes. The cards' own memory organizations (ext.mem_org,
       ext.mem_map) map the offset themselves. */
    t->oshift = cpu_chain4(svga, c) ? 0 : 2;
    t->olimit = (ega || c->ext.mem_org || c->ext.mem_map) ? UINT32_MAX : svga->vram_max;
    if ((t->olimit != UINT32_MAX) && c->ext.vram_limit && (c->ext.vram_limit < t->olimit))
        t->olimit = c->ext.vram_limit;
    t->planes = plane_fill[svga->seqregs[2] & 0x0f];
    t->keep   = gr[0x08] * 0x01010101u;
    t->sr_on  = plane_fill[gr_sr_on(svga, c)];
    t->sr_val = plane_fill[gr[0x00] & 0x0f];
    t->wm     = gr_wm(svga, c);
    t->fn     = gr_fn(svga, c);

    /* The address side. */
    t->raddr = PATH_SLOW;
    if (ega || c->ext.mem_map || (ibm_128k(svga) && !cpu_chain4(svga, c) && !(svga->seqregs[4] & 0x02))) {
        /* as write_byte() and read_byte() */
    } else if (cpu_chain4(svga, c))
        t->raddr = c->ext.mem_org ? PATH_C4O : (((c->flags & VGACORE_PACKED_C4) || c->ext.packed) ? PATH_C4P : (c->ext.c4_a16 ? PATH_C4O : (big_mem(svga) ? PATH_C4X : PATH_C4)));
    else if (!(gr[0x06] & 0x02)) {
        t->raddr = c->ext.mem_org ? PATH_PLANAR_O : PATH_PLANAR;
        if (!(svga->seqregs[4] & 0x02) && !c->ext.mem_org)
            t->pmask &= 0x3fff;
    } else if (!c->ext.mem_org && (svga->seqregs[4] & 0x02)) {
        t->raddr = PATH_ODDEVEN;
        t->page  = (gr[0x06] & 0x0c) ? !(svga->miscout & 0x20) : 2; /* 2: A16 */
    }
    t->addr = t->raddr;
    /* Writes go by SR04 bit 2, reads by GR05 bit 4: the same on both sides in
       the modes there are. */
    if (t->addr >= PATH_PLANAR) {
        if ((svga->seqregs[4] & 0x04) ? (t->addr == PATH_ODDEVEN) : (t->addr != PATH_ODDEVEN))
            t->addr = PATH_SLOW;
        if ((gr[0x05] & 0x10) ? (t->raddr != PATH_ODDEVEN) : (t->raddr == PATH_ODDEVEN))
            t->raddr = PATH_SLOW;
    } else if (t->addr && ((svga->seqregs[2] & 0x0f) != 0x0f))
        t->addr = PATH_SLOW;
    if (c->ext.expand || c->ext.card_write)
        t->addr = PATH_SLOW;
    if (c->mem_read || ((gr[0x05] & 0x08) && !gr_c4_off(svga, c)))
        t->raddr = PATH_SLOW;

    /* The data side. */
    t->data = ((t->sr_on ? 1 : 0) | t->fn | t->wm | (gr[0x08] ^ 0xff)) ? DATA_FULL : DATA_CPU;
    if (t->data && (t->addr < PATH_PLANAR))
        t->addr = PATH_SLOW;
    if (c->ext.direct) {
        t->addr = t->raddr = PATH_C4P;
        t->data = DATA_CPU;
    }
}

static inline const vgacore_path_t *
cpu_path(svga_t *svga, vgacore_t *c)
{
    const vgacore_path_t *t = &c->path;
    uint64_t              gr;
    uint32_t              sr;
    uint64_t              k;

    memcpy(&gr, &svga->gdcreg[0], 8);
    memcpy(&sr, &svga->seqregs[2], 4);
    k = ((uint64_t) sr << 32) | ((uint32_t) svga->gdcreg[8] << 8) | svga->miscout;
    if (__builtin_expect((t->gr != gr) || (t->sr != k) || (t->vram_max != svga->vram_max), 0))
        path_build(svga, c, gr, k);
    return t;
}

void
vgacore_path_changed(svga_t *svga)
{
    if (CORE(svga))
        CORE(svga)->path.vram_max = 0;
}

/* The plane address of an access at window offset off (banks and all). */
static __attribute__((always_inline)) inline uint32_t
path_poff(svga_t *svga, const vgacore_path_t *t, int kind, uint32_t off)
{
    switch (kind) {
        case PATH_C4:
            return ((off & 0xfffc) | ((off >> 14) & 3)) & t->pmask;
        case PATH_C4X:
            return (((off & 0xfffc) | ((off >> 14) & 3)) ^ (((off >> 16) & 3) | ((off >> 2) & ~0xffffu))) & t->pmask;
        case PATH_C4P:
            return (off >> 2) & t->pmask;
        case PATH_C4O:
            return chain4_offset(svga, off) & t->pmask;
        case PATH_PLANAR:
            return off & t->pmask;
        case PATH_ODDEVEN:
            return ((off & ~1u) | ((t->page == 2) ? ((off >> 16) & 1) : t->page)) & t->pmask;
        default:
            return cpu_plane_offset(svga, off, 0) & t->pmask; /* PATH_PLANAR_O: ext.mem_org, never IBM's own */
    }
}

/* What the planes get for CPU byte val, as write_byte(). */
static inline uint32_t
path_data(const svga_t *svga, const vgacore_path_t *t, uint8_t val)
{
    uint32_t       l   = svga->latch.d[0];
    uint32_t       m   = t->keep;
    int            op  = t->fn >> 3;
    int            rot = t->fn & 7;
    uint32_t       d;

    switch (t->wm) {
        default:
        case 0:
            d = logic_op((t->sr_val & t->sr_on) | ((rotate8(val, rot) * 0x01010101u) & ~t->sr_on), l, op);
            break;
        case 1:
            d = l;
            break;
        case 2:
            d = logic_op(plane_fill[val & 0x0f], l, op);
            break;
        case 3:
            m &= rotate8(val, rot) * 0x01010101u;
            d = logic_op(t->sr_val, l, op);
            break;
    }
    return (d & m) | (l & ~m);
}

static inline void
path_store(svga_t *svga, uint32_t poff, uint32_t d, uint32_t planes)
{
    uint8_t *v = &svga->vram[poff << 2];

    if (planes != 0xffffffff)
        d = (d & planes) | (vram_planes(svga, poff) & ~planes);
    memcpy(v, &d, 4);
}

/* An access at window offset off, banks and all, that the first lines of
   write_b() and write_w() left. */
static __attribute__((noinline)) void
write_off(svga_t *svga, uint32_t off, uint8_t val)
{
    vgacore_t            *c = CORE(svga);
    const vgacore_path_t *t = cpu_path(svga, c);
    uint32_t              poff;
    uint32_t              planes;

    if (!t->addr) {
        write_byte(svga, off, val);
        return;
    }
    poff = path_poff(svga, t, t->addr, off);
    if (t->addr < PATH_PLANAR) {
        mark_write(c, poff, 1 << (off & 3));
        svga->vram[(poff << 2) | (off & 3)] = val;
        return;
    }
    planes = t->planes;
    if (t->addr == PATH_ODDEVEN)
        planes &= (off & 1) ? 0xff00ff00 : 0x00ff00ff;
    if (!planes)
        return;
    mark_write(c, poff, (planes >> 16) ? 0x0c : 0x03);
    path_store(svga, poff, (t->data == DATA_CPU) ? (val * 0x01010101u) : path_data(svga, t, val), planes);
}

/* Logged once a card: an access through a bank past the memory, which the
   core drops (path_build()'s olimit). */
static __attribute__((noinline, cold)) void
bank_past(svga_t *svga, uint32_t bank, uint32_t off, int write)
{
    vgacore_t *c = CORE(svga);

    if (!c->past_logged) {
        c->past_logged = 1;
        pclog("VGA core: %s through bank %06X at offset %06X, past the %u KB: %s\n", write ? "a write" : "a read", bank, off,
              svga->vram_max >> 10, write ? "lost" : "FFh");
    }
}

/* A bank (not 0) and an offset past the memory (path_build()'s olimit). */
static __attribute__((always_inline)) inline int
past_mem(const svga_t *svga, const vgacore_path_t *t, uint32_t bank, uint32_t off)
{
    return bank && (((off << t->oshift) & svga->decode_mask) >= t->olimit);
}

static __attribute__((always_inline)) inline void
write_b(svga_t *svga, uint32_t addr, uint8_t val)
{
    vgacore_t            *c = CORE(svga);
    const vgacore_path_t *t = cpu_path(svga, c);
    uint32_t              off = addr - t->base;
    uint32_t              bank;
    uint32_t              poff;

    if (off >= t->size)
        return;
    bank = t->banked ? svga->write_bank : (c->cpu_bank ? (uint32_t) c->cpu_bank(svga, addr - 0xa0000, 1) : 0);
    off += bank;
    if ((int32_t) off < 0)
        return;
    if (past_mem(svga, t, bank, off)) {
        bank_past(svga, bank, off, 1);
        return;
    }

    /* The commonest. */
    if (t->addr && (t->addr < PATH_PLANAR)) {
        poff = path_poff(svga, t, t->addr, off);
        mark_write(c, poff, 1 << (off & 3));
        svga->vram[(poff << 2) | (off & 3)] = val;
    } else if ((t->addr == PATH_PLANAR) && (t->data == DATA_CPU) && t->planes) {
        poff = off & t->pmask;
        mark_write(c, poff, (t->planes >> 16) ? 0x0c : 0x03);
        path_store(svga, poff, val * 0x01010101u, t->planes);
    } else
        write_off(svga, off, val);
}

static __attribute__((noinline)) void
write_2b(svga_t *svga, uint32_t addr, uint16_t val)
{
    write_b(svga, addr, val & 0xff);
    write_b(svga, addr + 1, val >> 8);
}

/* A word at an even offset. */
static __attribute__((noinline)) void
write_off_w(svga_t *svga, uint32_t off, uint16_t val)
{
    vgacore_t            *c = CORE(svga);
    const vgacore_path_t *t = cpu_path(svga, c);
    uint32_t              poff;

    if (!t->addr) {
        write_byte(svga, off, val & 0xff);
        write_byte(svga, off + 1, val >> 8);
        return;
    }
    poff = path_poff(svga, t, t->addr, off);
    if (t->addr < PATH_PLANAR) {
        /* Both bytes are in one group of four. */
        mark_write(c, poff, 3 << (off & 2));
        memcpy(&svga->vram[(poff << 2) | (off & 3)], &val, 2);
        return;
    }
    if (!t->planes)
        return;
    mark_write(c, poff, (t->planes >> 16) ? 0x0c : 0x03);
    if (t->addr == PATH_ODDEVEN) {
        uint32_t lo = (t->data == DATA_CPU) ? ((val & 0xff) * 0x01010101u) : path_data(svga, t, val & 0xff);
        uint32_t hi = (t->data == DATA_CPU) ? ((val >> 8) * 0x01010101u) : path_data(svga, t, val >> 8);

        path_store(svga, poff, (lo & 0x00ff00ff) | (hi & 0xff00ff00), t->planes);
        return;
    }
    /* Planar: two addresses together, an even one and the next: one block of mark_write(). */
    if (t->data == DATA_CPU) {
        path_store(svga, poff, (val & 0xff) * 0x01010101u, t->planes);
        path_store(svga, poff + 1, (val >> 8) * 0x01010101u, t->planes);
    } else {
        path_store(svga, poff, path_data(svga, t, val & 0xff), t->planes);
        path_store(svga, poff + 1, path_data(svga, t, val >> 8), t->planes);
    }
}

static __attribute__((always_inline)) inline void
write_w(svga_t *svga, uint32_t addr, uint16_t val)
{
    vgacore_t            *c   = CORE(svga);
    const vgacore_path_t *t   = cpu_path(svga, c);
    uint32_t              off = addr - t->base;
    uint32_t              bank;
    uint32_t              poff;

    if ((addr & 1) || (c->cpu_bank && !t->addr)) {
        write_2b(svga, addr, val);
        return;
    }
    if (off >= t->size)
        return;
    bank = t->banked ? svga->write_bank : (c->cpu_bank ? (uint32_t) c->cpu_bank(svga, addr - 0xa0000, 1) : 0);
    off += bank;
    /* Past the memory (path_build()'s olimit): byte by byte. */
    if (((int32_t) off < 0) || (off & 1) || past_mem(svga, t, bank, off)) {
        write_2b(svga, addr, val);
        return;
    }

    if (t->addr && (t->addr < PATH_PLANAR)) {
        poff = path_poff(svga, t, t->addr, off);
        mark_write(c, poff, 3 << (off & 2));
        memcpy(&svga->vram[(poff << 2) | (off & 3)], &val, 2);
    } else if ((t->addr == PATH_PLANAR) && (t->data == DATA_CPU) && (t->planes == 0xffffffff)) {
        uint64_t d = ((uint64_t) ((val >> 8) * 0x01010101u) << 32) | ((val & 0xff) * 0x01010101u);

        poff = off & t->pmask;
        mark_write(c, poff, 0x0f);
        memcpy(&svga->vram[poff << 2], &d, 8);
    } else
        write_off_w(svga, off, val);
}

/* The same for a read. */
static __attribute__((always_inline)) inline uint8_t
read_off(svga_t *svga, const vgacore_path_t *t, uint32_t off)
{
    if (!t->raddr)
        return read_byte(svga, off);

    svga->latch.d[0] = vram_planes(svga, path_poff(svga, t, t->raddr, off));
    if (t->raddr < PATH_PLANAR)
        return svga->latch.b[off & 3];
    if (t->raddr == PATH_ODDEVEN)
        return svga->latch.b[(svga->gdcreg[0x04] & 2) | (off & 1)];
    return svga->latch.b[svga->gdcreg[0x04] & 3];
}

static inline uint8_t
read_b(svga_t *svga, uint32_t addr)
{
    vgacore_t            *c   = CORE(svga);
    const vgacore_path_t *t   = cpu_path(svga, c);
    uint32_t              off = addr - t->base;
    uint32_t              bank;

    if (off >= t->size)
        return 0xff;
    bank = t->banked ? svga->read_bank : (c->cpu_bank ? (uint32_t) c->cpu_bank(svga, addr - 0xa0000, 0) : 0);
    off += bank;
    if ((int32_t) off < 0)
        return 0xff;
    if (past_mem(svga, t, bank, off)) {
        bank_past(svga, bank, off, 0);
        svga->latch.d[0] = 0xffffffff;
        return 0xff;
    }
    return read_off(svga, t, off);
}

static __attribute__((noinline)) uint16_t
read_2b(svga_t *svga, uint32_t addr)
{
    uint16_t ret = read_b(svga, addr);

    return ret | (read_b(svga, addr + 1) << 8);
}

static inline uint16_t
read_w(svga_t *svga, uint32_t addr)
{
    vgacore_t            *c   = CORE(svga);
    const vgacore_path_t *t   = cpu_path(svga, c);
    uint32_t              off = addr - t->base;
    uint32_t              pl;

    /* Both bytes from one address: chain 4 and odd/even. */
    if (!(addr & 1) && (off < t->size) && t->raddr && ((t->raddr < PATH_PLANAR) || (t->raddr == PATH_ODDEVEN))) {
        const uint32_t bank = t->banked ? svga->read_bank : (c->cpu_bank ? (uint32_t) c->cpu_bank(svga, addr - 0xa0000, 0) : 0);

        off += bank;
        if (!(off & 1) && ((int32_t) off >= 0) && !past_mem(svga, t, bank, off)) {
            pl               = vram_planes(svga, path_poff(svga, t, t->raddr, off));
            svga->latch.d[0] = pl;
            return pl >> (((t->raddr == PATH_ODDEVEN) ? (svga->gdcreg[0x04] & 2) : (off & 2)) << 3);
        }
    }
    return read_2b(svga, addr);
}

/* A doubleword at an offset that is a multiple of four, if nothing has to be done to it:
   0 if something has. */
static __attribute__((always_inline)) inline int
store_l(svga_t *svga, vgacore_t *c, const vgacore_path_t *t, uint32_t off, uint32_t val)
{
    uint32_t poff;

    if (t->addr && (t->addr < PATH_PLANAR)) {
        poff = path_poff(svga, t, t->addr, off);
        mark_write(c, poff, 0x0f);
        memcpy(&svga->vram[poff << 2], &val, 4);
        return 1;
    }
    if ((t->addr == PATH_PLANAR) && (t->data == DATA_CPU) && (t->planes == 0xffffffff)) {
        uint32_t d[4] = { (val & 0xff) * 0x01010101u, ((val >> 8) & 0xff) * 0x01010101u,
                          ((val >> 16) & 0xff) * 0x01010101u, (val >> 24) * 0x01010101u };

        poff = off & t->pmask;
        mark_write(c, poff, 0x0f);
        memcpy(&svga->vram[poff << 2], d, 16);
        return 1;
    }
    return 0;
}

static __attribute__((always_inline)) inline void
write_l(svga_t *svga, uint32_t addr, uint32_t val)
{
    vgacore_t            *c   = CORE(svga);
    const vgacore_path_t *t   = cpu_path(svga, c);
    uint32_t              off = addr - t->base;

    if (!(addr & 3) && t->addr && (off < t->size)) {
        const uint32_t bank = t->banked ? svga->write_bank : (c->cpu_bank ? (uint32_t) c->cpu_bank(svga, addr - 0xa0000, 1) : 0);

        off += bank;
        if (((int32_t) off >= 0) && !(off & 3) && !past_mem(svga, t, bank, off) && store_l(svga, c, t, off, val))
            return;
    }
    write_w(svga, addr, val & 0xffff);
    write_w(svga, addr + 2, val >> 16);
}

static inline uint32_t
read_l(svga_t *svga, uint32_t addr)
{
    vgacore_t            *c   = CORE(svga);
    const vgacore_path_t *t   = cpu_path(svga, c);
    uint32_t              off = addr - t->base;
    uint32_t              ret;

    if (!(addr & 3) && (off < t->size) && t->raddr && (t->raddr < PATH_PLANAR)) {
        const uint32_t bank = t->banked ? svga->read_bank : (c->cpu_bank ? (uint32_t) c->cpu_bank(svga, addr - 0xa0000, 0) : 0);

        off += bank;
        if (((int32_t) off >= 0) && !(off & 3) && !past_mem(svga, t, bank, off))
            return svga->latch.d[0] = vram_planes(svga, path_poff(svga, t, t->raddr, off));
    }
    ret = read_w(svga, addr);
    return ret | ((uint32_t) read_w(svga, addr + 2) << 16);
}

/* An XGA attached to this VGA watches its memory cycles (the XGA's memory
   size test, xga_write_test()/xga_read_test(): the old core's svga_write/read
   call them). Set by the XGA, so a core without one links nothing of it. */
void (*vgacore_xga_write_test)(uint32_t addr, uint8_t val, void *priv) = NULL;
uint8_t (*vgacore_xga_read_test)(uint32_t addr, void *priv)            = NULL;

#define XGA_WTEST(svga, a, v)                                     \
    do {                                                          \
        if (vgacore_xga_write_test && (svga)->xga)                \
            vgacore_xga_write_test((a), (uint8_t) (v), (svga));   \
    } while (0)
#define XGA_RTEST(svga, a)                                        \
    do {                                                          \
        if (vgacore_xga_read_test && (svga)->xga)                 \
            (void) vgacore_xga_read_test((a), (svga));            \
    } while (0)

void
vgacore_restore_mapping(svga_t *svga)
{
    mem_mapping_set_handler(&svga->mapping, vgacore_read, vgacore_readw, vgacore_readl,
                            vgacore_write, vgacore_writew, vgacore_writel);
    mem_mapping_set_p(&svga->mapping, svga);
}

void
vgacore_write(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->write_b;
    XGA_WTEST(svga, addr, val);
    write_b(svga, addr, val);
}

void
vgacore_writew(uint32_t addr, uint16_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->write_w;
    XGA_WTEST(svga, addr, val);
    XGA_WTEST(svga, addr + 1, val >> 8);
    write_w(svga, addr, val);
}

void
vgacore_writel(uint32_t addr, uint32_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->write_l;
    XGA_WTEST(svga, addr, val);
    XGA_WTEST(svga, addr + 1, val >> 8);
    XGA_WTEST(svga, addr + 2, val >> 16);
    XGA_WTEST(svga, addr + 3, val >> 24);
    write_l(svga, addr, val);
}

/* The writes a place in memory can be worked out for from the offset alone:
   chain 4, packed or IBM's, with all planes on, and planar with one plane,
   all with the CPU's byte as it is. The rest stays with write_b() and the
   others: more than one plane or none, odd/even, the write modes, set/reset,
   rotation, logic functions and bit masks, the cards' own memory
   organizations and banks (cpu_bank), a bank past the memory, and addresses
   that wrap in the window. */
void
vgacore_window_set(const mem_mapping_t *map)
{
    svga_t               *svga   = (svga_t *) map->priv;
    const video_timing_t *timing = video_timing_get(&svga->timing);
    vgacore_t            *c      = CORE(svga);
    vgacore_priv_t       *p;
    const vgacore_path_t *t;
    uint32_t              bank;
    uint32_t              base;
    uint32_t              first;
    uint32_t              last;
    uint32_t              spread = 0;
    uint32_t              turn   = 0;
    uint8_t               planes = 0x0f;

    if (!c || (map->write_w != vgacore_writew) || (map->write_l != vgacore_writel) || (vgacore_xga_write_test && svga->xga))
        return;
    p = core_priv(c);
    t = cpu_path(svga, c);
    if (!p || !t->vram_max || !t->addr || (t->data != DATA_CPU) || (t->base != 0xa0000) || (t->size < 0x10000) || c->cpu_bank)
        return;

    bank = t->banked ? svga->write_bank : 0;
    /* Whole dwords in one block of mark_write(), and no wrap at the bank. */
    if ((bank & 3) || (bank >> 28) || (p->bucket_shift < 2) || past_mem(svga, t, bank, bank) || past_mem(svga, t, bank, bank + 0xffff))
        return;

    switch (t->addr) {
        case PATH_C4P:
            first = bank >> 2;
            last  = (bank + 0xffff) >> 2;
            base  = bank;
            break;
        case PATH_C4:
        case PATH_C4X:
            /* Offset bits 16-17 change what 14-15 become (chain4_offset()). */
            if ((bank & 0xffff) || ((t->addr == PATH_C4X) && (bank & 0x30000)))
                return;
            first  = (t->addr == PATH_C4X) ? (bank >> 2) : 0;
            last   = first + 0xffff;
            base   = first << 2;
            spread = ~3u;
            turn   = 0x0c;
            break;
        case PATH_PLANAR:
            planes = svga->seqregs[2] & 0x0f;
            if (!planes || (planes & (planes - 1)))
                return;
            first  = bank;
            last   = bank + 0xffff;
            base   = (bank << 2) + __builtin_ctz(planes);
            spread = ~0u;
            break;
        default:
            return;
    }
    if ((first & ~t->pmask) || (last & ~t->pmask) || (((last << 2) | 3) >= svga->vram_max))
        return;

    /* What mark_write() does beside the block itself, once for all of them:
       the line being skipped is drawn, and the character maps may change. */
    p->line_skip = 0;
    if (planes & 0x0c) {
        for (uint32_t b = first >> p->font_shift; b <= (last >> p->font_shift); b++)
            p->font_gen[b] = p->line_ctr;
    }

    vga_window.vram      = svga->vram;
    vga_window.marks     = p->bucket_gen;
    vga_window.mark      = p->line_ctr;
    vga_window.shift     = p->bucket_shift + 2;
    vga_window.base      = base;
    vga_window.spread    = spread;
    vga_window.turn      = turn;
    vga_window.charge[0] = timing->write_b;
    vga_window.charge[1] = timing->write_w;
    vga_window.charge[2] = timing->write_l;
    vga_window.len       = 0x10000;
}

uint8_t
vgacore_read(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_b;
    XGA_RTEST(svga, addr);
    return read_b(svga, addr);
}

uint16_t
vgacore_readw(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_w;
    XGA_RTEST(svga, addr);
    XGA_RTEST(svga, addr + 1);
    return read_w(svga, addr);
}

uint32_t
vgacore_readl(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_l;
    XGA_RTEST(svga, addr);
    XGA_RTEST(svga, addr + 1);
    XGA_RTEST(svga, addr + 2);
    XGA_RTEST(svga, addr + 3);
    return read_l(svga, addr);
}

void
vgacore_take_cycles(int n)
{
    cycles -= n;
}

uint32_t
vgacore_chain4_addr(svga_t *svga, uint32_t off)
{
    return ((chain4_offset(svga, off) & plane_mask(svga)) << 2) | (off & 3);
}

uint32_t
vgacore_org_addr(svga_t *svga, uint32_t a)
{
    const vgacore_t *c = CORE(svga);

    return ((org_maddr(svga, c->ext.mem_org, a >> 2) & plane_mask(svga)) << 2) | (a & 3);
}

int32_t
vgacore_cpu_offset(svga_t *svga, uint32_t addr, int write)
{
    return cpu_offset(svga, addr, write);
}

void
vgacore_write_at(svga_t *svga, uint32_t off, uint8_t val)
{
    write_off(svga, off, val);
}

void
vgacore_writew_at(svga_t *svga, uint32_t off, uint16_t val)
{
    if (off & 1) {
        write_off(svga, off, val & 0xff);
        write_off(svga, off + 1, val >> 8);
    } else
        write_off_w(svga, off, val);
}

void
vgacore_writel_at(svga_t *svga, uint32_t off, uint32_t val)
{
    vgacore_t *c = CORE(svga);

    if (!(off & 3) && store_l(svga, c, cpu_path(svga, c), off, val))
        return;
    vgacore_writew_at(svga, off, val & 0xffff);
    vgacore_writew_at(svga, off + 2, val >> 16);
}

uint8_t
vgacore_read_at(svga_t *svga, uint32_t off)
{
    return read_off(svga, cpu_path(svga, CORE(svga)), off);
}

uint16_t
vgacore_readw_at(svga_t *svga, uint32_t off)
{
    const vgacore_path_t *t = cpu_path(svga, CORE(svga));
    uint16_t              ret;

    if (!(off & 1) && t->raddr && (t->raddr < PATH_PLANAR))
        return (svga->latch.d[0] = vram_planes(svga, path_poff(svga, t, t->raddr, off))) >> ((off & 2) << 3);
    ret = read_off(svga, t, off);
    return ret | (read_off(svga, t, off + 1) << 8);
}

uint32_t
vgacore_readl_at(svga_t *svga, uint32_t off)
{
    const vgacore_path_t *t = cpu_path(svga, CORE(svga));

    if (!(off & 3) && t->raddr && (t->raddr < PATH_PLANAR))
        return svga->latch.d[0] = vram_planes(svga, path_poff(svga, t, t->raddr, off));
    return read_byte(svga, off) | (read_byte(svga, off + 1) << 8) | (read_byte(svga, off + 2) << 16) |
           ((uint32_t) read_byte(svga, off + 3) << 24);
}

void
vgacore_mark(svga_t *svga, uint32_t a)
{
    mark_write(CORE(svga), (a >> 2) & ((svga->vram_max >> 2) - 1), 0x0f);
}

/* ---------------------------------------------------------------------------
   Init
   ------------------------------------------------------------------------- */

void
vgacore_reset(svga_t *svga)
{
    vgacore_t *c = CORE(svga);

    memset(svga->crtc, 0, sizeof(svga->crtc));
    memset(svga->seqregs, 0, sizeof(svga->seqregs));
    memset(svga->gdcreg, 0, sizeof(svga->gdcreg));
    memset(svga->attrregs, 0, sizeof(svga->attrregs));
    svga->miscout  = 0;
    svga->attrff   = 0;
    svga->attraddr = 0;
    svga->dac_mask = 0xff;
    svga->chain4   = 0;
    c->retrace_irq = 0;
    c->vc          = 0;
    c->row_scan    = 0;
    c->ma_row      = 0;
    c->start_latch = 0;
    c->cursor_blink_on = 1;
    c->attr_blink_on   = 1;
    irq_update(svga);
    update_mapping(svga);
    vgacore_recalctimings(svga);
}

void
vgacore_init(svga_t *svga, uint32_t flags)
{
    vgacore_t      *c = calloc(1, sizeof(vgacore_t));
    vgacore_priv_t *p = calloc(1, sizeof(vgacore_priv_t));

    c->flags               = flags;
    c->frame_priv_internal = p;
    ser_spread_init();
    c->cursor_blink_on     = 1;
    c->attr_blink_on       = 1;
    p->ser_k[0] = p->ser_k[1] = -1;
    p->line_ctr = 1;
    {
        const char *e = getenv("BEIGE_VGA_NO_SKIP");

        p->no_skip = (e != NULL) && e[0];
    }

    svga->vgacore = c;

    /* The core's memory handlers replace the old core's. */
    mem_mapping_set_handler(&svga->mapping, vgacore_read, vgacore_readw, vgacore_readl,
                            vgacore_write, vgacore_writew, vgacore_writel);
    mem_mapping_set_p(&svga->mapping, svga);
    update_mapping(svga);

    /* The old core's per-frame and dirty machinery is not used. */
    svga->dac_mask = 0xff;
    for (int i = 0; i < 256; i++)
        dac_update(svga, i);

    /* svga_init() left its timer running with the old core's poll: stop it,
       so that recalctimings starts the line sequencer (vgacore_set_poll():
       line_running, the line start, the first line event). Taking the timer
       over as it ran left line_running clear -- no catch-up drawing within
       a line -- and the line start at 0 against a first event a line early. */
    timer_disable(&svga->timer);
    c->line_running = 0;
    vgacore_recalctimings(svga);
}

void
vgacore_close(svga_t *svga)
{
    vgacore_t *c = CORE(svga);

    if (!c)
        return;
    if (c->irq_state)
        picintc(1 << 2);
    free(c->frame_priv_internal);
    free(c);
    svga->vgacore = NULL;
}
