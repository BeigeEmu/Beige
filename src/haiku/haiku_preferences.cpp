/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Preferences window (qt_preferences.cpp
 *          and its pages qt_preferencesgeneral.cpp, qt_preferencesemulator.cpp,
 *          qt_preferencesinput.cpp, qt_preferenceskeybindings.cpp) and the
 *          key binder (qt_keybind.cpp, qt_singlekeyseqedit.cpp).
 *
 *          Key sequences are written the way Qt writes them in its portable
 *          format ("Ctrl+Alt+Shift+F12", "PgUp", "G"), using only the key
 *          names the main window's accelerator parser understands. Keys are
 *          named by their position (raw Haiku key code), which is also how
 *          the main window matches them.
 *
 *          The native UI has no translations, so the language list only
 *          offers the system default. The colour scheme and style are the
 *          system's, and the multimedia keys option is Windows-only in Qt.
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
#include <GroupView.h>
#include <InterfaceDefs.h>
#include <LayoutBuilder.h>
#include <ListItem.h>
#include <ListView.h>
#include <RadioButton.h>
#include <ScrollView.h>
#include <Slider.h>
#include <String.h>
#include <StringView.h>
#include <TabView.h>
#include <TextView.h>
#include <Window.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "haiku_dialogs.hpp"
#include "haiku_frontend.hpp"
#include "haiku_keyboardgrab.hpp"
#include "haiku_machinestatus.hpp"
#include "haiku_mainwindow.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_tooldialogs.hpp"
#include "haiku_vmmanager.hpp"
#include "haiku_vmmanager_ui.hpp"

/* The core headers are not self-contained: keep this order. */
extern "C" {
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/plat.h>
#include <beige/sound.h>
#include "haiku_runctl.hpp"

extern int vgacore_env_override(void);
}

/* ------------------------------------------------------------- modality */

/* A window that releases a semaphore when it goes away, so its creator can
   wait for it with haiku_run_modal() (as in haiku_dialogs.cpp). */
class PrefsModalWindow : public BWindow {
public:
    PrefsModalWindow(BWindow *parent, const char *title)
        : BWindow(BRect(0, 0, 100, 100), title, B_TITLED_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL,
                  B_NOT_ZOOMABLE | B_NOT_RESIZABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS
                      | B_CLOSE_ON_ESCAPE)
        , done(create_sem(0, "Beige modal dialog"))
        , parent(parent)
    {
        haiku_set_modal_parent(this, parent);
    }

    ~PrefsModalWindow() override { release_sem(done); }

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
    MSG_PF_OK            = 'pfok',
    MSG_PF_CANCEL        = 'pfcn',
    MSG_PF_LANGUAGE      = 'pfln',
    MSG_PF_LANG_DEFAULT  = 'pfld',
    MSG_PF_SENSITIVITY   = 'pfse',
    MSG_PF_SENS_DEFAULT  = 'pfsd',
    MSG_PF_KEY_SELECTED  = 'pfks',
    MSG_PF_KEY_INVOKED   = 'pfki',
    MSG_PF_KEY_BIND      = 'pfkb',
    MSG_PF_KEY_CLEAR     = 'pfkc',
    MSG_PF_IGNORE        = 'pfig',
    MSG_PF_ICON_UP       = 'pfiu',
    MSG_PF_ICON_DOWN     = 'pfid',
    MSG_PF_ICON_DEFAULT  = 'pfif',
    MSG_PF_MANAGER       = 'pfmg',
};

/* ------------------------------------------------------------- key names */

/* The name of a key (raw Haiku key code) in a Qt portable key sequence, or
   nullptr for the keys the accelerator parser doesn't know (keypad,
   punctuation, modifiers, ...). */
