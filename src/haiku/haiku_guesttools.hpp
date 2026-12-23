/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: Beige Guest Tools, the UI side, like
 *          qt_guesttools.cpp: text and files between the two clipboards,
 *          file drags in both directions, letting go of a captured mouse
 *          when the pointer integration takes over, and the install media.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_GUESTTOOLS_HPP
#define HAIKU_GUESTTOOLS_HPP

#include <string>

class BMessage;
class BView;
class BWindow;
class MediaMenu;

/* Start and stop, on the main window's thread; `view` shows the guest and
   starts the drags of the guest's files. */
void haiku_guest_tools_start(BWindow *window, BView *view);
void haiku_guest_tools_stop();

/* The module's own messages, passed on by the main window. Returns true if
   the message was one. */
bool haiku_guest_tools_message(BMessage *message);

/* A Tracker drag over the guest's display: takes its files if Guest Tools
   can have them now (true: the caller reports the pointer and the drag). */
bool haiku_guest_tools_drag_enter(const BMessage *drag);

/* The Tools menu item's label: install, or update to the built-in tools. */
std::string haiku_guest_tools_label();

/* Put the Guest Tools CD (or floppy) in the machine (Qt insertMedia()). */
void haiku_guest_tools_insert(BWindow *window, MediaMenu *media);

/* The insertion asked for by debug_cmd's "gt insert", to the main window. */
#define MSG_GUEST_TOOLS_INSERT 'gtin'

#endif
