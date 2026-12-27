/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Emulation of the Texas Instruments TVP3026 true colour RAMDAC
 *          family.
 *
 *
 * Authors: TheCollector1995,
 *
 *          Copyright 2021 TheCollector1995.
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
#include <beige/plat_fallthrough.h>

typedef struct tvp3026_ramdac_t {
    PALETTE  extpal;
    uint32_t extpallook[256];
    uint8_t  cursor64_data[1024];
    int      hwc_y;
    int      hwc_x;
    uint8_t  ind_idx;
    uint8_t  dcc;
    uint8_t  dc_init;
    uint8_t  ccr;
    uint8_t  true_color;
    uint8_t  latch_cntl;
    uint8_t  mcr;
    uint8_t  ppr;
    uint8_t  general_cntl;
    uint8_t  mclk;
    uint8_t  misc;
    uint8_t  type;
    uint8_t  mode;
    uint8_t  pll_addr;
    uint8_t  clock_sel;
    uint8_t  color_key_ctrl;
    uint8_t  color_key[8]; /* Beige: 30h-37h, red/green/blue/overlay low and high */
    uint8_t  sense_test;   /* Beige: 3Ah bit 7, DIS */
    uint8_t  crc_bit_sel;  /* Beige: 3Eh */
    struct {
        uint8_t m;
        uint8_t n;
        uint8_t p;
    } pix, mem, loop;
    uint8_t   gpio_cntl;
    uint8_t   gpio_data;
    uint8_t (*gpio_read)(uint8_t cntl, void *priv);
    void    (*gpio_write)(uint8_t cntl, uint8_t val, void *priv);
    void     *gpio_priv;
} tvp3026_ramdac_t;

static void
tvp3026_set_bpp(tvp3026_ramdac_t *ramdac, svga_t *svga)
{
    if (ramdac->true_color & 0x80) {
        if (ramdac->mcr & 0x08)
            svga->bpp = 8;
        else
            svga->bpp = 4;
    } else {
        switch (ramdac->true_color & 0x0f) {
            case 0x01:
            case 0x03:
            case 0x05:
                svga->bpp = 16;
                break;
            case 0x04:
                svga->bpp = 15;
                break;
            case 0x06:
            case 0x07:
                if (ramdac->true_color & 0x10)
                    svga->bpp = 24;
                else
                    svga->bpp = 32;
                break;
            case 0x0e:
            case 0x0f:
                svga->bpp = 24;
                break;

            default:
                break;
        }
    }
    svga_recalctimings(svga);
}

/* Beige: the 16-bit CRC of the data on one of the 24 DAC inputs (3Eh: 0-7 blue, 8-15 green, 16-23
   red) over the active display (data manual 2.11.1, Figure 2-11): fed LSB first, taps at 10 and 3
   counted from the MSB end, x^16 + x^12 + x^5 + 1 reflected. Worked out from the last frame drawn. */
static uint16_t
tvp3026_crc(const tvp3026_ramdac_t *ramdac, svga_t *svga)
{
    const bitmap_t *buf = svga->monitor->target_buffer;
    const int       bit = ramdac->crc_bit_sel;
    uint16_t        crc = 0;

    if ((bit > 23) || (buf == NULL))
        return 0;

    for (int y = 0; y < svga->dispend; y++) {
        const uint32_t *line;

        if (((y + svga->y_add) < 0) || ((y + svga->y_add) >= buf->h) || ((line = buf->line[y + svga->y_add]) == NULL))
            break;
        for (int x = 0; (x < svga->hdisp) && ((x + svga->x_add) < buf->w); x++) {
            const int fb = ((line[x + svga->x_add] >> bit) & 1) ^ (crc & 1);

            crc >>= 1;
            if (fb)
                crc ^= 0x8408;
        }
    }

    return crc;
}

/* Beige: color-key switching (data manual 2.8.2, equation 12) in the 32-bit direct-color modes with
   overlay (O-R-G-B 06h, B-G-R-O 07h) and true-color modes (46h, 47h), pixel by pixel on the rendered
   line: where palette graphics win -- the key, or the port select (MSC5 = 0, PSEL taken as low) --
   the overlay through the palette or the gamma-corrected true color shows, else the direct color.
   Only while a comparator is on (CKC3-0); otherwise the renderers' whole-screen choice stands. */
