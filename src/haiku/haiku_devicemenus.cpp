/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the menus of the arcade I/O board, PC
 *          Cards, modems and host USB devices (see haiku_devicemenus.hpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Button.h>
#include <CheckBox.h>
#include <Entry.h>
#include <FilePanel.h>
#include <LayoutBuilder.h>
#include <Menu.h>
#include <MenuItem.h>
#include <Path.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <vector>

#include "haiku_devicemenus.hpp"
#include "haiku_iconmenuitem.hpp"
#include "haiku_icons.hpp"
#include "haiku_modalwindow.hpp"
#include "haiku_settings_usb.hpp"
#include "haiku_toolbar.hpp"

/* The core headers are not self-contained: keep this order. */
extern "C" {
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/ui.h>
#include <beige/char.h>
#include <beige/serial.h>
#include <beige/char_modem.h>
#include <beige/pcmcia.h>
#include <beige/usb_next.h>
#include <beige/io_board.h>
#include <beige/funworld_io.h>
#include <beige/merit_io.h>
#include <beige/dolphin_io.h>
#include <beige/machine.h>
#include <beige/teradrive.h>
}

enum : uint32 {
    MSG_IO_LINE       = 0x64496f00, /* + the line: one code per button, as the tool bar tells them apart by it */
    MSG_IO_KEY_FIT    = 'dkft',
    MSG_IO_KEY_FILE   = 'dkfl', /* the file panel's "refs" */
    MSG_IO_KEY_REMOVE = 'dkrm',
    MSG_TERA_MD       = 'dtmd',
    MSG_TERA_PC       = 'dtpc',
    MSG_TERA_VIDEO    = 'dtvi',
    MSG_TERA_RGB      = 'dtrg',
    MSG_PCCARD        = 'dpcc', /* int32 "socket", "card" */
    MSG_MODEM_LINE    = 'dmln', /* int32 "modem", "line" */
    MSG_MODEM_HOST    = 'dmho', /* int32 "modem" */
    MSG_MODEM_PHONE   = 'dmph', /* int32 "modem" */
    MSG_MODEM_HANDSET = 'dmhs', /* int32 "modem", "action" */
    MSG_MODEM_CALL    = 'dmcl', /* int32 "modem" */
    MSG_USB_TOGGLE    = 'dutg', /* int32 "vid", "pid" */
    MSG_USB_ASK       = 'duas',
    MSG_USB_TRACE     = 'dutr',
    MSG_USB_FORGET    = 'dufg',

    MSG_DM_OK     = 'dmok',
    MSG_DM_CANCEL = 'dmcn',
};

static BMenuItem *
add_item(BMenu *menu, const std::string &label, BMessage *message, bool marked = false, bool enabled = true)
{
    BMenuItem *item = new BMenuItem(label.c_str(), message);
    item->SetMarked(marked);
    item->SetEnabled(enabled);
    menu->AddItem(item);
    return item;
}

static void
add_note(BMenu *menu, const std::string &label)
{
    add_item(menu, label, nullptr, false, false);
}

static std::string
trimmed(const char *text)
{
    std::string  s     = text;
    const size_t first = s.find_first_not_of(" \t");
    if (first == std::string::npos)
        return "";
    return s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

/* ----------------------------------------------------------- the I/O board */

/* Any Merit board: XL and MAXX share their controls. */
static const int MERIT_ANY = -1;

struct io_control_t {
    int         board;
    const char *icon; /* nullptr: a separator */
    const char *text;
    const char *tip;
    int         line;
};

static const io_control_t io_controls[] = {
    /* funworld Photo Play / I.G.O. (PeepeeBox): six coins on the Coin
       Controls C120, four notes on the bill validator, and the two door
       buttons. */
    { IO_BOARD_FUNWORLD, "coin_1", "Coin 1 (0.10 EUR)", "Coin 1 - 0.10 EUR", FWIO_LINE_COIN1 },
    { IO_BOARD_FUNWORLD, "coin_2", "Coin 2 (0.20 EUR)", "Coin 2 - 0.20 EUR", FWIO_LINE_COIN2 },
    { IO_BOARD_FUNWORLD, "coin_3", "Coin 3 (0.50 EUR)", "Coin 3 - 0.50 EUR", FWIO_LINE_COIN3 },
    { IO_BOARD_FUNWORLD, "coin_4", "Coin 4 (1.00 EUR)", "Coin 4 - 1.00 EUR", FWIO_LINE_COIN4 },
    { IO_BOARD_FUNWORLD, "coin_5", "Coin 5 (2.00 EUR)", "Coin 5 - 2.00 EUR", FWIO_LINE_COIN5 },
    { IO_BOARD_FUNWORLD, "coin_6", "Coin 6 (TOKEN 10)", "Coin 6 - TOKEN 10", FWIO_LINE_COIN6 },
    { IO_BOARD_FUNWORLD, nullptr, nullptr, nullptr, 0 },
    { IO_BOARD_FUNWORLD, "note_1", "Note 5 EUR", "Note - 5 EUR", FWIO_LINE_NOTE1 },
    { IO_BOARD_FUNWORLD, "note_2", "Note 10 EUR", "Note - 10 EUR", FWIO_LINE_NOTE2 },
    { IO_BOARD_FUNWORLD, "note_3", "Note 20 EUR", "Note - 20 EUR", FWIO_LINE_NOTE3 },
    { IO_BOARD_FUNWORLD, "note_4", "Note 50 EUR", "Note - 50 EUR", FWIO_LINE_NOTE4 },
    { IO_BOARD_FUNWORLD, nullptr, nullptr, nullptr, 0 },
    { IO_BOARD_FUNWORLD, "operator_setup", "Operator Setup", "Operator setup button (inside the door)", FWIO_LINE_SETUP },
    { IO_BOARD_FUNWORLD, "calibrate", "Second door button", "Second door button (A1)", FWIO_LINE_DOOR2 },

    /* Merit Megatouch XL / MAXX (MegaPPBox): four coins, the two operator
       buttons, and the security key socket. */
    { MERIT_ANY, "coin_1", "Coin 1", "Coin 1", MERIT_LINE_COIN1 },
    { MERIT_ANY, "coin_2", "Coin 2", "Coin 2", MERIT_LINE_COIN2 },
    { MERIT_ANY, "coin_3", "Coin 3", "Coin 3", MERIT_LINE_COIN3 },
    { MERIT_ANY, "coin_4", "Coin 4", "Coin 4", MERIT_LINE_COIN4 },
    { MERIT_ANY, nullptr, nullptr, nullptr, 0 },
    { MERIT_ANY, "operator_setup", "Operator Setup", "Operator Setup button (inside the cabinet)", MERIT_LINE_SETUP },
    { MERIT_ANY, "calibrate", "Calibrate", "Calibrate button: touch-screen calibration", MERIT_LINE_CALIBRATE },
    { MERIT_ANY, nullptr, nullptr, nullptr, 0 },

    /* Midway Dolphin (TouchMaster II): three coins and the TEST and
       Calibrate switches on the board. */
    { IO_BOARD_DOLPHIN, "coin_1", "Coin 1", "Coin 1", DOLPHIN_LINE_COIN1 },
    { IO_BOARD_DOLPHIN, "coin_2", "Coin 2", "Coin 2", DOLPHIN_LINE_COIN2 },
    { IO_BOARD_DOLPHIN, "coin_3", "Coin 3 (bill validator)", "Coin 3 / DBV", DOLPHIN_LINE_COIN3 },
    { IO_BOARD_DOLPHIN, nullptr, nullptr, nullptr, 0 },
    { IO_BOARD_DOLPHIN, "coin_4", "Electronic coin A", "Electronic coin input A", DOLPHIN_LINE_ELEC_A },
    { IO_BOARD_DOLPHIN, "coin_4", "Electronic coin B", "Electronic coin input B", DOLPHIN_LINE_ELEC_B },
    { IO_BOARD_DOLPHIN, "coin_4", "Electronic coin C", "Electronic coin input C", DOLPHIN_LINE_ELEC_C },
    { IO_BOARD_DOLPHIN, "coin_4", "Electronic coin D", "Electronic coin input D", DOLPHIN_LINE_ELEC_D },
    { IO_BOARD_DOLPHIN, "coin_4", "Electronic coin E", "Electronic coin input E", DOLPHIN_LINE_ELEC_E },
    { IO_BOARD_DOLPHIN, "coin_4", "Electronic coin F", "Electronic coin input F", DOLPHIN_LINE_ELEC_F },
    { IO_BOARD_DOLPHIN, nullptr, nullptr, nullptr, 0 },
    { IO_BOARD_DOLPHIN, "operator_setup", "TEST", "TEST switch: operator menu (diag)", DOLPHIN_LINE_TEST },
    { IO_BOARD_DOLPHIN, "calibrate", "Calibrate", "Calibrate switch: touch-screen calibration", DOLPHIN_LINE_CALIBRATE },
};

static bool
board_matches(int board)
{
    if (board == MERIT_ANY)
        return (io_board_type == IO_BOARD_MERIT_XL) || (io_board_type == IO_BOARD_MERIT_MAXX);
    return io_board_type == board;
}

static void
io_pulse(int line)
{
    if (io_board_type == IO_BOARD_FUNWORLD)
        funworld_io_pulse(line);
    else if (io_board_type == IO_BOARD_DOLPHIN)
        dolphin_io_pulse(line);
    else if (board_matches(MERIT_ANY))
        merit_io_pulse(line, 0);
}

bool
haiku_ioboard_present()
{
    return board_matches(MERIT_ANY) || board_matches(IO_BOARD_FUNWORLD) || board_matches(IO_BOARD_DOLPHIN);
}

void
haiku_ioboard_fill(BMenu *menu)
{
    while (BMenuItem *item = menu->RemoveItem((int32) 0))
        delete item;

    for (const io_control_t &c : io_controls) {
        if (!board_matches(c.board))
            continue;
        if (c.icon == nullptr)
            menu->AddSeparatorItem();
        else
            menu->AddItem(new IconMenuItem(c.text, new BMessage(MSG_IO_LINE + c.line), haiku_icon(c.icon)));
    }

    if (board_matches(MERIT_ANY)) {
        const char *fn   = merit_io_key_file();
        const bool  key  = (fn != nullptr) && (fn[0] != '\0');
        const char *leaf = key ? strrchr(fn, '/') : nullptr;
        add_note(menu, std::string("Security key: ") + (key ? (leaf ? leaf + 1 : fn) : "none"));
        add_item(menu, "Fit security key" B_UTF8_ELLIPSIS, new BMessage(MSG_IO_KEY_FIT));
        add_item(menu, "Remove security key", new BMessage(MSG_IO_KEY_REMOVE));
    }
}

void
haiku_ioboard_toolbar(ToolBarView *bar)
{
    bool any = false;
    for (const io_control_t &c : io_controls) {
        if (!board_matches(c.board) || (c.icon == nullptr))
            continue;
        if (!any)
            bar->AddSeparator();
        any = true;
        bar->AddButton(c.icon, c.tip, MSG_IO_LINE + c.line);
    }
}

/* ---------------------------------------------- the Teradrive's switches */

int
haiku_teradrive_switch()
{
    return machine_is_teradrive(machine) ? (1 | (teradrive_get_panel_switch() ? 2 : 0) | (teradrive_get_back_switch() ? 4 : 0)) : 0;
}

void
haiku_teradrive_toolbar(ToolBarView *bar)
{
    const int at = haiku_teradrive_switch();

    if (at == 0)
        return;
    bar->AddSeparator();
    bar->AddButton("machine", "Front panel switch: start as a PC (resets the machine)", MSG_TERA_PC);
    bar->AddButton("cartridge", "Front panel switch: start the cartridge on the Mega Drive (resets the machine)", MSG_TERA_MD);
    bar->SetButtonMarked((at & 2) ? MSG_TERA_PC : MSG_TERA_MD, true);
    bar->AddSeparator();
    bar->AddButton("monitor", "Switch on the back, VIDEO: the TV shows the same picture as the VGA monitor", MSG_TERA_VIDEO);
    bar->AddButton("display", "Switch on the back, RGB: the TV always shows the Mega Drive's picture", MSG_TERA_RGB);
    bar->SetButtonMarked((at & 4) ? MSG_TERA_RGB : MSG_TERA_VIDEO, true);
}

/* ---------------------------------------------------------------- PC Cards */

bool
haiku_pccard_present()
{
    return pcmcia_enabled != 0;
}

std::string
haiku_pccard_tip()
{
    std::string tip = "PC Cards";
    for (int s = 0; s < pcmcia_sockets(); s++) {
        const int t = pcmcia_card_type[s];
        tip += std::string("\nSocket ") + static_cast<char>('A' + s) + ": " + ((t > 0) ? pcmcia_card_get_name(t) : "empty");
    }
    return tip;
}

void
haiku_pccard_fill(BMenu *menu)
{
    for (int s = 0; s < pcmcia_sockets(); s++) {
        const int         cur   = pcmcia_card_type[s];
        const std::string label = std::string("Socket ") + static_cast<char>('A' + s) + ": "
            + ((cur > 0) ? pcmcia_card_get_name(cur) : "empty");
        BMenu *sub = new BMenu(label.c_str());

        for (int t = 0; t < pcmcia_card_count(); t++) {
            BMessage *msg = new BMessage(MSG_PCCARD);
            msg->AddInt32("socket", s);
            msg->AddInt32("card", t);
            add_item(sub, (t == 0) ? "Empty (take the card out)" : pcmcia_card_get_name(t), msg, t == cur);
            if (t == 0)
                sub->AddSeparatorItem();
        }
        menu->AddItem(new IconMenuItem(sub, haiku_icon("pcmcia")));
        sub->SetEnabled(pcmcia_slots_active());
    }
}

/* ------------------------------------------------------------------ modems */

struct modem_t {
    int         line;
    std::string host;
    int         port;
    std::string name;
    std::string slot; /* "COM1", or what its device calls it ("PC Card A") */
};

static bool
get_modem(int i, modem_t *m)
{
    char        host[128] = "";
    char        slot[32]  = "";
    const char *name      = char_modem_name(i);

    m->port = 23;
    m->line = char_modem_get_line(i, host, sizeof(host), &m->port);
    if ((m->line < 0) || (name == nullptr))
        return false;
    char_modem_slot_label(i, slot, sizeof(slot));
    m->host = host;
    m->name = name;
    m->slot = slot;
    return true;
}

/* "5550101" -> "555-0101" */
static std::string
phone_text(const std::string &digits)
{
    if ((digits.size() == 7) && (digits.find_first_not_of("0123456789") == std::string::npos))
        return digits.substr(0, 3) + "-" + digits.substr(3);
    return digits;
}

static std::string
line_text(int i, const modem_t &m)
{
    if (m.line == CHAR_MODEM_LINE_PHONE) {
        char number[24] = "";
        if (char_modem_get_phone(i, nullptr, 0, nullptr, 0, number, sizeof(number)) == 1)
            return "telephone " + phone_text(number);
        return "telephone network, not reached (is Beige ISP running?)";
    }
    if ((m.line == CHAR_MODEM_LINE_TCP) && (m.host == CHAR_MODEM_ISP_HOST) && (m.port == CHAR_MODEM_ISP_PORT))
        return "dials Beige ISP";
    if ((m.line == CHAR_MODEM_LINE_TCP) && !m.host.empty())
        return "dials " + m.host + ":" + std::to_string(m.port);
    return "line not connected";
}

static const char *
state_text(int state)
{
    switch (state) {
        case CHAR_MODEM_CALLING:
            return "calling";
        case CHAR_MODEM_ONLINE:
            return "on line";
        case CHAR_MODEM_VOICE:
            return "in a voice call";
        case CHAR_MODEM_HANDSET:
            return "on the phone";
        default:
            return "on hook";
    }
}

/* A COM port's modem from the configuration rather than from the modem
   itself: the status bar is built before the machine's devices are, at
   start-up. A modem another device carries is there once that device has
   made it. */
bool
haiku_modem_present()
{
    for (int i = 0; i < SERIAL_MAX; i++) {
        if (!com_ports[i].enabled)
            continue;
        const device_t *d = char_get_device(com_ports[i].device);
        if ((d == &char_modem_supra_com_device) || (d == &char_modem_elsa_com_device)
            || (d == &char_modem_hayes_com_device))
            return true;
    }
    for (int i = SERIAL_MAX; i < char_modem_slots(); i++) {
        if (char_modem_present(i))
            return true;
    }
    return false;
}

bool
haiku_modem_busy()
{
    for (int i = 0; i < char_modem_slots(); i++) {
        if (char_modem_get_state(i) > CHAR_MODEM_IDLE)
            return true;
    }
    return false;
}

std::string
haiku_modem_tip()
{
    std::string tip = "Modem";
    for (int i = 0; i < char_modem_slots(); i++) {
        modem_t m;
        if (get_modem(i, &m))
            tip += "\n" + m.slot + ": " + m.name + ", " + line_text(i, m) + ", " + state_text(char_modem_get_state(i));
    }
    return tip;
}

static BMessage *
modem_message(uint32 what, int modem, const char *field = nullptr, int32 value = 0)
{
    BMessage *msg = new BMessage(what);
    msg->AddInt32("modem", modem);
    if (field != nullptr)
        msg->AddInt32(field, value);
    return msg;
}

void
haiku_modem_fill(BMenu *menu)
{
    for (int i = 0; i < char_modem_slots(); i++) {
        modem_t m;
        if (!get_modem(i, &m))
            continue;

        BMenu     *sub     = new BMenu((m.slot + ": " + m.name).c_str());
        const bool dialled = (m.line == CHAR_MODEM_LINE_TCP) && !m.host.empty();

        add_item(sub, "Line not connected", modem_message(MSG_MODEM_LINE, i, "line", CHAR_MODEM_LINE_DEAD),
                 (m.line == CHAR_MODEM_LINE_DEAD) || ((m.line == CHAR_MODEM_LINE_TCP) && m.host.empty()));
        add_item(sub, m.host.empty() ? std::string("Dial out to a TCP/IP host" B_UTF8_ELLIPSIS)
                                     : ("Dial out to " + m.host + ":" + std::to_string(m.port)),
                 m.host.empty() ? modem_message(MSG_MODEM_HOST, i)
                                : modem_message(MSG_MODEM_LINE, i, "line", CHAR_MODEM_LINE_TCP), dialled);
        /* Beige ISP's telephone network (BeigeEmu/Beige-ISP): a number of
           the modem's own, other modems' numbers, and the ISP on any other.
           It has to be running; the modem keeps trying until it is. */
        add_item(sub, "Telephone network (Beige ISP)", modem_message(MSG_MODEM_LINE, i, "line", CHAR_MODEM_LINE_PHONE),
                 m.line == CHAR_MODEM_LINE_PHONE);
        sub->AddSeparatorItem();
        add_item(sub, "Set TCP/IP host" B_UTF8_ELLIPSIS, modem_message(MSG_MODEM_HOST, i));
        add_item(sub, "Set phone number" B_UTF8_ELLIPSIS, modem_message(MSG_MODEM_PHONE, i));

        /* The phone beside the modem: the host's speaker and microphone. */
        const int hs = char_modem_handset_state(i);
        if ((hs >= 0) && (hs & 4)) {
            sub->AddSeparatorItem();
            if (hs & 1)
                add_item(sub, "Hang up the phone", modem_message(MSG_MODEM_HANDSET, i, "action", CHAR_MODEM_HANDSET_HANGUP));
            else
                add_item(sub, (hs & 2) ? "Answer the phone (ringing)" : "Pick up the phone",
                         modem_message(MSG_MODEM_HANDSET, i, "action", CHAR_MODEM_HANDSET_PICKUP));
            if (!(hs & 2) || (hs & 1))
                add_item(sub, "Call a number on the phone" B_UTF8_ELLIPSIS, modem_message(MSG_MODEM_CALL, i));
        }

        sub->AddSeparatorItem();
        add_note(sub, std::string("Status: ") + state_text(char_modem_get_state(i)));
        if (m.line == CHAR_MODEM_LINE_PHONE)
            add_note(sub, line_text(i, m));
        menu->AddItem(new IconMenuItem(sub, haiku_icon("modem")));
    }

    if (menu->CountItems() == 0)
        add_note(menu, "No modem attached");
}

/* A few labelled fields, a note under them, and OK. */
class ModemWindow : public ModalWindow {
public:
    ModemWindow(BWindow *parent, const std::string &title, const char *ok_label, bool *accepted)
        : ModalWindow(parent, title.c_str())
        , accepted(accepted)
        , port(nullptr)
        , port_value(nullptr)
        , grid(new BGridView())
        , note(new BStringView("note", ""))
        , rows(0)
    {
        BButton *ok = new BButton("ok", ok_label, new BMessage(MSG_DM_OK));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(grid)
            .Add(note)
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(MSG_DM_CANCEL)))
                .Add(ok)
            .End();
        SetDefaultButton(ok);
        note->Hide();
    }

    void AddText(const char *label, std::string *value, const char *tip)
    {
        BTextControl *edit = new BTextControl(label, value->c_str(), nullptr);
        edit->TextView()->SetExplicitMinSize(BSize(240, B_SIZE_UNSET));
        edit->SetToolTip(tip);
        grid->GridLayout()->AddItem(edit->CreateLabelLayoutItem(), 0, rows);
        grid->GridLayout()->AddItem(edit->CreateTextViewLayoutItem(), 1, rows);
        if (rows++ == 0) {
            edit->MakeFocus(true);
            edit->TextView()->SelectAll();
        }
        texts.push_back({ edit, value });
    }

    void AddPort(const char *label, int *value)
    {
        port = new BTextControl("port", label, std::to_string(*value).c_str(), nullptr);
        for (int c = 0; c < 256; c++) {
            if ((c < '0') || (c > '9'))
                port->TextView()->DisallowChar(c);
        }
        port->TextView()->SetMaxBytes(5);
        port_value = value;
        grid->GridLayout()->AddItem(port->CreateLabelLayoutItem(), 0, rows);
        grid->GridLayout()->AddItem(port->CreateTextViewLayoutItem(), 1, rows++);
    }

    void SetNote(const std::string &text)
    {
        note->SetText(text.c_str());
        note->Show();
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_DM_OK:
                for (const auto &t : texts)
                    *t.second = trimmed(t.first->Text());
                if (port != nullptr) /* the Settings page stops at 32767 too */
                    *port_value = std::max(1, std::min(32767, atoi(port->Text())));
                *accepted = true;
                Quit();
                break;
            case MSG_DM_CANCEL:
                Quit();
                break;
            default:
                ModalWindow::MessageReceived(message);
                break;
        }
    }

