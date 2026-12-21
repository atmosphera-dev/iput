// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

Popup {
    id: popup
    required property Item trigger
    required property var options // { label, enabled? }
    property int currentIndex: -1
    property bool detailed: false
    property bool softSelection: false
    property real itemHeight: Theme.buttonHeight
    property real glyphColumn: 0 // 0: the glyph's own width
    property real glyphGap: Theme.gap
    property bool boldCommitted: false
    property real minimumWidth: 0
    property real cornerRadius: Theme.buttonRadius
    property color edgeColor: Theme.ruleStrong
    property bool shadow: false
    property bool anchorRight: false // hang from the trigger's right edge by design
    signal activated(int index)
    property int keyboardIndex: -1
    readonly property Item overlay: Overlay.overlay
    property real triggerX: 0
    property real triggerY: 0
    // The menu owns its width: the widest real row, never narrower than the
    // trigger, clamped to the window. Callers never pass a width.
    readonly property real widestRow: {
        let widest = 0
        for (let i = 0; i < sizer.count; ++i)
            widest = Math.max(widest, sizer.itemAt(i)?.implicitWidth ?? 0)
        return widest
    }
    readonly property bool scrolls: implicitHeight > height
    readonly property real naturalWidth: Math.max(trigger.width, minimumWidth,
        widestRow + leftPadding + rightPadding + (scrolls ? Theme.gap : 0))
    readonly property real overlayWidth: overlay?.width ?? 0
    // Past the window's right edge, the menu hangs from the trigger's right edge.
    readonly property bool alignRight: triggerX + width > overlayWidth - margins
    readonly property real spaceBelow: (overlay?.height ?? 0) - triggerY - trigger.height - Theme.gap
    readonly property real spaceAbove: triggerY - Theme.gap
    readonly property bool below: spaceBelow >= implicitHeight || spaceBelow >= spaceAbove

    // Qt tracks the trigger even if a layout settles after the popup opens.
    parent: trigger
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: Theme.smallGap
    margins: Theme.smallGap
    implicitHeight: options.length * itemHeight + topPadding + bottomPadding
    width: Math.max(0, Math.min(naturalWidth, overlayWidth - 2 * margins))
    height: Math.max(0, Math.min(implicitHeight, below ? spaceBelow : spaceAbove))
    x: alignRight || anchorRight ? trigger.width - width : 0
    y: below ? trigger.height : -height
    background: Rectangle {
        color: Theme.field
        radius: popup.cornerRadius
        border.width: Theme.ruleWidth
        border.color: popup.edgeColor
        Rectangle {
            visible: popup.shadow
            z: -1
            anchors.fill: parent
            anchors.topMargin: Theme.hairGap
            anchors.bottomMargin: -Theme.tinyGap
            radius: popup.cornerRadius
            color: Theme.ink
            opacity: Theme.dark ? 0.32 : 0.08
        }
        // Hidden copies of every row, so rows the list has not created yet
        // still count toward the width.
        Item {
            visible: false
            Repeater {
                id: sizer
                model: popup.visible ? popup.options : []
                delegate: row
            }
        }
    }

    function openFor() {
        if (!overlay || !trigger.visible)
            return
        const origin = trigger.mapToItem(overlay, 0, 0)
        triggerX = origin.x
        triggerY = origin.y
        open()
    }

    function move(direction: int) {
        const n = options.length
        const start = keyboardIndex >= 0 ? keyboardIndex : (direction > 0 ? -1 : n)
        for (let offset = 1; offset <= n; ++offset) {
            const index = (start + direction * offset + 2 * n) % n
            if (options[index].enabled !== false) {
                keyboardIndex = index
                list.positionViewAtIndex(index, ListView.Contain)
                break
            }
        }
    }

    function select(index: int) {
        if (index >= 0 && index < options.length && options[index].enabled !== false) {
            popup.close()
            popup.activated(index)
        }
    }

    onOpened: {
        keyboardIndex = currentIndex
        if (currentIndex >= 0)
            list.positionViewAtIndex(currentIndex, ListView.Contain)
        list.forceActiveFocus(Qt.PopupFocusReason)
    }
    onClosed: if (trigger.visible && trigger.enabled) trigger.forceActiveFocus(Qt.PopupFocusReason)

    contentItem: ListView {
        id: list
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        keyNavigationEnabled: false
        model: popup.options
        ScrollBar.vertical: AppScrollBar { }
        Keys.onDownPressed: popup.move(1)
        Keys.onUpPressed: popup.move(-1)
        Keys.onSpacePressed: popup.select(popup.keyboardIndex)
        Keys.onReturnPressed: popup.select(popup.keyboardIndex)
        Keys.onEnterPressed: popup.select(popup.keyboardIndex)
        delegate: row
    }

    Component {
        id: row
        ChoiceDelegate {
            required property int index
            required property var modelData
            width: list.width - (popup.scrolls ? Theme.gap : 0)
            implicitHeight: popup.itemHeight
            text: modelData.label
            enabled: modelData.enabled !== false
            detailed: popup.detailed
            softSelection: popup.softSelection
            glyph: modelData.icon ? Theme.assets + "i-" + modelData.icon + ".svg" : ""
            glyphSize: modelData.glyphSize ?? Qt.size(Theme.markerIcon, Theme.markerIcon)
            glyphColumn: popup.glyphColumn
            glyphGap: popup.glyphGap
            boldCommitted: popup.boldCommitted
            device: modelData.device ?? null
            reason: modelData.reason ?? ""
            committed: index === popup.currentIndex
            highlighted: index === popup.keyboardIndex
            onClicked: popup.select(index)
        }
    }
}
