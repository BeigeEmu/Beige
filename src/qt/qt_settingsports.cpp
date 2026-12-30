/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Serial/Parallel ports configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2022 Cacodemon345
 *          Copyright 2022 Jasmine Iwanek
 *          Copyright 2021 Joakim L. Gilje
 */
#include <cstdint>
#include <cstdio>
#include <vector>

extern "C" {
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/lpt.h>
#include <beige/scsi_device.h>
#include <beige/scsi_tape.h>
#include <beige/serial.h>
#include <beige/char.h>
#include <beige/keyboard.h>
#include <beige/mouse.h>
#include <beige/thread.h>
#include <beige/network.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"
#include "qt_preferences.hpp"

#include "qt_defs.hpp"

#include "qt_settings_completer.hpp"
#include "qt_settings_bus_tracking.hpp"
#include "qt_harddrive_common.hpp"

#include "qt_settingsports.hpp"
#include "ui_qt_settingsports.h"
#include "qt_settings.hpp"
#include "qt_usb_manager.hpp"
#include "qt_settingsmodems.hpp"
#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTimer>

#include <QStandardItem>

/* The "port" a COM/LPT network card, mouse or tablet is configured for. */
static int
configured_port(const device_t *device, int instance)
{
    if (instance > 0)
        device_context_inst(device, instance);
    else
        device_context(device);

    const int port = device_get_config_int("port");
    device_context_restore();
    return port;
}

/* A port taken by a serial or parallel network card, mouse or tablet, as the
   dialog's pages have them now: nothing can be attached to it. */
bool
SettingsPorts::portUsedByNetworkOrMouse(bool parallel, int port) const
{
    const Settings *s        = Settings::settings;
    const uint32_t  bus_flag = parallel ? DEVICE_LPT : DEVICE_COM;

    for (int i = 0; i < NET_CARD_MAX; i++) {
        const int       card   = s ? s->currentNetCard(i) : net_cards_conf[i].device_num;
        const device_t *device = (card == NET_INTERNAL) ? machine_get_net_device(machineId) : network_card_getdevice(card);

        if (device && (device->flags & bus_flag) && (configured_port(device, i + 1) == port))
            return true;
    }

    const int       mouse     = s ? s->currentMouse() : mouse_type;
    const int       tablet    = s ? s->currentTablet() : tablet_type;
    const device_t *devices[] = {
        (mouse == MOUSE_TYPE_INTERNAL) ? machine_get_mouse_device(machineId) : mouse_get_device(mouse),
        (tablet == TABLET_TYPE_INTERNAL) ? machine_get_tablet_device(machineId) : tablet_get_device(tablet)
    };
    for (const device_t *device : devices) {
        if (device && (device->flags & bus_flag) && (configured_port(device, 0) == port))
            return true;
    }

    return false;
}

SettingsPorts::SettingsPorts(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsPorts)
{
    ui->setupUi(this);
    ui->labelSerialBoard->setText(ui->labelSerialBoard->text() + Preferences::labelColon());

    for (int i = 0; i < PARALLEL_MAX; i++) {
        scLpt[i]                  = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1)), nullptr);
        lpt_device_cfg_changed[i] = 0;
        if (auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1)))
            checkBox->setChecked(lpt_ports[i].enabled > 0);
    }

    /* Follow the selected machine's defaults in the new VM dialog until
       the user picks a board (including None) or toggles a port. */
    if (config_get_string("Machine", "machine", nullptr) ||
        config_get_string("Ports (COM & LPT)", "serial_board", nullptr))
        preferredSerialBoard = serial_board_type;
    else
        comPortsUsingDefaults = (1 << SERIAL_MAX_UI) - 1;
    connect(ui->comboBoxSerialBoard, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        preferredSerialBoard = ui->comboBoxSerialBoard->currentData().toInt();
    });

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        scCom[i]                  = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1)), nullptr);
        com_device_cfg_changed[i] = 0;
        if (com_ports[i].enabled)
            requestedComPorts |= 1 << i;
        if (auto *checkBox = findChild<QCheckBox *>(QString("checkBoxSerial%1").arg(i + 1)))
            connect(checkBox, &QCheckBox::toggled, this, [this, i](bool checked) {
                comPortsUsingDefaults &= ~(1 << i);
                if (checked)
                    requestedComPorts |= 1 << i;
                else
                    requestedComPorts &= ~(1 << i);
                updateComPortControls(i);
            });
    }

    buildUsbTab();

    /* Beige: under a COM port holding a modem, where modems are set up
       (row 0 is the serial board). */
    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        auto *check  = findChild<QCheckBox *>(QString("checkBoxSerial%1").arg(i + 1));
        auto *combo  = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
        auto *button = findChild<QPushButton *>(QString("pushButtonConfigureCom%1").arg(i + 1));
        ui->gridLayoutCom->removeWidget(check);
        ui->gridLayoutCom->removeWidget(combo);
        ui->gridLayoutCom->removeWidget(button);
        ui->gridLayoutCom->addWidget(check, 2 * i + 1, 0);
        ui->gridLayoutCom->addWidget(combo, 2 * i + 1, 1);
        ui->gridLayoutCom->addWidget(button, 2 * i + 1, 2);
        comNote[i] = new QLabel();
        comNote[i]->setWordWrap(true);
        comNote[i]->hide();
        ui->gridLayoutCom->addWidget(comNote[i], 2 * i + 2, 1, 1, 2);
    }

    onCurrentMachineChanged(machine);
}

