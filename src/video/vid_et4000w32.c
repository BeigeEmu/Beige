/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          ET4000/W32 series emulation.
 *
 * Known bugs: Accelerator doesn't work in planar modes
 *
 *
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/plat.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/pic.h>

#define BIOS_ROM_PATH_W32_MACHSPEED_VGA_GUI_2400S   "roms/video/et4000w32/ET4000W32VLB_bios_MX27C512.BIN"
#define BIOS_ROM_PATH_W32I_REVB_AXIS_MICRODEVICE    "roms/video/et4000w32/ET4KW32I.VBI"
#define BIOS_ROM_PATH_W32I_REVB_HERCULES_DYNAMITE_VLB_PRO "roms/video/et4000w32/Hercules Dynamite VL Pro v8.00 c 1993 Hercules.bin"
#define BIOS_ROM_PATH_W32P_REVB_STB                 "roms/video/et4000w32/STB Systems Lightspeed Rev. B (Tseng Labs ET4000-W32p VLB, STG1702J).bin"
#define BIOS_ROM_PATH_W32P_REVB_VIDEOMAGIC          "roms/video/et4000w32/VideoMagic-BioS-HXIRTW32PWSRL.BIN"
#define BIOS_ROM_PATH_W32P_REVC_CARDEX              "roms/video/et4000w32/et4000w32pcardex.BIN"
#define BIOS_ROM_PATH_W32P_REVD                     "roms/video/et4000w32/ET4K_W32.BIN"
#define BIOS_ROM_PATH_W32P_REVD_CARDEX              "roms/video/et4000w32/cardex.vbi"
#define BIOS_ROM_PATH_W32P_REVD_DIAMOND             "roms/video/et4000w32/et4000w32.bin"

#define ACL_WRST                               1
#define ACL_RDST                               2
#define ACL_XYST                               4
#define ACL_SSO                                8

typedef enum {
    ET4000W32 = 0,
    ET4000W32I_REVB = 3,
    ET4000W32P_REVB = 5,
    ET4000W32P_REVC = 7,
    ET4000W32P_REVD = 6
} et4000w32_chip_type;

enum {
    MACHSPEED_VGA_GUI_2400S   = 0,
    AXIS_MICRODEVICE_ET4W32_5,
    HERCULES_DYNAMITE_PRO_VLB,
    STB_LIGHTSPEED,
    VIDEOMAGIC_ETW32PVS,
    CARDEX_REVC,
    GENERIC_REVD,
    CARDEX_REVD,
    DIAMOND_STEALTH_32,
    USE_CONFIG_BIOS           = 0xff
};

typedef enum {
    BUILT_IN = 0,
    ATT49X,
    STG170X,
    ET4K_SDAC
} et4000w32_ramdac_type;

typedef struct et4000w32p_t {
    mem_mapping_t linear_mapping;
    mem_mapping_t mmu_mapping;

    rom_t bios_rom;

    svga_t svga;

    uint8_t banking, banking2, adjust_cursor, rev, pci_slot, irq_state;
    uint8_t adjust_cursor_x;

    uint8_t regs[256], pci_regs[256];

    int index, vlb, pci, interleaved,
        bank;

    int onboard_vid;
    int vram_size;

    int     core;                  /* on the VGA core (vid_vga_core.c) */
    uint8_t key, reg_3bf, reg_3d8; /* ... the key to the extended registers */

    uint32_t linearbase;
    uint32_t vram_mask;

    int card_type;
    et4000w32_chip_type chip_type;
    et4000w32_ramdac_type ramdac_type;

    /* Accelerator */
    struct {
        struct {
            uint8_t vbus, pixel_depth, xy_dir, pattern_wrap,
                source_wrap, ctrl_routing, ctrl_reload, rop_fg,
                rop_bg;

            uint16_t pattern_off, source_off, dest_off, mix_off,
                count_x, count_y, pos_x, pos_y,
                error, dmin, dmaj;

            uint32_t pattern_addr, source_addr, dest_addr, mix_addr;
        } queued, internal;

        uint8_t  suspend_terminate, osr;
        uint8_t  sync, int_mask, int_status;
        uint8_t  status;
        uint16_t x_count, y_count;
        uint16_t cpu_x_cnt, cpu_x_cnt_back, cpu_y_cnt;

        int pattern_x, source_x, pattern_x_back, source_x_back,
            pattern_y, source_y, cpu_dat_pos, pix_pos,
            cpu_input_num, fifo_queue;
        int mmu_start;

        uint32_t pattern_addr, source_addr, dest_addr, mix_addr,
            pattern_back, source_back, dest_back, mix_back,
            cpu_input;

        uint64_t cpu_dat;
    } acl;

    struct {
        uint32_t base[3];
        uint8_t  ctrl;
    } mmu;

    volatile int busy;
} et4000w32p_t;

static int et4000w32_vbus[4] = { 1, 2, 4, 4 };

/* Horizontal wrap 0 is documented as reserved, but at least on the W32 it
   works like 1. */
static int et4000w32_max_x[8]  = { 1, 1, 4, 8, 0x10, 0x20, 0x40, 0x70000000 };
static int et4000w32_wrap_x[8] = { 1, 1, 3, 7, 0x0f, 0x1f, 0x3f, ~0 };
static int et4000w32_wrap_y[8] = { 1, 2, 4, 8, ~0, ~0, ~0, ~0 };

static video_timings_t timing_et4000w32_vlb = { .type = VIDEO_BUS, .write_b = 4, .write_w = 4, .write_l = 4, .read_b = 10, .read_w = 10, .read_l = 10 };
static video_timings_t timing_et4000w32_pci = { .type = VIDEO_PCI, .write_b = 4, .write_w = 4, .write_l = 4, .read_b = 10, .read_w = 10, .read_l = 10 };
static video_timings_t timing_et4000w32_isa = { .type = VIDEO_ISA, .write_b = 4, .write_w = 4, .write_l = 4, .read_b = 10, .read_w = 10, .read_l = 10 };

static void    et4000w32p_recalcmapping(et4000w32p_t *et4000);

static uint8_t et4000w32p_mmu_read(uint32_t addr, void *priv);
static void    et4000w32p_mmu_write(uint32_t addr, uint8_t val, void *priv);

static void    et4000w32_blit_start(et4000w32p_t *et4000);
static void    et4000w32p_blit_start(et4000w32p_t *et4000);
static void    et4000w32_blit(int count, int cpu_input, uint32_t src_dat, uint32_t mix_dat, et4000w32p_t *et4000);
static void    et4000w32p_blit(int count, uint32_t mix, uint32_t sdat, int cpu_input, et4000w32p_t *et4000);
static void    et4000w32p_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t et4000w32p_in(uint16_t addr, void *priv);

static void et4000w32_core_irq(et4000w32p_t *et4000);
static void et4000w32_core_mapping(et4000w32p_t *et4000);

static void
et4000w32p_vert_int_update(svga_t *svga)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) svga->priv;

    if (svga_vert_int_active(svga))
        pci_set_irq(et4000->pci_slot, PCI_INTA, &et4000->irq_state);
    else
        pci_clear_irq(et4000->pci_slot, PCI_INTA, &et4000->irq_state);
}

#ifdef ENABLE_ET4000W32_LOG
int et4000w32_do_log = ENABLE_ET4000W32_LOG;

static void
et4000w32_log(const char *fmt, ...)
{
    va_list ap;

    if (et4000w32_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define et4000w32_log(fmt, ...)
#endif

static void
et4000w32p_out(uint16_t addr, uint8_t val, void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;
    svga_t       *svga   = &et4000->svga;
    uint8_t       old;
    uint32_t      add2addr = 0;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            if (svga->getclock == icd2061_getclock)
                icd2061_write(svga->clock_gen, ((val >> 2) & 0x03) | ((svga->crtc[0x34] << 1) & 0x04)| ((svga->crtc[0x31] >> 3) & 0x08));
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            switch (et4000->ramdac_type) {
                case ATT49X:
                    att49x_ramdac_out(addr, !!(svga->crtc[0x31] & 0x40), val, svga->ramdac, svga);
                    break;
                case STG170X:
                    stg_ramdac_out(addr, val, svga->ramdac, svga);
                    break;
                case ET4K_SDAC:
                    sdac_ramdac_out(addr, !!(svga->crtc[0x31] & 0x40), val, svga->ramdac, svga);
                    break;
                default:
                    svga_out(addr, val, svga);
                    break;
            }
            return;

        case 0x3cb: /* Banking extension */
            if (!(svga->crtc[0x36] & 0x10) && !(svga->gdcreg[6] & 0x08)) {
                svga->write_bank = (svga->write_bank & 0xfffff) | ((val & 1) << 20);
                svga->read_bank  = (svga->read_bank & 0xfffff) | ((val & 0x10) << 16);
            }
            et4000->banking2 = val;
            return;
        case 0x3cd: /* Banking */
            if (!(svga->crtc[0x36] & 0x10) && !(svga->gdcreg[6] & 0x08)) {
                svga->write_bank = (svga->write_bank & 0x100000) | ((val & 0xf) * 65536);
                svga->read_bank  = (svga->read_bank & 0x100000) | (((val >> 4) & 0xf) * 65536);
            }
            et4000->banking = val;
            return;
        case 0x3cf:
            switch (svga->gdcaddr & 15) {
                case 6:
                    if (!(svga->crtc[0x36] & 0x10) && !(val & 0x08)) {
                        svga->write_bank = ((et4000->banking2 & 1) << 20) | ((et4000->banking & 0xf) * 65536);
                        svga->read_bank  = ((et4000->banking2 & 0x10) << 16) | (((et4000->banking >> 4) & 0xf) * 65536);
                    } else
                        svga->write_bank = svga->read_bank = 0;

                    svga->gdcreg[svga->gdcaddr & 15] = val;
                    et4000w32p_recalcmapping(et4000);
                    return;

                default:
                    break;
            }
            break;
        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3d5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 0x35) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (svga->crtcreg == 0x11) {
                svga_vert_int_crtc_write(svga);
                /* The interrupt bits don't affect the timings */
                if ((val & ~0x30) == (old & ~0x30))
                    old = val;
            }
            if (svga->crtcreg == 0x36) {
                if (!(val & 0x10) && !(svga->gdcreg[6] & 0x08)) {
                    svga->write_bank = ((et4000->banking2 & 1) << 20) | ((et4000->banking & 0xf) * 65536);
                    svga->read_bank  = ((et4000->banking2 & 0x10) << 16) | (((et4000->banking >> 4) & 0xf) * 65536);
                } else
                    svga->write_bank = svga->read_bank = 0;
            }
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
            if (svga->crtcreg == 0x30) {
                if (et4000->pci && (et4000->rev != ET4000W32P_REVB))
                    et4000->linearbase = (et4000->linearbase & 0xc0000000) | ((val & 0xfc) << 22);
                else
                    et4000->linearbase = val << 22;
                et4000w32p_recalcmapping(et4000);
            }
            if ((svga->crtcreg == 0x32) || (svga->crtcreg == 0x36))
                et4000w32p_recalcmapping(et4000);
            break;

        case 0x210a:
        case 0x211a:
        case 0x212a:
        case 0x213a:
        case 0x214a:
        case 0x215a:
        case 0x216a:
        case 0x217a:
            et4000->index = val;
            return;

        case 0x210b:
        case 0x211b:
        case 0x212b:
        case 0x213b:
        case 0x214b:
        case 0x215b:
        case 0x216b:
        case 0x217b:
            et4000->regs[et4000->index] = val;
            svga->hwcursor.x                                    = et4000->regs[0xE0] | ((et4000->regs[0xE1] & 7) << 8);
            svga->hwcursor.y                                    = et4000->regs[0xE4] | ((et4000->regs[0xE5] & 7) << 8);
            svga->hwcursor.ena                                  = !!(et4000->regs[0xF7] & 0x80);
            svga->hwcursor.xoff                                 = et4000->regs[0xE2];
            svga->hwcursor.yoff                                 = et4000->regs[0xE6];
            svga->hwcursor.cur_xsize = svga->hwcursor.cur_ysize = ((et4000->regs[0xEF] & 4) || ((et4000->rev == ET4000W32) && (et4000->regs[0xe2] >= 0x1f) && (et4000->regs[0xe6] >= 0x1f))) ? 128 : 64;

            if (et4000->rev == ET4000W32) {
                if ((svga->bpp == 15) || (svga->bpp == 16)) {
                    svga->hwcursor.cur_xsize = svga->hwcursor.cur_ysize = 128;
                    if (et4000->adjust_cursor_x == 1)
                        svga->hwcursor.x += 0x100;
                    else if (et4000->adjust_cursor_x == 2)
                        svga->hwcursor.x += 8;
                }
            } else if (et4000->rev == ET4000W32I_REVB) {
                if (((svga->bpp == 15) || (svga->bpp == 16))) {
                    if (et4000->adjust_cursor_x == 2)
                        svga->hwcursor.x += 8;
                }
            }

            if ((et4000->rev == ET4000W32) && (svga->hwcursor.cur_xsize == 128)) {
                switch (svga->bpp) {
                    case 8:
                        svga->hwcursor.xoff += 0x20;
                        break;

                    default:
                        break;
                }
            }

            if (svga->hwcursor.cur_xsize == 128) {
                svga->hwcursor.xoff &= 0x7f;
                svga->hwcursor.yoff &= 0x7f;
                if ((et4000->rev > ET4000W32P_REVC) || (et4000->rev == ET4000W32P_REVB)) {
                    if (svga->bpp == 24)
                        et4000->adjust_cursor = 2;
                }
            } else {
                if ((et4000->rev > ET4000W32P_REVC) || (et4000->rev == ET4000W32P_REVB)) {
                    if ((svga->bpp == 24) && et4000->adjust_cursor)
                        et4000->adjust_cursor = 0;
                }
                svga->hwcursor.xoff &= 0x3f;
                svga->hwcursor.yoff &= 0x3f;
            }
            svga->hwcursor.addr = (et4000->regs[0xe8] | (et4000->regs[0xe9] << 8) | ((et4000->regs[0xea] & 7) << 16)) << 2;

            add2addr = svga->hwcursor.yoff * ((svga->hwcursor.cur_xsize == 128) ? 32 : 16);
            svga->hwcursor.addr += add2addr;
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
et4000w32p_in(uint16_t addr, void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;
    svga_t       *svga   = &et4000->svga;
    uint8_t       temp   = 0x00;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c5:
            if ((svga->seqaddr & 0xf) == 7)
                return svga->seqregs[svga->seqaddr & 0xf] | 4;
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            switch (et4000->ramdac_type) {
                case ATT49X:
                    return att49x_ramdac_in(addr, !!(svga->crtc[0x31] & 0x40), svga->ramdac, svga);
                case STG170X:
                    return stg_ramdac_in(addr, svga->ramdac, svga);
                case ET4K_SDAC:
                    return sdac_ramdac_in(addr, !!(svga->crtc[0x31] & 0x40), svga->ramdac, svga);
                default:
                    return svga_in(addr, svga);
            }
            break;

        case 0x3cb:
            return et4000->banking2;
        case 0x3cd:
            return et4000->banking;
        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            if ((et4000->card_type == MACHSPEED_VGA_GUI_2400S) ||
                (et4000->card_type == AXIS_MICRODEVICE_ET4W32_5)) {
                if (svga->crtcreg == 0x37) {
                    temp = svga->crtc[0x37];
                    temp &= ~0x09;
                    switch (et4000->vram_size) {
                        case 1:
                            temp |= 0x09;
                            break;
                        case 2:
                            break;
                        default:
                            break;
                    }
                    return temp;
                }
            }
            return svga->crtc[svga->crtcreg];

        case 0x3da: {
            uint8_t ret = 0xff;
            svga->attrff = 0;

            if (svga->cgastat & 0x01)
                svga->cgastat &= ~0x30;
            else
                svga->cgastat ^= 0x30;

            ret = svga->cgastat;

            /*Bit 1 of the Input Status Register is required by the OS/2 and NT ET4000W32/I drivers to be set otherwise
              the guest will loop infinitely upon reaching the GUI*/
            if (svga->hdisp_on)
                ret |= 0x02;

            if ((svga->fcr & 0x08) && svga->dispon)
                ret |= 0x08;

            if (ret & 0x08)
                ret &= 0x7f;
            else
                ret |= 0x80;

            return ret;
        }

        case 0x210a:
        case 0x211a:
        case 0x212a:
        case 0x213a:
        case 0x214a:
        case 0x215a:
        case 0x216a:
        case 0x217a:
            return et4000->index;

        case 0x210b:
        case 0x211b:
        case 0x212b:
        case 0x213b:
        case 0x214b:
        case 0x215b:
        case 0x216b:
        case 0x217b:
            if (et4000->index == 0xec)
                return (et4000->regs[0xec] & 0xf) | (et4000->rev << 4);

            if (et4000->index == 0xee) {
                if (svga->bpp == 8) {
                    if ((svga->gdcreg[5] & 0x60) >= 0x40)
                        return 3;
                    else if ((svga->gdcreg[5] & 0x60) == 0x20)
                        return 1;
                    else
                        return 2;
                } else if ((svga->bpp == 15) || (svga->bpp == 16))
                    return 4;
                else
                    break;
            }
            if (et4000->index == 0xef) {
                if (et4000->pci)
                    return (et4000->regs[0xef] & 0x0f) | (et4000->rev << 4) | et4000->pci;
                else
                    return (et4000->regs[0xef] & 0x8f) | (et4000->rev << 4) | et4000->vlb;
            }
            return et4000->regs[et4000->index];

        default:
            break;
    }

    return svga_in(addr, svga);
}

static void
et4000w32p_recalctimings(svga_t *svga)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) svga->priv;
    int clk_sel = ((svga->miscout >> 2) & 0x03) | ((svga->crtc[0x34] << 1) & 0x04)| ((svga->crtc[0x31] >> 3) & 0x08);

    svga->memaddr_latch |= (svga->crtc[0x33] & 0x7) << 16;

    if ((svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1))
        svga->hblankstart    = (((svga->crtc[0x3f] & 0x4) >> 2) << 8) + svga->crtc[2];

    if (svga->crtc[0x35] & 0x01)
        svga->vblankstart |= 0x400;
    if (svga->crtc[0x35] & 0x02)
        svga->vtotal |= 0x400;
    if (svga->crtc[0x35] & 0x04)
        svga->dispend |= 0x400;
    if (svga->crtc[0x35] & 0x08)
        svga->vsyncstart |= 0x400;
    if (svga->crtc[0x35] & 0x10)
        svga->split |= 0x400;
    if (svga->crtc[0x3F] & 0x80)
        svga->rowoffset |= 0x100;
    if ((svga->crtc[0x3F] & 0x01) && ((svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1)))
        svga->htotal = ((svga->crtc[0] | 0x100) + 5) | 0x8000;
    if ((svga->crtc[0x3F] & 0x04) && ((svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1)))
        svga->hblankstart = svga->crtc[2] | 0x100;
    if (svga->attrregs[0x16] & 0x20) {
        svga->hdisp <<= 1;
        svga->dots_per_clock <<= 1;
    }

    /* Interlace (CRTC 35 bit 7), the vertical registers count frame lines */
    svga->interlace = svga->crtc[0x35] & 0x80;
    if (svga->interlace) {
        int shift = (svga->crtc[0x17] & 4) ? 2 : 1;

        svga->vtotal >>= shift;
        svga->vsyncstart >>= shift;
        svga->vblankstart >>= shift;
        svga->dispend >>= shift;
        /* svga->split already has the +1 of the line compare */
        svga->split = ((svga->split - 1) >> shift) + 1;
    }

    et4000->adjust_cursor = 0;
    et4000->adjust_cursor_x = 0;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock(clk_sel, svga->clock_gen);
    if (svga->seqregs[7] & 0x01)
        svga->clock *= 4.0;
    else if (svga->seqregs[7] & 0x40)
        svga->clock *= 2.0;

    if ((svga->getclock != ics2494_getclock) &&
        (svga->getclock != icd2061_getclock)) {
        if (clk_sel <= 1)
            svga->clock /= 2.0;
    }
    if ((svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1)) {
        et4000w32_log("Graphics Mode clk_sel=%d, cr35 bit7=%02x, seq7=%02x, clksel=%d, htotal=%03x.\n", clk_sel, svga->crtc[0x35] & 0x80, svga->seqregs[7] & 0x41, clk_sel, svga->htotal);
        if ((svga->gdcreg[5] & 0x60) >= 0x40) {
            if (et4000->rev == ET4000W32) {
                switch (svga->bpp) {
                    case 8:
                        if ((svga->hdisp == 640) || (svga->hdisp == 800) || (svga->hdisp == 1024))
                            break;
                        svga->hdisp -= 24;
                        if (svga->hdisp == 632)
                            svga->hdisp += 8;
                        else if (svga->hdisp == 1256)
                            svga->hdisp += 24;
                        break;

                    default:
                        break;
                }
            }
            switch (svga->bpp) {
                case 15:
                case 16:
                    et4000w32_log("ClkSel=%d, bpp=%d, seq7=%02x, cr35=%02x.\n", clk_sel, svga->bpp, svga->seqregs[7] & 0x41, svga->crtc[0x35] & 0x80);
                    svga->hdisp >>= 1;
                    svga->dots_per_clock >>= 1;
                    if (et4000->rev <= ET4000W32P_REVC) {
                        if (et4000->rev != ET4000W32P_REVB) {
                            if (et4000->rev == ET4000W32P_REVC) {
                                if (svga->hdisp != 1024)
                                    et4000->adjust_cursor = 1;
                            } else {
                                if (et4000->rev <= ET4000W32I_REVB) {
                                    et4000->adjust_cursor = 1;
                                    if (svga->hdisp == 800)
                                        et4000->adjust_cursor_x = 1;
                                    else if (svga->hdisp == 640)
                                        et4000->adjust_cursor_x = 2;
                                }
                            }
                        }
                    }
                    break;
                case 24:
                    svga->hdisp /= 3;
                    svga->clocks_per_dot = 3;
                    if (et4000->rev <= ET4000W32P_REVC) {
                        if (et4000->rev != ET4000W32P_REVB)
                            et4000->adjust_cursor = 2;
                    }
                    if ((et4000->card_type == DIAMOND_STEALTH_32) && ((svga->hdisp == (640 / 2)) || (svga->hdisp == 1232)))
                        svga->hdisp = 640;
                    break;
                default:
                    break;
            }
            et4000w32_log("ClkSel=%d, crtc34 bits 0-1=%02x, crtc31 bits 6-7=%02x, seq7=%02x, interlace=%02x.\n", clk_sel, svga->crtc[0x34] & 0x03, svga->crtc[0x31] & 0xc0, svga->seqregs[7], svga->crtc[0x35] & 0x80);
        }
    } else
        et4000w32_log("CLOCK text clk=%d, htotal=%03x.\n", clk_sel, svga->htotal);

    if (!svga->scrblank && svga->attr_palette_enable) {
        if ((svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1)) {
            if (svga->gdcreg[5] & 0x40) {
                et4000w32_log("bpp=%d, lowres=%x.\n", svga->bpp, svga->lowres);
                switch (svga->bpp) {
                    case 8:
                        svga->map8 = svga->pallook;
                        if (svga->lowres)
                            svga->render = svga_render_8bpp_lowres;
                        else
                            svga->render = svga_render_8bpp_highres;
                        break;
                    case 15:
                        if (svga->lowres || (svga->seqregs[1] & 8))
                            svga->render = svga_render_15bpp_lowres;
                        else
                            svga->render = svga_render_15bpp_highres;
                        break;
                    case 16:
                        if (svga->lowres || (svga->seqregs[1] & 8))
                            svga->render = svga_render_16bpp_lowres;
                        else
                            svga->render = svga_render_16bpp_highres;
                        break;
                    case 17:
                        if (svga->lowres || (svga->seqregs[1] & 8))
                            svga->render = svga_render_15bpp_mix_lowres;
                        else
                            svga->render = svga_render_15bpp_mix_highres;
                        break;
                    case 24:
                        if (svga->lowres || (svga->seqregs[1] & 8))
                            svga->render = svga_render_24bpp_lowres;
                        else
                            svga->render = svga_render_24bpp_highres;
                        break;
                    case 32:
                        if (svga->lowres || (svga->seqregs[1] & 8))
                            svga->render = svga_render_32bpp_lowres;
                        else
                            svga->render = svga_render_32bpp_highres;
                        break;

                    default:
                        break;
                }
            }
        }
    }

    if (svga->render == svga_render_4bpp_highres)
        svga->render = svga_render_4bpp_tseng_highres;
}

