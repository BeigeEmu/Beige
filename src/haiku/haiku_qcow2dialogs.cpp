/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the bitmaps of a QCOW2 hard disk, and
 *          merging it into its parent image (Qt: qt_qcow2dialogs.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Button.h>
#include <CheckBox.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <PopUpMenu.h>
#include <ScrollView.h>
#include <String.h>
#include <TextControl.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "haiku_modalwindow.hpp"
#include "haiku_qcow2dialogs.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/hdc_ide.h>
#include <beige/hdd.h>
#include <beige/qcow2.h>
#include "haiku_runctl.hpp"
}

/* Runs an operation on a loaded disk's image with the CPU thread parked.
   An IDE read it handed to the channel's read thread may still be inside
   the image, so that is waited for (its result is dropped; the CPU thread
   reads again when it needs it). The image is looked up only then, in case
   it went away meanwhile. */
template <typename F>
static int
with_image(int id, F operation)
{
    runctl_sync_pause();
    ide_wait_for_async_reads();

    qcow2_t  *q      = hdd_image_get_qcow2(static_cast<uint8_t>(id));
    const int result = q ? operation(q) : QCOW2_ERR_INVALID_PARAM;

    runctl_sync_resume();
    return result;
}

static std::string
size_text(uint64_t bytes)
{
    return (bytes >= (1u << 20)) ? std::to_string(bytes >> 20) + " MiB" : std::to_string(bytes >> 10) + " KiB";
}

void
haiku_qcow2_merge_into_parent(int id)
{
    qcow2_t *q = hdd_image_get_qcow2(static_cast<uint8_t>(id));
    if ((q == nullptr) || (qcow2_get_backing_path(q) == nullptr))
        return;

    static const char *const title  = "Merge into parent image";
    const std::string        number = std::to_string(id + 1);
    if (haiku_question(title,
                       "Everything written to hard disk " + number + " goes into its parent image:\n"
                           + qcow2_get_backing_path(q)
                           + "\n\nOther disk images made on top of that parent will no longer read correctly. Hard disk "
                           + number + " keeps reading the same data. Continue?",
                       "No", "Yes")
        != 1)
        return;

    const int result = with_image(id, [](qcow2_t *image) { return qcow2_commit(image); });
    if (result == QCOW2_OK)
        haiku_message(title, "The disk was merged into its parent image.", B_INFO_ALERT);
    else
        haiku_message(title, qcow2_strerror(result), B_STOP_ALERT);
}

enum : uint32 {
    MSG_QB_ADD      = 'qbad',
    MSG_QB_REMOVE   = 'qbrm',
    MSG_QB_TOGGLE   = 'qbtg',
    MSG_QB_CLEAR    = 'qbcl',
    MSG_QB_MERGE    = 'qbmg',
    MSG_QB_SELECTED = 'qbsl',
    MSG_QB_OK       = 'qbok',
};

/* ---------------------------------------------------------- add, merge */

