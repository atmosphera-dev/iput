// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

Rectangle {
    id: footer
    property string summary: ""
    property string summaryRight: ""
    property string order: ""
    property Component leadingContent: null
    property color surface: Theme.page
    property alias actions: actionRow.data

    color: surface
    visible: leadingContent !== null || summary !== "" || summaryRight !== "" || actionRow.implicitWidth > 0
    implicitHeight: visible ? content.implicitHeight : 0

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
                visible: footer.leadingContent === null
                Layout.fillWidth: true
                spacing: Theme.largeGap
                component Summary: Text {
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.labelSize
                }
                Summary { visible: text !== ""; text: footer.summary }
                Summary { objectName: "sortSummary"; visible: text !== ""; text: footer.order }
                Summary { visible: text !== ""; text: footer.summaryRight }
                Item { Layout.fillWidth: true }
            }
            Loader {
                Layout.fillWidth: true
                visible: footer.leadingContent !== null
                active: visible
                sourceComponent: footer.leadingContent
            }
            RowLayout {
                id: actionRow
                spacing: Theme.gap
            }
        }
    }
}
