/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          3dfx Voodoo -- the GPU lane ("Draw 3D on the host GPU").
 *
 *          The render thread hands every triangle here instead of
 *          drawing it (one render thread: the lane runs with no
 *          others). The CPU walks it as voodoo_triangle() does
 *          (voodoo_gpu_setup()), and its spans go into a batch that the
 *          Vulkan kernel (vid_voodoo_gpu.comp) shades when the render
 *          queue runs dry or the batch is full: the bytes of the frame
 *          buffer the spans touch are copied into a mirror on the GPU,
 *          the kernel runs, the bytes it may have written come back to
 *          fb_mem. One batch at a time, waited for, so fb_mem is always
 *          the truth outside a flush.
 *
 *          The kernel runs every row of a batch at once and keeps only
 *          the order of the spans within a row, so a batch holds only
 *          triangles whose rows cannot share a byte: one drawing target
 *          (offsets, pitches, tiling), rows that fit their pitch and do
 *          not wrap, colour bytes apart from depth bytes. A triangle that
 *          breaks that is drawn by the CPU, after the batch before it,
 *          and the reason counted (logged the first time and at close).
 *
 *          Texture cache entries stay alive while a batch uses them: the
 *          render thread's refcount_r is raised only once the batch is
 *          drawn. Each entry has a slot of its own in the texture arena,
 *          uploaded again when the entry was filled again (gpu_gen).
 *
 *          VOODOO_GPU_VERIFY=1: every batch is also drawn by the CPU
 *          (the interpreter, serial), the two compared byte for byte and
 *          the CPU's result kept; mismatches are logged.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>
#include <wchar.h>
#include <math.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/machine.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/timer.h>
#include <beige/plat.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_voodoo_common.h>
#include <beige/vid_voodoo_regs.h>
#include <beige/vid_voodoo_render.h>
#include <beige/vid_voodoo_gpu.h>

#ifndef VOODOO_GPU_HAVE_VULKAN

void
voodoo_gpu_init(voodoo_t *voodoo)
{
    voodoo->gpu = NULL;
    pclog("Voodoo GPU: this build has no Vulkan, 3D stays on the CPU\n");
}

void
voodoo_gpu_close(UNUSED(voodoo_t *voodoo))
{
}

void
voodoo_gpu_queue(voodoo_t *voodoo, const voodoo_params_t *params)
{
    voodoo_triangle(voodoo, (voodoo_params_t *) params, 0);
}

void
voodoo_gpu_flush(UNUSED(voodoo_t *voodoo))
{
}

#else

#    include <beige/nv/nv_gpu_vk.h>
#    include <beige/vid_voodoo_dither.h>
#    include <beige/vid_voodoo_texture.h>
#    include <beige/voodoo_gpu_spv.h>

#    define VGPU_MIRROR    0x1100000u /* frame buffer bytes mirrored; the counters follow */
#    define VGPU_VRAM      (VGPU_MIRROR + 4096u)
#    define VGPU_DITHER_W  5120u   /* words of dither tables at the start of the arena */
#    define VGPU_TEX_W     152916u /* words of one texture cache entry */
#    define VGPU_TRIS      4096
#    define VGPU_SPANS     131072
#    define VGPU_LODS_MAX  (1 << 20) /* LOD words (pairs) in a batch */
#    define VGPU_ROWS      4096
#    define VGPU_POOL      (VGPU_LODS_MAX + VGPU_SPANS)

/* Why a triangle went to the CPU */
enum {
    VGPU_R_X,      /* pixels outside 0-4095 */
    VGPU_R_ROWFIT, /* a row wider than its pitch */
    VGPU_R_WRAP,   /* rows wrap round the frame buffer or pass its end */
    VGPU_R_ZCOL,   /* its colour and depth bytes meet */
    VGPU_R_BIG,    /* more spans or LODs than a batch holds */
    VGPU_R_MEM,    /* out of memory */
    VGPU_R_SUBMIT, /* vkQueueSubmit failed */
    VGPU_R_COUNT
};

static const char *vgpu_reason[VGPU_R_COUNT] = {
    "pixels outside 0-4095", "a row wider than its pitch", "rows wrap or pass the end of the frame buffer",
    "colour and depth bytes meet", "too big for a batch", "out of memory", "vkQueueSubmit failed"
};

static const int vgpu_reason_fb[VGPU_R_COUNT] = {
    NV_GPU_FB_NOREGION, NV_GPU_FB_ALIAS_PIECES, NV_GPU_FB_PASTVRAM, NV_GPU_FB_ALIAS_ZCOL, NV_GPU_FB_NOROWS,
    NV_GPU_FB_ARENA, NV_GPU_FB_SUBMIT
};

typedef struct {
    uint32_t lo, hi;
} vgpu_range_t;

typedef struct {
    vgpu_range_t *r;
    int           n, max;
} vgpu_ranges_t;

