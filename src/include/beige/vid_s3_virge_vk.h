/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          S3 ViRGE GPU lane -- its own Vulkan plumbing
 *          (vid_s3_virge_vk.c), used by vid_s3_virge.c alone. A copy of
 *          the NVIDIA lanes' nv_gpu_vk.c/.h, kept apart so that a change
 *          to either needs no tests of the other's cards.
 *
 *          Vulkan is opened at run time (no link), and one compute
 *          pipeline is made from a lane's SPIR-V: six storage buffers --
 *          a device-local mirror of VRAM, the texture arena, then a
 *          slot's four record buffers -- and an 8-byte push constant.
 *          Each slot (a batch in flight; nslots of them, VIRGE_VK_SLOTS at
 *          most) has its records (device-local, with host-visible
 *          staging), its descriptor set, command buffer and fence, and a
 *          timestamp query pool when asked for.
 *
 *          VRAM rows go in and out through a host-visible buffer the size
 *          of VRAM. With VK_EXT_external_memory_host that buffer is VRAM
 *          itself: svga.vram moves to a block aligned for the import, so
 *          the GPU copies rows straight from and into it (vram_import)
 *          and the lanes copy nothing on the CPU.
 *
 *          virge_vk_log() is pclog that also goes to a telemetry file in
 *          the VM folder (virge-gpu-telemetry.log) when VIRGE_VK_TELEMETRY is
 *          set: the host, every Vulkan device, what the lane got, its
 *          statistics and why batches went to the CPU (VIRGE_VK_FB_*), so
 *          a tester's report needs no log switches. Only built with
 *          Vulkan headers (VIRGE_GPU_HAVE_VULKAN).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef BEIGE_VIRGE_VK_H
#define BEIGE_VIRGE_VK_H

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define VIRGE_VK_FNS(X)                           \
    X(vkEnumeratePhysicalDevices)               \
    X(vkGetPhysicalDeviceProperties)            \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceMemoryProperties)      \
    X(vkCreateDevice)                           \
    X(vkGetDeviceQueue)                         \
    X(vkCreateBuffer)                           \
    X(vkGetBufferMemoryRequirements)            \
    X(vkAllocateMemory)                         \
    X(vkBindBufferMemory)                       \
    X(vkMapMemory)                              \
    X(vkCreateDescriptorSetLayout)              \
    X(vkCreatePipelineLayout)                   \
    X(vkCreateShaderModule)                     \
    X(vkCreateComputePipelines)                 \
    X(vkDestroyShaderModule)                    \
    X(vkCreateDescriptorPool)                   \
    X(vkAllocateDescriptorSets)                 \
    X(vkUpdateDescriptorSets)                   \
    X(vkCreateCommandPool)                      \
    X(vkAllocateCommandBuffers)                 \
    X(vkCreateFence)                            \
    X(vkBeginCommandBuffer)                     \
    X(vkCmdBindPipeline)                        \
    X(vkCmdBindDescriptorSets)                  \
    X(vkCmdPushConstants)                       \
    X(vkCmdDispatch)                            \
    X(vkCmdPipelineBarrier)                     \
    X(vkCmdCopyBuffer)                          \
    X(vkEndCommandBuffer)                       \
    X(vkQueueSubmit)                            \
    X(vkWaitForFences)                          \
    X(vkResetFences)                            \
    X(vkResetCommandBuffer)                     \
    X(vkDeviceWaitIdle)                         \
    X(vkDestroyFence)                           \
    X(vkDestroyCommandPool)                     \
    X(vkDestroyDescriptorPool)                  \
    X(vkDestroyPipeline)                        \
    X(vkDestroyPipelineLayout)                  \
    X(vkDestroyDescriptorSetLayout)             \
    X(vkDestroyBuffer)                          \
    X(vkFreeMemory)                             \
    X(vkDestroyDevice)                          \
    X(vkDestroyInstance)                        \
    X(vkCreateQueryPool)                        \
    X(vkDestroyQueryPool)                       \
    X(vkCmdResetQueryPool)                      \
    X(vkCmdWriteTimestamp)                      \
    X(vkGetQueryPoolResults)                        X(vkEnumerateDeviceExtensionProperties)         X(vkGetPhysicalDeviceProperties2)               X(vkGetDeviceProcAddr) X(vkGetPhysicalDeviceFeatures)

typedef struct {
    VkBuffer       buf;
    VkDeviceMemory mem;
    void          *map; /* host-visible ones */
    VkDeviceSize   size;
    int            cached; /* host-visible and cached: quick for the CPU to read */
} virge_vk_buf_t;

enum {
    VIRGE_VK_B_VRAM,   /* bindings 0-1, device-local: a mirror of VRAM */
    VIRGE_VK_B_TEX,    /* the texture arena */
    VIRGE_VK_B_VSTAGE, /* host-visible: VRAM rows in and out (VRAM itself with vram_import) */
    VIRGE_VK_B_TSTAGE, /* textures in */
    VIRGE_VK_B_COUNT
};

/* A batch's records, bindings 2-5: states, triangles, spans, rows */
enum {
    VIRGE_VK_R_STATES,
    VIRGE_VK_R_TRIS,
    VIRGE_VK_R_SPANS,
    VIRGE_VK_R_ROWS,
    VIRGE_VK_R_COUNT
};

