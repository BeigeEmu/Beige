/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Display Settings page (qt_settingsdisplay.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Alert.h>
#include <Box.h>
#include <Button.h>
#include <CheckBox.h>
#include <Directory.h>
#include <Entry.h>
#include <FilePanel.h>
#include <GroupView.h>
#include <GridView.h>
#include <GroupView.h>
#include <LayoutBuilder.h>
#include <Path.h>
#include <RadioButton.h>
#include <StringView.h>
#include <TabView.h>
#include <TextControl.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include "haiku_deviceconfig.hpp"
#include "haiku_settings.hpp"
#include "haiku_icons.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_settings_display.hpp"
#include "haiku_speedlight.hpp"

/* The core headers are not self-contained: keep this order (as in Qt). */
extern "C" {
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/plat.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/video.h>
#include <beige/vid_ega.h>
#include <beige/vid_8514a_device.h>
#include <beige/vid_xga_device.h>
#include <beige/vid_ps55da2.h>
#include <beige/vid_ddc.h>
#include <beige/vid_pc98_wab.h>
#include <beige/version.h>
}

enum : uint32 {
    MSG_VIDEO           = 'sdv0', /* the slot is added */
    MSG_VIDEO_CFG       = 'sdc0', /* the slot is added */
    MSG_WAB             = 'sdwb',
    MSG_WAB_CFG         = 'sdwC',
    MSG_VOODOO          = 'sdvo',
    MSG_VOODOO_CFG      = 'sdvC',
    MSG_8514            = 'sd85',
    MSG_8514_CFG        = 'sd8C',
    MSG_XGA             = 'sdxg',
    MSG_XGA_CFG         = 'sdxC',
    MSG_DA2             = 'sdda',
    MSG_DA2_CFG         = 'sddC',
    MSG_POWERVR         = 'sdpv',
    MSG_POWERVR_CFG     = 'sdpC',
    MSG_EDID_MODE       = 'sdem',
    MSG_EDID_PATH       = 'sdep',
    MSG_EDID_BROWSE     = 'sdeb',
    MSG_EDID_CHOSEN     = 'sdef',
    MSG_EDID_EXPORT     = 'sdex',
    MSG_EDID_EXPORT_TO  = 'sdeX',
};

/* Qt matches the video card's name against 3dfx|voodoo|banshee|raven. */
static bool
is_voodoo_name(const std::string &name)
{
    std::string lower = name;
    for (char &c : lower)
        c = (char) tolower((unsigned char) c);
    for (const char *word : { "3dfx", "voodoo", "banshee", "raven" }) {
        if (lower.find(word) != std::string::npos)
            return true;
    }
    return false;
}

/* The path a file panel's message names: "refs" from an open panel,
   "directory" and "name" from a save panel. Empty if none. */
static std::string
panel_path(BMessage *message)
{
    entry_ref   ref;
    const char *name = nullptr;
    BPath       path;

    if (message->FindRef("refs", &ref) == B_OK)
        path.SetTo(&ref);
    else if ((message->FindRef("directory", &ref) == B_OK) && (message->FindString("name", &name) == B_OK)) {
        BDirectory dir(&ref);
        path.SetTo(&dir, name);
    } else
        return "";

    return (path.InitCheck() == B_OK) ? path.Path() : "";
}

static void
lightpen_check_name(int card, bool &usable)
{
    const char *name = video_get_internal_name(card);
    if ((name != nullptr) && (!strcmp(name, "cga") || !strcmp(name, "plantronics")))
        usable = true;
}

/* A video card for the speed light, with its options as configured. */
static void
speed_add(const device_t *device, int instance, speed_machine_t &m)
{
    if ((device == nullptr) || (device->internal_name == nullptr) || (m.query.videos >= HOSTSPEED_VIDEO_MAX))
        return;

    hostspeed_video_t &v = m.query.video[m.query.videos];
    device_context_t   context;

    v      = {};
    v.name = device->internal_name;
    device_set_context(&context, device, instance);
    for (auto *option = device->config; (option != nullptr) && (option->type != CONFIG_END); ++option) {
        if (option->name == nullptr)
            continue;
        if (!strcmp(option->name, "gpu_raster")) {
            v.has_3d = 1;
            v.gpu    = config_get_int(context.name, option->name, option->default_int);
        } else if ((device == &voodoo_device) && !strcmp(option->name, "type")) {
            const std::string board = config_get_string(context.name, option->name,
                                                        const_cast<char *>(option->default_string));
            v.type = ((board.size() >= 2) && (board.compare(board.size() - 2, 2, "_2") == 0)) ? 2 : 0;
        }
    }
    m.video_names[m.query.videos] = settings_device_name(device, device->internal_name, 0);
    m.query.videos++;
}

/* --- Display (qt_settingsdisplay.cpp) --------------------------------- */

class DisplayPage;
static DisplayPage *display_page = nullptr;

class DisplayPage : public SettingsPage {
public:
    DisplayPage()
        : SettingsPage("Display")
        , voodoo(new BCheckBox("voodoo", "Voodoo 1 or 2 Graphics", new BMessage(MSG_VOODOO)))
        , voodoo_cfg(new BButton("voodoo_cfg", "Configure", new BMessage(MSG_VOODOO_CFG)))
        , ibm8514(new BCheckBox("8514", "IBM 8514/A Graphics", new BMessage(MSG_8514)))
        , ibm8514_cfg(new BButton("8514_cfg", "Configure", new BMessage(MSG_8514_CFG)))
        , xga(new BCheckBox("xga", "XGA Graphics", new BMessage(MSG_XGA)))
        , xga_cfg(new BButton("xga_cfg", "Configure", new BMessage(MSG_XGA_CFG)))
        , da2(new BCheckBox("da2", "IBM PS/55 Display Adapter Graphics", new BMessage(MSG_DA2)))
        , da2_cfg(new BButton("da2_cfg", "Configure", new BMessage(MSG_DA2_CFG)))
        , powervr(new BCheckBox("powervr", "PowerVR PCX1/PCX2 Graphics", new BMessage(MSG_POWERVR)))
        , powervr_cfg(new BButton("powervr_cfg", "Configure", new BMessage(MSG_POWERVR_CFG)))
        , wab(new BCheckBox("wab", "PC-98 Window Accelerator Board", new BMessage(MSG_WAB)))
        , wab_cfg(new BButton("wab_cfg", "Configure", new BMessage(MSG_WAB_CFG)))
        , screen_type(new Choice("screen_type", "VGA screen type:", MSG_SETTINGS_IGNORE))
        , conversion(new Choice("conversion", "Grayscale conversion type:", MSG_SETTINGS_IGNORE))
        , edid_default(new BRadioButton("edid_default", "Default", new BMessage(MSG_EDID_MODE)))
        , edid_export(new BButton("edid_export", "Export" B_UTF8_ELLIPSIS, new BMessage(MSG_EDID_EXPORT)))
        , edid_custom(new BRadioButton("edid_custom", "Custom" B_UTF8_ELLIPSIS, new BMessage(MSG_EDID_MODE)))
        , edid_path(new BTextControl("edid_path", nullptr, "", new BMessage(MSG_EDID_PATH)))
        , edid_browse(new BButton("edid_browse", "Browse" B_UTF8_ELLIPSIS, new BMessage(MSG_EDID_BROWSE)))
        , overscan(new BCheckBox("overscan", "Overscan", new BMessage(MSG_SETTINGS_IGNORE)))
        , inverted(new BCheckBox("inverted", "Inverted VGA monitor", new BMessage(MSG_SETTINGS_IGNORE)))
        , no_doubling(new BCheckBox("no_doubling", "Disable pixel and line doubling", new BMessage(MSG_SETTINGS_IGNORE)))
        , contrast(new BCheckBox("contrast", "Change contrast for monochrome display",
                                 new BMessage(MSG_SETTINGS_IGNORE)))
    {
        for (int i = 0; i < GFXCARD_MAX; i++) {
            char name[16];
            char label[16];
            snprintf(name, sizeof(name), "video%i", i);
            snprintf(label, sizeof(label), (i == 0) ? "Video:" : "Video #%i:", i + 1);
            video[i]               = new Choice(name, label, MSG_VIDEO + i);
            video_cfg[i]           = new BButton("video_cfg", "Configure", new BMessage(MSG_VIDEO_CFG + i));
            video_card[i]          = gfxcard[i];
            gfxcard_cfg_changed[i] = false;
        }
        voodoo->SetValue(voodoo_enabled ? B_CONTROL_ON : B_CONTROL_OFF);
        powervr->SetValue(powervr_enabled ? B_CONTROL_ON : B_CONTROL_OFF);
        ibm8514->SetValue(ibm8514_standalone_enabled ? B_CONTROL_ON : B_CONTROL_OFF);
        xga->SetValue(xga_standalone_enabled ? B_CONTROL_ON : B_CONTROL_OFF);
        da2->SetValue(da2_standalone_enabled ? B_CONTROL_ON : B_CONTROL_OFF);
        wab->SetValue(pc98_wab_enabled ? B_CONTROL_ON : B_CONTROL_OFF);
        no_doubling->SetValue(disable_doubling ? B_CONTROL_ON : B_CONTROL_OFF);

        BuildLayout();

        screen_type->Add("RGB Color", 0);
        screen_type->Add("RGB Grayscale", 1);
        screen_type->Add("Amber monitor", 2);
        screen_type->Add("Green monitor", 3);
        screen_type->Add("White monitor", 4);
        screen_type->Select(video_grayscale);

        conversion->Add("BT601 (NTSC/PAL)", 0);
        conversion->Add("BT709 (HDTV)", 1);
        conversion->Add("Average", 2);
        conversion->Select(video_graytype);

        overscan->SetValue(enable_overscan ? B_CONTROL_ON : B_CONTROL_OFF);
        contrast->SetValue(vid_cga_contrast ? B_CONTROL_ON : B_CONTROL_OFF);
        inverted->SetValue(invert_display ? B_CONTROL_ON : B_CONTROL_OFF);

        /* Qt sets these again on every machine change; here they keep what
           the user chose. */
        edid_default->SetValue((monitor_edid == 0) ? B_CONTROL_ON : B_CONTROL_OFF);
        edid_custom->SetValue((monitor_edid == 1) ? B_CONTROL_ON : B_CONTROL_OFF);
        edid_path->SetText(monitor_edid_path);
        previous_edid_path = monitor_edid_path;
        UpdateEdidControls();

        display_page = this;
    }

    ~DisplayPage() override
    {
        if (display_page == this)
            display_page = nullptr;
        for (Choice *c : video)
            delete c;
        delete screen_type;
        delete conversion;
    }

    void MachineChanged(int m) override
    {
        machine_id = m;
        UpdateVideo();
    }

    bool Handle(BMessage *message) override
    {
        for (int i = 0; i < GFXCARD_MAX; i++) {
            if (message->what == MSG_VIDEO + static_cast<uint32>(i)) {
                video_card[i] = video[i]->Value(0);
                UpdateVideo();
                return true;
            }
            if (message->what == MSG_VIDEO_CFG + static_cast<uint32>(i)) {
                ConfigureCard(i);
                return true;
            }
        }

        switch (message->what) {
            case MSG_VOODOO:
                voodoo_cfg->SetEnabled(voodoo->Value() == B_CONTROL_ON);
                return true;
            case MSG_VOODOO_CFG:
                voodoo_cfg_changed |= haiku_device_configure(Window(), &voodoo_device, 0);
                return true;
            case MSG_8514:
                ibm8514_cfg->SetEnabled(ibm8514->Value() == B_CONTROL_ON);
                return true;
            case MSG_8514_CFG:
                if (machine_has_bus(machine_id, MACHINE_BUS_MCA) > 0)
                    ibm8514_cfg_changed |= haiku_device_configure(Window(), &ibm8514_mca_device, 0);
                else
                    ibm8514_cfg_changed |= haiku_device_configure(Window(), &gen8514_isa_device, 0);
                return true;
            case MSG_XGA:
                xga_cfg->SetEnabled(xga->Value() == B_CONTROL_ON);
                return true;
            case MSG_XGA_CFG:
                if (machine_has_bus(machine_id, MACHINE_BUS_MCA) > 0)
                    xga_cfg_changed |= haiku_device_configure(Window(), &xga_device, 0);
                return true;
            case MSG_DA2:
                da2_cfg->SetEnabled(da2->Value() == B_CONTROL_ON);
                return true;
            case MSG_DA2_CFG:
                ps55da2_cfg_changed |= haiku_device_configure(Window(), &ps55da2_device, 0);
                return true;
            case MSG_POWERVR:
                powervr_cfg->SetEnabled(powervr->Value() == B_CONTROL_ON);
                return true;
            case MSG_POWERVR_CFG:
                powervr_cfg_changed |= haiku_device_configure(Window(), &powervr_pcx_device, 0);
                return true;
            case MSG_WAB:
                wab_cfg->SetEnabled(wab->Value() == B_CONTROL_ON);
                return true;
            case MSG_WAB_CFG:
                wab_cfg_changed |= haiku_device_configure(Window(), &pc98_wab_device, 0);
                return true;
            case MSG_EDID_MODE:
                UpdateEdidControls();
                return true;
            case MSG_EDID_PATH:
                EdidSelected(edid_path->Text());
                return true;
            case MSG_EDID_BROWSE:
                BrowseEdid();
                return true;
            case MSG_EDID_CHOSEN:
                {
                    const std::string path = panel_path(message);
                    if (!path.empty()) {
                        edid_path->SetText(path.c_str());
                        EdidSelected(path.c_str());
                    }
                    return true;
                }
            case MSG_EDID_EXPORT:
                ExportEdid();
                return true;
            case MSG_EDID_EXPORT_TO:
                WriteDefaultEdid(panel_path(message));
                return true;
            default:
                return false;
        }
    }

    /* What needs no hard reset (Qt: soft_changed). */
    bool SoftChanged() const
    {
        return (video_grayscale != screen_type->Value(0)) || (video_graytype != conversion->Value(0))
            || (enable_overscan != Checked(overscan)) || (vid_cga_contrast != Checked(contrast))
            || (invert_display != Checked(inverted)) || (disable_doubling != Checked(no_doubling));
    }

    bool Changed() override { return NeedsReset() || SoftChanged(); }

    bool NeedsReset() override
    {
        bool changed = false;

        for (int i = 0; i < GFXCARD_MAX; i++)
            changed |= (gfxcard[i] != video_card[i]);
        changed |= (pc98_wab_enabled != Checked(wab)) || wab_cfg_changed;

        changed |= (voodoo_enabled != Checked(voodoo));
        changed |= (powervr_enabled != Checked(powervr));
        changed |= (ibm8514_standalone_enabled != Checked(ibm8514));
        changed |= (xga_standalone_enabled != Checked(xga));
        changed |= (da2_standalone_enabled != Checked(da2));
        changed |= (monitor_edid != Checked(edid_custom));
        changed |= (strcmp(monitor_edid_path, edid_path->Text()) != 0);

        for (int i = 0; i < GFXCARD_MAX; i++)
            changed |= gfxcard_cfg_changed[i];
        changed |= voodoo_cfg_changed;
        changed |= powervr_cfg_changed;
        changed |= ibm8514_cfg_changed;
        changed |= xga_cfg_changed;
        changed |= ps55da2_cfg_changed;

        return changed;
    }

    void Save() override
    {
        video_grayscale = screen_type->Value(0);
        video_graytype  = conversion->Value(0);

        update_overscan = 1;

        enable_overscan  = Checked(overscan);
        vid_cga_contrast = Checked(contrast);
        invert_display   = Checked(inverted);
        disable_doubling = Checked(no_doubling);

        if (!settings_saving_soft())
            SaveCards();

        video_monitor_for_each([](monitor_t *monitor, void *) { cgapal_rebuild_monitor(monitor); }, nullptr);
    }

    void SaveCards()
    {
        for (int i = 0; i < GFXCARD_MAX; i++)
            gfxcard[i] = video_card[i];
        pc98_wab_enabled = Checked(wab);

        voodoo_enabled             = Checked(voodoo);
        powervr_enabled            = Checked(powervr);
        ibm8514_standalone_enabled = Checked(ibm8514);
        xga_standalone_enabled     = Checked(xga);
        da2_standalone_enabled     = Checked(da2);
        monitor_edid               = Checked(edid_custom);

        strncpy(monitor_edid_path, edid_path->Text(), sizeof(monitor_edid_path) - 1);
        monitor_edid_path[sizeof(monitor_edid_path) - 1] = '\0';
    }

    /* Qt: isLightPenUsable(). */
    bool LightPenUsable() const
    {
        bool usable = false;
        for (int card : video_card)
            lightpen_check_name(card, usable);
        return usable;
    }

    /* SettingsDisplay::speedQuery(). */
    void SpeedQuery(int m, speed_machine_t &speed) const
    {
        for (int slot = 0; slot < GFXCARD_MAX; slot++) {
            if (video_card[slot] == VID_INTERNAL)
                speed_add(machine_get_vid_device(m), 0, speed);
            else
                speed_add(video_card_getdevice(video_card[slot]), slot + 1, speed);
        }

        if (machine_has_bus(m, MACHINE_BUS_PCI) > 0) {
            if (Checked(voodoo))
                speed_add(&voodoo_device, 0, speed);
            if (Checked(powervr))
                speed_add(&powervr_pcx_device, 0, speed);
        }
    }

private:
    static int Checked(const BControl *control) { return (control->Value() == B_CONTROL_ON) ? 1 : 0; }

    void BuildLayout()
    {
        BTabView *tabs = new BTabView("tabs", B_WIDTH_FROM_LABEL);

        BGroupView *general = new BGroupView("General", B_VERTICAL);
        BLayoutBuilder::Group<>(general, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddMenuField(video[0]->field, 0, 0)
                .Add(video_cfg[0], 2, 0)
                .AddMenuField(video[1]->field, 0, 1)
                .Add(video_cfg[1], 2, 1)
                .AddMenuField(video[2]->field, 0, 2)
                .Add(video_cfg[2], 2, 2)
                .AddMenuField(video[3]->field, 0, 3)
                .Add(video_cfg[3], 2, 3)
                .Add(voodoo, 0, 4, 2)
                .Add(voodoo_cfg, 2, 4)
                .Add(ibm8514, 0, 5, 2)
                .Add(ibm8514_cfg, 2, 5)
                .Add(xga, 0, 6, 2)
                .Add(xga_cfg, 2, 6)
                .Add(da2, 0, 7, 2)
                .Add(da2_cfg, 2, 7)
                .Add(wab, 0, 8, 2)
                .Add(wab_cfg, 2, 8)
                .Add(powervr, 0, 9, 2)
                .Add(powervr_cfg, 2, 9)
                .SetColumnWeight(1, 1.0f)
            .End()
            .AddGlue();
        tabs->AddTab(general, settings_icon_tab(general, haiku_icon("general_display")));

        /* The two radio buttons share the box as their parent, which makes
           them exclude each other. */
        BBox *edid_box = new BBox("edid_box");
        edid_box->SetLabel("Monitor EDID");
        BGridView *edid_box_view = new BGridView(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<>(edid_box_view)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(edid_default, 0, 0)
            .Add(edid_export, 2, 0)
            .Add(edid_custom, 0, 1)
            .Add(edid_path, 1, 1)
            .Add(edid_browse, 2, 1)
            .SetColumnWeight(1, 1.0f);
        /* A child view, so the box keeps room for its label. */
        edid_box->AddChild(edid_box_view);
        edid_path->SetExplicitMinSize(BSize(be_plain_font->StringWidth("M") * 20, B_SIZE_UNSET));

        BGroupView *monitor = new BGroupView("Monitor", B_VERTICAL);
        BLayoutBuilder::Group<>(monitor, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddMenuField(screen_type->field, 0, 0)
                .AddMenuField(conversion->field, 0, 1)
                .SetColumnWeight(1, 1.0f)
            .End()
            .Add(edid_box)
            .Add(overscan)
            .Add(inverted)
            .Add(contrast)
            .Add(no_doubling)
            .AddGlue();
        tabs->AddTab(monitor, settings_icon_tab(monitor, haiku_icon("monitor")));

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(tabs);
    }

    static std::string CardName(int card)
    {
        return settings_device_name(video_card_getdevice(card), video_get_internal_name(card), 1);
    }

    /* SettingsDisplay::updateVideoSelectors(): every slot lists the cards
       that go with those in the other slots. */
    void UpdateVideo()
    {
        const int  m                     = machine_id;
        const bool fixed_video           = machine_has_flags(m, MACHINE_VIDEO_ONLY);
        int        retained[GFXCARD_MAX] = {};

        if (fixed_video)
            video_card[0] = VID_INTERNAL;

        /* Keep compatible choices on machine changes, the earlier slots first. */
        for (int slot = 0; slot < GFXCARD_MAX; slot++) {
            const int card = video_card[slot];
            if (!CardName(card).empty() && video_card_available(card) && video_card_can_select(m, retained, slot, card))
                retained[slot] = card;
        }
        for (int slot = 0; slot < GFXCARD_MAX; slot++)
            video_card[slot] = retained[slot];

        const device_t *onboard = machine_get_vid_device(m);
        for (int slot = 0; slot < GFXCARD_MAX; slot++) {
            video[slot]->Clear();
            for (int c = 0;; c++) {
                std::string label = CardName(c);
                if (label.empty())
                    break;
                if (!video_card_available(c) || !video_card_can_select(m, video_card, slot, c))
                    continue;
                if ((c == VID_INTERNAL) && (onboard != nullptr) && device_available(onboard))
                    label += " (" + settings_device_name(onboard, onboard->internal_name, 0) + ")";
                video[slot]->Add(label.c_str(), c);
            }
            video[slot]->Select(video_card[slot]);
            video[slot]->SetEnabled((slot == 0) ? !fixed_video : (video[slot]->Count() > 1));

            const device_t *dev = (video_card[slot] == VID_INTERNAL) ? onboard : video_card_getdevice(video_card[slot]);
            video_cfg[slot]->SetEnabled((dev != nullptr) && haiku_device_has_config(dev) && device_available(dev));
        }

        UpdateAccelerators();
    }

    /* An add-on card: shown when the machine and cards take it. */
    static void ShowAccelerator(BCheckBox *box, BButton *configure, bool possible, bool enabled)
    {
        if (!possible)
            box->SetValue(B_CONTROL_OFF);
        box->SetEnabled(enabled);
        configure->SetEnabled(possible && (box->Value() == B_CONTROL_ON));
        settings_set_visible(box, enabled);
        settings_set_visible(configure, enabled);
    }

    /* SettingsDisplay::updateAccelerators(). */
    void UpdateAccelerators()
    {
        const int  m     = machine_id;
        const bool pci   = machine_has_bus(m, MACHINE_BUS_PCI) > 0;
        const bool cbus  = machine_has_bus(m, MACHINE_BUS_CBUS) > 0;
        const bool isa16 = machine_has_bus(m, MACHINE_BUS_ISA16) > 0;
        const bool mca   = machine_has_bus(m, MACHINE_BUS_MCA) > 0;
        const int  flags = video_get_primary_flags(m, video_card[0]);

        const bool has_8514 = (isa16 || mca) && (flags != VIDEO_FLAG_TYPE_8514);
        const bool has_xga  = mca && device_available(&xga_device) && (flags != VIDEO_FLAG_TYPE_XGA);
        const bool has_da2  = mca && device_available(&ps55da2_device) && (flags != VIDEO_FLAG_TYPE_DA2);

        ShowAccelerator(powervr, powervr_cfg, pci, pci);
        ShowAccelerator(wab, wab_cfg, cbus, cbus);
        ShowAccelerator(ibm8514, ibm8514_cfg, has_8514, has_8514);
        ShowAccelerator(xga, xga_cfg, has_xga, has_xga);
        ShowAccelerator(da2, da2_cfg, has_da2, has_da2);

        /* A Voodoo in a slot leaves no room for the add-on one, unless a
           saved card is a Voodoo too (set by hand). */
        bool has_voodoo   = false;
        bool saved_voodoo = false;
        for (int slot = 0; slot < GFXCARD_MAX; slot++) {
            BMenuItem *item = video[slot]->field->Menu()->FindMarked();
            has_voodoo |= (item != nullptr) && is_voodoo_name(item->Label());
            saved_voodoo |= is_voodoo_name(CardName(gfxcard[slot]));
        }
        ShowAccelerator(voodoo, voodoo_cfg, pci && (!has_voodoo || saved_voodoo), pci && !has_voodoo);
    }

    void ConfigureCard(int slot)
    {
        const bool      internal = (video_card[slot] == VID_INTERNAL);
        const device_t *dev      = internal ? machine_get_vid_device(machine_id) : video_card_getdevice(video_card[slot]);

        if (dev != nullptr)
            gfxcard_cfg_changed[slot] |= haiku_device_configure(Window(), dev, internal ? 0 : (slot + 1));
    }

    void UpdateEdidControls()
    {
        const bool custom = (edid_custom->Value() == B_CONTROL_ON);
        edid_path->SetEnabled(custom);
        edid_browse->SetEnabled(custom);
    }

    /* Qt: the FileField's fileSelected handler. An EDID that cannot be
       used is refused and the previous path comes back. */
    void EdidSelected(const char *path)
    {
        char    name[1024];
        uint8_t buffer[384] = { 0 };
        snprintf(name, sizeof(name), "%s", path);
        const size_t size = ddc_load_edid(name, buffer, sizeof(buffer));
        if ((size == 0) || (size > 256)) {
            char text[1200];
            snprintf(text, sizeof(text), (size == 0) ? "EDID file \"%s\" is invalid." : "EDID file \"%s\" is too large.",
                     path);
            BAlert *alert = new BAlert("EDID", text, "OK", nullptr, nullptr, B_WIDTH_AS_USUAL, B_STOP_ALERT);
            alert->Go();
            edid_path->SetText(previous_edid_path.c_str());
        } else
            previous_edid_path = path;
    }

    /* The panels are asynchronous: they send their result to the Settings
       window, which hands it back to Handle(). */
    void BrowseEdid()
    {
        BMessenger target(Window());
        BMessage   msg(MSG_EDID_CHOSEN);

        edid_panel.reset(new BFilePanel(B_OPEN_PANEL, &target, nullptr, B_FILE_NODE, false, &msg, nullptr, true));
        edid_panel->Window()->SetTitle(EMU_NAME ": EDID");

        BPath current(edid_path->Text());
        BPath dir;
        if ((edid_path->Text()[0] != '\0') && (current.InitCheck() == B_OK) && (current.GetParent(&dir) == B_OK)
            && BEntry(dir.Path()).IsDirectory())
            edid_panel->SetPanelDirectory(dir.Path());
        else if (usr_path[0] != '\0')
            edid_panel->SetPanelDirectory(usr_path);

        edid_panel->Show();
    }

    void ExportEdid()
    {
        BMessenger target(Window());
        BMessage   msg(MSG_EDID_EXPORT_TO);

        export_panel.reset(new BFilePanel(B_SAVE_PANEL, &target, nullptr, B_FILE_NODE, false, &msg, nullptr, true));
        export_panel->Window()->SetTitle("Export EDID");
        if (usr_path[0] != '\0')
            export_panel->SetPanelDirectory(usr_path);
        export_panel->Show();
    }

    static void WriteDefaultEdid(const std::string &path)
    {
        if (path.empty())
            return;

        FILE *file = fopen(path.c_str(), "wb");
        if (file == nullptr)
            return;

        uint8_t     *bytes = nullptr;
        const size_t size  = ddc_create_default_edid(&bytes);
        if (bytes != nullptr) {
            fwrite(bytes, 1, size, file);
            free(bytes);
        }
        fclose(file);
    }

    Choice       *video[GFXCARD_MAX];
    BButton      *video_cfg[GFXCARD_MAX];
    BCheckBox    *voodoo;
    BButton      *voodoo_cfg;
    BCheckBox    *ibm8514;
    BButton      *ibm8514_cfg;
    BCheckBox    *xga;
    BButton      *xga_cfg;
    BCheckBox    *da2;
    BButton      *da2_cfg;
    BCheckBox    *powervr;
    BButton      *powervr_cfg;
    BCheckBox    *wab;
    BButton      *wab_cfg;
    Choice       *screen_type;
    Choice       *conversion;
    BRadioButton *edid_default;
    BButton      *edid_export;
    BRadioButton *edid_custom;
    BTextControl *edid_path;
    BButton      *edid_browse;
    BCheckBox    *overscan;
    BCheckBox    *inverted;
    BCheckBox    *no_doubling;
    BCheckBox    *contrast;

    std::unique_ptr<BFilePanel> edid_panel;
    std::unique_ptr<BFilePanel> export_panel;
    std::string                 previous_edid_path;

    int  machine_id        = 0;
    int  video_card[GFXCARD_MAX] = {};

    bool gfxcard_cfg_changed[GFXCARD_MAX];
    bool voodoo_cfg_changed  = false;
    bool powervr_cfg_changed = false;
    bool ibm8514_cfg_changed = false;
    bool xga_cfg_changed     = false;
    bool ps55da2_cfg_changed = false;
    bool wab_cfg_changed     = false;
};

bool
settings_display_light_pen_usable()
{
    if (display_page != nullptr)
        return display_page->LightPenUsable();

    bool usable = false;
    for (int card : gfxcard)
        lightpen_check_name(card, usable);
    return usable;
}

void
settings_display_speed_query(int machine_id, speed_machine_t &m)
{
    if (display_page != nullptr)
        display_page->SpeedQuery(machine_id, m);
}

SettingsPage *
create_display_page()
{
    return new DisplayPage();
}
