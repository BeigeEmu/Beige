/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          ATI 18800 emulation (VGA Edge-16)
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2020 Miran Grca.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_ati_eeprom.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>

#define BIOS_ROM_PATH_WONDER         "roms/video/ati18800/VGA_Wonder_V3-1.02.bin"
#define BIOS_ROM_PATH_VGA88          "roms/video/ati18800/vga88.bin"
#define BIOS_ROM_PATH_EDGE16         "roms/video/ati18800/vgaedge16.vbi"

enum {
    ATI18800_WONDER = 0,
    ATI18800_VGA88,
    ATI18800_EDGE16
};

typedef struct ati18800_t {
    svga_t       svga;
    ati_eeprom_t eeprom;

    rom_t bios_rom;

    uint8_t regs[256];
    int     index;
    int     type;
    uint32_t memory;
} ati18800_t;

static video_timings_t timing_ati18800 = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };

static void
ati18800_out(uint16_t addr, uint8_t val, void *priv)
{
    ati18800_t *ati18800 = (ati18800_t *) priv;
    svga_t     *svga     = &ati18800->svga;
    uint8_t     old;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x1ce:
            ati18800->index = val;
            break;
        case 0x1cf:
            old                             = ati18800->regs[ati18800->index];
            ati18800->regs[ati18800->index] = val;
            switch (ati18800->index) {
                case 0xa7:
                    if ((old ^ val) & 0x80)
                        svga_recalctimings(svga);
                    break;
                case 0xad:
                    if ((old ^ val) & 0x0c)
                        svga_recalctimings(svga);
                    break;
                case 0xb0:
                    if ((old ^ val) & 0xf6)
                        svga_recalctimings(svga);
                    break;
                case 0xb2:
                case 0xbe:
                    if (ati18800->regs[0xbe] & 0x08) { /* Read/write bank mode */
                        svga->read_bank  = ((ati18800->regs[0xb2] & 0xe0) >> 5) * 0x10000;
                        svga->write_bank = ((ati18800->regs[0xb2] & 0x0e) >> 1) * 0x10000;
                    } else { /* Single bank mode */
                        svga->read_bank  = ((ati18800->regs[0xb2] & 0x0e) >> 1) * 0x10000;
                        svga->write_bank = ((ati18800->regs[0xb2] & 0x0e) >> 1) * 0x10000;
                    }
                    if (ati18800->index == 0xbe) {
                        if ((old ^ val) & 0x41)
                            svga_recalctimings(svga);
                    }
                    break;
                case 0xb3:
                    ati_eeprom_write(&ati18800->eeprom, val & 8, val & 2, val & 1);
                    break;
                case 0xb6:
                    if ((old ^ val) & 0x10)
                        svga_recalctimings(svga);
                    break;
                case 0xb8:
                    if ((old ^ val) & 0x40)
                        svga_recalctimings(svga);
                    break;
                case 0xb9:
                    if ((old ^ val) & 0x02)
                        svga_recalctimings(svga);
                    break;

                default:
                    break;
            }
            break;

        case 0x3D4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3D5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80) && !(ati18800->regs[0xb4] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80) && !(ati18800->regs[0xb4] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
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
            break;

        default:
            break;
    }
    svga_out(addr, val, svga);
}

static uint8_t
ati18800_in(uint16_t addr, void *priv)
{
    ati18800_t *ati18800 = (ati18800_t *) priv;
    svga_t     *svga     = &ati18800->svga;
    uint8_t     temp     = 0xff;

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x1ce:
            temp = ati18800->index;
            break;
        case 0x1cf:
            switch (ati18800->index) {
                case 0xb7:
                    temp = ati18800->regs[0xb7] & ~0x08;
                    if (ati_eeprom_read(&ati18800->eeprom))
                        temp |= 0x08;
                    break;
                case 0xbb:
                    temp = ati18800->regs[0xbb];
                    temp &= ~0x20;
                    if (ati18800->memory == 512)
                        temp |= 0x20;
                    break;
                default:
                    temp = ati18800->regs[ati18800->index];
                    break;
            }
            break;

        case 0x3D4:
            temp = svga->crtcreg;
            break;
        case 0x3D5:
            temp = svga->crtc[svga->crtcreg];
            break;
        default:
            temp = svga_in(addr, svga);
            break;
    }
    return temp;
}

