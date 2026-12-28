/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Oak OTI037C/67/077/087 emulation.
 *
 *          Beige: all of them run on the new VGA core
 *          (vid_vga_core.c; BEIGE_VGA_LEGACY_CORE=1: the old one).
 *
 *          Beige: also the Diamond Viper VLB and PCI, an OTI-087X VGA beside a
 *          Weitek Power 9000 (vid_p9100.c).
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2018 Miran Grca.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/pci.h>
#include <beige/device.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/plat_unused.h>
#include <beige/vid_p9000.h>
#include "cpu.h"

#define BIOS_037C_PATH        "roms/video/oti/bios.bin"
#define BIOS_067_AMA932J_PATH "roms/machines/ama932j/OTI067.BIN"
#define BIOS_067_M300_08_PATH "roms/machines/m30008/EVC_BIOS.ROM"
#define BIOS_067_M300_15_PATH "roms/machines/m30015/EVC_BIOS.ROM"
#define BIOS_077_PATH         "roms/video/oti/oti077.vbi"
#define BIOS_077_ACER100T_PATH "roms/machines/acer100t/oti077_acer100t.BIN"
#define BIOS_077_PCS44C_PATH  "roms/machines/pcs44c/V032004G.25"
#define BIOS_077_PB400_PATH   "roms/machines/pb400/PB_400_SYSTEM_VGA_BIOS.BIN"

enum {
    OTI_037C         = 0,
    OTI_037_PBL300SX = 1,
    OTI_067          = 2,
    OTI_067_AMA932J  = 3,
    OTI_067_M300     = 4,
    OTI_077          = 5,
    OTI_077_ACER100T = 6,
    OTI_077_PCS44C   = 7,
    OTI_077_PB400    = 8,
    OTI_087_VLB      = 9,  /* Beige */
    OTI_087_ISA      = 10, /* Beige */
    OTI_087_VIPER    = 11, /* Beige: Diamond Viper VLB */
    OTI_087_VIPER_PCI = 12 /* Beige: Diamond Viper PCI */
};

typedef struct {
    svga_t svga;

    int core; /* runs on vid_vga_core.c */

    rom_t bios_rom;

    int     index;
    int     en_map;
    uint8_t regs[256];

    uint8_t chip_id;
    uint8_t pos;
    uint8_t enable_register;
    uint8_t dipswitch_val;

    uint32_t vram_size;
    uint32_t vram_mask;

    /* Beige: OTI-087 */
    uint8_t       is_087;
    uint8_t       vlb;
    uint8_t       reg_102;
    uint8_t       io_on;
    void         *ramdac;
    uint32_t      linear_base;
    uint32_t      linear_size;
    mem_mapping_t linear_mapping;
    mem_mapping_t linear_mapping_vlb; /* the same, 64 MB up, on a local bus card */

    /* Beige: Diamond Viper VLB and PCI */
    void    *p9000;
    uint8_t  viper_ctl;
    uint8_t  viper_page;
    int      viper_cur_frame; /* the core's frame the Bt485 cursor was latched in */
    uint8_t  viper_seq_idx;   /* the core keeps 3 bits of the sequencer index: the Viper needs 12h */
    uint8_t  viper_pci;
    uint8_t  pci_map;
    uint8_t  viper_aux[2];
    uint8_t  pci_slot;
    uint8_t  pci_regs[256];
    uint16_t viper_io;
} oti_t;

static video_timings_t timing_oti = { .type = VIDEO_ISA, .write_b = 6, .write_w = 8, .write_l = 16, .read_b = 6, .read_w = 8, .read_l = 16 };
static video_timings_t timing_oti087_isa = { .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 5, .read_w = 5, .read_l = 10 };
static video_timings_t timing_oti087_vlb = { .type = VIDEO_BUS, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 8, .read_w = 8, .read_l = 16 };

/* Chip version in bits 5-7 of 3DEh: 0 = OTI-037C, 2 = OTI-067, 5 = OTI-077. */
static uint8_t
oti_chip_version(const oti_t *oti)
{
    switch (oti->chip_id) {
        case OTI_067:
        case OTI_067_AMA932J:
        case OTI_067_M300:
            return 2;

        case OTI_077:
        case OTI_077_ACER100T:
        case OTI_077_PCS44C:
        case OTI_077_PB400:
            return 5;

        default:
            return 0;
    }
}

/*
   The extended index register of the OTI-037C, 067 and 077 is only 5 bits
   wide, and of its 32 indices, 00h-08h and 17h-1Fh only exist from the
   OTI-083/087 on, which also widen the index to 8 bits: on these chips,
   index 23h (the 087's Extended Read Segment) is index 03h, and it must not
   hold a value, or software that tests it (SciTech Display Doctor, VGADOC's
   WHATVGA) takes the chip for an OTI-087. The exceptions are index 00h on
   the OTI-037C, which its BIOS checks for 08h during POST, and the scratch
   registers 09h and 0Ah on the OTI-067 and 077, which Oak's own VESA BIOS
   extensions for them save and restore.
 */
static int
oti_ext_reg_present(const oti_t *oti, uint8_t idx)
{
    if (idx == 0x00)
        return !oti->chip_id;

    if ((idx == 0x09) || (idx == 0x0a))
        return !!oti->chip_id;

    return (idx >= 0x0b) && (idx <= 0x16);
}

/*
   The display start address, with its bits 16 and 17 from the extended
   overflow registers. In the packed 256-colour modes (index 0Dh bits 4-3 =
   01b), the CRT controller counts in units twice as large, so the start
   address is doubled along with the offset: UniVBE's display pages there are
   4000h apart for 128 kB.
 */
/*
   Index 0Dh bits 4-3 select the display mode, 01b being packed 256 colours.
   Bit 2 is not part of it: the BIOSes set it in the 16-colour modes of the
   256 kB boards (mode 52h), which then showed every other line twice.
 */
static int
oti_packed_mode(const oti_t *oti)
{
    return (oti->regs[0x0d] & 0x18) == 0x08;
}

static void
oti_set_start_address(svga_t *svga, const oti_t *oti)
{
    svga->memaddr_latch = ((svga->crtc[0x0c] << 8) | svga->crtc[0x0d]) + ((svga->crtc[0x08] & 0x60) >> 5);

    if (oti->chip_id > 0) {
        if (oti->regs[0x14] & 0x08)
            svga->memaddr_latch |= 0x10000;
        if (oti->regs[0x16] & 0x08)
            svga->memaddr_latch |= 0x20000;
    }

    if (oti_packed_mode(oti))
        svga->memaddr_latch <<= 1;
}