private:
    bool        *accepted;
    BTextControl *port;
    int         *port_value;
    BGridView   *grid;
    BStringView *note;
    int          rows;

    std::vector<std::pair<BTextControl *, std::string *>> texts;
};

static void
edit_host(BWindow *parent, int i)
{
    modem_t m;
    if (!get_modem(i, &m))
        return;
    if (m.port < 1)
        m.port = 23;

    bool         accepted = false;
    ModemWindow *window   = new ModemWindow(parent, "Modem on " + m.slot, "OK", &accepted);
    window->AddText("Host:", &m.host, "Host name or address");
    window->AddPort("Port:", &m.port);
    window->Go();
    if (!accepted)
        return;
    char_modem_set_line(i, m.host.empty() ? CHAR_MODEM_LINE_DEAD : CHAR_MODEM_LINE_TCP, m.host.c_str(), m.port);
    config_save();
}

/* The number this modem asks for (blank: the exchange gives one) and where
   the exchange is. */
static void
edit_phone(BWindow *parent, int i)
{
    char    want[24]      = "";
    char    exchange[160] = "";
    char    number[24]    = "";
    modem_t m;
    if (!get_modem(i, &m)
        || (char_modem_get_phone(i, want, sizeof(want), exchange, sizeof(exchange), number, sizeof(number)) < 0))
        return;

    std::string  new_want     = want;
    std::string  new_exchange = exchange;
    bool         accepted     = false;
    ModemWindow *window       = new ModemWindow(parent, "Telephone line of " + m.slot, "OK", &accepted);
    window->AddText("Phone number:", &new_want, "Blank: the exchange gives one");
    window->AddText("Exchange (Beige ISP):", &new_exchange, "Blank: " CHAR_MODEM_EXCHANGE);
    window->SetNote(number[0] ? ("The exchange has given this line " + phone_text(number) + ".")
                              : std::string("Not registered with the exchange now."));
    window->Go();
    if (!accepted)
        return;
    char_modem_set_phone(i, new_want.c_str(), new_exchange.c_str());
    config_save();
}

