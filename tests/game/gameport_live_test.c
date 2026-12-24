/*
 * Beige  Tests for changing the joysticks while the machine runs
 *             (gameport_joystick_changed() in src/game/gameport.c), with the
 *             real game port and joystick types and faked timers, devices and
 *             USB pads.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/game/gameport.c"
#include <beige/usb_dev.h>

static int checks, failures;
#define CHECK(c)                                                 \
    do {                                                         \
        checks++;                                                \
        if (!(c)) {                                              \
            failures++;                                          \
            printf("FAILED line %d: %s\n", __LINE__, #c);        \
        }                                                        \
    } while (0)

/* ---- the machine ---- */
int      machine, is_pcjr;
uint64_t tsc, TIMER_USEC = 1;
cpu_state_t cpu_states[1];
int      isa_cycles;
const device_t device_none     = { .name = "None", .internal_name = "none" };
const device_t device_internal = { .name = "Internal", .internal_name = "internal" };
int      machine_has_flags(UNUSED(int m), UNUSED(uint64_t f)) { return 0; }
int      machine_is_pcjx(UNUSED(int m)) { return 0; }

/* ---- timers: which are running ---- */
static pc_timer_t *running[64];

static int
timers_running(void)
{
    int n = 0;
    for (int i = 0; i < 64; i++)
        n += (running[i] != NULL);
    return n;
}

void
timer_disable(pc_timer_t *t)
{
    for (int i = 0; i < 64; i++) {
        if (running[i] == t)
            running[i] = NULL;
    }
    t->flags &= ~TIMER_ENABLED;
}

void
timer_enable(pc_timer_t *t)
{
    timer_disable(t);
    for (int i = 0; i < 64; i++) {
        if (!running[i]) {
            running[i] = t;
            break;
        }
    }
    t->flags |= TIMER_ENABLED;
}

void
timer_add(pc_timer_t *t, void (*callback)(void *priv), void *priv, int start)
{
    memset(t, 0, sizeof(*t));
    t->callback = callback;
    t->priv     = priv;
    if (start)
        timer_enable(t);
}

static void
timers_expire(void)
{
    for (int i = 0; i < 64; i++) {
        pc_timer_t *t = running[i];
        if (t) {
            timer_disable(t);
            t->callback(t->priv);
        }
    }
}

/* ---- ports ---- */
static uint8_t (*port_rb)(uint16_t, void *);
static void (*port_wb)(uint16_t, uint8_t, void *);
static void *port_priv;

void
io_handler(uint8_t set, UNUSED(uint16_t base), UNUSED(uint16_t size), uint8_t (*rb)(uint16_t, void *), UNUSED(uint16_t (*rw)(uint16_t, void *)),
           UNUSED(uint32_t (*rl)(uint16_t, void *)), void (*wb)(uint16_t, uint8_t, void *), UNUSED(void (*ww)(uint16_t, uint16_t, void *)),
           UNUSED(void (*wl)(uint16_t, uint32_t, void *)), void *priv)
{
    port_rb   = set ? rb : NULL;
    port_wb   = set ? wb : NULL;
    port_priv = priv;
}

/* ---- devices ---- */
static struct {
    const device_t *dev;
    void           *priv;
} devs[16];
static int added, closed;

void *
device_add_inst(const device_t *d, UNUSED(int inst))
{
    void *priv = d->init(d);
    for (int i = 0; i < 16; i++) {
        if (!devs[i].dev) {
            devs[i].dev  = d;
            devs[i].priv = priv;
            break;
        }
    }
    added++;
    return priv;
}

void *device_add(const device_t *d) { return device_add_inst(d, 0); }

void
device_close_priv(void *priv)
{
    for (int i = 0; i < 16; i++) {
        if (devs[i].dev && (devs[i].priv == priv)) {
            devs[i].dev->close(priv);
            memset(&devs[i], 0, sizeof(devs[i]));
            closed++;
            return;
        }
    }
    CHECK(!"closing a device that is not there");
}

static int
fitted(const char *internal_name)
{
    int n = 0;
    for (int i = 0; i < 16; i++)
        n += (devs[i].dev && !strcmp(devs[i].dev->internal_name, internal_name));
    return n;
}

int   device_get_config_hex16(UNUSED(const char *s)) { return 0; }
const char *device_get_internal_name(const device_t *d) { return d->internal_name; }

/* A pad whose tables do not hold together. */
void
fatal(const char *fmt, ...)
{
    printf("fatal: %s", fmt);
    exit(1);
}

int   device_available(UNUSED(const device_t *d)) { return 1; }
int   device_has_config(UNUSED(const device_t *d)) { return 0; }
void *isapnp_add_card(UNUSED(uint8_t *rom), UNUSED(uint16_t size), UNUSED(void (*c)(uint8_t, isapnp_device_config_t *, void *)),
                      UNUSED(void (*s)(uint8_t, void *)), UNUSED(uint8_t (*r)(uint8_t, uint8_t, void *)),
                      UNUSED(void (*w)(uint8_t, uint8_t, uint8_t, void *)), UNUSED(void *priv)) { return NULL; }
void  isapnp_set_device_defaults(UNUSED(void *priv), UNUSED(uint8_t ldn), UNUSED(const isapnp_device_config_t *c)) { }

/* ---- the host's pads and the USB bus ---- */
plat_joystick_state_t plat_joystick_state[MAX_PLAT_JOYSTICKS];
joystick_state_t      joystick_state[GAMEPORT_MAX][MAX_JOYSTICKS];
int                   joysticks_present;

