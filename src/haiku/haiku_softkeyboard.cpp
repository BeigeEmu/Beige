/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the on-screen keyboard (see
 *          haiku_softkeyboard.hpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Button.h>
#include <ControlLook.h>
#include <LayoutBuilder.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <PopUpMenu.h>
#include <Screen.h>
#include <String.h>
#include <Window.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "haiku_mainwindow.hpp"
#include "haiku_softkeyboard.hpp"
#include "softkeyboard_layouts.hpp"

/* The core headers are not self-contained: keep this order. */
extern "C" {
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/machine.h>
#include <beige/m_pc98.h>
}

#define SOFT_KBD_SECTION "Software Keyboard"

enum : uint32 {
    /* to the main window */
    MSG_SK_KEY     = 'skky', /* bool "pc98", int32 "scan", bool "down" */
    MSG_SK_RELEASE = 'skra', /* bool "pc98" */
    MSG_SK_SAVE    = 'sksv', /* the settings */

    /* within the window */
    MSG_SK_LAYOUT      = 'skly', /* int32 "layout" */
    MSG_SK_RELEASE_ALL = 'skrl',
    MSG_SK_HOLD        = 'skhd', /* int32 "key" */
    MSG_SK_ON_TOP      = 'skot',
};

static const float KEY_GAP     = 2;
static const float GAP_ROW     = 8; /* the empty row under the function keys */

/* Num, Caps, Scroll and Kana Lock, lit as the machine has them. */
class SoftLedView : public BView {
public:
    SoftLedView()
        : BView("leds", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE)
        , shown(0)
        , lit(0)
        , kana("KANA")
    {
        SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
        SetExplicitMinSize(BSize(4 * LED_W, 20));
        SetExplicitMaxSize(BSize(4 * LED_W, 24));
    }

    void Set(unsigned new_shown, unsigned new_lit, const char *kana_text)
    {
        if ((new_shown == shown) && (new_lit == lit) && (kana == kana_text))
            return;
        shown = new_shown;
        lit   = new_lit;
        kana  = kana_text;
        Invalidate();
    }

    void Draw(BRect) override
    {
        static const unsigned masks[] = { SoftLedNum, SoftLedCaps, SoftLedScroll, SoftLedKana };
        const char *const     names[] = { "NUM", "CAPS", "SCRL", kana.c_str() };
        int                   count   = 0;
        for (unsigned mask : masks)
            count += (shown & mask) ? 1 : 0;

        font_height fh;
        GetFontHeight(&fh);
        float x = Bounds().right - (count * LED_W) + 1;
        for (int i = 0; i < 4; i++) {
            if (!(shown & masks[i]))
                continue;
            const bool  on   = (lit & masks[i]) != 0;
            const BRect rect = BRect(x + 2, 0, x + LED_W - 1, Bounds().bottom);
            SetHighColor(on ? make_color(0x2e, 0xa0, 0x43) : tint_color(ViewColor(), B_DARKEN_1_TINT));
            FillRoundRect(rect, 3, 3);
            SetLowColor(HighColor());
            SetHighColor(on ? make_color(255, 255, 255) : tint_color(ui_color(B_PANEL_TEXT_COLOR), B_DISABLED_LABEL_TINT));
            const float w = StringWidth(names[i]);
            DrawString(names[i], BPoint(floorf(rect.left + ((rect.Width() - w) / 2)),
                                        floorf((rect.Height() + fh.ascent - fh.descent) / 2)));
            x += LED_W;
        }
    }

private:
    static constexpr float LED_W = 48;

    unsigned    shown;
    unsigned    lit;
    std::string kana;
};

/* The keys, drawn and handled as one view. */
class SoftKeysView : public BView {
public:
    SoftKeysView()
        : BView("keys", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE | B_FRAME_EVENTS)
        , pressed(-1)
        , tip(-1)
        , rows(1)
    {
        SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
        SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED));
    }

    void Draw(BRect update) override
    {
        for (size_t i = 0; i < spec.keys.size(); i++) {
            const BRect rect = KeyRect(i);
            if (rect.Intersects(update))
                DrawKey(i, rect);
        }
    }

    void MouseDown(BPoint where) override
    {
        int32 buttons = 0;
        int32 clicks  = 1;
        Window()->CurrentMessage()->FindInt32("buttons", &buttons);
        Window()->CurrentMessage()->FindInt32("clicks", &clicks);
        const int i = KeyAt(where);

        if (buttons & B_SECONDARY_MOUSE_BUTTON) {
            ContextMenu(i, ConvertToScreen(where));
            return;
        }
        if (i < 0)
            return;
        if (buttons & B_TERTIARY_MOUSE_BUTTON) {
            ToggleLock(i);
            return;
        }

        const SoftKeySpec &k = spec.keys[i];
        if (k.kind == SoftKeyKind::Lock) {
            ToggleLock(i);
            return;
        }
        if (k.kind == SoftKeyKind::Modifier) {
            if (clicks == 2) { /* a double click holds it */
                sticky.erase(i);
                locked.insert(i);
                Send(i, true);
            } else if (locked.erase(i) || sticky.erase(i))
                Send(i, false);
            else {
                sticky.insert(i);
                Send(i, true);
            }
            StatesChanged();
            return;
        }

        if (locked.erase(i)) {
            Send(i, false);
            StatesChanged();
            return;
        }
        if (pressed >= 0)
            Send(pressed, false);
        pressed = i;
        SetMouseEventMask(B_POINTER_EVENTS, B_LOCK_WINDOW_FOCUS);
        Send(i, true);
        StatesChanged();
    }

    void MouseUp(BPoint) override
    {
        if (pressed < 0)
            return;
        const int i = pressed;
        pressed     = -1;
        if (!locked.count(i))
            Send(i, false);
        /* The modifiers clicked before the key go with it. */
        for (int s : sticky)
            Send(s, false);
        sticky.clear();
        StatesChanged();
    }

    void MouseMoved(BPoint where, uint32 transit, const BMessage *drag) override
    {
        const int i = ((transit == B_EXITED_VIEW) || (transit == B_OUTSIDE_VIEW)) ? -1 : KeyAt(where);
        if (i != tip) {
            tip = i;
            SetToolTip((i < 0) ? nullptr : spec.keys[i].name);
        }
        BView::MouseMoved(where, transit, drag);
    }

    /* The layout for the machine as it is now, if another one is due. */
    void Update(bool force);
    void ReleaseAll();
    void ToggleLock(int i);
    void ContextMenu(int i, BPoint where);
    bool Held() const { return (pressed >= 0) || !sticky.empty() || !locked.empty(); }

    BSize MinimumSize() const { return BSize(std::max(640, spec.totalCols * 4), std::max(208, rows * 40)); }
    BSize PreferredKeysSize() const { return BSize(spec.totalCols * 6.5f, rows * 48); }

    SoftLayoutSpec spec;
    int            selected = KBD_SOFT_AUTO;
    int            built    = -1;
    bool           pc98     = false;

