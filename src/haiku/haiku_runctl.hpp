/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: run control.
 *
 *          The native UI was written against upstream 86Box's run control
 *          layer (runctl.c, pause reasons, run modes, calls on the
 *          emulation thread), which Beige does not have. This is the same
 *          interface, kept to what the UI uses, built on Beige's own
 *          mechanisms: dopause / do_pause() and the pause acknowledgement,
 *          fast_forward, cpu_thread_run, and the emulation loop of the Qt
 *          UI (qt_main.cpp main_thread_fn: automation, the GDB stub, the
 *          debug command file, hard resets while paused, NVR saves).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_RUNCTL_HPP
#define HAIKU_RUNCTL_HPP

#include <stdint.h>

/* C linkage: the UI includes this inside extern "C" blocks too. */
#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RUN_STOPPED = 0, /* no emulation thread */
    RUN_STARTING,
    RUN_RUNNING,
    RUN_PAUSED,
    RUN_STOPPING
} run_state_t;

typedef enum {
    RUN_PAUSE_USER    = 1 << 0, /* menu, pause key, VM manager, plat_pause() */
    RUN_PAUSE_DIALOG  = 1 << 1, /* modal dialog over the main window */
    RUN_PAUSE_FOCUS   = 1 << 2,
    RUN_PAUSE_MESSAGE = 1 << 4,
    RUN_PAUSE_SYNC    = 1 << 6, /* quiesce the emulation around a device change */
} run_pause_t;

typedef enum {
    RUN_MODE_REALTIME = 0,
    RUN_MODE_FAST
} run_mode_t;

void     runctl_pause(run_pause_t reason);
void     runctl_pause_wait(run_pause_t reason);
void     runctl_resume(run_pause_t reason);
void     runctl_pause_user_toggle(void);
uint32_t runctl_pause_reasons(void);
int      runctl_paused(void);

void       runctl_set_mode(run_mode_t mode);
run_mode_t runctl_mode(void);
void       runctl_fast_forward_toggle(void);

run_state_t runctl_state(void);
void        runctl_request_stop(void);
void        runctl_thread_starting(void);

/* The emulation thread's loop; returns once a stop or power-off is requested. */
void runctl_run_loop(void (*pass)(void));

/* Runs fn with the machine quiesced (on the caller's thread, the emulation
   thread parked at its pause point), or at once when there is no emulation
   thread or the caller is it. */
void runctl_call(void (*fn)(void *arg), void *arg);
void runctl_call_wait(void (*fn)(void *arg), void *arg);

/* The last speed the core reported (ui_emu_status()). */
int  runctl_speed(void);
void runctl_speed_set(int speed_percent);

#ifdef __cplusplus
}
#endif

#endif
