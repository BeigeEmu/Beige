/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the CGA composite settings
 *          (qt_cgasettingsdialog.cpp) and bus devices (qt_busdevicelist.cpp)
 *          dialogs.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Button.h>
#include <LayoutBuilder.h>
#include <ListItem.h>
#include <ListView.h>
#include <ScrollView.h>
#include <Slider.h>
#include <StringView.h>
#include <Window.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "haiku_dialogs.hpp"
#include "haiku_tooldialogs.hpp"

/* The core headers are not self-contained: keep this order. */
extern "C" {
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/plat.h>
#include <beige/video.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/pci.h>
#include <beige/eisa.h>
#include <beige/mca.h>
#include "haiku_runctl.hpp"
#include <beige/vid_cga_comp.h>
}

/* ------------------------------------------------------------- modality */

/* A window that releases a semaphore when it goes away, so its creator can
   wait for it with haiku_run_modal() (as in haiku_dialogs.cpp). */
class ToolModalWindow : public BWindow {
public:
    ToolModalWindow(BWindow *parent, const char *title)
        : BWindow(BRect(0, 0, 100, 100), title, B_TITLED_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL,
                  B_NOT_ZOOMABLE | B_NOT_RESIZABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS
                      | B_CLOSE_ON_ESCAPE)
        , done(create_sem(0, "Beige modal dialog"))
        , parent(parent)
    {
        haiku_set_modal_parent(this, parent);
    }

    ~ToolModalWindow() override { release_sem(done); }

    void Go()
    {
        if (parent != nullptr)
            CenterIn(parent->Frame());
        haiku_run_modal(this, parent, done);
    }

protected:
    sem_id   done;
    BWindow *parent;
};

enum : uint32 {
    MSG_TD_OK     = 'tdok',
    MSG_TD_SELECTED = 'tdse',
    MSG_TD_DOWNLOAD = 'tddl',
    MSG_TD_CANCEL = 'tdcn',
    MSG_TD_RESET  = 'tdrs',
    MSG_TD_SLIDER = 'tdsl',
};

/* --------------------------------------------------- CGA composite settings */

class CGASettingsWindow : public ToolModalWindow {
public:
    explicit CGASettingsWindow(BWindow *parent)
        : ToolModalWindow(parent, "CGA composite settings")
        , cga_hue(vid_cga_comp_hue)
        , cga_saturation(vid_cga_comp_saturation)
        , cga_brightness(vid_cga_comp_brightness)
        , cga_contrast(vid_cga_comp_contrast)
        , cga_sharpness(vid_cga_comp_sharpness)
        , accepted(false)
    {
        /* The ranges of Qt's .ui file. */
        hue        = NewSlider("hue", "Hue", -360, 360, vid_cga_comp_hue);
        saturation = NewSlider("saturation", "Saturation", 0, 360, vid_cga_comp_saturation);
        brightness = NewSlider("brightness", "Brightness", -100, 100, vid_cga_comp_brightness);
        contrast   = NewSlider("contrast", "Contrast", 0, 360, vid_cga_comp_contrast);
        sharpness  = NewSlider("sharpness", "Sharpness", -50, 50, vid_cga_comp_sharpness);

        BButton *ok = new BButton("ok", "OK", new BMessage(MSG_TD_OK));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(hue)
            .Add(saturation)
            .Add(brightness)
            .Add(contrast)
            .Add(sharpness)
            .AddGroup(B_HORIZONTAL)
                .Add(new BButton("reset", "Reset", new BMessage(MSG_TD_RESET)))
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(MSG_TD_CANCEL)))
                .Add(ok)
            .End();
        SetDefaultButton(ok);
    }

    /* Qt's on_buttonBox_accepted() / on_buttonBox_rejected(); closing the
       window any other way is a Cancel. */
    ~CGASettingsWindow() override
    {
        if (accepted) {
            vid_cga_comp_hue        = hue->Value();
            vid_cga_comp_saturation = saturation->Value();
            vid_cga_comp_brightness = brightness->Value();
            vid_cga_comp_contrast   = contrast->Value();
            vid_cga_comp_sharpness  = sharpness->Value();
        } else {
            vid_cga_comp_hue        = cga_hue;
            vid_cga_comp_saturation = cga_saturation;
            vid_cga_comp_brightness = cga_brightness;
            vid_cga_comp_contrast   = cga_contrast;
            vid_cga_comp_sharpness  = cga_sharpness;
        }
        cga_comp_reload(vid_cga_comp_brightness, vid_cga_comp_saturation, vid_cga_comp_sharpness, vid_cga_comp_hue,
                        vid_cga_comp_contrast);
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_TD_SLIDER:
                UpdateDisplay();
                break;
            case MSG_TD_RESET:
                hue->SetValue(0);
                saturation->SetValue(100);
                brightness->SetValue(0);
                contrast->SetValue(100);
                sharpness->SetValue(0);
                UpdateDisplay();
                break;
            case MSG_TD_OK:
                accepted = true;
                Quit();
                break;
            case MSG_TD_CANCEL:
                Quit();
                break;
            default:
                ToolModalWindow::MessageReceived(message);
                break;
        }
    }

