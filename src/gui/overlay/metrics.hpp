// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace liquidframes::overlay {

struct GpuSample {
    bool hasLoad = false;
    int load = 0;
    bool hasTemperature = false;
    int temperature = 0;
    bool hasMemory = false;
    double usedGiB = 0, totalGiB = 0;
};

class Metrics {
public:
    Metrics();
    ~Metrics();
    Metrics(const Metrics&) = delete;
    Metrics& operator=(const Metrics&) = delete;

    void sample();
    GpuSample gpu(const std::string& pciAddress, bool nvidia);
    int cpuLoad() const { return cpuLoad_; }
    double ramUsedGiB() const { return ramUsed_; }
    double ramTotalGiB() const { return ramTotal_; }

private:
    struct Nvml;
    std::unique_ptr<Nvml> nvml_;
    bool nvmlTried_ = false;
    uint64_t cpuBusy_ = 0, cpuTotal_ = 0;
    int cpuLoad_ = 0;
    double ramUsed_ = 0, ramTotal_ = 0;
};

}
