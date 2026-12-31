/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Media menu UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *          Teemu Korhonen
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2021-2022 Teemu Korhonen
 */
#include "qt_preferences.hpp"
#include "qt_machinestatus.hpp"

#include <QMenu>
#include <QFile>
#include <QFileDialog>
#include <QMessageBox>
#include <QStringBuilder>
#include <QApplication>
#include <QStyle>
#include <QDirIterator>
#include <QTextStream>
#include <QFileInfo>

extern "C" {
#ifdef Q_OS_WINDOWS
#    define BITMAP WINDOWS_BITMAP
#    include <windows.h>
#    include <windowsx.h>
#    undef BITMAP
#endif
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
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
#include <beige/scsi_device.h>
#include <beige/rdisk.h>
#include <beige/mo.h>
#include <beige/scsi_tape.h>
#include <beige/md.h>
#include <beige/sound.h>
#include <beige/ui.h>
#include <beige/runctl.h>
#include <beige/thread.h>
#include <beige/network.h>
#include <beige/plat_floppy_ioctl.h>
#include <beige/fat_image.h>
#include <beige/mem.h>
#include <beige/usb.h>
#include <beige/pcmcia.h>
#include <beige/plat_cdrom_ioctl.h>
#include <beige/media.h>
#include <beige/hdd.h>
#include <beige/qcow2.h>
#include <beige/media_series.h>
};

#include "qt_newfloppydialog.hpp"
#include "qt_util.hpp"
#include "qt_deviceconfig.hpp"
#include "qt_mediahistorymanager.hpp"
#include "qt_mediaplaylist.hpp"
#include "qt_mediamenu.hpp"
#include "qt_iconindicators.hpp"
#include "qt_mainwindow.hpp"

extern MainWindow *main_window;

std::shared_ptr<MediaMenu> MediaMenu::ptr;

static QSize pixmap_size(16, 16);

/* The icon of a drive or device on its submenu, grayed when the drive is
   empty or the device disconnected, as on the status bar. */
static QIcon
submenuIcon(const QString &name, bool empty)
{
    return getIconWithIndicator(getMediaIcon(name, MediaIcon::Drive), pixmap_size, empty ? QIcon::Disabled : QIcon::Normal, None);
}

/* A separator shows only when the group before it has a visible entry. Qt
   would hide the others by itself, but not on macOS, where that is off. */
static void
updateSeparators(const QMenu *menu)
{
    bool shown = false;
    for (auto *action : menu->actions()) {
        if (action->isSeparator()) {
            action->setVisible(shown);
            shown = false;
        } else
            shown = shown || action->isVisible();
    }
}

/* Archives that media can be mounted from, as libarchive reads them. */
static const QStringList archive_extensions = {
    "7z", "cab", "cpio", "lha", "lzh", "rar", "tar", "taz", "tb2", "tbz", "tbz2", "tgz", "tlz", "txz", "tz2", "tzst", "xar", "zip",
    "tar.bz2", "tar.gz", "tar.lz", "tar.lzma", "tar.xz", "tar.z", "tar.zst"
};

#ifdef Q_OS_MACOS
/* The path of a host drive is an identifier, so show the name from it. */
static QString
hostDriveName(const QString &path)
{
    char name[256];

    ioctl_get_drive_name(path.toUtf8().constData(), name, sizeof(name));
    return QString::fromUtf8(name);
}
#endif

/* Explains why a folder or an archive could not be mounted. */
static QString
folderMountError(int result)
{
    switch (result) {
        case FAT_IMAGE_UNSUPPORTED:
            return MediaMenu::tr("The selected drive does not support folder mounting.");
        case FAT_IMAGE_FULL:
            return MediaMenu::tr("The contents don't fit on any medium the drive takes, or a file is 4 GB or larger.");
        case FAT_IMAGE_ROOT_FULL:
            return MediaMenu::tr("There are too many files in the top folder for the root directory of the medium.");
        case FAT_IMAGE_WRITE_ERROR:
            return MediaMenu::tr("The temporary image could not be written.");
        case FAT_IMAGE_NO_MEMORY:
            return MediaMenu::tr("There is not enough memory to build the image.");
        default:
            return MediaMenu::tr("The folder or archive could not be read.");
    }
}

/* Explains why files were left out of a folder or an archive that was mounted anyway. */
static QString
folderLeftOutWarning(int left_out, const QString &space)
{
    QStringList reasons;
    if (left_out & FAT_IMAGE_LEFT_OUT_SPACE)
        reasons << space;
    if (left_out & FAT_IMAGE_LEFT_OUT_ROOT)
        reasons << folderMountError(FAT_IMAGE_ROOT_FULL);
    if (left_out & FAT_IMAGE_LEFT_OUT_READ)
        reasons << MediaMenu::tr("Unable to read file");
    return reasons.join("\n\n");
}

/* The file dialogs' filter for the images a kind of drive takes. */
static QString
imageFilter(media_kind_t kind)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return MediaMenu::tr("Cassette images") % util::DlgFilter({ "pcm", "raw", "wav", "cas" }) % MediaMenu::tr("All files") % util::DlgFilter({ "*" }, true);
        case MEDIA_CARTRIDGE:
            return MediaMenu::tr("Cartridge images") % util::DlgFilter(machine_is_teradrive(machine) ? QStringList({ "md", "gen", "bin", "smd" }) : (machine_is_mindset(machine) ? QStringList({ "bin", "rom" }) : QStringList({ "a", "b", "jrc" }))) % MediaMenu::tr("All files") % util::DlgFilter({ "*" }, true);
        case MEDIA_FLOPPY:
            return MediaMenu::tr("All images") %
                util::DlgFilter(QStringList({ "0??","1??","??0","86f","bin","cq?","d??","flp","hdm","im?","json","pfi","pri","psi","raw","scp","td0","*fd?","mfm","xdf" }) + archive_extensions) %
                MediaMenu::tr("Advanced sector images") %
                util::DlgFilter({ "imd","json","psi","td0" }) %
                MediaMenu::tr("Basic sector images") %
                util::DlgFilter({ "0??","1??","??0","bin","cq?","d??","flp","hdm","im?","xdf","*fd?" }) %
                MediaMenu::tr("Flux images") %
                util::DlgFilter({ "fdi","pfi","raw","scp" }) %
                MediaMenu::tr("Surface images") %
                util::DlgFilter({ "86f","mfm","pri" }) %
                MediaMenu::tr("Archives") %
                util::DlgFilter(archive_extensions) %
                MediaMenu::tr("All files") %
                util::DlgFilter({ "*" }, true);
        case MEDIA_CDROM:
            return MediaMenu::tr("CD-ROM images") % util::DlgFilter(QStringList({ "iso", "cue", "toc", "ccd", "mds", "mdx", "b5t", "b6t", "nrg", "aaruf", "aaruformat", "aif", "chd" })) % MediaMenu::tr("DVD-RAM images") % util::DlgFilter({ "dvdram", "vhd", "qcow2" }) % MediaMenu::tr("Archives") % util::DlgFilter(archive_extensions) % MediaMenu::tr("All files") % util::DlgFilter({ "*" }, true);
        case MEDIA_RDISK:
            return MediaMenu::tr("All images") % util::DlgFilter(QStringList({ "im?", "rdi", "sdi", "zdi" }) + archive_extensions) %
                MediaMenu::tr("Removable disk images") % util::DlgFilter({ "im?", "rdi", "sdi", "zdi" }) %
                MediaMenu::tr("Archives") % util::DlgFilter(archive_extensions) %
                MediaMenu::tr("All files") % util::DlgFilter({ "*" }, true);
        case MEDIA_MO:
            return MediaMenu::tr("MO images") % util::DlgFilter({ "im?", "mdi" }) % MediaMenu::tr("Archives") % util::DlgFilter(archive_extensions) %
                MediaMenu::tr("All files") % util::DlgFilter({ "*" }, true);
        case MEDIA_TAPE:
            return MediaMenu::tr("Tape images") % util::DlgFilter({ "tap" }) % MediaMenu::tr("All files") % util::DlgFilter({ "*" }, true);
        case MEDIA_MD:
            return MediaMenu::tr("MD DATA images") % util::DlgFilter({ "img" }) % MediaMenu::tr("All files") % util::DlgFilter({ "*" }, true);
        default:
            return MediaMenu::tr("All files") % util::DlgFilter({ "*" }, true);
    }
}

/* The names of the icons for each drive, see getMediaIcon(). */
static QString
floppyIconName(fdd_drive_t *drv)
{
    return fdd_is_525(drv) ? QStringLiteral("floppy_525") : QStringLiteral("floppy_35");
}

static QString
opticalIconName(int type)
{
    return cdrom_is_dvd(type) ? QStringLiteral("dvdrom") : QStringLiteral("cdrom");
}

static QString
rdiskIconName(int type)
{
    switch (type) {
        case RDISK_TYPE_ZIP_100:
        case RDISK_TYPE_ZIP_100_PLUS:
        case RDISK_TYPE_ZIP_250:
        case RDISK_TYPE_ZIP_750:
            return QStringLiteral("zip");
        case RDISK_TYPE_JAZ_1GB:
        case RDISK_TYPE_JAZ_2GB:
            return QStringLiteral("jaz");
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
            return QStringLiteral("syquest");
        default:
            return QStringLiteral("rdisk");
    }
}

MediaMenu::MediaMenu(QWidget *parent)
    : QObject(parent)
{
    parentWidget = parent;
    snapshotPaths();
    restorePlaylists();
}

/* Reports a failed folder mount, or the files a folder mount left out. capacity words FAT_IMAGE_FULL. */
void
MediaMenu::reportMount(media_result_t result, const media_status_t &status, const QString &capacity)
{
    if (result == MEDIA_ERR_FOLDER)
        QMessageBox::critical(parentWidget, tr("Unable to mount folder or archive"),
                              (status.fat_result == FAT_IMAGE_FULL) ? capacity : folderMountError(status.fat_result));
    else if ((result == MEDIA_OK) && status.left_out)
        QMessageBox::warning(parentWidget, tr("Warning"), folderLeftOutWarning(status.left_out, capacity));
}

