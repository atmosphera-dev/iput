// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: choices
    required property string value
    property bool detailed: false
    property bool syncAllowed: true
    signal picked(string value)
    spacing: detailed ? Theme.largeGap : Theme.hairGap

    Repeater {
        model: Theme.plugActions
        delegate: ColumnLayout {
            id: option
            required property var modelData
            Layout.fillWidth: true
            spacing: Theme.tinyGap
            readonly property bool blocked: !choices.syncAllowed && modelData.key === "sync-eject"
            ChoiceRadio {
                id: radio
                text: option.modelData.name
                enabled: !option.blocked
                checked: choices.value === option.modelData.key
                font.bold: choices.detailed
                onClicked: choices.picked(option.modelData.key)
            }
            Text {
                visible: choices.detailed
                Layout.fillWidth: true
                Layout.leftMargin: radio.indicator.width + radio.spacing
                text: option.blocked ? "Sync and eject needs a Library folder." : option.modelData.description
                wrapMode: Text.WordWrap
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.smallSize
            }
        }
    }
}
