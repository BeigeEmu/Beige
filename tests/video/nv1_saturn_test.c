/*
 * Beige: tests of the NV1's Sega Saturn controller ports (src/video/nv/nv1/nv1_saturn.c).
 *
 * A Control Pad is read as NVIDIA's driver reads it, TH high and TR low, TH low and TR high. The
 * host gives a hat as whole degrees clockwise from up, -1 centred (joystick_state[].pov): each
 * angle must press the nearest of the pad's eight directions and nothing else.
 */
#include <stdio.h>
#include <string.h>

#include "../../src/video/nv/nv1/nv1_saturn.c"

joystick_state_t joystick_state[GAMEPORT_MAX][MAX_JOYSTICKS];

int
device_get_config_int(const char *name)
{
    return !strcmp(name, "saturn_a") ? NV1_SAT_PAD : 0;
}

static nv1_t nv1;
static int   checks;
static int   failed;

/* The pad's D3-D0 with TH low and TR high: right, left, down, up; 0 pressed. */
static int
directions(int pov)
{
    joystick_state[0][0].pov[0] = pov;
    nv1_saturn_write(&nv1, 0, 0x20);
    return ~nv1_saturn_read(&nv1, 0) & 0xf;
}

static void
check(const char *what, int pov, int got, int want)
{
    checks++;
    if (got != want) {
        failed++;
        printf("%s, hat %d: directions %X, expected %X (right 8, left 4, down 2, up 1)\n", what, pov, got, want);
    }
}

int
main(void)
{
    static const int want[8] = { 0x1, 0x9, 0x8, 0xa, 0x2, 0x6, 0x4, 0x5 };

    joystick_state[0][0].plat_joystick_nr = 1;
    nv1_saturn_init(&nv1);

    for (int i = 0; i < 8; i++)
        check("direction", i * 45, directions(i * 45), want[i]);
    check("centre", -1, directions(-1), 0);

    /* Between them the nearest one: 22.5 degrees to each side. */
    for (int pov = 0; pov <= 360; pov++) {
        int near = 0;
        int best = 1000;
        for (int i = 0; i <= 8; i++) {
            int d = (pov > i * 45) ? pov - i * 45 : i * 45 - pov;
            if (d < best) {
                best = d;
                near = i & 7;
            }
        }
        check("between", pov, directions(pov), want[near]);
    }

    /* Not an angle. */
    check("no hat", 0xffff, directions(0xffff), 0);
    check("no hat", AXIS_NOT_PRESENT, directions(AXIS_NOT_PRESENT), 0);

    /* The stick still works beside a centred hat, and the other nibbles hold no direction. */
    joystick_state[0][0].axis[1] = -32768;
    check("stick up", -1, directions(-1), 0x1);
    joystick_state[0][0].axis[1] = 0;
    joystick_state[0][0].pov[0]  = 90;
    nv1_saturn_write(&nv1, 0, 0x40);
    check("buttons", 90, ~nv1_saturn_read(&nv1, 0) & 0xf, 0);

    /* Nothing plugged in. */
    joystick_state[0][0].plat_joystick_nr = 0;
    check("absent", 0, directions(0), 0);

    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
