// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "layer/fg_swapchain.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>

namespace liquidframes::layer {

struct GameDataBlock {
    uint64_t magic;
    uint32_t version;
    uint32_t seq;
    uint64_t frameId;
    uint64_t counter;
    uint64_t depthImage, motionImage, hudlessImage;
    uint32_t depthFormat, motionFormat, hudlessFormat;
    uint32_t depthLayout, motionLayout, hudlessLayout;
    uint32_t renderWidth, renderHeight, outputWidth, outputHeight;
    float jitterX, jitterY, motionScaleX, motionScaleY;
    float frameTimeMs, cameraNear, cameraFar, cameraFov;
    uint32_t flags;
    uint32_t source;
};

enum GameDataSource : uint32_t { kSourceUnknown = 0, kSourceFsr = 1, kSourceXess = 2, kSourceDlss = 3 };

class GameData {
public:
    explicit GameData(VkDevice device) : device_(device) {}
    bool snapshot(GameDataBlock& out);

private:
    VkDevice device_;
    uint64_t address_ = 0;
    uint64_t polls_ = 0;
};


}
