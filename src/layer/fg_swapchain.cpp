// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "layer/fg_swapchain.hpp"

#include <chrono>
#include <thread>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace liquidframes::layer {

namespace {

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw fg::VulkanError(r, what);
}

bool is8BitRGBA(VkFormat f) {
    switch (f) {
        case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_A8B8G8R8_UNORM_PACK32: case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
            return true;
        default:
            return false;
    }
}

constexpr uint64_t kSecond = 1'000'000'000ull;

}

void GameDevice::load(PFN_vkGetDeviceProcAddr gdpa) {
#define LOAD(name) name = reinterpret_cast<PFN_##name>(gdpa(device, #name));
    LIQUIDFRAMES_GAME_DEVICE_FNS(LOAD)
#undef LOAD
    vkImportSemaphoreFdKHR = reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(gdpa(device, "vkImportSemaphoreFdKHR"));
    vkGetMemoryHostPointerPropertiesEXT = reinterpret_cast<PFN_vkGetMemoryHostPointerPropertiesEXT>(
        gdpa(device, "vkGetMemoryHostPointerPropertiesEXT"));
    vkWaitSemaphores = reinterpret_cast<PFN_vkWaitSemaphores>(gdpa(device, "vkWaitSemaphores"));
    if (!vkWaitSemaphores) vkWaitSemaphores = reinterpret_cast<PFN_vkWaitSemaphores>(gdpa(device, "vkWaitSemaphoresKHR"));
    if (presentTiming) {
        vkSetSwapchainPresentTimingQueueSizeEXT = reinterpret_cast<PFN_vkSetSwapchainPresentTimingQueueSizeEXT>(
            gdpa(device, "vkSetSwapchainPresentTimingQueueSizeEXT"));
        vkGetSwapchainTimingPropertiesEXT = reinterpret_cast<PFN_vkGetSwapchainTimingPropertiesEXT>(
            gdpa(device, "vkGetSwapchainTimingPropertiesEXT"));
        vkGetPastPresentationTimingEXT = reinterpret_cast<PFN_vkGetPastPresentationTimingEXT>(
            gdpa(device, "vkGetPastPresentationTimingEXT"));
        presentTiming = vkSetSwapchainPresentTimingQueueSizeEXT && vkGetSwapchainTimingPropertiesEXT &&
                        vkGetPastPresentationTimingEXT;
    }
    vkGetSemaphoreCounterValue = reinterpret_cast<PFN_vkGetSemaphoreCounterValue>(gdpa(device, "vkGetSemaphoreCounterValue"));
    if (!vkGetSemaphoreCounterValue)
        vkGetSemaphoreCounterValue =
            reinterpret_cast<PFN_vkGetSemaphoreCounterValue>(gdpa(device, "vkGetSemaphoreCounterValueKHR"));
}

