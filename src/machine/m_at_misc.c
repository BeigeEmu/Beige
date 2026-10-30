/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of Miscellaneous, Fake, Hypervisor machines.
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
#include "cpu.h"
#include <beige/machine.h>
#include <beige/sound.h>

int
machine_at_vpc2007_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/vpc2007/13500.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);
    is_vpc = 1;

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 4);
    pci_register_slot(0x08, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      1, 2, 3, 4);
    device_add(&i440bx_no_agp_device);

    /*
       Virtual PC 2007's emulated PIIX4 has no USB function: Microsoft's
       emulated-hardware documentation lists no USB host controller, and the
       BIOS's DSDT declares only functions 0 and 1 on device 7.
     */
    device_add_params(&piix4e_device, (void *) PIIX4_NO_USB);
    device_add_params(&w83977_device, (void *) (W83977F | W83977_370 | W83977_AMI | W83977_NO_NVR));
    device_add(&intel_flash_bxt_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 256); /* real VPC provides invalid SPD data */

    return ret;
}
