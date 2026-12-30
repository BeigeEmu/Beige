/* Beige: the refresh toggle in bit 4 of port 61h, worked out when it is read,
   against one toggle per timer event: an AT's counter 1 and a PS/2's own. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/device.h>
#include <beige/io.h>
#include <beige/fdd.h>
#include <beige/machine.h>
#include <beige/m_xt_xi8088.h>
#include <beige/pic.h>
#include <beige/snd_speaker.h>
#include <beige/video.h>
#include <beige/timer.h>
#include <beige/pit.h>
#include <beige/pit_fast.h>
#include <beige/ppi.h>
#include <beige/port_6x.h>
#include <beige/cpu_lock.h>

static unsigned checks, failures;

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr) && (failures++ < 10))                              \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
    } while (0)

uint64_t   tsc;
uint64_t   PITCONST;
PPI        ppi;
int        ppispeakon;
int        refresh_at_enable = 1;
pit_intf_t pit_devs[2];

static uint8_t (*rd[4])(uint16_t, void *);
static void (*wr[4])(uint16_t, uint8_t, void *);
static void *io_priv[4];
static int   handlers;

/* Registered in this order. */
enum {
    PIT = 0,
    AT_61,
    PS2_61
};

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
              uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
              void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) base; (void) size; (void) inw; (void) inl; (void) outw; (void) outl;
    rd[handlers]        = inb;
    wr[handlers]        = outb;
    io_priv[handlers++] = priv;
}

void
pit_refresh_timer_at(int new_out, int old_out, void *priv)
{
    (void) priv;
    if (refresh_at_enable && new_out && !old_out)
        ppi.pb ^= 0x10;
}

static uint32_t
rnd(void)
{
    static uint32_t s = 2463534242u;

    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

typedef struct {
    pc_timer_t timer;
    uint64_t   period;
    uint8_t    bit;
} toggle_t;

static void
toggle(void *priv)
{
    toggle_t *t = (toggle_t *) priv;

    t->bit ^= 0x10;
    timer_advance_u64(&t->timer, t->period);
}

static uint8_t
at_bit(void)
{
    return rd[AT_61](0x61, io_priv[AT_61]) & 0x10;
}

int
main(void)
{
    static toggle_t at;
    static toggle_t ps2;
    void           *pit;
    uint64_t        end;
    uint64_t        own = 0;

    TIMER_USEC = (uint64_t) (100.0 * 4294967296.0);
    PITCONST   = (uint64_t) (100000000.0 / 1193182.0 * 4294967296.0);
    timer_init();
    tsc = 1000;

    pit              = i8254_fast_device.init(&i8254_fast_device);
    pit_devs[0]      = pit_fast_intf;
    pit_devs[0].data = pit;
    pit_fast_intf.set_gate(pit, 1, 1);
    pit_fast_intf.set_using_timer(pit, 1, 1);
    pit_fast_intf.set_out_func(pit, 1, pit_refresh_timer_at);
    port_6x_device.init(&port_6x_device);
    port_6x_ps2_device.init(&port_6x_ps2_device);
    timer_add(&ps2.timer, toggle, &ps2, 1);
    ps2.period = 16 * TIMER_USEC;

    /* As a BIOS does: mode 2, 18 counts (15 us). */
    wr[PIT](0x43, 0x54, io_priv[PIT]);
    wr[PIT](0x41, 0x12, io_priv[PIT]);
    at.period = 18 * PITCONST;
    at.bit    = at_bit();
    timer_add(&at.timer, toggle, &at, 0);
    timer_set_delay_u64(&at.timer, 17 * PITCONST);

    end = tsc + 100000000ULL;
    for (int n = 0; tsc < end; n++) {
        tsc += 1 + (rnd() % 900);
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc))
            timer_process();
        CHECK(at_bit() == at.bit);
        CHECK((rd[PS2_61](0x61, io_priv[PS2_61]) & 0x10) == ps2.bit);
        if ((n % 500) == 499) {
            /* Reading the counter, and writes to the port, disturb nothing. */
            const uint8_t count = rd[PIT](0x41, io_priv[PIT]);

            CHECK((count >= 1) && (count <= 0x12));
            wr[AT_61](0x61, (uint8_t) rnd(), io_priv[AT_61]);
        }
    }

    /* Off, the bit stays. */
    pitf_refresh_sync();
    refresh_at_enable = 0;
    at.bit            = at_bit();
    timer_disable(&at.timer);
    timer_disable(&ps2.timer);
    end = tsc + 100000000ULL;
    while (timer_target < end) {
        tsc = timer_target;
        timer_process();
        CHECK(at_bit() == at.bit);
        own++;
    }
    /* A second takes about 50 events for each toggle, not 66,000. */
    CHECK(own < 150);

    return failures ? (fprintf(stderr, "%u of %u failed\n", failures, checks), 1) : 0;
}

/* What pit_fast.c, port_6x.c and timer.c need of the emulator. */
void                 *pit_ps2_watchdog;
int                   cpu_lock_active;
CPU_LOCK_TLS int      bql_depth = 1;
CPU_LOCK_TLS int      cpu_lock_in_turn;
cpu_state_t           cpu_states[1];
int                   nmi_mask;
void                  nmi_raise(void) { }
void                 *device_add(const device_t *d) { (void) d; return NULL; }
int                   is486;
int                   hasfpu;
int                   isa_cycles;
int                   machine;
const machine_t       machines[1];
fdd_drive_t           drives[FDD_NUM];

void    cpu_lock_report(int *r, const char *w, const char *f, int l) { (void) r; (void) w; (void) f; (void) l; }
void    rivatimer_init(void) { }
void    fatal(const char *fmt, ...) { fputs(fmt, stderr); exit(1); }
void    picint_common(uint16_t n, int l, int s, uint8_t *i) { (void) n; (void) l; (void) s; (void) i; }
void    speaker_set_input(int g, int e) { (void) g; (void) e; }
uint8_t xi8088_turbo_get(void) { return 0; }
void    xi8088_turbo_set(uint8_t v) { (void) v; }
int     video_is_mda(void) { return 0; }
int     video_is_cga(void) { return 0; }
int     fdd_get_flags(void *p) { (void) p; return 0; }

void
io_handler(uint8_t set, uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
           uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
           void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) set;
    io_sethandler(base, size, inb, inw, inl, outb, outw, outl, priv);
}
