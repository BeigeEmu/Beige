/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Mega Drive's control pads, for the Teradrive.  It reads their
 *          state itself (device/teradrive_bus.c): a game port, if there is
 *          one, has nothing plugged in.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <stdint.h>
#include <stdio.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/gameport.h>
#include <beige/plat_unused.h>

static void *
joystick_megadrive_init(UNUSED(uint8_t gp))
{
    return NULL;
}

static void
joystick_megadrive_close(UNUSED(void *priv))
{
}

static uint8_t
joystick_megadrive_read(UNUSED(void *priv))
{
    return 0xf0;
}

static void
joystick_megadrive_write(UNUSED(void *priv))
{
}

static int
joystick_megadrive_read_axis(UNUSED(void *priv), UNUSED(int axis))
{
    return AXIS_NOT_PRESENT;
}

static void
joystick_megadrive_a0_over(UNUSED(void *priv))
{
}

const joystick_t joystick_megadrive_3button = {
    .name          = "Mega Drive control pad (3 buttons)",
    .internal_name = "megadrive_3button",
    .init          = joystick_megadrive_init,
    .close         = joystick_megadrive_close,
    .read          = joystick_megadrive_read,
    .write         = joystick_megadrive_write,
    .read_axis     = joystick_megadrive_read_axis,
    .a0_over       = joystick_megadrive_a0_over,
    .axis_count    = 2,
    .button_count  = 4,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = { "D-pad X", "D-pad Y" },
    .button_names  = { "A", "B", "C", "Start" },
    .pov_names     = { "D-pad" },
    .md_buttons    = 3
};

const joystick_t joystick_megadrive_6button = {
    .name          = "Mega Drive control pad (6 buttons)",
    .internal_name = "megadrive_6button",
    .init          = joystick_megadrive_init,
    .close         = joystick_megadrive_close,
    .read          = joystick_megadrive_read,
    .write         = joystick_megadrive_write,
    .read_axis     = joystick_megadrive_read_axis,
    .a0_over       = joystick_megadrive_a0_over,
    .axis_count    = 2,
    .button_count  = 8,
    .pov_count     = 1,
    .max_joysticks = 2,
    .axis_names    = { "D-pad X", "D-pad Y" },
    .button_names  = { "A", "B", "C", "Start", "X", "Y", "Z", "Mode" },
    .pov_names     = { "D-pad" },
    .md_buttons    = 6
};
