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
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors.
 */
#include "qt_mediaplaylist.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPalette>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QStringBuilder>
#include <QStringDecoder>
#include <QStyle>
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
MediaPlaylist::read(const QString &filename, QString &kind, QStringList &items)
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

    kind.clear();
    items.clear();
    for (const auto &line : lines) {
        if (line.startsWith(playlistKind))
            kind = line.mid(playlistKind.size()).trimmed();
        if (line.startsWith('#') || line.trimmed().isEmpty())
            continue;
        items << QDir::cleanPath(info.absoluteDir().absoluteFilePath(QDir::fromNativeSeparators(line)));
    }
    if (items.isEmpty())
        return badFormat + PlaylistDialog::tr("It lists no images.");
    return QString();
}

/* Names the images of a playlist that don't exist. Empty when all do. */
static QString
missingImages(const QStringList &items)
{
    constexpr int shown = 10;
    QStringList   missing;

    for (const auto &image : items) {
        if (!QFileInfo::exists(image))
            missing << QDir::toNativeSeparators(image);
    }
    if (missing.isEmpty())
        return QString();

    QString names = missing.mid(0, shown).join('\n');
    if (missing.size() > shown)
        names += "\n" + PlaylistDialog::tr("… and %1 more").arg(missing.size() - shown);
    return PlaylistDialog::tr("These images of the playlist were not found:") + "\n\n" + names;
}

