/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Cirrus Logic Laguna family: CL-GD5464 (PCI, 1013:00D4) and
 *          CL-GD5465 (AGP or PCI, 1013:00D6). The CL-GD5462 (00D0) has no
 *          BIOS in hand and is not offered.
 *
 *          References: the CL-GD546X Hardware and Software Technical
 *          Reference Manuals (September 1996), the CL-GD5465 data book
 *          (May 1997), and the XFree86/Xorg "lg" driver.
 *
 *          The chip is a VGA core with a few Cirrus extensions (SR6/SR7,
 *          GR9-GRB, CR19-CR1E) and everything else in a 32 KB memory-mapped
 *          register space (BAR 0): the VGA CRTC/palette mirrors at 00h-AFh,
 *          the video pipeline (format, windows, hardware cursor, tiling) at
 *          B0h-FFh, the V-Port, the Rambus interface (200h-240h), DDC at 280h,
 *          a copy of PCI configuration space at 300h-3FFh and the 2D engine at
 *          400h-FFFh; 4000h-7FFFh is the 3D engine (stored, not rendered).
 *          Each half is four 4 KB apertures with no, word or dword byte swap.
 *          BAR 1 is the frame buffer: four 8 MB apertures with the same swaps.
 *          The 5465 swapped them: BAR 0 the frame buffer, BAR 1 the
 *          registers (its BIOS remaps BAR 1 into A0000h/B0000h itself). Its
 *          2D engine adds a clip rectangle (590h-597h, DRAWDEF bit 11) and
 *          keeps the tiling controls in TileCtrl (2C4h).
 *
 *          The engine's registers are double buffered: a blit latches them
 *          when it starts (bltp), as the Windows driver programs the next
 *          operation before it sends a host blit's data.
 *
 *          BEIGE_LAGUNA_LOG=1 logs MMIO writes below 400h, Rambus transactions
 *          and every blit; 2 also 2D register writes; 3 the clipped rows.
 *
 *          Memory model: RDRAM is organised in 2 KB pages that the hardware
 *          maps as tiles (128x16 or 256x8 bytes) with bank interleave; the
 *          translation is transparent to the linear aperture, the 2D engine
 *          and the display, so the emulation keeps VRAM in the linear
 *          (logical) layout. Only the hardware cursor address is physical: it
 *          is translated back through the tiling formulas of the Xorg driver.
 *
 *          The BIOS sizes memory through the Rambus registers: emulated
 *          RDRAM devices (2 MB, 16 Mbit, 8 bits) answer DeviceId, Mode and
 *          DeviceType and the SIN/SOUT chain that lets the BIOS number them.
 *
 *          The 2D engine works in bytes: X coordinates written through the
 *          OPn_opRDRAM and BLTEXT registers are converted with the pixel size
 *          on write. Three operands (OP0 destination, OP1 source, OP2
 *          pattern/mask) from RDRAM, the operand SRAMs, the host (HOSTDATA)
 *          or a colour fill, monochrome expansion (LSB first), 8x8 patterns
 *          (PATOFF), ternary ROPs, BITMASK, colour and monochrome
 *          transparency, and results to RDRAM, the SRAMs or the host.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/plat.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>

#define LAGUNA_5462 0
#define LAGUNA_5464 1
#define LAGUNA_5465 2

#define LAGUNA_FLAG_PCI 0x100 /* a GD5465 on a PCI card */

#define ROM_GD5464_163A     "roms/video/laguna/Cirrus Logic GD5464 1.63a.vbi"
#define ROM_GD5464_145A     "roms/video/laguna/Cirrus Logic GD5464 1.45a 5934-1.bin"
#define ROM_GD5464_WIZARD3D "roms/video/laguna/DSystems Wizard 3D (GD5464) 1.44a.vbi"
#define ROM_GD5465_170D     "roms/video/laguna/Cirrus Logic GD546x 1.70d.bin"
#define ROM_GD5465_CHAINTECH "roms/video/laguna/Chaintech (GD5465) 1.62c.vbi"
#define ROM_GD5465_PINE     "roms/video/laguna/PINE PT-5965 (GD5465) 1.71e.bin"
#define ROM_GD5465_IMAGEACCEL3 "roms/video/laguna/Cornerstone ImageAccel 3 (GD5465).bin"

/* VS_CONTROL (PCIFC) */
#define VSC_EXT_DISP (1u << 28)
#define VSC_MEM_CFG  (1u << 0)

/* Rambus device registers (REG_ADR[5:2]) */
#define RD_DEVTYPE 0
#define RD_DEVID   1
#define RD_DELAY   2
#define RD_MODE    3
#define RD_MANUF   9
#define RD_MODE_DE 0x02

/* BLTDEF operand sources */
#define OPS_SRAM       0
#define OPS_RDRAM      1
#define OPS_HOST       2
#define OPS_SRAM_MONO  4
#define OPS_RDRAM_MONO 5
#define OPS_HOST_MONO  6
#define OPS_FILL       7

#define LAGUNA_MAX_ROW 8192

typedef struct rdram_t {
    uint32_t reg[16];
} rdram_t;

typedef struct laguna_t {
    svga_t svga;

    rom_t         bios_rom;
    mem_mapping_t mmio_mapping;
    mem_mapping_t lfb_mapping;

    int     chip;
    int     agp;
    uint8_t pci_slot;
    uint8_t pci_regs[256];
    uint8_t revision;
    uint16_t device_id;

    uint32_t mmio_base;
    uint32_t lfb_base;
    uint32_t vram_size;
    uint32_t vram_mask;

    uint32_t vs_control;
    uint32_t vga_shadow;
    uint16_t subsys_vendor;
    uint16_t subsys_id;

    /* Raw storage for registers without side effects. */
    uint8_t mmio[0x8000];

    /* Video pipeline */
    uint8_t  pal_state;
    uint16_t format;
    uint16_t cursor_x;
    uint16_t cursor_y;
    uint16_t cursor_preset;
    uint16_t misc_ctrl;
    uint16_t cursor_addr;
    uint16_t dttc;
    uint16_t tile_ctrl65; /* 5465: 2C4h */
    uint8_t  bclk;
    uint16_t ssa;
    uint8_t  mbuf_ctrl;

    /* Cursor and border colours (Palette State bit 3) */
    uint8_t  extpal[16][3];
    uint32_t extpallook[16];
    int      ext_addr_w;
    int      ext_addr_r;
    int      ext_pos;
    uint8_t  ext_rgb[3];

    /* Cursor address translation cache */
    int      cursor_cache_valid;
    uint32_t cursor_cache_key[4];
    uint32_t cursor_line[64];

    /* Rambus */
    uint16_t rif_ctrl;
    uint16_t rac_ctrl;
    uint16_t rambus_trans;
    int      n_rdram;
    rdram_t  rdram[8];

    /* DDC */
    uint16_t serial;
    void    *i2c;
    void    *ddc;

    /* 2D engine: blt the registers as written, bltp a copy latched when a
       blit starts (the engine's registers are double buffered: drivers set
       up the next operation while the host data of a blit still comes). */
    struct laguna_blt_t {
        uint16_t control;
        uint8_t  offset_2d;
        uint8_t  timeout;
        uint8_t  tile_ctrl;
        uint32_t op_x[3]; /* bytes (colour) or bits (monochrome) */
        uint16_t op_y[3];
        uint16_t op_sram[3];
        uint16_t op_msram[3];
        uint16_t patoff;
        uint16_t drawdef;
        uint16_t bltdef;
        uint16_t monoqw;
        uint32_t fgcolor;
        uint32_t bgcolor;
        uint32_t bitmask;
        uint16_t clip_ul_x; /* 5465: 590h-597h, DRAWDEF bit 11 */
        uint16_t clip_ul_y;
        uint16_t clip_lr_x;
        uint16_t clip_lr_y;
        uint16_t ext_x; /* bytes */
        uint16_t ext_y;

        /* A blit waiting for host data */
        int      host_active;
        int      host_row;
        int      host_rows;
        int      host_dwords;  /* per row */
        int      host_fill;    /* dwords received for the current row */
        uint8_t  host_line[LAGUNA_MAX_ROW + 64];

        /* Host read queue (result to host) */
        uint32_t *rdq;
        int       rdq_size;
        int       rdq_count;
        int       rdq_pos;

        /* The blit's parameters, latched at start */
        int      bpp_bytes;
        int      wb;     /* width in bytes */
        int      wpix;   /* width in pixels */
        int      ydir;
        int      rop;
    } blt, bltp;

    uint8_t sram[3][128];

    /* 3D register file (4000h-4FFFh) */
    uint8_t regs3d[0x1000];
} laguna_t;

static video_timings_t timing_laguna_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_laguna_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 20, .read_w = 20, .read_l = 35 };

static int laguna_log_count = 0;
static int laguna_log_level = -1;

static void
laguna_log(const char *fmt, ...)
{
    va_list    ap;

    if (laguna_log_level < 0)
        laguna_log_level = getenv("BEIGE_LAGUNA_LOG") ? atoi(getenv("BEIGE_LAGUNA_LOG")) : 0;
    if (!laguna_log_level || (laguna_log_count > 400000))
        return;
    laguna_log_count++;

    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);
}

static void laguna_recalc_mapping(laguna_t *dev);
static void laguna_blt_start(laguna_t *dev, int byte_extent);
static void laguna_hostdata_write(laguna_t *dev, uint32_t val);

/* ------------------------------------------------------------------------ */
/* Helpers                                                                  */
/* ------------------------------------------------------------------------ */

static inline int
laguna_bpp_bytes(const laguna_t *dev)
{
    return ((dev->blt.control >> 13) & 3) + 1;
}

/* The 2D engine's line pitch in bytes: tiles per line times the tile width. */
static uint32_t
laguna_pitch(const laguna_t *dev)
{
    uint32_t tpl = dev->blt.tile_ctrl & 0x3f;
    uint32_t tw  = (dev->blt.control & 0x0800) ? 256 : 128;

    if (!tpl)
        tpl = 8;
    return tpl * tw;
}

static inline uint32_t
laguna_lin(const laguna_t *dev, uint32_t xbytes, uint32_t y)
{
    return ((y + (dev->blt.offset_2d << 4)) * laguna_pitch(dev) + xbytes) & dev->vram_mask;
}

static inline void
laguna_mark(laguna_t *dev, uint32_t addr)
{
    dev->svga.changedvram[(addr & dev->vram_mask) >> 12] = dev->svga.monitor->mon_changeframecount;
}

/* ------------------------------------------------------------------------ */
/* Hardware cursor                                                          */
/* ------------------------------------------------------------------------ */

/* The physical (RIF) address of a tile, from the Xorg driver's formulas. */
static uint32_t
laguna_tile_phys(const laguna_t *dev, uint32_t xt, uint32_t yt, uint32_t tpl, uint32_t nil)
{
    if (dev->chip == LAGUNA_5465) {
        uint32_t page = (yt / nil) * tpl + xt;
        uint32_t bank = ((xt + yt) % nil) + page / (512 * nil);

        page &= 0x1ff;
        return bank * 0x100000 + page * 2048;
    } else {
        uint32_t bank   = ((xt % nil) + (yt % nil)) % nil;
        uint32_t tileno = (yt / nil) * tpl + xt;

        return (tileno * nil + bank) * 2048;
    }
}

