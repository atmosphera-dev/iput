// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: panel
    required property DeviceHandle device
    readonly property bool hasContent: device !== null
        && (device.problems.length > 0 || device.restoreHint !== "" || device.canRetry)
    visible: hasContent
    spacing: Theme.gap

    ColumnLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.contentInset
        Layout.topMargin: Theme.gap
        Layout.bottomMargin: Theme.gap
        spacing: Theme.smallGap
        Repeater {
            model: panel.device?.problems ?? []
            delegate: ColumnLayout {
                id: problemRow
                required property var modelData
                Layout.fillWidth: true
                spacing: Theme.tinyGap
                Copy { text: problemRow.modelData.items; visible: text !== ""; font.bold: true }
                Copy { text: problemRow.modelData.reason; visible: text !== "" }
            }
        }
        Copy { text: panel.device?.restoreHint ?? ""; visible: text !== ""; color: Theme.muted }
    }

    ActionButton {
        Layout.rightMargin: Theme.contentInset
        visible: panel.device?.canRetry ?? false
        text: "Retry"
        glyph: Theme.assets + "i-refresh.svg"
        onClicked: panel.device?.retry()
    }

    component Copy: Text {
        id: copy
        Layout.fillWidth: true
        color: Theme.ink
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
        textFormat: Text.PlainText
        elide: Text.ElideRight
        HoverHandler { id: hover }
        AppToolTip { text: copy.text; visible: copy.truncated && hover.hovered }
    }
}
