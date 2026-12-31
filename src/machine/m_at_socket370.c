/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of Socket 370 (PGA370) machines.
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
#include <beige/ioapic_routes.h>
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
#include <beige/clock.h>
#include <beige/postled.h>
#include <beige/sound.h>
#include <beige/snd_ac97.h>
#include <beige/thread.h>
#include <beige/timer.h>
#include <beige/network.h>
#include <beige/plat_unused.h>

/* i440LX */
int
machine_at_s370slm_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/s370slm/3LM1202.rom",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x12, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x14, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440lx_device);
    device_add(&piix4e_device);
    device_add_params(&w83977_device, (void *) (W83977TF | W83977_AMI | W83977_NO_NVR));
    device_add(&intel_flash_bxt_device);
    spd_register(SPD_TYPE_SDRAM, 0x7, 256);
    device_add(&w83781d_device);    /* fans: CPU, Fan 2, Chassis; temperatures: unused, CPU, unused */
    hwm_values.temperatures[0] = 0; /* unused */
    hwm_values.temperatures[2] = 0; /* unused */

    return ret;
}

int
machine_at_awo671r_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/awo671r/a08139c.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0C, PCI_CARD_SOUND,       4, 1, 2, 3);
    pci_register_slot(0x0D, PCI_CARD_VIDEO,       2, 3, 4, 1);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440bx_device);
    device_add(&piix4e_device);
    device_add_inst_params(&w83977_device, 1, (void *) (W83977EF | W83977_AMI | W83977_NO_NVR));
    device_add_inst_params(&w83977_device, 2, (void *) (W83977EF | W83977_NO_NVR));
    device_add(&sst_flash_39sf020_device);
    if (gfxcard[0] == VID_INTERNAL)
        device_add(machine_get_vid_device(machine));
    spd_register(SPD_TYPE_SDRAM, 0x3, 256);

    if (sound_card_current[0] == SOUND_INTERNAL)
        machine_snd = device_add(machine_get_snd_device(machine));

    return ret;
}

int
machine_at_ambx133_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/ambx133/mkbx2vg2.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440bx_device);
    device_add(&piix4e_device);
    device_add_params(&w83977_device, (void *) (W83977EF | W83977_AMI | W83977_NO_NVR));
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0x7, 256);
    device_add(&gl518sm_2d_device); /* fans: CPUFAN1, CPUFAN2; temperature: CPU */
    hwm_values.fans[1] += 500;
    hwm_values.temperatures[0] += 4;                         /* CPU offset */
    hwm_values.voltages[1] = RESISTOR_DIVIDER(12000, 10, 2); /* different 12V divider in BIOS (10K/2K?) */

    return ret;
}

int
machine_at_cubx_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/cubx/1008cu.004",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x04, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x07, PCI_CARD_IDE,         2, 3, 4, 1);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440bx_device);
    device_add(&piix4e_device);
    /* PANSWOUT# goes to the PIIX4 LID input (PANSWIN# is not connected), where
       the DSDT has the keyboard and mouse wake on GPE 0Bh; the BIOS sets
       LID_POL for the active low pulse. */
    device_add_params(&w83977_device, (void *) (W83977EF | W83977_AMI | W83977_NO_NVR | W83977_PANSWOUT_LID));
    device_add(machine_get_ide_device(machine));
    /* The owner's identification of its clock: Winbond's W83195R-08. */
    void *clock = device_add(ics9xxx_get(W83195R_08));
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 256);
    /* fans: Chassis, CPU, Power; temperatures: MB, JTPWR, CPU */
    machine_asus_jen(device_add(&as99127f_device), clock, ASUS_JEN_FS_PINS | ASUS_JEN_BUS);

    return ret;
}

static const device_config_t em440_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "em440",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "PhoenixBIOS 4.0 Release 6.0 - Revision 1.03B",
                .internal_name = "em440_103b",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 524288,
                .files         = { "roms/machines/em440/BIOS512K.ROM", "" }
            },
            {
                .name          = "PhoenixBIOS 4.0 Release 6.0 - Revision 1.04A",
                .internal_name = "em440",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/em440/BIOS256K.ROM", "" }
            },
            { .files_no = 0 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t em440_device = {
    .name          = "RadiSys Endura EM440",
    .internal_name = "em440",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = em440_config
};

int
machine_at_em440_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    int size = device_get_bios_file_size(machine_get_device(machine), device_get_config_bios("bios"));
    ret = bios_load_linear(fn, 0x00100000 - size, size, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x08, PCI_CARD_VIDEO,       1, 2, 3, 4); /* C&T 69030 */
    pci_register_slot(0x09, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x12, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x14, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    if (gfxcard[0] == VID_INTERNAL)
        device_add(machine_get_vid_device(machine));

    device_add(&i440bx_device);
    device_add(&piix4e_device);
    device_add_params(&pc87309_device, (void *) (PCX730X_15C | PCX730X_AMI | PC87309_PC87309));
    device_add(&micron_flash_x00_t_device);
    spd_register(SPD_TYPE_SDRAM, 0x7, 256);

    return ret;
}

/* i440ZX */
int
machine_at_acerv66ma_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/acerv66ma/acerv66ma.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x0B, PCI_CARD_SOUND,       3, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      3, 4, 1, 2);

    device_add(&i440zx_device);
    device_add(&piix4e_device);
    device_add_params(&fdc37mx0x_device, (void *) (FDC37M70X | FDC37XXX7 | FDC37C93X_NO_NVR));
    device_add_params(&winbond_flash_w29c020_device, (void *) SST_FORCE_128);
    spd_register(SPD_TYPE_SDRAM, 0x3, 128);

    if (sound_card_current[0] == SOUND_INTERNAL)
        machine_snd = device_add(machine_get_snd_device(machine));

    /* Beige: the on-board video; its BIOS is in the system BIOS. */
    if ((gfxcard[0] == VID_INTERNAL) && machine_get_vid_device(machine))
        device_add(machine_get_vid_device(machine));

    return ret;
}

int
machine_at_bl440zx_init(const machine_t *model)
{
    int ret;

    ret = bios_load_intel("roms/machines/bl440zx/P05-0012.BIO",
                          "roms/machines/bl440zx/P05-0012.BBO",
                          262144, 0);

    if (bios_only || !ret)
        return ret;
    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    /* The official Intel riser only has a single PCI slot, although the PCI IRQ table still defines
       three more slots, possibly intended for allowing the use of risers with more slots if Intel
       would have ever decided to make them. */
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x12, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x14, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x06, PCI_CARD_NETWORK,     4, 0, 0, 0);
    pci_register_slot(0x0C, PCI_CARD_SOUND,       2, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440zx_device);
    device_add(&piix4e_device);
    device_add_params(&fdc37mx0x_device, (void *) (FDC37B80X | FDC37XXX7 | FDC37C93X_NO_NVR | FDC37XXXX_370));
    /* TODO: Implement Intel E28F200 flash */
    device_add(&intel_flash_bxt_device);
    spd_register(SPD_TYPE_SDRAM, 0x3, 256);

    /* Beige: the on-board ATI Rage Pro Turbo AGP, bus 1 behind the
       82443ZX's AGP bridge (TPS Table 30); its BIOS is in the system BIOS. */
    if ((gfxcard[0] == VID_INTERNAL) && machine_get_vid_device(machine))
        device_add(machine_get_vid_device(machine));

    if ((net_cards_conf[0].device_num == NET_INTERNAL) && machine_get_net_device(machine))
        device_add(machine_get_net_device(machine));

    if (sound_card_current[0] == SOUND_INTERNAL) {
        device_add(machine_get_snd_device(machine));
        device_add(&cs4297a_device);
    }

    return ret;
}