private:
    static BSlider *NewSlider(const char *name, const char *label, int32 min, int32 max, int32 value)
    {
        BSlider *slider = new BSlider(name, label, new BMessage(MSG_TD_SLIDER), min, max, B_HORIZONTAL);
        slider->SetModificationMessage(new BMessage(MSG_TD_SLIDER));
        slider->SetValue(value);
        slider->SetExplicitMinSize(BSize(320, B_SIZE_UNSET));
        char min_text[16];
        char max_text[16];
        snprintf(min_text, sizeof(min_text), "%i", static_cast<int>(min));
        snprintf(max_text, sizeof(max_text), "%i", static_cast<int>(max));
        slider->SetLimitLabels(min_text, max_text);
        return slider;
    }

    /* Qt's updateDisplay(): the picture follows the sliders. */
    void UpdateDisplay()
    {
        cga_comp_reload(brightness->Value(), saturation->Value(), sharpness->Value(), hue->Value(),
                        contrast->Value());
    }

    BSlider *hue;
    BSlider *saturation;
    BSlider *brightness;
    BSlider *contrast;
    BSlider *sharpness;
    int      cga_hue;
    int      cga_saturation;
    int      cga_brightness;
    int      cga_contrast;
    int      cga_sharpness;
    bool     accepted;
};

/* Like MainWindow::on_actionCGA_composite_settings_triggered() in Qt: the
   dialog doesn't auto-pause (isNonPause there), so the changes can be seen
   live, and the configuration is saved whatever the outcome. */
void
haiku_cga_settings_dialog(BWindow *parent)
{
    (new CGASettingsWindow(parent))->Go();
    config_save();
}

/* ------------------------------------------------------------ bus devices */

static const char *
pci_type_name(uint8_t type)
{
    switch (type) {
        case PCI_CARD_NORTHBRIDGE:
            return "Host bridge";
        case PCI_CARD_NORTHBRIDGE_SEC:
            return "Second host bridge";
        case PCI_CARD_AGPBRIDGE:
            return "AGP bridge";
        case PCI_CARD_SOUTHBRIDGE:
            return "ISA/LPC bridge";
        case PCI_CARD_SOUTHBRIDGE_IDE:
            return "IDE controller";
        case PCI_CARD_SOUTHBRIDGE_PMU:
            return "Power management";
        case PCI_CARD_SOUTHBRIDGE_USB:
            return "USB controller";
        case PCI_CARD_AGP:
            return "AGP card";
        case PCI_CARD_NORMAL:
            return "Add-in card";
        case PCI_CARD_VIDEO:
            return "Video card";
        case PCI_CARD_HANGUL:
            return "Hangul card";
        case PCI_CARD_IDE:
            return "IDE card";
        case PCI_CARD_SCSI:
            return "SCSI card";
        case PCI_CARD_SOUND:
            return "Sound card";
        case PCI_CARD_MODEM:
            return "Modem";
        case PCI_CARD_NETWORK:
            return "Network card";
        case PCI_CARD_UART:
            return "Serial card";
        case PCI_CARD_USB:
            return "USB card";
        case PCI_CARD_BRIDGE:
            return "PCI bridge";
        default:
            return "Unknown";
    }
}

/* A device: the bus name in bold, then the rest of the line; `url` is the
   page its configuration file can be downloaded from (MCA and EISA). */
class BusItem : public BListItem {
public:
    BusItem(const char *bus, const std::string &text, const std::string &url = std::string())
        : bus(std::string(bus) + ": ")
        , text(text)
        , url(url)
    {
    }

    void Update(BView *owner, const BFont *font) override
    {
        BListItem::Update(owner, font);
        SetWidth(LineWidth(font) + 12);
    }

