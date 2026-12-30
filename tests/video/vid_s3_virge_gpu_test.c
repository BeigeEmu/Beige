/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The S3 ViRGE 3D engine's GPU lane against its CPU renderer.
 *
 *          vid_s3_virge.c is included as C, for its private functions.
 *          Random triangles -- every render command, texel format,
 *          sampler, blend, fog, Z function and depth, with and without
 *          the clipping rectangle, dithering and bilinear filtering, for
 *          both perspective scales (ViRGE and ViRGE/DX) -- go through
 *          s3d_gpu_queue() with VIRGE_3D_VERIFY's comparison on: each
 *          batch is shaded by the Vulkan kernel and then serially by the
 *          CPU, over the same VRAM, and every byte must agree.
 *
 *          Exits 77 (skipped) where no Vulkan device can be opened.
 *          Arguments: [triangles per configuration] [seed]. VT_* in
 *          the environment pins features (see knob()), VT_CONF one
 *          configuration and VT_ONE=1 makes every triangle a batch.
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

#include "../../src/video/vid_s3_virge.c"

#define VRAM (4 << 20)

static uint32_t rng = 1;

static uint32_t
rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static int
rnd_range(int lo, int hi) /* [lo, hi] */
{
    return lo + (int) (rnd() % (uint32_t) (hi - lo + 1));
}

/* VT_<name>=<n> in the environment pins a feature, to narrow a difference down */
static int
knob(const char *name)
{
    const char *v = getenv(name);

    return v ? atoi(v) : -1;
}