static ui::MediaType
historyType(media_kind_t kind)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return ui::MediaType::Cassette;
        case MEDIA_CARTRIDGE:
            return ui::MediaType::Cartridge;
        case MEDIA_FLOPPY:
        default:
            return ui::MediaType::Floppy;
        case MEDIA_CDROM:
            return ui::MediaType::Optical;
        case MEDIA_RDISK:
            return ui::MediaType::RDisk;
        case MEDIA_MO:
            return ui::MediaType::Mo;
        case MEDIA_TAPE:
            return ui::MediaType::Tape;
        case MEDIA_MD:
            return ui::MediaType::Md;
    }
}

static int
statusTag(media_kind_t kind, int id)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return SB_CASSETTE;
        case MEDIA_CARTRIDGE:
            return SB_CARTRIDGE | id;
        case MEDIA_FLOPPY:
        default:
            return SB_FLOPPY | id;
        case MEDIA_CDROM:
            return SB_CDROM | id;
        case MEDIA_RDISK:
            return SB_RDISK | id;
        case MEDIA_MO:
            return SB_MO | id;
        case MEDIA_TAPE:
            return SB_TAPE | id;
        case MEDIA_MD:
            return SB_MD | id;
    }
}

static QString
currentPath(media_kind_t kind, int id)
{
    char buf[MAX_IMAGE_PATH_LEN];

    return QString::fromUtf8(media_get_path(kind, id, buf, sizeof(buf)));
}

void
MediaMenu::snapshotPaths()
{
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = static_cast<media_kind_t>(k);
        for (int id = 0; id < media_drive_count(kind); id++)
            lastPaths[k][id] = currentPath(kind, id);
    }
}

/* The image history records the image a drive had before each change, wherever the change came from. */
void
MediaMenu::recordHistory(media_kind_t kind, int id)
{
    const QString current = currentPath(kind, id);
    QString      &last    = lastPaths[kind][id];

    if (current != last) {
        mhm.addImageToHistory(id, historyType(kind), last, current);
        last = current;
    }
}

void
MediaMenu::updateMenu(media_kind_t kind, int id)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            if (cassetteMenu)
                cassetteUpdateMenu();
            break;
        case MEDIA_CARTRIDGE:
            if (cartridgeMenus.contains(id))
                cartridgeUpdateMenu(id);
            break;
        case MEDIA_FLOPPY:
            floppyUpdateMenu(id);
            break;
        case MEDIA_CDROM:
            cdromUpdateMenu(id);
            break;
        case MEDIA_RDISK:
            rdiskUpdateMenu(id);
            break;
        case MEDIA_MO:
            moUpdateMenu(id);
            break;
        case MEDIA_TAPE:
            tapeUpdateMenu(id);
            break;
        case MEDIA_MD:
            mdUpdateMenu(id);
            break;
        default:
            break;
    }
}

/* Adds the group of entries that go through a multi-disk set. The set is read again each time the menu opens, as
   files may have come or gone. */
void
MediaMenu::addStepActions(QMenu *menu, media_kind_t kind, int id, const QIcon &icon)
{
    nextActions[kind][id]     = menu->addAction(icon, QString(), [this, kind, id]() { stepImage(kind, id, 1); });
    previousActions[kind][id] = menu->addAction(icon, QString(), [this, kind, id]() { stepImage(kind, id, -1); });
    menu->addSeparator();
    connect(menu, &QMenu::aboutToShow, this, [this, kind, id] {
        media_refresh_series(kind, id);
        updateStepActions(kind, id);
    });
}

void
MediaMenu::updateStepActions(media_kind_t kind, int id)
{
    const bool disc   = (kind == MEDIA_CDROM);
    const auto update = [kind, id](QAction *action, int dir, QString text) {
        char path[MAX_IMAGE_PATH_LEN];

        if (action == nullptr)
            return;
        const bool found = media_get_adjacent(kind, id, dir, path, sizeof(path));
        if (found)
            text += QStringLiteral(" (%1)").arg(QFileInfo(QString::fromUtf8(path)).fileName().replace('&', "&&"));
        action->setEnabled(found);
        action->setText(text);
        /* Beige: a playlist loaded in the drive has its own next and previous image. */
        action->setVisible(media_playlists[kind][id].path[0] == 0);
    };

    update(nextActions[kind].value(id), 1, disc ? tr("Nex&t disc") : tr("Nex&t disk"));
    update(previousActions[kind].value(id), -1, disc ? tr("Pre&vious disc") : tr("Pre&vious disk"));

    if (kind == MEDIA_FLOPPY) {
        /* Beige: with a playlist loaded these are hidden; the playlist's own entries have its icon. */
        const QIcon step_icon = getMediaIcon(floppyIconName(&drives[id]), MediaIcon::Image);
        const QPixmap icon_pixmap = getIconWithIndicator(step_icon, pixmap_size, QIcon::Normal, Browse);
        if (QAction *next = nextActions[kind].value(id))
            next->setIcon(icon_pixmap);
        if (QAction *prev = previousActions[kind].value(id))
            prev->setIcon(icon_pixmap);
    }
}

void
MediaMenu::stepImage(media_kind_t kind, int id, int dir)
{
    media_status_t       status;
    const media_result_t result = media_step(kind, id, dir, &status);

    /* Nothing was mounted, so nothing was announced; the file went away while the menu was open. */
    if (result == MEDIA_ERR_NO_ADJACENT)
        updateStepActions(kind, id);

    /* As the other mounts of each kind do. */
    if (kind == MEDIA_FLOPPY)
        reportMount(result, status, tr("The contents exceed the capacity of the configured floppy drive."));
}

void
MediaMenu::mediaChanged()
{
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind    = static_cast<media_kind_t>(k);
        const auto changes = media_take_changed(kind);

        for (int id = 0, count = media_drive_count(kind); id < count; id++) {
            if (!media_was_changed(&changes, id))
                continue;
            const bool other = currentPath(kind, id) != lastPaths[k][id];
            recordHistory(kind, id);
            updateMenu(kind, id);
            playlistFollow(kind, id, other);
            ui_sb_update_tip(statusTag(kind, id));
        }
    }
}

void
MediaMenu::refresh(QMenu *parentMenu)
{
    /* Record the changes still queued while the old menus exist; the new menus show the rest. A settings
       change replaces the drives' images without being a media change, so start the history over from
       what is in the drives now. The set of images a drive goes through starts over too if it has another
       image; a drive that was emptied keeps it, as after an eject. */
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind    = static_cast<media_kind_t>(k);
        const auto changes = media_take_changed(kind);

        for (int id = 0, count = media_drive_count(kind); id < count; id++) {
            if (media_was_changed(&changes, id))
                recordHistory(kind, id);

            const QString current = currentPath(kind, id);
            if (!current.isEmpty() && (current != lastPaths[kind][id]))
                media_reset_series(kind, id);
        }
        nextActions[k].clear();
        previousActions[k].clear();
    }
    snapshotPaths();

    /* clear() takes the drives' menus out but leaves them to the parent, icons and all. One of their
       actions may have brought us here, so they go when the event loop is back. */
    const auto oldMenus = parentMenu->findChildren<QMenu *>(Qt::FindDirectChildrenOnly);
    parentMenu->clear();
    for (auto *menu : oldMenus)
        menu->deleteLater();
    cassetteMenu = nullptr;
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = static_cast<media_kind_t>(k);
        playlistActions[k].clear();
        for (int id = 0; id < media_drive_count(kind); id++)
            playlistFollow(kind, id, false);
    }

    if (MachineStatus::hasCassette()) {
        cassetteMenu   = parentMenu->addMenu("");
        QIcon img_icon = getMediaIcon(QStringLiteral("cassette"), MediaIcon::Image);
        cassetteMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this]() { cassetteNewImage(); });
        cassetteMenu->addSeparator();
        cassetteMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this]() { cassetteSelectImage(false); });
        cassetteMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this]() { cassetteSelectImage(true); });
        cassetteMenu->addSeparator();
        addPlaylistActions(cassetteMenu, MEDIA_CASSETTE, 0, img_icon);
        cassetteMenu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            cassetteImageHistoryPos[slot] = cassetteMenu->children().count();
            cassetteMenu->addAction(img_icon, tr("Image %1").arg(slot), [this, slot]() { cassetteMenuSelect(slot); })->setCheckable(false);
        }
        cassetteMenu->addSeparator();
        cassetteRecordPos = cassetteMenu->children().count();
        cassetteMenu->addAction(QIcon(":/settings/qt/icons/record.ico"), tr("&Record"), [this] { pc_cas_set_mode(cassette, 1); cassetteUpdateMenu(); })->setCheckable(true);
        cassettePlayPos = cassetteMenu->children().count();
        cassetteMenu->addAction(QIcon(":/menuicons/qt/icons/run.ico"), tr("&Play"), [this] { pc_cas_set_mode(cassette, 0); cassetteUpdateMenu(); })->setCheckable(true);
        cassetteRewindPos = cassetteMenu->children().count();
        cassetteMenu->addAction(QIcon(":/settings/qt/icons/rewind.ico"), tr("&Rewind to the beginning"), [] { pc_cas_rewind(cassette); });
        cassetteFastFwdPos = cassetteMenu->children().count();
        cassetteMenu->addAction(QIcon(":/settings/qt/icons/fast_forward.ico"), tr("&Fast forward to the end"), [] { pc_cas_append(cassette); });
        cassetteMenu->addSeparator();
        cassetteEjectPos = cassetteMenu->children().count();
        cassetteMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this]() { cassetteEject(); });
        cassetteUpdateMenu();
    }

    cartridgeMenus.clear();
    if (machine_has_cartridge(machine)) {
        for (int i = 0; i < machine_has_cartridge(machine); i++) {
            auto *menu     = parentMenu->addMenu("");
            QIcon img_icon = getMediaIcon(QStringLiteral("cartridge"), MediaIcon::Image);
            menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Image…"), [this, i]() { cartridgeSelectImage(i); });
            menu->addSeparator();
            addPlaylistActions(menu, MEDIA_CARTRIDGE, i, img_icon);
            menu->addSeparator();
            for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
                cartridgeImageHistoryPos[i][slot] = menu->children().count();
                menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { cartridgeMenuSelect(i, slot); })->setCheckable(false);
            }
            menu->addSeparator();
            cartridgeEjectPos[i] = menu->children().count();
            menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { cartridgeEject(i); });
            cartridgeMenus[i] = menu;
            cartridgeUpdateMenu(i);
        }
    }

    floppyMenus.clear();
    MachineStatus::iterateFDD([this, parentMenu](int i) {
        auto      *menu        = parentMenu->addMenu("");
        const QString icon_name = floppyIconName(&drives[i]);
        QIcon      img_icon    = getMediaIcon(icon_name, MediaIcon::Image);
        QIcon      folder_icon = getMediaIcon(icon_name, MediaIcon::Folder);
        QIcon      host_icon   = getMediaIcon(icon_name, MediaIcon::Host);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { floppyNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { floppySelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { floppySelectImage(i, true); });
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount &folder…"), [this, i]() {
            const auto path = QFileDialog::getExistingDirectory(parentWidget, tr("Mount folder as a temporary floppy"), getMediaOpenDirectory());
            if (!path.isEmpty())
                floppyMount(i, path, false);
        });
        menu->addSeparator();
        addPlaylistActions(menu, MEDIA_FLOPPY, i, getMediaIcon(icon_name, MediaIcon::Playlist));
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            floppyImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { floppyMenuSelect(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        const char *hostDevice = fdd_get_host_device(&drives[i]);
        if (hostDevice && hostDevice[0] != '\0') {
            menu->addAction(host_icon, tr("&Use Host Floppy Drive"), [this, i, hostDevice] {
                floppyMount(i, QString("ioctl://%1").arg(QString::fromUtf8(hostDevice)), false);
            })->setCheckable(false);
            menu->addSeparator();
        }
        floppyExportPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Export), tr("E&xport to 86F…"), [this, i]() { floppyExportTo86f(i); });
        menu->addSeparator();
        addStepActions(menu, MEDIA_FLOPPY, i, getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse));
        floppyEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { floppyEject(i); });
        floppyMenus[i] = menu;
        floppyUpdateMenu(i);
    });

    cdromMenus.clear();
