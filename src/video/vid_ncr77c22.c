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
 *          - SR26 colour expansion (SR24/25 colours, bit 4's pixel mask) and
 *            the 64-bit latch, as the NCR Windows 3.1 drivers use them; the
 *            hardware cursor (SR0A-17, with blink and the pixel mask).
 *          On the new VGA core (vid_vga_core.c; BEIGE_VGA_LEGACY_CORE=1: the old
 *          one).
 *          Not modelled: the 16-bit pixel modes and packed nibbles (SR21 bits
 *          5:4 and 1), SR26 bit 2 (expansion mode 2), bit 5 (packed colour
 *          compare: the colour it compares with is not documented) and bit 7
 *          (address toggle).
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
#include <beige/vid_vga_core.h>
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

    /* The 64-bit read latch: every read loads the even and odd plane
       addresses of its pair; SR26 bit 6 makes write mode 1 and the colour
       expansion use the half of the address written. */
    uint32_t qlatch[2];

    uint32_t line_addr; /* the memory address of the line just rendered */

    int core; /* on the new core */
} ncr77c22_t;

static video_timings_t timing_ncr77c22_isa = { .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 5, .read_w = 5, .read_l = 10 };

/* SR1F bits 3:0 with bit 4 set: the character clock width. */
static const uint8_t ncr_font_width[16] = { 4, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 16, 16, 16, 16, 16 };

/* The ICS2494N-253 on the card, ICS's standard pattern for the NCR 77C22E
   (ICS2494 data sheet, "Standard Patterns"), selected by MISC 3:2 (FS0, FS1)
   and SR1F bit 6 (FS2); FS3 has no source on the 77C22E, so 8-F (25.175,
   28.322, ext, ext, 60, 80, ext, ext) are out of reach. NCR's 800x600 32K
   driver selects 7 with a 2052 x 650 byte frame: 75 MHz makes it 56 Hz. The
   BIOS's interlaced 1024x768 modes (5Bh, 61h) select 7 too, with 8514/A
   timings (1264 x 408 a field) that want 44.9 MHz: its tables suit cards with
   discrete oscillators. On a card with a synthesizer (SR1F bit 5, below)
   HIGH_RES.SYS puts in its own: 1024x768 interlaced on 4 (44.9 MHz), 800x600
   on 5 (50 MHz, 1040 x 666: VESA's 72 Hz). */
