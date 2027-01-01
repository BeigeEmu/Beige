/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the New / Existing hard disk dialog
 *          (qt_harddiskdialog.cpp) and the generic hard disk's identity
 *          dialog.
 *
 *          A new image is written by a thread of its own, which reports
 *          its progress to the dialog's status bar.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Alert.h>
#include <Button.h>
#include <CheckBox.h>
#include <Entry.h>
#include <FilePanel.h>
#include <LayoutBuilder.h>
#include <Menu.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <Path.h>
#include <StatusBar.h>
#include <StringView.h>
#include <TextControl.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <string>
#include <vector>

#include "haiku_dialogs.hpp"
#include "haiku_harddiskdialog.hpp"
#include "haiku_harddrive_common.hpp"
#include "haiku_settings_common.hpp"

/* The core headers are not self-contained: keep this order (as in Qt). */
extern "C" {
#include <beige/beige.h>
#include <beige/machine.h>
#include <beige/hdd.h>
#include <beige/plat.h>
#include <beige/qcow2.h>
}

enum : uint32 {
    MSG_HD_FILE_TEXT   = 'hdft', /* the file name was edited */
    MSG_HD_FILE_DONE   = 'hdfi', /* ... and left (Enter, focus) */
    MSG_HD_BROWSE      = 'hdbr',
    MSG_HD_FILE_OPEN   = 'hdfo', /* open panel: an existing image */
    MSG_HD_FILE_SAVE   = 'hdfs', /* save panel: a new image */
    MSG_HD_PARENT_OPEN = 'hdpa', /* open panel: a differencing image's parent */
    MSG_HD_RELINK_OPEN = 'hdrl', /* open panel: where a QCOW2 image's parent went */
    MSG_HD_CHANNEL     = 'hdch',
    MSG_HD_SPEED       = 'hdsp',
    MSG_HD_CYLINDERS   = 'hdcy',
    MSG_HD_HEADS       = 'hdhd',
    MSG_HD_SECTORS     = 'hdsc',
    MSG_HD_SIZE        = 'hdsz',
    MSG_HD_TYPE        = 'hdty',
    MSG_HD_BUS         = 'hdbs',
    MSG_HD_FORMAT      = 'hdfm',
    MSG_HD_OK          = 'hdok',
    MSG_HD_CANCEL      = 'hdcn',
    MSG_HD_PROGRESS    = 'hdpg',
    MSG_HD_CREATED     = 'hddn',

    MSG_ID_OK          = 'hiok',
    MSG_ID_CANCEL      = 'hicn',
};

/* The format pop-up, in Qt's order. */
static const struct {
    int         format;
    const char *name;
} formats[] = {
    { IMG_FMT_RAW,         "Raw image (.img)"                    },
    { IMG_FMT_HDI,         "HDI image (.hdi)"                    },
    { IMG_FMT_HDX,         "HDX image (.hdx)"                    },
    { IMG_FMT_VHD_FIXED,   "Fixed-size VHD (.vhd)"               },
    { IMG_FMT_VHD_DYNAMIC, "Dynamic-size VHD (.vhd)"             },
    { IMG_FMT_VHD_DIFF,    "Differencing VHD (.vhd)"             },
    { IMG_FMT_QCOW2,       "QCOW2 image (.qcow2)"                },
    { IMG_FMT_QCOW2_DIFF,  "Differencing QCOW2 image (.qcow2)"   },
};

/* The parent decides the geometry of these. */
static bool
is_differencing(int format)
{
    return (format == IMG_FMT_VHD_DIFF) || (format == IMG_FMT_QCOW2_DIFF);
}

static bool
is_qcow2(int format)
{
    return (format == IMG_FMT_QCOW2) || (format == IMG_FMT_QCOW2_DIFF);
}

static const int DEFAULT_DISK_FORMAT = IMG_FMT_VHD_DYNAMIC;

/* Table entries 0 .. HDD_TABLE_COUNT - 1 are the presets; then the two custom entries. */
static const int TYPE_CUSTOM       = HDD_TABLE_COUNT;
static const int TYPE_CUSTOM_LARGE = HDD_TABLE_COUNT + 1;

/* --------------------------------------------------------- ModalDialog */

ModalDialog::ModalDialog(const char *title, BWindow *parent)
    : BWindow(BRect(0, 0, 100, 100), title, B_TITLED_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL,
              B_NOT_ZOOMABLE | B_NOT_RESIZABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS | B_CLOSE_ON_ESCAPE)
    , parent(parent)
    , done_sem(-1)
    , accepted(false)
{
    haiku_set_modal_parent(this, parent);
}

/* Like BAlert::Go(): wait for Done(), keeping the parent window drawn. */
bool
ModalDialog::Go()
{
    done_sem = create_sem(0, "modal dialog");
    accepted = false;

    if (Lock()) {
        ResizeToPreferred();
        if (parent != nullptr)
            CenterIn(parent->Frame());
        Unlock();
    }
    Show();

    status_t err;
    do {
        err = acquire_sem_etc(done_sem, 1, B_RELATIVE_TIMEOUT, 50000);
        if ((err == B_TIMED_OUT) && (parent != nullptr))
            parent->UpdateIfNeeded();
    } while ((err == B_TIMED_OUT) || (err == B_INTERRUPTED));

    delete_sem(done_sem);
    done_sem = -1;
    return accepted;
}

void
ModalDialog::Dismiss()
{
    if (Lock())
        Quit();
}

void
ModalDialog::Done(bool accept)
{
    if (done_sem < 0)
        return;
    accepted = accept;
    Hide();
    release_sem(done_sem);
}

/* The close box is Cancel; Dismiss() closes the window. */
bool
ModalDialog::QuitRequested()
{
    Done(false);
    return false;
}

/* ------------------------------------------------------- image creation */

