/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Sega/IBM Teradrive: the PC side's board devices.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef EMU_TERADRIVE_H
#define EMU_TERADRIVE_H

#define TERADRIVE_ROM "roms/machines/teradrive/tru-27c800.bin"

#ifdef EMU_DEVICE_H
extern const device_t teradrive_bus_switch_device;
#endif

#endif /*EMU_TERADRIVE_H*/
