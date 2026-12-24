/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Sega/IBM Teradrive's "bus switch", the IBM 79F2661: ports
 *          1160h-1167h and an 8 KB window that shows the PC either a page
 *          of the 512 KB ROM (Kanji font, ROM disk, Mega Drive firmware) or
 *          of the 68000's address space.
 *
 *          Registers after Michael Pavone's hardware notes
 *          (retrodev.com/blastem, TeradriveHardwareNotes) and the BIOS.
 *
 *          Behind it is the Mega Drive (blastem/).  It runs from its
 *          cartridge, by itself: the 68000 cannot reach the PC yet, nor the
 *          PC the Mega Drive.  Its own firmware does not run either: giving
 *          it the bus returns at once, with what it leaves behind for the PC
 *          (tera_firmware()), and the 68000's address space reads as a
 *          machine with no cartridge and nobody at the pads.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/cartridge.h>
#include <beige/gameport.h>
#include <beige/keyboard.h>
#include <beige/nvr.h>
#include <beige/path.h>
#include <beige/plat.h>
#include <beige/sound.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/teradrive.h>
#include <beige/plat_unused.h>
#include "blastem/megadrive.h"

#define TERA_ROM_SIZE     0x80000
#define TERA_WINDOW_SIZE  0x2000

/* 1163h */
#define TERA_CTL_WINDOW   0x01 /* the window is there */
#define TERA_CTL_68K      0x02 /* it shows the 68000's side, not the ROM */
#define TERA_CTL_RO       0x30 /* the 68000's two handshake bits */

/* 1164h */
#define TERA_SW_68K       0x01 /* the 68000 has the bus */
#define TERA_SW_CART      0x02 /* its cartridge is at 0, not the firmware */
#define TERA_SW_VIDEO     0x04 /* the monitor shows the Mega Drive */
#define TERA_SW_BOTH      0x08 /* with the bit above: both processors run */
#define TERA_SW_TOP       0x80 /* the PC cannot clear it */

/* 1165h */
#define TERA_ST_PC_BOOT   0x01 /* the front panel's MD/PC switch */
#define TERA_ST_RGB       0x04 /* the VIDEO/RGB switch */
#define TERA_ST_UNLOCKED  0x20 /* the 68000 wrote 'SEGA' to A14000h */

#define TERA_TICK         2000 /* us */
#define TERA_SAVE_TICKS   500  /* cartridge RAM goes to its file this often */

typedef struct tera_bus_t {
    uint8_t rom_page; /* 1160h */
    uint8_t win_seg;  /* 1162h: 110xxxx0, the window's address >> 12 */
    uint8_t ctl;      /* 1163h */
    uint8_t sw;       /* 1164h */
    uint8_t md_page[2]; /* 1166h, 1167h: 68000 address >> 12 */
    uint8_t unlocked;

    uint8_t rom[TERA_ROM_SIZE];

    mem_mapping_t window;

    megadrive_t *md;
    int          md_running;
    int          md_video;
    int          pc_boot;      /* the MD/PC switch */
    int          keyboard_pad;
    int          pad_buttons;  /* what is plugged in, -1: not yet known */
    int          save_ticks;
    uint64_t     md_us;        /* time since it started... */
    uint64_t     md_cycles;    /* ...and how much of it the 68000 has had */
    pc_timer_t   md_timer;
    char         save_fn[1024];
} tera_bus_t;

#ifdef ENABLE_TERADRIVE_LOG
int teradrive_do_log = ENABLE_TERADRIVE_LOG;