uint32_t GameDevice::deviceLocalMemoryType(uint32_t typeBits) const {
    VkPhysicalDeviceMemoryProperties mp{};
    getMemoryProperties(physical, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((typeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return i;
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if (typeBits & (1u << i)) return i;
    throw std::runtime_error("no memory type for image");
}

void injectDeviceRequirements(VkPhysicalDevice pd, const VkDeviceCreateInfo* original, PFN_vkGetInstanceProcAddr gipa,
                              VkInstance instance, DeviceCreateInjection& out, bool withTiming) {
    out.info = *original;
    out.extensions.assign(original->ppEnabledExtensionNames,
                          original->ppEnabledExtensionNames + original->enabledExtensionCount);

    auto enumerate = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
        gipa(instance, "vkEnumerateDeviceExtensionProperties"));
    auto props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(instance, "vkGetPhysicalDeviceProperties"));
    auto features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(gipa(instance, "vkGetPhysicalDeviceFeatures2"));
    if (!features2)
        features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(gipa(instance, "vkGetPhysicalDeviceFeatures2KHR"));
    if (!enumerate || !props || !features2) return;

    VkPhysicalDeviceProperties p{};
    props(pd, &p);
    uint32_t n = 0;
    enumerate(pd, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> avail(n);
    enumerate(pd, nullptr, &n, avail.data());
    std::set<std::string> have;
    for (const auto& e : avail) have.insert(e.extensionName);

    std::vector<const char*> need = {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME};
    if (p.apiVersion < VK_API_VERSION_1_1) {
        need.push_back(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
        need.push_back(VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME);
    }
    if (p.apiVersion < VK_API_VERSION_1_2 || have.count(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME))
        need.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    for (auto e : need)
        if (!have.count(e)) return;

    VkPhysicalDeviceTimelineSemaphoreFeatures tl{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &tl};
    features2(pd, &f2);
    if (!tl.timelineSemaphore) return;

    if (have.count(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)) {
        need.push_back(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
        out.hostImport = true;
    }
    const char* calibrated = have.count(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) ? VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME
                             : have.count(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) ? VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME
                                                                                      : nullptr;
    if (withTiming && calibrated && have.count(VK_EXT_PRESENT_TIMING_EXTENSION_NAME) &&
        have.count(VK_KHR_PRESENT_ID_2_EXTENSION_NAME)) {
        VkPhysicalDevicePresentTimingFeaturesEXT ptf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT};
        VkPhysicalDevicePresentId2FeaturesKHR pid2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR, &ptf};
        VkPhysicalDeviceFeatures2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &pid2};
        features2(pd, &q);
        if (ptf.presentTiming && pid2.presentId2) {
            need.push_back(VK_EXT_PRESENT_TIMING_EXTENSION_NAME);
            need.push_back(VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
            need.push_back(calibrated);
            out.presentTiming = true;
            out.presentTimingFeatures.presentTiming = VK_TRUE;
            out.presentTimingFeatures.presentAtRelativeTime = ptf.presentAtRelativeTime;
            out.presentTimingFeatures.presentAtAbsoluteTime = ptf.presentAtAbsoluteTime;
            out.presentId2Features.presentId2 = VK_TRUE;
        }
    }
    for (auto e : need) {
        const bool enabled = std::any_of(out.extensions.begin(), out.extensions.end(),
                                         [&](const char* x) { return std::strcmp(x, e) == 0; });
        if (!enabled) out.extensions.push_back(e);
    }
    out.info.enabledExtensionCount = uint32_t(out.extensions.size());
    out.info.ppEnabledExtensionNames = out.extensions.data();

    bool done = false;
    for (auto* s = static_cast<VkBaseOutStructure*>(const_cast<void*>(original->pNext)); s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
            reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(s)->timelineSemaphore = VK_TRUE;
            done = true;
        } else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES) {
            reinterpret_cast<VkPhysicalDeviceTimelineSemaphoreFeatures*>(s)->timelineSemaphore = VK_TRUE;
            done = true;
        }
    }
    if (!done) {
        out.timeline.timelineSemaphore = VK_TRUE;
        out.timeline.pNext = const_cast<void*>(original->pNext);
        out.info.pNext = &out.timeline;
    }
    if (out.presentTiming) {
        bool haveTiming = false, haveId2 = false;
        for (auto* s = static_cast<VkBaseOutStructure*>(const_cast<void*>(original->pNext)); s; s = s->pNext) {
            if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT) {
                reinterpret_cast<VkPhysicalDevicePresentTimingFeaturesEXT*>(s)->presentTiming = VK_TRUE;
                haveTiming = true;
            } else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR) {
                reinterpret_cast<VkPhysicalDevicePresentId2FeaturesKHR*>(s)->presentId2 = VK_TRUE;
                haveId2 = true;
            }
        }
        if (!haveId2) {
            out.presentId2Features.pNext = const_cast<void*>(out.info.pNext);
            out.info.pNext = &out.presentId2Features;
        }
        if (!haveTiming) {
            out.presentTimingFeatures.pNext = const_cast<void*>(out.info.pNext);
            out.info.pNext = &out.presentTimingFeatures;
        }
    }
    out.interop = true;
}

