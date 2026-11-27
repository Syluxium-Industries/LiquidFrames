// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <filesystem>
#include <string>

namespace liquidframes {

struct LayerStatus {
    std::filesystem::path manifestPath;
    std::filesystem::path libraryPath;
    bool installed = false;
    bool systemInstalled = false;
    bool pointsToThisBuild = false;
    std::string installedLibrary;
    bool installedClickToHook = false;
};

LayerStatus layerStatus();

std::filesystem::path findLayerLibrary();

std::string layerManifestJson(const std::string& libraryPath, bool clickToHook);

std::filesystem::path stableLayerPath();
bool runningFromAppImage();

bool installLayer(bool clickToHook, std::string* error);

bool refreshInstalledLayerCopy();
bool uninstallLayer(std::string* error);

}
