/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The VM Manager's Workbench widgets.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors
 */
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QTextStream>
#include <QWidget>

#include "qt_vmmanager_theme.hpp"
#include "qt_vmmanager_workbench.hpp"

/* ---- WbFlowLayout ---- */

WbFlowLayout::WbFlowLayout(QWidget *parent, int hSpacing, int vSpacing)
    : QLayout(parent)
    , hSpace(hSpacing)
    , vSpace(vSpacing)
{
    setContentsMargins(0, 0, 0, 0);
}

WbFlowLayout::~WbFlowLayout()
{
    QLayoutItem *item;
    while ((item = takeAt(0)))
        delete item;
}

void
WbFlowLayout::addItem(QLayoutItem *item)
{
    items.append(item);
}

int
WbFlowLayout::count() const
{
    return items.size();
}

QLayoutItem *
WbFlowLayout::itemAt(int index) const
{
    return items.value(index);
}

QLayoutItem *
WbFlowLayout::takeAt(int index)
{
    if ((index >= 0) && (index < items.size()))
        return items.takeAt(index);
    return nullptr;
}

Qt::Orientations
WbFlowLayout::expandingDirections() const
{
    return {};
}

bool
WbFlowLayout::hasHeightForWidth() const
{
    return true;
}

int
WbFlowLayout::heightForWidth(int width) const
{
    return doLayout(QRect(0, 0, width, 0), true);
}

void
WbFlowLayout::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    doLayout(rect, false);
}

QSize
WbFlowLayout::sizeHint() const
{
    return minimumSize();
}

QSize
WbFlowLayout::minimumSize() const
{
    QSize size;
    for (const QLayoutItem *item : items)
        size = size.expandedTo(item->minimumSize());
    const QMargins m = contentsMargins();
    return size + QSize(m.left() + m.right(), m.top() + m.bottom());
}

int
WbFlowLayout::doLayout(const QRect &rect, bool testOnly) const
{
    const QMargins m = contentsMargins();
    const QRect    r = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int            x = r.x();
    int            y = r.y();
    int            lineHeight = 0;

    /* Items not on screen yet count too: a widget just added is only shown
       later, and skipping it left it at 0,0 on top of the others */
    for (QLayoutItem *item : items) {
        const QSize hint  = item->sizeHint();
        int         nextX = x + hint.width() + hSpace;
        if (((nextX - hSpace) > r.right()) && (lineHeight > 0)) {
            x          = r.x();
            y          = y + lineHeight + vSpace;
            nextX      = x + hint.width() + hSpace;
            lineHeight = 0;
        }
        if (!testOnly)
            item->setGeometry(QRect(QPoint(x, y), hint));
        x          = nextX;
        lineHeight = qMax(lineHeight, hint.height());
    }
    return y + lineHeight - rect.y() + m.bottom();
}

/* ---- WbChip ---- */

WbChip::WbChip(const QString &label, int count, QWidget *parent)
    : QAbstractButton(parent)
    , chipLabel(label)
    , chipCount(count)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setText(label);
}

void
WbChip::setCount(int count)
{
    chipCount = count;
    updateGeometry();
    update();
}

QSize
WbChip::sizeHint() const
{
    QFont bold(font());
    bold.setWeight(QFont::DemiBold);
    const QFontMetrics fm(font());
    const QFontMetrics bfm(bold);
    return { 12 + fm.horizontalAdvance(chipLabel) + 7 + bfm.horizontalAdvance(QString::number(chipCount)) + 12, fm.height() + 10 };
}

void
WbChip::enterEvent(QEnterEvent *event)
{
    hover = true;
    update();
    QAbstractButton::enterEvent(event);
}

