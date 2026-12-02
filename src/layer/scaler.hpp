// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "common/config.hpp"
#include "layer/fg_swapchain.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace liquidframes::layer {

VkExtent2D renderExtent(VkExtent2D real, ScalingMode mode, double renderScale);

class Scaler {
public:
    Scaler(GameDevice& gd, VkSwapchainKHR real, const VkSwapchainCreateInfoKHR& game, VkExtent2D realExtent,
           ScalingMode mode, double sharpness);
    ~Scaler();
    Scaler(const Scaler&) = delete;
    Scaler& operator=(const Scaler&) = delete;

    const std::vector<VkImage>& gameImages() const { return gameImages_; }

    VkSemaphore scale(VkQueue queue, uint32_t family, uint32_t index, const VkSemaphore* waits, uint32_t waitCount);

    VkExtent2D gameExtent() const { return gameExtent_; }
    VkExtent2D realExtent() const { return realExtent_; }
    ScalingMode mode() const { return mode_; }

private:
    void cleanup();
    void dump(VkQueue queue, uint32_t index);
    void createFsr();
    void ensurePool(uint32_t family);
    VkImage makeImage(VkExtent2D e, VkFormat f, VkImageUsageFlags usage, VkImageCreateFlags flags,
                      VkDeviceMemory* mem);
    VkImageView makeView(VkImage img, VkFormat f);

    GameDevice& gd_;
    VkSwapchainKHR real_;
    VkFormat format_;
    VkExtent2D gameExtent_, realExtent_;
    ScalingMode mode_;
    double sharpness_;
    bool bgra_ = false;
    VkFormat rcasFormat_ = VK_FORMAT_UNDEFINED;
    uint64_t frames_ = 0;
    bool swapRB_ = false;

    std::vector<VkImage> realImages_;
    std::vector<VkImage> gameImages_;
    std::vector<VkDeviceMemory> gameMemory_;
    std::vector<VkImageView> gameViews_;
    std::vector<VkSemaphore> done_;
    std::vector<VkCommandBuffer> cmd_;

    uint32_t poolFamily_ = UINT32_MAX;
    VkCommandPool pool_ = VK_NULL_HANDLE;

    VkImage easuImg_ = VK_NULL_HANDLE, rcasImg_ = VK_NULL_HANDLE;
    VkDeviceMemory easuMem_ = VK_NULL_HANDLE, rcasMem_ = VK_NULL_HANDLE;
    VkImageView easuView_ = VK_NULL_HANDLE, rcasView_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline easu_ = VK_NULL_HANDLE, rcas_ = VK_NULL_HANDLE;
    VkDescriptorPool descPool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> easuSets_;
    VkDescriptorSet rcasSet_ = VK_NULL_HANDLE;
    uint32_t easuCon_[16]{};
    uint32_t rcasCon_[8]{};
};

}
