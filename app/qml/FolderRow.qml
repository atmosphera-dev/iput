// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: folder
    required property var entry
    property alias actions: tools.data
    spacing: Theme.zero
    Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: Theme.gap
        Layout.bottomMargin: Theme.gap
        spacing: Theme.rowPadding
        Impl.IconImage {
            Layout.preferredWidth: Theme.icon
            Layout.preferredHeight: Theme.icon
            color: Theme.ink
            opacity: folder.entry.available ? 1 : Theme.offlineOpacity
            source: Theme.assets + "i-folder.svg"
        }
        Text {
            Layout.preferredWidth: Theme.folderTitleWidth
            text: folder.entry.title
            elide: Text.ElideRight
            color: Theme.ink
            opacity: folder.entry.available ? 1 : Theme.offlineOpacity
            font.family: Theme.fontFamily
            font.pixelSize: Theme.bodySize
            font.bold: true
        }
        Text {
            Layout.fillWidth: true
            text: folder.entry.displayPath ?? folder.entry.path
            elide: Text.ElideRight
            color: Theme.muted
            opacity: folder.entry.available ? 1 : Theme.offlineOpacity
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
        Impl.IconImage {
            Layout.preferredWidth: Theme.tabIcon
            Layout.preferredHeight: Theme.tabIcon
            visible: !folder.entry.available
            color: Theme.muted
            source: Theme.assets + "i-nas-off.svg"
        }
        Text {
            text: folder.entry.detail
            color: folder.entry.available ? Theme.muted : Theme.ink
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
        RowLayout { id: tools; spacing: Theme.gap; visible: children.length > 0 }
    }
}
