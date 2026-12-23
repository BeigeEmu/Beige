/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Roland Sound Canvas MIDI device's
 *          configuration window and front panel (Qt: qt_soundcanvas.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_SOUNDCANVAS_HPP
#define HAIKU_SOUNDCANVAS_HPP

#include <SupportDefs.h>

#include <string>

class BBitmap;
class BMenu;
class BMessage;
class BWindow;

/* Settings > Sound > MIDI Out > Configure: 88emu's boards and their ROMs.
   True when something changed that the device must be made again for. */
bool haiku_soundcanvas_configure(BWindow *parent);

/* Opens the panel when a Sound Canvas board starts and closes it when it
   goes; call it often from the main window's thread. True when the status
   bar's icon has something new to show. */
bool haiku_soundcanvas_tick(BWindow *main);

/* The status bar's piano icon: its menu and tool tip, and whether a board
   is running. */
bool        haiku_soundcanvas_running();
void        haiku_soundcanvas_fill(BMenu *menu);
std::string haiku_soundcanvas_tip();

/* The menu's and the panel's messages to the main window. True when the
   message was one of them. */
bool haiku_soundcanvas_message(BWindow *main, BMessage *message);

/* The panel's pictures, built into the program (made by CMakeLists.txt). */
struct haiku_png_t {
    const char  *name; /* without .png; nullptr ends the table */
    const uint8 *data;
    const uint8 *end;
};
extern const haiku_png_t haiku_soundcanvas_pngs[];

#endif