/* What commit does for a triangle the GPU drew */
typedef struct {
    int      tex_entry[2];
    uint32_t pixels;
    int      texels;
    uint32_t draw_offset;
    int      first_span, nspans;
} vgpu_tri_book_t;

typedef struct voodoo_gpu_t {
    nv_gpu_vk_t vk;

    /* the batch */
    voodoo_gpu_tri_t  *tris;  /* rech[] maps */
    voodoo_gpu_span_t *spans;
    uint32_t          *pool;
    uint32_t          *rows;
    vgpu_tri_book_t    book[VGPU_TRIS];
    voodoo_params_t   *vparams; /* copies of the triangles' parameters (verify mode, a failed submit) */
    int                ntris, nspans, nlods;
    int                maxx;
    vgpu_ranges_t      up, down, tex;
    uint32_t           col_lo, col_hi, aux_lo, aux_hi; /* the batch's colour and depth hulls */
    /* its target */
    uint32_t t_draw, t_aux;
    int      t_row, t_aux_row, t_col_tiled, t_aux_tiled;

    voodoo_gpu_setup_t o; /* one triangle's setup */

    /* the texture arena's slots */
    uint32_t tex_gen[2 * TEX_CACHE_MAX];
    uint32_t tex_start[2 * TEX_CACHE_MAX]; /* first word uploaded, VGPU_TEX_W for none */
    int      dither_pending;

    /* dispatch scratch */
    int          row_of[VGPU_ROWS];
    int          row_cnt[VGPU_ROWS];
    VkBufferCopy *cp;
    int          maxcp;

    int verify;

    /* statistics */
    uint64_t batches, gpu_tris, cpu_tris, spans_total, up_bytes, down_bytes, tex_bytes;
    uint64_t us_setup, us_gpu, us_copy;
    uint64_t reason[VGPU_R_COUNT];
    uint64_t verify_batches, verify_bad_batches, verify_bad_bytes, verify_bad_counters;
} vgpu_t;

static int
vgpu_add(vgpu_ranges_t *rs, uint32_t lo, uint32_t hi)
{
    if (rs->n == rs->max) {
        int           m = rs->max ? rs->max * 2 : 4096;
        vgpu_range_t *n = (vgpu_range_t *) realloc(rs->r, sizeof(vgpu_range_t) * m);

        if (!n)
            return 0;
        rs->r   = n;
        rs->max = m;
    }
    rs->r[rs->n].lo = lo;
    rs->r[rs->n].hi = hi;
    rs->n++;
    return 1;
}

static int
vgpu_range_cmp(const void *a, const void *b)
{
    const vgpu_range_t *x = (const vgpu_range_t *) a;
    const vgpu_range_t *y = (const vgpu_range_t *) b;

    return (x->lo < y->lo) ? -1 : (x->lo > y->lo);
}

/* Sort and join; ranges closer than <gap> bytes become one */
static void
vgpu_merge(vgpu_ranges_t *rs, uint32_t gap)
{
    int n = 0;

    if (rs->n < 2)
        return;
    qsort(rs->r, rs->n, sizeof(vgpu_range_t), vgpu_range_cmp);
    for (int i = 1; i < rs->n; i++) {
        if (rs->r[i].lo <= rs->r[n].hi + gap) {
            if (rs->r[i].hi > rs->r[n].hi)
                rs->r[n].hi = rs->r[i].hi;
        } else
            rs->r[++n] = rs->r[i];
    }
    rs->n = n + 1;
}

/* A span's bytes in one buffer: one range, or one per 64-pixel tile */
static int
vgpu_span_ranges(vgpu_ranges_t *rs, uint32_t row, int minx, int maxx, int tiled)
{
    if (!tiled)
        return vgpu_add(rs, row + 2 * minx, row + 2 * maxx + 2);
    for (int t = minx >> 6; t <= (maxx >> 6); t++) {
        int a = (minx > t * 64) ? minx : t * 64;
        int b = (maxx < t * 64 + 63) ? maxx : t * 64 + 63;

        if (!vgpu_add(rs, row + t * 4096 + 2 * (a & 63), row + t * 4096 + 2 * (b & 63) + 2))
            return 0;
    }
    return 1;
}

/* The row's byte offset as the setup computes it, unmasked */
static int64_t
vgpu_row(voodoo_t *voodoo, const voodoo_params_t *params, int real_y, int aux)
{
    int64_t base = aux ? params->aux_offset : params->draw_offset;

    if (SLI_ENABLED)
        return base + (int64_t) (real_y >> 1) * params->row_width;
    if (aux ? params->aux_tiled : params->col_tiled)
        return base + (int64_t) (real_y >> 5) * (aux ? params->aux_row_width : params->row_width) + (real_y & 31) * 128;
    return base + (int64_t) real_y * ((aux && voodoo->rush) ? params->aux_row_width : params->row_width);
}