#ifdef Q_OS_MACOS
    QVector<ioctl_host_drive_t> hostDrives(16);
    hostDrives.resize(ioctl_get_host_drives(hostDrives.data(), hostDrives.size()));
#endif
    MachineStatus::iterateCDROM([&](int i) {
        auto *menu        = parentMenu->addMenu("");
        int   t           = cdrom[i].type;
        const QString icon_name   = opticalIconName(t);
        const QIcon   img_icon    = getMediaIcon(icon_name, MediaIcon::Image);
        const QIcon   folder_icon = getMediaIcon(icon_name, MediaIcon::Folder);
        const QIcon   host_icon   = getMediaIcon(icon_name, MediaIcon::Host);
        cdromMutePos[i] = menu->children().count();
        menu->addAction(QIcon(":/settings/qt/icons/cdrom_mute.ico"), tr("&Mute"), [this, i]() { cdromMute(i); })->setCheckable(true);
        menu->addSeparator();
        if (cdrom_writes_dvdram(t))
            menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("New &DVD-RAM image…"), [this, i]() { cdromNewDvdRam(i); })->setCheckable(false);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Image…"), [this, i]() { cdromMount(i, 0, nullptr); })->setCheckable(false);
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("&Folder…"), [this, i]() { cdromMount(i, 1, nullptr); })->setCheckable(false);
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Folder (&High Sierra)…"), [this, i]() { cdromMount(i, 3, nullptr); })->setCheckable(false);
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Folder (&UDF only)…"), [this, i]() { cdromMount(i, 4, nullptr); })->setCheckable(false);
        menu->addSeparator();
        addPlaylistActions(menu, MEDIA_CDROM, i, img_icon);
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            cdromImageHistoryPos[i][slot] = menu->children().count();
            menu->addAction(tr("Image %1").arg(slot), [this, i, slot]() { cdromReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
#ifdef Q_OS_WINDOWS
        /* Go through all active drive letters. */
        uint32_t drives = GetLogicalDrives();
        int letterIdx = 0;
        while (drives) {
            if (drives & 1) {
                auto letter = driveLetters.at(letterIdx);
                auto drive = QString("%1:\\").arg(letter);
                /* Check if the letter is a CD-ROM drive. */
                if (GetDriveTypeA(drive.toUtf8().constData()) == DRIVE_CDROM)
                    menu->addAction(host_icon, tr("&Host CD/DVD Drive (%1)").arg(QString(letter).append(':')), [this, i, letter] { cdromMount(i, 2, QString(R"(\\.\%1:)").arg(letter)); })->setCheckable(false);
            }
            drives >>= 1;
            letterIdx++;
        }
        menu->addSeparator();
#elif defined(Q_OS_LINUX)
        /* Go through all active block devices. */
        QDirIterator it("/sys/class/block", QDir::Dirs | QDir::NoDotAndDotDot);
        while (it.hasNext()) {
            auto dev = it.next();
            /* Check if the device is a CD-ROM drive. */
            QFile file(QString("%1/device/type").arg(dev));
            if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                QTextStream textStream(&file);
                if (textStream.readLine() == "5") {
                    auto devName = it.fileName();
                    auto devPath = QString("/dev/%1").arg(devName);
                    if (QFile::exists(devPath))
                        menu->addAction(host_icon, tr("&Host CD/DVD Drive (%1)").arg(devName), [this, i, devPath] { cdromMount(i, 2, devPath); })->setCheckable(false);
                }
                file.close();
            }
        }
        menu->addSeparator();
#elif defined(Q_OS_MACOS)
        for (const auto &drive : hostDrives) {
            const QString path = QString::fromUtf8(drive.path);
            /* The path already starts with ioctl://, so do not use dir = 2. */
            menu->addAction(host_icon, tr("&Host CD/DVD Drive (%1)").arg(QString::fromUtf8(drive.name)), [this, i, path] { cdromMount(i, path); })->setCheckable(false);
        }
        menu->addSeparator();
#endif
        addStepActions(menu, MEDIA_CDROM, i, getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse));
        cdromEjectPos[i] = menu->children().count();
        menu->addAction(tr("E&ject"), [this, i]() { cdromEject(i); })->setCheckable(false);
        cdromMenus[i] = menu;
        cdromUpdateMenu(i);
    });

    rdiskMenus.clear();
    MachineStatus::iterateRDisk([this, parentMenu](int i) {
        auto *menu = parentMenu->addMenu("");
        const QString icon_name   = rdiskIconName(rdisk_drives[i].type);
        const QIcon   img_icon    = getMediaIcon(icon_name, MediaIcon::Image);
        const QIcon   folder_icon = getMediaIcon(icon_name, MediaIcon::Folder);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { rdiskNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { rdiskSelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { rdiskSelectImage(i, true); });
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount &folder…"), [this, i]() {
            const auto path = QFileDialog::getExistingDirectory(parentWidget, tr("Mount folder as a temporary removable disk"), getMediaOpenDirectory());
            if (!path.isEmpty())
                rdiskMount(i, path, false);
        });
        menu->addSeparator();
        addPlaylistActions(menu, MEDIA_RDISK, i, img_icon);
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            rdiskImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { rdiskReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        rdiskEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { rdiskEject(i); });
        rdiskMenus[i] = menu;
        rdiskUpdateMenu(i);
    });

    moMenus.clear();
    MachineStatus::iterateMO([this, parentMenu](int i) {
        auto *menu        = parentMenu->addMenu("");
        QIcon img_icon    = getMediaIcon(QStringLiteral("mo"), MediaIcon::Image);
        QIcon folder_icon = getMediaIcon(QStringLiteral("mo"), MediaIcon::Folder);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { moNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { moSelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { moSelectImage(i, true); });
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount &folder…"), [this, i]() {
            const auto path = QFileDialog::getExistingDirectory(parentWidget, tr("Mount folder as a temporary removable disk"), getMediaOpenDirectory());
            if (!path.isEmpty())
                moMount(i, path, false);
        });
        menu->addSeparator();
        addPlaylistActions(menu, MEDIA_MO, i, img_icon);
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            moImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { moReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        moEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { moEject(i); });
        moMenus[i] = menu;
        moUpdateMenu(i);
    });

    tapeMenus.clear();
    MachineStatus::iterateTape([this, parentMenu](int i) {
        auto *menu     = parentMenu->addMenu("");
        QIcon img_icon = getMediaIcon(QStringLiteral("tape"), MediaIcon::Image);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { tapeNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { tapeSelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { tapeSelectImage(i, true); });
        menu->addSeparator();
        addPlaylistActions(menu, MEDIA_TAPE, i, img_icon);
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            tapeImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { tapeReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        tapeEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { tapeEject(i); });
        tapeMenus[i] = menu;
        tapeUpdateMenu(i);
    });

    mdMenus.clear();
    MachineStatus::iterateMD([this, parentMenu](int i) {
        auto *menu     = parentMenu->addMenu("");
        QIcon img_icon = getMediaIcon(QStringLiteral("md"), MediaIcon::Image);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { mdNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { mdSelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { mdSelectImage(i, true); });
        menu->addSeparator();
        addPlaylistActions(menu, MEDIA_MD, i, img_icon);
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            mdImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { mdReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        mdEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { mdEject(i); });
        mdMenus[i] = menu;
        mdUpdateMenu(i);
    });

    parentMenu->addSeparator();
    netMenus.clear();
    MachineStatus::iterateNIC([this, parentMenu](int i) {
        auto *menu    = parentMenu->addMenu("");
        netDisconnPos = menu->children().count();
        auto *action  = menu->addAction(tr("&Connected"), [this, i] { network_is_connected(i) ? nicDisconnect(i) : nicConnect(i); });
        action->setCheckable(true);
        /* The automation socket can change the link, too. */
        connect(menu, &QMenu::aboutToShow, this, [this, i] { nicUpdateMenu(i); });
        netMenus[i] = menu;
        nicUpdateMenu(i);
    });

    parentMenu->addSeparator();
    parentMenu->addAction(tr("Clear image &history"), [this]() { clearImageHistory(); });
    updateSeparators(parentMenu);
}

/* The #BEIGE-MEDIA name of a kind of drive. */
static QString
playlistKindName(media_kind_t kind)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return QStringLiteral("cassette");
        case MEDIA_CARTRIDGE:
            return QStringLiteral("cartridge");
        case MEDIA_FLOPPY:
        default:
            return QStringLiteral("floppy");
        case MEDIA_CDROM:
            return QStringLiteral("optical");
        case MEDIA_RDISK:
            return QStringLiteral("removable-disk");
        case MEDIA_MO:
            return QStringLiteral("mo");
        case MEDIA_TAPE:
            return QStringLiteral("tape");
        case MEDIA_MD:
            return QStringLiteral("md-data");
    }
}

