// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQml.Models
import IPut.App

ScrollView {
    id: notices
    required property ListModel modelSource
    visible: modelSource.count > Theme.zero
    implicitHeight: Math.min(contentHeight, Theme.diagramHeight)
    contentWidth: availableWidth
    contentHeight: messages.implicitHeight
    clip: true

    ColumnLayout {
        id: messages
        width: notices.availableWidth
        spacing: Theme.zero
        Repeater {
            model: notices.modelSource
            delegate: ColumnLayout {
                id: notice
                required property int index
                required property string message
                Layout.fillWidth: true
                spacing: Theme.zero
                Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
                RowLayout {
                    Layout.fillWidth: true
                    Layout.margins: Theme.rowPadding
                    spacing: Theme.gap
                    Text {
                        Layout.fillWidth: true
                        text: notice.message
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: Theme.ink
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.bodySize
                    }
                    ActionButton {
                        text: "Dismiss"
                        quiet: true
                        onClicked: notices.modelSource.remove(notice.index)
                    }
                }
            }
        }
    }
}
