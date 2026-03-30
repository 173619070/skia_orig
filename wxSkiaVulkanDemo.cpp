#include <wx/wx.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "include/core/SkCanvas.h"
#include "include/core/SkPath.h"
#include "include/core/SkSurface.h"
#include "include/core/SkRect.h"
#include "include/core/SkPaint.h"
#include "include/core/SkFont.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPathBuilder.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/vk/GrVkDirectContext.h"
#include "include/gpu/ganesh/vk/GrVkBackendSurface.h"
#include "include/gpu/ganesh/vk/GrVkTypes.h"
#include "include/gpu/vk/VulkanBackendContext.h"
#include "include/gpu/vk/VulkanExtensions.h"
#include "include/gpu/vk/VulkanMemoryAllocator.h"

#include "src/gpu/ganesh/GrEagerVertexAllocator.h"
#include "src/gpu/ganesh/geometry/GrTriangulator.h"
#include "src/gpu/vk/vulkanmemoryallocator/VulkanMemoryAllocatorPriv.h"
#include "src/gpu/GpuTypesPriv.h"
#include "tools/gpu/vk/VkTestUtils.h"

#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_win32.h>

#ifdef _WIN32
#include <wx/msw/private.h>
#include <dwmapi.h>
#include <windowsx.h>  // For GET_X_LPARAM, GET_Y_LPARAM
#pragma comment(lib, "dwmapi.lib")
#endif

#define ACQUIRE_INST_VK_PROC(name)                                                           \
    do {                                                                                     \
    fVk##name = reinterpret_cast<PFN_vk##name>(fGetProc("vk" #name, fBackendContext.fInstance, \
                                                       VK_NULL_HANDLE));                     \
    if (fVk##name == nullptr) {                                                              \
        SkDebugf("Function ptr for vk%s could not be acquired\n", #name);                    \
    }                                                                                        \
    } while(false)

namespace {

class CpuVertexAllocator final : public GrEagerVertexAllocator {
public:
    void* lock(size_t stride, int eagerCount) override {
        fStride = stride;
        fBytes.resize(stride * static_cast<size_t>(eagerCount));
        return fBytes.empty() ? nullptr : fBytes.data();
    }

    void unlock(int actualCount) override {
        fCount = actualCount;
        fBytes.resize(fStride * static_cast<size_t>(actualCount));
    }

    const void* data() const { return fBytes.data(); }
    size_t stride() const { return fStride; }
    int count() const { return fCount; }

private:
    std::vector<uint8_t> fBytes;
    size_t fStride = 0;
    int fCount = 0;
};

struct PointBits {
    uint32_t x = 0;
    uint32_t y = 0;

    bool operator==(const PointBits& other) const {
        return x == other.x && y == other.y;
    }
};

struct PointBitsHash {
    size_t operator()(const PointBits& value) const {
        return (static_cast<size_t>(value.x) << 32) ^ static_cast<size_t>(value.y);
    }
};

static PointBits to_bits(const SkPoint& point) {
    PointBits bits;
    std::memcpy(&bits.x, &point.fX, sizeof(bits.x));
    std::memcpy(&bits.y, &point.fY, sizeof(bits.y));
    return bits;
}

static SkPath build_path_mesh_test_path() {
    SkPathBuilder builder;
    builder.setFillType(SkPathFillType::kWinding);
    builder.moveTo(100.0f, 30.0f);
    builder.cubicTo(100.0f, 23.0f, 94.0f, 17.0f, 87.0f, 17.0f);
    builder.cubicTo(80.0f, 17.0f, 74.0f, 23.0f, 74.0f, 30.0f);
    builder.cubicTo(74.0f, 37.0f, 80.0f, 43.0f, 87.0f, 43.0f);
    builder.lineTo(100.0f, 56.0f);
    builder.lineTo(113.0f, 43.0f);
    builder.cubicTo(120.0f, 43.0f, 126.0f, 37.0f, 126.0f, 30.0f);
    builder.cubicTo(126.0f, 23.0f, 120.0f, 17.0f, 113.0f, 17.0f);
    builder.cubicTo(106.0f, 17.0f, 100.0f, 23.0f, 100.0f, 30.0f);
    builder.close();
    return builder.detach();
}

static bool run_path_mesh_smoke_test(std::string* summary, std::string* error) {
    constexpr float kFlattenTolerance = 0.25f;

    SkPath path = build_path_mesh_test_path();
    SkRect clipBounds = path.computeTightBounds();
    if (clipBounds.isEmpty()) {
        clipBounds = path.getBounds();
    }
    clipBounds.outset(1.0f, 1.0f);

    CpuVertexAllocator allocator;
    bool isLinear = false;
    const int pointCount = GrTriangulator::PathToTriangles(
        path, kFlattenTolerance, clipBounds, &allocator, &isLinear);
    if (pointCount <= 0) {
        if (error) {
            *error = "GrTriangulator::PathToTriangles returned no vertices.";
        }
        return false;
    }
    if (allocator.stride() != sizeof(SkPoint)) {
        if (error) {
            *error = "Unexpected vertex stride from GrTriangulator.";
        }
        return false;
    }
    if (allocator.count() != pointCount) {
        if (error) {
            *error = "Allocator vertex count mismatch.";
        }
        return false;
    }

    const SkPoint* points = static_cast<const SkPoint*>(allocator.data());
    std::vector<SkPoint> uniqueVertices;
    std::vector<uint32_t> indices;
    std::unordered_map<PointBits, uint32_t, PointBitsHash> pointLookup;
    uniqueVertices.reserve(static_cast<size_t>(pointCount));
    indices.reserve(static_cast<size_t>(pointCount));

    for (int i = 0; i < pointCount; ++i) {
        const PointBits bits = to_bits(points[i]);
        auto it = pointLookup.find(bits);
        uint32_t index;
        if (it == pointLookup.end()) {
            index = static_cast<uint32_t>(uniqueVertices.size());
            uniqueVertices.push_back(points[i]);
            pointLookup.emplace(bits, index);
        } else {
            index = it->second;
        }
        indices.push_back(index);
    }

    std::ostringstream out;
    out << "PathMesh smoke test: vertices=" << uniqueVertices.size()
        << ", indices=" << indices.size()
        << ", triangles=" << (indices.size() / 3);
    const size_t triangleCount = indices.size() / 3;
    const size_t maxPrint = std::min<size_t>(triangleCount, 5);
    for (size_t i = 0; i < maxPrint; ++i) {
        out << " | tri[" << i << "]="
            << indices[i * 3 + 0] << ","
            << indices[i * 3 + 1] << ","
            << indices[i * 3 + 2];
    }
    if (summary) {
        *summary = out.str();
    }
    return true;
}

static void emit_startup_log(const std::string& text) {
#ifdef _WIN32
    std::string line = text + "\n";
    OutputDebugStringA(line.c_str());
#endif
    wxLogMessage("%s", text.c_str());
}

}  // namespace

