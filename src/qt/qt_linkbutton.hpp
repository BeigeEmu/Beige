/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A button that looks like a link: text in the accent colour,
 *          underlined under the pointer, with an optional line icon.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2027 Beige contributors
 */
#ifndef QT_LINKBUTTON_HPP
#define QT_LINKBUTTON_HPP

#include <QToolButton>

class LinkButton : public QToolButton {
    Q_OBJECT

public:
    explicit LinkButton(const QString &text = QString(), QWidget *parent = nullptr);

    /* A plus sign before the text */
    void setPlus(bool on);

protected:
    void changeEvent(QEvent *event) override;

private:
    void applyColors();

    bool    plus = false;
    QString applied; /* the colour the style sheet has now */
};

#endif
