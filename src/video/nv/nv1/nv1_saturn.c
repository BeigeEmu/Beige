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
 * joystick or automation's joy command drives.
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

/* Host button n (of the emulated joystick) to Saturn button. */
static const uint16_t sat_button_map[] = { SAT_A, SAT_B, SAT_C, SAT_X, SAT_Y, SAT_Z, SAT_L, SAT_R, SAT_START };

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
        if (pov >= 0 && pov != 0xffff && pov <= 36000) {
            if (pov > 27000 || pov < 9000)
                btn &= ~SAT_UP;
            if (pov > 0 && pov < 18000)
                btn &= ~SAT_RIGHT;
            if (pov > 9000 && pov < 27000)
                btn &= ~SAT_DOWN;
            if (pov > 18000)
                btn &= ~SAT_LEFT;
        }
    }
    p->buttons = btn;
}

/* The handshake report, a nibble per TR edge: ID 1, size 5 (or 9), the
   buttons, then the axes, ending 0, 1 (Ymir's three-wire sequences). */
static uint8_t
sat_nibble(const nv1_saturn_t *p, int pos)
{
    uint16_t b = p->buttons;
    switch (pos) {
        case 0:
            return 0x1;
        case 1:
            return 0x5;
        case 2:
            return (b >> 12) & 0xf;
        case 3:
            return (b >> 8) & 0xf;
        case 4:
            return (b >> 4) & 0xf;
        case 5:
            return (b & 0x8) | 0x4;
        default:
            break;
    }
    switch (p->type) {
        case NV1_SAT_RACER:
            switch (pos) {
                case 6:
                    return p->x >> 4;
                case 7:
                    return p->x & 0xf;
                case 8:
                    return 0x0;
                default:
                    return 0x1;
            }
        case NV1_SAT_STICK:
            switch (pos) {
                case 6:
                    return p->x >> 4;
                case 7:
                    return p->x & 0xf;
                case 8:
                    return p->y >> 4;
                case 9:
                    return p->y & 0xf;
                case 10:
                    return p->z >> 4;
                case 11:
                    return p->z & 0xf;
                default:
                    return 0x0;
            }
        default: /* 3D Control Pad, analog: X, Y, L, R */
            switch (pos) {
                case 6:
                    return p->x >> 4;
                case 7:
                    return p->x & 0xf;
                case 8:
                    return p->y >> 4;
                case 9:
                    return p->y & 0xf;
                case 10:
                case 11:
                case 12:
                case 13:
                    return 0x0; /* L and R triggers released */
                case 14:
                    return 0x0;
                default:
                    return 0x1;
            }
    }
}

static int
sat_report_len(const nv1_saturn_t *p)
{
    switch (p->type) {
        case NV1_SAT_RACER:
            return 10;
        case NV1_SAT_STICK:
            return 14;
        default:
            return 16;
    }
}

/* The pins' response to a write of TH/TR; returns D3-D0 and TL (bit 4). */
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
                p->pos = 0;
                p->tl  = 0;
                return 0x1f;
            }
            if (p->pos == 0 || tr != p->tl) {
                if (p->pos == 0)
                    sat_sample(p);
                p->tl     = tr;
                p->in     = sat_nibble(p, p->pos);
                p->pos    = (p->pos + 1) % sat_report_len(p);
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
    for (int i = 0; i < 2; i++) {
        nv1_saturn_t *p = &nv1->saturn[i];
        p->type         = device_get_config_int(type_cfg[i]);
        p->joy          = device_get_config_int(joy_cfg[i]);
        p->out          = 0x60;
        p->pos = p->tl = p->in = 0;
        p->buttons         = 0xffff;
        p->x = p->y = 0x80;
        p->resp     = sat_respond(p, p->out);
    }
}
