/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: run control (see haiku_runctl.hpp).
 *
 *          Pausing is Beige's: every reason the UI pauses for is a bit in
 *          `reasons`, and the machine is paused (do_pause()) while any bit
 *          is set. do_pause(1) waits for the emulation thread to acknowledge
 *          at its pause point, so after runctl_pause_wait() the caller may
 *          touch machine state. plat_pause() and plat_fast_forward(), which
 *          the core calls (automation, warnings), go through here too.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#include <atomic>
#include <chrono>
#include <mutex>

#include <OS.h>

extern "C" {
#include <beige/beige.h>
#include <beige/plat.h>
#include <beige/ui.h>
#include <beige/timer.h>
#include <beige/io.h>
#include <beige/nvr.h>
#include <beige/gdbstub.h>
#include <beige/automation.h>
#include <beige/debug_cmd.h>
#include "cpu_profile.h"
}

#include "haiku_runctl.hpp"

/* haiku_ui.cpp (ui.h does not declare it; sdl_plat.c uses it too). */
extern "C" char *ui_window_title(char *str);

/* The fast forward flag the SDL and Qt mains define (cpu_thread_run is in
   haiku_platform.cpp). */
extern "C" {
bool fast_forward = false;
}

static std::recursive_mutex     lock;
static uint32_t                 reasons = 0;
static std::atomic<int>         state { RUN_STOPPED };
static std::atomic<int>         last_speed { 100 };
static char                     user_title[512];

static void
apply_locked(uint32_t old_reasons)
{
    const bool was = old_reasons != 0;
    const bool now = reasons != 0;

    if (was == now)
        return;

    if (!now && (time_sync & TIME_SYNC_ENABLED))
        nvr_time_sync();

    /* do_pause(1) waits for the emulation thread; with none (or from it)
       only set the flag, as Qt's plat_pause() does (p = 2). */
    const bool thread = (state.load() == RUN_RUNNING) || (state.load() == RUN_PAUSED);
    if (now)
        do_pause((thread && !is_cpu_thread) ? 1 : 2);
    else
        do_pause(0);

    if (thread)
        state.store(now ? RUN_PAUSED : RUN_RUNNING);

    if (now && mouse_capture)
        plat_mouse_capture(0);

    ui_emu_status(last_speed.load());
}

static void
change(uint32_t set, uint32_t clear)
{
    std::lock_guard<std::recursive_mutex> guard(lock);
    const uint32_t old = reasons;
    const uint32_t old_user = old & RUN_PAUSE_USER;

    reasons = (reasons | set) & ~clear;

    /* The title shows " - PAUSED" for a pause the user asked for, as in
       the other UIs; dialog and sync pauses are not shown. */
    const uint32_t new_user = reasons & RUN_PAUSE_USER;
    if (new_user != old_user) {
        if (new_user) {
            strncpy(user_title, ui_window_title(nullptr), sizeof(user_title) - 1);
            char title[600];
            snprintf(title, sizeof(title), "%s - PAUSED", user_title);
            ui_window_title(title);
        } else if (user_title[0])
            ui_window_title(user_title);
    }

    apply_locked(old);
}

void
runctl_pause(run_pause_t reason)
{
    change(reason, 0);
}

void
runctl_pause_wait(run_pause_t reason)
{
    /* do_pause(1) already waited for the acknowledgement. */
    change(reason, 0);
}

void
runctl_resume(run_pause_t reason)
{
    change(0, reason);
}

void
runctl_pause_user_toggle(void)
{
    if (runctl_pause_reasons() & RUN_PAUSE_USER)
        change(0, RUN_PAUSE_USER | RUN_PAUSE_FOCUS);
    else
        change(RUN_PAUSE_USER, 0);
}

uint32_t
runctl_pause_reasons(void)
{
    std::lock_guard<std::recursive_mutex> guard(lock);
    return reasons;
}

int
runctl_paused(void)
{
    return dopause ? 1 : 0;
}

void
runctl_set_mode(run_mode_t mode)
{
    fast_forward = (mode == RUN_MODE_FAST);
    ui_emu_status(last_speed.load());
}

run_mode_t
runctl_mode(void)
{
    return fast_forward ? RUN_MODE_FAST : RUN_MODE_REALTIME;
}

void
runctl_fast_forward_toggle(void)
{
    runctl_set_mode(fast_forward ? RUN_MODE_REALTIME : RUN_MODE_FAST);
}

run_state_t
runctl_state(void)
{
    const int s = state.load();
    if ((s == RUN_RUNNING) && dopause)
        return RUN_PAUSED;
    return static_cast<run_state_t>(s);
}

