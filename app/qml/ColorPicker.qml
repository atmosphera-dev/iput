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
    required property App.DeviceHandle device
    required property string defaultName
    required property color defaultColor
    required property color value
    enabled: device?.settingsReady ?? false
    spacing: Theme.mediumGap

    App.ColorSelection {
        id: selection
        device: picker.device
        part: picker.part
        enabled: picker.enabled
        current: picker.value
        defaultColor: picker.defaultColor
        defaultName: picker.defaultName
    }

    component Swatch: AbstractButton {
        id: option
        required property color sample
        required property string material
        required property bool selected
        Accessible.name: text + (material === "" ? "" : ", " + material)
        App.AppToolTip { text: option.Accessible.name; visible: option.hovered || option.visualFocus }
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
                border.color: AccentColors.swatchEdge(option.sample, Theme.swatchOutlineTint)
                border.width: Theme.ruleWidth
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -Theme.tinyGap
                    radius: Theme.swatch
                    color: Theme.clear
                    visible: option.selected || option.visualFocus
                    border.width: Theme.outlineWidth
                    border.color: option.visualFocus ? AccentColors.mark(option.palette.highlight, Theme.page) : Theme.ink
                }
            }
        }
        Keys.onReturnPressed: option.click()
        Keys.onEnterPressed: option.click()
    }

    Swatch {
        Layout.alignment: Qt.AlignBottom
        text: selection.defaultEntry.label
        material: selection.defaultEntry.material
        sample: selection.defaultEntry.hex
        selected: selection.defaultEntry.selected
        onClicked: selection.pick(selection.defaultEntry.hex)
    }
    Rectangle {
        Layout.fillHeight: true
        implicitWidth: Theme.ruleWidth
        color: Theme.rule
    }
    RowLayout {
        spacing: Theme.zero
        Repeater {
            model: selection.choices
            delegate: Swatch {
                required property string hex
                required property string label
                sample: hex
                text: label
                onClicked: selection.pick(hex)
            }
        }
        App.ActionButton {
            id: paletteButton
            objectName: "settingsPaletteButton"
            readonly property bool selected: selection.paletteEntry.selected
            Layout.leftMargin: Theme.rowPadding
            text: selection.paletteEntry.label
            glyph: Theme.assets + "i-palette.svg"
            surface: selected ? selection.paletteEntry.hex : Theme.field
            foreground: selected ? AccentColors.ink(selection.paletteEntry.hex) : Theme.ink
            Rectangle {
                anchors.fill: parent
                anchors.margins: -Theme.tinyGap
                radius: Theme.buttonRadius + Theme.tinyGap
                color: Theme.clear
                visible: paletteButton.selected
                border.width: Theme.outlineWidth
                border.color: Theme.ink
            }
            onClicked: {
                if (selection.begin())
                    more.open()
            }
        }
    }
    App.OverlayDialog {
        id: more
        title: picker.title
        footer: App.DialogActions { onRejected: more.reject() }
        modal: true
        Connections {
            target: selection
            function onChanged() {
                if (!selection.active && more.visible)
                    more.close()
            }
        }
        onClosed: selection.discard()
        contentItem: ListView {
            id: options
            implicitWidth: Theme.nameWidth
            implicitHeight: Theme.previewHeight
            model: App.Palette.colors[picker.part]
            clip: true
            keyNavigationEnabled: true
            activeFocusOnTab: true
            focus: true
            ScrollBar.vertical: App.AppScrollBar {}
            delegate: App.ActionButton {
                id: choice
                required property var modelData
                anchors.left: parent?.left
                anchors.right: parent?.right
                text: modelData.name
                checkable: false
                checked: selection.isCurrent(modelData.hex, picker.value)
                enabled: selection.active
                keyboardCurrent: ListView.isCurrentItem && options.activeFocus
                contentItem: RowLayout {
                    spacing: Theme.gap
                    Rectangle {
                        Layout.preferredWidth: Theme.dot
                        Layout.preferredHeight: Theme.dot
                        color: choice.modelData.hex
                        radius: Theme.dot
                        border.width: Theme.ruleWidth
                        border.color: AccentColors.swatchEdge(color, Theme.swatchOutlineTint)
                    }
                    Text { Layout.fillWidth: true; text: choice.modelData.name; color: Theme.ink; font.family: Theme.fontFamily; font.pixelSize: Theme.bodySize }
                }
                onClicked: selection.apply(modelData.hex)
            }
            Keys.onReturnPressed: (currentItem as App.ActionButton)?.click()
            Keys.onEnterPressed: (currentItem as App.ActionButton)?.click()
        }
    }
}
