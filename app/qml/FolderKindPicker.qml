// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import IPut.App

ComboBox {
    id: picker
    implicitWidth: Math.max(Theme.folderTitleWidth,
                            Math.ceil(caption.advanceWidth) + leftPadding + rightPadding + Theme.buttonPadding)
    implicitHeight: Theme.buttonHeight
    leftPadding: Theme.buttonPadding
    rightPadding: height
    font.family: Theme.fontFamily
    font.pixelSize: Theme.labelSize
    model: ["Music videos", "Movies"]
    Accessible.name: "Video kind"

    TextMetrics {
        id: caption
        font: picker.font
        text: "Music videos"
    }

    function videoKind(index: int): string {
        return index === 1 ? "movies" : "music-videos"
    }

    background: InputFrame {
        implicitWidth: Theme.folderTitleWidth
        focused: picker.visualFocus
    }
    indicator: Item {
        width: picker.height
        height: width
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        Impl.IconImage {
            anchors.centerIn: parent
            width: Theme.markerIcon
            height: width
            source: Theme.assets + "i-chev-down.svg"
            color: picker.enabled ? Theme.ink : Theme.disabledInk
        }
    }
    contentItem: Text {
        text: picker.displayText
        textFormat: Text.PlainText
        color: picker.enabled ? Theme.ink : Theme.disabledInk
        font: picker.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
