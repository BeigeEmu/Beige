/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: media playlists (see haiku_playlist.hpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <Button.h>
#include <Entry.h>
#include <FilePanel.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <ScrollView.h>
#include <String.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>

#include <unistd.h>

#include "haiku_modalwindow.hpp"
#include "haiku_newfloppydialog.hpp"
#include "haiku_playlist.hpp"

namespace fs = std::filesystem;

static const char *const HEADER   = "#EXTM3U";
static const char *const KIND_TAG = "#BEIGE-MEDIA:";

/* Far more than any playlist: something else was picked, such as an image. */
static const uintmax_t MAX_SIZE = 1024 * 1024;

/* ------------------------------------------------------------ helpers */

static std::string
trimmed(const std::string &s)
{
    const size_t first = s.find_first_not_of(" \t\r\n\f\v");
    if (first == std::string::npos)
        return std::string();
    return s.substr(first, s.find_last_not_of(" \t\r\n\f\v") - first + 1);
}

static bool
starts_with(const std::string &s, const char *prefix)
{
    return s.compare(0, strlen(prefix), prefix) == 0;
}

static bool
exists(const std::string &path)
{
    std::error_code ec;
    return fs::exists(path, ec);
}

static bool
valid_utf8(const std::string &s)
{
    size_t i = 0;
    while (i < s.size()) {
        const uint8_t c = static_cast<uint8_t>(s[i]);
        size_t        n;
        uint32_t      v;
        if (c < 0x80) {
            i++;
            continue;
        } else if ((c & 0xe0) == 0xc0) {
            n = 1;
            v = c & 0x1f;
        } else if ((c & 0xf0) == 0xe0) {
            n = 2;
            v = c & 0x0f;
        } else if ((c & 0xf8) == 0xf0) {
            n = 3;
            v = c & 0x07;
        } else
            return false;
        if (i + n >= s.size())
            return false;
        for (size_t k = 1; k <= n; k++) {
            const uint8_t d = static_cast<uint8_t>(s[i + k]);
            if ((d & 0xc0) != 0x80)
                return false;
            v = (v << 6) | (d & 0x3f);
        }
        static const uint32_t least[] = { 0, 0x80, 0x800, 0x10000 };
        if ((v < least[n]) || (v > 0x10ffff) || ((v >= 0xd800) && (v <= 0xdfff)))
            return false;
        i += n + 1;
    }
    return true;
}

bool
haiku_same_file(const std::string &a, const std::string &b)
{
    std::error_code ec;
    if (fs::path(a).lexically_normal() == fs::path(b).lexically_normal())
        return true;
    return fs::equivalent(a, b, ec) && !ec;
}

/* Names the images of a playlist that don't exist. Empty when all do. */
static std::string
missing_images(const std::vector<std::string> &items)
{
    const size_t shown = 10;
    size_t       n     = 0;
    std::string  names;

    for (const std::string &image : items) {
        if (exists(image))
            continue;
        if (n++ < shown)
            names += "\n" + image;
    }
    if (n == 0)
        return std::string();
    if (n > shown)
        names += "\n" B_UTF8_ELLIPSIS " and " + std::to_string(n - shown) + " more";
    return "These images of the playlist were not found:\n" + names;
}

/* ------------------------------------------------------ MediaPlaylist */

std::string
MediaPlaylist::Read(const std::string &filename, std::string *kind, std::vector<std::string> *items)
{
    static const char *const bad = "The file is not in the expected playlist format.\n\n";

    std::error_code ec;
    const uintmax_t size = fs::file_size(filename, ec);
    std::ifstream   file(filename, std::ios::binary);
    if (ec || !file)
        return std::string("The playlist could not be opened: ") + (ec ? ec.message() : std::string(strerror(errno)));
    if (size > MAX_SIZE)
        return std::string(bad) + "It is too large to be a playlist.";

    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (starts_with(text, "\xef\xbb\xbf"))
        text.erase(0, 3);
    if ((text.find('\0') != std::string::npos) || !valid_utf8(text))
        return std::string(bad) + "It is not a UTF-8 text file.";

    const fs::path folder = fs::absolute(filename, ec).parent_path();
    bool           first  = true;
    size_t         at     = 0;

    kind->clear();
    items->clear();
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(at, end - at);
        at               = end + 1;
        if (!line.empty() && (line.back() == '\r'))
            line.pop_back();

        if (first && (trimmed(line) != HEADER))
            return std::string(bad) + "Its first line is not " + HEADER + ".";
        first = false;

        if (starts_with(line, KIND_TAG))
            *kind = trimmed(line.substr(strlen(KIND_TAG)));
        if ((!line.empty() && (line[0] == '#')) || trimmed(line).empty())
            continue;
        items->push_back((folder / line).lexically_normal().string());
    }
    if (items->empty())
        return std::string(bad) + "It lists no images.";
    return std::string();
}