// Vulkan-enabled Skia Panel with Swapchain
class SkiaVulkanPanel : public wxPanel {
public:
    SkiaVulkanPanel(wxWindow* parent) 
        : wxPanel(parent, wxID_ANY)
        , fContext(nullptr)
        , fVkDestroyInstance(nullptr)
        , fVkDestroyDebugUtilsMessengerEXT(nullptr)
        , fVkDestroyDevice(nullptr)
        , fVkDestroySurfaceKHR(nullptr)
        , fVkDestroySwapchainKHR(nullptr)
        , fVkGetPhysicalDeviceSurfaceSupportKHR(nullptr)
        , fVkGetPhysicalDeviceSurfaceCapabilitiesKHR(nullptr)
        , fVkGetPhysicalDeviceSurfaceFormatsKHR(nullptr)
        , fVkGetPhysicalDeviceSurfacePresentModesKHR(nullptr)
        , fVkCreateSwapchainKHR(nullptr)
        , fVkGetSwapchainImagesKHR(nullptr)
        , fVkAcquireNextImageKHR(nullptr)
        , fVkQueuePresentKHR(nullptr)
        , fVkCreateSemaphore(nullptr)
        , fVkDestroySemaphore(nullptr)
        , fVkCreateFence(nullptr)
        , fVkDestroyFence(nullptr)
        , fVkWaitForFences(nullptr)
        , fVkResetFences(nullptr)
        , fDebugMessenger(VK_NULL_HANDLE)
        , fSurface(VK_NULL_HANDLE)
        , fSwapchain(VK_NULL_HANDLE)
        , fCommandPool(VK_NULL_HANDLE)
        , fCommandBuffer(VK_NULL_HANDLE)
        , fImageAvailableSemaphore(VK_NULL_HANDLE)
        , fRenderFinishedSemaphore(VK_NULL_HANDLE)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &SkiaVulkanPanel::OnPaint, this);
        Bind(wxEVT_SIZE, &SkiaVulkanPanel::OnSize, this);
        
        InitVulkan();
    }

    ~SkiaVulkanPanel() {
        CleanupVulkan();
    }

