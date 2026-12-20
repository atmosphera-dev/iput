// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

ActionButton {
    id: box
    required property list<string> labels
    property int currentIndex: 0
    property string unselectedText: "Choose..."
    signal activated(int index)
    readonly property real menuWidth: Math.ceil(Math.max(metrics.advanceWidth(unselectedText),
        ...labels.map(label => metrics.advanceWidth(label)))) + 2 * Theme.buttonPadding
    implicitWidth: Theme.buttonHeight
    implicitHeight: Theme.buttonHeight
    topPadding: 0
    rightPadding: 0
    glyph: Theme.assets + "i-chev-down.svg"
    text: labels[currentIndex] ?? unselectedText

    FontMetrics { id: metrics; font: box.font }
    background: InputFrame {
        color: !box.enabled ? Theme.disabledSurface : box.hovered ? Theme.hover : Theme.field
        focused: box.visualFocus || popup.opened
    }
    function openChoices() {
        popup.openFor(Math.max(width, menuWidth + Theme.markerIcon + Theme.gap))
    }

    onClicked: openChoices()
    Keys.onDownPressed: openChoices()
    Keys.onUpPressed: openChoices()
    ChoicePopup {
        id: popup
        trigger: box
        options: box.labels.map(label => ({ label: label }))
        currentIndex: box.currentIndex
        onActivated: index => box.activated(index)
    }
}
