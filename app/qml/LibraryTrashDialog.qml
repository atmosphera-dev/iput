// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: dialog
    required property BrowserModel items
    visible: items.trashPath !== ""
    title: "Delete from disk?"
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    implicitWidth: Theme.libraryTrashDialogWidth
    onOpened: cancelButton.forceActiveFocus(Qt.PopupFocusReason)
    onClosed: items.cancelTrash()

    contentItem: ColumnLayout {
        spacing: Theme.largeGap
        TextEdit {
            objectName: "libraryTrashPath"
            Layout.fillWidth: true
            text: dialog.items.trashPath
            textFormat: TextEdit.PlainText
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.WrapAnywhere
            font: dialog.font
            color: Theme.ink
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            spacing: Theme.gap
            ActionButton {
                id: cancelButton
                text: "Cancel"
                glyph: Theme.assets + "i-close.svg"
                onClicked: dialog.items.cancelTrash()
            }
            ActionButton {
                objectName: "libraryTrashConfirm"
                text: "Delete from disk"
                glyph: Theme.assets + "i-trash.svg"
                surface: Theme.dangerButton
                foreground: Theme.railInk
                edge: Theme.dangerButton
                onClicked: dialog.items.confirmTrash()
            }
        }
    }
}
