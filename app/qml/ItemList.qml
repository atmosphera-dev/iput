// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: browser
    required property BrowserModel items
    required property PreviewPlayer preview
    property string summaryRight: items.device?.connectionState === "syncing" ? "" : items.device?.planSummary ?? ""
    property alias footerActions: footer.actions
    property alias notices: noticeStack.data
    spacing: Theme.zero

    Connections {
        target: browser.items
        function onRevealPreview(index: int) {
            view.positionViewAtIndex(index, ListView.Contain)
        }
    }

    RowLayout {
        visible: !browser.items.library && browser.items.canBack
        Layout.fillWidth: true
        Layout.margins: Theme.rowPadding
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        spacing: Theme.gap
        ActionButton {
            text: "Back"
            glyph: Theme.assets + "i-arrow-left.svg"
            quiet: true
            onClicked: {
                browser.items.back()
                view.forceActiveFocus(Qt.TabFocusReason)
            }
        }
        Text {
            Layout.fillWidth: true
            text: browser.items.pathTitle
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
        Component { id: retryBrowse; ActionButton { text: "Retry"; glyph: Theme.assets + "i-refresh.svg"; onClicked: browser.items.reload() } }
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
                library: browser.items.library
                addText: browser.items.device?.addText ?? ""
                highlighted: view.currentIndex === listRow.index && view.activeFocus
                previewActive: browser.items.previewIndex === listRow.index
                previewPlaying: previewActive && browser.preview.playing
                onPicked: {
                    view.currentIndex = listRow.index
                    view.forceActiveFocus(Qt.MouseFocusReason)
                    browser.items.act(BrowserModel.Open, listRow.index, listRow.rowInfo.id)
                }
                onActionRequested: action => browser.items.act(action, listRow.index, listRow.rowInfo.id)
                onPreviewRequested: {
                    view.currentIndex = listRow.index
                    browser.items.requestPreview(listRow.index, listRow.rowInfo.id)
                }
            }
        }
        Keys.onReturnPressed: (currentItem as ListEntry)?.activate()
        Keys.onEnterPressed: (currentItem as ListEntry)?.activate()
        Keys.onSpacePressed: event => event.accepted = browser.items.toggleAudioPreview()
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
        }
    }
    ListFooterBar {
        id: footer
        Layout.fillWidth: true
        summary: browser.items.summary
        summaryRight: browser.summaryRight
        leadingContent: browser.items.audioPreviewActive ? audioPreview : null
        surface: leadingContent ? Theme.previewBand : Theme.page
    }
    VideoPreviewDialog {
        active: browser.items.videoPreviewActive
        player: browser.preview
        badgeDetails: browser.items.previewBadgeDetails
        actionText: browser.items.previewActionText
        actionGlyph: Theme.assets + (browser.items.library ? "i-plus.svg" : "i-pencil.svg")
        onDismissed: browser.items.closeVideoPreview()
        onContextRequested: browser.items.activatePreviewAction()
    }
}
