/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Emulation of the Brooktree BT484-485A true colour RAMDAC
 *          family.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          TheCollector1995,
 *
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2018 TheCollector1995.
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

typedef struct bt48x_ramdac_t {
    PALETTE  extpal;
    uint32_t extpallook[256];
    uint8_t  cursor32_data[256];
    uint8_t  cursor64_data[1024];
    int      hwc_y;
    int      hwc_x;
    uint8_t  cmd_r0;
    uint8_t  cmd_r1;
    uint8_t  cmd_r2;
    uint8_t  cmd_r3;
    uint8_t  cmd_r4;
    uint8_t  status;
    uint8_t  type;
    uint8_t  sar_active; /* Beige: the guest has used the signature registers */
    uint32_t sar;        /* Beige: red, green, blue signature analysis registers (bits 7:0, 15:8, 23:16) */
    uint8_t  test_idx;   /* Beige: ATT20C504/505 TEST register, the next of red, green, blue to read */
    uint8_t  port_select;
} bt48x_ramdac_t;

enum {
    BT484 = 0,
    ATT20C504,
    BT485,
    ATT20C505,
    BT485A
};

/*
 * Beige: the AT&T 20C504 and 20C505 (datasheet Tables 4, 5, 11, 12 and Test Registers): both
 * have the extended registers behind CR0 bit 7 -- status (00h), CR3 (01h) and one TEST
 * register (03h) -- the 20C504 with a 32 x 32 cursor, an 8-bit address counter and no clock
 * doubler (CR3 bits 3:0 do nothing on it). The Bt484 has none of them: its CR0 bit 7 is
 * reserved and its status is register 1010 alone.
 */
#define BT48X_IS_ATT(t)  (((t) == ATT20C504) || ((t) == ATT20C505))
#define BT48X_HAS_EXT(t) (((t) >= BT485) || ((t) == ATT20C504))

/* Beige: SR3, SENSE*: 1 while no DAC output exceeds the comparator's reference with a monitor
   attached, judged from palette entry 0 as the VGA's own switch sense (3C2h bit 4) is. */
static uint8_t
bt48x_sense(const svga_t *svga)
{
    if (!svga->cable_connected)
        return 0x00;
    if (((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x4e) ||
        (svga->vgapal[0].r >= 0x26) || (svga->vgapal[0].g >= 0x26) || (svga->vgapal[0].b >= 0x26))
        return 0x00;
    return 0x08;
}

/* Beige: the Bt485A's signature analysis registers (datasheet, Signature Analysis Register and
   Figure 9), fed the pixels sent to the DACs during the active display of each line: a 24-bit
   LFSR, red bits 0-7, green 8-15, blue 16-23, each stage D(n) XOR Q(n-1), red 0 fed by the XOR of
   bits 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22 and 23. Only the pixel phase CR4[1:0] selects (of
   four) is taken; in data strobe mode (CR42) the registers hold that pixel instead. Run only once
   the guest has used them; the hardware cursor is drawn after this and is not included. */
static void
bt48x_sar_line(svga_t *svga, UNUSED(uint32_t memaddr))
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) svga->ramdac;
    const uint32_t *line;
    const int       phase  = ramdac->cmd_r4 & 0x03;
    uint32_t        sar    = ramdac->sar;

    if (!ramdac->sar_active || ((ramdac->type != BT485A) && !BT48X_IS_ATT(ramdac->type)) ||
        (svga->monitor->target_buffer == NULL) || ((svga->displine + svga->y_add) < 0) ||
        ((line = svga->monitor->target_buffer->line[svga->displine + svga->y_add]) == NULL))
        return;

    /* Beige: the AT&T parts' TEST register, with CR2 bit 6 set, holds the red, green and blue
       DAC inputs: the last pixel of the line. Their signature analysis LFSR is not given in
       the datasheet, so in that mode the registers keep the seed. */
    if (BT48X_IS_ATT(ramdac->type)) {
        if ((ramdac->cmd_r2 & 0x40) && (svga->hdisp > 0)) {
            const uint32_t pix = line[svga->x_add + svga->hdisp - 1];

            ramdac->sar = ((pix >> 16) & 0xff) | (pix & 0xff00) | ((pix & 0xff) << 16);
        }
        return;
    }

    for (int x = phase; x < svga->hdisp; x += 4) {
        const uint32_t pix = line[svga->x_add + x];
        const uint32_t d   = ((pix >> 16) & 0xff) | (pix & 0xff00) | ((pix & 0xff) << 16);

        if (ramdac->cmd_r4 & 0x04)
            sar = d;
        else
            sar = ((((sar << 1) & 0xffffff) | __builtin_parity(sar & 0xd55554)) ^ d);
    }

    ramdac->sar = sar;
}

