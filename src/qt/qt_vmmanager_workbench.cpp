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
#include <QPixmap>
#include <QTextStream>
#include <QWidget>

#include "qt_lineicon.hpp"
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
    startButton->setIcon(lineIcon(LineIcon::Play));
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

namespace {

struct Family {
    const char *group; /* VMManagerSystem::cpuFamilyGroupFor() */
    const char *tag;
    QRgb        darkFace, darkText;
    QRgb        lightFace, lightText;
};

const Family families[] = {
    { "8086 / 8088",       "8088", 0x3A3A3A, 0xD0D0D0, 0xE6E6E6, 0x444444 },
    { "286",               "286",  0x4A3A1C, 0xF0C674, 0xF6E8C8, 0x6D4C08 },
    { "386",               "386",  0x24402F, 0x9ADBB4, 0xD5EEDF, 0x17603A },
    { "486 / 5x86",        "486",  0x1D3350, 0x9CC7FF, 0xD8E7FB, 0x1C4B8A },
    { "Pentium / MMX",     "P5",   0x33294F, 0xC9B8FF, 0xE5DFFA, 0x4A3594 },
    { "Pentium Pro",       "PPro", 0x44264A, 0xE9A9F2, 0xF5DCF8, 0x722C7E },
    { "Pentium II",        "P II", 0x4A2A22, 0xF2A08A, 0xFADFD7, 0x8C3620 },
    { "Pentium III",       "P III", 0x1F3F42, 0x8FD8DC, 0xD3EEF0, 0x145A60 },
    { "Pentium 4",         "P4",   0x4A2336, 0xF59CC0, 0xFBDCE8, 0x8A2453 },
    { "AMD K5 / K6",       "K6",   0x1E4038, 0x86DCC4, 0xD0EFE6, 0x0F5C49 },
    { "Cyrix 6x86 / MII",  "6x86", 0x3B4020, 0xD3DC8A, 0xECF0CF, 0x545C10 },
    { "IDT WinChip",       "C6",   0x2B3550, 0xB0BEF0, 0xDEE4FA, 0x35457F },
    { "Rise mP6",          "mP6",  0x402B3A, 0xE0AECB, 0xF4DFEB, 0x74385A },
    { "VIA C3",            "C3",   0x40301F, 0xE6B98A, 0xF4E3D1, 0x6F4518 },
};

}

void
wbPaintBadge(QPainter *painter, const QRectF &rect, const QString &iconFile, const QString &family, const QPalette &palette,
             const QFont &font)
{
    const qreal  radius = rect.width() * 0.23;
    QPainterPath face;
    face.addRoundedRect(rect, radius, radius);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    if (!iconFile.isEmpty()) {
        const QPixmap pm(iconFile);
        if (!pm.isNull()) {
            const int side = qRound(rect.width() * 0.66);
            painter->fillPath(face, Workbench::mix(palette.color(QPalette::Text), palette.color(QPalette::Base), 0.08));
            QIcon(pm).paint(painter, QRect(qRound(rect.center().x() - side / 2.0), qRound(rect.center().y() - side / 2.0), side, side));
            painter->restore();
            return;
        }
    }

    const bool dark = Workbench::isDark(palette);
    QString    tag;
    QColor     back = Workbench::mix(palette.color(QPalette::Text), palette.color(QPalette::Base), 0.10);
    QColor     text = Workbench::muted(palette);
    for (const auto &f : families) {
        if (family == QLatin1String(f.group)) {
            tag  = QLatin1String(f.tag);
            back = QColor(dark ? f.darkFace : f.lightFace);
            text = QColor(dark ? f.darkText : f.lightText);
            break;
        }
    }
    /* A processor outside the table: its maker's first letters */
    if (tag.isEmpty())
        tag = family.left(3).trimmed();

    painter->fillPath(face, back);
    QFont f(font);
    f.setBold(true);
    f.setPixelSize(qMax(8, qRound(rect.width() * 0.32)));
    while ((f.pixelSize() > 8) && (QFontMetricsF(f).horizontalAdvance(tag) > rect.width() - 6))
        f.setPixelSize(f.pixelSize() - 1);
    painter->setFont(f);
    painter->setPen(text);
    painter->drawText(rect, Qt::AlignCenter, tag);
    painter->restore();
}
