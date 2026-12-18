/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The hardware report for the VM Manager: after each hard reset of
 *          a machine the VM Manager started, the machine's PCI slots (which
 *          card took which one, the on-board functions) and its devices are
 *          written to hwreport.txt in its folder. The manager shows them in
 *          its Hardware tab; it cannot learn them from the configuration, as
 *          only the running machine knows where each card went.
 *
 *          The file is plain UTF-8 text, one item per line:
 *            machine=<internal name>
 *            slot=<bus>:<device>:<type>:<slot number>:<occupied>:<name>
 *            device=<flags, hex>:<internal name>:<name>
 *          Numbers are decimal except the flags; the name is the rest of the
 *          line and may contain colons. Slot numbers count add-in slots from
 *          1 in the order the board has them; 0 is an on-board function.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/path.h>
#include <beige/pci.h>
#include <beige/plat.h>
#include <beige/hwreport.h>

#define HWREPORT_FILE "hwreport.txt"

/* Names come from the device tables; a line break would end the item. */
static void
put_name(FILE *fp, const char *name)
{
    for (const char *p = (name != NULL) ? name : ""; *p; p++)
        fputc(((*p == '\n') || (*p == '\r')) ? ' ' : *p, fp);
    fputc('\n', fp);
}

void
hwreport_save(void)
{
    char  path[2048];
    char  temp[2048 + 8];
    FILE *fp;

    /* Only for machines the VM Manager started: nobody reads it otherwise. */
    if ((getenv("VMM_BEIGE_SOCKET") == NULL) && (getenv("BEIGE_MANAGER_SOCKET") == NULL))
        return;
    if (usr_path[0] == '\0')
        return;

    path_append_filename(path, usr_path, HWREPORT_FILE);
    snprintf(temp, sizeof(temp), "%s.tmp", path);

    fp = plat_fopen(temp, "wb");
    if (fp == NULL)
        return;

    fprintf(fp, "# Beige hardware report: written at each hard reset of a machine the VM Manager started\n");
    fprintf(fp, "machine=");
    put_name(fp, machine_get_internal_name());

    for (int i = 0; pci_get_slot_type(i) >= 0; i++) {
        uint8_t bus = 0;
        uint8_t dev = 0;
        int     occupied = pci_get_slot_info(i, &bus, &dev, NULL, NULL, NULL, NULL);

        fprintf(fp, "slot=%u:%u:%u:%u:%d:", bus, dev, pci_get_slot_type(i), pci_get_slot_number(i), occupied);
        put_name(fp, occupied ? pci_get_slot_device_name(i) : NULL);
    }

    for (int c = 0; c < device_get_max(); c++) {
        const device_t *d = device_get_entry(c);

        if ((d == NULL) || (d->name == NULL))
            continue;
        fprintf(fp, "device=%08x:%s:", (unsigned) d->flags, (d->internal_name != NULL) ? d->internal_name : "");
        put_name(fp, d->name);
    }

    fclose(fp);

    /* Replace the old report in one step, so the manager never reads half a file. */
    remove(path);
    rename(temp, path);
}
