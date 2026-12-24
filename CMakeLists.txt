# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

cmake_minimum_required(VERSION 3.22)

project(LiquidFrames
    VERSION 0.2.2
    DESCRIPTION "Frame generation and scaling for Linux, with multi-vendor and dual-GPU support"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(LIQUIDFRAMES_BUILD_GUI "Build the app (Dear ImGui)" ON)

option(LIQUIDFRAMES_PORTABLE "Static libstdc++/libgcc so binaries only need glibc" OFF)
set(LIQUIDFRAMES_PGO "OFF" CACHE STRING "Profile-guided optimisation: OFF, GENERATE or USE")
set(LIQUIDFRAMES_PGO_DIR "${CMAKE_BINARY_DIR}/pgo-data" CACHE PATH "Where PGO profiles are written/read")
set_property(CACHE LIQUIDFRAMES_PGO PROPERTY STRINGS OFF GENERATE USE)

if(LIQUIDFRAMES_PORTABLE)
    add_compile_options(-march=x86-64 -mtune=generic)
    add_link_options(-static-libstdc++ -static-libgcc)
endif()
if(LIQUIDFRAMES_PGO STREQUAL "GENERATE")
    add_compile_options(-fprofile-generate=${LIQUIDFRAMES_PGO_DIR} -fprofile-update=atomic)
    add_link_options(-fprofile-generate=${LIQUIDFRAMES_PGO_DIR} -fprofile-update=atomic)
elseif(LIQUIDFRAMES_PGO STREQUAL "USE")
    add_compile_options(-fprofile-use=${LIQUIDFRAMES_PGO_DIR} -fprofile-partial-training -fprofile-correction
                        -Wno-missing-profile)
    add_link_options(-fprofile-use=${LIQUIDFRAMES_PGO_DIR})
endif()

include(GNUInstallDirs)
include(cmake/Dependencies.cmake)

add_compile_options(-Wall -Wextra -Wpedantic -Wno-missing-field-initializers)

add_subdirectory(src/common)
add_subdirectory(src/gpu)
set(LIQUIDFRAMES_ENGINE_DIR "${CMAKE_SOURCE_DIR}/../SyluxiumMotion" CACHE PATH "Syluxium Motion engine source")
if(EXISTS "${LIQUIDFRAMES_ENGINE_DIR}/CMakeLists.txt")
    add_subdirectory("${LIQUIDFRAMES_ENGINE_DIR}" "${CMAKE_BINARY_DIR}/syluxium-motion")
else()
    FetchContent_Declare(SyluxiumMotion
        GIT_REPOSITORY https://github.com/Syluxium-Industries/Syluxium-motion.git
        GIT_TAG main
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(SyluxiumMotion)
endif()
add_subdirectory(src/framegen)
add_subdirectory(src/desktop)
add_subdirectory(src/layer)
add_subdirectory(src/cli)
add_subdirectory(src/run)
if(LIQUIDFRAMES_BUILD_GUI)
    add_subdirectory(src/gui)
endif()
option(LIQUIDFRAMES_WINDOWS_FILES "Build the XeSS stand-in for Proton games" ON)
if(LIQUIDFRAMES_WINDOWS_FILES)
    add_subdirectory(src/upscaler)
endif()
