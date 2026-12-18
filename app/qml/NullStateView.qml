// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    signal libraryRequested()
    signal closeRequested()
    spacing: Theme.zero

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: Theme.headerArtworkHeight + Theme.ruleWidth
        color: Theme.canvas
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.contentInset
            anchors.rightMargin: Theme.contentInset
            spacing: Theme.bandGap
            ColumnLayout {
                Layout.fillWidth: true
                Layout.maximumWidth: Number.POSITIVE_INFINITY
                spacing: Theme.tinyGap
                Text {
                    text: "Welcome to iPut"
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.titleSize
                    font.letterSpacing: Theme.titleTracking
                    font.bold: true
                    Accessible.role: Accessible.Heading
                }
                Text {
                    text: "Music and music videos for your iPod"
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                }
            }
            WindowCloseButton {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: Theme.bandTop
                onCloseRequested: screen.closeRequested()
            }
        }
        Rectangle {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: Theme.ruleWidth
            color: Theme.rule
        }
    }

    Item {
        Layout.fillWidth: true
        Layout.fillHeight: true
        RowLayout {
            anchors.centerIn: parent
            spacing: Theme.bandGap + Theme.pageBottom
            Image {
                Layout.preferredWidth: 160
                Layout.preferredHeight: 198
                source: Theme.assets + (Screen.devicePixelRatio >= 1.5 ? "null-state-ipod-2x.png" : "null-state-ipod-1x.png")
                fillMode: Image.PreserveAspectFit
                mipmap: false
                Accessible.role: Accessible.Graphic
                Accessible.name: "Insert the 30-pin connector into the bottom of the iPod"
            }
            ColumnLayout {
                spacing: Theme.gap
                Text {
                    text: "Plug in your iPod"
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.titleSize
                    font.letterSpacing: Theme.titleTracking
                    font.bold: true
                    Accessible.role: Accessible.Heading
                }
                Text {
                    text: "Connect your iPod with its 30-pin cable to get started."
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.headerButtonSize
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.pageBottom
                    Layout.bottomMargin: Theme.largeGap
                    implicitHeight: Theme.ruleWidth
                    color: Theme.rule
                }
                ActionButton {
                    text: "Set up Library folders..."
                    glyph: Theme.assets + "i-folder.svg"
                    large: true
                    onClicked: screen.libraryRequested()
                }
            }
        }
    }
    ListFooterBar {
        Layout.fillWidth: true
        summary: "Waiting for an iPod"
    }
}
