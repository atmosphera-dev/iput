# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

set(bus dbus-send --session --print-reply --dest=org.freedesktop.DBus /org/freedesktop/DBus)
set(service "$ENV{IPUT_TEST_DBUS_SERVICE}")
if(NOT service)
    message(FATAL_ERROR "No generated test service name")
endif()

# Report a leak without actually starting the installed daemon on a broken bus.
execute_process(COMMAND ${bus} org.freedesktop.DBus.ListActivatableNames
    RESULT_VARIABLE status OUTPUT_VARIABLE names ERROR_VARIABLE error)
string(FIND "${names}" "\"${service}\"" activated_name)
if(NOT status STREQUAL "0" OR NOT activated_name EQUAL -1)
    message(FATAL_ERROR "Test bus cannot rule out activation of ${service}:\n${names}${error}")
endif()

execute_process(COMMAND ${bus} org.freedesktop.DBus.StartServiceByName "string:${service}" uint32:0
    RESULT_VARIABLE status OUTPUT_VARIABLE reply ERROR_VARIABLE error)
if(status STREQUAL "0" OR NOT error MATCHES "org[.]freedesktop[.]DBus[.]Error[.]ServiceUnknown:")
    message(FATAL_ERROR "Expected ServiceUnknown for ${service}, got (${status}):\n${reply}${error}")
endif()
message(STATUS "${service}: ${error}")

execute_process(COMMAND dbus-send --system --print-reply --dest=org.freedesktop.DBus
    /org/freedesktop/DBus org.freedesktop.DBus.ListNames
    RESULT_VARIABLE status OUTPUT_VARIABLE names ERROR_VARIABLE error)
if(NOT status STREQUAL "0" OR names MATCHES "org[.]freedesktop[.]UDisks2")
    message(FATAL_ERROR "Expected a private system bus: ${status}\n${names}${error}")
endif()
if("$ENV{DBUS_SESSION_BUS_ADDRESS}" STREQUAL "$ENV{DBUS_SYSTEM_BUS_ADDRESS}")
    message(FATAL_ERROR "The private system and session buses must be distinct")
endif()
