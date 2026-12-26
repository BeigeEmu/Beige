/*
 * Beige: the AT clock's alarm when a sync with the host's clock (after a
 * pause) moves the guest's clock past the alarm's time. src/nvr.c and
 * src/nvr_at.c are included whole; the host's clock is a variable and the
 * RTC's once-a-second update is called by hand.
 */
#include <time.h>
static time_t host_now;
static time_t host_time(time_t *t) { if (t) *t = host_now; return host_now; }
#define time(t) host_time(t)
#include "../../src/nvr.c"
#undef time
#include "../../src/nvr_at.c"

/* ---------------------------------------------------------------- fakes */

cpu_state_t     cpu_states[1];
const machine_t machines[1];
int             machine;
int             time_sync = TIME_SYNC_ENABLED | TIME_SYNC_UTC;
int             time_keep_date, time_fixed_year, time_offset_years;
int             nmi_mask;
char            usr_path[1024];
static int      irqs;

int   machine_at_spitfire_init(UNUSED(const machine_t *m)) { return 0; }
int   machine_at_bx6_init(UNUSED(const machine_t *m)) { return 0; }
int   machine_at_cobalt3k_init(UNUSED(const machine_t *m)) { return 0; }
const char *machine_get_nvr_name(void) { return "test"; }
int   device_get_config_int(UNUSED(const char *n)) { return 0; }
int   device_get_config_hex16(UNUSED(const char *n)) { return 0; }
void  io_sethandler(UNUSED(uint16_t b), UNUSED(uint16_t s), UNUSED(uint8_t (*rb)(uint16_t, void *)),
                    UNUSED(uint16_t (*rw)(uint16_t, void *)), UNUSED(uint32_t (*rl)(uint16_t, void *)),
                    UNUSED(void (*wb)(uint16_t, uint8_t, void *)), UNUSED(void (*ww)(uint16_t, uint16_t, void *)),
                    UNUSED(void (*wl)(uint16_t, uint32_t, void *)), UNUSED(void *p)) { }
void  io_handler(UNUSED(uint8_t set), UNUSED(uint16_t b), UNUSED(uint16_t s), UNUSED(uint8_t (*rb)(uint16_t, void *)),
                 UNUSED(uint16_t (*rw)(uint16_t, void *)), UNUSED(uint32_t (*rl)(uint16_t, void *)),
                 UNUSED(void (*wb)(uint16_t, uint8_t, void *)), UNUSED(void (*ww)(uint16_t, uint16_t, void *)),
                 UNUSED(void (*wl)(uint16_t, uint32_t, void *)), UNUSED(void *p)) { }
void  io_removehandler(UNUSED(uint16_t b), UNUSED(uint16_t s), UNUSED(uint8_t (*rb)(uint16_t, void *)),
                       UNUSED(uint16_t (*rw)(uint16_t, void *)), UNUSED(uint32_t (*rl)(uint16_t, void *)),
                       UNUSED(void (*wb)(uint16_t, uint8_t, void *)), UNUSED(void (*ww)(uint16_t, uint16_t, void *)),
                       UNUSED(void (*wl)(uint16_t, uint32_t, void *)), UNUSED(void *p)) { }
int   device_get_config_hex20(UNUSED(const char *n)) { return 0; }
int   alt_access;
int   isa_cycles;
uint64_t RTCCONST;
void  path_slash(UNUSED(char *p)) { }
int   plat_dir_check(UNUSED(char *p)) { return 1; }
int   plat_dir_create(UNUSED(char *p)) { return 0; }
FILE *plat_fopen(UNUSED(const char *p), UNUSED(const char *m)) { return NULL; }
FILE *rom_fopen(UNUSED(const char *p), UNUSED(char *m)) { return NULL; }
int   rom_present(UNUSED(const char *p)) { return 0; }
int   rom_init(UNUSED(rom_t *r), UNUSED(const char *f), UNUSED(uint32_t a), UNUSED(int s), UNUSED(int m), UNUSED(int o), UNUSED(uint32_t fl)) { return 0; }
void  picint_common(UNUSED(uint16_t n), UNUSED(int l), int set, UNUSED(uint8_t *s)) { irqs += set; }
void  smi_raise(void) { }
void  timer_add(UNUSED(pc_timer_t *t), UNUSED(void (*c)(void *)), UNUSED(void *p), UNUSED(int s)) { }
void  timer_enable(UNUSED(pc_timer_t *t)) { }
void  timer_disable(UNUSED(pc_timer_t *t)) { }
uint64_t TIMER_USEC = 1;
uint64_t tsc;

/* --------------------------------------------------------------- checks */

static int     checks, failures;
static nvr_t   nvr;
static local_t loc;
static uint8_t no_lock[NVR_MAXSIZE];

