// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property BrowserModel folders
    required property AppIcon appIcon
    readonly property DeviceHandle device: settings.device
    readonly property color bodyColor: device && device.bodyColor ? device.bodyColor : Theme.defaultBody
    readonly property color wheelColor: device && device.wheelColor ? device.wheelColor : Theme.wheel
    spacing: Theme.zero

    function showLibraryFolders() { settings.selectDevice(null) }

    SettingsPanel { id: settings }

    Rectangle {
        Layout.fillWidth: true
        color: Theme.canvas
        implicitHeight: settingsHead.implicitHeight + Theme.bandTop + Theme.pageBottom
        RowLayout {
            id: settingsHead
            anchors.fill: parent
            anchors.leftMargin: Theme.contentInset
            anchors.rightMargin: Theme.contentInset
            anchors.topMargin: Theme.bandTop
            anchors.bottomMargin: Theme.pageBottom
            spacing: Theme.bandGap
            ColumnLayout {
                Layout.fillWidth: true
                Layout.maximumWidth: Number.POSITIVE_INFINITY
                spacing: Theme.tinyGap
                Text {
                    text: "Settings"
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.titleSize
                    font.letterSpacing: Theme.titleTracking
                    font.bold: true
                }
                Text { text: "Changes save as you make them."; color: Theme.muted; font.family: Theme.fontFamily; font.pixelSize: Theme.bodySize }
            }
            IconChoice { Layout.alignment: Qt.AlignVCenter }
        }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }

    component IconChoice: RowLayout {
        spacing: Theme.gap
        Text { text: "App icon"; color: Theme.ink; font.family: Theme.fontFamily; font.pixelSize: Theme.bodySize; font.bold: true }
        Repeater {
            model: ChoiceCatalog.appIcons
            delegate: ActionButton {
                id: choice
                required property var modelData
                text: modelData.name
                checkable: false
                checked: AppSession.appIconStyle === modelData.key
                enabled: AppSession.appSettingsReady
                leftPadding: Theme.zero
                rightPadding: Theme.buttonPadding
                topPadding: Theme.zero
                onClicked: AppSession.setAppIconStyle(modelData.key)
                contentItem: RowLayout {
                    spacing: Theme.zero
                    Item {
                        Layout.preferredWidth: Theme.appIconSlot
                        Layout.preferredHeight: Theme.appIconSlot
                        Image {
                            anchors.centerIn: parent
                            width: Theme.appIconPreview
                            height: width
                            source: screen.appIcon.preview(choice.modelData.key, Application.styleHints.colorScheme)
                            fillMode: Image.PreserveAspectFit
                        }
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        spacing: Theme.hairGap
        component Section: TabButton {
            id: section
            property DeviceHandle sourceDevice: null
            property bool selected: sourceDevice === screen.device
            checkable: false
            Accessible.name: text
            AppToolTip { text: section.text; visible: section.hovered || section.visualFocus }
            padding: Theme.rowPadding
            topPadding: Theme.headerPadding
            bottomPadding: topPadding
            contentItem: RowLayout {
                spacing: Theme.gap
                IpodDrawing {
                    visible: section.sourceDevice !== null
                    mini: true
                    Layout.preferredWidth: Theme.tabMiniWidth
                    Layout.preferredHeight: Theme.tabMiniHeight
                    bodyColor: section.sourceDevice && section.sourceDevice.bodyColor ? section.sourceDevice.bodyColor : Theme.defaultBody
                    wheelColor: section.sourceDevice && section.sourceDevice.wheelColor ? section.sourceDevice.wheelColor : Theme.wheel
                }
                Impl.IconImage {
                    visible: section.sourceDevice === null
                    Layout.preferredWidth: Theme.tabIcon
                    Layout.preferredHeight: Theme.tabIcon
                    color: Theme.muted
                    source: Theme.assets + "i-folder.svg"
                }
            }
            background: Rectangle {
                color: Theme.clear
                border.width: section.visualFocus ? Theme.ruleWidth : Theme.zero
                border.color: AccentColors.mark(section.palette.highlight, Theme.page)
                Rectangle {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: Theme.tabBar
                    color: AccentColors.mark(section.palette.highlight, Theme.page)
                    visible: section.selected
                }
            }
            onClicked: settings.selectDevice(sourceDevice)
            Keys.onReturnPressed: section.click()
            Keys.onEnterPressed: section.click()
        }
        Section { text: "Library folders" }
        Repeater {
            model: AppSession.devices
            Section {
                id: tab
                required property DeviceHandle handle
                sourceDevice: handle
                enabled: sourceDevice?.ready ?? false
                text: sourceDevice?.name ?? ""
            }
        }
        Item { Layout.fillWidth: true }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }

    Flickable {
        id: deviceScroll
        visible: screen.device !== null
        Layout.fillWidth: true
        Layout.fillHeight: true
        // The viewport is sized by the outer layout, not by its scroll content.
        contentWidth: Math.max(width, form.implicitWidth)
        contentHeight: form.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.horizontal: AppScrollBar {}
        ScrollBar.vertical: AppScrollBar {}
        RowLayout {
            id: form
            width: deviceScroll.contentWidth
            spacing: Theme.settingsGap
            ColumnLayout {
                Layout.fillWidth: true
                Layout.topMargin: Theme.tinyGap
                Layout.bottomMargin: Theme.pageBottom
                Layout.leftMargin: Theme.contentInset
                spacing: Theme.zero
                Text {
                    Layout.fillWidth: true
                    Layout.maximumWidth: Theme.nameWidth + Theme.settingsLabelWidth
                    text: screen.device?.settingsError ?? ""
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    visible: text !== ""
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "Name"
                    controls: AppTextField {
                        id: nameField
                        Layout.preferredWidth: Theme.nameWidth
                        enabled: screen.device?.settingsReady ?? false
                        text: settings.nameText
                        Accessible.name: "Name"
                        onTextEdited: settings.editName(text)
                        onEditingFinished: settings.commitName()
                        Keys.onEscapePressed: settings.discardName()
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: screen.device?.appearanceLabels.body ?? ""
                    verticalPadding: Theme.gap
                    controls: ColorPicker {
                        device: screen.device
                        part: "body"; title: screen.device?.appearanceLabels.body ?? ""; defaultName: "iPut Sky"
                        defaultColor: Theme.defaultBody; value: screen.bodyColor
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: screen.device?.appearanceLabels.wheel ?? ""
                    verticalPadding: Theme.gap
                    controls: ColorPicker {
                        device: screen.device
                        part: "wheel"; title: screen.device?.appearanceLabels.wheel ?? ""; defaultName: "iPut White"
                        defaultColor: Theme.wheel; value: screen.wheelColor
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: screen.device?.appearanceLabels.accent ?? ""
                    controls: AccentPicker {
                        Layout.fillWidth: true
                        device: screen.device
                        bodyColor: screen.bodyColor
                        wheelColor: screen.wheelColor
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "When plugged in"
                    firstControlHeight: Theme.radioHeight
                    controls: PlugActionPicker {
                        enabled: screen.device?.settingsReady ?? false
                        value: screen.device?.plugAction ?? ""
                         onPicked: value => screen.device?.setPlugAction(value)
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "Backup"
                    firstControlHeight: Theme.radioHeight
                    controls: BackupPolicyPicker { device: screen.device }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "Video framing"
                    divider: false
                    controls: VideoFramingCards {
                        Layout.fillWidth: false
                        enabled: screen.device?.settingsReady ?? false
                        value: screen.device?.videoFraming ?? ""
                         onPicked: value => screen.device?.setVideoFraming(value)
                    }
                }
            }
            DevicePreviewColumn {
                Layout.topMargin: Theme.largeGap
                Layout.rightMargin: Theme.contentInset
                bodyColor: screen.bodyColor
                wheelColor: screen.wheelColor
                accentColor: screen.device?.accentColor || screen.bodyColor
            }
        }
    }

    AppScrollView {
        id: folderScroll
        visible: screen.device === null
        Layout.fillWidth: true
        Layout.fillHeight: true
        contentWidth: availableWidth
        contentHeight: folderForm.implicitHeight
        clip: true
        ColumnLayout {
            id: folderForm
            width: folderScroll.availableWidth
            spacing: Theme.gap
            EmptyState {
                Layout.fillWidth: true
                title: screen.folders.readError
                description: screen.folders.empty ? "No library folders yet." : ""
                action: AddFolderControl { folders: screen.folders }
            }
            Repeater {
                model: screen.folders
                FolderRow {
                    id: folder
                    required property browserRow rowInfo
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.contentInset
                    Layout.rightMargin: Theme.contentInset
                    entry: rowInfo
                    showKindBadge: false
                    actions: [
                        FolderKindPicker {
                            committedKind: folder.entry.folderKind
                            onPicked: value => screen.folders.changeVideoKind(folder.entry.id, value)
                        },
                        ActionButton { text: "Remove"; glyph: Theme.assets + "i-folder-minus.svg"; quiet: true; onClicked: screen.folders.removeFolder(folder.entry.id) }
                    ]
                }
            }
        }
    }
}