static void
tera_log(const char *fmt, ...)
{
    va_list ap;

    if (teradrive_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tera_log(fmt, ...)
#endif

/* The cartridge's battery-backed RAM is a file in the machine's nvr folder,
   with the cartridge's name. */
static void
tera_save_load(tera_bus_t *dev)
{
    uint8_t *data;
    int      dirty;
    uint32_t size = megadrive_save_ram(dev->md, &data, &dirty);
    char     name[512];
    char    *ext;
    FILE    *fp;

    dev->save_fn[0] = 0x00;
    if (size == 0)
        return;

    snprintf(name, sizeof(name) - 4, "%s", path_get_filename(cart_fns[0]));
    ext = strrchr(name, '.');
    if (ext == NULL)
        ext = name + strlen(name);
    strcpy(ext, ".srm");
    snprintf(dev->save_fn, sizeof(dev->save_fn), "%s", nvr_path(name));

    fp = plat_fopen(dev->save_fn, "rb");
    if (fp != NULL) {
        if (fread(data, 1, size, fp) != size)
            pclog("Teradrive: %s is too short\n", dev->save_fn);
        fclose(fp);
    }
}

static void
tera_save_store(tera_bus_t *dev)
{
    uint8_t *data;
    int      dirty;
    uint32_t size = megadrive_save_ram(dev->md, &data, &dirty);
    FILE    *fp;

    if (!dirty || (size == 0) || (dev->save_fn[0] == 0x00))
        return;

    fp = plat_fopen(dev->save_fn, "wb");
    if ((fp == NULL) || (fwrite(data, 1, size, fp) != size))
        pclog("Teradrive: could not write %s\n", dev->save_fn);
    if (fp != NULL)
        fclose(fp);
}

/* Up to two control pads.  Without one chosen as the joystick there is one of
   three buttons, as in the Teradrive's box. */
static void
tera_pads(tera_bus_t *dev)
{
    static const uint16_t bits[8] = { MD_A, MD_B, MD_C, MD_START, MD_X, MD_Y, MD_Z, MD_MODE };
    static const struct {
        uint16_t key;
        uint16_t button;
    } keys[] = {
        { 0x148, MD_UP }, { 0x150, MD_DOWN }, { 0x14b, MD_LEFT }, { 0x14d, MD_RIGHT },
        { 0x02c, MD_A },  { 0x02d, MD_B },    { 0x02e, MD_C },    { 0x01c, MD_START },
        { 0x01e, MD_X },  { 0x01f, MD_Y },    { 0x020, MD_Z },    { 0x010, MD_MODE }
    };
    const int buttons = joystick_get_md_buttons(joystick_type[0]);

    if (buttons != dev->pad_buttons) {
        dev->pad_buttons = buttons;
        megadrive_pad_type(dev->md, 0, (buttons == 6) ? MD_PAD_6BUTTON : MD_PAD_3BUTTON);
        megadrive_pad_type(dev->md, 1, (buttons == 6) ? MD_PAD_6BUTTON : (buttons ? MD_PAD_3BUTTON : MD_PAD_NONE));
    }

    for (int pad = 0; pad < 2; pad++) {
        uint16_t pressed = 0;

        if (buttons && JOYSTICK_PRESENT(0, pad)) {
            const joystick_state_t *joy = &joystick_state[0][pad];

            if (joy->axis[0] < -16383)
                pressed |= MD_LEFT;
            else if (joy->axis[0] > 16383)
                pressed |= MD_RIGHT;
            if (joy->axis[1] < -16383)
                pressed |= MD_UP;
            else if (joy->axis[1] > 16383)
                pressed |= MD_DOWN;
            if (joy->pov[0] >= 0) {
                /* Eight directions, clockwise from up */
                static const uint8_t dirs[8] = { MD_UP, MD_UP | MD_RIGHT, MD_RIGHT, MD_RIGHT | MD_DOWN,
                                                 MD_DOWN, MD_DOWN | MD_LEFT, MD_LEFT, MD_LEFT | MD_UP };

                pressed |= dirs[(((joy->pov[0] % 360) * 2 + 45) / 90) & 7];
            }
            for (int i = 0; i < ((buttons == 6) ? 8 : 4); i++) {
                if (joy->button[i])
                    pressed |= bits[i];
            }
        }

        if ((pad == 0) && dev->keyboard_pad && dev->md_video) {
            for (size_t i = 0; i < (sizeof(keys) / sizeof(keys[0])); i++) {
                if (keyboard_recv(keys[i].key))
                    pressed |= keys[i].button;
            }
        }

        /* The pad's rocker cannot press both ways. */
        if ((pressed & (MD_UP | MD_DOWN)) == (MD_UP | MD_DOWN))
            pressed &= ~(MD_UP | MD_DOWN);
        if ((pressed & (MD_LEFT | MD_RIGHT)) == (MD_LEFT | MD_RIGHT))
            pressed &= ~(MD_LEFT | MD_RIGHT);

        megadrive_pad(dev->md, pad, pressed);
    }
}

/* A picture from the VDP, every pixel twice in both directions; of an
   interlaced one, every other line. */
static void
tera_frame(const megadrive_frame_t *frame, void *priv)
{
    const tera_bus_t *dev  = (tera_bus_t *) priv;
    monitor_t        *mon  = svga_get_pri()->monitor;
    const int         left = enable_overscan ? 0 : frame->x;
    const int         top  = enable_overscan ? 0 : frame->y;
    const int         w    = enable_overscan ? frame->width : frame->w;
    const int         h    = enable_overscan ? frame->height : frame->h;

    if (!dev->md_video || (w <= 0) || (h <= 0))
        return;

    video_wait_for_buffer_monitor(mon);
    for (int y = 0; y < h; y++) {
        const uint32_t *in  = &frame->pixels[((top + y) * frame->pitch) + left];
        uint32_t       *out = mon->target_buffer->line[(y * 2) + (frame->interlace ? frame->field : 0)];

        for (int x = 0; x < w; x++)
            out[x * 2] = out[(x * 2) + 1] = in[x];
        if (!frame->interlace)
            memcpy(mon->target_buffer->line[(y * 2) + 1], out, w * 2 * sizeof(uint32_t));
    }

    if ((mon->mon_xsize != (w * 2)) || (mon->mon_ysize != (h * 2)) || video_force_resize_get_monitor(mon)) {
        mon->mon_xsize = w * 2;
        mon->mon_ysize = h * 2;
        set_screen_size_monitor(mon->mon_xsize, mon->mon_ysize, mon);
        if (video_force_resize_get_monitor(mon))
            video_force_resize_set_monitor(0, mon);
    }
    video_blit_memtoscreen_monitor(0, 0, mon->mon_xsize, mon->mon_ysize, mon);
    frames++;

    mon->mon_res_x = frame->w;
    mon->mon_res_y = frame->interlace ? (frame->h * 2) : frame->h;
    mon->mon_bpp   = 9;
}

/* Bring the Mega Drive up to that many us after its start. */
static void
tera_md_run(tera_bus_t *dev, uint64_t us)
{
    const uint64_t cycles = (us * MD_CLOCK) / 1000000;

    if (cycles > dev->md_cycles) {
        const uint32_t todo = (uint32_t) (cycles - dev->md_cycles);

        dev->md_cycles = cycles;
        megadrive_run(dev->md, todo);
    }
}

static void
tera_md_tick(void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    timer_advance_u64(&dev->md_timer, TERA_TICK * TIMER_USEC);

    dev->md_us += TERA_TICK;
    tera_pads(dev);
    tera_md_run(dev, dev->md_us);

    if (++dev->save_ticks >= TERA_SAVE_TICKS) {
        dev->save_ticks = 0;
        tera_save_store(dev);
    }
}

static void
tera_md_sound(int32_t *buffer, uint16_t len, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    if (!dev->md_running)
        return;

    tera_md_run(dev, dev->md_us + TERA_TICK - (uint64_t) timer_get_remaining_us(&dev->md_timer));
    megadrive_sound(dev->md, buffer, len);
}

static void
tera_md_stop(tera_bus_t *dev)
{
    if (!dev->md_running)
        return;

    tera_log("Teradrive: Mega Drive stopped\n");
    dev->md_running = 0;
    timer_disable(&dev->md_timer);
    tera_save_store(dev);
}

/* The 68000 leaves its reset, with the cartridge at 0. */
static void
tera_md_start(tera_bus_t *dev)
{
    uint32_t       size;
    const uint8_t *image = cart_get_image(0, &size);

    if (dev->md_running)
        return;

    if (!megadrive_cart(dev->md, image, size))
        pclog("Teradrive: no memory for the cartridge\n");
    tera_save_load(dev);
    tera_log("Teradrive: Mega Drive started, %u bytes of cartridge\n", size);

    dev->md_running  = 1;
    dev->pad_buttons = -1;
    dev->save_ticks  = 0;
    dev->md_cycles   = 0;
    /* A little ahead, so that the sound never comes up short. */
    dev->md_us = 1000;
    tera_pads(dev);
    tera_md_run(dev, dev->md_us);
    timer_set_delay_u64(&dev->md_timer, TERA_TICK * TIMER_USEC);
}

static void
tera_md_video(tera_bus_t *dev, int on)
{
    svga_t    *svga = svga_get_pri();
    monitor_t *mon;

    /* The switch is behind the VGA on the board. */
    if ((on == dev->md_video) || (gfxcard[0] != VID_INTERNAL) || (svga == NULL))
        return;

    tera_log("Teradrive: monitor on the %s\n", on ? "Mega Drive" : "VGA");
    mon           = svga->monitor;
    dev->md_video = on;
    svga_set_override(svga, on);

    /* Nothing replaces the VGA's picture until the 68000 runs. */
    if (on && (mon->mon_xsize > 0) && (mon->mon_ysize > 0)) {
        video_wait_for_buffer_monitor(mon);
        for (int y = 0; (y < mon->mon_ysize) && (y < mon->target_buffer->h); y++)
            memset(mon->target_buffer->line[y], 0, MIN(mon->mon_xsize, mon->target_buffer->w) * sizeof(uint32_t));
        video_blit_memtoscreen_monitor(0, 0, mon->mon_xsize, mon->mon_ysize, mon);
    }
}

static uint32_t
tera_md_addr(const tera_bus_t *dev, uint32_t addr)
{
    return ((uint32_t) dev->md_page[1] << 20) | ((uint32_t) dev->md_page[0] << 12) | (addr & (TERA_WINDOW_SIZE - 1));
}

static uint8_t
tera_md_read(uint32_t addr)
{
    if (addr == 0xa10001)
        return 0x20; /* Japanese, 60 Hz, no Mega-CD, first version */
    if ((addr >= 0xa10002) && (addr <= 0xa10007))
        return 0x7f; /* no button pressed */
    if ((addr & 0xffff00) == 0xa11100)
        return 0x00; /* the Z80's bus is granted */
    if ((addr & 0xffe000) == 0xa04000)
        return 0x00; /* the YM3438 is not busy */

    return 0xff;
}

static uint8_t
tera_window_read(uint32_t addr, void *priv)
{
    const tera_bus_t *dev = (tera_bus_t *) priv;
    uint8_t           ret;

    if (!(dev->ctl & TERA_CTL_68K))
        return dev->rom[((dev->rom_page << 13) | (addr & (TERA_WINDOW_SIZE - 1))) & (TERA_ROM_SIZE - 1)];

    ret = tera_md_read(tera_md_addr(dev, addr));
    tera_log("Teradrive: 68000 side read %06X = %02X\n", tera_md_addr(dev, addr), ret);

    return ret;
}

static void
tera_window_write(uint32_t addr, uint8_t val, void *priv)
{
    const tera_bus_t *dev = (tera_bus_t *) priv;

    if (dev->ctl & TERA_CTL_68K)
        tera_log("Teradrive: 68000 side write %06X = %02X\n", tera_md_addr(dev, addr), val);
}

static void
tera_window_recalc(tera_bus_t *dev)
{
    if (dev->ctl & TERA_CTL_WINDOW)
        mem_mapping_set_addr(&dev->window, (uint32_t) dev->win_seg << 12, TERA_WINDOW_SIZE);
    else
        mem_mapping_disable(&dev->window);
}

/* The PC asks for the Mega Drive by giving the address of Sega's licence text
   in its own memory, >> 12.  The firmware looks at every even address from
   there: 640 KB from 0, 8 KB below A0000h and FE0000h, otherwise 16 KB. */
static int
tera_licensed(uint16_t page)
{
    static const char text[] = "PRODUCED BY OR UNDER LICENSE FROM SEGA ENTERPRISES Ltd.";
    uint32_t          base   = (uint32_t) page << 12;
    uint32_t          len    = 0x4000;

    if (page == 0x000)
        len = 0xa0000;
    else if ((page == 0x09e) || (page == 0xfde))
        len = 0x2000;

    for (uint32_t i = 0; i < len; i += 2) {
        uint32_t c = 0;

        while ((c < sizeof(text)) && (mem_readb_phys(base + i + c) == (uint8_t) text[c]))
            c++;
        if (c == sizeof(text))
            return 1;
    }

    return 0;
}

/* The 68000 started from the ROM's page 21h, for as long as there is none:
   what its firmware does for the PC before it gives the bus back. */
static void
tera_firmware(tera_bus_t *dev)
{
    uint16_t page = ((dev->md_page[1] << 8) | dev->md_page[0]) & 0x0ffe;

    /* A0h-FEh and FE0h-FFEh are commands: reset the hardware, show the logo,
       run a program in work RAM.  They all leave it locked. */
    if ((page < 0x0a0) || ((page >= 0x100) && (page < 0xfe0)))
        dev->unlocked = tera_licensed(page);
    else
        dev->unlocked = 0;

    tera_log("Teradrive: 68000 started with %03X, %s\n", page, dev->unlocked ? "unlocked" : "locked");
}

static uint8_t
tera_bus_in(uint16_t port, void *priv)
{
    const tera_bus_t *dev = (tera_bus_t *) priv;

    switch (port & 7) {
        case 0:
            return dev->rom_page;
        case 2:
            return dev->win_seg;
        case 3:
            return dev->ctl;
        case 4:
            return dev->sw;
        case 5:
            return (dev->pc_boot ? TERA_ST_PC_BOOT : 0) | TERA_ST_RGB | (dev->unlocked ? TERA_ST_UNLOCKED : 0);
        case 6:
        case 7:
            return dev->md_page[port & 1];
        default:
            return 0xff;
    }
}

static void
tera_bus_out(uint16_t port, uint8_t val, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    tera_log("Teradrive: out %04X = %02X\n", port, val);

    switch (port & 7) {
        case 0:
            dev->rom_page = val;
            break;
        case 2:
            dev->win_seg = (val & 0x1e) | 0xc0;
            tera_window_recalc(dev);
            break;
        case 3:
            dev->ctl = (val & ~TERA_CTL_RO) | (dev->ctl & TERA_CTL_RO);
            tera_window_recalc(dev);
            break;
        case 4:
            dev->sw = val | (dev->sw & TERA_SW_TOP);
            /* With the cartridge at 0 nothing gives the bus back; the BIOS
               waits for ever after asking for that. */
            if (dev->sw & TERA_SW_68K) {
                if (dev->sw & TERA_SW_CART)
                    tera_md_start(dev);
                else {
                    tera_firmware(dev);
                    dev->sw &= ~TERA_SW_68K;
                }
            } else
                tera_md_stop(dev);
            tera_md_video(dev, !!(dev->sw & TERA_SW_VIDEO));
            break;
        case 6:
            dev->md_page[0] = val & 0xfe;
            break;
        case 7:
            dev->md_page[1] = val & 0x0f;
            break;
        default:
            break;
    }
}

static void
tera_bus_reset(void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    dev->rom_page   = 0x00;
    dev->win_seg    = 0xce;
    dev->ctl        = 0x00;
    dev->sw         = TERA_SW_TOP;
    dev->md_page[0] = 0x00;
    dev->md_page[1] = 0x00;
    dev->unlocked   = 0;

    tera_md_stop(dev);
    tera_md_video(dev, 0);

    tera_window_recalc(dev);
}

static void
tera_bus_close(void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    tera_md_stop(dev);
    megadrive_close(dev->md);
    free(dev);
}

static void *
tera_bus_init(UNUSED(const device_t *info))
{
    tera_bus_t *dev = (tera_bus_t *) calloc(1, sizeof(tera_bus_t));
    FILE       *fp  = rom_fopen(TERADRIVE_ROM, "rb");

    /* The chip on the board holds 512 KB; the image is a 1 MB one, of which
       the lower half is the chip's. */
    memset(dev->rom, 0xff, sizeof(dev->rom));
    if (fp != NULL) {
        if (fread(dev->rom, 1, sizeof(dev->rom), fp) != sizeof(dev->rom))
            pclog("Teradrive: %s is too short\n", TERADRIVE_ROM);
        fclose(fp);
    }

    mem_mapping_add(&dev->window, 0xce000, TERA_WINDOW_SIZE,
                    tera_window_read, NULL, NULL,
                    tera_window_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, dev);

    dev->pc_boot      = device_get_config_int("panel_switch");
    dev->keyboard_pad = device_get_config_int("keyboard_pad");
    dev->md           = megadrive_init(SOUND_FREQ, tera_frame, dev);
    if (dev->md == NULL)
        fatal("Teradrive: no memory for the Mega Drive\n");
    timer_add(&dev->md_timer, tera_md_tick, dev, 0);
    sound_source_set_label(sound_source_add_stream(I_NORMAL, tera_md_sound, dev), "Mega Drive");

    tera_bus_reset(dev);

    io_sethandler(0x1160, 0x0008, tera_bus_in, NULL, NULL, tera_bus_out, NULL, NULL, dev);

    return dev;
}

// clang-format off
static const device_config_t tera_bus_config[] = {
    {
        .name           = "panel_switch",
        .description    = "Start as",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "PC",         .value = 1 },
            { .description = "Mega Drive", .value = 0 },
            { .description = ""                       }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "keyboard_pad",
        .description    = "Keyboard as Mega Drive control pad 1 (arrows, Z X C, A S D, Enter)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t teradrive_bus_switch_device = {
    .name          = "IBM 79F2661 (Teradrive bus switch)",
    .internal_name = "teradrive_bus_switch",
    .flags         = 0,
    .local         = 0,
    .init          = tera_bus_init,
    .close         = tera_bus_close,
    .reset         = tera_bus_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tera_bus_config
};