private:
    sk_sp<GrDirectContext> fContext;
    skgpu::VulkanBackendContext fBackendContext;
    VkDebugUtilsMessengerEXT fDebugMessenger;
    std::unique_ptr<skgpu::VulkanExtensions> fExtensions;
    std::unique_ptr<sk_gpu_test::TestVkFeatures> fFeatures;
    
    // Vulkan function pointers
    skgpu::VulkanGetProc fGetProc;
    PFN_vkDestroyInstance fVkDestroyInstance;
    PFN_vkDestroyDebugUtilsMessengerEXT fVkDestroyDebugUtilsMessengerEXT;
    PFN_vkDestroyDevice fVkDestroyDevice;
    PFN_vkDestroySurfaceKHR fVkDestroySurfaceKHR;
    PFN_vkDestroySwapchainKHR fVkDestroySwapchainKHR;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR fVkGetPhysicalDeviceSurfaceSupportKHR;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR fVkGetPhysicalDeviceSurfaceCapabilitiesKHR;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR fVkGetPhysicalDeviceSurfaceFormatsKHR;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR fVkGetPhysicalDeviceSurfacePresentModesKHR;
    PFN_vkCreateSwapchainKHR fVkCreateSwapchainKHR;
    PFN_vkGetSwapchainImagesKHR fVkGetSwapchainImagesKHR;
    PFN_vkAcquireNextImageKHR fVkAcquireNextImageKHR;
    PFN_vkQueuePresentKHR fVkQueuePresentKHR;
    PFN_vkCreateSemaphore fVkCreateSemaphore;
    PFN_vkDestroySemaphore fVkDestroySemaphore;
    PFN_vkCreateFence fVkCreateFence;
    PFN_vkDestroyFence fVkDestroyFence;
    PFN_vkWaitForFences fVkWaitForFences;
    PFN_vkResetFences fVkResetFences;
    PFN_vkCreateCommandPool fVkCreateCommandPool;
    PFN_vkDestroyCommandPool fVkDestroyCommandPool;
    PFN_vkAllocateCommandBuffers fVkAllocateCommandBuffers;
    PFN_vkBeginCommandBuffer fVkBeginCommandBuffer;
    PFN_vkEndCommandBuffer fVkEndCommandBuffer;
    PFN_vkCmdPipelineBarrier fVkCmdPipelineBarrier;
    PFN_vkCmdBlitImage fVkCmdBlitImage;
    PFN_vkQueueSubmit fVkQueueSubmit;
    
    // Swapchain resources
    VkSurfaceKHR fSurface;
    VkSwapchainKHR fSwapchain;
    VkFormat fSwapchainFormat;
    VkExtent2D fSwapchainExtent;
    std::vector<VkImage> fSwapchainImages;
    sk_sp<SkSurface> fRenderSurface;  // Single offscreen render surface
    
    // Command buffer for blit operations
    VkCommandPool fCommandPool;
    VkCommandBuffer fCommandBuffer;
    
    // Synchronization
    VkSemaphore fImageAvailableSemaphore;
    VkSemaphore fRenderFinishedSemaphore;

    bool InitVulkan() {
        fExtensions = std::make_unique<skgpu::VulkanExtensions>();
        fFeatures = std::make_unique<sk_gpu_test::TestVkFeatures>();

        // Load Vulkan library and create instance/device
        PFN_vkGetInstanceProcAddr instProc;
        if (!sk_gpu_test::LoadVkLibraryAndGetProcAddrFuncs(&instProc)) {
            wxLogError("Failed to load Vulkan library");
            return false;
        }

        fBackendContext.fInstance = VK_NULL_HANDLE;
        fBackendContext.fDevice = VK_NULL_HANDLE;

        if (!sk_gpu_test::CreateVkBackendContext(
                    instProc, &fBackendContext, fExtensions.get(), fFeatures.get(), &fDebugMessenger)) {
            wxLogError("Failed to create Vulkan backend context");
            return false;
        }

        fGetProc = fBackendContext.fGetProc;
        ACQUIRE_INST_VK_PROC(DestroyInstance);
        if (fDebugMessenger != VK_NULL_HANDLE) {
            ACQUIRE_INST_VK_PROC(DestroyDebugUtilsMessengerEXT);
        }
        ACQUIRE_INST_VK_PROC(DestroyDevice);
        ACQUIRE_INST_VK_PROC(DestroySurfaceKHR);
        ACQUIRE_INST_VK_PROC(DestroySwapchainKHR);
        ACQUIRE_INST_VK_PROC(GetPhysicalDeviceSurfaceSupportKHR);
        ACQUIRE_INST_VK_PROC(GetPhysicalDeviceSurfaceCapabilitiesKHR);
        ACQUIRE_INST_VK_PROC(GetPhysicalDeviceSurfaceFormatsKHR);
        ACQUIRE_INST_VK_PROC(GetPhysicalDeviceSurfacePresentModesKHR);
        ACQUIRE_INST_VK_PROC(CreateSwapchainKHR);
        ACQUIRE_INST_VK_PROC(GetSwapchainImagesKHR);
        ACQUIRE_INST_VK_PROC(AcquireNextImageKHR);
        ACQUIRE_INST_VK_PROC(QueuePresentKHR);
        ACQUIRE_INST_VK_PROC(CreateSemaphore);
        ACQUIRE_INST_VK_PROC(DestroySemaphore);
        ACQUIRE_INST_VK_PROC(CreateFence);
        ACQUIRE_INST_VK_PROC(DestroyFence);
        ACQUIRE_INST_VK_PROC(WaitForFences);
        ACQUIRE_INST_VK_PROC(ResetFences);
        ACQUIRE_INST_VK_PROC(CreateCommandPool);
        ACQUIRE_INST_VK_PROC(DestroyCommandPool);
        ACQUIRE_INST_VK_PROC(AllocateCommandBuffers);
        ACQUIRE_INST_VK_PROC(BeginCommandBuffer);
        ACQUIRE_INST_VK_PROC(EndCommandBuffer);
        ACQUIRE_INST_VK_PROC(CmdPipelineBarrier);
        ACQUIRE_INST_VK_PROC(CmdBlitImage);
        ACQUIRE_INST_VK_PROC(QueueSubmit);

        fBackendContext.fMemoryAllocator = skgpu::VulkanMemoryAllocators::Make(
                fBackendContext, skgpu::ThreadSafe::kNo);

        // Create GrDirectContext
        fContext = GrDirectContexts::MakeVulkan(fBackendContext);
        if (!fContext) {
            wxLogError("Failed to create Vulkan GrDirectContext");
            CleanupVulkan();
            return false;
        }

        // Create Win32 surface
        if (!CreateSurface()) {
            wxLogError("Failed to create Vulkan surface");
            CleanupVulkan();
            return false;
        }

        // Create synchronization objects
        VkSemaphoreCreateInfo semaphoreInfo = {};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        
        if (fVkCreateSemaphore(fBackendContext.fDevice, &semaphoreInfo, nullptr, &fImageAvailableSemaphore) != VK_SUCCESS ||
            fVkCreateSemaphore(fBackendContext.fDevice, &semaphoreInfo, nullptr, &fRenderFinishedSemaphore) != VK_SUCCESS) {
            wxLogError("Failed to create semaphores");
            CleanupVulkan();
            return false;
        }

        // Create command pool
        VkCommandPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = fBackendContext.fGraphicsQueueIndex;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        
        if (fVkCreateCommandPool(fBackendContext.fDevice, &poolInfo, nullptr, &fCommandPool) != VK_SUCCESS) {
            wxLogError("Failed to create command pool");
            CleanupVulkan();
            return false;
        }

        // Allocate command buffer
        VkCommandBufferAllocateInfo allocInfo = {};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = fCommandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        
        if (fVkAllocateCommandBuffers(fBackendContext.fDevice, &allocInfo, &fCommandBuffer) != VK_SUCCESS) {
            wxLogError("Failed to allocate command buffer");
            CleanupVulkan();
            return false;
        }

        return true;
    }

    bool CreateSurface() {
#ifdef _WIN32
        HWND hwnd = GetHWND();
        if (!hwnd) {
            wxLogError("Failed to get HWND");
            return false;
        }

        VkWin32SurfaceCreateInfoKHR createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        createInfo.hwnd = hwnd;
        createInfo.hinstance = GetModuleHandle(nullptr);

        PFN_vkCreateWin32SurfaceKHR vkCreateWin32SurfaceKHR = 
            reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(
                fGetProc("vkCreateWin32SurfaceKHR", fBackendContext.fInstance, VK_NULL_HANDLE));
        
        if (!vkCreateWin32SurfaceKHR) {
            wxLogError("Failed to get vkCreateWin32SurfaceKHR");
            return false;
        }

        if (vkCreateWin32SurfaceKHR(fBackendContext.fInstance, &createInfo, nullptr, &fSurface) != VK_SUCCESS) {
            wxLogError("Failed to create Win32 surface");
            return false;
        }

        // Verify surface support
        VkBool32 supported = false;
        fVkGetPhysicalDeviceSurfaceSupportKHR(fBackendContext.fPhysicalDevice, 
                                              fBackendContext.fGraphicsQueueIndex, 
                                              fSurface, &supported);
        if (!supported) {
            wxLogError("Surface not supported by physical device");
            return false;
        }

        return true;
#else
        wxLogError("Platform not supported");
        return false;
#endif
    }

    bool CreateSwapchain(int width, int height) {
        if (width <= 0 || height <= 0) return false;

        wxLogMessage("Creating swapchain: %dx%d", width, height);

        // Get surface capabilities
        VkSurfaceCapabilitiesKHR capabilities;
        fVkGetPhysicalDeviceSurfaceCapabilitiesKHR(fBackendContext.fPhysicalDevice, fSurface, &capabilities);

        wxLogMessage("Surface capabilities: min=%dx%d, max=%dx%d, current=%dx%d",
                     capabilities.minImageExtent.width, capabilities.minImageExtent.height,
                     capabilities.maxImageExtent.width, capabilities.maxImageExtent.height,
                     capabilities.currentExtent.width, capabilities.currentExtent.height);

        // Choose surface format
        uint32_t formatCount;
        fVkGetPhysicalDeviceSurfaceFormatsKHR(fBackendContext.fPhysicalDevice, fSurface, &formatCount, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(formatCount);
        fVkGetPhysicalDeviceSurfaceFormatsKHR(fBackendContext.fPhysicalDevice, fSurface, &formatCount, formats.data());

        VkSurfaceFormatKHR surfaceFormat = formats[0];
        for (const auto& format : formats) {
            if (format.format == VK_FORMAT_B8G8R8A8_UNORM && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                surfaceFormat = format;
                break;
            }
        }
        fSwapchainFormat = surfaceFormat.format;

        // Choose present mode
        uint32_t presentModeCount;
        fVkGetPhysicalDeviceSurfacePresentModesKHR(fBackendContext.fPhysicalDevice, fSurface, &presentModeCount, nullptr);
        std::vector<VkPresentModeKHR> presentModes(presentModeCount);
        fVkGetPhysicalDeviceSurfacePresentModesKHR(fBackendContext.fPhysicalDevice, fSurface, &presentModeCount, presentModes.data());

        VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
        for (const auto& mode : presentModes) {
            if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
                presentMode = mode;
                break;
            }
        }

        // Choose extent
        fSwapchainExtent = capabilities.currentExtent;
        if (fSwapchainExtent.width == UINT32_MAX) {
            fSwapchainExtent.width = std::clamp(static_cast<uint32_t>(width), 
                                                 capabilities.minImageExtent.width, 
                                                 capabilities.maxImageExtent.width);
            fSwapchainExtent.height = std::clamp(static_cast<uint32_t>(height), 
                                                  capabilities.minImageExtent.height, 
                                                  capabilities.maxImageExtent.height);
        }

        uint32_t imageCount = capabilities.minImageCount + 1;
        if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount) {
            imageCount = capabilities.maxImageCount;
        }

        // Create swapchain
        VkSwapchainCreateInfoKHR createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        createInfo.surface = fSurface;
        createInfo.minImageCount = imageCount;
        createInfo.imageFormat = surfaceFormat.format;
        createInfo.imageColorSpace = surfaceFormat.colorSpace;
        createInfo.imageExtent = fSwapchainExtent;
        createInfo.imageArrayLayers = 1;
        createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        createInfo.preTransform = capabilities.currentTransform;
        createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        createInfo.presentMode = presentMode;
        createInfo.clipped = VK_TRUE;
        createInfo.oldSwapchain = VK_NULL_HANDLE;

        if (fVkCreateSwapchainKHR(fBackendContext.fDevice, &createInfo, nullptr, &fSwapchain) != VK_SUCCESS) {
            wxLogError("Failed to create swapchain");
            return false;
        }

        // Get swapchain images
        fVkGetSwapchainImagesKHR(fBackendContext.fDevice, fSwapchain, &imageCount, nullptr);
        fSwapchainImages.resize(imageCount);
        fVkGetSwapchainImagesKHR(fBackendContext.fDevice, fSwapchain, &imageCount, fSwapchainImages.data());

        // Create Skia surface for offscreen rendering
        SkImageInfo imageInfo = SkImageInfo::Make(
            fSwapchainExtent.width, fSwapchainExtent.height,
            kBGRA_8888_SkColorType, kPremul_SkAlphaType);
        
        fRenderSurface = SkSurfaces::RenderTarget(
            fContext.get(), skgpu::Budgeted::kYes, imageInfo);
        
        if (!fRenderSurface) {
            wxLogError("Failed to create offscreen render surface");
            return false;
        }
        
        wxLogMessage("Successfully created offscreen Skia surface for %zu swapchain images", 
                     fSwapchainImages.size());

        return true;
    }

    void DestroySwapchain() {
        fRenderSurface.reset();
        
        if (fSwapchain != VK_NULL_HANDLE) {
            fVkDestroySwapchainKHR(fBackendContext.fDevice, fSwapchain, nullptr);
            fSwapchain = VK_NULL_HANDLE;
        }
        
        fSwapchainImages.clear();
    }

    void CleanupVulkan() {
        // Wait for device to be idle
        if (fBackendContext.fDevice) {
            PFN_vkDeviceWaitIdle vkDeviceWaitIdle = 
                reinterpret_cast<PFN_vkDeviceWaitIdle>(
                    fGetProc("vkDeviceWaitIdle", VK_NULL_HANDLE, fBackendContext.fDevice));
            if (vkDeviceWaitIdle) {
                vkDeviceWaitIdle(fBackendContext.fDevice);
            }
        }

        // Destroy swapchain
        DestroySwapchain();

        // Destroy command pool (this also frees command buffers)
        if (fCommandPool != VK_NULL_HANDLE) {
            fVkDestroyCommandPool(fBackendContext.fDevice, fCommandPool, nullptr);
            fCommandPool = VK_NULL_HANDLE;
            fCommandBuffer = VK_NULL_HANDLE;
        }

        // Destroy synchronization objects
        if (fImageAvailableSemaphore != VK_NULL_HANDLE) {
            fVkDestroySemaphore(fBackendContext.fDevice, fImageAvailableSemaphore, nullptr);
            fImageAvailableSemaphore = VK_NULL_HANDLE;
        }
        if (fRenderFinishedSemaphore != VK_NULL_HANDLE) {
            fVkDestroySemaphore(fBackendContext.fDevice, fRenderFinishedSemaphore, nullptr);
            fRenderFinishedSemaphore = VK_NULL_HANDLE;
        }

        // CRITICAL: Must release context before destroying device
        fContext.reset();
        
        // Release the memory allocator explicitly
        fBackendContext.fMemoryAllocator.reset();

        // Destroy surface
        if (fSurface != VK_NULL_HANDLE) {
            fVkDestroySurfaceKHR(fBackendContext.fInstance, fSurface, nullptr);
            fSurface = VK_NULL_HANDLE;
        }

        if (fVkDestroyDevice && fBackendContext.fDevice) {
            fVkDestroyDevice(fBackendContext.fDevice, nullptr);
            fBackendContext.fDevice = VK_NULL_HANDLE;
        }
        if (fVkDestroyDebugUtilsMessengerEXT && fDebugMessenger != VK_NULL_HANDLE) {
            fVkDestroyDebugUtilsMessengerEXT(fBackendContext.fInstance, fDebugMessenger, nullptr);
            fDebugMessenger = VK_NULL_HANDLE;
        }
        if (fVkDestroyInstance && fBackendContext.fInstance) {
            fVkDestroyInstance(fBackendContext.fInstance, nullptr);
            fBackendContext.fInstance = VK_NULL_HANDLE;
        }
    }

    void OnSize(wxSizeEvent& event) {
        if (fContext && fSurface != VK_NULL_HANDLE) {
            wxSize size = GetClientSize();
            if (size.x > 0 && size.y > 0) {
                // Recreate swapchain on resize
                DestroySwapchain();
                CreateSwapchain(size.x, size.y);
            }
        }
        Refresh();
        event.Skip();
    }

    void OnPaint(wxPaintEvent& event) {
        if (!fContext || fSwapchain == VK_NULL_HANDLE) {
            // Need to create swapchain on first paint
            wxSize size = GetClientSize();
            if (size.x > 0 && size.y > 0 && fSurface != VK_NULL_HANDLE) {
                CreateSwapchain(size.x, size.y);
            }
            
            if (fSwapchain == VK_NULL_HANDLE) {
                return;
            }
        }

        // Acquire next image from swapchain
        uint32_t imageIndex;
        VkResult result = fVkAcquireNextImageKHR(fBackendContext.fDevice, fSwapchain, 
                                                  UINT64_MAX, fImageAvailableSemaphore, 
                                                  VK_NULL_HANDLE, &imageIndex);

        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
            wxSize size = GetClientSize();
            DestroySwapchain();
            CreateSwapchain(size.x, size.y);
            return;
        } else if (result != VK_SUCCESS) {
            wxLogError("Failed to acquire swapchain image");
            return;
        }

        // Get the offscreen Skia surface
        if (!fRenderSurface) {
            wxLogError("Invalid Skia surface");
            return;
        }

        SkCanvas* canvas = fRenderSurface->getCanvas();
        
        // Draw content to offscreen surface
        DrawContent(canvas, fSwapchainExtent.width, fSwapchainExtent.height);

        // Flush Skia rendering
        fContext->flush(fRenderSurface.get());
        fContext->submit();

        // Get the VkImage from Skia surface
        GrBackendRenderTarget backendRT = SkSurfaces::GetBackendRenderTarget(
            fRenderSurface.get(), SkSurfaces::BackendHandleAccess::kFlushRead);
        
        if (!backendRT.isValid()) {
            wxLogError("Failed to get backend render target");
            return;
        }

        GrVkImageInfo imageInfo;
        if (!GrBackendRenderTargets::GetVkImageInfo(backendRT, &imageInfo)) {
            wxLogError("Failed to get Vulkan image info");
            return;
        }

        VkImage srcImage = imageInfo.fImage;
        VkImage dstImage = fSwapchainImages[imageIndex];

        // Record blit command
        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        
        fVkBeginCommandBuffer(fCommandBuffer, &beginInfo);

        // Transition source image to TRANSFER_SRC_OPTIMAL
        VkImageMemoryBarrier srcBarrier = {};
        srcBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        srcBarrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        srcBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        srcBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        srcBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        srcBarrier.image = srcImage;
        srcBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        srcBarrier.subresourceRange.baseMipLevel = 0;
        srcBarrier.subresourceRange.levelCount = 1;
        srcBarrier.subresourceRange.baseArrayLayer = 0;
        srcBarrier.subresourceRange.layerCount = 1;
        srcBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        srcBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

        fVkCmdPipelineBarrier(fCommandBuffer,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &srcBarrier);

        // Transition destination image to TRANSFER_DST_OPTIMAL
        VkImageMemoryBarrier dstBarrier = {};
        dstBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        dstBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        dstBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        dstBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        dstBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        dstBarrier.image = dstImage;
        dstBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        dstBarrier.subresourceRange.baseMipLevel = 0;
        dstBarrier.subresourceRange.levelCount = 1;
        dstBarrier.subresourceRange.baseArrayLayer = 0;
        dstBarrier.subresourceRange.layerCount = 1;
        dstBarrier.srcAccessMask = 0;
        dstBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

        fVkCmdPipelineBarrier(fCommandBuffer,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &dstBarrier);

        // Blit image
        VkImageBlit blitRegion = {};
        blitRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blitRegion.srcSubresource.layerCount = 1;
        blitRegion.srcOffsets[1].x = fSwapchainExtent.width;
        blitRegion.srcOffsets[1].y = fSwapchainExtent.height;
        blitRegion.srcOffsets[1].z = 1;
        blitRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blitRegion.dstSubresource.layerCount = 1;
        blitRegion.dstOffsets[1].x = fSwapchainExtent.width;
        blitRegion.dstOffsets[1].y = fSwapchainExtent.height;
        blitRegion.dstOffsets[1].z = 1;

        fVkCmdBlitImage(fCommandBuffer,
            srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            dstImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &blitRegion, VK_FILTER_NEAREST);

        // Transition source back to COLOR_ATTACHMENT_OPTIMAL
        srcBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        srcBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        srcBarrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        srcBarrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        fVkCmdPipelineBarrier(fCommandBuffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            0, 0, nullptr, 0, nullptr, 1, &srcBarrier);

        // Transition destination to PRESENT_SRC
        dstBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        dstBarrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        dstBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        dstBarrier.dstAccessMask = 0;

        fVkCmdPipelineBarrier(fCommandBuffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            0, 0, nullptr, 0, nullptr, 1, &dstBarrier);

        fVkEndCommandBuffer(fCommandBuffer);

        // Submit command buffer
        VkSubmitInfo submitInfo = {};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &fCommandBuffer;
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = &fImageAvailableSemaphore;
        VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_TRANSFER_BIT};
        submitInfo.pWaitDstStageMask = waitStages;
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = &fRenderFinishedSemaphore;

        if (fVkQueueSubmit(fBackendContext.fQueue, 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS) {
            wxLogError("Failed to submit command buffer");
            return;
        }

        // Present
        VkPresentInfoKHR presentInfo = {};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = &fRenderFinishedSemaphore;
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &fSwapchain;
        presentInfo.pImageIndices = &imageIndex;

        result = fVkQueuePresentKHR(fBackendContext.fQueue, &presentInfo);

        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
            wxSize size = GetClientSize();
            DestroySwapchain();
            CreateSwapchain(size.x, size.y);
        }
    }

    void DrawContent(SkCanvas* canvas, int width, int height) {
        // Clear background to white for better visibility
        canvas->clear(SK_ColorWHITE);

        // ========================================
        // 示例 1: 简单矩形路径 (Winding 规则)
        // ========================================
        {
            SkPath path = SkPath::Rect(SkRect::MakeXYWH(50, 50, 150, 100));
            
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(0xFF4CAF50);  // 绿色
            canvas->drawPath(path, paint);
            
            // 标签
            SkFont font(nullptr, 14);
            paint.setColor(SK_ColorBLACK);
            canvas->drawString("1. Simple Rect (Winding)", 50, 170, font, paint);
        }

        // ========================================
        // 示例 2: 重叠矩形 - Winding vs EvenOdd
        // ========================================
        {
            // Winding 规则（左侧）
            SkPathBuilder builderWinding;
            builderWinding.setFillType(SkPathFillType::kWinding);
            builderWinding.addRect(SkRect::MakeXYWH(250, 50, 100, 100));
            builderWinding.addRect(SkRect::MakeXYWH(300, 80, 100, 100));
            SkPath pathWinding = builderWinding.detach();
            
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(0xFF2196F3);  // 蓝色
            canvas->drawPath(pathWinding, paint);
            
            SkFont font(nullptr, 14);
            paint.setColor(SK_ColorBLACK);
            canvas->drawString("2a. Overlapping", 250, 200, font, paint);
            canvas->drawString("    (Winding)", 250, 215, font, paint);
            
            // EvenOdd 规则（右侧）
            SkPathBuilder builderEvenOdd;
            builderEvenOdd.setFillType(SkPathFillType::kEvenOdd);
            builderEvenOdd.addRect(SkRect::MakeXYWH(450, 50, 100, 100));
            builderEvenOdd.addRect(SkRect::MakeXYWH(500, 80, 100, 100));
            SkPath pathEvenOdd = builderEvenOdd.detach();
            
            paint.setColor(0xFFFF9800);  // 橙色
            canvas->drawPath(pathEvenOdd, paint);
            
            paint.setColor(SK_ColorBLACK);
            canvas->drawString("2b. Overlapping", 450, 200, font, paint);
            canvas->drawString("    (EvenOdd)", 450, 215, font, paint);
        }

        // ========================================
        // 示例 3: 贝塞尔曲线路径（需要展平）
        // ========================================
        {
            SkPathBuilder builder;
            builder.setFillType(SkPathFillType::kWinding);
            builder.moveTo(50, 250);
            // 二次贝塞尔曲线
            builder.quadTo(150, 200, 250, 250);
            // 三次贝塞尔曲线
            builder.cubicTo(300, 300, 350, 200, 400, 250);
            builder.lineTo(400, 350);
            builder.lineTo(50, 350);
            builder.close();
            SkPath path = builder.detach();
            
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(0xFFE91E63);  // 粉色
            canvas->drawPath(path, paint);
            
            // 绘制控制点（调试用）
            paint.setColor(SK_ColorRED);
            paint.setStyle(SkPaint::kStroke_Style);
            paint.setStrokeWidth(1);
            canvas->drawLine(50, 250, 150, 200, paint);
            canvas->drawLine(150, 200, 250, 250, paint);
            canvas->drawLine(250, 250, 300, 300, paint);
            canvas->drawLine(300, 300, 350, 200, paint);
            canvas->drawLine(350, 200, 400, 250, paint);
            
            SkFont font(nullptr, 14);
            paint.setStyle(SkPaint::kFill_Style);
            paint.setColor(SK_ColorBLACK);
            canvas->drawString("3. Bezier Curves (Flattened)", 50, 370, font, paint);
        }

        // ========================================
        // 示例 4: 星形路径（测试 Y-单调分解）
        // ========================================
        {
            SkPathBuilder builder;
            builder.setFillType(SkPathFillType::kWinding);
            
            float cx = 550, cy = 300;
            float outerRadius = 60;
            float innerRadius = 25;
            int points = 5;
            
            for (int i = 0; i < points * 2; i++) {
                float angle = -SK_ScalarPI / 2 + i * SK_ScalarPI / points;
                float radius = (i % 2 == 0) ? outerRadius : innerRadius;
                float x = cx + radius * std::cos(angle);
                float y = cy + radius * std::sin(angle);
                
                if (i == 0) {
                    builder.moveTo(x, y);
                } else {
                    builder.lineTo(x, y);
                }
            }
            builder.close();
            SkPath path = builder.detach();
            
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(0xFFFFEB3B);  // 黄色
            canvas->drawPath(path, paint);
            
            SkFont font(nullptr, 14);
            paint.setColor(SK_ColorBLACK);
            canvas->drawString("4. Star (Y-Monotone)", 490, 380, font, paint);
        }

        // ========================================
        // 示例 5: 复杂 SVG 路径（心形）
        // ========================================
        {
            SkPathBuilder builder;
            builder.setFillType(SkPathFillType::kWinding);
            
            // SVG 心形路径
            float scale = 0.3f;
            float offsetX = 100;
            float offsetY = 420;
            
            builder.moveTo(offsetX + 100*scale, offsetY + 30*scale);
            builder.cubicTo(offsetX + 100*scale, offsetY + 23*scale, 
                        offsetX + 94*scale, offsetY + 17*scale, 
                        offsetX + 87*scale, offsetY + 17*scale);
            builder.cubicTo(offsetX + 80*scale, offsetY + 17*scale, 
                        offsetX + 74*scale, offsetY + 23*scale, 
                        offsetX + 74*scale, offsetY + 30*scale);
            builder.cubicTo(offsetX + 74*scale, offsetY + 37*scale, 
                        offsetX + 80*scale, offsetY + 43*scale, 
                        offsetX + 87*scale, offsetY + 43*scale);
            builder.lineTo(offsetX + 100*scale, offsetY + 56*scale);
            builder.lineTo(offsetX + 113*scale, offsetY + 43*scale);
            builder.cubicTo(offsetX + 120*scale, offsetY + 43*scale, 
                        offsetX + 126*scale, offsetY + 37*scale, 
                        offsetX + 126*scale, offsetY + 30*scale);
            builder.cubicTo(offsetX + 126*scale, offsetY + 23*scale, 
                        offsetX + 120*scale, offsetY + 17*scale, 
                        offsetX + 113*scale, offsetY + 17*scale);
            builder.cubicTo(offsetX + 106*scale, offsetY + 17*scale, 
                        offsetX + 100*scale, offsetY + 23*scale, 
                        offsetX + 100*scale, offsetY + 30*scale);
            builder.close();
            SkPath path = builder.detach();
            
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(0xFFF44336);  // 红色
            canvas->drawPath(path, paint);
            
            SkFont font(nullptr, 14);
            paint.setColor(SK_ColorBLACK);
            canvas->drawString("5. SVG Heart Path", 70, 455, font, paint);
        }

        // ========================================
        // 示例 6: 圆形（圆弧展平）
        // ========================================
        {
            SkPath path = SkPath::Circle(300, 480, 40);
            
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(0xFF9C27B0);  // 紫色
            canvas->drawPath(path, paint);
            
            SkFont font(nullptr, 14);
            paint.setColor(SK_ColorBLACK);
            canvas->drawString("6. Circle (Arc Flattening)", 240, 535, font, paint);
        }

        // ========================================
        // 示例 7: 带孔的路径（EvenOdd 规则）
        // ========================================
        {
            SkPathBuilder builder;
            builder.setFillType(SkPathFillType::kEvenOdd);
            // 外部矩形
            builder.addRect(SkRect::MakeXYWH(450, 420, 120, 120));
            // 内部矩形（孔）
            builder.addRect(SkRect::MakeXYWH(480, 450, 60, 60));
            SkPath path = builder.detach();
            
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(0xFF00BCD4);  // 青色
            canvas->drawPath(path, paint);
            
            SkFont font(nullptr, 14);
            paint.setColor(SK_ColorBLACK);
            canvas->drawString("7. Donut (EvenOdd)", 450, 555, font, paint);
        }

        // ========================================
        // 调试信息
        // ========================================
        {
            SkFont font(nullptr, 16);
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(SK_ColorBLACK);
            
            canvas->drawString("Skia Path Rendering Examples - Set breakpoints to debug!", 
                             10, height - 10, font, paint);
            
            // 提示信息
            font.setSize(12);
            paint.setColor(0xFF666666);
            canvas->drawString("Winding: All overlaps filled | EvenOdd: Alternating fill", 
                             10, height - 30, font, paint);
        }
    }
};

