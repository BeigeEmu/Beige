/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The host speed test's Vulkan part (hostspeed.h): batches like the
 *          3D cards' GPU lanes make -- a frame's rows up, a compute kernel
 *          over them (hostspeed_gpu.comp), the rows back, and the wait.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/hostspeed.h>

#ifdef HOSTSPEED_HAVE_VULKAN
#    include <beige/nv/nv_gpu_vk.h>
#    include <beige/hostspeed_gpu_spv.h>

#    define FRAME    (640 * 480 * 2)
#    define TEXTURE  (256 * 256 * 2)
#    define SAMPLES  5
#    define SAMPLE_US 50000

static int
batch(nv_gpu_vk_t *vk, uint32_t pass)
{
    nv_gpu_vk_slot_t        *s     = &vk->slot[0];
    VkCommandBufferBeginInfo bi    = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VkSubmitInfo             si    = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkBufferCopy             up    = { 0, 0, FRAME + TEXTURE };
    VkBufferCopy             down  = { 0, 0, FRAME };
    const uint32_t           pc[2] = { FRAME / 4, pass };

    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vk->vkBeginCommandBuffer(s->cb, &bi) != VK_SUCCESS)
        return 0;
    vk->vkCmdCopyBuffer(s->cb, vk->b[NV_GPU_B_VSTAGE].buf, vk->b[NV_GPU_B_VRAM].buf, 1, &up);
    nv_gpu_vk_barrier(vk, s->cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vk->vkCmdBindPipeline(s->cb, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipe);
    vk->vkCmdBindDescriptorSets(s->cb, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pl, 0, 1, &s->dset, 0, NULL);
    vk->vkCmdPushConstants(s->cb, vk->pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
    vk->vkCmdDispatch(s->cb, (pc[0] + 63) / 64, 1, 1);
    nv_gpu_vk_barrier(vk, s->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    vk->vkCmdCopyBuffer(s->cb, vk->b[NV_GPU_B_VRAM].buf, vk->b[NV_GPU_B_VSTAGE].buf, 1, &down);
    nv_gpu_vk_barrier(vk, s->cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    if (vk->vkEndCommandBuffer(s->cb) != VK_SUCCESS)
        return 0;
    si.commandBufferCount = 1;
    si.pCommandBuffers    = &s->cb;
    if (vk->vkQueueSubmit(vk->queue, 1, &si, s->fence) != VK_SUCCESS)
        return 0;
    if (vk->vkWaitForFences(vk->dev, 1, &s->fence, VK_TRUE, 2000000000ULL) != VK_SUCCESS)
        return 0;
    vk->vkResetFences(vk->dev, 1, &s->fence);
    return 1;
}

/* Batches per second, the best stretch; 0 when Vulkan cannot run them. */
double
hostspeed_gpu_test(void)
{
    static nv_gpu_vk_t vk;
    nv_gpu_vk_desc_t   d    = { 0 };
    double             best = 0.0;
    uint32_t           pass = 0;
    uint32_t           seed = 12345;
    uint32_t          *map;

    d.tag       = "Host speed test";
    d.app_name  = "Beige host speed test";
    d.vram_size = FRAME + TEXTURE;
    d.tex_arena = 65536;
    for (int i = 0; i < NV_GPU_R_COUNT; i++)
        d.rec_size[i] = 4096;
    d.spv      = (const uint32_t *) hostspeed_gpu_spv;
    d.spv_size = sizeof(hostspeed_gpu_spv);
    d.slots    = 1;
    if (!nv_gpu_vk_open(&vk, &d))
        return 0.0;

    map = (uint32_t *) vk.b[NV_GPU_B_VSTAGE].map;
    for (uint32_t i = 0; i < ((FRAME + TEXTURE) / 4); i++) {
        seed   = seed * 1103515245u + 12345u;
        map[i] = seed ^ (seed >> 16);
    }

    for (int s = -1; s < SAMPLES; s++) { /* the first wakes the GPU up */
        const uint64_t from = nv_gpu_now_us();
        uint64_t       took = 0;
        int            n    = 0;

        while (took < SAMPLE_US) {
            if (!batch(&vk, pass++)) {
                nv_gpu_vk_close(&vk);
                return 0.0;
            }
            n++;
            took = nv_gpu_now_us() - from;
        }
        if ((s >= 0) && (((double) n * 1e6 / (double) took) > best))
            best = (double) n * 1e6 / (double) took;
    }
    nv_gpu_vk_close(&vk);
    return best;
}
#else
double
hostspeed_gpu_test(void)
{
    return 0.0;
}
#endif
