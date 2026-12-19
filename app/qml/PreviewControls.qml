// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: controls
    required property MediaPreviewPlayer player
    spacing: Theme.largeGap

    ActionButton {
        text: controls.player.playing ? "Pause" : "Play"
        display: AbstractButton.IconOnly
        glyph: Theme.assets + (controls.player.playing ? "i-player-pause.svg" : "i-player-play.svg")
        enabled: !controls.player.loading && controls.player.errorText === ""
        quiet: true
        onClicked: controls.player.togglePlayPause()
    }
    Text {
        text: scrub.pressed ? scrub.previewTime : controls.player.positionText
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smallSize
    }
    Slider {
        id: scrub
        readonly property string previewTime: {
            const seconds = Math.floor(value / 1000)
            const hours = Math.floor(seconds / 3600)
            const minutes = Math.floor(seconds / 60) % 60
            return (hours > 0 ? hours + ":" + (minutes < 10 ? "0" : "") : "") + minutes
                + ":" + (seconds % 60 < 10 ? "0" : "") + (seconds % 60)
        }
        Layout.fillWidth: true
        Layout.minimumWidth: Theme.measureWidth
        implicitHeight: Theme.buttonHeight
        from: Theme.zero
        to: Math.max(1, controls.player.durationMs)
        stepSize: 1000
        snapMode: Slider.NoSnap
        live: true
        enabled: !controls.player.loading && controls.player.errorText === "" && controls.player.durationMs > 0
        Accessible.name: "Playback position"
        onPressedChanged: {
            if (!pressed)
                controls.player.seek(Math.round(value))
        }
        onMoved: {
            if (!pressed)
                controls.player.seek(Math.round(value))
        }
        Binding on value {
            when: !scrub.pressed
            value: controls.player.positionMs
            restoreMode: Binding.RestoreNone
        }
        background: Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            x: scrub.leftPadding
            width: scrub.availableWidth
            height: Theme.progressHeight
            radius: height / 2
            color: Theme.ruleStrong
            Rectangle {
                width: scrub.visualPosition * parent.width
                height: parent.height
                radius: parent.radius
                color: Theme.orange
            }
        }
        handle: Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            x: scrub.leftPadding + scrub.visualPosition * (scrub.availableWidth - width)
            implicitWidth: Theme.previewThumbSize
            implicitHeight: implicitWidth
            radius: width / 2
            color: scrub.enabled ? Theme.orange : Theme.ruleStrong
            border.width: scrub.visualFocus ? Theme.outlineWidth : Theme.zero
            border.color: Theme.ink
        }
    }
    Text {
        text: controls.player.durationText
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smallSize
    }
    ActionButton {
        text: controls.player.muted ? "Unmute" : "Mute"
        display: AbstractButton.IconOnly
        glyph: Theme.assets + (controls.player.muted ? "i-volume-off.svg" : "i-volume.svg")
        checkable: true
        checked: controls.player.muted
        quiet: true
        onClicked: controls.player.setMuted(checked)
    }
}