/* Why a lane left a batch to the CPU */
enum {
    VIRGE_VK_FB_NOREGION,     /* no rows to draw into */
    VIRGE_VK_FB_PASTVRAM,     /* rows past the end of VRAM */
    VIRGE_VK_FB_ARENA,        /* its textures do not fit the arena */
    VIRGE_VK_FB_NOROWS,       /* no spans */
    VIRGE_VK_FB_SUBMIT,       /* vkQueueSubmit failed */
    VIRGE_VK_FB_TEXODD,       /* (NV3) a texture at an odd address */
    VIRGE_VK_FB_ALIAS_WAIT,   /* (NV4) rows alias, the serial kernel not compiled yet */
    VIRGE_VK_FB_ALIAS_PIECES, /* (NV4) rows alias over too many pieces or past VRAM */
    VIRGE_VK_FB_ALIAS_TEX,    /* (NV4) rows alias and a texture reads bytes the batch writes */
    VIRGE_VK_FB_ALIAS_ZCOL,   /* (NV4) rows alias and a state's color and depth bytes meet */
    VIRGE_VK_FB_COUNT
};

/* Batches in flight: at most VIRGE_VK_SLOTS, VIRGE_VK_SLOTS_DEFAULT unless
   the lane or VIRGE_VK_SLOTS in the environment says otherwise */
#define VIRGE_VK_SLOTS         8
#define VIRGE_VK_SLOTS_DEFAULT 4

typedef struct {
    virge_vk_buf_t    rec[VIRGE_VK_R_COUNT];  /* device-local */
    virge_vk_buf_t    rech[VIRGE_VK_R_COUNT]; /* host-visible staging */
    VkDescriptorSet dset;
    VkCommandBuffer cb;
    VkFence         fence;
    VkQueryPool     qpool; /* timestamps (VK_NULL_HANDLE unless asked for and supported) */
} virge_vk_slot_t;

typedef struct {
    const char     *tag;      /* for the log: "NV4 GPU" */
    const char     *app_name; /* the Vulkan instance's application name */
    uint32_t        vram_size;
    uint32_t        tex_arena;
    VkDeviceSize    rec_size[VIRGE_VK_R_COUNT];
    const uint32_t *spv;
    size_t          spv_size;
    uint32_t        queries;    /* timestamps per slot, 0 for none */
    int             slots;      /* batches in flight, 0 for the default */
    uint32_t        push_size;  /* push constant bytes, 0 for 8 */
    uint8_t       **vram;       /* &svga.vram: moved and imported when it can be (NULL: never) */
    size_t          vram_alloc; /* the bytes svga allocated there */
    int             shader_int64; /* the shader uses 64-bit integers: the device must have them */
    int             need_float64; /* only a device with shaderFloat64, and that feature on */
} virge_vk_desc_t;

typedef struct {
    const char               *tag;
    void                     *lib;
    PFN_vkGetInstanceProcAddr gipa;
#define VIRGE_VK_DECL(name) PFN_##name name;
    VIRGE_VK_FNS(VIRGE_VK_DECL)
#undef VIRGE_VK_DECL

    VkInstance            inst;
    VkPhysicalDevice      pd;
    VkDevice              dev;
    VkQueue               queue;
    uint32_t              qfam;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout      pl;
    VkPipeline            pipe;   /* the shader's defaults */
    VkShaderModule        module; /* kept for virge_vk_pipeline */
    VkDescriptorPool      dpool;
    VkCommandPool         cpool;
    virge_vk_buf_t          b[VIRGE_VK_B_COUNT];
    virge_vk_slot_t      slot[VIRGE_VK_SLOTS];
    int                   nslots;
    float                 ts_period; /* ns per tick */
    int                   vram_import; /* b[VIRGE_VK_B_VSTAGE] is svga.vram */
    uint8_t             **vram_ref;    /* the moved svga.vram, given back at close */
    uint8_t              *vram_block;
    size_t                vram_alloc;
    uint64_t              fb[VIRGE_VK_FB_COUNT];       /* since the last virge_vk_fallbacks(.., 0) */
    uint64_t              fb_total[VIRGE_VK_FB_COUNT]; /* since the start */
} virge_vk_t;

/* Open Vulkan and make everything <d> describes. 0 (logged, and <vk>
   closed) when the lane cannot run. */
extern int  virge_vk_open(virge_vk_t *vk, const virge_vk_desc_t *d);
extern void virge_vk_close(virge_vk_t *vk);
/* Another pipeline of the lane's shader, its specialization constants
   0..n-1 set to <spec> (VK_NULL_HANDLE on failure). Any thread may make
   one; the lane destroys it with vkDestroyPipeline before closing. */
extern VkPipeline virge_vk_pipeline(virge_vk_t *vk, const int32_t *spec, uint32_t n);
/* pclog, and the telemetry file (VIRGE_VK_TELEMETRY) */
extern void virge_vk_log(const char *fmt, ...);
/* A batch left to the CPU, and why (VIRGE_VK_FB_*) */
extern void virge_vk_fallback(virge_vk_t *vk, int why);
/* Log the reasons batches went to the CPU, <total>: since the start,
   else since the last call (which it resets) */
extern void virge_vk_fallbacks(virge_vk_t *vk, int total);
extern void virge_vk_barrier(virge_vk_t *vk, VkCommandBuffer cb, VkPipelineStageFlags src, VkAccessFlags sa,
                              VkPipelineStageFlags dst, VkAccessFlags da);
extern uint64_t virge_vk_now_us(void);

#endif
