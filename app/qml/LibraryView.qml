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
    readonly property BrowserModel noticeBrowser: libraryItems
    readonly property real noticeFooterHeight: libraryList.visible ? libraryList.footerHeight : 0
    property real noticeClearance: 0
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
                    selected: libraryItems.filesView ? "" : libraryItems.contentType
                    unfiltered: libraryItems.filesView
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
                        options: choices.map(choice => ({label: choice.label, icon: choice.icon}))
                        currentIndex: ChoiceCatalog.folderIndex(kind)
                        onActivated: index => {
                            chooser.pickFolderKind(addMenu.choices[index]?.key ?? "")
                            chooser.choose()
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.contentInset
                Layout.rightMargin: Theme.contentInset
                Layout.bottomMargin: Theme.gap
                spacing: Theme.gap
                BreadcrumbBar {
                    Layout.fillWidth: true
                    items: libraryItems
                }
                SortButton {
                    Layout.alignment: Qt.AlignTop
                    items: libraryItems
                }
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
        noticeClearance: screen.noticeClearance
        visible: libraryItems.canBack || screen.folders.showLibraryBrowser
        Layout.fillWidth: true
        Layout.fillHeight: true
        items: libraryItems
        preview: screen.preview
        summaryRight: ""
        footerActions: [
            FixControl {
                controlName: "libraryFixView"
                count: libraryItems.libraryFixViewCount
                enabled: libraryItems.canFixLibraryView
                busy: libraryItems.fixingView
                label: "Fix metadata in this view"
                glyph: Theme.assets + "i-wand.svg"
                onRequested: libraryItems.cleanUpCategory()
            },
            FixControl {
                controlName: "libraryFixAll"
                count: libraryItems.libraryFixAllCount
                enabled: libraryItems.canFixLibraryAll
                busy: libraryItems.fixingAll
                label: "Fix all library metadata"
                glyph: Theme.assets + "i-sparkles.svg"
                onRequested: libraryItems.cleanUpAll()
            }
        ]
    }
    Item { visible: !libraryList.visible; Layout.fillHeight: true }
    EditItemDialog { draft: libraryItems.editDraft }
    LibraryTrashDialog { items: libraryItems }

    component FixControl: RowLayout {
        id: fix
        required property int count
        required property string label
        required property url glyph
        property alias busy: fixButton.busy
        property alias controlName: fixButton.objectName
        signal requested()
        spacing: Theme.tinyGap
        FixButton {
            id: fixButton
            label: fix.label
            glyph: fix.glyph
            dimAccentWhenDisabled: true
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
