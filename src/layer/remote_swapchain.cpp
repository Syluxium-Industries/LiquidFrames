// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "layer/remote_swapchain.hpp"

#include <chrono>

#include "layer/dual_swapchain.hpp"
#include "layer/surface_hooks.hpp"

#include <algorithm>
#include <stdexcept>

namespace liquidframes::layer {

namespace {

constexpr uint64_t kSecond = 1'000'000'000ull;

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw fg::VulkanError(r, what);
}

}

RemoteSwapchain::RemoteSwapchain(GameDevice& gd, fg::Device& engine, const fg::NativeWindow& window,
                                 const VkSwapchainCreateInfoKHR& info, uint32_t generated, float flowScale,
                                 VkPresentModeKHR presentMode, const PacerConfig& pacing)
    : gd_(gd), engine_(engine), extent_(info.imageExtent), format_(info.imageFormat), generated_(generated),
      pacing_(pacing), vsync_(presentMode == VK_PRESENT_MODE_FIFO_KHR || presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR),
      pacer_([&] { PacerConfig c = pacing; c.maxGenerated = generated; return c; }()) {
    if (!gd_.hostImport || !gd_.vkWaitSemaphores || !gd_.vkGetSemaphoreCounterValue)
        throw std::runtime_error("the game's GPU lacks host memory import or timeline semaphores");
    const VkFormat engineFormat = dualFrameFormat(format_);
    if (engineFormat == VK_FORMAT_UNDEFINED) throw std::runtime_error("unsupported swapchain format");
    const bool hdr = pacing.forceHdr || info.imageColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ||
                     info.imageColorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
    try {
        ctx_ = std::make_unique<fg::Context>(engine_, fg::ContextOptions{.extent = extent_,
                                                                         .hdr = hdr,
                                                                         .flowScale = flowScale,
                                                                         .generated = generated_,
                                                                         .exportable = false,
                                                                         .frameFormat = engineFormat,
                                                                         .fusion = pacing.fusion});
        frames_ = std::make_unique<fg::HostFrames>(extent_, generated_, 65536,
                                                   engineFormat == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4);
        bridge_ = std::make_unique<fg::HostBridge>(engine_, *ctx_, *frames_);
        presenter_ = std::make_unique<fg::Presenter>(engine_, window, format_, info.imageColorSpace, presentMode, extent_);
        presenter_->refreshFallback(windowRefreshPeriod(window));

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
        if (!bits) throw std::runtime_error("no memory type for the shared frames");
        VkPhysicalDeviceMemoryProperties mp{};
        gd_.getMemoryProperties(gd_.physical, &mp);
        uint32_t type = UINT32_MAX;
        for (uint32_t i = 0; i < mp.memoryTypeCount && type == UINT32_MAX; ++i)
            if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) type = i;
        for (uint32_t i = 0; i < mp.memoryTypeCount && type == UINT32_MAX; ++i)
            if (bits & (1u << i)) type = i;
        VkImportMemoryHostPointerInfoEXT imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
        imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
        imp.pHostPointer = frames_->base();
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp};
        mai.allocationSize = frames_->totalBytes();
        mai.memoryTypeIndex = type;
        check(gd_.vkAllocateMemory(gd_.device, &mai, nullptr, &bufferMemory_), "import shared frames");
        check(gd_.vkBindBufferMemory(gd_.device, buffer_, bufferMemory_, 0), "bind shared frames");

        VkSemaphoreTypeCreateInfo tl{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        tl.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &tl};
        check(gd_.vkCreateSemaphore(gd_.device, &sci, nullptr, &copied_), "copy timeline");
        VkImageFormatListCreateInfo formatList{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
        for (auto* b = static_cast<const VkBaseInStructure*>(info.pNext); b; b = b->pNext)
            if (b->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) {
                formatList = *reinterpret_cast<const VkImageFormatListCreateInfo*>(b);
                formatList.pNext = nullptr;
            }
        const uint32_t count = std::clamp(info.minImageCount + 1, 3u, 8u);
        for (uint32_t i = 0; i < count; ++i) {
            VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            if (info.flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR) {
                ici.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
                if (formatList.viewFormatCount) ici.pNext = &formatList;
            }
            ici.imageType = VK_IMAGE_TYPE_2D;
            ici.format = format_;
            ici.extent = {extent_.width, extent_.height, 1};
            ici.mipLevels = 1;
            ici.arrayLayers = info.imageArrayLayers;
            ici.samples = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling = VK_IMAGE_TILING_OPTIMAL;
            ici.usage = info.imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            ici.sharingMode = info.imageSharingMode;
            ici.queueFamilyIndexCount = info.queueFamilyIndexCount;
            ici.pQueueFamilyIndices = info.pQueueFamilyIndices;
            VkImage img;
            check(gd_.vkCreateImage(gd_.device, &ici, nullptr, &img), "virtual swapchain image");
            images_.push_back(img);
            VkMemoryRequirements imr;
            gd_.vkGetImageMemoryRequirements(gd_.device, img, &imr);
            VkMemoryAllocateInfo iai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            iai.allocationSize = imr.size;
            iai.memoryTypeIndex = gd_.deviceLocalMemoryType(imr.memoryTypeBits);
            VkDeviceMemory m;
            check(gd_.vkAllocateMemory(gd_.device, &iai, nullptr, &m), "virtual swapchain memory");
            memory_.push_back(m);
            check(gd_.vkBindImageMemory(gd_.device, img, m, 0), "bind virtual swapchain memory");
        }
        acquired_.assign(count, false);
        lastUse_.assign(count, 0);
        worker_ = std::thread([this] { workerLoop(); });
    } catch (...) {
        cleanup();
        throw;
    }
}

