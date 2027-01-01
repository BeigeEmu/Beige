/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Program settings UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 */
#include <cstdint>
#include <cstdio>

#include <QApplication>

#include "qt_defs.hpp"
#include "qt_settings.hpp"
#include "qt_mainwindow.hpp"
#include "ui_qt_mainwindow.h"

extern "C" {
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/keyboard.h>
#include <beige/plat.h>
#include <beige/ui.h>
#include <beige/device.h>
#include <beige/mouse.h>
#include <beige/video.h>
#include <beige/timer.h>
#include <beige/fdd.h>
#include <beige/usb_next.h>
#include <beige/hdd.h>
#include <beige/hdc.h>
#include <beige/sound.h>
#include <beige/scsi.h>
#include <beige/cdrom_interface.h>
#include <beige/pcmcia.h>
#include <beige/scsi_device.h>
#include <beige/hdc_ide.h>
#include <beige/lpt.h>
#include <beige/serial.h>
#include <beige/midi.h>
#include <beige/thread.h>
#include <beige/network.h>
#include <beige/fdc_ext.h>
#include <beige/mem.h>
#include <beige/usb.h>
#include <beige/gameport.h>
}

#include <QStackedWidget>
#include <QStandardItemModel>

#include "qt_settings_completer.hpp"

#include "qt_harddiskdialog.hpp"

#include "qt_settingsmachine.hpp"
#include "qt_settingsdisplay.hpp"
#include "qt_settingsinput.hpp"
#include "qt_settingssound.hpp"
#include "qt_settingsnetwork.hpp"
#include "qt_settingsports.hpp"
#include "qt_settingsstoragecontrollers.hpp"
#include "qt_settingsharddisks.hpp"
#include "qt_settingsfloppycdrom.hpp"
#include "qt_settingsotherremovable.hpp"
#include "qt_settingsotherperipherals.hpp"
#include "qt_usb_manager.hpp"
#include "qt_settingsmodems.hpp"
#include "qt_speedlight.hpp"

#include "qt_preferences.hpp"

#include "qt_harddrive_common.hpp"
#include "qt_models_common.hpp"
#include "qt_settings_bus_tracking.hpp"

#include <QDebug>
#include <QComboBox>
#include <QMessageBox>
#include <QCheckBox>
#include <QScrollArea>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include <dirent.h>
#include <unistd.h>

extern MainWindow *main_window;

static const QVector<PagedDialog::Page> settingsPages = {
    { "Machine",                 "Computer"    },
    { "Display",                 "Computer"    },
    { "Sound",                   "Computer"    },
    { "Input devices",           "Computer"    },
    { "Hard disks",              "Drives"      },
    { "Floppy & CD-ROM drives",  "Drives"      },
    { "Other removable devices", "Drives"      },
    { "Storage controllers",     "Drives"      },
    { "Network",                 "Connections" },
    { "Ports",                   "Connections" },
    { "USB",                     "Connections" },
    { "Modems",                  "Connections" },
    { "Other cards",             "Connections" },
    { "Integration",             "Connections" },
};

/* "ArcaOS 5.0 - Settings": with several machines open, which one's they are */
static QString
settingsTitle()
{
    const QString name = QString::fromUtf8(vm_name);
    return name.isEmpty() ? Settings::tr("Settings") : QString("%1 - %2").arg(name, Settings::tr("Settings"));
}

Settings *Settings::settings = nullptr;

Settings::Settings(QWidget *parent)
    : PagedDialog(settingsTitle(), QSize(720, 472), settingsPages, parent)
{
    Settings::settings = this;

    Harddrives::busTrackClass = new SettingsBusTracking;

    machine            = new SettingsMachine(this);
    display            = nullptr;
    input              = nullptr;
    sound              = nullptr;
    network            = nullptr;
    ports              = nullptr;
    storageControllers = nullptr;
    harddisks          = nullptr;
    floppyCdrom        = nullptr;
    otherRemovable     = nullptr;
    otherPeripherals   = nullptr;

    pageStack()->addWidget(machine);
    for (int i = PAGE_DISPLAY; i < PAGE_COUNT; i++)
        pageStack()->addWidget(new QWidget(this));

    setSearchable(tr("Find a setting"));

    speedLight = new SpeedLight(this);
    setFooterWidget(speedLight);
    connect(machine, &SettingsMachine::speedChanged, this, &Settings::updateSpeedLight);
    updateSpeedLight();

    /* All pages are built before the dialog is shown, so that it opens at a
       size that fits every one of them and does not change it between pages. */
    ensureAllPages();
    showFirstPage();
}

