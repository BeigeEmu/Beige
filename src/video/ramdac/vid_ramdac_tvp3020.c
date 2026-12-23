/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Emulation of the Texas Instruments TVP3020 Viewpoint video
 *          interface palette (data manual SLAS080A, June 1994): three
 *          register select lines -- the VGA palette ports, then an index
 *          and a data register for the extended registers -- the
 *          multiplex modes as pixel depths, and the 64x64 sprite cursor.
 *
 *          The VGA pass-through port, the auxiliary window, port select
 *          and color-key switching, overscan and horizontal zoom are not
 *          emulated (the registers are kept); neither is the crosshair
 *          cursor.
 *
 * Authors: Beige contributors.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include <beige/plat_unused.h>

typedef struct tvp3020_ramdac_t {
    uint8_t  ind_idx;
    uint8_t  regs[0x40];
    uint8_t  cursor_ram[1024];
    uint16_t cram_addr;
    int      hwc_x;
    int      hwc_y;
    uint32_t cursor_col[2];

    /* The general-purpose I/O terminals I/O4-I/O0 as the board sees them (2.10). */
    void (*gpio)(uint8_t oe, uint8_t data, void *priv);
    void    *gpio_priv;

    /* Beige: the TVP3025 (a TVP3020 with three PLLs, ID 25h): the PLL
       address register 2Ch and N/M/P for the pixel (2Dh), memory (2Eh) and
       loop (2Fh) clocks. */
    int      tvp3025;
    uint8_t  pll_addr;
    uint8_t  pll[3][3];
} tvp3020_ramdac_t;

static void
tvp3020_gpio_update(tvp3020_ramdac_t *ramdac)
{
    if (ramdac->gpio)
        ramdac->gpio(ramdac->regs[0x2a] & 0x1f, ramdac->regs[0x2b] & 0x1f, ramdac->gpio_priv);
}

/* The registers' reset values (Table 2-2): VGA pass-through, the I/O terminals inputs. */
static void
tvp3020_reset_regs(tvp3020_ramdac_t *ramdac)
{
    memset(ramdac->regs, 0x00, sizeof(ramdac->regs));
    ramdac->regs[0x04] = 0x1f;
    ramdac->regs[0x05] = 0x1f;
    ramdac->regs[0x18] = 0x80;
    ramdac->regs[0x19] = 0x98;
    ramdac->regs[0x1b] = 0x3e;
    ramdac->regs[0x1d] = 0x20;
    ramdac->regs[0x29] = 0x09;
    ramdac->regs[0x30] = ramdac->regs[0x32] = ramdac->regs[0x34] = ramdac->regs[0x36] = 0x01;
    ramdac->regs[0x31] = ramdac->regs[0x33] = ramdac->regs[0x35] = ramdac->regs[0x37] = 0xff;
    ramdac->regs[0x38] = 0x10;
    ramdac->hwc_x      = 0;
    ramdac->hwc_y      = 0;
}

/* Multiplex-control registers 1 and 2 (Table 2-6) as a pixel depth. */
static void
tvp3020_set_bpp(tvp3020_ramdac_t *ramdac, svga_t *svga)
{
    const uint8_t mcr1 = ramdac->regs[0x18];
    const uint8_t mcr2 = ramdac->regs[0x19];

    if (mcr1 & 0x80) {
        /* Pseudo-color (or VGA pass-through): MCR2 bits 4-3 give the bit planes. */
        svga->bpp = ((mcr2 & 0x18) == 0x10) ? 4 : 8;
    } else {
        switch (mcr1 & 0x07) {
            case 0x04: /* 5-5-5 TARGA */
                svga->bpp = 15;
                break;
            case 0x01: /* 4-4-4 */
            case 0x03: /* 6-6-4 */
            case 0x05: /* 5-6-5 XGA */
                svga->bpp = 16;
                break;
            case 0x06: /* 24 bits on a 32-bit bus */
            case 0x07:
                svga->bpp = 32;
                break;
            default:
                break;
        }
    }
    svga_recalctimings(svga);
}

