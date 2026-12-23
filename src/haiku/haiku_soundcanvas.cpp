/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Roland Sound Canvas MIDI device's
 *          configuration window and front panel (see haiku_soundcanvas.hpp).
 *          The panel's artwork and layout are 88emu's.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Bitmap.h>
#include <Button.h>
#include <CheckBox.h>
#include <DataIO.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <Alert.h>
#include <MessageRunner.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <PopUpMenu.h>
#include <Region.h>
#include <Screen.h>
#include <ScrollView.h>
#include <StringView.h>
#include <TextView.h>
#include <TranslationUtils.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

#include "haiku_dialogs.hpp"
#include "haiku_mainwindow.hpp"
#include "haiku_modalwindow.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_soundcanvas.hpp"

/* The core headers are not self-contained: keep this order. */
extern "C" {
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/device.h>
#include <beige/midi.h>
#include <beige/mem.h>
#include <beige/path.h>
#include <beige/rom.h>
#include <beige/plat.h>
#include "haiku_runctl.hpp"
}

#include "emu88_host.h"

enum : uint32 {
    /* to the main window */
    MSG_SC_SHOW      = 'scsh',
    MSG_SC_AUTO      = 'scau',
    MSG_SC_CONFIGURE = 'sccf',
    MSG_SC_SET       = 'scst', /* int32 "panel_x"...: settings the panel changed; bool "save" */

    /* the configuration window */
    MSG_SC_MODEL  = 'scmd',
    MSG_SC_ROM    = 'scrm',
    MSG_SC_OPEN   = 'scop',
    MSG_SC_RESCAN = 'scrs',
    MSG_SC_OK     = 'scok',
    MSG_SC_CANCEL = 'sccn',

    /* the panel */
    MSG_SC_POWER    = 'scpw',
    MSG_SC_RESTART  = 'scre',
    MSG_SC_SIZE     = 'scsz',
    MSG_SC_KEYS     = 'scky',
    MSG_SC_PUSH_END = 'scpe',
};

/* ----------------------------------------------------------- configuration */

static char *
config_section()
{
    static device_context_t ctx;
    device_set_context(&ctx, &soundcanvas_device, 0);
    return ctx.name;
}

static int
config_int(const char *name, int def)
{
    return config_get_int(config_section(), const_cast<char *>(name), def);
}

static std::string
config_model()
{
    return config_get_string(config_section(), const_cast<char *>("model"), const_cast<char *>("sc55mk2"));
}

static void
set_config_int(const char *name, int value)
{
    config_set_int(config_section(), const_cast<char *>(name), value);
}

static std::string
rom_folder()
{
    char path[1024];
    path_append_filename(path, rom_paths.path, "soundcanvas");
    return path;
}

static const rgb_color LED_GREEN  = { 0x30, 0xd0, 0x40, 0xff };
static const rgb_color LED_YELLOW = { 0xf0, 0xc0, 0x20, 0xff };
static const rgb_color LED_RED    = { 0xe0, 0x20, 0x20, 0xff };
static const rgb_color LED_OFF    = { 0x58, 0x58, 0x58, 0xff };

/* A row with a panel lamp before its first column, one text per column. */
class LampItem : public BListItem {
public:
    LampItem(const std::vector<float> &fractions, rgb_color lamp, const std::vector<std::string> &texts, bool dim)
        : fractions(fractions)
        , lamp(lamp)
        , texts(texts)
        , dim(dim)
    {
    }

    void Update(BView *owner, const BFont *font) override
    {
        BListItem::Update(owner, font);
        font_height fh;
        font->GetHeight(&fh);
        SetHeight(std::max(18.0f, ceilf(fh.ascent + fh.descent + fh.leading) + 4));
    }

    void DrawItem(BView *owner, BRect frame, bool) override
    {
        const rgb_color back = ui_color(IsSelected() ? B_LIST_SELECTED_BACKGROUND_COLOR : B_LIST_BACKGROUND_COLOR);
        rgb_color       fore = ui_color(IsSelected() ? B_LIST_SELECTED_ITEM_TEXT_COLOR : B_LIST_ITEM_TEXT_COLOR);
        if (dim)
            fore = mix_color(fore, back, 120);
        owner->SetLowColor(back);
        owner->FillRect(frame, B_SOLID_LOW);

        const float mid = floorf((frame.top + frame.bottom) / 2);
        owner->SetHighColor(lamp);
        owner->FillEllipse(BPoint(frame.left + 11, mid), 5, 5);
        owner->SetHighColor(0x20, 0x20, 0x20);
        owner->StrokeEllipse(BPoint(frame.left + 11, mid), 5, 5);

        font_height fh;
        owner->GetFontHeight(&fh);
        const float base  = floorf(frame.top + ((frame.Height() + fh.ascent - fh.descent) / 2) + 1);
        const float width = frame.Width() - 20;
        float       x     = frame.left + 20;
        owner->SetHighColor(fore);
        for (size_t i = 0; (i < texts.size()) && (i < fractions.size()); i++) {
            const float w = width * fractions[i];
            BString     text(texts[i].c_str());
            owner->TruncateString(&text, B_TRUNCATE_END, w - 6);
            owner->DrawString(text.String(), BPoint(x + 2, base));
            x += w;
        }
    }

    int         model = -1;
    std::string note; /* what the row has no room for */

private:
    std::vector<float>       fractions;
    rgb_color                lamp;
    std::vector<std::string> texts;
    bool                     dim;
};

