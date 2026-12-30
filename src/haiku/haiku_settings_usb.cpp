/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the USB ports a machine has.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <cstdio>
#include <string>

#include "haiku_settings_usb.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/machine.h>
#include <beige/usb_next.h>
}

/* UsbManager::machineHasOnboardUsb(). */
bool
haiku_usb_onboard(int machine_id)
{
    return machine_has_flags(machine_id, MACHINE_USB) && machine_has_bus(machine_id, MACHINE_BUS_USB);
}

/* UsbManager::machinePorts(). */
int
haiku_usb_machine_ports(int machine_id, const int *cards, int role)
{
    const machine_t *m = &machines[machine_id];

    switch (role) {
        case USBN_ROLE_ONBOARD:
            if (!haiku_usb_onboard(machine_id))
                return 0;
            return ((m->chipset == MACHINE_CHIPSET_ALI_ALADDIN_IV_PLUS) || (m->chipset == MACHINE_CHIPSET_ALI_ALADDIN_V)
                    || (m->chipset == MACHINE_CHIPSET_ALI_ALADDIN_PRO_II)) ? 3 : 2;
        case USBN_ROLE_ONBOARD2:
            if (!haiku_usb_onboard(machine_id))
                return 0;
            /* The ICH2's second UHCI (intel_ich2.c). */
            if ((m->chipset == MACHINE_CHIPSET_INTEL_I815EP) || (m->chipset == MACHINE_CHIPSET_INTEL_I815E)
                || (m->chipset == MACHINE_CHIPSET_INTEL_845))
                return 2;
            return ((m->init == machine_at_6via90ap_init) || (m->init == machine_at_cuv4xls_init)
                    || (m->init == machine_at_ms6318_init) || (m->init == machine_at_m790mr_init)
                    || (m->init == machine_at_cairo5_init) || (m->init == machine_at_ficva503a_init)
                    || (m->init == machine_at_5emapro_init)) ? 2 : 0;
        default:
            if ((role >= USBN_ROLE_CARD) && (role < USBN_ROLES))
                return ((cards[role - USBN_ROLE_CARD] > 0) && (machine_has_bus(machine_id, MACHINE_BUS_PCI) > 0)) ? 2 : 0;
            return 0;
    }
}

/* UsbManager::portExistsFor(). */
bool
haiku_usb_port_exists(int machine_id, const int *cards, int hub, int slot)
{
    const int role = usbn_port_role(slot);

    if (role == -1) {
        int any = 0;
        for (int r = 0; r < USBN_ROLES; r++)
            any += haiku_usb_machine_ports(machine_id, cards, r);
        return (hub > 0) && (any > 0);
    }
    return (role >= 0) && ((slot % USBN_ROOT_PORTS) < haiku_usb_machine_ports(machine_id, cards, role));
}

/* UsbManager::portLabel(). */
std::string
haiku_usb_port_label(int slot)
{
    const int role = usbn_port_role(slot);
    const int n    = (role == -1) ? (((slot - USBN_HUB_BASE) % USBN_HUB_PORTS) + 1) : ((slot % USBN_ROOT_PORTS) + 1);
    char      text[80];

    if (role > USBN_ROLE_CARD)
        snprintf(text, sizeof(text), "USB card %i port %i", role - USBN_ROLE_CARD + 1, n);
    else if (role == USBN_ROLE_CARD)
        snprintf(text, sizeof(text), "USB card port %i", n);
    else if (role == USBN_ROLE_ONBOARD)
        snprintf(text, sizeof(text), "Motherboard port %i", n);
    else if (role == USBN_ROLE_ONBOARD2)
        snprintf(text, sizeof(text), "Motherboard (second controller) port %i", n);
    else if ((role == -1) && (usbn_port_hub(slot) > 0))
        snprintf(text, sizeof(text), "Hub %i port %i", usbn_port_hub(slot) + 1, n);
    else if (role == -1)
        snprintf(text, sizeof(text), "Hub port %i", n);
    else
        text[0] = '\0';
    return text;
}