/* What the playlist dialog shows for a kind of drive. */
static PlaylistKind
playlistKindInfo(media_kind_t kind)
{
    QString label;

    switch (kind) {
        case MEDIA_CASSETTE:
            label = MediaMenu::tr("Cassette");
            break;
        case MEDIA_CARTRIDGE:
            label = MediaMenu::tr("Cartridge");
            break;
        case MEDIA_FLOPPY:
        default:
            label = MediaMenu::tr("Floppy disk");
            break;
        case MEDIA_CDROM:
            label = MediaMenu::tr("CD/DVD");
            break;
        case MEDIA_RDISK:
            label = MediaMenu::tr("Removable disk (ZIP and others)");
            break;
        case MEDIA_MO:
            label = MediaMenu::tr("Magneto-optical disk");
            break;
        case MEDIA_TAPE:
            label = MediaMenu::tr("Tape");
            break;
        case MEDIA_MD:
            label = MediaMenu::tr("MD DATA");
            break;
    }
    return { playlistKindName(kind), label, imageFilter(kind) };
}

/* A drive's name, for the notices. */
static QString
driveName(media_kind_t kind, int id)
{
    const QString number = QString::number(id + 1);

    switch (kind) {
        case MEDIA_CASSETTE:
            return MediaMenu::tr("Cassette");
        case MEDIA_CARTRIDGE:
            return MediaMenu::tr("Cartridge %1").arg(number);
        case MEDIA_FLOPPY:
        default:
            return MediaMenu::tr("Floppy %1").arg(number);
        case MEDIA_CDROM:
            return MediaMenu::tr("CD-ROM %1").arg(number);
        case MEDIA_RDISK:
            return MediaMenu::tr("Removable disk %1").arg(number);
        case MEDIA_MO:
            return MediaMenu::tr("MO %1").arg(number);
        case MEDIA_TAPE:
            return MediaMenu::tr("Tape %1").arg(number);
        case MEDIA_MD:
            return MediaMenu::tr("MD DATA %1").arg(number);
    }
}

/* Every drive's menu gets the same actions, hidden or not, as the menus find their own by position. */
void
MediaMenu::addPlaylistActions(QMenu *menu, media_kind_t kind, int id, const QIcon &icon)
{
    PlaylistActions a;

    menu->addAction(getIconWithIndicator(icon, pixmap_size, QIcon::Normal, New), tr("New p&laylist…"), [this, kind, id]() { playlistNew(kind, id); });
    menu->addAction(getIconWithIndicator(icon, pixmap_size, QIcon::Normal, Browse), tr("Existing pla&ylist…"), [this, kind, id]() { playlistSelect(kind, id); });
    menu->addSeparator();
    a.title = menu->addAction(QString());
    a.title->setEnabled(false);
    a.previous = menu->addAction(QIcon(":/settings/qt/icons/rewind.ico"), QString(), [this, kind, id]() { playlistStep(kind, id, -1); });
    a.next     = menu->addAction(QIcon(":/settings/qt/icons/fast_forward.ico"), QString(), [this, kind, id]() { playlistStep(kind, id, 1); });
    a.close    = menu->addAction(tr("&Close playlist"), [this, kind, id]() { playlistClose(kind, id); });

    playlistActions[kind][id] = a;
    playlistUpdateMenu(kind);
}

/* The accelerators of a kind of media's playlist (beige.c). */
static const char *
playlistAccelerator(media_kind_t kind, bool next)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return next ? "next_cassette" : "previous_cassette";
        case MEDIA_CARTRIDGE:
            return next ? "next_cartridge" : "previous_cartridge";
        case MEDIA_FLOPPY:
        default:
            return next ? "next_floppy" : "previous_floppy";
        case MEDIA_CDROM:
            return next ? "next_cdrom" : "previous_cdrom";
        case MEDIA_RDISK:
            return next ? "next_rdisk" : "previous_rdisk";
        case MEDIA_MO:
            return next ? "next_mo" : "previous_mo";
        case MEDIA_TAPE:
            return next ? "next_tape" : "previous_tape";
        case MEDIA_MD:
            return next ? "next_md" : "previous_md";
    }
}

/* The drive that a kind of media's shortcuts are for: the first with a playlist loaded, or -1. */
int
MediaMenu::playlistKeyDrive(media_kind_t kind) const
{
    for (int id = 0; id < media_drive_count(kind); id++) {
        if (!playlists[kind][id].items.isEmpty() && playlistActions[kind].contains(id))
            return id;
    }
    return -1;
}

void
MediaMenu::updatePlaylistShortcuts()
{
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = static_cast<media_kind_t>(k);
        for (int previous = 0; previous < 2; previous++) {
            QAction *&action = playlistShortcuts[k][previous];
            if (!action) {
                action = new QAction(this);
                action->setAutoRepeat(false); /* Held down, it would run through the whole playlist. */
                connect(action, &QAction::triggered, this, [this, kind, previous] { playlistKeyStep(kind, previous ? -1 : 1); });
                parentWidget->addAction(action);
            }
            action->setShortcut(static_cast<MainWindow *>(parentWidget)->FindAcceleratorSeq(playlistAccelerator(kind, !previous)));
        }
        playlistUpdateMenu(kind);
    }
}

/* Every drive of the kind, as a change in one may give the shortcuts to another. */
void
MediaMenu::playlistUpdateMenu(media_kind_t kind)
{
    const int drive = playlistKeyDrive(kind);

    for (auto *action : playlistShortcuts[kind]) {
        if (action)
            action->setEnabled(drive >= 0); /* Without a playlist the keys are the guest's. */
    }
    for (int other = 0; other < media_drive_count(kind); other++)
        playlistUpdateDrive(kind, other);
}

void
MediaMenu::playlistUpdateDrive(media_kind_t kind, int id)
{
    updateStepActions(kind, id);
    if (!playlistActions[kind].contains(id))
        return;

    const PlaylistActions a      = playlistActions[kind][id];
    const MediaPlaylist  &pl     = playlists[kind][id];
    const bool            loaded = !pl.items.isEmpty();
    const QString         path   = QString::fromUtf8(media_playlists[kind][id].path);

    for (auto *action : { a.title, a.previous, a.next, a.close })
        action->setVisible(!path.isEmpty());
    if (path.isEmpty())
        return;

    /* A file's name, its ampersands kept from becoming a shortcut. */
    const auto name = [](const QString &file) {
        return QFileInfo(file).fileName().replace("&", "&&");
    };

    /* The keys, shown as a menu shows a shortcut: after a tab. The entries can't have the shortcuts themselves, as
       at the ends of the playlist, where they are disabled, the keys still have to say so. */
    const auto keys = [this, kind, id](bool next) {
        const QAction *action = playlistShortcuts[kind][next ? 0 : 1];
        if (!action || action->shortcut().isEmpty() || (playlistKeyDrive(kind) != id))
            return QString();
        return "\t" + action->shortcut().toString(QKeySequence::NativeText);
    };

    a.title->setText(loaded ? tr("Playlist: %1 (%2 of %3)").arg(name(path), QString::number(pl.pos + 1), QString::number(pl.items.size()))
                            : tr("Playlist: %1 (not available)").arg(name(path)));
    a.previous->setEnabled(loaded && (pl.pos > 0));
    a.previous->setText(a.previous->isEnabled() ? tr("&Previous image: %1").arg(name(pl.items.at(pl.pos - 1))) : tr("&Previous image"));
    a.previous->setText(a.previous->text() + keys(false));
    a.next->setEnabled(loaded && (pl.pos < (pl.items.size() - 1)));
    a.next->setText(a.next->isEnabled() ? tr("Nex&t image: %1").arg(name(pl.items.at(pl.pos + 1))) : tr("Nex&t image"));
    a.next->setText(a.next->text() + keys(true));
}

/* Loads the playlists the configuration names. One that can't be used any more stays named in the menu,
   without its images, rather than holding up the start with a message. */
void
MediaMenu::restorePlaylists()
{
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = static_cast<media_kind_t>(k);
        for (int id = 0; id < media_drive_count(kind); id++) {
            const media_playlist_t &saved = media_playlists[k][id];
            MediaPlaylist          &pl    = playlists[k][id];

            if (!saved.path[0])
                continue;
            const QString error = pl.load(QString::fromUtf8(saved.path), playlistKindName(kind));
            if (error.isEmpty())
                pl.pos = qBound(0, saved.pos, static_cast<int>(pl.items.size()) - 1);
            else
                pclog("Playlist %s not loaded: %s\n", saved.path, error.toUtf8().constData());
        }
    }
}

void
MediaMenu::playlistNew(media_kind_t kind, int id)
{
    PlaylistDialog dialog(playlistKindInfo(kind), getMediaOpenDirectory(), parentWidget);

    connect(&dialog, &PlaylistDialog::saved, this, &MediaMenu::playlistSaved);
    if (dialog.exec() == QDialog::Accepted)
        playlistLoad(kind, id, dialog.fileName());
}

/* Every kind of media, whether or not the machine has such a drive: a playlist can be for another machine. */
void
MediaMenu::managePlaylists()
{
    QList<PlaylistKind> kinds;

    for (auto kind : { MEDIA_FLOPPY, MEDIA_CDROM, MEDIA_RDISK, MEDIA_MO, MEDIA_TAPE, MEDIA_MD, MEDIA_CASSETTE, MEDIA_CARTRIDGE })
        kinds << playlistKindInfo(kind);

    PlaylistDialog dialog(kinds, getMediaOpenDirectory(), parentWidget);
    connect(&dialog, &PlaylistDialog::saved, this, &MediaMenu::playlistSaved);
    dialog.exec();
}

/* A playlist file was written: the drives that have it loaded go on with its new list, at the image they were
   at. Nothing is mounted. It is closed where it can't be used any more, or the image in the drive is no
   longer in it. */