/* ------------------------------------------- COM ports and the Modems page --- */

static QComboBox *
com_combo(const SettingsPorts *page, int i)
{
    return page->findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
}

static bool
com_is_modem(int chardev)
{
    const device_t *dev = char_get_device(chardev);

    return dev && dev->internal_name && !strncmp(dev->internal_name, "modem_", 6);
}

int
SettingsPorts::comDevice(int i) const
{
    QComboBox *c = com_combo(this, i);

    return c ? c->currentData().toInt() : 0;
}

bool
SettingsPorts::comEnabled(int i) const
{
    auto *check = findChild<QCheckBox *>(QString("checkBoxSerial%1").arg(i + 1));

    return check && check->isChecked();
}

void
SettingsPorts::setComDevice(int i, int device)
{
    QComboBox *c   = com_combo(this, i);
    const int  row = c ? c->findData(device) : -1;

    if (row >= 0)
        c->setCurrentIndex(row);
}

void
SettingsPorts::comConfigured(int i)
{
    if ((i >= 0) && (i < SERIAL_MAX_UI)) {
        com_device_cfg_changed[i] = 1;
        if (comNote[i])   /* the summary under the port */
            comNote[i]->setText(QString("<small>&#9432; %1. %2</small>")
                                    .arg(SettingsModems::summary(char_get_device(comDevice(i)), i + 1).toHtmlEscaped(),
                                         tr("Set up in the Modems category (Configure).").toHtmlEscaped()));
    }
}

/* A COM port's device changed: the note under it, and the Modems page. */
void
SettingsPorts::comChanged(int i)
{
    if (comNote[i]) {
        const bool modem = comEnabled(i) && com_is_modem(comDevice(i));
        if (modem)
            comNote[i]->setText(QString("<small>&#9432; %1. %2</small>")
                                    .arg(SettingsModems::summary(char_get_device(comDevice(i)), i + 1).toHtmlEscaped(),
                                         tr("Set up in the Modems category (Configure).").toHtmlEscaped()));
        comNote[i]->setVisible(modem);
    }
    if (Settings::settings)
        Settings::settings->modemsChanged();
}

SettingsPorts::~SettingsPorts()
{
    for (int i = 0; i < PARALLEL_MAX; i++)
        delete scLpt[i];
    for (int i = 0; i < SERIAL_MAX_UI; i++)
        delete scCom[i];

    delete ui;
}

void
SettingsPorts::updateLptPortTracking(int i)
{
    auto *comboBox = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
    if (comboBox == NULL)
        return;

    const int device = comboBox->currentData().toInt();
    auto *checkBox   = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1));
    const bool occupied = checkBox && checkBox->isChecked() && (device > 0) &&
                    (char_get_device(device) != &lpt_ditto_device);

    Harddrives::busTrackClass->device_track(occupied ? 1 : 0, DEV_LPT, TAPE_BUS_LPT, i);
}

void
SettingsPorts::updateLptPortControls(int i)
{
    auto *checkBox  = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1));
    auto *comboBox  = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
    auto *buttonCfg = findChild<QPushButton *>(QString("pushButtonConfigureLpt%1").arg(i + 1));
    if (!checkBox || !comboBox)
        return;

    /* PC-98: only the first printer port; the native 8251 has no host connection yet. */
    const bool enabled   = checkBox->isChecked();
    const bool available = !machine_has_bus(machineId, MACHINE_PC98) || (i == 0);

    comboBox->setEnabled(available && enabled && !portUsedByNetworkOrMouse(true, i));
    if (buttonCfg)
        buttonCfg->setEnabled(enabled && device_has_config(char_get_device(comboBox->currentData().toInt())));
}

