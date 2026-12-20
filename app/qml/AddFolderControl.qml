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
        glyph: Theme.assets + "i-folder-plus.svg"
        surface: palette.highlight
        foreground: palette.highlightedText
        edge: AccentColors.line(palette.highlight)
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
