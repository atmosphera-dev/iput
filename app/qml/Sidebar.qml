// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: rail
    required property var devices
    required property Device selectedDevice
    required property int page
    required property string folderCount
    required property url appIconSource
    signal devicePicked(string guid)
    signal homePicked()
    signal libraryPicked()
    signal settingsPicked()
    color: Theme.rail

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.zero
        AbstractButton {
            id: brand
            Layout.topMargin: Theme.brandTop
            Layout.bottomMargin: Theme.bandTop
            Layout.alignment: Qt.AlignHCenter
            enabled: rail.devices.length === 0
            text: "iPut"
            Accessible.name: "iPut home"
            contentItem: RowLayout {
                spacing: Theme.mediumGap
                Image {
                    Layout.preferredWidth: Theme.brandIcon
                    Layout.preferredHeight: Theme.brandIcon
                    source: rail.appIconSource
                    fillMode: Image.PreserveAspectFit
                }
                Text {
                    text: brand.text
                    color: Theme.railInk
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.brandSize
                    font.bold: true
                }
            }
            background: InputFrame { visible: brand.visualFocus; color: Theme.clear; focused: true }
            onClicked: rail.homePicked()
            Keys.onReturnPressed: brand.click()
            Keys.onEnterPressed: brand.click()
        }
        ListView {
            id: deviceList
            Layout.fillWidth: true
            Layout.preferredHeight: contentHeight
            Layout.fillHeight: false
            Layout.maximumHeight: rail.height * Theme.railDeviceShare
            clip: true
            model: rail.devices
            keyNavigationEnabled: true
            delegate: SourceButton {
                id: source
                required property string modelData
                width: deviceList.width
                device: IputBus.deviceAt(modelData)
                enabled: device?.ready ?? false
                text: device?.needsSetup ? device.suggestedName : device?.name ?? ""
                detail: device?.runningJob?.kind === "backup" && device.backgroundProgress >= 0
                    ? "Backing up (" + Math.floor(100 * device.backgroundProgress) + "%)"
                    : device?.shortStatus ?? ""
                selected: rail.page === 0 && rail.selectedDevice?.objectPath === source.modelData
                keyboardCurrent: ListView.isCurrentItem && deviceList.activeFocus
                onClicked: rail.devicePicked(device.guid)
            }
            Keys.onReturnPressed: (currentItem as SourceButton)?.click()
            Keys.onEnterPressed: (currentItem as SourceButton)?.click()
            activeFocusOnTab: count > 0
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.railDividerInset
            Layout.rightMargin: Theme.railDividerInset
            Layout.topMargin: Theme.mediumGap
            Layout.bottomMargin: Theme.mediumGap
            implicitHeight: Theme.ruleWidth
            color: Theme.railRule
        }
        SourceButton {
            Layout.fillWidth: true
            text: "Library"
            detail: rail.folderCount
            symbol: "library"
            selected: rail.page === 1
            onClicked: rail.libraryPicked()
        }
        Item { Layout.fillHeight: true }
        SourceButton {
            Layout.fillWidth: true
            text: "Settings"
            symbol: "gear"
            selected: rail.page === 2
            onClicked: rail.settingsPicked()
        }
    }
    Rectangle {
        visible: Theme.dark
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: Theme.ruleWidth
        color: Theme.railEdge
    }
}