/* Beige: whether colour keying is on (both cores). */
int
tvp3026_color_key_active(const svga_t *svga)
{
    const tvp3026_ramdac_t *ramdac = (const tvp3026_ramdac_t *) svga->ramdac;
    const uint8_t           mode   = ramdac->true_color;

    if (!(ramdac->color_key_ctrl & 0x0f) || (svga->bpp != 32))
        return 0;
    return (mode == 0x06) || (mode == 0x07) || (mode == 0x46) || (mode == 0x47);
}

/* Beige: the keyed pixels of n display pixels from memaddr (bytes) on, into p (both cores). */
void
tvp3026_color_key_px(const svga_t *svga, uint32_t memaddr, uint32_t *p, int n)
{
    const tvp3026_ramdac_t *ramdac = (const tvp3026_ramdac_t *) svga->ramdac;
    const uint8_t           ckc    = ramdac->color_key_ctrl;
    const uint8_t           mode   = ramdac->true_color;

    for (int x = 0; x < n; x++) {
        const uint32_t dat = *(const uint32_t *) &svga->vram[(memaddr + (x << 2)) & svga->vram_display_mask];
        uint8_t        ol;
        uint8_t        r;
        uint8_t        g;
        uint8_t        b;
        int            key;

        if (mode & 0x01) { /* B-G-R-O */
            b  = dat >> 24;
            g  = dat >> 16;
            r  = dat >> 8;
            ol = dat;
        } else { /* O-R-G-B */
            ol = dat >> 24;
            r  = dat >> 16;
            g  = dat >> 8;
            b  = dat;
        }
        ol &= svga->dac_mask;

        key = ((!(ckc & 0x01) || ((ol >= ramdac->color_key[0]) && (ol <= ramdac->color_key[1]))) &&
               (!(ckc & 0x02) || ((r >= ramdac->color_key[2]) && (r <= ramdac->color_key[3]))) &&
               (!(ckc & 0x04) || ((g >= ramdac->color_key[4]) && (g <= ramdac->color_key[5]))) &&
               (!(ckc & 0x08) || ((b >= ramdac->color_key[6]) && (b <= ramdac->color_key[7]))));
        key ^= !(ckc & 0x10);

        if (key || !(ramdac->misc & 0x20)) {
            if (mode & 0x40)
                p[x] = makecol32(getcolr(svga->pallook[r]), getcolg(svga->pallook[g]), getcolb(svga->pallook[b]));
            else
                p[x] = svga->pallook[ol];
        } else
            p[x] = makecol32(r, g, b);
    }
}

/* Beige: color-key switching (data manual 2.8.2, equation 12) in the 32-bit direct-color modes with
   overlay (O-R-G-B 06h, B-G-R-O 07h) and true-color modes (46h, 47h), pixel by pixel on the rendered
   line: where palette graphics win -- the key, or the port select (MSC5 = 0, PSEL taken as low) --
   the overlay through the palette or the gamma-corrected true color shows, else the direct color.
   Only while a comparator is on (CKC3-0); otherwise the renderers' whole-screen choice stands. */
static void
tvp3026_color_key_line(svga_t *svga, uint32_t memaddr)
{
    if (!tvp3026_color_key_active(svga) || svga->remap_required || svga->force_old_addr)
        return;
    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;
    if (!svga->changedvram[(memaddr & svga->vram_display_mask) >> 12] && !svga->changedvram[((memaddr & svga->vram_display_mask) >> 12) + 1] && !svga->fullchange)
        return;

    tvp3026_color_key_px(svga, memaddr, &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add],
                         svga->hdisp + svga->scrollcache + 1);
}

