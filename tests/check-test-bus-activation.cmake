# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

set(bus dbus-send --session --print-reply --dest=org.freedesktop.DBus /org/freedesktop/DBus)
set(service org.iput.IPut1)

# Report a leak without actually starting the installed daemon on a broken bus.
execute_process(COMMAND ${bus} org.freedesktop.DBus.ListActivatableNames
    RESULT_VARIABLE status OUTPUT_VARIABLE names ERROR_VARIABLE error)
if(NOT status STREQUAL "0" OR names MATCHES "\"${service}\"")
    message(FATAL_ERROR "Test bus cannot rule out activation of ${service}:\n${names}${error}")
endif()

execute_process(COMMAND ${bus} org.freedesktop.DBus.StartServiceByName "string:${service}" uint32:0
    RESULT_VARIABLE status OUTPUT_VARIABLE reply ERROR_VARIABLE error)
if(status STREQUAL "0" OR NOT error MATCHES "org[.]freedesktop[.]DBus[.]Error[.]ServiceUnknown:")
    message(FATAL_ERROR "Expected ServiceUnknown for ${service}, got (${status}):\n${reply}${error}")
endif()
message(STATUS "${service}: ${error}")
