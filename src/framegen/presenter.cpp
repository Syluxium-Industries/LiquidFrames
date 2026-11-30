// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "framegen/presenter.hpp"
#define VK_USE_PLATFORM_XCB_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_WAYLAND_KHR
#include <X11/Xlib.h>
#include <wayland-client-core.h>
#include <xcb/xcb.h>

#include <vulkan/vulkan_wayland.h>
#include <vulkan/vulkan_xcb.h>
#include <vulkan/vulkan_xlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace liquidframes::fg {

namespace {
constexpr uint64_t kSecond = 1'000'000'000ull;
void trace(const char* what) {
    static const bool on = std::getenv("LIQUIDFRAMES_TRACE") != nullptr;
    if (on) std::fprintf(stderr, "liquidframes presenter: %s\n", what);
}
}

Presenter::Presenter(Device& dev, const NativeWindow& window, VkFormat format, VkColorSpaceKHR colorSpace,
                     VkPresentModeKHR presentMode, VkExtent2D extent)
    : dev_(dev), format_(format), colorSpace_(colorSpace), presentMode_(presentMode), extent_(extent) {
    const auto& vki = dev_.vki();
    if (!dev_.canPresent()) throw std::runtime_error(dev_.name() + " was not set up for presenting");
    try {
        VkResult r = VK_ERROR_EXTENSION_NOT_PRESENT;
        switch (window.platform) {
            case NativeWindow::Platform::Xcb:
                if (vki.vkCreateXcbSurfaceKHR) {
                    VkXcbSurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR};
                    ci.connection = static_cast<xcb_connection_t*>(window.display);
                    ci.window = xcb_window_t(window.window);
                    r = reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(vki.vkCreateXcbSurfaceKHR)(dev_.instance(), &ci, nullptr, &surface_);
                }
                break;
            case NativeWindow::Platform::Xlib:
                if (vki.vkCreateXlibSurfaceKHR) {
                    VkXlibSurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR};
                    ci.dpy = static_cast<Display*>(window.display);
                    ci.window = Window(window.window);
                    r = reinterpret_cast<PFN_vkCreateXlibSurfaceKHR>(vki.vkCreateXlibSurfaceKHR)(dev_.instance(), &ci, nullptr, &surface_);
                }
                break;
            case NativeWindow::Platform::Wayland:
                if (vki.vkCreateWaylandSurfaceKHR) {
                    VkWaylandSurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR};
                    ci.display = static_cast<wl_display*>(window.display);
                    ci.surface = static_cast<wl_surface*>(window.surface);
                    r = reinterpret_cast<PFN_vkCreateWaylandSurfaceKHR>(vki.vkCreateWaylandSurfaceKHR)(dev_.instance(), &ci, nullptr, &surface_);
                }
                break;
            default:
                break;
        }
        trace("surface created");
        check(r, "create surface on the frame generation GPU");
        VkBool32 supported = VK_FALSE;
        vki.vkGetPhysicalDeviceSurfaceSupportKHR(dev_.physical(), dev_.presentFamily(), surface_, &supported);
        trace("surface support checked");
        if (!supported) throw std::runtime_error(dev_.name() + " can't present to this window");

        VkSemaphoreTypeCreateInfo tl{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        tl.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &tl};
        check(dev_.vk().vkCreateSemaphore(dev_.handle(), &sci, nullptr, &shown_), "shown timeline");

        VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpi.queueFamilyIndex = dev_.presentFamily();
        check(dev_.vk().vkCreateCommandPool(dev_.handle(), &cpi, nullptr, &pool_), "present command pool");
        for (auto& s : slots_) {
            VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            ai.commandPool = pool_;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = 1;
            check(dev_.vk().vkAllocateCommandBuffers(dev_.handle(), &ai, &s.cb), "present command buffer");
            VkSemaphoreCreateInfo bin{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            check(dev_.vk().vkCreateSemaphore(dev_.handle(), &bin, nullptr, &s.acquired), "semaphore");
            check(dev_.vk().vkCreateSemaphore(dev_.handle(), &bin, nullptr, &s.copied), "semaphore");
            VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            check(dev_.vk().vkCreateFence(dev_.handle(), &fci, nullptr, &s.fence), "fence");
        }
        trace("creating swapchain");
        createSwapchain();
        trace("swapchain created");
    } catch (...) {
        cleanup();
        throw;
    }
}

Presenter::~Presenter() { cleanup(); }