int
machine_at_63a1_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/63a1/63a-q3.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x08, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      1, 2, 3, 4); /* Integrated Sound? */
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440zx_device);
    device_add(&piix4e_device);
    device_add_params(&w83977_device, (void *) (W83977EF | W83977_AMI | W83977_NO_NVR));
    device_add(&intel_flash_bxt_device);
    spd_register(SPD_TYPE_SDRAM, 0x3, 256);

    return ret;
}

/* SiS 600 */
int
machine_at_7sbb_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/7sbb/sbb12aa2.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1 | FLAG_TRC_CONTROLS_CPURST);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x11, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x02, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&sis_5600_device);
    device_add(&it8661f_device);
    device_add(&sst_flash_29ee020_device); /* assumed */

    return ret;
}

/* SiS 620 */
static const device_config_t me99_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "me99",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "AwardBIOS v6.0 - Revision 1004",
                .internal_name = "me99_1004",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/me99/ME9I1004.AWD", "" }
            },
            {
                .name          = "AwardBIOS v6.0 - Revision 1004.A",
                .internal_name = "me99_1004a",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/me99/me91004a.awd", "" }
            },
            {
                .name          = "AwardBIOS v6.0 - Revision 1007 Beta 002",
                .internal_name = "me99",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/me99/1007.002", "" }
            },
            { .files_no = 0 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t me99_device = {
    .name          = "ASUS ME-99",
    .internal_name = "me99",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = me99_config
};

int
machine_at_me99_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1 | FLAG_TRC_CONTROLS_CPURST);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x06, PCI_CARD_SOUND,       4, 1, 2, 3);
    pci_register_slot(0x08, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x02, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&sis_620_device);
    device_add_params(&w83877_device, (void *) (W83877TF | W83877_3F0));
    device_add(&sst_flash_29ee020_device);
    spd_register(SPD_TYPE_SDRAM, 0x3, 512);

    /* Voltage values for the SiS 5595 DAM */
    hwm_values.voltages[0] = 1168; /* Vcore */
    hwm_values.voltages[1] = 1952; /* 12V */
    hwm_values.voltages[2] = 1952; /* 3.3V, BIOS displays it as 3.54V */
    hwm_values.voltages[3] = 1984; /* 5V */
    hwm_values.voltages[4] = 2784; /* CPU temperature */

    if ((gfxcard[0] == VID_INTERNAL) && machine_get_vid_device(machine))
        device_add(machine_get_vid_device(machine));

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

static const device_config_t in620_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "in620_108",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "AwardBIOS v4.51PG - Revision 1.00",
                .internal_name = "in620_100",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/in620/102100.BIN", "" }
            },
            {
                .name          = "AwardBIOS v4.51PG - Revision 1.08 (Packard Bell)",
                .internal_name = "in620_108",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/in620/724108.bin", "" }
            },
            {
                .name          = "AwardBIOS v4.51PG - Revision 1.20 (Monorail)",
                .internal_name = "in620_120",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/in620/b620370.120", "" }
            },
            { .files_no = 0 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t in620_device = {
    .name          = "BCM IN620",
    .internal_name = "in620",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = in620_config
};

int
machine_at_in620_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1 | FLAG_TRC_CONTROLS_CPURST);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x02, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_SOUND,       1, 2, 3, 4);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x11, PCI_CARD_NORMAL,      3, 4, 1, 2);

    device_add(&sis_620_device);
    device_add_params(&w83877_device, (void *) (W83877TF | W83877_3F0));
    device_add(&amd_flash_29f002nbt_device);
    spd_register(SPD_TYPE_SDRAM, 0x3, 512);

    if ((gfxcard[0] == VID_INTERNAL) && machine_get_vid_device(machine))
        device_add(machine_get_vid_device(machine));

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

/* SMSC VictoryBX-66 */
int
machine_at_atc7020bxii_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/atc7020bxii/7020s102.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440bx_device);
    device_add(&slc90e66_device);
    device_add_params(&w83977_device, (void *) (W83977EF | W83977_AMI | W83977_NO_NVR));
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 256);

    return ret;
}

int
machine_at_m773_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/m773/010504s.rom",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x0C, PCI_CARD_SOUND,       4, 3, 0, 0);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440bx_device);
    device_add(&slc90e66_device);
    device_add(&it8671f_device);
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0x3, 256);
    device_add(&gl520sm_2d_device);  /* fans: CPU, Chassis; temperature: System */
    hwm_values.temperatures[0] += 2; /* System offset */
    hwm_values.temperatures[1] += 2; /* CPU offset */
    hwm_values.voltages[0] = 3300;   /* Vcore and 3.3V are swapped */
    hwm_values.voltages[2] = hwm_get_vcore();

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

/* VIA Apollo Pro */
int
machine_at_vim863s_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/vim863s/V0218SAG.BIN",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 0, 0);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x13, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x14, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    if ((sound_card_current[0] == SOUND_INTERNAL) && machine_get_snd_device(machine)->available())
        machine_snd = device_add(machine_get_snd_device(machine));

    device_add(&via_apro_device);
    device_add(&via_vt82c586b_device);
    device_add_params(&fdc37c669_device, (void *) 0);
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0x7, 256);

    return ret;
}

/* VIA Apollo Pro 133 */
int
machine_at_p6bap_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/p6bap/bapa14a.BIN",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0a, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0b, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0c, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0d, PCI_CARD_SOUND,       4, 3, 2, 1); /* assumed */
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);  /* Rebranded as ET82C693A */
    device_add_params(&via_vt82c596b_device, (void *) VIA_PIPC_NO_KBC); /* Rebranded as ET82C696B */
    device_add_params(&w83977_device, (void *) (W83977EF | W83977_AMI | W83977_NO_NVR));
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0x7, 256);
    device_add(&gl520sm_2d_device);  /* fans: CPU, Chassis; temperature: System */
    hwm_values.temperatures[0] += 2; /* System offset */
    hwm_values.temperatures[1] += 2; /* CPU offset */
    hwm_values.voltages[0] = 3300;   /* Vcore and 3.3V are swapped */
    hwm_values.voltages[2] = hwm_get_vcore();

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

/* VIA Apollo Pro 133A */
int
machine_at_6via90ap_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/6via90ap/90ap10.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);
    device_add(&via_vt82c686b_device); /* fans: CPU1, CPU2; temperatures: CPU, System, unused */
    device_add(ics9xxx_get(ICS9250_18));
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0x7, 1024);
    hwm_values.temperatures[0] += 2; /* CPU offset */
    hwm_values.temperatures[1] += 2; /* System offset */
    hwm_values.temperatures[2] = 0;  /* unused */

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine)); /* ALC100P identified on similar Acorp boards (694TA, 6VIA90A1) */

    return ret;
}

int
machine_at_cuv4xls_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/cuv4xls/1005LS.001",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x04, PCI_CARD_SOUTHBRIDGE, 4, 1, 2, 3);
    pci_register_slot(0x05, PCI_CARD_SOUND,       3, 0, 0, 0);
    pci_register_slot(0x06, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x07, PCI_CARD_NORMAL,      2, 3, 0, 0);
    pci_register_slot(0x08, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x14, PCI_CARD_NORMAL,      4, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);
    device_add(&via_vt82c686b_device);
    void *clock = device_add(ics9xxx_get(ICS9250_18));
    /* Its BIOS sets the clock's byte count to 21 and programs it stepless, M/N
       past the ICS9250-18's six registers: a bigger part, not identified. */
    ics9xxx_set_extended(clock);
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 1024);
    /* fans: Chassis, CPU, Power; temperatures: MB, JTPWR, CPU. The BIOS checks
       VCORE (in0) against the processor's VID, as the CUV4X-D's does: without
       the VID it stopped every POST at "Hardware Monitor found an error". */
    void *hwm = device_add(&as99127f_device);
    lm78_set_cpu_vid(hwm);
    machine_asus_jen(hwm, clock, ASUS_JEN_BUS);

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

