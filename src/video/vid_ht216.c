/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Video 7 VGA 1024i emulation.
 *
 *          Beige: all on the new VGA core (vid_vga_core.c;
 *          BEIGE_VGA_LEGACY_CORE=1: the old one).
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2019 Sarah Walker.
 *          Copyright 2019 Miran Grca.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/io.h>
#include <beige/mca.h>
#include <beige/mem.h>
#include <beige/timer.h>
#include <beige/pic.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/video.h>
#include <beige/vid_8514a.h>
#include <beige/vid_xga.h>
#include <beige/vid_svga.h>
#include <beige/vid_svga_render.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_ati_eeprom.h>
#include <beige/vid_ati_mach8.h>
#include <beige/plat_fallthrough.h>
#include <beige/plat_unused.h>

typedef struct ht216_t {
    struct ht216_t *reset_state;
    svga_t svga;

    mem_mapping_t linear_mapping;

    rom_t bios_rom;

    uint32_t vram_mask, linear_base;
    uint8_t  adjust_cursor, monitor_type;
    uint8_t  start_x2;
    uint8_t  clk_sel;

    int ext_reg_enable;
    int isabus;
    int mca;

    uint8_t  read_bank_reg[2], write_bank_reg[2];
    uint16_t id, misc;
    uint32_t read_banks[2], write_banks[2];

    uint8_t bg_latch[8];
    uint8_t fg_latch[4];
    uint8_t bg_plane_sel, fg_plane_sel;

    uint8_t ht_regs[256];
    uint8_t extensions, reg_3cb;
    uint16_t ctl;

    uint8_t pos_regs[8];

    /* On the new core. */
    int core;
    int bank_split; /* E8h/E9h were written after F6h, F9h and Misc Output: they bank */
    int ptr_x;
    int ptr_y;

    /* The CGA and Hercules emulation (HT208 and HT209; FEh bits 6-7). */
    int     emu;           /* it is on */
    uint8_t emu_crtc[18];  /* the 6845's registers, */
    uint8_t emu_mode;      /* ... 3D8h or 3B8h, */
    uint8_t emu_color;     /* ... 3D9h */
    uint8_t emu_cfg;       /* ... and 3BFh, as the software wrote them */
    uint8_t emu_save[25];  /* CR00-CR18 from before */
    uint8_t emu_ar10;      /* ... and AR10 and AR11 */
    uint8_t emu_ar11;
} ht216_t;

#define HT_MISC_PAGE_SEL (1 << 5)

/*Shifts CPU VRAM read address by 3 bits, for use with fat pixel color expansion*/
#define HT_REG_C8_MOVSB    (1 << 0)
#define HT_REG_C8_E256     (1 << 4)
#define HT_REG_C8_XLAM     (1 << 6)

#define HT_REG_CD_P8PCEXP  (1 << 0)
#define HT_REG_CD_FP8PCEXP (1 << 1)
#define HT_REG_CD_BMSKSL   (3 << 2)
#define HT_REG_CD_RMWMDE   (1 << 5)
/*Use GDC data rotate as offset when reading VRAM data into latches*/
#define HT_REG_CD_ASTODE (1 << 6)
#define HT_REG_CD_EXALU  (1 << 7)

#define HT_REG_E0_SBAE   (1 << 7)

#define HT_REG_F9_XPSEL  (1 << 0)

/*Enables A[14:15] of VRAM address in chain-4 modes*/
#define HT_REG_FC_ECOLRE (1 << 2)
#define HT_REG_FC_SEQOE  (1 << 4)

#define HT_REG_FE_FBRC   (1 << 1)
#define HT_REG_FE_FBMC   (3 << 2)
#define HT_REG_FE_FBRSL  (3 << 4)

void     ht216_remap(ht216_t *ht216);

void     ht216_out(uint16_t addr, uint8_t val, void *priv);
void     ht216_outw(uint16_t addr, uint16_t val, void *priv);
uint8_t  ht216_in(uint16_t addr, void *priv);
uint16_t ht216_inw(uint16_t addr, void *priv);

void     ht216_disable(void *priv, uint16_t port);
void     ht216_enable(void *priv, uint16_t port);
static int ht216_emu_64k(const ht216_t *ht216);
static void ht216_sleep(ht216_t *ht216);

#define BIOS_G2_GC205_PATH              "roms/video/video7/BIOS.BIN"
#define BIOS_VIDEO7_VGA_1024I_219_PATH  "roms/video/video7/Video Seven VGA 1024i - BIOS - v2.19 - 435-0062-05 - U17 - 27C256.BIN"
#define BIOS_VIDEO7_VGA_1024I_700_PATH  "roms/video/video7/Headland Video7 VGA 1024i v7.0 32x8 (IP) NMC27C256B@DIP28.BIN"
#define BIOS_VIDEO7_VGA_1024I_704_HP_LO_PATH  "roms/video/video7/Headland Video 7 VGA 1024i even v7.04 27C256 LO.bin"
#define BIOS_VIDEO7_VGA_1024I_704_HP_HI_PATH  "roms/video/video7/Headland Video 7 VGA 1024i odd v7.04 27C256 HI.bin"
#define BIOS_RADIUS_SVGA_MULTIVIEW_PATH "roms/video/video7/U18.BIN"
#define BIOS_VIDEO7_VRAM_II_ERGO_PATH   "roms/video/video7/VRAM-II_453-0100-06_M27256_v8.59.bin"
#define BIOS_HT216_PATH                 "roms/video/video7/octek-agva-21.BIN"
#define BIOS_HT216_32_PATH              "roms/video/video7/HT21632.BIN"

static video_timings_t timing_v7vga_isa = { .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 5, .read_w = 5, .read_l = 10 };
static video_timings_t timing_v7vga_mca = { .type = VIDEO_MCA, .write_b = 4, .write_w = 5, .write_l = 10, .read_b = 5, .read_w = 5, .read_l = 10 };
static video_timings_t timing_v7vga_vlb = { .type = VIDEO_BUS, .write_b = 5, .write_w = 5, .write_l = 9, .read_b = 20, .read_w = 20, .read_l = 30 };

#ifdef ENABLE_HT216_LOG
int ht216_do_log = ENABLE_HT216_LOG;

