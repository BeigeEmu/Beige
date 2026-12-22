/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Other peripherals Settings page
 *          (qt_settingsotherperipherals.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Button.h>
#include <CheckBox.h>
#include <GridView.h>
#include <GroupView.h>
#include <LayoutBuilder.h>
#include <TabView.h>

#include <cstdio>
#include <string>

#include "haiku_deviceconfig.hpp"
#include "haiku_icons.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_settings_pcmcia.hpp"
#include "haiku_settings_usb.hpp"

/* The core headers are not self-contained: keep this order (as in Qt). */
extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/mcamem.h>
#include <beige/isamem.h>
#include <beige/isarom.h>
#include <beige/isartc.h>
#include <beige/softpower.h>
#include <beige/timer.h>
#include <beige/io_board.h>
#include <beige/pci.h>
#include <beige/usb_next.h>
#include <beige/vid_capture.h>
}

/* The slot is added to the per-slot codes ('som0' + i ...). */
enum : uint32 {
    MSG_SO_RTC           = 'sort',
    MSG_SO_RTC_CFG       = 'sorc',
    MSG_SO_SOFTPOWER     = 'sosp',
    MSG_SO_SOFTPOWER_CFG = 'sosC',
    MSG_SO_MEM           = 'som0',
    MSG_SO_MEM_CFG       = 'soM0',
    MSG_SO_ROM           = 'sor0',
    MSG_SO_ROM_CFG       = 'soR0',
    MSG_SO_USB           = 'sou0',
    MSG_SO_IOBOARD       = 'soio',
    MSG_SO_IOBOARD_CFG   = 'soiC',
    MSG_SO_CAPTURE       = 'socp',
    MSG_SO_CAPTURE_CFG   = 'socC',
};

static bool
has_isa_or_sidecar_bus(int m)
{
    return machine_has_bus(m, MACHINE_BUS_ISA | MACHINE_BUS_SIDECAR) > 0;
}

/* Memory expansion: one shared set of slots, fed from the MCA board list
   (mcamem) on MCA machines and from the ISA one (isamem) otherwise. */
static const device_t *
memexp_device(int board, bool mca_bus)
{
    return mca_bus ? mcamem_get_device(board) : isamem_get_device(board);
}

static const char *
memexp_internal_name(int board, bool mca_bus)
{
    return mca_bus ? mcamem_get_internal_name(board) : isamem_get_internal_name(board);
}

class OtherPeripheralsPage;
static OtherPeripheralsPage *peripherals_page = nullptr;

/* What each arcade board is (Qt: ioBoardDescription()). */
static const char *
io_board_description(int board)
{
    switch (board) {
        case IO_BOARD_FUNWORLD:
            return "funworld Photo Play / I.G.O. I/O card (8255): six coins, four notes and the two door buttons. Configure "
                   "sets its I/O address.";
        case IO_BOARD_MERIT_XL:
            return "Merit Megatouch XL I/O board (CRT-500 Zeus): four coins, Operator Setup, Calibrate, the security key, the "
                   "CS4231A codec and the U12 ROM window. Configure picks the key dump, board ROM, battery RAM and DIP switches.";
        case IO_BOARD_MERIT_MAXX:
            return "Merit Megatouch MAXX I/O board (Millennium): four coins, Operator Setup, Calibrate, the security key and the "
                   "PC Card slots. Configure picks the key dump and DIP switches.";
        case IO_BOARD_DOLPHIN:
            return "Midway Dolphin I/O board (TouchMaster II), ISA at D0000h, IRQ 5: three coins, TEST, Calibrate, and the U9 "
                   "and Abyss security chips. Configure sets the DIP switches and whether the Abyss key is fitted.";
        default:
            return "No arcade I/O board.";
    }
}

/* --- Other peripherals (qt_settingsotherperipherals.cpp) --------------- */

