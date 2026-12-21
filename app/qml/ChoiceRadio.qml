// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

// One option of a choice group. Its name is the content being chosen, so the
// label is always painted; the glyph, when given, goes before it.
RadioButton {
    id: radio
    property bool displayOnly: false
    property url glyph
    readonly property color ink: enabled || displayOnly ? Theme.ink : Theme.muted
    checkable: false
    autoExclusive: false
    implicitHeight: Math.max(Theme.radioHeight, implicitContentHeight + topPadding + bottomPadding)
    padding: Theme.zero
    leftPadding: Theme.tabIcon + spacing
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
    Accessible.name: text
    contentItem: RowLayout {
        spacing: radio.spacing
        SvgImage {
            visible: radio.glyph.toString() !== ""
            Layout.preferredWidth: Theme.tabIcon
            Layout.preferredHeight: Theme.tabIcon
            source: radio.glyph
            color: radio.ink
        }
        Text {
            objectName: "choiceLabel"
            Layout.fillWidth: true
            text: radio.text
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            font: radio.font
            color: radio.ink
        }
    }
    Keys.onReturnPressed: radio.click()
    Keys.onEnterPressed: radio.click()
}
