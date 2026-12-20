// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: choices
    required property string value
    property bool detailed: false
    property int disabledIndex: -1
    property string disabledDetail: ""
    signal picked(string value)
    spacing: detailed ? Theme.largeGap : Theme.hairGap

    Repeater {
        model: ChoiceCatalog.plugActions
        delegate: ColumnLayout {
            id: option
            required property int index
            required property var modelData
            readonly property bool disabled: index === choices.disabledIndex
            Layout.fillWidth: true
            spacing: Theme.tinyGap
            ChoiceRadio {
                id: radio
                text: option.modelData.name
                glyph: Theme.assets + ["i-circle.svg", "i-app-window.svg", "i-player-eject.svg"][option.index]
                enabled: !option.disabled
                checked: choices.value === option.modelData.key
                font.bold: choices.detailed
                onClicked: choices.picked(option.modelData.key)
            }
            Text {
                visible: choices.detailed
                Layout.fillWidth: true
                Layout.leftMargin: radio.indicator.width + radio.spacing
                text: option.disabled ? choices.disabledDetail : option.modelData.detail
                wrapMode: Text.WordWrap
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.smallSize
            }
        }
    }
}
