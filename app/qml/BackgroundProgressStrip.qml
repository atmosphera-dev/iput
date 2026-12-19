// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: strip
    required property Device device
    property Job libraryJob: null
    property bool includeDeviceName: false
    property string backupHint: ""
    readonly property bool retry: device?.canRetryInitialBackup ?? false
    readonly property Job job: device?.runningJob ?? libraryJob
    readonly property bool running: job?.running ?? false
    readonly property real fraction: running ? job.progress : -1
    visible: retry || running
    implicitHeight: visible ? rows.implicitHeight : 0
    height: implicitHeight
    color: Theme.canvas

    function status(): string {
        const prefix = includeDeviceName && device ? device.name + ": " : ""
        if (retry)
            return prefix + "The initial backup did not finish. Retry before syncing."
        return prefix + (device?.statusText || job?.progressText || "Scanning library...")
    }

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
            LabelText { Layout.fillWidth: true; text: strip.status(); font.bold: true }
            ProgressLine {
                Layout.fillWidth: true
                Layout.preferredWidth: Theme.progressWidth
                fraction: strip.fraction
                accent: Theme.orange
                animated: true
            }
            LabelText {
                readonly property bool warn: strip.running && !!strip.device
                    && ["backup", "prepare", "sync", "restore"].includes(strip.job?.kind ?? "")
                    && !strip.status().toLowerCase().includes("unplug")
                    && !strip.status().toLowerCase().includes("keep it plugged")
                text: warn ? "Do not unplug" : ""
                visible: text !== ""
                color: Theme.muted
            }
            LabelText {
                visible: strip.running && strip.job?.kind === "backup" && text !== ""
                text: strip.backupHint
                color: Theme.muted
            }
            ActionButton { visible: strip.retry; text: "Retry"; onClicked: strip.device?.retryInitialBackup() }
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
