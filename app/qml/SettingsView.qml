// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Dialogs
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: screen
    required property var devices
    required property ItemView folders
    required property AppIcon appIcon
    property string sectionPath: devices[0] ?? ""
    readonly property Device device: IputBus.deviceAt(sectionPath)
    readonly property color bodyColor: device && device.bodyColor ? device.bodyColor : Theme.sky
    readonly property color wheelColor: device && device.wheelColor ? device.wheelColor : Theme.wheel
    readonly property color accent: device && device.accentColor ? device.accentColor : bodyColor
    spacing: Theme.zero

    component FormRow: ColumnLayout {
        id: field
        required property string label
        property int labelLineHeight: 0
        property int labelInset: 0
        property bool divider: true
        property int verticalPadding: Theme.buttonPadding
        property alias controls: values.data
        spacing: Theme.zero
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: field.verticalPadding
            Layout.bottomMargin: field.verticalPadding
            spacing: Theme.pageBottom
            Text {
                Layout.preferredWidth: Theme.settingsLabelWidth
                Layout.alignment: field.labelLineHeight > 0 || field.labelInset > 0 ? Qt.AlignTop : Qt.AlignVCenter
                Layout.preferredHeight: field.labelLineHeight > 0 ? field.labelLineHeight : implicitHeight
                Layout.topMargin: field.labelInset
                verticalAlignment: Text.AlignVCenter
                text: field.label
                color: Theme.ink
                font.family: Theme.fontFamily
                font.pixelSize: Theme.bodySize
                font.bold: true
            }
            RowLayout { id: values; Layout.fillWidth: true; spacing: Theme.gap }
        }
        Rectangle { visible: field.divider; Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }
    }

    component Radio: RadioButton {
        id: radio
        checkable: false
        autoExclusive: false
        implicitHeight: Theme.radioHeight
        padding: Theme.zero
        spacing: Theme.mediumGap
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
        indicator: Rectangle {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            implicitWidth: Theme.tabIcon
            implicitHeight: Theme.tabIcon
            radius: Theme.tabIcon
            color: Theme.clear
            border.width: Theme.ruleWidth
            border.color: radio.visualFocus ? Theme.orange : radio.checked ? Theme.ink : Theme.ruleStrong
            Rectangle {
                anchors.centerIn: parent
                width: Theme.summaryBottom
                height: width
                radius: width
                color: Theme.ink
                visible: radio.checked
            }
        }
        contentItem: Text {
            leftPadding: radio.indicator.width + radio.spacing
            verticalAlignment: Text.AlignVCenter
            color: Theme.ink
            text: radio.text
            font: radio.font
        }
        Keys.onReturnPressed: radio.click()
        Keys.onEnterPressed: radio.click()
    }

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
            IconChoice {}
        }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: Theme.ruleWidth; color: Theme.rule }

    component IconChoice: RowLayout {
        spacing: Theme.gap
        Text { text: "App icon"; color: Theme.ink; font.family: Theme.fontFamily; font.pixelSize: Theme.bodySize; font.bold: true }
        Repeater {
            model: [{ key: "plastic", label: "Plastic" }, { key: "neon", label: "Neon" },
                    { key: "drawing", label: "Drawing" }]
            delegate: ActionButton {
                id: choice
                required property var modelData
                text: modelData.label
                checkable: false
                checked: IputBus.appIconStyle === modelData.key
                enabled: IputBus.appSettingsReady
                leftPadding: Theme.zero
                rightPadding: Theme.buttonPadding
                topPadding: Theme.zero
                onClicked: IputBus.setAppIconStyle(modelData.key)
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
                    Text { text: choice.text; color: choice.displayInk; font: choice.font }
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
            property Device sourceDevice: null
            property bool selected: (sourceDevice?.objectPath ?? "") === (screen.device?.objectPath ?? "")
            checkable: false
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
                    bodyColor: section.sourceDevice && section.sourceDevice.bodyColor ? section.sourceDevice.bodyColor : Theme.sky
                    wheelColor: section.sourceDevice && section.sourceDevice.wheelColor ? section.sourceDevice.wheelColor : Theme.wheel
                }
                Impl.IconImage {
                    visible: section.sourceDevice === null
                    Layout.preferredWidth: Theme.tabIcon
                    Layout.preferredHeight: Theme.tabIcon
                    color: Theme.muted
                    source: Theme.assets + "i-folder.svg"
                }
                Text { text: section.text; color: section.selected ? Theme.ink : Theme.muted; font.family: Theme.fontFamily; font.pixelSize: Theme.bodySize; font.bold: section.selected }
            }
            background: Rectangle {
                color: Theme.clear
                border.width: section.visualFocus ? Theme.ruleWidth : Theme.zero
                border.color: Theme.orange
                Rectangle {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: Theme.tabBar
                    color: section.sourceDevice ? screen.accent : Theme.ink
                    visible: section.selected
                }
            }
            onClicked: screen.sectionPath = sourceDevice?.objectPath ?? ""
            Keys.onReturnPressed: section.click()
            Keys.onEnterPressed: section.click()
        }
        Section { text: "Library folders" }
        Repeater {
            model: screen.devices
            Section {
                id: tab
                required property string modelData
                sourceDevice: IputBus.deviceAt(modelData)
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
        ScrollBar.horizontal: ScrollBar {}
        ScrollBar.vertical: ScrollBar {}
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
                    text: screen.device?.settingsError ?? ""
                    visible: text !== ""
                    color: Theme.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "Name"
                    controls: TextField {
                        id: nameField
                        readonly property Device device: screen.device
                        property Device editDevice: null
                        property string draft: ""
                        readonly property string committedName: device?.name ?? ""
                        Layout.preferredWidth: Theme.nameWidth
                        implicitHeight: Theme.buttonHeight
                        leftPadding: Theme.rowPadding
                        rightPadding: leftPadding
                        enabled: device?.settingsReady ?? false
                        text: editDevice ? draft : committedName
                        color: Theme.ink
                        selectByMouse: true
                        Accessible.name: "Name"
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.bodySize
                        function resetEdit() {
                            editDevice = null
                            draft = ""
                        }
                        onDeviceChanged: resetEdit()
                        onTextEdited: {
                            draft = text
                            editDevice = device
                        }
                        onEditingFinished: {
                            const value = text
                            const target = editDevice === device ? editDevice : null
                            resetEdit()
                            if (target && value !== committedName)
                                target.setSetting("name", value)
                        }
                        Keys.onEscapePressed: resetEdit()
                        background: InputFrame { focused: nameField.activeFocus }
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: screen.device?.appearanceLabels.body ?? ""
                    verticalPadding: Theme.gap
                    controls: ColorPicker {
                        device: screen.device
                        part: "body"; title: screen.device?.appearanceLabels.body ?? ""; defaultName: "iPut Sky"
                        defaultColor: Theme.sky; value: screen.bodyColor
                        onPicked: hex => screen.device?.setSetting("bodyColor", hex)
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
                        onPicked: hex => screen.device?.setSetting("wheelColor", hex)
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: screen.device?.appearanceLabels.accent ?? ""
                    labelLineHeight: Theme.buttonHeight
                    controls: ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.gap
                        RowLayout {
                            spacing: Theme.gap
                            Repeater {
                                model: [{ key: "body", name: "Device", sample: screen.bodyColor },
                                        { key: "wheel", name: "Click wheel", sample: screen.wheelColor }]
                                delegate: ActionButton {
                                    id: accentButton
                                    required property var modelData
                                    text: modelData.name
                                    checkable: false
                                    enabled: screen.device?.settingsReady ?? false
                                    checked: screen.device !== null && screen.device.accent === modelData.key
                                    contentItem: RowLayout {
                                        spacing: Theme.gap
                                        Rectangle { Layout.preferredWidth: Theme.largeGap; Layout.preferredHeight: Theme.largeGap; radius: Theme.largeGap; color: accentButton.modelData.sample; border.width: Theme.ruleWidth; border.color: Theme.swatchEdge(color) }
                                        Text { text: accentButton.text; color: Theme.ink; font: accentButton.font }
                                    }
                                    onClicked: screen.device?.setSetting("accent", modelData.key)
                                }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: screen.device?.appearanceLabels.credit ?? ""
                            elide: Text.ElideRight
                            color: Theme.muted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.smallSize
                        }
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "When plugged in"
                    labelLineHeight: Theme.radioHeight
                    controls: ColumnLayout {
                        spacing: Theme.hairGap
                        Repeater {
                            model: [{ key: "nothing", name: "Do nothing" }, { key: "open", name: "Open iPut" }, { key: "sync-eject", name: "Sync and eject" }]
                            delegate: Radio {
                                required property var modelData
                                text: modelData.name
                                enabled: screen.device?.settingsReady ?? false
                                checked: screen.device !== null && screen.device.plugAction === modelData.key
                                onClicked: screen.device?.setSetting("plugAction", modelData.key)
                            }
                        }
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "Video framing"
                    labelInset: Theme.frameCardInset
                    divider: false
                    controls: RowLayout {
                        spacing: Theme.rowGap
                        Layout.fillWidth: false
                        uniformCellSizes: true
                        Repeater {
                            model: [{ key: "fill", name: "Fill the screen", crop: true }, { key: "whole", name: "Show the whole picture", crop: false }]
                            delegate: ActionButton {
                                id: frame
                                required property var modelData
                                Layout.fillWidth: true
                                Layout.minimumWidth: implicitWidth
                                text: modelData.name
                                checkable: false
                                enabled: screen.device?.settingsReady ?? false
                                checked: screen.device !== null && screen.device.videoFraming === modelData.key
                                topPadding: Theme.frameCardInset
                                bottomPadding: Theme.tinyGap
                                contentItem: ColumnLayout {
                                    spacing: Theme.gap
                                    Rectangle {
                                        Layout.alignment: Qt.AlignHCenter
                                        Layout.preferredWidth: Theme.frameWidth
                                        Layout.preferredHeight: Theme.frameHeight
                                        color: Theme.letterbox
                                        radius: Theme.artRadius
                                        Image {
                                            anchors.fill: parent
                                            source: Theme.assets + "scene.svg"
                                            fillMode: frame.modelData.crop ? Image.PreserveAspectCrop : Image.PreserveAspectFit
                                            clip: true
                                        }
                                    }
                                    Radio {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: frame.text
                                        checked: frame.checked
                                        enabled: false
                                        focusPolicy: Qt.NoFocus
                                    }
                                }
                                onClicked: screen.device?.setSetting("videoFraming", modelData.key)
                            }
                        }
                    }
                }
            }
            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: Theme.largeGap
                Layout.rightMargin: Theme.contentInset
                Layout.preferredWidth: Theme.settingsPreviewWidth
                spacing: Theme.rowPadding
                IpodDrawing {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredHeight: Theme.previewHeight
                    bodyColor: screen.bodyColor
                    wheelColor: screen.wheelColor
                    accentColor: screen.accent
                }
                Text { Layout.alignment: Qt.AlignHCenter; text: "Preview"; color: Theme.muted; font.family: Theme.fontFamily; font.pixelSize: Theme.labelSize }
            }
        }
    }

    ScrollView {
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
            ActionButton {
                Layout.leftMargin: Theme.contentInset
                Layout.topMargin: Theme.bandTop
                text: "Add folder..."
                enabled: screen.folders.ready
                onClicked: folderDialog.chooseFolder()
            }
            Text {
                Layout.leftMargin: Theme.contentInset
                visible: text !== ""
                text: screen.folders.readError
                font.family: Theme.fontFamily
                font.pixelSize: Theme.bodySize
                color: Theme.ink
            }
            Text {
                Layout.leftMargin: Theme.contentInset
                visible: screen.folders.loaded && !screen.folders.hasRows
                text: "No library folders yet."
                font.family: Theme.fontFamily
                font.pixelSize: Theme.bodySize
                color: Theme.muted
            }
            Repeater {
                model: screen.folders.rows
                FolderRow {
                    id: folder
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.contentInset
                    Layout.rightMargin: Theme.contentInset
                    entry: modelData
                    actions: [
                        ComboBox {
                            id: kind
                            readonly property int committedIndex: folder.modelData.videoKind === "movies" ? 1 : 0
                            model: ["Music videos", "Movies"]
                            currentIndex: committedIndex
                            onActivated: index => {
                                currentIndex = Qt.binding(() => kind.committedIndex)
                                screen.folders.changeVideoKind(folder.modelData.id, index === 1 ? "movies" : "music-videos")
                            }
                        },
                        ActionButton { text: "Remove"; quiet: true; onClicked: screen.folders.removeFolder(folder.modelData.id) }
                    ]
                }
            }
        }
    }
    FolderDialog {
        id: folderDialog
        title: "Add folder..."
        property string owner: ""
        readonly property bool currentSession: owner !== "" && owner === IputBus.owner && screen.folders.ready

        function chooseFolder() {
            owner = IputBus.owner
            if (currentSession)
                open()
        }

        onCurrentSessionChanged: {
            if (!currentSession && visible)
                close()
        }
        onAccepted: {
            if (currentSession)
                screen.folders.addFolder(decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, "")),
                                         "music-videos")
        }
    }
}
