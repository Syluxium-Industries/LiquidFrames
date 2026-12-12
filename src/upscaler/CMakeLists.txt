# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: MIT
find_program(LF_WIN_CLANG clang++)
find_program(LF_WIN_LLD lld-link)
find_program(LF_WIN_DLLTOOL llvm-dlltool)
if(NOT LF_WIN_CLANG OR NOT LF_WIN_LLD OR NOT LF_WIN_DLLTOOL)
    message(WARNING "clang++, lld-link or llvm-dlltool missing: the XeSS stand-in is not built")
    return()
endif()
set(LF_WIN_OUT ${CMAKE_BINARY_DIR}/bin/windows)
set(LF_FSR_RUNTIME ${CMAKE_SOURCE_DIR}/third_party/fsr-runtime)
add_custom_command(
    OUTPUT ${LF_WIN_OUT}/libxess.dll ${LF_WIN_OUT}/amd_fidelityfx_dx12.dll ${LF_WIN_OUT}/LICENSE-AMD-FidelityFX.txt
    COMMAND ${CMAKE_SOURCE_DIR}/src/upscaler/build.sh ${CMAKE_BINARY_DIR}/upscaler
    COMMAND ${CMAKE_COMMAND} -E make_directory ${LF_WIN_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_BINARY_DIR}/upscaler/libxess.dll ${LF_WIN_OUT}/libxess.dll
    COMMAND ${CMAKE_COMMAND} -E copy ${LF_FSR_RUNTIME}/amd_fidelityfx_dx12.dll ${LF_WIN_OUT}/amd_fidelityfx_dx12.dll
    COMMAND ${CMAKE_COMMAND} -E copy ${LF_FSR_RUNTIME}/LICENSE.txt ${LF_WIN_OUT}/LICENSE-AMD-FidelityFX.txt
    DEPENDS ${CMAKE_SOURCE_DIR}/src/upscaler/xess_fsr.cpp ${CMAKE_SOURCE_DIR}/src/upscaler/formats.hpp
            ${CMAKE_SOURCE_DIR}/src/upscaler/build.sh ${LF_FSR_RUNTIME}/amd_fidelityfx_dx12.dll
    VERBATIM)
add_custom_target(liquidframes-windows-files ALL
    DEPENDS ${LF_WIN_OUT}/libxess.dll ${LF_WIN_OUT}/amd_fidelityfx_dx12.dll ${LF_WIN_OUT}/LICENSE-AMD-FidelityFX.txt)
install(FILES ${LF_WIN_OUT}/libxess.dll ${LF_WIN_OUT}/amd_fidelityfx_dx12.dll ${LF_WIN_OUT}/LICENSE-AMD-FidelityFX.txt
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/liquidframes/windows)
