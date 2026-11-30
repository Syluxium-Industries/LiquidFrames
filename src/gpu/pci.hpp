// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace liquidframes {

struct PciGpu {
    std::string address;
    uint32_t vendorId = 0, deviceId = 0;
    std::string kernelDriver;
    bool drivesDisplay = false;
};

std::vector<PciGpu> pciGpus();
std::string pciGpuName(const PciGpu& g);

}
