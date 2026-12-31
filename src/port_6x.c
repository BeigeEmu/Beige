/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of Ports 61, 62, and 63 used by various
 *          machines.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2021 Miran Grca.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include "cpu.h"
#include <beige/timer.h>
#include <beige/io.h>
#include <beige/keyboard.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/m_xt_xi8088.h>
#include <beige/fdd.h>
#include <beige/fdc.h>
#include <beige/sound.h>
#include <beige/snd_speaker.h>
#include <beige/pic.h>
#include <beige/pit.h>
#include <beige/pit_fast.h>
#include <beige/nmi.h>
#include <beige/ppi.h>
#include <beige/video.h>
#include <beige/port_6x.h>
#include <beige/plat_unused.h>
#include <beige/random.h>

#define PS2_REFRESH_TIME (16 * TIMER_USEC)
#define PS2_REFRESH_AHEAD 1249 /* one timer event every 20 ms */

#define PORT_6X_TURBO    1
#define PORT_6X_EXT_REF  2
#define PORT_6X_MIRROR   4
#define PORT_6X_SWA      8
#define PORT_6X_FAILSAFE 16

static int cycles_sub = 0;

static void
port_6x_write(uint16_t port, uint8_t val, void *priv)
{
    const port_6x_t *dev = (port_6x_t *) priv;

    port &= 3;

    cycles -= cycles_sub;

    if ((port == 3) && (dev->flags & PORT_6X_MIRROR))
        port = 1;

    switch (port) {
        case 1:
            /* Compaq: bit 2 set turns the fail-safe NMI off and clears its latch,
               and with it an NMI that port 70h still holds back. */
            if ((dev->flags & PORT_6X_FAILSAFE) && (val & 0x04) && (ppi.pb & 0x80) && !nmi_mask)
                nmi &= ~1;

            ppi.pb = (ppi.pb & ((val & 0x04) ? 0x10 : 0x90)) | (val & 0x0f);

            speaker_set_input(val & 1, val & 2);
            pit_devs[0].set_gate(pit_devs[0].data, 2, val & 1);

            if (dev->flags & PORT_6X_TURBO)
                xi8088_turbo_set(!!(val & 0x04));

            if (IS_MCA(machine) && (val & 0x80))
                picintc(1);
            break;

        default:
            break;
    }
}

static uint8_t
port_61_read_simple(UNUSED(uint16_t port), UNUSED(void *priv))
{
    uint8_t ret;

    pitf_refresh_sync();
    ret = ppi.pb & 0x1f;

    cycles -= cycles_sub;

    if (ppispeakon)
        ret |= 0x20;

    return ret;
}

/* The refresh toggle has no other effect than bit 4 here: its timer is armed
   many toggles ahead, and those in between are worked out when it is read. */
static void
port_6x_refresh_sync(port_6x_t *dev)
{
    const uint32_t n = (uint32_t) timer_steps_due(&dev->refresh_timer, dev->refresh_step, dev->refresh_ahead);

    dev->refresh ^= (n & 1);
    dev->refresh_ahead -= n;
}

static uint8_t
port_61_read(UNUSED(uint16_t port), void *priv)
{
    port_6x_t *dev = (port_6x_t *) priv;
    uint8_t    ret = 0xff;

    cycles -= cycles_sub;

    if (dev->flags & PORT_6X_EXT_REF) {
        ret = ppi.pb & 0x0f;

        port_6x_refresh_sync(dev);

        if (dev->refresh)
            ret |= 0x10;
    } else {
        pitf_refresh_sync();
        ret = ppi.pb & 0x1f;
    }

    if (dev->flags & PORT_6X_FAILSAFE)
        ret |= ppi.pb & 0x80;

    if (ppispeakon)
        ret |= 0x20;

    if (dev->flags & PORT_6X_TURBO)
        ret = (ret & 0xfb) | (xi8088_turbo_get() ? 0x04 : 0x00);

    return ret;
}

static uint8_t
port_62_read(UNUSED(uint16_t port), UNUSED(void *priv))
{
    uint8_t ret = 0xff;

    /* SWA on Olivetti M240 mainboard (off=1) */
    ret = 0x00;
    if (ppi.pb & 0x8) {
        /* Switches 4, 5 - floppy drives (number) */
        int fdd_count = 0;
        for (uint8_t i = 0; i < FDD_NUM; i++) {
            if (fdd_get_flags(&drives[i]))
                fdd_count++;
        }
        if (!fdd_count)
            ret |= 0x00;
        else
            ret |= ((fdd_count - 1) << 2);
        /* Switches 6, 7 - monitor type */
        if (video_is_mda())
            ret |= 0x3;
        else if (video_is_cga())
            ret |= 0x2; /* 0x10 would be 40x25 */
        else
            ret |= 0x0;
    } else {
        /* bit 2 always on */
        ret |= 0x4;
        /* Switch 8 - 8087 FPU. */
        if (hasfpu)
            ret |= 0x02;
    }

    return ret;
}

