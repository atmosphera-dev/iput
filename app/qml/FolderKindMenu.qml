// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

// Kind menu for a folder row or Add folder, anchored below the trigger's right edge.
ChoicePopup {
    id: menu
    property string committedKind: ""
    readonly property var choices: ChoiceCatalog.folderChoices(committedKind)
    signal picked(string key)

    options: choices.map(choice => ({
        label: choice.label,
        icon: choice.icon,
        glyphSize: choice.icon === "music-movie" ? Qt.size(Theme.kindPairWidth, Theme.kindPairHeight)
                                                 : Qt.size(Theme.kindGlyph, Theme.kindGlyph)
    }))
    currentIndex: committedKind === "" ? -1 : ChoiceCatalog.folderIndex(committedKind)
    softSelection: true
    boldCommitted: true
    itemHeight: Theme.kindMenuItem
    glyphColumn: Theme.kindIconColumn
    glyphGap: Theme.kindLabelGap
    minimumWidth: Theme.kindMenuMinWidth
    cornerRadius: Theme.kindMenuRadius
    edgeColor: Theme.rule
    shadow: true
    padding: Theme.kindMenuInset
    anchorRight: true
    y: below ? trigger.height + Theme.kindMenuOffset : -height - Theme.kindMenuOffset
    onActivated: index => {
        const key = choices[index]?.key ?? ""
        if (key !== "" && key !== committedKind)
            menu.picked(key)
    }
}
