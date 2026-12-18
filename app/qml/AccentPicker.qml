// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: picker
    required property Device device
    required property color bodyColor
    required property color wheelColor
    spacing: Theme.gap
    RowLayout {
        spacing: Theme.gap
        Repeater {
            model: [{ key: "body", name: "Device", sample: picker.bodyColor },
                    { key: "wheel", name: "Click wheel", sample: picker.wheelColor }]
            delegate: ActionButton {
                id: option
                required property var modelData
                text: modelData.name
                enabled: picker.device?.settingsReady ?? false
                checked: picker.device?.accent === modelData.key
                contentItem: RowLayout {
                    spacing: Theme.gap
                    Rectangle {
                        Layout.preferredWidth: Theme.largeGap
                        Layout.preferredHeight: Theme.largeGap
                        radius: Theme.largeGap
                        color: option.modelData.sample
                        border.width: Theme.ruleWidth
                        border.color: Theme.swatchEdge(color)
                    }
                    Text { text: option.text; color: Theme.ink; font: option.font }
                }
                onClicked: picker.device?.setSetting("accent", modelData.key)
            }
        }
    }
    Text {
        Layout.fillWidth: true
        text: picker.device?.appearanceLabels.credit ?? ""
        elide: Text.ElideRight
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smallSize
    }
}