/* A voice call from the phone beside the modem: off hook, then the number. */
static void
call_number(BWindow *parent, int i)
{
    modem_t m;
    if (!get_modem(i, &m))
        return;

    std::string  number;
    bool         accepted = false;
    ModemWindow *window   = new ModemWindow(parent, "Call from the phone on " + m.slot, "Call", &accepted);
    window->AddText("Number:", &number, "For example 555-0102");
    window->SetNote("You talk on the host's microphone and hear the call on its speakers.");
    window->Go();
    if (accepted && !number.empty())
        char_modem_handset(i, CHAR_MODEM_HANDSET_DIAL, number.c_str());
}

/* --------------------------------------------------------------------- USB */

#define USB_POLL_MS         2000
#define USB_POLL_START_MS   200
#define USB_POLL_MISSING_MS 500

static usbn_watch_t usb_watch;
static bool         usb_watching  = false;
static bool         usb_prompting = false;
static bigtime_t    usb_next_poll = 0;

static std::string
usb_label(const usbn_host_info_t &d)
{
    char ids[16];
    snprintf(ids, sizeof(ids), " (%04X:%04X)", d.vid, d.pid);
    return std::string(d.desc) + ids;
}

static std::string
usb_id(uint16_t vid, uint16_t pid)
{
    char id[16];
    snprintf(id, sizeof(id), "%04x:%04x", vid, pid);
    return id;
}

