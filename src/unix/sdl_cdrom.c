/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Handle the platform-side of CDROM/RDisk/MO drives.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2017-2018 Fred N. van Kempen.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/cassette.h>
#include <beige/cartridge.h>
#include <beige/fdd.h>
#include <beige/hdd.h>
#include <beige/scsi_device.h>
#include <beige/cdrom.h>
#include <beige/cdrom_image.h>
#include <beige/mo.h>
#include <beige/rdisk.h>
#include <beige/scsi_tape.h>
#include <beige/md.h>
#include <beige/scsi_disk.h>
#include <beige/plat.h>
#include <beige/ui.h>

void
cassette_mount(char *fn, uint8_t wp)
{
    pc_cas_set_fname(cassette, NULL);
    memset(cassette_fname, 0, sizeof(cassette_fname));
    cassette_ui_writeprot = wp;
    pc_cas_set_fname(cassette, fn);

    if (fn != NULL)
        memcpy(cassette_fname, fn, MIN(511, strlen(fn)));

    ui_sb_update_icon_state(SB_CASSETTE, (fn == NULL) ? 1 : 0);

    ui_sb_update_tip(SB_CASSETTE);

    config_save();
}

void
cassette_eject(void)
{
    pc_cas_set_fname(cassette, NULL);
    memset(cassette_fname, 0x00, sizeof(cassette_fname));

    ui_sb_update_icon_state(SB_CASSETTE, 1);

    ui_sb_update_tip(SB_CASSETTE);

    config_save();
}

void
cartridge_mount(uint8_t id, char *fn, UNUSED(uint8_t wp))
{
    cart_close(id);
    cart_load(id, fn);

    ui_sb_update_icon_state(SB_CARTRIDGE | id, strlen(cart_fns[id]) ? 0 : 1);

    ui_sb_update_tip(SB_CARTRIDGE | id);

    config_save();
}

void
cartridge_eject(uint8_t id)
{
    cart_close(id);

    ui_sb_update_icon_state(SB_CARTRIDGE | id, 1);

    ui_sb_update_tip(SB_CARTRIDGE | id);

    config_save();
}

void
floppy_mount(uint8_t id, char *fn, uint8_t wp)
{
    fdd_drive_t *drv        = &drives[id];
    const int    was_paused = dopause; /* Beige: plat_pause() in place of upstream's run control */

    plat_pause(1);
    fdd_close(drv);
    drv->read_only = wp;
    fdd_load(drv, fn);
    plat_pause(was_paused);

    ui_sb_update_icon_state(SB_FLOPPY | id, strlen(drv->image_path) ? 0 : 1);

    ui_sb_update_tip(SB_FLOPPY | id);

    config_save();
}

void
floppy_eject(uint8_t id)
{
    fdd_drive_t *drv        = &drives[id];
    const int    was_paused = dopause; /* Beige: plat_pause() in place of upstream's run control */

    plat_pause(1);
    fdd_close(drv);
    plat_pause(was_paused);

    ui_sb_update_icon_state(SB_FLOPPY | id, 1);

    ui_sb_update_tip(SB_FLOPPY | id);

    config_save();
}

#ifndef HAIKU_NATIVE_MEDIA /* the native Haiku UI has its own, which also records the image history */
void
plat_cdrom_ui_update(uint8_t id, UNUSED(uint8_t reload))
{
    cdrom_t *drv = &cdrom[id];

    if (drv->image_path[0] == 0x00) {
        ui_sb_update_icon_state(SB_CDROM | id, 1);
    } else {
        ui_sb_update_icon_state(SB_CDROM | id, 0);
    }

    ui_sb_update_tip(SB_CDROM | id);
}
#endif

void
cdrom_mount(uint8_t id, char *fn)
{
    cdrom_load(&(cdrom[id]), fn, 0);

    plat_cdrom_ui_update(id, 0);

    config_save();
}

void
plat_cdrom_mount_queued(uint8_t id, const char *fn)
{
    cdrom_mount(id, (char *) fn);
}

void
mo_eject(uint8_t id)
{
    mo_t *dev = (mo_t *) mo_drives[id].priv;
    if (!dev) return;

    mo_disk_close(dev);
    if (mo_drives[id].bus_type) {
        /* Signal disk change to the emulated machine. */
        mo_insert(dev);
    }

    ui_sb_update_icon_state(SB_MO | id, 1);

    ui_sb_update_tip(SB_MO | id);
    config_save();
}

void
mo_mount(uint8_t id, char *fn, uint8_t wp)
{
    mo_t *dev = (mo_t *) mo_drives[id].priv;
    if (!dev) return;

    mo_disk_close(dev);
    mo_drives[id].read_only = wp;
    mo_load(dev, fn, 0);

    ui_sb_update_icon_state(SB_MO | id, strlen(mo_drives[id].image_path) ? 0 : 1);

    ui_sb_update_tip(SB_MO | id);

    config_save();
}

