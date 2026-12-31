/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Media menu, like the Qt MediaMenu
 *          (qt_mediamenu.cpp), with the recent-image lists of the Qt
 *          MediaHistoryManager (qt_mediahistorymanager.cpp).
 *
 *          The menus are made again each time they open, from the core's
 *          state, so nothing has to be updated after a mount. Mounting
 *          follows Qt step by step.
 *          The emulation keeps running, as in Qt, except around an 86F
 *          export, where Qt pauses it too.
 *
 *          Every mount and eject goes through the core (media.h), which
 *          tells ui_notify() (haiku_ui.cpp) about each change, whoever made
 *          it; haiku_media_changed() passes that on to the main window,
 *          which records the history and moves the playlists along.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Alert.h>
#include <Directory.h>
#include <Entry.h>
#include <FilePanel.h>
#include <Menu.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <Window.h>

#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "haiku_iconmenuitem.hpp"
#include "haiku_icons.hpp"
#include "haiku_mediamenu.hpp"
#include "haiku_modalwindow.hpp"
#include "haiku_newfloppydialog.hpp"
#include "haiku_playlist.hpp"
#include "haiku_settings_common.hpp"

/* The core headers are not self-contained: keep this order (as in Qt). */
extern "C" {
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/plat.h>
#include <beige/cassette.h>
#include <beige/machine.h>
#include <beige/cartridge.h>
#include <beige/fdd.h>
#include <beige/fdd_86f.h>
#include <beige/cdrom.h>
#include <beige/cdrom_interface.h>
#include <beige/hdc.h>
#include <beige/scsi.h>
#include <beige/scsi_device.h>
#include <beige/rdisk.h>
#include <beige/mo.h>
#include <beige/md.h>
#include <beige/scsi_tape.h>
#include <beige/lpt.h>
#include <beige/sound.h>
#include <beige/ui.h>
#include "haiku_runctl.hpp"
#include <beige/thread.h>
#include <beige/network.h>
#include <beige/mem.h>
#include <beige/path.h>
#include <beige/plat_floppy_ioctl.h>
#include <beige/fat_image.h>
#include <beige/hdd.h>
#include <beige/media.h>
#include <beige/version.h>

extern volatile int fdcinited;
}

enum : uint32 {
    MSG_MM_NEW           = 'mmnw', /* "type", "id" */
    MSG_MM_EXISTING      = 'mmex', /* "type", "id", "wp" */
    MSG_MM_FOLDER        = 'mmfo', /* "type", "id": floppy or CD-ROM folder */
    MSG_MM_HISTORY       = 'mmhi', /* "type", "id", "slot" */
    MSG_MM_HOST_FLOPPY   = 'mmhf', /* "id", "path" */
    MSG_MM_EXPORT        = 'mmxp', /* "id" */
    MSG_MM_EJECT         = 'mmej', /* "type", "id" */
    MSG_MM_CAS_RECORD    = 'mmcr',
    MSG_MM_CAS_PLAY      = 'mmcp',
    MSG_MM_CAS_REWIND    = 'mmcw',
    MSG_MM_CAS_FFWD      = 'mmcf',
    MSG_MM_CD_MUTE       = 'mmmu', /* "id" */
    MSG_MM_NIC           = 'mmni', /* "id" */
    MSG_MM_CLEAR_HISTORY = 'mmch',
    MSG_MM_CHANGED       = 'mmcu', /* haiku_media_changed() */
    MSG_MM_PL_NEW        = 'mmpn', /* "type", "id" */
    MSG_MM_PL_OPEN       = 'mmpo', /* "type", "id" */
    MSG_MM_PL_STEP       = 'mmps', /* "type", "id", "by" */
    MSG_MM_PL_CLOSE      = 'mmpc', /* "type", "id" */
    MSG_MM_SET_STEP      = 'mmst', /* "type", "id", "by": the next or previous image of a numbered set */
};

/* File panel requests: the panel's B_REFS_RECEIVED / B_SAVE_REQUESTED
   carries "mm_action" with one of these, and the fields of the item. */
enum {
    PANEL_OPEN = 1, /* mount the file in drive "type"/"id", "wp" */
    PANEL_MD_NEW,   /* create the file and mount it in MD DATA drive "id" */
    PANEL_FOLDER,   /* mount the folder in drive "type"/"id" */
    PANEL_CASSETTE_NEW,
    PANEL_EXPORT_86F, /* "id" */
    PANEL_PLAYLIST,   /* load the playlist in drive "type"/"id" */
};

static const char *const PANEL_TAG = "mm_action";

static const int MEDIA_TYPES = HAIKU_MEDIA_MD + 1;

/* The types are the core's kinds of drive. */
static_assert(((int) HAIKU_MEDIA_CASSETTE == (int) MEDIA_CASSETTE) && ((int) HAIKU_MEDIA_CARTRIDGE == (int) MEDIA_CARTRIDGE)
                  && ((int) HAIKU_MEDIA_FLOPPY == (int) MEDIA_FLOPPY) && ((int) HAIKU_MEDIA_CDROM == (int) MEDIA_CDROM)
                  && ((int) HAIKU_MEDIA_RDISK == (int) MEDIA_RDISK) && ((int) HAIKU_MEDIA_MO == (int) MEDIA_MO)
                  && ((int) HAIKU_MEDIA_TAPE == (int) MEDIA_TAPE) && ((int) HAIKU_MEDIA_MD == (int) MEDIA_MD),
              "haiku_media_type must match media_kind_t");

/* ------------------------------------------------------------ helpers */

static bool
starts_with(const std::string &s, const char *prefix)
{
    return s.compare(0, strlen(prefix), prefix) == 0;
}

/* QFileInfo::fileName() */
static std::string
leaf_name(const std::string &path)
{
    const size_t slash = path.rfind('/');
    return (slash == std::string::npos) ? path : path.substr(slash + 1);
}

/* QFileInfo::suffix() */
static std::string
suffix_of(const std::string &path)
{
    const std::string leaf = leaf_name(path);
    const size_t      dot  = leaf.rfind('.');
    return (dot == std::string::npos) ? std::string() : leaf.substr(dot + 1);
}

/* Whether a history entry still names something that exists, as
   MediaHistoryManager::removeMissingImages() decides it: a relative path
   is taken from usr_path, "wp://" is dropped, and a host drive must have
   its device node. */
static bool
image_exists(const std::string &fn)
{
    struct stat st;

    if (fn.empty())
        return false;

    if (starts_with(fn, "ioctl://"))
        return stat(fn.c_str() + 8, &st) == 0;

    const std::string path = starts_with(fn, "wp://") ? fn.substr(5) : fn;
    std::vector<char> buf(path.begin(), path.end());
    buf.push_back('\0');

    char temp[MAX_IMAGE_PATH_LEN * 2] = { 0 };
    if (path_abs(buf.data())) {
        if (path.size() > (MAX_IMAGE_PATH_LEN - 1))
            return false;
        snprintf(temp, sizeof(temp), "%s", path.c_str());
    } else {
        if ((strlen(usr_path) + strlen(path_get_slash(usr_path)) + path.size()) > (MAX_IMAGE_PATH_LEN - 1))
            return false;
        snprintf(temp, sizeof(temp), "%s%s%s", usr_path, path_get_slash(usr_path), path.c_str());
    }
    path_normalize(temp);

    return stat(temp, &st) == 0;
}

static void
show_alert(const char *title, const char *text, alert_type type)
{
    const std::string message = std::string(title) + "\n\n" + text;
    BAlert           *alert   = new BAlert(EMU_NAME, message.c_str(), "OK", nullptr, nullptr, B_WIDTH_AS_USUAL, type);
    alert->Go(nullptr);
}

static BMessage *
drive_message(uint32 what, int type, int id)
{
    BMessage *msg = new BMessage(what);
    msg->AddInt32("type", type);
    msg->AddInt32("id", id);
    return msg;
}

static BMenuItem *
add_item(BMenu *menu, const std::string &label, BMessage *msg, bool enabled = true, bool marked = false,
         BBitmap *icon = nullptr)
{
    BMenuItem *item = (icon != nullptr) ? new IconMenuItem(label.c_str(), msg, icon) : new BMenuItem(label.c_str(), msg);
    item->SetEnabled(enabled);
    item->SetMarked(marked);
    menu->AddItem(item);
    return item;
}

/* Separators collapse, as in a QMenu: none first, none twice in a row. */
static void
add_separator(BMenu *menu)
{
    const int32 n = menu->CountItems();
    if ((n > 0) && (dynamic_cast<BSeparatorItem *>(menu->ItemAt(n - 1)) == nullptr))
        menu->AddSeparatorItem();
}

static void
trim_separator(BMenu *menu)
{
    const int32 n = menu->CountItems();
    if ((n > 0) && (dynamic_cast<BSeparatorItem *>(menu->ItemAt(n - 1)) != nullptr))
        delete menu->RemoveItem(n - 1);
}

static void
set_targets(BMenu *menu, const BMessenger &target)
{
    for (int32 i = 0; i < menu->CountItems(); i++) {
        BMenuItem *item = menu->ItemAt(i);
        if (item->Submenu() != nullptr)
            set_targets(item->Submenu(), target);
        else
            item->SetTarget(target);
    }
}

static int
max_devices(int type)
{
    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            return 1;
        case HAIKU_MEDIA_CARTRIDGE:
            return 2;
        case HAIKU_MEDIA_FLOPPY:
            return FDD_NUM;
        case HAIKU_MEDIA_CDROM:
            return CDROM_NUM;
        case HAIKU_MEDIA_RDISK:
            return RDISK_NUM;
        case HAIKU_MEDIA_MO:
            return MO_NUM;
        case HAIKU_MEDIA_TAPE:
            return TAPE_NUM;
        case HAIKU_MEDIA_MD:
            return MD_NUM;
        default:
            return 0;
    }
}

