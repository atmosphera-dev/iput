# SPDX-License-Identifier: GPL-3.0-or-later
include(GNUInstallDirs)

qt_add_dbus_adaptor(adaptors "${IPUT_DBUS_ROOT_XML}"
    "${CMAKE_CURRENT_SOURCE_DIR}/service.h" iput::daemon::Service root_adaptor RootAdaptor)
qt_add_dbus_adaptor(adaptors "${IPUT_DBUS_DEVICE_XML}"
    "${CMAKE_CURRENT_SOURCE_DIR}/device-object.h" iput::daemon::DeviceObject device_adaptor DeviceAdaptor)
qt_add_dbus_adaptor(adaptors "${IPUT_DBUS_JOB_XML}"
    "${CMAKE_CURRENT_SOURCE_DIR}/job-object.h" iput::daemon::JobObject job_adaptor JobAdaptor)
qt_add_dbus_adaptor(adaptors "${PROJECT_SOURCE_DIR}/dbus/object-manager.xml"
    "${CMAKE_CURRENT_SOURCE_DIR}/bus-object.h" iput::daemon::ManagedRoot object_manager_adaptor ObjectManagerAdaptor)

add_library(iput-daemon STATIC
    ${adaptors}
    bus-object.cpp bus-object.h
    clock.cpp clock.h
    connect-timing.cpp connect-timing.h
    device-object.cpp device-object.h
    first-sync.cpp first-sync.h
    job-object.cpp job-object.h
    logic.cpp logic.h
    media-work-gate.cpp media-work-gate.h
    memory-report.cpp memory-report.h
    progress-mailbox.cpp progress-mailbox.h
    presentation.cpp presentation.h
    service.cpp service.h
    settings.cpp settings.h
    staging-watcher.cpp staging-watcher.h
    sync.cpp sync.h
    udisks-watcher.cpp udisks-watcher.h
    work.cpp work.h
)
set_target_properties(iput-daemon PROPERTIES AUTOMOC ON)
target_include_directories(iput-daemon PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(iput-daemon PUBLIC iput-core iput-dbus-contract Qt6::Core Qt6::DBus PRIVATE iput-colors)
target_compile_definitions(iput-daemon PRIVATE
    IPUT_CLOCK_HELPER="${CMAKE_INSTALL_FULL_LIBEXECDIR}/iput/iput-set-ipod-clock")

add_executable(iputd main.cpp)
target_link_libraries(iputd PRIVATE iput-daemon)
install(TARGETS iputd RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