static const device_config_t cairo5_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "ms6309",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "AMIBIOS 6 (071595) - Revision 1.5",
                .internal_name = "ms6309_15",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cairo5/a6309vms.150", "" }
            },
            {
                .name          = "AMIBIOS 6 (071595) - Revision 1.9",
                .internal_name = "ms6309",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cairo5/a6309vms.190", "" }
            },
            {
                .name          = "PhoenixBIOS 4.0 Release 6.0 - Revision 08BV (Samsung)",
                .internal_name = "cairo5",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cairo5/08BV.BIN", "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "disable_apic",
        .description    = "Disable APIC",
        .type           = CONFIG_BINARY,
        .default_int    = 0,
        .default_string = NULL,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t cairo5_device = {
    .name          = "MSI MS-6309",
    .internal_name = "cairo5",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = cairo5_config
};

int
machine_at_cairo5_init(const machine_t *model)
{
    /* The 686A's I/O APIC has the ISA IRQs on their own inputs and PIRQA-D#
       on 16-19. */
    static const ioapic_legacy_irq_routing_t cairo5_irq_routing = {
        .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
        .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA
    };
    int         ret = 0;
    const char *fn;
    void *pipc;
    void *ioapic;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      1, 2, 3, 0);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      2, 3, 0, 1);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      3, 0, 1, 2);
    pci_register_slot(0x11, PCI_CARD_NORMAL,      0, 1, 2, 3);
    pci_register_slot(0x12, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);
    pipc = device_add(&via_vt82c686a_device);
    device_add(&winbond_flash_w29c020_device);
    spd_register(SPD_TYPE_SDRAM, 0x7, 1024);

    /* The 686A's internal I/O APIC. The board's BIOSes build no MP table
       and turn the APIC off through Rx77[4] late in POST. */
    ioapic = device_add_params(&ioapic_validated_up_device,
                               (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT | IOAPIC_VARIANT_VIA));
    ioapic_set_legacy_irq_routing(ioapic, &cairo5_irq_routing);
    via_pipc_set_ioapic(pipc, ioapic);

    return ret;
}

static const device_config_t ms6318_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "ms6318",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "AwardBIOS v6.00PG - Revision 1.1",
                .internal_name = "ms6318_110",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/w6318vms.110", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 1.2",
                .internal_name = "ms6318",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/w6318vms.120", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 7.1B5E (Elonex OEM)",
                .internal_name = "ms6318_715",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/w6318ve1.715", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 1.0B9 (Fujitsu-Siemens OEM)",
                .internal_name = "ms6318_109",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/ms-6318-ver5.bin", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 1.8 (HP Pavilion A7xx)",
                .internal_name = "ms6318_180",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/med2000v2.bin", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 1.9 (HP Pavilion A8xx)",
                .internal_name = "ms6318_190",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/med2000.bin", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 2.02 (HP Medion 2000A)",
                .internal_name = "ms6318_202",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/ms6318hp.bin", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 1.3 (Medion MED 2000)",
                .internal_name = "ms6318_130",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/ms6318.bin", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 7.51 (Medion MD6318)",
                .internal_name = "ms6318_751",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6318/bios.rom", "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "disable_apic",
        .description    = "Disable APIC",
        .type           = CONFIG_BINARY,
        .default_int    = 0,
        .default_string = NULL,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ms6318_device = {
    .name          = "MSI MS-6318",
    .internal_name = "ms6318",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ms6318_config
};

int
machine_at_ms6318_init(const machine_t *model)
{
    /* The 686B's I/O APIC has the ISA IRQs on their own inputs and PIRQA-D#
       on 16-19. */
    static const ioapic_legacy_irq_routing_t ms6318_irq_routing = {
        .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
        .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA
    };
    int         ret = 0;
    const char *fn;
    void       *pipc;
    void       *ioapic;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x0C, PCI_CARD_SOUND,       3, 4, 1, 2);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);
    pipc = device_add(&via_vt82c686b_device); /* fans: CPU1, CPU2; temperatures: CPU, System, unused */
    device_add(&sst_flash_39sf020_device); /* assumed */
    spd_register(SPD_TYPE_SDRAM, 0x7, 1024);

    /* The 686B's internal I/O APIC, which the Elonex, Fujitsu-Siemens and
       Medion 7.51 BIOSes describe in their MP table. */
    ioapic = device_add_params(&ioapic_validated_up_device,
                               (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT | IOAPIC_VARIANT_VIA));
    ioapic_set_legacy_irq_routing(ioapic, &ms6318_irq_routing);
    via_pipc_set_ioapic(pipc, ioapic);

    hwm_values.temperatures[0] += 2; /* CPU offset */
    hwm_values.temperatures[1] += 2; /* System offset */
    hwm_values.temperatures[2] = 0;  /* unused */

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));
    device_add(&vt1611a_device); /* for both VIA and CT5880 options */

    return ret;
}