/* The core's history slots for a drive (MAX_PREV_IMAGES each). */
static char **
core_history(int type, int index)
{
    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            return &cassette_image_history[0];
        case HAIKU_MEDIA_CARTRIDGE:
            return &cart_image_history[index][0];
        case HAIKU_MEDIA_FLOPPY:
            return &drives[index].image_history[0];
        case HAIKU_MEDIA_CDROM:
            return &cdrom[index].image_history[0];
        case HAIKU_MEDIA_RDISK:
            return &rdisk_drives[index].image_history[0];
        case HAIKU_MEDIA_MO:
            return &mo_drives[index].image_history[0];
        case HAIKU_MEDIA_TAPE:
            return &tape_drives[index].image_history[0];
        case HAIKU_MEDIA_MD:
            return &md_drives[index].image_history[0];
        default:
            return nullptr;
    }
}

static std::string
current_image(int type, int index)
{
    char buf[MAX_IMAGE_PATH_LEN];
    return media_get_path(static_cast<media_kind_t>(type), index, buf, sizeof(buf));
}

/* The images a kind of drive takes, and the archives it can be filled from. */
static std::vector<std::string>
image_patterns(int type)
{
    static const std::vector<std::string> archives = {
        "7z", "cab", "cpio", "lha", "lzh", "rar", "tar", "taz", "tb2", "tbz", "tbz2", "tgz", "tlz", "txz", "tz2",
        "tzst", "xar", "zip", "tar.bz2", "tar.gz", "tar.lz", "tar.lzma", "tar.xz", "tar.z", "tar.zst"
    };
    std::vector<std::string> patterns;

    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            return { "pcm", "raw", "wav", "cas" };
        case HAIKU_MEDIA_CARTRIDGE:
            return { "a", "b", "jrc" };
        case HAIKU_MEDIA_FLOPPY:
            patterns = { "0??", "1??", "??0", "86f", "bin", "cq?", "d??", "flp", "hdm", "im?", "json", "pfi", "pri",
                         "psi", "raw", "scp", "td0", "*fd?", "mfm", "xdf" };
            break;
        case HAIKU_MEDIA_CDROM:
            patterns = { "iso", "cue", "toc", "ccd", "mds", "mdx", "b5t", "b6t", "nrg", "aaruf", "aaruformat", "aif", "chd",
                         "dvdram", "vhd", "qcow2" };
            break;
        case HAIKU_MEDIA_RDISK:
            patterns = { "im?", "rdi", "sdi", "zdi" };
            break;
        case HAIKU_MEDIA_MO:
            patterns = { "im?", "mdi" };
            break;
        case HAIKU_MEDIA_TAPE:
            return { "tap" };
        case HAIKU_MEDIA_MD:
            return { "img" };
        default:
            return {};
    }
    patterns.insert(patterns.end(), archives.begin(), archives.end());
    return patterns;
}

/* Why a folder or an archive could not be mounted. */
static const char *
folder_error(int result)
{
    switch (result) {
        case FAT_IMAGE_UNSUPPORTED:
            return "The selected drive does not support folder mounting.";
        case FAT_IMAGE_FULL:
            return "The contents don't fit on any medium the drive takes, or a file is 4 GB or larger.";
        case FAT_IMAGE_ROOT_FULL:
            return "There are too many files in the top folder for the root directory of the medium.";
        case FAT_IMAGE_WRITE_ERROR:
            return "The temporary image could not be written.";
        case FAT_IMAGE_NO_MEMORY:
            return "There is not enough memory to build the image.";
        default:
            return "The folder or archive could not be read.";
    }
}

/* ---------------------------------------------- playlists: the names */

/* The #BEIGE-MEDIA name of a kind of drive, and what the dialog calls it. */
static PlaylistKind
playlist_kind(int type)
{
    static const struct {
        const char *name;
        const char *label;
    } kinds[MEDIA_TYPES] = {
        { "cassette", "Cassette" },
        { "cartridge", "Cartridge" },
        { "floppy", "Floppy disk" },
        { "optical", "CD/DVD" },
        { "removable-disk", "Removable disk (ZIP and others)" },
        { "mo", "Magneto-optical disk" },
        { "tape", "Tape" },
        { "md-data", "MD DATA" },
    };
    return { kinds[type].name, kinds[type].label, image_patterns(type) };
}

/* A drive's name, for the notices. */
static std::string
drive_name(int type, int id)
{
    static const char *const names[MEDIA_TYPES]
        = { "Cassette", "Cartridge", "Floppy", "CD-ROM", "Removable disk", "MO", "Tape", "MD DATA" };
    return (type == HAIKU_MEDIA_CASSETTE) ? names[type] : names[type] + (" " + std::to_string(id + 1));
}

/* The accelerators of each kind's playlist (acc_keys[] in beige.c). */
static const char *const playlist_keys[MEDIA_TYPES][2] = {
    { "previous_cassette", "next_cassette" },
    { "previous_cartridge", "next_cartridge" },
    { "previous_floppy", "next_floppy" },
    { "previous_cdrom", "next_cdrom" },
    { "previous_rdisk", "next_rdisk" },
    { "previous_mo", "next_mo" },
    { "previous_tape", "next_tape" },
    { "previous_md", "next_md" },
};

/* ------------------------------------------------- which drives exist */

/* MachineStatus::hasIDE() / hasSCSI() and the iterate*() checks of
   qt_machinestatus.cpp. */
static bool
has_ide()
{
    if ((machine_has_flags(machine, MACHINE_IDE_QUAD) > 0) || other_ide_present)
        return true;

    const char *hdc_name = hdc_get_internal_name(hdc_current[0]);
    if (hdc_name == nullptr)
        return false;
    return !strncmp(hdc_name, "ide", 3) || !strncmp(hdc_name, "xtide", 5) || !strncmp(hdc_name, "mcide", 5);
}

static bool
has_scsi()
{
    return (machine_has_flags(machine, MACHINE_SCSI) > 0) || other_scsi_present || (scsi_card_current[0] != 0)
        || (scsi_card_current[1] != 0) || (scsi_card_current[2] != 0) || (scsi_card_current[3] != 0);
}

static bool
drive_present(int type, int i)
{
    if ((i < 0) || (i >= max_devices(type)))
        return false;

    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            return cassette_enable > 0;

        case HAIKU_MEDIA_CARTRIDGE:
            return i < machine_has_cartridge(machine);

        case HAIKU_MEDIA_FLOPPY:
            return fdcinited && (fdd_get_type(&drives[i]) != 0);

        case HAIKU_MEDIA_CDROM:
            {
                const int bus = cdrom[i].bus_type;
                if ((bus == CDROM_BUS_ATAPI) && !has_ide())
                    return false;
                if ((bus == CDROM_BUS_SCSI) && !has_scsi())
                    return false;
                if (((bus == CDROM_BUS_SONY) || (bus == CDROM_BUS_CM100) || (bus == CDROM_BUS_PHILIPS)
                     || (bus == CDROM_BUS_HITACHI) || (bus == CDROM_BUS_MITSUMI) || (bus == CDROM_BUS_MKE))
                    && (cdrom_interface_current == 0)
                    && !cdrom_interface_has_owner(i)
                    && !((bus == CDROM_BUS_MITSUMI) && (machines[machine].init == machine_at_tandy_vis_init))
                    /* A Mitsumi drive behind a parallel port pod has no card either. */
                    && !((bus == CDROM_BUS_MITSUMI) && (cdrom[i].priv != nullptr)))
                    return false;
                return bus != 0;
            }

        case HAIKU_MEDIA_RDISK:
            {
                const int bus = rdisk_drives[i].bus_type;
                if (((bus == RDISK_BUS_ATAPI) || (bus == RDISK_BUS_IDE)) && !has_ide())
                    return false;
                if ((bus == RDISK_BUS_SCSI) && !has_scsi())
                    return false;
                return bus != 0;
            }

        case HAIKU_MEDIA_MO:
            {
                const int bus = mo_drives[i].bus_type;
                if ((bus == MO_BUS_ATAPI) && !has_ide())
                    return false;
                if ((bus == MO_BUS_SCSI) && !has_scsi())
                    return false;
                return bus != 0;
            }

        case HAIKU_MEDIA_MD:
            return (md_drives[i].bus_type == MD_BUS_SCSI) && has_scsi();

        case HAIKU_MEDIA_TAPE:
            {
                const int bus = tape_drives[i].bus_type;
                if ((bus == TAPE_BUS_ATAPI) && !has_ide())
                    return false;
                if ((bus == TAPE_BUS_SCSI) && !has_scsi())
                    return false;
                /* A parallel-port tape needs the port it sits on to exist. */
                if ((bus == TAPE_BUS_LPT) && !lpt_ports[tape_drives[i].lpt_port].enabled)
                    return false;
                return bus != 0;
            }

        default:
            return false;
    }
}

static const char *
cdrom_bus_name(int bus)
{
    switch (bus) {
        case CDROM_BUS_ATAPI:
            return "ATAPI";
        case CDROM_BUS_SCSI:
            return "SCSI";
        case CDROM_BUS_MITSUMI:
            return "Mitsumi";
        case CDROM_BUS_PHILIPS:
            return "Philips/LMS";
        case CDROM_BUS_SONY:
            return "Sony";
        case CDROM_BUS_CM100:
            return "Philips CM-100/CM-153";
        case CDROM_BUS_HITACHI:
            return "Hitachi";
        case CDROM_BUS_MKE:
            return "Panasonic/MKE";
        case CDROM_BUS_LPT:
            return "LPT";
        default:
            return "Unknown Bus";
    }
}

