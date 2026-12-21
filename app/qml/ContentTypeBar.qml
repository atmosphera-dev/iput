// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

Item {
    id: bar
    required property var options
    required property string selected
    property bool unfiltered: false
    signal picked(string typeId)
    implicitWidth: choices.implicitWidth
    implicitHeight: choices.implicitHeight
    RowLayout {
        id: choices
        anchors.fill: parent
        spacing: Theme.smallGap
        Repeater {
            model: bar.options
            ActionButton {
                id: typeButton
                required property var modelData
                readonly property bool selected: modelData.id === bar.selected
                objectName: "libraryType-" + modelData.id
                implicitHeight: Theme.contentTypeTarget
                text: modelData.title
                glyph: Theme.assets + "i-" + modelData.icon + ".svg"
                quiet: true
                edge: Theme.clear
                foreground: selected ? Theme.ink : Theme.muted
                Accessible.selected: selected
                Rectangle {
                    visible: typeButton.selected
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Theme.tabBar
                    color: AccentColors.mark(typeButton.palette.highlight, Theme.canvas)
                }
                onClicked: bar.picked(modelData.id)
            }
        }
    }
    Rectangle {
        visible: bar.unfiltered
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.tabBar
        color: AccentColors.mark(bar.palette.highlight, Theme.canvas)
    }
}
