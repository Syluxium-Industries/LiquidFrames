// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <filesystem>
#include <string>

namespace liquidframes {

std::string buildReport();

std::filesystem::path saveReport(const std::string& text, std::string* error = nullptr);

}