/* Remembered choices: [USB] remember = vvvv:pppp=vm,vvvv:pppp=host,... */
static std::vector<std::string>
usb_choices()
{
    std::vector<std::string> list;
    std::string              all = config_get_string("USB", "remember", "");
    size_t                   pos = 0;
    while (pos < all.size()) {
        const size_t end = std::min(all.find(',', pos), all.size());
        if (end > pos)
            list.push_back(all.substr(pos, end - pos));
        pos = end + 1;
    }
    return list;
}

static std::string
usb_remembered(const std::string &id)
{
    for (const std::string &e : usb_choices()) {
        if (e.compare(0, id.size() + 1, id + "=") == 0)
            return e.substr(id.size() + 1);
    }
    return "";
}

static void
usb_remember(const std::string &id, const char *choice)
{
    std::string out;
    for (const std::string &e : usb_choices()) {
        if (e.compare(0, id.size() + 1, id + "=") != 0)
            out += e + ",";
    }
    out += id + "=" + choice;
    config_set_string("USB", "remember", out.c_str());
    config_save();
}

static int
usb_port_of(uint16_t vid, uint16_t pid)
{
    const std::string id = usb_id(vid, pid);
    for (int p = 0; p < USBN_PORTS; p++) {
        if (!strcasecmp(usbn_port_cfg[p], id.c_str()))
            return p;
    }
    return -1;
}