static void
laguna_cursor_update_lines(laguna_t *dev)
{
    uint32_t phys  = (dev->cursor_addr & 0x7ffc) << 8;
    /* The 5465 keeps the tiling controls in TileCtrl (2C4h); its DTTC
       counts 128-byte fetches. */
    int      tiled = !!(((dev->chip == LAGUNA_5465) ? dev->tile_ctrl65 : dev->dttc) & 0x80);
    uint32_t key[4];

    key[0] = phys;
    key[1] = dev->dttc | (dev->tile_ctrl65 << 16);
    key[2] = dev->blt.tile_ctrl;
    key[3] = dev->blt.control & 0x1800;
    if (dev->cursor_cache_valid && !memcmp(key, dev->cursor_cache_key, sizeof(key)))
        return;
    memcpy(dev->cursor_cache_key, key, sizeof(key));
    dev->cursor_cache_valid = 1;

    if (!tiled) {
        for (int l = 0; l < 64; l++)
            dev->cursor_line[l] = (phys + l * 16) & dev->vram_mask;
        return;
    }

    uint32_t tw    = (dev->blt.control & 0x0800) ? 256 : 128;
    uint32_t th    = 2048 / tw;
    uint32_t tpl   = dev->blt.tile_ctrl & 0x3f;
    uint32_t nil   = 1 << ((dev->blt.tile_ctrl >> 6) & 3);
    uint32_t pitch = tpl * tw;
    uint32_t page  = phys & ~2047;
    int      found = 0;
    uint32_t tx = 0, ty = 0;

    if (!tpl)
        tpl = 1;
    if (nil > 4)
        nil = 4;

    uint32_t rows = (dev->vram_size / (tpl * 2048)) + 2;
    for (uint32_t yt = 0; (yt < rows) && !found; yt++) {
        for (uint32_t xt = 0; xt < tpl; xt++) {
            if (laguna_tile_phys(dev, xt, yt, tpl, nil) == page) {
                tx    = xt;
                ty    = yt;
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        laguna_log("Laguna: cursor address %06x matches no tile\n", phys);
        tx = (phys / 2048) % tpl;
        ty = (phys / 2048) / tpl;
    }

    for (int l = 0; l < 64; l++) {
        uint32_t off = (phys & 2047) + l * 16;
        uint32_t row = (off / tw) & (th - 1);
        uint32_t col = off % tw;

        dev->cursor_line[l] = ((ty * th + row) * pitch + tx * tw + col) & dev->vram_mask;
    }
}

static void
laguna_update_cursor(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    svga->hwcursor.ena       = (dev->misc_ctrl & 1) && (dev->vs_control & VSC_EXT_DISP);
    svga->hwcursor.x         = dev->cursor_x & 0xfff;
    svga->hwcursor.y         = dev->cursor_y & 0xfff;
    svga->hwcursor.xoff      = (dev->cursor_preset >> 8) & 0x7f;
    svga->hwcursor.yoff      = dev->cursor_preset & 0x7f;
    svga->hwcursor.cur_xsize = 64;
    svga->hwcursor.cur_ysize = 64;
    if (svga->hwcursor.yoff >= 64)
        svga->hwcursor.ena = 0;
    svga->hwcursor.addr = svga->hwcursor.yoff; /* the cursor line being drawn */
}

static void
laguna_hwcursor_draw(svga_t *svga, int displine)
{
    laguna_t *dev = (laguna_t *) svga->priv;
    int       l   = svga->hwcursor_latch.addr;
    uint32_t  base;
    uint32_t *p;
    uint32_t  c0;
    uint32_t  c1;
    int       x;

    svga->hwcursor_latch.addr++;
    if ((l < 0) || (l >= 64))
        return;

    laguna_cursor_update_lines(dev);
    base = dev->cursor_line[l];
    c0   = dev->extpallook[0x00];
    c1   = dev->extpallook[0x0f];
    p    = svga->monitor->target_buffer->line[displine];
    x    = svga->hwcursor_latch.x + svga->x_add;

    for (int ix = svga->hwcursor_latch.xoff; ix < 64; ix++, x++) {
        uint8_t p0 = svga->vram[(base + (ix >> 3)) & dev->vram_mask];
        uint8_t p1 = svga->vram[(base + 8 + (ix >> 3)) & dev->vram_mask];
        int     b0 = (p0 >> (ix & 7)) & 1;
        int     b1 = (p1 >> (ix & 7)) & 1;

        if (x < 0)
            continue;
        if (x >= 2048)
            break;

        switch ((b1 << 1) | b0) {
            case 1:
                p[x] ^= 0xffffff;
                break;
            case 2:
                p[x] = c0;
                break;
            case 3:
                p[x] = c1;
                break;
            default:
                break;
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Display                                                                  */
/* ------------------------------------------------------------------------ */

static void
laguna_recalc_banking(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    /* GRB bit 5: 16 KB offset granularity, as on the CL-GD543x (not in the
       Laguna manual, but its BIOS's VBE 4F05h sets it and writes the bank
       times four). */
    int shift = (svga->gdcreg[0x0b] & 0x20) ? 14 : 12;

    svga->extra_banks[0] = svga->gdcreg[0x09] << shift;
    if (svga->gdcreg[0x0b] & 0x01)
        svga->extra_banks[1] = svga->gdcreg[0x0a] << shift;
    else
        svga->extra_banks[1] = svga->extra_banks[0] + 0x8000;

    if (svga->seqregs[0x07] & 0x01) {
        svga->write_bank = svga->read_bank = 0;
    } else {
        svga->write_bank = svga->read_bank = svga->extra_banks[0];
    }
}

static void
laguna_recalctimings(svga_t *svga)
{
    laguna_t *dev      = (laguna_t *) svga->priv;
    int       graphics = (svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1);
    int       clocksel = (svga->miscout >> 2) & 3;
    int       n;
    int       d;
    double    freq;

    if (svga->crtc[0x1e] & 0x80)
        svga->htotal += 0x100;
    if (svga->crtc[0x1e] & 0x40)
        svga->hdisp += 0x100 * svga->dots_per_clock;
    if (svga->crtc[0x1e] & 0x20)
        svga->hblankstart += 0x100;
    if (svga->crtc[0x1e] & 0x08)
        svga->vtotal += 0x400;
    if (svga->crtc[0x1e] & 0x04)
        svga->dispend += 0x400;
    if (svga->crtc[0x1e] & 0x02)
        svga->vblankstart += 0x400;
    if (svga->crtc[0x1e] & 0x01)
        svga->vsyncstart += 0x400;

    if (svga->crtc[0x1b] & 0xa0) {
        svga->hblank_end_val  = (svga->crtc[3] & 0x1f) | ((svga->crtc[5] & 0x80) ? 0x20 : 0x00) |
                                (((svga->crtc[0x1a] >> 4) & 3) << 6);
        svga->hblank_end_mask = 0xff;
        if (svga->crtc[0x1b] & 0x20) {
            /* CR1B bit 5: the DAC blanks on display enable; the blank
               registers are left to the window logic (the BIOS's 1024x768
               values end the blank past the horizontal total). */
            svga->hblankstart    = svga->crtc[1];
            svga->hblank_end_val = svga->htotal - 1;
            svga->monitor->mon_overscan_y = 0;
            svga->monitor->mon_overscan_x = 0;
            svga->vblankstart             = svga->dispend;
        }
    }

    svga->interlace = graphics ? (svga->crtc[0x1a] & 0x01) : 0;

    svga->rowoffset = svga->crtc[0x13] | ((svga->crtc[0x1b] & 0x10) << 4) | ((svga->crtc[0x1d] & 0x01) << 9);

    svga->memaddr_latch = ((svga->crtc[0x0c] << 8) | svga->crtc[0x0d]) | ((svga->crtc[0x1b] & 0x01) << 16) |
                          ((svga->crtc[0x1b] & 0x0c) << 15) | ((svga->crtc[0x1d] & 0x18) << 16);
    svga->memaddr_latch += (svga->crtc[8] & 0x60) >> 5;
    if ((dev->chip != LAGUNA_5462) && (dev->mbuf_ctrl & 0x02))
        svga->memaddr_latch = (uint32_t) dev->ssa << 5;

    n = svga->seqregs[0x1b + clocksel] & 0x7f;
    d = (svga->seqregs[0x0b + clocksel] >> 1) & 0x7f;
    if (n && d) {
        freq = 14318180.0 * (double) n / (double) d;
        if (svga->seqregs[0x0b + clocksel] & 1)
            freq /= 2.0;
        if ((dev->vs_control & VSC_EXT_DISP) && (dev->format & 0x4000))
            freq *= 2.0;
        svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;
    }

    svga->vram_display_mask = (svga->crtc[0x1b] & 0x02) ? dev->vram_mask : 0x3ffff;

    /* The pixel format register drives the display in the extended display
       modes, and in the 256-colour shift mode whenever it names more than
       8 bpp: the BIOS's banked VBE hi-colour modes leave EXT_DISP clear
       (16 bpp with GR5 bit 6, 24 bpp with SR7 bit 0). */
    int use_format = (dev->vs_control & VSC_EXT_DISP) ||
                     (((svga->gdcreg[5] & 0x40) || (svga->seqregs[0x07] & 0x01)) && (((dev->format >> 12) & 3) != 0));

    if (graphics && !svga->scrblank && svga->attr_palette_enable) {
        if (use_format) {
            int depth = (dev->format >> 12) & 3;
            int fmt   = (dev->format >> 9) & 7;

            svga->vram_display_mask = dev->vram_mask;
            switch (depth) {
                case 0:
                    svga->bpp    = 8;
                    svga->map8   = (fmt == 1) ? video_8togs : svga->pallook;
                    svga->render = svga_render_8bpp_highres;
                    break;
                case 1:
                    if (fmt == 3) {
                        svga->bpp    = 15;
                        svga->render = svga_render_15bpp_highres;
                    } else {
                        svga->bpp    = 16;
                        svga->render = svga_render_16bpp_highres;
                    }
                    break;
                case 2:
                    svga->bpp    = 24;
                    svga->render = svga_render_24bpp_highres;
                    break;
                default:
                    svga->bpp    = 32;
                    svga->render = svga_render_32bpp_highres;
                    break;
            }
            /* The 8 bit palette: the gamma bit in 8 bpp palettized mode. */
            svga_set_ramdac_type(svga, ((depth == 0) && (dev->format & 0x0100)) ? RAMDAC_8BIT : RAMDAC_6BIT);

            /* Tiled display: the pitch is the tile row. */
            if (((dev->chip == LAGUNA_5465) ? dev->tile_ctrl65 : dev->dttc) & 0x80) {
                uint32_t pitch;

                if (dev->chip == LAGUNA_5465)
                    pitch = ((dev->tile_ctrl65 >> 8) & 0x3f) * ((dev->tile_ctrl65 & 0x40) ? 256 : 128);
                else
                    pitch = ((dev->dttc >> 8) & 0x3f) * ((dev->dttc & 0x40) ? 256 : 128);
                if (pitch)
                    svga->rowoffset = pitch >> 3;
            }
        } else if (svga->seqregs[0x07] & 0x01) {
            svga->bpp  = 8;
            svga->map8 = svga->pallook;
            if (svga->lowres)
                svga->render = svga_render_8bpp_lowres;
            else
                svga->render = svga_render_8bpp_highres;
            svga_set_ramdac_type(svga, RAMDAC_6BIT);
        } else
            svga_set_ramdac_type(svga, RAMDAC_6BIT);
    }
}

/* ------------------------------------------------------------------------ */
/* VGA I/O                                                                  */
/* ------------------------------------------------------------------------ */

static void
laguna_ext_dac_write(laguna_t *dev, uint16_t addr, uint8_t val)
{
    svga_t *svga = &dev->svga;

    switch (addr) {
        case 0x3c7:
            dev->ext_addr_r = val & 0x0f;
            dev->ext_pos    = 0;
            break;
        case 0x3c8:
            dev->ext_addr_w = val & 0x0f;
            dev->ext_pos    = 0;
            break;
        case 0x3c9:
            dev->ext_rgb[dev->ext_pos++] = val;
            if (dev->ext_pos == 3) {
                int i = dev->ext_addr_w & 0x0f;

                memcpy(dev->extpal[i], dev->ext_rgb, 3);
                if (svga->ramdac_type == RAMDAC_8BIT)
                    dev->extpallook[i] = makecol32(dev->ext_rgb[0], dev->ext_rgb[1], dev->ext_rgb[2]);
                else
                    dev->extpallook[i] = makecol32(video_6to8[dev->ext_rgb[0] & 0x3f], video_6to8[dev->ext_rgb[1] & 0x3f],
                                                   video_6to8[dev->ext_rgb[2] & 0x3f]);
                dev->ext_pos    = 0;
                dev->ext_addr_w = (dev->ext_addr_w + 1) & 0x0f;
            }
            break;
        default:
            break;
    }
}

static uint8_t
laguna_ext_dac_read(laguna_t *dev)
{
    uint8_t ret = dev->extpal[dev->ext_addr_r & 0x0f][dev->ext_pos];

    if (++dev->ext_pos == 3) {
        dev->ext_pos    = 0;
        dev->ext_addr_r = (dev->ext_addr_r + 1) & 0x0f;
    }
    return ret;
}

static void
laguna_update_shadow(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    dev->vga_shadow = (dev->vga_shadow & ~0x1f00) | (((svga->gdcaddr & 0x0f) == 6) ? 0x1000 : 0) |
                      ((svga->gdcreg[6] & 0x0c) << 8) | ((svga->miscout & 0x02) ? 0x200 : 0) |
                      ((svga->miscout & 0x01) ? 0x100 : 0);
}

static void
laguna_out(uint16_t addr, uint8_t val, void *priv)
{
    laguna_t *dev  = (laguna_t *) priv;
    svga_t   *svga = &dev->svga;
    uint8_t   old;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            svga_out(addr, val, svga);
            laguna_update_shadow(dev);
            svga_recalctimings(svga);
            return;

        case 0x3c5:
            if (svga->seqaddr >= 0x05) {
                switch (svga->seqaddr) {
                    case 0x06: /* read only: 12h */
                        return;
                    case 0x07:
                        svga->seqregs[0x07] = val & 0x01;
                        svga->packed_chain4 = val & 0x01;
                        laguna_recalc_banking(dev);
                        svga_recalctimings(svga);
                        return;
                    case 0x0b:
                    case 0x0c:
                    case 0x0d:
                    case 0x0e:
                    case 0x1b:
                    case 0x1c:
                    case 0x1d:
                    case 0x1e:
                        svga->seqregs[svga->seqaddr] = val;
                        svga_recalctimings(svga);
                        return;
                    case 0x19:
                    case 0x1a:
                        return;
                    default:
                        svga->seqregs[svga->seqaddr] = val;
                        return;
                }
            }
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (dev->pal_state & 0x08) {
                laguna_ext_dac_write(dev, addr, val);
                return;
            }
            break;

        case 0x3ce:
            svga_out(addr, val, svga);
            laguna_update_shadow(dev);
            return;

        case 0x3cf:
            if (svga->gdcaddr >= 0x09) {
                if (svga->gdcaddr <= 0x0b) {
                    svga->gdcreg[svga->gdcaddr] = val;
                    laguna_recalc_banking(dev);
                }
                return;
            }
            svga_out(addr, val, svga);
            if (svga->gdcaddr == 6) {
                laguna_recalc_mapping(dev);
                laguna_update_shadow(dev);
            }
            return;

        case 0x3d4:
            svga->crtcreg = val;
            return;

        case 0x3d5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            if ((svga->crtcreg == 0x22) || (svga->crtcreg == 0x24) || (svga->crtcreg == 0x26))
                return;
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (old != val) {
                if ((svga->crtcreg < 0x0e) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0x0c) || (svga->crtcreg == 0x0d)) {
                        svga->fullchange = 3;
                        svga_recalctimings(svga);
                    } else {
                        svga->fullchange = changeframecount;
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
laguna_in(uint16_t addr, void *priv)
{
    laguna_t *dev  = (laguna_t *) priv;
    svga_t   *svga = &dev->svga;
    uint8_t   ret;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            /* Monitor sense: a monitor is attached. */
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x4e)
                ret = 0;
            else
                ret = 0x10;
            break;

        case 0x3c5:
            if (svga->seqaddr == 0x06)
                ret = 0x12;
            else if (svga->seqaddr >= 0x05)
                ret = svga->seqregs[svga->seqaddr];
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3c9:
            if (dev->pal_state & 0x08)
                ret = laguna_ext_dac_read(dev);
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3cf:
            if ((svga->gdcaddr >= 0x09) && (svga->gdcaddr <= 0x0b))
                ret = svga->gdcreg[svga->gdcaddr];
            else if ((svga->gdcaddr > 0x0b) && (svga->gdcaddr < 0xf8))
                ret = 0xff;
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3d4:
            ret = svga->crtcreg;
            break;

        case 0x3d5:
            switch (svga->crtcreg) {
                case 0x22:
                    ret = svga->latch.b[svga->gdcreg[4] & 3];
                    break;
                case 0x24:
                    ret = svga->attrff << 7;
                    break;
                case 0x26:
                    ret = svga->attraddr | (svga->attr_palette_enable ? 0x20 : 0x00);
                    break;
                default:
                    ret = svga->crtc[svga->crtcreg];
                    break;
            }
            break;

        default:
            ret = svga_in(addr, svga);
            break;
    }

    return ret;
}

/* ------------------------------------------------------------------------ */
/* VGA aperture                                                             */
/* ------------------------------------------------------------------------ */

/* Packed pixels through A0000h: SR7 bit 0 (8 bpp), and every extended display
   mode (VS_CONTROL EXT_DISP) -- the BIOS's banked VBE modes above 8 bpp. */
static inline int
laguna_packed(svga_t *svga)
{
    const laguna_t *dev = (const laguna_t *) svga->priv;

    return (svga->seqregs[0x07] & 0x01) || (dev->vs_control & VSC_EXT_DISP);
}

static inline uint32_t
laguna_packed_addr(svga_t *svga, uint32_t addr)
{
    addr &= svga->banked_mask;
    return (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
}

static void
laguna_vga_write(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    const laguna_t *dev = (const laguna_t *) svga->priv;

    if (dev->vs_control & VSC_EXT_DISP) {
        /* Extended display: the window goes straight to the frame buffer. */
        uint32_t a = laguna_packed_addr(svga, addr) & dev->vram_mask;

        cycles -= svga->monitor->mon_video_timing_write_b;
        svga->vram[a] = val;
        svga->changedvram[a >> 12] = svga->monitor->mon_changeframecount;
    } else if (laguna_packed(svga))
        svga_write_linear(laguna_packed_addr(svga, addr), val, svga);
    else
        svga_write(addr, val, svga);
}

static void
laguna_vga_writew(uint32_t addr, uint16_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (laguna_packed(svga)) {
        laguna_vga_write(addr, val & 0xff, priv);
        laguna_vga_write(addr + 1, val >> 8, priv);
    } else
        svga_writew(addr, val, svga);
}

static void
laguna_vga_writel(uint32_t addr, uint32_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (laguna_packed(svga)) {
        laguna_vga_writew(addr, val & 0xffff, priv);
        laguna_vga_writew(addr + 2, val >> 16, priv);
    } else
        svga_writel(addr, val, svga);
}

static uint8_t
laguna_vga_read(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    const laguna_t *dev = (const laguna_t *) svga->priv;

    if (dev->vs_control & VSC_EXT_DISP) {
        cycles -= svga->monitor->mon_video_timing_read_b;
        return svga->vram[laguna_packed_addr(svga, addr) & dev->vram_mask];
    }
    if (laguna_packed(svga))
        return svga_read_linear(laguna_packed_addr(svga, addr), svga);
    return svga_read(addr, svga);
}

static uint16_t
laguna_vga_readw(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (laguna_packed(svga))
        return laguna_vga_read(addr, priv) | (laguna_vga_read(addr + 1, priv) << 8);
    return svga_readw(addr, svga);
}

static uint32_t
laguna_vga_readl(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (laguna_packed(svga))
        return laguna_vga_readw(addr, priv) | (laguna_vga_readw(addr + 2, priv) << 16);
    return svga_readl(addr, svga);
}

/* ------------------------------------------------------------------------ */
/* Linear frame buffer (BAR 1)                                              */
/* ------------------------------------------------------------------------ */

static inline uint32_t
laguna_swap_ap(uint32_t ap, uint32_t *addr, int size)
{
    if (ap == 1) {
        if (size == 1)
            *addr ^= 1;
    } else if (ap >= 2) {
        if (size == 1)
            *addr ^= 3;
        else if (size == 2)
            *addr ^= 2;
    }
    return ap;
}

static inline uint16_t
laguna_swap16(uint32_t ap, uint16_t v)
{
    return ap ? (uint16_t) ((v >> 8) | (v << 8)) : v;
}

static inline uint32_t
laguna_swap32(uint32_t ap, uint32_t v)
{
    if (ap == 1)
        return ((v & 0x00ff00ff) << 8) | ((v >> 8) & 0x00ff00ff);
    if (ap >= 2)
        return (v >> 24) | ((v >> 8) & 0xff00) | ((v << 8) & 0xff0000) | (v << 24);
    return v;
}

static void
laguna_lfb_writeb(uint32_t addr, uint8_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    laguna_swap_ap(ap, &off, 1);
    if (off >= dev->vram_size)
        return;
    cycles -= dev->svga.monitor->mon_video_timing_write_b;
    dev->svga.vram[off] = val;
    laguna_mark(dev, off);
}

static void
laguna_lfb_writew(uint32_t addr, uint16_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    laguna_swap_ap(ap, &off, 2);
    val = laguna_swap16(ap, val);
    if (off >= dev->vram_size - 1) {
        laguna_lfb_writeb(addr, val & 0xff, priv);
        laguna_lfb_writeb(addr + 1, val >> 8, priv);
        return;
    }
    cycles -= dev->svga.monitor->mon_video_timing_write_w;
    *(uint16_t *) &dev->svga.vram[off] = val;
    laguna_mark(dev, off);
}

static void
laguna_lfb_writel(uint32_t addr, uint32_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    val = laguna_swap32(ap, val);
    if (off >= dev->vram_size - 3)
        return;
    cycles -= dev->svga.monitor->mon_video_timing_write_l;
    *(uint32_t *) &dev->svga.vram[off] = val;
    laguna_mark(dev, off);
}

static uint8_t
laguna_lfb_readb(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    laguna_swap_ap(ap, &off, 1);
    cycles -= dev->svga.monitor->mon_video_timing_read_b;
    if (off >= dev->vram_size)
        return 0xff;
    return dev->svga.vram[off];
}

static uint16_t
laguna_lfb_readw(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    laguna_swap_ap(ap, &off, 2);
    cycles -= dev->svga.monitor->mon_video_timing_read_w;
    if (off >= dev->vram_size - 1)
        return 0xffff;
    return laguna_swap16(ap, *(uint16_t *) &dev->svga.vram[off]);
}

static uint32_t
laguna_lfb_readl(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x1ffffff;
    uint32_t  ap  = off >> 23;

    off &= 0x7fffff;
    cycles -= dev->svga.monitor->mon_video_timing_read_l;
    if (off >= dev->vram_size - 3)
        return 0xffffffff;
    return laguna_swap32(ap, *(uint32_t *) &dev->svga.vram[off]);
}

/* ------------------------------------------------------------------------ */
/* Rambus                                                                   */
/* ------------------------------------------------------------------------ */

static int
laguna_rdram_find(laguna_t *dev, int devaddr)
{
    for (int i = 0; i < dev->n_rdram; i++) {
        /* SIN/SOUT: a device takes part once the one before it is enabled. */
        if ((i > 0) && !(dev->rdram[i - 1].reg[RD_MODE] & RD_MODE_DE))
            break;
        if (((dev->rdram[i].reg[RD_DEVID] >> 2) & 0x0f) == (uint32_t) devaddr)
            return i;
    }
    return -1;
}

static void
laguna_rdram_ack(laguna_t *dev, int found)
{
    /* The 5462/5464 return the acknowledge in RIF bits 15:14 (01 Okay, 00
       nonexistent); on the 5465 these bits select the RDRAM type and read
       back as written. */
    if (dev->chip != LAGUNA_5465)
        dev->rif_ctrl = (dev->rif_ctrl & 0x3fff) | (found ? 0x4000 : 0x0000);
}

static void
laguna_rambus_write(laguna_t *dev, uint32_t val)
{
    int reg = dev->rambus_trans & 0x0f;
    int adr = (dev->rambus_trans >> 8) & 0x0f;

    laguna_log("Laguna: Rambus write %04x <- %08x\n", dev->rambus_trans, val);

    if (dev->rambus_trans & 0x8000) {
        for (int i = 0; i < dev->n_rdram; i++) {
            if (reg != RD_DEVTYPE)
                dev->rdram[i].reg[reg] = val;
        }
        laguna_rdram_ack(dev, 1);
        return;
    }

    int i = laguna_rdram_find(dev, adr);
    if (i >= 0) {
        if (reg != RD_DEVTYPE && reg != RD_MANUF)
            dev->rdram[i].reg[reg] = val;
    }
    laguna_rdram_ack(dev, i >= 0);
}

static uint32_t
laguna_rambus_read(laguna_t *dev)
{
    int      reg = dev->rambus_trans & 0x0f;
    int      adr = (dev->rambus_trans >> 8) & 0x0f;
    int      i   = laguna_rdram_find(dev, adr);
    uint32_t ret = 0;

    if (i >= 0)
        ret = dev->rdram[i].reg[reg];
    laguna_rdram_ack(dev, i >= 0);
    laguna_log("Laguna: Rambus read %04x -> %08x\n", dev->rambus_trans, ret);
    return ret;
}

static void
laguna_rdram_reset(laguna_t *dev)
{
    memset(dev->rdram, 0, sizeof(dev->rdram));
    for (int i = 0; i < dev->n_rdram; i++) {
        dev->rdram[i].reg[RD_DEVTYPE] = 0x00001000; /* 16 Mbit, 8 bits wide */
        dev->rdram[i].reg[RD_DEVID]   = 0x3c;
        dev->rdram[i].reg[RD_MANUF]   = 0x00050000;
    }
}

/* ------------------------------------------------------------------------ */
/* PCI configuration                                                        */
/* ------------------------------------------------------------------------ */

static uint8_t
laguna_cfg_read(laguna_t *dev, int addr)
{
    uint8_t ret = 0x00;

    switch (addr) {
        case 0x00:
            ret = 0x13;
            break;
        case 0x01:
            ret = 0x10;
            break;
        case 0x02:
            ret = dev->device_id & 0xff;
            break;
        case 0x03:
            ret = dev->device_id >> 8;
            break;
        case 0x04:
            ret = dev->pci_regs[0x04] & ((dev->chip == LAGUNA_5462) ? 0x23 : 0x27);
            break;
        case 0x06:
            ret = 0x80 | (dev->agp ? 0x10 : 0x00);
            break;
        case 0x07:
            ret = dev->pci_regs[0x07] & 0x38;
            break;
        case 0x08:
            ret = dev->revision;
            break;
        case 0x0b:
            ret = 0x03;
            break;
        case 0x0d:
            ret = (dev->chip != LAGUNA_5462) ? (dev->pci_regs[0x0d] & 0xf8) : 0x00;
            break;
        case 0x10 ... 0x17: {
            /* The 5465 swapped them (Xorg's lg driver): BAR 0 the frame
               buffer, BAR 1 the registers. */
            int is_mmio = ((addr < 0x14) != (dev->chip == LAGUNA_5465));

            switch (addr & 3) {
                case 1:
                    ret = is_mmio ? ((dev->mmio_base >> 8) & 0x80) : 0x00;
                    break;
                case 2:
                    ret = is_mmio ? (dev->mmio_base >> 16) : 0x00;
                    break;
                case 3:
                    ret = is_mmio ? (dev->mmio_base >> 24) : ((dev->lfb_base >> 24) & 0xfe);
                    break;
                default:
                    break;
            }
            break;
        }
        case 0x2c:
            ret = dev->subsys_vendor & 0xff;
            break;
        case 0x2d:
            ret = dev->subsys_vendor >> 8;
            break;
        case 0x2e:
            ret = dev->subsys_id & 0xff;
            break;
        case 0x2f:
            ret = dev->subsys_id >> 8;
            break;
        case 0x30:
            ret = dev->pci_regs[0x30] & 0x01;
            break;
        case 0x31:
            ret = dev->pci_regs[0x31] & 0x80;
            break;
        case 0x32:
        case 0x33:
            ret = dev->pci_regs[addr];
            break;
        case 0x34:
            ret = dev->agp ? 0x80 : 0x00;
            break;
        case 0x3c:
            ret = dev->pci_regs[0x3c];
            break;
        case 0x3d:
            ret = PCI_INTA;
            break;

        /* 5465 AGP 1.0 capability: 1x and 2x, no sideband. */
        case 0x80:
            ret = dev->agp ? 0x02 : 0x00;
            break;
        case 0x82:
            ret = dev->agp ? 0x10 : 0x00;
            break;
        case 0x84:
            ret = dev->agp ? 0x03 : 0x00;
            break;
        case 0x87:
            ret = dev->agp ? 0x07 : 0x00;
            break;
        case 0x88:
        case 0x89:
        case 0x8a:
        case 0x8b:
            ret = dev->agp ? dev->pci_regs[addr] : 0x00;
            break;

        /* 5465 PCIEC: the power-up configuration latches. */
        case 0xec:
            ret = (dev->chip == LAGUNA_5465) ? (dev->agp ? 0x70 : 0x50) : 0x00;
            break;
        case 0xed:
            ret = 0x00;
            break;
        case 0xee:
            ret = (dev->chip == LAGUNA_5465) ? 0x86 : 0x00; /* VGA_EN, ROM_EN; no TV, no V-Port */
            break;
        case 0xef:
            ret = (dev->chip == LAGUNA_5465) ? 0x06 : 0x00; /* INT_EN, ROM_EN */
            break;

        case 0xf8:
        case 0xf9:
        case 0xfa:
        case 0xfb:
            laguna_update_shadow(dev);
            ret = dev->vga_shadow >> ((addr & 3) << 3);
            break;
        case 0xfc:
        case 0xfd:
        case 0xfe:
        case 0xff:
            ret = dev->vs_control >> ((addr & 3) << 3);
            break;

        default:
            break;
    }

    return ret;
}

static void
laguna_cfg_write(laguna_t *dev, int addr, uint8_t val)
{
    svga_t *svga = &dev->svga;

    switch (addr) {
        case 0x04:
            dev->pci_regs[0x04] = val & 0x27;
            io_removehandler(0x03c0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
            if (val & PCI_COMMAND_IO)
                io_sethandler(0x03c0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
            laguna_recalc_mapping(dev);
            break;
        case 0x07:
            dev->pci_regs[0x07] &= ~(val & 0x38);
            break;
        case 0x0d:
            dev->pci_regs[0x0d] = val & 0xf8;
            break;
        case 0x10 ... 0x17: {
            int is_mmio = ((addr < 0x14) != (dev->chip == LAGUNA_5465));

            if (is_mmio) {
                switch (addr & 3) {
                    case 1:
                        dev->mmio_base = (dev->mmio_base & 0xffff0000) | ((val & 0x80) << 8);
                        break;
                    case 2:
                        dev->mmio_base = (dev->mmio_base & 0xff00ffff) | (val << 16);
                        break;
                    case 3:
                        dev->mmio_base = (dev->mmio_base & 0x00ffffff) | (val << 24);
                        break;
                    default:
                        return;
                }
            } else if ((addr & 3) == 3)
                dev->lfb_base = (val & 0xfe) << 24;
            else
                return;
            laguna_recalc_mapping(dev);
            break;
        }
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            dev->pci_regs[addr] = val;
            laguna_recalc_mapping(dev);
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* The 5465's BIOS writes the subsystem IDs through MMIO 32Ch
               with VS_CONTROL bit 1 set. */
            if ((dev->chip == LAGUNA_5465) && (dev->vs_control & 0x02)) {
                if (addr < 0x2e) {
                    int sh = (addr & 1) << 3;
                    dev->subsys_vendor = (dev->subsys_vendor & ~(0xff << sh)) | (val << sh);
                } else {
                    int sh = (addr & 1) << 3;
                    dev->subsys_id = (dev->subsys_id & ~(0xff << sh)) | (val << sh);
                }
            }
            break;
        case 0x3c:
            dev->pci_regs[0x3c] = val;
            break;
        case 0x88:
            if (dev->agp)
                dev->pci_regs[0x88] = val & 0x03;
            break;
        case 0x89:
            if (dev->agp)
                dev->pci_regs[0x89] = val & 0x01;
            break;
        case 0x8b:
            if (dev->agp)
                dev->pci_regs[0x8b] = val;
            break;
        case 0xf8:
        case 0xf9:
        case 0xfa:
        case 0xfb:
            break;
        case 0xfc:
        case 0xfd:
        case 0xfe:
        case 0xff: {
            uint32_t old = dev->vs_control;
            int      sh  = (addr & 3) << 3;

            dev->vs_control = (dev->vs_control & ~(0xffu << sh)) | ((uint32_t) val << sh);
            /* TQFREE (23:20) reads the free transaction queue entries. */
            dev->vs_control = (dev->vs_control & ~0x00f00000) | 0x00800000;
            if ((old ^ dev->vs_control) & VSC_EXT_DISP) {
                laguna_update_cursor(dev);
                svga->fullchange = changeframecount;
                svga_recalctimings(svga);
            }
            break;
        }
        default:
            break;
    }
}

static uint8_t
laguna_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    return laguna_cfg_read((laguna_t *) priv, addr);
}

static void
laguna_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    laguna_cfg_write((laguna_t *) priv, addr, val);
}

static void
laguna_recalc_mapping(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    if (!(dev->pci_regs[0x04] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&dev->mmio_mapping);
        mem_mapping_disable(&dev->lfb_mapping);
        mem_mapping_disable(&dev->bios_rom.mapping);
        return;
    }

    switch (svga->gdcreg[6] & 0x0c) {
        case 0x00:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
            svga->banked_mask = 0xffff;
            break;
        case 0x04:
            mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
            svga->banked_mask = 0xffff;
            break;
        case 0x08:
            mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;
        default:
            mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;
    }

    if (dev->mmio_base)
        mem_mapping_set_addr(&dev->mmio_mapping, dev->mmio_base, 0x8000);
    else
        mem_mapping_disable(&dev->mmio_mapping);

    if (dev->lfb_base)
        mem_mapping_set_addr(&dev->lfb_mapping, dev->lfb_base, 0x2000000);
    else
        mem_mapping_disable(&dev->lfb_mapping);

    if (dev->pci_regs[0x30] & 0x01) {
        uint32_t addr = ((dev->pci_regs[0x32] << 16) | (dev->pci_regs[0x33] << 24)) |
                        ((dev->pci_regs[0x31] & 0x80) << 8);

        mem_mapping_set_addr(&dev->bios_rom.mapping, addr, 0x8000);
    } else
        mem_mapping_disable(&dev->bios_rom.mapping);
}

/* ------------------------------------------------------------------------ */
/* 2D engine                                                                */
/* ------------------------------------------------------------------------ */

static inline uint8_t
laguna_rop3(uint8_t rop, uint8_t p, uint8_t s, uint8_t d)
{
    switch (rop) {
        case 0x00:
            return 0x00;
        case 0xff:
            return 0xff;
        case 0xcc:
            return s;
        case 0xf0:
            return p;
        case 0xaa:
            return d;
        case 0x55:
            return ~d;
        case 0x33:
            return ~s;
        case 0x0f:
            return ~p;
        case 0x66:
            return s ^ d;
        case 0x5a:
            return p ^ d;
        case 0x88:
            return s & d;
        case 0xee:
            return s | d;
        case 0xbb:
            return ~s | d;
        case 0x44:
            return s & ~d;
        case 0x22:
            return ~s & d;
        case 0x99:
            return ~(s ^ d);
        case 0x11:
            return ~(s | d);
        case 0x77:
            return ~(s & d);
        case 0xdd:
            return s | ~d;
        case 0xb8:
            return (p & ~s) | (d & s);
        case 0xe2:
            return (d & ~s) | (p & s);
        case 0xa0:
            return p & d;
        case 0xfa:
            return p | d;
        default:
            break;
    }

    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (rop & (1 << i))
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
    }
    return r;
}

static inline uint8_t
laguna_swizzle(uint8_t v)
{
    v = ((v & 0xf0) >> 4) | ((v & 0x0f) << 4);
    v = ((v & 0xcc) >> 2) | ((v & 0x33) << 2);
    v = ((v & 0xaa) >> 1) | ((v & 0x55) << 1);
    return v;
}

static inline uint8_t
laguna_color_byte(laguna_t *dev, uint32_t color, int k)
{
    (void) dev;
    return color >> ((k & 3) << 3);
}

/* Fetch one row of an operand (OP1 or OP2, op = 1/2) as colour bytes; for
   monochrome sources also the per-pixel bits. */
static void
laguna_fetch(laguna_t *dev, int op, int type, int pattern, int r, int dy, uint8_t *out, uint8_t *mono)
{
    int      Bpp   = dev->bltp.bpp_bytes;
    int      wb    = dev->bltp.wb;
    int      wpix  = dev->bltp.wpix;
    int      sat   = (op == 1) ? !!(dev->bltp.drawdef & 0x8000) : !!(dev->bltp.drawdef & 0x4000);
    uint32_t x     = dev->bltp.op_x[op];
    int      sy    = dev->bltp.op_y[op] + (dev->bltp.ydir ? -r : r);
    int      px0   = (dev->bltp.op_x[0] / Bpp) + (dev->bltp.patoff & 7);
    int      py    = (dy + ((dev->bltp.patoff >> 8) & 7)) & 7;
    const uint8_t *host = dev->blt.host_line;

    switch (type) {
        case OPS_SRAM:
            if (pattern) {
                for (int b = 0; b < wb; b++) {
                    int px = ((b / Bpp) + px0) & 7;
                    out[b] = dev->sram[op][(dev->bltp.op_sram[op] + (py * 8 + px) * Bpp + (b % Bpp)) & 127];
                }
            } else {
                for (int b = 0; b < wb; b++)
                    out[b] = dev->sram[op][(dev->bltp.op_sram[op] + b) & 127];
            }
            break;

        case OPS_RDRAM:
            if (pattern) {
                for (int b = 0; b < wb; b++) {
                    int      px = ((b / Bpp) + px0) & 7;
                    uint32_t a;

                    if (Bpp <= 2)
                        a = laguna_lin(dev, x + (py * 8 + px) * Bpp + (b % Bpp), dev->bltp.op_y[op]);
                    else
                        a = laguna_lin(dev, x + ((py & 3) * 8 + px) * Bpp + (b % Bpp), dev->bltp.op_y[op] + (py >> 2));
                    out[b] = dev->svga.vram[a];
                }
            } else {
                uint32_t a = laguna_lin(dev, x, sy);

                for (int b = 0; b < wb; b++)
                    out[b] = dev->svga.vram[(a + b) & dev->vram_mask];
            }
            break;

        case OPS_HOST: {
            int phase = dev->bltp.op_x[op] & 3;

            for (int b = 0; b < wb; b++)
                out[b] = host[phase + b];
            break;
        }

        case OPS_SRAM_MONO:
        case OPS_RDRAM_MONO:
        case OPS_HOST_MONO: {
            uint32_t fg = sat ? 0xffffffff : dev->bltp.fgcolor;
            uint32_t bg = sat ? 0x00000000 : dev->bltp.bgcolor;

            for (int p = 0; p < wpix; p++) {
                int bit;

                if (pattern) {
                    int     px = (p + px0) & 7;
                    uint8_t row;

                    if (type == OPS_SRAM_MONO)
                        row = dev->sram[op][((dev->bltp.op_msram[op] >> 3) + py) & 127];
                    else if (type == OPS_RDRAM_MONO)
                        row = dev->svga.vram[laguna_lin(dev, (x >> 3) + py, dev->bltp.op_y[op])];
                    else
                        row = host[py & 7];
                    bit = (row >> px) & 1;
                } else if (type == OPS_SRAM_MONO) {
                    uint32_t bi = dev->bltp.op_msram[op] + p;
                    bit = (dev->sram[op][(bi >> 3) & 127] >> (bi & 7)) & 1;
                } else if (type == OPS_RDRAM_MONO) {
                    uint32_t bi = x + p;
                    bit = (dev->svga.vram[laguna_lin(dev, bi >> 3, sy)] >> (bi & 7)) & 1;
                } else {
                    uint32_t bi = (dev->bltp.op_x[op] & 31) + p;
                    bit = (host[bi >> 3] >> (bi & 7)) & 1;
                }
                if (mono)
                    mono[p] = bit;
                for (int k = 0; k < Bpp; k++)
                    out[p * Bpp + k] = laguna_color_byte(dev, bit ? fg : bg, k);
            }
            break;
        }

        case OPS_FILL:
        default:
            for (int b = 0; b < wb; b++)
                out[b] = laguna_color_byte(dev, dev->bltp.bgcolor, b % Bpp);
            break;
    }
}

static void
laguna_rdq_push(laguna_t *dev, uint32_t v)
{
    if (dev->blt.rdq_count >= dev->blt.rdq_size) {
        int ns = dev->blt.rdq_size ? (dev->blt.rdq_size * 2) : 4096;

        dev->blt.rdq      = (uint32_t *) realloc(dev->blt.rdq, ns * sizeof(uint32_t));
        dev->blt.rdq_size = ns;
    }
    dev->blt.rdq[dev->blt.rdq_count++] = v;
}

/* Process one row of the current blit. */
static void
laguna_blt_row(laguna_t *dev, int r)
{
    static uint8_t D[LAGUNA_MAX_ROW], S[LAGUNA_MAX_ROW], P[LAGUNA_MAX_ROW], R[LAGUNA_MAX_ROW];
    static uint8_t monoP[LAGUNA_MAX_ROW];
    int            Bpp    = dev->bltp.bpp_bytes;
    int            wb     = dev->bltp.wb;
    int            wpix   = dev->bltp.wpix;
    uint8_t        rop    = dev->bltp.rop;
    int            op1    = (dev->bltp.bltdef >> 4) & 7;
    int            op2    = dev->bltp.bltdef & 7;
    int            pat1   = !!(dev->bltp.bltdef & 0x0080);
    int            pat2   = !!(dev->bltp.bltdef & 0x0008);
    int            res    = (dev->bltp.bltdef >> 12) & 7;
    int            trans  = !!(dev->bltp.drawdef & 0x0100);
    int            transne = !!(dev->bltp.drawdef & 0x0200);
    int            dy     = dev->bltp.op_y[0] + (dev->bltp.ydir ? -r : r);
    int            need_d = ((rop >> 1) ^ rop) & 0x55;
    int            need_s = ((rop >> 2) ^ rop) & 0x33;
    int            need_p = ((rop >> 4) ^ rop) & 0x0f;
    uint32_t       bm     = dev->bltp.bitmask;
    int            clip   = (dev->chip == LAGUNA_5465) && (dev->bltp.drawdef & 0x0800);
    int            px0    = dev->bltp.op_x[0] / Bpp;

    if (wb > LAGUNA_MAX_ROW)
        wb = LAGUNA_MAX_ROW;

    /* Fast paths: solid fill and plain copies into the frame buffer. */
    if (clip && (laguna_log_level >= 3))
        laguna_log("Laguna: clip row %d dy %d px0 %d wpix %d res %d\n", r, dy, px0, wpix, res);
    if (clip && (res == 1)) {
        if ((dy < dev->bltp.clip_ul_y) || (dy >= dev->bltp.clip_lr_y))
            return;
    }

    if ((res == 1) && !trans && !clip && (bm == 0xffffffff) && !pat1 && !pat2) {
        uint32_t da = laguna_lin(dev, dev->bltp.op_x[0], dy);

        if ((da + wb) <= dev->vram_size) {
            if ((rop == 0xcc) && (op1 == OPS_FILL)) {
                for (int b = 0; b < wb; b++)
                    dev->svga.vram[da + b] = laguna_color_byte(dev, dev->bltp.bgcolor, b % Bpp);
                laguna_mark(dev, da);
                laguna_mark(dev, da + wb - 1);
                return;
            }
            if ((rop == 0xf0) && (op2 == OPS_FILL)) {
                for (int b = 0; b < wb; b++)
                    dev->svga.vram[da + b] = laguna_color_byte(dev, dev->bltp.bgcolor, b % Bpp);
                laguna_mark(dev, da);
                laguna_mark(dev, da + wb - 1);
                return;
            }
            if (((rop == 0xcc) && (op1 == OPS_RDRAM)) || ((rop == 0xf0) && (op2 == OPS_RDRAM))) {
                int      op = (rop == 0xcc) ? 1 : 2;
                uint32_t sa = laguna_lin(dev, dev->bltp.op_x[op], dev->bltp.op_y[op] + (dev->bltp.ydir ? -r : r));

                if ((sa + wb) <= dev->vram_size) {
                    memmove(&dev->svga.vram[da], &dev->svga.vram[sa], wb);
                    laguna_mark(dev, da);
                    laguna_mark(dev, da + wb - 1);
                    return;
                }
            }
            if ((rop == 0x00) || (rop == 0xff)) {
                memset(&dev->svga.vram[da], rop, wb);
                laguna_mark(dev, da);
                laguna_mark(dev, da + wb - 1);
                return;
            }
        }
    }

    if (need_s || (op1 == OPS_HOST) || (op1 == OPS_HOST_MONO))
        laguna_fetch(dev, 1, op1, pat1, r, dy, S, NULL);
    if (need_p || trans)
        laguna_fetch(dev, 2, op2, pat2, r, dy, P, monoP);

    if (need_d) {
        if (dev->bltp.bltdef & 0x0100) {
            uint32_t a = laguna_lin(dev, dev->bltp.op_x[0], dy);

            for (int b = 0; b < wb; b++)
                D[b] = dev->svga.vram[(a + b) & dev->vram_mask];
        } else {
            for (int b = 0; b < wb; b++)
                D[b] = dev->sram[0][(dev->bltp.op_sram[0] + b) & 127];
        }
    }

    for (int b = 0; b < wb; b++)
        R[b] = laguna_rop3(rop, P[b], S[b], D[b]);

    switch (res) {
        case 1: { /* frame buffer */
            uint32_t a = laguna_lin(dev, dev->bltp.op_x[0], dy);

            for (int p = 0; p < wpix; p++) {
                if (clip && (((px0 + p) < dev->bltp.clip_ul_x) || ((px0 + p) >= dev->bltp.clip_lr_x)))
                    continue;
                if (trans) {
                    int eq;

                    if ((op2 >= OPS_SRAM_MONO) && (op2 <= OPS_HOST_MONO))
                        eq = !monoP[p];
                    else {
                        eq = 1;
                        for (int k = 0; k < Bpp; k++) {
                            if (P[p * Bpp + k] != laguna_color_byte(dev, dev->bltp.bgcolor, k)) {
                                eq = 0;
                                break;
                            }
                        }
                    }
                    if (transne ? !eq : eq)
                        continue;
                }
                for (int k = 0; k < Bpp; k++) {
                    int      b  = p * Bpp + k;
                    uint32_t da = (a + b) & dev->vram_mask;
                    uint8_t  m  = bm >> ((da & 3) << 3);

                    dev->svga.vram[da] = (dev->svga.vram[da] & ~m) | (R[b] & m);
                }
            }
            /* Bytes past the last whole pixel (byte extents) */
            for (int b = wpix * Bpp; b < wb; b++) {
                uint32_t da = (a + b) & dev->vram_mask;
                uint8_t  m  = bm >> ((da & 3) << 3);

                dev->svga.vram[da] = (dev->svga.vram[da] & ~m) | (R[b] & m);
            }
            laguna_mark(dev, a);
            laguna_mark(dev, a + wb - 1);
            break;
        }

        case 2: { /* host */
            int     phase = dev->bltp.op_x[0] & 7;
            int     n     = ((wb + phase + 7) >> 3) << 3;
            uint8_t buf[LAGUNA_MAX_ROW + 16];

            memset(buf, 0, n);
            memcpy(buf + phase, R, wb);
            for (int i = 0; i < n; i += 4)
                laguna_rdq_push(dev, buf[i] | (buf[i + 1] << 8) | (buf[i + 2] << 16) | ((uint32_t) buf[i + 3] << 24));
            break;
        }

        case 4:
        case 5:
        case 6:
        case 7:
            for (int b = 0; b < wb; b++) {
                int o = (dev->bltp.op_x[0] + b) & 127;

                if (res == 7) {
                    dev->sram[1][o] = R[b];
                    dev->sram[2][o] = R[b];
                } else
                    dev->sram[res - 4][o] = R[b];
            }
            break;

        default:
            break;
    }
}

static void
laguna_blt_finish_host(laguna_t *dev)
{
    if (dev->blt.host_active) {
        laguna_log("Laguna: host blit cut short at row %d of %d\n", dev->blt.host_row, dev->blt.host_rows);
        dev->blt.host_active = 0;
    }
}

static void
laguna_blt_start(laguna_t *dev, int byte_extent)
{
    int op1  = (dev->blt.bltdef >> 4) & 7;
    int op2  = dev->blt.bltdef & 7;
    int Bpp  = laguna_bpp_bytes(dev);
    int host = (op1 == OPS_HOST) || (op1 == OPS_HOST_MONO) || (op2 == OPS_HOST) || (op2 == OPS_HOST_MONO);
    int mono = (op1 == OPS_HOST_MONO) || ((op2 == OPS_HOST_MONO) && (op1 != OPS_HOST));

    (void) byte_extent;

    laguna_blt_finish_host(dev);

    dev->blt.bpp_bytes = Bpp;
    dev->blt.wb        = dev->blt.ext_x & 0x1fff;
    dev->blt.wpix      = dev->blt.wb / Bpp;
    dev->blt.ydir      = !!(dev->blt.bltdef & 0x8000);
    dev->blt.rop       = dev->blt.drawdef & 0xff;
    if (dev->blt.wb > LAGUNA_MAX_ROW)
        dev->blt.wb = LAGUNA_MAX_ROW;

    memcpy(&dev->bltp, &dev->blt, offsetof(struct laguna_blt_t, host_active));
    dev->bltp.bpp_bytes = dev->blt.bpp_bytes;
    dev->bltp.wb        = dev->blt.wb;
    dev->bltp.wpix      = dev->blt.wpix;
    dev->bltp.ydir      = dev->blt.ydir;
    dev->bltp.rop       = dev->blt.rop;

    laguna_log("Laguna: BLT bltdef %04x drawdef %04x op0 %x,%d op1 %x,%d op2 %x,%d ext %dx%d fg %08x bg %08x ctl %04x tile %02x clip %d,%d-%d,%d\n",
               dev->blt.bltdef, dev->blt.drawdef, dev->blt.op_x[0], dev->blt.op_y[0], dev->blt.op_x[1], dev->blt.op_y[1],
               dev->blt.op_x[2], dev->blt.op_y[2], dev->blt.ext_x, dev->blt.ext_y, dev->blt.fgcolor, dev->blt.bgcolor,
               dev->blt.control, dev->blt.tile_ctrl, dev->blt.clip_ul_x, dev->blt.clip_ul_y, dev->blt.clip_lr_x, dev->blt.clip_lr_y);

    if (((dev->blt.bltdef >> 12) & 7) == 2) {
        /* A new read: whatever was left unread goes. */
        dev->blt.rdq_count = 0;
        dev->blt.rdq_pos   = 0;
    }

    if (!dev->blt.ext_y || !dev->blt.wb)
        return;

    if (host) {
        int phase;

        if (mono) {
            int op = (op1 == OPS_HOST_MONO) ? 1 : 2;

            phase                = dev->blt.op_x[op] & 31;
            dev->blt.host_dwords = (dev->blt.wpix + phase + 31) >> 5;
        } else {
            int op = (op1 == OPS_HOST) ? 1 : 2;

            phase                = dev->blt.op_x[op] & 3;
            dev->blt.host_dwords = (dev->blt.wb + phase + 3) >> 2;
        }
        if (((op1 == OPS_HOST_MONO) || (op2 == OPS_HOST_MONO)) && ((op1 & 4) != (op2 & 4)) &&
            ((op1 == OPS_HOST) || (op2 == OPS_HOST)))
            laguna_log("Laguna: mixed colour and mono host operands\n");
        dev->blt.host_active = 1;
        dev->blt.host_row    = 0;
        dev->blt.host_rows   = dev->blt.ext_y;
        dev->blt.host_fill   = 0;
        return;
    }

    for (int r = 0; r < dev->blt.ext_y; r++)
        laguna_blt_row(dev, r);
}

static void
laguna_hostdata_write(laguna_t *dev, uint32_t val)
{
    if (!dev->blt.host_active)
        return;

    if (dev->bltp.control & 0x0400) {
        val = laguna_swizzle(val & 0xff) | (laguna_swizzle((val >> 8) & 0xff) << 8) |
              (laguna_swizzle((val >> 16) & 0xff) << 16) | ((uint32_t) laguna_swizzle(val >> 24) << 24);
    }

    int i = dev->blt.host_fill * 4;
    if (i + 4 <= (int) sizeof(dev->blt.host_line)) {
        dev->blt.host_line[i]     = val;
        dev->blt.host_line[i + 1] = val >> 8;
        dev->blt.host_line[i + 2] = val >> 16;
        dev->blt.host_line[i + 3] = val >> 24;
    }
    if (++dev->blt.host_fill >= dev->blt.host_dwords) {
        laguna_blt_row(dev, dev->blt.host_row);
        dev->blt.host_fill = 0;
        if (++dev->blt.host_row >= dev->blt.host_rows)
            dev->blt.host_active = 0;
    }
}

static uint32_t
laguna_hostdata_read(laguna_t *dev)
{
    if (dev->blt.rdq_pos < dev->blt.rdq_count) {
        uint32_t v = dev->blt.rdq[dev->blt.rdq_pos++];

        if (dev->blt.rdq_pos >= dev->blt.rdq_count)
            dev->blt.rdq_count = dev->blt.rdq_pos = 0;
        return v;
    }
    return 0xffffffff;
}

/* ------------------------------------------------------------------------ */
/* 2D register file                                                         */
/* ------------------------------------------------------------------------ */

static inline uint16_t
laguna_r16(laguna_t *dev, int reg)
{
    return dev->mmio[reg & 0x7ffe] | (dev->mmio[(reg & 0x7ffe) + 1] << 8);
}

static inline void
laguna_s16(laguna_t *dev, int reg, uint16_t val)
{
    dev->mmio[reg & 0x7ffe]       = val;
    dev->mmio[(reg & 0x7ffe) + 1] = val >> 8;
}

/* A 16-bit write to the 2D engine (reg 400h-7FFh, even). */
static void
laguna_2d_write16(laguna_t *dev, int reg, uint16_t val)
{
    int Bpp = laguna_bpp_bytes(dev);

    switch (reg) {
        case 0x400: /* STATUS: read only */
            return;
        case 0x402:
            dev->blt.control = val & 0x7d0f;
            laguna_s16(dev, reg, dev->blt.control);
            dev->cursor_cache_valid = 0;
            return;
        case 0x404:
            dev->blt.offset_2d = val >> 8;
            break;
        case 0x406:
            dev->blt.timeout   = val & 0x7f;
            dev->blt.tile_ctrl = val >> 8;
            dev->cursor_cache_valid = 0;
            break;

        case 0x520:
        case 0x540:
        case 0x560:
            val = (val & 0x1fff) * Bpp;
            dev->blt.op_x[((reg - 0x520) >> 5) & 3] = val;
            laguna_s16(dev, reg, val);
            laguna_s16(dev, reg + 4, val);
            return;
        case 0x524:
        case 0x544:
        case 0x564:
            dev->blt.op_x[((reg - 0x520) >> 5) & 3] = val;
            laguna_s16(dev, reg, val);
            laguna_s16(dev, reg - 4, val);
            return;
        case 0x522:
        case 0x542:
        case 0x562:
        case 0x526:
        case 0x546:
        case 0x566:
            val &= 0x3fff;
            dev->blt.op_y[((reg - 0x520) >> 5) & 3] = val;
            laguna_s16(dev, (reg & ~4), val);
            laguna_s16(dev, (reg | 4), val);
            return;
        case 0x528:
        case 0x548:
        case 0x568:
            val = (val & 0x7f) * Bpp;
            dev->blt.op_sram[((reg - 0x520) >> 5) & 3] = val & 0x7f;
            break;
        case 0x54a:
        case 0x56a:
            dev->blt.op_msram[((reg - 0x520) >> 5) & 3] = val & 0x1fff;
            break;
        case 0x52a:
            dev->blt.patoff = val & 0x0707;
            break;
        case 0x590:
            dev->blt.clip_ul_x = val;
            break;
        case 0x592:
            dev->blt.clip_ul_y = val;
            break;
        case 0x594:
            dev->blt.clip_lr_x = val;
            break;
        case 0x596:
            dev->blt.clip_lr_y = val;
            break;
        case 0x584:
            dev->blt.drawdef = val;
            break;
        case 0x586:
            dev->blt.bltdef = val;
            break;
        case 0x588:
            dev->blt.monoqw = val & 0x3f;
            break;
        case 0x5e0:
            dev->blt.fgcolor = (dev->blt.fgcolor & 0xffff0000) | val;
            break;
        case 0x5e2:
            dev->blt.fgcolor = (dev->blt.fgcolor & 0x0000ffff) | (val << 16);
            break;
        case 0x5e4:
            dev->blt.bgcolor = (dev->blt.bgcolor & 0xffff0000) | val;
            break;
        case 0x5e6:
            dev->blt.bgcolor = (dev->blt.bgcolor & 0x0000ffff) | (val << 16);
            break;
        case 0x5e8:
            dev->blt.bitmask = (dev->blt.bitmask & 0xffff0000) | val;
            break;
        case 0x5ea:
            dev->blt.bitmask = (dev->blt.bitmask & 0x0000ffff) | (val << 16);
            break;

        /* Extents: _XEX start on the X half, _EX on the Y half. */
        case 0x600:
        case 0x604:
        case 0x608:
            dev->blt.ext_x = (val & 0xfff) * Bpp;
            laguna_s16(dev, reg, dev->blt.ext_x);
            laguna_blt_start(dev, 0);
            return;
        case 0x620:
        case 0x628:
            dev->blt.ext_x = val & 0xfff;
            laguna_s16(dev, reg, val);
            laguna_blt_start(dev, 1);
            return;
        case 0x700:
        case 0x704:
        case 0x708:
            dev->blt.ext_x = (val & 0xfff) * Bpp;
            laguna_s16(dev, reg, dev->blt.ext_x);
            return;
        case 0x720:
        case 0x728:
            dev->blt.ext_x = val & 0xfff;
            break;
        case 0x602:
        case 0x606:
        case 0x60a:
        case 0x622:
        case 0x62a:
            dev->blt.ext_y = val & 0x1fff;
            break;
        case 0x702:
        case 0x706:
        case 0x70a:
        case 0x722:
        case 0x72a:
            dev->blt.ext_y = val & 0x1fff;
            laguna_s16(dev, reg, val);
            laguna_blt_start(dev, (reg & 0x20) != 0);
            return;

        default:
            break;
    }
    laguna_s16(dev, reg, val);
}

static uint16_t
laguna_2d_read16(laguna_t *dev, int reg)
{
    switch (reg) {
        case 0x400:
            return (dev->blt.rdq_pos < dev->blt.rdq_count) ? 0x8000 : 0x0000;
        case 0x402:
            return dev->blt.control;
        case 0x404:
            return 0x19 | (dev->blt.offset_2d << 8);
        case 0x406:
            return dev->blt.timeout | (dev->blt.tile_ctrl << 8);
        default:
            return laguna_r16(dev, reg);
    }
}

/* ------------------------------------------------------------------------ */
/* Low MMIO registers (000h-3FFh)                                           */
/* ------------------------------------------------------------------------ */

static void
laguna_low_write8(laguna_t *dev, int reg, uint8_t val)
{
    svga_t *svga = &dev->svga;

    if (reg < 0x80) {
        if (!(reg & 3)) {
            uint8_t idx = reg >> 2;

            svga->crtcreg = idx;
            laguna_out(0x3d5, val, dev);
        }
        return;
    }

    switch (reg) {
        case 0x80:
            laguna_out(0x3c2, val, dev);
            return;
        case 0x84:
            svga->seqregs[0x0e] = val;
            svga_recalctimings(svga);
            return;
        case 0x88:
            svga->seqregs[0x1e] = val;
            svga_recalctimings(svga);
            return;
        case 0x8c:
            dev->bclk = val;
            return;
        case 0x90:
            svga->seqregs[0x18] = val & ~0x01;
            return;
        case 0xa0:
            laguna_out(0x3c6, val, dev);
            return;
        case 0xa4:
            laguna_out(0x3c7, val, dev);
            return;
        case 0xa8:
            laguna_out(0x3c8, val, dev);
            return;
        case 0xac:
            laguna_out(0x3c9, val, dev);
            return;
        case 0xb0:
            dev->pal_state = val & 0xc8;
            dev->ext_pos   = 0;
            return;
        default:
            break;
    }

    if ((reg >= 0x300) && (reg < 0x400)) {
        laguna_cfg_write(dev, reg & 0xff, val);
        return;
    }

    dev->mmio[reg] = val;

    switch (reg & ~1) {
        case 0xc0:
            dev->format = laguna_r16(dev, 0xc0);
            svga->fullchange = changeframecount;
            svga_recalctimings(svga);
            laguna_update_cursor(dev);
            break;
        case 0xe0:
            dev->cursor_x = laguna_r16(dev, 0xe0);
            laguna_update_cursor(dev);
            break;
        case 0xe2:
            dev->cursor_y = laguna_r16(dev, 0xe2);
            laguna_update_cursor(dev);
            break;
        case 0xe4:
            dev->cursor_preset = laguna_r16(dev, 0xe4);
            laguna_update_cursor(dev);
            break;
        case 0xe6:
            dev->misc_ctrl = laguna_r16(dev, 0xe6);
            laguna_update_cursor(dev);
            break;
        case 0xe8:
            dev->cursor_addr = laguna_r16(dev, 0xe8);
            break;
        case 0xea:
            dev->dttc = laguna_r16(dev, 0xea);
            svga_recalctimings(svga);
            break;
        case 0x144:
            dev->ssa = laguna_r16(dev, 0x144);
            dev->mbuf_ctrl |= 0x01;
            svga_recalctimings(svga);
            break;
        case 0x148:
            dev->mbuf_ctrl = (dev->mbuf_ctrl & 0xc0) | (dev->mmio[0x148] & 0x33);
            svga_recalctimings(svga);
            break;
        case 0x200:
            dev->rif_ctrl = laguna_r16(dev, 0x200);
            break;
        case 0x202:
            dev->rac_ctrl = laguna_r16(dev, 0x202) & ~0x0100;
            break;
        case 0x204:
            dev->rambus_trans = laguna_r16(dev, 0x204);
            break;
        case 0x280:
            dev->serial = laguna_r16(dev, 0x280);
            i2c_gpio_set(dev->i2c, !!(dev->serial & 0x80), !!(dev->serial & 0x01));
            break;
        case 0x2c0:
            if (dev->chip == LAGUNA_5465)
                dev->bclk = dev->mmio[0x2c0];
            break;
        case 0x2c4:
            dev->tile_ctrl65 = laguna_r16(dev, 0x2c4);
            svga_recalctimings(svga);
            break;
        default:
            break;
    }
}

static uint8_t
laguna_low_read8(laguna_t *dev, int reg)
{
    svga_t *svga = &dev->svga;

    if (reg < 0x80) {
        if (!(reg & 3)) {
            svga->crtcreg = reg >> 2;
            return laguna_in(0x3d5, dev);
        }
        return 0x00;
    }

    switch (reg) {
        case 0x80:
            return svga->miscout;
        case 0x84:
            return svga->seqregs[0x0e];
        case 0x88:
            return svga->seqregs[0x1e];
        case 0x8c:
            return dev->bclk;
        case 0x90:
            return svga->seqregs[0x18];
        case 0x94:
        case 0x98:
            return 0x00;
        case 0xa0:
            return laguna_in(0x3c6, dev);
        case 0xa4:
            return laguna_in(0x3c7, dev);
        case 0xa8:
            return laguna_in(0x3c8, dev);
        case 0xac:
            return laguna_in(0x3c9, dev);
        case 0xb0:
            return dev->pal_state | ((svga->dac_pos) & 3);
        case 0x140:
            return svga->vc & 0xff;
        case 0x141:
            return (svga->vc >> 8) & 0x0f;
        case 0x148: {
            uint8_t ret = (dev->mbuf_ctrl & 0x33) | ((svga->cgastat & 0x08) ? 0xc0 : 0x00);
            return ret;
        }
        case 0x1fe: /* GPIO configuration: disabled */
            return 0x03;
        case 0x1ff:
            return 0x00;
        case 0x200:
            return dev->rif_ctrl & 0xff;
        case 0x201:
            return dev->rif_ctrl >> 8;
        case 0x202:
            return (dev->rac_ctrl | 0x0100) & 0xff;
        case 0x203:
            return (dev->rac_ctrl | 0x0100) >> 8;
        case 0x204:
            return dev->rambus_trans & 0xff;
        case 0x205:
            return dev->rambus_trans >> 8;
        case 0x280:
            return (dev->serial & 0x81);
        case 0x281: {
            uint8_t ret = 0;

            if (i2c_gpio_get_scl(dev->i2c) && (dev->serial & 0x80))
                ret |= 0x80;
            if (i2c_gpio_get_sda(dev->i2c) && (dev->serial & 0x01))
                ret |= 0x01;
            return ret;
        }
        case 0x2c0:
            return dev->bclk;
        default:
            break;
    }

    if ((reg >= 0x300) && (reg < 0x400))
        return laguna_cfg_read(dev, reg & 0xff);

    return dev->mmio[reg];
}

/* ------------------------------------------------------------------------ */
/* MMIO dispatch                                                            */
/* ------------------------------------------------------------------------ */

static void
laguna_reg_write(laguna_t *dev, int reg, uint32_t val, int size)
{
    if (reg & 0x4000) {
        int r = reg & 0xfff;

        if (r >= 0x800)
            return; /* 3D host data and texture ports */
        for (int i = 0; i < size; i++)
            dev->regs3d[(r + i) & 0xfff] = val >> (i * 8);
        return;
    }

    reg &= 0xfff;

    if (reg >= 0x800) {
        if (size == 4)
            laguna_hostdata_write(dev, val);
        else if (size == 2)
            laguna_hostdata_write(dev, val & 0xffff);
        return;
    }

    if (reg >= 0x400) {
        if (laguna_log_level >= 2)
            laguna_log("Laguna: 2D write %03x <- %08x (%d)\n", reg, val, size);
        if (size == 1) {
            uint16_t v = laguna_r16(dev, reg);

            if (reg & 1)
                v = (v & 0x00ff) | (val << 8);
            else
                v = (v & 0xff00) | (val & 0xff);
            if (reg == 0x404 || reg == 0x405 || reg == 0x406 || reg == 0x407) {
                if (reg == 0x405)
                    dev->blt.offset_2d = val;
                else if (reg == 0x406)
                    dev->blt.timeout = val & 0x7f;
                else if (reg == 0x407) {
                    dev->blt.tile_ctrl      = val;
                    dev->cursor_cache_valid = 0;
                }
                dev->mmio[reg] = val;
                return;
            }
            laguna_2d_write16(dev, reg & ~1, v);
        } else if (size == 2)
            laguna_2d_write16(dev, reg & ~1, val);
        else {
            /* XEX starts on X: give it Y first. */
            if ((reg >= 0x600) && (reg < 0x700)) {
                laguna_2d_write16(dev, reg + 2, val >> 16);
                laguna_2d_write16(dev, reg, val & 0xffff);
            } else {
                laguna_2d_write16(dev, reg, val & 0xffff);
                laguna_2d_write16(dev, reg + 2, val >> 16);
            }
        }
        return;
    }

    if ((reg & ~3) != 0xac)
        laguna_log("Laguna: MMIO write %03x <- %08x (%d) @%04x:%08x\n", reg, val, size, CS, cpu_state.pc);

    /* Rambus data: one transaction per access. */
    if ((reg & ~3) == 0x240) {
        laguna_rambus_write(dev, val);
        return;
    }

    for (int i = 0; i < size; i++)
        laguna_low_write8(dev, reg + i, val >> (i * 8));
}

static uint32_t
laguna_reg_read(laguna_t *dev, int reg, int size)
{
    uint32_t ret = 0;

    if (reg & 0x4000) {
        int r = reg & 0xfff;

        if ((r & ~3) == 0x13c) /* STATUS0_3D: idle */
            return 0;
        if ((r & ~3) == 0x424) /* PF_STATUS_3D: idle, coprocessor mode */
            return 0;
        for (int i = 0; i < size; i++)
            ret |= dev->regs3d[(r + i) & 0xfff] << (i * 8);
        return ret;
    }

    reg &= 0xfff;

    if (reg >= 0x800) {
        if (size == 4)
            return laguna_hostdata_read(dev);
        return laguna_hostdata_read(dev) & ((size == 2) ? 0xffff : 0xff);
    }

    if (reg >= 0x400) {
        if (size == 4)
            return laguna_2d_read16(dev, reg & ~1) | ((uint32_t) laguna_2d_read16(dev, (reg & ~1) + 2) << 16);
        if (size == 2)
            return laguna_2d_read16(dev, reg & ~1);
        return (laguna_2d_read16(dev, reg & ~1) >> ((reg & 1) << 3)) & 0xff;
    }

    if ((reg & ~3) == 0x240) {
        ret = laguna_rambus_read(dev);
        return ret >> ((reg & 3) << 3);
    }

    for (int i = 0; i < size; i++)
        ret |= laguna_low_read8(dev, reg + i) << (i * 8);
    return ret;
}

static void
laguna_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x7fff;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0x4000) | (off & 0xfff);

    laguna_swap_ap(ap, &reg, 1);
    laguna_reg_write(dev, reg, val, 1);
}

static void
laguna_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x7fff;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0x4000) | (off & 0xfff);

    laguna_swap_ap(ap, &reg, 2);
    laguna_reg_write(dev, reg, laguna_swap16(ap, val), 2);
}

static void
laguna_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x7fff;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0x4000) | (off & 0xfff);

    laguna_reg_write(dev, reg, laguna_swap32(ap, val), 4);
}

