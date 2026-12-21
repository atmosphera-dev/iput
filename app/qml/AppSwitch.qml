// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
import IPut.App

T.Switch {
    id: control
    property color surface: Theme.previewBand
    property url glyph
    readonly property color glyphFace: Qt.tint(Qt.tint(surface, (background as Rectangle).color),
        enabled && (down || hovered) ? AccentColors.tint(Theme.ink, Theme.accentTintOpacity) : Theme.clear)
    readonly property string tooltip: text + (checked ? ": On" : ": Off")

    implicitWidth: Theme.buttonHeight
    implicitHeight: Theme.buttonHeight
    padding: Theme.tinyGap
    spacing: Theme.smallGap
    hoverEnabled: true
    font.family: Theme.fontFamily
    font.pixelSize: Theme.labelSize
    Accessible.role: Accessible.CheckBox
    Accessible.name: text

    background: Rectangle {
        radius: Theme.buttonRadius
        color: !control.enabled ? Theme.disabledSurface
            : control.checked ? AccentColors.tint(control.palette.highlight, Theme.accentTintOpacity) : Theme.clear
        border.width: control.visualFocus || control.checked ? Theme.outlineWidth : Theme.ruleWidth
        border.color: !control.enabled ? Theme.disabledLine : control.visualFocus
            ? AccentColors.mark(control.palette.highlight, control.surface)
            : control.checked ? AccentColors.mark(control.palette.highlight, control.surface) : Theme.quietLine
        Rectangle {
            anchors.fill: parent
            radius: Theme.buttonRadius
            color: Theme.ink
            opacity: Theme.accentTintOpacity
            visible: control.enabled && (control.down || control.hovered)
        }
    }

    contentItem: Item {
        SvgImage {
            objectName: "switchGlyph"
            anchors.centerIn: parent
            anchors.alignWhenCentered: false
            width: Theme.icon
            height: width
            source: control.glyph
            color: !control.enabled ? Theme.disabledInk
                : control.checkable && control.checked
                    ? AccentColors.checkedGlyphColor(control.palette.highlight, control.glyphFace) : Theme.ink
        }
    }

    AppToolTip {
        visible: control.visible && (control.hovered || control.visualFocus) && text !== ""
        text: control.tooltip
    }
    Keys.onReturnPressed: control.click()
    Keys.onEnterPressed: control.click()
}
