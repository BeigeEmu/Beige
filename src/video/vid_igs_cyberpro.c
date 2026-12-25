/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          IGS (InteGraphics Systems) CyberPro 2000, PCI 10EA:2000.
 *
 *          Sources (Info\IGS): the CyberPro2010 Software
 *          Programmer's Guide to Register Definitions rev 1.1E (the 2010 has a
 *          CyberPro2000 mode), Linux cyber2000fb, the NetWinder XFree86 3.3.3.1
 *          and svgalib IGS drivers, Corel's NetWinder register notes.
 *
 *          Extended registers sit behind the graphics controller, 3CE/3CF
 *          index 10h and up; 40h-4Fh are banked by FAh. The 16 MB PCI window
 *          holds the frame buffer in its lower 8 MB and the MMIO space at
 *          8 MB: the I/O ports at their own offsets, the bus master and TV
 *          registers at BC000h-BEFFFh and the 2D engine ("CoP", an XGA-derived
 *          coprocessor with IGS's linear pointers) at BF000h. With 3CF/33 bit 2
 *          the engine is also reached at AF000h or BF000h in the legacy window.
 *
 *          The engine runs each command at once, then reads busy for as long
 *          as the command would have taken (an estimate from MCLK), and while
 *          a host transfer waits for data.
 *
 *          The video window (3CF/C0h-DCh) is drawn over each rendered line:
 *          YUV 4:2:2 and RGB sources, DDA scaling with interpolation, the
 *          destination colour compare (CEh-D0h) and the chroma key (8Ah-8Fh),
 *          double buffering (ACh/ADh). Capture (60h-6Fh, E8h-EFh, A4h) takes
 *          the shared video input (vid_vinput.c). The vertical retrace and
 *          video interrupts reach INTA through 3CF/12.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/dma.h>
#include <beige/rom.h>
#include <beige/device.h>
#include "cpu.h"
#include <beige/plat.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv_i2c.h>
#include <beige/debug_cmd.h>

#define ROM_CYBERPRO2000 "roms/video/igs/cyberpro2000_expertcolor_v201.vbi"

#define CHIP_CYBERPRO2000 0x07
#define CHIP_CYBERPRO2010 0x08

#define CP_LINEAR_SIZE   0x1000000
#define CP_MMIO_OFFSET   0x800000

/* 3CF/33 Extended BIU Miscellaneous Control */
#define BIU_LINEAREN     0x01
#define BIU_LIN2MEM      0x02
#define BIU_COPREN       0x04
#define BIU_COPASELB     0x08
#define BIU_SEGON        0x10
#define BIU_SEG2MEM      0x20
#define BIU_DISABSEG     0x80

/* RAMDAC control (3C6 with 3CF/56 bit 2) */
#define RAMDAC_DAC8BIT   0x02
#define RAMDAC_BYPASS    0x10

static video_timings_t timing_cyberpro = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 10, .read_w = 10, .read_l = 20 };

typedef struct cyberpro_t {
    svga_t svga;

    rom_t         bios_rom;
    mem_mapping_t linear_mapping;
    mem_mapping_t cop_mapping;

    uint8_t  pci_regs[256];
    uint8_t  pci_slot;
    uint8_t  int_line;
    uint32_t linear_base;
    int      io_on;

    uint32_t vram_size;
    uint32_t vram_mask;

    uint8_t ext[256];
    uint8_t ext_bank[8][16]; /* 40h-4Fh, by FAh */
    uint8_t ext_xb[3];       /* B0h-B2h with BFh bit 0: programmable bits, B0h the DDC port */

    void *i2c;
    void *ddc;
    void *i2c_vid; /* Beige: latch 2's I2C bus (B6h), the video decoder's */

    uint8_t crtc_idx;        /* the new core's path: CRTC indexes 40h and up */
    uint8_t crtc_ext[256];   /* (44h, 45h: the TV's line dropping) */

    uint8_t ramdac_ctrl;
    uint8_t cur_pal[2][3];
    int     cur_pal_w_idx;
    int     cur_pal_w_pos;
    int     cur_pal_r_idx;
    int     cur_pal_r_pos;

    uint8_t port_46e8;
    uint8_t port_102;

    uint8_t mmio_ext[0x3000]; /* BC000h-BEFFFh: bus master, TV encoder (stored only) */

    uint8_t  chip;       /* 3CF/92: 07h CyberPro 2000, 08h CyberPro 2010 */
    uint16_t device_id;

    /* interrupts (3CF/12 gates them onto INTA) */
    uint8_t irq_state;
    int     vid_irq; /* E5h bit 5: the video/capture interrupt is pending */
    int     bm_irq;  /* the bus master finished with BM_CONTROL_IRQEN */

    /* video window */
    int ov_was_on;
    int db_b;        /* double buffer shown: 0 A, 1 B */
    int ov_logged;

    /* capture */
    vinput_t  *vin;
    void      *decoder; /* Beige: an SAA711x on the DDC/I2C pins (option vin_decoder) */
    pc_timer_t vin_timer;
    int        cap_frozen;
    int        cap_odd;

    /* 2D engine timing */
    uint64_t cop_busy_until; /* tsc */
    int      cop_timing;

    struct {
        uint8_t regs[0x400];

        /* host transfer */
        int      host_dir; /* 0 none, 1 CPU reads, 2 CPU writes */
        int      host_mono;
        int      host_x;
        int      host_y;
        int      host_w;
        int      host_h;
        uint32_t host_line_bytes;
        uint32_t host_pos;
        uint8_t  host_buf[16384];
        uint32_t host_cmd;
        uint32_t host_pad;  /* bytes after the last row, swallowed (host_dir 3) */
        int      host_text; /* text out: a stream of command dwords (IGS_TXT_*) */
        uint32_t text_dword;
        uint8_t  text_mask; /* bytes of text_dword written so far */
        int      text_more; /* pixels still to come in continuation dwords */
        int      tile_row;  /* the colour tile's first row (cop_tile_color()) */
    } cop;

    int log;
    int log_reads;  /* reads still to log (BEIGE_CYBERPRO_LOG=2) */
    int log_writes; /* engine writes and host data still to log */
    int log_lin;    /* frame buffer writes still to log (BEIGE_CYBERPRO_LOG=3) */

    /* The new VGA core (vid_vga_core.c) draws the picture; 0: the old svga code. */
    int core;
    int     core_vint; /* the core's vertical retrace interrupt is out */
    uint8_t gr_idx;    /* 3CEh, all eight bits (the core keeps four) */
    struct {
        int      frame; /* the core's frame these were latched for */
        int      ena;
        int      x;
        int      y;
        int      xoff;
        int      size;
        int      rows; /* rows shown: the size less yoff */
        uint32_t addr; /* pattern row 0 (the yoff'th of the sprite) */
    } shown;
} cyberpro_t;

static void    cyberpro_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t cyberpro_in(uint16_t addr, void *priv);
static void    cyberpro_recalcmapping(cyberpro_t *cp);

#define cp_log(cp, ...)          \
    do {                         \
        if ((cp)->log)           \
            pclog(__VA_ARGS__);  \
    } while (0)

/* ------------------------------------------------------------------------ */
/* Clocks                                                                   */
/* ------------------------------------------------------------------------ */

/* fpll = 14.31818 MHz * (B0h + 1) / (B1h[4:0] + 1); the dot clock is fpll >> B1h[7:6]
   (cyber2000fb's decode_clock). */
static double
cyberpro_vclk(const cyberpro_t *cp)
{
    double mult = (double) cp->ext[0xb0] + 1.0;
    double div  = (double) (cp->ext[0xb1] & 0x1f) + 1.0;
    int    post = (cp->ext[0xb1] >> 6) & 3;

    return (14318180.0 * mult / div) / (double) (1 << post);
}

/* ------------------------------------------------------------------------ */
/* Hardware cursor (sprite)                                                 */
/* ------------------------------------------------------------------------ */

static uint32_t
cyberpro_cur_colour(const cyberpro_t *cp, int n)
{
    uint8_t r = cp->cur_pal[n][0];
    uint8_t g = cp->cur_pal[n][1];
    uint8_t b = cp->cur_pal[n][2];

    if (!(cp->ramdac_ctrl & RAMDAC_DAC8BIT)) {
        r = (r << 2) | (r >> 4);
        g = (g << 2) | (g >> 4);
        b = (b << 2) | (b >> 4);
    }
    return (r << 16) | (g << 8) | b;
}

/* The card wrote byte a of its memory itself (the engine, capture, bus master). */
static void
cyberpro_mark(cyberpro_t *cp, uint32_t a)
{
    svga_t *svga = &cp->svga;

    a &= cp->vram_mask;
    if (cp->core)
        vgacore_mark(svga, a);
    else
        svga->changedvram[a >> 12] = svga->monitor->mon_changeframecount;
}

/* The picture changed some other way: draw every line again. */
static void
cyberpro_redraw(cyberpro_t *cp)
{
    if (cp->core)
        vgacore_invalidate(&cp->svga);
    else
        cp->svga.fullchange = cp->svga.monitor->mon_changeframecount;
}

static void
cyberpro_update_cursor(cyberpro_t *cp)
{
    svga_t *svga = &cp->svga;
    int     big  = !!(cp->ext[0x56] & 0x02);
    int     size = big ? 64 : 32;
    int     xoff = cp->ext[0x52] & (big ? 0x3f : 0x1f);
    int     yoff = cp->ext[0x55] & (big ? 0x3f : 0x1f);
    /* The 1 KB sprite block holds 64x64 at 16 bytes a row; a 32x32 sprite takes only its
       last 256 bytes, 8 bytes a row (the CyberPro2010 guide, 3CF/56 MHC64). IGA168X.DRV
       (Windows 3.1) writes just those; IGSMINI (NT4) writes both layouts. */
    int      bpl  = size >> 2;
    uint32_t base = (((cp->ext[0x7f] & 0x0f) << 8) | cp->ext[0x7e]) << 10;

    svga->hwcursor.ena       = (cp->ext[0x56] & 0x01) && !(cp->ext[0x51] & 0x80) && !(cp->ext[0x54] & 0x80);
    svga->hwcursor.x         = cp->ext[0x50] | ((cp->ext[0x51] & 0x07) << 8);
    svga->hwcursor.y         = cp->ext[0x53] | ((cp->ext[0x54] & 0x07) << 8);
    svga->hwcursor.xoff      = xoff;
    svga->hwcursor.yoff      = yoff;
    svga->hwcursor.cur_xsize = size;
    svga->hwcursor.cur_ysize = size;
    svga->hwcursor.addr      = base + (big ? 0 : 0x300) + (yoff * bpl);
    svga->hwcursor.pitch     = bpl;
}

/* 2 bits a pixel, packed from the low bits (XFree86 igs_cursor.c's igsByteExpand):
   0 colour 0, 1 colour 1, 2 transparent, 3 inverted. */
static void
cyberpro_hwcursor_draw(svga_t *svga, int displine)
{
    const cyberpro_t *cp   = (cyberpro_t *) svga->priv;
    int               size = svga->hwcursor_latch.cur_xsize;
    int               bpl  = size >> 2;
    uint32_t          addr = svga->hwcursor_latch.addr;
    uint32_t          c0   = cyberpro_cur_colour(cp, 0);
    uint32_t          c1   = cyberpro_cur_colour(cp, 1);
    int               xpos = svga->x_add + svga->hwcursor_latch.x;
    uint32_t         *line = svga->monitor->target_buffer->line[displine];

    if (svga->interlace && svga->hwcursor_oddeven)
        addr += bpl;

    for (int x = svga->hwcursor_latch.xoff; x < size; x++) {
        uint8_t   b  = svga->vram[(addr + (x >> 2)) & svga->vram_mask];
        int       p  = (b >> ((x & 3) << 1)) & 3;
        int       px = xpos + x - svga->hwcursor_latch.xoff;
        uint32_t *d;

        if ((px < 0) || (px >= 2048))
            continue;
        d = &line[px];

        switch (p) {
            case 0:
                *d = c0;
                break;
            case 1:
                *d = c1;
                break;
            case 3:
                *d ^= 0xffffff;
                break;
            default:
                break;
        }
    }

    svga->hwcursor_latch.addr += bpl;
    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += bpl;
}

/* ------------------------------------------------------------------------ */
/* Interrupts                                                               */
/* ------------------------------------------------------------------------ */

/* 3CF/12 bit 0 (IGSENIRQ) puts the card's interrupt on INTA: the VGA vertical retrace
   interrupt (CRTC 11h bits 4/5, 3C2 bit 7), the video/capture interrupt (EAh bit 6,
   status E5h bit 5) and the bus master's end of transfer. Bit 2 (IRQINV, active high)
   is stored only: a PCI card's INTA is active low. */
static void
cyberpro_update_irq(cyberpro_t *cp)
{
    int vint = cp->core ? cp->core_vint : svga_vert_int_active(&cp->svga);
    int act  = (cp->ext[0x12] & 0x01) && (vint || cp->vid_irq || cp->bm_irq);

    if (act)
        pci_set_irq(cp->pci_slot, PCI_INTA, &cp->irq_state);
    else
        pci_clear_irq(cp->pci_slot, PCI_INTA, &cp->irq_state);
}

static void
cyberpro_vert_int_update(svga_t *svga)
{
    cyberpro_update_irq((cyberpro_t *) svga->priv);
}

/* ------------------------------------------------------------------------ */
/* Video window (overlay)                                                   */
/* ------------------------------------------------------------------------ */

/* The guide (2.188-2.216) and the Windows 95 DirectDraw HAL (DD2IGS32.DLL 2.06, which
   programs the window at B00B4050h/B00B4330h/B00B4540h):
     C0h-C2h[3:0]  start address, in dwords (the HAL writes the surface offset >> 2);
                   C2h[7:5] XPHASE, source pixels to skip
     C3h, C4h[1:0] pitch in qwords (offset >> 3); C4h[5:4], CDh the fetch count in qwords
     C5h-C8h       first and last + 1 screen pixel; C9h-CCh first and last + 1 line
                   (halved by the HAL in interlaced modes)
     CEh-D0h       the colour compare: the graphics pixel the window shows through. The
                   HAL splits a DirectDraw key into them by the desktop's depth: an index
                   in all three at 8 bpp; at 16 bpp bits 15:11 in CEh[7:3], 10:5 in
                   CFh[7:2], 4:0 in D0h[7:3]; at 24/32 bpp bytes 0, 1, 2. So the compare is
                   of the raw pixel, put together the same way.
     D1h-D8h       the DDAs: increment = (source - 2) * 1000h / destination, 1000h for 1:1
     DBh           format (2-0: YUV 4:2:2, RGB 555, 565, 24, 32, 8 (3:3:2), 4444, 8 through
                   the palette), 4-3 zoom (00 interpolate, 01 duplicate), 6 PIXDIV2 (pixels
                   doubled), 7 YUVOF128 (U and V signed in memory)
     DCh           0 VNOBPRAM, 1 WINDWKEY (ignore the colour compare: the whole window),
                   2 DTNOCLP (no 16-235/16-240 clip), 3 YUVLINA, 4 YOFF128 (Y signed too,
                   with DBh bit 7), 5 vertical interpolation off, 6 full window (no
                   graphics), 7 enable
     8Ah-8Fh       chroma key, high and low red, green, blue, with EAh bit 5: a video pixel
                   inside all three ranges lets the graphics through (inferred: the HAL
                   fills them from DirectDraw's source colour key)
     ACh/ADh, Y41h/42h/45h/46h  double buffer A and B (with ACh bit 1), flipped at the
                   vertical display end when ACh bit 0 is set
   YUV is taken in YUY2 order (Y0 U Y1 V), what the HAL creates for DirectDraw's YUY2.
   The V2 and X2 windows (40h-4Fh, banks X/Y/J/K) are the 2010's; they are stored only. */
