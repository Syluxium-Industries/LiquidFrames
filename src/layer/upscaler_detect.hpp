// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>

namespace liquidframes::layer {

enum GameUpscaler : uint32_t {
    kUpscalerNone = 0,
    kUpscalerFsr = 1u << 0,
    kUpscalerXess = 1u << 1,
    kUpscalerDlss = 1u << 2,
};

uint32_t loadedUpscalers(const char* mapsPath = "/proc/self/maps");
uint32_t upscalerOfFile(std::string name);
std::string gameExecutable(const char* mapsPath = "/proc/self/maps");
std::string loadedXessFile(const char* mapsPath = "/proc/self/maps");
uint32_t builtInUpscalers(const std::string& executable);
std::string describeUpscalers(uint32_t mask);

}
