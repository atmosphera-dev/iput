// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

Rectangle {
    id: line
    required property real fraction
    required property color accent
    property bool animated: false
    implicitWidth: Theme.progressWidth
    implicitHeight: Theme.progressHeight
    radius: Theme.artRadius
    color: Theme.rule
    visible: fraction >= Theme.zero
    Rectangle {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: line.width * Math.min(1, Math.max(0, line.fraction))
        Behavior on width {
            enabled: line.animated && line.visible
            NumberAnimation { duration: 150 }
        }
        radius: line.radius
        color: line.accent
    }
}
