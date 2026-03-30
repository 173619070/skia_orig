#include "SkiaPatchVkUpload.h"

#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace skia_port {

namespace {

struct BufferWithMemory {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
};

struct UploadEntry {
    enum class Kind {
        kPatchChunk,
        kFixedVertexTemplate,
        kFixedIndexTemplate,
    };

    BufferWithMemory staging;
    BufferWithMemory device;
    PatchBufferData::Chunk chunk;
    Kind kind = Kind::kPatchChunk;
    const uint8_t* srcData = nullptr;
    uint32_t copySize = 0;
};

static void move_uploaded_entries_to_output(std::vector<UploadEntry>* entries,
                                            VulkanPreparedPatchBuffers* outBuffers,
                                            VkDevice device);

static void set_error(std::string* error, const std::string& text) {
    if (error) {
        *error = text;
    }
}

static uint32_t find_memory_type(VkPhysicalDevice physicalDevice,
                                 uint32_t typeBits,
                                 VkMemoryPropertyFlags requiredProps,
                                 bool* ok) {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        const bool supported = (typeBits & (1u << i)) != 0;
        const bool hasProps = (props.memoryTypes[i].propertyFlags & requiredProps) == requiredProps;
        if (supported && hasProps) {
            if (ok) {
                *ok = true;
            }
            return i;
        }
    }
    if (ok) {
        *ok = false;
    }
    return 0;
}

static void destroy_buffer(VkDevice device, BufferWithMemory* buffer) {
    if (!buffer) {
        return;
    }
    if (buffer->buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device, buffer->buffer, nullptr);
        buffer->buffer = VK_NULL_HANDLE;
    }
    if (buffer->memory != VK_NULL_HANDLE) {
        vkFreeMemory(device, buffer->memory, nullptr);
        buffer->memory = VK_NULL_HANDLE;
    }
    buffer->size = 0;
}

static bool create_buffer_with_memory(VkPhysicalDevice physicalDevice,
                                      VkDevice device,
                                      VkDeviceSize size,
                                      VkBufferUsageFlags usage,
                                      VkMemoryPropertyFlags memoryProps,
                                      BufferWithMemory* outBuffer,
                                      std::string* error) {
    if (!outBuffer || size == 0) {
        set_error(error, "create_buffer_with_memory: invalid output or size");
        return false;
    }

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateBuffer(device, &bufferInfo, nullptr, &outBuffer->buffer) != VK_SUCCESS) {
        set_error(error, "vkCreateBuffer failed");
        return false;
    }

    VkMemoryRequirements memReq{};
    vkGetBufferMemoryRequirements(device, outBuffer->buffer, &memReq);

    bool foundMemoryType = false;
    const uint32_t memoryType = find_memory_type(
        physicalDevice, memReq.memoryTypeBits, memoryProps, &foundMemoryType);
    if (!foundMemoryType) {
        set_error(error, "No compatible Vulkan memory type for requested buffer usage");
        destroy_buffer(device, outBuffer);
        return false;
    }

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memReq.size;
    allocInfo.memoryTypeIndex = memoryType;

    if (vkAllocateMemory(device, &allocInfo, nullptr, &outBuffer->memory) != VK_SUCCESS) {
        set_error(error, "vkAllocateMemory failed");
        destroy_buffer(device, outBuffer);
        return false;
    }

    if (vkBindBufferMemory(device, outBuffer->buffer, outBuffer->memory, 0) != VK_SUCCESS) {
        set_error(error, "vkBindBufferMemory failed");
        destroy_buffer(device, outBuffer);
        return false;
    }

    outBuffer->size = size;
    return true;
}

static bool map_copy_to_buffer(VkDevice device,
                               VkDeviceMemory memory,
                               const uint8_t* srcData,
                               uint32_t copySize,
                               const char* errorText,
                               std::string* error) {
    void* mapped = nullptr;
    if (vkMapMemory(device, memory, 0, copySize, 0, &mapped) != VK_SUCCESS) {
        set_error(error, errorText);
        return false;
    }
    std::memcpy(mapped, srcData, copySize);
    vkUnmapMemory(device, memory);
    return true;
}

