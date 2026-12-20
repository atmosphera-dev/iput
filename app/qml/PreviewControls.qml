// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: controls
    required property PreviewPlayer player
    spacing: Theme.largeGap

    ActionButton {
        text: controls.player.playing ? "Pause" : "Play"
        display: AbstractButton.IconOnly
        glyph: Theme.assets + (controls.player.playing ? "i-player-pause.svg" : "i-player-play.svg")
        enabled: controls.player.canTogglePlayback
        quiet: true
        onClicked: controls.player.togglePlayPause()
    }
    Text {
        text: scrub.pressed ? controls.player.scrubTime(scrub.value) : controls.player.positionText
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smallSize
    }
    SeekSlider {
        id: scrub
        surface: Theme.previewBand
        Layout.fillWidth: true
        Layout.minimumWidth: Theme.measureWidth
        from: Theme.zero
        to: Math.max(1, controls.player.durationMs)
        stepSize: 1000
        snapMode: Slider.NoSnap
        live: true
        enabled: controls.player.canSeek
        Accessible.name: "Playback position"
        onPressedChanged: controls.player.scrubPressChanged(pressed, value)
        onMoved: controls.player.scrubMoved(pressed, value)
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
        readonly property bool silent: controls.player.silent
        text: silent ? "Unmute" : "Mute"
        enabled: controls.player.audioAvailable
        tooltip: !enabled ? controls.player.audioUnavailableReason
            : silent ? "Unmute" : "Volume " + Math.round(controls.player.volume * 100) + "%"
        display: AbstractButton.IconOnly
        glyph: Theme.assets + (silent ? "i-volume-off.svg"
            : controls.player.volume < 0.5 ? "i-volume-low.svg" : "i-volume.svg")
        quiet: true
        onClicked: controls.player.toggleMuted()
    }
    SeekSlider {
        Layout.preferredWidth: Theme.previewVolumeWidth
        surface: Theme.previewBand
        from: 0
        to: 1
        stepSize: 0.05
        snapMode: Slider.SnapAlways
        value: controls.player.volume
        enabled: controls.player.audioAvailable
        Accessible.name: "Volume"
        onMoved: controls.player.volume = value
    }
    AppSwitch {
        text: "Autoplay"
        checked: controls.player.autoplay
        onToggled: controls.player.autoplay = checked
    }
}
