# SPDX-License-Identifier: GPL-3.0-or-later
include(GNUInstallDirs)

find_package(Qt6 6.8 REQUIRED COMPONENTS QuickControls2)
set(CMAKE_AUTOMOC ON)
qt_add_executable(iput-app main.cpp)
set(qml_files
    qml/Main.qml qml/Sidebar.qml qml/DeviceView.qml
    qml/DeviceHeaderArt.qml qml/DeviceMiniature.qml qml/LcdContent.qml
    qml/ItemList.qml qml/ListFooterBar.qml qml/ItemRow.qml qml/LibraryView.qml qml/SettingsView.qml
    qml/ContentTypeBar.qml qml/BreadcrumbBar.qml qml/LibraryTrashDialog.qml qml/FirstSyncDialog.qml
    qml/DeviceChoiceDialog.qml qml/FirstImportDialog.qml
    qml/FileSystemRow.qml qml/LibraryPath.qml qml/SortButton.qml qml/PlaysLane.qml
    qml/ColorPicker.qml qml/Theme.qml qml/ActionButton.qml qml/BrowserTabs.qml qml/BrowserListView.qml
    qml/FolderRow.qml qml/ProgressLine.qml qml/SourceButton.qml qml/DevicePicker.qml
    qml/OperationNotices.qml qml/DeviceProblems.qml
    qml/OverlayDialog.qml qml/EditItemDialog.qml qml/PlaylistEditor.qml qml/ArtworkTile.qml
    qml/NoticeRow.qml qml/NoticeCount.qml qml/NoticeProblems.qml
    qml/InputFrame.qml qml/EmptyState.qml qml/AddFolderControl.qml qml/FolderKindPicker.qml
    qml/FolderAction.qml qml/FolderKindMenu.qml qml/LibraryFolderList.qml
    qml/BackgroundProgressStrip.qml qml/FixButton.qml qml/NullStateView.qml qml/DeviceWizard.qml
    qml/ChoiceRadio.qml qml/VideoFramingCards.qml qml/PlugActionPicker.qml qml/BackupPolicyPicker.qml qml/AudioFormatPicker.qml qml/AccentPicker.qml
    qml/AudioPreviewBar.qml qml/VideoPreviewDialog.qml qml/PreviewControls.qml qml/VolumePopup.qml qml/MetadataBadge.qml
    qml/ChoiceBox.qml qml/ChoicePopup.qml qml/ChoiceDelegate.qml qml/AppToolTip.qml qml/AppTextField.qml
    qml/AppScrollBar.qml qml/AppScrollView.qml qml/DialogActions.qml qml/SeekSlider.qml qml/AppSwitch.qml
    qml/FormRow.qml qml/DevicePreviewColumn.qml qml/LcdMenu.qml qml/SyncEjectLink.qml qml/SvgImage.qml)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS data/eoe-colors.json)
file(READ data/eoe-colors.json iput_palette_json)
configure_file(qml/Palette.qml.in Palette.qml @ONLY)
configure_file(palette-data.h.in palette-data.h @ONLY)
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
            bridge/playlist-draft.h bridge/playlist-draft.cpp
            bridge/chooser-bridge.h bridge/chooser-bridge.cpp bridge/settings-bridge.h bridge/settings-bridge.cpp
            bridge/accent-bridge.h bridge/accent-bridge.cpp
            bridge/device-artwork.h bridge/device-artwork.cpp
            bridge/preview-player.h bridge/preview-player.cpp
            bridge/file-manager-reveal.h bridge/file-manager-reveal.cpp
            preview/video-surface.h preview/video-surface.cpp)
file(GLOB artwork CONFIGURE_DEPENDS "assets/*.svg")
list(APPEND artwork
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/null-state-ipod-1x.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/null-state-ipod-2x.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/wordmark.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/wordmark@2x.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/data/eoe-colors.json")
qt_add_resources(iput-app app-assets PREFIX /iput BASE "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES ${artwork})
set(IPUT_APP_ASSET_FILES "${artwork}" PARENT_SCOPE)
target_include_directories(iput-app PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/bridge" "${CMAKE_CURRENT_SOURCE_DIR}/preview" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(iput-app PRIVATE iput-client iput-colors iput-dbus-contract iput-playback Qt6::DBus Qt6::Quick Qt6::QuickControls2)

set(icon_dir "${CMAKE_CURRENT_SOURCE_DIR}/icons")
foreach(size IN ITEMS 16 24 32 48 64 128 256 512 1024)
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
set(IPUT_APP_ICON_FILES "${app_icons}" PARENT_SCOPE)

set(IPUT_DESKTOP_ICON "${IPUT_APP_ID}")
configure_file("${IPUT_APP_ID}.desktop" "${IPUT_APP_ID}.desktop" @ONLY)
file(READ "${IPUT_APP_ID}.desktop" iput_desktop_entry)
configure_file(desktop-entry.h.in desktop-entry.h @ONLY)
configure_file("${IPUT_APP_ID}.service" "${IPUT_APP_ID}.service" @ONLY)
install(TARGETS iput-app RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_APP_ID}.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${IPUT_APP_ID}.service"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/services")
