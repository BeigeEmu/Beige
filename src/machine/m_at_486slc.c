/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of 486SLC machines.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2016-2025 Miran Grca.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/timer.h>
#include <beige/io.h>
#include <beige/device.h>
#include <beige/chipset.h>
#include <beige/keyboard.h>
#include <beige/mem.h>
#include <beige/nvr.h>
#include <beige/pci.h>
#include <beige/dma.h>
#include <beige/fdd.h>
#include <beige/fdc.h>
#include <beige/fdc_ext.h>
#include <beige/gameport.h>
#include <beige/pic.h>
#include <beige/pit.h>
#include <beige/rom.h>
#include <beige/sio.h>
#include <beige/hdc.h>
#include <beige/port_6x.h>
#include <beige/port_92.h>
#include <beige/video.h>
#include <beige/flash.h>
#include <beige/scsi_ncr53c8xx.h>
#include <beige/hwm.h>
#include <beige/machine.h>
#include <beige/plat_unused.h>
#include <beige/sound.h>

/* OPTi 283 */
int
machine_at_rycleopardlx_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/rycleopardlx/486-RYC-Leopard-LX.BIN",
                           0x000f0000, 65536, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    device_add(&opti283_device);
    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);

    if (fdc_current[0] == FDC_INTERNAL)
        device_add(&fdc_at_device);

    return ret;
}