static uint8_t
laguna_mmio_readb(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x7fff;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0x4000) | (off & 0xfff);

    laguna_swap_ap(ap, &reg, 1);
    return laguna_reg_read(dev, reg, 1);
}

static uint16_t
laguna_mmio_readw(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x7fff;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0x4000) | (off & 0xfff);

    laguna_swap_ap(ap, &reg, 2);
    return laguna_swap16(ap, laguna_reg_read(dev, reg, 2));
}

static uint32_t
laguna_mmio_readl(uint32_t addr, void *priv)
{
    laguna_t *dev = (laguna_t *) priv;
    uint32_t  off = addr & 0x7fff;
    uint32_t  ap  = (off >> 12) & 3;
    uint32_t  reg = (off & 0x4000) | (off & 0xfff);

    return laguna_swap32(ap, laguna_reg_read(dev, reg, 4));
}

/* ------------------------------------------------------------------------ */
/* Device                                                                   */
/* ------------------------------------------------------------------------ */

static void
laguna_reset_regs(laguna_t *dev)
{
    svga_t *svga = &dev->svga;

    memset(dev->mmio, 0, sizeof(dev->mmio));
    memset(dev->regs3d, 0, sizeof(dev->regs3d));
    memset(&dev->sram, 0, sizeof(dev->sram));

    dev->blt.host_active = 0;
    dev->blt.rdq_count   = 0;
    dev->blt.rdq_pos     = 0;
    dev->blt.control     = 0;
    dev->blt.tile_ctrl   = 0x08;
    dev->blt.bitmask     = 0xffffffff;
    dev->blt.offset_2d   = 0;

    dev->pci_regs[0x04] = 0;
    dev->pci_regs[0x3c] = 0xff;
    dev->vs_control     = 0x81000000 | 0x00800000 | 0x000c0000 | 0x3400 | 0x58;
    dev->format         = 0;
    dev->dttc           = 0x0100;
    dev->misc_ctrl      = 0;
    dev->pal_state      = 0;
    dev->mbuf_ctrl      = 0;
    dev->bclk           = 0x12;
    dev->rif_ctrl       = 0x1ac1;
    dev->rac_ctrl       = 0x8000 | 0x0800 | 0x0080;
    dev->cursor_cache_valid = 0;

    /* VCLK reset values (HRM 4.24) */
    svga->seqregs[0x0b] = 0x3b;
    svga->seqregs[0x1b] = 0x66;
    svga->seqregs[0x0c] = 0x2f;
    svga->seqregs[0x1c] = 0x5b;
    svga->seqregs[0x0d] = 0x30;
    svga->seqregs[0x1d] = 0x45;
    svga->seqregs[0x0e] = 0x33;
    svga->seqregs[0x1e] = 0x7e;
    svga->seqregs[0x07] = 0;
    svga->packed_chain4 = 0;

    laguna_rdram_reset(dev);
    laguna_update_cursor(dev);
    laguna_recalc_banking(dev);
}

