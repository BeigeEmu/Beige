/*
 * Beige - IBM PC and compatibles emulator.
 *
 * NV1/STG2000 Sega Saturn controller ports.
 *
 * The board's two Saturn ports (the NVSGP / NVASGP "SEGA interface ASIC" in
 * the STG2000 datasheet) appear as general-purpose bits in the DAC's indexed
 * registers: port A data at 300h and its mode at 301h, port B at 302h/303h.
 * NVRM 4.02.101 sets both modes to 9Fh and both data registers to 60h at
 * start-up (C005B8F7h) and then drives the pins itself. Data bits: 40h TH and
 * 20h TR are outputs, 10h TL and 0Fh D3-D0 are inputs. It reads a Control Pad
 * by stepping TH/TR through 60h/20h/40h/00h (C0059840h), and the other
 * devices with the three-wire handshake: TH low, TR toggled, TL following it
 * and a nibble per step (C0059AE3h).
 *
 * The devices behave as Ymir models them (libs/ymir-core, smpc/peripheral):
 * Control Pad, 3D Control Pad (analog mode), Mission Stick (three axes) and
 * Arcade Racer; buttons are active low. Each port reads the emulated
 * joystick its configuration names (joystick_state[0][n]), which a host
 * joystick or automation's joy command drives. A port may hold a multi-tap
 * instead, as NVRM reads it (C005A215h): six ports, the first that many
 * emulated joysticks from the configured one, each a device of one type.
 */
#include <stdint.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/gameport.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include "nv1.h"

/* Button word as Ymir lays it out: 15-8 right, left, down, up, start, A, C,
   B; 7-3 R, X, Y, Z, L; 2-0 unused (1). A set bit is a released button. */
enum {
    SAT_RIGHT = 0x8000,
    SAT_LEFT  = 0x4000,
    SAT_DOWN  = 0x2000,
    SAT_UP    = 0x1000,
    SAT_START = 0x0800,
    SAT_A     = 0x0400,
    SAT_C     = 0x0200,
    SAT_B     = 0x0100,
    SAT_R     = 0x0080,
    SAT_X     = 0x0040,
    SAT_Y     = 0x0020,
    SAT_Z     = 0x0010,
    SAT_L     = 0x0008
};

/* Host button n (of the emulated joystick) to Saturn button, in the order of
   NVIDIA's drivers' Windows buttons (NVSGAPD1.VXD: A B C X Y Z R L Start), so
   host button n is Windows button n. */
static const uint16_t sat_button_map[] = { SAT_A, SAT_B, SAT_C, SAT_X, SAT_Y, SAT_Z, SAT_R, SAT_L, SAT_START };

static uint8_t
sat_axis8(int v)
{
    if (v == AXIS_NOT_PRESENT)
        return 0x80;
    int u = (v + 32768) >> 8;
    return (u < 0) ? 0 : (u > 255) ? 255 : u;
}

