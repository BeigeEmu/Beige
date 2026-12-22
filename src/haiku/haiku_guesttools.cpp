/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: Beige Guest Tools, the UI side. See
 *          haiku_guesttools.hpp.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <Alert.h>
#include <Bitmap.h>
#include <Clipboard.h>
#include <Entry.h>
#include <Message.h>
#include <MessageRunner.h>
#include <Messenger.h>
#include <Path.h>
#include <View.h>
#include <Window.h>

#include <algorithm>
#include <atomic>
#include <codecvt>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <locale>
#include <mutex>
#include <vector>

#include <unistd.h>

#include "haiku_guesttools.hpp"
#include "haiku_mediamenu.hpp"

/* The core headers are not self-contained: keep this order. */
extern "C" {
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/cdrom.h>
#include <beige/fdd.h>
#include <beige/plat.h>
#include <beige/mouse.h>
#include <beige/guest_tools_proto.h>
#include <beige/guest_tools.h>
#include <beige/guest_tools_version.h>
#include <beige/version.h>
}

namespace fs = std::filesystem;

/* The install media, built in. */
#define GT_EMBED(name, file)                                                                \
    __asm__(".section .rodata\n.balign 16\n.global " #name "\n" #name ":\n.incbin \"" file \
            "\"\n.global " #name "_end\n" #name "_end:\n.byte 0\n.previous\n");             \
    extern "C" const uint8_t name[];                                                        \
    extern "C" const uint8_t name##_end[]
GT_EMBED(beige_guest_tools_iso, GUEST_TOOLS_DIR "/beige-guest-tools.iso");
GT_EMBED(beige_guest_tools_img, GUEST_TOOLS_DIR "/beige-guest-tools.img");

enum : uint32 {
    MSG_GT_POLL      = 'gtpo',
    MSG_GT_SET_TEXT  = 'gtst', /* string "text" */
    MSG_GT_SET_FILES = 'gtsf', /* string "path", several */
    MSG_GT_DRAG_DONE = 'gtdd', /* string "path", several */
};

static BWindow        *gt_window = nullptr;
static BView          *gt_view   = nullptr;
static BMessageRunner *gt_poll   = nullptr;
static BMessenger      gt_messenger;

/* The host's clipboard and drag as last seen, read by the emulation thread. */
static std::mutex               gt_mutex;
static bool                     host_has_text = false;
static std::u16string           host_text;
static std::vector<std::string> host_files;
static std::vector<std::string> drag_files;
static std::vector<std::string> own_files; /* the guest's, put on the clipboard by us */

/* Window thread. */
static bool pointer_active = false;
static bool drag_out       = false;

/* debug_cmd "gt files": the host clipboard is left alone. */
static std::atomic<bool> debug_files { false };

/* ------------------------------------------------------------------ text */

typedef std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t> utf16_converter;

/* Text that is not valid becomes "?". */
static std::string
to_utf8(const uint16_t *text, size_t chars)
{
    utf16_converter convert("?", u"?");
    const auto     *begin = reinterpret_cast<const char16_t *>(text);
    return convert.to_bytes(begin, begin + chars);
}

static std::u16string
to_utf16(const std::string &text)
{
    utf16_converter convert("?", u"?");
    return convert.from_bytes(text);
}

/* ----------------------------------------------------------------- files */

/* Emulation thread only: the host files as the guest reads them, one
   snapshot per source, and the files coming from the guest. */
struct FileEntry {
    std::string    path;
    std::u16string name; /* '\' between the parts */
    uint32_t       flags;
    uint64_t       size;
};

static std::vector<FileEntry> snapshot[2];
static FILE                  *read_file   = nullptr;
static int                    read_source = -1;
static int                    read_index  = -1;

static std::string              upload_dir;
static std::vector<std::string> upload_paths;
static FILE                    *write_file   = nullptr;
static int                      write_index  = -1;
static int                      upload_count = 0;

static void
close_file(FILE *&file)
{
    if (file != nullptr)
        fclose(file);
    file = nullptr;
}

/* <global data dir>/guest-tools/clipboard: one folder per set from a guest,
   named <process id>-<n>. */
static fs::path
data_dir()
{
    char dir[1024];

    plat_get_global_data_dir(dir, sizeof(dir));
    return fs::path(dir) / "guest-tools";
}

static std::string
staging_prefix()
{
    return std::to_string(static_cast<int>(getpid())) + "-";
}

static void
add_entries(std::vector<FileEntry> &list, const fs::path &path, const std::string &name)
{
    std::error_code ec;

    if (list.size() >= GT_FILES_MAX_ENTRIES)
        return;
    if (fs::is_directory(path, ec)) {
        list.push_back({ path.string(), to_utf16(name), GT_FILE_DIR, 0 });
        if (fs::is_symlink(path, ec))
            return;
        std::vector<fs::path> children;
        for (fs::directory_iterator it(path, ec), end; !ec && (it != end); it.increment(ec))
            children.push_back(it->path());
        std::sort(children.begin(), children.end());
        for (const fs::path &child : children)
            add_entries(list, child, name + "\\" + child.filename().string());
    } else if (fs::is_regular_file(path, ec)) {
        const uintmax_t size = fs::file_size(path, ec);
        if (!ec)
            list.push_back({ path.string(), to_utf16(name), 0, static_cast<uint64_t>(size) });
    }
}

static int
files_list(int source)
{
    std::vector<std::string> files;

    if ((source < 0) || (source > 1))
        return -1;
    {
        std::lock_guard<std::mutex> lock(gt_mutex);
        files = (source == GT_SOURCE_DRAG) ? drag_files : host_files;
    }
    if (files.empty())
        return -1;

    snapshot[source].clear();
    if (read_source == source) {
        close_file(read_file);
        read_source = -1;
        read_index  = -1;
    }
    for (const std::string &path : files)
        add_entries(snapshot[source], path, fs::path(path).filename().string());
    return static_cast<int>(snapshot[source].size());
}

static bool
entry_valid(int source, int index)
{
    return (source >= 0) && (source <= 1) && (index >= 0) && (index < static_cast<int>(snapshot[source].size()));
}

static int
files_entry(int source, int index, uint32_t *flags, uint64_t *size, const uint16_t **name, size_t *chars)
{
    if (!entry_valid(source, index))
        return -1;

    const FileEntry &e = snapshot[source][index];
    *flags             = e.flags;
    *size              = e.size;
    *name              = reinterpret_cast<const uint16_t *>(e.name.c_str());
    *chars             = e.name.size();
    return 0;
}

static int
files_read(int source, int index, uint64_t offset, void *buf, uint32_t bytes)
{
    if (!entry_valid(source, index) || (snapshot[source][index].flags & GT_FILE_DIR))
        return -1;
    if ((source != read_source) || (index != read_index)) {
        close_file(read_file);
        read_source = -1;
        read_index  = -1;
        read_file   = fopen(snapshot[source][index].path.c_str(), "rb");
        if (read_file == nullptr)
            return -1;
        read_source = source;
        read_index  = index;
    }
    if (fseeko(read_file, static_cast<off_t>(offset), SEEK_SET) != 0)
        return -1;
    const size_t got = fread(buf, 1, bytes, read_file);
    return ((got == 0) && ferror(read_file)) ? -1 : static_cast<int>(got);
}

/* A guest's name for something, as a path under the set's folder; empty if
   it would leave the folder or has no name. */
static std::string
safe_name(const std::string &name)
{
    std::string out;
    size_t      start = 0;

    while (start <= name.size()) {
        size_t end = name.find('\\', start);
        if (end == std::string::npos)
            end = name.size();

        std::string clean;
        for (size_t i = start; i < end; i++) {
            const unsigned char c = name[i];
            if ((c >= 0x20) && (strchr("<>:\"/|?*", c) == nullptr))
                clean += static_cast<char>(c);
        }
        /* Windows drops trailing dots and spaces. */
        while (!clean.empty() && ((clean.back() == '.') || (clean.back() == ' ')))
            clean.pop_back();
        if (clean.empty())
            return std::string();
        out += (out.empty() ? "" : "/") + clean;
        start = end + 1;
    }
    return out;
}

/* Drop the sets this process made, but the one on the clipboard. */
static void
remove_staging(const std::string &keep)
{
    std::error_code       ec;
    std::vector<fs::path> old;

    for (fs::directory_iterator it(data_dir() / "clipboard", ec), end; !ec && (it != end); it.increment(ec)) {
        if ((it->path().filename().string().rfind(staging_prefix(), 0) == 0) && (it->path().string() != keep))
            old.push_back(it->path());
    }
    for (const fs::path &dir : old)
        fs::remove_all(dir, ec);
}

/* The folder of the guest's files the clipboard still offers. */
static std::string
staging_in_use()
{
    std::lock_guard<std::mutex> lock(gt_mutex);
    if (!own_files.empty() && (own_files == host_files))
        return fs::path(own_files.front()).parent_path().string();
    return std::string();
}

static int
files_end(int action)
{
    std::vector<std::string> top;
    std::error_code          ec;

    close_file(write_file);
    write_index = -1;
    if (upload_dir.empty())
        return (action == GT_FILES_CANCEL) ? 0 : -1;

    if ((action == GT_FILES_CLIPBOARD) || (action == GT_FILES_DRAG)) {
        for (const std::string &path : upload_paths) {
            if (fs::path(path).parent_path() == fs::path(upload_dir))
                top.push_back(path);
        }
    }
    if (top.empty())
        fs::remove_all(upload_dir, ec);
    upload_dir.clear();
    upload_paths.clear();

    if (debug_files) {
        for (const std::string &path : top)
            pclog("Guest Tools: guest file for the host %s: %s\n", (action == GT_FILES_DRAG) ? "drag" : "clipboard",
                  path.c_str());
        return 0;
    }
    if (!top.empty()) {
        BMessage msg((action == GT_FILES_DRAG) ? MSG_GT_DRAG_DONE : MSG_GT_SET_FILES);
        for (const std::string &path : top)
            msg.AddString("path", path.c_str());
        gt_messenger.SendMessage(&msg);
    }
    return 0;
}

static int
files_begin(void)
{
    std::error_code ec;

    files_end(GT_FILES_CANCEL);
    remove_staging(staging_in_use());

    const fs::path dir = data_dir() / "clipboard" / (staging_prefix() + std::to_string(++upload_count));
    fs::remove_all(dir, ec);
    if (!fs::create_directories(dir, ec))
        return -1;
    upload_dir = dir.string();
    return 0;
}

static int
files_add(uint32_t flags, uint64_t, const uint16_t *name, size_t chars)
{
    std::error_code ec;

    if (upload_dir.empty())
        return -1;
    const std::string rel = safe_name(to_utf8(name, chars));
    if (rel.empty())
        return -1;

    const fs::path path = fs::path(upload_dir) / rel;
    fs::create_directories((flags & GT_FILE_DIR) ? path : path.parent_path(), ec);
    if (ec)
        return -1;
    if (!(flags & GT_FILE_DIR)) {
        FILE *file = fopen(path.c_str(), "wb");
        if (file == nullptr)
            return -1;
        fclose(file);
    }
    upload_paths.push_back(path.string());
    return static_cast<int>(upload_paths.size()) - 1;
}

static int
files_write(int index, uint64_t offset, const void *buf, uint32_t bytes)
{
    if ((index < 0) || (index >= static_cast<int>(upload_paths.size())))
        return -1;
    if (index != write_index) {
        close_file(write_file);
        write_file  = fopen(upload_paths[index].c_str(), "r+b");
        write_index = (write_file != nullptr) ? index : -1;
        if (write_file == nullptr)
            return -1;
    }
    if (fseeko(write_file, static_cast<off_t>(offset), SEEK_SET) != 0)
        return -1;
    return (fwrite(buf, 1, bytes, write_file) == bytes) ? 0 : -1;
}

static void
files_debug(const char *paths)
{
    std::vector<std::string> files;
    std::string              all(paths);
    size_t                   start = 0;

    debug_files = true;
    while (start < all.size()) {
        size_t end = all.find('|', start);
        if (end == std::string::npos)
            end = all.size();
        if (end > start)
            files.push_back(all.substr(start, end - start));
        start = end + 1;
    }
    std::lock_guard<std::mutex> lock(gt_mutex);
    host_files = files;
    drag_files = files;
}

static const guest_tools_file_ops_t file_ops = {
    files_list, files_entry, files_read, files_begin, files_add, files_write, files_end, files_debug,
};

/* ------------------------------------------------------------- clipboard */

/* Emulation thread. */
static void
set_host_text(const uint16_t *text, size_t chars)
{
    BMessage msg(MSG_GT_SET_TEXT);
    msg.AddString("text", to_utf8(text, chars).c_str());
    gt_messenger.SendMessage(&msg);
}

/* Emulation thread. */
static uint16_t *
get_host_text(size_t *chars)
{
    std::lock_guard<std::mutex> lock(gt_mutex);

    *chars = 0;
    if (!host_has_text)
        return nullptr;
    auto *copy = static_cast<uint16_t *>(malloc((host_text.size() + 1) * sizeof(uint16_t)));
    if (copy == nullptr)
        return nullptr;
    memcpy(copy, host_text.c_str(), (host_text.size() + 1) * sizeof(uint16_t));
    *chars = host_text.size();
    return copy;
}

/* The files a message refers to: a drag's "refs", and Tracker's clipboard
   entries, each under a name of its own. */
static std::vector<std::string>
message_files(const BMessage *message)
{
    std::vector<std::string> files;
    char                    *name = nullptr;
    type_code                type;
    int32                    count = 0;

    for (int32 i = 0; message->GetInfo(B_REF_TYPE, i, &name, &type, &count) == B_OK; i++) {
        for (int32 j = 0; j < count; j++) {
            entry_ref ref;
            if (message->FindRef(name, j, &ref) != B_OK)
                continue;
            const BPath path(&ref);
            if (path.InitCheck() == B_OK)
                files.emplace_back(path.Path());
        }
    }
    return files;
}

static void
host_clipboard_changed()
{
    std::string              text;
    bool                     has = false;
    std::vector<std::string> files;

    if (debug_files || !be_clipboard->Lock())
        return;
    if (BMessage *clip = be_clipboard->Data()) {
        const char *data = nullptr;
        ssize_t     size = 0;
        if (clip->FindData("text/plain", B_MIME_TYPE, reinterpret_cast<const void **>(&data), &size) == B_OK) {
            has = true;
            text.assign(data, strnlen(data, size));
        }
        files = message_files(clip);
    }
    be_clipboard->Unlock();

    /* The guest sees LF line ends only. */
    size_t cr = 0;
    while ((cr = text.find("\r\n", cr)) != std::string::npos)
        text.erase(cr, 1);

    {
        std::lock_guard<std::mutex> lock(gt_mutex);
        const std::u16string        wide = to_utf16(text);
        /* Our own copy of the guest's text coming back: nothing new. */
        if ((has == host_has_text) && (wide == host_text) && (files == host_files))
            return;
        host_has_text = has;
        host_text     = wide;
        host_files    = files;
        /* The guest's own files: it has them already. */
        if (!files.empty() && (files == own_files))
            return;
    }
    guest_tools_host_clipboard_changed();
}

static void
put_text(const char *text)
{
    {
        std::lock_guard<std::mutex> lock(gt_mutex);
        const std::u16string        wide = to_utf16(text);
        if (host_has_text && (wide == host_text))
            return;
        host_has_text = true;
        host_text     = wide;
        host_files.clear();
    }
    if (!be_clipboard->Lock())
        return;
    be_clipboard->Clear();
    be_clipboard->Data()->AddData("text/plain", B_MIME_TYPE, text, strlen(text));
    be_clipboard->Commit();
    be_clipboard->Unlock();
}

/* The files "path" of a message, as refs in another. */
static std::vector<std::string>
add_refs(const BMessage *from, BMessage *to, bool tracker_names)
{
    std::vector<std::string> files;
    const char              *path = nullptr;

    for (int32 i = 0; from->FindString("path", i, &path) == B_OK; i++) {
        entry_ref ref;
        node_ref  node;
        BEntry    entry(path);
        if ((entry.GetRef(&ref) != B_OK) || (entry.GetNodeRef(&node) != B_OK))
            continue;
        if (tracker_names) {
            char name[64];
            snprintf(name, sizeof(name), "r%" B_PRIdDEV "_%" B_PRIdINO, node.device, node.node);
            to->AddRef(name, &ref);
            /* Tracker's kCopySelectionTo: a copy, not a move. */
            name[0] = 'm';
            to->AddInt32(name, 'Tcsl');
        } else
            to->AddRef("refs", &ref);
        files.emplace_back(path);
    }
    return files;
}

/* The guest's files on the clipboard, as Tracker's Copy puts them there. */
static void
put_files(const BMessage *message)
{
    if (!be_clipboard->Lock())
        return;
    be_clipboard->Clear();
    const std::vector<std::string> files = add_refs(message, be_clipboard->Data(), true);
    {
        std::lock_guard<std::mutex> lock(gt_mutex);
        own_files = files;
    }
    be_clipboard->Commit();
    be_clipboard->Unlock();
}

/* ------------------------------------------------------------------ drag */

bool
haiku_guest_tools_drag_enter(const BMessage *drag)
{
    if ((drag == nullptr) || !guest_tools_pointer_active() || !guest_tools_files_enabled())
        return false;

    const std::vector<std::string> files = message_files(drag);
    if (files.empty())
        return false;
    std::lock_guard<std::mutex> lock(gt_mutex);
    drag_files = files;
    return true;
}

static uint32
host_buttons()
{
    BPoint where;
    uint32 now = 0;
    gt_view->GetMouse(&where, &now, false);
    return now;
}

/* The guest has sent the files it was dragging: carry them on as a drag of
   the host's, if the button is still down. */
static void
start_host_drag(const BMessage *message)
{
    if (!(host_buttons() & B_PRIMARY_MOUSE_BUTTON))
        return;

    BMessage                       drag(B_SIMPLE_DATA);
    const std::vector<std::string> files = add_refs(message, &drag, false);
    if (!files.empty())
        gt_view->DragMessage(&drag, BRect(0, 0, 31, 31));
}

/* ------------------------------------------------------------------ poll */

static void
poll()
{
    const bool active = guest_tools_pointer_active() != 0;

    /* Pointer integration took over: let go of a mouse captured before. */
    if (active && !pointer_active && mouse_capture)
        plat_mouse_capture(0);
    pointer_active = active;

    /* The agent caught a guest drag of files leaving the display: the guest
       drops it on the agent, so let go of the guest's button. */
    const bool out = guest_tools_drag_out() != 0;
    if (out && !drag_out)
        mouse_set_buttons_ex(mouse_get_buttons_ex() & ~1);
    drag_out = out;
}

bool
haiku_guest_tools_message(BMessage *message)
{
    switch (message->what) {
        case MSG_GT_POLL:
            poll();
            return true;
        case B_CLIPBOARD_CHANGED:
            host_clipboard_changed();
            return true;
        case MSG_GT_SET_TEXT:
            put_text(message->GetString("text", ""));
            return true;
        case MSG_GT_SET_FILES:
            put_files(message);
            return true;
        case MSG_GT_DRAG_DONE:
            start_host_drag(message);
            return true;
        default:
            return false;
    }
}

void
haiku_guest_tools_start(BWindow *window, BView *view)
{
    gt_window    = window;
    gt_view      = view;
    gt_messenger = BMessenger(window);

    be_clipboard->StartWatching(gt_messenger);
    host_clipboard_changed();
    guest_tools_set_clipboard_handlers(set_host_text, get_host_text);
    guest_tools_set_file_ops(&file_ops);
    guest_tools_insert_media_hook = [] {
        gt_messenger.SendMessage(MSG_GUEST_TOOLS_INSERT);
    };

    BMessage tick(MSG_GT_POLL);
    gt_poll = new BMessageRunner(gt_messenger, &tick, 50000);
}

void
haiku_guest_tools_stop()
{
    if (gt_window == nullptr)
        return;
    delete gt_poll;
    gt_poll = nullptr;
    be_clipboard->StopWatching(gt_messenger);
    guest_tools_set_clipboard_handlers(nullptr, nullptr);
    guest_tools_set_file_ops(nullptr);
    guest_tools_insert_media_hook = nullptr;
    /* The files stay while the clipboard still offers them. */
    remove_staging(staging_in_use());
    gt_window = nullptr;
    gt_view   = nullptr;
}

/* --------------------------------------------------------- install media */

static std::string
version_string(unsigned int version)
{
    char text[32];

    if (version <= 1)
        return "1.0";
    snprintf(text, sizeof(text), "%u.%u.%u", version >> 24, (version >> 16) & 0xff, version & 0xffff);
    return text;
}

std::string
haiku_guest_tools_label()
{
    const unsigned int version = guest_tools_agent_version();

    if ((version != 0) && (version < GT_TOOLS_VERSION))
        return "Update Beige Guest Tools (" + version_string(version) + " \xE2\x86\x92 " GT_TOOLS_VERSION_STR ")" B_UTF8_ELLIPSIS;
    return "Install Beige Guest Tools " GT_TOOLS_VERSION_STR B_UTF8_ELLIPSIS;
}

/* The built-in image, written once to the global data directory; its name
   carries a hash, so a newer build never overwrites an image in use. */
static std::string
media_file(bool cd)
{
    const uint8_t  *data = cd ? beige_guest_tools_iso : beige_guest_tools_img;
    const size_t    size = (cd ? beige_guest_tools_iso_end : beige_guest_tools_img_end) - data;
    uint32_t        hash = 2166136261u;
    char            name[64];
    std::error_code ec;

    for (size_t i = 0; i < size; i++)
        hash = (hash ^ data[i]) * 16777619u;
    snprintf(name, sizeof(name), "beige-guest-tools-%08x.%s", static_cast<unsigned>(hash), cd ? "iso" : "img");

    fs::create_directories(data_dir(), ec);
    const std::string path = (data_dir() / name).string();
    if (fs::exists(path, ec) && (fs::file_size(path, ec) == size))
        return path;

    FILE *file = fopen(path.c_str(), "wb");
    if (file == nullptr)
        return std::string();
    const bool good = fwrite(data, 1, size, file) == size;
    return ((fclose(file) == 0) && good) ? path : std::string();
}

/* Not modal: the machine keeps running while it shows. */
static void
show_note(const std::string &text, alert_type type)
{
    BAlert *alert = new BAlert("Beige Guest Tools", text.c_str(), "OK", nullptr, nullptr, B_WIDTH_AS_USUAL, type);
    alert->SetFlags(alert->Flags() | B_CLOSE_ON_ESCAPE);
    alert->Go(nullptr);
}

void
haiku_guest_tools_insert(BWindow *, MediaMenu *media)
{
    int cd = -1;
    int fd = -1;

    if (!guest_tools_enabled) {
        show_note("Beige Guest Tools are off for this machine.\n\nTurn them on in Settings > Integration first, then "
                  "install them.", B_INFO_ALERT);
        return;
    }
    for (int i = 0; (i < CDROM_NUM) && (cd < 0); i++) {
        if (cdrom[i].bus_type != CDROM_BUS_DISABLED)
            cd = i;
    }
    for (int i = 0; (i < FDD_NUM) && (fd < 0); i++) {
        if (fdd_get_type(&drives[i]) != 0)
            fd = i;
    }
    if ((cd < 0) && (fd < 0)) {
        show_note("This machine has no CD-ROM or floppy drive to put the Guest Tools in.", B_WARNING_ALERT);
        return;
    }

    const std::string path = media_file(cd >= 0);
    if (path.empty() || !media->Mount((cd >= 0) ? HAIKU_MEDIA_CDROM : HAIKU_MEDIA_FLOPPY, (cd >= 0) ? cd : fd, path.c_str())) {
        show_note("Could not write the Guest Tools image to the data directory.", B_WARNING_ALERT);
        return;
    }

    if (cd >= 0)
        show_note("The Beige Guest Tools CD is in the machine's CD-ROM drive.\n\nWindows 95 and later start the installer "
                  "by themselves. If not, run BEIGEGT.EXE from the CD; on Windows 3.x, GTWIN.EXE (Program Manager: "
                  "File > Run).", B_INFO_ALERT);
    else {
        const std::string drive(1, static_cast<char>('A' + fd));
        show_note("The Beige Guest Tools floppy is in drive " + drive + ":.\n\nRun " + drive + ":\\BEIGEGT.EXE (Windows 95 "
                  "and later) or " + drive + ":\\GTWIN.EXE (Windows 3.x: Program Manager, File > Run).", B_INFO_ALERT);
    }
}