static void
et4000w32p_recalcmapping(et4000w32p_t *et4000)
{
    svga_t *svga = &et4000->svga;
    int     map;

    if (et4000->core) {
        et4000w32_core_mapping(et4000);
        return;
    }

    if (et4000->pci && !(et4000->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&et4000->linear_mapping);
        mem_mapping_disable(&et4000->mmu_mapping);
        return;
    }

    if (svga->crtc[0x36] & 0x10) { /* Linear frame buffer */
        mem_mapping_set_addr(&et4000->linear_mapping, et4000->linearbase, 0x200000);
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&et4000->mmu_mapping);
    } else {
        map = (svga->gdcreg[6] & 0xc) >> 2;
        if (svga->crtc[0x36] & 0x20)
            map |= 4;
        if (svga->crtc[0x36] & 0x08)
            map |= 8;

        mem_mapping_disable(&et4000->linear_mapping);
        switch (map) {
            case 0x0:
            case 0x4:
            case 0x8:
            case 0xc: /* 128k at A0000 */
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                mem_mapping_disable(&et4000->mmu_mapping);
                svga->banked_mask = 0x1ffff;
                break;
            case 0x1: /* 64k at A0000 */
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                mem_mapping_disable(&et4000->mmu_mapping);
                svga->banked_mask = 0xffff;
                break;
            case 0x2: /* 32k at B0000 */
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                mem_mapping_disable(&et4000->mmu_mapping);
                svga->banked_mask = 0x7fff;
                break;
            case 0x3: /* 32k at B8000 */
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                mem_mapping_disable(&et4000->mmu_mapping);
                svga->banked_mask = 0x7fff;
                break;
            case 0x5:
            case 0x9:
            case 0xd: /* 64k at A0000, MMU at B8000 */
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                mem_mapping_set_addr(&et4000->mmu_mapping, 0xb8000, 0x08000);
                svga->banked_mask = 0xffff;
                break;
            case 0x6:
            case 0xa:
            case 0xe: /* 32k at B0000, MMU at A8000 */
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                mem_mapping_set_addr(&et4000->mmu_mapping, 0xa8000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            case 0x7:
            case 0xb:
            case 0xf: /* 32k at B8000, MMU at A8000 */
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                mem_mapping_set_addr(&et4000->mmu_mapping, 0xa8000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;

            default:
                break;
        }
    }

    if (!et4000->interleaved && (svga->crtc[0x32] & 0x80))
        mem_mapping_disable(&svga->mapping);
}

/* The accelerator writes a byte of display memory. */
static __inline void
et4000w32_store(et4000w32p_t *et4000, uint32_t addr, uint8_t val)
{
    svga_t *svga = &et4000->svga;

    addr &= et4000->vram_mask;
    if (et4000->core) {
        if (svga->vram[addr] == val)
            return;
        svga->vram[addr] = val;
        vgacore_mark(svga, addr);
        return;
    }
    svga->vram[addr]              = val;
    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
}

/* An operation is over. */
static void
et4000w32_accel_done(et4000w32p_t *et4000)
{
    et4000->acl.status &= ~(ACL_XYST | ACL_SSO);
    et4000->acl.int_status |= 0x02;
    if (et4000->core && (et4000->acl.int_mask & 0x80))
        et4000w32_core_irq(et4000);
}

/* The base of an MMU aperture: the W32p's third is fixed (its book, page 24). */
static uint32_t
et4000w32_mmu_base(const et4000w32p_t *et4000, int ap)
{
    if ((ap == 2) && (et4000->rev >= ET4000W32P_REVB))
        return (et4000->svga.crtc[0x36] & 0x10) ? 0x200000 : 0;
    return et4000->mmu.base[ap] & 0x3fffff;
}

/* Start the operation set up in the queued registers. */
static void
et4000w32p_accel_start(et4000w32p_t *et4000)
{
    et4000->acl.internal = et4000->acl.queued;
    if (et4000->rev >= ET4000W32P_REVB) {
        et4000w32p_blit_start(et4000);
        et4000w32_log("Destination Address write and start XY Block, xcnt = %i, ycnt = %i\n", et4000->acl.x_count + 1, et4000->acl.y_count + 1);
        if (!(et4000->acl.queued.ctrl_routing & 0x43)) {
            et4000w32p_blit(-1, 0xffffffff, 0, 0, et4000);
        }
        if ((et4000->acl.queued.ctrl_routing & 0x40) && !(et4000->acl.internal.ctrl_routing & 3)) {
            et4000w32p_blit(4, 0xffffffff, 0, 0, et4000);
        }
    } else {
        et4000w32_blit_start(et4000);
        et4000->acl.cpu_input_num = 0;
        if (!(et4000->acl.queued.ctrl_routing & 0x37)) {
            et4000->acl.mmu_start = 1;
            et4000w32_blit(-1, 0, 0, 0xffffffff, et4000);
        } else
            et4000->acl.mmu_start = 0;
    }
}

static void
et4000w32p_accel_write_fifo(et4000w32p_t *et4000, uint32_t addr, uint8_t val)
{
    et4000->acl.fifo_queue++;
    switch (addr & 0xff) {
        case 0x80:
            et4000->acl.queued.pattern_addr = (et4000->acl.queued.pattern_addr & 0xffffff00) | val;
            break;
        case 0x81:
            et4000->acl.queued.pattern_addr = (et4000->acl.queued.pattern_addr & 0xffff00ff) | (val << 8);
            break;
        case 0x82:
            et4000->acl.queued.pattern_addr = (et4000->acl.queued.pattern_addr & 0xff00ffff) | (val << 16);
            break;
        case 0x83:
            et4000->acl.queued.pattern_addr = (et4000->acl.queued.pattern_addr & 0x00ffffff) | (val << 24);
            break;
        case 0x84:
            et4000->acl.queued.source_addr = (et4000->acl.queued.source_addr & 0xffffff00) | val;
            break;
        case 0x85:
            et4000->acl.queued.source_addr = (et4000->acl.queued.source_addr & 0xffff00ff) | (val << 8);
            break;
        case 0x86:
            et4000->acl.queued.source_addr = (et4000->acl.queued.source_addr & 0xff00ffff) | (val << 16);
            break;
        case 0x87:
            et4000->acl.queued.source_addr = (et4000->acl.queued.source_addr & 0x00ffffff) | (val << 24);
            break;
        case 0x88:
            et4000->acl.queued.pattern_off = (et4000->acl.queued.pattern_off & 0xff00) | val;
            break;
        case 0x89:
            et4000->acl.queued.pattern_off = (et4000->acl.queued.pattern_off & 0x00ff) | (val << 8);
            break;
        case 0x8a:
            et4000->acl.queued.source_off = (et4000->acl.queued.source_off & 0xff00) | val;
            break;
        case 0x8b:
            et4000->acl.queued.source_off = (et4000->acl.queued.source_off & 0x00ff) | (val << 8);
            break;
        case 0x8c:
            et4000->acl.queued.dest_off = (et4000->acl.queued.dest_off & 0xff00) | val;
            break;
        case 0x8d:
            et4000->acl.queued.dest_off = (et4000->acl.queued.dest_off & 0x00ff) | (val << 8);
            break;
        case 0x8e:
            if (et4000->rev >= ET4000W32P_REVB)
                et4000->acl.queued.pixel_depth = val & 0x30;
            else
                et4000->acl.queued.vbus = val & 0x03;
            break;
        case 0x8f:
            if (et4000->rev >= ET4000W32P_REVB)
                et4000->acl.queued.xy_dir = val & 0xb7;
            else
                et4000->acl.queued.xy_dir = val & 0x03;
            break;
        case 0x90:
            et4000->acl.queued.pattern_wrap = val & 0x77;
            break;
        case 0x92:
            et4000->acl.queued.source_wrap = val & 0x77;
            break;
        case 0x98:
            et4000->acl.queued.count_x = (et4000->acl.queued.count_x & 0xff00) | val;
            break;
        case 0x99:
            et4000->acl.queued.count_x = (et4000->acl.queued.count_x & 0x00ff) | (val << 8);
            break;
        case 0x9a:
            et4000->acl.queued.count_y = (et4000->acl.queued.count_y & 0xff00) | val;
            break;
        case 0x9b:
            et4000->acl.queued.count_y = (et4000->acl.queued.count_y & 0x00ff) | (val << 8);
            break;
        case 0x9c:
            if (et4000->rev >= ET4000W32P_REVB)
                et4000->acl.queued.ctrl_routing = val & 0xdb;
            else
                et4000->acl.queued.ctrl_routing = val & 0xb7;
            break;
        case 0x9d:
            et4000->acl.queued.ctrl_reload = val & 0x03;
            break;
        case 0x9e:
            et4000->acl.queued.rop_bg = val;
            break;
        case 0x9f:
            et4000->acl.queued.rop_fg = val;
            break;
        case 0xa0:
            et4000->acl.queued.dest_addr = (et4000->acl.queued.dest_addr & 0xffffff00) | val;
            break;
        case 0xa1:
            et4000->acl.queued.dest_addr = (et4000->acl.queued.dest_addr & 0xffff00ff) | (val << 8);
            break;
        case 0xa2:
            et4000->acl.queued.dest_addr = (et4000->acl.queued.dest_addr & 0xff00ffff) | (val << 16);
            break;
        case 0xa3:
            et4000->acl.queued.dest_addr = (et4000->acl.queued.dest_addr & 0x00ffffff) | (val << 24);
            /* The W32 and W32i start from the operation state register, the
               W32p here too when bit 4 of that is set. */
            if ((et4000->rev >= ET4000W32P_REVB) && (et4000->acl.osr & 0x10))
                et4000w32p_accel_start(et4000);
            break;
        case 0xa4:
            et4000->acl.queued.mix_addr = (et4000->acl.queued.mix_addr & 0xFFFFFF00) | val;
            break;
        case 0xa5:
            et4000->acl.queued.mix_addr = (et4000->acl.queued.mix_addr & 0xFFFF00FF) | (val << 8);
            break;
        case 0xa6:
            et4000->acl.queued.mix_addr = (et4000->acl.queued.mix_addr & 0xFF00FFFF) | (val << 16);
            break;
        case 0xa7:
            et4000->acl.queued.mix_addr = (et4000->acl.queued.mix_addr & 0x00FFFFFF) | (val << 24);
            break;
        case 0xa8:
            et4000->acl.queued.mix_off = (et4000->acl.queued.mix_off & 0xFF00) | val;
            break;
        case 0xa9:
            et4000->acl.queued.mix_off = (et4000->acl.queued.mix_off & 0x00FF) | (val << 8);
            break;
        case 0xaa:
            et4000->acl.queued.error = (et4000->acl.queued.error & 0xFF00) | val;
            break;
        case 0xab:
            et4000->acl.queued.error = (et4000->acl.queued.error & 0x00FF) | (val << 8);
            break;
        case 0xac:
            et4000->acl.queued.dmin = (et4000->acl.queued.dmin & 0xFF00) | val;
            break;
        case 0xad:
            et4000->acl.queued.dmin = (et4000->acl.queued.dmin & 0x00FF) | (val << 8);
            break;
        case 0xae:
            et4000->acl.queued.dmaj = (et4000->acl.queued.dmaj & 0xFF00) | val;
            break;
        case 0xaf:
            et4000->acl.queued.dmaj = (et4000->acl.queued.dmaj & 0x00FF) | (val << 8);
            break;

        default:
            break;
    }
}

static uint8_t
et4000w32_rev8(uint8_t v)
{
    v = (v >> 4) | (v << 4);
    v = ((v >> 2) & 0x33) | ((v << 2) & 0xcc);
    return ((v >> 1) & 0x55) | ((v << 1) & 0xaa);
}

/* Data for the accelerator, at offset addr of an MMU aperture. */
static void
et4000w32p_accel_write_mmu(et4000w32p_t *et4000, uint32_t addr, uint8_t val, uint8_t bank)
{
    if (et4000->rev >= ET4000W32P_REVB) {
        if (!(et4000->acl.status & ACL_XYST)) {
            et4000w32_log("XY MMU block not started\n");
            return;
        }
        if (et4000->acl.internal.ctrl_routing & 3) {
            et4000->acl.fifo_queue++;
            if ((et4000->acl.internal.ctrl_routing & 3) == 2) { /*CPU data is Mix data*/
                const int bit = et4000->acl.mix_addr & 7;

                if (et4000->acl.internal.xy_dir & 1) /* X decreasing: the highest bit first */
                    et4000w32p_blit(bit + 1, et4000w32_rev8(val) >> (7 - bit), 0, 1, et4000);
                else
                    et4000w32p_blit(8 - bit, val >> bit, 0, 1, et4000);
            } else if ((et4000->acl.internal.ctrl_routing & 3) == 1) /*CPU data is Source data*/
                et4000w32p_blit(1, 0xffffffff, val, 2, et4000);
        }
    } else {
        const uint8_t routing = (et4000->acl.status & ACL_XYST) ? et4000->acl.internal.ctrl_routing : et4000->acl.queued.ctrl_routing;

        /* The destination: a byte of mix data is for eight of it. */
        if ((routing & 7) == 2)
            addr <<= 3;
        addr += et4000w32_mmu_base(et4000, bank);

        if (!(et4000->acl.status & ACL_XYST)) {
            et4000->acl.fifo_queue++;
            et4000->acl.queued.dest_addr = addr;
            et4000->acl.internal         = et4000->acl.queued;
            et4000w32_blit_start(et4000);
            et4000w32_log("ET4000W32 Accelerated MMU aperture start XY Block (Implicit): bank = %i, patx = %i, paty = %i, wrap x = %i, wrap y = %i\n", et4000->bank, et4000->acl.pattern_x, et4000->acl.pattern_y, et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7], et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7]);
            et4000->acl.cpu_input_num = 0;
            if (!(et4000->acl.queued.ctrl_routing & 0x37)) {
                et4000->acl.mmu_start = 1;
                et4000w32_blit(-1, 0, 0, 0xffffffff, et4000);
            } else
                et4000->acl.mmu_start = 0;
        } else if (((routing & 0x30) == 0x10) && !et4000->acl.cpu_input_num)
            et4000->acl.dest_addr = addr; /* every address is the destination */

        if ((routing & 0x37) == 0x10) {
            /* ... and the data is not used: a byte a write */
            et4000->acl.fifo_queue++;
            et4000w32_blit(1, 0, 0, 0xffffffff, et4000);
        }

        if (et4000->acl.internal.ctrl_routing & 7) {
            et4000->acl.fifo_queue++;
            et4000->acl.cpu_input = (et4000->acl.cpu_input & ~(0xff << (et4000->acl.cpu_input_num << 3))) | (val << (et4000->acl.cpu_input_num << 3));
            et4000->acl.cpu_input_num++;

            if (et4000->acl.cpu_input_num == et4000w32_vbus[et4000->acl.internal.vbus]) {
                if (et4000->acl.internal.xy_dir & 1) {
                    /* X decreasing: the last byte, and its highest bit, first */
                    uint32_t v = 0;

                    for (int i = 0; i < et4000->acl.cpu_input_num; i++) {
                        uint8_t b = et4000->acl.cpu_input >> (i << 3);

                        if ((et4000->acl.internal.ctrl_routing & 7) == 2)
                            b = et4000w32_rev8(b);
                        v |= (uint32_t) b << ((et4000->acl.cpu_input_num - 1 - i) << 3);
                    }
                    et4000->acl.cpu_input = v;
                }
                if ((et4000->acl.internal.ctrl_routing & 7) == 2) /*CPU data is Mix data*/
                    et4000w32_blit(et4000->acl.cpu_input_num << 3, 2, 0, et4000->acl.cpu_input, et4000);
                else if ((et4000->acl.internal.ctrl_routing & 7) == 1) /*CPU data is Source data*/
                    et4000w32_blit(et4000->acl.cpu_input_num, 1, et4000->acl.cpu_input, 0xffffffff, et4000);

                et4000->acl.cpu_input_num = 0;
            }

            if (et4000w32_vbus[et4000->acl.internal.vbus] == 1) {
                if ((et4000->acl.internal.ctrl_routing  & 7) == 4) { /*CPU data is X Count*/
                    et4000w32_log("ET4000W32 Accelerated MMU aperture routing = %02x: val = %02x, cx = %02x.\n", et4000->acl.internal.ctrl_routing, val, et4000->acl.internal.count_x);
                    et4000->acl.cpu_x_cnt = val + 1;
                    et4000->acl.cpu_x_cnt |= ((et4000->acl.queued.count_x >> 8) << 8);
                    et4000w32_blit(et4000->acl.cpu_x_cnt, 3, 0, 0xffffffff, et4000);
                } else if ((et4000->acl.internal.ctrl_routing  & 7) == 5) { /*CPU data is Y Count*/
                    et4000w32_log("ET4000W32 Accelerated MMU aperture routing = %02x: val = %02x, cy = %02x.\n", et4000->acl.internal.ctrl_routing, val, et4000->acl.internal.count_y);
                    et4000->acl.cpu_y_cnt = val + 1;
                    et4000->acl.cpu_y_cnt |= ((et4000->acl.queued.count_y >> 8) << 8);
                    et4000w32_blit(et4000->acl.cpu_y_cnt, 4, 0, 0xffffffff, et4000);
                }
            }
        }
    }
}