static bool prepare_upload_entry(const VulkanUploadContext& context,
                                 VkBufferUsageFlags deviceUsage,
                                 const char* mapErrorText,
                                 UploadEntry* entry,
                                 std::string* error) {
    if (!entry || !entry->srcData || entry->copySize == 0) {
        set_error(error, "prepare_upload_entry: invalid upload entry");
        return false;
    }

    if (!create_buffer_with_memory(context.physicalDevice,
                                   context.device,
                                   entry->copySize,
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   &entry->staging,
                                   error)) {
        return false;
    }

    if (!map_copy_to_buffer(
            context.device, entry->staging.memory, entry->srcData, entry->copySize, mapErrorText, error)) {
        destroy_buffer(context.device, &entry->staging);
        return false;
    }

    if (!create_buffer_with_memory(context.physicalDevice,
                                   context.device,
                                   entry->copySize,
                                   VK_BUFFER_USAGE_TRANSFER_DST_BIT | deviceUsage,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &entry->device,
                                   error)) {
        destroy_buffer(context.device, &entry->staging);
        return false;
    }

    return true;
}

static bool append_template_upload(const VulkanUploadContext& context,
                                   UploadEntry::Kind kind,
                                   const std::vector<uint8_t>& payload,
                                   std::vector<UploadEntry>* entries,
                                   std::string* error) {
    if (payload.empty()) {
        return true;
    }
    if (!entries) {
        set_error(error, "append_template_upload: entries is null");
        return false;
    }

    UploadEntry entry;
    entry.kind = kind;
    entry.copySize = static_cast<uint32_t>(payload.size());
    entry.srcData = payload.data();

    if (!prepare_upload_entry(context,
                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                              "vkMapMemory failed for template staging buffer",
                              &entry,
                              error)) {
        return false;
    }

    entries->push_back(std::move(entry));
    return true;
}

static bool append_patch_chunk_upload(const VulkanUploadContext& context,
                                      const PatchBufferData& patches,
                                      const PatchBufferData::Chunk& chunk,
                                      std::vector<UploadEntry>* entries,
                                      std::string* error) {
    if (!entries) {
        set_error(error, "append_patch_chunk_upload: entries is null");
        return false;
    }

    const uint64_t begin = chunk.byteOffset;
    const uint64_t end = begin + chunk.byteSize;
    if (chunk.byteSize == 0 || end > patches.data.size()) {
        set_error(error, "UploadPreparedPatchesToVulkan: invalid patch chunk range");
        return false;
    }

    UploadEntry entry;
    entry.chunk = chunk;
    entry.kind = UploadEntry::Kind::kPatchChunk;
    entry.srcData = patches.data.data() + chunk.byteOffset;
    entry.copySize = chunk.byteSize;

    if (!prepare_upload_entry(context,
                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                              "vkMapMemory failed for staging buffer",
                              &entry,
                              error)) {
        return false;
    }

    entries->push_back(std::move(entry));
    return true;
}

static bool allocate_and_begin_command_buffer(const VulkanUploadContext& context,
                                              VkCommandBuffer* outCommandBuffer,
                                              std::string* error) {
    if (!outCommandBuffer) {
        set_error(error, "allocate_and_begin_command_buffer: outCommandBuffer is null");
        return false;
    }

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = context.commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;

    if (vkAllocateCommandBuffers(context.device, &allocInfo, outCommandBuffer) != VK_SUCCESS) {
        set_error(error, "vkAllocateCommandBuffers failed");
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(*outCommandBuffer, &beginInfo) != VK_SUCCESS) {
        set_error(error, "vkBeginCommandBuffer failed");
        return false;
    }

    return true;
}

static void free_command_buffer(const VulkanUploadContext& context,
                                VkCommandBuffer* commandBuffer) {
    if (!commandBuffer || *commandBuffer == VK_NULL_HANDLE) {
        return;
    }
    vkFreeCommandBuffers(context.device, context.commandPool, 1, commandBuffer);
    *commandBuffer = VK_NULL_HANDLE;
}

static void record_upload_copies(VkCommandBuffer commandBuffer, const std::vector<UploadEntry>& entries) {
    for (const UploadEntry& entry : entries) {
        VkBufferCopy copyRegion{};
        copyRegion.size = entry.copySize;
        vkCmdCopyBuffer(commandBuffer, entry.staging.buffer, entry.device.buffer, 1, &copyRegion);
    }
}

