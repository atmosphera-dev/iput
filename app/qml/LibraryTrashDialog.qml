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
    title: items.trashFolder ? "Move folder to Trash?" : "Move file to Trash?"
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    implicitWidth: items.trashFolder ? Theme.filesTrashWidth : Theme.libraryTrashDialogWidth
    titleSize: Theme.libraryTrashTitleSize
    titleInset: Theme.libraryTrashTitleInset
    titleLineHeight: Theme.libraryTrashTitleLineHeight
    cornerRadius: Theme.libraryTrashCornerRadius
    leftPadding: Theme.libraryTrashSideInset
    rightPadding: leftPadding
    topPadding: Theme.libraryTrashPathInset
    bottomPadding: Theme.pageBottom
    onOpened: cancelButton.forceActiveFocus(Qt.PopupFocusReason)
    onClosed: items.cancelTrash()
    background: Rectangle {
        color: Theme.field
        radius: dialog.cornerRadius
        border.width: Theme.ruleWidth
        border.color: Theme.rule
    }

    contentItem: ColumnLayout {
        spacing: Theme.libraryTrashPathInset
        TextEdit {
            objectName: "libraryTrashPath"
            Layout.fillWidth: true
            Layout.minimumHeight: Theme.libraryTrashPathLineHeight
            text: dialog.items.trashPath
            textFormat: TextEdit.PlainText
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.WrapAnywhere
            font: dialog.font
            color: Theme.ink
        }
        Text {
            objectName: "libraryTrashDetail"
            visible: dialog.items.trashDetail !== ""
            Layout.fillWidth: true
            text: dialog.items.trashDetail
            textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smallSize
        }
        Text {
            objectName: "libraryTrashWarning"
            visible: dialog.items.trashFolder
            Layout.fillWidth: true
            text: "This moves the entire folder, including files outside the Library."
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.ink
            font: dialog.font
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            Layout.topMargin: Theme.rowPadding
            spacing: Theme.rowPadding
            ActionButton {
                id: cancelButton
                implicitHeight: Theme.libraryTrashButtonSize
                text: "Cancel"
                glyph: Theme.assets + "i-close.svg"
                onClicked: dialog.items.cancelTrash()
            }
            ActionButton {
                objectName: "libraryTrashConfirm"
                implicitHeight: Theme.libraryTrashButtonSize
                text: "Move to Trash"
                glyph: Theme.assets + "i-trash.svg"
                surface: Theme.dangerButton
                foreground: Theme.railInk
                edge: Theme.dangerButton
                onClicked: dialog.items.confirmTrash()
            }
        }
    }
}