static void
ati18800_recalctimings(svga_t *svga)
{
    const ati18800_t *ati18800 = (ati18800_t *) svga->priv;
    int               clock_sel;

    svga->hoverride = 1;

    clock_sel = 0x00;

    if (svga->miscout & 0x04)
        clock_sel |= 0x01;
    if (svga->miscout & 0x08)
        clock_sel |= 0x02;
    if (ati18800->regs[0xb2] & 0x40)
        clock_sel |= 0x04;
    if (ati18800->regs[0xbe] & 0x10)
        clock_sel |= 0x08;

    svga->interlace = (ati18800->regs[0xb2] & 0x01);
    if (svga->interlace)
        svga->dispend >>= 1;

    if (ati18800->regs[0xb0] & 0x40)
        svga->memaddr_latch |= 0x10000;

    if (ati18800->regs[0xb0] & 0x80)
        svga->memaddr_latch |= 0x20000;

    if ((ati18800->regs[0xb6] & 0x18) >= 0x10) {
        svga->hdisp <<= 1;
        svga->htotal <<= 1;
        svga->rowoffset <<= 1;
    }

    if (ati18800->regs[0xb0] & 0x26) {
        svga->lowres = 0;
        if ((ati18800->regs[0xb6] & 0x18) >= 0x10)
            svga->packed_4bpp = 2;
        else
            svga->packed_4bpp = 0;
    } else
        svga->packed_4bpp = 0;

    if ((ati18800->regs[0xb6] & 0x18) == 0x08) {
        svga->hdisp <<= 1;
        svga->htotal <<= 1;
        svga->ati_4color = 1;
    } else
        svga->ati_4color = 0;


    if (!svga->scrblank && svga->attr_palette_enable) {
        switch (clock_sel) {
            case 0:
            case 5:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 50175000.0;
                break;
            case 1:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 56644000.0;
                break;
            case 3:
            case 4:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 44900000.0;
                break;
            case 7:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 36000000.0;
                break;
            default:
                break;
        }

        switch ((ati18800->regs[0xb8] >> 6) & 0x03) {
            case 0x01:
                svga->clock *= 2.0;
                break;
            case 0x02:
                svga->clock *= 3.0;
                break;
            case 0x03:
                svga->clock *= 4.0;
                break;
            default:
                break;
        }

        if (svga->interlace)
            svga->clock /= 2.0;

        if ((svga->gdcreg[6] & 0x01) || (svga->attrregs[0x10] & 0x01)) {
            if ((svga->gdcreg[5] & 0x40) || (svga->attrregs[0x10] & 0x40) || (ati18800->regs[0xb0] & 0x26)) {
                svga->map8 = svga->pallook;
                if (svga->lowres)
                    svga->render = svga_render_8bpp_lowres;
                else {
                    svga->render = svga_render_8bpp_highres;
                    /* B0h bit 4: 512 KB, addresses in units of eight bytes instead of four. */
                    if (!svga->packed_4bpp && (ati18800->regs[0xb0] & 0x10)) {
                        svga->memaddr_latch <<= 1;
                        svga->rowoffset <<= 1;
                    }
                }
            } else if (!svga->ati_4color)
                svga->hoverride = 0;
        } else
            svga->hoverride = 0;
    }
}