int
machine_at_m790mr_init(const machine_t *model)
{
    /* The 686A's I/O APIC has the ISA IRQs on their own inputs, and PIRQ
       A-D on INTIN16-19. The BIOS's MP table puts each PCI interrupt on the
       input of the IRQ it steered that PIRQ to (00:0A INTA# on INTIN5 with
       PIRQC# at IRQ5), level and active low, while its ACPI _PRT puts it on
       the PIRQ's own input (00:09 INTA# on GSI 17), so the steered PIRQs
       reach the I/O APIC both ways. */
    static const ioapic_legacy_irq_routing_t m790mr_irq_routing = {
        .irq_to_intin     = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
        .pirq_to_intin    = IOAPIC_PIRQ_ROUTE_82093AA,
        .pirq_steered_isa = 1
    };
    void *pipc;
    void *ioapic;
    int   ret;

    ret = bios_load_linear("roms/machines/m790mr/010914s.rom",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);
    pipc = device_add(&via_vt82c686a_device);
    device_add(&sst_flash_39sf020_device); /* assumed */
    spd_register(SPD_TYPE_SDRAM, 0x7, 1024);

    /* The 686A's internal I/O APIC. The BIOS is AMI, so the MP table is in
       place by POST code 00h (IOAPIC_POST_TRIGGER_AMI). */
    ioapic = device_add_params(&ioapic_validated_up_device,
                               (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT | IOAPIC_POST_TRIGGER_AMI | IOAPIC_VARIANT_VIA));
    ioapic_set_legacy_irq_routing(ioapic, &m790mr_irq_routing);
    via_pipc_set_ioapic(pipc, ioapic);

    hwm_values.temperatures[0] += 2; /* CPU offset */
    hwm_values.temperatures[1] += 2; /* System offset */
    hwm_values.temperatures[2] = 0;  /* unused */

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

/* Beige: the Intel 815EP + ICH2 boards (intel_i815.c, intel_ich2.c). The
   GMCH is device 0 with its AGP bridge at device 1 (bus 1), the ICH2's LPC
   bridge and functions device 31 and its hub interface to PCI bridge device
   30, the PCI slots behind it (bus 2). Each board's PCI IRQ routing table
   ($PIR) gives the wiring: the ICH2's own INTA/INTB/INTC/INTD on PIRQA, B,
   H and D, the slots on PIRQA-H (1-8 here). */

/* Beige: the clock synthesizer machine_at_ich2_common_init() fitted (the 815's
   CK815), for the board's own setup after it. */
static void *ich2_clock;
static void *ich2_sb; /* the ICH2 itself, for the boards that wire its SCI to their I/O APIC */

/* Beige: the JEN jumper of the ASUS boards with an AS99127F, its 84h bit 0
   (set in jumper mode, read by the boot block). JumperFree, the BIOS opens
   Setup once for a processor just fitted (82h bit 0 clear), sets the bus
   clock it is asked for through the clock synthesizer and resets through
   CLKRST; the processor then runs at that clock and its own multiplier
   (cpu_bus_switch()). In jumper mode the clock's writes change nothing, as
   before. */
static void
asus_jen_bus(uint32_t hz)
{
    cpu_bus_switch((double) hz);
}

static void
asus_jen_fs(void *priv, uint8_t fs)
{
    ics9xxx_set_fs_pins(priv, fs);
}

/* JumperFree, by board:
   - ASUS_JEN_BUS: the BIOS sets the chosen frequency over the SMBus (the
     P3V4X, CUV4X-LS, CUV4X-D, P3B-F, CUBX; the CUSL2-C's ICS94201 has its
     own hook) and the processor follows it;
   - ASUS_JEN_FS_PINS: the 440BX boards also drive the clock's FS pins from
     the AS99127F's 88h counter (F000:B54C on the P3B-F pulses 80h bit 0 until
     88h matches, resets, and reads the pins back from the clock's bytes 4-5,
     resetting through CF9h until they agree), latched at each reset from the
     configured bus's pins on. Their boot blocks program byte 0 (software
     select, 66.8 MHz) before that reset and Setup's choice after it, so the
     pins only reach the readback bits (P3B-F: ICS9250-08, board photo; CUBX:
     W83195R-08, the owner's identification). */
void
machine_asus_jen(void *hwm, void *clock, int flags)
{
    const int jumperfree = machine_get_config_int("jumperfree");

    lm78_as99127f_set_gpi(hwm, jumperfree ? 0x00 : 0x01);
    if (!jumperfree || !clock)
        return;
    if (flags & ASUS_JEN_BUS)
        ics9xxx_set_bus_hook(clock, asus_jen_bus);
    if (flags & ASUS_JEN_FS_PINS)
        lm78_as99127f_set_fs_hook(hwm, ics9xxx_get_fs_pins(clock), asus_jen_fs, clock);
}

static const device_config_t asus_jen_config[] = {
    // clang-format off
    {
        .name        = "jumperfree",
        .description = "JumperFree mode (JEN)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t cusl2c_device = {
    .name          = "ASUS CUSL2-C",
    .internal_name = "cusl2c_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = asus_jen_config
};

const device_t cuv4xls_device = {
    .name          = "ASUS CUV4X-LS",
    .internal_name = "cuv4xls_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = asus_jen_config
};

const device_t cubx_device = {
    .name          = "ASUS CUBX",
    .internal_name = "cubx_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = asus_jen_config
};

const device_t p3v4x_device = {
    .name          = "ASUS P3V4X",
    .internal_name = "p3v4x_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = asus_jen_config
};

/* The ICH2 hub bridge's secondary bus (the board's PCI slots and the
   integrated LAN controller, device 08h). */
static uint8_t ich2_hub_bus;

static void
machine_at_ich2_common_init_flash(const machine_t *model, const device_t *mch, const uint8_t (*slots)[5], int nslots,
                                  const device_t *flash, const device_t *clock)
{
    uint8_t bus;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);
    pci_register_slot(0x1E, PCI_CARD_BRIDGE,      0, 0, 0, 0);
    pci_register_slot(0x1F, PCI_CARD_SOUTHBRIDGE, 1, 2, 8, 4);
    /* The 82815's internal graphics, device 2, on INTA# (PIRQA). */
    if (mch == &i815e_device)
        pci_register_slot(0x02, PCI_CARD_VIDEO, 1, 0, 0, 0);

    device_add(mch);
    ich2_sb = device_add(&ich2_device);
    bus = pci_bridge_get_bus_index(device_add(&ich2_hub_bridge_device));
    ich2_hub_bus = bus;
    for (int i = 0; i < nslots; i++)
        pci_register_bus_slot(bus, slots[i][0], PCI_CARD_NORMAL, slots[i][1], slots[i][2], slots[i][3], slots[i][4]);

    /* The CK815 clock synthesizer: the BIOSes program it at the start of
       POST, a 25-byte SMBus block write, and stop if it does not answer. The
       board's own part when it is known (clock), else the ICS9250-08. */
    if ((mch == &i815ep_device) || (mch == &i815e_device))
        ich2_clock = device_add(clock ? clock : ics9xxx_get(ICS9250_08));
    device_add(flash);
    /* The 845 takes 64 Mbit and larger SDRAM only (12-13 row bits, 4 banks:
       its BIOS stops at POST EEh on anything else): modules of 128 MB up,
       rows past 128 MB with 10 or 11 column bits (256/512 MB rows, 13 x 10
       and 13 x 11), and 1 GB modules: 3 GB in its three DIMMs. */
    if (mch == &i845_device)
        spd_register_ex(SPD_TYPE_SDRAM, 0x7, 128, 1024, 13);
    else
        spd_register_ex(SPD_TYPE_SDRAM, 0x7, 0, 512, 0);
}

static void
machine_at_ich2_common_init(const machine_t *model, const device_t *mch, const uint8_t (*slots)[5], int nslots)
{
    machine_at_ich2_common_init_flash(model, mch, slots, nslots, &sst_flash_49lf002_device, NULL);
}

/* Beige: the ASUS P4B, Intel 845 (SDR) + ICH2, Socket 478. Its $PIR wires
   the slots as the CUSL2-C's (devices 09h-0Dh on PIRQE-H, 0Eh on PIRQC/D/
   A/B); device 08h on bus 2 (PIRQE, the CNR's LAN) is not fitted. Winbond
   W83627HF Super I/O and the ASUS AS99127F hardware monitor, as the
   CUSL2-C's; the ALC201A codec is stood in for by the ALC100 (the same
   family; Realtek's drivers take both). The JEN jumper chooses the bus and
   ratio from the DIP switches (the FWH's GPI[3:0]) or, JumperFree, from
   Setup through the ICS950227 clock: AS99127F 84h bit 0, set in jumper
   mode. JumperFree opens Setup once for a processor just fitted (AS99127F
   82h bit 0 clear) and resets through CLKRST to apply what was chosen,
   which the processor follows (cpu_bus_switch()). */
static const device_config_t p4b_config[] = {
    // clang-format off
    {
        .name        = "jumperfree",
        .description = "JumperFree mode (JEN)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t p4b_device = {
    .name          = "ASUS P4B",
    .internal_name = "p4b_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = p4b_config
};

int
machine_at_p4b_init(const machine_t *model)
{
    static const uint8_t slots[6][5] = {
        { 0x09, 6, 7, 8, 5 }, { 0x0a, 7, 8, 5, 6 }, { 0x0b, 8, 5, 6, 7 },
        { 0x0c, 5, 6, 7, 8 }, { 0x0d, 6, 7, 8, 5 }, { 0x0e, 3, 4, 1, 2 }
    };
    int ret;

    ret = bios_load_linear("roms/machines/p4b/p4b1013.004",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_ich2_common_init(model, &i845_device, slots, 6);

    {
        /* The ICH2's I/O APIC, which the BIOS's MADT lists (ID 2): ISA IRQs
           on 0-15, PIRQA-H on 16-23; the processor's local APIC with it. */
        static const ioapic_legacy_irq_routing_t ich2_irq_routing = {
            .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
            .pirq_to_intin = IOAPIC_PIRQ_ROUTE_ICH2
        };
        void *ioapic = device_add(&ioapic_ich2_device);

        ioapic_set_legacy_irq_routing(ioapic, &ich2_irq_routing);
        /* Its BIOS steers SCI to IRQ 22 (ACPI_CNTL 16h), an input of this one. */
        ich2_set_ioapic(ich2_sb, ioapic);
    }

    device_add_params(&w83977_device, (void *) (W83627HF | W83977_AMI | W83977_NO_NVR));
    void *hwm = device_add(&as99127f_device);
    lm78_set_cpu_vid(hwm);
    machine_asus_jen(hwm, NULL, 0);
    /* The CK-408 clock synthesizer at SMBus 69h: the BIOS reads it, sets its
       byte count to 23 and writes all its bytes back at every POST; in
       JumperFree mode it programs the CPU clock (M/N), which the processor
       follows at its own multiplier. */
    ics950227_set_bus_hook(device_add(&ics950227_device), cpu_bus_switch);
    /* The two-digit POST code display the BIOS drives at SMBus 2Bh. */
    device_add(&asus_postled_device);
    /* The FWH's GPI[3:0] are the ratio switches: the boot block (F000:6E10)
       takes the ICH2's FREQ_STRAP from them, inverted, through a table, and
       when it differs writes it and resets through a routine that calls on
       its ROM stack and returns into F000:0BD6, never reaching CF9h. With
       all four low the table gives 1111b, FREQ_STRAP's own default, and the
       boot block never resets (with GPI unanswered it wanted 0000b: every
       warm boot after an OS restart stopped in the flash's ESCD block). */
    sst_flash_set_fwh_gpi(0x10);

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

static void
cusl2c_fs(void *priv, uint8_t fs)
{
    ics94201_set_fs_pins(priv, fs);
}

int
machine_at_cusl2c_init(const machine_t *model)
{
    /* $PIR: devices 09h-0Dh on PIRQE-H, 0Eh on PIRQC/D/A/B. */
    static const uint8_t slots[6][5] = {
        { 0x09, 6, 7, 8, 5 }, { 0x0a, 7, 8, 5, 6 }, { 0x0b, 8, 5, 6, 7 },
        { 0x0c, 5, 6, 7, 8 }, { 0x0d, 6, 7, 8, 5 }, { 0x0e, 3, 4, 1, 2 }
    };
    int ret;

    /* A 4 Mbit firmware hub, the 256 KB BIOS in its top half: the BIOS's
       flash code knows only 4 Mbit parts (82802AB, M50FW040, SST 49LF004A)
       and keeps the ESCD and DMI data in the lower half (FFF90000h-
       FFFBFFFFh). With a 2 Mbit part it found no flash: "ERROR -- Can't
       Write ESCD" at every boot. */
    ret = bios_load_linear("roms/machines/cusl2c/1014c.001",
                           0x000c0000, 524288, 0);

    if (bios_only || !ret)
        return ret;

    /* Its clock is an ICS94201 (board photos). */
    machine_at_ich2_common_init_flash(model, &i815ep_device, slots, 6, &sst_flash_49lf004_device, &ics94201_device);

    device_add_params(&w83977_device, (void *) (W83627HF | W83977_AMI | W83977_NO_NVR));
    /* fans: Chassis, CPU, Power; temperatures: MB, JTPWR, CPU. The BIOS
       reports a hardware monitor error unless Vcore matches the VID. */
    void *hwm = device_add(&as99127f_device);
    lm78_set_cpu_vid(hwm);
    machine_asus_jen(hwm, NULL, 0);
    /* JumperFree, the processor follows the clock the BIOS programs. */
    if (machine_get_config_int("jumperfree")) {
        ics94201_set_bus_hook(ich2_clock, cpu_bus_switch);
        /* The AS99127F's 88h counter drives FS3-FS0, from 0 at power-on
           (the 66 MHz the board starts at JumperFree): the BIOS steps it to
           the setting whose ratio it wants (0, VCO / 6 for its 66-83 MHz)
           and programs the VCO for the chosen speed in bytes 14-15. */
        lm78_as99127f_set_fs_hook(hwm, 0, cusl2c_fs, ich2_clock);
    }

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

int
machine_at_j815epda_init(const machine_t *model)
{
    /* $PIR (as the BIOS completes it): devices 07h, 09h-0Bh on PIRQA-D,
       0Dh and 0Ch on PIRQE-H. */
    static const uint8_t slots[6][5] = {
        { 0x07, 1, 2, 3, 4 }, { 0x09, 2, 3, 4, 1 }, { 0x0a, 3, 4, 1, 2 },
        { 0x0b, 4, 1, 2, 3 }, { 0x0d, 5, 6, 7, 8 }, { 0x0c, 6, 7, 8, 5 }
    };
    int ret;

    ret = bios_load_linear("roms/machines/j815epda/815EPAA2.BIN",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_ich2_common_init(model, &i815ep_device, slots, 6);

    device_add_params(&w83977_device, (void *) (W83627HF | W83977_AMI | W83977_NO_NVR));

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

int
machine_at_6a815epq_init(const machine_t *model)
{
    /* $PIR (as the BIOS completes it): devices 00h-04h and 07h, all on
       PIRQA-D. */
    static const uint8_t slots[6][5] = {
        { 0x00, 1, 2, 3, 4 }, { 0x01, 2, 3, 4, 1 }, { 0x02, 3, 4, 1, 2 },
        { 0x03, 4, 1, 2, 3 }, { 0x04, 1, 2, 3, 4 }, { 0x07, 1, 2, 3, 4 }
    };
    int ret;

    ret = bios_load_linear("roms/machines/6a815epq/epqv22.bin",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_ich2_common_init(model, &i815ep_device, slots, 6);

    device_add_params(&w83977_device, (void *) (W83627HF | W83977_AMI | W83977_NO_NVR));

    return ret;
}

/* Beige: the QDI P6I845/P2I (PlatiniX 2I), Intel 845 (SDR) + ICH2, Socket
   478: Winbond W83627HF Super I/O with its hardware monitor, AD1881A codec,
   the ICH2's LAN controller, an SB-Link header and one ISA slot behind an
   ITE IT8888F PCI-to-ISA bridge (device 06h on the hub bridge's bus). The
   BIOS clears the ICH2's HIDE_ISA, turns the bridge's subtractive decode on
   and hides it again; it routes every DMA channel to PC/PCI (PCI_DMA_CFG
   5455h), for the bridge and the header. It describes no I/O APIC. */
static const device_config_t p6i845p2i_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "p2i_v20",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Award Modular BIOS v6.00PG - Revision V2.0SLCP",
                .internal_name = "p2i_v20",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/p6i845p2i/P2i_v20.bin", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision V1.1SLCP",
                .internal_name = "p2i_v11",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/p6i845p2i/P2i_v11.bin", "" }
            },
            { .files_no = 0 }
        },
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t p6i845p2i_device = {
    .name          = "QDI P6I845/P2I (PlatiniX 2I)",
    .internal_name = "p6i845p2i",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = p6i845p2i_config
};

int
machine_at_p6i845p2i_init(const machine_t *model)
{
    static const uint8_t slots[5][5] = {
        { 0x09, 6, 7, 8, 5 }, { 0x0a, 7, 8, 5, 6 }, { 0x0b, 8, 5, 6, 7 },
        { 0x0c, 5, 6, 7, 8 }, { 0x0d, 6, 7, 8, 5 }
    };
    int         ret = 0;
    const char *fn;
    void       *isa;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_ich2_common_init(model, &i845_device, slots, 5);

    pci_register_bus_slot(ich2_hub_bus, 0x06, PCI_CARD_BRIDGE, 0, 0, 0, 0);
    isa = device_add(&it8888_device);
    it8888_set_hidden_hook(isa, ich2_isa_bridge_hidden, ich2_sb);
    it8888_set_subtractive_hook(isa, ich2_set_isa_subtractive, ich2_sb);

    /* The ICH2's LAN controller: device 08h, INTA# on PIRQE. */
    pci_register_bus_slot(ich2_hub_bus, 0x08, PCI_CARD_NETWORK, 5, 6, 7, 8);
    if ((net_cards_conf[0].device_num == NET_INTERNAL) && machine_get_net_device(machine))
        device_add(machine_get_net_device(machine));

    /* Its hardware monitor is at the Super I/O's logical device Bh. */
    device_add_params(&w83977_device, (void *) (W83627HF | W83977_AMI | W83977_NO_NVR));

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

static const device_config_t m6tsl_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "tsl0425f",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Award Modular BIOS v6.00PG - Revision TSL0425F",
                .internal_name = "tsl0425f",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 524288,
                .files         = { "roms/machines/m6tsl/tsl0425f.bin", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision TSL0425B",
                .internal_name = "tsl0425b",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 524288,
                .files         = { "roms/machines/m6tsl/tsl0425b.bin", "" }
            },
            { .files_no = 0 }
        },
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t m6tsl_device = {
    .name          = "Biostar M6TSL",
    .internal_name = "m6tsl",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = m6tsl_config
};

/* Beige: the Biostar M6TSL, an 815E (82815 GMCH + ICH2) board with a
   National PC87366 Super I/O whose VLM, TMS and fan monitor are the
   board's hardware monitor. Its integrated graphics is the GMCH's device 2
   (i815_gfx_device), its video BIOS inside the system BIOS. */
int
machine_at_m6tsl_init(const machine_t *model)
{
    /* $PIR (as the BIOS completes it): bus 2 devices 07h, 00h, 0Ah, 05h,
       04h and 03h (slots 3-8) on PIRQA-D; device 08h (slot 2), on PIRQE-H,
       is the ICH2's LAN controller (with the board's 82562 PHY). */
    static const uint8_t slots[6][5] = {
        { 0x07, 1, 2, 3, 4 }, { 0x00, 2, 3, 4, 1 }, { 0x0a, 4, 1, 2, 3 },
        { 0x05, 3, 4, 1, 2 }, { 0x04, 2, 3, 4, 1 }, { 0x03, 1, 2, 3, 4 }
    };
    int         ret = 0;
    const char *fn;
    void       *sio;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x00080000, 524288, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    /* 512 KB: a 4 Mbit firmware hub. */
    machine_at_ich2_common_init_flash(model, &i815e_device, slots, 6, &sst_flash_49lf004_device, NULL);

    /* The 815E's internal graphics (the BIOS holds its video BIOS). */
    if (gfxcard[0] == VID_INTERNAL)
        device_add(machine_get_vid_device(machine));

    /* The ICH2's LAN controller: B2:D8, INTA# on PIRQE. */
    pci_register_bus_slot(ich2_hub_bus, 0x08, PCI_CARD_NETWORK, 5, 6, 7, 8);
    if ((net_cards_conf[0].device_num == NET_INTERNAL) && machine_get_net_device(machine))
        device_add(machine_get_net_device(machine));

    sio = device_add(&pc87366_device);

    /* The PC Health page's channels and dividers, worked out from what the
       BIOS shows for known inputs (BEIGE_PC87366_PROBE): AVI1 +5V / 2, AVI2
       Vcore / 2.513, AVI3 VTT, AVI4 2.5 V / 1.735, AVI5 +12V / 6, AVI6 -12V
       as 1.003 - 5 x AVI6, AVDD the 3.3 V supply; the TMS's remote diode 1
       is the CPU, its local diode the system; fan monitor 1 the CPU fan,
       0 the system fan. The BIOS uses the internal VREF. */
    pc87366_set_vlm_input(sio, 1, 2500);
    pc87366_set_vlm_input(sio, 2, (hwm_get_vcore() * 1000) / 2513);
    pc87366_set_vlm_input(sio, 3, 1500);
    pc87366_set_vlm_input(sio, 4, (2500 * 1000) / 1735);
    pc87366_set_vlm_input(sio, 5, 2000);
    pc87366_set_vlm_input(sio, 6, 2601);
    pc87366_set_temperature(sio, 0, 40);
    pc87366_set_temperature(sio, 1, 0);
    pc87366_set_temperature(sio, 2, 30);
    pc87366_set_fan(sio, 0, 2700);
    pc87366_set_fan(sio, 1, 4500);

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));

    return ret;
}

/* Beige: dual-processor boards (2026-11-12). */

/* Beige: ABIT's SoftMenu. After setting the CPU clock the BIOS writes to
   I/O port 0D90h and waits in a JMP $ for the board to reset it (the same
   code is in the BE6-II, BP6 and VP6 boot blocks): taken as a hard reset,
   through the chipset's reset control. The register keeps what was
   written across that reset, and the boot block reads it back (the VP6's
   bits 3-0) to see the setting took. */
static uint8_t abit_softmenu_latch = 0xff;

static uint8_t
abit_softmenu_read(uint16_t port, void *priv)
{
    (void) priv;

    return (port == 0x0d90) ? abit_softmenu_latch : 0xff;
}

static void
abit_softmenu_reset_write(uint16_t port, uint8_t val, void *priv)
{
    (void) priv;

    if (port == 0x0d90) {
        pclog("ABIT SoftMenu: reset (port 0D90h = %02X)\n", val);
        abit_softmenu_latch = val;
        pci_write(0xcf9, 0x06, NULL);
    }
}

static void
abit_softmenu_reset_init(void)
{
    abit_softmenu_latch = 0xff;
    io_sethandler(0x0d90, 0x0002, abit_softmenu_read, NULL, NULL, abit_softmenu_reset_write, NULL, NULL, NULL);
}

/* Beige: the VP6's clock generator (ICS9xxx_ABIT_VP6 in clock_ics9xxx.c: the
   part is not named, its FS3:0 table is the ICS9250-18's, which gives exactly the
   manual's SoftMenu III external clocks). The 0D90h code above is the multiplier
   pins' (the low bits follow SoftMenu's multiplier), which Socket 370 parts
   ignore; the bus clock is set here, over SMBus: after each SoftMenu reset (and
   at power-on) the POST sets it to the CMOS setting, then measures the processor
   ("CPU is unworkable or has been changed" when it is not at the setting). */

/* The CPU entry of the running family with the same (locked) multiplier at a
   bus clock, or -1. Socket 370 processors ignore the multiplier pins, so the bus
   clock is all SoftMenu changes; Beige runs only its table's speeds. */
static int
abit_softmenu_cpu_at(uint32_t bus)
{
    for (int i = 0; cpu_f->cpus[i].cpu_type != 0; i++) {
        const CPU *c = &cpu_f->cpus[i];

        if ((c->multi == cpu_dmulti) && cpu_is_eligible(cpu_f, i, machine)) {
            const double want = (double) bus * c->multi;

            if ((c->rspeed > (want * 0.99)) && (c->rspeed < (want * 1.01)))
                return i;
        }
    }
    return -1;
}

/* The generator changes the bus clock on the fly, and so does the processor:
   the entry of its family at the new clock with its (locked) multiplier, taken
   at once (cpu_speed_switch(): the speed only; the configured processor
   stays, and is what the next power-on starts at). The BIOS measures the
   processor right after setting the clock and goes back to 100 MHz when it is
   not at it. A clock with no entry at
   that multiplier (the POST's passing 80 MHz, 66 MHz for a 6x part...) leaves
   the processor at its last speed. */
static void
vp6_clk_bus_changed(uint32_t hz)
{
    const double cur = cpu_busspeed;
    int          n;

    if (((double) hz < (cur * 1.01)) && ((double) hz > (cur * 0.99)))
        return;
    n = abit_softmenu_cpu_at(hz);
    if ((n < 0) || (n == cpu_effective))
        return;
    pclog("ABIT SoftMenu: bus clock %.1f MHz: the processor runs as %s %s\n", hz / 1000000.0, cpu_f->name, cpu_f->cpus[n].name);
    cpu_speed_switch(n);
}

static void
vp6_clk_init(void)
{
    ics9xxx_set_bus_hook(device_add(ics9xxx_get(ICS9xxx_ABIT_VP6)), vp6_clk_bus_changed);
}

static const device_config_t bp6_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "bp6_ru",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Award Modular BIOS v4.51PG - Revision LP",
                .internal_name = "bp6_lp",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/bp6/BP6_LP.BIN", "" }
            },
            {
                .name          = "Award Modular BIOS v4.51PG - Revision NJ",
                .internal_name = "bp6_nj",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/bp6/BP6_NJ.BIN", "" }
            },
            {
                .name          = "Award Modular BIOS v4.51PG - Revision QQ",
                .internal_name = "bp6_qq",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/bp6/BP6_QQ.BIN", "" }
            },
            {
                .name          = "Award Modular BIOS v4.51PG - Revision RU beta 00",
                .internal_name = "bp6_ru_b00",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/bp6/bp6-bios-125-bp6ru125.bin", "" }
            },
            {
                .name          = "Award Modular BIOS v4.51PG - Revision RU",
                .internal_name = "bp6_ru",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/bp6/BP6_RU.BIN", "" }
            },
            {
                .name          = "Award Modular BIOS v4.51PG - Revision RU (no HPT366 BIOS)",
                .internal_name = "bp6_ru_nohpt",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/bp6/BP6_RU_NOHPT.bin", "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "disable_apic",
        .description    = "Disable APIC",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t bp6_device = {
    .name          = "ABIT BP6",
    .internal_name = "bp6",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = bp6_config
};

/* The ABIT BP6: 440BX, PIIX4E, an 82093AA I/O APIC, two Socket 370s, a
   Winbond W83977 Super I/O, a W83782D and an onboard HPT366. PCI devices
   from the BIOS's $PIR table (RU). */
int
machine_at_bp6_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);
    abit_softmenu_reset_init();

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x13, PCI_CARD_NORMAL,      3, 4, 1, 2); /* the BIOS's $PIR has INTB on PIRQC, a typo */
    pci_register_slot(0x09, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x11, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0B, PCI_CARD_IDE,         3, 4, 1, 2); /* HPT366 */
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440bx_device);
    device_add(&piix4e_device);
    device_add_params(&w83977_device, (void *) (W83977EF | W83977_AMI | W83977_NO_NVR));
    device_add(machine_get_ide_device(machine));
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0x7, 256);
    {
        /* The board's 82093AA I/O APIC, with the ISA IRQs on their own
           inputs and PIRQA-D on INTIN16-19. An Award BIOS: its MP table is built by its last POST code, FFh. */
        static const ioapic_legacy_irq_routing_t irq_routing = {
            .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
            .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA
        };
        void *ioapic = device_add_params(&ioapic_validated_up_device, (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT));

        ioapic_set_legacy_irq_routing(ioapic, &irq_routing);
    }
    device_add(&w83782d_device); /* fans: FAN1, FAN2; temperatures: CPU1, CPU2, System */

    return ret;
}

