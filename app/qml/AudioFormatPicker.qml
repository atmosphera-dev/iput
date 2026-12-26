// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: choices
    required property string value
    signal picked(string value)
    spacing: Theme.hairGap

    Repeater {
        model: ChoiceCatalog.audioFormats
        delegate: ChoiceRadio {
            required property var modelData
            text: modelData.name
            glyph: Theme.assets + "i-music.svg"
            checked: choices.value === modelData.key
            onClicked: choices.picked(modelData.key)
        }
    }
}