void Presenter::cleanup() {
    const auto& vk = dev_.vk();
    const VkDevice d = dev_.handle();
    if (dev_.presentQueue()) {
        std::lock_guard g(dev_.submitLock());
        vk.vkQueueWaitIdle(dev_.presentQueue());
    }
    for (auto& s : slots_) {
        if (s.acquired) vk.vkDestroySemaphore(d, s.acquired, nullptr);
        if (s.copied) vk.vkDestroySemaphore(d, s.copied, nullptr);
        if (s.fence) vk.vkDestroyFence(d, s.fence, nullptr);
        s = {};
    }
    if (pool_) vk.vkDestroyCommandPool(d, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    destroySwapchain();
    if (shown_) vk.vkDestroySemaphore(d, shown_, nullptr);
    shown_ = VK_NULL_HANDLE;
    if (surface_) dev_.vki().vkDestroySurfaceKHR(dev_.instance(), surface_, nullptr);
    surface_ = VK_NULL_HANDLE;
}

void Presenter::destroySwapchain() {
    if (swapchain_) dev_.vk().vkDestroySwapchainKHR(dev_.handle(), swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
    images_.clear();
}

void Presenter::createSwapchain() {
    const auto& vki = dev_.vki();
    VkSurfaceCapabilitiesKHR caps{};
    check(vki.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev_.physical(), surface_, &caps), "surface caps");
    trace("caps read");
    VkExtent2D e = caps.currentExtent.width == 0xFFFFFFFFu ? extent_ : caps.currentExtent;
    if (e.width == 0 || e.height == 0) return;

    uint32_t n = 0;
    vki.vkGetPhysicalDeviceSurfaceFormatsKHR(dev_.physical(), surface_, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    vki.vkGetPhysicalDeviceSurfaceFormatsKHR(dev_.physical(), surface_, &n, formats.data());
    bool found = false;
    for (const auto& f : formats)
        if (f.format == format_ && f.colorSpace == colorSpace_) found = true;
    if (!found) throw std::runtime_error(dev_.name() + " can't show this game's output format on the window");

    vki.vkGetPhysicalDeviceSurfacePresentModesKHR(dev_.physical(), surface_, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    vki.vkGetPhysicalDeviceSurfacePresentModesKHR(dev_.physical(), surface_, &n, modes.data());
    const VkPresentModeKHR mode =
        std::find(modes.begin(), modes.end(), presentMode_) != modes.end() ? presentMode_ : VK_PRESENT_MODE_FIFO_KHR;

    timing_ = relative_ = false;
    stage_ = 0;
    if (dev_.presentTiming() && vki.vkGetPhysicalDeviceSurfaceCapabilities2KHR) {
        VkPresentTimingSurfaceCapabilitiesEXT ptc{VK_STRUCTURE_TYPE_PRESENT_TIMING_SURFACE_CAPABILITIES_EXT};
        VkSurfaceCapabilities2KHR c2{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR, &ptc};
        VkPhysicalDeviceSurfaceInfo2KHR si{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR};
        si.surface = surface_;
        if (vki.vkGetPhysicalDeviceSurfaceCapabilities2KHR(dev_.physical(), &si, &c2) == VK_SUCCESS &&
            ptc.presentTimingSupported) {
            stage_ = (ptc.presentStageQueries & VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT)
                         ? VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT
                     : (ptc.presentStageQueries & VK_PRESENT_STAGE_REQUEST_DEQUEUED_BIT_EXT)
                         ? VK_PRESENT_STAGE_REQUEST_DEQUEUED_BIT_EXT
                         : VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT;
            timing_ = (ptc.presentStageQueries & stage_) != 0 && stage_ != VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT;
            relative_ = timing_ && ptc.presentAtRelativeTimeSupported;
        }
    }

    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    if (timing_) ci.flags |= VK_SWAPCHAIN_CREATE_PRESENT_TIMING_BIT_EXT;
    ci.surface = surface_;
    ci.minImageCount = std::max(caps.minImageCount, 3u);
    if (caps.maxImageCount) ci.minImageCount = std::min(ci.minImageCount, caps.maxImageCount);
    ci.imageFormat = format_;
    ci.imageColorSpace = colorSpace_;
    ci.imageExtent = e;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = swapchain_;
    VkSwapchainKHR next = VK_NULL_HANDLE;
    trace("formats/modes read, calling vkCreateSwapchainKHR");
    check(dev_.vk().vkCreateSwapchainKHR(dev_.handle(), &ci, nullptr, &next), "swapchain on the frame generation GPU");
    destroySwapchain();
    swapchain_ = next;
    extent_ = e;
    queries_ = reports_ = 0;
    tags_.clear();
    if (timing_) {
        if (dev_.vk().vkSetSwapchainPresentTimingQueueSizeEXT(dev_.handle(), swapchain_, 64) != VK_SUCCESS) {
            timing_ = relative_ = false;
        } else {
            VkSwapchainTimingPropertiesEXT tp{VK_STRUCTURE_TYPE_SWAPCHAIN_TIMING_PROPERTIES_EXT};
            uint64_t counter = 0;
            if (dev_.vk().vkGetSwapchainTimingPropertiesEXT(dev_.handle(), swapchain_, &tp, &counter) == VK_SUCCESS &&
                tp.refreshDuration)
                refreshHint_ = double(tp.refreshDuration) * 1e-9;
        }
    }
    dev_.vk().vkGetSwapchainImagesKHR(dev_.handle(), swapchain_, &n, nullptr);
    images_.resize(n);
    dev_.vk().vkGetSwapchainImagesKHR(dev_.handle(), swapchain_, &n, images_.data());
}

bool Presenter::show(const Image& img, VkSemaphore waitSem, uint64_t waitValue, VkSemaphore signalSem,
                     uint64_t signalValue, double spacing, double tag) {
    const auto& vk = dev_.vk();
    const VkDevice d = dev_.handle();
    Slot& s = slots_[cursor_++ % slots_.size()];
    if (s.used) {
        vk.vkWaitForFences(d, 1, &s.fence, VK_TRUE, kSecond);
        vk.vkResetFences(d, 1, &s.fence);
    }
    s.used = false;

    auto signalOnly = [&] {
        if (!signalSem) return;
        VkSemaphoreSubmitInfo w{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, waitSem, waitValue,
                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};
        VkSemaphoreSubmitInfo sg{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, signalSem, signalValue,
                                 VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.waitSemaphoreInfoCount = waitSem ? 1 : 0;
        si.pWaitSemaphoreInfos = &w;
        si.signalSemaphoreInfoCount = 1;
        si.pSignalSemaphoreInfos = &sg;
        std::lock_guard g(dev_.submitLock());
        vk.vkQueueSubmit2(dev_.presentQueue(), 1, &si, VK_NULL_HANDLE);
    };

    if (!swapchain_) createSwapchain();
    if (!swapchain_) { signalOnly(); return false; }
    uint32_t idx = 0;
    VkResult r = vk.vkAcquireNextImageKHR(d, swapchain_, kSecond / 10, s.acquired, VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        createSwapchain();
        signalOnly();
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { signalOnly(); return false; }

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkResetCommandBuffer(s.cb, 0);
    vk.vkBeginCommandBuffer(s.cb, &bi);
    VkImageMemoryBarrier2 pre[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2}};
    pre[0].srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    pre[0].srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    pre[0].dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    pre[0].dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    pre[0].oldLayout = pre[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    pre[0].srcQueueFamilyIndex = pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre[0].image = img.image;
    pre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    pre[1] = pre[0];
    pre[1].srcAccessMask = 0;
    pre[1].dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    pre[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    pre[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    pre[1].image = images_[idx];
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 2;
    dep.pImageMemoryBarriers = pre;
    vk.vkCmdPipelineBarrier2(s.cb, &dep);
    if (img.extent.width == extent_.width && img.extent.height == extent_.height) {
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {extent_.width, extent_.height, 1};
        vk.vkCmdCopyImage(s.cb, img.image, VK_IMAGE_LAYOUT_GENERAL, images_[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          1, &region);
    } else {
        VkImageBlit region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.srcOffsets[1] = {int32_t(img.extent.width), int32_t(img.extent.height), 1};
        region.dstOffsets[1] = {int32_t(extent_.width), int32_t(extent_.height), 1};
        vk.vkCmdBlitImage(s.cb, img.image, VK_IMAGE_LAYOUT_GENERAL, images_[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                          &region, VK_FILTER_LINEAR);
    }
    VkImageMemoryBarrier2 post = pre[1];
    post.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    post.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    post.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    post.dstAccessMask = 0;
    post.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    post.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &post;
    vk.vkCmdPipelineBarrier2(s.cb, &dep);
    vk.vkEndCommandBuffer(s.cb);

    VkSemaphoreSubmitInfo waits[2] = {
        {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, s.acquired, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0},
        {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, waitSem, waitValue, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0}};
    VkSemaphoreSubmitInfo signals[2] = {
        {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, s.copied, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0},
        {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, signalSem, signalValue, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0}};
    VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, nullptr, s.cb, 0};
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.waitSemaphoreInfoCount = waitSem ? 2 : 1;
    si.pWaitSemaphoreInfos = waits;
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cbi;
    si.signalSemaphoreInfoCount = signalSem ? 2 : 1;
    si.pSignalSemaphoreInfos = signals;
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &s.copied;
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &idx;
    VkPresentTimingInfoEXT ti{VK_STRUCTURE_TYPE_PRESENT_TIMING_INFO_EXT};
    VkPresentTimingsInfoEXT tis{VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT};
    if (timing_) {
        ti.presentStageQueries = stage_;
        ti.targetTimeDomainPresentStage = stage_;
        if (spacing > 0 && relative_) {
            ti.flags = VK_PRESENT_TIMING_INFO_PRESENT_AT_RELATIVE_TIME_BIT_EXT;
            ti.targetTime = uint64_t(spacing * 1e9);
        }
        tis.swapchainCount = 1;
        tis.pTimingInfos = &ti;
        pi.pNext = &tis;
    }
    {
        std::lock_guard g(dev_.submitLock());
        check(vk.vkQueueSubmit2(dev_.presentQueue(), 1, &si, s.fence), "submit present copy");
        r = vk.vkQueuePresentKHR(dev_.presentQueue(), &pi);
        if (r == VK_ERROR_PRESENT_TIMING_QUEUE_FULL_EXT) {
            pi.pNext = nullptr;
            r = vk.vkQueuePresentKHR(dev_.presentQueue(), &pi);
        } else if (timing_ && (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR)) {
            ++queries_;
            tags_.push_back(tag);
        }
    }
    s.used = true;
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
        vk.vkWaitForFences(d, 1, &s.fence, VK_TRUE, kSecond);
        createSwapchain();
    }
    return true;
}

void Presenter::signal(VkSemaphore waitSem, uint64_t waitValue, VkSemaphore signalSem, uint64_t signalValue) {
    VkSemaphoreSubmitInfo w{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, waitSem, waitValue,
                            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};
    VkSemaphoreSubmitInfo sg{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, signalSem, signalValue,
                             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.waitSemaphoreInfoCount = waitSem ? 1 : 0;
    si.pWaitSemaphoreInfos = &w;
    si.signalSemaphoreInfoCount = 1;
    si.pSignalSemaphoreInfos = &sg;
    std::lock_guard g(dev_.submitLock());
    check(dev_.vk().vkQueueSubmit2(dev_.presentQueue(), 1, &si, VK_NULL_HANDLE), "signal");
}

void Presenter::drainTiming(const std::function<void(double, double)>& onShown) {
    if (!timing_ || !swapchain_) return;
    for (;;) {
        std::array<VkPastPresentationTimingEXT, 16> past;
        std::array<std::array<VkPresentStageTimeEXT, 4>, 16> stages;
        for (size_t i = 0; i < past.size(); ++i) {
            past[i] = {VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_EXT};
            past[i].presentStageCount = uint32_t(stages[i].size());
            past[i].pPresentStages = stages[i].data();
        }
        VkPastPresentationTimingInfoEXT pi{VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_INFO_EXT};
        pi.swapchain = swapchain_;
        VkPastPresentationTimingPropertiesEXT pp{VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_PROPERTIES_EXT};
        pp.presentationTimingCount = uint32_t(past.size());
        pp.pPresentationTimings = past.data();
        const VkResult r = dev_.vk().vkGetPastPresentationTimingEXT(dev_.handle(), &pi, &pp);
        if (r < 0) return;
        for (uint32_t i = 0; i < pp.presentationTimingCount; ++i) {
            ++reports_;
            double tag = -1;
            if (!tags_.empty()) {
                tag = tags_.front();
                tags_.pop_front();
            }
            for (uint32_t j = 0; j < past[i].presentStageCount; ++j)
                if (past[i].pPresentStages[j].stage == stage_ && past[i].pPresentStages[j].time)
                    onShown(double(past[i].pPresentStages[j].time) * 1e-9, tag);
        }
        if (r != VK_INCOMPLETE && pp.presentationTimingCount < past.size()) return;
    }
}

}
