// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl as Impl
import IPut.App

T.Button {
    id: control
    property DeviceHandle device: null
    property string detail
    property string symbol
    property bool selected: false
    property bool keyboardCurrent: false
    readonly property color mark: device ? AccentColors.sidebarAccent(device.accentColor, Theme.deviceSelected)
        : AccentColors.mark(palette.highlight, Theme.appSelected)
    readonly property string sourceDescription: detail ? text + " - " + detail : text
    implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
    topPadding: device ? Theme.zero : Theme.sourceTop
    bottomPadding: device ? Theme.zero : Theme.sourceBottom
    leftPadding: device ? Theme.zero : Theme.mediumGap
    rightPadding: leftPadding
    hoverEnabled: true
    display: T.AbstractButton.IconOnly
    Accessible.name: sourceDescription

    background: Rectangle {
        color: control.selected && control.device ? Theme.deviceSelected
            : control.selected || control.hovered ? Theme.appSelected : Theme.clear
        border.width: control.visualFocus || control.keyboardCurrent ? Theme.outlineWidth : Theme.zero
        border.color: AccentColors.mark(control.palette.highlight, Theme.rail)
        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Theme.accentBar
            color: control.mark
            visible: control.selected
        }
    }
    contentItem: Item {
        implicitWidth: control.device ? Theme.railArtwork : Theme.railIcon
        implicitHeight: control.device ? Theme.railDeviceHeight : Theme.railIcon
        DeviceMiniature {
            id: miniature
            anchors.centerIn: parent
            width: Theme.railArtwork
            height: width
            preserveAssetMargins: true
            visible: control.device !== null
            bodyColor: control.device && control.device.bodyColor ? control.device.bodyColor : Theme.defaultBody
            wheelColor: control.device && control.device.wheelColor ? control.device.wheelColor : Theme.wheel
        }
        Impl.IconImage {
            anchors.horizontalCenter: miniature.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.tinyGap
            width: Theme.markerIcon
            height: width
            visible: control.device !== null
            source: Theme.assets + "i-device-tablet.svg"
            color: control.device?.connected ? control.mark : Theme.railInk
            opacity: control.device?.connected ? 1 : Theme.offlineOpacity
            Accessible.ignored: true
        }
        Impl.IconImage {
            anchors.centerIn: parent
            width: Theme.railIcon
            height: width
            visible: control.device === null
            source: control.symbol ? Theme.assets + "i-" + control.symbol + ".svg" : ""
            color: Theme.railInk
        }
    }
    AppToolTip {
        visible: control.visible && text !== "" && (control.hovered || control.visualFocus || control.keyboardCurrent)
        text: control.sourceDescription
    }
    Keys.onReturnPressed: control.click()
    Keys.onEnterPressed: control.click()
}
