// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: bar
    property string heading
    property string selected: "music-videos"
    property bool inkUnderline: false
    property bool offlineVideos: false
    signal picked(string key)
    spacing: Theme.zero
    Layout.fillHeight: false

    RowLayout {
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        spacing: Theme.smallGap
        RowLayout {
            visible: bar.heading !== ""
            spacing: Theme.rowPadding
            Impl.IconImage {
                Layout.preferredWidth: Theme.tabIcon
                Layout.preferredHeight: Theme.tabIcon
                Layout.alignment: Qt.AlignVCenter
                source: Theme.assets + "i-checkbox.svg"
                color: Theme.ink
                Accessible.role: Accessible.Graphic
                Accessible.name: bar.heading
                HoverHandler { id: headingHover }
                AppToolTip {
                    visible: headingHover.hovered
                    text: bar.heading
                }
            }
            Rectangle {
                implicitWidth: Theme.ruleWidth
                implicitHeight: Theme.tabIcon + Theme.gap
                color: Theme.ruleStrong
                Layout.alignment: Qt.AlignVCenter
            }
        }
        RowLayout {
            spacing: Theme.hairGap
            Repeater {
                model: ChoiceCatalog.mediaTabs
                delegate: TabButton {
                    id: tab
                    required property var modelData
                    Layout.fillHeight: false
                    text: modelData.name
                    checkable: false
                    opacity: bar.offlineVideos && modelData.key === "music-videos" ? Theme.offlineOpacity : 1
                    topPadding: Theme.headerPadding
                    bottomPadding: topPadding
                    leftPadding: Theme.rowPadding
                    rightPadding: leftPadding
                    contentItem: RowLayout {
                        spacing: Theme.gap
                        Impl.IconImage {
                            Layout.preferredWidth: Theme.tabIcon
                            Layout.preferredHeight: Theme.tabIcon
                            source: Theme.assets + "i-" + tab.modelData.detail + ".svg"
                            color: label.color
                        }
                        Text {
                            id: label
                            text: tab.text
                            color: tab.modelData.key === bar.selected ? Theme.ink : Theme.muted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.bodySize
                            font.bold: tab.modelData.key === bar.selected
                        }
                    }
                    background: Rectangle {
                        color: Theme.clear
                        border.color: AccentColors.mark(tab.palette.highlight, Theme.page)
                        border.width: tab.visualFocus ? Theme.ruleWidth : Theme.zero
                        Rectangle {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: Theme.tabBar
                            color: bar.inkUnderline ? Theme.ink : AccentColors.mark(tab.palette.highlight, Theme.page)
                            visible: tab.modelData.key === bar.selected
                        }
                    }
                    onClicked: bar.picked(modelData.key)
                    Keys.onReturnPressed: tab.click()
                    Keys.onEnterPressed: tab.click()
                }
            }
        }
        Item { Layout.fillWidth: true }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
}
