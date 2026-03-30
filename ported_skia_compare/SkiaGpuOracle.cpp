#include "SkiaGpuOracle.h"

#include "SkiaPatchVkUpload.h"
#include "SkiaTessPlanVk.h"
#include "SkiaVkBufferUtils.h"
#include "SkiaVkTessPlanExecutor.h"
#include "generated_shaders/bbox_probe_vert_spv.h"
#include "generated_shaders/hull_probe_vert_spv.h"
#include "generated_shaders/patch_fan_probe_vert_spv.h"
#include "generated_shaders/patch_frag_spv.h"
#include "generated_shaders/patch_probe_vert_spv.h"
#include "generated_shaders/stroke_frag_spv.h"
#include "generated_shaders/stroke_probe_vert_spv.h"
#include "generated_shaders/tess_fill_frag_spv.h"
#include "generated_shaders/tess_fill_probe_vert_spv.h"
#include "ported_skia/src/gpu/tessellate/Tessellation.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <vector>

namespace skia_port {

namespace {

struct HeadlessImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

struct HeadlessRenderTarget {
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    HeadlessImage color;
    HeadlessImage depthStencil;
};

struct ProbeGpuResources {
    VkOwnedBuffer probeBuffer;
    VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
};

static void SetError(std::string* error, const std::string& text) {
    if (error) {
        *error = text;
    }
}

static uint32_t max_plan_num_samples(const std::vector<TessCapturePlan>& plans) {
    uint32_t maxSamples = 1;
    for (const TessCapturePlan& plan : plans) {
        for (const TessPassPlan& pass : plan.passes) {
            maxSamples = std::max(maxSamples, std::max(pass.programInfo.numSamples, 1u));
        }
    }
    return maxSamples;
}

static VkSampleCountFlagBits to_vk_sample_count(uint32_t sampleCount) {
    switch (sampleCount) {
        case 64:
            return VK_SAMPLE_COUNT_64_BIT;
        case 32:
            return VK_SAMPLE_COUNT_32_BIT;
        case 16:
            return VK_SAMPLE_COUNT_16_BIT;
        case 8:
            return VK_SAMPLE_COUNT_8_BIT;
        case 4:
            return VK_SAMPLE_COUNT_4_BIT;
        case 2:
            return VK_SAMPLE_COUNT_2_BIT;
        case 1:
        default:
            return VK_SAMPLE_COUNT_1_BIT;
    }
}

static bool choose_supported_sample_count(VkPhysicalDevice physicalDevice,
                                          uint32_t requestedSamples,
                                          VkSampleCountFlagBits* out,
                                          std::string* error) {
    if (!out) {
        SetError(error, "choose_supported_sample_count: out is null");
        return false;
    }

    const VkSampleCountFlagBits requested = to_vk_sample_count(std::max(requestedSamples, 1u));
    if (requested == VK_SAMPLE_COUNT_1_BIT) {
        *out = requested;
        return true;
    }

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physicalDevice, &props);
    const VkSampleCountFlags supported =
            props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts;
    if ((supported & requested) == 0) {
        SetError(error,
                 "RunGpuProbeDump: requested MSAA sample count is not supported by the Vulkan "
                 "device");
        return false;
    }

