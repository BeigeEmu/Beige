/*
 * Beige  A fork of 86Box with extra features.
 *
 *        The ALR 6X6's touch LCD front panel in a window of its own.
 *
 *        Released under the GNU General Public License version 2 or
 *        later.  See COPYING for more information.
 */
#ifndef QT_ALRPANEL_HPP
#define QT_ALRPANEL_HPP

#include <QImage>
#include <QPointer>
#include <QWidget>

class QAction;
class QTimer;

class AlrPanelWindow : public QWidget {
    Q_OBJECT

public:
    explicit AlrPanelWindow(QWidget *parent = nullptr);

    void refresh(); /* take a new frame if there is one */

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void touchAt(const QPoint &pos, bool down);
    QRect screenRect() const;

    QImage   image;
    uint32_t gen     = 0;
    bool     pressed = false;
};

/* Opens the panel when a machine with it starts (without taking the focus),
   closes it when the machine goes, and keeps a Tools menu item to reopen it. */
class AlrPanelManager : public QObject {
    Q_OBJECT

public:
    AlrPanelManager(QWidget *mainWindow, QMenu *toolsMenu);

private:
    void poll();
    void show();

    QWidget                 *mainWindow;
    QAction                 *action;
    QPointer<AlrPanelWindow> window;
    QTimer                  *timer;
    bool                     wasPresent = false;
};

#endif
