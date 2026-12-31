/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Ports Settings page (qt_settingsports.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Button.h>
#include <CheckBox.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <TabView.h>
#include <TextView.h>
#include <StringView.h>
#include <ScrollBar.h>
#include <ScrollView.h>
#include <SpaceLayoutItem.h>
#include <Window.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "haiku_deviceconfig.hpp"
#include "haiku_settings.hpp"
#include "haiku_icons.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_settings_storage.hpp"
#include "haiku_settings_usb.hpp"

/* The core headers are not self-contained: keep this order (as in Qt). */
extern "C" {
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/gameport.h>
#include <beige/machine.h>
#include <beige/lpt.h>
#include <beige/mouse.h>
#include <beige/thread.h> /* network.h needs mutex_t */
#include <beige/network.h>
#include <beige/scsi_device.h>
#include <beige/scsi_tape.h>
#include <beige/serial.h>
#include <beige/char.h>
#include <beige/mem.h>
#include <beige/usb_next.h>
}

/* The serial ports the page shows (Qt: SERIAL_MAX_UI). */
#define SERIAL_MAX_UI SETTINGS_COM_PORTS

/* Per-port codes: the last character is '0' + the port index. */
enum : uint32 {
    MSG_LPT_ENABLE    = 'spe0',
    MSG_LPT_DEVICE    = 'spd0',
    MSG_LPT_CONFIGURE = 'spf0',
    MSG_COM_ENABLE    = 'spg0',
    MSG_COM_DEVICE    = 'sph0',
    MSG_COM_CONFIGURE = 'spi0',
    MSG_BOARD_DEVICE  = 'spbd',
    MSG_BOARD_CONFIG  = 'spbc',
    MSG_USB_PORT      = 'spup', /* the USB slot is added */
};

/* The "port" a COM/LPT network card or mouse is configured for. */
static int
configured_port(const device_t *device, int instance)
{
    if (!device)
        return -1;

    if (instance > 0)
        device_context_inst(device, instance);
    else
        device_context(device);

    const int port = device_get_config_int("port");
    device_context_restore();
    return port;
}

/* A port taken by a serial or parallel network card, mouse or tablet, as the
   pages have them now. */
static bool
port_used_by_network_or_mouse(int machine_id, bool parallel, int port)
{
    const uint32_t bus_flag = parallel ? DEVICE_LPT : DEVICE_COM;

    if (machine_id < 0)
        machine_id = machine;

    for (int i = 0; i < NET_CARD_MAX; i++) {
        const int       card   = settings_current_net_card(i);
        const device_t *device = (card == NET_INTERNAL) ? machine_get_net_device(machine_id) : network_card_getdevice(card);
        if (device && (device->flags & bus_flag) && (configured_port(device, i + 1) == port))
            return true;
    }

    const int       mouse           = settings_current_mouse();
    const int       tablet          = settings_current_tablet();
    const device_t *mouse_devices[] = {
        (mouse == MOUSE_TYPE_INTERNAL) ? machine_get_mouse_device(machine_id) : mouse_get_device(mouse),
        (tablet == TABLET_TYPE_INTERNAL) ? machine_get_tablet_device(machine_id) : tablet_get_device(tablet)
    };
    for (const device_t *device : mouse_devices) {
        if (device && (device->flags & bus_flag) && (configured_port(device, 0) == port))
            return true;
    }

    return false;
}

/* A USB port's choices, as numbers for its pop-up. */
enum {
    USB_PLUG_NONE = 0,
    USB_PLUG_KEYBOARD,
    USB_PLUG_MOUSE,
    USB_PLUG_HUB1,
    USB_PLUG_HUB2,
    USB_PLUG_PAD1,
    USB_PLUG_PAD2,
    USB_PLUG_PAD3,
    USB_PLUG_PAD4,
    USB_PLUG_HOST, /* a host device, from the USB menu */
};

class PortsPage;
static PortsPage *ports_page = nullptr;

/* --- Ports (qt_settingsports.cpp) ------------------------------------- */

/* The USB tab's controllers and ports in a scroll view: with two hubs or with
   USB cards they are more than the window is high. */
class UsbColumn : public BGroupView {
public:
    explicit UsbColumn(BView *tree)
        : BGroupView("usb_column", B_VERTICAL, 0)
    {
        GroupLayout()->SetInsets(0, 0, B_USE_SMALL_SPACING, 0);
        SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED));
        GroupLayout()->AddView(tree);
        GroupLayout()->AddItem(BSpaceLayoutItem::CreateGlue());
    }

    BSize MinSize() override { return BSize(BGroupView::MinSize().width, 80); }

    void DoLayout() override
    {
        BGroupView::DoLayout();
        BScrollBar *bar = ScrollBar(B_VERTICAL);
        if (bar == nullptr)
            return;
        const float view   = Bounds().Height();
        const float height = std::max(GroupLayout()->MinSize().height, view);
        bar->SetRange(0, height - view);
        bar->SetProportion((height > 0) ? (view / height) : 1.0f);
        bar->SetSteps(28, std::max(28.0f, view - 28));
    }
};

