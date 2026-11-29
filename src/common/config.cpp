// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/config.hpp"

#include <cstdio>

#include "common/paths.hpp"

#include <toml.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <system_error>

namespace liquidframes {

namespace {

struct PresentName { PresentMode mode; std::string_view key, display; };
constexpr PresentName kPresent[] = {
    {PresentMode::Fifo, "fifo", "V-Sync (FIFO)"},
    {PresentMode::FifoRelaxed, "fifo_relaxed", "Adaptive V-Sync (FIFO relaxed)"},
    {PresentMode::Mailbox, "mailbox", "Mailbox (low latency, no tearing)"},
    {PresentMode::Immediate, "immediate", "Immediate (tearing allowed)"},
};

struct ScalingName { ScalingMode mode; std::string_view key, display; };
constexpr ScalingName kScaling[] = {
    {ScalingMode::Off, "off", "Off"},
    {ScalingMode::FSR1, "fsr1", "AMD FSR 1"},
    {ScalingMode::Integer, "integer", "Integer"},
    {ScalingMode::NearestNeighbor, "nearest", "Nearest neighbor"},
    {ScalingMode::Bilinear, "bilinear", "Bilinear"},
};

template <typename T, typename M>
std::string_view lookup(const T& table, M m, bool display) {
    for (const auto& e : table)
        if (e.mode == m)
            return display ? e.display : e.key;
    return "?";
}

template <typename T>
auto parse(const T& table, std::string_view s) -> std::optional<decltype(table[0].mode)> {
    for (const auto& e : table)
        if (e.key == s)
            return e.mode;
    return std::nullopt;
}

double clampD(double v, double lo, double hi) { return std::clamp(v, lo, hi); }

double numberOr(const toml::value& t, const char* key, double fallback) {
    if (!t.is_table() || !t.contains(key)) return fallback;
    const auto& v = t.at(key);
    if (v.is_floating()) return v.as_floating();
    if (v.is_integer()) return double(v.as_integer());
    return fallback;
}

Profile readProfile(const toml::value& t, const Profile& base) {
    Profile p = base;
    p.name = toml::find_or<std::string>(t, "name", p.name);
    p.match = toml::find_or<std::vector<std::string>>(t, "match", p.match);
    p.frameGen = toml::find_or<bool>(t, "frame_gen", p.frameGen);
    p.multiplier = std::clamp(toml::find_or<int>(t, "multiplier", p.multiplier), 2, 20);
    p.flowScale = clampD(numberOr(t, "flow_scale", p.flowScale), 0.25, 1.0);
    p.performanceMode = toml::find_or<bool>(t, "performance_mode", p.performanceMode);
    p.hdr = toml::find_or<bool>(t, "hdr", p.hdr);
    if (auto m = presentModeFromString(toml::find_or<std::string>(t, "present_mode", "")))
        p.presentMode = *m;
    p.adaptive = toml::find_or<bool>(t, "adaptive", p.adaptive);
    p.maxMultiplier = std::clamp(toml::find_or<int>(t, "max_multiplier", p.maxMultiplier), 2, 8);
    p.minBaseFps = clampD(numberOr(t, "min_base_fps", p.minBaseFps), 0.0, 240.0);
    p.frameGenGpu = toml::find_or<std::string>(t, "frame_gen_gpu", p.frameGenGpu);
    p.frameGenGpuModel = toml::find_or<std::string>(t, "frame_gen_gpu_model", p.frameGenGpuModel);
    p.reportGpu = toml::find_or<std::string>(t, "report_gpu", p.reportGpu);
    p.displayOnFrameGenGpu = toml::find_or<bool>(t, "display_on_frame_gen_gpu", p.displayOnFrameGenGpu);
    if (auto m = scalingModeFromString(toml::find_or<std::string>(t, "scaling", "")))
        p.scaling = *m;
    p.renderScale = clampD(numberOr(t, "render_scale", p.renderScale), 0.33, 1.0);
    p.sharpness = clampD(numberOr(t, "sharpness", p.sharpness), 0.0, 1.0);
    p.fullscreenOnHook = toml::find_or<bool>(t, "fullscreen_on_hook", p.fullscreenOnHook);
    p.allowTearing = toml::find_or<bool>(t, "allow_tearing", p.allowTearing);
    p.lowLatency = toml::find_or<bool>(t, "low_latency", p.lowLatency);
    p.tearingTargetFps = std::clamp(int(toml::find_or<int64_t>(t, "tearing_target_fps", p.tearingTargetFps)), 30, 1000);
    return p;
}

toml::ordered_value writeProfile(const Profile& p, bool withIdentity) {
    toml::ordered_value t(toml::ordered_table{});
    if (withIdentity) {
        t["name"] = p.name;
        toml::ordered_value arr(toml::ordered_array{});
        for (const auto& m : p.match)
            arr.push_back(m);
        t["match"] = arr;
    }
    t["frame_gen"] = p.frameGen;
    t["multiplier"] = p.multiplier;
    t["flow_scale"] = p.flowScale;
    t["performance_mode"] = p.performanceMode;
    t["hdr"] = p.hdr;
    t["present_mode"] = std::string(toString(p.presentMode));
    t["adaptive"] = p.adaptive;
    t["max_multiplier"] = p.maxMultiplier;
    t["min_base_fps"] = p.minBaseFps;
    t["frame_gen_gpu"] = p.frameGenGpu;
    t["frame_gen_gpu_model"] = p.frameGenGpuModel;
    if (!p.reportGpu.empty()) t["report_gpu"] = p.reportGpu;
    t["display_on_frame_gen_gpu"] = p.displayOnFrameGenGpu;
    t["scaling"] = std::string(toString(p.scaling));
    t["render_scale"] = p.renderScale;
    t["sharpness"] = p.sharpness;
    t["fullscreen_on_hook"] = p.fullscreenOnHook;
    t["allow_tearing"] = p.allowTearing;
    t["low_latency"] = p.lowLatency;
    t["tearing_target_fps"] = p.tearingTargetFps;
    return t;
}

}

std::string_view toString(PresentMode m) { return lookup(kPresent, m, false); }
std::string_view toString(ScalingMode m) { return lookup(kScaling, m, false); }
std::string_view displayName(PresentMode m) { return lookup(kPresent, m, true); }
std::string_view displayName(ScalingMode m) { return lookup(kScaling, m, true); }
std::optional<PresentMode> presentModeFromString(std::string_view s) { return parse(kPresent, s); }
std::optional<ScalingMode> scalingModeFromString(std::string_view s) {
    if (s == "ls1" || s == "nis") return ScalingMode::FSR1;
    return parse(kScaling, s);
}

bool Profile::matches(std::string_view processName) const {
    const auto proc = toLower(std::string(processName));
    return std::any_of(match.begin(), match.end(),
                       [&](const std::string& m) { return !m.empty() && toLower(m) == proc; });
}

const Profile& Config::resolve(std::string_view processName, const char* profileOverride) const {
    if (profileOverride && *profileOverride) {
        for (const auto& g : games)
            if (g.name == profileOverride)
                return g;
    }
    for (const auto& g : games)
        if (g.matches(processName))
            return g;
    return defaults;
}

Profile* Config::findGame(std::string_view name) {
    for (auto& g : games)
        if (g.name == name)
            return &g;
    return nullptr;
}

std::filesystem::path defaultConfigPath() {
    if (const char* p = std::getenv("LIQUIDFRAMES_CONFIG"); p && *p)
        return p;
    return configDir() / "config.toml";
}

Config loadConfig(const std::filesystem::path& file, std::string* error) {
    Config cfg;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec))
        return cfg;
    try {
        const auto root = toml::parse(file);
        cfg.hookMode = toml::find_or<std::string>(root, "hook_mode", "click") == "launch" ? HookMode::Launch
                                                                                          : HookMode::Click;
        cfg.hookDelaySeconds = std::clamp(toml::find_or<int>(root, "hook_delay", 10), 1, 60);
        if (root.contains("defaults"))
            cfg.defaults = readProfile(root.at("defaults"), cfg.defaults);
        cfg.defaults.name = "Default";
        cfg.defaults.match.clear();
        if (root.contains("game") && root.at("game").is_array()) {
            for (const auto& g : root.at("game").as_array()) {
                Profile p = readProfile(g, cfg.defaults);
                p.match = toml::find_or<std::vector<std::string>>(g, "match", {});
                if (!p.name.empty() && p.name != "Default")
                    cfg.games.push_back(std::move(p));
            }
        }
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
    return cfg;
}

