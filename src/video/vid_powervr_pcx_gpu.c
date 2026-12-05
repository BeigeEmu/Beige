/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          PowerVR PCX2 -- the GPU lane.
 *
 *          With the card's gpu_raster option the tiles of a frame are
 *          drawn by a compute kernel on the host GPU
 *          (vid_powervr_pcx_gpu.comp) instead of the render threads: one
 *          workgroup per span (32 pixels of a row), one invocation per ISP
 *          cell, running pcxr_render_tiles()'s cell and TSP logic on
 *          integers so every pixel is the CPU's. pcxr_gpu_build() turns
 *          the prepared job into the kernel's records (planes, objects,
 *          tiles, each span and the expanded instruction schedule it runs
 *          with); a frame it cannot express goes to the render threads,
 *          and the reason is counted and logged.
 *
 *          Texture memory is mirrored on the GPU: the card marks the 4 KB
 *          pages it writes, each frame copies them into the staging
 *          buffer (the snapshot the frame is drawn from) and the next GPU
 *          frame uploads them. The kernel writes each span's pixels to an
 *          arena laid out as rgb[]; they are read back and copied into
 *          rgb[].
 *
 *          Vulkan is opened at run time through vid_powervr_pcx_vk.c (the
 *          PCX's own copy of the plumbing), so a host without it keeps
 *          the CPU path. PCX_3D_VERIFY=1 draws every GPU frame again on
 *          the CPU, serially, from the same snapshot and logs every pixel
 *          that differs.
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
#include "vid_powervr_pcx_render.h"
#include "vid_powervr_pcx_gpu.h"

#ifndef PCX_GPU_HAVE_VULKAN

extern void pclog(const char *fmt, ...);

pcx_gpu_t *
pcx_gpu_open(void)
{
    pclog("PowerVR GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return NULL;
}

void
pcx_gpu_close(pcx_gpu_t *g)
{
    (void) g;
}

void
pcx_gpu_snapshot(pcx_gpu_t *g, const uint8_t *tex, uint32_t *dirty)
{
    (void) g;
    (void) tex;
    (void) dirty;
}

int
pcx_gpu_draw(pcx_gpu_t *g, pcxr_job_t *job, pcxr_frame_t *f, uint32_t *rgb)
{
    (void) g;
    (void) job;
    (void) f;
    (void) rgb;
    return 0;
}

void
pcx_gpu_get_stats(const pcx_gpu_t *g, pcx_gpu_stats_t *s)
{
    (void) g;
    memset(s, 0, sizeof(*s));
}

#else

#    include <beige/vid_powervr_pcx_vk.h>
#    include <beige/powervr_pcx_gpu_spv.h>

/* Record capacities. A frame past one goes to the CPU. */
#    define CAP_PLANES  262144
#    define CAP_OBJECTS 131072
#    define CAP_TILES   65536
#    define CAP_SPANS   (PCXR_MAX_H * (PCXR_MAX_W / 32)) /* each on-screen span once */
#    define CAP_SCHED   (4u << 20)

#    define FB_SUBMIT PCXR_GPU_REASONS /* vkQueueSubmit failed */
#    define FB_COUNT  (PCXR_GPU_REASONS + 1)

struct pcx_gpu_t {
    pcx_vk_t vk;
    const char *capture;          /* PCX_GPU_CAPTURE: directory for frames */
    uint32_t    capture_every, capture_left, capture_seen;
    uint32_t    pending[PCX_GPU_PAGES / 32]; /* snapshot pages not uploaded yet */
    int         verify;
    uint32_t   *verify_rgb;
    uint64_t    frames, empty, spans, fallbacks;
    uint64_t    fb[FB_COUNT];
    uint64_t    up_bytes, us_build, us_gpu, us_copy;
    uint64_t    verified, bad_frames, bad_pixels;
};

static const char *
gpu_reason(int why)
{
    return (why == FB_SUBMIT) ? "submit failed" : pcxr_gpu_reason(why);
}

pcx_gpu_t *
pcx_gpu_open(void)
{
    pcx_gpu_t             *g = (pcx_gpu_t *) calloc(1, sizeof(pcx_gpu_t));
    const pcx_vk_desc_t d = {
        .tag       = "PowerVR GPU",
        .app_name  = "Beige PowerVR PCX2",
        .vram_size = PCX_GPU_TEX_BYTES,
        .tex_arena = PCXR_MAX_W * PCXR_MAX_H * 4,
        .rec_size  = { (VkDeviceSize) CAP_SCHED * 4, (VkDeviceSize) CAP_PLANES * sizeof(pcxr_gpu_plane_t),
                       (VkDeviceSize) CAP_SPANS * sizeof(pcxr_gpu_span_t),
                       (VkDeviceSize) CAP_TILES * sizeof(pcxr_gpu_tile_t) + (VkDeviceSize) CAP_OBJECTS * sizeof(pcxr_gpu_object_t) },
        .spv       = (const uint32_t *) pcx_gpu_spv,
        .spv_size  = sizeof(pcx_gpu_spv),
        .queries   = 0,
        .slots     = 1,
        .push_size = 8,
        .vram      = NULL
    };
    const char *env = getenv("PCX_3D_VERIFY");

    if (!g || !pcx_vk_open(&g->vk, &d)) {
        free(g);
        pcx_vk_log("PowerVR GPU: no usable Vulkan device, 3D stays on the CPU\n");
        return NULL;
    }
    g->verify = env && (*env == '1');
    if ((g->capture = getenv("PCX_GPU_CAPTURE")) && *g->capture) {
        const char *e = getenv("PCX_GPU_CAPTURE_EVERY"), *n = getenv("PCX_GPU_CAPTURE_N");

        g->capture_every = e ? (uint32_t) strtoul(e, NULL, 0) : 100;
        g->capture_left  = n ? (uint32_t) strtoul(n, NULL, 0) : 8;
        if (!g->capture_every)
            g->capture_every = 1;
    } else
        g->capture = NULL;
    if (g->verify && !(g->verify_rgb = (uint32_t *) malloc(PCXR_MAX_W * PCXR_MAX_H * sizeof(uint32_t))))
        g->verify = 0;
    pcx_vk_log("PowerVR GPU: 3D on the host GPU%s\n", g->verify ? ", every frame checked against the CPU (PCX_3D_VERIFY)" : "");
    return g;
}

void
pcx_gpu_get_stats(const pcx_gpu_t *g, pcx_gpu_stats_t *s)
{
    memset(s, 0, sizeof(*s));
    if (!g)
        return;
    s->frames     = g->frames;
    s->empty      = g->empty;
    s->spans      = g->spans;
    s->fallbacks  = g->fallbacks;
    s->verified   = g->verified;
    s->bad_frames = g->bad_frames;
    s->bad_pixels = g->bad_pixels;
}

void
pcx_gpu_close(pcx_gpu_t *g)
{
    if (!g)
        return;
    pcx_vk_log("PowerVR GPU: %llu frames on the GPU (%llu with nothing on the screen, %llu spans), %llu left to the CPU; "
               "%llu KB of textures up; build %llu us, GPU %llu us, copy %llu us\n",
               (unsigned long long) g->frames, (unsigned long long) g->empty, (unsigned long long) g->spans,
               (unsigned long long) g->fallbacks, (unsigned long long) (g->up_bytes >> 10), (unsigned long long) g->us_build,
               (unsigned long long) g->us_gpu, (unsigned long long) g->us_copy);
    for (int i = 0; i < FB_COUNT; i++)
        if (g->fb[i])
            pcx_vk_log("PowerVR GPU: %llu frames left to the CPU: %s\n", (unsigned long long) g->fb[i], gpu_reason(i));
    if (g->verify)
        pcx_vk_log("PowerVR GPU: verify: %llu frames checked, %llu differed (%llu pixels)\n", (unsigned long long) g->verified,
                   (unsigned long long) g->bad_frames, (unsigned long long) g->bad_pixels);
    pcx_vk_close(&g->vk);
    free(g->verify_rgb);
    free(g);
}

void
pcx_gpu_snapshot(pcx_gpu_t *g, const uint8_t *tex, uint32_t *dirty)
{
    uint8_t *stage = (uint8_t *) g->vk.b[PCX_VK_B_VSTAGE].map;

    for (int w = 0; w < PCX_GPU_PAGES / 32; w++) {
        uint32_t m = dirty[w];

        if (!m)
            continue;
        dirty[w] = 0;
        g->pending[w] |= m;
        while (m) {
            int      b   = __builtin_ctz(m);
            uint32_t off = (uint32_t) (w * 32 + b) << PCX_GPU_PAGE_SHIFT;

            memcpy(stage + off, tex + off, 1u << PCX_GPU_PAGE_SHIFT);
            m &= m - 1;
        }
    }
}

/* PCX_GPU_CAPTURE=<dir>: every PCX_GPU_CAPTURE_EVERY-th frame (100), up
   to PCX_GPU_CAPTURE_N (8), is written to <dir>/pcxgpu_NNNNNN.bin as the
   frame's inputs and texture snapshot, for the replay test
   (tests/video/powervr_pcx_gpu_test.c, which documents the format). */
static void
gpu_capture(pcx_gpu_t *g, const pcxr_frame_t *f)
{
    char      fn[1024];
    FILE     *fp;
    uint32_t  hdr[12];
    uint32_t  n = g->capture_seen++;

    if (!g->capture_left || (n % g->capture_every))
        return;
    g->capture_left--;
    snprintf(fn, sizeof(fn), "%s/pcxgpu_%06u.bin", g->capture, n);
    if (!(fp = fopen(fn, "wb"))) {
        pcx_vk_log("PowerVR GPU: cannot write %s\n", fn);
        return;
    }
    memcpy(hdr, "PCXGPU02", 8);
    hdr[2]  = f->isp_words;
    hdr[3]  = PCX_GPU_TEX_BYTES / 4;
    hdr[4]  = f->object_offset;
    hdr[5]  = f->fog_shift;
    hdr[6]  = f->fog_colour;
    hdr[7]  = f->camera;
    hdr[8]  = f->xclip;
    hdr[9]  = f->bilinear;
    hdr[10] = f->fastfog;
    hdr[11] = f->flags;
    fwrite(hdr, sizeof(hdr), 1, fp);
    fwrite(f->fog_table, 4, 128, fp);
    fwrite(f->isp, 4, f->isp_words, fp);
    fwrite(g->vk.b[PCX_VK_B_VSTAGE].map, 1, PCX_GPU_TEX_BYTES, fp);
    /* the tile list copied from physical memory, if any */
    hdr[0] = f->obj ? f->obj_words : 0;
    fwrite(hdr, 4, 1, fp);
    if (f->obj)
        fwrite(f->obj, 4, f->obj_words, fp);
    fclose(fp);
    pcx_vk_log("PowerVR GPU: frame %u captured in %s\n", n, fn);
}

static void
gpu_fallback(pcx_gpu_t *g, int why)
{
    if (!g->fb[why]++)
        pcx_vk_log("PowerVR GPU: a frame left to the CPU: %s (logged once per reason)\n", gpu_reason(why));
    g->fallbacks++;
}

/* The GPU's frame against the CPU's, drawn serially from the same
   texture snapshot. */
static void
gpu_verify(pcx_gpu_t *g, pcxr_job_t *job, pcxr_frame_t *f, const uint32_t *rgb)
{
    const uint32_t *tex = f->tex;
    uint32_t        bad = 0;

    memset(g->verify_rgb, 0, PCXR_MAX_W * PCXR_MAX_H * sizeof(uint32_t));
    f->tex = (const uint32_t *) g->vk.b[PCX_VK_B_VSTAGE].map;
    pcxr_render_tiles(job, g->verify_rgb, 0, 1);
    f->tex = tex;
    g->verified++;
    if (!memcmp(g->verify_rgb, rgb, PCXR_MAX_W * PCXR_MAX_H * sizeof(uint32_t)))
        return;
    for (uint32_t i = 0; i < PCXR_MAX_W * PCXR_MAX_H; i++) {
        if (g->verify_rgb[i] == rgb[i])
            continue;
        if ((bad++ < 8) && (g->bad_frames < 16))
            pcx_vk_log("PowerVR GPU: verify: frame %llu (%d,%d) GPU %08X CPU %08X\n", (unsigned long long) g->verified,
                       (int) (i % PCXR_MAX_W), (int) (i / PCXR_MAX_W), rgb[i], g->verify_rgb[i]);
    }
    g->bad_frames++;
    g->bad_pixels += bad;
    if (g->bad_frames <= 16)
        pcx_vk_log("PowerVR GPU: verify: frame %llu: %u pixels differ\n", (unsigned long long) g->verified, bad);
}

int
pcx_gpu_draw(pcx_gpu_t *g, pcxr_job_t *job, pcxr_frame_t *f, uint32_t *rgb)
{
    pcx_vk_slot_t *sl = &g->vk.slot[0];
    VkCommandBuffer   cb = sl->cb;
    pcxr_gpu_rec_t    r;
    VkBufferCopy      up[PCX_GPU_PAGES];
    uint32_t          nup = 0, pc[2], y0 = PCXR_MAX_H, y1 = 0;
    uint64_t          t0  = pcx_vk_now_us(), t1;
    const uint8_t    *out;
    int               why;

    if (g->capture)
        gpu_capture(g, f);
    memset(&r, 0, sizeof(r));
    r.sched       = (uint32_t *) sl->rech[PCX_VK_R_STATES].map;
    r.planes      = (pcxr_gpu_plane_t *) sl->rech[PCX_VK_R_TRIS].map;
    r.spans       = (pcxr_gpu_span_t *) sl->rech[PCX_VK_R_SPANS].map;
    r.tiles       = (pcxr_gpu_tile_t *) sl->rech[PCX_VK_R_ROWS].map;
    r.objects     = (pcxr_gpu_object_t *) (r.tiles + CAP_TILES); /* the objects follow the tiles */
    r.cap_sched   = CAP_SCHED;
    r.cap_planes  = CAP_PLANES;
    r.cap_spans   = CAP_SPANS;
    r.cap_tiles   = CAP_TILES;
    r.cap_objects = CAP_OBJECTS;
    why           = pcxr_gpu_build(job, &r);
    if (why == PCXR_GPU_EMPTY) {
        /* nothing on the screen: the CPU would write nothing either */
        g->frames++;
        g->empty++;
        return 1;
    }
    if (why != PCXR_GPU_OK) {
        gpu_fallback(g, why);
        return 0;
    }
    for (uint32_t i = 0; i < r.n_spans; i++) {
        y0 = (r.spans[i].y < y0) ? r.spans[i].y : y0;
        y1 = (r.spans[i].y > y1) ? r.spans[i].y : y1;
    }

    /* the snapshot's pages not on the GPU yet, in runs */
    for (uint32_t p = 0; p < PCX_GPU_PAGES;) {
        uint32_t q;

        if (!(g->pending[p >> 5] & (1u << (p & 31)))) {
            p++;
            continue;
        }
        for (q = p + 1; (q < PCX_GPU_PAGES) && (g->pending[q >> 5] & (1u << (q & 31))); q++)
            ;
        up[nup].srcOffset = up[nup].dstOffset = (VkDeviceSize) p << PCX_GPU_PAGE_SHIFT;
        up[nup].size                          = (VkDeviceSize) (q - p) << PCX_GPU_PAGE_SHIFT;
        g->up_bytes += up[nup].size;
        nup++;
        p = q;
    }
    t1 = pcx_vk_now_us();
    g->us_build += t1 - t0;

    {
        const VkDeviceSize       ob    = (VkDeviceSize) CAP_TILES * sizeof(pcxr_gpu_tile_t);
        VkCommandBufferBeginInfo bi    = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si    = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        const VkBufferCopy       rc[5] = {
            { 0, 0, (VkDeviceSize) r.n_sched * 4 },
            { 0, 0, (VkDeviceSize) r.n_planes * sizeof(pcxr_gpu_plane_t) },
            { 0, 0, (VkDeviceSize) r.n_spans * sizeof(pcxr_gpu_span_t) },
            { 0, 0, (VkDeviceSize) r.n_tiles * sizeof(pcxr_gpu_tile_t) },
            { ob, ob, (VkDeviceSize) r.n_objects * sizeof(pcxr_gpu_object_t) }
        };
        const VkBufferCopy       down = { (VkDeviceSize) y0 * PCXR_MAX_W * 4, (VkDeviceSize) y0 * PCXR_MAX_W * 4,
                                          (VkDeviceSize) (y1 - y0 + 1) * PCXR_MAX_W * 4 };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        if (nup)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[PCX_VK_B_VSTAGE].buf, g->vk.b[PCX_VK_B_VRAM].buf, nup, up);
        for (int i = 0; i < 5; i++) {
            int rec = (i < 4) ? i : PCX_VK_R_ROWS;
            if (rc[i].size)
                g->vk.vkCmdCopyBuffer(cb, sl->rech[rec].buf, sl->rec[rec].buf, 1, &rc[i]);
        }
        pcx_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = r.n_spans;
        pc[1] = CAP_TILES; /* where the objects start in their record, in 16-byte units */
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, r.n_spans, 1, 1);
        pcx_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        g->vk.vkCmdCopyBuffer(cb, g->vk.b[PCX_VK_B_TEX].buf, g->vk.b[PCX_VK_B_TSTAGE].buf, 1, &down);
        pcx_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->fence) != VK_SUCCESS) {
            gpu_fallback(g, FB_SUBMIT);
            return 0;
        }
    }
    memset(g->pending, 0, sizeof(g->pending));
    g->vk.vkWaitForFences(g->vk.dev, 1, &sl->fence, VK_TRUE, UINT64_MAX);
    t0 = pcx_vk_now_us();
    g->us_gpu += t0 - t1;

    out = (const uint8_t *) g->vk.b[PCX_VK_B_TSTAGE].map;
    for (uint32_t i = 0; i < r.n_spans; i++) {
        uint32_t o = r.spans[i].y * PCXR_MAX_W + r.spans[i].x;

        memcpy(&rgb[o], out + (size_t) o * 4, 32 * sizeof(uint32_t));
    }
    g->us_copy += pcx_vk_now_us() - t0;
    g->frames++;
    g->spans += r.n_spans;
    if (g->verify)
        gpu_verify(g, job, f, rgb);
    return 1;
}

#endif
