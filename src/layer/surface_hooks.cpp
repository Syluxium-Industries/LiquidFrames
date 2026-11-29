// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "layer/surface_hooks.hpp"

#include <X11/Xlib.h>
#include <wayland-client-core.h>
#include <xcb/xcb.h>
#define VK_USE_PLATFORM_XCB_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan_wayland.h>
#include <vulkan/vulkan_xcb.h>
#include <vulkan/vulkan_xlib.h>

#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <unordered_map>

namespace liquidframes::layer {

namespace {

NextInstanceProc g_next = nullptr;
std::mutex g_lock;
std::unordered_map<VkSurfaceKHR, fg::NativeWindow>& windows() {
    static auto* m = new std::unordered_map<VkSurfaceKHR, fg::NativeWindow>;
    return *m;
}

template <typename T>
T next(VkInstance instance, const char* name) {
    return g_next ? reinterpret_cast<T>(g_next(instance, name)) : nullptr;
}

void remember(VkSurfaceKHR surface, const fg::NativeWindow& w) {
    std::lock_guard l(g_lock);
    windows()[surface] = w;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateXcbSurfaceKHR(VkInstance instance, const VkXcbSurfaceCreateInfoKHR* ci,
                                                   const VkAllocationCallbacks* alloc, VkSurfaceKHR* out) {
    auto fn = next<PFN_vkCreateXcbSurfaceKHR>(instance, "vkCreateXcbSurfaceKHR");
    if (!fn) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const VkResult r = fn(instance, ci, alloc, out);
    if (r == VK_SUCCESS) {
        fg::NativeWindow w;
        w.platform = fg::NativeWindow::Platform::Xcb;
        w.display = ci->connection;
        w.window = ci->window;
        remember(*out, w);
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateXlibSurfaceKHR(VkInstance instance, const VkXlibSurfaceCreateInfoKHR* ci,
                                                    const VkAllocationCallbacks* alloc, VkSurfaceKHR* out) {
    auto fn = next<PFN_vkCreateXlibSurfaceKHR>(instance, "vkCreateXlibSurfaceKHR");
    if (!fn) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const VkResult r = fn(instance, ci, alloc, out);
    if (r == VK_SUCCESS) {
        fg::NativeWindow w;
        w.platform = fg::NativeWindow::Platform::Xlib;
        w.display = ci->dpy;
        w.window = ci->window;
        remember(*out, w);
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateWaylandSurfaceKHR(VkInstance instance, const VkWaylandSurfaceCreateInfoKHR* ci,
                                                       const VkAllocationCallbacks* alloc, VkSurfaceKHR* out) {
    auto fn = next<PFN_vkCreateWaylandSurfaceKHR>(instance, "vkCreateWaylandSurfaceKHR");
    if (!fn) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const VkResult r = fn(instance, ci, alloc, out);
    if (r == VK_SUCCESS) {
        fg::NativeWindow w;
        w.platform = fg::NativeWindow::Platform::Wayland;
        w.display = ci->display;
        w.surface = ci->surface;
        remember(*out, w);
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL DestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface,
                                             const VkAllocationCallbacks* alloc) {
    {
        std::lock_guard l(g_lock);
        windows().erase(surface);
    }
    if (auto fn = next<PFN_vkDestroySurfaceKHR>(instance, "vkDestroySurfaceKHR")) fn(instance, surface, alloc);
}

}

void setNextInstanceProc(NextInstanceProc fn) { g_next = fn; }

PFN_vkVoidFunction surfaceHook(const char* name) {
    if (!std::strcmp(name, "vkCreateXcbSurfaceKHR")) return reinterpret_cast<PFN_vkVoidFunction>(CreateXcbSurfaceKHR);
    if (!std::strcmp(name, "vkCreateXlibSurfaceKHR")) return reinterpret_cast<PFN_vkVoidFunction>(CreateXlibSurfaceKHR);
    if (!std::strcmp(name, "vkCreateWaylandSurfaceKHR"))
        return reinterpret_cast<PFN_vkVoidFunction>(CreateWaylandSurfaceKHR);
    if (!std::strcmp(name, "vkDestroySurfaceKHR")) return reinterpret_cast<PFN_vkVoidFunction>(DestroySurfaceKHR);
    return nullptr;
}

std::optional<fg::NativeWindow> windowForSurface(VkSurfaceKHR surface) {
    std::lock_guard l(g_lock);
    auto it = windows().find(surface);
    if (it == windows().end()) return std::nullopt;
    return it->second;
}


namespace {

struct RandrCookie { unsigned int sequence; };
struct RandrResources {
    uint8_t type, pad0;
    uint16_t sequence;
    uint32_t length, timestamp, configTimestamp;
    uint16_t crtcs, outputs, modes, namesLen;
    uint8_t pad1[8];
};
struct RandrMode {
    uint32_t id;
    uint16_t width, height;
    uint32_t dotClock;
    uint16_t hsyncStart, hsyncEnd, htotal, hskew, vsyncStart, vsyncEnd, vtotal, nameLen;
    uint32_t flags;
};
struct RandrCrtc {
    uint8_t type, status;
    uint16_t sequence;
    uint32_t length, timestamp;
    int16_t x, y;
    uint16_t width, height;
    uint32_t mode;
    uint16_t rotation, rotations, outputs, possibleOutputs;
};
static_assert(sizeof(RandrResources) == 32 && sizeof(RandrMode) == 32 && sizeof(RandrCrtc) == 32);

struct XcbCalls {
    decltype(&xcb_connect) connect = nullptr;
    decltype(&xcb_connection_has_error) hasError = nullptr;
    decltype(&xcb_disconnect) disconnect = nullptr;
    decltype(&xcb_get_geometry) getGeometry = nullptr;
    decltype(&xcb_get_geometry_reply) getGeometryReply = nullptr;
    decltype(&xcb_translate_coordinates) translate = nullptr;
    decltype(&xcb_translate_coordinates_reply) translateReply = nullptr;
    RandrCookie (*resources)(xcb_connection_t*, xcb_window_t) = nullptr;
    RandrResources* (*resourcesReply)(xcb_connection_t*, RandrCookie, xcb_generic_error_t**) = nullptr;
    RandrCookie (*crtcInfo)(xcb_connection_t*, uint32_t, uint32_t) = nullptr;
    RandrCrtc* (*crtcInfoReply)(xcb_connection_t*, RandrCookie, xcb_generic_error_t**) = nullptr;
    bool ok = false;
};

const XcbCalls& xcbCalls() {
    static const XcbCalls calls = [] {
        XcbCalls c;
        void* x = dlopen("libxcb.so.1", RTLD_NOW | RTLD_GLOBAL);
        void* r = dlopen("libxcb-randr.so.0", RTLD_NOW);
        if (!x || !r) return c;
        auto get = [](void* lib, const char* name, auto& fn) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name)); };
        get(x, "xcb_connect", c.connect);
        get(x, "xcb_connection_has_error", c.hasError);
        get(x, "xcb_disconnect", c.disconnect);
        get(x, "xcb_get_geometry", c.getGeometry);
        get(x, "xcb_get_geometry_reply", c.getGeometryReply);
        get(x, "xcb_translate_coordinates", c.translate);
        get(x, "xcb_translate_coordinates_reply", c.translateReply);
        get(r, "xcb_randr_get_screen_resources_current", c.resources);
        get(r, "xcb_randr_get_screen_resources_current_reply", c.resourcesReply);
        get(r, "xcb_randr_get_crtc_info", c.crtcInfo);
        get(r, "xcb_randr_get_crtc_info_reply", c.crtcInfoReply);
        c.ok = c.connect && c.hasError && c.disconnect && c.getGeometry && c.getGeometryReply && c.translate && c.translateReply &&
               c.resources && c.resourcesReply && c.crtcInfo && c.crtcInfoReply;
        return c;
    }();
    return calls;
}

}

double windowRefreshPeriod(const fg::NativeWindow& window) {
    if (window.platform != fg::NativeWindow::Platform::Xcb && window.platform != fg::NativeWindow::Platform::Xlib) return 0;
    const XcbCalls& x = xcbCalls();
    if (!x.ok || !window.window) return 0;
    xcb_connection_t* c = x.connect(nullptr, nullptr);
    if (!c) return 0;
    double period = 0;
    if (!x.hasError(c)) {
        const xcb_window_t win = xcb_window_t(window.window);
        if (auto* geo = x.getGeometryReply(c, x.getGeometry(c, win), nullptr)) {
            int cx = geo->width / 2, cy = geo->height / 2;
            if (auto* at = x.translateReply(c, x.translate(c, win, geo->root, 0, 0), nullptr)) {
                cx += at->dst_x;
                cy += at->dst_y;
                std::free(at);
            }
            if (auto* res = x.resourcesReply(c, x.resources(c, geo->root), nullptr)) {
                const auto* crtcs = reinterpret_cast<const uint32_t*>(res + 1);
                const auto* modes = reinterpret_cast<const RandrMode*>(crtcs + res->crtcs + res->outputs);
                double any = 0;
                for (uint16_t i = 0; i < res->crtcs && period == 0; ++i) {
                    auto* info = x.crtcInfoReply(c, x.crtcInfo(c, crtcs[i], res->configTimestamp), nullptr);
                    if (!info) continue;
                    double p = 0;
                    for (uint16_t m = 0; m < res->modes && info->mode; ++m)
                        if (modes[m].id == info->mode && modes[m].dotClock && modes[m].htotal && modes[m].vtotal)
                            p = double(modes[m].htotal) * double(modes[m].vtotal) / double(modes[m].dotClock);
                    if (p > 0.001 && p < 0.1) {
                        if (any == 0) any = p;
                        if (cx >= info->x && cy >= info->y && cx < info->x + info->width && cy < info->y + info->height) period = p;
                    }
                    std::free(info);
                }
                if (period == 0 && res->crtcs == 1) period = any;
                std::free(res);
            }
            std::free(geo);
        }
    }
    x.disconnect(c);
    return period;
}
}