static const char *
rdisk_bus_name(int bus)
{
    switch (bus) {
        case RDISK_BUS_IDE:
            return "IDE";
        case RDISK_BUS_ATAPI:
            return "ATAPI";
        case RDISK_BUS_SCSI:
            return "SCSI";
        case RDISK_BUS_LPT:
            return "LPT";
        default:
            return "Unknown Bus";
    }
}

static const char *
mo_bus_name(int bus)
{
    switch (bus) {
        case MO_BUS_ATAPI:
            return "ATAPI";
        case MO_BUS_SCSI:
            return "SCSI";
        default:
            return "Unknown Bus";
    }
}

static const char *
tape_bus_name(int bus)
{
    switch (bus) {
        case TAPE_BUS_ATAPI:
            return "ATAPI";
        case TAPE_BUS_SCSI:
            return "SCSI";
        case TAPE_BUS_FDC:
            return "FDC";
        case TAPE_BUS_LPT:
            return "LPT";
        default:
            return "Unknown Bus";
    }
}

static const char *
net_type_name(int type)
{
    switch (type) {
        case NET_TYPE_SLIRP:
            return "SLiRP";
        case NET_TYPE_PCAP:
            return "PCAP";
        case NET_TYPE_VDE:
            return "VDE";
        case NET_TYPE_TAP:
            return "TAP";
        case NET_TYPE_NLSWITCH:
            return "Local Switch";
        case NET_TYPE_NRSWITCH:
            return "Remote Switch";
        default:
            return "Null Driver";
    }
}

/* "Host CD/DVD Drive (dev)" for an "ioctl://dev" path. */
static std::string
host_drive_name(const std::string &fn)
{
    return "Host CD/DVD Drive (" + fn.substr(8) + ")";
}

/* ------------------------------------------------------------- Impl */

typedef std::vector<std::string> history_list;

struct MediaMenu::Impl {
    explicit Impl(BWindow *w);
    ~Impl();

    BWindow                  *window;
    std::vector<history_list> history[MEDIA_TYPES]; /* [type][drive] */

    ImageRefFilter open_filter; /* outlive the panels that use them */
    ImageRefFilter save_filter;
    BFilePanel    *open_panel = nullptr;
    BFilePanel    *dir_panel  = nullptr;
    BFilePanel    *save_panel = nullptr;

    /* MediaHistoryManager */
    void        HistoryInit();
    void        Serialize(int type);
    std::string ImageForSlot(int type, int index, int slot) const;
    void        AddToHistory(int type, int index, const std::string &image_name, const std::string &new_image_name);
    void        ClearHistory();

    /* menus */
    std::string Title(int type, int id) const;
    void        Fill(BMenu *menu, int type, int id);
    void        AddHistory(BMenu *menu, int type, int id);
    void        AddEject(BMenu *menu, int type, int id);

    /* file panels */
    void PrepareOpen(BFilePanel *panel, const BMessage &msg, const char *title);
    void OpenFile(int type, int id, bool wp);
    void OpenFolder(int type, int id);
    void OpenPlaylist(int type, int id);
    void SaveFile(BMessage &msg, const char *title, const std::vector<std::string> &patterns);
    void PanelResult(BMessage *message);

    /* actions */
    void NewImage(int type, int id);
    void Mount(int type, int id, const std::string &fn, bool wp);
    void ReportMount(int type, int result, const media_status_t &status);
    void HistorySelect(int type, int id, int slot);
    void Eject(int type, int id);

    void FloppyExportTo86f(int i, const std::string &fn);
    void CdromMute(int i);

    /* What was in each drive when last looked, for the history. */
    std::vector<std::string> last_image[MEDIA_TYPES];
    void                     Snapshot();
    void                     RecordHistory(int type, int id);
    void                     Changed();
    void                     Refresh();

    /* playlists */
    std::vector<MediaPlaylist> playlists[MEDIA_TYPES]; /* [type][drive] */
    void AddPlaylist(BMenu *menu, int type, int id);
    void AddSetSteps(BMenu *menu, int type, int id);
    void SetStep(int type, int id, int by);
    int  PlaylistKeyDrive(int type) const;
    void PlaylistRestore();
    void PlaylistNew(int type, int id);
    void PlaylistManage();
    void PlaylistSaved(const std::string &filename);
    void PlaylistLoad(int type, int id, const std::string &filename);
    void PlaylistStep(int type, int id, int by);
    void PlaylistMount(int type, int id, int pos);
    void PlaylistClose(int type, int id);
    void PlaylistFollow(int type, int id, bool changed);
};

MediaMenu::Impl::Impl(BWindow *w)
    : window(w)
{
    HistoryInit();
    for (int type = 0; type < MEDIA_TYPES; type++) {
        last_image[type].resize(max_devices(type));
        playlists[type].resize(max_devices(type));
    }
    Snapshot();
    PlaylistRestore();
}

MediaMenu::Impl::~Impl()
{
    delete open_panel;
    delete dir_panel;
    delete save_panel;
}

/* ---------------------------------------------------------- history */

static void
deduplicate(history_list &list, const std::vector<std::string> &names)
{
    std::vector<std::string> remove;
    for (const std::string &item : list) {
        if (item.empty())
            continue;
        for (const std::string &name : names) {
            if (!name.empty() && (item == name))
                remove.push_back(item);
        }
    }
    for (const std::string &name : remove) {
        for (size_t k = 0; k < list.size();) {
            if (list[k] == name)
                list.erase(list.begin() + k);
            else
                k++;
        }
    }
}

static void
remove_missing(history_list &list)
{
    for (std::string &fn : list) {
        if (fn.empty())
            continue;
        if (!image_exists(fn)) {
            fn.clear();
            config_save();
        }
    }
}

static void
fill_missing(history_list &list)
{
    while (list.size() < MAX_PREV_IMAGES)
        list.push_back(std::string());
}

/* The constructor of MediaHistoryManager: read the core's lists, then drop
   the mounted image and the missing files from them. */
void
MediaMenu::Impl::HistoryInit()
{
    for (int type = 0; type < MEDIA_TYPES; type++) {
        history[type].assign(max_devices(type), history_list(MAX_PREV_IMAGES));
        for (int i = 0; i < max_devices(type); i++) {
            char **slots = core_history(type, i);
            for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
                if ((slots != nullptr) && (slots[slot] != nullptr))
                    history[type][i][slot] = slots[slot];
            }
        }
    }

    for (int type = 0; type < MEDIA_TYPES; type++) {
        for (int i = 0; i < max_devices(type); i++) {
            history_list list = history[type][i];
            deduplicate(list, { current_image(type, i) });
            remove_missing(list);
            fill_missing(list);
            history[type][i] = list;
            Serialize(type);
        }
    }
}

void
MediaMenu::Impl::Serialize(int type)
{
    for (int i = 0; i < max_devices(type); i++) {
        char **slots = core_history(type, i);
        if (slots == nullptr)
            continue;
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            if (slots[slot] != nullptr)
                snprintf(slots[slot], MAX_IMAGE_PATH_LEN, "%s", history[type][i][slot].c_str());
        }
    }
}

std::string
MediaMenu::Impl::ImageForSlot(int type, int index, int slot) const
{
    if ((type < 0) || (type >= MEDIA_TYPES) || (index < 0) || (index >= (int) history[type].size()))
        return std::string();
    const history_list &list = history[type][index];
    return ((slot >= 0) && (slot < (int) list.size())) ? list[slot] : std::string();
}

void
MediaMenu::Impl::AddToHistory(int type, int index, const std::string &image_name, const std::string &new_image_name)
{
    if ((type < 0) || (type >= MEDIA_TYPES) || (index < 0) || (index >= (int) history[type].size()))
        return;

    history_list list = history[type][index];

    deduplicate(list, { image_name, new_image_name });
    if (!image_name.empty())
        list.insert(list.begin(), image_name);
    if (list.size() > MAX_PREV_IMAGES)
        list.pop_back();
    fill_missing(list);
    remove_missing(list);

    history[type][index] = list;
    Serialize(type);

    config_save();
}

/* MediaMenu::clearImageHistory() */
void
MediaMenu::Impl::ClearHistory()
{
    for (int type = 0; type < MEDIA_TYPES; type++) {
        history[type].assign(max_devices(type), history_list(MAX_PREV_IMAGES));
        Serialize(type);
        /* A drive that was emptied keeps the set of images it went through, as after an eject; forget it too. */
        for (int id = 0; (type < MEDIA_KIND_MAX) && (id < media_drive_count(static_cast<media_kind_t>(type))); id++) {
            if (current_image(type, id).empty())
                media_reset_series(static_cast<media_kind_t>(type), id);
        }
    }
    ui_sb_update_panes();
}

/* ------------------------------------------------------------ menus */

