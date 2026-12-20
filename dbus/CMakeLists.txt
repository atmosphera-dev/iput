# SPDX-License-Identifier: GPL-3.0-or-later
include(GNUInstallDirs)

set(IPUT_APP_ID "io.github.alexindigo.IPut")
set(IPUT_SERVICE_NAME "${IPUT_APP_ID}.Service")
string(REPLACE "." "/" service_path "${IPUT_SERVICE_NAME}")
string(REPLACE "-" "_" service_path "${service_path}")
string(REPLACE "." "/" app_path "${IPUT_APP_ID}")
string(REPLACE "-" "_" app_path "${app_path}")
set(IPUT_ROOT_PATH "/${service_path}")
set(IPUT_DEVICES_PATH "${IPUT_ROOT_PATH}/devices/")
set(IPUT_JOBS_PATH "${IPUT_ROOT_PATH}/jobs/")
set(IPUT_APP_PATH "/${app_path}")
set(IPUT_DEVICE_INTERFACE "${IPUT_APP_ID}.Device")
set(IPUT_JOB_INTERFACE "${IPUT_APP_ID}.Job")
set(IPUT_JOB_REMOVAL_PROBE "${IPUT_APP_ID}.Test.JobRemoval")
set(IPUT_DBUS_HEADER "${CMAKE_CURRENT_BINARY_DIR}/iput-dbus-contract.h")
set(IPUT_DBUS_ROOT_XML "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_SERVICE_NAME}.xml")
set(IPUT_DBUS_DEVICE_XML "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_DEVICE_INTERFACE}.xml")
set(IPUT_DBUS_JOB_XML "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_JOB_INTERFACE}.xml")
configure_file(iput-dbus-contract.h.in "${IPUT_DBUS_HEADER}" @ONLY)
configure_file(root.xml.in "${IPUT_DBUS_ROOT_XML}" @ONLY)
configure_file(device.xml.in "${IPUT_DBUS_DEVICE_XML}" @ONLY)
configure_file(job.xml.in "${IPUT_DBUS_JOB_XML}" @ONLY)
if(BUILD_TESTING)
    configure_file(test-names.env.in iput-test-dbus.env @ONLY)
endif()
add_library(iput-dbus-contract INTERFACE)
target_include_directories(iput-dbus-contract INTERFACE "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}")
set(IPUT_DBUS_XMLS "${IPUT_DBUS_ROOT_XML}" "${IPUT_DBUS_DEVICE_XML}" "${IPUT_DBUS_JOB_XML}")
foreach(variable IN ITEMS IPUT_SERVICE_NAME IPUT_APP_ID IPUT_DBUS_HEADER IPUT_DBUS_ROOT_XML
                          IPUT_DBUS_DEVICE_XML IPUT_DBUS_JOB_XML IPUT_DBUS_XMLS
                          IPUT_ROOT_PATH IPUT_DEVICES_PATH IPUT_JOBS_PATH
                          IPUT_DEVICE_INTERFACE IPUT_JOB_INTERFACE IPUT_APP_PATH)
    set(${variable} "${${variable}}" PARENT_SCOPE)
endforeach()

configure_file(iputd.service.in "${IPUT_SERVICE_NAME}.service" @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_SERVICE_NAME}.service"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/services")
install(FILES ${IPUT_DBUS_XMLS} DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/interfaces")