static const device_config_t vp6_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "vp6_yt",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 907C (beta)",
                .internal_name = "vp6_907c",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/vp6/vp6-vp8-907c.bin", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision UR",
                .internal_name = "vp6_ur",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/vp6/VP6_UR.BIN", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision WK",
                .internal_name = "vp6_wk",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/vp6/VP6_WK.BIN", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision YT beta 01",
                .internal_name = "vp6_yt_b01",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/vp6/vp6_yt.B01", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision YT beta 04",
                .internal_name = "vp6_yt_b04",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/vp6/vp6_yt.b04", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision YT",
                .internal_name = "vp6_yt",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/vp6/vp6_yt.bin", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision DR",
                .internal_name = "vp6_dr",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/vp6/vp6_dr.bin", "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "disable_apic",
        .description    = "Disable APIC",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t vp6_device = {
    .name          = "ABIT VP6",
    .internal_name = "vp6",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = vp6_config
};

/* The ABIT VP6: VT82C694X, VT82C686B with its internal I/O APIC, two
   Socket 370s, and an HPT370 at device 0Eh (not yet emulated). PCI
   devices from the BIOS's $PIR table (YT). */
int
machine_at_vp6_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;
    void       *pipc;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);
    abit_softmenu_reset_init();

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      2, 4, 3, 1);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 1, 4, 3);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);
    pipc = device_add(&via_vt82c686b_device); /* fans: CPU1, CPU2; temperatures: CPU1, CPU2 */
    vp6_clk_init();
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 1024);
    {
        /* The VT82C686's internal I/O APIC (its CG silicon on the 686A). */
        static const ioapic_legacy_irq_routing_t irq_routing = {
            .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
            .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA
        };
        void *ioapic = device_add_params(&ioapic_validated_up_device,
                                         (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT | IOAPIC_VARIANT_VIA));

        ioapic_set_legacy_irq_routing(ioapic, &irq_routing);
        via_pipc_set_ioapic(pipc, ioapic);
    }

    return ret;
}

