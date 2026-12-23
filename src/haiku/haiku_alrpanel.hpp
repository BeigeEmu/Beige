/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the ALR 6X6's touch LCD front panel, in
 *          a window of its own (Qt: qt_alrpanel.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_ALRPANEL_HPP
#define HAIKU_ALRPANEL_HPP

class BWindow;

/* Open the panel's window beside the main window, or bring it forward. */
void haiku_alr_panel_show(BWindow *main);

/* Opens the window when the running machine gets the panel and closes it
   when it goes; call it often from the main window's thread. */
void haiku_alr_panel_tick(BWindow *main);

#endif
