// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace liquidframes {

inline constexpr const char* kGpuSelectionVars[] = {
    "DRI_PRIME", "MESA_VK_DEVICE_SELECT", "MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE", "__VK_LAYER_NV_optimus",
    "__NV_PRIME_RENDER_OFFLOAD", "__NV_PRIME_RENDER_OFFLOAD_PROVIDER", "VK_LOADER_DEVICE_SELECT",
    "VK_LOADER_DRIVERS_SELECT", "VK_LOADER_DRIVERS_DISABLE", "VK_LOADER_LAYERS_ENABLE", "VK_LOADER_LAYERS_DISABLE",
    "VK_INSTANCE_LAYERS"};

struct UnfilteredGpuEnv {
    UnfilteredGpuEnv() {
        for (const char* name : kGpuSelectionVars) {
            const char* v = std::getenv(name);
            saved.emplace_back(name, v ? std::optional<std::string>(v) : std::nullopt);
            unsetenv(name);
        }
        setenv("VK_LOADER_LAYERS_DISABLE", "~implicit~", 1);
    }
    ~UnfilteredGpuEnv() {
        for (const auto& [name, v] : saved) {
            if (v) setenv(name, v->c_str(), 1);
            else unsetenv(name);
        }
    }
    UnfilteredGpuEnv(const UnfilteredGpuEnv&) = delete;
    UnfilteredGpuEnv& operator=(const UnfilteredGpuEnv&) = delete;

    std::vector<std::pair<const char*, std::optional<std::string>>> saved;
};

}