static void
ht216_log(const char *fmt, ...)
{
    va_list ap;

    if (ht216_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ht216_log(fmt, ...)
#endif

static int  ht216_core_out(ht216_t *ht216, uint16_t addr, uint8_t val);
static int  ht216_core_in(ht216_t *ht216, uint16_t addr, uint8_t *ret);

/*Remap address for chain-4/doubleword style layout*/
static __inline uint32_t
dword_remap(svga_t *svga, uint32_t in_addr)
{
    if (svga->packed_chain4)
        return in_addr;

    return ((in_addr & 0xfffc) << 2) | ((in_addr & 0x30000) >> 14) | (in_addr & ~0x3ffff);
}

static void
ht216_recalc_bank_regs(ht216_t *ht216, int mode)
{
    const svga_t *svga = &ht216->svga;

    if (mode) {
        ht216->read_bank_reg[0]  = ht216->ht_regs[0xe8];
        ht216->write_bank_reg[0] = ht216->ht_regs[0xe8];
        ht216->read_bank_reg[1]  = ht216->ht_regs[0xe9];
        ht216->write_bank_reg[1] = ht216->ht_regs[0xe9];
    } else {
        ht216->read_bank_reg[0]  = ((ht216->ht_regs[0xf6] & 0xc) << 4);
        ht216->read_bank_reg[1]  = ((ht216->ht_regs[0xf6] & 0xc) << 4);
        ht216->write_bank_reg[0] = ((ht216->ht_regs[0xf6] & 0x3) << 6);
        ht216->write_bank_reg[1] = ((ht216->ht_regs[0xf6] & 0x3) << 6);

        if (svga->packed_chain4 || (ht216->ht_regs[0xfc] & HT_REG_FC_ECOLRE)) {
            ht216->read_bank_reg[0] |= (ht216->misc & 0x20);
            ht216->read_bank_reg[1] |= (ht216->misc & 0x20);
            ht216->write_bank_reg[0] |= (ht216->misc & 0x20);
            ht216->write_bank_reg[1] |= (ht216->misc & 0x20);
        }

        if (svga->packed_chain4 || ((ht216->ht_regs[0xfc] & 0x06) == 0x04)) {
            ht216->read_bank_reg[0] |= ((ht216->ht_regs[0xf9] & 1) << 4);
            ht216->read_bank_reg[1] |= ((ht216->ht_regs[0xf9] & 1) << 4);
            ht216->write_bank_reg[0] |= ((ht216->ht_regs[0xf9] & 1) << 4);
            ht216->write_bank_reg[1] |= ((ht216->ht_regs[0xf9] & 1) << 4);
        }
    }
}

/* The display start: the CRTC's, doubled where the address counter counts
   in units of 8 bytes (the VRAM II's 256-colour modes), with F6h bits 5-4,
   the 256 KB bank the display is in, above it. (F6h bit 7 is the split
   screen's wrap at the bank boundary, not a start address.) */
static void
ht216_set_start_address(ht216_t *ht216)
{
    svga_t *svga = &ht216->svga;

    svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
    if (ht216->start_x2)
        svga->memaddr_latch <<= 1;
    svga->memaddr_latch += ((ht216->ht_regs[0xf6] & 0x30) << 12);
}

void
ht216_out(uint16_t addr, uint8_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t  *svga  = &ht216->svga;
    uint8_t  old;

    ht216_log("ht216 %i out %04X %02X %04X:%04X\n", ht216->misc & 1, addr, val, CS, cpu_state.pc);

    if (ht216->core && ht216_core_out(ht216, addr, val))
        return;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(ht216->misc & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x102:
            old = ht216->pos_regs[2];

            ht216->pos_regs[2] = val;

            if ((old ^ val) & 0x01)
                ht216_sleep(ht216);
            return;
        case 0x104:
            if (ht216->pos_regs[2] == 0x05)
                ht216->pos_regs[4] = val;

            return;
        case 0x105:
            if (ht216->pos_regs[2] == 0x05) {
                ht216->pos_regs[5] = val;
            }
            return;
        case 0x106:
            if (ht216->pos_regs[2] == 0x05) {
                ht216->pos_regs[6] = val;
            }
            return;
        case 0x107:
            if (ht216->pos_regs[2] == 0x05) {
                ht216->pos_regs[7] = val;
            }
            return;

        case 0x3c2:
            /*Bit 17 of the display memory address, only active on odd/even modes, has no effect on graphics modes.*/
            ht216->clk_sel = (ht216->clk_sel & ~0x03) | ((val & 0x0c) >> 2);
            ht216->misc   = val;
            ht216_log("HT216 misc val=%02x, mode=0, chain4=%x\n", val, svga->chain4);
            ht216_recalc_bank_regs(ht216, 0);
            ht216_remap(ht216);
            svga_recalctimings(svga);
            break;

        case 0x3c4:
            svga->seqaddr = val;
            break;

        case 0x3c5:
            if (svga->seqaddr == 4) {
                svga->chain2_write = !(val & 4);
                svga->chain4       = val & 8;
                ht216_remap(ht216);
            } else if (svga->seqaddr == 6) {
                if (val == 0xea)
                    ht216->ext_reg_enable = 1;
                else if (val == 0xae)
                    ht216->ext_reg_enable = 0;
#ifdef ENABLE_HT216_LOG
                /* Functionality to output to the console a dump of all registers for debugging purposes. */
            } else if (svga->seqaddr == 0x7f) {
                ht216_log(" 8  |   0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F\n");
                ht216_log("----+-------------------------------------------------\n");
                ht216_log(" 8  |  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ht216->ht_regs[0x80], ht216->ht_regs[0x81], ht216->ht_regs[0x82], ht216->ht_regs[0x83],
                          ht216->ht_regs[0x84], ht216->ht_regs[0x85], ht216->ht_regs[0x86], ht216->ht_regs[0x87],
                          ht216->ht_regs[0x88], ht216->ht_regs[0x89], ht216->ht_regs[0x8a], ht216->ht_regs[0x8b],
                          ht216->ht_regs[0x8c], ht216->ht_regs[0x8d], ht216->ht_regs[0x8e], ht216->ht_regs[0x8f]);
                ht216_log(" 9  |  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ht216->ht_regs[0x90], ht216->ht_regs[0x91], ht216->ht_regs[0x92], ht216->ht_regs[0x93],
                          ht216->ht_regs[0x94], ht216->ht_regs[0x95], ht216->ht_regs[0x96], ht216->ht_regs[0x97],
                          ht216->ht_regs[0x98], ht216->ht_regs[0x99], ht216->ht_regs[0x9a], ht216->ht_regs[0x9b],
                          ht216->ht_regs[0x9c], ht216->ht_regs[0x9d], ht216->ht_regs[0x9e], ht216->ht_regs[0x9f]);
                ht216_log(" A  |  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ht216->ht_regs[0xa0], ht216->ht_regs[0xa1], ht216->ht_regs[0xa2], ht216->ht_regs[0xa3],
                          ht216->ht_regs[0xa4], ht216->ht_regs[0xa5], ht216->ht_regs[0xa6], ht216->ht_regs[0xa7],
                          ht216->ht_regs[0xa8], ht216->ht_regs[0xa9], ht216->ht_regs[0xaa], ht216->ht_regs[0xab],
                          ht216->ht_regs[0xac], ht216->ht_regs[0xad], ht216->ht_regs[0xae], ht216->ht_regs[0xaf]);
                ht216_log(" B  |  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ht216->ht_regs[0xb0], ht216->ht_regs[0xb1], ht216->ht_regs[0xb2], ht216->ht_regs[0xb3],
                          ht216->ht_regs[0xb4], ht216->ht_regs[0xb5], ht216->ht_regs[0xb6], ht216->ht_regs[0xb7],
                          ht216->ht_regs[0xb8], ht216->ht_regs[0xb9], ht216->ht_regs[0xba], ht216->ht_regs[0xbb],
                          ht216->ht_regs[0xbc], ht216->ht_regs[0xbd], ht216->ht_regs[0xbe], ht216->ht_regs[0xbf]);
                ht216_log(" C  |  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ht216->ht_regs[0xc0], ht216->ht_regs[0xc1], ht216->ht_regs[0xc2], ht216->ht_regs[0xc3],
                          ht216->ht_regs[0xc4], ht216->ht_regs[0xc5], ht216->ht_regs[0xc6], ht216->ht_regs[0xc7],
                          ht216->ht_regs[0xc8], ht216->ht_regs[0xc9], ht216->ht_regs[0xca], ht216->ht_regs[0xcb],
                          ht216->ht_regs[0xcc], ht216->ht_regs[0xcd], ht216->ht_regs[0xce], ht216->ht_regs[0xcf]);
                ht216_log(" D  |  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ht216->ht_regs[0xd0], ht216->ht_regs[0xd1], ht216->ht_regs[0xd2], ht216->ht_regs[0xd3],
                          ht216->ht_regs[0xd4], ht216->ht_regs[0xd5], ht216->ht_regs[0xd6], ht216->ht_regs[0xd7],
                          ht216->ht_regs[0xd8], ht216->ht_regs[0xd9], ht216->ht_regs[0xda], ht216->ht_regs[0xdb],
                          ht216->ht_regs[0xdc], ht216->ht_regs[0xdd], ht216->ht_regs[0xde], ht216->ht_regs[0xdf]);
                ht216_log(" E  |  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ht216->ht_regs[0xe0], ht216->ht_regs[0xe1], ht216->ht_regs[0xe2], ht216->ht_regs[0xe3],
                          ht216->ht_regs[0xe4], ht216->ht_regs[0xe5], ht216->ht_regs[0xe6], ht216->ht_regs[0xe7],
                          ht216->ht_regs[0xe8], ht216->ht_regs[0xe9], ht216->ht_regs[0xea], ht216->ht_regs[0xeb],
                          ht216->ht_regs[0xec], ht216->ht_regs[0xed], ht216->ht_regs[0xee], ht216->ht_regs[0xef]);
                ht216_log(" F  |  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ht216->ht_regs[0xf0], ht216->ht_regs[0xf1], ht216->ht_regs[0xf2], ht216->ht_regs[0xf3],
                          ht216->ht_regs[0xf4], ht216->ht_regs[0xf5], ht216->ht_regs[0xf6], ht216->ht_regs[0xf7],
                          ht216->ht_regs[0xf8], ht216->ht_regs[0xf9], ht216->ht_regs[0xfa], ht216->ht_regs[0xfb],
                          ht216->ht_regs[0xfc], ht216->ht_regs[0xfd], ht216->ht_regs[0xfe], ht216->ht_regs[0xff]);
                return;
#endif
            } else if ((svga->seqaddr >= 0x80) && ht216->ext_reg_enable) {
                old                                  = ht216->ht_regs[svga->seqaddr & 0xff];
                ht216->ht_regs[svga->seqaddr & 0xff] = val;

                ht216_log("ExtSeqAddr=%02x, Write=%02x.\n", svga->seqaddr & 0xff, val);
                switch (svga->seqaddr & 0xff) {
                    case 0x83:
                        svga->attraddr = val & 0x1f;
                        svga->attrff   = !!(val & 0x80);
                        svga->attr_palette_enable = !!(val & 0x20);
                        break;

                    case 0x94:
                    case 0xff:
                        svga->hwcursor.addr = ((ht216->ht_regs[0x94] << 6) | 0xc000 | ((ht216->ht_regs[0xff] & 0x60) << 11)) << 2;
                        svga->hwcursor.addr &= svga->vram_mask;
                        if (svga->crtc[0x17] == 0xeb) /*Looks like that 1024x768 mono mode expects 512K of video memory*/
                            svga->hwcursor.addr += 0x40000;
                        break;
                    case 0x9c:
                    case 0x9d:
                        svga->hwcursor.x = ht216->ht_regs[0x9d] | ((ht216->ht_regs[0x9c] & 7) << 8);
                        break;
                    case 0x9e:
                    case 0x9f:
                        svga->hwcursor.y = ht216->ht_regs[0x9f] | ((ht216->ht_regs[0x9e] & 3) << 8);
                        break;

                    case 0xa0:
                        svga->latch.b[0] = val;
                        break;
                    case 0xa1:
                        svga->latch.b[1] = val;
                        break;
                    case 0xa2:
                        svga->latch.b[2] = val;
                        break;
                    case 0xa3:
                        svga->latch.b[3] = val;
                        break;

                    case 0xa4:
                        if (ht216->id >= 0x7761) {
                            ht216->clk_sel = (val >> 2) & 0x0f;
                        } else {
                            if ((ht216->id == 0x7152) && ht216->mca) {
                                if (val & 0x10)
                                    val &= ~0x10;
                                else if (!(val & 0x10))
                                    val |= 0x10;
                            }
                            ht216->clk_sel = (val >> 2) & 0x07;
                        }
                        ht216->misc = (ht216->misc & ~0x0c) | ((ht216->clk_sel & 0x03) << 2);
                        svga->miscout = (svga->miscout & ~0x0c) | ((ht216->clk_sel & 0x03) << 2);
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                        break;
                    case 0xf8:
                        if (ht216->id >= 0x7761) {
                            if ((val & 0x05) == 0x05)
                                ht216->clk_sel = (val >> 4) & 0x0f;
                        } else {
                            if ((val & 0x06) == 0x06)
                                ht216->clk_sel = (val >> 5) & 0x03;
                        }
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                        break;

                    case 0xa5:
                        svga->hwcursor.ena = !!(val & 0x80);
                        break;

                    case 0xc8:
                        if ((old ^ val) & HT_REG_C8_E256) {
                            svga->fullchange = svga->monitor->mon_changeframecount;
                            svga_recalctimings(svga);
                        }
                        ht216_remap(ht216);
                        break;

                    case 0xca:
                        if (ht216->id >= 0x7761)
                            svga_recalctimings(svga);
                        break;

                    case 0xc9:
                    case 0xcf:
                        ht216_remap(ht216);
                        break;

                    case 0xe0:
                        svga->adv_flags &= ~FLAG_RAMDAC_SHIFT;
                        if (val & 0x04)
                            svga->adv_flags |= FLAG_RAMDAC_SHIFT;
                        svga_recalctimings(svga);
                        fallthrough;
                    /*Bank registers*/
                    case 0xe8:
                    case 0xe9:
                        ht216_log("HT216 reg 0x%02x write = %02x, mode = 1, chain4 = %x\n", svga->seqaddr & 0xff, val, svga->chain4);
                        ht216_recalc_bank_regs(ht216, 1);
                        ht216_remap(ht216);
                        break;

                    case 0xec:
                        ht216->fg_latch[0] = val;
                        break;
                    case 0xed:
                        ht216->fg_latch[1] = val;
                        break;
                    case 0xee:
                        ht216->fg_latch[2] = val;
                        break;
                    case 0xef:
                        ht216->fg_latch[3] = val;
                        break;

                    case 0xf0:
                        ht216->fg_latch[ht216->fg_plane_sel] = val;
                        ht216->fg_plane_sel                  = (ht216->fg_plane_sel + 1) & 3;
                        break;

                    case 0xf1:
                        ht216->bg_plane_sel = val & 3;
                        ht216->fg_plane_sel = (val & 0x30) >> 4;
                        break;

                    case 0xf2:
                        svga->latch.b[ht216->bg_plane_sel] = val;
                        ht216->bg_plane_sel                = (ht216->bg_plane_sel + 1) & 3;
                        break;

                    case 0xf6:
                        /*Bits 18 and 19 of the display memory address*/
                        ht216_log("HT216 reg 0xf6 write = %02x, mode = 0, chain4 = %x, vram mask = %08x, cr17 = %02x\n", val, svga->chain4, svga->vram_display_mask, svga->crtc[0x17]);
                        ht216_recalc_bank_regs(ht216, 0);
                        ht216_remap(ht216);
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                        break;

                    case 0xf9:
                        /*Bit 16 of the display memory address, only active when in chain4 mode and 256 color mode.*/
                        ht216_log("HT216 reg 0xf9 write = %02x, mode = 0, chain4 = %x\n", val & HT_REG_F9_XPSEL, svga->chain4);
                        ht216_recalc_bank_regs(ht216, 0);
                        ht216_remap(ht216);
                        break;

                    case 0xfc:
                        ht216_log("HT216 reg 0xfc write = %02x, mode = 0, chain4 = %x, bit 7 = %02x, packedchain = %02x\n", val, svga->chain4, val & 0x80, val & 0x20);
                        svga->packed_chain4 = !!(val & 0x20);
                        ht216_recalc_bank_regs(ht216, 0);
                        ht216_remap(ht216);
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                        break;

                    default:
                        break;
                }
                return;
            }
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (((ht216->id == 0x7152) && ht216->mca) || (ht216->id == 0x7765))
                sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
            else
                svga_out(addr, val, svga);
            return;

        case 0x3cb:
            if ((ht216->id == 0x7152) && ht216->mca) {
                /* Bit 7 is the read-only mercury tilt-switch orientation sensor
                   (0 = landscape, 1 = portrait); only bits 6:0 are writable. */
                ht216->reg_3cb = (ht216->reg_3cb & 0x80) | (val & 0x7f);
                svga_set_ramdac_type(svga, (val & 0x20) ? RAMDAC_6BIT : RAMDAC_8BIT);
                return;
            }
            break;

        case 0x3cf:
            if (svga->gdcaddr == 5) {
                svga->chain2_read = val & 0x10;
                ht216_remap(ht216);
            } else if (svga->gdcaddr == 6) {
                if (val & 8)
                    svga->banked_mask = 0x7fff;
                else
                    svga->banked_mask = 0xffff;
            }

            if (svga->gdcaddr <= 8)
                svga->fast = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) && svga->chain4 && svga->packed_chain4;
            break;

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
                        ht216_set_start_address(ht216);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        case 0x46e8:
            ht216_outw(addr, val, priv);
            break;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

/* The card answers when port 46E8h's bit 3 (enable) is set, its bit 4 (setup)
   is not, and port 102h's bit 0 is set. Off, it ignores every memory and I/O
   access but to those two, and its registers stay as they are (V7VGA
   Technical Reference Manual, 3-17). */
static void
ht216_sleep(ht216_t *ht216)
{
    ht216_disable(ht216, 0x46e8);

    if ((ht216->pos_regs[2] & 0x01) && ((ht216->ctl & 0x0018) == 0x0008)) {
        if (ht216->core || !(ht216->misc & 0x01)) /* the core decodes 3Bxh and 3Dxh itself */
            io_sethandler(0x03a0, 0x0020, ht216_in, NULL, NULL, ht216_out, NULL, NULL, ht216);

        io_sethandler(0x03c0, 0x0020, ht216_in, NULL, NULL, ht216_out, NULL, NULL, ht216);
        ht216_enable(ht216, 0x46e8);
    }
}

void
ht216_outw(uint16_t addr, uint16_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    const uint16_t old = ht216->ctl;

    ht216->ctl = val;

    if ((old ^ val) & 0x0018)
        ht216_sleep(ht216);
}

/* SR8E, the chip's minor revision. The VGA 1024i's is 42h: V7VGA.EXE, the CGA and
   Hercules emulation utility on the disk that came with the board, runs on no other.
   (Its id stays 7140h here: nothing else tells the revisions apart.) */
static uint8_t
ht216_minor(const ht216_t *ht216)
{
    return (ht216->id == 0x7140) ? 0x42 : (ht216->id & 0xff);
}

uint8_t
ht216_in(uint16_t addr, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t  *svga  = &ht216->svga;
    uint8_t  ret   = 0xff;

    if (ht216->core && ht216_core_in(ht216, addr, &ret))
        return ret;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(ht216->misc & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x102:
            ret = ht216->pos_regs[2];
            break;
        case 0x104:
            if (ht216->pos_regs[2] == 0x05) {
                ret = ht216->pos_regs[4];
                ht216_log("HTPOS4 input=%02x.\n", ret);
            }
            break;
        case 0x105:
            if (ht216->pos_regs[2] == 0x05) {
                ret = ht216->pos_regs[5];
                ht216_log("HTPOS5 input=%02x.\n", ret);
            }
            break;
        case 0x106:
            if (ht216->pos_regs[2] == 0x05) {
                ret = ht216->pos_regs[6];
                ht216_log("HTPOS6 input=%02x.\n", ret);
            }
            break;
        case 0x107:
            if (ht216->pos_regs[2] == 0x05)
                ret = ht216->pos_regs[7];
            break;

        case 0x3c4:
            ret = svga->seqaddr;
            break;

        case 0x3c5:
            if (svga->seqaddr == 6) {
                ret = ht216->ext_reg_enable;
                ht216_log("Read Extensions bit 0=%x.\n", ret);
            } else if (svga->seqaddr >= 0x80) {
                if (ht216->ext_reg_enable) {
                    ret = ht216->ht_regs[svga->seqaddr & 0xff];

                    switch (svga->seqaddr & 0xff) {
                        case 0x83:
                            ret = svga->attraddr;
                            if (svga->attrff)
                                ret |= 0x80;
                            if (svga->attr_palette_enable)
                                ret |= 0x20;
                            break;

                        case 0x8e:
                            ret = ht216_minor(ht216);
                            break;
                        case 0x8f:
                            ret = (ht216->id >> 8) & 0xff;
                            break;

                        case 0xa0:
                            ret = svga->latch.b[0];
                            break;
                        case 0xa1:
                            ret = svga->latch.b[1];
                            break;
                        case 0xa2:
                            ret = svga->latch.b[2];
                            break;
                        case 0xa3:
                            ret = svga->latch.b[3];
                            break;

                        case 0xb4:
                            if (ht216->id >= 0x7761) {
                                ret = ht216->pos_regs[4];
                            }
                            break;
                        case 0xb5:
                            if (ht216->id >= 0x7761) {
                                ret = ht216->pos_regs[5];
                            }
                            break;
                        case 0xb6:
                            if (ht216->id >= 0x7761) {
                                ret = ht216->pos_regs[6];
                            }
                            break;
                        case 0xb7:
                            if (ht216->id >= 0x7761) {
                                ret = ht216->pos_regs[7];
                            }
                            break;

                        case 0xf0:
                            ret                 = ht216->fg_latch[ht216->fg_plane_sel];
                            ht216->fg_plane_sel = 0;
                            break;

                        case 0xf2:
                            ret                 = svga->latch.b[ht216->bg_plane_sel];
                            ht216->bg_plane_sel = 0;
                            break;

                        case 0xff:
                            ret = ht216->ht_regs[0xff];
                            if (is286 && (ht216->id < 0x7761))
                                ret |= 0x80;
                            break;

                        default:
                            break;
                    }
                    ht216_log("ExtSeqAddr=%02x Read=%02x.\n", svga->seqaddr & 0xff, ret);
                } else {
                    ret = svga_in(addr, svga);
                    ht216_log("NormalSeqAddr=%02x Read=%02x.\n", svga->seqaddr & 0xff, ret);
                }
            } else
                ret = svga_in(addr, svga);
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (((ht216->id == 0x7152) && ht216->mca) || (ht216->id == 0x7765))
                ret = sc1148x_ramdac_in(addr, 0, svga->ramdac, svga);
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3cb:
            if ((ht216->id == 0x7152) && ht216->mca)
                ret = ht216->reg_3cb;
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3cc:
            ret = ht216->misc;
            ht216_log("MISC read=%02x.\n", ret);
            break;

        case 0x3D4:
            ret = svga->crtcreg;
            break;
        case 0x3D5:
            if (svga->crtcreg == 0x1f)
                ret = svga->crtc[0xc] ^ 0xea;
            else
                ret = svga->crtc[svga->crtcreg];
            break;
        case 0x46e8:
            ret = ht216_inw(addr, priv);
            break;

        default:
            ret = svga_in(addr, svga);
            break;
    }

    if (addr != 0x3da && addr != 0x3ba)
        ht216_log("ht216 %i input %04X %02X %04X:%04X\n", ht216->misc & 1, addr, ret, CS, cpu_state.pc);

    return ret;
}

uint16_t
ht216_inw(uint16_t addr, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    uint16_t ret = ht216->ctl;

    return ret;
}

void
ht216_disable(void *priv, uint16_t port)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t *svga = &ht216->svga;
    ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
    xga_t   *xga = (xga_t *) svga->xga;

    io_removehandler(0x03a0, 0x0040, ht216_in, NULL, NULL, ht216_out, NULL, NULL, ht216);
    mem_mapping_disable(&svga->mapping);
    mem_mapping_disable(&ht216->linear_mapping);
    svga->vga_enabled = 0;
    if (port == 0x03c3) {
        if (ibm8514_active) {
            if (dev != NULL)
                dev->on = 1;
        }
        if (xga_active) {
            if (xga != NULL)
                xga->on = 1;
        }
        svga_recalctimings(svga);
    }
}

void
ht216_enable(void *priv, uint16_t port)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t *svga = &ht216->svga;
    ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
    xga_t   *xga = (xga_t *) svga->xga;

    mem_mapping_enable(&svga->mapping);
    ht216_remap(ht216);
    svga->vga_enabled = 1;
    if (port == 0x03c3) {
        if (ibm8514_active) {
            if (dev != NULL)
                dev->on = 0;
        }
        if (xga_active) {
            if (xga != NULL)
                xga->on = 0;
        }
        svga_recalctimings(svga);
    }
}

void
ht216_remap(ht216_t *ht216)
{
    svga_t *svga = &ht216->svga;

    mem_mapping_disable(&ht216->linear_mapping);
    if (ht216->ht_regs[0xc8] & HT_REG_C8_XLAM) {
        /*Linear mapping enabled*/
        ht216_log("Linear mapping enabled\n");
        ht216->linear_base = ((ht216->ht_regs[0xc9] & 0xf) << 20) | (ht216->ht_regs[0xcf] << 24);
        mem_mapping_disable(&svga->mapping);
        mem_mapping_set_addr(&ht216->linear_mapping, ht216->linear_base, 0x100000);
    }

    ht216->read_banks[0]  = ht216->read_bank_reg[0] << 12;
    ht216->write_banks[0] = ht216->write_bank_reg[0] << 12;

    /* Split bank: two banks used */
    if (ht216->ht_regs[0xe0] & HT_REG_E0_SBAE) {
        ht216->read_banks[1]  = ht216->read_bank_reg[1] << 12;
        ht216->write_banks[1] = ht216->write_bank_reg[1] << 12;
    }

    if (!svga->chain4) {
        ht216->read_banks[0]  = ((ht216->read_banks[0] & 0xc0000) >> 2) | (ht216->read_banks[0] & 0xffff);
        ht216->read_banks[1]  = ((ht216->read_banks[1] & 0xc0000) >> 2) | (ht216->read_banks[1] & 0xffff);
        ht216->write_banks[0] = ((ht216->write_banks[0] & 0xc0000) >> 2) | (ht216->write_banks[0] & 0xffff);
        ht216->write_banks[1] = ((ht216->write_banks[1] & 0xc0000) >> 2) | (ht216->write_banks[1] & 0xffff);
    }

    if (!(ht216->ht_regs[0xe0] & HT_REG_E0_SBAE)) {
        ht216->read_banks[1]  = ht216->read_banks[0] + 0x8000;
        ht216->write_banks[1] = ht216->write_banks[0] + 0x8000;
    }

#ifdef ENABLE_HT216_LOG
    ht216_log("Registers: %02X, %02X, %02X, %02X, %02X\n", ht216->misc, ht216->ht_regs[0xe8], ht216->ht_regs[0xe9],
              ht216->ht_regs[0xf6], ht216->ht_regs[0xf9]);
    ht216_log("Banks: %08X, %08X, %08X, %08X\n", ht216->read_banks[0], ht216->read_banks[1],
              ht216->write_banks[0], ht216->write_banks[1]);
#endif
}

void
ht216_recalctimings(svga_t *svga)
{
    ht216_t   *ht216      = (ht216_t *) svga->priv;
    ibm8514_t *dev        = (ibm8514_t *) svga->dev8514;
    mach_t    *mach       = (mach_t *) svga->ext8514;
    int        high_res_256 = 0;
    int        extendedhigh256col = 0;

    if (ht216->id >= 0x7761) {
        if (ht216->ht_regs[0xe0] & 0x20) {
            if (ht216->ht_regs[0xca] & 0x01)
                svga->htotal |= 0x200;
            if (ht216->ht_regs[0xca] & 0x04)
                svga->hblankstart |= 0x200;
        }
    }

    ht216->start_x2 = 0;

    /* The GC205 has no E0h; its BIOS sets F8h bit 3 for its 1024x768 modes
       alone, with 384 lines a field. */
    if (ht216->id == 0x7070)
        svga->interlace = !!(ht216->ht_regs[0xf8] & 0x08);
    else
        svga->interlace = ht216->ht_regs[0xe0] & 0x01;

    if (svga->interlace)
        high_res_256 = (svga->htotal << 3) > (svga->vtotal << 2);
    else
        high_res_256 = (svga->htotal << 3) > (svga->vtotal << 1);

    ht216->adjust_cursor = 0;

    if (!svga->scrblank && svga->attr_palette_enable) {
        if (!(svga->gdcreg[6] & 0x01) && !(svga->attrregs[0x10] & 0x01)) { /*Text mode*/
            if (svga->seqregs[1] & 8) /*40 column*/
                svga->render = svga_render_text_40;
            else
                svga->render = svga_render_text_80;

            if (ibm8514_active && (svga->dev8514 != NULL)) {
                if (svga->ext8514 != NULL) {
                    if (!(dev->accel.advfunc_cntl & 0x01) && !(mach->accel.clock_sel & 0x01)) /*FIXME: Possibly a BIOS bug within the V7 chips when it's used with a 8514/A card?*/
                        dev->on &= ~0x01;
                }
            }
        } else {
            if (svga->crtc[0x17] == 0xeb) {
                svga->rowoffset <<= 1;
                svga->render = svga_render_2bpp_headland_highres;
            }

            if (svga->bpp == 8) {
                ht216_log("regC8 = %02x, gdcreg5 bit 6 = %02x, no lowres = %02x, regf8 bit 7 = %02x, regfc = %02x, crtc17 = %02x.\n", ht216->ht_regs[0xc8] & HT_REG_C8_E256, svga->gdcreg[5] & 0x40, !svga->lowres, ht216->ht_regs[0xf6] & 0x80, ht216->ht_regs[0xfc] & HT_REG_FC_ECOLRE, svga->crtc[0x17]);
                if (((ht216->ht_regs[0xc8] & HT_REG_C8_E256) || (svga->gdcreg[5] & 0x40)) && (!svga->lowres || (ht216->ht_regs[0xf6] & 0x80))) {
                    if (high_res_256) {
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        ht216->adjust_cursor = 1;
                    }
                    extendedhigh256col = 1;
                    svga->render = svga_render_8bpp_highres;
                } else if (svga->lowres) {
                    if (high_res_256) {
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        ht216->adjust_cursor = 1;
                        extendedhigh256col = 1;
                        svga->render = svga_render_8bpp_highres;
                    } else {
                        ht216_log("8bpp low, packed = %02x, chain4 = %02x\n", svga->packed_chain4, svga->chain4);
                        svga->render = svga_render_8bpp_lowres;
                    }
                } else if (ht216->ht_regs[0xfc] & HT_REG_FC_ECOLRE) {
                    if (ht216->id == 0x7152) {
                        svga->hdisp = svga->crtc[1] - ((svga->crtc[5] & 0x60) >> 5);
                        if (!(svga->crtc[1] & 1))
                            svga->hdisp--;

                        svga->hdisp++;
                        svga->hdisp *= svga->dots_per_clock;
                        svga->rowoffset <<= 1;
                        ht216->start_x2 = 1;
                        if ((svga->crtc[0x17] & 0x60) == 0x20) /*Would result in a garbled screen with trailing cursor glitches*/
                            svga->crtc[0x17] |= 0x40;
                    }
                    extendedhigh256col = 1;
                    svga->render = svga_render_8bpp_highres;
                }
            } else if (svga->bpp == 15) {
                svga->rowoffset <<= 1;
                svga->hdisp >>= 1;
                svga->dots_per_clock >>= 1;
                if ((svga->crtc[0x17] & 0x60) == 0x20) /*Would result in a garbled screen with trailing cursor glitches*/
                    svga->crtc[0x17] |= 0x40;

                extendedhigh256col = 1;
                svga->render = svga_render_15bpp_highres;
            }
        }
    }

    ht216_log("ClkSel V7=%02x, regf8=%02x, rega4=%02x, miscout=%x, vidclock=%02x.\n", ht216->clk_sel, ht216->ht_regs[0xf8], ht216->ht_regs[0xa4], (ht216->misc >> 2) & 0x03, svga->vidclock);
    if ((ht216->id == 0x7152) && ht216->mca) {
        switch (ht216->clk_sel) {
            case 0:
                if (extendedhigh256col && svga->interlace)
                    svga->clock = (cpuclock * (double) (1ULL << 32)) / 47500000.0;
                else
                    svga->clock = (cpuclock * (double) (1ULL << 32)) / 25175000.0;
                break;
            case 1:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 28322000.0;
                break;
            case 2:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 61440000.0; /*FCLK*/
                break;
            case 3:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 50350000.0; /*XRESM*/
                break;
            case 4:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 50350000.0;
                break;
            case 5:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 65000000.0;
                break;
            case 6:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 37575000.0; /*FCLK*/
                break;
            case 7:
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 40000000.0;
                break;
        }
    } else {
        if (ht216->id == 0x7140) {
            if ((ht216->clk_sel == 1) && (extendedhigh256col || svga->interlace))
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 48540000.0; /*DOC-70 from the Video 7 VGA 1024i board*/
            else if ((ht216->clk_sel == 1) && !(ht216->ht_regs[0xf8] & 0x01))
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 65000000.0;
            else {
                /* The Video 7 boards' own clock generator, as measured in VGADOC;
                   the CH9201's order is the later HT216 one. */
                static const double v7_clocks[8] = {
                    25175000.0, 28322000.0, 30000000.0, 32514000.0, 34000000.0, 36000000.0, 38000000.0, 40000000.0
                };

                svga->clock = (cpuclock * (double) (1ULL << 32)) / v7_clocks[ht216->clk_sel & 0x07];
            }
        } else if (ht216->id == 0x7152) {
            if ((ht216->clk_sel == 1) && !(ht216->ht_regs[0xf8] & 0x01))
                svga->clock = (cpuclock * (double) (1ULL << 32)) / 65000000.0;
            else
                svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock(ht216->clk_sel, svga->clock_gen);
        } else if (ht216->id == 0x7070) {
            /* The GC205's clocks: those of the Video 7 boards (VGADOC), but
               2 and 4, which its BIOS's modes need to be 44.9 and 50.35 MHz
               (1024x768 interlaced at 87 Hz, 640x400 and 640x480 in 256
               colours at the VGA's rates). */
            static const double g2_clocks[8] = {
                25175000.0, 28322000.0, 44900000.0, 32514000.0, 50350000.0, 36000000.0, 38000000.0, 40000000.0
            };

            svga->clock = (cpuclock * (double) (1ULL << 32)) / g2_clocks[ht216->clk_sel & 0x07];
        } else
            svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock(ht216->clk_sel, svga->clock_gen);
    }

    ht216_set_start_address(ht216);

    /* F6h bit 6 clear keeps the display address within 256 KB; that is the
       bank of bits 5-4, which the mask cannot hold, so it stays unmasked then. */
    if (svga->crtc[0x17] == 0xeb) /*Looks like 1024x768 mono mode expects 512K of video memory*/
        svga->vram_display_mask = 0x7ffff;
    else
        svga->vram_display_mask = (ht216->ht_regs[0xf6] & 0x70) ? ht216->vram_mask : 0x3ffff;
}

static void
ht216_hwcursor_draw(svga_t *svga, int displine)
{
    const ht216_t *ht216 = (ht216_t *) svga->priv;
    int            shift = (ht216->adjust_cursor ? 2 : 1);
    uint32_t       dat[2];
    int            offset = svga->hwcursor_latch.x + svga->hwcursor_latch.xoff;
    int            width  = (ht216->adjust_cursor ? 16 : 32);

    if (ht216->adjust_cursor)
        offset >>= 1;

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 4;

    dat[0] = (svga->vram[svga->hwcursor_latch.addr] << 24) | (svga->vram[svga->hwcursor_latch.addr + 1] << 16) | (svga->vram[svga->hwcursor_latch.addr + 2] << 8) | svga->vram[svga->hwcursor_latch.addr + 3];
    dat[1] = (svga->vram[svga->hwcursor_latch.addr + 128] << 24) | (svga->vram[svga->hwcursor_latch.addr + 128 + 1] << 16) | (svga->vram[svga->hwcursor_latch.addr + 128 + 2] << 8) | svga->vram[svga->hwcursor_latch.addr + 128 + 3];

    for (int x = 0; x < width; x++) {
        if (!(dat[0] & 0x80000000))
            svga->monitor->target_buffer->line[displine][svga->x_add + offset + x] = 0;
        if (dat[1] & 0x80000000)
            svga->monitor->target_buffer->line[displine][svga->x_add + offset + x] ^= 0xffffff;

        dat[0] <<= shift;
        dat[1] <<= shift;
    }

    svga->hwcursor_latch.addr += 4;
    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 4;
}

static __inline uint8_t
extalu(int op, uint8_t input_a, uint8_t input_b)
{
    uint8_t val;

    switch (op) {
        case 0x0:
            val = 0;
            break;
        case 0x1:
            val = ~(input_a | input_b);
            break;
        case 0x2:
            val = input_a & ~input_b;
            break;
        case 0x3:
            val = ~input_b;
            break;
        case 0x4:
            val = ~input_a & input_b;
            break;
        case 0x5:
            val = ~input_a;
            break;
        case 0x6:
            val = input_a ^ input_b;
            break;
        case 0x7:
            val = ~(input_a & input_b);
            break;
        case 0x8:
            val = input_a & input_b;
            break;
        case 0x9:
            val = ~(input_a ^ input_b);
            break;
        case 0xa:
            val = input_a;
            break;
        case 0xb:
            val = input_a | ~input_b;
            break;
        case 0xc:
            val = input_b;
            break;
        case 0xd:
            val = ~input_a | input_b;
            break;
        case 0xe:
            val = input_a | input_b;
            break;
        case 0xf:
        default:
            val = 0xff;
            break;
    }

    return val;
}

/* FCh bit 4: in odd/even mode the CPU's bytes go to the planes' consecutive
   addresses (offset >> 1) instead of every other one; the BIOSes of the HT209
   and HT216 set it with the CRTC in byte mode for their text modes. */
static int
ht216_seq_oddeven(const ht216_t *ht216)
{
    const svga_t *svga = &ht216->svga;

    return (ht216->ht_regs[0xfc] & HT_REG_FC_SEQOE) && !svga->chain4 && (svga->crtc[0x17] != 0xeb);
}

static uint32_t
ht216_seq_oddeven_addr(uint32_t addr)
{
    return (addr & ~0x1ffff) | ((addr & 0x1fffe) >> 1);
}

static void
ht216_dm_write(ht216_t *ht216, uint32_t addr, uint8_t cpu_dat, uint8_t cpu_dat_unexpanded)
{
    svga_t *svga       = &ht216->svga;
    int     writemask2 = svga->writemask;
    int     reset_wm   = 0;
    latch_t vall;
    uint8_t i;
    uint8_t wm = svga->writemask;
    uint8_t count = 4;
    uint8_t fg_data[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    uint8_t bit_mask = 0x00;
    uint8_t full_mask = 0x0f;

    if (ht216->ht_regs[0xf3] & 0x01) {
        if (ht216->ht_regs[0xf3] & 0x02)
            bit_mask = cpu_dat;
        else
            bit_mask = ht216->ht_regs[0xf4];
    }

    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP)
        writemask2 = svga->seqregs[2];

    if (!(svga->gdcreg[6] & 1))
        svga->fullchange = svga->monitor->mon_changeframecount;

    if (svga->chain4) {
        writemask2 = 1 << (addr & 3);
        addr       = dword_remap(svga, addr) & ~3;
    } else if (svga->chain2_write && (svga->crtc[0x17] != 0xeb)) {
        writemask2 &= ~0xa;
        if (addr & 1)
            writemask2 <<= 1;

        if (ht216_seq_oddeven(ht216))
            addr = ht216_seq_oddeven_addr(addr);
        else
            addr &= ~1;
        addr <<= 2;
    } else
        addr <<= 2;

    if (addr >= svga->vram_max)
        return;

    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;

    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
        count = 8;
        full_mask = 0xff;
    }

    switch (ht216->ht_regs[0xfe] & HT_REG_FE_FBMC) {
        case 0x00:
            for (i = 0; i < count; i++)
                fg_data[i] = cpu_dat;
            break;
        case 0x04:
            if (ht216->ht_regs[0xfe] & HT_REG_FE_FBRC) {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xfa] & (1 << i))
                        fg_data[i] = cpu_dat_unexpanded;
                    else if (ht216->ht_regs[0xfb] & (1 << i))
                        fg_data[i] = 0xff - cpu_dat_unexpanded;
                }
            } else {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xfa] & (1 << i))
                        fg_data[i] = ht216->ht_regs[0xf5];
                    else if (ht216->ht_regs[0xfb] & (1 << i))
                        fg_data[i] = 0xff - ht216->ht_regs[0xf5];
                }
            }
            break;
        case 0x08:
        case 0x0c:
            for (i = 0; i < count; i++)
                fg_data[i] = ht216->fg_latch[i];
            break;

        default:
            break;
    }

    ht216_log("REGF3=%02x, GDCREG8=%02x, REGF4=%02x, writemode=%x, rop=%02x, count=%d, writemask2=%02x, REGF2=%02x.\n", ht216->ht_regs[0xf3], svga->gdcreg[8], ht216->ht_regs[0xf4], svga->writemode, svga->gdcreg[3] & 0x18, count, writemask2, ht216->ht_regs[0xf2]);
    switch (svga->writemode) {
        case 0:
            if (ht216->ht_regs[0xf3] & 0x01) {
                if ((writemask2 == full_mask) && (svga->gdcreg[8] != 0xff)) {
                    for (i = 0; i < count; i++)
                        svga->vram[addr | i] = (svga->latch.b[i] & bit_mask) | (svga->vram[addr | i] & ~bit_mask);

                    return;
                } else {
                    if ((bit_mask == 0xff) && !(svga->gdcreg[3] & 0x18) && (!svga->gdcreg[1] || svga->set_reset_disabled)) {
                        for (i = 0; i < count; i++) {
                            if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                                if (writemask2 & (0x80 >> i))
                                    svga->vram[addr | i] = fg_data[i];
                            } else {
                                if (writemask2 & (1 << i))
                                    svga->vram[addr | i] = fg_data[i];
                            }
                        }
                        return;
                    } else {
                        for (i = 0; i < count; i++) {
                            if (svga->gdcreg[1] & (1 << i))
                                vall.b[i] = !!(svga->gdcreg[0] & (1 << i)) * 0xff;
                            else
                                vall.b[i] = fg_data[i];
                        }
                    }
                }
            } else {
                if ((svga->gdcreg[8] == 0xff) && !(svga->gdcreg[3] & 0x18) && (!svga->gdcreg[1] || svga->set_reset_disabled)) {
                    for (i = 0; i < count; i++) {
                        if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                            if (writemask2 & (0x80 >> i))
                                svga->vram[addr | i] = fg_data[i];
                        } else {
                            if (writemask2 & (1 << i))
                                svga->vram[addr | i] = fg_data[i];
                        }
                    }
                    return;
                } else {
                    for (i = 0; i < count; i++) {
                        if (svga->gdcreg[1] & (1 << i))
                            vall.b[i] = !!(svga->gdcreg[0] & (1 << i)) * 0xff;
                        else
                            vall.b[i] = fg_data[i];
                    }
                }
            }
            break;
        case 1:
            for (i = 0; i < count; i++) {
                if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                    if (writemask2 & (0x80 >> i))
                        svga->vram[addr | i] = svga->latch.b[i];
                } else {
                    if (writemask2 & (1 << i))
                        svga->vram[addr | i] = svga->latch.b[i];
                }
            }
            return;
        case 2:
            for (i = 0; i < count; i++)
                vall.b[i] = !!(cpu_dat & (1 << i)) * 0xff;

            if (ht216->ht_regs[0xf3] & 0x01) {
                if (!(svga->gdcreg[3] & 0x18) && (!svga->gdcreg[1] || svga->set_reset_disabled)) {
                    for (i = 0; i < count; i++) {
                        if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                            if (writemask2 & (0x80 >> i))
                                svga->vram[addr | i] = (vall.b[i] & bit_mask) | (svga->vram[addr | i] & ~bit_mask);
                        } else {
                            if (writemask2 & (1 << i))
                                svga->vram[addr | i] = (vall.b[i] & bit_mask) | (svga->vram[addr | i] & ~bit_mask);
                        }
                    }
                    return;
                }
            } else {
                if (!(svga->gdcreg[3] & 0x18) && (!svga->gdcreg[1] || svga->set_reset_disabled)) {
                    for (i = 0; i < count; i++) {
                        if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                            if (writemask2 & (0x80 >> i))
                                svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | (svga->latch.b[i] & ~svga->gdcreg[8]);
                        } else {
                            if (writemask2 & (1 << i))
                                svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | (svga->latch.b[i] & ~svga->gdcreg[8]);
                        }
                    }
                    return;
                }
            }
            break;
        case 3:
            if (ht216->ht_regs[0xf3] & 0x01) {
                wm = bit_mask;
                bit_mask &= cpu_dat;
            } else {
                wm = svga->gdcreg[8];
                svga->gdcreg[8] &= cpu_dat;
            }

            for (i = 0; i < count; i++)
                vall.b[i] = !!(svga->gdcreg[0] & (1 << i)) * 0xff;

            reset_wm = 1;
            break;

        default:
            break;
    }

    switch (svga->gdcreg[3] & 0x18) {
        case 0x00: /* Set */
            if (ht216->ht_regs[0xf3] & 0x01) {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] & bit_mask) | (svga->vram[addr | i] & ~bit_mask);
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] & bit_mask) | (svga->vram[addr | i] & ~bit_mask);
                    }
                }
            } else {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | (svga->latch.b[i] & ~svga->gdcreg[8]);
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | (svga->latch.b[i] & ~svga->gdcreg[8]);
                    }
                }
            }
            break;
        case 0x08: /* AND */
            if (ht216->ht_regs[0xf3] & 0x01) {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] | ~bit_mask) & svga->vram[addr | i];
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] | ~bit_mask) & svga->vram[addr | i];
                    }
                }
            } else {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] | ~svga->gdcreg[8]) & svga->latch.b[i];
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] | ~svga->gdcreg[8]) & svga->latch.b[i];
                    }
                }
            }
            break;
        case 0x10: /* OR */
            if (ht216->ht_regs[0xf3] & 0x01) {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] & bit_mask) | svga->vram[addr | i];
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] & bit_mask) | svga->vram[addr | i];
                    }
                }
            } else {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | svga->latch.b[i];
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) | svga->latch.b[i];
                    }
                }
            }
            break;
        case 0x18: /* XOR */
            if (ht216->ht_regs[0xf3] & 0x01) {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] & bit_mask) ^ svga->vram[addr | i];
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] & bit_mask) ^ svga->vram[addr | i];
                    }
                }
            } else {
                for (i = 0; i < count; i++) {
                    if (ht216->ht_regs[0xcd] & HT_REG_CD_P8PCEXP) {
                        if (writemask2 & (0x80 >> i))
                            svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) ^ svga->latch.b[i];
                    } else {
                        if (writemask2 & (1 << i))
                            svga->vram[addr | i] = (vall.b[i] & svga->gdcreg[8]) ^ svga->latch.b[i];
                    }
                }
            }
            break;

        default:
            break;
    }

    if (reset_wm) {
        if (ht216->ht_regs[0xf3] & 0x01)
            bit_mask = wm;
        else
            svga->gdcreg[8] = wm;
    }
}

