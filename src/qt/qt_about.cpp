/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          About dialog module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *          Teemu Korhonen
 *          dob205
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2021-2022 Teemu Korhonen
 *          Copyright 2022 dob205
 */
#include "qt_about.hpp"
#include "qt_defs.hpp"

extern "C" {
#include <beige/version.h>
}

#include <QMessageBox>
#include <QIcon>
#include <QPushButton>

/* Beige: the owner's wording, and nothing else (the version is in the title
   bar); the link opens in the browser (QMessageBox's label opens links). */
About::About(QWidget *parent)
{
    setTextFormat(Qt::RichText);
    setText(tr("<b>Beige - a x86 PC Emulator by Xeon3D</b><br><br>"
               "Based off 86Box - <a href=\"https://86box.net\">https://86box.net</a>"));
    setTextInteractionFlags(Qt::TextBrowserInteraction);
    setWindowTitle(tr("About %1").arg(EMU_DISPLAY_NAME));
    const auto closeButton = addButton("OK", QMessageBox::ButtonRole::AcceptRole);
    setEscapeButton(closeButton);
    setIconPixmap(QIcon(EMU_ICON_PATH).pixmap(32, 32));
    setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
}

About::~About()
    = default;
