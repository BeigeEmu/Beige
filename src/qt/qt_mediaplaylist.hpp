/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Playlists of removable media images, and the dialog that
 *          creates them.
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
#include <QString>
#include <QStringList>

class QListWidget;
class QPushButton;

struct MediaPlaylist {
    QString     path;    /* The playlist file, absolute. */
    QStringList items;   /* The images, absolute, in order; empty when none is loaded. */
    int         pos = 0; /* The image that is, or was last, in the drive. */

    /* Reads a playlist. Returns an empty string, or why it can't be used: it is not in the expected
       format, is for another kind of drive, or names images that don't exist. Nothing changes then. */
    QString load(const QString &filename, const QString &kind);

    /* Writes items to a playlist file. Returns an empty string, or why it couldn't be written. */
    static QString save(const QString &filename, const QString &kind, const QStringList &items);

    /* The file dialogs' filter. */
    static QString fileFilter();
};

class PlaylistDialog : public QDialog {
    Q_OBJECT

public:
    /* kind is the playlist's #BEIGE-MEDIA name; filter and directory are the Add dialog's. */
    PlaylistDialog(const QString &kind, const QString &filter, const QString &directory, QWidget *parent = nullptr);

    /* The saved playlist, once the dialog is accepted. */
    QString fileName() const { return savedName; }

private slots:
    void addImages();
    void removeImages();
    void savePlaylist();
    void updateButtons();

private:
    void moveImage(int by);

    QString kind;
    QString filter;
    QString directory;
    QString savedName;

    QListWidget *list;
    QPushButton *removeButton;
    QPushButton *clearButton;
    QPushButton *upButton;
    QPushButton *downButton;
    QPushButton *saveButton;
};

#endif // QT_MEDIAPLAYLIST_HPP
