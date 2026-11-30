// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "gpu/vulkan_loader.hpp"

#include <dlfcn.h>

#include <mutex>

#define LIQUIDFRAMES_VK_DEFINE(name) PFN_##name name = nullptr;
LIQUIDFRAMES_VK_FUNCTIONS(LIQUIDFRAMES_VK_DEFINE)
#undef LIQUIDFRAMES_VK_DEFINE

namespace liquidframes {

namespace {
void* g_library = nullptr;
bool g_loaded = false;
std::string g_error;
std::once_flag g_once;
}

bool loadVulkan(std::string* error) {
    std::call_once(g_once, [] {
        g_library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!g_library) g_library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!g_library) {
            g_error = "Vulkan isn't installed (libvulkan.so.1 was not found)";
            return;
        }
        const char* missing = nullptr;
#define LIQUIDFRAMES_VK_LOAD(name) \
    name = reinterpret_cast<PFN_##name>(dlsym(g_library, #name)); \
    if (!name && !missing) missing = #name;
        LIQUIDFRAMES_VK_FUNCTIONS(LIQUIDFRAMES_VK_LOAD)
#undef LIQUIDFRAMES_VK_LOAD
        if (missing) {
            g_error = std::string("the installed Vulkan loader is too old (it has no ") + missing + ")";
            return;
        }
        g_loaded = true;
    });
    if (!g_loaded && error) *error = g_error;
    return g_loaded;
}

void* vulkanSymbol(const char* name) { return g_library ? dlsym(g_library, name) : nullptr; }

}
