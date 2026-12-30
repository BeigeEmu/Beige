/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM PC
 *          systems and compatibles.
 *
 *          This file is part of the Beige distribution.
 *
 *          A sampling profiler for the emulation thread, for development:
 *          with BEIGE_PROFILE=<file> set, a thread samples the emulation
 *          thread's instruction pointer every millisecond and writes
 *          "<address> <count>" lines to <file> at exit, for
 *          tools/profile-report.py to map to function names. Debuggers can
 *          not always attach to a running Beige (gdb: error 87), hence this.
 *          Windows only; elsewhere it does nothing.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu_profile.h"

#ifdef USE_DYNAREC
/* Beige: samples in generated code, by guest block (codegen_block.c) */
extern int  codegen_profile_sample(uint64_t rip);
extern void codegen_profile_write(FILE *f);
extern void codegen_profile_reset(void);
#endif

#ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#    include <mmsystem.h>

#    define PROF_SLOTS (1u << 20)

typedef struct prof_slot_t {
    uint64_t addr;
    uint32_t count;
} prof_slot_t;

static prof_slot_t  *prof_table;
static HANDLE        prof_target;
static HANDLE        prof_thread;
static volatile LONG prof_stop;
static char         *prof_file;
static uint64_t      prof_samples;
static uint64_t      prof_lost;
static volatile LONG prof_reset_req; /* cpu_profile_reset(): the sampler empties the table */

static void
prof_add(uint64_t addr)
{
    uint32_t h = (uint32_t) ((addr * 0x9e3779b97f4a7c15ULL) >> 44) & (PROF_SLOTS - 1);

    for (uint32_t n = 0; n < 64; n++) {
        prof_slot_t *s = &prof_table[(h + n) & (PROF_SLOTS - 1)];

        if (s->addr == addr) {
            s->count++;
            return;
        }
        if (!s->addr) {
            s->addr  = addr;
            s->count = 1;
            return;
        }
    }
    prof_lost++;
}

static DWORD WINAPI
prof_main(LPVOID arg)
{
    CONTEXT ctx;

    (void) arg;
    timeBeginPeriod(1);
    while (!prof_stop) {
        Sleep(1);
        if (InterlockedExchange(&prof_reset_req, 0)) {
            memset(prof_table, 0, PROF_SLOTS * sizeof(prof_slot_t));
            prof_samples = 0;
            prof_lost    = 0;
#    ifdef USE_DYNAREC
            codegen_profile_reset();
#    endif
        }
        if (SuspendThread(prof_target) == (DWORD) -1)
            break;
        memset(&ctx, 0, sizeof(ctx));
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(prof_target, &ctx)) {
#    if defined(_M_X64) || defined(__x86_64__)
            prof_add(ctx.Rip);
#        ifdef USE_DYNAREC
            codegen_profile_sample(ctx.Rip);
#        endif
#    elif defined(_M_ARM64) || defined(__aarch64__)
            prof_add(ctx.Pc);
#    endif
            prof_samples++;
        }
        ResumeThread(prof_target);
    }
    timeEndPeriod(1);
    return 0;
}

static void prof_write_file(void);

static void
prof_write(void)
{
    if (prof_thread == NULL)
        return;
    InterlockedExchange(&prof_stop, 1);
    WaitForSingleObject(prof_thread, 1000);
    prof_thread = NULL;
    prof_write_file();
}

/* The samples so far, on the emulation thread with the machine running
   (debug_cmd "profile write"): the blocks are still there to be shown, which
   they are not once the machine has closed */
void
cpu_profile_write_now(void)
{
    if (prof_thread != NULL)
        prof_write_file();
}

static void
prof_write_file(void)
{
    FILE *f;

    f = fopen(prof_file, "w");
    if (f == NULL)
        return;
    fprintf(f, "# samples %llu lost %llu\n", (unsigned long long) prof_samples,
            (unsigned long long) prof_lost);
    fprintf(f, "# base %016llx\n", (unsigned long long) (uintptr_t) GetModuleHandleA(NULL));
    for (uint32_t i = 0; i < PROF_SLOTS; i++) {
        if (prof_table[i].addr)
            fprintf(f, "%016llx %u\n", (unsigned long long) prof_table[i].addr, prof_table[i].count);
    }
#    ifdef USE_DYNAREC
    codegen_profile_write(f);
#    endif
    fclose(f);
}

/* Forget the samples so far (debug_cmd "profile reset"): a profile of what
   follows only, e.g. a benchmark after the guest's boot. */
void
cpu_profile_reset(void)
{
    InterlockedExchange(&prof_reset_req, 1);
}

static void
cpu_profile_start_this(void)
{
    const char *file = getenv("BEIGE_PROFILE");

    if ((file == NULL) || !*file || (prof_thread != NULL))
        return;
    prof_table = calloc(PROF_SLOTS, sizeof(prof_slot_t));
    prof_file  = strdup(file);
    if ((prof_table == NULL) || (prof_file == NULL))
        return;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &prof_target,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0))
        return;
    prof_thread = CreateThread(NULL, 0, prof_main, NULL, 0, NULL);
    if (prof_thread != NULL)
        atexit(prof_write);
}

/* The emulation thread, unless BEIGE_PROFILE_AP=1 asks for the first AP's
   thread instead (BEIGE_SMP_THREADS, cpu_profile_start_ap()) */
void
cpu_profile_start(void)
{
    if (!getenv("BEIGE_PROFILE_AP"))
        cpu_profile_start_this();
}

void
cpu_profile_start_ap(void)
{
    if (getenv("BEIGE_PROFILE_AP"))
        cpu_profile_start_this();
}

void
cpu_profile_stop(void)
{
    prof_write();
}
#else
void
cpu_profile_start(void)
{
}

void
cpu_profile_start_ap(void)
{
}

void
cpu_profile_stop(void)
{
}

void
cpu_profile_reset(void)
{
}

void
cpu_profile_write_now(void)
{
}
#endif
