// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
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
    readonly property color mark: device && device.accentColor ? device.accentColor : Theme.orange
    implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
    topPadding: Theme.sourceTop
    bottomPadding: Theme.sourceBottom
    leftPadding: Theme.mediumGap
    rightPadding: leftPadding
    hoverEnabled: true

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
            Layout.bottomMargin: Theme.smallGap
            mini: true
            visible: control.device !== null
            bodyColor: control.device && control.device.bodyColor ? control.device.bodyColor : Theme.sky
            wheelColor: control.device && control.device.wheelColor ? control.device.wheelColor : Theme.wheel
        }
        Impl.IconImage {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: Theme.railIcon
            Layout.preferredHeight: Theme.railIcon
            Layout.bottomMargin: Theme.smallGap
            visible: control.device === null
            source: control.symbol ? Theme.assets + "i-" + control.symbol + ".svg" : ""
            color: Theme.railInk
        }
        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: control.text
            color: Theme.railInk
            font.family: Theme.fontFamily
            font.pixelSize: Theme.bodySize
            font.bold: true
            elide: Text.ElideRight
        }
        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: control.detail
            visible: text !== ""
            color: control.device && control.selected ? control.mark : Theme.railMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smallSize
            elide: Text.ElideRight
        }
    }
    Keys.onReturnPressed: control.click()
    Keys.onEnterPressed: control.click()
}
