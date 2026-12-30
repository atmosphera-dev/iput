// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: lane
    objectName: "playsLane"
    required property string plays
    required property string detail
    required property int fontSize
    Layout.preferredWidth: Theme.playsWidth
    Layout.minimumWidth: Theme.playsWidth
    Layout.maximumWidth: Theme.playsWidth
    spacing: Theme.hairGap
    component PlayText: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        horizontalAlignment: Text.AlignRight
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: lane.fontSize
    }
    PlayText { objectName: "playsText"; text: lane.plays }
    PlayText { objectName: "playsDetail"; text: lane.detail }
}
