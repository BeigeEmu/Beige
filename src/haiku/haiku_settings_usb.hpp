/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the USB ports a machine has, like the
 *          static functions of the Qt UsbManager (qt_usb_manager.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_SETTINGS_USB_HPP
#define HAIKU_SETTINGS_USB_HPP

#include <string>

/* cards: the USB card in each of the USBN_CARDS places; hub: the hub's type,
   0 for none; role and slot as in usb_next.h. */
bool        haiku_usb_onboard(int machine_id);
int         haiku_usb_machine_ports(int machine_id, const int *cards, int role);
bool        haiku_usb_port_exists(int machine_id, const int *cards, int hub, int slot);
std::string haiku_usb_port_label(int slot);

#endif