    *out = requested;
    return true;
}

static void FillShaderMatrix(const Mat3& m, float row0[4], float row1[4]) {
    row0[0] = m.v[0];
    row0[1] = m.v[1];
    row0[2] = m.v[2];
    row0[3] = 0.0f;
    row1[0] = m.v[3];
    row1[1] = m.v[4];
    row1[2] = m.v[5];
    row1[3] = 0.0f;
}

static GpuPassPushConstantsDump MakePassPushConstants(const TessCapturePlan& shape,
                                                      const TessPassPlan& pass,
                                                      uint32_t viewportWidth,
                                                      uint32_t viewportHeight) {
    GpuPassPushConstantsDump out;
    const float width = static_cast<float>(std::max(viewportWidth, 1u));
    const float height = static_cast<float>(std::max(viewportHeight, 1u));
    out.viewportScaleX = 2.0f / width;
    out.viewportScaleY = 2.0f / height;
    out.maxResolveLevel = static_cast<float>(skgpu::tess::kMaxResolveLevel);
    if (pass.patchBuffer.patchCount > 0) {
        out.maxResolveLevel = static_cast<float>(pass.patchBuffer.requiredResolveLevel);
    }
    out.fillColor[0] = shape.color[0];
    out.fillColor[1] = shape.color[1];
    out.fillColor[2] = shape.color[2];
    out.fillColor[3] = shape.color[3];
    FillShaderMatrix(pass.shaderMatrix, out.shaderMatrixRow0, out.shaderMatrixRow1);
    out.strokeTessArgs[0] = pass.programInfo.stroke.numRadialSegmentsPerRadian;
    out.strokeTessArgs[1] = pass.programInfo.stroke.joinType;
    out.strokeTessArgs[2] = pass.programInfo.stroke.strokeRadius;
    int strokeFlags = 0;
    if (pass.programInfo.usesVertexID) {
        strokeFlags |= 1;
    }
    if ((pass.programInfo.patchAttribMask &
         static_cast<uint32_t>(skgpu::tess::PatchAttribs::kExplicitCurveType)) != 0) {
        strokeFlags |= 2;
    }
    if (pass.programInfo.stroke.hairline) {
        strokeFlags |= 4;
    }
    out.strokeTessArgs[3] = static_cast<float>(strokeFlags);
    return out;
}

static bool WriteRaw(std::ofstream* out, const void* src, size_t size) {
    if (!out || !out->good()) {
        return false;
    }
    out->write(static_cast<const char*>(src), static_cast<std::streamsize>(size));
    return out->good();
}

template <typename T>
static bool WritePod(std::ofstream* out, const T& value) {
    return WriteRaw(out, &value, sizeof(T));
}

static bool WriteBytes(std::ofstream* out, const std::vector<uint8_t>& bytes) {
    const uint32_t size = static_cast<uint32_t>(bytes.size());
    return WritePod(out, size) && (size == 0 || WriteRaw(out, bytes.data(), bytes.size()));
}

static bool WriteProbeRecords(std::ofstream* out, const std::vector<GpuProbeRecord>& records) {
    const uint32_t size = static_cast<uint32_t>(records.size());
    return WritePod(out, size) &&
           (size == 0 || WriteRaw(out, records.data(), records.size() * sizeof(GpuProbeRecord)));
}

static void DestroyHeadlessImage(VkDevice device, HeadlessImage* image) {
    if (!image) {
        return;
    }
    if (image->view != VK_NULL_HANDLE) {
        vkDestroyImageView(device, image->view, nullptr);
        image->view = VK_NULL_HANDLE;
    }
    if (image->image != VK_NULL_HANDLE) {
        vkDestroyImage(device, image->image, nullptr);
        image->image = VK_NULL_HANDLE;
    }
    if (image->memory != VK_NULL_HANDLE) {
        vkFreeMemory(device, image->memory, nullptr);
        image->memory = VK_NULL_HANDLE;
    }
}

static void DestroyHeadlessRenderTarget(VkDevice device, HeadlessRenderTarget* target) {
    if (!target) {
        return;
    }
    if (target->framebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(device, target->framebuffer, nullptr);
        target->framebuffer = VK_NULL_HANDLE;
    }
    if (target->renderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device, target->renderPass, nullptr);
        target->renderPass = VK_NULL_HANDLE;
    }
    DestroyHeadlessImage(device, &target->color);
    DestroyHeadlessImage(device, &target->depthStencil);
}

static void DestroyProbeGpuResources(const VulkanUploadContext& ctx,
                                     ProbeGpuResources* resources) {
    if (!resources) {
        return;
    }
    DestroyOwnedBuffer(ctx, &resources->probeBuffer);
    if (ctx.device != VK_NULL_HANDLE && resources->pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(ctx.device, resources->pipelineLayout, nullptr);
    }
    if (ctx.device != VK_NULL_HANDLE && resources->descriptorPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(ctx.device, resources->descriptorPool, nullptr);
    }
    if (ctx.device != VK_NULL_HANDLE && resources->descriptorSetLayout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(ctx.device, resources->descriptorSetLayout, nullptr);
    }
    *resources = {};
}

