// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace liquidframes {

void writePng(const std::filesystem::path& file, uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba);

}