private:
    BRect KeyRect(size_t i) const
    {
        const SoftKeySpec &k     = spec.keys[i];
        const BRect        b     = Bounds();
        const float        col_w = (b.Width() + 1) / std::max(1, spec.totalCols);
        const float        gap   = (spec.gapRow >= 0) ? GAP_ROW : 0;
        const float        row_h = (b.Height() + 1 - gap) / (rows * 2);
        auto               y     = [&](int row) {
            return (spec.gapRow < 0) || (row <= spec.gapRow) ? (row * row_h) : (((row - 1) * row_h) + gap);
        };
        return BRect(floorf(k.col * col_w), floorf(y(k.row)), floorf((k.col + k.colSpan) * col_w) - KEY_GAP - 1,
                     floorf(y(k.row + k.rowSpan)) - KEY_GAP - 1);
    }

    int KeyAt(BPoint where) const
    {
        for (size_t i = 0; i < spec.keys.size(); i++) {
            if (KeyRect(i).Contains(where))
                return static_cast<int>(i);
        }
        return -1;
    }

    /* The lock key's light, where the machine has one. */
    bool LockLit(const SoftKeySpec &k) const
    {
        if (k.kind == SoftKeyKind::MomentaryLock) {
            switch (k.scan) {
                case 0x03a:
                    return state.caps_lock;
                case 0x045:
                    return state.num_lock;
                case 0x046:
                    return state.scroll_lock;
                case 0x070:
                    return state.kana_lock;
                default:
                    return false;
            }
        }
        if (pc98 && (k.kind == SoftKeyKind::Lock))
            return ((k.scan == 0x71) && (state98.leds & 0x04)) || ((k.scan == 0x72) && (state98.leds & 0x08));
        return false;
    }

    bool HostDown(const SoftKeySpec &k) const
    {
        if (k.isDuplicateVisual)
            return false;
        return pc98 ? ((k.scan < 128) && state98.host_down[k.scan]) : ((k.scan < 512) && state.host_down[k.scan]);
    }

    void DrawKey(int i, BRect rect)
    {
        const SoftKeySpec &k     = spec.keys[i];
        const bool         lock  = locked.count(i) || LockLit(k);
        const bool         on    = lock || sticky.count(i);
        const bool         down  = (pressed == i) || HostDown(k);
        const rgb_color    base  = on ? mix_color(ui_color(B_CONTROL_BACKGROUND_COLOR), ui_color(B_CONTROL_HIGHLIGHT_COLOR), 110)
                                      : ui_color(B_CONTROL_BACKGROUND_COLOR);
        const uint32       flags = down ? BControlLook::B_ACTIVATED : 0;
        BRect              r     = rect;

        be_control_look->DrawButtonFrame(this, r, rect, base, ViewColor(), flags);
        be_control_look->DrawButtonBackground(this, r, rect, base, flags);

        /* The legend, on one line or two, as large as fits. */
        std::vector<std::string> lines;
        std::string              text  = k.label ? k.label : "";
        size_t                   start = 0;
        for (size_t end; (end = text.find('\n', start)) != std::string::npos; start = end + 1)
            lines.push_back(text.substr(start, end - start));
        lines.push_back(text.substr(start));

        BFont       font(lock ? be_bold_font : be_plain_font);
        font_height fh;
        float       line_h = 0;
        float       size   = std::min(15.0f, std::max(8.0f, (Bounds().Height() / rows) * 0.30f));
        for (;; size -= 1) {
            font.SetSize(size);
            font.GetHeight(&fh);
            line_h     = ceilf(fh.ascent + fh.descent);
            float wide = 0;
            for (const std::string &line : lines)
                wide = std::max(wide, font.StringWidth(line.c_str()));
            if ((size <= 6) || ((wide <= r.Width() - 2) && ((line_h * lines.size()) <= r.Height())))
                break;
        }
        SetFont(&font);
        SetDrawingMode(B_OP_OVER);
        SetHighColor(ui_color(B_CONTROL_TEXT_COLOR));
        float y = r.top + ((r.Height() - (line_h * lines.size())) / 2) + fh.ascent;
        for (const std::string &line : lines) {
            DrawString(line.c_str(), BPoint(floorf(r.left + ((r.Width() - font.StringWidth(line.c_str())) / 2) + 0.5f), roundf(y)));
            y += line_h;
        }
        SetDrawingMode(B_OP_COPY);
    }

    void Send(int i, bool down)
    {
        BMessage msg(MSG_SK_KEY);
        msg.AddBool("pc98", pc98);
        msg.AddInt32("scan", spec.keys[i].scan);
        msg.AddBool("down", down);
        main.SendMessage(&msg);
    }

    int  EffectiveLayout() const;
    void StatesChanged();