void
WbChip::leaveEvent(QEvent *event)
{
    hover = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void
WbChip::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette &pal = palette();
    const QRectF    r   = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath    path;
    path.addRoundedRect(r, r.height() / 2, r.height() / 2);

    QColor face   = isChecked() ? Workbench::mix(Workbench::accent(), pal.color(QPalette::Base), 0.22)
                                : Workbench::mix(pal.color(QPalette::Text), pal.color(QPalette::Base), hover ? 0.09 : 0.05);
    QColor edge   = isChecked() ? Workbench::accent() : Workbench::border(pal);
    QColor text   = isChecked() ? pal.color(QPalette::Text) : Workbench::mix(pal.color(QPalette::Text), pal.color(QPalette::Base), 0.85);
    QColor number = isChecked() ? Workbench::accentText(pal) : Workbench::muted(pal);
    p.fillPath(path, face);
    p.setPen(QPen(edge, hasFocus() ? 2 : 1));
    p.drawPath(path);

    const QFontMetrics fm(font());
    p.setPen(text);
    p.drawText(QRect(12, 0, fm.horizontalAdvance(chipLabel) + 1, height()), Qt::AlignVCenter | Qt::AlignLeft, chipLabel);
    QFont bold(font());
    bold.setWeight(QFont::DemiBold);
    p.setFont(bold);
    p.setPen(number);
    p.drawText(QRect(12 + fm.horizontalAdvance(chipLabel) + 7, 0, width(), height()), Qt::AlignVCenter | Qt::AlignLeft, QString::number(chipCount));
}

/* ---- WbCard ---- */

WbCard::WbCard(QWidget *parent)
    : QFrame(parent)
{
    setAttribute(Qt::WA_StyledBackground, false);
}

void
WbCard::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    path.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
    p.fillPath(path, Workbench::card(palette()));
    p.setPen(Workbench::border(palette()));
    p.drawPath(path);
}

/* ---- WbPill ---- */

WbPill::WbPill(QWidget *parent)
    : QLabel(parent)
{
    setAlignment(Qt::AlignCenter);
    QFont f(font());
    f.setPointSizeF(f.pointSizeF() * 0.86);
    f.setWeight(QFont::DemiBold);
    setFont(f);
}

void
WbPill::setColors(const QColor &background, const QColor &foreground)
{
    bg = background;
    fg = foreground;
    update();
}

QSize
WbPill::sizeHint() const
{
    const QFontMetrics fm(font());
    const int          w = fixedWidth ? fixedWidth : (fm.horizontalAdvance(text()) + 18);
    return { w, fm.height() + 6 };
}

void
WbPill::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QSize  s = sizeHint();
    const QRectF r(0, (height() - s.height()) / 2.0, qMin(width(), s.width()), s.height());
    QPainterPath path;
    path.addRoundedRect(r, r.height() / 2, r.height() / 2);
    p.fillPath(path, bg);
    p.setPen(fg);
    p.drawText(r, Qt::AlignCenter, text());
}

/* ---- WbScreenshot ---- */

WbScreenshot::WbScreenshot(QWidget *parent)
    : QWidget(parent)
{
    QSizePolicy sp(QSizePolicy::Preferred, QSizePolicy::Preferred);
    sp.setHeightForWidth(true);
    setSizePolicy(sp);
    setMinimumSize(240, 150);
    setMaximumWidth(640);

    startButton = new QPushButton(tr("Start"), this);
    startButton->setCursor(Qt::PointingHandCursor);
    startButton->setIcon(QIcon(":/menuicons/qt/icons/run.ico"));
    startButton->hide();
    connect(startButton, &QPushButton::clicked, this, &WbScreenshot::startClicked);
}

void
WbScreenshot::setScreen(const QImage &image, Mode newMode, const QDateTime &when)
{
    if ((newMode == Mode::Off) || image.isNull())
        shot = QPixmap();
    else if ((image.cacheKey() != source.cacheKey()) || shot.isNull())
        shot = QPixmap::fromImage(image);
    source = (newMode == Mode::Off) ? QImage() : image;
    mode   = newMode;
    taken  = when;
    startButton->setVisible(mode == Mode::Off);
    update();
}

void
WbScreenshot::resizeEvent(QResizeEvent *)
{
    const QSize s = startButton->sizeHint();
    startButton->setGeometry((width() - s.width() - 24) / 2, (height() - s.height()) / 2 + 18, s.width() + 24, s.height() + 4);
}