#define CHECK(c, ...)                                     \
    do {                                                  \
        checks++;                                         \
        if (!(c)) {                                       \
            failures++;                                   \
            printf("line %d: ", __LINE__);                \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

/* The clock's next second; returns whether the alarm came. */
static int
second(void)
{
    loc.ecount = 244ULL * TIMER_USEC;
    timer_update(&nvr);
    timer_update(&nvr);
    int af = !!(nvr.regs[RTC_REGC] & REGC_AF);
    nvr.regs[RTC_REGC] = 0;
    return af;
}

static void
setup(uint16_t flags, uint8_t cent, int y, int mo, int d, int h, int mi, int s, uint8_t regb)
{
    struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_sec = s };

    memset(&nvr, 0, sizeof(nvr));
    memset(&loc, 0, sizeof(loc));
    nvr.data            = &loc;
    nvr.irq             = 8;
    loc.flags           = flags;
    loc.cent            = cent;
    loc.lock            = no_lock;
    nvr.regs[RTC_REGA]  = 0x26;
    nvr.regs[RTC_REGB]  = REGB_AIE | regb;
    nvr_time_set(&t);
    time_set(&nvr, &t);
    host_now = (time_t) (((((365LL * (y - 1970)) + ((y - 1969) / 4)) * 24) * 3600)); /* 1 January */
    for (int m = 1; m < mo; m++)
        host_now += nvr_get_days(m, y) * 86400LL;
    host_now += ((d - 1) * 86400LL) + (h * 3600) + (mi * 60) + s;
}

static void
alarm_at(uint8_t h, uint8_t m, uint8_t s)
{
    nvr.regs[RTC_ALHOURS]   = h;
    nvr.regs[RTC_ALMINUTES] = m;
    nvr.regs[RTC_ALSECONDS] = s;
}

/* The machine is paused for that many seconds of host time. */
static void
pause_for(int64_t secs)
{
    host_now += secs;
    nvr_time_sync();
}

int
main(void)
{
    int n;

    /* Without a pause: the alarm comes at its second, once. */
    setup(0, 0xff, 2026, 12, 25, 11, 59, 50, REGB_2412);
    alarm_at(0x12, 0x00, 0x00);
    for (n = 1; (n < 30) && !second(); n++)
        ;
    CHECK(n == 10, "alarm after %d s, not 10", n);
    CHECK(!second(), "alarm twice");

    /* The pause ends after the alarm's time. */
    irqs = 0;
    pause_for(-86400 + 100); /* the host's clock: back to a day before, no alarm */
    CHECK(!second(), "alarm after the clock went back");
    setup(0, 0xff, 2026, 12, 25, 11, 59, 50, REGB_2412);
    alarm_at(0x12, 0x00, 0x00);
    irqs = 0;
    pause_for(60);
    CHECK(second(), "the alarm the pause went over is lost");
    CHECK(irqs > 0, "no interrupt");
    CHECK((nvr.regs[RTC_HOURS] == 0x12) && (nvr.regs[RTC_MINUTES] == 0x00) && (nvr.regs[RTC_SECONDS] == 0x51),
          "clock at %02x:%02x:%02x", nvr.regs[RTC_HOURS], nvr.regs[RTC_MINUTES], nvr.regs[RTC_SECONDS]);
    CHECK(!second(), "alarm twice");

    /* The pause ends exactly on it, one second short of it, and before it. */
    for (int p = 8; p <= 11; p++) {
        setup(0, 0xff, 2026, 12, 25, 11, 59, 50, REGB_2412);
        alarm_at(0x12, 0x00, 0x00);
        pause_for(p);
        n = second();
        CHECK(n == (p >= 9), "pause of %d s: alarm %d at the first second", p, n);
        n += second();
        CHECK(n == 1, "pause of %d s: %d alarms", p, n);
    }

    /* Two pauses before the clock's next second: both are looked through. */
    setup(0, 0xff, 2026, 12, 25, 11, 59, 50, REGB_2412);
    alarm_at(0x12, 0x00, 0x00);
    pause_for(30);
    pause_for(30);
    CHECK(second(), "lost over two pauses");

    /* Over midnight, New Year and a leap day; binary and 12-hour modes. */
    setup(0, 0xff, 2026, 12, 31, 23, 59, 0, REGB_2412 | REGB_DM);
    alarm_at(0, 0, 30);
    pause_for(120);
    CHECK(second(), "lost over New Year");
    CHECK((nvr.regs[RTC_YEAR] == 27) && (nvr.regs[RTC_DOM] == 1), "date %d-%d", nvr.regs[RTC_YEAR], nvr.regs[RTC_DOM]);
    setup(0, 0xff, 2028, 2, 28, 13, 0, 0, 0);
    alarm_at(0x92, 0x30, 0x00); /* 12:30 PM */
    pause_for(23 * 3600);
    CHECK(!second(), "alarm at 12:30 PM though the pause ended at 12:00 PM");
    pause_for(3600);
    CHECK(second(), "12-hour alarm lost");
    CHECK(nvr.regs[RTC_DOM] == 0x29, "leap day %02x", nvr.regs[RTC_DOM]);

    /* A time the pause does not cover; a long pause always covers it. */
    setup(0, 0xff, 2026, 12, 25, 11, 0, 0, REGB_2412);
    alarm_at(0x10, 0x00, 0x00);
    pause_for(3600);
    CHECK(!second(), "alarm at a time the pause did not cover");
    pause_for(400 * 86400LL);
    CHECK(second(), "lost over 400 days");

    /* PIIX4: a day of the month too. */
    setup(FLAG_PIIX4, 0xff, 2026, 12, 25, 11, 0, 0, REGB_2412);
    alarm_at(0x10, 0x00, 0x00);
    nvr.regs[RTC_REGD] = 0x80 | 0x28;
    pause_for(2 * 86400);
    CHECK(!second(), "date alarm on a wrong day");
    pause_for(2 * 86400);
    CHECK(second(), "date alarm lost");

    /* The guest sets the clock itself after the pause: no alarm. */
    setup(0, 0xff, 2026, 12, 25, 11, 59, 50, REGB_2412);
    alarm_at(0x12, 0x00, 0x00);
    pause_for(60);
    nvr_reg_write(RTC_HOURS, 0x15, &nvr);
    CHECK(!second(), "alarm after the guest set its clock");

    /* The century byte is the firmware's. */
    setup(0, RTC_CENTURY_AT, 2026, 12, 25, 11, 59, 50, REGB_2412);
    nvr.regs[RTC_CENTURY_AT] = 0x5a;
    pause_for(60);
    second();
    CHECK(nvr.regs[RTC_CENTURY_AT] == 0x5a, "century byte written");

    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