/* The memory-mapped registers: the MMU's and the accelerator's. */
static void
et4000w32_reg_write(et4000w32p_t *et4000, uint8_t reg, uint8_t val)
{
    if (reg >= 0x80) {
        et4000w32p_accel_write_fifo(et4000, reg, val);
        return;
    }

    switch (reg) {
        case 0x00:
            et4000->mmu.base[0] = (et4000->mmu.base[0] & 0xffffff00) | val;
            break;
        case 0x01:
            et4000->mmu.base[0] = (et4000->mmu.base[0] & 0xffff00ff) | (val << 8);
            break;
        case 0x02:
            et4000->mmu.base[0] = (et4000->mmu.base[0] & 0xff00ffff) | (val << 16);
            break;
        case 0x03:
            et4000->mmu.base[0] = (et4000->mmu.base[0] & 0x00ffffff) | (val << 24);
            break;
        case 0x04:
            et4000->mmu.base[1] = (et4000->mmu.base[1] & 0xffffff00) | val;
            break;
        case 0x05:
            et4000->mmu.base[1] = (et4000->mmu.base[1] & 0xffff00ff) | (val << 8);
            break;
        case 0x06:
            et4000->mmu.base[1] = (et4000->mmu.base[1] & 0xff00ffff) | (val << 16);
            break;
        case 0x07:
            et4000->mmu.base[1] = (et4000->mmu.base[1] & 0x00ffffff) | (val << 24);
            break;
        case 0x08:
            et4000->mmu.base[2] = (et4000->mmu.base[2] & 0xffffff00) | val;
            break;
        case 0x09:
            et4000->mmu.base[2] = (et4000->mmu.base[2] & 0xffff00ff) | (val << 8);
            break;
        case 0x0a:
            et4000->mmu.base[2] = (et4000->mmu.base[2] & 0xff00ffff) | (val << 16);
            break;
        case 0x0b:
            et4000->mmu.base[2] = (et4000->mmu.base[2] & 0x00ffffff) | (val << 24);
            break;
        case 0x13:
            et4000->mmu.ctrl = val;
            break;
        case 0x30:
            et4000->acl.suspend_terminate = val;
            if (val & 0x10) { /* terminate */
                et4000->acl.status &= ~(ACL_XYST | ACL_SSO);
                et4000->acl.cpu_input_num = et4000->acl.cpu_dat_pos = 0;
                et4000->acl.int_mask = et4000->acl.int_status = 0;
                if (et4000->core)
                    et4000w32_core_irq(et4000);
            }
            break;
        case 0x31:
            et4000->acl.osr = val;
            /* Bit 0 brings the queue into the accelerator. With bit 3 the
               W32 and W32i start it; the W32p starts from the destination
               address (et4000w32p_accel_write_fifo()). */
            if ((et4000->rev < ET4000W32P_REVB) && ((val & 9) == 9))
                et4000w32p_accel_start(et4000);
            else if (val & 1)
                et4000->acl.internal = et4000->acl.queued;
            break;
        case 0x32:
            et4000->acl.sync = val & 0x17;
            break;
        case 0x34:
            et4000->acl.int_mask = val & 0x8f;
            if (et4000->core)
                et4000w32_core_irq(et4000);
            break;
        case 0x35:
            et4000->acl.int_status &= ~(val & 0x0e);
            if (et4000->core)
                et4000w32_core_irq(et4000);
            break;
        case 0x36: /* state restore */
            et4000->acl.status = (et4000->acl.status & ~ACL_XYST) | (val & ACL_XYST);
            break;

        default:
            break;
    }
}

static uint8_t
et4000w32_reg_read(et4000w32p_t *et4000, uint8_t reg)
{
    switch (reg) {
        case 0x00:
            return et4000->mmu.base[0] & 0xff;
        case 0x01:
            return et4000->mmu.base[0] >> 8;
        case 0x02:
            return et4000->mmu.base[0] >> 16;
        case 0x03:
            return et4000->mmu.base[0] >> 24;
        case 0x04:
            return et4000->mmu.base[1] & 0xff;
        case 0x05:
            return et4000->mmu.base[1] >> 8;
        case 0x06:
            return et4000->mmu.base[1] >> 16;
        case 0x07:
            return et4000->mmu.base[1] >> 24;
        case 0x08:
            return et4000->mmu.base[2] & 0xff;
        case 0x09:
            return et4000->mmu.base[2] >> 8;
        case 0x0a:
            return et4000->mmu.base[2] >> 16;
        case 0x0b:
            return et4000->mmu.base[2] >> 24;
        case 0x13:
            return et4000->mmu.ctrl;

        case 0x30:
            return et4000->acl.suspend_terminate;
        case 0x31:
            return et4000->acl.osr & 0x10;
        case 0x32:
            return et4000->acl.sync | 0x80;
        case 0x33:
            return 0x00;
        case 0x34:
            return et4000->acl.int_mask;
        case 0x35:
            return et4000->acl.int_status | 0x01;

        case 0x38: /* how far an operation has come: the W32p's here, the W32's at 94h */
        case 0x39:
        case 0x94:
        case 0x95:
            return ((uint16_t) (et4000->acl.internal.count_x - et4000->acl.x_count) & 0x0fff) >> ((reg & 1) << 3);
        case 0x3a:
        case 0x3b:
        case 0x96:
        case 0x97:
            return ((uint16_t) (et4000->acl.internal.count_y - et4000->acl.y_count) & 0x0fff) >> ((reg & 1) << 3);

        case 0x36:
            if (et4000->acl.fifo_queue) {
                et4000->acl.status |= ACL_RDST;
                et4000->acl.fifo_queue = 0;
            } else
                et4000->acl.status &= ~ACL_RDST;

            return et4000->acl.status;

        case 0x80:
            return et4000->acl.internal.pattern_addr & 0xff;
        case 0x81:
            return et4000->acl.internal.pattern_addr >> 8;
        case 0x82:
            return et4000->acl.internal.pattern_addr >> 16;
        case 0x83:
            return et4000->acl.internal.pattern_addr >> 24;
        case 0x84:
            return et4000->acl.internal.source_addr & 0xff;
        case 0x85:
            return et4000->acl.internal.source_addr >> 8;
        case 0x86:
            return et4000->acl.internal.source_addr >> 16;
        case 0x87:
            return et4000->acl.internal.source_addr >> 24;
        case 0x88:
            return et4000->acl.internal.pattern_off & 0xff;
        case 0x89:
            return et4000->acl.internal.pattern_off >> 8;
        case 0x8a:
            return et4000->acl.internal.source_off & 0xff;
        case 0x8b:
            return et4000->acl.internal.source_off >> 8;
        case 0x8c:
            return et4000->acl.internal.dest_off & 0xff;
        case 0x8d:
            return et4000->acl.internal.dest_off >> 8;
        case 0x8e:
            if (et4000->rev >= ET4000W32P_REVB)
                return et4000->acl.internal.pixel_depth;

            return et4000->acl.internal.vbus;
        case 0x8f:
            return et4000->acl.internal.xy_dir;
        case 0x90:
            return et4000->acl.internal.pattern_wrap;
        case 0x92:
            return et4000->acl.internal.source_wrap;
        case 0x98:
            return et4000->acl.internal.count_x & 0xff;
        case 0x99:
            return et4000->acl.internal.count_x >> 8;
        case 0x9a:
            return et4000->acl.internal.count_y & 0xff;
        case 0x9b:
            return et4000->acl.internal.count_y >> 8;
        case 0x9c:
            return et4000->acl.internal.ctrl_routing;
        case 0x9d:
            return et4000->acl.internal.ctrl_reload;
        case 0x9e:
            return et4000->acl.internal.rop_bg;
        case 0x9f:
            return et4000->acl.internal.rop_fg;
        case 0xa0:
            return et4000->acl.internal.dest_addr & 0xff;
        case 0xa1:
            return et4000->acl.internal.dest_addr >> 8;
        case 0xa2:
            return et4000->acl.internal.dest_addr >> 16;
        case 0xa3:
            return et4000->acl.internal.dest_addr >> 24;

        case 0xa4 ... 0xa7:
            return et4000->acl.internal.mix_addr >> ((reg & 3) << 3);
        case 0xa8:
        case 0xa9:
            return et4000->acl.internal.mix_off >> ((reg & 1) << 3);
        case 0xaa:
        case 0xab:
            return et4000->acl.internal.error >> ((reg & 1) << 3);
        case 0xac:
        case 0xad:
            return et4000->acl.internal.dmin >> ((reg & 1) << 3);
        case 0xae:
        case 0xaf:
            return et4000->acl.internal.dmaj >> ((reg & 1) << 3);

        default:
            break;
    }

    return 0xff;
}

/* A byte of the accelerator's result for the CPU. */
static uint8_t
et4000w32_accel_read(et4000w32p_t *et4000)
{
    uint8_t temp = 0xff;

    if (et4000->acl.cpu_dat_pos) {
        et4000->acl.cpu_dat_pos--;
        temp = et4000->acl.cpu_dat & 0xff;
        et4000->acl.cpu_dat >>= 8;
    }
    if ((et4000->acl.queued.ctrl_routing & 0x40) && !et4000->acl.cpu_dat_pos && !(et4000->acl.internal.ctrl_routing & 3))
        et4000w32p_blit(4, ~0, 0, 0, et4000);

    return temp;
}

static void
et4000w32p_mmu_write(uint32_t addr, uint8_t val, void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;
    svga_t       *svga   = &et4000->svga;
    uint32_t      at;

    if ((addr & 0x6000) == 0x6000) {
        /* The registers are only in the last 256 bytes */
        if ((addr & 0xff00) == 0xff00)
            et4000w32_reg_write(et4000, addr & 0xff, val);
        return;
    }

    et4000->bank = (addr >> 13) & 3;
    if (et4000->mmu.ctrl & (1 << et4000->bank)) {
        et4000w32p_accel_write_mmu(et4000, addr & 0x1fff, val, et4000->bank);
        return;
    }
    at = (addr & 0x1fff) + et4000w32_mmu_base(et4000, et4000->bank);
    if (at < svga->vram_max) {
        svga->vram[at]              = val;
        svga->changedvram[at >> 12] = svga->monitor->mon_changeframecount;
    }
}

static uint8_t
et4000w32p_mmu_read(uint32_t addr, void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;
    const svga_t *svga   = &et4000->svga;
    uint32_t      at;

    if ((addr & 0x6000) == 0x6000)
        return ((addr & 0xff00) == 0xff00) ? et4000w32_reg_read(et4000, addr & 0xff) : 0xff;

    et4000->bank = (addr >> 13) & 3;
    if (et4000->mmu.ctrl & (1 << et4000->bank))
        return et4000w32_accel_read(et4000);
    at = (addr & 0x1fff) + et4000w32_mmu_base(et4000, et4000->bank);
    return (at < svga->vram_max) ? svga->vram[at] : 0xff;
}

static void
et4000w32_blit_start(et4000w32p_t *et4000)
{
    et4000->acl.x_count = et4000->acl.internal.count_x;
    et4000->acl.y_count = et4000->acl.internal.count_y;

    /* Reload control: go on from where the last operation left off. */
    if (et4000->acl.internal.ctrl_reload & 2)
        et4000->acl.internal.pattern_addr = et4000->acl.pattern_addr + et4000->acl.pattern_x;
    if (et4000->acl.internal.ctrl_reload & 1)
        et4000->acl.internal.source_addr = et4000->acl.source_addr + et4000->acl.source_x;

    et4000->acl.pattern_addr = et4000->acl.internal.pattern_addr;
    et4000->acl.source_addr  = et4000->acl.internal.source_addr;
    et4000->acl.dest_addr    = et4000->acl.internal.dest_addr;
    et4000->acl.dest_back    = et4000->acl.dest_addr;
    et4000->acl.pattern_x = et4000->acl.source_x = et4000->acl.pattern_y = et4000->acl.source_y = 0;

    et4000->acl.status |= ACL_XYST;
    et4000->acl.status &= ~ACL_SSO;

    if (!(et4000->acl.internal.ctrl_routing & 7) || (et4000->acl.internal.ctrl_routing & 4))
        et4000->acl.status |= ACL_SSO;

    if (et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7]) {
        et4000->acl.pattern_x = et4000->acl.pattern_addr & et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7];
        et4000->acl.pattern_addr &= ~et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7];
    }
    et4000->acl.pattern_back = et4000->acl.pattern_addr;

    if (!(et4000->acl.internal.pattern_wrap & 0x40)) {
        if ((et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7] + 1) == 0x00) /*This is to avoid a division by zero crash*/
            et4000->acl.pattern_y = (et4000->acl.pattern_addr / (0x7f + 1)) & (et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7] - 1);
        else
            et4000->acl.pattern_y = (et4000->acl.pattern_addr / (et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7] + 1)) & (et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7] - 1);
        et4000->acl.pattern_back &= ~(((et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7] + 1) * et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7]) - 1);
    }
    et4000->acl.pattern_x_back = et4000->acl.pattern_x;

    if (et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7]) {
        et4000->acl.source_x = et4000->acl.source_addr & et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7];
        et4000->acl.source_addr &= ~et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7];
    }
    et4000->acl.source_back = et4000->acl.source_addr;

    if (!(et4000->acl.internal.source_wrap & 0x40)) {
        if ((et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7] + 1) == 0x00) /*This is to avoid a division by zero crash*/
            et4000->acl.source_y = (et4000->acl.source_addr / (0x7f + 1)) & (et4000w32_wrap_y[(et4000->acl.internal.source_wrap >> 4) & 7] - 1);
        else
            et4000->acl.source_y = (et4000->acl.source_addr / (et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7] + 1)) & (et4000w32_wrap_y[(et4000->acl.internal.source_wrap >> 4) & 7] - 1);
        et4000->acl.source_back &= ~(((et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7] + 1) * et4000w32_wrap_y[(et4000->acl.internal.source_wrap >> 4) & 7]) - 1);
    }
    et4000->acl.source_x_back = et4000->acl.source_x;

    /* Beige: the VGA core takes the pattern's row from its address alone, as the data book has it (5.9.14). */
    if (et4000->core)
        return;

    if ((et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7] == 7) && !(et4000->acl.internal.ctrl_routing & 0x37) && (et4000->acl.internal.rop_fg == 0x5a)) {
        if ((et4000->acl.internal.count_y > 0) && (et4000->acl.pattern_y > 0)) {
            if (et4000->acl.pattern_addr == et4000->acl.pattern_back)
                et4000->acl.pattern_y = 0;
            else {
                et4000->acl.pattern_y = (et4000->acl.pattern_addr - et4000->acl.pattern_back) & 0x70;
                et4000->acl.pattern_y >>= 4;
            }
        }
    } else if ((et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7] == 15) && !(et4000->acl.internal.ctrl_routing & 0x37) && (et4000->acl.internal.rop_fg == 0x5a)) {
        if ((et4000->acl.internal.count_y > 0) && (et4000->acl.pattern_y > 0)) {
            if (et4000->acl.pattern_addr == et4000->acl.pattern_back)
                et4000->acl.pattern_y = 0;
            else {
                et4000->acl.pattern_y = (et4000->acl.pattern_addr - et4000->acl.pattern_back) & 0xf0;
                et4000->acl.pattern_y >>= 5;
            }
        }
    }
}

static void
et4000w32p_blit_start(et4000w32p_t *et4000)
{
    et4000->acl.x_count = et4000->acl.internal.count_x;
    et4000->acl.y_count = et4000->acl.internal.count_y;

    if (!(et4000->acl.queued.xy_dir & 0x20))
        et4000->acl.internal.error = et4000->acl.internal.dmaj / 2;

    et4000->acl.pattern_addr   = et4000->acl.internal.pattern_addr;
    et4000->acl.source_addr    = et4000->acl.internal.source_addr;
    et4000->acl.mix_addr       = et4000->acl.internal.mix_addr;
    et4000->acl.mix_back       = et4000->acl.mix_addr;
    et4000->acl.dest_addr      = et4000->acl.internal.dest_addr;
    et4000->acl.dest_back      = et4000->acl.dest_addr;
    et4000->acl.internal.pos_x = et4000->acl.internal.pos_y = 0;
    et4000->acl.pattern_x = et4000->acl.source_x = et4000->acl.pattern_y = et4000->acl.source_y = 0;
    et4000->acl.status |= ACL_XYST;

    et4000w32_log("ACL status XYST set\n");
    if ((!(et4000->acl.internal.ctrl_routing & 7) || (et4000->acl.internal.ctrl_routing & 4)) && !(et4000->acl.internal.ctrl_routing & 0x40))
        et4000->acl.status |= ACL_SSO;

    if (et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7]) {
        et4000->acl.pattern_x = et4000->acl.pattern_addr & et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7];
        et4000->acl.pattern_addr &= ~et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7];
    }
    et4000->acl.pattern_back = et4000->acl.pattern_addr;
    if (!(et4000->acl.internal.pattern_wrap & 0x40)) {
        et4000->acl.pattern_y = (et4000->acl.pattern_addr / (((et4000->acl.internal.pattern_wrap & 7) == 7) ? 0x80 : (et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7] + 1))) & (et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7] - 1);
        et4000->acl.pattern_back &= ~(((et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7] + 1) * et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7]) - 1);
    }
    et4000->acl.pattern_x_back = et4000->acl.pattern_x;

    if (et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7]) {
        et4000->acl.source_x = et4000->acl.source_addr & et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7];
        et4000->acl.source_addr &= ~et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7];
    }
    et4000->acl.source_back = et4000->acl.source_addr;

    if (!(et4000->acl.internal.source_wrap & 0x40)) {
        et4000->acl.source_y = (et4000->acl.source_addr / (((et4000->acl.internal.source_wrap & 7) == 7) ? 0x80 : (et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7] + 1))) & (et4000w32_wrap_y[(et4000->acl.internal.source_wrap >> 4) & 7] - 1);
        et4000->acl.source_back &= ~(((et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7] + 1) * et4000w32_wrap_y[(et4000->acl.internal.source_wrap >> 4) & 7]) - 1);
    }
    et4000->acl.source_x_back = et4000->acl.source_x;

    et4000w32_max_x[2] = (et4000->acl.internal.pixel_depth == 0x20) ? 3 : 4;

    et4000->acl.internal.count_x += (et4000->acl.internal.pixel_depth >> 4) & 3;
    et4000->acl.x_count = et4000->acl.internal.count_x;
    et4000->acl.cpu_dat_pos = 0;
    et4000->acl.cpu_dat     = 0;

    et4000->acl.pix_pos = 0;
}

static void
et4000w32_incx(int c, et4000w32p_t *et4000)
{
    et4000->acl.dest_addr += c;
    et4000->acl.pattern_x += c;
    et4000->acl.source_x += c;
    et4000->acl.mix_addr += c;
    if (et4000->acl.pattern_x >= et4000w32_max_x[et4000->acl.internal.pattern_wrap & 7])
        et4000->acl.pattern_x -= et4000w32_max_x[et4000->acl.internal.pattern_wrap & 7];
    if (et4000->acl.source_x >= et4000w32_max_x[et4000->acl.internal.source_wrap & 7])
        et4000->acl.source_x -= et4000w32_max_x[et4000->acl.internal.source_wrap & 7];
}

