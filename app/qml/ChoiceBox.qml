// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

// A select: one field showing the current value, then the chevron. The value
// is content; the select's purpose is its tooltip and accessible name.
ActionButton {
    id: box
    required property list<string> labels
    required property string purpose
    property int currentIndex: 0
    property string unselectedText: "Choose..."
    readonly property bool chosen: currentIndex >= 0 && currentIndex < labels.length
    signal activated(int index)
    implicitWidth: implicitContentWidth + leftPadding + rightPadding
    implicitHeight: Theme.buttonHeight
    leftPadding: Theme.buttonPadding
    rightPadding: Theme.smallGap
    topPadding: 0
    bottomPadding: 0
    text: chosen ? labels[currentIndex] : unselectedText
    tooltip: purpose
    Accessible.role: Accessible.ComboBox
    Accessible.name: purpose
    Accessible.description: text

    background: InputFrame {
        color: !box.enabled ? Theme.disabledSurface : box.hovered ? Theme.hover : Theme.field
        focused: box.visualFocus || popup.opened
    }
    contentItem: RowLayout {
        spacing: Theme.gap
        Text {
            objectName: "selectValue"
            Layout.fillWidth: true
            text: box.text
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: !box.enabled ? Theme.disabledInk : box.chosen ? Theme.ink : Theme.muted
            font: box.font
            Accessible.ignored: true
        }
        Impl.IconImage {
            Layout.preferredWidth: Theme.markerIcon
            Layout.preferredHeight: Theme.markerIcon
            source: Theme.assets + "i-chev-down.svg"
            color: box.displayInk
        }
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
