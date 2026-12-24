/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          ATI 28800 emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          greatpsycho,
 *
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2018 greatpsycho.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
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

enum {
    VGAWONDERXL = 1,
    VGAWONDERXLPLUS,
    VGAWONDERXL24,
    USE_CONFIG_BIOS
};

#define BIOS_ATIKOR_PATH         "roms/video/ati28800/atikorvga.bin"
#define BIOS_ATIKOR_4620P_PATH_L "roms/machines/spc4620p/31005h.u8"
#define BIOS_ATIKOR_4620P_PATH_H "roms/machines/spc4620p/31005h.u10"
#define BIOS_ATIKOR_6033P_PATH   "roms/machines/spc6033p/phoenix.BIN"
#define FONT_ATIKOR_PATH         "roms/video/ati28800/ati_ksc5601.rom"
#define FONT_ATIKOR_4620P_PATH   "roms/machines/spc4620p/svb6120a_font.rom"
#define FONT_ATIKOR_6033P_PATH   "roms/machines/spc6033p/svb6120a_font.rom"

#define BIOS_XL24_EVEN_PATH      "roms/video/ati28800/112-14318-102.bin"
#define BIOS_XL24_ODD_PATH       "roms/video/ati28800/112-14319-102.bin"

#define BIOS_ROM_PATH            "roms/video/ati28800/bios.bin"
#define BIOS_VGAXL_ROM_PATH      "roms/video/ati28800/ATI_VGAWonder_XL.bin"
#define BIOS_VGAXL_PLUS_ROM_PATH "roms/video/ati28800/VGAWonder1024D_XL_Plus_VGABIOS_U19.BIN"

typedef struct ati28800_t {
    svga_t       svga;
    ati_eeprom_t eeprom;

    rom_t         bios_rom;
    mem_mapping_t rom_window[4];

    uint8_t  regs[256];
    int      index;
    uint16_t vtotal;

    uint32_t memory;
    uint8_t  id;

    uint8_t  port_03dd_val;
    uint16_t get_korean_font_kind;
    int      in_get_korean_font_kind_set;
    int      get_korean_font_enabled;
    int      get_korean_font_index;
    uint16_t get_korean_font_base;
    int      ksc5601_mode_enabled;

    int type, type_korean;
    int rom_paged;
    int core; /* runs on the VGA core (vid_vga_core.c) */
} ati28800_t;

static video_timings_t timing_ati28800     = { .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 5, .read_w = 5, .read_l = 10 };
static video_timings_t timing_ati28800_spc = { .type = VIDEO_ISA, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 4, .read_w = 4, .read_l = 8 };

#ifdef ENABLE_ATI28800_LOG
int ati28800_do_log = ENABLE_ATI28800_LOG;