void
SettingsPorts::updateDevicePortControls()
{
    for (int i = 0; i < PARALLEL_MAX; i++)
        updateLptPortControls(i);
    for (int i = 0; i < SERIAL_MAX_UI; i++)
        updateComPortControls(i);
}

void
SettingsPorts::updateSerialBoardControls()
{
    const QVariant data  = ui->comboBoxSerialBoard->currentData();
    const int      board = data.isValid() ? data.toInt() : 0;
    const bool     valid = (board > 0) && (board < serial_board_get_ndev()) &&
                       device_has_config(serial_board_get_device(board));

    ui->pushButtonConfigureSerialBoard->setEnabled(valid);
}

void
SettingsPorts::updateComPortControls(int i)
{
    auto *checkBox  = findChild<QCheckBox *>(QString("checkBoxSerial%1").arg(i + 1));
    auto *comboBox  = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
    auto *buttonCfg = findChild<QPushButton *>(QString("pushButtonConfigureCom%1").arg(i + 1));
    if (!checkBox || !comboBox)
        return;

    const int  board     = ui->comboBoxSerialBoard->currentData().toInt();
    const bool available = serial_board_get_ports(machineId, board) & (1 << i);
    const bool enabled   = requestedComPorts & (1 << i);

    /* Keep the user's choice when switching to a board without this port. */
    const QSignalBlocker blocker(checkBox);
    checkBox->setChecked(available && enabled);
    checkBox->setEnabled(available);
    comboBox->setEnabled(available && enabled && (comboBox->model()->rowCount() > 1)
                         && !portUsedByNetworkOrMouse(false, i));
    if (buttonCfg)
        buttonCfg->setEnabled(available && enabled && device_has_config(char_get_device(comboBox->currentData().toInt())));
    comChanged(i); /* Beige: the note under the port, and the Modems page. */
}

int
SettingsPorts::changed()
{
    int has_changed  = 0;
    int soft_changed = 0;

    has_changed |= serial_board_cfg_changed;
    has_changed |= (serial_board_type != ui->comboBoxSerialBoard->currentData().toInt());
    has_changed |= (jumpered_internal_ecp_dma != ui->comboBoxLptECPDMA->currentData().toInt());

    for (int i = 0; i < PARALLEL_MAX; i++) {
        auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1));
        if (checkBox != NULL)
            has_changed |= (lpt_ports[i].enabled != (checkBox->isChecked() ? 1 : 0));

        int device_changed = lpt_device_cfg_changed[i];
        auto *comboBox = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
        if (comboBox != NULL) {
            int device = comboBox->currentData().toInt();
            device_changed |= (lpt_ports[i].device != device);
            if ((lpt_ports[i].hotunplug >= CHAR_PORT_NOHOTUNPLUG) || !(char_get_device(device)->flags & DEVICE_HOTPLUG_IN))
                has_changed |= device_changed;
            else
                soft_changed |= device_changed;
        } else {
            has_changed |= device_changed;
        }
    }

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        has_changed |= (com_ports[i].enabled != ((requestedComPorts >> i) & 1));

        int device_changed = com_device_cfg_changed[i];
    	auto *comboBox = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
        if (comboBox != NULL) {
            int device = comboBox->currentData().toInt();
            device_changed |= (com_ports[i].device != device);
            if ((com_ports[i].hotunplug >= CHAR_PORT_NOHOTUNPLUG) || !(char_get_device(device)->flags & DEVICE_HOTPLUG_IN))
                has_changed |= device_changed;
            else
                soft_changed |= device_changed;
        } else {
            has_changed |= device_changed;
        }
    }

    /* What is on the USB ports, and the hub: plugged in at the hard reset,
       but for the game controllers, which can come, go and move at any time. */
    int        live_changed = 0;
    const auto pad_or_empty = [](const QString &cfg) { return cfg.isEmpty() || cfg.startsWith("gamepad"); };
    for (int p = 0; p < USBN_PORTS; p++) {
        const QString current(usbn_port_cfg[p]);
        if (usbCfg[p] == current)
            continue;
        if (pad_or_empty(usbCfg[p]) && pad_or_empty(current))
            live_changed = 1;
        else
            has_changed = 1;
    }
    for (int h = 0; h < USBN_HUBS; h++)
        has_changed |= (usbHub(h) != usbn_hub_type[h]);

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) :
                         ((soft_changed ? SETTINGS_CHANGED : 0) | (live_changed ? SETTINGS_LIVE : 0));
}