class MainFrame : public wxFrame {
public:
    MainFrame(const wxString& title) 
        : wxFrame(NULL, wxID_ANY, title, wxDefaultPosition, wxSize(800, 600),
                  wxDEFAULT_FRAME_STYLE)  // Keep default style first
        , m_scale_factor(1.0f)
        , m_dragging(false)
    {
        SetBackgroundColour(wxColour(45, 45, 48));  // Dark background
        CreateStatusBar(1);
        SetStatusText("Skia Vulkan Demo");
        
#ifdef _WIN32
        // Remove Windows title bar and enable custom drawing
        HWND hwnd = GetHWND();
        
        // Check if DWM composition is enabled
        BOOL compositionEnabled = FALSE;
        DwmIsCompositionEnabled(&compositionEnabled);
        
        LONG oldStyle = WS_OVERLAPPEDWINDOW | WS_THICKFRAME | WS_CAPTION | WS_SYSMENU | WS_MAXIMIZEBOX | WS_MINIMIZEBOX;
        LONG newStyle = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
        
        if (compositionEnabled) {
            newStyle |= WS_CAPTION;
        }
        
        LONG currentStyle = GetWindowLong(hwnd, GWL_STYLE);
        SetWindowLong(hwnd, GWL_STYLE, (currentStyle & ~oldStyle) | newStyle);
        
        // Force window to update
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOOWNERZORDER);
        
