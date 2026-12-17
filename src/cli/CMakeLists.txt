# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

add_executable(liquidframes-cli main.cpp plugin_api.cpp)
target_link_libraries(liquidframes-cli PRIVATE liquidframes-common liquidframes-gpu liquidframes-framegen liquidframes-desktop)
install(TARGETS liquidframes-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
