# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(iput-client-types-test client-types-test.cpp)
set_target_properties(iput-client-types-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-types-test PRIVATE iput-client Qt6::Test)
add_test(NAME iput-client-types COMMAND iput-client-types-test)

add_executable(iput-browser-policy-test browser-policy-test.cpp)
set_target_properties(iput-browser-policy-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-browser-policy-test PRIVATE iput-client Qt6::Test)
add_test(NAME iput-browser-policy COMMAND iput-browser-policy-test)

add_executable(iput-setup-settings-test setup-settings-test.cpp)
set_target_properties(iput-setup-settings-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-setup-settings-test PRIVATE iput-client iput-daemon Qt6::Test)
add_test(NAME iput-setup-settings COMMAND iput-setup-settings-test)

if(IPUT_BUILD_APP)
    add_executable(iput-app-status-test app-status-test.cpp)
    set_target_properties(iput-app-status-test PROPERTIES AUTOMOC ON)
    target_link_libraries(iput-app-status-test PRIVATE iput-app-test-bridge Qt6::Test)
    add_test(NAME iput-app-status COMMAND iput-app-status-test)
endif()

add_executable(iput-client-jobs-test client-jobs-test.cpp)
set_target_properties(iput-client-jobs-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-jobs-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
if(DBUS_RUN_SESSION)
    add_test(NAME iput-client-jobs COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
        $<TARGET_FILE:iput-client-jobs-test>)
endif()

add_executable(iput-client-operations-test client-operations-test.cpp)
set_target_properties(iput-client-operations-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-operations-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
if(DBUS_RUN_SESSION)
    add_test(NAME iput-client-operations COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
        $<TARGET_FILE:iput-client-operations-test>)
endif()

add_executable(iput-browse-contract-test browse-contract-test.cpp)
set_target_properties(iput-browse-contract-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-browse-contract-test PRIVATE iput-client iput-daemon Qt6::Test)
add_test(NAME iput-browse-contract COMMAND iput-browse-contract-test)

add_executable(iput-client-browse-test client-browse-test.cpp)
set_target_properties(iput-client-browse-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-browse-test PRIVATE iput-client iput-fake-fixture Qt6::Test)
if(DBUS_RUN_SESSION)
    add_test(NAME iput-client-browse COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
        $<TARGET_FILE:iput-client-browse-test>)
endif()

set(cli_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../cli")
add_executable(iput-cli-arguments-test cli-arguments-test.cpp "${cli_dir}/cli-arguments.cpp")
set_target_properties(iput-cli-arguments-test PROPERTIES AUTOMOC ON)
target_include_directories(iput-cli-arguments-test PRIVATE "${cli_dir}")
target_link_libraries(iput-cli-arguments-test PRIVATE iput-client iput-dbus-contract Qt6::Test)
add_test(NAME iput-cli-arguments COMMAND iput-cli-arguments-test)

if(DBUS_RUN_SESSION)
    add_test(NAME iput-cli-fake-fixture COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
        bash "${CMAKE_CURRENT_SOURCE_DIR}/cli-fake-fixture" $<TARGET_FILE:iput> $<TARGET_FILE:fake-iputd>)
    set_tests_properties(iput-cli-fake-fixture PROPERTIES TIMEOUT 90)
endif()
