/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The IBM Enhanced Graphics Adapter and its clones on the
 *          VGA/EGA core (vid_vga_core.c). The devices themselves, their
 *          options and internal names are vid_ega.c's (ega_device,
 *          cpqega_device, iskra_ega_device, et2000_device, ...), which
 *          come here unless BEIGE_VGA_LEGACY_CORE=1 asks for the old
 *          emulation. info->local is the card (EGA_IBM, EGA_COMPAQ, ...).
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
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/mouse.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_8514a.h>
#include <beige/vid_xga.h>
#include <beige/vid_svga.h>
#include <beige/vid_ega.h>
#include <beige/vid_vga_core.h>
#include <beige/vid_ati_eeprom.h>

extern int egaswitches; /* vid_ega.c */

#define EGA_IBM_ROM    "roms/video/ega/ibm_6277356_ega_card_u44_27128.bin"
#define EGA_CPQ_ROM    "roms/video/ega/108281-001.bin"
#define EGA_ISKRA_ROM0 "roms/video/ega/143-02.bin"
#define EGA_ISKRA_ROM1 "roms/video/ega/143-03.bin"
#define EGA_TSENG_ROM  "roms/video/ega/EGA ET2000.BIN"
#define EGA_SEGA_ROM   "roms/video/ega/lega.vbi"
#define EGA_ATI800_ROM "roms/video/ega/ATI EGA Wonder 800+ N1.00.BIN"

static video_timings_t timing_ega_core = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };

typedef struct ega_core_t {
    svga_t  svga;
    rom_t   bios_rom;
    int     card;      /* EGA_IBM, EGA_COMPAQ, ... (vid_ega.h) */
    uint8_t cpq_ctl;   /* Compaq: 3C6 control register */
    uint8_t crtc_idx;  /* the CRTC and graphics indices as written (the core keeps 5 and 4 bits) */
    uint8_t gdc_idx;
    uint8_t seq_ext[8]; /* ATI: sequencer indices 5-7 */
    uint8_t ati_idx;   /* ATI: extended register index (1CE) */
    uint8_t ati_regs[256];
    ati_eeprom_t eeprom;
} ega_core_t;

/* ---------------------------------------------------------------------------
   The light pen (the "EGA lightpen" tablet, vid_ega.c)
   ------------------------------------------------------------------------- */

static int
ega_pen_pos(svga_t *svga, double *x, double *y)
{
    if (!ega_lightpen_enabled || (mouse_tablet_in_proximity <= 0) || (mouse_get_input_monitor() != svga->monitor))
        return 0;
    mouse_get_abs_coords(x, y);
    return 1;
}

static int
ega_pen_lit(svga_t *svga, int x, int y)
{
    return svga->monitor->target_buffer && (ega_sample_luma(svga->monitor->target_buffer, x, y) >= ega_luma_threshold);
}

/* Input Status 1 bit 2 reads 0 while the pen's switch is pressed. */
static uint8_t
ega_pen_switch(uint16_t addr, uint8_t ret)
{
    if (((addr == 0x3ba) || (addr == 0x3da)) && ega_lightpen_enabled && tablet_get_buttons_ex())
        ret &= ~0x04;
    return ret;
}

/* ---------------------------------------------------------------------------
   Compaq EGA. No technical reference is at hand: these follow what its BIOS
   (108281-001) needs, as the old emulation found it (vid_ega.c).
   ------------------------------------------------------------------------- */

/* Colour monitors take IBM's two clocks; the Compaq Dual-Mode Monitor in
   monochrome (Misc Output bit 0 clear) runs from 16.872 and 18.981 MHz. */
static double
cpq_clock_hz(svga_t *svga, int sel)
{
    if (svga->miscout & 0x01)
        return (sel == 1) ? 16257000.0 : (157500000.0 / 11.0);
    return (sel == 1) ? 18981000.0 : 16872000.0;
}

/* Graphics register 4 bit 2 set: CPU reads float (FFh); the latches still load. */
static uint8_t
cpq_read(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;
    uint8_t ret  = vgacore_read(addr, priv);

    return (svga->gdcreg[0x04] & 0x04) ? 0xff : ret;
}

