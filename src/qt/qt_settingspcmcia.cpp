/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The PCMCIA settings page: the PC Card controller, and the card
 *             in each of its sockets with that card's settings -- the card's
 *             own (Configure), and for a network card its link, as on the
 *             Network page.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/thread.h>
#include <beige/timer.h>
#include <beige/network.h>
#include <beige/pcmcia.h>
}

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include "qt_settingspcmcia.hpp"
#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"
#include "qt_util.hpp"
#include "qt_defs.hpp"

static bool
hasIsaBus(int machineId)
{
    return machine_has_bus(machineId, MACHINE_BUS_ISA | MACHINE_BUS_SIDECAR) > 0;
}

static bool
hasPciBus(int machineId)
{
    return machine_has_bus(machineId, MACHINE_BUS_PCI) > 0;
}

SettingsPcmcia::SettingsPcmcia(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);

    /* Beige: the controller, a card of its own: the CL-PD6722 on ISA, or the
       Intel 82092AA or the CL-PD6729 on PCI. */
    auto *ctlRow = new QHBoxLayout;
    enable       = new QComboBox;
    configure    = new QPushButton(tr("Configure"));
    for (int c = 0; c < pcmcia_controller_count(); c++)
        if (c != PCMCIA_CONTROLLER_INTERNAL)   /* updateInternalItem() */
            enable->addItem((c == PCMCIA_CONTROLLER_NONE) ? tr("None") : tr(pcmcia_controller_get_name(c)), c);
    updateInternalItem(::machine);
    enable->setCurrentIndex(qMax(0, enable->findData(pcmcia_enabled)));
    enable->setToolTip(tr("An Intel 82365SL-compatible PC Card (PCMCIA) controller, as found in laptops and on "
                          "PC Card adapter cards:\n"
                          "the Cirrus Logic CL-PD6722, an ISA card at ports 3E0h-3E1h with two sockets, or\n"
                          "the Intel 82092AA, a PCI card with two or four sockets, or\n"
                          "the Cirrus Logic CL-PD6729, a PCI card with two sockets, or\n"
                          "the Vadem VG-469, an ISA card at ports 3E0h-3E1h or 3E2h-3E3h with two sockets.\n"
                          "DOS card and socket services, Windows 95/98 and Linux (i82365, i82092) find them."));
    ctlRow->addWidget(new QLabel(tr("PC Card controller:")));
    ctlRow->addWidget(enable, 1);
    ctlRow->addWidget(configure);
    layout->addLayout(ctlRow);

    hint = new QLabel;
    hint->setWordWrap(true);
    layout->addWidget(hint);

    /* One label width for both sockets, so their boxes line up whichever
       rows each shows. */
    const QStringList labels = { tr("Card:"), tr("Network:"), tr("Interface:") };
    int               labelWidth = 0;
    for (const auto &l : labels)
        labelWidth = qMax(labelWidth, QLabel(l).sizeHint().width());
    auto label = [labelWidth](const QString &text) {
        auto *l = new QLabel(text);
        l->setFixedWidth(labelWidth);
        return l;
    };

    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        Socket &k = sock[s];

        k.group     = new QGroupBox(tr("Socket %1").arg(QChar('A' + s)));
        auto *form  = new QFormLayout(k.group);
        util::setupFormLayout(form);
        auto *row   = new QHBoxLayout;
        k.card      = new QComboBox;
        k.configure = new QPushButton(tr("Configure"));
        k.card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        row->addWidget(k.card);
        row->addWidget(k.configure);
        form->addRow(label(labels[0]), row);

        /* Sorted by name, None first (Models::Devices()). */
        for (const auto &card : Models::Devices(pcmcia_card_get_device, pcmcia_card_get_internal_name, nullptr, 0))
            k.card->addItem(card.name, card.id);
        k.card->setCurrentIndex(k.card->findData(pcmcia_card_type[s]));

        k.netLabel = label(labels[1]);
        k.netType  = new QComboBox;
        k.netType->addItem(tr("Null Driver"), NET_TYPE_NONE);
        k.netType->addItem("SLiRP", NET_TYPE_SLIRP);
        if (network_ndev > 1)
            k.netType->addItem("PCap", NET_TYPE_PCAP);
        int ti = k.netType->findData(pcmcia_net_type[s]);
        k.netType->setCurrentIndex((ti >= 0) ? ti : k.netType->findData(NET_TYPE_SLIRP));
        form->addRow(k.netLabel, k.netType);

        k.hostLabel = label(labels[2]);
        k.host      = new QComboBox;
        for (int c = 0; c < network_ndev; c++) {
            k.host->addItem(tr(network_devs[c].description), c);
            if (!strcmp(network_devs[c].device, pcmcia_net_host[s]))
                k.host->setCurrentIndex(k.host->count() - 1);
        }
        form->addRow(k.hostLabel, k.host);
        k.slirpFwd = new QPushButton(tr("Port Forwarding…"));
        form->addRow(QString(), k.slirpFwd);

        layout->addWidget(k.group);

        connect(k.card, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, s](int) {
            sock[s].cfgChanged = 0;
            updateSocket(s);
        });
        connect(k.netType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, s](int) { updateSocket(s); });
        connect(k.configure, &QPushButton::clicked, this, [this, s]() {
            sock[s].cfgChanged |= DeviceConfig::ConfigureDevice(pcmcia_card_get_device(sock[s].card->currentData().toInt()), s + 1);
        });
        connect(k.slirpFwd, &QPushButton::clicked, this, [this, s]() {
            /* The PC Card sockets follow the four adapters of the
               Network settings in the forwarding rule numbering. */
            SlirpForwardingDialog dlg(NET_CARD_MAX + s, this);
            if (dlg.exec() == QDialog::Accepted) {
                fwdNew[s]     = dlg.rules();
                fwdChanged[s] = dlg.changed();
            }
        });
    }
    layout->addStretch();

    connect(enable, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        ctlCfgChanged = 0;
        updateState();
    });
    connect(configure, &QPushButton::clicked, this, [this]() {
        ctlCfgChanged |= DeviceConfig::ConfigureDevice(controllerDevice());
    });
    onCurrentMachineChanged(::machine);
}

