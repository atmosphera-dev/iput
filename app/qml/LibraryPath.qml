// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

Text {
    id: path
    required property string absolutePath
    textFormat: Text.PlainText
    elide: Text.ElideMiddle
    color: Theme.muted
    font.family: Theme.fontFamily
    font.pixelSize: Theme.smallSize
    Accessible.name: absolutePath
    HoverHandler { id: hover }
    AppToolTip {
        text: path.absolutePath
        visible: path.visible && hover.hovered
    }
}
