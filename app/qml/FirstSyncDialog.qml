// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

// The daemon's first-sync choice: back up first, or sync now.
OverlayDialog {
    id: dialog
    required property DeviceHandle device
    readonly property var choice: device?.firstSyncDialog ?? ({})
    readonly property bool wanted: device?.firstSyncOpen ?? false
    title: choice.title ?? ""
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    implicitWidth: Theme.firstSyncDialogWidth
    titleSize: Theme.libraryTrashTitleSize
    titleInset: Theme.libraryTrashTitleInset
    titleLineHeight: Theme.libraryTrashTitleLineHeight
    cornerRadius: Theme.libraryTrashCornerRadius
    leftPadding: Theme.libraryTrashSideInset
    rightPadding: leftPadding
    topPadding: Theme.libraryTrashPathInset
    bottomPadding: Theme.pageBottom
    onWantedChanged: {
        if (wanted)
            open()
        else
            close()
    }
    Component.onCompleted: if (wanted) open()
    onOpened: backupFirst.forceActiveFocus(Qt.PopupFocusReason)
    onClosed: device?.dismissFirstSync()

    component Line: RowLayout {
        id: line
        required property url glyph
        required property string text
        property color ink: Theme.ink
        visible: text !== ""
        Layout.fillWidth: true
        spacing: Theme.gap
        Impl.IconImage {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: Theme.icon
            Layout.preferredHeight: Theme.icon
            sourceSize: Qt.size(Theme.icon, Theme.icon)
            source: line.glyph
            color: line.ink
        }
        Text {
            Layout.fillWidth: true
            text: line.text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: line.ink
            font.family: Theme.fontFamily
            font.pixelSize: Theme.bodySize
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.libraryTrashPathInset
        Line {
            objectName: "firstSyncBackupText"
            glyph: Theme.assets + "i-arrow-down.svg"
            text: dialog.choice.backupText ?? ""
        }
        Line {
            objectName: "firstSyncSyncText"
            glyph: Theme.assets + "i-refresh.svg"
            text: dialog.choice.syncText ?? ""
        }
        Line {
            objectName: "firstSyncWarning"
            glyph: Theme.assets + "i-alert-triangle.svg"
            text: dialog.choice.warningText ?? ""
            ink: Theme.dangerInk
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            Layout.topMargin: Theme.rowPadding
            spacing: Theme.rowPadding
            ActionButton {
                implicitHeight: Theme.libraryTrashButtonSize
                text: dialog.choice.cancelLabel ?? ""
                glyph: Theme.assets + "i-close.svg"
                onClicked: dialog.close()
            }
            ActionButton {
                objectName: "firstSyncNow"
                implicitHeight: Theme.libraryTrashButtonSize
                text: dialog.choice.syncNowLabel ?? ""
                glyph: Theme.assets + "i-refresh.svg"
                onClicked: dialog.device?.chooseFirstSync("sync-now")
            }
            ActionButton {
                id: backupFirst
                objectName: "firstSyncBackupFirst"
                implicitHeight: Theme.libraryTrashButtonSize
                text: dialog.choice.backupFirstLabel ?? ""
                glyph: Theme.assets + "i-arrow-down.svg"
                surface: palette.highlight
                foreground: palette.highlightedText
                edge: AccentColors.line(palette.highlight)
                onClicked: dialog.device?.chooseFirstSync("backup-first")
            }
        }
    }
}