void
SettingsPorts::restore()
{
}

void
SettingsPorts::save(int soft)
{
    for (int i = 0; i < PARALLEL_MAX; i++) {
        auto *cbox     = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
        auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1));
        if (cbox != NULL)
            lpt_ports[i].device = cbox->currentData().toInt();
        if (checkBox != NULL)
            lpt_ports[i].enabled = checkBox->isChecked() ? 1 : 0;
    }

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        auto *cbox     = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
        if (cbox != NULL)
            com_ports[i].device = cbox->currentData().toInt();
        com_ports[i].enabled = (requestedComPorts >> i) & 1;
    }

    for (int h = 0; h < USBN_HUBS; h++)
        usbn_hub_type[h] = usbHub(h);
    for (int p = 0; p < USBN_PORTS; p++)
        snprintf(usbn_port_cfg[p], sizeof(usbn_port_cfg[p]), "%s", usbCfg[p].toUtf8().constData());
    usbn_layout = 2;   /* assignments by port name from now on */

    if (soft)
        return;

    jumpered_internal_ecp_dma = ui->comboBoxLptECPDMA->currentData().toInt();
    serial_board_type         = ui->comboBoxSerialBoard->currentData().toInt();
}

/* ------------------------------------------------------------------ USB --- */

/* Beige: the USB tab -- the USB controllers the machine will have (the
   motherboard's, a second one on the VIA 686 boards, the card), each with its
   ports, and under a port with a hub the hub's ports; on each, what is
   plugged in: the USB keyboard, the USB mouse, a USB 1.1 or 2.0 hub (on a
   controller's port), or a host device connected from the USB menu. */
void
SettingsPorts::buildUsbTab()
{
    auto *layout = new QVBoxLayout();
    auto *intro  = new QLabel(tr("What is plugged into each USB port when the machine starts. The USB keyboard, mouse and game controllers are chosen on the Input devices page, the USB card on Other peripherals; host devices are connected from the USB menu while the machine runs.")
                              + " " + tr("Game controllers can also be plugged in, moved or removed here while it runs, without a reset."));

    usbTab = new QWidget();
    usbTab->setLayout(layout);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    layout->addStretch(1);
    for (int p = 0; p < USBN_PORTS; p++)
        usbCfg[p] = QString(usbn_port_cfg[p]);
    for (int h = 0; h < USBN_HUBS; h++)
        usbHubType[h] = usbn_hub_type[h];
    ui->tabWidgetPorts->addTab(usbTab, QIcon(":/settings/qt/icons/usb.ico"), tr("USB"));
}

QString
SettingsPorts::usbAssignment(int slot) const
{
    return ((slot >= 0) && (slot < USBN_PORTS)) ? usbCfg[slot] : QString();
}

/* What a port with hub h on it is assigned. */
static QString
usbHubName(int h)
{
    return h ? QString("hub%1").arg(h + 1) : QString("hub");
}

/* The hub on a port, -1 for none. */
static int
usbHubOn(const QString &assigned)
{
    for (int h = 0; h < USBN_HUBS; h++) {
        if (assigned == usbHubName(h))
            return h;
    }
    return -1;
}

/* Hub h's type, when it is on a port the machine has. */
int
SettingsPorts::usbHub(int h) const
{
    int cards[USBN_CARDS];

    for (int i = 0; i < USBN_CARDS; i++)
        cards[i] = Settings::settings ? Settings::settings->currentUsbCard(i) : usbn_card_get(i);
    if (usbHubType[h] <= 0)
        return 0;
    for (int p = 0; p < USBN_HUB_BASE; p++) {
        if ((usbCfg[p] == usbHubName(h)) && UsbManager::portExistsFor(machineId, cards, usbHubType[h], p))
            return usbHubType[h];
    }
    return 0;
}