static void *
laguna_init(const device_t *info)
{
    laguna_t   *dev = (laguna_t *) calloc(1, sizeof(laguna_t));
    const char *rom;

    laguna_log_level = getenv("BEIGE_LAGUNA_LOG") ? atoi(getenv("BEIGE_LAGUNA_LOG")) : 0;

    dev->chip = info->local & 0xff;
    dev->agp  = !!(info->flags & DEVICE_AGP);

    rom = device_get_bios_file(info, device_get_config_bios("bios"), 0);

    dev->device_id = (dev->chip == LAGUNA_5465) ? 0x00d6 : ((dev->chip == LAGUNA_5464) ? 0x00d4 : 0x00d0);
    dev->revision  = 0x00;

    dev->vram_size = device_get_config_int("memory") << 20;
    dev->vram_mask = dev->vram_size - 1;
    dev->n_rdram   = dev->vram_size >> 21;
    if (dev->n_rdram < 1)
        dev->n_rdram = 1;

    rom_init(&dev->bios_rom, rom, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);
    dev->subsys_vendor = dev->bios_rom.rom[0x7ff8] | (dev->bios_rom.rom[0x7ff9] << 8);
    dev->subsys_id     = dev->bios_rom.rom[0x7ffa] | (dev->bios_rom.rom[0x7ffb] << 8);

    svga_init(info, &dev->svga, dev, dev->vram_size,
              laguna_recalctimings, laguna_in, laguna_out,
              laguna_hwcursor_draw, NULL);
    dev->svga.hwcursor.cur_xsize = 64;
    dev->svga.hwcursor.cur_ysize = 64;
    dev->svga.decode_mask        = dev->vram_mask;
    dev->svga.vram_mask          = dev->vram_mask;
    dev->svga.vram_max           = dev->vram_size;
    dev->svga.force_old_addr     = 1;
    mem_mapping_set_handler(&dev->svga.mapping, laguna_vga_read, laguna_vga_readw, laguna_vga_readl,
                            laguna_vga_write, laguna_vga_writew, laguna_vga_writel);

    video_inform(VIDEO_FLAG_TYPE_SPECIAL, dev->agp ? &timing_laguna_agp : &timing_laguna_pci);

    mem_mapping_add(&dev->lfb_mapping, 0, 0,
                    laguna_lfb_readb, laguna_lfb_readw, laguna_lfb_readl,
                    laguna_lfb_writeb, laguna_lfb_writew, laguna_lfb_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio_mapping, 0, 0,
                    laguna_mmio_readb, laguna_mmio_readw, laguna_mmio_readl,
                    laguna_mmio_writeb, laguna_mmio_writew, laguna_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->lfb_mapping);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_disable(&dev->svga.mapping);

    laguna_reset_regs(dev);

    pci_add_card(dev->agp ? PCI_ADD_AGP : PCI_ADD_NORMAL, laguna_pci_read, laguna_pci_write, dev, &dev->pci_slot);

    dev->i2c = i2c_gpio_init("ddc_cl_gd546x");
    dev->ddc = ddc_init(i2c_gpio_get_bus(dev->i2c));

    for (int i = 0; i < 16; i++)
        dev->extpallook[i] = 0xff000000;

    return dev;
}

