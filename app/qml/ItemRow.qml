// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

FocusScope {
    id: row
    required property var entry
    required property color accent
    required property bool highlighted
    property bool hasTarget: true
    property bool hasDestination: true
    property bool library: false
    property bool opensGroup: false
    property bool previewActive: false
    property bool previewPlaying: false
    property string addText
    signal picked()
    signal addRequested()
    signal removeRequested()
    signal saveRequested(string itemId)
    signal cleanUpRequested()
    signal editRequested(string itemId)
    signal undoRequested()
    signal previewRequested()
    implicitHeight: layout.implicitHeight
    readonly property bool reveal: hover.hovered || highlighted || activeFocus
    readonly property bool showDeviceActions: !library && reveal
    readonly property bool showNeedsInfo: !library && entry.needsInfo === true
    readonly property bool showSubtitle: (entry.subtitle ?? "") !== ""

    component PlainText: Text { textFormat: Text.PlainText }

    function activate() {
        if (opensGroup)
            picked()
        else if (addButton.visible && addButton.enabled)
            addButton.click()
        else if (undoButton.visible && undoButton.enabled)
            undoButton.forceActiveFocus(Qt.TabFocusReason)
        else if (editButton.visible && editButton.enabled)
            editButton.forceActiveFocus(Qt.TabFocusReason)
        else if (saveButton.visible && saveButton.enabled)
            saveButton.forceActiveFocus(Qt.TabFocusReason)
        else if (removeButton.visible)
            removeButton.forceActiveFocus(Qt.TabFocusReason)
    }

    HoverHandler { id: hover }
    MouseArea {
        anchors.fill: parent
        cursorShape: row.opensGroup ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: row.picked()
    }
    Rectangle {
        anchors.fill: parent
        color: row.previewPlaying ? Theme.previewHighlight : Theme.hover
        radius: Theme.rowRadius
        visible: hover.hovered || row.previewPlaying
    }
    Rectangle {
        anchors.fill: parent
        color: Theme.clear
        border.color: Theme.accentRing
        border.width: Theme.outlineWidth
        radius: Theme.rowRadius
        visible: row.highlighted || row.activeFocus
    }
    Rectangle {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Theme.tabBar
        color: Theme.orange
        radius: width / 2
        visible: row.previewActive
    }
    RowLayout {
        id: layout
        anchors.fill: parent
        spacing: Theme.rowGap

        ArtworkTile {
            Layout.leftMargin: Theme.rowPadding
            Layout.topMargin: Theme.gap
            Layout.bottomMargin: Theme.gap
            video: row.entry.video
            source: row.entry.image
            canPreview: row.entry.canPreview === true
            showPreview: row.reveal || row.previewActive
            playing: row.previewPlaying
            onPreviewRequested: row.previewRequested()
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: Theme.hairGap
            PlainText {
                Layout.fillWidth: true
                text: row.entry.title
                elide: Text.ElideRight
                color: row.entry.state === "will-be-removed" ? Theme.muted : Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.bodySize
                font.bold: true
                font.strikeout: row.entry.state === "will-be-removed"
            }
            RowLayout {
                visible: row.showNeedsInfo || row.showSubtitle
                Layout.fillWidth: true
                Layout.maximumWidth: implicitWidth
                Layout.minimumHeight: Theme.rowSubtitleHeight
                spacing: Theme.gap
                PlainText {
                    Layout.fillWidth: true
                    text: row.entry.subtitle ?? ""
                    visible: row.showSubtitle
                    elide: Text.ElideRight
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.labelSize
                }
                MetadataBadge {
                    visible: row.showNeedsInfo
                    text: row.entry.needsInfoLabel ?? ""
                    details: row.entry.needsInfoReason ?? ""
                }
            }
        }
        RowLayout {
            spacing: Theme.gap
            visible: row.showDeviceActions && (row.entry.canCleanUp || row.entry.canEdit
                || row.entry.save || row.entry.remove)
            ActionButton {
                visible: row.entry.canCleanUp === true
                enabled: row.hasTarget
                text: row.entry.cleanUpLabel ?? ""
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-wand.svg"
                quiet: true
                onClicked: row.cleanUpRequested()
            }
            ActionButton {
                id: editButton
                visible: row.entry.canEdit === true
                enabled: row.hasTarget
                text: row.entry.editLabel ?? ""
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-pencil.svg"
                quiet: true
                onClicked: row.editRequested(row.entry.id)
            }
            ActionButton {
                id: saveButton
                visible: row.entry.save
                enabled: row.hasTarget && row.hasDestination
                text: "Save to library..."
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-folder-down.svg"
                onClicked: row.saveRequested(row.entry.id)
            }
            Rectangle {
                visible: removeButton.visible && (editButton.visible || saveButton.visible || row.entry.canCleanUp)
                implicitWidth: Theme.ruleWidth
                implicitHeight: Theme.markerIcon
                color: Theme.ruleStrong
            }
            ActionButton {
                id: removeButton
                visible: row.entry.remove
                enabled: row.hasTarget
                text: "Remove"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-trash.svg"
                quiet: true
                onClicked: row.removeRequested()
            }
        }
        PlainText {
            Layout.preferredWidth: Theme.measureWidth
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            text: row.entry.countText || row.entry.durationText
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignRight
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
        RowLayout {
            Layout.preferredWidth: Theme.rowStatusWidth
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            Layout.rightMargin: row.library ? Theme.zero : Theme.rowPadding
            spacing: Theme.gap
            Item { Layout.fillWidth: true }
            ActionButton {
                id: addButton
                Layout.fillWidth: true
                Layout.maximumWidth: implicitWidth
                visible: row.library && row.hasTarget && row.entry.add
                enabled: visible
                text: row.addText
                onClicked: row.addRequested()
            }
            Rectangle {
                visible: row.entry.marker !== ""
                Layout.fillWidth: row.entry.progress >= Theme.zero
                Layout.preferredWidth: implicitWidth
                Layout.maximumWidth: Theme.rowStatusWidth
                implicitWidth: marker.implicitWidth + Theme.rowPadding * 2
                implicitHeight: Theme.markerHeight
                radius: Theme.markerRadius
                color: row.entry.state === "will-be-added" ? Qt.alpha(row.accent, Theme.accentTintOpacity) : Theme.clear
                border.width: row.entry.state === "will-be-removed" || row.entry.state === "not-in-library" ? Theme.ruleWidth : Theme.zero
                border.color: Theme.ruleStrong
                RowLayout {
                    id: marker
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.margins: Theme.rowPadding
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.gap
                    Impl.IconImage {
                        Layout.preferredWidth: Theme.markerIcon
                        Layout.preferredHeight: Theme.markerIcon
                        source: row.entry.markerIcon ? Theme.assets + "i-" + row.entry.markerIcon + ".svg" : ""
                        color: Theme.muted
                    }
                    Text {
                        Layout.fillWidth: true
                        text: row.entry.marker
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: Theme.ink
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.labelSize
                    }
                    ProgressLine {
                        Layout.preferredWidth: Theme.measureWidth
                        fraction: row.entry.progress
                        accent: row.accent
                    }
                }
            }
            ActionButton {
                id: undoButton
                visible: !row.library && row.entry.canUndo === true
                enabled: row.hasTarget
                quiet: true
                text: row.entry.undoLabel ?? ""
                onClicked: row.undoRequested()
            }
            PlainText {
                visible: !row.library && row.entry.showSize
                text: row.entry.sizeText
                horizontalAlignment: Text.AlignRight
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.labelSize
            }
        }
        PlainText {
            visible: row.library
            Layout.preferredWidth: Theme.sizeMeasure
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            Layout.rightMargin: Theme.rowPadding
            horizontalAlignment: Text.AlignRight
            text: row.entry.showSize ? row.entry.sizeText : ""
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
    }
}
