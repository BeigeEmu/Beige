/*
 * Beige  Tests for the USB joysticks and game pads (src/usb/usb_gamepad.c)
 *             on our USB bus: every model that src/game offers is plugged into
 *             the port it is assigned, enumerated packet by packet, its report
 *             descriptor read as a HID parser reads it, and its reports
 *             compared with the joystick's state through that descriptor.
 *
 *             No test framework: build with CTest (BUILD_TESTING=ON).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/timer.h>
#include <beige/usb.h>
#include <beige/usb_next.h>
/* The device's own tables, for the walk over its models. */
#include "../../src/usb/usb_gamepad.c"
#include "usb_test_fakes.h"

extern const device_t usb_uhci_via_device;
const device_t        usb_ehci_via_device   = { .name = "unused", .internal_name = "usb_ehci_via" };
const device_t        usb_ehci_intel_device = { .name = "unused", .internal_name = "usb_ehci_intel" };

joystick_state_t joystick_state[GAMEPORT_MAX][MAX_JOYSTICKS];

/* A model table that does not hold together. */
void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    exit(1);
}

static const joystick_t *const joys[] = {
    &joystick_usb_gamepad, &joystick_usb_gamepad_6axis, &joystick_creative_cobra2_usb, &joystick_sidewinder_pad_usb,
    &joystick_sidewinder_precision_pro_usb, &joystick_sidewinder_freestyle_pro_usb, &joystick_tm_rage3d_usb,
    &joystick_tm_top_gun_usb, &joystick_tm_top_gun_rev2_usb, &joystick_nec_pk_gp201_usb, &joystick_nec_pk_gp301_usb,
    &joystick_logitech_wingman_extreme_usb, &joystick_logitech_wingman_extreme_throttle_usb, &joystick_genius_joystick_usb,
    &joystick_genius_gamepad_usb, &joystick_guillemot_jet_leader_usb, &joystick_logitech_wingman_formula_yellow_usb,
    &joystick_logitech_wingman_extreme_digital_3d_usb, &joystick_logitech_wingman_gamepad_extreme_usb,
    &joystick_logitech_wingman_gamepad_usb, &joystick_usb_gamepad_2axis_8button, &joystick_usb_gamepad_3axis_8button,
    &joystick_usb_gamepad_4axis_8button, &joystick_usb_joystick_2axis_8button, &joystick_usb_joystick_3axis_8button,
    &joystick_usb_joystick_4axis_8button
};

static usbn_device_t *d; /* the pad as our bus sees it */

static int
ctrl_in(uint8_t bm, uint8_t req, uint16_t wval, uint16_t widx, uint16_t wlen, uint8_t *out, int mps)
{
    uint8_t setup[8] = { bm, req, wval & 0xff, wval >> 8, widx & 0xff, widx >> 8, wlen & 0xff, wlen >> 8 };
    int     n        = 0;

    if (d->packet(d, USB_PID_SETUP, 0, setup, 8) != 8)
        return -1;
    for (;;) {
        int r = d->packet(d, USB_PID_IN, 0, out + n, mps);
        if (r < 0)
            return -1;
        n += r;
        if ((r < mps) || (n >= wlen))
            break;
    }
    return (d->packet(d, USB_PID_OUT, 0, NULL, 0) == 0) ? n : -1;
}

static int
ctrl_out(uint8_t bm, uint8_t req, uint16_t wval, uint16_t widx)
{
    uint8_t setup[8] = { bm, req, wval & 0xff, wval >> 8, widx & 0xff, widx >> 8, 0, 0 };
    uint8_t buf[8];

    if (d->packet(d, USB_PID_SETUP, 0, setup, 8) != 8)
        return -1;
    return (d->packet(d, USB_PID_IN, 0, buf, 0) == 0) ? 0 : -1;
}

/* What the report descriptor declares. */
typedef struct field_t {
    int usage;
    int pos;
    int bits;
    int min;
    int max;
} field_t;

static field_t axes[16];
static field_t hat;
static int     n_axes, n_hats, n_buttons, button_pos[64], total_bits, report_id, depth;

