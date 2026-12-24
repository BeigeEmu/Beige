/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the PC Card controller and its sockets.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Box.h>
#include <Button.h>
#include <GridView.h>
#include <LayoutBuilder.h>
#include <Window.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "haiku_deviceconfig.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_settings_storage.hpp"
#include "haiku_settings_pcmcia.hpp"
#include "haiku_slirpforwarding.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/thread.h>
#include <beige/timer.h>
#include <beige/network.h>
#include <beige/pcmcia.h>
}

/* The socket is added to the per-socket codes. */
enum : uint32 {
    MSG_PC_CONTROLLER = 'socc',
    MSG_PC_CTL_CONFIG = 'socC',
    MSG_PC_CARD       = 'soq0',
    MSG_PC_CONFIGURE  = 'soQ0',
    MSG_PC_NET        = 'sov0',
    MSG_PC_FORWARD    = 'soV0',
};

class PcmciaTab;
static PcmciaTab *pcmcia_tab = nullptr;

class PcmciaTab : public SettingsPage {
public:
    /* The card in a socket as selected now, 0 without a controller. */
    int CurrentCard(int s) const { return Controller() ? (int) sock[s].card->Value(0) : 0; }

    PcmciaTab()
        : SettingsPage("PCMCIA")
        , machine_id(machine)
        , controller(new Choice("pc_controller", "PC Card controller:", MSG_PC_CONTROLLER))
        , ctl_configure(new BButton("pc_ctl_cfg", "Configure", new BMessage(MSG_PC_CTL_CONFIG)))
        , hint(settings_hint_view("pc_hint", 2))
    {
        FillControllers(pcmcia_enabled);

        /* Sorted by name, None first (Models::Devices()). */
        std::vector<std::pair<std::string, int>> cards;
        for (int c = 0;; c++) {
            const std::string name = settings_device_name(pcmcia_card_get_device(c), pcmcia_card_get_internal_name(c), 0);
            if (name.empty())
                break;
            cards.emplace_back(name, c);
        }
        if (cards.size() > 1)
            std::sort(cards.begin() + 1, cards.end());

        BGridView *sockets = new BGridView(B_USE_DEFAULT_SPACING, B_USE_DEFAULT_SPACING);
        for (int s = 0; s < PCMCIA_SOCKETS; s++) {
            Socket &k = sock[s];
            char    title[16];

            k.card      = new Choice("pc_card", "Card:", MSG_PC_CARD + s);
            k.configure = new BButton("pc_cfg", "Configure", new BMessage(MSG_PC_CONFIGURE + s));
            k.net       = new Choice("pc_net", "Network:", MSG_PC_NET + s);
            k.host      = new Choice("pc_host", "Interface:", MSG_SETTINGS_IGNORE);
            k.forward   = new BButton("pc_fwd", "Port Forwarding" B_UTF8_ELLIPSIS, new BMessage(MSG_PC_FORWARD + s));

            for (const auto &card : cards)
                k.card->Add(card.first.c_str(), card.second);
            k.card->Select(pcmcia_card_type[s]);

            k.net->Add("Null Driver", NET_TYPE_NONE);
            k.net->Add("SLiRP", NET_TYPE_SLIRP);
            if (network_ndev > 1)
                k.net->Add("PCap", NET_TYPE_PCAP);
            k.net->Select(k.net->Has(pcmcia_net_type[s]) ? pcmcia_net_type[s] : NET_TYPE_SLIRP);

            int selected = 0;
            for (int c = 0; c < network_ndev; c++) {
                k.host->Add(network_devs[c].description, c);
                if (!strcmp(network_devs[c].device, pcmcia_net_host[s]))
                    selected = c;
            }
            k.host->Select(selected);

            BGridView *inside = new BGridView(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
            BLayoutBuilder::Grid<>(inside)
                .SetInsets(B_USE_DEFAULT_SPACING)
                .AddMenuField(k.card->field, 0, 0)
                .Add(k.configure, 2, 0)
                .AddMenuField(k.net->field, 0, 1)
                .Add(k.forward, 2, 1)
                .AddMenuField(k.host->field, 0, 2, B_ALIGN_HORIZONTAL_UNSET, 1, 2)
                .SetColumnWeight(1, 1.0f);
            snprintf(title, sizeof(title), "Socket %c", 'A' + s);
            k.box = new BBox("pc_socket");
            k.box->SetLabel(title);
            k.box->AddChild(inside);
            sockets->GridLayout()->AddView(k.box, 0, s);
        }

        BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_SMALL_SPACING)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddMenuField(controller->field, 0, 0)
                .Add(ctl_configure, 2, 0)
                .SetColumnWeight(1, 1.0f)
            .End()
            .Add(hint)
            .Add(sockets)
            .AddGlue();
        Update();
    }

    ~PcmciaTab() override
    {
        pcmcia_tab = nullptr;
        delete controller;
        for (Socket &k : sock) {
            delete k.card;
            delete k.net;
            delete k.host;
        }
    }

