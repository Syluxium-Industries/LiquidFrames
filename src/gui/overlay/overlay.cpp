// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "overlay/overlay.hpp"

#include "common/hook_ipc.hpp"
#include "common/png.hpp"
#include "desktop/active_window.hpp"
#include "gpu/pci.hpp"
#include "overlay/metrics.hpp"
#include "ui/style.hpp"

#include <xcb/xcb.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <optional>
#include <unordered_map>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#pragma GCC diagnostic pop

namespace liquidframes::overlay {

namespace {

using Clock = std::chrono::steady_clock;

struct KeyName {
    const char* name;
    uint32_t keysym;
};
constexpr KeyName kKeys[] = {
    {"Home", 0xff50},       {"LeftArrow", 0xff51},  {"UpArrow", 0xff52},      {"RightArrow", 0xff53},
    {"DownArrow", 0xff54},  {"PageUp", 0xff55},     {"PageDown", 0xff56},     {"End", 0xff57},
    {"Insert", 0xff63},     {"Delete", 0xffff},     {"Pause", 0xff13},        {"ScrollLock", 0xff14},
    {"PrintScreen", 0xff61}, {"Space", 0x20},       {"Tab", 0xff09},          {"Backspace", 0xff08},
    {"Enter", 0xff0d},      {"Menu", 0xff67},       {"Apostrophe", 0x27},     {"Comma", 0x2c},
    {"Minus", 0x2d},        {"Period", 0x2e},       {"Slash", 0x2f},          {"Semicolon", 0x3b},
    {"Equal", 0x3d},        {"LeftBracket", 0x5b},  {"Backslash", 0x5c},      {"RightBracket", 0x5d},
    {"GraveAccent", 0x60},  {"KeypadDecimal", 0xffae}, {"KeypadDivide", 0xffaf}, {"KeypadMultiply", 0xffaa},
    {"KeypadSubtract", 0xffad}, {"KeypadAdd", 0xffab}, {"KeypadEnter", 0xff8d},
};

struct Hotkey {
    uint16_t modifiers = 0;
    uint32_t keysym = 0;
};

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::optional<Hotkey> parseHotkey(const std::string& text) {
    Hotkey h;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('+', start);
        if (end == std::string::npos) end = text.size();
        std::string part = text.substr(start, end - start);
        while (!part.empty() && part.front() == ' ') part.erase(part.begin());
        while (!part.empty() && part.back() == ' ') part.pop_back();
        const std::string l = lower(part);
        if (l.empty()) {
        } else if (l == "ctrl" || l == "control") {
            h.modifiers |= XCB_MOD_MASK_CONTROL;
        } else if (l == "shift") {
            h.modifiers |= XCB_MOD_MASK_SHIFT;
        } else if (l == "alt") {
            h.modifiers |= XCB_MOD_MASK_1;
        } else if (l == "super" || l == "meta" || l == "win") {
            h.modifiers |= XCB_MOD_MASK_4;
        } else if (h.keysym) {
            return std::nullopt;
        } else if (l.size() == 1 && std::isalnum(static_cast<unsigned char>(l[0]))) {
            h.keysym = uint32_t(l[0]);
        } else if (l.size() >= 2 && l[0] == 'f' && std::all_of(l.begin() + 1, l.end(), ::isdigit)) {
            const int n = std::atoi(l.c_str() + 1);
            if (n < 1 || n > 24) return std::nullopt;
            h.keysym = 0xffbe + uint32_t(n - 1);
        } else if (l.size() == 7 && l.rfind("keypad", 0) == 0 && std::isdigit(static_cast<unsigned char>(l[6]))) {
            h.keysym = 0xffb0 + uint32_t(l[6] - '0');
        } else {
            for (const auto& k : kKeys)
                if (lower(k.name) == l) h.keysym = k.keysym;
            if (!h.keysym) return std::nullopt;
        }
        start = end + 1;
    }
    if (!h.keysym) return std::nullopt;
    return h;
}

struct Glyph {
    int w = 0, h = 0, x0 = 0, y0 = 0;
    float advance = 0;
    std::vector<uint8_t> alpha;
};

struct Font {
    std::vector<unsigned char> data;
    stbtt_fontinfo info{};
    bool ok = false;
    float scale = 0;
    int ascent = 0, descent = 0;
    std::unordered_map<uint32_t, Glyph> glyphs;

