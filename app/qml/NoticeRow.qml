// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

GridLayout {
    id: row
    required property var entry
    property bool detailed: false
    property bool showCount: false
    property int noticeCount: 0
    property bool expanded: false
    property bool undo: false
    property bool actionEnabled: true
    property bool narrow: false
    signal dismissed()
    signal acted()
    signal toggled()
    function focusCount() {
        if (showCount)
            (expanded ? expandedCount : collapsedCount).focusControl()
    }
    columns: narrow ? 2 : 3
    columnSpacing: Theme.zero
    rowSpacing: Theme.zero

    RowLayout {
        id: identity
        Layout.fillWidth: true
        Layout.columnSpan: row.narrow ? 2 : 1
        Layout.leftMargin: Theme.noticeInset
        Layout.rightMargin: row.undo ? Theme.noticeUndoGap : Theme.noticeCopyGap
        Layout.minimumHeight: row.detailed ? Theme.noticeListRow : Theme.noticeTarget
        spacing: Theme.noticeIconGap
        SvgImage {
            visible: !row.undo
            Layout.preferredWidth: Theme.noticeIcon
            Layout.preferredHeight: Theme.noticeIcon
            source: Theme.assets + "i-" + (row.entry.icon ?? "circle-check") + ".svg"
            color: row.entry.severity === 2 ? Theme.noticeError
                : row.entry.severity === 1 ? Theme.noticePartial
                : row.entry.severity === -1 ? Theme.defaultBody : Theme.noticeSuccess
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.hairGap
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.gap
                Text {
                    objectName: "noticeText"
                    Layout.fillWidth: true
                    text: row.entry.text ?? ""
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.railInk
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    visible: (row.entry.occurrences ?? 1) > 1
                    text: "x" + (row.entry.occurrences ?? 1)
                    color: Theme.noticeMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.noticeDetailSize
                }
            }
            Text {
                Layout.fillWidth: true
                visible: row.detailed && (row.entry.detail ?? "") !== ""
                text: row.entry.detail ?? ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Theme.noticeMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.noticeDetailSize
            }
        }
    }
    Item { visible: row.narrow; Layout.fillWidth: true }
    RowLayout {
        id: controls
        Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
        spacing: row.undo ? Theme.noticeUndoGap : Theme.hairGap
        ActionButton {
            objectName: row.undo ? "noticeUndo" : "noticeShowFiles"
            visible: row.undo || (row.entry.action ?? "") !== ""
            text: row.undo ? "Undo deletion" : (row.entry.actionText ?? "Show files")
            glyph: Theme.assets + (row.undo ? "i-notice-arrow-back-up.svg"
                : row.entry.action === "set-clock" ? "i-clock-check.svg" : "i-list-search.svg")
            enabled: row.actionEnabled
            implicitHeight: Theme.noticeTarget
            icon.width: row.undo ? Theme.noticeActionIcon : Theme.noticeInspectIcon
            icon.height: row.undo ? Theme.noticeActionIcon : Theme.noticeInspectIcon
            quiet: true
            edge: Theme.clear
            foreground: Theme.defaultBody
            onClicked: row.acted()
        }
        NoticeCount {
            id: expandedCount
            visible: row.showCount && row.expanded
            count: row.noticeCount
            expanded: row.expanded
            onClicked: row.toggled()
        }
        ActionButton {
            objectName: "noticeDismiss"
            visible: !row.undo
            text: row.entry.dismissText ?? "Dismiss"
            glyph: Theme.assets + "i-notice-x.svg"
            implicitHeight: Theme.noticeTarget
            icon.width: Theme.noticeActionIcon
            icon.height: Theme.noticeActionIcon
            quiet: true
            edge: Theme.clear
            foreground: Theme.noticeMuted
            onClicked: row.dismissed()
        }
        NoticeCount {
            id: collapsedCount
            visible: row.showCount && !row.expanded
            count: row.noticeCount
            severityIcon: row.undo ? (row.entry.icon ?? "") : ""
            severity: row.entry.severity ?? 0
            onClicked: row.toggled()
        }
    }
}