static bool CreateImage2D(const VulkanUploadContext& ctx,
                          uint32_t width,
                          uint32_t height,
                          VkSampleCountFlagBits samples,
                          VkFormat format,
                          VkImageUsageFlags usage,
                          VkImageAspectFlags aspectMask,
                          HeadlessImage* out,
                          std::string* error) {
    if (!out) {
        SetError(error, "CreateImage2D: out is null");
        return false;
    }
    *out = {};

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = format;
    imageInfo.extent = {width, height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = samples;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(ctx.device, &imageInfo, nullptr, &out->image) != VK_SUCCESS) {
        SetError(error, "CreateImage2D: vkCreateImage failed");
        return false;
    }

    VkMemoryRequirements memReq{};
    vkGetImageMemoryRequirements(ctx.device, out->image, &memReq);
    const uint32_t memoryType = FindMemoryType(ctx,
                                               memReq.memoryTypeBits,
                                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                               error);
    if (error && !error->empty()) {
        DestroyHeadlessImage(ctx.device, out);
        return false;
    }

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memReq.size;
    allocInfo.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(ctx.device, &allocInfo, nullptr, &out->memory) != VK_SUCCESS) {
        SetError(error, "CreateImage2D: vkAllocateMemory failed");
        DestroyHeadlessImage(ctx.device, out);
        return false;
    }
    if (vkBindImageMemory(ctx.device, out->image, out->memory, 0) != VK_SUCCESS) {
        SetError(error, "CreateImage2D: vkBindImageMemory failed");
        DestroyHeadlessImage(ctx.device, out);
        return false;
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = out->image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange.aspectMask = aspectMask;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.layerCount = 1;
    if (vkCreateImageView(ctx.device, &viewInfo, nullptr, &out->view) != VK_SUCCESS) {
        SetError(error, "CreateImage2D: vkCreateImageView failed");
        DestroyHeadlessImage(ctx.device, out);
        return false;
    }
    return true;
}

static bool CreateHeadlessRenderTarget(const VulkanUploadContext& ctx,
                                       uint32_t width,
                                       uint32_t height,
                                       VkSampleCountFlagBits samples,
                                       HeadlessRenderTarget* out,
                                       std::string* error) {
    if (!out) {
        SetError(error, "CreateHeadlessRenderTarget: out is null");
        return false;
    }
    *out = {};

    const VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const VkFormat depthFormat = FindDepthStencilFormat(ctx.physicalDevice);
    if (!CreateImage2D(ctx,
                       width,
                       height,
                       samples,
                       colorFormat,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                       VK_IMAGE_ASPECT_COLOR_BIT,
                       &out->color,
                       error)) {
        return false;
    }
    if (!CreateImage2D(ctx,
                       width,
                       height,
                       samples,
                       depthFormat,
                       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                       VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
                       &out->depthStencil,
                       error)) {
        DestroyHeadlessRenderTarget(ctx.device, out);
        return false;
    }

    VkAttachmentDescription color{};
    color.format = colorFormat;
    color.samples = samples;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depthStencil{};
    depthStencil.format = depthFormat;
    depthStencil.samples = samples;
    depthStencil.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthStencil.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthStencil.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthStencil.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthStencil.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthStencil.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRef{};
    colorRef.attachment = 0;
    colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depthRef{};
    depthRef.attachment = 1;
    depthRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;
    subpass.pDepthStencilAttachment = &depthRef;

    std::array<VkAttachmentDescription, 2> attachments = {color, depthStencil};
    VkRenderPassCreateInfo rpInfo{};
    rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
    rpInfo.pAttachments = attachments.data();
    rpInfo.subpassCount = 1;
    rpInfo.pSubpasses = &subpass;
    if (vkCreateRenderPass(ctx.device, &rpInfo, nullptr, &out->renderPass) != VK_SUCCESS) {
        SetError(error, "CreateHeadlessRenderTarget: vkCreateRenderPass failed");
        DestroyHeadlessRenderTarget(ctx.device, out);
        return false;
    }

    std::array<VkImageView, 2> attachmentViews = {out->color.view, out->depthStencil.view};
    VkFramebufferCreateInfo fbInfo{};
    fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbInfo.renderPass = out->renderPass;
    fbInfo.attachmentCount = static_cast<uint32_t>(attachmentViews.size());
    fbInfo.pAttachments = attachmentViews.data();
    fbInfo.width = width;
    fbInfo.height = height;
    fbInfo.layers = 1;
    if (vkCreateFramebuffer(ctx.device, &fbInfo, nullptr, &out->framebuffer) != VK_SUCCESS) {
        SetError(error, "CreateHeadlessRenderTarget: vkCreateFramebuffer failed");
        DestroyHeadlessRenderTarget(ctx.device, out);
        return false;
    }
    return true;
}