    void MachineChanged(int m) override
    {
        /* Another machine with a controller of its own: that one, as
           internal video is chosen for a machine that has it. */
        const bool changed = (machine_id != m);
        const int  type    = controller->Value(PCMCIA_CONTROLLER_NONE);

        machine_id = m;
        FillControllers((changed && machine_get_pcmcia_device(m)) ? PCMCIA_CONTROLLER_INTERNAL : type);
        Update();
    }

    bool Handle(BMessage *message) override
    {
        const uint32 what = message->what;

        if (what == MSG_PC_CONTROLLER) {
            ctl_cfg_changed = false;
            Update();
            return true;
        }
        if (what == MSG_PC_CTL_CONFIG) {
            ctl_cfg_changed |= haiku_device_configure(Window(), ControllerDevice(), 0);
            return true;
        }
        for (int s = 0; s < PCMCIA_SOCKETS; s++) {
            Socket &k = sock[s];
            if (what == MSG_PC_CARD + s) {
                k.cfg_changed = false;
                UpdateSocket(s);
                return true;
            }
            if (what == MSG_PC_NET + s) {
                UpdateSocket(s);
                return true;
            }
            if (what == MSG_PC_CONFIGURE + s) {
                k.cfg_changed |= haiku_device_configure(Window(), pcmcia_card_get_device(k.card->Value(0)), s + 1);
                return true;
            }
            if (what == MSG_PC_FORWARD + s) {
                std::vector<SlirpRule> rules = k.fwd_changed ? k.fwd : haiku_slirp_rules_read(NET_CARD_MAX + s);
                if (haiku_slirp_rules_edit(Window(), NET_CARD_MAX + s, rules)) {
                    k.fwd         = rules;
                    k.fwd_changed = !(rules == haiku_slirp_rules_read(NET_CARD_MAX + s));
                }
                return true;
            }
        }
        return false;
    }

    bool Changed() override
    {
        const int type = Controller();

        if ((type != pcmcia_enabled) || ctl_cfg_changed)
            return true;
        for (int s = 0; s < pcmcia_controller_sockets(type); s++) {
            if ((sock[s].card->Value(0) != pcmcia_card_type[s]) || CardSettingsChanged(s))
                return true;
        }
        return false;
    }

    /* PC Cards are hot-pluggable; the controller is not. */
    bool NeedsReset() override { return Changed() && ((Controller() != pcmcia_enabled) || ctl_cfg_changed || !pcmcia_slots_active()); }

    void Save() override
    {
        const bool soft = settings_saving_soft();
        int        type[PCMCIA_SOCKETS];
        bool       again[PCMCIA_SOCKETS];

        for (int s = 0; s < PCMCIA_SOCKETS; s++) {
            type[s]  = SocketCard(s); /* a socket the controller lacks holds nothing */
            again[s] = (type[s] == pcmcia_card_type[s]) && (type[s] > 0) && CardSettingsChanged(s);
        }

        /* Before the requests below attach a card whose SLiRP reads them. */
        for (int s = 0; s < PCMCIA_SOCKETS; s++) {
            if (sock[s].fwd_changed)
                haiku_slirp_rules_write(NET_CARD_MAX + s, sock[s].fwd);
            sock[s].fwd_changed = false;
        }

        pcmcia_enabled  = Controller();
        ctl_cfg_changed = false;
        for (int s = 0; s < PCMCIA_SOCKETS; s++) {
            if (soft && (type[s] != pcmcia_card_type[s]))
                pcmcia_request_card(s, type[s]);
            pcmcia_card_type[s] = type[s];
            pcmcia_net_type[s]  = sock[s].net->Value(NET_TYPE_SLIRP);
            const int host      = HostIndex(s);
            if ((pcmcia_net_type[s] == NET_TYPE_PCAP) && (host >= 0))
                snprintf(pcmcia_net_host[s], sizeof(pcmcia_net_host[s]), "%s", network_devs[host].device);
            /* After the link settings, which the card reads going back in. */
            if (soft && again[s])
                pcmcia_request_reinsert(s);
        }
    }

private:
    struct Socket {
        BBox                  *box;
        Choice                *card;
        BButton               *configure;
        Choice                *net;
        Choice                *host;
        BButton               *forward;
        std::vector<SlirpRule> fwd;
        bool                   fwd_changed = false;
        bool                   cfg_changed = false;
    };

    bool HasIsa() const { return machine_has_bus(machine_id, MACHINE_BUS_ISA | MACHINE_BUS_SIDECAR) > 0; }
    bool HasPci() const { return machine_has_bus(machine_id, MACHINE_BUS_PCI) > 0; }

    /* The controllers, with "Internal device (its name)" right after None
       and only on a machine with its own; then the one to select, None when
       it is gone. */
    void FillControllers(int select)
    {
        const device_t *own = machine_get_pcmcia_device(machine_id);

        controller->Clear();
        controller->Add("None", PCMCIA_CONTROLLER_NONE);
        if (own != nullptr) {
            const std::string name = "Internal device (" + settings_device_name(own, own->internal_name, 0) + ")";
            controller->Add(name.c_str(), PCMCIA_CONTROLLER_INTERNAL);
        }
        for (int c = PCMCIA_CONTROLLER_NONE + 1; c < pcmcia_controller_count(); c++)
            if (c != PCMCIA_CONTROLLER_INTERNAL)
                controller->Add(pcmcia_controller_get_name(c), c);
        controller->Select(select);
    }

