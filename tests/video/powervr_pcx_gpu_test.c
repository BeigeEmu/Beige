/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the PowerVR PCX1/PCX2 renderer and its GPU lane
 *          (vid_powervr_pcx_gpu.c). A built-in scene is encoded in the
 *          PCX2's float planes (tile list in the ISP store) and in the
 *          PCX1's fixed planes (tile list in physical memory): both must
 *          decode to the same planes and draw the same pixels, but for the
 *          masking plane, which only the PCX2 has. Then captured frames
 *          are drawn by pcxr_render_tiles() serially and by the lane, and
 *          no pixel may differ; the built-in frames too. The GPU parts are
 *          skipped without a Vulkan device, the replay without captures.
 *
 *          Captures come from a running card: the PowerVR's "Draw 3D on
 *          the host GPU (Vulkan)" option on and PCX_GPU_CAPTURE=<dir> in
 *          the environment (PCX_GPU_CAPTURE_EVERY, PCX_GPU_CAPTURE_N pick
 *          the frames: every 100th, 8). The test reads every
 *          pcxgpu_*.bin in the directory given as its argument or in
 *          PCX_GPU_REPLAY_DIR. A capture, little endian:
 *
 *            0   "PCXGPU02" ("PCXGPU01": flags 0 and no tile list after)
 *            8   u32 isp_words, tex_words, object_offset, fog_shift,
 *                    fog_colour, camera, xclip, bilinear, fastfog, flags
 *            48  u32 fog_table[128]
 *            560 u32 isp[isp_words], then u32 tex[tex_words]
 *            then (02) u32 obj_words, u32 obj[obj_words]
 *
 *          (the pcxr_frame_t of the frame, the ISP parameter store in TLB
 *          order, texture memory as the frame saw it and the tile list
 *          copied from physical memory when OBJECT_OFFSET bit 0 is clear).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <dirent.h>
#include <math.h>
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

static int compare(pcx_gpu_t *g, const char *fn, const pcxr_frame_t *fr, uint32_t *cpu, uint32_t *gpu);

