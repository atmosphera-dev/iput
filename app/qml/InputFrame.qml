// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

Rectangle {
    property bool focused: false
    color: Theme.field
    radius: Theme.buttonRadius
    border.color: focused ? AccentColors.mark(palette.highlight, color.a ? color : Theme.rail) : Theme.buttonLine
    border.width: focused ? Theme.outlineWidth : Theme.ruleWidth
}
