// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "overlay/metrics.hpp"

#include <dlfcn.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace liquidframes::overlay {

namespace {

constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;

bool readNumber(const std::filesystem::path& file, double& out) {
    std::ifstream in(file);
    if (!in) return false;
    in >> out;
    return bool(in);
}

struct NvmlUtilization {
    unsigned gpu, memory;
};
struct NvmlMemory {
    unsigned long long total, free, used;
};

}

struct Metrics::Nvml {
    void* library = nullptr;
    int (*init)() = nullptr;
    int (*shutdown)() = nullptr;
    int (*byPci)(const char*, void**) = nullptr;
    int (*utilization)(void*, NvmlUtilization*) = nullptr;
    int (*temperature)(void*, int, unsigned*) = nullptr;
    int (*memory)(void*, NvmlMemory*) = nullptr;
    bool ready = false;

    Nvml() {
        library = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!library) return;
        init = reinterpret_cast<int (*)()>(dlsym(library, "nvmlInit_v2"));
        shutdown = reinterpret_cast<int (*)()>(dlsym(library, "nvmlShutdown"));
        byPci = reinterpret_cast<int (*)(const char*, void**)>(dlsym(library, "nvmlDeviceGetHandleByPciBusId_v2"));
        utilization = reinterpret_cast<int (*)(void*, NvmlUtilization*)>(dlsym(library, "nvmlDeviceGetUtilizationRates"));
        temperature = reinterpret_cast<int (*)(void*, int, unsigned*)>(dlsym(library, "nvmlDeviceGetTemperature"));
        memory = reinterpret_cast<int (*)(void*, NvmlMemory*)>(dlsym(library, "nvmlDeviceGetMemoryInfo"));
        ready = init && shutdown && byPci && init() == 0;
    }
    ~Nvml() {
        if (ready) shutdown();
        if (library) dlclose(library);
    }
};

Metrics::Metrics() { sample(); }
Metrics::~Metrics() = default;

void Metrics::sample() {
    if (std::ifstream stat("/proc/stat"); stat) {
        std::string cpu;
        uint64_t v[8] = {};
        stat >> cpu;
        for (auto& x : v) stat >> x;
        const uint64_t idle = v[3] + v[4];
        uint64_t total = 0;
        for (auto x : v) total += x;
        const uint64_t busy = total - idle;
        if (cpuTotal_ && total > cpuTotal_)
            cpuLoad_ = int(std::lround(100.0 * double(busy - cpuBusy_) / double(total - cpuTotal_)));
        cpuBusy_ = busy;
        cpuTotal_ = total;
    }
    if (std::ifstream mem("/proc/meminfo"); mem) {
        std::string key, unit;
        double value = 0, total = 0, available = 0;
        std::string line;
        while (std::getline(mem, line)) {
            std::istringstream ls(line);
            ls >> key >> value;
            if (key == "MemTotal:") total = value;
            else if (key == "MemAvailable:") available = value;
        }
        ramTotal_ = total / (1024.0 * 1024.0);
        ramUsed_ = (total - available) / (1024.0 * 1024.0);
    }
}

GpuSample Metrics::gpu(const std::string& pciAddress, bool nvidia) {
    GpuSample s;
    if (pciAddress.empty()) return s;
    const std::filesystem::path base = std::filesystem::path("/sys/bus/pci/devices") / pciAddress;
    double v = 0;
    if (readNumber(base / "gpu_busy_percent", v)) {
        s.hasLoad = true;
        s.load = int(std::lround(v));
    }
    double used = 0, total = 0;
    if (readNumber(base / "mem_info_vram_used", used) && readNumber(base / "mem_info_vram_total", total) && total > 0) {
        s.hasMemory = true;
        s.usedGiB = used / kGiB;
        s.totalGiB = total / kGiB;
    }
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(base / "hwmon", ec)) {
        if (readNumber(e.path() / "temp1_input", v)) {
            s.hasTemperature = true;
            s.temperature = int(std::lround(v / 1000.0));
            break;
        }
    }
    if (nvidia && !(s.hasLoad && s.hasMemory && s.hasTemperature)) {
        if (!nvmlTried_) {
            nvmlTried_ = true;
            nvml_ = std::make_unique<Nvml>();
        }
        void* device = nullptr;
        if (nvml_ && nvml_->ready && nvml_->byPci(pciAddress.c_str(), &device) == 0 && device) {
            NvmlUtilization u{};
            if (!s.hasLoad && nvml_->utilization && nvml_->utilization(device, &u) == 0) {
                s.hasLoad = true;
                s.load = int(u.gpu);
            }
            unsigned t = 0;
            if (!s.hasTemperature && nvml_->temperature && nvml_->temperature(device, 0, &t) == 0) {
                s.hasTemperature = true;
                s.temperature = int(t);
            }
            NvmlMemory m{};
            if (!s.hasMemory && nvml_->memory && nvml_->memory(device, &m) == 0 && m.total > 0) {
                s.hasMemory = true;
                s.usedGiB = double(m.used) / kGiB;
                s.totalGiB = double(m.total) / kGiB;
            }
        }
    }
    return s;
}

}
