// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: picker
    required property Device selectedDevice
    required property var devices
    signal picked(string path)
    property bool expanded: false
    Layout.maximumWidth: Theme.pickerMaxWidth
    Layout.preferredWidth: Math.min(implicitWidth, Theme.pickerMaxWidth)
    spacing: Theme.smallGap

    function close() {
        expanded = false
        trigger.forceActiveFocus(Qt.TabFocusReason)
    }

    Text {
        Layout.alignment: Qt.AlignLeft
        text: "Adding to:"
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
    }
    ActionButton {
        id: trigger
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
                bodyColor: picker.selectedDevice?.bodyColor || Theme.sky
                wheelColor: picker.selectedDevice?.wheelColor || Theme.wheel
            }
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: Theme.zero
                text: trigger.text
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.ink
                font: trigger.font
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
        onClicked: picker.expanded = !picker.expanded
        Keys.onEscapePressed: picker.close()
    }
    ColumnLayout {
        Layout.fillWidth: true
        visible: picker.expanded
        spacing: Theme.smallGap
        Repeater {
            model: picker.devices
            ActionButton {
                id: choice
                required property string modelData
                Layout.fillWidth: true
                readonly property Device option: IputBus.deviceAt(modelData)
                text: option?.name ?? ""
                enabled: option?.ready ?? false
                checked: choice.modelData === picker.selectedDevice?.objectPath
                onClicked: {
                    picker.picked(choice.modelData)
                    picker.close()
                }
                Keys.onEscapePressed: picker.close()
            }
        }
    }
}
