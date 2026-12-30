/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the ui_* and window-related plat_*
 *          functions the core calls (the Qt frontend keeps these in
 *          qt_ui.cpp). Most are called from the emulation or video threads,
 *          so they only post messages to the main window.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Alert.h>
#include <LayoutBuilder.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>
#include <StatusBar.h>
#include <Window.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "haiku_frontend.hpp"
#include <beige/media.h>
void haiku_media_changed(); /* haiku_mediamenu.cpp */
#include "haiku_mainwindow.hpp"
#include "haiku_monitorwindow.hpp"
#include "haiku_rendererview.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/automation.h>
#include <beige/plat.h>
#include <beige/ui.h>
#include <beige/mouse.h>
#include <beige/machine.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/fdd.h>
#include <beige/hdc.h>
#include <beige/scsi.h>
#include <beige/scsi_device.h>
#include <beige/cartridge.h>
#include <beige/cassette.h>
#include <beige/cdrom.h>
#include <beige/rdisk.h>
#include <beige/mo.h>
#include <beige/scsi_tape.h>
#include <beige/hdd.h>
#include <beige/thread.h> /* network.h needs mutex_t */
#include <beige/network.h>
#include "haiku_runctl.hpp"
#include <beige/version.h>
#include <beige/video.h>
}

extern "C" int vid_resize;

static std::mutex  text_lock;
static std::string sb_text;
static std::string sb_buguitext;
static std::string sb_mt32lcdtext;
static char        window_title[512] = EMU_NAME;

static void
post_text(uint32 what, const char *text)
{
    if (main_window == nullptr)
        return;

    BMessage msg(what);
    msg.AddString("text", text ? text : "");
    main_window->PostMessage(&msg);
}

