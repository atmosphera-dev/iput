# SPDX-License-Identifier: GPL-3.0-or-later
foreach(unit IN ITEMS logic sync presentation device_queue)
    add_executable(tst_daemon_${unit} tst_${unit}.cpp)
    set_target_properties(tst_daemon_${unit} PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_daemon_${unit} PRIVATE iput-daemon Qt6::Test)
    add_test(NAME iput-daemon-${unit} COMMAND tst_daemon_${unit})
endforeach()
