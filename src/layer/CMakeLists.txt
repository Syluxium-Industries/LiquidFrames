# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

find_program(LIQUIDFRAMES_GLSLC NAMES glslc REQUIRED)
set(FFX_DIR ${CMAKE_SOURCE_DIR}/third_party/ffx-fsr1)
set(SPV_OUT ${CMAKE_CURRENT_BINARY_DIR}/spv)
file(MAKE_DIRECTORY ${SPV_OUT})
set(EMBEDDED)
foreach(name fsr_easu fsr_rcas)
    set(src ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${name}.comp)
    string(REPLACE "_" ";" parts ${name})
    list(GET parts 1 stage)
    string(SUBSTRING ${stage} 0 1 first)
    string(TOUPPER ${first} first)
    string(SUBSTRING ${stage} 1 -1 rest)
    add_custom_command(
        OUTPUT ${SPV_OUT}/${name}_spv.hpp
        COMMAND ${LIQUIDFRAMES_GLSLC} --target-env=vulkan1.1 -O -I ${FFX_DIR} ${src} -o ${SPV_OUT}/${name}.spv
        COMMAND ${CMAKE_COMMAND} -DIN=${SPV_OUT}/${name}.spv -DOUT=${SPV_OUT}/${name}_spv.hpp
                -DNAME=kFsr${first}${rest}Spv -P ${CMAKE_SOURCE_DIR}/cmake/EmbedSpirv.cmake
        DEPENDS ${src} ${FFX_DIR}/ffx_a.h ${FFX_DIR}/ffx_fsr1.h ${CMAKE_SOURCE_DIR}/cmake/EmbedSpirv.cmake
        COMMENT "Compiling ${name}.comp")
    list(APPEND EMBEDDED ${SPV_OUT}/${name}_spv.hpp)
endforeach()

add_library(VkLayer_liquidframes SHARED layer.cpp fg_swapchain.cpp pacer.cpp scaler.cpp dual_swapchain.cpp remote_swapchain.cpp
    surface_hooks.cpp ${EMBEDDED})
target_include_directories(VkLayer_liquidframes PRIVATE ${SPV_OUT} ${FFX_DIR})
target_link_libraries(VkLayer_liquidframes PRIVATE liquidframes-common liquidframes-framegen Vulkan::Headers)
set_target_properties(VkLayer_liquidframes PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
target_link_options(VkLayer_liquidframes PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,ALL -Wl,-Bsymbolic)

file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/bin/VkLayer_liquidframes.json CONTENT [=[{
  "file_format_version": "1.0.0",
  "layer": {
    "name": "VK_LAYER_LIQUIDFRAMES_frame_generation",
    "type": "GLOBAL",
    "library_path": "./libVkLayer_liquidframes.so",
    "api_version": "1.4.0",
    "implementation_version": "1",
    "description": "LiquidFrames: frame generation and upscaling",
    "enable_environment": { "LIQUIDFRAMES": "1" },
    "disable_environment": { "DISABLE_LIQUIDFRAMES": "1" }
  }
}
]=])

install(TARGETS VkLayer_liquidframes LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/install/VkLayer_liquidframes.json CONTENT [=[{
  "file_format_version": "1.0.0",
  "layer": {
    "name": "VK_LAYER_LIQUIDFRAMES_frame_generation",
    "type": "GLOBAL",
    "library_path": "libVkLayer_liquidframes.so",
    "api_version": "1.4.0",
    "implementation_version": "1",
    "description": "LiquidFrames: frame generation and upscaling",
    "enable_environment": { "LIQUIDFRAMES": "1" },
    "disable_environment": { "DISABLE_LIQUIDFRAMES": "1" }
  }
}
]=])
install(FILES ${CMAKE_BINARY_DIR}/install/VkLayer_liquidframes.json
    DESTINATION ${CMAKE_INSTALL_DATADIR}/vulkan/implicit_layer.d)
