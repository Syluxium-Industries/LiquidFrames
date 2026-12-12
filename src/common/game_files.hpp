// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <filesystem>
#include <string>

namespace liquidframes::gamefiles {

struct Bundle {
    std::filesystem::path xess;
    std::filesystem::path fsr;
    std::filesystem::path fsrLicense;
    bool ok() const { return !xess.empty() && !fsr.empty(); }
};

enum class State { NoXess, NotInstalled, Installed, Outdated };

Bundle bundle();
std::filesystem::path findXessFolder(const std::filesystem::path& gameExe, const std::filesystem::path& loadedXess);
State state(const std::filesystem::path& folder, const Bundle& b);
bool install(const std::filesystem::path& folder, const Bundle& b, std::string* error);
bool remove(const std::filesystem::path& folder, const Bundle& b, std::string* error);

}
