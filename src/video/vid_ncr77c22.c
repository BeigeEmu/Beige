/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NCR 77C22E VGA emulation: the Aquarius VGA-22 (16-bit ISA, Sierra
 *          SC11483 RAMDAC, ICS2494 clock synthesizer, NCR & Award BIOS N2.6).
 *
 *          Register map from the BIOS (its mode set and its banked pixel and
 *          text routines) and the VGADOC NCR notes:
 *          - SR05 bit 0 opens the extended registers (SR08 up, CR30 up); bit 2
 *            opens the configuration bits (SR1E 1:0, SR1F 5, SR23 3:0, SR27 1).
 *          - SR08 version: product 2 (77C22E), revision below 8.
 *          - SR18/19 primary, SR1C/1D secondary host offset, SR1A/1B display
 *            offset, all in 16-unit steps of the memory (plane) address, used
 *            while SR1E bit 4 is set (bit 2 reads from the secondary, bit 3
 *            adds the display offset). The BIOS banks 256-colour modes with
 *            SR18 = 64K bank * 4 and 16-colour modes with SR18 = bank * 16.
 *          - SR1F bit 4 with bits 3:0 the character clock width (4 in the
 *            256-colour modes: CR01 counts 4-pixel characters), bit 6 clock
 *            select bit 2.
 *          - SR20 bit 0 a 128K window, bit 1 extended (packed) chain-4.
 *          - SR21 bit 0 the 8-bit pixel path of the 256-colour modes.
 *          - CR30 horizontal bit 8s (total, display end, blank, retrace) and
 *            bit 4 interlace; CR31 start address bits 19:16 and offset bit 8.
 *          Not modelled: the hardware cursor (SR0A-17), colour expansion
 *          (SR24-26) and the 16-bit pixel modes (SR21 bits 5:4).
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
#include <beige/plat_unused.h>
#include "cpu.h"

#define BIOS_AQUARIUS_VGA22_PATH "roms/video/ncr/aquarius_vga22_ncr77c22e_n2.6.bin"

typedef struct ncr77c22_t {
    svga_t svga;

    rom_t bios_rom;

    uint32_t vram_size;

    uint8_t sr[0x30]; /* extended sequencer registers 05h-2Fh */
    uint8_t cr[0x10]; /* extended CRTC registers 30h-3Fh */

    uint8_t vse;   /* 46E8h */
    uint8_t pos2;  /* 102h */
} ncr77c22_t;

static video_timings_t timing_ncr77c22_isa = { .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 5, .read_w = 5, .read_l = 10 };

/* SR1F bits 3:0 with bit 4 set: the character clock width. */
static const uint8_t ncr_font_width[16] = { 4, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 16, 16, 16, 16, 16 };

/* The ICS2494 on the card, selected by MISC 3:2 and SR1F bit 6. Its mask
   (9213-253) is not documented: 0-3 follow the BIOS's modes (640, 800 and
   1024 non-interlaced), 7 its interlaced 1024x768; the rest are the usual
   ICS2494 frequencies. */
static const double ncr_clocks[8] = {
    25175000.0, 28322000.0, 40000000.0, 65000000.0,
    50350000.0, 56644000.0, 36000000.0, 44900000.0
};

static int
ncr_ext(const ncr77c22_t *ncr)
{
    return ncr->sr[5] & 1;
}

static void
ncr_recalc_fast(svga_t *svga)
{
    svga->fast = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) &&
                 ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) &&
                 !(svga->adv_flags & FLAG_ADDR_BY8);
}

/* Banks are host offsets in 16-unit steps of the memory (plane) address. The
   SVGA core adds a bank before turning the CPU address into a memory address:
   in packed chain-4 a CPU byte is a memory byte (4 a plane address), in the
   planar modes the CPU address is the plane address. */
static void
ncr_recalc_banks(ncr77c22_t *ncr)
{
    svga_t  *svga = &ncr->svga;
    uint32_t prim = (ncr->sr[0x18] << 8) | ncr->sr[0x19];
    uint32_t sec  = (ncr->sr[0x1c] << 8) | ncr->sr[0x1d];
    int      shift = svga->chain4 ? 6 : 4;

    if (ncr->sr[0x1e] & 0x10) {
        svga->write_bank = prim << shift;
        svga->read_bank  = ((ncr->sr[0x1e] & 0x04) ? sec : prim) << shift;
    } else {
        svga->write_bank = 0;
        svga->read_bank  = 0;
    }
}

static void
ncr_update_chain4(ncr77c22_t *ncr)
{
    svga_t *svga = &ncr->svga;

    svga->chain4 = (svga->chain4 & ~0x10) | ((ncr->sr[0x20] & 0x02) ? 0x10 : 0x00);
    ncr_recalc_fast(svga);
    ncr_recalc_banks(ncr);
}