bool
haiku_usb_present()
{
    for (int i = 0; i < USBN_CARDS; i++) {
        if (usbn_card_get(i) > 0)
            return true;
    }
    return usbn_present();
}

/* The ports and what the VM has in them. */
std::string
haiku_usb_tip()
{
    std::string tip = "USB";
    for (int p = 0; p < USBN_PORTS; p++) {
        char name[128] = "";
        if (!usbn_port_exists(p))
            continue; /* a hub's ports, without the hub */
        usbn_port_name(p, name, sizeof(name));
        tip += "\n" + haiku_usb_port_label(p) + ": " + (name[0] ? name : "empty");
    }
    return tip;
}

static void
usb_connect(const usbn_host_info_t &d, bool quiet)
{
    int  port = -1;
    char err[512] = "";

    if (!usbn_present())
        return;
    /* The first port with nothing on it and nothing assigned to it (the
       keyboard, mouse and hub keep theirs, plugged in or not). */
    for (int p = 0; (p < USBN_PORTS) && (port < 0); p++) {
        if (!usbn_port_busy(p) && !usbn_port_cfg[p][0])
            port = p;
    }
    if (port < 0) {
        if (!quiet)
            haiku_message("USB", "All USB ports of the virtual machine are in use or assigned. Disconnect a device from "
                                 "the USB menu first, free a port in Settings > Ports > USB, or add a USB hub in "
                                 "Settings > Other peripherals.", B_WARNING_ALERT);
        return;
    }

    usbn_device_t *dev = usbn_host_open(d.vid, d.pid, err, sizeof(err));
    if (dev == nullptr) {
        haiku_message("USB", usb_label(d) + " could not be connected to the virtual machine: " + err + ".", B_WARNING_ALERT);
        return;
    }
    if (!usbn_attach(port, dev)) {
        dev->destroy(dev);
        return;
    }
    snprintf(usbn_port_cfg[port], sizeof(usbn_port_cfg[port]), "%04x:%04x", d.vid, d.pid);
    config_save();
}

