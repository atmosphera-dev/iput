# SPDX-License-Identifier: GPL-3.0-or-later
pkg_check_modules(LIBAV REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale libswresample)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
find_package(Threads REQUIRED)

add_library(iput-playback STATIC av-buffers.cpp av-buffers.h preview-session.cpp
    preview-session.h preview-logic.cpp preview-worker.cpp preview-audio.cpp
    worker-supervisor.cpp worker-supervisor.h)
set_target_properties(iput-playback PROPERTIES AUTOMOC ON POSITION_INDEPENDENT_CODE ON)
target_include_directories(iput-playback PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(iput-playback PUBLIC Qt6::Core PkgConfig::LIBAV PkgConfig::SDL2 PRIVATE Threads::Threads)
