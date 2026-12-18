// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: control
    required property ItemView folders
    spacing: Theme.gap

    ActionButton {
        text: "Add folder..."
        surface: Theme.sky
        foreground: Theme.skyInk
        edge: Theme.accentLine
        font.bold: true
        enabled: control.folders.ready && !chooser.visible
        onClicked: {
            chooser.owner = IputBus.owner
            if (chooser.currentSession)
                chooser.open()
        }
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
        enabled: control.folders.ready && !chooser.visible
    }
    FolderDialog {
        id: chooser
        title: "Add folder..."
        property string owner: ""
        readonly property bool currentSession: control.visible && control.folders.ready
                                               && owner !== "" && owner === IputBus.owner
        onCurrentSessionChanged: {
            if (!currentSession && visible)
                close()
        }
        onAccepted: {
            if (currentSession)
                control.folders.addFolder(LocalFile.path(selectedFolder), kind.currentIndex === 1 ? "movies" : "music-videos")
        }
    }
}
