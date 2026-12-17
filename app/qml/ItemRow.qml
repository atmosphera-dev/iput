// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

Item {
    id: row
    required property var entry
    required property color accent
    required property bool highlighted
    property bool hasTarget: true
    property bool hasDestination: true
    property bool library: false
    property bool lightAccentText: false
    property bool opensGroup: false
    property string addText
    signal picked()
    signal addRequested()
    signal removeRequested()
    signal saveRequested(string itemId)
    signal cleanUpRequested()
    signal editRequested(string itemId)
    implicitHeight: layout.implicitHeight
    readonly property bool reveal: hover.hovered || highlighted || activeFocus
    readonly property bool showDeviceActions: !library && reveal
    readonly property bool showNeedsInfo: !library && entry.needsInfo === true
    readonly property bool showSubtitle: (entry.subtitle ?? "") !== ""
    readonly property int actionSlotWidth: entry.video ? Theme.videoSlot : Theme.groupSlot
    readonly property color onAccent: accent === Theme.sky ? Theme.skyInk
        : lightAccentText ? Theme.accentLightInk : Theme.accentDarkInk

    function activate() {
        if (opensGroup)
            picked()
        else if (addButton.visible && addButton.enabled)
            addButton.click()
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
        color: Theme.hover
        radius: Theme.rowRadius
        visible: row.reveal
    }
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: Theme.ruleWidth
        color: Theme.rule
        visible: !row.reveal
    }
    RowLayout {
        id: layout
        anchors.fill: parent
        spacing: Theme.rowGap

        Rectangle {
            Layout.leftMargin: Theme.rowPadding
            Layout.topMargin: Theme.gap
            Layout.bottomMargin: Theme.gap
            Layout.preferredWidth: row.entry.video ? Theme.thumbWidth : Theme.coverSize
            Layout.preferredHeight: row.entry.video ? Theme.thumbHeight : Theme.coverSize
            color: Theme.free
            radius: Theme.artRadius
            Image {
                id: art
                anchors.fill: parent
                source: row.entry.image
                fillMode: Image.PreserveAspectCrop
                clip: true
                asynchronous: true
            }
            Impl.IconImage {
                anchors.centerIn: parent
                width: Theme.icon
                height: Theme.icon
                color: Theme.muted
                visible: art.status !== Image.Ready
                source: Theme.assets + (row.entry.video ? "i-film.svg" : "i-disc.svg")
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: Theme.hairGap
            Text {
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
                spacing: Theme.gap
                Label {
                    visible: row.showNeedsInfo
                    text: "Needs info"
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.smallSize
                    leftPadding: Theme.gap
                    rightPadding: leftPadding
                    topPadding: Theme.hairGap
                    bottomPadding: topPadding
                    background: Rectangle {
                        radius: Theme.markerRadius
                        color: Theme.free
                    }
                    Accessible.description: row.entry.needsInfoReason ?? ""
                    HoverHandler { id: needsInfoHover }
                    ToolTip {
                        visible: needsInfoHover.hovered && text !== ""
                        text: row.entry.needsInfoReason ?? ""
                        palette.toolTipBase: Theme.field
                        palette.toolTipText: Theme.ink
                        padding: Theme.gap
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: row.entry.subtitle ?? ""
                    visible: row.showSubtitle
                    elide: Text.ElideRight
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.labelSize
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
                quiet: true
                onClicked: row.cleanUpRequested()
            }
            ActionButton {
                id: editButton
                visible: row.entry.canEdit === true
                enabled: row.hasTarget
                text: row.entry.editLabel ?? ""
                quiet: true
                onClicked: row.editRequested(row.entry.id)
            }
            ActionButton {
                id: saveButton
                visible: row.entry.save
                enabled: row.hasTarget && row.hasDestination
                text: "Save to library..."
                onClicked: row.saveRequested(row.entry.id)
            }
            ActionButton {
                id: removeButton
                visible: row.entry.remove
                enabled: row.hasTarget
                text: "Remove"
                quiet: true
                onClicked: row.removeRequested()
            }
        }
        Text {
            Layout.preferredWidth: row.entry.video ? Theme.videoMeasure : Theme.groupMeasure
            Layout.maximumWidth: Layout.preferredWidth
            text: row.entry.countText || row.entry.durationText
            horizontalAlignment: Text.AlignRight
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
        RowLayout {
            visible: row.library || !row.entry.showSize
            Layout.preferredWidth: row.actionSlotWidth
            Layout.maximumWidth: row.actionSlotWidth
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
                Layout.fillWidth: true
                Layout.maximumWidth: implicitWidth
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
                    Rectangle {
                        Layout.preferredWidth: Theme.tabIcon
                        Layout.preferredHeight: Theme.tabIcon
                        radius: Theme.markerRadius
                        color: row.entry.markerIcon === "plus" ? row.accent
                            : row.entry.markerIcon === "minus" ? Theme.muted : Theme.clear
                        border.width: row.entry.markerIcon === "check" ? Theme.ruleWidth : Theme.zero
                        border.color: row.accent
                        Impl.IconImage {
                            anchors.centerIn: parent
                            width: Theme.markerGlyph
                            height: Theme.markerGlyph
                            source: row.entry.markerIcon ? Theme.assets + "i-" + row.entry.markerIcon + ".svg" : ""
                            color: row.entry.markerIcon === "plus" ? row.onAccent
                                : row.entry.markerIcon === "minus" ? Theme.page : Theme.muted
                        }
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
                    ProgressLine { fraction: row.entry.progress; accent: row.accent }
                }
            }
        }
        Text {
            visible: row.library || row.entry.showSize
            Layout.preferredWidth: row.library ? Theme.sizeMeasure : row.actionSlotWidth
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
