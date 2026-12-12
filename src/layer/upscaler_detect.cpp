// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "layer/upscaler_detect.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string_view>
#include <system_error>
#include <vector>

namespace liquidframes::layer {

uint32_t upscalerOfFile(std::string name) {
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name.erase(0, slash + 1);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (name.size() < 5 || name.compare(name.size() - 4, 4, ".dll") != 0) return kUpscalerNone;
    auto starts = [&](const char* p) { return name.rfind(p, 0) == 0; };
    if (starts("libxess")) return kUpscalerXess;
    if (starts("nvngx_dlss") || starts("sl.dlss") || name == "nvngx.dll") return kUpscalerDlss;
    if (starts("amd_fidelityfx_") || starts("ffx_fsr")) return kUpscalerFsr;
    return kUpscalerNone;
}

uint32_t loadedUpscalers(const char* mapsPath) {
    std::ifstream maps(mapsPath);
    uint32_t mask = kUpscalerNone;
    std::string line;
    while (std::getline(maps, line)) {
        const size_t path = line.find('/');
        if (path == std::string::npos) continue;
        mask |= upscalerOfFile(line.substr(path));
    }
    return mask;
}

std::string gameExecutable(const char* mapsPath) {
    std::ifstream maps(mapsPath);
    std::string line, best;
    std::uintmax_t bestSize = 0;
    while (std::getline(maps, line)) {
        const size_t path = line.find('/');
        if (path == std::string::npos) continue;
        std::string file = line.substr(path);
        std::string lower = file;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (lower.size() < 5 || lower.compare(lower.size() - 4, 4, ".exe") != 0) continue;
        if (lower.find("/system32/") != std::string::npos || lower.find("/syswow64/") != std::string::npos ||
            lower.find("/proton") != std::string::npos || lower.find("/steamlinuxruntime") != std::string::npos ||
            lower.find("/wine/") != std::string::npos || lower.find("/legacycompat/") != std::string::npos)
            continue;
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        if (!ec && size > bestSize) {
            bestSize = size;
            best = file;
        }
    }
    if (!best.empty()) return best;
    std::error_code ec;
    return std::filesystem::read_symlink("/proc/self/exe", ec).string();
}

std::string loadedXessFile(const char* mapsPath) {
    std::ifstream maps(mapsPath);
    std::string line;
    while (std::getline(maps, line)) {
        const size_t path = line.find('/');
        if (path == std::string::npos) continue;
        std::string file = line.substr(path);
        std::string base = file.substr(file.find_last_of('/') + 1);
        std::transform(base.begin(), base.end(), base.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (base == "libxess.dll") return file;
    }
    return {};
}

uint32_t builtInUpscalers(const std::string& executable) {
    struct Marker {
        std::string_view text;
        uint32_t kind;
    };
    static constexpr std::array<Marker, 5> markers{{{"ffxFsr2ContextCreate", kUpscalerFsr},
                                                    {"ffxFsr3UpscalerContextCreate", kUpscalerFsr},
                                                    {"ffxFsr3ContextCreate", kUpscalerFsr},
                                                    {"xessD3D12CreateContext", kUpscalerXess},
                                                    {"xessVKCreateContext", kUpscalerXess}}};
    std::ifstream f(executable, std::ios::binary);
    if (!f) return kUpscalerNone;
    constexpr size_t kChunk = 4u << 20, kKeep = 64;
    constexpr std::uintmax_t kMax = 2ull << 30;
    std::vector<char> buf(kChunk + kKeep);
    size_t carried = 0;
    std::uintmax_t read = 0;
    uint32_t found = kUpscalerNone;
    while (f && read < kMax) {
        f.read(buf.data() + carried, std::streamsize(kChunk));
        const size_t n = size_t(f.gcount());
        if (n == 0) break;
        read += n;
        const std::string_view view(buf.data(), carried + n);
        for (const auto& m : markers)
            if (!(found & m.kind) && view.find(m.text) != std::string_view::npos) found |= m.kind;
        if (found == (kUpscalerFsr | kUpscalerXess)) break;
        carried = std::min(kKeep, carried + n);
        std::copy(view.end() - std::ptrdiff_t(carried), view.end(), buf.begin());
    }
    return found;
}

std::string describeUpscalers(uint32_t mask) {
    std::string s;
    auto add = [&](uint32_t bit, const char* name) {
        if (!(mask & bit)) return;
        if (!s.empty()) s += ", ";
        s += name;
    };
    add(kUpscalerXess, "XeSS");
    add(kUpscalerFsr, "FSR");
    add(kUpscalerDlss, "DLSS");
    return s.empty() ? "none" : s;
}

}