std::string
MediaPlaylist::Load(const std::string &filename, const std::string &kind)
{
    std::string              file_kind;
    std::vector<std::string> found;
    std::string              error = Read(filename, &file_kind, &found);

    if (error.empty() && !file_kind.empty() && (file_kind != kind))
        error = "The playlist is for another kind of drive (" + file_kind + ").";
    if (error.empty())
        error = missing_images(found);
    if (!error.empty())
        return error;

    std::error_code ec;
    path  = fs::absolute(filename, ec).lexically_normal().string();
    items = found;
    pos   = 0;
    return std::string();
}

std::string
MediaPlaylist::Save(const std::string &filename, const std::string &kind, const std::vector<std::string> &items)
{
    std::error_code ec;
    const fs::path  folder = fs::absolute(filename, ec).lexically_normal().parent_path();
    std::string     text   = std::string(HEADER) + "\n" + KIND_TAG + kind + "\n";

    for (const std::string &item : items) {
        /* Images in or below the playlist's folder are relative to it, so the folder can be moved. */
        const fs::path clean = fs::path(item).lexically_normal();
        std::string    line  = clean.lexically_relative(folder).string();
        if (line.empty() || (line == "..") || starts_with(line, "../"))
            line = clean.string();
        else if (line[0] == '#')
            line.insert(0, "./");
        text += line + "\n";
    }

    /* Written beside the file and renamed, so a failure leaves the old one. */
    const std::string temp = filename + ".new";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (file)
            file.write(text.data(), static_cast<std::streamsize>(text.size()));
        file.close();
        if (!file) {
            const std::string why = strerror(errno);
            unlink(temp.c_str());
            return why;
        }
    }
    if (rename(temp.c_str(), filename.c_str()) != 0) {
        const std::string why = strerror(errno);
        unlink(temp.c_str());
        return why;
    }
    return std::string();
}

/* ------------------------------------------------------------- window */

enum : uint32 {
    MSG_PL_KIND     = 'plkd',
    MSG_PL_NEW      = 'plnw',
    MSG_PL_OPEN     = 'plop',
    MSG_PL_OPENED   = 'plod',
    MSG_PL_ADD      = 'plad',
    MSG_PL_ADDED    = 'plaa',
    MSG_PL_REMOVE   = 'plrm',
    MSG_PL_CLEAR    = 'plcl',
    MSG_PL_UP       = 'plup',
    MSG_PL_DOWN     = 'pldn',
    MSG_PL_SAVE     = 'plsv',
    MSG_PL_SAVE_AS  = 'plsa',
    MSG_PL_SAVED    = 'plsd',
    MSG_PL_SELECTED = 'plsl',
};

/* An image, its name shortened in the middle; every other row is shaded,
   and an image that doesn't exist is marked. */
class PlaylistItem : public BListItem {
public:
    explicit PlaylistItem(const std::string &file)
        : file(file)
        , missing(!exists(file))
    {
    }

    void DrawItem(BView *owner, BRect frame, bool) override
    {
        const int32 row  = static_cast<BListView *>(owner)->IndexOf(this);
        rgb_color   back = ui_color(IsSelected() ? B_LIST_SELECTED_BACKGROUND_COLOR : B_LIST_BACKGROUND_COLOR);
        if (!IsSelected() && (row & 1))
            back = mix_color(back, ui_color(B_LIST_ITEM_TEXT_COLOR), 32);
        owner->SetLowColor(back);
        owner->FillRect(frame, B_SOLID_LOW);
        owner->SetHighColor(ui_color(IsSelected() ? B_LIST_SELECTED_ITEM_TEXT_COLOR : B_LIST_ITEM_TEXT_COLOR));

        font_height fh;
        owner->GetFontHeight(&fh);
        BString text(missing ? "(not found) " : "");
        text << file.c_str();
        owner->TruncateString(&text, B_TRUNCATE_MIDDLE, frame.Width() - 8);
        owner->DrawString(text.String(), BPoint(frame.left + 4, floorf(frame.top + (frame.Height() + fh.ascent - fh.descent) / 2)));
    }