void
mo_reload(uint8_t id)
{
    mo_t *dev = (mo_t *) mo_drives[id].priv;
    if (!dev) return;

    mo_disk_reload(dev);
    if (strlen(mo_drives[id].image_path) == 0) {
        ui_sb_update_icon_state(SB_MO | id, 1);
    } else {
        ui_sb_update_icon_state(SB_MO | id, 0);
    }

    ui_sb_update_tip(SB_MO | id);

    config_save();
}

void
rdisk_eject(uint8_t id)
{
    rdisk_t *dev = (rdisk_t *) rdisk_drives[id].priv;
    if (!dev) return;

    rdisk_disk_close(dev);
    if (rdisk_drives[id].bus_type) {
        /* Signal disk change to the emulated machine. */
        rdisk_insert(dev);
    }

    ui_sb_update_icon_state(SB_RDISK | id, 1);

    ui_sb_update_tip(SB_RDISK | id);

    config_save();
}

void
rdisk_mount(uint8_t id, char *fn, uint8_t wp)
{
    rdisk_t *dev = (rdisk_t *) rdisk_drives[id].priv;
    if (!dev) return;

    rdisk_disk_close(dev);
    rdisk_drives[id].read_only = wp;
    rdisk_load(dev, fn, 0);

    ui_sb_update_icon_state(SB_RDISK | id, strlen(rdisk_drives[id].image_path) ? 0 : 1);

    ui_sb_update_tip(SB_RDISK | id);

    config_save();
}

void
rdisk_reload(uint8_t id)
{
    rdisk_t *dev = (rdisk_t *) rdisk_drives[id].priv;
    if (!dev) return;

    rdisk_disk_reload(dev);
    if (strlen(rdisk_drives[id].image_path) == 0) {
        ui_sb_update_icon_state(SB_RDISK | id, 1);
    } else {
        ui_sb_update_icon_state(SB_RDISK | id, 0);
    }

    ui_sb_update_tip(SB_RDISK | id);

    config_save();
}


void
tape_eject(uint8_t id)
{
    tape_t *dev = (tape_t *) tape_drives[id].priv;
    if (!dev) return;

    tape_disk_close(dev);
    if (tape_drives[id].bus_type) {
        /* Signal disk change to the emulated machine. */
        tape_insert(dev);
    }

    ui_sb_update_icon_state(SB_TAPE | id, 1);

    ui_sb_update_tip(SB_TAPE | id);

    config_save();
}

void
tape_mount(uint8_t id, char *fn, uint8_t wp)
{
    tape_t *dev = (tape_t *) tape_drives[id].priv;
    if (!dev) return;

    tape_disk_close(dev);
    tape_drives[id].read_only = wp;
    tape_load(dev, fn, 0);

    ui_sb_update_icon_state(SB_TAPE | id, strlen(tape_drives[id].image_path) ? 0 : 1);

    ui_sb_update_tip(SB_TAPE | id);

    config_save();
}

void
tape_reload(uint8_t id)
{
    tape_t *dev = (tape_t *) tape_drives[id].priv;
    if (!dev) return;

    tape_disk_reload(dev);
    if (strlen(tape_drives[id].image_path) == 0) {
        ui_sb_update_icon_state(SB_TAPE | id, 1);
    } else {
        ui_sb_update_icon_state(SB_TAPE | id, 0);
    }

    ui_sb_update_tip(SB_TAPE | id);

    config_save();
}

void
md_eject(uint8_t id)
{
    md_t *dev = (md_t *) md_drives[id].priv;
    if (!dev) return;

    md_disk_close(dev);
    if (md_drives[id].bus_type) {
        /* Signal disk change to the emulated machine. */
        md_insert(dev);
    }

    ui_sb_update_icon_state(SB_MD | id, 1);

    ui_sb_update_tip(SB_MD | id);

    config_save();
}

void
md_mount(uint8_t id, char *fn, uint8_t wp)
{
    md_t *dev = (md_t *) md_drives[id].priv;
    if (!dev) return;

    md_disk_close(dev);
    md_drives[id].read_only = wp;
    md_load(dev, fn, 0);

    ui_sb_update_icon_state(SB_MD | id, strlen(md_drives[id].image_path) ? 0 : 1);

    ui_sb_update_tip(SB_MD | id);

    config_save();
}

void
md_reload(uint8_t id)
{
    md_t *dev = (md_t *) md_drives[id].priv;
    if (!dev) return;

    md_disk_reload(dev);
    if (strlen(md_drives[id].image_path) == 0) {
        ui_sb_update_icon_state(SB_MD | id, 1);
    } else {
        ui_sb_update_icon_state(SB_MD | id, 0);
    }

    ui_sb_update_tip(SB_MD | id);

    config_save();
}