static void
laguna_close(void *priv)
{
    laguna_t *dev = (laguna_t *) priv;

    svga_close(&dev->svga);
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);
    free(dev->blt.rdq);
    free(dev);
}

static void
laguna_reset(void *priv)
{
    laguna_t *dev = (laguna_t *) priv;

    io_removehandler(0x03c0, 0x0020, laguna_in, NULL, NULL, laguna_out, NULL, NULL, dev);
    laguna_reset_regs(dev);
    laguna_recalc_mapping(dev);
}

static void
laguna_speed_changed(void *priv)
{
    laguna_t *dev = (laguna_t *) priv;

    svga_recalctimings(&dev->svga);
}

static void
laguna_force_redraw(void *priv)
{
    laguna_t *dev = (laguna_t *) priv;

    dev->svga.fullchange = changeframecount;
}

#define LAGUNA_MEMORY_CONFIG(def)                         \
    {                                                     \
        .name           = "memory",                       \
        .description    = "Memory size",                  \
        .type           = CONFIG_SELECTION,               \
        .default_string = NULL,                           \
        .default_int    = def,                            \
        .file_filter    = NULL,                           \
        .spinner        = { 0 },                          \
        .selection      = {                               \
            { .description = "2 MB", .value = 2 },        \
            { .description = "4 MB", .value = 4 },        \
            { .description = "6 MB", .value = 6 },        \
            { .description = "8 MB", .value = 8 },        \
            { .description = ""                 }         \
        },                                                \
        .bios           = { { 0 } }                       \
    }

