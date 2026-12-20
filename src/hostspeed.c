/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The host speed test (hostspeed.h): guest code (tools/hostspeed) on
 *          a bare processor and RAM -- no board, BIOS or ROMs -- run by the
 *          recompiler, and by the interpreter, as fast as the host can.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifdef _WIN32
#    ifndef _WIN32_WINNT
#        define _WIN32_WINNT 0x0A00
#    endif
#    include <windows.h>
#endif
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__APPLE__) && defined(__aarch64__)
#    include <pthread.h>
#endif
#include <wchar.h>
#include <beige/beige.h>
#include "cpu.h"
#include "x86.h"
#include "x86seg.h"
#include "x86seg_common.h"
#include "codegen_public.h"
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/plat.h>
#include <beige/timer.h>
#include <beige/cpu_lock.h>
#include <beige/hostspeed.h>
#include <beige/hostspeed_guest.h>

#define SAMPLE_MS 60

static pc_timer_t tick[2];

static double
now_s(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec + (double) ts.tv_nsec / 1e9;
}

/* A machine's timers come every few microseconds. The list of running
   timers may not go empty, so there are two. */
static void
tick_callback(void *priv)
{
    pc_timer_t *timer = (pc_timer_t *) priv;

    timer_advance_u64(timer, ((timer == &tick[0]) ? 10 : 1000) * TIMER_USEC);
}

static uint32_t
guest_result(int n)
{
    uint32_t v;

    memcpy(&v, &ram[HOSTSPEED_GUEST_RESULT + n * 4], 4);
    return v;
}

static int
processor_find(const char *family, uint32_t mhz)
{
    for (int f = 0; cpu_families[f].package; f++) {
        if (strcmp(cpu_families[f].internal_name, family))
            continue;
        for (int c = 0; cpu_families[f].cpus[c].cpu_type; c++) {
            const uint32_t r = cpu_families[f].cpus[c].rspeed / 1000000;

            if ((r >= mhz - 2) && (r <= mhz + 2)) {
                cpu_f = (cpu_family_t *) &cpu_families[f];
                cpu   = c;
                return 1;
            }
        }
    }
    return 0;
}

/* The processor, 16 MB of RAM and the guest code, at its entry */
static int
processor_start(const char *family, uint32_t mhz, int recompiler, int sse)
{
    if (!processor_find(family, mhz))
        return 0;

    fpu_type                 = FPU_INTERNAL;
    fpu_softfloat            = 0;
    cpu_use_dynarec          = recompiler;
    cpu_override_interpreter = 0;
    cpu_waitstates           = 0;
    cpu_smp_requested        = 1;
    mem_size                 = 16384;

    for (int i = 0; i < 2; i++)
        timer_disable(&tick[i]);

    io_init();
    timer_init();
    device_init();
    cpu_set();
    pc_speed_changed();
    mem_reset();
    resetx86();

    for (int i = 0; i < 2; i++) {
        timer_add(&tick[i], tick_callback, &tick[i], 0);
        timer_set_delay_u64(&tick[i], (i ? 1000 : 10) * TIMER_USEC);
    }

    memcpy(&ram[HOSTSPEED_GUEST_LOAD], hostspeed_guest, sizeof(hostspeed_guest));
    loadcs(HOSTSPEED_GUEST_LOAD >> 4);
    cpu_state.pc = 0;
    EBX          = sse;
    cycles       = 0;
    return 1;
}

static void
run_ms(int ms)
{
    while (ms--)
        cpu_exec(cpu_s->rspeed / 1000);
}

/* Emulated MHz: the best of <samples> stretches, as anything else the host
   does only slows one down. A stretch is whole frames' worth of code, so
   that each holds the same mix. */
