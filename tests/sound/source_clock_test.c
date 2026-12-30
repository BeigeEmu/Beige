/* Beige: the position of a sound source, worked out when it is read, against a
   clock that runs a timer event per sample; and the few events it takes. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/device.h>
#include <beige/ini.h>
#include <beige/timer.h>
#include <beige/sound.h>
#include <beige/cpu_lock.h>

static unsigned checks, failures;

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr) && (failures++ < 10))                              \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
    } while (0)

/* What snd_source.c and timer.c need of the emulator. */
uint64_t              tsc;
cpu_state_t           cpu_states[1];
int                   sound_sample_rate = 48000;
int                   sound_pos_global, music_pos_global, ym2151_pos_global, wavetable_pos_global;
unsigned long long    src_freqs[I_MAX];
int                   cpu_lock_active;
CPU_LOCK_TLS int      bql_depth = 1;
CPU_LOCK_TLS int      cpu_lock_in_turn;
void          cpu_lock_report(int *r, const char *w, const char *f, int l) { (void) r; (void) w; (void) f; (void) l; }
void          rivatimer_init(void) { }
void          fatal(const char *fmt, ...) { fputs(fmt, stderr); exit(1); }
int           runctl_mode(void) { return 0; }
void          sound_backend_give_buffer(void *s, const void *b, int n, int g) { (void) s; (void) b; (void) n; (void) g; }
void          sound_backend_close_source(void *s) { (void) s; }
void         *sound_backend_init_source(int r, int n) { (void) r; (void) n; return NULL; }
void         *sound_backend_replace_source(void *o, int r, int n) { (void) o; (void) r; (void) n; return NULL; }
int           sound_stream_extra_count(void) { return 0; }
const char   *sound_stream_extra_label(int n) { (void) n; return NULL; }
int           sound_stream_extra_get_gain(int n) { (void) n; return 0; }
void          sound_stream_extra_set_gain(int n, int g) { (void) n; (void) g; }
void          sound_stream_extra_save_gains(void) { }
const device_t *device_get_current(void) { return NULL; }
int           device_get_instance(void) { return 0; }
const char   *device_get_internal_name(const device_t *d) { (void) d; return ""; }
void          device_get_name(const device_t *d, int bus, char *name) { (void) d; (void) bus; name[0] = 0; }
ini_t         config_get_ini(void) { return NULL; }
ini_section_t ini_find_section(ini_t i, const char *n) { (void) i; (void) n; return NULL; }
ini_section_t ini_find_or_create_section(ini_t i, const char *n) { (void) i; (void) n; return NULL; }
void          ini_section_delete_var(ini_section_t s, const char *n) { (void) s; (void) n; }
int           ini_section_get_int(ini_section_t s, const char *n, int d) { (void) s; (void) n; return d; }
void          ini_section_set_int(ini_section_t s, const char *n, int v) { (void) s; (void) n; (void) v; }

typedef struct {
    void      *src;
    const int *clock;
    int        card;  /* The card has its own clock. */
    int        count; /* Samples of the running block, by the reference. */
    int        blocks;
    uint64_t   period;
    pc_timer_t timer;
} card_t;

static uint32_t
rnd(void)
{
    static uint32_t s = 2463534242u;

    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static void
card_sample(void *priv)
{
    card_t *c = (card_t *) priv;

    timer_advance_u64(&c->timer, c->period);
    c->count++;
    if (c->card)
        sound_source_tick(c->src);
}

static void
card_block(int32_t *buffer, uint16_t len, void *priv)
{
    card_t *c = (card_t *) priv;

    (void) buffer;
    if (c->count >= 0)
        CHECK(len == c->count);
    CHECK(sound_clock_pos(c->clock) == len);
    c->count = (c->count >= 0) ? 0 : -1;
    c->blocks++;
}

int
main(void)
{
    static const int rates[4] = { 48000, 49716, 44100, 22050 };
    static card_t    c[4];
    uint64_t         own = 0;
    uint64_t         end;

    TIMER_USEC = (uint64_t) (166666666.0 / 1000000.0 * 4294967296.0);
    timer_init();
    tsc = 1000;

    for (int i = 0; i < 4; i++) {
        c[i].card   = (i == 3);
        c[i].period = (uint64_t) ((double) TIMER_USEC * (1000000.0 / rates[i]));
        c[i].src    = sound_source_add(c[i].card ? 48000 : rates[i], 0, card_block, &c[i]);
        c[i].clock  = sound_source_get_pos_ptr(c[i].src);
        timer_add(&c[i].timer, card_sample, &c[i], !c[i].card);
        if (c[i].card) {
            /* Its clock takes over from the source's own samples. */
            timer_process();
            c[i].count = sound_clock_pos(c[i].clock);
            sound_source_set_rate(c[i].src, rates[i]);
            timer_set_delay_u64(&c[i].timer, c[i].period / 2);
        }
    }

    end = tsc + 166666666ULL;
    while (tsc < end) {
        tsc += 1 + (rnd() % 4000);
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc))
            timer_process();
        for (int i = 0; i < 4; i++)
            CHECK(sound_clock_pos(c[i].clock) == c[i].count);
        CHECK((sound_source_get_phase(c[0].src) >= 0.0) && (sound_source_get_phase(c[0].src) <= 1.0));
    }
    for (int i = 0; i < 4; i++)
        CHECK((c[i].blocks >= 49) && (c[i].blocks <= 51));

    /* Without the reference: a second of four sources is some 50 events each,
       not one per sample. */
    for (int i = 0; i < 4; i++)
        timer_disable(&c[i].timer);
    end = tsc + 166666666ULL;
    for (int i = 0; i < 4; i++)
        c[i].count = -1;
    while (timer_target < end) {
        tsc = timer_target;
        timer_process();
        own++;
    }
    CHECK(own < 1000);

    sound_source_remove_all();
    return failures ? (fprintf(stderr, "%u of %u failed\n", failures, checks), 1) : 0;
}
