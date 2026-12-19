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
    palette.window: Theme.page
    palette.windowText: Theme.ink
    palette.base: Theme.field
    palette.alternateBase: Theme.hover
    palette.text: Theme.ink
    palette.button: Theme.field
    palette.buttonText: Theme.ink
    palette.mid: Theme.ruleStrong
    palette.highlight: Theme.sky
    palette.highlightedText: Theme.skyInk
    palette.placeholderText: Theme.muted
    palette.toolTipBase: Theme.field
    palette.toolTipText: Theme.ink
    palette.disabled.windowText: Theme.disabledInk
    palette.disabled.base: Theme.disabledSurface
    palette.disabled.text: Theme.disabledInk
    palette.disabled.button: Theme.disabledSurface
    palette.disabled.buttonText: Theme.disabledInk
    palette.disabled.placeholderText: Theme.disabledInk
    palette.inactive.windowText: Theme.ink
    palette.inactive.base: Theme.field
    palette.inactive.text: Theme.ink
    palette.inactive.button: Theme.field
    palette.inactive.buttonText: Theme.ink
    palette.inactive.highlight: Theme.sky
    palette.inactive.highlightedText: Theme.skyInk
    palette.inactive.placeholderText: Theme.muted

    property int page: 0
    property string selectedGuid: ""
    property string pendingDeviceGuid: ""
    readonly property var devices: IputBus.devices
    readonly property Device selectedDevice: IputBus.deviceAt(IputBus.devicePath(selectedGuid))
    readonly property bool showNullState: IputBus.ready && devices.length === 0
    readonly property Device pageDevice: page === 1 ? libraryScreen.targetDevice
        : page === 2 ? settingsScreen.device : selectedDevice
    readonly property Device progressDevice: IputBus.backgroundDevice(pageDevice, false)
    readonly property Job libraryScan: IputBus.libraryScanJob
    readonly property Device retryDevice: IputBus.backgroundDevice(pageDevice, true)
    readonly property bool appLoaded: IputBus.ready && folderItems.loaded
                                       && (showNullState ? emptyDevice.visible
                                            : selectedDevice !== null && deviceScreen.loaded)
    onClosing: mediaPreview.stop()

    MediaPreviewPlayer { id: mediaPreview }

    footer: BackgroundProgressStrip {
        device: window.progressDevice ?? (window.libraryScan ? null : window.retryDevice)
        libraryJob: window.progressDevice ? null : window.libraryScan
        includeDeviceName: device !== window.pageDevice
        backupHint: device?.needsSetup ? "Safe to finish setup while this runs" : ""
    }

    function showDevice(guid: string) {
        if (PortalChooser.busy) {
            pendingDeviceGuid = guid
            return
        }
        pendingDeviceGuid = ""
        selectedGuid = guid
        page = 0
    }

    function resumeDeviceRequest() {
        if (pendingDeviceGuid !== "" && !PortalChooser.busy)
            showDevice(pendingDeviceGuid)
    }

    Connections {
        target: PortalChooser
        function onBusyChanged() {
            // The chooser signals busy=false just before it delivers the folder.
            if (!PortalChooser.busy)
                Qt.callLater(window.resumeDeviceRequest)
        }
    }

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
            onDevicePicked: guid => window.showDevice(guid)
            onHomePicked: window.page = 0
            onLibraryPicked: window.page = 1
            onSettingsPicked: window.page = 2
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.zero
            OperationNotices {
                Layout.fillWidth: true
                maximumBodyHeight: window.height / 4
                modelSource: IputBus.notices
            }
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: window.page
                StackLayout {
                    currentIndex: window.showNullState ? 1 : 0
                    DeviceView {
                        id: deviceScreen
                        device: window.selectedDevice
                        folders: folderItems
                        preview: mediaPreview
                        onCloseRequested: window.close()
                    }
                    NullStateView {
                        id: emptyDevice
                        onLibraryRequested: window.page = 1
                        onCloseRequested: window.close()
                    }
                }
                LibraryView {
                    id: libraryScreen
                    devices: window.devices
                    defaultDevice: window.selectedDevice
                    folders: folderItems
                    preview: mediaPreview
                    onCloseRequested: window.close()
                }
                SettingsView {
                    id: settingsScreen
                    devices: window.devices
                    folders: folderItems
                    appIcon: icons
                    onCloseRequested: window.close()
                }
            }
        }
    }
}
