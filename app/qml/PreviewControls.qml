// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: controls
    required property PreviewPlayer player
    readonly property bool volumeHandlesSpace: volumeTrigger.activeFocus || volumePopup.visible
    spacing: Theme.gap

    ActionButton {
        Layout.minimumWidth: Theme.buttonHeight
        Layout.maximumWidth: Theme.buttonHeight
        Layout.minimumHeight: Theme.buttonHeight
        Layout.maximumHeight: Theme.buttonHeight
        text: controls.player.playing ? "Pause" : "Play"
        display: AbstractButton.IconOnly
        glyph: Theme.assets + (controls.player.playing ? "i-player-pause.svg" : "i-player-play.svg")
        enabled: controls.player.canTogglePlayback
        quiet: true
        onClicked: controls.player.togglePlayPause()
    }
    component TimeLabel: Text {
        Layout.minimumWidth: Theme.previewTimeWidth
        Layout.maximumWidth: Theme.previewTimeWidth
        horizontalAlignment: Text.AlignRight
        textFormat: Text.PlainText
        maximumLineCount: 1
        elide: Text.ElideRight
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smallSize
    }
    TimeLabel {
        text: scrub.pressed ? controls.player.scrubTime(scrub.value) : controls.player.positionText
    }
    SeekSlider {
        id: scrub
        surface: Theme.previewBand
        Layout.fillWidth: true
        Layout.minimumWidth: 0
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
    TimeLabel {
        text: controls.player.durationText
    }
    ActionButton {
        id: volumeTrigger
        objectName: "previewVolumeTrigger"
        Layout.minimumWidth: Theme.buttonHeight
        Layout.maximumWidth: Theme.buttonHeight
        Layout.minimumHeight: Theme.buttonHeight
        Layout.maximumHeight: Theme.buttonHeight
        text: "Volume controls"
        Accessible.description: volumePopup.visible ? "Open" : "Closed"
        enabled: controls.player.audioAvailable
        tooltip: volumePopup.visible ? "" : !enabled ? controls.player.audioUnavailableReason
            : controls.player.silent ? "Muted" : "Volume " + Math.round(controls.player.volume * 100) + "%"
        display: AbstractButton.IconOnly
        glyph: Theme.assets + (controls.player.volume === 0 ? "i-volume-3.svg"
            : controls.player.silent ? "i-volume-off.svg"
            : controls.player.volume < 0.5 ? "i-volume-low.svg" : "i-volume.svg")
        quiet: true
        onClicked: volumePopup.open()
    }
    VolumePopup {
        id: volumePopup
        trigger: volumeTrigger
        player: controls.player
        onClosed: {
            if (volumeTrigger.visible && volumeTrigger.enabled)
                volumeTrigger.forceActiveFocus(Qt.TabFocusReason)
            else if (autoplay.visible && autoplay.enabled)
                autoplay.forceActiveFocus(Qt.TabFocusReason)
        }
    }
    AppSwitch {
        id: autoplay
        Layout.minimumWidth: Theme.previewAutoplayWidth
        Layout.maximumWidth: Theme.previewAutoplayWidth
        Layout.minimumHeight: Theme.buttonHeight
        Layout.maximumHeight: Theme.buttonHeight
        text: "Autoplay"
        glyph: Theme.assets + "i-infinity.svg"
        checked: controls.player.autoplay
        onToggled: controls.player.autoplay = checked
    }
}