class SoundCanvasConfigWindow : public ModalWindow {
public:
    SoundCanvasConfigWindow(BWindow *parent, bool *accepted, std::string *model, int *factory_reset, int *fast_boot, int *scale)
        : ModalWindow(parent, "Roland Sound Canvas Device Configuration", B_NOT_ZOOMABLE)
        , accepted(accepted)
        , model(model)
        , factory_reset(factory_reset)
        , fast_boot(fast_boot)
        , scale(scale)
        , rom_columns { 0.18f, 0.24f, 0.28f, 0.21f, 0.09f }
        , models(new BListView("models"))
        , roms(new BListView("roms"))
        , status(settings_hint_view("status", 2))
        , detail(settings_hint_view("detail", 3))
        , reset_box(new BCheckBox("factory_reset", "Factory reset at power-on", nullptr))
        , boot_box(new BCheckBox("fast_boot", "Fast boot (skip the intro)", nullptr))
        , panel_scale(new Choice("panel_scale", "Panel window size:", MSG_SETTINGS_IGNORE))
        , ok(new BButton("ok", "OK", new BMessage(MSG_SC_OK)))
    {
        models->SetSelectionMessage(new BMessage(MSG_SC_MODEL));
        roms->SetSelectionMessage(new BMessage(MSG_SC_ROM));
        reset_box->SetToolTip("Run the firmware's factory initialization on a fresh board, as a unit with a charged "
                              "backup battery would be set up.");
        reset_box->SetValue(*factory_reset ? B_CONTROL_ON : B_CONTROL_OFF);
        boot_box->SetToolTip("Run the board past its power-on intro before the machine starts.");
        boot_box->SetValue(*fast_boot ? B_CONTROL_ON : B_CONTROL_OFF);
        panel_scale->Add("Last size used", 0);
        for (int pct = 25; pct <= 200; pct += 25)
            panel_scale->Add((std::to_string(pct) + "%").c_str(), pct);
        panel_scale->Select(*scale);

        BScrollView *model_scroll = new BScrollView("models_scroll", models, 0, false, true);
        model_scroll->SetExplicitMinSize(BSize(220, 260));
        BView *rom_list = settings_column_list("roms_list", roms,
                                               { "ROM", "File in use", "MD5", "Accepted names", "Size" }, rom_columns);
        rom_list->SetExplicitMinSize(BSize(760, 200));
        BTextView *legend = settings_hint_view("legend", 2);
        legend->SetText("Green: found, a known dump. Yellow: found by name and size, but not a known dump. Red: missing. "
                        "Grey: one of a pair of chips that can stand in for a missing image. Select an image to see its "
                        "checksums.");

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .AddGroup(B_HORIZONTAL)
                .AddGroup(B_VERTICAL, B_USE_SMALL_SPACING)
                    .Add(new BStringView("models_label", "Synthesizer:"))
                    .Add(model_scroll, 1)
                .End()
                .AddGroup(B_VERTICAL, B_USE_SMALL_SPACING, 1)
                    .Add(new BStringView("roms_label", "ROM images:"))
                    .Add(rom_list, 1)
                    .Add(detail)
                    .Add(status)
                .End()
            .End()
            .Add(legend)
            .AddGroup(B_HORIZONTAL)
                .Add(new BStringView("folder", ("ROM folder: " + rom_folder()).c_str()))
                .AddGlue()
                .Add(new BButton("open", "Open folder", new BMessage(MSG_SC_OPEN)))
                .Add(new BButton("rescan", "Rescan", new BMessage(MSG_SC_RESCAN)))
            .End()
            .AddGroup(B_HORIZONTAL)
                .Add(reset_box)
                .Add(boot_box)
                .AddGlue()
                .Add(panel_scale->field)
            .End()
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(MSG_SC_CANCEL)))
                .Add(ok)
            .End();
        SetDefaultButton(ok);

        soundcanvas_set_rom_dirs();
        FillModels(soundcanvas_config_model(model->c_str()));
    }

    ~SoundCanvasConfigWindow() override { delete panel_scale; }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_SC_MODEL:
                ShowModel();
                break;
            case MSG_SC_ROM:
                {
                    LampItem *item = dynamic_cast<LampItem *>(roms->ItemAt(roms->CurrentSelection()));
                    detail->SetText(item ? item->note.c_str() : "");
                    break;
                }
            case MSG_SC_OPEN:
                haiku_open_folder(rom_folder().c_str());
                break;
            case MSG_SC_RESCAN:
                {
                    const int selected = Selected();
                    emu88h_rescan();
                    FillModels(selected);
                    break;
                }
            case MSG_SC_OK:
                if (Selected() < 0)
                    break;
                *model         = emu88h_model_key(Selected());
                *factory_reset = reset_box->Value() == B_CONTROL_ON;
                *fast_boot     = boot_box->Value() == B_CONTROL_ON;
                *scale         = panel_scale->Value(0);
                *accepted      = true;
                Quit();
                break;
            case MSG_SC_CANCEL:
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
        LampItem *item = dynamic_cast<LampItem *>(models->ItemAt(models->CurrentSelection()));
        return item ? item->model : -1;
    }

    static void Empty(BListView *list)
    {
        while (BListItem *item = list->RemoveItem((int32) 0))
            delete item;
    }

    void FillModels(int select)
    {
        int row = 0;
        Empty(models);
        for (int i = 0; i < emu88h_model_count(); i++) {
            const int   m     = emu88h_model_at(i);
            const bool  avail = emu88h_model_available(m);
            std::string name  = emu88h_model_name(m);
            if (!avail)
                name += " (unavailable)";
            LampItem *item = new LampItem({ 1.0f }, avail ? LED_GREEN : LED_OFF, { name }, !avail);
            item->model    = m;
            models->AddItem(item);
            if (m == select)
                row = i;
        }
        models->Select(row);
        models->ScrollToSelection();
        ShowModel();
    }

    static std::string SizeText(uint32_t size)
    {
        if ((size >= (1u << 20)) && !(size & ((1u << 20) - 1)))
            return std::to_string(size >> 20) + " MiB";
        return std::to_string(size >> 10) + " KiB";
    }

    void ShowModel()
    {
        const int m = Selected();
        Empty(roms);
        detail->SetText("");
        ok->SetEnabled((m >= 0) && emu88h_model_available(m));
        if (m < 0)
            return;

        std::vector<emu88h_rom_t> list(48);
        const int                 n = std::min(emu88h_model_roms(m, list.data(), 48), 48);
        for (int i = 0; i < n; i++) {
            const emu88h_rom_t &r    = list[i];
            rgb_color           lamp = LED_GREEN;
            std::string         file = r.file;
            switch (r.status) {
                case EMU88H_ROM_OK:
                    break;
                case EMU88H_ROM_UNVERIFIED:
                    lamp = LED_YELLOW;
                    file += " (not a known dump)";
                    break;
                case EMU88H_ROM_DERIVED:
                    file = "(supplied by another image)";
                    break;
                case EMU88H_ROM_ALTERNATIVE:
                    lamp = LED_OFF;
                    file = "(optional: a chip of the image above)";
                    break;
                default:
                    lamp = LED_RED;
                    file = "missing";
                    break;
            }

            /* The checksum: the file's own, or for an image not found the
               first known dump's (all of them in the text below the list,
               as a board's firmware revisions each have one). */
            std::string md5   = r.md5;
            std::string known = r.known;
            while (!known.empty() && (known.back() == '\n'))
                known.pop_back();
            if (md5.empty() && !known.empty()) {
                md5              = known.substr(0, known.find_first_of(" \n"));
                const int others = std::count(known.begin(), known.end(), '\n');
                if (others > 0)
                    md5 += " (or " + std::to_string(others) + ((others == 1) ? " other)" : " others)");
            }
            LampItem *item = new LampItem(rom_columns, lamp, { r.label, file, md5, r.names, SizeText(r.size) }, false);
            item->note     = std::string(r.label) + ": " + file + (md5.empty() ? "" : (", MD5 " + md5)) + ". Accepted names: "
                + r.names + ".\n"
                + (known.empty() ? "No reference checksum is registered for this image: its name and size identify it."
                                 : ("Known dumps:\n" + known));
            roms->AddItem(item);
        }

        char note[512] = "";
        emu88h_model_note(m, note, sizeof(note));
        if (emu88h_model_available(m))
            status->SetText((std::string("All ROM images found: the ") + emu88h_model_name(m) + " is ready.").c_str());
        else if (note[0])
            status->SetText(note);
        else
            status->SetText("Unavailable: put the missing images in the ROM folder (any file name; known dumps are "
                            "recognized by their contents), then Rescan.");
    }

    bool        *accepted;
    std::string *model;
    int         *factory_reset;
    int         *fast_boot;
    int         *scale;

    std::vector<float> rom_columns;
    BListView         *models;
    BListView         *roms;
    BTextView         *status;
    BTextView         *detail;
    BCheckBox         *reset_box;
    BCheckBox         *boot_box;
    Choice            *panel_scale;
    BButton           *ok;
};

