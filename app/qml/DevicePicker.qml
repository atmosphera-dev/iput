// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: picker
    required property DeviceHandle selectedDevice
    required property DeviceListModel devices
    signal picked(int index)
    Layout.maximumWidth: Theme.pickerMaxWidth
    Layout.preferredWidth: Math.min(implicitWidth, Theme.pickerMaxWidth)
    spacing: Theme.smallGap

    Text {
        Layout.alignment: Qt.AlignLeft
        text: "Adding to:"
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
    }
    ActionButton {
        id: pickButton
        Layout.fillWidth: true
        large: true
        rightPadding: Theme.zero
        topPadding: Theme.zero
        text: picker.selectedDevice?.name ?? ""
        font.bold: true
        contentItem: RowLayout {
            spacing: Theme.gap
            IpodDrawing {
                mini: true
                Layout.preferredWidth: Theme.pickerMiniWidth
                Layout.preferredHeight: Theme.pickerMiniHeight
                bodyColor: picker.selectedDevice?.bodyColor || Theme.defaultBody
                wheelColor: picker.selectedDevice?.wheelColor || Theme.wheel
            }
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: Theme.zero
                text: pickButton.text
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.ink
                font: pickButton.font
            }
            Item {
                Layout.minimumWidth: height
                Layout.maximumWidth: height
                Layout.preferredWidth: height
                Layout.fillHeight: true
                Impl.IconImage {
                    anchors.centerIn: parent
                    width: Theme.markerIcon
                    height: width
                    color: Theme.muted
                    source: Theme.assets + "i-chev-down.svg"
                }
            }
        }
        onClicked: choicesPopup.openFor(Theme.pickerMaxWidth)
        Keys.onDownPressed: choicesPopup.openFor(Theme.pickerMaxWidth)
    }
    ChoicePopup {
        id: choicesPopup
        trigger: pickButton
        options: picker.devices.choices
        currentIndex: options.length ? picker.devices.choiceIndex(picker.selectedDevice?.objectPath ?? "") : -1
        onActivated: index => picker.picked(index)
    }
}
