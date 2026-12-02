// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "framegen/engine.hpp"
#include "layer/pacer.hpp"

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <chrono>
#include <deque>
#include <mutex>
#include <functional>
#include <vector>

namespace liquidframes::layer {

void presentStep(const char* step);

#define LIQUIDFRAMES_GAME_DEVICE_FNS(X)   \
    X(vkCreateCommandPool)          \
    X(vkDestroyCommandPool)         \
    X(vkAllocateCommandBuffers)     \
    X(vkFreeCommandBuffers)         \
    X(vkBeginCommandBuffer)         \
    X(vkEndCommandBuffer)           \
    X(vkResetCommandBuffer)         \
    X(vkCmdPipelineBarrier)         \
    X(vkCmdCopyImage)               \
    X(vkCmdBlitImage)               \
    X(vkQueueSubmit)                \
    X(vkQueueWaitIdle)              \
    X(vkDeviceWaitIdle)             \
    X(vkCreateSemaphore)            \
    X(vkDestroySemaphore)           \
    X(vkCreateImage)                \
    X(vkDestroyImage)               \
    X(vkGetImageMemoryRequirements) \
    X(vkAllocateMemory)             \
    X(vkFreeMemory)                 \
    X(vkBindImageMemory)            \
    X(vkAcquireNextImageKHR)        \
    X(vkGetSwapchainImagesKHR)      \
    X(vkCreateFence)                \
    X(vkDestroyFence)               \
    X(vkWaitForFences)              \
    X(vkResetFences)                \
    X(vkCreateImageView)            \
    X(vkDestroyImageView)           \
    X(vkCreateSampler)              \
    X(vkDestroySampler)             \
    X(vkCreateShaderModule)         \
    X(vkDestroyShaderModule)        \
    X(vkCreateDescriptorSetLayout)  \
    X(vkDestroyDescriptorSetLayout) \
    X(vkCreatePipelineLayout)       \
    X(vkDestroyPipelineLayout)      \
    X(vkCreateComputePipelines)     \
    X(vkDestroyPipeline)            \
    X(vkCreateDescriptorPool)       \
    X(vkDestroyDescriptorPool)      \
    X(vkAllocateDescriptorSets)     \
    X(vkUpdateDescriptorSets)       \
    X(vkCmdBindPipeline)            \
    X(vkCmdBindDescriptorSets)      \
    X(vkCmdDispatch)                \
    X(vkCmdPushConstants)           \
    X(vkCmdClearColorImage)         \
    X(vkCreateBuffer)               \
    X(vkDestroyBuffer)              \
    X(vkGetBufferMemoryRequirements)\
    X(vkBindBufferMemory)           \
    X(vkCmdCopyImageToBuffer)       \
    X(vkCmdCopyBufferToImage)       \
    X(vkMapMemory)                  \
    X(vkUnmapMemory)

struct GameDevice {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    PFN_vkSetDeviceLoaderData setLoaderData = nullptr;
    std::array<uint8_t, 16> uuid{};
    bool interop = false;
#define LIQUIDFRAMES_GAME_DECLARE(name) PFN_##name name = nullptr;
    LIQUIDFRAMES_GAME_DEVICE_FNS(LIQUIDFRAMES_GAME_DECLARE)
#undef LIQUIDFRAMES_GAME_DECLARE
    PFN_vkImportSemaphoreFdKHR vkImportSemaphoreFdKHR = nullptr;
    PFN_vkGetMemoryHostPointerPropertiesEXT vkGetMemoryHostPointerPropertiesEXT = nullptr;
    PFN_vkWaitSemaphores vkWaitSemaphores = nullptr;
    PFN_vkGetSemaphoreCounterValue vkGetSemaphoreCounterValue = nullptr;
    bool hostImport = false;
    bool presentTiming = false;
    PFN_vkSetSwapchainPresentTimingQueueSizeEXT vkSetSwapchainPresentTimingQueueSizeEXT = nullptr;
    PFN_vkGetSwapchainTimingPropertiesEXT vkGetSwapchainTimingPropertiesEXT = nullptr;
    PFN_vkGetPastPresentationTimingEXT vkGetPastPresentationTimingEXT = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties getMemoryProperties = nullptr;
    PFN_vkGetPhysicalDeviceFormatProperties getFormatProperties = nullptr;

    uint32_t deviceLocalMemoryType(uint32_t typeBits) const;

