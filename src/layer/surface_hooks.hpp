// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "framegen/window.hpp"

#include <vulkan/vulkan.h>

#include <optional>

namespace liquidframes::layer {

using NextInstanceProc = PFN_vkVoidFunction (*)(VkInstance, const char*);
void setNextInstanceProc(NextInstanceProc fn);

PFN_vkVoidFunction surfaceHook(const char* name);

std::optional<fg::NativeWindow> windowForSurface(VkSurfaceKHR surface);

double windowRefreshPeriod(const fg::NativeWindow& window);

}
