// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property MediaPreviewPlayer preview
    required property var devices
    required property Device defaultDevice
    required property ItemView folders
    signal closeRequested()
    property string targetPath: ""
    readonly property Device targetDevice: IputBus.deviceAt(targetPath) ?? defaultDevice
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
                Item {
                    Layout.fillWidth: true
                    implicitWidth: titleAndFolders.implicitWidth
                    implicitHeight: titleAndFolders.implicitHeight
                    ColumnLayout {
                        id: titleAndFolders
                        anchors.fill: parent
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
                }
                RowLayout {
                    Layout.alignment: Qt.AlignTop
                    spacing: Theme.mediumGap
                    DevicePicker {
                        visible: screen.targetDevice !== null
                        Layout.alignment: Qt.AlignTop
                        selectedDevice: screen.targetDevice
                        devices: screen.devices
                        onPicked: path => screen.targetPath = path
                    }
                    WindowCloseButton {
                        Layout.alignment: Qt.AlignTop
                        onCloseRequested: screen.closeRequested()
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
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
        action: screen.noFolders ? addFolder : null
        Component { id: addFolder; AddFolderControl { folders: screen.folders } }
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
    OperationNotices {
        Layout.fillWidth: true
        active: !screen.showBrowser
        modelSource: IputBus.notices
    }
}
