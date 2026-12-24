/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The Sega Teradrive's two switches, in the toolbar while that is
 *             the machine.  PC / Mega Drive, on the front panel, can be thrown
 *             at any time and resets the machine at once: the BIOS then starts
 *             the other side.  VIDEO / RGB, on the back, says what the VIDEO
 *             output has and resets nothing; the TV on it is in the menu View >
 *             Non-primary monitors.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include "qt_teradrive_switch.hpp"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QToolBar>
#include <QToolButton>

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/teradrive.h>
}

TeradriveSwitch::TeradriveSwitch(QToolBar *toolbar, QAction *before)
    : QWidget(toolbar)
{
    auto *layout = new QHBoxLayout(this);
    auto *front  = new QButtonGroup(this);
    auto *back   = new QButtonGroup(this);

    layout->setContentsMargins(2, 0, 2, 0);
    layout->setSpacing(0);
    auto add = [this, layout](QButtonGroup *group, const QString &text, const QString &tip) {
        auto *button = new QToolButton(this);

        button->setText(text);
        button->setToolTip(tip);
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        group->addButton(button);
        layout->addWidget(button);
        return button;
    };
    pc        = add(front, tr("PC"), tr("Front panel switch: start as a PC (resets the machine)"));
    megaDrive = add(front, tr("Mega Drive"), tr("Front panel switch: start the cartridge on the Mega Drive (resets the machine)"));
    layout->addSpacing(8);
    video = add(back, tr("VIDEO"), tr("Switch on the back: the TV shows the same picture as the VGA monitor"));
    rgb   = add(back, tr("RGB"), tr("Switch on the back: the TV always shows the Mega Drive's picture"));

    separator = toolbar->insertSeparator(before);
    action    = toolbar->insertWidget(before, this);

    connect(pc, &QToolButton::clicked, this, [this] { flip(true); });
    connect(megaDrive, &QToolButton::clicked, this, [this] { flip(false); });
    connect(video, &QToolButton::clicked, this, [] { teradrive_set_back_switch(0); });
    connect(rgb, &QToolButton::clicked, this, [] { teradrive_set_back_switch(1); });

    refresh();
}

void
TeradriveSwitch::flip(bool toPc)
{
    /* Already there: a click on that side moves nothing. */
    if (toPc != !!teradrive_get_panel_switch())
        teradrive_set_panel_switch(toPc);
}

void
TeradriveSwitch::refresh()
{
    const bool fitted = machine_is_teradrive(machine);

    separator->setVisible(fitted);
    action->setVisible(fitted);
    (teradrive_get_panel_switch() ? pc : megaDrive)->setChecked(true);
    (teradrive_get_back_switch() ? rgb : video)->setChecked(true);
}
