// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: picker
    required property DeviceHandle device
    required property color bodyColor
    required property color wheelColor
    spacing: Theme.gap
    RowLayout {
        spacing: Theme.gap
        Repeater {
            model: ChoiceCatalog.accents
            delegate: ActionButton {
                id: option
                required property var modelData
                text: modelData.name
                tooltip: "" // The option shows its name.
                enabled: picker.device?.settingsReady ?? false
                checked: picker.device?.accent === modelData.key
                contentItem: RowLayout {
                    spacing: Theme.gap
                    Rectangle {
                        Layout.preferredWidth: Theme.largeGap
                        Layout.preferredHeight: Theme.largeGap
                        radius: Theme.largeGap
                        color: option.modelData.key === "body" ? picker.bodyColor : picker.wheelColor
                        border.width: Theme.ruleWidth
                        border.color: AccentColors.swatchEdge(color, Theme.swatchOutlineTint)
                    }
                    SvgImage {
                        Layout.preferredWidth: Theme.icon
                        Layout.preferredHeight: Theme.icon
                        source: Theme.assets + (option.modelData.key === "body" ? "i-device-mobile.svg" : "i-circle.svg")
                        color: option.displayInk
                    }
                    Text {
                        text: option.text
                        textFormat: Text.PlainText
                        color: option.displayInk
                        font: option.font
                    }
                }
                onClicked: picker.device?.setAccent(modelData.key)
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
