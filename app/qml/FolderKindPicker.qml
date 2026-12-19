// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

ChoiceBox {
    id: picker
    readonly property list<string> kindKeys: ["music", "music-videos", "all"]
    property string committedKind: "music"
    currentIndex: kindKeys.indexOf(committedKind)
    labels: ["Music", "Music videos", "Music & Videos"]
    Accessible.name: "Folder kind: " + text

    function videoKind(index: int): string {
        return picker.kindKeys[index] ?? ""
    }
}