static int32_t
item_signed(uint32_t v, int len)
{
    return (len == 1) ? (int8_t) v : ((len == 2) ? (int16_t) v : (int32_t) v);
}

static int
parse(const uint8_t *r, int len)
{
    int page = 0, size = 0, count = 0, min = 0, max = 0, pos = 0;
    int usages[8], n_usages = 0, umin = 0;

    n_axes = n_hats = n_buttons = report_id = depth = 0;
    for (int i = 0; i < len;) {
        const int p = r[i++];
        const int n = ((p & 3) == 3) ? 4 : (p & 3);
        uint32_t  v = 0;

        if (i + n > len)
            return 0;
        for (int k = 0; k < n; k++)
            v |= (uint32_t) r[i++] << (8 * k);
        switch (p & 0xfc) {
            case 0x04: page = v; break;
            case 0x14: min = item_signed(v, n); break;
            case 0x24: max = item_signed(v, n); break;
            case 0x74: size = v; break;
            case 0x94: count = v; break;
            case 0x84: report_id = v; pos += 8; break;
            case 0x08: if (n_usages < 8) usages[n_usages++] = v; break;
            case 0x18: umin = v; break;
            case 0xa0: depth++; n_usages = 0; break;
            case 0xc0: depth--; break;
            case 0x80:
                for (int k = 0; k < count; k++, pos += size) {
                    if (v & 1)
                        continue;
                    if (page == 0x09) {
                        if (umin + k != ++n_buttons)
                            return 0; /* the buttons number on */
                        button_pos[n_buttons - 1] = pos;
                    } else if (page == 0x01) {
                        const field_t f = { (k < n_usages) ? usages[k] : 0, pos, size, min, max };
                        if (f.usage == 0x39) {
                            hat = f;
                            n_hats++;
                        } else
                            axes[n_axes++] = f;
                    }
                }
                n_usages = 0;
                break;
            default: break;
        }
    }
    total_bits = pos;
    return depth == 0;
}

static int
get(const uint8_t *rep, const field_t *f)
{
    uint32_t v = 0;

    for (int i = 0; i < f->bits; i++)
        v |= (uint32_t) ((rep[(f->pos + i) >> 3] >> ((f->pos + i) & 7)) & 1) << i;
    if ((f->min < 0) && (v & (1u << (f->bits - 1))))
        v |= ~0u << f->bits;
    return (int) v;
}

