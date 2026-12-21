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
            // The text takes the spare width and elides; the bar and the hints keep fixed widths,
            // so the bar does not move or resize as the text changes.
            LabelText {
                id: progressText
                objectName: "backgroundProgressText"
                Layout.fillWidth: true
                text: strip.status.text
                font.bold: true
                HoverHandler { id: progressTextHover }
                AppToolTip {
                    text: progressText.text
                    visible: progressText.truncated && progressTextHover.hovered
                }
            }
            ProgressLine {
                objectName: "backgroundProgressBar"
                Layout.preferredWidth: Theme.progressWidth
                Layout.minimumWidth: Theme.progressWidth
                Layout.maximumWidth: Theme.progressWidth
                fraction: strip.status.fraction
                animated: true
            }
            HintText {
                objectName: "backgroundUnplugWarning"
                text: strip.status.unplugWarning
            }
            HintText {
                objectName: "backgroundBackupHint"
                text: strip.status.backupHint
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

    // A hint at its natural width: it never shrinks, the progress text gives way instead.
    component HintText: LabelText {
        visible: text !== ""
        color: Theme.muted
        Layout.preferredWidth: Math.ceil(implicitWidth)
        Layout.minimumWidth: Layout.preferredWidth
        Layout.maximumWidth: Layout.preferredWidth
    }
}