static void
ht216_dm_extalu_write(ht216_t *ht216, uint32_t addr, uint8_t cpu_dat, uint8_t bit_mask, uint8_t cpu_dat_unexpanded, uint8_t rop_select)
{
    /*Input B = CD.5
      Input A = FE[3:2]
            00 = Set/Reset output mode
                    output = CPU-side ALU input
            01 = Solid fg/bg mode (3C4:FA/FB)
                    Bit mask = 3CF.F5 or CPU byte
            10 = Dithered fg  (3CF:EC-EF)
            11 = RMW (dest data) (set if CD.5 = 1)
      F/B ROP select = FE[5:4]
            00 = CPU byte
            01 = Bit mask (3CF:8)
            1x = (3C4:F5)*/
    svga_t  *svga    = &ht216->svga;
    uint8_t  input_a = 0;
    uint8_t  input_b = 0;
    uint8_t  fg;
    uint8_t  bg;
    uint8_t  output;
    uint32_t remapped_addr = dword_remap(svga, addr);

    if (ht216->ht_regs[0xcd] & HT_REG_CD_RMWMDE) /*RMW*/
        input_b = svga->vram[remapped_addr];
    else
        input_b = ht216->bg_latch[addr & 7];

    switch (ht216->ht_regs[0xfe] & HT_REG_FE_FBMC) {
        case 0x00:
            input_a = cpu_dat;
            break;
        case 0x04:
            if (ht216->ht_regs[0xfe] & HT_REG_FE_FBRC)
                input_a = (cpu_dat_unexpanded & (1 << ((addr & 7) ^ 7))) ? ht216->ht_regs[0xfa] : ht216->ht_regs[0xfb];
            else
                input_a = (ht216->ht_regs[0xf5] & (1 << ((addr & 7) ^ 7))) ? ht216->ht_regs[0xfa] : ht216->ht_regs[0xfb];
            break;
        case 0x08:
            input_a = ht216->fg_latch[addr & 3];
            break;
        case 0x0c:
            input_a = ht216->bg_latch[addr & 7];
            break;

        default:
            break;
    }

    fg                                     = extalu(ht216->ht_regs[0xce] >> 4, input_a, input_b);
    bg                                     = extalu(ht216->ht_regs[0xce] & 0xf, input_a, input_b);
    output                                 = (fg & rop_select) | (bg & ~rop_select);
    svga->vram[addr]                       = (svga->vram[remapped_addr] & ~bit_mask) | (output & bit_mask);
    svga->changedvram[remapped_addr >> 12] = svga->monitor->mon_changeframecount;
}