static void
bt48x_set_bpp(bt48x_ramdac_t *ramdac, svga_t *svga)
{
    if (!ramdac->port_select || (!(ramdac->cmd_r2 & 0x20)) || ((ramdac->type >= BT485A) && ((ramdac->cmd_r3 & 0x60) == 0x60)))
        svga->bpp = 8;
    else if ((ramdac->type >= BT485A) && ((ramdac->cmd_r3 & 0x60) == 0x20))
        svga->bpp = 24;
    else {
        switch (ramdac->cmd_r1 & 0x60) {
            case 0x00:
                svga->bpp = 32;
                break;
            case 0x20:
                if (ramdac->cmd_r1 & 0x08)
                    svga->bpp = 16;
                else
                    svga->bpp = 15;
                break;
            case 0x40:
                svga->bpp = 8;
                if (svga->vgacore)
                    break; /* Beige: the new core does not go by GR05 here */
                svga->gdcreg[5] &= ~0x60;
                svga->gdcreg[5] |= 0x40;
                break;
            case 0x60:
                svga->bpp = 4;
                if (svga->vgacore)
                    break;
                svga->gdcreg[5] &= ~0x60;
                break;

            default:
                break;
        }
    }
    svga_recalctimings(svga);
}

void
bt48x_set_port_select(void *priv, int selected, svga_t *svga)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) priv;

    if (ramdac->port_select != !!selected) {
        ramdac->port_select = !!selected;
        bt48x_set_bpp(ramdac, svga);
    }
}

/* Beige: the RESET* pin: every command register to zero, and so VGA mode with a 6-bit palette, no cursor and
   no clock doubling. The palette, the pixel mask and the cursor's pattern stay. */
void
bt48x_reset(void *priv, svga_t *svga)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) priv;

    ramdac->cmd_r0 = ramdac->cmd_r1 = ramdac->cmd_r2 = ramdac->cmd_r3 = ramdac->cmd_r4 = 0;
    if (svga->vgacore)
        vgacore_set_ramdac_type(svga, RAMDAC_6BIT);
    else
        svga->ramdac_type = RAMDAC_6BIT;
    svga->dac_addr &= 0xff;
    svga->dac_hwcursor.ena       = 0;
    svga->dac_hwcursor.cur_xsize = svga->dac_hwcursor.cur_ysize = 32;
    svga->dac_hwcursor.x                                        = ramdac->hwc_x - 32;
    svga->dac_hwcursor.y                                        = ramdac->hwc_y - 32;
    bt48x_set_bpp(ramdac, svga);
}

