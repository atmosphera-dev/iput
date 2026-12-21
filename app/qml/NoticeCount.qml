// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: control
    objectName: "noticeCount"
    required property int count
    property bool expanded: false
    property string severityIcon: ""
    property int severity: 0
    readonly property string label: expanded ? "Collapse notices"
        : count === 1 ? "Show 1 notice" : "Show all " + count + " notices"
    signal clicked()
    function focusControl() { action.forceActiveFocus(Qt.OtherFocusReason) }
    implicitWidth: content.implicitWidth + Theme.smallGap
    implicitHeight: Theme.noticeTarget
    radius: Theme.buttonRadius
    color: Theme.noticeCountSurface
    MouseArea {
        anchors.fill: parent
        onClicked: control.clicked()
    }
    RowLayout {
        id: content
        anchors.fill: parent
        anchors.leftMargin: Theme.smallGap
        spacing: Theme.zero
        Text {
            text: String(control.count)
            color: Theme.railInk
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smallSize
            HoverHandler { id: countHover }
            AppToolTip { text: control.label; visible: countHover.hovered }
        }
        ActionButton {
            id: action
            text: control.label
            glyph: control.severityIcon !== "" ? Theme.assets + "i-" + control.severityIcon + ".svg"
                : Theme.assets + (control.expanded ? "i-chevron-down.svg" : "i-chevron-up.svg")
            implicitHeight: Theme.noticeTarget
            icon.width: Theme.noticeActionIcon
            icon.height: Theme.noticeActionIcon
            quiet: true
            edge: Theme.clear
            foreground: control.severityIcon === "" ? Theme.defaultBody
                : control.severity === 2 ? Theme.noticeError
                : control.severity === 1 ? Theme.noticePartial
                : control.severity === -1 ? Theme.defaultBody : Theme.noticeSuccess
            onClicked: control.clicked()
        }
    }
}