static BMessenger panel_window; /* the front panel, while it is open */

bool
haiku_soundcanvas_configure(BWindow *parent)
{
    bool        accepted      = false;
    std::string model         = config_model();
    int         factory_reset = config_int("factory_reset", 1);
    int         fast_boot     = config_int("fast_boot", 0);
    int         scale         = config_int("panel_scale", 0);
    (new SoundCanvasConfigWindow(parent, &accepted, &model, &factory_reset, &fast_boot, &scale))->Go();
    if (!accepted)
        return false;

    bool changed = false;
    if (config_model() != model) {
        config_set_string(config_section(), const_cast<char *>("model"), const_cast<char *>(model.c_str()));
        changed = true;
    }
    if (config_int("factory_reset", 1) != factory_reset) {
        set_config_int("factory_reset", factory_reset);
        changed = true;
    }
    if (config_int("fast_boot", 0) != fast_boot) {
        set_config_int("fast_boot", fast_boot);
        changed = true;
    }

    /* Only the panel's look: no restart of the board, applied to an open
       panel at once. */
    if (config_int("panel_scale", 0) != scale) {
        set_config_int("panel_scale", scale);
        config_save();
        if (scale)
            panel_window.SendMessage(MSG_SC_SIZE);
    }
    return changed;
}

/* --------------------------------------------------------- the front panel */

static const float PANEL_W = 612;
static const float PANEL_H = 187;

enum Face {
    FACE_ALL, /* SC-88 mode switches: a lit face when their lamp is on */
    FACE_ROUND,
    FACE_PREVIEW,
    FACE_PLAIN,
    FACE_LEFT,
    FACE_RIGHT,
    FACE_PART_LEFT,
    FACE_PART_RIGHT,
    FACE_8850, /* SC-8850 switches */
    FACE_8850_LED,
    FACE_8850_PREVIEW,
    LAMP_SELECT, /* lamps without a switch */
    LAMP_EFX,
    LAMP_CM_MIDI
};

struct Control {
    BRect       rect; /* left, top, width, height, in the skin's units */
    Face        face;
    int         bit; /* switch, -1 for a lamp */
    int         led; /* lamp bit, -1 for none */
    const char *label;
};

/* A picture by name, decoded once and kept. */
static BBitmap *
picture(const std::string &name)
{
    static std::map<std::string, BBitmap *> cache;
    auto                                    found = cache.find(name);
    if (found != cache.end())
        return found->second;

    BBitmap *bitmap = nullptr;
    for (const haiku_png_t *png = haiku_soundcanvas_pngs; png->name != nullptr; png++) {
        if (name == png->name) {
            BMemoryIO io(png->data, png->end - png->data);
            bitmap = BTranslationUtils::GetBitmap(&io);
            break;
        }
    }
    cache[name] = bitmap;
    return bitmap;
}

/* Keys, 88emuPlayer's (Emu88EditorBindings.h): the character without its
   modifiers, or one of these. */
enum {
    KEY_SHIFT = 0x200,
    KEY_F1    = 0x201,
    KEY_F2,
    KEY_F3,
    KEY_F4
};

struct KeyBinding {
    int key;
    int bit;
};

static const KeyBinding sc88_keys[] = {
    { 'w', 6 }, { 'e', 5 }, { '1', 2 }, { '2', 1 }, { '3', 24 }, { '4', 25 }, { B_TAB, 7 }, { 'r', 22 }, { 't', 14 },
    { 'y', 3 }, { 'u', 4 }, { 'i', 16 }, { 'o', 17 }, { 'p', 20 }, { '[', 21 }, { 'a', 8 }, { 's', 9 }, { 'd', 12 },
    { 'f', 13 }, { 'g', 18 }, { 'h', 19 }, { 'j', 10 }, { 'k', 11 }, { 'z', 26 }, { 'x', 27 }, { 'c', 28 }, { 'v', 29 },
    { 'b', 30 }, { 'n', 31 }, { 0, 0 }
};

static const KeyBinding sc8850_keys[] = {
    { 'e', 0 }, { B_LEFT_ARROW, 1 }, { B_RIGHT_ARROW, 2 }, { 'd', 3 }, { 'v', 4 }, { 'n', 5 }, { 'x', 6 },
    { B_BACKSPACE, 7 }, { B_ENTER, 8 }, { KEY_SHIFT, 9 }, { 's', 10 }, { 'm', 11 }, { '-', 12 }, { '=', 13 }, { '+', 13 },
    { KEY_F1, 14 }, { KEY_F2, 15 }, { KEY_F3, 16 }, { KEY_F4, 17 }, { 'i', 18 }, { B_SPACE, 19 }, { 'p', 20 }, { 0, 0 }
};

static const KeyBinding la_keys[] = {
    { '1', 0 }, { '2', 1 }, { '3', 2 }, { '4', 8 }, { '5', 9 }, { 'r', 10 }, { 'g', 3 }, { 's', 11 }, { 'v', 4 },
    { 'm', 12 }, { 0, 0 }
};

static bool
la_buttons(int model)
{
    return (model == EMU88H_MT32_OLD) || (model == EMU88H_MT32_NEW) || (model == EMU88H_CM32L)
        || (model == EMU88H_CM32LN) || (model == EMU88H_CM64);
}

/* left, top, width, height */
static BRect
lcd_rect(int model, unsigned screen)
{
    if (screen)
        return BRect(162, 81, 218, 20);
    switch (model) {
        case EMU88H_SC8850:
            return BRect(165, 28, 175, 70);
        case EMU88H_CM32P:
        case EMU88H_CM64:
            return BRect(162, 23, 218, 41);
        case EMU88H_CM32L:
        case EMU88H_CM32LN:
        case EMU88H_MT32_OLD:
        case EMU88H_MT32_NEW:
            return BRect(162, 34, 218, 20);
        case EMU88H_SC8820:
            return BRect(164, 28, 180, 71);
        default:
            return BRect(156, 22, 209, 76);
    }
}

static const BRect VOLUME_KNOB(112, 24, 28, 28);
static const BRect VALUE_KNOB(517, 17, 76, 76);
static const uint32_t PUSH_BIT = 1u << 19;