static void
test_pad(const joystick_t *joy, int pad)
{
    const device_t   *dev   = joy->usb_device[pad];
    joystick_state_t *state = &joystick_state[0][pad];
    const int         port  = pad & 1; /* the card has two */
    const int         yellow = (joy == &joystick_logitech_wingman_formula_yellow_usb);
    uint8_t           b[256], rep[64], idle[8];
    int               n, mps, rlen;

    memset(joystick_state, 0, sizeof(joystick_state));
    for (int i = 0; i < MAX_JOYSTICKS; i++)
        for (int p = 0; p < MAX_JOY_POVS; p++)
            joystick_state[0][i].pov[p] = -1;

    void *priv = dev->init(dev);
    fake_frames(1);
    d = usbn_port_device(port);
    CHECK(d != NULL, "%s: pad %d on the port it is assigned", joy->name, pad + 1);
    CHECK(usbn_port_device(port ^ 1) == NULL, "%s: and on no other", joy->name);
    if (!d)
        return;

    d->reset(d);
    CHECK((ctrl_in(0x80, 6, 0x0100, 0, 8, b, 8) == 8) && (b[0] == 18), "%s: device descriptor", joy->name);
    mps = b[7];
    CHECK((mps == 8) || (mps == 64), "%s: bMaxPacketSize0 %d", joy->name, mps);
    CHECK((d->speed == USBN_SPEED_LOW) == (mps == 8), "%s: speed %d", joy->name, d->speed);
    CHECK(ctrl_out(0x00, 5, 7, 0) == 0 && d->addr == 7, "%s: address %d", joy->name, d->addr);
    n = ctrl_in(0x80, 6, 0x0200, 0, 255, b, mps);
    CHECK((n == 34) && (b[2] == 34) && (b[14] == 3), "%s: configuration descriptor (%d bytes)", joy->name, n);
    rlen                 = b[25] | (b[26] << 8);
    const int report_len = b[31];
    CHECK((mps == 64) || (report_len <= 8), "%s: a low-speed report is %d bytes", joy->name, report_len);
    CHECK(ctrl_in(0x80, 6, 0x0302, 0x0409, 255, b, mps) > 4, "%s: product string", joy->name);
    CHECK(ctrl_out(0x00, 9, 1, 0) == 0, "%s: configured", joy->name);

    n = ctrl_in(0x81, 6, 0x2200, 0, 255, b, mps);
    /* Logitech's yellow Formula says 65 of its 66 bytes to its own driver. */
    CHECK((n == rlen) || yellow, "%s: report descriptor %d bytes of %d", joy->name, n, rlen);
    CHECK(parse(b, n), "%s: report descriptor parses", joy->name);
    CHECK((total_bits + 7) / 8 == report_len, "%s: %d bits in a %d-byte report", joy->name, total_bits, report_len);
    CHECK(n_axes == joy->axis_count || yellow, "%s: %d axes, %d on the joystick", joy->name, n_axes, joy->axis_count);
    CHECK(n_buttons == joy->button_count, "%s: %d buttons, %d on the joystick", joy->name, n_buttons, joy->button_count);
    CHECK(n_hats == joy->pov_count, "%s: %d hats, %d on the joystick", joy->name, n_hats, joy->pov_count);

    /* The first poll reports, then NAK until something changes. */
    n = d->packet(d, USB_PID_IN, 1, rep, report_len);
    CHECK(n == report_len, "%s: first report %d", joy->name, n);
    CHECK(!report_id || (rep[0] == report_id), "%s: report ID %d", joy->name, rep[0]);
    CHECK(d->packet(d, USB_PID_IN, 1, rep, report_len) == USBN_NAK, "%s: NAK while nothing changes", joy->name);

    for (int a = 0; a < joy->axis_count; a++) {
        static const int pos[3] = { -32768, 0, 32767 };
        for (int k = 0; k < 3; k++) {
            state->axis[a] = pos[k] ? pos[k] : 1; /* off the resting state */
            state->button[0] ^= 1;                /* always a change */
            n = d->packet(d, USB_PID_IN, 1, rep, report_len);
            const field_t *f    = &axes[a];
            const int      v    = get(rep, f);
            const int      want = (k == 0) ? f->min : ((k == 2) ? f->max : ((f->min + f->max + 1) / 2));
            /* A field a bit wider than its value has a smaller maximum: f->max says it. */
            CHECK((n == report_len) && (abs(v - want) <= 1), "%s: axis %d at %d reads %d, not %d", joy->name, a, pos[k], v, want);
        }
        state->axis[a] = 0;
    }
    state->button[0] = 0;
    d->packet(d, USB_PID_IN, 1, rep, report_len);
    for (int i = 0; i < n_buttons; i++) {
        state->button[i] = 1;
        n                = d->packet(d, USB_PID_IN, 1, rep, report_len);
        for (int k = 0; (n > 0) && (k < n_buttons); k++) {
            const int on = (rep[button_pos[k] >> 3] >> (button_pos[k] & 7)) & 1;
            CHECK(on == (k == i), "%s: button %d with %d pressed", joy->name, k + 1, i + 1);
        }
        CHECK(n == report_len, "%s: button %d reports", joy->name, i + 1);
        state->button[i] = 0;
    }
    if (n_hats) {
        for (int angle = -1; angle < 360; angle += (angle < 0) ? 1 : 90) {
            state->pov[0] = angle;
            state->button[0] ^= 1;
            n           = d->packet(d, USB_PID_IN, 1, rep, report_len);
            const int v = get(rep, &hat);
            if (angle < 0)
                CHECK((v < hat.min) || (v > hat.max), "%s: released hat %d is in %d..%d", joy->name, v, hat.min, hat.max);
            else {
                const int steps = hat.max - hat.min + 1;
                CHECK(v == hat.min + (angle * steps) / 360, "%s: hat at %d reads %d", joy->name, angle, v);
            }
        }
    }

    /* The class requests. */
    CHECK(ctrl_in(0xa1, 1, 0x0100 | report_id, 0, report_len, b, mps) == report_len, "%s: GET_REPORT", joy->name);
    CHECK(ctrl_out(0x21, 0x0a, 0x0500, 0) == 0, "%s: SET_IDLE", joy->name);
    CHECK((ctrl_in(0xa1, 2, 0, 0, 1, idle, mps) == 1) && (idle[0] == 5), "%s: GET_IDLE", joy->name);

    dev->close(priv);
    fake_frames(1);
    CHECK(usbn_port_device(port) == NULL, "%s: off the bus at its close", joy->name);
}