std::string
MediaMenu::Impl::Title(int type, int id) const
{
    const std::string name  = current_image(type, id);
    const std::string shown = name.empty() ? std::string("(empty)") : name;
    char              head[256];

    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            return "Cassette: " + shown;
        case HAIKU_MEDIA_CARTRIDGE:
            if (machine_is_mindset(machine))
                snprintf(head, sizeof(head), "Cartridge %i (%s): ", id + 1, (id == 0) ? "Hard Disk ROM" : "Video Titler ROM");
            else
                snprintf(head, sizeof(head), "Cartridge %i: ", id + 1);
            break;
        case HAIKU_MEDIA_FLOPPY:
            snprintf(head, sizeof(head), "Floppy %i (%s): ", id + 1, fdd_getname(fdd_get_type(&drives[id])));
            break;
        case HAIKU_MEDIA_CDROM:
            snprintf(head, sizeof(head), "CD-ROM %i (%s): ", id + 1, cdrom_bus_name(cdrom[id].bus_type));
            if (starts_with(name, "ioctl://"))
                return head + host_drive_name(name);
            break;
        case HAIKU_MEDIA_RDISK:
            snprintf(head, sizeof(head), "Removable disk %i (%s): ", id + 1, rdisk_bus_name(rdisk_drives[id].bus_type));
            break;
        case HAIKU_MEDIA_MO:
            snprintf(head, sizeof(head), "MO %i (%s): ", id + 1, mo_bus_name(mo_drives[id].bus_type));
            break;
        case HAIKU_MEDIA_TAPE:
            snprintf(head, sizeof(head), "Tape %i (%s): ", id + 1, tape_bus_name(tape_drives[id].bus_type));
            break;
        case HAIKU_MEDIA_MD:
            snprintf(head, sizeof(head), "MD DATA %i (SCSI): ", id + 1);
            break;
        default:
            return shown;
    }
    return head + shown;
}

/* The icons of a drive's menu, as qt_mediamenu.cpp picks them: the image
   icon (with Qt's indicators drawn over it: new, browse, eject,
   write_protected), and for CD-ROM drives the folder, host drive, unmuted
   and empty-drive icons by the drive type. */
struct drive_icons {
    const char *image;
    const char *folder;
    const char *host;
    const char *unmute;
    const char *drive;
    const char *playlist = nullptr;
};

static drive_icons
icons_for(int type, int id)
{
    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            return { "cassette_image", nullptr, nullptr, nullptr, nullptr };
        case HAIKU_MEDIA_CARTRIDGE:
            return { "cartridge_image", nullptr, nullptr, nullptr, nullptr };
        case HAIKU_MEDIA_FLOPPY:
            if (fdd_is_525(&drives[id]))
                return { "floppy_525_image", "floppy_525_folder", "floppy_525_host", nullptr, "floppy_525", "floppy_525_playlist" };
            return { "floppy_35_image", "floppy_35_folder", "floppy_35_host", nullptr, "floppy_35", "floppy_35_playlist" };
        case HAIKU_MEDIA_CDROM:
            {
                const int t = cdrom[id].type;
                if (cdrom_is_dvd(t))
                    return { "dvdrom_image", "dvdrom_folder", "dvdrom_host", "dvdrom_unmute", "dvdrom" };
                return { "cdrom_image", "cdrom_folder", "cdrom_host", "cdrom_unmute", "cdrom" };
            }
        case HAIKU_MEDIA_RDISK:
            switch (rdisk_drives[id].type) {
                case RDISK_TYPE_ZIP_100:
                case RDISK_TYPE_ZIP_100_PLUS:
                case RDISK_TYPE_ZIP_250:
                case RDISK_TYPE_ZIP_750:
                    return { "zip_image", "zip_folder", nullptr, nullptr, "zip" };
                case RDISK_TYPE_JAZ_1GB:
                case RDISK_TYPE_JAZ_2GB:
                    return { "jaz_image", "jaz_folder", nullptr, nullptr, "jaz" };
                case RDISK_TYPE_SYJET_1_5GB:
                case RDISK_TYPE_SYJET_S:
                case RDISK_TYPE_SPARQ_1GB:
                case RDISK_TYPE_SQ5200C:
                case RDISK_TYPE_SQ3105S:
                case RDISK_TYPE_EZ230S:
                case RDISK_TYPE_EZ135A:
                case RDISK_TYPE_EZ230A:
                case RDISK_TYPE_SQ3105A:
                case RDISK_TYPE_SQ3270A:
                case RDISK_TYPE_EZ135S:
                case RDISK_TYPE_SQ3270S:
                case RDISK_TYPE_SQ5110C:
                case RDISK_TYPE_SQ555:
                    return { "syquest_image", "syquest_folder", nullptr, nullptr, "syquest" };
                default:
                    return { "rdisk_image", "rdisk_folder", nullptr, nullptr, "rdisk" };
            }
        case HAIKU_MEDIA_MO:
            return { "mo_image", "mo_folder", nullptr, nullptr, "mo" };
        case HAIKU_MEDIA_MD:
            return { "md_image", nullptr, nullptr, nullptr, "md" };
        case HAIKU_MEDIA_TAPE:
            return { "tape_image", nullptr, nullptr, nullptr, nullptr };
        default:
            return { nullptr, nullptr, nullptr, nullptr, nullptr };
    }
}

/* The image icon with one of Qt's indicators over it. */
static BBitmap *
image_icon(int type, int id, const char *indicator = nullptr, const char *indicator2 = nullptr)
{
    const char *image = icons_for(type, id).image;
    return (image != nullptr) ? haiku_icon_with(image, indicator, indicator2) : nullptr;
}

/* The icon of what an image path is: a host drive, a folder, an image, or the
   empty drive itself. */
static const char *
path_icon(int type, int id, const std::string &path)
{
    const drive_icons icons = icons_for(type, id);
    const std::string file  = starts_with(path, "wp://") ? path.substr(5) : path;
    struct stat       st;

    if (path.empty() && (icons.drive != nullptr))
        return icons.drive;
    if (starts_with(path, "ioctl://") && (icons.host != nullptr))
        return icons.host;
    if ((icons.folder != nullptr) && (stat(file.c_str(), &st) == 0) && S_ISDIR(st.st_mode))
        return icons.folder;
    return icons.image;
}

/* The recent images (MediaMenu::updateImageHistory()): one item per entry
   that still exists, numbered as Qt numbers them. */
void
MediaMenu::Impl::AddHistory(BMenu *menu, int type, int id)
{
    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
        const std::string fn = ImageForSlot(type, id, slot);
        std::string       name;

        if (fn.empty())
            continue;
        if (starts_with(fn, "ioctl://")) {
            /* A host drive is always listed. */
            name = (type == HAIKU_MEDIA_CDROM) ? host_drive_name(fn) : fn;
        } else {
            if (!image_exists(fn))
                continue;
            if ((type != HAIKU_MEDIA_CDROM) && (type != HAIKU_MEDIA_CARTRIDGE) && starts_with(fn, "wp://"))
                name = fn.substr(5) + " (write-protected)";
            else
                name = fn;
        }

        char number[16];
        snprintf(number, sizeof(number), "%i ", (slot == 9) ? 0 : (slot + 1));

        BBitmap *icon = nullptr;
        if (type == HAIKU_MEDIA_CARTRIDGE)
            icon = image_icon(type, id);
        else if (type != HAIKU_MEDIA_CDROM)
            icon = haiku_icon_with(path_icon(type, id, fn), starts_with(fn, "wp://") ? "write_protected" : nullptr);

        BMessage *msg = drive_message(MSG_MM_HISTORY, type, id);
        msg->AddInt32("slot", slot);
        add_item(menu, number + name, msg, true, false, icon);
    }
}

void
MediaMenu::Impl::AddEject(BMenu *menu, int type, int id)
{
    const std::string name = current_image(type, id);
    std::string       label("Eject");

    if (!name.empty()) {
        if ((type == HAIKU_MEDIA_CDROM) && starts_with(name, "ioctl://"))
            label += " " + host_drive_name(name);
        else
            label += " " + leaf_name(name);
    }
    BBitmap *icon = haiku_icon_with(path_icon(type, id, name), "eject");
    add_item(menu, label, drive_message(MSG_MM_EJECT, type, id), !name.empty(), false, icon);
}

