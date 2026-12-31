/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Trident TVGA (8900D) emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2018 Miran Grca.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>

#define TVGA8900B_ID              0x03
#define TVGA9000B_ID              0x23
#define TVGA8900CLD_ID            0x33

#define ROM_TVGA_8900B            "roms/video/tvga/tvga8900b.vbi"
#define ROM_TVGA_8900CLD          "roms/video/tvga/trident.bin"
#define ROM_TVGA_8900D_ONBOARD    "roms/machines/flytech386/FLYTECHV.VBI"
#define ROM_TVGA_8900DR           "roms/video/tvga/8900DR.VBI"
#define ROM_TVGA_9000B            "roms/video/tvga/tvga9000b.bin"
#define ROM_TVGA_9000B_NEC_SV9000 "roms/video/tvga/SV9000.VBI"

typedef struct tvga_t {
    mem_mapping_t linear_mapping;
    mem_mapping_t accel_mapping;

    svga_t svga;

    rom_t   bios_rom;
    uint8_t card_id;

    uint8_t tvga_3d8, tvga_3d9;
    int     oldmode;
    uint8_t oldctrl1;
    uint8_t oldctrl2, newctrl2;

    int      vram_size;
    uint32_t vram_mask;

    /* On the VGA core: the TKD8001 RAMDAC. */
    int     has_dac;
    int     dac_reads; /* pixel mask reads in a row: after four, 3C6h is the command register */
    uint8_t dac_cmd;
    uint8_t dac_tkd;
    uint8_t dac_test;
} tvga_t;

video_timings_t timing_tvga8900 = { .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 8, .read_w = 8, .read_l = 12 };
video_timings_t timing_tvga8900dr = { .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 5, .read_w = 5, .read_l = 10 };
video_timings_t timing_tvga9000 = { .type = VIDEO_ISA, .write_b = 7, .write_w = 7, .write_l = 12, .read_b = 7, .read_w = 7, .read_l = 12 };

static uint8_t crtc_mask[0x40] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0x7f, 0xff, 0x3f, 0x7f, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0x7f, 0xff, 0xff, 0xef,
    0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff,
    0x7f, 0x00, 0x00, 0x2f, 0x00, 0x00, 0x00, 0x03,
    0x00, 0x13, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static void tvga_recalcbanking(tvga_t *tvga);
