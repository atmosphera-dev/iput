// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

// Library folders list shared by Settings and setup. Add lives in the page
// header while folders exist and moves to the center of an empty list.
ColumnLayout {
    id: list
    required property BrowserModel folders
    readonly property bool showsHeaderAdd: folders.hasRows
    spacing: Theme.zero

    Repeater {
        model: list.folders
        FolderRow {
            id: row
            required property browserRow rowInfo
            required property int index
            Layout.fillWidth: true
            entry: rowInfo
            divider: index > 0
            onOpenRequested: list.folders.openInFileManager(row.entry.id)
            onKindPicked: key => list.folders.changeVideoKind(row.entry.id, key)
            onRemoveRequested: list.folders.removeFolder(row.entry.id)
        }
    }

    RowLayout {
        visible: list.folders.readError !== ""
        Layout.fillWidth: true
        Layout.topMargin: Theme.folderGap
        spacing: Theme.folderGap
        Text {
            Layout.fillWidth: true
            text: list.folders.readError
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.dangerInk
            font.family: Theme.fontFamily
            font.pixelSize: Theme.bodySize
        }
        FolderAction {
            text: "Retry"
            glyph: Theme.assets + "i-refresh.svg"
            onClicked: list.folders.reload()
        }
    }

    // Rows keep their height; spare height stays below them.
    Item { visible: !empty.visible; Layout.fillHeight: true }

    ColumnLayout {
        id: empty
        objectName: "folderEmpty"
        visible: list.folders.empty && list.folders.readError === ""
        Layout.fillWidth: true
        Layout.fillHeight: true
        spacing: Theme.folderEmptyGap
        Item { Layout.fillHeight: true }
        AddFolderControl {
            objectName: "folderEmptyAdd"
            Layout.alignment: Qt.AlignHCenter
            folders: list.folders
            centered: true
        }
        Text {
            Layout.alignment: Qt.AlignHCenter
            text: "No Library folders yet"
            textFormat: Text.PlainText
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.bodySize
        }
        Item { Layout.fillHeight: true }
    }
}