static double
processor_time(const char *family, uint32_t mhz, int recompiler, int sse, int samples)
{
    double best = 0.0;

    if (!processor_start(family, mhz, recompiler, sse))
        return 0.0;

    /* Set up, and run the code until it is compiled */
    for (int ms = 0; guest_result(0) < (recompiler ? 8u : 2u); ms++) {
        if (ms == 4000)
            return 0.0;
        run_ms(1);
    }

    for (int s = 0; s < samples; s++) {
        const double   from  = now_s();
        const uint32_t frame = guest_result(0);
        double         to;
        uint64_t       ms = 0;

        do {
            run_ms(1);
            ms++;
            to = now_s();
        } while (((to - from) < (SAMPLE_MS / 1000.0)) || (guest_result(0) == frame));

        if ((((double) ms * mhz) / 1000.0 / (to - from)) > best)
            best = ((double) ms * mhz) / 1000.0 / (to - from);
    }
    return best;
}

/* The checksum after <frames> frames, for the check below */
static uint32_t
processor_checksum(int recompiler, int sse, uint32_t frames)
{
    if (!processor_start(sse ? "pentium3_katmai" : "celeron_mendocino", sse ? 500 : 400, recompiler, sse))
        return 0;
    for (int ms = 0; (guest_result(0) < frames) && (ms < 60000); ms++)
        cpu_exec(cpu_s->rspeed / 100000);
    return guest_result(1) + guest_result(0);
}

int
hostspeed_main(int argc, char *argv[])
{
    hostspeed_t r = { 0 };
    FILE       *f;
    double      t0;
    int         check;

    if ((argc < 3) || (strcmp(argv[1], "--host-speed") && strcmp(argv[1], "--host-speed-check")))
        return -1;
    check = !strcmp(argv[1], "--host-speed-check");

#ifdef _WIN32
    /* No crash dialog, and no efficiency cores for a process without a window */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    PROCESS_POWER_THROTTLING_STATE power = { .Version     = PROCESS_POWER_THROTTLING_CURRENT_VERSION,
                                             .ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED,
                                             .StateMask   = 0 };
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &power, sizeof(power));
#endif

    t0 = now_s();
    cpu_cur_reserve();
    bql_lock();
    mem_init();
#ifdef USE_DYNAREC
#    if defined(__APPLE__) && defined(__aarch64__)
    if (__builtin_available(macOS 11.0, *))
        pthread_jit_write_protect_np(0);
#    endif
    codegen_init();
#    if defined(__APPLE__) && defined(__aarch64__)
    if (__builtin_available(macOS 11.0, *))
        pthread_jit_write_protect_np(1);
#    endif
#endif

    f = plat_fopen(argv[2], "w");
    if (f == NULL)
        return 2;

    if (check) {
        /* The recompiler and the interpreter make the same frames */
        const uint32_t a = processor_checksum(1, 0, 12);
        const uint32_t b = processor_checksum(0, 0, 12);
        const uint32_t c = processor_checksum(1, 1, 12);
        const uint32_t d = processor_checksum(0, 1, 12);

        fprintf(f, "x87 %08x %08x\nsse %08x %08x\n%s\n", a, b, c, d, ((a == b) && (c == d)) ? "same" : "DIFFERENT");
        fclose(f);
        return (a == b) && (c == d) ? 0 : 1;
    }

#ifdef USE_DYNAREC
    r.cpu_mhz = processor_time("celeron_mendocino", 400, 1, 0, 8);
    r.sse_mhz = processor_time("pentium3_katmai", 500, 1, 1, 5);
#endif
    r.interp_mhz = processor_time("celeron_mendocino", 400, 0, 0, 3);

    /* The processor's part is written before Vulkan is touched: a driver
       that crashes costs only the GPU's. */
    fprintf(f, "version=%d\ncpu_mhz=%.1f\nsse_mhz=%.1f\ninterp_mhz=%.1f\n", HOSTSPEED_VERSION, r.cpu_mhz, r.sse_mhz,
            r.interp_mhz);
    fflush(f);
    fprintf(f, "cpu_s=%.2f\n", now_s() - t0);
    r.gpu_score = hostspeed_gpu_test();
    fprintf(f, "gpu_score=%.1f\ntotal_s=%.2f\n", r.gpu_score, now_s() - t0);
    fclose(f);
    return 0;
}
