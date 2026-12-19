// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property MediaPreviewPlayer preview
    required property Device device
    required property ItemView folders
    signal closeRequested()
    readonly property color accent: device && device.accentColor ? device.accentColor : Theme.sky
    readonly property color videoSwatch: Theme.storageVideo(accent)
    readonly property bool disconnected: device !== null && device.connectionState === "disconnected"
    readonly property bool hasStorage: device !== null && device.capacityBytes > Theme.zero
    readonly property bool onboarding: device?.needsSetup ?? false
    readonly property bool loaded: onboarding ? wizard.active && wizard.status === Loader.Ready : stagingItems.loaded
    property string chosenTab: ""
    spacing: Theme.zero

    ItemView {
        id: stagingItems
        device: screen.device
        destinations: screen.folders
        view: screen.chosenTab || (screen.disconnected ? "playlists" : "music-videos")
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
                        visible: !screen.hasStorage && !backgroundProgress.visible && text !== ""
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
                    RowLayout {
                        visible: screen.device !== null
                        Layout.alignment: Qt.AlignVCenter
                        spacing: Theme.gap
                        ActionButton {
                            display: AbstractButton.IconOnly
                            large: true
                            text: "Sync"
                            glyph: Theme.assets + "h-sync.svg"
                            surface: screen.accent
                            foreground: screen.accent === Theme.sky ? Theme.skyInk
                                : screen.device?.lightAccentText ? Theme.accentLightInk : Theme.accentDarkInk
                            edge: Theme.accentLine
                            enabled: !screen.onboarding && (screen.device?.canSync ?? false)
                            onClicked: stagingItems.sync()
                        }
                        ActionButton {
                            display: AbstractButton.IconOnly
                            large: true
                            text: "Eject"
                            glyph: Theme.assets + "h-eject.svg"
                            enabled: screen.device !== null && screen.device.canEject
                            onClicked: stagingItems.eject()
                        }
                    }
                    WindowCloseButton {
                        Layout.alignment: Qt.AlignTop
                        Layout.topMargin: Theme.bandTop
                        onCloseRequested: screen.closeRequested()
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        }
    }

    BrowserTabs {
        Layout.fillWidth: true
        visible: screen.device !== null && !screen.onboarding
        heading: "On this iPod"
        selected: stagingItems.view
        accent: screen.accent
        onPicked: key => screen.chosenTab = key
    }
    ItemList {
        visible: screen.device !== null && !screen.onboarding
        Layout.fillWidth: true
        Layout.fillHeight: true
        items: stagingItems
        preview: screen.preview
        accent: screen.accent
        beforeFooter: BackgroundProgressStrip {
            id: backgroundProgress
            Layout.fillWidth: true
            device: screen.device
            accent: screen.accent
        }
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
        onSaveRequested: itemId => {
            if (stagingItems.startSave(itemId))
                saveDialog.open()
        }
        onEditRequested: itemId => {
            const row = stagingItems.startEdit(itemId)
            if (row)
                editDialog.showItem(row)
        }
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
        visible: !IputBus.available
        Layout.alignment: Qt.AlignHCenter
        Layout.bottomMargin: Theme.pageBottom
        text: "Reconnect"
        onClicked: IputBus.activate()
    }

    OverlayDialog {
        id: saveDialog
        title: "Save to library..."
        readonly property bool currentSelection: stagingItems.canSaveSelection
        modal: true
        footer: DialogActions { onRejected: saveDialog.reject() }
        onCurrentSelectionChanged: {
            if (!currentSelection && visible)
                close()
        }
        onClosed: stagingItems.clearSave()
        contentItem: ListView {
            id: destinations
            implicitWidth: Theme.nameWidth
            implicitHeight: Math.min(contentHeight, Theme.diagramHeight)
            clip: true
            model: screen.folders.rows
            keyNavigationEnabled: true
            ScrollBar.vertical: AppScrollBar { }
            activeFocusOnTab: true
            focus: true
            delegate: ActionButton {
                id: destination
                required property var modelData
                width: destinations.width
                text: modelData.title
                enabled: modelData.available && saveDialog.currentSelection
                keyboardCurrent: ListView.isCurrentItem && destinations.activeFocus
                onClicked: {
                    stagingItems.saveTo(destination.modelData.id)
                    saveDialog.close()
                }
            }
            Keys.onReturnPressed: (currentItem as ActionButton)?.click()
            Keys.onEnterPressed: (currentItem as ActionButton)?.click()
        }
    }

    EditItemDialog {
        id: editDialog
        currentSelection: stagingItems.canEditSelection
        onSaveRequested: (fields, label) => stagingItems.editItem(fields, label)
        onClosed: stagingItems.clearEdit()
    }
}
