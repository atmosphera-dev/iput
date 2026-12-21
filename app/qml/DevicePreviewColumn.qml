// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: preview
    required property color bodyColor
    required property color wheelColor
    required property color accentColor
    required property color accentInk
    Layout.alignment: Qt.AlignTop
    Layout.preferredWidth: Theme.settingsPreviewWidth
    spacing: Theme.rowPadding
    DeviceMiniature {
        Layout.alignment: Qt.AlignHCenter
        implicitHeight: Theme.previewHeight
        bodyColor: preview.bodyColor
        wheelColor: preview.wheelColor
        screenColor: Theme.podScreen
        screenContent: LcdMenu { accent: preview.accentColor; accentInk: preview.accentInk }
    }
    Text {
        Layout.alignment: Qt.AlignHCenter
        text: "Live preview"
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
    }
}