class SoundCanvasView : public BView {
public:
    SoundCanvasView(BRect frame, emu88h_t *board, const BMessenger &main)
        : BView(frame, "panel", B_FOLLOW_ALL_SIDES, B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE | B_PULSE_NEEDED | B_NAVIGABLE)
        , board(board)
        , main(main)
        , model(emu88h_model(board))
        , panel(emu88h_model_panel(model))
        , gain(emu88h_gain(board))
    {
        SetViewColor(B_TRANSPARENT_COLOR);
        BuildControls();
        for (unsigned s = 0; s < 2; s++) {
            int w;
            int h;
            if (((s == 0) || emu88h_model_has_second_lcd(model)) && emu88h_lcd_size(model, s, &w, &h))
                lcd[s] = new BBitmap(BRect(0, 0, w - 1, h - 1), B_RGBA32);
        }
    }

    ~SoundCanvasView() override
    {
        emu88h_set_buttons(board, 0);
        emu88h_release(board);
        delete lcd[0];
        delete lcd[1];
    }

    void AttachedToWindow() override
    {
        BView::AttachedToWindow();
        MakeFocus(true);
        Pulse();
    }

    void Draw(BRect update) override;
    void Pulse() override;
    void MouseDown(BPoint where) override;
    void MouseMoved(BPoint where, uint32 transit, const BMessage *drag) override;
    void MouseUp(BPoint where) override;
    void KeyDown(const char *bytes, int32 count) override;
    void KeyUp(const char *bytes, int32 count) override;
    void WindowActivated(bool active) override;
    void MessageReceived(BMessage *message) override;

    void TogglePower(bool supply);
    void Restart();
    void PushEnd();
    void ShowKeys();

private:
    void BuildControls();
    void SendButtons();
    void SetGain(int value, bool save);
    int  KeyButton(int key) const;
    int  CurrentKey() const;

    float Scale() const { return std::min((Bounds().Width() + 1) / PANEL_W, (Bounds().Height() + 1) / PANEL_H); }

    /* From left, top, width, height in the skin's units to a place in the view. */
    BRect Place(float x, float y, float w, float h) const
    {
        const float s  = Scale();
        const float ox = (Bounds().Width() + 1 - (PANEL_W * s)) / 2;
        const float oy = (Bounds().Height() + 1 - (PANEL_H * s)) / 2;
        return BRect(ox + (x * s), oy + (y * s), ox + ((x + w) * s) - 1, oy + ((y + h) * s) - 1);
    }
    BRect Place(const BRect &r) const { return Place(r.left, r.top, r.right, r.bottom); }

    void Blit(const char *name, BRect to) { Blit(name, to, BRect()); }
    void Blit(const char *name, BRect to, BRect from)
    {
        const BBitmap *bitmap = picture(name);
        if (bitmap != nullptr)
            DrawBitmap(bitmap, from.IsValid() ? from : bitmap->Bounds(), to, B_FILTER_BITMAP_BILINEAR);
    }

    const Control *ControlAt(BPoint where) const
    {
        for (const Control &c : controls) {
            if ((c.bit >= 0) && Place(c.rect).InsetByCopy(-1, -1).Contains(where))
                return &c;
        }
        return nullptr;
    }
    bool OnVolume(BPoint where) const { return Place(VOLUME_KNOB).InsetByCopy(-4, -4).Contains(where); }
    bool OnValue(BPoint where) const { return (panel == EMU88H_PANEL_SC8850) && Place(VALUE_KNOB).Contains(where); }

    emu88h_t  *board;
    BMessenger main;
    int        model;
    int        panel;
    int        gain;

    std::vector<Control> controls;
    uint32_t             pointer_buttons  = 0;
    uint32_t             keyboard_buttons = 0;
    uint32_t             sent_buttons     = ~0u;
    uint32_t             leds             = 0;
    int                  state            = -1;
    bool                 power_key_down   = false;

    BBitmap *lcd[2]          = { nullptr, nullptr };
    uint64_t lcd_revision[2] = { ~0ull, ~0ull };
    int      lcd_powered[2]  = { 1, 1 };

    int         value_detent = 0; /* the SC-8850's VALUE encoder, for its knurl */
    int         drag_knob    = 0; /* 1 volume, 2 VALUE */
    BPoint      drag_origin;
    double      drag_accum = 0;
    bool        drag_moved = false;
    std::string tip;
};

