/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Generic serial board definitions.
 *
 */
#include <stddef.h>
#include <stdint.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/char.h>
#include <beige/timer.h>
#include <beige/serial.h>

/* An add-on card with 16550A UARTs, a common upgrade for machines whose own
   ports have no FIFOs. */
const device_t isa_serial_16550_device = {
    .name          = "Generic ISA Serial Adapter (NS16550A)",
    .internal_name = "isa_serial_16550",
    .flags         = DEVICE_ISA,
    .local         = SERIAL_16550,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