    void Update(BView *owner, const BFont *font) override
    {
        BListItem::Update(owner, font);
        font_height fh;
        font->GetHeight(&fh);
        SetHeight(ceilf(fh.ascent + fh.descent + fh.leading) + 6);
    }

    const std::string file;

private:
    const bool missing;
};

class PlaylistWindow : public ModalWindow {
public:
    PlaylistWindow(BWindow *parent, const std::vector<PlaylistKind> &kinds, bool manager, const std::string &directory,
                   std::vector<std::string> *written)
        : ModalWindow(parent, "", B_NOT_ZOOMABLE)
        , kinds(kinds)
        , manager(manager)
        , directory(directory)
        , written(written)
    {
        BPopUpMenu *popup = new BPopUpMenu("kind");
        for (const PlaylistKind &kind : kinds)
            popup->AddItem(new BMenuItem(kind.label.c_str(), new BMessage(MSG_PL_KIND)));
        popup->ItemAt(0)->SetMarked(true);
        kind_menu   = popup;
        kind_field  = new BMenuField("kind", "Media:", popup);

        list = new BListView("images", B_MULTIPLE_SELECTION_LIST);
        list->SetSelectionMessage(new BMessage(MSG_PL_SELECTED));
        BScrollView *scroll = new BScrollView("scroll", list, 0, false, true);
        scroll->SetExplicitMinSize(BSize(420, 260));

        BButton *add = new BButton("add", "Add" B_UTF8_ELLIPSIS, new BMessage(MSG_PL_ADD));
        remove       = new BButton("remove", "Remove", new BMessage(MSG_PL_REMOVE));
        clear        = new BButton("clear", "Clear", new BMessage(MSG_PL_CLEAR));
        up           = new BButton("up", "Move up", new BMessage(MSG_PL_UP));
        down         = new BButton("down", "Move down", new BMessage(MSG_PL_DOWN));
        save         = new BButton("save", manager ? "Save" : "Save" B_UTF8_ELLIPSIS, new BMessage(MSG_PL_SAVE));
        save_as      = manager ? new BButton("save_as", "Save as" B_UTF8_ELLIPSIS, new BMessage(MSG_PL_SAVE_AS)) : nullptr;
        BButton *close = new BButton("close", manager ? "Close" : "Cancel", new BMessage(B_QUIT_REQUESTED));

        BGroupLayout *top = nullptr;
        BGroupLayout *end = nullptr;
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .AddGroup(B_HORIZONTAL)
                .GetLayout(&top)
            .End()
            .AddGroup(B_HORIZONTAL)
                .Add(scroll, 1)
                .AddGroup(B_VERTICAL)
                    .Add(add)
                    .Add(remove)
                    .Add(clear)
                    .Add(up)
                    .Add(down)
                    .AddGlue()
                .End()
            .End()
            .AddGroup(B_HORIZONTAL)
                .GetLayout(&end)
                .AddGlue()
            .End();
        if (manager) {
            top->AddView(kind_field, 1);
            top->AddView(new BButton("new", "New", new BMessage(MSG_PL_NEW)));
            top->AddView(new BButton("open", "Open" B_UTF8_ELLIPSIS, new BMessage(MSG_PL_OPEN)));
        }
        end->AddView(close);
        if (save_as != nullptr)
            end->AddView(save_as);
        end->AddView(save);
        SetDefaultButton(save);
        SetPlaylist(std::string());
    }

    ~PlaylistWindow() override
    {
        if (!manager)
            delete kind_field;
        while (BListItem *item = list->RemoveItem((int32) 0))
            delete item;
    }