static void
et4000w32_decx(int c, et4000w32p_t *et4000)
{
    et4000->acl.dest_addr -= c;
    et4000->acl.pattern_x -= c;
    et4000->acl.source_x -= c;
    et4000->acl.mix_addr -= c;
    if (et4000->acl.pattern_x < 0)
        et4000->acl.pattern_x += et4000w32_max_x[et4000->acl.internal.pattern_wrap & 7];
    if (et4000->acl.source_x < 0)
        et4000->acl.source_x += et4000w32_max_x[et4000->acl.internal.source_wrap & 7];
}

static void
et4000w32_incy(et4000w32p_t *et4000)
{
    et4000->acl.pattern_addr += et4000->acl.internal.pattern_off + 1;
    et4000->acl.source_addr += et4000->acl.internal.source_off + 1;
    et4000->acl.mix_addr += et4000->acl.internal.mix_off + 1;
    et4000->acl.dest_addr += et4000->acl.internal.dest_off + 1;
    et4000->acl.pattern_y++;
    if (et4000->acl.pattern_y == et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7]) {
        et4000->acl.pattern_y    = 0;
        et4000->acl.pattern_addr = et4000->acl.pattern_back;
    }
    et4000->acl.source_y++;
    if (et4000->acl.source_y == et4000w32_wrap_y[(et4000->acl.internal.source_wrap >> 4) & 7]) {
        et4000->acl.source_y    = 0;
        et4000->acl.source_addr = et4000->acl.source_back;
    }
}

static void
et4000w32_decy(et4000w32p_t *et4000)
{
    et4000->acl.pattern_addr -= et4000->acl.internal.pattern_off + 1;
    et4000->acl.source_addr -= et4000->acl.internal.source_off + 1;
    et4000->acl.mix_addr -= et4000->acl.internal.mix_off + 1;
    et4000->acl.dest_addr -= et4000->acl.internal.dest_off + 1;
    et4000->acl.pattern_y--;
    if ((et4000->acl.pattern_y < 0) && !(et4000->acl.internal.pattern_wrap & 0x40)) {
        et4000->acl.pattern_y    = et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7] - 1;
        et4000->acl.pattern_addr = et4000->acl.pattern_back + ((et4000w32_wrap_x[et4000->acl.internal.pattern_wrap & 7] + 1) * (et4000w32_wrap_y[(et4000->acl.internal.pattern_wrap >> 4) & 7] - 1));
    }
    et4000->acl.source_y--;
    if ((et4000->acl.source_y < 0) && !(et4000->acl.internal.source_wrap & 0x40)) {
        et4000->acl.source_y    = et4000w32_wrap_y[(et4000->acl.internal.source_wrap >> 4) & 7] - 1;
        et4000->acl.source_addr = et4000->acl.source_back + ((et4000w32_wrap_x[et4000->acl.internal.source_wrap & 7] + 1) * (et4000w32_wrap_y[(et4000->acl.internal.source_wrap >> 4) & 7] - 1));
    }
}

#define ROPMIX(R, D, P, S, out)                    \
    {                                              \
        switch (R) {                               \
            case 0x00:                             \
                out = 0;                           \
                break;                             \
            case 0x01:                             \
                out = ~(D | (P | S));              \
                break;                             \
            case 0x02:                             \
                out = D & ~(P | S);                \
                break;                             \
            case 0x03:                             \
                out = ~(P | S);                    \
                break;                             \
            case 0x04:                             \
                out = S & ~(D | P);                \
                break;                             \
            case 0x05:                             \
                out = ~(D | P);                    \
                break;                             \
            case 0x06:                             \
                out = ~(P | ~(D ^ S));             \
                break;                             \
            case 0x07:                             \
                out = ~(P | (D & S));              \
                break;                             \
            case 0x08:                             \
                out = S & (D & ~P);                \
                break;                             \
            case 0x09:                             \
                out = ~(P | (D ^ S));              \
                break;                             \
            case 0x0a:                             \
                out = D & ~P;                      \
                break;                             \
            case 0x0b:                             \
                out = ~(P | (S & ~D));             \
                break;                             \
            case 0x0c:                             \
                out = S & ~P;                      \
                break;                             \
            case 0x0d:                             \
                out = ~(P | (D & ~S));             \
                break;                             \
            case 0x0e:                             \
                out = ~(P | ~(D | S));             \
                break;                             \
            case 0x0f:                             \
                out = ~P;                          \
                break;                             \
            case 0x10:                             \
                out = P & ~(D | S);                \
                break;                             \
            case 0x11:                             \
                out = ~(D | S);                    \
                break;                             \
            case 0x12:                             \
                out = ~(S | ~(D ^ P));             \
                break;                             \
            case 0x13:                             \
                out = ~(S | (D & P));              \
                break;                             \
            case 0x14:                             \
                out = ~(D | ~(P ^ S));             \
                break;                             \
            case 0x15:                             \
                out = ~(D | (P & S));              \
                break;                             \
            case 0x16:                             \
                out = P ^ (S ^ (D & ~(P & S)));    \
                break;                             \
            case 0x17:                             \
                out = ~(S ^ ((S ^ P) & (D ^ S)));  \
                break;                             \
            case 0x18:                             \
                out = (S ^ P) & (P ^ D);           \
                break;                             \
            case 0x19:                             \
                out = ~(S ^ (D & ~(P & S)));       \
                break;                             \
            case 0x1a:                             \
                out = P ^ (D | (S & P));           \
                break;                             \
            case 0x1b:                             \
                out = ~(S ^ (D & (P ^ S)));        \
                break;                             \
            case 0x1c:                             \
                out = P ^ (S | (D & P));           \
                break;                             \
            case 0x1d:                             \
                out = ~(D ^ (S & (P ^ D)));        \
                break;                             \
            case 0x1e:                             \
                out = P ^ (D | S);                 \
                break;                             \
            case 0x1f:                             \
                out = ~(P & (D | S));              \
                break;                             \
            case 0x20:                             \
                out = D & (P & ~S);                \
                break;                             \
            case 0x21:                             \
                out = ~(S | (D ^ P));              \
                break;                             \
            case 0x22:                             \
                out = D & ~S;                      \
                break;                             \
            case 0x23:                             \
                out = ~(S | (P & ~D));             \
                break;                             \
            case 0x24:                             \
                out = (S ^ P) & (D ^ S);           \
                break;                             \
            case 0x25:                             \
                out = ~(P ^ (D & ~(S & P)));       \
                break;                             \
            case 0x26:                             \
                out = S ^ (D | (P & S));           \
                break;                             \
            case 0x27:                             \
                out = S ^ (D | ~(P ^ S));          \
                break;                             \
            case 0x28:                             \
                out = D & (P ^ S);                 \
                break;                             \
            case 0x29:                             \
                out = ~(P ^ (S ^ (D | (P & S))));  \
                break;                             \
            case 0x2a:                             \
                out = D & ~(P & S);                \
                break;                             \
            case 0x2b:                             \
                out = ~(S ^ ((S ^ P) & (P ^ D)));  \
                break;                             \
            case 0x2c:                             \
                out = S ^ (P & (D | S));           \
                break;                             \
            case 0x2d:                             \
                out = P ^ (S | ~D);                \
                break;                             \
            case 0x2e:                             \
                out = P ^ (S | (D ^ P));           \
                break;                             \
            case 0x2f:                             \
                out = ~(P & (S | ~D));             \
                break;                             \
            case 0x30:                             \
                out = P & ~S;                      \
                break;                             \
            case 0x31:                             \
                out = ~(S | (D & ~P));             \
                break;                             \
            case 0x32:                             \
                out = S ^ (D | (P | S));           \
                break;                             \
            case 0x33:                             \
                out = ~S;                          \
                break;                             \
            case 0x34:                             \
                out = S ^ (P | (D & S));           \
                break;                             \
            case 0x35:                             \
                out = S ^ (P | ~(D ^ S));          \
                break;                             \
            case 0x36:                             \
                out = S ^ (D | P);                 \
                break;                             \
            case 0x37:                             \
                out = ~(S & (D | P));              \
                break;                             \
            case 0x38:                             \
                out = P ^ (S & (D | P));           \
                break;                             \
            case 0x39:                             \
                out = S ^ (P | ~D);                \
                break;                             \
            case 0x3a:                             \
                out = S ^ (P | (D ^ S));           \
                break;                             \
            case 0x3b:                             \
                out = ~(S & (P | ~D));             \
                break;                             \
            case 0x3c:                             \
                out = P ^ S;                       \
                break;                             \
            case 0x3d:                             \
                out = S ^ (P | ~(D | S));          \
                break;                             \
            case 0x3e:                             \
                out = S ^ (P | (D & ~S));          \
                break;                             \
            case 0x3f:                             \
                out = ~(P & S);                    \
                break;                             \
            case 0x40:                             \
                out = P & (S & ~D);                \
                break;                             \
            case 0x41:                             \
                out = ~(D | (P ^ S));              \
                break;                             \
            case 0x42:                             \
                out = (S ^ D) & (P ^ D);           \
                break;                             \
            case 0x43:                             \
                out = ~(S ^ (P & ~(D & S)));       \
                break;                             \
            case 0x44:                             \
                out = S & ~D;                      \
                break;                             \
            case 0x45:                             \
                out = ~(D | (P & ~S));             \
                break;                             \
            case 0x46:                             \
                out = D ^ (S | (P & D));           \
                break;                             \
            case 0x47:                             \
                out = ~(P ^ (S & (D ^ P)));        \
                break;                             \
            case 0x48:                             \
                out = S & (D ^ P);                 \
                break;                             \
            case 0x49:                             \
                out = ~(P ^ (D ^ (S | (P & D))));  \
                break;                             \
            case 0x4a:                             \
                out = D ^ (P & (S | D));           \
                break;                             \
            case 0x4b:                             \
                out = P ^ (D | ~S);                \
                break;                             \
            case 0x4c:                             \
                out = S & ~(D & P);                \
                break;                             \
            case 0x4d:                             \
                out = ~(S ^ ((S ^ P) | (D ^ S)));  \
                break;                             \
            case 0x4e:                             \
                out = P ^ (D | (S ^ P));           \
                break;                             \
            case 0x4f:                             \
                out = ~(P & (D | ~S));             \
                break;                             \
            case 0x50:                             \
                out = P & ~D;                      \
                break;                             \
            case 0x51:                             \
                out = ~(D | (S & ~P));             \
                break;                             \
            case 0x52:                             \
                out = D ^ (P | (S & D));           \
                break;                             \
            case 0x53:                             \
                out = ~(S ^ (P & (D ^ S)));        \
                break;                             \
            case 0x54:                             \
                out = ~(D | ~(P | S));             \
                break;                             \
            case 0x55:                             \
                out = ~D;                          \
                break;                             \
            case 0x56:                             \
                out = D ^ (P | S);                 \
                break;                             \
            case 0x57:                             \
                out = ~(D & (P | S));              \
                break;                             \
            case 0x58:                             \
                out = P ^ (D & (S | P));           \
                break;                             \
            case 0x59:                             \
                out = D ^ (P | ~S);                \
                break;                             \
            case 0x5a:                             \
                out = D ^ P;                       \
                break;                             \
            case 0x5b:                             \
                out = D ^ (P | ~(S | D));          \
                break;                             \
            case 0x5c:                             \
                out = D ^ (P | (S ^ D));           \
                break;                             \
            case 0x5d:                             \
                out = ~(D & (P | ~S));             \
                break;                             \
            case 0x5e:                             \
                out = D ^ (P | (S & ~D));          \
                break;                             \
            case 0x5f:                             \
                out = ~(D & P);                    \
                break;                             \
            case 0x60:                             \
                out = P & (D ^ S);                 \
                break;                             \
            case 0x61:                             \
                out = ~(D ^ (S ^ (P | (D & S))));  \
                break;                             \
            case 0x62:                             \
                out = D ^ (S & (P | D));           \
                break;                             \
            case 0x63:                             \
                out = S ^ (D | ~P);                \
                break;                             \
            case 0x64:                             \
                out = S ^ (D & (P | S));           \
                break;                             \
            case 0x65:                             \
                out = D ^ (S | ~P);                \
                break;                             \
            case 0x66:                             \
                out = D ^ S;                       \
                break;                             \
            case 0x67:                             \
                out = S ^ (D | ~(P | S));          \
                break;                             \
            case 0x68:                             \
                out = ~(D ^ (S ^ (P | ~(D | S)))); \
                break;                             \
            case 0x69:                             \
                out = ~(P ^ (D ^ S));              \
                break;                             \
            case 0x6a:                             \
                out = D ^ (P & S);                 \
                break;                             \
            case 0x6b:                             \
                out = ~(P ^ (S ^ (D & (P | S))));  \
                break;                             \
            case 0x6c:                             \
                out = S ^ (D & P);                 \
                break;                             \
            case 0x6d:                             \
                out = ~(P ^ (D ^ (S & (P | D))));  \
                break;                             \
            case 0x6e:                             \
                out = S ^ (D & (P | ~S));          \
                break;                             \
            case 0x6f:                             \
                out = ~(P & ~(D ^ S));             \
                break;                             \
            case 0x70:                             \
                out = P & ~(D & S);                \
                break;                             \
            case 0x71:                             \
                out = ~(S ^ ((S ^ D) & (P ^ D)));  \
                break;                             \
            case 0x72:                             \
                out = S ^ (D | (P ^ S));           \
                break;                             \
            case 0x73:                             \
                out = ~(S & (D | ~P));             \
                break;                             \
            case 0x74:                             \
                out = D ^ (S | (P ^ D));           \
                break;                             \
            case 0x75:                             \
                out = ~(D & (S | ~P));             \
                break;                             \
            case 0x76:                             \
                out = S ^ (D | (P & ~S));          \
                break;                             \
            case 0x77:                             \
                out = ~(D & S);                    \
                break;                             \
            case 0x78:                             \
                out = P ^ (D & S);                 \
                break;                             \
            case 0x79:                             \
                out = ~(D ^ (S ^ (P & (D | S))));  \
                break;                             \
            case 0x7a:                             \
                out = D ^ (P & (S | ~D));          \
                break;                             \
            case 0x7b:                             \
                out = ~(S & ~(D ^ P));             \
                break;                             \
            case 0x7c:                             \
                out = S ^ (P & (D | ~S));          \
                break;                             \
            case 0x7d:                             \
                out = ~(D & ~(P ^ S));             \
                break;                             \
            case 0x7e:                             \
                out = (S ^ P) | (D ^ S);           \
                break;                             \
            case 0x7f:                             \
                out = ~(D & (P & S));              \
                break;                             \
            case 0x80:                             \
                out = D & (P & S);                 \
                break;                             \
            case 0x81:                             \
                out = ~((S ^ P) | (D ^ S));        \
                break;                             \
            case 0x82:                             \
                out = D & ~(P ^ S);                \
                break;                             \
            case 0x83:                             \
                out = ~(S ^ (P & (D | ~S)));       \
                break;                             \
            case 0x84:                             \
                out = S & ~(D ^ P);                \
                break;                             \
            case 0x85:                             \
                out = ~(P ^ (D & (S | ~P)));       \
                break;                             \
            case 0x86:                             \
                out = D ^ (S ^ (P & (D | S)));     \
                break;                             \
            case 0x87:                             \
                out = ~(P ^ (D & S));              \
                break;                             \
            case 0x88:                             \
                out = D & S;                       \
                break;                             \
            case 0x89:                             \
                out = ~(S ^ (D | (P & ~S)));       \
                break;                             \
            case 0x8a:                             \
                out = D & (S | ~P);                \
                break;                             \
            case 0x8b:                             \
                out = ~(D ^ (S | (P ^ D)));        \
                break;                             \
            case 0x8c:                             \
                out = S & (D | ~P);                \
                break;                             \
            case 0x8d:                             \
                out = ~(S ^ (D | (P ^ S)));        \
                break;                             \
            case 0x8e:                             \
                out = S ^ ((S ^ D) & (P ^ D));     \
                break;                             \
            case 0x8f:                             \
                out = ~(P & ~(D & S));             \
                break;                             \
            case 0x90:                             \
                out = P & ~(D ^ S);                \
                break;                             \
            case 0x91:                             \
                out = ~(S ^ (D & (P | ~S)));       \
                break;                             \
            case 0x92:                             \
                out = D ^ (P ^ (S & (D | P)));     \
                break;                             \
            case 0x93:                             \
                out = ~(S ^ (P & D));              \
                break;                             \
            case 0x94:                             \
                out = P ^ (S ^ (D & (P | S)));     \
                break;                             \
            case 0x95:                             \
                out = ~(D ^ (P & S));              \
                break;                             \
            case 0x96:                             \
                out = D ^ (P ^ S);                 \
                break;                             \
            case 0x97:                             \
                out = P ^ (S ^ (D | ~(P | S)));    \
                break;                             \
            case 0x98:                             \
                out = ~(S ^ (D | ~(P | S)));       \
                break;                             \
            case 0x99:                             \
                out = ~(D ^ S);                    \
                break;                             \
            case 0x9a:                             \
                out = D ^ (P & ~S);                \
                break;                             \
            case 0x9b:                             \
                out = ~(S ^ (D & (P | S)));        \
                break;                             \
            case 0x9c:                             \
                out = S ^ (P & ~D);                \
                break;                             \
            case 0x9d:                             \
                out = ~(D ^ (S & (P | D)));        \
                break;                             \
            case 0x9e:                             \
                out = D ^ (S ^ (P | (D & S)));     \
                break;                             \
            case 0x9f:                             \
                out = ~(P & (D ^ S));              \
                break;                             \
            case 0xa0:                             \
                out = D & P;                       \
                break;                             \
            case 0xa1:                             \
                out = ~(P ^ (D | (S & ~P)));       \
                break;                             \
            case 0xa2:                             \
                out = D & (P | ~S);                \
                break;                             \
            case 0xa3:                             \
                out = ~(D ^ (P | (S ^ D)));        \
                break;                             \
            case 0xa4:                             \
                out = ~(P ^ (D | ~(S | P)));       \
                break;                             \
            case 0xa5:                             \
                out = ~(P ^ D);                    \
                break;                             \
            case 0xa6:                             \
                out = D ^ (S & ~P);                \
                break;                             \
            case 0xa7:                             \
                out = ~(P ^ (D & (S | P)));        \
                break;                             \
            case 0xa8:                             \
                out = D & (P | S);                 \
                break;                             \
            case 0xa9:                             \
                out = ~(D ^ (P | S));              \
                break;                             \
            case 0xaa:                             \
                out = D;                           \
                break;                             \
            case 0xab:                             \
                out = D | ~(P | S);                \
                break;                             \
            case 0xac:                             \
                out = S ^ (P & (D ^ S));           \
                break;                             \
            case 0xad:                             \
                out = ~(D ^ (P | (S & D)));        \
                break;                             \
            case 0xae:                             \
                out = D | (S & ~P);                \
                break;                             \
            case 0xaf:                             \
                out = D | ~P;                      \
                break;                             \
            case 0xb0:                             \
                out = P & (D | ~S);                \
                break;                             \
            case 0xb1:                             \
                out = ~(P ^ (D | (S ^ P)));        \
                break;                             \
            case 0xb2:                             \
                out = S ^ ((S ^ P) | (D ^ S));     \
                break;                             \
            case 0xb3:                             \
                out = ~(S & ~(D & P));             \
                break;                             \
            case 0xb4:                             \
                out = P ^ (S & ~D);                \
                break;                             \
            case 0xb5:                             \
                out = ~(D ^ (P & (S | D)));        \
                break;                             \
            case 0xb6:                             \
                out = D ^ (P ^ (S | (D & P)));     \
                break;                             \
            case 0xb7:                             \
                out = ~(S & (D ^ P));              \
                break;                             \
            case 0xb8:                             \
                out = P ^ (S & (D ^ P));           \
                break;                             \
            case 0xb9:                             \
                out = ~(D ^ (S | (P & D)));        \
                break;                             \
            case 0xba:                             \
                out = D | (P & ~S);                \
                break;                             \
            case 0xbb:                             \
                out = D | ~S;                      \
                break;                             \
            case 0xbc:                             \
                out = S ^ (P & ~(D & S));          \
                break;                             \
            case 0xbd:                             \
                out = ~((S ^ D) & (P ^ D));        \
                break;                             \
            case 0xbe:                             \
                out = D | (P ^ S);                 \
                break;                             \
            case 0xbf:                             \
                out = D | ~(P & S);                \
                break;                             \
            case 0xc0:                             \
                out = P & S;                       \
                break;                             \
            case 0xc1:                             \
                out = ~(S ^ (P | (D & ~S)));       \
                break;                             \
            case 0xc2:                             \
                out = ~(S ^ (P | ~(D | S)));       \
                break;                             \
            case 0xc3:                             \
                out = ~(P ^ S);                    \
                break;                             \
            case 0xc4:                             \
                out = S & (P | ~D);                \
                break;                             \
            case 0xc5:                             \
                out = ~(S ^ (P | (D ^ S)));        \
                break;                             \
            case 0xc6:                             \
                out = S ^ (D & ~P);                \
                break;                             \
            case 0xc7:                             \
                out = ~(P ^ (S & (D | P)));        \
                break;                             \
            case 0xc8:                             \
                out = S & (D | P);                 \
                break;                             \
            case 0xc9:                             \
                out = ~(S ^ (P | D));              \
                break;                             \
            case 0xca:                             \
                out = D ^ (P & (S ^ D));           \
                break;                             \
            case 0xcb:                             \
                out = ~(S ^ (P | (D & S)));        \
                break;                             \
            case 0xcc:                             \
                out = S;                           \
                break;                             \
            case 0xcd:                             \
                out = S | ~(D | P);                \
                break;                             \
            case 0xce:                             \
                out = S | (D & ~P);                \
                break;                             \
            case 0xcf:                             \
                out = S | ~P;                      \
                break;                             \
            case 0xd0:                             \
                out = P & (S | ~D);                \
                break;                             \
            case 0xd1:                             \
                out = ~(P ^ (S | (D ^ P)));        \
                break;                             \
            case 0xd2:                             \
                out = P ^ (D & ~S);                \
                break;                             \
            case 0xd3:                             \
                out = ~(S ^ (P & (D | S)));        \
                break;                             \
            case 0xd4:                             \
                out = S ^ ((S ^ P) & (P ^ D));     \
                break;                             \
            case 0xd5:                             \
                out = ~(D & ~(P & S));             \
                break;                             \
            case 0xd6:                             \
                out = P ^ (S ^ (D | (P & S)));     \
                break;                             \
            case 0xd7:                             \
                out = ~(D & (P ^ S));              \
                break;                             \
            case 0xd8:                             \
                out = P ^ (D & (S ^ P));           \
                break;                             \
            case 0xd9:                             \
                out = ~(S ^ (D | (P & S)));        \
                break;                             \
            case 0xda:                             \
                out = D ^ (P & ~(S & D));          \
                break;                             \
            case 0xdb:                             \
                out = ~((S ^ P) & (D ^ S));        \
                break;                             \
            case 0xdc:                             \
                out = S | (P & ~D);                \
                break;                             \
            case 0xdd:                             \
                out = S | ~D;                      \
                break;                             \
            case 0xde:                             \
                out = S | (D ^ P);                 \
                break;                             \
            case 0xdf:                             \
                out = S | ~(D & P);                \
                break;                             \
            case 0xe0:                             \
                out = P & (D | S);                 \
                break;                             \
            case 0xe1:                             \
                out = ~(P ^ (D | S));              \
                break;                             \
            case 0xe2:                             \
                out = D ^ (S & (P ^ D));           \
                break;                             \
            case 0xe3:                             \
                out = ~(P ^ (S | (D & P)));        \
                break;                             \
            case 0xe4:                             \
                out = S ^ (D & (P ^ S));           \
                break;                             \
            case 0xe5:                             \
                out = ~(P ^ (D | (S & P)));        \
                break;                             \
            case 0xe6:                             \
                out = S ^ (D & ~(P & S));          \
                break;                             \
            case 0xe7:                             \
                out = ~((S ^ P) & (P ^ D));        \
                break;                             \
            case 0xe8:                             \
                out = S ^ ((S ^ P) & (D ^ S));     \
                break;                             \
            case 0xe9:                             \
                out = ~(D ^ (S ^ (P & ~(D & S)))); \
                break;                             \
            case 0xea:                             \
                out = D | (P & S);                 \
                break;                             \
            case 0xeb:                             \
                out = D | ~(P ^ S);                \
                break;                             \
            case 0xec:                             \
                out = S | (D & P);                 \
                break;                             \
            case 0xed:                             \
                out = S | ~(D ^ P);                \
                break;                             \
            case 0xee:                             \
                out = D | S;                       \
                break;                             \
            case 0xef:                             \
                out = S | (D | ~P);                \
                break;                             \
            case 0xf0:                             \
                out = P;                           \
                break;                             \
            case 0xf1:                             \
                out = P | ~(D | S);                \
                break;                             \
            case 0xf2:                             \
                out = P | (D & ~S);                \
                break;                             \
            case 0xf3:                             \
                out = P | ~S;                      \
                break;                             \
            case 0xf4:                             \
                out = P | (S & ~D);                \
                break;                             \
            case 0xf5:                             \
                out = P | ~D;                      \
                break;                             \
            case 0xf6:                             \
                out = P | (D ^ S);                 \
                break;                             \
            case 0xf7:                             \
                out = P | ~(D & S);                \
                break;                             \
            case 0xf8:                             \
                out = P | (D & S);                 \
                break;                             \
            case 0xf9:                             \
                out = P | ~(D ^ S);                \
                break;                             \
            case 0xfa:                             \
                out = D | P;                       \
                break;                             \
            case 0xfb:                             \
                out = D | (P | ~S);                \
                break;                             \
            case 0xfc:                             \
                out = P | S;                       \
                break;                             \
            case 0xfd:                             \
                out = P | (S | ~D);                \
                break;                             \
            case 0xfe:                             \
                out = D | (P | S);                 \
                break;                             \
            case 0xff:                             \
                out = ~0;                          \
                break;                             \
        }                                          \
    }

