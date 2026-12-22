/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the machine search (see
 *          haiku_machinesearch.hpp).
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
#include <LayoutBuilder.h>
#include <ListView.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>

#include <strings.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "haiku_machinesearch.hpp"
#include "haiku_modalwindow.hpp"
#include "haiku_settings_common.hpp"

/* The core headers are not self-contained: keep this order. */
extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
}

enum : uint32 {
    MSG_MS_CHANGED  = 'msch',
    MSG_MS_SELECTED = 'mssl',
    MSG_MS_ACCEPT   = 'msok',
    MSG_MS_CANCEL   = 'mscn',
    MSG_MS_RESET    = 'msrs',
};

/* Checked: must have. Filled: may have. Empty: must not have. A click goes
   through the three, as Qt's tristate box does. */
class TriCheckBox : public BCheckBox {
public:
    TriCheckBox(const char *label, uintptr_t flags, bool bus)
        : BCheckBox(label, label, new BMessage(MSG_MS_CHANGED))
        , flags(flags)
        , bus(bus)
    {
        Reset();
    }

    status_t Invoke(BMessage *message = nullptr) override
    {
        state = (state == B_CONTROL_OFF) ? B_CONTROL_PARTIALLY_ON
                                         : ((state == B_CONTROL_PARTIALLY_ON) ? B_CONTROL_ON : B_CONTROL_OFF);
        SetValue(state);
        return BCheckBox::Invoke(message);
    }

    void Reset()
    {
        state = B_CONTROL_PARTIALLY_ON;
        SetValue(state);
    }

    bool Has(int m) const { return bus ? (machine_has_bus(m, flags) != 0) : (machine_has_flags_64(m, flags) != 0); }

    bool Matches(int m) const { return (state == B_CONTROL_PARTIALLY_ON) || (Has(m) == (state == B_CONTROL_ON)); }

private:
    uintptr_t flags;
    bool      bus;
    int32     state;
};

struct flag_t {
    const char *label;
    uintptr_t   flags;
};

static const flag_t bus_flags[] = {
    { "ISA (8-bit)", MACHINE_BUS_ISA },
    { "ISA (16-bit)", MACHINE_BUS_ISA16 },
    { "MCA", MACHINE_BUS_MCA },
    { "EISA", MACHINE_BUS_EISA },
    { "VLB", MACHINE_BUS_VLB },
    { "PCI", MACHINE_BUS_PCI },
    { "AGP", MACHINE_BUS_AGP },
    { "AC'97 (AMR/CNR)", MACHINE_BUS_AC97 },
    { "PCMCIA", MACHINE_BUS_PCMCIA },
    { "CardBus", MACHINE_BUS_CARDBUS },
    { "USB", MACHINE_BUS_USB },
    { "PS/2 ports", MACHINE_BUS_PS2_PORTS },
    { "C-BUS", MACHINE_BUS_CBUS },
    { "Cassette", MACHINE_BUS_CASSETTE },
    { "PCjr sidecar", MACHINE_BUS_SIDECAR },
    { "Mylex AT/32", MACHINE_BUS_AT32 },
    { "OPTi local bus", MACHINE_BUS_OLB },
    { "HP HIL", MACHINE_BUS_HIL },
};

static const flag_t device_flags[] = {
    { "Video", MACHINE_VIDEO },
    { "Sound", MACHINE_SOUND },
    { "Network", MACHINE_NIC_PRI | MACHINE_NIC_SEC },
    { "IDE", MACHINE_IDE_QUAD },
    { "SCSI", MACHINE_SCSI },
    { "MFM/RLL", MACHINE_MFM },
    { "ESDI", MACHINE_ESDI },
    { "XTA", MACHINE_XTA },
    { "USB", MACHINE_USB },
};

static const flag_t power_flags[] = {
    { "ACPI", MACHINE_ACPI },
    { "APIC", MACHINE_APIC },
};

static std::string
chipset_name(uintptr_t id)
{
    for (int i = 0; machine_chipsets[i].name != nullptr; i++) {
        if (static_cast<uintptr_t>(machine_chipsets[i].id) == id)
            return machine_chipsets[i].name;
    }
    return "#" + std::to_string(id);
}

