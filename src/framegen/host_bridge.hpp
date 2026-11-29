// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "framegen/engine.hpp"

#include <array>
#include <memory>
#include <vector>

namespace liquidframes::fg {

class HostFrames {
public:
    HostFrames(VkExtent2D extent, uint32_t generated, size_t alignment, size_t bytesPerPixel = 4, bool copies = false);
    ~HostFrames();
    HostFrames(const HostFrames&) = delete;
    HostFrames& operator=(const HostFrames&) = delete;

    void* base() const { return base_; }
    size_t totalBytes() const { return total_; }
    size_t frameBytes() const { return frame_; }
    size_t slotStride() const { return stride_; }
    size_t inputOffset(int i) const { return size_t(i) * stride_; }
    size_t outputOffset(uint32_t i) const { return (2 + size_t(i)) * stride_; }
    VkExtent2D extent() const { return extent_; }
    bool copies() const { return copies_; }

private:
    bool copies_ = false;
    void* base_ = nullptr;
    size_t frame_ = 0, stride_ = 0, total_ = 0;
    VkExtent2D extent_{};
};

class HostBridge {
public:
    HostBridge(Device& dev, Context& ctx, const HostFrames& frames);
    ~HostBridge();
    HostBridge(const HostBridge&) = delete;
    HostBridge& operator=(const HostBridge&) = delete;

    void upload(uint64_t k, VkSemaphore extraSem = VK_NULL_HANDLE, uint64_t extraValue = 0);
    void download(uint64_t k, uint32_t i);
    bool waitDownloaded(uint64_t k, uint32_t i, uint64_t timeoutNs);
    bool waitUploaded(uint64_t k, uint64_t timeoutNs);
    void signalConsumed(uint64_t k);
    uint8_t* mapped() const { return static_cast<uint8_t*>(map_); }

private:
    void cleanup();
    uint64_t doneValue(uint64_t k, uint32_t i) const { return k * ctx_.options().generated + i + 1; }
    VkCommandBuffer next();
    void submit(VkCommandBuffer cb, VkSemaphore waitSem, uint64_t waitVal, VkSemaphore sigSem, uint64_t sigVal,
                VkSemaphore waitSem2 = VK_NULL_HANDLE, uint64_t waitVal2 = 0);

    Device& dev_;
    Context& ctx_;
    const HostFrames& frames_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    void* map_ = nullptr;
    VkSemaphore done_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    static constexpr size_t kRing = 32;
    std::array<VkCommandBuffer, kRing> cmd_{};
    std::array<VkFence, kRing> fence_{};
    std::array<bool, kRing> used_{};
    size_t cursor_ = 0;
};

}
