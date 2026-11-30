// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#define VK_USE_PLATFORM_XCB_KHR
#include "platform/renderer.hpp"

#include "platform/window.hpp"

#include "backends/imgui_impl_vulkan.h"
#include "imgui.h"

#include "gpu/vulkan_loader.hpp"

#include <xcb/xcb.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace liquidframes::gui {

namespace {
void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed (" + std::to_string(int(r)) + ")");
}
void checkFn(VkResult r) {
    if (r < 0) throw std::runtime_error("Vulkan error " + std::to_string(int(r)) + " while drawing the window");
}
constexpr VkFormat kOffscreenFormat = VK_FORMAT_B8G8R8A8_UNORM;
PFN_vkCreateXcbSurfaceKHR vkCreateXcbSurfaceKHR = nullptr;

struct WindowGpu {
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkSurfaceFormatKHR format{};
    int rank = 0;
};

std::vector<VkSurfaceFormatKHR> surfaceFormats(VkPhysicalDevice pd, VkSurfaceKHR surface) {
    uint32_t n = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surface, &n, nullptr) != VK_SUCCESS || n == 0) return {};
    std::vector<VkSurfaceFormatKHR> formats(n);
    const VkResult r = vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surface, &n, formats.data());
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return {};
    formats.resize(n);
    return formats;
}

bool canShow(VkPhysicalDevice pd, VkSurfaceKHR surface, WindowGpu& out) {
    uint32_t n = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, nullptr);
    std::vector<VkQueueFamilyProperties> families(n);
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, families.data());
    uint32_t family = uint32_t(-1);
    for (uint32_t i = 0; i < n && family == uint32_t(-1); ++i) {
        VkBool32 ok = VK_FALSE;
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
            vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surface, &ok) == VK_SUCCESS && ok)
            family = i;
    }
    if (family == uint32_t(-1)) return false;

    const auto formats = surfaceFormats(pd, surface);
    if (formats.empty()) return false;
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surface, &caps) != VK_SUCCESS) return false;
    uint32_t modes = 0;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(pd, surface, &modes, nullptr) != VK_SUCCESS || modes == 0) return false;

    VkSurfaceFormatKHR format = formats[0];
    bool found = false;
    for (VkFormat want : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM}) {
        for (const auto& f : formats)
            if (!found && f.format == want && f.colorSpace == VK_COLORSPACE_SRGB_NONLINEAR_KHR) {
                format = f;
                found = true;
            }
    }
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(pd, &props);
    out.physical = pd;
    out.family = family;
    out.format = format;
    out.rank = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 0
               : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 2 : 1;
    return true;
}

VkDevice createDevice(VkPhysicalDevice pd, uint32_t family, bool swapchain) {
    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    const char* devExts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = swapchain ? 1 : 0;
    dci.ppEnabledExtensionNames = devExts;
    VkDevice device = VK_NULL_HANDLE;
    return vkCreateDevice(pd, &dci, nullptr, &device) == VK_SUCCESS ? device : VK_NULL_HANDLE;
}

bool swapchainWorks(const WindowGpu& gpu, VkDevice device, VkSurfaceKHR surface, int width, int height) {
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu.physical, surface, &caps) != VK_SUCCESS) return false;
    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = surface;
    sci.minImageCount = std::max<uint32_t>(caps.minImageCount, 2);
    if (caps.maxImageCount) sci.minImageCount = std::min(sci.minImageCount, caps.maxImageCount);
    sci.imageFormat = gpu.format.format;
    sci.imageColorSpace = gpu.format.colorSpace;
    sci.imageExtent = caps.currentExtent.width == 0xFFFFFFFFu ? VkExtent2D{uint32_t(width), uint32_t(height)}
                                                                : caps.currentExtent;
    if (sci.imageExtent.width == 0 || sci.imageExtent.height == 0) return true;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = VK_TRUE;
    VkSwapchainKHR sc = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(device, &sci, nullptr, &sc) != VK_SUCCESS || !sc) return false;
    vkDestroySwapchainKHR(device, sc, nullptr);
    return true;
}
}

struct Renderer::Impl {
    Window* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    ImGui_ImplVulkanH_Window wd;
    bool rebuild = false;

