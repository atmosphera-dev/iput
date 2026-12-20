// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

Slider {
    id: slider
    property color surface: Theme.page
    readonly property color mark: AccentColors.mark(palette.highlight, surface)
    implicitHeight: Theme.buttonHeight
    padding: Theme.hairGap
    hoverEnabled: true
    background: Rectangle {
        anchors.verticalCenter: parent.verticalCenter
        x: slider.leftPadding + slider.handle.width / 2
        width: Math.max(0, slider.availableWidth - slider.handle.width)
        height: Theme.progressHeight
        radius: height / 2
        color: Theme.ruleStrong
        Rectangle {
            anchors.left: slider.mirrored ? undefined : parent.left
            anchors.right: slider.mirrored ? parent.right : undefined
            width: slider.position * parent.width
            height: parent.height
            radius: parent.radius
            color: slider.enabled ? slider.palette.highlight : Theme.ruleStrong
        }
    }
    handle: Rectangle {
        anchors.verticalCenter: parent.verticalCenter
        x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
        implicitWidth: Theme.previewThumbSize
        implicitHeight: implicitWidth
        radius: width / 2
        color: !slider.enabled ? Theme.ruleStrong : slider.visualFocus ? slider.surface : slider.mark
        border.width: slider.visualFocus ? Theme.outlineWidth : 0
        border.color: slider.mark
    }
}
