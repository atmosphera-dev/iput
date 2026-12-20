// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ActionButton {
    id: picker
    objectName: "libraryDevicePicker"
    required property DeviceHandle selectedDevice
    required property DeviceListModel devices
    signal picked(int index)
    Layout.maximumWidth: Theme.pickerMaxWidth
    implicitWidth: implicitContentWidth + 2 * Theme.gap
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
            text: picker.selectedDevice?.sidebarName ?? ""
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: picker.displayInk
            font: picker.font
            Accessible.ignored: true
        }
        Impl.IconImage {
            Layout.preferredWidth: Theme.markerIcon
            Layout.preferredHeight: Theme.markerIcon
            color: Theme.muted
            source: Theme.assets + "i-chev-down.svg"
        }
    }
    onClicked: choicesPopup.openFor(Theme.pickerMaxWidth)
    Keys.onDownPressed: choicesPopup.openFor(Theme.pickerMaxWidth)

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