class OtherPeripheralsPage : public SettingsPage {
public:
    OtherPeripheralsPage()
        : SettingsPage("Other peripherals")
        , machine_id(0)
        , rtc(new Choice("rtc", "ISA RTC:", MSG_SO_RTC))
        , rtc_button(new BButton("rtc_cfg", "Configure", new BMessage(MSG_SO_RTC_CFG)))
        , postcard(new BCheckBox("postcard", "POST card", nullptr))
        , softpower(new BCheckBox("softpower", "Software-initiated poweroff device (IBM 5140)",
                                  new BMessage(MSG_SO_SOFTPOWER)))
        , softpower_button(new BButton("softpower_cfg", "Configure", new BMessage(MSG_SO_SOFTPOWER_CFG)))
        , rtc_cfg_changed(false)
        , softpower_cfg_changed(false)
        , softpower_card_enabled(softpower_enabled > 0)
        , ioboard(new Choice("ioboard", "Arcade I/O board:", MSG_SO_IOBOARD))
        , ioboard_button(new BButton("ioboard_cfg", "Configure", new BMessage(MSG_SO_IOBOARD_CFG)))
        , ioboard_hint(settings_hint_view("ioboard_hint", 4))
        , capture(new Choice("capture", "Video capture card:", MSG_SO_CAPTURE))
        , capture_button(new BButton("capture_cfg", "Configure", new BMessage(MSG_SO_CAPTURE_CFG)))
        , capture_hint(settings_hint_view("capture_hint", 4))
        , usb_hint(settings_hint_view("usb_hint", 5))
        , pcmcia(create_pcmcia_tab())
        , ioboard_cfg_changed(false)
        , capture_cfg_changed(false)
    {
        char name[32];
        char label[32];

        /* General tab. */
        BGridView *general = new BGridView("General", B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<>(general)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddMenuField(rtc->field, 0, 0)
            .Add(rtc_button, 2, 0)
            .AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING, 0, 1, 3)
                .Add(postcard)
                .AddGlue()
            .End()
            .Add(softpower, 0, 2, 2)
            .Add(softpower_button, 2, 2)
            .AddGlue(0, 3, 3);
        general->GridLayout()->SetColumnWeight(1, 1.0f);

        /* Memory expansion and ROM card tabs. */
        BGridView *mem_view = new BGridView("ISA Memory Expansion", B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<> mem_builder(mem_view);
        mem_builder.SetInsets(B_USE_DEFAULT_SPACING);
        for (int i = 0; i < ISAMEM_MAX; i++) {
            snprintf(name, sizeof(name), "mem%i", i);
            snprintf(label, sizeof(label), "Card %i:", i + 1);
            mem[i] = new Choice(name, label, MSG_SO_MEM + i);
            snprintf(name, sizeof(name), "mem%i_cfg", i);
            mem_button[i]      = new BButton(name, "Configure", new BMessage(MSG_SO_MEM_CFG + i));
            mem_cfg_changed[i] = false;
            mem_builder.AddMenuField(mem[i]->field, 0, i).Add(mem_button[i], 2, i);
        }
        mem_builder.AddGlue(0, ISAMEM_MAX, 3);
        mem_view->GridLayout()->SetColumnWeight(1, 1.0f);

        BGridView *rom_view = new BGridView("ISA ROM Cards", B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<> rom_builder(rom_view);
        rom_builder.SetInsets(B_USE_DEFAULT_SPACING);
        for (int i = 0; i < ISAROM_MAX; i++) {
            snprintf(name, sizeof(name), "rom%i", i);
            snprintf(label, sizeof(label), "Card %i:", i + 1);
            rom[i] = new Choice(name, label, MSG_SO_ROM + i);
            snprintf(name, sizeof(name), "rom%i_cfg", i);
            rom_button[i]      = new BButton(name, "Configure", new BMessage(MSG_SO_ROM_CFG + i));
            rom_cfg_changed[i] = false;
            rom_builder.AddMenuField(rom[i]->field, 0, i).Add(rom_button[i], 2, i);
        }
        rom_builder.AddGlue(0, ISAROM_MAX, 3);
        rom_view->GridLayout()->SetColumnWeight(1, 1.0f);

        /* USB: the controller cards (what is on the ports is Ports > USB). */
        BGridView *usb_view = new BGridView("USB", B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<> usb_builder(usb_view);
        usb_builder.SetInsets(B_USE_DEFAULT_SPACING);
        for (int i = 0; i < USBN_CARDS; i++) {
            snprintf(name, sizeof(name), "usb%i", i);
            snprintf(label, sizeof(label), "Card %i:", i + 1);
            usb[i] = new Choice(name, label, MSG_SO_USB + i);
            usb_builder.AddMenuField(usb[i]->field, 0, i);
        }
        usb_builder.Add(usb_hint, 0, USBN_CARDS, 2).AddGlue(0, USBN_CARDS + 1, 2);
        usb_view->GridLayout()->SetColumnWeight(1, 1.0f);

        BGridView *arcade = new BGridView("Arcade IO", B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<>(arcade)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddMenuField(ioboard->field, 0, 0)
            .Add(ioboard_button, 2, 0)
            .Add(ioboard_hint, 0, 1, 3)
            .AddGlue(0, 2, 3)
            .SetColumnWeight(1, 1.0f);

        BGridView *capture_view = new BGridView("Capture", B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<>(capture_view)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddMenuField(capture->field, 0, 0)
            .Add(capture_button, 2, 0)
            .Add(capture_hint, 0, 1, 3)
            .AddGlue(0, 2, 3)
            .SetColumnWeight(1, 1.0f);
        peripherals_page = this;

        BTabView *tabs = new BTabView("tabs", B_WIDTH_FROM_LABEL);
        tabs->SetExplicitMinSize(BSize(600, B_SIZE_UNSET)); /* room for all the tabs */
        tabs->AddTab(usb_view, settings_icon_tab(usb_view, haiku_icon("usb")));
        tabs->AddTab(pcmcia, settings_icon_tab(pcmcia, haiku_icon("pcmcia")));
        tabs->AddTab(general, settings_icon_tab(general, haiku_icon("general_other_peripherals"), "ISA"));
        tabs->AddTab(mem_view, settings_icon_tab(mem_view, haiku_icon("isa_memory"), "Memory"));
        tabs->AddTab(rom_view, settings_icon_tab(rom_view, haiku_icon("isa_rom"), "ROM"));
        tabs->AddTab(arcade, settings_icon_tab(arcade, haiku_icon("other_peripherals")));
        tabs->AddTab(capture_view, settings_icon_tab(capture_view, haiku_icon("display")));

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(tabs);
    }

    ~OtherPeripheralsPage() override
    {
        peripherals_page = nullptr;
        delete rtc;
        delete ioboard;
        delete capture;
        for (Choice *c : usb)
            delete c;
        for (int i = 0; i < ISAMEM_MAX; i++)
            delete mem[i];
        for (int i = 0; i < ISAROM_MAX; i++)
            delete rom[i];
    }

    /* Like Qt, a machine change shows the saved values again (filtered for
       the new machine); only the soft power card choice is kept. */
    void MachineChanged(int m) override
    {
        machine_id = m;

        const bool has_isa          = (machine_has_bus(m, MACHINE_BUS_ISA) > 0);
        const bool has_isa_sidecar  = has_isa_or_sidecar_bus(m);
        const bool native_softpower = NativeSoftPower();

        softpower->SetEnabled(has_isa && !native_softpower);

        SetCheck(postcard, postcard_enabled > 0);
        /* Native power hardware must not overwrite the optional card
           preference. */
        SetCheck(softpower, native_softpower || (has_isa && softpower_card_enabled));

        /* ISA RTC cards. */
        rtc->Clear();
        for (int c = 0;; c++) {
            const device_t   *dev  = isartc_get_device(c);
            const std::string name = settings_device_name(dev, isartc_get_internal_name(c), 0);
            if (name.empty())
                break;
            if (device_is_valid(dev, m))
                rtc->Add(name.c_str(), c);
        }
        rtc->Select(isartc_type);
        rtc->SetEnabled(has_isa_sidecar);

        /* Memory expansion cards. */
        const bool mca_bus = (machine_has_bus(m, MACHINE_BUS_MCA) > 0);
        const bool isa_bus = !mca_bus && has_isa_sidecar;

        for (int i = 0; i < ISAMEM_MAX; i++)
            mem[i]->Clear();
        if (mca_bus || isa_bus) {
            for (int c = 0;; c++) {
                const device_t   *dev  = memexp_device(c, mca_bus);
                const std::string name = settings_device_name(dev, memexp_internal_name(c, mca_bus), 0);
                if (name.empty())
                    break;
                if (!device_available(dev) || !device_is_valid(dev, m))
                    continue;
                for (int i = 0; i < ISAMEM_MAX; i++)
                    mem[i]->Add(name.c_str(), c);
            }
        }
        for (int i = 0; i < ISAMEM_MAX; i++)
            mem[i]->Select(mca_bus ? mcamem_type[i] : isamem_type[i]);

        /* ISA ROM cards. */
        for (int i = 0; i < ISAROM_MAX; i++)
            rom[i]->Clear();
        for (int c = 0;; c++) {
            const device_t   *dev  = isarom_get_device(c);
            const std::string name = settings_device_name(dev, isarom_get_internal_name(c), 0);
            if (name.empty())
                break;
            if (!device_is_valid(dev, m))
                continue;
            for (int i = 0; i < ISAROM_MAX; i++)
                rom[i]->Add(name.c_str(), c);
        }
        for (int i = 0; i < ISAROM_MAX; i++)
            rom[i]->Select(isarom_type[i]);

        /* USB controller cards. */
        for (int c = 0; c < USBN_CARDS; c++) {
            const int cur = usb[c]->Count() ? usb[c]->Value(0) : usbn_card_get(c);
            usb[c]->Clear();
            for (int i = 0; i < usb_card_count(); i++)
                usb[c]->Add((i == 0) ? "None" : usb_card_get_name(i), i);
            usb[c]->Select(cur);
        }

        /* Arcade I/O board and video capture card, one each. */
        const int cur_board   = ioboard->Count() ? ioboard->Value(io_board_type) : io_board_type;
        const int cur_capture = capture->Count() ? capture->Value(capture_card_type) : capture_card_type;
        ioboard->Clear();
        for (int i = 0; i < IO_BOARD_COUNT; i++) {
            const device_t *dev = io_board_get_device(i);
            if (i == IO_BOARD_NONE)
                ioboard->Add("None", i);
            else if (device_is_valid(dev, m))
                ioboard->Add(settings_device_name(dev, io_board_get_internal_name(i), 0).c_str(), i);
        }
        ioboard->Select(cur_board);
        capture->Clear();
        for (int i = 0; i < CAPTURE_CARD_COUNT; i++) {
            const device_t *dev = capture_card_get_device(i);
            if (i == CAPTURE_CARD_NONE)
                capture->Add("None", i);
            else if (device_is_valid(dev, m))
                capture->Add(settings_device_name(dev, capture_card_get_internal_name(i), 0).c_str(), i);
        }
        capture->Select(cur_capture);

        pcmcia->MachineChanged(m);
        UpdateButtons();
    }

    int UsbCard(int i) const { return HasPci() ? usb[i]->Value(0) : 0; }

    bool NeedsReset() override { return CardsChanged() || pcmcia->NeedsReset(); }

    bool Handle(BMessage *message) override
    {
        const uint32 what = message->what;

        switch (what) {
            case MSG_SO_IOBOARD:
            case MSG_SO_CAPTURE:
            case MSG_SO_USB:
            case MSG_SO_USB + 1:
            case MSG_SO_USB + 2:
            case MSG_SO_USB + 3:
                UpdateButtons();
                return true;
            case MSG_SO_IOBOARD_CFG:
                ioboard_cfg_changed |= haiku_device_configure(Window(), io_board_get_device(ioboard->Value(0)));
                return true;
            case MSG_SO_CAPTURE_CFG:
                capture_cfg_changed |= haiku_device_configure(Window(), capture_card_get_device(capture->Value(0)));
                return true;
            case MSG_SO_RTC:
                UpdateButtons();
                return true;
            case MSG_SO_SOFTPOWER:
                if (OptionalSoftPower())
                    softpower_card_enabled = (softpower->Value() == B_CONTROL_ON);
                UpdateButtons();
                return true;
            case MSG_SO_RTC_CFG:
                rtc_cfg_changed |= haiku_device_configure(Window(), isartc_get_device(rtc->Value(0)));
                return true;
            case MSG_SO_SOFTPOWER_CFG:
                softpower_cfg_changed |= haiku_device_configure(Window(), &softpower_device);
                return true;
            default:
                break;
        }

        if (((what >= MSG_SO_MEM) && (what < MSG_SO_MEM + ISAMEM_MAX))
            || ((what >= MSG_SO_ROM) && (what < MSG_SO_ROM + ISAROM_MAX))) {
            UpdateButtons();
            return true;
        }
        if ((what >= MSG_SO_MEM_CFG) && (what < MSG_SO_MEM_CFG + ISAMEM_MAX)) {
            const int i = what - MSG_SO_MEM_CFG;
            mem_cfg_changed[i] |= haiku_device_configure(Window(), memexp_device(mem[i]->Value(0), McaBus()), i + 1);
            return true;
        }
        if ((what >= MSG_SO_ROM_CFG) && (what < MSG_SO_ROM_CFG + ISAROM_MAX)) {
            const int i = what - MSG_SO_ROM_CFG;
            rom_cfg_changed[i] |= haiku_device_configure(Window(), isarom_get_device(rom[i]->Value(0)), i + 1);
            return true;
        }
        return pcmcia->Handle(message);
    }

    bool Changed() override { return CardsChanged() || pcmcia->Changed(); }

    bool CardsChanged()
    {
        bool changed = false;

        for (int c = 0; c < USBN_CARDS; c++)
            changed |= (usbn_card_get(c) != UsbCard(c));
        changed |= (io_board_type != IoBoard()) || ioboard_cfg_changed;
        changed |= (capture_card_type != Capture()) || capture_cfg_changed;

        changed |= (isartc_type != rtc->Value(isartc_type)) || rtc_cfg_changed;
        changed |= (postcard_enabled != Checked(postcard));
        changed |= (softpower_enabled != (softpower_card_enabled ? 1 : 0)) || softpower_cfg_changed;

        const bool mca_bus = McaBus();
        if (mca_bus || has_isa_or_sidecar_bus(machine_id)) {
            for (int i = 0; i < ISAMEM_MAX; i++) {
                const int cur = mca_bus ? mcamem_type[i] : isamem_type[i];
                changed |= (cur != mem[i]->Value(cur)) || mem_cfg_changed[i];
            }
        }

        for (int i = 0; i < ISAROM_MAX; i++)
            changed |= (isarom_type[i] != rom[i]->Value(isarom_type[i])) || rom_cfg_changed[i];

        return changed;
    }

    void Save() override
    {
        pcmcia->Save();
        if (settings_saving_soft())
            return;

        for (int c = 0; c < USBN_CARDS; c++)
            usbn_card_set(c, UsbCard(c));
        io_board_type     = IoBoard();
        capture_card_type = Capture();
        isartc_type            = rtc->Value(isartc_type);
        postcard_enabled       = Checked(postcard);
        softpower_enabled      = softpower_card_enabled ? 1 : 0;

        /* Write the active memory board family and clear the other one. */
        const bool mca_bus = McaBus();
        const bool isa_bus = !mca_bus && has_isa_or_sidecar_bus(machine_id);
        for (int i = 0; i < ISAMEM_MAX; i++) {
            const int val = (mca_bus || isa_bus) ? mem[i]->Value(0) : 0;
            if (mca_bus) {
                mcamem_type[i] = val;
                isamem_type[i] = 0;
            } else {
                isamem_type[i] = val;
                mcamem_type[i] = 0;
            }
        }

        for (int i = 0; i < ISAROM_MAX; i++)
            isarom_type[i] = rom[i]->Value(isarom_type[i]);
    }

private:
    static void SetCheck(BCheckBox *box, bool on) { box->SetValue(on ? B_CONTROL_ON : B_CONTROL_OFF); }
    static int  Checked(const BCheckBox *box) { return (box->Value() == B_CONTROL_ON) ? 1 : 0; }

    bool HasPci() const { return machine_has_bus(machine_id, MACHINE_BUS_PCI) > 0; }
    bool HasCaptureSlot() const { return HasPci() || (machine_has_bus(machine_id, MACHINE_BUS_ISA16) > 0); }
    int  IoBoard() const { return has_isa_or_sidecar_bus(machine_id) ? ioboard->Value(IO_BOARD_NONE) : IO_BOARD_NONE; }
    int  Capture() const { return HasCaptureSlot() ? capture->Value(CAPTURE_CARD_NONE) : CAPTURE_CARD_NONE; }

    /* Qt: updateUSBHint(). As many cards as free PCI slots: known for the
       machine that ran last, else all four. */
    void UpdateUsb()
    {
        const bool  pci   = HasPci();
        int         allow = USBN_CARDS;
        std::string slots;

        if (pci && (machine_id == machine) && (pci_get_normal_slots() > 0)) {
            int ours = 0;
            for (int c = 0; c < USBN_CARDS; c++)
                ours += (usbn_card_get(c) > 0);
            const int others = pci_get_normal_cards() - ours;
            const int left   = pci_get_normal_slots() - ((others > 0) ? others : 0);
            allow            = (left < 0) ? 0 : ((left > USBN_CARDS) ? USBN_CARDS : left);
            slots            = "This board has " + std::to_string(pci_get_normal_slots()) + " PCI slots, " + std::to_string(allow)
                + " of them free for USB cards (as the machine was last started).";
        } else if (pci)
            slots = "Up to four cards; how many PCI slots this board has free is known once it has run.";

        for (int c = 0; c < USBN_CARDS; c++)
            usb[c]->SetEnabled(pci && ((c < allow) || (usb[c]->Value(0) > 0)));

        std::string text;
        if (!pci)
            text = "A USB controller card is a PCI card, and this machine has no PCI slot. Choose a machine with PCI slots on "
                   "the Machine page to fit one.";
        else if (haiku_usb_onboard(machine_id))
            text = "This motherboard has its own USB controller; each card adds two more ports beside it. What is plugged into "
                   "each port is chosen in Ports > USB. " + slots;
        else
            text = "Each card has two ports; what is plugged into them is chosen in Ports > USB. " + slots;
        if (!usbn_host_available())
            text += " This build has no USB passthrough, so devices on the host cannot be connected.";
        usb_hint->SetText(text.c_str());
    }

    void UpdateCards()
    {
        const bool isa   = has_isa_or_sidecar_bus(machine_id);
        const int  board = ioboard->Value(IO_BOARD_NONE);
        const int  card  = capture->Value(CAPTURE_CARD_NONE);

        UpdateUsb();
        ioboard->SetEnabled(isa);
        ioboard_button->SetEnabled(isa && (board != IO_BOARD_NONE) && io_board_has_config(board));
        ioboard_hint->SetText(isa ? io_board_description(board)
                                  : "The arcade I/O boards are ISA cards, and this machine has no ISA slot. Choose a machine "
                                    "with ISA slots on the Machine page to fit one.");
        capture->SetEnabled(HasCaptureSlot());
        capture_button->SetEnabled(HasCaptureSlot() && (card != CAPTURE_CARD_NONE) && capture_card_has_config(card));
        capture_hint->SetText(HasCaptureSlot()
                                  ? "A TV capture card, without a tuner. Configure picks what its video input sees."
                                  : "A video capture card is a PCI or 16-bit ISA card, and this machine has neither slot.");
    }

    bool McaBus() const { return machine_has_bus(machine_id, MACHINE_BUS_MCA) > 0; }
    bool NativeSoftPower() const { return machines[machine_id].init == machine_ibm5140_init; }
    bool OptionalSoftPower() const
    {
        return !NativeSoftPower() && (machine_has_bus(machine_id, MACHINE_BUS_ISA) > 0);
    }

    /* Configure follows the selected device / checked box (Qt's
       on_comboBox*_currentIndexChanged and on_checkBox*_stateChanged). */
    void UpdateButtons()
    {
        const bool has_isa_sidecar = has_isa_or_sidecar_bus(machine_id);
        const bool mca_bus         = McaBus();

        UpdateCards();

        const int rtc_cur = rtc->Value(0);
        rtc_button->SetEnabled((rtc_cur != 0) && haiku_device_has_config(isartc_get_device(rtc_cur)) && has_isa_sidecar);
        softpower_button->SetEnabled(OptionalSoftPower() && (softpower->Value() == B_CONTROL_ON));

        for (int i = 0; i < ISAMEM_MAX; i++) {
            const device_t *dev = (mem[i]->Count() > 0) ? memexp_device(mem[i]->Value(0), mca_bus) : nullptr;
            mem_button[i]->SetEnabled((dev != nullptr) && device_is_valid(dev, machine_id) && haiku_device_has_config(dev));
        }
        for (int i = 0; i < ISAROM_MAX; i++) {
            const int cur = rom[i]->Value(0);
            rom_button[i]->SetEnabled((cur != 0) && haiku_device_has_config(isarom_get_device(cur)) && has_isa_sidecar);
        }
    }

    int        machine_id;
    Choice    *rtc;
    BButton   *rtc_button;
    BCheckBox *postcard;
    BCheckBox *softpower;
    BButton   *softpower_button;
    Choice    *mem[ISAMEM_MAX];
    BButton   *mem_button[ISAMEM_MAX];
    Choice    *rom[ISAROM_MAX];
    BButton   *rom_button[ISAROM_MAX];
    bool       rtc_cfg_changed;
    bool       softpower_cfg_changed;
    bool       softpower_card_enabled;
    Choice    *ioboard;
    BButton   *ioboard_button;
    BTextView *ioboard_hint;
    Choice    *capture;
    BButton   *capture_button;
    BTextView *capture_hint;
    Choice    *usb[USBN_CARDS];
    BTextView *usb_hint;
    SettingsPage *pcmcia;
    bool       ioboard_cfg_changed;
    bool       capture_cfg_changed;
    bool       mem_cfg_changed[ISAMEM_MAX];
    bool       rom_cfg_changed[ISAROM_MAX];
};

int
settings_usb_card(int i)
{
    return (peripherals_page != nullptr) ? peripherals_page->UsbCard(i) : usbn_card_get(i);
}

SettingsPage *
create_other_peripherals_page()
{
    return new OtherPeripheralsPage();
}
