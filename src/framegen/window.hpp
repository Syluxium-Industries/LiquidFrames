// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

namespace liquidframes::fg {

struct NativeWindow {
    enum class Platform { None, Xcb, Xlib, Wayland } platform = Platform::None;
    void* display = nullptr;
    uint64_t window = 0;
    void* surface = nullptr;
};

}
