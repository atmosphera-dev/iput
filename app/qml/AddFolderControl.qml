// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: control
    required property BrowserModel folders
    spacing: Theme.gap

    ChooserControl {
        id: chooser
        folders: control.folders
        shown: control.visible
    }

    ActionButton {
        text: "Add folder..."
        surface: Theme.sky
        foreground: Theme.skyInk
        edge: Theme.accentLine
        font.bold: true
        enabled: chooser.canChoose
        onClicked: chooser.choose()
    }
    FolderKindPicker {
        committedKind: chooser.folderKind
        enabled: chooser.ready && !chooser.pending
        onPicked: value => chooser.pickFolderKind(value)
    }
}