/* Some machines pick their on-board device when they start, so the table
   only has the flag for it. */
static std::string
onboard_name(int m, const device_t *dev, uintptr_t flag)
{
    if (dev != nullptr)
        return settings_device_name(dev, dev->internal_name, 0);
    return machine_has_flags_64(m, flag) ? "Built-in" : "";
}

class MachineItem : public SettingsColumnItem {
public:
    MachineItem(const std::vector<float> &fractions, int m)
        : SettingsColumnItem(fractions)
        , machine_id(m)
    {
        const machine_t &mach = machines[m];
        SetText(0, mach.name);
        SetText(1, machine_types[machine_get_type(m)].name);
        SetText(2, chipset_name(mach.chipset));
        SetText(3, onboard_name(m, mach.vid_device, MACHINE_VIDEO));
        SetText(4, onboard_name(m, mach.snd_device, MACHINE_SOUND));
        SetText(5, onboard_name(m, mach.net_device, MACHINE_NIC_PRI | MACHINE_NIC_SEC));
        SetText(6, onboard_name(m, mach.scsi_device, MACHINE_SCSI));
    }

    const int machine_id;
};

class MachineSearchWindow : public ModalWindow {
public:
    MachineSearchWindow(BWindow *parent, int *result)
        : ModalWindow(parent, "Advanced Search", B_NOT_ZOOMABLE)
        , result(result)
        , columns { 0.24f, 0.17f, 0.17f, 0.12f, 0.12f, 0.10f, 0.08f }
        , name(new BTextControl("name", "Name:", "", nullptr))
        , type(new Choice("type", "Machine type:", MSG_MS_CHANGED))
        , chipset(new Choice("chipset", "Chipset:", MSG_MS_CHANGED))
        , ram(new BTextControl("ram", "Supports at least (MB):", "", nullptr))
        , processors(new Choice("processors", "Processors:", MSG_MS_CHANGED))
        , list(new BListView("results"))
        , count(new BStringView("count", ""))
        , select(new BButton("select", "Select", new BMessage(MSG_MS_ACCEPT)))
    {
        static const char *const device_labels[] = { "Video:", "Sound:", "Network:", "SCSI:" };
        for (int d = 0; d < 4; d++)
            device[d] = new Choice(device_labels[d], device_labels[d], MSG_MS_CHANGED);
        Load();

        name->SetToolTip("Name or alias");
        name->SetModificationMessage(new BMessage(MSG_MS_CHANGED));
        for (int c = 0; c < 256; c++) {
            if ((c < '0') || (c > '9'))
                ram->TextView()->DisallowChar(c);
        }
        ram->TextView()->SetMaxBytes(5);
        ram->SetToolTip("Empty: any");
        ram->SetModificationMessage(new BMessage(MSG_MS_CHANGED));
        processors->Add("Any", 0);
        for (int n : { 1, 2, 4, 6 })
            processors->Add(std::to_string(n).c_str(), n);
        processors->Select(0);
        list->SetSelectionMessage(new BMessage(MSG_MS_SELECTED));
        list->SetInvocationMessage(new BMessage(MSG_MS_ACCEPT));

        BTextView *legend = settings_hint_view("legend", 2);
        legend->SetText("Checked: must have. Filled: may have. Empty: must not have.");
        BView *results = settings_column_list("results_list", list,
                                              { "Machine", "Machine type", "Chipset", "On-board video", "On-board sound",
                                                "On-board network", "On-board SCSI" },
                                              columns);
        results->SetExplicitMinSize(BSize(760, 400));

        BGridView *devices = new BGridView(B_USE_DEFAULT_SPACING, 2);
        BLayoutBuilder::Grid<>(devices).SetInsets(B_USE_SMALL_SPACING).SetColumnWeight(1, 1.0f);
        for (int d = 0; d < 4; d++) {
            devices->GridLayout()->AddItem(device[d]->field->CreateLabelLayoutItem(), 0, d);
            devices->GridLayout()->AddItem(device[d]->field->CreateMenuBarLayoutItem(), 1, d);
        }
        BBox *device_box = new BBox("devices");
        device_box->SetLabel("Internal devices");
        device_box->AddChild(devices);

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING, 1)
                .AddGroup(B_VERTICAL, B_USE_SMALL_SPACING)
                    .AddGrid(B_USE_DEFAULT_SPACING, 2)
                        .AddTextControl(name, 0, 0)
                        .AddMenuField(type->field, 0, 1)
                        .AddMenuField(chipset->field, 0, 2)
                        .AddTextControl(ram, 0, 3)
                        .AddMenuField(processors->field, 0, 4)
                        .SetColumnWeight(1, 1.0f)
                    .End()
                    .Add(legend)
                    .Add(FlagBox("Bus", bus_flags, sizeof(bus_flags) / sizeof(bus_flags[0]), true))
                    .Add(FlagBox("On-board devices", device_flags, sizeof(device_flags) / sizeof(device_flags[0]), false))
                    .Add(FlagBox("Power management and APIC", power_flags, sizeof(power_flags) / sizeof(power_flags[0]), false))
                    .Add(device_box)
                    .AddGlue()
                .End()
                .AddGroup(B_VERTICAL, B_USE_SMALL_SPACING, 1)
                    .Add(results, 1)
                    .Add(count)
                .End()
            .End()
            .AddGroup(B_HORIZONTAL)
                .Add(new BButton("reset", "Reset", new BMessage(MSG_MS_RESET)))
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(MSG_MS_CANCEL)))
                .Add(select)
            .End();
        SetDefaultButton(select);
        name->MakeFocus(true);
        Update();
    }

    ~MachineSearchWindow() override
    {
        delete type;
        delete chipset;
        delete processors;
        for (Choice *choice : device)
            delete choice;
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_MS_CHANGED:
                Update();
                break;
            case MSG_MS_SELECTED:
                select->SetEnabled(Selected() >= 0);
                break;
            case MSG_MS_RESET:
                name->SetText("");
                ram->SetText("");
                type->Select(-1);
                chipset->Select(-1);
                processors->Select(0);
                for (Choice *choice : device)
                    choice->Select(-1);
                for (TriCheckBox *flag : flags)
                    flag->Reset();
                Update();
                break;
            case MSG_MS_ACCEPT:
                if (Selected() < 0)
                    break;
                *result = Selected();
                Quit();
                break;
            case MSG_MS_CANCEL:
                Quit();
                break;
            default:
                ModalWindow::MessageReceived(message);
                break;
        }
    }

