# SPDX-License-Identifier: GPL-3.0-or-later
pkg_check_modules(LIBAV REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale libswresample)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
find_package(Threads REQUIRED)

add_library(iput-preview STATIC preview-logic.cpp preview-worker.cpp preview-audio.cpp)
target_include_directories(iput-preview PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(iput-preview PUBLIC Qt6::Gui PRIVATE PkgConfig::LIBAV PkgConfig::SDL2 Threads::Threads)
