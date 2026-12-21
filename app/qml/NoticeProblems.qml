// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: dialog
    objectName: "noticeProblems"
    required property NoticeModel modelSource
    title: "Problems"
    modal: true
    focus: true
    implicitWidth: Theme.noticeProblemsWidth
    implicitHeight: Theme.noticeProblemsHeight
    Connections {
        target: dialog.modelSource
        function onFilesChanged() {
            if (dialog.modelSource.filesOpen)
                dialog.open()
            else
                dialog.close()
        }
    }
    onOpened: {
        problems.forceActiveFocus(Qt.OtherFocusReason)
        modelSource.filesShown()
    }
    onClosed: modelSource.closeFiles()
    contentItem: ListView {
        id: problems
        objectName: "noticeProblemRows"
        clip: true
        model: dialog.modelSource.files
        spacing: Theme.largeGap
        ScrollBar.vertical: AppScrollBar {}
        delegate: ColumnLayout {
            id: problemRow
            required property var modelData
            width: problems.width
            spacing: Theme.tinyGap
            Text {
                Layout.fillWidth: true
                text: problemRow.modelData.path ?? problemRow.modelData.items ?? ""
                textFormat: Text.PlainText
                wrapMode: Text.WrapAnywhere
                color: Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.bodySize
            }
            Text {
                Layout.fillWidth: true
                text: problemRow.modelData.message ?? problemRow.modelData.reason ?? ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.smallSize
            }
        }
    }
    footer: RowLayout {
        ActionButton {
            objectName: "noticeProblemsBack"
            text: "Back"
            glyph: Theme.assets + "i-arrow-left.svg"
            onClicked: dialog.close()
        }
        Item { Layout.fillWidth: true }
    }
}