void
bt48x_ramdac_out(uint16_t addr, int rs2, int rs3, uint8_t val, void *priv, svga_t *svga)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) priv;
    uint32_t        o32;
    uint8_t        *cd;
    uint16_t        index;
    uint8_t         rs      = (addr & 0x03);
    uint16_t        da_mask = 0x03ff;
    rs |= (!!rs2 << 2);
    rs |= (!!rs3 << 3);
    if (ramdac->type < BT485)
        da_mask = 0x00ff;

    switch (rs) {
        case 0x00: /* Palette Write Index Register (RS value = 0000) */
        case 0x04: /* Ext Palette Write Index Register (RS value = 0100) */
        case 0x03: /* Palette Read Index Register (RS value = 0011) */
        case 0x07: /* Ext Palette Read Index Register (RS value = 0111) */
            svga->dac_pos    = 0;
            svga->dac_status = addr & 0x03;
            svga->dac_addr   = val;
            ramdac->test_idx = 0;
            if (ramdac->type >= BT485)
                svga->dac_addr |= ((ramdac->cmd_r3 & 0x03) << 8);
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
        case 0x06: /* Command Register 0 (RS value = 0110) */
            ramdac->cmd_r0    = val;
            if (svga->vgacore)
                vgacore_set_ramdac_type(svga, (val & 0x02) ? RAMDAC_8BIT : RAMDAC_6BIT);
            else
                svga->ramdac_type = (val & 0x02) ? RAMDAC_8BIT : RAMDAC_6BIT;
            break;
        case 0x08: /* Command Register 1 (RS value = 1000) */
            ramdac->cmd_r1 = val;
            bt48x_set_bpp(ramdac, svga);
            break;
        case 0x09: /* Command Register 2 (RS value = 1001) */
            ramdac->cmd_r2         = val;
            svga->dac_hwcursor.ena = !!(val & 0x03);
            bt48x_set_bpp(ramdac, svga);
            break;
        case 0x0a:
            if (BT48X_HAS_EXT(ramdac->type) && (ramdac->cmd_r0 & 0x80)) {
                switch (svga->dac_addr & (((ramdac->type >= BT485A) || BT48X_IS_ATT(ramdac->type)) ? 0xff : 0x3f)) {
                    case 0x01:
                        /* Command Register 3 (RS value = 1010) */
                        ramdac->cmd_r3 = val;
                        if (ramdac->type >= BT485A)
                            bt48x_set_bpp(ramdac, svga);
                        if (ramdac->type == ATT20C504) {
                            /* Beige: 32 x 32 cursor and an 8-bit counter only */
                            svga_recalctimings(svga);
                            break;
                        }
                        svga->dac_hwcursor.cur_xsize = svga->dac_hwcursor.cur_ysize = (val & 4) ? 64 : 32;
                        svga->dac_hwcursor.x                                        = ramdac->hwc_x - svga->dac_hwcursor.cur_xsize;
                        svga->dac_hwcursor.y                                        = ramdac->hwc_y - svga->dac_hwcursor.cur_ysize;
                        svga->dac_addr                                              = (svga->dac_addr & 0x00ff) | ((val & 0x03) << 8);
                        svga_recalctimings(svga);
                        break;
                    case 0x03:
                        /* Beige: the AT&T TEST register; a write seeds red, green and blue alike
                           (ignored while it shows the DAC inputs). */
                        if (BT48X_IS_ATT(ramdac->type) && !(ramdac->cmd_r2 & 0x40)) {
                            ramdac->sar        = val * 0x010101u;
                            ramdac->sar_active = 1;
                        }
                        ramdac->test_idx = 0;
                        break;
                    case 0x02:
                    case 0x20:
                    case 0x21:
                    case 0x22:
                        if (ramdac->type != BT485A)
                            break;
                        else if (svga->dac_addr == 2) {
                            ramdac->cmd_r4 = val;
                            break;
                        } else if (!(ramdac->cmd_r4 & 0x04)) {
                            /* Beige: Red, Green and Blue Signature Analysis Registers: the seed
                               (ignored in data strobe mode). */
                            const int shift = ((svga->dac_addr & 0xff) - 0x20) << 3;

                            ramdac->sar        = (ramdac->sar & ~(0xffu << shift)) | ((uint32_t) val << shift);
                            ramdac->sar_active = 1;
                        }
                        break;

                    default:
                        break;
                }
            }
            break;
        case 0x0b: /* Cursor RAM Data Register (RS value = 1011) */
            index = svga->dac_addr & da_mask;
            if ((ramdac->type >= BT485) && (svga->dac_hwcursor.cur_xsize == 64))
                cd = (uint8_t *) ramdac->cursor64_data;
            else {
                index &= 0xff;
                cd = (uint8_t *) ramdac->cursor32_data;
            }

            cd[index] = val;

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
bt48x_ramdac_in(uint16_t addr, int rs2, int rs3, void *priv, svga_t *svga)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) priv;
    uint8_t         temp   = 0xff;
    const uint8_t  *cd;
    uint16_t        index;
    uint8_t         rs      = (addr & 0x03);
    uint16_t        da_mask = 0x03ff;
    rs |= (!!rs2 << 2);
    rs |= (!!rs3 << 3);
    if (ramdac->type < BT485)
        da_mask = 0x00ff;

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
        case 0x06: /* Command Register 0 (RS value = 0110) */
            temp = ramdac->cmd_r0;
            break;
        case 0x08: /* Command Register 1 (RS value = 1000) */
            temp = ramdac->cmd_r1;
            break;
        case 0x09: /* Command Register 2 (RS value = 1001) */
            temp = ramdac->cmd_r2;
            break;
        case 0x0a:
            if (BT48X_HAS_EXT(ramdac->type) && (ramdac->cmd_r0 & 0x80)) {
                switch (svga->dac_addr & (((ramdac->type >= BT485A) || BT48X_IS_ATT(ramdac->type)) ? 0xff : 0x3f)) {
                    default:
                    case 0x00:
                        temp = ramdac->status | bt48x_sense(svga) | (svga->dac_status ? 0x04 : 0x00);
                        break;
                    case 0x01:
                        if (ramdac->type == ATT20C504) {
                            temp = ramdac->cmd_r3;
                            break;
                        }
                        temp = ramdac->cmd_r3 & 0xfc;
                        temp |= (svga->dac_addr & 0x300) >> 8;
                        break;
                    case 0x03:
                        if (!BT48X_IS_ATT(ramdac->type)) {
                            temp = ramdac->status | bt48x_sense(svga) | (svga->dac_status ? 0x04 : 0x00);
                            break;
                        }
                        /* Beige: the AT&T TEST register, read red, green, blue in turn. */
                        temp               = (ramdac->sar >> (ramdac->test_idx << 3)) & 0xff;
                        ramdac->test_idx   = (ramdac->test_idx + 1) % 3;
                        ramdac->sar_active = 1;
                        break;
                    case 0x02:
                    case 0x20:
                    case 0x21:
                    case 0x22:
                        if (ramdac->type != BT485A)
                            break;
                        else if (svga->dac_addr == 2) {
                            temp = ramdac->cmd_r4;
                            break;
                        } else {
                            /* Beige: Red, Green and Blue Signature Analysis Registers. */
                            temp               = (ramdac->sar >> (((svga->dac_addr & 0xff) - 0x20) << 3)) & 0xff;
                            ramdac->sar_active = 1;
                            break;
                        }
                }
            } else
                temp = ramdac->status | bt48x_sense(svga) | (svga->dac_status ? 0x04 : 0x00);
            break;
        case 0x0b: /* Cursor RAM Data Register (RS value = 1011) */
            index = (svga->dac_addr - 1) & da_mask;
            if ((ramdac->type >= BT485) && (svga->dac_hwcursor.cur_xsize == 64))
                cd = (uint8_t *) ramdac->cursor64_data;
            else {
                index &= 0xff;
                cd = (uint8_t *) ramdac->cursor32_data;
            }

            temp = cd[index];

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