private:
    int Selected() const
    {
        MachineItem *item = dynamic_cast<MachineItem *>(list->ItemAt(list->CurrentSelection()));
        return item ? item->machine_id : -1;
    }

    static const device_t *DeviceOf(int m, int kind)
    {
        const machine_t &mach = machines[m];
        switch (kind) {
            case 0:
                return mach.vid_device;
            case 1:
                return mach.snd_device;
            case 2:
                return mach.net_device;
            default:
                return mach.scsi_device;
        }
    }

    /* The machines there are ROMs for, and what they have. */
    void Load()
    {
        std::vector<int>                            types;
        std::vector<std::pair<std::string, size_t>> rows;
        for (int m = 0; m < machine_count(); m++) {
            if (!machine_available(m))
                continue;
            available.push_back(m);
            if (std::find(types.begin(), types.end(), machine_get_type(m)) == types.end())
                types.push_back(machine_get_type(m));
            if (std::find(chipsets.begin(), chipsets.end(), machines[m].chipset) == chipsets.end())
                chipsets.push_back(machines[m].chipset);
            for (int d = 0; d < 4; d++) {
                const device_t *dev = DeviceOf(m, d);
                if ((dev != nullptr) && (std::find(devices[d].begin(), devices[d].end(), dev) == devices[d].end()))
                    devices[d].push_back(dev);
            }
        }

        std::sort(types.begin(), types.end());
        type->Add("Any", -1);
        for (int t : types)
            type->Add(machine_types[t].name, t);
        type->Select(-1);

        auto by_name = [](const auto &a, const auto &b) { return strcasecmp(a.first.c_str(), b.first.c_str()) < 0; };
        for (size_t i = 0; i < chipsets.size(); i++)
            rows.push_back({ chipset_name(chipsets[i]), i });
        std::sort(rows.begin(), rows.end(), by_name);
        chipset->Add("Any", -1);
        for (const auto &row : rows)
            chipset->Add(row.first.c_str(), row.second);
        chipset->Select(-1);

        for (int d = 0; d < 4; d++) {
            rows.clear();
            for (size_t i = 0; i < devices[d].size(); i++)
                rows.push_back({ settings_device_name(devices[d][i], devices[d][i]->internal_name, 0), i });
            std::sort(rows.begin(), rows.end(), by_name);
            device[d]->Add("Any", -1);
            for (const auto &row : rows)
                device[d]->Add(row.first.c_str(), row.second);
            device[d]->Select(-1);
        }
    }

    /* A box of flags, three in a row; buses no machine here has are left out. */
    BBox *FlagBox(const char *label, const flag_t *table, size_t n, bool bus)
    {
        BGridView *grid  = new BGridView(B_USE_SMALL_SPACING, 0);
        int        place = 0;
        grid->GridLayout()->SetInsets(B_USE_SMALL_SPACING);
        for (size_t i = 0; i < n; i++) {
            TriCheckBox *box = new TriCheckBox(table[i].label, table[i].flags, bus);
            if (bus && std::none_of(available.begin(), available.end(), [box](int m) { return box->Has(m); })) {
                delete box;
                continue;
            }
            flags.push_back(box);
            grid->GridLayout()->AddView(box, place % 3, place / 3);
            place++;
        }
        BBox *box = new BBox(label);
        box->SetLabel(label);
        box->AddChild(grid);
        return box;
    }

    bool Matches(int m) const
    {
        const machine_t &mach = machines[m];

        std::string text = name->Text();
        text.erase(0, text.find_first_not_of(' '));
        text.erase(text.find_last_not_of(' ') + 1);
        if (!text.empty()) {
            bool found = strcasestr(mach.name, text.c_str()) != nullptr;
            for (int k = 0; !found && (k < 16) && (mach.aliases[k] != nullptr) && (mach.aliases[k][0] != '\0'); k++)
                found = strcasestr(mach.aliases[k], text.c_str()) != nullptr;
            if (!found)
                return false;
        }

        if ((type->Value(-1) != -1) && (machine_get_type(m) != type->Value(-1)))
            return false;
        if ((chipset->Value(-1) >= 0) && (mach.chipset != chipsets[chipset->Value(-1)]))
            return false;
        if (mach.ram.max < (static_cast<uint32_t>(atoi(ram->Text())) << 10))
            return false;
        if ((processors->Value(0) != 0) && (machine_max_cpus(m) != processors->Value(0)))
            return false;
        for (const TriCheckBox *flag : flags) {
            if (!flag->Matches(m))
                return false;
        }
        for (int d = 0; d < 4; d++) {
            const int32 want = device[d]->Value(-1);
            if ((want >= 0) && (DeviceOf(m, d) != devices[d][want]))
                return false;
        }
        return true;
    }

    void Update()
    {
        const int          selected = Selected();
        BList              items;
        int32              row = -1;
        std::vector<BListItem *> old;
        for (int32 i = 0; i < list->CountItems(); i++)
            old.push_back(list->ItemAt(i));
        list->MakeEmpty();
        for (BListItem *item : old)
            delete item;

        for (int m : available) {
            if (!Matches(m))
                continue;
            if (m == selected)
                row = items.CountItems();
            items.AddItem(new MachineItem(columns, m));
        }
        list->AddList(&items);
        if (row >= 0) {
            list->Select(row);
            list->ScrollToSelection();
        }
        select->SetEnabled(row >= 0);
        count->SetText(("Machines found: " + std::to_string(items.CountItems())).c_str());
    }

    int               *result;
    std::vector<float> columns;

    BTextControl              *name;
    Choice                    *type;
    Choice                    *chipset;
    BTextControl              *ram;
    Choice                    *processors;
    Choice                    *device[4]; /* video, sound, network, SCSI */
    std::vector<TriCheckBox *> flags;
    BListView                 *list;
    BStringView               *count;
    BButton                   *select;

    std::vector<int>              available;
    std::vector<uintptr_t>        chipsets;
    std::vector<const device_t *> devices[4];
};

int
haiku_machine_search(BWindow *parent)
{
    int result = -1;
    (new MachineSearchWindow(parent, &result))->Go();
    return result;
}