public:
    BMessenger main;

    keyboard_soft_state_t state   = {};
    pc98_kbd_state_t      state98 = {};

private:
    int           pressed;
    int           tip;
    int           rows;
    std::set<int> sticky; /* modifiers down for the next key */
    std::set<int> locked; /* keys held down */
};

class SoftKeyboardWindow : public BWindow {
public:
    explicit SoftKeyboardWindow(BWindow *main);

    bool QuitRequested() override;
    void MessageReceived(BMessage *message) override;
    void DispatchMessage(BMessage *message, BHandler *handler) override;
    void FrameMoved(BPoint where) override;
    void FrameResized(float width, float height) override;

    void LayoutBuilt();   /* the keys are another layout's */
    void StatesChanged(); /* a key or a light changed */
    void SetLayoutChoice(int layout);
    void FillLayouts(BMenu *menu, bool popup);
    bool OnTop() const { return on_top; }

private:
    void Save(bool visible);

    BMessenger    main;
    SoftKeysView *keys;
    SoftLedView  *leds;
    BPopUpMenu   *layouts;
    BButton      *release;
    bool          on_top;
    bool          sized; /* the size is the user's */
    BSize         chosen; /* the one a layout was given */
    bool          placed;
};

static BMessenger soft_window; /* the window, while it is open */

