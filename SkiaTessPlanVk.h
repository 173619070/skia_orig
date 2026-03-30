#pragma once

#include "SkiaPathMeshPort.h"
#include "SkiaVkBufferUtils.h"

#include <vector>

namespace skia_port {

struct VkTessPassGpu {
    TessPassPlan plan;
    VkOwnedBuffer vertexBuffer;
    VkOwnedBuffer indexBuffer;
    VkOwnedBuffer instanceBuffer;
    uint32_t vertexStrideBytes = 0;
    uint32_t instanceStrideBytes = 0;
    VkIndexType indexType = VK_INDEX_TYPE_UINT16;
};

struct VkTessPassUploadBytes {
    std::vector<uint8_t> vertexBytes;
    std::vector<uint8_t> indexBytes;
    std::vector<uint8_t> instanceBytes;
    uint32_t vertexStrideBytes = 0;
    uint32_t instanceStrideBytes = 0;
    VkIndexType indexType = VK_INDEX_TYPE_UINT16;
};

struct VkTessShapeGpu {
    TessCapturePlan plan;
    std::vector<VkTessPassGpu> passes;
};

bool BuildTessPassUploadBytes(const TessPassPlan& pass,
                              VkTessPassUploadBytes* out,
                              std::string* error = nullptr);

bool UploadTessCapturePlanToGpu(const VulkanUploadContext& ctx,
                                const TessCapturePlan& plan,
                                VkTessShapeGpu* out,
                                std::string* error = nullptr);

void DestroyTessCapturePlanGpu(const VulkanUploadContext& ctx, VkTessShapeGpu* shape);

}  // namespace skia_port
