/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The IBM Enhanced Graphics Adapter on the VGA/EGA core
 *          (vid_vga_core.c). The device itself, its options and its
 *          internal name are vid_ega.c's ega_device, which comes here
 *          unless BEIGE_VGA_LEGACY_CORE=1 asks for the old emulation.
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

extern int egaswitches; /* vid_ega.c */

#define EGA_IBM_ROM "roms/video/ega/ibm_6277356_ega_card_u44_27128.bin"

static video_timings_t timing_ega_core = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };

typedef struct ega_core_t {
    svga_t svga;
    rom_t  bios_rom;
} ega_core_t;

static void
ega_core_out(uint16_t addr, uint8_t val, void *priv)
{
    ega_core_t *ega = (ega_core_t *) priv;

    vgacore_out(addr, val, &ega->svga);
}

static uint8_t
ega_core_in(uint16_t addr, void *priv)
{
    ega_core_t *ega = (ega_core_t *) priv;

    return vgacore_in(addr, &ega->svga);
}

void *
ega_core_init(const device_t *info)
{
    ega_core_t *ega = calloc(1, sizeof(ega_core_t));
    vgacore_t  *c;
    int         monitor_type = device_get_config_int("monitor_type");
    int         mem          = device_get_config_int("memory");

    (void) info;

    rom_init(&ega->bios_rom, EGA_IBM_ROM, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    /* The dump is byte-reversed when the signature sits at the end. */
    if ((ega->bios_rom.rom[0x3ffe] == 0xaa) && (ega->bios_rom.rom[0x3fff] == 0x55)) {
        for (uint16_t i = 0; i < 0x2000; i++) {
            uint8_t t                     = ega->bios_rom.rom[i];
            ega->bios_rom.rom[i]          = ega->bios_rom.rom[0x3fff - i];
            ega->bios_rom.rom[0x3fff - i] = t;
        }
    }

    video_inform_card(&ega->svga.timing, &timing_ega_core, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    if ((mem < 64) || (mem > 256))
        mem = 256;
    svga_init(info, &ega->svga, ega, mem << 10, NULL, ega_core_in, ega_core_out, NULL, NULL);
    ega->svga.bpp     = 8;
    ega->svga.miscout = 0;

    vgacore_init(&ega->svga, VGACORE_EGA);
    c = ega->svga.vgacore;

    /* SW1-SW4 (1 = open); the high nibble is the monochrome phosphor. */
    c->ega_switches = monitor_type & 0x0f;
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
    egaswitches = monitor_type & 0x0f;

    io_sethandler(0x03a0, 0x0040, ega_core_in, NULL, NULL, ega_core_out, NULL, NULL, ega);

    vgacore_recalctimings(&ega->svga);
    return ega;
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
