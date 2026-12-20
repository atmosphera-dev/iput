// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Shapes
import IPut.App

Popup {
    id: popup
    objectName: "previewVolumePopup"
    required property Item trigger
    required property PreviewPlayer player

    // Item popups are rendered on Overlay.overlay. A trigger-relative parent lets
    // Qt's popup positioner follow all ancestor moves and clamp to the gutters.
    parent: trigger
    popupType: Popup.Item
    x: (trigger.width - width) / 2
    y: -height - Theme.hairGap
    leftMargin: Theme.smallGap
    rightMargin: Theme.smallGap
    readonly property real arrowX: trigger.width / 2 - x // x is Qt's clamped position.
    padding: Theme.smallGap
    bottomPadding: padding + Theme.previewVolumeArrowHeight
    contentWidth: Theme.buttonHeight
    contentHeight: Theme.previewVolumeTrackHeight + Theme.tinyGap + Theme.buttonHeight
    implicitWidth: contentWidth + leftPadding + rightPadding
    implicitHeight: contentHeight + topPadding + bottomPadding
    focus: true
    modal: true
    dim: false
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onOpened: volume.forceActiveFocus(Qt.TabFocusReason)
    Connections {
        target: popup.trigger
        function onVisibleChanged() { if (!popup.trigger.visible) popup.close() }
        function onEnabledChanged() { if (!popup.trigger.enabled) popup.close() }
    }
    Connections {
        target: popup.player
        function onPlaybackEnded() { popup.close() }
        function onMediaChanged() { popup.close() }
    }

    background: Shape {
        id: outline
        readonly property real r: Theme.buttonRadius
        readonly property real bodyBottom: height - Theme.previewVolumeArrowHeight
        ShapePath {
            fillColor: Theme.field
            strokeColor: Theme.ruleStrong
            strokeWidth: Theme.ruleWidth
            joinStyle: ShapePath.RoundJoin
            startX: outline.r; startY: 0
            PathLine { x: outline.width - outline.r; y: 0 }
            PathQuad { x: outline.width; y: outline.r; controlX: outline.width; controlY: 0 }
            PathLine { x: outline.width; y: outline.bodyBottom - outline.r }
            PathQuad {
                x: outline.width - outline.r; y: outline.bodyBottom
                controlX: outline.width; controlY: outline.bodyBottom
            }
            PathLine { x: popup.arrowX + Theme.previewVolumeArrowWidth / 2; y: outline.bodyBottom }
            PathLine { x: popup.arrowX; y: outline.height }
            PathLine { x: popup.arrowX - Theme.previewVolumeArrowWidth / 2; y: outline.bodyBottom }
            PathLine { x: outline.r; y: outline.bodyBottom }
            PathQuad { x: 0; y: outline.bodyBottom - outline.r; controlX: 0; controlY: outline.bodyBottom }
            PathLine { x: 0; y: outline.r }
            PathQuad { x: outline.r; y: 0; controlX: 0; controlY: 0 }
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.tinyGap
        SeekSlider {
            id: volume
            objectName: "previewVolumeSlider"
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Vertical
            surface: Theme.field
            from: 0
            to: 1
            stepSize: 0.05
            snapMode: Slider.SnapAlways
            wheelEnabled: true
            value: popup.player.volume
            Accessible.name: "Volume"
            onMoved: popup.player.volume = value
        }
        ActionButton {
            objectName: "previewVolumeMute"
            Layout.fillWidth: true
            Layout.minimumHeight: Theme.buttonHeight
            Layout.maximumHeight: Theme.buttonHeight
            text: popup.player.silent ? "Unmute" : "Mute"
            display: AbstractButton.IconOnly
            glyph: Theme.assets + (popup.player.silent ? "i-volume-off.svg" : "i-volume.svg")
            quiet: true
            onClicked: popup.player.toggleMuted()
        }
    }
}