void
Settings::updateSpeedLight()
{
    SpeedLight::Machine m;

    machine->speedQuery(m);
    SettingsDisplay::speedQuery(display, machine->currentMachineId(), m);
    speedLight->setMachine(m);
}

void
Settings::aboutToShowPage(int index)
{
    ensurePage(index);
}

/* A page takes the place of its placeholder in the stack. */
void
Settings::placePage(int index, QWidget *page)
{
    QWidget *placeholder = pageStack()->widget(index);

    pageStack()->insertWidget(index, page);
    pageStack()->removeWidget(placeholder);
    delete placeholder;
    growToFitPages();
}

/* Build the page at a list index if it is not built yet, with the pages it
   depends on: Display before Input (Input asks it about the light pen), and
   Ports before the three drive pages, which are built together: they share
   the bus channel tracking, where Ports marks the parallel ports in use. A
   page built after the machine was changed is brought up to that machine. */
void
Settings::ensurePage(int index)
{
    const int machineId = machine->currentMachineId();

    switch (index) {
        case PAGE_DISPLAY:
        case PAGE_INPUT:
            if (display == nullptr) {
                display = new SettingsDisplay(this);
                placePage(PAGE_DISPLAY, display);
                connect(display, &SettingsDisplay::speedChanged, this, &Settings::updateSpeedLight);
                connect(machine, &SettingsMachine::currentMachineChanged, display,
                        &SettingsDisplay::onCurrentMachineChanged);
            }
            if (input == nullptr) {
                input = new SettingsInput(this);
                placePage(PAGE_INPUT, input);
                connect(machine, &SettingsMachine::currentMachineChanged, input,
                        &SettingsInput::onCurrentMachineChanged);
                if (machineId != ::machine)
                    display->onCurrentMachineChanged(machineId); /* and Input with it */
            }
            break;

        case PAGE_SOUND:
            if (sound == nullptr) {
                sound = new SettingsSound(this);
                placePage(PAGE_SOUND, sound);
                connect(machine, &SettingsMachine::currentMachineChanged, sound,
                        &SettingsSound::onCurrentMachineChanged);
                if (machineId != ::machine)
                    sound->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_NETWORK:
            if (network == nullptr) {
                network = new SettingsNetwork(this);
                placePage(PAGE_NETWORK, network);
                connect(machine, &SettingsMachine::currentMachineChanged, network,
                        &SettingsNetwork::onCurrentMachineChanged);
                if (machineId != ::machine)
                    network->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_PORTS:
            if (ports == nullptr) {
                ports = new SettingsPorts(this);
                placePage(PAGE_PORTS, ports);
                connect(machine, &SettingsMachine::currentMachineChanged, ports,
                        &SettingsPorts::onCurrentMachineChanged);
                if (machineId != ::machine)
                    ports->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_STORAGE:
            if (storageControllers == nullptr) {
                storageControllers = new SettingsStorageControllers(this);
                placePage(PAGE_STORAGE, storageControllers);
                connect(machine, &SettingsMachine::currentMachineChanged, storageControllers,
                        &SettingsStorageControllers::onCurrentMachineChanged);
                if (machineId != ::machine)
                    storageControllers->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_HARDDISKS:
        case PAGE_FLOPPYCDROM:
        case PAGE_REMOVABLE:
            ensurePage(PAGE_PORTS);
            if (harddisks == nullptr) {
                harddisks      = new SettingsHarddisks(this);
                floppyCdrom    = new SettingsFloppyCDROM(this);
                otherRemovable = new SettingsOtherRemovable(this);
                placePage(PAGE_HARDDISKS, harddisks);
                placePage(PAGE_FLOPPYCDROM, floppyCdrom);
                placePage(PAGE_REMOVABLE, otherRemovable);

                connect(machine, &SettingsMachine::currentMachineChanged, floppyCdrom,
                        &SettingsFloppyCDROM::onCurrentMachineChanged);
                connect(floppyCdrom, &SettingsFloppyCDROM::floppyChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(floppyCdrom, &SettingsFloppyCDROM::cdromChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(floppyCdrom, &SettingsFloppyCDROM::cdromChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(floppyCdrom, &SettingsFloppyCDROM::cdromChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);
                connect(floppyCdrom, &SettingsFloppyCDROM::cdromChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);

                if (machineId != ::machine)
                    floppyCdrom->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_USB:
            /* Beige: the cards (Other cards' choice, saved with it) above what
               is on the ports (Ports'). */
            ensurePage(PAGE_PORTS);
            ensurePage(PAGE_OTHER);
            if (usb == nullptr) {
                auto *inner  = new QWidget;
                auto *layout = new QVBoxLayout(inner);
                auto *area   = new QScrollArea;
                layout->addWidget(otherPeripherals->usbPage());
                layout->addWidget(ports->usbPage());
                layout->addStretch(1);
                area->setWidget(inner);
                area->setWidgetResizable(true);
                area->setFrameShape(QFrame::NoFrame);
                usb = area;
                placePage(PAGE_USB, usb);
            }
            break;

        case PAGE_MODEMS:
            /* Beige: the COM ports' modems (Ports' choice) and the
               internal modem (Other peripherals'). */
            ensurePage(PAGE_PORTS);
            ensurePage(PAGE_OTHER);
            if (modems == nullptr) {
                modems = new SettingsModems(otherPeripherals->modemsPage(), this);
                placePage(PAGE_MODEMS, modems);
            }
            break;

        case PAGE_OTHER:
        case PAGE_INTEGRATION:
            if (otherPeripherals == nullptr) {
                otherPeripherals = new SettingsOtherPeripherals(this);
                placePage(PAGE_OTHER, otherPeripherals);
                connect(machine, &SettingsMachine::currentMachineChanged, otherPeripherals,
                        &SettingsOtherPeripherals::onCurrentMachineChanged);
                /* Beige: Input offers the USB keyboard and mouse only with a USB controller. */
                connect(otherPeripherals, &SettingsOtherPeripherals::usbCardChanged, this, [this] {
                    if (input != nullptr)
                        input->onUsbCardChanged();
                    usbStateChanged();
                });
                if (machineId != ::machine)
                    otherPeripherals->onCurrentMachineChanged(machineId);
                /* Beige: the Modems and Integration pages are rows of
                   Other peripherals', saved with it. */
                placePage(PAGE_INTEGRATION, otherPeripherals->integrationPage());
            }
            break;

        default:
            break;
    }
}

void
Settings::ensureAllPages()
{
    for (int i = PAGE_DISPLAY; i < PAGE_COUNT; i++)
        ensurePage(i);
}

Settings::~Settings()
{
    /* The device lists are read again the next time: ROMs may come or go
       in between. */
    Models::ClearDevices();
    delete Harddrives::busTrackClass;
    Harddrives::busTrackClass = nullptr;
    Settings::settings        = nullptr;
}

int
Settings::currentMachine() const
{
    return machine->findChild<QComboBox *>("comboBoxMachine")->currentData().toInt();
}

int
Settings::currentHdc(int i) const
{
    return (storageControllers != nullptr) ? storageControllers->hdcCard(i) : hdc_current[i];
}

int
Settings::currentFdc() const
{
    return (storageControllers != nullptr) ? storageControllers->fdcCard() : fdc_current[0];
}

int
Settings::currentCDInterface() const
{
    return (storageControllers != nullptr) ? storageControllers->cdInterface() : cdrom_interface_current;
}

int
Settings::currentSoundCard(int i) const
{
    return (sound != nullptr) ? sound->soundCard(i) : sound_card_current[i];
}

int
Settings::currentScsiCard(int i) const
{
    return (storageControllers != nullptr) ? storageControllers->scsiCard(i) : scsi_card_current[i];
}

/* Beige: the network card in slot i (the PCnet-SCSI takes a SCSI bus). */
int
Settings::currentMouse() const
{
    return (input != nullptr) ? input->currentMouse() : mouse_type;
}

int
Settings::currentTablet() const
{
    return (input != nullptr) ? input->currentTablet() : tablet_type;
}

void
Settings::portDevicesChanged()
{
    if (ports != nullptr)
        ports->updateDevicePortControls();
}

int
Settings::currentNetCard(int i) const
{
    return (network != nullptr) ? network->netCard(i) : net_cards_conf[i].device_num;
}

bool
Settings::currentLptEnabled(int port) const
{
    return (ports != nullptr) ? ports->lptEnabled(port) : (lpt_ports[port].enabled > 0);
}

/* The PC Card in socket s, 0 with no PCMCIA controller. */
int
Settings::currentPcmciaCard(int s) const
{
    if (otherPeripherals != nullptr)
        return otherPeripherals->pcmciaCard(s);
    return pcmcia_enabled ? pcmcia_card_type[s] : 0;
}

int
Settings::currentUsbCard(int i) const
{
    if (otherPeripherals != nullptr)
        return otherPeripherals->usbCard(i);
    return usbn_card_get(i);
}

void
Settings::currentUsbCards(int *cards) const
{
    for (int i = 0; i < USBN_CARDS; i++)
        cards[i] = currentUsbCard(i);
}

int
Settings::currentUsbHub(int hub) const
{
    if (ports != nullptr)
        return ports->usbHub(hub);
    return usbn_hub_type[hub];
}

bool
Settings::currentUsbKeyboard() const
{
    if (input != nullptr)
        return input->usbKeyboard();
    return keyboard_type == KEYBOARD_TYPE_USB;
}

bool
Settings::currentUsbMouse() const
{
    if (input != nullptr)
        return input->usbMouse();
    return mouse_get_device(mouse_type) == &mouse_usb_device;
}

int
Settings::currentUsbGamepads() const
{
    if (input)
        return input->usbGamepads();
    return joystick_get_usb_device(joystick_type[0]) ? joystick_get_max_joysticks(joystick_type[0]) : 0;
}

bool
Settings::currentUsbPortExists(int slot) const
{
    const int hub = usbn_port_hub(slot);
    int       cards[USBN_CARDS];

    currentUsbCards(cards);
    return UsbManager::portExistsFor(currentMachine(), cards, (hub >= 0) ? currentUsbHub(hub) : 0, slot);
}

QString
Settings::currentUsbAssignment(int slot) const
{
    if (ports != nullptr)
        return ports->usbAssignment(slot);
    return QString(usbn_port_cfg[slot]);
}

int
Settings::currentUsbAssigned(const char *what) const
{
    for (int p = 0; p < USBN_PORTS; p++) {
        if (currentUsbPortExists(p) && (currentUsbAssignment(p) == what))
            return p;
    }
    return -1;
}

void
Settings::showModemsPage(int com)
{
    ensurePage(PAGE_MODEMS);
    showPage(PAGE_MODEMS);
    /* Once the page is up, its Configure for that port. */
    QTimer::singleShot(0, this, [this, com] {
        if (modems != nullptr)
            modems->configureCom(com);
    });
}

void
Settings::modemsChanged()
{
    if (modems != nullptr)
        modems->refresh();
}

void
Settings::usbStateChanged()
{
    if (ports != nullptr)
        ports->refreshUsb();
    if (input != nullptr)
        input->refreshUsbNote();
}

void
Settings::save(int soft)
{
    sound->listMidiDevices();

    machine->save(soft);
    display->save(soft);
    input->save(soft);
    sound->save(soft);
    network->save(soft);
    ports->save(soft);
    storageControllers->save(soft);
    harddisks->save(soft);
    floppyCdrom->save(soft);
    otherRemovable->save(soft);
    otherPeripherals->save(soft);
}

void
Settings::accept()
{
    int changed = 0;

    sound->listMidiDevices();
    /* A controller that cannot have the IDE channels it needs (two cards
       that can only use the legacy ports, say) will not work: ask. */
    ide_owner_t    owners[IDE_BUS_MAX];
    ide_conflict_t conflicts[IDE_CONFLICTS_MAX];
    int            conflictCount = 0;
    const int      owned         = Harddrives::idePlan(owners, conflicts, &conflictCount);

    if (conflictCount > 0) {
        QStringList lines;
        for (int i = 0; i < conflictCount; i++)
            lines.append(Harddrives::conflictText(i, owners, owned, conflicts, conflictCount));

        QMessageBox box(QMessageBox::Icon::Warning, tr("IDE Conflict"),
                        tr("These IDE controllers need channels that another device already has, and will not work:") +
                            QString("\n\n%1\n\n").arg(lines.join("\n")) +
                            tr("Do you want to save the configuration anyway?"),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.setDefaultButton(QMessageBox::No);
        if (box.exec() != QMessageBox::Yes)
            return;
    }

    changed |= machine->changed();
    changed |= display->changed();
    changed |= input->changed();
    changed |= sound->changed();
    changed |= network->changed();
    changed |= ports->changed();
    changed |= storageControllers->changed();
    changed |= harddisks->changed();
    changed |= floppyCdrom->changed();
    changed |= otherRemovable->changed();
    changed |= otherPeripherals->changed();

    if ((changed & SETTINGS_REQUIRE_HARD_RESET) && confirm_save && !settings_only) {
        QMessageBox questionbox(QMessageBox::Icon::Question, EMU_DISPLAY_NAME,
                                tr("Do you want to save the settings?"),
                                QMessageBox::Save | QMessageBox::Cancel, this);
        QCheckBox  *chkbox = new QCheckBox(tr("Don't show this message again"));
        questionbox.setCheckBox(chkbox);
        questionbox.setInformativeText(tr("This will hard reset the emulated machine."));
        chkbox->setChecked(!confirm_save);
        QObject::connect(chkbox, &QCheckBox::CHECK_STATE_CHANGED, [](int state) { confirm_save = (state == Qt::CheckState::Unchecked); });
        questionbox.exec();
        if (questionbox.result() == QMessageBox::Cancel) {
            confirm_save = true;
            return;
        }
        if (!confirm_save)
            config_save_global_setting("Emulator", "confirm_save");
    } else if (changed && !(changed & SETTINGS_REQUIRE_HARD_RESET) && !settings_only) {
        save(1);
        config_changed = 2;
        main_window->emitVmmSignal();
        if (changed & SETTINGS_LIVE)
            gameport_joystick_changed(0);
        if (changed & SETTINGS_CHANGED) {
            lpt_devices_reset();
            serial_devices_reset();
            ui_sb_update_panes(); /* Beige: a modem attached or removed */
            midi_config_changed();

            video_copy = (video_grayscale || invert_display) ? video_transform_copy : memcpy;
        }
        config_save();
        if (changed & SETTINGS_CHANGED) {
            reset_screen_size();
            device_force_redraw();
            video_monitor_for_each([](monitor_t *monitor, void *) { video_force_resize_set_monitor(1, monitor); }, nullptr);
        }

        /* Reject so the main window does nothing. */
        QDialog::reject();
        return;
    } else if (!changed && !settings_only) {
        QDialog::reject();
        return;
    }

    QDialog::accept();
}

static int
plat_path_is_empty(char *path)
{
    int n            = 0;
    DIR *dir         = opendir(path);
    struct dirent *d;

    if (dir == NULL)
        /* Not a directory or doesn't exist. */
        return 1;

    while ((d = readdir(dir)) != NULL) {
        if (++n > 2)
            break;
    }

    closedir(dir);

    return (n <= 2);
}

void
Settings::reject()
{
    machine->restore();
    input->restore();
    if (plat_path_is_empty(usr_path))
        rmdir(usr_path);

    QDialog::reject();
}
