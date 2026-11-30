// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "framegen/engine.hpp"
#include "framegen/window.hpp"

#include <deque>
#include <array>
#include <functional>

namespace liquidframes::fg {

class Presenter {
public:
    Presenter(Device& dev, const NativeWindow& window, VkFormat format, VkColorSpaceKHR colorSpace,
              VkPresentModeKHR presentMode, VkExtent2D extent);
    ~Presenter();
    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;

    bool show(const Image& img, VkSemaphore waitSem, uint64_t waitValue, VkSemaphore signalSem, uint64_t signalValue,
              double spacing = 0, double tag = -1);
    void signal(VkSemaphore waitSem, uint64_t waitValue, VkSemaphore signalSem, uint64_t signalValue);

    bool timing() const { return timing_; }
    bool relativeTargets() const { return relative_; }
    int waiting() const { return timing_ ? int(queries_ - reports_) : -1; }
    double refreshHint() const { return refreshHint_; }
    void refreshFallback(double period) { if (refreshHint_ <= 0) refreshHint_ = period; }
    void drainTiming(const std::function<void(double, double)>& onShown);

    VkSemaphore shownTimeline() const { return shown_; }

private:
    void cleanup();
    void createSwapchain();
    void destroySwapchain();

    Device& dev_;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat format_;
    VkColorSpaceKHR colorSpace_;
    VkPresentModeKHR presentMode_;
    VkExtent2D extent_;
    std::vector<VkImage> images_;
    VkSemaphore shown_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    struct Slot {
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE, copied = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool used = false;
    };
    std::array<Slot, 8> slots_{};
    size_t cursor_ = 0;
    bool timing_ = false, relative_ = false;
    VkPresentStageFlagsEXT stage_ = 0;
    uint64_t queries_ = 0, reports_ = 0;
    std::deque<double> tags_;
    double refreshHint_ = 0;
};

}
