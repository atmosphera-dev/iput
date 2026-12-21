// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

// The kind select shows its committed value with a chevron and opens the kind menu.
// Like ChoiceBox, its purpose is the tooltip and the value is its content.
FolderAction {
    id: picker
    required property string committedKind
    property string folderPath: ""
    readonly property list<string> labels: menu.choices.map(choice => choice.label)
    readonly property int currentIndex: menu.currentIndex
    readonly property string value: labels[currentIndex] ?? ""
    signal picked(string key)

    text: value
    tooltip: "Folder kind"
    Accessible.name: "Folder kind for " + folderPath
    expanded: menu.opened
    readout: true
    leftPadding: Theme.folderKindLeft
    rightPadding: Theme.folderKindRight
    foreground: Theme.ink
    Accessible.role: Accessible.ComboBox
    Accessible.description: value
    contentItem: RowLayout {
        spacing: Theme.folderChevronGap
        Text {
            objectName: "selectValue"
            text: picker.value
            textFormat: Text.PlainText
            color: picker.displayInk
            font.family: Theme.fontFamily
            font.pixelSize: Theme.folderKindSize
            Accessible.ignored: true
        }
        Impl.IconImage {
            Layout.preferredWidth: Theme.folderChevron
            Layout.preferredHeight: Theme.folderChevron
            source: Theme.assets + "i-chev-down.svg"
            color: picker.displayInk
        }
    }
    onClicked: menu.openFor()
    Keys.onDownPressed: menu.openFor()
    Keys.onUpPressed: menu.openFor()

    FolderKindMenu {
        id: menu
        objectName: "folderKindMenu"
        trigger: picker
        committedKind: picker.committedKind
        onPicked: key => picker.picked(key)
    }
}