int
SoftKeysView::EffectiveLayout() const
{
    if (pc98) {
        if ((selected == KBD_SOFT_PC98_CLASSIC) || (selected == KBD_SOFT_PC98_EXTENDED))
            return selected;
        return state98.is_119 ? KBD_SOFT_PC98_EXTENDED : KBD_SOFT_PC98_CLASSIC;
    }
    if ((selected > KBD_SOFT_AUTO) && (selected < KBD_SOFT_PC98_CLASSIC))
        return selected;
    if ((state.layout > KBD_SOFT_AUTO) && (state.layout < KBD_SOFT_PC98_CLASSIC))
        return state.layout;
    return KBD_SOFT_ANSI_104;
}

void
SoftKeysView::StatesChanged()
{
    Invalidate();
    static_cast<SoftKeyboardWindow *>(Window())->StatesChanged();
}

void
SoftKeysView::Update(bool force)
{
    const bool now98       = machine_has_bus(machine, MACHINE_PC98) > 0;
    bool       changed     = force;
    bool       new_machine = false;

    if (now98 != pc98) {
        ReleaseAll();
        pc98    = now98;
        built   = -1;
        changed = true;
    }
    if (pc98) {
        pc98_kbd_state_t next {};
        pc98_kbd_get_state(&next);
        new_machine = next.generation != state98.generation;
        changed |= memcmp(&next, &state98, sizeof(next)) != 0;
        state98 = next;
    } else {
        keyboard_soft_state_t next {};
        keyboard_soft_get_state(&next);
        new_machine = next.generation != state.generation;
        changed |= memcmp(&next, &state, sizeof(next)) != 0;
        state = next;
    }
    if (!changed)
        return;

    /* A machine just made has no key down. */
    if (new_machine) {
        pressed = -1;
        sticky.clear();
        locked.clear();
    }

    if (EffectiveLayout() != built) {
        ReleaseAll();
        built = EffectiveLayout();
        tip   = -1;
        buildSoftKeyboardLayout(built, spec);
        int last = 0;
        for (const SoftKeySpec &k : spec.keys)
            last = std::max(last, k.row + k.rowSpan);
        rows = std::max(1, (last - ((spec.gapRow >= 0) ? 1 : 0)) / 2);
        static_cast<SoftKeyboardWindow *>(Window())->LayoutBuilt();
    }
    StatesChanged();
}

void
SoftKeysView::ReleaseAll()
{
    if (built < 0)
        return;
    pressed = -1;
    sticky.clear();
    locked.clear();
    BMessage msg(MSG_SK_RELEASE);
    msg.AddBool("pc98", pc98);
    main.SendMessage(&msg);
    StatesChanged();
}

