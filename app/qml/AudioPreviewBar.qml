// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: bar
    required property PreviewPlayer player
    spacing: Theme.gap
            ArtworkTile {
                Layout.preferredWidth: Theme.previewCoverSize
                Layout.preferredHeight: Theme.previewCoverSize
                source: bar.player.artUrl
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: Theme.previewMetaWidth
                Layout.maximumWidth: Theme.previewMetaWidth
                Layout.minimumWidth: Theme.measureWidth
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
                Layout.minimumWidth: Theme.buttonHeight
                Layout.maximumWidth: Theme.buttonHeight
                Layout.minimumHeight: Theme.buttonHeight
                Layout.maximumHeight: Theme.buttonHeight
                text: "Stop"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-player-stop.svg"
                Accessible.name: "Stop preview"
                quiet: true
                onClicked: bar.player.stop()
            }
}
