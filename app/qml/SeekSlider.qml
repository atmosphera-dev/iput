// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

Slider {
    id: slider
    property color surface: Theme.page
    readonly property color mark: AccentColors.mark(palette.highlight, surface)
    readonly property bool isVertical: orientation === Qt.Vertical
    implicitHeight: Theme.buttonHeight
    padding: Theme.hairGap
    hoverEnabled: true
    background: Rectangle {
        x: slider.leftPadding + (slider.isVertical ? (slider.availableWidth - width) : slider.handle.width) / 2
        y: slider.topPadding + (slider.isVertical ? slider.handle.height : (slider.availableHeight - height)) / 2
        width: slider.isVertical ? Theme.progressHeight : Math.max(0, slider.availableWidth - slider.handle.width)
        height: slider.isVertical ? Math.max(0, slider.availableHeight - slider.handle.height) : Theme.progressHeight
        radius: Theme.progressHeight / 2
        color: Theme.ruleStrong
        Rectangle {
            anchors.bottom: parent.bottom
            x: !slider.isVertical && slider.mirrored ? parent.width - width : 0
            width: slider.isVertical ? parent.width : slider.position * parent.width
            height: slider.isVertical ? slider.position * parent.height : parent.height
            radius: parent.radius
            color: slider.enabled ? slider.palette.highlight : Theme.ruleStrong
        }
    }
    handle: Rectangle {
        x: slider.leftPadding + (slider.isVertical ? 0.5 : slider.visualPosition) * (slider.availableWidth - width)
        y: slider.topPadding + (slider.isVertical ? slider.visualPosition : 0.5) * (slider.availableHeight - height)
        implicitWidth: Theme.previewThumbSize
        implicitHeight: implicitWidth
        radius: width / 2
        color: !slider.enabled ? Theme.ruleStrong : slider.visualFocus ? slider.surface : slider.mark
        border.width: slider.visualFocus ? Theme.outlineWidth : 0
        border.color: slider.mark
    }
}
