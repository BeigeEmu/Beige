/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of Slot 1/2 machines.
 *
 *          Slot 2 is quite a rare type of Slot. Used mostly by Pentium
 *          II and III Xeons.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2016-2025 Miran Grca.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/mem.h>
#include <beige/io.h>
#include <beige/rom.h>
#include <beige/pci.h>
#include <beige/device.h>
#include <beige/chipset.h>
#include <beige/hdc.h>
#include <beige/hdc_ide.h>
#include <beige/keyboard.h>
#include <beige/flash.h>
#include <beige/sio.h>
#include <beige/hwm.h>
#include <beige/spd.h>
#include <beige/video.h>
#include <beige/clock.h>
#include "cpu.h"
#include <beige/machine.h>

/* i440GX */
int
machine_at_fw6400gx_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/fw6400gx/FWGX1211.ROM",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 4);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 0, 0);

    device_add(&i440gx_device);
    device_add(&piix4e_device);
    device_add_params(&pc87309_device, (void *) (PCX730X_15C | PCX730X_AMI | PC87309_PC87309));
    device_add(ics9xxx_get(ICS9250_08));
    device_add(&sst_flash_29ee020_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 512);
    device_add(&w83781d_device);       /* fans: Chassis, Power, CPU; temperatures: System, CPU, unused */
    hwm_values.temperatures[3] = 0;    /* unused */
    hwm_values.voltages[1]     = 1500; /* Vtt */

    return ret;
}