static uint32_t
cyberpro_ov_start(const cyberpro_t *cp)
{
    uint32_t a = cp->ext[0xc0] | (cp->ext[0xc1] << 8) | ((cp->ext[0xc2] & 0x0f) << 16);

    if ((cp->ext[0xac] & 0x02) && !(cp->ext[0xac] & 0x04)) {
        if (cp->db_b)
            a = cp->ext_bank[1][0x05] | (cp->ext_bank[1][0x06] << 8) | ((cp->ext[0xad] >> 4) << 16);
        else
            a = cp->ext_bank[1][0x01] | (cp->ext_bank[1][0x02] << 8) | ((cp->ext[0xad] & 0x0f) << 16);
    }
    return a << 2;
}

static inline int
cp_clamp(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static uint32_t
cyberpro_yuv_rgb(const cyberpro_t *cp, int y, int u, int v)
{
    int r;
    int g;
    int b;

    if ((cp->ext[0xdb] & 0x80)) {
        u ^= 0x80;
        v ^= 0x80;
        if (cp->ext[0xdc] & 0x10)
            y ^= 0x80;
    }
    if (!(cp->ext[0xdc] & 0x04)) {
        y = cp_clamp(y, 16, 235);
        u = cp_clamp(u, 16, 240);
        v = cp_clamp(v, 16, 240);
    }
    y = (298 * (y - 16)) >> 8;
    u -= 128;
    v -= 128;
    r = y + ((409 * v) >> 8);
    g = y - ((100 * u + 208 * v) >> 8);
    b = y + ((516 * u) >> 8);
    return (cp_clamp(r, 0, 255) << 16) | (cp_clamp(g, 0, 255) << 8) | cp_clamp(b, 0, 255);
}

/* One source pixel of the window, as RGB. */
static uint32_t
cyberpro_ov_pixel(const cyberpro_t *cp, uint32_t line, int sx)
{
    const svga_t  *svga = &cp->svga;
    const uint8_t *vram = svga->vram;
    uint32_t       m    = cp->vram_mask;
    uint32_t       a;
    uint16_t       w;

    switch (cp->ext[0xdb] & 7) {
        case 0: { /* YUV 4:2:2, Y0 U Y1 V */
            a = line + ((uint32_t) sx & ~1u) * 2;
            return cyberpro_yuv_rgb(cp, vram[(a + ((sx & 1) << 1)) & m], vram[(a + 1) & m], vram[(a + 3) & m]);
        }
        case 1:
            a = line + sx * 2;
            w = vram[a & m] | (vram[(a + 1) & m] << 8);
            return video_15to32[w & 0x7fff] & 0xffffff;
        case 2:
            a = line + sx * 2;
            w = vram[a & m] | (vram[(a + 1) & m] << 8);
            return video_16to32[w] & 0xffffff;
        case 3:
            a = line + sx * 3;
            return vram[a & m] | (vram[(a + 1) & m] << 8) | (vram[(a + 2) & m] << 16);
        case 4:
            a = line + sx * 4;
            return vram[a & m] | (vram[(a + 1) & m] << 8) | (vram[(a + 2) & m] << 16);
        case 5: { /* 8-bit RGB, taken as 3:3:2 */
            uint8_t c = vram[(line + sx) & m];
            int     r = (c >> 5) & 7;
            int     g = (c >> 2) & 7;
            int     b = c & 3;
            return (((r << 5) | (r << 2) | (r >> 1)) << 16) | (((g << 5) | (g << 2) | (g >> 1)) << 8) | (b * 0x55);
        }
        case 6: { /* 4444, the top nibble unused */
            a = line + sx * 2;
            w = vram[a & m] | (vram[(a + 1) & m] << 8);
            return (((w >> 8) & 0x0f) * 0x110000) | (((w >> 4) & 0x0f) * 0x1100) | ((w & 0x0f) * 0x11);
        }
        default: /* 8 bits through the palette */
            return svga->pallook[vram[(line + sx) & m]] & 0xffffff;
    }
}

static uint32_t
cyberpro_mix(uint32_t a, uint32_t b, int f) /* f of 4096 towards b */
{
    uint32_t r = 0;

    for (int s = 0; s < 24; s += 8) {
        int ca = (a >> s) & 0xff;
        int cb = (b >> s) & 0xff;
        r |= (uint32_t) (ca + (((cb - ca) * f) >> 12)) << s;
    }
    return r;
}

static int
cyberpro_ov_chroma(const cyberpro_t *cp, uint32_t rgb)
{
    int r = (rgb >> 16) & 0xff;
    int g = (rgb >> 8) & 0xff;
    int b = rgb & 0xff;

    return (r >= cp->ext[0x8b]) && (r <= cp->ext[0x8a]) && (g >= cp->ext[0x8d]) && (g <= cp->ext[0x8c]) &&
           (b >= cp->ext[0x8f]) && (b <= cp->ext[0x8e]);
}

/* The window's part of display line l (a frame line, halved when interlaced): p the
   line's first displayed pixel, memaddr the byte address of its graphics, width its
   pixels and bpp the graphics' depth (for the colour compare). Both cores. */
static void
cyberpro_ov_line(cyberpro_t *cp, uint32_t *p, int l, uint32_t memaddr, int width, int bpp)
{
    svga_t        *svga = &cp->svga;
    const uint8_t *e = cp->ext;
    int            xs, xe, ys, ye;
    int            gbytes;
    uint32_t       key = 0;
    uint32_t       mask = 0xffffffff;
    int            keyed;
    uint32_t       start, pitch, fetch;
    int            srcbpp, srcw, xphase;
    int            hinc, hini, vinc, vini;
    int            row, vpos, sy, vf;
    uint32_t       line0, line1;
    int            hinterp;
    static const int fmt_bytes[8] = { 2, 2, 2, 3, 4, 1, 2, 1 };

    if (!(e[0xdc] & 0x80))
        return;

    ys = e[0xc9] | ((e[0xca] & 7) << 8);
    ye = e[0xcb] | ((e[0xcc] & 7) << 8);
    if ((l < ys) || (l >= ye))
        return;
    xs = e[0xc5] | ((e[0xc6] & 7) << 8);
    xe = e[0xc7] | ((e[0xc8] & 7) << 8);
    if (xe > width)
        xe = width;
    if (xs >= xe)
        return;

    start  = cyberpro_ov_start(cp);
    pitch  = (e[0xc3] | ((e[0xc4] & 0x03) << 8)) << 3;
    fetch  = (e[0xcd] | ((e[0xc4] & 0x30) << 4)) << 3;
    srcbpp = fmt_bytes[e[0xdb] & 7];
    xphase = e[0xc2] >> 5;
    srcw   = fetch ? (int) (fetch / srcbpp) : 4096;
    hinc   = e[0xd3] | ((e[0xd4] & 0x1f) << 8);
    hini   = e[0xd1] | ((e[0xd2] & 0x0f) << 8);
    vinc   = e[0xd7] | ((e[0xd8] & 0x1f) << 8);
    vini   = e[0xd5] | ((e[0xd6] & 0x0f) << 8);
    if (!hinc)
        hinc = 0x1000;
    if (!vinc)
        vinc = 0x1000;
    if (e[0xdb] & 0x40) /* PIXDIV2: every source pixel twice */
        hinc >>= 1;
    hinterp = !(e[0xdb] & 0x18) && (hinc != 0x1000);

    row  = l - ys;
    vpos = row * vinc + (vini - 0x800);
    if (vpos < 0)
        vpos = 0;
    sy    = vpos >> 12;
    vf    = (e[0xdc] & 0x20) ? 0 : (vpos & 0xfff);
    line0 = start + sy * pitch;
    line1 = line0 + pitch;

    switch (bpp) {
        case 8:
            gbytes = 1;
            key    = e[0xce];
            break;
        case 15:
        case 16:
            gbytes = 2;
            /* Green's lowest bit is not compared: the Windows 95 capture driver sets the key
               (0, 4, 0) and paints its window with that colour, which Windows makes 0000h. */
            key  = ((e[0xce] >> 3) << 11) | ((e[0xcf] >> 3) << 6) | (e[0xd0] >> 3);
            mask = 0xffdf;
            break;
        case 24:
            gbytes = 3;
            key    = e[0xce] | (e[0xcf] << 8) | (e[0xd0] << 16);
            break;
        default:
            gbytes = 4;
            key    = e[0xce] | (e[0xcf] << 8) | (e[0xd0] << 16);
            break;
    }
    keyed = !(e[0xdc] & 0x42);

    for (int x = xs; x < xe; x++) {
        int      hpos = (x - xs) * hinc + (hini - 0x800);
        int      sx;
        int      hf;
        uint32_t c;

        if (keyed) {
            uint32_t ga = memaddr + x * gbytes;
            uint32_t g  = 0;

            for (int i = 0; i < gbytes; i++)
                g |= svga->vram[(ga + i) & svga->vram_display_mask] << (i * 8);
            if ((g ^ key) & mask)
                continue;
        }
        if (hpos < 0)
            hpos = 0;
        sx = (hpos >> 12) + xphase;
        hf = hinterp ? (hpos & 0xfff) : 0;
        if (sx >= srcw)
            sx = srcw - 1;

        c = cyberpro_ov_pixel(cp, line0, sx);
        if (hf && ((sx + 1) < srcw))
            c = cyberpro_mix(c, cyberpro_ov_pixel(cp, line0, sx + 1), hf);
        if (vf) {
            uint32_t c1 = cyberpro_ov_pixel(cp, line1, sx);

            if (hf && ((sx + 1) < srcw))
                c1 = cyberpro_mix(c1, cyberpro_ov_pixel(cp, line1, sx + 1), hf);
            c = cyberpro_mix(c, c1, vf);
        }
        if ((cp->ext[0xea] & 0x20) && cyberpro_ov_chroma(cp, c))
            continue;
        p[x] = c;
    }
}

/* After each rendered line (the old core): draw the window's part of it. */
static void
cyberpro_render_post(svga_t *svga, uint32_t memaddr)
{
    cyberpro_t *cp = (cyberpro_t *) svga->priv;

    if (!(cp->ext[0xdc] & 0x80))
        return;
    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;
    cyberpro_ov_line(cp, &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add],
                     svga->interlace ? (svga->displine >> 1) : svga->displine, memaddr, svga->hdisp, svga->bpp);
}

/* At the vertical display end: the double buffer flips, the video interrupt is raised
   and, while the window is on, every line is drawn again (the video changes when the
   graphics under it don't). */
static void
cyberpro_vblank_start(svga_t *svga)
{
    cyberpro_t *cp = (cyberpro_t *) svga->priv;
    int         on = !!(cp->ext[0xdc] & 0x80);

    if ((cp->ext[0xac] & 0x03) == 0x03) {
        cp->db_b ^= 1;
        cp->ext[0xac] &= ~0x01;
        cp->ext[0xac] |= 0x10; /* FLIPSTAT */
        if (cp->ext[0xac] & 0x80)
            cp->ext[0xac] |= 0x40; /* FLIPIRQ */
    }

    if (cp->ext[0xea] & 0x40) {
        cp->vid_irq = 1;
        cyberpro_update_irq(cp);
    }

    /* (On the core the window's lines are pointer lines, never skipped.) */
    if ((on || cp->ov_was_on) && !cp->core)
        svga->fullchange = svga->monitor->mon_changeframecount;
    if (on && !cp->ov_logged && cp->log) {
        cp->ov_logged = 1;
        pclog("CyberPro: video window %d,%d-%d,%d start %06X pitch %d fetch %d fmt %02X ctl %02X DDA %04X/%04X key %02X%02X%02X EA %02X\n",
              cp->ext[0xc5] | ((cp->ext[0xc6] & 7) << 8), cp->ext[0xc9] | ((cp->ext[0xca] & 7) << 8),
              cp->ext[0xc7] | ((cp->ext[0xc8] & 7) << 8), cp->ext[0xcb] | ((cp->ext[0xcc] & 7) << 8),
              cyberpro_ov_start(cp), (cp->ext[0xc3] | ((cp->ext[0xc4] & 0x03) << 8)) << 3,
              (cp->ext[0xcd] | ((cp->ext[0xc4] & 0x30) << 4)) << 3, cp->ext[0xdb], cp->ext[0xdc],
              cp->ext[0xd3] | (cp->ext[0xd4] << 8), cp->ext[0xd7] | (cp->ext[0xd8] << 8),
              cp->ext[0xce], cp->ext[0xcf], cp->ext[0xd0], cp->ext[0xea]);
    }
    if (!on)
        cp->ov_logged = 0;
    cp->ov_was_on = on;
}

/* ------------------------------------------------------------------------ */
/* Capture                                                                  */
/* ------------------------------------------------------------------------ */

/* The VAFC capture port, fed from the shared video input: each field is written to
   the capture buffer while E8h bit 0 (MCAPEN) is set and no freeze (E8h bits 2/3) holds.
     60h-67h  the capture window in the source: first/last pixel and line, the lines
              from the vertical sync (the Windows 95 capture driver takes 12-254 for NTSC
              and 16-306 for PAL); on the 8-bit bus (A4h bit 0) the first/last clock,
              two clocks to a pixel
     68h-6Fh  the DDAs (scaling down): a pixel or line is kept each time the
              accumulator, started at the initial value and stepped by the increment,
              carries past 1000h (1000h keeps every one)
     EBh-EDh[3:0]  start address in dwords; EDh[7:6], EEh the pitch in qwords (the
              video window's units: inferred, no capture driver was run)
     EAh      bit 1 interlaced (both fields, line by line), bit 6 the interrupt
     89h      bit 0 interrupt after odd fields, bit 1 after any field (with EAh bit 6)
     A4h      bit 5 swap U/V, 6 mirror vertically, 7 mirror horizontally
     A6h      bits 6/7 store RGB 555/565 instead of YUV
   PIP (80h-87h, 88h bit 7), the second capture area (A7h-A9h) and the VAFC display
   path (E8h bit 1) are stored only. */
