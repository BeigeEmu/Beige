/*
 * Beige: Preferences > Cores -- which of two versions of an emulation core the machine uses.
 * The VGA core: vid_vga_core.c (new) or vid_svga.c / vid_ega.c (old), saved as vga_legacy_core
 * and read when a video card is made, so at the next hard reset.
 */
#include "qt_preferencescores.hpp"

#include <QGroupBox>
#include <QLabel>
#include <QRadioButton>
#include <QVBoxLayout>

extern "C" {
#include <beige/beige.h>
extern int vgacore_env_override(void);
}

PreferencesCores::PreferencesCores(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    auto *vga       = new QGroupBox(tr("EGA and VGA cards"));
    auto *vgaLayout = new QVBoxLayout(vga);
    auto *vgaNew    = new QRadioButton(tr("&New core (recommended)"));
    vgaOld          = new QRadioButton(tr("&Old core"));
    vgaLayout->addWidget(vgaNew);
    vgaLayout->addWidget(vgaOld);
    (vga_legacy_core ? vgaOld : vgaNew)->setChecked(true);

    auto *note = new QLabel(tr("A change takes effect at the next hard reset. Cards that have not been moved to the "
                               "new core yet always use the old one."));
    note->setWordWrap(true);
    vgaLayout->addWidget(note);

    const int env = vgacore_env_override();
    if (env >= 0) {
        auto *forced = new QLabel((env ? tr("The %1 environment variable is set: the old core is used whatever is chosen here.")
                                       : tr("The %1 environment variable is set: the new core is used whatever is chosen here."))
                                      .arg("BEIGE_VGA_LEGACY_CORE"));
        forced->setWordWrap(true);
        vgaLayout->addWidget(forced);
    }

    layout->addWidget(vga);
    layout->addStretch(1);
}

void
PreferencesCores::save()
{
    vga_legacy_core = vgaOld->isChecked() ? 1 : 0;
}
