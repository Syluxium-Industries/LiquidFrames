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
    {ScalingMode::Fsr31Xess, "fsr31_xess", "AMD FSR 3.1 (in place of the game's XeSS)"},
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
    p.bestQuality = toml::find_or<bool>(t, "best_quality", p.bestQuality);
    p.hdr = toml::find_or<bool>(t, "hdr", p.hdr);
    if (auto m = presentModeFromString(toml::find_or<std::string>(t, "present_mode", "")))
        p.presentMode = *m;
    p.adaptive = toml::find_or<bool>(t, "adaptive", p.adaptive);
    p.limitGame = toml::find_or<bool>(t, "limit_game", p.limitGame);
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
    p.gameFolder = toml::find_or<std::string>(t, "game_folder", p.gameFolder);
    p.allowTearing = toml::find_or<bool>(t, "allow_tearing", p.allowTearing);
    p.lowLatency = toml::find_or<bool>(t, "low_latency", p.lowLatency);
    p.tearingTargetFps = std::clamp(int(toml::find_or<int64_t>(t, "tearing_target_fps", p.tearingTargetFps)), 30, 1000);
    p.fpsLimit = std::clamp(int(toml::find_or<int64_t>(t, "fps_limit", p.fpsLimit)), 0, 1000);
    if (p.allowTearing) {
        if (p.fpsLimit == 0) p.fpsLimit = p.tearingTargetFps;
        p.allowTearing = false;
    }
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
    t["best_quality"] = p.bestQuality;
    t["hdr"] = p.hdr;
    t["present_mode"] = std::string(toString(p.presentMode));
    t["adaptive"] = p.adaptive;
    t["limit_game"] = p.limitGame;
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
    if (withIdentity && !p.gameFolder.empty()) t["game_folder"] = p.gameFolder;
    t["allow_tearing"] = p.allowTearing;
    t["low_latency"] = p.lowLatency;
    t["tearing_target_fps"] = p.tearingTargetFps;
    t["fps_limit"] = p.fpsLimit;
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

const std::vector<OverlayItem>& overlayItems() {
    static const std::vector<OverlayItem> items = {
        {"fps", "Frame rate shown", "Frames per second on screen, generated frames included"},
        {"game_fps", "Game frame rate", "Frames per second the game itself renders"},
        {"multiplier", "Multiplier", "Shown frames per game frame"},
        {"frame_time", "Frame time", "Milliseconds between shown frames"},
        {"latency", "Latency", "From the game handing over a frame to it being shown"},
        {"jitter", "Frame pacing", "How unevenly frames reach the screen, in milliseconds"},
        {"even", "On time", "Share of frames that reach the screen within 2 ms of the usual spacing"},
        {"gpu_load", "GPU load", "How busy each card in use is: the game's and the frame generation card"},
        {"gpu_temp", "GPU temperature", "Temperature of each card in use"},
        {"gpu_vram", "GPU memory", "Video memory in use on each card in use"},
        {"cpu_load", "CPU load", "Processor load over all cores"},
        {"ram", "Memory", "System memory in use"},
        {"resolution", "Resolution", "Size of the game's picture"},
        {"profile", "Profile", "The LiquidFrames profile in use"},
        {"clock", "Clock", "Time of day"},
        {"text", "Your own text", "A line of text you choose"},
    };
    return items;
}

