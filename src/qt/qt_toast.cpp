/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A short notice in the bottom corner of the machine's screen,
 *          which goes away by itself.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors.
 */
#include "qt_toast.hpp"

#include <QEvent>
#include <QFontMetrics>
#include <QPainter>
#include <QPalette>

static constexpr int toastTime   = 3000; /* ms */
static constexpr int toastMargin = 12;
static constexpr int toastWidth  = 420;

Toast::Toast(QWidget *anchor)
    : QLabel(anchor->window(), Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput)
    , anchor(anchor)
{
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_QuitOnClose, false);
    setFocusPolicy(Qt::NoFocus);
    setTextFormat(Qt::PlainText);
    setContentsMargins(12, 8, 12, 8);
    QPalette colors = palette();
    colors.setColor(QPalette::WindowText, Qt::white);
    setPalette(colors);

    timer.setSingleShot(true);
    timer.setInterval(toastTime);
    connect(&timer, &QTimer::timeout, this, &QWidget::hide);
    anchor->installEventFilter(this);
    anchor->window()->installEventFilter(this);
}

void
Toast::notify(const QString &newTitle, const QString &text)
{
    if (!anchor->isVisible() || anchor->window()->isMinimized())
        return;

    title   = newTitle;
    message = text;
    place();
    show();
    timer.start();
}

void
Toast::place()
{
    const QFontMetrics metrics(font());
    const int          width = qMax(40, qMin(toastWidth, anchor->width() - (2 * toastMargin)) - 24);

    setText(metrics.elidedText(title, Qt::ElideRight, width) + "\n" + metrics.elidedText(message, Qt::ElideMiddle, width));
    adjustSize();
    move(anchor->mapToGlobal(QPoint(anchor->width() - this->width() - toastMargin, anchor->height() - height() - toastMargin)));
}

/* A style sheet's background isn't drawn for a translucent window. */
void
Toast::paintEvent(QPaintEvent *event)
{
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(32, 32, 32, 230));
        painter.drawRoundedRect(rect(), 6, 6);
    }
    QLabel::paintEvent(event);
}

/* Keeps a notice in its corner while the machine's window is moved or resized. */
bool
Toast::eventFilter(QObject *receiver, QEvent *event)
{
    if (isVisible()) {
        if ((event->type() == QEvent::Move) || (event->type() == QEvent::Resize))
            place();
        else if ((event->type() == QEvent::Hide) || ((event->type() == QEvent::WindowStateChange) && anchor->window()->isMinimized()))
            hide();
    }
    return QLabel::eventFilter(receiver, event);
}