extern "C" {

/* ----------------------------------------------------- window and title */

/* Used by ui_notify() to mark the title while
   paused: with no argument it returns the current title. */
char *
ui_window_title(char *str)
{
    if (str != nullptr) {
        strlcpy(window_title, str, sizeof(window_title));
        post_text(MSG_TITLE, window_title);
    }
    return window_title;
}

void
ui_emu_status(int speed_percent)
{
    char text[256];

    /* Before runctl's first sample (runctl_speed() -1). */
    if (speed_percent < 0)
        speed_percent = 100;

    if ((mouse_type == MOUSE_TYPE_NONE) || (mouse_input_mode >= 1))
        snprintf(text, sizeof(text), "%i%%", speed_percent);
    else if (mouse_capture) {
        /* Qt MainWindow::updateMouseStrings(): the "release mouse" binding
           and the button that also releases it. */
        const int   id      = FindAccelerator("release_mouse");
        const char *seq     = ((id >= 0) && acc_keys[id].seq[0]) ? acc_keys[id].seq : "?";
        const int   release = mouse_get_release_buttons();
        const char *button  = (release & MOUSE_RELEASE_MIDDLE) ? " or middle button"
                                                               : ((release & MOUSE_RELEASE_THUMB) ? " or side button" : "");
        snprintf(text, sizeof(text), "%i%% - Press %s%s to release mouse", speed_percent, seq, button);
    } else
        snprintf(text, sizeof(text), "%i%% - Click to capture mouse", speed_percent);

    /* A sample taken just before a pause may arrive after it. */
    if (runctl_state() == RUN_PAUSED)
        strlcat(text, " - PAUSED", sizeof(text));

    /* The refresh rate shown at the right of the status bar, once a second
       like Qt's frameRateTimer. */
    char hz[64];
    const monitor_t *primary = video_primary_monitor;
    if (primary == nullptr)
        hz[0] = '\0';
    else if (primary->mon_dpms)
        strlcpy(hz, "Monitor in sleep mode", sizeof(hz));
    else
        snprintf(hz, sizeof(hz), "%i Hz%s", static_cast<int>(primary->mon_actualrenderedframes.load()),
                 primary->mon_interlace ? "i" : "");

    if (main_window != nullptr) {
        BMessage msg(MSG_EMU_STATUS);
        msg.AddString("text", text);
        msg.AddString("hz", hz);
        main_window->PostMessage(&msg);
    }
}

void
ui_hard_reset_completed(void)
{
    ui_emu_status(runctl_speed());
}

void
plat_resize_request(int w, int h, monitor_t *monitor)
{
    if (video_fullscreen || is_quit)
        return;

    if (vid_resize & 2)
        plat_resize(fixed_size_x, fixed_size_y, monitor);
    else
        plat_resize(w, h, monitor);
}

void
plat_resize(int w, int h, monitor_t *monitor)
{
    const int window = haiku_window_of_monitor(video_monitor_id(monitor));
    if (window != 0) {
        haiku_monitor_resize(window, w, h);
        return;
    }
    if (main_window == nullptr)
        return;

    BMessage msg(MSG_RESIZE);
    msg.AddInt32("w", w);
    msg.AddInt32("h", h);
    main_window->PostMessage(&msg);
}

void
plat_mouse_capture(int on)
{
    if (!kbd_req_capture && (mouse_type == MOUSE_TYPE_NONE) && !machine_has_mouse())
        return;

    mouse_capture = (on > 0) ? 1 : 0;

    if (main_window != nullptr) {
        BMessage msg(MSG_MOUSE_CAPTURE);
        msg.AddBool("on", on > 0);
        main_window->PostMessage(&msg);
    }
}

void
ui_init_monitor(monitor_t *monitor)
{
    haiku_monitor_init(video_monitor_id(monitor));
}

void
ui_deinit_monitor(monitor_t *monitor)
{
    haiku_monitor_deinit(video_monitor_id(monitor));
}


void
ui_update_force_interpreter(void)
{
}

/* --------------------------------------------------------- message boxes */

/* Headless, messages go to stderr and to the automation log. */
void
ui_headless_message(int flags, const char *text)
{
    const char *kind = (flags & MBX_FATAL) ? "Fatal error" : (flags & MBX_ERROR) ? "Error" : (flags & MBX_WARNING) ? "Warning" : "Message";
    char        line[4096];

    snprintf(line, sizeof(line), "%s: %s", kind, text);
    fprintf(stderr, "%s\n", line);
    fflush(stderr);
    automation_log_text(line, 1);
}

int
ui_msgbox_header(int flags, char *header, char *message)
{
    /* Nobody can answer: a question gets its default answer, No. */
    if (headless) {
        char text[4000];

        snprintf(text, sizeof(text), "%s%s%s%s", header ? header : "", (header && header[0]) ? ": " : "",
                 message ? message : "", (flags & MBX_QUESTION_YN) ? " (headless: answered No)" : "");
        ui_headless_message(flags, text);
        return 0;
    }

    const char *title = header;
    if ((title == nullptr) || (title[0] == '\0')) {
        if (flags & MBX_FATAL)
            title = "Fatal error";
        else if (flags & MBX_ERROR)
            title = "Error";
        else
            title = EMU_NAME;
    }

    alert_type type = B_INFO_ALERT;
    if (flags & (MBX_ERROR | MBX_FATAL))
        type = B_STOP_ALERT;
    else if (flags & MBX_WARNING)
        type = B_WARNING_ALERT;

    /* Yes returns 1 and No 0, with No the default, like the Qt UI. */
    if (flags & MBX_QUESTION_YN) {
        BAlert *alert = new BAlert(title, message ? message : "", "No", "Yes", nullptr,
                                   B_WIDTH_AS_USUAL, (flags & MBX_WARNING) ? B_WARNING_ALERT : B_IDEA_ALERT);
        alert->SetShortcut(0, B_ESCAPE);
        return (alert->Go() == 1) ? 1 : 0;
    }

    BAlert *alert = new BAlert(title, message ? message : "", "OK", nullptr, nullptr,
                               B_WIDTH_AS_USUAL, type);
    /* Before the window exists, or for fatal errors, wait for the user. */
    if ((main_window == nullptr) || (flags & MBX_FATAL))
        alert->Go();
    else
        alert->Go(nullptr);
    return 0;
}

int
ui_msgbox(int flags, char *message)
{
    return ui_msgbox_header(flags, nullptr, message);
}

/* snprintf returns the length it would have written, even when truncated. */
static void
ui_msg_append(char *message, size_t size, size_t *len, const char *format, ...)
{
    va_list args;
    int     written;

    if (*len >= size - 1)
        return;

    va_start(args, format);
    written = vsnprintf(message + *len, size - *len, format, args);
    va_end(args);

    if (written > 0)
        *len = ((size_t) written < size - *len) ? *len + written : size - 1;
}

int
ui_confirm_unsupported_hardware(const ui_unsupported_hardware_t *items, int count, int machine_missing)
{
    char   message[2048];
    size_t len = 0;

    if (count <= 0)
        return 1;

    message[0] = '\0';
    ui_msg_append(message, sizeof(message), &len, "%s\n\n", plat_get_string(STRING_UNSUPPORTED_TEXT));
    /* Show six names in full; for larger lists show five and the remainder. */
    const int listed = count <= 6 ? count : 5;
    for (int i = 0; i < listed; i++) {
        ui_msg_append(message, sizeof(message), &len, plat_get_string(items[i].kind), items[i].name);
        ui_msg_append(message, sizeof(message), &len, "\n");
    }
    if (count > listed) {
        ui_msg_append(message, sizeof(message), &len, plat_get_string(STRING_UNSUPPORTED_OTHERS), count - listed);
        ui_msg_append(message, sizeof(message), &len, "\n");
    }

    const int explanation = !machine_missing ? STRING_UNSUPPORTED_REMOVE :
                            count > 1 ? STRING_UNSUPPORTED_REPLACE_REMOVE : STRING_UNSUPPORTED_REPLACE;
    ui_msg_append(message, sizeof(message), &len, "\n%s\n\n%s", plat_get_string(explanation),
                  plat_get_string(STRING_UNSUPPORTED_CONTINUE));

    return ui_msgbox_header(MBX_WARNING | MBX_QUESTION_YN, plat_get_string(STRING_UNSUPPORTED_TITLE), message) == 1;
}

/* The window of a long wait: a message and how far it is. It stays until the
   wait is over. */
class ProgressWindow : public BWindow {
public:
    ProgressWindow(const char *message, int total)
        : BWindow(BRect(0, 0, 360, 80), EMU_NAME, B_TITLED_WINDOW_LOOK, B_FLOATING_APP_WINDOW_FEEL,
                  B_NOT_ZOOMABLE | B_NOT_RESIZABLE | B_NOT_CLOSABLE | B_AVOID_FOCUS | B_AUTO_UPDATE_SIZE_LIMITS
                      | B_ASYNCHRONOUS_CONTROLS)
        , bar(new BStatusBar("progress", message))
    {
        bar->SetMaxValue((total > 0) ? total : 1);
        bar->SetExplicitMinSize(BSize(340, B_SIZE_UNSET));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(bar);
        CenterOnScreen();
    }

    bool QuitRequested() override { return MainWindow::app_quitting; }

    void SetValue(int value) { bar->SetTo(value); }

private:
    BStatusBar *bar;
};

/* Waits until poll() reaches total, with a window that shows how far it is
   when that takes more than a moment. Called off the window's thread. */
void
ui_progress_wait(const char *message, int total, int (*poll)(void *arg), void *arg)
{
    const bigtime_t show_at = system_time() + 250000;
    BMessenger      window;
    int             value;

    while ((value = poll(arg)) < total) {
        if (!window.IsValid() && (main_window != nullptr) && (system_time() >= show_at)) {
            BWindow *made = new ProgressWindow(message ? message : "", total);
            window        = BMessenger(made);
            made->Show();
        }
        if (window.LockTarget()) {
            BLooper *looper = nullptr;
            window.Target(&looper);
            static_cast<ProgressWindow *>(looper)->SetValue(value);
            looper->Unlock();
        }
        snooze(50000);
    }

    if (window.LockTarget()) {
        BLooper *looper = nullptr;
        window.Target(&looper);
        looper->Quit(); /* unlocks and deletes it */
    }
}

/* ------------------------------------------------------------ status bar */

/* The MT-32 LCD takes the field alone; otherwise the diagnostic-card text
   comes first and the status text after it, as in the Qt UI. */
void
ui_sb_update_text(void)
{
    std::string msg;
    {
        std::lock_guard<std::mutex> guard(text_lock);
        if (!sb_mt32lcdtext.empty())
            msg = sb_mt32lcdtext;
        else if (sb_buguitext.empty())
            msg = sb_text;
        else if (sb_text.empty())
            msg = sb_buguitext;
        else
            msg = sb_buguitext + "    " + sb_text;
    }
    post_text(MSG_STATUS_TEXT, msg.c_str());
}

void
ui_sb_mt32lcd(char *str)
{
    {
        std::lock_guard<std::mutex> guard(text_lock);
        sb_mt32lcdtext = str ? str : "";
    }
    ui_sb_update_text();
}

void
ui_sb_set_text(char *str)
{
    {
        std::lock_guard<std::mutex> guard(text_lock);
        sb_text = str ? str : "";
    }
    ui_sb_update_text();
}

void
ui_sb_bugui(char *str)
{
    {
        std::lock_guard<std::mutex> guard(text_lock);
        sb_buguitext = str ? str : "";
    }
    ui_sb_update_text();
}

void
ui_sb_set_ready(int ready)
{
    if (ready == 0) {
        ui_sb_bugui(nullptr);
        ui_sb_set_text(nullptr);
    }
}

/* Tooltips are built when the pointer is over an icon, so they are always
   current. */
void
ui_sb_update_tip(int)
{
}

/* The set of drives may have changed: rebuild the status-bar icons. */
void
ui_sb_update_panes(void)
{
    if (main_window != nullptr)
        main_window->PostMessage(MSG_SB_PANES);
}

/* Run state changes (runctl.h) mark the title while paused and refresh the
   pause and fast forward controls (MSG_EMU_STATUS -> UpdatePauseState());
   a new speed sample goes to the status line. The drive state is the
   core's (indicator.c, upstream PR 9212): the status view polls it with
   indicator_get(), so indicators need nothing here. */
void
ui_notify(int what)
{
    static char user_title[512];
    static int  was_paused = 0;

    if (what == UI_NOTIFY_RUN_STATE) {
        const int paused = (runctl_state() == RUN_PAUSED);
        if (paused != was_paused) {
            was_paused = paused;
            if (paused) {
                strlcpy(user_title, ui_window_title(nullptr), sizeof(user_title));
                char title[600];
                snprintf(title, sizeof(title), "%s - PAUSED", user_title);
                ui_window_title(title);
            } else if (user_title[0])
                ui_window_title(user_title);
            if (paused && mouse_capture)
                plat_mouse_capture(0);
        }
        ui_emu_status(runctl_speed());
    } else if (what == UI_NOTIFY_SPEED)
        ui_emu_status(runctl_speed());
    else if (what == UI_NOTIFY_MEDIA)
        haiku_media_changed();
}

} /* extern "C" */