void
MediaMenu::playlistSaved(const QString &filename)
{
    const QFileInfo file(filename);

    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = static_cast<media_kind_t>(k);
        for (int id = 0; id < media_drive_count(kind); id++) {
            const QString path = QString::fromUtf8(media_playlists[k][id].path);
            if (path.isEmpty() || (QFileInfo(path) != file))
                continue;

            MediaPlaylist &pl  = playlists[k][id];
            const QString  old = pl.items.value(pl.pos);
            int            pos = media_playlists[k][id].pos;
            if (!pl.load(path, playlistKindName(kind)).isEmpty()) {
                playlistClose(kind, id);
                continue;
            }
            if (!old.isEmpty() && (pl.items.value(pos) != old) && pl.items.contains(old))
                pos = pl.items.indexOf(old);
            pl.pos                     = qBound(0, pos, static_cast<int>(pl.items.size()) - 1);
            media_playlists[k][id].pos = pl.pos;
            config_save();
            playlistUpdateMenu(kind);
            playlistFollow(kind, id, false);
        }
    }
}

void
MediaMenu::playlistSelect(media_kind_t kind, int id)
{
    const QString filename = QFileDialog::getOpenFileName(parentWidget, QString(), getMediaOpenDirectory(), MediaPlaylist::fileFilter());

    if (!filename.isEmpty())
        playlistLoad(kind, id, filename);
}

/* Loads a playlist and mounts its first image. One that can't be used changes nothing. */
void
MediaMenu::playlistLoad(media_kind_t kind, int id, const QString &filename)
{
    MediaPlaylist pl;
    QString       error = pl.load(filename, playlistKindName(kind));

    if (error.isEmpty() && (pl.path.toUtf8().size() >= MAX_IMAGE_PATH_LEN))
        error = tr("The path is too long.");
    if (!error.isEmpty()) {
        QMessageBox::critical(parentWidget, tr("Unable to load the playlist"),
                              QDir::toNativeSeparators(filename) + "\n\n" + error);
        return;
    }

    playlists[kind][id] = pl;
    qstrncpy(media_playlists[kind][id].path, pl.path.toUtf8().constData(), MAX_IMAGE_PATH_LEN);
    playlistMount(kind, id, 0);
}

void
MediaMenu::playlistStep(media_kind_t kind, int id, int by)
{
    const int pos = playlists[kind][id].pos + by;

    if ((pos >= 0) && (pos < playlists[kind][id].items.size()))
        playlistMount(kind, id, pos);
}

/* A shortcut. At the ends of the playlist it says so. */
void
MediaMenu::playlistKeyStep(media_kind_t kind, int by)
{
    const int id = playlistKeyDrive(kind);
    if (id < 0)
        return;

    const MediaPlaylist &pl = playlists[kind][id];
    if (((pl.pos + by) >= 0) && ((pl.pos + by) < pl.items.size()))
        playlistStep(kind, id, by);
    else
        main_window->showToast(driveName(kind, id), (by > 0) ? tr("This is the last image of the playlist.") : tr("This is the first image of the playlist."));
}

/* Puts an image of the playlist in the drive. The position moves even if the image can't be mounted, so that
   the images past it stay within reach. */
void
MediaMenu::playlistMount(media_kind_t kind, int id, int pos)
{
    const QString  path   = playlists[kind][id].items.at(pos);
    media_status_t status = { FAT_IMAGE_OK, 0 };
    media_result_t result = MEDIA_ERR_LOAD;
    const bool     exists = QFileInfo::exists(path);

    playlists[kind][id].pos       = pos;
    media_playlists[kind][id].pos = pos;
    if (exists)
        result = media_mount(kind, id, path.toUtf8().constData(), 0, &status);
    config_save();
    playlistUpdateMenu(kind);

    if (!exists)
        QMessageBox::critical(parentWidget, tr("Unable to mount the image"), tr("The image was not found:") + "\n\n" + QDir::toNativeSeparators(path));
    else if ((result != MEDIA_OK) && (result != MEDIA_ERR_FOLDER))
        QMessageBox::critical(parentWidget, tr("Unable to mount the image"), QDir::toNativeSeparators(path));
    else {
        if (result == MEDIA_OK)
            main_window->showToast(tr("%1: image %2 of %3").arg(driveName(kind, id), QString::number(pos + 1), QString::number(playlists[kind][id].items.size())),
                                   QFileInfo(path).fileName());
        reportMount(result, status, (kind == MEDIA_FLOPPY) ? tr("The contents exceed the capacity of the configured floppy drive.") : folderMountError(FAT_IMAGE_FULL));
    }
}

void
MediaMenu::playlistClose(media_kind_t kind, int id)
{
    playlists[kind][id]               = MediaPlaylist();
    media_playlists[kind][id].path[0] = 0;
    media_playlists[kind][id].pos     = 0;
    config_save();
    playlistUpdateMenu(kind);
}

/* Keeps a drive's playlist in step with what is in the drive, wherever that came from (the menus, a drop,
   automation, the guest, the settings). One of the playlist's images: the playlist goes on from there.
   Any other medium: the playlist is closed. An empty drive, after an eject or an image that would not load,
   keeps it. changed is whether the medium is another one than before: a playlist whose images could not be
   read can't be compared, and is closed only then. */
void
MediaMenu::playlistFollow(media_kind_t kind, int id, bool changed)
{
    MediaPlaylist &pl   = playlists[kind][id];
    QString        path = currentPath(kind, id);

    if (!media_playlists[kind][id].path[0] || path.isEmpty())
        return;
    const QString saved = QString::fromUtf8(media_playlists[kind][id].path);
    if (pl.items.isEmpty() || (QFileInfo(saved) != QFileInfo(pl.path))) {
        /* Mounted as an image (media_mount(): a drop, automation), or not usable when it was last tried. */
        const QString error = pl.load(saved, playlistKindName(kind));
        if (!error.isEmpty()) {
            pl = MediaPlaylist();
            if (changed) {
                pclog("Playlist %s not loaded: %s\n", media_playlists[kind][id].path, error.toUtf8().constData());
                playlistClose(kind, id);
            }
            return;
        }
        pl.pos = qBound(0, media_playlists[kind][id].pos, static_cast<int>(pl.items.size()) - 1);
        qstrncpy(media_playlists[kind][id].path, pl.path.toUtf8().constData(), MAX_IMAGE_PATH_LEN);
        media_playlists[kind][id].pos = pl.pos;
        config_save();
        playlistUpdateMenu(kind);
    }

    if (path.startsWith("wp://"))
        path.remove(0, 5);
    const QFileInfo current(path);
    const auto      isCurrent = [&](int pos) { return QFileInfo(pl.items.at(pos)) == current; };

    /* First where the playlist is: an image may be in it twice. */
    if (isCurrent(pl.pos))
        return;
    for (int pos = 0; pos < pl.items.size(); pos++) {
        if (isCurrent(pos)) {
            pl.pos                        = pos;
            media_playlists[kind][id].pos = pos;
            config_save();
            playlistUpdateMenu(kind);
            return;
        }
    }
    playlistClose(kind, id);
}

void
MediaMenu::cassetteNewImage()
{
    auto      filename = QFileDialog::getSaveFileName(parentWidget, tr("Create…"));
    QFileInfo fileinfo(filename);
    if (fileinfo.suffix().isEmpty()) {
        filename.append(".cas");
    }
    if (!filename.isNull()) {
        if (filename.isEmpty())
            cassetteEject();
        else
            cassetteMount(filename, false);
    }
}

void
MediaMenu::cassetteSelectImage(bool wp)
{
    auto filename = QFileDialog::getOpenFileName(parentWidget,
                                                 QString(),
                                                 getMediaOpenDirectory(),
                                                 imageFilter(MEDIA_CASSETTE));

    if (!filename.isEmpty())
        cassetteMount(filename, wp);
}

void
MediaMenu::cassetteMenuSelect(int slot)
{
    QString filename = mhm.getImageForSlot(0, slot, ui::MediaType::Cassette);
    cassetteMount(filename, 0);
}

void
MediaMenu::cassetteMount(const QString &filename, bool wp)
{
    media_mount(MEDIA_CASSETTE, 0, filename.toUtf8().constData(), wp, nullptr);
}

void
MediaMenu::cassetteEject()
{
    media_eject(MEDIA_CASSETTE, 0);
}

void
MediaMenu::cassetteUpdateMenu()
{
    QString       name = cassette_fname;
    QFileInfo     fi(cassette_fname);
    const QString mode        = cassette_mode;
    auto          childs      = cassetteMenu->children();
    auto         *recordMenu  = dynamic_cast<QAction *>(childs[cassetteRecordPos]);
    auto         *playMenu    = dynamic_cast<QAction *>(childs[cassettePlayPos]);
    auto         *rewindMenu  = dynamic_cast<QAction *>(childs[cassetteRewindPos]);
    auto         *fastFwdMenu = dynamic_cast<QAction *>(childs[cassetteFastFwdPos]);
    auto         *ejectMenu   = dynamic_cast<QAction *>(childs[cassetteEjectPos]);

    recordMenu->setEnabled(!name.isEmpty());
    playMenu->setEnabled(!name.isEmpty());
    rewindMenu->setEnabled(!name.isEmpty());
    fastFwdMenu->setEnabled(!name.isEmpty());
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    const bool isSaving = (mode == QStringLiteral("save"));
    recordMenu->setChecked(isSaving);
    playMenu->setChecked(!isSaving);

    cassetteMenu->setIcon(submenuIcon(QStringLiteral("cassette"), name.isEmpty()));
    cassetteMenu->setTitle(tr("C&assette: %1").arg(name.isEmpty() ? tr("(empty)") : name));
    cassetteMenu->setToolTip(tr("Cassette: %1").arg(name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
        updateImageHistory(0, slot, ui::MediaType::Cassette);
    }
}

void
MediaMenu::cartridgeMount(int i, const QString &filename)
{
    const QByteArray path = filename.toUtf8();
    if (media_mount(MEDIA_CARTRIDGE, i, path.constData(), 0, nullptr) == MEDIA_ERR_LOAD)
        QMessageBox::critical(parentWidget, tr("Unable to load cartridge"),
                              tr("The cartridge image could not be loaded. Check the file format, ROM checksum, or the matching ROM files are in the same folder."));
}

void
MediaMenu::cartridgeSelectImage(int i)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        tr("Select cartridge image"),
        getMediaOpenDirectory(),
        imageFilter(MEDIA_CARTRIDGE));

    if (filename.isEmpty()) {
        return;
    }
    cartridgeMount(i, filename);
}

