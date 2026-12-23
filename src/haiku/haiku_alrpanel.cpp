/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the ALR 6X6's touch LCD front panel (see
 *          haiku_alrpanel.hpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <Bitmap.h>
#include <Cursor.h>
#include <Messenger.h>
#include <View.h>
#include <Window.h>

#include <cstdint>

#include "haiku_alrpanel.hpp"

extern "C" {
#include <beige/alr_panel.h>
}

static const int       PANEL_SCALE  = 2;
static const int       PANEL_BEZEL  = 18;
static const rgb_color BEZEL_COLOUR = { 0x2a, 0x2a, 0x2e, 0xff };
/* A negative-mode panel: the set bits (the background the firmware clears
   to FFh) dark blue, the cleared ones lit. Which way round the real one is
   is not known; the screens read this way. */
static const uint32_t PIXEL_DARK = 0xff101c5a;
static const uint32_t PIXEL_LIT  = 0xffd8e6ff;

class AlrPanelView : public BView {
public:
    explicit AlrPanelView(BRect frame)
        : BView(frame, "panel", B_FOLLOW_NONE, B_WILL_DRAW | B_PULSE_NEEDED)
        , image(BRect(0, 0, ALR_PANEL_W - 1, ALR_PANEL_H - 1), B_RGB32)
        , gen(0)
        , pressed(false)
    {
        SetViewColor(B_TRANSPARENT_COLOR);
        uint8 *bits = static_cast<uint8 *>(image.Bits());
        for (int y = 0; y < ALR_PANEL_H; y++) {
            uint32_t *line = reinterpret_cast<uint32_t *>(bits + (y * image.BytesPerRow()));
            for (int x = 0; x < ALR_PANEL_W; x++)
                line[x] = PIXEL_DARK;
        }
    }

    void AttachedToWindow() override
    {
        BView::AttachedToWindow();
        BCursor hand(B_CURSOR_ID_FOLLOW_LINK);
        SetViewCursor(&hand);
        Pulse();
    }

    static BRect ScreenRect()
    {
        return BRect(PANEL_BEZEL, PANEL_BEZEL, PANEL_BEZEL + (ALR_PANEL_W * PANEL_SCALE) - 1,
                     PANEL_BEZEL + (ALR_PANEL_H * PANEL_SCALE) - 1);
    }

    void Draw(BRect) override
    {
        const BRect bounds = Bounds();
        const BRect screen = ScreenRect();

        SetHighColor(BEZEL_COLOUR);
        FillRect(BRect(0, 0, bounds.right, screen.top - 1));
        FillRect(BRect(0, screen.bottom + 1, bounds.right, bounds.bottom));
        FillRect(BRect(0, screen.top, screen.left - 1, screen.bottom));
        FillRect(BRect(screen.right + 1, screen.top, bounds.right, screen.bottom));
        DrawBitmap(&image, image.Bounds(), screen);
    }

    void Pulse() override
    {
        static uint8_t pix[ALR_PANEL_W * ALR_PANEL_H];

        if (alr_panel_frame(pix, &gen) != 1)
            return;
        uint8 *bits = static_cast<uint8 *>(image.Bits());
        for (int y = 0; y < ALR_PANEL_H; y++) {
            uint32_t *line = reinterpret_cast<uint32_t *>(bits + (y * image.BytesPerRow()));
            for (int x = 0; x < ALR_PANEL_W; x++)
                line[x] = pix[(y * ALR_PANEL_W) + x] ? PIXEL_DARK : PIXEL_LIT;
        }
        Invalidate(ScreenRect());
    }

    void MouseDown(BPoint where) override
    {
        if (!(Window()->CurrentMessage()->GetInt32("buttons", 0) & B_PRIMARY_MOUSE_BUTTON))
            return;
        pressed = true;
        SetMouseEventMask(B_POINTER_EVENTS, B_LOCK_WINDOW_FOCUS);
        Touch(where);
    }

    void MouseMoved(BPoint where, uint32, const BMessage *) override
    {
        if (pressed)
            Touch(where);
    }

    void MouseUp(BPoint) override
    {
        if (!pressed)
            return;
        pressed = false;
        alr_panel_touch(0, 0, 0);
    }

private:
    void Touch(BPoint where)
    {
        const BRect screen = ScreenRect();
        alr_panel_touch(static_cast<int>(where.x - screen.left) / PANEL_SCALE,
                        static_cast<int>(where.y - screen.top) / PANEL_SCALE, 1);
    }

    BBitmap  image;
    uint32_t gen;
    bool     pressed;
};

static BMessenger panel_window; /* the window, while it is open */

void
haiku_alr_panel_show(BWindow *main)
{
    if (panel_window.LockTarget()) {
        BLooper *looper = nullptr;
        panel_window.Target(&looper);
        if (BWindow *window = dynamic_cast<BWindow *>(looper)) {
            window->Minimize(false);
            window->Activate();
        }
        looper->Unlock();
        return;
    }

    const BRect frame(0, 0, (ALR_PANEL_W * PANEL_SCALE) + (2 * PANEL_BEZEL) - 1,
                      (ALR_PANEL_H * PANEL_SCALE) + (2 * PANEL_BEZEL) - 1);
    /* It leaves the focus with the machine, like Qt's tool window. */
    BWindow *window = new BWindow(frame, "ALR Front Panel", B_FLOATING_WINDOW_LOOK, B_FLOATING_SUBSET_WINDOW_FEEL,
                                  B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_AVOID_FOCUS | B_ASYNCHRONOUS_CONTROLS);
    window->AddToSubset(main);
    window->AddChild(new AlrPanelView(frame));
    window->SetPulseRate(50000);
    window->MoveTo(main->DecoratorFrame().right + 8, main->Frame().top);
    window->MoveOnScreen();
    panel_window = BMessenger(window);
    window->Show();
}

void
haiku_alr_panel_tick(BWindow *main)
{
    static bool was_present = false;
    const bool  present     = alr_panel_present() != 0;

    if (present == was_present)
        return;
    was_present = present;
    if (present)
        haiku_alr_panel_show(main);
    else
        panel_window.SendMessage(B_QUIT_REQUESTED);
}
