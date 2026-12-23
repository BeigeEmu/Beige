/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the speed light of the Settings window,
 *          and the host's speed behind it (qt_speedlight.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic> /* before the core headers: plat.h and video.h include it under C++ */
#include <Button.h>
#include <DateFormat.h>
#include <GradientRadial.h>
#include <LayoutBuilder.h>
#include <Messenger.h>
#include <OS.h>
#include <String.h>
#include <StringView.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "haiku_speedlight.hpp"
#include "haiku_vmmanager_system.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/plat.h>
}

extern "C" char **environ;

enum : uint32 {
    MSG_SPEED_START   = 'swss',
    MSG_SPEED_CHANGED = 'swsc',
    MSG_SPEED_TEST    = 'swst',
};

/* --- The host's speed (HostSpeed in qt_speedlight.cpp) ----------------- */

enum speed_state {
    SPEED_UNKNOWN,
    SPEED_TESTING,
    SPEED_READY,
    SPEED_FAILED,
};

/* A test takes about two seconds; a host too slow for this has its answer. */
static const bigtime_t test_timeout = 30000000;

static std::mutex  speed_lock; /* for all of these */
static speed_state speed_current = SPEED_UNKNOWN;
static hostspeed_t speed_result  = {};
static time_t      speed_tested  = 0;
static pid_t       speed_child   = -1;
static uint32      speed_run     = 0; /* a test that was called off has an older number */
static std::string speed_out;
static BMessenger  speed_listener;

static std::string
speed_ini_path()
{
    char dir[1024] = { 0 };

    plat_get_global_config_dir(dir, sizeof(dir) - 1);
    return std::string(dir) + "host-speed.ini";
}

/* The hardware a result belongs to, as the Qt UI writes it. */
static std::string
speed_host_name()
{
    char        cpu[256] = { 0 };
    std::string name;
    system_info info;

    plat_get_cpu_string(cpu, 255);
    for (const char *c = cpu; *c != '\0'; c++) { /* QString::simplified() */
        if (*c != ' ')
            name += *c;
        else if (!name.empty() && (name.back() != ' '))
            name += ' ';
    }
    while (!name.empty() && (name.back() == ' '))
        name.pop_back();

    get_system_info(&info);
    return name + " x" + std::to_string(info.cpu_count);
}

