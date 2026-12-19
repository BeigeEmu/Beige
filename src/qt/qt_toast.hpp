/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A short notice in the bottom corner of the machine's screen,
 *          which goes away by itself.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef QT_TOAST_HPP
#define QT_TOAST_HPP

#include <QLabel>
#include <QString>
#include <QTimer>

/* A window of its own, as the Vulkan and OpenGL renderers draw over the main window's widgets. It never takes
   the focus or the mouse. */
class Toast : public QLabel {
    Q_OBJECT

public:
    /* anchor is the widget in whose bottom right corner the notices show. */
    explicit Toast(QWidget *anchor);

    /* Shows a notice, in place of the one that shows now. */
    void notify(const QString &title, const QString &text);

protected:
    bool eventFilter(QObject *receiver, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void place();

    QWidget *anchor;
    QString  title;
    QString  message;
    QTimer   timer;
};

#endif // QT_TOAST_HPP
