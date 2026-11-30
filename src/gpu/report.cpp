// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "gpu/report.hpp"

#include "common/config.hpp"
#include "common/hook_ipc.hpp"
#include "common/layer_install.hpp"
#include "gpu/gpu.hpp"
#include "gpu/pci.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <sys/utsname.h>
#include <system_error>
#include <vector>

namespace liquidframes {

namespace {

namespace fs = std::filesystem;

std::string tidy(std::string s) {
    const char* home = std::getenv("HOME");
    if (!home || !*home) return s;
    const std::string h = home;
    for (size_t at = s.find(h); at != std::string::npos; at = s.find(h, at + 1)) s.replace(at, h.size(), "~");
    return s;
}

std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v && *v ? v : "-";
}

std::string osName() {
    std::ifstream in("/etc/os-release");
    std::string line;
    while (std::getline(in, line))
        if (line.rfind("PRETTY_NAME=", 0) == 0) {
            std::string v = line.substr(12);
            v.erase(std::remove(v.begin(), v.end(), '"'), v.end());
            return v;
        }
    return "unknown";
}

std::string tail(const fs::path& file, size_t maxLines) {
    std::ifstream in(file);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    std::string out;
    for (size_t i = lines.size() > maxLines ? lines.size() - maxLines : 0; i < lines.size(); ++i) out += "  " + lines[i] + "\n";
    return out;
}

}

std::string buildReport() {
    std::ostringstream o;
    char when[32] = "";
    const std::time_t now = std::time(nullptr);
    std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", std::localtime(&now));
    o << "LiquidFrames report\n";
    o << "Contains: versions, graphics cards and drivers, LiquidFrames settings, and its recent messages. "
         "No user name, no files, no game data.\n\n";
    o << "[LiquidFrames]\n";
    o << "version: " << LIQUIDFRAMES_VERSION << "\n";
    o << "made: " << when << "\n";
    const auto layer = layerStatus();
    o << "layer: " << (layer.installed ? (layer.pointsToThisBuild ? "installed" : "installed from another copy")
                                       : layer.systemInstalled ? "installed system-wide" : "not installed")
      << (layer.installed ? (layer.installedClickToHook ? ", click to hook" : ", launch option only") : "") << "\n";
    if (!layer.installedLibrary.empty()) o << "layer library: " << tidy(layer.installedLibrary) << "\n";

    o << "\n[System]\n";
    utsname u{};
    uname(&u);
    o << "system: " << osName() << "\n";
    o << "kernel: " << u.release << " " << u.machine << "\n";
    o << "session: " << env("XDG_SESSION_TYPE") << ", desktop " << env("XDG_CURRENT_DESKTOP") << "\n";

    o << "\n[Graphics cards]\n";
    std::string err;
    const auto gpus = enumerateGpus(&err);
    if (gpus.empty()) o << "none found: " << (err.empty() ? "Vulkan lists no devices" : err) << "\n";
    for (size_t i = 0; i < gpus.size(); ++i) {
        const auto& g = gpus[i];
        char ids[16];
        std::snprintf(ids, sizeof ids, "%04x:%04x", g.vendorId, g.deviceId);
        o << i << ": " << g.name << " (" << ids << ")\n";
        o << "   driver " << g.driverName << " " << g.driverVersion << ", Vulkan " << g.apiVersion << ", "
          << (g.localMemoryBytes >> 20) << " MiB\n";
        o << "   id " << g.uuidString() << (g.pciAddress.empty() ? "" : ", pci " + g.pciAddress) << "\n";
        o << "   frame generation " << (g.canRunFrameGen() ? "yes" : "NO") << ", dual-GPU sharing "
          << (g.canShareAcrossGpus() ? "yes" : "NO") << ", fp16 " << (g.shaderFloat16 ? "yes" : "no") << ", shared memory "
          << (g.externalMemoryFd ? "yes" : "no") << ", shared semaphores " << (g.externalSemaphoreFd ? "yes" : "no")
          << ", host memory import " << (g.hostMemoryImport ? "yes" : "no") << "\n";
    }

    for (const auto& card : pciGpus()) {
        const bool listed = std::any_of(gpus.begin(), gpus.end(), [&](const GpuInfo& g) { return g.pciAddress == card.address; });
        o << (listed ? "pci " : "pci, no Vulkan driver: ") << card.address << " " << pciGpuName(card) << ", kernel driver "
          << (card.kernelDriver.empty() ? "none" : card.kernelDriver) << (card.drivesDisplay ? ", screens connected" : "") << "\n";
    }

    o << "\n[Hooked programs right now]\n";
    auto running = ipc::listLayers();
    running.erase(std::remove_if(running.begin(), running.end(), [](const auto& r) { return !r.active && r.note.empty(); }),
                  running.end());
    if (running.empty()) o << "none\n";
    for (const auto& r : running) {
        char line[512];
        std::snprintf(line, sizeof line, "%s: %s, profile \"%s\", %ux%u, %.1f fps in, %.1f fps shown%s%s\n", r.process.c_str(),
                      r.active ? "active" : "idle", r.profile.c_str(), r.width, r.height, r.fps, r.outputFps,
                      r.note.empty() ? "" : ", note: ", r.note.c_str());
        o << line;
    }

    o << "\n[Recent messages from games]\n";
    std::vector<std::pair<fs::file_time_type, fs::path>> logs;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(ipc::runtimeDir(), ec))
        if (e.path().extension() == ".log") logs.emplace_back(e.last_write_time(ec), e.path());
    std::sort(logs.rbegin(), logs.rend());
    if (logs.empty()) o << "none (start the game with LiquidFrames once, then make this report again)\n";
    for (size_t i = 0; i < logs.size() && i < 3; ++i) {
        o << "--- program " << i + 1 << "\n" << tidy(tail(logs[i].second, 60));
    }

    o << "\n[Settings file]\n";
    std::ifstream cfg(defaultConfigPath());
    if (!cfg) o << "none (defaults in use)\n";
    else o << tidy(std::string((std::istreambuf_iterator<char>(cfg)), std::istreambuf_iterator<char>()));
    return o.str();
}

fs::path saveReport(const std::string& text, std::string* error) {
    const char* home = std::getenv("HOME");
    char stamp[32] = "";
    const std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", std::localtime(&now));
    const fs::path file = fs::path(home && *home ? home : "/tmp") / (std::string("liquidframes-report-") + stamp + ".txt");
    std::ofstream out(file);
    out << text;
    out.close();
    if (!out) {
        if (error) *error = "could not write " + file.string();
        return {};
    }
    return file;
}

}
