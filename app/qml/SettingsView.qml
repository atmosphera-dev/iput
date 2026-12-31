// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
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

    readonly property bool foldersTab: device === null

    function showLibraryFolders() { showTab(null) }
    function showTab(target: DeviceHandle) { settings.selectDevice(target) }

    SettingsPanel { id: settings }

    // One header: title, tabs, on Library folders Add, and the app icon choices.
    Rectangle {
        Layout.fillWidth: true
        color: Theme.canvas
        implicitHeight: Theme.settingsHeaderHeight
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.contentInset
            anchors.rightMargin: Theme.contentInset
            spacing: Theme.bandGap
            Text {
                text: "Settings"
                color: Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.titleSize
                font.letterSpacing: Theme.titleTracking
                font.bold: true
                Accessible.role: Accessible.Heading
            }
            Flickable {
                id: tabScroll
                objectName: "settingsTabs"
                Layout.fillWidth: true
                Layout.maximumWidth: Math.ceil(tabRow.implicitWidth)
                Layout.preferredHeight: Theme.settingsTab
                contentWidth: tabRow.implicitWidth
                contentHeight: height
                interactive: contentWidth > width
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                RowLayout {
                    id: tabRow
                    height: tabScroll.height
                    spacing: Theme.smallGap
                    Section {
                        objectName: "settingsFoldersTab"
                        text: "Library folders"
                        glyph: Theme.assets + "i-folder.svg"
                        selected: screen.foldersTab
                        onClicked: screen.showTab(null)
                    }
                    Repeater {
                        model: AppSession.devices
                        Section {
                            id: tab
                            required property DeviceHandle handle
                            objectName: "settingsDeviceTab"
                            sourceDevice: handle
                            enabled: sourceDevice?.ready ?? false
                            text: sourceDevice?.name ?? ""
                            selected: sourceDevice === screen.device
                            onClicked: screen.showTab(tab.handle)
                        }
                    }
                }
            }
            Item { Layout.fillWidth: true }
            AddFolderControl {
                objectName: "settingsAddFolder"
                Layout.alignment: Qt.AlignVCenter
                visible: screen.foldersTab && folderList.showsHeaderAdd
                folders: screen.folders
                onKindPicked: folderList.expectNewFolder()
            }
            IconChoice { Layout.alignment: Qt.AlignVCenter }
        }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }

    component Section: TabButton {
        id: section
        property DeviceHandle sourceDevice: null
        property url glyph
        property bool selected: false
        checkable: false
        implicitWidth: Theme.settingsTab
        implicitHeight: Theme.settingsTab
        padding: Theme.zero
        Accessible.name: text
        Accessible.role: Accessible.PageTab
        Accessible.selected: selected
        AppToolTip { text: section.text; visible: section.hovered || section.visualFocus }
        contentItem: Item {
            DeviceMiniature {
                objectName: "settingsTabMiniature"
                visible: section.sourceDevice !== null
                anchors.centerIn: parent
                width: Theme.pickerMiniWidth
                height: Theme.pickerMiniHeight
                bodyColor: section.sourceDevice && section.sourceDevice.bodyColor ? section.sourceDevice.bodyColor : Theme.defaultBody
                wheelColor: section.sourceDevice && section.sourceDevice.wheelColor ? section.sourceDevice.wheelColor : Theme.wheel
            }
            SvgImage {
                visible: section.sourceDevice === null
                anchors.centerIn: parent
                width: Theme.tabIcon
                height: Theme.tabIcon
                color: section.selected ? Theme.ink : Theme.muted
                source: section.glyph
            }
        }
        background: Rectangle {
            radius: Theme.buttonRadius
            color: section.hovered && section.enabled && !section.selected
                ? AccentColors.tint(section.palette.highlight, Theme.folderWashOpacity) : Theme.clear
            border.width: section.visualFocus ? Theme.outlineWidth : Theme.zero
            border.color: AccentColors.mark(section.palette.highlight, Theme.canvas)
            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: Theme.tabBar
                color: AccentColors.mark(section.palette.highlight, Theme.canvas)
                visible: section.selected
            }
        }
        Keys.onReturnPressed: section.click()
        Keys.onEnterPressed: section.click()
    }

    // App icon: an image picker; each style's name is its tooltip.
    component IconChoice: RowLayout {
        spacing: Theme.smallGap
        Repeater {
            model: ChoiceCatalog.appIcons
            delegate: ActionButton {
                id: choice
                required property var modelData
                objectName: "settingsAppIcon"
                text: "App icon: " + modelData.name
                square: true
                checkable: false
                checked: AppSession.appIconStyle === modelData.key
                enabled: AppSession.appSettingsReady
                onClicked: AppSession.setAppIconStyle(modelData.key)
                contentItem: Item {
                    implicitWidth: Theme.appIconPreview
                    implicitHeight: Theme.appIconPreview
                    Image {
                        anchors.fill: parent
                        source: screen.appIcon.preview(choice.modelData.key, Application.styleHints.colorScheme)
                        fillMode: Image.PreserveAspectFit
                    }
                }
            }
        }
    }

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
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.zero
                    GridLayout {
                        id: comparisons
                        Layout.alignment: Qt.AlignLeft
                        Layout.fillWidth: false
                        Layout.topMargin: Theme.buttonPadding
                        Layout.bottomMargin: Theme.buttonPadding
                        Layout.preferredWidth: Theme.settingsLabelWidth + Theme.rowGap + Math.ceil(deviceColors.implicitWidth)
                        Layout.maximumWidth: Layout.preferredWidth
                        columns: 4
                        columnSpacing: Theme.rowGap
                        rowSpacing: Theme.largeGap
                        Text {
                            Layout.preferredWidth: Theme.settingsLabelWidth
                            Layout.alignment: Qt.AlignVCenter
                            text: "Name"
                            color: Theme.ink
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.bodySize
                            font.bold: true
                        }
                        AppTextField {
                            id: nameField
                            objectName: "settingsNameField"
                            Layout.preferredWidth: Theme.settingsRecordWidth
                            enabled: screen.device?.settingsReady ?? false
                            text: settings.nameText
                            Accessible.name: "Name"
                            onTextEdited: settings.editName(text)
                            onEditingFinished: settings.commitName()
                            Keys.onEscapePressed: settings.discardName()
                        }
                        Item {
                            Layout.fillWidth: true
                            Layout.minimumWidth: Theme.zero
                            implicitHeight: nameComparison.implicitHeight
                            ColumnLayout {
                                id: nameComparison
                                objectName: "ipodNameComparison"
                                width: parent.width
                                visible: settings.nameDiffers
                                spacing: Theme.hairGap
                                Text {
                                    Layout.fillWidth: true
                                    text: "Different on the iPod"
                                    color: Theme.ink
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.bodySize
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    Layout.fillWidth: true
                                    objectName: "ipodNameValue"
                                    text: screen.device?.ipodName ?? ""
                                    textFormat: Text.PlainText
                                    color: Theme.muted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.smallSize
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                        Item {
                            Layout.preferredWidth: Theme.buttonHeight
                            implicitHeight: Theme.buttonHeight
                            ActionButton {
                                objectName: "renameIpodButton"
                                visible: settings.nameDiffers
                                text: settings.renameText
                                glyph: Theme.assets + "i-pencil.svg"
                                tooltipRight: true
                                enabled: (screen.device?.canRenameIpod ?? false) || busy
                                busy: screen.device?.renamingIpod ?? false
                                onClicked: settings.renameIpod()
                            }
                        }
                        Text {
                            visible: screen.device?.hasClock ?? false
                            Layout.preferredWidth: Theme.settingsLabelWidth
                            Layout.alignment: Qt.AlignVCenter
                            text: "Date & time"
                            color: Theme.ink
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.bodySize
                            font.bold: true
                        }
                        Text {
                            objectName: "clockSeenText"
                            visible: (screen.device?.hasClock ?? false) && (screen.device?.clockSeenText ?? "") !== ""
                            Layout.preferredWidth: Theme.settingsRecordWidth
                            Layout.alignment: Qt.AlignVCenter
                            text: screen.device?.clockSeenText ?? ""
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: Theme.muted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.smallSize
                        }
                        Text {
                            objectName: "clockStatusText"
                            visible: screen.device?.hasClock ?? false
                            Layout.columnSpan: (screen.device?.clockSeenText ?? "") === "" ? 2 : 1
                            Layout.fillWidth: true
                            Layout.minimumWidth: Theme.zero
                            Layout.alignment: Qt.AlignVCenter
                            text: !(screen.device?.connected ?? false) ? "iPod not connected" : screen.device?.clockText ?? ""
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: Theme.ink
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.bodySize
                        }
                        ActionButton {
                            objectName: "setClockButton"
                            visible: screen.device?.hasClock ?? false
                            Layout.preferredWidth: Theme.buttonHeight
                            Layout.alignment: Qt.AlignVCenter
                            text: "Set to this computer's time"
                            glyph: Theme.assets + "i-clock-check.svg"
                            tooltipRight: true
                            enabled: (screen.device?.canSetClock ?? false) || busy
                            busy: screen.device?.settingClock ?? false
                            onClicked: screen.device?.setClock()
                        }
                    }
                    Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: screen.device?.appearanceLabels.body ?? ""
                    verticalPadding: Theme.gap
                    controls: ColorPicker {
                        id: deviceColors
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
                    label: "Convert FLAC to"
                    firstControlHeight: Theme.radioHeight
                    controls: AudioFormatPicker {
                        enabled: screen.device?.settingsReady ?? false
                        value: screen.device?.audioFormat ?? ""
                        onPicked: value => screen.device?.setAudioFormat(value)
                    }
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
                accentInk: screen.device?.lightAccentText ? Theme.podMenuHighlightInk : Theme.ink
            }
        }
    }

    AppScrollView {
        id: folderScroll
        visible: screen.foldersTab
        Layout.fillWidth: true
        Layout.fillHeight: true
        contentWidth: availableWidth
        contentHeight: folderList.implicitHeight + Theme.folderListTop
        clip: true
        LibraryFolderList {
            id: folderList
            objectName: "settingsFolders"
            x: Theme.contentInset
            y: Theme.folderListTop
            width: folderScroll.availableWidth - 2 * Theme.contentInset
            height: Math.max(implicitHeight, folderScroll.availableHeight - Theme.folderListTop)
            folders: screen.folders
        }
    }
}