FgSwapchain::FgSwapchain(GameDevice& gd, fg::Device& engine, VkSwapchainKHR swapchain,
                         const VkSwapchainCreateInfoKHR& info, uint32_t generated, float flowScale,
                         const PacingSetup& pacing)
    : gd_(gd), swapchain_(swapchain), format_(info.imageFormat), extent_(info.imageExtent), generated_(generated),
      pacing_(pacing), pacer_([&] { PacerConfig c = pacing.pacer; c.maxGenerated = generated; return c; }()) {
    if (std::getenv("LIQUIDFRAMES_NO_TARGETS")) pacing_.relative = false;
    timing_ = std::make_unique<PresentTiming>(gd_, swapchain_, pacing_, pacer_);
    blit_ = !is8BitRGBA(format_);
    if (const char* d = std::getenv("LIQUIDFRAMES_DUMP"); d && *d) {
        const char* f = std::getenv("LIQUIDFRAMES_DUMP_FRAME");
        dumpFrame_ = f ? std::strtoull(f, nullptr, 10) : 120;
    }
    ctx_ = std::make_unique<fg::Context>(engine, fg::ContextOptions{.extent = extent_,
                                                                    .hdr = blit_ || pacing.pacer.forceHdr,
                                                                    .flowScale = flowScale,
                                                                    .generated = generated,
                                                                    .exportable = true
                                                                    , .fusion = pacing.pacer.fusion});
    try {
        for (int i = 0; i < 2; ++i) inputs_[size_t(i)] = import(ctx_->input(i), ctx_->exportInput(i));
        for (uint32_t i = 0; i < generated_; ++i) outputs_.push_back(import(ctx_->output(i), ctx_->exportOutput(i)));
        timeline_ = importTimeline(ctx_->exportTimeline());
        consumed_ = importTimeline(ctx_->exportConsumed());

        uint32_t n = 0;
        gd_.vkGetSwapchainImagesKHR(gd_.device, swapchain_, &n, nullptr);
        swapImages_.resize(n);
        gd_.vkGetSwapchainImagesKHR(gd_.device, swapchain_, &n, swapImages_.data());

        for (auto& s : slots_) {
            s.realReady = binarySemaphore();
            for (uint32_t i = 0; i < generated_; ++i) {
                s.acquired.push_back(binarySemaphore());
                s.outReady.push_back(binarySemaphore());
            }
            VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            check(gd_.vkCreateFence(gd_.device, &fci, nullptr, &s.fence), "fence");
        }
    } catch (...) {
        cleanup();
        throw;
    }
}

FgSwapchain::~FgSwapchain() { cleanup(); }

void FgSwapchain::cleanup() {
    if (gd_.device) gd_.vkDeviceWaitIdle(gd_.device);
    for (auto& s : slots_) {
        if (s.realReady) gd_.vkDestroySemaphore(gd_.device, s.realReady, nullptr);
        for (auto x : s.acquired) gd_.vkDestroySemaphore(gd_.device, x, nullptr);
        for (auto x : s.outReady) gd_.vkDestroySemaphore(gd_.device, x, nullptr);
        if (s.fence) gd_.vkDestroyFence(gd_.device, s.fence, nullptr);
        s = {};
    }
    if (pool_) gd_.vkDestroyCommandPool(gd_.device, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    for (auto* sem : {&timeline_, &consumed_})
        if (*sem) {
            gd_.vkDestroySemaphore(gd_.device, *sem, nullptr);
            *sem = VK_NULL_HANDLE;
        }
    auto free = [&](Imported& im) {
        if (im.image) gd_.vkDestroyImage(gd_.device, im.image, nullptr);
        if (im.memory) gd_.vkFreeMemory(gd_.device, im.memory, nullptr);
        im = {};
    };
    for (auto& im : inputs_) free(im);
    for (auto& im : outputs_) free(im);
    outputs_.clear();
    ctx_.reset();
}

FgSwapchain::Imported FgSwapchain::import(const fg::Image& src, int fd) {
    Imported im;
    VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = src.format;
    ici.extent = {src.extent.width, src.extent.height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = src.usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = gd_.vkCreateImage(gd_.device, &ici, nullptr, &im.image);
    if (r != VK_SUCCESS) {
        close(fd);
        throw fg::VulkanError(r, "import image");
    }
    VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    ded.image = im.image;
    VkImportMemoryFdInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &ded};
    imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    imp.fd = fd;
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp};
    mai.allocationSize = src.size;
    mai.memoryTypeIndex = src.memoryType;
    r = gd_.vkAllocateMemory(gd_.device, &mai, nullptr, &im.memory);
    if (r != VK_SUCCESS) {
        close(fd);
        gd_.vkDestroyImage(gd_.device, im.image, nullptr);
        throw fg::VulkanError(r, "import image memory");
    }
    check(gd_.vkBindImageMemory(gd_.device, im.image, im.memory, 0), "bind imported memory");
    return im;
}

VkSemaphore FgSwapchain::importTimeline(int fd) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    VkSemaphore s;
    VkResult r = gd_.vkCreateSemaphore(gd_.device, &sci, nullptr, &s);
    if (r != VK_SUCCESS) {
        close(fd);
        throw fg::VulkanError(r, "timeline semaphore");
    }
    VkImportSemaphoreFdInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR};
    imp.semaphore = s;
    imp.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
    imp.fd = fd;
    r = gd_.vkImportSemaphoreFdKHR ? gd_.vkImportSemaphoreFdKHR(gd_.device, &imp) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (r != VK_SUCCESS) {
        close(fd);
        gd_.vkDestroySemaphore(gd_.device, s, nullptr);
        throw fg::VulkanError(r, "import timeline semaphore");
    }
    return s;
}