void
runctl_request_stop(void)
{
    const int s = state.load();
    if ((s != RUN_STOPPED) && (s != RUN_STOPPING))
        state.store(RUN_STOPPING);
    cpu_thread_run = 0;
}

void
runctl_thread_starting(void)
{
    cpu_thread_run = 1;
    state.store(RUN_STARTING);

    /* Beige starts paused (dopause = 1 in beige.c); Qt's main un-pauses
       with plat_pause(0) after pc_reset_hard_init(). Do the same unless
       the UI already asked for a pause. */
    std::lock_guard<std::recursive_mutex> guard(lock);
    if (reasons == 0)
        do_pause(0);
}

void
runctl_call(void (*fn)(void *arg), void *arg)
{
    runctl_call_wait(fn, arg);
}

void
runctl_call_wait(void (*fn)(void *arg), void *arg)
{
    const int s = state.load();
    if (is_cpu_thread || (s == RUN_STOPPED) || (s == RUN_STOPPING)) {
        fn(arg);
        return;
    }
    runctl_pause_wait(RUN_PAUSE_SYNC);
    fn(arg);
    runctl_resume(RUN_PAUSE_SYNC);
}

int
runctl_speed(void)
{
    return last_speed.load();
}

void
runctl_speed_set(int speed_percent)
{
    last_speed.store(speed_percent);
}

/* The core's pause and fast forward (automation, warnings, the VM manager). */
extern "C" void
plat_pause(int p)
{
    if (p)
        change(RUN_PAUSE_USER, 0);
    else
        change(0, RUN_PAUSE_USER | RUN_PAUSE_FOCUS);
}

extern "C" void
plat_fast_forward(int on)
{
    runctl_set_mode(on ? RUN_MODE_FAST : RUN_MODE_REALTIME);
}

static uint64_t
now_ns(void)
{
    return static_cast<uint64_t>(system_time()) * 1000ULL;
}

/* Qt's main_thread_fn (qt_main.cpp), without Qt. */
void
runctl_run_loop(void (*pass)(void))
{
    const int64_t quantum_ns  = force_10ms ? 10000000LL : 1000000LL;
    /* Upstream PR 8829 (19737f5f4, upstream's runctl): the thread catches up on
       up to 250 ms behind, not 50 ms, still one pc_run() per pass: code run for
       the first time can cost far more than its emulated time for a while. The
       Turbo IDE throttle keeps its 25 ms. */
    const int64_t max_debt_ns = 250000000LL;
    const int64_t turbo_debt_ns = 25000000LL;
    int64_t       debt_ns     = 0;
    int           frames      = 0;
    int           turbo_ok    = 0;
    uint64_t      old_ns      = now_ns();

    is_cpu_thread = 1;
    set_thread_priority(find_thread(nullptr), B_URGENT_DISPLAY_PRIORITY);
    state.store(dopause ? RUN_PAUSED : RUN_RUNNING);
    cpu_profile_start();

    while (!is_quit && cpu_thread_run) {
        const uint64_t new_ns = now_ns();
        debt_ns += static_cast<int64_t>(new_ns - old_ns);
        old_ns = new_ns;
        if (debt_ns > max_debt_ns)
            debt_ns = max_debt_ns;
#ifdef USE_GDBSTUB
        if (gdbstub_next_asap && (debt_ns < quantum_ns))
            debt_ns = quantum_ns;
#endif
        automation_poll();
        const int automation = automation_run_state();
        if (((debt_ns >= quantum_ns) || fast_forward || (automation == AUTOMATION_RUN)) && !dopause
            && (automation != AUTOMATION_HOLD)) {
            pc_run();
            automation_quantum();

            /* Every 2 emulated seconds the NVR is saved. */
            if ((++frames >= (force_10ms ? 200 : 2000)) && nvr_dosave) {
                nvr_save();
                nvr_dosave = 0;
                frames     = 0;
            }

            if (automation == AUTOMATION_RUN)
                debt_ns = 0;
            else if (!fast_forward && (debt_ns >= quantum_ns))
                debt_ns -= quantum_ns;
            else
                debt_ns = 0;

            if (debt_ns >= turbo_debt_ns) {
                io_turbo_throttle = 1;
                turbo_ok          = 0;
            } else if (io_turbo_throttle && (debt_ns < quantum_ns)) {
                if (++turbo_ok >= 500)
                    io_turbo_throttle = 0;
            }
        } else {
            if (hard_reset_pending) {
                hard_reset_pending = 0;
                pc_reset_hard_close();
                pc_reset_hard_init();
            }

            if (dopause)
                ack_pause();

            gdbstub_poll();

            if (dopause)
                debug_cmd_poll();

            plat_delay_ms(1);
        }

        if (pass)
            pass();
    }

    cpu_profile_stop();
    state.store(RUN_STOPPED);
}
