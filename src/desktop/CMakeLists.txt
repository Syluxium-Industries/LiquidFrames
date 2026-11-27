# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

find_package(PkgConfig REQUIRED)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb xcb-res)
add_library(liquidframes-desktop STATIC active_window_x11.cpp)
target_include_directories(liquidframes-desktop PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(liquidframes-desktop PRIVATE PkgConfig::XCB)
