// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import IPut.App

ApplicationWindow {
    id: window
    title: "iPut"
    width: Theme.windowWidth
    height: Theme.windowHeight
    minimumWidth: Theme.minimumWidth
    minimumHeight: Theme.minimumHeight
    color: Theme.page
    visible: true

    property int page: 0
    property string selectedGuid: ""
    readonly property var devices: IputBus.devices
    readonly property Device selectedDevice: IputBus.deviceAt(IputBus.devicePath(selectedGuid))
    readonly property bool appLoaded: IputBus.ready && folderItems.loaded
                                       && (selectedDevice === null || deviceScreen.loaded)

    AppIcon {
        id: icons
        targetWindow: window
        style: IputBus.appIconStyle
    }

    ItemView {
        id: folderItems
        library: true
        view: "folders"
    }

    RowLayout {
        anchors.fill: parent
        spacing: Theme.zero

        Sidebar {
            Layout.preferredWidth: Theme.railWidth
            Layout.fillHeight: true
            devices: window.devices
            selectedDevice: window.selectedDevice
            page: window.page
            folderCount: IputBus.librarySummary
            appIconSource: icons.source
            onDevicePicked: guid => {
                window.selectedGuid = guid
                window.page = 0
            }
            onLibraryPicked: window.page = 1
            onSettingsPicked: window.page = 2
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.zero
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: window.page
                DeviceView { id: deviceScreen; device: window.selectedDevice; folders: folderItems }
                LibraryView { devices: window.devices; defaultDevice: window.selectedDevice; folders: folderItems }
                SettingsView { devices: window.devices; folders: folderItems; appIcon: icons }
            }
            OperationNotices {
                active: window.page === 2 || (window.page === 0 && window.selectedDevice === null)
                Layout.fillWidth: true
                modelSource: IputBus.notices
            }
        }
    }
}