static void
et4000w32_blit(int count, int cpu_input, uint32_t src_dat, uint32_t mix_dat, et4000w32p_t *et4000)
{
    svga_t *svga = &et4000->svga;
    uint8_t pattern;
    uint8_t source;
    uint8_t dest;
    uint8_t rop;
    uint8_t out = 0;
    int     mixmap;

    if (!(et4000->acl.status & ACL_XYST) && !et4000->acl.mmu_start) {
        et4000w32_log("XY Block not started\n");
        return;
    }

    if (cpu_input == 3) {
        while (1) {
            pattern = svga->vram[(et4000->acl.pattern_addr + et4000->acl.pattern_x) & et4000->vram_mask];
            source = svga->vram[(et4000->acl.source_addr + et4000->acl.source_x) & et4000->vram_mask];

            dest   = svga->vram[et4000->acl.dest_addr & et4000->vram_mask];
            mixmap = mix_dat & 1;

            rop = mixmap ? et4000->acl.internal.rop_fg : et4000->acl.internal.rop_bg;
            mix_dat >>= 1;
            mix_dat |= 0x80000000;

            ROPMIX(rop, dest, pattern, source, out);

            /*Write the data*/
            et4000w32_store(et4000, et4000->acl.dest_addr, out);

            if (et4000->acl.internal.xy_dir & 1)
                et4000w32_decx(1, et4000);
            else
                et4000w32_incx(1, et4000);

            count--;
            if (!count) {
                count = et4000->acl.cpu_x_cnt;

                if (et4000->acl.internal.xy_dir & 2) {
                    et4000w32_decy(et4000);
                    et4000->acl.dest_back = et4000->acl.dest_addr = et4000->acl.dest_back - (et4000->acl.internal.dest_off + 1);
                } else {
                    et4000w32_incy(et4000);
                    et4000->acl.dest_back = et4000->acl.dest_addr = et4000->acl.dest_back + et4000->acl.internal.dest_off + 1;
                }

                et4000->acl.pattern_x = et4000->acl.pattern_x_back;
                et4000->acl.source_x  = et4000->acl.source_x_back;

                et4000->acl.y_count--;
                if (et4000->acl.y_count == 0xffff) {
                    et4000w32_accel_done(et4000);
                    return;
                }
            }
        }
    } else if (cpu_input == 4) {
        while (1) {
            pattern = svga->vram[(et4000->acl.pattern_addr + et4000->acl.pattern_x) & et4000->vram_mask];
            source = svga->vram[(et4000->acl.source_addr + et4000->acl.source_x) & et4000->vram_mask];

            dest   = svga->vram[et4000->acl.dest_addr & et4000->vram_mask];
            mixmap = mix_dat & 1;

            rop = mixmap ? et4000->acl.internal.rop_fg : et4000->acl.internal.rop_bg;
            mix_dat >>= 1;
            mix_dat |= 0x80000000;

            ROPMIX(rop, dest, pattern, source, out);

            /*Write the data*/
            et4000w32_store(et4000, et4000->acl.dest_addr, out);

            if (et4000->acl.internal.xy_dir & 1)
                et4000w32_decx(1, et4000);
            else
                et4000w32_incx(1, et4000);

            et4000->acl.x_count--;
            if (et4000->acl.x_count == 0xffff) {
                et4000->acl.x_count = et4000->acl.internal.count_x;

                if (et4000->acl.internal.xy_dir & 2) {
                    et4000w32_decy(et4000);
                    et4000->acl.dest_back = et4000->acl.dest_addr = et4000->acl.dest_back - (et4000->acl.internal.dest_off + 1);
                } else {
                    et4000w32_incy(et4000);
                    et4000->acl.dest_back = et4000->acl.dest_addr = et4000->acl.dest_back + et4000->acl.internal.dest_off + 1;
                }

                et4000->acl.pattern_x = et4000->acl.pattern_x_back;
                et4000->acl.source_x  = et4000->acl.source_x_back;

                count--;
                if (!count) {
                    et4000w32_accel_done(et4000);
                    return;
                }
            }
        }
    } else {
        while (count-- && (et4000->acl.y_count >= 0)) {
            pattern = svga->vram[(et4000->acl.pattern_addr + et4000->acl.pattern_x) & et4000->vram_mask];

            if (cpu_input == 1) {
                source = src_dat & 0xff;
                src_dat >>= 8;
            } else /*The source data is from the display memory if the Control Routing register is not set to 1*/
                source = svga->vram[(et4000->acl.source_addr + et4000->acl.source_x) & et4000->vram_mask];

            dest   = svga->vram[et4000->acl.dest_addr & et4000->vram_mask];
            mixmap = mix_dat & 1;

            /*Now determine the Raster Operation*/
            rop = mixmap ? et4000->acl.internal.rop_fg : et4000->acl.internal.rop_bg;
            mix_dat >>= 1;
            mix_dat |= 0x80000000;

            ROPMIX(rop, dest, pattern, source, out);

            /*Write the data*/
            et4000w32_store(et4000, et4000->acl.dest_addr, out);

            if (et4000->acl.internal.xy_dir & 1)
                et4000w32_decx(1, et4000);
            else
                et4000w32_incx(1, et4000);

            et4000->acl.x_count--;
            if (et4000->acl.x_count == 0xffff) {
                et4000->acl.x_count = et4000->acl.internal.count_x;

                if (et4000->acl.internal.xy_dir & 2) {
                    et4000w32_decy(et4000);
                    et4000->acl.dest_back = et4000->acl.dest_addr = et4000->acl.dest_back - (et4000->acl.internal.dest_off + 1);
                } else {
                    et4000w32_incy(et4000);
                    et4000->acl.dest_back = et4000->acl.dest_addr = et4000->acl.dest_back + et4000->acl.internal.dest_off + 1;
                }

                et4000->acl.pattern_x = et4000->acl.pattern_x_back;
                et4000->acl.source_x  = et4000->acl.source_x_back;

                et4000->acl.y_count--;
                if (et4000->acl.y_count == 0xffff) {
                    et4000w32_accel_done(et4000);
                    et4000->acl.cpu_input_num = 0;
                    return;
                }

                if (cpu_input)
                    return;
            }
        }
    }
}

static void
et4000w32p_blit(int count, uint32_t mix, uint32_t sdat, int cpu_input, et4000w32p_t *et4000)
{
    svga_t *svga = &et4000->svga;
    uint8_t pattern;
    uint8_t source;
    uint8_t dest;
    uint8_t out = 0;
    uint8_t rop;
    int     mixdat;

    if (!(et4000->acl.status & ACL_XYST)) {
        et4000w32_log("XY Block not started\n");
        return;
    }

    if (et4000->acl.internal.xy_dir & 0x80) { /* Line draw */
        et4000w32_log("Line draw\n");
        while (count--) {
            et4000w32_log("%i,%i : ", et4000->acl.internal.pos_x, et4000->acl.internal.pos_y);
            pattern = svga->vram[(et4000->acl.pattern_addr + et4000->acl.pattern_x) & et4000->vram_mask];

            et4000w32_log("%06X %06X ", (et4000->acl.pattern_addr + et4000->acl.pattern_x) & et4000->vram_mask, (et4000->acl.source_addr + et4000->acl.source_x) & et4000->vram_mask);
            if (cpu_input == 2) {
                source = sdat & 0xff;
                sdat >>= 8;
            } else
                source  = svga->vram[(et4000->acl.source_addr + et4000->acl.source_x) & et4000->vram_mask];

            dest = svga->vram[et4000->acl.dest_addr & et4000->vram_mask];
            et4000w32_log("%06X   ", et4000->acl.dest_addr);
            if ((et4000->acl.internal.ctrl_routing & 0xa) == 8) {
                mixdat = svga->vram[(et4000->acl.mix_addr >> 3) & et4000->vram_mask] & (1 << (et4000->acl.mix_addr & 7));
                et4000w32_log("%06X %02X  ", et4000->acl.mix_addr, svga->vram[(et4000->acl.mix_addr >> 3) & et4000->vram_mask]);
            } else {
                mixdat = mix & 1;
                mix >>= 1;
                mix |= 0x80000000;
            }
            et4000->acl.mix_addr++;
            rop = mixdat ? et4000->acl.internal.rop_fg : et4000->acl.internal.rop_bg;

            ROPMIX(rop, dest, pattern, source, out);

            et4000w32_log("%06X = %02X\n", et4000->acl.dest_addr & et4000->vram_mask, out);
            if (!(et4000->acl.internal.ctrl_routing & 0x40)) {
                et4000w32_store(et4000, et4000->acl.dest_addr, out);
            } else {
                et4000->acl.cpu_dat |= ((uint64_t) out << (et4000->acl.cpu_dat_pos * 8));
                et4000->acl.cpu_dat_pos++;
            }

            et4000->acl.pix_pos++;
            et4000->acl.internal.pos_x++;
            if (et4000->acl.pix_pos <= ((et4000->acl.internal.pixel_depth >> 4) & 3)) {
                if (et4000->acl.internal.xy_dir & 1)
                    et4000w32_decx(1, et4000);
                else
                    et4000w32_incx(1, et4000);
            } else {
                if (et4000->acl.internal.xy_dir & 1)
                    et4000w32_incx((et4000->acl.internal.pixel_depth >> 4) & 3, et4000);
                else
                    et4000w32_decx((et4000->acl.internal.pixel_depth >> 4) & 3, et4000);
                et4000->acl.pix_pos = 0;

                /*Next pixel*/
                switch (et4000->acl.internal.xy_dir & 7) {
                    case 0:
                    case 1: /* Y+ */
                        et4000w32_incy(et4000);
                        et4000->acl.internal.pos_y++;
                        et4000->acl.internal.pos_x -= ((et4000->acl.internal.pixel_depth >> 4) & 3) + 1;
                        break;
                    case 2:
                    case 3: /* Y- */
                        et4000w32_decy(et4000);
                        et4000->acl.internal.pos_y++;
                        et4000->acl.internal.pos_x -= ((et4000->acl.internal.pixel_depth >> 4) & 3) + 1;
                        break;
                    case 4:
                    case 6: /* X+ */
                        et4000w32_incx(((et4000->acl.internal.pixel_depth >> 4) & 3) + 1, et4000);
                        break;
                    case 5:
                    case 7: /* X- */
                        et4000w32_decx(((et4000->acl.internal.pixel_depth >> 4) & 3) + 1, et4000);
                        break;

                    default:
                        break;
                }
                et4000->acl.internal.error += et4000->acl.internal.dmin;
                if (et4000->acl.internal.error > et4000->acl.internal.dmaj) {
                    et4000->acl.internal.error -= et4000->acl.internal.dmaj;
                    switch (et4000->acl.internal.xy_dir & 7) {
                        case 0:
                        case 2: /* X+ */
                            et4000w32_incx(((et4000->acl.internal.pixel_depth >> 4) & 3) + 1, et4000);
                            et4000->acl.internal.pos_x++;
                            break;
                        case 1:
                        case 3: /* X- */
                            et4000w32_decx(((et4000->acl.internal.pixel_depth >> 4) & 3) + 1, et4000);
                            et4000->acl.internal.pos_x++;
                            break;
                        case 4:
                        case 5: /* Y+ */
                            et4000w32_incy(et4000);
                            et4000->acl.internal.pos_y++;
                            break;
                        case 6:
                        case 7: /* Y- */
                            et4000w32_decy(et4000);
                            et4000->acl.internal.pos_y++;
                            break;

                        default:
                            break;
                    }
                }
                if ((et4000->acl.internal.pos_x > et4000->acl.internal.count_x) || (et4000->acl.internal.pos_y > et4000->acl.internal.count_y)) {
                    et4000w32_log("ACL status linedraw 0\n");
                    et4000w32_accel_done(et4000);
                    return;
                }
            }
        }
    } else {
        et4000w32_log("BitBLT: count = %i\n", count);
        while (count-- && (et4000->acl.y_count >= 0)) {
            pattern = svga->vram[(et4000->acl.pattern_addr + et4000->acl.pattern_x) & et4000->vram_mask];

            if (cpu_input == 2) {
                source = sdat & 0xff;
                sdat >>= 8;
            } else
                source = svga->vram[(et4000->acl.source_addr + et4000->acl.source_x) & et4000->vram_mask];

            dest = svga->vram[et4000->acl.dest_addr & et4000->vram_mask];
            if ((et4000->acl.internal.ctrl_routing & 0xa) == 8) {
                mixdat = svga->vram[(et4000->acl.mix_addr >> 3) & et4000->vram_mask] & (1 << (et4000->acl.mix_addr & 7));
            } else {
                mixdat = mix & 1;
                mix >>= 1;
                mix |= 0x80000000;
            }

            rop = mixdat ? et4000->acl.internal.rop_fg : et4000->acl.internal.rop_bg;

            ROPMIX(rop, dest, pattern, source, out);

            if (!(et4000->acl.internal.ctrl_routing & 0x40)) {
                et4000w32_store(et4000, et4000->acl.dest_addr, out);
            } else {
                et4000->acl.cpu_dat |= ((uint64_t) out << (et4000->acl.cpu_dat_pos * 8));
                et4000->acl.cpu_dat_pos++;
            }

            if (et4000->acl.internal.xy_dir & 1)
                et4000w32_decx(1, et4000);
            else
                et4000w32_incx(1, et4000);

            et4000->acl.x_count--;
            if (et4000->acl.x_count == 0xffff) {
                et4000->acl.x_count = et4000->acl.internal.count_x;

                if (et4000->acl.internal.xy_dir & 2) {
                    et4000w32_decy(et4000);
                    et4000->acl.mix_back = et4000->acl.mix_addr = et4000->acl.mix_back - (et4000->acl.internal.mix_off + 1);
                    et4000->acl.dest_back = et4000->acl.dest_addr = et4000->acl.dest_back - (et4000->acl.internal.dest_off + 1);
                } else {
                    et4000w32_incy(et4000);
                    et4000->acl.mix_back = et4000->acl.mix_addr = et4000->acl.mix_back + et4000->acl.internal.mix_off + 1;
                    et4000->acl.dest_back = et4000->acl.dest_addr = et4000->acl.dest_back + et4000->acl.internal.dest_off + 1;
                }

                et4000->acl.pattern_x = et4000->acl.pattern_x_back;
                et4000->acl.source_x  = et4000->acl.source_x_back;

                et4000->acl.y_count--;
                if (et4000->acl.y_count == 0xffff) {
                    et4000w32_log("BitBLT end\n");
                    et4000w32_accel_done(et4000);
                    return;
                }

                if (cpu_input)
                    return;

                if (et4000->acl.internal.ctrl_routing & 0x40) {
                    if (et4000->acl.cpu_dat_pos & 3)
                        et4000->acl.cpu_dat_pos += (4 - (et4000->acl.cpu_dat_pos & 3));
                    return;
                }
            }
        }
    }
}

