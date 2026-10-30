/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of the SiS 55xx common structure.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2024 Miran Grca.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/dma.h>
#include <beige/mem.h>
#include <beige/nvr.h>
#include <beige/hdd.h>
#include <beige/hdc.h>
#include <beige/hdc_ide.h>
#include <beige/hdc_ide_sff8038i.h>
#include <beige/pci.h>
#include <beige/pic.h>
#include <beige/pit.h>
#include <beige/pit_fast.h>
#include <beige/plat.h>
#include <beige/plat_unused.h>
#include <beige/port_92.h>
#include <beige/smram.h>
#include <beige/spd.h>
#include <beige/apm.h>
#include <beige/ddma.h>
#include <beige/acpi.h>
#include <beige/smbus.h>
#include <beige/sis_55xx.h>
#include <beige/chipset.h>
#include <beige/usb.h>

#ifdef ENABLE_SIS_55XX_COMMON_LOG
int sis_55xx_common_do_log = ENABLE_SIS_55XX_COMMON_LOG;

static void
sis_55xx_common_log(const char *fmt, ...)
{
    va_list ap;

    if (sis_55xx_common_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define sis_55xx_common_log(fmt, ...)
#endif

static void
sis_55xx_common_close(void *priv)
{
    sis_55xx_common_t *dev = (sis_55xx_common_t *) priv;

    free(dev);
}

static void *
sis_55xx_common_init(UNUSED(const device_t *info))
{
    sis_55xx_common_t *dev = (sis_55xx_common_t *) calloc(1, sizeof(sis_55xx_common_t));

    return dev;
}

const device_t sis_55xx_common_device = {
    .name          = "SiS 55xx Common Structure",
    .internal_name = "sis_55xx_common",
    .flags         = DEVICE_PCI,
    .local         = 0x00,
    .init          = sis_55xx_common_init,
    .close         = sis_55xx_common_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
