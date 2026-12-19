// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: control
    required property BrowserModel folders
    property int requestId: 0
    property int chooserGeneration: 0
    property string requestedKind: ""
    readonly property bool canChoose: visible && folders.ready && AppSession.available
    readonly property bool currentSession: canChoose && chooserGeneration === AppSession.generation
    spacing: Theme.gap

    function chooseFolder() {
        if (!canChoose || requestId !== 0 || PortalChooser.busy)
            return
        chooserGeneration = AppSession.generation
        requestedKind = kind.videoKind(kind.currentIndex)
        requestId = PortalChooser.chooseFolder("Add folder...")
    }

    onCurrentSessionChanged: {
        if (!currentSession && requestId !== 0)
            PortalChooser.cancel(requestId)
    }
    Component.onDestruction: {
        if (requestId !== 0)
            PortalChooser.cancel(requestId)
    }

    ActionButton {
        text: "Add folder..."
        surface: Theme.sky
        foreground: Theme.skyInk
        edge: Theme.accentLine
        font.bold: true
        enabled: control.canChoose && !PortalChooser.busy
        onClicked: control.chooseFolder()
    }
    FolderKindPicker {
        id: kind
        onActivated: index => committedKind = videoKind(index)
        enabled: control.canChoose && control.requestId === 0
    }
    Connections {
        target: PortalChooser
        function onFolderChosen(requestId: int, path: string) {
            if (requestId !== control.requestId)
                return
            control.requestId = 0
            if (control.currentSession)
                control.folders.addFolder(path, control.requestedKind)
        }
        function onFailed(requestId: int, message: string) {
            if (requestId === control.requestId) {
                control.requestId = 0
                AppSession.notify("Add library folder", message)
            }
        }
        function onCancelled(requestId: int) {
            if (requestId === control.requestId)
                control.requestId = 0
        }
    }
}