/* Compaq 386: the fail-safe timer's output sets a latch, read in port 61h
   bit 7, that raises an NMI. */
static void
port_6x_failsafe(int new_out, int old_out, UNUSED(void *priv))
{
    if (new_out && !old_out && !(ppi.pb & 0x04)) {
        ppi.pb |= 0x80;
        nmi_raise();
    }
}

static void
port_6x_refresh(void *priv)
{
    port_6x_t *dev = (port_6x_t *) priv;

    /* This toggle and those the timer was armed past. */
    dev->refresh ^= (dev->refresh_ahead + 1) & 1;

    dev->refresh_step  = PS2_REFRESH_TIME;
    dev->refresh_ahead = PS2_REFRESH_AHEAD;
    timer_advance_u64(&dev->refresh_timer, dev->refresh_step * (dev->refresh_ahead + 1ULL));
}

/* The CPU clock the timers count in has changed: the next toggle stays where
   it is, those after it follow the new clock. */
static void
port_6x_speed_changed(void *priv)
{
    port_6x_t *dev = (port_6x_t *) priv;

    if (!(dev->flags & PORT_6X_EXT_REF) || !dev->refresh_ahead)
        return;

    port_6x_refresh_sync(dev);

    const uint128_t next = (((uint128_t) dev->refresh_timer.ts_integer << 32) | dev->refresh_timer.ts_frac) -
                           ((uint128_t) dev->refresh_step * dev->refresh_ahead);

    dev->refresh_step = PS2_REFRESH_TIME;
    timer_set_steps(&dev->refresh_timer, next, dev->refresh_step, dev->refresh_ahead);
}

static void
port_6x_close(void *priv)
{
    port_6x_t *dev = (port_6x_t *) priv;

    timer_disable(&dev->refresh_timer);

    free(dev);
}

void *
port_6x_init(const device_t *info)
{
    port_6x_t *dev = (port_6x_t *) calloc(1, sizeof(port_6x_t));

    dev->flags = info->local & 0xff;

    if (dev->flags & PORT_6X_FAILSAFE) {
        /* A second 8254 at 48h-4Bh; counter 0, its gate always on, is the
           fail-safe timer. */
        pit_devs[1]      = pit_fast_intf;
        pit_devs[1].data = device_add(&i8254_sec_fast_device);
        pit_devs[1].set_gate(pit_devs[1].data, 0, 1);
        pit_devs[1].set_out_func(pit_devs[1].data, 0, port_6x_failsafe);
    }

    if (dev->flags & (PORT_6X_TURBO | PORT_6X_EXT_REF | PORT_6X_FAILSAFE)) {
        io_sethandler(0x0061, 1, port_61_read, NULL, NULL, port_6x_write, NULL, NULL, dev);

        if (dev->flags & PORT_6X_EXT_REF)
            timer_add(&dev->refresh_timer, port_6x_refresh, dev, 1);

        if (dev->flags & PORT_6X_MIRROR)
            io_sethandler(0x0063, 1, port_61_read, NULL, NULL, port_6x_write, NULL, NULL, dev);
    } else {
        io_sethandler(0x0061, 1, port_61_read_simple, NULL, NULL, port_6x_write, NULL, NULL, dev);

        if (dev->flags & PORT_6X_MIRROR)
            io_sethandler(0x0063, 1, port_61_read_simple, NULL, NULL, port_6x_write, NULL, NULL, dev);
    }

    if (dev->flags & PORT_6X_SWA)
        io_sethandler(0x0062, 1, port_62_read, NULL, NULL, NULL, NULL, NULL, dev);

    cycles_sub = is486 ? ISA_CYCLES(8) : 0;

    return dev;
}

const device_t port_6x_device = {
    .name          = "Port 6x Registers",
    .internal_name = "port_6x",
    .flags         = 0,
    .local         = 0,
    .init          = port_6x_init,
    .close         = port_6x_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t port_6x_xi8088_device = {
    .name          = "Port 6x Registers (Xi8088)",
    .internal_name = "port_6x_xi8088",
    .flags         = 0,
    .local         = PORT_6X_TURBO | PORT_6X_EXT_REF | PORT_6X_MIRROR,
    .init          = port_6x_init,
    .close         = port_6x_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = port_6x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t port_6x_ps2_device = {
    .name          = "Port 6x Registers (IBM PS/2)",
    .internal_name = "port_6x_ps2",
    .flags         = 0,
    .local         = PORT_6X_EXT_REF,
    .init          = port_6x_init,
    .close         = port_6x_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = port_6x_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t port_6x_olivetti_device = {
    .name          = "Port 6x Registers (Olivetti)",
    .internal_name = "port_6x_olivetti",
    .flags         = 0,
    .local         = PORT_6X_SWA,
    .init          = port_6x_init,
    .close         = port_6x_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t port_6x_compaq_device = {
    .name          = "Port 6x Registers (Compaq 386)",
    .internal_name = "port_6x_compaq",
    .flags         = 0,
    .local         = PORT_6X_FAILSAFE,
    .init          = port_6x_init,
    .close         = port_6x_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