static uint16_t
cpq_readw(uint32_t addr, void *priv)
{
    return cpq_read(addr, priv) | (cpq_read(addr + 1, priv) << 8);
}

/* ---------------------------------------------------------------------------
   Chips & Technologies SuperEGA (82C435 + 82A436), from its data sheet
   (3-435-B, Aug 1988; summary with pages in Reports\C&T SuperEGA (82C435) -
   registers for the VGA core 2026-12-18.md). Almost every register reads
   back; CR17 bit 4 enables the extended registers (CR F7-FF, 8-bit index).
   The CGA/MDA/Hercules emulation (NMI traps, 6845 shadows, 3B8/3D8/3D9/3BF)
   is not modelled, as in the old emulation.
   ------------------------------------------------------------------------- */

#define SEGA_EXT(svga) ((svga)->crtc[0x17] & 0x10)

/* Misc Output bits 2-3 drive an external clock mux [p3]: 14.318 and 16.257
   MHz in IBM's order; the third and fourth are a crystal or oscillator "up
   to 25 MHz" whose frequency the data sheet does not give: 25.175 MHz taken. */
static double
sega_clock_hz(svga_t *svga, int sel)
{
    (void) svga;
    switch (sel) {
        case 0:
            return 157500000.0 / 11.0;
        case 1:
            return 16257000.0;
        default:
            return 25175000.0;
    }
}

/* CR F9 [p38]: bit 1 makes the vertical counters count every other line, bit
   0 the row scan counter (each line shown twice). Only with CR17 bit 4. */
static void
sega_timing_hook(svga_t *svga)
{
    vgacore_t *c = svga->vgacore;

    if (!SEGA_EXT(svga))
        return;
    if (svga->crtc[0xf9] & 0x02) {
        c->vtotal *= 2;
        c->vdispend *= 2;
        c->vsync_start *= 2;
        c->vblank_start *= 2;
        c->line_compare *= 2;
    }
    if (svga->crtc[0xf9] & 0x01)
        c->dscan = 1;
}

static int
sega_out(ega_core_t *ega, uint16_t addr, uint8_t val)
{
    svga_t *svga = &ega->svga;

    switch (addr) {
        case 0x3b4:
        case 0x3d4:
            ega->crtc_idx = val;
            return 0;
        case 0x3b5:
        case 0x3d5:
            if (!SEGA_EXT(svga) || (ega->crtc_idx <= 0x18))
                return 0;
            if ((svga->miscout & 1) != ((addr & 0x40) ? 1 : 0))
                return 1;
            if (ega->crtc_idx >= 0xf7) {
                uint8_t old = svga->crtc[ega->crtc_idx];
                if (ega->crtc_idx <= 0xf8)
                    return 1; /* the trap tags are read-only */
                vgacore_catch_up(svga);
                svga->crtc[ega->crtc_idx] = val;
                if ((ega->crtc_idx == 0xf9) && ((old ^ val) & 0x03))
                    vgacore_recalctimings(svga);
            }
            return 1;
        case 0x3ce:
            ega->gdc_idx = val;
            return 0;
        case 0x3cf:
            /* The latch readback registers F8-FB are read-only [p15]; other
               writes take the low 4 index bits, as IBM's. */
            return (ega->gdc_idx >= 0xf8) && (ega->gdc_idx <= 0xfb);
        default:
            return 0;
    }
}

