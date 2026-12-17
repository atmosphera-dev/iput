// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

T.Button {
    id: control
    property bool large: false
    property bool quiet: false
    property bool keyboardCurrent: false
    property url glyph
    property color surface: quiet ? Theme.clear : Theme.field
    property color foreground: Theme.ink
    property color edge: quiet ? Theme.quietLine : Theme.buttonLine
    readonly property color displayInk: enabled ? foreground : Theme.disabledInk

    implicitWidth: implicitContentWidth + leftPadding + rightPadding
    implicitHeight: Math.max(large ? Theme.largeButton : Theme.buttonHeight,
                             implicitContentHeight + topPadding + bottomPadding)
    leftPadding: large ? Theme.headerPadding : Theme.buttonPadding
    rightPadding: leftPadding
    topPadding: Theme.tinyGap
    bottomPadding: topPadding
    hoverEnabled: true
    font.family: Theme.fontFamily
    font.pixelSize: large ? Theme.headerButtonSize : Theme.labelSize
    icon.width: Theme.icon
    icon.height: Theme.icon

    background: Rectangle {
        color: control.enabled ? control.surface : Theme.disabledSurface
        radius: Theme.buttonRadius
        border.width: control.visualFocus || control.keyboardCurrent || control.checked ? Theme.outlineWidth : Theme.ruleWidth
        border.color: !control.enabled ? Theme.disabledLine
            : control.visualFocus || control.keyboardCurrent ? Theme.orange : control.checked ? Theme.ink : control.edge
        Rectangle {
            anchors.fill: parent
            radius: Theme.buttonRadius
            color: Theme.ink
            opacity: Theme.accentTintOpacity
            visible: control.enabled && (control.down || control.hovered)
        }
    }

    contentItem: Item {
        implicitWidth: content.implicitWidth
        implicitHeight: content.implicitHeight
        RowLayout {
            id: content
            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.width)
            spacing: Theme.gap
            Impl.IconImage {
                source: control.glyph
                color: control.displayInk
                Layout.preferredWidth: control.icon.width
                Layout.preferredHeight: control.icon.height
                visible: control.glyph.toString() !== "" && control.display !== T.AbstractButton.TextOnly
            }
            Text {
                Layout.fillWidth: true
                text: control.text
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: control.displayInk
                font: control.font
                visible: control.display !== T.AbstractButton.IconOnly
            }
        }
    }

    Keys.onReturnPressed: control.click()
    Keys.onEnterPressed: control.click()
}