        // Extend frame into client area to remove white border
        UpdateFrameMargins();
#endif
        
        // Create main sizer
        wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);
        
        // Create custom title bar
        CreateTitleBar();
        mainSizer->Add(m_titleBar, 0, wxEXPAND);
        
        // Add the Skia panel
        SkiaVulkanPanel* skiaPanel = new SkiaVulkanPanel(this);
        mainSizer->Add(skiaPanel, 1, wxEXPAND);
        
        SetSizer(mainSizer);
        SetMinSize(wxSize(640, 480));
        Centre();
        
        // Bind DPI change event
        Bind(wxEVT_DPI_CHANGED, &MainFrame::OnDPIChanged, this);
        
        // Bind size event to update margins on maximize/restore
        Bind(wxEVT_SIZE, &MainFrame::OnFrameSize, this);
    }

    void RunPathMeshSmokeTest() {
        std::string summary;
        std::string error;
        if (run_path_mesh_smoke_test(&summary, &error)) {
            SetStatusText(wxString::FromUTF8(summary.c_str()));
            emit_startup_log(summary);
        } else {
            const std::string message = "PathMesh smoke test failed: " + error;
            SetStatusText(wxString::FromUTF8(message.c_str()));
            emit_startup_log(message);
            wxLogError("%s", message.c_str());
        }
    }