static bool CreateProbeResources(const VulkanUploadContext& ctx,
                                 size_t recordCount,
                                 ProbeGpuResources* out,
                                 std::string* error) {
    if (!out) {
        SetError(error, "CreateProbeResources: out is null");
        return false;
    }
    *out = {};

    const size_t bufferSize = std::max<size_t>(recordCount, 1) * sizeof(GpuProbeRecord);
    if (!CreateOwnedBuffer(ctx,
                           static_cast<VkDeviceSize>(bufferSize),
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                           &out->probeBuffer,
                           error)) {
        return false;
    }

    std::vector<uint8_t> zeroInit(bufferSize, 0);
    if (!UploadHostVisibleBuffer(ctx, zeroInit.data(), zeroInit.size(), &out->probeBuffer, error)) {
        DestroyProbeGpuResources(ctx, out);
        return false;
    }

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(ctx.device, &layoutInfo, nullptr, &out->descriptorSetLayout) !=
        VK_SUCCESS) {
        SetError(error, "CreateProbeResources: vkCreateDescriptorSetLayout failed");
        DestroyProbeGpuResources(ctx, out);
        return false;
    }

    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSize.descriptorCount = 1;

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    if (vkCreateDescriptorPool(ctx.device, &poolInfo, nullptr, &out->descriptorPool) != VK_SUCCESS) {
        SetError(error, "CreateProbeResources: vkCreateDescriptorPool failed");
        DestroyProbeGpuResources(ctx, out);
        return false;
    }

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = out->descriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &out->descriptorSetLayout;
    if (vkAllocateDescriptorSets(ctx.device, &allocInfo, &out->descriptorSet) != VK_SUCCESS) {
        SetError(error, "CreateProbeResources: vkAllocateDescriptorSets failed");
        DestroyProbeGpuResources(ctx, out);
        return false;
    }

    VkDescriptorBufferInfo bufferInfo{};
    bufferInfo.buffer = out->probeBuffer.buffer;
    bufferInfo.offset = 0;
    bufferInfo.range = bufferSize;

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = out->descriptorSet;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &bufferInfo;
    vkUpdateDescriptorSets(ctx.device, 1, &write, 0, nullptr);

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT |
                           VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
                           VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT |
                           VK_SHADER_STAGE_FRAGMENT_BIT;
    pushRange.offset = 0;
    pushRange.size = static_cast<uint32_t>(sizeof(TessPushConstants));

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &out->descriptorSetLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushRange;
    if (vkCreatePipelineLayout(ctx.device, &pipelineLayoutInfo, nullptr, &out->pipelineLayout) !=
        VK_SUCCESS) {
        SetError(error, "CreateProbeResources: vkCreatePipelineLayout failed");
        DestroyProbeGpuResources(ctx, out);
        return false;
    }
    return true;
}

static VkShaderModule CreateShaderModule(VkDevice device,
                                         const uint32_t* data,
                                         size_t sizeBytes,
                                         std::string* error) {
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = sizeBytes;
    createInfo.pCode = data;
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &createInfo, nullptr, &module) != VK_SUCCESS) {
        SetError(error, "CreateShaderModule: vkCreateShaderModule failed");
        return VK_NULL_HANDLE;
    }
    return module;
}