static void
vgpu_cpu(voodoo_t *voodoo, vgpu_t *g, voodoo_params_t *params, int why)
{
    if (!g->reason[why]++)
        nv_gpu_log("Voodoo GPU: a triangle drawn on the CPU: %s\n", vgpu_reason[why]);
    nv_gpu_vk_fallback(&g->vk, vgpu_reason_fb[why]);
    g->cpu_tris++;
    voodoo_triangle(voodoo, params, 0);
}

static void
vgpu_reset_batch(vgpu_t *g)
{
    g->ntris  = 0;
    g->nspans = 0;
    g->nlods  = 0;
    g->maxx   = 0;
    g->up.n   = 0;
    g->down.n = 0;
    g->tex.n  = 0;
    g->col_lo = g->aux_lo = 0xffffffff;
    g->col_hi = g->aux_hi = 0;
}

/* What the CPU does for a triangle once it is drawn */
static void
vgpu_book(voodoo_t *voodoo, vgpu_t *g, const vgpu_tri_book_t *b)
{
    voodoo->tri_count++;
    tris++;
    voodoo->pixel_count[0] += b->pixels;
    voodoo->texel_count[0] += b->pixels * b->texels;
    voodoo->fbiPixelsIn += b->pixels;
    if (!SLI_ENABLED && ((voodoo->params.draw_offset == voodoo->params.front_offset) || (b->draw_offset == voodoo->params.front_offset))) {
        for (int s = 0; s < b->nspans; s++) {
            int real_y = g->spans[b->first_span + s].real_y;

            if ((real_y >= 0) && (real_y < 2048))
                voodoo->dirty_line[real_y] = 1;
        }
    }
    voodoo->texture_cache[0][b->tex_entry[0]].refcount_r[0]++;
    voodoo->texture_cache[1][b->tex_entry[1]].refcount_r[0]++;
}

static int
vgpu_cp_room(vgpu_t *g, int n)
{
    if (n > g->maxcp) {
        int           m = g->maxcp ? g->maxcp : 4096;
        VkBufferCopy *c;

        while (m < n)
            m *= 2;
        c = (VkBufferCopy *) realloc(g->cp, sizeof(VkBufferCopy) * m);
        if (!c)
            return 0;
        g->cp    = c;
        g->maxcp = m;
    }
    return 1;
}

