/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Host GPU lanes closed while a thread of the graphics driver has
 *          not run yet (vk_instance_keep.h). NVIDIA's Windows driver starts
 *          its threads with the device; the first one is held back here for
 *          HOLD_MS, as a busy host can do, and the lane is opened and closed
 *          meanwhile. With the last instance the driver waits for that
 *          thread by two flags it never cleared, so what the memory held
 *          before can make it free the thread's data at once; the thread
 *          then crashes when it runs at last. The first round leaves such
 *          memory behind, so the thread is held in the two rounds after it.
 *
 *          Each lane runs in a process of its own: one instance left open
 *          protects the whole process. Skipped (77) without Vulkan or
 *          without that driver.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/path.h>
#include <beige/plat.h>
#include <beige/nv/nv_gpu_vk.h>
#include <beige/vid_alliance_vk.h>
#include <beige/vid_ati_mach64_vk.h>
#include <beige/vid_cl_gd546x_vk.h>
#include <beige/vid_intel_i740_vk.h>
#include <beige/vid_intel_i81x_vk.h>
#include <beige/vid_mga_gpu_vk.h>
#include <beige/vid_n9_i128_vk.h>
#include <beige/vid_permedia2_vk.h>
#include <beige/vid_powervr_pcx_vk.h>
#include <beige/vid_s3_savage_vk.h>
#include <beige/vid_s3_virge_vk.h>
#include <beige/vid_sis6306_vk.h>
#include <beige/vid_voodoo_vk.h>
#include <windows.h>

#define HOLD_MS 700
#define ROUNDS  10

/* what the lanes need from the emulator */
char usr_path[1024];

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
    exit(1);
}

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

/* layout(local_size_x = 64) in; layout(binding = 0) buffer B { uint d[]; } b;
   void main() { b.d[gl_GlobalInvocationID.x] = gl_GlobalInvocationID.x * 3u; } */
static const uint32_t spv[] = {
    0x07230203, 0x00010000, 0x000d000b, 0x0000001d, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0006000f, 0x00000005, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000f, 0x00060010, 0x00000004,
    0x00000011, 0x00000040, 0x00000001, 0x00000001, 0x00040047, 0x00000007, 0x00000006, 0x00000004,
    0x00030047, 0x00000008, 0x00000003, 0x00050048, 0x00000008, 0x00000000, 0x00000023, 0x00000000,
    0x00040047, 0x0000000a, 0x00000021, 0x00000000, 0x00040047, 0x0000000a, 0x00000022, 0x00000000,
    0x00040047, 0x0000000f, 0x0000000b, 0x0000001c, 0x00040047, 0x0000001c, 0x0000000b, 0x00000019,
    0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00040015, 0x00000006, 0x00000020,
    0x00000000, 0x0003001d, 0x00000007, 0x00000006, 0x0003001e, 0x00000008, 0x00000007, 0x00040020,
    0x00000009, 0x00000002, 0x00000008, 0x0004003b, 0x00000009, 0x0000000a, 0x00000002, 0x00040015,
    0x0000000b, 0x00000020, 0x00000001, 0x0004002b, 0x0000000b, 0x0000000c, 0x00000000, 0x00040017,
    0x0000000d, 0x00000006, 0x00000003, 0x00040020, 0x0000000e, 0x00000001, 0x0000000d, 0x0004003b,
    0x0000000e, 0x0000000f, 0x00000001, 0x0004002b, 0x00000006, 0x00000010, 0x00000000, 0x00040020,
    0x00000011, 0x00000001, 0x00000006, 0x0004002b, 0x00000006, 0x00000016, 0x00000003, 0x00040020,
    0x00000018, 0x00000002, 0x00000006, 0x0004002b, 0x00000006, 0x0000001a, 0x00000040, 0x0004002b,
    0x00000006, 0x0000001b, 0x00000001, 0x0006002c, 0x0000000d, 0x0000001c, 0x0000001a, 0x0000001b,
    0x0000001b, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005,
    0x00050041, 0x00000011, 0x00000012, 0x0000000f, 0x00000010, 0x0004003d, 0x00000006, 0x00000013,
    0x00000012, 0x00050084, 0x00000006, 0x00000017, 0x00000013, 0x00000016, 0x00060041, 0x00000018,
    0x00000019, 0x0000000a, 0x0000000c, 0x00000013, 0x0003003e, 0x00000019, 0x00000017, 0x000100fd,
    0x00010038,
};

/* ---- the driver's CreateThread import ---- */
static volatile LONG started; /* threads since the round began */
static int           hold;    /* this round's first one is held */
static int           holds;

static DWORD WINAPI
let_go(LPVOID held)
{
    Sleep(HOLD_MS);
    ResumeThread((HANDLE) held);
    CloseHandle((HANDLE) held);
    return 0;
}