static const char *
raw_key_name(uint32 raw)
{
    static const char *const fkeys[] = { "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12" };
    static const char *const digits[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" };
    static const char *const row_q[]  = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    static const char *const row_a[]  = { "A", "S", "D", "F", "G", "H", "J", "K", "L" };
    static const char *const row_z[]  = { "Z", "X", "C", "V", "B", "N", "M" };

    if ((raw >= B_F1_KEY) && (raw <= B_F12_KEY))
        return fkeys[raw - B_F1_KEY];
    if ((raw >= 0x12) && (raw <= 0x1b))
        return digits[raw - 0x12];
    if ((raw >= 0x27) && (raw <= 0x30))
        return row_q[raw - 0x27];
    if ((raw >= 0x3c) && (raw <= 0x44))
        return row_a[raw - 0x3c];
    if ((raw >= 0x4c) && (raw <= 0x52))
        return row_z[raw - 0x4c];

    switch (raw) {
        case 0x01:
            return "Esc";
        case B_PRINT_KEY:
        case 0x7e: /* SysRq */
            return "Print";
        case B_SCROLL_KEY:
            return "ScrollLock";
        case B_PAUSE_KEY:
        case 0x7f: /* Break */
            return "Pause";
        case 0x1e:
            return "Backspace";
        case 0x1f:
            return "Ins";
        case 0x20:
            return "Home";
        case 0x21:
            return "PgUp";
        case 0x26:
            return "Tab";
        case 0x34:
            return "Del";
        case 0x35:
            return "End";
        case 0x36:
            return "PgDown";
        case 0x47:
            return "Return";
        case 0x57:
            return "Up";
        case 0x5e:
            return "Space";
        case 0x61:
            return "Left";
        case 0x62:
            return "Down";
        case 0x63:
            return "Right";
        default:
            return nullptr;
    }
}

static bool
raw_key_down(const key_info &info, uint8 raw)
{
    return (info.key_states[raw >> 3] & (1 << (7 - (raw & 7)))) != 0;
}

/* ------------------------------------------------------------ key binder */

/* Qt's singleKeySequenceEdit: shows a key sequence, and replaces it with
   the next key pressed together with the modifiers then held down. */
class KeySequenceView : public BView {
public:
    explicit KeySequenceView(const char *sequence)
        : BView("sequence", B_WILL_DRAW | B_NAVIGABLE | B_FULL_UPDATE_ON_RESIZE)
        , sequence(sequence)
    {
        SetViewUIColor(B_DOCUMENT_BACKGROUND_COLOR);
        font_height fh;
        be_plain_font->GetHeight(&fh);
        const float height = ceilf(fh.ascent + fh.descent + fh.leading) + 10;
        SetExplicitMinSize(BSize(240, height));
        SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, height));
    }

    const std::string &Sequence() const { return sequence; }

    /* A key went down while the view has the focus. */
    void Capture(BMessage *message)
    {
        int32 raw = 0;
        if (message->FindInt32("key", &raw) != B_OK)
            return;
        const char *name = raw_key_name(static_cast<uint32>(raw));
        if (name == nullptr)
            return;

        /* The same keys the main window checks for its accelerators. */
        key_info info;
        if (get_key_info(&info) != B_OK)
            return;
        const bool ctrl  = raw_key_down(info, 0x5c) || raw_key_down(info, 0x60);
        const bool alt   = raw_key_down(info, 0x5d) || raw_key_down(info, 0x5f);
        const bool shift = raw_key_down(info, 0x4b) || raw_key_down(info, 0x56);

        /* Qt's portable order: Ctrl, Alt, Shift, then the key. */
        std::string text;
        if (ctrl)
            text += "Ctrl+";
        if (alt)
            text += "Alt+";
        if (shift)
            text += "Shift+";
        text += name;
        sequence = text;
        Invalidate();
    }

    void Draw(BRect) override
    {
        BRect bounds = Bounds();
        SetHighUIColor(B_PANEL_BACKGROUND_COLOR, B_DARKEN_2_TINT);
        StrokeRect(bounds);
        if (IsFocus() && Window()->IsActive()) {
            SetHighUIColor(B_KEYBOARD_NAVIGATION_COLOR);
            StrokeRect(bounds.InsetByCopy(1, 1));
        }

        font_height fh;
        GetFontHeight(&fh);
        SetHighUIColor(B_DOCUMENT_TEXT_COLOR);
        SetLowUIColor(B_DOCUMENT_BACKGROUND_COLOR);
        const float baseline = bounds.top + ((bounds.Height() + fh.ascent - fh.descent) / 2.0f);
        DrawString(sequence.c_str(), BPoint(bounds.left + 5, baseline));
    }

    void MakeFocus(bool focus) override
    {
        BView::MakeFocus(focus);
        Invalidate();
    }

    void WindowActivated(bool) override { Invalidate(); }

    void MouseDown(BPoint) override { MakeFocus(true); }

private:
    std::string sequence;
};

