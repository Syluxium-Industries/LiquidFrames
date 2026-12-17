// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "platform/window.hpp"

#include <unistd.h>

#include "imgui.h"

#include <xcb/xcb.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon-x11.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <stdexcept>

namespace liquidframes::gui {

namespace {

ImGuiKey toImGuiKey(xkb_keysym_t s) {
    switch (s) {
        case XKB_KEY_Tab: case XKB_KEY_ISO_Left_Tab: return ImGuiKey_Tab;
        case XKB_KEY_Left: return ImGuiKey_LeftArrow;
        case XKB_KEY_Right: return ImGuiKey_RightArrow;
        case XKB_KEY_Up: return ImGuiKey_UpArrow;
        case XKB_KEY_Down: return ImGuiKey_DownArrow;
        case XKB_KEY_Page_Up: return ImGuiKey_PageUp;
        case XKB_KEY_Page_Down: return ImGuiKey_PageDown;
        case XKB_KEY_Home: return ImGuiKey_Home;
        case XKB_KEY_End: return ImGuiKey_End;
        case XKB_KEY_Insert: return ImGuiKey_Insert;
        case XKB_KEY_Delete: return ImGuiKey_Delete;
        case XKB_KEY_BackSpace: return ImGuiKey_Backspace;
        case XKB_KEY_space: return ImGuiKey_Space;
        case XKB_KEY_Return: return ImGuiKey_Enter;
        case XKB_KEY_KP_Enter: return ImGuiKey_KeypadEnter;
        case XKB_KEY_Escape: return ImGuiKey_Escape;
        case XKB_KEY_Shift_L: return ImGuiKey_LeftShift;
        case XKB_KEY_Shift_R: return ImGuiKey_RightShift;
        case XKB_KEY_Control_L: return ImGuiKey_LeftCtrl;
        case XKB_KEY_Control_R: return ImGuiKey_RightCtrl;
        case XKB_KEY_Alt_L: return ImGuiKey_LeftAlt;
        case XKB_KEY_Alt_R: return ImGuiKey_RightAlt;
        case XKB_KEY_Super_L: return ImGuiKey_LeftSuper;
        case XKB_KEY_Super_R: return ImGuiKey_RightSuper;
        default: break;
    }
    if (s >= XKB_KEY_a && s <= XKB_KEY_z) return ImGuiKey(ImGuiKey_A + int(s - XKB_KEY_a));
    if (s >= XKB_KEY_A && s <= XKB_KEY_Z) return ImGuiKey(ImGuiKey_A + int(s - XKB_KEY_A));
    if (s >= XKB_KEY_0 && s <= XKB_KEY_9) return ImGuiKey(ImGuiKey_0 + int(s - XKB_KEY_0));
    if (s >= XKB_KEY_F1 && s <= XKB_KEY_F12) return ImGuiKey(ImGuiKey_F1 + int(s - XKB_KEY_F1));
    return ImGuiKey_None;
}

std::vector<uint32_t> dropIcon(int n) {
    std::vector<uint32_t> px(size_t(n) * size_t(n));
    const double k = n / 256.0;
    const double cx = 128 * k, cy = 152 * k, r = 78 * k, tx = 128 * k, ty = 18 * k;
    const double d = cy - ty, al = std::asin(r / d), L = std::sqrt(d * d - r * r);
    const double p1x = tx + L * std::sin(al), p1y = ty + L * std::cos(al), p2x = tx - L * std::sin(al);
    auto inside = [&](double x, double y) {
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) return true;
        if (y < ty || y > p1y) return false;
        const double half = (y - ty) / (p1y - ty) * (p1x - tx);
        return std::abs(x - tx) <= half;
    };
    (void)p2x;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            int cov = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) cov += inside(x + (sx + 0.5) / 4, y + (sy + 0.5) / 4);
            const double t = std::clamp((x / k * 0.45 + y / k * 0.75) / 290.0, 0.0, 1.0);
            const int R = int(0x22 * (1 - t) + 0x10 * t), G = int(0xd3 * (1 - t) + 0xb9 * t), B = int(0xee * (1 - t) + 0x81 * t);
            const uint32_t a = uint32_t(cov * 255 / 16);
            px[size_t(y) * size_t(n) + size_t(x)] = (a << 24) | (uint32_t(R) << 16) | (uint32_t(G) << 8) | uint32_t(B);
        }
    return px;
}

}