void
tvp3026_ramdac_out(uint16_t addr, int rs2, int rs3, uint8_t val, void *priv, svga_t *svga)
{
    tvp3026_ramdac_t *ramdac = (tvp3026_ramdac_t *) priv;
    uint32_t          o32;
    uint8_t          *cd;
    uint16_t          index;
    uint8_t           rs      = (addr & 0x03);
    uint16_t          da_mask = 0x03ff;
    rs |= (!!rs2 << 2);
    rs |= (!!rs3 << 3);

    switch (rs) {
        case 0x00: /* Palette Write Index Register (RS value = 0000) */
            ramdac->ind_idx = val;
            fallthrough;
        case 0x04: /* Ext Palette Write Index Register (RS value = 0100) */
        case 0x03:
        case 0x07: /* Ext Palette Read Index Register (RS value = 0111) */
            svga->dac_pos    = 0;
            svga->dac_status = addr & 0x03;
            svga->dac_addr   = val;
            if (svga->dac_status)
                svga->dac_addr = (svga->dac_addr + 1) & da_mask;
            break;
        case 0x01: /* Palette Data Register (RS value = 0001) */
        case 0x02: /* Pixel Read Mask Register (RS value = 0010) */
            vgacore_pal_out(addr, val, svga);
            break;
        case 0x05: /* Ext Palette Data Register (RS value = 0101) */
            svga->dac_status = 0;
            svga->fullchange = svga->monitor->mon_changeframecount;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_r = val;
                    svga->dac_pos++;
                    break;
                case 1:
                    svga->dac_g = val;
                    svga->dac_pos++;
                    break;
                case 2:
                    index                   = svga->dac_addr & 3;
                    ramdac->extpal[index].r = svga->dac_r;
                    ramdac->extpal[index].g = svga->dac_g;
                    ramdac->extpal[index].b = val;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        ramdac->extpallook[index] = makecol32(ramdac->extpal[index].r, ramdac->extpal[index].g, ramdac->extpal[index].b);
                    else
                        ramdac->extpallook[index] = makecol32(video_6to8[ramdac->extpal[index].r & 0x3f], video_6to8[ramdac->extpal[index].g & 0x3f], video_6to8[ramdac->extpal[index].b & 0x3f]);

                    if (svga->ext_overscan && !index) {
                        o32                  = svga->overscan_color;
                        svga->overscan_color = ramdac->extpallook[0];
                        if (o32 != svga->overscan_color)
                            svga_recalctimings(svga);
                    }
                    svga->dac_addr = (svga->dac_addr + 1) & 0xff;
                    svga->dac_pos  = 0;
                    break;

                default:
                    break;
            }
            break;
        case 0x09: /* Direct Cursor Control (RS value = 1001) */
            ramdac->dcc = val;
            if (ramdac->ccr & 0x80) {
                svga->dac_hwcursor.cur_xsize = svga->dac_hwcursor.cur_ysize = 64;
                svga->dac_hwcursor.x                                        = ramdac->hwc_x - svga->dac_hwcursor.cur_xsize;
                svga->dac_hwcursor.y                                        = ramdac->hwc_y - svga->dac_hwcursor.cur_ysize;
                svga->dac_hwcursor.ena                                      = !!(val & 0x03);
                ramdac->mode                                                = val & 0x03;
                //pclog("0x09: DACEna=%02x, MainEna=%02x.\n", svga->dac_hwcursor.ena, svga->hwcursor.ena);
            }
            break;
        case 0x0a: /* Indexed Data (RS value = 1010) */
            switch (ramdac->ind_idx) {
                case 0x06: /* Indirect Cursor Control */
                    ramdac->ccr = val;
                    svga->dac_hwcursor.cur_xsize = svga->dac_hwcursor.cur_ysize = 64;
                    svga->dac_hwcursor.x                                        = ramdac->hwc_x - svga->dac_hwcursor.cur_xsize;
                    svga->dac_hwcursor.y                                        = ramdac->hwc_y - svga->dac_hwcursor.cur_ysize;
                    if (!(ramdac->ccr & 0x80)) {
                        svga->dac_hwcursor.ena                                      = !!(val & 0x03);
                        ramdac->mode                                                = val & 0x03;
                    } else {
                        svga->dac_hwcursor.ena                                      = !!(ramdac->dcc & 0x03);
                        ramdac->mode                                                = ramdac->dcc & 0x03;
                    }
                    //pclog("0x0a, indirect 0x06: DACEna=%02x, MainEna=%02x.\n", svga->dac_hwcursor.ena, svga->hwcursor.ena);
                    break;
                case 0x0f: /* Latch Control */
                    ramdac->latch_cntl = val;
                    break;
                case 0x18: /* True Color Control */
                    ramdac->true_color = val;
                    tvp3026_set_bpp(ramdac, svga);
                    break;
                case 0x19: /* Multiplex Control */
                    ramdac->mcr = val;
                    tvp3026_set_bpp(ramdac, svga);
                    break;
                case 0x1a: /* Clock Selection */
                    ramdac->clock_sel = val;
                    break;
                case 0x1c: /* Palette-Page Register */
                    ramdac->ppr = val;
                    break;
                case 0x1d: /* General Control Register */
                    ramdac->general_cntl = val;
                    break;
                case 0x1e: /* Miscellaneous Control */
                    ramdac->misc      = val;
                    svga->ramdac_type = (val & 0x08) ? RAMDAC_8BIT : RAMDAC_6BIT;
                    break;
                case 0x2a: /* General-Purpose I/O Control */
                    ramdac->gpio_cntl = val;
                    if (ramdac->gpio_write)
                        ramdac->gpio_write(ramdac->gpio_cntl, ramdac->gpio_data, ramdac->gpio_priv);
                    break;
                case 0x2b: /* General-Purpose I/O Data */
                    ramdac->gpio_data = val;
                    if (ramdac->gpio_write)
                        ramdac->gpio_write(ramdac->gpio_cntl, ramdac->gpio_data, ramdac->gpio_priv);
                    break;
                case 0x2c: /* PLL Address */
                    ramdac->pll_addr = val;
                    break;
                case 0x2d: /* Pixel clock PLL data */
                    switch (ramdac->pll_addr & 3) {
                        case 0:
                            ramdac->pix.n = val;
                            break;
                        case 1:
                            ramdac->pix.m = val;
                            break;
                        case 2:
                            ramdac->pix.p = val;
                            break;

                        default:
                            break;
                    }
                    ramdac->pll_addr = ((ramdac->pll_addr + 1) & 3) | (ramdac->pll_addr & 0xfc);
                    break;
                case 0x2e: /* Memory Clock PLL Data */
                    switch ((ramdac->pll_addr >> 2) & 3) {
                        case 0:
                            ramdac->mem.n = val;
                            break;
                        case 1:
                            ramdac->mem.m = val;
                            break;
                        case 2:
                            ramdac->mem.p = val;
                            break;

                        default:
                            break;
                    }
                    ramdac->pll_addr = ((ramdac->pll_addr + 4) & 0x0c) | (ramdac->pll_addr & 0xf3);
                    break;
                case 0x2f: /* Loop Clock PLL Data */
                    switch ((ramdac->pll_addr >> 4) & 3) {
                        case 0:
                            ramdac->loop.n = val;
                            break;
                        case 1:
                            ramdac->loop.m = val;
                            break;
                        case 2:
                            ramdac->loop.p = val;
                            break;

                        default:
                            break;
                    }
                    ramdac->pll_addr = ((ramdac->pll_addr + 0x10) & 0x30) | (ramdac->pll_addr & 0xcf);
                    break;
                case 0x30 ... 0x37: /* Color-Key Overlay/Red/Green/Blue Low/High (Beige: kept, TVP3026 data manual Table 2-2) */
                    ramdac->color_key[ramdac->ind_idx & 7] = val;
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x38: /* Color-Key Control */
                    ramdac->color_key_ctrl = val;
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x39: /* MCLK/Loop Clock Control */
                    ramdac->mclk = val;
                    break;
                case 0x3a: /* Sense Test (Beige): bit 7 disables the comparators */
                    ramdac->sense_test = val & 0x80;
                    break;
                case 0x3e: /* CRC Bit Select (Beige) */
                    ramdac->crc_bit_sel = val & 0x1f;
                    break;

                default:
                    break;
            }
            break;
        case 0x0b: /* Cursor RAM Data Register (RS value = 1011) */
            index          = (svga->dac_addr & da_mask) | ((ramdac->ccr & 0x0c) << 6);
            cd             = (uint8_t *) ramdac->cursor64_data;
            cd[index]      = val;
            svga->dac_addr = (svga->dac_addr + 1) & da_mask;
            break;
        case 0x0c: /* Cursor X Low Register (RS value = 1100) */
            ramdac->hwc_x        = (ramdac->hwc_x & 0x0f00) | val;
            svga->dac_hwcursor.x = ramdac->hwc_x - svga->dac_hwcursor.cur_xsize;
            break;
        case 0x0d: /* Cursor X High Register (RS value = 1101) */
            ramdac->hwc_x        = (ramdac->hwc_x & 0x00ff) | ((val & 0x0f) << 8);
            svga->dac_hwcursor.x = ramdac->hwc_x - svga->dac_hwcursor.cur_xsize;
            break;
        case 0x0e: /* Cursor Y Low Register (RS value = 1110) */
            ramdac->hwc_y        = (ramdac->hwc_y & 0x0f00) | val;
            svga->dac_hwcursor.y = ramdac->hwc_y - svga->dac_hwcursor.cur_ysize;
            break;
        case 0x0f: /* Cursor Y High Register (RS value = 1111) */
            ramdac->hwc_y        = (ramdac->hwc_y & 0x00ff) | ((val & 0x0f) << 8);
            svga->dac_hwcursor.y = ramdac->hwc_y - svga->dac_hwcursor.cur_ysize;
            break;

        default:
            break;
    }

    return;
}

