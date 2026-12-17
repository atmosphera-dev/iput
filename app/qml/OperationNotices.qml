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
    property bool active: true
    visible: active && modelSource.count > Theme.zero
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
                NoticeStrip {
                    Layout.fillWidth: true
                    message: notice.message
                    onDismissed: notices.modelSource.remove(notice.index)
                }
            }
        }
    }
}
