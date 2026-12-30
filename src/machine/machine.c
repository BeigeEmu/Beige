/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Handling of the emulated machines.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2017-2020 Fred N. van Kempen.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/cassette.h>
#include <beige/cartridge.h>
#include <beige/dma.h>
#include <beige/pic.h>
#include <beige/pit.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/lpt.h>
#include <beige/serial.h>
#include <beige/gameport.h>
#include "cpu.h"
#include "cpu_smp.h"
#include <beige/video.h>
#include <beige/nvr.h>
#include <beige/acpi.h>
#include <beige/machine.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/isamem.h>
#include <beige/isarom.h>
#include <beige/pci.h>
#include <beige/chipset.h>
#include <beige/gdbstub.h>
#include <beige/plat_unused.h>

int bios_only = 0;

/* Beige: per-machine custom BIOS file. */
char machine_custom_bios[MAX_IMAGE_PATH_LEN] = { 0 };
int  machine_custom_bios_failed              = 0;
int machine;

static int   power_button_type = -1;
static void (*power_button_press)(void *priv);
static void *power_button_priv;

// int AT, PCI;

#ifdef ENABLE_MACHINE_LOG
int machine_do_log = ENABLE_MACHINE_LOG;

static void
machine_log(const char *fmt, ...)
{
    va_list ap;

    if (machine_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define machine_log(fmt, ...)
#endif

void
machine_set_power_button(int type, void (*press)(void *priv), void *priv)
{
    power_button_type  = press ? type : -1;
    power_button_press = press;
    power_button_priv  = press ? priv : NULL;
}

int
machine_power_button_type(void)
{
    return power_button_type;
}

void
machine_power_button_press(void)
{
    if (power_button_press != NULL)
        power_button_press(power_button_priv);
}

static int
machine_init_ex(int m)
{
    int ret = 0;

    is_pcjr = !!machine_has_bus(machine, MACHINE_BUS_SIDECAR);

    if (!bios_only) {
        /* Beige: not for machine_available()'s ROM probe (bios_only), which
           left a running machine without its power button (upstream PR 9080
           clears it there too). */
        machine_set_power_button(-1, NULL, NULL);

        machine_log("Initializing as \"%s\"\n", machine_getname(machine));

        machine_init_p1();

        machine_init_gpio();
        machine_init_gpio_acpi();
        acpi_board_hooks = &machine_acpi_board_hooks;

        machine_snd = NULL;

        is_vpc = 0;

        xtce_isa_base = 0;

        standalone_gameport_type = NULL;
        gameport_instance_id     = 0;

        /* Set up the architecture flags. */
#if 0
        AT = IS_AT(machine);
        PCI = IS_ARCH(machine, MACHINE_BUS_PCI);
#endif

        /* Beige: processor n is local APIC n unless the board says
           otherwise in its init (cpu_smp_set_apic_ids()). */
        cpu_smp_set_apic_ids(NULL, 0);

        cpu_reset_clock();
        cpu_set();
        pc_speed_changed();

        /* Reset the memory state. */
        if (!dump_missing)
            mem_reset();
        smbase = is_am486dxl ? 0x00060000 : 0x00030000;

        if (cassette_enable)
            device_add(&cassette_device);

        cart_reset();

        /* Prepare some video-related things if we're using internal
           or no video. */
        video_pre_reset(gfxcard[0]);

        /* Reset any ISA memory cards. */
        isamem_reset();

#if 0
        /* Reset any ISA ROM cards. */
        isarom_reset();
#endif

        /* Reset the fast off stuff. */
        cpu_fast_off_reset();

        pci_flags = 0x00000000;

        if (machines[m].nvr_device)
            device_add_params(machines[m].nvr_device, (void *) (uintptr_t) machines[m].nvr_params);
    }

    /* All good, boot the machine! */
    if (machines[m].init)
        ret = machines[m].init(&machines[m]);

    if (bios_only || !ret)
        return ret;

    /* Lab (BEIGE_SMP_LAB_DUAL): two processors find each other through
       their local APICs, which come with an I/O APIC device; a board that
       has none gets a plain 82093AA. */
    if ((cpu_smp_count > 1) && cpu_smp_lab_dual() && !ioapic_present()) {
        always_log("CPU: BEIGE_SMP_LAB_DUAL: this board has no I/O APIC; adding an 82093AA\n");
        device_add(&ioapic_device);
    }

    video_post_reset();

    return ret;
}

static void machine_custom_bios_apply(void);

void
machine_init(void)
{
    bios_only = 0;

    machine_set_p1_default(machines[machine].kbc_p1);
    machine_set_ps2();

    /* Create the GDB Stub socket before gdbstub_cpu_init looks for it.
       This is done outside of machine_init_ex so we only occupy the socket
       if we're actually starting a machine. */
    static int gdbstub_started = 0;
    if (!gdbstub_started) {
        gdbstub_started = 1;
        gdbstub_init();
    }

    machine_custom_bios_apply();

    (void) machine_init_ex(machine);
}

/* Beige: the machine's custom BIOS file becomes the BIOS override (rom.c)
   for this hard reset; --sys-bios wins over it. A file that cannot be read
   leaves the board's own BIOS. */
static void
machine_custom_bios_apply(void)
{
    machine_custom_bios_failed = 0;
    if (sys_bios_override_cli)
        return;

    bios_override_clear(&sys_bios_override);
    sys_bios_override_board_size = 0;
    if (machine_custom_bios[0] == '\0')
        return;

    if (bios_override_load_file(&sys_bios_override, machine_custom_bios))
        pclog("Custom BIOS: \"%s\", %u bytes\n", machine_custom_bios, sys_bios_override.size);
    else {
        machine_custom_bios_failed = 1;
        pclog("Custom BIOS: cannot read \"%s\" (1 byte to 1 MB): the board's own BIOS is used\n",
              machine_custom_bios);
    }
}

const char *
machine_get_flash_nvr_name(void)
{
    static char name[512];
    const char *base = machine_get_nvr_name_ex(machine);
    uint32_t    h    = 2166136261u; /* FNV-1a */

    if (sys_bios_override.data == NULL)
        return base;

    for (uint32_t i = 0; i < sys_bios_override.size; i++)
        h = (h ^ sys_bios_override.data[i]) * 16777619u;
    snprintf(name, sizeof(name), "%s_bios_%08x", base, h);

    return name;
}

uint32_t
machine_get_bios_size(int m)
{
    const device_t *dev = machine_get_device(m);
    int             old_bios_only;

    if ((m < 0) || (machines[m].init == NULL))
        return 0;

    /* A board with a BIOS choice: the chosen (or default) BIOS's size. An
       option with bios_fits is for a part on the board, such as the TS-3x00's
       DiskOnChip. */
    if ((dev != NULL) && (dev->config != NULL)) {
        for (const device_config_t *c = dev->config; c->type != CONFIG_END; c++) {
            if ((c->type == CONFIG_BIOS) && (c->bios_fits == NULL)) {
                const char *sel = config_get_string((char *) dev->name, (char *) c->name, (char *) c->default_string);
                return device_get_bios_file_size(dev, sel);
            }
        }
    }

    /* Otherwise the size its init asks bios_load*() for, probed as
       machine_available() probes for the files. */
    old_bios_only   = bios_only;
    bios_probe_size = 0;
    bios_only       = 1;
    (void) machine_init_ex(m);
    bios_only = old_bios_only;

    return bios_probe_size;
}

int
machine_available(int m)
{
    int             ret = 0;
    const device_t *dev = machine_get_device(m);

    if (dev != NULL)
        ret = machine_device_available(dev);
    /*
       Only via machine_init_ex() if the device is NULL or
       it lacks a CONFIG_BIOS field (or the CONFIG_BIOS field
       is not the first in list.
     */
    if (ret == 0) {
        bios_only = 1;

        ret = machine_init_ex(m);

        bios_only = 0;
    } else if (ret == -2)
        ret = 0;

    return !!ret;
}

void
pit_irq0_timer(int new_out, int old_out, UNUSED(void *priv))
{
    if (new_out && !old_out)
        picint(1);

    /* The request follows the input, unless the board holds a tick that came in
       while IRQ0 was masked. */
    if (!new_out && (!(pic.imr & 0x01) || !pic_keeps_masked_edge()))
        picintc(1);
}

/* The system devices every machine has, but for those flags says this one doesn't (MACHINE_NONSTANDARD_*). */
void
machine_common_init_ex(UNUSED(const machine_t *model), uint32_t flags)
{
    /* System devices first. */
    pic_init();
    dma_core_init();
    if (!(flags & MACHINE_NONSTANDARD_DMA))
        dma_init();

    if (!(flags & MACHINE_NONSTANDARD_PIT)) {
        uint8_t cpu_requires_fast_pit = is486 || (!is286 && is8086 && (cpu_s->rspeed >= 8000000));
        cpu_requires_fast_pit         = cpu_requires_fast_pit && !cpu_16bitbus;

        int pit_type = IS_AT(machine) ? PIT_8254 : PIT_8253;
        /* Select fast PIT if needed */
        if (((pit_mode == -1) && cpu_requires_fast_pit) || (pit_mode == 1))
            pit_type += 2;

        pit_common_init(pit_type, pit_irq0_timer, NULL);
    }
}

void
machine_common_init(const machine_t *model)
{
    machine_common_init_ex(model, 0);
}
