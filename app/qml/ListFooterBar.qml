// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: footer
    property string summary: ""
    property string summaryRight: ""
    property alias actions: actionRow.data

    color: Theme.page
    implicitHeight: content.implicitHeight

    ColumnLayout {
        id: content
        anchors.fill: parent
        spacing: Theme.zero

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Theme.ruleWidth
            color: Theme.rule
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.contentInset
            Layout.rightMargin: Theme.contentInset
            Layout.topMargin: Theme.buttonPadding
            Layout.bottomMargin: Theme.buttonPadding
            Layout.minimumHeight: Theme.footerBodyHeight
            spacing: Theme.largeGap

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.largeGap
                component Summary: Text {
                    Layout.maximumWidth: implicitWidth
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.labelSize
                }
                Summary { visible: text !== ""; text: footer.summary }
                Summary { visible: text !== ""; text: footer.summaryRight }
                Item { Layout.fillWidth: true }
            }
            RowLayout {
                id: actionRow
                spacing: Theme.gap
            }
        }
    }
}
