/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          SiS 6326 GPU lane -- its Vulkan plumbing (vid_sis6306.c's
 *          lane). Started as a copy of the NVIDIA lanes' nv_gpu_vk.h and
 *          kept apart from it on purpose: a change here needs no NV3/NV4
 *          regression run, and one there none of the SiS 6326.
 *
 *          Vulkan is opened at run time (no link), and one compute
 *          pipeline is made from a lane's SPIR-V: six storage buffers --
 *          a device-local mirror of VRAM, the texture arena, then a
 *          slot's four record buffers -- and an 8-byte push constant.
 *          Each slot (a batch in flight; nslots of them, SIS6326_GPU_SLOTS at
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
 *          sis6326_vk_log() is pclog that also goes to a telemetry file in
 *          the VM folder (sis6326-gpu-telemetry.log) when SIS6326_GPU_TELEMETRY is
 *          set: the host, every Vulkan device, what the lane got, its
 *          statistics and why batches went to the CPU (SIS6326_VK_FB_*), so
 *          a tester's report needs no log switches. Only built with
 *          Vulkan headers (SIS6326_GPU_HAVE_VULKAN).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef SIS6326_VK_H
#define SIS6326_VK_H

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define SIS6326_VK_FNS(X)                           \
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
} sis6326_vk_buf_t;

enum {
    SIS6326_VK_B_VRAM,   /* bindings 0-1, device-local: a mirror of VRAM */
    SIS6326_VK_B_TEX,    /* the texture arena */
    SIS6326_VK_B_VSTAGE, /* host-visible: VRAM rows in and out (VRAM itself with vram_import) */
    SIS6326_VK_B_TSTAGE, /* textures in */
    SIS6326_VK_B_COUNT
};

/* A batch's records, bindings 2-5: states, triangles, spans, rows */
enum {
    SIS6326_VK_R_STATES,
    SIS6326_VK_R_TRIS,
    SIS6326_VK_R_SPANS,
    SIS6326_VK_R_ROWS,
    SIS6326_VK_R_COUNT
};

/* Why a lane left a batch to the CPU */
enum {
    SIS6326_VK_FB_NOREGION,     /* no rows to draw into */
    SIS6326_VK_FB_PASTVRAM,     /* rows past the end of VRAM */
    SIS6326_VK_FB_ARENA,        /* its textures do not fit the arena */
    SIS6326_VK_FB_NOROWS,       /* no spans */
    SIS6326_VK_FB_SUBMIT,       /* vkQueueSubmit failed */
    SIS6326_VK_FB_TEXODD,       /* (NV3) a texture at an odd address */
    SIS6326_VK_FB_ALIAS_WAIT,   /* (NV4) rows alias, the serial kernel not compiled yet */
    SIS6326_VK_FB_ALIAS_PIECES, /* (NV4) rows alias over too many pieces or past VRAM */
    SIS6326_VK_FB_ALIAS_TEX,    /* (NV4) rows alias and a texture reads bytes the batch writes */
    SIS6326_VK_FB_ALIAS_ZCOL,   /* (NV4) rows alias and a state's color and depth bytes meet */
    SIS6326_VK_FB_COUNT
};

/* Batches in flight: at most SIS6326_GPU_SLOTS, SIS6326_GPU_SLOTS_DEFAULT unless
   the lane or SIS6326_GPU_SLOTS in the environment says otherwise */
#define SIS6326_GPU_SLOTS         8
#define SIS6326_GPU_SLOTS_DEFAULT 4

typedef struct {
    sis6326_vk_buf_t    rec[SIS6326_VK_R_COUNT];  /* device-local */
    sis6326_vk_buf_t    rech[SIS6326_VK_R_COUNT]; /* host-visible staging */
    VkDescriptorSet dset;
    VkCommandBuffer cb;
    VkFence         fence;
    VkQueryPool     qpool; /* timestamps (VK_NULL_HANDLE unless asked for and supported) */
} sis6326_vk_slot_t;

typedef struct {
    const char     *tag;      /* for the log: "NV4 GPU" */
    const char     *app_name; /* the Vulkan instance's application name */
    uint32_t        vram_size;
    uint32_t        tex_arena;
    VkDeviceSize    rec_size[SIS6326_VK_R_COUNT];
    const uint32_t *spv;
    size_t          spv_size;
    uint32_t        queries;    /* timestamps per slot, 0 for none */
    int             slots;      /* batches in flight, 0 for the default */
    uint32_t        push_size;  /* push constant bytes, 0 for 8 */
    uint8_t       **vram;       /* &svga.vram: moved and imported when it can be (NULL: never) */
    size_t          vram_alloc; /* the bytes svga allocated there */
    int             shader_int64; /* the shader uses 64-bit integers: the device must have them */
    int             need_float64; /* only a device with shaderFloat64, and that feature on */
} sis6326_vk_desc_t;

typedef struct {
    const char               *tag;
    void                     *lib;
    PFN_vkGetInstanceProcAddr gipa;
#define SIS6326_VK_DECL(name) PFN_##name name;
    SIS6326_VK_FNS(SIS6326_VK_DECL)
#undef SIS6326_VK_DECL

    VkInstance            inst;
    VkPhysicalDevice      pd;
    VkDevice              dev;
    VkQueue               queue;
    uint32_t              qfam;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout      pl;
    VkPipeline            pipe;   /* the shader's defaults */
    VkShaderModule        module; /* kept for sis6326_vk_pipeline */
    VkDescriptorPool      dpool;
    VkCommandPool         cpool;
    sis6326_vk_buf_t          b[SIS6326_VK_B_COUNT];
    sis6326_vk_slot_t      slot[SIS6326_GPU_SLOTS];
    int                   nslots;
    float                 ts_period; /* ns per tick */
    int                   vram_import; /* b[SIS6326_VK_B_VSTAGE] is svga.vram */
    uint8_t             **vram_ref;    /* the moved svga.vram, given back at close */
    uint8_t              *vram_block;
    size_t                vram_alloc;
    uint64_t              fb[SIS6326_VK_FB_COUNT];       /* since the last sis6326_vk_fallbacks(.., 0) */
    uint64_t              fb_total[SIS6326_VK_FB_COUNT]; /* since the start */
} sis6326_vk_t;

/* Open Vulkan and make everything <d> describes. 0 (logged, and <vk>
   closed) when the lane cannot run. */
extern int  sis6326_vk_open(sis6326_vk_t *vk, const sis6326_vk_desc_t *d);
extern void sis6326_vk_close(sis6326_vk_t *vk);
/* Another pipeline of the lane's shader, its specialization constants
   0..n-1 set to <spec> (VK_NULL_HANDLE on failure). Any thread may make
   one; the lane destroys it with vkDestroyPipeline before closing. */
extern VkPipeline sis6326_vk_pipeline(sis6326_vk_t *vk, const int32_t *spec, uint32_t n);
/* pclog, and the telemetry file (SIS6326_GPU_TELEMETRY) */
extern void sis6326_vk_log(const char *fmt, ...);
/* A batch left to the CPU, and why (SIS6326_VK_FB_*) */
extern void sis6326_vk_fallback(sis6326_vk_t *vk, int why);
/* Log the reasons batches went to the CPU, <total>: since the start,
   else since the last call (which it resets) */
extern void sis6326_vk_fallbacks(sis6326_vk_t *vk, int total);
extern void sis6326_vk_barrier(sis6326_vk_t *vk, VkCommandBuffer cb, VkPipelineStageFlags src, VkAccessFlags sa,
                              VkPipelineStageFlags dst, VkAccessFlags da);
extern uint64_t sis6326_vk_now_us(void);

#endif
