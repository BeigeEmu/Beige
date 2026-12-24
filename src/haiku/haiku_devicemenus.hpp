/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the menus of the devices that can be
 *          handled while the machine runs -- the arcade I/O board, PC
 *          Cards, modems and host USB devices -- like Qt's
 *          qt_ioboard_controls, qt_pccard_menu, qt_modem_menu and
 *          qt_usb_manager.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_DEVICEMENUS_HPP
#define HAIKU_DEVICEMENUS_HPP

#include <SupportDefs.h>

#include <string>

class BMenu;
class BMessage;
class BWindow;
class ToolBarView;

/* The arcade I/O board: its menu, filled for the board fitted (left empty
   without one), and the same controls as tool bar buttons. */
bool haiku_ioboard_present();
void haiku_ioboard_fill(BMenu *menu);
void haiku_ioboard_toolbar(ToolBarView *bar);

/* The Teradrive's switches: 0 on another machine, else 1 with 2 for the front
   panel's on PC and 4 for the back's on RGB; and their tool bar buttons. */
int  haiku_teradrive_switch();
void haiku_teradrive_toolbar(ToolBarView *bar);

/* The status bar icons' menus and tool tips. */
bool        haiku_pccard_present();
void        haiku_pccard_fill(BMenu *menu);
std::string haiku_pccard_tip();

bool        haiku_modem_present();
bool        haiku_modem_busy();
void        haiku_modem_fill(BMenu *menu);
std::string haiku_modem_tip();

bool        haiku_usb_present();
void        haiku_usb_fill(BMenu *menu);
std::string haiku_usb_tip();

/* What was plugged into and pulled from the host: call it often from the
   window's thread, it keeps its own time. */
void haiku_usb_tick(BWindow *window);

/* The menus' and buttons' messages, all sent to the main window. True when
   the message was one of them. */
bool haiku_device_menu_message(BWindow *window, BMessage *message);

#endif