static HANDLE WINAPI
driver_create_thread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE func, LPVOID arg, DWORD flags,
                     LPDWORD id)
{
    HANDLE h, held;

    if ((InterlockedIncrement(&started) != 1) || !hold)
        return CreateThread(sa, stack, func, arg, flags, id);
    h = CreateThread(sa, stack, func, arg, flags | CREATE_SUSPENDED, id);
    if (h && DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &held, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        holds++;
        CloseHandle(CreateThread(NULL, 0, let_go, held, 0, NULL));
    } else if (h)
        ResumeThread(h);
    return h;
}

/* Put driver_create_thread in the driver's import table (the module stays
   loaded once an instance was made) */
static int
hook_driver(void)
{
    IMAGE_NT_HEADERS        *nt;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    void                    *real = (void *) GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateThread");
    uint8_t                 *base = (uint8_t *) GetModuleHandleA("nvoglv64.dll");
    int                      n    = 0;

    if (!base)
        return 0;
    nt  = (IMAGE_NT_HEADERS *) (base + ((IMAGE_DOS_HEADER *) base)->e_lfanew);
    imp = (IMAGE_IMPORT_DESCRIPTOR *) (base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; imp->Name; imp++)
        for (void **t = (void **) (base + imp->FirstThunk); *t; t++)
            if (*t == real) {
                DWORD old;

                VirtualProtect(t, sizeof(*t), PAGE_READWRITE, &old);
                *t = (void *) driver_create_thread;
                VirtualProtect(t, sizeof(*t), old, &old);
                n++;
            }
    return n;
}

/* ---- the lanes ---- */
#define LANE(name, prefix)                                     \
    static int run_##name(void)                                \
    {                                                          \
        static prefix##_t vk;                                  \
        prefix##_desc_t   d;                                   \
                                                               \
        memset(&d, 0, sizeof(d));                              \
        d.tag       = #name;                                   \
        d.app_name  = "Beige late thread test";                \
        d.vram_size = 1 << 20;                                 \
        d.tex_arena = 1 << 20;                                 \
        for (size_t i = 0; i < sizeof(d.rec_size) / sizeof(d.rec_size[0]); i++) \
            d.rec_size[i] = 4096;                              \
        d.spv      = spv;                                      \
        d.spv_size = sizeof(spv);                              \
        for (int i = 0; i < ROUNDS; i++) {                     \
            started = 0;                                       \
            hold    = (i == 1) || (i == 2);                    \
            if (!prefix##_open(&vk, &d))                       \
                return 0;                                      \
            prefix##_close(&vk);                               \
            if (!i && !hook_driver())                          \
                return 0;                                      \
        }                                                      \
        return 1;                                              \
    }

LANE(nv, nv_gpu_vk)
LANE(at3d, at3d_vk)
LANE(mach64, mach64_vk)
LANE(laguna, laguna_vk)
LANE(i740, i740_vk)
LANE(i81x, i81x_vk)
LANE(mga, mga_vk)
LANE(n9, n9_vk)
LANE(permedia2, p2_vk)
LANE(powervr, pcx_vk)
LANE(savage, savage_vk)
LANE(virge, virge_vk)
LANE(sis6326, sis6326_vk)
LANE(voodoo, voodoo_vk)

static const struct {
    const char *name;
    int (*run)(void);
} lanes[] = {
    { "nv", run_nv },         { "at3d", run_at3d },   { "mach64", run_mach64 },       { "laguna", run_laguna },
    { "i740", run_i740 },     { "i81x", run_i81x },   { "mga", run_mga },             { "n9", run_n9 },
    { "permedia2", run_permedia2 }, { "powervr", run_powervr }, { "savage", run_savage }, { "virge", run_virge },
    { "sis6326", run_sis6326 }, { "voodoo", run_voodoo }
};

static int
lane_process(const char *name)
{
    for (size_t i = 0; i < sizeof(lanes) / sizeof(lanes[0]); i++)
        if (!strcmp(lanes[i].name, name)) {
            if (!lanes[i].run() || !holds)
                return 77;
            Sleep(HOLD_MS + 500); /* the held thread runs at last */
            return 0;
        }
    return 2;
}

int
main(int argc, char **argv)
{
    int failures = 0;

    if (argc > 1)
        return lane_process(argv[1]);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); /* the children's too */
    for (size_t i = 0; i < sizeof(lanes) / sizeof(lanes[0]); i++) {
        STARTUPINFOA        si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        char                exe[MAX_PATH], cmd[MAX_PATH + 32];
        DWORD               code = 1;

        GetModuleFileNameA(NULL, exe, sizeof(exe));
        snprintf(cmd, sizeof(cmd), "\"%s\" %s", exe, lanes[i].name);
        if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
            return 2;
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (code == 77) {
            printf("no Vulkan device or not NVIDIA's driver: skipped\n");
            return 77;
        }
        printf("%s: %s (%08lx)\n", lanes[i].name, code ? "CRASHED or failed" : "ok", code);
        failures += code != 0;
    }
    printf("%d of %d lanes failed\n", failures, (int) (sizeof(lanes) / sizeof(lanes[0])));
    return failures != 0;
}