    bool QuitRequested() override
    {
        if (quitting)
            return true;
        return KeepChanges(NEXT_QUIT);
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_PL_KIND:
                if (list->CountItems() > 0)
                    SetModified(true);
                break;
            case MSG_PL_SELECTED:
                UpdateButtons();
                break;
            case MSG_PL_NEW:
                if (KeepChanges(NEXT_NEW))
                    Next(NEXT_NEW);
                break;
            case MSG_PL_OPEN:
                if (KeepChanges(NEXT_OPEN))
                    Next(NEXT_OPEN);
                break;
            case MSG_PL_OPENED:
                {
                    entry_ref ref;
                    if (message->FindRef("refs", &ref) == B_OK)
                        Open(BPath(&ref).Path());
                    break;
                }
            case MSG_PL_ADD:
                filter.SetPatterns(kinds[Kind()].patterns);
                ShowPanel(add_panel, B_OPEN_PANEL, MSG_PL_ADDED, true, "Add images");
                break;
            case MSG_PL_ADDED:
                AddImages(message);
                break;
            case MSG_PL_REMOVE:
                for (int32 i = list->CountItems() - 1; i >= 0; i--) {
                    if (list->ItemAt(i)->IsSelected())
                        delete list->RemoveItem(i);
                }
                SetModified(true);
                break;
            case MSG_PL_CLEAR:
                ClearList();
                SetModified(true);
                break;
            case MSG_PL_UP:
            case MSG_PL_DOWN:
                {
                    const int32 row = list->CurrentSelection();
                    const int32 to  = row + ((message->what == MSG_PL_UP) ? -1 : 1);
                    if ((row < 0) || (to < 0) || (to >= list->CountItems()))
                        break;
                    list->SwapItems(row, to);
                    list->Select(to);
                    list->Invalidate();
                    list->ScrollToSelection();
                    SetModified(true);
                    break;
                }
            case MSG_PL_SAVE:
                next = NEXT_NOTHING;
                if (name.empty())
                    SaveAs();
                else
                    Write(name);
                break;
            case MSG_PL_SAVE_AS:
                next = NEXT_NOTHING;
                SaveAs();
                break;
            case MSG_PL_SAVED:
                {
                    entry_ref   ref;
                    const char *leaf = nullptr;
                    if ((message->FindRef("directory", &ref) != B_OK) || (message->FindString("name", &leaf) != B_OK))
                        break;
                    std::string file = std::string(BPath(&ref).Path()) + "/" + leaf;
                    if (fs::path(leaf).extension().empty())
                        file += ".m3u";
                    Write(file);
                    break;
                }
            default:
                ModalWindow::MessageReceived(message);
                break;
        }
    }