uint32_t Window::atom(const char* name) {
    auto c = xcb_intern_atom(conn_, 0, uint16_t(std::strlen(name)), name);
    auto* r = xcb_intern_atom_reply(conn_, c, nullptr);
    const uint32_t a = r ? r->atom : 0;
    free(r);
    return a;
}

Window::Window(const char* title, int width, int height, uint32_t background) : width_(width), height_(height) {
    int screenNum = 0;
    conn_ = xcb_connect(nullptr, &screenNum);
    if (!conn_ || xcb_connection_has_error(conn_)) throw std::runtime_error("can't open the display");
    const xcb_setup_t* setup = xcb_get_setup(conn_);
    auto it = xcb_setup_roots_iterator(setup);
    for (int i = 0; i < screenNum; ++i) xcb_screen_next(&it);
    xcb_screen_t* screen = it.data;
    root_ = screen->root;

    readDpi();
    width_ = int(std::lround(width * scale_));
    height_ = int(std::lround(height * scale_));

    window_ = xcb_generate_id(conn_);
    const uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
    const uint32_t values[] = {background,
                               XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_KEY_PRESS |
                                   XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
                                   XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_FOCUS_CHANGE | XCB_EVENT_MASK_LEAVE_WINDOW |
                                   XCB_EVENT_MASK_PROPERTY_CHANGE};
    xcb_create_window(conn_, XCB_COPY_FROM_PARENT, window_, root_, 0, 0, uint16_t(width_), uint16_t(height_), 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, mask, values);

    const uint32_t utf8 = atom("UTF8_STRING");
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, window_, atom("_NET_WM_NAME"), utf8, 8, uint32_t(std::strlen(title)), title);
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, window_, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
                        uint32_t(std::strlen(title)), title);
    const char wmClass[] = "liquidframes\0LiquidFrames";
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, window_, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, sizeof wmClass, wmClass);
    uint32_t hints[18] = {};
    hints[0] = 16;
    hints[5] = uint32_t(std::lround(960 * scale_));
    hints[6] = uint32_t(std::lround(640 * scale_));
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, window_, XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 32, 18, hints);
    wmProtocols_ = atom("WM_PROTOCOLS");
    wmDelete_ = atom("WM_DELETE_WINDOW");
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, window_, wmProtocols_, XCB_ATOM_ATOM, 32, 1, &wmDelete_);
    const uint32_t pid = uint32_t(getpid());
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, window_, atom("_NET_WM_PID"), XCB_ATOM_CARDINAL, 32, 1, &pid);
    clipboardAtom_ = atom("CLIPBOARD");
    utf8Atom_ = utf8;
    targetsAtom_ = atom("TARGETS");
    propAtom_ = atom("LIQUIDFRAMES_CLIP");
    setIcon();

    xkbCtx_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (xkbCtx_ && xkb_x11_setup_xkb_extension(conn_, XKB_X11_MIN_MAJOR_XKB_VERSION, XKB_X11_MIN_MINOR_XKB_VERSION,
                                               XKB_X11_SETUP_XKB_EXTENSION_NO_FLAGS, nullptr, nullptr, nullptr, nullptr)) {
        const int32_t dev = xkb_x11_get_core_keyboard_device_id(conn_);
        keymap_ = xkb_x11_keymap_new_from_device(xkbCtx_, conn_, dev, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (keymap_) xkbState_ = xkb_x11_state_new_from_device(keymap_, conn_, dev);
    }

    cursorFont_ = xcb_generate_id(conn_);
    xcb_open_font(conn_, cursorFont_, 6, "cursor");
    const uint16_t glyphs[8] = {68, 152, 52, 116, 108, 12, 14, 60};
    for (int i = 0; i < 8; ++i) {
        cursors_[i] = xcb_generate_id(conn_);
        xcb_create_glyph_cursor(conn_, cursors_[i], cursorFont_, cursorFont_, glyphs[i], uint16_t(glyphs[i] + 1), 0, 0, 0,
                                0xffff, 0xffff, 0xffff);
    }
    xcb_flush(conn_);
}

Window::~Window() {
    if (xkbState_) xkb_state_unref(xkbState_);
    if (keymap_) xkb_keymap_unref(keymap_);
    if (xkbCtx_) xkb_context_unref(xkbCtx_);
    if (conn_) {
        for (auto c : cursors_) if (c) xcb_free_cursor(conn_, c);
        if (cursorFont_) xcb_close_font(conn_, cursorFont_);
        if (window_) xcb_destroy_window(conn_, window_);
        xcb_disconnect(conn_);
    }
}

