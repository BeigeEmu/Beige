/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A button that looks like a link.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2027 Beige contributors
 */
#include "qt_linkbutton.hpp"
#include "qt_lineicon.hpp"
#include "qt_vmmanager_theme.hpp"

#include <QApplication>
#include <QEvent>

LinkButton::LinkButton(const QString &text, QWidget *parent)
    : QToolButton(parent)
{
    setText(text);
    setAutoRaise(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    applyColors();
}

void
LinkButton::setPlus(bool on)
{
    plus = on;
    setToolButtonStyle(on ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonTextOnly);
    applied.clear();
    applyColors();
}

void
LinkButton::applyColors()
{
    const QPalette pal   = QApplication::palette();
    const QColor   color = Workbench::accentText(pal);

    if (applied == color.name())
        return;
    /* Before the style sheet, which itself changes the palette */
    applied = color.name();
    if (plus)
        setIcon(lineIcon(LineIcon::Plus, color));
    setStyleSheet(QString("QToolButton { border: none; background: transparent; padding: 4px 2px; color: %1; }"
                          "QToolButton:hover, QToolButton:focus { text-decoration: underline; }"
                          "QToolButton:disabled { color: %2; text-decoration: none; }"
                          "QToolButton::menu-indicator { image: none; }")
                      .arg(color.name(), Workbench::muted(pal).name()));
}

void
LinkButton::changeEvent(QEvent *event)
{
    QToolButton::changeEvent(event);
    if ((event->type() == QEvent::PaletteChange) || (event->type() == QEvent::ApplicationPaletteChange))
        applyColors();
}
