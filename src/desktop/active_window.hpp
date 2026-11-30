// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <optional>
#include <string>

namespace liquidframes {

struct WindowInfo {
    int pid = 0;
    std::string title;
    std::string windowClass;
    std::string source;
    int x = 0, y = 0, width = 0, height = 0;
};

std::optional<WindowInfo> activeWindowX11(std::string* error = nullptr);

int setFullscreenX11(int pid, bool on, std::string* error = nullptr);

}
