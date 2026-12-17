enable_language(C)
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

find_package(PkgConfig REQUIRED)
pkg_check_modules(LF_XCB REQUIRED IMPORTED_TARGET xcb xkbcommon xkbcommon-x11)

set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
add_library(liquidframes-imgui STATIC
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp)
target_include_directories(liquidframes-imgui SYSTEM PUBLIC ${IMGUI_DIR})
target_compile_definitions(liquidframes-imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS VK_NO_PROTOTYPES)
target_compile_options(liquidframes-imgui PRIVATE -w)
target_link_libraries(liquidframes-imgui PUBLIC Vulkan::Headers)

add_executable(liquidframes
    main.cpp
    dbus.cpp
    platform/window.cpp
    platform/renderer.cpp
    ui/style.cpp
    ui/theme.cpp
    ui/app.cpp
    update/update_check.cpp
    update/http.cpp
    update/sha256.cpp
    update/installer.cpp
    ${CMAKE_SOURCE_DIR}/third_party/monocypher/monocypher.c
    ${CMAKE_SOURCE_DIR}/third_party/monocypher/monocypher-ed25519.c
    overlay/metrics.cpp
    overlay/overlay.cpp)
target_include_directories(liquidframes PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(liquidframes PRIVATE liquidframes-common liquidframes-gpu liquidframes-desktop liquidframes-imgui
                      PkgConfig::LF_XCB ${CMAKE_DL_LIBS})

install(TARGETS liquidframes RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES ${CMAKE_SOURCE_DIR}/data/liquidframes.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${CMAKE_SOURCE_DIR}/data/liquidframes.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps)

set(LIQUIDFRAMES_REV 1 CACHE STRING "Release revision, raised when files are re-issued under the same version")
target_compile_definitions(liquidframes PRIVATE LIQUIDFRAMES_REV=${LIQUIDFRAMES_REV})
set(LIQUIDFRAMES_UPDATE_KEY "baa25991cd754858d38389e3d7f24edc6a54bf342139c50bdc73eea1599cdefc" CACHE STRING "Ed25519 public key (64 hex digits) that release files must be signed with")
target_compile_definitions(liquidframes PRIVATE LIQUIDFRAMES_UPDATE_KEY="${LIQUIDFRAMES_UPDATE_KEY}")
target_include_directories(liquidframes PRIVATE ${CMAKE_SOURCE_DIR}/third_party/monocypher)
