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
    property real preferredWidth: Theme.folderTitleWidth
    signal activated(int index)
    property int keyboardIndex: -1
    // mapToItem does not track layout changes in the trigger's ancestors.
    // Resolve its final position when opening, not when the page is constructed.
    property point origin: Qt.point(0, 0)
    readonly property real spaceBelow: (popup.parent?.height ?? 0) - origin.y - trigger.height - Theme.gap
    readonly property real spaceAbove: origin.y - Theme.gap
    readonly property bool below: spaceBelow >= implicitHeight || spaceBelow >= spaceAbove

    parent: Overlay.overlay
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: Theme.smallGap
    margins: Theme.smallGap
    implicitHeight: options.length * Theme.buttonHeight + topPadding + bottomPadding
    width: Math.max(0, Math.min(preferredWidth, (popup.parent?.width ?? 0) - 2 * margins))
    height: Math.max(0, Math.min(implicitHeight, below ? spaceBelow : spaceAbove))
    x: Math.max(margins, Math.min(origin.x, (popup.parent?.width ?? 0) - margins - width))
    y: below ? origin.y + trigger.height : origin.y - height
    background: Rectangle {
        color: Theme.field
        radius: Theme.buttonRadius
        border.width: Theme.ruleWidth
        border.color: Theme.ruleStrong
    }

    function openFor(widthHint: real) {
        if (!popup.parent || !trigger.visible)
            return
        origin = trigger.mapToItem(popup.parent, 0, 0)
        preferredWidth = widthHint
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
        delegate: ChoiceDelegate {
            required property int index
            required property var modelData
            width: list.width - (list.contentHeight > list.height ? Theme.gap : 0)
            text: modelData.label
            enabled: modelData.enabled !== false
            committed: index === popup.currentIndex
            highlighted: index === popup.keyboardIndex
            onClicked: popup.select(index)
        }
    }
}
