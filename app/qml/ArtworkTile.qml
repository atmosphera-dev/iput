// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

Rectangle {
    id: tile
    property url source
    property bool video: false
    implicitWidth: video ? Theme.thumbWidth : Theme.coverSize
    implicitHeight: video ? Theme.thumbHeight : Theme.coverSize
    color: Theme.free
    radius: Theme.artRadius

    Image {
        id: art
        anchors.fill: parent
        anchors.margins: Theme.ruleWidth
        source: tile.source
        fillMode: Image.PreserveAspectCrop
        clip: true
        asynchronous: true
    }
    Image {
        anchors.fill: parent
        anchors.margins: Theme.hairGap
        fillMode: Image.PreserveAspectFit
        visible: art.status !== Image.Ready
        source: Theme.assets + (tile.video ? "cover-video.svg" : "cover-music.svg")
    }
}
