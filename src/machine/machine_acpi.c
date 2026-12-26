/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM PC
 *          systems and compatibles.
 *
 *          This file is part of the Beige distribution.
 *
 *          Boards' wiring of their southbridge's ACPI general-purpose pins:
 *          the jumpers and switches its inputs read, and what its outputs
 *          drive. The ACPI device (acpi.c) knows only the chips; it calls
 *          these through acpi_board_hooks.
 *
 * Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/nvr.h>
#include <beige/acpi.h>
#include <beige/pci.h>
#include <beige/hdc.h>
#include <beige/sound.h>
#include <beige/mem.h>
#include <beige/hwm.h>
#include <beige/flash.h>
#include <beige/video.h>
#include "cpu.h"

static int
is_board(int (*init)(const machine_t *))
{
    return machines[machine].init == init;
}

/* At every reset of the ACPI block, after the chip's own defaults. */
static void
machine_acpi_reset(acpi_t *dev)
{
    /* PC Chips M773:
       - Bit 3: 80-conductor cable on unknown IDE channel (active low)
       - Bit 1: 80-conductor cable on unknown IDE channel (active low) */
    if (is_board(machine_at_m773_init))
        dev->regs.gpireg[0] = 0xf5;
    /* Dell OptiPlex E1 and GX1:
       - Bit 6: Chassis intrusion switch - must be cleared as otherwise POST complains that the chassis was opened
       - Bit 3: ??? - must be cleared as otherwise POST complains about regulator failure */
    else if (is_board(machine_at_optiplexe1_init) || is_board(machine_at_optiplexgx1_init))
        dev->regs.gpireg[0] = 0xb7;
    /* AST Bravo MS-T 6233:
       - Bit 6: Setup access - must be cleared as otherwise F2 is ignored, the F2 prompts are not shown,
                and the on-board LANDesk boot agent is not initialized
       - Bit 5: Recovery mode - must be cleared as otherwise the machine enters recovery flash mode */
    else if (is_board(machine_at_bravomst6233_init))
        dev->regs.gpireg[0] = 0x9f;

    /* AST Bravo MS-T 6233:
       - Bits 7-5 (GPI15-13): On-board audio populated when all clear - the BIOS only configures the
                              ES1869 (through its PnP bypass key) then
       - Bit 1 (GPI9): Powered on by AC power restore rather than the power button - must be cleared as
                       otherwise POST applies the AC power loss policy, which powers off on invalid CMOS */
    if (is_board(machine_at_bravomst6233_init))
        dev->regs.gpireg[1] = (sound_card_current[0] == SOUND_INTERNAL) ? 0x1d : 0xfd;
    /* Acer V65MA:
       - Bit 5: Must be cleared to avoid the password violated error.
       - Bit 6: OEM mode(?) - Hides Acer logo and copyright string in POST when cleared. */
    else if (is_board(machine_at_acerv65ma_init))
        dev->regs.gpireg[1] = 0xdf;
    /* Fujitsu ErgoPro x365:
       - Bit 5 (GPI13): on-board video populated when clear. The BIOS (E000:1CCA, for the device at
                        bus 1, device 0) copies the video BIOS out of its flash only then. */
    else if (is_board(machine_at_ergox365_init))
        dev->regs.gpireg[1] = (gfxcard[0] == VID_INTERNAL) ? 0xdf : 0xff;

    /* A-Trend ATC7020BXII:
       - Bit 3: 80-conductor cable on secondary IDE channel (active low)
       - Bit 2: 80-conductor cable on primary IDE channel (active low)
       Gigabyte GA-686BX:
       - Bit 1: CMOS battery low (active high) */
    if (is_board(machine_at_al440lx_init) || is_board(machine_at_se440bx2_init) ||
        is_board(machine_at_rc440bx_init) || is_board(machine_at_bl440zx_init))
        /* ED = Normal, DD (2-3) - Maintenance, BD, FD (none) - Recovery. */
        dev->regs.gpireg[2] = 0xed;
    else if (is_board(machine_at_in440ex_init) || is_board(machine_at_in440exd_init))
        /* Bit 5: CMOS clear jumper(?) - must be set as otherwise CMOS is not saved */
        dev->regs.gpireg[2] = 0xfd;
    else if (is_board(machine_at_em440_init))
        /* Bit 4: Recovery mode - must be set as otherwise the machine enters recovery flash mode */
        dev->regs.gpireg[2] = 0xff;
    else if (is_board(machine_at_acerv66ma_init)) {
        /* Bit 4 must be cleared to avoid the password violated error. */
        dev->regs.gpireg[2] = 0xcd;
        /* Bit 5 must be set at reset to disable the A17 xor for the Flash. */
        dev->regs.gporeg[3] |= 0x20;
    } else if (is_board(machine_at_acerm21a_init)) {
        /* Bits 0 (A18) and 2 (A17) must be set at reset to select Bank 3 (0x60000-0x7FFFF). */
        dev->regs.gporeg[3] |= 0x05;
    } else if (is_board(machine_at_optiplexe1_init))
        /* Dell OptiPlex E1: bit 4 must be cleared to disable FVS mode when the
           on-board ATI Rage IIC is used (upstream PR 9742). */
        dev->regs.gpireg[2] = 0xcd;
    else if (is_board(machine_at_bx6_init))
        /* Bit 3 must be cleared to enable the CPU Soft Menu on the ABIT AB-BX6
           BIOS revision EG. */
        dev->regs.gpireg[2] = 0xd5;

    /* The VIA VT82C596B/686 GPI port:
       - FIC VA-503A:
           - Bit 11: ATX power (active high);
           - Bit  4: 80-conductor cable on primary IDE channel (active low);
           - Bit  3: 80-conductor cable on secondary IDE channel (active low);
           - Bit  2: password cleared (active low).
       - ASUS P3V4X:
           - Bit 15: 80-conductor cable on secondary IDE channel (active low);
           - Bit  5: 80-conductor cable on primary IDE channel (active low).
       - BCM GT694VA:
           - Bit 19: 80-conductor cable on secondary IDE channel (active low);
           - Bit 17: 80-conductor cable on primary IDE channel (active low).
       - ASUS CUV4X-LS:
           - Bit  2: 80-conductor cable on secondary IDE channel (active low);
           - Bit  1: 80-conductor cable on primary IDE channel (active low).
       - Acorp 6VIA90AP:
           - Bit  3: 80-conductor cable on secondary IDE channel (active low);
           - Bit  1: 80-conductor cable on primary IDE channel (active low).
       - FIC KA-6130:
           - Bit 19: password cleared (active low).
       - ABIT VP6: after its SoftMenu reset (port 0D90h, m_at_socket370.c)
         the boot block goes on only with GPI2 (bit 2) high, else it restores
         the default clock setting and resets again (VP6 YT boot block,
         F000:61C4).
       - TriGem Delhi-III second GPI word:
           - Bit 7 = Save CMOS (must be set);
           - Bit 6 = Password jumper (must be set);
           - Bit 5 = Enable Setup (must be set). */
    if (dev->vendor == VEN_VIA_596B) {
        if (is_board(machine_at_ficva503a_init) || is_board(machine_at_6via90ap_init) || is_board(machine_at_vp6_init))
            dev->regs.gpi_val |= 0x00000004;
        else if (is_board(machine_at_ficka6130_init))
            dev->regs.gpi_val |= 0x00080000;
        else if (is_board(machine_at_delhi3_init))
            dev->regs.gpi_val |= 0x00008000;
        else if (is_board(machine_at_cuv4xd_init)) {
            /* ASUS CUV4X-D: the second processor's VID on GPI16-20 (VID4 0); its
               BIOS reads them (E000:A02D) to check VCORE2, the AS99127F's in1. */
            uint16_t vcore = hwm_get_vcore();

            vcore = (vcore < 1300) ? 1300 : ((vcore > 2050) ? 2050 : vcore);

            dev->regs.gpi_val = (dev->regs.gpi_val & ~0x001f0000) | ((uint32_t) (((2050 - vcore) + 25) / 50) << 16);
        }
    }

    /* The Gateway Tomahawk requires the LID polarity bit to be set. */
    if (is_board(machine_at_tomahawk_init))
        dev->regs.glbctl |= 0x02000000;

    /* SiS 5595 GPIO pin defaults, from the machine's ACPI GPIO default. */
    if ((dev->vendor == VEN_SIS_5595_1997) || (dev->vendor == VEN_SIS_5595)) {
        uint32_t gpio = machine_get_gpio_acpi_default();

        if (gpio != 0xffffffff)
            dev->regs.gpe_pin = gpio & 0x0003ffff;
    }

    if ((dev->vendor == VEN_SIS_5582) && is_board(machine_at_sp97xv_init))
        dev->regs.reg_18 |= 0x0480;
}

