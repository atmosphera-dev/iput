// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Shapes
import QtQuick.Controls.impl as Impl
import QtQuick.Controls.Basic as Basic
import IPut.App

Rectangle {
    id: tile
    property url source
    property bool video: false
    property bool canPreview: false
    property bool showPreview: false
    property bool playing: false
    property string placeholderGlyph: video ? "film" : "vinyl"
    property color placeholderInk: Theme.muted
    property bool missing: false
    signal previewRequested()
    implicitWidth: video ? Theme.thumbWidth : Theme.coverSize
    implicitHeight: video ? Theme.thumbHeight : Theme.coverSize
    color: missing ? Theme.clear : Theme.free
    radius: Theme.artRadius

    Shape {
        id: outline
        anchors.fill: parent
        visible: tile.missing
        ShapePath {
            strokeColor: tile.placeholderInk
            strokeWidth: Theme.ruleWidth
            strokeStyle: ShapePath.DashLine
            dashPattern: [3, 2]
            fillColor: Theme.clear
            capStyle: ShapePath.FlatCap
            PathRectangle {
                x: Theme.ruleWidth / 2
                y: x
                width: outline.width - Theme.ruleWidth
                height: outline.height - Theme.ruleWidth
                radius: Theme.artRadius
            }
        }
    }

    Image {
        id: art
        anchors.fill: parent
        anchors.margins: Theme.ruleWidth
        source: tile.missing ? "" : tile.source
        fillMode: Image.PreserveAspectCrop
        clip: true
        asynchronous: true
    }
    Impl.IconImage {
        anchors.centerIn: parent
        width: tile.missing ? Theme.icon : Theme.artPlaceholderSize
        height: width
        visible: art.status !== Image.Ready
        source: Theme.assets + "i-" + tile.placeholderGlyph + ".svg"
        color: tile.placeholderInk
    }
    Basic.Button {
        id: previewButton
        anchors.fill: parent
        visible: tile.canPreview
        hoverEnabled: true
        text: tile.playing ? "Pause" : "Play"
        Accessible.name: text
        onClicked: {
            forceActiveFocus(Qt.MouseFocusReason)
            tile.previewRequested()
        }
        Keys.onReturnPressed: tile.previewRequested()
        Keys.onEnterPressed: tile.previewRequested()
        background: Item {}
        contentItem: Item {
            Rectangle {
                anchors.centerIn: parent
                width: Theme.previewButtonSize
                height: width
                radius: width / 2
                color: Theme.previewButtonSurface
                border.width: previewButton.visualFocus ? Theme.outlineWidth : Theme.zero
                border.color: AccentColors.mark(palette.highlight, Theme.previewButtonSurface)
                visible: tile.showPreview || previewButton.hovered || previewButton.activeFocus
                Impl.IconImage {
                    anchors.centerIn: parent
                    width: Theme.tabIcon
                    height: width
                    color: Theme.previewButtonInk
                    source: Theme.assets + (tile.playing ? "i-player-pause.svg" : "i-player-play.svg")
                }
            }
        }
    }
}