VkSemaphore FgSwapchain::binarySemaphore() {
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore s;
    check(gd_.vkCreateSemaphore(gd_.device, &sci, nullptr, &s), "semaphore");
    return s;
}

void FgSwapchain::ensurePool(uint32_t family) {
    if (pool_ && poolFamily_ == family) return;
    if (pool_) {
        gd_.vkDeviceWaitIdle(gd_.device);
        gd_.vkDestroyCommandPool(gd_.device, pool_, nullptr);
        pool_ = VK_NULL_HANDLE;
        for (auto& s : slots_) {
            s.copyIn = VK_NULL_HANDLE;
            s.copyOut.clear();
        }
    }
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = family;
    check(gd_.vkCreateCommandPool(gd_.device, &cpi, nullptr, &pool_), "command pool");
    poolFamily_ = family;

    auto alloc = [&]() {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cb;
        check(gd_.vkAllocateCommandBuffers(gd_.device, &ai, &cb), "command buffer");
        if (gd_.setLoaderData) gd_.setLoaderData(gd_.device, cb);
        return cb;
    };
    for (auto& s : slots_) {
        s.copyIn = alloc();
        s.copyOut.clear();
        for (uint32_t i = 0; i < generated_; ++i) s.copyOut.push_back(alloc());
    }
}

void FgSwapchain::initLayouts(VkQueue queue) {
    VkCommandBuffer cb = slots_[0].copyIn;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    gd_.vkBeginCommandBuffer(cb, &bi);
    std::vector<VkImageMemoryBarrier> b;
    auto add = [&](VkImage img) {
        VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        m.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        m.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        m.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        m.image = img;
        m.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.push_back(m);
    };
    for (auto& im : inputs_) add(im.image);
    for (auto& im : outputs_) add(im.image);
    gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, uint32_t(b.size()), b.data());
    gd_.vkEndCommandBuffer(cb);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    check(gd_.vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "initial layouts");
    gd_.vkQueueWaitIdle(queue);
    layoutsReady_ = true;
}


void FgSwapchain::recordCopy(VkCommandBuffer cb, VkImage src, VkImageLayout srcBefore, VkImageLayout srcAfter, VkImage dst,
                             VkImageLayout dstBefore, VkImageLayout dstAfter, bool toEngine,
                             const std::function<void(VkCommandBuffer)>& extra) {
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    gd_.vkResetCommandBuffer(cb, 0);
    gd_.vkBeginCommandBuffer(cb, &bi);

    const VkImageLayout srcCopy = srcBefore == VK_IMAGE_LAYOUT_GENERAL ? VK_IMAGE_LAYOUT_GENERAL
                                                                       : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    const VkImageLayout dstCopy = dstBefore == VK_IMAGE_LAYOUT_GENERAL ? VK_IMAGE_LAYOUT_GENERAL
                                                                       : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    auto barrier = [](VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags srcA, VkAccessFlags dstA) {
        VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        m.srcAccessMask = srcA;
        m.dstAccessMask = dstA;
        m.oldLayout = from;
        m.newLayout = to;
        m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        m.image = img;
        m.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return m;
    };
    VkImageMemoryBarrier pre[2] = {
        barrier(src, srcBefore, srcCopy, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        barrier(dst, dstBefore, dstCopy, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT)};
    gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 2, pre);

    if (blit_) {
        VkImageBlit region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.srcOffsets[1] = region.dstOffsets[1] = {int32_t(extent_.width), int32_t(extent_.height), 1};
        gd_.vkCmdBlitImage(cb, src, srcCopy, dst, dstCopy, 1, &region, VK_FILTER_NEAREST);
    } else {
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {extent_.width, extent_.height, 1};
        gd_.vkCmdCopyImage(cb, src, srcCopy, dst, dstCopy, 1, &region);
    }

    VkImageMemoryBarrier post[2] = {
        barrier(src, srcCopy, srcAfter, VK_ACCESS_TRANSFER_READ_BIT, 0),
        barrier(dst, dstCopy, dstAfter, VK_ACCESS_TRANSFER_WRITE_BIT,
                toEngine ? VkAccessFlags(VK_ACCESS_MEMORY_READ_BIT) : VkAccessFlags(0))};
    gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                             nullptr, 2, post);
    if (extra) extra(cb);
    check(gd_.vkEndCommandBuffer(cb), "record copy");
}

