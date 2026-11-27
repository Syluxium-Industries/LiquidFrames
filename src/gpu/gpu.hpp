// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace liquidframes {

enum class GpuVendor { AMD, NVIDIA, Intel, Apple, Qualcomm, Arm, Software, Other };
enum class GpuType { Discrete, Integrated, Virtual, Cpu, Other };

struct GpuInfo {
    std::string name;
    GpuVendor vendor = GpuVendor::Other;
    GpuType type = GpuType::Other;
    uint32_t vendorId = 0, deviceId = 0;
    std::string driverName;
    std::string driverVersion;
    std::string apiVersion;
    uint64_t localMemoryBytes = 0;
    std::array<uint8_t, 16> uuid{};
    std::string pciAddress;

    bool shaderFloat16 = false;
    bool externalMemoryFd = false;
    bool dmaBuf = false;
    bool externalSemaphoreFd = false;
    bool drmModifiers = false;
    bool hostMemoryImport = false;
    uint64_t hostPointerAlignment = 0;

    std::string uuidString() const;
    bool canRunFrameGen() const;
    bool canShareAcrossGpus() const;
};

std::string_view vendorName(GpuVendor v);
std::string_view typeName(GpuType t);

std::vector<GpuInfo> enumerateGpus(std::string* error = nullptr);

}
