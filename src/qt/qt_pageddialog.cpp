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

#include "qt_fittedrows.hpp"
#include "qt_lineicon.hpp"
#include "qt_linkbutton.hpp"
#include "qt_vmmanager_theme.hpp"

#include <QAbstractListModel>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFontMetrics>
#include <QGroupBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTextDocumentFragment>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cstring>

/* The pages, with a heading before the first of each group */
class PageListModel : public QAbstractListModel {
public:
    PageListModel(const QVector<PagedDialog::Page> &pages, QObject *parent)
        : QAbstractListModel(parent)
        , pages(pages)
    {
        const char *group = nullptr;
        for (int i = 0; i < pages.size(); i++) {
            if ((pages[i].group != nullptr) && ((group == nullptr) || strcmp(group, pages[i].group))) {
                group = pages[i].group;
                rows.append(-1 - i);
            }
            rows.append(i);
        }
        grouped    = (group != nullptr);
        fontHeight = QFontMetrics(qApp->font()).height();
    }

    QVariant      data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    int           rowCount(const QModelIndex &parent = QModelIndex()) const override;

    int     rowOf(int page) const { return rows.indexOf(page); }
    int     pageAt(int row) const { return rows.at(row); }
    QString name(int page) const { return tr(pages.at(page).name); }

private:
    QVector<PagedDialog::Page> pages;
    QVector<int>               rows; /* a page's index, or -1 less it for the heading before it */
    bool                       grouped;
    int                        fontHeight;
};

QVariant
PageListModel::data(const QModelIndex &index, int role) const
{
    Q_ASSERT(checkIndex(index, QAbstractItemModel::CheckIndexOption::IndexIsValid | QAbstractItemModel::CheckIndexOption::ParentIsInvalid));

    const int  page    = rows.at(index.row());
    const bool heading = (page < 0);

    switch (role) {
        case Qt::DisplayRole:
            return heading ? tr(pages.at(-1 - page).group) : name(page);
        case Qt::SizeHintRole:
            return QSize(-1, grouped ? ((fontHeight * 7) / 4) : (fontHeight * 2));
        case Qt::ForegroundRole:
            return heading ? QVariant(Workbench::muted(QApplication::palette())) : QVariant();
        case Qt::TextAlignmentRole:
            return heading ? QVariant(Qt::AlignLeft | Qt::AlignBottom) : QVariant();
        case Qt::FontRole:
            if (heading) {
                QFont font = qApp->font();
                if (font.pointSizeF() > 0)
                    font.setPointSizeF(font.pointSizeF() * 0.92);
                return font;
            }
            return {};
        default:
            return {};
    }
}

Qt::ItemFlags
PageListModel::flags(const QModelIndex &index) const
{
    return (rows.at(index.row()) < 0) ? Qt::NoItemFlags : (Qt::ItemIsEnabled | Qt::ItemIsSelectable);
}

int
PageListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : rows.size();
}

/* The frame around a setting the search went to; it goes after a while */
class FoundMark : public QWidget {
public:
    explicit FoundMark(const QRect &rect, QWidget *parent)
        : QWidget(parent)
    {
        setObjectName("foundMark");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(rect.adjusted(-4, -3, 4, 3));
        raise();
        show();
        QTimer::singleShot(3000, this, &QObject::deleteLater);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter     p(this);
        const QColor color = Workbench::accentText(palette());
        QColor       fill  = color;
        fill.setAlphaF(0.12);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(color, 2));
        p.setBrush(fill);
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 5, 5);
    }
};

static PageListModel *
pageModel(const QListView *view)
{
    return static_cast<PageListModel *>(view->model());
}

