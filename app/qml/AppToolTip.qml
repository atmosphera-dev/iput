// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

ToolTip {
    id: tip
    delay: 350
    padding: Theme.gap
    width: Math.min(implicitWidth, Theme.pickerMaxWidth)
    background: Rectangle {
        color: Theme.field
        radius: Theme.buttonRadius
        border.width: Theme.ruleWidth
        border.color: Theme.ruleStrong
    }
    contentItem: Text {
        text: tip.text
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: Theme.ink
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
    }
}
