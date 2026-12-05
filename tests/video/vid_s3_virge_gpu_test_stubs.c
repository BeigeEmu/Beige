/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          What vid_s3_virge_gpu_test.c's copy of vid_s3_virge.c needs
 *          from the rest of the emulator: the log, and the thread events
 *          the GPU lane's busy check would set (never reached).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <beige/beige.h>
#include <beige/thread.h>
#include <beige/plat.h>
#include <beige/path.h>

void
pclog_ex(const char *fmt, va_list ap)
{
    vprintf(fmt, ap);
}

void
pclog(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

void
thread_set_event(event_t *arg)
{
    (void) arg;
    abort();
}

/* vid_s3_virge_vk.c's telemetry file (VIRGE_VK_TELEMETRY, never set here) */
char usr_path[1024];

FILE *
plat_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

void
path_append_filename(char *dest, const char *s1, const char *s2)
{
    sprintf(dest, "%s/%s", s1, s2);
}
