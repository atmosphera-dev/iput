// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ActionButton {
    id: picker
    objectName: "libraryDevicePicker"
    required property DeviceHandle selectedDevice
    required property DeviceListModel devices
    signal picked(int index)
    // The device name is the picker's value: it takes its natural width and gives way only
    // when the header runs out of room. Whole pixels, so a fractional width cannot elide it.
    Layout.fillWidth: true
    Layout.maximumWidth: Math.ceil(implicitWidth)
    text: selectedDevice?.addingToLabel ?? ""
    quiet: true
    edge: Theme.clear
    contentItem: RowLayout {
        spacing: Theme.gap
        DeviceMiniature {
            Layout.preferredWidth: Theme.pickerMiniWidth
            Layout.preferredHeight: Theme.pickerMiniHeight
            bodyColor: picker.selectedDevice?.bodyColor || Theme.defaultBody
            wheelColor: picker.selectedDevice?.wheelColor || Theme.wheel
        }
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: Math.ceil(implicitWidth)
            text: picker.selectedDevice?.sidebarName ?? ""
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: picker.displayInk
            font: picker.font
            Accessible.ignored: true
        }
        SvgImage {
            Layout.preferredWidth: Theme.markerIcon
            Layout.preferredHeight: Theme.markerIcon
            color: Theme.muted
            source: Theme.assets + "i-chev-down.svg"
        }
    }
    onClicked: choicesPopup.openFor()
    Keys.onDownPressed: choicesPopup.openFor()

    ChoicePopup {
        id: choicesPopup
        objectName: "libraryDeviceMenu"
        trigger: picker
        options: picker.devices.choices
        currentIndex: picker.devices.choiceIndex(picker.selectedDevice?.objectPath ?? "")
        detailed: true
        onActivated: index => picker.picked(index)
    }
}
