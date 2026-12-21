// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: dialog
    required property PreviewPlayer player
    property bool active: false
    property string actionText: ""
    property url actionGlyph
    property string badgeDetails: ""
    signal contextRequested()
    signal dismissed()
    title: player.title
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    spacing: Theme.zero
    topPadding: Theme.zero
    bottomPadding: Theme.zero
    readonly property real viewportScale: Math.max(0, Math.min(1,
        ((parent?.width ?? 0) - 2 * Theme.headerPadding - leftPadding - rightPadding) / Theme.previewVideoWidth,
        ((parent?.height ?? 0) - 2 * Theme.headerPadding - Theme.previewHeaderHeight
            - Theme.previewControlsHeight) / Theme.previewVideoHeight))
    readonly property real viewportHeight: Theme.previewVideoHeight * viewportScale
    contentWidth: Theme.previewVideoWidth * viewportScale
    contentHeight: viewportHeight + Theme.previewControlsHeight
    width: contentWidth + leftPadding + rightPadding
    height: contentHeight + Theme.previewHeaderHeight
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
    onClosed: dismissed()

    Shortcut {
        sequence: "Space"
        enabled: dialog.opened && !controls.volumeHandlesSpace
        onActivated: dialog.player.togglePlayPause()
    }

    header: Item {
        implicitHeight: Theme.previewHeaderHeight
        clip: true
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: dialog.leftPadding
            anchors.rightMargin: dialog.rightPadding
            spacing: Theme.largeGap
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 0
                spacing: Theme.tinyGap
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.minimumHeight: Theme.previewTitleLane
                    Layout.maximumHeight: Theme.previewTitleLane
                    verticalAlignment: Text.AlignVCenter
                    maximumLineCount: 1
                    text: dialog.player.title
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.previewHeadingSize
                    font.bold: true
                }
                Item {
                    Layout.fillWidth: true
                    Layout.minimumHeight: Theme.previewMetadataLane
                    Layout.maximumHeight: Theme.previewMetadataLane
                    RowLayout {
                        anchors.fill: parent
                        spacing: Theme.mediumGap
                        Text {
                            objectName: "previewMetaLine"
                            visible: text !== ""
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: Math.ceil(implicitWidth)
                            maximumLineCount: 1
                            text: dialog.player.metaLine
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: Theme.muted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.smallSize
                        }
                        MetadataBadge {
                            visible: text !== ""
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: Theme.previewBadgeMaxWidth
                            Layout.maximumHeight: Theme.previewMetadataLane
                            maximumLineCount: 1
                            text: dialog.player.badgeText
                            details: dialog.badgeDetails
                        }
                        Item { Layout.fillWidth: true; Layout.preferredWidth: 1 }
                    }
                }
            }
            ActionButton {
                objectName: "videoClose"
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: Theme.smallGap
                Layout.minimumWidth: Theme.buttonHeight
                Layout.maximumWidth: Theme.buttonHeight
                Layout.minimumHeight: Theme.buttonHeight
                Layout.maximumHeight: Theme.buttonHeight
                text: "Close"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-close.svg"
                surface: Theme.clear
                edge: Theme.clear
                onClicked: dialog.close()
            }
        }
    }

    contentItem: Column {
        focus: true
        VideoSurface {
            width: dialog.contentWidth
            height: dialog.viewportHeight
            clip: true
            player: dialog.player
            Rectangle {
                anchors.centerIn: parent
                width: Math.max(0, Math.min(parent.width - 2 * Theme.largeGap,
                    Math.ceil(message.implicitWidth) + 2 * Theme.headerPadding))
                height: Math.min(parent.height, message.height + 2 * Theme.gap)
                clip: true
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
        Item {
            width: dialog.contentWidth
            height: Theme.previewControlsHeight
            clip: true
            RowLayout {
                anchors.fill: parent
                spacing: Theme.gap
                PreviewControls {
                    id: controls
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    player: dialog.player
                }
                Item {
                    Layout.minimumWidth: Theme.previewActionWidth
                    Layout.maximumWidth: Theme.previewActionWidth
                    Layout.minimumHeight: Theme.buttonHeight
                    Layout.maximumHeight: Theme.buttonHeight
                    ActionButton {
                        anchors.fill: parent
                        visible: dialog.actionText !== ""
                        text: dialog.actionText
                        glyph: dialog.actionGlyph
                        onClicked: dialog.contextRequested()
                    }
                }
            }
        }
    }
}