void
SettingsPcmcia::onCurrentMachineChanged(int machineId)
{
    /* Another machine with a controller of its own: that one, as internal
       video is chosen for a machine that has it. The first call (the dialog
       opening) keeps the setting as it is. */
    const bool changedMachine = (this->machineId >= 0) && (this->machineId != machineId);

    this->machineId = machineId;
    updateInternalItem(machineId);
    if (changedMachine && machine_get_pcmcia_device(machineId))
        enable->setCurrentIndex(enable->findData(PCMCIA_CONTROLLER_INTERNAL));
    updateState();
}

/* "Internal device (the controller's name)" right after None, as for
   internal video, and only on a machine with its own controller. */
void
SettingsPcmcia::updateInternalItem(int m)
{
    const device_t *dev = (m >= 0) ? machine_get_pcmcia_device(m) : nullptr;
    int             row = enable->findData(PCMCIA_CONTROLLER_INTERNAL);

    if (dev == nullptr) {
        if (row >= 0) {
            if (enable->currentIndex() == row)
                enable->setCurrentIndex(enable->findData(PCMCIA_CONTROLLER_NONE));
            enable->removeItem(row);
        }
        return;
    }

    const QString name = tr("Internal device") + QStringLiteral(" (%1)").arg(DeviceConfig::DeviceName(dev, dev->internal_name, 0));
    if (row >= 0)
        enable->setItemText(row, name);
    else
        enable->insertItem(1, name, PCMCIA_CONTROLLER_INTERNAL);
}

/* The device the chosen controller is: for the internal one, the machine's. */
const device_t *
SettingsPcmcia::controllerDevice() const
{
    const int type = controller();

    return (type == PCMCIA_CONTROLLER_INTERNAL) ? machine_get_pcmcia_device(machineId) : pcmcia_controller_get_device(type);
}

/* Whether this machine has a slot for that controller. */
bool
SettingsPcmcia::fits(int type) const
{
    if (type == PCMCIA_CONTROLLER_NONE)
        return true;
    if (type == PCMCIA_CONTROLLER_INTERNAL)
        return machine_get_pcmcia_device(machineId) != nullptr;
    return pcmcia_controller_is_pci(type) ? hasPciBus(machineId) : hasIsaBus(machineId);
}

int
SettingsPcmcia::controller() const
{
    const int type = enable->currentData().toInt();

    return fits(type) ? type : PCMCIA_CONTROLLER_NONE;
}

/* Greyed out: say why, and what to do about it. */
void
SettingsPcmcia::updateState()
{
    const int  type  = enable->currentData().toInt();
    const bool isa   = hasIsaBus(machineId);
    const bool pci   = hasPciBus(machineId);
    const int  n     = pcmcia_controller_sockets(controller());
    auto      *model = qobject_cast<QStandardItemModel *>(enable->model());
    QString    why;
    QString    fix;

    /* Only the controllers this machine has a slot for can be chosen. */
    for (int c = 1; model && (c < enable->count()); c++)
        model->item(c)->setEnabled(fits(enable->itemData(c).toInt()));
    const bool own = machine_get_pcmcia_device(machineId) != nullptr;
    enable->setEnabled(isa || pci || own);
    configure->setEnabled(controllerDevice() && device_has_config(controllerDevice()));
    if (!isa && !pci && !own) {
        why = tr("The PC Card controllers are ISA and PCI cards, and this machine has neither slot.");
        fix = tr("Choose a machine with ISA or PCI slots on the Machine page to fit one.");
    } else if (!fits(type)) {
        why = pcmcia_controller_is_pci(type) ? tr("This PC Card controller is a PCI card, and this machine has no PCI slot.")
                                             : tr("This PC Card controller is an ISA card, and this machine has no ISA slot.");
        fix = tr("Choose another controller above, or another machine on the Machine page.");
    } else if (type == PCMCIA_CONTROLLER_NONE) {
        why = tr("The sockets are unavailable while no controller is fitted.");
        fix = tr("Choose one above to fit it.");
    }
    hint->setVisible(!why.isEmpty());
    hint->setText(QString("<small>&#9432; %1 %2</small>").arg(why.toHtmlEscaped(), fix.toHtmlEscaped()));

    /* The controller's sockets; without one, the two every controller has,
       greyed out. */
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        sock[s].group->setVisible(s < qMax(n, 2));
        sock[s].group->setEnabled(s < n);
        updateSocket(s);
    }
}

