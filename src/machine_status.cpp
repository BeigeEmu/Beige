#include <atomic>
#include <cinttypes>
#include <cstdlib>
#include <cstdio>
#include <cstring>

extern "C" {
#include <beige/beige.h>
#include <beige/plat.h>
#include <beige/ui.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/fdd.h>
#include <beige/hdc.h>
#include <beige/scsi.h>
#include <beige/scsi_device.h>
#include <beige/cartridge.h>
#include <beige/cassette.h>
#include <beige/cdrom.h>
#include <beige/rdisk.h>
#include <beige/mo.h>
#include <beige/scsi_tape.h>
#include <beige/md.h>
#include <beige/hdd.h>
#include <beige/thread.h>
#include <beige/network.h>
#include <beige/machine_status.h>
}

machine_status_t machine_status;

void
machine_status_init(void)
{
    for (size_t i = 0; i < FDD_NUM; ++i) {
        fdd_drive_t *drv = &drives[i];
        machine_status.fdd[i].empty        = (strlen(drv->image_path) == 0);
        machine_status.fdd[i].active       = false;
        machine_status.fdd[i].write_active = false;
        machine_status.fdd[i].write_prot   = !!drv->writeprot;
    }
    for (size_t i = 0; i < CDROM_NUM; ++i) {
        machine_status.cdrom[i].empty        = (strlen(cdrom[i].image_path) == 0);
        machine_status.cdrom[i].active       = false;
        machine_status.cdrom[i].write_active = false;
        machine_status.cdrom[i].write_prot   = false;
    }
    for (size_t i = 0; i < RDISK_NUM; i++) {
        machine_status.rdisk[i].empty        = (strlen(rdisk_drives[i].image_path) == 0);
        machine_status.rdisk[i].active       = false;
        machine_status.rdisk[i].write_active = false;
        machine_status.rdisk[i].write_prot   = !!rdisk_drives[i].read_only;
    }
    for (size_t i = 0; i < MO_NUM; i++) {
        machine_status.mo[i].empty        = (strlen(mo_drives[i].image_path) == 0);
        machine_status.mo[i].active       = false;
        machine_status.mo[i].write_active = false;
        machine_status.mo[i].write_prot   = !!mo_drives[i].read_only;
    }

    for (size_t i = 0; i < TAPE_NUM; i++) {
        machine_status.tape[i].empty        = (strlen(tape_drives[i].image_path) == 0);
        machine_status.tape[i].active       = false;
        machine_status.tape[i].write_active = false;
        machine_status.tape[i].write_prot   = !!tape_drives[i].read_only;
    }

    for (size_t i = 0; i < MD_NUM; i++) {
        machine_status.md[i].empty        = (strlen(md_drives[i].image_path) == 0);
        machine_status.md[i].active       = false;
        machine_status.md[i].write_active = false;
        machine_status.md[i].write_prot   = !!md_drives[i].read_only;
    }

    for (size_t i = 0; i < 2; i++)
        machine_status.cartridge[i].empty  = (strlen(cart_fns[i]) == 0);

    machine_status.cassette.empty        = (strlen(cassette_fname) == 0);
    machine_status.cassette.active       = false;
    machine_status.cassette.write_active = false;
    machine_status.cassette.write_prot   = !!cassette_ui_writeprot;

    for (size_t i = 0; i < HDD_BUS_USB; i++) {
        machine_status.hdd[i].active       = false;
        machine_status.hdd[i].write_active = false;
    }


    for (size_t i = 0; i < NET_CARD_MAX; i++) {
        machine_status.net[i].active       = false;
        machine_status.net[i].write_active = false;
        machine_status.net[i].write_prot   = false;
        machine_status.net[i].empty        = !network_is_connected(i);
    }
}