class AddBitmapWindow : public ModalWindow {
public:
    AddBitmapWindow(BWindow *parent, std::string *name_out, uint64_t *granularity_out, bool *enabled_out)
        : ModalWindow(parent, "Add bitmap")
        , name_out(name_out)
        , granularity_out(granularity_out)
        , enabled_out(enabled_out)
        , name(new BTextControl("name", "Name:", "", nullptr))
        , granularity(new BPopUpMenu("granularity"))
        , enabled(new BCheckBox("enabled", "Record writes from now on", nullptr))
    {
        granularity->AddItem(new BMenuItem("Cluster size", nullptr));
        for (uint64_t g = 4096; g <= (64u << 20); g <<= 1)
            granularity->AddItem(new BMenuItem(size_text(g).c_str(), nullptr));
        granularity->ItemAt(0)->SetMarked(true);
        enabled->SetValue(B_CONTROL_ON);
        name->TextView()->SetExplicitMinSize(BSize(220, B_SIZE_UNSET));

        BMenuField *field = new BMenuField("granularity", "Granularity:", granularity);
        BButton    *ok    = new BButton("ok", "OK", new BMessage(MSG_QB_OK));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .Add(name->CreateLabelLayoutItem(), 0, 0)
                .Add(name->CreateTextViewLayoutItem(), 1, 0)
                .Add(field->CreateLabelLayoutItem(), 0, 1)
                .Add(field->CreateMenuBarLayoutItem(), 1, 1)
                .Add(enabled, 0, 2, 2)
            .End()
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(B_QUIT_REQUESTED)))
                .Add(ok)
            .End();
        SetDefaultButton(ok);
        name->MakeFocus(true);
    }

    void MessageReceived(BMessage *message) override
    {
        if (message->what != MSG_QB_OK) {
            ModalWindow::MessageReceived(message);
            return;
        }
        const int32 index = granularity->IndexOf(granularity->FindMarked());
        *name_out         = name->Text();
        *granularity_out  = (index > 0) ? (uint64_t) 4096 << (index - 1) : 0;
        *enabled_out      = enabled->Value() == B_CONTROL_ON;
        Quit();
    }

private:
    std::string  *name_out;
    uint64_t     *granularity_out;
    bool         *enabled_out;
    BTextControl *name;
    BPopUpMenu   *granularity;
    BCheckBox    *enabled;
};

class PickBitmapWindow : public ModalWindow {
public:
    PickBitmapWindow(BWindow *parent, const std::string &source, const std::vector<std::string> &others, std::string *out)
        : ModalWindow(parent, "Merge bitmap")
        , out(out)
        , names(new BPopUpMenu("names"))
    {
        for (const std::string &other : others)
            names->AddItem(new BMenuItem(other.c_str(), nullptr));
        names->ItemAt(0)->SetMarked(true);

        BButton *ok = new BButton("ok", "OK", new BMessage(MSG_QB_OK));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(new BMenuField("names", ("Add the bits of \"" + source + "\" to:").c_str(), names))
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(B_QUIT_REQUESTED)))
                .Add(ok)
            .End();
        SetDefaultButton(ok);
    }

    void MessageReceived(BMessage *message) override
    {
        if (message->what != MSG_QB_OK) {
            ModalWindow::MessageReceived(message);
            return;
        }
        *out = names->FindMarked()->Label();
        Quit();
    }

private:
    std::string *out;
    BPopUpMenu  *names;
};

/* ------------------------------------------------------------- bitmaps */

/* Where each column starts, in parts of the width; the last is the end. */
static const float column_at[] = { 0.0f, 0.36f, 0.54f, 0.77f, 1.0f };

static void
draw_columns(BView *view, BRect frame, const std::string (&text)[4])
{
    font_height fh;
    view->GetFontHeight(&fh);
    const float baseline = floorf(frame.top + (frame.Height() + fh.ascent - fh.descent) / 2);
    for (int i = 0; i < 4; i++) {
        BString shown(text[i].c_str());
        view->TruncateString(&shown, B_TRUNCATE_END, (column_at[i + 1] - column_at[i]) * frame.Width() - 8);
        view->DrawString(shown.String(), BPoint(frame.left + 4 + column_at[i] * frame.Width(), baseline));
    }
}

class BitmapItem : public BListItem {
public:
    std::string text[4]; /* name, granularity, state, marked as written */
    bool        enabled = false;

    void DrawItem(BView *owner, BRect frame, bool) override
    {
        owner->SetLowColor(ui_color(IsSelected() ? B_LIST_SELECTED_BACKGROUND_COLOR : B_LIST_BACKGROUND_COLOR));
        owner->FillRect(frame, B_SOLID_LOW);
        owner->SetHighColor(ui_color(IsSelected() ? B_LIST_SELECTED_ITEM_TEXT_COLOR : B_LIST_ITEM_TEXT_COLOR));
        draw_columns(owner, frame, text);
    }

    void Update(BView *owner, const BFont *font) override
    {
        BListItem::Update(owner, font);
        font_height fh;
        font->GetHeight(&fh);
        SetHeight(ceilf(fh.ascent + fh.descent + fh.leading) + 6);
    }
};