static void
ht216_write_common(ht216_t *ht216, uint32_t addr, uint8_t val)
{
    /*Input B = CD.5
      Input A = FE[3:2]
            00 = Set/Reset output mode
                 output = CPU-side ALU input
            01 = Solid fg/bg mode (3C4:FA/FB)
                 Bit mask = 3CF.F5 or CPU byte
            10 = Dithered fg  (3CF:EC-EF)
            11 = RMW (dest data) (set if CD.5 = 1)
      F/B ROP select = FE[5:4]
            00 = CPU byte
            01 = Bit mask (3CF:8)
            1x = (3C4:F5)
    */
    const svga_t *svga       = &ht216->svga;
    int           i;
    uint8_t       bit_mask   = 0;
    uint8_t       rop_select = 0;

    cycles -= video_timing_get(&svga->timing)->write_b;

    addr &= svga->vram_mask;

    val = ((val >> (svga->gdcreg[3] & 7)) | (val << (8 - (svga->gdcreg[3] & 7))));

    if (ht216->ht_regs[0xcd] & HT_REG_CD_EXALU) {
        /*Extended ALU*/
        switch (ht216->ht_regs[0xfe] & HT_REG_FE_FBRSL) {
            case 0x00:
                rop_select = val;
                break;
            case 0x10:
                rop_select = svga->gdcreg[8];
                break;
            case 0x20:
            case 0x30:
                rop_select = ht216->ht_regs[0xf5];
                break;

            default:
                break;
        }
        switch (ht216->ht_regs[0xcd] & HT_REG_CD_BMSKSL) {
            case 0x00:
                bit_mask = svga->gdcreg[8];
                break;
            case 0x04:
                bit_mask = val;
                break;
            case 0x08:
            case 0x0c:
                bit_mask = ht216->ht_regs[0xf5];
                break;

            default:
                break;
        }

        if (ht216->ht_regs[0xcd] & HT_REG_CD_FP8PCEXP) { /*1->8 bit expansion*/
            addr = (addr << 3) & 0xfffff;
            for (i = 0; i < 8; i++)
                ht216_dm_extalu_write(ht216, addr + i, (val & (0x80 >> i)) ? 0xff : 0, (bit_mask & (0x80 >> i)) ? 0xff : 0, val, (rop_select & (0x80 >> i)) ? 0xff : 0);
        } else {
            ht216_dm_extalu_write(ht216, addr, val, bit_mask, val, rop_select);
        }
    } else {
        if (ht216->ht_regs[0xcd] & HT_REG_CD_FP8PCEXP) { /*1->8 bit expansion*/
            addr = (addr << 3) & 0xfffff;
            for (i = 0; i < 8; i++)
                ht216_dm_write(ht216, addr + i, (val & (0x80 >> i)) ? 0xff : 0, val);
        } else
            ht216_dm_write(ht216, addr, val, val);
    }
}

static void
ht216_write(uint32_t addr, uint8_t val, void *priv)
{
    ht216_t *ht216     = (ht216_t *) priv;
    svga_t  *svga      = &ht216->svga;
    uint32_t prev_addr = addr;

    xga_write_test(addr, val, svga);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + ht216->write_banks[(addr >> 15) & 1];

    if (svga->crtc[0x17] == 0xeb && !(svga->gdcreg[6] & 0xc) && prev_addr >= 0xb0000)
        addr += 0x10000;
    else if (svga->chain4 && ((ht216->ht_regs[0xfc] & 0x06) == 0x06))
        addr = (addr & 0xfffeffff) | (prev_addr & 0x10000);

    if (!ht216->ht_regs[0xcd] && !ht216->ht_regs[0xfe] && !(ht216->ht_regs[0xf3] & 0x01) && (svga->crtc[0x17] != 0xeb) &&
        !(svga->chain2_write && ht216_seq_oddeven(ht216))) {
        svga_write_linear(addr, val, svga);
    } else
        ht216_write_common(ht216, addr, val);
}

static void
ht216_writew(uint32_t addr, uint16_t val, void *priv)
{
    ht216_t *ht216     = (ht216_t *) priv;
    svga_t  *svga      = &ht216->svga;
    uint32_t prev_addr = addr;

    xga_write_test(addr, val, svga);
    xga_write_test(addr + 1, val >> 8, svga);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + ht216->write_banks[(addr >> 15) & 1];

    if (svga->crtc[0x17] == 0xeb && !(svga->gdcreg[6] & 0xc) && prev_addr >= 0xb0000)
        addr += 0x10000;
    else if (svga->chain4 && ((ht216->ht_regs[0xfc] & 0x06) == 0x06))
        addr = (addr & 0xfffeffff) | (prev_addr & 0x10000);

    if (!ht216->ht_regs[0xcd] && !ht216->ht_regs[0xfe] && !(ht216->ht_regs[0xf3] & 0x01) && (svga->crtc[0x17] != 0xeb) &&
        !(svga->chain2_write && ht216_seq_oddeven(ht216)))
        svga_writew_linear(addr, val, svga);
    else {
        ht216_write_common(ht216, addr, val);
        ht216_write_common(ht216, addr + 1, val >> 8);
    }
}

static void
ht216_writel(uint32_t addr, uint32_t val, void *priv)
{
    ht216_t *ht216     = (ht216_t *) priv;
    svga_t  *svga      = &ht216->svga;
    uint32_t prev_addr = addr;

    xga_write_test(addr, val, svga);
    xga_write_test(addr + 1, val >> 8, svga);
    xga_write_test(addr + 2, val >> 16, svga);
    xga_write_test(addr + 3, val >> 24, svga);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + ht216->write_banks[(addr >> 15) & 1];

    if (svga->crtc[0x17] == 0xeb && !(svga->gdcreg[6] & 0xc) && prev_addr >= 0xb0000)
        addr += 0x10000;
    else if (svga->chain4 && ((ht216->ht_regs[0xfc] & 0x06) == 0x06))
        addr = (addr & 0xfffeffff) | (prev_addr & 0x10000);

    if (!ht216->ht_regs[0xcd] && !ht216->ht_regs[0xfe] && !(ht216->ht_regs[0xf3] & 0x01) && (svga->crtc[0x17] != 0xeb) &&
        !(svga->chain2_write && ht216_seq_oddeven(ht216)))
        svga_writel_linear(addr, val, svga);
    else {
        ht216_write_common(ht216, addr, val);
        ht216_write_common(ht216, addr + 1, val >> 8);
        ht216_write_common(ht216, addr + 2, val >> 16);
        ht216_write_common(ht216, addr + 3, val >> 24);
    }
}

static void
ht216_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t  *svga  = &ht216->svga;

    addr -= ht216->linear_base;
    if (!svga->chain4) /*Bits 16 and 17 of linear address are unused in planar modes*/
        addr = (addr & 0xffff) | ((addr & 0xc0000) >> 2);
    addr += ht216->write_banks[0];

    if (!ht216->ht_regs[0xcd] && !ht216->ht_regs[0xfe])
        svga_write_linear(addr, val, svga);
    else
        ht216_write_common(ht216, addr, val);
}

static void
ht216_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t  *svga  = &ht216->svga;

    addr -= ht216->linear_base;
    if (!svga->chain4) /*Bits 16 and 17 of linear address are unused in planar modes*/
        addr = (addr & 0xffff) | ((addr & 0xc0000) >> 2);
    addr += ht216->write_banks[0];

    if (!ht216->ht_regs[0xcd] && !ht216->ht_regs[0xfe])
        svga_writew_linear(addr, val, svga);
    else {
        ht216_write_common(ht216, addr, val);
        ht216_write_common(ht216, addr + 1, val >> 8);
    }
}

static void
ht216_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t  *svga  = &ht216->svga;

    addr -= ht216->linear_base;
    if (!svga->chain4) /*Bits 16 and 17 of linear address are unused in planar modes*/
        addr = (addr & 0xffff) | ((addr & 0xc0000) >> 2);
    addr += ht216->write_banks[0];

    if (!ht216->ht_regs[0xcd] && !ht216->ht_regs[0xfe])
        svga_writel_linear(addr, val, svga);
    else {
        ht216_write_common(ht216, addr, val);
        ht216_write_common(ht216, addr + 1, val >> 8);
        ht216_write_common(ht216, addr + 2, val >> 16);
        ht216_write_common(ht216, addr + 3, val >> 24);
    }
}

static uint8_t
ht216_read_common(ht216_t *ht216, uint32_t addr)
{
    svga_t  *svga       = &ht216->svga;
    uint32_t latch_addr = 0;
    int      offset;
    int      readplane = svga->readplane;
    uint8_t  or;
    uint8_t  count = 2;
    uint8_t  temp;
    uint8_t  ret;

    if (ht216->ht_regs[0xc8] & HT_REG_C8_MOVSB)
        addr <<= 3;

    addr &= svga->vram_mask;

    cycles -= video_timing_get(&svga->timing)->read_b;

    count = (1 << count);

    if (svga->chain4 && svga->packed_chain4) {
        addr &= svga->decode_mask;
        if (addr >= svga->vram_max)
            return 0xff;
        latch_addr = (addr & svga->vram_mask) & ~7;
        if (ht216->ht_regs[0xcd] & HT_REG_CD_ASTODE)
            latch_addr += (svga->gdcreg[3] & 7);
        for (uint8_t i = 0; i < 8; i++)
            ht216->bg_latch[i] = svga->vram[dword_remap(svga, latch_addr + i)];
        return svga->vram[dword_remap(svga, addr) & svga->vram_mask];
    } else if (svga->chain4) {
        readplane = addr & 3;
        addr      = ((addr & 0xfffc) << 2) | ((addr & 0x30000) >> 14) | (addr & ~0x3ffff);
    } else if (svga->chain2_read && (svga->crtc[0x17] != 0xeb)) {
        readplane = (readplane & 2) | (addr & 1);
        if (ht216_seq_oddeven(ht216))
            addr = ht216_seq_oddeven_addr(addr);
        else
            addr &= ~1;
        addr <<= 2;
    } else
        addr <<= 2;

    addr &= svga->decode_mask;

    if (addr >= svga->vram_max)
        return 0xff;

    addr &= svga->vram_mask;

    latch_addr = addr & ~7;
    if (ht216->ht_regs[0xcd] & HT_REG_CD_ASTODE) {
        offset = addr & 7;
        for (uint8_t i = 0; i < 8; i++)
            ht216->bg_latch[i] = svga->vram[latch_addr | ((offset + i) & 7)];
    } else {
        for (uint8_t i = 0; i < 8; i++)
            ht216->bg_latch[i] = svga->vram[latch_addr | i];
    }

    or = addr & 4;
    for (uint8_t i = 0; i < 4; i++)
        svga->latch.b[i] = ht216->bg_latch[i | or ];

    if (svga->readmode) {
        temp = 0xff;

        for (uint8_t pixel = 0; pixel < 8; pixel++) {
            for (uint8_t plane = 0; plane < (uint8_t)(1 << count); plane++) {
                if (svga->colournocare & (1 << plane)) {
                    /* If we care about a plane, and the pixel has a mismatch on it, clear its bit. */
                    if (((svga->latch.b[plane] >> pixel) & 1) != ((svga->colourcompare >> plane) & 1))
                        temp &= ~(1 << pixel);
                }
            }
        }

        ret = temp;
    } else
        ret = svga->vram[addr | readplane];

    return ret;
}