void FgSwapchain::submit(VkQueue q, VkCommandBuffer cb, std::vector<VkSemaphore> waitSems, std::vector<uint64_t> waitVals,
                         std::vector<VkSemaphore> signalSems, std::vector<uint64_t> signalVals, VkFence fence) {
    std::vector<VkPipelineStageFlags> stages(waitSems.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkTimelineSemaphoreSubmitInfo tl{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    tl.waitSemaphoreValueCount = uint32_t(waitVals.size());
    tl.pWaitSemaphoreValues = waitVals.data();
    tl.signalSemaphoreValueCount = uint32_t(signalVals.size());
    tl.pSignalSemaphoreValues = signalVals.data();
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, &tl};
    si.waitSemaphoreCount = uint32_t(waitSems.size());
    si.pWaitSemaphores = waitSems.data();
    si.pWaitDstStageMask = stages.data();
    si.commandBufferCount = cb ? 1 : 0;
    si.pCommandBuffers = &cb;
    si.signalSemaphoreCount = uint32_t(signalSems.size());
    si.pSignalSemaphores = signalSems.data();
    check(gd_.vkQueueSubmit(q, 1, &si, fence), "queue submit");
}

VkResult FgSwapchain::present(VkQueue queue, uint32_t family, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR next) {
    pacer_.limitGame();
    const double gameTime = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    ensurePool(family);
    if (!layoutsReady_) initLayouts(queue);

    const uint64_t k = frame_;
    Slot& s = slots_[k % slots_.size()];
    if (s.used) {
        presentStep("waiting for the previous frame on its slot");
        gd_.vkWaitForFences(gd_.device, 1, &s.fence, VK_TRUE, kSecond);
        gd_.vkResetFences(gd_.device, 1, &s.fence);
    }
    const uint32_t imageIndex = info->pImageIndices[0];

    {
        std::vector<VkSemaphore> waits(info->pWaitSemaphores, info->pWaitSemaphores + info->waitSemaphoreCount);
        std::vector<uint64_t> waitVals(waits.size(), 0);
        if (k > 0) {
            waits.push_back(timeline_);
            waitVals.push_back(ctx_->generated(k - 1, generated_ - 1));
        }
        recordCopy(s.copyIn, swapImages_[imageIndex], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                   inputs_[k % 2].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, true);
        submit(queue, s.copyIn, waits, waitVals, {timeline_, s.realReady}, {ctx_->inputReady(k), 0}, VK_NULL_HANDLE);
    }

    presentStep("planning generated frames");
    pacer_.realFrame(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
    timing_->drain();
    const int waiting = timing_->waiting();
    const Pacer::Plan plan = pacer_.plan(waiting);
    stats_.gameMs = pacer_.gameInterval() * 1e3;
    stats_.refreshMs = pacer_.refresh() * 1e3;
    stats_.step = pacer_.step();
    stats_.correction = pacer_.correction();
    stats_.jitterMs = pacer_.jitter() * 1e3;
    stats_.spreadMs = pacer_.spread() * 1e3;
    stats_.evenShare = pacer_.evenShare();
    stats_.waiting = waiting;
    stats_.latencyMs = timing_->latencyMs();
    stats_.startLatencyMs = timing_->startLatencyMs();
    presentStep("handing the frame to Syluxium Motion");
    if (pacing_.pacer.adaptive || plan.count != generated_) ctx_->submit(k, plan.count, plan.times.data());
    else ctx_->submit(k);
    const bool cpuSpacing = pacing_.pacer.limitGame && !pacing_.pacer.adaptive && !pacing_.vsync && plan.spacing > 0;
    const double spacing = !pacing_.vsync && pacing_.relative && !cpuSpacing ? plan.spacing : 0;
    const auto spaceStart = std::chrono::steady_clock::now();
    uint32_t spaced = 0;
    auto waitSlot = [&] {
        if (!cpuSpacing) return;
        const auto due = spaceStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                          std::chrono::duration<double>(plan.spacing * double(spaced++)));
        if (due - std::chrono::steady_clock::now() > std::chrono::milliseconds(1))
            std::this_thread::sleep_until(due - std::chrono::milliseconds(1));
        while (std::chrono::steady_clock::now() < due) std::this_thread::yield();
    };

    VkResult status = VK_SUCCESS;
    for (uint32_t i = 0; i < plan.count; ++i) {
        uint32_t idx = 0;
        presentStep("acquiring a swapchain image for a generated frame");
        const VkResult acq = gd_.vkAcquireNextImageKHR(gd_.device, swapchain_, kSecond / 10, s.acquired[i],
                                                       VK_NULL_HANDLE, &idx);
        if (acq == VK_TIMEOUT || acq == VK_NOT_READY) continue;
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
            status = acq;
            break;
        }
        recordCopy(s.copyOut[i], outputs_[i].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, swapImages_[idx],
                   VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, false);
        submit(queue, s.copyOut[i], {s.acquired[i], timeline_}, {0, ctx_->generated(k, i)}, {s.outReady[i]}, {0},
               VK_NULL_HANDLE);
        VkPresentInfoKHR p{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        p.waitSemaphoreCount = 1;
        p.pWaitSemaphores = &s.outReady[i];
        p.swapchainCount = 1;
        p.pSwapchains = &swapchain_;
        p.pImageIndices = &idx;
        presentStep("presenting a generated frame (driver)");
        waitSlot();
        const VkResult pr = timing_->present(queue, next, p, spacing);
        if (pr != VK_SUCCESS && pr != VK_SUBOPTIMAL_KHR) {
            status = pr;
            break;
        }
        ++stats_.generatedShown;
    }

    submit(queue, VK_NULL_HANDLE, {}, {}, {consumed_}, {k + 1}, s.fence);
    s.used = true;

    VkPresentInfoKHR real = *info;
    if (pacing_.mode != VK_PRESENT_MODE_MAX_ENUM_KHR)
        for (auto* b = static_cast<const VkBaseInStructure*>(info->pNext); b; b = b->pNext)
            if (b->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT) {
                auto* m = reinterpret_cast<const VkSwapchainPresentModeInfoEXT*>(b);
                for (uint32_t i = 0; i < m->swapchainCount && m->pPresentModes; ++i)
                    const_cast<VkPresentModeKHR*>(m->pPresentModes)[i] = pacing_.mode;
            }
    real.waitSemaphoreCount = 1;
    real.pWaitSemaphores = &s.realReady;
    presentStep("presenting the game's frame (driver)");
    waitSlot();
    const VkResult r = timing_->present(queue, next, real, spacing, gameTime, lastReturn_);
    presentStep("waiting for the display");
    if (!pacing_.tearing) timing_->waitForDisplay(1, 100.0);
    if (pacing_.lowLatency) {
        const uint64_t want = ctx_->inputReady(k);
        VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wi.semaphoreCount = 1;
        wi.pSemaphores = &timeline_;
        wi.pValues = &want;
        presentStep("low-latency wait");
        gd_.vkWaitSemaphores(gd_.device, &wi, kSecond / 10);
    }
    lastReturn_ = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();

    if (dumpFrame_ && k == dumpFrame_) dump(k);
    ++frame_;
    ++stats_.frames;
    if (status == VK_ERROR_OUT_OF_DATE_KHR || status == VK_ERROR_SURFACE_LOST_KHR) return status;
    return r;
}

PresentTiming::PresentTiming(GameDevice& gd, VkSwapchainKHR swapchain, const PacingSetup& setup, Pacer& pacer)
    : gd_(gd), swapchain_(swapchain), pacer_(pacer), stage_(setup.stage) {
    if (setup.refreshFallback > 0) pacer_.refreshHint(setup.refreshFallback);
    enabled_ = setup.timing && gd_.presentTiming;
    if (!enabled_) return;
    if (gd_.vkSetSwapchainPresentTimingQueueSizeEXT(gd_.device, swapchain_, 64) != VK_SUCCESS) {
        enabled_ = false;
        return;
    }
    VkSwapchainTimingPropertiesEXT tp{VK_STRUCTURE_TYPE_SWAPCHAIN_TIMING_PROPERTIES_EXT};
    uint64_t counter = 0;
    if (gd_.vkGetSwapchainTimingPropertiesEXT(gd_.device, swapchain_, &tp, &counter) == VK_SUCCESS && tp.refreshDuration)
        pacer_.refreshHint(double(tp.refreshDuration) * 1e-9);
}

VkResult PresentTiming::present(VkQueue queue, PFN_vkQueuePresentKHR next, VkPresentInfoKHR p, double spacing,
                                double gameTime, double startTime) {
    if (!enabled_) return next(queue, &p);
    static const bool debug = std::getenv("LIQUIDFRAMES_TIMING_DEBUG") != nullptr;
    VkBaseInStructure* gamePrev = nullptr;
    const VkPresentTimingsInfoEXT* gameReq = nullptr;
    {
        VkBaseInStructure* prev = nullptr;
        for (auto* s = const_cast<VkBaseInStructure*>(static_cast<const VkBaseInStructure*>(p.pNext)); s; prev = s, s = const_cast<VkBaseInStructure*>(s->pNext))
            if (s->sType == VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT) {
                gameReq = reinterpret_cast<const VkPresentTimingsInfoEXT*>(s);
                gamePrev = prev;
                break;
            }
    }
    VkPresentStageFlagsEXT gameStages = 0;
    if (gameReq) {
        if (gameReq->swapchainCount >= 1 && gameReq->pTimingInfos) gameStages = gameReq->pTimingInfos[0].presentStageQueries;
        if (debug && gameReq->swapchainCount >= 1 && gameReq->pTimingInfos) {
            const auto& t = gameReq->pTimingInfos[0];
            std::fprintf(stderr, "liquidframes: timing: game request: flags 0x%x target %.3f ms stages 0x%x target stage 0x%x domain %llu\n",
                         t.flags, double(t.targetTime) * 1e-6, t.presentStageQueries, t.targetTimeDomainPresentStage,
                         (unsigned long long)t.timeDomainId);
        }
        if (!gameStages) gameStages = stage_;
        if (gamePrev) gamePrev->pNext = static_cast<const VkBaseInStructure*>(gameReq->pNext);
        else p.pNext = gameReq->pNext;
    }
    const void* original = p.pNext;
    VkPresentTimingInfoEXT info{VK_STRUCTURE_TYPE_PRESENT_TIMING_INFO_EXT};
    info.presentStageQueries = stage_ | gameStages;
    info.targetTimeDomainPresentStage = stage_;
    if (spacing > 0) {
        info.flags = VK_PRESENT_TIMING_INFO_PRESENT_AT_RELATIVE_TIME_BIT_EXT;
        info.targetTime = uint64_t(spacing * 1e9);
    }
    VkPresentTimingsInfoEXT infos{VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT, original};
    infos.swapchainCount = 1;
    infos.pTimingInfos = &info;
    p.pNext = &infos;
    VkResult r = next(queue, &p);
    if (debug && (r != VK_SUCCESS || queries_ % 60 == 0)) {
        std::string chain;
        for (auto* s = static_cast<const VkBaseInStructure*>(original); s; s = s->pNext) chain += " " + std::to_string(int(s->sType));
        std::fprintf(stderr, "liquidframes: timing: present -> %d (queries %llu reports %llu) game chain:%s\n", int(r),
                     (unsigned long long)queries_, (unsigned long long)reports_, chain.c_str());
    }
    auto restore = [&] {
        if (!gameReq) return;
        if (gamePrev) gamePrev->pNext = reinterpret_cast<const VkBaseInStructure*>(gameReq);
    };
    if (r == VK_ERROR_PRESENT_TIMING_QUEUE_FULL_EXT) {
        drain();
        p.pNext = original;
        r = next(queue, &p);
        restore();
        return r;
    }
    restore();
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
        std::lock_guard g(lock_);
        ++queries_;
        ++presentsThisFrame_;
        pending_.push_back(Pending{gameTime, startTime, gameStages});
    }
    return r;
}

