/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of the SiS 5581/5582 Pentium PCI/ISA Chipset.
 *
 *          Beige: also the SiS 5597/5598, the same chipset with an
 *          integrated VGA (the machine adds it, vid_sis6306.c).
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
#include <beige/mem.h>
#include <beige/nvr.h>
#include <beige/apm.h>
#include <beige/acpi.h>
#include <beige/keyboard.h>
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
#include <beige/sis_55xx.h>
#include <beige/chipset.h>

#ifdef ENABLE_SIS_5581_LOG
int sis_5581_do_log = ENABLE_SIS_5581_LOG;

static void
sis_5581_log(const char *fmt, ...)
{
    va_list ap;

    if (sis_5581_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define sis_5581_log(fmt, ...)
#endif

typedef struct sis_5581_t {
    uint8_t            nb_slot;
    uint8_t            sb_slot;

    void              *h2p;
    void              *p2i;
    void              *ide;
    void              *usb;

    sis_55xx_common_t *sis;
} sis_5581_t;

static void
sis_5581_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    const sis_5581_t *dev = (sis_5581_t *) priv;

    sis_5581_log("SiS 5581: [W] dev->pci_conf[%02X] = %02X\n", addr, val);

    if (func == 0x00)
        sis_5581_host_to_pci_write(addr, val, dev->h2p);
}

static uint8_t
sis_5581_read(int func, int addr, UNUSED(int len), void *priv)
{
    const sis_5581_t *dev = (sis_5581_t *) priv;
    uint8_t ret = 0xff;

    if (func == 0x00)
        ret = sis_5581_host_to_pci_read(addr, dev->h2p);

    sis_5581_log("SiS 5581: [R] dev->pci_conf[%02X] = %02X\n", addr, ret);

    return ret;
}

static void
sis_5582_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    const sis_5581_t *dev = (sis_5581_t *) priv;

    sis_5581_log("SiS 5582: [W] dev->pci_conf[%02X] = %02X\n", addr, val);

    switch (func) {
        case 0x00:
            sis_5513_pci_to_isa_write(addr, val, dev->p2i);
            break;
        case 0x01:
            sis_5513_ide_write(addr, val, dev->ide);
            break;
        case 0x02:
            sis_5572_usb_write(addr, val, dev->usb);
            break;
    }
}

static uint8_t
sis_5582_read(int func, int addr, UNUSED(int len), void *priv)
{
    const sis_5581_t *dev = (sis_5581_t *) priv;
    uint8_t ret = 0xff;

    switch (func) {
        case 0x00:
            ret = sis_5513_pci_to_isa_read(addr, dev->p2i);
            break;
        case 0x01:
            ret = sis_5513_ide_read(addr, dev->ide);
            break;
        case 0x02:
            ret = sis_5572_usb_read(addr, dev->usb);
            break;
    }

    sis_5581_log("SiS 5582: [R] dev->pci_conf[%02X] = %02X\n", addr, ret);

    return ret;
}

static void
sis_5581_close(void *priv)
{
    sis_5581_t *dev = (sis_5581_t *) priv;

    free(dev);
}

static void *
sis_5581_init(const device_t *info)
{
    sis_5581_t *dev = (sis_5581_t *) calloc(1, sizeof(sis_5581_t));

    /* Device 0: SiS 5581 */
    pci_add_card(PCI_ADD_NORTHBRIDGE, sis_5581_read, sis_5581_write, dev, &dev->nb_slot);
    /* Device 1: SiS 5582 */
    pci_add_card(PCI_ADD_SOUTHBRIDGE, sis_5582_read, sis_5582_write, dev, &dev->sb_slot);

    dev->sis = device_add(&sis_55xx_common_device);

    dev->p2i = device_add_linked(&sis_5582_p2i_device, dev->sis);
    dev->h2p = device_add_linked(info->local ? &sis_5597_h2p_device : &sis_5581_h2p_device,
                                 dev->sis);
    dev->ide = device_add_linked(&sis_5582_ide_device, dev->sis);
    dev->usb = device_add_linked(&sis_5582_usb_device, dev->sis);

    device_add_params(&kbc_at_device, (void *) KBC_VEN_SIS);

    return dev;
}

const device_t sis_5581_device = {
    .name          = "SiS 5581",
    .internal_name = "sis_5581",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = sis_5581_init,
    .close         = sis_5581_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t sis_5597_device = {
    .name          = "SiS 5597/5598",
    .internal_name = "sis_5597",
    .flags         = DEVICE_PCI,
    .local         = 1,
    .init          = sis_5581_init,
    .close         = sis_5581_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
