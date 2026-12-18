/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Beige VM manager list view delegate module: the Workbench
 *          sidebar. Each row is the machine's icon in a badge, its name, its
 *          processor and memory, and on the right its state: running or
 *          paused with the time since it started, or when it last ran.
 *          The rows come sorted active first (StringListProxyModel), and a
 *          heading opens each of the two groups.
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include <QApplication>
#include <QPainterPath>

#include "qt_vmmanager_listviewdelegate.hpp"
#include "qt_vmmanager_model.hpp"
#include "qt_vmmanager_theme.hpp"

namespace {
constexpr int kHeading = 30; /* group heading */
constexpr int kRow     = 58;
constexpr int kBadge   = 38;
constexpr int kMarginX = 8;
}

VMManagerListViewDelegate::VMManagerListViewDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
    default_icon = QIcon(":/settings/qt/icons/Beige-gray.ico");
}

VMManagerListViewDelegate::~VMManagerListViewDelegate()
    = default;

bool
VMManagerListViewDelegate::startsGroup(const QModelIndex &index)
{
    if (index.row() == 0)
        return true;
    const QModelIndex prev = index.model()->index(index.row() - 1, 0, index.parent());
    return prev.data(VMManagerModel::Roles::Active).toBool() != index.data(VMManagerModel::Roles::Active).toBool();
}

int
VMManagerListViewDelegate::groupCount(const QModelIndex &index)
{
    const bool active = index.data(VMManagerModel::Roles::Active).toBool();
    int        count  = 0;
    for (int r = index.row(); r < index.model()->rowCount(index.parent()); r++) {
        if (index.model()->index(r, 0, index.parent()).data(VMManagerModel::Roles::Active).toBool() != active)
            break;
        count++;
    }
    return count;
}

QRect
VMManagerListViewDelegate::rowRect(const QStyleOptionViewItem &option, const QModelIndex &index)
{
    QRect r = option.rect;
    if (startsGroup(index))
        r.setTop(r.top() + kHeading);
    return r.adjusted(kMarginX, 1, -kMarginX, -1);
}