static int
sega_in(ega_core_t *ega, uint16_t addr, uint8_t *ret)
{
    svga_t    *svga = &ega->svga;
    vgacore_t *c    = svga->vgacore;
    int        idx;

    if (((addr & 0x3f0) == 0x3b0) || ((addr & 0x3f0) == 0x3d0)) {
        if ((svga->miscout & 1) != ((addr & 0x40) ? 1 : 0))
            return 0;
    }
    switch (addr) {
        case 0x3b4:
        case 0x3d4:
            /* Bits 6-7 read 1; bit 5 only when both were written as 1 [p28]. */
            *ret = (ega->crtc_idx & 0x1f) | 0xc0 | (((ega->crtc_idx & 0xc0) == 0xc0) ? 0x20 : 0x00);
            return 1;
        case 0x3b5:
        case 0x3d5:
            idx = SEGA_EXT(svga) ? ega->crtc_idx : (ega->crtc_idx & 0x1f);
            if ((idx >= 0x0e) && (idx <= 0x11) && !(svga->crtc[0xf9] & 0x80)) {
                /* Alternate read select [p39]: Misc, Feature Control, VRS, VRE. */
                switch (idx) {
                    case 0x0e:
                        *ret = svga->miscout;
                        break;
                    case 0x0f:
                        *ret = c->feature_ctl;
                        break;
                    default:
                        *ret = svga->crtc[idx];
                        break;
                }
                return 1;
            }
            if ((idx == 0x10) || (idx == 0x11))
                return 0; /* the light pen, as IBM's */
            if (idx <= 0x18)
                *ret = svga->crtc[idx];
            else if (idx >= 0xf7) {
                *ret = svga->crtc[idx];
                if (idx <= 0xf8)
                    svga->crtc[idx] = 0; /* trap tags clear when read [p38] */
            } else
                *ret = 0xff;
            return 1;
        case 0x3ba:
        case 0x3da:
            *ret = ega_pen_switch(addr, vgacore_in(addr, svga)) | 0xc0; /* bits 6-7 read 1 [p43] */
            return 1;
        case 0x3c0:
        case 0x3c1:
            /* Either port reads what the flip-flop selects; bit 7 is the flip-flop [p24]. */
            if (svga->attrff)
                *ret = (svga->attrregs[svga->attraddr & 0x1f] & 0x3f) | 0x80;
            else
                *ret = svga->attraddr & 0x3f;
            return 1;
        case 0x3c4:
            /* Bit 5: Misc bit 0; bits 6-7 the Hercules configuration (not modelled) [p20]. */
            *ret = (svga->seqaddr & 0x07) | ((svga->miscout & 1) << 5);
            return 1;
        case 0x3c5:
            *ret = (svga->seqaddr <= 4) ? svga->seqregs[svga->seqaddr] : 0xff;
            return 1;
        case 0x3ca:
            *ret = c->gpos[1];
            return 1;
        case 0x3cc:
            *ret = c->gpos[0];
            return 1;
        case 0x3ce:
            /* Bits 5-7 read 1; bit 4 only when all three were written as 1 [p10]. */
            *ret = (ega->gdc_idx & 0x0f) | 0xe0 | (((ega->gdc_idx & 0xe0) == 0xe0) ? 0x10 : 0x00);
            return 1;
        case 0x3cf:
            if ((ega->gdc_idx >= 0xf8) && (ega->gdc_idx <= 0xfb))
                *ret = svga->latch.b[ega->gdc_idx & 3];
            else if (ega->gdc_idx <= 0x08)
                *ret = svga->gdcreg[ega->gdc_idx];
            else
                *ret = 0xff;
            return 1;
        default:
            return 0;
    }
}

/* ---------------------------------------------------------------------------
   ATI EGA Wonder 800+. Its user's guide (EGAW8MAN) has no register reference
   (Reports\ATI EGA Wonder 800+ - registers for the VGA core 2026-12-18.md):
   the extended registers at 1CE/1CF, the clocks, the EEPROM and the register
   readback follow the old emulation, which its BIOS works with.
   ------------------------------------------------------------------------- */

/* Misc Output bits 2-3, and ext. BE bit 4 as the third select bit. */
static double
ati_clock_hz(svga_t *svga, int sel)
{
    ega_core_t *ega = (ega_core_t *) ((vgacore_t *) svga->vgacore)->card;

    switch (sel | ((ega->ati_regs[0xbe] & 0x10) ? 4 : 0)) {
        case 0:
            return 25175000.0;
        case 1:
            return 28322000.0;
        case 4:
            return 157500000.0 / 11.0;
        case 5:
            return 16257000.0;
        default:
            return 36000000.0;
    }
}

/* No vertical doubling of the card's own: its BIOS's 800x600 (mode 54h, also
   53h and 6Ah, table C000:5A8C) sets CR17 bit 2, the EGA's count-by-two, with
   300 lines displayed; the core does the rest. (The old emulation, without
   CR17 bit 2, doubled everything 800 dots wide and wider instead.) */

