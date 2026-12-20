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

function(check_tmp_paths path)
    file(READ "${path}" source)
    if(path STREQUAL "${TESTS_DIR}/test-bus-daemon")
        # Allow only the daemon's documented final default, not other uses.
        string(REGEX REPLACE [=[(^|\n)default_base=\$\{IPUT_TEST_BUS_DEFAULT_TMPDIR:-/[t]mp\}(\n|$)]=] "\n" source "${source}")
    endif()
    if(source MATCHES "(^|[^a-zA-Z0-9_./-])/[t]mp([^a-zA-Z0-9_.-]|$)")
        message(FATAL_ERROR "${path}: use TMPDIR instead of a literal system temporary directory")
    endif()
endfunction()

file(GLOB_RECURSE test_files "${TESTS_DIR}/*")
foreach(path IN LISTS test_files)
    if(path MATCHES "(^|/)CMakeLists\\.txt$|\\.cmake$")
        check_bus_invocations("${path}")
        check_tmp_paths("${path}")
    elseif(path MATCHES "\\.(sh|bash|py)$")
        check_tmp_paths("${path}")
    else()
        # Several test launchers have a shebang but no filename extension.
        file(STRINGS "${path}" first_line LIMIT_COUNT 1 LIMIT_INPUT 256 NO_HEX_CONVERSION)
        if(first_line MATCHES "^#!")
            check_tmp_paths("${path}")
        endif()
    endif()
endforeach()
check_bus_config("${TESTS_DIR}/test-session-bus.conf")
check_bus_config("${TESTS_DIR}/preview-test-bus.conf")
