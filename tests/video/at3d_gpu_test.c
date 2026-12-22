/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the Alliance ProMotion-AT3D's GPU lane (the Vulkan lane
 *          of vid_alliance_3d.c) against its CPU renderer: two engines, one
 *          with the lane (and AT3D_GPU_VERIFY, every batch shaded again on
 *          the CPU), one without, take the same random triangles in every
 *          mode -- destination formats, texture formats and their wrap,
 *          mirror and clamp, perspective, jitter, random dithering, texel
 *          transparency, lighting, fog, alpha, Gouraud, linear and tiled Z
 *          in every compare mode, clipping -- with buffers moving between
 *          triangles (batches ending on hazards) or staying put (long
 *          batches, many triangles over the same pixels) and some triangles the
 *          lane leaves to the CPU (feed-forward dithering, a texture inside
 *          the colour buffer, bounding box checks). Video memory must come
 *          out the same to the byte. Skipped without a Vulkan device with
 *          shaderFloat64.
 *
 *          The 3D code is included as C; vid_alliance_vk.c is linked as it is.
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

#include "../../src/video/vid_alliance_3d.c"

#define VRAM_SIZE (4u << 20)

static int verify_bad;
static int steady; /* buffers stay put: long batches */
static int verbose;

void
pclog(const char *fmt, ...)
{
    va_list ap;

    if (strstr(fmt, "differs"))
        verify_bad++;
    if (!verbose && !strstr(fmt, "verify") && !strstr(fmt, "using"))
        return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

/* The 3D engine marks what it writes for the new VGA core (vgacore_mark); the core is not linked here. */
void
vgacore_mark(svga_t *svga, uint32_t a)
{
    (void) svga;
    (void) a;
}

/* vid_alliance_vk.c's telemetry file (AT3D_VK_TELEMETRY) */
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

static uint32_t rng = 0x12345678;

static uint32_t
rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static int
rint_(int lo, int hi) /* [lo, hi] */
{
    return lo + (int) (rnd() % (uint32_t) (hi - lo + 1));
}

typedef struct {
    monitor_t mon;
    svga_t    svga;
    pm3d_t   *p3d;
} eng_t;

static void
eng_init(eng_t *e, int gpu, const uint8_t *init)
{
    memset(e, 0, sizeof(*e));
    e->svga.vram        = malloc(VRAM_SIZE);
    e->svga.changedvram = calloc((VRAM_SIZE >> 12) + 1, 1);
    e->svga.monitor     = &e->mon;
    memcpy(e->svga.vram, init, VRAM_SIZE);
    e->p3d = pm3d_init(&e->svga, VRAM_SIZE - 1, gpu);
}

static void
w8(uint8_t *regs, int r, uint32_t v)
{
    regs[r] = v;
}

static void
w16(uint8_t *regs, int r, uint32_t v)
{
    regs[r]     = v;
    regs[r + 1] = v >> 8;
}

static void
w32(uint8_t *regs, int r, uint32_t v)
{
    w16(regs, r, v);
    w16(regs, r + 2, v >> 16);
}

/* One random polygon's registers into <regs> (both engines get the same). */
static void
make_poly(uint8_t *regs, uint32_t *tlut, int scene, int i)
{
    static const int fmts[5]  = { 2, 3, 4, 5, 7 };
    static const int widths[] = { 0, 1, 3 }; /* 320, 640, 512 */
    const int        fmt      = fmts[scene % 5];
    const int        wi       = widths[(scene / 5) % 3];
    uint32_t         c0       = 0;
    uint32_t         c1       = 0;
    const int        textured = (rnd() % 4) != 0;
    const int        width    = back_width[wi];
    /* buffers: colour at 0, 1 MB or (moving) 512 KB; Z at 2 MB or 2.5 MB;
       textures from 3 MB */
    const uint32_t   back     = (!steady && ((i / 7) % 3 == 2)) ? 0x80000 : (((scene & 1) ? 0x100000 : 0));
    /* every seventh scene has Z on the colour buffer itself, as Alliance's
       driver leaves it for an application without a Z buffer */
    const uint32_t   zb       = ((scene % 7) == 3) ? back : ((!steady && ((i / 11) & 1)) ? 0x280000 : 0x200000);
    uint32_t         tex      = 0x300000 + (rnd() % 64) * 0x2000;

    c0 |= (uint32_t) fmt << 12;
    c0 |= (uint32_t) wi << 28;
    if (textured) {
        c0 |= C0_TEXTURE;
        if (rnd() & 1)
            c0 |= C0_JITTER;
        if (!(rnd() % 3))
            c0 |= C0_DITHER | ((!steady && ((rnd() % 16) == 0)) ? C0_DITHER_FF : 0);
        if (!(rnd() % 3))
            c0 |= C0_XPARENT;
        if (rnd() & 1)
            c0 |= C0_LIGHT;
    } else if (rnd() & 1)
        c0 |= C0_GOURAUD;
    if (!(rnd() % 3))
        c0 |= C0_FOG;
    if (!(rnd() % 3))
        c0 |= C0_VTX_ALPHA;
    if (rnd() & 1)
        c0 |= C0_Z_READ;
    if (rnd() & 1)
        c0 |= C0_Z_WRITE;
    if (steady ? ((scene / 3) & 1) : !(rnd() % 3))
        c0 |= C0_Z_TILED;
    if (!(rnd() % 4))
        c0 |= C0_CLIP;
    if (!steady && !(rnd() % 40))
        c0 |= 2u << 24; /* a bounding box check */
    c1 |= (uint32_t) (rnd() % 8) << 13; /* Z mode */
    c1 |= rnd() & (C1_MIRROR | C1_CLAMP | C1_NO_ROUND | C1_SRC_ALPHA | C1_ALPHA_POL);

    if (!steady && !(rnd() % 50))
        tex = back + 0x400; /* inside the colour buffer: the CPU's */

    w32(regs, R_CTRL0, c0);
    w32(regs, R_CTRL1, c1);
    w32(regs, R_TEX_BASE, tex);
    w16(regs, R_TEX_FMT, (rnd() % 8) | ((rnd() & 1) << 3) | ((rnd() % 6) << 5) | ((rnd() % 6) << 8));
    w8(regs, R_TEX_OFFSET, rnd());
    w32(regs, R_Z_BASE, zb);
    w16(regs, R_Z_FRONT, rnd() % 4000);
    w16(regs, R_Z_BACK, 60000 + rnd() % 5536);
    w32(regs, R_XPARENT, (rnd() & 1) ? (rnd() & 0xff) : rnd());
    w32(regs, R_FOG, rnd() & 0xffffff);
    w32(regs, R_BACK_BASE, back);
    w16(regs, R_CLIP_L, rint_(0, 100));
    w16(regs, R_CLIP_T, rint_(0, 100));
    w16(regs, R_CLIP_R, rint_(150, width));
    w16(regs, R_CLIP_B, rint_(150, 300));
    w16(regs, R_U_FACTOR, (rnd() & 1) ? 0x100 : rnd() & 0x3ff);
    w16(regs, R_U_OFFSET, rnd() & 0x1ff);
    w16(regs, R_V_FACTOR, (rnd() & 1) ? 0x100 : rnd() & 0x3ff);
    w16(regs, R_V_OFFSET, rnd() & 0x1ff);

    {
        /* small to middling triangles, some degenerate, some off the edges */
        const int cx   = rint_(-20, width + 20);
        const int cy   = rint_(-20, 300);
        const int span = (rnd() % 8) ? 40 : 160;

        for (int n = 0; n < 3; n++) {
            const int g = R_STACK0 + n * 0x20;
            int32_t   x = (cx + rint_(-span, span)) * 65536 + (int32_t) (rnd() & 0xffff);
            int32_t   y = (cy + rint_(-span, span)) * 65536 + (int32_t) (rnd() & 0xffff);

            w32(regs, g + 0x00, (uint32_t) x & 0x0fffffff);
            w32(regs, g + 0x04, (uint32_t) y & 0x0fffffff);
            w32(regs, g + 0x08, rnd() & 0xffffff);
            w16(regs, g + 0x0c, (rnd() % 5) ? (0x100 + rnd() % 0xff00) : ((rnd() & 1) ? 0 : 0x8000));
            w8(regs, g + 0x10, rnd());
            w8(regs, g + 0x11, 0);
            w8(regs, g + 0x12, 0);
            w8(regs, g + 0x13, rnd());
            w32(regs, g + 0x14, rnd() & 0xff);
            w32(regs, g + 0x18, rnd() & 0xffffff);
            w32(regs, g + 0x1c, rnd() & 0xffffff);
        }
    }
    if (!(rnd() % 30)) /* a TLUT change between triangles */
        for (int k = 0; k < 256; k++)
            tlut[k] = rnd() & 0xffffff;
}

int
main(int argc, char **argv)
{
    const int scenes = (argc > 1) ? atoi(argv[1]) : 30;
    const int polys  = (argc > 2) ? atoi(argv[2]) : 400;
    uint8_t  *init   = malloc(VRAM_SIZE);
    uint8_t   regs[0x100];
    uint32_t  tlut[256];
    eng_t     gpu, cpu;
    long      diff = 0;

    verbose = getenv("AT3D_TEST_LOG") != NULL;
    for (uint32_t i = 0; i < VRAM_SIZE; i++)
        init[i] = rnd();
    for (int k = 0; k < 256; k++)
        tlut[k] = rnd() & 0xffffff;
#ifdef _WIN32
    _putenv("AT3D_GPU_VERIFY=1");
#else
    setenv("AT3D_GPU_VERIFY", "1", 1);
#endif
    eng_init(&gpu, 1, init);
    if (!gpu.p3d->gpu) {
        printf("no Vulkan device with shaderFloat64: GPU tests skipped\n");
        return 0;
    }
    eng_init(&cpu, 0, init);

    for (int s = 0; s < scenes; s++) {
        steady = s >= scenes / 2;
        for (int i = 0; i < polys; i++) {
            memcpy(regs, gpu.p3d->regs, sizeof(regs));
            make_poly(regs, tlut, s, i);
            memcpy(gpu.p3d->regs, regs, sizeof(regs));
            memcpy(cpu.p3d->regs, regs, sizeof(regs));
            memcpy(gpu.p3d->tlut, tlut, sizeof(tlut));
            memcpy(cpu.p3d->tlut, tlut, sizeof(tlut));
            pm3d_start(gpu.p3d);
            pm3d_start(cpu.p3d);
            if (gpu.p3d->bbox_result != cpu.p3d->bbox_result) {
                fprintf(stderr, "scene %d polygon %d: bounding box %d, CPU %d\n", s, i, gpu.p3d->bbox_result,
                        cpu.p3d->bbox_result);
                diff++;
            }
            gpu.p3d->bbox_result = cpu.p3d->bbox_result = 0;
        }
        if (s & 1) /* a host access in the middle of things */
            pm3d_sync(gpu.p3d);
    }
    pm3d_sync(gpu.p3d);

    for (uint32_t a = 0; a < VRAM_SIZE; a++) {
        if (gpu.svga.vram[a] != cpu.svga.vram[a]) {
            if (diff < 16)
                fprintf(stderr, "byte %06X: GPU %02X CPU %02X\n", a, gpu.svga.vram[a], cpu.svga.vram[a]);
            diff++;
        }
    }
    verbose = 1;
    printf("%d scenes x %d polygons: %ld bytes differ, %d batches failed verify\n", scenes, polys, diff, verify_bad);
    pm3d_close(gpu.p3d);
    pm3d_close(cpu.p3d);
    return (diff || verify_bad) ? 1 : 0;
}