static void
cyberpro_capture_field(cyberpro_t *cp)
{
    const uint8_t *e      = cp->ext;
    svga_t        *svga   = &cp->svga;
    const int      width  = vinput_width(cp->vin);
    const int      lines  = vinput_field_lines(cp->vin);
    uint32_t       start  = (e[0xeb] | (e[0xec] << 8) | ((e[0xed] & 0x0f) << 16)) << 2;
    uint32_t       pitch  = (e[0xee] | ((e[0xed] & 0xc0) << 2)) << 3;
    int            hs     = e[0x60] | ((e[0x61] & 7) << 8);
    int            he     = e[0x62] | ((e[0x63] & 7) << 8);
    int            vs     = e[0x64] | ((e[0x65] & 7) << 8);
    int            ve     = e[0x66] | ((e[0x67] & 7) << 8);
    int            hini   = e[0x68] | ((e[0x69] & 0x0f) << 8);
    int            hinc   = e[0x6a] | ((e[0x6b] & 0x1f) << 8);
    int            vini   = e[0x6c] | ((e[0x6d] & 0x0f) << 8);
    int            vinc   = e[0x6e] | ((e[0x6f] & 0x1f) << 8);
    int            inter  = !!(e[0xea] & 0x02);
    int            rgb    = (e[0xa6] & 0xc0) >> 6; /* 1 555, 2 565 */
    /* The window's lines count from the vertical sync; the picture starts some lines later */
    const int      first  = (lines > 240) ? 16 : 12;
    int            outw   = 0;
    int            outh   = 0;
    int            vacc;
    uint32_t       lineaddr;

    /* On the 8-bit bus the window counts clocks, two to a pixel (seen with the Windows 95
       capture driver: 0Fh-590h and a step of 1/4 for a line of 176 pixels) */
    if (e[0xa4] & 0x01) {
        hs >>= 1;
        he >>= 1;
    }
    if (!hinc || (hinc > 0x1000))
        hinc = 0x1000;
    if (!vinc || (vinc > 0x1000))
        vinc = 0x1000;
    if (he <= hs)
        he = width;
    if (ve <= vs) {
        vs = first;
        ve = first + lines;
    }
    if (he > width)
        he = width;
    if (ve > (first + lines + 2))
        ve = first + lines + 2;

    /* the stored size, for the mirrors */
    for (int x = hs, acc = hini; x < he; x++) {
        acc += hinc;
        if (acc >= 0x1000) {
            acc -= 0x1000;
            outw++;
        }
    }
    for (int y = vs, acc = vini; y < ve; y++) {
        acc += vinc;
        if (acc >= 0x1000) {
            acc -= 0x1000;
            outh++;
        }
    }

    vacc = vini;
    for (int y = vs, oy = 0; y < ve; y++) {
        const int      line = y - first; /* outside the picture: black */
        const uint8_t *src  = ((line >= 0) && (line < lines)) ? vinput_line(cp->vin, line) : NULL;
        int            dy;
        int            hacc = hini;
        int            ox   = 0;

        vacc += vinc;
        if (vacc < 0x1000)
            continue;
        vacc -= 0x1000;

        dy = (e[0xa4] & 0x40) ? (outh - 1 - oy) : oy;
        if (inter)
            dy = dy * 2 + (cp->cap_odd ? 0 : 1);
        lineaddr = start + dy * pitch;

        for (int x = hs; x < he; x++) {
            static const uint8_t black[4] = { 0x10, 0x80, 0x10, 0x80 };
            const uint8_t *px = src ? &src[(x & ~1) * 2] : black;
            int            dx;
            uint32_t       a;
            int            yv = px[(x & 1) << 1];
            int            u  = px[1];
            int            v  = px[3];

            hacc += hinc;
            if (hacc < 0x1000)
                continue;
            hacc -= 0x1000;

            if (e[0xa4] & 0x20) {
                int t = u;
                u     = v;
                v     = t;
            }
            dx = (e[0xa4] & 0x80) ? (outw - 1 - ox) : ox;
            a  = lineaddr + dx * 2;
            if (rgb) {
                uint32_t c = cyberpro_yuv_rgb(cp, yv, u, v);
                uint16_t w;
                int      r = (c >> 16) & 0xff;
                int      g = (c >> 8) & 0xff;
                int      b = c & 0xff;

                w = (rgb == 1) ? (((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)) :
                                 (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                svga->vram[a & cp->vram_mask]       = w & 0xff;
                svga->vram[(a + 1) & cp->vram_mask] = w >> 8;
            } else {
                /* YUY2 order, each pixel with its own Y and U or V by its place */
                svga->vram[a & cp->vram_mask]       = yv;
                svga->vram[(a + 1) & cp->vram_mask] = (dx & 1) ? v : u;
            }
            cyberpro_mark(cp, a);
            ox++;
        }
        oy++;
    }
}

static void
cyberpro_vin_timer(void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    timer_on_auto(&cp->vin_timer, vinput_field_period(cp->vin));
    vinput_next_field(cp->vin);
    cp->cap_odd = (vinput_field(cp->vin) == 0);

    /* synchronous freeze, at the field's start: E8h bit 3, or A5h bit 7
       (EXT_CAP_MODE2_SYNCFREEZE) */
    if ((cp->ext[0xe8] & 0x08) || (cp->ext[0xa5] & 0x80))
        cp->cap_frozen = 1;
    else if (!(cp->ext[0xe8] & 0x04))
        cp->cap_frozen = 0;

    /* with a decoder, only what it sends: locked and its outputs on */
    if ((cp->ext[0xe8] & 0x01) && !cp->cap_frozen && saa711x_output_ready(cp->decoder)) {
        cyberpro_capture_field(cp);
        if ((cp->ext[0xea] & 0x40) && ((cp->ext[0x89] & 0x02) || ((cp->ext[0x89] & 0x01) && cp->cap_odd))) {
            cp->vid_irq = 1;
            cyberpro_update_irq(cp);
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Bus master                                                               */
/* ------------------------------------------------------------------------ */

/* The bus master at BC000h (cyber2000fb.h's BM_*): BC040h the frame buffer address,
   BC080h/BC084h the system address, BC088h the length, BC08Ch control (bit 0 start,
   1 interrupt at the end, 2 reset the count), BC090h the count done. No document gives
   the direction or units, and no driver seen uses it (Linux defines the registers
   only): taken as bytes from system memory into the frame buffer, done at once, when
   3CF/3E bit 0 (MSTEREN) and the PCI command's bus master bit are set. Inferred. */
static uint32_t
cp_mmio32(const cyberpro_t *cp, uint32_t off)
{
    off -= 0xbc000;
    return cp->mmio_ext[off] | (cp->mmio_ext[off + 1] << 8) | (cp->mmio_ext[off + 2] << 16) | ((uint32_t) cp->mmio_ext[off + 3] << 24);
}

static void
cp_mmio32_set(cyberpro_t *cp, uint32_t off, uint32_t v)
{
    off -= 0xbc000;
    for (int i = 0; i < 4; i++)
        cp->mmio_ext[off + i] = v >> (i * 8);
}

static void
cyberpro_bm_control(cyberpro_t *cp, uint8_t val)
{
    if (val & 0x04) {
        cp_mmio32_set(cp, 0xbc090, 0);
        cp->bm_irq = 0;
    }
    if (!(val & 0x02))
        cp->bm_irq = 0;

    if ((val & 0x01) && (cp->ext[0x3e] & 0x01) && (cp->pci_regs[PCI_REG_COMMAND] & 0x04)) {
        uint32_t sys = cp_mmio32(cp, 0xbc080);
        uint32_t vid = cp_mmio32(cp, 0xbc040) & cp->vram_mask;
        uint32_t len = cp_mmio32(cp, 0xbc088) & 0x3fffff;
        uint8_t  buf[256];

        cp_log(cp, "CyberPro: bus master %u bytes from %08X to %06X\n", len, sys, vid);
        for (uint32_t done = 0; done < len;) {
            uint32_t n = MIN(len - done, (uint32_t) sizeof(buf));

            dma_bm_read(sys + done, buf, n, 4);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t a = (vid + done + i) & cp->vram_mask;
                cp->svga.vram[a] = buf[i];
                cyberpro_mark(cp, a);
            }
            done += n;
        }
        cp_mmio32_set(cp, 0xbc090, len);
        cp->mmio_ext[0x08c] &= ~0x01;
        if (val & 0x02)
            cp->bm_irq = 1;
    }
    cyberpro_update_irq(cp);
}

/* ------------------------------------------------------------------------ */
/* CRTC and display                                                         */
/* ------------------------------------------------------------------------ */

/* With the RAMDAC bypass (3C6 hidden bit 4) clear, high colour goes through the palette
   component by component, each component in the top bits of the 8-bit index: cyber2000fb's
   direct colour (5-bit red/blue at c << 3, 6-bit green at g << 2). */
static uint32_t
cyberpro_conv_16to32(svga_t *svga, uint16_t color, uint8_t bpp)
{
    const cyberpro_t *cp = (cyberpro_t *) svga->priv;
    uint8_t           r;
    uint8_t           g;
    uint8_t           b;

    if (cp->ramdac_ctrl & RAMDAC_BYPASS)
        return (bpp == 15) ? video_15to32[color] : video_16to32[color];

    b = getcolb(svga->pallook[(color & 0x1f) << 3]);
    if (bpp == 15) {
        g = getcolg(svga->pallook[((color >> 5) & 0x1f) << 3]);
        r = getcolr(svga->pallook[((color >> 10) & 0x1f) << 3]);
    } else {
        g = getcolg(svga->pallook[((color >> 5) & 0x3f) << 2]);
        r = getcolr(svga->pallook[((color >> 11) & 0x1f) << 3]);
    }
    return makecol32(r, g, b);
}

static void
cyberpro_recalctimings(svga_t *svga)
{
    cyberpro_t *cp  = (cyberpro_t *) svga->priv;
    uint8_t     ofl = cp->ext[0x11];
    int         msl = cp->ext[0x77] & 0x0f;
    int         sel = (svga->miscout >> 2) & 3;

    if (ofl & 0x01)
        svga->vtotal |= 0x400;
    if (ofl & 0x02)
        svga->dispend |= 0x400;
    if (ofl & 0x04)
        svga->vsyncstart |= 0x400;
    if (ofl & 0x08)
        svga->vblankstart |= 0x400;
    if (ofl & 0x10)
        svga->split |= 0x400;
    svga->interlace = !!(ofl & 0x20);

    if (cp->ext[0x10] & 0x10)
        svga->memaddr_latch |= (cp->ext[0x10] & 0x0f) << 16;

    svga->rowoffset |= (cp->ext[0x15] & 0x30) << 4;

    if (sel >= 2) {
        double f = cyberpro_vclk(cp);
        if (f > 1000000.0)
            svga->clock = (cpuclock * (double) (1ULL << 32)) / f;
    }

    /* Extended packed-pixel modes: 3CF/77 MSL with MODE256 (GR05 bit 6). */
    svga->packed_chain4 = (msl != 0);
    svga->lut_map       = !(cp->ramdac_ctrl & RAMDAC_BYPASS);
    if (msl && (svga->gdcreg[6] & 1) && (svga->gdcreg[5] & 0x40) && (svga->crtc[0x17] & 0x80) && !svga->scrblank) {
        switch (msl) {
            case 0x01:
            case 0x09:
                svga->bpp    = 8;
                svga->map8   = svga->pallook;
                svga->render = svga_render_8bpp_highres;
                break;
            case 0x02:
            case 0x0a:
                svga->bpp    = 16;
                svga->render = svga_render_16bpp_highres;
                break;
            case 0x06:
                svga->bpp    = 15;
                svga->render = svga_render_15bpp_highres;
                break;
            case 0x04:
                svga->bpp    = 24;
                svga->render = svga_render_24bpp_highres;
                break;
            case 0x03:
                svga->bpp    = 32;
                svga->render = svga_render_32bpp_highres;
                break;
            default:
                break;
        }
        svga->lowres = 0;
    } else
        svga->bpp = 8;
}

static void
cyberpro_recalcbanks(cyberpro_t *cp)
{
    svga_t *svga = &cp->svga;

    if (cp->ext[0x33] & BIU_SEGON) {
        svga->write_bank = (cp->ext[0x31] & 0x3f) << 16;
        svga->read_bank  = (cp->ext[0x32] & 0x3f) << 16;
    } else {
        svga->write_bank = 0;
        svga->read_bank  = 0;
    }
}

/* ------------------------------------------------------------------------ */
/* The new VGA core (vid_vga_core.c)                                        */
/* ------------------------------------------------------------------------ */

/* Clock selects 0 and 1 are the VGA's 25.175 and 28.322 MHz; 2 and 3 the
   programmable VCLK (B0h/B1h). */
static double
cyberpro_core_clock(svga_t *svga, int sel)
{
    cyberpro_t *cp = (cyberpro_t *) svga->priv;

    if (sel >= 2) {
        double f = cyberpro_vclk(cp);

        if (f > 1000000.0)
            return f;
    }
    return (sel & 1) ? 28322000.0 : 25175000.0;
}

/* The extended depth of 3CF/77 MSL, in bits a pixel (0: none). */
static int
cyberpro_core_bpp(const cyberpro_t *cp)
{
    const svga_t *svga = &cp->svga;
    const int     msl  = cp->ext[0x77] & 0x0f;

    if (!msl || !(svga->gdcreg[6] & 1) || !(svga->gdcreg[5] & 0x40) || !(svga->crtc[0x17] & 0x80))
        return 0;
    switch (msl) {
        case 0x01:
        case 0x09:
            return 8;
        case 0x02:
        case 0x0a:
            return 16;
        case 0x06:
            return 15;
        case 0x04:
            return 24;
        case 0x03:
            return 32;
        default:
            return 0;
    }
}

static void
cyberpro_core_timing(svga_t *svga)
{
    cyberpro_t *cp   = (cyberpro_t *) svga->priv;
    vgacore_t  *c    = (vgacore_t *) svga->vgacore;
    const int   ofl  = cp->ext[0x11];
    const int   vmul = (svga->crtc[0x17] & 0x04) ? 2 : 1;
    const int   bpp  = cyberpro_core_bpp(cp);

    cyberpro_update_cursor(cp);

    /* 3CF/11: bit 10 of the vertical total, display end, retrace start, blank start
       and line compare. */
    if (ofl & 0x01)
        c->vtotal += 0x400 * vmul;
    if (ofl & 0x02)
        c->vdispend += 0x400 * vmul;
    if (ofl & 0x04)
        c->vsync_start += 0x400 * vmul;
    if (ofl & 0x08)
        c->vblank_start += 0x400 * vmul;
    if (ofl & 0x10)
        c->line_compare += 0x400 * vmul;
    /* Bit 5 interlaced. The vertical registers count a field's lines, as the old code and
       IGS's NT4 driver have them (its 1280x1024 interlaced mode: display end 511, total
       547); the core shows each field's lines on every other row of the frame. */
    c->ext.ilace = !!(ofl & 0x20);
    /* 3CF/10 bits 3:0 the start address's bits 19:16 with bit 4 set; 3CF/15 bits 5:4
       the offset's bits 9:8. */
    if (cp->ext[0x10] & 0x10)
        c->ext.start_hi = (uint32_t) (cp->ext[0x10] & 0x0f) << 16;
    c->ext.row_hi = (cp->ext[0x15] & 0x30) << 4;
    /* MSL: chain 4 and doubleword addresses are linear bytes. */
    c->ext.packed = !!(cp->ext[0x77] & 0x0f);

    svga->bpp = 8;
    if (bpp) {
        c->ext.dword = 1;
        c->ext.gfx   = 1;
        c->dots      = 8;
        if (bpp == 8)
            c->ext.pix8 = 1;
        else {
            c->ext.pix8        = 3;
            c->ext.hicolor     = bpp;
            c->ext.hicolor_lut = !(cp->ramdac_ctrl & RAMDAC_BYPASS);
        }
        svga->bpp = bpp;
    }
}

static void
cyberpro_core_new_frame(cyberpro_t *cp, int frame)
{
    const svga_t *svga = &cp->svga;
    const int     big  = !!(cp->ext[0x56] & 0x02);

    cp->shown.frame = frame;
    cp->shown.ena   = svga->hwcursor.ena;
    cp->shown.x     = svga->hwcursor.x;
    cp->shown.y     = svga->hwcursor.y;
    cp->shown.xoff  = svga->hwcursor.xoff;
    cp->shown.size  = big ? 64 : 32;
    cp->shown.addr  = svga->hwcursor.addr;
    cp->shown.rows  = cp->shown.size - svga->hwcursor.yoff;
}

/* The sprite over pixels p[0..w-1]: its row r (from the row yoff). */
static void
cyberpro_core_cursor(cyberpro_t *cp, uint32_t *p, int r, int w)
{
    const svga_t  *svga = &cp->svga;
    const int      bpl  = cp->shown.size >> 2;
    const uint32_t addr = cp->shown.addr + (uint32_t) r * bpl;
    const uint32_t c0   = cyberpro_cur_colour(cp, 0);
    const uint32_t c1   = cyberpro_cur_colour(cp, 1);
    int            px   = cp->shown.x;

    for (int x = cp->shown.xoff; x < cp->shown.size; x++, px++) {
        const int pv = (svga->vram[(addr + (x >> 2)) & svga->vram_mask] >> ((x & 3) << 1)) & 3;

        if ((px < 0) || (px >= w))
            continue;
        switch (pv) {
            case 0:
                p[px] = c0;
                break;
            case 1:
                p[px] = c1;
                break;
            case 3:
                p[px] ^= 0xffffff;
                break;
            default:
                break;
        }
    }
}

/* Dot d of the display line, or NULL. */
static uint32_t *
cyberpro_core_dot(svga_t *svga, int d)
{
    const vgacore_t *c   = (const vgacore_t *) svga->vgacore;
    const int        dpc = c->dots * c->dot_div;
    uint32_t        *cell;

    if (d < 0)
        return NULL;
    cell = vgacore_char_cell(svga, d / dpc);
    return cell ? (cell + (d % dpc)) : NULL;
}

/* The video window's line l (in its own lines: a field's when interlaced) and the
   sprite over the core's display line: drawn, as the chip mixes them, over the
   graphics pixels. */
static int
cyberpro_core_pointer(svga_t *svga, int line, int draw)
{
    static uint32_t  buf[VGACORE_LINE_MAX];
    cyberpro_t      *cp = (cyberpro_t *) svga->priv;
    const vgacore_t *c  = (const vgacore_t *) svga->vgacore;
    const uint8_t   *e  = cp->ext;
    const int        ol = c->ext.ilace ? (line >> 1) : line;
    int              r;
    int              cursor;
    int              video;

    if (cp->shown.frame != c->frame)
        cyberpro_core_new_frame(cp, c->frame);
    r      = line - cp->shown.y;
    cursor = cp->shown.ena && (r >= 0) && (r < cp->shown.rows);
    video  = (e[0xdc] & 0x80) && (ol >= (e[0xc9] | ((e[0xca] & 7) << 8))) && (ol < (e[0xcb] | ((e[0xcc] & 7) << 8)));
    if (draw && (cursor || video)) {
        int w = c->hdispend * c->dots * c->dot_div;

        if (w > VGACORE_LINE_MAX)
            w = VGACORE_LINE_MAX;
        for (int x = 0; x < w; x++) {
            const uint32_t *o = cyberpro_core_dot(svga, x);

            buf[x] = o ? *o : 0;
        }
        if (video)
            cyberpro_ov_line(cp, buf, ol, vgacore_char_addr(svga, 0) << 2, w, svga->bpp);
        if (cursor)
            cyberpro_core_cursor(cp, buf, r, w);
        for (int x = 0; x < w; x++) {
            uint32_t *o = cyberpro_core_dot(svga, x);

            if (o)
                *o = buf[x] & 0xffffff;
        }
    }
    return cursor || video;
}

/* The vertical retrace interrupt (CR11 bits 4/5), through 3CF/12 to INTA. */
static void
cyberpro_core_irq(svga_t *svga, int out)
{
    cyberpro_t *cp = (cyberpro_t *) svga->priv;

    cp->core_vint = out;
    cyberpro_update_irq(cp);
}

/* ------------------------------------------------------------------------ */
/* 2D engine                                                                */
/* ------------------------------------------------------------------------ */

static void cop_charge(cyberpro_t *cp, uint64_t bytes);

static uint32_t
cop_reg32(const cyberpro_t *cp, int r)
{
    return cp->cop.regs[r] | (cp->cop.regs[r + 1] << 8) | (cp->cop.regs[r + 2] << 16) | ((uint32_t) cp->cop.regs[r + 3] << 24);
}

static uint16_t
cop_reg16(const cyberpro_t *cp, int r)
{
    return cp->cop.regs[r] | (cp->cop.regs[r + 1] << 8);
}

static int
cop_bpp(const cyberpro_t *cp)
{
    static const int b[4] = { 1, 2, 3, 4 };
    return b[cp->cop.regs[0x1c] & 3];
}

static uint32_t
cop_px_mask(int bpp)
{
    return (bpp >= 4) ? 0xffffffff : ((1u << (bpp * 8)) - 1);
}

static uint32_t
cop_read_px(const cyberpro_t *cp, uint32_t addr, int bpp)
{
    const svga_t *svga = &cp->svga;
    uint32_t      v    = 0;

    for (int i = 0; i < bpp; i++)
        v |= svga->vram[(addr + i) & cp->vram_mask] << (i * 8);
    return v;
}

static void
cop_write_px(cyberpro_t *cp, uint32_t addr, int bpp, uint32_t v)
{
    svga_t *svga = &cp->svga;

    for (int i = 0; i < bpp; i++) {
        uint32_t a   = (addr + i) & cp->vram_mask;
        svga->vram[a] = v >> (i * 8);
        cyberpro_mark(cp, a);
    }
}

/* XGA mixes 00h-0Fh (the X11 GX codes). */
static uint32_t
cop_mix(int mix, uint32_t s, uint32_t d)
{
    switch (mix & 0x0f) {
        case 0x0: return 0;
        case 0x1: return s & d;
        case 0x2: return s & ~d;
        case 0x3: return s;
        case 0x4: return ~s & d;
        case 0x5: return d;
        case 0x6: return s ^ d;
        case 0x7: return s | d;
        case 0x8: return ~(s | d);
        case 0x9: return ~(s ^ d);
        case 0xa: return ~d;
        case 0xb: return s | ~d;
        case 0xc: return ~s;
        case 0xd: return ~s | d;
        case 0xe: return ~(s & d);
        default:  return 0xffffffff;
    }
}

static uint32_t
cop_rop3(uint8_t rop, uint32_t p, uint32_t s, uint32_t d)
{
    uint32_t r = 0;

    for (int i = 0; i < 8; i++) {
        uint32_t m = ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
        if (rop & (1 << i))
            r |= m;
    }
    return r;
}

/* Colour compare (+4Ah condition, +4Ch value): a pixel whose destination meets the
   condition is left alone. 0 and 4 compare nothing (cyber2000fb never sets it; IGS's
   igsDontCompare is 4). */
static int
cop_cc_skip(const cyberpro_t *cp, uint32_t d, uint32_t pmask)
{
    uint32_t cc = cop_reg32(cp, 0x4c) & pmask;

    d &= pmask;
    switch (cp->cop.regs[0x4a] & 7) {
        case 1: return d > cc;
        case 2: return d == cc;
        case 3: return d < cc;
        case 5: return d >= cc;
        case 6: return d != cc;
        case 7: return d <= cc;
        default: return 0;
    }
}

/* Write a result through colour compare and the plane mask. */
static void
cop_store(cyberpro_t *cp, uint32_t addr, int bpp, uint32_t d, uint32_t r)
{
    uint32_t pmask = cop_px_mask(bpp);
    uint32_t pm    = cop_reg32(cp, 0x50) & pmask;

    if (cop_cc_skip(cp, d, pmask))
        return;
    r = (r & pm) | (d & ~pm);
    cop_write_px(cp, addr, bpp, r & pmask);
}

static void
cop_plot(cyberpro_t *cp, uint32_t addr, int bpp, int fg, uint32_t fgval, uint32_t bgval, uint32_t pat, int ternary)
{
    uint32_t pmask = cop_px_mask(bpp);
    uint32_t d     = cop_read_px(cp, addr, bpp);
    uint32_t pm    = cop_reg32(cp, 0x50) & pmask;
    uint32_t r;

    if (cop_cc_skip(cp, d, pmask))
        return;

    if (ternary)
        r = cop_rop3(cp->cop.regs[fg ? 0x48 : 0x49], pat, fg ? fgval : bgval, d);
    else
        r = cop_mix(cp->cop.regs[fg ? 0x48 : 0x49], fg ? fgval : bgval, d);

    r = (r & pm) | (d & ~pm);
    cop_write_px(cp, addr, bpp, r & pmask);
}

typedef struct cop_op_t {
    uint32_t cmd;
    int      op;
    int      bpp;
    int      unit;  /* bytes per pointer unit: bpp, or 1 at 24 bpp */
    int      w;
    int      h;
    int      xdec;
    int      ydec;
    int      fg_src; /* 2 = source pixmap */
    int      bg_src;
    int      pat;
    int      tra;
    uint32_t dst;
    uint32_t src;
    uint32_t src2;
    int32_t  dpitch; /* bytes */
    int32_t  spitch;
    int32_t  s2pitch;
    uint32_t fgcol;
    uint32_t bgcol;
} cop_op_t;

static void
cop_setup(cyberpro_t *cp, cop_op_t *o)
{
    o->cmd    = cop_reg32(cp, 0x7c);
    o->op     = (o->cmd >> 24) & 0x0f;
    o->bpp    = cop_bpp(cp);
    o->unit   = (o->bpp == 3) ? 1 : o->bpp;
    o->w      = cop_reg16(cp, 0x60) + 1;
    o->h      = cop_reg16(cp, 0x62) + 1;
    o->xdec   = !!(o->cmd & 0x04);
    o->ydec   = !!(o->cmd & 0x02);
    o->fg_src = (o->cmd >> 28) & 3;
    o->bg_src = (o->cmd >> 30) & 3;
    o->pat    = (o->cmd >> 12) & 0x0f;
    o->tra    = ((o->pat >= 5) && (o->pat <= 7)) || (o->pat == 0x0d) || ((o->cmd & 0x00500000) == 0x00500000);
    o->dst    = (cop_reg32(cp, 0x178) & 0x3fffff) * o->unit;
    o->src    = (cop_reg32(cp, 0x170) & 0x3fffff) * o->unit;
    o->dpitch = (cop_reg16(cp, 0x218) + 1) * o->unit;
    o->spitch = (cop_reg16(cp, 0x18) + 1) * o->unit;
    o->src2    = (cop_reg32(cp, 0x174) & 0x3fffff) * o->unit;
    o->s2pitch = (cop_reg16(cp, 0x118) + 1) * o->unit;
    o->fgcol  = cop_reg32(cp, 0x58);
    o->bgcol  = cop_reg32(cp, 0x5c);
}

/* The 8x8 pattern tiles: dx, dy count from the destination pointer's pixel. A tile
   sticks to the screen: its column is the destination's x & 7, from the pointer itself,
   or at 24 bpp (where a byte address does not give it) from +78h. IGA2K.DRV writes +78h
   for a tile at 24 bpp only; +150h is 0 in its rectangle lists (segment 1, 1A71h, A0BFh)
   and x in its single fills (267Eh) with one and the same tile, so it does not move it. */
static int
cop_tile_col(const cyberpro_t *cp, const cop_op_t *o, int dx)
{
    return ((o->bpp == 3) ? (cp->cop.regs[0x78] + dx) : (int) ((o->dst / o->bpp) + dx)) & 7;
}

/* A mono tile: a byte a row, bit 7 left, the row of the destination pointer in +7Ah.
   Drawing right to left IGA2K.DRV points at the tile's 8th pixel (segment 1, AD84h). */
static int
cop_tile_mono(const cyberpro_t *cp, const cop_op_t *o, int dx, int dy)
{
    uint32_t base = o->src - ((o->xdec && ((cop_reg32(cp, 0x170) & 7) == 7)) ? (7 * o->unit) : 0);
    uint8_t  b    = cp->svga.vram[(base + ((cp->cop.regs[0x7a] + dy) & 7)) & cp->vram_mask];

    return !!(b & (0x80 >> cop_tile_col(cp, o, dx)));
}

/* A colour tile: 64 pixels one after the other, whatever the source map's width (+18h)
   says -- IGA2K.DRV leaves the last bitmap's there. The first row comes from the
   source pointer's bits 5:3 (IGA168X.DRV and the X driver write only that) or from +7Ah
   (IGS.DLL on NT 4 points at the tile itself and writes +7Ah after it); IGA2K.DRV
   writes both, the same. That the one written last counts is inferred from those four.
   At 24 bpp the pointer is the first row's and +7Ah its number. */
static uint32_t
cop_tile_color(const cyberpro_t *cp, const cop_op_t *o, int dx, int dy)
{
    int      row  = (o->bpp == 3) ? (cp->cop.regs[0x7a] & 7) : cp->cop.tile_row;
    uint32_t base = (o->bpp == 3) ? (o->src - row * 24) : (o->src & ~(64 * o->bpp - 1));

    return cop_read_px(cp, base + (((row + dy) & 7) * 8 + cop_tile_col(cp, o, dx)) * o->bpp, o->bpp);
}

/* The ternary operation (step code Bh). Its ROP takes the source as the top bit of
   the index (S.4 + P.2 + D), not GDI's P.4 + S.2 + D: IGA2K.DRV draws Windows 95's
   Marlett menu arrows from a black-on-white bitmap with ACh, GDI's "S ? D : P" (B8h)
   with P and S swapped. S is the host data (colour, or the mono bits expanded with the
   foreground/background colours) or else the second source map (+174h pointer, +118h
   width); P the foreground colour, a pattern tile or (pattern field 8) the first map. */
static void
cop_ternary_px(cyberpro_t *cp, const cop_op_t *o, int x, int y, int mono, int64_t host_px)
{
    int      dx    = o->xdec ? -x : x;
    int      dy    = o->ydec ? -y : y;
    uint32_t daddr = o->dst + (int32_t) (dx * o->bpp) + dy * o->dpitch;
    int      fg    = 1;
    uint32_t s;
    uint32_t p;
    uint32_t d;

    if (mono >= 0) {
        fg = mono;
        if (!fg && o->tra)
            return;
        s = fg ? o->fgcol : o->bgcol;
    } else if (host_px >= 0)
        s = (uint32_t) host_px;
    else
        s = cop_read_px(cp, o->src2 + (int32_t) (dx * o->bpp) + dy * o->s2pitch, o->bpp);

    switch (o->pat) {
        case 0x2:
        case 0x6: {
            int pb = cop_tile_mono(cp, o, dx, dy);
            if (!pb && (o->pat == 0x6))
                return;
            p = pb ? o->fgcol : o->bgcol;
            break;
        }
        case 0x9:
        case 0xd:
            p = cop_tile_color(cp, o, dx, dy);
            break;
        case 0x8:
            /* the first map as a whole pixmap, as in a PxBlt: IGA168X.DRV's screen copies
               (Windows 3.1, segment 2 11BCh: 2B008000 with GDI's ROP as it is, CCh for a
               copy, +174h left at 0) -- GDI's source is this middle bit of the index */
            p = cop_read_px(cp, o->src + (int32_t) (dx * o->bpp) + dy * o->spitch, o->bpp);
            break;
        default:
            p = o->fgcol;
            break;
    }

    /* One ROP for both: the mono source's 0 bits are S = the background colour, not a
       second mix. IGA2K.DRV's opaque mono bitmap blit (2B138000h, segment 1, 84CEh)
       writes +48h as a word, F0h with +49h = 0 -- the caption text after a colour depth
       change came out on black with +49h as the background's ROP. */
    d = cop_read_px(cp, daddr, o->bpp);
    cop_store(cp, daddr, o->bpp, d, cop_rop3(cp->cop.regs[0x48], s, p, d));
}

/* One pixel of a blit at column x, row y of the rectangle; mono is the host's
   colour-expansion bit (-1 when none), host_px a host colour pixel (-1 when none). */
static void
cop_blit_px(cyberpro_t *cp, const cop_op_t *o, int x, int y, int mono, int64_t host_px)
{
    int      dx    = o->xdec ? -x : x;
    int      dy    = o->ydec ? -y : y;
    uint32_t daddr = o->dst + (int32_t) (dx * o->bpp) + dy * o->dpitch;
    uint32_t saddr = o->src + (int32_t) (dx * o->bpp) + dy * o->spitch;
    uint32_t sval  = 0;
    uint32_t pat   = o->fgcol;
    int      fg    = 1;

    if (o->op == 0x0b) {
        cop_ternary_px(cp, o, x, y, mono, host_px);
        return;
    }

    if (mono >= 0)
        fg = mono;
    else {
        switch (o->pat) {
            case 0x2: /* mono 8x8 pattern tile */
            case 0x6:
                fg = cop_tile_mono(cp, o, dx, dy);
                break;
            case 0x1: /* text: a mono bitmap at the source */
            case 0x5: {
                uint32_t rb = (o->w + 7) >> 3;
                uint8_t  b  = cp->svga.vram[(o->src + y * rb + (x >> 3)) & cp->vram_mask];
                fg          = !!(b & (0x80 >> (x & 7)));
                break;
            }
            case 0x9: /* colour 8x8 pattern tile from the source */
            case 0xd:
                sval = cop_tile_color(cp, o, dx, dy);
                pat  = sval;
                break;
            default:
                break;
        }
    }

    if (!fg && o->tra)
        return;

    if (host_px >= 0)
        sval = (uint32_t) host_px;
    else if ((o->pat != 0x9) && (o->pat != 0xd) && ((fg ? o->fg_src : o->bg_src) == 2))
        sval = cop_read_px(cp, saddr, o->bpp);

    {
        uint32_t fgval = ((o->fg_src == 2) || (host_px >= 0) || (o->pat == 0x9) || (o->pat == 0xd)) ? sval : o->fgcol;
        uint32_t bgval = (o->bg_src == 2) ? sval : o->bgcol;
        int      tern  = (o->op == 0x0b);

        if (tern && (host_px < 0) && (o->fg_src != 2))
            fgval = o->fgcol;
        if ((o->pat != 0x9) && (o->pat != 0xd))
            pat = fg ? o->fgcol : o->bgcol;
        cop_plot(cp, daddr, o->bpp, fg, fgval, bgval, pat, tern);
    }
}

static void
cop_line(cyberpro_t *cp, const cop_op_t *o)
{
    int      len  = o->w;
    int16_t  err  = (int16_t) cop_reg16(cp, 0x20);
    int16_t  k1   = (int16_t) cop_reg16(cp, 0x24);
    int16_t  k2   = (int16_t) cop_reg16(cp, 0x28);
    int      oct  = o->cmd & 7;
    int32_t  sx   = (oct & 4) ? -o->bpp : o->bpp;
    int32_t  sy   = (oct & 2) ? -o->dpitch : o->dpitch;
    uint32_t addr = o->dst;

    /* sign-extend the 14-bit terms */
    err = (int16_t) (err << 2) >> 2;
    k1  = (int16_t) (k1 << 2) >> 2;
    k2  = (int16_t) (k2 << 2) >> 2;

    /* drawing mode, bits 5:4 as on the XGA: 1 first pixel null, 2 last pixel null
       (the X driver asks for igsAllPixel, 0) */
    int mode = (o->cmd >> 4) & 3;

    for (int i = 0; i < len; i++) {
        if (!((mode == 1) && !i) && !((mode == 2) && (i == (len - 1))))
            cop_plot(cp, addr, o->bpp, 1, o->fgcol, o->bgcol, o->fgcol, 0);
        if (err >= 0) {
            addr += sx + sy;
            err += k2;
        } else {
            addr += (oct & 1) ? sy : sx;
            err += k1;
        }
    }
}

/* Step draw (codes 2 and 4): the four short-stroke vectors of +2Ch, as on the XGA
   (vid_xga.c's xga_short_stroke): bits 7:5 the direction (0 = +x, then 45 degrees at
   a time counter-clockwise, y growing down), bit 4 draw (else move), bits 3:0 the
   length; a vector covers length + 1 pixels and leaves the position on its last one.
   The position is the destination pointer +178h, which follows. No driver seen uses
   it (the X driver's and IGS's Windows drivers draw lines with code 5). */
static void
cop_step_draw(cyberpro_t *cp)
{
    static const int dirx[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
    static const int diry[8] = { 0, -1, -1, -1, 0, 1, 1, 1 };
    cop_op_t         o;
    int              mode;
    uint32_t         pos;

    cop_setup(cp, &o);
    mode = (o.cmd >> 4) & 3;
    pos  = cop_reg32(cp, 0x178) & 0x3fffff;

    for (int v = 0; v < 4; v++) {
        uint8_t ssv = cp->cop.regs[0x2c + v];
        int     len = ssv & 0x0f;
        int32_t step = dirx[ssv >> 5] * o.bpp + diry[ssv >> 5] * o.dpitch;
        uint32_t a   = pos * o.unit;

        for (int i = 0; i <= len; i++) {
            if ((ssv & 0x10) && !((mode == 1) && !i) && !((mode == 2) && (i == len)))
                cop_plot(cp, a, o.bpp, 1, o.fgcol, o.bgcol, o.fgcol, 0);
            if (i < len)
                a += step;
        }
        pos = (a / o.unit) & 0x3fffff;
        cop_charge(cp, (uint64_t) (len + 1) * o.bpp * 2);
    }
    cp->cop.regs[0x178] = pos;
    cp->cop.regs[0x179] = pos >> 8;
    cp->cop.regs[0x17a] = pos >> 16;
}

static void
cop_host_line(cyberpro_t *cp)
{
    cop_op_t o;
    int      y = cp->cop.host_y;

    cop_setup(cp, &o);
    o.cmd = cp->cop.host_cmd;
    for (int x = 0; x < cp->cop.host_w; x++) {
        if (cp->cop.host_mono) {
            int bit = (cp->cop.host_buf[x >> 3] >> (7 - (x & 7))) & 1;
            cop_blit_px(cp, &o, x, y, bit, -1);
        } else {
            uint32_t v = 0;
            for (int i = 0; i < o.bpp; i++)
                v |= cp->cop.host_buf[x * o.bpp + i] << (i * 8);
            cop_blit_px(cp, &o, x, y, -1, v);
        }
    }
    cop_charge(cp, (uint64_t) cp->cop.host_w * o.bpp * 2);
}

static void
cop_host_read_fill(cyberpro_t *cp)
{
    cop_op_t o;
    int      y = cp->cop.host_y;

    cop_setup(cp, &o);
    memset(cp->cop.host_buf, 0, cp->cop.host_line_bytes);
    for (int x = 0; x < cp->cop.host_w; x++) {
        int      dx    = o.xdec ? -x : x;
        int      dy    = o.ydec ? -y : y;
        uint32_t saddr = o.src + (int32_t) (dx * o.bpp) + dy * o.spitch;
        uint32_t v     = cop_read_px(cp, saddr, o.bpp);
        for (int i = 0; i < o.bpp; i++)
            cp->cop.host_buf[x * o.bpp + i] = v >> (i * 8);
    }
}

/* One text-out dword: a command, or (after a pixel command for more than 16) the next
   16 pixels in its low word -- IGA168X.DRV's glyph loop (segment 2, 4B3Fh, in Windows 3.1) sends
   pixel counts up to 256 in bits 23:16 that way, leaving the high word as it was. */
static void
cop_text_dword(cyberpro_t *cp, uint32_t d)
{
    cop_op_t o;
    int      n;

    if (cp->cop.text_more > 0) {
        n = MIN(cp->cop.text_more, 16);
        cp->cop.text_more -= n;
    } else {
        switch ((d >> 24) & 0x0f) {
            case 0x4:
                n                  = ((d >> 16) & 0xff) + 1;
                cp->cop.text_more  = MAX(n - 16, 0);
                n                  = MIN(n, 16);
                break;
            case 0x1:
                /* a gap of n pixels, as clear bits (IGA168X.DRV between glyphs whose
                   cells don't touch: 0101xxxx, the low word left from the glyph before) */
                n = ((d >> 16) & 0xff) + 1;
                d = 0;
                break;
            case 0x8:
                cp->cop.host_x = 0;
                cp->cop.host_y++;
                return;
            case 0xf:
                cp->cop.host_dir = 0;
                return;
            default:
                cp_log(cp, "CyberPro CoP: text dword %08X\n", d);
                return;
        }
    }

    /* The stream alone bounds the text: 8 ends a row, Fh all of it. The size registers are
       left as the operation before set them: the width (+60h) by IGA168X.DRV, both by
       IGA2K.DRV (Windows 95) when it draws an icon's mask over a wallpaper, 32 rows with
       the height of the last glyph still in +62h. */
    cop_setup(cp, &o);
    o.cmd = cp->cop.host_cmd;
    for (int i = 0; i < n; i++, cp->cop.host_x++)
        cop_blit_px(cp, &o, cp->cop.host_x, cp->cop.host_y, (i < 16) ? ((d >> (15 - i)) & 1) : 0, -1);
}

static void
cop_host_write(cyberpro_t *cp, uint32_t addr, uint8_t val)
{
    if (cp->cop.host_dir == 3) {
        if (!cp->cop.host_pad || !--cp->cop.host_pad)
            cp->cop.host_dir = 0;
        return;
    }
    if (cp->cop.host_dir != 2)
        return;

    if (cp->cop.host_text) {
        /* The data window takes each dword's bytes by address, in any order: the
           Windows 3.1 driver writes the high word (the command) before the low one. */
        cp->cop.text_dword |= (uint32_t) val << (8 * (addr & 3));
        cp->cop.text_mask |= 1 << (addr & 3);
        if (cp->cop.text_mask == 0x0f) {
            uint32_t d = cp->cop.text_dword;

            cp->cop.text_dword = 0;
            cp->cop.text_mask  = 0;
            cop_text_dword(cp, d);
        }
        return;
    }

    if (cp->log_writes > 0) {
        cp->log_writes--;
        pclog("CyberPro CoP: host data %02X (line %d, byte %d)\n", val, cp->cop.host_y, (int) cp->cop.host_pos);
    }

    cp->cop.host_buf[cp->cop.host_pos++] = val;
    if (cp->cop.host_pos >= cp->cop.host_line_bytes) {
        cop_host_line(cp);
        cp->cop.host_pos = 0;
        if (++cp->cop.host_y >= cp->cop.host_h)
            cp->cop.host_dir = cp->cop.host_pad ? 3 : 0;
    }
}

static uint8_t
cop_host_read(cyberpro_t *cp)
{
    uint8_t ret;

    if (cp->cop.host_dir != 1)
        return 0xff;

    ret = cp->cop.host_buf[cp->cop.host_pos++];
    if (cp->cop.host_pos >= cp->cop.host_line_bytes) {
        cp->cop.host_pos = 0;
        if (++cp->cop.host_y >= cp->cop.host_h)
            cp->cop.host_dir = 0;
        else
            cop_host_read_fill(cp);
    }
    return ret;
}

/* MCLK, from B2h/B3h as the dot clock from B0h/B1h (the BIOS's 83h/1Fh: about 59 MHz). */
static double
cyberpro_mclk(const cyberpro_t *cp)
{
    double mult = (double) cp->ext[0xb2] + 1.0;
    double div  = (double) (cp->ext[0xb3] & 0x1f) + 1.0;
    int    post = (cp->ext[0xb3] >> 6) & 3;
    double f    = (14318180.0 * mult / div) / (double) (1 << post);

    return (f < 20000000.0) ? 20000000.0 : f;
}

/* The engine has done the work already; it reads busy for as long as the command
   would have taken. An estimate (no CyberPro timing data exists): 16 MCLKs to set
   up, then 4 bytes a clock of the 64-bit memory bus for each byte written or read
   (page breaks and refresh take about half its peak). */
static void
cop_charge(cyberpro_t *cp, uint64_t bytes)
{
    double   ns;
    uint64_t t;

    if (!cp->cop_timing)
        return;
    ns = (16.0 + (double) bytes / 4.0) * (1.0e9 / cyberpro_mclk(cp));
    t  = (uint64_t) (ns * cpuclock / 1.0e9); /* tsc counts processor clocks */
    if (cp->cop_busy_until > tsc)
        cp->cop_busy_until += t;
    else
        cp->cop_busy_until = tsc + t;
}

static int
cop_busy(const cyberpro_t *cp)
{
    return cp->cop_timing && (cp->cop_busy_until > tsc);
}

static void
cop_start(cyberpro_t *cp)
{
    cop_op_t o;
    int      host;

    cop_setup(cp, &o);
    host = (o.cmd >> 16) & 3;
    cp->cop.host_text = 0;
    if (!host && ((o.pat == 0x1) || (o.pat == 0x5))) {
        /* Text out: the host sends a stream of dwords (XFree86 igs_accel.h's IGS_TXT_*,
           IGA2K.DRV's mask and glyph loops): bits 27:24 4 = pixels (bits 19:16 the count
           less one, the bits from bit 15 down), 8 = end of row, Fh = end of data. */
        host              = 2;
        cp->cop.host_text = 1;
    }

    cp_log(cp, "CyberPro CoP: cmd %08X op %X %dx%d dst %06X src %06X dp %d sp %d fg %08X bg %08X mix %02X/%02X fmt %d 13C %04X 174 %08X 118 %08X 33 %02X cc %02X/%08X pm %08X\n",
           o.cmd, o.op, o.w, o.h, o.dst, o.src, o.dpitch, o.spitch, o.fgcol, o.bgcol,
           cp->cop.regs[0x48], cp->cop.regs[0x49], cp->cop.regs[0x1c] & 3, cop_reg16(cp, 0x13c), cop_reg32(cp, 0x174), cop_reg32(cp, 0x118), cp->ext[0x33],
           cp->cop.regs[0x4a], cop_reg32(cp, 0x4c), cop_reg32(cp, 0x50));

    cp->cop.host_dir = 0;

    switch (o.op) {
        case 0x8: /* PxBlt */
        case 0x9: /* inverting PxBlt */
        case 0xa: /* area fill */
        case 0xb: /* ternary */
            if (host) {
                cp->cop.host_cmd  = o.cmd;
                cp->cop.host_mono = cp->cop.host_text || !!(o.cmd & 0x00100000);
                cp->cop.host_x    = 0;
                cp->cop.host_y    = 0;
                cp->cop.host_w    = o.w;
                cp->cop.host_h    = o.h;
                cp->cop.host_pos  = 0;
                cp->cop.text_dword = 0;
                cp->cop.text_mask  = 0;
                cp->cop.text_more  = 0;
                /* Mono rows are packed (IGA2K.DRV sends a 6x10 glyph as 10 bytes, 13Ch = 9:
                   the count less one), and only the whole transfer is padded to a dword.
                   Colour rows are whole dwords each: IGA168X.DRV (Windows 3.1, segment 2,
                   12BAh) and IGA2K.DRV (Windows 95, BB0Ah) send (w * bpp + 3) / 4 a row,
                   and Windows 3.1's 18x18 control-menu box came out sheared when packed. */
                /* With +130h bit 4 clear, mono rows are whole dwords too: IGA2K.DRV clears it
                   (segment 1, 84E6h) to blit a mono bitmap from the host -- one dword per row
                   for the bits up to the first byte boundary, then (w + 31) / 32 dwords a row
                   -- and sets it again after; its glyphs go packed with it set. Its reset value
                   is not known: set (cyberpro_reset_regs()), so a driver that never writes it
                   gets packed rows, as everything verified before this did. */
                if (cp->cop.host_mono && !(cp->cop.regs[0x130] & 0x10))
                    cp->cop.host_line_bytes = ((o.w + 31) >> 5) << 2;
                else if (cp->cop.host_mono)
                    cp->cop.host_line_bytes = (o.w + 7) >> 3;
                else
                    cp->cop.host_line_bytes = (o.w * o.bpp + 3) & ~3;
                cp->cop.host_pad = ((cp->cop.host_line_bytes * o.h + 3) & ~3) - (cp->cop.host_line_bytes * o.h);
                if (cp->cop.host_line_bytes > sizeof(cp->cop.host_buf))
                    cp->cop.host_line_bytes = sizeof(cp->cop.host_buf);
                if (host == 1) {
                    cp->cop.host_dir = 1;
                    cop_host_read_fill(cp);
                } else
                    cp->cop.host_dir = 2;
                break;
            }
            for (int y = 0; y < o.h; y++)
                for (int x = 0; x < o.w; x++)
                    cop_blit_px(cp, &o, x, y, -1, -1);
            {
                /* written once; a pixmap source (PxBlt, ternary, a colour tile) read too,
                   and the destination when the mix or ROP needs it */
                int passes = 1;

                if ((o.fg_src == 2) || (o.bg_src == 2) || (o.op == 0xb) || (o.pat == 0x8) || (o.pat == 0x9) || (o.pat == 0xd))
                    passes++;
                if (((cp->cop.regs[0x48] & 0x0f) != 0x3) && ((cp->cop.regs[0x48] & 0x0f) != 0xc) && (cp->cop.regs[0x48] != 0xf0) && (cp->cop.regs[0x48] != 0xcc))
                    passes++;
                if (o.op == 0x9)
                    passes += 2;
                cop_charge(cp, (uint64_t) o.w * o.h * o.bpp * passes);
            }
            if (o.op == 0x9) {
                /* inverting PxBlt: draw, then invert the destination */
                for (int y = 0; y < o.h; y++)
                    for (int x = 0; x < o.w; x++) {
                        uint32_t a = o.dst + (int32_t) ((o.xdec ? -x : x) * o.bpp) + (o.ydec ? -y : y) * o.dpitch;
                        cop_write_px(cp, a, o.bpp, ~cop_read_px(cp, a, o.bpp) & cop_px_mask(o.bpp));
                    }
            }
            break;

        case 0x3: /* line draw read */
        case 0x5: /* line draw write */
            cop_line(cp, &o);
            cop_charge(cp, (uint64_t) o.w * o.bpp * 2);
            break;

        case 0x2: /* step draw read */
        case 0x4: /* step draw write: the vectors come with each write of +2Ch..+2Fh */
            break;

        default:
            cp_log(cp, "CyberPro CoP: unhandled operation %X (cmd %08X)\n", o.op, o.cmd);
            break;
    }
}

static void
cop_reset(cyberpro_t *cp)
{
    cp->cop.host_dir   = 0;
    cp->cop_busy_until = 0;
    cp->cop.regs[0x50] = cp->cop.regs[0x51] = cp->cop.regs[0x52] = cp->cop.regs[0x53] = 0xff;
}

static uint8_t
cop_readb(cyberpro_t *cp, uint32_t reg)
{
    uint8_t ret;

    reg &= 0x3ff;
    if (reg == 0x11) {
        /* Status: bit 7 busy (cyber2000fb), bit 6 ready for a command -- IGA2K.DRV waits
           for bit 6 set and bits 2:0 clear before each one (CS 0317:80BA in Windows 95). */
        ret = ((cp->cop.host_dir == 1) || (cp->cop.host_dir == 2) || cop_busy(cp)) ? 0x80 : 0x40;
    }
    else
        ret = cp->cop.regs[reg];
    if ((reg != 0x11) && (cp->log_reads > 0)) {
        cp->log_reads--;
        pclog("CyberPro CoP: read %03X = %02X\n", reg, ret);
    }
    return ret;
}

static void
cop_writeb(cyberpro_t *cp, uint32_t reg, uint8_t val)
{
    reg &= 0x3ff;
    if (reg == 0x11) {
        /* control: a write ends a pending host transfer (and cyber2000fb's write of 0
           after a timed-out wait resets the engine) */
        cp->cop.host_dir = 0;
        if (!val)
            cp->cop_busy_until = 0;
        cp->cop.regs[0x11] = val;
        return;
    }
    if (cp->log_writes > 0) {
        cp->log_writes--;
        pclog("CyberPro CoP: write %03X = %02X\n", reg, val);
    }
    cp->cop.regs[reg] = val;
    if (reg == 0x170)
        cp->cop.tile_row = (val >> 3) & 7;
    else if (reg == 0x7a)
        cp->cop.tile_row = val & 7;
    if (reg == 0x7f)
        cop_start(cp);
    else if ((reg == 0x2f) && ((((cp->cop.regs[0x7f] & 0x0f) == 0x2) || ((cp->cop.regs[0x7f] & 0x0f) == 0x4))))
        cop_step_draw(cp);
}

/* ------------------------------------------------------------------------ */
/* Memory windows                                                           */
/* ------------------------------------------------------------------------ */

static void
cyberpro_log_mmio_read(cyberpro_t *cp, uint32_t off)
{
    if ((cp->log_reads > 0) && (off >= 0x10000) && ((off < 0xbf000) || (off >= 0xc0000))) {
        cp->log_reads--;
        pclog("CyberPro: MMIO read %06X\n", off);
    }
}

static uint8_t
cyberpro_mmio_readb(cyberpro_t *cp, uint32_t off)
{
    cyberpro_log_mmio_read(cp, off);
    if (off < 0x10000)
        return cyberpro_in(off, cp);
    if ((off >= 0xbf000) && (off < 0xc0000))
        return cop_readb(cp, off - 0xbf000);
    if ((off >= 0xbc000) && (off < 0xbf000))
        return cp->mmio_ext[off - 0xbc000];
    return 0xff;
}

static void
cyberpro_mmio_writeb(cyberpro_t *cp, uint32_t off, uint8_t val)
{
    if (off < 0x10000) {
        cyberpro_out(off, val, cp);
        return;
    }
    if ((off >= 0xbf000) && (off < 0xc0000)) {
        cop_writeb(cp, off - 0xbf000, val);
        return;
    }
    if ((off >= 0xbc000) && (off < 0xbf000)) {
        cp->mmio_ext[off - 0xbc000] = val;
        if (off == 0xbc08c)
            cyberpro_bm_control(cp, val);
        else if ((off >= 0xbc000) && (off < 0xbc100))
            cp_log(cp, "CyberPro: bus master register %06X = %02X\n", off, val);
        return;
    }
    cp_log(cp, "CyberPro: MMIO write %06X = %02X\n", off, val);
}

static int
cyberpro_host_target(const cyberpro_t *cp, int seg)
{
    if (!cp->cop.host_dir)
        return 0;
    return !(cp->ext[0x33] & (seg ? BIU_SEG2MEM : BIU_LIN2MEM));
}

/* The frame buffer window on the new core. Past the fitted memory (through the 8 MB decode)
   bytes read FFh and writes are lost, as the old path has it: the BIOS sizes memory so. */
static int
cyberpro_core_lin_past(const cyberpro_t *cp, uint32_t off)
{
    return (off & cp->svga.decode_mask) >= cp->svga.vram_max;
}

static uint8_t
cyberpro_core_lin_read(cyberpro_t *cp, uint32_t off)
{
    cycles -= video_timing_get(&cp->svga.timing)->read_b;
    if (cyberpro_core_lin_past(cp, off))
        return 0xff;
    return vgacore_read_at(&cp->svga, off);
}

static uint8_t
cyberpro_linear_readb(uint32_t addr, void *priv)
{
    cyberpro_t *cp  = (cyberpro_t *) priv;
    uint32_t    off = addr - cp->linear_base;

    if (off >= CP_MMIO_OFFSET)
        return cyberpro_mmio_readb(cp, off - CP_MMIO_OFFSET);
    if (cyberpro_host_target(cp, 0) && (cp->cop.host_dir == 1))
        return cop_host_read(cp);
    return cp->core ? cyberpro_core_lin_read(cp, off) : svga_read_linear(off, &cp->svga);
}

static uint16_t
cyberpro_linear_readw(uint32_t addr, void *priv)
{
    cyberpro_t *cp  = (cyberpro_t *) priv;
    uint32_t    off = addr - cp->linear_base;

    if ((off >= CP_MMIO_OFFSET) || cyberpro_host_target(cp, 0))
        return cyberpro_linear_readb(addr, priv) | (cyberpro_linear_readb(addr + 1, priv) << 8);
    if (cp->core)
        return cyberpro_core_lin_read(cp, off) | (cyberpro_core_lin_read(cp, off + 1) << 8);
    return svga_readw_linear(off, &cp->svga);
}

static uint32_t
cyberpro_linear_readl(uint32_t addr, void *priv)
{
    cyberpro_t *cp  = (cyberpro_t *) priv;
    uint32_t    off = addr - cp->linear_base;

    if ((off >= CP_MMIO_OFFSET) || cyberpro_host_target(cp, 0))
        return cyberpro_linear_readw(addr, priv) | (cyberpro_linear_readw(addr + 2, priv) << 16);
    if (cp->core) {
        if (cyberpro_core_lin_past(cp, off + 3))
            return cyberpro_core_lin_read(cp, off) | (cyberpro_core_lin_read(cp, off + 1) << 8) |
                   (cyberpro_core_lin_read(cp, off + 2) << 16) | ((uint32_t) cyberpro_core_lin_read(cp, off + 3) << 24);
        cycles -= video_timing_get(&cp->svga.timing)->read_l;
        return vgacore_readl_at(&cp->svga, off);
    }
    return svga_readl_linear(off, &cp->svga);
}

static void
cyberpro_linear_writeb(uint32_t addr, uint8_t val, void *priv)
{
    cyberpro_t *cp  = (cyberpro_t *) priv;
    uint32_t    off = addr - cp->linear_base;

    if (off >= CP_MMIO_OFFSET) {
        cyberpro_mmio_writeb(cp, off - CP_MMIO_OFFSET, val);
        return;
    }
    if (cyberpro_host_target(cp, 0)) {
        cop_host_write(cp, off, val);
        return;
    }
    if (cp->cop.host_dir && (cp->log_writes > 0)) {
        cp->log_writes--;
        pclog("CyberPro: linear write %06X = %02X during a host transfer\n", off, val);
    }
    if (cp->log_lin > 0) {
        cp->log_lin--;
        pclog("CyberPro: lin %06X = %02X\n", off, val);
    }
    if (cp->core) {
        cycles -= video_timing_get(&cp->svga.timing)->write_b;
        if (!cyberpro_core_lin_past(cp, off))
            vgacore_write_at(&cp->svga, off, val);
    } else
        svga_write_linear(off, val, &cp->svga);
}

static void
cyberpro_linear_writew(uint32_t addr, uint16_t val, void *priv)
{
    cyberpro_t *cp  = (cyberpro_t *) priv;
    uint32_t    off = addr - cp->linear_base;

    if ((off >= CP_MMIO_OFFSET) || cyberpro_host_target(cp, 0)) {
        cyberpro_linear_writeb(addr, val & 0xff, priv);
        cyberpro_linear_writeb(addr + 1, val >> 8, priv);
        return;
    }
    if (cp->log_lin > 0) {
        cp->log_lin--;
        pclog("CyberPro: linw %06X = %04X\n", off, val);
    }
    if (cp->core) {
        cycles -= video_timing_get(&cp->svga.timing)->write_w;
        if (!cyberpro_core_lin_past(cp, off + 1))
            vgacore_writew_at(&cp->svga, off, val);
        else if (!cyberpro_core_lin_past(cp, off))
            vgacore_write_at(&cp->svga, off, val & 0xff);
    } else
        svga_writew_linear(off, val, &cp->svga);
}

static void
cyberpro_linear_writel(uint32_t addr, uint32_t val, void *priv)
{
    cyberpro_t *cp  = (cyberpro_t *) priv;
    uint32_t    off = addr - cp->linear_base;

    if ((off >= CP_MMIO_OFFSET) || cyberpro_host_target(cp, 0)) {
        cyberpro_linear_writew(addr, val & 0xffff, priv);
        cyberpro_linear_writew(addr + 2, val >> 16, priv);
        return;
    }
    if (cp->log_lin > 0) {
        cp->log_lin--;
        pclog("CyberPro: linl %06X = %08X\n", off, val);
    }
    if (cp->core) {
        cycles -= video_timing_get(&cp->svga.timing)->write_l;
        if (!cyberpro_core_lin_past(cp, off + 3))
            vgacore_writel_at(&cp->svga, off, val);
        else
            for (int i = 0; i < 4; i++)
                if (!cyberpro_core_lin_past(cp, off + i))
                    vgacore_write_at(&cp->svga, off + i, val >> (i * 8));
    } else
        svga_writel_linear(off, val, &cp->svga);
}

/* The legacy A0000h window: VGA memory, or the engine's host data during a host
   transfer (SEG2MEM clear). */
static uint8_t
cyberpro_seg_readb(uint32_t addr, void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    if (cyberpro_host_target(cp, 1) && (cp->cop.host_dir == 1))
        return cop_host_read(cp);
    return cp->core ? vgacore_read(addr, &cp->svga) : svga_read(addr, &cp->svga);
}

static uint16_t
cyberpro_seg_readw(uint32_t addr, void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    if (cyberpro_host_target(cp, 1))
        return cyberpro_seg_readb(addr, priv) | (cyberpro_seg_readb(addr + 1, priv) << 8);
    return cp->core ? vgacore_readw(addr, &cp->svga) : svga_readw(addr, &cp->svga);
}

static uint32_t
cyberpro_seg_readl(uint32_t addr, void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    if (cyberpro_host_target(cp, 1))
        return cyberpro_seg_readw(addr, priv) | (cyberpro_seg_readw(addr + 2, priv) << 16);
    return cp->core ? vgacore_readl(addr, &cp->svga) : svga_readl(addr, &cp->svga);
}

static void
cyberpro_seg_writeb(uint32_t addr, uint8_t val, void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    if (cyberpro_host_target(cp, 1)) {
        cop_host_write(cp, addr, val);
        return;
    }
    if (cp->cop.host_dir && (cp->log_writes > 0)) {
        cp->log_writes--;
        pclog("CyberPro: segment write %05X = %02X during a host transfer\n", addr, val);
    }
    if (cp->core)
        vgacore_write(addr, val, &cp->svga);
    else
        svga_write(addr, val, &cp->svga);
}

static void
cyberpro_seg_writew(uint32_t addr, uint16_t val, void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    if (cyberpro_host_target(cp, 1)) {
        cop_host_write(cp, addr, val & 0xff);
        cop_host_write(cp, addr + 1, val >> 8);
        return;
    }
    if (cp->core)
        vgacore_writew(addr, val, &cp->svga);
    else
        svga_writew(addr, val, &cp->svga);
}

static void
cyberpro_seg_writel(uint32_t addr, uint32_t val, void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    if (cyberpro_host_target(cp, 1)) {
        for (int i = 0; i < 4; i++)
            cop_host_write(cp, addr + i, val >> (i * 8));
        return;
    }
    if (cp->core)
        vgacore_writel(addr, val, &cp->svga);
    else
        svga_writel(addr, val, &cp->svga);
}

/* The engine in the legacy window (3CF/33 bit 2): AF000h or BF000h (bit 3), the
   register offset in the low 10 bits (the guide's 1 KB at xFC00h, XFree86's xF000h). */
static uint8_t
cyberpro_cop_readb(uint32_t addr, void *priv)
{
    return cop_readb((cyberpro_t *) priv, addr & 0x3ff);
}

static uint16_t
cyberpro_cop_readw(uint32_t addr, void *priv)
{
    return cyberpro_cop_readb(addr, priv) | (cyberpro_cop_readb(addr + 1, priv) << 8);
}

static uint32_t
cyberpro_cop_readl(uint32_t addr, void *priv)
{
    return cyberpro_cop_readw(addr, priv) | (cyberpro_cop_readw(addr + 2, priv) << 16);
}

static void
cyberpro_cop_writeb(uint32_t addr, uint8_t val, void *priv)
{
    cop_writeb((cyberpro_t *) priv, addr & 0x3ff, val);
}

static void
cyberpro_cop_writew(uint32_t addr, uint16_t val, void *priv)
{
    cyberpro_cop_writeb(addr, val & 0xff, priv);
    cyberpro_cop_writeb(addr + 1, val >> 8, priv);
}

static void
cyberpro_cop_writel(uint32_t addr, uint32_t val, void *priv)
{
    cyberpro_cop_writew(addr, val & 0xffff, priv);
    cyberpro_cop_writew(addr + 2, val >> 16, priv);
}

static void
cyberpro_recalcmapping(cyberpro_t *cp)
{
    svga_t *svga = &cp->svga;
    uint8_t biu  = cp->ext[0x33];

    if (!(cp->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&cp->linear_mapping);
        mem_mapping_disable(&cp->cop_mapping);
        return;
    }

    if (biu & BIU_DISABSEG)
        mem_mapping_disable(&svga->mapping);
    else {
        switch (svga->gdcreg[6] & 0x0c) {
            case 0x0: /*128k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                break;
            case 0x4: /*64k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                break;
            case 0x8: /*32k at B0000*/
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            case 0xc: /*32k at B8000*/
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            default:
                break;
        }
    }

    if (cp->linear_base && (biu & BIU_LINEAREN))
        mem_mapping_set_addr(&cp->linear_mapping, cp->linear_base, CP_LINEAR_SIZE);
    else
        mem_mapping_disable(&cp->linear_mapping);

    if (biu & BIU_COPREN)
        mem_mapping_set_addr(&cp->cop_mapping, (biu & BIU_COPASELB) ? 0xbf000 : 0xaf000, 0x1000);
    else
        mem_mapping_disable(&cp->cop_mapping);

    cyberpro_recalcbanks(cp);
}

/* ------------------------------------------------------------------------ */
/* Extended registers                                                       */
/* ------------------------------------------------------------------------ */

static uint8_t cyberpro_ext_read_(cyberpro_t *cp, uint8_t idx);

static uint8_t
cyberpro_ext_read(cyberpro_t *cp, uint8_t idx)
{
    uint8_t ret = cyberpro_ext_read_(cp, idx);

    if (cp->log_reads > 0) {
        cp->log_reads--;
        pclog("CyberPro: ext read %02X = %02X\n", idx, ret);
    }
    return ret;
}

static uint8_t
cyberpro_ext_read_(cyberpro_t *cp, uint8_t idx)
{
    svga_t *svga = &cp->svga;

    if ((idx >= 0x40) && (idx <= 0x4f)) {
        uint8_t ret = cp->ext_bank[cp->ext[0xfa] & 7][idx & 0x0f];

        /* Bank 3, 43h bit 7: the capture port's vertical sync: the Windows
           capture drivers count ten of its pulses after they program the port, before
           they let the capture run. High for the source's vertical blanking, 1/12 of a
           field. */
        if (((cp->ext[0xfa] & 7) == 3) && (idx == 0x43) && cp->vin) {
            ret &= 0x7f;
            if (timer_get_remaining_us(&cp->vin_timer) > (vinput_field_period(cp->vin) * 11.0 / 12.0))
                ret |= 0x80;
        }
        return ret;
    }

    if ((idx >= 0xb0) && (idx <= 0xb2) && (cp->ext[0xbf] & 0x01)) {
        uint8_t ret = cp->ext_xb[idx - 0xb0];
        if (idx == 0xb0) {
            /* DDC (cyber2000fb's DDC_REG): bit 2 SCL in, bit 6 SDA in */
            ret &= ~0x44;
            if (i2c_gpio_get_scl(cp->i2c))
                ret |= 0x04;
            if (i2c_gpio_get_sda(cp->i2c))
                ret |= 0x40;
        }
        return ret;
    }

    switch (idx) {
        case 0x18:
        case 0x19: {
            int vc = svga->vc;

            if (cp->core) {
                int hc;

                vgacore_beam(svga, &hc, &vc);
            }
            return (idx == 0x18) ? (vc & 0xff) : ((vc >> 8) & 0x07);
        }
        case 0x35:
            return cp->linear_base >> 24;
        case 0x73:
            return cp->ext[0x73] & 0x7e; /* FIFO under/overflow status clear */
        case 0x91:
            return 0xa1;
        case 0x92:
            return cp->chip; /* XFree86 igs_driver.c: 2000 = 7, 2010 = 8 */
        case 0x9d:
            /* bit 7 PCIMST: the PCI command's bus master bit */
            return (cp->ext[0x9d] & 0x0f) | ((cp->pci_regs[PCI_REG_COMMAND] & 0x04) ? 0x80 : 0x00);
        case 0xe5:
            /* bit 1 capture frozen, 2 odd frame captured, 3 first line after VGT, 4 odd
               frame, 5 the video interrupt (EXT_ROM_UCB4GH_*) */
            return (cp->ext[0xe5] & 0x01) | (cp->cap_frozen ? 0x02 : 0x00) | (cp->cap_odd ? 0x14 : 0x00) |
                   (cp->vid_irq ? 0x20 : 0x00);
        case 0x93:
            return 0x00;
        case 0xbe:
            /* Bits 6 and 5 are monitor sense: the BIOS samples them 16 times at POST (C000:02FE)
               and with both clear takes the screen for missing, writes CBh to FBh and drives the TV
               instead -- IGA2K.DRV's ValidateMode then offers only 640-wide modes. Both set is a
               colour CRT. */
            return cp->ext[0xbe] | 0x60;
        case 0xb6: {
            /* latch 2: the video I2C bus (cyber2000fb's EXT_LATCH2: 4/6 SCL/SDA
               written, 0 pulls low; 5/7 the lines), where a decoder sits */
            return (cp->ext[0xb6] & 0x5f) | (i2c_gpio_get_scl(cp->i2c_vid) ? 0x20 : 0x00) |
                   (i2c_gpio_get_sda(cp->i2c_vid) ? 0x80 : 0x00);
        }
        default:
            break;
    }
    return cp->ext[idx];
}

static void
cyberpro_ext_write(cyberpro_t *cp, uint8_t idx, uint8_t val)
{
    svga_t *svga = &cp->svga;
    uint8_t old  = cp->ext[idx];

    if (cp->log_writes > 0) {
        cp->log_writes--;
        pclog("CyberPro: ext write %02X = %02X @%04X:%08X\n", idx, val, CS, cpu_state.pc);
    }

    if ((idx >= 0x40) && (idx <= 0x4f)) {
        cp->ext_bank[cp->ext[0xfa] & 7][idx & 0x0f] = val;
        return;
    }
    if (cp->core)
        vgacore_catch_up(svga);

    if ((idx >= 0xb0) && (idx <= 0xb2) && (cp->ext[0xbf] & 0x01)) {
        cp->ext_xb[idx - 0xb0] = val;
        if (idx == 0xb0) /* bits 0 (SCL) and 4 (SDA) pull the line low */
            i2c_gpio_set(cp->i2c, !(val & 0x01), !(val & 0x10));
        return;
    }

    switch (idx) {
        case 0x18:
        case 0x19:
        case 0x35:
        case 0x91:
        case 0x92:
        case 0x93:
            return; /* read only */
        default:
            break;
    }

    cp->ext[idx] = val;
    if (idx == 0xb6) /* Beige: the video I2C bus */
        i2c_gpio_set(cp->i2c_vid, !!(val & 0x10), !!(val & 0x40));

    switch (idx) {
        case 0x10:
        case 0x11:
        case 0x14:
        case 0x15:
        case 0x77:
        case 0xb0:
        case 0xb1:
        case 0xb9:
        case 0xba:
            if (old != val)
                svga_recalctimings(svga);
            break;

        case 0x30:
        case 0x33:
            cyberpro_recalcmapping(cp);
            break;

        case 0x31:
        case 0x32:
            cyberpro_recalcbanks(cp);
            break;

        case 0x50:
        case 0x51:
        case 0x52:
        case 0x53:
        case 0x54:
        case 0x55:
        case 0x7e:
        case 0x7f:
            cyberpro_update_cursor(cp);
            break;

        case 0x56:
            if (val & 0x08)
                cop_reset(cp);
            cyberpro_update_cursor(cp);
            break;

        case 0x12:
            cyberpro_update_irq(cp);
            break;

        case 0xea:
            /* clearing bit 6 acknowledges the video interrupt (inferred) */
            if (!(val & 0x40) && cp->vid_irq) {
                cp->vid_irq = 0;
                cyberpro_update_irq(cp);
            }
            break;

        case 0xe5:
            /* a write acknowledges it too (inferred) */
            cp->ext[0xe5] = old;
            if (cp->vid_irq) {
                cp->vid_irq = 0;
                cyberpro_update_irq(cp);
            }
            break;

        case 0xe8:
            if (val & 0x04) /* asynchronous freeze: at once */
                cp->cap_frozen = 1;
            else if (!(val & 0x08) && !(cp->ext[0xa5] & 0x80))
                cp->cap_frozen = 0;
            if ((val ^ old) && cp->log)
                pclog("CyberPro: capture control E8 = %02X (E9 %02X EA %02X A4 %02X)\n", val, cp->ext[0xe9], cp->ext[0xea], cp->ext[0xa4]);
            break;

        case 0xac:
            /* bits 3, 4 and 6 are status; bit 5 clears the flip status, bit 7 clear the
               flip request */
            val = (val & ~0x58) | (old & 0x58);
            if (val & 0x20)
                val &= ~0x30;
            if (!(val & 0x80))
                val &= ~0x40;
            cp->ext[0xac] = val;
            break;

        case 0xdc:
            if ((old ^ val) & 0x80) {
                cyberpro_redraw(cp);
                cp_log(cp, "CyberPro: video window %s\n", (val & 0x80) ? "on" : "off");
            }
            break;

        default:
            if ((idx >= 0x12) && (idx <= 0x3f))
                break;
            if ((idx >= 0x57) && (idx <= 0x5c))
                break;
            if ((idx >= 0x70) && (idx <= 0x7f))
                break;
            if ((idx >= 0xb2) && (idx <= 0xbf))
                break;
            if ((idx >= 0x94) && (idx <= 0x97))
                break;
            cp_log(cp, "CyberPro: ext %02X = %02X @%04X:%08X\n", idx, val, CS, cpu_state.pc);
            break;
    }
}

/* ------------------------------------------------------------------------ */
/* I/O                                                                      */
/* ------------------------------------------------------------------------ */

/* A CRTC port where the Misc Output register puts it. */
static int
cyberpro_crtc_port(const svga_t *svga, uint16_t addr, uint16_t port)
{
    return addr == ((svga->miscout & 1) ? port : (port ^ 0x60));
}

/* The ports on the new core: the VGA's go to the core (which decodes 3Bx/3Dx by the Misc
   Output register itself); the CyberPro's own are the old path's. */
static void
cyberpro_core_out(cyberpro_t *cp, uint16_t addr, uint8_t val)
{
    svga_t *svga = &cp->svga;
    uint8_t old;

    switch (addr) {
        case 0x102:
            cp->port_102 = val;
            return;
        case 0x46e8:
            cp->port_46e8 = val;
            return;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (!(cp->ext[0x56] & 0x04))
                break;
            /* The hidden RAMDAC control and the sprite's two colours. */
            vgacore_catch_up(svga);
            switch (addr) {
                case 0x3c6:
                    old             = cp->ramdac_ctrl;
                    cp->ramdac_ctrl = val;
                    vgacore_set_ramdac_type(svga, (val & RAMDAC_DAC8BIT) ? RAMDAC_8BIT : RAMDAC_6BIT);
                    if ((old ^ val) & RAMDAC_BYPASS)
                        svga_recalctimings(svga);
                    vgacore_invalidate(svga);
                    break;
                case 0x3c7:
                    cp->cur_pal_r_idx = val & 1;
                    cp->cur_pal_r_pos = 0;
                    break;
                case 0x3c8:
                    cp->cur_pal_w_idx = val & 1;
                    cp->cur_pal_w_pos = 0;
                    break;
                default:
                    cp->cur_pal[cp->cur_pal_w_idx][cp->cur_pal_w_pos] = val;
                    if (++cp->cur_pal_w_pos == 3) {
                        cp->cur_pal_w_pos = 0;
                        cp->cur_pal_w_idx ^= 1;
                    }
                    break;
            }
            return;

        case 0x3b4:
        case 0x3d4:
            /* The core keeps six index bits; the card's own registers from 40h are not
               the VGA's again (the BIOS clears 44h and 45h). */
            if (cyberpro_crtc_port(svga, addr, 0x3d4))
                cp->crtc_idx = val;
            break;
        case 0x3b5:
        case 0x3d5:
            if ((cp->crtc_idx >= 0x40) && cyberpro_crtc_port(svga, addr, 0x3d5)) {
                cp->crtc_ext[cp->crtc_idx] = val;
                return;
            }
            break;

        case 0x3ce:
            /* The core keeps the VGA's four index bits; the extended registers
               need all eight. */
            cp->gr_idx = val;
            break;
        case 0x3cf:
            if (cp->gr_idx >= 0x10) {
                cyberpro_ext_write(cp, cp->gr_idx, val);
                return;
            }
            break;

        default:
            break;
    }

    vgacore_out(addr, val, svga);
    /* The core places the A0000h window by GR06 and the Misc Output register; the
       BIU's segment disable and PCI's memory enable come on top. */
    if ((addr == 0x3c2) || ((addr == 0x3cf) && (cp->gr_idx == 0x06)))
        cyberpro_recalcmapping(cp);
}

static uint8_t
cyberpro_core_in(cyberpro_t *cp, uint16_t addr)
{
    svga_t *svga = &cp->svga;
    uint8_t ret;

    switch (addr) {
        case 0x102:
            return cp->port_102;
        case 0x46e8:
            return cp->port_46e8;

        case 0x3c6:
            if (cp->ext[0x56] & 0x04)
                return cp->ramdac_ctrl;
            break;
        case 0x3c9:
            if (cp->ext[0x56] & 0x04) {
                ret = cp->cur_pal[cp->cur_pal_r_idx][cp->cur_pal_r_pos];
                if (++cp->cur_pal_r_pos == 3) {
                    cp->cur_pal_r_pos = 0;
                    cp->cur_pal_r_idx ^= 1;
                }
                return ret;
            }
            break;

        case 0x3b4:
        case 0x3d4:
            if ((cp->crtc_idx >= 0x40) && cyberpro_crtc_port(svga, addr, 0x3d4))
                return cp->crtc_idx;
            break;
        case 0x3b5:
        case 0x3d5:
            if ((cp->crtc_idx >= 0x40) && cyberpro_crtc_port(svga, addr, 0x3d5))
                return cp->crtc_ext[cp->crtc_idx];
            break;

        case 0x3ce:
            return cp->gr_idx;
        case 0x3cf:
            if (cp->gr_idx >= 0x10)
                return cyberpro_ext_read(cp, cp->gr_idx);
            break;

        default:
            break;
    }

    return vgacore_in(addr, svga);
}

static void
cyberpro_out(uint16_t addr, uint8_t val, void *priv)
{
    cyberpro_t *cp   = (cyberpro_t *) priv;
    svga_t     *svga = &cp->svga;
    uint8_t     old;

    if (cp->core) {
        cyberpro_core_out(cp, addr, val);
        return;
    }
    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x102:
            cp->port_102 = val;
            return;
        case 0x46e8:
            cp->port_46e8 = val;
            return;

        case 0x3c6:
            if (cp->ext[0x56] & 0x04) {
                old             = cp->ramdac_ctrl;
                cp->ramdac_ctrl = val;
                svga_set_ramdac_type(svga, (val & RAMDAC_DAC8BIT) ? RAMDAC_8BIT : RAMDAC_6BIT);
                if ((old ^ val) & RAMDAC_BYPASS) {
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                }
                return;
            }
            break;
        case 0x3c7:
            if (cp->ext[0x56] & 0x04) {
                cp->cur_pal_r_idx = val & 1;
                cp->cur_pal_r_pos = 0;
                return;
            }
            break;
        case 0x3c8:
            if (cp->ext[0x56] & 0x04) {
                cp->cur_pal_w_idx = val & 1;
                cp->cur_pal_w_pos = 0;
                return;
            }
            break;
        case 0x3c9:
            if (cp->ext[0x56] & 0x04) {
                cp->cur_pal[cp->cur_pal_w_idx][cp->cur_pal_w_pos] = val;
                if (++cp->cur_pal_w_pos == 3) {
                    cp->cur_pal_w_pos = 0;
                    cp->cur_pal_w_idx ^= 1;
                }
                return;
            }
            break;

        case 0x3cf:
            if (svga->gdcaddr >= 0x10) {
                cyberpro_ext_write(cp, svga->gdcaddr, val);
                return;
            }
            if (svga->gdcaddr == 0x06) {
                old = svga->gdcreg[6];
                svga_out(addr, val, svga);
                if ((old ^ val) & 0x0c)
                    cyberpro_recalcmapping(cp);
                return;
            }
            break;

        case 0x3d4:
            svga->crtcreg = val;
            return;
        case 0x3d5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (svga->crtcreg == 0x11)
                svga_vert_int_crtc_write(svga); /* bit 4 clear clears the retrace interrupt */
            if (old != val) {
                if ((svga->crtcreg < 0x0e) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                        if (cp->ext[0x10] & 0x10)
                            svga->memaddr_latch |= (cp->ext[0x10] & 0x0f) << 16;
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
cyberpro_in(uint16_t addr, void *priv)
{
    cyberpro_t *cp   = (cyberpro_t *) priv;
    svga_t     *svga = &cp->svga;
    uint8_t     ret;

    if (cp->core)
        return cyberpro_core_in(cp, addr);
    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x102:
            return cp->port_102;
        case 0x46e8:
            return cp->port_46e8;

        case 0x3c6:
            if (cp->ext[0x56] & 0x04)
                return cp->ramdac_ctrl;
            break;
        case 0x3c9:
            if (cp->ext[0x56] & 0x04) {
                ret = cp->cur_pal[cp->cur_pal_r_idx][cp->cur_pal_r_pos];
                if (++cp->cur_pal_r_pos == 3) {
                    cp->cur_pal_r_pos = 0;
                    cp->cur_pal_r_idx ^= 1;
                }
                return ret;
            }
            break;

        case 0x3cf:
            if (svga->gdcaddr >= 0x10)
                return cyberpro_ext_read(cp, svga->gdcaddr);
            break;

        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            switch (svga->crtcreg) {
                case 0x24: /* attribute toggle readback */
                    return svga->attrff ? 0x80 : 0x00;
                case 0x26: /* attribute index readback */
                    return svga->attraddr | (svga->attr_palette_enable ? 0x20 : 0x00);
                default:
                    break;
            }
            return svga->crtc[svga->crtcreg];

        default:
            break;
    }

    return svga_in(addr, svga);
}

static void
cyberpro_io_remove(cyberpro_t *cp)
{
    if (!cp->io_on)
        return;
    io_removehandler(0x03c0, 0x0020, cyberpro_in, NULL, NULL, cyberpro_out, NULL, NULL, cp);
    if (cp->core)
        io_removehandler(0x03b0, 0x0010, cyberpro_in, NULL, NULL, cyberpro_out, NULL, NULL, cp);
    io_removehandler(0x0102, 0x0001, cyberpro_in, NULL, NULL, cyberpro_out, NULL, NULL, cp);
    io_removehandler(0x46e8, 0x0001, cyberpro_in, NULL, NULL, cyberpro_out, NULL, NULL, cp);
    cp->io_on = 0;
}

static void
cyberpro_io_set(cyberpro_t *cp)
{
    cyberpro_io_remove(cp);
    io_sethandler(0x03c0, 0x0020, cyberpro_in, NULL, NULL, cyberpro_out, NULL, NULL, cp);
    if (cp->core) /* the core decodes the monochrome ports itself */
        io_sethandler(0x03b0, 0x0010, cyberpro_in, NULL, NULL, cyberpro_out, NULL, NULL, cp);
    io_sethandler(0x0102, 0x0001, cyberpro_in, NULL, NULL, cyberpro_out, NULL, NULL, cp);
    io_sethandler(0x46e8, 0x0001, cyberpro_in, NULL, NULL, cyberpro_out, NULL, NULL, cp);
    cp->io_on = 1;
}

/* ------------------------------------------------------------------------ */
/* PCI                                                                      */
/* ------------------------------------------------------------------------ */

static uint8_t
cyberpro_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const cyberpro_t *cp = (cyberpro_t *) priv;

    switch (addr) {
        case 0x00:
            return 0xea;
        case 0x01:
            return 0x10;
        case 0x02:
            return cp->device_id & 0xff;
        case 0x03:
            return cp->device_id >> 8;
        case PCI_REG_COMMAND:
            return cp->pci_regs[PCI_REG_COMMAND];
        case 0x05:
            return cp->pci_regs[0x05];
        case 0x06:
            return 0x00;
        case 0x07:
            return 0x02; /* medium DEVSEL */
        case 0x08:
            return 0x00;
        case 0x09:
            return 0x00;
        case 0x0a:
            return 0x00;
        case 0x0b:
            return 0x03;
        case 0x10:
        case 0x11:
        case 0x12:
            return 0x00;
        case 0x13:
            return cp->linear_base >> 24;
        case 0x30:
            return cp->pci_regs[0x30] & 0x01;
        case 0x31:
            return 0x00;
        case 0x32:
            return cp->pci_regs[0x32];
        case 0x33:
            return cp->pci_regs[0x33];
        case 0x3c:
            return cp->int_line;
        case 0x3d:
            return PCI_INTA;
        default:
            break;
    }
    return 0x00;
}

static void
cyberpro_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    switch (addr) {
        case PCI_REG_COMMAND:
            cp->pci_regs[PCI_REG_COMMAND] = val & 0x27;
            if (val & PCI_COMMAND_IO)
                cyberpro_io_set(cp);
            else
                cyberpro_io_remove(cp);
            cyberpro_recalcmapping(cp);
            break;
        case 0x05:
            cp->pci_regs[0x05] = val & 0x01;
            break;
        case 0x13:
            cp->linear_base = val << 24;
            cyberpro_recalcmapping(cp);
            break;
        case 0x30:
        case 0x32:
        case 0x33:
            cp->pci_regs[addr] = val;
            if (cp->pci_regs[0x30] & 0x01) {
                uint32_t biosaddr = (cp->pci_regs[0x32] << 16) | (cp->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&cp->bios_rom.mapping, biosaddr, 0x8000);
            } else
                mem_mapping_disable(&cp->bios_rom.mapping);
            break;
        case 0x3c:
            cp->int_line = val;
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------ */
/* Device                                                                   */
/* ------------------------------------------------------------------------ */

static void
cyberpro_reset_regs(cyberpro_t *cp)
{
    uint8_t memsz;

    memset(cp->ext, 0, sizeof(cp->ext));
    memset(cp->ext_bank, 0, sizeof(cp->ext_bank));

    switch (cp->vram_size >> 20) {
        case 1:
            memsz = 0x00;
            break;
        case 2:
            memsz = 0x01;
            break;
        default:
            memsz = 0x02;
            break;
    }

    cp->ext[0x30] = memsz;                                     /* linear size follows memory */
    cp->ext[0x71] = 0x00;                                      /* parallel DRAM */
    cp->ext[0x72] = memsz | ((cp->vram_size >= (2 << 20)) ? 0x04 : 0x00); /* size, 64-bit bus */
    cp->ext[0x74] = 0x0b;
    cp->ext[0x75] = 0x17;
    cp->ext[0xb0] = 0xd2;                                      /* ~25.18 MHz */
    cp->ext[0xb1] = 0x9d;
    cp->ext[0xb2] = 0x83;                                      /* MCLK */
    cp->ext[0xb3] = 0x1f;
    cp->ext[0xb6] = 0x50;                                      /* I2C enables high (off) */
    cp->ext[0xb7] = 0x80;                                      /* PCI, feature connector */
    cp->ext[0x7e] = ((cp->vram_size - 1024) >> 10) & 0xff;     /* sprite in the last 1 KB */
    cp->ext[0x7f] = ((cp->vram_size - 1024) >> 18) & 0x0f;
    cp->ext[0xd2] = 0x08;                                      /* DDA initial values 0800h */
    cp->ext[0xd6] = 0x08;
    cp->ext[0x69] = 0x08;
    cp->ext[0x6d] = 0x08;
    cp->ext[0xd9] = 0x0f;                                      /* video FIFO policy */
    cp->ext[0xda] = 0x1b;
    cp->vid_irq    = 0;
    cp->bm_irq     = 0;
    cp->db_b       = 0;
    cp->cap_frozen = 0;

    cp->ramdac_ctrl = 0;
    memset(&cp->cop, 0, sizeof(cp->cop));
    cop_reset(cp);
    cp->cop.regs[0x130] = 0x10; /* mono host rows packed (see cop_start()) */
}

/* The debug command file's "dev log N": log the next N register reads and engine writes
   (as BEIGE_CYBERPRO_LOG=2 does from power-on), to catch one redraw late in a session. */
static cyberpro_t *cyberpro_dbg;

static void
cyberpro_debug_hook(const char *args)
{
    int n = 0;

    if (cyberpro_dbg && (sscanf(args, "log %d", &n) == 1)) {
        cyberpro_dbg->log        = 1;
        cyberpro_dbg->log_reads  = n;
        cyberpro_dbg->log_writes = n;
        pclog("CyberPro: logging the next %d register reads and engine writes\n", n);
    }
}

static void *
cyberpro_init(const device_t *info)
{
    cyberpro_t *cp   = calloc(1, sizeof(cyberpro_t));
    svga_t     *svga = &cp->svga;

    cp->log       = !!getenv("BEIGE_CYBERPRO_LOG");
    if (cp->log && (atoi(getenv("BEIGE_CYBERPRO_LOG")) >= 2))
        cp->log_reads = cp->log_writes = 20000;
    if (cp->log && (atoi(getenv("BEIGE_CYBERPRO_LOG")) >= 3))
        cp->log_lin = 200000;
    cp->chip       = (info->local == 2010) ? CHIP_CYBERPRO2010 : CHIP_CYBERPRO2000;
    cp->device_id  = (info->local == 2010) ? 0x2010 : 0x2000;
    cp->cop_timing = !getenv("BEIGE_CYBERPRO_NOTIMING");
    cp->vram_size = device_get_config_int("memory") << 20;
    cp->vram_mask = cp->vram_size - 1;

    rom_init(&cp->bios_rom, ROM_CYBERPRO2000, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&cp->bios_rom.mapping);
    if ((cp->device_id != 0x2000) && cp->bios_rom.rom && (cp->bios_rom.rom[0x31] == 'P') &&
        (cp->bios_rom.rom[0x37] == 0x00) && (cp->bios_rom.rom[0x38] == 0x20)) {
        /* No CyberPro 2010 BIOS is known: the 2000's, with its PCI data structure's device ID
           made the card's (the system BIOS runs an option ROM only for its own device) and the
           checksum (last byte) kept. */
        cp->bios_rom.rom[0x37] = cp->device_id & 0xff; /* "PCIR" at 31h: vendor 35h, device 37h */
        cp->bios_rom.rom[0x7fff] -= (cp->device_id & 0xff);
    }

    video_inform_card(&cp->svga.timing, &timing_cyberpro, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    cp->core = !vgacore_legacy_forced();
    svga_init(info, svga, cp, cp->vram_size,
              cp->core ? NULL : cyberpro_recalctimings,
              cyberpro_in, cyberpro_out,
              cp->core ? NULL : cyberpro_hwcursor_draw,
              NULL);
    svga->conv_16to32     = cyberpro_conv_16to32;
    svga->vblank_start    = cyberpro_vblank_start;
    if (cp->core) {
        /* The new VGA core: the overlay and the sprite through its pointer hook. */
        vgacore_t *c;

        vgacore_init(svga, VGACORE_IRQ_LEVEL);
        c              = (vgacore_t *) svga->vgacore;
        c->clock_hz    = cyberpro_core_clock;
        c->timing_hook = cyberpro_core_timing;
        c->pointer     = cyberpro_core_pointer;
        c->irq_hook    = cyberpro_core_irq;
        c->card        = cp;
        cp->shown.frame = -1;
    } else {
        svga->dac_render_post = cyberpro_render_post;
        svga->vert_int_update = cyberpro_vert_int_update;
    }

    /* Addresses past the fitted memory read FFh and drop writes (svga_init's 8 MB decode):
       the BIOS sizes memory by banking through 64 KB pages with 3CF/72 set to 4 MB, and a
       2 MB card that wrapped there passed as 4 MB. */

    mem_mapping_set_handler(&svga->mapping,
                            cyberpro_seg_readb, cyberpro_seg_readw, cyberpro_seg_readl,
                            cyberpro_seg_writeb, cyberpro_seg_writew, cyberpro_seg_writel);
    mem_mapping_set_p(&svga->mapping, cp);

    mem_mapping_add(&cp->linear_mapping, 0, 0,
                    cyberpro_linear_readb, cyberpro_linear_readw, cyberpro_linear_readl,
                    cyberpro_linear_writeb, cyberpro_linear_writew, cyberpro_linear_writel,
                    NULL, MEM_MAPPING_EXTERNAL, cp);
    mem_mapping_disable(&cp->linear_mapping);

    mem_mapping_add(&cp->cop_mapping, 0, 0,
                    cyberpro_cop_readb, cyberpro_cop_readw, cyberpro_cop_readl,
                    cyberpro_cop_writeb, cyberpro_cop_writew, cyberpro_cop_writel,
                    NULL, MEM_MAPPING_EXTERNAL, cp);
    mem_mapping_disable(&cp->cop_mapping);

    cp->i2c = i2c_gpio_init("ddc_cyberpro");
    cp->ddc = ddc_init(i2c_gpio_get_bus(cp->i2c));
    cp->i2c_vid = i2c_gpio_init("i2c_cyberpro_video");

    cyberpro_reset_regs(cp);
    cyberpro_update_cursor(cp);
    if (cp->core)
        svga_recalctimings(svga);

    cp->pci_regs[PCI_REG_COMMAND] = 0x03;
    cp->pci_regs[0x30]            = 0x00;
    cp->pci_regs[0x32]            = 0x0c;
    cp->pci_regs[0x33]            = 0x00;

    cyberpro_io_set(cp);
    pci_add_card(PCI_ADD_NORMAL, cyberpro_pci_read, cyberpro_pci_write, cp, &cp->pci_slot);

    cyberpro_dbg = cp;
    debug_cmd_set_device_hook(cyberpro_debug_hook);

    cp->vin = vinput_init();
    if (cp->vin) {
        timer_add(&cp->vin_timer, cyberpro_vin_timer, cp, 0);
        timer_on_auto(&cp->vin_timer, vinput_field_period(cp->vin));

        /* The memory clock jumpers (B6h bits 0-2, latched at power-up). The BIOS copies
           them to 97h and sets MCLK by them: 0 is 60 MHz, 1 is 67 MHz, up to 100 MHz. The
           Windows capture drivers do not start with 0, so a board with the capture port
           has at least 1. */
        cp->ext[0xb6] |= 0x01;
    }
    cp->decoder = saa711x_init_config(i2c_gpio_get_bus(cp->i2c_vid));
    saa711x_set_source(cp->decoder, cp->vin);

    return cp;
}

static int
cyberpro2000_available(void)
{
    return rom_present(ROM_CYBERPRO2000);
}

static void
cyberpro_close(void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    if (cyberpro_dbg == cp) {
        cyberpro_dbg = NULL;
        debug_cmd_set_device_hook(NULL);
    }
    if (cp->vin)
        vinput_close(cp->vin);
    saa711x_close(cp->decoder);
    if (cp->core)
        vgacore_close(&cp->svga);
    svga_close(&cp->svga);
    ddc_close(cp->ddc);
    i2c_gpio_close(cp->i2c);
    i2c_gpio_close(cp->i2c_vid);
    free(cp);
}

static void
cyberpro_speed_changed(void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    svga_recalctimings(&cp->svga);
}

static void
cyberpro_force_redraw(void *priv)
{
    cyberpro_t *cp = (cyberpro_t *) priv;

    cyberpro_redraw(cp);
}

// clang-format off
static const device_config_t cyberpro_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    VINPUT_CONFIG,
    SAA711X_DECODER_CONFIG(SAA711X_NONE),
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t cyberpro2000_pci_device = {
    .name          = "IGS CyberPro 2000 (PCI)",
    .internal_name = "cyberpro2000_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = cyberpro_init,
    .close         = cyberpro_close,
    .reset         = NULL,
    .available     = cyberpro2000_available,
    .speed_changed = cyberpro_speed_changed,
    .force_redraw  = cyberpro_force_redraw,
    .config        = cyberpro_config
};

/* The CyberPro 2010 (10EA:2010, chip ID 08h): the same model, with the 2000's BIOS until a
   2010 BIOS is found. The V2/X2 windows, the 2010's TV FIFO control and its other
   additions are stored only. */
const device_t cyberpro2010_pci_device = {
    .name          = "IGS CyberPro 2010 (PCI)",
    .internal_name = "cyberpro2010_pci",
    .flags         = DEVICE_PCI,
    .local         = 2010,
    .init          = cyberpro_init,
    .close         = cyberpro_close,
    .reset         = NULL,
    .available     = cyberpro2000_available,
    .speed_changed = cyberpro_speed_changed,
    .force_redraw  = cyberpro_force_redraw,
    .config        = cyberpro_config
};
