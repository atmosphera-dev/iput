// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: bar
    required property MediaPreviewPlayer player
    property url artwork
    implicitHeight: body.implicitHeight
    color: Theme.previewBand

    ColumnLayout {
        id: body
        anchors.fill: parent
        spacing: Theme.zero
        Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.contentInset
            Layout.rightMargin: Theme.contentInset
            Layout.topMargin: Theme.mediumGap
            Layout.bottomMargin: Theme.mediumGap
            spacing: Theme.largeGap
            ArtworkTile {
                Layout.preferredWidth: Theme.previewCoverSize
                Layout.preferredHeight: Theme.previewCoverSize
                source: bar.artwork
            }
            ColumnLayout {
                Layout.preferredWidth: Theme.previewMetaWidth
                spacing: Theme.hairGap
                Text {
                    Layout.fillWidth: true
                    text: bar.player.title
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                    font.bold: true
                }
                Text {
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: bar.player.errorText || (bar.player.loading ? "Opening file..." : bar.player.subtitle)
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.smallSize
                }
            }
            PreviewControls { Layout.fillWidth: true; player: bar.player }
            ActionButton {
                text: "Stop"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-player-stop.svg"
                Accessible.name: "Stop preview"
                quiet: true
                onClicked: bar.player.stop()
            }
        }
    }
}