static void
usb_disconnect(int port)
{
    usbn_detach(port);
    usbn_port_cfg[port][0] = '\0';
    config_save();
}

/* Asks where a device just plugged into the host goes. */
class UsbAskWindow : public ModalWindow {
public:
    UsbAskWindow(BWindow *parent, const std::string &device, bool *to_vm, bool *remember)
        : ModalWindow(parent, "USB device connected")
        , to_vm(to_vm)
        , remember(remember)
        , box(new BCheckBox("remember", "Remember my choice for this device", nullptr))
    {
        BButton *host = new BButton("host", "Keep on the host", new BMessage(MSG_DM_CANCEL));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(new BStringView("plugged", "A USB device was plugged into the host:"))
            .Add(new BStringView("device", device.c_str()))
            .Add(new BStringView("where", "Connect it to the virtual machine, or keep it on the host?"))
            .Add(new BStringView("shared", "While the virtual machine has it, the host cannot use it."))
            .Add(box)
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("vm", "Connect to the virtual machine", new BMessage(MSG_DM_OK)))
                .Add(host)
            .End();
        SetDefaultButton(host);
    }

    void MessageReceived(BMessage *message) override
    {
        if ((message->what != MSG_DM_OK) && (message->what != MSG_DM_CANCEL)) {
            ModalWindow::MessageReceived(message);
            return;
        }
        *to_vm    = message->what == MSG_DM_OK;
        *remember = box->Value() == B_CONTROL_ON;
        Quit();
    }