static bool
speed_load()
{
    ini_t ini = ini_read(speed_ini_path().c_str());
    if (ini == nullptr)
        return false;

    const char *host   = ini_get_string(ini, "General", "host", const_cast<char *>(""));
    const char *tested = ini_get_string(ini, "General", "tested", const_cast<char *>(""));
    hostspeed_t r      = {};
    const bool  usable = (ini_get_int(ini, "General", "version", 0) == HOSTSPEED_VERSION) && (speed_host_name() == host);
    if (usable) {
        struct tm t = {};

        r.cpu_mhz    = ini_get_double(ini, "General", "cpu_mhz", 0.0);
        r.sse_mhz    = ini_get_double(ini, "General", "sse_mhz", 0.0);
        r.interp_mhz = ini_get_double(ini, "General", "interp_mhz", 0.0);
        r.gpu_score  = ini_get_double(ini, "General", "gpu_score", 0.0);
        if (sscanf(tested, "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) == 6) {
            t.tm_year -= 1900;
            t.tm_mon--;
            t.tm_isdst   = -1;
            speed_tested = mktime(&t);
        }
    }
    ini_close(ini);
    if (r.cpu_mhz <= 0.0)
        return false;
    speed_result = r;
    return true;
}

static void
speed_save()
{
    char      tested[32];
    struct tm t;
    ini_t     ini = ini_new();

    localtime_r(&speed_tested, &t);
    strftime(tested, sizeof(tested), "%Y-%m-%dT%H:%M:%S", &t);
    ini_set_int(ini, "General", "version", HOSTSPEED_VERSION);
    ini_set_string(ini, "General", "host", speed_host_name().c_str());
    ini_set_string(ini, "General", "tested", tested);
    ini_set_double(ini, "General", "cpu_mhz", speed_result.cpu_mhz);
    ini_set_double(ini, "General", "sse_mhz", speed_result.sse_mhz);
    ini_set_double(ini, "General", "interp_mhz", speed_result.interp_mhz);
    ini_set_double(ini, "General", "gpu_score", speed_result.gpu_score);
    ini_write(ini, speed_ini_path().c_str());
    ini_close(ini);
}

/* Whatever the test wrote counts, also when a graphics driver ended it. */
static void
speed_finished()
{
    hostspeed_t r       = {};
    int         version = 0;
    char        line[128];

    if (FILE *f = fopen(speed_out.c_str(), "r")) {
        while (fgets(line, sizeof(line), f) != nullptr) {
            char *value = strchr(line, '=');
            if (value == nullptr)
                continue;
            *value++ = '\0';
            if (!strcmp(line, "version"))
                version = atoi(value);
            else if (!strcmp(line, "cpu_mhz"))
                r.cpu_mhz = atof(value);
            else if (!strcmp(line, "sse_mhz"))
                r.sse_mhz = atof(value);
            else if (!strcmp(line, "interp_mhz"))
                r.interp_mhz = atof(value);
            else if (!strcmp(line, "gpu_score"))
                r.gpu_score = atof(value);
        }
        fclose(f);
    }
    unlink(speed_out.c_str());

    if ((version == HOSTSPEED_VERSION) && (r.cpu_mhz > 0.0)) {
        speed_result  = r;
        speed_tested  = time(nullptr);
        speed_current = SPEED_READY;
        speed_save();
    } else
        speed_current = (speed_result.cpu_mhz > 0.0) ? SPEED_READY : SPEED_FAILED;
}

/* Waits for a test's process. One that was called off is only reaped. */
static void
speed_wait(pid_t child, uint32 run)
{
    const bigtime_t end = system_time() + test_timeout;

    for (;;) {
        {
            std::lock_guard<std::mutex> guard(speed_lock);
            int                         status = 0;
            const pid_t                 done   = waitpid(child, &status, WNOHANG);

            if ((done == child) || ((done < 0) && (errno != EINTR))) {
                if (run != speed_run)
                    return;
                speed_child = -1;
                speed_finished();
                speed_listener.SendMessage(MSG_SPEED_CHANGED);
                return;
            }
            if (system_time() > end)
                kill(child, SIGKILL);
        }
        snooze(50000);
    }
}

/* With the lock held. */
static void
speed_test()
{
    if (speed_child >= 0)
        return;

    char dir[256] = { 0 };
    plat_get_temp_dir(dir, sizeof(dir) - 1);
    speed_out = std::string(dir) + "beige-host-speed-" + std::to_string(getpid()) + ".txt";
    unlink(speed_out.c_str());

    std::string program = vmm_executable_path();
    std::string option  = "--host-speed";
    char       *argv[]  = { &program[0], &option[0], &speed_out[0], nullptr };

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    const int result = posix_spawn(&speed_child, program.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);

    speed_run++;
    if (result != 0) {
        speed_child = -1;
        speed_finished();
        return;
    }
    speed_current = SPEED_TESTING;
    std::thread(speed_wait, speed_child, speed_run).detach();
}

/* The window closed: a test would run beside the machine that goes on, or
   outlive the program. The next window starts it again. */
static void
speed_call_off()
{
    std::lock_guard<std::mutex> guard(speed_lock);

    speed_listener = BMessenger();
    if (speed_child < 0)
        return;
    speed_run++;
    kill(speed_child, SIGKILL);
    unlink(speed_out.c_str());
    speed_child   = -1;
    speed_current = (speed_result.cpu_mhz > 0.0) ? SPEED_READY : SPEED_UNKNOWN;
}

/* --- The light --------------------------------------------------------- */

class LightView : public BView {
public:
    LightView()
        : BView("speed_light", B_WILL_DRAW)
        , color(make_color(0x90, 0x90, 0x90))
    {
        font_height fh;
        be_plain_font->GetHeight(&fh);
        const float size = std::max(12.0f, ceilf(fh.ascent + fh.descent)) + 1;
        SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
        SetExplicitSize(BSize(size, size));
    }

    void SetColor(rgb_color c)
    {
        color = c;
        Invalidate();
    }

    void Draw(BRect) override
    {
        const BRect     circle = Bounds().InsetByCopy(1, 1);
        const float     size   = circle.Width();
        BGradientRadial shine(BPoint(circle.left + (size * 0.38f), circle.top + (size * 0.33f)), size * 0.7f);

        shine.AddColor(tint_color(color, B_LIGHTEN_1_TINT), 0);
        shine.AddColor(color, 153);
        shine.AddColor(tint_color(color, B_DARKEN_1_TINT), 255);
        FillEllipse(circle, shine);
        SetHighColor(tint_color(color, B_DARKEN_3_TINT));
        StrokeEllipse(circle);
    }

private:
    rgb_color color;
};

static const char *const text_green   = "Estimated speed: should keep 100%";
static const char *const text_orange  = "Estimated speed: may drop below 100%";
static const char *const text_red     = "Estimated speed: unlikely to keep 100%";
static const char *const text_testing = "Estimated speed: testing this computer" B_UTF8_ELLIPSIS;
static const char *const text_failed  = "Estimated speed: the test failed";
static const char *const text_none    = "Estimated speed: no estimate";

SpeedLight::SpeedLight()
    : BView("speed", 0)
    , light(new LightView())
    , text(new BStringView("speed_text", text_testing))
    , again(new BButton("speed_test", "Test again", new BMessage(MSG_SPEED_TEST)))
{
    /* Room for the longest text, so the window keeps its size. */
    float width = 0;
    for (const char *t : { text_green, text_orange, text_red, text_testing, text_failed, text_none })
        width = std::max(width, ceilf(be_plain_font->StringWidth(t)));
    text->SetExplicitSize(BSize(width + 2, B_SIZE_UNSET));

    again->SetFlat(true);
    again->SetToolTip("Measure this computer's speed again (about two seconds)");

    SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
    BLayoutBuilder::Group<>(this, B_HORIZONTAL, B_USE_SMALL_SPACING)
        .Add(light)
        .Add(text)
        .Add(again);
}

SpeedLight::~SpeedLight()
{
    speed_call_off();
}

void
SpeedLight::AttachedToWindow()
{
    BView::AttachedToWindow();
    again->SetTarget(this);
    /* Handled once the window runs: making its pages takes a while, and a
       test should not have to share the processor with that. */
    BMessenger(this).SendMessage(MSG_SPEED_START);
    Refresh();
}

void
SpeedLight::MessageReceived(BMessage *message)
{
    switch (message->what) {
        case MSG_SPEED_START:
            {
                std::lock_guard<std::mutex> guard(speed_lock);
                speed_listener = BMessenger(this);
                if (speed_current == SPEED_UNKNOWN) {
                    if (speed_load())
                        speed_current = SPEED_READY;
                    else
                        speed_test();
                }
            }
            Refresh();
            break;
        case MSG_SPEED_TEST:
            {
                std::lock_guard<std::mutex> guard(speed_lock);
                speed_test();
            }
            Refresh();
            break;
        case MSG_SPEED_CHANGED:
            Refresh();
            break;
        default:
            BView::MessageReceived(message);
            break;
    }
}

void
SpeedLight::SetMachine(const speed_machine_t &m)
{
    machine = m;
    Refresh();
}

/* SpeedLight::refresh() of the Qt UI: the same texts. */
void
SpeedLight::Refresh()
{
    speed_state          state;
    hostspeed_t          host;
    time_t               tested;
    hostspeed_estimate_t e     = {};
    rgb_color            color = make_color(0x90, 0x90, 0x90);
    const char          *line;
    std::string          tip;

    {
        std::lock_guard<std::mutex> guard(speed_lock);
        state  = speed_current;
        host   = speed_result;
        tested = speed_tested;
    }
    if (state == SPEED_READY)
        hostspeed_estimate(&host, &machine.query, &e);

    /* Colour alone does not tell everyone apart: the text says it too. */
    switch (e.light) {
        case HOSTSPEED_LIGHT_GREEN:
            color = make_color(0x2e, 0xb0, 0x4a);
            line  = text_green;
            break;
        case HOSTSPEED_LIGHT_ORANGE:
            color = make_color(0xf0, 0x90, 0x10);
            line  = text_orange;
            break;
        case HOSTSPEED_LIGHT_RED:
            color = make_color(0xd8, 0x30, 0x2c);
            line  = text_red;
            break;
        default:
            line = ((state == SPEED_TESTING) || (state == SPEED_UNKNOWN)) ? text_testing
                 : (state == SPEED_FAILED) ? text_failed : text_none;
            break;
    }

    const auto add = [&tip](const std::string &t) {
        if (!tip.empty())
            tip += '\n';
        tip += t;
    };
    if (e.light != HOSTSPEED_LIGHT_UNKNOWN) {
        const std::string percent = std::to_string(lround(e.margin * 100.0)) + "%";

        if (e.limit == HOSTSPEED_LIMIT_VIDEO) {
            add("Slowest part: 3D on the " + machine.video_names[e.limit_video] + ", about " + percent
                + " of full speed under full load.");
            if (e.gpu_would_help)
                add("Drawing its 3D on the host GPU (Vulkan), an option of the card, should help.");
            add("2D and DOS programs may still run at full speed.");
        } else if (e.limit == HOSTSPEED_LIMIT_SSE)
            add("Programs that use SSE may run at about " + percent + ". Others should keep 100%.");
        else
            add("Slowest part: the processor, about " + percent + " of full speed under full load.");
        if (e.light == HOSTSPEED_LIGHT_RED)
            add("Programs that do not load the machine fully can still run at 100%.");
        if (e.video_unmeasured)
            add("A fitted 3D card has not been measured; its 3D is not part of the estimate.");
        if (e.gpu_missing)
            add("Vulkan did not work on this computer; 3D is taken as drawn on the CPU.");
        if (machine.softfloat)
            add("SoftFloat FPU is slower than this estimate.");

        BString date;
        BDateFormat().Format(date, tested, B_SHORT_DATE_FORMAT);
        add(std::string("This is an estimate from a short test of this computer on ") + date.String() + ".");
    } else if (state == SPEED_READY)
        add("Processors before the 386 are not estimated.");
    else if (state == SPEED_FAILED)
        add("This computer's speed could not be measured.");

    light->SetColor(color);
    if (strcmp(text->Text(), line) != 0)
        text->SetText(line);
    light->SetToolTip(tip.empty() ? nullptr : tip.c_str());
    text->SetToolTip(tip.empty() ? nullptr : tip.c_str());
    again->SetEnabled(state != SPEED_TESTING);
}
