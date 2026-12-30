// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    readonly property BrowserModel noticeBrowser: stagingItems
    readonly property PlaylistDraft playlistDraft: stagingItems.playlistDraft
    readonly property real noticeFooterHeight: stagingList.visible ? stagingList.footerHeight : 0
    property real noticeClearance: 0
    required property PreviewPlayer preview
    required property DeviceHandle device
    required property BrowserModel folders
    readonly property color secondaryMark: AccentColors.sharedMark(device?.secondaryAccentColor ?? "", Theme.free, Theme.canvas)
    readonly property color videoSwatch: AccentColors.storageVideo(palette.highlight, secondaryMark, Theme.free, Theme.storageVideoFallback)
    readonly property bool hasStorage: device !== null && device.capacityBytes > Theme.zero
    readonly property bool onboarding: device?.needsSetup ?? false
    readonly property bool loaded: onboarding ? wizard.active && wizard.status === Loader.Ready : stagingItems.loaded
    spacing: Theme.zero

    BrowserModel {
        id: stagingItems
        objectName: "stagingItems"
        preview: screen.preview
        previewVisible: stagingList.visible
        defaultDevice: screen.device
        destinations: screen.folders
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: band.implicitHeight
        color: Theme.canvas
        clip: true
        ColumnLayout {
            id: band
            anchors.fill: parent
            spacing: Theme.zero
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.contentInset
                Layout.rightMargin: Theme.contentInset
                spacing: Theme.bandGap
                DeviceHeaderArt {
                    id: headerArt
                    visible: screen.device !== null
                    Layout.alignment: Qt.AlignVCenter
                    device: screen.device
                    connector: screen.secondaryMark
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    spacing: Theme.gap
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.gap
                        Text {
                            objectName: "deviceHeaderTitle"
                            readonly property real naturalWidth: Math.ceil(implicitWidth)
                            Layout.fillWidth: true
                            Layout.minimumWidth: Theme.zero
                            Layout.preferredWidth: naturalWidth
                            Layout.maximumWidth: naturalWidth
                            Layout.alignment: Qt.AlignVCenter
                            text: screen.onboarding ? screen.device.suggestedName : screen.device?.name ?? "On this iPod"
                            textFormat: Text.PlainText
                            // A long name takes a second line beside the sync progress; it elides
                            // only when two lines are not enough.
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                            color: Theme.ink
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.titleSize
                            font.letterSpacing: Theme.titleTracking
                            font.bold: true
                        }
                        ProgressLine {
                            objectName: "deviceHeaderProgress"
                            Layout.preferredWidth: Theme.statusProgressWidth
                            fraction: screen.device?.syncProgress ?? -1
                        }
                        Item { Layout.fillWidth: true; Layout.preferredWidth: Theme.zero }
                    }
                    Text {
                        visible: (screen.device?.showShortStatus ?? true) && text !== ""
                        Layout.fillWidth: true
                        text: screen.device === null ? "No iPods yet." : screen.device.shortStatus
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: Theme.ink
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.bodySize
                        font.bold: true
                    }
                    Canvas {
                        id: meter
                        visible: screen.hasStorage
                        Layout.fillWidth: true
                        implicitHeight: Theme.meterHeight
                        antialiasing: true
                        readonly property real musicShare: screen.hasStorage ? screen.device.musicBytes / screen.device.capacityBytes : Theme.zero
                        readonly property real videoShare: screen.hasStorage ? screen.device.videoBytes / screen.device.capacityBytes : Theme.zero
                        readonly property color musicColor: screen.secondaryMark
                        readonly property color videoColor: screen.videoSwatch
                        readonly property color freeColor: Theme.free
                        readonly property color lineColor: Theme.storageLine
                        onMusicShareChanged: requestPaint()
                        onVideoShareChanged: requestPaint()
                        onMusicColorChanged: requestPaint()
                        onVideoColorChanged: requestPaint()
                        onFreeColorChanged: requestPaint()
                        onLineColorChanged: requestPaint()
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            const musicEnd = width * musicShare
                            const videoEnd = musicEnd + width * videoShare
                            ctx.clearRect(0, 0, width, height)
                            ctx.save()
                            ctx.beginPath()
                            ctx.roundedRect(0, 0, width, height, Theme.meterRadius, Theme.meterRadius)
                            ctx.clip()
                            ctx.fillStyle = freeColor
                            ctx.fillRect(0, 0, width, height)
                            ctx.fillStyle = musicColor
                            ctx.fillRect(0, 0, musicEnd, height)
                            ctx.fillStyle = videoColor
                            ctx.fillRect(musicEnd, 0, videoEnd - musicEnd, height)
                            ctx.lineWidth = 2 * Theme.ruleWidth // The clip retains the inner half.
                            ctx.strokeStyle = lineColor
                            ctx.stroke()
                            ctx.restore()
                        }
                    }
                    RowLayout {
                        visible: screen.hasStorage
                        Layout.fillWidth: true
                        spacing: Theme.legendGap
                        component Key: RowLayout {
                            id: legendKey
                            required property color swatch
                            required property string label
                            spacing: Theme.smallGap
                            Rectangle {
                                implicitWidth: Theme.dot; implicitHeight: Theme.dot
                                radius: Theme.hairGap; color: legendKey.swatch
                            }
                            Text { text: legendKey.label; color: Theme.ink; font.family: Theme.fontFamily; font.pixelSize: Theme.labelSize }
                        }
                        Key { swatch: screen.secondaryMark; label: screen.hasStorage ? "Music " + screen.device.musicText : "" }
                        Key { swatch: screen.videoSwatch; label: screen.hasStorage ? "Videos " + screen.device.videoText : "" }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: screen.device?.storageHeadline ?? ""
                            color: Theme.ink
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.labelSize
                            font.bold: true
                        }
                    }
                }
                RowLayout {
                    Layout.fillHeight: true
                    Layout.maximumHeight: Number.POSITIVE_INFINITY
                    spacing: Theme.mediumGap
                    // Backup stands apart from the linked Sync and Eject group.
                    Item {
                        id: backupAction
                        objectName: "backupAction"
                        visible: screen.device !== null
                        Layout.alignment: Qt.AlignVCenter
                        implicitWidth: Theme.largeButton
                        implicitHeight: Theme.largeButton
                        readonly property bool backingUp: screen.device?.backingUp ?? false
                        onBackingUpChanged: {
                            if (backingUp ? backupFace.focus : stopBackupFace.focus)
                                (backingUp ? stopBackupFace : backupFace).forceActiveFocus(Qt.TabFocusReason)
                        }
                        ActionButton {
                            id: backupFace
                            anchors.fill: parent
                            visible: !backupAction.backingUp
                            display: AbstractButton.IconOnly
                            large: true
                            text: "Backup"
                            glyph: Theme.assets + "i-arrow-down.svg"
                            enabled: screen.device?.canBackup ?? false
                            onClicked: screen.device?.backup()
                        }
                        ActionButton {
                            id: stopBackupFace
                            anchors.fill: parent
                            visible: backupAction.backingUp
                            display: AbstractButton.IconOnly
                            large: true
                            text: "Stop backup"
                            glyph: Theme.assets + "i-player-stop.svg"
                            enabled: screen.device?.canStopBackup ?? false
                            onClicked: screen.device?.stopBackup()
                        }
                    }
                    FocusScope {
                        id: headerActions
                        visible: screen.device !== null
                        Layout.alignment: Qt.AlignVCenter
                        implicitWidth: 2 * Theme.largeButton + Theme.gap
                        implicitHeight: Theme.largeButton
                        readonly property bool linked: screen.device?.syncEjectLinked ?? false
                        readonly property bool syncing: screen.device?.syncing ?? false
                        readonly property color syncInk: palette.highlightedText
                        component Crossfade: NumberAnimation {
                            duration: Theme.linkMotion
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: Theme.linkEasing
                        }
                        component StopFace: ActionButton {
                            display: AbstractButton.IconOnly
                            large: true
                            text: "Stop sync"
                            glyph: Theme.assets + "i-player-stop.svg"
                            edge: AccentColors.line(palette.highlight)
                        }
                        onLinkedChanged: {
                            if (activeFocus && (linked
                                    ? syncFace.focus || stopSquare.focus || ejectFace.focus || (syncing && linkToggle.toggleFocused)
                                    : syncAndEject.focus || stopWide.focus))
                                handoffFocus()
                        }
                        onSyncingChanged: {
                            if (activeFocus && (syncing
                                    ? syncFace.focus || syncAndEject.focus || (linked && linkToggle.toggleFocused)
                                    : stopSquare.focus || stopWide.focus))
                                handoffFocus()
                        }
                        function handoffFocus(): void {
                            if (linked && syncing) {
                                if (screen.device?.canStopSync ?? false)
                                    stopWide.forceActiveFocus(Qt.TabFocusReason)
                                else
                                    headerArt.forceActiveFocus(Qt.TabFocusReason)
                            } else {
                                linkToggle.focusToggle()
                            }
                        }
                        RowLayout {
                            anchors.fill: parent
                            spacing: Theme.gap
                            opacity: headerActions.linked ? Theme.zero : 1
                            visible: opacity > Theme.zero
                            enabled: !headerActions.linked
                            Behavior on opacity { Crossfade {} }
                            Item {
                                implicitWidth: Theme.largeButton
                                implicitHeight: Theme.largeButton
                                ActionButton {
                                    id: syncFace
                                    anchors.fill: parent
                                    opacity: headerActions.syncing ? Theme.zero : 1
                                    visible: opacity > Theme.zero
                                    Behavior on opacity { Crossfade {} }
                                    display: AbstractButton.IconOnly
                                    large: true
                                    text: "Sync"
                                    glyph: Theme.assets + "i-refresh.svg"
                                    dimAccentWhenDisabled: true
                                    surface: palette.highlight
                                    foreground: headerActions.syncInk
                                    edge: AccentColors.line(palette.highlight)
                                    enabled: !headerActions.syncing && (screen.device?.canSync ?? false)
                                    onClicked: screen.device?.sync()
                                }
                                StopFace {
                                    id: stopSquare
                                    anchors.fill: parent
                                    surface: palette.highlight
                                    foreground: headerActions.syncInk
                                    opacity: headerActions.syncing ? 1 : Theme.zero
                                    visible: opacity > Theme.zero
                                    Behavior on opacity { Crossfade {} }
                                    enabled: headerActions.syncing && (screen.device?.canStopSync ?? false)
                                    onClicked: screen.device?.stopSync()
                                }
                            }
                            ActionButton {
                                id: ejectFace
                                display: AbstractButton.IconOnly
                                large: true
                                text: "Eject"
                                glyph: Theme.assets + "i-player-eject.svg"
                                enabled: screen.device !== null && screen.device.canEject
                                onClicked: screen.device?.eject()
                            }
                        }
                        ActionButton {
                            id: syncAndEject
                            anchors.fill: parent
                            opacity: headerActions.linked && !headerActions.syncing ? 1 : Theme.zero
                            visible: opacity > Theme.zero
                            Behavior on opacity { Crossfade {} }
                            display: AbstractButton.IconOnly
                            large: true
                            text: "Sync and eject"
                            dimAccentWhenDisabled: true
                            surface: palette.highlight
                            foreground: headerActions.syncInk
                            edge: AccentColors.line(palette.highlight)
                            enabled: headerActions.linked && !headerActions.syncing && (screen.device?.canSyncAndEject ?? false)
                            onClicked: screen.device?.syncAndEject()
                            contentItem: Item {
                                opacity: syncAndEject.faceOpacity
                                RowLayout {
                                    anchors.centerIn: parent
                                    spacing: Theme.smallGap
                                    SvgImage {
                                        source: Theme.assets + "i-refresh.svg"
                                        color: syncAndEject.displayInk
                                        Layout.preferredWidth: Theme.icon
                                        Layout.preferredHeight: Theme.icon
                                    }
                                    SvgImage {
                                        source: Theme.assets + "i-plus.svg"
                                        color: syncAndEject.displayInk
                                        Layout.preferredWidth: Theme.markerIcon
                                        Layout.preferredHeight: Theme.markerIcon
                                        Accessible.ignored: true
                                    }
                                    SvgImage {
                                        source: Theme.assets + "i-player-eject.svg"
                                        color: syncAndEject.displayInk
                                        Layout.preferredWidth: Theme.icon
                                        Layout.preferredHeight: Theme.icon
                                    }
                                }
                            }
                        }
                        StopFace {
                            id: stopWide
                            anchors.fill: parent
                            surface: palette.highlight
                            foreground: headerActions.syncInk
                            opacity: headerActions.linked && headerActions.syncing ? 1 : Theme.zero
                            visible: opacity > Theme.zero
                            Behavior on opacity { Crossfade {} }
                            enabled: headerActions.linked && headerActions.syncing && (screen.device?.canStopSync ?? false)
                            onClicked: screen.device?.stopSync()
                        }
                        SyncEjectLink {
                            id: linkToggle
                            objectName: "syncEjectLink"
                            visible: !(headerActions.linked && headerActions.syncing)
                            anchors.top: parent.bottom
                            anchors.topMargin: Theme.tinyGap
                            anchors.horizontalCenter: parent.horizontalCenter
                            linked: headerActions.linked
                            onActivated: screen.device?.setSyncEjectLinked(!headerActions.linked)
                        }
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        }
    }

    DeviceProblems {
        Layout.fillWidth: true
        device: screen.device
        visible: !screen.onboarding && hasContent
    }

    BrowserTabs {
        Layout.fillWidth: true
        visible: screen.device !== null && !screen.onboarding
        heading: "On this iPod"
        selected: stagingItems.view
        onPicked: key => stagingItems.selectTab(key)
        actions: [
            SortButton { items: stagingItems },
            ActionButton {
                objectName: "newPlaylist"
                text: "New playlist"
                glyph: Theme.assets + "i-plus.svg"
                visible: stagingItems.view === "playlists"
                enabled: stagingItems.canNewPlaylist
                onClicked: stagingItems.newPlaylist()
            }
        ]
    }
    ItemList {
        id: stagingList
        noticeClearance: screen.noticeClearance
        visible: screen.device !== null && !screen.onboarding
        Layout.fillWidth: true
        Layout.fillHeight: true
        items: stagingItems
        preview: screen.preview
        footerActions: [
            FixButton {
                objectName: "stagingFixView"
                label: stagingItems.categoryCleanUpLabel
                busy: stagingItems.fixingView
                visible: text !== ""
                enabled: screen.device?.canCleanUp ?? false
                onClicked: stagingItems.cleanUpCategory()
            },
            FixButton {
                objectName: "stagingFixAll"
                label: screen.device?.fixAllLabel ?? ""
                glyph: Theme.assets + "i-sparkles.svg"
                busy: stagingItems.fixingAll
                visible: busy || label !== "" && (screen.device?.canCleanUp ?? false)
                onClicked: stagingItems.cleanUpAll()
            }
        ]
    }
    Loader {
        id: wizard
        Layout.fillHeight: true
        Layout.fillWidth: true
        active: screen.onboarding
        visible: active
        sourceComponent: DeviceWizard { device: screen.device; folders: screen.folders }
    }
    Item { visible: screen.device === null; Layout.fillHeight: true }
    ActionButton {
        visible: !AppSession.available
        Layout.alignment: Qt.AlignHCenter
        Layout.bottomMargin: Theme.pageBottom
        text: "Reconnect"
        glyph: Theme.assets + "i-plug-connected.svg"
        onClicked: AppSession.reconnect()
    }

    OverlayDialog {
        id: saveDialog
        title: "Save to library..."
        readonly property SaveDraft draft: stagingItems.saveDraft
        modal: true
        footer: DialogActions { onRejected: saveDialog.reject() }
        Connections {
            target: saveDialog.draft
            function onActiveChanged() {
                if (saveDialog.draft.active)
                    saveDialog.open()
                else
                    saveDialog.close()
            }
        }
        onClosed: draft.cancel()
        contentItem: ColumnLayout {
            implicitWidth: Theme.nameWidth
            Label {
                visible: destinations.count === 0
                Layout.fillWidth: true
                text: saveDialog.draft.noDestinationText
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
                color: Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.bodySize
            }
            ListView {
                id: destinations
                visible: count > 0
                Layout.fillWidth: true
                implicitHeight: Math.min(contentHeight, Theme.diagramHeight)
                clip: true
                model: saveDialog.draft.destinations
                keyNavigationEnabled: true
                ScrollBar.vertical: AppScrollBar { }
                activeFocusOnTab: true
                focus: visible
                delegate: ActionButton {
                    id: destination
                    required property var modelData
                    required property int index
                    anchors.left: parent?.left
                    anchors.right: parent?.right
                    text: modelData.title
                    glyph: Theme.assets + "i-folder-down.svg"
                    enabled: saveDialog.draft.active
                    keyboardCurrent: ListView.isCurrentItem && destinations.activeFocus
                    onClicked: saveDialog.draft.submit(destination.index, destination.modelData.id)
                }
                Keys.onReturnPressed: (currentItem as ActionButton)?.click()
                Keys.onEnterPressed: (currentItem as ActionButton)?.click()
            }
        }
    }

    EditItemDialog { draft: stagingItems.editDraft }
    PlaylistEditor { draft: stagingItems.playlistDraft }
    FirstSyncDialog { device: screen.device }
}
