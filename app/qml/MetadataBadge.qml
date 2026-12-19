// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

Label {
    id: badge
    property string details: ""
    textFormat: Text.PlainText
    elide: Text.ElideRight
    color: Theme.ink
    font.family: Theme.fontFamily
    font.pixelSize: Theme.smallSize
    leftPadding: Theme.gap
    rightPadding: leftPadding
    topPadding: Theme.hairGap
    bottomPadding: topPadding
    background: Rectangle { radius: Theme.markerRadius; color: Theme.free }
    Accessible.description: details
    HoverHandler { id: hover }
    ToolTip {
        visible: hover.hovered && text !== ""
        text: badge.details
        palette.toolTipBase: Theme.field
        palette.toolTipText: Theme.ink
        padding: Theme.gap
    }
}
