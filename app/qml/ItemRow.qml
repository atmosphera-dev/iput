// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

FocusScope {
    id: row
    required property browserRow entry
    required property browserActions actions
    required property bool highlighted
    property bool library: false
    property bool showPlays: true
    property bool previewActive: false
    property bool previewPlaying: false
    property string addText
    signal picked()
    signal actionRequested(int action)
    signal previewRequested()
    implicitHeight: layout.implicitHeight
    readonly property bool reveal: hover.hovered || highlighted || activeFocus
    readonly property bool showNeedsInfo: !library && entry.needsInfo === true
    readonly property bool fileMissing: library && entry.fileMissing
    readonly property bool noArtwork: library && entry.noArtwork

    component PlainText: Text { textFormat: Text.PlainText }

    function activate(action: int) {
        switch (action) {
        case BrowserModel.Open: picked(); break
        case BrowserModel.Add: addButton.click(); break
        case BrowserModel.Undo: undoButton.forceActiveFocus(Qt.TabFocusReason); break
        case BrowserModel.Edit: (library ? libraryEditButton : editButton).forceActiveFocus(Qt.TabFocusReason); break
        case BrowserModel.Save: saveButton.forceActiveFocus(Qt.TabFocusReason); break
        case BrowserModel.Remove: (library ? libraryRemoveButton : removeButton).forceActiveFocus(Qt.TabFocusReason); break
        }
    }

    HoverHandler { id: hover }
    MouseArea {
        anchors.fill: parent
        cursorShape: row.actions.opensGroup ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: row.picked()
    }
    Rectangle {
        anchors.fill: parent
        color: row.library && row.reveal ? AccentColors.tint(row.palette.highlight, Theme.libraryRowTintOpacity)
            : row.previewPlaying ? AccentColors.tint(row.palette.highlight, Theme.playingTintOpacity) : Theme.hover
        radius: Theme.rowRadius
        visible: (row.library ? row.reveal : hover.hovered) || row.previewPlaying
    }
    Rectangle {
        anchors.fill: parent
        color: Theme.clear
        border.color: AccentColors.mark(row.palette.highlight, Theme.page)
        border.width: Theme.outlineWidth
        radius: Theme.rowRadius
        visible: row.highlighted || row.activeFocus
    }
    Rectangle {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Theme.tabBar
        color: AccentColors.mark(row.palette.highlight, Theme.page)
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
            placeholderGlyph: row.fileMissing ? "file-off" : row.noArtwork ? "photo-off" : video ? "film" : "vinyl"
            placeholderInk: row.fileMissing ? Theme.dangerInk : Theme.muted
            missing: row.fileMissing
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
                visible: row.showNeedsInfo || subtitle.text !== "" || row.fileMissing || row.noArtwork
                         || (row.reveal && pathText.text !== "")
                Layout.fillWidth: true
                Layout.minimumHeight: Theme.rowSubtitleHeight
                spacing: Theme.gap
                PlainText {
                    id: subtitle
                    objectName: "rowSubtitle"
                    Layout.fillWidth: true
                    // Layouts snap widths to whole pixels; a fractional width would elide text that fits.
                    Layout.preferredWidth: Math.ceil(implicitWidth)
                    text: row.entry.subtitle ?? ""
                    visible: text !== ""
                    elide: Text.ElideRight
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.labelSize
                }
                PlainText {
                    id: sourceMarker
                    text: row.fileMissing ? row.entry.marker : row.noArtwork ? "No artwork" : ""
                    visible: text !== ""
                    color: row.fileMissing ? Theme.dangerInk : Theme.muted
                    font: subtitle.font
                }
                LibraryPath {
                    id: pathText
                    objectName: "libraryRowPath"
                    // The subtitle comes first; the path keeps its minimum and takes what is left.
                    // Relative to its library folder and middle-elided, so the folder and the file
                    // name stay visible; the full path is in the tooltip and accessible name.
                    Layout.fillWidth: true
                    Layout.minimumWidth: Theme.libraryRowPathMinimum
                    Layout.preferredWidth: Theme.libraryRowPathMinimum
                    text: row.library ? row.entry.libraryPath : ""
                    visible: row.reveal && text !== ""
                    font: subtitle.font
                    absolutePath: row.entry.path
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
            visible: !row.library && row.reveal && row.actions.showDeviceActions
            FixButton {
                visible: row.actions.cleanUpVisible
                enabled: row.actions.cleanUpEnabled
                label: row.entry.cleanUpLabel ?? ""
                busy: row.actions.fixing
                tooltip: row.actions.cleanUpReason || text
                Accessible.description: row.actions.cleanUpReason
                onClicked: row.actionRequested(BrowserModel.CleanUp)
            }
            ActionButton {
                objectName: "addToPlaylist"
                visible: row.actions.playlistAdd
                text: "Add to playlist"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-playlist-add.svg"
                quiet: true
                onClicked: row.actionRequested(BrowserModel.AddToPlaylist)
            }
            ActionButton {
                id: editButton
                visible: row.actions.editVisible
                enabled: row.actions.editEnabled
                objectName: "editStagedItem"
                text: row.entry.kind === "playlist" ? "Edit playlist" : row.entry.editLabel ?? ""
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-pencil.svg"
                quiet: true
                onClicked: row.actionRequested(BrowserModel.Edit)
            }
            ActionButton {
                id: saveButton
                visible: row.actions.saveVisible
                enabled: row.actions.saveEnabled
                text: "Save to library..."
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-folder-down.svg"
                onClicked: row.actionRequested(BrowserModel.Save)
            }
            Rectangle {
                visible: removeButton.visible && (editButton.visible || saveButton.visible || row.actions.cleanUpVisible)
                implicitWidth: Theme.ruleWidth
                implicitHeight: Theme.markerIcon
                color: Theme.ruleStrong
            }
            ActionButton {
                id: removeButton
                visible: row.actions.removeVisible
                enabled: row.actions.removeEnabled
                objectName: "removeStagedItem"
                text: row.entry.kind === "playlist" ? "Delete playlist only" : "Remove"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + "i-trash.svg"
                quiet: true
                onClicked: row.actionRequested(BrowserModel.Remove)
            }
        }
        PlaysLane {
            visible: row.showPlays
            plays: row.entry.playsText
            detail: row.entry.playsDetail
            fontSize: Theme.labelSize
        }
        PlainText {
            objectName: "rowDuration"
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
        Item {
            visible: row.library
            Layout.minimumWidth: Theme.libraryRowActionsWidth
            Layout.maximumWidth: Theme.libraryRowActionsWidth
            implicitHeight: Theme.buttonHeight
            RowLayout {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.hairGap
                visible: row.reveal
                ActionButton {
                    id: libraryEditButton
                    visible: row.actions.editVisible
                    enabled: row.actions.editEnabled
                    text: "Edit"
                    glyph: Theme.assets + "i-pencil.svg"
                    quiet: true
                    edge: Theme.clear
                    onClicked: row.actionRequested(BrowserModel.Edit)
                }
                FixButton {
                    visible: row.actions.cleanUpVisible
                    enabled: row.actions.cleanUpEnabled
                    label: "Fix metadata"
                    busy: row.actions.fixing
                    tooltip: row.actions.cleanUpReason || text
                    Accessible.description: row.actions.cleanUpReason
                    edge: Theme.clear
                    onClicked: row.actionRequested(BrowserModel.CleanUp)
                }
                ActionButton {
                    id: libraryRemoveButton
                    visible: row.actions.removeVisible
                    enabled: row.actions.removeEnabled
                    text: "Remove from library"
                    glyph: Theme.assets + "i-circle-minus.svg"
                    quiet: true
                    edge: Theme.clear
                    onClicked: row.actionRequested(BrowserModel.Remove)
                }
                ActionButton {
                    visible: row.actions.trashVisible
                    enabled: row.actions.trashEnabled
                    text: "Delete from disk"
                    glyph: Theme.assets + "i-trash.svg"
                    foreground: Theme.dangerInk
                    quiet: true
                    edge: Theme.clear
                    onClicked: row.actionRequested(BrowserModel.Trash)
                }
            }
        }
        RowLayout {
            Layout.preferredWidth: row.library ? Theme.libraryRowStatusWidth : Theme.rowStatusWidth
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            Layout.rightMargin: row.library ? Theme.zero : Theme.rowPadding
            spacing: Theme.gap
            Item { Layout.fillWidth: true }
            ActionButton {
                id: addButton
                Layout.fillWidth: true
                Layout.maximumWidth: Math.ceil(implicitWidth)
                Layout.alignment: Qt.AlignHCenter
                visible: row.actions.addVisible
                enabled: row.actions.addEnabled
                text: row.addText
                glyph: Theme.assets + "i-plus.svg"
                onClicked: row.actionRequested(BrowserModel.Add)
            }
            Item {
                id: status
                visible: row.entry.marker !== "" && !row.fileMissing
                Layout.alignment: Qt.AlignHCenter
                Layout.fillWidth: row.entry.progress >= Theme.zero
                Layout.preferredWidth: Math.ceil(implicitWidth)
                Layout.maximumWidth: Theme.rowStatusWidth
                implicitWidth: marker.implicitWidth + Theme.rowPadding * 2
                implicitHeight: Theme.markerHeight
                Accessible.role: Accessible.StaticText
                Accessible.name: row.entry.marker
                activeFocusOnTab: visible
                HoverHandler { id: statusHover }
                AppToolTip {
                    text: row.entry.marker
                    visible: status.visible && (statusHover.hovered || status.activeFocus)
                }
                RowLayout {
                    id: marker
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.margins: Theme.rowPadding
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.gap
                    SvgImage {
                        Layout.preferredWidth: Theme.markerIcon
                        Layout.preferredHeight: Theme.markerIcon
                        source: row.entry.markerIcon ? Theme.assets + "i-" + row.entry.markerIcon + ".svg" : ""
                        color: Theme.muted
                    }
                    Text {
                        objectName: "rowStatusText"
                        visible: row.entry.state === "missing"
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
                    }
                }
            }
            ActionButton {
                id: undoButton
                visible: row.actions.undoVisible
                enabled: row.actions.undoEnabled
                quiet: true
                text: row.entry.undoLabel ?? ""
                glyph: Theme.assets + "i-arrow-back-up.svg"
                onClicked: row.actionRequested(BrowserModel.Undo)
            }
            PlainText {
                visible: !row.library && row.entry.showSize
                text: row.entry.sizeText
                horizontalAlignment: Text.AlignRight
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.labelSize
            }
            Item { visible: row.library; Layout.fillWidth: true }
        }
        PlainText {
            visible: row.library
            objectName: "libraryRowSize"
            Layout.preferredWidth: Theme.sizeMeasure
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            Layout.rightMargin: Theme.rowPadding
            horizontalAlignment: Text.AlignRight
            text: row.fileMissing ? "-" : row.entry.showSize ? row.entry.sizeText : ""
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
    }
}
