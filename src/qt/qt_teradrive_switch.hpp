/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The Sega Teradrive's PC / Mega Drive and VIDEO / RGB switches, in
 *             the toolbar while that is the machine.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#ifndef QT_TERADRIVE_SWITCH_HPP
#define QT_TERADRIVE_SWITCH_HPP

#include <QWidget>

class QAction;
class QToolBar;
class QToolButton;

class TeradriveSwitch : public QWidget {
    Q_OBJECT

public:
    TeradriveSwitch(QToolBar *toolbar, QAction *before);

    /* Follow the machine: shown or not, and where the switch is. */
    void refresh();

private:
    QAction     *separator;
    QAction     *action;
    QToolButton *pc;
    QToolButton *megaDrive;
    QToolButton *video;
    QToolButton *rgb;

    void flip(bool toPc);
};

#endif
