// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: editor
    required property bool currentSelection
    property var initial: null
    property string coverPath: ""
    readonly property bool hasAlbum: initial?.kind === "song"
    readonly property bool artistChanged: artistField.text !== (initial?.artist ?? "")
    readonly property bool hasChanges: !!initial && (titleField.text !== initial.title || artistChanged
        || (hasAlbum && albumField.text !== initial.album) || trackField.value !== initial.trackNumber
        || coverPath !== "")
    signal saveRequested(var fields, string label)

    title: "Edit staged item"
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    padding: Theme.headerPadding
    palette.window: Theme.page
    palette.windowText: Theme.ink
    palette.base: Theme.field
    palette.text: Theme.ink
    palette.button: Theme.field
    palette.buttonText: Theme.ink
    palette.mid: Theme.ruleStrong
    palette.highlight: Theme.sky
    palette.highlightedText: Theme.skyInk
    font.family: Theme.fontFamily
    font.pixelSize: Theme.bodySize

    function showItem(row) {
        initial = row
        titleField.text = row.title
        artistField.text = row.artist
        albumField.text = row.album
        trackField.value = row.trackNumber
        remember.checked = false
        coverPath = ""
        open()
        titleField.forceActiveFocus()
    }

    function save() {
        if (!currentSelection || !hasChanges)
            return
        const fields = {}
        if (titleField.text !== initial.title)
            fields.title = titleField.text
        if (artistChanged)
            fields.artist = artistField.text
        if (hasAlbum && albumField.text !== initial.album)
            fields.album = albumField.text
        if (trackField.value !== initial.trackNumber)
            fields.trackNumber = trackField.value
        if (coverPath !== "")
            fields.coverPath = coverPath
        if (remember.visible && remember.enabled && remember.checked)
            fields.rememberArtistAlias = true
        saveRequested(fields, title)
        close()
    }

    onCurrentSelectionChanged: {
        if (!currentSelection && visible)
            close()
    }
    onAboutToHide: picker.close()

    component FieldLabel: Label {
        color: Theme.ink
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
    }

    component EditField: TextField {
        id: field
        Layout.fillWidth: true
        implicitHeight: Theme.buttonHeight
        color: Theme.ink
        leftPadding: Theme.rowPadding
        rightPadding: leftPadding
        selectByMouse: true
        background: Rectangle {
            color: Theme.field
            radius: Theme.buttonRadius
            border.color: field.activeFocus ? Theme.orange : Theme.buttonLine
            border.width: field.activeFocus ? Theme.outlineWidth : Theme.ruleWidth
        }
    }

    contentItem: GridLayout {
        columns: 2
        columnSpacing: Theme.rowGap
        rowSpacing: Theme.gap
        FieldLabel { text: "Title" }
        EditField { id: titleField; Accessible.name: "Title" }
        FieldLabel {
            text: "Artist"
            Layout.alignment: Qt.AlignTop
            Layout.preferredHeight: Theme.buttonHeight
            verticalAlignment: Text.AlignVCenter
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.gap
            EditField { id: artistField; Accessible.name: "Artist" }
            CheckBox {
                id: remember
                visible: editor.artistChanged && (editor.initial?.artist ?? "") !== ""
                enabled: artistField.text !== ""
                text: "Remember artist rename for future files"
                spacing: Theme.gap
                font.pixelSize: Theme.labelSize
            }
        }
        FieldLabel { text: "Album"; visible: editor.hasAlbum }
        EditField { id: albumField; Accessible.name: "Album"; visible: editor.hasAlbum }
        FieldLabel { text: "Track number" }
        SpinBox {
            id: trackField
            implicitHeight: Theme.buttonHeight
            to: 2147483647
            editable: true
            Accessible.name: "Track number"
        }
        FieldLabel { text: "Cover image" }
        RowLayout {
            Layout.preferredWidth: Theme.nameWidth
            spacing: Theme.gap
            FieldLabel {
                id: coverLabel
                Layout.fillWidth: true
                text: editor.coverPath || editor.initial?.artwork || "No cover image"
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                HoverHandler { id: coverHover }
                ToolTip.visible: coverHover.hovered && coverLabel.truncated
                ToolTip.text: coverLabel.text
            }
            ActionButton {
                text: "Browse..."
                onClicked: picker.open()
            }
        }
    }

    footer: RowLayout {
        spacing: Theme.gap
        Item { Layout.fillWidth: true }
        ActionButton {
            Layout.topMargin: Theme.gap
            Layout.bottomMargin: Theme.headerPadding
            text: "Cancel"
            quiet: true
            onClicked: editor.reject()
        }
        ActionButton {
            Layout.topMargin: Theme.gap
            Layout.bottomMargin: Theme.headerPadding
            Layout.rightMargin: Theme.headerPadding
            text: "Save"
            enabled: editor.currentSelection && editor.hasChanges
            onClicked: editor.save()
        }
    }

    FileDialog {
        id: picker
        title: "Choose cover image"
        nameFilters: ["JPEG and PNG images (*.jpg *.jpeg *.png *.JPG *.JPEG *.PNG)"]
        onAccepted: {
            if (editor.visible && editor.currentSelection)
                editor.coverPath = LocalFile.path(selectedFile)
        }
    }
}
