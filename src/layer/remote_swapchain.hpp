// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "framegen/host_bridge.hpp"
#include "framegen/presenter.hpp"
#include "layer/fg_swapchain.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace liquidframes::layer {

class RemoteSwapchain {
public:
    RemoteSwapchain(GameDevice& gd, fg::Device& engine, const fg::NativeWindow& window,
                    const VkSwapchainCreateInfoKHR& info, uint32_t generated, float flowScale,
                    VkPresentModeKHR presentMode, const PacerConfig& pacing = {});
    ~RemoteSwapchain();
    RemoteSwapchain(const RemoteSwapchain&) = delete;
    RemoteSwapchain& operator=(const RemoteSwapchain&) = delete;

    VkSwapchainKHR handle() const { return reinterpret_cast<VkSwapchainKHR>(const_cast<RemoteSwapchain*>(this)); }
    VkExtent2D extent() const { return extent_; }

    VkResult getImages(uint32_t* count, VkImage* images);
    VkResult acquire(uint64_t timeoutNs, VkSemaphore semaphore, VkFence fence, uint32_t* index, VkQueue queue);
    VkResult present(VkQueue queue, uint32_t queueFamily, uint32_t imageIndex, const VkSemaphore* waits,
                     uint32_t waitCount, const void* pNext);
    VkResult waitForPresent(uint64_t presentId, uint64_t timeoutNs);
    void release(uint32_t count, const uint32_t* indices);
    void retire();

    bool failed() const { return failed_; }
    const std::string& failure() const { return failure_; }
    uint64_t generatedShown() const { return generatedShown_; }
    FgSwapchainStats pacingStats();

private:
    struct Job {
        uint64_t k;
        Pacer::Plan plan;
        double gameTime = -1;
    };
    void cleanup();
    void ensurePool(uint32_t family);
    void workerLoop();

    GameDevice& gd_;
    fg::Device& engine_;
    VkExtent2D extent_;
    VkFormat format_;
    uint32_t generated_;

    std::vector<VkImage> images_;
    std::vector<VkDeviceMemory> memory_;
    std::vector<bool> acquired_;
    std::vector<uint64_t> lastUse_;
    VkSemaphore copied_ = VK_NULL_HANDLE;

    std::unique_ptr<fg::Context> ctx_;
    std::unique_ptr<fg::HostFrames> frames_;
    std::unique_ptr<fg::HostBridge> bridge_;
    std::unique_ptr<fg::Presenter> presenter_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory bufferMemory_ = VK_NULL_HANDLE;

    VkCommandPool pool_ = VK_NULL_HANDLE;
    uint32_t poolFamily_ = UINT32_MAX;
    std::vector<VkCommandBuffer> cmd_;

    std::mutex stateLock_;
    uint64_t frame_ = 0;
    std::map<uint64_t, uint64_t> presentIds_;

    std::thread worker_;
    std::mutex jobLock_;
    std::condition_variable jobCv_;
    std::deque<Job> jobs_;
    bool stop_ = false;
    std::atomic<bool> failed_{false};
    std::string failure_;
    std::atomic<uint64_t> generatedShown_{0};

    PacerConfig pacing_;
    bool vsync_ = true;
    std::mutex pacerLock_;
    Pacer pacer_;
    std::atomic<int> waiting_{-1};
    std::deque<double> latencies_;
    double latencySum_ = 0;
};

}