static const device_config_t cuv4xd_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "cuv4xd_1016",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1004",
                .internal_name = "cuv4xd_1004",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cuv4xd/cuvd1004.awd", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1007",
                .internal_name = "cuv4xd_1007",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cuv4xd/CUVD1007.AWD", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1010",
                .internal_name = "cuv4xd_1010",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cuv4xd/cuvd1010.awd", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1014",
                .internal_name = "cuv4xd_1014",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cuv4xd/CUVD1014.AWD", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1015.001 (beta)",
                .internal_name = "cuv4xd_1015b",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cuv4xd/1015D.001", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1016",
                .internal_name = "cuv4xd_1016",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cuv4xd/CUVD1016.AWD", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1016.001 (beta)",
                .internal_name = "cuv4xd_1016b",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/cuv4xd/1016D.001", "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "disable_apic",
        .description    = "Disable APIC",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name        = "jumperfree",
        .description = "JumperFree mode (JEN)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t cuv4xd_device = {
    .name          = "ASUS CUV4X-D",
    .internal_name = "cuv4xd",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = cuv4xd_config
};

/* The ASUS CUV4X-D: VT82C694XDP, VT82C686B with its internal I/O APIC,
   two Socket 370s and an AS99127F. PCI devices from the BIOS's $PIR table
   (1016.001). */