/* Whether the x2 clock multiplier is on (upstream PR 9670); Beige: not on the 20C504. */
int
bt48x_clock_doubled(const void *priv)
{
    const bt48x_ramdac_t *ramdac = priv;

    return (ramdac->type >= BT485) && (ramdac->cmd_r3 & 0x08);
}

/* Beige: command register 2's interlace bit, for a card on the new VGA core. */
int
bt48x_interlaced(const void *priv)
{
    return !!(((const bt48x_ramdac_t *) priv)->cmd_r2 & 0x08);
}

/* Beige: the pixel port takes eight 4-bit pixels a load clock (CR1 bits 6-5 = 11, CR2 bit 5; Table 4):
   0 no, 1 bits 7-4 of each byte first, 2 (CR1 bit 7) bits 3-0 first. */
int
bt48x_port4(const void *priv)
{
    const bt48x_ramdac_t *ramdac = priv;

    if (!ramdac->port_select || !(ramdac->cmd_r2 & 0x20) || ((ramdac->cmd_r1 & 0x60) != 0x60) ||
        ((ramdac->type >= BT485A) && (ramdac->cmd_r3 & 0x60)))
        return 0;
    return (ramdac->cmd_r1 & 0x80) ? 2 : 1;
}

void
bt48x_recalctimings(void *priv, svga_t *svga)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) priv;

    svga->interlace = !!(ramdac->cmd_r2 & 0x08);
    svga->dac_render_post = bt48x_sar_line;
    svga->clock_multiplier = 0;
    svga->multiplexing_rate = 0;
    svga->true_color_bypass = 0;
    if ((ramdac->type >= BT485) && (ramdac->cmd_r3 & 0x08)) /* x2 clock multiplier; Beige: not on the 20C504 */
        svga->clock_multiplier = 1;

    svga->multiplexing_rate = (ramdac->cmd_r1 & 0x60) >> 5;
    if (svga->bpp >= 15)
        svga->true_color_bypass = !!(ramdac->cmd_r1 & 0x10);

#if 0
    pclog("CR0=%02x, CR1=%02x, CR2=%02x.\n", ramdac->cmd_r0, ramdac->cmd_r1, ramdac->cmd_r2);
#endif
}

/* Beige: the 64 x 64 cursor's planes (512 bytes each, top line first), for a
   chip that keeps its cursor in its own memory and gives it to the DAC (the
   Rendition V2x00's integrated one). */
uint8_t *
bt48x_cursor64_data(void *priv)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) priv;
    return ramdac->cursor64_data;
}

/* Beige: for a card on the new VGA core, the cursor's row (0 to its size - 1) over the w
   dots at p, which are the display's from its left edge on. */