int
main(void)
{
    void *card = usb_uhci_via_device.init(&usb_uhci_via_device);

    for (unsigned m = 0; m < sizeof(hid_pad_models) / sizeof(hid_pad_models[0]); m++) {
        int used = 0;
        for (unsigned j = 0; j < sizeof(joys) / sizeof(joys[0]); j++)
            used += ((unsigned) (joys[j]->usb_device[0]->local >> 8) == m);
        CHECK(used == 1, "%s is on %d joystick types", hid_pad_models[m].product, used);
    }

    /* Settings > Ports > USB. */
    snprintf(usbn_port_cfg[0], sizeof(usbn_port_cfg[0]), "gamepad1");
    snprintf(usbn_port_cfg[1], sizeof(usbn_port_cfg[1]), "gamepad2");
    for (unsigned j = 0; j < sizeof(joys) / sizeof(joys[0]); j++)
        for (int pad = 0; pad < 2; pad++)
            test_pad(joys[j], pad);
    snprintf(usbn_port_cfg[0], sizeof(usbn_port_cfg[0]), "gamepad3");
    snprintf(usbn_port_cfg[1], sizeof(usbn_port_cfg[1]), "gamepad4");
    for (unsigned j = 0; j < sizeof(joys) / sizeof(joys[0]); j++) {
        CHECK(joys[j]->max_joysticks == MAX_USB_JOYSTICKS, "%s: %d pads", joys[j]->name, joys[j]->max_joysticks);
        for (int pad = 2; pad < MAX_USB_JOYSTICKS; pad++)
            test_pad(joys[j], pad);
    }
    snprintf(usbn_port_cfg[0], sizeof(usbn_port_cfg[0]), "gamepad1");
    snprintf(usbn_port_cfg[1], sizeof(usbn_port_cfg[1]), "gamepad2");

    /* Not assigned: not plugged in. */
    usbn_port_cfg[0][0] = '\0';
    void *priv          = gamepad_usb_device.init(&gamepad_usb_device);
    fake_frames(1);
    CHECK(!usbn_port_device(0), "a pad with no port stays unplugged");
    gamepad_usb_device.close(priv);

    /* Behind the hub. */
    snprintf(usbn_port_cfg[0], sizeof(usbn_port_cfg[0]), "hub");
    snprintf(usbn_port_cfg[USBN_HUB_BASE], sizeof(usbn_port_cfg[0]), "gamepad1");
    void *hub = usb_hub_4port_device.init(&usb_hub_4port_device);
    priv      = gamepad_usb_device.init(&gamepad_usb_device);
    fake_frames(1);
    CHECK(usbn_port_device(USBN_HUB_BASE) != NULL, "a pad on the hub's first port");
    gamepad_usb_device.close(priv);
    fake_frames(1);
    usb_hub_4port_device.close(hub);
    usb_uhci_via_device.close(card);

    printf("%d checks, %d failures\n", fake_checks, fake_failures);
    return fake_failures ? 1 : 0;
}
