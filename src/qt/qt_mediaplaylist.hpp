/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Playlists of removable media images, and the dialog that
 *          creates and edits them.
 *
 *          A playlist is a UTF-8 text file in the M3U format: "#EXTM3U" on
 *          the first line, then one image a line, in order, relative to
 *          the playlist's folder or absolute. "#BEIGE-MEDIA:<kind>" names
 *          the kind of drive it was made for; other lines that start with
 *          # are ignored.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef QT_MEDIAPLAYLIST_HPP
#define QT_MEDIAPLAYLIST_HPP

#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

class QComboBox;
class QListWidget;
class QPushButton;

struct MediaPlaylist {
    QString     path;    /* The playlist file, absolute. */
    QStringList items;   /* The images, absolute, in order; empty when none is loaded. */
    int         pos = 0; /* The image that is, or was last, in the drive. */

    /* Reads a playlist for a drive. Returns an empty string, or why it can't be used: it is not in the expected
       format, is for another kind of drive, or names images that don't exist. Nothing changes then. */
    QString load(const QString &filename, const QString &kind);

    /* Reads a playlist file as it is: the kind it names (empty if none), and all its images, whether or
       not they exist. Returns an empty string, or why it is not in the expected format. */
    static QString read(const QString &filename, QString &kind, QStringList &items);

    /* Writes items to a playlist file. Returns an empty string, or why it couldn't be written. */
    static QString save(const QString &filename, const QString &kind, const QStringList &items);

    /* The file dialogs' filter. */
    static QString fileFilter();
};

/* A kind of removable media, as the playlist dialog shows it. */
struct PlaylistKind {
    QString name;   /* The playlist's #BEIGE-MEDIA name. */
    QString label;  /* What the user sees. */
    QString filter; /* The Add dialog's. */
};

/* The playlist creator, which closes once the playlist is saved, or the manager, which can open playlists
   too and stays open. Neither loads what it saves. */
class PlaylistDialog : public QDialog {
    Q_OBJECT

public:
    /* The creator, for one kind of media. directory is where the file dialogs start. */
    PlaylistDialog(const PlaylistKind &kind, const QString &directory, QWidget *parent = nullptr);

    /* The manager. */
    PlaylistDialog(const QList<PlaylistKind> &kinds, const QString &directory, QWidget *parent = nullptr);

    /* The saved playlist, once the creator is accepted. */
    QString fileName() const { return savedName; }

public slots:
    void reject() override;

signals:
    /* A playlist file was written. */
    void saved(const QString &filename);

protected:
    void changeEvent(QEvent *event) override;

private slots:
    void addImages();
    void removeImages();
    void newPlaylist();
    void openPlaylist();
    bool savePlaylist();
    bool savePlaylistAs();
    void updateButtons();

private:
    PlaylistDialog(const QList<PlaylistKind> &kinds, const QString &directory, bool manager, QWidget *parent);

    void setRowColors();
    void addImage(const QString &file);
    void moveImage(int by);
    bool write(const QString &filename);
    bool keepChanges();
    void setPlaylist(const QString &filename);

    const QList<PlaylistKind> kinds;
    const bool                manager;
    QString                   directory;
    QString                   savedName; /* The playlist file being edited, empty when it has none yet. */

    QComboBox   *kindBox;
    QListWidget *list;
    QPushButton *removeButton;
    QPushButton *clearButton;
    QPushButton *upButton;
    QPushButton *downButton;
    QPushButton *saveButton;
    QPushButton *saveAsButton;
};

#endif // QT_MEDIAPLAYLIST_HPP
