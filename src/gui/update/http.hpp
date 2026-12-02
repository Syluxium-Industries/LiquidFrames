// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace liquidframes::update {

bool httpGet(const std::string& url, std::string& body, size_t maxBytes, std::string& error);
bool httpDownload(const std::string& url, const std::filesystem::path& file, size_t maxBytes,
                  const std::function<void(uint64_t done, uint64_t total)>& progress, std::string& error);

}