void
VMManagerListViewDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const
{
    QStyleOptionViewItem opt(option);
    initStyleOption(&opt, index);
    /* The window's palette, not the list's: the list's stylesheet makes its
       background transparent, which reads as black with no alpha, and every
       colour mixed from it came out black (light mode: black rows, black text) */
    const QPalette pal = opt.widget ? opt.widget->window()->palette() : QApplication::palette();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setClipRect(opt.rect);

    const bool active = index.data(VMManagerModel::Roles::Active).toBool();

    /* Group heading: "ACTIVE · 2" */
    if (startsGroup(index)) {
        QFont f(opt.font);
        f.setPointSizeF(opt.font.pointSizeF() * 0.82);
        f.setBold(true);
        f.setLetterSpacing(QFont::PercentageSpacing, 108);
        painter->setFont(f);
        painter->setPen(Workbench::muted(pal));
        const QRect h(opt.rect.left() + kMarginX + 8, opt.rect.top() + 6, opt.rect.width() - 2 * kMarginX - 16, kHeading - 8);
        const QString title = active ? tr("Active") : tr("Powered off");
        painter->drawText(h, Qt::AlignLeft | Qt::AlignVCenter,
                          QString("%1  \u00b7  %2").arg(title.toUpper()).arg(groupCount(index)));
    }

    const QRect row      = rowRect(opt, index);
    const bool  selected = opt.state & QStyle::State_Selected;
    const bool  hovered  = opt.state & QStyle::State_MouseOver;

    if (selected || hovered) {
        QPainterPath path;
        path.addRoundedRect(QRectF(row), 7, 7);
        painter->fillPath(path, Workbench::mix(pal.color(QPalette::Text), pal.color(QPalette::Base), selected ? 0.10 : 0.05));
        if (selected) {
            QPainterPath bar;
            bar.addRoundedRect(QRectF(row.left(), row.top() + 8, 3, row.height() - 16), 1.5, 1.5);
            painter->fillPath(bar, Workbench::accent());
        }
    }

    /* Icon badge */
    const QRect badge(row.left() + 10, row.top() + (row.height() - kBadge) / 2, kBadge, kBadge);
    {
        QPainterPath path;
        path.addRoundedRect(QRectF(badge), 9, 9);
        painter->fillPath(path, Workbench::mix(pal.color(QPalette::Text), pal.color(QPalette::Base), 0.08));
        QIcon icon = default_icon;
        if (const auto custom = index.data(VMManagerModel::Roles::Icon).toString(); !custom.isEmpty()) {
            const QPixmap pm(custom);
            if (!pm.isNull())
                icon = QIcon(pm);
        }
        const int is = 26;
        icon.paint(painter, QRect(badge.center().x() - is / 2 + 1, badge.center().y() - is / 2 + 1, is, is));
    }

    /* Right side: state */
    QFont small(opt.font);
    small.setPointSizeF(opt.font.pointSizeF() * 0.88);
    const QFontMetrics sfm(small);
    const auto         status = index.data(VMManagerModel::Roles::ProcessStatus).value<VMManagerSystem::ProcessStatus>();
    QString            stateTop;
    QString            stateBottom;
    QColor             dot;
    if (active) {
        const bool isPaused = (status == VMManagerSystem::ProcessStatus::Paused) || (status == VMManagerSystem::ProcessStatus::PausedWaiting);
        dot         = isPaused ? Workbench::paused() : Workbench::running();
        stateTop    = isPaused ? tr("Paused") : tr("Running");
        stateBottom = Workbench::uptime(index.data(VMManagerModel::Roles::StartTime).toDateTime());
    } else
        stateBottom = Workbench::lastRun(index.data(VMManagerModel::Roles::LastUsed).toDateTime());

    const int stateWidth = qMax(sfm.horizontalAdvance(stateTop) + 14, sfm.horizontalAdvance(stateBottom));
    const int right      = row.right() - 12;
    painter->setFont(small);
    if (!stateTop.isEmpty()) {
        const QRect top(right - stateWidth, row.top() + 11, stateWidth, sfm.height());
        painter->setPen(dot);
        painter->drawText(top, Qt::AlignRight | Qt::AlignVCenter, stateTop);
        const int tw = sfm.horizontalAdvance(stateTop);
        painter->setPen(Qt::NoPen);
        painter->setBrush(dot);
        painter->drawEllipse(QPointF(top.right() - tw - 8, top.center().y() + 1), 3.5, 3.5);
        painter->setPen(Workbench::muted(pal));
        painter->drawText(QRect(right - stateWidth, top.bottom() + 2, stateWidth, sfm.height()), Qt::AlignRight | Qt::AlignVCenter, stateBottom);
    } else {
        painter->setPen(Workbench::muted(pal));
        painter->drawText(QRect(right - stateWidth, row.top(), stateWidth, row.height()), Qt::AlignRight | Qt::AlignVCenter, stateBottom);
    }

    /* Name and the processor / memory line */
    const int   textLeft = badge.right() + 12;
    const int   textW    = qMax(0, right - stateWidth - 10 - textLeft);
    QFont       name(opt.font);
    name.setWeight(QFont::DemiBold);
    const QFontMetrics nfm(name);
    painter->setFont(name);
    painter->setPen(pal.color(QPalette::Text));
    painter->drawText(QRect(textLeft, row.top() + 10, textW, nfm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                      nfm.elidedText(opt.text, Qt::ElideRight, textW));

    QStringList sub;
    if (const auto cpu = index.data(VMManagerModel::Roles::CpuShort).toString(); !cpu.isEmpty())
        sub << cpu;
    if (const auto mem = index.data(VMManagerModel::Roles::MemShort).toString(); !mem.isEmpty())
        sub << mem;
    painter->setFont(small);
    painter->setPen(Workbench::muted(pal));
    painter->drawText(QRect(textLeft, row.top() + 12 + nfm.height(), textW, sfm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                      sfm.elidedText(sub.join(QString::fromUtf8(" \u00b7 ")), Qt::ElideRight, textW));

    painter->restore();
}

QSize
VMManagerListViewDelegate::sizeHint(const QStyleOptionViewItem &option,
                                    const QModelIndex          &index) const
{
    /* The list view stretches the rows to its own width */
    const int h = qMax(kRow, QFontMetrics(option.font).height() * 3 + 8);
    return { 200, h + (startsGroup(index) ? kHeading : 0) };
}