/* What the creation thread gets. */
struct CreateJob {
    HarddiskDialog           *dialog;
    std::string               file_name;
    std::string               parent;
    hdd_image_create_params_t params;
};

static void
create_progress(int percent, void *priv)
{
    static_cast<HarddiskDialog *>(priv)->Progress(percent);
}

/* The core writes the image; its result and the geometry it settled on go
   back to the dialog. */
int32
HarddiskDialog::CreateThread(void *data)
{
    CreateJob *job = static_cast<CreateJob *>(data);
    BMessage   done(MSG_HD_CREATED);

    done.AddInt32("result", hdd_image_create(&job->params));
    done.AddInt32("cylinders", job->params.cylinders);
    done.AddInt32("heads", job->params.heads);
    done.AddInt32("sectors", job->params.spt);

    BMessenger(job->dialog).SendMessage(&done);
    delete job;
    return 0;
}

/* ------------------------------------------------------ HarddiskDialog */

static BTextControl *
number_field(const char *name, const char *label, uint32 what)
{
    BTextControl *field = new BTextControl(name, label, "", nullptr);
    field->SetModificationMessage(new BMessage(what));
    field->SetExplicitMinSize(BSize(be_plain_font->StringWidth("0000000") + 10, B_SIZE_UNSET));
    for (int c = 0; c < 256; c++) {
        if ((c < '0') || (c > '9'))
            field->TextView()->DisallowChar(c);
    }
    return field;
}

static void
error_alert(const char *title, const char *text)
{
    BAlert *alert = new BAlert(title, text, "OK", nullptr, nullptr, B_WIDTH_AS_USUAL, B_STOP_ALERT);
    alert->Go();
}

static void
info_alert(const char *title, const char *text)
{
    BAlert *alert = new BAlert(title, text, "OK", nullptr, nullptr, B_WIDTH_AS_USUAL, B_INFO_ALERT);
    alert->Go();
}

