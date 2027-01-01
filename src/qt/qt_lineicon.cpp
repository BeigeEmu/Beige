/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The line icons: each is a few strokes on a 16 x 16 grid.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2027 Beige contributors
 */
#include "qt_lineicon.hpp"

#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>

namespace {

/* Lines from point to point; closed when the last point is the first */
void
lines(QPainterPath &p, std::initializer_list<QPointF> points)
{
    bool first = true;
    for (const QPointF &point : points) {
        if (first)
            p.moveTo(point);
        else
            p.lineTo(point);
        first = false;
    }
}

void
circle(QPainterPath &p, qreal x, qreal y, qreal r)
{
    p.addEllipse(QPointF(x, y), r, r);
}

QPainterPath
strokes(LineIcon which)
{
    QPainterPath p;

    switch (which) {
        case LineIcon::Plus:
            lines(p, { { 8, 3 }, { 8, 13 } });
            lines(p, { { 3, 8 }, { 13, 8 } });
            break;
        case LineIcon::Folder:
            lines(p, { { 2, 4.5 }, { 6, 4.5 }, { 7.5, 6 }, { 14, 6 }, { 14, 13 }, { 2, 13 }, { 2, 4.5 } });
            break;
        case LineIcon::Search:
            circle(p, 7, 7, 4.2);
            lines(p, { { 10.2, 10.2 }, { 14, 14 } });
            break;
        case LineIcon::Play:
            lines(p, { { 5, 3 }, { 13, 8 }, { 5, 13 }, { 5, 3 } });
            break;
        case LineIcon::Pause:
            lines(p, { { 5.5, 3.5 }, { 5.5, 12.5 } });
            lines(p, { { 10.5, 3.5 }, { 10.5, 12.5 } });
            break;
        case LineIcon::Sliders:
            lines(p, { { 2, 5 }, { 8.9, 5 } });
            lines(p, { { 12.1, 5 }, { 14, 5 } });
            lines(p, { { 2, 11 }, { 3.9, 11 } });
            lines(p, { { 7.1, 11 }, { 14, 11 } });
            circle(p, 10.5, 5, 1.6);
            circle(p, 5.5, 11, 1.6);
            break;
        case LineIcon::Reset:
            p.arcMoveTo(QRectF(3, 3, 10, 10), 30);
            p.arcTo(QRectF(3, 3, 10, 10), 30, 330);
            lines(p, { { 13, 2.6 }, { 13, 5.6 }, { 10, 5.6 } });
            break;
        case LineIcon::Power:
            lines(p, { { 8, 2 }, { 8, 7.5 } });
            p.arcMoveTo(QRectF(3, 3.5, 10, 10), 52);
            p.arcTo(QRectF(3, 3.5, 10, 10), 52, -284);
            break;
        case LineIcon::Camera:
            lines(p, { { 2, 5 }, { 5, 5 }, { 6, 3.5 }, { 10, 3.5 }, { 11, 5 }, { 14, 5 }, { 14, 13 }, { 2, 13 }, { 2, 5 } });
            circle(p, 8, 9, 2.2);
            break;
        case LineIcon::Window:
            p.addRoundedRect(QRectF(2, 3, 12, 10), 1, 1);
            lines(p, { { 2, 6 }, { 14, 6 } });
            break;
        case LineIcon::Keyboard:
            p.addRoundedRect(QRectF(1.5, 4, 13, 8), 1, 1);
            for (const qreal x : { 4.25, 6.75, 9.25, 11.75 })
                lines(p, { { x, 6.75 }, { x + 0.01, 6.75 } });
            lines(p, { { 5, 9.5 }, { 11, 9.5 } });
            break;
        case LineIcon::Pictures:
            p.addRoundedRect(QRectF(2, 3, 12, 10), 1, 1);
            circle(p, 5.3, 6.2, 1);
            lines(p, { { 2.5, 12 }, { 7, 8.5 }, { 9, 10.5 }, { 11, 8.5 }, { 13.7, 11 } });
            break;
        case LineIcon::Pencil:
            lines(p, { { 3, 13 }, { 3.6, 10.2 }, { 11, 2.8 }, { 13.2, 5 }, { 5.8, 12.4 }, { 3, 13 } });
            break;
        case LineIcon::Badge:
            p.addRoundedRect(QRectF(2.5, 2.5, 11, 11), 3, 3);
            circle(p, 8, 8, 2.2);
            break;
        case LineIcon::Copy:
            p.addRoundedRect(QRectF(5.5, 5.5, 8, 8), 1, 1);
            lines(p, { { 10.5, 3 }, { 10.5, 2.5 }, { 2.5, 2.5 }, { 2.5, 10.5 }, { 3, 10.5 } });
            break;
        case LineIcon::Trash:
            lines(p, { { 2.5, 4.5 }, { 13.5, 4.5 } });
            lines(p, { { 6, 4.5 }, { 6, 2.5 }, { 10, 2.5 }, { 10, 4.5 } });
            lines(p, { { 4, 4.5 }, { 4.6, 13.5 }, { 11.4, 13.5 }, { 12, 4.5 } });
            break;
    }
    return p;
}

class LineIconEngine : public QIconEngine {
public:
    LineIconEngine(LineIcon which, const QColor &color)
        : which(which)
        , color(color)
    {
    }

    void
    paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        const QPalette palette = QApplication::palette();
        QColor         ink     = color.isValid() ? color : palette.color(QPalette::Active, QPalette::WindowText);
        if (mode == QIcon::Disabled)
            ink.setAlphaF(0.38f);

        const qreal side = qMin(rect.width(), rect.height());
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->translate(rect.x() + (rect.width() - side) / 2, rect.y() + (rect.height() - side) / 2);
        painter->scale(side / 16.0, side / 16.0);
        painter->setPen(QPen(ink, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->setBrush((which == LineIcon::Play) ? QBrush(ink) : QBrush(Qt::NoBrush));
        painter->drawPath(strokes(which));
        painter->restore();
    }

    QPixmap
    pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }

    QIconEngine *
    clone() const override
    {
        return new LineIconEngine(which, color);
    }

private:
    LineIcon which;
    QColor   color;
};

}

QIcon
lineIcon(LineIcon which, const QColor &color)
{
    return QIcon(new LineIconEngine(which, color));
}
