// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

// The window's status bar. Its height, insets, lanes and text style are its own; the status only
// fills in the text, the hints and the fraction.
Rectangle {
    id: strip
    required property StatusModel status
    visible: status.running
    implicitHeight: visible ? Theme.statusBarHeight : Theme.zero
    height: implicitHeight
    color: Theme.canvas

    Rectangle {
        id: edge
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: Theme.ruleWidth
        color: Theme.rule
    }
    RowLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: edge.bottom
        anchors.bottom: parent.bottom
        anchors.leftMargin: Theme.statusBarInset
        anchors.rightMargin: Theme.statusBarInset
        spacing: Theme.largeGap

        // Takes the spare width and elides; everything after it keeps its natural width.
        StatusLabel {
            id: progressText
            objectName: "backgroundProgressText"
            Layout.fillWidth: true
            text: strip.status.text
            HoverHandler { id: progressTextHover }
            AppToolTip {
                text: progressText.text
                visible: progressText.truncated && progressTextHover.hovered
            }
        }
        StatusHint {
            objectName: "backgroundUnplugWarning"
            text: strip.status.unplugWarning
        }
        StatusHint {
            objectName: "backgroundBackupHint"
            text: strip.status.backupHint
        }
        // The bar's lane is always there, so nothing moves when the fraction is unknown.
        Item {
            objectName: "backgroundProgressLane"
            Layout.fillHeight: true
            Layout.preferredWidth: Theme.progressWidth
            Layout.minimumWidth: Theme.progressWidth
            Layout.maximumWidth: Theme.progressWidth
            ProgressLine {
                objectName: "backgroundProgressBar"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                fraction: strip.status.fraction
                animated: true
            }
        }
    }

    // The one text style of the status bar.
    component StatusText: Text {
        color: Theme.ink
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
        textFormat: Text.PlainText
    }

    // One line of status text. It sits on the baseline of the bar's own font: a character from a
    // taller fallback font, or a line break in a title, moves nothing.
    component StatusLabel: Item {
        property alias text: label.text
        readonly property alias truncated: label.truncated
        implicitWidth: label.implicitWidth
        Layout.fillHeight: true
        StatusText { id: fontLine; anchors.verticalCenter: parent.verticalCenter }
        StatusText {
            id: label
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.baseline: fontLine.baseline
            elide: Text.ElideRight
            maximumLineCount: 1
        }
    }

    component StatusHint: StatusLabel {
        visible: text !== ""
        Layout.preferredWidth: Math.ceil(implicitWidth)
        Layout.minimumWidth: Layout.preferredWidth
        Layout.maximumWidth: Layout.preferredWidth
    }
}
