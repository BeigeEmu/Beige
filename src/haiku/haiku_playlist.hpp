/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: media playlists and the window that makes
 *          and edits them, like Qt's qt_mediaplaylist.cpp. The files are the
 *          same: "#EXTM3U", "#BEIGE-MEDIA:<kind>", then one image a line.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_PLAYLIST_HPP
#define HAIKU_PLAYLIST_HPP

#include <string>
#include <vector>

class BWindow;

/* A kind of drive, as the dialog shows it. */
struct PlaylistKind {
    std::string              name;     /* "#BEIGE-MEDIA" name */
    std::string              label;    /* in the list of kinds */
    std::vector<std::string> patterns; /* its images (ImageRefFilter) */
};

/* The functions return an empty string, or why it did not work. */
struct MediaPlaylist {
    std::string              path;
    std::vector<std::string> items;
    int                      pos = 0;

    std::string        Load(const std::string &filename, const std::string &kind);
    static std::string Read(const std::string &filename, std::string *kind, std::vector<std::string> *items);
    static std::string Save(const std::string &filename, const std::string &kind,
                            const std::vector<std::string> &items);
};

/* Whether two paths name the same file. */
bool haiku_same_file(const std::string &a, const std::string &b);

/* Makes a playlist of one kind; returns its file, empty on Cancel. */
std::string haiku_playlist_new(BWindow *parent, const PlaylistKind &kind, const std::string &directory);

/* The playlist manager; returns the files written. */
std::vector<std::string> haiku_playlist_manager(BWindow *parent, const std::vector<PlaylistKind> &kinds,
                                                const std::string &directory);

#endif
