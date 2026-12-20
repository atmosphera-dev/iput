// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

Item {
    id: miniature
    property color bodyColor: Theme.defaultBody
    property color wheelColor: Theme.wheel
    Accessible.ignored: true
    clip: true

    Image {
        readonly property int renderedPixels: Math.ceil(width * Screen.devicePixelRatio)
        anchors.centerIn: parent
        // The asset's 818 x 1382 silhouette is centered in its square viewBox.
        width: Math.min(miniature.width / 818, miniature.height / 1382) * 2048
        height: width
        sourceSize: Qt.size(renderedPixels, renderedPixels)
        source: DeviceArtwork.miniature(miniature.bodyColor, miniature.wheelColor,
            Theme.podMiniScreen)
    }
}
