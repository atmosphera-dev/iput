# SPDX-License-Identifier: GPL-3.0-or-later
include(GNUInstallDirs)

find_package(Qt6 6.8 REQUIRED COMPONENTS QuickControls2)
set(CMAKE_AUTOMOC ON)
qt_add_executable(iput-app main.cpp)
set(qml_files
    qml/Main.qml qml/Sidebar.qml qml/DeviceView.qml qml/IpodDrawing.qml
    qml/ItemList.qml qml/ItemRow.qml qml/LibraryView.qml qml/SettingsView.qml
    qml/ColorPicker.qml qml/Theme.qml qml/ActionButton.qml qml/BrowserTabs.qml
    qml/FolderRow.qml qml/ProgressLine.qml qml/SourceButton.qml qml/IputBus.qml qml/DevicePicker.qml
    qml/Device.qml qml/ItemView.qml qml/IputSession.qml qml/Job.qml qml/OperationNotices.qml
    qml/OverlayDialog.qml)
# dbus/ is configured first; read the same definitions as its C++ header.
foreach(variable IN ITEMS IPUT_ROOT_PATH IPUT_DEVICES_PATH IPUT_JOBS_PATH
                          IPUT_DEVICE_INTERFACE IPUT_JOB_INTERFACE)
    get_directory_property(${variable} DIRECTORY "${PROJECT_SOURCE_DIR}/dbus" DEFINITION ${variable})
    if(NOT ${variable})
        message(FATAL_ERROR "Missing D-Bus contract variable ${variable}")
    endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS data/eoe-colors.json)
file(READ data/eoe-colors.json iput_palette_json)
configure_file(qml/BusNames.qml.in BusNames.qml @ONLY)
configure_file(qml/Palette.qml.in Palette.qml @ONLY)
list(APPEND qml_files "${CMAKE_CURRENT_BINARY_DIR}/BusNames.qml" "${CMAKE_CURRENT_BINARY_DIR}/Palette.qml")
foreach(file IN LISTS qml_files)
    get_filename_component(name "${file}" NAME)
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${name}")
endforeach()
set_source_files_properties(qml/Theme.qml qml/IputBus.qml "${CMAKE_CURRENT_BINARY_DIR}/BusNames.qml"
    "${CMAKE_CURRENT_BINARY_DIR}/Palette.qml" PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(iput-app URI IPut.App VERSION 1.0 RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/IPut/App"
    IMPORT_PATH "${CMAKE_BINARY_DIR}"
    QML_FILES ${qml_files})
file(GLOB artwork CONFIGURE_DEPENDS "assets/*.svg" "assets/*.jpg")
qt_add_resources(iput-app app-assets PREFIX /iput BASE "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES ${artwork} data/eoe-colors.json)
target_link_libraries(iput-app PRIVATE iput-dbus-contract Qt6::DBus Qt6::Quick Qt6::QuickControls2)

configure_file(org.iput.IPut.desktop "${IPUT_APP_ID}.desktop" @ONLY)
configure_file(org.iput.IPut.service "${IPUT_APP_ID}.service" @ONLY)
install(TARGETS iput-app RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_APP_ID}.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_APP_ID}.service"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/services")
install(FILES assets/logo.svg DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
    RENAME "${IPUT_APP_ID}.svg")
install(FILES assets/placeholder-app-icon-light.jpg assets/placeholder-app-icon-dark.jpg
    assets/placeholder-logo-30pin.jpg DESTINATION "${CMAKE_INSTALL_DATADIR}/iput/assets")
