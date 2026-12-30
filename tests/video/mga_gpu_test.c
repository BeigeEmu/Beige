/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the Matrox Mystique/G100's GPU lane (vid_mga_gpu.c)
 *          against the CPU: random Gouraud/Z (TRAP) and texture-mapped
 *          (TEXTURE_TRAP) trapezoids, ATYPE I and ZI, and 2D TRAPs (ATYPE
 *          RPL, RSTR and BLK: patterns, every BOP, TRANSC) are drawn twice --
 *          by blit_trap() / blit_texture_trap() into one copy of VRAM and
 *          through mga_gpu_trap() into another -- and no byte of VRAM nor
 *          of the drawing registers may differ. Batches of several
 *          trapezoids, Z modes, 16/32-bit Z, 16/32 bpp, dithers, plane
 *          masks, every texture format and TEXCTL mode the lane takes,
 *          perspective and NPCEN, clamps, filters, the G100's alpha and
 *          fog. Skipped without a Vulkan device.
 *
 *          vid_mga.c is included as C; what it reaches outside itself is
 *          mga_gpu_test_stubs.S (functions returning 0, zeroed data):
 *          the test only calls its drawing functions.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include "../../src/video/vid_mga.c"

#define VRAM_MB  4
#define VRAM_SZ  (VRAM_MB << 20)
#define PITCH    640

static int failures;