/* A random triangle in s3d_tri, mostly one the GPU takes. */
static void
random_triangle(virge_t *v, int bpp)
{
    s3d_t         *t        = &v->s3d_tri;
    static const int commands[] = { 0, 1, 2, 5, 6, 0, 1, 2, 5, 6, 0, 1, 2, 5, 6, 8 }; /* 8: a 3D line, drawn on the CPU */
    static const int formats[]  = { 0, 1, 2, 2, 1, 6, 3, 4, 5, 7 };
    const int      command  = commands[rnd() % 16];
    const int      max_d    = rnd_range(0, 7);
    uint32_t       cmd      = 0;
    int            x_top, w, h01, h12;

    memset(t, 0, sizeof(*t));
    cmd |= (uint32_t) bpp << 2;
    cmd |= (uint32_t) formats[rnd() % 10] << 5;
    cmd |= (uint32_t) max_d << 8;
    cmd |= (rnd() & 7) << 12;
    cmd |= (uint32_t) (rnd() % 3) << 15; /* not 3: draws nothing */
    if (!(rnd() & 3))
        cmd |= CMD_SET_FE;
    if (rnd() & 1)
        cmd |= CMD_SET_ABC_SRC;
    if (!(rnd() & 3))
        cmd |= CMD_SET_ABC_ENABLE;
    cmd |= (rnd() & 7) << 20;
    if (rnd() & 1)
        cmd |= CMD_SET_ZUP;
    switch (rnd() & 7) { /* mostly Z on, sometimes off, sometimes one of the MUX passes */
        case 0:
        case 1:
            cmd |= CMD_SET_ZB_NONE;
            break;
        case 2:
            cmd |= CMD_SET_ZB_MUX_Z;
            break;
        case 3:
            cmd |= CMD_SET_ZB_MUX_DRAW;
            break;
        default:
            break;
    }
    if (rnd() & 1)
        cmd |= CMD_SET_TWE;
    if (rnd() & 1)
        cmd |= 1 << 29; /* perspective */
    if (rnd() & 1)
        cmd |= CMD_SET_HC;
    cmd |= (uint32_t) command << 27;
    if (knob("VT_CMD") >= 0)
        cmd = (cmd & ~(0x1fu << 27)) | ((uint32_t) knob("VT_CMD") << 27);
    if (knob("VT_FMT") >= 0)
        cmd = (cmd & ~(7u << 5)) | ((uint32_t) knob("VT_FMT") << 5);
    if (knob("VT_FILTER") >= 0)
        cmd = (cmd & ~(7u << 12)) | ((uint32_t) knob("VT_FILTER") << 12);
    if (knob("VT_FE") == 0)
        cmd &= ~CMD_SET_FE;
    if (knob("VT_ABC") == 0)
        cmd &= ~CMD_SET_ABC_ENABLE;
    if (knob("VT_Z") >= 0) /* 0 off, 1 on, 2 MUX Z pass, 3 MUX draw pass */
        cmd = (cmd & ~CMD_SET_ZB_MODE) | (uint32_t) ((knob("VT_Z") == 0) ? CMD_SET_ZB_NONE :
                                                     (knob("VT_Z") == 1) ? 0 :
                                                     (knob("VT_Z") == 2) ? CMD_SET_ZB_MUX_Z : CMD_SET_ZB_MUX_DRAW);
    if (knob("VT_PERSP") >= 0)
        cmd = (cmd & ~(1u << 29)) | ((uint32_t) knob("VT_PERSP") << 29);
    if (knob("VT_HC") >= 0)
        cmd = (cmd & ~CMD_SET_HC) | (knob("VT_HC") ? CMD_SET_HC : 0);
    if (knob("VT_TWE") >= 0)
        cmd = (cmd & ~CMD_SET_TWE) | (knob("VT_TWE") ? CMD_SET_TWE : 0);
    t->cmd_set = cmd;

    t->clip_l = rnd_range(0, 300);
    t->clip_r = rnd_range(t->clip_l, 639);
    t->clip_t = rnd_range(0, 200);
    t->clip_b = rnd_range(t->clip_t, 479);

    t->dest_base = 0;
    t->dest_str  = (640 * (bpp + 1) + 7) & 0xff8;
    t->z_base    = 0x200000;
    t->z_str     = 1280;
    t->tex_base  = (0x300000 + (rnd() & 0x3fff8)) & ~7u;
    t->tex_str   = rnd() & 0x7ff; /* a flat texture's line */
    t->extended  = (v->chip >= S3_VIRGEDX) && (rnd() & 1);
    t->log_d     = t->extended ? (int) (rnd() & 3) : 0;
    t->l0        = rnd() & 0x3ff;
    t->color0    = rnd() & 0xffffff;
    t->color1    = rnd() & 0xffffff;
    if (knob("VT_EXT") >= 0) {
        t->extended = knob("VT_EXT") > 0;
        t->log_d    = t->extended ? (int) (rnd() & 3) : 0;
    }
    t->tex_bdr_clr = rnd() & 0xffffff;
    t->tbu         = rnd() & 0xfffff;
    t->tbv         = rnd() & 0xfffff;
    t->fog_r       = rnd();
    t->fog_g       = rnd();
    t->fog_b       = rnd();

    t->TdUdX = (int32_t) rnd() >> rnd_range(4, 14);
    t->TdVdX = (int32_t) rnd() >> rnd_range(4, 14);
    t->TdUdY = (int32_t) rnd() >> rnd_range(4, 14);
    t->TdVdY = (int32_t) rnd() >> rnd_range(4, 14);
    t->tus   = rnd();
    t->tvs   = rnd();
    t->TdZdX = (int32_t) rnd() >> rnd_range(8, 20);
    t->TdZdY = (int32_t) rnd() >> rnd_range(8, 20);
    t->tzs   = rnd() >> 1;
    t->TdWdX = (int32_t) rnd() >> rnd_range(8, 20);
    t->TdWdY = (int32_t) rnd() >> rnd_range(8, 20);
    t->tws   = (rnd() & 3) ? (rnd() >> rnd_range(1, 12)) : 0;
    t->TdDdX = (int32_t) rnd() >> rnd_range(4, 16);
    t->TdDdY = (int32_t) rnd() >> rnd_range(4, 16);
    t->tds   = rnd();
    t->TdGdX = (int16_t) rnd() >> rnd_range(0, 8);
    t->TdBdX = (int16_t) rnd() >> rnd_range(0, 8);
    t->TdRdX = (int16_t) rnd() >> rnd_range(0, 8);
    t->TdAdX = (int16_t) rnd() >> rnd_range(0, 8);
    t->TdGdY = (int16_t) rnd() >> rnd_range(0, 8);
    t->TdBdY = (int16_t) rnd() >> rnd_range(0, 8);
    t->TdRdY = (int16_t) rnd() >> rnd_range(0, 8);
    t->TdAdY = (int16_t) rnd() >> rnd_range(0, 8);
    t->tgs   = rnd() & 0xffff;
    t->tbs   = rnd() & 0xffff;
    t->trs   = rnd() & 0xffff;
    t->tas   = rnd() & 0xffff;

    /* edges: start at the top line, go down ty01 + ty12 lines */
    x_top  = rnd_range(20, 620);
    w      = rnd_range(-200, 200);
    h01    = rnd_range(0, 120);
    h12    = rnd_range(0, 120);
    t->tys = rnd_range(h01 + h12, 479);
    t->ty01 = h01;
    t->ty12 = h12;
    t->tlr  = rnd() & 1;
    t->txs     = ((uint32_t) x_top << 20) + (rnd() & 0xfffff);
    t->txend01 = t->txs + (uint32_t) ((t->tlr ? 1 : -1) * (rnd() & 0x3ffffff));
    t->txend12 = ((uint32_t) (x_top + w / 2) << 20) + (rnd() & 0xfffff);
    t->TdXdY02 = (uint32_t) ((int32_t) rnd() >> 11); /* +-1 pixel a line */
    t->TdXdY01 = (uint32_t) ((int32_t) rnd() >> 11);
    t->TdXdY12 = (uint32_t) ((int32_t) rnd() >> 11);
}

