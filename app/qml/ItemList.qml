// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: browser
    required property ItemView items
    property color accent: Theme.sky
    property string summaryRight: items.plan
    signal saveRequested(string itemId)
    signal editRequested(string itemId)
    spacing: Theme.zero

    RowLayout {
        visible: browser.items.group !== null
        Layout.fillWidth: true
        Layout.margins: Theme.rowPadding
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
    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.rowPadding
        Layout.rightMargin: Theme.rowPadding
        Layout.topMargin: Theme.buttonPadding
        Layout.bottomMargin: Theme.summaryBottom
        spacing: Theme.largeGap
        Text {
            Layout.fillWidth: true
            text: browser.items.summary
            elide: Text.ElideRight
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
        Text {
            Layout.maximumWidth: implicitWidth
            text: browser.summaryRight
            elide: Text.ElideRight
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
        RowLayout {
            visible: browser.items.needsInfoCount > Theme.zero
            spacing: Theme.smallGap
            Text {
                text: "Needs info:"
                color: Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.labelSize
            }
            Text {
                text: browser.items.needsInfoCount
                color: Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.labelSize
            }
        }
        ActionButton {
            text: browser.items.categoryCleanUpLabel
            visible: text !== ""
            quiet: true
            enabled: browser.items.device?.canCleanUp ?? false
            onClicked: browser.items.cleanUpCategory()
        }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
    Text {
        Layout.leftMargin: Theme.rowPadding
        visible: text !== ""
        text: browser.items.readError
        color: Theme.ink
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
    }
    Text {
        Layout.leftMargin: Theme.rowPadding
        visible: browser.items.loaded && !browser.items.hasRows
        text: "Nothing here yet."
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
    }
    ListView {
        id: view
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        model: browser.items.rows
        activeFocusOnTab: count > 0
        keyNavigationEnabled: true
        ScrollBar.vertical: ScrollBar {}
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
                highlighted: view.activeFocus && view.currentIndex === listRow.index
                hasTarget: browser.items.ready && (browser.items.device?.ready ?? false)
                hasDestination: browser.items.hasDestination
                opensGroup: browser.items.isGroup(listRow.modelData)
                onPicked: {
                    view.currentIndex = listRow.index
                    view.forceActiveFocus(Qt.MouseFocusReason)
                    browser.items.openGroup(listRow.index, listRow.modelData.id)
                }
                onAddRequested: browser.items.add(listRow.index, listRow.modelData.id)
                onRemoveRequested: browser.items.remove(listRow.index, listRow.modelData.id)
                onSaveRequested: itemId => browser.saveRequested(itemId)
                onCleanUpRequested: browser.items.cleanUpItem(listRow.index, listRow.modelData.id)
                onEditRequested: itemId => browser.editRequested(itemId)
            }
        }
        Keys.onReturnPressed: (currentItem as ListEntry)?.activate()
        Keys.onEnterPressed: (currentItem as ListEntry)?.activate()
    }
}