/* On the VGA core (vid_vga_core.c). Registers: VGADOC's ATI.TXT, XFree86
   3.3.6 atiwonder.c, and the BIOSes' mode tables. The BIOS names its chip at
   C000:0043h ('1' 18800, '2' 18800-1) and its clock chip at 0042h (bit 4 an
   18810, else crystals): the Wonder is a 18800, the VGA88 a 18800-1, the
   Edge 16 a 18800-1 with an 18810. */

static double
ati18800_core_clock(svga_t *svga, int sel)
{
    static const double crystals[8] = { 50175000.0, 56644000.0, 50175000.0, 44900000.0, 44900000.0, 50175000.0, 36000000.0, 36000000.0 };
    static const double ati18810[16] = {
        42954000.0, 48771000.0, 16657000.0, 36000000.0, 50350000.0, 56640000.0, 28322000.0, 44900000.0,
        30240000.0, 32000000.0, 37500000.0, 39000000.0, 40000000.0, 56644000.0, 75000000.0, 65000000.0
    };
    const ati18800_t *ati18800 = (ati18800_t *) svga->priv;
    double            hz;

    if (ati18800->type == ATI18800_EDGE16) {
        /* BEh bit 4 counts inverted: the IBM modes have it set (50.35 MHz
           over 2) and the 132-column ones clear (40 MHz: 31.4 kHz). */
        sel |= ((ati18800->regs[0xb9] & 0x02) << 1) | ((ati18800->regs[0xbe] & 0x10) ? 0 : 8);
        hz = ati18810[sel];
    } else {
        if (ati18800->type == ATI18800_WONDER)
            sel |= (ati18800->regs[0xb2] & 0x40) >> 4;
        else
            sel |= (ati18800->regs[0xbe] & 0x10) >> 2;
        hz = crystals[sel];
    }
    return hz / (double) ((ati18800->regs[0xb8] >> 6) + 1);
}

static void
ati18800_core_timing(svga_t *svga)
{
    const ati18800_t *ati18800 = (ati18800_t *) svga->priv;
    vgacore_t        *c        = (vgacore_t *) svga->vgacore;
    const uint8_t    *r        = ati18800->regs;
    int               gfx      = svga->gdcreg[0x06] & 0x01;

    c->ext.start_hi = (uint32_t) (r[0xb0] & 0xc0) << 10;
    if (r[0xb0] & 0x01)
        c->skew++;

    if (gfx && (r[0xb6] & 0x10)) {
        /* 16 dots a character clock, CR13 in units of 4 addresses; packed
           pixels with the 256-colour memory, else planar. */
        c->ext.hmul    = 2;
        c->ext.row_mul = 4;
        c->ext.pix4p   = !!(r[0xb0] & 0x26);
    } else if (gfx && (r[0xb6] & 0x08)) {
        c->ext.hmul = 2;
        c->ext.pix2 = 1;
    } else if (gfx && (r[0xb0] & 0x26)) {
        /* 8 pixels of 256 colours a character clock: from 256 KB in units of
           4 bytes (B0h = 26h: 640x400 has CR13 = 50h), from 512 KB of 8
           (B0h = 30h: 28h). */
        c->ext.pix8 = 1;
        if (r[0xb0] & 0x10) {
            c->ext.start_shift = 1;
            c->ext.row_mul     = 4;
        }
    } else if (gfx && (ati18800->type != ATI18800_WONDER) && (r[0xb3] & 0x40)) {
        /* 18800-1: 16 dots a character clock, planar, CR13 in units of 4 bytes. */
        c->ext.hmul    = 2;
        c->ext.row_mul = 4;
    }

    c->ext.ilace = !!((ati18800->type == ATI18800_WONDER) ? (r[0xb2] & 0x01) : (r[0xbe] & 0x02));

    if (r[0xb1] & 0x40) {
        /* The vertical timings are divided by 2: the interlaced modes' tables
           count the whole picture. */
        int len = (c->vsync_end - c->vsync_start) & 0x0f;

        c->vtotal >>= 1;
        c->vdispend >>= 1;
        c->vsync_start >>= 1;
        c->vsync_end = (c->vsync_start + (len >> 1)) & 0x0f;
        c->vblank_start >>= 1;
        c->vblank_end >>= 1;
        c->vblank_end_mask >>= 1;
        c->line_compare >>= 1;
    }
}