static int pad_port[2] = { -1, -1 };

int
usbn_assigned(const char *what)
{
    return !strcmp(what, "gamepad1") ? pad_port[0] : (!strcmp(what, "gamepad2") ? pad_port[1] : -1);
}

static int usb_added, usb_removed;
void usb_dev_init(UNUSED(usb_dev_t *d)) { }
void usb_dev_add(UNUSED(usb_dev_t *d), UNUSED(const device_t *info)) { usb_added++; }
void usb_dev_remove(UNUSED(usb_dev_t *d)) { usb_removed++; }

static void
choose(const char *type)
{
    char name[64];

    snprintf(name, sizeof(name), "%s", type);
    joystick_type[0] = joystick_get_from_internal_name(name);
    CHECK(!strcmp(joystick_get_internal_name(joystick_type[0]), type));
    gameport_joystick_changed(0);
}

/* The hard reset: every device closed, then the ports again. */
static void
hard_reset(const char *type, int own_port)
{
    char name[64];

    for (int i = 15; i >= 0; i--) {
        if (devs[i].dev)
            device_close_priv(devs[i].priv);
    }
    memset(running, 0, sizeof(running));
    CHECK(active_gameports == NULL);
    snprintf(name, sizeof(name), "%s", type);
    joystick_type[0]         = joystick_get_from_internal_name(name);
    standalone_gameport_type = &gameport_200_device;
    if (own_port)
        gameport_add(&gameport_201_device);
    gameport_update_joystick_type(0);
    added = closed = usb_added = usb_removed = 0;
}

static uint8_t rd(void) { return port_rb ? port_rb(0x201, port_priv) : 0xff; }
static void    wr(void) { if (port_wb) port_wb(0x201, 0, port_priv); }

int
main(void)
{
    joystick_state[0][0].plat_joystick_nr = 1;

    /* No joystick at the start, on a machine whose sound card has a port. */
    hard_reset("none", 1);
    CHECK(rd() == 0xff);
    wr();
    CHECK(timers_running() == 0);
    choose("2axis_2button");
    CHECK(added == 0);                      /* the port it had */
    joystick_state[0][0].button[0] = 1;
    CHECK((rd() & 0x10) == 0);
    joystick_state[0][0].button[0] = 0;
    CHECK((rd() & 0x10) != 0);
    wr();
    CHECK((rd() & 3) == 3);
    CHECK(timers_running() > 0);

    /* Pulled out in the middle of a measurement. */
    choose("none");
    CHECK(timers_running() == 0);
    CHECK(rd() == 0xff);

    /* No port at all: one is added, once. */
    hard_reset("none", 0);
    CHECK(port_rb == NULL);
    choose("2axis_4button");
    CHECK((added == 1) && (fitted("gameport_200") == 1));
    CHECK((rd() & 0xf0) == 0xf0);
    choose("none");
    choose("2axis_4button");
    CHECK((added == 1) && (closed == 0));

    /* From every type to every other, each while its timers run. */
    int types = 0;
    while (joystick_get_name(types))
        types++;
    CHECK(types > 40);
    for (int from = 0; from < types; from++) {
        for (int to = 0; to < types; to++) {
            joystick_type[0] = from;
            gameport_joystick_changed(0);
            wr();
            rd();
            joystick_type[0] = to;
            gameport_joystick_changed(0);
            if (from != to)
                CHECK(timers_running() == 0);
            wr();
            rd();
            timers_expire();
        }
    }
    choose("none");
    CHECK(timers_running() == 0);
    CHECK(fitted("usb_gamepad") == 0);

    /* The Teradrive's pads take no port. */
    hard_reset("none", 0);
    choose("megadrive_3button");
    CHECK((added == 0) && (port_rb == NULL));
    choose("megadrive_6button");
    CHECK(added == 0);

    /* USB pads. */
    pad_port[0] = 0;
    choose("usb_gamepad");
    CHECK((fitted("usb_gamepad") == 1) && (fitted("usb_gamepad_2") == 0) && (usb_added == 1));
    joystick_state[0][0].button_mapping[0] = 5;
    gameport_joystick_changed(0);
    CHECK((usb_added == 1) && (usb_removed == 0)); /* a new mapping leaves it plugged in */
    joystick_state[0][1].plat_joystick_nr = 2;
    pad_port[1]                           = 1;
    gameport_joystick_changed(0);
    CHECK((fitted("usb_gamepad_2") == 1) && (usb_added == 2) && (usb_removed == 0));
    pad_port[0] = 1;
    pad_port[1] = 0;
    gameport_joystick_changed(0);
    CHECK((usb_added == 4) && (usb_removed == 2)); /* traded ports */
    joystick_state[0][0].plat_joystick_nr = 0;
    gameport_joystick_changed(0);
    CHECK((fitted("usb_gamepad") == 0) && (fitted("usb_gamepad_2") == 1));
    joystick_state[0][0].plat_joystick_nr = 1;
    choose("usb_gamepad_6axis");
    CHECK((fitted("usb_gamepad") == 1) && (fitted("usb_gamepad_2") == 1));
    hard_reset("usb_gamepad", 0);
    CHECK((fitted("usb_gamepad") == 1) && (fitted("usb_gamepad_2") == 1));
    choose("2axis_2button");
    CHECK((fitted("usb_gamepad") == 0) && (fitted("usb_gamepad_2") == 0) && (fitted("gameport_200") == 1));

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
