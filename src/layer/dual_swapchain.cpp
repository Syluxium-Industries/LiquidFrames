// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "layer/dual_swapchain.hpp"

#include <chrono>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

namespace liquidframes::layer {

namespace {

constexpr uint64_t kSecond = 1'000'000'000ull;

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw fg::VulkanError(r, what);
}

VkImageMemoryBarrier imageBarrier(VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}

}

VkFormat dualFrameFormat(VkFormat swapchain) {
    switch (swapchain) {
        case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_A8B8G8R8_UNORM_PACK32: case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
            return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        default:
            return VK_FORMAT_UNDEFINED;
    }
}

DualGpuSwapchain::DualGpuSwapchain(GameDevice& gd, fg::Device& engine, VkSwapchainKHR swapchain,
                                   const VkSwapchainCreateInfoKHR& info, uint32_t generated, float flowScale,
                                   const PacingSetup& pacing)
    : gd_(gd), swapchain_(swapchain), extent_(info.imageExtent), format_(info.imageFormat), generated_(generated),
      pacing_(pacing), pacer_([&] { PacerConfig c = pacing.pacer; c.maxGenerated = generated; return c; }()) {
    timing_ = std::make_unique<PresentTiming>(gd_, swapchain_, pacing_, pacer_);
    if (const char* p = std::getenv("SYLUXIUM_MOTION_PATIENCE")) second_ *= uint64_t(std::clamp(std::atoi(p), 1, 600));
    copy_ = !gd_.hostImport || !gd_.vkGetMemoryHostPointerPropertiesEXT || !engine.hostImport() ||
            std::getenv("LIQUIDFRAMES_COPY") != nullptr;
    if (std::getenv("LIQUIDFRAMES_SYNC")) sync_ = true;
    if (const char* d = std::getenv("LIQUIDFRAMES_DUMP"); d && *d) {
        const char* f = std::getenv("LIQUIDFRAMES_DUMP_FRAME");
        dumpFrame_ = f ? std::strtoull(f, nullptr, 10) : 120;
    }
    const VkFormat engineFormat = dualFrameFormat(format_);
    if (engineFormat == VK_FORMAT_UNDEFINED)
        throw std::runtime_error("swapchain format " + std::to_string(int(format_)) + " isn't supported for dual-GPU");
    const bool hdr = info.imageColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ||
                     info.imageColorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
    try {
        ctx_ = std::make_unique<fg::Context>(engine, fg::ContextOptions{.extent = extent_,
                                                                        .hdr = hdr,
                                                                        .flowScale = flowScale,
                                                                        .generated = generated,
                                                                        .exportable = false,
                                                                        .frameFormat = engineFormat});
        frames_ = std::make_unique<fg::HostFrames>(extent_, generated_, 65536,
                                                   engineFormat == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4, copy_);
        bridge_ = std::make_unique<fg::HostBridge>(engine, *ctx_, *frames_);

        if (copy_) {
            VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bci.size = frames_->totalBytes();
            bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            check(gd_.vkCreateBuffer(gd_.device, &bci, nullptr, &buffer_), "frame buffer");
            VkMemoryRequirements mr;
            gd_.vkGetBufferMemoryRequirements(gd_.device, buffer_, &mr);
            VkPhysicalDeviceMemoryProperties mp{};
            gd_.getMemoryProperties(gd_.physical, &mp);
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.allocationSize = mr.size;
            mai.memoryTypeIndex = UINT32_MAX;
            const VkMemoryPropertyFlags plain = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            for (VkMemoryPropertyFlags want : {VkMemoryPropertyFlags(plain | VK_MEMORY_PROPERTY_HOST_CACHED_BIT), plain})
                for (uint32_t i = 0; i < mp.memoryTypeCount && mai.memoryTypeIndex == UINT32_MAX; ++i)
                    if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
                        mai.memoryTypeIndex = i;
            if (mai.memoryTypeIndex == UINT32_MAX) throw std::runtime_error("the game's GPU has no memory the CPU can read");
            check(gd_.vkAllocateMemory(gd_.device, &mai, nullptr, &memory_), "frame memory");
            check(gd_.vkBindBufferMemory(gd_.device, buffer_, memory_, 0), "bind frame memory");
            void* m = nullptr;
            check(gd_.vkMapMemory(gd_.device, memory_, 0, VK_WHOLE_SIZE, 0, &m), "map frame memory");
            map_ = static_cast<uint8_t*>(m);
        } else {
        VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
        ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &ext};
        bci.size = frames_->totalBytes();
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        check(gd_.vkCreateBuffer(gd_.device, &bci, nullptr, &buffer_), "shared frame buffer");
        VkMemoryHostPointerPropertiesEXT hp{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
        check(gd_.vkGetMemoryHostPointerPropertiesEXT(gd_.device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                                      frames_->base(), &hp),
              "host pointer properties");
        VkMemoryRequirements mr;
        gd_.vkGetBufferMemoryRequirements(gd_.device, buffer_, &mr);
        const uint32_t bits = hp.memoryTypeBits & mr.memoryTypeBits;
        if (!bits) throw std::runtime_error("the game's GPU has no memory type for the shared frames");
        VkImportMemoryHostPointerInfoEXT imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
        imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
        imp.pHostPointer = frames_->base();
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp};
        mai.allocationSize = frames_->totalBytes();
        VkPhysicalDeviceMemoryProperties mp{};
        gd_.getMemoryProperties(gd_.physical, &mp);
        mai.memoryTypeIndex = UINT32_MAX;
        for (uint32_t i = 0; i < mp.memoryTypeCount && mai.memoryTypeIndex == UINT32_MAX; ++i)
            if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
                mai.memoryTypeIndex = i;
        for (uint32_t i = 0; i < mp.memoryTypeCount && mai.memoryTypeIndex == UINT32_MAX; ++i)
            if (bits & (1u << i)) mai.memoryTypeIndex = i;
        check(gd_.vkAllocateMemory(gd_.device, &mai, nullptr, &memory_), "import shared frames");
        check(gd_.vkBindBufferMemory(gd_.device, buffer_, memory_, 0), "bind shared frames");
        }

        uint32_t n = 0;
        gd_.vkGetSwapchainImagesKHR(gd_.device, swapchain_, &n, nullptr);
        swapImages_.resize(n);
        gd_.vkGetSwapchainImagesKHR(gd_.device, swapchain_, &n, swapImages_.data());

        for (auto& s : slots_) {
            s.inDone = fence();
            s.realReady = semaphore();
            for (uint32_t i = 0; i < generated_; ++i) {
                s.outDone.push_back(fence());
                s.outPending.push_back(false);
                s.acquired.push_back(semaphore());
                s.outReady.push_back(semaphore());
            }
        }
    } catch (...) {
        cleanup();
        throw;
    }
}

