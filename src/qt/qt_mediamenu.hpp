#pragma once

#include <memory>
#include <QObject>
#include <QMap>
#include "qt_mediahistorymanager.hpp"
#include "qt_mediaplaylist.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/media.h>
#include <beige/cartridge.h>
}
class QAction;
class QIcon;
class QMenu;

class MediaMenu : public QObject {
    Q_OBJECT
public:
    MediaMenu(QWidget *parent);

    void refresh(QMenu *parentMenu);

    /* Refreshes the menus, tooltips and image history of the drives that changed (media.h); on
       UI_NOTIFY_MEDIA, on the UI thread. */
    void mediaChanged();

    /* The playlist manager (Tools menu): creates and edits playlists without loading them. */
    void managePlaylists();

    /* The keyboard shortcuts of the playlists: each kind of media has its own next and previous image, for its
       first drive with a playlist loaded. Reads them from the accelerator table, for the menus and the window. */
    void updatePlaylistShortcuts();

    static std::shared_ptr<MediaMenu> ptr;

    void cassetteNewImage();
    void cassetteSelectImage(bool wp);
    void cassetteMount(const QString &filename, bool wp);
    void cassetteMenuSelect(int slot);
    void cassetteEject();
    void cassetteUpdateMenu();

    void cartridgeSelectImage(int i);
    void cartridgeMount(int i, const QString &filename);
    void cartridgeEject(int i);
    void cartridgeMenuSelect(int index, int slot);
    void cartridgeUpdateMenu(int i);

    void floppyNewImage(int i);
    void floppySelectImage(int i, bool wp);
    void floppyMount(int i, const QString &filename, bool wp);
    void floppyEject(int i);
    void floppyMenuSelect(int index, int slot);
    void floppyExportTo86f(int i);
    void floppyUpdateMenu(int i);

    void cdromMute(int i);
    void cdromMount(int i, int dir, const QString &arg);
    void cdromMount(int i, const QString &filename);
    void cdromNewDvdRam(int i);
    void cdromEject(int i);
    void cdromReload(int index, int slot);
    void updateImageHistory(int index, int slot, ui::MediaType type);
    void clearImageHistory();
    void cdromUpdateMenu(int i);

    void rdiskNewImage(int i);
    void rdiskSelectImage(int i, bool wp);
    void rdiskMount(int i, const QString &filename, bool wp);
    void rdiskEject(int i);
    void rdiskReload(int index, int slot);
    void rdiskUpdateMenu(int i);

    void moNewImage(int i);
    void moSelectImage(int i, bool wp);
    void moMount(int i, const QString &filename, bool wp);
    void moEject(int i);
    void moReload(int index, int slot);
    void moUpdateMenu(int i);

    void tapeNewImage(int i);
    void tapeSelectImage(int i, bool wp);
    void tapeMount(int i, const QString &filename, bool wp);
    void tapeEject(int i);
    void tapeReload(int index, int slot);
    void tapeUpdateMenu(int i);

    void mdNewImage(int i);
    void mdSelectImage(int i, bool wp);
    void mdMount(int i, const QString &filename, bool wp);
    void mdEject(int i);
    void mdReload(int index, int slot);
    void mdUpdateMenu(int i);

    void nicConnect(int i);
    void nicDisconnect(int i);
    void nicUpdateMenu(int i);


private:
    QWidget *parentWidget = nullptr;

    void reportMount(media_result_t result, const media_status_t &status, const QString &capacity);
    void snapshotPaths();
    void recordHistory(media_kind_t kind, int id);
    void updateMenu(media_kind_t kind, int id);
    void addStepActions(QMenu *menu, media_kind_t kind, int id, const QIcon &icon);
    void updateStepActions(media_kind_t kind, int id);
    void stepImage(media_kind_t kind, int id, int dir);

    /* What each drive had when the history last looked; the previous image of the next change. */
    QString lastPaths[MEDIA_KIND_MAX][MEDIA_MAX_DRIVES];

    /* Playlists: the one loaded for each drive, and its entries in the drive's menu (which the status bar
       icon opens too). media_playlists holds what the configuration saves of them. */
    struct PlaylistActions {
        QAction *title    = nullptr;
        QAction *previous = nullptr;
        QAction *next     = nullptr;
        QAction *close    = nullptr;
    };
    MediaPlaylist              playlists[MEDIA_KIND_MAX][MEDIA_MAX_DRIVES];
    QMap<int, PlaylistActions> playlistActions[MEDIA_KIND_MAX];
    QAction                   *playlistShortcuts[MEDIA_KIND_MAX][2] = {}; /* Next, previous: of the window, in no menu. */

    void addPlaylistActions(QMenu *menu, media_kind_t kind, int id, const QIcon &icon);
    void playlistUpdateMenu(media_kind_t kind);
    void playlistUpdateDrive(media_kind_t kind, int id);
    int  playlistKeyDrive(media_kind_t kind) const;
    void playlistKeyStep(media_kind_t kind, int by);
    void restorePlaylists();
    void playlistNew(media_kind_t kind, int id);
    void playlistSaved(const QString &filename);
    void playlistSelect(media_kind_t kind, int id);
    void playlistLoad(media_kind_t kind, int id, const QString &filename);
    void playlistStep(media_kind_t kind, int id, int by);
    void playlistMount(media_kind_t kind, int id, int pos);
    void playlistClose(media_kind_t kind, int id);
    void playlistFollow(media_kind_t kind, int id, bool changed);

    /* The entries for the next and previous image of a set, for the drives that have them. */
    QMap<int, QAction *> nextActions[MEDIA_KIND_MAX];
    QMap<int, QAction *> previousActions[MEDIA_KIND_MAX];

    QMenu             *cassetteMenu = nullptr;
    QMap<int, QMenu *> cartridgeMenus;
    QMap<int, QMenu *> floppyMenus;
    QMap<int, QMenu *> cdromMenus;
    QMap<int, QMenu *> rdiskMenus;
    QMap<int, QMenu *> moMenus;
    QMap<int, QMenu *> tapeMenus;
    QMap<int, QMenu *> mdMenus;
    QMap<int, QMenu *> netMenus;

    QString                 getMediaOpenDirectory();
    ui::MediaHistoryManager mhm;

    const QByteArray driveLetters = QByteArrayLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ      ");

    int cassetteRecordPos;
    int cassettePlayPos;
    int cassetteRewindPos;
    int cassetteFastFwdPos;
    int cassetteEjectPos;
    int cassetteImageHistoryPos[MAX_PREV_IMAGES];

    int cartridgeEjectPos[CART_NUM];
    int cartridgeImageHistoryPos[CART_NUM][MAX_PREV_IMAGES];

    int floppyExportPos;
    int floppyEjectPos;
    int floppyImageHistoryPos[MAX_PREV_IMAGES];

    int cdromMutePos[MEDIA_MAX_DRIVES];
    int cdromEjectPos[MEDIA_MAX_DRIVES];
    int cdromImageHistoryPos[MEDIA_MAX_DRIVES][MAX_PREV_IMAGES];

    int rdiskEjectPos;
    int rdiskImageHistoryPos[MAX_PREV_IMAGES];

    int moEjectPos;
    int moImageHistoryPos[MAX_PREV_IMAGES];

    int tapeEjectPos;
    int tapeImageHistoryPos[MAX_PREV_IMAGES];
    int mdEjectPos;
    int mdImageHistoryPos[MAX_PREV_IMAGES];

    int netDisconnPos;

    friend class MachineStatus;
};