private:
    bool      *to_vm;
    bool      *remember;
    BCheckBox *box;
};

/* What is plugged into the host now; what was plugged in since the machine
   started is offered to the VM, and what the VM had and is gone from the
   host is unplugged. */
static void
usb_poll(BWindow *window)
{
    static usbn_host_info_t list[USBN_WATCH_MAX];
    static usbn_host_info_t arrived[USBN_WATCH_MAX];
    const int               n        = usbn_host_list(list, USBN_WATCH_MAX);
    const int               narrived = usbn_watch_update(&usb_watch, list, n, arrived);

    /* Quicker while finding out what is there at the start, or whether a
       device is really gone. */
    usb_next_poll = system_time()
        + (1000LL * (!usb_watch.settled ? USB_POLL_START_MS : (usb_watch.missing ? USB_POLL_MISSING_MS : USB_POLL_MS)));

    for (int p = 0; usb_watch.settled && (p < USBN_PORTS); p++) {
        unsigned vid;
        unsigned pid;
        if (sscanf(usbn_port_cfg[p], "%x:%x", &vid, &pid) != 2)
            continue;
        bool present = false;
        for (int i = 0; i < usb_watch.count; i++)
            present |= (usb_watch.dev[i].vid == vid) && (usb_watch.dev[i].pid == pid);
        if (!present)
            usb_disconnect(p);
    }

    if (!usbn_present())
        return;
    usb_prompting = true;
    for (int i = 0; i < narrived; i++) {
        const usbn_host_info_t d      = arrived[i];
        const std::string      choice = usb_remembered(usb_id(d.vid, d.pid));
        if (choice == "vm")
            usb_connect(d, true);
        else if (!headless && (choice != "host") && config_get_int("USB", "ask_on_plug", 1)) {
            bool to_vm    = false;
            bool remember = false;
            (new UsbAskWindow(window, usb_label(d), &to_vm, &remember))->Go();
            if (remember)
                usb_remember(usb_id(d.vid, d.pid), to_vm ? "vm" : "host");
            if (to_vm)
                usb_connect(d, false);
        }
    }
    usb_prompting = false;
}

void
haiku_usb_tick(BWindow *window)
{
    if (!haiku_usb_present() || !usbn_host_available()) {
        usb_watching = false;
        return;
    }
    if (!usb_watching) {
        usbn_watch_start(&usb_watch);
        usb_watching  = true;
        usb_next_poll = 0;
    }
    if (!usb_prompting && (system_time() >= usb_next_poll))
        usb_poll(window);
}

