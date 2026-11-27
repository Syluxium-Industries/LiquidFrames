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

#include <cstring>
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

}