bool saveConfig(const Config& cfg, const std::filesystem::path& file, std::string* error) {
    toml::ordered_value root(toml::ordered_table{});
    root["version"] = 1;
    root["hook_mode"] = std::string(cfg.hookMode == HookMode::Launch ? "launch" : "click");
    root["hook_delay"] = cfg.hookDelaySeconds;
    root["defaults"] = writeProfile(cfg.defaults, false);
    toml::ordered_value games(toml::ordered_array{});
    for (const auto& g : cfg.games)
        games.push_back(writeProfile(g, true));
    games.as_array_fmt().fmt = toml::array_format::array_of_tables;
    root["game"] = games;

    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const auto tmp = file.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) {
            if (error) *error = "cannot write " + tmp;
            return false;
        }
        out << "# LiquidFrames configuration. The app rewrites this file; edits are kept\n"
               "# as long as they are valid. Game profiles inherit unset keys from [defaults].\n\n"
            << toml::format(root);
        if (!out) {
            if (error) *error = "write failed for " + tmp;
            return false;
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        if (error) *error = ec.message();
        return false;
    }
    return true;
}


std::string gpuModel(const GpuIdentity& g) {
    char id[16];
    std::snprintf(id, sizeof id, "%04x:%04x", g.vendorId, g.deviceId);
    return std::string(id) + " " + g.name;
}

std::string resolveGpu(const std::string& uuid, const std::string& model, const std::vector<GpuIdentity>& present) {
    if (uuid.empty()) return uuid;
    for (const auto& g : present)
        if (g.uuid == uuid) return uuid;
    if (model.size() < 9) return uuid;
    const std::string ids = model.substr(0, 9), name = model.size() > 10 ? model.substr(10) : std::string();
    const GpuIdentity* byId = nullptr;
    const GpuIdentity* byName = nullptr;
    int nId = 0, nName = 0;
    for (const auto& g : present) {
        if (gpuModel(g).compare(0, 9, ids) != 0) continue;
        byId = &g;
        ++nId;
        if (g.name == name) { byName = &g; ++nName; }
    }
    if (nId == 1) return byId->uuid;
    if (nName == 1) return byName->uuid;
    return uuid;
}
}