void
MediaMenu::Impl::Fill(BMenu *menu, int type, int id)
{
    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            {
                const bool has_image = (cassette_fname[0] != '\0');
                const bool saving    = !strcmp(cassette_mode, "save");

                add_item(menu, "New image" B_UTF8_ELLIPSIS, drive_message(MSG_MM_NEW, type, id), true, false,
                         image_icon(type, id, "new"));
                add_separator(menu);
                add_item(menu, "Existing image" B_UTF8_ELLIPSIS, drive_message(MSG_MM_EXISTING, type, id), true, false,
                         image_icon(type, id, "browse"));
                BMessage *wp = drive_message(MSG_MM_EXISTING, type, id);
                wp->AddBool("wp", true);
                add_item(menu, "Existing image (Write-protected)" B_UTF8_ELLIPSIS, wp, true, false,
                         image_icon(type, id, "write_protected", "browse"));
                add_separator(menu);
                AddPlaylist(menu, type, id);
                add_separator(menu);
                AddHistory(menu, type, id);
                add_separator(menu);
                add_item(menu, "Record", new BMessage(MSG_MM_CAS_RECORD), has_image, saving, haiku_icon("record"));
                add_item(menu, "Play", new BMessage(MSG_MM_CAS_PLAY), has_image, !saving, haiku_icon("run"));
                add_item(menu, "Rewind to the beginning", new BMessage(MSG_MM_CAS_REWIND), has_image, false,
                         haiku_icon("rewind"));
                add_item(menu, "Fast forward to the end", new BMessage(MSG_MM_CAS_FFWD), has_image, false,
                         haiku_icon("fast_forward"));
                add_separator(menu);
                AddEject(menu, type, id);
                break;
            }

        case HAIKU_MEDIA_CARTRIDGE:
            add_item(menu, "Image" B_UTF8_ELLIPSIS, drive_message(MSG_MM_EXISTING, type, id), true, false,
                     image_icon(type, id, "browse"));
            add_separator(menu);
            AddPlaylist(menu, type, id);
            add_separator(menu);
            AddHistory(menu, type, id);
            add_separator(menu);
            AddEject(menu, type, id);
            break;

        case HAIKU_MEDIA_FLOPPY:
            {
                fdd_drive_t *drv = &drives[id];

                add_item(menu, "New image" B_UTF8_ELLIPSIS, drive_message(MSG_MM_NEW, type, id), true, false,
                         image_icon(type, id, "new"));
                add_separator(menu);
                add_item(menu, "Existing image" B_UTF8_ELLIPSIS, drive_message(MSG_MM_EXISTING, type, id), true, false,
                         image_icon(type, id, "browse"));
                BMessage *wp = drive_message(MSG_MM_EXISTING, type, id);
                wp->AddBool("wp", true);
                add_item(menu, "Existing image (Write-protected)" B_UTF8_ELLIPSIS, wp, true, false,
                         image_icon(type, id, "write_protected", "browse"));
                add_item(menu, "Mount folder" B_UTF8_ELLIPSIS, drive_message(MSG_MM_FOLDER, type, id), true, false,
                         haiku_icon_with(icons_for(type, id).folder, "browse"));
                add_separator(menu);
                AddPlaylist(menu, type, id);
                add_separator(menu);
                AddHistory(menu, type, id);
                add_separator(menu);
                const char *host = fdd_get_host_device(drv);
                if ((host != nullptr) && (host[0] != '\0')) {
                    BMessage *msg = drive_message(MSG_MM_HOST_FLOPPY, type, id);
                    msg->AddString("path", (std::string("ioctl://") + host).c_str());
                    add_item(menu, "Use Host Floppy Drive", msg, true, false, haiku_icon(icons_for(type, id).host));
                    add_separator(menu);
                }
                /* Qt's Export indicator is the eject icon. */
                add_item(menu, "Export to 86F" B_UTF8_ELLIPSIS, drive_message(MSG_MM_EXPORT, type, id),
                         (drv->image_path[0] != '\0'), false, image_icon(type, id, "eject"));
                add_separator(menu);
                AddSetSteps(menu, type, id);
                AddEject(menu, type, id);
                break;
            }

        case HAIKU_MEDIA_CDROM:
            {
                const drive_icons icons = icons_for(type, id);
                add_item(menu, (cdrom[id].sound_on == 0) ? "Unmute" : "Mute", drive_message(MSG_MM_CD_MUTE, type, id), true,
                         false, haiku_icon((cdrom[id].sound_on == 0) ? icons.unmute : "cdrom_mute"));
                add_separator(menu);
                add_item(menu, "Image" B_UTF8_ELLIPSIS, drive_message(MSG_MM_EXISTING, type, id), true, false,
                         haiku_icon_with(icons.image, "browse"));
                add_item(menu, "Folder" B_UTF8_ELLIPSIS, drive_message(MSG_MM_FOLDER, type, id), true, false,
                         haiku_icon_with(icons.folder, "browse"));
                add_separator(menu);
                AddPlaylist(menu, type, id);
                add_separator(menu);
                AddHistory(menu, type, id);
                add_separator(menu);
                AddSetSteps(menu, type, id);
                AddEject(menu, type, id);
                break;
            }

        case HAIKU_MEDIA_RDISK:
        case HAIKU_MEDIA_MO:
        case HAIKU_MEDIA_TAPE:
        case HAIKU_MEDIA_MD:
            {
                add_item(menu, "New image" B_UTF8_ELLIPSIS, drive_message(MSG_MM_NEW, type, id), true, false,
                         image_icon(type, id, "new"));
                add_separator(menu);
                add_item(menu, "Existing image" B_UTF8_ELLIPSIS, drive_message(MSG_MM_EXISTING, type, id), true, false,
                         image_icon(type, id, "browse"));
                BMessage *wp = drive_message(MSG_MM_EXISTING, type, id);
                wp->AddBool("wp", true);
                add_item(menu, "Existing image (Write-protected)" B_UTF8_ELLIPSIS, wp, true, false,
                         image_icon(type, id, "write_protected", "browse"));
                if ((type == HAIKU_MEDIA_RDISK) || (type == HAIKU_MEDIA_MO))
                    add_item(menu, "Mount folder" B_UTF8_ELLIPSIS, drive_message(MSG_MM_FOLDER, type, id), true, false,
                             haiku_icon_with(icons_for(type, id).folder, "browse"));
                add_separator(menu);
                AddPlaylist(menu, type, id);
                add_separator(menu);
                AddHistory(menu, type, id);
                add_separator(menu);
                AddEject(menu, type, id);
                break;
            }

        default:
            break;
    }

    trim_separator(menu);
}

/* ------------------------------------------------------- file panels */

void
MediaMenu::Impl::PrepareOpen(BFilePanel *panel, const BMessage &msg, const char *title)
{
    panel->SetMessage(const_cast<BMessage *>(&msg));
    panel->SetTarget(BMessenger(window));
    if (panel->Window()->Lock()) {
        panel->Window()->SetTitle(title);
        panel->Window()->Unlock();
    }
    panel->Refresh();
    panel->Show();
}

/* A new panel starts in usr_path when "open_dir_usr_path" is set (Qt's
   getMediaOpenDirectory()); afterwards it stays where it was left. */
static void
start_directory(BFilePanel *panel)
{
    if ((open_dir_usr_path > 0) && (usr_path[0] != '\0'))
        panel->SetPanelDirectory(usr_path);
}

void
MediaMenu::Impl::OpenFile(int type, int id, bool wp)
{
    const char *title = EMU_NAME ": Open image";

    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            title = EMU_NAME ": Cassette image";
            break;
        case HAIKU_MEDIA_CARTRIDGE:
            title = EMU_NAME ": Cartridge image";
            break;
        case HAIKU_MEDIA_FLOPPY:
            title = EMU_NAME ": Floppy image";
            break;
        case HAIKU_MEDIA_CDROM:
            title = EMU_NAME ": CD-ROM image";
            break;
        case HAIKU_MEDIA_RDISK:
            title = EMU_NAME ": Removable disk image";
            break;
        case HAIKU_MEDIA_MO:
            title = EMU_NAME ": MO image";
            break;
        case HAIKU_MEDIA_TAPE:
            title = EMU_NAME ": Tape image";
            break;
        case HAIKU_MEDIA_MD:
            title = EMU_NAME ": MD DATA image";
            break;
        default:
            return;
    }
    open_filter.SetPatterns(image_patterns(type));

    if (open_panel == nullptr) {
        open_panel = new BFilePanel(B_OPEN_PANEL, nullptr, nullptr, B_FILE_NODE, false, nullptr, &open_filter, true);
        start_directory(open_panel);
    }

    BMessage msg(B_REFS_RECEIVED);
    msg.AddInt32(PANEL_TAG, PANEL_OPEN);
    msg.AddInt32("type", type);
    msg.AddInt32("id", id);
    msg.AddBool("wp", wp);
    PrepareOpen(open_panel, msg, title);
}

void
MediaMenu::Impl::OpenFolder(int type, int id)
{
    if (dir_panel == nullptr) {
        dir_panel = new BFilePanel(B_OPEN_PANEL, nullptr, nullptr, B_DIRECTORY_NODE, false, nullptr, nullptr, true);
        start_directory(dir_panel);
    }

    BMessage msg(B_REFS_RECEIVED);
    msg.AddInt32(PANEL_TAG, PANEL_FOLDER);
    msg.AddInt32("type", type);
    msg.AddInt32("id", id);
    PrepareOpen(dir_panel, msg,
                (type == HAIKU_MEDIA_CDROM) ? EMU_NAME ": CD-ROM folder"
                    : (type == HAIKU_MEDIA_FLOPPY) ? EMU_NAME ": Mount folder as a temporary floppy"
                                                   : EMU_NAME ": Mount folder as a temporary removable disk");
}

void
MediaMenu::Impl::OpenPlaylist(int type, int id)
{
    open_filter.SetPatterns({ "m3u", "m3u8" });

    if (open_panel == nullptr) {
        open_panel = new BFilePanel(B_OPEN_PANEL, nullptr, nullptr, B_FILE_NODE, false, nullptr, &open_filter, true);
        start_directory(open_panel);
    }

    BMessage msg(B_REFS_RECEIVED);
    msg.AddInt32(PANEL_TAG, PANEL_PLAYLIST);
    msg.AddInt32("type", type);
    msg.AddInt32("id", id);
    PrepareOpen(open_panel, msg, EMU_NAME ": Playlist");
}

void
MediaMenu::Impl::SaveFile(BMessage &msg, const char *title, const std::vector<std::string> &patterns)
{
    save_filter.SetPatterns(patterns);

    if (save_panel == nullptr) {
        save_panel = new BFilePanel(B_SAVE_PANEL, nullptr, nullptr, B_FILE_NODE, false, nullptr, &save_filter, true);
        start_directory(save_panel);
    }

    save_panel->SetSaveText("");
    PrepareOpen(save_panel, msg, title);
}

