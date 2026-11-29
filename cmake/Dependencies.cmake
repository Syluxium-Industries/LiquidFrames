# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

include(FetchContent)

find_package(VulkanHeaders 1.4.335 CONFIG QUIET)
if(NOT TARGET Vulkan::Headers)
    message(STATUS "Vulkan headers 1.4.335 or newer not installed, fetching Vulkan-Headers v1.4.363")
    FetchContent_Declare(VulkanHeaders
        GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
        GIT_TAG v1.4.363
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(VulkanHeaders)
endif()

find_library(LIQUIDFRAMES_VULKAN_LOADER NAMES vulkan libvulkan.so.1 REQUIRED)

FetchContent_Declare(toml11
    GIT_REPOSITORY https://github.com/ToruNiina/toml11.git
    GIT_TAG v4.4.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(toml11)