uint8_t
tvp3026_ramdac_in(uint16_t addr, int rs2, int rs3, void *priv, svga_t *svga)
{
    tvp3026_ramdac_t *ramdac = (tvp3026_ramdac_t *) priv;
    uint8_t           temp   = 0xff;
    const uint8_t    *cd;
    uint16_t          index;
    uint8_t           rs      = (addr & 0x03);
    uint16_t          da_mask = 0x03ff;
    rs |= (!!rs2 << 2);
    rs |= (!!rs3 << 3);

    switch (rs) {
        case 0x01: /* Palette Data Register (RS value = 0001) */
        case 0x02: /* Pixel Read Mask Register (RS value = 0010) */
            if (svga->vgacore && (rs == 0x01)) {
                /* Beige: the address is kept one further on (below), and the core reads
                   at the address itself. */
                svga->dac_addr = (svga->dac_addr - 1) & 0xff;
                temp           = vgacore_in(addr, svga);
                svga->dac_addr = (svga->dac_addr + 1) & da_mask;
            } else
                temp = vgacore_pal_in(addr, svga);
            break;
        case 0x00: /* Palette Write Index Register (RS value = 0000) */
        case 0x03: /* Palette Read Index Register (RS value = 0011) */
        case 0x04: /* Ext Palette Write Index Register (RS value = 0100) */
        case 0x07: /* Ext Palette Read Index Register (RS value = 0111) */
            /* One address register behind the four; not through the VGA core, which keeps its index differently. */
            temp = svga->dac_addr & 0xff;
            break;
        case 0x05: /* Ext Palette Data Register (RS value = 0101) */
            index            = (svga->dac_addr - 1) & 3;
            svga->dac_status = 3;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_pos++;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        temp = ramdac->extpal[index].r;
                    else
                        temp = ramdac->extpal[index].r & 0x3f;
                    break;
                case 1:
                    svga->dac_pos++;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        temp = ramdac->extpal[index].g;
                    else
                        temp = ramdac->extpal[index].g & 0x3f;
                    break;
                case 2:
                    svga->dac_pos  = 0;
                    svga->dac_addr = svga->dac_addr + 1;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        temp = ramdac->extpal[index].b;
                    else
                        temp = ramdac->extpal[index].b & 0x3f;
                    break;

                default:
                    break;
            }
            break;
        case 0x09: /* Direct Cursor Control (RS value = 1001) */
            temp = ramdac->dcc;
            break;
        case 0x0a: /* Indexed Data (RS value = 1010) */
            switch (ramdac->ind_idx) {
                case 0x01: /* Silicon Revision */
                    temp = 0x00;
                    break;
                case 0x06: /* Indirect Cursor Control */
                    temp = ramdac->ccr;
                    break;
                case 0x0f: /* Latch Control */
                    temp = ramdac->latch_cntl;
                    break;
                case 0x18: /* True Color Control */
                    temp = ramdac->true_color;
                    break;
                case 0x19: /* Multiplex Control */
                    temp = ramdac->mcr;
                    break;
                case 0x1a: /* Clock Selection */
                    temp = ramdac->clock_sel;
                    break;
                case 0x1c: /* Palette-Page Register */
                    temp = ramdac->ppr;
                    break;
                case 0x1d: /* General Control Register */
                    temp = ramdac->general_cntl;
                    break;
                case 0x1e: /* Miscellaneous Control */
                    temp = ramdac->misc;
                    break;
                case 0x2a: /* General-Purpose I/O Control */
                    temp = ramdac->gpio_cntl;
                    break;
                case 0x2b: /* General-Purpose I/O Data */
                    if (ramdac->gpio_read) {
                        temp = 0xe0 | (ramdac->gpio_cntl & 0x1f); /* keep upper bits untouched */
                        ramdac->gpio_data = (ramdac->gpio_data & temp) | (ramdac->gpio_read(ramdac->gpio_cntl, ramdac->gpio_priv) & ~temp);
                    }
                    temp = ramdac->gpio_data;
                    break;
                case 0x2c: /* PLL Address */
                    temp = ramdac->pll_addr;
                    break;
                case 0x2d: /* Pixel clock PLL data */
                    switch (ramdac->pll_addr & 3) {
                        case 0:
                            temp = ramdac->pix.n;
                            break;
                        case 1:
                            temp = ramdac->pix.m;
                            break;
                        case 2:
                            temp = ramdac->pix.p;
                            break;
                        case 3:
                            temp = 0x40; /*PLL locked to frequency*/
                            break;

                        default:
                            break;
                    }
                    break;
                case 0x2e: /* Memory Clock PLL Data */
                    switch ((ramdac->pll_addr >> 2) & 3) {
                        case 0:
                            temp = ramdac->mem.n;
                            break;
                        case 1:
                            temp = ramdac->mem.m;
                            break;
                        case 2:
                            temp = ramdac->mem.p;
                            break;
                        case 3:
                            temp = 0x40; /*PLL locked to frequency*/
                            break;

                        default:
                            break;
                    }
                    break;
                case 0x2f: /* Loop Clock PLL Data */
                    switch ((ramdac->pll_addr >> 4) & 3) {
                        case 0:
                            temp = ramdac->loop.n;
                            break;
                        case 1:
                            temp = ramdac->loop.m;
                            break;
                        case 2:
                            temp = ramdac->loop.p;
                            break;

                        default:
                            break;
                    }
                    break;
                case 0x30 ... 0x37: /* Color-Key registers (Beige) */
                    temp = ramdac->color_key[ramdac->ind_idx & 7];
                    break;
                case 0x38: /* Color-Key Control */
                    temp = ramdac->color_key_ctrl;
                    break;
                case 0x39: /* MCLK/Loop Clock Control */
                    temp = ramdac->mclk;
                    break;
                case 0x3a: /* Sense Test (Beige): with the comparators on, R, G and B above
                               350 mV, a monitor on every output (it read FFh) */
                    temp = (ramdac->sense_test & 0x80) ? 0x80 : 0x07;
                    break;
                case 0x3c: /* CRC Remainder LSB (Beige) */
                    temp = tvp3026_crc(ramdac, svga) & 0xff;
                    break;
                case 0x3d: /* CRC Remainder MSB (Beige) */
                    temp = tvp3026_crc(ramdac, svga) >> 8;
                    break;
                case 0x3f: /* ID */
                    temp = 0x26;
                    break;

                default:
                    break;
            }
            break;
        case 0x0b: /* Cursor RAM Data Register (RS value = 1011) */
            index = ((svga->dac_addr - 1) & da_mask) | ((ramdac->ccr & 0x0c) << 6);
            cd    = (uint8_t *) ramdac->cursor64_data;
            temp  = cd[index];

            svga->dac_addr = (svga->dac_addr + 1) & da_mask;
            break;
        case 0x0c: /* Cursor X Low Register (RS value = 1100) */
            temp = ramdac->hwc_x & 0xff;
            break;
        case 0x0d: /* Cursor X High Register (RS value = 1101) */
            temp = (ramdac->hwc_x >> 8) & 0xff;
            break;
        case 0x0e: /* Cursor Y Low Register (RS value = 1110) */
            temp = ramdac->hwc_y & 0xff;
            break;
        case 0x0f: /* Cursor Y High Register (RS value = 1111) */
            temp = (ramdac->hwc_y >> 8) & 0xff;
            break;

        default:
            break;
    }

    return temp;
}