QString
MediaPlaylist::load(const QString &filename, const QString &kind)
{
    QString     fileKind;
    QStringList found;
    QString     error = read(filename, fileKind, found);

    if (error.isEmpty() && !fileKind.isEmpty() && (fileKind != kind))
        error = PlaylistDialog::tr("The playlist is for another kind of drive (%1).").arg(fileKind);
    if (error.isEmpty())
        error = missingImages(found);
    if (!error.isEmpty())
        return error;

    path  = QDir::cleanPath(QFileInfo(filename).absoluteFilePath());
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

PlaylistDialog::PlaylistDialog(const PlaylistKind &kind, const QString &directory, QWidget *parent)
    : PlaylistDialog({ kind }, directory, false, parent)
{
}

PlaylistDialog::PlaylistDialog(const QList<PlaylistKind> &kinds, const QString &directory, QWidget *parent)
    : PlaylistDialog(kinds, directory, true, parent)
{
}

PlaylistDialog::PlaylistDialog(const QList<PlaylistKind> &kinds, const QString &directory, bool manager, QWidget *parent)
    : QDialog(parent)
    , kinds(kinds)
    , manager(manager)
    , directory(directory)
{
    auto *layout = new QVBoxLayout(this);

    /* The manager's top row: the kind of media, and the playlist files. */
    kindBox = new QComboBox(this);
    for (const auto &kind : kinds)
        kindBox->addItem(kind.label);
    if (manager) {
        auto *label      = new QLabel(tr("&Media:"), this);
        auto *newButton  = new QPushButton(tr("&New"), this);
        auto *openButton = new QPushButton(tr("&Open…"), this);
        auto *row        = new QHBoxLayout;
        label->setBuddy(kindBox);
        row->addWidget(label);
        row->addWidget(kindBox, 1);
        for (auto *button : { newButton, openButton }) {
            button->setAutoDefault(false);
            row->addWidget(button);
        }
        layout->addLayout(row);
        connect(newButton, &QPushButton::clicked, this, &PlaylistDialog::newPlaylist);
        connect(openButton, &QPushButton::clicked, this, &PlaylistDialog::openPlaylist);
        connect(kindBox, &QComboBox::currentIndexChanged, this, [this] {
            if (list->count() > 0)
                setWindowModified(true);
        });
    } else
        kindBox->hide();

    list = new QListWidget(this);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->setTextElideMode(Qt::ElideMiddle);
    list->setAccessibleName(tr("Images, in order"));
    list->setAlternatingRowColors(true);
    setRowColors();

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

    auto *box    = new QDialogButtonBox(manager ? QDialogButtonBox::Close : QDialogButtonBox::Cancel, this);
    saveButton   = box->addButton(manager ? tr("&Save") : tr("&Save…"), QDialogButtonBox::ActionRole);
    saveAsButton = manager ? box->addButton(tr("Sa&ve as…"), QDialogButtonBox::ActionRole) : nullptr;
    saveButton->setDefault(true);

    layout->addLayout(top, 1);
    layout->addWidget(box);
    resize(560, 340);

    connect(addButton, &QPushButton::clicked, this, &PlaylistDialog::addImages);
    connect(removeButton, &QPushButton::clicked, this, &PlaylistDialog::removeImages);
    connect(clearButton, &QPushButton::clicked, this, [this] {
        list->clear();
        setWindowModified(true);
        updateButtons();
    });
    connect(upButton, &QPushButton::clicked, this, [this] { moveImage(-1); });
    connect(downButton, &QPushButton::clicked, this, [this] { moveImage(1); });
    connect(saveButton, &QPushButton::clicked, this, &PlaylistDialog::savePlaylist);
    if (manager)
        connect(saveAsButton, &QPushButton::clicked, this, &PlaylistDialog::savePlaylistAs);
    connect(box, &QDialogButtonBox::rejected, this, &PlaylistDialog::reject);
    connect(list, &QListWidget::itemSelectionChanged, this, &PlaylistDialog::updateButtons);
    setPlaylist(QString());
}

/* Every other row in a colour that is easy to tell from the list's: the styles' own alternate colour is
   barely visible in most of them. An eighth of the way to the text's colour leaves the text readable. */
void
PlaylistDialog::setRowColors()
{
    const QPalette app  = QApplication::palette(list);
    const QColor   base = app.color(QPalette::Active, QPalette::Base);
    const QColor   text = app.color(QPalette::Active, QPalette::Text);
    const auto     mix  = [](int from, int to) { return from + (to - from) / 8; };

    /* Only the roles set here are the list's own, the rest keeps following the application. */
    QPalette palette;
    palette.setColor(QPalette::AlternateBase, QColor(mix(base.red(), text.red()), mix(base.green(), text.green()), mix(base.blue(), text.blue())));
    /* In a window that isn't the active one, some styles show the selection in a gray much like the other rows'. */
    for (const auto role : { QPalette::Highlight, QPalette::HighlightedText })
        palette.setColor(QPalette::Inactive, role, app.color(QPalette::Active, role));
    list->setPalette(palette);
}

/* Light or dark mode, or the style, changed while the window is open. */
void
PlaylistDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if ((event->type() == QEvent::PaletteChange) || (event->type() == QEvent::StyleChange))
        setRowColors();
}

/* The playlist in the list is the file's, just read or written, or a new one without a file. */
void
PlaylistDialog::setPlaylist(const QString &filename)
{
    savedName = filename;
    if (!filename.isEmpty())
        directory = QFileInfo(filename).absolutePath();

    if (!manager)
        setWindowTitle(tr("New playlist"));
    else if (filename.isEmpty())
        setWindowTitle(tr("Playlist manager") + "[*]");
    else
        setWindowTitle(tr("Playlist manager") + " - " + QFileInfo(filename).fileName().replace("[*]", "[*][*]") + "[*]");
    setWindowModified(false);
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
    if (manager)
        saveAsButton->setEnabled(list->count() > 0);
}

/* Adds an image at the end of the list; one that doesn't exist is marked. */
void
PlaylistDialog::addImage(const QString &file)
{
    auto *item = new QListWidgetItem(QDir::toNativeSeparators(file), list);

    item->setToolTip(item->text());
    if (!QFileInfo::exists(file)) {
        item->setIcon(style()->standardIcon(QStyle::SP_MessageBoxWarning));
        item->setToolTip(tr("The image was not found:") + "\n" + item->text());
    }
}