/* Qt's KeyBinder ("Bind Key"). */
class KeyBinderWindow : public PrefsModalWindow {
public:
    KeyBinderWindow(BWindow *parent, const char *current, bool *accepted, std::string *result)
        : PrefsModalWindow(parent, "Bind Key")
        , accepted(accepted)
        , result(result)
    {
        /* Every key goes to the sequence, Escape included, as in Qt. */
        SetFlags(Flags() & ~B_CLOSE_ON_ESCAPE);

        edit = new KeySequenceView(current);
        BButton *ok = new BButton("ok", "OK", new BMessage(MSG_PF_OK));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(new BStringView("label", "Enter key combo:"))
            .Add(edit)
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(MSG_PF_CANCEL)))
                .Add(ok)
            .End();
        edit->MakeFocus(true);
    }

    /* Key presses reach the sequence before the window's shortcuts and
       keyboard navigation can take them. */
    void DispatchMessage(BMessage *message, BHandler *handler) override
    {
        if (((message->what == B_KEY_DOWN) || (message->what == B_UNMAPPED_KEY_DOWN)) && (CurrentFocus() == edit)) {
            edit->Capture(message);
            return;
        }
        if (((message->what == B_KEY_UP) || (message->what == B_UNMAPPED_KEY_UP)) && (CurrentFocus() == edit))
            return;
        PrefsModalWindow::DispatchMessage(message, handler);
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_PF_OK:
                *result   = edit->Sequence();
                *accepted = true;
                Quit();
                break;
            case MSG_PF_CANCEL:
                Quit();
                break;
            default:
                PrefsModalWindow::MessageReceived(message);
                break;
        }
    }

private:
    KeySequenceView *edit;
    bool            *accepted;
    std::string     *result;
};

/* Qt's KeyBinder::BindKey(): false on Cancel. */
static bool
bind_key(BWindow *parent, const char *current, std::string *result)
{
    bool accepted = false;
    (new KeyBinderWindow(parent, current, &accepted, result))->Go();
    return accepted;
}

/* ------------------------------------------------- the key bindings list */

static const float action_share = 0.62f;

static void
draw_two_columns(BView *view, const BRect &frame, const char *first, const char *second, float left, float width)
{
    font_height fh;
    view->GetFontHeight(&fh);
    const float baseline = frame.top + ((frame.Height() + fh.ascent - fh.descent) / 2.0f);
    const float split    = left + (width * action_share);

    BString text(first);
    view->TruncateString(&text, B_TRUNCATE_END, split - left - 8);
    view->DrawString(text.String(), BPoint(left + 4, baseline));
    text = second;
    view->TruncateString(&text, B_TRUNCATE_END, left + width - split - 8);
    view->DrawString(text.String(), BPoint(split + 4, baseline));
}

class KeyBindItem : public BListItem {
public:
    std::string action;
    std::string keybind;

    void DrawItem(BView *owner, BRect frame, bool) override
    {
        const rgb_color background = ui_color(IsSelected() ? B_LIST_SELECTED_BACKGROUND_COLOR : B_LIST_BACKGROUND_COLOR);
        owner->SetLowColor(background);
        owner->FillRect(frame, B_SOLID_LOW);
        owner->SetHighColor(ui_color(IsSelected() ? B_LIST_SELECTED_ITEM_TEXT_COLOR : B_LIST_ITEM_TEXT_COLOR));
        draw_two_columns(owner, frame, action.c_str(), keybind.c_str(), frame.left, frame.Width());
    }

    void Update(BView *owner, const BFont *font) override
    {
        BListItem::Update(owner, font);
        font_height fh;
        font->GetHeight(&fh);
        SetHeight(ceilf(fh.ascent + fh.descent + fh.leading) + 6);
    }
};

/* The titles above the list ("Action", "Keybind"). */
class KeyBindHeader : public BView {
public:
    KeyBindHeader()
        : BView("header", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE)
    {
        SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
        font_height fh;
        be_plain_font->GetHeight(&fh);
        const float height = ceilf(fh.ascent + fh.descent + fh.leading) + 6;
        SetExplicitMinSize(BSize(B_SIZE_UNSET, height));
        SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, height));
    }

    void Draw(BRect) override
    {
        const BRect bounds = Bounds();
        SetLowUIColor(B_PANEL_BACKGROUND_COLOR);
        SetHighUIColor(B_PANEL_TEXT_COLOR);
        /* The list sits in a scroll view: a border, and the scroll bar. */
        draw_two_columns(this, bounds, "Action", "Keybind", 1, bounds.Width() - B_V_SCROLL_BAR_WIDTH - 2);
        SetHighUIColor(B_PANEL_BACKGROUND_COLOR, B_DARKEN_2_TINT);
        StrokeLine(BPoint(bounds.left, bounds.bottom), BPoint(bounds.right, bounds.bottom));
    }
};