void
SoundCanvasView::BuildControls()
{
    const uint32_t mask     = emu88h_model_button_mask(model);
    const bool     extended = (model == EMU88H_SC88) || (model == EMU88H_SC88PRO);
    const auto     add      = [this, mask](float x, float y, float w, float h, Face face, int bit, int led, const char *label) {
        if ((bit < 0) || (mask & (1u << bit)))
            controls.push_back({ BRect(x, y, w, h), face, bit, led, label });
    };

    if (panel == EMU88H_PANEL_SC88) {
        const bool sc55 = !extended && (model != EMU88H_SC88VL);
        add(420, 14, 15, 15, FACE_ALL, 6, 0, "ALL (W)");
        add(420, 40, 15, 15, FACE_ROUND, 5, 1, "MUTE (E)");
        if (!sc55) {
            add(420, 66, 15, 15, FACE_ROUND, 2, 2, "SC-55 MAP (1)");
            add(420, 92, 15, 15, FACE_ROUND, 1, 3, (model == EMU88H_SC88PRO) ? "SC-88 MAP (2)" : "EQ (2)");
            add(116, 78, 20, 20, FACE_PREVIEW, 7, -1, "PREVIEW (Tab)");
        }
        if (extended) {
            add(311, 166, 27, 9, FACE_PLAIN, 24, -1, "USER INST (3)");
            add(339, 166, 27, 9, FACE_PLAIN, 25, -1, "SELECT (4)");
        }
        add(472, 14, 13, 13, FACE_PART_LEFT, 22, -1, "PART left (R)");
        add(500, 14, 13, 13, FACE_PART_RIGHT, 14, -1, "PART right (T)");
        add(538, 17, 27, 9, FACE_LEFT, 3, -1, "INSTRUMENT left (Y)");
        add(566, 17, 27, 9, FACE_RIGHT, 4, -1, "INSTRUMENT right (U)");
        add(465, 43, 27, 9, FACE_LEFT, 20, -1, "LEVEL left (P)");
        add(493, 43, 27, 9, FACE_RIGHT, 21, -1, "LEVEL right ([)");
        add(538, 43, 27, 9, FACE_LEFT, 12, -1, "PAN left (D)");
        add(566, 43, 27, 9, FACE_RIGHT, 13, -1, "PAN right (F)");
        add(465, 69, 27, 9, FACE_LEFT, 18, -1, "REVERB left (G)");
        add(493, 69, 27, 9, FACE_RIGHT, 19, -1, "REVERB right (H)");
        add(538, 69, 27, 9, FACE_LEFT, 10, -1, "CHORUS left (J)");
        add(566, 69, 27, 9, FACE_RIGHT, 11, -1, "CHORUS right (K)");
        add(465, 95, 27, 9, FACE_LEFT, 16, -1, "KEY SHIFT left (I)");
        add(493, 95, 27, 9, FACE_RIGHT, 17, -1, "KEY SHIFT right (O)");
        add(538, 95, 27, 9, FACE_LEFT, 8, -1, "MIDI CH left (A)");
        add(566, 95, 27, 9, FACE_RIGHT, 9, -1, "MIDI CH right (S)");
        if (extended) {
            add(392, 166, 27, 9, FACE_LEFT, 26, -1, "VIB RATE / EFX TYPE left (Z)");
            add(420, 166, 27, 9, FACE_RIGHT, 27, -1, "VIB RATE / EFX TYPE right (X)");
            add(465, 166, 27, 9, FACE_LEFT, 28, -1, "VIB DEPTH / EFX PARAM left (C)");
            add(493, 166, 27, 9, FACE_RIGHT, 29, -1, "VIB DEPTH / EFX PARAM right (V)");
            add(538, 166, 27, 9, FACE_LEFT, 30, -1, "VIB DELAY / EFX VALUE left (B)");
            add(566, 166, 27, 9, FACE_RIGHT, 31, -1, "VIB DELAY / EFX VALUE right (N)");
            add(378.25, 132, 8.3467, 8, LAMP_SELECT, -1, 4, "");
            add(378.25, 143, 8.3467, 8, LAMP_SELECT, -1, 5, "");
            add(378.25, 154, 8.3467, 8, LAMP_SELECT, -1, 6, "");
            add(287.5, 165.5, 9, 9, LAMP_EFX, -1, 7, "");
        }
    } else if (panel == EMU88H_PANEL_SC8850) {
        add(400, 20, 17, 17, FACE_8850_LED, 0, 0, "EDIT (E)");
        add(439, 20, 17, 17, FACE_8850, 1, -1, "PART left (Left)");
        add(478, 20, 17, 17, FACE_8850, 2, -1, "PART right (Right)");
        add(400, 46, 17, 17, FACE_8850_LED, 3, 1, "DRUM (D)");
        add(439, 46, 17, 17, FACE_8850, 4, -1, "VARIATION (V)");
        add(478, 46, 17, 17, FACE_8850, 5, -1, "INSTRUMENT (N)");
        add(400, 72, 17, 17, FACE_8850_LED, 6, 2, "EFFECTS (X)");
        add(439, 72, 17, 17, FACE_8850, 7, -1, "EXIT (Backspace)");
        add(478, 72, 17, 17, FACE_8850, 8, -1, "ENTER (Return)");
        add(400, 102, 17, 17, FACE_8850_LED, 9, 3, "SHIFT (Shift)");
        add(439, 102, 17, 17, FACE_8850_LED, 10, 4, "SOLO (S)");
        add(478, 102, 17, 17, FACE_8850_LED, 11, 5, "MUTE (M)");
        add(517, 102, 17, 17, FACE_8850, 12, -1, "DEC (-)");
        add(556, 102, 17, 17, FACE_8850, 13, -1, "INC (=)");
        add(178, 149, 17, 17, FACE_8850, 14, -1, "F1");
        add(222, 149, 17, 17, FACE_8850, 15, -1, "F2");
        add(266, 149, 17, 17, FACE_8850, 16, -1, "F3");
        add(310, 149, 17, 17, FACE_8850, 17, -1, "F4");
        add(354, 149, 17, 17, FACE_8850, 18, -1, "INST MAP (I)");
        add(114, 76, 24, 25, FACE_8850_PREVIEW, 20, -1, "PREVIEW (P)");
    } else if (panel == EMU88H_PANEL_CM)
        add(461, 116, 21, 18, LAMP_CM_MIDI, -1, 0, "");
}

void
SoundCanvasView::Draw(BRect)
{
    static const BRect sheet_8850(108, 66, 157, 116);
    static const BRect sheet_8850_led_off(14, 159, 64, 207);
    static const BRect sheet_8850_led_on(96, 149, 158, 212);
    static const BRect sheet_8850_preview(0, 54, 77, 132);

    const std::string artwork = std::string(emu88h_model_artwork(model)) + "_panel";
    const BRect       skin    = Place(0, 0, PANEL_W, PANEL_H);
    BRegion           around(Bounds());
    around.Exclude(skin);
    SetHighColor(0, 0, 0);
    FillRegion(&around);
    SetDrawingMode(B_OP_COPY);
    FillRect(skin);
    SetDrawingMode(B_OP_ALPHA);
    SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
    Blit(artwork.c_str(), skin);

    /* The displays. */
    const bool on = state == EMU88H_STATE_ON;
    for (unsigned s = 0; s < 2; s++) {
        if (lcd[s] == nullptr)
            continue;
        const BRect dp = lcd_rect(model, s);
        const BRect r  = Place(dp);
        const bool  no = (state == EMU88H_STATE_OFF) || (state == EMU88H_STATE_FAILED);
        if (no || (on && !lcd_powered[s])) { /* standby: the glass has no supply */
            SetHighColor(0x27, 0x2c, 0x29);
            FillRect(r);
        }
        if (no && (s == 0)) {
            const char *text = (state == EMU88H_STATE_FAILED) ? "ROM error" : "Power Off";
            SetFontSize(std::max(8.0f, roundf(r.Height() * ((dp.bottom > 30) ? 0.16f : 0.5f))));
            font_height fh;
            GetFontHeight(&fh);
            SetHighColor(0x81, 0x87, 0x7f);
            DrawString(text, BPoint(r.left + ((r.Width() - StringWidth(text)) / 2),
                                    r.top + ((r.Height() + fh.ascent - fh.descent) / 2)));
        }
        if (on && lcd_powered[s])
            DrawBitmap(lcd[s], lcd[s]->Bounds(), r, B_FILTER_BITMAP_BILINEAR);
    }

    /* Lamps and switches. */
    const uint32_t held = pointer_buttons | keyboard_buttons;
    const bool     pro  = (model == EMU88H_SC88PRO) || (model == EMU88H_VEGSPRO);
    for (const Control &c : controls) {
        const BRect r   = Place(c.rect);
        const float x   = c.rect.left;
        const float y   = c.rect.top;
        const bool  lit = (c.led >= 0) && (leds & (1u << c.led));
        switch (c.face) {
            case FACE_ALL:
            case FACE_ROUND:
                Blit(lit ? "button_led_on" : ((c.face == FACE_ALL) ? "button_all" : "button_round"), Place(x - 0.5f, y - 0.5f, 16, 16));
                break;
            case FACE_PREVIEW:
                Blit("preview", r);
                break;
            case FACE_PLAIN:
                Blit("button_plain", r);
                break;
            case FACE_LEFT:
                Blit("button_left", r);
                break;
            case FACE_RIGHT:
                Blit("button_right", r);
                break;
            case FACE_PART_LEFT:
                Blit("button_part_left", r);
                break;
            case FACE_PART_RIGHT:
                Blit("button_part_right", r);
                break;
            case FACE_8850:
                Blit("sc8850_assets", Place(x + 2, y + 0.6f, 16.667f, 17), sheet_8850);
                break;
            case FACE_8850_LED:
                if (lit)
                    Blit("sc8850_assets", Place(x - 2, y - 3.133f, 21, 21.333f), sheet_8850_led_on);
                else
                    Blit("sc8850_assets", Place(x + 1.667f, y + 1.2f, 17, 16.333f), sheet_8850_led_off);
                break;
            case FACE_8850_PREVIEW:
                Blit("sc8850_assets", Place(x + 0.5f, y - 0.3f, 26, 26.333f), sheet_8850_preview);
                break;
            case LAMP_SELECT:
                Blit(lit ? "selector_led_on" : "selector_led_off", r);
                break;
            case LAMP_EFX:
                if (pro) {
                    const bool green = leds & 0x80;
                    const bool red   = leds & 0x100;
                    Blit((green && red) ? "efx_led_amber" : (green ? "efx_led_green" : (red ? "efx_led_on" : "efx_led_off")), r);
                } else
                    Blit(lit ? "efx_led_on" : "efx_led_off", r);
                break;
            case LAMP_CM_MIDI:
                if (lit)
                    Blit("cm_led_on", r);
                break;
        }
        if ((c.bit >= 0) && (held & (1u << c.bit))) {
            const float radius = std::min(r.Width(), r.Height()) / 2;
            SetHighColor(0, 0, 0, 90);
            FillRoundRect(r, radius, radius);
        }
    }

    /* The VOLUME knob, and the SC-8850's endless VALUE encoder. */
    const int frame = std::max(0, std::min(30, (int) lroundf(gain / 200.0f * 30)));
    Blit("knob", Place(VOLUME_KNOB), BRect(0, frame * 64, 63, (frame * 64) + 63));
    if (panel == EMU88H_PANEL_SC8850) {
        const int turn = ((value_detent % 4) + 4) % 4;
        Blit("value_knob", Place(VALUE_KNOB), BRect(0, turn * 128, 127, (turn * 128) + 127));
    }
    SetDrawingMode(B_OP_COPY);
}

