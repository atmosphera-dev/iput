// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

// Tooltip for the item it is declared in. `visible` says when the tip is
// wanted (hover or focus); the tip opens once that has held for `delay` with
// the pointer still, and stays open until `visible` turns false. Popup's own
// `visible` is final, so this zero-size item owns the popup.
Item {
    id: root
    property string text
    property int delay: Theme.toolTipDelay
    property bool rightOfTarget: false

    function restartStillness() {
        intent.settled = false
        if (root.visible)
            stillness.restart()
        else
            stillness.stop()
    }

    onVisibleChanged: restartStillness()
    Component.onCompleted: restartStillness()

    QtObject {
        id: intent
        property bool settled: false
        property real pointerX: NaN
        property real pointerY: NaN
    }

    HoverHandler {
        id: pointer
        parent: root.parent
        onPointChanged: {
            const position = pointer.point.scenePosition
            if (position.x === intent.pointerX && position.y === intent.pointerY)
                return
            intent.pointerX = position.x
            intent.pointerY = position.y
            if (!tip.visible)
                root.restartStillness()
        }
    }

    Timer {
        id: stillness
        objectName: "toolTipStillness"
        interval: root.delay
        onTriggered: intent.settled = true
    }

    ToolTip {
        id: tip
        objectName: "appToolTip"
        parent: root.parent
        Binding { target: tip; property: "x"; when: root.rightOfTarget; value: tip.parent.width + Theme.gap }
        Binding { target: tip; property: "y"; when: root.rightOfTarget; value: (tip.parent.height - tip.height) / 2 }
        visible: root.visible && intent.settled
        delay: 0
        text: root.text
        padding: Theme.gap
        width: Math.min(Math.ceil(implicitWidth), Theme.pickerMaxWidth)
        background: Rectangle {
            color: Theme.field
            radius: Theme.buttonRadius
            border.width: Theme.ruleWidth
            border.color: Theme.ruleStrong
        }
        contentItem: Text {
            text: tip.text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.ink
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
    }
}
