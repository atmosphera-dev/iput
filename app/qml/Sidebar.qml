// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: rail
    required property DeviceListModel devices
    required property DeviceHandle selectedDevice
    required property int page
    required property string folderCount
    signal devicePicked(string guid)
    signal libraryPicked()
    signal settingsPicked()
    signal closeRequested()
    color: Theme.rail

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.zero
        Item {
            Layout.topMargin: Theme.brandTop
            Layout.bottomMargin: Theme.bandTop
            Layout.alignment: Qt.AlignHCenter
            implicitWidth: Theme.brandTargetWidth
            implicitHeight: Theme.brandTargetHeight
            AbstractButton {
                id: brand
                anchors.fill: parent
                padding: Theme.zero
                Accessible.name: "Library"
                contentItem: Item {
                    Image {
                        anchors.centerIn: parent
                        width: Theme.wordmarkWidth
                        height: Theme.brandTargetHeight
                        source: Theme.assets + "wordmark.png"
                        fillMode: Image.PreserveAspectFit
                    }
                }
                background: InputFrame { visible: brand.visualFocus; color: Theme.clear; focused: true }
                onClicked: rail.libraryPicked()
                Keys.onReturnPressed: brand.click()
                Keys.onEnterPressed: brand.click()
            }
            HoverHandler { id: brandHover }
            AppToolTip {
                visible: brandHover.hovered || brand.visualFocus
                text: brand.Accessible.name
            }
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
            ScrollBar.vertical: AppScrollBar { }
            delegate: SourceButton {
                id: source
                required property DeviceHandle handle
                width: deviceList.width
                device: handle
                enabled: device?.ready ?? false
                text: device?.sidebarName ?? ""
                detail: device?.railConnectionLabel ?? ""
                selected: rail.page === 0 && rail.selectedDevice === source.device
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
            symbol: "device-desktop"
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
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.railDividerInset
            Layout.rightMargin: Theme.railDividerInset
            implicitHeight: Theme.ruleWidth
            color: Theme.railRule
        }
        SourceButton {
            Layout.fillWidth: true
            text: "Close"
            symbol: "close"
            Accessible.name: "Close iPut"
            onClicked: rail.closeRequested()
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