/* Draw the batch: on the GPU, and on the CPU too in verify mode */
static void
vgpu_submit(voodoo_t *voodoo, vgpu_t *g)
{
    nv_gpu_vk_slot_t *sl = &g->vk.slot[0];
    VkCommandBuffer   cb = sl->cb;
    uint8_t          *stage = (uint8_t *) g->vk.b[NV_GPU_B_VSTAGE].map;
    uint32_t         *cnt   = (uint32_t *) (stage + VGPU_MIRROR);
    uint32_t          pc[4];
    int               nrows = 0;
    int               chunks;
    uint64_t          t0;

    if (!g->ntris)
        return;
    if (!g->nspans) {
        /* nothing to shade */
        for (int i = 0; i < g->ntris; i++) {
            if (g->verify)
                voodoo_triangle(voodoo, &g->vparams[i], 0);
            else
                vgpu_book(voodoo, g, &g->book[i]);
        }
        g->gpu_tris += g->ntris;
        vgpu_reset_batch(g);
        return;
    }

    t0 = nv_gpu_now_us();
    /* rows: the spans grouped by real_y & 4095, in order */
    memset(g->row_cnt, 0, sizeof(g->row_cnt));
    for (int s = 0; s < g->nspans; s++)
        g->row_cnt[g->spans[s].real_y & (VGPU_ROWS - 1)]++;
    {
        uint32_t first = 0;

        for (int k = 0; k < VGPU_ROWS; k++) {
            if (!g->row_cnt[k])
                continue;
            g->row_of[k]         = nrows;
            g->rows[nrows * 2]     = first;
            g->rows[nrows * 2 + 1] = 0;
            first += g->row_cnt[k];
            nrows++;
        }
    }
    for (int s = 0; s < g->nspans; s++) {
        int r = g->row_of[g->spans[s].real_y & (VGPU_ROWS - 1)];

        g->pool[g->nlods + g->rows[r * 2] + g->rows[r * 2 + 1]++] = s;
    }
    chunks = (g->maxx >> 6) + 1;

    /* bytes in */
    vgpu_merge(&g->up, 64);
    vgpu_merge(&g->down, 0);
    for (int i = 0; i < g->up.n; i++)
        memcpy(stage + g->up.r[i].lo, voodoo->fb_mem + g->up.r[i].lo, g->up.r[i].hi - g->up.r[i].lo);
    memset(cnt, 0, 16);
    g->us_setup += nv_gpu_now_us() - t0;

    t0 = nv_gpu_now_us();
    {
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             rc[4] = {
            { 0, 0, sizeof(voodoo_gpu_tri_t) * g->ntris },
            { 0, 0, sizeof(voodoo_gpu_span_t) * g->nspans },
            { 0, 0, sizeof(uint32_t) * (g->nlods + g->nspans) },
            { 0, 0, sizeof(uint32_t) * 2 * nrows }
        };
        int ncp = g->up.n + 1;

        if (!vgpu_cp_room(g, ncp + g->tex.n + 1 + g->down.n + 1))
            goto failed;

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        for (int i = 0; i < g->up.n; i++) {
            g->cp[i].srcOffset = g->cp[i].dstOffset = g->up.r[i].lo;
            g->cp[i].size                           = g->up.r[i].hi - g->up.r[i].lo;
            g->up_bytes += g->cp[i].size;
        }
        g->cp[g->up.n].srcOffset = g->cp[g->up.n].dstOffset = VGPU_MIRROR;
        g->cp[g->up.n].size                                 = 16;
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[NV_GPU_B_VSTAGE].buf, g->vk.b[NV_GPU_B_VRAM].buf, ncp, g->cp);
        ncp = 0;
        if (g->dither_pending) {
            g->cp[ncp].srcOffset = g->cp[ncp].dstOffset = 0;
            g->cp[ncp].size                             = VGPU_DITHER_W * 4;
            ncp++;
        }
        for (int i = 0; i < g->tex.n; i++) {
            g->cp[ncp].srcOffset = g->cp[ncp].dstOffset = g->tex.r[i].lo;
            g->cp[ncp].size                             = g->tex.r[i].hi - g->tex.r[i].lo;
            g->tex_bytes += g->cp[ncp].size;
            ncp++;
        }
        if (ncp)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[NV_GPU_B_TSTAGE].buf, g->vk.b[NV_GPU_B_TEX].buf, ncp, g->cp);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                g->vk.vkCmdCopyBuffer(cb, sl->rech[i].buf, sl->rec[i].buf, 1, &rc[i]);
        nv_gpu_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = nrows;
        pc[1] = g->nlods;
        pc[2] = VGPU_MIRROR / 4;
        pc[3] = 0;
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, nrows, chunks, 1);
        nv_gpu_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        for (int i = 0; i < g->down.n; i++) {
            g->cp[i].srcOffset = g->cp[i].dstOffset = g->down.r[i].lo;
            g->cp[i].size                           = g->down.r[i].hi - g->down.r[i].lo;
            g->down_bytes += g->cp[i].size;
        }
        g->cp[g->down.n].srcOffset = g->cp[g->down.n].dstOffset = VGPU_MIRROR;
        g->cp[g->down.n].size                                   = 16;
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[NV_GPU_B_VRAM].buf, g->vk.b[NV_GPU_B_VSTAGE].buf, g->down.n + 1, g->cp);
        nv_gpu_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->fence) != VK_SUCCESS)
            goto failed;
        g->vk.vkWaitForFences(g->vk.dev, 1, &sl->fence, VK_TRUE, UINT64_MAX);
    }
    g->dither_pending = 0;
    g->us_gpu += nv_gpu_now_us() - t0;
    g->batches++;
    g->gpu_tris += g->ntris;
    g->spans_total += g->nspans;

    t0 = nv_gpu_now_us();
    if (g->verify) {
        uint32_t before[4] = { voodoo->fbiChromaFail, voodoo->fbiZFuncFail, voodoo->fbiAFuncFail, voodoo->fbiPixelsOut };
        uint32_t resets    = voodoo->stats_reset;
        int      use_rec   = voodoo->use_recompiler;
        uint64_t bad       = 0;
        int      logged    = 0;

        voodoo->use_recompiler = 0;
        for (int i = 0; i < g->ntris; i++)
            voodoo_triangle(voodoo, &g->vparams[i], 0);
        voodoo->use_recompiler = use_rec;
        for (int i = 0; i < g->down.n; i++) {
            for (uint32_t a = g->down.r[i].lo; a < g->down.r[i].hi; a++) {
                if (stage[a] != voodoo->fb_mem[a]) {
                    bad++;
                    if (logged < 8 && (g->verify_bad_batches < 16)) {
                        logged++;
                        nv_gpu_log("Voodoo GPU verify: batch %llu byte %06X: GPU %02X, CPU %02X (fbzMode %08X fbzColorPath %08X alphaMode %08X textureMode %08X)\n",
                                   (unsigned long long) g->batches, a, stage[a], voodoo->fb_mem[a], g->tris[0].fbzMode,
                                   g->tris[0].fbzColorPath, g->tris[0].alphaMode, g->tris[0].textureMode[0]);
                    }
                }
            }
        }
        if ((resets == voodoo->stats_reset)
            && ((cnt[0] != voodoo->fbiChromaFail - before[0]) || (cnt[1] != voodoo->fbiZFuncFail - before[1])
                || (cnt[2] != voodoo->fbiAFuncFail - before[2]) || (cnt[3] != voodoo->fbiPixelsOut - before[3]))) {
            if (!g->verify_bad_counters++)
                nv_gpu_log("Voodoo GPU verify: counters differ: GPU %u/%u/%u/%u, CPU %u/%u/%u/%u (chroma/z/alpha fails, pixels out)\n",
                           cnt[0], cnt[1], cnt[2], cnt[3], voodoo->fbiChromaFail - before[0], voodoo->fbiZFuncFail - before[1],
                           voodoo->fbiAFuncFail - before[2], voodoo->fbiPixelsOut - before[3]);
        }
        g->verify_batches++;
        if (bad) {
            g->verify_bad_batches++;
            g->verify_bad_bytes += bad;
        }
        if (!(g->verify_batches & 1023))
            nv_gpu_log("Voodoo GPU verify: %llu batches, %llu differ (%llu bytes), counters differ in %llu\n",
                       (unsigned long long) g->verify_batches, (unsigned long long) g->verify_bad_batches,
                       (unsigned long long) g->verify_bad_bytes, (unsigned long long) g->verify_bad_counters);
    } else {
        for (int i = 0; i < g->down.n; i++)
            memcpy(voodoo->fb_mem + g->down.r[i].lo, stage + g->down.r[i].lo, g->down.r[i].hi - g->down.r[i].lo);
        voodoo->fbiChromaFail += cnt[0];
        voodoo->fbiZFuncFail += cnt[1];
        voodoo->fbiAFuncFail += cnt[2];
        voodoo->fbiPixelsOut += cnt[3];
        for (int i = 0; i < g->ntris; i++)
            vgpu_book(voodoo, g, &g->book[i]);
    }
    g->us_copy += nv_gpu_now_us() - t0;
    vgpu_reset_batch(g);
    return;

