// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

struct ImDrawData;

namespace liquidframes::gui {

class Window;

class Renderer {
public:
    Renderer(Window* window, int width, int height);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void newFrame();
    void render(ImDrawData* data);
    std::vector<uint8_t> readback();
    int width() const;
    int height() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}
