# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

add_library(liquidframes-common STATIC
    paths.cpp
   
   
    config.cpp reported_gpu.cpp
    layer_install.cpp
    processes.cpp
   
    hook_ipc.cpp
    png.cpp)

target_include_directories(liquidframes-common PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(liquidframes-common PRIVATE toml11::toml11)
target_compile_definitions(liquidframes-common PUBLIC
    LIQUIDFRAMES_VERSION="${PROJECT_VERSION}"
    LIQUIDFRAMES_EDITION="${LIQUIDFRAMES_EDITION}"
    LIQUIDFRAMES_LABEL="${LIQUIDFRAMES_LABEL}"
    LIQUIDFRAMES_LAYER_NAME="VK_LAYER_LIQUIDFRAMES_frame_generation"
    LIQUIDFRAMES_LAYER_LIBRARY="libVkLayer_liquidframes.so")
target_compile_definitions(liquidframes-common PRIVATE LIQUIDFRAMES_INSTALL_LIBDIR="${CMAKE_INSTALL_LIBDIR}")
