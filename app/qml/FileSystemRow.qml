// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

FocusScope {
    id: row
    required property browserRow entry
    required property browserActions actions
    required property bool highlighted
    property string addText
    property bool compact: false
    property bool showPlays: true
    property bool previewPlaying: false
    readonly property bool reveal: entry.available && (hover.hovered || highlighted || activeFocus)
    signal picked()
    signal actionRequested(int action)
    signal showRequested()
    signal previewRequested()
    signal focusEntered()
    onActiveFocusChanged: { if (activeFocus) enterFocus() }
    implicitHeight: Math.max(compact ? Theme.filesCompactRow : Theme.filesRow, layout.implicitHeight)

    // The list moves focus to a row that becomes current, where Enter adds it. Play keeps the focus.
    function enterFocus() {
        const onPlay = playButton.activeFocus
        const reason = playButton.focusReason
        focusEntered()
        if (onPlay && !playButton.activeFocus)
            playButton.forceActiveFocus(reason)
    }

    function activate(action: int) {
        switch (action) {
        case BrowserModel.Open: picked(); break
        case BrowserModel.Add: addButton.click(); break
        case BrowserModel.Edit: editButton.forceActiveFocus(Qt.TabFocusReason); break
        case BrowserModel.Remove: removeButton.forceActiveFocus(Qt.TabFocusReason); break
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
        color: AccentColors.tint(row.palette.highlight, Theme.libraryRowTintOpacity)
        visible: row.reveal
    }
    Rectangle {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Theme.tabBar
        color: AccentColors.mark(row.palette.highlight, Theme.page)
        visible: row.highlighted || row.activeFocus
    }
    RowLayout {
        id: layout
        anchors.fill: parent
        anchors.leftMargin: Theme.rowPadding
        anchors.rightMargin: Theme.rowPadding
        spacing: Theme.zero
        Item {
            Layout.preferredWidth: Theme.filesTypeColumn
            Layout.minimumWidth: Layout.preferredWidth
            implicitHeight: Theme.filesTarget
            SvgImage {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: row.entry.directory ? Theme.filesFolderGlyph : Theme.filesFileGlyph
                height: width
                source: Theme.assets + "i-" + row.entry.fileSystemGlyph + ".svg"
                color: row.entry.directory && row.entry.available
                    ? AccentColors.mark(row.palette.highlight, Theme.page) : Theme.muted
            }
            TapHandler {
                enabled: row.entry.canPreview
                onTapped: row.previewRequested()
            }
        }
        ColumnLayout {
            id: identity
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.topMargin: Theme.smallGap
            Layout.bottomMargin: Theme.smallGap
            spacing: Theme.hairGap
            GridLayout {
                id: nameAndPath
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                columns: identity.width >= Math.ceil(fileNameText.implicitWidth)
                    + Theme.libraryRowPathMinimum + columnSpacing ? 2 : 1
                columnSpacing: Theme.largeGap
                rowSpacing: Theme.hairGap
                Text {
                    id: fileNameText
                    objectName: "fileSystemName"
                    Layout.fillWidth: true
                    Layout.minimumWidth: nameAndPath.columns === 2 ? Math.ceil(implicitWidth) : 0
                    text: row.entry.fileSystemName
                    textFormat: Text.PlainText
                    wrapMode: Text.WrapAnywhere
                    color: row.entry.available ? Theme.ink : Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                    font.bold: true
                }
                LibraryPath {
                    objectName: "fileSystemFolderPath"
                    visible: row.entry.directory && (row.entry.root || row.reveal)
                    Layout.fillWidth: true
                    Layout.minimumWidth: Math.min(Theme.libraryRowPathMinimum, identity.width)
                    text: row.entry.libraryPath
                    absolutePath: row.entry.path
                }
            }
            GridLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                columns: identity.width < Math.ceil(fileSubtitle.implicitWidth)
                    + Math.ceil(filePath.implicitWidth) + columnSpacing ? 1 : 2
                columnSpacing: Theme.largeGap
                rowSpacing: Theme.hairGap
                Text {
                    id: fileSubtitle
                    objectName: "fileSystemSubtitle"
                    Layout.fillWidth: true
                    text: row.entry.fileSystemSubtitle
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.smallSize
                }
                LibraryPath {
                    id: filePath
                    objectName: "libraryRowPath"
                    visible: !row.entry.directory && row.reveal
                    Layout.fillWidth: true
                    Layout.minimumWidth: Math.min(Theme.libraryRowPathMinimum, identity.width)
                    text: row.entry.libraryPath
                    absolutePath: row.entry.path
                }
            }
        }
        PlaysLane {
            visible: row.showPlays
            plays: row.entry.playsText
            detail: row.entry.playsDetail
            fontSize: Theme.smallSize
        }
        Text {
            objectName: "fileSystemMetric"
            Layout.preferredWidth: Theme.filesMetricColumn
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            text: row.entry.fileSystemMetric
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignRight
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smallSize
        }
        Item {
            Layout.preferredWidth: Theme.filesActionsColumn
            Layout.minimumWidth: Layout.preferredWidth
            implicitHeight: Theme.filesTarget
            RowLayout {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.hairGap
                FileAction {
                    id: playButton
                    objectName: "fileSystemPlay"
                    visible: row.entry.media
                    enabled: row.entry.canPreview
                    dimAccentWhenDisabled: true
                    text: row.entry.previewLabel(row.previewPlaying)
                    glyph: Theme.assets + (row.previewPlaying ? "i-player-pause.svg" : "i-player-play.svg")
                    onClicked: row.previewRequested()
                }
                Item {
                    // Keeps its width while its actions are hidden, so Play stays in place.
                    implicitWidth: Theme.filesRevealedActions
                    implicitHeight: Theme.filesTarget
                    RowLayout {
                        anchors.right: parent.right
                        spacing: Theme.hairGap
                        visible: row.reveal
                        FileAction {
                            objectName: "fileSystemShow"
                            text: (row.entry.directory ? "Open in file manager - " : "Show in folder - ") + row.entry.fileSystemName
                            glyph: Theme.assets + (row.entry.directory ? "i-folder-open.svg" : "i-folder-search.svg")
                            onClicked: row.showRequested()
                        }
                        FileAction {
                            id: editButton
                            objectName: "fileSystemEdit"
                            visible: row.actions.editVisible
                            enabled: row.actions.editEnabled
                            text: "Edit " + row.entry.fileSystemName
                            glyph: Theme.assets + "i-pencil.svg"
                            onClicked: row.actionRequested(BrowserModel.Edit)
                        }
                        FileAction {
                            objectName: "fileSystemFix"
                            visible: row.actions.cleanUpVisible
                            enabled: row.actions.cleanUpEnabled
                            busy: row.actions.fixing
                            text: (busy ? "Fixing metadata - " : "Fix metadata - ") + row.entry.fileSystemName
                            tooltip: row.actions.cleanUpReason || text
                            Accessible.description: row.actions.cleanUpReason
                            glyph: Theme.assets + "i-wand.svg"
                            onClicked: row.actionRequested(BrowserModel.CleanUp)
                        }
                        FileAction {
                            id: removeButton
                            objectName: "fileSystemRemove"
                            visible: row.actions.removeVisible
                            enabled: row.actions.removeEnabled
                            text: "Remove from Library - " + row.entry.fileSystemName
                            glyph: Theme.assets + "i-circle-minus.svg"
                            onClicked: row.actionRequested(BrowserModel.Remove)
                        }
                        FileAction {
                            objectName: "fileSystemTrash"
                            Layout.leftMargin: Theme.smallGap
                            visible: row.actions.trashVisible
                            enabled: row.actions.trashEnabled
                            text: "Delete from disk - " + row.entry.fileSystemName
                            glyph: Theme.assets + "i-trash.svg"
                            foreground: Theme.dangerInk
                            onClicked: row.actionRequested(BrowserModel.Trash)
                        }
                    }
                }
            }
        }
        Item {
            Layout.preferredWidth: Theme.filesAddColumn
            Layout.minimumWidth: Layout.preferredWidth
            implicitHeight: Theme.filesTarget
            ActionButton {
                id: addButton
                objectName: "fileSystemAdd"
                anchors.centerIn: parent
                implicitHeight: Theme.filesTarget
                visible: row.actions.addVisible
                enabled: row.actions.addEnabled
                text: row.addText + " - " + row.entry.fileSystemName
                glyph: Theme.assets + "i-plus.svg"
                surface: hover.hovered ? row.palette.highlight : Theme.field
                foreground: hover.hovered ? row.palette.highlightedText : Theme.ink
                edge: hover.hovered ? Theme.clear : Theme.rule
                onClicked: row.actionRequested(BrowserModel.Add)
            }
            SvgImage {
                anchors.centerIn: parent
                width: Theme.icon
                height: width
                visible: row.entry.available && !addButton.visible && row.entry.markerIcon !== ""
                source: row.entry.markerIcon !== "" ? Theme.assets + "i-" + row.entry.markerIcon + ".svg" : ""
                color: Theme.muted
            }
        }
        Text {
            objectName: "fileSystemSize"
            Layout.preferredWidth: Theme.filesSizeColumn
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            text: row.entry.fileSystemSize
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignRight
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smallSize
        }
    }
    component FileAction: ActionButton {
        implicitHeight: Theme.filesTarget
        icon.width: Theme.filesActionGlyph
        icon.height: Theme.filesActionGlyph
        quiet: true
        edge: Theme.clear
    }
}
