/* Exercise the shared pacing loop with a deterministic host clock. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/nvr.h>
#include <beige/plat.h>
#include <beige/runctl.h>
#include <beige/thread.h>
#include <beige/ui.h>

volatile int cpu_thread_run = 1;
volatile int is_quit;
__thread int is_cpu_thread;
int          dopause;
int          force_10ms;
int          framecountx;
int          hard_reset_pending;
int          io_turbo_throttle;
int          nvr_dosave = 1;
int          time_sync;

static uint32_t host_ms;
static uint32_t guest_ms;
static uint32_t nvr_saved_ms;
static int      failed;

uint64_t plat_get_ns(void) { return host_ms * 1000000ULL; }
uint32_t plat_get_ticks(void) { return host_ms; }
void plat_delay_ms(uint32_t count) { host_ms += count; }

void
pc_run(void)
{
    const uint32_t block_ms = force_10ms ? 10 : 1;
    guest_ms += block_ms;
    runctl_thread_quantum_done(block_ms * 1000);
}

int
nvr_save(void)
{
    nvr_saved_ms = guest_ms;
    return 0;
}

void nvr_time_sync(void) {}
void pc_reset_hard_close(void) {}
void pc_reset_hard_init(void) {}
event_t *thread_create_event(void) { return NULL; }
void thread_destroy_event(event_t *event) { (void) event; }
void thread_set_event(event_t *event) { (void) event; }
int thread_wait_event(event_t *event, int timeout) { (void) event; (void) timeout; return 0; }
void ui_notify(int what) { (void) what; }
/* Beige: the profiler and the debug command file (runctl.c). */
void cpu_profile_start(void) {}
void cpu_profile_stop(void) {}
void debug_cmd_poll(void) {}

static void
check_time(const char *phase, uint32_t expected_ms)
{
    if (guest_ms != expected_ms) {
        fprintf(stderr, "%s: expected %u ms of guest time, got %u ms\n", phase, expected_ms, guest_ms);
        failed = 1;
    }
}

static void
pass(void)
{
    /* The delay advances the clock before the pass hook, so the CPU has
       paid the debt through host_ms - 1 when we sample here. */
    if (host_ms == 1001) {
        check_time("before block-size change", 1000);
        runctl_pause(RUN_PAUSE_DIALOG);
    } else if ((host_ms == 1002) && runctl_paused()) {
        check_time("while paused", 1000);
        force_10ms = !force_10ms;
        runctl_resume(RUN_PAUSE_DIALOG);
    } else if (host_ms == 2001) {
        check_time("after block-size change", 2000);
        if (nvr_saved_ms != 2000) {
            fprintf(stderr, "expected NVR save at 2000 ms, got %u ms\n", nvr_saved_ms);
            failed = 1;
        }
        runctl_request_stop();
    }
}

static void
check_sync(const char *phase, int expected)
{
    if (!!(runctl_pause_reasons() & RUN_PAUSE_SYNC) != expected) {
        fprintf(stderr, "%s: expected RUN_PAUSE_SYNC %s\n", phase, expected ? "set" : "clear");
        failed = 1;
    }
}

/* RUN_PAUSE_SYNC holds nest across holders, an extra release is ignored, and
   the CPU thread's own holds do nothing. */
static int
sync_nesting(void)
{
    runctl_sync_pause();
    runctl_sync_pause();
    check_sync("two holders", 1);
    runctl_sync_resume();
    check_sync("one holder left", 1);
    runctl_sync_resume();
    check_sync("no holders", 0);
    runctl_sync_resume();
    check_sync("unbalanced resume", 0);
    runctl_sync_pause();
    check_sync("held after unbalanced resume", 1);
    runctl_sync_resume();
    check_sync("released after unbalanced resume", 0);

    is_cpu_thread = 1;
    runctl_sync_pause();
    check_sync("pause on the CPU thread", 0);
    is_cpu_thread = 0;
    runctl_sync_pause();
    is_cpu_thread = 1;
    runctl_sync_resume();
    check_sync("resume on the CPU thread", 1);
    is_cpu_thread = 0;
    runctl_sync_resume();
    check_sync("released off the CPU thread", 0);
    return failed;
}

static void
check_state(const char *phase, run_state_t expected)
{
    if (runctl_state() != expected) {
        fprintf(stderr, "%s: expected state %d, got %d\n", phase, (int) expected, (int) runctl_state());
        failed = 1;
    }
}

/* Beige: automation's claim over the user's controls (9084, automation.c's
   hold/step/release). A user pause made before the claim is ignored while
   automation holds and steps, the user's toggles are locked, and the pause is
   in effect again after release. */
static int
claim(void)
{
    run_status_t st;

    runctl_thread_starting();
    runctl_thread_started();
    check_state("running", RUN_RUNNING);
    runctl_toggle_pause();
    check_state("user pause", RUN_PAUSED);

    runctl_claim(RUN_CLAIM_AUTOMATION);
    runctl_set_hold(1, 0);
    check_state("held", RUN_PAUSED);
    runctl_status(&st);
    if (runctl_can_toggle_pause(&st) || runctl_can_toggle_fast_forward(&st)) {
        fprintf(stderr, "held: the user's controls are not locked\n");
        failed = 1;
    }
    runctl_toggle_pause(); /* locked: no effect */
    if (!(runctl_pause_reasons() & RUN_PAUSE_USER)) {
        fprintf(stderr, "held: a locked toggle cleared the user's pause\n");
        failed = 1;
    }

    runctl_set_hold(0, 1); /* a step from held */
    check_state("stepping", RUN_RUNNING);
    if (runctl_mode() != RUN_MODE_FAST) {
        fprintf(stderr, "stepping: not unpaced\n");
        failed = 1;
    }
    runctl_set_hold(1, 0);
    check_state("held again", RUN_PAUSED);

    if (!(runctl_unclaim(RUN_CLAIM_AUTOMATION) & RUN_PAUSE_USER)) {
        fprintf(stderr, "release: the user's pause is not reported back\n");
        failed = 1;
    }
    check_state("released", RUN_PAUSED);
    if (runctl_mode() != RUN_MODE_REALTIME) {
        fprintf(stderr, "released: still fast\n");
        failed = 1;
    }
    runctl_toggle_pause();
    check_state("user resume", RUN_RUNNING);
    return failed;
}

int
main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    if (!strcmp(argv[1], "sync"))
        return sync_nesting();
    if (!strcmp(argv[1], "claim"))
        return claim();
    force_10ms = !strcmp(argv[1], "large");
    runctl_thread_starting();
    runctl_thread_run_loop(pass);
    return failed;
}
