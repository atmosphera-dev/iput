// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

// Kind menu for a folder row or Add folder, anchored below the trigger's right edge.
ChoicePopup {
    id: menu
    property string committedKind: ""
    readonly property var choices: ChoiceCatalog.folderChoices(committedKind)
    readonly property real menuWidth: Math.max(Theme.kindMenuMinWidth, Math.ceil(Math.max(
        ...choices.map(choice => metrics.advanceWidth(choice.label))))
        + 2 * Theme.buttonPadding + Theme.kindIconColumn + 2 * Theme.kindLabelGap
        + Theme.markerIcon + 2 * Theme.kindMenuInset)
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
    padding: Theme.kindMenuInset
    x: trigger.width - width
    y: below ? trigger.height + Theme.kindMenuOffset : -height - Theme.kindMenuOffset
    background: Item {
        Rectangle {
            anchors.fill: parent
            anchors.topMargin: Theme.hairGap
            anchors.bottomMargin: -Theme.tinyGap
            radius: Theme.kindMenuRadius
            color: Theme.ink
            opacity: Theme.dark ? 0.32 : 0.08
        }
        Rectangle {
            anchors.fill: parent
            radius: Theme.kindMenuRadius
            color: Theme.field
            border.width: Theme.ruleWidth
            border.color: Theme.rule
        }
    }
    onActivated: index => {
        const key = choices[index]?.key ?? ""
        if (key !== "" && key !== committedKind)
            menu.picked(key)
    }

    function openMenu() { openFor(menuWidth) }

    FontMetrics {
        id: metrics
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
        font.bold: true
    }
}
