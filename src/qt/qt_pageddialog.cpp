/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Paged dialog UI module, shared by the settings and the
 *          preferences.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 */
#include "qt_pageddialog.hpp"
#include "ui_qt_pageddialog.h"

#include <QAbstractListModel>
#include <QApplication>
#include <QComboBox>
#include <QFontMetrics>
#include <QIcon>
#include <QLayout>
#include <QVBoxLayout>

class PageListModel : public QAbstractListModel {
public:
    PageListModel(const QVector<PagedDialog::Page> &pages, QObject *parent)
        : QAbstractListModel(parent)
        , pages(pages)
    {
        fontHeight = QFontMetrics(qApp->font()).height();
    }

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    int      rowCount(const QModelIndex &parent = QModelIndex()) const override;

private:
    QVector<PagedDialog::Page> pages;
    int                        fontHeight;
};

QVariant
PageListModel::data(const QModelIndex &index, int role) const
{
    Q_ASSERT(checkIndex(index, QAbstractItemModel::CheckIndexOption::IndexIsValid | QAbstractItemModel::CheckIndexOption::ParentIsInvalid));

    switch (role) {
        case Qt::DisplayRole:
            return tr(pages.at(index.row()).name);
        case Qt::DecorationRole:
            return QIcon(QString(":/settings/qt/icons/%1.ico").arg(pages.at(index.row()).icon));
        case Qt::SizeHintRole:
            return QSize(-1, fontHeight * 2);
        default:
            return {};
    }
}

int
PageListModel::rowCount(const QModelIndex &parent) const
{
    (void) parent;
    return pages.size();
}

PagedDialog::PagedDialog(const QString &title, const QSize &defaultSize, const QVector<Page> &pages,
                         QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::PagedDialog)
    , defaultSize(defaultSize)
{
    ui->setupUi(this);
    setWindowTitle(title);

    ui->listView->setModel(new PageListModel(pages, this));

    connect(ui->listView->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &current, const QModelIndex &previous) {
                aboutToShowPage(current.row());
                ui->stackedWidget->setCurrentIndex(current.row());
                ui->headerIcon->setPixmap(qvariant_cast<QIcon>(ui->listView->model()->data(current, Qt::DecorationRole)).pixmap(QSize(16, 16)));
                ui->headerLabel->setText(ui->listView->model()->data(current, Qt::DisplayRole).toString());
                growToFitPages();
            });
}

PagedDialog::~PagedDialog()
{
    delete ui;
}

QStackedWidget *
PagedDialog::pageStack() const
{
    return ui->stackedWidget;
}

void
PagedDialog::setFooterWidget(QWidget *widget)
{
    auto *row = new QHBoxLayout;

    layout()->removeWidget(ui->buttonBox);
    row->addWidget(widget, 1);
    row->addWidget(ui->buttonBox);
    static_cast<QVBoxLayout *>(layout())->addLayout(row);
}

void
PagedDialog::showFirstPage()
{
    showPage(0);
}

void
PagedDialog::showPage(int index)
{
    ui->listView->setCurrentIndex(ui->listView->model()->index(index, 0));
}

void
PagedDialog::aboutToShowPage(int index)
{
    (void) index;
}

/* Hidden pages do not report a change of size, and a combo box takes the
   width of its items only when first shown. Bring all of it up to date, from
   the innermost widgets out. */
void
PagedDialog::updatePageSizes()
{
    for (auto *box : ui->stackedWidget->findChildren<QComboBox *>()) {
        if (box->sizeAdjustPolicy() == QComboBox::AdjustToContentsOnFirstShow) {
            box->setSizeAdjustPolicy(QComboBox::AdjustToContents);
            box->setSizeAdjustPolicy(QComboBox::AdjustToContentsOnFirstShow);
        }
    }

    const auto widgets = findChildren<QWidget *>();
    for (auto it = widgets.crbegin(); it != widgets.crend(); ++it) {
        if ((*it)->layout() != nullptr) {
            (*it)->layout()->invalidate();
            (*it)->layout()->activate();
        }
        (*it)->updateGeometry();
    }
    layout()->invalidate();
    layout()->activate();
}

/* The size is taken once, on the first show, when the pages are in place:
   the page stack needs as much room as its largest page, so the dialog fits
   all of them, with the text of the language in use. */
void
PagedDialog::showEvent(QShowEvent *event)
{
    if (!sized) {
        updatePageSizes();
        /* Beige: the list shows every page's row without scrolling. */
        int rows = 2 * ui->listView->frameWidth();
        for (int i = 0; i < ui->listView->model()->rowCount(); i++)
            rows += ui->listView->sizeHintForRow(i) + (2 * ui->listView->spacing());
        const QMargins margins = ui->listView->contentsMargins();
        ui->listView->setMinimumHeight(rows + margins.top() + margins.bottom());
        layout()->invalidate();
        layout()->activate();

        const QSize hint = minimumSizeHint();
        QSize       fit  = hint.expandedTo(defaultSize);

        /* Beige: a page with wrapped text can need more height at this width than its size hint says. */
        const QSize stackHint = ui->stackedWidget->minimumSizeHint();
        const int   width     = stackHint.width() + fit.width() - hint.width();
        for (int i = 0; i < ui->stackedWidget->count(); i++) {
            const QLayout *page = ui->stackedWidget->widget(i)->layout();
            if ((page != nullptr) && page->hasHeightForWidth())
                fit.setHeight(qMax(fit.height(), hint.height() + page->totalHeightForWidth(width) - stackHint.height()));
        }
        setFixedSize(fit);
        sized = true;
    }
    QDialog::showEvent(event);
}

void
PagedDialog::growToFitPages()
{
    if (!sized)
        return;

    /* The stack sits inside another widget's layout. Refresh those inner
       layouts first so the top-level size hint includes the selected page. */
    for (QWidget *widget = ui->stackedWidget; widget != this; widget = widget->parentWidget()) {
        if (widget->layout() != nullptr) {
            widget->layout()->invalidate();
            widget->layout()->activate();
        }
        widget->updateGeometry();
    }
    layout()->invalidate();
    layout()->activate();
    setFixedSize(size().expandedTo(minimumSizeHint()));
}