static bool ComputeProbePassInfo(const TessPassPlan& pass,
                                 TessProbePassInfo* out,
                                 std::string* error) {
    if (!out) {
        SetError(error, "ComputeProbePassInfo: out is null");
        return false;
    }
    *out = {};

    bool hasVertexRange = false;
    bool hasInstanceRange = false;
    uint32_t minVertex = std::numeric_limits<uint32_t>::max();
    uint32_t maxVertexExclusive = 0;
    uint32_t minInstance = std::numeric_limits<uint32_t>::max();
    uint32_t maxInstanceExclusive = 0;

    const size_t indexCount = pass.patchBuffer.fixedIndexBufferTemplate.size() / sizeof(uint16_t);
    const auto* indices = reinterpret_cast<const uint16_t*>(
            pass.patchBuffer.fixedIndexBufferTemplate.data());
    if (!pass.patchBuffer.fixedIndexBufferTemplate.empty() &&
        pass.patchBuffer.fixedIndexBufferTemplate.size() % sizeof(uint16_t) != 0) {
        SetError(error, "ComputeProbePassInfo: fixed index buffer is not uint16-aligned");
        return false;
    }

    for (const TessDrawCommand& draw : pass.drawCommands) {
        if (draw.instanceCount == 0 || draw.elementCount == 0) {
            continue;
        }
        hasInstanceRange = true;
        minInstance = std::min(minInstance, draw.baseInstance);
        maxInstanceExclusive = std::max(maxInstanceExclusive,
                                        draw.baseInstance + draw.instanceCount);

        if (draw.kind == TessDrawCommandKind::kIndexedInstanced) {
            if (draw.baseIndex + draw.elementCount > indexCount) {
                SetError(error, "ComputeProbePassInfo: indexed draw exceeds fixed index buffer");
                return false;
            }
            uint32_t minUsed = std::numeric_limits<uint32_t>::max();
            uint32_t maxUsed = 0;
            for (uint32_t i = 0; i < draw.elementCount; ++i) {
                const uint32_t idx = indices[draw.baseIndex + i];
                minUsed = std::min(minUsed, idx);
                maxUsed = std::max(maxUsed, idx);
            }
            if (minUsed != std::numeric_limits<uint32_t>::max()) {
                hasVertexRange = true;
                minVertex = std::min(minVertex, draw.baseVertex + minUsed);
                maxVertexExclusive = std::max(maxVertexExclusive,
                                              draw.baseVertex + maxUsed + 1);
            }
        } else {
            hasVertexRange = true;
            minVertex = std::min(minVertex, draw.baseVertex);
            maxVertexExclusive = std::max(maxVertexExclusive,
                                          draw.baseVertex + draw.elementCount);
        }
    }

    if (!hasVertexRange) {
        return true;
    }
    out->vertexBase = minVertex;
    out->vertexCount = maxVertexExclusive - minVertex;
    if (hasInstanceRange) {
        out->instanceBase = minInstance;
        out->instanceCount = std::max(1u, maxInstanceExclusive - minInstance);
    } else {
        out->instanceBase = 0;
        out->instanceCount = 1;
    }
    return true;
}

static bool BuildProbeLayout(const std::vector<TessCapturePlan>& plans,
                             std::vector<std::vector<TessProbePassInfo>>* outInfos,
                             size_t* outRecordCount,
                             std::string* error) {
    if (!outInfos || !outRecordCount) {
        SetError(error, "BuildProbeLayout: output is null");
        return false;
    }
    outInfos->clear();
    outInfos->resize(plans.size());
    size_t recordBase = 0;
    for (size_t shapeIndex = 0; shapeIndex < plans.size(); ++shapeIndex) {
        const TessCapturePlan& shape = plans[shapeIndex];
        auto& infos = (*outInfos)[shapeIndex];
        infos.resize(shape.passes.size());
        for (size_t passIndex = 0; passIndex < shape.passes.size(); ++passIndex) {
            if (!ComputeProbePassInfo(shape.passes[passIndex], &infos[passIndex], error)) {
                return false;
            }
            infos[passIndex].passKind = static_cast<uint32_t>(shape.passes[passIndex].kind);
            infos[passIndex].recordBase = static_cast<uint32_t>(recordBase);
            recordBase += static_cast<size_t>(infos[passIndex].vertexCount) *
                          static_cast<size_t>(std::max(infos[passIndex].instanceCount, 1u));
        }
    }
    *outRecordCount = recordBase;
    return true;
}

}  // namespace