void Window::readDpi() {
    auto c = xcb_get_property(conn_, 0, root_, XCB_ATOM_RESOURCE_MANAGER, XCB_ATOM_STRING, 0, 1 << 16);
    auto* r = xcb_get_property_reply(conn_, c, nullptr);
    if (r) {
        const std::string res(static_cast<const char*>(xcb_get_property_value(r)), size_t(xcb_get_property_value_length(r)));
        const size_t k = res.find("Xft.dpi:");
        if (k != std::string::npos) {
            const double dpi = std::atof(res.c_str() + k + 8);
            if (dpi > 0) scale_ = float(std::clamp(dpi / 96.0, 1.0, 3.0));
        }
        free(r);
    }
}

void Window::setIcon() {
    std::vector<uint32_t> data;
    for (int n : {32, 64, 128}) {
        data.push_back(uint32_t(n));
        data.push_back(uint32_t(n));
        auto px = dropIcon(n);
        data.insert(data.end(), px.begin(), px.end());
    }
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, window_, atom("_NET_WM_ICON"), XCB_ATOM_CARDINAL, 32,
                        uint32_t(data.size()), data.data());
}

void Window::show() {
    xcb_map_window(conn_, window_);
    xcb_flush(conn_);
}

bool Window::wait(int ms) {
    pollfd pf{xcb_get_file_descriptor(conn_), POLLIN, 0};
    return poll(&pf, 1, ms) > 0;
}

bool Window::pump() {
    while (xcb_generic_event_t* e = xcb_poll_for_event(conn_)) {
        handle(e);
        free(e);
    }
    if (xcb_connection_has_error(conn_)) open_ = false;
    return open_;
}

void Window::handle(void* ev) {
    auto* e = static_cast<xcb_generic_event_t*>(ev);
    ImGuiIO& io = ImGui::GetIO();
    auto mods = [&](uint16_t state) {
        io.AddKeyEvent(ImGuiMod_Shift, state & XCB_MOD_MASK_SHIFT);
        io.AddKeyEvent(ImGuiMod_Ctrl, state & XCB_MOD_MASK_CONTROL);
        io.AddKeyEvent(ImGuiMod_Alt, state & XCB_MOD_MASK_1);
        io.AddKeyEvent(ImGuiMod_Super, state & XCB_MOD_MASK_4);
    };
    switch (e->response_type & 0x7f) {
        case XCB_EXPOSE: dirty_ = true; break;
        case XCB_CONFIGURE_NOTIFY: {
            auto* c = reinterpret_cast<xcb_configure_notify_event_t*>(e);
            if (c->width != width_ || c->height != height_) {
                width_ = c->width;
                height_ = c->height;
                dirty_ = true;
            }
            break;
        }
        case XCB_CLIENT_MESSAGE: {
            auto* c = reinterpret_cast<xcb_client_message_event_t*>(e);
            if (c->type == wmProtocols_ && c->data.data32[0] == wmDelete_) open_ = false;
            break;
        }
        case XCB_FOCUS_IN: focused_ = true; io.AddFocusEvent(true); dirty_ = true; break;
        case XCB_FOCUS_OUT: focused_ = false; io.AddFocusEvent(false); dirty_ = true; break;
        case XCB_MOTION_NOTIFY: {
            auto* m = reinterpret_cast<xcb_motion_notify_event_t*>(e);
            io.AddMousePosEvent(m->event_x, m->event_y);
            dirty_ = true;
            break;
        }
        case XCB_LEAVE_NOTIFY: io.AddMousePosEvent(-FLT_MAX, -FLT_MAX); dirty_ = true; break;
        case XCB_BUTTON_PRESS:
        case XCB_BUTTON_RELEASE: {
            auto* b = reinterpret_cast<xcb_button_press_event_t*>(e);
            const bool down = (e->response_type & 0x7f) == XCB_BUTTON_PRESS;
            mods(b->state);
            io.AddMousePosEvent(b->event_x, b->event_y);
            switch (b->detail) {
                case 1: io.AddMouseButtonEvent(0, down); break;
                case 2: io.AddMouseButtonEvent(2, down); break;
                case 3: io.AddMouseButtonEvent(1, down); break;
                case 4: if (down) io.AddMouseWheelEvent(0, 1); break;
                case 5: if (down) io.AddMouseWheelEvent(0, -1); break;
                case 6: if (down) io.AddMouseWheelEvent(1, 0); break;
                case 7: if (down) io.AddMouseWheelEvent(-1, 0); break;
                default: break;
            }
            dirty_ = true;
            break;
        }
        case XCB_KEY_PRESS:
        case XCB_KEY_RELEASE: {
            auto* k = reinterpret_cast<xcb_key_press_event_t*>(e);
            const bool down = (e->response_type & 0x7f) == XCB_KEY_PRESS;
            mods(k->state);
            if (xkbState_) {
                const xkb_keysym_t sym = xkb_state_key_get_one_sym(xkbState_, k->detail);
                const ImGuiKey key = toImGuiKey(sym);
                if (key != ImGuiKey_None) io.AddKeyEvent(key, down);
                if (down && !(k->state & XCB_MOD_MASK_CONTROL)) {
                    char utf8[16] = {};
                    xkb_state_key_get_utf8(xkbState_, k->detail, utf8, sizeof utf8);
                    if (static_cast<unsigned char>(utf8[0]) >= 0x20 && utf8[0] != 0x7f) io.AddInputCharactersUTF8(utf8);
                }
                xkb_state_update_key(xkbState_, k->detail, down ? XKB_KEY_DOWN : XKB_KEY_UP);
            }
            dirty_ = true;
            break;
        }
        case XCB_SELECTION_REQUEST: serveSelection(e); break;
        case XCB_SELECTION_CLEAR: clipOwned_.clear(); break;
        default: break;
    }
}

