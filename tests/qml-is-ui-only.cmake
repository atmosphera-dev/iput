# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

file(GLOB qml_files "${QML_DIR}/*.qml")
if(NOT qml_files)
    message(FATAL_ERROR "No QML files in ${QML_DIR}")
endif()

function(qml_code_only output contents)
    # Replace matched literals and comments together so punctuation within
    # one token cannot start another token. Keep token boundaries intact.
    set(comment "//[^\r\n]*|/\\*([^*]|\\*+[^*/])*\\*+/")
    set(quoted [=["([^"\\]|\\.)*"|'([^'\\]|\\.)*'|`([^`\\]|\\.)*`]=])
    string(REGEX REPLACE "${comment}|${quoted}" " " code "${contents}")
    set(${output} "${code}" PARENT_SCOPE)
endfunction()

foreach(path IN LISTS qml_files)
    file(READ "${path}" contents)
    qml_code_only(code "${contents}")
    if(code MATCHES "import[ \t]+DBus|IputBus|IputSession|\\.send[ \t]*\\(|callMethod|BusNames|UpdateSettings|SettingsRevision")
        message(FATAL_ERROR "${path}: QML must not use D-Bus client code (${CMAKE_MATCH_0})")
    endif()
    if(code MATCHES "(property[ \t\r\n]+(list[ \t\r\n]*<[ \t\r\n]*)?|:[ \t\r\n]*)(App\\.)?(Device|Job)([ \t:{>\r\n]|$)|(^|[^A-Za-z0-9_.])(App\\.)?(Device|Job)[ \t\r\n]*\\{")
        message(FATAL_ERROR "${path}: QML must not use a retired proxy type (${CMAKE_MATCH_0})")
    endif()
    # Async context belongs in the bridge: generation, pendingRequest,
    # requestToken, and owner === / owner !== comparisons.
    if(code MATCHES "[Gg]eneration|pendingRequest|requestToken|owner[ \t\r\n]*(!==|===)")
        message(FATAL_ERROR "${path}: QML must not correlate requests or sessions (${CMAKE_MATCH_0})")
    endif()
endforeach()