static int
ati_out(ega_core_t *ega, uint16_t addr, uint8_t val)
{
    svga_t *svga = &ega->svga;

    switch (addr) {
        case 0x1ce:
            ega->ati_idx = val;
            return 1;
        case 0x1cf:
            ega->ati_regs[ega->ati_idx] = val;
            switch (ega->ati_idx) {
                case 0xb0:
                case 0xbe:
                    vgacore_recalctimings(svga);
                    break;
                case 0xb3:
                    ati_eeprom_write(&ega->eeprom, val & 8, val & 2, val & 1);
                    break;
                default:
                    break;
            }
            return 1;
        case 0x3b4:
        case 0x3d4:
            ega->crtc_idx = val & 0x3f;
            return 0;
        case 0x3b5:
        case 0x3d5:
            if (ega->crtc_idx <= 0x18)
                return 0;
            if ((svga->miscout & 1) == ((addr & 0x40) ? 1 : 0))
                svga->crtc[ega->crtc_idx] = val;
            return 1;
        case 0x3c4:
            ega->seq_ext[0] = val & 7;
            return 0;
        case 0x3c5:
            if (ega->seq_ext[0] > 4) {
                ega->seq_ext[ega->seq_ext[0]] = val;
                return 1;
            }
            return 0;
        case 0x3ce:
            ega->gdc_idx = val & 0x0f;
            return 0;
        case 0x3cf:
            if (ega->gdc_idx > 8) {
                svga->gdcreg[ega->gdc_idx] = val;
                return 1;
            }
            return 0;
        default:
            return 0;
    }
}

static int
ati_in(ega_core_t *ega, uint16_t addr, uint8_t *ret)
{
    svga_t *svga = &ega->svga;

    if (((addr & 0x3f0) == 0x3b0) || ((addr & 0x3f0) == 0x3d0)) {
        if ((svga->miscout & 1) != ((addr & 0x40) ? 1 : 0))
            return 0;
    }
    switch (addr) {
        case 0x1ce:
            *ret = ega->ati_idx;
            return 1;
        case 0x1cf:
            *ret = ega->ati_regs[ega->ati_idx];
            if (ega->ati_idx == 0xb7)
                *ret = (*ret & ~8) | (ati_eeprom_read(&ega->eeprom) ? 8 : 0);
            return 1;
        case 0x3b4:
        case 0x3d4:
            *ret = ega->crtc_idx;
            return 1;
        case 0x3b5:
        case 0x3d5:
            *ret = svga->crtc[ega->crtc_idx];
            return 1;
        case 0x3c0:
            *ret = svga->attraddr & 0x3f;
            return 1;
        case 0x3c1:
            *ret = svga->attrregs[svga->attraddr & 0x1f];
            return 1;
        case 0x3c4:
            *ret = svga->seqaddr;
            return 1;
        case 0x3c5:
            *ret = (svga->seqaddr <= 4) ? svga->seqregs[svga->seqaddr] : ega->seq_ext[svga->seqaddr & 7];
            return 1;
        case 0x3cc:
            *ret = svga->miscout;
            return 1;
        case 0x3ce:
            *ret = ega->gdc_idx;
            return 1;
        case 0x3cf:
            *ret = svga->gdcreg[ega->gdc_idx];
            return 1;
        default:
            return 0;
    }
}

void
ega_core_out(uint16_t addr, uint8_t val, void *priv)
{
    ega_core_t *ega = (ega_core_t *) priv;

    if ((ega->card == EGA_SUPEREGA) || (ega->card == EGA_ATI800P))
        vgacore_invalidate(&ega->svga); /* the card's own registers may change the picture */
    if (ega->card == EGA_SUPEREGA) {
        /* The CRTC answers at 3x0-3x7: A1 and A2 are not decoded [p27]. */
        if ((((addr & 0x3f8) == 0x3b0) || ((addr & 0x3f8) == 0x3d0)))
            addr = (addr & ~7) | 4 | (addr & 1);
        if (sega_out(ega, addr, val))
            return;
    } else if ((ega->card == EGA_ATI800P) && ati_out(ega, addr, val))
        return;
    if (ega->card == EGA_COMPAQ) {
        switch (addr) {
            case 0x3c6:
                ega->cpq_ctl = val;
                return;
            case 0x0084:
            case 0x07c6:
            case 0x0bc6:
            case 0x0fc6:
                return;
            default:
                break;
        }
    }
    vgacore_out(addr, val, &ega->svga);
}

