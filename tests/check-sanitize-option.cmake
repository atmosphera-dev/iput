# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

if(NOT SOURCE_DIR OR NOT BUILD_DIR)
    message(FATAL_ERROR "SOURCE_DIR and BUILD_DIR are required")
endif()

foreach(value IN ITEMS NO OFF 0 FALSE N IGNORE NOTFOUND bogus)
    set(case_dir "${BUILD_DIR}/invalid-${value}")
    file(REMOVE_RECURSE "${case_dir}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${case_dir}"
            "-DIPUT_SANITIZE=${value}" -DBUILD_TESTING=OFF -DIPUT_BUILD_APP=OFF
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(code EQUAL 0 OR NOT err MATCHES "IPUT_SANITIZE must be address or thread")
        message(SEND_ERROR "IPUT_SANITIZE=${value} must be rejected: ${err}")
    endif()
    file(REMOVE_RECURSE "${case_dir}")
endforeach()
