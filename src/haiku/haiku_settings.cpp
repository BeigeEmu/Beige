/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Settings window.
 *
 *          The window follows the Qt Settings dialog (qt_settings.cpp): a
 *          list of pages on the left, the selected page on the right, OK and
 *          Cancel below. The pages are in haiku_settings_*.cpp. On OK, if
 *          anything changed, the pages write their values to the core and
 *          the main window hard-resets the machine (MSG_SETTINGS_CLOSED), as
 *          Qt does.
 *
 *          The emulation is paused while the window is open, so the core's
 *          tables and globals can be read and written from this thread.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Alert.h>
#include <Application.h>
#include <Button.h>
#include <CardLayout.h>
#include <CheckBox.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <ScrollView.h>
#include <StringView.h>

#include <dirent.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "haiku_frontend.hpp"
#include "haiku_icons.hpp"
#include "haiku_modalwindow.hpp"
#include "haiku_settings.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_settings_storage.hpp"
#include "haiku_speedlight.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/hdd.h>
#include <beige/hdc.h>
#include <beige/hdc_ide.h>
#include <beige/version.h>
}

enum : uint32 {
    MSG_PAGE_SELECTED = 'swpg',
    MSG_OK            = 'swok',
    MSG_CANCEL        = 'swcn',
};

/* Qt's settingsPages: each page's icon (an .ico of the Qt UI). */
static const struct {
    const char *name;
    const char *icon;
} page_icons[] = {
    { "Machine", "machine" },
    { "Display", "display" },
    { "Input devices", "input_devices" },
    { "Sound", "sound" },
    { "Network", "network" },
    { "Ports", "ports" },
    { "Storage controllers", "storage_controllers" },
    { "Hard disks", "hard_disk" },
    { "Floppy & CD-ROM drives", "floppy_and_cdrom_drives" },
    { "Other removable devices", "other_removable_devices" },
    { "Other peripherals", "other_peripherals" },
    { "Modems", "modem" },
    { "Integration", "Beige-green" },
};

static BBitmap *
page_icon(const char *name)
{
    for (const auto &page : page_icons) {
        if (strcmp(page.name, name) == 0)
            return haiku_icon(page.icon);
    }
    return nullptr;
}

/* The title above the page: its icon and name in bold, then a line (Qt's
   headerIcon, headerLabel and headerLine in qt_pageddialog.ui). */
class PageHeader : public BView {
public:
    PageHeader()
        : BView("page_header", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE)
        , icon(nullptr)
    {
        SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
        SetFont(be_bold_font);
        font_height fh;
        be_bold_font->GetHeight(&fh);
        const float height = std::max(16.0f, ceilf(fh.ascent + fh.descent)) + 10;
        SetExplicitMinSize(BSize(B_SIZE_UNSET, height));
        SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, height));
    }

    void Set(const char *name, BBitmap *bitmap)
    {
        title = name;
        icon  = bitmap;
        Invalidate();
    }

    void Draw(BRect) override
    {
        const BRect bounds = Bounds();
        const float row    = bounds.bottom - 3; /* above the line */
        if (icon != nullptr) {
            SetDrawingMode(B_OP_ALPHA);
            SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
            DrawBitmap(icon, BPoint(4, floorf((row - 16) / 2)));
            SetDrawingMode(B_OP_COPY);
        }
        font_height fh;
        GetFontHeight(&fh);
        SetHighUIColor(B_PANEL_TEXT_COLOR);
        DrawString(title.c_str(), BPoint(26, floorf((row + fh.ascent - fh.descent) / 2)));
        SetHighUIColor(B_PANEL_BACKGROUND_COLOR, B_DARKEN_2_TINT);
        StrokeLine(BPoint(bounds.left, bounds.bottom - 1), BPoint(bounds.right, bounds.bottom - 1));
        SetHighUIColor(B_PANEL_BACKGROUND_COLOR, B_LIGHTEN_2_TINT);
        StrokeLine(BPoint(bounds.left, bounds.bottom), BPoint(bounds.right, bounds.bottom));
    }

private:
    std::string title;
    BBitmap    *icon;
};

