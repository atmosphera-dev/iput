// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

Dialog {
    id: dialog
    property int titleSize: Theme.statusSize
    property int titleInset: Theme.headerPadding
    property int titleLineHeight: 0
    property bool wrapTitle: false
    property int cornerRadius: Theme.buttonRadius
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(Math.ceil(implicitWidth), Math.max(0, (parent?.width ?? 0) - 2 * Theme.headerPadding))
    height: Math.min(implicitHeight, Math.max(0, (parent?.height ?? 0) - 2 * Theme.headerPadding))
    padding: Theme.headerPadding
    font.family: Theme.fontFamily
    font.pixelSize: Theme.bodySize
    background: Rectangle {
        color: Theme.page
        radius: dialog.cornerRadius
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
            Layout.topMargin: dialog.titleInset
            Layout.bottomMargin: dialog.titleInset
            Layout.minimumHeight: dialog.titleLineHeight
            verticalAlignment: Text.AlignVCenter
            text: dialog.title
            textFormat: Text.PlainText
            wrapMode: dialog.wrapTitle ? Text.Wrap : Text.NoWrap
            elide: dialog.wrapTitle ? Text.ElideNone : Text.ElideRight
            color: Theme.ink
            font.family: Theme.fontFamily
            font.pixelSize: dialog.titleSize
            font.bold: true
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
    }
}
