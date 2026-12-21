// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

Flow {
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
        onClicked: bar.items.back()
    }
    Crumb {
        objectName: "libraryScope"
        label: bar.items.breadcrumbScopeTitle
        text: "Choose folder"
        options: bar.items.folderChoices
        selectedIndex: bar.items.scopeChoiceIndex
        onPicked: id => bar.items.selectFolder(id)
    }
    Separator {}
    Crumb {
        objectName: "libraryView"
        label: bar.items.viewTitle
        text: "Choose view"
        options: bar.items.viewChoices
        selectedIndex: bar.items.viewChoiceIndex
        onPicked: id => bar.items.selectViewChoice(id)
    }
    Repeater {
        model: bar.items.breadcrumbTrail
        Row {
            id: segment
            required property var modelData
            spacing: Theme.tinyGap
            Separator {}
            Crumb {
                objectName: "libraryPathCrumb"
                label: segment.modelData.title
                text: label
                options: []
                selectedIndex: -1
                choice: false
                current: segment.modelData.current
                onNavigated: bar.items.navigateTo(segment.modelData.index)
            }
        }
    }

    component Separator: SvgImage {
        width: Theme.markerIcon
        height: Theme.buttonHeight
        color: Theme.muted
        source: Theme.assets + "i-chevron-right.svg"
    }

    component Crumb: FocusScope {
        id: crumb
        required property string label
        required property var options
        required property int selectedIndex
        property bool choice: true
        property bool current: false
        property alias text: button.text
        signal picked(string id)
        signal navigated()
        implicitWidth: button.implicitWidth
        implicitHeight: button.implicitHeight
        width: Math.min(Math.ceil(implicitWidth), bar.width - Theme.markerIcon - Theme.tinyGap)
        Keys.forwardTo: [button]
        ActionButton {
            id: button
            anchors.fill: parent
            focus: true
            quiet: true
            edge: Theme.clear
            surface: (popupLoader.item as ChoicePopup)?.visible ? Theme.hover : Theme.clear
            Accessible.description: crumb.label
            font.pixelSize: crumb.current ? Theme.statusSize : Theme.labelSize
            font.bold: crumb.current
            contentItem: RowLayout {
                spacing: Theme.smallGap
                Text {
                    Layout.fillWidth: true
                    text: crumb.label
                    textFormat: Text.PlainText
                    wrapMode: Text.WrapAnywhere
                    font: button.font
                    color: button.displayInk
                    Accessible.ignored: true
                }
                SvgImage {
                    visible: crumb.choice
                    Layout.preferredWidth: Theme.markerIcon
                    Layout.preferredHeight: Theme.markerIcon
                    source: Theme.assets + "i-chev-down.svg"
                    color: Theme.muted
                }
            }
            onClicked: {
                if (crumb.choice)
                    (popupLoader.item as ChoicePopup)?.openFor()
                else if (!crumb.current)
                    crumb.navigated()
            }
            Keys.onDownPressed: { if (crumb.choice) (popupLoader.item as ChoicePopup)?.openFor() }
        }
        Loader {
            id: popupLoader
            active: crumb.choice
            sourceComponent: ChoicePopup {
                objectName: crumb.objectName + "Menu"
                trigger: button
                detailed: true
                softSelection: true
                options: crumb.options
                currentIndex: crumb.selectedIndex
                onActivated: index => crumb.picked(options[index].id)
            }
        }
    }
}