static bool
yes_no_alert(const char *title, const char *text)
{
    BAlert *alert = new BAlert(title, text, "No", "Yes", nullptr, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
    alert->SetShortcut(0, B_ESCAPE);
    return alert->Go() == 1;
}

static const char *const write_failed = "Failed to write the disk image. Make sure the file is being saved to a writable directory.";
static const char *const read_failed  = "Failed to read the disk image. Make sure the file exists and is readable.";

HarddiskDialog::HarddiskDialog(BWindow *parent, bool existing, const DiskBusTracking &tracking)
    : ModalDialog(existing ? "Add Existing Hard Disk" : "Add New Hard Disk", parent)
    , existing(existing)
    , tracking(tracking)
    , panel(nullptr)
    , parent_panel(nullptr)
    , cylinders(0)
    , heads(0)
    , sectors(0)
    , max_cylinders(0)
    , max_heads(0)
    , max_sectors(0)
    , file_ok(false)
    , busy(false)
    , last_progress(-1)
    , block_size_kind(-1)
    , existing_sector_size(512)
    , default_format_after_sasi(false)
{
    file_name = new BTextControl("file_name", "File name:", "", new BMessage(MSG_HD_FILE_DONE));
    file_name->SetModificationMessage(new BMessage(MSG_HD_FILE_TEXT));
    file_name->SetExplicitMinSize(BSize(260, B_SIZE_UNSET));
    browse = new BButton("browse", "Browse…", new BMessage(MSG_HD_BROWSE));

    cylinders_text = number_field("cylinders", "Cylinders:", MSG_HD_CYLINDERS);
    heads_text     = number_field("heads", "Heads:", MSG_HD_HEADS);
    sectors_text   = number_field("sectors", "Sectors:", MSG_HD_SECTORS);
    size_text      = number_field("size", "Size (MB):", MSG_HD_SIZE);
    sector_size_text = number_field("sector_size", "Sector size:", MSG_SETTINGS_IGNORE);
    sector_size_text->SetEnabled(false);

    type       = new Choice("type", "Type:", MSG_HD_TYPE);
    bus        = new Choice("bus", "Bus:", MSG_HD_BUS);
    channel    = new Choice("channel", "Channel:", MSG_HD_CHANNEL);
    speed      = new Choice("speed", "Model:", MSG_HD_SPEED);
    format     = new Choice("format", "Image Format:", MSG_HD_FORMAT);
    block_size = new Choice("block_size", "Block Size:", MSG_SETTINGS_IGNORE);

    geometry_note = new BStringView("geometry_note", "");

    progress = new BStatusBar("progress");
    progress->SetMaxValue(100);

    ok     = new BButton("ok", "OK", new BMessage(MSG_HD_OK));
    cancel = new BButton("cancel", "Cancel", new BMessage(MSG_HD_CANCEL));

    BLayoutBuilder::Group<>(this, B_VERTICAL)
        .SetInsets(B_USE_WINDOW_SPACING)
        .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
            .AddTextControl(file_name, 0, 0, B_ALIGN_HORIZONTAL_UNSET, 1, 5)
            .Add(browse, 6, 0)
            .AddTextControl(cylinders_text, 0, 1)
            .AddTextControl(heads_text, 2, 1)
            .AddTextControl(sectors_text, 4, 1)
            .AddTextControl(sector_size_text, 4, 6)
            .AddTextControl(size_text, 0, 2)
            .AddMenuField(type->field, 2, 2, B_ALIGN_HORIZONTAL_UNSET, 1, 4)
            .AddMenuField(bus->field, 0, 3, B_ALIGN_HORIZONTAL_UNSET, 1, 3)
            .AddMenuField(channel->field, 4, 3, B_ALIGN_HORIZONTAL_UNSET, 1, 2)
            .AddMenuField(speed->field, 0, 4, B_ALIGN_HORIZONTAL_UNSET, 1, 6)
            .AddMenuField(format->field, 0, 5, B_ALIGN_HORIZONTAL_UNSET, 1, 6)
            .AddMenuField(block_size->field, 0, 6, B_ALIGN_HORIZONTAL_UNSET, 1, 3)
        .End()
        .Add(geometry_note)
        .Add(progress)
        .AddGlue()
        .AddGroup(B_HORIZONTAL)
            .AddGlue()
            .Add(cancel)
            .Add(ok)
        .End();

    SetDefaultButton(ok);

    for (const auto &entry : formats)
        format->Add(entry.name, entry.format);
    format->Select(DEFAULT_DISK_FORMAT);
    FillBlockSizes(false);

    for (int i = 0; i < TYPE_CUSTOM; i++) {
        char           text[128];
        const uint64_t size = ((uint64_t) hdd_table[i][0]) * hdd_table[i][1] * hdd_table[i][2];
        snprintf(text, sizeof(text), "%u MB (CHS: %u, %u, %u)", (unsigned) (size >> 11), hdd_table[i][0], hdd_table[i][1], hdd_table[i][2]);
        type->Add(text, i);
    }
    type->Add("Custom…", TYPE_CUSTOM);
    type->Add("Custom (large)…", TYPE_CUSTOM_LARGE);

    Harddrives::PopulateBuses(bus);
    bus->Select(HDD_BUS_IDE);

    /* The first preset, as Qt's line edits start (the type pop-up shows it). */
    cylinders = hdd_table[0][0];
    heads     = hdd_table[0][1];
    sectors   = hdd_table[0][2];
    type->Select(0);
    BusChanged();
    SetGeometryText();

    progress->Hide();
    ok->SetEnabled(false);

    if (existing) {
        EnableGeometry(false);
        format->field->Hide();
        block_size->field->Hide();
    } else
        FormatChanged();
}

HarddiskDialog::~HarddiskDialog()
{
    delete panel;
    delete parent_panel;
    delete type;
    delete bus;
    delete channel;
    delete speed;
    delete format;
    delete block_size;
}

uint8
HarddiskDialog::Bus() const
{
    return (uint8) bus->Value(HDD_BUS_IDE);
}

uint8
HarddiskDialog::Channel() const
{
    return (uint8) channel->Value(0);
}

std::string
HarddiskDialog::FileName() const
{
    return file_name->Text();
}

uint32
HarddiskDialog::Speed() const
{
    return (uint32) speed->Value(0);
}

int
HarddiskDialog::Format() const
{
    return format->Value(DEFAULT_DISK_FORMAT);
}

void
HarddiskDialog::SetFormat(int fmt)
{
    format->Select(fmt);
    FormatChanged();
}

/* A new HDI for the SASI bus of a PC-98 (the PC-9801-27) has 256-byte
   sectors; everything else has 512-byte ones. */
uint32
HarddiskDialog::SectorSize() const
{
    if (existing)
        return existing_sector_size;
    return (IS_ARCH(SettingsPage::CurrentMachine(), MACHINE_PC98) && (Bus() == HDD_BUS_SASI) && (Format() == IMG_FMT_HDI)) ? 256
                                                                                                                             : 512;
}

void
HarddiskDialog::ShowSectorSize()
{
    sector_size_text->SetText(std::to_string(SectorSize()).c_str());
}

/* The block sizes of a VHD, or the cluster sizes of a QCOW2 image. */
void
HarddiskDialog::FillBlockSizes(bool qcow2)
{
    if (block_size_kind == (qcow2 ? 1 : 0))
        return;
    block_size_kind = qcow2 ? 1 : 0;

    block_size->Clear();
    if (qcow2) {
        block_size->field->SetLabel("Cluster size:");
        for (uint32 size = 4096; size <= QCOW2_MAX_CLUSTER_SIZE; size <<= 1) {
            char text[32];
            if (size >= (1U << 20))
                snprintf(text, sizeof(text), "%u MiB", (unsigned) (size >> 20));
            else
                snprintf(text, sizeof(text), "%u KiB", (unsigned) (size >> 10));
            block_size->Add(text, size);
        }
        block_size->Select(QCOW2_DEFAULT_CLUSTER_SIZE);
    } else {
        block_size->field->SetLabel("Block Size:");
        block_size->Add("Large blocks (2 MB)", HDD_VHD_BLOCK_LARGE);
        block_size->Add("Small blocks (512 KB)", HDD_VHD_BLOCK_SMALL);
        block_size->Select(HDD_VHD_BLOCK_LARGE);
    }
}

void
HarddiskDialog::Progress(int percent)
{
    if (percent == last_progress)
        return;
    last_progress = percent;

    BMessage msg(MSG_HD_PROGRESS);
    msg.AddInt32("percent", percent);
    PostMessage(&msg);
}

void
HarddiskDialog::EnableGeometry(bool enabled)
{
    cylinders_text->SetEnabled(enabled);
    heads_text->SetEnabled(enabled);
    sectors_text->SetEnabled(enabled);
    size_text->SetEnabled(enabled);
    type->SetEnabled(enabled);
}

void
HarddiskDialog::SetGeometryText()
{
    cylinders_text->SetText(std::to_string(cylinders).c_str());
    heads_text->SetText(std::to_string(heads).c_str());
    sectors_text->SetText(std::to_string(sectors).c_str());
    RecalcSize();
}

/* SASI geometries are just below their nominal size in MiB: 5 MB would
   show as 4. */
uint32
HarddiskDialog::ShownMiB() const
{
    const uint32 sector_size = SectorSize();
    const uint64 size        = (uint64) cylinders * heads * sectors * sector_size;
    return (uint32) (((!existing && (sector_size == 256)) ? (size + 0xfffff) : size) >> 20);
}

void
HarddiskDialog::RecalcSize()
{
    if (!existing && is_differencing(Format()))
        return;
    size_text->SetText(std::to_string(ShownMiB()).c_str());
}

void
HarddiskDialog::RecalcSelection()
{
    int selection = TYPE_CUSTOM;
    for (int i = 0; i < TYPE_CUSTOM; i++) {
        if ((cylinders == hdd_table[i][0]) && (heads == hdd_table[i][1]) && (sectors == hdd_table[i][2]))
            selection = i;
    }
    if ((selection == TYPE_CUSTOM) && (heads == 16) && (sectors == 63))
        selection = TYPE_CUSTOM_LARGE;
    type->Select(selection);
}

/* Qt's checkAndAdjust*(): clamp to what the bus takes. */
void
HarddiskDialog::CheckAndAdjust()
{
    bool changed = false;
    if (cylinders > max_cylinders) {
        cylinders = max_cylinders;
        cylinders_text->SetText(std::to_string(cylinders).c_str());
        changed = true;
    }
    if (heads > max_heads) {
        heads = max_heads;
        heads_text->SetText(std::to_string(heads).c_str());
        changed = true;
    }
    if (sectors > max_sectors) {
        sectors = max_sectors;
        sectors_text->SetText(std::to_string(sectors).c_str());
        changed = true;
    }
    if (changed) {
        RecalcSize();
        RecalcSelection();
    }
}

void
HarddiskDialog::BusChanged()
{
    const int b = bus->Value(HDD_BUS_IDE);

    switch (b) {
        case HDD_BUS_MFM:
            max_sectors   = 26; /* 17 for MFM, 26 for RLL. */
            max_heads     = 15;
            max_cylinders = 2047;
            break;
        case HDD_BUS_SASI:
            if (existing) {
                /* 256-byte images with alternate cylinders, or 512-byte HDI
                   and NHD images that the core imports. */
                max_sectors   = 255;
                max_heads     = 255;
                max_cylinders = 266305;
            } else if (!IS_ARCH(SettingsPage::CurrentMachine(), MACHINE_PC98)) {
                /* The Mindset: 512-byte sectors, 17 to the track. Start with
                   the 10 MB drive, the smallest its cartridge knows. */
                max_sectors   = 17;
                max_heads     = 8;
                max_cylinders = 1024;
                cylinders     = 306;
                heads         = 4;
                sectors       = 17;
                if (!is_differencing(Format()))
                    SetGeometryText();
                RecalcSelection();
            } else {
                max_sectors   = 33;
                max_heads     = 8;
                max_cylinders = 665;
                /* New PC-9801-27 media start with its 5 MB geometry, as an
                   HDI, which other emulators read as well. */
                cylinders = 153;
                heads     = 4;
                sectors   = 33;
                type->Select(TYPE_CUSTOM);
                if (Format() == DEFAULT_DISK_FORMAT) {
                    SetFormat(IMG_FMT_HDI);
                    default_format_after_sasi = true;
                } else if (!is_differencing(Format()))
                    SetGeometryText();
            }
            break;
        case HDD_BUS_XTA:
            max_sectors   = 63;
            max_heads     = 16;
            max_cylinders = 1023;
            break;
        case HDD_BUS_ESDI:
            max_sectors   = 99; /* ESDI drives usually had 32 to 43 sectors per track. */
            max_heads     = 16;
            max_cylinders = 266305;
            break;
        case HDD_BUS_IDE:
        case HDD_BUS_LPT:
        case HDD_BUS_ATAPI:
        case HDD_BUS_SCSI:
            max_sectors   = 255;
            max_heads     = 255;
            max_cylinders = 266305;
            break;
        default:
            max_sectors = max_heads = max_cylinders = 0;
            break;
    }

    if (existing || !is_differencing(Format()))
        CheckAndAdjust();
    if (!existing && (b != HDD_BUS_SASI) && default_format_after_sasi)
        SetFormat(DEFAULT_DISK_FORMAT);
    else
        RecalcSize();

    Harddrives::PopulateBusChannels(channel, b, tracking);

    ShowSectorSize();

    const uint8 next = tracking.NextFree(b);
    channel->Select((next == CHANNEL_NONE) ? 0 : next);
    RefreshSpeeds();
    UpdateOk();
}

/* The models that go on the bus, and on SCSI with the channel's controller;
   the one chosen stays if it is among them. */
void
HarddiskDialog::RefreshSpeeds()
{
    const int32 previous = speed->Value(0);
    Harddrives::PopulateSpeeds(speed, Bus(), Channel());
    speed->Select(speed->Has(previous) ? previous : 0);
}

void
HarddiskDialog::FormatChanged()
{
    const int  index = Format();
    const bool qcow2 = is_qcow2(index);

    default_format_after_sasi = false;
    if (is_differencing(index)) {
        /* The geometry is the parent's. */
        EnableGeometry(false);
        cylinders_text->SetText("(N/A)");
        heads_text->SetText("(N/A)");
        sectors_text->SetText("(N/A)");
        size_text->SetText("(N/A)");
    } else {
        EnableGeometry(true);
        SetGeometryText();
    }

    const bool blocks = qcow2 || (index == IMG_FMT_VHD_DYNAMIC) || (index == IMG_FMT_VHD_DIFF);
    if (blocks)
        FillBlockSizes(qcow2);
    settings_set_visible(block_size->field, blocks);
    ShowSectorSize();
}

void
HarddiskDialog::UpdateOk()
{
    const bool has_name = file_name->Text()[0] != '\0';
    /* A channel in use, or that the controller cannot use, can't be taken. */
    BMenuItem *item = channel->field->Menu()->FindMarked();
    ok->SetEnabled(!busy && has_name && (!existing || file_ok) && (item != nullptr) && item->IsEnabled());
}

void
HarddiskDialog::SetBusy(bool on)
{
    busy = on;
    file_name->SetEnabled(!on);
    browse->SetEnabled(!on);
    bus->SetEnabled(!on);
    channel->SetEnabled(!on);
    speed->SetEnabled(!on);
    format->SetEnabled(!on);
    block_size->SetEnabled(!on);
    cancel->SetEnabled(!on);
    if (on) {
        EnableGeometry(false);
        progress->Reset();
        progress->SetMaxValue(100);
        if (progress->IsHidden())
            progress->Show();
    } else {
        if (!progress->IsHidden())
            progress->Hide();
        if (!is_differencing(Format()))
            EnableGeometry(true);
        /* Restore what the pop-ups' own rules say (one item: disabled). */
        bus->Select(bus->Value(HDD_BUS_IDE));
        channel->Select(channel->Value(0));
        speed->Select(speed->Value(0));
        format->Select(format->Value(DEFAULT_DISK_FORMAT));
        block_size->Select(block_size->Value(HDD_VHD_BLOCK_LARGE));
    }
    UpdateOk();
}

void
HarddiskDialog::Browse()
{
    entry_ref dir;
    const bool has_dir = (get_ref_for_path(usr_path, &dir) == B_OK);

    if (panel == nullptr) {
        BMessenger target(this);
        if (existing)
            panel = new BFilePanel(B_OPEN_PANEL, &target, has_dir ? &dir : nullptr, B_FILE_NODE, false,
                                   new BMessage(MSG_HD_FILE_OPEN), nullptr, true, true);
        else
            panel = new BFilePanel(B_SAVE_PANEL, &target, has_dir ? &dir : nullptr, B_FILE_NODE, false,
                                   new BMessage(MSG_HD_FILE_SAVE), nullptr, true, true);
        if (panel->Window()->Lock()) {
            panel->Window()->SetTitle(existing ? "Open hard disk image" : "Create hard disk image");
            panel->Window()->Unlock();
        }
    }
    panel->Show();
}

/* Qt's onExistingFileSelected(): read the image's geometry. With precheck
   (the name was typed), a file that cannot be read says nothing. */
void
HarddiskDialog::ExistingFileSelected(const std::string &name, bool precheck)
{
    file_ok = false;
    geometry_note->SetText("");
    UpdateOk();
    if (name.empty())
        return;

    std::string      path = name;
    hdd_image_info_t info;
    memset(&info, 0, sizeof(info));
    int res = hdd_image_probe(path.c_str(), &info);

    if (res == HDD_IMAGE_ERR_VHD_TIMESTAMP) {
        if (!yes_no_alert("Parent and child disk timestamps do not match",
                          "Parent and child disk timestamps do not match. This could mean that the parent image was "
                          "modified after the differencing image was created.\n\nIt can also happen if the image files "
                          "were moved or copied, or by a bug in the program that created this disk.\n\nDo you want to "
                          "fix the timestamps?"))
            return;
        if (hdd_image_fix_vhd_timestamp(path.c_str()) != HDD_IMAGE_OK) {
            error_alert("Error", "Could not fix VHD timestamp.");
            return;
        }
        res = hdd_image_probe(path.c_str(), &info);
    }

    /* A QCOW2 image whose parent is not where it says: offer to point it at
       the parent's new place (MSG_HD_RELINK_OPEN goes on from there). */
    if ((res == HDD_IMAGE_ERR_BACKING) && !precheck) {
        char        stored[1280] = "";
        std::string text         = "The parent image of this QCOW2 image was not found:\n";
        hdd_image_qcow2_backing_name(path.c_str(), stored, sizeof(stored));
        text += std::string(stored) + "\n\nDo you want to locate it?";
        if (yes_no_alert("Parent image not found", text.c_str())) {
            relink_image = path;
            AskParent(MSG_HD_RELINK_OPEN, "Select the parent image");
        } else
            error_alert("Unable to read file", "The parent image of this disk image cannot be read.");
        return;
    }

    if (res != HDD_IMAGE_OK) {
        if ((res == HDD_IMAGE_ERR_UNSUPPORTED) || (res == HDD_IMAGE_ERR_TRUNCATED))
            error_alert("Unsupported disk image", "Invalid disk image header or unsupported sector size.");
        else if (precheck)
            return;
        else if (plat_is_block_device(path.c_str()))
            error_alert("Unable to read device", "Could not determine block device size. Make sure you have permission to access this device.");
        else
            error_alert("Unable to read file", read_failed);
        return;
    }

    if (info.is_block_device && ((info.spt > max_sectors) || (info.heads > max_heads) || (info.cylinders > max_cylinders))) {
        error_alert("Device too large", "Block device is too large to be used as a hard disk.");
        return;
    }

    /* 256-byte sectors are a SASI disk's. */
    if ((info.sector_size == 256) && ((info.type == HDD_IMAGE_HDI) || (info.type == HDD_IMAGE_NHD))
        && (Bus() != HDD_BUS_SASI)) {
        bus->Select(HDD_BUS_SASI);
        BusChanged();
    }
    if ((info.spt == 0) || (info.heads == 0) || (info.cylinders == 0) || (info.spt > max_sectors) || (info.heads > max_heads)
        || (info.cylinders > max_cylinders)) {
        error_alert("Unable to read file", read_failed);
        return;
    }

    cylinders            = info.cylinders;
    heads                = info.heads;
    sectors              = info.spt;
    existing_sector_size = info.sector_size ? info.sector_size : 512;
    ShowSectorSize();
    SetGeometryText();
    RecalcSelection();
    EnableGeometry(true);
    if (info.chs_guessed)
        geometry_note->SetText("This image does not store its geometry, so the values above are a guess from its size.\n"
                               "If the disk does not start, enter the values it was made with.");
    file_ok = true;
    UpdateOk();
}

void
HarddiskDialog::AskParent(uint32 what, const char *title)
{
    BMessage message(what);

    if (parent_panel == nullptr) {
        BMessenger target(this);
        entry_ref  dir;
        const bool has_dir = (get_ref_for_path(usr_path, &dir) == B_OK);
        parent_panel       = new BFilePanel(B_OPEN_PANEL, &target, has_dir ? &dir : nullptr, B_FILE_NODE, false, &message, nullptr,
                                            true, true);
    } else
        parent_panel->SetMessage(&message);
    if (parent_panel->Window()->Lock()) {
        parent_panel->Window()->SetTitle(title);
        parent_panel->Window()->Unlock();
    }
    parent_panel->Show();
}

void
HarddiskDialog::Accept()
{
    if (busy)
        return;

    if (existing) {
        if ((cylinders == 0) || (heads == 0) || (sectors == 0))
            return;
        Done(true);
        return;
    }

    if (is_differencing(Format())) {
        /* The parent first. */
        AskParent(MSG_HD_PARENT_OPEN, (Format() == IMG_FMT_VHD_DIFF) ? "Select the parent VHD" : "Select the parent image");
        return;
    }

    CreateNewFile("");
}

/* Qt's onCreateNewFile(), with the writing done by CreateThread(). */
void
HarddiskDialog::CreateNewFile(const std::string &vhd_parent)
{
    std::string name = file_name->Text();
    if (name.empty())
        return;

    /* A block device is used as it is, like an existing disk. */
    if (plat_is_block_device(&name[0])) {
        hdd_image_info_t info;
        memset(&info, 0, sizeof(info));
        if (hdd_image_probe(name.c_str(), &info) != HDD_IMAGE_OK) {
            error_alert("Unable to read device", "Could not determine block device size. Make sure you have permission to access this device.");
            return;
        }
        if (info.cylinders > max_cylinders) {
            error_alert("Device too large", "Block device is too large to be used as a hard disk.");
            return;
        }
        const uint64 size = info.size_bytes;
        cylinders         = info.cylinders;
        heads             = info.heads;
        sectors           = info.spt;
        SetGeometryText();

        char text[2048];
        snprintf(text, sizeof(text), "Detected block device: %s\nSize: %llu MB\nGeometry (CHS): %u, %u, %u",
                 name.c_str(), (unsigned long long) (size >> 20), (unsigned) cylinders, (unsigned) heads, (unsigned) sectors);
        info_alert("Block device detected", text);
        Done(true);
        return;
    }

    const int    img_format  = Format();
    const uint32 sector_size = SectorSize();

    const uint64 size = (uint64) cylinders * heads * sectors * sector_size;
    if (!is_differencing(img_format) && (size == 0))
        return;
    if (!is_differencing(img_format) && (size > 0x1FFFFFFE00LL)) {
        error_alert("Disk image too large", "Disk images cannot be larger than 127 GB.");
        return;
    }
    if ((img_format == IMG_FMT_HDI) && (size >= 0x100000000LL)) {
        error_alert("Disk image too large", "HDI disk images cannot be larger than 4 GB.");
        return;
    }

    const char *suffix = nullptr;
    switch (img_format) {
        case IMG_FMT_HDI:
            suffix = "hdi";
            break;
        case IMG_FMT_HDX:
            suffix = "hdx";
            break;
        case IMG_FMT_VHD_FIXED:
        case IMG_FMT_VHD_DYNAMIC:
        case IMG_FMT_VHD_DIFF:
            suffix = "vhd";
            break;
        case IMG_FMT_QCOW2:
        case IMG_FMT_QCOW2_DIFF:
            suffix = "qcow2";
            break;
        default:
            break;
    }
    if (suffix != nullptr) {
        const size_t dot   = name.rfind('.');
        const size_t slash = name.rfind('/');
        const bool   has   = (dot != std::string::npos) && ((slash == std::string::npos) || (dot > slash)) &&
                             !strcasecmp(name.c_str() + dot + 1, suffix);
        if (!has)
            name += std::string(".") + suffix;
    }
    if (name[0] != '/')
        name = std::string(usr_path) + name;
    file_name->SetText(name.c_str());

    FILE *fp = plat_fopen(name.c_str(), "rb");
    if (fp != nullptr) {
        fclose(fp);
        if (!yes_no_alert("Disk image file already exists", "The selected file will be overwritten. Are you sure you want to use it?"))
            return;
    }

    CreateJob *job = new CreateJob;
    job->dialog    = this;
    job->file_name = name;
    job->parent    = vhd_parent;

    hdd_image_create_params_t &params = job->params;
    memset(&params, 0, sizeof(params));
    params.path          = job->file_name.c_str();
    params.format        = img_format;
    params.cylinders     = cylinders;
    params.heads         = heads;
    params.spt           = sectors;
    params.sector_size   = sector_size;
    params.vhd_blocksize = HDD_VHD_BLOCK_LARGE;
    if (is_qcow2(img_format)) {
        params.qcow2_cluster_size = block_size->Value(QCOW2_DEFAULT_CLUSTER_SIZE);
    } else if (block_size_kind == 0)
        params.vhd_blocksize = block_size->Value(HDD_VHD_BLOCK_LARGE);
    params.vhd_parent = job->parent.empty() ? nullptr : job->parent.c_str();
    if ((img_format == IMG_FMT_RAW) || (img_format == IMG_FMT_HDI) || (img_format == IMG_FMT_HDX)
        || (img_format == IMG_FMT_VHD_FIXED)) {
        params.progress_cb   = create_progress;
        params.progress_priv = this;
    }

    last_progress = -1;
    SetBusy(true);

    const thread_id thread = spawn_thread(CreateThread, "hard disk image", B_NORMAL_PRIORITY, job);
    if ((thread < 0) || (resume_thread(thread) != B_OK)) {
        delete job;
        SetBusy(false);
        error_alert("Unable to write file", write_failed);
    }
}

void
HarddiskDialog::CreationDone(BMessage *message)
{
    SetBusy(false);

    const int res = message->GetInt32("result", HDD_IMAGE_ERR_IO);
    const int fmt = Format();
    if (res != HDD_IMAGE_OK) {
        if (res == HDD_IMAGE_ERR_TOO_LARGE)
            error_alert("Disk image too large", (fmt == IMG_FMT_HDI) ? "HDI disk images cannot be larger than 4 GB."
                                                                     : "Disk images cannot be larger than 127 GB.");
        else if ((fmt == IMG_FMT_QCOW2_DIFF) && (res == HDD_IMAGE_ERR_UNSUPPORTED))
            error_alert("Unsupported parent image", "A differencing QCOW2 image needs a QCOW2, VHD or raw parent image.");
        else if ((fmt == IMG_FMT_QCOW2_DIFF) && (res == HDD_IMAGE_ERR_OPEN))
            error_alert("Unable to read file", "Failed to read the parent image. Make sure the file exists and is readable.");
        else
            error_alert("Unable to write file", write_failed);
        return;
    }

    if ((fmt == IMG_FMT_VHD_FIXED) || (fmt == IMG_FMT_VHD_DYNAMIC) || is_differencing(fmt)) {
        cylinders = message->GetInt32("cylinders", 0);
        heads     = message->GetInt32("heads", 0);
        sectors   = message->GetInt32("sectors", 0);
    }
    if (!is_differencing(fmt)) {
        SetGeometryText();
        info_alert("Disk image created", "The disk image has been successfully created.\n\nRemember to partition and format the newly-created drive.");
    }

    Done(true);
}

/* Not while an image is being written: its thread uses the dialog. */
bool
HarddiskDialog::QuitRequested()
{
    if (busy)
        return false;
    return ModalDialog::QuitRequested();
}

void
HarddiskDialog::MessageReceived(BMessage *message)
{
    const bool diff = !existing && is_differencing(Format());

    switch (message->what) {
        case MSG_HD_FILE_TEXT:
            if (existing)
                file_ok = false;
            UpdateOk();
            break;

        case MSG_HD_FILE_DONE:
            if (existing && !file_ok)
                ExistingFileSelected(file_name->Text(), true);
            break;

        case MSG_HD_BROWSE:
            Browse();
            break;

        case MSG_HD_FILE_OPEN:
            {
                entry_ref ref;
                BPath     path;
                if ((message->FindRef("refs", &ref) == B_OK) && (path.SetTo(&ref) == B_OK)) {
                    file_name->SetText(path.Path());
                    ExistingFileSelected(path.Path(), false);
                }
                break;
            }

        case MSG_HD_FILE_SAVE:
            {
                entry_ref   dir;
                const char *leaf = nullptr;
                BPath       path;
                if ((message->FindRef("directory", &dir) == B_OK) && (message->FindString("name", &leaf) == B_OK) &&
                    (path.SetTo(&dir) == B_OK) && (path.Append(leaf) == B_OK)) {
                    file_name->SetText(path.Path());
                    /* The extension picks the format, as Qt's file filter does. */
                    const char *dot = strrchr(leaf, '.');
                    int         fmt = -1;
                    if (dot != nullptr) {
                        if (!strcasecmp(dot, ".img"))
                            fmt = IMG_FMT_RAW;
                        else if (!strcasecmp(dot, ".hdi"))
                            fmt = IMG_FMT_HDI;
                        else if (!strcasecmp(dot, ".hdx"))
                            fmt = IMG_FMT_HDX;
                        else if (!strcasecmp(dot, ".vhd") && ((Format() < IMG_FMT_VHD_FIXED) || is_qcow2(Format())))
                            fmt = DEFAULT_DISK_FORMAT;
                        else if (!strcasecmp(dot, ".qcow2") && !is_qcow2(Format()))
                            fmt = IMG_FMT_QCOW2;
                    }
                    if ((fmt >= 0) && (fmt != Format()))
                        SetFormat(fmt);
                    UpdateOk();
                }
                break;
            }

        case MSG_HD_PARENT_OPEN:
            {
                entry_ref ref;
                BPath     path;
                if ((message->FindRef("refs", &ref) == B_OK) && (path.SetTo(&ref) == B_OK))
                    CreateNewFile(path.Path());
                break;
            }

        case MSG_HD_RELINK_OPEN:
            {
                entry_ref ref;
                BPath     path;
                if (relink_image.empty() || (message->FindRef("refs", &ref) != B_OK) || (path.SetTo(&ref) != B_OK))
                    break;
                const std::string image = relink_image;
                relink_image.clear();
                const int res = hdd_image_qcow2_relink(image.c_str(), path.Path());
                if (res != HDD_IMAGE_OK)
                    error_alert("Unable to write file", (res == HDD_IMAGE_ERR_UNSUPPORTED)
                                                            ? "A QCOW2 image needs a QCOW2, VHD or raw parent image."
                                                            : "Could not change the parent image.");
                else
                    ExistingFileSelected(image, false);
                break;
            }

        case MSG_HD_CHANNEL:
            RefreshSpeeds();
            UpdateOk();
            break;

        case MSG_HD_SPEED:
            {
                /* A new disk takes the model's geometry, if it has one. */
                const int preset = speed->Value(0);
                if (existing || busy || (hdd_preset_get_tracks(preset) == 0))
                    break;
                cylinders = hdd_preset_get_tracks(preset);
                heads     = hdd_preset_get_hpc(preset);
                sectors   = hdd_preset_get_spt(preset);
                if (!diff)
                    SetGeometryText();
                CheckAndAdjust();
                RecalcSelection();
                break;
            }

        /* Typed geometry. Setting a field's text also reports it as
           modified, later: what the fields already hold is ignored. */
        case MSG_HD_CYLINDERS:
        case MSG_HD_HEADS:
        case MSG_HD_SECTORS:
            {
                if (busy || diff)
                    break;
                BTextControl *field = (message->what == MSG_HD_CYLINDERS) ? cylinders_text : (message->what == MSG_HD_HEADS) ? heads_text
                                                                                                                              : sectors_text;
                uint32       *value = (message->what == MSG_HD_CYLINDERS) ? &cylinders : (message->what == MSG_HD_HEADS) ? &heads
                                                                                                                         : &sectors;
                const uint32  typed = (uint32) strtoul(field->Text(), nullptr, 10);
                if (typed == *value)
                    break;
                *value = typed;
                CheckAndAdjust();
                RecalcSize();
                RecalcSelection();
                break;
            }

        case MSG_HD_SIZE:
            {
                if (busy || diff)
                    break;
                const uint32 typed = (uint32) std::min(strtoull(size_text->Text(), nullptr, 10), 0xffffffffULL);
                if (typed == ShownMiB())
                    break;
                /* hdd_image_calc_chs() keeps to what a VHD can hold. Rounding
                   to whole cylinders loses less than 2 MiB and leaves the size
                   as typed; a disk cut to a limit shows its real size. */
                if (!existing && (SectorSize() == 256)) {
                    /* The PC-9801-27's BIOS offers 5, 10, 15, 20, 30 and
                       40 MB. */
                    cylinders = (typed <= 5) ? 153 : ((typed <= 20) ? 310 : 615);
                    heads     = (typed <= 10) ? 4 : (((typed <= 15) || ((typed > 20) && (typed <= 30))) ? 6 : 8);
                    sectors   = 33;
                } else
                    hdd_image_calc_chs(&cylinders, &heads, &sectors, typed);
                cylinders_text->SetText(std::to_string(cylinders).c_str());
                heads_text->SetText(std::to_string(heads).c_str());
                sectors_text->SetText(std::to_string(sectors).c_str());
                RecalcSelection();
                if ((cylinders > max_cylinders) || (heads > max_heads) || (sectors > max_sectors))
                    CheckAndAdjust();
                else if (((uint64) typed << 20) >= ((uint64) cylinders * heads * sectors * SectorSize() + (2u << 20)))
                    RecalcSize();
                break;
            }

        case MSG_HD_TYPE:
            {
                const int index = message->GetInt32("value", TYPE_CUSTOM);
                if ((index >= 0) && (index < TYPE_CUSTOM)) {
                    cylinders = hdd_table[index][0];
                    heads     = hdd_table[index][1];
                    sectors   = hdd_table[index][2];
                    SetGeometryText();
                } else if (index == TYPE_CUSTOM_LARGE) {
                    heads   = 16;
                    sectors = 63;
                    SetGeometryText();
                }
                CheckAndAdjust();
                break;
            }

        case MSG_HD_BUS:
            BusChanged();
            break;

        case MSG_HD_FORMAT:
            FormatChanged();
            break;

        case MSG_HD_OK:
            Accept();
            break;

        case MSG_HD_CANCEL:
            if (!busy)
                Done(false);
            break;

        case MSG_HD_PROGRESS:
            {
                const float value = (float) message->GetInt32("percent", 0);
                progress->Update(value - progress->CurrentValue());
                break;
            }

        case MSG_HD_CREATED:
            CreationDone(message);
            break;

        case B_CANCEL: /* a file panel closed */
        case MSG_SETTINGS_IGNORE:
            break;

        default:
            ModalDialog::MessageReceived(message);
            break;
    }
}

/* ----------------------------------------------------- identity dialog */

namespace {

class IdentityDialog : public ModalDialog {
public:
    IdentityDialog(BWindow *parent, const char *vendor, const char *model, const char *version, bool force_nec)
        : ModalDialog("[Generic HDD] Device Configuration", parent)
    {
        vendor_text  = new BTextControl("vendor", "Brand:", vendor, nullptr);
        /* A PC-98 SCSI controller that takes only NEC drives. */
        vendor_text->SetEnabled(!force_nec);
        model_text   = new BTextControl("model", "Model:", model, nullptr);
        version_text = new BTextControl("version", "Revision:", version, nullptr);
        vendor_text->TextView()->SetMaxBytes(8);
        model_text->TextView()->SetMaxBytes(40);
        version_text->TextView()->SetMaxBytes(4);
        model_text->SetExplicitMinSize(BSize(280, B_SIZE_UNSET));

        BButton *ok     = new BButton("ok", "OK", new BMessage(MSG_ID_OK));
        BButton *cancel = new BButton("cancel", "Cancel", new BMessage(MSG_ID_CANCEL));

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddTextControl(vendor_text, 0, 0)
                .AddTextControl(model_text, 0, 1)
                .AddTextControl(version_text, 0, 2)
            .End()
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(cancel)
                .Add(ok)
            .End();
        SetDefaultButton(ok);
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_ID_OK:
                Done(true);
                break;
            case MSG_ID_CANCEL:
                Done(false);
                break;
            default:
                ModalDialog::MessageReceived(message);
                break;
        }
    }

    BTextControl *vendor_text;
    BTextControl *model_text;
    BTextControl *version_text;
};

}

bool
harddisk_identity_dialog(BWindow *parent, char *vendor, char *model, char *version, bool force_nec)
{
    IdentityDialog *dialog   = new IdentityDialog(parent, force_nec ? "NEC" : vendor, model, version, force_nec);
    const bool      accepted = dialog->Go();

    if (accepted && dialog->Lock()) {
        snprintf(vendor, 9, "%s", dialog->vendor_text->Text());
        snprintf(model, 41, "%s", dialog->model_text->Text());
        snprintf(version, 5, "%s", dialog->version_text->Text());
        dialog->Unlock();
    }
    dialog->Dismiss();
    return accepted;
}