void
tvp3026_recalctimings(void *priv, svga_t *svga)
{
    const tvp3026_ramdac_t *ramdac = (tvp3026_ramdac_t *) priv;

    svga->interlace = !!(ramdac->ccr & 0x40);
    /* TODO: Figure out gamma correction for 15/16 bpp color. */
    svga->lut_map = !!(((svga->bpp >= 15) && (svga->bpp != 24)) && (ramdac->true_color & 0xf0) != 0x00);
    svga->clock_multiplier = 0;
    svga->multiplexing_rate = 0;
    svga->dac_render_post  = tvp3026_color_key_line;

    if (ramdac->mcr != 0x98) {
        switch (svga->bpp) {
            case 8:
                if (ramdac->mcr & 0x08) {
                    if (ramdac->mclk & 0x01)
                        svga->clock_multiplier = 1;
                    if (ramdac->clock_sel & 0x70)
                        svga->multiplexing_rate = 1;
                }
                break;
            case 15:
            case 16:
            case 32:
                if (!(ramdac->clock_sel & 0x70) && (ramdac->loop.n & 0x40))
                    svga->clock_multiplier = 1;
                else if ((ramdac->clock_sel & 0x70) && !(ramdac->loop.n & 0x40))
                    svga->clock_multiplier = 1;
                else if ((svga->bpp == 32) && (ramdac->latch_cntl & 0x01) && (ramdac->loop.n & 0x40))
                    svga->clock_multiplier = 1;
                break;
            default:
                break;
        }
    }
}