void
SoftKeysView::ToggleLock(int i)
{
    if ((i < 0) || (i >= (int) spec.keys.size()) || (spec.keys[i].kind == SoftKeyKind::MomentaryLock))
        return;
    sticky.erase(i);
    if (locked.erase(i)) {
        if (pressed != i)
            Send(i, false);
    } else {
        locked.insert(i);
        Send(i, true);
    }
    StatesChanged();
}

void
SoftKeysView::ContextMenu(int i, BPoint where)
{
    SoftKeyboardWindow *window = static_cast<SoftKeyboardWindow *>(Window());
    BPopUpMenu         *menu   = new BPopUpMenu("keyboard", false, false);
    menu->SetAsyncAutoDestruct(true);

    if ((i >= 0) && (spec.keys[i].kind != SoftKeyKind::MomentaryLock)) {
        BMessage *msg = new BMessage(MSG_SK_HOLD);
        msg->AddInt32("key", i);
        BMenuItem *hold = new BMenuItem((std::string("Hold \"") + spec.keys[i].name + "\" down").c_str(), msg);
        hold->SetMarked(locked.count(i));
        menu->AddItem(hold);
        menu->AddSeparatorItem();
    }
    BMenu *sub = new BMenu("Layout");
    window->FillLayouts(sub, true);
    menu->AddItem(sub);
    BMenuItem *all = new BMenuItem("Release all held keys", new BMessage(MSG_SK_RELEASE_ALL));
    all->SetEnabled(Held());
    menu->AddItem(all);
    menu->AddSeparatorItem();
    BMenuItem *top = new BMenuItem("Always on top", new BMessage(MSG_SK_ON_TOP));
    top->SetMarked(window->OnTop());
    menu->AddItem(top);
    menu->AddSeparatorItem();
    menu->AddItem(new BMenuItem("Close", new BMessage(B_QUIT_REQUESTED)));
    menu->SetTargetForItems(window);
    sub->SetTargetForItems(window);
    menu->Go(where, true, false, true);
}

/* It never takes the focus: the host's keyboard stays with the machine. */
SoftKeyboardWindow::SoftKeyboardWindow(BWindow *main_window)
    : BWindow(BRect(0, 0, 979, 339), "Software Keyboard", B_TITLED_WINDOW_LOOK, B_NORMAL_WINDOW_FEEL,
              B_AVOID_FOCUS | B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS | B_AUTO_UPDATE_SIZE_LIMITS)
    , main(main_window)
    , keys(new SoftKeysView())
    , leds(new SoftLedView())
    , layouts(new BPopUpMenu("layouts"))
    , release(new BButton("release", "Release All", new BMessage(MSG_SK_RELEASE_ALL)))
    , on_top(config_get_int(SOFT_KBD_SECTION, "on_top", 0) != 0)
    , sized(false)
    , placed(false)
{
    const int saved = config_get_int(SOFT_KBD_SECTION, "layout", KBD_SOFT_AUTO);
    if ((saved >= KBD_SOFT_AUTO) && (saved < KBD_SOFT_LAYOUT_COUNT))
        keys->selected = saved;
    keys->main = main;
    release->SetEnabled(false);

    BLayoutBuilder::Group<>(this, B_VERTICAL, 6)
        .SetInsets(6)
        .AddGroup(B_HORIZONTAL, 6)
            .Add(new BMenuField("layout", "Layout:", layouts))
            .Add(release)
            .AddGlue()
            .Add(leds)
        .End()
        .Add(keys, 1);

    if (on_top)
        SetFeel(B_FLOATING_ALL_WINDOW_FEEL);

    const int w = config_get_int(SOFT_KBD_SECTION, "window_w", 0);
    const int h = config_get_int(SOFT_KBD_SECTION, "window_h", 0);
    if (window_remember && (w > 0) && (h > 0)) {
        ResizeTo(w - 1, h - 1);
        sized = true;
    }
    keys->Update(true);
    if (window_remember && config_get_string(SOFT_KBD_SECTION, "window_x", nullptr)
        && config_get_string(SOFT_KBD_SECTION, "window_y", nullptr))
        MoveTo(config_get_int(SOFT_KBD_SECTION, "window_x", 0), config_get_int(SOFT_KBD_SECTION, "window_y", 0));
    else {
        const BRect frame = main_window->DecoratorFrame();
        MoveTo(frame.left, frame.bottom + 30);
    }
    MoveOnScreen();
    placed = true;
    SetPulseRate(33000);
    Save(true);
}

