/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the on-screen keyboard (Qt:
 *          qt_softkeyboard.cpp; the layouts are the same file).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_SOFTKEYBOARD_HPP
#define HAIKU_SOFTKEYBOARD_HPP

class BMessage;
class BWindow;

bool haiku_softkeyboard_visible();
void haiku_softkeyboard_show(BWindow *main, bool show);

/* Opens it if it was open when the machine was last closed. */
void haiku_softkeyboard_start(BWindow *main);

/* The window's messages to the main window: the keys pressed, which reach
   the machine from the thread the host's keys do, and its settings. True
   when the message was one of them. */
bool haiku_softkeyboard_message(BMessage *message);

#endif
