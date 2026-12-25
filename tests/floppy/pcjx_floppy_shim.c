/*
 * Host services for the PC JX floppy test's engine (pcjx_floppy_engine).
 *
 * The engine is the real floppy path compiled as C: fdd.c, fdd_86f.c,
 * fdd_img.c, fdc_common_upd765.c and fdc_common_ctrl.c. Every service it
 * takes from the rest of the emulator is renamed to pcjx_floppy_* by
 * tests/CMakeLists.txt (so this file's definitions below carry those names
 * too). The services here are inert; the ones the tests observe (timers,
 * interrupts, DMA, I/O decoders, the machine identity) are defined in
 * pcjx_floppy_test.cpp.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/ui.h>
#include <beige/fdd.h>
#include <beige/fdd_audio.h>
#include <beige/fdd_tape.h>
#include <beige/plat_floppy_ioctl.h>
#include <beige/plat_unused.h>
#include <beige/plat.h>
#include <beige/path.h>
#include <beige/random.h>

/* cpu_state is cpu_states[0] (CPU_FX): only the I/O cycle charge touches it. */
cpu_state_t cpu_states[1];
int         isa_cycles = 1;
int         is486;
int         machine;
/* fdc_reset() and the PS/2 DENSEL check compare the machine's init. */
const machine_t machines[1] = { { .init = NULL } };

int
machine_ps2_8086_init(UNUSED(const machine_t *model))
{
    return 0;
}

int
machine_at_if386sx_init(UNUSED(const machine_t *model))
{
    return 0;
}

int
machine_ps1_m2121_init(UNUSED(const machine_t *model))
{
    return 0;
}

void
ui_sb_update_icon(UNUSED(int tag), UNUSED(int active))
{
}

void
ui_sb_update_icon_write(UNUSED(int tag), UNUSED(int write))
{
}

void
ui_sb_update_icon_state(UNUSED(int tag), UNUSED(int state))
{
}

void
ui_sb_update_icon_wp(UNUSED(int tag), UNUSED(int state))
{
}

/* No floppy tape drive on any select line. */
int
fdd_tape_present(UNUSED(void *priv))
{
    return 0;
}

int
fdd_tape_track0(UNUSED(void *priv))
{
    return 0;
}

int
fdd_tape_get_flags(UNUSED(void *priv))
{
    return 0;
}

int
fdd_tape_step(UNUSED(void *priv), UNUSED(int steps))
{
    return 0;
}

void
fdd_tape_init(void)
{
}

void
fdd_tape_eject(void)
{
}

/* Silent drives with a fixed 10 ms seek. */
double
fdd_audio_get_seek_time(UNUSED(void *priv), UNUSED(int track_count), UNUSED(int is_seek_down))
{
    return 10000.0;
}

void
fdd_audio_set_motor_enable(UNUSED(void *priv), UNUSED(int motor_enable))
{
}

void
fdd_audio_play_multi_track_seek(UNUSED(void *priv), UNUSED(int from_track), UNUSED(int to_track))
{
}

int
floppy_ioctl_read_sector(UNUSED(void *priv), UNUSED(int track), UNUSED(int side), UNUSED(int sector),
                         UNUSED(uint8_t *buffer))
{
    return 0;
}

int
floppy_ioctl_write_sector(UNUSED(void *priv), UNUSED(int track), UNUSED(int side), UNUSED(int sector),
                          UNUSED(const uint8_t *buffer))
{
    return 0;
}

void
floppy_ioctl_close(UNUSED(void *priv))
{
}

FILE *
plat_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

char *
path_get_extension(char *path)
{
    char *dot = strrchr(path, '.');

    return dot ? dot + 1 : path + strlen(path);
}

void
pclog_ex(UNUSED(const char *fmt), UNUSED(va_list ap))
{
}

void
pclog(UNUSED(const char *fmt), ...)
{
}

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}

uint8_t
random_generate(void)
{
    return 0;
}
