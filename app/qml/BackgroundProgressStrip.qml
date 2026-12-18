// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: strip
    required property Device device
    required property color accent
    property string backupHint: ""
    readonly property bool retry: device?.canRetryInitialBackup ?? false
    readonly property bool running: device?.showBackgroundProgress ?? false
    visible: retry || running
    color: Theme.canvas
    implicitHeight: content.implicitHeight

    function progressText(): string {
        if (retry)
            return "The initial backup did not finish. Retry before syncing."
        return device?.statusText ?? ""
    }

    ColumnLayout {
        id: content
        anchors.fill: parent
        spacing: Theme.zero
        Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.contentInset
            Layout.rightMargin: Theme.contentInset
            Layout.topMargin: Theme.gap
            Layout.bottomMargin: Theme.gap
            spacing: Theme.smallGap

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.gap
                Text {
                    Layout.fillWidth: true
                    text: strip.progressText()
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                    font.bold: true
                }
                Text {
                    visible: strip.running && strip.device?.runningJob?.kind === "backup" && text !== ""
                    Layout.maximumWidth: implicitWidth
                    Layout.fillWidth: true
                    text: strip.backupHint
                    elide: Text.ElideRight
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.smallSize
                }
                ActionButton {
                    visible: strip.retry
                    text: "Retry"
                    onClicked: strip.device?.retryInitialBackup()
                }
            }
            ProgressLine {
                Layout.fillWidth: true
                fraction: strip.device?.backgroundProgress ?? -1
                accent: strip.accent
                animated: true
            }
        }
    }
}
