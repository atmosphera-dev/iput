// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Shapes
import IPut.App

Item {
    id: drawing
    property color bodyColor: Theme.defaultBody
    property color wheelColor: Theme.wheel
    property color accentColor: bodyColor
    property color edgeColor: bodyColor === Theme.defaultBody ? Theme.podEdge : Theme.podDarkEdge
    property bool mini: false
    property string connection: "ready"
    property real progress: Theme.zero
    property string statusText: ""
    readonly property bool plugged: connection !== "disconnected" && connection !== "safe-to-unplug"
    readonly property bool syncing: connection === "syncing"
    readonly property bool safeToUnplug: connection === "safe-to-unplug"
    readonly property real unitWidth: mini ? Theme.miniWidthUnits : Theme.diagramWidthUnits
    readonly property real unitHeight: mini ? Theme.miniHeightUnits : Theme.diagramHeightUnits
    readonly property real fit: Math.min(width / unitWidth, height / unitHeight)
    readonly property color wheelMark: AccentColors.contrast(wheelColor, Theme.podGlyph) < 2
        ? (AccentColors.luminance(wheelColor) < 0.3 ? Theme.wheel : Theme.syncGlyph) : Theme.podGlyph
    implicitHeight: mini ? Theme.railMiniHeight : Theme.diagramHeight
    implicitWidth: implicitHeight * unitWidth / unitHeight
    clip: true
    layer.enabled: visible && width > 0 && height > 0
    layer.samples: 4
    activeFocusOnTab: statusText !== ""
    Accessible.role: Accessible.Graphic
    Accessible.description: statusText
    Accessible.ignored: statusText === ""
    HoverHandler { id: hover; enabled: drawing.statusText !== "" }
    AppToolTip {
        visible: drawing.visible && text !== "" && (hover.hovered || drawing.activeFocus)
        text: drawing.statusText
    }

    Rectangle {
        anchors.fill: parent
        visible: drawing.activeFocus
        color: Theme.clear
        border.color: AccentColors.mark(drawing.palette.highlight, Theme.page)
        border.width: Theme.outlineWidth
        radius: Theme.buttonRadius
    }

    component Fill: ShapePath {
        id: fill
        strokeColor: Theme.clear
        required property string geometry
        PathSvg { path: fill.geometry }
    }

    // SVG viewBox coordinates from combined/mock.html, not layout offsets.
    Item {
        anchors.centerIn: parent
        width: drawing.unitWidth
        height: drawing.unitHeight
        scale: drawing.fit

        Shape {
            visible: drawing.mini
            ShapePath {
                strokeColor: Theme.podMiniEdge; strokeWidth: 1; fillColor: drawing.bodyColor
                PathSvg { path: "M4.5 1H15.5A3.5 3.5 0 0 1 19 4.5V27.5A3.5 3.5 0 0 1 15.5 31H4.5A3.5 3.5 0 0 1 1 27.5V4.5A3.5 3.5 0 0 1 4.5 1Z" }
            }
            ShapePath {
                strokeColor: Theme.podMiniGlass; strokeWidth: 0.8; fillColor: Theme.podMiniScreen
                PathSvg { path: "M4.5 4.5h11a1 1 0 0 1 1 1v7a1 1 0 0 1-1 1h-11a1 1 0 0 1-1-1v-7a1 1 0 0 1 1-1z" }
            }
            ShapePath {
                strokeColor: Theme.podMiniGlass; strokeWidth: 0.8; fillColor: drawing.wheelColor
                PathSvg { path: "M4.4 22.5a5.6 5.6 0 1 0 11.2 0a5.6 5.6 0 1 0-11.2 0z" }
            }
        }

        Item {
            visible: !drawing.mini
            x: Theme.podInsetX
            y: Theme.podInsetY
            Shape {
                ShapePath {
                    strokeColor: drawing.edgeColor; strokeWidth: 1.5; fillColor: drawing.bodyColor
                    PathSvg { path: "M16.5 1.5h87a15 15 0 0 1 15 15v167a15 15 0 0 1-15 15h-87a15 15 0 0 1-15-15v-167a15 15 0 0 1 15-15z" }
                }
                Fill { fillColor: Theme.podBezel; geometry: "M16 11h88a5 5 0 0 1 5 5v68a5 5 0 0 1-5 5H16a5 5 0 0 1-5-5V16a5 5 0 0 1 5-5z" }
                Fill { fillColor: drawing.plugged || drawing.safeToUnplug ? Theme.podScreen : Theme.podOff; geometry: "M17 15h86a2 2 0 0 1 2 2v66a2 2 0 0 1-2 2H17a2 2 0 0 1-2-2V17a2 2 0 0 1 2-2z" }
                ShapePath {
                    strokeColor: drawing.edgeColor; strokeWidth: 1; fillColor: drawing.wheelColor
                    PathSvg { path: "M20 143a40 40 0 1 0 80 0a40 40 0 1 0-80 0z" }
                }
                ShapePath {
                    strokeColor: drawing.edgeColor; strokeWidth: 1; fillColor: drawing.bodyColor
                    PathSvg { path: "M45 143a15 15 0 1 0 30 0a15 15 0 1 0-30 0z" }
                }
                Fill {
                    fillColor: drawing.wheelMark
                    geometry: "M84 139v8l6-4zM36 139v8l-6-4zM53 166v8l6-4zM62 166h2v8h-2zM66 166h2v8h-2z"
                }
                Fill { fillColor: drawing.edgeColor; geometry: "M46 195h28a1 1 0 0 1 1 1v.4a1 1 0 0 1-1 1H46a1 1 0 0 1-1-1v-.4a1 1 0 0 1 1-1z" }
            }
            Text {
                y: Theme.menuBaseline - baselineOffset
                width: Theme.menuWidth
                horizontalAlignment: Text.AlignHCenter
                text: "MENU"
                color: drawing.wheelMark
                font.family: Theme.fontFamily
                font.pixelSize: Theme.menuFontSize
                font.bold: true
                font.letterSpacing: Theme.menuTracking
            }
            Shape {
                visible: drawing.plugged
                Fill { fillColor: Theme.menuBar; geometry: "M15 15h90v9H15z" }
                Fill { fillColor: Theme.menuTitle; geometry: "M46 18.3h28a1 1 0 0 1 1 1v.6a1 1 0 0 1-1 1H46a1 1 0 0 1-1-1v-.6a1 1 0 0 1 1-1z" }
            }
            Shape {
                visible: drawing.plugged && !drawing.syncing
                Fill { fillColor: Theme.menuGlyph; geometry: "M20 30.7h24q1 0 1 1v.8q0 1-1 1H20q-1 0-1-1v-.8q0-1 1-1zM20 40.7h36q1 0 1 1v.8q0 1-1 1H20q-1 0-1-1v-.8q0-1 1-1zM20 60.7h20q1 0 1 1v.8q0 1-1 1H20q-1 0-1-1v-.8q0-1 1-1zM20 70.7h28q1 0 1 1v.8q0 1-1 1H20q-1 0-1-1v-.8q0-1 1-1z" }
                Fill { fillColor: drawing.accentColor; geometry: "M15 47h90v10H15z" }
                Fill { fillColor: Theme.podMenuHighlightInk; geometry: "M20 50.7h32q1 0 1 1v.8q0 1-1 1H20q-1 0-1-1v-.8q0-1 1-1z" }
                ShapePath {
                    fillColor: Theme.clear; strokeColor: Theme.podMenuHighlightInk; strokeWidth: 1.1
                    PathSvg { path: "M98.5 49.8l2.2 2.2-2.2 2.2" }
                }
            }
            Shape {
                visible: drawing.syncing
                ShapePath {
                    fillColor: Theme.clear; strokeColor: Theme.syncGlyph; strokeWidth: 2.1
                    capStyle: ShapePath.RoundCap; joinStyle: ShapePath.RoundJoin
                    PathSvg { path: "M52.5 44a7.5 7.5 0 0 1 13.1-5M67.5 44a7.5 7.5 0 0 1-13.1 5M66 35.2v4.1h-4.1M54 52.8v-4.1h4.1" }
                }
                Fill { fillColor: Theme.menuBar; geometry: "M29.5 66h61a2.5 2.5 0 0 1 0 5h-61a2.5 2.5 0 0 1 0-5z" }
            }
            Shape {
                visible: drawing.safeToUnplug
                ShapePath {
                    fillColor: Theme.clear; strokeColor: Theme.syncGlyph; strokeWidth: 3
                    capStyle: ShapePath.RoundCap; joinStyle: ShapePath.RoundJoin
                    PathSvg { path: "M47 49l9 9 17-19" }
                }
            }
            Rectangle {
                visible: drawing.syncing && drawing.progress > Theme.zero
                x: Theme.screenProgressX
                y: Theme.screenProgressY
                width: Theme.screenProgressWidth * Math.min(1, Math.max(0, drawing.progress))
                height: Theme.screenProgressHeight
                radius: Theme.screenProgressRadius
                color: drawing.accentColor
            }
        }

        Shape {
            visible: !drawing.mini && drawing.plugged
            Fill { fillColor: Theme.ink; geometry: "M54.5 207a1.5 1.5 0 0 1 1.5 1.5v13a1.5 1.5 0 0 1-3 0v-13a1.5 1.5 0 0 1 1.5-1.5zM85.5 207a1.5 1.5 0 0 1 1.5 1.5v13a1.5 1.5 0 0 1-3 0v-13a1.5 1.5 0 0 1 1.5-1.5zM59 200.5h22a4 4 0 0 1 4 4v22a4 4 0 0 1-4 4H59a4 4 0 0 1-4-4v-22a4 4 0 0 1 4-4zM66 230.5h8V262h-8z" }
            ShapePath {
                fillColor: Theme.clear; strokeColor: Theme.brandOrange; strokeWidth: 2.6
                PathSvg { path: "M70 224v-15M64.5 214.5L70 209l5.5 5.5" }
            }
        }
        Shape {
            visible: !drawing.mini && drawing.syncing
            Fill { fillColor: Theme.brandOrange; geometry: "M68.5 235h3q1 0 1 1v4q0 1-1 1h-3q-1 0-1-1v-4q0-1 1-1z" }
            Fill { fillColor: AccentColors.tint(Theme.brandOrange, 0.6); geometry: "M68.5 245h3q1 0 1 1v4q0 1-1 1h-3q-1 0-1-1v-4q0-1 1-1z" }
            Fill { fillColor: AccentColors.tint(Theme.brandOrange, 0.3); geometry: "M68.5 255h3q1 0 1 1v4q0 1-1 1h-3q-1 0-1-1v-4q0-1 1-1z" }
        }
        Shape {
            visible: !drawing.mini && !drawing.plugged
            ShapePath {
                fillColor: Theme.clear; strokeColor: Theme.off; strokeWidth: 1.3
                strokeStyle: ShapePath.DashLine; dashPattern: [2.7, 2.3]
                PathSvg { path: drawing.safeToUnplug ? "" : "M56 205v20M84 205v20" }
            }
            ShapePath {
                fillColor: Theme.clear; strokeColor: Theme.ink; strokeWidth: 1.6
                PathSvg { path: "M61 228h18a1 1 0 0 1 1 1v6H60v-6a1 1 0 0 1 1-1zM59 235h22a4 4 0 0 1 4 4v16a4 4 0 0 1-4 4H59a4 4 0 0 1-4-4v-16a4 4 0 0 1 4-4zM66 259h8v8h-8z" }
            }
            ShapePath {
                fillColor: Theme.clear; strokeColor: Theme.brandOrange; strokeWidth: 2.4
                PathSvg { path: "M70 254v-12M65 246.5l5-5 5 5" }
            }
        }
    }
}
