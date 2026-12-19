# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(iput-client-types-test client-types-test.cpp)
set_target_properties(iput-client-types-test PROPERTIES AUTOMOC ON)
target_link_libraries(iput-client-types-test PRIVATE iput-client Qt6::Test)
add_test(NAME iput-client-types COMMAND iput-client-types-test)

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

set(cli_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../cli")
add_executable(iput-cli-arguments-test cli-arguments-test.cpp "${cli_dir}/cli-arguments.cpp")
set_target_properties(iput-cli-arguments-test PROPERTIES AUTOMOC ON)
target_include_directories(iput-cli-arguments-test PRIVATE "${cli_dir}")
target_link_libraries(iput-cli-arguments-test PRIVATE iput-client Qt6::Test)
add_test(NAME iput-cli-arguments COMMAND iput-cli-arguments-test)