class PortsPage : public SettingsPage {
public:
    PortsPage()
        : SettingsPage("Ports")
        , machine_id(-1)
        , ecp_dma(new Choice("ecp_dma", "Internal LPT ECP DMA:", MSG_SETTINGS_IGNORE))
        , board(new Choice("serial_board", "Serial board:", MSG_BOARD_DEVICE))
    {
        BTabView *tabs = new BTabView("tabs", B_WIDTH_FROM_LABEL);

        /* Parallel ports */
        BGroupView *parallel = new BGroupView(B_VERTICAL);
        {
            BLayoutBuilder::Grid<> grid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
            grid.AddMenuField(ecp_dma->field, 0, 0, B_ALIGN_LEFT, 1, 2);
            for (int i = 0; i < PARALLEL_MAX; i++) {
                char label[16];
                char name[16];
                snprintf(label, sizeof(label), "LPT%i:", i + 1);
                snprintf(name, sizeof(name), "lpt%i", i);
                lpt[i].enable    = new BCheckBox(name, label, new BMessage(MSG_LPT_ENABLE + i));
                lpt[i].device    = new Choice(name, nullptr, MSG_LPT_DEVICE + i);
                lpt[i].configure = new BButton("configure", "Configure", new BMessage(MSG_LPT_CONFIGURE + i));
                lpt[i].changed   = false;
                lpt[i].enable->SetValue((lpt_ports[i].enabled > 0) ? B_CONTROL_ON : B_CONTROL_OFF);
                grid.Add(lpt[i].enable, 0, i + 1)
                    .Add(lpt[i].device->field, 1, i + 1, 2)
                    .Add(lpt[i].configure, 3, i + 1);
            }
            grid.SetColumnWeight(2, 1.0f);
            BLayoutBuilder::Group<>(parallel, B_VERTICAL)
                .SetInsets(B_USE_DEFAULT_SPACING)
                .Add(grid)
                .AddGlue();
        }
        AddTab(tabs, parallel, "Parallel ports", "parallel_ports");

        /* Serial ports */
        BGroupView *serial = new BGroupView(B_VERTICAL);
        {
            BLayoutBuilder::Grid<> grid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
            board_configure = new BButton("configure", "Configure", new BMessage(MSG_BOARD_CONFIG));
            grid.AddMenuField(board->field, 0, 0)
                .Add(board_configure, 2, 0);
            for (int i = 0; i < SERIAL_MAX_UI; i++) {
                char label[16];
                char name[16];
                snprintf(label, sizeof(label), "COM%i:", i + 1);
                snprintf(name, sizeof(name), "com%i", i);
                com[i].enable    = new BCheckBox(name, label, new BMessage(MSG_COM_ENABLE + i));
                com[i].device    = new Choice(name, nullptr, MSG_COM_DEVICE + i);
                com[i].configure = new BButton("configure", "Configure", new BMessage(MSG_COM_CONFIGURE + i));
                com[i].changed   = false;
                com[i].enable->SetValue((com_ports[i].enabled > 0) ? B_CONTROL_ON : B_CONTROL_OFF);
                if (com_ports[i].enabled)
                    com_requested |= 1 << i;
                com_note[i] = settings_hint_view("com_note", 2);
                grid.Add(com[i].enable, 0, i * 2 + 1)
                    .Add(com[i].device->field, 1, i * 2 + 1)
                    .Add(com[i].configure, 2, i * 2 + 1)
                    .Add(com_note[i], 1, i * 2 + 2, 2);
            }
            /* A new machine follows its own defaults until the user picks a
               board or toggles a port (as in Qt). */
            if (config_get_string("Machine", "machine", nullptr) || config_get_string("Ports (COM & LPT)", "serial_board", nullptr))
                board_preferred = serial_board_type;
            else
                com_defaults = (1 << SERIAL_MAX_UI) - 1;
            grid.SetColumnWeight(1, 1.0f);
            BLayoutBuilder::Group<>(serial, B_VERTICAL)
                .SetInsets(B_USE_DEFAULT_SPACING)
                .Add(grid)
                .AddGlue();
        }
        AddTab(tabs, serial, "Serial ports", "serial_ports");

        /* USB: the controllers the machine will have, each with its ports. */
        BGroupView *usb   = new BGroupView(B_VERTICAL);
        BTextView  *intro = settings_hint_view("usb_intro", 3);
        intro->SetText("What is plugged into each USB port when the machine starts. The USB keyboard, mouse and game controllers are chosen on "
                       "the Input devices page, the USB cards on Other peripherals.");
        usb_tree = new BGroupView(B_VERTICAL, 2);
        BLayoutBuilder::Group<>(usb, B_VERTICAL, B_USE_SMALL_SPACING)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(intro)
            .Add(new BScrollView("usb_scroll", new UsbColumn(usb_tree), 0, false, true, B_NO_BORDER), 1);
        AddTab(tabs, usb, "USB", "usb");
        for (int p = 0; p < USBN_PORTS; p++)
            usb_cfg[p] = usbn_port_cfg[p];
        for (int h = 0; h < USBN_HUBS; h++)
            usb_hub_type[h] = usbn_hub_type[h];
        ports_page   = this;

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .Add(tabs)
            .SetInsets(B_USE_DEFAULT_SPACING);
    }