void
MediaMenu::Impl::PanelResult(BMessage *message)
{
    const int32 action = message->GetInt32(PANEL_TAG, 0);
    const int32 type   = message->GetInt32("type", -1);
    const int32 id     = message->GetInt32("id", 0);
    const bool  wp     = message->GetBool("wp", false);
    entry_ref   ref;
    BPath       path;

    if (message->what == B_REFS_RECEIVED) {
        if (message->FindRef("refs", &ref) != B_OK)
            return;
        path.SetTo(&ref);
    } else {
        const char *name = nullptr;
        if ((message->FindRef("directory", &ref) != B_OK) || (message->FindString("name", &name) != B_OK))
            return;
        BDirectory dir(&ref);
        path.SetTo(&dir, name);
    }
    if ((path.InitCheck() != B_OK) || (path.Path() == nullptr))
        return;

    std::string fn = path.Path();

    switch (action) {
        case PANEL_OPEN:
            if (drive_present(type, id))
                Mount(type, id, fn, wp);
            break;

        case PANEL_FOLDER:
            if (drive_present(type, id))
                Mount(type, id, fn, false);
            break;

        case PANEL_PLAYLIST:
            if (drive_present(type, id))
                PlaylistLoad(type, id, fn);
            break;

        case PANEL_CASSETTE_NEW:
            if (suffix_of(fn).empty())
                fn += ".cas";
            Mount(HAIKU_MEDIA_CASSETTE, 0, fn, false);
            break;

        case PANEL_MD_NEW:
            if (suffix_of(fn).empty())
                fn += ".img";
            if (md_create_image(fn.c_str()) != 0)
                show_alert("Unable to create image", fn.c_str(), B_STOP_ALERT);
            else
                Mount(HAIKU_MEDIA_MD, id, fn, false);
            break;

        case PANEL_EXPORT_86F:
            if (suffix_of(fn).empty())
                fn += ".86f";
            FloppyExportTo86f(id, fn);
            break;

        default:
            break;
    }
}

/* ---------------------------------------------------------- actions */

void
MediaMenu::Impl::NewImage(int type, int id)
{
    std::string fn;
    int         medium = 0;

    switch (type) {
        case HAIKU_MEDIA_CASSETTE:
            {
                BMessage msg(B_SAVE_REQUESTED);
                msg.AddInt32(PANEL_TAG, PANEL_CASSETTE_NEW);
                SaveFile(msg, EMU_NAME ": Create" B_UTF8_ELLIPSIS, {});
                break;
            }

        case HAIKU_MEDIA_FLOPPY:
            if (haiku_new_floppy_dialog(window, NewImageMedia::Floppy, -1, &fn, &medium))
                Mount(type, id, fn, false);
            break;

        case HAIKU_MEDIA_RDISK:
            if (haiku_new_floppy_dialog(window, NewImageMedia::RDisk, rdisk_drives[id].type, &fn, &medium)) {
                rdisk_drives[id].medium_type = medium;
                Mount(type, id, fn, false);
            }
            break;

        case HAIKU_MEDIA_MO:
            if (haiku_new_floppy_dialog(window, NewImageMedia::Mo, mo_drives[id].type, &fn, &medium)) {
                mo_drives[id].medium_type = medium;
                Mount(type, id, fn, false);
            }
            break;

        case HAIKU_MEDIA_TAPE:
            if (haiku_new_floppy_dialog(window, NewImageMedia::Tape, tape_drives[id].type, &fn, &medium)) {
                tape_drives[id].medium_type = medium;
                Mount(type, id, fn, false);
            }
            break;

        case HAIKU_MEDIA_MD:
            {
                BMessage msg(B_SAVE_REQUESTED);
                msg.AddInt32(PANEL_TAG, PANEL_MD_NEW);
                msg.AddInt32("id", id);
                SaveFile(msg, EMU_NAME ": Create" B_UTF8_ELLIPSIS, {});
                break;
            }

        default:
            break;
    }
}

/* The core reports the change (MSG_MM_CHANGED). */
void
MediaMenu::Impl::Mount(int type, int id, const std::string &fn, bool wp)
{
    media_status_t       status;
    const media_result_t result = media_mount(static_cast<media_kind_t>(type), id, fn.c_str(), wp ? 1 : 0, &status);

    if ((result == MEDIA_ERR_LOAD) && (type == HAIKU_MEDIA_MD))
        show_alert("Unable to open image", fn.c_str(), B_STOP_ALERT);
    else
        ReportMount(type, result, status);
}

/* Reports a failed folder mount, or the files a folder mount left out. */
void
MediaMenu::Impl::ReportMount(int type, int result, const media_status_t &status)
{
    const char *full = (type == HAIKU_MEDIA_FLOPPY) ? "The contents exceed the capacity of the configured floppy drive."
                                                    : folder_error(FAT_IMAGE_FULL);

    if (result == MEDIA_ERR_FOLDER)
        show_alert("Unable to mount folder or archive",
                   (status.fat_result == FAT_IMAGE_FULL) ? full : folder_error(status.fat_result), B_STOP_ALERT);
    else if ((result == MEDIA_OK) && status.left_out) {
        std::string reasons;
        if (status.left_out & FAT_IMAGE_LEFT_OUT_SPACE)
            reasons = full;
        if (status.left_out & FAT_IMAGE_LEFT_OUT_ROOT)
            reasons += (reasons.empty() ? "" : "\n\n") + std::string(folder_error(FAT_IMAGE_ROOT_FULL));
        if (status.left_out & FAT_IMAGE_LEFT_OUT_READ)
            reasons += (reasons.empty() ? "" : "\n\n") + std::string("Unable to read file");
        show_alert("Warning", reasons.c_str(), B_WARNING_ALERT);
    }
}

/* The *MenuSelect() / *Reload(index, slot) of Qt. */
void
MediaMenu::Impl::HistorySelect(int type, int id, int slot)
{
    Mount(type, id, ImageForSlot(type, id, slot), (type == HAIKU_MEDIA_RDISK) && rdisk_drives[id].read_only);
}

void
MediaMenu::Impl::Eject(int type, int id)
{
    media_eject(static_cast<media_kind_t>(type), id);
}

/* -------------------------------------------------- after each change */

void
MediaMenu::Impl::Snapshot()
{
    for (int type = 0; type < MEDIA_TYPES; type++) {
        for (int id = 0; id < max_devices(type); id++)
            last_image[type][id] = current_image(type, id);
    }
}

/* The history records the image a drive had before each change, wherever
   the change came from. */
void
MediaMenu::Impl::RecordHistory(int type, int id)
{
    const std::string current = current_image(type, id);

    if (current != last_image[type][id]) {
        AddToHistory(type, id, last_image[type][id], current);
        last_image[type][id] = current;
    }
}

/* MediaMenu::mediaChanged() */
void
MediaMenu::Impl::Changed()
{
    for (int type = 0; type < MEDIA_TYPES; type++) {
        const media_changes_t changes = media_take_changed(static_cast<media_kind_t>(type));

        for (int id = 0; id < max_devices(type); id++) {
            if (!media_was_changed(&changes, id))
                continue;
            const bool other = current_image(type, id) != last_image[type][id];
            RecordHistory(type, id);
            PlaylistFollow(type, id, other);
        }
    }
}

/* MediaMenu::refresh(): a settings change replaces the drives' images
   without being a media change, so the history starts over from what is in
   the drives now. */
void
MediaMenu::Impl::Refresh()
{
    Changed();
    /* Another image: another set. An emptied drive keeps its own. */
    for (int type = 0; type < MEDIA_TYPES; type++) {
        for (int id = 0; id < max_devices(type); id++) {
            const std::string current = current_image(type, id);

            if (!current.empty() && (current != last_image[type][id]))
                media_reset_series(static_cast<media_kind_t>(type), id);
        }
    }
    Snapshot();
    for (int type = 0; type < MEDIA_TYPES; type++) {
        for (int id = 0; id < max_devices(type); id++)
            PlaylistFollow(type, id, false);
    }
}

/* --------------------------------------------------------- playlists */

/* The drive that a kind of media's shortcuts are for: the first with a
   playlist loaded, or -1. */
int
MediaMenu::Impl::PlaylistKeyDrive(int type) const
{
    for (int id = 0; id < max_devices(type); id++) {
        if (!playlists[type][id].items.empty() && drive_present(type, id))
            return id;
    }
    return -1;
}

void
MediaMenu::Impl::AddPlaylist(BMenu *menu, int type, int id)
{
    const MediaPlaylist &pl     = playlists[type][id];
    const std::string    path   = media_playlists[type][id].path;
    const int            count  = static_cast<int>(pl.items.size());
    const bool           keyed  = PlaylistKeyDrive(type) == id;

    const drive_icons icons = icons_for(type, id);
    const char       *icon  = (icons.playlist != nullptr) ? icons.playlist : icons.image;

    add_item(menu, "New playlist" B_UTF8_ELLIPSIS, drive_message(MSG_MM_PL_NEW, type, id), true, false,
             haiku_icon_with(icon, "new"));
    add_item(menu, "Existing playlist" B_UTF8_ELLIPSIS, drive_message(MSG_MM_PL_OPEN, type, id), true, false,
             haiku_icon_with(icon, "browse"));
    if (path.empty())
        return;

    add_separator(menu);
    add_item(menu,
             "Playlist: " + leaf_name(path)
                 + ((count == 0) ? std::string(" (not available)")
                                 : " (" + std::to_string(pl.pos + 1) + " of " + std::to_string(count) + ")"),
             nullptr, false);
    for (int by : { -1, 1 }) {
        const int   to      = pl.pos + by;
        const bool  enabled = (to >= 0) && (to < count);
        std::string label   = (by < 0) ? "Previous image" : "Next image";
        if (enabled)
            label += ": " + leaf_name(pl.items[to]);
        const int key = FindAccelerator(playlist_keys[type][(by < 0) ? 0 : 1]);
        if (keyed && (key >= 0) && (acc_keys[key].seq[0] != '\0'))
            label += std::string("  (") + acc_keys[key].seq + ")";
        BMessage *msg = drive_message(MSG_MM_PL_STEP, type, id);
        msg->AddInt32("by", by);
        add_item(menu, label, msg, enabled, false, haiku_icon((by < 0) ? "rewind" : "fast_forward"));
    }
    add_item(menu, "Close playlist", drive_message(MSG_MM_PL_CLOSE, type, id));
}

