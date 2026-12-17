// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct xcb_connection_t;
struct xkb_context;
struct xkb_keymap;
struct xkb_state;

namespace liquidframes::gui {

class Window {
public:
    Window(const char* title, int width, int height, uint32_t background = 0x0a1222u);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    void show();
    bool pump();
    bool wait(int ms);

    xcb_connection_t* connection() const { return conn_; }
    uint32_t handle() const { return window_; }
    int width() const { return width_; }
    int height() const { return height_; }
    float scale() const { return scale_; }
    bool focused() const { return focused_; }
    bool dirty() const { return dirty_; }
    void clearDirty() { dirty_ = false; }
    void markDirty() { dirty_ = true; }

    void updateCursor();

    void setClipboard(const std::string& text);
    const char* clipboard();

private:
    uint32_t atom(const char* name);
    void handle(void* event);
    void setIcon();
    void readDpi();
    void serveSelection(void* request);

    xcb_connection_t* conn_ = nullptr;
    uint32_t window_ = 0;
    uint32_t root_ = 0;
    int width_, height_;
    float scale_ = 1.0f;
    bool open_ = true, focused_ = false, dirty_ = true;
    uint32_t wmProtocols_ = 0, wmDelete_ = 0, clipboardAtom_ = 0, utf8Atom_ = 0, targetsAtom_ = 0, propAtom_ = 0;

    xkb_context* xkbCtx_ = nullptr;
    xkb_keymap* keymap_ = nullptr;
    xkb_state* xkbState_ = nullptr;

    int cursorShape_ = -2;
    uint32_t cursors_[8] = {};
    uint32_t cursorFont_ = 0;

    std::string clipOwned_;
    std::string clipRead_;
};

}