void
MediaMenu::cartridgeMenuSelect(int index, int slot)
{
    QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Cartridge);
    cartridgeMount(index, filename);
}

void
MediaMenu::cartridgeEject(int i)
{
    media_eject(MEDIA_CARTRIDGE, i);
}

void
MediaMenu::cartridgeUpdateMenu(int i)
{
    const QString name = cart_fns[i];
    QFileInfo     fi(cart_fns[i]);
    auto         *menu      = cartridgeMenus[i];
    auto          childs    = menu->children();
    auto         *ejectMenu = dynamic_cast<QAction *>(childs[cartridgeEjectPos[i]]);
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));
    menu->setIcon(submenuIcon(QStringLiteral("cartridge"), name.isEmpty()));
    const QString shown     = name.isEmpty() ? tr("(empty)") : name;
    const QString slot_name = !machine_is_mindset(machine) ? QString()
                                                          : ((i == 0) ? tr("Hard Disk ROM") : tr("Video Titler ROM"));
    if (slot_name.isEmpty()) {
        menu->setTitle(tr("Car&tridge %1: %2").arg(QString::number(i + 1), shown));
        menu->setToolTip(tr("Cartridge %1: %2").arg(QString::number(i + 1), shown));
    } else {
        menu->setTitle(tr("Car&tridge %1 (%2): %3").arg(QString::number(i + 1), slot_name, shown));
        menu->setToolTip(tr("Cartridge %1 (%2): %3").arg(QString::number(i + 1), slot_name, shown));
    }

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
        updateImageHistory(i, slot, ui::MediaType::Cartridge);
    }
}

void
MediaMenu::floppyNewImage(int i)
{
    NewFloppyDialog dialog(NewFloppyDialog::MediaType::Floppy, parentWidget);
    switch (dialog.exec()) {
        default:
            break;
        case QDialog::Accepted:
            const QByteArray filename = dialog.fileName().toUtf8();
            floppyMount(i, filename, false);
            break;
    }
}

void
MediaMenu::floppySelectImage(int i, bool wp)
{
    auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        getMediaOpenDirectory(),
        imageFilter(MEDIA_FLOPPY));

    if (!filename.isEmpty())
        floppyMount(i, filename, wp);
}

void
MediaMenu::floppyMount(int i, const QString &filename, bool wp)
{
    media_status_t       status;
    const media_result_t result = media_mount(MEDIA_FLOPPY, i, filename.toUtf8().constData(), wp, &status);

    reportMount(result, status, tr("The contents exceed the capacity of the configured floppy drive."));
}

void
MediaMenu::floppyEject(int i)
{
    media_eject(MEDIA_FLOPPY, i);
}

void
MediaMenu::floppyExportTo86f(int i)
{
    auto filename = QFileDialog::getSaveFileName(parentWidget, QString(), QString(), tr("Surface images") % util::DlgFilter({ "86f" }, true));
    if (!filename.isEmpty()) {
        QByteArray filenameBytes = filename.toUtf8();
        runctl_sync_pause();
        const int ok = d86f_export(&drives[i], filenameBytes.data());
        runctl_sync_resume();
        if (ok == 0) {
            QMessageBox::critical(parentWidget, tr("Unable to write file"), tr("Make sure the file is being saved to a writable directory."));
        }
    }
}

void
MediaMenu::floppyUpdateMenu(int i)
{
    fdd_drive_t *drv = &drives[i];

    QString   name = drv->image_path;
    QFileInfo fi(drv->image_path);

    if (!floppyMenus.contains(i))
        return;

    auto *menu   = floppyMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu  = dynamic_cast<QAction *>(childs[floppyEjectPos]);
    auto *exportMenu = dynamic_cast<QAction *>(childs[floppyExportPos]);
    const QString icon_name = floppyIconName(drv);
    QIcon         menu_icon;
    if (name.isEmpty())
        menu_icon = getMediaIcon(icon_name, MediaIcon::Drive);
    else if (name.left(8) == "ioctl://")
        menu_icon = getMediaIcon(icon_name, MediaIcon::Host);
    else {
        const QString real_name = (name.left(5) == "wp://") ? name.mid(5) : name;
        menu_icon = getMediaIcon(icon_name, QFileInfo(real_name).isDir() ? MediaIcon::Folder : MediaIcon::Image);
    }
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));
    exportMenu->setEnabled(!name.isEmpty() && !drv->folder_image);
    updateStepActions(MEDIA_FLOPPY, i);

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
        updateImageHistory(i, slot, ui::MediaType::Floppy);
    }

    int type = fdd_get_type(&drives[i]);
    floppyMenus[i]->setIcon(submenuIcon(icon_name, name.isEmpty()));
    floppyMenus[i]->setTitle(tr("&Floppy %1 (%2): %3").arg(QString::number(i + 1), fdd_getname(type), name.isEmpty() ? tr("(empty)") : name));
    floppyMenus[i]->setToolTip(tr("Floppy %1 (%2): %3").arg(QString::number(i + 1), fdd_getname(type), name.isEmpty() ? tr("(empty)") : name));
}

void
MediaMenu::floppyMenuSelect(int index, int slot)
{
    QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Floppy);
    floppyMount(index, filename, false);
}

void
MediaMenu::cdromMute(int i)
{
    cdrom[i].sound_on ^= 1;
    config_save();
    cdromUpdateMenu(i);
    sound_cd_thread_reset();
}

void
MediaMenu::cdromMount(int i, const QString &filename)
{
    media_mount(MEDIA_CDROM, i, filename.toUtf8().constData(), 0, nullptr);
}

void
MediaMenu::cdromMount(int i, int dir, const QString &arg)
{
    QString   filename;
    QFileInfo fi(cdrom[i].image_path);

    if (dir == 2)
        filename = QString::asprintf(R"(ioctl://%s)", arg.toUtf8().data());
    else if ((dir == 1) || (dir == 3) || (dir == 4)) {
        QFileDialog::Options options = QFileDialog::ShowDirsOnly;
#ifdef Q_OS_LINUX
        options |= QFileDialog::DontUseNativeDialog;
#endif
        filename = QFileDialog::getExistingDirectory(parentWidget, QString(), getMediaOpenDirectory(), options);
        if (!filename.isEmpty()) {
            if (dir == 3)
                filename = QStringLiteral("hsf://") + filename;
            else if (dir == 4)
                filename = QStringLiteral("udf://") + filename;
        }
    }
    else {
        filename = QFileDialog::getOpenFileName(parentWidget, QString(),
                                                getMediaOpenDirectory(),
                                                imageFilter(MEDIA_CDROM));
    }

    if (filename.isEmpty())
        return;

    cdromMount(i, filename);
}

void
MediaMenu::cdromNewDvdRam(int i)
{
    QFileDialog::Options options;
#ifdef Q_OS_LINUX
    options |= QFileDialog::DontUseNativeDialog;
#endif
    const QString vhd_filter   = tr("Dynamic VHD images") % util::DlgFilter({ "vhd" });
    const QString qcow2_filter = tr("QCOW2 images") % util::DlgFilter({ "qcow2" });
    const QString raw_filter   = tr("Raw DVD-RAM images") % util::DlgFilter({ "dvdram" }, true);
    QString       selected;

    /* A blank 4.7 GB disc, in a hard disk image format. */
    QString filename = QFileDialog::getSaveFileName(parentWidget, tr("New DVD-RAM image"), getMediaOpenDirectory(),
                                                    vhd_filter % qcow2_filter % raw_filter, &selected, options);
    if (filename.isEmpty())
        return;

    if (!cdrom_image_is_dvdram(filename.toUtf8().constData())) {
        if (selected.contains(QStringLiteral("*.qcow2")))
            filename += QStringLiteral(".qcow2");
        else if (selected.contains(QStringLiteral("*.dvdram")))
            filename += QStringLiteral(".dvdram");
        else
            filename += QStringLiteral(".vhd");
    }

    /* The image in the drive may be the one to be overwritten. */
    if ((cdrom[i].image_path[0] != 0x00) &&
        (QFileInfo(QString::fromUtf8(cdrom[i].image_path)) == QFileInfo(filename)))
        cdromEject(i);

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const int ret = cdrom_create_dvdram(filename.toUtf8().constData(), 0);
    QApplication::restoreOverrideCursor();

    if (ret) {
        QMessageBox::critical(parentWidget, tr("Unable to create image"),
                              tr("The DVD-RAM image could not be created:\n%1").arg(filename));
        return;
    }

    cdromMount(i, filename);
}

void
MediaMenu::cdromEject(int i)
{
    media_eject(MEDIA_CDROM, i);
}

void
MediaMenu::cdromReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Optical);
    cdromMount(index, filename);
}

