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
    palette.highlight: accent
    palette.highlightedText: AccentColors.ink(accent)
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
    palette.inactive.highlight: accent
    palette.inactive.highlightedText: AccentColors.ink(accent)
    palette.inactive.placeholderText: Theme.muted

    property int page: 0
    property string selectedGuid: ""
    readonly property var devices: AppSession.devices.paths
    readonly property DeviceHandle selectedDevice: {
        const paths = AppSession.devices.paths
        return paths.length ? AppSession.selectedDevice(selectedGuid) : null
    }
    readonly property bool showNullState: AppSession.ready && devices.length === 0
    readonly property DeviceHandle pageDevice: page === 1 ? libraryScreen.targetDevice
        : page === 2 ? settingsScreen.device : selectedDevice
    readonly property color accent: AccentColors.resolve(pageDevice?.accentColor ?? "")
    Binding { target: AppSession; property: "foldersLoaded"; value: folderItems.loaded }
    Binding { target: AppSession; property: "selectedPageLoaded"; value: window.selectedDevice !== null && deviceScreen.loaded }
    Binding { target: AppSession; property: "nullPageVisible"; value: emptyDevice.visible }
    Binding { target: AppSession.status; property: "pageDevice"; value: window.pageDevice }
    Binding { target: AppSession; property: "devicePageVisible"; value: window.page === 0 && window.active }
    Binding { target: AppSession.notices; property: "windowActive"; value: window.active }
    Binding { target: AppSession.notices; property: "undoSource"; value: window.page === 1
        ? libraryScreen.noticeBrowser : window.page === 0 ? deviceScreen.noticeBrowser : null }
    onClosing: event => {
        event.accepted = deviceScreen.playlistDraft.requestClose()
        if (event.accepted) {
            AppSession.firstImportDevice?.dismissFirstImport()
            mediaPreview.stop()
        }
    }
    Connections {
        target: deviceScreen.playlistDraft
        function onCloseApproved() { window.close() }
    }

    PreviewPlayer { id: mediaPreview }

    footer: BackgroundProgressStrip { status: AppSession.status }

    function showDevice(guid: string) {
        AppSession.chooser.requestDevice(guid)
    }

    Connections {
        target: AppSession.chooser
        function onDeviceRequested(guid: string) {
            window.selectedGuid = guid
            window.page = 0
        }
    }

    AppIcon {
        id: icons
        targetWindow: window
        style: AppSession.appIconStyle
    }

    BrowserModel {
        id: folderItems
        library: true
        Component.onCompleted: selectView("folders")
    }

    RowLayout {
        anchors.fill: parent
        spacing: Theme.zero

        Sidebar {
            Layout.preferredWidth: Theme.railWidth
            Layout.fillHeight: true
            devices: AppSession.devices
            selectedDevice: window.selectedDevice
            page: window.page
            folderCount: AppSession.librarySummary
            onDevicePicked: guid => window.showDevice(guid)
            onLibraryPicked: window.page = 1
            onSettingsPicked: window.page = 2
            onCloseRequested: window.close()
        }

        Item {
            id: pageArea
            Layout.fillWidth: true
            Layout.fillHeight: true
            StackLayout {
                anchors.fill: parent
                currentIndex: window.page
                StackLayout {
                    currentIndex: window.showNullState ? 1 : 0
                    DeviceView {
                        id: deviceScreen
                        device: window.selectedDevice
                        folders: folderItems
                        preview: mediaPreview
                        noticeClearance: floatingNotice.visible ? floatingNotice.collapsedHeight + 2 * Theme.gap : 0
                    }
                    NullStateView {
                        id: emptyDevice
                        onLibrarySettingsRequested: {
                            settingsScreen.showLibraryFolders()
                            window.page = 2
                        }
                    }
                }
                LibraryView {
                    id: libraryScreen
                    defaultDevice: window.selectedDevice
                    folders: folderItems
                    preview: mediaPreview
                    noticeClearance: floatingNotice.visible ? floatingNotice.collapsedHeight + 2 * Theme.gap : 0
                }
                    SettingsView {
                        id: settingsScreen
                        folders: folderItems
                    appIcon: icons
                }
            }
            OperationNotices {
                id: floatingNotice
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Theme.gap + (window.page === 1 ? libraryScreen.noticeFooterHeight
                    : window.page === 0 ? deviceScreen.noticeFooterHeight : 0)
                width: Math.min(Math.ceil(implicitWidth), parent.width - 2 * Theme.gap)
                maximumBodyHeight: pageArea.height * 0.4
                modelSource: AppSession.notices
            }
        }
    }
    NoticeProblems { modelSource: AppSession.notices }
    FirstImportDialog {
        device: AppSession.firstImportDevice
        permitted: window.visible && !(window.page === 0 && (window.selectedDevice?.needsSetup ?? false))
    }
}
