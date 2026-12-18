// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property var devices
    required property Device defaultDevice
    required property ItemView folders
    property string targetPath: ""
    readonly property Device targetDevice: IputBus.deviceAt(targetPath) ?? defaultDevice
    property string tab: "albums"
    readonly property bool noFolders: folders.loaded && !folders.hasRows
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
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.largeGap
                    Text {
                        text: "Library"
                        color: Theme.ink
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.titleSize
                        font.letterSpacing: Theme.titleTracking
                        font.bold: true
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.zero
                        Repeater {
                            model: screen.folders.rows
                            FolderRow {
                                id: libraryFolder
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                entry: modelData
                                actions: [
                                    ActionButton {
                                        text: libraryFolder.entry.openLabel ?? ""
                                        quiet: true
                                        enabled: libraryItems.ready
                                        onClicked: libraryItems.openGroup(libraryFolder.index, libraryFolder.entry.id,
                                                                          screen.folders)
                                    }
                                ]
                            }
                        }
                    }
                }
                DevicePicker {
                    visible: screen.targetDevice !== null
                    Layout.alignment: Qt.AlignTop | Qt.AlignRight
                    selectedDevice: screen.targetDevice
                    devices: screen.devices
                    onPicked: path => screen.targetPath = path
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        }
    }
    BrowserTabs {
        Layout.fillWidth: true
        selected: screen.tab
        offlineVideos: videos.offline
        onPicked: key => screen.tab = key
    }
    EmptyState {
        Layout.fillWidth: true
        visible: screen.noFolders
        description: "No library folders yet."
    }
    ItemList {
        Layout.fillWidth: true
        Layout.fillHeight: true
        items: libraryItems
        showEmptyMessage: !screen.noFolders
        accent: screen.accent
        summaryRight: screen.tab === "albums" && libraryItems.hasRows && !libraryItems.groupTitle
                      ? "Sorted by artist" : ""
    }
}
