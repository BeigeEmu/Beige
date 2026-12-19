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
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors.
 */
#include "qt_mediaplaylist.hpp"

#include <QAbstractItemView>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QStringBuilder>
#include <QStringDecoder>
#include <QVBoxLayout>

#include "qt_util.hpp"

static const QString playlistHeader = QStringLiteral("#EXTM3U");
static const QString playlistKind   = QStringLiteral("#BEIGE-MEDIA:");

/* Far more than any playlist: something else was picked, such as an image. */
static constexpr qint64 playlistMaxSize = 1024 * 1024;

QString
MediaPlaylist::fileFilter()
{
    return PlaylistDialog::tr("Playlists") % util::DlgFilter({ "m3u", "m3u8" }, true);
}

QString
MediaPlaylist::load(const QString &filename, const QString &kind)
{
    const QFileInfo info(filename);
    QFile           file(filename);

    if (!file.open(QIODevice::ReadOnly))
        return PlaylistDialog::tr("The playlist could not be opened: %1").arg(file.errorString());

    const QString badFormat = PlaylistDialog::tr("The file is not in the expected playlist format.") + "\n\n";

    if (file.size() > playlistMaxSize)
        return badFormat + PlaylistDialog::tr("It is too large to be a playlist.");

    QStringDecoder decoder(QStringDecoder::Utf8); /* Skips a byte order mark. */
    const QString  text = decoder(file.readAll());
    if (decoder.hasError() || text.contains(QChar(0)))
        return badFormat + PlaylistDialog::tr("It is not a UTF-8 text file.");

    QStringList lines = text.split('\n');
    for (auto &line : lines) {
        if (line.endsWith('\r'))
            line.chop(1);
    }
    if (lines.first().trimmed() != playlistHeader)
        return badFormat + PlaylistDialog::tr("Its first line is not %1.").arg(playlistHeader);

    QStringList found;
    QStringList missing;
    for (const auto &line : lines) {
        if (line.startsWith(playlistKind)) {
            const QString fileKind = line.mid(playlistKind.size()).trimmed();
            if (fileKind != kind)
                return PlaylistDialog::tr("The playlist is for another kind of drive (%1).").arg(fileKind);
        }
        if (line.startsWith('#') || line.trimmed().isEmpty())
            continue;

        const QString image = QDir::cleanPath(info.absoluteDir().absoluteFilePath(QDir::fromNativeSeparators(line)));
        if (QFileInfo::exists(image))
            found << image;
        else
            missing << QDir::toNativeSeparators(image);
    }

    if (!missing.isEmpty()) {
        constexpr int shown = 10;
        QString       names = missing.mid(0, shown).join('\n');
        if (missing.size() > shown)
            names += "\n" + PlaylistDialog::tr("… and %1 more").arg(missing.size() - shown);
        return PlaylistDialog::tr("These images of the playlist were not found:") + "\n\n" + names;
    }
    if (found.isEmpty())
        return badFormat + PlaylistDialog::tr("It lists no images.");

    path  = QDir::cleanPath(info.absoluteFilePath());
    items = found;
    pos   = 0;
    return QString();
}

QString
MediaPlaylist::save(const QString &filename, const QString &kind, const QStringList &items)
{
    const QDir dir  = QFileInfo(filename).absoluteDir();
    QString    text = playlistHeader + "\n" + playlistKind + kind + "\n";

    for (const auto &item : items) {
        /* Images in or below the playlist's folder are relative to it, so the folder can be moved. */
        QString line = dir.relativeFilePath(item);
        if (line.startsWith("../") || QDir::isAbsolutePath(line))
            line = QDir::cleanPath(item);
        else if (line.startsWith('#'))
            line.prepend("./");
        text += line + "\n";
    }

    QSaveFile        file(filename);
    const QByteArray bytes = text.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || (file.write(bytes) != bytes.size()) || !file.commit())
        return file.errorString();
    return QString();
}

