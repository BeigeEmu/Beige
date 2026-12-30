/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: what the Settings pages share.
 *
 *          Each page is a SettingsPage (one file per page, like the Qt
 *          qt_settings*.cpp files) created by a create_*_page() function.
 *          A page:
 *            - fills its choices from the core in its constructor and in
 *              MachineChanged(), the way its Qt counterpart does;
 *            - Changed() says whether its values differ from the core's;
 *            - Save() writes them to the core's globals (only after OK);
 *            - Handle() gets the window's messages; return true for the
 *              page's own. Every control's message goes to the Settings
 *              window, which offers it to each page in turn, so each page
 *              uses its own message codes (see the prefixes below).
 *
 *          The emulation is paused while the Settings window is open, so
 *          the core's tables and globals may be read and written from the
 *          window's thread.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_SETTINGS_COMMON_HPP
#define HAIKU_SETTINGS_COMMON_HPP

#include <ListItem.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <PopUpMenu.h>
#include <TextView.h>
#include <View.h>

#include <string>
#include <vector>

class BBitmap;
class BListView;
class BTab;
class SettingsWindow;
struct _device_;

/* Message codes: every page's codes start with its own letter pair so they
   never collide (the window passes messages to all pages):
     'sm..' Machine          'sd..' Display        'si..' Input
     'ss..' Sound            'sn..' Network        'sp..' Ports
     'sc..' Storage ctrl.    'sh..' Hard disks     'sf..' Floppy & CD-ROM
     'sr..' Other removable  'so..' Other periph.  'sw..' the window
     'sl..' Modems           'sg..' Integration    'sfw.' forwarding   */
enum : uint32 {
    MSG_SETTINGS_IGNORE = 'swig', /* a control that needs no reaction */
    MSG_SETTINGS_MODEMS = 'swmo', /* to the window: show the Modems page */
};

/* A labelled pop-up choice with an int32 value per item, like a Qt combo box
   with item data. Its messages carry "value" and go to the window. */
class Choice {
public:
    Choice(const char *name, const char *label, uint32 what);

    void  Clear();
    void  Add(const char *text, int32 value);
    void  AddSeparator();
    void  Select(int32 value);   /* the item with this value, or the first */
    int32 Value(int32 fallback = -1) const;
    bool  Has(int32 value) const;
    int32 Count() const;
    void  SetEnabled(bool enabled);
    void  SetItemEnabled(int32 value, bool enabled);

    BMenuField *field;

private:
    BPopUpMenu *menu;
    uint32      what;
};

/* A row of a drive list shown like Qt's QTreeView: an icon (Qt's
   DecorationRole) in the first column, then one text per column. The
   columns take the given fractions of the width; settings_column_list()
   puts the matching header above the list. */
class SettingsColumnItem : public BListItem {
public:
    explicit SettingsColumnItem(const std::vector<float> &fractions);

    void SetIcon(BBitmap *icon) { this->icon = icon; }
    void SetText(size_t column, const std::string &text);

    void DrawItem(BView *owner, BRect frame, bool complete) override;
    void Update(BView *owner, const BFont *font) override;

private:
    std::vector<float>       fractions;
    std::vector<std::string> texts;
    BBitmap                 *icon;
};

/* The column titles and the list in its scroll view, as one view. */
BView *settings_column_list(const char *name, BListView *list, const std::vector<const char *> &titles,
                            const std::vector<float> &fractions);

/* A list item with an icon before its text (the Settings page list). */
class SettingsIconItem : public BListItem {
public:
    SettingsIconItem(const char *text, BBitmap *icon);

    const char *Text() const { return text.c_str(); }
    BBitmap    *Icon() const { return icon; }

    void DrawItem(BView *owner, BRect frame, bool complete) override;
    void Update(BView *owner, const BFont *font) override;

private:
    std::string text;
    BBitmap    *icon;
};

/* A tab with an icon before its label, like Qt's tab icons. */
/* The label is the view's name unless one is given. */
BTab *settings_icon_tab(BView *view, BBitmap *icon, const char *label = nullptr);

/* The name the Qt UI shows for a device (DeviceConfig::DeviceName): "None"
   and "Internal device" for those internal names, "[bus] name" for bus 1,
   otherwise the name without " (On-Board)". Empty when there is no device,
   which ends a device list. */
std::string settings_device_name(const struct _device_ *dev, const char *internal_name, int bus);

class SettingsPage : public BView {
public:
    explicit SettingsPage(const char *name);

    virtual bool Changed() = 0;
    virtual void Save()    = 0;
    /* Whether what changed takes a hard reset (Qt: SETTINGS_REQUIRE_HARD_RESET). */
    virtual bool NeedsReset() { return Changed(); }
    /* Whether what changed without a reset has the COM, LPT and MIDI devices
       opened again (Qt: SETTINGS_CHANGED; false is SETTINGS_LIVE). */
    virtual bool ReopensDevices() { return Changed(); }
    /* On Cancel: puts back what the page wrote before OK. */
    virtual void Restore() { }
    virtual void MachineChanged(int /* machine_id */) { }
    /* Called once all pages exist, before the window is shown. */
    virtual void Start() { }
    virtual bool Handle(BMessage *) { return false; }

    /* The machine selected on the Machine page (not yet saved). */
    static int CurrentMachine();
};

/* Used by the Machine page to publish its selection. */
void settings_set_current_machine(int m);

/* True while Save() runs for changes that the running machine takes without
   a reset (Qt: save(1)). */
bool settings_saving_soft();
void settings_set_saving_soft(bool soft);

/* Show or hide a view inside a page, once. */
void settings_set_visible(BView *view, bool visible);

/* A wrapped, read-only text on the panel's background, `lines` lines high. */
BTextView *settings_hint_view(const char *name, int lines);

/* What the pages need to know of each other's choices, not yet saved. The
   COM ports are the Ports page's, which the Modems page shows too. */
#define SETTINGS_COM_PORTS 4
int  settings_com_device(int i);
bool settings_com_enabled(int i);
void settings_com_set_device(int i, int device);
void settings_com_configured(int i);
bool settings_is_modem(int chardev);
std::string settings_modem_summary(int chardev, int inst);
/* Other peripherals' USB cards, 0 for none, and whether the Input devices
   page has the USB keyboard and mouse. */
int  settings_usb_card(int i);
bool settings_usb_keyboard();
bool settings_usb_mouse();
int  settings_current_mouse();
int  settings_current_tablet();
int  settings_usb_gamepads(); /* how many the joystick type can have, 0: not a USB one */

/* Page factories, in the order of the page list (as in Qt). */
SettingsPage *create_machine_page(SettingsWindow *window);
SettingsPage *create_display_page();
SettingsPage *create_input_page();
SettingsPage *create_sound_page();
SettingsPage *create_network_page();
SettingsPage *create_ports_page();
SettingsPage *create_storage_controllers_page();
SettingsPage *create_hard_disks_page();
SettingsPage *create_floppy_cdrom_page();
SettingsPage *create_other_removable_page();
SettingsPage *create_other_peripherals_page();
SettingsPage *create_modems_page();
SettingsPage *create_integration_page();

#endif