    bool load(const std::string& file) {
        ok = false;
        std::ifstream in(file, std::ios::binary);
        if (!in) return false;
        data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (data.size() < 16) return false;
        const int offset = stbtt_GetFontOffsetForIndex(data.data(), 0);
        ok = offset >= 0 && stbtt_InitFont(&info, data.data(), offset) != 0;
        return ok;
    }
    void setSize(int px) {
        if (!ok) return;
        scale = stbtt_ScaleForMappingEmToPixels(&info, float(px));
        int a = 0, d = 0, gap = 0;
        stbtt_GetFontVMetrics(&info, &a, &d, &gap);
        ascent = int(std::lround(float(a) * scale));
        descent = int(std::lround(float(-d) * scale));
        glyphs.clear();
    }
    const Glyph& glyph(uint32_t cp) {
        auto it = glyphs.find(cp);
        if (it != glyphs.end()) return it->second;
        Glyph g;
        int advance = 0, bearing = 0, x1 = 0, y1 = 0;
        stbtt_GetCodepointHMetrics(&info, int(cp), &advance, &bearing);
        g.advance = float(advance) * scale;
        stbtt_GetCodepointBitmapBox(&info, int(cp), scale, scale, &g.x0, &g.y0, &x1, &y1);
        g.w = std::max(0, x1 - g.x0);
        g.h = std::max(0, y1 - g.y0);
        if (g.w && g.h) {
            g.alpha.resize(size_t(g.w) * size_t(g.h));
            stbtt_MakeCodepointBitmap(&info, g.alpha.data(), g.w, g.h, g.w, scale, scale, int(cp));
        }
        return glyphs.emplace(cp, std::move(g)).first->second;
    }
};

std::vector<uint32_t> codepoints(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = c;
        int extra = 0;
        if (c >= 0xf0) { cp = c & 0x07; extra = 3; }
        else if (c >= 0xe0) { cp = c & 0x0f; extra = 2; }
        else if (c >= 0xc0) { cp = c & 0x1f; extra = 1; }
        ++i;
        for (int k = 0; k < extra && i < s.size(); ++k, ++i) cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3f);
        out.push_back(cp);
    }
    return out;
}

struct Canvas {
    int w = 0, h = 0;
    std::vector<uint32_t> px;

    void reset(int width, int height) {
        w = width;
        h = height;
        px.assign(size_t(w) * size_t(h), 0);
    }
    void blend(int x, int y, uint32_t rgb, float a) {
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0) return;
        a = std::min(a, 1.0f);
        uint32_t& d = px[size_t(y) * size_t(w) + size_t(x)];
        const float inv = 1.0f - a;
        const float da = float(d >> 24), dr = float((d >> 16) & 255), dg = float((d >> 8) & 255), db = float(d & 255);
        const float sr = float((rgb >> 16) & 255), sg = float((rgb >> 8) & 255), sb = float(rgb & 255);
        const auto ch = [](float v) { return uint32_t(std::clamp(std::lround(v), 0L, 255L)); };
        d = (ch(255.0f * a + da * inv) << 24) | (ch(sr * a + dr * inv) << 16) | (ch(sg * a + dg * inv) << 8) |
            ch(sb * a + db * inv);
    }
    void roundedRect(float radius, uint32_t rgb, float alpha) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float cx = std::max({radius - (float(x) + 0.5f), (float(x) + 0.5f) - (float(w) - radius), 0.0f});
                const float cy = std::max({radius - (float(y) + 0.5f), (float(y) + 0.5f) - (float(h) - radius), 0.0f});
                const float cover = std::clamp(radius - std::sqrt(cx * cx + cy * cy) + 0.5f, 0.0f, 1.0f);
                blend(x, y, rgb, alpha * cover);
            }
    }
    float text(Font& font, float x, int baseline, const std::string& s, uint32_t rgb, float alpha = 1.0f) {
        if (!font.ok) return x;
        for (uint32_t cp : codepoints(s)) {
            const Glyph& g = font.glyph(cp);
            const int gx = int(std::lround(x)) + g.x0, gy = baseline + g.y0;
            for (int j = 0; j < g.h; ++j)
                for (int i = 0; i < g.w; ++i)
                    blend(gx + i, gy + j, rgb, alpha * float(g.alpha[size_t(j) * size_t(g.w) + size_t(i)]) / 255.0f);
            x += g.advance;
        }
        return x;
    }
};

float textWidth(Font& font, const std::string& s) {
    if (!font.ok) return 0;
    float w = 0;
    for (uint32_t cp : codepoints(s)) w += font.glyph(cp).advance;
    return w;
}

std::string shortName(std::string name) {
    if (const auto paren = name.find(" ("); paren != std::string::npos) name.erase(paren);
    for (const char* prefix : {"AMD Radeon ", "AMD ", "NVIDIA GeForce ", "NVIDIA ", "Intel(R) ", "Intel "})
        if (name.rfind(prefix, 0) == 0) {
            name.erase(0, std::strlen(prefix));
            break;
        }
    return name;
}

std::string fmt(const char* f, auto... a) {
    char buf[160];
    std::snprintf(buf, sizeof buf, f, a...);
    return buf;
}

struct Segment {
    std::string text;
    uint32_t color = 0;
};

struct Cell {
    std::string label;
    std::vector<Segment> value;
};

using ShapeRectangles = xcb_void_cookie_t (*)(xcb_connection_t*, uint8_t, uint8_t, uint8_t, xcb_window_t, int16_t, int16_t,
                                              uint32_t, const xcb_rectangle_t*);

}

uint32_t parseColor(const std::string& text, uint32_t fallback) {
    if (text.size() != 7 || text[0] != '#') return fallback;
    char* end = nullptr;
    const unsigned long v = std::strtoul(text.c_str() + 1, &end, 16);
    return end && *end == 0 ? uint32_t(v) & 0xffffffu : fallback;
}

std::string formatColor(uint32_t rgb) { return fmt("#%06x", rgb & 0xffffffu); }

bool validHotkey(const std::string& text) { return text.empty() || parseHotkey(text).has_value(); }

