// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import IPut.App

// A lit iPod menu for the preview screen: four short lines, the second one
// highlighted in the device's accent. Coordinates are #ipod-screen units (616 x 479).
Item {
    id: menu
    required property color accent
    required property color accentInk
    readonly property real unit: width / 616
    anchors.fill: parent
    Accessible.ignored: true

    Repeater {
        model: [260, 340, 220, 300]
        delegate: Rectangle {
            id: row
            required property int index
            required property int modelData
            readonly property bool highlighted: index === 1
            y: (52 + index * 98) * menu.unit
            width: menu.width
            height: 84 * menu.unit
            color: highlighted ? menu.accent : Theme.clear
            Rectangle {
                x: 52 * menu.unit
                anchors.verticalCenter: parent.verticalCenter
                width: row.modelData * menu.unit
                height: 24 * menu.unit
                radius: height / 2
                color: row.highlighted ? menu.accentInk : Theme.menuGlyph
            }
        }
    }
}