/* The next and previous image of a multi-disk set, found from the numbers in
   the file names (addStepActions() of Qt). A playlist has its own. */
void
MediaMenu::Impl::AddSetSteps(BMenu *menu, int type, int id)
{
    const char *what = (type == HAIKU_MEDIA_CDROM) ? "disc" : "disk";

    if (media_playlists[type][id].path[0] != '\0')
        return;
    media_refresh_series(static_cast<media_kind_t>(type), id);
    for (int by : { 1, -1 }) {
        char        path[MAX_IMAGE_PATH_LEN];
        const bool  found = media_get_adjacent(static_cast<media_kind_t>(type), id, by, path, sizeof(path));
        std::string label = std::string((by > 0) ? "Next " : "Previous ") + what;
        if (found)
            label += " (" + leaf_name(path) + ")";
        BMessage *msg = drive_message(MSG_MM_SET_STEP, type, id);
        msg->AddInt32("by", by);
        add_item(menu, label, msg, found, false, image_icon(type, id, "browse"));
    }
    add_separator(menu);
}

void
MediaMenu::Impl::SetStep(int type, int id, int by)
{
    media_status_t       status = { FAT_IMAGE_OK, 0 };
    const media_result_t result = media_step(static_cast<media_kind_t>(type), id, by, &status);

    if (result != MEDIA_ERR_NO_ADJACENT)
        ReportMount(type, result, status);
}

/* Loads the playlists the configuration names. One that can't be used any
   more stays named in the menu, without its images, rather than holding up
   the start with a message. */
void
MediaMenu::Impl::PlaylistRestore()
{
    for (int type = 0; type < MEDIA_TYPES; type++) {
        for (int id = 0; id < max_devices(type); id++) {
            const media_playlist_t &saved = media_playlists[type][id];
            MediaPlaylist          &pl    = playlists[type][id];

            if (saved.path[0] == '\0')
                continue;
            const std::string error = pl.Load(saved.path, playlist_kind(type).name);
            if (error.empty())
                pl.pos = std::clamp(saved.pos, 0, static_cast<int>(pl.items.size()) - 1);
            else
                pclog("Playlist %s not loaded: %s\n", saved.path, error.c_str());
        }
    }
}

/* Where the playlist windows start (getMediaOpenDirectory()). */
static std::string
playlist_directory()
{
    return (open_dir_usr_path > 0) ? usr_path : "";
}

void
MediaMenu::Impl::PlaylistNew(int type, int id)
{
    const std::string file = haiku_playlist_new(window, playlist_kind(type), playlist_directory());

    if (file.empty())
        return;
    PlaylistSaved(file);
    PlaylistLoad(type, id, file);
}

/* Every kind of media, whether or not the machine has such a drive: a
   playlist can be for another machine. */
void
MediaMenu::Impl::PlaylistManage()
{
    std::vector<PlaylistKind> kinds;

    for (int type : { HAIKU_MEDIA_FLOPPY, HAIKU_MEDIA_CDROM, HAIKU_MEDIA_RDISK, HAIKU_MEDIA_MO, HAIKU_MEDIA_TAPE,
                      HAIKU_MEDIA_MD, HAIKU_MEDIA_CASSETTE, HAIKU_MEDIA_CARTRIDGE })
        kinds.push_back(playlist_kind(type));
    for (const std::string &file : haiku_playlist_manager(window, kinds, playlist_directory()))
        PlaylistSaved(file);
}

/* A playlist file was written: the drives that have it loaded go on with
   its new list, at the image they were at. Nothing is mounted. It is closed
   where it can't be used any more, or the image in the drive is no longer
   in it. */
void
MediaMenu::Impl::PlaylistSaved(const std::string &filename)
{
    for (int type = 0; type < MEDIA_TYPES; type++) {
        for (int id = 0; id < max_devices(type); id++) {
            const std::string path = media_playlists[type][id].path;
            if (path.empty() || !haiku_same_file(path, filename))
                continue;

            MediaPlaylist    &pl  = playlists[type][id];
            const std::string old = pl.items.empty() ? std::string() : pl.items[pl.pos];
            int               pos = media_playlists[type][id].pos;
            if (!pl.Load(path, playlist_kind(type).name).empty()) {
                PlaylistClose(type, id);
                continue;
            }
            const int count = static_cast<int>(pl.items.size());
            if (!old.empty() && ((pos < 0) || (pos >= count) || (pl.items[pos] != old))) {
                const auto found = std::find(pl.items.begin(), pl.items.end(), old);
                if (found != pl.items.end())
                    pos = static_cast<int>(found - pl.items.begin());
            }
            pl.pos                        = std::clamp(pos, 0, count - 1);
            media_playlists[type][id].pos = pl.pos;
            config_save();
            PlaylistFollow(type, id, false);
        }
    }
}

/* Loads a playlist and mounts its first image. One that can't be used
   changes nothing. */
void
MediaMenu::Impl::PlaylistLoad(int type, int id, const std::string &filename)
{
    MediaPlaylist pl;
    std::string   error = pl.Load(filename, playlist_kind(type).name);

    if (error.empty() && (pl.path.size() >= MAX_IMAGE_PATH_LEN))
        error = "The path is too long.";
    if (!error.empty()) {
        haiku_message("Unable to load the playlist", filename + "\n\n" + error, B_STOP_ALERT);
        return;
    }

    playlists[type][id] = pl;
    snprintf(media_playlists[type][id].path, MAX_IMAGE_PATH_LEN, "%s", pl.path.c_str());
    PlaylistMount(type, id, 0);
}

void
MediaMenu::Impl::PlaylistStep(int type, int id, int by)
{
    const int pos = playlists[type][id].pos + by;

    if ((pos >= 0) && (pos < static_cast<int>(playlists[type][id].items.size())))
        PlaylistMount(type, id, pos);
}

/* Puts an image of the playlist in the drive. The position moves even if
   the image can't be mounted, so that the images past it stay within reach. */
void
MediaMenu::Impl::PlaylistMount(int type, int id, int pos)
{
    const std::string path   = playlists[type][id].items[pos];
    media_status_t    status = { FAT_IMAGE_OK, 0 };
    media_result_t    result = MEDIA_ERR_LOAD;
    struct stat       st;
    const bool        exists = stat(path.c_str(), &st) == 0;

    playlists[type][id].pos       = pos;
    media_playlists[type][id].pos = pos;
    if (exists)
        result = media_mount(static_cast<media_kind_t>(type), id, path.c_str(), 0, &status);
    config_save();

    if (!exists)
        haiku_message("Unable to mount the image", "The image was not found:\n\n" + path, B_STOP_ALERT);
    else if ((result != MEDIA_OK) && (result != MEDIA_ERR_FOLDER))
        haiku_message("Unable to mount the image", path, B_STOP_ALERT);
    else {
        if (result == MEDIA_OK)
            haiku_toast(drive_name(type, id) + ": image " + std::to_string(pos + 1) + " of "
                            + std::to_string(playlists[type][id].items.size()),
                        leaf_name(path));
        ReportMount(type, result, status);
    }
}

void
MediaMenu::Impl::PlaylistClose(int type, int id)
{
    playlists[type][id]               = MediaPlaylist();
    media_playlists[type][id].path[0] = '\0';
    media_playlists[type][id].pos     = 0;
    config_save();
}

/* Keeps a drive's playlist in step with what is in the drive, wherever that
   came from (the menus, a drop, automation, the guest, the settings). One
   of the playlist's images: the playlist goes on from there. Any other
   medium: the playlist is closed. An empty drive, after an eject or an image
   that would not load, keeps it. `changed` is whether the medium is another
   one than before: a playlist whose images could not be read can't be
   compared, and is closed only then. */
void
MediaMenu::Impl::PlaylistFollow(int type, int id, bool changed)
{
    MediaPlaylist &pl   = playlists[type][id];
    std::string    path = current_image(type, id);

    if ((media_playlists[type][id].path[0] == '\0') || path.empty())
        return;
    if (pl.items.empty() || !haiku_same_file(media_playlists[type][id].path, pl.path)) {
        /* Mounted as an image (media_mount()), or not usable when it was last tried. */
        const std::string error = pl.Load(media_playlists[type][id].path, playlist_kind(type).name);
        if (!error.empty()) {
            pl = MediaPlaylist();
            if (changed) {
                pclog("Playlist %s not loaded: %s\n", media_playlists[type][id].path, error.c_str());
                PlaylistClose(type, id);
            }
            return;
        }
        if ((media_playlists[type][id].pos < 0) || (media_playlists[type][id].pos >= static_cast<int>(pl.items.size())))
            media_playlists[type][id].pos = 0;
        pl.pos = media_playlists[type][id].pos;
        config_save();
    }

    if (starts_with(path, "wp://"))
        path.erase(0, 5);

    /* First where the playlist is: an image may be in it twice. */
    if (haiku_same_file(pl.items[pl.pos], path))
        return;
    for (int pos = 0; pos < static_cast<int>(pl.items.size()); pos++) {
        if (haiku_same_file(pl.items[pos], path)) {
            pl.pos                        = pos;
            media_playlists[type][id].pos = pos;
            config_save();
            return;
        }
    }
    PlaylistClose(type, id);
}

/* ------------------------------------------------ floppies, CD-ROMs */

