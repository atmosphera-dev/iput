// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ItemDelegate {
    id: choice
    property bool committed: false
    readonly property bool emphasized: pressed || highlighted
    readonly property color ink: !enabled ? Theme.disabledInk : emphasized ? palette.highlightedText : Theme.ink
    hoverEnabled: true
    focusPolicy: Qt.NoFocus
    padding: Theme.buttonPadding
    verticalPadding: Theme.smallGap
    implicitHeight: Theme.buttonHeight
    font.family: Theme.fontFamily
    font.pixelSize: Theme.labelSize
    Accessible.selected: committed

    background: Rectangle {
        radius: Theme.buttonRadius
        color: !choice.enabled ? Theme.disabledSurface : choice.emphasized ? choice.palette.highlight
            : choice.hovered ? Theme.hover : Theme.field
    }
    contentItem: RowLayout {
        spacing: Theme.gap
        Text {
            Layout.fillWidth: true
            text: choice.text
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font: choice.font
            color: choice.ink
        }
        Impl.IconImage {
            Layout.preferredWidth: Theme.markerIcon
            Layout.preferredHeight: Theme.markerIcon
            opacity: choice.committed ? 1 : 0
            source: Theme.assets + "i-check.svg"
            color: choice.ink
        }
    }
}
