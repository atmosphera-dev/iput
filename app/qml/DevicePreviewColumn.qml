// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: preview
    required property color bodyColor
    required property color wheelColor
    required property color accentColor
    Layout.alignment: Qt.AlignTop
    Layout.preferredWidth: Theme.settingsPreviewWidth
    spacing: Theme.rowPadding
    IpodDrawing {
        Layout.alignment: Qt.AlignHCenter
        Layout.preferredHeight: Theme.previewHeight
        bodyColor: preview.bodyColor
        wheelColor: preview.wheelColor
        accentColor: preview.accentColor
    }
    Text {
        Layout.alignment: Qt.AlignHCenter
        text: "Live preview"
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
    }
}
