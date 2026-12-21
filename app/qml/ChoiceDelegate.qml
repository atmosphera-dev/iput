// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ItemDelegate {
    id: choice
    property bool committed: false
    property bool detailed: false
    property bool softSelection: false
    property url glyph
    property size glyphSize: Qt.size(Theme.markerIcon, Theme.markerIcon)
    property real glyphColumn: 0 // 0: the glyph's own width
    property real glyphGap: Theme.gap
    property bool boldCommitted: false
    property DeviceHandle device: null
    property string reason
    readonly property bool emphasized: pressed || highlighted
    readonly property color ink: !enabled ? Theme.disabledInk
        : emphasized && !softSelection ? palette.highlightedText : Theme.ink
    hoverEnabled: true
    focusPolicy: Qt.NoFocus
    padding: Theme.buttonPadding
    verticalPadding: Theme.smallGap
    // The row's natural width: every visible slot (art, glyph, full label,
    // check marker) plus the paddings. ChoicePopup sizes itself from this.
    implicitWidth: Math.ceil(implicitContentWidth) + leftPadding + rightPadding
    implicitHeight: Theme.buttonHeight
    font.family: Theme.fontFamily
    font.pixelSize: Theme.labelSize
    font.bold: (detailed || boldCommitted) && committed
    Accessible.selected: committed
    Accessible.description: reason

    background: Rectangle {
        radius: Theme.buttonRadius
        color: choice.detailed && !choice.enabled ? Theme.field
            : !choice.enabled ? Theme.disabledSurface
            : choice.softSelection && (choice.emphasized || choice.committed)
                ? AccentColors.tint(choice.palette.highlight, Theme.libraryMenuTintOpacity)
            : choice.emphasized ? choice.palette.highlight
            : choice.detailed && choice.committed ? Theme.hover
            : choice.hovered ? Theme.hover : Theme.field
    }
    contentItem: RowLayout {
        spacing: choice.glyphGap
        DeviceMiniature {
            visible: choice.device !== null
            Layout.preferredWidth: Theme.tabMiniWidth
            Layout.preferredHeight: Theme.tabMiniHeight
            bodyColor: choice.device?.bodyColor || Theme.defaultBody
            wheelColor: choice.device?.wheelColor || Theme.wheel
        }
        Item {
            visible: choice.glyph.toString() !== ""
            Layout.preferredWidth: Math.max(choice.glyphColumn, choice.glyphSize.width)
            Layout.preferredHeight: choice.glyphSize.height
            Impl.IconImage {
                anchors.centerIn: parent
                width: choice.glyphSize.width
                height: choice.glyphSize.height
                source: choice.glyph
                color: choice.ink
            }
        }
        Text {
            Layout.fillWidth: true
            // Track the label's current width (it turns bold when committed);
            // menus size to their rows and never elide.
            Layout.minimumWidth: Math.ceil(implicitWidth)
            text: choice.text
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font: choice.font
            color: choice.ink
        }
        Impl.IconImage {
            visible: !choice.detailed
            Layout.preferredWidth: Theme.markerIcon
            Layout.preferredHeight: Theme.markerIcon
            opacity: choice.committed ? 1 : 0
            source: Theme.assets + "i-check.svg"
            color: choice.ink
        }
    }
    HoverHandler { id: tooltipHover; enabled: choice.detailed }
    AppToolTip {
        visible: tooltipHover.hovered
        text: choice.reason || choice.text
    }
}
