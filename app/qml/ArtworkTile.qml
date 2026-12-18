// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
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
    Impl.IconImage {
        anchors.centerIn: parent
        width: Theme.artPlaceholderSize
        height: width
        visible: art.status !== Image.Ready
        source: Theme.assets + (tile.video ? "i-film.svg" : "i-vinyl.svg")
        color: Theme.muted
    }
}