PagedDialog::PagedDialog(const QString &title, const QSize &defaultSize, const QVector<Page> &pages,
                         QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::PagedDialog)
    , defaultSize(defaultSize)
{
    ui->setupUi(this);
    setWindowTitle(title);

    QFont font = ui->headerLabel->font();
    font.setBold(true);
    if (font.pointSizeF() > 0)
        font.setPointSizeF(font.pointSizeF() * 1.3);
    ui->headerLabel->setFont(font);
    ui->searchField->hide();
    ui->searchResults->hide();

    ui->listView->setModel(new PageListModel(pages, this));

    connect(ui->listView->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &current, const QModelIndex &) {
                const int page = current.isValid() ? pageModel(ui->listView)->pageAt(current.row()) : -1;
                if (page < 0)
                    return;
                aboutToShowPage(page);
                ui->stackedWidget->setCurrentIndex(page);
                ui->headerLabel->setText(pageModel(ui->listView)->name(page));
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
    const auto *model = pageModel(ui->listView);
    ui->listView->setCurrentIndex(model->index(model->rowOf(index), 0));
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
        /* Beige: the tabs are named, as the pages are, without pictures. */
        for (auto *tabs : ui->stackedWidget->findChildren<QTabWidget *>()) {
            for (int i = 0; i < tabs->count(); i++)
                tabs->setTabIcon(i, QIcon());
        }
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

        /* Beige: with the size taken, the rows with nothing fitted go. */
        for (auto *rows : ui->stackedWidget->findChildren<FittedRows *>())
            rows->activate();
        ui->listView->setFocus();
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

void
PagedDialog::setSearchable(const QString &placeholder)
{
    searchable = true;
    ui->searchField->setPlaceholderText(placeholder);
    ui->searchField->addAction(lineIcon(LineIcon::Search), QLineEdit::LeadingPosition);
    ui->searchField->installEventFilter(this);
    ui->searchField->show();

    auto *find = new QAction(this);
    find->setShortcut(QKeySequence::Find);
    addAction(find);
    connect(find, &QAction::triggered, this, [this] {
        ui->searchField->setFocus(Qt::ShortcutFocusReason);
        ui->searchField->selectAll();
    });
    connect(ui->searchField, &QLineEdit::textChanged, this, &PagedDialog::search);
    const auto choose = [this](QListWidgetItem *item) {
        const int row = ui->searchResults->row(item);
        if ((row < 0) || (row >= results.size()))
            return;
        const Found found = index.at(results.at(row));
        /* Back to the list of pages, but not from inside this list's own signal */
        QTimer::singleShot(0, this, [this, found] {
            ui->searchField->clear();
            goTo(found);
        });
    };
    connect(ui->searchResults, &QListWidget::itemClicked, this, choose);
    connect(ui->searchResults, &QListWidget::itemActivated, this, [choose](QListWidgetItem *item) {
        /* A single click already went there, where that activates */
        if (!item->listWidget()->style()->styleHint(QStyle::SH_ItemView_ActivateItemOnSingleClick, nullptr, item->listWidget()))
            choose(item);
    });
}

/* A widget's words without the shortcut mark, the colon and any markup;
   empty for a paragraph, which is no setting's name */
static QString
settingName(const QString &text)
{
    QString name = text;
    if (Qt::mightBeRichText(name))
        name = QTextDocumentFragment::fromHtml(name).toPlainText();
    static const QRegularExpression mark("&(?!&)");
    name.remove(mark);
    name = name.simplified();
    while (name.endsWith(':') || name.endsWith(QChar(0xff1a)))
        name.chop(1);
    return (name.size() > 70) ? QString() : name.trimmed();
}

/* Everything on the pages that has a name, as the pages are now */
void
PagedDialog::buildIndex()
{
    index.clear();
    const auto *model = pageModel(ui->listView);

    for (int page = 0; page < ui->stackedWidget->count(); page++) {
        QWidget *root = ui->stackedWidget->widget(page);
        index.append({ model->name(page), QString(), QString(), root, page, -1 });

        for (auto *widget : root->findChildren<QWidget *>()) {
            /* Hidden ones are left out, but for what an "Add a ..." link would
               show; the tabs that are not in front are hidden too */
            QWidget    *target = widget;
            QStringList where;
            bool        usable = true;
            for (QWidget *w = widget; w != root; w = w->parentWidget()) {
                auto *stack = qobject_cast<QStackedWidget *>(w->parentWidget());
                if (stack != nullptr) {
                    if (auto *tabs = qobject_cast<QTabWidget *>(stack->parentWidget()))
                        where.prepend(settingName(tabs->tabText(tabs->indexOf(w))));
                } else if (w->isHidden()) {
                    const auto *rows = FittedRows::of(w);
                    /* Cards not fitted are only "Card 2", "Card 3": their link has the name */
                    if ((rows == nullptr) || !rows->isNamed() || rows->link()->isHidden()) {
                        usable = false;
                        break;
                    }
                    target = rows->link();
                } else if (const auto *box = qobject_cast<QGroupBox *>(w); (box != nullptr) && (w != widget) && !box->title().isEmpty())
                    where.prepend(settingName(box->title()));
                if (w->isWindow())
                    usable = false;
            }
            if (!usable)
                continue;
            where.prepend(model->name(page));

            const QString trail = where.join(QString::fromUtf8(" \u203a "));
            const QString hint  = settingName(widget->toolTip());
            if (auto *tabs = qobject_cast<QTabWidget *>(widget)) {
                for (int i = 0; i < tabs->count(); i++) {
                    /* "General" says nothing that the page's name does not */
                    if (tabs->isTabVisible(i) && (tabs->count() > 1) && (i > 0))
                        index.append({ settingName(tabs->tabText(i)), QString(), trail, tabs, page, i });
                }
                continue;
            }

            QString name;
            if (const auto *label = qobject_cast<QLabel *>(widget))
                name = settingName(label->text());
            else if (const auto *box = qobject_cast<QGroupBox *>(widget))
                name = settingName(box->title());
            else if (qobject_cast<QCheckBox *>(widget) || qobject_cast<QRadioButton *>(widget) || qobject_cast<LinkButton *>(widget))
                name = settingName(qobject_cast<QAbstractButton *>(widget)->text());
            if (name.size() > 1)
                index.append({ name, hint, trail, target, page, -1 });
        }
    }
}

void
PagedDialog::search(const QString &text)
{
    const QStringList words = text.simplified().split(' ', Qt::SkipEmptyParts);

    ui->searchResults->clear();
    results.clear();
    /* One goes before the other comes, or the dialog grows to hold both */
    if (words.isEmpty()) {
        ui->searchResults->hide();
        ui->listView->show();
    } else {
        ui->listView->hide();
        ui->searchResults->show();
    }
    if (words.isEmpty()) {
        index.clear();
        return;
    }
    /* The pages change with the machine: read them at each new search */
    if (index.isEmpty())
        buildIndex();

    const auto has = [&words](const QString &in) {
        return std::all_of(words.begin(), words.end(), [&in](const QString &word) { return in.contains(word, Qt::CaseInsensitive); });
    };
    /* By name first, then by where they are and what their tips say */
    QSet<QString> seen;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < index.size(); i++) {
            const Found &f      = index[i];
            const bool   byName = has(f.text);
            if ((pass == 0) ? !byName : (byName || !has(f.text + ' ' + f.where + ' ' + f.hint)))
                continue;
            const QString key = f.text + '\n' + f.where;
            if (seen.contains(key))
                continue;
            seen.insert(key);
            results.append(i);
            auto *item = new QListWidgetItem(f.where.isEmpty() ? f.text : key, ui->searchResults);
            item->setToolTip(f.where.isEmpty() ? f.text : QString::fromUtf8("%1 \u203a %2").arg(f.where, f.text));
        }
    }
    if (results.isEmpty()) {
        auto *none = new QListWidgetItem(tr("No setting found"), ui->searchResults);
        none->setFlags(Qt::NoItemFlags);
    } else
        ui->searchResults->setCurrentRow(0);
}