static uint8_t
ht216_read(uint32_t addr, void *priv)
{
    ht216_t      *ht216     = (ht216_t *) priv;
    svga_t       *svga      = &ht216->svga;
    uint32_t      prev_addr = addr;

    (void) xga_read_test(addr, svga);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + ht216->read_banks[(addr >> 15) & 1];

    if (svga->crtc[0x17] == 0xeb && !(svga->gdcreg[6] & 0xc) && prev_addr >= 0xb0000)
        addr += 0x10000;
    else if (svga->chain4 && ((ht216->ht_regs[0xfc] & 0x06) == 0x06))
        addr = (addr & 0xfffeffff) | (prev_addr & 0x10000);

    return ht216_read_common(ht216, addr);
}

static uint8_t
ht216_read_linear(uint32_t addr, void *priv)
{
    ht216_t      *ht216 = (ht216_t *) priv;
    const svga_t *svga  = &ht216->svga;

    addr -= ht216->linear_base;
    if (!svga->chain4) /*Bits 16 and 17 of linear address are unused in planar modes*/
        addr = (addr & 0xffff) | ((addr & 0xc0000) >> 2);
    addr += ht216->read_banks[0];

    return ht216_read_common(ht216, addr);
}

/* ---------------------------------------------------------------------------
   The same chips on the new VGA core (vid_vga_core.c), from Headland's HT209
   and HT216-32 data sheets and Video Seven's V7VGA Technical Reference
   Manual. The HT216s add the drawing registers C8h-CFh and colours of 8 bits
   in FAh/FBh; the V7VGA and HT209 have masked writes (F3h/F4h).
   ------------------------------------------------------------------------- */

#define HT_IS216(ht) ((ht)->id >= 0x7761)

/* What the CPU's drawing registers change: 0, and the core writes by itself. */
static int
ht216_core_assist(const ht216_t *ht216)
{
    const uint8_t *r = ht216->ht_regs;

    if (HT_IS216(ht216))
        return r[0xcd] || (r[0xfe] & HT_REG_FE_FBMC);
    return (r[0xfe] & HT_REG_FE_FBMC) || (r[0xf3] & 0x01);
}

/* Clock select: Misc Output bits 2-3 (A4h bits 2-3 are the same two) and A4h
   bit 4, on the HT216 bit 5 too, or the outputs F8h holds itself. */
static double
ht216_core_clock(svga_t *svga, int sel)
{
    ht216_t       *ht216  = (ht216_t *) svga->priv;
    const uint8_t *r      = ht216->ht_regs;
    int            ext256 = (svga->gdcreg[5] & 0x40) && (r[0xfc] & HT_REG_FC_ECOLRE);

    if (HT_IS216(ht216)) {
        sel |= (r[0xa4] & 0x30) >> 2;
        if (r[0xf8] & 0x04)
            sel = r[0xf8] >> 4;
        return svga->getclock(sel, svga->clock_gen);
    }

    sel |= (r[0xa4] & 0x10) >> 2;
    if (ht216->emu) /* the CGA's 800 dots a line, the Hercules card's 888 or 900 */
        return (svga->miscout & 0x01) ? 25175000.0 : 28322000.0;
    if (ht216->mca) {
        /* The Radius card: its BIOS has A4h bit 4 the other way round. */
        static const double radius_clocks[8] = {
            25175000.0, 28322000.0, 61440000.0, 50350000.0, 50350000.0, 65000000.0, 37575000.0, 40000000.0
        };

        sel ^= 4;
        if (!sel && ext256 && (r[0xe0] & 0x01))
            return 47500000.0;
        return radius_clocks[sel];
    }
    if ((r[0xf8] & 0x06) == 0x06)
        sel = (r[0xf8] >> 5) & 0x03;
    if (sel == 1) {
        if ((ht216->id == 0x7140) && (ext256 || (r[0xe0] & 0x01)))
            return 48540000.0; /* the VGA 1024i's DOC-70 */
        if ((ht216->id >= 0x7140) && !(r[0xf8] & 0x01))
            return 65000000.0;
    }
    if (ht216->id <= 0x7140) {
        /* The Video 7 boards' own generator, as VGADOC measured it: it gives
           every mode of the 1024i's BIOSes a standard rate (the CH9201 has the
           later HT216 pattern). The GC205's 2 and 4 are inferred from its
           BIOS's modes: 1024x768 interlaced with the 8514/A's timing, and
           640x400 and 640x480 in 256 colours with the VGA's. */
        static const double v7_clocks[8] = {
            25175000.0, 28322000.0, 30000000.0, 32514000.0, 34000000.0, 36000000.0, 38000000.0, 40000000.0
        };

        if ((ht216->id == 0x7070) && ((sel & 7) == 2))
            return 44900000.0;
        if ((ht216->id == 0x7070) && ((sel & 7) == 4))
            return 50350000.0;
        return v7_clocks[sel & 7];
    }
    return svga->getclock(sel, svga->clock_gen);
}

static void ht216_emu_line(svga_t *svga);

static void
ht216_core_timing(svga_t *svga)
{
    ht216_t       *ht216 = (ht216_t *) svga->priv;
    vgacore_t     *c     = (vgacore_t *) svga->vgacore;
    const uint8_t *r     = ht216->ht_regs;
    ibm8514_t     *dev   = (ibm8514_t *) svga->dev8514;
    mach_t        *mach  = (mach_t *) svga->ext8514;
    int            gfx   = svga->gdcreg[6] & 0x01;
    int            c256  = gfx && (svga->gdcreg[5] & 0x40);
    int            wide  = 0;
    uint32_t       bank  = (uint32_t) (r[0xf6] & 0x30) << 12;

    /* The ninth bits of the horizontal counts. */
    if (r[0xe0] & 0x20) {
        c->htotal += (r[0xca] & 0x01) << 8;
        c->hdispend += (r[0xca] & 0x02) << 7;
        c->hblank_start |= (r[0xca] & 0x04) << 6;
        c->hsync_start |= (r[0xca] & 0x08) << 5;
    }
    if (r[0xfc] & 0x40)
        c->skew++;
    if (HT_IS216(ht216) && (r[0xe2] & 0x80) && ((r[0xe2] & 0x0f) >= 6))
        c->dots = ((r[0xe2] & 0x0f) > 9) ? 9 : (r[0xe2] & 0x0f);

    /* The address counter: 16 bits within the 256 KB bank of F6h bits 4-5, or
       18 (bit 6). The line compare goes back to bank 0 or that bank: bit 7
       says which, 1 being bank 0 on the HT209 and the other way on the HT216. */
    c->ext.mem_org  = VGACORE_ORG_V7;
    c->ext.org_v7   = ((r[0xfc] & 0x04) ? VGACORE_V7_EXT256 : 0) | ((r[0xfc] & 0x20) ? VGACORE_V7_SEQ4 : 0) |
                      ((r[0xfc] & 0x10) ? VGACORE_V7_SEQ2 : 0) | ((r[0xe0] & 0x08) ? VGACORE_V7_LIN128 : 0);
    c->ext.ma_mask  = 0x3ffff;
    c->ext.ma_wrap  = !(r[0xf6] & 0x40);
    c->ext.start_hi = c->ext.cursor_hi = c->ext.font_hi = bank;
    c->ext.split_hi = (!(r[0xf6] & 0x80) != HT_IS216(ht216)) ? bank : 0;

    if (ht216->emu) {
        int color = svga->miscout & 0x01;

        /* CGA: 8 dots, twice as long in 40 columns. Hercules graphics: 8; its text 9. */
        c->dot_div = (color && !(ht216->emu_mode & 0x01)) ? 2 : 1;
        c->dots    = (color || ((ht216->emu_mode & 0x02) && (ht216->emu_cfg & 0x01))) ? 8 : 9;
    }

    c->ext.card_write = ht216_core_assist(ht216);
    c->ext.cur_steady = r[0xa5] & 0x01;
    c->ext.cur_xor    = r[0xa5] & 0x08;
    if (r[0xfc] & 0x01) {
        c->ext.xattr  = ((ht216->id == 0x7152) || (ht216->id == 0x7070)) ? 2 : 1;
        c->ext.ol_row = r[0xeb] & 0x1f;
    }
    /* The GC205 has no E0h. Its BIOS sets F8h bit 3 for its 1024x768 modes alone,
       with 384 lines a field: taken as its interlace bit (no document has it). */
    c->ext.ilace = (ht216->id == 0x7070) ? !!(r[0xf8] & 0x08) : (r[0xe0] & 0x01);

    /* 256 colours at a dot a pixel, with the shift and attribute registers as
       for 16: the HT216 has a bit for it; the BIOS of the VRAM II (HT209) sets
       only FCh bit 2, and its counter counts in word mode then. */
    if (gfx && HT_IS216(ht216))
        wide = r[0xc8] & HT_REG_C8_E256;
    else if (gfx && !c256)
        wide = r[0xfc] & HT_REG_FC_ECOLRE;

    if (c256 || wide) {
        c->ext.pix8 = !!wide;
        if (wide && !(svga->crtc[0x17] & 0x40) && !(svga->crtc[0x14] & 0x40))
            c->ext.org_v7 |= VGACORE_V7_WORD8;
        if (svga->bpp > 8) {
            int n = (c->ext.pix8 ? 2 : 4) * c->dot_div; /* dots a pixel of two bytes lasts */

            c->ext.hicolor  = svga->bpp;
            c->ext.dot_skip = ((svga->crtc[0x09] & 0x9f) && !disable_doubling) ? (n >> 1) : n;
        } else if (!c->ext.pix8 && (r[0xfc] & 0x24) && (c->hdispend > 100))
            c->ext.half_dots = 1; /* 640 pixels and up, two fast dots each */
    }

    if (!gfx && ibm8514_active && (dev != NULL) && (mach != NULL)) {
        if (!(dev->accel.advfunc_cntl & 0x01) && !(mach->accel.clock_sel & 0x01)) /*FIXME: Possibly a BIOS bug within the V7 chips when it's used with a 8514/A card?*/
            dev->on &= ~0x01;
    }
}

/* What goes on top of an address in the window: the 4 KB start, the two page
   bits (offset bits 16-17) and the 256 KB bank (18-19). E8h and E9h hold all
   of them in one register each, F6h, F9h and Misc Output bit 5 the same one
   by one: whichever was written last counts. */
static uint32_t
ht216_core_bank(svga_t *svga, uint32_t a, int write)
{
    const ht216_t *ht216 = (ht216_t *) svga->priv;
    const uint8_t *r     = ht216->ht_regs;
    uint8_t        gr6   = svga->gdcreg[6];
    int            c4    = svga->seqregs[4] & 0x08;
    int            x128  = c4 && ((r[0xfc] & 0x06) == 0x06);
    uint32_t       ret;

    if (ht216->emu)
        return 0; /* those cards have no banks: the first 64 KB, in odd/even order */
    if (gr6 & 0x08)
        a &= 0x7fff;
    if (ht216->bank_split) {
        int hi = (r[0xe0] & HT_REG_E0_SBAE) && (a & 0x8000);

        ret = (uint32_t) r[hi ? 0xe9 : 0xe8] << 12;
        if (!c4 && (gr6 & 0x02))
            ret = (ret & 0xcf000) | (((gr6 & 0x0c) && !(ret & 0x20000)) ? 0x10000 : 0); /* odd/even: the page bit, inverted, takes A0's place */
        else if (x128)
            ret &= ~0x10000;
        return ret - (hi ? 0x8000 : 0);
    }

    ret = (uint32_t) ((write ? r[0xf6] : (r[0xf6] >> 2)) & 0x03) << 18;
    if (c4) {
        if (svga->miscout & HT_MISC_PAGE_SEL)
            ret |= 0x20000;
        if (!x128)
            ret |= (uint32_t) (r[0xf9] & HT_REG_F9_XPSEL) << 16;
    } else if ((gr6 & 0x02) && (gr6 & 0x0c) && !(svga->miscout & HT_MISC_PAGE_SEL))
        ret |= 0x10000;
    return ret;
}

/* A CPU write with the drawing registers on (vgacore_t.mem_write). In "fat
   pixel" mode (CDh bit 1) it is one of the eight pixels of 8 bits the byte
   stands for, and every bit of the byte's data, masks and selects a pixel's
   worth. */
static void
ht216_core_data(svga_t *svga, uint32_t off, uint32_t poff, uint8_t planes, uint8_t val)
{
    ht216_t       *ht216 = (ht216_t *) svga->priv;
    const uint8_t *r     = ht216->ht_regs;
    const uint8_t *gr    = svga->gdcreg;
    int            h216  = HT_IS216(ht216);
    int            cd    = h216 ? r[0xcd] : 0;
    int            fe    = r[0xfe];
    int            c4    = svga->seqregs[4] & 0x08;
    int            wm    = gr[5] & 3;
    uint8_t        bit   = 0x80 >> (off & 7);
    uint8_t        rot   = (val >> (gr[3] & 7)) | (val << (8 - (gr[3] & 7)));
    uint8_t        sel   = (fe & HT_REG_FE_FBRC) ? rot : r[0xf5];
    uint8_t        data  = rot;
    uint8_t        mask  = gr[8];
    uint8_t        rop   = (fe & 0x20) ? r[0xf5] : ((fe & 0x10) ? gr[8] : rot);
    uint8_t        wmask = 0xff;
    uint8_t       *v     = &svga->vram[poff << 2];
    const uint8_t *latch = svga->latch.b;

    if (cd & HT_REG_CD_EXALU) {
        if (cd & 0x08)
            mask = r[0xf5];
        else if (cd & 0x04)
            mask = rot;
    }
    if (cd & HT_REG_CD_FP8PCEXP) {
        data = (data & bit) ? 0xff : 0;
        mask = (mask & bit) ? 0xff : 0;
        rop  = (rop & bit) ? 0xff : 0;
    }
    /* The 64-bit latch: the half of the address written. */
    if (c4 ? cd : (cd & 0x11))
        latch = &ht216->bg_latch[c4 ? (off & 4) : ((poff & 1) << 2)];
    if (!h216 && (r[0xf3] & 0x01))
        wmask = (r[0xf3] & 0x02) ? rot : r[0xf4];
    if (wm == 3)
        mask &= data;

    for (int p = 0; p < 4; p++) {
        uint8_t m = v[p];
        uint8_t b = (cd & HT_REG_CD_RMWMDE) ? m : latch[p];
        uint8_t a;
        uint8_t d;

        if (!(planes & (1 << p)))
            continue;
        switch (fe & HT_REG_FE_FBMC) {
            case 0x00: /* the set/reset logic */
                if (wm == 2)
                    a = (val & (1 << p)) ? 0xff : 0;
                else if ((wm == 3) || (gr[1] & (1 << p)))
                    a = (gr[0] & (1 << p)) ? 0xff : 0;
                else
                    a = data;
                break;
            case 0x04: /* the two colours, chosen by a bit of the pattern or of the CPU's byte */
                if (c4 && h216)
                    a = (sel & bit) ? r[0xfa] : r[0xfb];
                else
                    a = ((r[0xfa] & (1 << p)) ? sel : 0) | ((r[0xfb] & (1 << p)) ? (uint8_t) ~sel : 0);
                break;
            case 0x08: /* the foreground latches */
                a = ht216->fg_latch[p];
                break;
            default:
                a = latch[p];
                break;
        }
        if (cd & HT_REG_CD_EXALU) {
            d = (extalu(r[0xce] >> 4, a, b) & rop) | (extalu(r[0xce] & 0x0f, a, b) & ~rop);
            d = (d & mask) | (m & ~mask);
        } else if (wm == 1)
            d = latch[p];
        else {
            switch (gr[3] & 0x18) {
                default:
                    break;
                case 0x08:
                    a &= b;
                    break;
                case 0x10:
                    a |= b;
                    break;
                case 0x18:
                    a ^= b;
                    break;
            }
            d = (a & mask) | (b & ~mask);
        }
        v[p] = (d & wmask) | (m & ~wmask);
    }
}

