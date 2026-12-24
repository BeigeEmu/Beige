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
 *          Behind it is the Mega Drive (blastem/).  One side runs at a time:
 *          setting bit 0 of 1164h stops the 286 and lets the 68000 out of its
 *          reset, and the 68000 gives the bus back by clearing it.  It starts
 *          from the ROM's page 21h, Sega's firmware, or from the cartridge.
 *          The PC drives the Mega Drive's chips through the window while the
 *          68000 is in reset.  While the 68000 has the bus, the PC's ports
 *          are at AF0000h for it and the PC's memory at B00000h, for the
 *          VDP's DMA as well; the 68000 then runs ahead, and the PC's time
 *          follows it access by access.  Both processors at the same time (bits 1 and 3) are
 *          not emulated.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/config.h>
#include <beige/ini.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/runctl.h>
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

/* AE0001h, the 68000's side of them */
#define TERA_MD_TO_PC     0x03 /* 1163h bits 5:4 */
#define TERA_MD_FROM_PC   0x0c /* 1163h bits 7:6 */
#define TERA_MD_PC_AT_0   0x80 /* the PC's memory instead of the firmware */

/* 1164h */
#define TERA_SW_68K       0x01 /* the 68000 has the bus */
#define TERA_SW_CART      0x02 /* its cartridge is at 0, not the firmware */
#define TERA_SW_VIDEO     0x04 /* the monitor shows the Mega Drive */
#define TERA_SW_BOTH      0x08 /* with the bit above: both processors run */
#define TERA_SW_TOP       0x80 /* the PC cannot clear it */

/* 1165h */
#define TERA_ST_PC_BOOT   0x01 /* the front panel's MD/PC switch */
#define TERA_ST_RGB       0x04 /* the VIDEO/RGB switch */
#define TERA_ST_TIMEOUT   0x08 /* nothing answered the PC on the 68000's bus */
#define TERA_ST_UNLOCKED  0x20 /* the 68000 wrote 'SEGA' to A14000h */

#define TERA_TICK         2000 /* us */
#define TERA_IO_WAIT      (3 * 7) /* what an 8-bit ISA port takes longer than memory: about 0.4 us; not measured */
#define TERA_SAVE_TICKS   500  /* cartridge RAM goes to its file this often */

typedef struct tera_bus_t {
    uint8_t rom_page; /* 1160h */
    uint8_t win_seg;  /* 1162h: 110xxxx0, the window's address >> 12 */
    uint8_t ctl;      /* 1163h */
    uint8_t sw;       /* 1164h */
    uint8_t md_page[2]; /* 1166h, 1167h: 68000 address >> 12 */
    uint8_t unlocked;
    uint8_t timeout;
    uint8_t  pc_dead; /* the 286's cycle there came back for the PC's own bus */
    uint32_t pc_addr; /* its address: the Z80 may ask for something meanwhile */
    uint8_t md_ctl;   /* AE0001h */
    uint8_t pc_bank;  /* AE0003h: what of the PC's memory is at B00000h, >> 20 */
    uint8_t md_free;  /* the 68000 is out of reset... */
    uint8_t both;     /* ...and the 286 runs too */
    uint8_t pc_cycle; /* one side is on the other's bus */
    uint8_t in_run;   /* inside megadrive_run() */
    uint8_t on_bus;   /* ...with the 286 held and nothing else going on */

    uint8_t rom[TERA_ROM_SIZE];

    mem_mapping_t window;

    megadrive_t *md;
    int          md_running;
    int          md_video;
    monitor_t   *tv;           /* on the VIDEO output, if there is one */
    int          keyboard_pad;
    int          pad_buttons;  /* what is plugged in, -1: not yet known */
    int          save_ticks;
    uint64_t     md_us;        /* time since it started... */
    uint64_t     md_cycles;    /* ...and how much of it the 68000 has had */
    pc_timer_t   md_timer;
    char         save_fn[1024];
} tera_bus_t;

static tera_bus_t *tera_held;

