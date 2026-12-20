// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl as Impl
import IPut.App

T.Switch {
    id: control
    property color surface: Theme.previewBand
    readonly property string tooltip: text + (checked ? ": On" : ": Off")

    implicitWidth: implicitContentWidth + leftPadding + rightPadding
    implicitHeight: Math.max(Theme.buttonHeight,
        Math.max(implicitContentHeight, implicitIndicatorHeight) + topPadding + bottomPadding)
    padding: Theme.tinyGap
    leftPadding: Theme.buttonPadding
    rightPadding: leftPadding
    spacing: Theme.smallGap
    hoverEnabled: true
    font.family: Theme.fontFamily
    font.pixelSize: Theme.labelSize
    Accessible.role: Accessible.CheckBox
    Accessible.name: text

    background: Rectangle {
        radius: Theme.buttonRadius
        color: control.enabled ? Theme.clear : Theme.disabledSurface
        border.width: control.visualFocus ? Theme.outlineWidth : Theme.ruleWidth
        border.color: !control.enabled ? Theme.disabledLine : control.visualFocus
            ? AccentColors.mark(control.palette.highlight, control.surface) : Theme.quietLine
        Rectangle {
            anchors.fill: parent
            radius: Theme.buttonRadius
            color: Theme.ink
            opacity: Theme.accentTintOpacity
            visible: control.enabled && (control.down || control.hovered)
        }
    }

    contentItem: Text {
        leftPadding: control.mirrored ? track.width + control.spacing : 0
        rightPadding: control.mirrored ? 0 : track.width + control.spacing
        verticalAlignment: Text.AlignVCenter
        text: control.text
        textFormat: Text.PlainText
        font: control.font
        color: control.enabled ? Theme.ink : Theme.disabledInk
    }

    indicator: Rectangle {
        id: track
        objectName: "switchTrack"
        implicitWidth: 2 * Theme.icon
        implicitHeight: Theme.icon
        x: control.mirrored ? control.leftPadding : control.width - width - control.rightPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        radius: height / 2
        color: !control.enabled ? Theme.disabledSurface
            : control.checked ? control.palette.highlight : Theme.free
        border.color: !control.enabled ? Theme.disabledLine
            : control.checked ? AccentColors.line(control.palette.highlight) : Theme.ruleStrong
        border.width: Theme.ruleWidth

        Rectangle {
            id: knob
            objectName: "switchKnob"
            readonly property int inset: Theme.hairGap
            anchors.verticalCenter: track.verticalCenter
            x: control.checked !== control.mirrored ? track.width - width - inset : inset
            height: track.height - 2 * inset
            width: height
            radius: height / 2
            color: !control.enabled ? Theme.disabledInk
                : control.checked ? control.palette.highlightedText : Theme.muted
            Impl.IconImage {
                anchors.centerIn: knob
                width: knob.width - 2 * Theme.hairGap
                height: width
                source: Theme.assets + "i-player-play.svg"
                color: !control.enabled ? Theme.disabledSurface
                    : control.checked ? control.palette.highlight : Theme.field
            }
        }
    }

    AppToolTip {
        visible: control.visible && (control.hovered || control.visualFocus) && text !== ""
        text: control.tooltip
    }
    Keys.onReturnPressed: control.click()
    Keys.onEnterPressed: control.click()
}