static void
oti_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;
    uint8_t old;
    uint8_t idx;
    uint8_t enable;

    if (!oti->chip_id && !(oti->enable_register & 1) && (addr != 0x3c3))
        return;

    if (((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && (addr < 0x3de)) &&
        !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c3:
            if (!oti->chip_id) {
                oti->enable_register = val & 1;
                if ((val & 0x01) && oti->en_map)
                    mem_mapping_enable(&svga->mapping);
                else if (!(val & 0x01)) {
                    oti->en_map = svga->mapping.enable;
                    mem_mapping_disable(&svga->mapping);
                }
                return;
            }
            svga_out(addr, val, svga);
            return;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if ((oti->chip_id == OTI_077) || (oti->chip_id == OTI_077_ACER100T) ||
                (oti->chip_id == OTI_077_PCS44C) || (oti->chip_id == OTI_077_PB400))
                sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
            else
                svga_out(addr, val, svga);
            return;

        case 0x3d4:
            if (oti->chip_id)
                svga->crtcreg = val & 0x3f;
            else
                svga->crtcreg = val; /* FIXME: The BIOS wants to set the test bit? */
            return;

        case 0x3d5:
            if (oti->chip_id && (svga->crtcreg & 0x20))
                return;
            idx = svga->crtcreg;
            if (!oti->chip_id)
                idx &= 0x1f;
            if ((idx < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((idx == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old             = svga->crtc[idx];
            svga->crtc[idx] = val;
            if (old != val) {
                if ((idx < 0x0e) || (idx > 0x10)) {
                    if (idx == 0x0c || idx == 0x0d) {
                        svga->fullchange = 3;
                        oti_set_start_address(svga, oti);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        case 0x3de:
            if (oti->chip_id)
                oti->index = val & 0x1f;
            else
                oti->index = val;
            return;

        case 0x3df:
            idx = oti->index;
            if (!oti->chip_id)
                idx &= 0x1f;
            if (!oti_ext_reg_present(oti, idx))
                return;
            oti->regs[idx] = val;
            switch (idx) {
                case 0xD:
                    if (oti->chip_id == OTI_067) {
                        svga->vram_display_mask = (val & 0x0c) ? oti->vram_mask : 0x3ffff;
                        if (!(val & 0x80))
                            svga->vram_display_mask = 0x3ffff;

                        if ((val & 0x80) && oti->vram_size == 256)
                            mem_mapping_disable(&svga->mapping);
                        else
                            mem_mapping_enable(&svga->mapping);
                    } else if ((oti->chip_id == OTI_077) || (oti->chip_id == OTI_077_ACER100T) ||
                               (oti->chip_id == OTI_077_PCS44C) || (oti->chip_id == OTI_077_PB400)) {
                        svga->vram_display_mask = (val & 0x0c) ? oti->vram_mask : 0x3ffff;

                        switch ((val & 0xc0) >> 6) {
                            default:
                            case 0x00: /* 256 kB of memory */
                                enable = (oti->vram_size >= 256);
                                if (val & 0x0c)
                                    svga->vram_display_mask = MIN(oti->vram_mask, 0x3ffff);
                                break;
                            case 0x01: /* 1 MB of memory */
                            case 0x03:
                                enable = (oti->vram_size >= 1024);
                                if (val & 0x0c)
                                    svga->vram_display_mask = MIN(oti->vram_mask, 0xfffff);
                                break;
                            case 0x02: /* 512 kB of memory */
                                enable = (oti->vram_size >= 512);
                                if (val & 0x0c)
                                    svga->vram_display_mask = MIN(oti->vram_mask, 0x7ffff);
                                break;
                        }

                        if (enable)
                            mem_mapping_enable(&svga->mapping);
                        else
                            mem_mapping_disable(&svga->mapping);
                    } else {
                        if (val & 0x80)
                            mem_mapping_disable(&svga->mapping);
                        else
                            mem_mapping_enable(&svga->mapping);
                    }
                    break;

                case 0x0e:
                case 0x14:
                case 0x16:
                    svga_recalctimings(svga);
                    break;

                case 0x11:
                    svga->read_bank  = (val & 0xf) * 65536;
                    svga->write_bank = (val >> 4) * 65536;
                    break;

                default:
                    break;
            }
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
oti_in(uint16_t addr, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;
    uint8_t idx;
    uint8_t temp;

    if (!oti->chip_id && !(oti->enable_register & 1) && (addr != 0x3C3))
        return 0xff;

    if ((((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && addr < 0x3de) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x50)
                temp = 0;
            else
                temp = 0x10;
            break;

        case 0x3c3:
            if (oti->chip_id)
                temp = svga_in(addr, svga);
            else
                temp = oti->enable_register;
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if ((oti->chip_id == OTI_077) || (oti->chip_id == OTI_077_ACER100T) ||
                (oti->chip_id == OTI_077_PCS44C) || (oti->chip_id == OTI_077_PB400))
                temp = sc1148x_ramdac_in(addr, 0, svga->ramdac, svga);
            else
                temp = svga_in(addr, svga);
            break;

        case 0x3CF:
            temp = svga->gdcreg[svga->gdcaddr & 0xf];
            break;

        case 0x3d4:
            temp = svga->crtcreg;
            break;

        case 0x3d5:
            if (oti->chip_id) {
                if (svga->crtcreg & 0x20)
                    temp = 0xff;
                else
                    temp = svga->crtc[svga->crtcreg];
            } else
                temp = svga->crtc[svga->crtcreg & 0x1f];
            break;

        case 0x3da:
            if (oti->chip_id) {
                temp = svga_in(addr, svga);
                break;
            }

            svga->attrff = 0;
            /*
               The OTI-037C BIOS waits for bits 0 and 3 in 0x3da to go low, then reads 0x3da again
               and expects the diagnostic bits to equal the current border colour. As I understand
               it, the 0x3da active enable status does not include the border time, so this may be
               an area where OTI-037C is not entirely VGA compatible.
             */
            svga->cgastat &= ~0x30;
            /* copy color diagnostic info from the overscan color register */
            switch (svga->attrregs[0x12] & 0x30) {
                case 0x00: /* P0 and P2 */
                    if (svga->attrregs[0x11] & 0x01)
                        svga->cgastat |= 0x10;
                    if (svga->attrregs[0x11] & 0x04)
                        svga->cgastat |= 0x20;
                    break;
                case 0x10: /* P4 and P5 */
                    if (svga->attrregs[0x11] & 0x10)
                        svga->cgastat |= 0x10;
                    if (svga->attrregs[0x11] & 0x20)
                        svga->cgastat |= 0x20;
                    break;
                case 0x20: /* P1 and P3 */
                    if (svga->attrregs[0x11] & 0x02)
                        svga->cgastat |= 0x10;
                    if (svga->attrregs[0x11] & 0x08)
                        svga->cgastat |= 0x20;
                    break;
                case 0x30: /* P6 and P7 */
                    if (svga->attrregs[0x11] & 0x40)
                        svga->cgastat |= 0x10;
                    if (svga->attrregs[0x11] & 0x80)
                        svga->cgastat |= 0x20;
                    break;

                default:
                    break;
            }
            temp = svga->cgastat;
            break;

        case 0x3de:
            temp = (oti->index & 0x1f) | (oti_chip_version(oti) << 5);
            break;

        case 0x3df:
            idx = oti->index;
            if (!oti->chip_id)
                idx &= 0x1f;
            if (!oti_ext_reg_present(oti, idx))
                temp = 0xff;
            else if (idx == 0x10)
                temp = oti->dipswitch_val;
            else
                temp = oti->regs[idx];
            break;

        default:
            temp = svga_in(addr, svga);
            break;
    }

    return temp;
}

/*
 * The OTI-037C, 067 and 077 on the new VGA core (vid_vga_core.c), from Oak's OTI-037C data
 * sheet, the OTI-077 one (August 1991) and, for the registers the OTI-087 kept, its databook.
 */
#define OTI_IS_077(oti) (((oti)->chip_id >= OTI_077) && ((oti)->chip_id <= OTI_077_PB400))

static float oti068_getclock(int clock);

/* The mode select, index 0Dh bits 4-3: 0 VGA and the 800x600 planar modes, 1 the packed
   256-colour ones, 2 and 3 the 1024x768 ones of 4 and 16 colours. */
static int
oti_core_mode(const oti_t *oti)
{
    return oti->chip_id ? ((oti->regs[0x0d] >> 3) & 3) : 0;
}

static double
oti_core_clock(svga_t *svga, int sel)
{
    const oti_t *oti = (oti_t *) svga->priv;

    return oti068_getclock(sel | ((oti->regs[0x0d] & 0x20) >> 3));
}

/* The CPU finds no memory. */
static uint32_t
oti_core_no_mem(UNUSED(uint32_t a), UNUSED(void *priv))
{
    return 0xffffffff;
}

/* The memory the configuration bits (index 0Dh bits 7-6) name, in KB; 0: none the CPU
   can reach, which is how the BIOSes size it. */
static uint32_t
oti_core_memsize(const oti_t *oti)
{
    uint8_t  r0d = oti->regs[0x0d];
    uint32_t size;

    if (!oti->chip_id)
        return ((r0d & 0x80) || !(oti->enable_register & 1)) ? 0 : 256;
    if (OTI_IS_077(oti))
        size = (r0d & 0x40) ? 1024 : ((r0d & 0x80) ? 512 : 256);
    else
        size = (r0d & 0x80) ? 512 : 256;
    return (size > oti->vram_size) ? 0 : size;
}

static void
oti_core_banks(oti_t *oti)
{
    svga_t *svga = &oti->svga;
    uint8_t seg  = oti->regs[0x11];

    svga->read_bank  = (uint32_t) (seg & 0x0f) << 16;
    svga->write_bank = (uint32_t) (seg >> 4) << 16;
}

static void
oti_core_timing(svga_t *svga)
{
    const oti_t *oti  = (oti_t *) svga->priv;
    vgacore_t   *c    = (vgacore_t *) svga->vgacore;
    uint8_t      r14  = oti->regs[0x14];
    uint8_t      r16  = oti->regs[0x16];
    uint32_t     size = oti_core_memsize(oti);
    int          gfx  = svga->gdcreg[0x06] & 0x01;
    int          mode = oti_core_mode(oti);
    int          mul  = (svga->crtc[0x17] & 0x04) ? 2 : 1;

    if (!size)
        c->ext.mem_map = oti_core_no_mem;
    /* Past 64 KB a plane only in the extended modes. */
    c->ext.ma_mask = (mode && size) ? ((size << 8) - 1) : 0xffff;

    if (!oti->chip_id)
        return;

    c->ext.start_hi  = ((uint32_t) (r14 & 0x08) << 13) | ((uint32_t) (r16 & 0x08) << 14);
    c->ext.cursor_hi = ((uint32_t) (r14 & 0x10) << 12) | ((uint32_t) (r16 & 0x10) << 13);

    /* Bits 10. Bit 1 is the vertical blank start's, as the OTI-087's databook has it. */
    if (r14 & 0x01)
        c->vtotal += 0x400 * mul;
    if (r14 & 0x02)
        c->vblank_start += 0x400 * mul;
    if (r14 & 0x04)
        c->vsync_start += 0x400 * mul;
    /* Interlaced: the vertical registers count a field's lines. The text modes' tables
       leave the bit alone. */
    c->ext.ilace = (r14 & 0x80) && (gfx || (svga->attrregs[0x10] & 0x01));

    if (!gfx || (mode != 1))
        return;

    /* Packed pixels: a byte a dot, eight a character clock, and the address counter in
       units of eight bytes. The half dot clock shows each twice. */
    c->ext.pix8        = 1;
    c->ext.start_shift = 1;
    c->ext.row_mul     = 4;
    if (svga->bpp > 8) { /* the RAMDAC joins them */
        c->ext.hicolor = svga->bpp;
        if (svga->bpp >= 24)
            c->ext.dot_skip = svga->bpp >> 3;
    }
}

static void
oti_core_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;
    uint8_t idx;

    if (!oti->chip_id && !(oti->enable_register & 1) && (addr != 0x3c3))
        return;

    switch (addr) {
        case 0x3c3: /* video subsystem enable: the ports and the memory */
            if (!oti->chip_id) {
                oti->enable_register = val & 1;
                svga_recalctimings(svga);
                return;
            }
            break;

        case 0x3c6 ... 0x3c9:
            if (OTI_IS_077(oti)) {
                sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
                return;
            }
            break;

        case 0x3b5:
        case 0x3d5:
            if (oti->chip_id)
                break;
            /* The OTI-037C decodes five bits of the index. */
            idx           = svga->crtcreg;
            svga->crtcreg = idx & 0x1f;
            vgacore_out(addr, val, svga);
            svga->crtcreg = idx;
            return;

        case 0x3de:
            oti->index = oti->chip_id ? (val & 0x1f) : val;
            return;

        case 0x3df:
            idx = oti->index & 0x1f;
            if (!oti_ext_reg_present(oti, idx) || (oti->regs[idx] == val))
                return;
            vgacore_catch_up(svga);
            oti->regs[idx] = val;
            if (idx == 0x11)
                oti_core_banks(oti);
            if ((idx == 0x0d) || (idx == 0x14) || (idx == 0x16))
                svga_recalctimings(svga);
            return;

        default:
            break;
    }

    vgacore_out(addr, val, svga);
    /* The packed modes need the graphics bit. */
    if ((addr == 0x3cf) && (svga->gdcaddr == 6))
        svga_recalctimings(svga);
}

static uint8_t
oti_core_in(uint16_t addr, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;
    uint8_t idx;
    uint8_t ret;

    if (!oti->chip_id && !(oti->enable_register & 1) && (addr != 0x3c3))
        return 0xff;

    switch (addr) {
        case 0x3c3:
            if (!oti->chip_id)
                return oti->enable_register;
            break;

        case 0x3c6 ... 0x3c9:
            if (OTI_IS_077(oti))
                return sc1148x_ramdac_in(addr, 0, svga->ramdac, svga);
            break;

        case 0x3b5:
        case 0x3d5:
            if (oti->chip_id)
                break;
            idx           = svga->crtcreg;
            svga->crtcreg = idx & 0x1f;
            ret           = vgacore_in(addr, svga);
            svga->crtcreg = idx;
            return ret;

        case 0x3de:
            return (oti->index & 0x1f) | (oti_chip_version(oti) << 5);

        case 0x3df:
            idx = oti->index & 0x1f;
            if (!oti_ext_reg_present(oti, idx))
                return 0xff;
            return (idx == 0x10) ? oti->dipswitch_val : oti->regs[idx];

        default:
            break;
    }

    return vgacore_in(addr, svga);
}

static void
oti_core_init(oti_t *oti, double (*clock_hz)(svga_t *svga, int sel), void (*timing)(svga_t *svga))
{
    vgacore_t *c;

    vgacore_init(&oti->svga, VGACORE_PACKED_C4);
    c              = (vgacore_t *) oti->svga.vgacore;
    c->clock_hz    = clock_hz;
    c->timing_hook = timing;
    c->card        = oti;
    svga_recalctimings(&oti->svga);
}

#define OTI_IN(oti)  ((oti)->core ? oti_core_in : oti_in)
#define OTI_OUT(oti) ((oti)->core ? oti_core_out : oti_out)

static void
oti_pos_out(UNUSED(uint16_t addr), uint8_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if ((val ^ oti->pos) & 8) {
        if (val & 8) {
            if (oti->core || !(oti->svga.miscout & 0x01)) /* the core decodes 3Bxh itself */
                io_sethandler(0x03a0, 32, OTI_IN(oti), NULL, NULL,
                              OTI_OUT(oti), NULL, NULL, oti);
            io_sethandler(0x03c0, 32, OTI_IN(oti), NULL, NULL,
                          OTI_OUT(oti), NULL, NULL, oti);
        } else
            io_removehandler(0x03a0, 64, OTI_IN(oti), NULL, NULL,
                             OTI_OUT(oti), NULL, NULL, oti);
    }

    oti->pos = val;
}

static uint8_t
oti_pos_in(UNUSED(uint16_t addr), void *priv)
{
    const oti_t *oti = (oti_t *) priv;

    return (oti->pos);
}

static float
oti068_getclock(int clock)
{
    float ret = 0.0;

    switch (clock) {
        default:
        case 0:
            ret = 25175000.0;
            break;
        case 1:
            ret = 28322000.0;
            break;
        case 2:
            ret = 65000000.0;
            break;
        case 3:
            ret = 44900000.0;
            break;
        case 4:
            ret = 28322000.0;
            break;
        case 5:
            ret = 36000000.0;
            break;
        case 6:
            ret = 40000000.0;
            break;
        case 7:
            ret = 36000000.0;
            break;
    }

    return ret;
}

static void
oti_recalctimings(svga_t *svga)
{
    const oti_t *oti     = (oti_t *) svga->priv;
    int          clk_sel = ((svga->miscout >> 2) & 3) | ((oti->regs[0x0d] & 0x20) >> 3);

    svga->clock = (cpuclock * (double) (1ULL << 32)) / oti068_getclock(clk_sel);

    oti_set_start_address(svga, oti);

    if (oti->chip_id > 0) {
        if (oti->regs[0x14] & 0x01)
            svga->vtotal += 0x400;
        if (oti->regs[0x14] & 0x02)
            svga->dispend += 0x400;
        if (oti->regs[0x14] & 0x04)
            svga->vsyncstart += 0x400;

        svga->interlace = !!(oti->regs[0x14] & 0x80);

        if (!svga->scrblank && svga->attr_palette_enable) {
            if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1))
                svga->interlace = 0;
        }

        if (oti->regs[0x0e] & 0x80) {
            svga->write_bank = 0;
            svga->read_bank = 0;
        }
    }

    if (oti_packed_mode(oti))
        svga->rowoffset <<= 1;

    if (svga->bpp == 16) {
        svga->render = svga_render_16bpp_highres;
        svga->hdisp >>= 1;
        svga->dots_per_clock /= 2;
    } else if (svga->bpp == 15) {
        svga->render = svga_render_15bpp_highres;
        svga->hdisp >>= 1;
        svga->dots_per_clock /= 2;
    } else if ((svga->render == svga_render_8bpp_highres) && (svga->seqregs[1] & 0x08)) {
        /*
           The half dot clock also applies to the packed 256-colour modes,
           which then show each byte as two pixels: UniVBE's 320 pixel wide
           256-colour modes on the OTI-077 are its 640 pixel wide ones with
           it set.
         */
        svga->render = svga_render_8bpp_lowres;
    }
}

/*
 * Beige: Oak OTI-087 / OTI-087X local bus VGA controller (Oak databook, February 1993,
 * with the OTI-087X addendum; the undocumented index 2 memory size field comes from the
 * Oak VGA87 BIOS).
 *
 * The extended registers sit behind 3DEh (an 8-bit index, read back as written: no chip ID
 * in its top bits as on the OTI-067/077) and 3DFh. What is emulated: the add-on enables
 * (46E8h, 102h), the memory size (index 2, bits 2-1), the linear aperture (5), the 16 clock
 * selects (6, with the OTI-068 frequencies), the configuration straps (7, 8, 10h), the
 * 21-bit read/write segments (11h, 23h-25h), the CRTC overflows and start address (14h,
 * 17h), hi-colour/true colour and packed pixel mode select (21h), and the drawing
 * assists: the 64-bit graphics latch (22h bit 4, 35h/36h), the foreground/background colour
 * expansion with the pattern register and the pixel mask (30h-34h). The card is the
 * OTI-068 clock chip variant (dip switch bit 4 set: the VGA87 BIOS then leaves its
 * clock-synthesizer DAC code alone) with a Sierra SC15025 hi-colour/true colour DAC,
 * which Oak's Windows drivers know.
 *
 * Not emulated: the hardware cursor (40h-4Ch are kept, nothing is drawn: the databook gives
 * no layout for its 64x64 2-bit map and no Oak driver uses it), the EEPROM (18h), the read
 * and write caches and the bus timing registers (3, 4, 13h, 20h: kept, no effect).
 */
#define BIOS_087_PATH "roms/video/oti/oakoti087wdparadise.BIN"

static const float oti087_clocks[16] = {
    25175000.0, 28322000.0, 65000000.0, 44900000.0,
    28322000.0, 36000000.0, 40000000.0, 36000000.0,
    25175000.0, 28322000.0, 78000000.0, 65000000.0,
    63000000.0, 72000000.0, 40000000.0, 50000000.0
};

static void    oti087_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t oti087_in(uint16_t addr, void *priv);
static void    oti087_core_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t oti087_core_in(uint16_t addr, void *priv);

#define OTI087_IN(oti)  ((oti)->core ? oti087_core_in : oti087_in)
#define OTI087_OUT(oti) ((oti)->core ? oti087_core_out : oti087_out)

/*
 * Beige: Diamond Viper VLB. The OTI-087X, with 256 KB of DRAM, is the VGA; beside it are a
 * Weitek Power 9000 with 1 or 2 MB of VRAM, a Bt485 RAMDAC whose VGA port takes the
 * OTI-087X's pixels and whose 32-bit pixel port the Power 9000's, and an ICD2061A clock
 * synthesizer: its clock selects and serial clock/data lines are the miscellaneous output
 * register's clock select bits (3C2h bits 3-2), so it makes the VGA's dot clocks too (REG0
 * and REG1 power up as 25.175 and 28.322 MHz) and the Power 9000's dot clock is REG2. Board
 * logic snoops sequencer index 12h, which Weitek's Windows NT miniport (viper.c) programs:
 * bits 1-0 place the Power 9000's 4 MB (1 = A0000000h, 2 = 20000000h, 3 = 80000000h, 0 =
 * none), bit 4 shows its video rather than the VGA's, bits 6-5 are the sync polarities
 * (not modelled; the BIOS also sets bit 5 when its VRAM test finds only 1 MB). Port 3CDh (from the BIOS, which reaches the Power 9000 only so) shows
 * a 64 KB page of its space at A0000h over the VGA's memory: bits 5-0 are its address
 * bits 21-16, the BIOS using 10h (registers), 18h (coprocessor) and 20h-3Fh (frame
 * buffer); a page in the first megabyte, where the Power 9000 has nothing, leaves the VGA.
 * 12h bit 2 opens that window: the BIOS sets it before its test of the Power 9000 and clears
 * it after, but leaves 3CDh at 10h, so with the bit clear A0000h must be the VGA's.
 * The Bt485's RS2 and RS3 are I/O address bits 14 and 15 (43C6h-43C9h, 83C6h-83C9h,
 * C3C6h-C3C9h). The Power 9000's interrupt line is not connected.
 */
#define BIOS_VIPER_VLB_PATH "roms/video/oti/Diamond VIPER VLB (OTI087X) 3.13.bin"

/*
 * Beige: Diamond Viper PCI (100Eh:9001h), the same chips behind PCI. What follows is from its
 * BIOS 3.10 (which also drives the VLB card), XFree86's p9000viper.c and p9000Bt485.c, and
 * VGADOC. Sequencer index 12h keeps bit 4 (show the Power 9000), but not the base, sync and
 * bit 2: the BIOS tells the two boards apart by writing 45h and 22h there and reading back.
 * Its bits 1-0 say what the ports below reach instead, the originals being out of PCI's reach:
 *   0: 3C0h is 46E8h; 1: 3C2h is 102h while the chip is in setup mode (46E8h bit 4), as
 *   it is whenever the BIOS uses this; 2: 3CEh/3CFh are 3DEh/3DFh; 3: nothing is moved.
 * Diamond's Windows driver leaves 1 there and still sets the clock synthesizer through 3C2h.
 * Base address register 0 places the Power 9000's 4 MB, register 1 4 KB of I/O ports:
 *   +000h       the page at A0000h, bits 6-1 (3CDh's bits 5-0 on the VLB card)
 *   +200h       bit 0 opens that window, as 12h bit 2 does on the VLB card
 *   +300h       bit 2: the BIOS clears it where it sets 12h bit 7 on the VLB card (XFree86:
 *               "enable W5186", the VGA); stored only
 *   +400h-FFFh  the Bt485, address bits 11-10 its RS3-2 and 1-0 its RS1-0: the BIOS uses
 *               +4C6h-4C9h, +8C6h-8C9h and +CC6h-CC9h, Diamond's Windows driver +400h-403h,
 *               +800h-803h and +C00h-C03h (43C6h-43C9h, 83C6h-83C9h, C3C6h-C3C9h on VLB)
 * Inferred: which bits of 12h read back beyond those the BIOS uses, and no interrupt pin (as
 * on the VLB card).
 */
#define BIOS_VIPER_PCI_PATH "roms/video/oti/Diamond VIPER PCI (OTI087X) 3.10.vbi"
#define VIPER_PCI_CTL_BITS  0x3b
/* A Bt485 register of the PCI card's I/O block as the VLB card's port for it. */
#define VIPER_PCI_DAC(addr) ((((addr) & 0xc00) << 4) | (((addr) & 0x002) ? 0x3c4 : 0x3c8) | ((addr) & 0x003))

static const uint32_t viper_bases[4] = { 0x00000000, 0xa0000000, 0x20000000, 0x80000000 };

/* The image is the EPROM as a programmer reads it; the board wires its address lines
   so that the bus's A7, A8 and A9 reach the chip's A9, A7 and A8 (worked out from the
   code: only so do its near calls land on routines and its entry point on the
   initialisation code). */
static void
viper_bios_unscramble(rom_t *rom)
{
    uint8_t *raw = malloc(0x8000);

    memcpy(raw, rom->rom, 0x8000);
    for (uint32_t a = 0; a < 0x8000; a++) {
        uint32_t c = (a & 0x7c7f) | ((a & 0x0080) << 2) | ((a & 0x0300) >> 1);

        rom->rom[a] = raw[c];
    }
    free(raw);
}

/* The Power 9000's window at A0000h: the page register (VLB 3CDh, PCI +000h) picks 64 KB of its
   space, and the gate (VLB 12h bit 2, PCI +200h bit 0) lets the window answer. Both BIOSes set
   the gate around their Power 9000 test, clear it after, and leave the page set. */
static void
viper_set_window(oti_t *oti)
{
    uint32_t page = oti->viper_pci ? ((oti->viper_page >> 1) & 0x3f) : (oti->viper_page & 0x3f);
    int      on   = oti->viper_pci ? ((oti->viper_aux[0] & 0x01) &&
                                      (oti->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
                                   : !!(oti->viper_ctl & 0x04);

    p9000_core_set_window(oti->p9000, (on && (page & 0x30)) ? (page << 16) : 0);
}

static void
viper_ctl_write(oti_t *oti, uint8_t val)
{
    uint8_t old = oti->viper_ctl;

    if (oti->core)
        vgacore_catch_up(&oti->svga);
    if (oti->viper_pci)
        val &= VIPER_PCI_CTL_BITS;
    oti->viper_ctl = val;
    if (!oti->viper_pci) {
        p9000_core_set_base(oti->p9000, viper_bases[val & 0x03]);
        if ((old ^ val) & 0x04)
            viper_set_window(oti);
    }
    if ((old ^ val) & 0x10) {
        p9000_core_set_shown(oti->p9000, !!(val & 0x10));
        /* The old core: the Oak's screen off does not reach the Power 9000's picture (the new core: ext.no_scroff). */
        oti->svga.no_scroff = !!(val & 0x10);
        oti->svga.fullchange = oti->svga.monitor->mon_changeframecount;
        svga_recalctimings(&oti->svga);
    }
}

static void
viper_dac_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (oti->core)
        vgacore_catch_up(&oti->svga);
    bt48x_ramdac_out(addr, !!(addr & 0x4000), !!(addr & 0x8000), val, oti->svga.ramdac, &oti->svga);
}

static uint8_t
viper_dac_in(uint16_t addr, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    return bt48x_ramdac_in(addr, !!(addr & 0x4000), !!(addr & 0x8000), oti->svga.ramdac, &oti->svga);
}

static void
viper_vblank_start(svga_t *svga)
{
    const oti_t *oti = (oti_t *) svga->priv;

    p9000_core_vblank(oti->p9000);
}

/* Packed pixel mode: the extended mode selection (21h bits 3-2) is 01b. */
static int
oti087_packed(const oti_t *oti)
{
    return (oti->regs[0x21] & 0x0c) == 0x04;
}

/* The drawing assists that turn a CPU access into an 8-pixel one. */
static int
oti087_assist(const oti_t *oti)
{
    return (oti->regs[0x22] & 0x10) || (oti->regs[0x30] & 0x09);
}

static void oti087_update_linear(oti_t *oti);

static void
oti087_update_io(oti_t *oti)
{
    int on = (oti->pos & 0x08) && (oti->reg_102 & 0x01);

    /* Beige: the Viper PCI's ports follow the PCI command register (viper_pci_update()),
       its window both. */
    if (oti->viper_pci) {
        int map = on && (oti->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM);

        oti->io_on = on;
        if (map != oti->pci_map) {
            if (map) {
                if (oti->en_map)
                    mem_mapping_enable(&oti->svga.mapping);
            } else {
                oti->en_map = oti->svga.mapping.enable;
                mem_mapping_disable(&oti->svga.mapping);
            }
            oti->pci_map = map;
        }
        return;
    }

    if (on == oti->io_on)
        return;

    if (on) {
        io_sethandler(0x03a0, 64, OTI087_IN(oti), NULL, NULL, OTI087_OUT(oti), NULL, NULL, oti);
        if (oti->en_map)
            mem_mapping_enable(&oti->svga.mapping);
    } else {
        io_removehandler(0x03a0, 64, OTI087_IN(oti), NULL, NULL, OTI087_OUT(oti), NULL, NULL, oti);
        oti->en_map = oti->svga.mapping.enable;
        mem_mapping_disable(&oti->svga.mapping);
    }
    oti->io_on = on;
    oti087_update_linear(oti);
}

static void
oti087_pos_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (addr == 0x46e8)
        oti->pos = val;
    else if (oti->pos & 0x10) /* 102h answers only in setup */
        oti->reg_102 = val & 0x01;

    oti087_update_io(oti);
}

static uint8_t
oti087_pos_in(uint16_t addr, void *priv)
{
    const oti_t *oti = (oti_t *) priv;

    if ((addr == 0x0102) && (oti->pos & 0x10))
        return oti->reg_102 | 0xfe;

    return 0xff;
}

/* Index 2 bits 2-1: the memory the chip is set up for (256 KB << n). Accesses past the
   memory fitted find nothing, which is how the BIOS sizes it. */
static void
oti087_update_memsize(oti_t *oti)
{
    svga_t  *svga = &oti->svga;
    uint32_t size = 0x40000 << ((oti->regs[0x02] >> 1) & 3);

    svga->vram_mask         = size - 1;
    svga->vram_display_mask = MIN(size, oti->vram_size << 10) - 1;
    svga->fullchange        = svga->monitor->mon_changeframecount;
    if (svga->vgacore)
        svga_recalctimings(svga);
}

/* The chip compares address bits 23-20 only: the bits above are the board's to decode
   (the PAL of the databook's 386DX/486 local bus diagrams), and 3DEh index 5 bit 1 is for
   an aperture "higher than 16 Mbytes". Which address a board's PAL takes is not documented;
   Oak's own Windows drivers come set to 76 MB (4Ch, changed with their SET_DR.EXE, which
   says an AT bus card takes 1 to 15 MB only), so a local bus card answers there too. */
#define OTI087_VLB_LINEAR 0x04000000
#define OTI087_LINEAR(o, a) (((a) & (OTI087_VLB_LINEAR - 1)) - (o)->linear_base)

static void
oti087_update_linear(oti_t *oti)
{
    uint8_t  val = oti->regs[0x05];
    uint32_t base = (val >> 4) << 20;
    uint32_t size = 0x40000 << ((val >> 2) & 3);

    if ((val & 0x01) && base && oti->io_on) {
        if (size == 0x200000)
            base &= ~0x1fffff;
        oti->linear_base = base;
        oti->linear_size = size;
        mem_mapping_set_addr(&oti->linear_mapping, base, size);
        if (oti->vlb && (oti->chip_id != OTI_087_VIPER) && (mem_size <= 65536))
            mem_mapping_set_addr(&oti->linear_mapping_vlb, OTI087_VLB_LINEAR + base, size);
    } else {
        mem_mapping_disable(&oti->linear_mapping);
        mem_mapping_disable(&oti->linear_mapping_vlb);
    }
}

static void
oti087_update_banks(oti_t *oti)
{
    oti->svga.read_bank  = (oti->regs[0x23] & 0x1f) << 16;
    oti->svga.write_bank = (oti->regs[0x24] & 0x1f) << 16;
}

static void
oti087_ext_write(oti_t *oti, uint8_t idx, uint8_t val)
{
    svga_t *svga = &oti->svga;

    switch (idx) {
        case 0x02:
            oti->regs[idx] = val;
            oti087_update_memsize(oti);
            break;

        case 0x05:
            oti->regs[idx] = val;
            oti087_update_linear(oti);
            break;

        case 0x06: /* bits 1-0 are images of 3C2h bits 3-2 */
            oti->regs[idx] = val & 0x0f;
            svga_recalctimings(svga);
            break;

        case 0x00: /* revision, read only */
        case 0x07: /* configuration straps: read only */
        case 0x08:
        case 0x10:
            break;

        case 0x0d: /* compatibility image of 20h, 21h and 6 */
            oti->regs[0x20] = (oti->regs[0x20] & ~0x07) | (val & 0x07);
            oti->regs[0x21] = (oti->regs[0x21] & ~0x0c) | ((val >> 1) & 0x0c);
            oti->regs[0x06] = (oti->regs[0x06] & ~0x04) | ((val >> 3) & 0x04);
            svga_recalctimings(svga);
            break;

        case 0x11: /* compatibility image of 23h/24h bits 3-0 */
            oti->regs[0x23] = (oti->regs[0x23] & 0x10) | (val & 0x0f);
            oti->regs[0x24] = (oti->regs[0x24] & 0x10) | (val >> 4);
            oti087_update_banks(oti);
            break;

        case 0x14:
            oti->regs[idx]  = val;
            oti->regs[0x17] = (oti->regs[0x17] & ~0x01) | ((val >> 3) & 0x01);
            svga_recalctimings(svga);
            break;

        case 0x17:
            oti->regs[idx]  = val & 0x07;
            oti->regs[0x14] = (oti->regs[0x14] & ~0x08) | ((val & 0x01) << 3);
            svga_recalctimings(svga);
            break;

        case 0x15:
        case 0x21:
            oti->regs[idx] = val;
            svga_recalctimings(svga);
            break;

        case 0x20:
            oti->regs[idx] = val & 0x07;
            break;

        case 0x23:
        case 0x24:
            oti->regs[idx] = val & 0x1f;
            oti087_update_banks(oti);
            break;

        case 0x25:
            oti->regs[0x23] = oti->regs[0x24] = val & 0x1f;
            oti087_update_banks(oti);
            break;

        case 0x35:
            oti->regs[idx] = val & 0x07;
            break;

        case 0x36: /* CPU latch data, the index steps on */
            svga->latch.b[oti->regs[0x35] & 7] = val;
            oti->regs[0x35]                    = (oti->regs[0x35] + 1) & 0x07;
            break;

        default:
            oti->regs[idx] = val;
            break;
    }
}

static uint8_t
oti087_ext_read(oti_t *oti, uint8_t idx)
{
    svga_t *svga = &oti->svga;
    uint8_t ret;

    switch (idx) {
        case 0x06:
            ret = (oti->regs[0x06] & 0x0c) | ((svga->miscout >> 2) & 0x03);
            break;

        case 0x0d:
            ret = (oti->regs[0x20] & 0x07) | ((oti->regs[0x21] & 0x0c) << 1) | ((oti->regs[0x06] & 0x04) << 3);
            break;

        case 0x10:
            ret = oti->dipswitch_val;
            break;

        case 0x11:
            ret = (oti->regs[0x23] & 0x0f) | (oti->regs[0x24] << 4);
            break;

        case 0x25:
            ret = oti->regs[0x24];
            break;

        case 0x36:
            ret             = svga->latch.b[oti->regs[0x35] & 7];
            oti->regs[0x35] = (oti->regs[0x35] + 1) & 0x07;
            break;

        default:
            ret = oti->regs[idx];
            break;
    }

    return ret;
}

static void
oti087_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;
    uint8_t old;
    uint8_t idx;

    if (((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && (addr < 0x3de)) &&
        !(svga->miscout & 1))
        addr ^= 0x60;

    /* Beige: Diamond Viper VLB board logic */
    if (oti->p9000) {
        switch (addr) {
            case 0x3c2:
                svga_out(addr, val, svga);
                icd2061_write(svga->clock_gen, (val >> 2) & 0x03);
                svga_recalctimings(svga);
                return;
            case 0x3c5:
                if (svga->seqaddr == 0x12) {
                    viper_ctl_write(oti, val);
                    return;
                }
                break;
            case 0x3cd:
                oti->viper_page = val;
                viper_set_window(oti);
                return;
            case 0x3c6:
            case 0x3c7:
            case 0x3c8:
            case 0x3c9:
                bt48x_ramdac_out(addr, 0, 0, val, svga->ramdac, svga);
                return;
            default:
                break;
        }
    }

    switch (addr) {
        case 0x3c2:
            svga_out(addr, val, svga);
            svga_recalctimings(svga);
            return;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            sc1502x_ramdac_out(addr, val, oti->ramdac, svga);
            return;

        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            return;

        case 0x3d5:
            if (svga->crtcreg & 0x20)
                return;
            idx = svga->crtcreg;
            if ((idx < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((idx == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old             = svga->crtc[idx];
            svga->crtc[idx] = val;
            if (old != val) {
                if ((idx < 0x0e) || (idx > 0x10)) {
                    if ((idx == 0x0c) || (idx == 0x0d)) {
                        svga->fullchange    = 3;
                        svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) +
                                              ((svga->crtc[8] & 0x60) >> 5) +
                                              ((oti->regs[0x17] & 0x07) << 16);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            return;

        case 0x3de:
            oti->index = val;
            return;

        case 0x3df:
            oti087_ext_write(oti, oti->index, val);
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
oti087_in(uint16_t addr, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;
    uint8_t temp;

    if ((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x3b0)) && (addr < 0x3de) &&
        !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x50)
                temp = 0;
            else
                temp = 0x10;
            break;

        case 0x3c5:
            /* Beige: the Viper VLB's board control register */
            if (oti->p9000 && (svga->seqaddr == 0x12))
                temp = oti->viper_ctl;
            else
                temp = svga_in(addr, svga);
            break;

        case 0x3cd:
            /* Beige: the Viper VLB's Power 9000 page */
            temp = oti->p9000 ? oti->viper_page : svga_in(addr, svga);
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            /* Beige: the Vipers' 3C7h reads the VGA's DAC state (0 after a write index, 3 after a read
               one), not the Bt485's address. Inferred from their BIOSes, which save the byte and set
               the index back through 3C7h when it isn't 0, else through 3C8h (INT 10h, 1C01h and 1C02h). */
            if (oti->p9000 && (addr == 0x3c7))
                temp = svga->dac_status;
            else if (oti->p9000)
                temp = bt48x_ramdac_in(addr, 0, 0, svga->ramdac, svga);
            else
                temp = sc1502x_ramdac_in(addr, oti->ramdac, svga);
            break;

        case 0x3cf:
            temp = svga->gdcreg[svga->gdcaddr & 0xf];
            break;

        case 0x3d4:
            temp = svga->crtcreg;
            break;

        case 0x3d5:
            if (svga->crtcreg & 0x20)
                temp = 0xff;
            else
                temp = svga->crtc[svga->crtcreg];
            break;

        case 0x3de:
            temp = oti->index;
            break;

        case 0x3df:
            temp = oti087_ext_read(oti, oti->index);
            break;

        default:
            temp = svga_in(addr, svga);
            break;
    }

    return temp;
}

/* True colour through the chip's x3 mode: G, R, B bytes per pixel. */
static void
oti087_render_24bpp_grb(svga_t *svga)
{
    uint32_t *p;
    uint32_t  addr;

    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (!svga->changedvram[svga->memaddr >> 12] && !svga->changedvram[(svga->memaddr >> 12) + 1] &&
        !svga->fullchange)
        return;

    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    for (int x = 0; x <= (svga->hdisp + svga->scrollcache); x++) {
        addr   = svga->memaddr;
        *p++   = svga_lookup_lut_ram(svga, (svga->vram[addr & svga->vram_display_mask] << 8) |
                                        (svga->vram[(addr + 1) & svga->vram_display_mask] << 16) |
                                        svga->vram[(addr + 2) & svga->vram_display_mask]);
        svga->memaddr += 3;
    }
    svga->memaddr &= svga->vram_display_mask;
}

static void
oti087_recalctimings(svga_t *svga)
{
    const oti_t *oti     = (oti_t *) svga->priv;
    int          clk_sel = ((svga->miscout >> 2) & 3) | (oti->regs[0x06] & 0x0c);

    if (oti->p9000) {
        /* Beige: Viper VLB: the ICD2061A makes the dot clock, which the Bt485 may double;
           the Power 9000 takes the screen over while it is shown. */
        double   clk  = icd2061_getclock((svga->miscout >> 2) & 3, svga->clock_gen);
        uint32_t size = 0x40000 << ((oti->regs[0x02] >> 1) & 3);

        bt48x_recalctimings(svga->ramdac, svga);
        if (svga->clock_multiplier)
            clk *= 2.0;
        if (p9000_core_recalctimings(oti->p9000, svga, clk))
            return;

        svga->hoverride         = 0;
        svga->adv_flags        &= ~FLAG_NO_SHIFT3;
        svga->vram_display_mask = MIN(size, oti->vram_size << 10) - 1;
        svga->clock             = (cpuclock * (double) (1ULL << 32)) / clk;
    } else
        svga->clock = (cpuclock * (double) (1ULL << 32)) / oti087_clocks[clk_sel];

    svga->memaddr_latch |= (oti->regs[0x17] & 0x07) << 16;

    if (oti->regs[0x14] & 0x01)
        svga->vtotal += 0x400;
    if (oti->regs[0x14] & 0x02)
        svga->dispend += 0x400;
    if (oti->regs[0x14] & 0x04)
        svga->vsyncstart += 0x400;

    svga->interlace = !!(oti->regs[0x14] & 0x80);

    if (!oti087_packed(oti) || !(svga->gdcreg[6] & 1) || svga->scrblank || !(svga->crtc[0x17] & 0x80))
        return;

    /* Oak packed pixel mode: a character clock is eight pixels whatever the halved dot
       clock (3C4h index 1 bit 3) does to the timing, and the offset counts 16 bytes. */
    if (svga->seqregs[1] & 0x08) {
        svga->hdisp >>= 1;
        svga->dots_per_clock >>= 1;
    }
    svga->rowoffset <<= 1;

    /* Hi-colour and true colour (21h bits 0/1) multiply the horizontal timings by 2 or 3
       inside the chip, so the CRTC is programmed in pixels; without them the CRTC counts
       bytes and the DAC (the SC15025's own mode) makes the pixels. The clock is the bytes'
       all the same: the chip divides it by 2 or 3 for the DAC (5Fh: 78 MHz, 60 Hz). */
    if (oti->regs[0x21] & 0x03)
        svga->clock *= (oti->regs[0x21] & 0x02) ? 3.0 : 2.0;
    switch (svga->bpp) {
        case 15:
        case 16:
            svga->render = (svga->bpp == 16) ? svga_render_16bpp_highres : svga_render_15bpp_highres;
            if (!(oti->regs[0x21] & 0x03)) {
                svga->hdisp >>= 1;
                svga->dots_per_clock >>= 1;
            }
            break;
        case 24:
            if (oti->regs[0x21] & 0x02) {
                /* The chip's own true colour mode: pixels are G, R, B in memory (as Oak's
                   true colour driver writes them: found from its system colours and
                   desktop, not documented), and the BIOS's CRTC display end is one
                   character short of the width (mode 5Fh: 4Eh for 640 pixels). */
                svga->render = oti087_render_24bpp_grb;
                svga->hdisp  = (svga->crtc[1] + 2) * 8;
            } else if (oti->regs[0x21] & 0x01)
                svga->render = svga_render_24bpp_highres;
            else {
                svga->render = svga_render_24bpp_highres;
                svga->hdisp /= 3;
                svga->clocks_per_dot = 3;
            }
            break;
        case 32:
            svga->render = svga_render_32bpp_highres;
            if (!(oti->regs[0x21] & 0x03)) {
                svga->hdisp >>= 2;
                svga->dots_per_clock >>= 2;
            }
            break;
        default:
            svga->render = svga_render_8bpp_highres;
            break;
    }
}

/* --- The OTI-087 on the new VGA core ----------------------------------------------- */

static double
oti087_core_clock(svga_t *svga, int sel)
{
    const oti_t *oti = (oti_t *) svga->priv;

    return oti087_clocks[sel | (oti->regs[0x06] & 0x0c)];
}

/* Index 2 asks for less or more memory than is fitted: past the fitted there is none. */
static uint32_t
oti087_core_mem(uint32_t a, void *priv)
{
    const svga_t *svga = (svga_t *) priv;

    a &= svga->vram_mask;
    return (a < svga->vram_max) ? a : 0xffffffff;
}

static void
oti087_core_timing(svga_t *svga)
{
    const oti_t *oti  = (oti_t *) svga->priv;
    vgacore_t   *c    = (vgacore_t *) svga->vgacore;
    uint8_t      r14  = oti->regs[0x14];
    uint8_t      r21  = oti->regs[0x21];
    int          gfx  = svga->gdcreg[0x06] & 0x01;
    int          mul  = (svga->crtc[0x17] & 0x04) ? 2 : 1;
    int          n    = (r21 & 0x02) ? 3 : ((r21 & 0x01) ? 2 : 1);
    uint32_t     size = svga->vram_mask + 1;

    if (size != svga->vram_max)
        c->ext.mem_map = oti087_core_mem;
    c->ext.ma_mask  = (MIN(size, svga->vram_max) >> 2) - 1;
    c->ext.start_hi = (uint32_t) (oti->regs[0x17] & 0x07) << 16;

    if (r14 & 0x01)
        c->vtotal += 0x400 * mul;
    if (r14 & 0x02) /* the databook's; VGADOC has the display end here */
        c->vblank_start += 0x400 * mul;
    if (r14 & 0x04)
        c->vsync_start += 0x400 * mul;
    c->ext.ilace = !!(r14 & 0x80);

    if (!gfx || !oti087_packed(oti))
        return;

    /* Oak packed pixels: a byte a dot. The halved dot clock changes the rate, not the
       dots (640x480: 63 MHz halved); the offset counts 16 bytes. */
    c->ext.pix8    = 1;
    c->ext.row_mul = 4;
    if (c->dot_div == 2) {
        c->dot_div = 1;
        svga->clock *= 2.0;
    }
    if (svga->bpp > 8) {
        c->ext.hicolor = svga->bpp;
        if (svga->bpp >= 24)
            c->ext.dot_skip = svga->bpp >> 3;
    }

    if (n > 1) {
        /* Hi-colour and true colour (21h bits 0 and 1): the CRTC is programmed in
           pixels, and "all horizontal CRT parameters are multiplied" by 2 or 3. The
           clock is the bytes' (5Fh: 78 MHz, 60 Hz). */
        int end = c->hblank_start + 1;

        while (((end ^ c->hblank_end) & c->hblank_end_mask) != 0)
            end++;
        if (end >= c->htotal)
            end -= c->htotal;
        if (n == 3) {
            /* In the chip's own true colour mode the BIOS's display end is one character
               short of the width (mode 5Fh: 4Eh for 640 pixels), and pixels are green,
               red, blue, as Oak's driver writes them (neither is documented). */
            c->hdispend++;
            c->ext.hicolor_rgb = 2;
            if (c->hblank_start < c->hdispend)
                c->ext.spare_disp = 1;
        }
        c->htotal *= n;
        c->hdispend *= n;
        c->hblank_start *= n;
        c->hblank_end      = end * n;
        c->hblank_end_mask = 0xffff;
        c->hsync_start *= n;
        c->hsync_end *= n;
        c->skew *= n;
    }
}

static void
oti087_core_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;

    if (oti->p9000) {
        /* The Vipers' board logic, as in oti087_out(). */
        switch (addr) {
            case 0x3c4:
                oti->viper_seq_idx = val;
                break;
            case 0x3c2:
                vgacore_out(addr, val, svga);
                icd2061_write(svga->clock_gen, (val >> 2) & 0x03);
                svga_recalctimings(svga);
                return;
            case 0x3c5:
                if (oti->viper_seq_idx == 0x12) {
                    viper_ctl_write(oti, val);
                    return;
                }
                break;
            case 0x3cd:
                oti->viper_page = val;
                viper_set_window(oti);
                return;
            case 0x3c6 ... 0x3c9:
                vgacore_catch_up(svga);
                bt48x_ramdac_out(addr, 0, 0, val, svga->ramdac, svga);
                return;
            default:
                break;
        }
    }

    switch (addr) {
        case 0x3c6 ... 0x3c9:
            sc1502x_ramdac_out(addr, val, oti->ramdac, svga);
            return;

        case 0x3de:
            oti->index = val;
            return;

        case 0x3df:
            vgacore_catch_up(svga);
            oti087_ext_write(oti, oti->index, val);
            return;

        default:
            break;
    }

    vgacore_out(addr, val, svga);
    if ((addr == 0x3cf) && (svga->gdcaddr == 6))
        svga_recalctimings(svga);
}

static uint8_t
oti087_core_in(uint16_t addr, void *priv)
{
    oti_t  *oti  = (oti_t *) priv;
    svga_t *svga = &oti->svga;

    if (oti->p9000) {
        switch (addr) {
            case 0x3c4:
                return oti->viper_seq_idx;
            case 0x3c5:
                if (oti->viper_seq_idx == 0x12)
                    return oti->viper_ctl;
                break;
            case 0x3cd:
                return oti->viper_page;
            case 0x3c7: /* the DAC state, as in oti087_in() */
                return svga->dac_status;
            case 0x3c6:
            case 0x3c8:
            case 0x3c9:
                return bt48x_ramdac_in(addr, 0, 0, svga->ramdac, svga);
            default:
                break;
        }
    }

    switch (addr) {
        case 0x3c6 ... 0x3c9:
            return sc1502x_ramdac_in(addr, oti->ramdac, svga);
        case 0x3de:
            return oti->index;
        case 0x3df:
            return oti087_ext_read(oti, oti->index);
        default:
            return vgacore_in(addr, svga);
    }
}

/* The Vipers on the core: the ICD2061A makes the dot clock, which the Bt485 may
   double; the Power 9000 takes the screen over while it is shown. */
static double
viper_core_clock(svga_t *svga, int sel)
{
    double clk = icd2061_getclock(sel & 0x03, svga->clock_gen);

    bt48x_recalctimings(svga->ramdac, svga);
    if (svga->clock_multiplier)
        clk *= 2.0;
    return clk;
}

static void
viper_core_timing(svga_t *svga)
{
    const oti_t *oti = (oti_t *) svga->priv;

    if (p9000_core_vgacore_timing(oti->p9000, svga, viper_core_clock(svga, (svga->miscout >> 2) & 0x03)))
        return;
    oti087_core_timing(svga);
}

/* The Bt485's cursor over the finished line, in either picture. */
static int
viper_core_pointer(svga_t *svga, int line, int draw)
{
    oti_t     *oti = (oti_t *) svga->priv;
    vgacore_t *c   = svga->vgacore;
    const int  dpc = c->dots * c->dot_div;
    const int  w   = c->hdispend * dpc;
    uint32_t   buf[64];
    int        x;
    int        size;

    if (!draw && (oti->viper_cur_frame != c->frame)) {
        oti->viper_cur_frame     = c->frame;
        svga->dac_hwcursor_latch = svga->dac_hwcursor;
    }
    size = svga->dac_hwcursor_latch.cur_ysize;
    line -= svga->dac_hwcursor_latch.y;
    if (!svga->dac_hwcursor_latch.ena || (line < 0) || (line >= size))
        return 0;
    if (!draw)
        return 1;
    x = svga->dac_hwcursor_latch.x;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < size; i++) {
            int       d    = x + i;
            uint32_t *cell = ((d >= 0) && (d < w)) ? vgacore_char_cell(svga, d / dpc) : NULL;

            if (cell && pass)
                cell[d % dpc] = buf[i];
            else if (!pass)
                buf[i] = cell ? cell[d % dpc] : 0;
        }
        if (!pass)
            bt48x_cursor_line(svga, line, 0, buf, size);
    }
    return 1;
}

/*
 * The drawing assists, in packed pixel mode. With the 64-bit latch (22h bit 4), colour
 * expansion (30h bit 0) or the pixel mask (30h bit 3) on, a CPU byte at address A reaches
 * the eight pixels A & ~7 .. A | 7: each is written with the VGA write mode, logical
 * function and bit mask against its byte of the 64-bit latch. Without the pixel mask only
 * pixel A & 7 is written (the address masking of packed pixel mode) unless the byte is
 * expanded, which writes all eight. A read loads the 64-bit latch from the eight pixels.
 * In planar modes the colour expansion makes each plane's byte from the foreground and
 * background colours, and the pixel mask stands in for the map mask (low nibble at odd
 * addresses, high nibble at even ones).
 */
static uint8_t
oti087_alu(svga_t *svga, uint8_t val, uint8_t latch)
{
    uint8_t mask = svga->gdcreg[8];

    switch (svga->gdcreg[3] & 0x18) {
        default:
        case 0x00:
            return (val & mask) | (latch & ~mask);
        case 0x08:
            return (val | ~mask) & latch;
        case 0x10:
            return (val & mask) | latch;
        case 0x18:
            return (val & mask) ^ latch;
    }
}

static uint8_t
oti087_bitrev(uint8_t val)
{
    val = ((val & 0xf0) >> 4) | ((val & 0x0f) << 4);
    val = ((val & 0xcc) >> 2) | ((val & 0x33) << 2);
    return ((val & 0xaa) >> 1) | ((val & 0x55) << 1);
}

/* Byte addr of the memory was written. */
static void
oti087_mark(svga_t *svga, uint32_t addr)
{
    if (svga->vgacore)
        vgacore_mark(svga, addr);
    else
        svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
}

static void
oti087_write_packed(oti_t *oti, uint32_t addr, uint8_t val)
{
    svga_t  *svga = &oti->svga;
    int      mode = svga->gdcreg[5] & 3;
    uint8_t  ctl  = oti->regs[0x30];
    uint8_t  pmask;
    uint8_t  src;
    uint8_t  data;
    uint32_t base;

    addr &= svga->decode_mask;
    base = addr & ~7;
    if (base >= svga->vram_max)
        return;
    base &= svga->vram_mask;

    if (ctl & 0x08)
        pmask = (ctl & 0x10) ? oti087_bitrev(oti->regs[0x34]) : oti->regs[0x34];
    else if (ctl & 0x01)
        pmask = 0xff;
    else
        pmask = 1 << (addr & 7);

    /* Expansion source, made bit i = pixel i: bit 7 is the first pixel, of the pattern
       register as of the CPU byte. */
    src = oti087_bitrev((ctl & 0x04) ? oti->regs[0x33] : val);

    if (mode == 0)
        val = (val >> (svga->gdcreg[3] & 7)) | (val << (8 - (svga->gdcreg[3] & 7)));

    oti087_mark(svga, base);

    for (int i = 0; i < 8; i++) {
        if (!(pmask & (1 << i)))
            continue;
        if (ctl & 0x01)
            data = (src & (1 << i)) ? oti->regs[0x31] : oti->regs[0x32];
        else
            data = val;
        switch (mode) {
            case 1:
                svga->vram[base | i] = svga->latch.b[i];
                break;
            case 2:
                svga->vram[base | i] = oti087_alu(svga, (data & (1 << i)) ? 0xff : 0x00, svga->latch.b[i]);
                break;
            default:
                svga->vram[base | i] = oti087_alu(svga, data, svga->latch.b[i]);
                break;
        }
    }
}

static uint8_t
oti087_read_packed(oti_t *oti, uint32_t addr)
{
    svga_t  *svga = &oti->svga;
    uint32_t base;

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xff;
    addr &= svga->vram_mask;
    base = addr & ~7;
    for (int i = 0; i < 8; i++)
        svga->latch.b[i] = svga->vram[base | i];

    return svga->vram[addr];
}

static void
oti087_write_planar(oti_t *oti, uint32_t addr, uint8_t val)
{
    svga_t *svga = &oti->svga;
    uint8_t ctl  = oti->regs[0x30];
    uint8_t planes;
    uint8_t data;

    if (ctl & 0x08)
        planes = (addr & 1) ? (oti->regs[0x34] & 0x0f) : (oti->regs[0x34] >> 4);
    else
        planes = svga->seqregs[2] & 0x0f;

    addr = (addr << 2) & svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;

    oti087_mark(svga, addr);

    for (int p = 0; p < 4; p++) {
        if (!(planes & (1 << p)))
            continue;
        if (ctl & 0x01)
            data = (((oti->regs[0x31] >> p) & 1) ? val : 0x00) | (((oti->regs[0x32] >> p) & 1) ? ~val : 0x00);
        else
            data = val;
        if ((svga->gdcreg[5] & 3) == 1)
            svga->vram[addr | p] = svga->latch.b[p];
        else
            svga->vram[addr | p] = oti087_alu(svga, data, svga->latch.b[p]);
    }
}

/* A byte the assists have no part in. */
static void
oti087_core_write(svga_t *svga, uint32_t addr, uint8_t val, int linear)
{
    if (linear) {
        cycles -= video_timing_get(&svga->timing)->write_b;
        vgacore_write_at(svga, addr, val);
    } else
        vgacore_write(addr, val, svga);
}

static uint8_t
oti087_core_read(svga_t *svga, uint32_t addr, int linear)
{
    if (!linear)
        return vgacore_read(addr, svga);
    cycles -= video_timing_get(&svga->timing)->read_b;
    return vgacore_read_at(svga, addr);
}

/* A window address's offset, or ffffffffh. */
static uint32_t
oti087_decode(svga_t *svga, uint32_t addr, int write)
{
    return svga->vgacore ? (uint32_t) vgacore_cpu_offset(svga, addr, write) : svga_decode_addr(svga, addr, write);
}

static void
oti087_write_common(oti_t *oti, uint32_t addr, uint8_t val, int linear)
{
    svga_t *svga = &oti->svga;
    int     c4   = svga->vgacore ? (svga->seqregs[4] & 8) : svga->chain4;
    int     c2   = svga->vgacore ? !(svga->seqregs[4] & 4) : svga->chain2_write;

    if (!oti087_assist(oti) || (!svga->vgacore && (svga->writemode > 3)) ||
        (!oti087_packed(oti) && (c4 || c2 || !(oti->regs[0x30] & 0x09)))) {
        if (svga->vgacore)
            oti087_core_write(svga, addr, val, linear);
        else if (linear)
            svga_write_linear(addr, val, svga);
        else
            svga_write(addr, val, svga);
        return;
    }

    cycles -= video_timing_get(&svga->timing)->write_b;

    if (!linear) {
        addr = oti087_decode(svga, addr, 1);
        if (addr == 0xffffffff)
            return;
    }

    if (oti087_packed(oti))
        oti087_write_packed(oti, addr, val);
    else
        oti087_write_planar(oti, addr, val);
}

static uint8_t
oti087_read_common(oti_t *oti, uint32_t addr, int linear)
{
    svga_t *svga = &oti->svga;

    if (!(oti->regs[0x22] & 0x10) || !oti087_packed(oti))
        return svga->vgacore ? oti087_core_read(svga, addr, linear) : linear ? svga_read_linear(addr, svga) : svga_read(addr, svga);

    cycles -= video_timing_get(&svga->timing)->read_b;

    if (!linear) {
        addr = oti087_decode(svga, addr, 0);
        if (addr == 0xffffffff)
            return 0xff;
    }

    return oti087_read_packed(oti, addr);
}

static void
oti087_write(uint32_t addr, uint8_t val, void *priv)
{
    oti087_write_common((oti_t *) priv, addr, val, 0);
}

static void
oti087_writew(uint32_t addr, uint16_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (!oti087_assist(oti)) {
        if (oti->core)
            vgacore_writew(addr, val, &oti->svga);
        else
            svga_writew(addr, val, &oti->svga);
        return;
    }
    oti087_write_common(oti, addr, val & 0xff, 0);
    oti087_write_common(oti, addr + 1, val >> 8, 0);
}

static void
oti087_writel(uint32_t addr, uint32_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (!oti087_assist(oti) && !oti->core) {
        svga_writel(addr, val, &oti->svga);
        return;
    }
    oti087_writew(addr, val & 0xffff, priv);
    oti087_writew(addr + 2, val >> 16, priv);
}

static uint8_t
oti087_read(uint32_t addr, void *priv)
{
    return oti087_read_common((oti_t *) priv, addr, 0);
}

static uint16_t
oti087_readw(uint32_t addr, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (!(oti->regs[0x22] & 0x10))
        return oti->core ? vgacore_readw(addr, &oti->svga) : svga_readw(addr, &oti->svga);

    return oti087_read_common(oti, addr, 0) | (oti087_read_common(oti, addr + 1, 0) << 8);
}

static uint32_t
oti087_readl(uint32_t addr, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (!(oti->regs[0x22] & 0x10) && !oti->core)
        return svga_readl(addr, &oti->svga);

    return oti087_readw(addr, priv) | (oti087_readw(addr + 2, priv) << 16);
}

static void
oti087_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    oti087_write_common(oti, OTI087_LINEAR(oti, addr), val, 1);
}

static void
oti087_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    addr = OTI087_LINEAR(oti, addr);
    if (!oti087_assist(oti)) {
        if (oti->core) {
            cycles -= video_timing_get(&oti->svga.timing)->write_w;
            vgacore_writew_at(&oti->svga, addr, val);
        } else
            svga_writew_linear(addr, val, &oti->svga);
        return;
    }
    oti087_write_common(oti, addr, val & 0xff, 1);
    oti087_write_common(oti, addr + 1, val >> 8, 1);
}

static void
oti087_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (!oti087_assist(oti) && !oti->core) {
        svga_writel_linear(OTI087_LINEAR(oti, addr), val, &oti->svga);
        return;
    }
    oti087_writew_linear(addr, val & 0xffff, priv);
    oti087_writew_linear(addr + 2, val >> 16, priv);
}

static uint8_t
oti087_read_linear(uint32_t addr, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    return oti087_read_common(oti, OTI087_LINEAR(oti, addr), 1);
}

static uint16_t
oti087_readw_linear(uint32_t addr, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (!(oti->regs[0x22] & 0x10) && oti->core) {
        cycles -= video_timing_get(&oti->svga.timing)->read_w;
        addr = OTI087_LINEAR(oti, addr);
        return vgacore_read_at(&oti->svga, addr) | (vgacore_read_at(&oti->svga, addr + 1) << 8);
    }
    if (!(oti->regs[0x22] & 0x10))
        return svga_readw_linear(OTI087_LINEAR(oti, addr), &oti->svga);

    return oti087_read_linear(addr, priv) | (oti087_read_linear(addr + 1, priv) << 8);
}

static uint32_t
oti087_readl_linear(uint32_t addr, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (!(oti->regs[0x22] & 0x10) && !oti->core)
        return svga_readl_linear(OTI087_LINEAR(oti, addr), &oti->svga);

    return oti087_readw_linear(addr, priv) | (oti087_readw_linear(addr + 2, priv) << 16);
}

/* Beige: Diamond Viper PCI board logic. */
/* The sequencer index as the board sees it: the core keeps only the VGA's bits of it. */
static uint8_t
viper_seqaddr(const oti_t *oti)
{
    return oti->core ? oti->viper_seq_idx : oti->svga.seqaddr;
}

static void
viper_pci_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if ((addr == 0x3c4) || ((addr == 0x3c5) && (viper_seqaddr(oti) == 0x12))) {
        OTI087_OUT(oti)(addr, val, oti); /* the board's own decode, the chip on or off */
        return;
    }

    switch (oti->viper_ctl & 0x03) {
        case 0x00:
            if (addr == 0x3c0) {
                oti087_pos_out(0x46e8, val, oti);
                return;
            }
            break;
        case 0x01:
            if ((addr == 0x3c2) && (oti->pos & 0x10)) {
                oti087_pos_out(0x0102, val, oti);
                return;
            }
            break;
        case 0x02:
            if ((addr & ~0x001) == 0x3ce) {
                if (oti->io_on)
                    OTI087_OUT(oti)(addr + 0x10, val, oti);
                return;
            }
            break;
        default:
            break;
    }

    if (oti->io_on && ((addr & ~0x001) != 0x3de) && (addr != 0x3cd)) {
        OTI087_OUT(oti)(addr, val, oti);
        /* Graphics controller index 6 (and, on the core, 3C2h) places the window anew and so opens it: it
           stays shut while the PCI command register keeps memory off. */
        if (!oti->pci_map && oti->svga.mapping.enable) {
            oti->en_map = 1;
            mem_mapping_disable(&oti->svga.mapping);
        }
    }
}

static uint8_t
viper_pci_in(uint16_t addr, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if ((addr == 0x3c4) || ((addr == 0x3c5) && (viper_seqaddr(oti) == 0x12)))
        return OTI087_IN(oti)(addr, oti);

    switch (oti->viper_ctl & 0x03) {
        case 0x01:
            if ((addr == 0x3c2) && (oti->pos & 0x10))
                return oti087_pos_in(0x0102, oti);
            break;
        case 0x02:
            if ((addr & ~0x001) == 0x3ce)
                return oti->io_on ? OTI087_IN(oti)(addr + 0x10, oti) : 0xff;
            break;
        default:
            break;
    }

    if (!oti->io_on || ((addr & ~0x001) == 0x3de) || (addr == 0x3cd))
        return 0xff;
    return OTI087_IN(oti)(addr, oti);
}

static void
viper_pci_io_out(uint16_t addr, uint8_t val, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    addr &= 0x0fff;
    if (addr == 0x000) {
        oti->viper_page = val;
        viper_set_window(oti);
    } else if (addr == 0x200) {
        oti->viper_aux[0] = val;
        viper_set_window(oti);
    } else if (addr == 0x300)
        oti->viper_aux[1] = val;
    else if (addr & 0xc00)
        viper_dac_out(VIPER_PCI_DAC(addr), val, oti);
}

static uint8_t
viper_pci_io_in(uint16_t addr, void *priv)
{
    oti_t *oti = (oti_t *) priv;

    addr &= 0x0fff;
    if (addr == 0x000)
        return oti->viper_page;
    if (addr == 0x200)
        return oti->viper_aux[0];
    if (addr == 0x300)
        return oti->viper_aux[1];
    if (addr & 0xc00)
        return viper_dac_in(VIPER_PCI_DAC(addr), oti);
    return 0xff;
}

/* Everything the configuration space places or switches. */
static void
viper_pci_update(oti_t *oti)
{
    uint8_t  cmd = oti->pci_regs[PCI_REG_COMMAND];
    uint32_t mem = ((uint32_t) oti->pci_regs[0x13] << 24) | ((oti->pci_regs[0x12] & 0xc0) << 16);
    uint32_t rom = ((uint32_t) oti->pci_regs[0x33] << 24) | (oti->pci_regs[0x32] << 16) |
                   ((oti->pci_regs[0x31] & 0x80) << 8);

    io_removehandler(0x03a0, 64, viper_pci_in, NULL, NULL, viper_pci_out, NULL, NULL, oti);
    if (oti->viper_io)
        io_removehandler(oti->viper_io, 0x1000, viper_pci_io_in, NULL, NULL, viper_pci_io_out, NULL, NULL, oti);
    oti->viper_io = 0;
    if (cmd & PCI_COMMAND_IO) {
        io_sethandler(0x03a0, 64, viper_pci_in, NULL, NULL, viper_pci_out, NULL, NULL, oti);
        oti->viper_io = (oti->pci_regs[0x15] & 0xf0) << 8;
        if (oti->viper_io)
            io_sethandler(oti->viper_io, 0x1000, viper_pci_io_in, NULL, NULL, viper_pci_io_out, NULL, NULL, oti);
    }

    oti087_update_io(oti);

    p9000_core_set_base(oti->p9000, (cmd & PCI_COMMAND_MEM) ? mem : 0);
    viper_set_window(oti);

    if ((cmd & PCI_COMMAND_MEM) && (oti->pci_regs[0x30] & 0x01) && rom)
        mem_mapping_set_addr(&oti->bios_rom.mapping, rom, 0x8000);
    else
        mem_mapping_disable(&oti->bios_rom.mapping);
}

static uint8_t
viper_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const oti_t *oti = (oti_t *) priv;

    switch (addr) {
        case 0x00:
            return 0x0e; /* Weitek */
        case 0x01:
            return 0x10;
        case 0x02:
            return 0x01; /* Power 9001 */
        case 0x03:
            return 0x90;
        case 0x07:
            return 0x02; /* medium DEVSEL timing */
        case 0x0b:
            return 0x03; /* VGA compatible */
        case PCI_REG_COMMAND:
        case 0x12:
        case 0x13:
        case 0x15:
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
        case 0x3c:
            return oti->pci_regs[addr];
        case 0x14:
            return 0x01; /* I/O space */
        default:
            return 0x00;
    }
}

static void
viper_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    static const struct {
        uint8_t addr;
        uint8_t mask;
    } writable[] = {
        { PCI_REG_COMMAND, 0x23 }, { 0x12, 0xc0 }, { 0x13, 0xff }, { 0x15, 0xf0 }, { 0x30, 0x01 },
        { 0x31, 0x80 }, { 0x32, 0xff }, { 0x33, 0xff }, { 0x3c, 0xff }
    };
    oti_t *oti = (oti_t *) priv;

    for (size_t i = 0; i < sizeof(writable) / sizeof(writable[0]); i++) {
        if (writable[i].addr == addr) {
            oti->pci_regs[addr] = val & writable[i].mask;
            if (addr != 0x3c)
                viper_pci_update(oti);
            return;
        }
    }
}

static void
oti087_init(oti_t *oti, const device_t *info)
{
    svga_t *svga = &oti->svga;

    oti->is_087    = 1;
    oti->vlb       = !!(info->flags & DEVICE_VLB);
    /* Beige: the Viper VLB's memory option is the Power 9000's VRAM. */
    oti->viper_pci = oti->chip_id == OTI_087_VIPER_PCI;
    if (oti->viper_pci)
        oti->chip_id = OTI_087_VIPER;
    oti->vram_size = (oti->chip_id == OTI_087_VIPER) ? 256 : device_get_config_int("memory");

    rom_init(&oti->bios_rom, oti->viper_pci ? BIOS_VIPER_PCI_PATH : ((oti->chip_id == OTI_087_VIPER) ? BIOS_VIPER_VLB_PATH : BIOS_087_PATH),
             0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    if ((oti->chip_id == OTI_087_VIPER) && !oti->viper_pci)
        viper_bios_unscramble(&oti->bios_rom);

    video_inform_card(&oti->svga.timing, (oti->vlb || oti->viper_pci) ? &timing_oti087_vlb : &timing_oti087_isa, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    /* The full 2 MB the chip addresses; vram_max is what is fitted. */
    svga_init(info, svga, oti, 0x200000,
              oti->core ? NULL : oti087_recalctimings, OTI087_IN(oti), OTI087_OUT(oti), NULL, NULL);
    svga->vram_max = oti->vram_size << 10;

    mem_mapping_set_handler(&svga->mapping, oti087_read, oti087_readw, oti087_readl,
                            oti087_write, oti087_writew, oti087_writel);
    mem_mapping_set_p(&svga->mapping, oti);
    mem_mapping_add(&oti->linear_mapping, 0, 0,
                    oti087_read_linear, oti087_readw_linear, oti087_readl_linear,
                    oti087_write_linear, oti087_writew_linear, oti087_writel_linear,
                    NULL, MEM_MAPPING_EXTERNAL, oti);
    mem_mapping_add(&oti->linear_mapping_vlb, 0, 0,
                    oti087_read_linear, oti087_readw_linear, oti087_readl_linear,
                    oti087_write_linear, oti087_writew_linear, oti087_writel_linear,
                    NULL, MEM_MAPPING_EXTERNAL, oti);
    mem_mapping_disable(&oti->linear_mapping);
    mem_mapping_disable(&oti->linear_mapping_vlb);

    if (oti->chip_id == OTI_087_VIPER) {
        svga->ramdac            = device_add(&bt485_ramdac_device);
        svga->clock_gen         = device_add(&icd2061_device);
        svga->dac_hwcursor_draw = bt48x_hwcursor_draw;
        svga->vblank_start      = viper_vblank_start;
        oti->ramdac             = svga->ramdac;
        oti->p9000              = p9000_core_init(svga, device_get_config_int("memory") << 20);
        for (int i = 1; (i < 4) && !oti->viper_pci; i++)
            io_sethandler(0x03c6 | (i << 14), 4, viper_dac_in, NULL, NULL, viper_dac_out, NULL, NULL, oti);
    } else
        oti->ramdac = device_add(&sc1502x_ramdac_device);

    /* Straps. Configuration register 1: 16-bit BIOS, add-on card (the VGA87 BIOS takes
       bit 2 for add-on), AT bus on the ISA card, 512Kx8 DRAM, VL-Bus CPU clock on the VLB
       card. Configuration register 2: 486 local bus on the VLB card. */
    /* Index 0 is not in the databook: Oak's Windows drivers take a value of 1 to 3 there
       for an OTI-087 ("This is not a(n) OTI-087 or -043 VGA adapter" otherwise). */
    oti->regs[0x00]    = 0x02;
    oti->regs[0x07]    = 0x01 | 0x04 | 0x18 | (oti->vlb ? 0x80 : 0x02);
    oti->regs[0x08]    = oti->vlb ? 0x02 : 0x00;
    oti->regs[0x02]    = (oti->vram_size >= 2048) ? 0x06 : ((oti->vram_size >= 1024) ? 0x04 : ((oti->vram_size >= 512) ? 0x02 : 0x00));
    oti->regs[0x04]    = 0x0f;
    oti->regs[0x19]    = 0x04;
    oti->regs[0x20]    = 0x01;
    oti->regs[0x4c]    = 0x10;
    oti->dipswitch_val = 0x18;
    oti->vram_mask     = (oti->vram_size << 10) - 1;
    oti087_update_memsize(oti);

    if (oti->core) {
        if (oti->p9000) {
            oti->viper_cur_frame = -1;
            oti_core_init(oti, viper_core_clock, viper_core_timing);
            ((vgacore_t *) svga->vgacore)->pointer = viper_core_pointer;
        } else
            oti_core_init(oti, oti087_core_clock, oti087_core_timing);
        /* The core's window handlers, behind the card's own. */
        mem_mapping_set_handler(&svga->mapping, oti087_read, oti087_readw, oti087_readl,
                                oti087_write, oti087_writew, oti087_writel);
        mem_mapping_set_p(&svga->mapping, oti);
    }

    /* Add-on mode: 46E8h and 102h, both on after reset. */
    oti->pos     = 0x08;
    oti->reg_102 = 0x01;
    oti->en_map  = 1;
    if (!oti->viper_pci) {
        io_sethandler(0x46e8, 1, oti087_pos_in, NULL, NULL, oti087_pos_out, NULL, NULL, oti);
        io_sethandler(0x0102, 1, oti087_pos_in, NULL, NULL, oti087_pos_out, NULL, NULL, oti);
    }
    oti087_update_io(oti);
    if (oti->viper_pci) {
        oti->viper_ctl                 = 0x03;
        oti->pci_regs[PCI_REG_COMMAND] = PCI_COMMAND_IO | PCI_COMMAND_MEM;
        oti->pci_regs[0x32]            = 0x0c;
        pci_add_card(PCI_ADD_NORMAL, viper_pci_read, viper_pci_write, oti, &oti->pci_slot);
        viper_pci_update(oti);
    }

    svga->miscout       = 1;
    svga->packed_chain4 = 1;
    if (oti->core)
        svga_recalctimings(svga);
}

static void *
oti_init(const device_t *info)
{
    oti_t      *oti   = calloc(1, sizeof(oti_t));
    const char *romfn = NULL;

    oti->chip_id = info->local;
    oti->core    = !vgacore_legacy_forced();

    if (oti->chip_id >= OTI_087_VLB) {
        oti087_init(oti, info);
        return oti;
    }

    oti->dipswitch_val = 0x18;

    switch (oti->chip_id) {
        case OTI_037C:
            romfn          = BIOS_037C_PATH;
            oti->vram_size = 256;
            oti->regs[0]   = 0x08; /* FIXME: The BIOS wants to read this at index 0? This index is undocumented. */
            break;

        case OTI_037_PBL300SX:
            romfn          = NULL;
            oti->chip_id   = 0;
            oti->vram_size = 256;
            oti->regs[0]   = 0x08; /* FIXME: The BIOS wants to read this at index 0? This index is undocumented. */
            break;

        case OTI_067_AMA932J:
            romfn          = BIOS_067_AMA932J_PATH;
            oti->chip_id   = 2;
            oti->vram_size = device_get_config_int("memory");
            oti->dipswitch_val |= 0x20;
            oti->pos = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;

        case OTI_067_M300:
            if (rom_present(BIOS_067_M300_15_PATH))
                romfn = BIOS_067_M300_15_PATH;
            else
                romfn = BIOS_067_M300_08_PATH;
            oti->vram_size = device_get_config_int("memory");
            oti->pos       = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;

        case OTI_067:
        case OTI_077:
            romfn          = BIOS_077_PATH;
            oti->vram_size = device_get_config_int("memory");
            oti->pos       = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;
        case OTI_077_ACER100T:
            romfn          = BIOS_077_ACER100T_PATH;
            oti->vram_size = device_get_config_int("memory");
            oti->pos = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;
        case OTI_077_PCS44C:
            romfn          = BIOS_077_PCS44C_PATH;
            oti->vram_size = device_get_config_int("memory");
            oti->pos = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;
        case OTI_077_PB400:
            romfn          = NULL;
            oti->vram_size = device_get_config_int("memory");
            oti->pos = 0x08; /* Tell the BIOS the I/O ports are already enabled to avoid a double I/O handler mess. */
            io_sethandler(0x46e8, 1, oti_pos_in, NULL, NULL, oti_pos_out, NULL, NULL, oti);
            break;

        default:
            break;
    }

    if (romfn != NULL)
        rom_init(&oti->bios_rom, romfn,
                 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

    oti->vram_mask = (oti->vram_size << 10) - 1;

    if (oti->chip_id == OTI_077_ACER100T) {
        /*
           josephillips: Required to show all BIOS
           information on Acer 100T only
        */
        video_inform_card(&oti->svga.timing, &timing_oti, 0x1, video_monitor_pending);
    } else
        video_inform_card(&oti->svga.timing, &timing_oti, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    svga_init(info, &oti->svga, oti, oti->vram_size << 10,
              oti->core ? NULL : oti_recalctimings, OTI_IN(oti), OTI_OUT(oti), NULL, NULL);

    if ((oti->chip_id == OTI_077) || (oti->chip_id == OTI_077_ACER100T) ||
        (oti->chip_id == OTI_077_PCS44C) || (oti->chip_id == OTI_077_PB400))
        oti->svga.ramdac = device_add(&sc11487_ramdac_device); /*Actually a 82c487, probably a clone.*/

    io_sethandler(0x03a0, 64,
                  OTI_IN(oti), NULL, NULL, OTI_OUT(oti), NULL, NULL, oti);

    oti->svga.miscout       = 0;
    oti->svga.packed_chain4 = 1;

    if (oti->core)
        oti_core_init(oti, oti_core_clock, oti_core_timing);

    return oti;
}

static void
oti_close(void *priv)
{
    oti_t *oti = (oti_t *) priv;

    if (oti->p9000)
        p9000_core_close(oti->p9000);

    vgacore_close(&oti->svga);
    svga_close(&oti->svga);

    free(oti);
}

static void
oti_speed_changed(void *priv)
{
    oti_t *oti = (oti_t *) priv;

    svga_recalctimings(&oti->svga);
}

static void
oti_force_redraw(void *priv)
{
    oti_t *oti = (oti_t *) priv;

    vgacore_invalidate(&oti->svga);
    oti->svga.fullchange = oti->svga.monitor->mon_changeframecount;
}

static int
oti037c_available(void)
{
    return (rom_present(BIOS_037C_PATH));
}

static int
oti067_ama932j_available(void)
{
    return (rom_present(BIOS_067_AMA932J_PATH));
}

static int
oti077_acer100t_available(void)
{
    return (rom_present(BIOS_077_ACER100T_PATH));
}

static int
oti077_pcs44c_available(void)
{
    return (rom_present(BIOS_077_PCS44C_PATH));
}

static int
oti077_pb400_available(void)
{
    return (rom_present(BIOS_077_PB400_PATH));
}

static int
oti067_077_available(void)
{
    return (rom_present(BIOS_077_PATH));
}

static int
oti067_m300_available(void)
{
    if (rom_present(BIOS_067_M300_15_PATH))
        return (rom_present(BIOS_067_M300_15_PATH));
    else
        return (rom_present(BIOS_067_M300_08_PATH));
}

// clang-format off
static const device_config_t oti067_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value = 256 },
            { .description = "512 KB", .value = 512 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t oti067_ama932j_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 256,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value = 256 },
            { .description = "512 KB", .value = 512 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t oti077_acer100t_config[] = {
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

/* Beige */
static const device_config_t oti087_config[] = {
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
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t oti077_config[] = {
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
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t oti037c_device = {
    .name          = "Oak OTI-037C",
    .internal_name = "oti037c",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti037c_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = NULL
};

const device_t oti037_pbl300sx_device = {
    .name          = "Oak OTI-037 On-Board (Packard Bell PB300/PB320)",
    .internal_name = "oti037_pbl300sx",
    .flags         = DEVICE_ISA,
    .local         = 1,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Packard Bell PB300/PB320",
    .config        = NULL
};

const device_t oti067_device = {
    .name          = "Oak OTI-067",
    .internal_name = "oti067",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = 2,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti067_077_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = oti067_config
};

const device_t oti067_ama932j_device = {
    .name          = "Oak OTI-067 On-Board (Arche AMA-932J)",
    .internal_name = "oti067_ama932j",
    .flags         = DEVICE_ISA,
    .local         = 3,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti067_ama932j_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Arche AMA-932J",
    .config        = oti067_ama932j_config
};

const device_t oti067_m300_device = {
    .name          = "Oak OTI-067 On-Board (Olivetti M300-08/15)",
    .internal_name = "oti067_m300",
    .flags         = DEVICE_ISA,
    .local         = 4,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti067_m300_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Olivetti M300-08/15",
    .config        = oti067_config
};

const device_t oti077_device = {
    .name          = "Oak OTI-077",
    .internal_name = "oti077",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = 5,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti067_077_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = oti077_config
};

const device_t oti077_acer100t_device = {
    .name          = "Oak OTI-077 On-Board (Acer 100T)",
    .internal_name = "oti077_acer100t",
    .flags         = DEVICE_ISA,
    .local         = 6,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti077_acer100t_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Acer 100T",
    .config        = oti077_acer100t_config
};
const device_t oti077_pcs44c_device = {
    .name          = "Oak OTI-077 On-Board (Olivetti PCS 44/C)",
    .internal_name = "oti077_pcs44c",
    .flags         = DEVICE_ISA,
    .local         = 7,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti077_pcs44c_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .machine       = "Olivetti PCS 44/C",
    .config        = oti077_acer100t_config
};

const device_t oti077_pb400_device = {
    .name          = "Oak OTI-077 On-Board (Packard Bell PB400)",
    .internal_name = "oti077_pb400",
    .flags         = DEVICE_ISA,
    .local         = 8,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti077_pb400_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = oti077_acer100t_config
};

/* Beige: OTI-087 cards, with Oak's VGA87 BIOS (sign-on "Paradise SVGA BIOS Rev. TBv1.01B"). */
static int
oti087_available(void)
{
    return rom_present(BIOS_087_PATH);
}

const device_t oti087_isa_device = {
    .name          = "Oak OTI-087 (ISA)",
    .internal_name = "oti087_isa",
    .flags         = DEVICE_ISA16,
    .local         = OTI_087_ISA,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti087_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = oti087_config
};

const device_t oti087_vlb_device = {
    .name          = "Oak OTI-087 (VLB)",
    .internal_name = "oti087_vlb",
    .flags         = DEVICE_VLB,
    .local         = OTI_087_VLB,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = oti087_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = oti087_config
};

/* Beige: Diamond Viper VLB (Weitek Power 9000 + OTI-087X), BIOS 3.13. */
static int
viper_vlb_available(void)
{
    return rom_present(BIOS_VIPER_VLB_PATH);
}

static const device_config_t viper_vlb_config[] = {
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
};

const device_t p9000_viper_vlb_device = {
    .name          = "Weitek Power 9000 (Diamond Viper VLB)",
    .internal_name = "viper_vlb",
    .flags         = DEVICE_VLB,
    .local         = OTI_087_VIPER,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = viper_vlb_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = viper_vlb_config
};

/* Beige: Diamond Viper PCI, BIOS 3.10. */
static int
viper_pci_available(void)
{
    return rom_present(BIOS_VIPER_PCI_PATH);
}

const device_t p9000_viper_pci_device = {
    .name          = "Weitek Power 9000 (Diamond Viper PCI)",
    .internal_name = "viper_pci",
    .flags         = DEVICE_PCI,
    .local         = OTI_087_VIPER_PCI,
    .init          = oti_init,
    .close         = oti_close,
    .reset         = NULL,
    .available     = viper_pci_available,
    .speed_changed = oti_speed_changed,
    .force_redraw  = oti_force_redraw,
    .config        = viper_vlb_config
};
