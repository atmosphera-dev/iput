// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

RadioButton {
    id: radio
    property bool displayOnly: false
    checkable: false
    autoExclusive: false
    implicitHeight: Theme.radioHeight
    padding: Theme.zero
    spacing: Theme.mediumGap
    font.family: Theme.fontFamily
    font.pixelSize: Theme.bodySize
    indicator: Rectangle {
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        implicitWidth: Theme.tabIcon
        implicitHeight: Theme.tabIcon
        radius: Theme.tabIcon
        color: Theme.clear
        border.width: Theme.ruleWidth
        border.color: radio.visualFocus ? AccentColors.mark(radio.palette.highlight, Theme.page)
            : radio.checked ? Theme.ink : Theme.ruleStrong
        Rectangle {
            anchors.centerIn: parent
            width: Theme.summaryBottom
            height: width
            radius: width
            color: Theme.ink
            visible: radio.checked
        }
    }
    contentItem: Text {
        leftPadding: radio.indicator.width + radio.spacing
        verticalAlignment: Text.AlignVCenter
        color: radio.enabled || radio.displayOnly ? Theme.ink : Theme.muted
        text: radio.text
        font: radio.font
    }
    Keys.onReturnPressed: radio.click()
    Keys.onEnterPressed: radio.click()
}