    int offW = 0, offH = 0;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory imageMem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(physical, &mp);
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & flags) == flags) return i;
        throw std::runtime_error("no suitable memory type");
    }

    void createOffscreen() {
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = kOffscreenFormat;
        ici.extent = {uint32_t(offW), uint32_t(offH), 1};
        ici.mipLevels = ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        check(vkCreateImage(device, &ici, nullptr, &image), "offscreen image");
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(device, image, &mr);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = memoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device, &mai, nullptr, &imageMem), "offscreen memory");
        vkBindImageMemory(device, image, imageMem, 0);
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = kOffscreenFormat;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        check(vkCreateImageView(device, &vci, nullptr, &view), "offscreen view");
        VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fci.renderPass = pass;
        fci.attachmentCount = 1;
        fci.pAttachments = &view;
        fci.width = uint32_t(offW);
        fci.height = uint32_t(offH);
        fci.layers = 1;
        check(vkCreateFramebuffer(device, &fci, nullptr, &fb), "offscreen framebuffer");
    }
    void destroyOffscreen() {
        if (fb) vkDestroyFramebuffer(device, fb, nullptr);
        if (view) vkDestroyImageView(device, view, nullptr);
        if (image) vkDestroyImage(device, image, nullptr);
        if (imageMem) vkFreeMemory(device, imageMem, nullptr);
        fb = VK_NULL_HANDLE; view = VK_NULL_HANDLE; image = VK_NULL_HANDLE; imageMem = VK_NULL_HANDLE;
    }
};

Renderer::Renderer(Window* window, int width, int height) : d_(std::make_unique<Impl>()) {
    d_->window = window;
    d_->offW = width;
    d_->offH = height;

    std::string loadError;
    if (!loadVulkan(&loadError)) throw std::runtime_error(loadError);
    vkCreateXcbSurfaceKHR = reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(vulkanSymbol("vkCreateXcbSurfaceKHR"));
    if (window && !vkCreateXcbSurfaceKHR) throw std::runtime_error("the installed Vulkan loader can't show X11 windows");

    std::vector<const char*> exts;
    if (window) {
        exts.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        exts.push_back(VK_KHR_XCB_SURFACE_EXTENSION_NAME);
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "LiquidFrames";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = uint32_t(exts.size());
    ici.ppEnabledExtensionNames = exts.data();
    check(vkCreateInstance(&ici, nullptr, &d_->instance), "Vulkan instance for the window");
    if (!ImGui_ImplVulkan_LoadFunctions(
            VK_API_VERSION_1_1,
            [](const char* name, void* instance) {
                if (void* symbol = vulkanSymbol(name)) return reinterpret_cast<PFN_vkVoidFunction>(symbol);
                return vkGetInstanceProcAddr(static_cast<VkInstance>(instance), name);
            },
            d_->instance))
        throw std::runtime_error("the Vulkan driver lacks functions the window needs");

    if (window) {
        VkXcbSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR};
        sci.connection = window->connection();
        sci.window = window->handle();
        check(vkCreateXcbSurfaceKHR(d_->instance, &sci, nullptr, &d_->surface), "window surface");
    }

    VkSurfaceFormatKHR windowFormat{};
    if (window) {
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(d_->instance, &count, nullptr);
        std::vector<VkPhysicalDevice> all(count);
        if (count && vkEnumeratePhysicalDevices(d_->instance, &count, all.data()) < 0) count = 0;
        all.resize(count);
        std::vector<WindowGpu> candidates;
        for (VkPhysicalDevice pd : all) {
            WindowGpu gpu;
            if (canShow(pd, d_->surface, gpu)) candidates.push_back(gpu);
        }
        std::stable_sort(candidates.begin(), candidates.end(),
                         [](const WindowGpu& a, const WindowGpu& b) { return a.rank < b.rank; });
        for (const WindowGpu& gpu : candidates) {
            VkDevice device = createDevice(gpu.physical, gpu.family, true);
            if (!device) continue;
            if (!swapchainWorks(gpu, device, d_->surface, window->width(), window->height())) {
                vkDestroyDevice(device, nullptr);
                continue;
            }
            d_->physical = gpu.physical;
            d_->family = gpu.family;
            d_->device = device;
            windowFormat = gpu.format;
            break;
        }
        if (!d_->device)
            throw std::runtime_error(all.empty() ? "no Vulkan GPU was found" : "none of the GPUs can show the window");
    } else {
        d_->physical = ImGui_ImplVulkanH_SelectPhysicalDevice(d_->instance);
        if (!d_->physical) throw std::runtime_error("no Vulkan GPU");
        d_->family = ImGui_ImplVulkanH_SelectQueueFamilyIndex(d_->physical);
        if (d_->family == uint32_t(-1)) throw std::runtime_error("no graphics queue");
        d_->device = createDevice(d_->physical, d_->family, false);
        if (!d_->device) throw std::runtime_error("Vulkan device for the window failed");
    }
    vkGetDeviceQueue(d_->device, d_->family, 0, &d_->queue);

    ImGui_ImplVulkan_InitInfo ii{};
    ii.ApiVersion = VK_API_VERSION_1_1;
    ii.Instance = d_->instance;
    ii.PhysicalDevice = d_->physical;
    ii.Device = d_->device;
    ii.QueueFamily = d_->family;
    ii.Queue = d_->queue;
    ii.DescriptorPoolSize = 16;
    ii.CheckVkResultFn = checkFn;

    if (window) {
        auto& wd = d_->wd;
        wd.Surface = d_->surface;
        wd.SurfaceFormat = windowFormat;
        const VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR};
        wd.PresentMode = ImGui_ImplVulkanH_SelectPresentMode(d_->physical, d_->surface, modes, 1);
        wd.ClearValue.color = {{0x0a / 255.0f, 0x12 / 255.0f, 0x22 / 255.0f, 1.0f}};
        ImGui_ImplVulkanH_CreateOrResizeWindow(d_->instance, d_->physical, d_->device, &wd, d_->family, nullptr,
                                               window->width(), window->height(), 2, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
        ii.MinImageCount = 2;
        ii.ImageCount = wd.ImageCount;
        ii.PipelineInfoMain.RenderPass = wd.RenderPass;
    } else {
        VkAttachmentDescription att{};
        att.format = kOffscreenFormat;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &ref;
        VkRenderPassCreateInfo rci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rci.attachmentCount = 1;
        rci.pAttachments = &att;
        rci.subpassCount = 1;
        rci.pSubpasses = &sub;
        check(vkCreateRenderPass(d_->device, &rci, nullptr, &d_->pass), "offscreen render pass");
        d_->createOffscreen();
        VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpi.queueFamilyIndex = d_->family;
        check(vkCreateCommandPool(d_->device, &cpi, nullptr, &d_->pool), "command pool");
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = d_->pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(d_->device, &ai, &d_->cb), "command buffer");
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(d_->device, &fci, nullptr, &d_->fence), "fence");
        ii.MinImageCount = 2;
        ii.ImageCount = 2;
        ii.PipelineInfoMain.RenderPass = d_->pass;
    }
    if (!ImGui_ImplVulkan_Init(&ii)) throw std::runtime_error("ImGui Vulkan backend");
}

