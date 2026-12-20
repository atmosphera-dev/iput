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

set(allowed
    "${SOURCE_DIR}/playback/av-buffers.cpp"
    "${SOURCE_DIR}/playback/preview-worker.cpp")

foreach(path IN LISTS sources)
    file(RELATIVE_PATH relative "${SOURCE_DIR}" "${path}")
    if(NOT relative MATCHES "^(playback/av-buffers\\.cpp|playback/preview-worker\\.cpp)$")
        file(READ "${path}" contents)
        if(contents MATCHES "(^|[^A-Za-z0-9_])(sws_scale|swr_convert|av_image_copy[A-Za-z0-9_]*)([^A-Za-z0-9_]|$)")
            message(FATAL_ERROR "${relative}: FFmpeg write call outside av-buffers.cpp and preview-worker.cpp")
        endif()
    endif()
endforeach()
