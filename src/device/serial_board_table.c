/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Standalone serial board list.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/char.h>
#include <beige/timer.h>
#include <beige/serial.h>

/* The board list on the Ports settings page; entry 0 is none. */
static const struct {
    const device_t *dev;
} serial_board_devices[] = {
    // clang-format off
    { &device_none                },
    { &ibm_at_serial_16450_device },
    { &ibm_pc_serial_8250_device  },
    { &isa_serial_16550_device    },
    { &pc9861k_device             },
    { NULL                        }
    // clang-format on
};

int
serial_board_get_ndev(void)
{
    return (int) (sizeof(serial_board_devices) / sizeof(serial_board_devices[0])) - 1;
}

const device_t *
serial_board_get_device(int board)
{
    return serial_board_devices[board].dev;
}

const char *
serial_board_get_internal_name(int board)
{
    return device_get_internal_name(serial_board_devices[board].dev);
}

int
serial_board_get_from_internal_name(const char *s)
{
    for (int c = 0; serial_board_devices[c].dev != NULL; c++) {
        if (!strcmp(serial_board_devices[c].dev->internal_name, s))
            return c;
    }

    return 0;
}

const device_t *
serial_board_get_uart(int board)
{
    const device_t *dev;

    if ((board <= 0) || (board >= serial_board_get_ndev()))
        return NULL;

    dev = serial_board_devices[board].dev;
    if (dev == &pc9861k_device)
        return NULL;

    switch (dev->local) {
        case SERIAL_8250:
            return &ns8250_device;
        case SERIAL_16450:
            return &ns16450_device;
        case SERIAL_16550:
            return &ns16550_device;
        default:
            return NULL;
    }
}

int
serial_board_is_valid(int m, int board)
{
    if ((board < 0) || (board >= serial_board_get_ndev()) ||
        !device_is_valid(serial_board_get_device(board), m))
        return 0;

    /* These ISA machines call serial_set_next_inst(SERIAL_MAX - 1)
       to prevent standalone UARTs from claiming any more slots. */
    if (serial_board_get_uart(board))
        return (machines[m].init != machine_xt_z184_init) &&
               (machines[m].init != machine_tandy2000_init) &&
               (machines[m].init != machine_at_ts3100_init) &&
               (machines[m].init != machine_at_ts3200_init) &&
               (machines[m].init != machine_at_ts3400_init);

    return 1;
}

/* One bit per COM slot, starting with COM1. Settings can run before
   machine initialization, when no UART instances exist yet. */
int
serial_board_get_ports(int m, int board)
{
    int ports = machine_has_flags(m, MACHINE_UART) / MACHINE_UART_PRI;

    if ((machines[m].init == machine_ibm5140_init) &&
        !config_get_int(ibm5140_device.name, "serial_parallel", 0))
        ports = 0;
    if (!board || !serial_board_is_valid(m, board))
        return ports;

    const device_t *dev = serial_board_get_device(board);
    if (dev == &pc9861k_device)
        return ports | 0x06; /* COM2 and COM3 */
    if (serial_board_get_uart(board)) /* serial_standalone_init() fills all remaining user slots. */
        ports = (1 << (SERIAL_MAX - 1)) - 1;

    return ports;
}

int
serial_default_ports(int m)
{
    /* PC-98 enables its onboard ports only. On the Xe10, COM4 also
       controls the board strap that reports the second CCU to firmware. */
    return machine_has_bus(m, MACHINE_PC98) ? serial_board_get_ports(m, 0) : 0x03;
}

int
serial_board_get_default(int m, int enabled)
{
    if (!(enabled & ~serial_board_get_ports(m, 0)))
        return 0;

    /* Match the UARTs formerly supplied by serial_standalone_init(). */
    const device_t *dev = (machine_get_type(m) >= MACHINE_TYPE_286)
                              ? &ibm_at_serial_16450_device : &ibm_pc_serial_8250_device;
    const int       board = serial_board_get_from_internal_name(dev->internal_name);

    return serial_board_is_valid(m, board) ? board : 0;
}