static void
tvp3020_update_cursor(tvp3020_ramdac_t *ramdac, svga_t *svga)
{
    svga->dac_hwcursor.cur_xsize = svga->dac_hwcursor.cur_ysize = 64;
    /* The sprite's (0,0) is the crosshair position less the sprite origin (2.5.3). */
    svga->dac_hwcursor.x   = ramdac->hwc_x - (ramdac->regs[0x04] & 0x3f);
    svga->dac_hwcursor.y   = ramdac->hwc_y - (ramdac->regs[0x05] & 0x3f);
    svga->dac_hwcursor.ena = !!(ramdac->regs[0x06] & 0x40);
}

static void
tvp3020_ind_write(tvp3020_ramdac_t *ramdac, svga_t *svga, uint8_t val)
{
    const uint8_t idx = ramdac->ind_idx;

    if (idx >= 0x40) {
        /* FFh: the reset register; a write initializes all the other registers (2.11.2). */
        if (idx == 0xff) {
            tvp3020_reset_regs(ramdac);
            tvp3020_update_cursor(ramdac, svga);
            tvp3020_gpio_update(ramdac);
            tvp3020_set_bpp(ramdac, svga);
        }
        return;
    }

    switch (idx) {
        case 0x08: /* cursor-RAM address LSB */
            ramdac->cram_addr = (ramdac->cram_addr & 0x300) | val;
            break;
        case 0x09: /* cursor-RAM address MSB */
            ramdac->cram_addr = (ramdac->cram_addr & 0x0ff) | ((val & 0x03) << 8);
            break;
        case 0x0a: /* cursor-RAM data */
            ramdac->cursor_ram[ramdac->cram_addr] = val;
            ramdac->cram_addr                     = (ramdac->cram_addr + 1) & 0x3ff;
            break;
        case 0x2c: /* TVP3025 PLL address: one index for the three PLLs (as
                      XFree86's i128 driver reads them: 2Ch = 0/1/2, then 2Dh-2Fh) */
            if (ramdac->tvp3025) {
                ramdac->pll_addr = val & 3;
                if (ramdac->pll_addr > 2)
                    ramdac->pll_addr = 0;
                return;
            }
            ramdac->regs[idx] = val;
            break;
        case 0x2d:
        case 0x2e:
        case 0x2f:
            if (ramdac->tvp3025) {
                ramdac->pll[idx - 0x2d][ramdac->pll_addr] = val;
                ramdac->pll_addr = (ramdac->pll_addr + 1) % 3;
                if (idx == 0x2d)
                    svga_recalctimings(svga);
                return;
            }
            ramdac->regs[idx] = val;
            break;
        case 0x3b: /* read-only */
        case 0x3c:
        case 0x3d:
        case 0x3f:
            break;
        default:
            ramdac->regs[idx] = val;
            break;
    }

    switch (idx) {
        case 0x00:
        case 0x01:
            ramdac->hwc_x = ramdac->regs[0x00] | ((ramdac->regs[0x01] & 0x0f) << 8);
            tvp3020_update_cursor(ramdac, svga);
            break;
        case 0x02:
        case 0x03:
            ramdac->hwc_y = ramdac->regs[0x02] | ((ramdac->regs[0x03] & 0x0f) << 8);
            tvp3020_update_cursor(ramdac, svga);
            break;
        case 0x04:
        case 0x05:
        case 0x06:
            tvp3020_update_cursor(ramdac, svga);
            break;
        case 0x18:
        case 0x19:
            tvp3020_set_bpp(ramdac, svga);
            break;
        case 0x1a: /* input-clock selection */
            svga_recalctimings(svga);
            break;
        case 0x23:
        case 0x24:
        case 0x25:
        case 0x26:
        case 0x27:
        case 0x28:
            ramdac->cursor_col[0] = makecol32(ramdac->regs[0x23], ramdac->regs[0x24], ramdac->regs[0x25]);
            ramdac->cursor_col[1] = makecol32(ramdac->regs[0x26], ramdac->regs[0x27], ramdac->regs[0x28]);
            break;
        case 0x2a:
        case 0x2b:
            tvp3020_gpio_update(ramdac);
            break;
        default:
            break;
    }
}

