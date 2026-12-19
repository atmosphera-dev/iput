# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

function(expect_result case accepted content diagnosis)
    set(dir "${FIXTURE_DIR}/${case}")
    file(MAKE_DIRECTORY "${dir}")
    if(NOT content STREQUAL "")
        file(WRITE "${dir}/Fixture.qml" "${content}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DQML_DIR=${dir}" -P "${CHECKER}"
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(accepted AND NOT code EQUAL 0)
        message(SEND_ERROR "${case} should pass but did not: ${err}")
    elseif(NOT accepted AND (code EQUAL 0 OR NOT err MATCHES "${diagnosis}"))
        message(SEND_ERROR "${case} should fail with '${diagnosis}': ${err}")
    endif()
endfunction()

expect_result(empty FALSE "" "${FIXTURE_DIR}/empty")
expect_result(labels TRUE [=[Item { text: qsTr("7th Generation and \"SettingsRevision\"") }]=] "")
expect_result(comments TRUE [=[// SettingsRevision and pendingRequest
Item { /* import DBus
    Device {} */ property string label: 'generation' }
]=] "")
expect_result(list FALSE "Item { property list<Device> devices }" "retired proxy type")
expect_result(child FALSE "Item { Device {} }" "retired proxy type")
expect_result(qualified FALSE "Item { property App.Job activeJob }" "retired proxy type")
expect_result(bus FALSE "Item { onClicked: callMethod() }" "D-Bus client code")
expect_result(correlation FALSE "Item { property int generation }" "correlate requests")
expect_result(template-bus FALSE [=[Item { property string label: `${callMethod()}` }]=]
    "D-Bus client code")
expect_result(template-correlation FALSE [=[Item { property string label: `${pendingRequest}` }]=]
    "correlate requests")
expect_result(template-text TRUE [=[Item { property string label: `callMethod() pendingRequest` }]=] "")
expect_result(template-escaped TRUE [=[Item {
    property string label: `\`${({text: "pendingRequest}"}).text} \${callMethod()}`
}]=] "")
expect_result(template-nested FALSE [=[Item {
    property string label: `${({text: `label`}).text + callMethod()}`
}]=] "D-Bus client code")