void
SoundCanvasView::Pulse()
{
    bool dirty = false;

    const int s = emu88h_state(board);
    if (s != state) {
        state = s;
        dirty = true;
    }
    const uint32_t l = emu88h_leds(board);
    if (l != leds) {
        leds  = l;
        dirty = true;
    }
    for (unsigned i = 0; i < 2; i++) {
        if ((lcd[i] != nullptr)
            && emu88h_lcd_render(board, i, static_cast<uint32_t *>(lcd[i]->Bits()), &lcd_revision[i], &lcd_powered[i]))
            dirty = true;
    }
    if (dirty)
        Invalidate();
}

void
SoundCanvasView::SendButtons()
{
    const uint32_t b = pointer_buttons | keyboard_buttons;
    if (b != sent_buttons) {
        sent_buttons = b;
        emu88h_set_buttons(board, b);
    }
    Invalidate();
}

void
SoundCanvasView::TogglePower(bool supply)
{
    if (!supply && emu88h_model_power_standby(model) && (state == EMU88H_STATE_ON)) {
        keyboard_buttons |= 1u; /* POWER, a key the firmware reads: held as long as Q is */
        SendButtons();
        return;
    }
    if ((state == EMU88H_STATE_OFF) || (state == EMU88H_STATE_FAILED))
        emu88h_set_power(board, 1, pointer_buttons | keyboard_buttons);
    else
        emu88h_set_power(board, 0, 0);
    Pulse();
}

void
SoundCanvasView::Restart()
{
    emu88h_set_power(board, 0, 0);
    emu88h_set_power(board, 1, 0);
    Pulse();
}

void
SoundCanvasView::SetGain(int value, bool save)
{
    gain = std::max(0, std::min(200, value));
    emu88h_set_gain(board, gain);
    if (save) {
        BMessage msg(MSG_SC_SET);
        msg.AddInt32("output_gain", gain);
        msg.AddBool("save", true);
        main.SendMessage(&msg);
    }
    Invalidate();
}

void
SoundCanvasView::MouseDown(BPoint where)
{
    int32 buttons = 0;
    int32 clicks  = 1;
    Window()->CurrentMessage()->FindInt32("buttons", &buttons);
    Window()->CurrentMessage()->FindInt32("clicks", &clicks);
    MakeFocus(true);

    if (buttons & B_SECONDARY_MOUSE_BUTTON) {
        const bool  off  = (state == EMU88H_STATE_OFF) || (state == EMU88H_STATE_FAILED);
        BPopUpMenu *menu = new BPopUpMenu("panel", false, false);
        menu->SetAsyncAutoDestruct(true);
        menu->AddItem(new BMenuItem(off ? "Power on" : "Power off", new BMessage(MSG_SC_POWER)));
        menu->AddItem(new BMenuItem("Restart", new BMessage(MSG_SC_RESTART)));
        menu->AddSeparatorItem();
        menu->AddItem(new BMenuItem("Default size", new BMessage(MSG_SC_SIZE)));
        menu->AddItem(new BMenuItem("Keyboard shortcuts" B_UTF8_ELLIPSIS, new BMessage(MSG_SC_KEYS)));
        menu->SetTargetForItems(Window());
        menu->Go(ConvertToScreen(where), true, false, true);
        return;
    }
    if (!(buttons & B_PRIMARY_MOUSE_BUTTON))
        return;

    SetMouseEventMask(B_POINTER_EVENTS, B_LOCK_WINDOW_FOCUS);
    if (OnVolume(where)) {
        if (clicks == 2) {
            SetGain(100, true);
            return;
        }
        drag_knob = 1;
    } else if (OnValue(where))
        drag_knob = 2;
    if (drag_knob) {
        drag_origin = where;
        drag_accum  = 0;
        drag_moved  = false;
        return;
    }
    if (const Control *c = ControlAt(where)) {
        pointer_buttons |= 1u << c->bit;
        SendButtons();
    }
}

void
SoundCanvasView::MouseMoved(BPoint where, uint32 transit, const BMessage *drag)
{
    if (drag_knob) {
        const double moved = (drag_origin.y - where.y) + (where.x - drag_origin.x);
        drag_origin        = where;
        drag_moved |= moved != 0;
        /* 2 % per unit of the skin, or 7 units per detent, the skin's feel. */
        drag_accum += moved / Scale() * ((drag_knob == 1) ? 2.0 : (1.0 / 7.0));
        const int step = static_cast<int>(drag_accum);
        if (step) {
            drag_accum -= step;
            if (drag_knob == 1)
                SetGain(gain + step, false);
            else {
                value_detent += step;
                emu88h_turn_encoder(board, step);
                Invalidate();
            }
        }
        return;
    }

    std::string text;
    if ((transit != B_EXITED_VIEW) && (transit != B_OUTSIDE_VIEW)) {
        if (const Control *c = ControlAt(where))
            text = c->label;
        else if (OnVolume(where))
            text = "VOLUME " + std::to_string(gain) + " % (drag or scroll; double-click for 100 %)";
        else if (OnValue(where))
            text = "VALUE: drag or scroll to turn, click to push (Space)";
    }
    if (text != tip) {
        tip = text;
        SetToolTip(tip.empty() ? nullptr : tip.c_str());
    }
    BView::MouseMoved(where, transit, drag);
}

