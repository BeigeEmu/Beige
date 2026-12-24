#ifndef QT_ICONINDICATORS_HPP
#define QT_ICONINDICATORS_HPP

#include <QPixmap>
#include <QIcon>
#include <QString>

enum IconIndicator {
    None,
    Active,
    WriteActive,
    ReadWriteActive,
    Disabled,
    WriteProtected,
    WriteProtectedActive,
    New,
    Browse,
    WriteProtectedBrowse,
    Export,
    Eject,
    Play,
    Pause,
    PlayActive,
    PauseActive,
    Record,
    RecordWriteActive
};

QPixmap getIconWithIndicator(const QIcon &icon, const QSize &size, QIcon::Mode iconMode, IconIndicator indicator);

enum class MediaIcon {
    Drive,
    Image,
    Folder,
    Host,
    Playlist,
    Unmute
};

/* The medium is the name of its icon file, such as "cdrom". Beige: the others
   are files too ("cdrom_folder"), drawn by tools/icons/make_icons.py; the
   Haiku frontend uses the same ones. */
QIcon getMediaIcon(const QString &medium, MediaIcon icon);

#endif
