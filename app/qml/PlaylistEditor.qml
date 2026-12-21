// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

OverlayDialog {
    id: editor
    objectName: "playlistEditor"
    required property PlaylistDraft draft
    title: draft.picking ? "Add to playlist" : "Edit playlist"
    modal: true
    focus: true
    closePolicy: Popup.NoAutoClose
    implicitWidth: Theme.playlistEditorWidth
    implicitHeight: Theme.playlistEditorHeight
    padding: Theme.rowGap
    cornerRadius: Theme.rowPadding
    onOpened: (draft.picking ? targets : nameField).forceActiveFocus(Qt.TabFocusReason)

    Connections {
        target: editor.draft
        function onChanged() {
            if (editor.draft.active && !editor.visible)
                editor.open()
            else if (!editor.draft.active && editor.visible)
                editor.close()
        }
        function onFocusEntry(index: int) {
            ordered.currentIndex = index
            ordered.positionViewAtIndex(index, ListView.Contain)
            ordered.forceActiveFocus(Qt.TabFocusReason)
        }
        function onFocusCandidate(index: int) {
            available.currentIndex = index
            available.positionViewAtIndex(index, ListView.Contain)
            available.forceActiveFocus(Qt.TabFocusReason)
        }
    }
    component PlainLabel: Label {
        textFormat: Text.PlainText
        color: Theme.ink
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
    }
    header: RowLayout {
        spacing: Theme.smallGap
        SvgImage {
            Layout.leftMargin: editor.leftPadding
            Layout.topMargin: Theme.rowGap
            Layout.bottomMargin: Theme.rowGap
            Layout.preferredWidth: Theme.icon
            Layout.preferredHeight: Theme.icon
            source: Theme.assets + "i-playlist.svg"
            color: Theme.ink
        }
        PlainLabel {
            Layout.fillWidth: true
            Layout.rightMargin: editor.rightPadding
            text: editor.title
            font.pixelSize: Theme.previewHeadingSize
            font.bold: true
        }
    }
    contentItem: ColumnLayout {
        spacing: Theme.rowGap
        Keys.onEscapePressed: editor.draft.requestDismiss()
        AppTextField {
            id: nameField
            objectName: "playlistName"
            visible: !editor.draft.picking
            Layout.fillWidth: true
            text: editor.draft.name
            placeholderText: "Playlist name"
            Accessible.name: "Playlist name"
            enabled: editor.draft.editable && !editor.draft.confirmDiscard
            onTextEdited: editor.draft.setName(text)
        }
        PlainLabel {
            Layout.fillWidth: true
            visible: editor.draft.loading || editor.draft.saving || editor.draft.error !== ""
            text: editor.draft.error || (editor.draft.saving ? "Saving playlist..." : "Loading staged tracks...")
            color: editor.draft.error !== "" ? Theme.dangerInk : Theme.muted
            wrapMode: Text.Wrap
            Accessible.role: Accessible.AlertMessage
        }
        ActionButton {
            objectName: "playlistReadRetry"
            visible: editor.draft.canRetry
            enabled: editor.draft.canRetry
            text: "Retry"
            glyph: Theme.assets + "i-refresh.svg"
            onClicked: editor.draft.retry()
        }
        ListView {
            id: targets
            objectName: "playlistTargets"
            visible: editor.draft.picking
            Layout.fillWidth: true
            Layout.fillHeight: true
            model: editor.draft.playlists
            clip: true
            activeFocusOnTab: true
            keyNavigationEnabled: true
            ScrollBar.vertical: AppScrollBar {}
            header: ChoiceDelegate {
                anchors.left: parent?.left
                anchors.right: parent?.right
                objectName: "playlistTargetNew"
                text: "New playlist"
                glyph: Theme.assets + "i-plus.svg"
                focusPolicy: Qt.StrongFocus
                detailed: true
                enabled: editor.draft.editable
                onClicked: editor.draft.choosePlaylist("")
            }
            delegate: ChoiceDelegate {
                required property var modelData
                required property int index
                anchors.left: parent?.left
                anchors.right: parent?.right
                objectName: "playlistTarget"
                text: modelData.title
                glyph: Theme.assets + "i-playlist.svg"
                focusPolicy: Qt.StrongFocus
                detailed: true
                enabled: editor.draft.editable
                highlighted: ListView.isCurrentItem && targets.activeFocus
                onClicked: editor.draft.choosePlaylist(modelData.id)
            }
            Keys.onReturnPressed: (currentItem as ChoiceDelegate)?.click()
            Keys.onEnterPressed: (currentItem as ChoiceDelegate)?.click()
        }
        RowLayout {
            visible: !editor.draft.picking
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.rowGap
            enabled: !editor.draft.confirmDiscard
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                spacing: Theme.gap
                PlainLabel {
                    Layout.fillWidth: true
                    Layout.minimumHeight: Theme.buttonHeight
                    verticalAlignment: Text.AlignVCenter
                    text: "Playlist   " + editor.draft.entries.length + " tracks"
                    font.bold: true
                }
                ListView {
                    id: ordered
                    objectName: "playlistEntries"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: editor.draft.entries
                    activeFocusOnTab: count > 0
                    keyNavigationEnabled: true
                    ScrollBar.vertical: AppScrollBar { id: orderScroll; objectName: "playlistOrderScroll" }
                    PlainLabel {
                        anchors.centerIn: parent
                        visible: ordered.count === 0 && !editor.draft.loading
                        text: editor.draft.emptyOrderText
                        width: parent.width - 2 * Theme.gap
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                        color: Theme.muted
                    }
                    delegate: Item {
                        id: occurrence
                        required property var modelData
                        required property int index
                        width: ordered.width - orderScroll.width - Theme.smallGap
                        z: grip.pressed ? 1 : 0
                        implicitHeight: entryContent.implicitHeight + Theme.ruleWidth
                        Rectangle { width: parent.width; height: Theme.ruleWidth; color: Theme.rule }
                        Rectangle {
                            anchors.fill: parent
                            visible: occurrence.ListView.isCurrentItem && ordered.activeFocus
                            color: AccentColors.tint(editor.palette.highlight, Theme.accentTintOpacity)
                        }
                        Rectangle {
                            anchors.fill: entryContent
                            visible: grip.pressed
                            color: Theme.hover
                            border.color: AccentColors.mark(editor.palette.highlight, Theme.page)
                            radius: Theme.rowRadius
                        }
                        RowLayout {
                            id: entryContent
                            objectName: "playlistEntry"
                            anchors.left: parent.left
                            anchors.right: parent.right
                            spacing: Theme.smallGap
                            z: grip.pressed ? 1 : 0
                            Item {
                                Layout.preferredWidth: Theme.icon
                                Layout.fillHeight: true
                                SvgImage {
                                    anchors.centerIn: parent
                                    width: Theme.markerIcon
                                    height: width
                                    source: Theme.assets + "i-grip-vertical.svg"
                                    color: Theme.muted
                                }
                                MouseArea {
                                    id: grip
                                    objectName: "playlistGrip"
                                    anchors.fill: parent
                                    enabled: editor.draft.editable
                                    cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                    drag.target: entryContent
                                    drag.axis: Drag.YAxis
                                    onPressed: ordered.currentIndex = occurrence.index
                                    onReleased: {
                                        const point = mapToItem(ordered.contentItem, mouseX, mouseY)
                                        const target = ordered.indexAt(Theme.gap, point.y)
                                        entryContent.y = 0
                                        editor.draft.moveEntry(occurrence.index, target)
                                    }
                                    onCanceled: entryContent.y = 0
                                }
                                Accessible.role: Accessible.StaticText
                                Accessible.name: "Drag to reorder; Alt+Up or Alt+Down moves the focused entry"
                            }
                            PlainLabel { text: occurrence.index + 1; color: Theme.muted }
                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.topMargin: Theme.gap
                                Layout.bottomMargin: Theme.gap
                                spacing: Theme.hairGap
                                PlainLabel {
                                    objectName: "playlistEntryTitle"
                                    Layout.fillWidth: true
                                    text: occurrence.modelData.title
                                    elide: Text.ElideRight
                                    font.bold: true
                                }
                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: occurrence.modelData.artist
                                    elide: Text.ElideRight
                                    color: Theme.muted
                                    font.pixelSize: Theme.smallSize
                                }
                            }
                            ActionButton {
                                objectName: "playlistRemoveEntry"
                                text: "Remove occurrence " + (occurrence.index + 1)
                                display: AbstractButton.IconOnly
                                glyph: Theme.assets + "i-minus.svg"
                                enabled: editor.draft.editable
                                onClicked: editor.draft.removeEntry(occurrence.index)
                            }
                        }
                        TapHandler {
                            onTapped: {
                                ordered.currentIndex = occurrence.index
                                ordered.forceActiveFocus(Qt.MouseFocusReason)
                            }
                        }
                    }
                    Keys.onPressed: event => {
                        if (event.modifiers & Qt.AltModifier) {
                            if (event.key === Qt.Key_Up) {
                                editor.draft.moveEntry(currentIndex, currentIndex - 1)
                                event.accepted = true
                            } else if (event.key === Qt.Key_Down) {
                                editor.draft.moveEntry(currentIndex, currentIndex + 1)
                                event.accepted = true
                            }
                        } else if (event.key === Qt.Key_Delete) {
                            editor.draft.removeEntry(currentIndex)
                            event.accepted = true
                        }
                    }
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                spacing: Theme.gap
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.gap
                    AppTextField {
                        objectName: "playlistSearch"
                        Layout.fillWidth: true
                        text: editor.draft.search
                        placeholderText: "Search songs and music videos"
                        Accessible.name: "Search title, artist or path"
                        onTextEdited: editor.draft.setSearch(text)
                    }
                    ActionButton {
                        objectName: "playlistAddSelected"
                        text: "Add selected tracks (" + editor.draft.selectedCount + ")"
                        display: AbstractButton.IconOnly
                        glyph: Theme.assets + "i-plus.svg"
                        enabled: editor.draft.editable && editor.draft.selectedCount > 0
                        onClicked: editor.draft.addSelected()
                    }
                }
                ListView {
                    id: available
                    objectName: "playlistCandidates"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: editor.draft.candidates
                    activeFocusOnTab: count > 0
                    keyNavigationEnabled: true
                    ScrollBar.vertical: AppScrollBar { id: candidateScroll }
                    PlainLabel {
                        anchors.centerIn: parent
                        visible: available.count === 0 && !editor.draft.loading
                        text: editor.draft.emptyCandidateText
                        width: parent.width - 2 * Theme.gap
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                        color: Theme.muted
                    }
                    delegate: CheckDelegate {
                        id: candidate
                        required property var modelData
                        required property int index
                        objectName: "playlistCandidate"
                        width: available.width - candidateScroll.width - Theme.smallGap
                        implicitHeight: candidateContent.implicitHeight + 2 * Theme.gap
                        checked: modelData.selected
                        highlighted: ListView.isCurrentItem && available.activeFocus
                        enabled: editor.draft.editable && modelData.available
                        Accessible.name: modelData.title + ", " + modelData.artist
                        onClicked: editor.draft.toggleCandidate(modelData.id)
                        background: Rectangle {
                            color: candidate.checked || candidate.highlighted || candidate.visualFocus
                                ? AccentColors.tint(editor.palette.highlight, Theme.accentTintOpacity) : Theme.clear
                            Rectangle { width: parent.width; height: Theme.ruleWidth; color: Theme.rule }
                        }
                        indicator: Rectangle {
                            x: Theme.gap
                            anchors.verticalCenter: parent.verticalCenter
                            width: Theme.markerIcon
                            height: width
                            radius: Theme.hairGap
                            color: candidate.checked ? editor.palette.highlight : Theme.field
                            border.color: candidate.visualFocus ? editor.palette.highlight : Theme.ruleStrong
                            SvgImage {
                                anchors.fill: parent
                                source: Theme.assets + "i-check.svg"
                                color: editor.palette.highlightedText
                                visible: candidate.checked
                            }
                        }
                        contentItem: ColumnLayout {
                            id: candidateContent
                            spacing: Theme.hairGap
                            anchors.left: parent.left
                            anchors.leftMargin: 2 * Theme.gap + Theme.markerIcon
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.gap
                            anchors.verticalCenter: parent.verticalCenter
                            PlainLabel {
                                Layout.fillWidth: true
                                text: candidate.modelData.title
                                elide: Text.ElideRight
                                font.bold: true
                            }
                            PlainLabel {
                                Layout.fillWidth: true
                                text: candidate.modelData.artist
                                elide: Text.ElideRight
                                color: Theme.muted
                                font.pixelSize: Theme.smallSize
                            }
                        }
                        hoverEnabled: true
                        AppToolTip {
                            visible: candidate.hovered || candidate.visualFocus
                            text: candidate.modelData.path
                        }
                    }
                    Keys.onSpacePressed: (currentItem as CheckDelegate)?.click()
                    Keys.onReturnPressed: (currentItem as CheckDelegate)?.click()
                    Keys.onEnterPressed: (currentItem as CheckDelegate)?.click()
                }
            }
        }
    }
    footer: ColumnLayout {
        Keys.onEscapePressed: editor.draft.requestDismiss()
        spacing: Theme.gap
        Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.rowGap
            spacing: Theme.gap
            PlainLabel {
                objectName: "playlistDestination"
                Layout.fillWidth: true
                text: editor.draft.confirmDiscard ? "Discard unsaved playlist changes?"
                    : editor.draft.picking ? "Choose a playlist on this iPod. Changes are saved explicitly."
                    : editor.draft.destination
                elide: Text.ElideMiddle
                color: editor.draft.confirmDiscard ? Theme.ink : Theme.muted
                font.pixelSize: Theme.smallSize
                HoverHandler { id: destinationHover }
                AppToolTip { visible: destinationHover.hovered; text: editor.draft.destination }
                Accessible.description: "The iPod changes on the next Sync."
            }
            ActionButton {
                objectName: "playlistCancel"
                text: editor.draft.confirmDiscard ? "Keep editing" : "Cancel"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + (editor.draft.confirmDiscard ? "i-arrow-back-up.svg" : "i-close.svg")
                enabled: !editor.draft.saving
                onClicked: editor.draft.confirmDiscard ? editor.draft.keepEditing() : editor.draft.requestDismiss()
            }
            ActionButton {
                objectName: "playlistSave"
                visible: !editor.draft.picking || editor.draft.confirmDiscard
                text: editor.draft.confirmDiscard ? "Discard changes" : "Save playlist"
                display: AbstractButton.IconOnly
                glyph: Theme.assets + (editor.draft.confirmDiscard ? "i-trash.svg" : "i-check.svg")
                surface: palette.highlight
                foreground: palette.highlightedText
                edge: AccentColors.line(palette.highlight)
                enabled: editor.draft.confirmDiscard ? !editor.draft.saving : editor.draft.canSave
                onClicked: editor.draft.confirmDiscard ? editor.draft.discard() : editor.draft.save()
            }
        }
    }
}