static void
ati18800_core_banks(ati18800_t *ati18800)
{
    svga_t *svga = &ati18800->svga;
    uint8_t b2   = ati18800->regs[0xb2];

    svga->write_bank = svga->read_bank = (uint32_t) ((b2 >> 1) & 7) << 16;
    if ((ati18800->type != ATI18800_WONDER) && (ati18800->regs[0xbe] & 0x08))
        svga->read_bank = (uint32_t) (b2 >> 5) << 16;
}

static void
ati18800_core_out(uint16_t addr, uint8_t val, void *priv)
{
    ati18800_t *ati18800 = (ati18800_t *) priv;
    svga_t     *svga     = &ati18800->svga;
    uint8_t     old;

    switch (addr) {
        case 0x1ce:
            ati18800->index = val;
            return;
        case 0x1cf:
            old = ati18800->regs[ati18800->index];
            if (ati18800->index == 0xb3)
                ati_eeprom_write(&ati18800->eeprom, val & 8, val & 2, val & 1);
            if (old == val)
                return;
            vgacore_catch_up(svga);
            ati18800->regs[ati18800->index] = val;
            if ((ati18800->index == 0xb2) || (ati18800->index == 0xbe))
                ati18800_core_banks(ati18800);
            switch (ati18800->index) {
                case 0xb0:
                case 0xb1:
                case 0xb6:
                case 0xb8:
                case 0xb9:
                case 0xbe:
                    svga_recalctimings(svga);
                    break;
                case 0xb2: /* also the bank, which programs change all the time */
                    if ((old ^ val) & 0x41)
                        svga_recalctimings(svga);
                    break;
                case 0xb3:
                    if ((old ^ val) & 0x40)
                        svga_recalctimings(svga);
                    break;
                default:
                    break;
            }
            return;

        case 0x3b5:
        case 0x3d5:
            /* B4h bit 7: CR11's write protection does not count. */
            if ((ati18800->regs[0xb4] & 0x80) && (svga->crtc[0x11] & 0x80) && (svga->crtcreg <= 7)) {
                svga->crtc[0x11] &= ~0x80;
                vgacore_out(addr, val, svga);
                svga->crtc[0x11] |= 0x80;
                return;
            }
            break;

        default:
            break;
    }
    vgacore_out(addr, val, svga);
}

static uint8_t
ati18800_core_in(uint16_t addr, void *priv)
{
    ati18800_t *ati18800 = (ati18800_t *) priv;

    if ((addr & 0xfffe) == 0x01ce)
        return ati18800_in(addr, priv);
    return vgacore_in(addr, &ati18800->svga);
}

