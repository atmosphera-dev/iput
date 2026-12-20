// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

Item {
    id: art
    required property DeviceHandle device
    property color connector: Theme.connectorDefault
    readonly property string statusText: device?.statusText ?? ""
    readonly property string batteryDetail: device?.lcdIcon === "battery" ? device.batteryDetail : ""
    readonly property string detail: [statusText, batteryDetail].filter(value => value !== "").join("\n")
    // LCD frame in the shared 2048 x 2048 SVG viewBox.
    readonly property real svgUnit: width / 2048

    implicitWidth: Theme.headerDeviceSize
    implicitHeight: Theme.headerDeviceSize
    clip: true
    activeFocusOnTab: statusText !== ""
    Accessible.role: Accessible.Graphic
    Accessible.name: statusText
    Accessible.description: batteryDetail
    Accessible.ignored: statusText === ""

    Image {
        anchors.fill: parent
        source: art.device === null ? "" : DeviceArtwork.frame(art.device.lcdArtwork,
            art.device.bodyColor || Theme.defaultBody, art.device.wheelColor || Theme.wheel,
            art.connector)
        fillMode: Image.PreserveAspectFit
    }
    LcdContent {
        x: 377 * art.svgUnit
        y: 287 * art.svgUnit
        width: 1294 * art.svgUnit
        height: 1020 * art.svgUnit
        glyph: art.device?.lcdIcon ?? ""
        caption: art.device?.lcdText ?? ""
        charge: art.device?.lcdCharge ?? -1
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