bool BuildGpuInputDump(const std::vector<TessCapturePlan>& plans,
                       uint32_t viewportWidth,
                       uint32_t viewportHeight,
                       GpuInputDump* out,
                       std::string* error) {
    if (!out) {
        SetError(error, "BuildGpuInputDump: out is null");
        return false;
    }
    out->viewportWidth = viewportWidth;
    out->viewportHeight = viewportHeight;
    out->shapes.clear();
    out->shapes.resize(plans.size());

    for (size_t shapeIndex = 0; shapeIndex < plans.size(); ++shapeIndex) {
        const TessCapturePlan& shape = plans[shapeIndex];
        auto& shapeDump = out->shapes[shapeIndex];
        shapeDump.passes.resize(shape.passes.size());
        for (size_t passIndex = 0; passIndex < shape.passes.size(); ++passIndex) {
            const TessPassPlan& pass = shape.passes[passIndex];
            VkTessPassUploadBytes bytes;
            if (!BuildTessPassUploadBytes(pass, &bytes, error)) {
                return false;
            }
            GpuPassInputDump& passDump = shapeDump.passes[passIndex];
            passDump.pushConstants = MakePassPushConstants(shape, pass, viewportWidth, viewportHeight);
            passDump.vertexStrideBytes = bytes.vertexStrideBytes;
            passDump.instanceStrideBytes = bytes.instanceStrideBytes;
            passDump.indexType = static_cast<uint32_t>(bytes.indexType);
            passDump.vertexBytes = std::move(bytes.vertexBytes);
            passDump.indexBytes = std::move(bytes.indexBytes);
            passDump.instanceBytes = std::move(bytes.instanceBytes);
        }
    }
    return true;
}

