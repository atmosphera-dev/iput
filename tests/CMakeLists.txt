# SPDX-License-Identifier: GPL-3.0-or-later
function(add_iput_core_test unit)
    add_executable(tst_${unit} tst_${unit}.cpp)
    set_target_properties(tst_${unit} PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_${unit} PRIVATE iput-core Qt6::Test)
    add_test(NAME iput-${unit} COMMAND tst_${unit})
endfunction()

add_iput_core_test(media_kind)
add_iput_core_test(music_video)
add_iput_core_test(artwork)
add_iput_core_test(framing)
add_iput_core_test(encode_recipe)
add_iput_core_test(compatibility)
add_iput_core_test(staging_path)
add_iput_core_test(planner)
add_iput_core_test(plug_action)
add_iput_core_test(device_look)
add_iput_core_test(battery)
add_iput_core_test(m3u8)
add_iput_core_test(scsi_sysinfo)
add_iput_core_test(device_identity)
add_iput_core_test(backup)
add_iput_core_test(gpod_roundtrip)

add_executable(tst_app_icon tst_app_icon.cpp ../app/app-icon.h ../app/app-icon.cpp)
set_target_properties(tst_app_icon PROPERTIES AUTOMOC ON)
target_include_directories(tst_app_icon PRIVATE "${PROJECT_SOURCE_DIR}/app" "${PROJECT_BINARY_DIR}/app")
target_compile_definitions(tst_app_icon PRIVATE IPUT_TEST_DESKTOP_ENTRY="${PROJECT_BINARY_DIR}/app/org.iput.IPut.desktop")
target_link_libraries(tst_app_icon PRIVATE iput-dbus-contract Qt6::DBus Qt6::Quick Qt6::Test)
add_test(NAME iput-app-icon COMMAND tst_app_icon)

add_executable(tst_local_file tst_local_file.cpp ../app/local-file.h)
set_target_properties(tst_local_file PROPERTIES AUTOMOC ON)
target_include_directories(tst_local_file PRIVATE "${PROJECT_SOURCE_DIR}/app")
target_link_libraries(tst_local_file PRIVATE Qt6::Qml Qt6::Test)
add_test(NAME iput-local-file COMMAND tst_local_file)

add_executable(tst_preview_player tst_preview_player.cpp ../app/preview/media-preview-player.cpp
    ../app/preview/video-surface.cpp)
set_target_properties(tst_preview_player PROPERTIES AUTOMOC ON)
target_link_libraries(tst_preview_player PRIVATE iput-preview Qt6::Quick Qt6::Test)
foreach(backend IN ITEMS dummy no-audio-device)
    add_test(NAME iput-preview-player-${backend} COMMAND tst_preview_player)
    set_tests_properties(iput-preview-player-${backend} PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_AUDIODRIVER=${backend}")
endforeach()

find_program(DBUS_RUN_SESSION dbus-run-session)
set(iput_test_bus_args "--dbus-daemon=${CMAKE_CURRENT_SOURCE_DIR}/test-bus-daemon")

if(DBUS_RUN_SESSION)
    add_executable(tst_portal_chooser tst_portal_chooser.cpp ../app/portal-chooser.h ../app/portal-chooser.cpp)
    set_target_properties(tst_portal_chooser PROPERTIES AUTOMOC ON)
    target_include_directories(tst_portal_chooser PRIVATE "${PROJECT_SOURCE_DIR}/app")
    target_link_libraries(tst_portal_chooser PRIVATE Qt6::DBus Qt6::Qml Qt6::Test)
    add_test(NAME iput-portal-chooser COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} -- $<TARGET_FILE:tst_portal_chooser>)
    set_tests_properties(iput-portal-chooser PROPERTIES TIMEOUT 30)
endif()

if(DBUS_RUN_SESSION)
    foreach(state IN ITEMS idle syncing disconnected backup null wizard failed-import scanning-library)
        add_test(NAME iput-app-cold-load-${state}
            COMMAND "${DBUS_RUN_SESSION}" ${iput_test_bus_args} -- bash
                "${CMAKE_CURRENT_SOURCE_DIR}/app-cold-load"
                $<TARGET_FILE:iput-app> $<TARGET_FILE:fake-iputd> --state ${state})
        set_tests_properties(iput-app-cold-load-${state} PROPERTIES TIMEOUT 30)
    endforeach()
    set_tests_properties(iput-app-cold-load-idle PROPERTIES ENVIRONMENT "IPUT_CHECK_LIVE_ICON=1")
endif()

add_test(NAME qml-is-ui-only COMMAND "${CMAKE_COMMAND}"
    "-DQML_DIR=${PROJECT_SOURCE_DIR}/app/qml" -P "${CMAKE_CURRENT_SOURCE_DIR}/qml-is-ui-only.cmake")

add_subdirectory(media)
add_subdirectory(library)
add_subdirectory(client)
add_subdirectory(daemon)

set(IPUT_DBUS_API_CURRENT "${PROJECT_SOURCE_DIR}/dbus/dbus-api-current.md" CACHE FILEPATH
    "Current iPut API Markdown reference checked against the XML")
add_test(NAME iput-dbus-contract COMMAND "${CMAKE_COMMAND}"
    "-DHEADER=${IPUT_DBUS_HEADER}" "-DROOT_XML=${IPUT_DBUS_ROOT_XML}"
    "-DDEVICE_XML=${IPUT_DBUS_DEVICE_XML}" "-DJOB_XML=${IPUT_DBUS_JOB_XML}"
    "-DOBJECT_MANAGER_XML=${PROJECT_SOURCE_DIR}/dbus/object-manager.xml"
    "-DAPI_CURRENT=${IPUT_DBUS_API_CURRENT}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/dbus-contract.cmake")

add_test(NAME iput-configure-without-qt-test COMMAND "${CMAKE_COMMAND}"
    -S "${PROJECT_SOURCE_DIR}" -B "${CMAKE_CURRENT_BINARY_DIR}/without-qt-test"
    -G "${CMAKE_GENERATOR}" "-DQt6_DIR=${Qt6_DIR}"
    -DBUILD_TESTING=OFF -DCMAKE_DISABLE_FIND_PACKAGE_Qt6Test=TRUE)
