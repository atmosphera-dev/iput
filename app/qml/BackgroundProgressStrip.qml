// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: strip
    required property StatusModel status
    visible: status.running
    implicitHeight: visible ? rows.implicitHeight : 0
    height: implicitHeight
    color: Theme.canvas

    ColumnLayout {
        id: rows
        anchors.fill: parent
        spacing: 0
        Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.contentInset
            Layout.rightMargin: Theme.contentInset
            Layout.topMargin: Theme.gap
            Layout.bottomMargin: Theme.gap
            spacing: Theme.largeGap
            LabelText { Layout.fillWidth: true; text: strip.status.text; font.bold: true }
            ProgressLine {
                Layout.fillWidth: true
                Layout.preferredWidth: Theme.progressWidth
                fraction: strip.status.fraction
                accent: Theme.orange
                animated: true
            }
            LabelText {
                text: strip.status.unplugWarning
                visible: text !== ""
                color: Theme.muted
            }
            LabelText {
                visible: text !== ""
                text: strip.status.backupHint
                color: Theme.muted
            }
        }
    }

    component LabelText: Text {
        color: Theme.ink
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
        textFormat: Text.PlainText
        elide: Text.ElideRight
    }
}