/* Beige: for a card on the new VGA core, the cursor's row (0 to 63) over the w dots at p,
   which are the display's from its left edge on; x is the cursor's first. */
void
tvp3026_cursor_line(const svga_t *svga, int row, int x, uint32_t *p, int w)
{
    const tvp3026_ramdac_t *ramdac = (const tvp3026_ramdac_t *) svga->ramdac;
    const int               size   = svga->dac_hwcursor_latch.cur_xsize;
    const int               pitch  = size >> 3;    /* 1 bit a pixel in each plane */
    const int               bppl   = pitch * size; /* a plane */
    const uint8_t          *cd     = ramdac->cursor64_data + row * pitch;

    for (int i = 0; i < size; i++) {
        const int sh   = 7 - (i & 7);
        const int comb = ((cd[i >> 3] >> sh) & 1) | (((cd[(i >> 3) + bppl] >> sh) & 1) << 1);
        const int d    = x + i;

        if ((d < 0) || (d >= w))
            continue;
        switch (ramdac->mode) {
            case 1: /* three colours */
                if (comb)
                    p[d] = ramdac->extpallook[comb];
                break;
            case 2: /* XGA */
                if (comb < 2)
                    p[d] = ramdac->extpallook[comb + 1];
                else if (comb == 3)
                    p[d] ^= 0xffffff;
                break;
            case 3: /* X Windows */
                if (comb >= 2)
                    p[d] = ramdac->extpallook[comb - 1];
                break;
            default:
                break;
        }
    }
}

