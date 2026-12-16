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
add_iput_core_test(m3u8)
add_iput_core_test(scsi_sysinfo)
add_iput_core_test(device_identity)
add_iput_core_test(backup)
add_iput_core_test(gpod_roundtrip)

find_program(DBUS_RUN_SESSION dbus-run-session)
set(iput_test_bus_args "--dbus-daemon=${CMAKE_CURRENT_SOURCE_DIR}/test-bus-daemon")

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
