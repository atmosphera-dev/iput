// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Shapes
import QtQuick.Templates as T
import QtQuick.Controls.impl as Impl
import IPut.App

// A thin bracket from below each of two buttons to a link toggle between them.
// The parent supplies the state and handles activated().
Item {
    id: link
    required property bool linked
    readonly property bool toggleFocused: toggle.activeFocus
    signal activated()

    function focusToggle(): void { toggle.forceActiveFocus(Qt.TabFocusReason) }

    property color ink: linked ? AccentColors.mark(palette.highlight, Theme.page) : Theme.linkIdle // Animated by its Behavior.
    // Arms start below each button's center and turn toward the icon on its center line.
    readonly property real armX: Theme.largeButton / 2 + Theme.ruleWidth / 2
    readonly property real bendY: height / 2 - Theme.ruleWidth / 2
    readonly property real armEnd: width / 2 - Theme.linkIcon / 2 - Theme.tinyGap

    component Fade: NumberAnimation {
        duration: Theme.linkMotion
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Theme.linkEasing
    }
    component Tint: ColorAnimation {
        duration: Theme.linkMotion
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Theme.linkEasing
    }
    // One arm: down from fromX, then a rounded turn along bendY toward toX.
    component Arm: ShapePath {
        id: arm
        required property real fromX
        required property real toX
        required property real bendY
        readonly property real turn: toX > fromX ? Theme.linkBracketRadius : -Theme.linkBracketRadius
        strokeWidth: Theme.ruleWidth
        fillColor: Theme.clear
        capStyle: ShapePath.RoundCap
        joinStyle: ShapePath.RoundJoin
        startX: fromX
        startY: bendY - Theme.linkBracketHeight
        PathLine { x: arm.fromX; y: arm.bendY - Theme.linkBracketRadius }
        PathArc {
            x: arm.fromX + arm.turn
            y: arm.bendY
            radiusX: Theme.linkBracketRadius
            radiusY: Theme.linkBracketRadius
            direction: arm.turn > 0 ? PathArc.Counterclockwise : PathArc.Clockwise
        }
        PathLine { x: arm.toX; y: arm.bendY }
    }

    implicitWidth: 2 * Theme.largeButton + Theme.gap
    implicitHeight: Theme.linkTarget
    Behavior on ink { Tint {} }

    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        opacity: link.linked ? Theme.linkArmsActiveOpacity : Theme.linkArmsIdleOpacity
        Behavior on opacity { Fade {} }
        Arm { fromX: link.armX; toX: link.armEnd; bendY: link.bendY; strokeColor: link.ink }
        Arm {
            fromX: link.width - link.armX
            toX: link.width - link.armEnd
            bendY: link.bendY
            strokeColor: link.ink
        }
    }

    T.AbstractButton {
        id: toggle
        anchors.centerIn: parent
        width: Theme.linkTarget
        height: Theme.linkTarget
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        text: link.linked ? "Unlink" : "Link Sync and Eject"
        Accessible.role: Accessible.Button
        Accessible.name: text
        Accessible.checkable: true
        Accessible.checked: link.linked
        onClicked: link.activated()

        background: Rectangle {
            radius: Theme.buttonRadius
            color: toggle.hovered ? Theme.linkHover : Theme.clear
            border.width: toggle.visualFocus ? Theme.outlineWidth : Theme.zero
            border.color: AccentColors.mark(toggle.palette.highlight, toggle.hovered ? Theme.linkHover : Theme.canvas)
            Behavior on color { Tint {} }
        }
        contentItem: Item {
            Impl.IconImage {
                anchors.centerIn: parent
                width: Theme.linkIcon
                height: Theme.linkIcon
                sourceSize: Qt.size(Theme.linkIcon, Theme.linkIcon)
                source: Theme.assets + (link.linked ? "i-link.svg" : "i-unlink.svg")
                color: link.ink
                opacity: link.linked || toggle.hovered || toggle.visualFocus ? 1 : Theme.linkIdleOpacity
                Behavior on opacity { Fade {} }
            }
        }

        AppToolTip {
            visible: toggle.visible && (toggle.hovered || toggle.visualFocus)
            text: toggle.text
        }

        Keys.onReturnPressed: toggle.click()
        Keys.onEnterPressed: toggle.click()
    }
}
