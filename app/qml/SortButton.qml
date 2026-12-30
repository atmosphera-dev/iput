// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

ActionButton {
    id: button
    objectName: "sortButton"
    required property BrowserModel items
    visible: items.canSort
    text: "Sort by"
    display: AbstractButton.IconOnly
    glyph: Theme.assets + "i-arrows-sort.svg"
    quiet: true
    edge: Theme.clear
    onClicked: menu.openFor()
    Keys.onDownPressed: menu.openFor()
    ChoicePopup {
        id: menu
        objectName: "sortMenu"
        trigger: button
        detailed: true
        softSelection: true
        options: button.items.sortChoices
        currentIndex: button.items.sortChoiceIndex
        onActivated: index => button.items.pickSortChoice(index)
    }
}