#ifdef _WIN32
protected:
    void UpdateFrameMargins() {
        HWND hwnd = GetHWND();
        BOOL compositionEnabled = FALSE;
        DwmIsCompositionEnabled(&compositionEnabled);
        
        if (compositionEnabled) {
            // Use 0 margins when maximized to eliminate border, 1 pixel shadow when normal
            MARGINS margins = ::IsZoomed(hwnd) ? MARGINS{0, 0, 0, 0} : MARGINS{1, 1, 1, 1};
            DwmExtendFrameIntoClientArea(hwnd, &margins);
        }
    }
    
    void OnFrameSize(wxSizeEvent& event) {
        UpdateFrameMargins();
        event.Skip();
    }

    WXLRESULT MSWWindowProc(WXUINT nMsg, WXWPARAM wParam, WXLPARAM lParam) override {
        HWND hWnd = GetHWND();
        
        switch (nMsg) {
        case WM_NCACTIVATE: {
            // Disable non-client area painting
            lParam = -1;
            break;
        }
        
        case WM_NCCALCSIZE: {
            if (static_cast<BOOL>(wParam) == FALSE) {
                return 0;
            }
            
            // When wParam is TRUE, we need to adjust the client area
            NCCALCSIZE_PARAMS* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            
            // Check if window is maximized
            const bool isMaximized = ::IsZoomed(hWnd);
            
            if (isMaximized) {
                // When maximized, adjust to work area to prevent overlap with taskbar
                HMONITOR hMonitor = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO monitorInfo;
                monitorInfo.cbSize = sizeof(MONITORINFO);
                if (GetMonitorInfo(hMonitor, &monitorInfo)) {
                    params->rgrc[0] = monitorInfo.rcWork;
                }
            } else {
                // When not maximized, calculate border thickness and adjust client area
                RECT borderThickness;
                SetRectEmpty(&borderThickness);
                AdjustWindowRectEx(&borderThickness, 
                                  GetWindowLongPtr(hWnd, GWL_STYLE) & ~WS_CAPTION, 
                                  FALSE, NULL);
                borderThickness.left *= -1;
                borderThickness.top *= -1;
                
                // Adjust the client area to remove the standard window frame
                // but keep 1 pixel at top for shadow effect
                params->rgrc[0].top += 1;
                params->rgrc[0].left += borderThickness.left;
                params->rgrc[0].right -= borderThickness.right;
                params->rgrc[0].bottom -= borderThickness.bottom;
            }
            
            return 0;
        }
        
        // Block these undocumented messages that draw themed window borders
        case 0xAE:  // WM_NCUAHDRAWCAPTION
        case 0xAF:  // WM_NCUAHDRAWFRAME
            return 0;
        
        case WM_NCPAINT: {
            // Block WM_NCPAINT when DWM composition is disabled
            BOOL compositionEnabled = FALSE;
            DwmIsCompositionEnabled(&compositionEnabled);
            if (!compositionEnabled) {
                return 0;
            }
            break;
        }
        
        case WM_NCHITTEST: {
            // Get mouse position in screen and client coordinates
            POINT screenPt;
            screenPt.x = GET_X_LPARAM(lParam);
            screenPt.y = GET_Y_LPARAM(lParam);
            
            POINT clientPt = screenPt;
            ::ScreenToClient(hWnd, &clientPt);
            
            RECT clientRect;
            ::GetClientRect(hWnd, &clientRect);
            const LONG windowWidth = clientRect.right - clientRect.left;
            const LONG windowHeight = clientRect.bottom - clientRect.top;
            
            const bool isMax = ::IsZoomed(hWnd);
            const int resizeBorderThickness = 8;  // Border thickness for resizing
            const int titleBarHeight = m_titleBar ? m_titleBar->GetSize().GetHeight() : ScaleValue(32);
            
            // Check if mouse is over a control button (minimize, maximize, close)
            bool isOverControl = false;
            if (m_titleBar) {
                wxPoint wxScreenPt(screenPt.x, screenPt.y);
                if (m_minimizeBtn && m_minimizeBtn->GetScreenRect().Contains(wxScreenPt)) isOverControl = true;
                if (m_maximizeBtn && m_maximizeBtn->GetScreenRect().Contains(wxScreenPt)) isOverControl = true;
                if (m_closeBtn && m_closeBtn->GetScreenRect().Contains(wxScreenPt)) isOverControl = true;
            }
            
            // Determine if in title bar area
            bool isTitleBar = false;
            if (isMax) {
                // When maximized, title bar is from top to titleBarHeight
                isTitleBar = (clientPt.y >= 0) && (clientPt.y <= titleBarHeight) &&
                            (clientPt.x >= 0) && (clientPt.x <= windowWidth) &&
                            !isOverControl;
            } else {
                // When normal, title bar is from resizeBorderThickness to titleBarHeight
                isTitleBar = (clientPt.y > resizeBorderThickness) && (clientPt.y <= titleBarHeight) &&
                            (clientPt.x > resizeBorderThickness) && (clientPt.x < (windowWidth - resizeBorderThickness)) &&
                            !isOverControl;
            }
            
            // Check if mouse button is pressed (for dragging)
            const bool mousePressed = (GetSystemMetrics(SM_SWAPBUTTON) ? 
                                      GetAsyncKeyState(VK_RBUTTON) : 
                                      GetAsyncKeyState(VK_LBUTTON)) < 0;
            
            // When maximized, only allow title bar dragging
            if (isMax) {
                if (isTitleBar && mousePressed) {
                    return HTCAPTION;
                }
                return HTCLIENT;
            }
            
            // When not maximized, check borders for resizing
            const bool isTop = clientPt.y <= resizeBorderThickness;
            const bool isBottom = clientPt.y >= (windowHeight - resizeBorderThickness);
            const bool isLeft = clientPt.x <= resizeBorderThickness;
            const bool isRight = clientPt.x >= (windowWidth - resizeBorderThickness);
            
            // Check corners first
            if (isTop && isLeft) return HTTOPLEFT;
            if (isTop && isRight) return HTTOPRIGHT;
            if (isBottom && isLeft) return HTBOTTOMLEFT;
            if (isBottom && isRight) return HTBOTTOMRIGHT;
            
            // Check edges
            if (isTop) return HTTOP;
            if (isBottom) return HTBOTTOM;
            if (isLeft) return HTLEFT;
            if (isRight) return HTRIGHT;
            
            // Check title bar for dragging
            if (isTitleBar && mousePressed) {
                return HTCAPTION;
            }
            
            return HTCLIENT;
        }
        }
        
        return wxFrame::MSWWindowProc(nMsg, wParam, lParam);
    }
