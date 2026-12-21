// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

// One Library folder: Open (or offline status), name and path, kind, Remove.
Item {
    id: folder
    required property browserRow entry
    property bool divider: false
    readonly property bool offline: !entry.available
    readonly property string path: entry.displayPath || entry.id
    readonly property string offlineName: (entry.detail || "Offline") + ": " + path
    signal openRequested()
    signal kindPicked(string key)
    signal removeRequested()
    function focusKind() { kind.forceActiveFocus(Qt.OtherFocusReason) }
    function focusRemove() { remove.forceActiveFocus(Qt.OtherFocusReason) }

    implicitHeight: Theme.folderRowHeight

    Rectangle {
        visible: folder.divider
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: Theme.ruleWidth
        color: Theme.rule
    }

    RowLayout {
        id: columns
        anchors.fill: parent
        spacing: Theme.folderGap

        FolderAction {
            id: open
            objectName: "folderOpen"
            visible: !folder.offline
            Layout.alignment: Qt.AlignVCenter
            text: "Open " + folder.path + " in file manager"
            glyph: Theme.assets + "i-folder-open.svg"
            icon.width: Theme.folderOpenIcon
            icon.height: Theme.folderOpenIcon
            foreground: AccentColors.mark(palette.highlight, Theme.page)
            onClicked: folder.openRequested()
        }
        Item {
            id: status
            objectName: "folderOffline"
            visible: folder.offline
            Layout.alignment: Qt.AlignVCenter
            implicitWidth: Theme.folderTarget
            implicitHeight: Theme.folderTarget
            Accessible.role: Accessible.StaticText
            Accessible.name: folder.offlineName
            Impl.IconImage {
                anchors.centerIn: parent
                width: Theme.folderOpenIcon
                height: Theme.folderOpenIcon
                source: Theme.assets + "i-folder-off.svg"
                color: Theme.muted
            }
            HoverHandler { id: statusHover }
            AppToolTip { visible: statusHover.hovered; text: folder.offlineName }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.alignment: Qt.AlignVCenter
            spacing: Theme.folderNamePathGap
            Text {
                objectName: "folderName"
                Layout.preferredWidth: Theme.folderNameWidth
                Layout.alignment: Qt.AlignBaseline
                text: folder.entry.title || folder.path
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: folder.offline ? Theme.muted : Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.folderNameSize
                font.bold: true
            }
            Text {
                objectName: "folderPath"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.alignment: Qt.AlignBaseline
                text: folder.path
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.folderPathSize
            }
        }
        FolderKindPicker {
            id: kind
            objectName: "folderKind"
            Layout.alignment: Qt.AlignVCenter | Qt.AlignRight
            committedKind: folder.entry.folderKind
            folderPath: folder.path
            onPicked: key => folder.kindPicked(key)
        }
        FolderAction {
            id: remove
            objectName: "folderRemove"
            Layout.alignment: Qt.AlignVCenter
            text: "Remove " + folder.path + " from Library"
            glyph: Theme.assets + "i-circle-minus.svg"
            onClicked: folder.removeRequested()
        }
    }
}
