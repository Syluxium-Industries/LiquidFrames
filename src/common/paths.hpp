// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <filesystem>
#include <string>

namespace liquidframes {

namespace fs = std::filesystem;

fs::path homeDir();

fs::path configDir();

fs::path dataDir();

fs::path cacheDir();

fs::path xdgDataHome();

fs::path executableDir();

std::string currentProcessName();

std::string toLower(std::string s);

}