/* Sample the joystick into the report the handshake sends. */
static void
sat_sample(nv1_saturn_t *p)
{
    uint16_t btn = 0xffff;
    p->x = p->y = 0x80;
    p->z = 0;
    if (p->joy >= 0 && p->joy < MAX_JOYSTICKS && JOYSTICK_PRESENT(0, p->joy)) {
        const joystick_state_t *js = &joystick_state[0][p->joy];
        int                     ax = js->axis[0], ay = js->axis[1];
        p->x = sat_axis8(ax);
        p->y = sat_axis8(ay);
        p->z = sat_axis8(js->axis[2]);
        if (js->axis[2] == AXIS_NOT_PRESENT)
            p->z = 0x80;
        for (int i = 0; i < (int) (sizeof(sat_button_map) / sizeof(sat_button_map[0])); i++)
            if (js->button[i])
                btn &= ~sat_button_map[i];
        /* The d-pad from the stick (a third of the way out) or the hat. */
        int pov = js->pov[0];
        if (ax != AXIS_NOT_PRESENT && ax < -10922)
            btn &= ~SAT_LEFT;
        if (ax != AXIS_NOT_PRESENT && ax > 10922)
            btn &= ~SAT_RIGHT;
        if (ay != AXIS_NOT_PRESENT && ay < -10922)
            btn &= ~SAT_UP;
        if (ay != AXIS_NOT_PRESENT && ay > 10922)
            btn &= ~SAT_DOWN;
        if (pov >= 0 && pov <= 360) {
            /* Whole degrees clockwise from up, -1 centred: the nearest of
               the pad's eight directions. */
            static const uint16_t hat[8] = {
                SAT_UP, SAT_UP | SAT_RIGHT, SAT_RIGHT, SAT_DOWN | SAT_RIGHT,
                SAT_DOWN, SAT_DOWN | SAT_LEFT, SAT_LEFT, SAT_UP | SAT_LEFT
            };
            btn &= ~hat[((pov * 2 + 45) / 90) & 7];
        }
    }
    /* The Arcade Racer has no L/R, and its wheel gives Left/Right past a
       fixed band (Ymir: 111 and 143); Up/Down are its gear paddles. */
    if (p->type == NV1_SAT_RACER) {
        btn |= SAT_L | SAT_R | SAT_LEFT | SAT_RIGHT;
        if (p->x <= 111)
            btn &= ~SAT_LEFT;
        if (p->x >= 143)
            btn &= ~SAT_RIGHT;
    }
    p->buttons = btn;
}

/* The handshake report, a nibble per TR edge after TH falls, latched as TH
   falls. An analog device sends its type (1), its size in bytes, the two
   button bytes, then a byte per axis -- the Saturn's own IDs, 13h Arcade
   Racer, 15h Mission Stick, 16h 3D Control Pad. NVRM reads the type on the
   first edge (C005B0F1h) and then takes the size as the number of byte pairs
   to read (C0059AE3h), so it must be the real one: Ymir sends 1, 5 for the
   Racer too (marked unchecked there), which would make NVRM read two more
   axes. Past the end: 0, 1, as Ymir. */
static int
sat_report_len(int type)
{
    switch (type) {
        case NV1_SAT_PAD:
            return 2;
        case NV1_SAT_RACER:
            return 3;
        case NV1_SAT_STICK:
            return 5;
        default:
            return 6;
    }
}

/* A device's bytes, high nibble first: buttons, then the axes in report
   order -- Racer the wheel; Mission Stick X, Y, throttle; 3D Control Pad X,
   Y, then the R and L triggers (released, 0). */
static int
sat_put_data(const nv1_saturn_t *d, uint8_t *nib)
{
    uint16_t b    = d->buttons;
    int      size = sat_report_len(d->type);
    uint8_t  bytes[6];
    bytes[0] = b >> 8;
    bytes[1] = (b & 0xf8) | 0x4;
    bytes[2] = d->x;
    bytes[3] = d->y;
    bytes[4] = (d->type == NV1_SAT_STICK) ? d->z : 0;
    bytes[5] = 0;
    for (int i = 0; i < size; i++) {
        nib[2 * i]     = bytes[i] >> 4;
        nib[2 * i + 1] = bytes[i] & 0xf;
    }
    return 2 * size;
}

/* The multi-tap (NVRM's type 4, C005A215h): 4, 1 (the ID byte 41h), then 6,
   0 (six ports), then per port a header -- type (0 a Control Pad, 1 an
   analog device, Fh none) and size in bytes -- and the device's bytes. NVRM
   keeps the first six players; a pad on the tap is read the analog way.
   Port n of the tap is the emulated joystick joy + n, with the tap's device
   type, while that joystick is present; the rest are empty. */
