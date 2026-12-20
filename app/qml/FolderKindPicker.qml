// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: picker
    required property string committedKind
    signal picked(string key)
    Text {
        text: selector.text
        color: picker.enabled ? Theme.ink : Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
        Accessible.ignored: true
    }
    ChoiceBox {
        id: selector
        objectName: "folderKind"
        currentIndex: ChoiceCatalog.folderIndex(picker.committedKind)
        labels: ChoiceCatalog.folderLabels(picker.committedKind)
        tooltip: Accessible.name
        Accessible.name: "Folder kind: " + text
        onActivated: index => picker.picked(ChoiceCatalog.folderKey(picker.committedKind, index))
    }
}