VkResult PresentTiming::gameReports(VkPastPresentationTimingPropertiesEXT* props) {
    std::lock_guard g(lock_);
    drain();
    if (!props->pPresentationTimings) {
        props->presentationTimingCount = uint32_t(gameReports_.size());
        return VK_SUCCESS;
    }
    uint32_t n = 0;
    while (n < props->presentationTimingCount && !gameReports_.empty()) {
        const GameReport& g = gameReports_.front();
        VkPastPresentationTimingEXT& out = props->pPresentationTimings[n];
        VkPresentStageTimeEXT* stages = out.pPresentStages;
        const uint32_t room = out.presentStageCount;
        void* pNext = out.pNext;
        out = g.report;
        out.pNext = pNext;
        out.pPresentStages = stages;
        out.presentStageCount = std::min(room, g.report.presentStageCount);
        for (uint32_t j = 0; j < out.presentStageCount && stages; ++j) stages[j] = g.stages[j];
        gameReports_.pop_front();
        ++n;
    }
    props->presentationTimingCount = n;
    return gameReports_.empty() ? VK_SUCCESS : VK_INCOMPLETE;
}

int PresentTiming::waiting() const {
    if (!enabled_) return -1;
    std::lock_guard g(lock_);
    if (std::chrono::steady_clock::now() - lastShown_ > std::chrono::milliseconds(500)) return -1;
    return queries_ > reports_ ? int(queries_ - reports_) : 0;
}

