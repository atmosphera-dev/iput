# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

function(check_fixture name text expected file)
    file(MAKE_DIRECTORY "${FIXTURE_DIR}/${name}")
    file(WRITE "${FIXTURE_DIR}/${name}/${file}.qml" "${text}\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DQML_DIR=${FIXTURE_DIR}/${name}" -P "${CHECKER}"
        RESULT_VARIABLE status ERROR_VARIABLE diagnostic)
    string(REGEX REPLACE "[ \t\r\n]+" " " diagnostic "${diagnostic}")
    if(expected STREQUAL "")
        if(NOT status EQUAL 0)
            message(FATAL_ERROR "${name} should pass: ${diagnostic}")
        endif()
    elseif(status EQUAL 0 OR NOT diagnostic MATCHES "${expected}")
        message(FATAL_ERROR "${name} did not fail with '${expected}': ${diagnostic}")
    endif()
endfunction()

check_fixture(theme [=[QtObject { property color ink: "#010203" }]=] "" Theme)
check_fixture(default-resolver [=[Item { color: AccentColors.resolve("") }]=] "" Main)
check_fixture(default-removed "Item { color: Theme.defaultAccent }" "Theme.defaultAccent" Main)
check_fixture(artwork "Item { color: Theme.brandOrange }" "" IpodDrawing)
check_fixture(palette [=[Item { color: palette.highlight; property string label: "Qt.rgba(" /* "#123" */ }]=] "" Example)
check_fixture(hex [=[Item { color: "#FF5000" }]=] "color literal" Example)
check_fixture(short-hex [=[Item { color: '#acf' }]=] "color literal" Example)
foreach(function IN ITEMS rgba hsla hsva)
    check_fixture(${function} "Item { color: Qt . ${function}(0, 0, 0, 1) }" "color literal" Example)
endforeach()
check_fixture(default-outside "Item { color: Theme.defaultAccent }" "Theme.defaultAccent" Example)
check_fixture(brand-outside "Item { color: Theme.brandOrange }" "Theme.brandOrange" Example)
check_fixture(conditional-left "Item { anchors.left: checked ? undefined : parent.left }" "conditional anchors" Example)
check_fixture(conditional-right "Item { anchors.right: checked ? parent.right : undefined }" "conditional anchors" Example)
check_fixture(grouped-anchor "Item { anchors { top: checked ? parent.top : undefined } }" "conditional anchors" Example)
check_fixture(next-binding [=[Item {
    anchors.left: parent.left
    property var payload: enabled ? 1 : undefined
}]=] "" Example)
check_fixture(position "Item { x: checked ? parent.width - width : 0 }" "" Example)
