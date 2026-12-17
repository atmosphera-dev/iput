// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Dialogs
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: editor
    required property bool currentSelection
    property var initial: null
    property url pickedCover: ""
    readonly property string coverPath: LocalFile.path(pickedCover)
    readonly property url currentCover: initial?.image ?? ""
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

    function showItem(row) {
        initial = row
        titleField.text = row.title
        artistField.text = row.artist
        albumField.text = row.album
        trackField.value = row.trackNumber
        pickedCover = ""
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
        background: InputFrame { focused: field.activeFocus }
    }

    component StepIndicator: Item {
        id: end
        required property string symbol
        required property bool pressed
        width: Theme.buttonHeight
        Impl.IconImage {
            anchors.centerIn: parent
            width: Theme.markerIcon
            height: width
            color: end.enabled && end.pressed ? Theme.orange : end.enabled ? Theme.ink : Theme.disabledLine
            source: Theme.assets + "i-" + end.symbol + ".svg"
        }
    }

    contentItem: GridLayout {
        columns: 2
        columnSpacing: Theme.rowGap
        rowSpacing: Theme.gap
        FieldLabel { text: "Title" }
        EditField { id: titleField; Accessible.name: "Title" }
        FieldLabel { text: "Artist" }
        EditField { id: artistField; Accessible.name: "Artist" }
        FieldLabel { text: "Album"; visible: editor.hasAlbum }
        EditField { id: albumField; Accessible.name: "Album"; visible: editor.hasAlbum }
        FieldLabel { text: "Track number" }
        SpinBox {
            id: trackField
            Layout.fillWidth: true
            implicitHeight: Theme.buttonHeight
            padding: Theme.zero
            to: 2147483647
            editable: true
            Accessible.name: "Track number"
            background: InputFrame { focused: trackField.activeFocus }
            down.indicator: StepIndicator {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                symbol: "minus"
                pressed: trackField.down.pressed
            }
            up.indicator: StepIndicator {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                symbol: "plus"
                pressed: trackField.up.pressed
            }
            contentItem: TextInput {
                text: trackField.displayText
                clip: true
                font: trackField.font
                color: Theme.ink
                selectionColor: Theme.sky
                selectedTextColor: Theme.skyInk
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                validator: trackField.validator
                inputMethodHints: trackField.inputMethodHints
                selectByMouse: true
            }
        }
        FieldLabel { text: "Cover image" }
        RowLayout {
            Layout.preferredWidth: Theme.nameWidth
            spacing: Theme.gap
            ArtworkTile { source: editor.coverPath !== "" ? editor.pickedCover : editor.currentCover }
            FieldLabel {
                id: coverLabel
                Layout.fillWidth: true
                text: editor.coverPath !== "" ? LocalFile.name(editor.pickedCover)
                    : editor.currentCover.toString() !== "" ? "Current cover" : "No cover image"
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
            Layout.bottomMargin: editor.bottomPadding
            text: "Cancel"
            quiet: true
            onClicked: editor.reject()
        }
        ActionButton {
            Layout.topMargin: Theme.gap
            Layout.bottomMargin: editor.bottomPadding
            Layout.rightMargin: editor.rightPadding
            text: "Save"
            surface: Theme.sky
            foreground: Theme.skyInk
            edge: Theme.accentLine
            font.bold: true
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
                editor.pickedCover = selectedFile
        }
    }
}
