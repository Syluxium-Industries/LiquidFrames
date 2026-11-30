# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

add_library(liquidframes-gpu STATIC gpu.cpp pci.cpp report.cpp vulkan_loader.cpp)
target_include_directories(liquidframes-gpu PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(liquidframes-gpu PUBLIC Vulkan::Headers liquidframes-common PRIVATE ${CMAKE_DL_LIBS})
target_compile_definitions(liquidframes-gpu PUBLIC VK_NO_PROTOTYPES)
