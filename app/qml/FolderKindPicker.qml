// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

ChoiceBox {
    id: picker
    required property string committedKind
    signal picked(string key)
    objectName: "folderKind"
    purpose: "Folder kind"
    currentIndex: ChoiceCatalog.folderIndex(committedKind)
    labels: ChoiceCatalog.folderLabels(committedKind)
    onActivated: index => picker.picked(ChoiceCatalog.folderKey(picker.committedKind, index))
}