    ~PortsPage() override
    {
        ports_page = nullptr;
        for (BView *row : usb_old_rows)
            delete row;
        for (Choice *c : usb_choices)
            delete c;
    }

    /* The other pages' network cards, USB cards, keyboard and mouse may have
       changed. */
    void Show() override
    {
        for (int i = 0; i < PARALLEL_MAX; i++)
            UpdatePort(lpt[i], true, i);
        for (int i = 0; i < SERIAL_MAX_UI; i++)
            UpdatePort(com[i], false, i);
        RefreshUsb();
        SettingsPage::Show();
    }

    int  ComDevice(int i) const { return com[i].device->Value(com_ports[i].device); }
    bool LptEnabled(int i) const { return lpt[i].enable->Value() == B_CONTROL_ON; }
    bool ComEnabled(int i) const { return com[i].enable->Value() == B_CONTROL_ON; }
    void SetComDevice(int i, int device)
    {
        if (com[i].device->Has(device))
            com[i].device->Select(device);
        UpdatePort(com[i], false, i);
    }
    void ComConfigured(int i)
    {
        com[i].changed = true;
        UpdateNote(i);
    }

    void MachineChanged(int m) override
    {
        machine_id = m;

        /* Internal LPT ECP DMA */
        const int has_jumpers = !!machine_has_jumpered_ecp_dma(m, DMA_ANY);
        const int cur_dma     = ecp_dma->Count() ? ecp_dma->Value(jumpered_internal_ecp_dma) : jumpered_internal_ecp_dma;
        int       n           = 0;

        ecp_dma->Clear();
        for (int i = 0; i < 9; i++) {
            const int j = machine_map_jumpered_ecp_dma(i);
            if ((has_jumpers && ((j == DMA_NONE) || !machine_has_jumpered_ecp_dma(m, j))) || (!has_jumpers && (j != DMA_NONE)))
                continue;
            ecp_dma->Add(machine_get_jumpered_ecp_dma_name(i), j);
            n++;
        }
        ecp_dma->Select(cur_dma);
        ecp_dma->SetEnabled((n != 1) && has_jumpers);

        /* Serial board */
        com_requested = (com_requested & ~com_defaults) | (serial_default_ports(m) & com_defaults);
        const int cur_board = (board_preferred < 0) ? serial_board_get_default(m, com_requested) : board_preferred;

        board->Clear();
        n = 0;
        for (int c = 0; c < serial_board_get_ndev(); c++) {
            const std::string name = settings_device_name(serial_board_get_device(c), serial_board_get_internal_name(c), 0);
            if (name.empty() || !serial_board_is_valid(m, c))
                continue;
            board->Add(name.c_str(), c);
            n++;
        }
        board->Select(board->Has(cur_board) ? cur_board : 0);
        board->SetEnabled(n > 1);
        UpdateBoard();

        /* LPT and COM devices: the character devices for each bus. */
        int cur_lpt[PARALLEL_MAX];
        int cur_com[SERIAL_MAX_UI];
        for (int i = 0; i < PARALLEL_MAX; i++) {
            cur_lpt[i] = lpt[i].device->Count() ? lpt[i].device->Value(lpt_ports[i].device) : lpt_ports[i].device;
            lpt[i].device->Clear();
        }
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            cur_com[i] = com[i].device->Count() ? com[i].device->Value(com_ports[i].device) : com_ports[i].device;
            com[i].device->Clear();
        }