    /* The device the chosen controller is: for the internal one, the machine's. */
    const device_t *ControllerDevice() const
    {
        const int type = Controller();
        return (type == PCMCIA_CONTROLLER_INTERNAL) ? machine_get_pcmcia_device(machine_id) : pcmcia_controller_get_device(type);
    }

    /* Whether this machine has a slot for that controller. */
    bool Fits(int type) const
    {
        if (type == PCMCIA_CONTROLLER_NONE)
            return true;
        if (type == PCMCIA_CONTROLLER_INTERNAL)
            return machine_get_pcmcia_device(machine_id) != nullptr;
        return pcmcia_controller_is_pci(type) ? HasPci() : HasIsa();
    }

    int Controller() const
    {
        const int type = controller->Value(PCMCIA_CONTROLLER_NONE);
        return Fits(type) ? type : PCMCIA_CONTROLLER_NONE;
    }

    int SocketCard(int s) const { return (s < pcmcia_controller_sockets(Controller())) ? sock[s].card->Value(0) : 0; }

    int HostIndex(int s) const
    {
        const int host = sock[s].host->Value(-1);
        return ((host >= 0) && (host < network_ndev)) ? host : -1;
    }

    bool CardSettingsChanged(int s) const
    {
        const Socket &k       = sock[s];
        bool          changed = k.cfg_changed;

        if (pcmcia_card_is_network(k.card->Value(0))) {
            const int type = k.net->Value(NET_TYPE_SLIRP);
            const int host = HostIndex(s);
            changed |= (type != pcmcia_net_type[s]) || k.fwd_changed;
            if ((type == NET_TYPE_PCAP) && (host >= 0))
                changed |= strcmp(network_devs[host].device, pcmcia_net_host[s]) != 0;
        }
        return changed;
    }

    void Update()
    {
        const int   type = controller->Value(PCMCIA_CONTROLLER_NONE);
        const char *text = "";

        for (int c = 0; c < pcmcia_controller_count(); c++)
            controller->SetItemEnabled(c, Fits(c));
        const bool own = machine_get_pcmcia_device(machine_id) != nullptr;
        controller->SetEnabled(HasIsa() || HasPci() || own);
        ctl_configure->SetEnabled((ControllerDevice() != nullptr) && device_has_config(ControllerDevice()));
        if (!HasIsa() && !HasPci() && !own)
            text = "The PC Card controllers are ISA and PCI cards, and this machine has neither slot. "
                   "Choose a machine with ISA or PCI slots on the Machine page to fit one.";
        else if (!Fits(type))
            text = pcmcia_controller_is_pci(type)
                ? "This PC Card controller is a PCI card, and this machine has no PCI slot. Choose another controller, "
                  "or another machine on the Machine page."
                : "This PC Card controller is an ISA card, and this machine has no ISA slot. Choose another controller, "
                  "or another machine on the Machine page.";
        else if (type == PCMCIA_CONTROLLER_NONE)
            text = "The sockets are unavailable while no controller is fitted. Choose one above to fit it.";
        hint->SetText(text);

        /* Without a controller, the two sockets every one has, greyed out. */
        const int n = pcmcia_controller_sockets(Controller());
        for (int s = 0; s < PCMCIA_SOCKETS; s++) {
            settings_set_visible(sock[s].box, s < std::max(n, 2));
            UpdateSocket(s);
        }
    }

    void UpdateSocket(int s)
    {
        Socket    &k    = sock[s];
        const bool on   = s < pcmcia_controller_sockets(Controller());
        const int  card = k.card->Value(0);
        const bool net  = pcmcia_card_is_network(card);
        const int  type = k.net->Value(NET_TYPE_SLIRP);

        k.card->SetEnabled(on);
        k.configure->SetEnabled(on && (card != 0) && pcmcia_card_has_config(card));
        k.net->SetEnabled(on);
        k.host->SetEnabled(on);
        k.forward->SetEnabled(on);
        settings_set_visible(k.net->field, net);
        settings_set_visible(k.forward, net && (type == NET_TYPE_SLIRP));
        settings_set_visible(k.host->field, net && (type == NET_TYPE_PCAP));
    }

    int        machine_id;
    Choice    *controller;
    BButton   *ctl_configure;
    BTextView *hint;
    bool       ctl_cfg_changed = false;
    Socket     sock[PCMCIA_SOCKETS];
};

SettingsPage *
create_pcmcia_tab()
{
    pcmcia_tab = new PcmciaTab();
    return pcmcia_tab;
}

int
settings_current_pcmcia_card(int s)
{
    if ((s < 0) || (s >= PCMCIA_SOCKETS))
        return 0;
    if (pcmcia_tab != nullptr)
        return pcmcia_tab->CurrentCard(s);
    return pcmcia_enabled ? pcmcia_card_type[s] : 0;
}