void Window::updateCursor() {
    const int shape = ImGui::GetIO().MouseDrawCursor ? -1 : ImGui::GetMouseCursor();
    if (shape == cursorShape_) return;
    cursorShape_ = shape;
    const uint32_t c = shape >= 0 && shape < 8 ? cursors_[shape] : cursors_[0];
    xcb_change_window_attributes(conn_, window_, XCB_CW_CURSOR, &c);
    xcb_flush(conn_);
}

void Window::setClipboard(const std::string& text) {
    clipOwned_ = text;
    xcb_set_selection_owner(conn_, window_, clipboardAtom_, XCB_CURRENT_TIME);
    xcb_flush(conn_);
}

void Window::serveSelection(void* request) {
    auto* r = static_cast<xcb_selection_request_event_t*>(request);
    xcb_selection_notify_event_t n{};
    n.response_type = XCB_SELECTION_NOTIFY;
    n.time = r->time;
    n.requestor = r->requestor;
    n.selection = r->selection;
    n.target = r->target;
    n.property = XCB_NONE;
    if (r->target == targetsAtom_) {
        const uint32_t targets[] = {targetsAtom_, utf8Atom_, XCB_ATOM_STRING};
        xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, r->requestor, r->property, XCB_ATOM_ATOM, 32, 3, targets);
        n.property = r->property;
    } else if (r->target == utf8Atom_ || r->target == XCB_ATOM_STRING) {
        xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, r->requestor, r->property, r->target, 8,
                            uint32_t(clipOwned_.size()), clipOwned_.data());
        n.property = r->property;
    }
    xcb_send_event(conn_, 0, r->requestor, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char*>(&n));
    xcb_flush(conn_);
}

const char* Window::clipboard() {
    auto oc = xcb_get_selection_owner(conn_, clipboardAtom_);
    auto* owner = xcb_get_selection_owner_reply(conn_, oc, nullptr);
    const bool mine = owner && owner->owner == window_;
    const bool none = !owner || owner->owner == XCB_NONE;
    free(owner);
    if (mine) return clipOwned_.c_str();
    clipRead_.clear();
    if (none) return clipRead_.c_str();
    xcb_convert_selection(conn_, window_, clipboardAtom_, utf8Atom_, propAtom_, XCB_CURRENT_TIME);
    xcb_flush(conn_);
    for (int i = 0; i < 20; ++i) {
        if (!wait(25)) continue;
        while (xcb_generic_event_t* e = xcb_poll_for_event(conn_)) {
            if ((e->response_type & 0x7f) == XCB_SELECTION_NOTIFY) {
                auto* n = reinterpret_cast<xcb_selection_notify_event_t*>(e);
                if (n->property != XCB_NONE) {
                    auto c = xcb_get_property(conn_, 1, window_, propAtom_, XCB_GET_PROPERTY_TYPE_ANY, 0, 1 << 20);
                    if (auto* r = xcb_get_property_reply(conn_, c, nullptr)) {
                        clipRead_.assign(static_cast<const char*>(xcb_get_property_value(r)),
                                         size_t(xcb_get_property_value_length(r)));
                        free(r);
                    }
                }
                free(e);
                return clipRead_.c_str();
            }
            handle(e);
            free(e);
        }
    }
    return clipRead_.c_str();
}

}