class BitmapHeader : public BView {
public:
    BitmapHeader()
        : BView("header", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE)
    {
        SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
        font_height fh;
        be_plain_font->GetHeight(&fh);
        const float height = ceilf(fh.ascent + fh.descent + fh.leading) + 6;
        SetExplicitMinSize(BSize(B_SIZE_UNSET, height));
        SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, height));
    }

    void Draw(BRect) override
    {
        static const std::string titles[4] = { "Name", "Granularity", "State", "Marked as written" };
        BRect                    frame     = Bounds();
        frame.right -= B_V_SCROLL_BAR_WIDTH + 2;
        SetLowUIColor(B_PANEL_BACKGROUND_COLOR);
        SetHighUIColor(B_PANEL_TEXT_COLOR);
        draw_columns(this, frame, titles);
    }
};

class BitmapWindow : public ModalWindow {
public:
    BitmapWindow(BWindow *parent, int id)
        : ModalWindow(parent, "", B_NOT_ZOOMABLE)
        , id(id)
    {
        const char *slash = strrchr(hdd[id].fn, '/');
        SetTitle(("Bitmaps of hard disk " + std::to_string(id + 1) + ": " + (slash ? slash + 1 : hdd[id].fn)).c_str());

        table = new BListView("bitmaps");
        table->SetSelectionMessage(new BMessage(MSG_QB_SELECTED));
        BScrollView *scroll = new BScrollView("scroll", table, 0, false, true);
        scroll->SetExplicitMinSize(BSize(580, 220));

        BButton *add = new BButton("add", "Add" B_UTF8_ELLIPSIS, new BMessage(MSG_QB_ADD));
        remove       = new BButton("remove", "Remove", new BMessage(MSG_QB_REMOVE));
        toggle       = new BButton("toggle", "Disable", new BMessage(MSG_QB_TOGGLE));
        clear        = new BButton("clear", "Clear", new BMessage(MSG_QB_CLEAR));
        merge        = new BButton("merge", "Merge into" B_UTF8_ELLIPSIS, new BMessage(MSG_QB_MERGE));

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .AddGroup(B_VERTICAL, 0)
                .Add(new BitmapHeader())
                .Add(scroll, 1)
            .End()
            .AddGroup(B_HORIZONTAL)
                .Add(add)
                .Add(remove)
                .Add(toggle)
                .Add(clear)
                .Add(merge)
                .AddGlue()
                .Add(new BButton("close", "Close", new BMessage(B_QUIT_REQUESTED)))
            .End();

        add->SetEnabled((hdd_image_get_qcow2(static_cast<uint8_t>(id)) != nullptr)
                        && !hdd_image_is_read_only(static_cast<uint8_t>(id)));
        Refresh();
    }

    ~BitmapWindow() override { Clear(); }

