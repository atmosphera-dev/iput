// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: strip
    required property string message
    property string symbol: ""
    property string actionText: ""
    property string dismissText: "Dismiss"
    property bool actionEnabled: true
    property color foreground: Theme.ink
    property color actionForeground: foreground
    property color actionEdge: Theme.buttonLine
    property int actionGap: Theme.largeGap
    signal acted()
    signal dismissed()

    color: Theme.clear
    implicitWidth: layout.implicitWidth
    implicitHeight: body.implicitHeight + 2 * Theme.undoPadding
    RowLayout {
        id: layout
        anchors.fill: parent
        spacing: Theme.zero
        RowLayout {
            id: body
            Layout.fillWidth: true
            Layout.leftMargin: Theme.undoInset
            Layout.rightMargin: strip.dismissText === "" ? Theme.undoInset : 0
            spacing: strip.actionGap
            Impl.IconImage {
                visible: strip.symbol !== ""
                Layout.preferredWidth: Theme.tabIcon
                Layout.preferredHeight: Theme.tabIcon
                source: strip.symbol ? Theme.assets + "i-" + strip.symbol + ".svg" : ""
                color: strip.foreground
            }
            Text {
                id: caption
                Layout.fillWidth: true
                text: strip.message
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: strip.foreground
                font.family: Theme.fontFamily
                font.pixelSize: Theme.bodySize
                HoverHandler { id: captionHover }
                AppToolTip { text: caption.text; visible: caption.truncated && captionHover.hovered }
            }
            ActionButton {
                visible: strip.actionText !== ""
                text: strip.actionText
                glyph: Theme.assets + "i-arrow-back-up.svg"
                surface: Theme.clear
                foreground: strip.actionForeground
                edge: strip.actionEdge
                enabled: strip.actionEnabled
                onClicked: strip.acted()
            }
        }
        ActionButton {
            visible: strip.dismissText !== ""
            Layout.fillHeight: true
            Layout.minimumWidth: strip.height
            Layout.maximumWidth: strip.height
            Layout.preferredWidth: strip.height
            padding: Theme.zero
            leftPadding: Theme.zero
            topPadding: Theme.zero
            text: strip.dismissText
            display: AbstractButton.IconOnly
            glyph: Theme.assets + "i-close.svg"
            surface: Theme.clear
            foreground: strip.foreground
            edge: Theme.clear
            onClicked: strip.dismissed()
        }
    }
}