DualGpuSwapchain::~DualGpuSwapchain() { cleanup(); }

void DualGpuSwapchain::cleanup() {
    {
        std::lock_guard l(jobLock_);
        stop_ = true;
    }
    jobCv_.notify_all();
    if (worker_.joinable()) worker_.join();
    const VkDevice d = gd_.device;
    if (d) gd_.vkDeviceWaitIdle(d);
    for (auto& s : slots_) {
        if (s.inDone) gd_.vkDestroyFence(d, s.inDone, nullptr);
        if (s.realReady) gd_.vkDestroySemaphore(d, s.realReady, nullptr);
        for (auto f : s.outDone) gd_.vkDestroyFence(d, f, nullptr);
        for (auto x : s.acquired) gd_.vkDestroySemaphore(d, x, nullptr);
        for (auto x : s.outReady) gd_.vkDestroySemaphore(d, x, nullptr);
        s = {};
    }
    if (pool_) gd_.vkDestroyCommandPool(d, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    if (buffer_) gd_.vkDestroyBuffer(d, buffer_, nullptr);
    if (map_) gd_.vkUnmapMemory(d, memory_);
    map_ = nullptr;
    if (memory_) gd_.vkFreeMemory(d, memory_, nullptr);
    buffer_ = VK_NULL_HANDLE;
    memory_ = VK_NULL_HANDLE;
    bridge_.reset();
    ctx_.reset();
    frames_.reset();
}

VkSemaphore DualGpuSwapchain::semaphore() {
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore s;
    check(gd_.vkCreateSemaphore(gd_.device, &sci, nullptr, &s), "semaphore");
    return s;
}

VkFence DualGpuSwapchain::fence() {
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence f;
    check(gd_.vkCreateFence(gd_.device, &fci, nullptr, &f), "fence");
    return f;
}

void DualGpuSwapchain::ensurePool(uint32_t family) {
    if (pool_ && poolFamily_ == family) return;
    if (pool_) {
        gd_.vkDeviceWaitIdle(gd_.device);
        gd_.vkDestroyCommandPool(gd_.device, pool_, nullptr);
    }
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = family;
    check(gd_.vkCreateCommandPool(gd_.device, &cpi, nullptr, &pool_), "command pool");
    poolFamily_ = family;
    auto alloc = [&] {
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

void DualGpuSwapchain::waitOutputs(Slot& s) {
    for (uint32_t i = 0; i < generated_; ++i)
        if (s.outPending[i]) {
            gd_.vkWaitForFences(gd_.device, 1, &s.outDone[i], VK_TRUE, second_);
            gd_.vkResetFences(gd_.device, 1, &s.outDone[i]);
            s.outPending[i] = false;
        }
}

bool DualGpuSwapchain::presentAccepted(uint64_t id) {
    if (!waitLogged_.exchange(true))
        std::fprintf(stderr, "liquidframes: the game waits for each frame to be shown: answered when the frame is handed over\n");
    return id <= acceptedId_.load();
}

void DualGpuSwapchain::Extras::capture(const void* pNext) {
    hasId = hasId2 = hasFence = hasMode = false;
    for (auto* b = static_cast<const VkBaseInStructure*>(pNext); b; b = b->pNext) {
        if (b->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR) {
            auto* p = reinterpret_cast<const VkPresentIdKHR*>(b);
            if (p->swapchainCount >= 1 && p->pPresentIds) { idValue = p->pPresentIds[0]; hasId = true; }
        } else if (b->sType == VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR) {
            auto* p = reinterpret_cast<const VkPresentId2KHR*>(b);
            if (p->swapchainCount >= 1 && p->pPresentIds) { id2Value = p->pPresentIds[0]; hasId2 = true; }
        } else if (b->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT) {
            auto* p = reinterpret_cast<const VkSwapchainPresentFenceInfoEXT*>(b);
            if (p->swapchainCount >= 1 && p->pFences) { fenceValue = p->pFences[0]; hasFence = true; }
        } else if (b->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT) {
            auto* p = reinterpret_cast<const VkSwapchainPresentModeInfoEXT*>(b);
            if (p->swapchainCount >= 1 && p->pPresentModes) { modeValue = p->pPresentModes[0]; hasMode = true; }
        }
    }
}

const void* DualGpuSwapchain::Extras::chain() {
    const void* head = nullptr;
    if (hasId) { id.pNext = head; id.swapchainCount = 1; id.pPresentIds = &idValue; head = &id; }
    if (hasId2) { id2.pNext = head; id2.swapchainCount = 1; id2.pPresentIds = &id2Value; head = &id2; }
    if (hasFence) { fence.pNext = head; fence.swapchainCount = 1; fence.pFences = &fenceValue; head = &fence; }
    if (hasMode) { mode.pNext = head; mode.swapchainCount = 1; mode.pPresentModes = &modeValue; head = &mode; }
    return head;
}

void DualGpuSwapchain::workerLoop() {
    for (;;) {
        Job job;
        {
            std::unique_lock l(jobLock_);
            jobCv_.wait(l, [&] { return stop_ || !jobs_.empty(); });
            if (stop_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        if (failed_) continue;
        try {
            gd_.vkWaitForFences(gd_.device, 1, &job.inDone, VK_TRUE, second_);
            for (auto f : job.prevOut) gd_.vkWaitForFences(gd_.device, 1, &f, VK_TRUE, second_);
            if (copy_) {
                const size_t at = frames_->inputOffset(int(job.k % 2));
                std::memcpy(bridge_->mapped() + at, map_ + at, frames_->frameBytes());
            }
            bridge_->signalConsumed(job.k);
            bridge_->upload(job.k);
            if (job.adaptive || job.plan.count != generated_) ctx_->submit(job.k, job.plan.count, job.plan.times.data());
            else ctx_->submit(job.k);
            for (uint32_t i = 0; i < job.plan.count; ++i) bridge_->download(job.k, i);
        } catch (const std::exception& e) {
            failure_ = e.what();
            failed_ = true;
        }
    }
}

VkResult DualGpuSwapchain::showPending(VkQueue queue, PFN_vkQueuePresentKHR next) {
    const uint64_t k = pending_.k;
    Slot& s = *pending_.slot;
    const VkBufferImageCopy region{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {extent_.width, extent_.height, 1}};

    VkResult status = VK_SUCCESS;
    const double spacing = !pacing_.vsync && pacing_.relative ? s.plan.spacing : 0;
    static const bool debug = std::getenv("LIQUIDFRAMES_TIMING_DEBUG") != nullptr;
    static uint64_t planned = 0, late = 0, noImage = 0;
    planned += s.plan.count;
    if (debug && k % 60 == 0)
        std::fprintf(stderr, "liquidframes: dual: planned %llu, not downloaded in time %llu, no free image %llu\n",
                     (unsigned long long)planned, (unsigned long long)late, (unsigned long long)noImage);
    for (uint32_t i = 0; i < s.plan.count; ++i) {
        if (!bridge_->waitDownloaded(k, i, second_ / 4)) { ++late; continue; }
        if (copy_) {
            const size_t at = frames_->outputOffset(i);
            std::memcpy(map_ + at, bridge_->mapped() + at, frames_->frameBytes());
        }
        uint32_t idx = 0;
        const VkResult acq = gd_.vkAcquireNextImageKHR(gd_.device, swapchain_, kSecond / 10, s.acquired[i],
                                                       VK_NULL_HANDLE, &idx);
        if (acq == VK_TIMEOUT || acq == VK_NOT_READY) { ++noImage; continue; }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
            status = acq;
            break;
        }
        VkCommandBuffer cb = s.copyOut[i];
        gd_.vkResetCommandBuffer(cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        gd_.vkBeginCommandBuffer(cb, &bi);
        VkMemoryBarrier fromHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        fromHost.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
        fromHost.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        VkImageMemoryBarrier pre = imageBarrier(swapImages_[idx], VK_IMAGE_LAYOUT_UNDEFINED,
                                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &fromHost, 0, nullptr, 1, &pre);
        VkBufferImageCopy r = region;
        r.bufferOffset = frames_->outputOffset(i);
        gd_.vkCmdCopyBufferToImage(cb, buffer_, swapImages_[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        VkImageMemoryBarrier post = imageBarrier(swapImages_[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                                 VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &post);
        check(gd_.vkEndCommandBuffer(cb), "record copy from RAM");
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &s.acquired[i];
        si.pWaitDstStageMask = &stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &s.outReady[i];
        check(gd_.vkQueueSubmit(queue, 1, &si, s.outDone[i]), "submit copy from RAM");
        s.outPending[i] = true;

        VkPresentInfoKHR p{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        p.waitSemaphoreCount = 1;
        p.pWaitSemaphores = &s.outReady[i];
        p.swapchainCount = 1;
        p.pSwapchains = &swapchain_;
        p.pImageIndices = &idx;
        const VkResult pr = timing_->present(queue, next, p, spacing);
        if (pr != VK_SUCCESS && pr != VK_SUBOPTIMAL_KHR) {
            status = pr;
            break;
        }
        ++stats_.generatedShown;
    }

    VkPresentInfoKHR real{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, pending_.extras.chain()};
    real.waitSemaphoreCount = 1;
    real.pWaitSemaphores = &s.realReady;
    real.swapchainCount = 1;
    real.pSwapchains = &swapchain_;
    real.pImageIndices = &pending_.imageIndex;
    const VkResult r = timing_->present(queue, next, real, spacing, pending_.gameTime, pending_.startTime);
    if (!pacing_.tearing) timing_->waitForDisplay(1, 100.0);
    pending_.valid = false;
    ++stats_.frames;
    if (dumpFrame_ && k == dumpFrame_) dump(k);
    if (status == VK_ERROR_OUT_OF_DATE_KHR || status == VK_ERROR_SURFACE_LOST_KHR) return status;
    return r;
}

VkResult DualGpuSwapchain::present(VkQueue queue, uint32_t family, const VkPresentInfoKHR* info,
                                   PFN_vkQueuePresentKHR next) {
    if (failed_) throw std::runtime_error("dual-GPU worker: " + failure_);
    ensurePool(family);
    if (!worker_.joinable()) worker_ = std::thread([this] { workerLoop(); });

    VkResult result = VK_SUCCESS;
    std::vector<VkFence> prevOut;
    if (pending_.valid) {
        Slot* prevSlot = pending_.slot;
        result = showPending(queue, next);
        for (uint32_t i = 0; i < generated_; ++i)
            if (prevSlot->outPending[i]) prevOut.push_back(prevSlot->outDone[i]);
    } else {
        prevOut = std::move(lastOut_);
        lastOut_.clear();
    }

    const uint64_t k = frame_;
    Slot& s = slots_[k % slots_.size()];
    const uint32_t imageIndex = info->pImageIndices[0];
    if (k >= 2) bridge_->waitUploaded(k - 2, second_);
    if (s.used) waitOutputs(s);
    {
        VkCommandBuffer cb = s.copyIn;
        gd_.vkResetCommandBuffer(cb, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        gd_.vkBeginCommandBuffer(cb, &bi);
        VkImageMemoryBarrier pre = imageBarrier(swapImages_[imageIndex], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT,
                                                VK_ACCESS_TRANSFER_READ_BIT);
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &pre);
        VkBufferImageCopy r{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {extent_.width, extent_.height, 1}};
        r.bufferOffset = frames_->inputOffset(int(k % 2));
        gd_.vkCmdCopyImageToBuffer(cb, swapImages_[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer_, 1, &r);
        VkImageMemoryBarrier post = imageBarrier(swapImages_[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                 VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_READ_BIT, 0);
        VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 1, &toHost, 0,
                                 nullptr, 1, &post);
        check(gd_.vkEndCommandBuffer(cb), "record copy to RAM");
        std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = info->waitSemaphoreCount;
        si.pWaitSemaphores = info->pWaitSemaphores;
        si.pWaitDstStageMask = stages.data();
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &s.realReady;
        gd_.vkResetFences(gd_.device, 1, &s.inDone);
        check(gd_.vkQueueSubmit(queue, 1, &si, s.inDone), "submit copy to RAM");
    }
    s.used = true;
    pacer_.realFrame(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
    timing_->drain();
    s.plan = pacer_.plan(timing_->waiting());
    stats_.gameMs = pacer_.gameInterval() * 1e3;
    stats_.refreshMs = pacer_.refresh() * 1e3;
    stats_.step = pacer_.step();
    stats_.correction = pacer_.correction();
    stats_.jitterMs = pacer_.jitter() * 1e3;
    stats_.waiting = timing_->waiting();
    stats_.latencyMs = timing_->latencyMs();
    stats_.startLatencyMs = timing_->startLatencyMs();
    {
        std::lock_guard l(jobLock_);
        jobs_.push_back(Job{k, s.inDone, std::move(prevOut), s.plan, pacing_.pacer.adaptive});
    }
    jobCv_.notify_one();

    pending_.valid = true;
    pending_.gameTime = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    pending_.startTime = lastReturn_;
    pending_.k = k;
    pending_.imageIndex = imageIndex;
    pending_.slot = &s;
    pending_.extras.capture(info->pNext);
    if (pending_.extras.hasMode && pacing_.mode != VK_PRESENT_MODE_MAX_ENUM_KHR) pending_.extras.modeValue = pacing_.mode;
    if (pending_.extras.hasId2 || pending_.extras.hasId)
        acceptedId_ = std::max(acceptedId_.load(), pending_.extras.hasId2 ? pending_.extras.id2Value : pending_.extras.idValue);
    if (pending_.extras.hasFence && !sync_) {
        if (!fenceLogged_) {
            fenceLogged_ = true;
            std::fprintf(stderr, "liquidframes: the game asks to be told when each frame is handed over: answered at once\n");
        }
        check(gd_.vkQueueSubmit(queue, 0, nullptr, pending_.extras.fenceValue), "answer present fence");
        pending_.extras.hasFence = false;
    }
    ++frame_;
    if (sync_) {
        const VkResult shown = showPending(queue, next);
        if (shown != VK_SUCCESS) result = shown;
        for (uint32_t i = 0; i < generated_; ++i)
            if (s.outPending[i]) lastOut_.push_back(s.outDone[i]);
    }
    lastReturn_ = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return result;
}

void DualGpuSwapchain::dump(uint64_t k) {
    const std::string dir = std::getenv("LIQUIDFRAMES_DUMP");
    gd_.vkDeviceWaitIdle(gd_.device);
    const bool bgra = format_ == VK_FORMAT_B8G8R8A8_UNORM || format_ == VK_FORMAT_B8G8R8A8_SRGB;
    auto write = [&](const std::string& name, size_t offset) {
        FILE* f = std::fopen((dir + "/" + name + ".ppm").c_str(), "wb");
        if (!f) return;
        std::fprintf(f, "P6\n%u %u\n255\n", extent_.width, extent_.height);
        const auto* px = (copy_ ? map_ : static_cast<const uint8_t*>(frames_->base())) + offset;
        const bool ten = format_ == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || format_ == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        const bool swap10 = format_ == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        for (size_t i = 0; i + 4 <= frames_->frameBytes() && frames_->frameBytes() == size_t(extent_.width) * extent_.height * 4; i += 4) {
            uint8_t rgb[3];
            if (ten) {
                uint32_t v;
                std::memcpy(&v, px + i, 4);
                const uint8_t c0 = uint8_t((v & 1023) >> 2), c1 = uint8_t(((v >> 10) & 1023) >> 2), c2 = uint8_t(((v >> 20) & 1023) >> 2);
                rgb[0] = swap10 ? c2 : c0; rgb[1] = c1; rgb[2] = swap10 ? c0 : c2;
            } else {
                rgb[0] = px[i + (bgra ? 2 : 0)]; rgb[1] = px[i + 1]; rgb[2] = px[i + (bgra ? 0 : 2)];
            }
            std::fwrite(rgb, 1, 3, f);
        }
        std::fclose(f);
    };
    write("previous", frames_->inputOffset(int((k + 1) % 2)));
    for (uint32_t i = 0; i < generated_; ++i) write("generated-" + std::to_string(i), frames_->outputOffset(i));
    write("current", frames_->inputOffset(int(k % 2)));
    std::fprintf(stderr, "liquidframes: dumped dual-GPU frame %llu to %s\n", static_cast<unsigned long long>(k), dir.c_str());
}

}