void
haiku_usb_fill(BMenu *menu)
{
    if (!usbn_present()) {
        add_note(menu, "The USB controller starts at the next hard reset");
        return;
    }
    if (!usbn_host_available()) {
        add_note(menu, "This build has no USB passthrough");
        return;
    }

    add_note(menu, "Host devices (checked = connected to the virtual machine)");
    if (usb_watch.count == 0)
        add_note(menu, "(none found)");
    for (int i = 0; i < usb_watch.count; i++) {
        const usbn_host_info_t &d   = usb_watch.dev[i];
        BMessage               *msg = new BMessage(MSG_USB_TOGGLE);
        msg->AddInt32("vid", d.vid);
        msg->AddInt32("pid", d.pid);
        std::string label = usb_label(d);
        /* Menu items have no tool tips here, so Qt's goes in the label. */
        if ((d.speed == USBN_SPEED_HIGH) && !usbn_bus_high_speed())
            label += " - USB 2.0, runs at full speed here";
        add_item(menu, label, msg, usb_port_of(d.vid, d.pid) >= 0);
    }

    menu->AddSeparatorItem();
    add_item(menu, "Ask when a device is plugged into the host", new BMessage(MSG_USB_ASK), config_get_int("USB", "ask_on_plug", 1));
    add_item(menu, "Log USB activity (usb_trace.txt)", new BMessage(MSG_USB_TRACE), usbn_trace_on);
    add_item(menu, "Forget remembered choices", new BMessage(MSG_USB_FORGET), false, !usb_choices().empty());
}

/* ---------------------------------------------------------------- messages */

bool
haiku_device_menu_message(BWindow *window, BMessage *message)
{
    const int modem = message->GetInt32("modem", -1);

    if ((message->what & 0xffffff00) == MSG_IO_LINE) {
        io_pulse(message->what & 0xff);
        return true;
    }

    switch (message->what) {
        case MSG_TERA_MD:
        case MSG_TERA_PC:
            /* Already there: a click on that side moves nothing. */
            if (haiku_teradrive_switch() && (!!teradrive_get_panel_switch() != (message->what == MSG_TERA_PC)))
                teradrive_set_panel_switch(message->what == MSG_TERA_PC);
            return true;
        case MSG_TERA_VIDEO:
        case MSG_TERA_RGB:
            if (haiku_teradrive_switch())
                teradrive_set_back_switch(message->what == MSG_TERA_RGB);
            return true;
        case MSG_IO_KEY_FIT:
            {
                static BFilePanel *panel = nullptr;
                if (panel == nullptr) {
                    BMessenger target(window);
                    entry_ref  dir;
                    get_ref_for_path(usr_path, &dir);
                    BMessage msg(MSG_IO_KEY_FILE);
                    panel = new BFilePanel(B_OPEN_PANEL, &target, &dir, B_FILE_NODE, false, &msg);
                    panel->Window()->SetTitle("Fit security key");
                }
                panel->Show();
                return true;
            }
        case MSG_IO_KEY_FILE:
            {
                entry_ref ref;
                if (message->FindRef("refs", &ref) == B_OK)
                    merit_io_set_key(BPath(&ref).Path());
                return true;
            }
        case MSG_IO_KEY_REMOVE:
            merit_io_set_key("");
            return true;

        case MSG_PCCARD:
            {
                const int s = message->GetInt32("socket", 0);
                const int t = message->GetInt32("card", 0);
                if (t != pcmcia_card_type[s]) {
                    pcmcia_request_card(s, t);
                    config_save();
                    ui_sb_update_panes();
                }
                return true;
            }

        case MSG_MODEM_LINE:
            {
                modem_t m;
                if (get_modem(modem, &m)) {
                    char_modem_set_line(modem, message->GetInt32("line", CHAR_MODEM_LINE_DEAD), m.host.c_str(), m.port);
                    config_save();
                }
                return true;
            }
        case MSG_MODEM_HOST:
            edit_host(window, modem);
            return true;
        case MSG_MODEM_PHONE:
            edit_phone(window, modem);
            return true;
        case MSG_MODEM_CALL:
            call_number(window, modem);
            return true;
        case MSG_MODEM_HANDSET:
            char_modem_handset(modem, message->GetInt32("action", CHAR_MODEM_HANDSET_HANGUP), nullptr);
            return true;

        case MSG_USB_TOGGLE:
            {
                const uint16_t vid  = message->GetInt32("vid", 0);
                const uint16_t pid  = message->GetInt32("pid", 0);
                const int      port = usb_port_of(vid, pid);
                if (port >= 0) {
                    usb_disconnect(port);
                    return true;
                }
                for (int i = 0; i < usb_watch.count; i++) {
                    if ((usb_watch.dev[i].vid == vid) && (usb_watch.dev[i].pid == pid)) {
                        const usbn_host_info_t d = usb_watch.dev[i];
                        usb_connect(d, false);
                        break;
                    }
                }
                return true;
            }
        case MSG_USB_ASK:
            if (config_get_int("USB", "ask_on_plug", 1))
                config_set_int("USB", "ask_on_plug", 0);
            else
                config_delete_var("USB", "ask_on_plug");
            config_save();
            return true;
        case MSG_USB_TRACE:
            usbn_trace_enable(!usbn_trace_on);
            return true;
        case MSG_USB_FORGET:
            config_delete_var("USB", "remember");
            config_save();
            return true;

        default:
            return false;
    }
}