Renderer::~Renderer() {
    if (!d_->device) return;
    vkDeviceWaitIdle(d_->device);
    ImGui_ImplVulkan_Shutdown();
    if (d_->window) ImGui_ImplVulkanH_DestroyWindow(d_->instance, d_->device, &d_->wd, nullptr);
    d_->destroyOffscreen();
    if (d_->fence) vkDestroyFence(d_->device, d_->fence, nullptr);
    if (d_->pool) vkDestroyCommandPool(d_->device, d_->pool, nullptr);
    if (d_->pass) vkDestroyRenderPass(d_->device, d_->pass, nullptr);
    vkDestroyDevice(d_->device, nullptr);
    if (d_->surface) vkDestroySurfaceKHR(d_->instance, d_->surface, nullptr);
    vkDestroyInstance(d_->instance, nullptr);
}

int Renderer::width() const { return d_->window ? d_->window->width() : d_->offW; }
int Renderer::height() const { return d_->window ? d_->window->height() : d_->offH; }

void Renderer::newFrame() {
    auto& wd = d_->wd;
    if (d_->window && (d_->rebuild || wd.Width != d_->window->width() || wd.Height != d_->window->height()) &&
        d_->window->width() > 0 && d_->window->height() > 0) {
        ImGui_ImplVulkan_SetMinImageCount(2);
        ImGui_ImplVulkanH_CreateOrResizeWindow(d_->instance, d_->physical, d_->device, &wd, d_->family, nullptr,
                                               d_->window->width(), d_->window->height(), 2,
                                               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
        wd.FrameIndex = 0;
        d_->rebuild = false;
    }
    ImGui_ImplVulkan_NewFrame();
}

void Renderer::render(ImDrawData* data) {
    const VkClearValue clear{{{0x0a / 255.0f, 0x12 / 255.0f, 0x22 / 255.0f, 1.0f}}};
    if (!d_->window) {
        vkResetCommandBuffer(d_->cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(d_->cb, &bi);
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass = d_->pass;
        rp.framebuffer = d_->fb;
        rp.renderArea.extent = {uint32_t(d_->offW), uint32_t(d_->offH)};
        rp.clearValueCount = 1;
        rp.pClearValues = &clear;
        vkCmdBeginRenderPass(d_->cb, &rp, VK_SUBPASS_CONTENTS_INLINE);
        ImGui_ImplVulkan_RenderDrawData(data, d_->cb);
        vkCmdEndRenderPass(d_->cb);
        vkEndCommandBuffer(d_->cb);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &d_->cb;
        vkResetFences(d_->device, 1, &d_->fence);
        check(vkQueueSubmit(d_->queue, 1, &si, d_->fence), "submit");
        vkWaitForFences(d_->device, 1, &d_->fence, VK_TRUE, UINT64_MAX);
        return;
    }
    auto& wd = d_->wd;
    if (data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0) return;
    VkSemaphore acquired = wd.FrameSemaphores[wd.SemaphoreIndex].ImageAcquiredSemaphore;
    VkSemaphore complete = wd.FrameSemaphores[wd.SemaphoreIndex].RenderCompleteSemaphore;
    VkResult r = vkAcquireNextImageKHR(d_->device, wd.Swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &wd.FrameIndex);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) d_->rebuild = true;
    if (r == VK_ERROR_OUT_OF_DATE_KHR) return;
    if (r != VK_SUBOPTIMAL_KHR) check(r, "acquire");
    ImGui_ImplVulkanH_Frame* fd = &wd.Frames[wd.FrameIndex];
    vkWaitForFences(d_->device, 1, &fd->Fence, VK_TRUE, UINT64_MAX);
    vkResetFences(d_->device, 1, &fd->Fence);
    vkResetCommandPool(d_->device, fd->CommandPool, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(fd->CommandBuffer, &bi);
    VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rp.renderPass = wd.RenderPass;
    rp.framebuffer = fd->Framebuffer;
    rp.renderArea.extent = {uint32_t(wd.Width), uint32_t(wd.Height)};
    rp.clearValueCount = 1;
    rp.pClearValues = &clear;
    vkCmdBeginRenderPass(fd->CommandBuffer, &rp, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(data, fd->CommandBuffer);
    vkCmdEndRenderPass(fd->CommandBuffer);
    vkEndCommandBuffer(fd->CommandBuffer);
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &acquired;
    si.pWaitDstStageMask = &stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &fd->CommandBuffer;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &complete;
    check(vkQueueSubmit(d_->queue, 1, &si, fd->Fence), "submit");
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &complete;
    pi.swapchainCount = 1;
    pi.pSwapchains = &wd.Swapchain;
    pi.pImageIndices = &wd.FrameIndex;
    r = vkQueuePresentKHR(d_->queue, &pi);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) d_->rebuild = true;
    wd.SemaphoreIndex = (wd.SemaphoreIndex + 1) % wd.SemaphoreCount;
}

std::vector<uint8_t> Renderer::readback() {
    std::vector<uint8_t> out;
    if (d_->window) return out;
    const VkDeviceSize bytes = VkDeviceSize(d_->offW) * VkDeviceSize(d_->offH) * 4;
    VkBuffer buf;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    check(vkCreateBuffer(d_->device, &bci, nullptr, &buf), "readback buffer");
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(d_->device, buf, &mr);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = d_->memoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory mem;
    check(vkAllocateMemory(d_->device, &mai, nullptr, &mem), "readback memory");
    vkBindBufferMemory(d_->device, buf, mem, 0);
    vkResetCommandBuffer(d_->cb, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(d_->cb, &bi);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {uint32_t(d_->offW), uint32_t(d_->offH), 1};
    vkCmdCopyImageToBuffer(d_->cb, d_->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);
    vkEndCommandBuffer(d_->cb);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &d_->cb;
    vkResetFences(d_->device, 1, &d_->fence);
    check(vkQueueSubmit(d_->queue, 1, &si, d_->fence), "submit readback");
    vkWaitForFences(d_->device, 1, &d_->fence, VK_TRUE, UINT64_MAX);
    void* p;
    vkMapMemory(d_->device, mem, 0, bytes, 0, &p);
    out.resize(size_t(bytes));
    const auto* s = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < out.size(); i += 4) {
        out[i] = s[i + 2];
        out[i + 1] = s[i + 1];
        out[i + 2] = s[i];
        out[i + 3] = 255;
    }
    vkUnmapMemory(d_->device, mem);
    vkDestroyBuffer(d_->device, buf, nullptr);
    vkFreeMemory(d_->device, mem, nullptr);
    return out;
}

}
