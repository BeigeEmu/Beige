/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the SLiRP port forwarding dialog.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <Alert.h>
#include <Button.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <ScrollView.h>
#include <StringItem.h>
#include <StringView.h>
#include <TextControl.h>
#include <Window.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "haiku_dialogs.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_slirpforwarding.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/config.h>
#include <beige/ini.h>
#include <beige/thread.h>
#include <beige/network.h>
#include <beige/version.h>
}

enum : uint32 {
    MSG_FWD_ADD    = 'sfwa',
    MSG_FWD_REMOVE = 'sfwr',
    MSG_FWD_SELECT = 'sfws',
    MSG_FWD_EDIT   = 'sfwe',
    MSG_FWD_OK     = 'sfwo',
    MSG_FWD_CANCEL = 'sfwc',
};

static void
fwd_category(int nic_index, char *buf, size_t len)
{
    snprintf(buf, len, NET_SLIRP_FWD_SECTION, nic_index + 1);
}

/* As net_slirp.c reads them: a rule with one of its ports set forwards that
   port to itself, and the list ends at the first index with no ports. */
std::vector<SlirpRule>
haiku_slirp_rules_read(int nic_index)
{
    std::vector<SlirpRule> rules;
    char                   category[40];
    char                   key[20];
    char                   tcp[] = "tcp";

    fwd_category(nic_index, category, sizeof(category));
    for (int i = 0; i < NET_SLIRP_FWD_MAX; i++) {
        SlirpRule rule;
        snprintf(key, sizeof(key), "%d_protocol", i);
        rule.protocol = !strcmp(config_get_string(category, key, tcp), "udp");
        snprintf(key, sizeof(key), "%d_external", i);
        rule.external = config_get_int(category, key, 0);
        snprintf(key, sizeof(key), "%d_internal", i);
        rule.internal = config_get_int(category, key, 0);
        if ((rule.external <= 0) && (rule.internal <= 0))
            break;
        if (rule.external <= 0)
            rule.external = rule.internal;
        else if (rule.internal <= 0)
            rule.internal = rule.external;
        rules.push_back(rule);
    }
    return rules;
}

void
haiku_slirp_rules_write(int nic_index, const std::vector<SlirpRule> &rules)
{
    static const char *const fields[] = { "protocol", "external", "internal" };
    char                     category[40];
    char                     key[20];

    fwd_category(nic_index, category, sizeof(category));

    /* From scratch, so removed rules disappear. */
    for (int i = 0; i < NET_SLIRP_FWD_MAX; i++) {
        for (const char *field : fields) {
            snprintf(key, sizeof(key), "%d_%s", i, field);
            config_delete_var(category, key);
        }
    }
    for (size_t i = 0; i < rules.size(); i++) {
        snprintf(key, sizeof(key), "%d_protocol", (int) i);
        config_set_string(category, key, rules[i].protocol ? "udp" : "tcp");
        snprintf(key, sizeof(key), "%d_external", (int) i);
        config_set_int(category, key, rules[i].external);
        snprintf(key, sizeof(key), "%d_internal", (int) i);
        config_set_int(category, key, rules[i].internal);
    }
    if (rules.empty()) {
        ini_section_t section = config_find_section(category);
        if (section)
            ini_delete_section_if_empty(config_get_ini(), section);
    }
}

/* The list, and below it the fields of the selected rule. */
class SlirpForwardingWindow : public BWindow {
public:
    SlirpForwardingWindow(BWindow *parent, int nic_index, std::vector<SlirpRule> &rules, bool *accepted, sem_id done)
        : BWindow(BRect(0, 0, 400, 340), "", B_TITLED_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL,
                  B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS | B_CLOSE_ON_ESCAPE)
        , result(rules)
        , rules(rules)
        , accepted(accepted)
        , done(done)
        , protocol(new Choice("protocol", "Protocol:", MSG_FWD_EDIT))
    {
        char title[64];
        snprintf(title, sizeof(title), "SLiRP Port Forwarding (Adapter %i)", nic_index + 1);
        SetTitle(title);
        haiku_set_modal_parent(this, parent);

        list = new BListView("rules");
        list->SetSelectionMessage(new BMessage(MSG_FWD_SELECT));
        BScrollView *scroll = new BScrollView("rules_scroll", list, 0, false, true);
        scroll->SetExplicitMinSize(BSize(360, 160));

        protocol->Add("TCP", 0);
        protocol->Add("UDP", 1);
        protocol->Select(0);
        external      = PortField("external", "External port:");
        internal      = PortField("internal", "Internal port:");
        add_button    = new BButton("add", "Add", new BMessage(MSG_FWD_ADD));
        remove_button = new BButton("remove", "Remove", new BMessage(MSG_FWD_REMOVE));
        BButton *ok   = new BButton("ok", "OK", new BMessage(MSG_FWD_OK));

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_SPACING)
            .Add(scroll)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddMenuField(protocol->field, 0, 0)
                .AddTextControl(external, 0, 1)
                .AddTextControl(internal, 0, 2)
                .SetColumnWeight(1, 1.0f)
            .End()
            .AddGroup(B_HORIZONTAL)
                .Add(add_button)
                .Add(remove_button)
                .AddGlue()
                .Add(new BButton("cancel", "Cancel", new BMessage(MSG_FWD_CANCEL)))
                .Add(ok)
            .End();
        SetDefaultButton(ok);