static void *
ati18800_init(const device_t *info)
{
    ati18800_t *ati18800 = calloc(1, sizeof(ati18800_t));
    int         core     = !vgacore_legacy_forced();

    video_inform_card(&ati18800->svga.timing, &timing_ati18800, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    ati18800->type = info->local;

    switch (info->local) {
        default:
        case ATI18800_WONDER:
            rom_init(&ati18800->bios_rom, BIOS_ROM_PATH_WONDER, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            ati18800->memory = device_get_config_int("memory");
            break;
        case ATI18800_VGA88:
            rom_init(&ati18800->bios_rom, BIOS_ROM_PATH_VGA88, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            ati18800->memory = 256;
            break;
        case ATI18800_EDGE16:
            rom_init(&ati18800->bios_rom, BIOS_ROM_PATH_EDGE16, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            ati18800->memory = device_get_config_int("memory");
            break;
    }

    svga_init(info, &ati18800->svga, ati18800, ati18800->memory << 10,
              core ? NULL : ati18800_recalctimings,
              core ? ati18800_core_in : ati18800_in, core ? ati18800_core_out : ati18800_out,
              NULL,
              NULL);

    io_sethandler(0x01ce, 0x0002, core ? ati18800_core_in : ati18800_in, NULL, NULL, core ? ati18800_core_out : ati18800_out, NULL, NULL, ati18800);
    io_sethandler(0x03a0, 0x0040, core ? ati18800_core_in : ati18800_in, NULL, NULL, core ? ati18800_core_out : ati18800_out, NULL, NULL, ati18800);

    ati18800->svga.miscout = 0;
    ati18800->svga.bpp = 8;
    ati18800->svga.packed_chain4 = 1;

    if (core) {
        vgacore_t *c;

        vgacore_init(&ati18800->svga, VGACORE_PACKED_C4);
        c              = (vgacore_t *) ati18800->svga.vgacore;
        c->clock_hz    = ati18800_core_clock;
        c->timing_hook = ati18800_core_timing;
        svga_recalctimings(&ati18800->svga);
    }

    ati_eeprom_load(&ati18800->eeprom, "ati18800.nvr", 0);

    return ati18800;
}

static int
ati18800_wonder_available(void)
{
    return rom_present(BIOS_ROM_PATH_WONDER);
}

static int
ati18800_vga88_available(void)
{
    return rom_present(BIOS_ROM_PATH_VGA88);
}

static int
ati18800_available(void)
{
    return rom_present(BIOS_ROM_PATH_EDGE16);
}

static void
ati18800_close(void *priv)
{
    ati18800_t *ati18800 = (ati18800_t *) priv;

    vgacore_close(&ati18800->svga);
    svga_close(&ati18800->svga);

    free(ati18800);
}

static void
ati18800_speed_changed(void *priv)
{
    ati18800_t *ati18800 = (ati18800_t *) priv;

    svga_recalctimings(&ati18800->svga);
}

static void
ati18800_force_redraw(void *priv)
{
    ati18800_t *ati18800 = (ati18800_t *) priv;

    vgacore_invalidate(&ati18800->svga);
    ati18800->svga.fullchange = ati18800->svga.monitor->mon_changeframecount;
}

static const device_config_t ati18800_wonder_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection = {
            { .description = "256 KB", .value = 256 },
            { .description = "512 KB", .value = 512 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t ati18800_wonder_device = {
    .name          = "ATI VGA Wonder 16",
    .internal_name = "ati18800w",
    .flags         = DEVICE_ISA,
    .local         = ATI18800_WONDER,
    .init          = ati18800_init,
    .close         = ati18800_close,
    .reset         = NULL,
    .available     = ati18800_wonder_available,
    .speed_changed = ati18800_speed_changed,
    .force_redraw  = ati18800_force_redraw,
    .config        = ati18800_wonder_config
};

const device_t ati18800_vga88_device = {
    .name          = "ATI 18800-1",
    .internal_name = "ati18800v",
    .flags         = DEVICE_ISA,
    .local         = ATI18800_VGA88,
    .init          = ati18800_init,
    .close         = ati18800_close,
    .reset         = NULL,
    .available     = ati18800_vga88_available,
    .speed_changed = ati18800_speed_changed,
    .force_redraw  = ati18800_force_redraw,
    .config        = NULL,
    .alias         = "ATI VGA88"
};

const device_t ati18800_device = {
    .name          = "ATI VGA Edge 16",
    .internal_name = "ati18800",
    .flags         = DEVICE_ISA,
    .local         = ATI18800_EDGE16,
    .init          = ati18800_init,
    .close         = ati18800_close,
    .reset         = NULL,
    .available     = ati18800_available,
    .speed_changed = ati18800_speed_changed,
    .force_redraw  = ati18800_force_redraw,
    .config        = ati18800_wonder_config
};