failed:
    /* draw the batch on the CPU */
    if (!g->reason[VGPU_R_SUBMIT]++)
        nv_gpu_log("Voodoo GPU: a batch drawn on the CPU: %s\n", vgpu_reason[VGPU_R_SUBMIT]);
    nv_gpu_vk_fallback(&g->vk, NV_GPU_FB_SUBMIT);
    /* the arena may not have what the slots say */
    for (int i = 0; i < 2 * TEX_CACHE_MAX; i++)
        g->tex_start[i] = VGPU_TEX_W;
    g->dither_pending = 1;
    g->cpu_tris += g->ntris;
    for (int i = 0; i < g->ntris; i++)
        voodoo_triangle(voodoo, &g->vparams[i], 0);
    vgpu_reset_batch(g);
}

/* A texture cache entry into its arena slot, if it is not there yet */
static int
vgpu_texture(voodoo_t *voodoo, vgpu_t *g, int tmu, int entry, uint32_t *base)
{
    texture_t *tc   = &voodoo->texture_cache[tmu][entry];
    int        slot = tmu * TEX_CACHE_MAX + entry;
    uint32_t   start;
    int        lvl;

    *base = VGPU_DITHER_W + (uint32_t) slot * VGPU_TEX_W;
    if (!tc->data)
        return 1;
    /* the levels it samples: lod_min .. lod_max (8.8, at most 8.0) */
    lvl = voodoo->gpu->o.tri.lod_min[tmu] >> 8;
    if ((lvl < 0) || (lvl > LOD_MAX))
        lvl = 0;
    start = texture_offset[lvl];
    if ((g->tex_gen[slot] == tc->gpu_gen) && (g->tex_start[slot] <= start))
        return 1;
    if (g->tex_gen[slot] != tc->gpu_gen)
        g->tex_start[slot] = VGPU_TEX_W;
    if (start < g->tex_start[slot]) {
        uint8_t *ts = (uint8_t *) g->vk.b[NV_GPU_B_TSTAGE].map;
        uint32_t lo = (*base + start) * 4;
        uint32_t hi = (*base + g->tex_start[slot]) * 4;

        memcpy(ts + lo, &tc->data[start], hi - lo);
        if (!vgpu_add(&g->tex, lo, hi))
            return 0;
        g->tex_start[slot] = start;
    }
    g->tex_gen[slot] = tc->gpu_gen;
    return 1;
}

