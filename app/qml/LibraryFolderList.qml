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
    // Focus follows the user's action once the list reflects it: the new row's
    // kind after Add, the next row's Remove (or Add) after Remove.
    property var knownIds: null // set while an Add is expected
    property string removedId: ""
    property int removedIndex: -1
    spacing: Theme.zero

    function rowIds() {
        const ids = []
        for (let i = 0; i < rows.count; ++i)
            ids.push((rows.itemAt(i) as FolderRow)?.entry.id ?? "")
        return ids
    }
    function expectNewFolder() { knownIds = rowIds() }
    function restoreFocus() {
        const ids = rowIds()
        if (knownIds !== null) {
            const added = ids.findIndex(id => id !== "" && !knownIds.includes(id))
            if (added >= 0) {
                knownIds = null
                ;(rows.itemAt(added) as FolderRow).focusKind()
            }
        }
        if (removedId !== "" && !ids.includes(removedId)) {
            if (ids.length > 0) {
                removedId = ""
                ;(rows.itemAt(Math.min(removedIndex, ids.length - 1)) as FolderRow).focusRemove()
            } else if (emptyAdd.visible) {
                removedId = ""
                emptyAdd.forceActiveFocus(Qt.OtherFocusReason)
            }
        }
    }

    Repeater {
        id: rows
        model: list.folders
        onItemAdded: Qt.callLater(list.restoreFocus)
        onItemRemoved: Qt.callLater(list.restoreFocus)
        FolderRow {
            id: row
            required property browserRow rowInfo
            required property int index
            Layout.fillWidth: true
            entry: rowInfo
            divider: index > 0
            onOpenRequested: list.folders.openInFileManager(row.entry.id)
            onKindPicked: key => list.folders.changeVideoKind(row.entry.id, key)
            onRemoveRequested: {
                list.removedId = row.entry.id
                list.removedIndex = row.index
                list.folders.removeFolder(row.entry.id)
            }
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
            id: emptyAdd
            objectName: "folderEmptyAdd"
            Layout.alignment: Qt.AlignHCenter
            folders: list.folders
            centered: true
            onKindPicked: list.expectNewFolder()
            onVisibleChanged: if (visible) Qt.callLater(list.restoreFocus)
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
