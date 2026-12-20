// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

ActionButton {
    id: box
    required property list<string> labels
    property int currentIndex: 0
    property string unselectedText: "Choose..."
    signal activated(int index)
    implicitWidth: Theme.buttonHeight
    implicitHeight: Theme.buttonHeight
    topPadding: 0
    rightPadding: 0
    glyph: Theme.assets + "i-chev-down.svg"
    text: labels[currentIndex] ?? unselectedText

    background: InputFrame {
        color: !box.enabled ? Theme.disabledSurface : box.hovered ? Theme.hover : Theme.field
        focused: box.visualFocus || popup.opened
    }
    onClicked: popup.openFor()
    Keys.onDownPressed: popup.openFor()
    Keys.onUpPressed: popup.openFor()
    ChoicePopup {
        id: popup
        objectName: box.objectName + "Menu"
        trigger: box
        options: box.labels.map(label => ({ label: label }))
        currentIndex: box.currentIndex
        onActivated: index => box.activated(index)
    }
}