static const double ncr_clocks[8] = {
    25175000.0, 28322000.0, 40000000.0, 65000000.0,
    44900000.0, 50000000.0, 130000000.0, 75000000.0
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

/* Hardware cursor (SR0A-17): 32 pixels wide, 16-128 lines, at SR0D/0E, SR0F/10
   less the hot spot (SR11, SR12). Its bitmap is at plane address SR13/14 (plus
   the SR15/16 offset times 16 with extended memory on): per line four bytes
   of the AND map, then four of the XOR map; on the 77C22E (revision below 8)
   pixel n is bit n & 7 of byte n >> 3 (the NCR driver bit-reverses Windows'
   masks for it). AND 0 XOR 0 is SR0B, AND 0 XOR 1 SR0A, AND 1 the screen,
   inverted with XOR 1. */
static void
ncr_update_cursor(ncr77c22_t *ncr)
{
    svga_t  *svga = &ncr->svga;
    int      x    = ((ncr->sr[0x0d] & 0x07) << 8) | ncr->sr[0x0e];
    int      y    = ((ncr->sr[0x0f] & 0x03) << 8) | ncr->sr[0x10];
    uint32_t base = (ncr->sr[0x13] << 8) | ncr->sr[0x14];

    if (ncr->sr[0x1e] & 0x10)
        base += ((ncr->sr[0x15] << 8) | ncr->sr[0x16]) << 4;

    svga->hwcursor.ena       = ncr_ext(ncr) && (ncr->sr[0x0c] & 0x01);
    svga->hwcursor.cur_xsize = 32;
    svga->hwcursor.cur_ysize = 16 << ((ncr->sr[0x0c] >> 1) & 3);
    x -= ncr->sr[0x11] & 0x1f;
    y -= ncr->sr[0x12] & 0x7f;
    svga->hwcursor.xoff = (x < 0) ? -x : 0;
    svga->hwcursor.yoff = (y < 0) ? -y : 0;
    svga->hwcursor.x    = (x < 0) ? 0 : x;
    svga->hwcursor.y    = (y < 0) ? 0 : y;
    svga->hwcursor.addr = (base << 2) + svga->hwcursor.yoff * 8;
}

static void
ncr77c22_hwcursor_draw(svga_t *svga, int displine)
{
    const ncr77c22_t *ncr  = (ncr77c22_t *) svga->priv;
    uint32_t          addr;
    uint32_t          and_map;
    uint32_t          xor_map;
    uint8_t           mask = ncr->sr[0x17];
    uint32_t          fg   = svga->pallook[ncr->sr[0x0a] & svga->dac_mask];
    uint32_t          bg   = svga->pallook[ncr->sr[0x0b] & svga->dac_mask];
    uint32_t          line;
    uint32_t         *p;
    int               idx_ok;

    /* Interlaced, each field draws every other cursor row: the odd field
       starts at row 1, and every line steps two rows (8 bytes a row). */
    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 8;
    addr = svga->hwcursor_latch.addr;

    /* Blink (SR0C bit 4): on for 8 frames and off for 8, or 16 and 16 with
       bit 3. The cursor's lines stay marked changed, so they are drawn again
       without it. */
    if ((ncr->sr[0x0c] & 0x10) && (svga->blink & ((ncr->sr[0x0c] & 0x08) ? 0x10 : 0x08)))
        goto next_row;

    /* The pixel mask (SR17) takes only its bits of a pixel from the cursor,
       the others from the screen. That needs the screen's index, which the
       8-bit path (packed, a byte a pixel) gives; elsewhere the cursor is
       drawn whole. */
    idx_ok = (mask != 0xff) && (ncr->sr[0x21] & 0x01) && (svga->bpp == 8) && svga->attr_palette_enable;
    line   = ncr->line_addr + svga->hwcursor_latch.x;

    and_map = svga->vram[addr & svga->vram_mask] | (svga->vram[(addr + 1) & svga->vram_mask] << 8) |
              (svga->vram[(addr + 2) & svga->vram_mask] << 16) | ((uint32_t) svga->vram[(addr + 3) & svga->vram_mask] << 24);
    xor_map = svga->vram[(addr + 4) & svga->vram_mask] | (svga->vram[(addr + 5) & svga->vram_mask] << 8) |
              (svga->vram[(addr + 6) & svga->vram_mask] << 16) | ((uint32_t) svga->vram[(addr + 7) & svga->vram_mask] << 24);

    p = &svga->monitor->target_buffer->line[displine][svga->x_add + svga->hwcursor_latch.x];
    for (int px = svga->hwcursor_latch.xoff; px < 32; px++, p++) {
        int a = (and_map >> px) & 1;
        int b = (xor_map >> px) & 1;

        if (svga->hwcursor_latch.x + px - svga->hwcursor_latch.xoff >= svga->hdisp)
            break;
        if (idx_ok) {
            uint8_t scr = svga->vram[(line + px - svga->hwcursor_latch.xoff) & svga->vram_display_mask];

            if (!a)
                *p = svga->pallook[((ncr->sr[b ? 0x0a : 0x0b] & mask) | (scr & ~mask)) & svga->dac_mask];
            else if (b)
                *p = svga->pallook[(scr ^ mask) & svga->dac_mask];
        } else if (!a)
            *p = b ? fg : bg;
        else if (b)
            *p ^= 0xffffff;
    }

next_row:
    svga->hwcursor_latch.addr += 8;
    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 8;
}

static void
ncr77c22_render_post(svga_t *svga, uint32_t memaddr)
{
    ncr77c22_t *ncr = (ncr77c22_t *) svga->priv;

    ncr->line_addr = memaddr;
}

/* The plane address a CPU access reaches, or -1 outside the window. */
static int32_t
ncr_plane_addr(ncr77c22_t *ncr, uint32_t addr, int write)
{
    svga_t  *svga = &ncr->svga;
    uint32_t a    = svga_decode_addr(svga, addr, write);

    if (a == 0xffffffff)
        return -1;
    if (svga->chain4)
        a >>= 2;
    return (int32_t) (a & (svga->vram_mask >> 2));
}

static void
ncr_load_qlatch(ncr77c22_t *ncr, int32_t pa)
{
    svga_t *svga = &ncr->svga;

    if (pa < 0)
        return;
    ncr->qlatch[0] = *(uint32_t *) &svga->vram[((pa & ~1) << 2) & svga->vram_mask];
    ncr->qlatch[1] = *(uint32_t *) &svga->vram[((pa | 1) << 2) & svga->vram_mask];
}

static uint8_t
ncr77c22_mem_read(uint32_t addr, void *priv)
{
    ncr77c22_t *ncr = (ncr77c22_t *) priv;
    uint8_t     ret = svga_read(addr, &ncr->svga);

    ncr_load_qlatch(ncr, ncr_plane_addr(ncr, addr, 0));
    return ret;
}

static uint16_t
ncr77c22_mem_readw(uint32_t addr, void *priv)
{
    return ncr77c22_mem_read(addr, priv) | (ncr77c22_mem_read(addr + 1, priv) << 8);
}

/* Colour expansion (SR26 bit 0) in the planar (not extended chain-4) view: the
   CPU byte picks SR24 (bit set) or SR25 for each pixel -- with bit 1 the top
   four bits for the four 8-bit pixels of the plane address (bit 7 the first),
   without it each bit for a 16-colour pixel. Then the GR03 function with the
   latch, the GR08 bit mask and the map mask, as write mode 0 does. */
static void
ncr_expand_write(ncr77c22_t *ncr, int32_t pa, uint8_t val)
{
    svga_t  *svga  = &ncr->svga;
    uint8_t  fg    = ncr->sr[0x24];
    uint8_t  bg    = ncr->sr[0x25];
    uint32_t latch = (ncr->sr[0x26] & 0x40) ? ncr->qlatch[pa & 1] : svga->latch.d[0];
    uint32_t vaddr = (pa << 2) & svga->vram_mask;
    uint8_t  mask  = svga->gdcreg[8];
    /* With 256-colour expansion and SR26 bit 4 (packed pixel mask) a plane
       byte is a pixel, and GR08's top four bits mask whole pixels, bit 7 the
       first, as the expansion's four bits pick them (an inference: NCR.TXT
       only says to set it with bit 1; NCR's drivers write 3Bh with GR08 FFh,
       the same either way). */
    int      pmask = (ncr->sr[0x26] & 0x12) == 0x12;

    if (vaddr >= svga->vram_max)
        return;
    svga->changedvram[vaddr >> 12] = svga->monitor->mon_changeframecount;

    for (int p = 0; p < 4; p++) {
        uint8_t l = latch >> (p * 8);
        uint8_t d;

        if (!(svga->seqregs[2] & (1 << p)))
            continue;
        if (ncr->sr[0x26] & 0x02)
            d = (val & (0x80 >> p)) ? fg : bg;
        else
            d = (((fg >> p) & 1) ? val : 0) | (((bg >> p) & 1) ? (uint8_t) ~val : 0);
        switch (svga->gdcreg[3] & 0x18) {
            case 0x08:
                d &= l;
                break;
            case 0x10:
                d |= l;
                break;
            case 0x18:
                d ^= l;
                break;
            default:
                break;
        }
        if (pmask)
            svga->vram[vaddr | p] = (mask & (0x80 >> p)) ? d : l;
        else
            svga->vram[vaddr | p] = (d & mask) | (l & ~mask);
    }
}

static void
ncr77c22_mem_write(uint32_t addr, uint8_t val, void *priv)
{
    ncr77c22_t *ncr  = (ncr77c22_t *) priv;
    svga_t     *svga = &ncr->svga;

    if (ncr->sr[0x26] & 0x41) {
        int32_t pa = ncr_plane_addr(ncr, addr, 1);

        if (pa < 0)
            return;
        if ((ncr->sr[0x26] & 0x01) && !svga->chain4) {
            cycles -= video_timing_get(&svga->timing)->write_b;
            ncr_expand_write(ncr, pa, val);
            return;
        }
        if (ncr->sr[0x26] & 0x40)
            svga->latch.d[0] = ncr->qlatch[pa & 1];
    }
    svga_write(addr, val, svga);
}

static void
ncr77c22_mem_writew(uint32_t addr, uint16_t val, void *priv)
{
    ncr77c22_t *ncr = (ncr77c22_t *) priv;

    if (ncr->sr[0x26] & 0x41) {
        ncr77c22_mem_write(addr, val & 0xff, priv);
        ncr77c22_mem_write(addr + 1, val >> 8, priv);
    } else
        svga_writew(addr, val, &ncr->svga);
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
            if ((idx >= 0x0c) && (idx <= 0x16))
                ncr_update_cursor(ncr);
            switch (idx) {
                case 0x05:
                    ncr_update_cursor(ncr);
                    break;
                case 0x18:
                case 0x19:
                case 0x1c:
                case 0x1d:
                    ncr_recalc_banks(ncr);
                    break;
                case 0x1e:
                    ncr_recalc_banks(ncr);
                    ncr_update_latch(ncr);
                    ncr_update_cursor(ncr);
                    svga->fullchange = svga->monitor->mon_changeframecount;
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
                    svga->fullchange = svga->monitor->mon_changeframecount;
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
                    svga->fullchange = svga->monitor->mon_changeframecount;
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

        /* The 8-bit pixel path shows 256 colours whatever GR05 bit 6 says:
           NCR's Windows drivers write GR05 with the write mode alone. */
        if ((ncr->sr[0x21] & 0x01) && svga->attr_palette_enable) {
            svga->map8   = svga->pallook;
            svga->render = svga->lowres ? svga_render_8bpp_lowres : svga_render_8bpp_highres;
        }

        /* HiColor: the SC11483 takes two bytes a pixel from the 8-bit path
           (NCR's 32K drivers double the horizontal timing of a 256-colour
           BIOS mode and set the DAC's command register). */
        if ((svga->bpp == 15) || (svga->bpp == 16)) {
            svga->hdisp >>= 1;
            svga->dots_per_clock >>= 1;
            if (svga->attr_palette_enable)
                svga->render = (svga->bpp == 15) ? svga_render_15bpp_highres : svga_render_16bpp_highres;
        }
    }

    svga->clock = (cpuclock * (double) (1ULL << 32)) / ncr_clocks[clk];
}

/* ---------------------------------------------------------------------------
   The same chip on the new VGA core (vid_vga_core.c).
   ------------------------------------------------------------------------- */

static double
ncr_core_clock(svga_t *svga, int sel)
{
    const ncr77c22_t *ncr = (const ncr77c22_t *) svga->priv;

    return ncr_clocks[sel | ((ncr->sr[0x1f] & 0x40) ? 4 : 0)];
}

static void
ncr_core_timing(svga_t *svga)
{
    const ncr77c22_t *ncr  = (const ncr77c22_t *) svga->priv;
    vgacore_t        *c    = (vgacore_t *) svga->vgacore;
    uint8_t           cr30 = ncr->cr[0];
    int               gfx  = svga->gdcreg[6] & 1;
    int               w    = ncr_font_width[ncr->sr[0x1f] & 0x0f];

    c->htotal += (cr30 & 0x01) << 8;
    c->hdispend += (cr30 & 0x02) << 7;
    c->hblank_start |= (cr30 & 0x04) << 6;
    c->hsync_start |= (cr30 & 0x08) << 5;
    c->ext.ilace = (cr30 & 0x10) && gfx;
    if (c->ext.ilace)
        c->dscan = 0;

    c->ext.start_hi = (uint32_t) (ncr->cr[1] & 0x0f) << 16;
    c->ext.row_hi   = (ncr->cr[1] & 0x10) << 4;
    if ((ncr->sr[0x1e] & 0x18) == 0x18)
        c->ext.start_add = c->ext.cursor_add = ((ncr->sr[0x1a] << 8) | ncr->sr[0x1b]) << 4;

    /* The character clock. Where the dots past the eighth of a wider font (10
       to 16 dots) come from is not documented: they are taken to be as the
       ninth is, background but for the line graphics characters. */
    if ((ncr->sr[0x1f] & 0x10) && ((w != 4) || gfx))
        c->dots = w;

    /* Extended chain 4 packs: the plane address is the CPU's divided by 4, and
       the address counter's as it is. */
    c->ext.chain4 = ncr->sr[0x20] & 0x02;
    if (c->ext.chain4)
        c->flags |= VGACORE_PACKED_C4;
    else
        c->flags &= ~VGACORE_PACKED_C4;

    c->ext.card_write = ncr->sr[0x26] & 0x01;

    /* The 8-bit pixel path shows 256 colours whatever GR05 bit 6 says: NCR's
       Windows drivers write GR05 with the write mode alone. */
    if (gfx && (ncr->sr[0x21] & 0x02) && (c->dots == 8)) {
        /* Packed nibbles: a byte is two 4-bit pixels, so the four bytes at an
           address are the character's eight. NCR.TXT doesn't say which nibble
           is shown first (taken: the upper one, as the colour expansion takes
           its bits) nor whether the attribute palette is in the way (taken: no,
           as on the 8-bit path); no software seen sets it. */
        c->ext.pix4p = 2;
    } else if (gfx && (ncr->sr[0x21] & 0x01)) {
        if (c->dots == 4)
            c->ext.pix8 = 2;
        else if ((c->dots == 8) && !(svga->attrregs[0x10] & 0x40))
            c->ext.pix8 = 1;
        /* The SC11483 takes two bytes a pixel. */
        if (c->ext.pix8 && ((svga->bpp == 15) || (svga->bpp == 16))) {
            c->ext.hicolor  = svga->bpp;
            c->ext.dot_skip = ((svga->crtc[0x09] & 0x9f) && !c->ext.ilace && !disable_doubling) ? c->dot_div : (c->dot_div << 1);
        }
    }
}

/* The host offsets, in 16-unit steps of the plane address. A16 only counts
   with SR20 bit 0. */
static uint32_t
ncr_core_bank(svga_t *svga, uint32_t a, int write)
{
    const ncr77c22_t *ncr = (const ncr77c22_t *) svga->priv;
    int               c4  = (svga->seqregs[4] & 0x08) || (ncr->sr[0x20] & 0x02);
    uint32_t          ret = 0;

    if (ncr->sr[0x1e] & 0x10) {
        int sec = !write && (ncr->sr[0x1e] & 0x04);

        ret = (uint32_t) ((ncr->sr[sec ? 0x1c : 0x18] << 8) | ncr->sr[sec ? 0x1d : 0x19]) << (c4 ? 6 : 4);
    }
    if (!(ncr->sr[0x20] & 0x01) && !(svga->gdcreg[6] & 0x0c) && (c4 || !(svga->gdcreg[6] & 0x02)))
        ret -= a & 0x10000;
    return ret;
}

static void
ncr_core_latch(svga_t *svga, uint32_t poff)
{
    ncr77c22_t *ncr = (ncr77c22_t *) svga->priv;

    memcpy(ncr->qlatch, &svga->vram[(poff & ~1) << 2], 8);
}

/* Colour expansion (vgacore_t.mem_write): ncr_expand_write(), and in chain 4
   the planes left are the address's one. Expansion mode 2 (SR26 bit 2) is for
   words: the upper four bits of the even byte, the lower ones of the odd. */
static void
ncr_core_expand(svga_t *svga, UNUSED(uint32_t off), uint32_t poff, uint8_t planes, uint8_t val)
{
    ncr77c22_t *ncr  = (ncr77c22_t *) svga->priv;
    uint8_t     save = svga->seqregs[2];

    if (((ncr->sr[0x26] & 0x06) == 0x06) && (poff & 1))
        val <<= 4;
    svga->seqregs[2] = planes;
    ncr_expand_write(ncr, (int32_t) poff, val);
    svga->seqregs[2] = save;
}

static void
ncr_core_write(uint32_t addr, uint8_t val, void *priv)
{
    ncr77c22_t *ncr  = (ncr77c22_t *) priv;
    svga_t     *svga = &ncr->svga;

    if (ncr->sr[0x26] & 0x40) {
        int32_t off = vgacore_cpu_offset(svga, addr, 1);

        if (off < 0)
            return;
        if ((svga->seqregs[4] & 0x08) || (ncr->sr[0x20] & 0x02))
            off >>= 2;
        svga->latch.d[0] = ncr->qlatch[off & 1];
    }
    vgacore_write(addr, val, svga);
}

static void
ncr_core_writew(uint32_t addr, uint16_t val, void *priv)
{
    ncr77c22_t *ncr = (ncr77c22_t *) priv;

    if (ncr->sr[0x26] & 0x40) {
        ncr_core_write(addr, val & 0xff, priv);
        ncr_core_write(addr + 1, val >> 8, priv);
    } else
        vgacore_writew(addr, val, &ncr->svga);
}

static uint8_t
ncr_core_read(uint32_t addr, void *priv)
{
    return vgacore_read(addr, &((ncr77c22_t *) priv)->svga);
}

static uint16_t
ncr_core_readw(uint32_t addr, void *priv)
{
    return vgacore_readw(addr, &((ncr77c22_t *) priv)->svga);
}

/* The hardware cursor (vgacore_t.pointer): see ncr_update_cursor(). SR17 takes
   only its bits of a pixel from the cursor. */
static int
ncr_core_pointer(svga_t *svga, int line, int draw)
{
    const ncr77c22_t *ncr  = (const ncr77c22_t *) svga->priv;
    vgacore_t        *c    = (vgacore_t *) svga->vgacore;
    const uint8_t    *sr   = ncr->sr;
    int               row  = line - ((((sr[0x0f] & 0x03) << 8) | sr[0x10]) - (sr[0x12] & 0x7f));
    int               x    = (((sr[0x0d] & 0x07) << 8) | sr[0x0e]) - (sr[0x11] & 0x1f);
    uint8_t           mask = sr[0x17];
    uint32_t          base;
    uint32_t          and_map;
    uint32_t          xor_map;
    int               dpc;
    int               n;

    if (!draw) {
        c->keep_idx = ncr_ext(ncr) && (sr[0x0c] & 0x01) && (row >= 0) && (row < (16 << ((sr[0x0c] >> 1) & 3)));
        return c->keep_idx;
    }
    if ((sr[0x0c] & 0x10) && (c->frame & ((sr[0x0c] & 0x08) ? 0x10 : 0x08)))
        return 1;

    base = ((sr[0x13] << 8) | sr[0x14]) + ((uint32_t) row << 1);
    if (sr[0x1e] & 0x10)
        base += ((sr[0x15] << 8) | sr[0x16]) << 4;
    memcpy(&and_map, &svga->vram[(base << 2) & svga->vram_mask], 4);
    memcpy(&xor_map, &svga->vram[((base + 1) << 2) & svga->vram_mask], 4);

    /* Dots a pixel lasts: 256 colours two, but on the 8-bit path, high colour two bytes. */
    n   = (c->ext.pix8 ? (c->ext.hicolor ? 2 : 1) : ((svga->attrregs[0x10] & 0x40) ? 2 : 1)) * c->dot_div;
    dpc = c->dots * c->dot_div;
    for (int px = 0; px < 32; px++) {
        int keep = (and_map >> px) & 1;
        int b    = (xor_map >> px) & 1;

        if ((x + px < 0) || (keep && !b))
            continue;
        for (int d = (x + px) * n; d < (x + px + 1) * n; d++) {
            uint32_t *o = vgacore_char_cell(svga, d / dpc);
            uint8_t   scr;

            if (o == NULL)
                break;
            o += d % dpc;
            if (c->ext.hicolor) {
                *o = keep ? (*o ^ 0xffffff) : vgacore_idx_rgb(svga, sr[b ? 0x0a : 0x0b]);
                continue;
            }
            scr = c->line_idx[o - c->line_buf];
            *o  = vgacore_idx_rgb(svga, keep ? (scr ^ mask) : ((sr[b ? 0x0a : 0x0b] & mask) | (scr & ~mask)));
        }
    }
    return 1;
}

static void
ncr_core_out(uint16_t addr, uint8_t val, void *priv)
{
    ncr77c22_t *ncr  = (ncr77c22_t *) priv;
    svga_t     *svga = &ncr->svga;
    uint8_t     idx;
    uint8_t     keep = 0;

    switch (addr) {
        case 0x3c4:
            svga->seqaddr = val & 0x3f;
            return;
        case 0x3c5:
            idx = svga->seqaddr;
            if (idx < 5)
                break;
            if ((idx >= 0x30) || (idx == 0x08) || ((idx > 5) && !ncr_ext(ncr)))
                return;
            if (!(ncr->sr[5] & 4)) /* the configuration bits are locked */
                keep = (idx == 0x1e) ? 0x03 : ((idx == 0x1f) ? 0x20 : ((idx == 0x23) ? 0x0f : ((idx == 0x27) ? 0x02 : 0)));
            val = (val & ~keep) | (ncr->sr[idx] & keep);
            if (ncr->sr[idx] == val)
                return;
            if ((idx == 0x05) || ((idx >= 0x0a) && (idx <= 0x17)) || (idx == 0x1a) || (idx == 0x1b) || (idx == 0x1e) ||
                (idx == 0x1f) || (idx == 0x20) || (idx == 0x21))
                vgacore_catch_up(svga);
            ncr->sr[idx] = val;
            switch (idx) {
                case 0x1a:
                case 0x1b:
                case 0x1e:
                case 0x1f:
                case 0x20:
                case 0x21:
                case 0x26:
                    svga_recalctimings(svga);
                    break;
                default:
                    break;
            }
            return;

        case 0x3c6 ... 0x3c9:
            sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
            return;

        case 0x3b5:
        case 0x3d5:
            if (!(addr & 0x20) == !(svga->miscout & 1))
                return;
            idx = svga->crtcreg;
            if (idx >= 0x30) {
                if (!ncr_ext(ncr) || (ncr->cr[idx & 0x0f] == val))
                    return;
                vgacore_catch_up(svga);
                ncr->cr[idx & 0x0f] = val;
                svga_recalctimings(svga);
                return;
            }
            if (idx >= 0x19)
                return;
            break;

        default:
            break;
    }
    vgacore_out(addr, val, svga);
}

static uint8_t
ncr_core_in(uint16_t addr, void *priv)
{
    ncr77c22_t *ncr  = (ncr77c22_t *) priv;
    svga_t     *svga = &ncr->svga;
    uint8_t     idx;

    switch (addr) {
        case 0x3c4:
            return svga->seqaddr;
        case 0x3c5:
            idx = svga->seqaddr;
            if (idx < 5)
                break;
            return ((idx >= 0x30) || ((idx > 5) && !ncr_ext(ncr))) ? 0xff : ncr->sr[idx];

        case 0x3c6 ... 0x3c9:
            return sc1148x_ramdac_in(addr, 0, svga->ramdac, svga);

        case 0x3b5:
        case 0x3d5:
            idx = svga->crtcreg;
            if ((idx < 0x19) || (!(addr & 0x20) == !(svga->miscout & 1)))
                break;
            return ((idx >= 0x30) && ncr_ext(ncr)) ? ncr->cr[idx & 0x0f] : 0xff;

        default:
            break;
    }
    return vgacore_in(addr, svga);
}

static void
ncr_core_init(ncr77c22_t *ncr)
{
    svga_t    *svga = &ncr->svga;
    vgacore_t *c;

    vgacore_init(svga, 0);
    c              = (vgacore_t *) svga->vgacore;
    c->clock_hz    = ncr_core_clock;
    c->timing_hook = ncr_core_timing;
    c->cpu_bank    = ncr_core_bank;
    c->mem_write   = ncr_core_expand;
    c->mem_read    = ncr_core_latch;
    c->pointer     = ncr_core_pointer;
    c->card        = ncr;
    mem_mapping_set_handler(&svga->mapping, ncr_core_read, ncr_core_readw, NULL, ncr_core_write, ncr_core_writew, NULL);
    mem_mapping_set_p(&svga->mapping, ncr);
}

static void *
ncr77c22_init(const device_t *info)
{
    ncr77c22_t *ncr  = calloc(1, sizeof(ncr77c22_t));
    svga_t     *svga = &ncr->svga;

    ncr->vram_size = device_get_config_int("memory") << 10;

    rom_init(&ncr->bios_rom, BIOS_AQUARIUS_VGA22_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

    video_inform_card(&ncr->svga.timing, &timing_ncr77c22_isa, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    ncr->core = !vgacore_legacy_forced();
    svga_init(info, svga, ncr, ncr->vram_size,
              ncr->core ? NULL : ncr77c22_recalctimings, ncr->core ? ncr_core_in : ncr77c22_in,
              ncr->core ? ncr_core_out : ncr77c22_out, ncr->core ? NULL : ncr77c22_hwcursor_draw, NULL);

    /* Reads load the 64-bit latch; colour expansion and the 64-bit latch
       writes go byte by byte. 16-bit ISA: no 32-bit handlers. */
    svga->read   = ncr77c22_mem_read;
    svga->readw  = ncr77c22_mem_readw;
    svga->readl  = NULL;
    svga->write  = ncr77c22_mem_write;
    svga->writew = ncr77c22_mem_writew;
    svga->writel = NULL;
    mem_mapping_set_handler(&svga->mapping, svga->read, svga->readw, NULL, svga->write, svga->writew, NULL);

    svga->ramdac = device_add(&sc11483_ramdac_device);

    svga->dac_render_post = ncr77c22_render_post;

    svga->packed_chain4 = 1;

    /* The host address plus an offset is a 20-bit plane address (4 MB): it
       wraps there. NCR's 1993 1024x768x16 driver (N4768) relies on it, with
       offsets such as FDD0h for a window just below its target; dropping
       what passes the card's memory left its icons undrawn. */
    svga->decode_mask = 0x3fffff;

    /* Reset and strap values. */
    ncr->sr[0x08] = 0x20;                                   /* 77C22E, revision 0 */
    ncr->sr[0x17] = 0xff;                                   /* cursor pixel mask (unknown; the BIOS's mode set writes 00h, NCR's drivers FFh) */
    ncr->sr[0x1e] = (ncr->vram_size >= (1 << 20)) ? 0x01 : 0x00; /* 256K x 4 DRAMs */
    ncr->sr[0x1f] = 0x20;                                   /* strap: clock output enable, a clock synthesizer (HIGH_RES.SYS reads it) */
    ncr->sr[0x22] = 0x03;                                   /* 16-bit memory and I/O */
    ncr->sr[0x23] = (ncr->vram_size >= (1 << 20)) ? 0x01 : 0x00; /* 32-bit memory path */

    if (ncr->core) {
        ncr_core_init(ncr);
        io_sethandler(0x03a0, 0x40, ncr_core_in, NULL, NULL, ncr_core_out, NULL, NULL, ncr);
    } else
        io_sethandler(0x03c0, 0x20, ncr77c22_in, NULL, NULL, ncr77c22_out, NULL, NULL, ncr);
    io_sethandler(0x46e8, 1, ncr77c22_vse_in, NULL, NULL, ncr77c22_vse_out, NULL, NULL, ncr);
    io_sethandler(0x0102, 1, ncr77c22_vse_in, NULL, NULL, ncr77c22_vse_out, NULL, NULL, ncr);

    svga->miscout = 1;
    if (ncr->core)
        svga_recalctimings(svga);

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

    vgacore_close(&ncr->svga);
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

    ncr->svga.fullchange = ncr->svga.monitor->mon_changeframecount;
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