SettingsWindow::SettingsWindow(BWindow *owner)
    : BWindow(BRect(0, 0, 720, 480), "Settings", B_TITLED_WINDOW_LOOK,
              (owner != nullptr) ? B_MODAL_SUBSET_WINDOW_FEEL : B_NORMAL_WINDOW_FEEL,
              B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS | B_CLOSE_ON_ESCAPE)
    , owner(owner)
    , finished(false)
    , soft(false)
    , devices(false)
{
    /* Without an owner (settings-only mode, -S) it is an ordinary window
       and quits the application when closed. It gets that feel when it is
       created: a modal subset window has no workspaces of its own, and
       newer Haiku keeps it on none after a SetFeel(), so it never shows. */
    if (owner != nullptr)
        AddToSubset(owner);
    else
        SetWorkspaces(B_CURRENT_WORKSPACE);
    settings_set_current_machine(machine);

    SettingsPage *const created[] = {
        create_machine_page(this),
        create_display_page(),
        create_input_page(),
        create_sound_page(),
        create_network_page(),
        create_ports_page(),
        create_storage_controllers_page(),
        create_hard_disks_page(),
        create_floppy_cdrom_page(),
        create_other_removable_page(),
        create_other_peripherals_page(),
        create_modems_page(),
        create_integration_page(),
    };
    /* A page not written yet returns nullptr and is left out. */
    for (SettingsPage *page : created) {
        if (page != nullptr)
            pages.push_back(page);
    }

    page_list = new BListView("pages");
    page_list->SetSelectionMessage(new BMessage(MSG_PAGE_SELECTED));
    BScrollView *list_scroll = new BScrollView("pages_scroll", page_list, 0, false, false);
    list_scroll->SetExplicitMinSize(BSize(170, B_SIZE_UNSET));
    list_scroll->SetExplicitMaxSize(BSize(170, B_SIZE_UNLIMITED));

    cards               = new BCardLayout();
    BView *cards_holder = new BView("cards", 0, cards);
    cards_holder->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
    for (SettingsPage *page : pages) {
        page_list->AddItem(new SettingsIconItem(page->Name(), page_icon(page->Name())));
        cards->AddView(page);
    }
    header      = new PageHeader();
    speed_light = new SpeedLight();

    BButton *ok     = new BButton("ok", "OK", new BMessage(MSG_OK));
    BButton *cancel = new BButton("cancel", "Cancel", new BMessage(MSG_CANCEL));

    BLayoutBuilder::Group<>(this, B_VERTICAL)
        .SetInsets(B_USE_WINDOW_SPACING)
        .AddGroup(B_HORIZONTAL)
            .Add(list_scroll)
            .AddGroup(B_VERTICAL, 0, 1)
                .Add(header)
                .Add(cards_holder, 1)
            .End()
        .End()
        .AddGroup(B_HORIZONTAL)
            .Add(speed_light)
            .AddGlue()
            .Add(cancel)
            .Add(ok)
        .End();

    SetDefaultButton(ok);

    /* The Machine page goes first: starting it tells the others which
       machine to offer devices for. */
    for (SettingsPage *page : pages)
        page->Start();
    UpdateSpeedLight();
    page_list->Select(0);
    page_list->MakeFocus(true);

    if (owner != nullptr)
        CenterIn(owner->Frame());
    else
        CenterOnScreen();
}

void
SettingsWindow::MachineChanged(int machine_id)
{
    for (SettingsPage *page : pages)
        page->MachineChanged(machine_id);
}

/* After every change on the pages: the estimate costs nothing. */
void
SettingsWindow::UpdateSpeedLight()
{
    speed_machine_t m;

    settings_machine_speed_query(m);
    settings_display_speed_query(SettingsPage::CurrentMachine(), m);
    speed_light->SetMachine(m);
}

void
SettingsWindow::MessageReceived(BMessage *message)
{
    switch (message->what) {
        case MSG_PAGE_SELECTED:
            {
                /* A message with a "page" index (scripting) selects that page. */
                int32 wanted = -1;
                if ((message->FindInt32("page", &wanted) == B_OK) && (wanted >= 0)
                    && (wanted != page_list->CurrentSelection())) {
                    page_list->Select(wanted);
                    break;
                }
                const int32 index = page_list->CurrentSelection();
                if (index >= 0) {
                    cards->SetVisibleItem(index);
                    header->Set(pages[index]->Name(), page_icon(pages[index]->Name()));
                }
                break;
            }
        case MSG_SETTINGS_MODEMS:
            for (size_t i = 0; i < pages.size(); i++) {
                if (strcmp(pages[i]->Name(), "Modems") == 0)
                    page_list->Select(i);
            }
            break;
        case MSG_OK:
            Accept();
            break;
        case MSG_CANCEL:
            Finish(false);
            break;
        case MSG_SETTINGS_IGNORE:
            UpdateSpeedLight();
            break;
        default:
            for (SettingsPage *page : pages) {
                if (page->Handle(message)) {
                    UpdateSpeedLight();
                    return;
                }
            }
            BWindow::MessageReceived(message);
            break;
    }
}