private:
    /* What to do once the changes were saved (or thrown away). */
    enum next_action { NEXT_NOTHING, NEXT_NEW, NEXT_OPEN, NEXT_QUIT };

    int Kind() const { return std::max<int32>(0, kind_menu->IndexOf(kind_menu->FindMarked())); }

    void ClearList()
    {
        while (BListItem *item = list->RemoveItem((int32) 0))
            delete item;
    }

    void SetModified(bool on)
    {
        modified = on;
        std::string title = manager ? "Playlist manager" : "New playlist";
        if (manager && !name.empty())
            title += " - " + fs::path(name).filename().string();
        if (manager && modified)
            title += "*";
        SetTitle(title.c_str());
        UpdateButtons();
    }

    /* The playlist in the list is the file's, just read or written, or a new one without a file. */
    void SetPlaylist(const std::string &file)
    {
        name = file;
        if (!file.empty())
            directory = fs::path(file).parent_path().string();
        SetModified(false);
    }

    void UpdateButtons()
    {
        const int32 first = list->CurrentSelection(0);
        const bool  one   = (first >= 0) && (list->CurrentSelection(1) < 0);
        const int32 n     = list->CountItems();
        remove->SetEnabled(first >= 0);
        clear->SetEnabled(n > 0);
        up->SetEnabled(one && (first > 0));
        down->SetEnabled(one && (first < n - 1));
        save->SetEnabled(n > 0);
        if (save_as != nullptr)
            save_as->SetEnabled(n > 0);
    }

    void ShowPanel(std::unique_ptr<BFilePanel> &panel, file_panel_mode mode, uint32 what, bool multiple, const char *title)
    {
        if (!panel) {
            BMessenger target(this);
            BMessage   msg(what);
            panel.reset(new BFilePanel(mode, &target, nullptr, B_FILE_NODE, multiple, &msg,
                                       (what == MSG_PL_ADDED) ? &filter : &playlist_filter, true));
        }
        if (!directory.empty())
            panel->SetPanelDirectory(directory.c_str());
        if (panel->Window()->Lock()) {
            panel->Window()->SetTitle(title);
            panel->Window()->Unlock();
        }
        if (mode == B_SAVE_PANEL)
            panel->SetSaveText(name.empty() ? "" : fs::path(name).filename().c_str());
        panel->Refresh();
        panel->Show();
    }

    void AddImages(const BMessage *message)
    {
        entry_ref ref;
        for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; i++) {
            const BPath path(&ref);
            list->AddItem(new PlaylistItem(path.Path()));
            directory = fs::path(path.Path()).parent_path().string();
        }
        list->Select(list->CountItems() - 1);
        list->ScrollToSelection();
        SetModified(true);
    }

    /* Before the list is replaced or closed: offers to save what was
       changed. False when it is not to go on, or goes on once it is saved. */
    bool KeepChanges(next_action then)
    {
        if (!manager || !modified)
            return true;

        /* An emptied list can't be saved: a playlist has at least one image. */
        const bool can_save = list->CountItems() > 0;
        if (!can_save && name.empty())
            return true;

        const int32 answer = haiku_question("Playlist manager", "The playlist has unsaved changes.", "Cancel", "Discard",
                                            can_save ? "Save" : nullptr);
        if (answer == 1)
            return true;
        if (answer == 2) {
            next = then;
            if (name.empty())
                SaveAs();
            else
                Write(name);
        }
        return false;
    }

    void Next(next_action what)
    {
        switch (what) {
            case NEXT_NEW:
                ClearList();
                SetPlaylist(std::string());
                break;
            case NEXT_OPEN:
                playlist_filter.SetPatterns({ "m3u", "m3u8" });
                ShowPanel(open_panel, B_OPEN_PANEL, MSG_PL_OPENED, false, "Open playlist");
                break;
            case NEXT_QUIT:
                quitting = true;
                PostMessage(B_QUIT_REQUESTED);
                break;
            default:
                break;
        }
    }

    void Open(const std::string &file)
    {
        std::string              kind;
        std::vector<std::string> items;
        std::string              error = MediaPlaylist::Read(file, &kind, &items);
        int                      index = Kind(); /* A playlist that names no kind. */

        if (error.empty() && !kind.empty()) {
            for (index = static_cast<int>(kinds.size()) - 1; (index >= 0) && (kinds[index].name != kind); index--)
                ;
            if (index < 0)
                error = "The playlist is for another kind of drive (" + kind + ").";
        }
        if (!error.empty()) {
            haiku_message("Unable to load the playlist", file + "\n\n" + error, B_STOP_ALERT);
            return;
        }

        kind_menu->ItemAt(index)->SetMarked(true);
        ClearList();
        for (const std::string &item : items)
            list->AddItem(new PlaylistItem(item));
        SetPlaylist(file);

        const std::string missing = missing_images(items);
        if (!missing.empty())
            haiku_message("Playlist manager", missing, B_WARNING_ALERT);
    }

    void SaveAs()
    {
        playlist_filter.SetPatterns({ "m3u", "m3u8" });
        ShowPanel(save_panel, B_SAVE_PANEL, MSG_PL_SAVED, false, "Save playlist");
    }

    void Write(const std::string &file)
    {
        std::vector<std::string> items;
        for (int32 i = 0; i < list->CountItems(); i++)
            items.push_back(static_cast<PlaylistItem *>(list->ItemAt(i))->file);

        const std::string error = MediaPlaylist::Save(file, kinds[Kind()].name, items);
        if (!error.empty()) {
            haiku_message("Unable to save the playlist", error, B_STOP_ALERT);
            return;
        }
        SetPlaylist(file);
        written->push_back(file);
        Next(manager ? next : NEXT_QUIT);
        next = NEXT_NOTHING;
    }

    const std::vector<PlaylistKind> kinds;
    const bool                      manager;
    std::string                     directory;
    std::vector<std::string>       *written;
    std::string                     name;
    bool                            modified = false;
    bool                            quitting = false;
    next_action                     next     = NEXT_NOTHING;

    /* The filters outlive the panels that use them. */
    ImageRefFilter              filter;
    ImageRefFilter              playlist_filter;
    std::unique_ptr<BFilePanel> add_panel;
    std::unique_ptr<BFilePanel> open_panel;
    std::unique_ptr<BFilePanel> save_panel;

    BMenu      *kind_menu;
    BMenuField *kind_field;
    BListView  *list;
    BButton    *remove;
    BButton    *clear;
    BButton    *up;
    BButton    *down;
    BButton    *save;
    BButton    *save_as;
};

std::string
haiku_playlist_new(BWindow *parent, const PlaylistKind &kind, const std::string &directory)
{
    std::vector<std::string> written;
    (new PlaylistWindow(parent, { kind }, false, directory, &written))->Go();
    return written.empty() ? std::string() : written.back();
}

std::vector<std::string>
haiku_playlist_manager(BWindow *parent, const std::vector<PlaylistKind> &kinds, const std::string &directory)
{
    std::vector<std::string> written;
    (new PlaylistWindow(parent, kinds, true, directory, &written))->Go();
    return written;
}
