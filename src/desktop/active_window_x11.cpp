// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "desktop/active_window.hpp"

#include <xcb/res.h>
#include <xcb/xcb.h>

#include <cstdlib>
#include <cstring>
#include <memory>

namespace liquidframes {

namespace {

xcb_atom_t atom(xcb_connection_t* c, const char* name) {
    auto cookie = xcb_intern_atom(c, 0, uint16_t(std::strlen(name)), name);
    std::unique_ptr<xcb_intern_atom_reply_t, decltype(&std::free)> r(xcb_intern_atom_reply(c, cookie, nullptr), &std::free);
    return r ? r->atom : xcb_atom_t(XCB_ATOM_NONE);
}

std::string property(xcb_connection_t* c, xcb_window_t w, xcb_atom_t prop, xcb_atom_t type) {
    auto cookie = xcb_get_property(c, 0, w, prop, type, 0, 4096);
    std::unique_ptr<xcb_get_property_reply_t, decltype(&std::free)> r(xcb_get_property_reply(c, cookie, nullptr), &std::free);
    if (!r || xcb_get_property_value_length(r.get()) <= 0) return {};
    return std::string(static_cast<const char*>(xcb_get_property_value(r.get())),
                       size_t(xcb_get_property_value_length(r.get())));
}

int pidFromXRes(xcb_connection_t* c, xcb_window_t w) {
    xcb_res_client_id_spec_t spec{w, XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID};
    auto cookie = xcb_res_query_client_ids(c, 1, &spec);
    std::unique_ptr<xcb_res_query_client_ids_reply_t, decltype(&std::free)> r(
        xcb_res_query_client_ids_reply(c, cookie, nullptr), &std::free);
    if (!r) return 0;
    for (auto it = xcb_res_query_client_ids_ids_iterator(r.get()); it.rem; xcb_res_client_id_value_next(&it))
        if ((it.data->spec.mask & XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID) &&
            xcb_res_client_id_value_value_length(it.data) >= 1)
            return int(*xcb_res_client_id_value_value(it.data));
    return 0;
}

}

std::optional<WindowInfo> activeWindowX11(std::string* error) {
    int screenNum = 0;
    std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> c(xcb_connect(nullptr, &screenNum), &xcb_disconnect);
    if (!c || xcb_connection_has_error(c.get())) {
        if (error) *error = "no X server";
        return std::nullopt;
    }
    const xcb_setup_t* setup = xcb_get_setup(c.get());
    auto it = xcb_setup_roots_iterator(setup);
    for (int i = 0; i < screenNum && it.rem; ++i) xcb_screen_next(&it);
    if (!it.rem) {
        if (error) *error = "no X screen";
        return std::nullopt;
    }
    const xcb_window_t root = it.data->root;

    const auto active = property(c.get(), root, atom(c.get(), "_NET_ACTIVE_WINDOW"), XCB_ATOM_WINDOW);
    if (active.size() < 4) {
        if (error) *error = "the window manager does not report an active X11 window";
        return std::nullopt;
    }
    xcb_window_t win;
    std::memcpy(&win, active.data(), 4);
    if (win == 0) {
        if (error) *error = "no X11 window has focus (a Wayland window may be active)";
        return std::nullopt;
    }

    WindowInfo info;
    info.source = "x11";
    const auto pid = property(c.get(), win, atom(c.get(), "_NET_WM_PID"), XCB_ATOM_CARDINAL);
    if (pid.size() >= 4) {
        uint32_t p;
        std::memcpy(&p, pid.data(), 4);
        info.pid = int(p);
    }
    info.title = property(c.get(), win, atom(c.get(), "_NET_WM_NAME"), atom(c.get(), "UTF8_STRING"));
    if (info.title.empty()) info.title = property(c.get(), win, XCB_ATOM_WM_NAME, XCB_ATOM_STRING);
    const auto cls = property(c.get(), win, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING);
    if (!cls.empty()) {
        const auto zero = cls.find('\0');
        info.windowClass = zero == std::string::npos ? cls : cls.substr(zero + 1);
        while (!info.windowClass.empty() && info.windowClass.back() == '\0') info.windowClass.pop_back();
    }
    if (info.pid <= 0) info.pid = pidFromXRes(c.get(), win);
    if (info.pid <= 0) {
        if (error) *error = "cannot tell which process owns the focused window \"" + info.title + "\"";
        return std::nullopt;
    }
    if (auto* g = xcb_get_geometry_reply(c.get(), xcb_get_geometry(c.get(), win), nullptr)) {
        if (auto* t = xcb_translate_coordinates_reply(c.get(), xcb_translate_coordinates(c.get(), win, root, 0, 0), nullptr)) {
            info.x = t->dst_x;
            info.y = t->dst_y;
            info.width = g->width;
            info.height = g->height;
            free(t);
        }
        free(g);
    }
    return info;
}

int setFullscreenX11(int pid, bool on, std::string* error) {
    int screenNum = 0;
    std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> c(xcb_connect(nullptr, &screenNum), &xcb_disconnect);
    if (!c || xcb_connection_has_error(c.get())) {
        if (error) *error = "no X server";
        return 0;
    }
    auto it = xcb_setup_roots_iterator(xcb_get_setup(c.get()));
    for (int i = 0; i < screenNum && it.rem; ++i) xcb_screen_next(&it);
    const xcb_window_t root = it.data->root;
    const auto list = property(c.get(), root, atom(c.get(), "_NET_CLIENT_LIST"), XCB_ATOM_WINDOW);
    const xcb_atom_t wmState = atom(c.get(), "_NET_WM_STATE"), full = atom(c.get(), "_NET_WM_STATE_FULLSCREEN");
    const xcb_atom_t wmPid = atom(c.get(), "_NET_WM_PID");
    int changed = 0;
    for (size_t off = 0; off + 4 <= list.size(); off += 4) {
        xcb_window_t w;
        std::memcpy(&w, list.data() + off, 4);
        int owner = 0;
        const auto p = property(c.get(), w, wmPid, XCB_ATOM_CARDINAL);
        if (p.size() >= 4) {
            uint32_t v;
            std::memcpy(&v, p.data(), 4);
            owner = int(v);
        }
        if (owner <= 0) owner = pidFromXRes(c.get(), w);
        if (owner != pid) continue;
        xcb_client_message_event_t ev{};
        ev.response_type = XCB_CLIENT_MESSAGE;
        ev.format = 32;
        ev.window = w;
        ev.type = wmState;
        ev.data.data32[0] = on ? 1 : 0;
        ev.data.data32[1] = full;
        ev.data.data32[3] = 1;
        xcb_send_event(c.get(), 0, root, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                       reinterpret_cast<const char*>(&ev));
        ++changed;
    }
    xcb_flush(c.get());
    if (!changed && error) *error = "no X11 window belongs to that process";
    return changed;
}

}
