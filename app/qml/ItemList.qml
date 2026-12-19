// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: browser
    required property ItemView items
    required property MediaPreviewPlayer preview
    property color accent: Theme.sky
    property string summaryRight: items.plan
    property alias footerActions: footer.actions
    property alias notices: noticeStack.data
    property alias beforeFooter: footerStack.data
    signal saveRequested(string itemId)
    signal editRequested(string itemId)
    spacing: Theme.zero

    property var previewSelection: null
    readonly property bool ownsPreview: previewSelection !== null
        && preview.source === previewSelection.path
    readonly property int previewIndex: previewSelection === null ? -1
        : items.rows.findIndex(row => row.id === previewSelection.id && row.canPreview === true
                               && row.previewPath === previewSelection.path)
    readonly property var previewEntry: previewIndex >= 0 ? items.rows[previewIndex] : null
    readonly property bool showPreview: visible && ownsPreview && previewEntry !== null

    function requestPreview(index: int, id: string) {
        const entry = items.rows[index]
        if (!items.ready || entry?.id !== id || entry.canPreview !== true)
            return
        if (ownsPreview && previewSelection.id === id && previewSelection.path === entry.previewPath) {
            preview.togglePlayPause()
            return
        }
        previewSelection = { id: id, path: entry.previewPath }
        preview.open(entry.previewPath, entry.title ?? "", entry.subtitle ?? "",
                     entry.videoResolution ?? "", entry.durationMs ?? 0, entry.sizeText ?? "",
                     entry.needsInfoLabel ?? "", entry.kind === "music-video")
    }

    function stopInvalidPreview() {
        if (ownsPreview && (!visible || previewEntry === null))
            preview.stop()
    }

    // Stop outside the rows/selection binding update: stop() synchronously clears the source.
    onPreviewEntryChanged: Qt.callLater(browser.stopInvalidPreview)
    onVisibleChanged: Qt.callLater(browser.stopInvalidPreview)
    Connections {
        target: browser.preview
        function onMediaChanged() {
            // Read the source, not the derived binding that also reacts to this signal.
            if (browser.previewSelection?.path !== browser.preview.source)
                browser.previewSelection = null
        }
        function onPlaybackEnded() {
            if (!browser.preview.autoplay || !browser.showPreview || !browser.items.ready)
                return
            const rows = browser.items.rows
            const next = browser.preview.nextPlayableIndex(
                rows.map(row => row.canPreview === true && row.available !== false), browser.previewIndex)
            if (next >= 0) {
                browser.requestPreview(next, rows[next].id)
                view.positionViewAtIndex(next, ListView.Contain)
            }
        }
    }

    RowLayout {
        visible: browser.items.group !== null
        Layout.fillWidth: true
        Layout.margins: Theme.rowPadding
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        spacing: Theme.gap
        ActionButton {
            text: "Back"
            quiet: true
            onClicked: {
                browser.items.back()
                view.forceActiveFocus(Qt.TabFocusReason)
            }
        }
        Text {
            Layout.fillWidth: true
            text: browser.items.groupTitle
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.ink
            font.family: Theme.fontFamily
            font.pixelSize: Theme.statusSize
            font.bold: true
        }
    }
    EmptyState {
        Layout.fillWidth: true
        visible: title !== "" || description !== ""
        title: browser.items.readError
        description: title === "" && browser.items.loaded && !browser.items.hasRows
                     ? "Nothing here yet." : ""
    }
    ListView {
        id: view
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.leftMargin: Theme.listInset
        Layout.rightMargin: Theme.listInset
        clip: true
        model: browser.items.rows
        activeFocusOnTab: count > 0
        keyNavigationEnabled: true
        ScrollBar.vertical: AppScrollBar {}
        delegate: ListEntry {}
        component ListEntry: ColumnLayout {
            id: listRow
            required property var modelData
            required property int index
            width: view.width
            spacing: Theme.zero

            function activate() { itemRow.activate() }

            Rectangle {
                visible: listRow.index > Theme.zero
                Layout.fillWidth: true
                implicitHeight: Theme.ruleWidth
                color: Theme.rule
            }
            ItemRow {
                id: itemRow
                Layout.fillWidth: true
                entry: listRow.modelData
                accent: browser.accent
                library: browser.items.library
                addText: browser.items.device?.addText ?? ""
                highlighted: view.currentIndex === listRow.index && (view.activeFocus || view.selected)
                previewActive: browser.showPreview && browser.previewSelection.id === listRow.modelData.id
                previewPlaying: previewActive && browser.preview.playing
                hasTarget: browser.items.ready && (browser.items.device?.ready ?? false)
                hasDestination: browser.items.hasDestination
                opensGroup: browser.items.isGroup(listRow.modelData)
                onPicked: {
                    view.currentIndex = listRow.index
                    view.selected = true
                    view.forceActiveFocus(Qt.MouseFocusReason)
                    browser.items.openGroup(listRow.index, listRow.modelData.id)
                }
                onAddRequested: browser.items.add(listRow.index, listRow.modelData.id)
                onRemoveRequested: browser.items.remove(listRow.index, listRow.modelData.id)
                onSaveRequested: itemId => browser.saveRequested(itemId)
                onCleanUpRequested: browser.items.cleanUpItem(listRow.index, listRow.modelData.id)
                onEditRequested: itemId => browser.editRequested(itemId)
                onUndoRequested: browser.items.undoRow(listRow.index, listRow.modelData.id)
                onPreviewRequested: browser.requestPreview(listRow.index, listRow.modelData.id)
            }
        }
        Keys.onReturnPressed: (currentItem as ListEntry)?.activate()
        Keys.onEnterPressed: (currentItem as ListEntry)?.activate()
        Keys.onSpacePressed: event => {
            if (browser.showPreview && !browser.preview.isVideo) {
                browser.preview.togglePlayPause()
                event.accepted = true
            } else {
                event.accepted = false
            }
        }
        property bool selected: false
        onModelChanged: selected = false
    }
    ColumnLayout {
        id: noticeStack
        Layout.fillWidth: true
        Layout.fillHeight: false
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        spacing: Theme.gap
    }
    OperationNotices {
        Layout.fillWidth: true
        modelSource: IputBus.notices
    }
    AudioPreviewBar {
        Layout.fillWidth: true
        visible: browser.showPreview && !browser.preview.isVideo
        player: browser.preview
        artwork: browser.previewEntry?.image ?? ""
    }
    ColumnLayout {
        id: footerStack
        Layout.fillWidth: true
        Layout.fillHeight: false
        spacing: Theme.zero
    }
    ListFooterBar {
        id: footer
        Layout.fillWidth: true
        summary: browser.items.summary
        summaryRight: browser.summaryRight
    }
    VideoPreviewDialog {
        active: browser.showPreview && browser.preview.isVideo
        player: browser.preview
        badgeDetails: browser.previewEntry?.needsInfoReason ?? ""
        actionText: !browser.items.device?.ready ? ""
            : browser.items.library ? (browser.previewEntry?.add ? browser.items.device.addText : "")
                : browser.previewEntry?.editLabel ?? ""
        actionGlyph: Theme.assets + (browser.items.library ? "i-plus.svg" : "i-pencil.svg")
        onContextRequested: {
            const id = browser.previewSelection?.id ?? ""
            const index = browser.previewIndex
            if (index < 0 || !browser.items.ready)
                return
            browser.preview.stop()
            if (browser.items.library)
                browser.items.add(index, id)
            else
                browser.editRequested(id)
        }
    }
}