void
MediaMenu::updateImageHistory(int index, int slot, ui::MediaType type)
{
    QMenu      *menu;
    QAction    *imageHistoryUpdatePos;
    QObjectList children;
    QFileInfo   fi;
    QIcon       menu_icon;
    const auto  fn = mhm.getImageForSlot(index, slot, type);

    QString menu_item_name;

    switch (type) {
        default:
            menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
            return;
        case ui::MediaType::Cassette:
            if (!MachineStatus::hasCassette())
                return;
            menu                  = cassetteMenu;
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[cassetteImageHistoryPos[slot]]);
            menu_icon             = getMediaIcon(QStringLiteral("cassette"), MediaIcon::Image);
            if (fn.left(5) == "wp://")
                fi.setFile(fn.right(fn.length() - 5));
            else
                fi.setFile(fn);
            if (!fi.fileName().isEmpty() && (fn.left(5) == "wp://")) {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : "🔒 " + fn.right(fn.length() - 5);
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
        case ui::MediaType::Cartridge:
            if (index >= machine_has_cartridge(machine))
                return;
            menu                  = cartridgeMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[cartridgeImageHistoryPos[index][slot]]);
            fi.setFile(fn);
            menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
            break;
        case ui::MediaType::Floppy: {
            if (!floppyMenus.contains(index))
                return;
            const QString icon_name = floppyIconName(&drives[index]);
            menu                  = floppyMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[floppyImageHistoryPos[slot]]);
            if (fn.left(8) == "ioctl://") {
                fi.setFile(fn);
                menu_icon      = getMediaIcon(icon_name, MediaIcon::Host);
                menu_item_name = fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            } else {
                const bool    wp      = (fn.left(5) == "wp://");
                const QString real_fn = wp ? fn.right(fn.length() - 5) : fn;
                fi.setFile(real_fn);
                if (media_series_is_m3u(real_fn.toUtf8().constData()))
                    menu_icon = getMediaIcon(icon_name, MediaIcon::Playlist);
                else if (fi.isDir())
                    menu_icon = getMediaIcon(icon_name, MediaIcon::Folder);
                else
                    menu_icon = getMediaIcon(icon_name, MediaIcon::Image);
                if (!fi.fileName().isEmpty() && wp) {
                    menu_item_name = "🔒 " + real_fn;
                    imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
                } else {
                    menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                    imageHistoryUpdatePos->setIcon(menu_icon);
                }
            }
            break;
        }
        case ui::MediaType::Optical: {
            if (!cdromMenus.contains(index))
                return;
            const QString icon_name = opticalIconName(cdrom[index].type);
            menu                  = cdromMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[cdromImageHistoryPos[index][slot]]);
            if (fn.left(8) == "ioctl://") {
                menu_icon = getMediaIcon(icon_name, MediaIcon::Host);
#ifdef Q_OS_WINDOWS
                menu_item_name = tr("Host CD/DVD Drive (%1)").arg(fn.right(2));
#elif defined(Q_OS_MACOS)
                menu_item_name = tr("Host CD/DVD Drive (%1)").arg(hostDriveName(fn));
#else
                menu_item_name = tr("Host CD/DVD Drive (%1)").arg(fn.right(fn.length() - 8));
#endif
            } else {
                QString real_fn = fn;
                QString tag;
                if (real_fn.left(6) == "hsf://") {
                    real_fn = real_fn.mid(6);
                    tag     = tr("[High Sierra] ");
                } else if (real_fn.left(6) == "udf://") {
                    real_fn = real_fn.mid(6);
                    tag     = tr("[UDF] ");
                } else if (real_fn.left(5) == "wp://") {
                    real_fn = real_fn.mid(5);
                    tag     = QStringLiteral("🔒 ");
                }
                fi.setFile(real_fn);
                menu_icon      = getMediaIcon(icon_name, fi.isDir() ? MediaIcon::Folder : MediaIcon::Image);
                menu_item_name = fn.isEmpty() ? tr("Reload previous image") : (tag + real_fn);
            }
            imageHistoryUpdatePos->setIcon(menu_icon);
            break;
        } case ui::MediaType::RDisk: {
            if (!rdiskMenus.contains(index))
                return;
            const QString icon_name = rdiskIconName(rdisk_drives[index].type);
            menu                  = rdiskMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[rdiskImageHistoryPos[slot]]);
            const bool    wp      = (fn.left(5) == "wp://");
            const QString real_fn = wp ? fn.right(fn.length() - 5) : fn;
            fi.setFile(real_fn);
            menu_icon = getMediaIcon(icon_name, fi.isDir() ? MediaIcon::Folder : MediaIcon::Image);
            if (!fi.fileName().isEmpty() && wp) {
                menu_item_name = "🔒 " + real_fn;
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
        }
        case ui::MediaType::Mo: {
            if (!moMenus.contains(index))
                return;
            menu                  = moMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[moImageHistoryPos[slot]]);
            const bool    wp      = (fn.left(5) == "wp://");
            const QString real_fn = wp ? fn.right(fn.length() - 5) : fn;
            fi.setFile(real_fn);
            menu_icon = getMediaIcon(QStringLiteral("mo"), fi.isDir() ? MediaIcon::Folder : MediaIcon::Image);
            if (!fi.fileName().isEmpty() && wp) {
                menu_item_name = "🔒 " + real_fn;
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
        }
        case ui::MediaType::Tape:
            if (!tapeMenus.contains(index))
                return;
            menu                  = tapeMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[tapeImageHistoryPos[slot]]);
            menu_icon             = getMediaIcon(QStringLiteral("tape"), MediaIcon::Image);
            if (fn.left(5) == "wp://")
                fi.setFile(fn.right(fn.length() - 5));
            else
                fi.setFile(fn);
            if (!fi.fileName().isEmpty() && (fn.left(5) == "wp://")) {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : "🔒 " + fn.right(fn.length() - 5);
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
        case ui::MediaType::Md:
            if (!mdMenus.contains(index))
                return;
            menu                  = mdMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[mdImageHistoryPos[slot]]);
            menu_icon             = getMediaIcon(QStringLiteral("md"), MediaIcon::Image);
            if (fn.left(5) == "wp://")
                fi.setFile(fn.right(fn.length() - 5));
            else
                fi.setFile(fn);
            if (!fi.fileName().isEmpty() && (fn.left(5) == "wp://")) {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : "🔒 " + fn.right(fn.length() - 5);
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
    }

#ifndef Q_OS_MACOS
    if ((slot >= 0) && (slot <= 9))
        imageHistoryUpdatePos->setText(menu_item_name.prepend("&%1 ").arg((slot == 9) ? 0 : (slot + 1)));
    else
#endif
        imageHistoryUpdatePos->setText(menu_item_name);

    if (fn.left(8) == "ioctl://")
        imageHistoryUpdatePos->setVisible(true);
    else
        imageHistoryUpdatePos->setVisible(!fn.isEmpty() && fi.exists());
}

void
MediaMenu::clearImageHistory()
{
    mhm.clearImageHistory();
    /* A drive that was emptied keeps the set of images it went through, as after an eject; forget it with the history. */
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = static_cast<media_kind_t>(k);
        for (int id = 0; id < media_drive_count(kind); id++) {
            if (currentPath(kind, id).isEmpty())
                media_reset_series(kind, id);
            updateStepActions(kind, id);
        }
    }
    ui_sb_update_panes();
}

void
MediaMenu::cdromUpdateMenu(int i)
{
    QString name = cdrom[i].image_path;
    QString name2;
    QIcon   menu_icon;

    if (!cdromMenus.contains(i))
        return;
    auto *menu   = cdromMenus[i];
    auto  childs = menu->children();

    const QString icon_name = opticalIconName(cdrom[i].type);

    auto *muteMenu = dynamic_cast<QAction *>(childs[cdromMutePos[i]]);
    muteMenu->setIcon((cdrom[i].sound_on == 0) ? getMediaIcon(icon_name, MediaIcon::Unmute)
                                               : QIcon(":/settings/qt/icons/cdrom_mute.ico"));
    muteMenu->setText((cdrom[i].sound_on == 0) ? tr("&Unmute") : tr("&Mute"));

    auto *ejectMenu = dynamic_cast<QAction *>(childs[cdromEjectPos[i]]);
    ejectMenu->setEnabled(!name.isEmpty());
    QString menu_item_name;
    if (name.left(8) == "ioctl://") {
#ifdef Q_OS_WINDOWS
        menu_item_name = tr("Host CD/DVD Drive (%1)").arg(name.right(2));
#elif defined(Q_OS_MACOS)
        menu_item_name = tr("Host CD/DVD Drive (%1)").arg(hostDriveName(name));
#else
        menu_item_name = tr("Host CD/DVD Drive (%1)").arg(name.right(name.length() - 8));
#endif
        name2     = menu_item_name;
        menu_icon = getMediaIcon(icon_name, MediaIcon::Host);
    } else {
        QString real_name = name;
        QString tag;
        if (real_name.left(6) == "hsf://") {
            real_name = real_name.mid(6);
            tag       = tr("[High Sierra] ");
        } else if (real_name.left(6) == "udf://") {
            real_name = real_name.mid(6);
            tag       = tr("[UDF] ");
        } else if (real_name.left(5) == "wp://") {
            real_name = real_name.mid(5);
            tag       = QStringLiteral("🔒 ");
        }
        QFileInfo fi(real_name);

        menu_item_name = name.isEmpty() ? QString() : (tag + fi.fileName());
        name2          = name.isEmpty() ? QString() : (tag + real_name);
        if (name.isEmpty())
            menu_icon = getMediaIcon(icon_name, MediaIcon::Drive);
        else
            menu_icon = getMediaIcon(icon_name, fi.isDir() ? MediaIcon::Folder : MediaIcon::Image);
    }
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(menu_item_name));
    updateStepActions(MEDIA_CDROM, i);

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::Optical);

    QString busName = tr("Unknown Bus");
    switch (cdrom[i].bus_type) {
        default:
            break;
        case CDROM_BUS_ATAPI:
            busName = "ATAPI";
            break;
        case CDROM_BUS_SCSI:
            busName = "SCSI";
            break;
        case CDROM_BUS_MITSUMI:
            busName = "Mitsumi";
            break;
        case CDROM_BUS_PHILIPS:
            busName = "Philips/LMS";
            break;
        case CDROM_BUS_SONY:
            busName = "Sony";
            break;
        case CDROM_BUS_CM100:
            busName = "Philips CM-100/CM-153";
            break;
        case CDROM_BUS_HITACHI:
            busName = "Hitachi";
            break;
        case CDROM_BUS_MKE:
            busName = "Panasonic/MKE";
            break;
        case CDROM_BUS_LPT:
            busName = "LPT";
            break;
    }

    menu->setIcon(submenuIcon(icon_name, name.isEmpty()));
    menu->setTitle(tr("&CD-ROM %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name2));
    menu->setToolTip(tr("CD-ROM %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name2));
}

void
MediaMenu::rdiskNewImage(int i)
{
    NewFloppyDialog dialog(NewFloppyDialog::MediaType::RDisk, parentWidget, rdisk_drives[i].type);
    switch (dialog.exec()) {
        default:
            break;
        case QDialog::Accepted:
            QByteArray filename = dialog.fileName().toUtf8();
            rdisk_drives[i].medium_type = dialog.mediaTypeIndex();
            rdiskMount(i, filename, false);
            break;
    }
}

void
MediaMenu::rdiskSelectImage(int i, bool wp)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        QString(),
        imageFilter(MEDIA_RDISK));

    if (!filename.isEmpty())
        rdiskMount(i, filename, wp);
}

void
MediaMenu::rdiskMount(int i, const QString &filename, bool wp)
{
    media_status_t       status;
    const media_result_t result = media_mount(MEDIA_RDISK, i, filename.toUtf8().constData(), wp, &status);

    reportMount(result, status, folderMountError(FAT_IMAGE_FULL));
}

void
MediaMenu::rdiskEject(int i)
{
    media_eject(MEDIA_RDISK, i);
}

void
MediaMenu::rdiskReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::RDisk);
    rdiskMount(index, filename, rdisk_drives[index].read_only);
}

