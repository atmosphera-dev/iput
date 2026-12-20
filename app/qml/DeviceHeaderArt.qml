// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

Item {
    id: art
    required property DeviceHandle device
    required property color connector
    readonly property string statusText: device?.statusText ?? ""
    readonly property string batteryDetail: device?.lcdIcon === "battery" ? device.batteryDetail : ""
    readonly property string detail: [statusText, batteryDetail].filter(value => value !== "").join("\n")
    implicitWidth: Theme.headerDeviceSize
    implicitHeight: Theme.headerDeviceSize
    clip: true
    activeFocusOnTab: statusText !== ""
    Accessible.role: Accessible.Graphic
    Accessible.name: statusText
    Accessible.description: batteryDetail
    Accessible.ignored: statusText === ""

    Item {
        id: viewport
        anchors.centerIn: parent
        width: Math.min(art.width, art.height)
        height: width
        // LCD frame in the shared 2048 x 2048 SVG viewBox.
        readonly property real svgUnit: width / 2048

        Image {
            anchors.fill: parent
            source: art.device === null ? "" : DeviceArtwork.frame(art.device.lcdArtwork,
                art.device.bodyColor || Theme.defaultBody, art.device.wheelColor || Theme.wheel,
                art.connector)
            fillMode: Image.PreserveAspectFit
        }
        LcdContent {
            x: 377 * viewport.svgUnit
            y: 287 * viewport.svgUnit
            width: 1294 * viewport.svgUnit
            height: 1020 * viewport.svgUnit
            glyph: art.device?.lcdIcon ?? ""
            caption: art.device?.lcdText ?? ""
            charge: art.device?.lcdCharge ?? -1
        }
    }
    HoverHandler { id: artHover; enabled: art.detail !== "" }
    AppToolTip {
        visible: art.visible && art.detail !== "" && (artHover.hovered || art.activeFocus)
        text: art.detail
    }
    Rectangle {
        anchors.fill: parent
        visible: art.activeFocus
        color: Theme.clear
        border.color: AccentColors.mark(art.palette.highlight, Theme.canvas)
        border.width: Theme.outlineWidth
        radius: Theme.buttonRadius
    }
}