void
voodoo_gpu_queue(voodoo_t *voodoo, const voodoo_params_t *cparams)
{
    vgpu_t             *g      = voodoo->gpu;
    voodoo_params_t    *params = (voodoo_params_t *) cparams;
    voodoo_gpu_setup_t *o      = &g->o;
    uint32_t            col_lo = 0xffffffff, col_hi = 0, aux_lo = 0xffffffff, aux_hi = 0;
    uint32_t            fbz      = params->fbzMode;
    int                 aux_used = !!(fbz & (FBZ_DEPTH_ENABLE | FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE));
    int                 col_down = !!(fbz & FBZ_RGB_WMASK);
    int                 aux_down = (fbz & FBZ_DEPTH_WMASK) && (fbz & (FBZ_DEPTH_ENABLE | FBZ_ALPHA_ENABLE));
    int                 aux_row_w;
    int                 maxx = 0;
    uint64_t            t0   = nv_gpu_now_us();

    if (!voodoo_gpu_setup(voodoo, params, o)) {
        vgpu_submit(voodoo, g);
        vgpu_cpu(voodoo, g, params, VGPU_R_MEM);
        return;
    }
    if ((o->nspans > VGPU_SPANS) || (o->nlods > VGPU_LODS_MAX)) {
        vgpu_submit(voodoo, g);
        vgpu_cpu(voodoo, g, params, VGPU_R_BIG);
        return;
    }
    aux_row_w = SLI_ENABLED ? params->row_width : (params->aux_tiled || voodoo->rush) ? params->aux_row_width : params->row_width;

    /* can its rows run side by side? */
    for (int s = 0; s < o->nspans; s++) {
        const voodoo_gpu_span_t *sp   = &o->spans[s];
        int                      minx = (sp->xs < sp->xe) ? sp->xs : sp->xe;
        int                      mx   = (sp->xs < sp->xe) ? sp->xe : sp->xs;
        int64_t                  row;
        uint32_t                 end;

        if ((minx < 0) || (mx > 4095)) {
            vgpu_submit(voodoo, g);
            vgpu_cpu(voodoo, g, params, VGPU_R_X);
            return;
        }
        if (mx > maxx)
            maxx = mx;
        /* colour */
        end = params->col_tiled ? ((mx >> 6) + 1) * 4096 : 2 * (mx + 1);
        if ((params->row_width <= 0) || (end > (uint32_t) params->row_width)) {
            vgpu_submit(voodoo, g);
            vgpu_cpu(voodoo, g, params, VGPU_R_ROWFIT);
            return;
        }
        row = vgpu_row(voodoo, params, sp->real_y, 0);
        if ((row != sp->fb_row) || (row + (params->col_tiled ? (mx >> 6) * 4096 + 128 : 2 * (mx + 1)) > voodoo->gpu_fb_alloc)) {
            vgpu_submit(voodoo, g);
            vgpu_cpu(voodoo, g, params, VGPU_R_WRAP);
            return;
        }
        if (sp->fb_row + (params->col_tiled ? (minx >> 6) * 4096 + 2 * (minx & 63) : 2 * minx) < col_lo)
            col_lo = sp->fb_row + (params->col_tiled ? (minx >> 6) * 4096 + 2 * (minx & 63) : 2 * minx);
        if (sp->fb_row + (params->col_tiled ? (mx >> 6) * 4096 + 128 : 2 * (mx + 1)) > col_hi)
            col_hi = sp->fb_row + (params->col_tiled ? (mx >> 6) * 4096 + 128 : 2 * (mx + 1));
        if (!aux_used)
            continue;
        /* depth / alpha */
        end = params->aux_tiled ? ((mx >> 6) + 1) * 4096 : 2 * (mx + 1);
        if ((aux_row_w <= 0) || (end > (uint32_t) aux_row_w)) {
            vgpu_submit(voodoo, g);
            vgpu_cpu(voodoo, g, params, VGPU_R_ROWFIT);
            return;
        }
        row = vgpu_row(voodoo, params, sp->real_y, 1);
        if ((row != sp->aux_row) || (row + (params->aux_tiled ? (mx >> 6) * 4096 + 128 : 2 * (mx + 1)) > voodoo->gpu_fb_alloc)) {
            vgpu_submit(voodoo, g);
            vgpu_cpu(voodoo, g, params, VGPU_R_WRAP);
            return;
        }
        if (sp->aux_row + (params->aux_tiled ? (minx >> 6) * 4096 + 2 * (minx & 63) : 2 * minx) < aux_lo)
            aux_lo = sp->aux_row + (params->aux_tiled ? (minx >> 6) * 4096 + 2 * (minx & 63) : 2 * minx);
        if (sp->aux_row + (params->aux_tiled ? (mx >> 6) * 4096 + 128 : 2 * (mx + 1)) > aux_hi)
            aux_hi = sp->aux_row + (params->aux_tiled ? (mx >> 6) * 4096 + 128 : 2 * (mx + 1));
    }
    if (o->nspans && aux_used && (col_lo < aux_hi) && (aux_lo < col_hi)) {
        vgpu_submit(voodoo, g);
        vgpu_cpu(voodoo, g, params, VGPU_R_ZCOL);
        return;
    }

    /* a batch holds one target, room, and no colour byte another's depth byte */
    if (g->ntris
        && ((g->ntris == VGPU_TRIS) || (g->nspans + o->nspans > VGPU_SPANS) || (g->nlods + o->nlods > VGPU_LODS_MAX)
            || (g->t_draw != params->draw_offset) || (g->t_aux != params->aux_offset) || (g->t_row != params->row_width)
            || (g->t_aux_row != params->aux_row_width) || (g->t_col_tiled != params->col_tiled)
            || (g->t_aux_tiled != params->aux_tiled) || ((col_lo < g->aux_hi) && (g->aux_lo < col_hi))
            || ((aux_lo < g->col_hi) && (g->col_lo < aux_hi))))
        vgpu_submit(voodoo, g);
    if (!g->ntris) {
        g->t_draw      = params->draw_offset;
        g->t_aux       = params->aux_offset;
        g->t_row       = params->row_width;
        g->t_aux_row   = params->aux_row_width;
        g->t_col_tiled = params->col_tiled;
        g->t_aux_tiled = params->aux_tiled;
    }

    /* textures */
    o->tri.tex_base[0] = o->tri.tex_base[1] = 0;
    if (o->nspans && (params->fbzColorPath & FBZCP_TEXTURE_ENABLED)) {
        if (!vgpu_texture(voodoo, g, 0, params->tex_entry[0], &o->tri.tex_base[0])
            || (voodoo->dual_tmus && !vgpu_texture(voodoo, g, 1, params->tex_entry[1], &o->tri.tex_base[1]))) {
            vgpu_submit(voodoo, g);
            vgpu_cpu(voodoo, g, params, VGPU_R_MEM);
            return;
        }
    }

    /* into the batch */
    {
        int              ti = g->ntris++;
        vgpu_tri_book_t *b  = &g->book[ti];

        g->tris[ti]     = o->tri;
        b->tex_entry[0] = params->tex_entry[0];
        b->tex_entry[1] = params->tex_entry[1];
        b->pixels       = o->pixels;
        b->texels       = o->texels;
        b->draw_offset  = params->draw_offset;
        b->first_span   = g->nspans;
        b->nspans       = o->nspans;
        g->vparams[ti] = *params;
        memcpy(&g->pool[g->nlods], o->lods, sizeof(uint32_t) * o->nlods);
        for (int s = 0; s < o->nspans; s++) {
            voodoo_gpu_span_t *sp   = &g->spans[g->nspans + s];
            int                minx = (o->spans[s].xs < o->spans[s].xe) ? o->spans[s].xs : o->spans[s].xe;
            int                mx   = (o->spans[s].xs < o->spans[s].xe) ? o->spans[s].xe : o->spans[s].xs;

            *sp = o->spans[s];
            sp->tri = ti;
            sp->lod_idx += g->nlods;
            if (!vgpu_span_ranges(&g->up, sp->fb_row, minx, mx, params->col_tiled)
                || (col_down && !vgpu_span_ranges(&g->down, sp->fb_row, minx, mx, params->col_tiled))
                || (aux_used && !vgpu_span_ranges(&g->up, sp->aux_row, minx, mx, params->aux_tiled))
                || (aux_down && !vgpu_span_ranges(&g->down, sp->aux_row, minx, mx, params->aux_tiled)))
                fatal("Voodoo GPU: out of memory\n");
        }
        g->nspans += o->nspans;
        g->nlods += o->nlods;
        if (maxx > g->maxx)
            g->maxx = maxx;
        if (col_lo < g->col_lo)
            g->col_lo = col_lo;
        if (col_hi > g->col_hi)
            g->col_hi = col_hi;
        if (aux_lo < g->aux_lo)
            g->aux_lo = aux_lo;
        if (aux_hi > g->aux_hi)
            g->aux_hi = aux_hi;
    }
    g->us_setup += nv_gpu_now_us() - t0;
}