RemoteSwapchain::~RemoteSwapchain() { cleanup(); }

void RemoteSwapchain::retire() {
    {
        std::lock_guard l(jobLock_);
        stop_ = true;
    }
    jobCv_.notify_all();
    if (worker_.joinable()) worker_.join();
    presenter_.reset();
}

void RemoteSwapchain::cleanup() {
    retire();
    const VkDevice d = gd_.device;
    if (d) gd_.vkDeviceWaitIdle(d);
    if (pool_) gd_.vkDestroyCommandPool(d, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    for (auto i : images_) gd_.vkDestroyImage(d, i, nullptr);
    images_.clear();
    for (auto m : memory_) gd_.vkFreeMemory(d, m, nullptr);
    memory_.clear();
    if (copied_) gd_.vkDestroySemaphore(d, copied_, nullptr);
    copied_ = VK_NULL_HANDLE;
    if (buffer_) gd_.vkDestroyBuffer(d, buffer_, nullptr);
    if (bufferMemory_) gd_.vkFreeMemory(d, bufferMemory_, nullptr);
    buffer_ = VK_NULL_HANDLE;
    bufferMemory_ = VK_NULL_HANDLE;
    bridge_.reset();
    ctx_.reset();
    frames_.reset();
}

VkResult RemoteSwapchain::getImages(uint32_t* count, VkImage* images) {
    if (!images) {
        *count = uint32_t(images_.size());
        return VK_SUCCESS;
    }
    const uint32_t n = std::min<uint32_t>(*count, uint32_t(images_.size()));
    std::copy_n(images_.begin(), n, images);
    *count = n;
    return n < images_.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult RemoteSwapchain::acquire(uint64_t timeoutNs, VkSemaphore semaphore, VkFence fence, uint32_t* index,
                                  VkQueue queue) {
    if (failed_) return VK_ERROR_OUT_OF_DATE_KHR;
    int pick = -1;
    {
        std::lock_guard l(stateLock_);
        uint64_t done = 0;
        gd_.vkGetSemaphoreCounterValue(gd_.device, copied_, &done);
        uint64_t oldest = UINT64_MAX;
        int oldestIdx = -1;
        for (size_t i = 0; i < images_.size(); ++i) {
            if (acquired_[i]) continue;
            if (lastUse_[i] <= done) { pick = int(i); break; }
            if (lastUse_[i] < oldest) { oldest = lastUse_[i]; oldestIdx = int(i); }
        }
        if (pick < 0 && oldestIdx < 0) return timeoutNs ? VK_TIMEOUT : VK_NOT_READY;
        if (pick < 0) {
            VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wi.semaphoreCount = 1;
            wi.pSemaphores = &copied_;
            wi.pValues = &oldest;
            const VkResult r = gd_.vkWaitSemaphores(gd_.device, &wi, timeoutNs);
            if (r != VK_SUCCESS) return timeoutNs ? VK_TIMEOUT : VK_NOT_READY;
            pick = oldestIdx;
        }
        acquired_[size_t(pick)] = true;
    }
    *index = uint32_t(pick);
    if (semaphore || fence) {
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.signalSemaphoreCount = semaphore ? 1 : 0;
        si.pSignalSemaphores = &semaphore;
        const VkResult r = gd_.vkQueueSubmit(queue, 1, &si, fence);
        if (r != VK_SUCCESS) return r;
    }
    return VK_SUCCESS;
}

void RemoteSwapchain::release(uint32_t count, const uint32_t* indices) {
    std::lock_guard l(stateLock_);
    for (uint32_t i = 0; i < count; ++i)
        if (indices[i] < acquired_.size()) acquired_[indices[i]] = false;
}

void RemoteSwapchain::ensurePool(uint32_t family) {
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
    cmd_.assign(images_.size(), VK_NULL_HANDLE);
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool_;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = uint32_t(cmd_.size());
    check(gd_.vkAllocateCommandBuffers(gd_.device, &ai, cmd_.data()), "command buffers");
    for (auto cb : cmd_)
        if (gd_.setLoaderData) gd_.setLoaderData(gd_.device, cb);
}

VkResult RemoteSwapchain::present(VkQueue queue, uint32_t family, uint32_t imageIndex, const VkSemaphore* waits,
                                  uint32_t waitCount, const void* pNext) {
    if (failed_) return VK_ERROR_OUT_OF_DATE_KHR;
    if (imageIndex >= images_.size()) return VK_ERROR_OUT_OF_DATE_KHR;
    pacer_.limitGame();
    ensurePool(family);
    uint64_t k;
    VkFence presentFence = VK_NULL_HANDLE;
    {
        std::lock_guard l(stateLock_);
        k = frame_++;
        for (auto* b = static_cast<const VkBaseInStructure*>(pNext); b; b = b->pNext) {
            if (b->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR) {
                auto* p = reinterpret_cast<const VkPresentIdKHR*>(b);
                if (p->swapchainCount && p->pPresentIds && p->pPresentIds[0]) presentIds_[p->pPresentIds[0]] = k;
                while (presentIds_.size() > 64) presentIds_.erase(presentIds_.begin());
            } else if (b->sType == VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR) {
                auto* p = reinterpret_cast<const VkPresentId2KHR*>(b);
                if (p->swapchainCount && p->pPresentIds && p->pPresentIds[0]) presentIds_[p->pPresentIds[0]] = k;
                while (presentIds_.size() > 64) presentIds_.erase(presentIds_.begin());
            } else if (b->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT) {
                auto* p = reinterpret_cast<const VkSwapchainPresentFenceInfoEXT*>(b);
                if (p->swapchainCount && p->pFences) presentFence = p->pFences[0];
            }
        }
    }
    if (k >= 2) bridge_->waitUploaded(k - 2, kSecond);

    VkCommandBuffer cb = cmd_[imageIndex];
    VkImage img = images_[imageIndex];
    gd_.vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    gd_.vkBeginCommandBuffer(cb, &bi);
    VkImageMemoryBarrier pre{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    pre.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    pre.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    pre.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    pre.srcQueueFamilyIndex = pre.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre.image = img;
    pre.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &pre);
    VkBufferImageCopy region{};
    region.bufferOffset = frames_->inputOffset(int(k % 2));
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {extent_.width, extent_.height, 1};
    gd_.vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer_, 1, &region);
    VkImageMemoryBarrier post = pre;
    post.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    post.dstAccessMask = 0;
    post.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    post.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 1, &toHost, 0, nullptr, 1,
                             &post);
    check(gd_.vkEndCommandBuffer(cb), "record copy to RAM");

    const uint64_t copiedValue = k + 1;
    std::vector<VkPipelineStageFlags> stages(waitCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    std::vector<uint64_t> waitValues(waitCount, 0);
    VkTimelineSemaphoreSubmitInfo tl{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    tl.waitSemaphoreValueCount = waitCount;
    tl.pWaitSemaphoreValues = waitValues.data();
    tl.signalSemaphoreValueCount = 1;
    tl.pSignalSemaphoreValues = &copiedValue;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, &tl};
    si.waitSemaphoreCount = waitCount;
    si.pWaitSemaphores = waits;
    si.pWaitDstStageMask = stages.data();
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &copied_;
    check(gd_.vkQueueSubmit(queue, 1, &si, presentFence), "submit copy to RAM");
    {
        std::lock_guard l(stateLock_);
        acquired_[imageIndex] = false;
        lastUse_[imageIndex] = copiedValue;
    }
    Pacer::Plan plan;
    const double gameTime = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    {
        std::lock_guard pl(pacerLock_);
        pacer_.realFrame(gameTime);
        plan = pacer_.plan(waiting_.load());
    }
    {
        std::lock_guard l(jobLock_);
        jobs_.push_back(Job{k, plan, gameTime});
    }
    jobCv_.notify_one();
    return VK_SUCCESS;
}

void RemoteSwapchain::workerLoop() {
    for (;;) {
        Job job;
        {
            std::unique_lock l(jobLock_);
            jobCv_.wait(l, [&] { return stop_ || !jobs_.empty(); });
            if (stop_) return;
            job = jobs_.front();
            jobs_.pop_front();
        }
        if (failed_) continue;
        try {
            const uint64_t k = job.k;
            const uint64_t v = k + 1;
            VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wi.semaphoreCount = 1;
            wi.pSemaphores = &copied_;
            wi.pValues = &v;
            gd_.vkWaitSemaphores(gd_.device, &wi, kSecond);
            const VkSemaphore shown = presenter_->shownTimeline();
            bridge_->upload(k, k >= 2 ? shown : VK_NULL_HANDLE, k >= 2 ? k - 1 : 0);
            {
                std::lock_guard pl(pacerLock_);
                if (presenter_->refreshHint() > 0) pacer_.refreshHint(presenter_->refreshHint());
                presenter_->drainTiming([this](double t, double gameTime) {
                    pacer_.displayed(t);
                    const double latency = t - gameTime;
                    if (gameTime > 0 && latency > 0 && latency < 1.0) {
                        latencies_.push_back(latency);
                        latencySum_ += latency;
                        if (latencies_.size() > 60) {
                            latencySum_ -= latencies_.front();
                            latencies_.pop_front();
                        }
                    }
                });
            }
            waiting_ = presenter_->waiting();
            const Pacer::Plan& plan = job.plan;
            if (pacing_.adaptive || plan.count != generated_) ctx_->submit(k, plan.count, plan.times.data());
            else ctx_->submit(k);
            const double spacing = !vsync_ ? plan.spacing : 0;
            for (uint32_t i = 0; i < plan.count; ++i) {
                const bool last = i + 1 == plan.count;
                if (presenter_->show(ctx_->output(i), ctx_->timelineSemaphore(), ctx_->generated(k, i),
                                     last ? ctx_->consumedSemaphore() : VK_NULL_HANDLE, k + 1, spacing))
                    ++generatedShown_;
            }
            if (plan.count == 0)
                presenter_->signal(ctx_->timelineSemaphore(), ctx_->generated(k, generated_ - 1),
                                   ctx_->consumedSemaphore(), k + 1);
            presenter_->show(ctx_->input(int(k % 2)), ctx_->timelineSemaphore(), ctx_->inputReady(k), shown, k + 1, spacing,
                             job.gameTime);
        } catch (const std::exception& e) {
            failure_ = e.what();
            failed_ = true;
        }
    }
}

FgSwapchainStats RemoteSwapchain::pacingStats() {
    std::lock_guard pl(pacerLock_);
    FgSwapchainStats st;
    st.gameMs = pacer_.gameInterval() * 1e3;
    st.refreshMs = pacer_.refresh() * 1e3;
    st.step = pacer_.step();
    st.correction = pacer_.correction();
    st.jitterMs = pacer_.jitter() * 1e3;
    st.spreadMs = pacer_.spread() * 1e3;
    st.evenShare = pacer_.evenShare();
    st.waiting = waiting_.load();
    st.latencyMs = latencies_.empty() ? 0 : latencySum_ / double(latencies_.size()) * 1e3;
    return st;
}

VkResult RemoteSwapchain::waitForPresent(uint64_t presentId, uint64_t timeoutNs) {
    uint64_t k;
    {
        std::lock_guard l(stateLock_);
        auto it = presentIds_.find(presentId);
        if (it == presentIds_.end()) return VK_SUCCESS;
        k = it->second;
    }
    if (!presenter_) return VK_SUCCESS;
    const uint64_t v = k + 1;
    VkSemaphore s = presenter_->shownTimeline();
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &s;
    wi.pValues = &v;
    return engine_.vk().vkWaitSemaphores(engine_.handle(), &wi, timeoutNs) == VK_SUCCESS ? VK_SUCCESS : VK_TIMEOUT;
}

}