static bool submit_and_wait_uploads(const VulkanUploadContext& context,
                                    VkCommandBuffer commandBuffer,
                                    std::string* error) {
    if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
        set_error(error, "vkEndCommandBuffer failed");
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    if (vkQueueSubmit(context.queue, 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS) {
        set_error(error, "vkQueueSubmit failed");
        return false;
    }
    if (vkQueueWaitIdle(context.queue) != VK_SUCCESS) {
        set_error(error, "vkQueueWaitIdle failed");
        return false;
    }

    return true;
}

static bool append_all_upload_entries(const VulkanUploadContext& context,
                                      const PatchBufferData& patches,
                                      std::vector<UploadEntry>* entries,
                                      std::string* error) {
    if (!entries) {
        set_error(error, "append_all_upload_entries: entries is null");
        return false;
    }

    entries->reserve(patches.chunks.size() + 2);
    for (const PatchBufferData::Chunk& chunk : patches.chunks) {
        if (!append_patch_chunk_upload(context, patches, chunk, entries, error)) {
            return false;
        }
    }

    if (!append_template_upload(context,
                                UploadEntry::Kind::kFixedVertexTemplate,
                                patches.fixedVertexBufferTemplate,
                                entries,
                                error)) {
        return false;
    }
    if (!append_template_upload(context,
                                UploadEntry::Kind::kFixedIndexTemplate,
                                patches.fixedIndexBufferTemplate,
                                entries,
                                error)) {
        return false;
    }

    return true;
}

static void destroy_upload_entries(VkDevice device,
                                   std::vector<UploadEntry>* entries,
                                   bool destroyDeviceBuffers) {
    if (!entries) {
        return;
    }
    for (UploadEntry& entry : *entries) {
        destroy_buffer(device, &entry.staging);
        if (destroyDeviceBuffers) {
            destroy_buffer(device, &entry.device);
        }
    }
}

static void destroy_patch_chunk_buffer(VkDevice device, VulkanPatchChunkBuffer* chunk) {
    if (!chunk) {
        return;
    }
    if (chunk->deviceBuffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device, chunk->deviceBuffer, nullptr);
        chunk->deviceBuffer = VK_NULL_HANDLE;
    }
    if (chunk->deviceMemory != VK_NULL_HANDLE) {
        vkFreeMemory(device, chunk->deviceMemory, nullptr);
        chunk->deviceMemory = VK_NULL_HANDLE;
    }
    chunk->basePatch = 0;
    chunk->patchCount = 0;
    chunk->byteSize = 0;
}

static void destroy_static_template_buffer(
    VkDevice device,
    VulkanPreparedPatchBuffers::StaticTemplateBuffer* buffer) {
    if (!buffer) {
        return;
    }
    if (buffer->deviceBuffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device, buffer->deviceBuffer, nullptr);
        buffer->deviceBuffer = VK_NULL_HANDLE;
    }
    if (buffer->deviceMemory != VK_NULL_HANDLE) {
        vkFreeMemory(device, buffer->deviceMemory, nullptr);
        buffer->deviceMemory = VK_NULL_HANDLE;
    }
    buffer->byteSize = 0;
}

static void reset_prepared_patch_metadata(VulkanPreparedPatchBuffers* buffers) {
    if (!buffers) {
        return;
    }
    buffers->patchStrideBytes = 0;
    buffers->patchCount = 0;
    buffers->attribMask = 0;
    buffers->requiredResolveLevel = 0;
    buffers->maxFixedCountVertexCount = 0;
}

static void move_patch_chunk_to_output(UploadEntry* entry, VulkanPatchChunkBuffer* outChunk) {
    if (!entry || !outChunk) {
        return;
    }
    outChunk->deviceBuffer = entry->device.buffer;
    outChunk->deviceMemory = entry->device.memory;
    outChunk->basePatch = entry->chunk.basePatch;
    outChunk->patchCount = entry->chunk.patchCount;
    outChunk->byteSize = entry->chunk.byteSize;
}

static void move_static_template_to_output(
    UploadEntry* entry,
    VulkanPreparedPatchBuffers::StaticTemplateBuffer* outBuffer) {
    if (!entry || !outBuffer) {
        return;
    }
    outBuffer->deviceBuffer = entry->device.buffer;
    outBuffer->deviceMemory = entry->device.memory;
    outBuffer->byteSize = entry->copySize;
}

static size_t count_entries_of_kind(const std::vector<UploadEntry>& entries, UploadEntry::Kind kind) {
    size_t count = 0;
    for (const UploadEntry& entry : entries) {
        if (entry.kind == kind) {
            ++count;
        }
    }
    return count;
}

static void move_uploaded_entry_to_output(UploadEntry* entry, VulkanPreparedPatchBuffers* outBuffers) {
    if (!entry || !outBuffers) {
        return;
    }

    if (entry->kind == UploadEntry::Kind::kPatchChunk) {
        VulkanPatchChunkBuffer outChunk;
        move_patch_chunk_to_output(entry, &outChunk);
        outBuffers->chunks.push_back(outChunk);
        return;
    }
    if (entry->kind == UploadEntry::Kind::kFixedVertexTemplate) {
        move_static_template_to_output(entry, &outBuffers->fixedVertexTemplate);
        return;
    }
    move_static_template_to_output(entry, &outBuffers->fixedIndexTemplate);
}