        for (int c = 0;; c++) {
            const device_t   *dev  = char_get_device(c);
            const std::string name = settings_device_name(dev, (dev != nullptr) ? dev->internal_name : nullptr, -1);
            if (name.empty() || (dev == nullptr))
                break;
            if (!device_available(dev) || !device_is_valid(dev, m))
                continue;
            if (dev->flags & DEVICE_LPT) {
                for (int i = 0; i < PARALLEL_MAX; i++)
                    lpt[i].device->Add(name.c_str(), c);
            }
            if (dev->flags & DEVICE_COM) {
                for (int i = 0; i < SERIAL_MAX_UI; i++)
                    com[i].device->Add(name.c_str(), c);
            }
        }

        for (int i = 0; i < PARALLEL_MAX; i++) {
            lpt[i].device->Select(cur_lpt[i]);
            UpdatePort(lpt[i], true, i);
        }
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            com[i].device->Select(cur_com[i]);
            UpdatePort(com[i], false, i);
        }
        RefreshUsb();
    }

    bool Changed() override
    {
        bool changed = board_changed || (serial_board_type != board->Value(serial_board_type));

        changed |= (jumpered_internal_ecp_dma != ecp_dma->Value(jumpered_internal_ecp_dma));

        for (int i = 0; i < PARALLEL_MAX; i++) {
            changed |= (lpt_ports[i].enabled != (lpt[i].enable->Value() == B_CONTROL_ON ? 1 : 0));
            changed |= lpt[i].changed;
            changed |= (lpt_ports[i].device != lpt[i].device->Value(lpt_ports[i].device));
        }
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            changed |= (com_ports[i].enabled != ((com_requested >> i) & 1));
            changed |= com[i].changed;
            changed |= (com_ports[i].device != com[i].device->Value(com_ports[i].device));
        }
        for (int p = 0; p < USBN_PORTS; p++)
            changed |= (usb_cfg[p] != usbn_port_cfg[p]);
        for (int h = 0; h < USBN_HUBS; h++)
            changed |= (UsbHub(h) != usbn_hub_type[h]);

        return changed;
    }

    /* Only a device swapped on a port that takes it while running is soft. */
    bool NeedsReset() override
    {
        bool reset = (jumpered_internal_ecp_dma != ecp_dma->Value(jumpered_internal_ecp_dma));

        reset |= board_changed || (serial_board_type != board->Value(serial_board_type));

        for (int i = 0; i < PARALLEL_MAX; i++)
            reset |= PortNeedsReset(lpt[i], lpt_ports[i].enabled, LptEnabled(i), lpt_ports[i].device, lpt_ports[i].hotunplug);
        for (int i = 0; i < SERIAL_MAX_UI; i++)
            reset |= PortNeedsReset(com[i], com_ports[i].enabled, (com_requested >> i) & 1, com_ports[i].device, com_ports[i].hotunplug);
        /* The USB game controllers can come, go and move at any time. */
        for (int p = 0; p < USBN_PORTS; p++)
            reset |= (usb_cfg[p] != usbn_port_cfg[p]) && !(PadOrEmpty(usb_cfg[p]) && PadOrEmpty(usbn_port_cfg[p]));
        for (int h = 0; h < USBN_HUBS; h++)
            reset |= (UsbHub(h) != usbn_hub_type[h]);
        return reset;
    }

    bool ReopensDevices() override
    {
        for (int i = 0; i < PARALLEL_MAX; i++) {
            if (lpt[i].changed || (lpt_ports[i].device != lpt[i].device->Value(lpt_ports[i].device)))
                return true;
        }
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            if (com[i].changed || (com_ports[i].device != com[i].device->Value(com_ports[i].device)))
                return true;
        }
        return false;
    }

    void Save() override
    {
        for (int i = 0; i < PARALLEL_MAX; i++) {
            lpt_ports[i].device  = lpt[i].device->Value(lpt_ports[i].device);
            lpt_ports[i].enabled = (lpt[i].enable->Value() == B_CONTROL_ON) ? 1 : 0;
        }
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            com_ports[i].device  = com[i].device->Value(com_ports[i].device);
            com_ports[i].enabled = (com_requested >> i) & 1;
        }

        for (int h = 0; h < USBN_HUBS; h++)
            usbn_hub_type[h] = UsbHub(h);
        for (int p = 0; p < USBN_PORTS; p++)
            snprintf(usbn_port_cfg[p], sizeof(usbn_port_cfg[p]), "%s", usb_cfg[p].c_str());
        usbn_layout = 2; /* assignments by port name from now on */

        jumpered_internal_ecp_dma = ecp_dma->Value(jumpered_internal_ecp_dma);
        serial_board_type         = board->Value(serial_board_type);
    }

    bool Handle(BMessage *message) override
    {
        const uint32 what = message->what;

        for (int i = 0; i < PARALLEL_MAX; i++) {
            if ((what == MSG_LPT_ENABLE + i) || (what == MSG_LPT_DEVICE + i)) {
                UpdatePort(lpt[i], true, i);
                return true;
            }
            if (what == MSG_LPT_CONFIGURE + i) {
                Configure(lpt[i], i);
                return true;
            }
        }
        if (what == MSG_BOARD_DEVICE) {
            board_preferred = board->Value(0);
            UpdateBoard();
            for (int i = 0; i < SERIAL_MAX_UI; i++)
                UpdatePort(com[i], false, i);
            return true;
        }
        if (what == MSG_BOARD_CONFIG) {
            if (haiku_device_configure(Window(), serial_board_get_device(board->Value(0)), 0)) {
                board_changed = true;
                for (int i = 0; i < SERIAL_MAX_UI; i++)
                    UpdatePort(com[i], false, i);
            }
            return true;
        }
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            if (what == MSG_COM_ENABLE + i) {
                com_defaults &= ~(1 << i);
                if (com[i].enable->Value() == B_CONTROL_ON)
                    com_requested |= 1 << i;
                else
                    com_requested &= ~(1 << i);
            }
            if ((what == MSG_COM_ENABLE + i) || (what == MSG_COM_DEVICE + i)) {
                UpdatePort(com[i], false, i);
                return true;
            }
            if (what == MSG_COM_CONFIGURE + i) {
                Configure(com[i], i);
                return true;
            }
        }

        if ((what >= MSG_USB_PORT) && (what < MSG_USB_PORT + USBN_PORTS)) {
            UsbChosen(what - MSG_USB_PORT, message->GetInt32("value", USB_PLUG_NONE));
            return true;
        }
        return false;
    }

