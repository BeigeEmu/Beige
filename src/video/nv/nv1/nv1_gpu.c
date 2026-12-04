/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NVIDIA NV1 -- the GPU lane ("Draw 3D on the host GPU").
 *
 *          nv1_engine.c batches the triangles and texel cells the NV1
 *          draws as spans of pixels (the coverage, in doubles, stays on
 *          the CPU); a flush hands a batch here, and a Vulkan compute
 *          kernel (nv1_gpu.comp) runs the per-pixel stage on it: one
 *          invocation per pixel, walking its row's spans in order. The
 *          Vulkan plumbing is the NVIDIA lanes' (nv_gpu_vk.c), opened at
 *          run time, so a host without Vulkan only logs that the lane is
 *          off.
 *
 *          A batch is drawn synchronously: its VRAM rows go up from the
 *          emulated VRAM, the kernel runs, the rows come back, and only
 *          then does the engine go on. The NV1's drawing is interleaved
 *          with the CPU's own VRAM accesses too finely for batches in
 *          flight to pay for the bookkeeping.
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
#include <beige/plat_unused.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>

#include "nv1.h"

#ifndef NV1_GPU_HAVE_VULKAN

struct nv1_gpu_t *
nv1_gpu_init(UNUSED(uint32_t vram_size))
{
    pclog("NV1 GPU: built without Vulkan headers, drawing stays on the CPU\n");
    return NULL;
}

void
nv1_gpu_close(UNUSED(struct nv1_gpu_t *g))
{
}

int
nv1_gpu_draw(UNUSED(struct nv1_gpu_t *g), UNUSED(const nv1_gpu_state_t *st), UNUSED(int nst),
             UNUSED(const nv1_gpu_prim_t *pr), UNUSED(int npr), UNUSED(const nv1_gpu_span_t *sp), UNUSED(int nsp),
             UNUSED(const uint8_t *src), UNUSED(uint8_t *dst), UNUSED(const uint32_t *lo), UNUSED(const uint32_t *hi),
             UNUSED(int nr), int *why)
{
    *why = 0;
    return 0;
}

#else

#    include <beige/nv/nv_gpu_vk.h>
#    include <beige/nv/nv1_gpu_spv.h>

_Static_assert(sizeof(nv1_gpu_state_t) == 21 * 4, "nv1_gpu_state_t layout");
_Static_assert(sizeof(nv1_gpu_prim_t) == 8 * 4, "nv1_gpu_prim_t layout");
_Static_assert(sizeof(nv1_gpu_span_t) == 4 * 4, "nv1_gpu_span_t layout");

typedef struct {
    uint32_t first, count;
} nv1_gpu_row_t;

typedef struct nv1_gpu_t {
    nv_gpu_vk_t vk;
    uint32_t    vram_size;
    uint32_t    row_count[NV1_GPU_ROWS], row_first[NV1_GPU_ROWS];
    uint64_t    batches, spans, rows, bytes, us_up, us_wait, us_down;
    uint64_t    ts_ns[3];
} nv1_gpu_t;

struct nv1_gpu_t *
nv1_gpu_init(uint32_t vram_size)
{
    nv1_gpu_t             *g = (nv1_gpu_t *) calloc(1, sizeof(nv1_gpu_t));
    const nv_gpu_vk_desc_t d = {
        .tag       = "NV1 GPU",
        .app_name  = "Beige NVIDIA NV1",
        .vram_size = vram_size,
        .tex_arena = 4096,
        .rec_size  = { sizeof(nv1_gpu_state_t) * NV1_GPU_STATES, sizeof(nv1_gpu_prim_t) * NV1_GPU_PRIMS,
                       sizeof(nv1_gpu_span_t) * NV1_GPU_SPANS, sizeof(nv1_gpu_row_t) * NV1_GPU_ROWS },
        .spv       = (const uint32_t *) nv1_gpu_spv,
        .spv_size  = sizeof(nv1_gpu_spv),
        .queries   = 4,
        .slots     = 1,
        .push_size = 12,
        .vram      = NULL
    };

    if (!g || !nv_gpu_vk_open(&g->vk, &d)) {
        free(g);
        return NULL;
    }
    g->vram_size = vram_size;
    nv_gpu_log("NV1 GPU: triangles and texels drawn on the host GPU\n");
    return g;
}

void
nv1_gpu_close(struct nv1_gpu_t *g)
{
    if (!g)
        return;
    nv_gpu_log("NV1 GPU: %llu batches, %llu spans in %llu rows, %llu KB each way; host: up %llu us, waiting %llu us, down %llu us\n",
               (unsigned long long) g->batches, (unsigned long long) g->spans, (unsigned long long) g->rows,
               (unsigned long long) (g->bytes >> 10), (unsigned long long) g->us_up, (unsigned long long) g->us_wait,
               (unsigned long long) g->us_down);
    nv_gpu_log("NV1 GPU: on the GPU: uploads %llu us, kernel %llu us, download %llu us\n", (unsigned long long) (g->ts_ns[0] / 1000),
               (unsigned long long) (g->ts_ns[1] / 1000), (unsigned long long) (g->ts_ns[2] / 1000));
    nv_gpu_vk_fallbacks(&g->vk, 1);
    nv_gpu_vk_close(&g->vk);
    free(g);
}

