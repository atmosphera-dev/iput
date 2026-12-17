// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property Device device
    required property ItemView folders
    readonly property color accent: device && device.accentColor ? device.accentColor : Theme.sky
    readonly property bool disconnected: device !== null && device.connectionState === "disconnected"
    readonly property bool hasStorage: device !== null && device.capacityBytes > Theme.zero
    readonly property bool loaded: stagingItems.loaded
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
        ColumnLayout {
            id: band
            anchors.fill: parent
            spacing: Theme.zero
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: Theme.bandTop
                Layout.leftMargin: Theme.contentInset
                Layout.rightMargin: Theme.contentInset
                spacing: Theme.bandGap
                IpodDrawing {
                    visible: screen.device !== null
                    Layout.alignment: Qt.AlignBottom
                    Layout.preferredHeight: Theme.diagramHeight
                    bodyColor: screen.device && screen.device.bodyColor ? screen.device.bodyColor : Theme.sky
                    wheelColor: screen.device && screen.device.wheelColor ? screen.device.wheelColor : Theme.wheel
                    accentColor: screen.accent
                    connection: screen.device ? screen.device.connectionState : "disconnected"
                    progress: screen.device ? screen.device.syncProgress : Theme.zero
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.bottomMargin: Theme.bandTop
                    spacing: Theme.smallGap
                    Text {
                        Layout.fillWidth: true
                        text: screen.device ? screen.device.name : "On this iPod"
                        elide: Text.ElideRight
                        color: Theme.ink
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.titleSize
                        font.letterSpacing: Theme.titleTracking
                        font.bold: true
                    }
                    RowLayout {
                        spacing: Theme.gap
                        Rectangle {
                            visible: screen.device !== null
                            implicitWidth: Theme.dot
                            implicitHeight: Theme.dot
                            radius: Theme.dot
                            color: screen.disconnected ? Theme.clear : screen.accent
                            border.width: Theme.ruleWidth
                            border.color: screen.disconnected ? Theme.ruleStrong : Theme.accentRing
                        }
                        Text {
                            Layout.maximumWidth: implicitWidth
                            text: screen.device ? screen.device.status : "No iPods yet."
                            elide: Text.ElideRight
                            color: Theme.ink
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.statusSize
                        }
                        ProgressLine {
                            Layout.preferredWidth: Theme.statusProgressWidth
                            fraction: screen.device?.connectionState === "syncing"
                                ? screen.device.syncProgress : screen.device?.conversionProgress ?? -1
                            accent: screen.accent
                        }
                        Item { Layout.fillWidth: true }
                    }
                    Rectangle {
                        id: meter
                        visible: screen.hasStorage
                        Layout.fillWidth: true
                        Layout.topMargin: Theme.meterTop
                        implicitHeight: Theme.meterHeight
                        radius: Theme.meterRadius
                        color: Theme.free
                        clip: true
                        readonly property real musicShare: screen.hasStorage ? screen.device.musicBytes / screen.device.capacityBytes : Theme.zero
                        readonly property real videoShare: screen.hasStorage ? screen.device.videoBytes / screen.device.capacityBytes : Theme.zero
                        Row {
                            anchors.fill: parent
                            spacing: Theme.hairGap
                            Rectangle { width: meter.width * meter.musicShare; height: meter.height; color: Theme.music }
                            Rectangle { width: meter.width * meter.videoShare; height: meter.height; color: screen.accent }
                        }
                    }
                    RowLayout {
                        visible: screen.hasStorage
                        spacing: Theme.legendGap
                        component Key: RowLayout {
                            id: legendKey
                            required property color swatch
                            required property string label
                            spacing: Theme.smallGap
                            Rectangle {
                                implicitWidth: Theme.dot; implicitHeight: Theme.dot
                                radius: Theme.hairGap; color: legendKey.swatch
                                border.width: Theme.dark && legendKey.swatch === Theme.free ? Theme.ruleWidth : Theme.zero
                                border.color: Theme.ruleStrong
                            }
                            Text { text: legendKey.label; color: Theme.ink; font.family: Theme.fontFamily; font.pixelSize: Theme.labelSize }
                        }
                        Key { swatch: Theme.music; label: screen.hasStorage ? "Music " + screen.device.musicText : "" }
                        Key { swatch: screen.accent; label: screen.hasStorage ? "Videos " + screen.device.videoText : "" }
                        Key { swatch: Theme.free; label: screen.hasStorage ? "Free " + screen.device.freeText : "" }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: screen.hasStorage ? screen.device.capacityText + " total" : ""
                            color: Theme.muted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.labelSize
                        }
                    }
                }
                ColumnLayout {
                    visible: screen.device !== null
                    Layout.minimumWidth: Theme.toolWidth
                    Layout.preferredWidth: Theme.toolWidth
                    Layout.maximumWidth: Theme.toolWidth
                    Layout.bottomMargin: Theme.bandTop
                    spacing: Theme.mediumGap
                    ActionButton {
                        Layout.fillWidth: true
                        large: true
                        text: "Sync"
                        glyph: Theme.assets + "h-sync.svg"
                        surface: screen.accent
                        foreground: screen.accent === Theme.sky ? Theme.skyInk
                            : screen.device?.lightAccentText ? Theme.accentLightInk : Theme.accentDarkInk
                        edge: Theme.accentLine
                        font.bold: true
                        enabled: screen.device !== null && screen.device.canSync
                        onClicked: stagingItems.sync()
                    }
                    ActionButton {
                        Layout.fillWidth: true
                        large: true
                        text: "Eject"
                        glyph: Theme.assets + "h-eject.svg"
                        enabled: screen.device !== null && screen.device.canEject
                        onClicked: stagingItems.eject()
                    }
                    ActionButton {
                        Layout.fillWidth: true
                        large: true
                        quiet: true
                        text: "Fix Metadata"
                        enabled: screen.device?.canCleanUp ?? false
                        onClicked: stagingItems.cleanUpAll(text)
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        }
    }

    BrowserTabs {
        Layout.fillWidth: true
        visible: screen.device !== null
        heading: "On this iPod"
        selected: stagingItems.view
        accent: screen.accent
        onPicked: key => screen.chosenTab = key
    }
    ItemList {
        visible: screen.device !== null
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.leftMargin: Theme.listInset
        Layout.rightMargin: Theme.listInset
        items: stagingItems
        accent: screen.accent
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
    Item { visible: screen.device === null; Layout.fillHeight: true }
    ActionButton {
        visible: !IputBus.available
        Layout.alignment: Qt.AlignHCenter
        Layout.bottomMargin: Theme.pageBottom
        text: "Reconnect"
        onClicked: IputBus.activate()
    }

    Rectangle {
        visible: stagingItems.undoMessage !== ""
        Layout.fillWidth: true
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        Layout.bottomMargin: Theme.pageBottom
        implicitHeight: undoBar.implicitHeight + Theme.undoPadding * 2
        radius: Theme.undoRadius
        color: Theme.ink
        RowLayout {
            id: undoBar
            anchors.fill: parent
            anchors.leftMargin: Theme.undoInset
            anchors.rightMargin: Theme.gap
            anchors.topMargin: Theme.undoPadding
            anchors.bottomMargin: Theme.undoPadding
            spacing: Theme.largeGap
            Impl.IconImage {
                Layout.preferredWidth: Theme.tabIcon
                Layout.preferredHeight: Theme.tabIcon
                source: Theme.assets + "i-trash.svg"
                color: Theme.page
            }
            Text {
                Layout.fillWidth: true
                text: stagingItems.undoMessage
                elide: Text.ElideRight
                color: Theme.page
                font.family: Theme.fontFamily
                font.pixelSize: Theme.bodySize
            }
            ActionButton {
                text: "Undo"
                surface: Theme.clear; foreground: Theme.page; edge: Theme.undoLine
                enabled: stagingItems.ready
                onClicked: stagingItems.undo()
            }
            ActionButton {
                text: "Close"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-close.svg"
                surface: Theme.clear; foreground: Theme.page; edge: Theme.clear
                onClicked: stagingItems.dismissUndo()
            }
        }
    }

    OverlayDialog {
        id: saveDialog
        title: "Save to library..."
        readonly property bool currentSelection: stagingItems.canSaveSelection
        modal: true
        standardButtons: Dialog.Cancel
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