void
tvga_out(uint16_t addr, uint8_t val, void *priv)
{
    tvga_t *tvga = (tvga_t *) priv;
    svga_t *svga = &tvga->svga;

    uint8_t old;

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3C5:
            switch (svga->seqaddr & 0xf) {
                case 0xB:
                    tvga->oldmode = 1;
                    break;
                case 0xC:
                    if (svga->seqregs[0xe] & 0x80)
                        svga->seqregs[0xc] = val;
                    break;
                case 0xd:
                    if (tvga->oldmode)
                        tvga->oldctrl2 = val;
                    else {
                        tvga->newctrl2 = val;
                        svga_recalctimings(svga);
                    }
                    break;
                case 0xE:
                    if (tvga->oldmode)
                        tvga->oldctrl1 = val;
                    else {
                        svga->seqregs[0xe] = val ^ 2;
                        tvga->tvga_3d8     = svga->seqregs[0xe] & 0xf;
                        tvga_recalcbanking(tvga);
                    }
                    return;

                default:
                    break;
            }
            break;

        case 0x3C6:
        case 0x3C7:
        case 0x3C8:
        case 0x3C9:
            if (tvga->card_id != TVGA9000B_ID) {
                tkd8001_ramdac_out(addr, val, svga->ramdac, svga);
                return;
            }
            break;

        case 0x3CF:
            switch (svga->gdcaddr & 15) {
                case 0x6:
                    old = svga->gdcreg[6];
                    svga_out(addr, val, svga);
                    if ((old & 0xc) != 0 && (val & 0xc) == 0) {
                        /*override mask - TVGA supports linear 128k at A0000*/
                        svga->banked_mask = 0x1ffff;
                    }
                    return;
                case 0xE:
                    svga->gdcreg[0xe] = val ^ 2;
                    tvga->tvga_3d9    = svga->gdcreg[0xe] & 0xf;
                    tvga_recalcbanking(tvga);
                    break;
                case 0xF:
                    svga->gdcreg[0xf] = val;
                    tvga_recalcbanking(tvga);
                    break;

                default:
                    break;
            }
            break;
        case 0x3D4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3D5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old = svga->crtc[svga->crtcreg];
            val &= crtc_mask[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (old != val) {
                if (svga->crtcreg < 0xe || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            switch (svga->crtcreg) {
                case 0x1e:
                    svga->vram_display_mask = (val & 0x80) ? tvga->vram_mask : 0x3ffff;
                    break;

                default:
                    break;
            }
            return;
        case 0x3D8:
            if (svga->gdcreg[0xf] & 4) {
                tvga->tvga_3d8 = val;
                tvga_recalcbanking(tvga);
            }
            return;
        case 0x3D9:
            if (svga->gdcreg[0xf] & 4) {
                tvga->tvga_3d9 = val;
                tvga_recalcbanking(tvga);
            }
            return;
        case 0x3DB:
            if (tvga->card_id != TVGA9000B_ID) {
                /*3db appears to be a 4 bit clock select register on 8900D*/
                svga->miscout  = (svga->miscout & ~0x0c) | ((val & 3) << 2);
                tvga->newctrl2 = (tvga->newctrl2 & ~0x01) | ((val & 4) >> 2);
                tvga->oldctrl1 = (tvga->oldctrl1 & ~0x10) | ((val & 8) << 1);
                svga_recalctimings(svga);
            }
            break;

        default:
            break;
    }
    svga_out(addr, val, svga);
}

uint8_t
tvga_in(uint16_t addr, void *priv)
{
    tvga_t *tvga = (tvga_t *) priv;
    svga_t *svga = &tvga->svga;

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3C5:
            if ((svga->seqaddr & 0xf) == 0xb) {
                tvga->oldmode = 0;
                return tvga->card_id; /*Must be at least a TVGA8900*/
            }
            if ((svga->seqaddr & 0xf) == 0xd) {
                if (tvga->oldmode)
                    return tvga->oldctrl2;
                return tvga->newctrl2;
            }
            if ((svga->seqaddr & 0xf) == 0xe) {
                if (tvga->oldmode)
                    return tvga->oldctrl1;
            }
            break;
        case 0x3C6:
        case 0x3C7:
        case 0x3C8:
        case 0x3C9:
            if (tvga->card_id != TVGA9000B_ID) {
                return tkd8001_ramdac_in(addr, svga->ramdac, svga);
            }
            break;
        case 0x3D4:
            return svga->crtcreg;
        case 0x3D5:
            if (svga->crtcreg > 0x18 && svga->crtcreg < 0x1e)
                return 0xff;
            return svga->crtc[svga->crtcreg];
        case 0x3d8:
            return tvga->tvga_3d8;
        case 0x3d9:
            return tvga->tvga_3d9;

        default:
            break;
    }
    return svga_in(addr, svga);
}

static void
tvga_recalcbanking(tvga_t *tvga)
{
    svga_t *svga = &tvga->svga;

    svga->write_bank = (tvga->tvga_3d8 & 0x1f) * 65536;

    if (svga->gdcreg[0xf] & 1)
        svga->read_bank = (tvga->tvga_3d9 & 0x1f) * 65536;
    else
        svga->read_bank = svga->write_bank;
}

void
tvga_recalctimings(svga_t *svga)
{
    const tvga_t *tvga = (tvga_t *) svga->priv;
    int           clksel;
    int           high_res_256 = 0;

    if (!svga->rowoffset)
        svga->rowoffset = 0x100; /*This is the only sensible way I can see this being handled,
                                   given that TVGA8900D has no overflow bits.
                                   Some sort of overflow is required for 320x200x24 and 1024x768x16*/
    if (svga->crtc[0x29] & 0x10)
        svga->rowoffset += 0x100;

    if (svga->bpp == 24)
        svga->hdisp = (svga->crtc[1] + 1) * 8;

    /* Modes 6Bh (8900D) and 70h (9000): a line total below the display's end, see tvga_core_timing. */
    if (svga->htotal <= svga->crtc[1])
        svga->htotal += 256;

    if ((svga->crtc[0x1e] & 0xA0) == 0xA0)
        svga->memaddr_latch |= 0x10000;
    if ((svga->crtc[0x27] & 0x01) == 0x01)
        svga->memaddr_latch |= 0x20000;
    if ((svga->crtc[0x27] & 0x02) == 0x02)
        svga->memaddr_latch |= 0x40000;

    if (tvga->oldctrl2 & 0x10) {
        svga->rowoffset <<= 1;
        svga->memaddr_latch <<= 1;
    }

    if (svga->gdcreg[0xf] & 0x08) { /* 16 dots a character clock, the blanking's too */
        svga->hdisp *= 2;
        svga->char_width *= 2;
        svga->dots_per_clock *= 2;
    }

    svga->interlace = (svga->crtc[0x1e] & 4);

    if (svga->interlace)
        svga->rowoffset >>= 1;

    if (tvga->card_id == TVGA8900CLD_ID)
        clksel = ((svga->miscout >> 2) & 3) | ((tvga->newctrl2 & 0x01) << 2) | ((tvga->oldctrl1 & 0x10) >> 1);
    else
        clksel = ((svga->miscout >> 2) & 3) | ((tvga->newctrl2 & 0x01) << 2) | ((tvga->newctrl2 & 0x40) >> 3);

    switch (clksel) {
        case 0x2:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 44900000.0;
            break;
        case 0x3:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 36000000.0;
            break;
        case 0x4:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 57272000.0;
            break;
        case 0x5:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 65000000.0;
            break;
        case 0x6:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 50350000.0;
            break;
        case 0x7:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 40000000.0;
            break;
        case 0x8:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 88000000.0;
            break;
        case 0x9:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 98000000.0;
            break;
        case 0xa:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 118800000.0;
            break;
        case 0xb:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 108000000.0;
            break;
        case 0xc:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 72000000.0;
            break;
        case 0xd:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 77000000.0;
            break;
        case 0xe:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 80000000.0;
            break;
        case 0xf:
            svga->clock = (cpuclock * (double) (1ULL << 32)) / 75000000.0;
            break;

        default:
            break;
    }

    if (tvga->card_id != TVGA8900CLD_ID) {
        /*TVGA9000 doesn't seem to have support for a 'high res' 256 colour mode
          (without the VGA pixel doubling). Instead it implements these modes by
          doubling the horizontal pixel count and pixel clock. Hence we use a
          basic heuristic to detect this*/
        if (svga->interlace)
            high_res_256 = (svga->htotal * 8) > (svga->vtotal * 4);
        else
            high_res_256 = (svga->htotal * 8) > (svga->vtotal * 2);
    }

    if ((tvga->oldctrl2 & 0x10) || high_res_256) {
        if (high_res_256)
            svga->hdisp /= 2;
        switch (svga->bpp) {
            case 8:
                svga->render = svga_render_8bpp_highres;
                break;
            case 15:
                svga->render = svga_render_15bpp_highres;
                svga->hdisp /= 2;
                break;
            case 16:
                svga->render = svga_render_16bpp_highres;
                svga->hdisp /= 2;
                break;
            case 24:
                svga->render = svga_render_24bpp_highres;
                svga->hdisp /= 3;
                svga->clocks_per_dot = 3;
                break;

            default:
                break;
        }
        svga->lowres = 0;
    } else if ((tvga->card_id == TVGA8900CLD_ID) && svga->lowres && (svga->bpp > 8)) {
        /* The modes without paging: a byte lasts two clocks. 6Bh, 7Eh and 7Fh (320x200) double
           their lines, and the lowres renderers show each pixel twice; 70h and 71h (512x480)
           don't, and show it once. */
        svga->clocks_per_dot = (svga->bpp == 24) ? 3 : 2;
        if (!(svga->crtc[9] & 0x9f)) {
            svga->clocks_per_dot *= 2;
            svga->lowres = 0;
            svga->render = (svga->bpp == 24) ? svga_render_24bpp_highres : ((svga->bpp == 16) ? svga_render_16bpp_highres : svga_render_15bpp_highres);
        }
        svga->hdisp /= svga->clocks_per_dot;
    }
}

/* On the VGA core (vid_vga_core.c). Registers: VGADOC 4b TRIDENT.TXT, the
   TKD8001 data sheet (both in Info\Specs\Video), XFree86 3.3.6
   t89_driver.c, and the BIOSes' mode tables. */

static double
tvga_core_clock(svga_t *svga, int sel)
{
    /* Trident's clock chips: TCK9001 (the first eight), TCK9002, TCK9004. */
    static const double mhz[16] = { 25.175, 28.322, 44.9, 36.0, 57.272, 65.0, 50.35, 40.0, 88.0, 98.0, 118.8, 108.0, 72.0, 77.0, 80.0, 75.0 };
    static const double div[4]  = { 1.0, 2.0, 4.0, 1.5 };
    const tvga_t       *tvga    = (tvga_t *) svga->priv;

    sel |= (tvga->newctrl2 & 0x01) << 2;
    if (tvga->card_id == TVGA8900CLD_ID)
        sel |= (tvga->oldctrl1 & 0x10) >> 1;
    else if (tvga->card_id == TVGA9000B_ID)
        sel |= (tvga->newctrl2 & 0x40) >> 3;

    return mhz[sel] * 1000000.0 / div[(tvga->newctrl2 >> 1) & 3];
}

/* What the DAC makes of the pixel bytes: the command register's bits 5-7. */
static void
tvga_core_dac_format(const tvga_t *tvga, vgacore_t *c)
{
    static const uint8_t fmt[8] = { 0, 15, 24, 16, 15, 15, 24, 16 };
    int                  mode   = tvga->dac_cmd >> 5;

    if (!tvga->has_dac)
        return;
    if ((mode >= 6) && (tvga->dac_tkd & 0x40))
        mode ^= 1; /* AT&T's numbers for modes 6 and 7, not Sierra's */
    c->ext.hicolor     = fmt[mode];
    c->ext.hicolor_lut = (mode < 4);
}

static void
tvga_core_timing(svga_t *svga)
{
    const tvga_t *tvga = (tvga_t *) svga->priv;
    vgacore_t    *c    = (vgacore_t *) svga->vgacore;
    uint8_t       r1e  = svga->crtc[0x1e];
    int           cld  = (tvga->card_id == TVGA8900CLD_ID);
    int           gfx  = svga->gdcreg[0x06] & 0x01;
    int           c256 = gfx && (svga->gdcreg[0x05] & 0x40);
    int           page = c256 && (tvga->oldctrl2 & 0x10);

    /* CR1E bit 7: the address counter past 64K, with start address bit 16 in bit 5. */
    if (r1e & 0x80)
        c->ext.start_hi = (uint32_t) (r1e & 0x20) << 11;
    else
        c->ext.ma_mask = 0xffff;
    if (cld) {
        c->ext.start_hi |= (uint32_t) (svga->crtc[0x27] & 0x03) << 17;
        c->ext.row_hi = (svga->crtc[0x29] & 0x10) << 4;
        c->ext.pan_lo = !!(svga->gdcreg[0x0f] & 0x02);
    } else if (!page)
        c->ext.start_hi |= (uint32_t) (tvga->oldctrl1 & 0x01) << 17;
    /* An offset of 0 is 100h, as on the TGUI (vid_tgui9440.c). */
    if (!(svga->crtc[0x13] | c->ext.row_hi))
        c->ext.row_hi = 0x100;

    /* Modes 6Bh (8900D) and 70h (9000) have a line total below the display's
       end, and write no register with a ninth bit. With 256 more, the line
       rate comes out right (31.6 and 30.2 kHz) and their blanking and sync
       ends fit: taken as a nine-bit counter that cannot end inside the display. */
    if (c->htotal <= c->hdispend)
        c->htotal += 256;

    if (page) {
        /* Paging mode: 8 bytes a character, start and row in 8 bytes too. */
        c->ext.pix8        = 1;
        c->ext.start_shift = 1;
        c->ext.row_mul     = 4;
    }
    if (cld && gfx && (svga->gdcreg[0x0f] & 0x08))
        c->ext.hmul = 2; /* 16 dots a character clock */
    if (!cld && gfx && !c256 && (tvga->newctrl2 & 0x08) && (c->dot_div == 2)) {
        /* Mode 60h, 1024x768 in 4 colours: a character of 16 clocks (SR01
           bit 3) shows 16 pixels of 2 bits, not 8 doubled ones. */
        c->ext.pix2 = 2;
        c->ext.hmul = 2;
        c->dot_div  = 1;
        c->char_ticks >>= 1;
    }
    if (r1e & 0x04) {
        /* Interlaced: CR13 is two scanlines. */
        c->ext.ilace = 1;
        c->ext.row_mul >>= 1;
    }

    if (c256 && (c->dots == 8)) {
        tvga_core_dac_format(tvga, c);
        if (c->ext.hicolor) {
            /* A pixel is 2 or 3 bytes of a dot (paging mode) or two each: show
               it once, or twice when its lines are doubled too. */
            int n = ((c->ext.hicolor == 24) ? 3 : 2) * (page ? 1 : 2) * c->dot_div;

            c->ext.dot_skip = ((svga->crtc[0x09] & 0x9f) && !(n & 1) && !disable_doubling) ? (n >> 1) : n;
        } else if (!page && (c->dot_clock > 30000000.0))
            c->ext.half_dots = 1; /* a fast clock because each byte lasts two: 640 pixels and up */
    }
}

static void
tvga_core_recalcbanking(tvga_t *tvga)
{
    if (tvga->oldmode) /* old mode: 128 KB banks */
        tvga->svga.write_bank = tvga->svga.read_bank = ((tvga->oldctrl1 >> 1) & 3) << 17;
    else
        tvga_recalcbanking(tvga);
}

static int
tvga_core_dac_in(tvga_t *tvga, uint16_t addr, uint8_t *ret)
{
    int rs2 = tvga->svga.crtc[0x29] & 0x01;

    if (addr != 0x3c6)
        tvga->dac_reads = 0;
    switch (addr) {
        case 0x3c6:
            if (rs2)
                *ret = tvga->dac_tkd;
            else if (tvga->dac_reads == 4)
                *ret = tvga->dac_cmd;
            else {
                tvga->dac_reads++;
                return 0;
            }
            return 1;
        case 0x3c7:
            *ret = tvga->dac_cmd;
            return rs2;
        case 0x3c8:
            *ret = 0xff;
            return rs2;
        default:
            *ret = tvga->dac_test;
            return rs2;
    }
}

static int
tvga_core_dac_out(tvga_t *tvga, uint16_t addr, uint8_t val)
{
    svga_t  *svga = &tvga->svga;
    int      rs2  = svga->crtc[0x29] & 0x01;
    int      cmd  = (addr == 0x3c7) ? rs2 : ((addr == 0x3c6) && !rs2 && (tvga->dac_reads == 4));
    uint8_t *reg  = cmd ? &tvga->dac_cmd : ((addr == 0x3c6) ? &tvga->dac_tkd : &tvga->dac_test);

    tvga->dac_reads = 0;
    if (!cmd && !rs2)
        return 0;
    if ((addr != 0x3c8) && (*reg != val)) {
        vgacore_catch_up(svga);
        *reg = val;
        vgacore_set_ramdac_type(svga, (tvga->dac_cmd & 0x02) ? RAMDAC_8BIT : RAMDAC_6BIT);
        svga_recalctimings(svga);
    }
    return 1;
}

static uint8_t
tvga_core_in(uint16_t addr, void *priv)
{
    tvga_t *tvga = (tvga_t *) priv;
    svga_t *svga = &tvga->svga;
    uint8_t idx  = svga->crtcreg & 0x3f;
    uint8_t ret;

    switch (addr) {
        case 0x3c5:
            switch (svga->seqaddr & 0x0f) {
                case 0x0b: /* reading the chip version selects the new mode registers */
                    tvga->oldmode = 0;
                    tvga_core_recalcbanking(tvga);
                    return tvga->card_id;
                case 0x0d:
                    return tvga->oldmode ? tvga->oldctrl2 : tvga->newctrl2;
                case 0x0e:
                    return tvga->oldmode ? tvga->oldctrl1 : svga->seqregs[0x0e];
                case 0x0c:
                case 0x0f:
                    return svga->seqregs[svga->seqaddr & 0x0f];
                default:
                    break;
            }
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (tvga->has_dac && tvga_core_dac_in(tvga, addr, &ret))
                return ret;
            break;

        case 0x3cf:
            if ((svga->gdcaddr & 0x0f) >= 0x0e)
                return svga->gdcreg[svga->gdcaddr & 0x0f];
            break;

        case 0x3b5:
        case 0x3d5:
            if ((addr == 0x3d5) != (svga->miscout & 1))
                break;
            if ((idx > 0x18) && (idx != 0x22) && (idx != 0x24) && (idx != 0x26))
                return svga->crtc[idx];
            break;

        case 0x3b8:
        case 0x3d8:
            if ((addr == 0x3d8) == (svga->miscout & 1))
                return tvga->tvga_3d8;
            break;
        case 0x3b9:
        case 0x3d9:
            if ((addr == 0x3d9) == (svga->miscout & 1))
                return tvga->tvga_3d9;
            break;

        default:
            break;
    }

    return vgacore_in(addr, svga);
}

static void
tvga_core_out(uint16_t addr, uint8_t val, void *priv)
{
    tvga_t *tvga = (tvga_t *) priv;
    svga_t *svga = &tvga->svga;
    uint8_t idx  = svga->crtcreg & 0x3f;

    switch (addr) {
        case 0x3c4:
            svga->seqaddr = val & 0x0f;
            return;

        case 0x3c5:
            switch (svga->seqaddr & 0x0f) {
                case 0x0b: /* writing it selects the old mode registers */
                    tvga->oldmode = 1;
                    tvga_core_recalcbanking(tvga);
                    return;
                case 0x0c:
                    if (svga->seqregs[0x0e] & 0x80)
                        svga->seqregs[0x0c] = val;
                    return;
                case 0x0d:
                    vgacore_catch_up(svga);
                    if (tvga->oldmode)
                        tvga->oldctrl2 = val;
                    else
                        tvga->newctrl2 = val;
                    svga_recalctimings(svga);
                    return;
                case 0x0e:
                    if (tvga->oldmode) {
                        vgacore_catch_up(svga);
                        tvga->oldctrl1 = val;
                        svga_recalctimings(svga);
                    } else {
                        svga->seqregs[0x0e] = val ^ 0x02;
                        tvga->tvga_3d8      = svga->seqregs[0x0e] & 0x0f;
                    }
                    tvga_core_recalcbanking(tvga);
                    return;
                case 0x0f:
                    svga->seqregs[0x0f] = val;
                    return;
                default:
                    break;
            }
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (tvga->has_dac && tvga_core_dac_out(tvga, addr, val))
                return;
            break;

        case 0x3cf:
            switch (svga->gdcaddr & 0x0f) {
                case 0x0e:
                    svga->gdcreg[0x0e] = val ^ 0x02;
                    tvga->tvga_3d9     = svga->gdcreg[0x0e] & 0x0f;
                    tvga_core_recalcbanking(tvga);
                    return;
                case 0x0f:
                    if (svga->gdcreg[0x0f] != val) {
                        vgacore_catch_up(svga);
                        svga->gdcreg[0x0f] = val;
                        tvga_core_recalcbanking(tvga);
                        svga_recalctimings(svga);
                    }
                    return;
                default:
                    break;
            }
            break;

        case 0x3b5:
        case 0x3d5:
            if (((addr == 0x3d5) == (svga->miscout & 1)) && (idx > 0x18)) {
                if (svga->crtc[idx] != val) {
                    vgacore_catch_up(svga);
                    svga->crtc[idx] = val;
                    svga_recalctimings(svga);
                }
                return;
            }
            break;

        case 0x3b8:
        case 0x3d8:
            if (((addr == 0x3d8) == (svga->miscout & 1)) && (svga->gdcreg[0x0f] & 0x04)) {
                tvga->tvga_3d8 = val;
                tvga_core_recalcbanking(tvga);
            }
            return;
        case 0x3b9:
        case 0x3d9:
            if (((addr == 0x3d9) == (svga->miscout & 1)) && (svga->gdcreg[0x0f] & 0x04)) {
                tvga->tvga_3d9 = val;
                tvga_core_recalcbanking(tvga);
            }
            return;

        case 0x3bb:
        case 0x3db:
            if (((addr == 0x3db) == (svga->miscout & 1)) && (tvga->card_id == TVGA8900CLD_ID)) {
                /* A 4-bit clock select on the 8900D (in no document; from the old code). */
                vgacore_catch_up(svga);
                svga->miscout  = (svga->miscout & ~0x0c) | ((val & 3) << 2);
                tvga->newctrl2 = (tvga->newctrl2 & ~0x01) | ((val & 4) >> 2);
                tvga->oldctrl1 = (tvga->oldctrl1 & ~0x10) | ((val & 8) << 1);
                svga_recalctimings(svga);
                return;
            }
            break;

        default:
            break;
    }

    vgacore_out(addr, val, svga);
}

static void
tvga_core_start(tvga_t *tvga)
{
    vgacore_t *c;

    vgacore_init(&tvga->svga, VGACORE_PACKED_C4);
    c              = (vgacore_t *) tvga->svga.vgacore;
    c->clock_hz    = tvga_core_clock;
    c->timing_hook = tvga_core_timing;
    /* The 8900B's BIOS (1990) has no high colour modes and never resets such a
       DAC's command register, which Windows 3.1 sets to FFh by accident (four
       reads of 3C6h, then a write): that board has a plain VGA DAC. */
    tvga->has_dac  = (tvga->card_id == TVGA8900CLD_ID);

    /* What the chip takes from the board's pull-ups and -downs at reset (8900D
       and 9000 data sheets, RMD7-0 and MD7-0). SR0C: 16-bit memory, the DRAMs
       fitted, port 46E8h, 32K BIOS. The 8900B's BIOS allows 1024x768 in 256
       colours only with all eight DRAMs. SR0F: 16-bit BIOS, enabled, ports at
       3xxh, ISA bus, and the switches at 0, for an interlaced monitor. */
    if (tvga->card_id == TVGA9000B_ID)
        tvga->svga.seqregs[0x0c] = 0x8f; /* bit 5 clear: four DRAMs, 512 KB */
    else
        tvga->svga.seqregs[0x0c] = 0x8d | ((tvga->vram_size >= (1 << 20)) ? 0x60 : ((tvga->vram_size >= (512 << 10)) ? 0x40 : 0x20));
    tvga->svga.seqregs[0x0f] = 0xf0;
    svga_recalctimings(&tvga->svga);
}

static void *
tvga_init(const device_t *info)
{
    const char *bios_fn;
    tvga_t     *tvga    = calloc(1, sizeof(tvga_t));
    int         core    = !vgacore_legacy_forced();

    uint32_t    local   = info->local;
    if ((local == 0x00000000) || (local == TVGA9000B_ID)) /* the cards with a choice of BIOS */
        local   = device_get_bios_local(info, device_get_config_bios("bios"));

    tvga->card_id = local & 0xff;

    const uint64_t bios_flags = (info->local == 0x00000000) ?
                            device_get_bios_flags(info, device_get_config_bios("bios")) :
                            0x0000000000000000ULL;

    if (tvga->card_id == TVGA9000B_ID) {
        video_inform_card(&tvga->svga.timing, &timing_tvga9000, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
        tvga->vram_size = 512 << 10;
    } else {
        if (local & 0x0100)
            video_inform_card(&tvga->svga.timing, &timing_tvga8900dr, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
        else
            video_inform_card(&tvga->svga.timing, &timing_tvga8900, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
        tvga->vram_size = device_get_config_int("memory");
        video_clamp_vram(bios_flags, &tvga->vram_size);
        tvga->vram_size <<= 10;
    }

    tvga->vram_mask = tvga->vram_size - 1;

    switch (tvga->card_id) {
        case TVGA8900B_ID:
            bios_fn = ROM_TVGA_8900B;
            break;
        case TVGA8900CLD_ID:
            if (local & 0x0200)
                bios_fn = ROM_TVGA_8900D_ONBOARD;
            else if (local & 0x0100)
                bios_fn = ROM_TVGA_8900DR;
            else
                bios_fn = ROM_TVGA_8900CLD;
            break;
        case TVGA9000B_ID:
            bios_fn = (local & 0x100) ? ROM_TVGA_9000B_NEC_SV9000 : ROM_TVGA_9000B;
            break;
        default:
            free(tvga);
            return NULL;
    }

    rom_init(&tvga->bios_rom, bios_fn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

    svga_init(info, &tvga->svga, tvga, tvga->vram_size,
              core ? NULL : tvga_recalctimings,
              core ? tvga_core_in : tvga_in, core ? tvga_core_out : tvga_out,
              NULL,
              NULL);

    if (core)
        tvga_core_start(tvga);
    else if (tvga->card_id != TVGA9000B_ID)
        tvga->svga.ramdac = device_add(&tkd8001_ramdac_device);

    io_sethandler(0x03a0, 0x0040, core ? tvga_core_in : tvga_in, NULL, NULL, core ? tvga_core_out : tvga_out, NULL, NULL, tvga);

    return tvga;
}

void
tvga_close(void *priv)
{
    tvga_t *tvga = (tvga_t *) priv;

    vgacore_close(&tvga->svga);
    svga_close(&tvga->svga);

    free(tvga);
}

void
tvga_speed_changed(void *priv)
{
    tvga_t *tvga = (tvga_t *) priv;

    svga_recalctimings(&tvga->svga);
}

void
tvga_force_redraw(void *priv)
{
    tvga_t *tvga = (tvga_t *) priv;

    vgacore_invalidate(&tvga->svga);
    tvga->svga.fullchange = tvga->svga.monitor->mon_changeframecount;
}

static const device_config_t tvga8900_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "tvga8900dr",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Trident TVGA 8900B",
                .internal_name = "tvga8900b",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TVGA8900B_ID,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_TVGA_8900B, "" }
            },
            {
                .name          = "Trident TVGA 8900D",
                .internal_name = "tvga8900d",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TVGA8900CLD_ID,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_TVGA_8900CLD, "" }
            },
            {
                .name          = "Trident TVGA 8900D-R",
                .internal_name = "tvga8900dr",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TVGA8900CLD_ID | 0x0100,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_TVGA_8900DR, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1024,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            /*Chip supports 2mb, but drivers are buggy*/
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
// clang-format off
};

static const device_config_t tvga_config[] = {
    // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1024,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            /*Chip supports 2mb, but drivers are buggy*/
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
// clang-format off
};

static const device_config_t tvga9000b_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "tvga9000b",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Generic",
                .internal_name = "tvga9000b",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TVGA9000B_ID,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_TVGA_9000B, "" }
            },
            {
                .name          = "NEC SV9000",
                .internal_name = "nec_sv9000",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = TVGA9000B_ID | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_TVGA_9000B_NEC_SV9000, "" }
            },
            { .files_no = 0 }
        },
    },
    { .name = "", .description = "", .type = CONFIG_END }
// clang-format off
};

const device_t tvga8900_device = {
    .name          = "Trident TVGA 8900",
    .internal_name = "tvga8900",
    .flags         = DEVICE_ISA | DEVICE_ISA16 | DEVICE_BIOS_ALIAS,
    .local         = 0,
    .init          = tvga_init,
    .close         = tvga_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = tvga_speed_changed,
    .force_redraw  = tvga_force_redraw,
    .config        = tvga8900_config
};

const device_t tvga8900d_onboard_device = {
    .name          = "Trident TVGA 8900D (On-Board)",
    .internal_name = "tvga8900d_onboard",
    .flags         = DEVICE_ISA | DEVICE_BIOS_ALIAS,
    .local         = TVGA8900CLD_ID | 0x0200,
    .init          = tvga_init,
    .close         = tvga_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = tvga_speed_changed,
    .force_redraw  = tvga_force_redraw,
    .config        = tvga_config
};

const device_t tvga9000b_device = {
    .name          = "Trident TVGA 9000B",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "tvga9000b_migrated",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = TVGA9000B_ID,
    .init          = tvga_init,
    .close         = tvga_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = tvga_speed_changed,
    .force_redraw  = tvga_force_redraw,
    .config        = tvga9000b_config
};
