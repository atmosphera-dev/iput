// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: dialog
    required property MediaPreviewPlayer player
    property bool active: false
    property string actionText: ""
    property url actionGlyph
    property string badgeDetails: ""
    signal contextRequested()
    title: player.title
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    spacing: Theme.zero
    topPadding: Theme.zero
    bottomPadding: Theme.zero
    background: Rectangle {
        radius: Theme.buttonRadius
        color: Theme.previewBand
        border.width: Theme.ruleWidth
        border.color: Theme.dialogLine
    }

    onActiveChanged: {
        if (active)
            open()
        else
            close()
    }
    onClosed: {
        if (active)
            player.stop()
    }

    Shortcut {
        sequence: "Space"
        enabled: dialog.opened
        onActivated: dialog.player.togglePlayPause()
    }

    header: RowLayout {
        spacing: Theme.largeGap
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: dialog.leftPadding
            Layout.topMargin: Theme.rowPadding
            Layout.bottomMargin: Theme.rowPadding
            spacing: Theme.tinyGap
            Label {
                Layout.fillWidth: true
                text: dialog.player.title
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.previewHeadingSize
                font.bold: true
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.mediumGap
                Text {
                    visible: text !== ""
                    Layout.fillWidth: true
                    Layout.maximumWidth: implicitWidth
                    text: dialog.player.metaLine
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.smallSize
                }
                MetadataBadge {
                    visible: text !== ""
                    text: dialog.player.badgeText
                    details: dialog.badgeDetails
                }
                Item { Layout.fillWidth: true }
            }
        }
        ActionButton {
            Layout.rightMargin: dialog.rightPadding
            text: "Close"
            display: AbstractButton.IconOnly
            glyph: Theme.assets + "i-close.svg"
            quiet: true
            onClicked: dialog.close()
        }
    }

    contentItem: ColumnLayout {
        focus: true
        spacing: Theme.zero
        VideoSurface {
            Layout.preferredWidth: Theme.previewVideoWidth
            Layout.preferredHeight: width * Theme.previewVideoHeight / Theme.previewVideoWidth
            Layout.fillHeight: true
            Layout.fillWidth: true
            player: dialog.player
            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width - 2 * Theme.largeGap, message.implicitWidth + 2 * Theme.headerPadding)
                height: message.height + 2 * Theme.gap
                visible: message.text !== ""
                color: Theme.previewButtonSurface
                radius: Theme.buttonRadius
                Text {
                    id: message
                    anchors.centerIn: parent
                    width: Math.max(0, parent.width - 2 * Theme.headerPadding)
                    text: dialog.player.errorText || (dialog.player.loading ? "Opening file..." : "")
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    maximumLineCount: 4
                    elide: Text.ElideRight
                    color: Theme.previewButtonInk
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.rowPadding
            Layout.bottomMargin: Theme.rowPadding
            spacing: Theme.largeGap
            PreviewControls { Layout.fillWidth: true; player: dialog.player }
            ActionButton {
                visible: dialog.actionText !== ""
                text: dialog.actionText
                glyph: dialog.actionGlyph
                onClicked: dialog.contextRequested()
            }
        }
    }
}