static void
et4000w32p_hwcursor_draw(svga_t *svga, int displine)
{
    const et4000w32p_t *et4000 = (et4000w32p_t *) svga->priv;
    int                 offset;
    int                 xx;
    int                 xx2;
    int                 shift       = (et4000->adjust_cursor + 1);
    int                 width       = (svga->hwcursor_latch.cur_xsize - svga->hwcursor_latch.xoff);
    int                 pitch       = (svga->hwcursor_latch.cur_xsize == 128) ? 32 : 16;
    int                 x_acc       = 4;
    int                 minus_width = 0;
    uint8_t             dat;

    offset = svga->hwcursor_latch.xoff;

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += pitch;

    if ((et4000->rev == ET4000W32) && (pitch == 32)) {
        switch (svga->bpp) {
            case 8:
                minus_width = 0;
                x_acc       = 2;
                break;
            case 15:
            case 16:
                minus_width = 64;
                x_acc       = 2;
                break;

            default:
                break;
        }
    }

    for (int x = 0; x < (width - minus_width); x += x_acc) {
        dat = svga->vram[svga->hwcursor_latch.addr + (offset >> 2)];

        xx = svga->hwcursor_latch.x + svga->x_add + x;

        if (!(xx % shift)) {
            xx2 = xx / shift;
            if (!(dat & 2))
                svga->monitor->target_buffer->line[displine][xx2] = (dat & 1) ? 0xFFFFFF : 0;
            else if ((dat & 3) == 3)
                svga->monitor->target_buffer->line[displine][xx2] ^= 0xFFFFFF;
        }
        dat >>= 2;
        xx++;
        if (!(xx % shift)) {
            xx2 = xx / shift;
            if (!(dat & 2))
                svga->monitor->target_buffer->line[displine][xx2] = (dat & 1) ? 0xFFFFFF : 0;
            else if ((dat & 3) == 3)
                svga->monitor->target_buffer->line[displine][xx2] ^= 0xFFFFFF;
        }
        dat >>= 2;
        xx++;
        if (!(xx % shift)) {
            xx2 = xx / shift;
            if (!(dat & 2))
                svga->monitor->target_buffer->line[displine][xx2] = (dat & 1) ? 0xFFFFFF : 0;
            else if ((dat & 3) == 3)
                svga->monitor->target_buffer->line[displine][xx2] ^= 0xFFFFFF;
        }
        dat >>= 2;
        xx++;
        if (!(xx % shift)) {
            xx2 = xx / shift;
            if (!(dat & 2))
                svga->monitor->target_buffer->line[displine][xx2] = (dat & 1) ? 0xFFFFFF : 0;
            else if ((dat & 3) == 3)
                svga->monitor->target_buffer->line[displine][xx2] ^= 0xFFFFFF;
        }
        dat >>= 2;

        offset += 4;
    }

    svga->hwcursor_latch.addr += pitch;

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += pitch;
}

/* ---- The VGA core --------------------------------------------------------- */

/* On the VGA core (vid_vga_core.c). Registers: Tseng's ET4000/W32p data book
   (1994), its page numbers in [P ...], and the ET4000/W32i's (1993), [I ...];
   the 3D4h index 3Fh from VGADOC's TSENG.TXT. The VGA half is the ET4000AX's
   (vid_et4000.c) with wider addresses. */

static double
et4000w32_core_clock(svga_t *svga, int sel)
{
    const et4000w32p_t *et4000 = (et4000w32p_t *) svga->priv;
    double              ret;

    /* CR34 bit 0 turns CS0 round; the W32p has the sync disable there [P 121]. */
    if ((et4000->rev < ET4000W32P_REVB) && (svga->crtc[0x34] & 0x01))
        sel ^= 1;
    sel |= ((svga->crtc[0x34] << 1) & 0x04) | ((svga->crtc[0x31] >> 3) & 0x08);
    ret = svga->getclock(sel, svga->clock_gen);

    /* The generators inside the RAMDACs: their first two clocks, which the
       models give as 25.175 and 28.322 MHz, are twice that on these boards
       (the BIOSes set TS07 to divide by two with them). */
    if ((sel <= 1) && (svga->getclock != ics2494_getclock) && (svga->getclock != icd2061_getclock))
        ret *= 2.0;

    /* TS07 [P 126]. */
    if (svga->seqregs[7] & 0x01)
        ret /= 4.0;
    else if (svga->seqregs[7] & 0x40)
        ret /= 2.0;

    /* AR16 bit 5: 16 bits a dot clock, so a byte takes half of one. */
    if (svga->attrregs[0x16] & 0x20)
        ret *= 2.0;
    return (ret > 0.0) ? ret : 25175000.0;
}