/* Every read loads the 64-bit latch: both addresses of the pair. */
static void
ht216_core_latch(svga_t *svga, uint32_t poff)
{
    ht216_t *ht216 = (ht216_t *) svga->priv;

    memcpy(ht216->bg_latch, &svga->vram[(poff & ~1) << 2], 8);
}

/* With fat pixels a byte of the window is eight pixels: so are the addresses. */
static void
ht216_core_write_off(ht216_t *ht216, uint32_t off, uint8_t val)
{
    svga_t *svga = &ht216->svga;

    if (HT_IS216(ht216) && (ht216->ht_regs[0xcd] & HT_REG_CD_FP8PCEXP)) {
        off = (off << 3) & 0xfffff;
        for (int i = 0; i < 8; i++)
            vgacore_write_at(svga, off + i, val);
    } else
        vgacore_write_at(svga, off, val);
}

static uint8_t
ht216_core_read_off(ht216_t *ht216, uint32_t off)
{
    svga_t *svga = &ht216->svga;
    uint8_t ret;

    if (!HT_IS216(ht216))
        return vgacore_read_at(svga, off);

    if (ht216->ht_regs[0xc8] & HT_REG_C8_MOVSB)
        off = (off << 3) & 0xfffff;
    ret = vgacore_read_at(svga, off);
    /* Source alignment: the eight pixels from the rotate count on, in the order
       the destination takes them. */
    if ((ht216->ht_regs[0xcd] & HT_REG_CD_ASTODE) && (svga->seqregs[4] & 0x08)) {
        uint32_t from = (off & ~7) + (svga->gdcreg[3] & 7);

        for (int i = 0; i < 8; i++)
            ht216->bg_latch[i] = svga->vram[vgacore_chain4_addr(svga, from + i)];
    }
    return ret;
}

static void
ht216_core_write(uint32_t addr, uint8_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t  *svga  = &ht216->svga;
    int32_t  off;

    if (ht216->emu && (addr >= 0xb8000) && ht216_emu_64k(ht216)) {
        uint32_t a = ((addr & 0xfffe) << 2) | (addr & 1); /* the Hercules card's page 1 */

        cycles -= video_timing_get(&svga->timing)->write_b;
        vgacore_mark(svga, a);
        svga->vram[a & svga->vram_mask] = val;
        return;
    }
    if (!HT_IS216(ht216) || !(ht216->ht_regs[0xcd] & HT_REG_CD_FP8PCEXP)) {
        vgacore_write(addr, val, svga);
        return;
    }
    cycles -= video_timing_get(&svga->timing)->write_b;
    off = vgacore_cpu_offset(svga, addr, 1);
    if (off >= 0)
        ht216_core_write_off(ht216, (uint32_t) off, val);
}

static void
ht216_core_writew(uint32_t addr, uint16_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    if (!ht216->emu && (!HT_IS216(ht216) || !(ht216->ht_regs[0xcd] & HT_REG_CD_FP8PCEXP)))
        vgacore_writew(addr, val, &ht216->svga);
    else {
        ht216_core_write(addr, val & 0xff, priv);
        ht216_core_write(addr + 1, val >> 8, priv);
    }
}

static uint8_t
ht216_core_read(uint32_t addr, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;
    svga_t  *svga  = &ht216->svga;
    int32_t  off;

    cycles -= video_timing_get(&svga->timing)->read_b;
    if (ht216->emu && (addr >= 0xb8000) && ht216_emu_64k(ht216))
        return svga->vram[(((addr & 0xfffe) << 2) | (addr & 1)) & svga->vram_mask];
    off = vgacore_cpu_offset(svga, addr, 0);
    return (off < 0) ? 0xff : ht216_core_read_off(ht216, (uint32_t) off);
}

static uint16_t
ht216_core_readw(uint32_t addr, void *priv)
{
    uint16_t ret = ht216_core_read(addr, priv);

    return ret | (ht216_core_read(addr + 1, priv) << 8);
}

/* The 1 MB linear aperture (C8h bit 6): no banks. */
static void
ht216_core_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    cycles -= video_timing_get(&ht216->svga.timing)->write_b;
    ht216_core_write_off(ht216, addr - ht216->linear_base, val);
}

static void
ht216_core_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    cycles -= video_timing_get(&ht216->svga.timing)->write_w;
    addr -= ht216->linear_base;
    if (HT_IS216(ht216) && (ht216->ht_regs[0xcd] & HT_REG_CD_FP8PCEXP)) {
        ht216_core_write_off(ht216, addr, val & 0xff);
        ht216_core_write_off(ht216, addr + 1, val >> 8);
    } else
        vgacore_writew_at(&ht216->svga, addr, val);
}

static uint8_t
ht216_core_read_linear(uint32_t addr, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    cycles -= video_timing_get(&ht216->svga.timing)->read_b;
    return ht216_core_read_off(ht216, addr - ht216->linear_base);
}

/* The hardware pointer (vgacore_t.pointer): 32x32 dots, an AND and an XOR
   mask of 32 plane addresses each, plane 0 bit 7 leftmost. It acts on the
   8 bits a dot sends to the DAC: 00h, FFh, the screen's or their inverse. */
static int
ht216_core_pointer(svga_t *svga, int line, int draw)
{
    ht216_t       *ht216 = (ht216_t *) svga->priv;
    vgacore_t     *c     = (vgacore_t *) svga->vgacore;
    const uint8_t *r     = ht216->ht_regs;
    int            row   = (line >> (c->dscan ? 1 : 0)) - ht216->ptr_y;
    const uint8_t *and_mask;
    const uint8_t *xor_mask;
    uint32_t       a;

    if (!draw) {
        c->keep_idx = (r[0xa5] & 0x80) && (row >= 0) && (row < 32);
        return c->keep_idx;
    }

    a        = (((uint32_t) (r[0xff] & 0x60) << 11) | 0xc000 | ((uint32_t) r[0x94] << 6) | (uint32_t) row) << 2;
    and_mask = &svga->vram[a & svga->vram_mask];
    xor_mask = &svga->vram[(a | 0x80) & svga->vram_mask];
    for (int i = 0; i < 32; i++) {
        int       x    = ht216->ptr_x + i;
        uint32_t *cell = vgacore_char_cell(svga, x / c->dots);
        int       keep = and_mask[i >> 3] & (0x80 >> (i & 7));
        int       inv  = xor_mask[i >> 3] & (0x80 >> (i & 7));

        if ((cell == NULL) || (keep && !inv))
            continue;
        cell += (x % c->dots) * c->dot_div;
        for (int j = 0; j < c->dot_div; j++) {
            if (c->ext.hicolor)
                cell[j] = keep ? (cell[j] ^ 0xffffff) : (inv ? 0xffffff : 0);
            else
                cell[j] = vgacore_idx_rgb(svga, keep ? (c->line_idx[&cell[j] - c->line_buf] ^ 0xff) : (inv ? 0xff : 0));
        }
    }
    return 1;
}

/* The CGA and Hercules emulation in the chip, which V7VGA.EXE turns on (FEh bits
   7 and 6, "Emulation Enable" and "Internal Emulation"; HT209 data sheet). The
   BIOS then loads the 6845's own values, and software programs the CRTC, 3D8h
   and 3D9h (3B8h and 3BFh) as on those cards, while the monitor goes on getting
   a VGA picture. No document says how, so this is taken from what the two
   programs do:
   - ECh, EEh and EFh hold the VGA values for CR00, CR04 and CR05 and F5h the one
     for CR12: 2Dh 2Bh A0h 8Fh for the CGA (40 columns; 80 are twice that, less
     what the counts hold back), 6Ah 5Fh 8Ah 5Bh for the Hercules card's 90
     characters of 8 dots by 348 lines. Its text has the VGA's own timing.
   - The memory stays in odd/even order, as the BIOS sets it for text.
   - Every CGA line is shown twice. */
#define HT_EMU_COLOR(svga) ((svga)->miscout & 0x01)

/* A Hercules program is in graphics: 3BFh bit 0 allows it. */
static int
ht216_emu_gfx(const ht216_t *ht216)
{
    return (ht216->emu_mode & 0x02) && (HT_EMU_COLOR(&ht216->svga) || (ht216->emu_cfg & 0x01));
}

/* The 64 KB at B0000h (E0h bit 1); the second half is page 1, which 3BFh bit 1 allows. */
static int
ht216_emu_64k(const ht216_t *ht216)
{
    return ht216->emu && !HT_EMU_COLOR(&ht216->svga) && (ht216->ht_regs[0xe0] & 0x02);
}

static void
ht216_emu_map(ht216_t *ht216)
{
    svga_t *svga = &ht216->svga;

    if (!svga->vga_enabled || !ht216_emu_64k(ht216))
        return;
    mem_mapping_set_addr(&svga->mapping, 0xb0000, (ht216->emu_cfg & 0x02) ? 0x10000 : 0x8000);
}

/* A line of graphics, or of nothing at all. */
static void
ht216_emu_line(svga_t *svga)
{
    const ht216_t   *ht216 = (ht216_t *) svga->priv;
    const vgacore_t *c     = (vgacore_t *) svga->vgacore;
    const uint8_t   *e     = ht216->emu_crtc;
    int              color = HT_EMU_COLOR(svga);
    int              line  = c->vc >> (c->dscan ? 1 : 0);
    int              rows  = (e[9] & 0x1f) + 1;
    int              on    = ht216->emu_mode & 0x08;
    uint32_t         ma    = c->start_latch + (uint32_t) (line / rows) * e[1];
    uint32_t         bank  = (uint32_t) ((line % rows) & (color ? 1 : 3)) << 13;
    uint32_t         pal[4];
    int              wide  = !color || (ht216->emu_mode & 0x10); /* a bit a dot */

    if (!c->line_active)
        return;
    if (!color) {
        if ((ht216->emu_mode & 0x80) && (ht216->emu_cfg & 0x02))
            bank |= 0x8000;
        pal[0] = vgacore_idx_rgb(svga, svga->attrregs[0] & 0x3f);
        pal[1] = vgacore_idx_rgb(svga, svga->attrregs[7] & 0x3f);
    } else {
        int col[4] = { ht216->emu_color & 0x0f, 2, 4, 6 };

        if (wide) {
            col[1] = col[0];
            col[0] = 0;
        } else {
            if (ht216->emu_mode & 0x04) { /* the composite colour burst off: cyan, red, white */
                col[1] = 3;
                col[3] = 7;
            } else if (ht216->emu_color & 0x20) {
                for (int i = 1; i < 4; i++)
                    col[i]++;
            }
            if (ht216->emu_color & 0x10) {
                for (int i = 1; i < 4; i++)
                    col[i] |= 8;
            }
        }
        for (int i = 0; i < 4; i++)
            pal[i] = vgacore_idx_rgb(svga, svga->attrregs[col[i]] & 0x3f);
    }
    if (!on)
        pal[0] = vgacore_idx_rgb(svga, svga->attrregs[color ? (ht216->emu_color & 0x0f) : 0] & 0x3f);

    for (int k = 0; k < c->hdispend; k++) {
        uint32_t *o   = vgacore_char_cell(svga, k);
        int       dpc = c->dots * c->dot_div;
        /* Two bytes a 6845 character: 16 dots. */
        uint32_t  a   = (((ma + (uint32_t) (k * dpc) / 16) << 1) & 0x1fff) | bank;
        uint32_t  v   = ((uint32_t) svga->vram[((a & 0xfffe) << 2) & svga->vram_mask] << 8) | svga->vram[(((a & 0xfffe) << 2) | 1) & svga->vram_mask];

        if (o == NULL)
            continue;
        if (!on) {
            for (int i = 0; i < dpc; i++)
                o[i] = pal[0];
            continue;
        }
        if ((k * dpc) & 8)
            v <<= 8;
        for (int i = 0; i < dpc; i++)
            o[i] = pal[wide ? ((v >> (15 - i)) & 1) : ((v >> (14 - (i & ~1))) & 3)];
    }
}

/* The VGA's registers for what the 6845 and the mode registers say. */
static void
ht216_emu_update(ht216_t *ht216)
{
    svga_t        *svga  = &ht216->svga;
    vgacore_t     *c     = (vgacore_t *) svga->vgacore;
    const uint8_t *e     = ht216->emu_crtc;
    const uint8_t *r     = ht216->ht_regs;
    uint8_t       *cr    = svga->crtc;
    int            color = HT_EMU_COLOR(svga);
    int            gfx   = ht216_emu_gfx(ht216);
    int            rows  = (e[9] & 0x1f) + 1;
    int            lines = (e[6] & 0x7f) * rows;
    int            chars = e[1];

    if (!ht216->emu)
        return;
    vgacore_catch_up(svga);
    cr[0x09] = (rows - 1) | 0x40;
    if (color) {
        int wide = ht216->emu_mode & 0x01; /* 80 columns */

        cr[0x00] = wide ? ((r[0xec] << 1) + 5) : r[0xec];
        cr[0x02] = wide ? 0x50 : 0x28;
        cr[0x03] = wide ? 0x82 : 0x90;
        cr[0x04] = wide ? ((r[0xee] << 1) - 2) : r[0xee];
        cr[0x05] = (r[0xef] & 0x1f) | 0x80;
        cr[0x10] = 0x9c;
        cr[0x11] = 0x2e;
        cr[0x15] = 0x96;
        cr[0x16] = 0xb9;
        cr[0x09] |= 0x80;
        lines <<= 1;
        if (lines > (r[0xf5] + 0x101))
            lines = r[0xf5] + 0x101;
        if (chars > (wide ? 80 : 40))
            chars = wide ? 80 : 40;
    } else {
        cr[0x10] = 0x83;
        cr[0x11] = 0x25;
        cr[0x15] = 0x63;
        cr[0x16] = 0xba;
        if (gfx) {
            chars <<= 1;
            cr[0x00] = r[0xec];
            cr[0x02] = 0x5a;
            cr[0x03] = 0x8d;
            cr[0x04] = r[0xee];
            cr[0x05] = r[0xef];
            if (lines > (r[0xf5] + 0x101))
                lines = r[0xf5] + 0x101;
            if (chars > 90)
                chars = 90;
        } else {
            cr[0x00] = 0x5f;
            cr[0x02] = 0x50;
            cr[0x03] = 0x82;
            cr[0x04] = 0x55;
            cr[0x05] = 0x81;
            if (lines > 350)
                lines = 350;
            if (chars > 80)
                chars = 80;
        }
    }
    if (lines < 1)
        lines = 1;
    if (chars < 1)
        chars = 1;
    lines--;
    cr[0x01] = chars - 1;
    cr[0x06] = 0xbf;
    cr[0x07] = 0x1d | ((lines >> 7) & 0x02);
    cr[0x08] = 0x00;
    cr[0x12] = lines & 0xff;
    cr[0x13] = e[1] >> 1;
    cr[0x14] = 0x1f;
    cr[0x17] = 0xa3;
    cr[0x18] = 0xff;

    /* The colour select register's low bits are the text border; the blink bit. */
    svga->attrregs[0x11] = color ? (svga->attrregs[(ht216->emu_mode & 0x12) ? 0 : (ht216->emu_color & 0x0f)] & 0x3f) : 0;
    svga->attrregs[0x10] = (svga->attrregs[0x10] & ~0x08) | ((ht216->emu_mode & 0x20) ? 0x08 : 0x00);

    c->line_render = (gfx || !(ht216->emu_mode & 0x08)) ? ht216_emu_line : NULL;
    vgacore_invalidate(svga);
    svga_recalctimings(svga);
    ht216_emu_map(ht216);
}