private:
    struct Port {
        BCheckBox *enable;
        Choice    *device;
        BButton   *configure;
        bool       changed; /* its configuration was changed */
    };

    /* A tab with Qt's icon for it. */
    static void AddTab(BTabView *tabs, BView *view, const char *label, const char *icon)
    {
        tabs->AddTab(view, settings_icon_tab(view, haiku_icon(icon), label));
    }

    /* Qt: updateLptPortControls() / updateComPortControls(). */
    void UpdatePort(Port &port, bool parallel, int i)
    {
        /* A COM port neither the board nor the machine has is greyed out; the
           user's choice is kept for a board that has it. */
        if (!parallel && (machine_id >= 0)) {
            const bool available = (serial_board_get_ports(machine_id, board->Value(0)) >> i) & 1;

            port.enable->SetValue((available && ((com_requested >> i) & 1)) ? B_CONTROL_ON : B_CONTROL_OFF);
            port.enable->SetEnabled(available);
        }

        const bool enabled = (port.enable->Value() == B_CONTROL_ON);

        port.device->SetEnabled(enabled && (port.device->Count() > 1) && !port_used_by_network_or_mouse(machine_id, parallel, i));
        port.configure->SetEnabled(enabled && haiku_device_has_config(char_get_device(port.device->Value(0))));
        if (!parallel)
            UpdateNote(i);
    }

    static bool PadOrEmpty(const std::string &cfg) { return cfg.empty() || (cfg.compare(0, 7, "gamepad") == 0); }

    static bool PortNeedsReset(const Port &port, int enabled, int enable_now, int device, int hotunplug)
    {
        const int now = port.device->Value(device);

        if (enabled != enable_now)
            return true;
        if (!port.changed && (device == now))
            return false;
        const device_t *dev = char_get_device(now);
        return (hotunplug >= CHAR_PORT_NOHOTUNPLUG) || (dev == nullptr) || !(dev->flags & DEVICE_HOTPLUG_IN);
    }

    /* Under a COM port holding a modem, its settings. */
    void UpdateNote(int i)
    {
        const int  device = ComDevice(i);
        const bool modem  = ComEnabled(i) && settings_is_modem(device);

        if (modem)
            com_note[i]->SetText((settings_modem_summary(device, i + 1) + ". Set up on the Modems page (Configure).").c_str());
        settings_set_visible(com_note[i], modem);
    }

    /* What a port with hub h on it is assigned. */
    static std::string HubName(int h) { return h ? ("hub" + std::to_string(h + 1)) : std::string("hub"); }

    /* The hub on a port, -1 for none. */
    static int HubOn(const std::string &assigned)
    {
        for (int h = 0; h < USBN_HUBS; h++) {
            if (assigned == HubName(h))
                return h;
        }
        return -1;
    }

    /* Hub h's type, when it is on a port the machine has. */
    int UsbHub(int h) const
    {
        int cards[USBN_CARDS];

        if (usb_hub_type[h] <= 0)
            return 0;
        for (int i = 0; i < USBN_CARDS; i++)
            cards[i] = settings_usb_card(i);
        for (int p = 0; p < USBN_HUB_BASE; p++) {
            if ((usb_cfg[p] == HubName(h)) && haiku_usb_port_exists(machine_id, cards, usb_hub_type[h], p))
                return usb_hub_type[h];
        }
        return 0;
    }

    void UsbRow(int slot, float indent, bool controller_port)
    {
        const std::string cur = usb_cfg[slot];
        char              label[32];
        unsigned          vid, pid;
        int               value = USB_PLUG_NONE;

        if (controller_port)
            snprintf(label, sizeof(label), "Port %i:", (slot % USBN_ROOT_PORTS) + 1);
        else
            snprintf(label, sizeof(label), "Hub port %i:", ((slot - USBN_HUB_BASE) % USBN_HUB_PORTS) + 1);
        Choice *choice = new Choice("usb_port", label, MSG_USB_PORT + slot);
        choice->Add("None", USB_PLUG_NONE);
        if (settings_usb_keyboard())
            choice->Add("USB keyboard", USB_PLUG_KEYBOARD);
        if (settings_usb_mouse())
            choice->Add("USB mouse", USB_PLUG_MOUSE);
        const int pads = settings_usb_gamepads();
        for (int i = 0; (i < pads) && (i < MAX_USB_JOYSTICKS); i++)
            choice->Add(("USB game controller " + std::to_string(i + 1)).c_str(), USB_PLUG_PAD1 + i);
        const int hub  = controller_port ? HubOn(cur) : -1;
        bool      free = (hub >= 0);
        /* A hub here, while there is one that is on no other port. */
        for (int h = 0; h < USBN_HUBS; h++)
            free |= (UsbHub(h) == 0);
        if (controller_port && free) {
            choice->Add("USB 1.1 hub (4 ports)", USB_PLUG_HUB1);
            choice->Add("USB 2.0 hub (4 ports)", USB_PLUG_HUB2);
        }
        if (cur == "keyboard")
            value = USB_PLUG_KEYBOARD;
        else if (cur == "mouse")
            value = USB_PLUG_MOUSE;
        else if (cur.compare(0, 7, "gamepad") == 0) {
            const int pad = atoi(cur.c_str() + 7);
            /* Not offered above (no such pad): Has() below clears it. */
            value = ((pad >= 1) && (pad <= pads) && (pad <= MAX_USB_JOYSTICKS)) ? (USB_PLUG_PAD1 + pad - 1) : USB_PLUG_HOST;
        } else if ((hub >= 0) && (usb_hub_type[hub] > 0))
            value = (usb_hub_type[hub] == 2) ? USB_PLUG_HUB2 : USB_PLUG_HUB1;
        else if (sscanf(cur.c_str(), "%x:%x", &vid, &pid) == 2) {
            choice->Add(("Host device " + cur + " (from the USB menu)").c_str(), USB_PLUG_HOST);
            value = USB_PLUG_HOST;
        }
        if (!choice->Has(value)) {
            value = USB_PLUG_NONE;
            usb_cfg[slot].clear(); /* that device is not chosen any more */
        }
        choice->Select(value);
        choice->field->SetEnabled(true);
        usb_choices.push_back(choice);

        BGroupView *row = new BGroupView(B_HORIZONTAL);
        row->GroupLayout()->SetInsets(indent, 0, 0, 0);
        row->AddChild(choice->field);
        usb_tree->AddChild(row);
    }

    /* SettingsPorts::refreshUsb(): the ports as the machine, cards, hub,
       keyboard and mouse are chosen now. */
    void RefreshUsb()
    {
        int  cards[USBN_CARDS];
        bool any = false;

        if (machine_id < 0)
            return;
        /* The pop-up that was just used is one of these rows, and its thread may
           still wait for this window: deleting the row here would wait for that
           thread, and hang. Out of the window it ends by itself, so the rows
           go at the next refresh. */
        for (BView *row : usb_old_rows)
            delete row;
        usb_old_rows.clear();
        while (BView *child = usb_tree->ChildAt(0)) {
            child->RemoveSelf();
            usb_old_rows.push_back(child);
        }
        for (Choice *c : usb_choices)
            delete c;
        usb_choices.clear();

        for (int i = 0; i < USBN_CARDS; i++)
            cards[i] = settings_usb_card(i);
        for (int role = 0; role < USBN_ROLES; role++) {
            const int n = haiku_usb_machine_ports(machine_id, cards, role);
            if (n <= 0)
                continue;
            any = true;

            std::string title;
            if (role == USBN_ROLE_ONBOARD)
                title = "Motherboard";
            else if (role == USBN_ROLE_ONBOARD2)
                title = "Motherboard (second USB controller)";
            else {
                title = usb_card_get_name(cards[role - USBN_ROLE_CARD]);
                if (role > USBN_ROLE_CARD)
                    title += " (card " + std::to_string(role - USBN_ROLE_CARD + 1) + ")";
            }
            BStringView *head = new BStringView("usb_head", title.c_str());
            head->SetFont(be_bold_font);
            usb_tree->AddChild(head);

            for (int i = 0; i < n; i++) {
                const int slot = role * USBN_ROOT_PORTS + i;
                UsbRow(slot, 16, true);
                const int hub = HubOn(usb_cfg[slot]);
                if ((hub >= 0) && (usb_hub_type[hub] > 0)) {
                    for (int h = 0; h < USBN_HUB_PORTS; h++)
                        UsbRow(USBN_HUB_BASE + (hub * USBN_HUB_PORTS) + h, 48, false);
                }
            }
        }
        if (!any) {
            BTextView *none = settings_hint_view("usb_none", 2);
            none->SetText("This machine has no USB controller: choose a motherboard with USB, or fit a USB card on "
                          "Other peripherals > USB.");
            usb_tree->AddChild(none);
        }
    }

    /* SettingsPorts::usbChoiceChanged(): the keyboard, mouse, game controllers
       and hubs are on one port each. */
    void UsbChosen(int slot, int value)
    {
        const int was_hub = HubOn(usb_cfg[slot]);
        int       hub     = was_hub;

        switch (value) {
            case USB_PLUG_HOST:
                return; /* what it has already */
            case USB_PLUG_KEYBOARD:
                usb_cfg[slot] = "keyboard";
                break;
            case USB_PLUG_MOUSE:
                usb_cfg[slot] = "mouse";
                break;
            case USB_PLUG_PAD1:
            case USB_PLUG_PAD2:
            case USB_PLUG_PAD3:
            case USB_PLUG_PAD4:
                usb_cfg[slot] = "gamepad" + std::to_string(value - USB_PLUG_PAD1 + 1);
                break;
            case USB_PLUG_HUB1:
            case USB_PLUG_HUB2:
                /* Another type of the hub that is here, or the first one that
                   is on no port. */
                for (int h = 0; (h < USBN_HUBS) && (hub < 0); h++) {
                    if (UsbHub(h) == 0)
                        hub = h;
                }
                if (hub < 0)
                    return;
                usb_cfg[slot]     = HubName(hub);
                usb_hub_type[hub] = (value == USB_PLUG_HUB2) ? 2 : 1;
                break;
            default:
                usb_cfg[slot].clear();
                break;
        }
        if ((was_hub >= 0) && (HubOn(usb_cfg[slot]) < 0))
            usb_hub_type[was_hub] = 0; /* unplugged: its ports go with it */
        if ((value != USB_PLUG_NONE) && (value != USB_PLUG_HOST)) {
            for (int p = 0; p < USBN_PORTS; p++) {
                if ((p != slot) && (usb_cfg[p] == usb_cfg[slot]))
                    usb_cfg[p].clear();
            }
        }
        RefreshUsb();
    }

    void Configure(Port &port, int i)
    {
        const device_t *dev = char_get_device(port.device->Value(0));

        /* A modem is set up on the Modems page. */
        if ((&port >= com) && (&port < com + SERIAL_MAX_UI) && settings_is_modem(port.device->Value(0))) {
            Window()->PostMessage(MSG_SETTINGS_MODEMS);
            return;
        }

        /* The ports attach their device as instance i + 1 (lpt.c,
           serial_host.c). */
        if (dev != nullptr)
            port.changed |= haiku_device_configure(Window(), dev, i + 1);
    }

    void UpdateBoard()
    {
        const int b = board->Value(0);

        board_configure->SetEnabled((b > 0) && haiku_device_has_config(serial_board_get_device(b)));
    }

    int machine_id;

    Choice  *ecp_dma;
    Choice  *board;
    BButton *board_configure;
    int      board_preferred = -1;    /* what the user chose; -1: the machine's default */
    bool     board_changed   = false; /* its configuration was changed */
    int      com_requested   = 0;     /* the COM ports turned on, a bit each */
    int      com_defaults    = 0;     /* the ones still following the machine */
    Port    lpt[PARALLEL_MAX];
    Port    com[SERIAL_MAX_UI];

    BTextView            *com_note[SERIAL_MAX_UI];
    BGroupView           *usb_tree;
    std::vector<Choice *> usb_choices;
    std::vector<BView *>  usb_old_rows; /* taken out, not deleted yet */
    std::string           usb_cfg[USBN_PORTS];
    int                   usb_hub_type[USBN_HUBS];
};

bool
settings_current_lpt_enabled(int port)
{
    if ((port < 0) || (port >= PARALLEL_MAX))
        return false;
    return (ports_page != nullptr) ? ports_page->LptEnabled(port) : (lpt_ports[port].enabled > 0);
}

int
settings_com_device(int i)
{
    return (ports_page != nullptr) ? ports_page->ComDevice(i) : com_ports[i].device;
}

bool
settings_com_enabled(int i)
{
    return (ports_page != nullptr) ? ports_page->ComEnabled(i) : (com_ports[i].enabled > 0);
}

void
settings_com_set_device(int i, int device)
{
    if (ports_page != nullptr)
        ports_page->SetComDevice(i, device);
}

void
settings_com_configured(int i)
{
    if (ports_page != nullptr)
        ports_page->ComConfigured(i);
}


SettingsPage *
create_ports_page()
{
    return new PortsPage();
}