void
SoundCanvasView::MouseUp(BPoint)
{
    if (drag_knob == 1)
        SetGain(gain, true);
    else if ((drag_knob == 2) && !drag_moved) {
        /* A click without a turn pushes the encoder, for long enough for
           the panel scan. */
        pointer_buttons |= PUSH_BIT;
        SendButtons();
        BMessage msg(MSG_SC_PUSH_END);
        BMessageRunner::StartSending(BMessenger(Window()), &msg, 80000, 1);
    }
    drag_knob = 0;
    if (pointer_buttons & ~PUSH_BIT) {
        pointer_buttons &= PUSH_BIT;
        SendButtons();
    }
}

void
SoundCanvasView::PushEnd()
{
    pointer_buttons &= ~PUSH_BIT;
    SendButtons();
}

/* The key of the message being handled, as the tables have it. */
int
SoundCanvasView::CurrentKey() const
{
    const BMessage *msg = Window()->CurrentMessage();
    const int32     raw = msg->GetInt32("raw_char", 0);
    if (raw == B_FUNCTION_KEY) {
        const int32 key = msg->GetInt32("key", 0);
        return ((key >= B_F1_KEY) && (key <= B_F4_KEY)) ? (KEY_F1 + (key - B_F1_KEY)) : -1;
    }
    return ((raw >= 'A') && (raw <= 'Z')) ? (raw + 32) : raw;
}

int
SoundCanvasView::KeyButton(int key) const
{
    const KeyBinding *table = (panel == EMU88H_PANEL_SC8850) ? sc8850_keys : (la_buttons(model) ? la_keys : sc88_keys);
    for (; table->key != 0; table++) {
        if (table->key == key)
            return (emu88h_model_button_mask(model) & (1u << table->bit)) ? table->bit : -1;
    }
    return -1;
}

void
SoundCanvasView::KeyDown(const char *bytes, int32 count)
{
    const BMessage *msg    = Window()->CurrentMessage();
    const int       key    = CurrentKey();
    const bool      repeat = msg->GetInt32("be:key_repeat", 0) != 0;

    if (key == 'q') {
        if (!repeat && !power_key_down)
            TogglePower((msg->GetInt32("modifiers", 0) & B_SHIFT_KEY) != 0);
        power_key_down = true;
        return;
    }
    if (emu88h_model_has_knob(model) && ((key == B_UP_ARROW) || (key == B_DOWN_ARROW))) {
        emu88h_turn_encoder(board, (key == B_UP_ARROW) ? 1 : -1);
        return;
    }
    if (repeat)
        return;
    const int bit = KeyButton(key);
    if (bit < 0) {
        BView::KeyDown(bytes, count);
        return;
    }
    keyboard_buttons |= 1u << bit;
    SendButtons();
}

void
SoundCanvasView::KeyUp(const char *, int32)
{
    const int key = CurrentKey();
    if (key == 'q') {
        power_key_down = false;
        if (emu88h_model_power_standby(model)) {
            keyboard_buttons &= ~1u;
            SendButtons();
        }
        return;
    }
    const int bit = KeyButton(key);
    if (bit >= 0) {
        keyboard_buttons &= ~(1u << bit);
        SendButtons();
    }
}

void
SoundCanvasView::WindowActivated(bool active)
{
    if (active)
        return;
    /* Keys released elsewhere never come back here. */
    keyboard_buttons = 0;
    power_key_down   = false;
    SendButtons();
}

void
SoundCanvasView::MessageReceived(BMessage *message)
{
    if (message->what == B_MODIFIERS_CHANGED) {
        const int bit = KeyButton(KEY_SHIFT);
        if (bit >= 0) {
            const uint32_t before = keyboard_buttons;
            if (message->GetInt32("modifiers", 0) & B_SHIFT_KEY)
                keyboard_buttons |= 1u << bit;
            else
                keyboard_buttons &= ~(1u << bit);
            if (keyboard_buttons != before)
                SendButtons();
        }
        return;
    }
    if (message->what == B_MOUSE_WHEEL_CHANGED) {
        const int steps = -static_cast<int>(lroundf(message->GetFloat("be:wheel_delta_y", 0)));
        BPoint    where;
        uint32    buttons;
        GetMouse(&where, &buttons, false);
        if (steps && OnVolume(where))
            SetGain(gain + (steps * 5), true);
        else if (steps && OnValue(where)) {
            value_detent += steps;
            emu88h_turn_encoder(board, steps);
            Invalidate();
        }
        return;
    }
    BView::MessageReceived(message);
}

void
SoundCanvasView::ShowKeys()
{
    std::string keys;
    if (panel == EMU88H_PANEL_SC8850)
        keys = "Q power; E EDIT, D DRUM, X EFFECTS, Left/Right PART, V VARIATION, N INSTRUMENT, I INST MAP, -/= DEC/INC, "
               "Space VALUE push, Backspace EXIT, Return ENTER, Shift SHIFT, S SOLO, M MUTE, P PREVIEW, F1-F4.";
    else if (la_buttons(model))
        keys = std::string("Q power; 1-5 PART, R RHYTHM, G SOUND GROUP, S SOUND, V VOLUME, M MASTER VOLUME")
            + (emu88h_model_has_knob(model) ? ", Up/Down the VOLUME/VALUE knob." : ".");
    else
        keys = std::string("Q power") + (emu88h_model_power_standby(model) ? " (standby; Shift+Q the supply)" : "")
            + "; W ALL, E MUTE, R/T PART, Y/U INSTRUMENT, P/[ LEVEL, D/F PAN, G/H REVERB, J/K CHORUS, I/O KEY SHIFT, "
              "A/S MIDI CH, 1/2 SC-55/SC-88 MAP, Tab PREVIEW, 3/4 USER INST/SELECT, Z X C V B N the bottom row.";
    BAlert *alert = new BAlert("Keyboard shortcuts", keys.c_str(), "OK");
    alert->SetShortcut(0, B_ESCAPE);
    alert->Go(nullptr);
}

