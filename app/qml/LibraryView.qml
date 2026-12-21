// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property PreviewPlayer preview
    required property DeviceHandle defaultDevice
    required property BrowserModel folders
    readonly property DeviceHandle targetDevice: libraryItems.device
    spacing: Theme.zero

    BrowserModel {
        id: libraryItems
        objectName: "libraryItems"
        preview: screen.preview
        previewVisible: libraryList.visible
        defaultDevice: screen.defaultDevice
        library: true
        folderSource: screen.folders
    }
    ChooserControl {
        id: chooser
        folders: screen.folders
        shown: screen.visible
    }

    Rectangle {
        Layout.fillWidth: true
        color: Theme.canvas
        implicitHeight: band.implicitHeight
        ColumnLayout {
            id: band
            anchors.fill: parent
            spacing: Theme.tinyGap
            RowLayout {
                objectName: "libraryHeader"
                Layout.fillWidth: true
                Layout.leftMargin: Theme.contentInset
                Layout.rightMargin: Theme.contentInset
                Layout.topMargin: Theme.tinyGap
                spacing: Theme.smallGap
                Text {
                    Layout.rightMargin: Theme.rowPadding
                    text: "Library"
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.titleSize
                    font.letterSpacing: Theme.titleTracking
                    font.bold: true
                }
                ContentTypeBar {
                    options: libraryItems.contentTypes
                    selected: libraryItems.contentType
                    onPicked: id => libraryItems.selectContentType(id)
                }
                Item { Layout.fillWidth: true }
                DevicePicker {
                    visible: screen.targetDevice !== null
                    selectedDevice: screen.targetDevice
                    devices: AppSession.devices
                    onPicked: index => libraryItems.pickTargetChoice(index)
                }
                ActionButton {
                    id: openButton
                    objectName: "libraryOpenFolder"
                    text: "Open folder"
                    glyph: Theme.assets + "i-folder-open.svg"
                    quiet: true
                    edge: Theme.clear
                    enabled: libraryItems.canOpenInFileManager
                    onClicked: {
                        if (libraryItems.folderScope === "")
                            openMenu.openFor()
                        else
                            libraryItems.openInFileManager("")
                    }
                    ChoicePopup {
                        id: openMenu
                        objectName: "libraryOpenFolderMenu"
                        detailed: true
                        trigger: openButton
                        options: libraryItems.openFolderChoices
                        onActivated: index => libraryItems.openInFileManager(options[index].id)
                    }
                }
                ActionButton {
                    id: addButton
                    objectName: "libraryAddFolder"
                    text: "Add folder"
                    glyph: Theme.assets + "i-folder-plus.svg"
                    quiet: true
                    edge: Theme.clear
                    enabled: chooser.canChoose
                    onClicked: addMenu.openFor()
                    Keys.onDownPressed: addMenu.openFor()
                    ChoicePopup {
                        id: addMenu
                        objectName: "libraryAddFolderMenu"
                        detailed: true
                        trigger: addButton
                        readonly property string kind: chooser.folderKind
                        readonly property var choices: ChoiceCatalog.folderChoices(kind)
                        options: choices.map(choice => ({label: choice.label}))
                        currentIndex: ChoiceCatalog.folderIndex(kind)
                        onActivated: index => {
                            chooser.pickFolderKind(addMenu.choices[index]?.key ?? "")
                            chooser.choose()
                        }
                    }
                }
            }
            BreadcrumbBar {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.contentInset
                Layout.rightMargin: Theme.contentInset
                Layout.bottomMargin: Theme.gap
                items: libraryItems
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
        }
    }
    EmptyState {
        Layout.fillWidth: true
        visible: !screen.folders.showLibraryBrowser
        title: screen.folders.empty ? "No library folders yet" : screen.folders.readError
        description: screen.folders.empty
                     ? "Add a folder with your music or music videos to start adding them to your iPod." : ""
        action: screen.folders.readError !== "" ? retryFolders : null
        Component { id: retryFolders; ActionButton { text: "Retry"; glyph: Theme.assets + "i-refresh.svg"; onClicked: screen.folders.reload() } }
    }
    ItemList {
        id: libraryList
        visible: libraryItems.canBack || screen.folders.showLibraryBrowser
        Layout.fillWidth: true
        Layout.fillHeight: true
        items: libraryItems
        preview: screen.preview
        summaryRight: libraryItems.sortedByArtist ? "Sorted by artist" : ""
        footerActions: [
            FixControl {
                count: libraryItems.libraryFixViewCount
                enabled: libraryItems.canFixLibraryView
                label: "Fix metadata in this view"
                glyph: Theme.assets + "i-wand.svg"
                onRequested: libraryItems.cleanUpCategory()
            },
            FixControl {
                count: libraryItems.libraryFixAllCount
                enabled: libraryItems.canFixLibraryAll
                label: "Fix all library metadata"
                glyph: Theme.assets + "i-sparkles.svg"
                onRequested: libraryItems.cleanUpAll()
            }
        ]
        notices: Item {
            visible: libraryItems.undoMessage !== ""
            Layout.fillWidth: true
            implicitHeight: undoNotice.implicitHeight
            Layout.bottomMargin: Theme.gap
            NoticeStrip {
                id: undoNotice
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(Math.ceil(implicitWidth), parent.width)
                radius: Theme.undoRadius
                color: Theme.rail
                foreground: Theme.railInk
                actionForeground: AccentColors.mark(palette.highlight, Theme.rail)
                actionEdge: Theme.clear
                actionGap: Theme.libraryUndoGap
                message: libraryItems.undoMessage
                actionText: "Undo deletion"
                dismissText: ""
                actionEnabled: libraryItems.ready
                onActed: libraryItems.undo()
            }
        }
    }
    Item { visible: !libraryList.visible; Layout.fillHeight: true }
    EditItemDialog { draft: libraryItems.editDraft }
    LibraryTrashDialog { items: libraryItems }

    component FixControl: RowLayout {
        id: fix
        required property int count
        required property string label
        required property url glyph
        signal requested()
        spacing: Theme.tinyGap
        ActionButton {
            text: fix.label
            glyph: fix.glyph
            quiet: true
            edge: Theme.clear
            Accessible.description: String(fix.count)
            onClicked: fix.requested()
        }
        Text {
            text: String(fix.count)
            color: fix.enabled ? Theme.muted : Theme.disabledInk
            font.family: Theme.fontFamily
            font.pixelSize: Theme.labelSize
        }
    }
}