void
PlaylistDialog::addImages()
{
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Add images"), directory, kinds.at(kindBox->currentIndex()).filter);

    if (files.isEmpty())
        return;
    for (const auto &file : files)
        addImage(file);
    directory = QFileInfo(files.first()).absolutePath();
    list->setCurrentRow(list->count() - 1);
    setWindowModified(true);
    updateButtons();
}

void
PlaylistDialog::removeImages()
{
    qDeleteAll(list->selectedItems());
    setWindowModified(true);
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
    setWindowModified(true);
    updateButtons();
}

/* Before the list is replaced or closed: offers to save what was changed. False to leave it as it is. */
bool
PlaylistDialog::keepChanges()
{
    if (!manager || !isWindowModified())
        return true;

    /* An emptied list can't be saved: a playlist has at least one image. */
    const bool canSave = list->count() > 0;
    if (!canSave && savedName.isEmpty())
        return true;

    const auto answer = QMessageBox::warning(this, tr("Playlist manager"), tr("The playlist has unsaved changes."),
                                             (canSave ? QMessageBox::Save : QMessageBox::NoButton) | QMessageBox::Discard | QMessageBox::Cancel,
                                             canSave ? QMessageBox::Save : QMessageBox::Cancel);
    if (answer == QMessageBox::Save)
        return savePlaylist();
    return answer == QMessageBox::Discard;
}

void
PlaylistDialog::reject()
{
    if (keepChanges())
        QDialog::reject();
}

void
PlaylistDialog::newPlaylist()
{
    if (!keepChanges())
        return;
    list->clear();
    setPlaylist(QString());
}

/* Opens a playlist to edit it. Images that don't exist are shown, marked, so that they can be replaced. */
void
PlaylistDialog::openPlaylist()
{
    if (!keepChanges())
        return;

    const QString filename = QFileDialog::getOpenFileName(this, tr("Open playlist"), directory, MediaPlaylist::fileFilter());
    if (filename.isEmpty())
        return;

    QString     kind;
    QStringList items;
    QString     error = MediaPlaylist::read(filename, kind, items);
    int         index = kindBox->currentIndex(); /* A playlist that names no kind. */
    if (error.isEmpty() && !kind.isEmpty()) {
        for (index = kinds.size() - 1; (index >= 0) && (kinds.at(index).name != kind); index--)
            ;
        if (index < 0)
            error = tr("The playlist is for another kind of drive (%1).").arg(kind);
    }
    if (!error.isEmpty()) {
        QMessageBox::critical(this, tr("Unable to load the playlist"), QDir::toNativeSeparators(filename) + "\n\n" + error);
        return;
    }

    {
        const QSignalBlocker blocker(kindBox);
        kindBox->setCurrentIndex(index);
    }
    list->clear();
    for (const auto &item : items)
        addImage(item);
    setPlaylist(filename);

    const QString missing = missingImages(items);
    if (!missing.isEmpty())
        QMessageBox::warning(this, tr("Playlist manager"), missing);
}

/* Saves to the playlist's own file, if it has one. */
bool
PlaylistDialog::savePlaylist()
{
    return savedName.isEmpty() ? savePlaylistAs() : write(savedName);
}

bool
PlaylistDialog::savePlaylistAs()
{
    QFileDialog dialog(this, tr("Save playlist"), directory, MediaPlaylist::fileFilter());
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("m3u");
    if (!savedName.isEmpty())
        dialog.selectFile(QFileInfo(savedName).fileName());
    if ((dialog.exec() != QDialog::Accepted) || dialog.selectedFiles().isEmpty())
        return false;
    return write(dialog.selectedFiles().first());
}

bool
PlaylistDialog::write(const QString &filename)
{
    QStringList items;
    for (int i = 0; i < list->count(); i++)
        items << QDir::fromNativeSeparators(list->item(i)->text());

    const QString error = MediaPlaylist::save(filename, kinds.at(kindBox->currentIndex()).name, items);
    if (!error.isEmpty()) {
        QMessageBox::critical(this, tr("Unable to save the playlist"), error);
        return false;
    }

    setPlaylist(filename);
    emit saved(filename);
    if (!manager)
        accept();
    return true;
}