/* ------------------------------------------------------------ Preferences */

class PreferencesWindow : public PrefsModalWindow {
public:
    explicit PreferencesWindow(BWindow *parent)
        : PrefsModalWindow(parent, "Preferences")
        , language(new Choice("language", "Language:", MSG_PF_LANGUAGE))
        , sensitivity_value(mouse_sensitivity)
    {
        BTabView *tabs = new BTabView("tabs", B_WIDTH_FROM_LABEL);
        tabs->SetExplicitMinSize(BSize(490, B_SIZE_UNSET)); /* room for all the tabs */
        tabs->AddTab(CreateGeneralPage());
        tabs->AddTab(CreateEmulatorPage());
        if (main_window != nullptr) /* a machine's own choice, not the VM manager's */
            tabs->AddTab(CreateCoresPage());
        tabs->AddTab(CreateSoundPage());
        tabs->AddTab(CreateInputPage());
        tabs->AddTab(CreateKeyBindingsPage());
        tabs->AddTab(CreateStatusBarPage());

        BButton *ok = new BButton("ok", "OK", new BMessage(MSG_PF_OK));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(tabs)
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(MSG_PF_CANCEL)))
                .Add(ok)
            .End();
        SetDefaultButton(ok);
    }

    ~PreferencesWindow() override
    {
        delete language;
        delete output_device;
        delete resampler;
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_PF_LANG_DEFAULT:
                language->Select(0);
                break;
            case MSG_PF_SENSITIVITY:
                sensitivity_value = static_cast<double>(sensitivity->Value()) / 100.0;
                break;
            case MSG_PF_SENS_DEFAULT:
                sensitivity_value = 1.0;
                sensitivity->SetValue(100);
                break;
            case MSG_PF_KEY_SELECTED:
                UpdateKeyButtons();
                break;
            case MSG_PF_KEY_INVOKED:
            case MSG_PF_KEY_BIND:
                EditBinding();
                break;
            case MSG_PF_KEY_CLEAR:
                ClearBinding();
                break;
            case MSG_PF_ICON_UP:
                MoveIcon(-1);
                break;
            case MSG_PF_ICON_DOWN:
                MoveIcon(1);
                break;
            case MSG_PF_ICON_DEFAULT:
                icon_order.clear();
                for (size_t i = 0; i < haiku_status_groups.size(); i++)
                    icon_order.push_back(static_cast<int>(i));
                FillIcons(0);
                break;
            case MSG_PF_MANAGER:
                /* The machine this window belongs to is running. */
                vmm_preferences_dialog(this, true);
                break;
            case MSG_PF_OK:
                /* Qt's Preferences::accept(). */
                Save();
                config_save_global();
                Quit();
                break;
            case MSG_PF_CANCEL:
                Quit();
                break;
            default:
                PrefsModalWindow::MessageReceived(message);
                break;
        }
    }