static uint8_t
tvp3020_ind_read(tvp3020_ramdac_t *ramdac)
{
    const uint8_t idx = ramdac->ind_idx;
    uint8_t       ret;

    switch (idx) {
        case 0x0a:
            ret               = ramdac->cursor_ram[ramdac->cram_addr];
            ramdac->cram_addr = (ramdac->cram_addr + 1) & 0x3ff;
            return ret;
        case 0x3a: /* sense test (2.9.2): D7 the disable bit, D2-D0 the R/G/B comparators, low
                      with the terminated outputs of a monitor at black */
            return ramdac->regs[0x3a] & 0x80;
        case 0x2c:
            if (ramdac->tvp3025)
                return ramdac->pll_addr;
            return ramdac->regs[idx];
        case 0x2d:
        case 0x2e:
        case 0x2f:
            if (ramdac->tvp3025) {
                ret              = ramdac->pll[idx - 0x2d][ramdac->pll_addr];
                ramdac->pll_addr = (ramdac->pll_addr + 1) % 3;
                return ret;
            }
            return ramdac->regs[idx];
        case 0x3f: /* ID */
            return ramdac->tvp3025 ? 0x25 : 0x20;
        default:
            if (idx >= 0x40)
                return 0xff;
            return ramdac->regs[idx];
    }
}

/* RS2-RS0 (Table 2-1): 0-3 the VGA palette ports (3C8h, 3C9h, 3C6h, 3C7h), 6 the index
   register, 7 the data register; 4 and 5 are reserved. */
void
tvp3020_ramdac_out(int rs, uint8_t val, void *priv, svga_t *svga)
{
    tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) priv;
    static const uint16_t ports[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };

    switch (rs & 7) {
        case 0:
        case 1:
        case 2:
        case 3:
            vgacore_pal_out(ports[rs & 3], val, svga);
            break;
        case 6:
            ramdac->ind_idx = val;
            break;
        case 7:
            tvp3020_ind_write(ramdac, svga, val);
            break;
        default:
            break;
    }
}

uint8_t
tvp3020_ramdac_in(int rs, void *priv, svga_t *svga)
{
    tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) priv;
    static const uint16_t ports[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };

    switch (rs & 7) {
        case 0:
        case 1:
        case 2:
        case 3:
            return vgacore_pal_in(ports[rs & 3], svga);
        case 6:
            return ramdac->ind_idx;
        case 7:
            return tvp3020_ind_read(ramdac);
        default:
            return 0xff;
    }
}

/* VGA pass-through: MCR2 bit 7 with the VGA mode's multiplex values. */
int
tvp3020_vga_passthrough(void *priv)
{
    const tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) priv;

    return (ramdac->regs[0x18] == 0x80) && ((ramdac->regs[0x19] & 0x9f) == 0x98);
}

void
tvp3020_recalctimings(void *priv, svga_t *svga)
{
    const tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) priv;

    svga->clock_multiplier  = (!tvp3020_vga_passthrough(priv) && (ramdac->regs[0x1a] & 0x10)) ? 1 : 0;
    svga->multiplexing_rate = 0;
}

/* The 64x64 sprite (2.5): 16 bytes a line, each byte four pixels with their two planes
   interleaved, bits 7-6 the leftmost (Figure 2-6); XGA or X-windows colours (CCR4). */
void
tvp3020_hwcursor_draw(svga_t *svga, int displine)
{
    const tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) svga->ramdac;
    const int               xwin   = !!(ramdac->regs[0x06] & 0x10);
    int                     offset = svga->dac_hwcursor_latch.x + svga->dac_hwcursor_latch.xoff;
    uint32_t               *p      = svga->monitor->target_buffer->line[displine];
    const uint8_t          *cd     = &ramdac->cursor_ram[svga->dac_hwcursor_latch.addr & 0x3ff];

    for (int x = 0; x < 64; x++, offset++) {
        const int comb  = (cd[x >> 2] >> (6 - ((x & 3) << 1))) & 3;
        const int x_pos = (offset + svga->x_add) & 2047;

        if (offset < 0) /* left of the first displayed pixel */
            continue;
        if (xwin) {
            if (comb & 2)
                p[x_pos] = ramdac->cursor_col[comb & 1];
        } else {
            switch (comb) {
                case 0:
                case 1:
                    p[x_pos] = ramdac->cursor_col[comb];
                    break;
                case 3:
                    p[x_pos] ^= 0xffffff;
                    break;
                default:
                    break;
            }
        }
    }
    svga->dac_hwcursor_latch.addr += 16;
}

