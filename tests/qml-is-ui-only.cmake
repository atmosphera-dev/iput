# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

file(GLOB qml_files "${QML_DIR}/*.qml")
foreach(path IN LISTS qml_files)
    file(READ "${path}" contents)
    if(contents MATCHES "import[ \t]+DBus|IputBus|IputSession|\\.send[ \t]*\\(|callMethod|BusNames|UpdateSettings|SettingsRevision")
        message(FATAL_ERROR "${path}: QML must not use D-Bus client code (${CMAKE_MATCH_0})")
    endif()
    if(contents MATCHES "(property[ \t]+|:[ \t]*)(App\\.)?(Device|Job)([ \t:{\r\n]|$)")
        message(FATAL_ERROR "${path}: QML must not use a retired proxy type (${CMAKE_MATCH_0})")
    endif()
endforeach()
