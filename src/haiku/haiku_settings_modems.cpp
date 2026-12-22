/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Modems and Integration pages of the Settings
 *          window, like the Qt SettingsModems (qt_settingsmodems.cpp) and
 *          SettingsOtherPeripherals::integrationPage().
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Box.h>
#include <Button.h>
#include <CheckBox.h>
#include <GridView.h>
#include <GroupView.h>
#include <LayoutBuilder.h>
#include <MessageRunner.h>
#include <Messenger.h>
#include <Window.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "haiku_deviceconfig.hpp"
#include "haiku_settings_common.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/fifo8.h>
#include <beige/machine.h>
#include <beige/serial.h>
#include <beige/char.h>
#include <beige/char_modem.h>
#include <beige/modem_card.h>
#include <beige/guest_tools.h>
}

enum : uint32 {
    MSG_MO_COM      = 'slc0', /* the COM port is added */
    MSG_MO_COM_CFG  = 'slC0',
    MSG_MO_CARD     = 'slcd',
    MSG_MO_CARD_CFG = 'slcf',
    MSG_MO_LIVE     = 'sllv',
    MSG_IN_ENABLE   = 'sgen',
    MSG_IN_CFG      = 'sgcf',
};

bool
settings_is_modem(int chardev)
{
    const device_t *dev = char_get_device(chardev);

    return (dev != nullptr) && (dev->internal_name != nullptr) && !strncmp(dev->internal_name, "modem_", 6);
}

/* SettingsModems::summary(). */
std::string
settings_modem_summary(int chardev, int inst)
{
    const device_t *dev = char_get_device(chardev);
    char            text[256];
    std::string     out;

    device_context_inst(dev, inst);
    const char *num  = device_get_config_string("phone_number");
    const char *exch = device_get_config_string("exchange");
    const char *host = device_get_config_string("host");
    const int   rate = device_get_config_int("connect_rate");

    switch (device_get_config_int("line")) {
        case CHAR_MODEM_LINE_TCP:
            if ((host != nullptr) && host[0]) {
                snprintf(text, sizeof(text), "Line: dials out to %s:%i", host, device_get_config_int("host_port"));
                out = text;
            } else
                out = "Line: dials out to the TCP/IP host the guest dials as its number";
            break;
        case CHAR_MODEM_LINE_PHONE:
            snprintf(text, sizeof(text), "Line: telephone network (Beige ISP) at %s, ",
                     ((exch != nullptr) && exch[0]) ? exch : CHAR_MODEM_EXCHANGE);
            out = text;
            out += ((num != nullptr) && num[0]) ? (std::string("number ") + num) : std::string("the exchange gives the number");
            break;
        default:
            out = "Line: not connected";
            break;
    }
    if (rate > 0) {
        snprintf(text, sizeof(text), ", reports %i bps", rate);
        out += text;
    }
    out += device_get_config_int("speaker") ? ", speaker on" : ", speaker off";
    device_context_restore();
    return out;
}

/* --- Modems ------------------------------------------------------------- */

