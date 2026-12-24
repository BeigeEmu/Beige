/*
 * Beige       A hypervisor and IBM PC system emulator.
 *
 *             The PC Card controller: a Vadem VG-469 (Intel 82365SL
 *             compatible) on ISA, two sockets.  The registers are in
 *             pcic_pd6722.c (PCIC_CHIP_VG469).  What is Vadem's:
 *
 *   0x00  the revision: the Intel one (0x83, B step; 0x84 in C step mode)
 *         until the unique registers are unlocked, then the Vadem one
 *         (0x8D) once VADEMREV is set
 *   0x04  with Explicit Write Back (0x1E bit 2) the status change bits are
 *         cleared by writing 1 to them instead of by reading them
 *   0x16  the software card detect interrupt needs its enable in 0x05
 *   0x1E  global control (shared by the sockets)
 *   0x1F  card voltage sense
 *   0x2F  card voltage select: Vcc stays off with the reserved value 2 in
 *         bits 1:0; bits 3:2, once set, stay until a card comes or goes
 *   0x38-0x3F, 0x78-0x7F
 *         the unique registers, locked after reset: the unlock is two
 *         consecutive writes of 0x0E and 0x37 to the index register
 *
 * It is the VG-469 of the Siemens Simatic OP47 (on the board, at 0x3E0) and
 * a card of its own (Settings > Other peripherals > PCMCIA).  The index
 * register is at the base, the data register after it; the base is 0x3E0 or
 * 0x3E2 (the INTR pin strap).  The IRQ pins are ISA IRQs 3, 4, 5, 7, 9-12, 14
 * and 15.
 *
 * From 86Box, on Beige's socket core; no data sheet was at hand, so 86Box's
 * file is the source for all of the above.
 *
 * Authors:    Miran Grca, <mgrca8@gmail.com>
 *
 *             Copyright 2026 Miran Grca.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/pcmcia.h>
#include "pcic.h"

static void
vg469_reset(void *priv)
{
    pcic_regs_reset((pcic_t *) priv);
}

static void *
vg469_init(const device_t *info)
{
    pcic_t *dev = pcic_create(PCIC_CHIP_VG469, 2);

    if (dev) /* else another controller came first */
        pcic_set_ports(dev, info->local ? 0x3e0 : (uint16_t) device_get_config_hex16("base"), 1);
    return dev;
}

static void
vg469_close(void *priv)
{
    pcic_destroy((pcic_t *) priv);
}

static const device_config_t vg469_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = "",
        .default_int    = 0x3e0,
        .file_filter    = "",
        .spinner        = { 0 },
        .selection      = {
            { .description = "3E0h-3E1h", .value = 0x3e0 },
            { .description = "3E2h-3E3h", .value = 0x3e2 },
            { .description = ""                          }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pcic_vg469_device = {
    .name          = "Vadem VG-469 PC Card controller",
    .internal_name = "pcic_vg469",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = vg469_init,
    .close         = vg469_close,
    .reset         = vg469_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = vg469_config
};

/* On a board, at 0x3E0 (the Siemens Simatic OP47). */
const device_t pcic_vg469_onboard_device = {
    .name          = "Vadem VG-469 PC Card controller",
    .internal_name = "pcic_vg469_onboard",
    .flags         = DEVICE_ISA,
    .local         = 1,
    .init          = vg469_init,
    .close         = vg469_close,
    .reset         = vg469_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
