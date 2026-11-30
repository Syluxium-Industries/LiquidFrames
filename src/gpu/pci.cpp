// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "gpu/pci.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>

namespace liquidframes {

namespace {

namespace fs = std::filesystem;

unsigned long readHex(const fs::path& file) {
    std::ifstream in(file);
    std::string s;
    in >> s;
    return s.empty() ? 0 : std::strtoul(s.c_str(), nullptr, 16);
}

}

std::vector<PciGpu> pciGpus() {
    std::error_code ec;
    std::set<std::string> withDisplay;
    for (const auto& e : fs::directory_iterator("/sys/class/drm", ec)) {
        const std::string name = e.path().filename().string();
        const auto dash = name.find('-');
        if (name.rfind("card", 0) != 0 || dash == std::string::npos) continue;
        std::ifstream in(e.path() / "status");
        std::string status;
        in >> status;
        if (status != "connected") continue;
        const fs::path device = fs::canonical(fs::path("/sys/class/drm") / name.substr(0, dash) / "device", ec);
        if (!ec) withDisplay.insert(device.filename().string());
    }

    std::vector<PciGpu> out;
    for (const auto& e : fs::directory_iterator("/sys/bus/pci/devices", ec)) {
        if ((readHex(e.path() / "class") >> 16) != 0x03) continue;
        PciGpu g;
        g.address = e.path().filename().string();
        g.vendorId = uint32_t(readHex(e.path() / "vendor"));
        g.deviceId = uint32_t(readHex(e.path() / "device"));
        const fs::path driver = fs::read_symlink(e.path() / "driver", ec);
        if (!ec) g.kernelDriver = driver.filename().string();
        g.drivesDisplay = withDisplay.count(g.address) != 0;
        out.push_back(std::move(g));
    }
    std::sort(out.begin(), out.end(), [](const PciGpu& a, const PciGpu& b) { return a.address < b.address; });
    return out;
}

std::string pciGpuName(const PciGpu& g) {
    const char* vendor = g.vendorId == 0x1002 ? "AMD card" : g.vendorId == 0x10de ? "NVIDIA card"
                         : g.vendorId == 0x8086 ? "Intel card" : "Graphics card";
    char id[48];
    std::snprintf(id, sizeof id, "%s %04x:%04x", vendor, g.vendorId, g.deviceId);
    return id;
}

}