void
WbScreenshot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(r, 10, 10);
    p.fillPath(clip, QColor(0x0B, 0x0C, 0x0E));

    p.save();
    p.setClipPath(clip);
    if (!shot.isNull()) {
        /* Fit the whole screen in, centred */
        const QSize scaled = shot.size().scaled(size(), Qt::KeepAspectRatio);
        const QRect target((width() - scaled.width()) / 2, (height() - scaled.height()) / 2, scaled.width(), scaled.height());
        p.drawPixmap(target, shot);
    } else if (mode != Mode::Paused) {
        p.setPen(QColor(0x8B, 0x91, 0x9B));
        p.drawText(rect().adjusted(0, (mode == Mode::Off) ? -30 : 0, 0, (mode == Mode::Off) ? -30 : 0), Qt::AlignCenter,
                   (mode == Mode::Off) ? tr("Powered off") : tr("Waiting for the screen\u2026"));
    }
    if (mode == Mode::Paused) {
        /* As VMware and VirtualBox show a suspended machine: the screen
           dimmed, a pause sign over it */
        p.fillRect(rect(), QColor(0, 0, 0, 150));
        const qreal  d = qBound(48.0, qMin(width(), height()) * 0.22, 96.0);
        const QRectF c(width() / 2.0 - d / 2, height() / 2.0 - d / 2, d, d);
        p.setPen(QPen(QColor(255, 255, 255, 200), qMax(2.0, d / 28)));
        p.setBrush(QColor(0, 0, 0, 90));
        p.drawEllipse(c);
        const qreal barW = d * 0.12, barH = d * 0.40, gap = d * 0.10;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 230));
        p.drawRoundedRect(QRectF(c.center().x() - gap / 2 - barW, c.center().y() - barH / 2, barW, barH), barW / 3, barW / 3);
        p.drawRoundedRect(QRectF(c.center().x() + gap / 2, c.center().y() - barH / 2, barW, barH), barW / 3, barW / 3);
    }
    p.restore();

    p.setPen(QPen(Workbench::border(palette()), 1));
    p.drawPath(clip);

    /* Badge: live with the screen's time, or paused */
    QFont f(font());
    f.setPointSizeF(f.pointSizeF() * 0.86);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    const QFontMetrics fm(f);
    QString text;
    QColor  dot;
    if (mode == Mode::Live) {
        text = taken.isValid() ? tr("Live \u00b7 %1").arg(QLocale().toString(taken.time(), QLocale::ShortFormat)) : tr("Live");
        dot  = Workbench::running();
    } else if (mode == Mode::Paused) {
        text = tr("Paused");
        dot  = Workbench::paused();
    }
    if (!text.isEmpty()) {
        const int    pad = dot.isValid() ? 22 : 10;
        const QRectF b(12, 12, fm.horizontalAdvance(text) + pad + 10, fm.height() + 8);
        QPainterPath bp;
        bp.addRoundedRect(b, b.height() / 2, b.height() / 2);
        p.fillPath(bp, QColor(0, 0, 0, 170));
        if (dot.isValid()) {
            p.setPen(Qt::NoPen);
            p.setBrush(dot);
            p.drawEllipse(QPointF(b.left() + 12, b.center().y()), 4, 4);
        }
        p.setPen(Qt::white);
        p.drawText(b.adjusted(pad, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, text);
    }
}

/* ---- WbHwReport ---- */

WbHwReport
WbHwReport::read(const QString &path)
{
    WbHwReport r;
    QFile      file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return r;
    r.written = QFileInfo(path).lastModified();

    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.startsWith('#'))
            continue;
        const int eq = line.indexOf('=');
        if (eq < 0)
            continue;
        const QString key   = line.left(eq);
        const QString value = line.mid(eq + 1);
        if (key == "machine")
            r.machine = value;
        else if (key == "slot") {
            /* bus:dev:type:number:occupied:name (the name may hold colons) */
            const auto f = value.split(':');
            if (f.size() < 6)
                continue;
            r.slotList.append({ f[0].toInt(), f[1].toInt(), f[2].toInt(), f[3].toInt(), f[4].toInt() != 0, f.mid(5).join(':') });
        } else if (key == "device") {
            const auto f = value.split(':');
            if (f.size() < 3)
                continue;
            r.devices.append({ f[0].toUInt(nullptr, 16), f[1], f.mid(2).join(':') });
        }
    }
    r.valid = !r.machine.isEmpty();
    return r;
}

QIcon
wbIcon(const QString &resource)
{
    return QIcon(resource);
}
