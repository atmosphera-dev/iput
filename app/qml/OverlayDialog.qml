// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

Dialog {
    id: dialog
    parent: Overlay.overlay
    anchors.centerIn: parent
    padding: Theme.headerPadding
    font.family: Theme.fontFamily
    font.pixelSize: Theme.bodySize
    background: Rectangle {
        color: Theme.page
        radius: Theme.buttonRadius
        border.width: Theme.ruleWidth
        border.color: Theme.dialogLine
    }
    Overlay.modal: Rectangle { color: Theme.dialogScrim }
    header: ColumnLayout {
        visible: dialog.title !== ""
        spacing: Theme.zero
        Label {
            Layout.fillWidth: true
            Layout.leftMargin: dialog.leftPadding
            Layout.rightMargin: dialog.rightPadding
            Layout.topMargin: Theme.headerPadding
            Layout.bottomMargin: Theme.headerPadding
            text: dialog.title
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.ink
            font.family: Theme.fontFamily
            font.pixelSize: Theme.statusSize
            font.bold: true
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
    }
}