void
voodoo_gpu_flush(voodoo_t *voodoo)
{
    if (voodoo->gpu)
        vgpu_submit(voodoo, voodoo->gpu);
}

void
voodoo_gpu_init(voodoo_t *voodoo)
{
    vgpu_t          *g;
    nv_gpu_vk_desc_t d;
    uint32_t         slots = voodoo->dual_tmus ? 2 * TEX_CACHE_MAX : TEX_CACHE_MAX;
    uint8_t         *ts;

    voodoo->gpu = NULL;
    if (voodoo->gpu_fb_alloc > VGPU_MIRROR) {
        pclog("Voodoo GPU: %u bytes of frame buffer, more than the lane mirrors; 3D stays on the CPU\n", voodoo->gpu_fb_alloc);
        return;
    }
    g = (vgpu_t *) calloc(1, sizeof(vgpu_t));
    if (!g)
        return;
    memset(&d, 0, sizeof(d));
    d.tag                       = "Voodoo GPU";
    d.app_name                  = "Beige 3dfx Voodoo";
    d.vram_size                 = VGPU_VRAM;
    d.tex_arena                 = (VGPU_DITHER_W + slots * VGPU_TEX_W) * 4;
    d.rec_size[NV_GPU_R_STATES] = sizeof(voodoo_gpu_tri_t) * VGPU_TRIS;
    d.rec_size[NV_GPU_R_TRIS]   = sizeof(voodoo_gpu_span_t) * VGPU_SPANS;
    d.rec_size[NV_GPU_R_SPANS]  = sizeof(uint32_t) * VGPU_POOL;
    d.rec_size[NV_GPU_R_ROWS]   = sizeof(uint32_t) * 2 * VGPU_ROWS;
    d.spv                       = (const uint32_t *) voodoo_gpu_spv;
    d.spv_size                  = sizeof(voodoo_gpu_spv);
    d.slots                     = 1;
    d.push_size                 = 16;
    d.vram                      = NULL;
    d.int64                     = 1;
    if (!nv_gpu_vk_open(&g->vk, &d)) {
        free(g);
        pclog("Voodoo GPU: no usable Vulkan device; 3D stays on the CPU\n");
        return;
    }
    g->tris  = (voodoo_gpu_tri_t *) g->vk.slot[0].rech[NV_GPU_R_STATES].map;
    g->spans = (voodoo_gpu_span_t *) g->vk.slot[0].rech[NV_GPU_R_TRIS].map;
    g->pool  = (uint32_t *) g->vk.slot[0].rech[NV_GPU_R_SPANS].map;
    g->rows  = (uint32_t *) g->vk.slot[0].rech[NV_GPU_R_ROWS].map;
    g->verify = getenv("VOODOO_GPU_VERIFY") && (*getenv("VOODOO_GPU_VERIFY") == '1');
    g->vparams = (voodoo_params_t *) malloc(sizeof(voodoo_params_t) * VGPU_TRIS);
    if (!g->vparams) {
        nv_gpu_vk_close(&g->vk);
        free(g);
        return;
    }
    for (int i = 0; i < 2 * TEX_CACHE_MAX; i++)
        g->tex_start[i] = VGPU_TEX_W;

    /* the dither tables, as the kernel reads them */
    ts = (uint8_t *) g->vk.b[NV_GPU_B_TSTAGE].map;
    memcpy(ts + 0, dither_rb, 4096);
    memcpy(ts + 4096, dither_g, 4096);
    memcpy(ts + 8192, dither_rb2x2, 1024);
    memcpy(ts + 9216, dither_g2x2, 1024);
    memcpy(ts + 10240, dithersub_rb, 4096);
    memcpy(ts + 14336, dithersub_g, 4096);
    memcpy(ts + 18432, dithersub_rb2x2, 1024);
    memcpy(ts + 19456, dithersub_g2x2, 1024);
    g->dither_pending = 1;

    vgpu_reset_batch(g);
    voodoo->gpu = g;
    nv_gpu_log("Voodoo GPU: 3D on the host GPU%s (frame buffer %u bytes, %u texture slots)\n",
               g->verify ? ", every batch checked against the CPU" : "", voodoo->gpu_fb_alloc, slots);
}

