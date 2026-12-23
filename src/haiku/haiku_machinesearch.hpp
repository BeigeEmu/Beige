/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: Settings > Machine > Advanced search
 *          (Qt: qt_machinesearch.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_MACHINESEARCH_HPP
#define HAIKU_MACHINESEARCH_HPP

class BWindow;

/* Find a machine by what it has. Returns its number, or -1 on Cancel. */
int haiku_machine_search(BWindow *parent);

#endif
