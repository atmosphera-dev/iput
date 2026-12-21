// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

FocusScope {
    id: notices
    objectName: "operationNotices"
    required property NoticeModel modelSource
    required property real maximumBodyHeight
    readonly property real collapsedHeight: collapsed.implicitHeight + 2 * Theme.gap
    readonly property bool hasUndo: modelSource.undoMessage !== ""
    property Item previousFocus
    visible: modelSource.count > 0 || hasUndo
    implicitWidth: Math.min(Theme.noticeMaximumWidth, collapsed.implicitWidth + 2 * Theme.gap)
    implicitHeight: surface.height
    height: implicitHeight
    HoverHandler { id: hover }
    Binding {
        target: notices.modelSource
        property: "interacting"
        delayed: true
        value: notices.visible && (hover.hovered || notices.activeFocus)
    }
    Connections {
        target: notices.modelSource
        function onAnnounced(text: string) { notices.Accessible.announce(text, Accessible.Polite) }
        function onChanged() {
            if (!notices.visible && notices.activeFocus) {
                notices.focus = false
                notices.previousFocus?.forceActiveFocus(Qt.OtherFocusReason)
            }
        }
    }
    function toggle() {
        if (!modelSource.expanded)
            previousFocus = Window.window?.activeFocusItem ?? null
        modelSource.expanded = !modelSource.expanded
        if (modelSource.expanded)
            expandedList.open()
    }
    Rectangle {
        id: surface
        width: parent.width
        height: notices.collapsedHeight
        radius: Theme.buttonRadius
        color: Theme.noticeSurface
        border.width: Theme.dark ? Theme.ruleWidth : 0
        border.color: Theme.noticeEdge
        visible: !notices.modelSource.expanded
        NoticeRow {
            id: collapsed
            narrow: notices.parent.width < Theme.noticeNarrow
            anchors.fill: parent
            anchors.margins: Theme.gap
            entry: notices.hasUndo ? Object.assign({}, notices.modelSource.current,
                {text: notices.modelSource.undoMessage}) : notices.modelSource.current
            undo: notices.hasUndo
            actionEnabled: !undo || notices.modelSource.undoEnabled
            showCount: notices.hasUndo ? notices.modelSource.count > 0 : notices.modelSource.count > 1
            noticeCount: notices.modelSource.count
            onDismissed: notices.modelSource.dismiss(entry.noticeId)
            onActed: undo ? notices.modelSource.undo() : notices.modelSource.requestAction(entry.noticeId)
            onToggled: notices.toggle()
        }
    }
    Popup {
        id: expandedList
        objectName: "noticeList"
        parent: notices
        x: (notices.width - width) / 2
        y: notices.height - height
        width: Math.min(Theme.noticeExpandedWidth, notices.parent.width - 2 * Theme.gap)
        height: Math.min(implicitHeight, notices.maximumBodyHeight)
        implicitHeight: list.contentHeight + 2 * padding
        padding: Theme.gap
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: {
            notices.modelSource.expanded = false
            if (notices.visible)
                collapsed.focusCount()
            else
                notices.previousFocus?.forceActiveFocus(Qt.OtherFocusReason)
        }
        Connections {
            target: notices.modelSource
            function onChanged() {
                if (!notices.modelSource.expanded)
                    expandedList.close()
            }
        }
        background: Rectangle {
            radius: Theme.buttonRadius
            color: Theme.noticeSurface
            border.width: Theme.dark ? Theme.ruleWidth : 0
            border.color: Theme.noticeEdge
        }
        contentItem: ListView {
            id: list
            clip: true
            model: notices.modelSource
            implicitHeight: contentHeight
            ScrollBar.vertical: AppScrollBar {}
            delegate: NoticeRow {
                required property int index
                width: list.width
                narrow: list.width < Theme.noticeNarrow
                detailed: true
                expanded: true
                showCount: index === 0
                noticeCount: notices.modelSource.count
                onDismissed: notices.modelSource.dismiss(entry.noticeId)
                onActed: notices.modelSource.requestAction(entry.noticeId)
                onToggled: expandedList.close()
            }
        }
    }
}
