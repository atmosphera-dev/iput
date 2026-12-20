# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

if(NOT SOURCE_DIR)
    message(FATAL_ERROR "SOURCE_DIR is required")
endif()

set(sources)
foreach(dir IN ITEMS app playback)
    file(GLOB_RECURSE found "${SOURCE_DIR}/${dir}/*.cpp" "${SOURCE_DIR}/${dir}/*.h")
    list(APPEND sources ${found})
endforeach()

foreach(path IN LISTS sources)
    file(RELATIVE_PATH relative "${SOURCE_DIR}" "${path}")
    file(READ "${path}" contents)
    if(contents MATCHES "(\\.|->)[ \t\r\n]*detach[ \t\r\n]*\\(")
        message(FATAL_ERROR "${relative}: std::thread::detach is banned in preview code")
    endif()
endforeach()
