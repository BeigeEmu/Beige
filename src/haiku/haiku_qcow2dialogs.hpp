/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the tools for a QCOW2 hard disk, like Qt's
 *          qt_qcow2dialogs.cpp.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_QCOW2DIALOGS_HPP
#define HAIKU_QCOW2DIALOGS_HPP

class BWindow;

/* The bitmaps of hard disk `id` (from 0), which must be in use. */
void haiku_qcow2_bitmaps(BWindow *parent, int id);

/* Asks, then writes what the image of hard disk `id` holds into its parent. */
void haiku_qcow2_merge_into_parent(int id);

#endif
