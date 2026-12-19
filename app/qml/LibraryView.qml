// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property MediaPreviewPlayer preview
    required property var devices
    required property DeviceHandle defaultDevice
    required property ItemView folders
    property string targetPath: ""
    readonly property DeviceHandle targetDevice: {
        const paths = AppSession.devices.paths
        return paths.includes(targetPath) ? AppSession.deviceAt(targetPath) : defaultDevice
    }
    property string tab: "albums"
    readonly property bool noFolders: folders.loaded && !folders.hasRows
    readonly property bool showBrowser: !noFolders && folders.readError === ""
    readonly property color accent: targetDevice && targetDevice.accentColor ? targetDevice.accentColor : Theme.sky
    spacing: Theme.zero

    ItemView { id: libraryItems; device: screen.targetDevice; view: screen.tab; library: true }
    ItemView { id: videos; view: "music-videos"; library: true }

    Rectangle {
        Layout.fillWidth: true
        color: Theme.canvas
        implicitHeight: band.implicitHeight
        ColumnLayout {
            id: band
            anchors.fill: parent
            spacing: Theme.zero
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.contentInset
                Layout.rightMargin: Theme.contentInset
                Layout.topMargin: Theme.bandTop
                Layout.bottomMargin: Theme.pageBottom
                spacing: Theme.bandGap
                Text {
                    Layout.fillWidth: true
                    text: "Library"
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.titleSize
                    font.letterSpacing: Theme.titleTracking
                    font.bold: true
                }
                DevicePicker {
                    visible: screen.targetDevice !== null
                    Layout.alignment: Qt.AlignVCenter
                    selectedDevice: screen.targetDevice
                    devices: screen.devices
                    onPicked: path => screen.targetPath = path
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        }
    }
    AppScrollView {
        id: folderList
        visible: screen.folders.hasRows
        Layout.fillWidth: true
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        Layout.preferredHeight: Math.min(contentHeight, Theme.libraryFolderViewport)
        contentWidth: availableWidth
        contentHeight: folderRows.implicitHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        clip: true
        ColumnLayout {
            id: folderRows
            width: folderList.availableWidth
            spacing: 0
            Repeater {
                model: screen.folders.rows
                FolderRow {
                    id: libraryFolder
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    entry: modelData
                    actions: ActionButton {
                        text: libraryFolder.entry.openLabel ?? ""
                        quiet: true
                        enabled: libraryItems.ready && libraryFolder.entry.available
                        onClicked: libraryItems.openGroup(libraryFolder.index, libraryFolder.entry.id, screen.folders)
                    }
                }
            }
        }
    }
    BrowserTabs {
        visible: screen.showBrowser
        Layout.fillWidth: true
        selected: screen.tab
        offlineVideos: videos.offline
        onPicked: key => screen.tab = key
    }
    EmptyState {
        Layout.fillWidth: true
        visible: !screen.showBrowser
        title: screen.noFolders ? "No library folders yet" : screen.folders.readError
        description: screen.noFolders
                     ? "Add a folder with your music or music videos to start adding them to your iPod." : ""
        action: screen.noFolders ? addFolder : screen.folders.readError !== "" ? retryFolders : null
        Component { id: addFolder; AddFolderControl { folders: screen.folders } }
        Component { id: retryFolders; ActionButton { text: "Retry"; onClicked: screen.folders.reload() } }
    }
    ItemList {
        visible: screen.showBrowser
        Layout.fillWidth: true
        Layout.fillHeight: true
        items: libraryItems
        preview: screen.preview
        accent: screen.accent
        summaryRight: screen.tab === "albums" && libraryItems.hasRows && !libraryItems.groupTitle
                      ? "Sorted by artist" : ""
    }
    Item { visible: !screen.showBrowser; Layout.fillHeight: true }
}