void PresentTiming::waitForDisplay(int extra, double maxMs) {
    const int presents = presentsThisFrame_ + extra;
    presentsThisFrame_ = 0;
    if (!enabled_) return;
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(int64_t(maxMs * 1000));
    drain();
    while (waiting() >= 0 && waiting() > presents && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::microseconds(250));
        drain();
    }
}

void PresentTiming::drain() {
    if (!enabled_) return;
    std::lock_guard g(lock_);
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
        const VkResult r = gd_.vkGetPastPresentationTimingEXT(gd_.device, &pi, &pp);
        static const bool debug = std::getenv("LIQUIDFRAMES_TIMING_DEBUG") != nullptr;
        if (debug && (r < 0 || pp.presentationTimingCount))
            for (uint32_t i = 0; i < (r < 0 ? 0u : pp.presentationTimingCount); ++i) {
                std::fprintf(stderr, "liquidframes: timing report: id %llu, %u stages:", (unsigned long long)past[i].presentId,
                             past[i].presentStageCount);
                for (uint32_t j = 0; j < past[i].presentStageCount; ++j)
                    std::fprintf(stderr, " [stage %u t %.3f]", past[i].pPresentStages[j].stage,
                                 double(past[i].pPresentStages[j].time) * 1e-9);
                std::fprintf(stderr, " complete %u (queries %llu reports %llu)\n", past[i].reportComplete, (unsigned long long)queries_, (unsigned long long)reports_);
            }
        if (r < 0) {
            if (debug) std::fprintf(stderr, "liquidframes: timing report error %d\n", int(r));
            return;
        }
        for (uint32_t i = 0; i < pp.presentationTimingCount; ++i) {
            ++reports_;
            const Pending pend = pending_.empty() ? Pending{} : pending_.front();
            if (!pending_.empty()) pending_.pop_front();
            const double gameTime = pend.gameTime;
            if (pend.gameStages) {
                GameReport g{};
                g.report = past[i];
                g.report.pNext = nullptr;
                uint32_t n = 0;
                for (uint32_t j = 0; j < past[i].presentStageCount && n < g.stages.size(); ++j)
                    if (past[i].pPresentStages[j].stage & pend.gameStages) g.stages[n++] = past[i].pPresentStages[j];
                g.report.presentStageCount = n;
                gameReports_.push_back(g);
                if (gameReports_.size() > 256) gameReports_.pop_front();
            }
            for (uint32_t j = 0; j < past[i].presentStageCount; ++j)
                if (past[i].pPresentStages[j].stage == stage_ && past[i].pPresentStages[j].time) {
                    const double shown = double(past[i].pPresentStages[j].time) * 1e-9;
                    lastShown_ = std::chrono::steady_clock::now();
                    pacer_.displayed(shown);
                    const double sl = shown - pend.startTime;
                    if (pend.startTime > 0 && sl > 0 && sl < 1.0) {
                        starts_.push_back(sl);
                        startSum_ += sl;
                        ++startN_;
                        if (starts_.size() > 60) {
                            startSum_ -= starts_.front();
                            starts_.pop_front();
                            --startN_;
                        }
                    }
                    const double lat = shown - gameTime;
                    if (gameTime > 0 && lat > 0 && lat < 1.0) {
                        latencies_.push_back(lat);
                        latencySum_ += lat;
                        ++latencyN_;
                        if (latencies_.size() > 60) {
                            latencySum_ -= latencies_.front();
                            latencies_.pop_front();
                            --latencyN_;
                        }
                    }
                }
        }
        if (r != VK_INCOMPLETE && pp.presentationTimingCount < past.size()) return;
    }
}