PlaylistDialog::PlaylistDialog(const QString &kind, const QString &filter, const QString &directory, QWidget *parent)
    : QDialog(parent)
    , kind(kind)
    , filter(filter)
    , directory(directory)
{
    setWindowTitle(tr("New playlist"));

    list = new QListWidget(this);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->setTextElideMode(Qt::ElideMiddle);
    list->setAccessibleName(tr("Images, in order"));

    auto *addButton = new QPushButton(tr("&Add…"), this);
    removeButton    = new QPushButton(tr("&Remove"), this);
    clearButton     = new QPushButton(tr("&Clear"), this);
    upButton        = new QPushButton(tr("Move &up"), this);
    downButton      = new QPushButton(tr("Move &down"), this);

    auto *side = new QVBoxLayout;
    for (auto *button : { addButton, removeButton, clearButton, upButton, downButton }) {
        button->setAutoDefault(false);
        side->addWidget(button);
    }
    side->addStretch();

    auto *top = new QHBoxLayout;
    top->addWidget(list, 1);
    top->addLayout(side);

    auto *box  = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    saveButton = box->addButton(tr("&Save…"), QDialogButtonBox::ActionRole);
    saveButton->setDefault(true);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top, 1);
    layout->addWidget(box);
    resize(560, 340);

    connect(addButton, &QPushButton::clicked, this, &PlaylistDialog::addImages);
    connect(removeButton, &QPushButton::clicked, this, &PlaylistDialog::removeImages);
    connect(clearButton, &QPushButton::clicked, this, [this] {
        list->clear();
        updateButtons();
    });
    connect(upButton, &QPushButton::clicked, this, [this] { moveImage(-1); });
    connect(downButton, &QPushButton::clicked, this, [this] { moveImage(1); });
    connect(saveButton, &QPushButton::clicked, this, &PlaylistDialog::savePlaylist);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(list, &QListWidget::itemSelectionChanged, this, &PlaylistDialog::updateButtons);
    updateButtons();
}

void
PlaylistDialog::updateButtons()
{
    const auto selected = list->selectedItems();
    const int  row      = (selected.size() == 1) ? list->row(selected.first()) : -1;

    removeButton->setEnabled(!selected.isEmpty());
    clearButton->setEnabled(list->count() > 0);
    upButton->setEnabled(row > 0);
    downButton->setEnabled((row >= 0) && (row < (list->count() - 1)));
    saveButton->setEnabled(list->count() > 0);
}

void
PlaylistDialog::addImages()
{
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Add images"), directory, filter);

    if (files.isEmpty())
        return;
    for (const auto &file : files) {
        auto *item = new QListWidgetItem(QDir::toNativeSeparators(file), list);
        item->setToolTip(item->text());
    }
    directory = QFileInfo(files.first()).absolutePath();
    list->setCurrentRow(list->count() - 1);
    updateButtons();
}

void
PlaylistDialog::removeImages()
{
    qDeleteAll(list->selectedItems());
    updateButtons();
}

void
PlaylistDialog::moveImage(int by)
{
    const auto selected = list->selectedItems();
    if (selected.size() != 1)
        return;

    const int row = list->row(selected.first());
    const int to  = row + by;
    if ((to < 0) || (to >= list->count()))
        return;

    list->insertItem(to, list->takeItem(row));
    list->setCurrentRow(to);
    updateButtons();
}

void
PlaylistDialog::savePlaylist()
{
    QFileDialog dialog(this, tr("Save playlist"), directory, MediaPlaylist::fileFilter());
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("m3u");
    if ((dialog.exec() != QDialog::Accepted) || dialog.selectedFiles().isEmpty())
        return;

    QStringList items;
    for (int i = 0; i < list->count(); i++)
        items << QDir::fromNativeSeparators(list->item(i)->text());

    const QString filename = dialog.selectedFiles().first();
    const QString error    = MediaPlaylist::save(filename, kind, items);
    if (!error.isEmpty()) {
        QMessageBox::critical(this, tr("Unable to save the playlist"), error);
        return;
    }

    savedName = filename;
    accept();
}
