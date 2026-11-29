// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace liquidframes {

enum class PresentMode { Fifo, FifoRelaxed, Mailbox, Immediate };
enum class ScalingMode { Off, FSR1, Integer, NearestNeighbor, Bilinear };

std::string_view toString(PresentMode m);
std::string_view toString(ScalingMode m);
std::string_view displayName(PresentMode m);
std::string_view displayName(ScalingMode m);
std::optional<PresentMode> presentModeFromString(std::string_view s);
std::optional<ScalingMode> scalingModeFromString(std::string_view s);

struct Profile {
    std::string name;
    std::vector<std::string> match;

    bool frameGen = true;
    int multiplier = 2;
    double flowScale = 1.0;
    bool performanceMode = false;
    bool hdr = false;
    PresentMode presentMode = PresentMode::Fifo;
    bool adaptive = false;
    int maxMultiplier = 6;
    double minBaseFps = 0.0;
    bool allowTearing = false;
    bool lowLatency = true;
    int tearingTargetFps = 240;

    std::string frameGenGpu;
    std::string frameGenGpuModel;
    std::string reportGpu;
    bool displayOnFrameGenGpu = false;

    ScalingMode scaling = ScalingMode::Off;
    double renderScale = 1.0;
    double sharpness = 0.5;
    bool fullscreenOnHook = true;

    bool matches(std::string_view processName) const;
};

enum class HookMode { Click, Launch };

struct Config {
    HookMode hookMode = HookMode::Click;
    int hookDelaySeconds = 10;
    Profile defaults{.name = "Default"};
    std::vector<Profile> games;

    const Profile& resolve(std::string_view processName, const char* profileOverride) const;

    Profile* findGame(std::string_view name);
};

struct GpuIdentity {
    std::string uuid;
    uint32_t vendorId = 0, deviceId = 0;
    std::string name;
};

std::string gpuModel(const GpuIdentity& g);

std::string resolveGpu(const std::string& uuid, const std::string& model, const std::vector<GpuIdentity>& present);

std::filesystem::path defaultConfigPath();

Config loadConfig(const std::filesystem::path& file, std::string* error = nullptr);

bool saveConfig(const Config& cfg, const std::filesystem::path& file, std::string* error = nullptr);

}