uint8_t
ega_core_in(uint16_t addr, void *priv)
{
    ega_core_t *ega = (ega_core_t *) priv;
    uint8_t     ret;

    if (ega->card == EGA_SUPEREGA) {
        if ((((addr & 0x3f8) == 0x3b0) || ((addr & 0x3f8) == 0x3d0)))
            addr = (addr & ~7) | 4 | (addr & 1);
        if (sega_in(ega, addr, &ret))
            return ret;
    } else if ((ega->card == EGA_ATI800P) && ati_in(ega, addr, &ret))
        return ret;
    if (ega->card == EGA_COMPAQ) {
        switch (addr) {
            case 0x3c6:
                return ega->cpq_ctl;
            case 0x07c6:
            case 0x0fc6:
                return 0xfd; /* EGA modes supported */
            case 0x0bc6:
                return 0x01; /* monitor: Compaq Dual-Mode */
            case 0x0084:
                return 0xff;
            default:
                break;
        }
    }
    ret = vgacore_in(addr, &ega->svga);
    if (((ega->svga.miscout & 1) != 0) == (addr == 0x3da))
        ret = ega_pen_switch(addr, ret);
    return ret;
}

/* Make a card. A master of another card (JEGA's SuperEGA) has no ROM, no
   port handler and no configuration of its own: its owner routes the ports
   (ega_core_out/in) and gives the switches. */
