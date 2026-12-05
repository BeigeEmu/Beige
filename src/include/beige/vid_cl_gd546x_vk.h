/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Cirrus Laguna3D GPU lane -- its own Vulkan plumbing
 *          (vid_cl_gd546x_vk.c), used by vid_cl_gd546x.c alone. A copy of
 *          the NVIDIA lanes' nv_gpu_vk.c/.h, kept apart so that a change
 *          to either needs no tests of the other's cards.
 *
 *          Vulkan is opened at run time (no link), and one compute
 *          pipeline is made from a lane's SPIR-V: six storage buffers --
 *          a device-local mirror of VRAM, the texture arena, then a
 *          slot's four record buffers -- and an 8-byte push constant.
 *          Each slot (a batch in flight; nslots of them, LAGUNA_VK_SLOTS at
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
 *          laguna_vk_log() is pclog that also goes to a telemetry file in
 *          the VM folder (laguna-gpu-telemetry.log) when LAGUNA_VK_TELEMETRY is
 *          set: the host, every Vulkan device, what the lane got, its
 *          statistics and why batches went to the CPU (LAGUNA_VK_FB_*), so
 *          a tester's report needs no log switches. Only built with
 *          Vulkan headers (LAGUNA_GPU_HAVE_VULKAN).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef BEIGE_LAGUNA_VK_H
#define BEIGE_LAGUNA_VK_H

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define LAGUNA_VK_FNS(X)                           \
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
} laguna_vk_buf_t;

enum {
    LAGUNA_VK_B_VRAM,   /* bindings 0-1, device-local: a mirror of VRAM */
    LAGUNA_VK_B_TEX,    /* the texture arena */
    LAGUNA_VK_B_VSTAGE, /* host-visible: VRAM rows in and out (VRAM itself with vram_import) */
    LAGUNA_VK_B_TSTAGE, /* textures in */
    LAGUNA_VK_B_COUNT
};

/* A batch's records, bindings 2-5: states, triangles, spans, rows */
enum {
    LAGUNA_VK_R_STATES,
    LAGUNA_VK_R_TRIS,
    LAGUNA_VK_R_SPANS,
    LAGUNA_VK_R_ROWS,
    LAGUNA_VK_R_COUNT
};

/* Why a lane left a batch to the CPU */
enum {
    LAGUNA_VK_FB_NOREGION,     /* no rows to draw into */
    LAGUNA_VK_FB_PASTVRAM,     /* rows past the end of VRAM */
    LAGUNA_VK_FB_ARENA,        /* its textures do not fit the arena */
    LAGUNA_VK_FB_NOROWS,       /* no spans */
    LAGUNA_VK_FB_SUBMIT,       /* vkQueueSubmit failed */
    LAGUNA_VK_FB_TEXODD,       /* (NV3) a texture at an odd address */
    LAGUNA_VK_FB_ALIAS_WAIT,   /* (NV4) rows alias, the serial kernel not compiled yet */
    LAGUNA_VK_FB_ALIAS_PIECES, /* (NV4) rows alias over too many pieces or past VRAM */
    LAGUNA_VK_FB_ALIAS_TEX,    /* (NV4) rows alias and a texture reads bytes the batch writes */
    LAGUNA_VK_FB_ALIAS_ZCOL,   /* (NV4) rows alias and a state's color and depth bytes meet */
    LAGUNA_VK_FB_COUNT
};

/* Batches in flight: at most LAGUNA_VK_SLOTS, LAGUNA_VK_SLOTS_DEFAULT unless
   the lane or LAGUNA_VK_SLOTS in the environment says otherwise */
#define LAGUNA_VK_SLOTS         8
#define LAGUNA_VK_SLOTS_DEFAULT 4

typedef struct {
    laguna_vk_buf_t    rec[LAGUNA_VK_R_COUNT];  /* device-local */
    laguna_vk_buf_t    rech[LAGUNA_VK_R_COUNT]; /* host-visible staging */
    VkDescriptorSet dset;
    VkCommandBuffer cb;
    VkFence         fence;
    VkQueryPool     qpool; /* timestamps (VK_NULL_HANDLE unless asked for and supported) */
} laguna_vk_slot_t;