        for (const SlirpRule &rule : this->rules)
            list->AddItem(new BStringItem(Text(rule).c_str()));
        if (!this->rules.empty())
            list->Select(0);
        ShowSelected();
        if (parent != nullptr)
            CenterIn(parent->Frame());
    }

    ~SlirpForwardingWindow() override
    {
        delete protocol;
        release_sem(done);
    }

    void MessageReceived(BMessage *message) override
    {
        switch (message->what) {
            case MSG_FWD_ADD:
                if (rules.size() < NET_SLIRP_FWD_MAX) {
                    rules.push_back({ 0, 8080, 80 });
                    list->AddItem(new BStringItem(Text(rules.back()).c_str()));
                    list->Select(list->CountItems() - 1);
                    list->ScrollToSelection();
                }
                ShowSelected();
                break;
            case MSG_FWD_REMOVE:
                {
                    const int32 row = list->CurrentSelection();
                    if (row >= 0) {
                        delete list->RemoveItem(row);
                        rules.erase(rules.begin() + row);
                        if (list->CountItems() > 0)
                            list->Select((row < list->CountItems()) ? row : (list->CountItems() - 1));
                    }
                    ShowSelected();
                    break;
                }
            case MSG_FWD_SELECT:
                ShowSelected();
                break;
            case MSG_FWD_EDIT:
                {
                    const int32 row = list->CurrentSelection();
                    if (filling || (row < 0))
                        break;
                    rules[row] = { protocol->Value(0), atoi(external->Text()), atoi(internal->Text()) };
                    static_cast<BStringItem *>(list->ItemAt(row))->SetText(Text(rules[row]).c_str());
                    list->InvalidateItem(row);
                    break;
                }
            case MSG_FWD_OK:
                for (size_t i = 0; i < rules.size(); i++) {
                    if (ValidPort(rules[i].external) && ValidPort(rules[i].internal))
                        continue;
                    list->Select(i);
                    BAlert *alert = new BAlert(EMU_NAME, "Port numbers go from 1 to 65535.", "OK", nullptr, nullptr,
                                               B_WIDTH_AS_USUAL, B_WARNING_ALERT);
                    alert->Go();
                    return;
                }
                result    = rules;
                *accepted = true;
                Quit();
                break;
            case MSG_FWD_CANCEL:
                Quit();
                break;
            default:
                BWindow::MessageReceived(message);
                break;
        }
    }

private:
    static bool ValidPort(int port) { return (port >= 1) && (port <= 65535); }

    static std::string Text(const SlirpRule &rule)
    {
        char text[80];
        snprintf(text, sizeof(text), "%s    host port %i  →  guest port %i", rule.protocol ? "UDP" : "TCP", rule.external, rule.internal);
        return text;
    }

    static BTextControl *PortField(const char *name, const char *label)
    {
        BTextControl *field = new BTextControl(name, label, "", nullptr);
        field->SetModificationMessage(new BMessage(MSG_FWD_EDIT));
        for (uint32 c = 0; c < 256; c++) {
            if ((c >= ' ') && ((c < '0') || (c > '9')))
                field->TextView()->DisallowChar(c);
        }
        field->TextView()->SetMaxBytes(5);
        return field;
    }

    void ShowSelected()
    {
        const int32 row = list->CurrentSelection();
        const bool  on  = (row >= 0) && (row < (int32) rules.size());
        char        text[16];

        protocol->SetEnabled(on);
        external->SetEnabled(on);
        internal->SetEnabled(on);
        remove_button->SetEnabled(on);
        add_button->SetEnabled(rules.size() < NET_SLIRP_FWD_MAX);
        if (!on)
            return;

        /* SetText() reports a modification at once: not the user's. */
        const SlirpRule rule = rules[row];
        filling              = true;
        protocol->Select(rule.protocol);
        snprintf(text, sizeof(text), "%i", rule.external);
        if (strcmp(external->Text(), text) != 0)
            external->SetText(text);
        snprintf(text, sizeof(text), "%i", rule.internal);
        if (strcmp(internal->Text(), text) != 0)
            internal->SetText(text);
        filling = false;
    }

    std::vector<SlirpRule> &result;
    std::vector<SlirpRule>  rules;
    bool                   *accepted;
    sem_id                  done;
    BListView              *list;
    Choice                 *protocol;
    BTextControl           *external;
    BTextControl           *internal;
    BButton                *add_button;
    BButton                *remove_button;
    bool                    filling = false;
};

bool
haiku_slirp_rules_edit(BWindow *parent, int nic_index, std::vector<SlirpRule> &rules)
{
    bool         accepted = false;
    const sem_id done     = create_sem(0, "SLiRP forwarding");

    if (done < B_OK)
        return false;
    haiku_run_modal(new SlirpForwardingWindow(parent, nic_index, rules, &accepted, done), parent, done);
    return accepted;
}