static ega_core_t *
ega_core_make(const device_t *info, int card, int monitor_type, int mem, int master)
{
    ega_core_t *ega = calloc(1, sizeof(ega_core_t));
    vgacore_t  *c;
    int         switches;

    ega->card = card;
    if (master)
        goto no_rom;
    switch (ega->card) {
        case EGA_COMPAQ:
            rom_init(&ega->bios_rom, EGA_CPQ_ROM, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case EGA_ISKRA:
            rom_init_interleaved(&ega->bios_rom, EGA_ISKRA_ROM0, EGA_ISKRA_ROM1,
                                 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case EGA_TSENG:
            rom_init(&ega->bios_rom, EGA_TSENG_ROM, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case EGA_SUPEREGA:
            rom_init(&ega->bios_rom, EGA_SEGA_ROM, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case EGA_ATI800P:
            rom_init(&ega->bios_rom, EGA_ATI800_ROM, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            /* No switches: the card senses the monitor; an enhanced colour display. */
            monitor_type = 0x09;
            break;
        default:
            ega->card = EGA_IBM;
            rom_init(&ega->bios_rom, EGA_IBM_ROM, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
    }
    /* The dump is byte-reversed when the signature sits at the end. */
    if ((ega->bios_rom.rom[0x3ffe] == 0xaa) && (ega->bios_rom.rom[0x3fff] == 0x55)) {
        for (uint16_t i = 0; i < 0x2000; i++) {
            uint8_t t                     = ega->bios_rom.rom[i];
            ega->bios_rom.rom[i]          = ega->bios_rom.rom[0x3fff - i];
            ega->bios_rom.rom[0x3fff - i] = t;
        }
    }

no_rom:
    video_inform_card(&ega->svga.timing, &timing_ega_core,
                      ((ega->card == EGA_IBM) && !master) ? VIDEO_FLAG_TYPE_SEC : VIDEO_FLAG_TYPE_SPECIAL,
                      video_monitor_pending);

    /* IBM's as the second adapter, beside an MDA or a CGA: the other half of the switch table. */
    switches = monitor_type & 0x0f;
    if ((ega->card == EGA_IBM) && !master && (video_monitor_pending != video_primary_monitor)) {
        const int primary = video_get_primary_flags(machine, gfxcard[0]);

        switches = ega_secondary_switches(primary, monitor_type);
        if (primary == VIDEO_FLAG_TYPE_CGA) {
            if ((monitor_type & 0x0f) != 0x0b)
                monitor_type = 0x0b | (DISPLAY_WHITE << 4);
        } else if ((primary == VIDEO_FLAG_TYPE_MDA) && ((monitor_type & 0x0f) == 0x0b))
            monitor_type = 0x09;
    }

    if ((mem < 64) || (mem > 256))
        mem = 256;
    svga_init(info, &ega->svga, ega, mem << 10, NULL, ega_core_in, ega_core_out, NULL, NULL);
    ega->svga.bpp     = 8;
    ega->svga.miscout = 0;

    vgacore_init(&ega->svga, VGACORE_EGA | ((ega->card == EGA_ATI800P) ? VGACORE_BLANK_CLIP : 0));
    c       = ega->svga.vgacore;
    c->card = ega;
    c->pen_pos = ega_pen_pos;
    c->pen_lit = ega_pen_lit;

    /* SW1-SW4 (1 = open); the high nibble is the monochrome phosphor. */
    c->ega_switches = switches;
    switch (monitor_type & 0x0f) {
        case 0x0b:
            c->ega_monitor = VGACORE_MON_MD;
            switch (monitor_type >> 4) {
                case DISPLAY_GREEN:
                    c->mono_color = 1;
                    break;
                case DISPLAY_AMBER:
                    c->mono_color = 2;
                    break;
                default:
                    c->mono_color = 0;
                    break;
            }
            break;
        case 0x06:
        case 0x07:
            c->ega_monitor = VGACORE_MON_CD;
            break;
        default:
            c->ega_monitor = VGACORE_MON_ECD;
            break;
    }
    /* The adapter's own copy of the switches, for other code that reads it. */
    egaswitches = switches;

    if (!master)
        io_sethandler(0x03a0, 0x0040, ega_core_in, NULL, NULL, ega_core_out, NULL, NULL, ega);

    if (ega->card == EGA_COMPAQ) {
        ega->cpq_ctl = 0x21;
        c->clock_hz  = cpq_clock_hz;
        mem_mapping_set_handler(&ega->svga.mapping, cpq_read, cpq_readw, NULL,
                                vgacore_write, vgacore_writew, NULL);
        io_sethandler(0x0084, 0x0001, ega_core_in, NULL, NULL, ega_core_out, NULL, NULL, ega);
        io_sethandler(0x07c6, 0x0001, ega_core_in, NULL, NULL, ega_core_out, NULL, NULL, ega);
        io_sethandler(0x0bc6, 0x0001, ega_core_in, NULL, NULL, ega_core_out, NULL, NULL, ega);
        io_sethandler(0x0fc6, 0x0001, ega_core_in, NULL, NULL, ega_core_out, NULL, NULL, ega);
    } else if (ega->card == EGA_SUPEREGA) {
        c->clock_hz       = sega_clock_hz;
        c->timing_hook    = sega_timing_hook;
        ega->svga.crtc[0xf9] = 0xa0; /* alternate read select and horizontal double off at reset [p39] */
    } else if (ega->card == EGA_ATI800P) {
        c->clock_hz    = ati_clock_hz;
        io_sethandler(0x01ce, 0x0002, ega_core_in, NULL, NULL, ega_core_out, NULL, NULL, ega);
        ati_eeprom_load(&ega->eeprom, "egawonder800p.nvr", 0);
        ati_eeprom_ega800p_monitor(&ega->eeprom, device_get_config_int("monitor"));
    }

    vgacore_recalctimings(&ega->svga);
    return ega;
}

void *
ega_core_init(const device_t *info)
{
    return ega_core_make(info, info->local, device_get_config_int("monitor_type"),
                         device_get_config_int("memory"), 0);
}

void *
ega_core_create_master(const device_t *info, int card, int monitor_type)
{
    return ega_core_make(info, card, monitor_type, 256, 1);
}

svga_t *
ega_core_svga(void *priv)
{
    return &((ega_core_t *) priv)->svga;
}

void
ega_core_close(void *priv)
{
    ega_core_t *ega = (ega_core_t *) priv;

    vgacore_close(&ega->svga);
    svga_close(&ega->svga);
    free(ega);
}

void
ega_core_speed_changed(void *priv)
{
    ega_core_t *ega = (ega_core_t *) priv;

    vgacore_recalctimings(&ega->svga);
}
