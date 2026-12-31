/*
 * Beige  A fork of 86Box with extra features.
 *
 *        The ALR 6X6's health monitor: the processors' load it gives the
 *        front panel and the host (SysActivity2, 18h; SysActivity, 0Ch).
 *
 *        Released under the GNU General Public License version 2 or
 *        later.  See COPYING for more information.
 */
#include "../../src/device/alr_panel.c"

int               cpu_smp_count = 6;
volatile uint32_t hdd_activity;

static int      state[8];
static int      not_halted0;
static uint32_t turns[8];
static uint32_t halted[8];
static uint32_t pauses[8];
static int      failures;

int
cpu_smp_state(int n)
{
    return state[n];
}

int
cpu_smp_not_halted(int n)
{
    return (n == 0) ? not_halted0 : 0;
}

void
cpu_smp_turn_counts(int n, uint32_t *t, uint32_t *h)
{
    *t = turns[n];
    *h = halted[n];
}

uint32_t
cpu_smp_pause_count(int n)
{
    return pauses[n];
}

/* What the panel itself needs, not run here. */
ini_t         config_get_ini(void) { return NULL; }
ini_section_t ini_find_section(ini_t ini, const char *name) { (void) ini; (void) name; return NULL; }
char         *ini_section_get_string(ini_section_t s, const char *name, char *def) { (void) s; (void) name; return def; }
FILE       *rom_fopen(const char *fn, char *mode) { (void) fn; (void) mode; return NULL; }
void        pclog(const char *fmt, ...) { (void) fmt; }
void        mcs51_reset(mcs51_t *c) { (void) c; }
int         mcs51_run(mcs51_t *c, int cycles) { (void) c; return cycles; }
mutex_t    *thread_create_mutex(void) { return NULL; }
void        thread_close_mutex(mutex_t *m) { (void) m; }
int         thread_wait_mutex(mutex_t *m) { (void) m; return 1; }
int         thread_release_mutex(mutex_t *m) { (void) m; return 1; }
void        timer_add(pc_timer_t *t, void (*cb)(void *p), void *p, int start) { (void) t; (void) cb; (void) p; (void) start; }
void        timer_on_auto(pc_timer_t *t, double period) { (void) t; (void) period; }

enum { HALTED, RUNNING, SPINNING, NO_TURN };

/* ms milliseconds with processors 2 to 6 all doing the same */
static void
run(int ms, int what)
{
    while (ms--) {
        for (int i = 1; i < cpu_smp_count; i++) {
            if (what == NO_TURN)
                continue;
            turns[i] += 50;
            halted[i] += (what == HALTED) ? 50 : 0;
            pauses[i] += (what == SPINNING) ? 1000 : 0;
        }
        shm_sample_activity();
    }
}

static void
set_state(int s)
{
    for (int i = 1; i < 8; i++)
        state[i] = s;
}

/* The load both the panel and the host are given: P1's, and P2 to P6's. */
static void
expect_load(const char *what, int p1, int others)
{
    for (int host = 0; host < 2; host++) {
        uint8_t d[64];
        int     n = alr6x6_shm_payload(0x18, NULL, 0, d, host);

        if (n != 7) {
            printf("%s: %i bytes, 7 expected\n", what, n);
            failures++;
            continue;
        }
        for (int i = 1; i < n; i++) {
            int want = (i == 1) ? p1 : others;

            if (d[i] != want) {
                printf("%s (%s): processor %i's load is %i, %i expected\n", what, host ? "host" : "panel", i, d[i], want);
                failures++;
            }
        }
    }
}

int
main(void)
{
    uint8_t d[64];

    alr6x6_shm_reset();
    not_halted0 = 1;

    /* POST: the BIOS runs each AP, then puts it back to waiting. */
    set_state(CPU_SMP_RUNNING);
    run(100, RUNNING);
    expect_load("running", 255, 255);
    set_state(CPU_SMP_WAIT_SIPI);
    run(100, NO_TURN);
    expect_load("waiting for a STARTUP", 255, 0);

    /* SysActivity marks none of them busy either: P1, every time (its first
       answer still covers the time they ran). */
    alr6x6_shm_payload(0x0c, NULL, 0, d, 0);
    run(100, NO_TURN);
    for (int k = 0; k < 4; k++) {
        alr6x6_shm_payload(0x0c, NULL, 0, d, 0);
        if (d[0] != 0) {
            printf("SysActivity: processor %i busy while it waits for a STARTUP\n", d[0] + 1);
            failures++;
        }
        run(100, NO_TURN);
    }

    /* Started: nothing old is kept, before its first turn has ended either. */
    alr6x6_shm_payload(0x18, NULL, 0, d, 0);
    alr6x6_shm_payload(0x18, NULL, 0, d, 1);
    set_state(CPU_SMP_RUNNING);
    run(1, NO_TURN);
    expect_load("just started", 255, 0);
    run(100, RUNNING);
    expect_load("started and running", 255, 255);
    run(100, HALTED);
    expect_load("halted", 255, 0);
    run(100, SPINNING);
    expect_load("spinning with PAUSE", 255, 0);

    /* No turn ended in a sample: as in the one before. */
    run(100, RUNNING);
    run(100, NO_TURN);
    expect_load("a turn longer than a sample", 255, 255);

    not_halted0 = 0;
    run(100, HALTED);
    expect_load("all halted", 0, 0);

    if (!failures)
        printf("ALR panel load: all passed\n");
    return failures ? 1 : 0;
}