void
MediaMenu::moUpdateMenu(int i)
{
    QString   name      = mo_drives[i].image_path;
    QString   prev_name = mo_drives[i].prev_image_path;
    QFileInfo fi(mo_drives[i].image_path);
    if (!moMenus.contains(i))
        return;
    auto *menu   = moMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu = dynamic_cast<QAction *>(childs[moEjectPos]);
    QIcon menu_icon;
    if (name.isEmpty())
        menu_icon = QIcon(":/settings/qt/icons/mo.ico");
    else {
        const QString real_name = (name.left(5) == "wp://") ? name.mid(5) : name;
        menu_icon = getMediaIcon(QStringLiteral("mo"), QFileInfo(real_name).isDir() ? MediaIcon::Folder : MediaIcon::Image);
    }
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    QString busName = tr("Unknown Bus");
    switch (mo_drives[i].bus_type) {
        default:
            break;
        case MO_BUS_ATAPI:
            busName = "ATAPI";
            break;
        case MO_BUS_SCSI:
            busName = "SCSI";
            break;
    }

    menu->setIcon(submenuIcon(QStringLiteral("mo"), name.isEmpty()));
    menu->setTitle(tr("&MO %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));
    menu->setToolTip(tr("MO %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::Mo);
}

void
MediaMenu::rdiskUpdateMenu(int i)
{
    const QString name      = rdisk_drives[i].image_path;
    const QString prev_name = rdisk_drives[i].prev_image_path;
    QFileInfo     fi(rdisk_drives[i].image_path);
    if (!rdiskMenus.contains(i))
        return;
    auto *menu   = rdiskMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu = dynamic_cast<QAction *>(childs[rdiskEjectPos]);
    const QString icon_name = rdiskIconName(rdisk_drives[i].type);
    QIcon         menu_icon;
    if (name.isEmpty())
        menu_icon = getMediaIcon(icon_name, MediaIcon::Drive);
    else {
        const QString real_name = (name.left(5) == "wp://") ? name.mid(5) : name;
        menu_icon = getMediaIcon(icon_name, QFileInfo(real_name).isDir() ? MediaIcon::Folder : MediaIcon::Image);
    }
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    QString busName = tr("Unknown Bus");
    switch (rdisk_drives[i].bus_type) {
        default:
            break;
        case RDISK_BUS_IDE:
            busName = "IDE";
            break;
        case RDISK_BUS_ATAPI:
            busName = "ATAPI";
            break;
        case RDISK_BUS_SCSI:
            busName = "SCSI";
            break;
        case RDISK_BUS_LPT:
            busName = "LPT";
            break;
    }

    menu->setIcon(submenuIcon(icon_name, name.isEmpty()));
    menu->setTitle(tr("&Removable disk %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));
    menu->setToolTip(tr("Removable disk %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::RDisk);
}

void
MediaMenu::moNewImage(int i)
{
    NewFloppyDialog dialog(NewFloppyDialog::MediaType::Mo, parentWidget, mo_drives[i].type);
    switch (dialog.exec()) {
        default:
            break;
        case QDialog::Accepted:
            QByteArray filename = dialog.fileName().toUtf8();
            mo_drives[i].medium_type = dialog.mediaTypeIndex();
            moMount(i, filename, false);
            break;
    }
}

void
MediaMenu::moSelectImage(int i, bool wp)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        getMediaOpenDirectory(),
        imageFilter(MEDIA_MO));

    if (!filename.isEmpty())
        moMount(i, filename, wp);
}

void
MediaMenu::moMount(int i, const QString &filename, bool wp)
{
    media_status_t       status;
    const media_result_t result = media_mount(MEDIA_MO, i, filename.toUtf8().constData(), wp, &status);

    reportMount(result, status, folderMountError(FAT_IMAGE_FULL));
}

void
MediaMenu::moEject(int i)
{
    media_eject(MEDIA_MO, i);
}

void
MediaMenu::moReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Mo);
    moMount(index, filename, false);
}

void
MediaMenu::tapeNewImage(int i)
{
    NewFloppyDialog dialog(NewFloppyDialog::MediaType::Tape, parentWidget, tape_drives[i].type);
    switch (dialog.exec()) {
        default:
            break;
        case QDialog::Accepted:
            QByteArray filename = dialog.fileName().toUtf8();
            tape_drives[i].medium_type = dialog.mediaTypeIndex();
            tapeMount(i, filename, false);
            break;
    }
}

void
MediaMenu::tapeSelectImage(int i, bool wp)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        getMediaOpenDirectory(),
        imageFilter(MEDIA_TAPE));

    if (!filename.isEmpty())
        tapeMount(i, filename, wp);
}

void
MediaMenu::tapeMount(int i, const QString &filename, bool wp)
{
    media_mount(MEDIA_TAPE, i, filename.toUtf8().constData(), wp, nullptr);
}

void
MediaMenu::tapeEject(int i)
{
    media_eject(MEDIA_TAPE, i);
}

void
MediaMenu::tapeReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Tape);
    tapeMount(index, filename, false);
}

void
MediaMenu::tapeUpdateMenu(int i)
{
    QString   name = tape_drives[i].image_path;
    QFileInfo fi(tape_drives[i].image_path);
    if (!tapeMenus.contains(i))
        return;
    auto *menu   = tapeMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu = dynamic_cast<QAction *>(childs[tapeEjectPos]);
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    QString busName = tr("Unknown Bus");
    switch (tape_drives[i].bus_type) {
        default:
            break;
        case TAPE_BUS_ATAPI:
            busName = "ATAPI";
            break;
        case TAPE_BUS_SCSI:
            busName = "SCSI";
            break;
        case TAPE_BUS_FDC:
            busName = "FDC";
            break;
        case TAPE_BUS_LPT:
            busName = "LPT";
            break;
    }

    menu->setIcon(submenuIcon(QStringLiteral("tape"), name.isEmpty()));
    menu->setTitle(tr("&Tape %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));
    menu->setToolTip(tr("Tape %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::Tape);
}

void
MediaMenu::mdNewImage(int i)
{
    const QString filename = QFileDialog::getSaveFileName(parentWidget, tr("Create…"), getMediaOpenDirectory(),
                                                          tr("MD DATA images") % util::DlgFilter({ "img" }));

    if (filename.isEmpty())
        return;

    if (md_create_image(filename.toUtf8().constData()) != 0) {
        QMessageBox::critical(parentWidget, tr("Unable to create image"), filename);
        return;
    }

    mdMount(i, filename, false);
}

void
MediaMenu::mdSelectImage(int i, bool wp)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        getMediaOpenDirectory(),
        imageFilter(MEDIA_MD));

    if (!filename.isEmpty())
        mdMount(i, filename, wp);
}

void
MediaMenu::mdMount(int i, const QString &filename, bool wp)
{
    media_mount(MEDIA_MD, i, filename.toUtf8().constData(), wp, nullptr);
}

void
MediaMenu::mdEject(int i)
{
    /* Without a device media_eject() does nothing, and the drive keeps showing its configured image. */
    media_eject(MEDIA_MD, i);
}

void
MediaMenu::mdReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Md);
    mdMount(index, filename, false);
}

void
MediaMenu::mdUpdateMenu(int i)
{
    QString   name = md_drives[i].image_path;
    QFileInfo fi(md_drives[i].image_path);
    if (!mdMenus.contains(i))
        return;
    auto *menu   = mdMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu = dynamic_cast<QAction *>(childs[mdEjectPos]);
    QIcon menu_icon = name.isEmpty() ? QIcon(":/settings/qt/icons/md.ico") : getMediaIcon(QStringLiteral("md"), MediaIcon::Image);
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    menu->setIcon(submenuIcon(QStringLiteral("md"), name.isEmpty()));
    menu->setTitle(tr("&MD DATA %1 (%2): %3").arg(QString::number(i + 1), "SCSI", name.isEmpty() ? tr("(empty)") : name));
    menu->setToolTip(tr("MD DATA %1 (%2): %3").arg(QString::number(i + 1), "SCSI", name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::Md);
}

void
MediaMenu::nicConnect(int i)
{
    network_connect(i, 1);
    ui_sb_update_icon_state(SB_NETWORK | i, 0);
    nicUpdateMenu(i);
    config_save();
}

void
MediaMenu::nicDisconnect(int i)
{
    network_connect(i, 0);
    ui_sb_update_icon_state(SB_NETWORK | i, 1);
    nicUpdateMenu(i);
    config_save();
}

void
MediaMenu::nicUpdateMenu(int i)
{
    if (!netMenus.contains(i))
        return;

    QString netType;
    switch (net_cards_conf[i].net_type) {
        default:
            netType = tr("Null Driver");
            break;
        case NET_TYPE_SLIRP:
            netType = "SLiRP";
            break;
        case NET_TYPE_PCAP:
            netType = "PCAP";
            break;
        case NET_TYPE_VDE:
            netType = "VDE";
            break;
        case NET_TYPE_TAP:
            netType = "TAP";
            break;
        case NET_TYPE_NLSWITCH:
            netType = tr("Local Switch");
            break;
        case NET_TYPE_NRSWITCH:
            netType = tr("Remote Switch");
            break;
    }

    QString devName = DeviceConfig::DeviceName(network_card_getdevice(net_cards_conf[i].device_num), network_card_get_internal_name(net_cards_conf[i].device_num), 1);

    auto *menu            = netMenus[i];
    auto  childs          = menu->children();
    auto *connectedAction = dynamic_cast<QAction *>(childs[netDisconnPos]);
    connectedAction->setChecked(network_is_connected(i));

    menu->setIcon(submenuIcon(QStringLiteral("network"), !network_is_connected(i)));
    menu->setTitle(tr("&NIC %1 (%2) %3").arg(QString::number(i + 1), netType, devName));
    menu->setToolTip(tr("NIC %1 (%2) %3").arg(QString::number(i + 1), netType, devName));
}

QString
MediaMenu::getMediaOpenDirectory()
{
    static bool firstCall = true;
    QString     openDirectory;

    if (open_dir_usr_path > 0 && firstCall) {
        openDirectory = QString::fromUtf8(usr_path);
        firstCall     = false;
    }

    return openDirectory;
}
