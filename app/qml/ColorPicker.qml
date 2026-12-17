// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App
import IPut.App as App

RowLayout {
    id: picker
    required property string part
    required property string title
    required property App.Device device
    required property string defaultName
    required property color defaultColor
    required property color value
    signal picked(string hex)
    enabled: device?.settingsReady ?? false
    spacing: Theme.mediumGap

    component Swatch: AbstractButton {
        id: option
        required property color sample
        property string material
        readonly property bool selected: sample === picker.value
        implicitWidth: Theme.swatchOption
        Layout.minimumWidth: Theme.swatchOption
        Layout.maximumWidth: Theme.swatchOption
        implicitHeight: contentItem.implicitHeight + Theme.smallGap
        contentItem: ColumnLayout {
            spacing: Theme.hairGap
            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: Theme.smallGap
                Layout.bottomMargin: Theme.tinyGap
                Layout.preferredWidth: Theme.swatch
                Layout.preferredHeight: Theme.swatch
                radius: Theme.swatch
                color: option.sample
                border.color: Theme.swatchEdge(option.sample)
                border.width: Theme.ruleWidth
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -Theme.tinyGap
                    radius: Theme.swatch
                    color: Theme.clear
                    visible: option.selected || option.visualFocus
                    border.width: Theme.outlineWidth
                    border.color: option.visualFocus ? Theme.orange : Theme.ink
                }
            }
            Text {
                Layout.fillWidth: true
                text: option.text
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                color: Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.swatchTextSize
                font.bold: option.selected
            }
            Text {
                Layout.fillWidth: true
                text: option.material
                horizontalAlignment: Text.AlignHCenter
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.tinySize
            }
        }
        Keys.onReturnPressed: option.click()
        Keys.onEnterPressed: option.click()
    }

    Swatch {
        Layout.alignment: Qt.AlignBottom
        text: picker.defaultName
        material: "Default"
        sample: picker.defaultColor
        onClicked: picker.picked(sample.toString())
    }
    Rectangle {
        Layout.fillHeight: true
        implicitWidth: Theme.ruleWidth
        color: Theme.rule
    }
    ColumnLayout {
        spacing: Theme.hairGap
        Text {
            Layout.leftMargin: Theme.smallGap
            text: "eoe.works"
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.tinySize
        }
        RowLayout {
            spacing: Theme.zero
            Repeater {
                model: picker.part === "body" ? App.Palette.bodyFeatured : App.Palette.wheelFeatured
                delegate: Swatch {
                    required property var modelData
                    sample: modelData.hex
                    text: modelData.label
                    material: modelData.material
                    onClicked: picker.picked(modelData.hex)
                }
            }
            App.ActionButton {
                Layout.leftMargin: Theme.rowPadding
                text: "More colors..."
                onClicked: more.openForDevice()
            }
        }
    }
    App.OverlayDialog {
        id: more
        title: picker.title
        standardButtons: Dialog.Cancel
        modal: true
        property var selection: null
        readonly property bool currentSelection: !!selection && picker.enabled
            && selection.owner === picker.device?.owner && selection.path === picker.device?.objectPath
            && selection.device === picker.device && selection.part === picker.part

        function openForDevice() {
            const target = picker.device
            if (target?.settingsReady) {
                selection = { owner: target.owner, path: target.objectPath, device: target, part: picker.part }
                open()
            }
        }

        onCurrentSelectionChanged: {
            if (!currentSelection && visible)
                close()
        }
        onClosed: selection = null
        contentItem: ListView {
            id: options
            implicitWidth: Theme.nameWidth
            implicitHeight: Theme.previewHeight
            model: App.Palette.colors[picker.part]
            clip: true
            keyNavigationEnabled: true
            activeFocusOnTab: true
            focus: true
            ScrollBar.vertical: ScrollBar {}
            delegate: App.ActionButton {
                id: choice
                required property var modelData
                width: options.width
                text: modelData.name
                checkable: false
                checked: Qt.color(modelData.hex) === picker.value
                enabled: more.currentSelection
                keyboardCurrent: ListView.isCurrentItem && options.activeFocus
                contentItem: RowLayout {
                    spacing: Theme.gap
                    Rectangle {
                        Layout.preferredWidth: Theme.dot
                        Layout.preferredHeight: Theme.dot
                        color: choice.modelData.hex
                        radius: Theme.dot
                        border.width: Theme.ruleWidth
                        border.color: Theme.swatchEdge(color)
                    }
                    Text { Layout.fillWidth: true; text: choice.modelData.name; color: Theme.ink; font.family: Theme.fontFamily; font.pixelSize: Theme.bodySize }
                }
                onClicked: {
                    if (more.currentSelection)
                        picker.picked(modelData.hex)
                    more.close()
                }
            }
            Keys.onReturnPressed: (currentItem as App.ActionButton)?.click()
            Keys.onEnterPressed: (currentItem as App.ActionButton)?.click()
        }
    }
}