static void
sat_latch(nv1_saturn_t *p)
{
    int n = 0;
    if (p->type != NV1_SAT_MULTITAP) {
        sat_sample(p);
        p->nib[n++] = 0x1;
        p->nib[n++] = sat_report_len(p->type);
        n += sat_put_data(p, &p->nib[n]);
    } else {
        p->nib[n++] = 0x4;
        p->nib[n++] = 0x1;
        p->nib[n++] = 0x6;
        p->nib[n++] = 0x0;
        for (int port = 0; port < 6; port++) {
            nv1_saturn_t d = { 0 };
            d.type         = p->tap_type;
            d.joy          = p->joy + port;
            if (d.type == NV1_SAT_NONE || d.joy >= MAX_JOYSTICKS || !JOYSTICK_PRESENT(0, d.joy)) {
                p->nib[n++] = 0xf;
                p->nib[n++] = 0x0;
                continue;
            }
            sat_sample(&d);
            p->nib[n++] = (d.type == NV1_SAT_PAD) ? 0x0 : 0x1;
            p->nib[n++] = sat_report_len(d.type);
            n += sat_put_data(&d, &p->nib[n]);
        }
    }
    p->nlen = n;
}

static uint8_t
sat_nibble(const nv1_saturn_t *p, int pos)
{
    if (pos < p->nlen)
        return p->nib[pos];
    return (pos - p->nlen) & 1;
}

/* The pins' response to a write of TH/TR; returns D3-D0 and TL (bit 4).
   NVRM tells the devices apart by the Saturn ID (C005AF04h): D3|D2 and
   D1|D0 read with TH high, then with TH low and TR high -- 1011b (Bh) a
   Control Pad, 0101b (5) a handshake device, which so answers 0001b with TH
   high and again when TH falls, before any TR edge. */
static uint8_t
sat_respond(nv1_saturn_t *p, uint8_t out)
{
    int th = !!(out & 0x40), tr = !!(out & 0x20);
    switch (p->type) {
        case NV1_SAT_NONE:
            return 0x1f;
        case NV1_SAT_PAD:
            sat_sample(p);
            switch (out & 0x60) {
                case 0x60:
                    return 0x10 | (p->buttons & 0x8) | 0x4;
                case 0x20:
                    return 0x10 | ((p->buttons >> 12) & 0xf);
                case 0x40:
                    return 0x10 | ((p->buttons >> 8) & 0xf);
                default:
                    return 0x10 | ((p->buttons >> 4) & 0xf);
            }
        default:
            if (th) {
                p->pos = -1;
                p->tl  = 1;
                p->in  = 0x1;
            } else if (p->pos < 0) {
                /* TH just fell: the report is latched, nothing sent yet. */
                sat_latch(p);
                p->pos = 0;
                p->tl  = tr;
                p->in  = 0x1;
            } else if (tr != p->tl) {
                p->tl = tr;
                p->in = sat_nibble(p, p->pos);
                if (p->pos < 255)
                    p->pos++;
            }
            return (p->tl << 4) | p->in;
    }
}

uint8_t
nv1_saturn_read(nv1_t *nv1, int port)
{
    nv1_saturn_t *p = &nv1->saturn[port];
    /* A Control Pad answers the current TH/TR at once, so sample on reads
       too: NVRM sets the pins and reads them back later. */
    if (p->type == NV1_SAT_PAD)
        p->resp = sat_respond(p, p->out);
    return 0x80 | (p->out & 0x60) | (p->resp & 0x1f);
}

void
nv1_saturn_write(nv1_t *nv1, int port, uint8_t val)
{
    nv1_saturn_t *p = &nv1->saturn[port];
    p->out          = val;
    p->resp         = sat_respond(p, val);
}

void
nv1_saturn_init(nv1_t *nv1)
{
    static const char *const type_cfg[2] = { "saturn_a", "saturn_b" };
    static const char *const joy_cfg[2]  = { "saturn_a_joy", "saturn_b_joy" };
    static const char *const tap_cfg[2]  = { "saturn_a_tap", "saturn_b_tap" };
    for (int i = 0; i < 2; i++) {
        nv1_saturn_t *p = &nv1->saturn[i];
        p->type         = device_get_config_int(type_cfg[i]);
        p->joy          = device_get_config_int(joy_cfg[i]);
        p->tap_type     = device_get_config_int(tap_cfg[i]);
        p->out          = 0x60;
        p->pos = -1;
        p->tl = 1;
        p->in = 0x1;
        p->buttons         = 0xffff;
        p->x = p->y = 0x80;
        p->resp     = sat_respond(p, p->out);
    }
}
