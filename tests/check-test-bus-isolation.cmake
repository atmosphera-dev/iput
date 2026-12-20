# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

function(check_bus_invocations path)
    set(runner [=[(\$\{DBUS_RUN_SESSION\}|dbus-run-session)"?]=])
    set(shared_args [=[\$\{iput_test_bus_args\}]=])
    file(READ "${path}" source)
    string(REGEX REPLACE "(^|\n)[ \t]*#[^\n]*" "\\1" source "${source}")
    string(REGEX MATCHALL "[Aa][Dd][Dd]_[Tt][Ee][Ss][Tt][ \t\r\n]*\\([^)]*\\)" calls "${source}")
    foreach(call IN LISTS calls)
        if(call MATCHES "${runner}[ \t\r\n)]" AND
           NOT call MATCHES "${runner}[ \t\r\n]+${shared_args}[ \t\r\n]+--[ \t\r\n)]")
            message(FATAL_ERROR "${path}: use \${iput_test_bus_args} before -- in ${call}")
        endif()
    endforeach()
endfunction()

function(check_bus_config path)
    file(READ "${path}" config)
    # Shared and preview fixtures need no activation. Tests that need it must
    # use their own configuration with an explicit, build-local directory.
    if(config MATCHES "<(standard_(session|system)_servicedirs|servicedir|include(dir)?)[ \t\r\n/>]")
        message(FATAL_ERROR "${path}: activation directories and includes are not allowed")
    endif()
endfunction()

file(GLOB_RECURSE cmake_files "${TESTS_DIR}/CMakeLists.txt" "${TESTS_DIR}/*.cmake")
foreach(path IN LISTS cmake_files)
    check_bus_invocations("${path}")
endforeach()
check_bus_config("${TESTS_DIR}/test-session-bus.conf")
check_bus_config("${TESTS_DIR}/preview-test-bus.conf")