void
SettingsPcmcia::updateSocket(int s)
{
    Socket    &k   = sock[s];
    const int  c   = k.card->currentData().toInt();
    const bool net = pcmcia_card_is_network(c);
    const bool cap = net && (k.netType->currentData().toInt() == NET_TYPE_PCAP);
    const bool slirp = net && (k.netType->currentData().toInt() == NET_TYPE_SLIRP);

    k.configure->setEnabled(pcmcia_card_has_config(c));
    k.configure->setToolTip((c == 0) ? tr("Configure is unavailable because the socket is empty.\nSelect a card first.")
                                     : (pcmcia_card_has_config(c) ? tr("Configure the %1.").arg(k.card->currentText())
                                                                  : tr("This card has no settings to configure.")));
    k.netLabel->setVisible(net);
    k.netType->setVisible(net);
    k.hostLabel->setVisible(cap);
    k.host->setVisible(cap);
    k.slirpFwd->setVisible(slirp);
}

int
SettingsPcmcia::hostIndex(int s) const
{
    return sock[s].host->currentData().isValid() ? sock[s].host->currentData().toInt() : -1;
}

/* The card in socket s is the same one but its settings (its own, or a
   network card's link) are not. */
bool
SettingsPcmcia::cardSettingsChanged(int s) const
{
    const int c       = sock[s].card->currentData().toInt();
    bool      changed = sock[s].cfgChanged;

    if (pcmcia_card_is_network(c)) {
        const int t = sock[s].netType->currentData().toInt();
        changed |= (t != pcmcia_net_type[s]);
        changed |= fwdChanged[s];
        if ((t == NET_TYPE_PCAP) && (hostIndex(s) >= 0))
            changed |= strcmp(network_devs[hostIndex(s)].device, pcmcia_net_host[s]) != 0;
    }
    return changed;
}

/* Beige: PC Cards are hot-pluggable, so with the controller fitted
   before and after, a card put in, taken out, swapped or reconfigured is a
   soft change: save() hands it to the sockets as the PC Card icon does.
   Fitting, removing, changing or reconfiguring the controller (an ISA or
   PCI card) takes a hard reset. */
int
SettingsPcmcia::changed()
{
    const int type = controller();

    if ((type != pcmcia_enabled) || ctlCfgChanged)
        return SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET;
    if (type == PCMCIA_CONTROLLER_NONE)
        return 0;

    bool changed = false;
    for (int s = 0; s < pcmcia_controller_sockets(type); s++)
        changed |= (sock[s].card->currentData().toInt() != pcmcia_card_type[s]) || cardSettingsChanged(s);
    if (!changed)
        return 0;

    /* The sockets are not running (the controller was fitted only in the
       saved settings so far): the next hard reset makes the cards anyway. */
    return pcmcia_slots_active() ? SETTINGS_CHANGED : (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET);
}

int
SettingsPcmcia::socketCard(int s) const
{
    return (s < pcmcia_controller_sockets(controller())) ? sock[s].card->currentData().toInt() : 0;
}

void
SettingsPcmcia::save(int soft)
{
    /* A soft change: what each socket gets, worked out before the settings
       below take the new values. */
    int  type[PCMCIA_SOCKETS];
    bool again[PCMCIA_SOCKETS];
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        type[s]  = socketCard(s);   /* a socket the controller lacks holds nothing */
        again[s] = (type[s] == pcmcia_card_type[s]) && (type[s] > 0) && cardSettingsChanged(s);
    }

    /* Write the port forwarding rules the dialog accepted, before the
       requests below (re-)attach a card whose SLiRP reads them. */
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        if (fwdChanged[s])
            SlirpForwardingDialog::writeRules(NET_CARD_MAX + s, fwdNew[s]);
        fwdChanged[s] = false;
    }

    pcmcia_enabled = controller();
    ctlCfgChanged  = 0;
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        if (soft && (type[s] != pcmcia_card_type[s]))
            pcmcia_request_card(s, type[s]);
        pcmcia_card_type[s] = type[s];
        pcmcia_net_type[s]  = sock[s].netType->currentData().toInt();
        if ((pcmcia_net_type[s] == NET_TYPE_PCAP) && (hostIndex(s) >= 0))
            snprintf(pcmcia_net_host[s], sizeof(pcmcia_net_host[s]), "%s", network_devs[hostIndex(s)].device);
        /* After the link settings, which the card reads when it goes back in. */
        if (soft && again[s])
            pcmcia_request_reinsert(s);
    }
}
