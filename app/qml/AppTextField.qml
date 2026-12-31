// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

TextField {
    id: field
    implicitHeight: Theme.buttonHeight
    leftPadding: Theme.rowPadding
    rightPadding: leftPadding
    selectByMouse: true
    autoScroll: activeFocus
    font.family: Theme.fontFamily
    font.pixelSize: Theme.bodySize
    color: enabled ? Theme.ink : Theme.disabledInk
    placeholderTextColor: enabled ? Theme.muted : Theme.disabledInk
    selectionColor: palette.highlight
    selectedTextColor: palette.highlightedText
    background: InputFrame {
        focused: field.activeFocus
        color: field.enabled ? Theme.field : Theme.disabledSurface
    }
}