/* One port's row: its name and what is plugged in. */
void
SettingsPorts::usbRow(QVBoxLayout *layout, int slot, int indent, bool controllerPort)
{
    Settings  *s        = Settings::settings;
    const bool keyboard = s ? s->currentUsbKeyboard() : (keyboard_type == KEYBOARD_TYPE_USB);
    const bool mouse    = s ? s->currentUsbMouse() : false;
    const int  pads     = s ? s->currentUsbGamepads() : 0;
    auto      *row      = new QHBoxLayout();
    auto      *label    = new QLabel(controllerPort ? tr("Port %1:").arg((slot % USBN_ROOT_PORTS) + 1)
                                                    : tr("Hub port %1:").arg(((slot - USBN_HUB_BASE) % USBN_HUB_PORTS) + 1));
    auto      *combo    = new QComboBox();
    QString    cur      = usbCfg[slot];
    unsigned   vid, pid;

    combo->addItem(tr("None"), QString());
    if (keyboard)
        combo->addItem(tr("USB keyboard"), QString("keyboard"));
    if (mouse)
        combo->addItem(tr("USB mouse"), QString("mouse"));
    for (int i = 0; i < pads; i++)
        combo->addItem(tr("USB game controller %1").arg(i + 1), QString("gamepad%1").arg(i + 1));
    if (controllerPort) {
        const int hub  = usbHubOn(cur);
        bool      free = (hub >= 0);

        /* A hub here, while there is one that is on no other port. */
        for (int h = 0; h < USBN_HUBS; h++)
            free |= (usbHub(h) == 0);
        if (free) {
            combo->addItem(tr("USB 1.1 hub (4 ports)"), QString("type1"));
            combo->addItem(tr("USB 2.0 hub (4 ports)"), QString("type2"));
        }
        if (hub >= 0)
            cur = QString("type%1").arg(usbHubType[hub]);
    }
    if (sscanf(usbCfg[slot].toUtf8().constData(), "%x:%x", &vid, &pid) == 2)
        combo->addItem(tr("Host device %1 (from the USB menu)").arg(usbCfg[slot]), usbCfg[slot]);
    const int i = combo->findData(cur);
    combo->setCurrentIndex((i >= 0) ? i : 0);
    if (i < 0)
        usbCfg[slot].clear();   /* not possible here any more (that device is not chosen) */
    combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    label->setMinimumWidth(80);
    row->addSpacing(indent);
    row->addWidget(label);
    row->addWidget(combo, 1);
    layout->addLayout(row);
    connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, combo, slot](int) {
        if (!usbFilling) {
            usbChoiceChanged(slot, combo->currentData().toString());
        }
    });
}

/* The tree as the machine, card, hub, keyboard and mouse are chosen now. */
void
SettingsPorts::refreshUsb()
{
    Settings  *s      = Settings::settings;
    int        cards[USBN_CARDS];
    auto      *layout = qobject_cast<QVBoxLayout *>(usbTab ? usbTab->layout() : nullptr);
    bool       any    = false;

    if (layout == nullptr)
        return;
    for (int i = 0; i < USBN_CARDS; i++)
        cards[i] = s ? s->currentUsbCard(i) : usbn_card_get(i);
    usbFilling = true;
    if (usbTree) {
        usbTree->hide();
        usbTree->deleteLater();
    }
    usbTree    = new QWidget();
    auto *tree = new QVBoxLayout(usbTree);
    tree->setContentsMargins(0, 0, 0, 0);

    for (int r = 0; r < USBN_ROLES; r++) {
        const int n = UsbManager::machinePorts(machineId, cards, r);
        if (n <= 0)
            continue;
        any = true;

        QString title;
        if (r == USBN_ROLE_ONBOARD)
            title = tr("Motherboard");
        else if (r == USBN_ROLE_ONBOARD2)
            title = tr("Motherboard (second USB controller)");
        else if (r == USBN_ROLE_CARD)
            title = QString(usb_card_get_name(cards[0]));
        else
            title = tr("%1 (card %2)").arg(QString(usb_card_get_name(cards[r - USBN_ROLE_CARD]))).arg(r - USBN_ROLE_CARD + 1);
        auto *head = new QLabel(QString("<b>%1</b>").arg(title.toHtmlEscaped()));
        tree->addWidget(head);

        for (int i = 0; i < n; i++) {
            const int slot = r * USBN_ROOT_PORTS + i;
            usbRow(tree, slot, 16, true);
            const int hub = usbHubOn(usbCfg[slot]);
            if ((hub >= 0) && (usbHubType[hub] > 0)) {
                for (int h = 0; h < USBN_HUB_PORTS; h++)
                    usbRow(tree, USBN_HUB_BASE + (hub * USBN_HUB_PORTS) + h, 48, false);
            }
        }
        tree->addSpacing(6);
    }
    if (!any) {
        auto *none = new QLabel(tr("This machine has no USB controller: choose a motherboard with USB, or fit a USB card on Other peripherals > USB."));
        none->setWordWrap(true);
        tree->addWidget(none);
    }
    layout->insertWidget(1, usbTree);
    usbFilling = false;
}

