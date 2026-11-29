// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "framegen/host_bridge.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

namespace liquidframes::fg {

HostFrames::HostFrames(VkExtent2D extent, uint32_t generated, size_t alignment, size_t bytesPerPixel, bool copies)
    : extent_(extent), copies_(copies) {
    const size_t page = size_t(sysconf(_SC_PAGESIZE));
    alignment = std::max({alignment, page, size_t(256)});
    frame_ = size_t(extent.width) * extent.height * bytesPerPixel;
    stride_ = (frame_ + alignment - 1) / alignment * alignment;
    total_ = stride_ * (2 + generated);
    base_ = std::aligned_alloc(alignment, total_);
    if (!base_) throw std::runtime_error("out of memory for dual-GPU frames");
    madvise(base_, total_, MADV_DONTFORK);
}

HostFrames::~HostFrames() { std::free(base_); }

HostBridge::HostBridge(Device& dev, Context& ctx, const HostFrames& frames) : dev_(dev), ctx_(ctx), frames_(frames) {
    const auto& vk = dev_.vk();
    const VkDevice d = dev_.handle();
    if (!frames_.copies() && (!dev_.hostImport() || !vk.vkGetMemoryHostPointerPropertiesEXT))
        throw std::runtime_error(dev_.name() + " can't import host memory");
    const size_t bpp = ctx_.frameFormat() == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4;
    if (frames_.frameBytes() != size_t(frames_.extent().width) * frames_.extent().height * bpp)
        throw std::runtime_error("shared frame size doesn't match the frame format");

    try {
        if (frames_.copies()) {
            VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bci.size = frames_.totalBytes();
            bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            check(vk.vkCreateBuffer(d, &bci, nullptr, &buffer_), "frame buffer");
            VkMemoryRequirements mr;
            vk.vkGetBufferMemoryRequirements(d, buffer_, &mr);
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.allocationSize = mr.size;
            mai.memoryTypeIndex = dev_.memoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            check(vk.vkAllocateMemory(d, &mai, nullptr, &memory_), "frame memory");
            check(vk.vkBindBufferMemory(d, buffer_, memory_, 0), "bind frame memory");
            check(vk.vkMapMemory(d, memory_, 0, VK_WHOLE_SIZE, 0, &map_), "map frame memory");
        } else {
        VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
        ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &ext};
        bci.size = frames_.totalBytes();
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        check(vk.vkCreateBuffer(d, &bci, nullptr, &buffer_), "host buffer");

        VkMemoryHostPointerPropertiesEXT hp{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
        check(vk.vkGetMemoryHostPointerPropertiesEXT(d, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                                     frames_.base(), &hp),
              "host pointer properties");
        VkMemoryRequirements mr;
        vk.vkGetBufferMemoryRequirements(d, buffer_, &mr);
        const uint32_t bits = hp.memoryTypeBits & mr.memoryTypeBits;
        if (!bits) throw std::runtime_error(dev_.name() + ": no memory type for the shared frames");
        VkImportMemoryHostPointerInfoEXT imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
        imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
        imp.pHostPointer = frames_.base();
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp};
        mai.allocationSize = frames_.totalBytes();
        uint32_t type = UINT32_MAX;
        try {
            type = dev_.memoryType(bits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        } catch (...) {
            type = dev_.memoryType(bits, 0);
        }
        mai.memoryTypeIndex = type;
        check(vk.vkAllocateMemory(d, &mai, nullptr, &memory_), "import host memory");
        check(vk.vkBindBufferMemory(d, buffer_, memory_, 0), "bind host memory");
        }

        VkSemaphoreTypeCreateInfo tl{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        tl.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &tl};
        check(vk.vkCreateSemaphore(d, &sci, nullptr, &done_), "bridge timeline");

        VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpi.queueFamilyIndex = dev_.queueFamily();
        check(vk.vkCreateCommandPool(d, &cpi, nullptr, &pool_), "bridge command pool");
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = uint32_t(kRing);
        check(vk.vkAllocateCommandBuffers(d, &ai, cmd_.data()), "bridge command buffers");
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        for (auto& f : fence_) check(vk.vkCreateFence(d, &fci, nullptr, &f), "bridge fence");
    } catch (...) {
        cleanup();
        throw;
    }
}

HostBridge::~HostBridge() { cleanup(); }

void HostBridge::cleanup() {
    const auto& vk = dev_.vk();
    const VkDevice d = dev_.handle();
    vk.vkQueueWaitIdle(dev_.queue());
    for (auto& f : fence_)
        if (f) { vk.vkDestroyFence(d, f, nullptr); f = VK_NULL_HANDLE; }
    if (pool_) { vk.vkDestroyCommandPool(d, pool_, nullptr); pool_ = VK_NULL_HANDLE; }
    if (done_) { vk.vkDestroySemaphore(d, done_, nullptr); done_ = VK_NULL_HANDLE; }
    if (buffer_) { vk.vkDestroyBuffer(d, buffer_, nullptr); buffer_ = VK_NULL_HANDLE; }
    if (map_) { vk.vkUnmapMemory(d, memory_); map_ = nullptr; }
    if (memory_) { vk.vkFreeMemory(d, memory_, nullptr); memory_ = VK_NULL_HANDLE; }
}

VkCommandBuffer HostBridge::next() {
    const auto& vk = dev_.vk();
    const size_t i = cursor_++ % kRing;
    if (used_[i]) {
        check(vk.vkWaitForFences(dev_.handle(), 1, &fence_[i], VK_TRUE, 5'000'000'000ull), "bridge fence wait");
        vk.vkResetFences(dev_.handle(), 1, &fence_[i]);
    }
    used_[i] = true;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkBeginCommandBuffer(cmd_[i], &bi);
    return cmd_[i];
}

void HostBridge::submit(VkCommandBuffer cb, VkSemaphore waitSem, uint64_t waitVal, VkSemaphore sigSem, uint64_t sigVal,
                        VkSemaphore waitSem2, uint64_t waitVal2) {
    const auto& vk = dev_.vk();
    check(vk.vkEndCommandBuffer(cb), "bridge record");
    const size_t i = size_t(std::find(cmd_.begin(), cmd_.end(), cb) - cmd_.begin());
    VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cbi.commandBuffer = cb;
    VkSemaphoreSubmitInfo waits[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    uint32_t nWaits = 0;
    for (auto [sem, val] : {std::pair{waitSem, waitVal}, std::pair{waitSem2, waitVal2}})
        if (sem) {
            waits[nWaits].semaphore = sem;
            waits[nWaits].value = val;
            waits[nWaits].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            ++nWaits;
        }
    VkSemaphoreSubmitInfo sig{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    sig.semaphore = sigSem;
    sig.value = sigVal;
    sig.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.waitSemaphoreInfoCount = nWaits;
    si.pWaitSemaphoreInfos = waits;
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cbi;
    si.signalSemaphoreInfoCount = 1;
    si.pSignalSemaphoreInfos = &sig;
    std::lock_guard g(dev_.submitLock());
    check(vk.vkQueueSubmit2(dev_.queue(), 1, &si, fence_[i]), "bridge submit");
}

namespace {
VkMemoryBarrier2 memoryBarrier(VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                               VkAccessFlags2 dstAccess) {
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = srcStage;
    b.srcAccessMask = srcAccess;
    b.dstStageMask = dstStage;
    b.dstAccessMask = dstAccess;
    return b;
}
}

void HostBridge::upload(uint64_t k, VkSemaphore extraSem, uint64_t extraValue) {
    const auto& vk = dev_.vk();
    VkCommandBuffer cb = next();
    const VkExtent2D e = frames_.extent();
    VkMemoryBarrier2 pre = memoryBarrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
                                         VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_HOST_WRITE_BIT,
                                         VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                         VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &pre;
    vk.vkCmdPipelineBarrier2(cb, &dep);
    VkBufferImageCopy region{};
    region.bufferOffset = frames_.inputOffset(int(k % 2));
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {e.width, e.height, 1};
    vk.vkCmdCopyBufferToImage(cb, buffer_, ctx_.input(int(k % 2)).image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
    VkMemoryBarrier2 post = memoryBarrier(VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    dep.pMemoryBarriers = &post;
    vk.vkCmdPipelineBarrier2(cb, &dep);
    const uint32_t G = ctx_.options().generated;
    submit(cb, k > 0 ? ctx_.timelineSemaphore() : VK_NULL_HANDLE, k > 0 ? ctx_.generated(k - 1, G - 1) : 0,
           ctx_.timelineSemaphore(), ctx_.inputReady(k), extraSem, extraValue);
}

void HostBridge::download(uint64_t k, uint32_t i) {
    const auto& vk = dev_.vk();
    VkCommandBuffer cb = next();
    const VkExtent2D e = frames_.extent();
    VkMemoryBarrier2 pre = memoryBarrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &pre;
    vk.vkCmdPipelineBarrier2(cb, &dep);
    VkBufferImageCopy region{};
    region.bufferOffset = frames_.outputOffset(i);
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {e.width, e.height, 1};
    vk.vkCmdCopyImageToBuffer(cb, ctx_.output(i).image, VK_IMAGE_LAYOUT_GENERAL, buffer_, 1, &region);
    VkMemoryBarrier2 post = memoryBarrier(VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                          VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    dep.pMemoryBarriers = &post;
    vk.vkCmdPipelineBarrier2(cb, &dep);
    submit(cb, ctx_.timelineSemaphore(), ctx_.generated(k, i), done_, doneValue(k, i));
}

bool HostBridge::waitDownloaded(uint64_t k, uint32_t i, uint64_t timeoutNs) {
    const uint64_t v = doneValue(k, i);
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &done_;
    wi.pValues = &v;
    return dev_.vk().vkWaitSemaphores(dev_.handle(), &wi, timeoutNs) == VK_SUCCESS;
}

bool HostBridge::waitUploaded(uint64_t k, uint64_t timeoutNs) {
    const uint64_t v = ctx_.inputReady(k);
    VkSemaphore s = ctx_.timelineSemaphore();
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &s;
    wi.pValues = &v;
    return dev_.vk().vkWaitSemaphores(dev_.handle(), &wi, timeoutNs) == VK_SUCCESS;
}

void HostBridge::signalConsumed(uint64_t k) {
    if (k == 0) return;
    VkSemaphoreSignalInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    si.semaphore = ctx_.consumedSemaphore();
    si.value = k;
    check(dev_.vk().vkSignalSemaphore(dev_.handle(), &si), "signal consumed");
}

}