int
machine_at_cuv4xd_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;
    void       *pipc;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x04, PCI_CARD_SOUTHBRIDGE, 4, 1, 2, 3);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);
    pipc = device_add(&via_vt82c686b_device);
    void *clock = device_add(ics9xxx_get(ICS9250_18));
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 1024);
    {
        /* The VT82C686's internal I/O APIC (its CG silicon on the 686A). */
        static const ioapic_legacy_irq_routing_t irq_routing = {
            .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
            .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA
        };
        void *ioapic = device_add_params(&ioapic_validated_up_device,
                                         (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT | IOAPIC_VARIANT_VIA));

        ioapic_set_legacy_irq_routing(ioapic, &irq_routing);
        via_pipc_set_ioapic(pipc, ioapic);
    }
    /* fans: CPU1, CPU2, Chassis, Power; temperatures: MB, CPU1, CPU2. The BIOS checks
       VCORE1 (in0) and VCORE2 (in1) against the VID ("Hardware Monitor found an error"
       with in1 at 0 V): both cores at the CPU's voltage, the VID from it. */
    void *hwm = device_add(&as99127f_device);
    lm78_set_cpu_vid(hwm);
    machine_asus_jen(hwm, clock, ASUS_JEN_BUS);
    hwm_values.voltages[1] = hwm_get_vcore();

    return ret;
}