/* Beige: for a card on the new VGA core, the sprite's row (0 to 63) over the w dots at p,
   which are the display's from its left edge on; x is the sprite's first. As
   tvp3020_hwcursor_draw(), a row at a time. */
void
tvp3020_cursor_line(const svga_t *svga, int row, int x, uint32_t *p, int w)
{
    const tvp3020_ramdac_t *ramdac = (const tvp3020_ramdac_t *) svga->ramdac;
    const int               xwin   = !!(ramdac->regs[0x06] & 0x10);
    const uint8_t          *cd     = &ramdac->cursor_ram[(row * 16) & 0x3ff];

    for (int i = 0; i < 64; i++) {
        const int comb = (cd[i >> 2] >> (6 - ((i & 3) << 1))) & 3;
        const int d    = x + i;

        if ((d < 0) || (d >= w))
            continue;
        if (xwin) {
            if (comb & 2)
                p[d] = ramdac->cursor_col[comb & 1];
        } else if (comb < 2)
            p[d] = ramdac->cursor_col[comb];
        else if (comb == 3)
            p[d] ^= 0xffffff;
    }
}

/* Beige: the TVP3025's pixel clock: 14.31818 MHz x 8 (M + 2) / (N + 2) / 2^P
   (XFree86's i128 and s3 drivers' formula), 0 when the PLL is not the
   selected input clock (1Ah = 05h) or not programmed. */
float
tvp3025_getclock(void *priv)
{
    const tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) priv;
    int                     n      = ramdac->pll[0][0] & 0x7f;
    int                     m      = ramdac->pll[0][1] & 0x7f;
    int                     p      = ramdac->pll[0][2] & 0x03;

    if (!ramdac->tvp3025 || ((ramdac->regs[0x1a] & 0x0f) != 0x05) || !m)
        return 0.0f;
    return (float) (14318180.0 * 8.0 * (m + 2) / (n + 2) / (double) (1 << p));
}

/* Beige: the register file as it stands (for the board's own use). */
uint8_t
tvp3020_get_indexed(void *priv, int idx)
{
    const tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) priv;

    return ramdac->regs[idx & 0x3f];
}

static void *
tvp3020_ramdac_init(const device_t *info)
{
    tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) calloc(1, sizeof(tvp3020_ramdac_t));

    ramdac->tvp3025 = (info->local == 1);
    tvp3020_reset_regs(ramdac);

    return ramdac;
}

/* The board's wiring of I/O4-I/O0: called with the output enables and data on every
   change (and at the reset register). */
void
tvp3020_set_gpio(void *priv, void (*gpio)(uint8_t oe, uint8_t data, void *priv), void *gpio_priv)
{
    tvp3020_ramdac_t *ramdac = (tvp3020_ramdac_t *) priv;

    ramdac->gpio      = gpio;
    ramdac->gpio_priv = gpio_priv;
    tvp3020_gpio_update(ramdac);
}

static void
tvp3020_ramdac_close(void *priv)
{
    free(priv);
}

const device_t tvp3020_ramdac_device = {
    .name          = "TI TVP3020 Viewpoint",
    .internal_name = "tvp3020_ramdac",
    .flags         = 0,
    .local         = 0,
    .init          = tvp3020_ramdac_init,
    .close         = tvp3020_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t tvp3025_ramdac_device = {
    .name          = "TI TVP3025 Viewpoint",
    .internal_name = "tvp3025_ramdac",
    .flags         = 0,
    .local         = 1,
    .init          = tvp3020_ramdac_init,
    .close         = tvp3020_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
