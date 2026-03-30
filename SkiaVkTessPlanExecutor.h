#pragma once

#include "SkiaProbeTypes.h"
#include "SkiaTessPlanVk.h"
#include <vulkan/vulkan.h>
#include <vector>

namespace skia_port {

struct ExecutorContext {
    VkDevice device = VK_NULL_HANDLE;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    uint32_t subpass = 0;
    VkExtent2D msaaExtent{};
    VkSampleCountFlagBits msaaSamples = VK_SAMPLE_COUNT_1_BIT;
};

struct TessPushConstants {
    float viewportScaleX = 1.0f;
    float viewportScaleY = 1.0f;
    float maxResolveLevel = 5.0f;
    float pad0 = 0.0f;
    float fillColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float shaderMatrixRow0[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    float shaderMatrixRow1[4] = {0.0f, 1.0f, 0.0f, 0.0f};
    float strokeTessArgs[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    uint32_t probeShapeIndex = 0;
    uint32_t probePassIndex = 0;
    uint32_t probeVertexBase = 0;
    uint32_t probeVertexCount = 0;
    uint32_t probeInstanceBase = 0;
    uint32_t probeInstanceCount = 0;
    uint32_t probeRecordBase = 0;
    uint32_t probeFlags = 0;
};

struct ExecutorShaderModules {
    VkShaderModule patchVert = VK_NULL_HANDLE;
    VkShaderModule patchFanVert = VK_NULL_HANDLE;
    VkShaderModule patchTesc = VK_NULL_HANDLE;
    VkShaderModule patchTese = VK_NULL_HANDLE;
    VkShaderModule patchFrag = VK_NULL_HANDLE;
    VkShaderModule strokeVert = VK_NULL_HANDLE;
    VkShaderModule strokeFrag = VK_NULL_HANDLE;
    VkShaderModule bboxVert = VK_NULL_HANDLE;
    VkShaderModule hullVert = VK_NULL_HANDLE;
    VkShaderModule tessFillVert = VK_NULL_HANDLE;
    VkShaderModule tessFillFrag = VK_NULL_HANDLE;
};

class SkiaVkTessPlanExecutor {
public:
    SkiaVkTessPlanExecutor();
    ~SkiaVkTessPlanExecutor();

    bool init(const ExecutorContext& ctx);
    void cleanup();

    bool preparePipelines(const std::vector<VkTessShapeGpu>& shapes,
                          VkPipelineLayout pipelineLayout,
                          const ExecutorShaderModules& shaders);

    void execute(VkCommandBuffer cmd,
                 const std::vector<VkTessShapeGpu>& shapes,
                 VkPipelineLayout pipelineLayout,
                 const TessPushConstants& pc,
                 VkDescriptorSet probeDescriptorSet = VK_NULL_HANDLE,
                 const std::vector<std::vector<TessProbePassInfo>>* probePasses = nullptr);

private:
    VkPipeline getOrCreatePipeline(const TessProgramInfo& info,
                                   VkPipelineLayout pipelineLayout,
                                   const ExecutorShaderModules& shaders);

    ExecutorContext m_ctx;

    struct CachedPipeline {
        TessProgramInfo info;
        VkPipeline pipeline = VK_NULL_HANDLE;
    };
    std::vector<CachedPipeline> m_pipelines;
};

} // namespace skia_port