static void assign_prepared_patch_metadata(const PatchBufferData& patches,
                                           VulkanPreparedPatchBuffers* outBuffers) {
    if (!outBuffers) {
        return;
    }
    outBuffers->patchStrideBytes = patches.patchStrideBytes;
    outBuffers->patchCount = patches.patchCount;
    outBuffers->attribMask = patches.attribMask;
    outBuffers->requiredResolveLevel = patches.requiredResolveLevel;
    outBuffers->maxFixedCountVertexCount = patches.maxFixedCountVertexCount;
}

static bool record_submit_and_release_uploads(const VulkanUploadContext& context,
                                              const std::vector<UploadEntry>& entries,
                                              std::string* error) {
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    if (!allocate_and_begin_command_buffer(context, &commandBuffer, error)) {
        return false;
    }

    record_upload_copies(commandBuffer, entries);
    if (!submit_and_wait_uploads(context, commandBuffer, error)) {
        free_command_buffer(context, &commandBuffer);
        return false;
    }

    free_command_buffer(context, &commandBuffer);
    return true;
}

static void finalize_uploaded_buffers(const PatchBufferData& patches,
                                      std::vector<UploadEntry>* entries,
                                      VulkanPreparedPatchBuffers* outBuffers,
                                      VkDevice device) {
    move_uploaded_entries_to_output(entries, outBuffers, device);
    assign_prepared_patch_metadata(patches, outBuffers);
}

static void cleanup_failed_upload(const VulkanUploadContext& context,
                                  std::vector<UploadEntry>* entries,
                                  VulkanPreparedPatchBuffers* outBuffers) {
    destroy_upload_entries(context.device, entries, true);
    DestroyPreparedPatchBuffers(context, outBuffers);
}

static void move_uploaded_entries_to_output(std::vector<UploadEntry>* entries,
                                            VulkanPreparedPatchBuffers* outBuffers,
                                            VkDevice device) {
    if (!entries || !outBuffers) {
        return;
    }

    outBuffers->chunks.reserve(count_entries_of_kind(*entries, UploadEntry::Kind::kPatchChunk));
    for (UploadEntry& entry : *entries) {
        move_uploaded_entry_to_output(&entry, outBuffers);

        destroy_buffer(device, &entry.staging);
        entry.device.buffer = VK_NULL_HANDLE;
        entry.device.memory = VK_NULL_HANDLE;
    }
}

static void reset_context(VulkanUploadContext* context) {
    if (!context) {
        return;
    }
    context->instance = VK_NULL_HANDLE;
    context->physicalDevice = VK_NULL_HANDLE;
    context->device = VK_NULL_HANDLE;
    context->queue = VK_NULL_HANDLE;
    context->commandPool = VK_NULL_HANDLE;
}

static uint32_t choose_graphics_queue_family(VkPhysicalDevice physicalDevice, bool* ok) {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, nullptr);
    if (count == 0) {
        if (ok) {
            *ok = false;
        }
        return 0;
    }

    std::vector<VkQueueFamilyProperties> props(count);
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, props.data());

    for (uint32_t i = 0; i < count; ++i) {
        if ((props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 && props[i].queueCount > 0) {
            if (ok) {
                *ok = true;
            }
            return i;
        }
    }

    if (ok) {
        *ok = false;
    }
    return 0;
}

}  // namespace