class ModemsPage : public SettingsPage {
public:
    ModemsPage()
        : SettingsPage("Modems")
        , machine_id(machine)
        , card(new Choice("modem_card", "Internal modem:", MSG_MO_CARD))
        , card_button(new BButton("modem_card_cfg", "Configure", new BMessage(MSG_MO_CARD_CFG)))
        , live(settings_hint_view("modem_live", 5))
        , runner(nullptr)
        , card_cfg_changed(false)
    {
        BGridView *ports = new BGridView(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        ports->GridLayout()->SetInsets(B_USE_DEFAULT_SPACING);
        BLayoutBuilder::Grid<> grid(ports);
        for (int i = 0; i < SETTINGS_COM_PORTS; i++) {
            char label[16];
            snprintf(label, sizeof(label), "COM%i:", i + 1);
            com[i]        = new Choice("modem_com", label, MSG_MO_COM + i);
            com_button[i] = new BButton("modem_com_cfg", "Configure", new BMessage(MSG_MO_COM_CFG + i));
            grid.AddMenuField(com[i]->field, 0, i).Add(com_button[i], 2, i);
        }
        ports->GridLayout()->SetColumnWeight(1, 1.0f);

        BGridView *internal = new BGridView(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<>(internal)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddMenuField(card->field, 0, 0)
            .Add(card_button, 2, 0)
            .SetColumnWeight(1, 1.0f);

        BGroupView *now = new BGroupView(B_VERTICAL);
        BLayoutBuilder::Group<>(now).SetInsets(B_USE_DEFAULT_SPACING).Add(live);

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(Box("Modems on COM ports (external modems)", ports))
            .Add(Box("Internal modem (ISA card)", internal))
            .Add(Box("Now", now))
            .AddGlue();
    }

    ~ModemsPage() override
    {
        delete runner;
        delete card;
        for (Choice *c : com)
            delete c;
    }

    void MachineChanged(int m) override
    {
        const int cur = card->Count() ? card->Value(modem_card_type) : modem_card_type;

        machine_id = m;
        card->Clear();
        for (int i = 0; i < MODEM_CARD_COUNT; i++) {
            const device_t *dev = modem_card_get_device(i);
            if (i == MODEM_CARD_NONE)
                card->Add("None", i);
            else if (device_is_valid(dev, m))
                card->Add(settings_device_name(dev, modem_card_get_internal_name(i), 0).c_str(), i);
        }
        card->Select(cur);
        UpdateCard();
    }

    /* The COM ports are the Ports page's: shown as it has them now. */
    void Show() override
    {
        Refresh();
        RefreshLive();
        if ((runner == nullptr) && (Window() != nullptr)) {
            const BMessage tick(MSG_MO_LIVE);
            runner = new BMessageRunner(BMessenger(Window()), &tick, 1000000);
        }
        SettingsPage::Show();
    }

    void Hide() override
    {
        delete runner;
        runner = nullptr;
        SettingsPage::Hide();
    }

    bool Handle(BMessage *message) override
    {
        const uint32 what = message->what;

        for (int i = 0; i < SETTINGS_COM_PORTS; i++) {
            if (what == MSG_MO_COM + i) {
                settings_com_set_device(i, com[i]->Value(0));
                Refresh();
                return true;
            }
            if (what == MSG_MO_COM_CFG + i) {
                if (haiku_device_configure(Window(), char_get_device(com[i]->Value(0)), i + 1))
                    settings_com_configured(i);
                return true;
            }
        }
        switch (what) {
            case MSG_MO_CARD:
                UpdateCard();
                return true;
            case MSG_MO_CARD_CFG:
                card_cfg_changed |= haiku_device_configure(Window(), modem_card_get_device(card->Value(0)));
                return true;
            case MSG_MO_LIVE:
                RefreshLive();
                return true;
            default:
                return false;
        }
    }

    bool Changed() override { return (modem_card_type != Card()) || card_cfg_changed; }
    void Save() override { modem_card_type = Card(); }

private:
    static BBox *Box(const char *label, BView *inside)
    {
        BBox *box = new BBox("box");
        box->SetLabel(label);
        box->AddChild(inside);
        return box;
    }

    bool HasIsa() const { return machine_has_bus(machine_id, MACHINE_BUS_ISA | MACHINE_BUS_SIDECAR) > 0; }
    int  Card() const { return HasIsa() ? card->Value(MODEM_CARD_NONE) : MODEM_CARD_NONE; }

    void UpdateCard()
    {
        const int c = card->Value(MODEM_CARD_NONE);
        card->SetEnabled(HasIsa());
        card_button->SetEnabled(HasIsa() && (c != MODEM_CARD_NONE) && modem_card_has_config(c));
    }

    void Refresh()
    {
        for (int i = 0; i < SETTINGS_COM_PORTS; i++) {
            const int  cur     = settings_com_device(i);
            const bool enabled = settings_com_enabled(i);
            char       text[160];

            com[i]->Clear();
            if (enabled)
                snprintf(text, sizeof(text), "None");
            else
                snprintf(text, sizeof(text), "None (COM%i is turned off in Ports)", i + 1);
            com[i]->Add(text, 0);
            if ((cur != 0) && !settings_is_modem(cur)) {
                snprintf(text, sizeof(text), "%s (another device, chosen in Ports)", char_get_device(cur)->name);
                com[i]->Add(text, cur);
            }
            for (int d = 1; char_get_device(d) != nullptr; d++) {
                if (settings_is_modem(d))
                    com[i]->Add(char_get_device(d)->name, d);
            }
            com[i]->Select(cur);
            com[i]->SetEnabled(enabled);
            com_button[i]->SetEnabled(enabled && settings_is_modem(cur));
        }
    }

    /* SettingsModems::refreshLive(). */
    void RefreshLive()
    {
        std::string rows;

        for (int c = 0; c < char_modem_slots(); c++) {
            if (!char_modem_present(c))
                continue;

            char        label[64], host[256], want[64], exch[128], number[64];
            char        line[320];
            int         port  = 0;
            const char *state = "unknown";

            char_modem_slot_label(c, label, sizeof(label));
            switch (char_modem_get_state(c)) {
                case CHAR_MODEM_IDLE:
                    state = "on hook";
                    break;
                case CHAR_MODEM_CALLING:
                    state = "dialling, ringing or training";
                    break;
                case CHAR_MODEM_ONLINE:
                    state = "online (carrier up)";
                    break;
                case CHAR_MODEM_VOICE:
                    state = "in a voice call";
                    break;
                case CHAR_MODEM_HANDSET:
                    state = "the handset's call";
                    break;
                default:
                    break;
            }
            switch (char_modem_get_line(c, host, sizeof(host), &port)) {
                case CHAR_MODEM_LINE_TCP:
                    if (host[0])
                        snprintf(line, sizeof(line), "line to %s:%i", host, port);
                    else
                        snprintf(line, sizeof(line), "line to any TCP/IP host dialled");
                    break;
                case CHAR_MODEM_LINE_PHONE:
                    if (char_modem_get_phone(c, want, sizeof(want), exch, sizeof(exch), number, sizeof(number)) > 0)
                        snprintf(line, sizeof(line), "telephone network, number %s", number);
                    else
                        snprintf(line, sizeof(line), "telephone network, not registered (is Beige ISP running at %s?)", exch);
                    break;
                default:
                    snprintf(line, sizeof(line), "no line");
                    break;
            }
            if (!rows.empty())
                rows += '\n';
            rows += std::string(label) + " (" + char_modem_name(c) + "): " + state + "; " + line;
        }
        if (rows.empty())
            rows = "No modem is running (the machine is off, or has none).";
        if (rows != live->Text())
            live->SetText(rows.c_str());
    }

    int             machine_id;
    Choice         *com[SETTINGS_COM_PORTS];
    BButton        *com_button[SETTINGS_COM_PORTS];
    Choice         *card;
    BButton        *card_button;
    BTextView      *live;
    BMessageRunner *runner;
    bool            card_cfg_changed;
};

/* --- Integration -------------------------------------------------------- */

class IntegrationPage : public SettingsPage {
public:
    IntegrationPage()
        : SettingsPage("Integration")
        , enable(new BCheckBox("guest_tools", "Beige Guest Tools", new BMessage(MSG_IN_ENABLE)))
        , configure(new BButton("guest_tools_cfg", "Configure", new BMessage(MSG_IN_CFG)))
        , cfg_changed(false)
    {
        BTextView *intro = settings_hint_view("guest_tools_intro", 4);
        intro->SetText("Beige Guest Tools: the guest's pointer follows the host's without capturing it, and the clipboard is "
                       "shared. Install the agent in the guest with Tools > Install Beige Guest Tools.");
        enable->SetValue((guest_tools_enabled > 0) ? B_CONTROL_ON : B_CONTROL_OFF);
        configure->SetEnabled(guest_tools_enabled > 0);

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(intro)
            .AddGroup(B_HORIZONTAL)
                .Add(enable)
                .AddGlue()
                .Add(configure)
            .End()
            .AddGlue();
    }

    bool Handle(BMessage *message) override
    {
        if (message->what == MSG_IN_ENABLE) {
            configure->SetEnabled(enable->Value() == B_CONTROL_ON);
            return true;
        }
        if (message->what == MSG_IN_CFG) {
            cfg_changed |= haiku_device_configure(Window(), &guest_tools_device);
            return true;
        }
        return false;
    }

    bool Changed() override { return (guest_tools_enabled != Enabled()) || cfg_changed; }
    void Save() override { guest_tools_enabled = Enabled(); }

private:
    int Enabled() const { return (enable->Value() == B_CONTROL_ON) ? 1 : 0; }

    BCheckBox *enable;
    BButton   *configure;
    bool       cfg_changed;
};

SettingsPage *
create_modems_page()
{
    return new ModemsPage();
}

SettingsPage *
create_integration_page()
{
    return new IntegrationPage();
}