void FgSwapchain::dump(uint64_t k) {
    const std::string dir = std::getenv("LIQUIDFRAMES_DUMP");
    auto write = [&](const std::string& name, const std::vector<uint8_t>& rgba) {
        FILE* f = std::fopen((dir + "/" + name + ".ppm").c_str(), "wb");
        if (!f) return;
        std::fprintf(f, "P6\n%u %u\n255\n", extent_.width, extent_.height);
        const bool bgra = format_ == VK_FORMAT_B8G8R8A8_UNORM || format_ == VK_FORMAT_B8G8R8A8_SRGB;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
            const uint8_t px[3] = {rgba[i + (bgra ? 2 : 0)], rgba[i + 1], rgba[i + (bgra ? 0 : 2)]};
            std::fwrite(px, 1, 3, f);
        }
        std::fclose(f);
    };
    write("previous", ctx_->debugDownload(ctx_->input(int((k + 1) % 2))));
    for (uint32_t i = 0; i < generated_; ++i) write("generated-" + std::to_string(i), ctx_->debugDownload(ctx_->output(i)));
    write("current", ctx_->debugDownload(ctx_->input(int(k % 2))));
    std::fprintf(stderr, "liquidframes: dumped frame %llu to %s\n", static_cast<unsigned long long>(k), dir.c_str());
}

}