bool CreateMinimalVulkanUploadContext(VulkanUploadContext* outContext, std::string* error) {
    if (!outContext) {
        set_error(error, "CreateMinimalVulkanUploadContext: outContext is null");
        return false;
    }
    reset_context(outContext);

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "PathMeshCopiedSkiaDemo";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "PathPatchPrepare";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo instanceInfo{};
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pApplicationInfo = &appInfo;

    if (vkCreateInstance(&instanceInfo, nullptr, &outContext->instance) != VK_SUCCESS) {
        set_error(error, "vkCreateInstance failed");
        return false;
    }

    uint32_t physicalDeviceCount = 0;
    if (vkEnumeratePhysicalDevices(outContext->instance, &physicalDeviceCount, nullptr) !=
            VK_SUCCESS ||
        physicalDeviceCount == 0) {
        set_error(error, "vkEnumeratePhysicalDevices failed or found no devices");
        DestroyVulkanUploadContext(outContext);
        return false;
    }

    std::vector<VkPhysicalDevice> physicalDevices(physicalDeviceCount);
    if (vkEnumeratePhysicalDevices(
            outContext->instance, &physicalDeviceCount, physicalDevices.data()) != VK_SUCCESS) {
        set_error(error, "vkEnumeratePhysicalDevices(list) failed");
        DestroyVulkanUploadContext(outContext);
        return false;
    }
    outContext->physicalDevice = physicalDevices[0];

    bool foundQueueFamily = false;
    const uint32_t queueFamily =
        choose_graphics_queue_family(outContext->physicalDevice, &foundQueueFamily);
    if (!foundQueueFamily) {
        set_error(error, "No compatible graphics queue family");
        DestroyVulkanUploadContext(outContext);
        return false;
    }

    const float queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    VkDeviceCreateInfo deviceInfo{};
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;

    if (vkCreateDevice(outContext->physicalDevice, &deviceInfo, nullptr, &outContext->device) !=
        VK_SUCCESS) {
        set_error(error, "vkCreateDevice failed");
        DestroyVulkanUploadContext(outContext);
        return false;
    }

    vkGetDeviceQueue(outContext->device, queueFamily, 0, &outContext->queue);
    if (outContext->queue == VK_NULL_HANDLE) {
        set_error(error, "vkGetDeviceQueue returned null");
        DestroyVulkanUploadContext(outContext);
        return false;
    }

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = queueFamily;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

    if (vkCreateCommandPool(outContext->device, &poolInfo, nullptr, &outContext->commandPool) !=
        VK_SUCCESS) {
        set_error(error, "vkCreateCommandPool failed");
        DestroyVulkanUploadContext(outContext);
        return false;
    }

    return true;
}

void DestroyVulkanUploadContext(VulkanUploadContext* context) {
    if (!context) {
        return;
    }
    if (context->device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(context->device);
    }
    if (context->commandPool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(context->device, context->commandPool, nullptr);
        context->commandPool = VK_NULL_HANDLE;
    }
    if (context->device != VK_NULL_HANDLE) {
        vkDestroyDevice(context->device, nullptr);
        context->device = VK_NULL_HANDLE;
    }
    if (context->instance != VK_NULL_HANDLE) {
        vkDestroyInstance(context->instance, nullptr);
        context->instance = VK_NULL_HANDLE;
    }
    context->physicalDevice = VK_NULL_HANDLE;
    context->queue = VK_NULL_HANDLE;
}

void DestroyPreparedPatchBuffers(const VulkanUploadContext& context,
                                 VulkanPreparedPatchBuffers* buffers) {
    if (!buffers || context.device == VK_NULL_HANDLE) {
        return;
    }
    for (VulkanPatchChunkBuffer& chunk : buffers->chunks) {
        destroy_patch_chunk_buffer(context.device, &chunk);
    }
    destroy_static_template_buffer(context.device, &buffers->fixedVertexTemplate);
    destroy_static_template_buffer(context.device, &buffers->fixedIndexTemplate);
    buffers->chunks.clear();
    reset_prepared_patch_metadata(buffers);
}

bool UploadPreparedPatchesToVulkan(const VulkanUploadContext& context,
                                   const PatchBufferData& patches,
                                   VulkanPreparedPatchBuffers* outBuffers,
                                   std::string* error) {
    if (!outBuffers) {
        set_error(error, "UploadPreparedPatchesToVulkan: outBuffers is null");
        return false;
    }
    if (context.physicalDevice == VK_NULL_HANDLE || context.device == VK_NULL_HANDLE ||
        context.queue == VK_NULL_HANDLE || context.commandPool == VK_NULL_HANDLE) {
        set_error(error, "UploadPreparedPatchesToVulkan: Vulkan context is not initialized");
        return false;
    }
    if (patches.patchStrideBytes == 0 || patches.patchCount == 0 || patches.data.empty() ||
        patches.chunks.empty()) {
        set_error(error, "UploadPreparedPatchesToVulkan: patch payload is empty");
        return false;
    }

    DestroyPreparedPatchBuffers(context, outBuffers);

    std::vector<UploadEntry> entries;
    if (!append_all_upload_entries(context, patches, &entries, error)) {
        cleanup_failed_upload(context, &entries, outBuffers);
        return false;
    }
    if (!record_submit_and_release_uploads(context, entries, error)) {
        cleanup_failed_upload(context, &entries, outBuffers);
        return false;
    }

    finalize_uploaded_buffers(patches, &entries, outBuffers, context.device);
    return true;
}

}  // namespace skia_port