typedef struct {
    const char     *tag;      /* for the log: "NV4 GPU" */
    const char     *app_name; /* the Vulkan instance's application name */
    uint32_t        vram_size;
    uint32_t        tex_arena;
    VkDeviceSize    rec_size[LAGUNA_VK_R_COUNT];
    const uint32_t *spv;
    size_t          spv_size;
    uint32_t        queries;    /* timestamps per slot, 0 for none */
    int             slots;      /* batches in flight, 0 for the default */
    uint32_t        push_size;  /* push constant bytes, 0 for 8 */
    uint8_t       **vram;       /* &svga.vram: moved and imported when it can be (NULL: never) */
    size_t          vram_alloc; /* the bytes svga allocated there */
    int             shader_int64; /* the shader uses 64-bit integers: the device must have them */
    int             need_float64; /* only a device with shaderFloat64, and that feature on */
} laguna_vk_desc_t;

typedef struct {
    const char               *tag;
    void                     *lib;
    PFN_vkGetInstanceProcAddr gipa;
#define LAGUNA_VK_DECL(name) PFN_##name name;
    LAGUNA_VK_FNS(LAGUNA_VK_DECL)
#undef LAGUNA_VK_DECL

    VkInstance            inst;
    VkPhysicalDevice      pd;
    VkDevice              dev;
    VkQueue               queue;
    uint32_t              qfam;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout      pl;
    VkPipeline            pipe;   /* the shader's defaults */
    VkShaderModule        module; /* kept for laguna_vk_pipeline */
    VkDescriptorPool      dpool;
    VkCommandPool         cpool;
    laguna_vk_buf_t          b[LAGUNA_VK_B_COUNT];
    laguna_vk_slot_t      slot[LAGUNA_VK_SLOTS];
    int                   nslots;
    float                 ts_period; /* ns per tick */
    int                   vram_import; /* b[LAGUNA_VK_B_VSTAGE] is svga.vram */
    uint8_t             **vram_ref;    /* the moved svga.vram, given back at close */
    uint8_t              *vram_block;
    size_t                vram_alloc;
    uint64_t              fb[LAGUNA_VK_FB_COUNT];       /* since the last laguna_vk_fallbacks(.., 0) */
    uint64_t              fb_total[LAGUNA_VK_FB_COUNT]; /* since the start */
} laguna_vk_t;

/* Open Vulkan and make everything <d> describes. 0 (logged, and <vk>
   closed) when the lane cannot run. */
extern int  laguna_vk_open(laguna_vk_t *vk, const laguna_vk_desc_t *d);
extern void laguna_vk_close(laguna_vk_t *vk);
/* Another pipeline of the lane's shader, its specialization constants
   0..n-1 set to <spec> (VK_NULL_HANDLE on failure). Any thread may make
   one; the lane destroys it with vkDestroyPipeline before closing. */
extern VkPipeline laguna_vk_pipeline(laguna_vk_t *vk, const int32_t *spec, uint32_t n);
/* pclog, and the telemetry file (LAGUNA_VK_TELEMETRY) */
extern void laguna_vk_log(const char *fmt, ...);
/* A batch left to the CPU, and why (LAGUNA_VK_FB_*) */
extern void laguna_vk_fallback(laguna_vk_t *vk, int why);
/* Log the reasons batches went to the CPU, <total>: since the start,
   else since the last call (which it resets) */
extern void laguna_vk_fallbacks(laguna_vk_t *vk, int total);
extern void laguna_vk_barrier(laguna_vk_t *vk, VkCommandBuffer cb, VkPipelineStageFlags src, VkAccessFlags sa,
                              VkPipelineStageFlags dst, VkAccessFlags da);
extern uint64_t laguna_vk_now_us(void);

#endif
