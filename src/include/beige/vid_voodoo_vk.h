/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          3dfx Voodoo GPU lane -- its Vulkan plumbing (vid_voodoo_vk.c),
 *          a copy of the NVIDIA lanes' nv_gpu_vk.h kept apart from it on
 *          purpose (a change here needs no NV regression run).
 *
 *          Vulkan is opened at run time (no link), and one compute
 *          pipeline is made from the lane's SPIR-V: six storage buffers --
 *          a device-local mirror of the frame buffer, the texture arena,
 *          then a slot's four record buffers -- and a push constant. Each
 *          slot (a batch in flight) has its records (device-local, with
 *          host-visible staging), its descriptor set, command buffer and
 *          fence, and a timestamp query pool when asked for. With int64
 *          the device is made with shaderInt64.
 *
 *          voodoo_vk_log() is pclog that also goes to a telemetry file in
 *          the VM folder (voodoo-gpu-telemetry.log) when
 *          VOODOO_GPU_TELEMETRY is set. Only built with Vulkan headers
 *          (VOODOO_GPU_HAVE_VULKAN).
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef VID_VOODOO_VK_H
#define VID_VOODOO_VK_H

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define VOODOO_VK_FNS(X)                           \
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
    X(vkGetQueryPoolResults)                        X(vkEnumerateDeviceExtensionProperties)         X(vkGetPhysicalDeviceProperties2)               X(vkGetDeviceProcAddr)         X(vkGetPhysicalDeviceFeatures)

typedef struct {
    VkBuffer       buf;
    VkDeviceMemory mem;
    void          *map; /* host-visible ones */
    VkDeviceSize   size;
    int            cached; /* host-visible and cached: quick for the CPU to read */
} voodoo_vk_buf_t;

enum {
    VOODOO_VK_B_VRAM,   /* bindings 0-1, device-local: a mirror of VRAM */
    VOODOO_VK_B_TEX,    /* the texture arena */
    VOODOO_VK_B_VSTAGE, /* host-visible: VRAM rows in and out (VRAM itself with vram_import) */
    VOODOO_VK_B_TSTAGE, /* textures in */
    VOODOO_VK_B_COUNT
};

/* A batch's records, bindings 2-5: states, triangles, spans, rows */
enum {
    VOODOO_VK_R_STATES,
    VOODOO_VK_R_TRIS,
    VOODOO_VK_R_SPANS,
    VOODOO_VK_R_ROWS,
    VOODOO_VK_R_COUNT
};

/* Batches in flight: at most VOODOO_VK_SLOTS, VOODOO_VK_SLOTS_DEFAULT unless
   the lane or VOODOO_VK_SLOTS in the environment says otherwise */
#define VOODOO_VK_SLOTS         8
#define VOODOO_VK_SLOTS_DEFAULT 4

typedef struct {
    voodoo_vk_buf_t    rec[VOODOO_VK_R_COUNT];  /* device-local */
    voodoo_vk_buf_t    rech[VOODOO_VK_R_COUNT]; /* host-visible staging */
    VkDescriptorSet dset;
    VkCommandBuffer cb;
    VkFence         fence;
    VkQueryPool     qpool; /* timestamps (VK_NULL_HANDLE unless asked for and supported) */
} voodoo_vk_slot_t;

typedef struct {
    const char     *tag;      /* for the log: "Voodoo GPU" */
    const char     *app_name; /* the Vulkan instance's application name */
    uint32_t        vram_size;
    uint32_t        tex_arena;
    VkDeviceSize    rec_size[VOODOO_VK_R_COUNT];
    const uint32_t *spv;
    size_t          spv_size;
    uint32_t        queries;    /* timestamps per slot, 0 for none */
    int             slots;      /* batches in flight, 0 for the default */
    uint32_t        push_size;  /* push constant bytes, 0 for 8 */
    uint8_t       **vram;       /* &svga.vram: moved and imported when it can be (NULL: never) */
    size_t          vram_alloc; /* the bytes svga allocated there */
    int             int64;      /* the shader needs shaderInt64 (fails without it) */
} voodoo_vk_desc_t;

typedef struct {
    const char               *tag;
    void                     *lib;
    PFN_vkGetInstanceProcAddr gipa;
#define VOODOO_VK_DECL(name) PFN_##name name;
    VOODOO_VK_FNS(VOODOO_VK_DECL)
#undef VOODOO_VK_DECL

    VkInstance            inst;
    VkPhysicalDevice      pd;
    VkDevice              dev;
    VkQueue               queue;
    uint32_t              qfam;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout      pl;
    VkPipeline            pipe;   /* the shader's defaults */
    VkShaderModule        module; /* kept for voodoo_vk_pipeline */
    VkDescriptorPool      dpool;
    VkCommandPool         cpool;
    voodoo_vk_buf_t          b[VOODOO_VK_B_COUNT];
    voodoo_vk_slot_t      slot[VOODOO_VK_SLOTS];
    int                   nslots;
    float                 ts_period; /* ns per tick */
    int                   vram_import; /* b[VOODOO_VK_B_VSTAGE] is svga.vram */
    uint8_t             **vram_ref;    /* the moved svga.vram, given back at close */
    uint8_t              *vram_block;
    size_t                vram_alloc;
} voodoo_vk_t;

/* Open Vulkan and make everything <d> describes. 0 (logged, and <vk>
   closed) when the lane cannot run. */
extern int  voodoo_vk_open(voodoo_vk_t *vk, const voodoo_vk_desc_t *d);
extern void voodoo_vk_close(voodoo_vk_t *vk);
/* Another pipeline of the lane's shader, its specialization constants
   0..n-1 set to <spec> (VK_NULL_HANDLE on failure). Any thread may make
   one; the lane destroys it with vkDestroyPipeline before closing. */
extern VkPipeline voodoo_vk_pipeline(voodoo_vk_t *vk, const int32_t *spec, uint32_t n);
/* pclog, and the telemetry file (VOODOO_GPU_TELEMETRY) */
extern void voodoo_vk_log(const char *fmt, ...);
extern void voodoo_vk_barrier(voodoo_vk_t *vk, VkCommandBuffer cb, VkPipelineStageFlags src, VkAccessFlags sa,
                              VkPipelineStageFlags dst, VkAccessFlags da);
extern uint64_t voodoo_vk_now_us(void);

#endif
