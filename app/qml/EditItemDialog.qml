// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: editor
    required property EditDraft draft
    property int coverRequest: 0
    property int coverGeneration: 0

    title: draft.dialogTitle
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape

    Connections {
        target: editor.draft
        function onActiveChanged() {
            if (editor.draft.active) {
                editor.open()
                titleField.forceActiveFocus()
            } else {
                editor.close()
            }
        }
    }
    onAboutToHide: {
        if (coverRequest !== 0)
            PortalChooser.cancel(coverRequest)
    }
    onClosed: draft.cancel()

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
        EditField {
            id: titleField
            Accessible.name: "Title"
            text: editor.draft.title
            onTextEdited: editor.draft.setTitle(text)
        }
        FieldLabel { text: "Artist" }
        EditField {
            Accessible.name: "Artist"
            text: editor.draft.artist
            onTextEdited: editor.draft.setArtist(text)
        }
        FieldLabel { text: "Album"; visible: editor.draft.showSongFields }
        EditField {
            Accessible.name: "Album"
            visible: editor.draft.showSongFields
            text: editor.draft.album
            onTextEdited: editor.draft.setAlbum(text)
        }
        FieldLabel { text: "Track number"; visible: editor.draft.showSongFields }
        SpinBox {
            id: trackField
            visible: editor.draft.showSongFields
            Layout.fillWidth: true
            implicitHeight: Theme.buttonHeight
            padding: Theme.zero
            leftPadding: height
            rightPadding: height
            to: editor.draft.maxTrack
            value: editor.draft.trackNumber
            onValueModified: editor.draft.setTrackNumber(value)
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
                placeholderText: trackField.value === 0 ? editor.draft.unsetTrackLabel : ""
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
                source: editor.draft.cover
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.smallGap
                FieldLabel {
                    id: coverLabel
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: editor.draft.coverName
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
                    text: editor.draft.chooseCoverLabel
                    enabled: editor.draft.active && !PortalChooser.busy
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
        canAccept: editor.draft.active && editor.draft.dirty
        onRejected: editor.reject()
        onAccepted: editor.draft.submit()
    }

    Connections {
        target: PortalChooser
        function onImageChosen(requestId: int, path: string) {
            if (requestId !== editor.coverRequest)
                return
            editor.coverRequest = 0
            if (editor.visible && editor.draft.active && editor.coverGeneration === AppSession.generation)
                editor.draft.chooseCover(path)
        }
        function onFailed(requestId: int, message: string) {
            if (requestId === editor.coverRequest) {
                editor.coverRequest = 0
                AppSession.notify(editor.draft.chooseCoverLabel || "Choose cover image", message)
            }
        }
        function onCancelled(requestId: int) {
            if (requestId === editor.coverRequest)
                editor.coverRequest = 0
        }
    }
}
