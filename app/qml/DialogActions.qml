// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: actions
    property string acceptText: ""
    property bool canAccept: true
    property real inset: Theme.headerPadding
    signal rejected()
    signal accepted()
    spacing: Theme.gap
    Item { Layout.fillWidth: true }
    ActionButton {
        Layout.topMargin: Theme.gap
        Layout.bottomMargin: actions.inset
        Layout.rightMargin: actions.acceptText === "" ? actions.inset : 0
        text: "Cancel"
        glyph: Theme.assets + "i-close.svg"
        quiet: true
        onClicked: actions.rejected()
    }
    ActionButton {
        visible: actions.acceptText !== ""
        enabled: actions.canAccept
        Layout.topMargin: Theme.gap
        Layout.bottomMargin: actions.inset
        Layout.rightMargin: actions.inset
        text: actions.acceptText
        glyph: Theme.assets + "i-check.svg"
        surface: palette.highlight
        foreground: palette.highlightedText
        edge: AccentColors.line(palette.highlight)
        font.bold: true
        onClicked: actions.accepted()
    }
}
