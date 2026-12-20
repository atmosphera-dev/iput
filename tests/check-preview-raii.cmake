# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

if(NOT SOURCE_DIR)
    message(FATAL_ERROR "SOURCE_DIR is required")
endif()

set(sources)
foreach(dir IN ITEMS app cli client colors core daemon dbus playback tools)
    file(GLOB_RECURSE found "${SOURCE_DIR}/${dir}/*.cpp" "${SOURCE_DIR}/${dir}/*.h")
    list(APPEND sources ${found})
endforeach()

foreach(path IN LISTS sources)
    file(RELATIVE_PATH relative "${SOURCE_DIR}" "${path}")
    if(NOT relative STREQUAL "playback/av-owners.h")
        file(READ "${path}" contents)
        if(contents MATCHES "(av[a-z0-9_]*(_free|close)[a-z0-9_]*|sws_free[a-zA-Z0-9_]*|swr_free|av_channel_layout_uninit|SDL_Close[A-Za-z0-9_]*)[ \t\r\n]*\\(")
            message(FATAL_ERROR "${relative}: manual native free/close outside playback/av-owners.h")
        endif()
    endif()
endforeach()
