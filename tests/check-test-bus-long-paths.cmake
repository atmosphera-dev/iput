# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

# Keep the launcher and shared bus options supplied by tests/CMakeLists.txt.
math(EXPR last_arg "${CMAKE_ARGC} - 1")
foreach(arg RANGE 4 ${last_arg})
    list(APPEND bus_command "${CMAKE_ARGV${arg}}")
endforeach()

execute_process(COMMAND id -ru OUTPUT_VARIABLE uid OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)

string(RANDOM LENGTH 12 suffix)
set(root "${CMAKE_CURRENT_BINARY_DIR}/test-bus-long-paths-${suffix}")
string(REPEAT "w" 150 work_name)
string(REPEAT "t" 120 tmp_name)
set(work "${root}/${work_name}")
set(long_tmp "${root}/${tmp_name}")
file(MAKE_DIRECTORY "${work}" "${root}/short" "${long_tmp}")

function(check_bus label env_arg expect_fallback)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "${env_arg}" ${bus_command}
        dbus-send --session --print-reply --dest=org.freedesktop.DBus
        /org/freedesktop/DBus org.freedesktop.DBus.GetId
        WORKING_DIRECTORY "${work}" RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status STREQUAL "0")
        message(SEND_ERROR "${label}: D-Bus GetId failed (${status}):\n${error}")
    elseif(expect_fallback AND NOT error MATCHES "D-Bus test socket path exceeds 99 bytes; falling back to /tmp:")
        message(SEND_ERROR "${label}: missing fallback diagnostic:\n${error}")
    elseif(NOT expect_fallback AND NOT error STREQUAL "")
        message(SEND_ERROR "${label}: unexpected stderr:\n${error}")
    else()
        message(STATUS "${label}: D-Bus GetId passed\n${error}")
    endif()
endfunction()

check_bus("TMPDIR unset" "--unset=TMPDIR" FALSE)
# A relative name keeps this fixture short even if the build tree is very deep.
check_bus("Short TMPDIR" "TMPDIR=../short" FALSE)
file(GLOB short_dirs "${root}/short/iput-bus-*")
if(NOT short_dirs)
    message(SEND_ERROR "Short TMPDIR was not used for the test bus")
endif()
check_bus("Long TMPDIR" "TMPDIR=${long_tmp}" TRUE)

# Count bytes in the relative path passed to libdbus, independent of build depth.
function(check_bus_boundary path_bytes expect_fallback)
    set(prefix "../boundary-")
    string(LENGTH "${prefix}/iput-bus-${uid}/dbus-XXXXXXXXXX" fixed_bytes)
    math(EXPR padding_bytes "${path_bytes} - ${fixed_bytes}")
    string(REPEAT "b" ${padding_bytes} padding)
    set(tmp "${prefix}${padding}")
    file(MAKE_DIRECTORY "${work}/${tmp}")
    check_bus("${path_bytes}-byte socket path" "TMPDIR=${tmp}" ${expect_fallback})
    if(NOT expect_fallback AND NOT IS_DIRECTORY "${work}/${tmp}/iput-bus-${uid}")
        message(SEND_ERROR "${path_bytes}-byte socket path: TMPDIR was not used for the test bus")
    endif()
endfunction()

check_bus_boundary(99 FALSE)
check_bus_boundary(100 TRUE)

file(REMOVE_RECURSE "${root}")