static void
et4000w32_core_timing(svga_t *svga)
{
    const et4000w32p_t *et4000 = (et4000w32p_t *) svga->priv;
    vgacore_t *c   = (vgacore_t *) svga->vgacore;
    uint8_t    r33 = svga->crtc[0x33];
    uint8_t    r35 = svga->crtc[0x35];
    uint8_t    r3f = svga->crtc[0x3f];
    int        mul = (svga->crtc[0x17] & 0x04) ? 2 : 1;
    int        gfx = svga->gdcreg[0x06] & 0x01;

    /* CR33 [P 119]. */
    c->ext.start_hi  = (uint32_t) (r33 & 0x0f) << 16;
    c->ext.cursor_hi = (uint32_t) (r33 & 0xf0) << 12;

    /* CR35: bit 10 of the vertical registers [P 122]. */
    if (r35 & 0x01)
        c->vblank_start += 0x400 * mul;
    if (r35 & 0x02)
        c->vtotal += 0x400 * mul;
    if (r35 & 0x04)
        c->vdispend += 0x400 * mul;
    if (r35 & 0x08)
        c->vsync_start += 0x400 * mul;
    if (r35 & 0x10)
        c->line_compare += 0x400 * mul;

    /* CR3F: the ninth bits. */
    if (r3f & 0x01)
        c->htotal += 0x100;
    if (r3f & 0x04)
        c->hblank_start += 0x100;
    if (r3f & 0x10)
        c->hsync_start += 0x100;
    if ((r3f & 0x80) || !svga->crtc[0x13])
        c->ext.row_hi = 0x100;

    if (gfx && (svga->gdcreg[0x05] & 0x40)) {
        if (!(svga->attrregs[0x10] & 0x40))
            c->ext.pix8 = 1; /* a byte a dot: 8 a character clock */
        if (svga->bpp > 8) {
            c->ext.hicolor = svga->bpp;
            if (svga->bpp >= 24)
                c->ext.dot_skip = svga->bpp >> 3;
            else if (c->dot_div == 2)
                /* Modes 10Dh and 10Eh on the W32p: 16 bytes a character clock (AR16 bit 5) at half
                   the dot clock (SR01 bit 3), so each of the 320 pixels takes four dots; it is
                   shown twice, as its lines are, or once with the doubling turned off. */
                c->ext.dot_skip = disable_doubling ? 4 : 2;
        }
    }

    if (svga->attrregs[0x16] & 0x20)
        c->ext.hmul = 2; /* 16 bytes a character clock */

    if (c->hblank_start == (c->hdispend - 1))
        c->ext.spare_disp = 1;
    else if ((et4000->rev == ET4000W32) && c->ext.pix8 && (c->hblank_start < c->hdispend))
        /* The W32's 640x480 in 256 colours: its Windows driver displays 83
           characters and starts blanking at the 80th (4Fh), so the blanking,
           which is what ends the picture, comes a character after the match. */
        c->hblank_start++;

    if (r35 & 0x80) {
        /* Interlaced: the vertical registers count the whole picture. */
        int len = (c->vsync_end - c->vsync_start) & 0x0f;

        c->ext.ilace = 1;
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

/* The segment pointers: six bits each [P 127], not used with the linear map
   or the 128 KB and B0000h ones. */
static void
et4000w32_core_banks(et4000w32p_t *et4000)
{
    svga_t *svga = &et4000->svga;

    if ((svga->crtc[0x36] & 0x10) || (svga->gdcreg[0x06] & 0x08))
        svga->write_bank = svga->read_bank = 0;
    else {
        svga->write_bank = (uint32_t) ((et4000->banking & 0x0f) | ((et4000->banking2 & 0x03) << 4)) << 16;
        svga->read_bank  = (uint32_t) ((et4000->banking >> 4) | (et4000->banking2 & 0x30)) << 16;
    }
}

/* The video memory map [P 207]: the window, the three MMU apertures and the
   registers below 1 MB, or everything in 4 MB. */
static void
et4000w32_core_mapping(et4000w32p_t *et4000)
{
    svga_t       *svga = &et4000->svga;
    const uint8_t r36  = svga->crtc[0x36];
    const int     map  = (svga->gdcreg[0x06] >> 2) & 3;

    mem_mapping_disable(&et4000->linear_mapping);
    mem_mapping_disable(&et4000->mmu_mapping);
    mem_mapping_disable(&svga->mapping);

    if (et4000->pci && !(et4000->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
        return;

    if (r36 & 0x10) {
        if (et4000->linearbase)
            mem_mapping_set_addr(&et4000->linear_mapping, et4000->linearbase, 0x400000);
        return;
    }

    /* Two banks of memory chips asked for where there is one: the BIOS sizing it. */
    if (et4000->interleaved || !(svga->crtc[0x32] & 0x80)) {
        static const uint32_t base[4] = { 0xa0000, 0xa0000, 0xb0000, 0xb8000 };
        static const uint32_t size[4] = { 0x20000, 0x10000, 0x08000, 0x08000 };

        mem_mapping_set_addr(&svga->mapping, base[map], size[map]);
    }
    if (map && (r36 & 0x28))
        mem_mapping_set_addr(&et4000->mmu_mapping, (map == 1) ? 0xb8000 : 0xa8000, 0x08000);
}

/* Interrupts: the CRTC's, and the accelerator's [P 162-164]. */
static void
et4000w32_core_irq(et4000w32p_t *et4000)
{
    svga_t          *svga = &et4000->svga;
    const vgacore_t *c    = (vgacore_t *) svga->vgacore;
    int              out  = c->retrace_irq && !(svga->crtc[0x11] & 0x20);

    /* The queue is never full; the other events are kept in the status. */
    if ((et4000->acl.int_mask & 0x80) && ((et4000->acl.int_mask & 0x01) || (et4000->acl.int_mask & et4000->acl.int_status & 0x0e)))
        out = 1;

    if (et4000->pci) {
        if (out)
            pci_set_irq(et4000->pci_slot, PCI_INTA, &et4000->irq_state);
        else
            pci_clear_irq(et4000->pci_slot, PCI_INTA, &et4000->irq_state);
    } else if (out != et4000->irq_state) {
        if (out)
            picint(1 << 2);
        else
            picintc(1 << 2);
        et4000->irq_state = out;
    }
}

static void
et4000w32_core_vblank(svga_t *svga)
{
    et4000w32_core_irq((et4000w32p_t *) svga->priv);
}

/* The secondary CRTC (CRTCB) or the sprite [P 16-20, 143-151]. Is the picture's
   line in it? Gives the row of its data. */
static int
et4000w32_crtcb_row(const et4000w32p_t *et4000, int line, int *row)
{
    const uint8_t *r = et4000->regs;
    int            size;
    int            n = line - (r[0xe4] | ((r[0xe5] & 7) << 8));

    if (!(r[0xf7] & 0x80) || (n < 0))
        return 0;
    if (r[0xef] & 0x01) {
        if (n > (r[0xe6] | ((r[0xe7] & 7) << 8)))
            return 0;
        n /= (r[0xee] >> 6) + 1;
    } else {
        size = (r[0xef] & 0x04) ? 128 : 64;
        n += r[0xe6] & (size - 1);
        if (n >= size)
            return 0;
    }
    *row = n;
    return 1;
}

static int
et4000w32_crtcb_width(const et4000w32p_t *et4000)
{
    const uint8_t *r    = et4000->regs;
    int            size = (r[0xef] & 0x04) ? 128 : 64;

    return (r[0xef] & 0x01) ? ((r[0xe2] | ((r[0xe3] & 7) << 8)) + 1) : (size - (r[0xe2] & (size - 1)));
}

/* A dot clock of the sprite is a transfer to the RAMDAC: a byte, or with AR16
   bit 5 sixteen bits, a pixel of 15 or 16 bits. In 256 colours it stays a
   byte, the sprite being two bits for each. */
static int
et4000w32_crtcb_dots(svga_t *svga)
{
    const vgacore_t *c = (vgacore_t *) svga->vgacore;

    return c->dot_div * ((c->ext.hicolor && (svga->attrregs[0x16] & 0x20)) ? 2 : 1);
}

/* The bytes a pixel of the CRTCB window sends to the RAMDAC. */
static uint32_t
et4000w32_crtcb_pixel(const et4000w32p_t *et4000, uint32_t addr, int px)
{
    const uint8_t *vram = et4000->svga.vram;
    const uint32_t mask = et4000->vram_mask;

    switch (et4000->regs[0xee] & 0x0f) {
        case 0:
            return (vram[(addr + (px >> 3)) & mask] >> (7 - (px & 7))) & 0x01;
        case 1:
            return (vram[(addr + (px >> 2)) & mask] >> (6 - ((px & 3) << 1))) & 0x03;
        case 2:
            return (vram[(addr + (px >> 1)) & mask] >> ((px & 1) ? 0 : 4)) & 0x0f;
        case 4:
            return vram[(addr + (px << 1)) & mask] | (vram[(addr + (px << 1) + 1) & mask] << 8);
        default:
            return vram[(addr + px) & mask];
    }
}

static int
et4000w32_core_pointer(svga_t *svga, int line, int draw)
{
    const et4000w32p_t *et4000 = (et4000w32p_t *) svga->priv;
    const uint8_t      *r      = et4000->regs;
    vgacore_t          *c      = (vgacore_t *) svga->vgacore;
    int                 row;
    int                 x;
    int                 width;
    int                 u;
    int                 n;
    int                 dpc;
    int                 total;
    uint32_t            addr;

    if (!draw) {
        /* Without the overlay bit it only goes to the SP pins. */
        c->keep_idx = (r[0xef] & 0x02) && et4000w32_crtcb_row(et4000, line, &row);
        return c->keep_idx;
    }
    if (!et4000w32_crtcb_row(et4000, line, &row))
        return 1;

    x     = r[0xe0] | ((r[0xe1] & 7) << 8);
    width = et4000w32_crtcb_width(et4000);
    addr  = (r[0xe8] | (r[0xe9] << 8) | ((uint32_t) (r[0xea] & 0x0f) << 16)) << 2;
    dpc   = c->dots * c->dot_div;
    total = c->hdispend * dpc;
    u     = et4000w32_crtcb_dots(svga);
    n     = c->ext.hicolor ? ((c->ext.hicolor + 7) >> 3) : 1; /* dots a pixel of the picture takes */

    if (r[0xef] & 0x01) {
        const int deep = (r[0xee] & 0x0f) == 4;

        addr += (uint32_t) row * ((r[0xeb] | ((r[0xec] & 1) << 8)) << 3);
        for (int px = 0; px < width; px++) {
            uint32_t v = et4000w32_crtcb_pixel(et4000, addr, px + (r[0xed] & 0x07));
            uint32_t rgb;
            int      w = deep ? (c->ext.hicolor ? n : (u * 2)) : u;

            if (deep && c->ext.hicolor)
                rgb = (c->ext.hicolor == 15) ? video_15to32[v & 0xffff] : video_16to32[v & 0xffff];
            else
                rgb = vgacore_idx_rgb(svga, v & 0xff);
            for (int d = (x + px) * w; (d < (x + px + 1) * w) && (d < total); d++) {
                uint32_t *o = vgacore_char_cell(svga, d / dpc);

                if (o != NULL)
                    o[d % dpc] = (deep && !c->ext.hicolor && (d >= (x + px) * w + u)) ? vgacore_idx_rgb(svga, v >> 8) : rgb;
            }
        }
        return 1;
    }

    /* The plain W32 fetches the sprite by the colour depth register: its Windows
       driver sets 4 bits, rows of four quadwords, and puts the shape in the
       low byte of each word (a nibble a pixel, so four pixels to 16 bits). */
    const int wide = (et4000->rev == ET4000W32) && ((r[0xee] & 0x0f) == 2);

    addr += (uint32_t) row << (((r[0xef] & 0x04) ? 5 : 4) + wide);
    /* A pixel of the picture shows what its first byte got. */
    for (int d = (x * u + n - 1) / n * n; (d < ((x + width) * u)) && (d < total); d += n) {
        const int px = ((r[0xef] & 0x04) ? 128 : 64) - width + d / u - x;
        const int b  = (svga->vram[(addr + ((px >> 2) << wide)) & et4000->vram_mask] >> ((px & 3) << 1)) & 3;

        if (b == 2)
            continue;
        for (int k = d; k < d + n; k++) {
            uint32_t *o = vgacore_char_cell(svga, k / dpc);

            if (o == NULL)
                continue;
            o += k % dpc;
            if (c->ext.hicolor)
                *o = (b == 3) ? (*o ^ 0xffffff) : (b ? 0xffffff : 0x000000);
            else
                *o = vgacore_idx_rgb(svga, (b == 3) ? (c->line_idx[o - c->line_buf] ^ 0xff) : (b ? 0xff : 0x00));
        }
    }
    return 1;
}

/* Is the port the one of the pair the Misc Output register selects? */
static int
et4000w32_core_decoded(const svga_t *svga, uint16_t addr)
{
    return (addr >= 0x3d0) == (svga->miscout & 1);
}

/* Is the beam in the CRTCB window or the sprite: bit 0 its lines, bit 1 its dots too. */
static int
et4000w32_core_window(svga_t *svga, int hc, int vc)
{
    const et4000w32p_t *et4000 = (et4000w32p_t *) svga->priv;
    const vgacore_t    *c      = (vgacore_t *) svga->vgacore;
    const int           u      = et4000w32_crtcb_dots(svga);
    const int           dpc    = c->dots * c->dot_div;
    const int           x      = et4000->regs[0xe0] | ((et4000->regs[0xe1] & 7) << 8);
    const int           d      = (hc - c->skew) * dpc;
    int                 row;

    if ((vc >= c->vdispend) || !et4000w32_crtcb_row(et4000, c->ext.ilace ? ((vc << 1) | c->field) : vc, &row))
        return 0;
    return ((d + dpc > x * u) && (d < (x + et4000w32_crtcb_width(et4000)) * u)) ? 3 : 1;
}

static uint8_t
et4000w32_core_in(uint16_t addr, void *priv)
{
    et4000w32p_t    *et4000 = (et4000w32p_t *) priv;
    svga_t          *svga   = &et4000->svga;
    const vgacore_t *c      = (vgacore_t *) svga->vgacore;
    uint8_t          idx    = svga->crtcreg & 0x3f;
    uint8_t          ret;
    int              hc;
    int              vc;
    int              win;

    switch (addr) {
        case 0x3c5:
            if (svga->seqaddr == 7)
                return svga->seqregs[7] | 0x14; /* always set [P 126] */
            if (svga->seqaddr > 4)
                return svga->seqregs[svga->seqaddr & 0x0f];
            break;

        case 0x3c6 ... 0x3c9:
            switch (et4000->ramdac_type) {
                case ATT49X:
                    return att49x_ramdac_in(addr, !!(svga->crtc[0x31] & 0x40), svga->ramdac, svga);
                case STG170X:
                    return stg_ramdac_in(addr, svga->ramdac, svga);
                case ET4K_SDAC:
                    return sdac_ramdac_in(addr, !!(svga->crtc[0x31] & 0x40), svga->ramdac, svga);
                default:
                    break;
            }
            break;

        case 0x3cb:
            return et4000->banking2;
        case 0x3cd:
            return et4000->banking;

        case 0x3cf:
            if (svga->gdcaddr > 8)
                return (svga->gdcaddr < 0x10) ? svga->gdcreg[svga->gdcaddr] : 0xff;
            break;

        case 0x3b5:
        case 0x3d5:
            if (!et4000w32_core_decoded(svga, addr) || (idx <= 0x18))
                break;
            ret = svga->crtc[idx];
            /* These boards' BIOSes take the memory's width and chip size from
               the straps: 256K chips on 32 bits for 1 MB. */
            if ((idx == 0x37) && ((et4000->card_type == MACHSPEED_VGA_GUI_2400S) || (et4000->card_type == AXIS_MICRODEVICE_ET4W32_5)))
                ret = (ret & ~0x09) | ((et4000->vram_size == 1) ? 0x09 : 0x00);
            return ret;

        case 0x3b8:
        case 0x3d8:
            return et4000w32_core_decoded(svga, addr) ? et4000->reg_3d8 : 0xff;
        case 0x3bf:
            return et4000->reg_3bf;

        case 0x3ba:
        case 0x3da: /* [P 95] */
            if (!et4000w32_core_decoded(svga, addr))
                return 0xff;
            ret = vgacore_in(addr, svga) & 0x39;
            vgacore_beam(svga, &hc, &vc);
            if (hc >= c->htotal) {
                hc = 0;
                vc++;
            }
            if ((hc >= c->skew) && (hc < (c->hdispend + c->skew)))
                ret |= 0x02; /* the OS/2 and NT drivers wait for it */
            win = et4000w32_core_window(svga, hc, vc);
            ret |= ((win & 1) << 6) | ((win & 2) << 1);
            return (ret & 0x08) ? ret : (ret | 0x80);

        case 0x210a ... 0x217b:
            if ((addr & 0x0f) == 0x0a)
                return et4000->index;
            if ((addr & 0x0f) != 0x0b)
                return 0xff;
            ret = et4000->regs[et4000->index];
            switch (et4000->index) {
                case 0xec:
                    return (ret & 0x0f) | (et4000->rev << 4);
                case 0xed: /* bits 7 and 6: the last line has been shown, the display enable */
                    ret &= 0x3f;
                    vgacore_beam(svga, &hc, &vc);
                    win = et4000w32_core_window(svga, hc, vc);
                    if ((win & 1) && !(et4000w32_core_window(svga, 0, vc + 1) & 1))
                        ret |= 0x80;
                    return ret | ((win & 2) << 5);
                case 0xef:
                    /* The straps: the bus [I 149, P 44, 151]. */
                    if (et4000->pci)
                        return (ret & 0x07) | 0xe0;
                    if (et4000->rev >= ET4000W32P_REVB)
                        return (ret & 0x07) | (et4000->rev << 4) | et4000->vlb;
                    return (ret & 0x9f) | (et4000->vlb ? 0x60 : 0x00);
                default:
                    return ret;
            }

        default:
            break;
    }

    return vgacore_in(addr, svga);
}

static void
et4000w32_core_out(uint16_t addr, uint8_t val, void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;
    svga_t       *svga   = &et4000->svga;
    uint8_t       idx    = svga->crtcreg & 0x3f;
    uint8_t       old;

    switch (addr) {
        case 0x3c0:
        case 0x3c1:
            idx = svga->attraddr & 0x1f;
            if (svga->attrff && ((idx == 0x16) || (idx == 0x17))) {
                old = svga->attrregs[idx];
                if (!et4000->key)
                    val = old;
                vgacore_out(addr, val, svga);
                if (old != val)
                    svga_recalctimings(svga);
                return;
            }
            break;

        case 0x3c2:
            if (svga->getclock == icd2061_getclock)
                icd2061_write(svga->clock_gen, ((val >> 2) & 0x03) | ((svga->crtc[0x34] << 1) & 0x04) | ((svga->crtc[0x31] >> 3) & 0x08));
            break;

        case 0x3c4:
            svga->seqaddr = val & 0x0f;
            return;
        case 0x3c5:
            if (svga->seqaddr > 4) {
                if ((((svga->seqaddr == 6) || (svga->seqaddr == 7)) && !et4000->key) || (svga->seqregs[svga->seqaddr] == val))
                    return;
                vgacore_catch_up(svga);
                svga->seqregs[svga->seqaddr] = val;
                svga_recalctimings(svga);
                return;
            }
            if ((svga->seqaddr == 0) && !(val & 0x02)) {
                /* A synchronous reset clears the segment pointers [P 127]. */
                et4000->banking = et4000->banking2 = 0;
                et4000w32_core_banks(et4000);
            }
            break;

        case 0x3c6 ... 0x3c9:
            switch (et4000->ramdac_type) {
                case ATT49X:
                    att49x_ramdac_out(addr, !!(svga->crtc[0x31] & 0x40), val, svga->ramdac, svga);
                    return;
                case STG170X:
                    stg_ramdac_out(addr, val, svga->ramdac, svga);
                    return;
                case ET4K_SDAC:
                    sdac_ramdac_out(addr, !!(svga->crtc[0x31] & 0x40), val, svga->ramdac, svga);
                    return;
                default:
                    break;
            }
            break;

        case 0x3cb:
            et4000->banking2 = val;
            et4000w32_core_banks(et4000);
            return;
        case 0x3cd:
            et4000->banking = val;
            et4000w32_core_banks(et4000);
            return;

        case 0x3cf:
            if (svga->gdcaddr > 8) {
                if (svga->gdcaddr < 0x10)
                    svga->gdcreg[svga->gdcaddr] = val;
                return;
            }
            old = svga->gdcreg[svga->gdcaddr & 0x0f];
            vgacore_out(addr, val, svga);
            if (svga->gdcaddr == 6) {
                et4000w32_core_banks(et4000);
                et4000w32_core_mapping(et4000);
            }
            if (((svga->gdcaddr == 5) && ((old ^ val) & 0x40)) || ((svga->gdcaddr == 6) && ((old ^ val) & 0x01)))
                svga_recalctimings(svga); /* the 256-colour modes */
            return;

        case 0x3b5:
        case 0x3d5:
            if (!et4000w32_core_decoded(svga, addr))
                return;
            if (idx > 0x18) {
                /* All but 33h and 35h need the key; 35h is under CR11 bit 7
                   too, but for its bits 4 and 7. */
                if ((idx < 0x30) || ((idx > 0x37) && (idx != 0x3f)) || (!et4000->key && (idx != 0x33) && (idx != 0x35)))
                    return;
                old = svga->crtc[idx];
                if ((idx == 0x35) && (svga->crtc[0x11] & 0x80))
                    val = (old & ~0x90) | (val & 0x90);
                if (old == val)
                    return;
                vgacore_catch_up(svga);
                svga->crtc[idx] = val;
                if (idx == 0x30) {
                    /* Revision B has no bits 31:30. */
                    if (et4000->pci && (et4000->rev != ET4000W32P_REVB))
                        et4000->linearbase = (et4000->linearbase & 0xc0000000) | ((uint32_t) (val & 0xfc) << 22);
                    else
                        et4000->linearbase = (uint32_t) val << 22;
                }
                if ((idx == 0x30) || (idx == 0x32) || (idx == 0x36)) {
                    et4000w32_core_banks(et4000);
                    et4000w32_core_mapping(et4000);
                }
                svga_recalctimings(svga);
                return;
            }
            old = svga->crtc[idx];
            vgacore_out(addr, val, svga);
            if ((idx == 0x13) && (!old != !val))
                svga_recalctimings(svga);
            if (idx == 0x11)
                et4000w32_core_irq(et4000);
            return;

        /* The key [P 94]. */
        case 0x3b8:
        case 0x3d8:
            if (!et4000w32_core_decoded(svga, addr))
                return;
            et4000->reg_3d8 = val;
            if (((val & 0xa0) == 0xa0) && (et4000->reg_3bf == 0x03))
                et4000->key = 1;
            return;
        case 0x3bf:
            et4000->reg_3bf = val;
            if ((val == 0x01) && (et4000->reg_3d8 == 0x29))
                et4000->key = 0;
            return;

        case 0x210a ... 0x217b:
            if ((addr & 0x0f) == 0x0a)
                et4000->index = val;
            else if ((addr & 0x0f) == 0x0b) {
                vgacore_catch_up(svga);
                et4000->regs[et4000->index] = val;
            }
            return;

        default:
            break;
    }

    vgacore_out(addr, val, svga);
}

/* An MMU aperture: to the accelerator, or to the memory, as the display mode
   has it or (LAC) byte after byte [P 157]. */
static void
et4000w32_aper_write(et4000w32p_t *et4000, int ap, uint32_t off, uint32_t val, int bytes)
{
    svga_t        *svga = &et4000->svga;
    const uint32_t at   = off + et4000w32_mmu_base(et4000, ap);

    if (et4000->mmu.ctrl & (1 << ap)) {
        if ((et4000->rev >= ET4000W32P_REVB) && (et4000->acl.internal.xy_dir & 1)) {
            /* X decreasing: the data's high end is first [P 33]. */
            for (int i = bytes - 1; i >= 0; i--)
                et4000w32p_accel_write_mmu(et4000, off + i, val >> (i << 3), ap);
        } else {
            for (int i = 0; i < bytes; i++)
                et4000w32p_accel_write_mmu(et4000, off + i, val >> (i << 3), ap);
        }
        return;
    }
    if ((at + bytes) > svga->vram_max)
        return;
    if (et4000->mmu.ctrl & (0x10 << ap)) {
        memcpy(&svga->vram[at], &val, bytes);
        vgacore_mark(svga, at);
        if ((at & 3) + bytes > 4)
            vgacore_mark(svga, at + bytes - 1);
    } else if (bytes == 4)
        vgacore_writel_at(svga, at, val);
    else if (bytes == 2)
        vgacore_writew_at(svga, at, val);
    else
        vgacore_write_at(svga, at, val);
}

static uint32_t
et4000w32_aper_read(et4000w32p_t *et4000, int ap, uint32_t off, int bytes)
{
    svga_t        *svga = &et4000->svga;
    const uint32_t at   = off + et4000w32_mmu_base(et4000, ap);
    uint32_t       ret  = 0;

    if (et4000->mmu.ctrl & (1 << ap)) {
        for (int i = 0; i < bytes; i++)
            ret |= (uint32_t) et4000w32_accel_read(et4000) << (i << 3);
        return ret;
    }
    if ((at + bytes) > svga->vram_max)
        return 0xffffffff;
    if (et4000->mmu.ctrl & (0x10 << ap))
        memcpy(&ret, &svga->vram[at], bytes);
    else if (bytes == 4)
        ret = vgacore_readl_at(svga, at);
    else
        for (int i = 0; i < bytes; i++)
            ret |= (uint32_t) vgacore_read_at(svga, at + i) << (i << 3);
    return ret;
}

/* An address in the 32 KB below 1 MB that hold the apertures and the registers,
   or in the 4 MB of the linear map: the aperture and the offset in it, or
   -1 the memory, -2 a register, -3 nothing. */
static int
et4000w32_decode(const et4000w32p_t *et4000, int linear, uint32_t *off)
{
    const uint8_t r36 = et4000->svga.crtc[0x36];
    uint32_t      a   = *off;
    int           ap;

    if (!linear) {
        a &= 0x7fff;
        if (a < 0x6000) {
            *off = a & 0x1fff;
            return (r36 & 0x08) ? (int) (a >> 13) : -3;
        }
        *off = a & 0xff;
        return ((a >= 0x7f00) && (r36 & 0x20)) ? -2 : -3;
    }

    a &= 0x3fffff;
    *off = a;
    if ((r36 & 0x28) != 0x28)
        return -1;
    if (a >= 0x3fff00) {
        *off = a & 0xff;
        return -2;
    }
    if (et4000->rev >= ET4000W32P_REVD) {
        /* Revisions C and D: three apertures of 1 MB. */
        ap   = a >> 20;
        *off = a & 0xfffff;
        return (ap < 3) ? ap : -3;
    }
    if (a < 0x200000)
        return -1;
    ap   = (a - 0x200000) >> 19;
    *off = a & 0x7ffff;
    return (ap < 3) ? ap : -3;
}

static void
et4000w32_core_write(et4000w32p_t *et4000, int linear, uint32_t addr, uint32_t val, int bytes)
{
    svga_t *svga = &et4000->svga;
    int     ap   = et4000w32_decode(et4000, linear, &addr);

    switch (ap) {
        case -3:
            break;
        case -2:
            for (int i = 0; i < bytes; i++)
                et4000w32_reg_write(et4000, (addr + i) & 0xff, val >> (i << 3));
            break;
        case -1:
            if ((addr + bytes) > svga->vram_max)
                break;
            if (bytes == 4)
                vgacore_writel_at(svga, addr, val);
            else if (bytes == 2)
                vgacore_writew_at(svga, addr, val);
            else
                vgacore_write_at(svga, addr, val);
            break;
        default:
            et4000w32_aper_write(et4000, ap, addr, val, bytes);
            break;
    }
}

static uint32_t
et4000w32_core_read(et4000w32p_t *et4000, int linear, uint32_t addr, int bytes)
{
    svga_t  *svga = &et4000->svga;
    int      ap   = et4000w32_decode(et4000, linear, &addr);
    uint32_t ret  = 0;

    switch (ap) {
        case -3:
            return 0xffffffff;
        case -2:
            for (int i = 0; i < bytes; i++)
                ret |= (uint32_t) et4000w32_reg_read(et4000, (addr + i) & 0xff) << (i << 3);
            return ret;
        case -1:
            if ((addr + bytes) > svga->vram_max)
                return 0xffffffff;
            if (bytes == 4)
                return vgacore_readl_at(svga, addr);
            for (int i = 0; i < bytes; i++)
                ret |= (uint32_t) vgacore_read_at(svga, addr + i) << (i << 3);
            return ret;
        default:
            return et4000w32_aper_read(et4000, ap, addr, bytes);
    }
}

#define ET4000W32_MEM(name, linear)                                                     \
    static void et4000w32_core_##name##_writeb(uint32_t addr, uint8_t val, void *priv)  \
    {                                                                                   \
        et4000w32p_t *et4000 = (et4000w32p_t *) priv;                                   \
        cycles -= video_timing_get(&et4000->svga.timing)->write_b;                       \
        et4000w32_core_write(et4000, linear, addr, val, 1);                             \
    }                                                                                   \
    static void et4000w32_core_##name##_writew(uint32_t addr, uint16_t val, void *priv) \
    {                                                                                   \
        et4000w32p_t *et4000 = (et4000w32p_t *) priv;                                   \
        cycles -= video_timing_get(&et4000->svga.timing)->write_w;                       \
        et4000w32_core_write(et4000, linear, addr, val, 2);                             \
    }                                                                                   \
    static void et4000w32_core_##name##_writel(uint32_t addr, uint32_t val, void *priv) \
    {                                                                                   \
        et4000w32p_t *et4000 = (et4000w32p_t *) priv;                                   \
        cycles -= video_timing_get(&et4000->svga.timing)->write_l;                       \
        et4000w32_core_write(et4000, linear, addr, val, 4);                             \
    }                                                                                   \
    static uint8_t et4000w32_core_##name##_readb(uint32_t addr, void *priv)             \
    {                                                                                   \
        et4000w32p_t *et4000 = (et4000w32p_t *) priv;                                   \
        cycles -= video_timing_get(&et4000->svga.timing)->read_b;                        \
        return et4000w32_core_read(et4000, linear, addr, 1);                            \
    }                                                                                   \
    static uint16_t et4000w32_core_##name##_readw(uint32_t addr, void *priv)            \
    {                                                                                   \
        et4000w32p_t *et4000 = (et4000w32p_t *) priv;                                   \
        cycles -= video_timing_get(&et4000->svga.timing)->read_w;                        \
        return et4000w32_core_read(et4000, linear, addr, 2);                            \
    }                                                                                   \
    static uint32_t et4000w32_core_##name##_readl(uint32_t addr, void *priv)            \
    {                                                                                   \
        et4000w32p_t *et4000 = (et4000w32p_t *) priv;                                   \
        cycles -= video_timing_get(&et4000->svga.timing)->read_l;                        \
        return et4000w32_core_read(et4000, linear, addr, 4);                            \
    }

ET4000W32_MEM(lin, 1)
ET4000W32_MEM(mmu, 0)

static void
et4000w32_core_init(et4000w32p_t *et4000)
{
    svga_t    *svga = &et4000->svga;
    vgacore_t *c;

    vgacore_init(svga, VGACORE_PACKED_C4 | VGACORE_NO_IRQ);
    c                  = (vgacore_t *) svga->vgacore;
    c->clock_hz        = et4000w32_core_clock;
    c->timing_hook     = et4000w32_core_timing;
    c->pointer         = et4000w32_core_pointer;
    c->card            = et4000;
    svga->vblank_start = et4000w32_core_vblank;
}

static void
et4000w32p_io_remove(et4000w32p_t *et4000)
{
    uint8_t (*in)(uint16_t addr, void *priv)            = et4000->core ? et4000w32_core_in : et4000w32p_in;
    void (*out)(uint16_t addr, uint8_t val, void *priv) = et4000->core ? et4000w32_core_out : et4000w32p_out;

    if (et4000->core) {
        io_removehandler(0x03b0, 0x000c, in, NULL, NULL, out, NULL, NULL, et4000);
        io_removehandler(0x03bf, 0x0021, in, NULL, NULL, out, NULL, NULL, et4000);
    } else
        io_removehandler(0x03a0, 0x0040, in, NULL, NULL, out, NULL, NULL, et4000);

    io_removehandler(0x210a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_removehandler(0x211a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_removehandler(0x212a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_removehandler(0x213a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_removehandler(0x214a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_removehandler(0x215a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_removehandler(0x216a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_removehandler(0x217a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
}

static void
et4000w32p_io_set(et4000w32p_t *et4000)
{
    uint8_t (*in)(uint16_t addr, void *priv)            = et4000->core ? et4000w32_core_in : et4000w32p_in;
    void (*out)(uint16_t addr, uint8_t val, void *priv) = et4000->core ? et4000w32_core_out : et4000w32p_out;

    et4000w32p_io_remove(et4000);

    if (et4000->core) {
        /* The monochrome ports always (the core looks which pair is on), and
           the key's 3BFh; 3BCh-3BEh are a parallel port's. */
        io_sethandler(0x03b0, 0x000c, in, NULL, NULL, out, NULL, NULL, et4000);
        io_sethandler(0x03bf, 0x0021, in, NULL, NULL, out, NULL, NULL, et4000);
    } else {
        if (!(et4000->svga.miscout & 0x01))
            io_sethandler(0x03a0, 0x0020, in, NULL, NULL, out, NULL, NULL, et4000);
        io_sethandler(0x03c0, 0x0020, in, NULL, NULL, out, NULL, NULL, et4000);
    }

    io_sethandler(0x210a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_sethandler(0x211a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_sethandler(0x212a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_sethandler(0x213a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_sethandler(0x214a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_sethandler(0x215a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_sethandler(0x216a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
    io_sethandler(0x217a, 0x0002, in, NULL, NULL, out, NULL, NULL, et4000);
}

static uint8_t
et4000w32p_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const et4000w32p_t *et4000 = (et4000w32p_t *) priv;

    switch (addr) {
        case 0x00:
            return 0x0c; /* Tseng Labs */
        case 0x01:
            return 0x10;

        case 0x02:
            return (et4000->rev);
        case 0x03:
            return 0x32;

        case PCI_REG_COMMAND:
            return et4000->pci_regs[PCI_REG_COMMAND] | 0x80; /* Respond to IO and memory accesses */

        case 0x07:
            return 1 << 1; /* Medium DEVSEL timing */

        case 0x08:
            return (et4000->rev); /* Revision ID */
        case 0x09:
            return 0; /* Programming interface */

        case 0x0a:
            return 0x00; /* Supports VGA interface */
        case 0x0b:
            return 0x03; /* This has to be done in order to make this card work with the two 486 PCI machines. */

        case 0x10:
            return 0x00; /* Linear frame buffer address */
        case 0x11:
            return 0x00;
        case 0x12:
            return 0x00;
        case 0x13:
            return (et4000->linearbase >> 24);

        case 0x30:
            return et4000->onboard_vid ? 0x00 : (et4000->pci_regs[0x30] & 0x01); /* BIOS ROM address */
        case 0x31:
            return 0x00;
        case 0x32:
            return et4000->onboard_vid ? 0x00 : et4000->pci_regs[0x32];
        case 0x33:
            return et4000->onboard_vid ? 0x00 : et4000->pci_regs[0x33];

        case 0x3c: /* the interrupt line and pin */
            return et4000->pci_regs[0x3c];
        case 0x3d:
            return PCI_INTA;

        default:
            break;
    }

    return 0;
}

static void
et4000w32p_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;
    svga_t       *svga   = &et4000->svga;

    switch (addr) {
        case PCI_REG_COMMAND:
            et4000->pci_regs[PCI_REG_COMMAND] = (val & 0x23) | 0x80;
            if (val & PCI_COMMAND_IO)
                et4000w32p_io_set(et4000);
            else
                et4000w32p_io_remove(et4000);

            et4000w32p_recalcmapping(et4000);
            break;

        case 0x13:
            et4000->pci_regs[0x13] = val;
            et4000->linearbase &= 0x00c00000;
            et4000->linearbase |= (et4000->pci_regs[0x13] << 24);
            svga->crtc[0x30] &= 3;
            svga->crtc[0x30] |= ((et4000->linearbase & 0x3f000000) >> 22);
            et4000w32p_recalcmapping(et4000);
            break;

        case 0x3c:
            et4000->pci_regs[0x3c] = val;
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            if (et4000->onboard_vid)
                return;

            et4000->pci_regs[addr] = val;
            if (et4000->pci_regs[0x30] & 0x01) {
                uint32_t biosaddr = (et4000->pci_regs[0x32] << 16) | (et4000->pci_regs[0x33] << 24);
                et4000w32_log("ET4000 bios_rom enabled at %08x\n", biosaddr);
                mem_mapping_set_addr(&et4000->bios_rom.mapping, biosaddr, 0x8000);
            } else {
                et4000w32_log("ET4000 bios_rom disabled\n");
                mem_mapping_disable(&et4000->bios_rom.mapping);
            }
            return;

        default:
            break;
    }
}

static void *
et4000w32p_init(const device_t *info)
{
    et4000w32p_t *et4000 = calloc(1, sizeof(et4000w32p_t));

    et4000->core = !vgacore_legacy_forced();

    et4000->pci = (info->flags & DEVICE_PCI) ? 0x80 : 0x00;
    et4000->vlb = (info->flags & DEVICE_VLB) ? 0x40 : 0x00;

    uint32_t local = info->local;
    if (local == USE_CONFIG_BIOS)
        local = device_get_bios_local(info, device_get_config_bios("bios"));

    const uint64_t bios_flags = (info->local == USE_CONFIG_BIOS) ?
                                device_get_bios_flags(info, device_get_config_bios("bios")) :
                                0x0000000000000000ULL;

    et4000->card_type = local & 0xff;
    et4000->onboard_vid = (local >> 8) & 0xff;

    et4000->vram_size = device_get_config_int("memory");

    video_clamp_vram(bios_flags, &et4000->vram_size);

    if (info->flags & DEVICE_PCI)
        video_inform_card(&et4000->svga.timing, &timing_et4000w32_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else if (info->flags & DEVICE_VLB)
        video_inform_card(&et4000->svga.timing, &timing_et4000w32_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else
        video_inform_card(&et4000->svga.timing, &timing_et4000w32_isa, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    svga_init(info, &et4000->svga, et4000, et4000->vram_size << 20,
              et4000->core ? NULL : et4000w32p_recalctimings,
              et4000->core ? et4000w32_core_in : et4000w32p_in, et4000->core ? et4000w32_core_out : et4000w32p_out,
              et4000->core ? NULL : et4000w32p_hwcursor_draw,
              NULL);

    et4000->vram_mask        = (et4000->vram_size << 20) - 1;
    et4000->svga.decode_mask = (et4000->vram_size << 20) - 1;

    et4000->ramdac_type = BUILT_IN;
    if (et4000->core)
        et4000w32_core_init(et4000);
    et4000->svga.crtc[0x31] = 0x40;
    et4000->svga.miscout = 0x01;
    et4000->svga.bpp = 8;

    switch (et4000->card_type) {
        case MACHSPEED_VGA_GUI_2400S:
            /* ET4000/W32 */
            et4000->rev = ET4000W32;
            if (et4000->onboard_vid) {
                et4000->ramdac_type    = ATT49X;
                et4000->svga.ramdac    = device_add(&att490_ramdac_device);
                et4000->svga.clock_gen = device_add(&ics2494an_324_device);
                et4000->svga.getclock  = ics2494_getclock;
            } else {
                et4000->ramdac_type = ET4K_SDAC;

                rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32_MACHSPEED_VGA_GUI_2400S, 0xc0000, 0x8000, 0x7fff, 0,
                         MEM_MAPPING_EXTERNAL);

                et4000->svga.ramdac    = device_add(&tseng_ics5301_ramdac_device);
                et4000->svga.clock_gen = et4000->svga.ramdac;
                et4000->svga.getclock  = sdac_getclock;
                sdac_set_ref_clock(et4000->svga.ramdac, 14318184.0f);
                svga_recalctimings(&et4000->svga);
            }
            break;

        case AXIS_MICRODEVICE_ET4W32_5:
            /* ET4000/W32i rev B */
            et4000->rev = ET4000W32I_REVB;
            et4000->ramdac_type = ET4K_SDAC;

            rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32I_REVB_AXIS_MICRODEVICE, 0xc0000, 0x8000, 0x7fff, 0,
                     MEM_MAPPING_EXTERNAL);

            et4000->svga.ramdac    = device_add(&tseng_ics5301_ramdac_device);
            et4000->svga.clock_gen = et4000->svga.ramdac;
            et4000->svga.getclock  = sdac_getclock;
            sdac_set_ref_clock(et4000->svga.ramdac, 14318184.0f);
            svga_recalctimings(&et4000->svga);
            break;

        case HERCULES_DYNAMITE_PRO_VLB:
            /* ET4000/W32i rev B */
            et4000->rev = ET4000W32I_REVB;
            et4000->ramdac_type = ATT49X;

            rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32I_REVB_HERCULES_DYNAMITE_VLB_PRO, 0xc0000, 0x8000, 0x7fff, 0,
                     MEM_MAPPING_EXTERNAL);

            et4000->svga.ramdac    = device_add(&att490_ramdac_device);
            et4000->svga.clock_gen = device_add(&ics2494an_324_device);
            et4000->svga.getclock  = ics2494_getclock;
            break;

        case STB_LIGHTSPEED:
            /* ET4000/W32p rev B */
            et4000->rev = ET4000W32P_REVB;
            et4000->ramdac_type = STG170X;

            rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32P_REVB_STB, 0xc0000, 0x8000, 0x7fff, 0,
                     MEM_MAPPING_EXTERNAL);

            /* The STG1702 makes no clocks, and the BIOS never programs one: it only selects them, with
               the miscellaneous output register, CR34 bit 1 and CR31 bit 6. Each of its modes comes out
               at its standard rate with the ICS2494A-304's sixteen (1024x768: number 13, 44.9 MHz). */
            et4000->svga.ramdac    = device_add(&stg1702_ramdac_device);
            et4000->svga.clock_gen = device_add(&ics2494an_304_device);
            et4000->svga.getclock  = ics2494_getclock;
            break;

        case VIDEOMAGIC_ETW32PVS:
            /* ET4000/W32p rev B */
            et4000->rev = ET4000W32P_REVB;
            et4000->ramdac_type = STG170X;

            rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32P_REVB_VIDEOMAGIC, 0xc0000, 0x8000, 0x7fff, 0,
                     MEM_MAPPING_EXTERNAL);

            et4000->svga.ramdac    = device_add(&stg1703_ramdac_device);
            et4000->svga.clock_gen = et4000->svga.ramdac;
            et4000->svga.getclock  = stg_getclock;
            break;

        case CARDEX_REVC:
            /* ET4000/W32p rev C */
            et4000->rev = ET4000W32P_REVC;
            et4000->ramdac_type = ET4K_SDAC;

            rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32P_REVC_CARDEX, 0xc0000, 0x8000, 0x7fff, 0,
                     MEM_MAPPING_EXTERNAL);

            et4000->svga.ramdac    = device_add(&tseng_ics5341_ramdac_device);
            et4000->svga.clock_gen = et4000->svga.ramdac;
            et4000->svga.getclock  = sdac_getclock;
            sdac_set_ref_clock(et4000->svga.ramdac, 14318184.0f);
            svga_recalctimings(&et4000->svga);
            break;

        case CARDEX_REVD:
            /* ET4000/W32p rev D */
            et4000->rev = ET4000W32P_REVD;
            et4000->ramdac_type = STG170X;

            rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32P_REVD_CARDEX, 0xc0000, 0x8000, 0x7fff, 0,
                     MEM_MAPPING_EXTERNAL);

            et4000->svga.ramdac    = device_add(&stg1703_ramdac_device);
            et4000->svga.clock_gen = et4000->svga.ramdac;
            et4000->svga.getclock  = stg_getclock;
            break;

        case DIAMOND_STEALTH_32:
            /* ET4000/W32p rev D */
            et4000->rev = ET4000W32P_REVD;
            et4000->ramdac_type = STG170X;

            rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32P_REVD_DIAMOND, 0xc0000, 0x8000, 0x7fff, 0,
                     MEM_MAPPING_EXTERNAL);

            et4000->svga.ramdac    = device_add(&stg1702_ramdac_device);
            et4000->svga.clock_gen = device_add(&icd2061_device);
            et4000->svga.getclock  = icd2061_getclock;
            icd2061_set_clocks(et4000->svga.clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
            svga_recalctimings(&et4000->svga);
            break;

        case GENERIC_REVD:
            /* ET4000/W32p rev D */
            et4000->rev = ET4000W32P_REVD;
            et4000->ramdac_type = STG170X;

            rom_init(&et4000->bios_rom, BIOS_ROM_PATH_W32P_REVD, 0xc0000, 0x8000, 0x7fff, 0,
                     MEM_MAPPING_EXTERNAL);

            et4000->svga.ramdac    = device_add(&stg1703_ramdac_device);
            et4000->svga.clock_gen = et4000->svga.ramdac;
            et4000->svga.getclock  = stg_getclock;
            break;

        default:
            break;
    }

    /*The interleaved VRAM was introduced by the ET4000/W32i*/
    et4000->interleaved = ((et4000->vram_size == 2) && (et4000->rev != ET4000W32)) ? 1 : 0;

    if (info->flags & DEVICE_PCI) {
        if (!et4000->onboard_vid)
            mem_mapping_disable(&et4000->bios_rom.mapping);
    }
    if (et4000->core) {
        mem_mapping_add(&et4000->linear_mapping, 0, 0, et4000w32_core_lin_readb, et4000w32_core_lin_readw, et4000w32_core_lin_readl, et4000w32_core_lin_writeb, et4000w32_core_lin_writew, et4000w32_core_lin_writel, NULL, MEM_MAPPING_EXTERNAL, et4000);
        mem_mapping_add(&et4000->mmu_mapping, 0, 0, et4000w32_core_mmu_readb, et4000w32_core_mmu_readw, et4000w32_core_mmu_readl, et4000w32_core_mmu_writeb, et4000w32_core_mmu_writew, et4000w32_core_mmu_writel, NULL, MEM_MAPPING_EXTERNAL, et4000);
    } else {
        mem_mapping_add(&et4000->linear_mapping, 0, 0, svga_read_linear, svga_readw_linear, svga_readl_linear, svga_write_linear, svga_writew_linear, svga_writel_linear, NULL, MEM_MAPPING_EXTERNAL, &et4000->svga);
        mem_mapping_add(&et4000->mmu_mapping, 0, 0, et4000w32p_mmu_read, NULL, NULL, et4000w32p_mmu_write, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, et4000);
    }

    et4000w32p_io_set(et4000);

    if (info->flags & DEVICE_PCI) {
        /* Disabled at reset */
        if (!et4000->core)
            et4000->svga.vert_int_update = et4000w32p_vert_int_update;
        et4000->svga.crtc[0x11] |= 0x20;
    }

    if (info->flags & DEVICE_PCI)
        pci_add_card(et4000->onboard_vid ? PCI_ADD_VIDEO : PCI_ADD_NORMAL, et4000w32p_pci_read, et4000w32p_pci_write, et4000, &et4000->pci_slot);

    /* Hardwired bits: 00000000 1xx0x0xx */
    /* R/W bits:                 xx xxxx */
    /* PCem bits:                    111 */
    et4000->pci_regs[0x04] = 0x83;

    et4000->pci_regs[0x10] = 0x00;
    et4000->pci_regs[0x11] = 0x00;
    et4000->pci_regs[0x12] = 0xff;
    et4000->pci_regs[0x13] = 0xff;

    et4000->pci_regs[0x30] = 0x00;
    et4000->pci_regs[0x31] = 0x00;
    et4000->pci_regs[0x32] = 0x00;
    et4000->pci_regs[0x33] = 0xf0;

    et4000->svga.packed_chain4 = 1;
    et4000->svga.adv_flags |= (FLAG_PANNING_ATI | FLAG_EXT_AR);

    if (et4000->core) {
        svga_recalctimings(&et4000->svga);
        et4000w32_core_mapping(et4000);
    }

    return et4000;
}

static int
et4000w32_available(void)
{
    return rom_present(BIOS_ROM_PATH_W32_MACHSPEED_VGA_GUI_2400S);
}

static int
et4000w32i_isa_available(void)
{
    return rom_present(BIOS_ROM_PATH_W32I_REVB_AXIS_MICRODEVICE);
}

static int
et4000w32i_vlb_available(void)
{
    return rom_present(BIOS_ROM_PATH_W32I_REVB_HERCULES_DYNAMITE_VLB_PRO);
}

static void
et4000w32p_close(void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;

    if (et4000->core)
        vgacore_close(&et4000->svga);
    svga_close(&et4000->svga);

    free(et4000);
}

static void
et4000w32p_speed_changed(void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;

    svga_recalctimings(&et4000->svga);
}

static void
et4000w32p_force_redraw(void *priv)
{
    et4000w32p_t *et4000 = (et4000w32p_t *) priv;

    if (et4000->core)
        vgacore_invalidate(&et4000->svga);
    et4000->svga.fullchange = et4000->svga.monitor->mon_changeframecount;
}

static const device_config_t et4000w32_config[] = {
  // clang-format off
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
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

static const device_config_t et4000w32p_vlb_config[] = {
  // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "et4000w32p_nc_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Rev. B (STB Systems Lightspeed)",
                .internal_name = "et4000w32p_stb_revb_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('B' << 24) | STB_LIGHTSPEED,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVB_STB, "" }
            },
            {
                .name          = "Rev. B (VideoMagic ETW32PVS)",
                .internal_name = "et4000w32p_videomagic_revb_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('B' << 24) | VIDEOMAGIC_ETW32PVS,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVB_VIDEOMAGIC, "" }
            },
            {
                .name          = "Rev. C (Cardex)",
                .internal_name = "et4000w32p_revc_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('C' << 24) | CARDEX_REVC,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVC_CARDEX, "" }
            },
            {
                .name          = "Rev. D (Cardex)",
                .internal_name = "et4000w32p_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('D' << 24) | CARDEX_REVD,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVD_CARDEX, "" }
            },
            {
                .name          = "Rev. D (Diamond Stealth32)",
                .internal_name = "stealth32_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('D' << 24) | DIAMOND_STEALTH_32,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVD_DIAMOND, "" }
            },
            {
                .name          = "Rev. D (Generic)",
                .internal_name = "et4000w32p_nc_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('D' << 24) | GENERIC_REVD,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVD, "" }
            },
            { .files_no = 0 }
        },
    },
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
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

static const device_config_t et4000w32p_pci_config[] = {
  // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "et4000w32p_nc_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Rev. C (Cardex)",
                .internal_name = "et4000w32p_revc_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('C' << 24) | CARDEX_REVC,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVC_CARDEX, "" }
            },
            {
                .name          = "Rev. D (Cardex)",
                .internal_name = "et4000w32p_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('D' << 24) | CARDEX_REVD,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVD_CARDEX, "" }
            },
            {
                .name          = "Rev. D (Diamond Stealth32)",
                .internal_name = "stealth32_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('D' << 24) | DIAMOND_STEALTH_32,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVD_DIAMOND, "" }
            },
            {
                .name          = "Rev. D (Generic)",
                .internal_name = "et4000w32p_nc_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = ('D' << 24) | GENERIC_REVD,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_ROM_PATH_W32P_REVD, "" }
            },
            { .files_no = 0 }
        },
    },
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
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t et4000w32_isa_device = {
    .name          = "Tseng Labs ET4000/w32 ISA",
    .internal_name = "et4000w32",
    .flags         = DEVICE_ISA16,
    .local         = MACHSPEED_VGA_GUI_2400S,
    .init          = et4000w32p_init,
    .close         = et4000w32p_close,
    .reset         = NULL,
    .available     = et4000w32_available,
    .speed_changed = et4000w32p_speed_changed,
    .force_redraw  = et4000w32p_force_redraw,
    .config        = et4000w32_config
};

const device_t et4000w32_vlb_device = {
    .name          = "Tseng Labs ET4000/w32 VLB",
    .internal_name = "et4000w32_vlb",
    .flags         = DEVICE_VLB,
    .local         = MACHSPEED_VGA_GUI_2400S,
    .init          = et4000w32p_init,
    .close         = et4000w32p_close,
    .reset         = NULL,
    .available     = et4000w32_available,
    .speed_changed = et4000w32p_speed_changed,
    .force_redraw  = et4000w32p_force_redraw,
    .config        = et4000w32_config
};

const device_t et4000w32_onboard_device = {
    .name          = "Tseng Labs ET4000/w32 ISA (On-Board)",
    .internal_name = "et4000w32_onboard",
    .flags         = DEVICE_ISA16,
    .local         = MACHSPEED_VGA_GUI_2400S | 0x100,
    .init          = et4000w32p_init,
    .close         = et4000w32p_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = et4000w32p_speed_changed,
    .force_redraw  = et4000w32p_force_redraw,
    .config        = et4000w32_config
};

const device_t et4000w32i_isa_device = {
    .name          = "Tseng Labs ET4000/w32i ISA",
    .internal_name = "et4000w32i",
    .flags         = DEVICE_ISA16,
    .local         = AXIS_MICRODEVICE_ET4W32_5,
    .init          = et4000w32p_init,
    .close         = et4000w32p_close,
    .reset         = NULL,
    .available     = et4000w32i_isa_available,
    .speed_changed = et4000w32p_speed_changed,
    .force_redraw  = et4000w32p_force_redraw,
    .config        = et4000w32_config
};

const device_t et4000w32i_vlb_device = {
    .name          = "Tseng Labs ET4000/w32i VLB",
    .internal_name = "et4000w32i_vlb",
    .flags         = DEVICE_VLB,
    .local         = HERCULES_DYNAMITE_PRO_VLB,
    .init          = et4000w32p_init,
    .close         = et4000w32p_close,
    .reset         = NULL,
    .available     = et4000w32i_vlb_available,
    .speed_changed = et4000w32p_speed_changed,
    .force_redraw  = et4000w32p_force_redraw,
    .config        = et4000w32_config
};

const device_t et4000w32p_vlb_device = {
    .name          = "Tseng Labs ET4000/w32p VLB",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Cardex Rev. D variant uses the internal name without _migrated that
       would be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "et4000w32p_migrated_vlb",
    .flags         = DEVICE_VLB,
    .local         = USE_CONFIG_BIOS,
    .init          = et4000w32p_init,
    .close         = et4000w32p_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = et4000w32p_speed_changed,
    .force_redraw  = et4000w32p_force_redraw,
    .config        = et4000w32p_vlb_config
};

const device_t et4000w32p_pci_device = {
    .name          = "Tseng Labs ET4000/w32p PCI",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Cardex Rev. D variant uses the internal name without _migrated that
       would be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "et4000w32p_migrated_pci",
    .flags         = DEVICE_PCI,
    .local         = USE_CONFIG_BIOS,
    .init          = et4000w32p_init,
    .close         = et4000w32p_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = et4000w32p_speed_changed,
    .force_redraw  = et4000w32p_force_redraw,
    .config        = et4000w32p_pci_config
};
