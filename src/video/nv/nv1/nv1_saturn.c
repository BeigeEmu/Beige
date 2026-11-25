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

/* The handshake report, a nibble per TR edge after TH falls: the type (1,
   analog), the size in bytes, the two button bytes, then a byte per axis --
   the Saturn's own IDs, 13h Arcade Racer, 15h Mission Stick, 16h 3D Control
   Pad. NVRM reads the type on the first edge (C005B0F1h) and then takes the
   size as the number of byte pairs to read (C0059AE3h), so it must be the
   real one: Ymir sends 1, 5 for the Racer too (marked unchecked there), which
   would make NVRM read two more axes. Past the end: 0, 1, as Ymir. */
static int
sat_report_len(const nv1_saturn_t *p)
{
    switch (p->type) {
        case NV1_SAT_RACER:
            return 3;
        case NV1_SAT_STICK:
            return 5;
        default:
            return 6;
    }
}

static uint8_t
sat_nibble(const nv1_saturn_t *p, int pos)
{
    uint16_t b    = p->buttons;
    int      size = sat_report_len(p);
    uint8_t  axis[4];
    switch (pos) {
        case 0:
            return 0x1;
        case 1:
            return size;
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
    /* Axes in report order: Racer the wheel; Mission Stick X, Y, throttle;
       3D Control Pad X, Y, then the R and L triggers (released, 0). */
    axis[0] = p->x;
    axis[1] = p->y;
    axis[2] = (p->type == NV1_SAT_STICK) ? p->z : 0;
    axis[3] = 0;
    int n   = (pos - 6) >> 1;
    if (n < size - 2)
        return (pos & 1) ? (axis[n] & 0xf) : (axis[n] >> 4);
    return (pos - 2 * size - 2) & 1;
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
                sat_sample(p);
                p->pos = 0;
                p->tl  = tr;
                p->in  = 0x1;
            } else if (tr != p->tl) {
                p->tl = tr;
                p->in = sat_nibble(p, p->pos);
                if (p->pos < 64)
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
    for (int i = 0; i < 2; i++) {
        nv1_saturn_t *p = &nv1->saturn[i];
        p->type         = device_get_config_int(type_cfg[i]);
        p->joy          = device_get_config_int(joy_cfg[i]);
        p->out          = 0x60;
        p->pos = -1;
        p->tl = 1;
        p->in = 0x1;
        p->buttons         = 0xffff;
        p->x = p->y = 0x80;
        p->resp     = sat_respond(p, p->out);
    }
}