/* One port's choice.  The keyboard, mouse, game controllers and hubs are on one port each, so
   choosing one here takes it off any other; the tree is rebuilt once the
   dropdown is done with its signal. */
void
SettingsPorts::usbChoiceChanged(int slot, const QString &what)
{
    int hub = usbHubOn(usbCfg[slot]);
    if (what.startsWith("type")) {
        /* Another type of the hub that is here, or the first one that is on no port. */
        for (int h = 0; (h < USBN_HUBS) && (hub < 0); h++) {
            if (usbHub(h) == 0)
                hub = h;
        }
        if (hub < 0)
            return;
        usbHubType[hub] = what.mid(4).toInt();
        usbCfg[slot]    = usbHubName(hub);
    } else {
        if (hub >= 0)
            usbHubType[hub] = 0;   /* the hub unplugged: its ports go with it */
        usbCfg[slot] = what;
    }
    const QString one = usbCfg[slot];
    if ((one == "keyboard") || (one == "mouse") || (usbHubOn(one) >= 0) || one.startsWith("gamepad")) {
        for (int p = 0; p < USBN_PORTS; p++) {
            if ((p != slot) && (usbCfg[p] == one))
                usbCfg[p].clear();
        }
    }
    QTimer::singleShot(0, this, [this] {
        if (Settings::settings)
            Settings::settings->usbStateChanged();
        else
            refreshUsb();
    });
}


bool
SettingsPorts::lptEnabled(int port) const
{
    const auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(port + 1));

    return checkBox ? checkBox->isChecked() : (lpt_ports[port].enabled > 0);
}

/* The character devices, for the parallel and serial port lists alike. */
static const QVector<Models::Device> &
charDevices()
{
    return Models::Devices(
        char_get_device,
        [](int c) -> const char * {
            const device_t *dev = char_get_device(c);
            return (dev != nullptr) ? dev->internal_name : nullptr;
        },
        [](int c) -> int {
            const device_t *dev = char_get_device(c);
            return (dev != nullptr) && device_available(dev);
        },
        -1);
}

