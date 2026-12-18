// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.Basic as Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

T.Button {
    id: control
    property Device device: null
    property string detail
    property string symbol
    property bool selected: false
    property bool keyboardCurrent: false
    readonly property color mark: device && device.accentColor ? Theme.sidebarAccent(device.accentColor) : Theme.orange
    readonly property bool connected: (device?.connectionState ?? "disconnected") !== "disconnected"
    readonly property string sourceDescription: detail ? text + " - " + detail : text
    implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
    topPadding: Theme.sourceTop
    bottomPadding: Theme.sourceBottom
    leftPadding: Theme.mediumGap
    rightPadding: leftPadding
    hoverEnabled: true
    display: T.AbstractButton.IconOnly
    Accessible.name: sourceDescription

    background: Rectangle {
        color: control.selected && control.device ? Theme.deviceSelected
            : control.selected || control.hovered ? Theme.appSelected : Theme.clear
        border.width: control.visualFocus || control.keyboardCurrent ? Theme.outlineWidth : Theme.zero
        border.color: Theme.orange
        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Theme.accentBar
            color: control.mark
            visible: control.selected
        }
    }
    contentItem: ColumnLayout {
        spacing: Theme.tinyGap
        IpodDrawing {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: Theme.railIcon
            Layout.preferredHeight: Theme.railMiniHeight
            mini: true
            visible: control.device !== null
            bodyColor: control.device && control.device.bodyColor ? control.device.bodyColor : Theme.sky
            wheelColor: control.device && control.device.wheelColor ? control.device.wheelColor : Theme.wheel
        }
        Rectangle {
            visible: control.device !== null
            Layout.alignment: Qt.AlignHCenter
            implicitWidth: Theme.railStatusDot
            implicitHeight: Theme.railStatusDot
            radius: width / 2
            color: control.connected ? control.mark : Theme.clear
            border.width: control.connected ? Theme.zero : Theme.ruleWidth
            border.color: Theme.railMuted
        }
        Impl.IconImage {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: Theme.railIcon
            Layout.preferredHeight: Theme.railIcon
            visible: control.device === null
            source: control.symbol ? Theme.assets + "i-" + control.symbol + ".svg" : ""
            color: Theme.railInk
        }
    }
    Basic.ToolTip {
        visible: control.sourceDescription !== "" && (control.hovered || control.visualFocus || control.keyboardCurrent)
        text: control.sourceDescription
        delay: 350
        palette.toolTipBase: Theme.field
        palette.toolTipText: Theme.ink
        padding: Theme.gap
    }
    Keys.onReturnPressed: control.click()
    Keys.onEnterPressed: control.click()
}
