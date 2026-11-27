# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

add_library(liquidframes-framegen STATIC host_bridge.cpp presenter.cpp)
target_include_directories(liquidframes-framegen PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(liquidframes-framegen PRIVATE VK_NO_PROTOTYPES)
target_link_libraries(liquidframes-framegen PUBLIC SyluxiumMotion::Motion liquidframes-common Vulkan::Headers ${CMAKE_DL_LIBS})
