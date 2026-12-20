// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property PreviewPlayer preview
    required property DeviceHandle defaultDevice
    required property BrowserModel folders
    readonly property DeviceHandle targetDevice: libraryItems.device
    spacing: Theme.zero

    BrowserModel {
        id: libraryItems
        preview: screen.preview
        previewVisible: libraryList.visible
        defaultDevice: screen.defaultDevice
        library: true
        Component.onCompleted: selectView("albums")
    }
    BrowserModel {
        id: videos
        library: true
        Component.onCompleted: selectView("music-videos")
    }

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
                    devices: AppSession.devices
                    onPicked: index => libraryItems.pickTargetChoice(index)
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
                model: screen.folders
                FolderRow {
                    id: libraryFolder
                    required property browserRow rowInfo
                    required property int index
                    Layout.fillWidth: true
                    entry: rowInfo
                    actions: ActionButton {
                        text: libraryFolder.entry.openLabel ?? ""
                        glyph: Theme.assets + "i-folder-open.svg"
                        quiet: true
                        enabled: libraryItems.ready && libraryItems.canOpenFolder(libraryFolder.entry)
                        onClicked: libraryItems.openFolder(libraryFolder.index, libraryFolder.entry.id, screen.folders)
                    }
                }
            }
        }
    }
    BrowserTabs {
        visible: screen.folders.showLibraryBrowser
        Layout.fillWidth: true
        selected: libraryItems.view
        inkUnderline: true
        offlineVideos: libraryItems.folderScope === "" && videos.offline
        onPicked: key => libraryItems.selectTab(key)
    }
    EmptyState {
        Layout.fillWidth: true
        visible: !screen.folders.showLibraryBrowser
        title: screen.folders.empty ? "No library folders yet" : screen.folders.readError
        description: screen.folders.empty
                     ? "Add a folder with your music or music videos to start adding them to your iPod." : ""
        action: screen.folders.empty ? addFolder : screen.folders.readError !== "" ? retryFolders : null
        Component { id: addFolder; AddFolderControl { folders: screen.folders } }
        Component { id: retryFolders; ActionButton { text: "Retry"; glyph: Theme.assets + "i-refresh.svg"; onClicked: screen.folders.reload() } }
    }
    ItemList {
        id: libraryList
        visible: libraryItems.canBack || screen.folders.showLibraryBrowser
        Layout.fillWidth: true
        Layout.fillHeight: true
        items: libraryItems
        preview: screen.preview
        summaryRight: libraryItems.sortedByArtist ? "Sorted by artist" : ""
    }
    Item { visible: !screen.folders.showLibraryBrowser; Layout.fillHeight: true }
}
