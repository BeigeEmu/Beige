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
#include <Window.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "haiku_deviceconfig.hpp"
#include "haiku_settings.hpp"
#include "haiku_icons.hpp"
#include "haiku_settings_common.hpp"

/* The core headers are not self-contained: keep this order (as in Qt). */
extern "C" {
#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/device.h>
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
}

/* The serial ports the page shows (Qt: SERIAL_MAX_UI). */
#define SERIAL_MAX_UI 4

/* Per-port codes: the last character is '0' + the port index. */
enum : uint32 {
    MSG_LPT_ENABLE    = 'spe0',
    MSG_LPT_DEVICE    = 'spd0',
    MSG_LPT_CONFIGURE = 'spf0',
    MSG_COM_ENABLE    = 'spg0',
    MSG_COM_DEVICE    = 'sph0',
    MSG_COM_CONFIGURE = 'spi0',
    MSG_USB_CARD      = 'spuc',
    MSG_USB_MSD       = 'spum',
    MSG_USB_HDD       = 'spuh',
    MSG_USB_CDROM     = 'spuo',
    MSG_USB_RDISK     = 'spur',
    MSG_USB_BUS       = 'spub', /* the USB bus changed: refresh the other pages */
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

/* A port taken by a serial/parallel network card or mouse (as saved). */
static bool
port_used_by_network_or_mouse(bool parallel, int port)
{
    const uint32_t bus_flag = parallel ? DEVICE_LPT : DEVICE_COM;

    for (int i = 0; i < NET_CARD_MAX; i++) {
        const device_t *device = network_card_getdevice(net_cards_conf[i].device_num);
        if (device && (device->flags & bus_flag) && (configured_port(device, i + 1) == port))
            return true;
    }

    const device_t *mouse_devices[] = {
        mouse_get_device(mouse_type),
        tablet_get_device(tablet_type)
    };
    for (const device_t *device : mouse_devices) {
        if (device && (device->flags & bus_flag) && (configured_port(device, 0) == port))
            return true;
    }

    return false;
}

/* --- Ports (qt_settingsports.cpp) ------------------------------------- */

class PortsPage : public SettingsPage {
public:
    PortsPage()
        : SettingsPage("Ports")
        , machine_id(-1)
        , ecp_dma(new Choice("ecp_dma", "Internal LPT ECP DMA:", MSG_SETTINGS_IGNORE))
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
                grid.Add(com[i].enable, 0, i)
                    .Add(com[i].device->field, 1, i)
                    .Add(com[i].configure, 2, i);
            }
            grid.SetColumnWeight(1, 1.0f);
            BLayoutBuilder::Group<>(serial, B_VERTICAL)
                .SetInsets(B_USE_DEFAULT_SPACING)
                .Add(grid)
                .AddGlue();
        }
        AddTab(tabs, serial, "Serial ports", "serial_ports");

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .Add(tabs)
            .SetInsets(B_USE_DEFAULT_SPACING);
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
    }

    bool Changed() override
    {
        bool changed = false;

        changed |= (jumpered_internal_ecp_dma != ecp_dma->Value(jumpered_internal_ecp_dma));

        for (int i = 0; i < PARALLEL_MAX; i++) {
            changed |= (lpt_ports[i].enabled != (lpt[i].enable->Value() == B_CONTROL_ON ? 1 : 0));
            changed |= lpt[i].changed;
            changed |= (lpt_ports[i].device != lpt[i].device->Value(lpt_ports[i].device));
        }
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            changed |= (com_ports[i].enabled != (com[i].enable->Value() == B_CONTROL_ON ? 1 : 0));
            changed |= com[i].changed;
            changed |= (com_ports[i].device != com[i].device->Value(com_ports[i].device));
        }

        return changed;
    }

    void Save() override
    {
        for (int i = 0; i < PARALLEL_MAX; i++) {
            lpt_ports[i].device  = lpt[i].device->Value(lpt_ports[i].device);
            lpt_ports[i].enabled = (lpt[i].enable->Value() == B_CONTROL_ON) ? 1 : 0;
        }
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            com_ports[i].device  = com[i].device->Value(com_ports[i].device);
            com_ports[i].enabled = (com[i].enable->Value() == B_CONTROL_ON) ? 1 : 0;
        }

        jumpered_internal_ecp_dma = ecp_dma->Value(jumpered_internal_ecp_dma);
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
        for (int i = 0; i < SERIAL_MAX_UI; i++) {
            if ((what == MSG_COM_ENABLE + i) || (what == MSG_COM_DEVICE + i)) {
                UpdatePort(com[i], false, i);
                return true;
            }
            if (what == MSG_COM_CONFIGURE + i) {
                Configure(com[i], i);
                return true;
            }
        }

        switch (what) {
            default:
                return false;
        }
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
        const bool enabled = (port.enable->Value() == B_CONTROL_ON);

        port.device->SetEnabled(enabled && (port.device->Count() > 1) && !port_used_by_network_or_mouse(parallel, i));
        port.configure->SetEnabled(enabled && haiku_device_has_config(char_get_device(port.device->Value(0))));
    }

    void Configure(Port &port, int i)
    {
        const device_t *dev = char_get_device(port.device->Value(0));

        /* The ports attach their device as instance i + 1 (lpt.c,
           serial_host.c). */
        if (dev != nullptr)
            port.changed |= haiku_device_configure(Window(), dev, i + 1);
    }

    int machine_id;

    Choice *ecp_dma;
    Port    lpt[PARALLEL_MAX];
    Port    com[SERIAL_MAX_UI];
};


SettingsPage *
create_ports_page()
{
    return new PortsPage();
}