void
SoftKeyboardWindow::FillLayouts(BMenu *menu, bool popup)
{
    auto add = [this, menu](int layout) {
        BMessage *msg = new BMessage(MSG_SK_LAYOUT);
        msg->AddInt32("layout", layout);
        BMenuItem *item = new BMenuItem(softKeyboardLayoutText(layout), msg);
        item->SetMarked(keys->selected == layout);
        menu->AddItem(item);
    };

    add(KBD_SOFT_AUTO);
    if (popup)
        menu->AddSeparatorItem();
    if (keys->pc98) {
        add(KBD_SOFT_PC98_CLASSIC);
        add(KBD_SOFT_PC98_EXTENDED);
    } else {
        for (int l = KBD_SOFT_XT_83; l < KBD_SOFT_PC98_CLASSIC; l++)
            add(l);
    }
}

void
SoftKeyboardWindow::LayoutBuilt()
{
    layouts->RemoveItems(0, layouts->CountItems(), true);
    FillLayouts(layouts, false);
    layouts->SetTargetForItems(this);
    if (layouts->FindMarked() == nullptr) /* a layout of the other kind of machine */
        layouts->ItemAt(0)->SetMarked(true);

    keys->SetExplicitMinSize(keys->MinimumSize());
    if (!sized) {
        const BRect screen = BScreen(this).Frame();
        const BSize want   = keys->PreferredKeysSize();
        const BSize least  = keys->MinimumSize();
        chosen = BSize(floorf(std::max(least.width, std::min(want.width, screen.Width() * 0.92f)) + 12),
                       floorf(std::max(least.height, std::min(want.height, screen.Height() * 0.85f)) + 52));
        ResizeTo(chosen.width, chosen.height);
    }
}

void
SoftKeyboardWindow::StatesChanged()
{
    const SoftLayoutSpec &spec  = keys->spec;
    unsigned              shown = spec.ledMask;
    unsigned              lit   = 0;

    if (keys->pc98) {
        if (keys->state98.is_486)
            shown |= SoftLedNum;
        lit = ((keys->state98.leds & 0x01) ? SoftLedNum : 0) | ((keys->state98.leds & 0x04) ? SoftLedCaps : 0)
            | ((keys->state98.leds & 0x08) ? SoftLedKana : 0);
    } else
        lit = (keys->state.num_lock ? SoftLedNum : 0) | (keys->state.caps_lock ? SoftLedCaps : 0)
            | (keys->state.scroll_lock ? SoftLedScroll : 0) | (keys->state.kana_lock ? SoftLedKana : 0);
    leds->Set(shown, lit, spec.kanaKatakana ? "\u30ab\u30ca" : "\u304b\u306a");
    if (release->IsEnabled() != keys->Held())
        release->SetEnabled(keys->Held());
}

void
SoftKeyboardWindow::SetLayoutChoice(int layout)
{
    if (keys->selected == layout)
        return;
    keys->selected = layout;
    for (int32 i = 0; i < layouts->CountItems(); i++) {
        if (layouts->ItemAt(i)->Message()->GetInt32("layout", -1) == layout)
            layouts->ItemAt(i)->SetMarked(true);
    }
    keys->Update(true);
    Save(true);
}

void
SoftKeyboardWindow::DispatchMessage(BMessage *message, BHandler *handler)
{
    if (message->what == B_PULSE)
        keys->Update(false);
    BWindow::DispatchMessage(message, handler);
}

