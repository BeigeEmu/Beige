/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The program's own line icons: one set, drawn with QPainter in
 *          the text colour of the moment, so they follow light and dark and
 *          need no image files and no SVG module.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2027 Beige contributors
 */
#ifndef QT_LINEICON_HPP
#define QT_LINEICON_HPP

#include <QColor>
#include <QIcon>

enum class LineIcon {
    Plus,
    Folder,
    Search,
    Play,
    Pause,
    Sliders,
    Reset,
    Power,
    Camera,
    Window,
    Keyboard,
    Pictures,
    Pencil,
    Badge,
    Copy,
    Trash
};

/* In the text colour of the application's palette, or always in the one given
   (on a button with a colour of its own) */
QIcon lineIcon(LineIcon which, const QColor &color = QColor());

#endif