/* The MD/PC switch on the front panel: 1 = PC.  The user can throw it at any
   time, which resets the machine; the BIOS and the firmware then look at it. */
static atomic_int tera_panel_pc = 1;

/* The VIDEO/RGB switch on the back.  RGB: the VIDEO output has the Mega Drive's
   picture, whatever the VGA connector has.  VIDEO: it has the same picture as
   the VGA connector, and the BIOS sets video modes a TV can show. */
static atomic_int tera_back_rgb = 1;

/* Whether a TV is plugged into the VIDEO output */
static atomic_int tera_tv_there = 0;

/* BEIGE_TERADRIVE_LOG=1 logs the ports and who has the bus, 2 every access
   through the window to the 68000's side as well. */
static int teradrive_do_log = 0;

static void
tera_log_ex(int level, const char *fmt, ...)
{
    va_list ap;

    if (teradrive_do_log >= level) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#define tera_log(...) tera_log_ex(1, __VA_ARGS__)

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

        /* While the 286 runs, the keys are its own: Puzzle Construction draws on
           the Mega Drive and reads both the keyboard and the pads. */
        if ((pad == 0) && dev->keyboard_pad && dev->md_video && (dev->sw & TERA_SW_68K)) {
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
tera_draw(monitor_t *mon, const megadrive_frame_t *frame)
{
    const int left = enable_overscan ? 0 : frame->x;
    const int top  = enable_overscan ? 0 : frame->y;
    const int w    = enable_overscan ? frame->width : frame->w;
    const int h    = enable_overscan ? frame->height : frame->h;

    if ((w <= 0) || (h <= 0))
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

    mon->mon_res_x = frame->w;
    mon->mon_res_y = frame->interlace ? (frame->h * 2) : frame->h;
    mon->mon_bpp   = 9;
}

/* The VGA on the board, before the switch; not there when a card is used. */
static svga_t *
tera_vga(void)
{
    return (gfxcard[0] == VID_INTERNAL) ? svga_get_pri() : NULL;
}

static void
tera_frame(const megadrive_frame_t *frame, void *priv)
{
    const tera_bus_t *dev = (tera_bus_t *) priv;

    if (dev->md_video) {
        tera_draw(svga_get_pri()->monitor, frame);
        frames++;
    }
    /* On VIDEO the TV has what the VGA's monitor has, see tera_tv_source(). */
    if ((dev->tv != NULL) && (atomic_load(&tera_back_rgb) || ((tera_vga() == NULL) && (dev->sw & TERA_SW_VIDEO))))
        tera_draw(dev->tv, frame);
}

static void
tera_black(monitor_t *mon)
{
    if ((mon->mon_xsize <= 0) || (mon->mon_ysize <= 0))
        return;

    video_wait_for_buffer_monitor(mon);
    for (int y = 0; (y < mon->mon_ysize) && (y < mon->target_buffer->h); y++)
        memset(mon->target_buffer->line[y], 0, MIN(mon->mon_xsize, mon->target_buffer->w) * sizeof(uint32_t));
    video_blit_memtoscreen_monitor(0, 0, mon->mon_xsize, mon->mon_ysize, mon);
}

/* The TV is plugged in or taken away, at any time */
static void
tera_tv_plug(tera_bus_t *dev)
{
    const int there = atomic_load(&tera_tv_there);

    if (there && (dev->tv == NULL)) {
        dev->tv = video_monitor_create_named(VIDEO_MONITOR_VIDEO, TERADRIVE_TV_SETTINGS);
        video_monitor_set_name(dev->tv, TERADRIVE_TV_NAME);
        video_inform_card(NULL, NULL, VIDEO_FLAG_TYPE_SPECIAL, dev->tv);
    } else if (!there && (dev->tv != NULL)) {
        video_monitor_close(dev->tv);
        dev->tv = NULL;
    }
}

/* After a change of the switch on the back, or a reset */
static void
tera_tv_source(tera_bus_t *dev)
{
    svga_t *svga = tera_vga();

    if (dev->tv == NULL)
        return;

    if (svga != NULL)
        video_monitor_mirror(svga->monitor, atomic_load(&tera_back_rgb) ? NULL : dev->tv);
    if ((svga == NULL) || atomic_load(&tera_back_rgb)) {
        /* Until the Mega Drive's next picture */
        dev->tv->mon_interlace = 0;
        dev->tv->mon_dpms      = 0;
        video_force_resize_set_monitor(1, dev->tv);
        tera_black(dev->tv);
    }
}

/* Bring the Mega Drive up to that many cycles of its clock after its start.
   The PC's timers that the 68000 sets off by reaching for the PC find it
   running already; the next one does it. */
static void
tera_md_run(tera_bus_t *dev, uint64_t clocks)
{
    if ((clocks > dev->md_cycles) && !dev->in_run) {
        const uint32_t todo = (uint32_t) (clocks - dev->md_cycles);

        dev->md_cycles = clocks;
        dev->in_run    = 1;
        /* What it leaves is for later: the 68000 has let the 286 go meanwhile. */
        dev->md_cycles -= megadrive_run(dev->md, todo);
        dev->in_run = 0;
    }
}

/* The Mega Drive's time counts from its start, and at each tick of md_timer it
   is a round number of us. */
static uint64_t
tera_tick_clocks(const tera_bus_t *dev)
{
    return ((dev->md_us + TERA_TICK) * MD_CLOCK) / 1000000;
}

static double
tera_tsc_per_clock(void)
{
    return ((double) TIMER_USEC / 4294967296.0) * (1000000.0 / MD_CLOCK);
}

/* Where the 68000 is, in the PC's time */
static uint64_t
tera_md_time(tera_bus_t *dev)
{
    const int64_t left = (int64_t) (tera_tick_clocks(dev) - (dev->md_cycles + megadrive_ahead(dev->md)));

    return timer_get_ts_int(&dev->md_timer) - (int64_t) ((double) left * tera_tsc_per_clock());
}

/* Up to that time of the PC's */
static void
tera_md_run_to(tera_bus_t *dev, uint64_t when)
{
    const int64_t left = (int64_t) (timer_get_ts_int(&dev->md_timer) - when);

    tera_md_run(dev, tera_tick_clocks(dev) - (int64_t) ((double) left / tera_tsc_per_clock()));
}

static void
tera_md_sync(tera_bus_t *dev)
{
    if (dev->md_running)
        tera_md_run_to(dev, tsc);
}

/* The 286 is off the bus: the 68000 runs ahead of the PC, whose time follows
   when the 68000 needs it. */
static uint64_t
tera_hold_run(void)
{
    tera_bus_t *dev = tera_held;

    if ((dev == NULL) || !dev->md_running)
        return timer_target;

    if (tera_md_time(dev) <= tsc) {
        dev->on_bus = 1;
        tera_md_run_to(dev, tsc + ((TERA_TICK * TIMER_USEC) >> 32));
        dev->on_bus = 0;
    }

    return tera_md_time(dev);
}

static void
tera_md_tick(void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    timer_advance_u64(&dev->md_timer, TERA_TICK * TIMER_USEC);

    dev->md_us += TERA_TICK;
    tera_pads(dev);
    tera_md_run(dev, (dev->md_us * MD_CLOCK) / 1000000);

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

    tera_md_sync(dev);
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

/* The Mega Drive runs from the first time its 68000 may. */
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
    tera_md_run(dev, (dev->md_us * MD_CLOCK) / 1000000);
    timer_set_delay_u64(&dev->md_timer, TERA_TICK * TIMER_USEC);
}

static void
tera_md_video(tera_bus_t *dev, int on)
{
    svga_t *svga = tera_vga();

    /* The switch is behind the VGA on the board. */
    if ((on == dev->md_video) || (svga == NULL))
        return;

    tera_log("Teradrive: monitor on the %s\n", on ? "Mega Drive" : "VGA");
    dev->md_video = on;
    svga_set_override(svga, on);

    /* Nothing replaces the VGA's picture until the 68000 runs. */
    if (on)
        tera_black(svga->monitor);
}

/* Both processors run: 1164h has the cartridge at 0 and bit 3 set, whatever bit 0
   says.  Between the two there are then only the handshake bits. */
static int
tera_both(const tera_bus_t *dev)
{
    return (dev->sw & (TERA_SW_CART | TERA_SW_BOTH)) == (TERA_SW_CART | TERA_SW_BOTH);
}

/* The 68000 is out of reset: nobody else can use its bus. */
static int
tera_md_busy(const tera_bus_t *dev)
{
    return !dev->md_running || dev->pc_cycle || (dev->sw & TERA_SW_68K) || tera_both(dev);
}

static uint32_t
tera_md_addr(const tera_bus_t *dev, uint32_t addr)
{
    return ((uint32_t) dev->md_page[1] << 20) | ((uint32_t) dev->md_page[0] << 12) | (addr & (TERA_WINDOW_SIZE - 1));
}

static uint8_t
tera_rom_read(const tera_bus_t *dev, uint32_t addr)
{
    return dev->rom[((dev->rom_page << 13) | (addr & (TERA_WINDOW_SIZE - 1))) & (TERA_ROM_SIZE - 1)];
}

/* So many of the 286's clocks in the Mega Drive's */
static uint32_t
tera_md_clocks(int clocks)
{
    return (uint32_t) (((uint64_t) clocks * MD_CLOCK) / cpu_s->rspeed);
}

/* The 286 waits this long for an answer before 1165h bit 3 is set, in clocks of
   the 68000 (8.3 us).  Nobody has published the real figure.  It cannot be much
   shorter, as the VDP can keep a cycle waiting for several us when its FIFO is
   full, nor longer than the 15.6 us between two refreshes of the ISA bus. */
#define TERA_TIMEOUT_CLOCKS 64

/* The 286 is held until the other side is done with its cycle. */
static void
tera_md_wait(uint32_t wait)
{
    cycles -= (int) (((uint64_t) wait * cpu_s->rspeed) / MD_CLOCK);
}

/* Nothing answered. */
static void
tera_md_timeout(tera_bus_t *dev)
{
    tera_md_wait(TERA_TIMEOUT_CLOCKS * 7);
    dev->timeout = 1;
}

/* A cycle of the PC's on the 68000's bus, in the PC's byte order: its even
   bytes are the upper half of the 68000's words.  Locked, nothing answers. */
static uint16_t
tera_md_read(tera_bus_t *dev, uint32_t addr, int word)
{
    uint16_t ret  = 0xffff;
    uint32_t wait = 0;
    int      ok   = 0;

    addr = tera_md_addr(dev, addr);
    if (dev->unlocked && !tera_md_busy(dev)) {
        tera_md_sync(dev);
        dev->pc_cycle = 1;
        dev->pc_dead  = 0;
        dev->pc_addr  = addr;
        ok            = megadrive_bus_read(dev->md, addr, word, &ret, &wait);
        dev->pc_cycle = 0;
        if (dev->pc_dead)
            ok = 0;
        if (ok)
            tera_md_wait(wait);
        if (word)
            ret = (ret << 8) | (ret >> 8);
    }
    if (!ok) {
        ret = 0xffff;
        tera_md_timeout(dev);
    }
    tera_log_ex(2, "Teradrive: %04X:%04X read %06X%s = %04X%s\n", CS, cpu_state.oldpc, addr, word ? ".w" : "",
                word ? ret : (ret & 0xff), ok ? "" : ", nothing there");

    return ret;
}

static void
tera_md_write(tera_bus_t *dev, uint32_t addr, uint16_t val, int word)
{
    uint32_t wait = 0;
    int      ok   = 0;

    addr = tera_md_addr(dev, addr);
    if (dev->unlocked && !tera_md_busy(dev)) {
        tera_md_sync(dev);
        dev->pc_cycle = 1;
        dev->pc_dead  = 0;
        dev->pc_addr  = addr;
        ok            = megadrive_bus_write(dev->md, addr, word, word ? (uint16_t) ((val << 8) | (val >> 8)) : val, &wait);
        dev->pc_cycle = 0;
        if (dev->pc_dead)
            ok = 0;
        if (ok)
            tera_md_wait(wait);
    }
    if (!ok)
        tera_md_timeout(dev);
    tera_log_ex(2, "Teradrive: %04X:%04X write %06X%s = %04X%s\n", CS, cpu_state.oldpc, addr, word ? ".w" : "", val,
                ok ? "" : ", nothing there");
}

static uint8_t
tera_window_read(uint32_t addr, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    return (dev->ctl & TERA_CTL_68K) ? tera_md_read(dev, addr, 0) : tera_rom_read(dev, addr);
}

static uint16_t
tera_window_readw(uint32_t addr, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    if ((dev->ctl & TERA_CTL_68K) && !(addr & 1))
        return tera_md_read(dev, addr, 1);

    return tera_window_read(addr, priv) | (tera_window_read(addr + 1, priv) << 8);
}

static void
tera_window_write(uint32_t addr, uint8_t val, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    if (dev->ctl & TERA_CTL_68K)
        tera_md_write(dev, addr, val, 0);
}

static void
tera_window_writew(uint32_t addr, uint16_t val, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    if ((dev->ctl & TERA_CTL_68K) && !(addr & 1))
        tera_md_write(dev, addr, val, 1);
    else {
        tera_window_write(addr, val & 0xff, priv);
        tera_window_write(addr + 1, val >> 8, priv);
    }
}

static void
tera_window_recalc(tera_bus_t *dev)
{
    if (dev->ctl & TERA_CTL_WINDOW)
        mem_mapping_set_addr(&dev->window, (uint32_t) dev->win_seg << 12, TERA_WINDOW_SIZE);
    else
        mem_mapping_disable(&dev->window);
}

/* Who has the bus: after a change of 1164h, from either side. */
static void
tera_bus_grant(tera_bus_t *dev)
{
    const int both = tera_both(dev);
    const int md   = both || (dev->sw & TERA_SW_68K);

    megadrive_cart_visible(dev->md, !!(dev->sw & TERA_SW_CART));

    if ((md == dev->md_free) && (both == dev->both))
        return;

    tera_log("Teradrive: %s, %02X, parameter %X%02X\n",
             both ? "both processors run" : (md ? "the bus goes to the 68000" : "the bus goes to the 286"), dev->sw,
             dev->md_page[1], dev->md_page[0]);
    cpu_hold     = md && !both;
    dev->md_free = md;
    dev->both    = both;
    if (md) {
        if (dev->md_running)
            tera_md_sync(dev);
        else
            tera_md_start(dev);
        megadrive_cart_visible(dev->md, !!(dev->sw & TERA_SW_CART));
        /* The 68000 gets the PC's clock then (Japanese Wikipedia; the hardware
           notes give it as "10MHz depending on the mode").  A change between this
           and having the bus alone does not reset it. */
        megadrive_dual(dev->md, both, (uint32_t) cpu_s->rspeed);
        megadrive_hold(dev->md, 0);
    } else {
        megadrive_hold(dev->md, 1);
        megadrive_dual(dev->md, 0, 0);
    }
}

static uint8_t
tera_bus_in(uint16_t port, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;
    uint8_t     ret;

    switch (port & 7) {
        case 0:
            return dev->rom_page;
        case 2:
            return dev->win_seg;
        case 3:
            /* The 68000 may be writing its bits right now. */
            if (dev->both)
                tera_md_sync(dev);
            return dev->ctl | ((dev->md_ctl & TERA_MD_TO_PC) << 4);
        case 4:
            return dev->sw;
        case 5:
            ret = (atomic_load(&tera_panel_pc) ? TERA_ST_PC_BOOT : 0) | (atomic_load(&tera_back_rgb) ? TERA_ST_RGB : 0) |
                  (dev->timeout ? TERA_ST_TIMEOUT : 0) | (dev->unlocked ? TERA_ST_UNLOCKED : 0);
            dev->timeout = 0;
            return ret;
        case 6:
        case 7:
            return dev->md_page[port & 1];
        default:
            return 0xff;
    }
}

static void
tera_bus_write(tera_bus_t *dev, uint16_t port, uint8_t val, int from_md)
{
    tera_log("Teradrive: %s out %04X = %02X\n", from_md ? "68000" : "286", port, val);

    switch (port & 7) {
        case 0:
            dev->rom_page = val;
            break;
        case 2:
            dev->win_seg = (val & 0x1e) | 0xc0;
            tera_window_recalc(dev);
            break;
        case 3:
            dev->ctl = val & ~TERA_CTL_RO;
            tera_window_recalc(dev);
            break;
        case 4:
            dev->sw = from_md ? val : (val | (dev->sw & TERA_SW_TOP));
            tera_bus_grant(dev);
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
tera_bus_out(uint16_t port, uint8_t val, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    if (dev->both)
        tera_md_sync(dev);
    tera_bus_write(dev, port, val, 0);
}

/* The 68000's side ***********************************************************/

/* The PC's time is the 68000's while it has the bus: what it sees of the PC's
   timers, the VGA's beam and so on is as of now. */
static void
tera_pc_time(tera_bus_t *dev)
{
    uint64_t now;

    if (!dev->on_bus)
        return;

    now = tera_md_time(dev);
    while ((int64_t) (now - timer_target) >= 0) {
        if ((int64_t) (timer_target - tsc) > 0)
            tsc = timer_target;
        timer_process();
    }
    if ((int64_t) (now - tsc) > 0)
        tsc = now;
}

/* A cycle on the PC's bus, a byte or an aligned word in the 68000's byte order.
   What the devices charge the processor for it, the 68000 waits. */
static uint16_t
tera_pc_read(tera_bus_t *dev, uint32_t addr, int word, int io, uint32_t *wait)
{
    int      before;
    uint16_t ret;

    if (wait != NULL)
        tera_pc_time(dev);
    before        = cycles;
    dev->pc_cycle = 1; /* the bus switch's own window does not lead back */
    if (io)
        ret = word ? inw(addr) : inb(addr);
    else
        ret = word ? mem_readw_phys(addr) : mem_readb_phys(addr);
    dev->pc_cycle = 0;
    if ((wait != NULL) && (before > cycles))
        *wait += tera_md_clocks(before - cycles);
    cycles = before;

    return word ? (uint16_t) ((ret << 8) | (ret >> 8)) : ret;
}

static void
tera_pc_write(tera_bus_t *dev, uint32_t addr, uint16_t val, int word, int io, uint32_t *wait)
{
    int before;

    tera_pc_time(dev);
    if (word)
        val = (val << 8) | (val >> 8);
    before        = cycles;
    dev->pc_cycle = 1;
    if (io) {
        if (word)
            outw(addr, val);
        else
            outb(addr, val);
    } else if (word)
        mem_writew_phys(addr, val);
    else
        mem_writeb_phys(addr, val);
    dev->pc_cycle = 0;
    if (before > cycles)
        *wait += tera_md_clocks(before - cycles);
    cycles = before;
}

/* The PC's memory is at B00000h, 1 MB of it at a time, and all of it (or what
   fits) at 0 when bit 7 of AE0001h is set and the cartridge is not there. */
static int
tera_pc_mem(const tera_bus_t *dev, uint32_t *addr)
{
    if (*addr >= 0xb00000)
        *addr = ((uint32_t) (dev->pc_bank & 0x0f) << 20) | (*addr & 0xfffff);
    else if ((*addr >= 0x800000) || !(dev->md_ctl & TERA_MD_PC_AT_0))
        return 0;

    return 1;
}

static uint8_t
tera_reg_read(tera_bus_t *dev, uint32_t addr)
{
    if (addr >= 0xaf0000)
        return tera_bus_in(addr & 0xffff, dev);
    if (addr == 0xae0001)
        return (dev->md_ctl & ~TERA_MD_FROM_PC) | ((dev->ctl >> 4) & TERA_MD_FROM_PC);
    if (addr == 0xae0003)
        return dev->pc_bank;

    return 0xff;
}

static void
tera_reg_write(tera_bus_t *dev, uint32_t addr, uint8_t val)
{
    if (addr >= 0xaf0000)
        tera_bus_write(dev, addr & 0xffff, val, 1);
    else if (addr == 0xae0001) {
        tera_log("Teradrive: 68000 write AE0001 = %02X\n", val);
        dev->md_ctl = val & ~TERA_MD_FROM_PC;
    } else if (addr == 0xae0003)
        dev->pc_bank = val;
}

static uint16_t
tera_host_read(uint32_t addr, int word, uint32_t *wait, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;
    uint32_t    pc  = addr;
    uint16_t    ret = 0xffff;

    /* The PC does not get to itself this way: its bus is taken by the very cycle
       that waits here, so nothing can answer it (not tried on a machine). */
    if (dev->pc_cycle && (addr >= 0x1000) && !((addr >= 0xae0000) && (addr < 0xaf0000))) {
        if ((addr | 1) == (dev->pc_addr | 1))
            dev->pc_dead = 1;
        return 0xffff;
    }

    if (tera_pc_mem(dev, &pc))
        ret = dev->pc_cycle ? 0xffff : tera_pc_read(dev, pc, word, 0, wait);
    else if ((addr >= 0xae0000) && ((addr < 0xaf0000) || ((addr & 0xfff8) == 0x1160))) {
        tera_pc_time(dev);
        ret = word ? ((tera_reg_read(dev, addr) << 8) | tera_reg_read(dev, addr | 1)) : tera_reg_read(dev, addr);
    } else if (addr >= 0xaf0000) {
        if (wait != NULL)
            *wait += TERA_IO_WAIT;
        ret = tera_pc_read(dev, addr & 0xffff, word, 1, wait);
        tera_log_ex(2, "Teradrive: 68000 in %04X%s = %04X\n", addr & 0xffff, word ? ".w" : "", ret);
    } else if ((addr < 0x1000) && ((dev->ctl & (TERA_CTL_WINDOW | TERA_CTL_68K)) == TERA_CTL_WINDOW)) {
        /* The upper half of the ROM's page */
        ret = tera_rom_read(dev, addr | 0x1000);
        if (word)
            ret = (ret << 8) | tera_rom_read(dev, addr | 0x1001);
    }

    return ret;
}

static void
tera_host_write(uint32_t addr, uint16_t val, int word, uint32_t *wait, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;
    uint32_t    pc  = addr;

    if (dev->pc_cycle) {
        if (((addr | 1) == (dev->pc_addr | 1)) && ((addr >= 0xaf0000) || ((addr >= 0x1000) && (addr < 0x800000))))
            dev->pc_dead = 1;
        return;
    }

    if (tera_pc_mem(dev, &pc))
        tera_pc_write(dev, pc, val, word, 0, wait);
    else if ((addr >= 0xae0000) && ((addr < 0xaf0000) || ((addr & 0xfff8) == 0x1160))) {
        tera_pc_time(dev);
        if (word) {
            tera_reg_write(dev, addr, val >> 8);
            tera_reg_write(dev, addr | 1, val);
        } else
            tera_reg_write(dev, addr, val);
    } else if (addr >= 0xaf0000) {
        *wait += TERA_IO_WAIT;
        tera_log_ex(2, "Teradrive: 68000 out %04X%s = %04X\n", addr & 0xffff, word ? ".w" : "", val);
        tera_pc_write(dev, addr & 0xffff, val, word, 1, wait);
    }
}

static void
tera_host_unlock(int on, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    if (on != dev->unlocked)
        tera_log("Teradrive: %s for the PC\n", on ? "unlocked" : "locked");
    dev->unlocked = on;
}

static const megadrive_host_t tera_host = {
    .read   = tera_host_read,
    .write  = tera_host_write,
    .unlock = tera_host_unlock
};

/* The switch, from the user interface.  It is wired to the machine's reset as
   well (Plutiedev's Teradrive notes). */
int
teradrive_get_panel_switch(void)
{
    return atomic_load(&tera_panel_pc);
}

void
teradrive_set_panel_switch(int pc)
{
    atomic_store(&tera_panel_pc, !!pc);
    config_set_int((char *) teradrive_bus_switch_device.name, "panel_switch", !!pc);
    config_save();
    pc_reset_hard();
}

int
teradrive_get_back_switch(void)
{
    return atomic_load(&tera_back_rgb);
}

static void
tera_back_changed(UNUSED(void *priv))
{
    if (tera_held != NULL) {
        tera_tv_plug(tera_held);
        tera_tv_source(tera_held);
    }
}

/* It resets nothing: the BIOS looks at it when it sets a video mode. */
void
teradrive_set_back_switch(int rgb)
{
    atomic_store(&tera_back_rgb, !!rgb);
    config_set_int((char *) teradrive_bus_switch_device.name, "back_switch", !!rgb);
    config_save();
    runctl_call(tera_back_changed, NULL);
}

int
teradrive_get_tv(void)
{
    return atomic_load(&tera_tv_there);
}

void
teradrive_set_tv(int there)
{
    atomic_store(&tera_tv_there, !!there);
    config_set_int((char *) teradrive_bus_switch_device.name, "tv", !!there);
    config_save();
    runctl_call(tera_back_changed, NULL);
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
    dev->timeout    = 0;
    dev->md_ctl     = 0x00;
    dev->pc_bank    = 0x00;
    dev->md_free    = 0;
    dev->both       = 0;
    cpu_hold        = 0;

    tera_md_stop(dev);
    megadrive_reset(dev->md);
    tera_md_video(dev, 0);
    tera_tv_source(dev);

    tera_window_recalc(dev);
}

static void
tera_bus_close(void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    cpu_hold     = 0;
    cpu_hold_run = NULL;
    tera_held    = NULL;
    tera_md_stop(dev);
    megadrive_close(dev->md);
    video_monitor_close(dev->tv);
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
                    tera_window_read, tera_window_readw, NULL,
                    tera_window_write, tera_window_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, dev);

    if (getenv("BEIGE_TERADRIVE_LOG") != NULL)
        teradrive_do_log = atoi(getenv("BEIGE_TERADRIVE_LOG"));

    /* Where the machine's switches are: they are in the toolbar, not in the
       settings, and stay where they were left. */
    atomic_store(&tera_panel_pc, !!config_get_int((char *) teradrive_bus_switch_device.name, "panel_switch", 1));
    atomic_store(&tera_back_rgb, !!config_get_int((char *) teradrive_bus_switch_device.name, "back_switch", 1));
    atomic_store(&tera_tv_there, !!config_get_int((char *) teradrive_bus_switch_device.name, "tv", 0));
    dev->keyboard_pad = device_get_config_int("keyboard_pad");
    dev->md           = megadrive_init(SOUND_FREQ, tera_frame, dev);
    if (dev->md == NULL)
        fatal("Teradrive: no memory for the Mega Drive\n");
    megadrive_host(dev->md, &tera_host);
    timer_add(&dev->md_timer, tera_md_tick, dev, 0);
    sound_source_set_label(sound_source_add_stream(I_NORMAL, tera_md_sound, dev), "Mega Drive");

    tera_tv_plug(dev);
    tera_bus_reset(dev);
    tera_held    = dev;
    cpu_hold_run = tera_hold_run;

    io_sethandler(0x1160, 0x0008, tera_bus_in, NULL, NULL, tera_bus_out, NULL, NULL, dev);

    return dev;
}

// clang-format off
static const device_config_t tera_bus_config[] = {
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
