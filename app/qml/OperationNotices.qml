// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

AppScrollView {
    id: notices
    required property NoticeModel modelSource
    required property real maximumBodyHeight
    visible: modelSource.count > Theme.zero
    implicitHeight: Math.min(contentHeight, maximumBodyHeight)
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
                required property var noticeId
                required property string message
                required property string action
                Layout.fillWidth: true
                spacing: Theme.zero
                Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
                NoticeStrip {
                    Layout.fillWidth: true
                    message: notice.message
                    actionText: notice.action === "show-device" ? "Show iPod" : ""
                    onActed: AppSession.showNoticeDevice(notice.noticeId)
                    onDismissed: notices.modelSource.dismiss(notice.noticeId)
                }
            }
        }
    }
}
