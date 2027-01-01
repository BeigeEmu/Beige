/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Settings: only the cards that are fitted have a row; an "Add a ..."
 *          link shows the next one. What the rows hold is not changed by this.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2027 Beige contributors
 */
#ifndef QT_FITTEDROWS_HPP
#define QT_FITTEDROWS_HPP

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>

class LinkButton;
class QComboBox;
class QGridLayout;
class QWidget;

class FittedRows : public QObject {
    Q_OBJECT

public:
    /* A child of page; page's own Show event starts the rows afresh */
    FittedRows(const QString &addText, QWidget *page);

    /* A row with a list whose value 0 is "None"; always: shown even then */
    void addCombo(const QList<QWidget *> &widgets, QComboBox *combo, bool always = false);
    /* Any other row, which the link offers by name in a menu */
    void addChoice(const QList<QWidget *> &widgets, const QString &name, const std::function<bool()> &fitted,
                   const std::function<bool()> &available, const std::function<void()> &fit);

    LinkButton *link() const { return button; }
    /* Whether the link offers its rows by name */
    bool isNamed() const { return !rows.isEmpty() && (rows[0].combo == nullptr); }
    /* Puts the link in a row of its own in a grid, before the one given */
    void insertLink(QGridLayout *grid, int row);

    /* Every row shows until then, so that a dialog can take its size */
    void activate();
    void refresh();

    /* The set of rows a widget is in, nullptr for none */
    static FittedRows *of(const QWidget *widget);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Row {
        QList<QWidget *>      widgets;
        QComboBox            *combo = nullptr;
        QString               name;
        std::function<bool()> fitted;
        std::function<bool()> available;
        std::function<void()> fit;
        bool                  always = false;
    };

    void add(const Row &row);
    void addClicked();
    void open(int row);
    void refreshSoon();

    QList<Row>  rows;
    QSet<int>   opened;
    QString     addText;
    LinkButton *button;
    bool        active  = false;
    bool        pending = false;
};

#endif
