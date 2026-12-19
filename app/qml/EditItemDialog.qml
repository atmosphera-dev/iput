// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: editor
    required property bool currentSelection
    property var initial: null
    property url pickedCover: ""
    property int coverRequest: 0
    property int coverGeneration: 0
    readonly property string coverPath: LocalFile.path(pickedCover)
    readonly property url currentCover: initial?.image ?? ""
    readonly property bool showSongFields: initial?.showTrackNumber === true
    readonly property bool artistChanged: artistField.text !== (initial?.artist ?? "")
    readonly property bool hasChanges: !!initial && (titleField.text !== initial.title || artistChanged
        || (showSongFields && (albumField.text !== initial.album || trackField.value !== initial.trackNumber))
        || coverPath !== "")
    signal saveRequested(var fields, string label)

    title: initial?.editDialogTitle ?? ""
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
        if (showSongFields && albumField.text !== initial.album)
            fields.album = albumField.text
        if (showSongFields && trackField.value !== initial.trackNumber)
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
    onAboutToHide: {
        if (coverRequest !== 0)
            PortalChooser.cancel(coverRequest)
    }

    component FieldLabel: Label {
        color: Theme.ink
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
    }

    component EditField: AppTextField {
        Layout.fillWidth: true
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
        FieldLabel { text: "Album"; visible: editor.showSongFields }
        EditField { id: albumField; Accessible.name: "Album"; visible: editor.showSongFields }
        FieldLabel { text: "Track number"; visible: editor.showSongFields }
        SpinBox {
            id: trackField
            visible: editor.showSongFields
            Layout.fillWidth: true
            implicitHeight: Theme.buttonHeight
            padding: Theme.zero
            leftPadding: height
            rightPadding: height
            to: 2147483647
            editable: true
            textFromValue: (value, locale) => value === 0 ? "" : Number(value).toLocaleString(locale, 'f', 0)
            valueFromText: (text, locale) => text === "" ? 0 : Number.fromLocaleString(locale, text)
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
            contentItem: AppTextField {
                text: trackField.displayText
                placeholderText: trackField.value === 0 ? editor.initial?.unsetTrackLabel ?? "" : ""
                placeholderTextColor: Theme.muted
                padding: Theme.zero
                leftPadding: Theme.zero
                rightPadding: Theme.zero
                background: null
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
        FieldLabel { text: "Cover image"; Layout.alignment: Qt.AlignVCenter }
        RowLayout {
            Layout.preferredWidth: Theme.nameWidth
            spacing: Theme.gap
            ArtworkTile {
                Layout.preferredWidth: Theme.editorCoverSize
                Layout.preferredHeight: Theme.editorCoverSize
                source: editor.coverPath !== "" ? editor.pickedCover : editor.currentCover
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.smallGap
                FieldLabel {
                    id: coverLabel
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: editor.coverPath !== "" ? LocalFile.name(editor.pickedCover)
                        : editor.currentCover.toString() !== "" ? "" : editor.initial?.emptyCoverLabel ?? ""
                    textFormat: Text.PlainText
                    elide: Text.ElideMiddle
                    HoverHandler { id: coverHover }
                    AppToolTip {
                        visible: coverHover.hovered && coverLabel.truncated
                        text: coverLabel.text
                    }
                }
                ActionButton {
                    Layout.alignment: Qt.AlignLeft
                    text: editor.initial?.chooseCoverLabel ?? ""
                    enabled: editor.currentSelection && !PortalChooser.busy
                    onClicked: {
                        editor.coverGeneration = AppSession.generation
                        editor.coverRequest = PortalChooser.chooseImage(text)
                    }
                }
            }
        }
    }

    footer: DialogActions {
        acceptText: "Save"
        canAccept: editor.currentSelection && editor.hasChanges
        onRejected: editor.reject()
        onAccepted: editor.save()
    }

    Connections {
        target: PortalChooser
        function onImageChosen(requestId: int, path: string) {
            if (requestId !== editor.coverRequest)
                return
            editor.coverRequest = 0
            if (editor.visible && editor.currentSelection && editor.coverGeneration === AppSession.generation)
                editor.pickedCover = LocalFile.fromPath(path)
        }
        function onFailed(requestId: int, message: string) {
            if (requestId === editor.coverRequest) {
                editor.coverRequest = 0
                AppSession.notify(editor.initial?.chooseCoverLabel ?? "Choose cover image", message)
            }
        }
        function onCancelled(requestId: int) {
            if (requestId === editor.coverRequest)
                editor.coverRequest = 0
        }
    }
}
