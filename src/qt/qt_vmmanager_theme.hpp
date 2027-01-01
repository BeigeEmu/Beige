/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The VM Manager's Workbench look: colours and small helpers shared
 *          by the sidebar, the details and the main window. Everything but
 *          the accent and the status colours comes from the palette, so the
 *          manager follows the light or dark scheme and the style in use.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors
 */
#ifndef QT_VMMANAGER_THEME_HPP
#define QT_VMMANAGER_THEME_HPP

#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QPalette>
#include <QString>

namespace Workbench {

/* The beige of the icon's case */
inline QColor
accent()
{
    return QColor(0xD9, 0xB9, 0x8C);
}

inline QColor
running()
{
    return QColor(0x4C, 0xC3, 0x8A);
}

inline QColor
paused()
{
    return QColor(0xE5, 0xB5, 0x4A);
}

inline bool
isDark(const QPalette &p)
{
    return p.color(QPalette::Window).lightness() < 128;
}

/* a over b by t (0..1) */
inline QColor
mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(a.redF() * t + b.redF() * (1 - t),
                            a.greenF() * t + b.greenF() * (1 - t),
                            a.blueF() * t + b.blueF() * (1 - t));
}

/* Secondary text */
inline QColor
muted(const QPalette &p)
{
    return mix(p.color(QPalette::Text), p.color(QPalette::Base), 0.62);
}

/* Lines between parts */
inline QColor
border(const QPalette &p)
{
    return mix(p.color(QPalette::Text), p.color(QPalette::Base), 0.14);
}

/* A card's face: a step off the base */
inline QColor
card(const QPalette &p)
{
    return mix(p.color(QPalette::Text), p.color(QPalette::Base), isDark(p) ? 0.05 : 0.03);
}

/* What the style fills checked boxes, default buttons and selections with:
   the same beige, darker on a light scheme, where the style's text on it is white */
inline QColor
accentFill(bool dark)
{
    return dark ? accent() : QColor(0x8A, 0x67, 0x34);
}

/* Text and icons on the accent and on the state colours */
inline QColor
ink()
{
    return QColor(0x15, 0x16, 0x1A);
}

/* The accent as text: beige reads on dark, a darker brown on light */
inline QColor
accentText(const QPalette &p)
{
    return isDark(p) ? accent() : QColor(0x8A, 0x67, 0x34);
}

/* "1h 12m", "3d 2h", "45s" */
inline QString
uptime(const QDateTime &since)
{
    if (!since.isValid())
        return {};
    qint64 s = since.secsTo(QDateTime::currentDateTime());
    if (s < 60)
        return QCoreApplication::translate("Workbench", "%1s").arg(s);
    if (s < 3600)
        return QCoreApplication::translate("Workbench", "%1m").arg(s / 60);
    if (s < 86400)
        return QCoreApplication::translate("Workbench", "%1h %2m").arg(s / 3600).arg((s % 3600) / 60);
    return QCoreApplication::translate("Workbench", "%1d %2h").arg(s / 86400).arg((s % 86400) / 3600);
}

/* A machine that never ran has no time, or the epoch */
inline bool
hasRun(const QDateTime &when)
{
    return when.isValid() && (when.date().year() >= 2000);
}

/* "Never run", "Today, 14:02", "Yesterday", "5 days ago", "2026-10-03" */
inline QString
lastRun(const QDateTime &when)
{
    if (!hasRun(when))
        return QCoreApplication::translate("Workbench", "Never run");
    const qint64 days = when.date().daysTo(QDate::currentDate());
    if (days <= 0)
        return QCoreApplication::translate("Workbench", "Today, %1").arg(when.toString("HH:mm"));
    if (days == 1)
        return QCoreApplication::translate("Workbench", "Yesterday");
    if (days < 30)
        return QCoreApplication::translate("Workbench", "%n day(s) ago", nullptr, static_cast<int>(days));
    return when.date().toString(Qt::ISODate);
}

/* 80.0 GiB, 540 MiB: the units of the list of disks */
inline QString
size(qint64 bytes)
{
    const qint64 mib = bytes >> 20;
    if (mib >= 1024)
        return QString::number(mib / 1024.0, 'f', 1) + " GiB";
    return QString::number(mib) + " MiB";
}

}

#endif
