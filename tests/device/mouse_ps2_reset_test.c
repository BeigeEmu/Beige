/* The PS/2 mouse's reset command: FAh at once, then the self-test, which takes
   its time (300 ms), then AAh 00h. A BIOS that resets the mouse between
   unmasking the timer interrupt and checking that the timer has ticked relies on
   that time. */
#include <stdarg.h>
#include "../../src/device/mouse_ps2.c"
#include "../../src/device/kbc_at_dev.c"

kbc_at_port_t *kbc_at_ports[2];
int            debug_cmd_mouse;
int            fullscreen_ui_visible;
int            mouse_capture;
int            video_fullscreen;
const device_t mouse_upc_standalone_device;

static int  buttons = 4;
static int  changed;
static int (*mouse_poll_fn)(void *);
static void *mouse_poll_priv;
static atkbc_dev_t   *mouse;
static kbc_at_port_t  port;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            exit(1);                                                        \
        }                                                                   \
    } while (0)

mutex_t *thread_create_mutex(void) { return (mutex_t *) &port; }
void     thread_close_mutex(mutex_t *m) { }
int      thread_wait_mutex(mutex_t *m) { return 1; }
int      thread_release_mutex(mutex_t *m) { return 1; }
int      device_get_config_int(const char *s) { return buttons; }
void     device_context(const device_t *d) { }
void     device_context_restore(void) { }
int      mouse_get_buttons_ex(void) { return 0; }
int      mouse_live(void) { return 1; }
int      mouse_state_changed(void) { return changed; }
void     mouse_clear_coords(void) { }
void     mouse_set_buttons(int b) { }
void     mouse_set_sample_rate(double r) { }
void     mouse_set_poll(int (*f)(void *), void *p) { mouse_poll_fn = f; mouse_poll_priv = p; }
void     mouse_subtract_z(int *z, int min, int max, int invert) { *z = 0; }
void     mouse_subtract_w(int *w, int min, int max, int invert) { *w = 0; }
void
mouse_subtract_coords(int *x, int *y, int *ox, int *oy, int min, int max, int invert, int abs)
{
    *x = *y = 1;
}

/* The next byte from the mouse, and how many polls of 100 us it took. */
static int
get(int *polls, int max)
{
    for (*polls = 0; *polls < max; (*polls)++) {
        mouse_poll_fn(mouse_poll_priv);
        port.poll(port.priv);
        if (port.out_new != -1) {
            int val = port.out_new;

            port.out_new = -1;
            return val;
        }
    }
    return -1;
}

static void
send(uint8_t val)
{
    port.dat     = val;
    port.wantcmd = 1;
}

int
main(void)
{
    int polls;

    kbc_at_ports[1] = &port;
    port.out_new    = -1;
    mouse           = mouse_ps2_init(&mouse_ps2_device);

    /* At power-on the answer is there early, as before. */
    CHECK((get(&polls, 100) == 0xaa) && (get(&polls, 100) == 0x00));

    /* Reset, with the mouse moving all the time: nothing but the three bytes. */
    changed = 1;
    send(0xff);
    CHECK((get(&polls, 100) == 0xfa) && (polls <= 10));
    CHECK(get(&polls, 10000) == 0xaa);
    CHECK((polls >= 2900) && (polls <= 5000)); /* 300 to 500 ms */
    CHECK((get(&polls, 100) == 0x00) && (polls <= 10));
    CHECK(get(&polls, 10000) == -1);

    /* A command during the self-test is answered at once, and nothing of the
       reset comes after it. */
    changed = 0;
    send(0xff);
    CHECK(get(&polls, 100) == 0xfa);
    CHECK(get(&polls, 500) == -1);
    send(0xf4);
    CHECK((get(&polls, 100) == 0xfa) && (polls <= 10));
    CHECK(get(&polls, 10000) == -1);
    changed = 1;
    CHECK((get(&polls, 100) & 0x08) && (get(&polls, 100) == 0x01) && (get(&polls, 100) == 0x01));

    puts("PS/2 mouse reset tests passed");
    return 0;
}