bool RunGpuProbeDump(const std::vector<TessCapturePlan>& plans,
                     uint32_t viewportWidth,
                     uint32_t viewportHeight,
                     GpuProbeDump* out,
                     std::string* error) {
    if (!out) {
        SetError(error, "RunGpuProbeDump: out is null");
        return false;
    }
    out->viewportWidth = viewportWidth;
    out->viewportHeight = viewportHeight;
    out->shapes.clear();
    out->shapes.resize(plans.size());

    std::vector<std::vector<TessProbePassInfo>> probeInfos;
    size_t totalRecordCount = 0;
    if (!BuildProbeLayout(plans, &probeInfos, &totalRecordCount, error)) {
        return false;
    }

    VulkanUploadContext ctx;
    if (!CreateMinimalVulkanUploadContext(&ctx, error)) {
        return false;
    }

    HeadlessRenderTarget target;
    ProbeGpuResources probe;
    std::vector<VkTessShapeGpu> uploadedShapes(plans.size());
    SkiaVkTessPlanExecutor executor;
    std::vector<VkShaderModule> modules;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    bool ok = false;

    do {
        VkSampleCountFlagBits probeSamples = VK_SAMPLE_COUNT_1_BIT;
        if (!choose_supported_sample_count(ctx.physicalDevice,
                                           max_plan_num_samples(plans),
                                           &probeSamples,
                                           error)) {
            break;
        }

        if (!CreateHeadlessRenderTarget(ctx,
                                        viewportWidth,
                                        viewportHeight,
                                        probeSamples,
                                        &target,
                                        error)) {
            break;
        }
        if (!CreateProbeResources(ctx, totalRecordCount, &probe, error)) {
            break;
        }
        for (size_t i = 0; i < plans.size(); ++i) {
            if (!UploadTessCapturePlanToGpu(ctx, plans[i], &uploadedShapes[i], error)) {
                break;
            }
        }
        if (error && !error->empty()) {
            break;
        }

        ExecutorContext execCtx;
        execCtx.device = ctx.device;
        execCtx.renderPass = target.renderPass;
        execCtx.subpass = 0;
        execCtx.msaaExtent = {viewportWidth, viewportHeight};
        execCtx.msaaSamples = probeSamples;
        if (!executor.init(execCtx)) {
            SetError(error, "RunGpuProbeDump: executor init failed");
            break;
        }

        auto pushModule = [&](const uint32_t* data, size_t sizeBytes) -> VkShaderModule {
            VkShaderModule module = CreateShaderModule(ctx.device, data, sizeBytes, error);
            if (module != VK_NULL_HANDLE) {
                modules.push_back(module);
            }
            return module;
        };

        VkShaderModule patchVert = pushModule(kPatchProbeVertSpv, kPatchProbeVertSpvSize);
        VkShaderModule patchFanVert =
                pushModule(kPatchFanProbeVertSpv, kPatchFanProbeVertSpvSize);
        VkShaderModule patchFrag = pushModule(kPatchFragSpv, kPatchFragSpvSize);
        VkShaderModule strokeVert = pushModule(kStrokeProbeVertSpv, kStrokeProbeVertSpvSize);
        VkShaderModule strokeFrag = pushModule(kStrokeFragSpv, kStrokeFragSpvSize);
        VkShaderModule bboxVert = pushModule(kBBoxProbeVertSpv, kBBoxProbeVertSpvSize);
        VkShaderModule hullVert = pushModule(kHullProbeVertSpv, kHullProbeVertSpvSize);
        VkShaderModule tessFillVert =
                pushModule(kTessFillProbeVertSpv, kTessFillProbeVertSpvSize);
        VkShaderModule tessFillFrag = pushModule(kTessFillFragSpv, kTessFillFragSpvSize);
        ExecutorShaderModules shaderModules{};
        shaderModules.patchVert = patchVert;
        shaderModules.patchFanVert = patchFanVert;
        shaderModules.patchFrag = patchFrag;
        shaderModules.strokeVert = strokeVert;
        shaderModules.strokeFrag = strokeFrag;
        shaderModules.bboxVert = bboxVert;
        shaderModules.hullVert = hullVert;
        shaderModules.tessFillVert = tessFillVert;
        shaderModules.tessFillFrag = tessFillFrag;
        if (error && !error->empty()) {
            break;
        }

        if (!executor.preparePipelines(uploadedShapes,
                                       probe.pipelineLayout,
                                       shaderModules)) {
            SetError(error, "RunGpuProbeDump: preparePipelines failed");
            break;
        }

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = ctx.commandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(ctx.device, &allocInfo, &cmd) != VK_SUCCESS) {
            SetError(error, "RunGpuProbeDump: vkAllocateCommandBuffers failed");
            break;
        }

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
            SetError(error, "RunGpuProbeDump: vkBeginCommandBuffer failed");
            break;
        }

        std::array<VkClearValue, 2> clears{};
        clears[0].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
        clears[1].depthStencil = {1.0f, 0};

        VkRenderPassBeginInfo rpBegin{};
        rpBegin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpBegin.renderPass = target.renderPass;
        rpBegin.framebuffer = target.framebuffer;
        rpBegin.renderArea.extent = {viewportWidth, viewportHeight};
        rpBegin.clearValueCount = static_cast<uint32_t>(clears.size());
        rpBegin.pClearValues = clears.data();
        vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);

        TessPushConstants pc;
        pc.viewportScaleX = 2.0f / static_cast<float>(std::max(viewportWidth, 1u));
        pc.viewportScaleY = 2.0f / static_cast<float>(std::max(viewportHeight, 1u));
        pc.maxResolveLevel = static_cast<float>(skgpu::tess::kMaxResolveLevel);
        executor.execute(cmd,
                         uploadedShapes,
                         probe.pipelineLayout,
                         pc,
                         probe.descriptorSet,
                         &probeInfos);

        vkCmdEndRenderPass(cmd);
        if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
            SetError(error, "RunGpuProbeDump: vkEndCommandBuffer failed");
            break;
        }

        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &cmd;
        if (vkQueueSubmit(ctx.queue, 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS) {
            SetError(error, "RunGpuProbeDump: vkQueueSubmit failed");
            break;
        }
        if (vkQueueWaitIdle(ctx.queue) != VK_SUCCESS) {
            SetError(error, "RunGpuProbeDump: vkQueueWaitIdle failed");
            break;
        }

        std::vector<GpuProbeRecord> allRecords(totalRecordCount);
        if (!allRecords.empty()) {
            void* mapped = nullptr;
            if (vkMapMemory(ctx.device,
                            probe.probeBuffer.memory,
                            0,
                            probe.probeBuffer.sizeBytes,
                            0,
                            &mapped) != VK_SUCCESS) {
                SetError(error, "RunGpuProbeDump: vkMapMemory failed");
                break;
            }
            std::memcpy(allRecords.data(), mapped, allRecords.size() * sizeof(GpuProbeRecord));
            vkUnmapMemory(ctx.device, probe.probeBuffer.memory);
        }

        for (size_t shapeIndex = 0; shapeIndex < plans.size(); ++shapeIndex) {
            auto& shapeDump = out->shapes[shapeIndex];
            shapeDump.passes.resize(plans[shapeIndex].passes.size());
            for (size_t passIndex = 0; passIndex < plans[shapeIndex].passes.size(); ++passIndex) {
                const TessProbePassInfo& info = probeInfos[shapeIndex][passIndex];
                auto& passDump = shapeDump.passes[passIndex];
                passDump.info = info;
                const size_t recordCount =
                        static_cast<size_t>(info.vertexCount) *
                        static_cast<size_t>(std::max(info.instanceCount, 1u));
                passDump.records.clear();
                passDump.records.reserve(recordCount);
                for (size_t i = 0; i < recordCount; ++i) {
                    passDump.records.push_back(allRecords[info.recordBase + i]);
                }
            }
        }

        ok = true;
    } while (false);

    if (cmd != VK_NULL_HANDLE) {
        vkFreeCommandBuffers(ctx.device, ctx.commandPool, 1, &cmd);
    }
    for (VkShaderModule module : modules) {
        vkDestroyShaderModule(ctx.device, module, nullptr);
    }
    executor.cleanup();
    for (auto& shape : uploadedShapes) {
        DestroyTessCapturePlanGpu(ctx, &shape);
    }
    DestroyProbeGpuResources(ctx, &probe);
    DestroyHeadlessRenderTarget(ctx.device, &target);
    DestroyVulkanUploadContext(&ctx);
    return ok;
}