/* The question before a hard reset, which can be the last one asked. */
class SaveQuestionWindow : public ModalWindow {
public:
    SaveQuestionWindow(BWindow *parent, bool *save, bool *ask_again)
        : ModalWindow(parent, EMU_NAME)
        , save(save)
        , ask_again(ask_again)
        , dont_ask(new BCheckBox("dont_ask", "Don't show this message again", nullptr))
    {
        BStringView *title = new BStringView("title", "Do you want to save the settings?");
        title->SetFont(be_bold_font);
        BButton *ok = new BButton("save", "Save", new BMessage(MSG_OK));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(title)
            .Add(new BStringView("text", "This will hard reset the emulated machine."))
            .Add(dont_ask)
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(MSG_CANCEL)))
                .Add(ok)
            .End();
        SetDefaultButton(ok);
    }

    void MessageReceived(BMessage *message) override
    {
        if ((message->what != MSG_OK) && (message->what != MSG_CANCEL)) {
            ModalWindow::MessageReceived(message);
            return;
        }
        *save      = message->what == MSG_OK;
        *ask_again = dont_ask->Value() != B_CONTROL_ON;
        Quit();
    }

private:
    bool      *save;
    bool      *ask_again;
    BCheckBox *dont_ask;
};

/* Like Settings::accept(): nothing changed closes the window; otherwise
   confirm the hard reset, write the pages to the core and let the main
   window reset the machine. In settings-only mode OK always saves, as Qt's
   main() does: a machine the VM manager has just created has no
   configuration file yet, and without one the manager can't list it. */
void
SettingsWindow::Accept()
{
    /* A controller that cannot have the IDE channels it needs (two cards
       that can only use the legacy ports, say) will not work: ask. */
    bus_owner_t    owners[IDE_BUS_MAX];
    ide_conflict_t conflicts[IDE_CONFLICTS_MAX];
    int            conflict_count = 0;
    const int      owned          = drives_ide_plan(owners, conflicts, &conflict_count);
    if (conflict_count > 0) {
        std::string lines;
        for (int i = 0; i < conflict_count; i++)
            lines += drives_conflict_text(i, owners, owned, conflicts, conflict_count) + "\n";
        if (haiku_question("IDE Conflict",
                           "These IDE controllers need channels that another device already has, and will not work:\n\n"
                               + lines + "\nDo you want to save the configuration anyway?",
                           "No", "Yes") != 1)
            return;
    }

    bool changed = false;
    bool reset   = false;
    for (SettingsPage *page : pages) {
        changed |= page->Changed();
        reset |= page->NeedsReset();
    }

    if (!changed && (owner != nullptr)) {
        Finish(false);
        return;
    }

    /* There is no machine to reset in settings-only mode. */
    if (reset && confirm_save && (owner != nullptr)) {
        bool save      = false;
        bool ask_again = true;
        (new SaveQuestionWindow(this, &save, &ask_again))->Go();
        if (!save)
            return;
        if (!ask_again) {
            confirm_save = 0;
            config_save_global_setting("Emulator", "confirm_save");
        }
    }

    /* What the running machine takes as it is (a PC Card, say) needs no
       reset (Qt: save(1)). */
    soft    = !reset && (owner != nullptr);
    devices = false;
    for (SettingsPage *page : pages)
        devices |= page->Changed() && page->ReopensDevices();
    settings_set_saving_soft(soft);
    for (SettingsPage *page : pages)
        page->Save();
    settings_set_saving_soft(false);

    Finish(true);
}

static bool
folder_is_empty(const char *path)
{
    DIR *dir = opendir(path);
    if (dir == nullptr)
        return false;
    int n = 0;
    while (readdir(dir) != nullptr)
        n++;
    closedir(dir);
    return n <= 2; /* . and .. */
}

void
SettingsWindow::Notify(bool apply)
{
    if (finished)
        return;
    finished = true;

    /* Settings::reject(): the options written before OK go back, and so does
       the folder of a machine that never came to be. */
    if (!apply) {
        for (SettingsPage *page : pages)
            page->Restore();
        if (folder_is_empty(usr_path))
            rmdir(usr_path);
    }

    if (owner != nullptr) {
        BMessage msg(MSG_SETTINGS_CLOSED);
        msg.AddBool("apply", apply);
        msg.AddBool("soft", soft);
        msg.AddBool("devices", devices);
        owner->PostMessage(&msg);
    } else {
        /* Settings-only mode: save and leave, as Qt's main() does. */
        if (apply)
            config_save();
        be_app->PostMessage(B_QUIT_REQUESTED);
    }
}

void
SettingsWindow::Finish(bool apply)
{
    Notify(apply);
    Quit();
}

bool
SettingsWindow::QuitRequested()
{
    /* Closing the window is Cancel. */
    Notify(false);
    return true;
}
