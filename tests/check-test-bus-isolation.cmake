# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

# CTest's generated backtraces distinguish calls through the helper from
# direct add_test registrations, even when the command uses a script or env.
function(check_registrations)
    execute_process(COMMAND "${CTEST}" --test-dir "${BUILD_DIR}" --show-only=json-v1
        OUTPUT_VARIABLE json COMMAND_ERROR_IS_FATAL ANY)
    string(JSON graph GET "${json}" backtraceGraph)
    string(JSON count LENGTH "${json}" tests)
    math(EXPR last "${count} - 1")
    foreach(index RANGE 0 ${last})
        string(JSON test GET "${json}" tests ${index})
        string(JSON node_index GET "${test}" backtrace)
        string(JSON node GET "${graph}" nodes ${node_index})
        string(JSON file_index GET "${node}" file)
        string(JSON file GET "${graph}" files ${file_index})
        cmake_path(IS_PREFIX TESTS_DIR "${file}" NORMALIZE in_tests)
        if(NOT in_tests)
            continue()
        endif()

        string(JSON name GET "${test}" name)
        string(JSON runner ERROR_VARIABLE ignored GET "${test}" command 0)
        set(config_index 4)
        if(runner STREQUAL "${TESTS_DIR}/with-inputs")
            # with-inputs NAME BUILD_DIR, then the command itself.
            string(JSON runner ERROR_VARIABLE ignored GET "${test}" command 3)
            set(config_index 7)
        endif()
        string(JSON parent_index ERROR_VARIABLE no_parent GET "${node}" parent)
        set(caller "")
        if(NOT no_parent)
            string(JSON command_index ERROR_VARIABLE no_command GET "${graph}" nodes ${parent_index} command)
            if(NOT no_command)
                string(JSON caller GET "${graph}" commands ${command_index})
            endif()
        endif()
        if(caller STREQUAL "iput_add_isolated_test" AND runner STREQUAL "${TESTS_DIR}/test-env")
            string(JSON config_arg GET "${test}" command ${config_index})
            if(NOT config_arg MATCHES "^--config-file=(.+)$")
                message(FATAL_ERROR "${name}: missing session bus configuration")
            endif()
            check_bus_config("${CMAKE_MATCH_1}")
            continue()
        endif()

        # Python script checks around the whole run.
        if(name MATCHES "^source-tree-(before|unchanged)$")
            continue()
        endif()

        # Non-daemon CMake script checks need no launcher.
        set(script_checks test-bus-isolation test-bus-long-paths iput-dbus-contract
            iput-configure-without-qt-test qml-is-ui-only qml-is-ui-only-checker
            qml-highlight-source qml-highlight-source-checker
            check-preview-no-detach-self-test
            check-preview-raii-self-test
            iput-sanitize-option-validation)
        if((name IN_LIST script_checks AND runner STREQUAL CMAKE_COMMAND) OR
           (name STREQUAL "test-bus-special-paths" AND runner STREQUAL "${TESTS_DIR}/check-test-bus-special-paths"))
            continue()
        endif()
        block()
            # Labels can be assigned in a separate call from add_test.
            string(JSON prop_count LENGTH "${test}" properties)
            if(prop_count GREATER 0)
                math(EXPR prop_last "${prop_count} - 1")
                foreach(prop RANGE 0 ${prop_last})
                    string(JSON key GET "${test}" properties ${prop} name)
                    if(key STREQUAL "LABELS")
                        string(JSON labels GET "${test}" properties ${prop} value)
                        if(labels MATCHES "\"real-device\"")
                            set(has_real_device_label TRUE)
                        endif()
                    endif()
                endforeach()
            endif()
            if(has_real_device_label)
                continue()
            endif()
        endblock()
        string(JSON line GET "${node}" line)
        message(FATAL_ERROR "${file}:${line}: ${name} must use iput_add_isolated_test or carry the real-device label")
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
        string(REGEX REPLACE [=[(^|\n)    printf '%s\\n' "\$\{IPUT_TEST_BUS_DEFAULT_TMPDIR:-/[t]mp\}"(\n|$)]=] "\n" source "${source}")
    endif()
    if(source MATCHES "(^|[^a-zA-Z0-9_./-])/[t]mp([^a-zA-Z0-9_.-]|$)")
        message(FATAL_ERROR "${path}: use TMPDIR instead of a literal system temporary directory")
    endif()
endfunction()

file(GLOB_RECURSE test_files "${TESTS_DIR}/*")
foreach(path IN LISTS test_files)
    if(path MATCHES "(^|/)CMakeLists\\.txt$|\\.cmake$")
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
check_bus_config("${TESTS_DIR}/test-system-bus.conf")
check_registrations()