void
bt48x_cursor_line(const svga_t *svga, int row, int x, uint32_t *p, int w)
{
    const bt48x_ramdac_t *ramdac = (const bt48x_ramdac_t *) svga->ramdac;
    const int             size   = svga->dac_hwcursor_latch.cur_xsize;
    const int             pitch  = size >> 3;
    const uint8_t        *cd     = ((size == 64) ? ramdac->cursor64_data : ramdac->cursor32_data) + row * pitch;
    const uint32_t       *clr    = ramdac->extpallook;

    for (int i = 0; i < size; i++) {
        int sh   = 7 - (i & 7);
        int comb = ((cd[i >> 3] >> sh) & 1) | (((cd[(i >> 3) + pitch * size] >> sh) & 1) << 1);

        if (((x + i) < 0) || ((x + i) >= w))
            continue;
        switch (ramdac->cmd_r2 & 0x03) {
            case 1: /* three colours */
                if (comb)
                    p[x + i] = clr[comb];
                break;
            case 2: /* PM/Windows */
                if (comb < 2)
                    p[x + i] = clr[comb + 1];
                else if (comb == 3)
                    p[x + i] ^= 0xffffff;
                break;
            case 3: /* X-Windows */
                if (comb >= 2)
                    p[x + i] = clr[comb - 1];
                break;
            default:
                break;
        }
    }
}

void
bt48x_hwcursor_draw(svga_t *svga, int displine)
{
    int             comb;
    int             b0;
    int             b1;
    uint16_t        dat[2];
    int             offset = svga->dac_hwcursor_latch.x - svga->dac_hwcursor_latch.xoff;
    int             pitch;
    int             bppl;
    int             mode;
    int             x_pos;
    int             y_pos;
    uint32_t        clr1;
    uint32_t        clr2;
    uint32_t        clr3;
    uint32_t       *p;
    const uint8_t  *cd;
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) svga->ramdac;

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
    mode = ramdac->cmd_r2 & 0x03;

    if (svga->interlace && svga->dac_hwcursor_oddeven)
        svga->dac_hwcursor_latch.addr += pitch;

    if (svga->dac_hwcursor_latch.cur_xsize == 64)
        cd = (uint8_t *) ramdac->cursor64_data;
    else
        cd = (uint8_t *) ramdac->cursor32_data;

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
                    case 2: /* PM/Windows */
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

void *
bt48x_ramdac_init(const device_t *info)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) calloc(1, sizeof(bt48x_ramdac_t));

    ramdac->type        = info->local;
    /* Preserve the input selection of cards which do not model PORTSEL. */
    ramdac->port_select = 1;

    /* Set the RAM DAC status byte to the correct ID bits.

        Both the BT484 and BT485 datasheets say this:
        SR7-SR6: These bits are identification values. SR7=0 and SR6=1.
        But all other sources seem to assume SR7=1 and SR6=0. */
    switch (ramdac->type) {
        case BT484:
            ramdac->status = 0x40;
            break;
        case ATT20C504:
            ramdac->status = 0x40;
            break;
        case BT485:
            ramdac->status = 0x60;
            break;
        case ATT20C505:
            ramdac->status = 0xd0;
            break;
        case BT485A:
            ramdac->status = 0x20;
            break;

        default:
            break;
    }

    return ramdac;
}

/* Beige: the identification bits of the status register (SR7-SR4), for a board whose parts
   read otherwise than the default. */
void
bt48x_set_id(void *priv, uint8_t id)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) priv;

    ramdac->status = id & 0xf0;
}

static void
bt48x_ramdac_close(void *priv)
{
    bt48x_ramdac_t *ramdac = (bt48x_ramdac_t *) priv;

    if (ramdac)
        free(ramdac);
}

const device_t bt484_ramdac_device = {
    .name          = "Brooktree Bt484 RAMDAC",
    .internal_name = "bt484_ramdac",
    .flags         = 0,
    .local         = BT484,
    .init          = bt48x_ramdac_init,
    .close         = bt48x_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t att20c504_ramdac_device = {
    .name          = "AT&T 20c504 RAMDAC",
    .internal_name = "att20c504_ramdac",
    .flags         = 0,
    .local         = ATT20C504,
    .init          = bt48x_ramdac_init,
    .close         = bt48x_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t bt485_ramdac_device = {
    .name          = "Brooktree Bt485 RAMDAC",
    .internal_name = "bt485_ramdac",
    .flags         = 0,
    .local         = BT485,
    .init          = bt48x_ramdac_init,
    .close         = bt48x_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t att20c505_ramdac_device = {
    .name          = "AT&T 20c505 RAMDAC",
    .internal_name = "att20c505_ramdac",
    .flags         = 0,
    .local         = ATT20C505,
    .init          = bt48x_ramdac_init,
    .close         = bt48x_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t bt485a_ramdac_device = {
    .name          = "Brooktree Bt485A RAMDAC",
    .internal_name = "bt485a_ramdac",
    .flags         = 0,
    .local         = BT485A,
    .init          = bt48x_ramdac_init,
    .close         = bt48x_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