#endif

private:
    wxPanel* m_titleBar;
    wxStaticText* m_titleText;
    wxButton* m_minimizeBtn;
    wxButton* m_maximizeBtn;
    wxButton* m_closeBtn;
    float m_scale_factor;
    bool m_dragging;
    wxPoint m_dragStart;
    
    void CreateTitleBar() {
        m_titleBar = new wxPanel(this, wxID_ANY);
        m_titleBar->SetBackgroundColour(wxColour(30, 30, 30));  // Darker title bar
        m_titleBar->SetMinSize(wxSize(-1, ScaleValue(32)));
        
        wxBoxSizer* titleSizer = new wxBoxSizer(wxHORIZONTAL);
        
        // Title text
        m_titleText = new wxStaticText(m_titleBar, wxID_ANY, "Skia Vulkan Demo");
        m_titleText->SetForegroundColour(*wxWHITE);
        wxFont titleFont = m_titleText->GetFont();
        titleFont.SetPointSize(ScaleValue(10));
        m_titleText->SetFont(titleFont);
        titleSizer->Add(m_titleText, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, ScaleValue(10));
        
        // Window control buttons
        int btnSize = ScaleValue(32);
        
        m_minimizeBtn = CreateTitleButton(m_titleBar, "_", btnSize);
        m_maximizeBtn = CreateTitleButton(m_titleBar, "□", btnSize);
        m_closeBtn = CreateTitleButton(m_titleBar, "×", btnSize);
        
        titleSizer->Add(m_minimizeBtn, 0, wxALIGN_CENTER_VERTICAL);
        titleSizer->Add(m_maximizeBtn, 0, wxALIGN_CENTER_VERTICAL);
        titleSizer->Add(m_closeBtn, 0, wxALIGN_CENTER_VERTICAL);
        
        m_titleBar->SetSizer(titleSizer);
        
        // Bind events for dragging
        m_titleBar->Bind(wxEVT_LEFT_DOWN, &MainFrame::OnTitleBarLeftDown, this);
        m_titleBar->Bind(wxEVT_LEFT_UP, &MainFrame::OnTitleBarLeftUp, this);
        m_titleBar->Bind(wxEVT_MOTION, &MainFrame::OnTitleBarMotion, this);
        m_titleBar->Bind(wxEVT_LEFT_DCLICK, &MainFrame::OnTitleBarDoubleClick, this);
        m_titleText->Bind(wxEVT_LEFT_DOWN, &MainFrame::OnTitleBarLeftDown, this);
        m_titleText->Bind(wxEVT_LEFT_UP, &MainFrame::OnTitleBarLeftUp, this);
        m_titleText->Bind(wxEVT_MOTION, &MainFrame::OnTitleBarMotion, this);
        m_titleText->Bind(wxEVT_LEFT_DCLICK, &MainFrame::OnTitleBarDoubleClick, this);
        
        // Bind button events
        m_minimizeBtn->Bind(wxEVT_BUTTON, &MainFrame::OnMinimize, this);
        m_maximizeBtn->Bind(wxEVT_BUTTON, &MainFrame::OnMaximize, this);
        m_closeBtn->Bind(wxEVT_BUTTON, &MainFrame::OnClose, this);
    }
    
    wxButton* CreateTitleButton(wxWindow* parent, const wxString& label, int size) {
        wxButton* btn = new wxButton(parent, wxID_ANY, label, 
                                     wxDefaultPosition, wxSize(size, size),
                                     wxBORDER_NONE);
        btn->SetBackgroundColour(wxColour(30, 30, 30));
        btn->SetForegroundColour(*wxWHITE);
        
        // Hover effects
        btn->Bind(wxEVT_ENTER_WINDOW, [btn, label](wxMouseEvent& evt) {
            if (label == "×") {
                btn->SetBackgroundColour(wxColour(232, 17, 35));  // Red for close
            } else {
                btn->SetBackgroundColour(wxColour(60, 60, 60));
            }
            btn->Refresh();
        });
        
        btn->Bind(wxEVT_LEAVE_WINDOW, [btn](wxMouseEvent& evt) {
            btn->SetBackgroundColour(wxColour(30, 30, 30));
            btn->Refresh();
        });
        
        return btn;
    }
    
    int ScaleValue(int value) const {
        return static_cast<int>(value * m_scale_factor);
    }
    
    void OnDPIChanged(wxDPIChangedEvent& event) {
        wxSize dpi = event.GetNewDPI();
        m_scale_factor = dpi.GetWidth() / 96.0f;  // 96 DPI is standard
        
        // Update title bar height
        m_titleBar->SetMinSize(wxSize(-1, ScaleValue(32)));
        
        // Update title font
        wxFont titleFont = m_titleText->GetFont();
        titleFont.SetPointSize(ScaleValue(10));
        m_titleText->SetFont(titleFont);
        
        // Update button sizes
        int btnSize = ScaleValue(32);
        m_minimizeBtn->SetSize(btnSize, btnSize);
        m_maximizeBtn->SetSize(btnSize, btnSize);
        m_closeBtn->SetSize(btnSize, btnSize);
        
        Layout();
        Refresh();
    }
    
    void OnTitleBarLeftDown(wxMouseEvent& event) {
        m_dragging = true;
        wxPoint clientPos = event.GetPosition();
        // Convert to screen coordinates relative to the title bar
        m_dragStart = m_titleBar->ClientToScreen(clientPos) - GetPosition();
        m_titleBar->CaptureMouse();
    }
    
    void OnTitleBarLeftUp(wxMouseEvent& event) {
        if (m_dragging) {
            m_dragging = false;
            if (m_titleBar->HasCapture()) {
                m_titleBar->ReleaseMouse();
            }
        }
    }
    
    void OnTitleBarMotion(wxMouseEvent& event) {
        if (m_dragging && event.Dragging()) {
            wxPoint screenPos = m_titleBar->ClientToScreen(event.GetPosition());
            Move(screenPos - m_dragStart);
        }
    }
    
    void OnTitleBarDoubleClick(wxMouseEvent& event) {
        HWND hwnd = GetHWND();
        if (::IsZoomed(hwnd)) {
            Restore();
            m_maximizeBtn->SetLabel("□");
        } else {
            Maximize();
            m_maximizeBtn->SetLabel("❐");
        }
    }
    
    void OnMinimize(wxCommandEvent& event) {
        Iconize(true);
    }
    
    void OnMaximize(wxCommandEvent& event) {
        HWND hwnd = GetHWND();
        if (::IsZoomed(hwnd)) {
            Restore();
            m_maximizeBtn->SetLabel("□");
        } else {
            Maximize();
            m_maximizeBtn->SetLabel("❐");
        }
    }
    
    void OnClose(wxCommandEvent& event) {
        Close(true);
    }
};

class MyApp : public wxApp {
public:
    virtual bool OnInit() {
        if (!wxApp::OnInit()) return false;
        
        MainFrame* frame = new MainFrame("Skia Vulkan with wxWidgets Demo");
        frame->Show(true);
        frame->RunPathMeshSmokeTest();
        return true;
    }
};

wxIMPLEMENT_APP(MyApp);