static const device_config_t ms6321_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "ms6321_520",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.0 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_100",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.100", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.1 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_110",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.110", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.3 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_130",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.130", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.4 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_140",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.140", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.5 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_150",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.150", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.6 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_160",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.160", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.7 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_170",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.170", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.8 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_180",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.180", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 1.9 (board 1.x, VT82C686A)",
                .internal_name = "ms6321_190",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.190", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 3.0 (AR/AIR, VT82C686A)",
                .internal_name = "ms6321_300",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/w6321vms.300", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 3.1 (AR/AIR, VT82C686A)",
                .internal_name = "ms6321_310",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.310", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 3.2 (AR/AIR, VT82C686A)",
                .internal_name = "ms6321_320",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.320", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 3.3 (AR/AIR, VT82C686A)",
                .internal_name = "ms6321_330",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.330", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 3.4 (AR/AIR, VT82C686A)",
                .internal_name = "ms6321_340",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.340", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 3.5 (AR/AIR, VT82C686A)",
                .internal_name = "ms6321_350",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.350", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 3.6 (AR/AIR, VT82C686A)",
                .internal_name = "ms6321_360",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.360", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 3.7 (AR/AIR, VT82C686A)",
                .internal_name = "ms6321_370",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.370", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 5.0 (board 2.x, VT82C686B)",
                .internal_name = "ms6321_500",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.500", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 5.1 (board 2.x, VT82C686B)",
                .internal_name = "ms6321_510",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.510", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - Revision 5.2 (board 2.x, VT82C686B)",
                .internal_name = "ms6321_520",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/ms6321/W6321VMS.520", "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "disable_apic",
        .description    = "Disable APIC",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ms6321_device = {
    .name          = "MSI MS-6321 (694D Pro)",
    .internal_name = "ms6321",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ms6321_config
};

/* The MSI MS-6321 (694D Pro): VT82C694X, a VT82C686A (board 1.x and the
   AR/AIR BIOS line) or VT82C686B (board 2.x, BIOS 5.x) with its internal
   I/O APIC, two Socket 370s. The optional Promise PDC20265R and 1394
   controllers (devices 0Ch and 0Dh) are not emulated. PCI devices from the
   BIOS's $PIR table (5.2). */
int
machine_at_ms6321_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;
    const char *bios;
    void       *pipc;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    bios = device_get_config_bios("bios");
    fn   = device_get_bios_file(machine_get_device(machine), bios, 0);
    ret  = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x12, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x11, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&via_apro133a_device);
    if (!strncmp(bios, "ms6321_5", 8))
        pipc = device_add(&via_vt82c686b_device);
    else
        pipc = device_add(&via_vt82c686a_device);
    device_add(&sst_flash_39sf020_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 1024);
    {
        /* The VT82C686's internal I/O APIC (its CG silicon on the 686A). */
        static const ioapic_legacy_irq_routing_t irq_routing = {
            .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
            .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA
        };
        void *ioapic = device_add_params(&ioapic_validated_up_device,
                                         (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT | IOAPIC_VARIANT_VIA));

        ioapic_set_legacy_irq_routing(ioapic, &irq_routing);
        via_pipc_set_ioapic(pipc, ioapic);
    }

    return ret;
}

/* Beige: the Intel 810 family + ICH boards (intel_i815.c's 810 GMCHs,
   intel_ich2.c's ich_device). The GMCH is device 0 and its graphics device 1
   (INTA# on PIRQA, as the BIOSes' $PIR has it); the ICH's LPC bridge and
   functions device 31, its hub interface to PCI bridge device 30, the PCI
   slots behind it (bus 1). No AGP. The BIOS is in a 4 Mbit firmware hub. */
static void
machine_at_i810_common_init(const machine_t *model, const device_t *mch, const device_t *ich,
                            const uint8_t (*slots)[5], int nslots)
{
    const device_t *bridge = (ich == &ich0_device) ? &ich0_hub_bridge_device : &ich_hub_bridge_device;
    uint8_t         bus;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_VIDEO,       1, 0, 0, 0);
    pci_register_slot(0x1E, PCI_CARD_BRIDGE,      0, 0, 0, 0);
    pci_register_slot(0x1F, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);

    device_add(mch);
    device_add(ich);
    bus = pci_bridge_get_bus_index(device_add(bridge));
    for (int i = 0; i < nslots; i++)
        pci_register_bus_slot(bus, slots[i][0], PCI_CARD_NORMAL, slots[i][1], slots[i][2], slots[i][3], slots[i][4]);

    device_add(&sst_flash_49lf004_device);
    /* Two DIMMs of PC100 SDRAM, 16 and 64 Mbit parts: 256 MB a DIMM, 512 MB
       in all (290656 4.3.2). */
    spd_register_ex(SPD_TYPE_SDRAM, 0x3, 0, 256, 0);

    if (gfxcard[0] == VID_INTERNAL)
        device_add(machine_get_vid_device(machine));

    /* The W83627HF, its hardware monitor at its logical device Bh's base. */
    device_add_params(&w83977_device, (void *) (W83627HF | W83977_AMI | W83977_NO_NVR));

    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));
}

int
machine_at_ms6178_init(const machine_t *model)
{
    /* The PCI slots on bus 1, as the BIOS's own $PIR table has them (read
       back from F0000h after POST; Award leaves the bus number 0): slot 1 at
       device 1Eh on PIRQ A-D, slot 2 at device 10h on PIRQ B, C, D, A. */
    static const uint8_t slots[2][5] = {
        { 0x1e, 1, 2, 3, 4 }, { 0x10, 2, 3, 4, 1 }
    };
    int ret;

    ret = bios_load_linear("roms/machines/ms6178/W6178IMS.210",
                           0x00080000, 524288, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_i810_common_init(model, &i810dc_device, &ich_device, slots, 2);

    return ret;
}

static const device_config_t threeiwme_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "3iwm12i",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Award Modular BIOS v6.00PG - V1.2 (02/18/2000)",
                .internal_name = "3iwm12i",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 524288,
                .files         = { "roms/machines/3iwme/3iwm12i.bin", "" }
            },
            {
                .name          = "Award Modular BIOS v6.00PG - V1.1 (12/02/1999)",
                .internal_name = "3iwm11e",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 524288,
                .files         = { "roms/machines/3iwme/3iwm11e.bin", "" }
            },
            { .files_no = 0 }
        },
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t threeiwme_device = {
    .name          = "Gainward 3IWM-E",
    .internal_name = "3iwme",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = threeiwme_config
};

int
machine_at_3iwme_init(const machine_t *model)
{
    /* Three PCI slots on bus 1 (microATX), as the BIOS's own $PIR table has
       them (read back from FDEF0h after POST): slots 3-5 at devices 09h,
       0Bh and 0Dh on PIRQ A-D, B, C, D, A and C, D, A, B. Its entries for
       devices 1Eh and 10h with bus 0 match no device here; the MS-6178's
       BIOS has the same two and no others. */
    static const uint8_t slots[3][5] = {
        { 0x09, 1, 2, 3, 4 }, { 0x0b, 2, 3, 4, 1 }, { 0x0d, 3, 4, 1, 2 }
    };
    int         ret = 0;
    const char *fn;

    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x00080000, 524288, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_i810_common_init(model, &i810e_device, &ich_device, slots, 3);

    return ret;
}
