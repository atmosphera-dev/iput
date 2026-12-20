# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

set(bus_command "${DBUS_RUN_SESSION}"
    "--dbus-daemon=${CMAKE_CURRENT_LIST_DIR}/test-bus-daemon"
    "--config-file=${CMAKE_CURRENT_LIST_DIR}/test-session-bus.conf" --)

execute_process(COMMAND id -ru OUTPUT_VARIABLE uid OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)

string(RANDOM LENGTH 12 suffix)
set(root "${CMAKE_CURRENT_BINARY_DIR}/test-bus-long-paths-${suffix}")
string(REPEAT "w" 150 work_name)
string(REPEAT "t" 120 tmp_name)
set(work "${root}/${work_name}")
set(long_tmp "${root}/${tmp_name}")
file(MAKE_DIRECTORY "${work}" "${root}/short" "${long_tmp}")

set(default_base "$ENV{TMPDIR}")
if(NOT default_base STREQUAL "")
    # The child runs in a different working directory than CTest.
    cmake_path(ABSOLUTE_PATH default_base)
endif()
string(LENGTH "${default_base}/iput-bus-${uid}/dbus-XXXXXXXXXX" default_bytes)
if(default_base STREQUAL "" OR default_bytes GREATER 99)
    # An unset outer TMPDIR must still keep guest sockets on disk when the
    # build root fits. Deeper packaging builds retain the system fallback.
    set(default_base "${BUILD_DIR}")
    string(LENGTH "${default_base}/iput-bus-${uid}/dbus-XXXXXXXXXX" default_bytes)
endif()
if(default_bytes GREATER 99)
    set(default_env "--unset=IPUT_TEST_BUS_DEFAULT_TMPDIR")
    # Discover the system default without creating a temporary file there.
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env --unset=TMPDIR
        mktemp -u --tmpdir iput-bus-probe.XXXXXXXX OUTPUT_VARIABLE probe
        OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    cmake_path(GET probe PARENT_PATH default_base)
else()
    set(default_env "IPUT_TEST_BUS_DEFAULT_TMPDIR=${default_base}")
endif()

function(check_bus label env_arg expected_base expect_fallback)
    # Exercise the standalone launcher even if invoked from a wrapped test.
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env --unset=IPUT_TEST_BUS_SOCKET_DIR
        "${default_env}" "${env_arg}" ${bus_command}
        bash -ec [=[
            dbus-send --session --print-reply --dest=org.freedesktop.DBus \
                /org/freedesktop/DBus org.freedesktop.DBus.GetId >/dev/null
            address=${DBUS_SESSION_BUS_ADDRESS#unix:path=}
            address=${address%%,guid=*}
            printf -v path '%b' "${address//%/\\x}"
            if [[ $path != */dbus-?????????? || ! -S $path || ! ${path%/*} -ef $1 ]]; then
                printf 'Expected a D-Bus socket in %s, got %s\n' "$1" "$DBUS_SESSION_BUS_ADDRESS" >&2
                exit 1
            fi
            printf 'Socket: %s\n' "$(realpath -- "$path")"
        ]=] bash "${expected_base}/iput-bus-${uid}"
        WORKING_DIRECTORY "${work}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT status STREQUAL "0")
        message(SEND_ERROR "${label}: D-Bus socket check failed (${status}):\n${error}")
    elseif(expect_fallback AND NOT error MATCHES "D-Bus test socket path exceeds 99 bytes; falling back to ")
        message(SEND_ERROR "${label}: missing fallback diagnostic:\n${error}")
    elseif(NOT expect_fallback AND NOT error STREQUAL "")
        message(SEND_ERROR "${label}: unexpected stderr:\n${error}")
    else()
        message(STATUS "${label}: D-Bus GetId passed\n${output}${error}")
    endif()
endfunction()

check_bus("TMPDIR unset" "--unset=TMPDIR" "${default_base}" FALSE)
# A relative name keeps this fixture short even if the build tree is very deep.
check_bus("Short TMPDIR" "TMPDIR=../short" "../short" FALSE)
check_bus("Long TMPDIR" "TMPDIR=${long_tmp}" "${default_base}" TRUE)

# Count bytes in the relative path passed to libdbus, independent of build depth.
function(check_bus_boundary path_bytes expect_fallback)
    set(prefix "../boundary-")
    string(LENGTH "${prefix}/iput-bus-${uid}/dbus-XXXXXXXXXX" fixed_bytes)
    math(EXPR padding_bytes "${path_bytes} - ${fixed_bytes}")
    string(REPEAT "b" ${padding_bytes} padding)
    set(tmp "${prefix}${padding}")
    file(MAKE_DIRECTORY "${work}/${tmp}")
    if(expect_fallback)
        set(expected_base "${default_base}")
    else()
        set(expected_base "${tmp}")
    endif()
    check_bus("${path_bytes}-byte socket path" "TMPDIR=${tmp}" "${expected_base}" ${expect_fallback})
endfunction()

check_bus_boundary(99 FALSE)
check_bus_boundary(100 TRUE)

file(REMOVE_RECURSE "${root}")
