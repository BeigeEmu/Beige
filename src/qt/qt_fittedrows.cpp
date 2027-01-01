/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Settings: only the cards that are fitted have a row; an "Add a ..."
 *          link shows the next one.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2027 Beige contributors
 */
#include "qt_fittedrows.hpp"
#include "qt_linkbutton.hpp"

#include <QComboBox>
#include <QEvent>
#include <QGridLayout>
#include <QMenu>
#include <QTimer>
#include <QVariant>

static constexpr char rowsProperty[] = "fittedRows";

FittedRows::FittedRows(const QString &addText, QWidget *page)
    : QObject(page)
    , addText(addText)
    , button(new LinkButton(addText, page))
{
    button->setPlus(true);
    connect(button, &QToolButton::clicked, this, &FittedRows::addClicked);
    page->installEventFilter(this);
}

FittedRows *
FittedRows::of(const QWidget *widget)
{
    return qobject_cast<FittedRows *>(widget->property(rowsProperty).value<QObject *>());
}

void
FittedRows::add(const Row &row)
{
    for (auto *widget : row.widgets)
        widget->setProperty(rowsProperty, QVariant::fromValue<QObject *>(this));
    rows.append(row);
}

void
FittedRows::addCombo(const QList<QWidget *> &widgets, QComboBox *combo, bool always)
{
    Row row;
    row.widgets   = widgets;
    row.combo     = combo;
    row.always    = always;
    row.fitted    = [combo] { return combo->currentData().toInt() != 0; };
    row.available = [combo] { return combo->isEnabled() && (combo->count() > 1); };
    add(row);

    connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, &FittedRows::refreshSoon);
    combo->installEventFilter(this);
}

void
FittedRows::addChoice(const QList<QWidget *> &widgets, const QString &name, const std::function<bool()> &fitted,
                      const std::function<bool()> &available, const std::function<void()> &fit)
{
    Row row;
    row.widgets   = widgets;
    row.name      = name;
    row.fitted    = fitted;
    row.available = available;
    row.fit       = fit;
    add(row);
}

void
FittedRows::insertLink(QGridLayout *grid, int row)
{
    struct Item {
        QLayoutItem *item;
        int          row, column, rows, columns;
    };
    QList<Item> below;

    for (int i = grid->count() - 1; i >= 0; i--) {
        Item it {};
        grid->getItemPosition(i, &it.row, &it.column, &it.rows, &it.columns);
        if (it.row < row)
            continue;
        it.item = grid->takeAt(i);
        below.prepend(it);
    }
    for (const auto &it : std::as_const(below))
        grid->addItem(it.item, it.row + 1, it.column, it.rows, it.columns, it.item->alignment());
    grid->addWidget(button, row, 0, 1, grid->columnCount(), Qt::AlignLeft);
}

void
FittedRows::activate()
{
    active = true;
    refresh();
}

void
FittedRows::refreshSoon()
{
    if (pending)
        return;
    pending = true;
    QTimer::singleShot(0, this, [this] {
        pending = false;
        refresh();
    });
}

void
FittedRows::refresh()
{
    int more = 0;

    for (int i = 0; i < rows.size(); i++) {
        const Row &row       = rows[i];
        const bool available = row.available();
        bool       show;

        if (row.combo != nullptr) {
            /* A choice that can't be changed still shows while it holds something */
            show = !active || row.always || row.fitted() || (available && opened.contains(i));
        } else
            show = available && (!active || row.fitted() || opened.contains(i));
        /* Stays when set back to None, until the page is next shown */
        if (show && active)
            opened.insert(i);
        for (auto *widget : row.widgets)
            widget->setVisible(show);
        if (!show && available)
            more++;
    }

    if (active) {
        button->setText((isNamed() || (rows.size() == 1)) ? addText : QString("%1 (%2)").arg(addText, tr("%n more fit", "", more)));
        button->setVisible(more > 0);
    }
}

void
FittedRows::open(int i)
{
    opened.insert(i);
    if (rows[i].fit)
        rows[i].fit();
    refresh();
    if (auto *combo = rows[i].combo) {
        combo->setFocus(Qt::OtherFocusReason);
        /* Once the row has its place */
        QTimer::singleShot(0, combo, [combo] {
            if (combo->isVisible())
                combo->showPopup();
        });
    }
}

void
FittedRows::addClicked()
{
    QList<int> hidden;
    for (int i = 0; i < rows.size(); i++) {
        if (rows[i].available() && !rows[i].fitted() && !rows[i].always && !opened.contains(i))
            hidden.append(i);
    }
    if (hidden.isEmpty())
        return;
    if (rows[hidden[0]].combo != nullptr) {
        open(hidden[0]);
        return;
    }

    QMenu menu(button);
    for (const int i : std::as_const(hidden)) {
        auto *action = menu.addAction(QString(rows[i].name).replace('&', "&&"));
        connect(action, &QAction::triggered, this, [this, i] { open(i); });
    }
    menu.exec(button->mapToGlobal(QPoint(0, button->height())));
}

bool
FittedRows::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::EnabledChange)
        refreshSoon();
    else if ((watched == parent()) && (event->type() == QEvent::Show) && !event->spontaneous() && active) {
        opened.clear();
        refresh();
    }
    return QObject::eventFilter(watched, event);
}
