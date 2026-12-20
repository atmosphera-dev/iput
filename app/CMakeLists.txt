# SPDX-License-Identifier: GPL-3.0-or-later
include(GNUInstallDirs)

find_package(Qt6 6.8 REQUIRED COMPONENTS QuickControls2)
set(CMAKE_AUTOMOC ON)
qt_add_executable(iput-app main.cpp)
set(qml_files
    qml/Main.qml qml/Sidebar.qml qml/DeviceView.qml qml/IpodDrawing.qml
    qml/DeviceHeaderArt.qml qml/DeviceMiniature.qml qml/LcdContent.qml
    qml/ItemList.qml qml/ListFooterBar.qml qml/ItemRow.qml qml/LibraryView.qml qml/SettingsView.qml
    qml/ColorPicker.qml qml/Theme.qml qml/ActionButton.qml qml/BrowserTabs.qml qml/BrowserListView.qml
    qml/FolderRow.qml qml/ProgressLine.qml qml/SourceButton.qml qml/DevicePicker.qml
    qml/OperationNotices.qml qml/DeviceProblems.qml
    qml/OverlayDialog.qml qml/EditItemDialog.qml qml/ArtworkTile.qml qml/NoticeStrip.qml
    qml/InputFrame.qml qml/EmptyState.qml qml/AddFolderControl.qml qml/FolderKindPicker.qml
    qml/BackgroundProgressStrip.qml qml/NullStateView.qml qml/DeviceWizard.qml
    qml/ChoiceRadio.qml qml/VideoFramingCards.qml qml/PlugActionPicker.qml qml/AccentPicker.qml
    qml/AudioPreviewBar.qml qml/VideoPreviewDialog.qml qml/PreviewControls.qml qml/VolumePopup.qml qml/MetadataBadge.qml
    qml/ChoiceBox.qml qml/ChoicePopup.qml qml/ChoiceDelegate.qml qml/AppToolTip.qml qml/AppTextField.qml
    qml/AppScrollBar.qml qml/AppScrollView.qml qml/DialogActions.qml qml/SeekSlider.qml qml/AppSwitch.qml
    qml/FormRow.qml qml/DevicePreviewColumn.qml qml/SyncEjectLink.qml)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS data/eoe-colors.json)
file(READ data/eoe-colors.json iput_palette_json)
configure_file(qml/Palette.qml.in Palette.qml @ONLY)
list(APPEND qml_files "${CMAKE_CURRENT_BINARY_DIR}/Palette.qml")
foreach(file IN LISTS qml_files)
    get_filename_component(name "${file}" NAME)
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${name}")
endforeach()
set_source_files_properties(qml/Theme.qml
    "${CMAKE_CURRENT_BINARY_DIR}/Palette.qml" PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(iput-app URI IPut.App VERSION 1.0 RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/IPut/App"
    IMPORT_PATH "${CMAKE_BINARY_DIR}"
    QML_FILES ${qml_files}
    SOURCES app-icon.h app-icon.cpp portal-chooser.h portal-chooser.cpp
            bridge/app-session.h bridge/app-session.cpp bridge/device-handle.h bridge/device-handle.cpp
            bridge/browser-model.h bridge/browser-model.cpp bridge/draft-bridge.h bridge/draft-bridge.cpp
            bridge/chooser-bridge.h bridge/chooser-bridge.cpp bridge/settings-bridge.h bridge/settings-bridge.cpp
            bridge/accent-bridge.h bridge/accent-bridge.cpp
            bridge/device-artwork.h bridge/device-artwork.cpp
            bridge/preview-player.h bridge/preview-player.cpp
            preview/video-surface.h preview/video-surface.cpp)
file(GLOB artwork CONFIGURE_DEPENDS "assets/*.svg")
qt_add_resources(iput-app app-assets PREFIX /iput BASE "${CMAKE_CURRENT_SOURCE_DIR}"
     FILES ${artwork}
     assets/null-state-ipod-1x.png assets/null-state-ipod-2x.png
     assets/wordmark.png assets/wordmark@2x.png data/eoe-colors.json)
target_include_directories(iput-app PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/bridge" "${CMAKE_CURRENT_SOURCE_DIR}/preview" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(iput-app PRIVATE iput-client iput-colors iput-dbus-contract iput-playback Qt6::DBus Qt6::Quick Qt6::QuickControls2)

set(icon_dir "${PROJECT_SOURCE_DIR}/data/icons")
foreach(size IN ITEMS 16 32 48 64 128 256 512)
    foreach(variant IN ITEMS plastic-light plastic-dark neon-light neon-dark drawing-light drawing-dark)
        list(APPEND app_icons "${icon_dir}/${variant}/${size}.png")
        install(FILES "${icon_dir}/${variant}/${size}.png"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps"
            RENAME "${IPUT_APP_ID}-${variant}.png")
    endforeach()
    install(FILES "${icon_dir}/plastic-light/${size}.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps"
        RENAME "${IPUT_APP_ID}.png")
endforeach()
qt_add_resources(iput-app app-icons PREFIX /iput/icons BASE "${icon_dir}" FILES ${app_icons})
install(FILES "${icon_dir}/plastic-light/1024.png"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/iput/icons" RENAME "${IPUT_APP_ID}.png")

set(IPUT_DESKTOP_ICON "${IPUT_APP_ID}")
configure_file(org.iput.IPut.desktop "${IPUT_APP_ID}.desktop" @ONLY)
file(READ org.iput.IPut.desktop iput_desktop_entry)
configure_file(desktop-entry.h.in desktop-entry.h @ONLY)
configure_file(org.iput.IPut.service "${IPUT_APP_ID}.service" @ONLY)
install(TARGETS iput-app RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_APP_ID}.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_APP_ID}.service"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/services")
