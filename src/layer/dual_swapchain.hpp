// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "framegen/host_bridge.hpp"
#include "layer/fg_swapchain.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace liquidframes::layer {

VkFormat dualFrameFormat(VkFormat swapchain);

class DualGpuSwapchain : public Generator {
public:
    DualGpuSwapchain(GameDevice& gd, fg::Device& engine, VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& info,
                     uint32_t generated, float flowScale, const PacingSetup& pacing = {});
    ~DualGpuSwapchain() override;
    DualGpuSwapchain(const DualGpuSwapchain&) = delete;
    DualGpuSwapchain& operator=(const DualGpuSwapchain&) = delete;

    VkResult present(VkQueue queue, uint32_t queueFamily, const VkPresentInfoKHR* info,
                     PFN_vkQueuePresentKHR next) override;
    const FgSwapchainStats& stats() const override { return stats_; }
    PresentTiming* timing() override { return timing_.get(); }
    bool answersPresentWait() const override { return true; }
    bool presentAccepted(uint64_t id) override;

    void dump(uint64_t k);

private:
    struct Slot {
        VkCommandBuffer copyIn = VK_NULL_HANDLE;
        VkFence inDone = VK_NULL_HANDLE;
        VkSemaphore realReady = VK_NULL_HANDLE;
        std::vector<VkCommandBuffer> copyOut;
        std::vector<VkFence> outDone;
        std::vector<bool> outPending;
        std::vector<VkSemaphore> acquired, outReady;
        bool used = false;
        Pacer::Plan plan;
    };
    struct Extras {
        VkPresentIdKHR id{VK_STRUCTURE_TYPE_PRESENT_ID_KHR};
        uint64_t idValue = 0;
        VkPresentId2KHR id2{VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR};
        uint64_t id2Value = 0;
        VkSwapchainPresentFenceInfoEXT fence{VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT};
        VkFence fenceValue = VK_NULL_HANDLE;
        VkSwapchainPresentModeInfoEXT mode{VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT};
        VkPresentModeKHR modeValue{};
        bool hasId = false, hasId2 = false, hasFence = false, hasMode = false;
        void capture(const void* pNext);
        const void* chain();
    };
    struct Job {
        uint64_t k;
        VkFence inDone;
        std::vector<VkFence> prevOut;
        Pacer::Plan plan;
        bool adaptive = false;
    };

    void cleanup();
    void ensurePool(uint32_t family);
    void waitOutputs(Slot& s);
    VkResult showPending(VkQueue queue, PFN_vkQueuePresentKHR next);
    void workerLoop();
    VkSemaphore semaphore();
    VkFence fence();

    GameDevice& gd_;
    VkSwapchainKHR swapchain_;
    VkExtent2D extent_;
    VkFormat format_;
    uint32_t generated_;
    std::vector<VkImage> swapImages_;

    std::unique_ptr<fg::Context> ctx_;
    std::unique_ptr<fg::HostFrames> frames_;
    std::unique_ptr<fg::HostBridge> bridge_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    bool copy_ = false;
    uint8_t* map_ = nullptr;
    uint64_t second_ = 1000000000ull;

    uint32_t poolFamily_ = UINT32_MAX;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    std::array<Slot, 4> slots_{};
    uint64_t frame_ = 0;
    uint64_t dumpFrame_ = 0;
    FgSwapchainStats stats_;
    PacingSetup pacing_;
    Pacer pacer_;
    std::unique_ptr<PresentTiming> timing_;

    struct Pending {
        bool valid = false;
        uint64_t k = 0;
        uint32_t imageIndex = 0;
        double gameTime = -1;
        double startTime = -1;
        Slot* slot = nullptr;
        Extras extras;
    } pending_;
    double lastReturn_ = -1;
    std::atomic<uint64_t> acceptedId_{0};
    std::atomic<bool> waitLogged_{false};
    bool sync_ = false;
    bool fenceLogged_ = false;
    std::vector<VkFence> lastOut_;

    std::thread worker_;
    std::mutex jobLock_;
    std::condition_variable jobCv_;
    std::deque<Job> jobs_;
    bool stop_ = false;
    std::atomic<bool> failed_{false};
    std::string failure_;
};

}