void
pclog(const char *fmt, ...)
{
    va_list ap;

    if (!getenv("MGA_TEST_LOG"))
        return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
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
rnd_in(int lo, int hi)
{
    return lo + (int) (rnd() % (uint32_t) (hi - lo + 1));
}

static void
dither_tables(void)
{
    for (uint16_t c = 0; c < 256; c++) {
        dither5[c][0][0] = c >> 3;
        dither5[c][1][1] = (c + 2) >> 3;
        dither5[c][1][0] = (c + 4) >> 3;
        dither5[c][0][1] = (c + 6) >> 3;
        if (dither5[c][1][1] > 31)
            dither5[c][1][1] = 31;
        if (dither5[c][1][0] > 31)
            dither5[c][1][0] = 31;
        if (dither5[c][0][1] > 31)
            dither5[c][0][1] = 31;
        dither6[c][0][0] = c >> 2;
        dither6[c][1][1] = (c + 1) >> 2;
        dither6[c][1][0] = (c + 2) >> 2;
        dither6[c][0][1] = (c + 3) >> 2;
        if (dither6[c][1][1] > 63)
            dither6[c][1][1] = 63;
        if (dither6[c][1][0] > 63)
            dither6[c][1][0] = 63;
        if (dither6[c][0][1] > 63)
            dither6[c][0][1] = 63;
    }
}

static monitor_t mon;

static mystique_t *
card(int type)
{
    mystique_t *m = calloc(1, sizeof(mystique_t));

    m->type                = type;
    m->vram_size           = VRAM_MB;
    m->vram_mask           = VRAM_SZ - 1;
    m->vram_mask_w         = m->vram_mask >> 1;
    m->vram_mask_l         = m->vram_mask >> 2;
    m->svga.vram           = calloc(1, VRAM_SZ + 4096);
    m->svga.changedvram    = calloc(1, (VRAM_SZ >> 12) + 1);
    m->svga.monitor        = &mon;
    m->svga.priv           = m;
    return m;
}

/* A random trapezoid's registers, in <m> */
static void
setup(mystique_t *m, int tex, int flat)
{
    static const uint32_t zmodes[]  = { 0, 2, 3, 4, 5, 6, 7 };
    static const uint32_t texmods[] = { 0, TEXCTL_DECALCKEY, TEXCTL_STRANS | TEXCTL_DECALCKEY, TEXCTL_TMODULATE,
                                        TEXCTL_TMODULATE | TEXCTL_STRANS, TEXCTL_STRANS | TEXCTL_ITRANS | TEXCTL_DECALCKEY };
    const int  zwidth = rnd() & 1;
    const int  y0     = rnd_in(0, 200);
    const int  x0     = rnd_in(-20, 600);
    int        tw, th;

    memset(&m->dwgreg, 0, sizeof(m->dwgreg));
    m->dwgreg.dwgctrl_running = (tex ? DWGCTRL_OPCODE_TEXTURE_TRAP : DWGCTRL_OPCODE_TRAP)
        | ((rnd() & 1) ? DWGCTRL_ATYPE_ZI : DWGCTRL_ATYPE_I) | (zmodes[rnd() % 7] << 8)
        | (((rnd() & 3) ? 0 : rnd_in(0, 15)) << DWGCTRL_TRANS_SHIFT);
    m->maccess_running = ((rnd() & 1) ? MACCESS_PWIDTH_32 : MACCESS_PWIDTH_16) | (zwidth ? MACCESS_ZWIDTH : 0)
        | ((rnd() & 1) ? MACCESS_FOGEN : 0);

    m->dwgreg.pitch    = PITCH;
    m->dwgreg.ydst     = y0;
    m->dwgreg.ydst_lin = y0 * PITCH;
    m->dwgreg.ytop     = (rnd() & 3) ? 0 : rnd_in(0, 60) * PITCH;
    m->dwgreg.ybot     = (rnd() & 3) ? 0xffffff : rnd_in(100, 300) * PITCH;
    m->dwgreg.cxleft   = (rnd() & 3) ? 0 : rnd_in(0, 100);
    m->dwgreg.cxright  = (rnd() & 3) ? 639 : rnd_in(200, 639);
    m->dwgreg.length   = rnd_in(1, 48);
    m->dwgreg.selline  = rnd() & 7;
    m->dwgreg.zorg     = 0x200000 + ((rnd() & 1) ? 0 : 2 * rnd_in(0, 3));
    m->dwgreg.fxleft   = x0;
    m->dwgreg.fxright  = x0 + rnd_in(-30, 120);
    m->dwgreg.sgn.sdxl = rnd() & 1;
    m->dwgreg.sgn.sdxr = rnd() & 1;
    m->dwgreg.ar[0]    = rnd_in(0, 40);
    m->dwgreg.ar[1]    = (uint32_t) rnd_in(-40, 0);
    m->dwgreg.ar[2]    = (uint32_t) -rnd_in(0, 30);
    m->dwgreg.ar[4]    = (uint32_t) rnd_in(-40, 0);
    m->dwgreg.ar[5]    = (uint32_t) -rnd_in(0, 30);
    m->dwgreg.ar[6]    = rnd_in(0, 40);
    m->dwgreg.dither   = rnd() & 3;
    m->dwgreg.plnwt    = (rnd() & 3) ? 0xffffffff : rnd();

    /* Z: 16.15 in dr[0], 32.15 in extended_dr[0]; colours 8.15 */
    m->dwgreg.dr[0]          = rnd() & 0x7fffffff;
    m->dwgreg.dr[2]          = (uint32_t) rnd_in(-0x40000, 0x40000);
    m->dwgreg.dr[3]          = (uint32_t) rnd_in(-0x400000, 0x400000);
    m->dwgreg.extended_dr[0] = ((uint64_t) rnd() << 16) | (rnd() & 0xffff);
    m->dwgreg.extended_dr[2] = (uint64_t) (int64_t) rnd_in(-0x4000000, 0x4000000) * 16;
    m->dwgreg.extended_dr[3] = (uint64_t) (int64_t) rnd_in(-0x40000000, 0x40000000) * 4;
    if (!zwidth)
        m->dwgreg.extended_dr[0] = (m->dwgreg.extended_dr[0] & ~0xffffull) | ((uint64_t) m->dwgreg.dr[0] << 16);
    for (int i = 4; i <= 12; i += 4) {
        m->dwgreg.dr[i]     = (rnd() & 0xffffff) | ((rnd() & 7) ? 0 : 0xff800000);
        m->dwgreg.dr[i + 2] = (uint32_t) rnd_in(-0x8000, 0x8000);
        m->dwgreg.dr[i + 3] = (uint32_t) rnd_in(-0x80000, 0x80000);
    }

    if (flat) {
        static const uint32_t atypes[] = { DWGCTRL_ATYPE_RPL, DWGCTRL_ATYPE_RSTR, DWGCTRL_ATYPE_BLK };

        m->dwgreg.dwgctrl_running = DWGCTRL_OPCODE_TRAP | atypes[rnd() % 3] | (rnd_in(0, 15) << 16)
            | (((rnd() & 3) ? 0 : rnd_in(0, 15)) << DWGCTRL_TRANS_SHIFT) | ((rnd() & 1) ? DWGCTRL_TRANSC : 0);
        m->dwgreg.fcol = rnd();
        m->dwgreg.bcol = rnd();
        m->dwgreg.xoff = rnd() & 7;
        m->dwgreg.yoff = rnd() & 7;
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
                m->dwgreg.pattern[y][x] = m->dwgreg.pattern[y][x + 8] = rnd() & 1;
        if (!(rnd() & 7)) /* a solid fill, as BLK fills are */
            memset(m->dwgreg.pattern, 1, sizeof(m->dwgreg.pattern));
        return;
    }
    if (!tex)
        return;
    tw = rnd_in(2, 8);
    th = rnd_in(2, 8);
    m->dwgreg.texorg    = 0x100000 + 64 * rnd_in(0, 1000);
    m->dwgreg.texwidth  = tw | (((1u << tw) - 1) << TEXWIDTH_TWMASK_SHIFT);
    m->dwgreg.texheight = th | (((1u << th) - 1) << TEXHEIGHT_THMASK_SHIFT);
    m->dwgreg.texctl    = rnd_in(0, 4) | (rnd_in(0, 15) << 4) | ((uint32_t) rnd_in(0, 5) << TEXCTL_TPITCH_SHIFT)
        | texmods[rnd() % 6] | ((rnd() & 1) ? TEXCTL_NPCEN : 0) | ((rnd() & 1) ? TEXCTL_CLAMPU : 0)
        | ((rnd() & 1) ? TEXCTL_CLAMPV : 0) | ((rnd() & 3) ? 0 : TEXCTL_AZEROEXTEND)
        | ((rnd() & 3) ? 0 : TEXCTL_TAKEY) | ((rnd() & 3) ? 0 : TEXCTL_TAMASK);
    if ((m->type >= MGA_G100) && !(rnd() & 3))
        m->dwgreg.texctl |= TEXCTL_TPITCHLIN | (rnd_in(0, 300) << 9);
    if ((m->dwgreg.texctl & TEXCTL_TMODULATE) && !(rnd() & 3)) {
        /* a flat 256.0, which modulates at full brightness */
        for (int i = 4; i <= 12; i += 4) {
            m->dwgreg.dr[i]     = 0x00800000;
            m->dwgreg.dr[i + 2] = m->dwgreg.dr[i + 3] = 0;
        }
    }
    m->dwgreg.textrans   = (rnd() & 1) ? (rnd() & 0xffff0000) : 0xffff0000 | (rnd() & 0xffff);
    m->dwgreg.texfilter  = rnd();
    m->dwgreg.ta_key     = rnd() & 1;
    m->dwgreg.ta_mask    = rnd() & 1;
    m->dwgreg.alphactrl  = rnd();
    m->dwgreg.fogcol     = rnd() & 0xffffff;
    m->dwgreg.fogstart   = rnd();
    m->dwgreg.fogxinc    = rnd_in(-0x2000, 0x2000);
    m->dwgreg.fogyinc    = rnd_in(-0x20000, 0x20000);
    m->dwgreg.alphastart = rnd();
    m->dwgreg.alphaxinc  = rnd_in(-0x2000, 0x2000);
    m->dwgreg.alphayinc  = rnd_in(-0x20000, 0x20000);
    if (m->dwgreg.texctl & TEXCTL_NPCEN) {
        /* s/t in 20-bit units of the texture */
        m->dwgreg.tmr[6] = (uint32_t) rnd_in(-0x200000, 0x200000);
        m->dwgreg.tmr[7] = (uint32_t) rnd_in(-0x200000, 0x200000);
        m->dwgreg.tmr[0] = (uint32_t) rnd_in(-0x8000, 0x8000);
        m->dwgreg.tmr[2] = (uint32_t) rnd_in(-0x8000, 0x8000);
        m->dwgreg.tmr[1] = (uint32_t) rnd_in(-0x80000, 0x80000);
        m->dwgreg.tmr[3] = (uint32_t) rnd_in(-0x80000, 0x80000);
    } else {
        /* perspective: s/q, t/q */
        m->dwgreg.tmr[8] = rnd_in(0x1000, 0x7fffff);
        m->dwgreg.tmr[4] = (uint32_t) rnd_in(-0x400, 0x400);
        m->dwgreg.tmr[5] = (uint32_t) rnd_in(-0x4000, 0x4000);
        m->dwgreg.tmr[6] = (uint32_t) rnd_in(-0x2000000, 0x2000000);
        m->dwgreg.tmr[7] = (uint32_t) rnd_in(-0x2000000, 0x2000000);
        m->dwgreg.tmr[0] = (uint32_t) rnd_in(-0x40000, 0x40000);
        m->dwgreg.tmr[2] = (uint32_t) rnd_in(-0x40000, 0x40000);
        m->dwgreg.tmr[1] = (uint32_t) rnd_in(-0x400000, 0x400000);
        m->dwgreg.tmr[3] = (uint32_t) rnd_in(-0x400000, 0x400000);
    }
    for (int i = 0; i < 256; i++) {
        m->lut[i].r = rnd();
        m->lut[i].g = rnd();
        m->lut[i].b = rnd();
    }
}

static int
regs_differ(const mystique_t *a, const mystique_t *b)
{
    return memcmp(&a->dwgreg, &b->dwgreg, sizeof(a->dwgreg)) != 0;
}

static void
run(int type, int count, int batch)
{
    mystique_t *cpu = card(type);
    mystique_t *gpu = card(type);
    int         drawn = 0, bad_regs = 0, changed = 0;
    uint8_t    *start = malloc(VRAM_SZ);

    gpu->gpu_snap  = calloc(1, sizeof(mga_gpu_snap_t));
    gpu->gpu_spans = calloc(MGA_GPU_WALK_MAX, sizeof(mga_gpu_span_t));
    gpu->gpu = mga_gpu_init(&gpu->svga.vram, VRAM_SZ + 4096, VRAM_SZ, &gpu->svga, mga_gpu_replay, gpu, sizeof(mga_gpu_snap_t));
    if (!gpu->gpu) {
        printf("MGA GPU: no Vulkan device, skipped\n");
        return;
    }
    for (int i = 0; i < VRAM_SZ; i++)
        start[i] = cpu->svga.vram[i] = gpu->svga.vram[i] = rnd();

    for (int n = 0; n < count; n++) {
        const int kind = rnd() % 3;
        const int tex  = (kind == 1);

        setup(gpu, tex, kind == 2);
        cpu->dwgreg          = gpu->dwgreg;
        cpu->maccess_running = gpu->maccess_running;
        memcpy(cpu->lut, gpu->lut, sizeof(cpu->lut));

        if (tex)
            blit_texture_trap(cpu);
        else
            blit_trap(cpu);
        if (mga_gpu_trap(gpu, tex))
            drawn++;
        else if (tex)
            blit_texture_trap(gpu);
        else
            blit_trap(gpu);

        if (regs_differ(cpu, gpu) && (bad_regs++ < 5)) {
            fprintf(stderr, "type %d trapezoid %d (%s): the registers differ\n", type, n, tex ? "TEXTURE_TRAP" : "TRAP");
            failures++;
        }
        if (((n + 1) % batch) == 0)
            mga_gpu_submit(gpu->gpu);
        if (((n + 1) % (batch * 4)) == 0) {
            mga_gpu_sync_all(gpu->gpu);
            for (int i = 0; i < VRAM_SZ; i++)
                if (cpu->svga.vram[i] != gpu->svga.vram[i]) {
                    fprintf(stderr, "type %d after trapezoid %d: VRAM %06x %02x (CPU) %02x (GPU)\n", type, n, i,
                            cpu->svga.vram[i], gpu->svga.vram[i]);
                    failures++;
                    memcpy(gpu->svga.vram, cpu->svga.vram, VRAM_SZ); /* on from the same bytes */
                    break;
                }
        }
    }
    mga_gpu_sync_all(gpu->gpu);
    if (memcmp(cpu->svga.vram, gpu->svga.vram, VRAM_SZ)) {
        fprintf(stderr, "type %d: VRAM differs at the end\n", type);
        failures++;
    }
    for (int i = 0; i < VRAM_SZ; i++)
        changed += (start[i] != cpu->svga.vram[i]);
    free(start);
    printf("MGA GPU type %d: %d trapezoids, %d through the lane, %d bytes drawn\n", type, count, drawn, changed);
    if (!drawn || (changed < count)) {
        fprintf(stderr, "type %d: nothing went through the lane\n", type);
        failures++;
    }
    mga_gpu_close(gpu->gpu);
}

int
main(int argc, char **argv)
{
    const int count = (argc > 1) ? atoi(argv[1]) : 2000;

    dither_tables();
    run(MGA_1064SG, count, 8);
    run(MGA_G100, count, 8);
    run(MGA_G100, count / 4, 1);
    if (failures)
        printf("%d failures\n", failures);
    else
        printf("all passed\n");
    return !!failures;
}