static const device_config_t gd5464_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "cl_163a",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            { .name = "Cirrus Logic 1.63a", .internal_name = "cl_163a", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5464_163A, "" } },
            { .name = "Cirrus Logic 1.45a (5934-1)", .internal_name = "cl_145a", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5464_145A, "" } },
            { .name = "DSystems Wizard 3D 1.44a", .internal_name = "wizard3d_144a", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5464_WIZARD3D, "" } },
            { .files_no = 0 }
        }
    },
    LAGUNA_MEMORY_CONFIG(4),
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t gd5465_agp_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "cl_170d",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            { .name = "Cirrus Logic 1.70d", .internal_name = "cl_170d", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_170D, "" } },
            { .name = "Chaintech GA-5465AS 1.62c", .internal_name = "chaintech_162c", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_CHAINTECH, "" } },
            { .name = "PINE PT-5965 1.71e", .internal_name = "pine_171e", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_PINE, "" } },
            { .files_no = 0 }
        }
    },
    LAGUNA_MEMORY_CONFIG(4),
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t gd5465_pci_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS",
        .type           = CONFIG_BIOS,
        .default_string = "imageaccel3",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            { .name = "Cornerstone ImageAccel 3 2.00 b1", .internal_name = "imageaccel3", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_IMAGEACCEL3, "" } },
            { .name = "Cirrus Logic 1.70d", .internal_name = "cl_170d", .bios_type = BIOS_NORMAL,
              .files_no = 1, .local = 0, .size = 32768, .files = { ROM_GD5465_170D, "" } },
            { .files_no = 0 }
        }
    },
    LAGUNA_MEMORY_CONFIG(4),
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t gd5464_pci_device = {
    .name          = "Cirrus Logic GD5464 (Laguna3D) PCI",
    .internal_name = "cl_gd5464_pci",
    .flags         = DEVICE_PCI,
    .local         = LAGUNA_5464,
    .init          = laguna_init,
    .close         = laguna_close,
    .reset         = laguna_reset,
    .available     = NULL,
    .speed_changed = laguna_speed_changed,
    .force_redraw  = laguna_force_redraw,
    .config        = gd5464_config
};

const device_t gd5465_agp_device = {
    .name          = "Cirrus Logic GD5465 (Laguna3D) AGP",
    .internal_name = "cl_gd5465_agp",
    .flags         = DEVICE_AGP,
    .local         = LAGUNA_5465,
    .init          = laguna_init,
    .close         = laguna_close,
    .reset         = laguna_reset,
    .available     = NULL,
    .speed_changed = laguna_speed_changed,
    .force_redraw  = laguna_force_redraw,
    .config        = gd5465_agp_config
};

const device_t gd5465_pci_device = {
    .name          = "Cirrus Logic GD5465 (Laguna3D) PCI",
    .internal_name = "cl_gd5465_pci",
    .flags         = DEVICE_PCI,
    .local         = LAGUNA_5465 | LAGUNA_FLAG_PCI,
    .init          = laguna_init,
    .close         = laguna_close,
    .reset         = laguna_reset,
    .available     = NULL,
    .speed_changed = laguna_speed_changed,
    .force_redraw  = laguna_force_redraw,
    .config        = gd5465_pci_config
};
