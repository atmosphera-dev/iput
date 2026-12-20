// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: bar
    objectName: "libraryBreadcrumb"
    required property BrowserModel items
    spacing: Theme.tinyGap

    ActionButton {
        objectName: "libraryBack"
        visible: bar.items.canBack
        quiet: true
        edge: Theme.clear
        text: "Back"
        glyph: Theme.assets + "i-arrow-left.svg"
        onClicked: {
            bar.items.back()
            viewTrigger.forceActiveFocus(Qt.TabFocusReason)
        }
    }
    Crumb {
        objectName: "libraryScope"
        label: bar.items.folderScopeTitle
        text: "Choose folder"
        options: bar.items.folderChoices
        selectedIndex: bar.items.scopeChoiceIndex
        menuWidth: Theme.pickerMaxWidth
        onPicked: id => bar.items.selectFolder(id)
    }
    Separator {}
    Crumb {
        id: viewTrigger
        objectName: "libraryView"
        label: bar.items.viewTitle
        text: "Choose view"
        options: bar.items.viewChoices
        selectedIndex: bar.items.viewChoiceIndex
        menuWidth: Theme.libraryViewMenuWidth
        onPicked: id => bar.items.selectViewChoice(id)
    }
    Separator { visible: bar.items.inGroup }
    Text {
        visible: bar.items.inGroup
        Layout.fillWidth: true
        Layout.leftMargin: Theme.tinyGap
        text: bar.items.groupTitle
        textFormat: Text.PlainText
        elide: Text.ElideRight
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
        font.bold: true
        color: Theme.ink
    }
    Item { visible: !bar.items.inGroup; Layout.fillWidth: true }

    component Separator: Impl.IconImage {
        Layout.preferredWidth: Theme.markerIcon
        Layout.preferredHeight: Theme.markerIcon
        color: Theme.muted
        source: Theme.assets + "i-chevron-right.svg"
    }

    component Crumb: ActionButton {
        id: crumb
        required property string label
        required property var options
        required property int selectedIndex
        required property real menuWidth
        signal picked(string id)
        quiet: true
        edge: Theme.clear
        Layout.maximumWidth: Theme.pickerMaxWidth
        implicitWidth: implicitContentWidth + 2 * leftPadding
        leftPadding: Theme.smallGap
        rightPadding: leftPadding
        surface: menu.visible ? Theme.hover : Theme.clear
        Accessible.description: label
        contentItem: RowLayout {
            spacing: Theme.smallGap
            Text {
                Layout.fillWidth: true
                text: crumb.label
                textFormat: Text.PlainText
                elide: Text.ElideRight
                font: crumb.font
                color: crumb.displayInk
                Accessible.ignored: true
            }
            Impl.IconImage {
                Layout.preferredWidth: Theme.markerIcon
                Layout.preferredHeight: Theme.markerIcon
                source: Theme.assets + "i-chev-down.svg"
                color: Theme.muted
            }
        }
        onClicked: menu.openFor(menuWidth)
        Keys.onDownPressed: menu.openFor(menuWidth)
        ChoicePopup {
            id: menu
            objectName: crumb.objectName + "Menu"
            trigger: crumb
            detailed: true
            softSelection: true
            options: crumb.options
            currentIndex: crumb.selectedIndex
            onActivated: index => crumb.picked(options[index].id)
        }
    }
}
