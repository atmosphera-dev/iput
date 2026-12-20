# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

function(expect_result case accepted content)
    set(dir "${FIXTURE_DIR}/${case}")
    file(MAKE_DIRECTORY "${dir}/playback")
    file(WRITE "${dir}/playback/Fixture.cpp" "${content}")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${dir}" -P "${CHECKER}"
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(accepted AND NOT code EQUAL 0)
        message(SEND_ERROR "${case} should pass but did not: ${err}")
    elseif(NOT accepted AND (code EQUAL 0 OR NOT err MATCHES "detach is banned"))
        message(SEND_ERROR "${case} should fail with detach ban: ${err}")
    endif()
endfunction()

expect_result(other TRUE "void f() { worker.join(); detached(); other.detachLater(); }")
expect_result(dot FALSE "void f() { worker.detach(); }")
expect_result(arrow FALSE "void f() { worker->detach(); }")
expect_result(spaces FALSE "void f() { worker . detach (); }")
expect_result(arrow-space-newline FALSE "void f() { worker -> detach\n(); }")
expect_result(split-lines FALSE "void f() { worker.\n    detach\n    (\n    ); }")
expect_result(tab FALSE "void f() { worker.detach\t(); }")
