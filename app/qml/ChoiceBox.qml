// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
import IPut.App

ActionButton {
    id: box
    required property list<string> labels
    property int currentIndex: 0
    property string unselectedText: "Choose..."
    signal activated(int index)
    implicitWidth: Math.ceil(Math.max(metrics.advanceWidth(unselectedText),
        ...labels.map(label => metrics.advanceWidth(label)))) + leftPadding + rightPadding
    implicitHeight: Theme.buttonHeight
    topPadding: 0
    rightPadding: height
    text: labels[currentIndex] ?? unselectedText

    FontMetrics { id: metrics; font: box.font }
    background: InputFrame {
        color: !box.enabled ? Theme.disabledSurface : box.hovered ? Theme.hover : Theme.field
        focused: box.visualFocus || popup.opened
    }
    contentItem: Text {
        text: box.text
        textFormat: Text.PlainText
        color: box.displayInk
        font: box.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    Item {
        width: box.height
        height: width
        anchors.right: box.right
        anchors.verticalCenter: box.verticalCenter
        Impl.IconImage {
            anchors.centerIn: parent
            width: Theme.markerIcon
            height: width
            color: box.displayInk
            source: Theme.assets + "i-chev-down.svg"
        }
    }
    function openChoices() {
        popup.openFor(Math.max(width, implicitWidth + Theme.markerIcon + Theme.gap))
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
