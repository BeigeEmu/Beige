/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The host speed test and the speed light's estimate: how fast this
 *          host runs the recompiler, and whether a machine is likely to keep
 *          100% on it (Settings' green, orange or red light).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef BEIGE_HOSTSPEED_H
#define BEIGE_HOSTSPEED_H

#ifdef __cplusplus
extern "C" {
#endif

/* Changes when the test or its guest code does: older results are then
   measured again, and the REF values below must be too. */
#define HOSTSPEED_VERSION 1

/* What the test measures. The MHz are emulated cycles per microsecond of
   host time in the test's guest code; 0 where a part did not run. */
typedef struct hostspeed_t {
    double cpu_mhz;    /* Celeron (no SSE), recompiler */
    double sse_mhz;    /* Pentium III, its transforms in SSE, recompiler */
    double interp_mhz; /* Celeron, interpreter */
    double gpu_score;  /* Vulkan batches per second, 0: no Vulkan */
} hostspeed_t;

/* The reference host, an i7-12700K with an RTX 2080 SUPER: what the test
   gives on it, and the emulated MHz it keeps at 100% in real programs under
   full load (Reports\Fastest system at 100 percent on this PC 2026-12-19.md):
   ordinary code, and 3DMark 99's CPU test on a Pentium III. */
#define HOSTSPEED_REF_CPU    1570.0
#define HOSTSPEED_REF_SSE    1620.0
#define HOSTSPEED_REF_GPU    5850.0
#define HOSTSPEED_FULL_MHZ   650.0
#define HOSTSPEED_FULL_SSE   400.0

/* The light: the margin is what the host can do over what is asked */
#define HOSTSPEED_GREEN  1.15
#define HOSTSPEED_ORANGE 0.80

enum {
    HOSTSPEED_LIGHT_UNKNOWN = 0,
    HOSTSPEED_LIGHT_RED,
    HOSTSPEED_LIGHT_ORANGE,
    HOSTSPEED_LIGHT_GREEN
};

enum {
    HOSTSPEED_LIMIT_CPU = 0,
    HOSTSPEED_LIMIT_SSE,  /* the CPU, in code that uses SSE */
    HOSTSPEED_LIMIT_VIDEO
};

#define HOSTSPEED_VIDEO_MAX 6

typedef struct hostspeed_video_t {
    const char *name;   /* the device's internal name */
    int         has_3d; /* it has the Vulkan option, so it draws 3D */
    int         gpu;    /* drawn on 0: one host core, 1: the GPU (Vulkan), 2: several host cores */
    int         type;   /* the add-on Voodoo's board: 0 Voodoo Graphics, else 2 */
} hostspeed_video_t;

typedef struct hostspeed_query_t {
    int               cpu_type; /* cpu.h */
    double            mhz;
    int               recompiler;
    int               processors;
    int               in_turns; /* they share one host thread */
    int               host_threads;
    int               videos;
    hostspeed_video_t video[HOSTSPEED_VIDEO_MAX];
} hostspeed_query_t;

typedef struct hostspeed_estimate_t {
    int    light;
    int    limit;           /* what the margin comes from */
    int    limit_video;     /* that card's index in the query */
    double margin;
    double cpu_margin;
    double video_margin;    /* 0: no measured 3D card */
    int    video_unmeasured; /* a 3D card with no figures is fitted */
    int    gpu_would_help;  /* the limiting card is better with Vulkan on */
    int    gpu_missing;     /* Vulkan is on, and the host has none */
} hostspeed_estimate_t;

extern void hostspeed_estimate(const hostspeed_t *host, const hostspeed_query_t *q, hostspeed_estimate_t *e);

/* "--host-speed <file>": run the test and write its results there. Called
   first in main(): -1 when the command line asks for something else, else
   the exit code. The test takes over the emulator's state, so it only runs
   in a process of its own. */
extern int hostspeed_main(int argc, char *argv[]);

extern double hostspeed_gpu_test(void);

#ifdef __cplusplus
}
#endif

#endif /*BEIGE_HOSTSPEED_H*/
