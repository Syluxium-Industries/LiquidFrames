// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/layer_install.hpp"

#include "common/paths.hpp"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <regex>
#include <system_error>

namespace liquidframes {

namespace {

constexpr const char* kManifestName = "VkLayer_liquidframes.json";

fs::path userManifestPath() { return xdgDataHome() / "vulkan/implicit_layer.d" / kManifestName; }

std::string readFile(const fs::path& p) {
    std::ifstream in(p);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string jsonEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out;
}

bool sameFile(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    return readFile(a) == readFile(b);
}

}

bool runningFromAppImage() {
    for (const char* v : {"APPIMAGE", "LIQUIDFRAMES_RUN"})
        if (const char* a = std::getenv(v); a && *a) return true;
    return false;
}

fs::path stableLayerPath() { return dataDir() / "lib" / LIQUIDFRAMES_LAYER_LIBRARY; }

fs::path findLayerLibrary() {
    const fs::path dir = executableDir();
    for (const auto& candidate : {dir / LIQUIDFRAMES_LAYER_LIBRARY,
                                  dir / ".." / LIQUIDFRAMES_INSTALL_LIBDIR / LIQUIDFRAMES_LAYER_LIBRARY,
                                  dir / "../lib" / LIQUIDFRAMES_LAYER_LIBRARY,
                                  dir / "../lib64" / LIQUIDFRAMES_LAYER_LIBRARY,
                                  dir / "../lib/liquidframes" / LIQUIDFRAMES_LAYER_LIBRARY}) {
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec))
            return fs::weakly_canonical(candidate, ec);
    }
    return {};
}

std::string layerManifestJson(const std::string& libraryPath, bool clickToHook) {
    return std::string(R"({
  "file_format_version": "1.0.0",
  "layer": {
    "name": ")") + LIQUIDFRAMES_LAYER_NAME + R"(",
    "type": "GLOBAL",
    "library_path": ")" + jsonEscape(libraryPath) + R"(",
    "api_version": "1.4.0",
    "implementation_version": "1",
    "description": "LiquidFrames: frame generation and upscaling",
)" + std::string(clickToHook ? "" : R"(    "enable_environment": { "LIQUIDFRAMES": "1" },
)") + R"(    "disable_environment": { "DISABLE_LIQUIDFRAMES": "1" }
  }
}
)";
}

LayerStatus layerStatus() {
    LayerStatus st;
    st.manifestPath = userManifestPath();
    st.libraryPath = findLayerLibrary();
    std::error_code ec;
    st.installed = fs::is_regular_file(st.manifestPath, ec);
    if (st.installed) {
        static const std::regex lib(R"re("library_path"\s*:\s*"([^"]*)")re");
        std::smatch m;
        const auto json = readFile(st.manifestPath);
        if (std::regex_search(json, m, lib))
            st.installedLibrary = m[1];
        st.pointsToThisBuild = !st.libraryPath.empty() && st.installedLibrary == st.libraryPath.string();
        if (runningFromAppImage() && !st.libraryPath.empty())
            st.pointsToThisBuild = st.installedLibrary == stableLayerPath().string() &&
                                   sameFile(stableLayerPath(), st.libraryPath);
        st.installedClickToHook = json.find("enable_environment") == std::string::npos;
    }
    for (const char* dir : {"/usr/share/vulkan/implicit_layer.d", "/usr/local/share/vulkan/implicit_layer.d",
                            "/etc/vulkan/implicit_layer.d"})
        if (fs::is_regular_file(fs::path(dir) / kManifestName, ec))
            st.systemInstalled = true;
    return st;
}

bool installLayer(bool clickToHook, std::string* error) {
    const auto lib = findLayerLibrary();
    if (lib.empty()) {
        if (error) *error = std::string("cannot find ") + LIQUIDFRAMES_LAYER_LIBRARY + " next to " + executableDir().string();
        return false;
    }
    const auto manifest = userManifestPath();
    std::error_code ec;
    fs::path target = lib;
    if (runningFromAppImage()) {
        target = stableLayerPath();
        fs::create_directories(target.parent_path(), ec);
        const auto tmp = target.string() + ".new";
        fs::copy_file(lib, tmp, fs::copy_options::overwrite_existing, ec);
        if (!ec) fs::rename(tmp, target, ec);
        if (ec) {
            if (error) *error = "cannot copy the layer to " + target.string() + ": " + ec.message();
            return false;
        }
    }
    fs::create_directories(manifest.parent_path(), ec);
    std::ofstream out(manifest, std::ios::trunc);
    out << layerManifestJson(target.string(), clickToHook);
    if (!out) {
        if (error) *error = "cannot write " + manifest.string();
        return false;
    }
    return true;
}

bool refreshInstalledLayerCopy() {
    if (!runningFromAppImage()) return false;
    const auto st = layerStatus();
    if (!st.installed || st.installedLibrary != stableLayerPath().string() || st.libraryPath.empty() ||
        st.pointsToThisBuild)
        return false;
    std::string err;
    return installLayer(st.installedClickToHook, &err);
}

bool uninstallLayer(std::string* error) {
    std::error_code ec;
    fs::remove(userManifestPath(), ec);
    if (runningFromAppImage()) fs::remove(stableLayerPath(), ec);
    if (ec) {
        if (error) *error = ec.message();
        return false;
    }
    return true;
}

}
