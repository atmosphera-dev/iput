// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

// The user's full-body iPod artwork, recolored by DeviceArtwork. Children are
// placed on its screen, sized in the screen's own SVG coordinates.
Item {
    id: miniature
    property color bodyColor: Theme.defaultBody
    property color wheelColor: Theme.wheel
    property color screenColor: Theme.podMiniScreen
    property bool preserveAssetMargins: false
    property alias screenContent: screen.data
    // The asset's 818 x 1382 silhouette is centered in its square viewBox.
    implicitWidth: Math.round(implicitHeight * 818 / 1382)
    Accessible.ignored: true
    clip: true

    SvgImage {
        id: art
        readonly property real svgUnit: width / 2048
        anchors.centerIn: parent
        width: miniature.preserveAssetMargins ? Math.min(miniature.width, miniature.height)
            : Math.min(miniature.width / 818, miniature.height / 1382) * 2048
        height: width
        source: DeviceArtwork.miniature(miniature.bodyColor, miniature.wheelColor,
            miniature.screenColor)
    }
    // #ipod-screen in the asset's 2048 x 2048 viewBox.
    Item {
        id: screen
        x: art.x + 716 * art.svgUnit
        y: art.y + 452 * art.svgUnit
        width: 616 * art.svgUnit
        height: 479 * art.svgUnit
    }
}
