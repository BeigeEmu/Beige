/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Header for the VM manager list view delegate module: the
 *          Workbench sidebar's rows and group headings.
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#ifndef QT_VMMANAGER_LISTVIEWDELEGATE_H
#define QT_VMMANAGER_LISTVIEWDELEGATE_H

#include <QPainter>
#include <QStyledItemDelegate>
#include "qt_vmmanager_system.hpp"

class VMManagerListViewDelegate final : public QStyledItemDelegate {
    Q_OBJECT

public:
    explicit VMManagerListViewDelegate(QObject *parent = nullptr);
    ~VMManagerListViewDelegate() override;

    void                paint(QPainter *painter, const QStyleOptionViewItem &option,
                              const QModelIndex &index) const override;
    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem &option,
                                 const QModelIndex          &index) const override;

    /* The row's own part, below its group heading if it has one */
    [[nodiscard]] static QRect rowRect(const QStyleOptionViewItem &option, const QModelIndex &index);

private:
    /* A group heading goes above the first row of each group */
    [[nodiscard]] static bool startsGroup(const QModelIndex &index);
    [[nodiscard]] static int  groupCount(const QModelIndex &index);

    QIcon default_icon;
};
#endif // QT_VMMANAGER_LISTVIEWDELEGATE_H