class SoundCanvasWindow : public BWindow {
public:
    SoundCanvasWindow(BWindow *main_window, emu88h_t *board, bool focus)
        : BWindow(BRect(0, 0, 1039, 316),
                  (std::string("Roland Sound Canvas - ") + emu88h_model_name(emu88h_model(board))).c_str(),
                  B_TITLED_WINDOW_LOOK, B_NORMAL_WINDOW_FEEL,
                  B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS | (focus ? 0 : B_AVOID_FRONT))
        , main(main_window)
        , placed(false)
    {
        const int scale = config_int("panel_scale", 0);
        SetPanelWidth(scale ? lroundf(PANEL_W * scale / 100) : config_int("panel_width", 1040));
        SetSizeLimits(PANEL_W / 4, 32768, PANEL_H / 4, 32768);
        view = new SoundCanvasView(Bounds(), board, main);
        AddChild(view);

        const int   x = config_int("panel_x", INT_MIN);
        const int   y = config_int("panel_y", INT_MIN);
        const BRect f = main_window->DecoratorFrame();
        if ((x != INT_MIN) && (y != INT_MIN) && BScreen(main_window).Frame().Contains(BPoint(x + 40, y + 20)))
            MoveTo(x, y);
        else
            MoveTo(f.left + 5, f.bottom + 30);
        MoveOnScreen();
        SetPulseRate(33000);
        placed = true;
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_SC_POWER:
                view->TogglePower(true);
                break;
            case MSG_SC_RESTART:
                view->Restart();
                break;
            case MSG_SC_PUSH_END:
                view->PushEnd();
                break;
            case MSG_SC_KEYS:
                view->ShowKeys();
                break;
            case MSG_SC_SIZE:
                {
                    const int scale = config_int("panel_scale", 0);
                    SetPanelWidth(scale ? lroundf(PANEL_W * scale / 100) : 1040);
                    break;
                }
            default:
                BWindow::MessageReceived(message);
                break;
        }
    }

    void FrameMoved(BPoint where) override
    {
        BWindow::FrameMoved(where);
        SavePlacement(false);
    }

    void FrameResized(float width, float height) override
    {
        BWindow::FrameResized(width, height);
        SavePlacement(false);
    }

    bool QuitRequested() override
    {
        SavePlacement(true);
        return true;
    }

private:
    void SetPanelWidth(int width) { ResizeTo(width - 1, roundf(width * PANEL_H / PANEL_W) - 1); }

    void SavePlacement(bool save)
    {
        if (!placed || IsMinimized())
            return;
        BMessage msg(MSG_SC_SET);
        msg.AddInt32("panel_x", static_cast<int32>(Frame().left));
        msg.AddInt32("panel_y", static_cast<int32>(Frame().top));
        msg.AddInt32("panel_width", Frame().IntegerWidth() + 1);
        msg.AddBool("save", save);
        main.SendMessage(&msg);
    }

    BMessenger       main;
    bool             placed;
    SoundCanvasView *view;
};

/* ---------------------------------------------------- following the device */

static emu88h_t *current      = nullptr; /* the board last seen, retained */
static emu88h_t *panel_board  = nullptr; /* the one the panel was opened for (not retained) */
static bool      pending_open = false;
static int       last_state   = -2;

static void
open_panel(BWindow *main, bool focus)
{
    emu88h_retain(current); /* the view's, which releases it */
    BWindow *window = new SoundCanvasWindow(main, current, focus);
    panel_board     = current;
    panel_window    = BMessenger(window);
    window->Show();
}

bool
haiku_soundcanvas_running()
{
    return current != nullptr;
}

bool
haiku_soundcanvas_tick(BWindow *main)
{
    emu88h_t *board   = static_cast<emu88h_t *>(soundcanvas_get_board());
    bool      changed = false;

    if (panel_window.IsValid() && (panel_board != board))
        panel_window.SendMessage(B_QUIT_REQUESTED); /* the device went, or was replaced */
    if (board != current) {
        /* Holding the board last seen keeps its address from being reused
           by the next one. */
        if (current != nullptr)
            emu88h_release(current);
        current = board;
        if (current != nullptr)
            emu88h_retain(current);
        pending_open = current != nullptr;
        last_state   = -2;
    }
    const int state = current ? emu88h_state(current) : -1;
    if (state != last_state) {
        last_state = state;
        changed    = true;
    }
    /* A board that just started shows its panel once; closing it is the
       user's call then. */
    if (pending_open && !panel_window.IsValid()) {
        pending_open = false;
        if (!soundcanvas_hide_panel)
            open_panel(main, false);
    }
    if (board != nullptr)
        emu88h_release(board);
    return changed;
}

void
haiku_soundcanvas_fill(BMenu *menu)
{
    BMenuItem *show = new BMenuItem("Show front panel", new BMessage(MSG_SC_SHOW));
    show->SetEnabled(current != nullptr);
    menu->AddItem(show);
    BMenuItem *start = new BMenuItem("Show the panel when the synth starts", new BMessage(MSG_SC_AUTO));
    start->SetMarked(!soundcanvas_hide_panel);
    menu->AddItem(start);
    menu->AddSeparatorItem();
    menu->AddItem(new BMenuItem("Configure" B_UTF8_ELLIPSIS, new BMessage(MSG_SC_CONFIGURE)));
}

std::string
haiku_soundcanvas_tip()
{
    if (current == nullptr)
        return "Roland Sound Canvas: not running (are its ROMs in roms/soundcanvas?)";
    const char *state = "";
    switch (emu88h_state(current)) {
        case EMU88H_STATE_BOOTING:
            state = ", booting";
            break;
        case EMU88H_STATE_OFF:
            state = ", powered off";
            break;
        case EMU88H_STATE_FAILED:
            state = ", failed to start";
            break;
        default:
            break;
    }
    return std::string("Roland Sound Canvas: ") + emu88h_model_name(emu88h_model(current)) + state
        + "\nClick for its front panel and options";
}

bool
haiku_soundcanvas_message(BWindow *main, BMessage *message)
{
    switch (message->what) {
        case MSG_SC_SHOW:
            if (panel_window.IsValid()) {
                BMessage minimize(B_MINIMIZE);
                minimize.AddBool("minimize", false);
                panel_window.SendMessage(&minimize);
                if (panel_window.LockTarget()) {
                    BLooper *looper = nullptr;
                    panel_window.Target(&looper);
                    static_cast<BWindow *>(looper)->Activate();
                    looper->Unlock();
                }
            } else if (current != nullptr)
                open_panel(main, true);
            return true;
        case MSG_SC_AUTO:
            soundcanvas_hide_panel = !soundcanvas_hide_panel;
            config_save_global();
            return true;
        case MSG_SC_CONFIGURE:
            /* As Settings applies a MIDI out change: no reset, the device
               made again (the board survives it when its options stay). */
            runctl_sync_pause();
            if (haiku_soundcanvas_configure(main)) {
                midi_config_changed();
                config_save();
            }
            runctl_sync_resume();
            return true;
        case MSG_SC_SET:
            for (const char *name : { "output_gain", "panel_x", "panel_y", "panel_width" }) {
                int32 value;
                if (message->FindInt32(name, &value) == B_OK)
                    set_config_int(name, value);
            }
            if (message->GetBool("save", false))
                config_save();
            return true;
        default:
            return false;
    }
}
