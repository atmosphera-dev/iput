# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(iput-client-types-test client-types-test.cpp)
set_target_properties(iput-client-types-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-types-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
iput_add_isolated_test(NAME iput-client-types COMMAND $<TARGET_FILE:iput-client-types-test>)

add_executable(iput-browser-policy-test browser-policy-test.cpp)
set_target_properties(iput-browser-policy-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-browser-policy-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
iput_add_isolated_test(NAME iput-browser-policy COMMAND $<TARGET_FILE:iput-browser-policy-test>)

add_executable(iput-library-path-test library-path-test.cpp)
set_target_properties(iput-library-path-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-library-path-test PRIVATE iput-client Qt6::Test)
iput_add_isolated_test(NAME iput-library-path COMMAND $<TARGET_FILE:iput-library-path-test>)

add_executable(iput-setup-settings-test setup-settings-test.cpp)
set_target_properties(iput-setup-settings-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-setup-settings-test PRIVATE iput-client iput-daemon Qt6::Test)
iput_add_isolated_test(NAME iput-setup-settings COMMAND $<TARGET_FILE:iput-setup-settings-test>)

if(IPUT_BUILD_APP)
    add_executable(iput-app-status-test app-status-test.cpp)
    set_target_properties(iput-app-status-test PROPERTIES AUTOMOC ON)
    target_link_libraries(iput-app-status-test PRIVATE iput-app-test-bridge Qt6::Test)
    iput_add_isolated_test(NAME iput-app-status COMMAND $<TARGET_FILE:iput-app-status-test>)

    add_executable(iput-color-row-test color-row-test.cpp)
    set_target_properties(iput-color-row-test PROPERTIES AUTOMOC ON)
    target_link_libraries(iput-color-row-test PRIVATE iput-app-test-bridge Qt6::Test)
    iput_add_isolated_test(NAME iput-color-row COMMAND $<TARGET_FILE:iput-color-row-test>)
endif()

add_executable(iput-client-jobs-test client-jobs-test.cpp)
set_target_properties(iput-client-jobs-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-jobs-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
iput_add_isolated_test(NAME iput-client-jobs COMMAND
    $<TARGET_FILE:iput-client-jobs-test>)

add_executable(iput-client-operations-test client-operations-test.cpp)
set_target_properties(iput-client-operations-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-operations-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
iput_add_isolated_test(NAME iput-client-operations COMMAND
    $<TARGET_FILE:iput-client-operations-test>)

add_executable(iput-browse-contract-test browse-contract-test.cpp)
set_target_properties(iput-browse-contract-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-browse-contract-test PRIVATE iput-client iput-daemon Qt6::Test)
iput_add_isolated_test(NAME iput-browse-contract COMMAND $<TARGET_FILE:iput-browse-contract-test>)

add_executable(iput-client-browse-test client-browse-test.cpp)
set_target_properties(iput-client-browse-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-browse-test PRIVATE iput-client iput-fake-fixture Qt6::Test)
iput_add_isolated_test(NAME iput-client-browse COMMAND
    $<TARGET_FILE:iput-client-browse-test>)

set(cli_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../cli")
add_executable(iput-cli-waits-test cli-waits-test.cpp "${cli_dir}/cli-arguments.cpp")
set_target_properties(iput-cli-waits-test PROPERTIES AUTOMOC ON)
target_include_directories(iput-cli-waits-test PRIVATE "${cli_dir}")
target_link_libraries(iput-cli-waits-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
target_compile_definitions(iput-cli-waits-test PRIVATE IPUT_WAIT_CLI="$<TARGET_FILE:iput>")
add_dependencies(iput-cli-waits-test iput)
iput_add_isolated_test(NAME iput-cli-waits COMMAND $<TARGET_FILE:iput-cli-waits-test>)
set_tests_properties(iput-cli-waits PROPERTIES TIMEOUT 30)

add_executable(iput-cli-arguments-test cli-arguments-test.cpp "${cli_dir}/cli-arguments.cpp")
set_target_properties(iput-cli-arguments-test PROPERTIES AUTOMOC ON)
target_include_directories(iput-cli-arguments-test PRIVATE "${cli_dir}")
target_link_libraries(iput-cli-arguments-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
iput_add_isolated_test(NAME iput-cli-arguments COMMAND $<TARGET_FILE:iput-cli-arguments-test>)
iput_add_isolated_test(NAME iput-audio-format-cli COMMAND
    $<TARGET_FILE:Python3::Interpreter> -B "${PROJECT_SOURCE_DIR}/tests/vm/test-audio-format-clients.py"
    $<TARGET_FILE:iputd> $<TARGET_FILE:iput>)
set_tests_properties(iput-audio-format-cli PROPERTIES TIMEOUT 120)

iput_add_isolated_test(NAME iput-cli-fake-fixture COMMAND
    bash "${CMAKE_CURRENT_SOURCE_DIR}/cli-fake-fixture" $<TARGET_FILE:iput> $<TARGET_FILE:fake-iputd>)
set_tests_properties(iput-cli-fake-fixture PROPERTIES TIMEOUT 90)

foreach(order IN ITEMS before after finished)
    iput_add_isolated_test(NAME iput-cli-job-removal-${order} COMMAND
        $<TARGET_FILE:Python3::Interpreter> "${CMAKE_CURRENT_SOURCE_DIR}/cli-job-removal.py"
        $<TARGET_FILE:iput> $<TARGET_FILE:fake-iputd> ${order})
    set_tests_properties(iput-cli-job-removal-${order} PROPERTIES TIMEOUT 30)
endforeach()

add_executable(iput-cli-indexed-paths-test cli-indexed-paths-test.cpp)
set_target_properties(iput-cli-indexed-paths-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-cli-indexed-paths-test PRIVATE iput-test-daemon-launch Qt6::Test)
target_compile_definitions(iput-cli-indexed-paths-test PRIVATE
    IPUT_INDEXED_CLI="$<TARGET_FILE:iput>"
    IPUT_INDEXED_SERVICE="$<TARGET_FILE:iputd>")
add_dependencies(iput-cli-indexed-paths-test iput iputd)
iput_add_isolated_test(NAME iput-cli-indexed-paths COMMAND $<TARGET_FILE:iput-cli-indexed-paths-test>)