static void
ati28800_log(const char *fmt, ...)
{
    va_list ap;

    if (ati28800_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ati28800_log(fmt, ...)
#endif

static void    ati28800_recalctimings(svga_t *svga);
static uint8_t ati28800_in(uint16_t addr, void *priv);

/* The VGA Wonder XL and XL24 have a 64 KB BIOS but decode only the 32 KB its
   header declares. Registers A4h and A5h page the rest in, 4 KB at a time:
   bits 3:0 and 7:4 of A4h pick the ROM pages seen at C4000-C4FFF and
   C5000-C5FFF, those of A5h the pages at C6000-C6FFF and C7000-C7FFF; 54h
   and 76h are the identity mapping. The BIOS selects page 9 (or Dh)
   for a multisync monitor: it holds the lookup for the 800x600 and 1024x768
   modes, which the BIOS only calls when it sees that page's number at 6FFEh. */
static uint8_t
ati28800_rom_window_readb(uint32_t addr, void *priv)
{
    const ati28800_t *ati28800 = (ati28800_t *) priv;
    uint32_t          window   = (addr >> 12) & 3;
    uint32_t          page     = (ati28800->regs[0xa4 + (window >> 1)] >> ((window & 1) << 2)) & 0x0f;

    return ati28800->bios_rom.rom[(page << 12) | (addr & 0x0fff)];
}

static uint16_t
ati28800_rom_window_readw(uint32_t addr, void *priv)
{
    return ati28800_rom_window_readb(addr, priv) | (ati28800_rom_window_readb(addr + 1, priv) << 8);
}

static uint32_t
ati28800_rom_window_readl(uint32_t addr, void *priv)
{
    return ati28800_rom_window_readw(addr, priv) | (ati28800_rom_window_readw(addr + 2, priv) << 16);
}

static void
ati28800_rom_window_recalc(ati28800_t *ati28800)
{
    for (int i = 0; i < 4; i++) {
        uint32_t page = (ati28800->regs[0xa4 + (i >> 1)] >> ((i & 1) << 2)) & 0x0f;

        mem_mapping_set_exec(&ati28800->rom_window[i], ati28800->bios_rom.rom + (page << 12));
    }

    /* The same addresses now hold different code. */
    mem_invalidate_range(0xc4000, 0xc7fff);
}

/* Call after loading the 64 KB image at C0000. */
static void
ati28800_rom_paging_init(ati28800_t *ati28800)
{
    mem_mapping_set_addr(&ati28800->bios_rom.mapping, 0xc0000, 0x4000);
    for (int i = 0; i < 4; i++)
        mem_mapping_add(&ati28800->rom_window[i], 0xc4000 + (i << 12), 0x1000,
                        ati28800_rom_window_readb, ati28800_rom_window_readw, ati28800_rom_window_readl,
                        NULL, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM_WS, ati28800);

    ati28800->rom_paged  = 1;
    ati28800->regs[0xa4] = 0x54;
    ati28800->regs[0xa5] = 0x76;
    ati28800_rom_window_recalc(ati28800);
}

static void
ati28800_out(uint16_t addr, uint8_t val, void *priv)
{
    ati28800_t *ati28800 = (ati28800_t *) priv;
    svga_t     *svga     = &ati28800->svga;
    uint8_t     old;

    ati28800_log("ati28800_out : %04X %02X\n", addr, val);

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x1ce:
            ati28800->index = val;
            break;
        case 0x1cf:
            old                             = ati28800->regs[ati28800->index];
            ati28800->regs[ati28800->index] = val;
            ati28800_log("ATI 28800 write reg=0x%02X, val=0x%02X\n", ati28800->index, val);
            switch (ati28800->index) {
                case 0xa3:
                    if ((old ^ val) & 0x10)
                        svga_recalctimings(svga);
                    break;
                case 0xa7:
                    if ((old ^ val) & 0x80)
                        svga_recalctimings(svga);
                    break;
                case 0xad:
                    if ((old ^ val) & 0x0c)
                        svga_recalctimings(svga);
                    break;
                case 0xb0:
                    if ((old ^ val) & 0x60)
                        svga_recalctimings(svga);
                    break;
                case 0xb2:
                case 0xbe:
                    if (ati28800->regs[0xbe] & 0x08) { /* Read/write bank mode */
                        svga->read_bank  = (((ati28800->regs[0xb2] & 0x01) << 3) | ((ati28800->regs[0xb2] & 0xe0) >> 5)) * 0x10000;
                        svga->write_bank = ((ati28800->regs[0xb2] & 0x1e) >> 1) * 0x10000;
                    } else { /* Single bank mode */
                        svga->read_bank  = ((ati28800->regs[0xb2] & 0x1e) >> 1) * 0x10000;
                        svga->write_bank = ((ati28800->regs[0xb2] & 0x1e) >> 1) * 0x10000;
                    }
                    if (ati28800->index == 0xbe) {
                        if ((old ^ val) & 0x12) /* Beige: bit 1 interlace too */
                            svga_recalctimings(svga);
                    }
                    break;
                case 0xa4:
                case 0xa5:
                    if (ati28800->rom_paged && (old != val))
                        ati28800_rom_window_recalc(ati28800);
                    break;
                case 0xb3:
                    ati_eeprom_write(&ati28800->eeprom, val & 8, val & 2, val & 1);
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
                    if ((old ^ val) & 2)
                        svga_recalctimings(svga);
                    break;

                default:
                    break;
            }
            break;

        case 0x3C6:
        case 0x3C7:
        case 0x3C8:
        case 0x3C9:
            if ((ati28800->type == VGAWONDERXL) || (ati28800->type == VGAWONDERXLPLUS))
                sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
            else if (ati28800->type == VGAWONDERXL24) /* RS2 is bit 2 of ATI register B3 */
                bt481_ramdac_out(addr, !!(ati28800->regs[0xb3] & 0x04), val, svga->ramdac, svga);
            else
                svga_out(addr, val, svga);
            return;

        case 0x3D4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3D5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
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

/* On the VGA core (vid_vga_core.c). The extended registers are from VGADOC's
   ATI.TXT, checked against the BIOSes' mode tables. */

static double
ati28800_core_clock(svga_t *svga, int sel)
{
    const ati28800_t *ati28800 = (ati28800_t *) svga->priv;

    sel |= ((ati28800->regs[0xbe] & 0x10) >> 2) | ((ati28800->regs[0xb9] & 0x02) << 2);
    return svga->getclock(sel, svga->clock_gen) / (double) ((ati28800->regs[0xb8] >> 6) + 1);
}

static void
ati28800_core_timing(svga_t *svga)
{
    const ati28800_t *ati28800 = (ati28800_t *) svga->priv;
    vgacore_t        *c        = (vgacore_t *) svga->vgacore;
    const uint8_t    *r        = ati28800->regs;
    int               gfx      = svga->gdcreg[0x06] & 0x01;
    int               packed   = gfx && (r[0xb0] & 0x20);

    /* Bit 16 of the start address is in B0h, bit 17 in A3h (the old core has
       them the other way round). */
    c->ext.start_hi  = ((uint32_t) (r[0xb0] & 0x40) << 10) | ((uint32_t) (r[0xa3] & 0x10) << 13);
    c->ext.cursor_hi = ((uint32_t) (r[0xb0] & 0x04) << 14) | ((uint32_t) (r[0xa3] & 0x08) << 14);
    if (r[0xb0] & 0x01)
        c->skew++;

    /* 28800-6: the horizontal registers' ninth bits. */
    if ((ati28800->id == 6) && (r[0xad] & 0x08)) {
        if (r[0xad] & 0x01)
            c->htotal += 0x100;
        if (r[0xad] & 0x02)
            c->hblank_start += 0x100;
        if (r[0xad] & 0x04)
            c->hsync_start += 0x100;
    }

    /* Without B6h bit 0 the display wraps at 256 KB, 512 KB packed. */
    if (!(r[0xb6] & 0x01))
        c->ext.ma_mask = packed ? 0x1ffff : 0xffff;

    if (gfx && (r[0xb6] & 0x10)) {
        /* 16 dots a character clock, CR13 in units of 4 addresses; packed
           pixels with the 256-colour memory, else planar. */
        c->ext.hmul    = 2;
        c->ext.row_mul = 4;
        c->ext.pix4p   = packed;
    } else if (gfx && (r[0xb6] & 0x08)) {
        c->ext.hmul = 2;
        c->ext.pix2 = 1;
    } else if (packed) {
        /* 8 bytes a character clock, CR13 and the start address in units of 8. */
        c->ext.pix8        = 1;
        c->ext.start_shift = 1;
        c->ext.row_mul     = 4;
        if (svga->bpp > 8) {
            c->ext.hicolor = svga->bpp;
            if (svga->bpp == 24) {
                c->ext.dot_skip    = 3;
                c->ext.hicolor_rgb = (ati28800->type == VGAWONDERXL24) && bt481_ramdac_red_first(svga->ramdac);
            }
        }
    } else if (gfx && (r[0xb3] & 0x40)) {
        /* Planar, 16 dots a character clock, CR13 in units of 4 addresses. */
        c->ext.hmul    = 2;
        c->ext.row_mul = 4;
    }

    c->ext.ilace = !!(r[0xbe] & 0x02);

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

    /* The Korean cards' text. */
    c->line_render = (!gfx && ati28800->ksc5601_mode_enabled) ? vgacore_ksc5601_line : NULL;
}

static void
ati28800_core_banks(ati28800_t *ati28800)
{
    svga_t *svga = &ati28800->svga;
    uint8_t b2   = ati28800->regs[0xb2];

    svga->write_bank = svga->read_bank = (uint32_t) ((b2 >> 1) & 0x0f) << 16;
    if (ati28800->regs[0xbe] & 0x08)
        svga->read_bank = (uint32_t) (((b2 & 0x01) << 3) | (b2 >> 5)) << 16;
}

/* The bits of a CRTC register that B4h and B9h protect from writing. */
static uint8_t
ati28800_core_crtc_lock(const uint8_t *r, int idx)
{
    uint8_t lock = 0;

    if ((r[0xb4] & 0x40) && (idx <= 7))
        lock |= (idx == 7) ? 0xef : 0xff;
    if (r[0xb4] & 0x20)
        lock |= (idx == 0x08) ? 0x7f : ((idx == 0x14) ? 0x1f : 0);
    if ((r[0xb4] & 0x10) && ((idx == 0x0a) || (idx == 0x0b)))
        lock |= 0xff;
    if (r[0xb4] & 0x08) {
        switch (idx) {
            case 0x06:
            case 0x10:
            case 0x12:
            case 0x15:
            case 0x16:
                lock |= 0xff;
                break;
            case 0x07:
                lock |= 0xef;
                break;
            case 0x09:
                lock |= 0x20;
                break;
            case 0x11:
                lock |= 0x0f;
                break;
            default:
                break;
        }
    }
    if ((r[0xb4] & 0x04) && (idx == 0x09))
        lock |= 0x9f;
    if ((r[0xb9] & 0x80) && (idx == 0x18))
        lock |= 0xff;
    return lock;
}

static void
ati28800_core_out(uint16_t addr, uint8_t val, void *priv)
{
    ati28800_t    *ati28800 = (ati28800_t *) priv;
    svga_t        *svga     = &ati28800->svga;
    const uint8_t *r        = ati28800->regs;
    uint8_t        old;
    uint8_t        lock;
    int            idx;

    switch (addr) {
        case 0x1ce:
            ati28800->index = val;
            return;
        case 0x1cf:
            old = ati28800->regs[ati28800->index];
            if (ati28800->index == 0xb3)
                ati_eeprom_write(&ati28800->eeprom, val & 8, val & 2, val & 1);
            if (old == val)
                return;
            vgacore_catch_up(svga);
            ati28800->regs[ati28800->index] = val;
            switch (ati28800->index) {
                case 0xa4:
                case 0xa5:
                    if (ati28800->rom_paged)
                        ati28800_rom_window_recalc(ati28800);
                    break;
                case 0xb2:
                    ati28800_core_banks(ati28800);
                    break;
                case 0xbe:
                    ati28800_core_banks(ati28800);
                    svga_recalctimings(svga);
                    break;
                case 0xb3:
                    if ((old ^ val) & 0x40)
                        svga_recalctimings(svga);
                    break;
                case 0xa3:
                case 0xad:
                case 0xb0:
                case 0xb1:
                case 0xb6:
                case 0xb8:
                case 0xb9:
                case 0xbf:
                    svga_recalctimings(svga);
                    break;
                default:
                    break;
            }
            return;

        case 0x3c0:
        case 0x3c1:
            /* B8h bits 0 and 1 protect the palette and the overscan colour. */
            idx = svga->attraddr & 0x1f;
            if (svga->attrff && (((r[0xb8] & 0x01) && (idx < 0x10)) || ((r[0xb8] & 0x02) && (idx == 0x11))))
                val = svga->attrregs[idx];
            break;

        case 0x3c2:
            if (r[0xb8] & 0x08)
                return;
            break;

        case 0x3c6 ... 0x3c9:
            if ((ati28800->type == VGAWONDERXL) || (ati28800->type == VGAWONDERXLPLUS))
                sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
            else if (ati28800->type == VGAWONDERXL24) /* RS2 is bit 2 of ATI register B3 */
                bt481_ramdac_out(addr, !!(r[0xb3] & 0x04), val, svga->ramdac, svga);
            else
                break;
            return;

        case 0x3b5:
        case 0x3d5:
            idx  = svga->crtcreg & 0x1f;
            lock = ati28800_core_crtc_lock(r, idx);
            if (lock)
                val = (svga->crtc[idx] & lock) | (val & ~lock);
            /* B4h bit 7: CR11's write protection does not count. */
            if ((r[0xb4] & 0x80) && (svga->crtc[0x11] & 0x80) && (idx <= 7)) {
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
ati28800_core_in(uint16_t addr, void *priv)
{
    ati28800_t *ati28800 = (ati28800_t *) priv;
    int         vc;

    if ((addr == 0x01cf) && (ati28800->id >= 5) && ((ati28800->index & 0xfe) == 0xa8)) {
        /* The line counter: A8h is its low byte from the 28800-6 on, A9h
           before (VGADOC). */
        vgacore_beam(&ati28800->svga, NULL, &vc);
        return (((ati28800->index & 1) != 0) == (ati28800->id == 5)) ? (vc & 0xff) : ((vc >> 8) & 3);
    }
    if (((addr & 0xfffe) == 0x01ce) || ((addr >= 0x3c6) && (addr <= 0x3c9) && ati28800->svga.ramdac))
        return ati28800_in(addr, priv);
    return vgacore_in(addr, &ati28800->svga);
}

/* Run the card on the VGA core. Call once its svga_t is set up. */
static void
ati28800_core_init(ati28800_t *ati28800)
{
    vgacore_t *c;

    vgacore_init(&ati28800->svga, VGACORE_PACKED_C4);
    c              = (vgacore_t *) ati28800->svga.vgacore;
    c->clock_hz    = ati28800_core_clock;
    c->timing_hook = ati28800_core_timing;
    svga_recalctimings(&ati28800->svga);
}

static void
ati28800k_out(uint16_t addr, uint8_t val, void *priv)
{
    ati28800_t *ati28800 = (ati28800_t *) priv;
    svga_t     *svga     = &ati28800->svga;
    uint16_t    oldaddr  = addr;

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x1CF:
            if (ati28800->index == 0xBF && ((ati28800->regs[0xBF] ^ val) & 0x20)) {
                ati28800->ksc5601_mode_enabled = val & 0x20;
                svga_recalctimings(svga);
            }
            if (ati28800->core)
                ati28800_core_out(oldaddr, val, priv);
            else
                ati28800_out(oldaddr, val, priv);
            break;
        case 0x3DD:
            ati28800->port_03dd_val = val;
            if (val == 1)
                ati28800->get_korean_font_enabled = 0;
            if (ati28800->in_get_korean_font_kind_set) {
                ati28800->get_korean_font_kind        = (val << 8) | (ati28800->get_korean_font_kind & 0xFF);
                ati28800->get_korean_font_enabled     = 1;
                ati28800->get_korean_font_index       = 0;
                ati28800->in_get_korean_font_kind_set = 0;
            }
            break;
        case 0x3DE:
            ati28800->in_get_korean_font_kind_set = 0;
            if (ati28800->get_korean_font_enabled) {
                if ((ati28800->get_korean_font_base & 0x7F) > 0x20 && (ati28800->get_korean_font_base & 0x7F) < 0x7F) {
                    fontdatksc5601_user[(ati28800->get_korean_font_kind & 4) * 24 + (ati28800->get_korean_font_base & 0x7F) - 0x20].chr[ati28800->get_korean_font_index] = val;
                }
                ati28800->get_korean_font_index++;
                ati28800->get_korean_font_index &= 0x1F;
            } else {
                switch (ati28800->port_03dd_val) {
                    case 0x10:
                        ati28800->get_korean_font_base = ((val & 0x7F) << 7) | (ati28800->get_korean_font_base & 0x7F);
                        break;
                    case 8:
                        ati28800->get_korean_font_base = (ati28800->get_korean_font_base & 0x3F80) | (val & 0x7F);
                        break;
                    case 1:
                        ati28800->get_korean_font_kind = (ati28800->get_korean_font_kind & 0xFF00) | val;
                        if (val & 2)
                            ati28800->in_get_korean_font_kind_set = 1;
                        break;

                    default:
                        break;
                }
                break;
            }
            break;
        default:
            if (ati28800->core)
                ati28800_core_out(oldaddr, val, priv);
            else
                ati28800_out(oldaddr, val, priv);
            break;
    }
}

static uint8_t
ati28800_in(uint16_t addr, void *priv)
{
    ati28800_t *ati28800 = (ati28800_t *) priv;
    svga_t     *svga     = &ati28800->svga;
    uint8_t     temp;

    if (addr != 0x3da)
        ati28800_log("ati28800_in : %04X ", addr);

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x1ce:
            temp = ati28800->index;
            break;
        case 0x1cf:
            switch (ati28800->index) {
                case 0xaa:
                    temp = ati28800->id;
                    break;
                case 0xb0:
                    temp = ati28800->regs[0xb0] | 0x80;
                    if (ati28800->memory == 1024) {
                        temp &= ~0x10;
                        temp |= 0x08;
                    } else if (ati28800->memory == 512) {
                        temp |= 0x10;
                        temp &= ~0x08;
                    } else {
                        temp &= ~0x18;
                    }
                    break;
                case 0xb7:
                    temp = ati28800->regs[0xb7] & ~8;
                    if (ati_eeprom_read(&ati28800->eeprom))
                        temp |= 8;
                    break;

                default:
                    temp = ati28800->regs[ati28800->index];
                    break;
            }
            break;

        case 0x3c2:
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x50)
                temp = 0;
            else
                temp = 0x10;
            break;

        case 0x3C6:
        case 0x3C7:
        case 0x3C8:
        case 0x3C9:
            if ((ati28800->type == VGAWONDERXL) || (ati28800->type == VGAWONDERXLPLUS))
                return sc1148x_ramdac_in(addr, 0, svga->ramdac, svga);
            if (ati28800->type == VGAWONDERXL24)
                return bt481_ramdac_in(addr, !!(ati28800->regs[0xb3] & 0x04), svga->ramdac, svga);

            return svga_in(addr, svga);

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
    if (addr != 0x3da)
        ati28800_log("%02X\n", temp);
    return temp;
}

static uint8_t
ati28800k_in(uint16_t addr, void *priv)
{
    ati28800_t   *ati28800 = (ati28800_t *) priv;
    const svga_t *svga     = &ati28800->svga;
    uint16_t      oldaddr  = addr;
    uint8_t       temp     = 0xFF;

    if (addr != 0x3da)
        ati28800_log("ati28800k_in : %04X ", addr);

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3DE:
            if (ati28800->get_korean_font_enabled) {
                switch (ati28800->get_korean_font_kind >> 8) {
                    case 4: /* ROM font */
                        temp = fontdatksc5601[ati28800->get_korean_font_base].chr[ati28800->get_korean_font_index++];
                        break;
                    case 2: /* User defined font */
                        if ((ati28800->get_korean_font_base & 0x7F) > 0x20 && (ati28800->get_korean_font_base & 0x7F) < 0x7F) {
                            temp = fontdatksc5601_user[(ati28800->get_korean_font_kind & 4) * 24 + (ati28800->get_korean_font_base & 0x7F) - 0x20].chr[ati28800->get_korean_font_index];
                        } else
                            temp = 0xFF;
                        ati28800->get_korean_font_index++;
                        break;
                    default:
                        break;
                }
                ati28800->get_korean_font_index &= 0x1F;
            }
            break;
        default:
            temp = ati28800->core ? ati28800_core_in(oldaddr, priv) : ati28800_in(oldaddr, priv);
            break;
    }
    if (addr != 0x3da)
        ati28800_log("%02X\n", temp);
    return temp;
}

static void
ati28800_recalctimings(svga_t *svga)
{
    ati28800_t       *ati28800 = (ati28800_t *) svga->priv;
    int               clock_sel = 0x00;

    svga->hoverride = 1;

    if (ati28800->id == 6) {
        if (ati28800->regs[0xad] & 0x01)
            svga->htotal += 0x100;
    }
    if (svga->miscout & 0x04)
        clock_sel |= 0x01;
    if (svga->miscout & 0x08)
        clock_sel |= 0x02;
    if (ati28800->regs[0xbe] & 0x10)
        clock_sel |= 0x04;
    if (ati28800->regs[0xb9] & 0x02)
        clock_sel |= 0x08;

    svga->interlace = !!(ati28800->regs[0xbe] & 0x02);
    if (svga->interlace) {
        svga->dispend >>= 1;
        /* svga->split already has the +1 of the line compare */
        svga->split = ((svga->split - 1) >> 1) + 1;
    }

    /* Start address bit 16 is in B0h bit 6, bit 17 in A3h bit 4. */
    if (ati28800->regs[0xb0] & 0x40)
        svga->memaddr_latch |= 0x10000;

    if (ati28800->regs[0xa3] & 0x10)
        svga->memaddr_latch |= 0x20000;

    if ((ati28800->regs[0xb6] & 0x18) >= 0x10) {
        svga->hdisp <<= 1;
        svga->htotal <<= 1;
        svga->rowoffset <<= 1;
        svga->dots_per_clock <<= 1;
    }

    if (ati28800->regs[0xb0] & 0x20) {
        if ((ati28800->regs[0xb6] & 0x18) >= 0x10)
            svga->packed_4bpp = 1;
        else
            svga->packed_4bpp = 0;
    } else
        svga->packed_4bpp = 0;

    if ((ati28800->regs[0xb6] & 0x18) == 8) {
        svga->hdisp <<= 1;
        svga->htotal <<= 1;
        svga->dots_per_clock <<= 1;
        svga->ati_4color = 1;
    } else
        svga->ati_4color = 0;

    if (!svga->scrblank && svga->attr_palette_enable) {
        svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock(clock_sel, svga->clock_gen);

        ati28800_log("ClockSel=%02x, htotal bit8=%02x.\n", clock_sel, ati28800->regs[0xad] & 0x01);
        switch ((ati28800->regs[0xb8] >> 6) & 0x03) {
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
            ati28800_log("SEQREG1 bit 3=%x. gdcreg5 bits 5-6=%02x, 4bit pel=%02x, "
                         "planar 16color=%02x, apa mode=%02x, attregs10 bit 7=%02x.\n",
                         svga->seqregs[1] & 8, svga->gdcreg[5] & 0x60,
                         ati28800->regs[0xb3] & 0x40, ati28800->regs[0xac] & 0x40,
                         ati28800->regs[0xb6] & 0x18, ati28800->svga.attrregs[0x10] & 0x80);
            if ((svga->gdcreg[5] & 0x40) || (svga->attrregs[0x10] & 0x40) || (ati28800->regs[0xb0] & 0x20)) {
                switch (svga->bpp) {
                    case 8:
                        svga->map8 = svga->pallook;
                        if (svga->lowres)
                            svga->render = svga_render_8bpp_lowres;
                        else {
                            svga->render = svga_render_8bpp_highres;
                            if (!svga->packed_4bpp) {
                                svga->memaddr_latch <<= 1;
                                svga->rowoffset <<= 1;
                            }
                        }
                        break;
                    case 15:
                        if (svga->lowres)
                            svga->render = svga_render_15bpp_lowres;
                        else {
                            svga->render = svga_render_15bpp_highres;
                            svga->hdisp >>= 1;
                            svga->dots_per_clock >>= 1;
                            svga->rowoffset <<= 1;
                            svga->memaddr_latch <<= 1;
                        }
                        break;
                    case 16:
                        if (svga->lowres)
                            svga->render = svga_render_16bpp_lowres;
                        else {
                            svga->render = svga_render_16bpp_highres;
                            svga->hdisp >>= 1;
                            svga->dots_per_clock >>= 1;
                            svga->rowoffset <<= 1;
                            svga->memaddr_latch <<= 1;
                        }
                        break;
                    case 24:
                        if (svga->lowres)
                            svga->render = svga_render_24bpp_lowres;
                        else {
                            svga->render = svga_render_24bpp_highres;
                            svga->hdisp /= 3;
                            svga->dots_per_clock /= 3;
                            svga->rowoffset <<= 1;
                            svga->memaddr_latch <<= 1;
                        }
                        break;
                    default:
                        break;
                }
            } else
                svga->hoverride = !!(ati28800->regs[0xb6] & 0x18);
        } else
            svga->hoverride = 0;
    }

    if (ati28800->type == VGAWONDERXL24)
        bt481_recalctimings(svga->ramdac, svga);
}

static void
ati28800k_recalctimings(svga_t *svga)
{
    const ati28800_t *ati28800 = (ati28800_t *) svga->priv;

    ati28800_recalctimings(svga);

    if (svga->render == svga_render_text_80 && ati28800->ksc5601_mode_enabled)
        svga->render = svga_render_text_80_ksc5601;
}

void *
ati28800k_init(const device_t *info)
{
    ati28800_t *ati28800 = (ati28800_t *) calloc(1, sizeof(ati28800_t));

    ati28800->type_korean = info->local;
    ati28800->core        = !vgacore_legacy_forced();

    if (ati28800->type_korean == 0) {
        ati28800->memory = device_get_config_int("memory");
        video_inform_card(&ati28800->svga.timing, &timing_ati28800, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    } else {
        ati28800->memory = 512;
        video_inform_card(&ati28800->svga.timing, &timing_ati28800_spc, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    }

    ati28800->port_03dd_val               = 0;
    ati28800->get_korean_font_base        = 0;
    ati28800->get_korean_font_index       = 0;
    ati28800->get_korean_font_enabled     = 0;
    ati28800->get_korean_font_kind        = 0;
    ati28800->in_get_korean_font_kind_set = 0;
    ati28800->ksc5601_mode_enabled        = 0;

    switch (ati28800->type_korean) {
        default:
        case 0:
            rom_init(&ati28800->bios_rom, BIOS_ATIKOR_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            video_load_font(FONT_ATIKOR_PATH, FONT_FORMAT_KSC6501, LOAD_FONT_NO_OFFSET);
            break;
        case 1:
            rom_init_interleaved(&ati28800->bios_rom, BIOS_ATIKOR_4620P_PATH_L, BIOS_ATIKOR_4620P_PATH_H, 0xc0000,
                                 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            video_load_font(FONT_ATIKOR_4620P_PATH, FONT_FORMAT_KSC6501, LOAD_FONT_NO_OFFSET);
            break;
        case 2:
            rom_init(&ati28800->bios_rom, BIOS_ATIKOR_6033P_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            video_load_font(FONT_ATIKOR_6033P_PATH, FONT_FORMAT_KSC6501,LOAD_FONT_NO_OFFSET);
            break;
    }

    svga_init(info, &ati28800->svga, ati28800, ati28800->memory << 10, /*Memory size, default 512KB*/
              ati28800->core ? NULL : ati28800k_recalctimings,
              ati28800k_in, ati28800k_out,
              NULL,
              NULL);
    ati28800->svga.clock_gen = device_add(&ati18811_1_mach32_device);
    ati28800->svga.getclock  = ics2494_getclock;

    io_sethandler(0x01ce, 0x0002, ati28800k_in, NULL, NULL, ati28800k_out, NULL, NULL, ati28800);
    io_sethandler(0x03a0, 0x0040, ati28800k_in, NULL, NULL, ati28800k_out, NULL, NULL, ati28800);

    ati28800->svga.miscout                   = 1;
    ati28800->svga.bpp                       = 8;
    ati28800->svga.packed_chain4             = 1;
    ati28800->svga.ksc5601_sbyte_mask        = 0;
    ati28800->svga.ksc5601_udc_area_msb[0]   = 0xC9;
    ati28800->svga.ksc5601_udc_area_msb[1]   = 0xFE;
    ati28800->svga.ksc5601_swap_mode         = 0;
    ati28800->svga.ksc5601_english_font_type = 0;

    ati_eeprom_load(&ati28800->eeprom, "atikorvga.nvr", 0);

    if (ati28800->core)
        ati28800_core_init(ati28800);

    return ati28800;
}

static void *
ati28800_init(const device_t *info)
{
    ati28800_t *ati28800;
    ati28800 = calloc(1, sizeof(ati28800_t));
    ati28800->core = !vgacore_legacy_forced();

    video_inform_card(&ati28800->svga.timing, &timing_ati28800, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    ati28800->type      = (info->local == USE_CONFIG_BIOS) ?
                          (int) device_get_bios_local(info, device_get_config_bios("bios")) :
                          (int) info->local;

    const uint64_t bios_flags = (info->local == USE_CONFIG_BIOS) ?
                                device_get_bios_flags(info, device_get_config_bios("bios")) :
                                0x0000000000000000ULL;

    int vram = device_get_config_int("memory");

    video_clamp_vram(bios_flags, &vram);

    ati28800->memory = vram;

    switch (ati28800->type) {
        case VGAWONDERXL:
            ati28800->id = 5;
            rom_init(&ati28800->bios_rom,
                     BIOS_VGAXL_ROM_PATH,
                     0xc0000, 0x10000, 0xffff,
                     0, MEM_MAPPING_EXTERNAL);
            ati28800_rom_paging_init(ati28800);
            ati28800->svga.ramdac = device_add(&sc11486_ramdac_device);
            break;

        case VGAWONDERXLPLUS:
            ati28800->id = 6;
            rom_init(&ati28800->bios_rom,
                     BIOS_VGAXL_PLUS_ROM_PATH,
                     0xc0000, 0x8000, 0x7fff,
                     0, MEM_MAPPING_EXTERNAL);
            ati28800->svga.ramdac = device_add(&sc11483_ramdac_device);
            ati28800->memory = 1024;
            break;

        case VGAWONDERXL24:
            ati28800->id = 6;
            rom_init_interleaved(&ati28800->bios_rom,
                                 BIOS_XL24_EVEN_PATH,
                                 BIOS_XL24_ODD_PATH,
                                 0xc0000, 0x10000, 0xffff,
                                 0, MEM_MAPPING_EXTERNAL);
            ati28800_rom_paging_init(ati28800);
            ati28800->svga.ramdac = device_add(&bt481_ramdac_device);
            break;

        default:
            ati28800->id = 5;
            rom_init(&ati28800->bios_rom,
                     BIOS_ROM_PATH,
                     0xc0000, 0x8000, 0x7fff,
                     0, MEM_MAPPING_EXTERNAL);
            break;
    }

    svga_init(info, &ati28800->svga, ati28800, ati28800->memory << 10, /*default: 512kb*/
              ati28800->core ? NULL : ati28800_recalctimings,
              ati28800->core ? ati28800_core_in : ati28800_in,
              ati28800->core ? ati28800_core_out : ati28800_out,
              NULL,
              NULL);
    ati28800->svga.clock_gen = device_add(&ati18811_0_28800_device);
    ati28800->svga.getclock  = ics2494_getclock;

    io_sethandler(0x01ce, 2,
                  ati28800->core ? ati28800_core_in : ati28800_in, NULL, NULL,
                  ati28800->core ? ati28800_core_out : ati28800_out, NULL, NULL, ati28800);
    io_sethandler(0x03a0, 64,
                  ati28800->core ? ati28800_core_in : ati28800_in, NULL, NULL,
                  ati28800->core ? ati28800_core_out : ati28800_out, NULL, NULL, ati28800);

    ati28800->svga.miscout       = 1;
    ati28800->svga.bpp           = 8;
    ati28800->svga.packed_chain4 = 1;

    switch (ati28800->type) {
        case VGAWONDERXL:
            ati_eeprom_load(&ati28800->eeprom, "ati28800xl.nvr", 0);
            break;

        case VGAWONDERXLPLUS:
            ati_eeprom_load(&ati28800->eeprom, "ati28800_wonder1024d_xl_plus.nvr", 0);
            break;

        case VGAWONDERXL24:
            ati_eeprom_load(&ati28800->eeprom, "ati28800xl24.nvr", 0);
            break;

        default:
            ati_eeprom_load(&ati28800->eeprom, "ati28800.nvr", 0);
            break;
    }

    if (ati28800->core)
        ati28800_core_init(ati28800);

    return ati28800;
}

static int
ati28800k_available(void)
{
    return (rom_present(BIOS_ATIKOR_PATH) && rom_present(FONT_ATIKOR_PATH));
}

static int
ati28800_wonder1024d_xl_plus_available(void)
{
    return (rom_present(BIOS_VGAXL_PLUS_ROM_PATH));
}

static int
ati28800_wonderxl24_available(void)
{
    return (rom_present(BIOS_XL24_EVEN_PATH) && rom_present(BIOS_XL24_ODD_PATH));
}

static void
ati28800_close(void *priv)
{
    ati28800_t *ati28800 = (ati28800_t *) priv;

    vgacore_close(&ati28800->svga);
    svga_close(&ati28800->svga);

    free(ati28800);
}

static void
ati28800_speed_changed(void *priv)
{
    ati28800_t *ati28800 = (ati28800_t *) priv;

    svga_recalctimings(&ati28800->svga);
}

static void
ati28800_force_redraw(void *priv)
{
    ati28800_t *ati28800 = (ati28800_t *) priv;

    vgacore_invalidate(&ati28800->svga);
    ati28800->svga.fullchange = ati28800->svga.monitor->mon_changeframecount;
}

// clang-format off
static const device_config_t ati28800_5_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "ati28800",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "ATI VGA Charger",
                .internal_name = "ati28800",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH, "" }
            },
            {
                .name          = "ATI VGA Wonder XL",
                .internal_name = "compaq_ati28800",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = VGAWONDERXL,
                .size          = 65536,
                .flags         = 0,
                .files         = { BIOS_VGAXL_ROM_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t ati28800_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t ati28800_wonderxl_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t ati28800_5_device = {
    .name          = "ATI 28800-5",
    .internal_name = "ati28800_5",
    .flags         = DEVICE_ISA,
    .local         = USE_CONFIG_BIOS,
    .init          = ati28800_init,
    .close         = ati28800_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = ati28800_speed_changed,
    .force_redraw  = ati28800_force_redraw,
    .config        = ati28800_5_config
};

const device_t ati28800k_device = {
    .name          = "ATI Korean VGA",
    .internal_name = "ati28800k",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ati28800k_init,
    .close         = ati28800_close,
    .reset         = NULL,
    .available     = ati28800k_available,
    .speed_changed = ati28800_speed_changed,
    .force_redraw  = ati28800_force_redraw,
    .config        = ati28800_config
};

const device_t ati28800k_spc4620p_device = {
    .name          = "ATI Korean VGA On-Board (Samsung SPC-4620P)",
    .internal_name = "ati28800k_spc4620p",
    .flags         = DEVICE_ISA,
    .local         = 1,
    .init          = ati28800k_init,
    .close         = ati28800_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = ati28800_speed_changed,
    .force_redraw  = ati28800_force_redraw,
    .machine       = "Samsung SPC-4620P",
    .config        = NULL
};

const device_t ati28800k_spc6033p_device = {
    .name          = "ATI Korean VGA On-Board (Samsung SPC-6033P)",
    .internal_name = "ati28800k_spc6033p",
    .flags         = DEVICE_ISA,
    .local         = 2,
    .init          = ati28800k_init,
    .close         = ati28800_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = ati28800_speed_changed,
    .force_redraw  = ati28800_force_redraw,
    .machine       = "Samsung SPC-6033P",
    .config        = NULL
};

const device_t ati28800_wonder1024d_xl_plus_device = {
    .name          = "ATI 28800-6 (VGA Wonder 1024D XL Plus)",
    .internal_name = "ati28800_wonder1024d_xl_plus",
    .flags         = DEVICE_ISA,
    .local         = VGAWONDERXLPLUS,
    .init          = ati28800_init,
    .close         = ati28800_close,
    .reset         = NULL,
    .available     = ati28800_wonder1024d_xl_plus_available,
    .speed_changed = ati28800_speed_changed,
    .force_redraw  = ati28800_force_redraw,
    .alias         = "ATI VGA Wonder 1024D XL Plus",
    .config        = NULL
};

const device_t ati28800_wonderxl24_device = {
    .name          = "ATI 28800-6 (VGA Wonder XL24)",
    .internal_name = "ati28800w",
    .flags         = DEVICE_ISA,
    .local         = VGAWONDERXL24,
    .init          = ati28800_init,
    .close         = ati28800_close,
    .reset         = NULL,
    .available     = ati28800_wonderxl24_available,
    .speed_changed = ati28800_speed_changed,
    .force_redraw  = ati28800_force_redraw,
    .config        = ati28800_wonderxl_config
};
