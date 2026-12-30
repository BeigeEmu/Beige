/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          --list-hardware: the machine and video card tables with the ROM
 *          files each one uses, as tab-separated lines, for the BIOS tester
 *          (BeigeBIOS), which does not link the emulator.
 *
 *          M   internal  name  chipset  type  bus_flags  flags  package  vid_device  ram_min  ram_max  available
 *          MB  machine   bios_internal  bios_name  file|file|...
 *          V   internal  name  device_flags  available
 *          VB  card      bios_internal  bios_name  file|file|...
 *          MV  machine   vendor|vendor|...  (its BIOSes' vendors, default first)
 *          MC  machine   family,family,...  (the CPU families it takes)
 *          F   feature   0|1      (automation: Beige.exe was built with AUTOMATION)
 *
 *          A machine or card without a BIOS choice gets one MB/VB line with
 *          bios_internal "*": the files its availability probe asked for.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/video.h>
#include "cpu.h"

static char  probe_files[8192];
static FILE *list_fp;

static void
probe_record(const char *fn)
{
    size_t l = strlen(probe_files);

    if ((fn == NULL) || strstr(probe_files, fn))
        return;
    if (l + strlen(fn) + 2 >= sizeof(probe_files))
        return;
    if (l)
        strcat(probe_files, "|");
    strcat(probe_files, fn);
}

static const char *
chipset_name(uintptr_t id)
{
    for (int i = 0; machine_chipsets[i].name != NULL; i++) {
        if ((uintptr_t) (uint8_t) machine_chipsets[i].id == id)
            return machine_chipsets[i].name;
    }
    return "";
}

static const char *
type_name(uint32_t id)
{
    for (int i = 0; machine_types[i].name != NULL; i++) {
        if ((uint32_t) (uint8_t) machine_types[i].id == id)
            return machine_types[i].name;
    }
    return "";
}

static void
clean(char *s)
{
    for (; *s; s++) {
        if ((*s == '\t') || (*s == '\n') || (*s == '\r'))
            *s = ' ';
    }
}

/* One line per BIOS choice of dev; 0 if it has none. */
static int
bios_choices(const char *tag, const char *owner, const device_t *dev)
{
    int n = 0;

    if ((dev == NULL) || (dev->config == NULL))
        return 0;
    for (const device_config_t *c = dev->config; c->type != CONFIG_END; c++) {
        /* Not the firmware of a part in a socket. */
        if ((c->type != CONFIG_BIOS) || (c->bios_fits != NULL))
            continue;
        for (const device_config_bios_t *b = c->bios; (b->name != NULL) && (b->internal_name != NULL); b++) {
            char name[256];
            snprintf(name, sizeof(name), "%s", b->name);
            clean(name);
            fprintf(list_fp, "%s\t%s\t%s\t%s\t", tag, owner, b->internal_name, name);
            for (int f = 0; (f < b->files_no) && (f < 9) && b->files[f]; f++)
                fprintf(list_fp, "%s%s", f ? "|" : "", b->files[f]);
            fprintf(list_fp, "\n");
            n++;
            if (b->files_no == 0)
                break;
        }
        break;
    }
    return n;
}

int
hardware_list_write(const char *path)
{
    list_fp = fopen(path, "w");
    if (list_fp == NULL)
        return 0;

    fprintf(list_fp, "BEIGE-HARDWARE 1\n");
#ifdef USE_AUTOMATION
    fprintf(list_fp, "F\tautomation\t1\n");
#else
    fprintf(list_fp, "F\tautomation\t0\n");
#endif
    for (int m = 0; machine_get_internal_name_ex(m) != NULL; m++) {
        const machine_t *mc = &machines[m];
        char             name[256];

        snprintf(name, sizeof(name), "%s", mc->name);
        clean(name);
        fprintf(list_fp, "M\t%s\t%s\t%s\t%s\t%llx\t%llx\t%x\t%s\t%u\t%u\t%d\n", mc->internal_name, name,
                chipset_name(mc->chipset), type_name(mc->type), (unsigned long long) mc->bus_flags,
                (unsigned long long) mc->flags, mc->cpu.package,
                mc->vid_device ? mc->vid_device->internal_name : "", mc->ram.min, mc->ram.max,
                !!machine_available(m));
        if (!bios_choices("MB", mc->internal_name, mc->device)) {
            probe_files[0] = 0;
            rom_probe_hook = probe_record;
            (void) machine_available(m);
            rom_probe_hook = NULL;
            fprintf(list_fp, "MB\t%s\t*\t\t%s\n", mc->internal_name, probe_files);
        }
        /* Beige: the vendors of the BIOSes the board runs (Settings > Machine's), default first. */
        fprintf(list_fp, "MV\t%s\t", mc->internal_name);
        for (int v = 0; machine_get_bios_vendor(m, v) != NULL; v++)
            fprintf(list_fp, "%s%s", v ? "|" : "", machine_get_bios_vendor(m, v));
        fprintf(list_fp, "\n");
        fprintf(list_fp, "MC\t%s\t", mc->internal_name);
        for (int c = 0, n = 0; cpu_families[c].package != 0; c++) {
            if (cpu_family_is_eligible(&cpu_families[c], m))
                fprintf(list_fp, "%s%s", n++ ? "," : "", cpu_families[c].internal_name);
        }
        fprintf(list_fp, "\n");
    }

    /* The table ends with a NULL device, whose name reads "" (as do "none"
       and "internal" at 0 and 1): stop there, as --missing does. */
    for (int c = 0; (c <= 1) || video_get_internal_name(c)[0]; c++) {
        const device_t *dev = video_card_getdevice(c);
        char            name[512] = "";

        if (dev == NULL)
            continue; /* "none", "internal" */
        device_get_name(dev, 0, name);
        clean(name);
        fprintf(list_fp, "V\t%s\t%s\t%llx\t%d\n", video_get_internal_name(c), name, (unsigned long long) dev->flags,
                !!video_card_available(c));
        if (!bios_choices("VB", video_get_internal_name(c), dev)) {
            probe_files[0] = 0;
            rom_probe_hook = probe_record;
            (void) video_card_available(c);
            rom_probe_hook = NULL;
            fprintf(list_fp, "VB\t%s\t*\t\t%s\n", video_get_internal_name(c), probe_files);
        }
    }

    fclose(list_fp);
    list_fp = NULL;
    return 1;
}
