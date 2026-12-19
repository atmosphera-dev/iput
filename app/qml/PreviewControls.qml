// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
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
    SeekSlider {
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
    }
    Text {
        text: controls.player.durationText
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smallSize
    }
    ActionButton {
        readonly property bool silent: controls.player.muted || controls.player.volume === 0
        text: silent ? "Unmute" : "Mute"
        tooltip: silent ? "Unmute" : "Volume " + Math.round(controls.player.volume * 100) + "%"
        display: AbstractButton.IconOnly
        glyph: Theme.assets + (silent ? "i-volume-off.svg"
            : controls.player.volume < 0.5 ? "i-volume-low.svg" : "i-volume.svg")
        quiet: true
        onClicked: {
            if (silent && controls.player.volume === 0)
                controls.player.volume = 0.5
            controls.player.setMuted(!silent)
        }
    }
    SeekSlider {
        Layout.preferredWidth: Theme.previewVolumeWidth
        fill: Theme.muted
        from: 0
        to: 1
        stepSize: 0.05
        snapMode: Slider.SnapAlways
        value: controls.player.volume
        Accessible.name: "Volume"
        onMoved: {
            controls.player.volume = value
            if (value > 0)
                controls.player.setMuted(false)
        }
    }
    ActionButton {
        id: autoplay
        text: "Autoplay"
        tooltip: checked ? "Autoplay: On" : "Autoplay: Off"
        Accessible.name: text
        checkable: true
        checked: controls.player.autoplay
        quiet: true
        onClicked: controls.player.autoplay = checked
        contentItem: RowLayout {
            spacing: Theme.smallGap
            Text {
                text: autoplay.text
                font: autoplay.font
                color: autoplay.displayInk
                textFormat: Text.PlainText
            }
            Rectangle {
                Layout.preferredHeight: Theme.icon
                Layout.preferredWidth: 2 * Theme.icon
                radius: height / 2
                color: autoplay.checked ? Theme.sky : Theme.free
                border.color: autoplay.checked ? Theme.accentLine : Theme.ruleStrong
                border.width: Theme.ruleWidth
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: autoplay.checked ? undefined : parent.left
                    anchors.right: autoplay.checked ? parent.right : undefined
                    anchors.margins: Theme.hairGap
                    height: parent.height - 2 * Theme.hairGap
                    width: height
                    radius: height / 2
                    color: autoplay.checked ? Theme.skyInk : Theme.muted
                    Impl.IconImage {
                        anchors.centerIn: parent
                        width: parent.width - 2 * Theme.hairGap
                        height: width
                        source: Theme.assets + "i-player-play.svg"
                        color: autoplay.checked ? Theme.sky : Theme.field
                    }
                }
            }
        }
    }
}