    void load(PFN_vkGetDeviceProcAddr gdpa);
};

struct FgSwapchainStats {
    uint64_t frames = 0;
    uint64_t generatedShown = 0;
    double gameMs = 0, refreshMs = 0, step = 0, correction = 1, jitterMs = 0;
    double spreadMs = 0, evenShare = 0;
    int waiting = -1;
    double latencyMs = 0;
    double startLatencyMs = 0;
};

struct PacingSetup {
    PacerConfig pacer;
    bool timing = false;
    VkPresentStageFlagsEXT stage = 0;
    bool relative = false;
    bool vsync = true;
    bool tearing = false;
    bool lowLatency = false;
    VkPresentModeKHR mode = VK_PRESENT_MODE_MAX_ENUM_KHR;
    double refreshFallback = 0;
};

struct GameDevice;

class PresentTiming {
public:
    PresentTiming(GameDevice& gd, VkSwapchainKHR swapchain, const PacingSetup& setup, Pacer& pacer);
    bool enabled() const { return enabled_; }
    int waiting() const;
    void drain();
    VkResult present(VkQueue queue, PFN_vkQueuePresentKHR next, VkPresentInfoKHR p, double spacing,
                     double gameTime = -1, double startTime = -1);
    void waitForDisplay(int extra, double maxMs);
    VkResult gameReports(VkPastPresentationTimingPropertiesEXT* props);
    double latencyMs() const { return latencyN_ ? latencySum_ / latencyN_ * 1e3 : 0; }
    double startLatencyMs() const { return startN_ ? startSum_ / startN_ * 1e3 : 0; }

private:
    GameDevice& gd_;
    VkSwapchainKHR swapchain_;
    Pacer& pacer_;
    bool enabled_ = false;
    VkPresentStageFlagsEXT stage_ = 0;
    uint64_t queries_ = 0, reports_ = 0;
    int presentsThisFrame_ = 0;
    struct Pending {
        double gameTime = -1;
        double startTime = -1;
        VkPresentStageFlagsEXT gameStages = 0;
    };
    std::deque<Pending> pending_;
    struct GameReport {
        VkPastPresentationTimingEXT report;
        std::array<VkPresentStageTimeEXT, 4> stages;
    };
    std::deque<GameReport> gameReports_;
    mutable std::recursive_mutex lock_;
    double latencySum_ = 0;
    int latencyN_ = 0;
    std::deque<double> latencies_;
    double startSum_ = 0;
    int startN_ = 0;
    std::deque<double> starts_;
    std::chrono::steady_clock::time_point lastShown_ = std::chrono::steady_clock::now();
};

class Generator {
public:
    virtual ~Generator() = default;
    virtual VkResult present(VkQueue queue, uint32_t queueFamily, const VkPresentInfoKHR* info,
                             PFN_vkQueuePresentKHR next) = 0;
    virtual const FgSwapchainStats& stats() const = 0;
    virtual PresentTiming* timing() { return nullptr; }
    virtual bool answersPresentWait() const { return false; }
    virtual bool presentAccepted(uint64_t) { return false; }
};

class FgSwapchain : public Generator {
public:
    FgSwapchain(GameDevice& gd, fg::Device& engine, VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& info,
                uint32_t generated, float flowScale, const PacingSetup& pacing = {});
    ~FgSwapchain();
    FgSwapchain(const FgSwapchain&) = delete;
    FgSwapchain& operator=(const FgSwapchain&) = delete;

    VkResult present(VkQueue queue, uint32_t queueFamily, const VkPresentInfoKHR* info,
                     PFN_vkQueuePresentKHR next) override;

    const FgSwapchainStats& stats() const override { return stats_; }
    PresentTiming* timing() override { return timing_.get(); }
    uint32_t generated() const { return generated_; }

private:
    struct Imported {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
    };
    struct Slot {
        VkCommandBuffer copyIn = VK_NULL_HANDLE;
        VkSemaphore realReady = VK_NULL_HANDLE;
        std::vector<VkCommandBuffer> copyOut;
        std::vector<VkSemaphore> acquired;
        std::vector<VkSemaphore> outReady;
        VkFence fence = VK_NULL_HANDLE;
        bool used = false;
    };

    void cleanup();
    void dump(uint64_t k);

    Imported import(const fg::Image& src, int fd);
    VkSemaphore importTimeline(int fd);
    VkSemaphore binarySemaphore();
    void ensurePool(uint32_t family);
    void initLayouts(VkQueue queue);
    void recordCopy(VkCommandBuffer cb, VkImage src, VkImageLayout srcLayoutBefore, VkImageLayout srcLayoutAfter,
                    VkImage dst, VkImageLayout dstLayoutBefore, VkImageLayout dstLayoutAfter, bool toEngine,
                    const std::function<void(VkCommandBuffer)>& extra = {});
    void submit(VkQueue q, VkCommandBuffer cb, std::vector<VkSemaphore> waitSems, std::vector<uint64_t> waitVals,
                std::vector<VkSemaphore> signalSems, std::vector<uint64_t> signalVals, VkFence fence);

    GameDevice& gd_;
    std::unique_ptr<fg::Context> ctx_;
    VkSwapchainKHR swapchain_;
    VkFormat format_;
    VkExtent2D extent_;
    bool blit_ = false;
    uint32_t generated_;
    std::vector<VkImage> swapImages_;

    std::array<Imported, 2> inputs_{};
    std::vector<Imported> outputs_;
    VkSemaphore timeline_ = VK_NULL_HANDLE;
    VkSemaphore consumed_ = VK_NULL_HANDLE;

    uint32_t poolFamily_ = UINT32_MAX;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    std::array<Slot, 8> slots_{};
    bool layoutsReady_ = false;
    uint64_t frame_ = 0;
    uint64_t dumpFrame_ = 0;
    FgSwapchainStats stats_;
    PacingSetup pacing_;
    Pacer pacer_;
    double lastReturn_ = -1;
    std::unique_ptr<PresentTiming> timing_;
};

struct DeviceCreateInjection {
    std::vector<const char*> extensions;
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    VkPhysicalDevicePresentTimingFeaturesEXT presentTimingFeatures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT};
    VkPhysicalDevicePresentId2FeaturesKHR presentId2Features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR};
    VkDeviceCreateInfo info{};
    bool interop = false;
    bool hostImport = false;
    bool presentTiming = false;
};
void injectDeviceRequirements(VkPhysicalDevice pd, const VkDeviceCreateInfo* original, PFN_vkGetInstanceProcAddr gipa,
                              VkInstance instance, DeviceCreateInjection& out, bool withTiming = true);

}