/* A write to a general-purpose output: the PIIX4's GPOREG (34h-37h), the
   VT82C586B's GPIO_VAL (42h), the SiS 5595's GPIO pins (1Ch-1Eh). */
static void
machine_acpi_gpo_write(acpi_t *dev, uint16_t addr, uint32_t old, uint32_t val)
{
    switch (dev->vendor) {
        case VEN_INTEL:
            if ((addr == 0x34) && is_board(machine_at_cubx_init))
                hdc_onboard_enabled = (val & 0x01);
            else if ((addr == 0x37) && (is_board(machine_at_acerv65ma_init) || is_board(machine_at_acerv66ma_init)))
                sst_set_xor(!(val & 0x20));
            else if ((addr == 0x37) && is_board(machine_at_acerm21a_init))
                sst_set_xor_mask(((!(val & 0x01)) << 18) | ((!(val & 0x04)) << 17));
            break;

        case VEN_VIA:
            /* The TX100 BIOS resets the machine by driving GPIO3 low, then spins. */
            if ((addr == 0x42) && is_board(machine_at_tx100_init) &&
                (dev->regs.gpio_dir & 0x08) && (old & 0x08) && !(val & 0x08)) {
                pclog("ACPI: GPIO3 driven low, resetting the machine\n");
                pci_write(0xcf9, 0x00, NULL);
                pci_write(0xcf9, 0x06, NULL);
            }
            break;

        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            if ((addr == 0x1c) && is_board(machine_at_m747_init) && (val & 0x10) &&
                !(dev->regs.gpe_io & 0x00000010))
                resetx86();
            else if ((addr == 0x1d) && is_board(machine_at_m748mr_init) && (val & 0x02) &&
                     !(dev->regs.gpe_io & 0x00000200)) {
                pclog("ACPI: GPIO9 driven high, resetting the machine\n");
                pci_write(0xcf9, 0x06, NULL);
            }
            break;

        default:
            break;
    }
}

const acpi_board_hooks_t machine_acpi_board_hooks = {
    .reset     = machine_acpi_reset,
    .gpo_write = machine_acpi_gpo_write
};