uint32_t
tvp3026_conv_16to32(svga_t* svga, uint16_t color, uint8_t bpp)
{
    uint32_t ret = 0x00000000;

    if (svga->lut_map) {
        if (bpp == 15) {
            uint8_t b = getcolr(svga->pallook[(color & 0x1f) << 3]);
            uint8_t g = getcolg(svga->pallook[(color & 0x3e0) >> 2]);
            uint8_t r = getcolb(svga->pallook[(color & 0x7c00) >> 7]);
            ret = (video_15to32[color] & 0xFF000000) | makecol(r, g, b);
        } else {
            uint8_t b = getcolr(svga->pallook[(color & 0x1f) << 3]);
            uint8_t g = getcolg(svga->pallook[(color & 0x7e0) >> 3]);
            uint8_t r = getcolb(svga->pallook[(color & 0xf800) >> 8]);
            ret = (video_16to32[color] & 0xFF000000) | makecol(r, g, b);
        }
    } else
        ret = (bpp == 15) ? video_15to32[color] : video_16to32[color];

    return ret;
}

void
tvp3026_hwcursor_draw(svga_t *svga, int displine)
{
    int               comb;
    int               b0;
    int               b1;
    uint16_t          dat[2];
    int               offset = svga->dac_hwcursor_latch.x + svga->dac_hwcursor_latch.xoff;
    int               pitch;
    int               bppl;
    int               mode;
    int               x_pos;
    int               y_pos;
    uint32_t          clr1;
    uint32_t          clr2;
    uint32_t          clr3;
    uint32_t         *p;
    const uint8_t    *cd;
    tvp3026_ramdac_t *ramdac = (tvp3026_ramdac_t *) svga->ramdac;

    clr1 = ramdac->extpallook[1];
    clr2 = ramdac->extpallook[2];
    clr3 = ramdac->extpallook[3];

    /* The planes come in two parts, and each plane is 1bpp,
       so a 32x32 cursor has 4 bytes per line, and a 64x64
       cursor has 8 bytes per line. */
    pitch = (svga->dac_hwcursor_latch.cur_xsize >> 3); /* Bytes per line. */
    /* A 32x32 cursor has 128 bytes per line, and a 64x64
       cursor has 512 bytes per line. */
    bppl = (pitch * svga->dac_hwcursor_latch.cur_ysize); /* Bytes per plane. */
    mode = ramdac->mode;

    if (svga->interlace && svga->dac_hwcursor_oddeven)
        svga->dac_hwcursor_latch.addr += pitch;

    cd = (uint8_t *) ramdac->cursor64_data;

    for (int x = 0; x < svga->dac_hwcursor_latch.cur_xsize; x += 16) {
        dat[0] = (cd[svga->dac_hwcursor_latch.addr] << 8) | cd[svga->dac_hwcursor_latch.addr + 1];
        dat[1] = (cd[svga->dac_hwcursor_latch.addr + bppl] << 8) | cd[svga->dac_hwcursor_latch.addr + bppl + 1];

        for (uint8_t xx = 0; xx < 16; xx++) {
            b0   = (dat[0] >> (15 - xx)) & 1;
            b1   = (dat[1] >> (15 - xx)) & 1;
            comb = (b0 | (b1 << 1));

            y_pos = displine;
            x_pos = (offset + svga->x_add) & 2047;
            p     = svga->monitor->target_buffer->line[y_pos];

            if (offset >= svga->dac_hwcursor_latch.x) {
                switch (mode) {
                    case 1: /* Three Color */
                        switch (comb) {
                            case 1:
                                p[x_pos] = clr1;
                                break;
                            case 2:
                                p[x_pos] = clr2;
                                break;
                            case 3:
                                p[x_pos] = clr3;
                                break;

                            default:
                                break;
                        }
                        break;
                    case 2: /* XGA */
                        switch (comb) {
                            case 0:
                                p[x_pos] = clr1;
                                break;
                            case 1:
                                p[x_pos] = clr2;
                                break;
                            case 3:
                                p[x_pos] ^= 0xffffff;
                                break;

                            default:
                                break;
                        }
                        break;
                    case 3: /* X-Windows */
                        switch (comb) {
                            case 2:
                                p[x_pos] = clr1;
                                break;
                            case 3:
                                p[x_pos] = clr2;
                                break;

                            default:
                                break;
                        }
                        break;

                    default:
                        break;
                }
            }
            offset++;
        }
        svga->dac_hwcursor_latch.addr += 2;
    }

    if (svga->interlace && !svga->dac_hwcursor_oddeven)
        svga->dac_hwcursor_latch.addr += pitch;
}