/* 1 the same, 0 different, -1 not a frame for the GPU (skipped) */
static int
replay(pcx_gpu_t *g, const char *fn, uint32_t *cpu, uint32_t *gpu)
{
    size_t         len;
    uint8_t       *d = read_file(fn, &len);
    const uint32_t *w;
    pcxr_frame_t   f;
    int            ret, v2;
    size_t         base;

    if (!d || (len < 560) || (memcmp(d, "PCXGPU01", 8) && memcmp(d, "PCXGPU02", 8))) {
        fprintf(stderr, "%s: not a capture\n", fn);
        free(d);
        return 0;
    }
    v2   = !memcmp(d, "PCXGPU02", 8);
    w    = (const uint32_t *) d;
    base = 560 + (size_t) w[2] * 4 + (size_t) w[3] * 4;
    if ((w[3] * 4 != PCX_GPU_TEX_BYTES) || (len < base + (v2 ? 4 : 0))
        || (len != base + (v2 ? 4 + (size_t) w[base / 4] * 4 : 0))) {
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
    if (v2) {
        f.flags = w[11];
        if (w[base / 4]) {
            f.obj       = w + base / 4 + 1;
            f.obj_words = w[base / 4];
        }
    }
    ret = compare(g, fn, &f, cpu, gpu);
    free(d);
    return ret;
}

/* 1 the same, 0 different, -1 not a frame for the GPU (skipped) */
static int
compare(pcx_gpu_t *g, const char *fn, const pcxr_frame_t *fr, uint32_t *cpu, uint32_t *gpu)
{
    pcxr_frame_t   f = *fr;
    pcxr_result_t  res;
    pcxr_job_t    *job;
    uint32_t       dirty[PCX_GPU_PAGES / 32];
    uint32_t       bad = 0, written = 0;
    int            ret = 1;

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
    return ret;
}

/* ---- the built-in scene ------------------------------------------------ */

#define SC_TEX_WORDS  (PCX_GPU_TEX_BYTES / 4)
#define SC_ISP_WORDS  0x4000
#define SC_OBJ_WORDS  0x400
#define SC_REGION     0x40000000u
#define SC_VERY_LAST  0x80000000u

typedef struct {
    int      instr;
    uint32_t tag;
    int      am, ae, bm, be; /* A = am << ae, B = bm << be, in 2^-39 of the depth scale */
    int32_t  c;
} sc_plane_t;

/* A 20-bit PCX1 value: 15-bit magnitude, sign in bit 15, exponent 19:16 */
static uint32_t
sc_sabre20(int m, int e)
{
    return ((uint32_t) e << 16) | (m < 0 ? 0x8000u : 0) | (uint32_t) (m < 0 ? -m : m);
}

static float
sc_float(int m, int e)
{
    return (float) ldexp((double) m, e - 39);
}

/* The tile's objects, sc_counts[i] planes each; each starts with a
   forw_visib_fp (8), edges are forw_perp (2). */
static const sc_plane_t sc_planes[] = {
    /* a flat background, tag 5 */
    { 8, 5, 0, 0, 0, 0, 0x1000000 },
    /* a sloped plane crossing it at x = 64, tag 9 */
    { 8, 9, 1024, 15, 0, 0, 0x0800000 },
    /* a triangle in front (larger is closer): a visible plane and three
       edges (forw_perp, index 0), positive inside, 2^20 per pixel:
       x < 80, y < 40, x + y > 110; tag 13 */
    { 8, 13, 1, 12, 1, 12, 0x2000000 },
    { 2, 0, -16384, 14, 0, 0, 0x5000000 },
    { 2, 0, 0, 0, -16384, 14, 0x2800000 },
    { 2, 0, 16384, 14, 16384, 14, -0x6e00000 },
    /* the masking plane's tag, crossing the background at y = 40, tag 1 */
    { 8, 1, 0, 0, 0x4000, 9, 0x0ec0000 },
};
static const int sc_counts[] = { 1, 1, 4, 1 };

/* Lay the scene out in one tile at (32, 16), 64 x 48 pixels. Planes go to
   the ISP store at word 0x100; the tile list either into the ISP store at
   word 0x40 (PCX2: OBJECT_OFFSET bit 0 set) or into obj (PCX1). */
static void
sc_build(pcxr_frame_t *f, uint32_t *isp, uint32_t *obj, int fixed)
{
    uint32_t *list = fixed ? obj : isp + 0x40;
    uint32_t  pa = 0x100, n = 0, p = 0;
    int       wpp = fixed ? 3 : 4;

    list[n++] = SC_REGION | (1u << 0) | (47u << 5) | (1u << 15) | (16u << 20);
    for (unsigned o = 0; o < sizeof(sc_counts) / sizeof(sc_counts[0]); o++) {
        list[n++] = ((uint32_t) sc_counts[o] << 19) | pa
                    | ((o + 1 == sizeof(sc_counts) / sizeof(sc_counts[0])) ? SC_VERY_LAST : 0);
        for (int k = 0; k < sc_counts[o]; k++, p++, pa += wpp) {
            const sc_plane_t *s = &sc_planes[p];
            if (fixed) {
                isp[pa]     = sc_sabre20(s->am, s->ae) | ((s->tag & 0x3f000) << 8) | ((uint32_t) s->instr << 26);
                isp[pa + 1] = sc_sabre20(s->bm, s->be) | ((s->tag & 0xfff) << 20);
                isp[pa + 2] = (uint32_t) s->c;
            } else {
                union { float f; uint32_t u; } a, b, c;
                a.f         = sc_float(s->am, s->ae);
                b.f         = sc_float(s->bm, s->be);
                c.f         = (float) ldexp((double) s->c, -31);
                isp[pa]     = a.u;
                isp[pa + 1] = b.u;
                isp[pa + 2] = c.u;
                isp[pa + 3] = (s->tag << 4) | (uint32_t) s->instr;
            }
        }
    }
    f->isp       = isp;
    f->isp_words = SC_ISP_WORDS;
    if (fixed) {
        f->object_offset = 0x123000; /* a physical address: bit 0 clear */
        f->obj           = obj;
        f->obj_words     = SC_OBJ_WORDS;
        f->flags         = PCXR_F_FIXED | PCXR_F_NO_PERP_SCALE | PCXR_F_NO_LINKS | PCXR_F_NO_MASKING;
        f->bilinear      = 2;
    } else {
        f->object_offset = 0x40 * 4 + 1;
        /* IEEEFP 5: float planes and links, no perpendicular rescaling,
           as the PCX1's fixed planes have none */
        f->flags         = PCXR_F_NO_PERP_SCALE;
    }
}

static void
sc_tex(uint32_t *tex)
{
    /* flat-shaded, fog off: red in word 0 bits 7:0, green and blue in
       word 1 bits 31:16 */
    static const uint32_t cols[][3] = { { 1, 0xff, 0x0000 }, { 5, 0x40, 0x8020 }, { 9, 0x10, 0xc0f0 }, { 13, 0xe0, 0x30a0 } };
    for (unsigned i = 0; i < sizeof(cols) / sizeof(cols[0]); i++) {
        tex[cols[i][0] * 2]     = 0x20000000u | cols[i][1]; /* MASK_DISABLE_FOG */
        tex[cols[i][0] * 2 + 1] = cols[i][2] << 16;
    }
}

/* Returns the number of failures. */
static int
scene_test(pcx_gpu_t *g, uint32_t *cpu, uint32_t *gpu)
{
    static uint32_t isp_f[SC_ISP_WORDS], isp_x[SC_ISP_WORDS], obj[SC_OBJ_WORDS];
    static uint32_t fog[128];
    uint32_t       *tex = calloc(SC_TEX_WORDS, 4);
    uint32_t       *rgb_f = calloc(PCXR_MAX_W * PCXR_MAX_H, 4), *rgb_x = calloc(PCXR_MAX_W * PCXR_MAX_H, 4);
    pcxr_frame_t    ff, fx;
    pcxr_result_t   rf, rx;
    int             fails = 0;
    uint32_t        same = 0, masked = 0, written = 0, other = 0;

    sc_tex(tex);
    memset(&ff, 0, sizeof(ff));
    ff.tex       = tex;
    ff.tex_words = SC_TEX_WORDS;
    ff.fog_table = fog;
    fx           = ff;
    sc_build(&ff, isp_f, obj, 0);
    sc_build(&fx, isp_x, obj, 1);

    /* the 20-bit decoder */
    if ((pcxr_sabre20(sc_sabre20(3, 15)) != (3 << 15)) || (pcxr_sabre20(sc_sabre20(-5, 15)) != -(5 << 15))
        || (pcxr_sabre20(0x8000) != 0) || (pcxr_sabre20(0xf7fff) != ((int64_t) 0x7fff << 15))) {
        printf("PowerVR scene: 20-bit decode wrong\n");
        fails++;
    }

    pcxr_render(&ff, rgb_f, &rf);
    pcxr_render(&fx, rgb_x, &rx);
    if (rf.error || rx.error || (rf.tiles != 1) || (rx.tiles != 1)) {
        printf("PowerVR scene: tiles %u/%u, errors %d/%d\n", rf.tiles, rx.tiles, rf.error, rx.error);
        fails++;
    }
    for (uint32_t i = 0; i < PCXR_MAX_W * PCXR_MAX_H; i++) {
        uint32_t a = rgb_f[i], b = rgb_x[i];
        if (b & PCXR_WRITTEN)
            written++;
        if (a == b) {
            same += (a & PCXR_WRITTEN) != 0;
            continue;
        }
        /* where the PCX2 shows the masking plane it writes nothing; the
           PCX1 draws tag 1 as any other surface */
        if (!(a & PCXR_WRITTEN) && (b == (PCXR_WRITTEN | 0xff0000u)))
            masked++;
        else if (other++ < 8) {
            printf("PowerVR scene: (%u,%u) PCX2 %08X PCX1 %08X\n", i % PCXR_MAX_W, i / PCXR_MAX_W, a, b);
            fails++;
        }
    }
    printf("PowerVR scene: %u pixels written, %u the same, %u masking-plane pixels, %u differ\n", written, same, masked,
           other);
    if (other || !masked || (same < 1000) || (written != 64 * 48))
        fails++;
    /* every surface shows somewhere: background, slope, triangle, tag 1 */
    {
        static const uint32_t want[] = { 0x408020, 0x10c0f0, 0xe030a0, 0xff0000 };
        for (unsigned k = 0; k < 4; k++) {
            uint32_t n = 0;
            for (uint32_t i = 0; i < PCXR_MAX_W * PCXR_MAX_H; i++)
                n += rgb_x[i] == (PCXR_WRITTEN | want[k]);
            printf("PowerVR scene: colour %06X on %u pixels\n", want[k], n);
            if (!n)
                fails++;
        }
    }

    if (g) {
        int r = compare(g, "scene PCX2", &ff, cpu, gpu);
        if (r == 0)
            fails++;
        r = compare(g, "scene PCX1", &fx, cpu, gpu);
        if (r == 0)
            fails++;
    }
    free(tex);
    free(rgb_f);
    free(rgb_x);
    return fails;
}

int
main(int argc, char **argv)
{
    const char    *dir = (argc > 1) ? argv[1] : getenv("PCX_GPU_REPLAY_DIR");
    DIR           *dp;
    struct dirent *de;
    pcx_gpu_t     *g;
    uint32_t      *cpu, *gpu;
    int            frames = 0, failures = 0, skipped = 0, scene;

    cpu = (uint32_t *) malloc(PCXR_MAX_W * PCXR_MAX_H * 4);
    gpu = (uint32_t *) malloc(PCXR_MAX_W * PCXR_MAX_H * 4);
    if (!(g = pcx_gpu_open()))
        printf("PowerVR GPU: no Vulkan device, GPU comparisons skipped\n");
    scene = scene_test(g, cpu, gpu);
    printf("PowerVR scene: %s\n", scene ? "FAILED" : "passed");
    if (!g || !dir || !*dir || !(dp = opendir(dir))) {
        if (g && dir && *dir)
            printf("PowerVR GPU: cannot open %s, replay skipped\n", dir);
        else if (g)
            printf("PowerVR GPU: no captures (PCX_GPU_REPLAY_DIR), replay skipped\n");
        pcx_gpu_close(g);
        free(cpu);
        free(gpu);
        return scene ? 1 : 0;
    }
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
    return (failures || scene) ? 1 : 0;
}