int
nv1_gpu_draw(struct nv1_gpu_t *g, const nv1_gpu_state_t *st, int nst, const nv1_gpu_prim_t *pr, int npr,
             const nv1_gpu_span_t *sp, int nsp, const uint8_t *src, uint8_t *dst, const uint32_t *lo, const uint32_t *hi,
             int nr, int *why)
{
    nv_gpu_vk_slot_t *sl = &g->vk.slot[0];
    VkCommandBuffer   cb = sl->cb;
    uint8_t          *stage = (uint8_t *) g->vk.b[NV_GPU_B_VSTAGE].map;
    nv1_gpu_span_t   *gsp;
    nv1_gpu_row_t    *gr;
    VkBufferCopy      vr[4];
    uint32_t          nrows = 0, at = 0, pc[3];
    int               xmax  = 0, chunks;
    uint64_t          t0, t1;

    *why = NV_GPU_FB_NOROWS;
    if (!nsp || !nr || (nst > NV1_GPU_STATES) || (npr > NV1_GPU_PRIMS) || (nsp > NV1_GPU_SPANS) || (nr > 4))
        goto fallback;
    for (int i = 0; i < nr; i++) {
        if ((hi[i] > g->vram_size) || (lo[i] >= hi[i])) {
            *why = NV_GPU_FB_PASTVRAM;
            goto fallback;
        }
    }

    t0 = nv_gpu_now_us();
    memcpy(sl->rech[NV_GPU_R_STATES].map, st, sizeof(nv1_gpu_state_t) * nst);
    memcpy(sl->rech[NV_GPU_R_TRIS].map, pr, sizeof(nv1_gpu_prim_t) * npr);
    gsp = (nv1_gpu_span_t *) sl->rech[NV_GPU_R_SPANS].map;
    gr  = (nv1_gpu_row_t *) sl->rech[NV_GPU_R_ROWS].map;

    /* the spans grouped by row, each row in submission order */
    memset(g->row_count, 0, sizeof(g->row_count));
    for (int i = 0; i < nsp; i++)
        g->row_count[sp[i].y & (NV1_GPU_ROWS - 1)]++;
    for (int y = 0; y < NV1_GPU_ROWS; y++) {
        g->row_first[y] = at;
        if (g->row_count[y]) {
            gr[nrows].first = at;
            gr[nrows].count = g->row_count[y];
            nrows++;
        }
        at += g->row_count[y];
    }
    for (int i = 0; i < nsp; i++) {
        gsp[g->row_first[sp[i].y & (NV1_GPU_ROWS - 1)]++] = sp[i];
        if (sp[i].x1 > xmax)
            xmax = sp[i].x1;
    }
    chunks = (xmax + 63) / 64;
    if (!nrows || (chunks <= 0))
        goto fallback;

    for (int i = 0; i < nr; i++) {
        memcpy(stage + lo[i], src + lo[i], hi[i] - lo[i]);
        vr[i].srcOffset = vr[i].dstOffset = lo[i];
        vr[i].size                        = hi[i] - lo[i];
        g->bytes += hi[i] - lo[i];
    }
    t1 = nv_gpu_now_us();
    g->us_up += t1 - t0;

    {
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             rc[4] = {
            { 0, 0, sizeof(nv1_gpu_state_t) * nst },
            { 0, 0, sizeof(nv1_gpu_prim_t) * npr },
            { 0, 0, sizeof(nv1_gpu_span_t) * nsp },
            { 0, 0, sizeof(nv1_gpu_row_t) * nrows }
        };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        if (sl->qpool) {
            g->vk.vkCmdResetQueryPool(cb, sl->qpool, 0, 4);
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, sl->qpool, 0);
        }
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[NV_GPU_B_VSTAGE].buf, g->vk.b[NV_GPU_B_VRAM].buf, nr, vr);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                g->vk.vkCmdCopyBuffer(cb, sl->rech[i].buf, sl->rec[i].buf, 1, &rc[i]);
        nv_gpu_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        if (sl->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, sl->qpool, 1);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = nrows;
        pc[1] = 0;
        pc[2] = g->vram_size - 1;
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, nrows, chunks, 1);
        nv_gpu_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        if (sl->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, sl->qpool, 2);
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[NV_GPU_B_VRAM].buf, g->vk.b[NV_GPU_B_VSTAGE].buf, nr, vr);
        if (sl->qpool)
            g->vk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, sl->qpool, 3);
        nv_gpu_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->fence) != VK_SUCCESS) {
            *why = NV_GPU_FB_SUBMIT;
            goto fallback;
        }
    }
    g->vk.vkWaitForFences(g->vk.dev, 1, &sl->fence, VK_TRUE, UINT64_MAX);
    t0 = nv_gpu_now_us();
    g->us_wait += t0 - t1;
    if (sl->qpool) {
        uint64_t ts[4];

        if (g->vk.vkGetQueryPoolResults(g->vk.dev, sl->qpool, 0, 4, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT)
            == VK_SUCCESS) {
            for (int i = 0; i < 3; i++)
                g->ts_ns[i] += (uint64_t) ((double) (ts[i + 1] - ts[i]) * g->vk.ts_period);
        }
    }
    for (int i = 0; i < nr; i++)
        memcpy(dst + lo[i], stage + lo[i], hi[i] - lo[i]);
    g->us_down += nv_gpu_now_us() - t0;
    g->batches++;
    g->spans += nsp;
    g->rows += nrows;
    return 1;

fallback:
    nv_gpu_vk_fallback(&g->vk, *why);
    return 0;
}

#endif
