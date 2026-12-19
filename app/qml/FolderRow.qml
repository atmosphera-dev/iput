// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: folder
    required property var entry
    property bool showKindBadge: true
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
            color: folder.entry.available ? Theme.ink : Theme.muted
            source: Theme.assets + "i-folder.svg"
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: Theme.hairGap
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.gap
                Text {
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: Math.ceil(implicitWidth)
                    text: folder.entry.title ?? ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                    font.bold: true
                }
                MetadataBadge {
                    visible: folder.showKindBadge && text !== ""
                    text: folder.entry.kindLabel ?? ""
                }
                Item { Layout.fillWidth: true; Layout.preferredWidth: 0 }
            }
            Text {
                Layout.fillWidth: true
                text: folder.entry.displayPath ?? folder.entry.path ?? ""
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.labelSize
            }
        }
        Text {
            id: status
            text: folder.entry.detail === "Library folder is offline" ? "Offline" : folder.entry.detail ?? ""
            textFormat: Text.PlainText
            Layout.maximumWidth: Theme.folderTitleWidth
            elide: Text.ElideRight
            color: folder.entry.available ? Theme.muted : Theme.ink
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
            HoverHandler { id: statusHover }
            AppToolTip {
                text: folder.entry.detail ?? ""
                visible: statusHover.hovered && (status.truncated || text !== status.text)
            }
        }
        RowLayout { id: tools; spacing: Theme.gap; visible: children.length > 0 }
    }
}