int
main(int argc, char **argv)
{
    static monitor_t mon;
    const int        per    = (argc > 1) ? atoi(argv[1]) : 2000;
    uint64_t         bad    = 0, batches = 0, gpu_tris = 0, cpu_tris = 0;
    virge_t         *v      = (virge_t *) calloc(1, sizeof(virge_t));

    rng = (argc > 2) ? (uint32_t) strtoul(argv[2], NULL, 0) : 0x5eed1234u;
    if (!rng)
        rng = 1;
    v->svga.monitor     = &mon;
    v->svga.vram        = (uint8_t *) malloc(VRAM);
    v->svga.changedvram = (uint8_t *) calloc(1, VRAM >> 12);
    v->svga.vram_mask   = VRAM - 1;
    v->vram_mask        = VRAM - 1;
    v->memory_size      = 4;
    v->render_threads   = 1;
    v->s3d_render       = (s3d_render_t *) calloc(1, sizeof(s3d_render_t));
    for (int i = 0; i < VRAM; i++)
        v->svga.vram[i] = rnd();

    v->gpu = s3d_gpu_init(v);
    if (!v->gpu) {
        printf("S3 ViRGE GPU test: no Vulkan device, skipped\n");
        return 77;
    }
    v->gpu->verify = 1;

    for (int conf = 0; conf < 16; conf++) {
        if (knob("VT_CONF") >= 0 && conf != knob("VT_CONF"))
            continue;
        v->chip              = (conf & 1) ? S3_VIRGEDX : S3_VIRGE;
        v->bilinear_enabled  = !!(conf & 2);
        v->dithering_enabled = !!(conf & 4);
        for (int i = 0; i < per; i++) {
            const int bpp = (conf & 8) ? rnd_range(0, 2) : 1; /* a batch keeps one depth */

            random_triangle(v, bpp);
            s3d_gpu_queue(v);
            if (knob("VT_ONE") > 0 || !(rnd() % 61))
                s3d_gpu_flush(v);
        }
        s3d_gpu_flush(v);
        printf("configuration %2d (%s, bilinear %d, dither %d, %s): %llu of %llu batches differ\n", conf,
               (conf & 1) ? "DX" : "ViRGE", v->bilinear_enabled, v->dithering_enabled, (conf & 8) ? "8/16/24 bpp" : "16 bpp",
               (unsigned long long) (v->gpu->v_bad - bad), (unsigned long long) (v->gpu->v_flushes - batches));
        bad     = v->gpu->v_bad;
        batches = v->gpu->v_flushes;
    }

    /* An engine reset drops the batch: the memory stays as it was, nothing is left to wait for, and the
       next triangles are drawn. */
    {
        const uint64_t before = v->gpu->v_flushes;
        uint8_t       *copy   = (uint8_t *) malloc(VRAM);

        v->chip = S3_VIRGE;
        do {
            memcpy(copy, v->svga.vram, VRAM);
            random_triangle(v, 1);
            s3d_gpu_queue(v);
        } while (!v->gpu->ntris);
        v->engine_reset = 1;
        s3_virge_engine_reset_fifo(v);
        if (v->engine_reset || v->gpu->ntris || s3d_engine_busy(v) || memcmp(copy, v->svga.vram, VRAM) ||
            (v->gpu->v_flushes != before)) {
            printf("an engine reset did not drop the batch\n");
            bad++;
        }
        for (int i = 0; i < 50; i++) {
            random_triangle(v, 1);
            s3d_gpu_queue(v);
        }
        s3d_gpu_flush(v);
        if ((v->gpu->v_flushes == before) || (v->gpu->v_bad != bad)) {
            printf("the triangles after an engine reset are wrong\n");
            bad++;
        }
        batches = v->gpu->v_flushes;
        free(copy);
    }

    gpu_tris = v->gpu->tris;
    cpu_tris = v->gpu->cpu_tris;
    printf("%llu triangles batched, %llu on the CPU, %llu spans; %llu of %llu batches differ\n", (unsigned long long) gpu_tris,
           (unsigned long long) cpu_tris, (unsigned long long) v->gpu->spans, (unsigned long long) bad,
           (unsigned long long) batches);
    s3d_gpu_close(v);
    return (bad || !batches) ? 1 : 0;
}