void
SettingsPorts::onCurrentMachineChanged(int machineId)
{
    this->machineId = machineId;

    auto *lptEcpDmaModel   = ui->comboBoxLptECPDMA->model();
    auto  removeRowsEcpDma = lptEcpDmaModel->rowCount();

    int has_jumpers = !!machine_has_jumpered_ecp_dma(machineId, DMA_ANY);

    int selectedRow           = 0;
    const QVariant currentDma = ui->comboBoxLptECPDMA->currentData();
    const int preferredDma    = currentDma.isValid() ? currentDma.toInt() : jumpered_internal_ecp_dma;

    Models::Batch ecpDmaRows(lptEcpDmaModel);
    for (int i = 0; i < 9; ++i) {
        int j = machine_map_jumpered_ecp_dma(i);

        if ((has_jumpers && ((j == DMA_NONE) || !machine_has_jumpered_ecp_dma(machineId, j))) || (!has_jumpers && (j != DMA_NONE)))
            continue;

        QString name = tr(machine_get_jumpered_ecp_dma_name(i));
        int     row  = ecpDmaRows.add(name, j);

        if (j == preferredDma)
            selectedRow = row - removeRowsEcpDma;
    }

    ecpDmaRows.commit();
    lptEcpDmaModel->removeRows(0, removeRowsEcpDma);
    ui->comboBoxLptECPDMA->setCurrentIndex(selectedRow);
    ui->comboBoxLptECPDMA->setEnabled(has_jumpers && lptEcpDmaModel->rowCount() > 1);

    requestedComPorts = (requestedComPorts & ~comPortsUsingDefaults) |
                        (serial_default_ports(machineId) & comPortsUsingDefaults);
    auto     *serialBoardModel = ui->comboBoxSerialBoard->model();
    const int removeRowsBoard  = serialBoardModel->rowCount();
    const int preferredBoard   = (preferredSerialBoard < 0) ? serial_board_get_default(machineId, requestedComPorts)
                                                           : preferredSerialBoard;
    selectedRow = 0;

    Models::Batch serialBoardRows(serialBoardModel);
    for (const auto &board : Models::Devices(serial_board_get_device, serial_board_get_internal_name, nullptr, 0)) {
        if (!serial_board_is_valid(machineId, board.id))
            continue;

        int row = serialBoardRows.add(board.name, board.id);
        if (board.id == preferredBoard)
            selectedRow = row - removeRowsBoard;
    }
    serialBoardRows.commit();
    serialBoardModel->removeRows(0, removeRowsBoard);
    {
        const QSignalBlocker blocker(ui->comboBoxSerialBoard);
        ui->comboBoxSerialBoard->setCurrentIndex(selectedRow);
    }
    updateSerialBoardControls();

    // LPT Device
#define CBOX_MAX MAX(PARALLEL_MAX, SERIAL_MAX_UI)
    QComboBox          *cbox[CBOX_MAX]         = { 0 };
    QAbstractItemModel *models[CBOX_MAX]       = { 0 };
    int                 removeRows_[CBOX_MAX]  = { 0 };
    int                 selectedRows[CBOX_MAX] = { 0 };
    int                 preferredDevices[CBOX_MAX] = { 0 };

    for (uint8_t i = 0; i < PARALLEL_MAX; ++i) {
        scLpt[i]->removeRows();
        cbox[i]        = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
        const QVariant current = cbox[i]->currentData();
        preferredDevices[i] = current.isValid() ? current.toInt() : lpt_ports[i].device;
        models[i]      = cbox[i]->model();
        removeRows_[i] = models[i]->rowCount();
    }

    const auto &chars = charDevices();

    std::vector<Models::Batch> lptRows(models, models + PARALLEL_MAX);
    for (const auto &device : chars) {
        if ((device.dev->flags & DEVICE_LPT) && device.available && device_is_valid(device.dev, machineId)) {
            for (uint8_t i = 0; i < PARALLEL_MAX; ++i) {
                int row = lptRows[i].add(device.name, device.id);
                scLpt[i]->addDevice(nullptr, device.name);

                if (device.id == preferredDevices[i])
                    selectedRows[i] = row - removeRows_[i];
            }
        }
    }

    for (uint8_t i = 0; i < PARALLEL_MAX; ++i) {
        lptRows[i].commit();
        models[i]->removeRows(0, removeRows_[i]);
        cbox[i]->setEnabled(models[i]->rowCount() > 1);
        cbox[i]->setCurrentIndex(-1);
        cbox[i]->setCurrentIndex(selectedRows[i]);

        updateLptPortControls(i);
        updateLptPortTracking(i);
    }

    // COM Device
    for (uint8_t i = 0; i < SERIAL_MAX_UI; ++i) {
        scCom[i]->removeRows();
        cbox[i]        = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
        const QVariant current = cbox[i]->currentData();
        preferredDevices[i] = current.isValid() ? current.toInt() : com_ports[i].device;
        models[i]      = cbox[i]->model();
        removeRows_[i] = models[i]->rowCount();
        selectedRows[i] = 0;
    }

    std::vector<Models::Batch> comRows(models, models + SERIAL_MAX_UI);
    for (const auto &device : chars) {
        if ((device.dev->flags & DEVICE_COM) && device.available && device_is_valid(device.dev, machineId)) {
            for (uint8_t i = 0; i < SERIAL_MAX_UI; ++i) {
                int row = comRows[i].add(device.name, device.id);
                scCom[i]->addDevice(nullptr, device.name);

                if (device.id == preferredDevices[i])
                    selectedRows[i] = row - removeRows_[i];
            }
        }
    }

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        comRows[i].commit();
        models[i]->removeRows(0, removeRows_[i]);
        cbox[i]->setEnabled(models[i]->rowCount() > 1);
        cbox[i]->setCurrentIndex(-1);
        cbox[i]->setCurrentIndex(selectedRows[i]);

        updateComPortControls(i);
    }

    refreshUsb();   /* the USB ports this machine has */
}

void
SettingsPorts::on_comboBoxSerialBoard_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateSerialBoardControls();
    for (int i = 0; i < SERIAL_MAX_UI; i++)
        updateComPortControls(i);
}

void
SettingsPorts::on_pushButtonConfigureSerialBoard_clicked()
{
    const QVariant data  = ui->comboBoxSerialBoard->currentData();
    const int      board = data.isValid() ? data.toInt() : 0;
    if ((board <= 0) || (board >= serial_board_get_ndev()))
        return;

    const device_t *device = serial_board_get_device(board);
    if (device == NULL)
        return;

    if (DeviceConfig::ConfigureDevice(device)) {
        serial_board_cfg_changed = 1;
        for (int i = 0; i < SERIAL_MAX_UI; i++)
            updateComPortControls(i);
    }
}

void
SettingsPorts::on_comboBoxLpt1_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateLptPortTracking(0);
    updateLptPortControls(0);
}

