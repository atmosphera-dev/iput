// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

Control {
    id: emptyState
    property string title: ""
    property string description: ""
    property alias action: actionSlot.sourceComponent
    leftPadding: Theme.contentInset
    rightPadding: leftPadding
    topPadding: Theme.bandTop
    bottomPadding: topPadding

    contentItem: ColumnLayout {
        spacing: Theme.gap
        component Copy: Text {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.family: Theme.fontFamily
            font.pixelSize: Theme.bodySize
        }
        Copy {
            visible: text !== ""
            text: emptyState.title
            color: Theme.ink
            font.bold: true
        }
        Copy {
            visible: text !== ""
            text: emptyState.description
            color: Theme.muted
        }
        Loader {
            id: actionSlot
            visible: item !== null
            Layout.alignment: Qt.AlignLeft
        }
    }
}
