# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

add_library(liquidframes-gpu STATIC gpu.cpp report.cpp)
target_include_directories(liquidframes-gpu PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(liquidframes-gpu PUBLIC Vulkan::Headers liquidframes-common PRIVATE ${LIQUIDFRAMES_VULKAN_LOADER})