static void
ncr_update_latch(ncr77c22_t *ncr)
{
    svga_t *svga = &ncr->svga;

    svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
    svga->memaddr_latch |= (ncr->cr[1] & 0x0f) << 16;
    if ((ncr->sr[0x1e] & 0x18) == 0x18)
        svga->memaddr_latch += ((ncr->sr[0x1a] << 8) | ncr->sr[0x1b]) << 4;
}

static void
ncr77c22_out(uint16_t addr, uint8_t val, void *priv)
{
    ncr77c22_t *ncr  = (ncr77c22_t *) priv;
    svga_t     *svga = &ncr->svga;
    uint8_t     old;
    uint8_t     idx;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c5:
            idx = svga->seqaddr;
            if (idx < 5)
                break;
            if (idx >= 0x30)
                return;
            if ((idx > 5) && !ncr_ext(ncr))
                return;
            switch (idx) {
                case 0x08: /* version, read-only */
                    return;
                case 0x1e:
                    if (!(ncr->sr[5] & 4))
                        val = (val & ~0x03) | (ncr->sr[0x1e] & 0x03);
                    break;
                case 0x1f:
                    if (!(ncr->sr[5] & 4))
                        val = (val & ~0x20) | (ncr->sr[0x1f] & 0x20);
                    break;
                case 0x23:
                    if (!(ncr->sr[5] & 4))
                        val = (val & ~0x0f) | (ncr->sr[0x23] & 0x0f);
                    break;
                case 0x27:
                    if (!(ncr->sr[5] & 4))
                        val = (val & ~0x02) | (ncr->sr[0x27] & 0x02);
                    break;
                default:
                    break;
            }
            old          = ncr->sr[idx];
            ncr->sr[idx] = val;
            if (old == val)
                return;
            switch (idx) {
                case 0x18:
                case 0x19:
                case 0x1c:
                case 0x1d:
                    ncr_recalc_banks(ncr);
                    break;
                case 0x1e:
                    ncr_recalc_banks(ncr);
                    ncr_update_latch(ncr);
                    svga->fullchange = changeframecount;
                    break;
                case 0x1a:
                case 0x1b:
                    ncr_update_latch(ncr);
                    svga->fullchange = 3;
                    break;
                case 0x20:
                    ncr_update_chain4(ncr);
                    break;
                case 0x1f:
                case 0x21:
                    svga->fullchange = changeframecount;
                    svga_recalctimings(svga);
                    break;
                default:
                    break;
            }
            return;

        case 0x3c4:
            svga->seqaddr = val & 0x3f;
            return;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
            return;

        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            return;

        case 0x3d5:
            idx = svga->crtcreg;
            if (idx >= 0x30) {
                if (!ncr_ext(ncr))
                    return;
                old               = ncr->cr[idx & 0x0f];
                ncr->cr[idx & 0x0f] = val;
                if (old != val) {
                    if (idx == 0x31)
                        ncr_update_latch(ncr);
                    svga->fullchange = changeframecount;
                    svga_recalctimings(svga);
                }
                return;
            }
            if (idx >= 0x19)
                return;
            if ((idx < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((idx == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old             = svga->crtc[idx];
            svga->crtc[idx] = val;
            if (old != val) {
                if ((idx < 0x0e) || (idx > 0x10)) {
                    if ((idx == 0x0c) || (idx == 0x0d)) {
                        svga->fullchange = 3;
                        ncr_update_latch(ncr);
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

    /* SR04 rewrites chain-4: keep the extended chain-4 and the bank shift. */
    if ((addr == 0x3c5) && (svga->seqaddr == 4))
        ncr_update_chain4(ncr);
    else if ((addr == 0x3cf) && ((svga->gdcaddr & 0x0f) == 6))
        ncr_recalc_banks(ncr);
}

static uint8_t
ncr77c22_in(uint16_t addr, void *priv)
{
    ncr77c22_t *ncr  = (ncr77c22_t *) priv;
    svga_t     *svga = &ncr->svga;
    uint8_t     idx;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c4:
            return svga->seqaddr;

        case 0x3c5:
            idx = svga->seqaddr;
            if (idx < 5)
                return svga_in(addr, svga);
            if (idx >= 0x30)
                return 0xff;
            if ((idx > 5) && !ncr_ext(ncr))
                return 0xff;
            return ncr->sr[idx];

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            return sc1148x_ramdac_in(addr, 0, svga->ramdac, svga);

        case 0x3d4:
            return svga->crtcreg;

        case 0x3d5:
            idx = svga->crtcreg;
            if (idx >= 0x30)
                return ncr_ext(ncr) ? ncr->cr[idx & 0x0f] : 0xff;
            if (idx >= 0x19)
                return 0xff;
            return svga->crtc[idx];

        default:
            break;
    }

    return svga_in(addr, svga);
}

static void
ncr77c22_vse_out(uint16_t addr, uint8_t val, void *priv)
{
    ncr77c22_t *ncr = (ncr77c22_t *) priv;

    if (addr == 0x46e8)
        ncr->vse = val;
    else if (ncr->vse & 0x10) /* setup mode: POS 102h */
        ncr->pos2 = val;
}

static uint8_t
ncr77c22_vse_in(uint16_t addr, void *priv)
{
    const ncr77c22_t *ncr = (const ncr77c22_t *) priv;

    if (addr == 0x46e8)
        return ncr->vse;
    if (ncr->vse & 0x10)
        return ncr->pos2;
    return 0xff;
}

static void
ncr77c22_recalctimings(svga_t *svga)
{
    ncr77c22_t *ncr  = (ncr77c22_t *) svga->priv;
    uint8_t     cr30 = ncr->cr[0];
    int         clk  = ((svga->miscout >> 2) & 3) | ((ncr->sr[0x1f] & 0x40) ? 4 : 0);
    int         graphics = (svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1);

    if (cr30 & 0x01)
        svga->htotal += 0x100;
    if (cr30 & 0x04)
        svga->hblankstart += 0x100;

    svga->rowoffset = svga->crtc[0x13] | ((ncr->cr[1] & 0x10) << 4);
    ncr_update_latch(ncr);

    if (graphics && (svga->crtc[0x17] & 0x80) && !svga->scrblank) {
        int chars = svga->crtc[1] + ((cr30 & 0x02) ? 0x100 : 0) + 1;

        if (ncr->sr[0x1f] & 0x10) {
            svga->dots_per_clock = ncr_font_width[ncr->sr[0x1f] & 0x0f];
            if (svga->seqregs[1] & 8)
                svga->dots_per_clock <<= 1;
        }
        svga->hdisp = chars * svga->dots_per_clock;
        svga->interlace = !!(cr30 & 0x10);
    }

    svga->clock = (cpuclock * (double) (1ULL << 32)) / ncr_clocks[clk];
}

static void *
ncr77c22_init(const device_t *info)
{
    ncr77c22_t *ncr  = calloc(1, sizeof(ncr77c22_t));
    svga_t     *svga = &ncr->svga;

    ncr->vram_size = device_get_config_int("memory") << 10;

    rom_init(&ncr->bios_rom, BIOS_AQUARIUS_VGA22_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

    video_inform(VIDEO_FLAG_TYPE_SPECIAL, &timing_ncr77c22_isa);

    svga_init(info, svga, ncr, ncr->vram_size,
              ncr77c22_recalctimings, ncr77c22_in, ncr77c22_out, NULL, NULL);

    svga->ramdac = device_add(&sc11483_ramdac_device);

    svga->packed_chain4 = 1;

    /* Reset and strap values. */
    ncr->sr[0x08] = 0x20;                                   /* 77C22E, revision 0 */
    ncr->sr[0x1e] = (ncr->vram_size >= (1 << 20)) ? 0x01 : 0x00; /* 256K x 4 DRAMs */
    ncr->sr[0x22] = 0x03;                                   /* 16-bit memory and I/O */
    ncr->sr[0x23] = (ncr->vram_size >= (1 << 20)) ? 0x01 : 0x00; /* 32-bit memory path */

    io_sethandler(0x03c0, 0x20, ncr77c22_in, NULL, NULL, ncr77c22_out, NULL, NULL, ncr);
    io_sethandler(0x46e8, 1, ncr77c22_vse_in, NULL, NULL, ncr77c22_vse_out, NULL, NULL, ncr);
    io_sethandler(0x0102, 1, ncr77c22_vse_in, NULL, NULL, ncr77c22_vse_out, NULL, NULL, ncr);

    svga->miscout = 1;

    return ncr;
}

static int
aquarius_vga22_available(void)
{
    return rom_present(BIOS_AQUARIUS_VGA22_PATH);
}

static void
ncr77c22_close(void *priv)
{
    ncr77c22_t *ncr = (ncr77c22_t *) priv;

    svga_close(&ncr->svga);

    free(ncr);
}

static void
ncr77c22_speed_changed(void *priv)
{
    ncr77c22_t *ncr = (ncr77c22_t *) priv;

    svga_recalctimings(&ncr->svga);
}

static void
ncr77c22_force_redraw(void *priv)
{
    ncr77c22_t *ncr = (ncr77c22_t *) priv;

    ncr->svga.fullchange = changeframecount;
}

static const device_config_t ncr77c22_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1024,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value = 512  },
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t aquarius_vga22_device = {
    .name          = "Aquarius VGA-22 (NCR 77C22E)",
    .internal_name = "aquarius_vga22",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = ncr77c22_init,
    .close         = ncr77c22_close,
    .reset         = NULL,
    .available     = aquarius_vga22_available,
    .speed_changed = ncr77c22_speed_changed,
    .force_redraw  = ncr77c22_force_redraw,
    .config        = ncr77c22_config
};