bool OverlayConfig::shows(std::string_view id) const {
    return std::any_of(items.begin(), items.end(), [&](const OverlayEntry& e) { return e.id == id; });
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
        cfg.updateCheck = toml::find_or<bool>(root, "update_check", true);
        cfg.updateAuto = toml::find_or<std::string>(root, "update_mode", "manual") == "auto";
        {
            const std::string t = toml::find_or<std::string>(root, "theme", cfg.theme);
            if (t == "liquidframes" || t == "light" || t == "black" || t == "system") cfg.theme = t;
            const std::string a = toml::find_or<std::string>(root, "accent", cfg.accent);
            for (const char* ok : {"auto", "cyan", "blue", "green", "orange", "pink", "red", "grey"})
                if (a == ok) cfg.accent = a;
        }
        if (root.contains("overlay") && root.at("overlay").is_table()) {
            const auto& o = root.at("overlay");
            OverlayConfig& v = cfg.overlay;
            v.enabled = toml::find_or<bool>(o, "enabled", v.enabled);
            v.hotkey = toml::find_or<std::string>(o, "hotkey", v.hotkey);
            v.onlyWhenFocused = toml::find_or<bool>(o, "only_when_focused", v.onlyWhenFocused);
            v.x = std::clamp(numberOr(o, "x", v.x), 0.0, 1.0);
            v.y = std::clamp(numberOr(o, "y", v.y), 0.0, 1.0);
            v.textSize = std::clamp(toml::find_or<int>(o, "text_size", v.textSize), 8, 96);
            v.font = toml::find_or<std::string>(o, "font", v.font);
            v.boldNumbers = toml::find_or<bool>(o, "bold_numbers", v.boldNumbers);
            v.shadow = toml::find_or<bool>(o, "shadow", v.shadow);
            v.columns = std::clamp(toml::find_or<int>(o, "columns", v.columns), 1, 16);
            v.labels = toml::find_or<std::string>(o, "labels", v.labels);
            if (v.labels != "above" && v.labels != "hidden") v.labels = "left";
            v.padding = std::clamp(toml::find_or<int>(o, "padding", v.padding), 0, 80);
            v.spacing = std::clamp(toml::find_or<int>(o, "spacing", v.spacing), 0, 60);
            v.radius = std::clamp(toml::find_or<int>(o, "radius", v.radius), 0, 80);
            v.borderWidth = std::clamp(toml::find_or<int>(o, "border_width", v.borderWidth), 0, 12);
            v.opacity = std::clamp(numberOr(o, "opacity", v.opacity), 0.0, 1.0);
            v.textColor = toml::find_or<std::string>(o, "text_color", v.textColor);
            v.labelColor = toml::find_or<std::string>(o, "label_color", v.labelColor);
            v.backgroundColor = toml::find_or<std::string>(o, "background_color", v.backgroundColor);
            v.borderColor = toml::find_or<std::string>(o, "border_color", v.borderColor);
            v.customText = toml::find_or<std::string>(o, "custom_text", v.customText);
            v.cards = toml::find_or<std::vector<std::string>>(o, "cards", v.cards);
            if (o.contains("items") && o.at("items").is_array()) {
                v.items.clear();
                for (const auto& item : o.at("items").as_array()) {
                    if (!item.is_table()) continue;
                    OverlayEntry e;
                    e.id = toml::find_or<std::string>(item, "id", "");
                    e.color = toml::find_or<std::string>(item, "color", "");
                    e.label = toml::find_or<std::string>(item, "label", "");
                    for (const auto& known : overlayItems())
                        if (e.id == known.id && !v.shows(e.id)) v.items.push_back(e);
                }
            }
        }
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
    root["update_check"] = cfg.updateCheck;
    root["update_mode"] = std::string(cfg.updateAuto ? "auto" : "manual");
    root["theme"] = cfg.theme;
    root["accent"] = cfg.accent;
    {
        toml::ordered_value o(toml::ordered_table{});
        const OverlayConfig& v = cfg.overlay;
        o["enabled"] = v.enabled;
        o["hotkey"] = v.hotkey;
        o["only_when_focused"] = v.onlyWhenFocused;
        o["x"] = v.x;
        o["y"] = v.y;
        o["text_size"] = v.textSize;
        o["font"] = v.font;
        o["bold_numbers"] = v.boldNumbers;
        o["shadow"] = v.shadow;
        o["columns"] = v.columns;
        o["labels"] = v.labels;
        o["padding"] = v.padding;
        o["spacing"] = v.spacing;
        o["radius"] = v.radius;
        o["border_width"] = v.borderWidth;
        o["opacity"] = v.opacity;
        o["text_color"] = v.textColor;
        o["label_color"] = v.labelColor;
        o["background_color"] = v.backgroundColor;
        o["border_color"] = v.borderColor;
        o["custom_text"] = v.customText;
        o["cards"] = v.cards;
        toml::ordered_value items(toml::ordered_array{});
        for (const auto& e : v.items) {
            toml::ordered_value t(toml::ordered_table{});
            t["id"] = e.id;
            if (!e.color.empty()) t["color"] = e.color;
            if (!e.label.empty()) t["label"] = e.label;
            items.push_back(t);
        }
        o["items"] = items;
        root["overlay"] = o;
    }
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