void
MediaMenu::Impl::FloppyExportTo86f(int i, const std::string &filename)
{
    std::vector<char> name(filename.begin(), filename.end());
    name.push_back('\0');

    runctl_sync_pause();
    const int ok = d86f_export(&drives[i], name.data());
    runctl_sync_resume();

    if (ok == 0)
        show_alert("Unable to write file", "Make sure the file is being saved to a writable directory", B_STOP_ALERT);
}

void
MediaMenu::Impl::CdromMute(int i)
{
    cdrom[i].sound_on ^= 1;
    config_save();
    sound_cd_thread_reset();
}

/* ------------------------------------------------- changes in the core */

static BMessenger        media_target;
static std::atomic<bool> media_target_ok(false);

/* A drive changed (media.h; haiku_ui.cpp's ui_notify(UI_NOTIFY_MEDIA) calls
   this on any thread): the main window gets a message and passes it to
   HandleMessage(). */
void
haiku_media_changed()
{
    if (media_target_ok.load()) {
        BMessage msg(MSG_MM_CHANGED);
        media_target.SendMessage(&msg, (BHandler *) nullptr, 0);
    }
}

/* --------------------------------------------------------- MediaMenu */

MediaMenu::MediaMenu(BWindow *window)
    : impl(new Impl(window))
{
    media_target = BMessenger(window);
    media_target_ok.store(true);
}

MediaMenu::~MediaMenu()
{
    media_target_ok.store(false);
    delete impl;
}

/* MediaMenu::refresh() */
void
MediaMenu::Rebuild(BMenu *media_menu)
{
    while (BMenuItem *item = media_menu->RemoveItem((int32) 0))
        delete item;

    static const haiku_media_type order[] = {
        HAIKU_MEDIA_CASSETTE, HAIKU_MEDIA_CARTRIDGE, HAIKU_MEDIA_FLOPPY, HAIKU_MEDIA_CDROM,
        HAIKU_MEDIA_RDISK,    HAIKU_MEDIA_MO,        HAIKU_MEDIA_TAPE,
        HAIKU_MEDIA_MD,
    };

    for (haiku_media_type type : order) {
        for (int i = 0; i < max_devices(type); i++) {
            if (!drive_present(type, i))
                continue;
            BMenu *sub = new BMenu(impl->Title(type, i).c_str());
            impl->Fill(sub, type, i);
            media_menu->AddItem(sub);
        }
    }

    add_separator(media_menu);

    /* One submenu per network card, with its "Connected" switch. */
    for (int i = 0; i < NET_CARD_MAX; i++) {
        if (!network_dev_available(i))
            continue;

        const int         dev_num = net_cards_conf[i].device_num;
        const std::string dev_name
            = settings_device_name(network_card_getdevice(dev_num), network_card_get_internal_name(dev_num), 1);
        char title[512];
        snprintf(title, sizeof(title), "NIC %i (%s) %s", i + 1, net_type_name(net_cards_conf[i].net_type),
                 dev_name.c_str());

        BMenu    *sub = new BMenu(title);
        BMessage *msg = new BMessage(MSG_MM_NIC);
        msg->AddInt32("id", i);
        add_item(sub, "Connected", msg, true, network_is_connected(i) != 0);
        media_menu->AddItem(sub);
    }

    add_separator(media_menu);
    add_item(media_menu, "Clear image history", new BMessage(MSG_MM_CLEAR_HISTORY));

    set_targets(media_menu, BMessenger(impl->window));
}

void
MediaMenu::PopUp(haiku_media_type type, int id, BPoint screen_where)
{
    if (!drive_present(type, id))
        return;

    BPopUpMenu *menu = new BPopUpMenu("media", false, false);
    impl->Fill(menu, type, id);
    set_targets(menu, BMessenger(impl->window));
    menu->SetAsyncAutoDestruct(true);
    menu->Go(screen_where, true, true, true);
}

void
MediaMenu::PopUpNic(int id, BPoint screen_where)
{
    if ((id < 0) || (id >= NET_CARD_MAX) || !network_dev_available(id))
        return;

    BPopUpMenu *menu = new BPopUpMenu("nic", false, false);
    BMessage   *msg  = new BMessage(MSG_MM_NIC);
    msg->AddInt32("id", id);
    add_item(menu, "Connected", msg, true, network_is_connected(id) != 0);
    set_targets(menu, BMessenger(impl->window));
    menu->SetAsyncAutoDestruct(true);
    menu->Go(screen_where, true, true, true);
}

bool
MediaMenu::Mount(haiku_media_type type, int id, const char *path)
{
    if ((path == nullptr) || (path[0] == '\0') || !drive_present(type, id))
        return false;

    impl->Mount(type, id, path, false);
    return true;
}

void
MediaMenu::Refresh()
{
    impl->Refresh();
}

void
MediaMenu::ManagePlaylists()
{
    impl->PlaylistManage();
}

/* A playlist's key: used only while a drive of its kind has a playlist
   loaded, or it is the guest's. At the ends of the playlist it says so. */
bool
MediaMenu::PlaylistKey(const std::function<bool(const char *)> &matches, bool repeat)
{
    for (int type = 0; type < MEDIA_TYPES; type++) {
        for (int next = 0; next < 2; next++) {
            const int id = impl->PlaylistKeyDrive(type);
            if ((id < 0) || !matches(playlist_keys[type][next]))
                continue;
            if (repeat) /* Held down, it would run through the whole playlist. */
                return true;

            const MediaPlaylist &pl = impl->playlists[type][id];
            const int            to = pl.pos + (next ? 1 : -1);
            if ((to >= 0) && (to < static_cast<int>(pl.items.size()))) {
                BMessage *msg = drive_message(MSG_MM_PL_STEP, type, id);
                msg->AddInt32("by", next ? 1 : -1);
                impl->window->PostMessage(msg);
                delete msg;
            } else
                haiku_toast(drive_name(type, id), next ? "This is the last image of the playlist."
                                                       : "This is the first image of the playlist.");
            return true;
        }
    }
    return false;
}

bool
MediaMenu::DrivePresent(haiku_media_type type, int id)
{
    return drive_present(type, id);
}

bool
MediaMenu::HandleMessage(BMessage *message)
{
    const int32 type = message->GetInt32("type", -1);
    const int32 id   = message->GetInt32("id", 0);

    switch (message->what) {
        case B_REFS_RECEIVED:
        case B_SAVE_REQUESTED:
            if (!message->HasInt32(PANEL_TAG))
                return false;
            impl->PanelResult(message);
            return true;

        case MSG_MM_NEW:
            if (drive_present(type, id))
                impl->NewImage(type, id);
            return true;

        case MSG_MM_EXISTING:
            if (drive_present(type, id))
                impl->OpenFile(type, id, message->GetBool("wp", false));
            return true;

        case MSG_MM_FOLDER:
            if (drive_present(type, id))
                impl->OpenFolder(type, id);
            return true;

        case MSG_MM_HISTORY:
            if (drive_present(type, id))
                impl->HistorySelect(type, id, message->GetInt32("slot", -1));
            return true;

        case MSG_MM_HOST_FLOPPY:
            if (drive_present(HAIKU_MEDIA_FLOPPY, id))
                impl->Mount(HAIKU_MEDIA_FLOPPY, id, message->GetString("path", ""), false);
            return true;

        case MSG_MM_EXPORT:
            if (drive_present(HAIKU_MEDIA_FLOPPY, id)) {
                BMessage msg(B_SAVE_REQUESTED);
                msg.AddInt32(PANEL_TAG, PANEL_EXPORT_86F);
                msg.AddInt32("id", id);
                impl->SaveFile(msg, EMU_NAME ": Export to 86F", { "86f" });
            }
            return true;

        case MSG_MM_EJECT:
            if (drive_present(type, id))
                impl->Eject(type, id);
            return true;

        case MSG_MM_CAS_RECORD:
            if (cassette != nullptr)
                pc_cas_set_mode(cassette, 1);
            return true;
        case MSG_MM_CAS_PLAY:
            if (cassette != nullptr)
                pc_cas_set_mode(cassette, 0);
            return true;
        case MSG_MM_CAS_REWIND:
            if (cassette != nullptr)
                pc_cas_rewind(cassette);
            return true;
        case MSG_MM_CAS_FFWD:
            if (cassette != nullptr)
                pc_cas_append(cassette);
            return true;

        case MSG_MM_CD_MUTE:
            if (drive_present(HAIKU_MEDIA_CDROM, id))
                impl->CdromMute(id);
            return true;

        case MSG_MM_NIC:
            if ((id >= 0) && (id < NET_CARD_MAX)) {
                const bool connect = !network_is_connected(id);
                network_connect(id, connect ? 1 : 0);
                ui_sb_update_icon_state(SB_NETWORK | id, connect ? 0 : 1);
                config_save();
            }
            return true;

        case MSG_MM_CLEAR_HISTORY:
            impl->ClearHistory();
            return true;

        case MSG_MM_CHANGED:
            impl->Changed();
            return true;

        case MSG_MM_PL_NEW:
            if (drive_present(type, id))
                impl->PlaylistNew(type, id);
            return true;

        case MSG_MM_PL_OPEN:
            if (drive_present(type, id))
                impl->OpenPlaylist(type, id);
            return true;

        case MSG_MM_PL_STEP:
            if (drive_present(type, id))
                impl->PlaylistStep(type, id, message->GetInt32("by", 0));
            return true;

        case MSG_MM_SET_STEP:
            if (drive_present(type, id))
                impl->SetStep(type, id, message->GetInt32("by", 0));
            return true;

        case MSG_MM_PL_CLOSE:
            if (drive_present(type, id))
                impl->PlaylistClose(type, id);
            return true;

        default:
            return false;
    }
}
