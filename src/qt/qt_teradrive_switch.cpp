/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The PC / Mega Drive switch on the Sega Teradrive's front panel, in
 *             the toolbar while that is the machine.  As on the machine, it
 *             can be thrown at any time and resets it at once: the BIOS then
 *             starts the other side.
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
    auto *group  = new QButtonGroup(this);

    layout->setContentsMargins(2, 0, 2, 0);
    layout->setSpacing(0);
    pc        = new QToolButton(this);
    megaDrive = new QToolButton(this);
    pc->setText(tr("PC"));
    pc->setToolTip(tr("Front panel switch: start as a PC (resets the machine)"));
    megaDrive->setText(tr("Mega Drive"));
    megaDrive->setToolTip(tr("Front panel switch: start the cartridge on the Mega Drive (resets the machine)"));
    for (auto *button : { pc, megaDrive }) {
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        group->addButton(button);
        layout->addWidget(button);
    }

    separator = toolbar->insertSeparator(before);
    action    = toolbar->insertWidget(before, this);

    connect(pc, &QToolButton::clicked, this, [this] { flip(true); });
    connect(megaDrive, &QToolButton::clicked, this, [this] { flip(false); });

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
}