void
SettingsPorts::on_pushButtonConfigureLpt1_clicked()
{
    int   lptDevice = ui->comboBoxLpt1->currentData().toInt();
    auto *device    = char_get_device(lptDevice);

    lpt_device_cfg_changed[0] = DeviceConfig::ConfigureDevice(device, 1);
}

void
SettingsPorts::on_comboBoxLpt2_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateLptPortTracking(1);
    updateLptPortControls(1);
}

void
SettingsPorts::on_pushButtonConfigureLpt2_clicked()
{
    int   lptDevice = ui->comboBoxLpt2->currentData().toInt();
    auto *device    = char_get_device(lptDevice);

    lpt_device_cfg_changed[1] = DeviceConfig::ConfigureDevice(device, 2);
}

void
SettingsPorts::on_comboBoxLpt3_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateLptPortTracking(2);
    updateLptPortControls(2);
}

void
SettingsPorts::on_pushButtonConfigureLpt3_clicked()
{
    int   lptDevice = ui->comboBoxLpt3->currentData().toInt();
    auto *device    = char_get_device(lptDevice);

    lpt_device_cfg_changed[2] = DeviceConfig::ConfigureDevice(device, 3);
}

void
SettingsPorts::on_comboBoxLpt4_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateLptPortTracking(3);
    updateLptPortControls(3);
}

void
SettingsPorts::on_pushButtonConfigureLpt4_clicked()
{
    int   lptDevice = ui->comboBoxLpt4->currentData().toInt();
    auto *device    = char_get_device(lptDevice);

    lpt_device_cfg_changed[3] = DeviceConfig::ConfigureDevice(device, 4);
}

void
SettingsPorts::on_checkBoxParallel1_stateChanged(int state)
{
    updateLptPortTracking(0);
    updateLptPortControls(0);
}

void
SettingsPorts::on_checkBoxParallel2_stateChanged(int state)
{
    updateLptPortTracking(1);
    updateLptPortControls(1);
}

void
SettingsPorts::on_checkBoxParallel3_stateChanged(int state)
{
    updateLptPortTracking(2);
    updateLptPortControls(2);
}

void
SettingsPorts::on_checkBoxParallel4_stateChanged(int state)
{
    updateLptPortTracking(3);
    updateLptPortControls(3);
}

void
SettingsPorts::on_comboBoxCom1_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateComPortControls(0);
}

void
SettingsPorts::on_pushButtonConfigureCom1_clicked()
{
    int   comDevice = ui->comboBoxCom1->currentData().toInt();
    auto *device    = char_get_device(comDevice);

    /* Beige: a modem is set up in the Modems category. */
    if (com_is_modem(comDevice) && Settings::settings) {
        Settings::settings->showModemsPage(0);
        return;
    }
    com_device_cfg_changed[0] = DeviceConfig::ConfigureDevice(device, 1);
    comChanged(0);
}

void
SettingsPorts::on_comboBoxCom2_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateComPortControls(1);
}

void
SettingsPorts::on_pushButtonConfigureCom2_clicked()
{
    int   comDevice = ui->comboBoxCom2->currentData().toInt();
    auto *device    = char_get_device(comDevice);

    /* Beige: a modem is set up in the Modems category. */
    if (com_is_modem(comDevice) && Settings::settings) {
        Settings::settings->showModemsPage(1);
        return;
    }
    com_device_cfg_changed[1] = DeviceConfig::ConfigureDevice(device, 2);
    comChanged(1);
}

void
SettingsPorts::on_comboBoxCom3_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateComPortControls(2);
}

void
SettingsPorts::on_pushButtonConfigureCom3_clicked()
{
    int   comDevice = ui->comboBoxCom3->currentData().toInt();
    auto *device    = char_get_device(comDevice);

    /* Beige: a modem is set up in the Modems category. */
    if (com_is_modem(comDevice) && Settings::settings) {
        Settings::settings->showModemsPage(2);
        return;
    }
    com_device_cfg_changed[2] = DeviceConfig::ConfigureDevice(device, 3);
    comChanged(2);
}

void
SettingsPorts::on_comboBoxCom4_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateComPortControls(3);
}

void
SettingsPorts::on_pushButtonConfigureCom4_clicked()
{
    int   comDevice = ui->comboBoxCom4->currentData().toInt();
    auto *device    = char_get_device(comDevice);

    /* Beige: a modem is set up in the Modems category. */
    if (com_is_modem(comDevice) && Settings::settings) {
        Settings::settings->showModemsPage(3);
        return;
    }
    com_device_cfg_changed[3] = DeviceConfig::ConfigureDevice(device, 4);
    comChanged(3);
}