void
SoftKeyboardWindow::MessageReceived(BMessage *message)
{
    switch (message->what) {
        case MSG_SK_LAYOUT:
            SetLayoutChoice(message->GetInt32("layout", KBD_SOFT_AUTO));
            break;
        case MSG_SK_RELEASE_ALL:
            keys->ReleaseAll();
            break;
        case MSG_SK_HOLD:
            keys->ToggleLock(message->GetInt32("key", -1));
            break;
        case MSG_SK_ON_TOP:
            on_top = !on_top;
            SetFeel(on_top ? B_FLOATING_ALL_WINDOW_FEEL : B_NORMAL_WINDOW_FEEL);
            Save(true);
            break;
        default:
            BWindow::MessageReceived(message);
            break;
    }
}

void
SoftKeyboardWindow::FrameMoved(BPoint where)
{
    BWindow::FrameMoved(where);
    if (placed)
        Save(true);
}

void
SoftKeyboardWindow::FrameResized(float width, float height)
{
    BWindow::FrameResized(width, height);
    if (placed) {
        /* Not when it only took the size chosen for its layout. */
        sized |= (fabsf(width - chosen.width) > 1) || (fabsf(height - chosen.height) > 1);
        Save(true);
    }
}

/* The main window writes them: the configuration is its thread's. */
void
SoftKeyboardWindow::Save(bool visible)
{
    BMessage msg(MSG_SK_SAVE);
    msg.AddBool("visible", visible);
    msg.AddBool("on_top", on_top);
    msg.AddInt32("layout", keys->selected);
    msg.AddRect("frame", Frame());
    main.SendMessage(&msg);
}

bool
SoftKeyboardWindow::QuitRequested()
{
    keys->ReleaseAll();
    /* Open when Beige quits, open at the next start. */
    if (!MainWindow::app_quitting)
        Save(false);
    return true;
}

bool
haiku_softkeyboard_visible()
{
    return soft_window.IsValid();
}

void
haiku_softkeyboard_show(BWindow *main, bool show)
{
    if (!show) {
        soft_window.SendMessage(B_QUIT_REQUESTED);
        return;
    }
    if (soft_window.IsValid())
        return;
    BWindow *window = new SoftKeyboardWindow(main);
    soft_window     = BMessenger(window);
    window->Show();
}

void
haiku_softkeyboard_start(BWindow *main)
{
    if (config_get_int(SOFT_KBD_SECTION, "visible", 0))
        haiku_softkeyboard_show(main, true);
}

bool
haiku_softkeyboard_message(BMessage *message)
{
    const bool pc98 = message->GetBool("pc98", false);

    switch (message->what) {
        case MSG_SK_KEY:
            {
                const int  scan = message->GetInt32("scan", 0);
                const bool down = message->GetBool("down", false);
                if (pc98)
                    pc98_kbd_soft_key(static_cast<uint8_t>(scan), down);
                else
                    keyboard_soft_key(static_cast<uint16_t>(scan), down);
                return true;
            }
        case MSG_SK_RELEASE:
            if (pc98)
                pc98_kbd_soft_release_all();
            else
                keyboard_soft_release_all();
            return true;
        case MSG_SK_SAVE:
            {
                const BRect frame   = message->GetRect("frame", BRect());
                const int   visible = message->GetBool("visible", false);
                const bool  changed = config_get_int(SOFT_KBD_SECTION, "visible", 0) != visible;
                config_set_int(SOFT_KBD_SECTION, "visible", visible);
                config_set_int(SOFT_KBD_SECTION, "on_top", message->GetBool("on_top", false));
                config_set_int(SOFT_KBD_SECTION, "layout", message->GetInt32("layout", KBD_SOFT_AUTO));
                if (window_remember) {
                    config_set_int(SOFT_KBD_SECTION, "window_w", frame.IntegerWidth() + 1);
                    config_set_int(SOFT_KBD_SECTION, "window_h", frame.IntegerHeight() + 1);
                    config_set_int(SOFT_KBD_SECTION, "window_x", static_cast<int>(frame.left));
                    config_set_int(SOFT_KBD_SECTION, "window_y", static_cast<int>(frame.top));
                }
                if (changed)
                    config_save();
                return true;
            }
        default:
            return false;
    }
}
