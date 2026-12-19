// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: browser
    required property BrowserModel items
    required property MediaPreviewPlayer preview
    property color accent: Theme.sky
    property string summaryRight: items.device?.connectionState === "syncing" ? "" : items.device?.planSummary ?? ""
    property alias footerActions: footer.actions
    property alias notices: noticeStack.data
    spacing: Theme.zero

    property var previewSelection: null
    readonly property bool ownsPreview: previewSelection !== null
        && preview.source === previewSelection.path
    readonly property int previewIndex: previewSelection === null ? -1
        : items.previewRows.findIndex(row => row.id === previewSelection.id && row.canPreview === true
                               && row.previewPath === previewSelection.path)
    readonly property var previewEntry: previewIndex >= 0 ? items.previewRows[previewIndex] : null
    readonly property bool showPreview: visible && ownsPreview && previewEntry !== null

    function requestPreview(index: int, id: string) {
        const entry = items.previewRows[index]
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
            const rows = browser.items.previewRows
            const next = browser.preview.nextPlayableIndex(
                rows.map(row => row.canPreview === true && row.available !== false), browser.previewIndex)
            if (next >= 0) {
                browser.requestPreview(next, rows[next].id)
                view.positionViewAtIndex(next, ListView.Contain)
            }
        }
    }

    RowLayout {
        visible: browser.items.inGroup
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
        description: browser.items.empty ? "Nothing here yet." : ""
        action: title !== "" ? retryBrowse : null
        Component { id: retryBrowse; ActionButton { text: "Retry"; onClicked: browser.items.reload() } }
    }
    BrowserListView {
        id: view
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.leftMargin: Theme.listInset
        Layout.rightMargin: Theme.listInset
        clip: true
        browserModel: browser.items
        activeFocusOnTab: count > 0
        keyNavigationEnabled: true
        ScrollBar.vertical: AppScrollBar {}
        delegate: ListEntry {}
        component ListEntry: ColumnLayout {
            id: listRow
            required property browserRow rowInfo
            required property browserActions rowActions
            required property int index
            width: view.width
            spacing: Theme.zero

            function activate() {
                itemRow.activate(browser.items.keyboardAction(listRow.index, listRow.rowInfo.id, itemRow.reveal))
            }

            Rectangle {
                visible: listRow.index > Theme.zero
                Layout.fillWidth: true
                implicitHeight: Theme.ruleWidth
                color: Theme.rule
            }
            ItemRow {
                id: itemRow
                Layout.fillWidth: true
                entry: listRow.rowInfo
                actions: listRow.rowActions
                accent: browser.accent
                library: browser.items.library
                addText: browser.items.device?.addText ?? ""
                highlighted: view.currentIndex === listRow.index && view.activeFocus
                previewActive: browser.showPreview && browser.previewSelection.id === listRow.rowInfo.id
                previewPlaying: previewActive && browser.preview.playing
                onPicked: {
                    view.currentIndex = listRow.index
                    view.forceActiveFocus(Qt.MouseFocusReason)
                    browser.items.act(BrowserModel.Open, listRow.index, listRow.rowInfo.id)
                }
                onActionRequested: action => browser.items.act(action, listRow.index, listRow.rowInfo.id)
                onPreviewRequested: {
                    view.currentIndex = listRow.index
                    browser.requestPreview(listRow.index, listRow.rowInfo.id)
                }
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
    }
    ColumnLayout {
        id: noticeStack
        Layout.fillWidth: true
        Layout.fillHeight: false
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        spacing: Theme.gap
    }
    Component {
        id: audioPreview
        AudioPreviewBar {
            player: browser.preview
            artwork: browser.previewEntry?.image ?? ""
        }
    }
    ListFooterBar {
        id: footer
        Layout.fillWidth: true
        summary: browser.items.summary
        summaryRight: browser.summaryRight
        leadingContent: browser.showPreview && !browser.preview.isVideo ? audioPreview : null
        surface: leadingContent ? Theme.previewBand : Theme.page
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
            browser.items.previewAction(index, id)
        }
    }
}
