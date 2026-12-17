// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "imgui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace liquidframes::ui {

struct ThemeOption {
    const char* id;
    const char* label;
};

struct AccentOption {
    const char* id;
    const char* label;
    ImU32 a, b;
};

const std::vector<ThemeOption>& themeOptions();
const std::vector<AccentOption>& accentOptions();

bool updateTheme(const std::string& theme, const std::string& accent);
std::string systemThemeSource();
uint32_t backgroundPixel();
ImU32 accentPreview(const std::string& accent);

}