bool WriteGpuInputDumpFile(const std::string& dumpPath,
                           const GpuInputDump& dump,
                           std::string* error) {
    std::ofstream out(dumpPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        SetError(error, "WriteGpuInputDumpFile: failed to open output");
        return false;
    }
    const char magic[8] = {'S', 'K', 'G', 'P', 'U', 'I', 'N', '1'};
    if (!WriteRaw(&out, magic, sizeof(magic)) ||
        !WritePod(&out, dump.viewportWidth) ||
        !WritePod(&out, dump.viewportHeight)) {
        SetError(error, "WriteGpuInputDumpFile: failed to write header");
        return false;
    }
    const uint32_t shapeCount = static_cast<uint32_t>(dump.shapes.size());
    if (!WritePod(&out, shapeCount)) {
        SetError(error, "WriteGpuInputDumpFile: failed to write shape count");
        return false;
    }
    for (const GpuShapeInputDump& shape : dump.shapes) {
        const uint32_t passCount = static_cast<uint32_t>(shape.passes.size());
        if (!WritePod(&out, passCount)) {
            SetError(error, "WriteGpuInputDumpFile: failed to write pass count");
            return false;
        }
        for (const GpuPassInputDump& pass : shape.passes) {
            if (!WritePod(&out, pass.pushConstants) ||
                !WritePod(&out, pass.vertexStrideBytes) ||
                !WritePod(&out, pass.instanceStrideBytes) ||
                !WritePod(&out, pass.indexType) ||
                !WriteBytes(&out, pass.vertexBytes) ||
                !WriteBytes(&out, pass.indexBytes) ||
                !WriteBytes(&out, pass.instanceBytes)) {
                SetError(error, "WriteGpuInputDumpFile: failed while writing pass");
                return false;
            }
        }
    }
    return true;
}

bool WriteGpuProbeDumpFile(const std::string& dumpPath,
                           const GpuProbeDump& dump,
                           std::string* error) {
    std::ofstream out(dumpPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        SetError(error, "WriteGpuProbeDumpFile: failed to open output");
        return false;
    }
    const char magic[8] = {'S', 'K', 'G', 'P', 'U', 'P', 'R', '2'};
    if (!WriteRaw(&out, magic, sizeof(magic)) ||
        !WritePod(&out, dump.viewportWidth) ||
        !WritePod(&out, dump.viewportHeight)) {
        SetError(error, "WriteGpuProbeDumpFile: failed to write header");
        return false;
    }
    const uint32_t shapeCount = static_cast<uint32_t>(dump.shapes.size());
    if (!WritePod(&out, shapeCount)) {
        SetError(error, "WriteGpuProbeDumpFile: failed to write shape count");
        return false;
    }
    for (const GpuProbeShapeDump& shape : dump.shapes) {
        const uint32_t passCount = static_cast<uint32_t>(shape.passes.size());
        if (!WritePod(&out, passCount)) {
            SetError(error, "WriteGpuProbeDumpFile: failed to write pass count");
            return false;
        }
        for (const GpuProbePassDump& pass : shape.passes) {
            if (!WritePod(&out, pass.info) ||
                !WriteProbeRecords(&out, pass.records)) {
                SetError(error, "WriteGpuProbeDumpFile: failed while writing pass");
                return false;
            }
        }
    }
    return true;
}

}  // namespace skia_port