float
tvp3026_getclock(int clock, void *priv)
{
    const tvp3026_ramdac_t *ramdac = (tvp3026_ramdac_t *) priv;
    int                     n;
    int                     m;
    int                     pl;
    float                   f_vco;
    float                   f_pll;

    if (clock == 0)
        return 25175000.0f;
    if (clock == 1)
        return 28322000.0f;

    /*Fvco = 8 x Fref x (65 - M) / (65 - N)*/
    /*Fpll = Fvco / 2^P*/
    n     = ramdac->pix.n & 0x3f;
    m     = ramdac->pix.m & 0x3f;
    pl    = ramdac->pix.p & 0x03;
    f_vco = 8.0f * 14318184.0f * (float) (65 - m) / (float) (65 - n);
    f_pll = f_vco / (float) (1 << pl);

    return f_pll;
}

void
tvp3026_gpio(uint8_t (*read)(uint8_t cntl, void *priv),
             void (*write)(uint8_t cntl, uint8_t val, void *priv),
             void *cb_priv, void *priv)
{
    tvp3026_ramdac_t *ramdac = (tvp3026_ramdac_t *) priv;

    ramdac->gpio_read  = read;
    ramdac->gpio_write = write;
    ramdac->gpio_priv  = cb_priv;
}

void *
tvp3026_ramdac_init(const device_t *info)
{
    tvp3026_ramdac_t *ramdac = (tvp3026_ramdac_t *) calloc(1, sizeof(tvp3026_ramdac_t));

    ramdac->type = info->local;

    ramdac->latch_cntl = 0x06;
    ramdac->true_color = 0x80;
    ramdac->mcr        = 0x98;
    ramdac->clock_sel  = 0x07;
    ramdac->mclk       = 0x18;

    return ramdac;
}

static void
tvp3026_ramdac_close(void *priv)
{
    tvp3026_ramdac_t *ramdac = (tvp3026_ramdac_t *) priv;

    if (ramdac)
        free(ramdac);
}

const device_t tvp3026_ramdac_device = {
    .name          = "TI TVP3026 RAMDAC",
    .internal_name = "tvp3026_ramdac",
    .flags         = 0,
    .local         = 0,
    .init          = tvp3026_ramdac_init,
    .close         = tvp3026_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
