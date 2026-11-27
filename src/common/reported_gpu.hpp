// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace liquidframes {

struct ReportedGpu {
    uint32_t vendor = 0, device = 0;
    std::string name;
};

const std::vector<ReportedGpu>& reportedGpuList();

std::optional<ReportedGpu> parseReportedGpu(const std::string& spec);

std::string reportedGpuSpec(const ReportedGpu& g);

const char* vendorName(uint32_t vendor);

}
