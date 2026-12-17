// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "plugin_api.hpp"

#include "common/config.hpp"
#include "common/hook_ipc.hpp"
#include "common/layer_install.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace liquidframes::cli {

namespace {

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += char(c);
                }
        }
    }
    return out + "\"";
}

std::string num(double v) {
    if (!std::isfinite(v)) return "0";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.3f", v);
    std::string s = buf;
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s;
}

const char* boolean(bool v) { return v ? "true" : "false"; }

long steamAppId(int pid) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/environ", std::ios::binary);
    if (!in) return 0;
    const std::string env((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    unsigned long long found[3] = {0, 0, 0};
    const char* keys[3] = {"SteamAppId=", "SteamGameId=", "STEAM_COMPAT_APP_ID="};
    size_t start = 0;
    while (start < env.size()) {
        size_t end = env.find('\0', start);
        if (end == std::string::npos) end = env.size();
        const std::string item = env.substr(start, end - start);
        for (int k = 0; k < 3; ++k)
            if (item.rfind(keys[k], 0) == 0) found[k] = std::strtoull(item.c_str() + std::char_traits<char>::length(keys[k]), nullptr, 10);
        start = end + 1;
    }
    for (unsigned long long v : found) {
        if (v > 0xffffffffULL) v >>= 32;
        if (v > 0) return long(v);
    }
    return 0;
}

std::string profileJson(const Config& cfg, const std::string& process) {
    const Profile& p = cfg.resolve(process, nullptr);
    const bool own = &p != &cfg.defaults;
    std::string o = "{";
    o += "\"process\":" + quote(process);
    o += ",\"profile\":" + quote(own ? p.name : std::string("Default"));
    o += std::string(",\"own\":") + boolean(own);
    o += std::string(",\"frame_gen\":") + boolean(p.frameGen);
    o += ",\"multiplier\":" + std::to_string(p.multiplier);
    o += std::string(",\"adaptive\":") + boolean(p.adaptive);
    o += ",\"fps_limit\":" + std::to_string(p.fpsLimit);
    o += ",\"flow_scale\":" + num(p.flowScale);
    o += std::string(",\"performance_mode\":") + boolean(p.performanceMode);
    o += std::string(",\"best_quality\":") + boolean(p.bestQuality);
    o += std::string(",\"low_latency\":") + boolean(p.lowLatency);
    o += std::string(",\"limit_game\":") + boolean(p.limitGame);
    o += "}";
    return o;
}

bool parseBool(const std::string& v, bool& out) {
    if (v == "1" || v == "true" || v == "on") { out = true; return true; }
    if (v == "0" || v == "false" || v == "off") { out = false; return true; }
    return false;
}

bool parseInt(const std::string& v, int lo, int hi, int& out) {
    char* end = nullptr;
    const long n = std::strtol(v.c_str(), &end, 10);
    if (v.empty() || *end) return false;
    out = int(std::clamp(n, long(lo), long(hi)));
    return true;
}

bool parseDouble(const std::string& v, double lo, double hi, double& out) {
    char* end = nullptr;
    const double d = std::strtod(v.c_str(), &end);
    if (v.empty() || *end || !std::isfinite(d)) return false;
    out = std::clamp(d, lo, hi);
    return true;
}

bool apply(Profile& p, const std::string& key, const std::string& value) {
    if (key == "frame_gen") return parseBool(value, p.frameGen);
    if (key == "multiplier") return parseInt(value, 2, 8, p.multiplier);
    if (key == "adaptive") return parseBool(value, p.adaptive);
    if (key == "fps_limit") {
        if (!parseInt(value, 0, 1000, p.fpsLimit)) return false;
        if (p.fpsLimit > 0 && p.fpsLimit < 30) p.fpsLimit = 30;
        return true;
    }
    if (key == "flow_scale") return parseDouble(value, 0.25, 1.0, p.flowScale);
    if (key == "performance_mode") return parseBool(value, p.performanceMode);
    if (key == "best_quality") return parseBool(value, p.bestQuality);
    if (key == "low_latency") return parseBool(value, p.lowLatency);
    if (key == "limit_game") return parseBool(value, p.limitGame);
    return false;
}

std::string stem(const std::string& process) {
    std::string s = process;
    if (s.size() > 4) {
        std::string tail = s.substr(s.size() - 4);
        std::transform(tail.begin(), tail.end(), tail.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (tail == ".exe") s.resize(s.size() - 4);
    }
    return s.empty() ? process : s;
}

Profile* gameFor(Config& cfg, const std::string& process) {
    for (auto& g : cfg.games)
        if (g.matches(process)) return &g;
    return nullptr;
}

int fail(const std::string& message) {
    std::printf("{\"ok\":false,\"error\":%s}\n", quote(message).c_str());
    return 1;
}

}

int cmdStatus(int argc, char** argv) {
    const bool json = argc > 0 && std::string(argv[0]) == "--json";
    if (!json) {
        std::fputs("usage: liquidframes-cli status --json\n", stderr);
        return 1;
    }
    const auto st = layerStatus();
    const Config cfg = loadConfig(defaultConfigPath());
    std::string o = "{\"ok\":true,\"version\":" + quote(LIQUIDFRAMES_VERSION);
    o += ",\"layer\":{\"installed\":" + std::string(boolean(st.installed));
    o += ",\"click_to_hook\":" + std::string(boolean(st.installed && st.installedClickToHook));
    o += ",\"current\":" + std::string(boolean(st.installed && st.pointsToThisBuild));
    o += ",\"library_found\":" + std::string(boolean(!st.libraryPath.empty())) + "}";
    o += ",\"hook_mode\":" + quote(cfg.hookMode == HookMode::Launch ? "launch" : "click");
    o += ",\"programs\":[";
    bool first = true;
    for (const auto& l : ipc::listLayers()) {
        if (!first) o += ",";
        first = false;
        o += "{\"pid\":" + std::to_string(l.pid);
        o += ",\"process\":" + quote(l.process);
        o += ",\"app_id\":" + std::to_string(steamAppId(l.pid));
        o += std::string(",\"active\":") + boolean(l.active);
        o += ",\"profile\":" + quote(l.profile);
        o += ",\"width\":" + std::to_string(l.width) + ",\"height\":" + std::to_string(l.height);
        o += ",\"fps\":" + num(l.fps) + ",\"output_fps\":" + num(l.outputFps);
        o += ",\"latency_ms\":" + num(l.latencyMs);
        o += ",\"note\":" + quote(l.note);
        o += ",\"updated\":" + std::to_string(l.updated) + "}";
    }
    o += "]}";
    std::puts(o.c_str());
    return 0;
}

int cmdGame(int argc, char** argv) {
    if (argc < 2) {
        std::fputs("usage: liquidframes-cli game get|set|reset PROCESS [KEY=VALUE...]\n", stderr);
        return 1;
    }
    const std::string action = argv[0], process = argv[1];
    if (process.empty() || process.find('\n') != std::string::npos) return fail("no program name");
    const auto file = defaultConfigPath();
    std::string err;
    Config cfg = loadConfig(file, &err);
    if (!err.empty()) return fail("the configuration file has an error: " + err);
    if (action == "get") {
        std::printf("{\"ok\":true,\"settings\":%s}\n", profileJson(cfg, process).c_str());
        return 0;
    }
    if (action == "set") {
        if (argc < 3) return fail("nothing to change");
        Profile* g = gameFor(cfg, process);
        Profile created;
        if (!g) {
            created = cfg.defaults;
            std::string name = stem(process);
            for (int n = 2; name == "Default" || cfg.findGame(name); ++n) name = stem(process) + " " + std::to_string(n);
            created.name = name;
            created.match = {process};
            g = &created;
        }
        for (int i = 2; i < argc; ++i) {
            const std::string kv = argv[i];
            const auto eq = kv.find('=');
            if (eq == std::string::npos || !apply(*g, kv.substr(0, eq), kv.substr(eq + 1)))
                return fail("can't set " + kv);
        }
        if (g == &created) cfg.games.push_back(created);
        if (!saveConfig(cfg, file, &err)) return fail("could not save: " + err);
        std::printf("{\"ok\":true,\"settings\":%s}\n", profileJson(cfg, process).c_str());
        return 0;
    }
    if (action == "reset") {
        const auto before = cfg.games.size();
        cfg.games.erase(std::remove_if(cfg.games.begin(), cfg.games.end(),
                                       [&](const Profile& p) { return p.match.size() == 1 && p.matches(process); }),
                        cfg.games.end());
        if (cfg.games.size() != before && !saveConfig(cfg, file, &err)) return fail("could not save: " + err);
        std::printf("{\"ok\":true,\"settings\":%s}\n", profileJson(cfg, process).c_str());
        return 0;
    }
    return fail("unknown action " + action);
}

}