/* FEh, E0h or Misc Output has changed. */
static void
ht216_emu_check(ht216_t *ht216)
{
    svga_t    *svga = &ht216->svga;
    vgacore_t *c    = (vgacore_t *) svga->vgacore;
    int        on   = ((ht216->id == 0x7140) || (ht216->id == 0x7152)) && ((ht216->ht_regs[0xfe] & 0xc0) == 0xc0);

    if (on != ht216->emu) {
        vgacore_catch_up(svga);
        if (on) {
            /* The picture stays until the mode set that follows: as that card's text. */
            static const uint8_t text[2][18] = {
                { 0x61, 0x50, 0x52, 0x0f, 0x19, 0x06, 0x19, 0x19, 0x02, 0x0d, 0x0b, 0x0c },
                { 0x71, 0x50, 0x5a, 0x0a, 0x1f, 0x06, 0x19, 0x1c, 0x02, 0x07, 0x06, 0x07 }
            };

            memcpy(ht216->emu_save, svga->crtc, sizeof(ht216->emu_save));
            ht216->emu_ar10 = svga->attrregs[0x10];
            ht216->emu_ar11 = svga->attrregs[0x11];
            memcpy(ht216->emu_crtc, text[HT_EMU_COLOR(svga)], sizeof(ht216->emu_crtc));
            memcpy(&ht216->emu_crtc[0x0c], &svga->crtc[0x0c], 4);
            ht216->emu_mode  = 0x29;
            ht216->emu_color = 0x30;
            ht216->emu_cfg   = 0x00;
        } else {
            memcpy(svga->crtc, ht216->emu_save, 0x0a);
            memcpy(&svga->crtc[0x10], &ht216->emu_save[0x10], 9);
            svga->attrregs[0x10] = ht216->emu_ar10;
            svga->attrregs[0x11] = ht216->emu_ar11;
            c->line_render       = NULL;
        }
        ht216->emu = on;
        vgacore_invalidate(svga);
        svga_recalctimings(svga);
        if (!on && svga->vga_enabled) {
            /* The window goes back to where GR06 has it. */
            static const uint32_t win[4][2] = { { 0xa0000, 0x20000 }, { 0xa0000, 0x10000 }, { 0xb0000, 0x8000 }, { 0xb8000, 0x8000 } };
            const uint32_t       *w         = win[(svga->gdcreg[6] >> 2) & 3];

            mem_mapping_set_addr(&svga->mapping, w[0], w[1]);
            ht216_remap(ht216);
        }
    }
    ht216_emu_update(ht216);
}

/* A write to 3B0h-3DFh with the emulation on; 1 when it is done with. */
static int
ht216_emu_out(ht216_t *ht216, uint16_t addr, uint8_t val)
{
    svga_t *svga = &ht216->svga;
    uint8_t idx  = svga->crtcreg;

    if (((addr & 0x3f0) == 0x3b0) ? HT_EMU_COLOR(svga) : (((addr & 0x3f0) == 0x3d0) && !HT_EMU_COLOR(svga)))
        return 1;

    switch (addr) {
        case 0x3b5:
        case 0x3d5:
            if (idx > 0x11)
                return 1;
            ht216->emu_crtc[idx] = val;
            switch (idx) {
                case 0x0a: /* the cursor: bits 5-6 01 hide it, 10 and 11 blink it */
                    vgacore_out(addr, (val & 0x1f) | (((val & 0x60) == 0x20) ? 0x20 : 0x00), svga);
                    break;
                case 0x0b:
                    vgacore_out(addr, val & 0x1f, svga);
                    break;
                case 0x0c:
                case 0x0e:
                    vgacore_out(addr, val & 0x3f, svga);
                    break;
                case 0x0d:
                case 0x0f:
                    vgacore_out(addr, val, svga);
                    break;
                case 0x01:
                case 0x06:
                case 0x09:
                    ht216_emu_update(ht216);
                    break;
                default: /* the CRT's own timing: the monitor's is fixed */
                    break;
            }
            return 1;
        case 0x3b8:
        case 0x3d8:
            if (ht216->emu_mode != val) {
                vgacore_catch_up(svga);
                ht216->emu_mode = val;
                ht216_emu_update(ht216);
            }
            return 1;
        case 0x3d9:
            if (ht216->emu_color != val) {
                vgacore_catch_up(svga);
                ht216->emu_color = val;
                ht216_emu_update(ht216);
            }
            return 1;
        case 0x3bf:
            if (ht216->emu_cfg != val) {
                vgacore_catch_up(svga);
                ht216->emu_cfg = val;
                ht216_emu_update(ht216);
            }
            return 1;
        default:
            break;
    }
    return 0;
}

/* An extension register (3C5h, index 80h and up). */
static void
ht216_core_ext_out(ht216_t *ht216, uint8_t idx, uint8_t val)
{
    svga_t    *svga = &ht216->svga;
    vgacore_t *c    = (vgacore_t *) svga->vgacore;
    uint8_t   *r    = ht216->ht_regs;
    uint8_t    old  = r[idx];

    switch (idx) {
        case 0x83: /* the attribute controller's index and flip-flop */
            vgacore_catch_up(svga);
            svga->attraddr = val & 0x3f;
            svga->attrff   = !!(val & 0x80);
            vgacore_invalidate(svga);
            break;

        case 0xa0 ... 0xa3:
            svga->latch.b[idx & 3] = ht216->bg_latch[idx & 3] = ht216->bg_latch[(idx & 3) | 4] = val;
            break;

        case 0xec ... 0xef:
            ht216->fg_latch[idx & 3] = val;
            break;
        case 0xf0:
            ht216->fg_latch[ht216->fg_plane_sel] = val;
            ht216->fg_plane_sel                  = (ht216->fg_plane_sel + 1) & 3;
            break;
        case 0xf1:
            ht216->bg_plane_sel = val & 3;
            ht216->fg_plane_sel = (val & 0x30) >> 4;
            break;
        case 0xf2:
            svga->latch.b[ht216->bg_plane_sel] = ht216->bg_latch[ht216->bg_plane_sel] = ht216->bg_latch[ht216->bg_plane_sel | 4] = val;
            ht216->bg_plane_sel = (ht216->bg_plane_sel + 1) & 3;
            break;

        case 0x9f: /* the pointer's position, the four registers together */
            r[0x9f]      = val;
            ht216->ptr_x = ((r[0x9c] & 7) << 8) | r[0x9d];
            ht216->ptr_y = ((r[0x9e] & 3) << 8) | val;
            return;

        case 0xa4: /* the clock selects: bits 2-3 are Misc Output's */
            vgacore_catch_up(svga);
            r[0xa4]       = val;
            svga->miscout = (svga->miscout & ~0x0c) | (val & 0x0c);
            ht216->misc   = svga->miscout;
            svga_recalctimings(svga);
            return;

        case 0xc9:
        case 0xcf:
            r[idx] = val;
            ht216_remap(ht216);
            return;

        case 0xcd:
        case 0xf3:
        case 0xfe:
            r[idx]            = val;
            c->ext.card_write = ht216_core_assist(ht216);
            vgacore_path_changed(svga);
            if (idx == 0xfe)
                ht216_emu_check(ht216);
            return;

        case 0xe8:
        case 0xe9:
            ht216->bank_split = 1;
            break;
        case 0xf9:
            ht216->bank_split = 0;
            break;

        case 0xa5:
        case 0xc8:
        case 0xca:
        case 0xe0:
        case 0xe2:
        case 0xeb:
        case 0xf6:
        case 0xf8:
        case 0xfc:
            if (idx == 0xe0)
                ht216->bank_split = 1;
            else if ((idx == 0xf6) || (idx == 0xfc))
                ht216->bank_split = 0;
            if (old == val)
                return;
            vgacore_catch_up(svga);
            r[idx] = val;
            svga_recalctimings(svga);
            if (idx == 0xc8)
                ht216_remap(ht216);
            else if (idx == 0xe0)
                ht216_emu_check(ht216);
            return;

        default:
            break;
    }
    r[idx] = val;
}

/* 3B0h-3DFh; 0 when the common code is to go on with the port. */
static int
ht216_core_out(ht216_t *ht216, uint16_t addr, uint8_t val)
{
    svga_t *svga = &ht216->svga;

    if (ht216->emu && ht216_emu_out(ht216, addr, val))
        return 1;

    switch (addr) {
        case 0x102 ... 0x107:
        case 0x46e8:
            return 0;

        case 0x3c2:
            ht216->misc       = val;
            ht216->bank_split = 0;
            ht216->ht_regs[0xa4] = (ht216->ht_regs[0xa4] & ~0x0c) | (val & 0x0c);
            break;

        case 0x3c4:
            svga->seqaddr = val;
            return 1;
        case 0x3c5:
            if (svga->seqaddr >= 0x80) {
                if (ht216->ext_reg_enable)
                    ht216_core_ext_out(ht216, svga->seqaddr, val);
                return 1;
            }
            if (svga->seqaddr == 6) {
                if (val == 0xea)
                    ht216->ext_reg_enable = 1;
                else if (val == 0xae)
                    ht216->ext_reg_enable = 0;
            }
            if (svga->seqaddr > 4)
                return 1;
            break;

        case 0x3c9:
            if (ht216->ht_regs[0xe0] & 0x04)
                val <<= 2;
            fallthrough;
        case 0x3c6 ... 0x3c8:
            if (svga->ramdac != NULL) {
                sc1148x_ramdac_out(addr, 0, val, svga->ramdac, svga);
                return 1;
            }
            break;
        case 0x3cb:
            if ((ht216->id == 0x7152) && ht216->mca) {
                ht216->reg_3cb = (ht216->reg_3cb & 0x80) | (val & 0x7f); /* bit 7: the tilt switch, read only */
                vgacore_catch_up(svga);
                vgacore_set_ramdac_type(svga, (val & 0x20) ? RAMDAC_6BIT : RAMDAC_8BIT);
            }
            return 1;

        default:
            break;
    }
    vgacore_out(addr, val, svga);
    if ((addr == 0x3cf) && (svga->gdcaddr == 6) && (ht216->ht_regs[0xc8] & HT_REG_C8_XLAM))
        ht216_remap(ht216); /* the linear aperture takes the window's place */
    if (ht216->emu) {
        if (addr == 0x3c2)
            ht216_emu_update(ht216);
        else if ((addr == 0x3cf) && (svga->gdcaddr == 6))
            ht216_emu_map(ht216);
    }
    return 1;
}

static int
ht216_core_in(ht216_t *ht216, uint16_t addr, uint8_t *ret)
{
    svga_t        *svga = &ht216->svga;
    const uint8_t *r    = ht216->ht_regs;
    uint8_t        idx  = svga->seqaddr;

    switch (addr) {
        case 0x102 ... 0x107:
        case 0x46e8:
            return 0;

        case 0x3c4:
            *ret = svga->seqaddr;
            return 1;
        case 0x3c5:
            if (idx == 6) {
                *ret = ht216->ext_reg_enable;
                return 1;
            }
            if (idx < 0x80)
                break;
            *ret = 0xff;
            if (!ht216->ext_reg_enable)
                return 1;
            *ret = r[idx];
            switch (idx) {
                case 0x83:
                    *ret = (svga->attraddr & 0x3f) | (svga->attrff ? 0x80 : 0);
                    break;
                case 0x8e:
                    *ret = ht216_minor(ht216);
                    break;
                case 0x8f:
                    *ret = ht216->id >> 8;
                    break;
                case 0xa0 ... 0xa3:
                    *ret = svga->latch.b[idx & 3];
                    break;
                case 0xa4:
                    *ret = (r[0xa4] & ~0x0c) | (svga->miscout & 0x0c);
                    break;
                case 0xb4 ... 0xb7:
                    if (HT_IS216(ht216))
                        *ret = ht216->pos_regs[idx & 7];
                    break;
                case 0xec ... 0xef:
                    *ret = ht216->fg_latch[idx & 3];
                    break;
                case 0xf0:
                    *ret                = ht216->fg_latch[ht216->fg_plane_sel];
                    ht216->fg_plane_sel = 0;
                    break;
                case 0xf2:
                    *ret                = svga->latch.b[ht216->bg_plane_sel];
                    ht216->bg_plane_sel = 0;
                    break;
                case 0xff:
                    if (is286 && !HT_IS216(ht216))
                        *ret |= 0x80;
                    break;
                default:
                    break;
            }
            return 1;

        case 0x3c6 ... 0x3c9:
            if (svga->ramdac != NULL)
                *ret = sc1148x_ramdac_in(addr, 0, svga->ramdac, svga);
            else
                *ret = vgacore_in(addr, svga);
            if ((addr == 0x3c9) && (r[0xe0] & 0x04))
                *ret >>= 2;
            return 1;
        case 0x3cb:
            if ((ht216->id == 0x7152) && ht216->mca) {
                *ret = ht216->reg_3cb;
                return 1;
            }
            break;

        case 0x3b5:
        case 0x3d5:
            if ((svga->crtcreg == 0x1f) && ((!(addr & 0x20)) == (svga->miscout & 0x01))) {
                *ret = svga->crtc[0x0c] ^ 0xea;
                return 1;
            }
            break;

        default:
            break;
    }
    if (ht216->emu) {
        if ((addr == 0x3b5) || (addr == 0x3d5)) {
            *ret = vgacore_in(addr, svga);
            if ((svga->crtcreg < 18) && (((addr & 0x3f0) == 0x3d0) == HT_EMU_COLOR(svga)))
                *ret = ht216->emu_crtc[svga->crtcreg];
            return 1;
        }
        if ((addr == 0x3ba) && !HT_EMU_COLOR(svga)) {
            /* Bit 7 goes low in vertical retrace: how programs tell a Hercules card. */
            *ret = vgacore_in(addr, svga);
            *ret = (*ret & 0x7f) | ((*ret & 0x08) ? 0x00 : 0x80);
            return 1;
        }
    }
    *ret = vgacore_in(addr, svga);
    return 1;
}

static void
ht216_core_init(ht216_t *ht216)
{
    svga_t    *svga = &ht216->svga;
    vgacore_t *c;

    vgacore_init(svga, 0);
    c              = (vgacore_t *) svga->vgacore;
    c->clock_hz    = ht216_core_clock;
    c->timing_hook = ht216_core_timing;
    c->cpu_bank    = ht216_core_bank;
    c->mem_write   = ht216_core_data;
    if (HT_IS216(ht216))
        c->mem_read = ht216_core_latch;
    c->pointer = ht216_core_pointer;
    c->card    = ht216;

    mem_mapping_set_handler(&svga->mapping, ht216_core_read, ht216_core_readw, NULL,
                            ht216_core_write, ht216_core_writew, NULL);
    mem_mapping_set_p(&svga->mapping, ht216);
    mem_mapping_set_handler(&ht216->linear_mapping, ht216_core_read_linear, NULL, NULL,
                            ht216_core_write_linear, ht216_core_writew_linear, NULL);
    mem_mapping_set_p(&ht216->linear_mapping, ht216);
    svga_recalctimings(svga);
}

static void
ht216_core_reset(ht216_t *ht216)
{
    const ht216_t *rs = ht216->reset_state;

    mem_mapping_disable(&ht216->linear_mapping);
    memset(ht216->svga.vram, 0x00, ht216->svga.vram_max + 8);
    memcpy(ht216->ht_regs, rs->ht_regs, sizeof(ht216->ht_regs));
    if (!ht216->mca) /* the Micro Channel's setup outlives a reset of the card */
        memcpy(ht216->pos_regs, rs->pos_regs, sizeof(ht216->pos_regs));
    memset(ht216->bg_latch, 0x00, sizeof(ht216->bg_latch));
    memset(ht216->fg_latch, 0x00, sizeof(ht216->fg_latch));
    ht216->svga.latch.d[0] = 0;
    ht216->bg_plane_sel = ht216->fg_plane_sel = 0;
    ht216->ext_reg_enable = 0;
    ht216->bank_split     = 0;
    ht216->ptr_x = ht216->ptr_y = 0;
    ht216->emu   = 0;
    ((vgacore_t *) ht216->svga.vgacore)->line_render = NULL;
    ht216->misc    = 0;
    ht216->ctl     = rs->ctl;
    ht216->reg_3cb = rs->reg_3cb;
    ht216->svga.bpp     = 8;
    ht216->svga.seqaddr = 0;
    vgacore_set_ramdac_type(&ht216->svga, RAMDAC_6BIT);
    vgacore_reset(&ht216->svga);
    if (!ht216->mca) /* which has no enable register to turn it on again: as after power-on */
        mem_mapping_disable(&ht216->svga.mapping);
}

static uint8_t
radius_mca_read(const uint16_t port, void *priv)
{
    const ht216_t *ht216 = (ht216_t *) priv;

    ht216_log("Port %03x MCA read = %02x\n", port, ht216->pos_regs[port & 7]);

    return (ht216->pos_regs[port & 7]);
}

static void
radius_mca_write(const uint16_t port, uint8_t val, void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    /* MCA does not write registers below 0x0100. */
    if (port < 0x0102)
        return;

    ht216_log("Port %03x MCA write = %02x, setup mode = %02x\n", port, val, ht216->ht_regs[0xfc] & 0x80);

    /* Save the MCA register value. */
    ht216->pos_regs[port & 7] = val;
}

static uint8_t
radius_mca_feedb(UNUSED(void *priv))
{
    return 1;
}

static void
ht216_disable_handlers(ht216_t *ht216)
{
    mem_mapping_disable(&ht216->linear_mapping);
    mem_mapping_disable(&ht216->svga.mapping);

    /* Save all the mappings and the timers because they are part of linked lists. */
    ht216->reset_state->linear_mapping   = ht216->linear_mapping;
    ht216->reset_state->svga.mapping     = ht216->svga.mapping;

    ht216->reset_state->svga.timer       = ht216->svga.timer;
    svga_reset_keep_attached(&ht216->reset_state->svga, &ht216->svga);

    memset(ht216->svga.vram, 0x00, ht216->svga.vram_max + 8);
    memset(ht216->svga.changedvram, 0x00, (ht216->svga.vram_max >> 12) + 1);
}