    void DrawItem(BView *owner, BRect frame, bool complete) override
    {
        BFont       font;
        font_height fh;

        owner->GetFont(&font);
        font.GetHeight(&fh);
        if (IsSelected() || complete) {
            owner->SetHighColor(ui_color(IsSelected() ? B_LIST_SELECTED_BACKGROUND_COLOR : B_LIST_BACKGROUND_COLOR));
            owner->FillRect(frame);
        }
        owner->SetLowUIColor(IsSelected() ? B_LIST_SELECTED_BACKGROUND_COLOR : B_LIST_BACKGROUND_COLOR);
        owner->SetHighUIColor(IsSelected() ? B_LIST_SELECTED_ITEM_TEXT_COLOR : B_LIST_ITEM_TEXT_COLOR,
                              IsEnabled() ? B_NO_TINT : B_DISABLED_LABEL_TINT);
        owner->MovePenTo(frame.left + 5, frame.top + ceilf(fh.ascent) + ceilf(fh.leading / 2));
        BFont bold(be_bold_font);
        bold.SetSize(font.Size());
        owner->SetFont(&bold);
        owner->DrawString(bus.c_str());
        owner->SetFont(&font);
        owner->DrawString(text.c_str());
    }

    float LineWidth(const BFont *font) const
    {
        BFont bold(be_bold_font);
        bold.SetSize(font->Size());
        return bold.StringWidth(bus.c_str()) + font->StringWidth(text.c_str());
    }

    const std::string bus;
    const std::string text;
    const std::string url;
};

/* Where an interrupt pin of the card in a slot goes; empty when the slot
   does not say. */
static std::string
pci_pin_target(int slot, uint8_t pin, uint8_t routing)
{
    if (routing == 0x00)
        return std::string();
    if (routing >= PCI_DIRQ_BASE)
        return "IRQ " + std::to_string(routing & 0x0f) + " (direct)";
    if (routing >= PCI_IIRQ_BASE)
        return "chipset internal PIRQ";
    if (routing <= PCI_IRQS_NUM) {
        const std::string pirq = std::string("PIRQ ") + static_cast<char>('A' + (routing - 1));
        const uint8_t     irq  = pci_get_irq_line(slot, PCI_INTA + pin);

        return (irq == 0xff) ? (pirq + " (not routed)") : (pirq + " \xE2\x86\x92 IRQ " + std::to_string(irq));
    }
    return std::string();
}

static void
add_pci_devices(BListView *list)
{
    for (int i = 0; i < pci_get_nr_slots(); i++) {
        uint8_t bus;
        uint8_t dev;
        uint8_t type;
        uint8_t irq_routing[PCI_INT_PINS_NUM];

        if (!pci_get_slot_info(i, &bus, &dev, &type, irq_routing, nullptr, nullptr))
            continue;

        /* The device may know its own name; add-in slots are numbered as
           printed on the board. */
        const char       *device_name = pci_get_slot_device_name(i);
        const uint8_t     number      = pci_get_slot_number(i);
        const std::string location    = number ? ("Slot " + std::to_string(number)) : std::string("Onboard");
        const int         functions   = (pci_get_slot_config(i, 0, 0x0e) & 0x80) ? 8 : 1;

        for (int func = 0; func < functions; func++) {
            const uint16_t vendor = pci_get_slot_config(i, func, 0x00) | (pci_get_slot_config(i, func, 0x01) << 8);
            const uint16_t device = pci_get_slot_config(i, func, 0x02) | (pci_get_slot_config(i, func, 0x03) << 8);
            char           ids[64];

            if ((func > 0) && (vendor == 0xffff))
                continue;
            snprintf(ids, sizeof(ids), " (%02X:%02X.%d): %04X:%04X (", bus, dev, func, vendor, device);
            std::string line = location + ids + ((device_name != nullptr) ? device_name : pci_type_name(type)) + ")";

            const uint8_t pin = pci_get_slot_config(i, func, 0x3d);
            if ((pin >= 1) && (pin <= PCI_INT_PINS_NUM)) {
                const std::string target = pci_pin_target(i, pin - 1, irq_routing[pin - 1]);
                line += std::string("    INT") + static_cast<char>('A' + pin - 1);
                if (!target.empty())
                    line += " \xE2\x86\x92 " + target;
            }
            list->AddItem(new BusItem("PCI", line));
        }
    }
}

static void
add_mca_devices(BListView *list)
{
    for (int i = 0; i < mca_get_nr_cards(); i++) {
        const uint32_t id = mca_read_index(0x00, i) | (mca_read_index(0x01, i) << 8);
        char           hex[8];
        if (id == 0xffff)
            continue;
        snprintf(hex, sizeof(hex), "%04X", static_cast<unsigned>(id & 0xffff));
        list->AddItem(new BusItem("MCA", "Slot " + std::to_string(i + 1) + ": 0x" + hex + " (@" + hex + ".ADF)",
                                  std::string("https://www.ardent-tool.com/adapters/ADF.html#:~:text=@") + hex + ".ADF,-%2D"));
    }
}

