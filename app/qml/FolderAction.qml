// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

// Borderless Library folder action: accent wash on hover or while its menu is open.
ActionButton {
    id: action
    property bool expanded: false
    property real target: Theme.folderTarget
    property bool readout: false // shows a value instead of a glyph
    implicitWidth: readout ? implicitContentWidth + leftPadding + rightPadding : target
    implicitHeight: target
    padding: Theme.zero
    icon.width: Theme.folderIcon
    icon.height: Theme.folderIcon
    foreground: Theme.muted
    Accessible.role: Accessible.Button

    background: Rectangle {
        radius: Theme.buttonRadius
        color: action.enabled && (action.hovered || action.down || action.expanded)
            ? AccentColors.tint(action.palette.highlight, Theme.folderWashOpacity) : Theme.clear
        border.width: action.visualFocus ? Theme.outlineWidth : Theme.zero
        border.color: AccentColors.mark(action.palette.highlight, Theme.page)
    }
}