std::vector<Card> knownCards(const std::vector<GpuInfo>& gpus) {
    const auto pci = pciGpus();
    std::vector<Card> out;
    for (const auto& g : gpus) {
        if (g.type == GpuType::Cpu) continue;
        Card c{g.pciAddress, shortName(g.name), g.vendor == GpuVendor::NVIDIA, false};
        for (const auto& p : pci)
            if (p.address == g.pciAddress) c.display = p.drivesDisplay;
        out.push_back(std::move(c));
    }
    for (const auto& p : pci) {
        const bool listed = std::any_of(out.begin(), out.end(), [&](const Card& c) { return c.pci == p.address; });
        if (!listed) out.push_back({p.address, pciGpuName(p), p.vendorId == 0x10de, p.drivesDisplay});
    }
    return out;
}

struct Overlay::Impl {
    OverlayConfig config;
    std::vector<GpuInfo> gpus;
    bool configured = false;
    bool preview = false;
    bool editing = false;
    std::string problem, hotkeyProblem;

    xcb_connection_t* conn = nullptr;
    xcb_screen_t* screen = nullptr;
    xcb_visualid_t visual = 0;
    uint8_t depth = 0;
    xcb_colormap_t colormap = 0;
    xcb_window_t window = 0;
    xcb_gcontext_t gc = 0;
    bool mapped = false;
    bool inputOpen = false;
    int winX = 0, winY = 0, winW = 0, winH = 0;
    std::vector<uint32_t> shown;
    void* shapeLibrary = nullptr;
    ShapeRectangles shapeRectangles = nullptr;

    xcb_keycode_t grabbedKey = 0;
    uint16_t grabbedModifiers = 0;
    Clock::time_point lastToggle{};

    int lockFd = -1;
    bool haveLock = false;
    Clock::time_point lockRetry{};

    Font labelFont, valueFont, smallFont;
    std::string fontKey;
    Metrics metrics;
    Clock::time_point lastRefresh{}, lastMetrics{}, lastCards{};
    std::vector<Card> cards;
    bool dirty = true;

    int areaX = 0, areaY = 0, areaW = 0, areaH = 0;
    enum class Drag { None, Move, Resize } drag = Drag::None;
    int dragRootX = 0, dragRootY = 0, dragWinX = 0, dragWinY = 0, dragSize = 0;

    Impl() {
        int screenNumber = 0;
        conn = xcb_connect(nullptr, &screenNumber);
        if (!conn || xcb_connection_has_error(conn)) {
            problem = "the overlay needs an X11 or XWayland display";
            if (conn) xcb_disconnect(conn);
            conn = nullptr;
            return;
        }
        auto it = xcb_setup_roots_iterator(xcb_get_setup(conn));
        for (int i = 0; i < screenNumber && it.rem; ++i) xcb_screen_next(&it);
        screen = it.data;
        visual = screen->root_visual;
        depth = screen->root_depth;
        for (auto d = xcb_screen_allowed_depths_iterator(screen); d.rem; xcb_depth_next(&d)) {
            if (d.data->depth != 32) continue;
            for (auto v = xcb_depth_visuals_iterator(d.data); v.rem; xcb_visualtype_next(&v))
                if (v.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR) {
                    visual = v.data->visual_id;
                    depth = 32;
                    break;
                }
        }
        xcb_prefetch_maximum_request_length(conn);
        shapeLibrary = dlopen("libxcb-shape.so.0", RTLD_NOW | RTLD_LOCAL);
        if (shapeLibrary) shapeRectangles = reinterpret_cast<ShapeRectangles>(dlsym(shapeLibrary, "xcb_shape_rectangles"));
    }

    ~Impl() {
        if (conn) {
            ungrab();
            if (window) xcb_destroy_window(conn, window);
            if (colormap) xcb_free_colormap(conn, colormap);
            xcb_flush(conn);
            xcb_disconnect(conn);
        }
        if (shapeLibrary) dlclose(shapeLibrary);
        if (lockFd >= 0) close(lockFd);
    }

    bool usable() const { return conn != nullptr; }

    void loadFonts() {
        const int size = std::clamp(config.textSize, 8, 96);
        const std::string key = config.font + (config.boldNumbers ? "|b|" : "|r|") + std::to_string(size);
        if (key == fontKey) return;
        const bool filesChanged = fontKey.empty() || fontKey.substr(0, fontKey.rfind('|')) != key.substr(0, key.rfind('|'));
        fontKey = key;
        if (filesChanged) {
            const std::string regular = ui::fontFile(config.font, false);
            labelFont.load(regular);
            smallFont.load(regular);
            if (!config.boldNumbers || !valueFont.load(ui::fontFile(config.font, true))) valueFont.load(regular);
        }
        labelFont.setSize(size);
        valueFont.setSize(size);
        smallFont.setSize(std::max(7, int(std::lround(size * 0.68))));
        problem = labelFont.ok ? "" : "no usable font was found for the overlay";
    }

