// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: field
    required property string label
    property int firstControlHeight: Theme.buttonHeight
    property int verticalPadding: Theme.buttonPadding
    property bool divider: true
    property alias controls: values.data
    spacing: 0
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: field.verticalPadding
        Layout.bottomMargin: field.verticalPadding
        spacing: Theme.rowGap
        Text {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: Theme.settingsLabelWidth
            Layout.preferredHeight: field.firstControlHeight
            verticalAlignment: Text.AlignVCenter
            text: field.label
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.ink
            font.family: Theme.fontFamily
            font.pixelSize: Theme.bodySize
            font.bold: true
        }
        RowLayout {
            id: values
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            spacing: Theme.gap
        }
    }
    Rectangle { visible: field.divider; Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
}