void
voodoo_gpu_close(voodoo_t *voodoo)
{
    vgpu_t *g = voodoo->gpu;

    if (!g)
        return;
    nv_gpu_log("Voodoo GPU: %llu triangles on the GPU in %llu batches (%llu spans), %llu on the CPU; %llu KB up, %llu KB down, %llu KB of textures\n",
               (unsigned long long) g->gpu_tris, (unsigned long long) g->batches, (unsigned long long) g->spans_total,
               (unsigned long long) g->cpu_tris, (unsigned long long) (g->up_bytes >> 10), (unsigned long long) (g->down_bytes >> 10),
               (unsigned long long) (g->tex_bytes >> 10));
    nv_gpu_log("Voodoo GPU: setup %llu us, GPU (submit to fence) %llu us, copy back %llu us\n", (unsigned long long) g->us_setup,
               (unsigned long long) g->us_gpu, (unsigned long long) g->us_copy);
    for (int i = 0; i < VGPU_R_COUNT; i++)
        if (g->reason[i])
            nv_gpu_log("Voodoo GPU: %llu on the CPU: %s\n", (unsigned long long) g->reason[i], vgpu_reason[i]);
    if (g->verify)
        nv_gpu_log("Voodoo GPU verify: %llu batches checked, %llu differ (%llu bytes), counters differ in %llu\n",
                   (unsigned long long) g->verify_batches, (unsigned long long) g->verify_bad_batches,
                   (unsigned long long) g->verify_bad_bytes, (unsigned long long) g->verify_bad_counters);
    nv_gpu_vk_fallbacks(&g->vk, 1);
    nv_gpu_vk_close(&g->vk);
    free(g->o.spans);
    free(g->o.lods);
    free(g->up.r);
    free(g->down.r);
    free(g->tex.r);
    free(g->cp);
    free(g->vparams);
    free(g);
    voodoo->gpu = NULL;
}

#endif
