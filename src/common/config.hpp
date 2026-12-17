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
enum class ScalingMode { Off, FSR1, Integer, NearestNeighbor, Bilinear, Fsr31Xess };

inline bool layerUpscales(ScalingMode m) { return m != ScalingMode::Off && m != ScalingMode::Fsr31Xess; }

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
    bool bestQuality = false;
    bool hdr = false;
    PresentMode presentMode = PresentMode::Fifo;
    bool adaptive = true;
    bool limitGame = false;
    int maxMultiplier = 6;
    double minBaseFps = 0.0;
    bool allowTearing = false;
    bool lowLatency = true;
    int tearingTargetFps = 240;
    int fpsLimit = 0;

    std::string frameGenGpu;
    std::string frameGenGpuModel;
    std::string reportGpu;
    bool displayOnFrameGenGpu = false;

    ScalingMode scaling = ScalingMode::Off;
    double renderScale = 1.0;
    double sharpness = 0.5;
    bool fullscreenOnHook = true;
    std::string gameFolder;

    bool matches(std::string_view processName) const;
};

struct OverlayItem {
    const char* id;
    const char* name;
    const char* description;
};
const std::vector<OverlayItem>& overlayItems();

struct OverlayEntry {
    std::string id;
    std::string color;
    std::string label;

    bool operator==(const OverlayEntry&) const = default;
};

struct OverlayConfig {
    bool enabled = false;
    std::string hotkey = "Shift+F10";
    bool onlyWhenFocused = true;

    double x = 0.015;
    double y = 0.02;
    int textSize = 16;
    std::string font;
    bool boldNumbers = true;
    bool shadow = true;

    int columns = 1;
    std::string labels = "left";
    int padding = 10;
    int spacing = 4;
    int radius = 9;
    int borderWidth = 0;

    double opacity = 0.75;
    std::string textColor = "#e6f0ff";
    std::string labelColor = "#22d3ee";
    std::string backgroundColor = "#0a1222";
    std::string borderColor = "#22d3ee";

    std::vector<OverlayEntry> items = {{"fps", "", ""}, {"game_fps", "", ""}, {"latency", "", ""}, {"gpu_load", "", ""}};
    std::string customText;
    std::vector<std::string> cards;

    bool shows(std::string_view id) const;
    bool operator==(const OverlayConfig&) const = default;
};

enum class HookMode { Click, Launch };

struct Config {
    HookMode hookMode = HookMode::Click;
    int hookDelaySeconds = 10;
    bool updateCheck = true;
    bool updateAuto = false;
    std::string theme = "liquidframes";
    std::string accent = "auto";
    Profile defaults{.name = "Default"};
    std::vector<Profile> games;
    OverlayConfig overlay;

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
