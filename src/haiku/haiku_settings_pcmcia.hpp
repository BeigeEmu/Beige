/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the PC Card controller and its sockets, a tab of
 *          Other peripherals, like the Qt SettingsPcmcia
 *          (qt_settingspcmcia.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_SETTINGS_PCMCIA_HPP
#define HAIKU_SETTINGS_PCMCIA_HPP

#include "haiku_settings_common.hpp"

/* A SettingsPage used as a tab: its owner passes everything on. */
SettingsPage *create_pcmcia_tab();

#endif