static void
ht216_reset(void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    if (ht216->core) {
        if (ht216->reset_state != NULL)
            ht216_core_reset(ht216);
    } else if (ht216->reset_state != NULL) {
        uint8_t pos_regs[8];

        memcpy(pos_regs, ht216->pos_regs, sizeof(pos_regs));
        ht216_disable_handlers(ht216);
        ht216_log("HT216 reset.\n");
        ht216->svga.bpp = 8;
        ht216->svga.miscout = 0;
        ht216->misc = ht216->svga.miscout;
        *ht216 = *ht216->reset_state;
        if (ht216->mca)
            memcpy(ht216->pos_regs, pos_regs, sizeof(pos_regs));
    } else
        ht216_log("NULL reset.\n");
}

void *
ht216_init(const device_t *info, uint32_t mem_size, int has_rom)
{
    ht216_t *ht216 = calloc(1, sizeof(ht216_t));
    svga_t  *svga;
    const char *bios_ver = NULL;
    const char *fn = NULL;
    const char *fn2 = NULL;

    svga = &ht216->svga;

    ht216->id = info->local;
    ht216->isabus = (info->flags & DEVICE_ISA) || (info->flags & DEVICE_ISA16);
    ht216->mca = (info->flags & DEVICE_MCA);

    if (info->flags & DEVICE_VLB)
        video_inform_card(&svga->timing, &timing_v7vga_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else if (info->flags & DEVICE_MCA)
        video_inform_card(&svga->timing, &timing_v7vga_mca, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else
        video_inform_card(&svga->timing, &timing_v7vga_isa, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    ht216->core = !vgacore_legacy_forced();

    svga_init(info, svga, ht216, mem_size,
              ht216->core ? NULL : ht216_recalctimings,
              ht216_in, ht216_out,
              ht216->core ? NULL : ht216_hwcursor_draw,
              NULL);

    switch (has_rom) {
        case 1:
            fn = BIOS_G2_GC205_PATH;
            rom_init(&ht216->bios_rom, fn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case 2:
            bios_ver = (char *) device_get_config_bios("bios_ver");
            fn = (char *) device_get_bios_file(info, bios_ver, 0);
            if (!strcmp(bios_ver, "v7_04_hp")) {
                fn2 = (char *) device_get_bios_file(info, bios_ver, 1);
                rom_init_interleaved(&ht216->bios_rom, fn, fn2,
                                        0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            } else
                rom_init(&ht216->bios_rom, fn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case 3:
            ht216->monitor_type = device_get_config_int("monitor_type");
            rom_init(&ht216->bios_rom, BIOS_HT216_32_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            /* Patch the BIOS for monitor type. */
            if (ht216->monitor_type & 0x10) {
                /* Color */
                ht216->bios_rom.rom[0x0526] = 0x0c;
                ht216->bios_rom.rom[0x0528] = 0xeb;
                ht216->bios_rom.rom[0x7fff] += 0x26;
            } else {
                /* Mono */
                ht216->bios_rom.rom[0x0526] = 0x24;
                ht216->bios_rom.rom[0x0527] = 0xef;
                ht216->bios_rom.rom[0x0528] = ht216->bios_rom.rom[0x0529] = 0x90;
                ht216->bios_rom.rom[0x7fff] += 0xfe;
            }
            /* Patch bios for interlaced/non-interlaced. */
            if (ht216->monitor_type & 0x08) {
                /* Non-Interlaced */
                ht216->bios_rom.rom[0x170b] = 0x0c;
                ht216->bios_rom.rom[0x170d] = ht216->bios_rom.rom[0x170e] = 0x90;
                ht216->bios_rom.rom[0x7fff] += 0xf4;
            } else {
                /* Interlaced */
                ht216->bios_rom.rom[0x170b] = 0x24;
                ht216->bios_rom.rom[0x170c] = 0xf7;
                ht216->bios_rom.rom[0x170d] = 0xeb;
                ht216->bios_rom.rom[0x7fff] += 0x1e;
            }
            break;
        case 4:
            if (info->local == 0x7152) {
                if (info->flags & DEVICE_MCA) {
                    ht216->pos_regs[0] = 0xb7;
                    ht216->pos_regs[1] = 0x80;
                    mca_add(radius_mca_read, radius_mca_write, radius_mca_feedb, NULL, ht216);
                    rom_init(&ht216->bios_rom, BIOS_RADIUS_SVGA_MULTIVIEW_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
                } else
                    rom_init(&ht216->bios_rom, BIOS_VIDEO7_VRAM_II_ERGO_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            }
            break;
        case 5:
            rom_init(&ht216->bios_rom, BIOS_HT216_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;

        default:
            break;
    }

    svga->bpp     = 8;
    svga->miscout = 0;
    ht216->misc   = svga->miscout;
    /* Beige: the GC205's switch 4: its BIOS uses the extended registers only with it
       reading 1 (the 1024i's BIOS does with its switch 8 reading 0). */
    if (ht216->id == 0x7070)
        ht216->ht_regs[0xf7] = 0x08;
    svga->hwcursor.cur_ysize = 32;
    ht216->vram_mask         = mem_size - 1;
    svga->decode_mask        = mem_size - 1;

    if (ht216->id == 0x7152) {
        if (ht216->mca)
            svga->ramdac = device_add(&sc11484_nors2_ramdac_device);
        else {
            svga->clock_gen = device_add(&ch9201_device);
            svga->getclock  = ch9201_getclock;
        }
    } else if (ht216->id >= 0x7761) {
        if (ht216->id == 0x7765)
            svga->ramdac = device_add(&sc11487_nors2_ramdac_device);

        svga->clock_gen = device_add(&icd2047_20_device);
        svga->getclock  = icd2047_getclock;
    } else if (ht216->id <= 0x7140) {
        svga->clock_gen = device_add(&ch9201_device);
        svga->getclock  = ch9201_getclock;
    }
    svga->read = ht216_read;
    svga->readw = NULL;
    svga->readl = NULL;
    svga->write = ht216_write;
    svga->writew = ht216_writew;
    if ((info->flags & DEVICE_VLB) || (info->flags & DEVICE_MCA)) {
        svga->writel = ht216_writel;
        mem_mapping_set_handler(&svga->mapping, ht216_read, NULL, NULL, ht216_write, ht216_writew, ht216_writel);
        mem_mapping_add(&ht216->linear_mapping, 0, 0, ht216_read_linear, NULL, NULL, ht216_write_linear, ht216_writew_linear, ht216_writel_linear, NULL, MEM_MAPPING_EXTERNAL, svga);
    } else {
        svga->writel = NULL;
        mem_mapping_set_handler(&svga->mapping, ht216_read, NULL, NULL, ht216_write, ht216_writew, NULL);
        mem_mapping_add(&ht216->linear_mapping, 0, 0, ht216_read_linear, NULL, NULL, ht216_write_linear, ht216_writew_linear, NULL, NULL, MEM_MAPPING_EXTERNAL, svga);
    }
    mem_mapping_set_p(&svga->mapping, ht216);
    mem_mapping_disable(&ht216->linear_mapping);

    if (!ht216->mca)
        io_sethandler(0x0102, 0x0006, ht216_in, NULL, NULL, ht216_out, NULL, NULL, ht216);

    io_sethandler(0x03a0, 0x0040, ht216_in, NULL, NULL, ht216_out, NULL, NULL, ht216);
    io_sethandler(0x46e8, 0x0001, ht216_in, ht216_inw, NULL, ht216_out, ht216_outw, NULL, ht216);

    if (ht216->id >= 0x7761) {
        ht216->pos_regs[4] = (ht216->id == 0x7765) ? 0x04 : 0x08; /*16-bit (ISA) or 32-bit (VLB) DRAM bus*/
        ht216->pos_regs[4] |= 0x10;
        if (is486)
            ht216->pos_regs[4] |= 0x20;
    }

    if ((ht216->id == 0x7152) && ht216->mca) {
        /* Sequencer F7h reports active-low SW1 DIP switches: bit 0 is SW1#1
           (0 = 48 kHz fixed-frequency, 1 = multi-frequency) and bit 4 is SW1#2
           (0 = pivoting display, 1 = landscape-only). */
        ht216->monitor_type  = device_get_config_int("monitor_type");
        ht216->ht_regs[0xf7] = ht216->monitor_type & 0x11;
        ht216->reg_3cb       = 0x20;
        if (!(ht216->monitor_type & 0x10) && device_get_config_int("orientation"))
            ht216->reg_3cb |= 0x80;
        ht216->ht_regs[0xa4] = 0x10;
    }

    /* Initialize the cursor pointer towards the end of its segment, needed for ht256sf.drv to work correctly
       when Windows 3.1 is started after boot. */
    ht216->ht_regs[0x94] = 0xff;

    svga->adv_flags = 0;

    if (ht216->core)
        ht216_core_init(ht216);

    if (!ht216->mca)
        ht216_disable(ht216, 0x0102);

    ht216->reset_state = malloc(sizeof(*ht216->reset_state));
    *ht216->reset_state = *ht216;

    return ht216;
}

static void *
g2_gc205_init(const device_t *info)
{
    ht216_t *ht216 = ht216_init(info, 1 << 19, 1);

    return ht216;
}

static void *
v7_vga_1024i_init(const device_t *info)
{
    ht216_t *ht216 = ht216_init(info, device_get_config_int("memory") << 10, 2);

    return ht216;
}

static void *
ht216_pb410a_init(const device_t *info)
{
    ht216_t *ht216 = ht216_init(info, 1 << 20, 0);

    return ht216;
}

static void *
ht216_32_standalone_init(const device_t *info)
{
    ht216_t *ht216 = ht216_init(info, 1 << 20, 3);

    return ht216;
}

static void *
radius_svga_multiview_init(const device_t *info)
{
    ht216_t *ht216 = ht216_init(info, 1 << 20, 4);

    return ht216;
}

static void *
ht216_standalone_init(const device_t *info)
{
    ht216_t *ht216 = ht216_init(info, 1 << 20, 5);

    return ht216;
}

static int
g2_gc205_available(void)
{
    return rom_present(BIOS_G2_GC205_PATH);
}

static int
v7_vga_1024i_available(void)
{
    return rom_present(BIOS_VIDEO7_VGA_1024I_219_PATH);
}

static int
ht216_32_standalone_available(void)
{
    return rom_present(BIOS_HT216_32_PATH);
}

static int
radius_svga_multiview_available(void)
{
    return rom_present(BIOS_RADIUS_SVGA_MULTIVIEW_PATH);
}

static int
v7_vram_2_ergo_available(void)
{
    return rom_present(BIOS_VIDEO7_VRAM_II_ERGO_PATH);
}

static int
ht216_standalone_available(void)
{
    return rom_present(BIOS_HT216_PATH);
}

void
ht216_close(void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    vgacore_close(&ht216->svga);
    svga_close(&ht216->svga);

    free(ht216->reset_state);

    free(ht216);
}

void
ht216_speed_changed(void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    svga_recalctimings(&ht216->svga);
}

void
ht216_force_redraw(void *priv)
{
    ht216_t *ht216 = (ht216_t *) priv;

    ht216->svga.fullchange = ht216->svga.monitor->mon_changeframecount;
}

// clang-format off
static const device_config_t v7_vga_1024i_config[] = {
    {
        .name           = "bios_ver",
        .description    = "BIOS Revision",
        .type           = CONFIG_BIOS,
        .default_string = "v2_19",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Version 2.19",
                .internal_name = "v2_19",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { BIOS_VIDEO7_VGA_1024I_219_PATH, "" }
            },
            {
                .name          = "Version 7.00",
                .internal_name = "v7_00",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { BIOS_VIDEO7_VGA_1024I_700_PATH, "" }
            },
            {
                .name          = "Version 7.04 (HP)",
                .internal_name = "v7_04_hp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 2,
                .local         = 0,
                .size          = 32768,
                .files         = { BIOS_VIDEO7_VGA_1024I_704_HP_LO_PATH, BIOS_VIDEO7_VGA_1024I_704_HP_HI_PATH,  "" }
            },
            { .files_no = 0 }
        }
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
            { .description = "256 KB", .value = 256 },
            { .description = "512 KB", .value = 512 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t ht216_32_standalone_config[] = {
    {
        .name           = "monitor_type",
        .description    = "Monitor type",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0x18,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Mono Interlaced",      .value = 0x00 },
            { .description = "Mono Non-Interlaced",  .value = 0x08 },
            { .description = "Color Interlaced",     .value = 0x10 },
            { .description = "Color Non-Interlaced", .value = 0x18 },
            { .description = ""                                    }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t radius_svga_multiview_mca_config[] = {
    {
        .name           = "monitor_type",
        .description    = "Monitor type",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0x00,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Full Page Pivot (48 kHz)",               .value = 0x00 },
            { .description = "PrecisionColor Pivot (Multi-frequency)", .value = 0x01 },
            { .description = "Landscape-only (Multi-frequency)",       .value = 0x11 },
            { .description = ""                                                      }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "orientation",
        .description    = "Pivot orientation",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0x00,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Landscape", .value = 0x00 },
            { .description = "Portrait",  .value = 0x80 },
            { .description = ""                         }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t g2_gc205_device = {
    .name          = "G-2 GC205",
    .internal_name = "g2_gc205",
    .flags         = DEVICE_ISA,
    .local         = 0x7070,
    .init          = g2_gc205_init,
    .close         = ht216_close,
    .reset         = ht216_reset,
    .available     = g2_gc205_available,
    .speed_changed = ht216_speed_changed,
    .force_redraw  = ht216_force_redraw,
    .alias         = "Headland HT205",
    .config        = NULL
};

const device_t v7_vga_1024i_device = {
    .name          = "Headland HT208 (Video 7 VGA 1024i)",
    .internal_name = "v7_vga_1024i",
    .flags         = DEVICE_ISA,
    .local         = 0x7140,
    .init          = v7_vga_1024i_init,
    .close         = ht216_close,
    .reset         = ht216_reset,
    .available     = v7_vga_1024i_available,
    .speed_changed = ht216_speed_changed,
    .force_redraw  = ht216_force_redraw,
    .config        = v7_vga_1024i_config
};

const device_t ht216_32_pb410a_device = {
    .name          = "Headland HT216-32 On-Board (Packard Bell PB410A)",
    .internal_name = "ht216_32_pb410a",
    .flags         = DEVICE_VLB,
    .local         = 0x7861, /*HT216-32*/
    .init          = ht216_pb410a_init,
    .close         = ht216_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = ht216_speed_changed,
    .force_redraw  = ht216_force_redraw,
    .machine       = "Packard Bell PB410A",
    .config        = NULL
};

const device_t ht216_32_standalone_device = {
    .name          = "Headland HT216-32",
    .internal_name = "ht216_32",
    .flags         = DEVICE_VLB,
    .local         = 0x7861, /*HT216-32*/
    .init          = ht216_32_standalone_init,
    .close         = ht216_close,
    .reset         = ht216_reset,
    .available     = ht216_32_standalone_available,
    .speed_changed = ht216_speed_changed,
    .force_redraw  = ht216_force_redraw,
    .config        = ht216_32_standalone_config
};

const device_t radius_svga_multiview_mca_device = {
    .name          = "Headland HT209 (Radius SVGA Multiview MCA)",
    .internal_name = "radius_mc",
    .flags         = DEVICE_MCA,
    .local         = 0x7152, /*HT209*/
    .init          = radius_svga_multiview_init,
    .close         = ht216_close,
    .reset         = ht216_reset,
    .available     = radius_svga_multiview_available,
    .speed_changed = ht216_speed_changed,
    .force_redraw  = ht216_force_redraw,
    .config        = radius_svga_multiview_mca_config
};

const device_t v7_vram_2_ergo_device = {
    .name          = "Headland HT209 (Video 7 VRAM II Ergo)",
    .internal_name = "v7_vram_2_ergo",
    .flags         = DEVICE_ISA16,
    .local         = 0x7152, /*HT209*/
    .init          = radius_svga_multiview_init,
    .close         = ht216_close,
    .reset         = ht216_reset,
    .available     = v7_vram_2_ergo_available,
    .speed_changed = ht216_speed_changed,
    .force_redraw  = ht216_force_redraw,
    .alias         = "Headland VRAM II ERGO",
    .config        = NULL
};

const device_t ht216_standalone_device = {
    .name          = "Headland HT216",
    .internal_name = "ht216",
    .flags         = DEVICE_ISA16,
    .local         = 0x7765, /*HT216*/
    .init          = ht216_standalone_init,
    .close         = ht216_close,
    .reset         = ht216_reset,
    .available     = ht216_standalone_available,
    .speed_changed = ht216_speed_changed,
    .force_redraw  = ht216_force_redraw,
    .config        = NULL
};
