// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: control
    required property ItemView folders
    property int requestId: 0
    property string owner: ""
    readonly property bool canChoose: visible && folders.ready
    readonly property bool currentSession: canChoose && owner !== "" && owner === IputBus.owner
    spacing: Theme.gap

    function chooseFolder() {
        owner = IputBus.owner
        if (currentSession)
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
    ComboBox {
        id: kind
        Layout.minimumWidth: Theme.folderTitleWidth
        Layout.preferredHeight: Theme.buttonHeight
        implicitContentWidthPolicy: ComboBox.WidestText
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
        Accessible.name: "Video kind for the new folder"
        model: ["Music videos", "Movies"]
        enabled: control.canChoose && control.requestId === 0
    }
    Connections {
        target: PortalChooser
        function onFolderChosen(requestId: int, path: string) {
            if (requestId !== control.requestId)
                return
            control.requestId = 0
            if (control.currentSession)
                control.folders.addFolder(path, kind.currentIndex === 1 ? "movies" : "music-videos")
        }
        function onFailed(requestId: int, message: string) {
            if (requestId === control.requestId) {
                control.requestId = 0
                IputBus.notify("Add library folder", message)
            }
        }
        function onCancelled(requestId: int) {
            if (requestId === control.requestId)
                control.requestId = 0
        }
    }
}