    void tryLock() {
        if (haveLock) return;
        const auto now = Clock::now();
        if (now < lockRetry) return;
        lockRetry = now + std::chrono::seconds(3);
        if (lockFd < 0) lockFd = open((ipc::runtimeDir() / "overlay.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        haveLock = lockFd >= 0 && flock(lockFd, LOCK_EX | LOCK_NB) == 0;
    }

    void ungrab() {
        if (!grabbedKey) return;
        for (uint16_t extra : {uint16_t(0), uint16_t(XCB_MOD_MASK_LOCK), uint16_t(XCB_MOD_MASK_2),
                               uint16_t(XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2)})
            xcb_ungrab_key(conn, grabbedKey, screen->root, uint16_t(grabbedModifiers | extra));
        grabbedKey = 0;
    }

    xcb_keycode_t keycodeFor(uint32_t keysym) {
        const xcb_setup_t* setup = xcb_get_setup(conn);
        const uint8_t first = setup->min_keycode;
        const uint8_t count = uint8_t(setup->max_keycode - first + 1);
        auto* reply = xcb_get_keyboard_mapping_reply(conn, xcb_get_keyboard_mapping(conn, first, count), nullptr);
        if (!reply) return 0;
        const xcb_keysym_t* syms = xcb_get_keyboard_mapping_keysyms(reply);
        const int per = reply->keysyms_per_keycode;
        xcb_keycode_t found = 0;
        for (int column = 0; column < std::min(per, 2) && !found; ++column)
            for (int k = 0; k < count; ++k)
                if (syms[k * per + column] == keysym) {
                    found = xcb_keycode_t(first + k);
                    break;
                }
        free(reply);
        return found;
    }

    void grab() {
        ungrab();
        hotkeyProblem.clear();
        if (config.hotkey.empty()) return;
        const auto hk = parseHotkey(config.hotkey);
        if (!hk) {
            hotkeyProblem = "\"" + config.hotkey + "\" isn't a key combination LiquidFrames knows";
            return;
        }
        const xcb_keycode_t key = keycodeFor(hk->keysym);
        if (!key) {
            hotkeyProblem = "this keyboard layout has no key for \"" + config.hotkey + "\"";
            return;
        }
        auto cookie = xcb_grab_key_checked(conn, 1, screen->root, hk->modifiers, key, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
        if (auto* err = xcb_request_check(conn, cookie)) {
            free(err);
            hotkeyProblem = "another program already uses " + config.hotkey;
            return;
        }
        for (uint16_t extra : {uint16_t(XCB_MOD_MASK_LOCK), uint16_t(XCB_MOD_MASK_2), uint16_t(XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2)})
            xcb_grab_key(conn, 1, screen->root, uint16_t(hk->modifiers | extra), key, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
        grabbedKey = key;
        grabbedModifiers = hk->modifiers;
        xcb_flush(conn);
    }

    void storePosition() {
        const int freeW = areaW - winW, freeH = areaH - winH;
        config.x = freeW > 0 ? std::clamp(double(winX - areaX) / double(freeW), 0.0, 1.0) : 0.0;
        config.y = freeH > 0 ? std::clamp(double(winY - areaY) / double(freeH), 0.0, 1.0) : 0.0;
    }

    bool pollEvents() {
        bool changed = false;
        while (auto* e = xcb_poll_for_event(conn)) {
            switch (e->response_type & 0x7f) {
                case XCB_KEY_PRESS: {
                    const auto* k = reinterpret_cast<xcb_key_press_event_t*>(e);
                    const uint16_t mask = XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1 | XCB_MOD_MASK_4;
                    const auto now = Clock::now();
                    if (grabbedKey && k->detail == grabbedKey && (k->state & mask) == grabbedModifiers &&
                        now - lastToggle > std::chrono::milliseconds(300)) {
                        lastToggle = now;
                        config.enabled = !config.enabled;
                        dirty = true;
                        changed = true;
                    }
                    break;
                }
                case XCB_BUTTON_PRESS: {
                    const auto* b = reinterpret_cast<xcb_button_press_event_t*>(e);
                    if (!editing) break;
                    if (b->detail == 1) {
                        const int grip = std::max(18, config.textSize);
                        drag = (b->event_x >= winW - grip && b->event_y >= winH - grip) ? Drag::Resize : Drag::Move;
                        dragRootX = b->root_x;
                        dragRootY = b->root_y;
                        dragWinX = winX;
                        dragWinY = winY;
                        dragSize = config.textSize;
                    } else if (b->detail == 4 || b->detail == 5) {
                        config.textSize = std::clamp(config.textSize + (b->detail == 4 ? 1 : -1), 8, 96);
                        dirty = true;
                        changed = true;
                    } else if (b->detail == 3) {
                        editing = false;
                        drag = Drag::None;
                        dirty = true;
                        changed = true;
                    }
                    break;
                }
                case XCB_MOTION_NOTIFY: {
                    const auto* m = reinterpret_cast<xcb_motion_notify_event_t*>(e);
                    if (drag == Drag::Move) {
                        winX = std::clamp(dragWinX + (m->root_x - dragRootX), areaX, std::max(areaX, areaX + areaW - winW));
                        winY = std::clamp(dragWinY + (m->root_y - dragRootY), areaY, std::max(areaY, areaY + areaH - winH));
                        const uint32_t xy[] = {uint32_t(winX), uint32_t(winY)};
                        xcb_configure_window(conn, window, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, xy);
                        xcb_flush(conn);
                        storePosition();
                    } else if (drag == Drag::Resize) {
                        const int delta = std::max(m->root_x - dragRootX, m->root_y - dragRootY);
                        const int size = std::clamp(dragSize + delta / 6, 8, 96);
                        if (size != config.textSize) {
                            config.textSize = size;
                            dirty = true;
                        }
                    }
                    break;
                }
                case XCB_BUTTON_RELEASE: {
                    const auto* b = reinterpret_cast<xcb_button_release_event_t*>(e);
                    if (b->detail == 1 && drag != Drag::None) {
                        drag = Drag::None;
                        dirty = true;
                        changed = true;
                    }
                    break;
                }
                default: break;
            }
            free(e);
        }
        return changed;
    }

    void setInput(bool open) {
        if (!window || !shapeRectangles) return;
        if (open) {
            const xcb_rectangle_t all{0, 0, uint16_t(winW), uint16_t(winH)};
            shapeRectangles(conn, 0, 2, 0, window, 0, 0, 1, &all);
        } else {
            shapeRectangles(conn, 0, 2, 0, window, 0, 0, 0, nullptr);
        }
        inputOpen = open;
    }

    void createWindow(int w, int h) {
        if (depth == 32) {
            colormap = xcb_generate_id(conn);
            xcb_create_colormap(conn, XCB_COLORMAP_ALLOC_NONE, colormap, screen->root, visual);
        }
        window = xcb_generate_id(conn);
        const uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_BORDER_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK |
                              (depth == 32 ? uint32_t(XCB_CW_COLORMAP) : 0u);
        const uint32_t values[] = {0, 0, 1,
                                   XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_BUTTON_MOTION,
                                   colormap};
        xcb_create_window(conn, depth, window, screen->root, 0, 0, uint16_t(w), uint16_t(h), 0,
                          XCB_WINDOW_CLASS_INPUT_OUTPUT, visual, mask, values);
        const char name[] = "LiquidFrames overlay";
        xcb_change_property(conn, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, sizeof name - 1, name);
        const char cls[] = "liquidframes-overlay\0LiquidFrames";
        xcb_change_property(conn, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, sizeof cls, cls);
        gc = xcb_generate_id(conn);
        xcb_create_gc(conn, gc, window, 0, nullptr);
        winW = w;
        winH = h;
        setInput(false);
    }

    void hide() {
        if (mapped) {
            xcb_unmap_window(conn, window);
            xcb_flush(conn);
            mapped = false;
            shown.clear();
        }
        drag = Drag::None;
    }

    void show(const Canvas& canvas, int x, int y) {
        if (!window) createWindow(canvas.w, canvas.h);
        const bool resized = canvas.w != winW || canvas.h != winH;
        const bool moved = x != winX || y != winY || resized;
        const bool wantInput = editing;
        if (mapped && !moved && shown == canvas.px && wantInput == inputOpen) return;
        const uint32_t geometry[] = {uint32_t(x), uint32_t(y), uint32_t(canvas.w), uint32_t(canvas.h), XCB_STACK_MODE_ABOVE};
        xcb_configure_window(conn, window,
                             XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT |
                                 XCB_CONFIG_WINDOW_STACK_MODE,
                             geometry);
        winX = x;
        winY = y;
        winW = canvas.w;
        winH = canvas.h;
        if (wantInput != inputOpen || (wantInput && resized)) setInput(wantInput);
        if (!mapped) {
            xcb_map_window(conn, window);
            mapped = true;
        }
        std::vector<uint32_t> opaque;
        const uint32_t* pixels = canvas.px.data();
        if (depth != 32) {
            opaque = canvas.px;
            for (auto& p : opaque) p |= 0xff000000u;
            pixels = opaque.data();
        }
        const uint32_t maxBytes = xcb_get_maximum_request_length(conn) * 4u;
        const int rowBytes = canvas.w * 4;
        const int rowsPerRequest = std::max(1, int((maxBytes > 8192u ? maxBytes - 4096u : 4096u) / uint32_t(rowBytes)));
        for (int row = 0; row < canvas.h; row += rowsPerRequest) {
            const int rows = std::min(rowsPerRequest, canvas.h - row);
            xcb_put_image(conn, XCB_IMAGE_FORMAT_Z_PIXMAP, window, gc, uint16_t(canvas.w), uint16_t(rows), 0, int16_t(row), 0,
                          depth, uint32_t(rows * rowBytes),
                          reinterpret_cast<const uint8_t*>(pixels + size_t(row) * size_t(canvas.w)));
        }
        xcb_flush(conn);
        shown = canvas.px;
    }

    const GpuInfo* gpuByUuid(const std::string& uuid) const {
        if (uuid.empty()) return nullptr;
        for (const auto& g : gpus)
            if (g.uuidString() == uuid) return &g;
        return nullptr;
    }

    uint32_t entryColor(std::string_view id, uint32_t fallback) const {
        for (const auto& e : config.items)
            if (e.id == id) return parseColor(e.color, fallback);
        return fallback;
    }

    std::vector<Cell> gpuCells(const ipc::LayerStatus& st, uint32_t textColor) {
        std::vector<const Card*> used;
        auto add = [&](const Card& c) {
            if (std::find(used.begin(), used.end(), &c) == used.end()) used.push_back(&c);
        };
        auto addPci = [&](const std::string& pci) {
            if (pci.empty()) return;
            for (const auto& c : cards)
                if (c.pci == pci) add(c);
        };
        if (!config.cards.empty()) {
            for (const auto& pci : config.cards) addPci(pci);
        } else {
            if (const auto* g = gpuByUuid(st.gameGpu)) addPci(g->pciAddress);
            if (const auto* g = gpuByUuid(st.frameGenGpu)) addPci(g->pciAddress);
            const bool known = !used.empty();
            for (const auto& c : cards)
                if (c.display || !known) add(c);
        }
        std::vector<Cell> cells;
        for (const auto* g : used) {
            const GpuSample s = metrics.gpu(g->pci, g->nvidia);
            Cell cell;
            cell.label = g->name;
            auto part = [&](std::string_view id, const std::string& text) {
                if (!cell.value.empty()) cell.value.back().text += "   ";
                cell.value.push_back({text, entryColor(id, textColor)});
            };
            if (config.shows("gpu_load") && s.hasLoad) part("gpu_load", fmt("%d%%", s.load));
            if (config.shows("gpu_temp") && s.hasTemperature) part("gpu_temp", fmt("%d\xc2\xb0""C", s.temperature));
            if (config.shows("gpu_vram") && s.hasMemory) part("gpu_vram", fmt("%.1f/%.1f GiB", s.usedGiB, s.totalGiB));
            if (cell.value.empty()) cell.value.push_back({"n/a", textColor});
            cells.push_back(std::move(cell));
        }
        return cells;
    }

    std::vector<Cell> cells(const ipc::LayerStatus& st, uint32_t textColor) {
        std::vector<Cell> out;
        bool gpuDone = false;
        const double shownFps = st.outputFps > 0 ? st.outputFps : st.fps;
        for (const auto& e : config.items) {
            const std::string& id = e.id;
            std::string label, value;
            if (id == "fps") { label = "FPS"; value = fmt("%.0f", shownFps); }
            else if (id == "game_fps") { label = "Game"; value = fmt("%.0f", st.fps); }
            else if (id == "multiplier") { label = "Multiplier"; value = st.fps > 0 ? fmt("%.1fx", shownFps / st.fps) : "n/a"; }
            else if (id == "frame_time") { label = "Frame"; value = shownFps > 0 ? fmt("%.1f ms", 1000.0 / shownFps) : "n/a"; }
            else if (id == "latency") { label = "Latency"; value = st.latencyMs > 0 ? fmt("%.0f ms", st.latencyMs) : "n/a"; }
            else if (id == "jitter") { label = "Pacing"; value = fmt("%.2f ms", st.jitterMs); }
            else if (id == "even") { label = "On time"; value = st.evenShare > 0 ? fmt("%.0f%%", st.evenShare * 100.0) : "n/a"; }
            else if (id == "cpu_load") { label = "CPU"; value = fmt("%d%%", metrics.cpuLoad()); }
            else if (id == "ram") { label = "RAM"; value = fmt("%.1f/%.1f GiB", metrics.ramUsedGiB(), metrics.ramTotalGiB()); }
            else if (id == "resolution") { label = "Size"; value = fmt("%ux%u", st.width, st.height); }
            else if (id == "profile") { label = "Profile"; value = st.profile.empty() ? "none" : st.profile; }
            else if (id == "clock") {
                const std::time_t t = std::time(nullptr);
                std::tm tm{};
                localtime_r(&t, &tm);
                label = "Time";
                value = fmt("%02d:%02d", tm.tm_hour, tm.tm_min);
            } else if (id == "text") {
                if (config.customText.empty()) continue;
                value = config.customText;
            } else if (id == "gpu_load" || id == "gpu_temp" || id == "gpu_vram") {
                if (!gpuDone) {
                    gpuDone = true;
                    for (auto& c : gpuCells(st, textColor)) out.push_back(std::move(c));
                }
                continue;
            } else {
                continue;
            }
            if (!e.label.empty()) label = e.label;
            out.push_back({label, {{value, parseColor(e.color, textColor)}}});
        }
        return out;
    }

    static float valueWidth(Font& font, const Cell& c) {
        float w = 0;
        for (const auto& s : c.value) w += textWidth(font, s.text);
        return w;
    }

    void refresh() {
        tryLock();
        const bool wanted = config.enabled || preview || editing;
        if (!haveLock || !wanted || config.items.empty()) {
            hide();
            return;
        }
        loadFonts();
        if (!labelFont.ok) {
            hide();
            return;
        }
        const auto now = Clock::now();
        if (now - lastMetrics >= std::chrono::milliseconds(900)) {
            metrics.sample();
            lastMetrics = now;
        }
        if (cards.empty() || now - lastCards >= std::chrono::seconds(5)) {
            cards = knownCards(gpus);
            lastCards = now;
        }

        std::optional<ipc::LayerStatus> status;
        if (drag == Drag::None) {
            const auto active = activeWindowX11();
            int rx = 0, ry = 0, rw = screen->width_in_pixels, rh = screen->height_in_pixels;
            auto useWindow = [&] {
                if (active && active->width > 0 && active->height > 0) {
                    rx = active->x;
                    ry = active->y;
                    rw = active->width;
                    rh = active->height;
                }
            };
            const std::time_t wall = std::time(nullptr);
            if (active)
                if (auto st = ipc::findHookable(active->pid); st && st->active && wall - st->updated < 15) {
                    status = st;
                    useWindow();
                }
            if (!status && !config.onlyWhenFocused)
                for (auto& st : ipc::listLayers())
                    if (st.active && wall - st.updated < 15 && (!status || st.updated > status->updated)) status = st;
            if (!status && (preview || editing)) useWindow();
            if (status || preview || editing) {
                areaX = rx;
                areaY = ry;
                areaW = rw;
                areaH = rh;
            }
        }
        if (!status && (preview || editing)) {
            ipc::LayerStatus sample;
            sample.active = true;
            sample.profile = "Default";
            sample.width = 1920;
            sample.height = 1080;
            sample.fps = 60;
            sample.outputFps = 120;
            sample.latencyMs = 18;
            sample.jitterMs = 0.12;
            sample.evenShare = 0.97;
            status = sample;
        }
        if (!status) {
            hide();
            return;
        }

        const uint32_t textColor = parseColor(config.textColor, 0xe6f0ff);
        const uint32_t labelColor = parseColor(config.labelColor, 0x22d3ee);
        const uint32_t background = parseColor(config.backgroundColor, 0x0a1222);
        const uint32_t borderColor = parseColor(config.borderColor, 0x22d3ee);
        const std::vector<Cell> all = cells(*status, textColor);
        if (all.empty()) {
            hide();
            return;
        }

        const int size = std::clamp(config.textSize, 8, 96);
        const bool above = config.labels == "above";
        const bool hidden = config.labels == "hidden";
        const int columns = std::clamp(config.columns, 1, int(all.size()));
        const int rowCount = (int(all.size()) + columns - 1) / columns;
        const int gap = std::max(6, size * 5 / 8);
        const int columnGap = std::max(10, size * 3 / 2);
        const int valueLine = valueFont.ascent + valueFont.descent;
        const int smallLine = smallFont.ascent + smallFont.descent;
        const int cellH = above ? smallLine + valueLine : std::max(valueLine, labelFont.ascent + labelFont.descent);
        std::vector<float> labelW(size_t(columns), 0.0f), valueW(size_t(columns), 0.0f), columnW(size_t(columns), 0.0f);
        for (size_t i = 0; i < all.size(); ++i) {
            const size_t c = i % size_t(columns);
            const Cell& cell = all[i];
            const float vw = valueWidth(valueFont, cell);
            if (hidden || cell.label.empty()) {
                columnW[c] = std::max(columnW[c], vw);
            } else if (above) {
                columnW[c] = std::max({columnW[c], vw, textWidth(smallFont, cell.label)});
            } else {
                labelW[c] = std::max(labelW[c], textWidth(labelFont, cell.label));
                valueW[c] = std::max(valueW[c], vw);
            }
        }
        float totalW = 0;
        for (size_t c = 0; c < size_t(columns); ++c) {
            if (labelW[c] > 0) columnW[c] = std::max(columnW[c], labelW[c] + float(gap) + valueW[c]);
            totalW += columnW[c];
        }
        totalW += float(columnGap * (columns - 1));

        const int pad = std::clamp(config.padding, 0, 80) + std::clamp(config.borderWidth, 0, 12);
        const int spacing = std::clamp(config.spacing, 0, 60);
        const std::string editHint = "Drag to move.  Scroll or drag the corner to resize.  Right-click when done.";
        const int hintH = editing ? smallLine + spacing + 4 : 0;
        const float hintW = editing ? textWidth(smallFont, editHint) : 0.0f;
        Canvas canvas;
        canvas.reset(int(std::ceil(std::max(totalW, hintW))) + pad * 2,
                     rowCount * cellH + (rowCount - 1) * spacing + pad * 2 + hintH);

        const float radius = std::min(float(std::clamp(config.radius, 0, 80)), float(std::min(canvas.w, canvas.h)) / 2.0f);
        const float border = float(editing ? std::max(2, config.borderWidth) : config.borderWidth);
        const uint32_t edge = editing ? 0xfbbf24u : borderColor;
        const float opacity = float(std::clamp(config.opacity, 0.0, 1.0));
        for (int y = 0; y < canvas.h; ++y)
            for (int x = 0; x < canvas.w; ++x) {
                const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                const auto cover = [&](float inset) {
                    const float r = std::max(0.0f, radius - inset);
                    const float cx = std::max({inset + r - px, px - (float(canvas.w) - inset - r), 0.0f});
                    const float cy = std::max({inset + r - py, py - (float(canvas.h) - inset - r), 0.0f});
                    if (px < inset || py < inset || px > float(canvas.w) - inset || py > float(canvas.h) - inset) return 0.0f;
                    return std::clamp(r - std::sqrt(cx * cx + cy * cy) + 0.5f, 0.0f, 1.0f);
                };
                const float outer = cover(0.0f);
                if (outer <= 0) continue;
                const float inner = border > 0 ? cover(border) : outer;
                canvas.blend(x, y, background, opacity * inner);
                if (border > 0) canvas.blend(x, y, edge, outer - inner);
            }

        auto draw = [&](Font& font, float x, int baseline, const std::string& text, uint32_t color) {
            if (config.shadow) canvas.text(font, x + 1, baseline + 1, text, 0x000000, 0.6f);
            return canvas.text(font, x, baseline, text, color);
        };
        float columnX = float(pad);
        for (int c = 0; c < columns; ++c) {
            for (int r = 0; r < rowCount; ++r) {
                const size_t i = size_t(r) * size_t(columns) + size_t(c);
                if (i >= all.size()) break;
                const Cell& cell = all[i];
                const int top = pad + r * (cellH + spacing);
                float x = columnX;
                int baseline = top + (cellH - valueLine) / 2 + valueFont.ascent;
                if (!hidden && !cell.label.empty()) {
                    if (above) {
                        draw(smallFont, x, top + smallFont.ascent, cell.label, labelColor);
                        baseline = top + smallLine + valueFont.ascent;
                    } else {
                        draw(labelFont, x, top + (cellH - labelFont.ascent - labelFont.descent) / 2 + labelFont.ascent, cell.label,
                             labelColor);
                        x += labelW[size_t(c)] + float(gap);
                    }
                } else if (above) {
                    baseline = top + smallLine + valueFont.ascent;
                }
                for (const auto& s : cell.value) x = draw(valueFont, x, baseline, s.text, s.color);
            }
            columnX += columnW[size_t(c)] + float(columnGap);
        }
        if (editing) {
            draw(smallFont, float(pad), canvas.h - pad - smallFont.descent, editHint, 0xfbbf24);
            const int grip = std::max(18, size);
            for (int k = 4; k < grip; k += 4)
                for (int t = 0; t < k; ++t) canvas.blend(canvas.w - 3 - t, canvas.h - 3 - (k - t), 0xfbbf24, 0.9f);
        }

        if (const char* dump = std::getenv("LIQUIDFRAMES_OVERLAY_DUMP"); dump && *dump) {
            std::vector<uint8_t> rgba(canvas.px.size() * 4);
            for (size_t i = 0; i < canvas.px.size(); ++i) {
                const uint32_t p = canvas.px[i];
                const uint32_t a = p >> 24;
                const auto over = [a](uint32_t v, uint32_t backdrop) { return uint8_t(std::min(255u, v + backdrop * (255u - a) / 255u)); };
                rgba[i * 4] = over((p >> 16) & 255, 58);
                rgba[i * 4 + 1] = over((p >> 8) & 255, 84);
                rgba[i * 4 + 2] = over(p & 255, 76);
                rgba[i * 4 + 3] = 255;
            }
            writePng(dump, uint32_t(canvas.w), uint32_t(canvas.h), rgba);
        }

        int x = winX, y = winY;
        if (drag == Drag::None) {
            x = areaX + int(std::lround(config.x * double(std::max(0, areaW - canvas.w))));
            y = areaY + int(std::lround(config.y * double(std::max(0, areaH - canvas.h))));
        }
        x = std::clamp(x, 0, std::max(0, int(screen->width_in_pixels) - canvas.w));
        y = std::clamp(y, 0, std::max(0, int(screen->height_in_pixels) - canvas.h));
        show(canvas, x, y);
    }
};

Overlay::Overlay() : d_(std::make_unique<Impl>()) {}
Overlay::~Overlay() = default;

void Overlay::configure(const OverlayConfig& config, const std::vector<GpuInfo>& gpus) {
    const bool hotkeyChanged = !d_->configured || config.hotkey != d_->config.hotkey;
    if (d_->configured && config == d_->config && gpus.size() == d_->gpus.size()) return;
    d_->config = config;
    d_->gpus = gpus;
    d_->cards.clear();
    d_->configured = true;
    d_->dirty = true;
    if (d_->usable() && hotkeyChanged) d_->grab();
}

bool Overlay::tick() {
    if (!d_->usable() || !d_->configured) return false;
    if (xcb_connection_has_error(d_->conn)) return false;
    const bool changed = d_->pollEvents();
    const auto now = Clock::now();
    if (d_->dirty || now - d_->lastRefresh >= std::chrono::milliseconds(500)) {
        d_->lastRefresh = now;
        d_->dirty = false;
        d_->refresh();
    }
    return changed;
}

const OverlayConfig& Overlay::config() const { return d_->config; }
bool Overlay::available() const { return d_->usable() && d_->problem.empty(); }
bool Overlay::showing() const { return d_->mapped; }
const std::string& Overlay::problem() const { return d_->problem; }
const std::string& Overlay::hotkeyProblem() const { return d_->hotkeyProblem; }

void Overlay::setPreview(bool on) {
    if (d_->preview == on) return;
    d_->preview = on;
    d_->dirty = true;
}
bool Overlay::preview() const { return d_->preview; }

void Overlay::setEditing(bool on) {
    if (d_->editing == on) return;
    d_->editing = on;
    d_->drag = Impl::Drag::None;
    d_->dirty = true;
}
bool Overlay::editing() const { return d_->editing; }

}
