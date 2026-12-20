# SPDX-License-Identifier: GPL-3.0-or-later
foreach(unit IN ITEMS logic sync presentation device_queue item_outcomes)
    add_executable(tst_daemon_${unit} tst_${unit}.cpp)
    set_target_properties(tst_daemon_${unit} PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_daemon_${unit} PRIVATE iput-daemon Qt6::Test)
    if((unit STREQUAL "device_queue" OR unit STREQUAL "logic") AND DBUS_RUN_SESSION)
        add_test(NAME iput-daemon-${unit} COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
            $<TARGET_FILE:tst_daemon_${unit}>)
    else()
        add_test(NAME iput-daemon-${unit} COMMAND tst_daemon_${unit})
    endif()
endforeach()

if(DBUS_RUN_SESSION)
    add_executable(tst_daemon_library_upgrade tst_library_upgrade.cpp)
    set_target_properties(tst_daemon_library_upgrade PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_daemon_library_upgrade PRIVATE iput-daemon Qt6::Test PkgConfig::SQLITE3)
    add_test(NAME iput-daemon-library-upgrade COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
        $<TARGET_FILE:tst_daemon_library_upgrade>)
    add_executable(tst_daemon_profile_upgrade tst_profile_upgrade.cpp)
    set_target_properties(tst_daemon_profile_upgrade PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_daemon_profile_upgrade PRIVATE iput-daemon Qt6::Test)
    target_compile_definitions(tst_daemon_profile_upgrade PRIVATE
        IPUT_UPGRADE_FIXTURES="${PROJECT_SOURCE_DIR}/tests/fixtures/profiles"
        IPUT_UPGRADE_DAEMON="$<TARGET_FILE:iputd>")
    add_dependencies(tst_daemon_profile_upgrade iputd)
    add_test(NAME iput-daemon-profile-upgrade COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
        $<TARGET_FILE:tst_daemon_profile_upgrade>)
    add_executable(tst_udisks_watcher tst_udisks_watcher.cpp)
    set_target_properties(tst_udisks_watcher PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_udisks_watcher PRIVATE iput-daemon Qt6::Test)
    add_test(NAME iput-udisks-watcher COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
        $<TARGET_FILE:tst_udisks_watcher>)
    add_executable(tst_fake_iputd tst_fake_iputd.cpp)
    set_target_properties(tst_fake_iputd PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_fake_iputd PRIVATE iput-fake-fixture Qt6::Test)
    add_test(NAME iput-fake-iputd COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} --
        $<TARGET_FILE:tst_fake_iputd>)
endif()
