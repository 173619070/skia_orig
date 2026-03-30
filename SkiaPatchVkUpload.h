#pragma once

#include "SkiaPathMeshPort.h"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>
#include <vector>

namespace skia_port {

struct VulkanUploadContext {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
};

struct VulkanPatchChunkBuffer {
    VkBuffer deviceBuffer = VK_NULL_HANDLE;
    VkDeviceMemory deviceMemory = VK_NULL_HANDLE;
    uint32_t basePatch = 0;
    uint32_t patchCount = 0;
    uint32_t byteSize = 0;
};

struct VulkanPreparedPatchBuffers {
    struct StaticTemplateBuffer {
        VkBuffer deviceBuffer = VK_NULL_HANDLE;
        VkDeviceMemory deviceMemory = VK_NULL_HANDLE;
        uint32_t byteSize = 0;
    };

    std::vector<VulkanPatchChunkBuffer> chunks;
    StaticTemplateBuffer fixedVertexTemplate;
    StaticTemplateBuffer fixedIndexTemplate;
    uint32_t patchStrideBytes = 0;
    uint32_t patchCount = 0;
    uint32_t attribMask = 0;
    int requiredResolveLevel = 0;
    int maxFixedCountVertexCount = 0;
};

bool CreateMinimalVulkanUploadContext(VulkanUploadContext* outContext, std::string* error = nullptr);
void DestroyVulkanUploadContext(VulkanUploadContext* context);

bool UploadPreparedPatchesToVulkan(const VulkanUploadContext& context,
                                   const PatchBufferData& patches,
                                   VulkanPreparedPatchBuffers* outBuffers,
                                   std::string* error = nullptr);
void DestroyPreparedPatchBuffers(const VulkanUploadContext& context,
                                 VulkanPreparedPatchBuffers* buffers);

}  // namespace skia_port