/* To the page and tab of a setting, which is marked for a moment */
void
PagedDialog::goTo(const Found &found)
{
    const QPointer<QWidget> widget = found.widget;

    showPage(found.page);
    if (widget.isNull() || (widget == ui->stackedWidget->widget(found.page))) {
        ui->listView->setFocus();
        return;
    }

    for (QWidget *w = widget; w != this; w = w->parentWidget()) {
        if (auto *stack = qobject_cast<QStackedWidget *>(w->parentWidget())) {
            if (auto *tabs = qobject_cast<QTabWidget *>(stack->parentWidget()))
                tabs->setCurrentWidget(w);
        }
    }
    if (found.tab >= 0)
        qobject_cast<QTabWidget *>(widget)->setCurrentIndex(found.tab);

    /* Once the page has its layout */
    QTimer::singleShot(0, this, [this, widget, tab = found.tab] {
        if (widget.isNull())
            return;
        for (auto *mark : ui->stackedWidget->findChildren<QWidget *>("foundMark"))
            mark->deleteLater();
        for (QWidget *w = widget->parentWidget(); w != this; w = w->parentWidget()) {
            if (auto *area = qobject_cast<QScrollArea *>(w))
                area->ensureWidgetVisible(widget);
        }

        if (tab >= 0) {
            auto *bar = qobject_cast<QTabWidget *>(widget)->tabBar();
            bar->setFocus(Qt::OtherFocusReason);
            new FoundMark(bar->tabRect(tab).adjusted(4, 3, -4, -3), bar);
            return;
        }

        /* A label: with the field beside it */
        QWidget *parent = widget->parentWidget();
        QRect    rect   = widget->geometry();
        QWidget *field  = (widget->focusPolicy() != Qt::NoFocus) ? widget.data() : nullptr;
        if (qobject_cast<QLabel *>(widget)) {
            for (auto *w : parent->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
                const QRect g = w->geometry();
                if (w->isHidden() || (w->focusPolicy() == Qt::NoFocus) || (g.left() < rect.right()) || (g.center().y() < widget->y()) || (g.center().y() > widget->geometry().bottom()))
                    continue;
                if ((field == nullptr) || (g.left() < field->x()))
                    field = w;
            }
            if (field != nullptr)
                rect = rect.united(field->geometry());
        }
        if ((field != nullptr) && field->isEnabled())
            field->setFocus(Qt::OtherFocusReason);
        /* On the whole page, or the edges of a tight box would cut it */
        QWidget *page = parent;
        while ((page->parentWidget() != this) && !qobject_cast<QStackedWidget *>(page->parentWidget())
               && !qobject_cast<QScrollArea *>(page->parentWidget()->parentWidget()))
            page = page->parentWidget();
        new FoundMark(QRect(parent->mapTo(page, rect.topLeft()), rect.size()), page);
    });
}

/* In the search field, Enter goes to the first result instead of saving the
   dialog, Escape clears the field instead of closing it, and the arrows move
   in the results */
bool
PagedDialog::eventFilter(QObject *watched, QEvent *event)
{
    if ((watched == ui->searchField) && (event->type() == QEvent::KeyPress) && !ui->searchField->text().isEmpty()) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        const int row = ui->searchResults->currentRow();
        switch (key) {
            case Qt::Key_Return:
            case Qt::Key_Enter:
                if (!results.isEmpty())
                    emit ui->searchResults->itemClicked(ui->searchResults->item(qMax(0, row)));
                return true;
            case Qt::Key_Escape:
                ui->searchField->clear();
                return true;
            case Qt::Key_Down:
            case Qt::Key_Up:
                if (!results.isEmpty())
                    ui->searchResults->setCurrentRow(qBound(0, row + ((key == Qt::Key_Down) ? 1 : -1), int(results.size()) - 1));
                return true;
            default:
                break;
        }
    }
    return QDialog::eventFilter(watched, event);
}
