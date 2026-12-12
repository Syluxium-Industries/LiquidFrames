// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace liquidframes::ipc {

std::filesystem::path runtimeDir();

struct LayerStatus {
    int pid = 0;
    std::string process;
    bool active = false;
    std::string profile;
    uint32_t width = 0, height = 0;
    double fps = 0;
    double outputFps = 0;
    double latencyMs = 0;
    double jitterMs = 0;
    double spreadMs = 0;
    double evenShare = 0;
    std::string note;
    std::string gameGpu;
    std::string frameGenGpu;
    std::string upscaling;
    std::string gameExe;
    std::string xessFile;
    int64_t updated = 0;
};

struct Command {
    bool active = false;
    std::string profile = "auto";
    uint64_t sequence = 0;
};

bool writeStatus(const LayerStatus& s);
std::optional<LayerStatus> readStatus(int pid);
std::vector<LayerStatus> listLayers();
void removeStatus(int pid);

bool sendCommand(int pid, Command c);
std::optional<Command> readCommand(int pid);

int parentPid(int pid);
bool isAncestor(int ancestor, int pid);

std::optional<LayerStatus> findHookable(int windowPid);

}
