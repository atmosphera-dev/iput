// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

// Add folder: ask for the kind first, then open the system folder chooser.
FolderAction {
    id: add
    required property BrowserModel folders
    property bool centered: false
    readonly property bool pending: chooser.pending
    signal kindPicked()
    readonly property int glyphSize: centered ? Theme.folderEmptyGlyph : Theme.folderAddIcon

    target: centered ? Theme.folderEmptyTarget : Theme.folderTarget
    icon.width: glyphSize
    icon.height: glyphSize
    foreground: Theme.ink
    text: "Add folder"
    glyph: Theme.assets + "i-folder-plus.svg"
    expanded: menu.opened
    enabled: chooser.canChoose
    onClicked: menu.openFor()
    Keys.onDownPressed: menu.openFor()

    ChooserControl {
        id: chooser
        folders: add.folders
        shown: add.visible
    }
    FolderKindMenu {
        id: menu
        objectName: "addFolderKindMenu"
        trigger: add
        onPicked: key => {
            chooser.pickFolderKind(key)
            add.kindPicked()
            chooser.choose()
        }
    }
}
