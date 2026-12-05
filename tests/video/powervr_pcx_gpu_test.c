/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the PowerVR PCX2's GPU lane (vid_powervr_pcx_gpu.c)
 *          against the CPU renderer: captured frames are drawn by
 *          pcxr_render_tiles() serially and by the lane, and no pixel may
 *          differ. Skipped without a Vulkan device or without captures.
 *
 *          Captures come from a running card: the PowerVR's "Draw 3D on
 *          the host GPU (Vulkan)" option on and PCX_GPU_CAPTURE=<dir> in
 *          the environment (PCX_GPU_CAPTURE_EVERY, PCX_GPU_CAPTURE_N pick
 *          the frames: every 100th, 8). The test reads every
 *          pcxgpu_*.bin in the directory given as its argument or in
 *          PCX_GPU_REPLAY_DIR. A capture, little endian:
 *
 *            0   "PCXGPU01"
 *            8   u32 isp_words, tex_words, object_offset, fog_shift,
 *                    fog_colour, camera, xclip, bilinear, fastfog, 0
 *            48  u32 fog_table[128]
 *            560 u32 isp[isp_words], then u32 tex[tex_words]
 *
 *          (the pcxr_frame_t of the frame, the ISP parameter store in TLB
 *          order and texture memory as the frame saw it).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <dirent.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vid_powervr_pcx_render.h"
#include "vid_powervr_pcx_gpu.h"

/* the lane's lines, shown with PCX_TEST_LOG=1 */
void
pclog(const char *fmt, ...)
{
    va_list ap;

    if (!getenv("PCX_TEST_LOG"))
        return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* vid_powervr_pcx_vk.c's fatal errors */
void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

/* vid_powervr_pcx_vk.c's telemetry file (PCX_VK_TELEMETRY, never set here) */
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

static uint8_t *
read_file(const char *fn, size_t *len)
{
    FILE    *f = fopen(fn, "rb");
    uint8_t *d;
    long     n;

    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = (uint8_t *) malloc(n ? (size_t) n : 1);
    if (d && (fread(d, 1, (size_t) n, f) != (size_t) n)) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *len = (size_t) n;
    return d;
}

/* 1 the same, 0 different, -1 not a frame for the GPU (skipped) */
static int
replay(pcx_gpu_t *g, const char *fn, uint32_t *cpu, uint32_t *gpu)
{
    size_t         len;
    uint8_t       *d = read_file(fn, &len);
    const uint32_t *w;
    pcxr_frame_t   f;
    pcxr_result_t  res;
    pcxr_job_t    *job;
    uint32_t       dirty[PCX_GPU_PAGES / 32];
    uint32_t       bad = 0, written = 0;
    int            ret = 1;

    if (!d || (len < 560) || memcmp(d, "PCXGPU01", 8)) {
        fprintf(stderr, "%s: not a capture\n", fn);
        free(d);
        return 0;
    }
    w = (const uint32_t *) d;
    if ((w[3] * 4 != PCX_GPU_TEX_BYTES) || (len != 560 + (size_t) w[2] * 4 + (size_t) w[3] * 4)) {
        fprintf(stderr, "%s: bad sizes\n", fn);
        free(d);
        return 0;
    }
    memset(&f, 0, sizeof(f));
    f.isp_words     = w[2];
    f.tex_words     = w[3];
    f.object_offset = w[4];
    f.fog_shift     = w[5];
    f.fog_colour    = w[6];
    f.camera        = w[7];
    f.xclip         = w[8];
    f.bilinear      = w[9];
    f.fastfog       = w[10];
    f.fog_table     = w + 12;
    f.isp           = w + 140;
    f.tex           = w + 140 + w[2];

    job = pcxr_job_create();
    memset(cpu, 0, PCXR_MAX_W * PCXR_MAX_H * 4);
    memset(gpu, 0, PCXR_MAX_W * PCXR_MAX_H * 4);
    if (pcxr_prepare(job, &f, &res) <= 0) {
        printf("%s: no tiles (error %d), skipped\n", fn, res.error);
        ret = -1;
        goto out;
    }
    pcxr_render_tiles(job, cpu, 0, 1);

    memset(dirty, 0xff, sizeof(dirty));
    pcx_gpu_snapshot(g, (const uint8_t *) f.tex, dirty);
    if (!pcx_gpu_draw(g, job, &f, gpu)) {
        printf("%s: left to the CPU (PCX_TEST_LOG=1 says why), skipped\n", fn);
        ret = -1;
        goto out;
    }
    for (uint32_t i = 0; i < PCXR_MAX_W * PCXR_MAX_H; i++) {
        written += (cpu[i] & PCXR_WRITTEN) != 0;
        if (cpu[i] == gpu[i])
            continue;
        if (bad++ < 8)
            fprintf(stderr, "%s: (%u,%u) GPU %08X CPU %08X\n", fn, i % PCXR_MAX_W, i / PCXR_MAX_W, gpu[i], cpu[i]);
    }
    printf("%s: %u tiles, %u pixels written, %u differ\n", fn, res.tiles, written, bad);
    ret = !bad;
out:
    pcxr_job_destroy(job);
    free(d);
    return ret;
}

int
main(int argc, char **argv)
{
    const char    *dir = (argc > 1) ? argv[1] : getenv("PCX_GPU_REPLAY_DIR");
    DIR           *dp;
    struct dirent *de;
    pcx_gpu_t     *g;
    uint32_t      *cpu, *gpu;
    int            frames = 0, failures = 0, skipped = 0;

    if (!dir || !*dir) {
        printf("PowerVR GPU: no captures (PCX_GPU_REPLAY_DIR), skipped\n");
        return 0;
    }
    if (!(dp = opendir(dir))) {
        printf("PowerVR GPU: cannot open %s, skipped\n", dir);
        return 0;
    }
    if (!(g = pcx_gpu_open())) {
        printf("PowerVR GPU: no Vulkan device, skipped\n");
        closedir(dp);
        return 0;
    }
    cpu = (uint32_t *) malloc(PCXR_MAX_W * PCXR_MAX_H * 4);
    gpu = (uint32_t *) malloc(PCXR_MAX_W * PCXR_MAX_H * 4);
    while ((de = readdir(dp))) {
        char fn[1024];
        int  r;

        if (strncmp(de->d_name, "pcxgpu_", 7) || !strstr(de->d_name, ".bin"))
            continue;
        snprintf(fn, sizeof(fn), "%s/%s", dir, de->d_name);
        r = replay(g, fn, cpu, gpu);
        if (r < 0)
            skipped++;
        else {
            frames++;
            failures += !r;
        }
    }
    closedir(dp);
    pcx_gpu_close(g);
    free(cpu);
    free(gpu);
    printf("PowerVR GPU: %d frames compared, %d differ, %d skipped\n", frames, failures, skipped);
    return failures ? 1 : 0;
}
