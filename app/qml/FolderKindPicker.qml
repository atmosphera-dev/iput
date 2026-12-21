// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

// The kind select shows its committed value with a chevron and opens the kind menu.
FolderAction {
    id: picker
    required property string committedKind
    property string folderName: ""
    readonly property string value: menu.choices[menu.currentIndex]?.label ?? ""
    signal picked(string key)

    text: "Change kind: " + folderName + ", " + value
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
    onClicked: menu.openMenu()
    Keys.onDownPressed: menu.openMenu()
    Keys.onUpPressed: menu.openMenu()

    FolderKindMenu {
        id: menu
        objectName: "folderKindMenu"
        trigger: picker
        committedKind: picker.committedKind
        onPicked: key => picker.picked(key)
    }
}
