// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/reported_gpu.hpp"

#include <cstdio>
#include <cstdlib>

namespace liquidframes {

const std::vector<ReportedGpu>& reportedGpuList() {
    static const std::vector<ReportedGpu> list = {
        {0x10de, 0x1c03, "NVIDIA GeForce GTX 1060 6GB"},
        {0x10de, 0x1b81, "NVIDIA GeForce GTX 1070"},
        {0x10de, 0x1b80, "NVIDIA GeForce GTX 1080"},
        {0x10de, 0x1f82, "NVIDIA GeForce GTX 1650"},
        {0x10de, 0x2184, "NVIDIA GeForce GTX 1660"},
        {0x10de, 0x21c4, "NVIDIA GeForce GTX 1660 SUPER"},
        {0x10de, 0x1f08, "NVIDIA GeForce RTX 2060"},
        {0x10de, 0x1f07, "NVIDIA GeForce RTX 2070"},
        {0x10de, 0x2503, "NVIDIA GeForce RTX 3060"},
        {0x10de, 0x2484, "NVIDIA GeForce RTX 3070"},
        {0x10de, 0x2882, "NVIDIA GeForce RTX 4060"},
        {0x1002, 0x67df, "AMD Radeon RX 580"},
        {0x1002, 0x731f, "AMD Radeon RX 5700 XT"},
        {0x1002, 0x73ff, "AMD Radeon RX 6600"},
        {0x1002, 0x73df, "AMD Radeon RX 6700 XT"},
        {0x1002, 0x7480, "AMD Radeon RX 7600"},
        {0x8086, 0x56a1, "Intel(R) Arc(TM) A750 Graphics"},
        {0x8086, 0x56a0, "Intel(R) Arc(TM) A770 Graphics"},
    };
    return list;
}

std::optional<ReportedGpu> parseReportedGpu(const std::string& spec) {
    if (spec.empty()) return std::nullopt;
    unsigned v = 0, d = 0;
    int used = 0;
    if (std::sscanf(spec.c_str(), "%x:%x%n", &v, &d, &used) != 2 || v == 0 || d == 0) return std::nullopt;
    ReportedGpu g{v, d, {}};
    if (size_t(used) < spec.size() && spec[size_t(used)] == ':') g.name = spec.substr(size_t(used) + 1);
    if (g.name.empty())
        for (const auto& e : reportedGpuList())
            if (e.vendor == v && e.device == d) g.name = e.name;
    if (g.name.empty()) return std::nullopt;
    return g;
}

std::string reportedGpuSpec(const ReportedGpu& g) {
    char b[16];
    std::snprintf(b, sizeof b, "%04x:%04x", g.vendor, g.device);
    return b;
}

const char* vendorName(uint32_t vendor) {
    switch (vendor) {
        case 0x10de: return "NVIDIA";
        case 0x1002: return "AMD";
        case 0x8086: return "Intel";
        default: return "other";
    }
}

}
