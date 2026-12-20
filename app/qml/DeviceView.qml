// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property PreviewPlayer preview
    required property DeviceHandle device
    required property BrowserModel folders
    readonly property color accent: device && device.accentColor ? device.accentColor : Theme.sky
    readonly property color videoSwatch: AccentColors.storageVideo(accent, Theme.music, Theme.free, Theme.storageVideoFallback)
    readonly property bool hasStorage: device !== null && device.capacityBytes > Theme.zero
    readonly property bool onboarding: device?.needsSetup ?? false
    readonly property bool loaded: onboarding ? wizard.active && wizard.status === Loader.Ready : stagingItems.loaded
    spacing: Theme.zero

    BrowserModel {
        id: stagingItems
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
                Image {
                    id: artwork
                    visible: screen.device !== null
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: Theme.headerArtworkWidth
                    Layout.preferredHeight: Theme.headerArtworkHeight
                    source: Theme.assets + (Screen.devicePixelRatio >= 1.5 ? "header-ipod-2x.png" : "header-ipod-1x.png")
                    fillMode: Image.PreserveAspectFit
                    mipmap: false
                    smooth: true

                    readonly property string statusText: screen.device?.statusText ?? ""
                    activeFocusOnTab: statusText !== ""
                    Accessible.role: Accessible.Graphic
                    Accessible.description: statusText
                    Accessible.ignored: statusText === ""
                    HoverHandler { id: artworkHover; enabled: artwork.statusText !== "" }
                    AppToolTip {
                        visible: artwork.visible && text !== "" && (artworkHover.hovered || artwork.activeFocus)
                        text: artwork.statusText
                    }

                    Rectangle {
                        anchors.fill: parent
                        visible: artwork.activeFocus
                        color: Theme.clear
                        border.color: Theme.orange
                        border.width: Theme.outlineWidth
                        radius: Theme.buttonRadius
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.tinyGap
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.gap
                        Text {
                            Layout.fillWidth: true
                            Layout.minimumWidth: Theme.zero
                            Layout.maximumWidth: implicitWidth
                            Layout.alignment: Qt.AlignVCenter
                            text: screen.onboarding ? screen.device.suggestedName : screen.device?.name ?? "On this iPod"
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: Theme.ink
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.titleSize
                            font.letterSpacing: Theme.titleTracking
                            font.bold: true
                        }
                        RowLayout {
                            id: batteryBadge
                            visible: screen.device !== null && screen.device.batteryText !== ""
                            Layout.alignment: Qt.AlignVCenter
                            spacing: Theme.tinyGap
                            Accessible.role: Accessible.StaticText
                            Accessible.name: screen.device?.batteryDetail ?? ""
                            Accessible.ignored: !visible
                            HoverHandler { id: batteryHover }
                            AppToolTip {
                                visible: batteryBadge.visible && batteryHover.hovered
                                text: screen.device?.batteryDetail ?? ""
                            }

                            Impl.IconImage {
                                Layout.preferredWidth: Theme.tabIcon
                                Layout.preferredHeight: Theme.tabIcon
                                Layout.alignment: Qt.AlignVCenter
                                source: screen.device?.batteryIcon ? Theme.assets + "i-" + screen.device.batteryIcon + ".svg" : ""
                                color: Theme.muted
                                Accessible.ignored: true
                            }
                            Text {
                                Layout.alignment: Qt.AlignVCenter
                                text: screen.device?.batteryText ?? ""
                                color: Theme.muted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.smallSize
                                Accessible.ignored: true
                            }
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
                        readonly property color musicColor: Theme.music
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
                        Key { swatch: Theme.music; label: screen.hasStorage ? "Music " + screen.device.musicText : "" }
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
                    FocusScope {
                        id: headerActions
                        visible: screen.device !== null
                        Layout.alignment: Qt.AlignVCenter
                        implicitWidth: 2 * Theme.largeButton + Theme.gap
                        implicitHeight: Theme.largeButton
                        readonly property bool linked: screen.device?.syncEjectLinked ?? false
                        readonly property bool syncing: screen.device?.syncing ?? false
                        readonly property color syncInk: screen.accent === Theme.sky ? Theme.skyInk
                            : screen.device?.lightAccentText ? Theme.accentLightInk : Theme.accentDarkInk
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
                            edge: Theme.accentLine
                        }
                        onLinkedChanged: {
                            if (activeFocus && (linked ? syncFace.focus || stopSquare.focus || ejectFace.focus
                                                      : syncAndEject.focus || stopWide.focus))
                                linkToggle.focusToggle()
                        }
                        onSyncingChanged: {
                            if (activeFocus && (syncing ? syncFace.focus || syncAndEject.focus
                                                       : stopSquare.focus || stopWide.focus))
                                linkToggle.focusToggle()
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
                                    glyph: Theme.assets + "h-sync.svg"
                                    surface: screen.accent
                                    foreground: headerActions.syncInk
                                    edge: Theme.accentLine
                                    enabled: !headerActions.syncing && (screen.device?.canSync ?? false)
                                    onClicked: screen.device?.sync()
                                }
                                StopFace {
                                    id: stopSquare
                                    anchors.fill: parent
                                    surface: screen.accent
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
                                glyph: Theme.assets + "h-eject.svg"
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
                            surface: screen.accent
                            foreground: headerActions.syncInk
                            edge: Theme.accentLine
                            enabled: headerActions.linked && !headerActions.syncing && (screen.device?.canSyncAndEject ?? false)
                            onClicked: screen.device?.syncAndEject()
                            contentItem: Item {
                                RowLayout {
                                    anchors.centerIn: parent
                                    spacing: Theme.smallGap
                                    Impl.IconImage {
                                        source: Theme.assets + "h-sync.svg"
                                        color: syncAndEject.displayInk
                                        Layout.preferredWidth: Theme.icon
                                        Layout.preferredHeight: Theme.icon
                                    }
                                    Text {
                                        text: "+"
                                        textFormat: Text.PlainText
                                        color: syncAndEject.displayInk
                                        font.family: Theme.fontFamily
                                        font.pixelSize: Theme.bodySize
                                        Accessible.ignored: true
                                    }
                                    Impl.IconImage {
                                        source: Theme.assets + "h-eject.svg"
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
                            surface: screen.accent
                            foreground: headerActions.syncInk
                            opacity: headerActions.linked && headerActions.syncing ? 1 : Theme.zero
                            visible: opacity > Theme.zero
                            Behavior on opacity { Crossfade {} }
                            enabled: headerActions.linked && headerActions.syncing && (screen.device?.canStopSync ?? false)
                            onClicked: screen.device?.stopSync()
                        }
                        SyncEjectLink {
                            id: linkToggle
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
        accent: screen.accent
        onPicked: key => stagingItems.selectView(key)
    }
    ItemList {
        id: stagingList
        visible: screen.device !== null && !screen.onboarding
        Layout.fillWidth: true
        Layout.fillHeight: true
        items: stagingItems
        preview: screen.preview
        accent: screen.accent
        footerActions: [
            ActionButton {
                text: stagingItems.categoryCleanUpLabel
                visible: text !== ""
                quiet: true
                enabled: screen.device?.canCleanUp ?? false
                onClicked: stagingItems.cleanUpCategory()
            },
            ActionButton {
                text: screen.device?.fixAllLabel ?? ""
                visible: text !== "" && (screen.device?.canCleanUp ?? false)
                quiet: true
                onClicked: stagingItems.cleanUpAll()
            }
        ]
        notices: [
            NoticeStrip {
                visible: stagingItems.undoMessage !== ""
                Layout.fillWidth: true
                radius: Theme.undoRadius
                color: Theme.ink
                foreground: Theme.page
                actionEdge: Theme.undoLine
                message: stagingItems.undoMessage
                symbol: "trash"
                actionText: "Undo"
                dismissText: "Close"
                actionEnabled: stagingItems.ready
                onActed: stagingItems.undo()
                onDismissed: stagingItems.dismissUndo()
            }
        ]
    }
    Loader {
        id: wizard
        Layout.fillHeight: true
        Layout.fillWidth: true
        active: screen.onboarding
        visible: active
        sourceComponent: DeviceWizard { device: screen.device; folders: screen.folders; accent: screen.accent }
    }
    Item { visible: screen.device === null; Layout.fillHeight: true }
    ActionButton {
        visible: !AppSession.available
        Layout.alignment: Qt.AlignHCenter
        Layout.bottomMargin: Theme.pageBottom
        text: "Reconnect"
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
                    width: destinations.width
                    text: modelData.title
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
}