    void MessageReceived(BMessage *message) override
    {
        const BitmapItem *item = Item(Selected());
        const int32       row  = Selected();
        const std::string name = (item != nullptr) ? item->text[0] : std::string();

        switch (message->what) {
            case MSG_QB_SELECTED:
                UpdateButtons();
                break;

            case MSG_QB_ADD:
                {
                    std::string added;
                    uint64_t    granularity = 0;
                    bool        on          = true;
                    (new AddBitmapWindow(this, &added, &granularity, &on))->Go();
                    if (added.empty())
                        break;
                    Run([&](qcow2_t *q) { return qcow2_bitmap_add(q, added.c_str(), granularity, on ? 1 : 0); });
                    break;
                }

            case MSG_QB_REMOVE:
                if ((row < 0) || (haiku_question("Remove bitmap", "Remove bitmap \"" + name + "\"?", "No", "Yes") != 1))
                    break;
                Run([&](qcow2_t *q) { return qcow2_bitmap_remove(q, name.c_str()); });
                break;

            case MSG_QB_TOGGLE:
                if (row >= 0) {
                    const int on = item->enabled ? 0 : 1;
                    Run([&](qcow2_t *q) { return qcow2_bitmap_enable(q, name.c_str(), on); });
                }
                break;

            case MSG_QB_CLEAR:
                if ((row < 0)
                    || (haiku_question("Clear bitmap",
                                       "Clear bitmap \"" + name + "\"? It then records only writes from now on.", "No", "Yes")
                        != 1))
                    break;
                Run([&](qcow2_t *q) { return qcow2_bitmap_clear(q, name.c_str()); });
                break;

            case MSG_QB_MERGE:
                {
                    std::vector<std::string> others;
                    std::string              into;
                    for (int32 i = 0; i < table->CountItems(); i++) {
                        if (i != row)
                            others.push_back(Item(i)->text[0]);
                    }
                    if ((row < 0) || others.empty())
                        break;
                    (new PickBitmapWindow(this, name, others, &into))->Go();
                    if (into.empty())
                        break;
                    Run([&](qcow2_t *q) { return qcow2_bitmap_merge(q, into.c_str(), name.c_str()); });
                    break;
                }

            default:
                ModalWindow::MessageReceived(message);
                break;
        }
    }

private:
    int32       Selected() const { return table->CurrentSelection(); }
    BitmapItem *Item(int32 row) const { return static_cast<BitmapItem *>(table->ItemAt(row)); }

    void Clear()
    {
        while (BListItem *item = table->RemoveItem((int32) 0))
            delete item;
    }

    void UpdateButtons()
    {
        const int32 row = Selected();
        remove->SetEnabled(row >= 0);
        toggle->SetEnabled(row >= 0);
        clear->SetEnabled(row >= 0);
        merge->SetEnabled((row >= 0) && (table->CountItems() > 1));
        if (row >= 0)
            toggle->SetLabel(Item(row)->enabled ? "Disable" : "Enable");
    }

    void Refresh()
    {
        Clear();
        with_image(id, [this](qcow2_t *q) {
            const int count = qcow2_bitmap_count(q);
            for (int i = 0; i < count; i++) {
                qcow2_bitmap_info_t info;
                if (qcow2_bitmap_get(q, i, &info) != QCOW2_OK)
                    continue;
                char dirty[64] = "Unknown";
                if (info.dirty_bytes != UINT64_MAX)
                    snprintf(dirty, sizeof(dirty), "%.1f MiB", static_cast<double>(info.dirty_bytes) / (1 << 20));
                BitmapItem *item = new BitmapItem();
                item->text[0]    = info.name;
                item->text[1]    = size_text(info.granularity);
                item->text[2]    = info.foreign ? "Not understood (kept)"
                                                : (info.in_use ? "Inconsistent" : (info.enabled ? "Recording" : "Disabled"));
                item->text[3]    = dirty;
                item->enabled    = info.enabled != 0;
                table->AddItem(item);
            }
            return QCOW2_OK;
        });
        UpdateButtons();
    }

    template <typename F>
    void Run(F operation)
    {
        const int result = with_image(id, operation);
        if (result != QCOW2_OK) {
            const char *why = qcow2_strerror(result);
            if (result == QCOW2_ERR_UNSUPPORTED)
                why = "This is not possible here: version 2 images have no bitmaps, bitmaps left inconsistent by another "
                      "program can only be removed, and while the image has bitmaps that Beige does not understand, bitmaps "
                      "can only be removed.";
            else if (result == QCOW2_ERR_EXISTS)
                why = "A bitmap of that name already exists.";
            haiku_message("Bitmap operation failed", why, B_STOP_ALERT);
        }
        Refresh();
    }

    const int  id;
    BListView *table;
    BButton   *remove;
    BButton   *toggle;
    BButton   *clear;
    BButton   *merge;
};

void
haiku_qcow2_bitmaps(BWindow *parent, int id)
{
    if (hdd_image_get_qcow2(static_cast<uint8_t>(id)) != nullptr)
        (new BitmapWindow(parent, id))->Go();
}
