/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the Machine Settings page (qt_settingsmachine.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Box.h>
#include <Button.h>
#include <CheckBox.h>
#include <Entry.h>
#include <FilePanel.h>
#include <GridView.h>
#include <GroupView.h>
#include <LayoutBuilder.h>
#include <Path.h>
#include <RadioButton.h>
#include <StringView.h>
#include <TabView.h>
#include <TextControl.h>
#include <TextView.h>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "haiku_deviceconfig.hpp"
#include "haiku_settings.hpp"
#include "haiku_icons.hpp"
#include "haiku_machinesearch.hpp"
#include "haiku_settings_common.hpp"
#include "haiku_speedlight.hpp"

/* The core headers are not self-contained: keep this order (as in Qt). */
extern "C" {
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/plat.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/nvr.h>
#include <beige/video.h>
#include <beige/keyboard.h>
#include <beige/mouse.h>
#include <beige/sound.h>
#include <beige/midi.h>
#include <beige/version.h>
#include "../cpu/cpu.h"
#include "../cpu/cpu_smp.h"
#include <beige/weitek.h> /* after cpu.h */
}

enum : uint32 {
    MSG_MACHINE_TYPE   = 'smty',
    MSG_MACHINE        = 'smch',
    MSG_MACHINE_CFG    = 'smcf',
    MSG_CPU_FAMILY     = 'smcp',
    MSG_CPU_SPEED      = 'smsp',
    MSG_FPU            = 'smfp',
    MSG_SOFTFLOAT      = 'smsf',
    MSG_DYNAREC        = 'smdy',
    MSG_DEBUG_REGS     = 'smdr',
    MSG_OVERRIDE_INT   = 'smoi',
    MSG_TIME_SYNC      = 'smts',
    MSG_DATE_MODE      = 'smdm',
    MSG_YEARS_OFFSET   = 'smyo',
    MSG_FIXED_YEAR     = 'smfy',
    MSG_WAIT_STATES    = 'smws',
    MSG_PROCESSORS     = 'smpr',
    MSG_SEARCH         = 'smas',
    MSG_BIOS_TEXT      = 'smbt',
    MSG_BIOS_BROWSE    = 'smbb',
    MSG_BIOS_FILE      = 'smbf', /* the file panel's "refs" */
    MSG_BIOS_CLEAR     = 'smbc',
};

/* Shows or hides a view once, whatever its current state. */
static void
set_shown(BView *view, bool shown)
{
    if (shown && view->IsHidden(view))
        view->Show();
    else if (!shown && !view->IsHidden(view))
        view->Hide();
}

/* A label greyed out like a disabled control's. */
static void
set_label_enabled(BStringView *label, bool enabled)
{
    label->SetHighUIColor(B_PANEL_TEXT_COLOR, enabled ? B_NO_TINT : B_DISABLED_LABEL_TINT);
    label->Invalidate();
}

/* A number field (Qt spin box): digits only, plus '-' when negative values
   are allowed. The text is set before the modification message, so filling
   it does not count as a change by the user. */
static BTextControl *
number_field(const char *name, int value, bool negative, uint32 what)
{
    char text[16];
    snprintf(text, sizeof(text), "%i", value);

    BTextControl *field = new BTextControl(name, nullptr, text, nullptr);
    field->SetExplicitMinSize(BSize(be_plain_font->StringWidth("-00000") + 10, B_SIZE_UNSET));
    field->SetExplicitMaxSize(BSize(be_plain_font->StringWidth("-00000") + 10, B_SIZE_UNSET));
    for (int c = 0; c < 256; c++) {
        if (((c < '0') || (c > '9')) && !(negative && (c == '-')))
            field->TextView()->DisallowChar(c);
    }
    field->SetModificationMessage(new BMessage(what));
    return field;
}

static int
host_year()
{
    const time_t now = time(nullptr);
    struct tm    local;
    localtime_r(&now, &local);
    return local.tm_year + 1900;
}

static int
clamp_int(int value, int min, int max)
{
    return (value < min) ? min : ((value > max) ? max : value);
}

/* Names in the order people read them: "2" before "10", whatever the case
   (Models::NameLess()). */
static bool
name_less(const char *a, const char *b)
{
    while (*a && *b) {
        if (isdigit((unsigned char) *a) && isdigit((unsigned char) *b)) {
            char               *end_a;
            char               *end_b;
            const unsigned long na = strtoul(a, &end_a, 10);
            const unsigned long nb = strtoul(b, &end_b, 10);
            if (na != nb)
                return na < nb;
            a = end_a;
            b = end_b;
            continue;
        }
        const int ca = tolower((unsigned char) *a);
        const int cb = tolower((unsigned char) *b);
        if (ca != cb)
            return ca < cb;
        a++;
        b++;
    }
    return !*a && *b;
}

static std::string
size_text(int64_t n)
{
    return (n % 1024) ? (std::to_string(n) + " bytes") : (std::to_string(n / 1024) + " KB");
}

/* --- Machine (qt_settingsmachine.cpp) --------------------------------- */

class MachinePage;
static MachinePage *machine_page = nullptr;

class MachinePage : public SettingsPage {
public:
    explicit MachinePage(SettingsWindow *window)
        : SettingsPage("Machine")
        , window(window)
        , type(new Choice("type", "Machine type:", MSG_MACHINE_TYPE))
        , machine_choice(new Choice("machine", "Machine:", MSG_MACHINE))
        , configure(new BButton("configure", "Configure", new BMessage(MSG_MACHINE_CFG)))
        , search(new BButton("search", "Advanced search" B_UTF8_ELLIPSIS, new BMessage(MSG_SEARCH)))
        , bios_vendor(new BStringView("bios_vendor", ""))
        , custom_bios(new BTextControl("custom_bios", "Custom BIOS:", machine_custom_bios, nullptr))
        , custom_bios_note(settings_hint_view("custom_bios_note", 2))
        , cpu_family(new Choice("cpu", "CPU type:", MSG_CPU_FAMILY))
        , cpu_speed(new Choice("speed", "Frequency:", MSG_CPU_SPEED))
        , fpu(new Choice("fpu", "FPU:", MSG_FPU))
        , wait_states(new Choice("wait", "Wait states:", MSG_WAIT_STATES))
        , processors(new Choice("processors", "Processors:", MSG_PROCESSORS))
        , processor_threads(new Choice("processor_threads", "Processor threads:", MSG_SETTINGS_IGNORE))
        , pit(new Choice("pit", "PIT mode:", MSG_SETTINGS_IGNORE))
        , memory(new BTextControl("memory", "Memory:", "", nullptr))
        , memory_unit(new BStringView("unit", "MB"))
        , softfloat(new BCheckBox("softfloat", "Exact 80-bit FPU arithmetic (SoftFloat)", new BMessage(MSG_SOFTFLOAT)))
        , softfloat_warning(new BStringView("softfloat_warning", "High performance impact"))
        , override_interpreter(new BCheckBox("override_interpreter",
                                             "Use the 486 interpreter for 286 and 386 processors",
                                             new BMessage(MSG_OVERRIDE_INT)))
        , legacy_808x(new BCheckBox("legacy_808x", "Use the legacy 8088/8086/V20/V30 cores",
                                    new BMessage(MSG_SETTINGS_IGNORE)))
        , pentium_f00f(new BCheckBox("pentium_f00f", "Pentium F00F erratum", new BMessage(MSG_SETTINGS_IGNORE)))
        , weitek(new BCheckBox("weitek", "Weitek WTL 3167 coprocessor", new BMessage(MSG_SETTINGS_IGNORE)))
        , dynarec(new BCheckBox("dynarec", "Dynamic recompiler", new BMessage(MSG_DYNAREC)))
        , accurate_fpu(new BCheckBox("accurate_fpu", "Track FPU instruction and data pointers",
                                     new BMessage(MSG_SETTINGS_IGNORE)))
        , block_link(new BCheckBox("block_link", "Block linking on the dynamic recompiler",
                                   new BMessage(MSG_SETTINGS_IGNORE)))
        , debug_regs(new BCheckBox("debug_regs", "Debug registers on 486 and later processors",
                                   new BMessage(MSG_DEBUG_REGS)))
        , debug_regs_warning(new BStringView("debug_regs_warning", "High performance impact"))
        , larger_frames(new BRadioButton("larger", "Larger frames (less smooth)", new BMessage(MSG_SETTINGS_IGNORE)))
        , smaller_frames(new BRadioButton("smaller", "Smaller frames (smoother)", new BMessage(MSG_SETTINGS_IGNORE)))
        , time_sync_box(new BCheckBox("time_sync", "Synchronize with host clock", new BMessage(MSG_TIME_SYNC)))
        , time_zone_label(new BStringView("time_zone_label", "Time zone:"))
        , date_label(new BStringView("date_label", "Date:"))
        , local_time(new BRadioButton("local", "Local", new BMessage(MSG_SETTINGS_IGNORE)))
        , utc(new BRadioButton("utc", "UTC", new BMessage(MSG_SETTINGS_IGNORE)))
        , host_date(new BRadioButton("host_date", "Match the host", new BMessage(MSG_DATE_MODE)))
        , offset_years(new BRadioButton("offset_years", "Offset the year by:", new BMessage(MSG_DATE_MODE)))
        , fixed_year(new BRadioButton("fixed_year", "Always use the year:", new BMessage(MSG_DATE_MODE)))
        , keep_date(new BRadioButton("keep_date", "Do not synchronize the date", new BMessage(MSG_DATE_MODE)))
        , guest_year(new BStringView("guest_year", ""))
    {
        /* Time synchronization, as Qt sets it up: the offset is clamped so
           the guest year stays in 1980..2099; the configured values are kept
           on save unless the user edits the field. */
        this_year             = host_year();
        offset_min            = 1980 - this_year;
        offset_max            = 2099 - this_year;
        original_years_offset = time_offset_years;
        original_fixed_year   = time_fixed_year;

        int offset_value = time_offset_years;
        int fixed_value  = (time_fixed_year != 0) ? time_fixed_year : clamp_int(this_year, 1980, 2099);
        if ((time_fixed_year != 0) && (time_offset_years == 0)) {
            offset_value          = time_fixed_year - this_year;
            original_years_offset = offset_value;
        } else if ((time_offset_years != 0) && (time_fixed_year == 0)) {
            fixed_value         = this_year + time_offset_years;
            original_fixed_year = fixed_value;
        }
        years_offset_field = number_field("years_offset", clamp_int(offset_value, offset_min, offset_max), true,
                                          MSG_YEARS_OFFSET);
        fixed_year_field   = number_field("fixed_year_value", clamp_int(fixed_value, 1980, 2099), false,
                                          MSG_FIXED_YEAR);

        custom_bios->SetModificationMessage(new BMessage(MSG_BIOS_TEXT));
        custom_bios->SetToolTip("A BIOS image file used instead of the board's own at the next hard reset. The ROM set "
                                "is not changed. Empty: the board's own BIOS.");
        bios_vendor->SetExplicitMinSize(BSize(100, B_SIZE_UNSET));
        bios_vendor->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
        bios_vendor->SetTruncation(B_TRUNCATE_END);

        BuildLayout();
        SetToolTips();

        want_waits     = cpu_waitstates;
        want_softfloat = fpu_softfloat != 0;
        want_dynarec   = cpu_use_dynarec != 0;

        /* How the processors run on the host (cpu_smp_mode). Modes 1 and 2
           are for measurements: shown only on a machine set to one, so
           opening Settings does not change it. */
        processors->Add("1", 1);
        processor_threads->Add("CPUs on the same Host CPU Core (Slow)", CPU_SMP_MODE_TURNS);
        if (cpu_smp_mode == CPU_SMP_MODE_LOCKSTEP)
            processor_threads->Add("Separate threads, in turns", CPU_SMP_MODE_LOCKSTEP);
        if (cpu_smp_mode == CPU_SMP_MODE_BARRIER)
            processor_threads->Add("At the same time, barrier every period", CPU_SMP_MODE_BARRIER);
        processor_threads->Add("CPUs on Multiple Host Cores (80\u00b5s - Fast)", CPU_SMP_MODE_CONCURRENT_4);
        processor_threads->Add("CPUs on Multiple Host Cores (160\u00b5s - Faster)", CPU_SMP_MODE_CONCURRENT_8);
        processor_threads->Select(cpu_smp_mode);

        wait_states->Add("Default", 0);
        for (int i = 0; i < 8; i++) {
            char label[32];
            snprintf(label, sizeof(label), "%i wait state%s", i, (i == 1) ? "" : "s");
            wait_states->Add(label, i + 1);
        }

        pit->Add("Auto", -1);
        pit->Add("Accurate", 0);
        pit->Add("Fast", 1);
        pit->Select(pit_mode);

        time_sync_box->SetValue((time_sync & TIME_SYNC_ENABLED) ? B_CONTROL_ON : B_CONTROL_OFF);
        if (time_sync & TIME_SYNC_UTC)
            utc->SetValue(B_CONTROL_ON);
        else
            local_time->SetValue(B_CONTROL_ON);

        if (time_keep_date)
            keep_date->SetValue(B_CONTROL_ON);
        else if (time_fixed_year != 0)
            fixed_year->SetValue(B_CONTROL_ON);
        else if (time_offset_years != 0)
            offset_years->SetValue(B_CONTROL_ON);
        else
            host_date->SetValue(B_CONTROL_ON);

        UpdateTimeControls();
        UpdateGuestYear();

        larger_frames->SetValue(force_10ms ? B_CONTROL_ON : B_CONTROL_OFF);
        smaller_frames->SetValue(force_10ms ? B_CONTROL_OFF : B_CONTROL_ON);
        override_interpreter->SetValue(cpu_override_interpreter ? B_CONTROL_ON : B_CONTROL_OFF);
        legacy_808x->SetValue(cpu_legacy_808x ? B_CONTROL_ON : B_CONTROL_OFF);
        pentium_f00f->SetValue(cpu_pentium_f00f ? B_CONTROL_ON : B_CONTROL_OFF);
        weitek->SetValue(weitek_fpu ? B_CONTROL_ON : B_CONTROL_OFF);
        debug_regs->SetValue(cpu_debug_regs_486 ? B_CONTROL_ON : B_CONTROL_OFF);
        UpdateDebugRegs();

        set_shown(softfloat_warning, false);
        set_shown(debug_regs_warning, cpu_debug_regs_486 != 0);

        accurate_fpu->SetValue(cpu_dyn_accurate_fpu_env ? B_CONTROL_ON : B_CONTROL_OFF);
        block_link->SetValue(cpu_dyn_block_link ? B_CONTROL_ON : B_CONTROL_OFF);
#ifndef USE_DYNAREC
        dynarec->SetEnabled(false);
        dynarec->Hide();
        accurate_fpu->Hide();
        block_link->Hide();
#else
        if (!codegen_has_block_link)
            block_link->Hide();
#endif
        machine_page = this;
    }

    ~MachinePage() override
    {
        if (machine_page == this)
            machine_page = nullptr;
        delete type;
        delete machine_choice;
        delete cpu_family;
        delete cpu_speed;
        delete fpu;
        delete wait_states;
        delete processors;
        delete processor_threads;
        delete pit;
        delete bios_panel;
    }

    /* Filled after the other pages exist, since it tells them the machine. */
    void Start() override
    {
        /* Machine types that have at least one available machine. The
           table has MACHINE_TYPE_MAX entries, indexed by type. */
        bool type_used[MACHINE_TYPE_MAX] = { false };
        for (int i = 0; i < machine_count(); i++) {
            const int t = machine_get_type(i);
            if (machine_available(i) && (t >= 0) && (t < MACHINE_TYPE_MAX))
                type_used[t] = true;
        }
        for (int i = 0; i < MACHINE_TYPE_MAX; i++) {
            if (type_used[i])
                type->Add(machine_types[i].name, machine_types[i].id);
        }
        type->Select(machine_get_type(machine));
        TypeChanged();
    }

    /* SettingsMachine::speedQuery(). */
    void SpeedQuery(speed_machine_t &m) const
    {
        if ((cpu_family->Count() == 0) || (cpu_speed->Count() == 0))
            return;

        const CPU  &c    = cpu_families[cpu_family->Value(0)].cpus[cpu_speed->Value(0)];
        const int32 mode = processor_threads->Value(cpu_smp_mode);

        m.query.cpu_type     = (int) c.cpu_type;
        m.query.mhz          = c.rspeed / 1e6;
        m.query.recompiler   = Checked(dynarec);
        m.query.processors   = ProcessorCount();
        m.query.in_turns     = (mode == CPU_SMP_MODE_TURNS) || (mode == CPU_SMP_MODE_LOCKSTEP);
        m.query.host_threads = (int) std::thread::hardware_concurrency();
        m.softfloat          = Checked(softfloat);
    }

    int SelectedMachine() const { return machine_choice->Value(machine); }

    bool Handle(BMessage *message) override
    {
        switch (message->what) {
            case MSG_MACHINE_TYPE:
                TypeChanged();
                return true;
            case MSG_MACHINE:
                MachineSelected();
                return true;
            case MSG_MACHINE_CFG:
                ConfigureMachine();
                return true;
            case MSG_SEARCH:
                Search();
                return true;
            case MSG_BIOS_TEXT:
                UpdateBiosLine();
                UpdateBiosNote();
                return true;
            case MSG_BIOS_BROWSE:
                BrowseBios();
                return true;
            case MSG_BIOS_FILE:
                {
                    entry_ref ref;
                    BPath     path;
                    if ((message->FindRef("refs", &ref) == B_OK) && (path.SetTo(&ref) == B_OK))
                        custom_bios->SetText(path.Path());
                    return true;
                }
            case MSG_BIOS_CLEAR:
                custom_bios->SetText("");
                return true;
            case MSG_WAIT_STATES:
                want_waits = wait_states->Value(0);
                return true;
            case MSG_PROCESSORS:
                want_processors = processors->Value(1);
                UpdateProcessorThreads();
                return true;
            case MSG_CPU_FAMILY:
                CpuFamilyChanged();
                return true;
            case MSG_CPU_SPEED:
                CpuSpeedChanged();
                return true;
            case MSG_FPU:
                FpuChanged();
                return true;
            case MSG_SOFTFLOAT:
                want_softfloat = softfloat->Value() == B_CONTROL_ON;
                set_shown(softfloat_warning, want_softfloat);
                return true;
            case MSG_DEBUG_REGS:
                set_shown(debug_regs_warning, debug_regs->Value() == B_CONTROL_ON);
                return true;
            case MSG_OVERRIDE_INT:
                UpdateDebugRegs();
                return true;
            case MSG_DYNAREC:
#ifdef USE_DYNAREC
                want_dynarec = dynarec->Value() == B_CONTROL_ON;
                accurate_fpu->SetEnabled(dynarec->Value() == B_CONTROL_ON);
                block_link->SetEnabled(dynarec->Value() == B_CONTROL_ON);
                UpdateDebugRegs();
#endif
                return true;
            case MSG_TIME_SYNC:
            case MSG_DATE_MODE:
                UpdateTimeControls();
                return true;
            case MSG_YEARS_OFFSET:
                years_offset_manipulated = true;
                UpdateGuestYear();
                return true;
            case MSG_FIXED_YEAR:
                fixed_year_manipulated = true;
                return true;
            default:
                return false;
        }
    }

    bool Changed() override
    {
        bool changed = false;

        changed |= (machine != SelectedMachine());
        changed |= !original_config.empty();
        changed |= (CustomBios() != machine_custom_bios);
        changed |= (cpu_smp_requested != ProcessorCount());
        changed |= (cpu_smp_mode != processor_threads->Value(cpu_smp_mode));
        changed |= (cpu_legacy_808x != Checked(legacy_808x));
        changed |= (cpu_pentium_f00f != Checked(pentium_f00f));
        changed |= (weitek_fpu != Checked(weitek));
        changed |= (cpu_f != &cpu_families[cpu_family->Value(0)]);
        changed |= (cpu != cpu_speed->Value(0));
        changed |= (fpu_type != fpu->Value(0));
        changed |= (cpu_override_interpreter != Checked(override_interpreter));
        changed |= (cpu_debug_regs_486 != Checked(debug_regs));
#ifdef USE_DYNAREC
        changed |= (cpu_use_dynarec != Checked(dynarec));
        changed |= (cpu_dyn_accurate_fpu_env != Checked(accurate_fpu));
        changed |= (cpu_dyn_block_link != Checked(block_link));
#endif
        changed |= (fpu_softfloat != Checked(softfloat));
        changed |= (force_10ms != Checked(larger_frames));
        changed |= (mem_size != MemorySize());
        changed |= (cpu_waitstates != (wait_states->field->IsEnabled() ? wait_states->Value(0) : 0));
        changed |= (pit_mode != pit->Value(-1));

        int sync;
        int offset;
        int fixed;
        int keep;
        TimeSyncSettings(sync, offset, fixed, keep);
        changed |= (time_sync != sync);
        changed |= (time_offset_years != offset);
        changed |= (time_fixed_year != fixed);
        changed |= (time_keep_date != keep);

        return changed;
    }

    /* DeviceConfig writes the live configuration, so that what the board
       takes follows it; Cancel puts the options back. */
    void Restore() override
    {
        ini_t ini = config_get_ini();
        for (const auto &device : original_config) {
            const char *section = device.first->name;
            for (const auto &option : device.second) {
                if (!option.second.first)
                    ini_delete_var(ini, section, option.first.c_str());
                else
                    ini_set_string(ini, section, option.first.c_str(), option.second.second.c_str());
            }
            ini_delete_section_if_empty(ini, ini_find_section(ini, section));
        }
        original_config.clear();
    }

    void Save() override
    {
        if (settings_saving_soft())
            return;

        original_config.clear();
        snprintf(machine_custom_bios, MAX_IMAGE_PATH_LEN, "%s", CustomBios().c_str());
        cpu_smp_requested        = ProcessorCount();
        cpu_smp_mode             = processor_threads->Value(cpu_smp_mode);
        cpu_legacy_808x          = Checked(legacy_808x);
        cpu_pentium_f00f         = Checked(pentium_f00f);
        weitek_fpu               = Checked(weitek);
        machine                  = SelectedMachine();
        cpu_f                    = const_cast<cpu_family_t *>(&cpu_families[cpu_family->Value(0)]);
        cpu                      = cpu_speed->Value(0);
        fpu_type                 = fpu->Value(0);
        cpu_override_interpreter = Checked(override_interpreter);
        cpu_debug_regs_486       = Checked(debug_regs);
#ifdef USE_DYNAREC
        cpu_use_dynarec          = Checked(dynarec);
        cpu_dyn_accurate_fpu_env = Checked(accurate_fpu);
        cpu_dyn_block_link       = Checked(block_link);
#endif
        fpu_softfloat            = Checked(softfloat);
        force_10ms               = Checked(larger_frames);
        mem_size                 = MemorySize();
        cpu_waitstates           = wait_states->field->IsEnabled() ? wait_states->Value(0) : 0;
        pit_mode                 = pit->Value(-1);

        TimeSyncSettings(time_sync, time_offset_years, time_fixed_year, time_keep_date);
    }

private:
    static int Checked(const BControl *control) { return (control->Value() == B_CONTROL_ON) ? 1 : 0; }

    /* A tab with Qt's icon for it. */
    static void AddTab(BTabView *tabs, BView *view, const char *label, const char *icon)
    {
        tabs->AddTab(view, settings_icon_tab(view, haiku_icon(icon), label));
    }

    void BuildLayout()
    {
        BTabView *tabs = new BTabView("tabs", B_WIDTH_FROM_LABEL);

        /* Machine tab: machine, memory and the time synchronization group.
           The radio buttons of each group need a parent of their own to
           exclude each other. */
        BGroupView *zone = new BGroupView(B_HORIZONTAL);
        BLayoutBuilder::Group<>(zone)
            .Add(local_time)
            .Add(utc)
            .AddGlue();

        BGridView *date = new BGridView(B_USE_SMALL_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<>(date)
            .Add(host_date, 0, 0, 3)
            .Add(offset_years, 0, 1)
            .Add(years_offset_field, 1, 1)
            .Add(guest_year, 2, 1)
            .Add(fixed_year, 0, 2)
            .Add(fixed_year_field, 1, 2)
            .Add(keep_date, 0, 3, 3)
            .SetColumnWeight(2, 1.0f);

        BBox *time_box = new BBox("time_box");
        time_box->SetLabel(time_sync_box);
        BGridView *time_box_view = new BGridView(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
        BLayoutBuilder::Grid<>(time_box_view)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(time_zone_label, 0, 0)
            .Add(zone, 1, 0)
            .Add(date_label, 0, 1)
            .Add(date, 1, 1)
            .SetColumnWeight(1, 1.0f);
        /* A child view, so the box keeps room for its label. */
        time_box->AddChild(time_box_view);
        time_zone_label->SetExplicitAlignment(BAlignment(B_ALIGN_LEFT, B_ALIGN_TOP));
        date_label->SetExplicitAlignment(BAlignment(B_ALIGN_LEFT, B_ALIGN_TOP));

        BGroupView *machine_tab = new BGroupView(B_VERTICAL);
        BLayoutBuilder::Group<>(machine_tab, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddMenuField(type->field, 0, 0, B_ALIGN_LEFT, 1, 2)
                .AddMenuField(machine_choice->field, 0, 1)
                .Add(configure, 2, 1)
                .Add(new BStringView("bios_label", "BIOS:"), 0, 2)
                .Add(bios_vendor, 1, 2)
                .Add(search, 2, 2)
                .AddTextControl(memory, 0, 3)
                .Add(memory_unit, 2, 3)
                .AddTextControl(custom_bios, 0, 4)
                .AddGroup(B_HORIZONTAL, B_USE_SMALL_SPACING, 2, 4)
                    .Add(new BButton("bios_browse", "Browse" B_UTF8_ELLIPSIS, new BMessage(MSG_BIOS_BROWSE)))
                    .Add(new BButton("bios_clear", "Clear", new BMessage(MSG_BIOS_CLEAR)))
                .End()
                .Add(custom_bios_note, 1, 5, 2)
                .SetColumnWeight(1, 1.0f)
            .End()
            .Add(time_box)
            .AddGlue();
        AddTab(tabs, machine_tab, "Machine", "machine_tab");

        /* Processor tab. */
        BGroupView *cpu_tab = new BGroupView(B_VERTICAL);
        BLayoutBuilder::Group<>(cpu_tab, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddMenuField(cpu_family->field, 0, 0)
                .AddMenuField(cpu_speed->field, 0, 1)
                .AddMenuField(fpu->field, 0, 2)
                .AddMenuField(wait_states->field, 0, 3)
                .AddMenuField(processors->field, 0, 4)
                .AddMenuField(processor_threads->field, 0, 5)
                .SetColumnWeight(1, 1.0f)
            .End()
            .AddGroup(B_HORIZONTAL)
                .Add(softfloat)
                .Add(softfloat_warning)
                .AddGlue()
            .End()
            .Add(weitek)
            .Add(pentium_f00f)
            .AddGlue();
        AddTab(tabs, cpu_tab, "Processor", "processor");

        /* Performance tab. */
        BBox *frame_box = new BBox("frame_box");
        frame_box->SetLabel("CPU frame size");
        BGroupView *frame_box_view = new BGroupView(B_VERTICAL, B_USE_SMALL_SPACING);
        BLayoutBuilder::Group<>(frame_box_view)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(larger_frames)
            .Add(smaller_frames);
        /* A child view, so the box keeps room for its label. */
        frame_box->AddChild(frame_box_view);

        BGroupView *perf_tab = new BGroupView(B_VERTICAL);
        BLayoutBuilder::Group<>(perf_tab, B_VERTICAL, B_USE_SMALL_SPACING)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
                .AddMenuField(pit->field, 0, 0)
                .AddGlue(2, 0)
            .End()
            .Add(override_interpreter)
            .Add(legacy_808x)
            .Add(dynarec)
            .Add(accurate_fpu)
            .Add(block_link)
            .AddGroup(B_HORIZONTAL)
                .Add(debug_regs)
                .Add(debug_regs_warning)
                .AddGlue()
            .End()
            .Add(frame_box)
            .AddGlue();
        AddTab(tabs, perf_tab, "Performance", "performance");

        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_DEFAULT_SPACING)
            .Add(tabs);
    }

    void TypeChanged()
    {
        FillMachines();
        MachineSelected();
    }

    void FillMachines()
    {
        const int t = type->Value(0);

        machine_choice->Clear();
        std::vector<int> ids;
        for (int i = 0; i < machine_count(); i++) {
            if ((machine_get_type(i) == t) && machine_available(i))
                ids.push_back(i);
        }
        std::stable_sort(ids.begin(), ids.end(),
                         [](int a, int b) { return name_less(machines[a].name, machines[b].name); });
        for (int i : ids)
            machine_choice->Add(machines[i].name, i);
        machine_choice->Select(machine);
    }

    void MachineSelected()
    {
        const int m = SelectedMachine();

        configure->SetEnabled(haiku_device_has_config(machine_get_device(m)));
        UpdateBiosLine();
        UpdateBiosNote();
        FillCpus();

        /* Memory, in KB or MB depending on the machine's step; the size
           typed for the machine before, where this one takes it. */
        const uint32_t typed = memory_shown ? static_cast<uint32_t>(strtoul(memory->Text(), nullptr, 10) * divisor) : mem_size;
        memory_shown         = true;
        const int gran = machine_get_ram_granularity(m);
        divisor        = (gran < 1024) ? 1 : 1024;
        memory_unit->SetText((divisor == 1) ? "KB" : "MB");

        uint32_t size = typed;
        if (size < (uint32_t) machine_get_min_ram(m))
            size = machine_get_min_ram(m);
        if (size > (uint32_t) machine_get_max_ram(m))
            size = machine_get_max_ram(m);
        char text[32];
        snprintf(text, sizeof(text), "%u", (unsigned) (size / divisor));
        memory->SetText(text);
        memory->SetEnabled(machine_get_min_ram(m) != machine_get_max_ram(m));

        char tip[96];
        snprintf(tip, sizeof(tip), "%i to %i %s, in steps of %i", machine_get_min_ram(m) / divisor,
                 machine_get_max_ram(m) / divisor, (divisor == 1) ? "KB" : "MB", gran / divisor);
        memory->SetToolTip(tip);

        settings_set_current_machine(m);
        window->MachineChanged(m);
    }

    /* The processors the machine takes, on the one shown before (at first
       the saved one) where it can: also after Configure, whose options can
       change what is eligible. */
    void FillCpus()
    {
        const int m      = SelectedMachine();
        const int before = cpu_family->Value(static_cast<int32>(cpu_f - cpu_families));
        const int speed  = cpu_speed->Value(cpu);
        const bool carry = (cpus_for < 0) || (cpus_for == m) || cpu_family_carries_over(&cpu_families[before], cpus_for, m);

        cpus_for = m;
        cpu_family->Clear();
        int base = -1;
        for (int i = 0; cpu_families[i].package != 0; i++) {
            if (cpu_family_is_eligible(&cpu_families[i], m)) {
                char label[256];
                if ((base < 0) && cpu_family_is_base(&cpu_families[i], m))
                    base = i;
                snprintf(label, sizeof(label), "%s %s", cpu_families[i].manufacturer, cpu_families[i].name);
                cpu_family->Add(label, i);
            }
        }
        /* The machine's basic series, not just the first that fits (a V30 on
           a 286 machine), when the one before does not go on it. */
        cpu_family->Select(((carry && cpu_family->Has(before)) || (base < 0)) ? before : base);
        FillSpeeds((cpu_family->Value(0) == before) ? speed : 0);
    }

    void CpuFamilyChanged() { FillSpeeds((&cpu_families[cpu_family->Value(0)] == cpu_f) ? cpu : 0); }

    void FillSpeeds(int preferred)
    {
        const int           m      = SelectedMachine();
        const cpu_family_t *family = &cpu_families[cpu_family->Value(0)];

        cpu_speed->Clear();
        for (int i = 0; family->cpus[i].cpu_type != 0; i++) {
            if (!cpu_is_eligible(family, i, m))
                continue;
            if (cpu_follows_board(m)) {
                char mhz[16];
                snprintf(mhz, sizeof(mhz), "%u", (unsigned) (cpu_board_speed(m, &family->cpus[i]) / 1000000));
                cpu_speed->Add(mhz, i);
            } else
                cpu_speed->Add(family->cpus[i].name, i);
        }
        cpu_speed->Select(preferred);
        CpuSpeedChanged();
    }

    /* The 386 interpreter always checks the debug registers; only the 486
       interpreter and the recompiler make the checks optional. */
    void UpdateDebugRegs()
    {
        const uint32_t type   = cpu_families[cpu_family->Value(0)].cpus[cpu_speed->Value(0)].cpu_type;
        bool           use486 = !override_interpreter->IsEnabled() || (override_interpreter->Value() == B_CONTROL_ON);

#if defined(USE_DYNAREC) && !defined(USE_GDBSTUB)
        use486 = use486 || (dynarec->Value() == B_CONTROL_ON);
#endif
        debug_regs->SetEnabled((type >= CPU_386SX) && use486);
    }

    void CpuSpeedChanged()
    {
        const int           m      = SelectedMachine();
        const cpu_family_t *family = &cpu_families[cpu_family->Value(0)];
        const int           id     = cpu_speed->Value(0);
        const uint32_t      type   = family->cpus[id].cpu_type;

        /* Wait states only exist on 286-class CPUs (not on the Tandy VIS). */
        const bool waits = (type >= CPU_286) && (type < CPU_386DX) && (machines[m].init != machine_at_tandy_vis_init);
        wait_states->Select(waits ? want_waits : 0);
        wait_states->field->SetEnabled(waits);

#ifdef USE_DYNAREC
        const uint8_t flags = family->cpus[id].cpu_flags;
        if (!(flags & CPU_SUPPORTS_DYNAREC)) {
            dynarec->SetValue(B_CONTROL_OFF);
            dynarec->SetEnabled(false);
            accurate_fpu->SetEnabled(false);
            block_link->SetEnabled(false);
        } else if ((flags & CPU_REQUIRES_DYNAREC) && !cpu_override) {
            dynarec->SetValue(B_CONTROL_ON);
            dynarec->SetEnabled(false);
            accurate_fpu->SetEnabled(true);
            block_link->SetEnabled(true);
        } else {
            dynarec->SetValue(want_dynarec ? B_CONTROL_ON : B_CONTROL_OFF);
            dynarec->SetEnabled(true);
            accurate_fpu->SetEnabled(want_dynarec);
            block_link->SetEnabled(want_dynarec);
        }
#endif

        /* The 486 interpreter only replaces the 286/386 ones of Intel-style
           CPUs. */
        override_interpreter->SetEnabled(!((type < CPU_286) || (type == CPU_IBM486SLC) || (type == CPU_IBM486BL)
                                           || !strcmp(family->manufacturer, "Cyrix")
                                           || !strcmp(family->manufacturer, "ST") || (type > CPU_486DLC)));
        UpdateDebugRegs();

        /* More processors where the board has the sockets and the processor
           can share a bus; the count chosen is kept while they change. */
        const int max_cpus = cpu_smp_cpu_type_capable(family, id) ? cpu_smp_machine_max(m) : 1;
        const int want     = std::max(1, std::min(max_cpus, (want_processors > 0) ? want_processors : cpu_smp_requested));
        processors->Clear();
        for (int n = 1; n <= max_cpus; n++)
            processors->Add(std::to_string(n).c_str(), n);
        processors->Select(want);
        processors->SetEnabled(max_cpus > 1);
        UpdateProcessorThreads();

        /* The processors with the erratum; the Weitek socket is beside a 386DX. */
        pentium_f00f->SetEnabled(cpu_family_has_f00f(family, id));
        weitek->SetEnabled(weitek_cpu_family_ok(family) && !machine_has_flags(m, MACHINE_NO_FPU_SOCKET));

        /* A board without an FPU socket only offers the CPU's own FPU. */
        const bool no_socket = machine_has_flags(m, MACHINE_NO_FPU_SOCKET);
        const int fpu_before = fpu->Value(fpu_type);
        fpu->Clear();
        for (int i = 0; fpu_get_name_from_index(family, id, i) != nullptr; i++) {
            const int t = fpu_get_type_from_index(family, id, i);
            if (no_socket && (t != FPU_NONE) && (t != FPU_INTERNAL))
                continue;
            fpu->Add(fpu_get_name_from_index(family, id, i), t);
        }
        fpu->Select(fpu_before);
        FpuChanged();
    }

    void FpuChanged()
    {
        const int m = SelectedMachine();

        if (fpu->Value(FPU_NONE) == FPU_NONE) {
            softfloat->SetValue(B_CONTROL_OFF);
            softfloat->SetEnabled(false);
        } else {
            const bool only = machine_has_flags(m, MACHINE_SOFTFLOAT_ONLY);
            softfloat->SetValue((only || want_softfloat) ? B_CONTROL_ON : B_CONTROL_OFF);
            softfloat->SetEnabled(!only);
        }
        set_shown(softfloat_warning, softfloat->Value() == B_CONTROL_ON);
    }

    int ProcessorCount() const { return processors->field->IsEnabled() ? processors->Value(1) : 1; }

    /* It means something only with two processors or more. */
    void UpdateProcessorThreads() { processor_threads->SetEnabled(ProcessorCount() > 1); }

    void ConfigureMachine()
    {
        const device_t *device = machine_get_device(SelectedMachine());
        if ((device == nullptr) || (device->config == nullptr))
            return;

        std::map<std::string, std::pair<bool, std::string>> original;
        for (const device_config_t *option = device->config; option->type != CONFIG_END; option++) {
            if (option->name && option->name[0]) {
                const char *value      = config_get_string(const_cast<char *>(device->name), const_cast<char *>(option->name), nullptr);
                original[option->name] = { value != nullptr, value ? value : "" };
            }
        }
        if (!haiku_device_configure(Window(), device, 0))
            return;
        original_config.emplace(device, original); /* the first time's stay */
        if (cpu_follows_board(SelectedMachine())) /* its CPU mode sets the speeds */
            FillSpeeds(0);
        UpdateBiosNote();

        /* The PB810's BIOS choice affects the video, and the IBM 5140's optional
           serial/parallel adapter whether COM1 is present. */
        const int m = SelectedMachine();
        if (!strcmp(machine_get_internal_name_ex(m), "pb810") || (machines[m].init == machine_ibm5140_init)) {
            if (auto *window = dynamic_cast<SettingsWindow *>(Window()))
                window->MachineChanged(m);
        }
    }

    void Search()
    {
        const int m = haiku_machine_search(Window());
        if ((m < 0) || !type->Has(machine_get_type(m)))
            return;
        type->Select(machine_get_type(m));
        FillMachines();
        machine_choice->Select(m);
        MachineSelected();
    }

    std::string CustomBios() const
    {
        std::string text = custom_bios->Text();
        text.erase(0, text.find_first_not_of(" \t"));
        text.erase(text.find_last_not_of(" \t") + 1);
        return text;
    }

    void BrowseBios()
    {
        const std::string now  = CustomBios();
        const size_t      cut  = now.rfind('/');
        const std::string from = (cut == std::string::npos) ? std::string(usr_path) : now.substr(0, cut + 1);
        BMessenger        target(this);
        if (bios_panel == nullptr) {
            BMessage message(MSG_BIOS_FILE);
            bios_panel = new BFilePanel(B_OPEN_PANEL, &target, nullptr, B_FILE_NODE, false, &message);
            bios_panel->Window()->SetTitle("Choose a BIOS image");
        }
        bios_panel->SetPanelDirectory(from.c_str());
        bios_panel->Show();
    }

    void UpdateBiosLine()
    {
        const int   m = SelectedMachine();
        std::string own;
        std::string others;
        for (int i = 0; const char *vendor = machine_get_bios_vendor(m, i); i++) {
            if (i == 0)
                own = vendor;
            else
                others += (others.empty() ? "" : ", ") + std::string(vendor);
        }
        if (own.empty())
            own = "Unknown";
        else if (!others.empty())
            own += " (default); " + others + " selectable in Configure";

        const std::string file = CustomBios();
        if (!file.empty())
            own = "Custom file " + file.substr(file.rfind('/') + 1) + " (the board's own: " + own + ")";
        bios_vendor->SetText(own.c_str());
    }

    /* The size against the BIOS the board asks for: rom.c repeats a smaller
       image through the window and grows the window for a larger one. */
    void UpdateBiosNote()
    {
        std::string path = CustomBios();
        set_shown(custom_bios_note, !path.empty());
        if (path.empty())
            return;
        if (path[0] != '/') {
            const std::string base = usr_path;
            path                   = base + ((base.empty() || (base.back() == '/')) ? "" : "/") + path;
        }

        std::string text;
        bool        warn = true;
        struct stat st;
        if ((stat(path.c_str(), &st) != 0) || !S_ISREG(st.st_mode) || (access(path.c_str(), R_OK) != 0))
            text = "The file cannot be read: the board's own BIOS will be used.";
        else if ((st.st_size <= 0) || (st.st_size > 0x00100000))
            text = "The file must hold 1 byte to 1 MB: the board's own BIOS will be used.";
        else {
            const int64_t   size   = st.st_size;
            const int       m      = SelectedMachine();
            const device_t *dev    = machine_get_device(m);
            bool            choice = false; /* of BIOS, in Configure: its size can change */
            if ((dev != nullptr) && (dev->config != nullptr)) {
                for (const device_config_t *c = dev->config; c->type != CONFIG_END; c++)
                    choice |= (c->type == CONFIG_BIOS) && (c->bios_fits == nullptr);
            }
            if (choice || !bios_sizes.count(m))
                bios_sizes[m] = machine_get_bios_size(m);
            const uint32_t board = bios_sizes[m];

            warn = false;
            if (board == 0)
                text = size_text(size) + ". The board's BIOS size is not known.";
            else if (size == board)
                text = size_text(size) + ", the size of the board's BIOS.";
            else {
                warn = true;
                text = size_text(size)
                    + ((size < board) ? (", smaller than the board's " + size_text(board) + " BIOS: it is repeated to fill the BIOS area.")
                                      : (", larger than the board's " + size_text(board) + " BIOS: the BIOS area is enlarged to "
                                         + size_text(bios_override_window(static_cast<uint32_t>(size))) + "."))
                    + " This may not be a BIOS for this board.";
            }
        }
        const rgb_color colour = warn ? make_color(0xc0, 0, 0) : ui_color(B_PANEL_TEXT_COLOR);
        custom_bios_note->SetFontAndColor(be_plain_font, B_FONT_ALL, &colour);
        custom_bios_note->SetText(text.c_str());
    }

    /* The Qt page's tool tips. */
    void SetToolTips()
    {
        processors->field->SetToolTip("Boards with more than one processor socket can run two or more Intel Pentium, "
                                      "Pentium MMX or P6-family processors, up to the board's count.\nMore processors "
                                      "need the dynamic recompiler; on one host core each runs at about 1/N of the speed of one.");
        processor_threads->field->SetToolTip("How the processors run on the host.\nSame host core: they take turns on "
                                             "one core (the most tested, and runs repeat exactly).\nMultiple host cores: "
                                             "all run at once, each on a host core of its own, much faster;\none may run "
                                             "up to 80 \u00b5s or 160 \u00b5s ahead of the others before it waits.");
        pit->field->SetToolTip("How the emulated programmable interval timer (PIT) works. Some software reads its "
                               "counters for precise timing.\nAuto: Chooses the recommended mode for the selected "
                               "machine.\nAccurate: Advances the counters on every tick like the real chip, but is "
                               "slower.\nFast: Only updates the counters on demand, which may break timing-sensitive software.");
        dynarec->SetToolTip("Translates guest code into host code in blocks instead of interpreting it one instruction "
                            "at a time.\nMuch faster, and required by the fastest processors.");
        override_interpreter->SetToolTip("Runs these processors on the faster interpreter used for the 486 instead of "
                                         "their own, more accurate one.\nHas no effect while the dynamic recompiler is on.");
        legacy_808x->SetToolTip("Runs the 8088, 8086, V20 and V30 on the older 86Box cores instead of the cycle-exact "
                                "XTCE ones. Faster and less accurate.");
        softfloat->SetToolTip("Emulates the FPU's 80-bit arithmetic, rounding and exceptions exactly, instead of the "
                              "faster but less precise 64-bit approximation.");
        accurate_fpu->SetToolTip("Keeps the FPU's last instruction and operand pointers, as saved by FNSTENV and FNSAVE, "
                                 "up to date in recompiled code.\nSome FPU exception handlers and diagnostics need them.");
        debug_regs->SetToolTip("Makes breakpoints set in the debug registers (DR0 to DR7) trigger on 486 and later "
                               "processors.\nOnly needed by debuggers and software that relies on them.");
        pentium_f00f->SetToolTip("Pentium erratum 81: LOCK CMPXCHG8B with a register operand hangs the machine until a "
                                 "reset,\nunless the operating system works around it.");
        weitek->SetToolTip("The Weitek floating-point coprocessor in the socket beside the 386DX, memory-mapped at "
                           "C0000000h;\nprograms use it beside or instead of a 387.");
    }

    /* Qt: updateTimeControlsEnabled(), plus what the checkable group box
       does to its children. */
    void UpdateTimeControls()
    {
        const bool sync = (time_sync_box->Value() == B_CONTROL_ON);

        for (BControl *control : { (BControl *) local_time, (BControl *) utc, (BControl *) host_date,
                                   (BControl *) offset_years, (BControl *) fixed_year, (BControl *) keep_date })
            control->SetEnabled(sync);
        set_label_enabled(time_zone_label, sync);
        set_label_enabled(date_label, sync);

        const bool offset_mode = sync && (offset_years->Value() == B_CONTROL_ON);
        const bool fixed_mode  = sync && (fixed_year->Value() == B_CONTROL_ON);
        years_offset_field->SetEnabled(offset_mode);
        set_label_enabled(guest_year, offset_mode);
        fixed_year_field->SetEnabled(fixed_mode);
    }

    /* The values the fields stand for, clamped like Qt's spin boxes. */
    int YearsOffsetValue() const
    {
        return clamp_int((int) strtol(years_offset_field->Text(), nullptr, 10), offset_min, offset_max);
    }

    int FixedYearValue() const
    {
        return clamp_int((int) strtol(fixed_year_field->Text(), nullptr, 10), 1980, 2099);
    }

    void UpdateGuestYear()
    {
        char text[64];
        snprintf(text, sizeof(text), "(currently %i)", this_year + YearsOffsetValue());
        guest_year->SetText(text);
    }

    /* Qt: timeSyncSettings(). At most one date mode applies; the others
       are cleared. */
    void TimeSyncSettings(int &sync, int &offset, int &fixed, int &keep) const
    {
        sync = TIME_SYNC_DISABLED;
        if (time_sync_box->Value() == B_CONTROL_ON)
            sync = TIME_SYNC_ENABLED | ((utc->Value() == B_CONTROL_ON) ? TIME_SYNC_UTC : 0);

        offset = 0;
        fixed  = 0;
        keep   = (keep_date->Value() == B_CONTROL_ON) ? 1 : 0;
        if (fixed_year->Value() == B_CONTROL_ON)
            fixed = fixed_year_manipulated ? FixedYearValue()
                                           : ((original_fixed_year != 0) ? original_fixed_year : FixedYearValue());
        else if (offset_years->Value() == B_CONTROL_ON)
            offset = years_offset_manipulated ? YearsOffsetValue() : original_years_offset;
    }

    /* The typed size, clamped to the machine's range and rounded down to
       its step, as Qt does. */
    uint32_t MemorySize() const
    {
        const int m    = SelectedMachine();
        const int gran = machine_get_ram_granularity(m);
        const int min  = machine_get_min_ram(m);
        const int max  = machine_get_max_ram(m);

        int64_t size = strtoll(memory->Text(), nullptr, 10) * divisor;
        if (size > min)
            size = min + ((size - min) / gran) * gran;
        if (size < min)
            size = min;
        else if (size > max)
            size = max;
        return static_cast<uint32_t>(size);
    }

    SettingsWindow *window;
    Choice         *type;
    Choice         *machine_choice;
    BButton        *configure;
    BButton        *search;
    BStringView    *bios_vendor;
    BTextControl   *custom_bios;
    BTextView      *custom_bios_note;
    BFilePanel     *bios_panel = nullptr;
    Choice         *cpu_family;
    Choice         *cpu_speed;
    Choice         *fpu;
    Choice         *wait_states;
    Choice         *processors;
    Choice         *processor_threads;
    Choice         *pit;
    BTextControl   *memory;
    BStringView    *memory_unit;
    BCheckBox      *softfloat;
    BStringView    *softfloat_warning;
    BCheckBox      *override_interpreter;
    BCheckBox      *legacy_808x;
    BCheckBox      *pentium_f00f;
    BCheckBox      *weitek;
    BCheckBox      *dynarec;
    BCheckBox      *accurate_fpu;
    BCheckBox      *block_link;
    BCheckBox      *debug_regs;
    BStringView    *debug_regs_warning;
    BRadioButton   *larger_frames;
    BRadioButton   *smaller_frames;
    BCheckBox      *time_sync_box;
    BStringView    *time_zone_label;
    BStringView    *date_label;
    BRadioButton   *local_time;
    BRadioButton   *utc;
    BRadioButton   *host_date;
    BRadioButton   *offset_years;
    BRadioButton   *fixed_year;
    BRadioButton   *keep_date;
    BStringView    *guest_year;
    BTextControl   *years_offset_field = nullptr;
    BTextControl   *fixed_year_field   = nullptr;
    int             divisor            = 1024;
    int             cpus_for           = -1; /* the board the CPU list was last filled for */
    bool            memory_shown       = false;

    /* What the user chose, kept while a machine or processor that cannot
       have it is selected. */
    int  want_waits      = 0;
    int  want_processors = 0;
    bool want_softfloat  = false;
    bool want_dynarec    = false;

    std::map<int, uint32_t> bios_sizes;
    /* Each device configured here: its options as they were, set or not. */
    std::map<const device_t *, std::map<std::string, std::pair<bool, std::string>>> original_config;

    int  this_year                = 0;
    int  offset_min               = 0;
    int  offset_max               = 0;
    int  original_years_offset    = 0;
    int  original_fixed_year      = 0;
    bool years_offset_manipulated = false;
    bool fixed_year_manipulated   = false;
};


void
settings_machine_speed_query(speed_machine_t &m)
{
    if (machine_page != nullptr)
        machine_page->SpeedQuery(m);
}

SettingsPage *
create_machine_page(SettingsWindow *window)
{
    return new MachinePage(window);
}