static void
add_eisa_devices(BListView *list)
{
    const uint8_t nr = eisa_slots_present();

    for (int slot = 0; (nr > 0) && (slot <= nr); slot++) {
        uint8_t id[4];
        char    text[8];

        if (!eisa_slot_occupied(static_cast<uint8_t>(slot)))
            continue;
        for (int i = 0; i < 4; i++)
            id[i] = eisa_slot_id(static_cast<uint8_t>(slot), static_cast<uint8_t>(i));
        eisa_id_string(id, text);
        list->AddItem(new BusItem("EISA", ((slot == 0) ? std::string("System board") : ("Slot " + std::to_string(slot)))
                                              + ": " + text + " (!" + text + ".CFG)",
                                  std::string("http://web.archive.org/web/20250402190137/http://66.113.161.23/~mR_Slug/EISA/"
                                              "#:~:text=EISA%3A-,") + text));
    }
}

class BusDevicesWindow : public ToolModalWindow {
public:
    explicit BusDevicesWindow(BWindow *parent)
        : ToolModalWindow(parent, "Bus devices")
        , list(new BListView("devices", B_SINGLE_SELECTION_LIST))
        , download(new BButton("download", "Download configuration file" B_UTF8_ELLIPSIS, new BMessage(MSG_TD_DOWNLOAD)))
    {
        static const struct {
            uintptr_t   flag;
            const char *name;
            void        (*add)(BListView *list);
        } buses[] = {
            { MACHINE_BUS_PCI,  "PCI",  add_pci_devices  },
            { MACHINE_BUS_MCA,  "MCA",  add_mca_devices  },
            { MACHINE_BUS_EISA, "EISA", add_eisa_devices },
        };

        startblit();
        for (const auto &bus : buses) {
            if (!machine_has_bus(machine, bus.flag))
                continue;
            const int32 first = list->CountItems();
            bus.add(list);
            if (list->CountItems() == first) {
                BusItem *none = new BusItem(bus.name, "No devices.");
                none->SetEnabled(false);
                list->AddItem(none);
            }
        }
        endblit();

        /* As wide as the longest line, as tall as the list, within reason. */
        float width = 360;
        for (int32 i = 0; i < list->CountItems(); i++)
            width = std::max(width, static_cast<BusItem *>(list->ItemAt(i))->LineWidth(be_plain_font) + 40);
        const float  line   = be_plain_font->Size() * 1.6f;
        const float  height = std::min(std::max(line * list->CountItems(), 160.0f), 420.0f);
        BScrollView *scroll = new BScrollView("devices_scroll", list, 0, false, true);
        scroll->SetExplicitMinSize(BSize(std::min(width, 900.0f), height));

        list->SetSelectionMessage(new BMessage(MSG_TD_SELECTED));
        download->SetEnabled(false);
        BButton *ok = new BButton("ok", "OK", new BMessage(MSG_TD_OK));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(scroll, 1)
            .AddGroup(B_HORIZONTAL)
                .Add(download)
                .AddGlue()
                .Add(ok)
            .End();
        list->SetTarget(this);
        SetDefaultButton(ok);
    }

    void MessageReceived(BMessage *message) override
    {
        const auto *item = static_cast<BusItem *>(list->ItemAt(list->CurrentSelection()));

        switch (message->what) {
            case MSG_TD_OK:
                Quit();
                break;
            case MSG_TD_SELECTED:
                download->SetEnabled((item != nullptr) && !item->url.empty());
                break;
            case MSG_TD_DOWNLOAD:
                if ((item != nullptr) && !item->url.empty())
                    haiku_open_url(item->url.c_str());
                break;
            default:
                ToolModalWindow::MessageReceived(message);
                break;
        }
    }

private:
    BListView *list;
    BButton   *download;
};

/* Like MainWindow::on_actionBus_devices_triggered() in Qt; a dialog over
   the main window pauses the emulation when "Auto-pause on dialog boxes"
   is set (MainWindow::eventFilter() there). */
void
haiku_bus_devices_dialog(BWindow *parent)
{
    if (do_auto_dialog_pause > 0)
        runctl_pause(RUN_PAUSE_DIALOG);
    (new BusDevicesWindow(parent))->Go();
    runctl_resume(RUN_PAUSE_DIALOG);
}