private:
    /* --- General (qt_preferencesgeneral.cpp) --- */
    BView *CreateGeneralPage()
    {
        BView *view = new BView("General", 0);
        view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

        /* The native UI is not translated: the core keeps lang_id 0 (the
           system default) on this platform. */
        language->Add("(System Default)", 0);
        language->Select(lang_id);

        BLayoutBuilder::Group<>(view, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGroup(B_HORIZONTAL)
                .Add(language->field)
                .Add(new BButton("lang_default", "Default", new BMessage(MSG_PF_LANG_DEFAULT)))
            .End()
            .AddGlue();
        return view;
    }

    /* --- Emulator (qt_preferencesemulator.cpp) --- */
    BView *CreateEmulatorPage()
    {
        BView *view = new BView("Emulator", 0);
        view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

        open_dir_usr_path_box = NewCheckBox("open_dir", "Select media images from program working directory",
                                            open_dir_usr_path > 0);
        open_dir_usr_path_box->SetToolTip("When selecting media images (CD-ROM, floppy, etc.) the open dialog will "
                                          "start in the same directory as the Beige configuration file. This "
                                          "setting will likely only make a difference on macOS.");
        auto_pause_box        = NewCheckBox("auto_pause", "Auto-pause on focus loss", do_auto_pause);
        auto_dialog_pause_box = NewCheckBox("auto_dialog_pause", "Auto-pause on dialog boxes", do_auto_dialog_pause);
        confirm_save_box      = NewCheckBox("confirm_save", "Ask for confirmation before saving settings", confirm_save);
        confirm_exit_box      = NewCheckBox("confirm_exit", "Ask for confirmation before quitting", confirm_exit);
        confirm_reset_box     = NewCheckBox("confirm_reset", "Ask for confirmation before hard resetting", confirm_reset);
        chd_precache_box      = NewCheckBox("chd_precache", "Precache CHD files into memory", chd_precache_level > 0);
        disable_vmm_box       = NewCheckBox("disable_vmm", "Disable the VM Manager", vmm_disabled != 0);
#ifdef USE_SOUNDCANVAS
        hide_soundcanvas_box  = NewCheckBox("hide_soundcanvas",
                                            "Don't show the Roland Sound Canvas panel when the synth starts",
                                            soundcanvas_hide_panel != 0);
        hide_soundcanvas_box->SetToolTip("The status bar's piano icon shows the panel at any time.");
#endif

        BLayoutBuilder::Group<>(view, B_VERTICAL, 0)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(open_dir_usr_path_box)
            .Add(auto_pause_box)
            .Add(auto_dialog_pause_box)
            .Add(confirm_save_box)
            .Add(confirm_exit_box)
            .Add(confirm_reset_box)
            .Add(chd_precache_box)
            .Add(disable_vmm_box)
#ifdef USE_SOUNDCANVAS
            .Add(hide_soundcanvas_box)
#endif
            .AddGlue();
        /* The VM manager's own page, in a machine it started. */
        if (haiku_vmm_client_supervised() && !vmm_disabled) {
            BLayoutBuilder::Group<>(static_cast<BGroupLayout *>(view->GetLayout()))
                .AddGroup(B_HORIZONTAL)
                    .Add(new BButton("manager", "VM manager preferences" B_UTF8_ELLIPSIS, new BMessage(MSG_PF_MANAGER)))
                    .AddGlue()
                .End();
        }
        return view;
    }

    /* --- Cores (qt_preferencescores.cpp) --- */
    BView *CreateCoresPage()
    {
        BView *view = new BView("Cores", 0);
        view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

        BRadioButton *vga_new = new BRadioButton("vga_new", "New core (recommended)", new BMessage(MSG_PF_IGNORE));
        vga_old               = new BRadioButton("vga_old", "Old core", new BMessage(MSG_PF_IGNORE));

        BGroupView *box_view = new BGroupView(B_VERTICAL, B_USE_SMALL_SPACING);
        BTextView  *note     = settings_hint_view("vga_note", 2);
        note->SetText("A change takes effect at the next hard reset. Cards that have not been moved to the new core "
                      "yet always use the old one.");
        BLayoutBuilder::Group<>(box_view)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(vga_new)
            .Add(vga_old)
            .Add(note);
        (vga_legacy_core ? vga_old : vga_new)->SetValue(B_CONTROL_ON);

        const int env = vgacore_env_override();
        if (env >= 0) {
            BTextView *forced = settings_hint_view("vga_forced", 2);
            forced->SetText(env ? "The BEIGE_VGA_LEGACY_CORE environment variable is set: the old core is used "
                                  "whatever is chosen here."
                                : "The BEIGE_VGA_LEGACY_CORE environment variable is set: the new core is used "
                                  "whatever is chosen here.");
            box_view->AddChild(forced);
        }

        BBox *box = new BBox("vga_box");
        box->SetLabel("EGA and VGA cards");
        box->AddChild(box_view);
        BLayoutBuilder::Group<>(view, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(box)
            .AddGlue();
        return view;
    }

    /* --- Sound (qt_preferencessound.cpp) --- */
    BView *CreateSoundPage()
    {
        BView *view = new BView("Sound", 0);
        view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

        output_device = new Choice("output_device", "Audio output device:", MSG_PF_IGNORE);
        output_device->Add("System Default", 0);
        output_names.push_back("");
        int32 selected = 0;
        if (const char *list = sound_backend_get_output_devices()) {
            for (const char *dev = list; *dev != '\0'; dev += strlen(dev) + 1) {
                if (strcmp(dev, sound_output_device) == 0)
                    selected = output_names.size();
                output_device->Add(dev, output_names.size());
                output_names.push_back(dev);
            }
        }
        output_device->Select(selected);

        /* The backend's default saves an empty name, so the setting follows
           the default when another backend version changes it. Without a
           known default, an entry of its own stands for it. */
        resampler                      = new Choice("resampler", "Resampler:", MSG_PF_IGNORE);
        int                      def   = -1;
        const char              *list  = sound_backend_get_resamplers(&def);
        std::vector<std::string> names;
        for (const char *name = list; (name != nullptr) && (*name != '\0'); name += strlen(name) + 1)
            names.push_back(name);
        if (def >= static_cast<int>(names.size()))
            def = -1;
        if (def < 0) {
            resampler->Add("Default", 0);
            resampler_names.push_back("");
        }
        selected = 0;
        for (size_t i = 0; i < names.size(); i++) {
            /* From the fastest and lowest quality to the slowest and best. */
            std::string notes = (static_cast<int>(i) == def) ? "Default" : "";
            const char *speed = (i == 0) ? "fastest, lowest quality" : ((i == names.size() - 1) ? "slowest, best quality" : "");
            if (speed[0])
                notes += (notes.empty() ? "" : ", ") + std::string(speed);
            const bool is_default = static_cast<int>(i) == def;
            if (names[i] == sound_resampler)
                selected = resampler_names.size();
            else if (is_default && (selected == 0))
                selected = resampler_names.size();
            resampler->Add((notes.empty() ? names[i] : (names[i] + " [" + notes + "]")).c_str(), resampler_names.size());
            resampler_names.push_back(is_default ? "" : names[i]);
        }
        resampler->Select(selected);
        resampler->SetEnabled(list != nullptr);

        BLayoutBuilder::Group<>(view, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddMenuField(output_device->field, 0, 0)
                .AddMenuField(resampler->field, 0, 1)
                .SetColumnWeight(1, 1.0f)
            .End()
            .AddGlue();
        return view;
    }

    /* --- Status bar (qt_preferencesstatusbar.cpp) --- */
    BView *CreateStatusBarPage()
    {
        BView *view = new BView("Status bar", 0);
        view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

        icons = new BListView("icons");
        icons->SetToolTip("The order of the icons at the bottom left of the window, top to bottom here being left to "
                          "right there. Use the buttons to move a group.");
        icon_order = haiku_status_order();
        FillIcons(0);

        BGroupView *box_view = new BGroupView(B_HORIZONTAL);
        BLayoutBuilder::Group<>(box_view)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(new BScrollView("icons_scroll", icons, 0, false, true), 1)
            .AddGroup(B_VERTICAL)
                .Add(new BButton("icon_up", "Move up", new BMessage(MSG_PF_ICON_UP)))
                .Add(new BButton("icon_down", "Move down", new BMessage(MSG_PF_ICON_DOWN)))
                .AddGlue()
                .Add(new BButton("icon_default", "Default order", new BMessage(MSG_PF_ICON_DEFAULT)))
            .End();
        BBox *box = new BBox("icons_box");
        box->SetLabel("Icon order");
        box->AddChild(box_view);
        BLayoutBuilder::Group<>(view, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(box);
        return view;
    }

    void FillIcons(int32 select)
    {
        while (BListItem *item = icons->RemoveItem((int32) 0))
            delete item;
        for (int group : icon_order)
            icons->AddItem(new BStringItem(haiku_status_groups[group].name));
        icons->Select(select);
        icons->ScrollToSelection();
    }

    void MoveIcon(int delta)
    {
        const int32 row = icons->CurrentSelection();
        const int32 to  = row + delta;
        if ((row < 0) || (to < 0) || (to >= static_cast<int32>(icon_order.size())))
            return;
        std::swap(icon_order[row], icon_order[to]);
        FillIcons(to);
    }

    /* --- Input (qt_preferencesinput.cpp) --- */
    BView *CreateInputPage()
    {
        BView *view = new BView("Input", 0);
        view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

        /* Qt's slider: 10 to 200 (hundredths), steps of 10. */
        sensitivity = new BSlider("sensitivity", "Mouse sensitivity:", new BMessage(MSG_PF_SENSITIVITY), 10, 200,
                                  B_HORIZONTAL);
        sensitivity->SetModificationMessage(new BMessage(MSG_PF_SENSITIVITY));
        sensitivity->SetKeyIncrementValue(10);
        sensitivity->SetHashMarks(B_HASH_MARKS_BOTTOM);
        sensitivity->SetHashMarkCount(20);
        sensitivity->SetLimitLabels("0.1", "2.0");
        sensitivity->SetValue(static_cast<int32>(lround(mouse_sensitivity * 100.0)));

        /* Haiku only: how the keys Haiku keeps for itself (Command+key,
           workspace switching) reach the guest while the mouse is captured. */
        system_grab_box = NewCheckBox("system_grab", "Use Haiku's keyboard grab (patched system)",
                                      haiku_keyboard_grab_use_system());
        BStringView *grab_note = new BStringView("grab_note",
            haiku_keyboard_grab_system_available()
                ? "This system has the keyboard grab."
                : "This system has no keyboard grab: the Command keys are unassigned while the mouse is captured.");
        grab_note->SetExplicitMinSize(BSize(10, B_SIZE_UNSET));

        BLayoutBuilder::Group<>(view, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGroup(B_HORIZONTAL)
                .Add(sensitivity, 1)
                .Add(new BButton("sens_default", "Default", new BMessage(MSG_PF_SENS_DEFAULT)))
            .End()
            .Add(system_grab_box)
            .Add(grab_note)
            .AddGlue();
        return view;
    }

    /* --- Key bindings (qt_preferenceskeybindings.cpp) --- */
    BView *CreateKeyBindingsPage()
    {
        BView *view = new BView("Key bindings", 0);
        view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

        /* A working copy of acc_keys, so the conflicts are checked against
           the bindings as the user left them. */
        for (int x = 0; x < NUM_ACCELS; x++)
            snprintf(acc_keys_t[x], sizeof(acc_keys_t[x]), "%s", acc_keys[x].seq);

        keys = new BListView("keys", B_SINGLE_SELECTION_LIST,
                             B_WILL_DRAW | B_FRAME_EVENTS | B_NAVIGABLE | B_FULL_UPDATE_ON_RESIZE);
        keys->SetSelectionMessage(new BMessage(MSG_PF_KEY_SELECTED));
        keys->SetInvocationMessage(new BMessage(MSG_PF_KEY_INVOKED));
        for (int x = 0; x < NUM_ACCELS; x++)
            keys->AddItem(new KeyBindItem());
        RefreshInputList();
        BScrollView *scroll = new BScrollView("keys_scroll", keys, 0, false, true);
        scroll->SetExplicitMinSize(BSize(440, 280));

        clear_button = new BButton("clear", "Clear binding", new BMessage(MSG_PF_KEY_CLEAR));
        bind_button  = new BButton("bind", "Bind", new BMessage(MSG_PF_KEY_BIND));

        BLayoutBuilder::Group<>(view, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGroup(B_VERTICAL, 0)
                .Add(new KeyBindHeader())
                .Add(scroll, 1)
            .End()
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(clear_button)
                .Add(bind_button)
            .End();

        keys->Select(0);
        UpdateKeyButtons();
        return view;
    }

    static BCheckBox *NewCheckBox(const char *name, const char *label, bool on)
    {
        BCheckBox *box = new BCheckBox(name, label, nullptr);
        box->SetValue(on ? B_CONTROL_ON : B_CONTROL_OFF);
        return box;
    }

    void RefreshInputList()
    {
        for (int x = 0; x < NUM_ACCELS; x++) {
            KeyBindItem *item = static_cast<KeyBindItem *>(keys->ItemAt(x));
            item->action      = acc_keys[x].desc;
            item->keybind     = acc_keys_t[x];
        }
        keys->Invalidate();
    }

    void UpdateKeyButtons()
    {
        const bool selected = keys->CurrentSelection() >= 0;
        bind_button->SetEnabled(selected);
        clear_button->SetEnabled(selected);
    }

    /* Qt's on_treeViewKeys_doubleClicked(). */
    void EditBinding()
    {
        const int row = keys->CurrentSelection();
        if ((row < 0) || (row >= NUM_ACCELS))
            return;

        std::string sequence;
        if (!bind_key(this, acc_keys_t[row], &sequence) || sequence.empty())
            return;

        /* No change. */
        if (sequence == acc_keys_t[row])
            return;

        for (int x = 0; x < NUM_ACCELS; x++) {
            if (sequence == acc_keys_t[x]) {
                BAlert *alert = new BAlert("Bind conflict", "This key combo is already in use.", "OK", nullptr,
                                           nullptr, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
                alert->SetShortcut(0, B_ESCAPE);
                alert->Go();
                return;
            }
        }

        snprintf(acc_keys_t[row], sizeof(acc_keys_t[row]), "%s", sequence.c_str());
        RefreshInputList();
    }

    /* Qt's on_pushButtonClearBind_clicked(). */
    void ClearBinding()
    {
        const int row = keys->CurrentSelection();
        if ((row < 0) || (row >= NUM_ACCELS))
            return;
        acc_keys_t[row][0] = '\0';
        RefreshInputList();
    }

    /* Qt's Preferences::save(): each page's save(). */
    void Save()
    {
        lang_id = language->Value(0);

        open_dir_usr_path         = Checked(open_dir_usr_path_box);
        do_auto_pause             = Checked(auto_pause_box);
        do_auto_dialog_pause      = Checked(auto_dialog_pause_box);
        confirm_exit              = Checked(confirm_exit_box);
        confirm_save              = Checked(confirm_save_box);
        confirm_reset             = Checked(confirm_reset_box);
        chd_precache_level        = Checked(chd_precache_box);

        vmm_disabled = Checked(disable_vmm_box);
#ifdef USE_SOUNDCANVAS
        soundcanvas_hide_panel = Checked(hide_soundcanvas_box);
#endif
        if (vga_old != nullptr)
            vga_legacy_core = (vga_old->Value() == B_CONTROL_ON) ? 1 : 0;

        const std::string &device = output_names[output_device->Value(0)];
        const std::string &method = resampler_names[resampler->Value(0)];
        const bool         moved  = (device != sound_output_device) || (method != sound_resampler);
        snprintf(sound_output_device, sizeof(sound_output_device), "%s", device.c_str());
        snprintf(sound_resampler, sizeof(sound_resampler), "%s", method.c_str());
        /* The VM manager has no sound running. */
        if (moved && sound_output_is_open())
            sound_reopen_output();

        /* Kept only when it differs from the default order. */
        std::string order;
        bool        is_default = true;
        for (size_t i = 0; i < icon_order.size(); i++) {
            is_default &= icon_order[i] == static_cast<int>(i);
            order += (i ? "," : "") + std::string(haiku_status_groups[icon_order[i]].key);
        }
        snprintf(status_icon_order, sizeof(status_icon_order), "%s", is_default ? "" : order.c_str());

        mouse_sensitivity = sensitivity_value;

        haiku_keyboard_grab_set_use_system(Checked(system_grab_box) != 0);

        for (int x = 0; x < NUM_ACCELS; x++)
            snprintf(acc_keys[x].seq, sizeof(acc_keys[x].seq), "%s", acc_keys_t[x]);
    }

    static int Checked(const BCheckBox *box) { return (box->Value() == B_CONTROL_ON) ? 1 : 0; }

    Choice    *language;
    BCheckBox *open_dir_usr_path_box;
    BCheckBox *auto_pause_box;
    BCheckBox *auto_dialog_pause_box;
    BCheckBox *confirm_save_box;
    BCheckBox *confirm_exit_box;
    BCheckBox *confirm_reset_box;
    BCheckBox *chd_precache_box;
    BCheckBox *disable_vmm_box;
    BCheckBox *hide_soundcanvas_box = nullptr;
    BRadioButton *vga_old           = nullptr;
    Choice    *output_device        = nullptr;
    Choice    *resampler            = nullptr;
    BListView *icons                = nullptr;
    std::vector<int>         icon_order; /* indices into haiku_status_groups */
    std::vector<std::string> output_names;
    std::vector<std::string> resampler_names;
    BCheckBox *system_grab_box;
    BSlider   *sensitivity;
    double     sensitivity_value;
    BListView *keys;
    BButton   *bind_button;
    BButton   *clear_button;
    char       acc_keys_t[NUM_ACCELS][sizeof(acc_keys[0].seq)];
};

/* Like MainWindow::on_actionPreferences_triggered() in Qt: the global
   configuration is reloaded first, since another instance may have changed
   it. A dialog over the main window pauses the emulation when "Auto-pause
   on dialog boxes" is set (MainWindow::eventFilter() there). The main
   window reads acc_keys[] on every key press, so new bindings take effect
   at once. */
void
haiku_preferences_dialog(BWindow *parent)
{
    config_load_global();

    if (do_auto_dialog_pause > 0)
        runctl_pause(RUN_PAUSE_DIALOG);
    (new PreferencesWindow(parent))->Go();
    runctl_resume(RUN_PAUSE_DIALOG);
    if (MainWindow *main = dynamic_cast<MainWindow *>(parent))
        main->RefreshStatusIcons();
}
