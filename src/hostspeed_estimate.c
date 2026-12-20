/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The speed light's estimate (hostspeed.h): the host's measured
 *          speed against what a processor and a video card ask for.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/hostspeed.h>

/* Emulated speed on the reference host as a share of real time, mostly in
   3DMark 99, with the card's 3D drawn on the CPU and on the GPU
   (Reports\Vulkan ports\_Speed tests 2026-12-05.md; the GeForce 256 in
   3DMark 2000, Reports\GeForce 256 (NV10) games and speed profile
   2026-11-22.md). One card was timed for each chip; the others with the
   same chip or a close one share its figures. The first match counts.
   The RIVAs, the G100, the Rage 128 and the i81x: Reports\3D card timings
   for the speed light 2026-12-20.md. The Rage 128 and the i81x were timed
   in Windows 2000, which reads lower than the Windows 98 of the others.
   The Matrox G200 has no entry: its 3D goes through the WARP engine, which
   is not emulated, so its scenes stay black and a timing says nothing. */
static const struct {
    const char *prefix;
    int         type; /* -1: any */
    float       off;
    float       on;
} videos[] = {
    { "savage4",          -1, 0.52f, 1.57f },
    { "savage3d",         -1, 0.47f, 1.30f },
    { "stb_nitro3200",    -1, 0.47f, 1.30f },
    { "glyder_max2",      -1, 0.34f, 0.95f },
    { "intel_i740",       -1, 0.75f, 1.67f },
    { "n9_revolution4",   -1, 0.53f, 1.05f },
    { "nv10_",            -1, 0.12f, 0.83f },
    { "nv1",              -1, 0.31f, 0.31f },
    { "nv3",              -1, 1.14f, 1.11f },
    { "nv4_",             -1, 1.21f, 3.24f },
    { "nv5_",             -1, 1.21f, 3.18f },
    { "ati_rage128",      -1, 2.43f, 2.18f },
    { "i81",              -1, 0.84f, 1.34f },
    { "productiva_g100",  -1, 2.35f, 2.48f },
    { "stg2000",          -1, 0.31f, 0.31f },
    { "cl_gd546",         -1, 0.60f, 0.61f },
    { "pm_at3d",          -1, 1.50f, 1.49f },
    { "mystique",         -1, 1.92f, 2.03f },
    { "mach64_ragepro",   -1, 1.98f, 1.90f },
    { "mach64_ragexl",    -1, 1.98f, 1.90f },
    { "mach64_ragelt",    -1, 1.98f, 1.90f },
    { "sis6326",          -1, 2.15f, 2.08f },
    { "voodoo_rush",      -1, 2.18f, 2.17f },
    { "voodoo_banshee",   -1, 2.50f, 2.79f },
    { "voodoo3",          -1, 2.66f, 3.01f },
    { "velocity",         -1, 2.66f, 3.01f },
    { "voodoo",            0, 2.70f, 3.20f },
    { "voodoo",            2, 2.93f, 3.30f },
    { "virge",            -1, 2.87f, 3.25f },
    { "powervr_pcx",      -1, 3.10f, 2.99f },
};

static int
video_find(const hostspeed_video_t *v)
{
    for (size_t i = 0; i < sizeof(videos) / sizeof(videos[0]); i++) {
        if (!strncmp(v->name, videos[i].prefix, strlen(videos[i].prefix)) &&
            ((videos[i].type < 0) || (videos[i].type == v->type)))
            return (int) i;
    }
    return -1;
}

/* The Savage4 on several host cores: the same work took 86.6 s on one core,
   34.1 s on several and 17.5 s on the GPU (Reports\Savage4 render modes
   2026-12-07.md), placed between its two figures above. */
#define SAVAGE4_CORES 1.06

/* Drawing on the CPU goes with the host's CPU. With the GPU lane half the
   time is still the CPU's: taken as even shares. */
static double
video_margin(const hostspeed_t *host, int i, int gpu)
{
    const double cpu = host->cpu_mhz / HOSTSPEED_REF_CPU;
    const double gfx = host->gpu_score / HOSTSPEED_REF_GPU;

    if ((gpu == 2) && !strcmp(videos[i].prefix, "savage4"))
        return SAVAGE4_CORES * cpu;
    if ((gpu != 1) || (gfx <= 0.0))
        return videos[i].off * cpu;
    return videos[i].on / (0.5 / cpu + 0.5 / gfx);
}

void
hostspeed_estimate(const hostspeed_t *host, const hostspeed_query_t *q, hostspeed_estimate_t *e)
{
    const double real = HOSTSPEED_FULL_MHZ / HOSTSPEED_REF_CPU; /* real programs against the test's code */
    double       load = q->mhz;
    double       sse  = 0.0;

    memset(e, 0, sizeof(*e));

    /* The processors before the 386 have cores of their own, not timed. */
    if ((host->cpu_mhz <= 0.0) || (q->mhz <= 0.0) || (q->cpu_type < CPU_386SX) ||
        (!q->recompiler && (host->interp_mhz <= 0.0)))
        return;

    /* One host thread for each processor, and two for the rest; or one
       thread for all of them. */
    if ((q->processors > 1) && (q->in_turns || (q->host_threads < (q->processors + 2))))
        load *= q->processors;

    e->cpu_margin = (q->recompiler ? host->cpu_mhz : host->interp_mhz) * real / load;
    e->margin     = e->cpu_margin;
    e->limit      = HOSTSPEED_LIMIT_CPU;

    for (int n = 0; n < q->videos; n++) {
        const hostspeed_video_t *v = &q->video[n];
        const int                i = video_find(v);
        double                   m;

        if (!v->has_3d || (i < 0)) {
            e->video_unmeasured |= v->has_3d;
            continue;
        }
        e->gpu_missing |= (v->gpu == 1) && (host->gpu_score <= 0.0);
        m = video_margin(host, i, v->gpu);
        if ((e->video_margin == 0.0) || (m < e->video_margin))
            e->video_margin = m;
        if (m < e->margin) {
            e->margin         = m;
            e->limit          = HOSTSPEED_LIMIT_VIDEO;
            e->limit_video    = n;
            e->gpu_would_help = (v->gpu != 1) && (host->gpu_score > 0.0) && (video_margin(host, i, 1) > (m * 1.15));
        }
    }

    e->light = (e->margin >= HOSTSPEED_GREEN) ? HOSTSPEED_LIGHT_GREEN
             : (e->margin >= HOSTSPEED_ORANGE) ? HOSTSPEED_LIGHT_ORANGE : HOSTSPEED_LIGHT_RED;

    /* Code that uses SSE is slower: no green where it would not keep 100%.
       It is only part of what such a processor runs, so no red for it. */
    if (q->recompiler && ((q->cpu_type == CPU_PENTIUM3) || (q->cpu_type == CPU_PENTIUM4)))
        sse = host->sse_mhz * (HOSTSPEED_FULL_SSE / HOSTSPEED_REF_SSE) / load;
    if ((sse > 0.0) && (sse < 1.0) && (e->light == HOSTSPEED_LIGHT_GREEN)) {
        e->light  = HOSTSPEED_LIGHT_ORANGE;
        e->limit  = HOSTSPEED_LIMIT_SSE;
        e->margin = sse;
    }
}
