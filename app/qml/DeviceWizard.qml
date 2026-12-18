// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: wizard
    required property Device device
    required property ItemView folders
    required property color accent
    readonly property int step: device?.setupStep ?? 0
    readonly property string name: pendingName || (device?.suggestedName ?? "My iPod")
    readonly property color bodyColor: device?.bodyColor || Theme.sky
    readonly property color wheelColor: device?.wheelColor || Theme.wheel
    readonly property bool hasFolders: folders.rows.length > 0
    readonly property string plugAction: !hasFolders && device?.plugAction === "sync-eject"
        ? "open" : device?.plugAction ?? "open"
    property bool navigating: false
    property string pendingName: ""
    spacing: Theme.zero

    function goTo(next: int) {
        if (navigating || next === step || !device?.settingsReady || PortalChooser.busy)
            return
        navigating = true
        device.setSettings(step === 0 ? { name: name, setupStep: next } : { setupStep: next })
    }

    function finish() {
        if (!device?.settingsReady || navigating || PortalChooser.busy || !folders.loaded)
            return
        navigating = true
        device.setSettings({ name: name, plugAction: plugAction, setupCompleted: true })
    }

    function colorName(sample: color, isWheel: bool): string {
        if (isWheel ? sample === Theme.wheel : sample === Theme.sky)
            return isWheel ? "iPut White" : "iPut Sky"
        const colors = isWheel ? Palette.colors.wheel : Palette.colors.body
        return colors.find(color => color.hex.toLowerCase() === sample.toString().toLowerCase())?.label ?? sample.toString()
    }

    onDeviceChanged: {
        navigating = false
        pendingName = ""
    }
    Connections {
        target: wizard.device
        function onHasPendingSettingsChanged() {
            if (!wizard.device?.hasPendingSettings) {
                wizard.navigating = false
                wizard.pendingName = ""
            }
        }
    }

    component BodyText: Text {
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.bodySize
        textFormat: Text.PlainText
    }
    component Heading: BodyText {
        color: Theme.ink
        font.pixelSize: Theme.wizardTitleSize
        font.bold: true
        Accessible.role: Accessible.Heading
    }
    component LabelText: BodyText {
        color: Theme.ink
        font.bold: true
        elide: Text.ElideRight
    }
    component Rule: Rectangle {
        Layout.fillWidth: true
        implicitHeight: Theme.ruleWidth
        color: Theme.rule
    }
    component FieldRow: ColumnLayout {
        id: field
        required property string title
        property alias controls: values.data
        property bool divider: true
        spacing: Theme.zero
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.largeGap
            Layout.bottomMargin: Theme.largeGap
            spacing: Theme.rowGap
            LabelText { Layout.preferredWidth: Theme.folderTitleWidth; text: field.title }
            RowLayout { id: values; Layout.fillWidth: true }
        }
        Rule { visible: field.divider }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.contentInset
        Layout.rightMargin: Theme.contentInset
        spacing: Theme.hairGap
        Repeater {
            model: ["1. Meet your iPod", "2. Library", "3. Plug-in"]
            delegate: TabButton {
                id: tab
                required property string modelData
                required property int index
                readonly property bool selected: index === wizard.step
                enabled: !wizard.navigating && index <= (wizard.device?.furthestSetupStep ?? 0)
                checkable: false
                checked: selected
                text: modelData
                padding: Theme.headerPadding
                contentItem: BodyText {
                    text: tab.text
                    color: tab.selected ? Theme.ink : Theme.muted
                    font.bold: tab.selected
                }
                background: Rectangle {
                    color: tab.hovered && tab.enabled && !tab.selected ? Theme.hover : Theme.clear
                    border.color: Theme.orange
                    border.width: tab.visualFocus ? Theme.ruleWidth : Theme.zero
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                        height: Theme.tabBar
                        color: wizard.accent
                        visible: tab.selected
                    }
                }
                onClicked: wizard.goTo(index)
                Keys.onReturnPressed: tab.click()
                Keys.onEnterPressed: tab.click()
            }
        }
        Item { Layout.fillWidth: true }
        LabelText { text: "Step " + (wizard.step + 1) + " of 3" }
    }
    Rule {}

    ScrollView {
        id: scroll
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        contentWidth: availableWidth
        contentHeight: form.implicitHeight + 2 * Theme.wizardSectionGap
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            id: form
            x: Theme.contentInset
            y: Theme.wizardSectionGap
            width: scroll.availableWidth - 2 * Theme.contentInset
            spacing: Theme.wizardSectionGap

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.tinyGap
                Heading { text: ["Meet your iPod", "Choose your Library", "When you plug in"][wizard.step] }
                BodyText {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: wizard.step === 0
                        ? [wizard.device?.modelName, wizard.device?.capacityText].filter(value => !!value).join(", ")
                        : wizard.step === 1
                            ? "Pick the folders iPut should look in for songs and videos. You can add more later."
                            : "Choose what happens next time you connect this iPod. You can change this in Settings."
                }
            }

            Loader {
                Layout.fillWidth: true
                sourceComponent: [personalize, library, plugIn][wizard.step]
                onLoaded: {
                    const viewport = scroll.contentItem as Flickable
                    if (viewport)
                        viewport.contentY = viewport.originY
                }
            }
        }
    }

    Component {
        id: personalize
        RowLayout {
            spacing: Theme.wizardSectionGap
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.zero
                FieldRow {
                    Layout.fillWidth: true
                    title: "Friendly name"
                    controls: TextField {
                        id: nameField
                        property bool edited: false
                        property string draft: ""
                        Layout.preferredWidth: Theme.nameWidth
                        implicitHeight: Theme.buttonHeight
                        leftPadding: Theme.rowPadding
                        rightPadding: leftPadding
                        text: edited ? draft : wizard.name
                        enabled: wizard.device?.settingsReady ?? false
                        color: Theme.ink
                        selectByMouse: true
                        Accessible.name: "Friendly name"
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.bodySize
                        onTextEdited: {
                            draft = text
                            edited = true
                            const name = draft.trim()
                            if (name !== "") {
                                wizard.pendingName = name
                                wizard.device?.setSetting("name", name)
                            }
                        }
                        onEditingFinished: edited = false
                        background: InputFrame { focused: nameField.activeFocus }
                    }
                }
                FieldRow {
                    Layout.fillWidth: true
                    title: "Device color"
                    controls: ColorPicker {
                        device: wizard.device
                        part: "body"
                        title: "Device color"
                        defaultName: "iPut Sky"
                        defaultColor: Theme.sky
                        value: wizard.bodyColor
                        onPicked: hex => wizard.device?.setSetting("bodyColor", hex)
                    }
                }
                FieldRow {
                    Layout.fillWidth: true
                    title: "Click wheel color"
                    controls: ColorPicker {
                        device: wizard.device
                        part: "wheel"
                        title: "Click wheel color"
                        defaultName: "iPut White"
                        defaultColor: Theme.wheel
                        value: wizard.wheelColor
                        onPicked: hex => wizard.device?.setSetting("wheelColor", hex)
                    }
                }
                FieldRow {
                    Layout.fillWidth: true
                    title: "Use color from"
                    divider: false
                    controls: AccentPicker {
                        device: wizard.device
                        bodyColor: wizard.bodyColor
                        wheelColor: wizard.wheelColor
                    }
                }
            }
            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                Layout.fillWidth: true
                spacing: Theme.rowPadding
                IpodDrawing {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredHeight: Theme.previewHeight
                    bodyColor: wizard.bodyColor
                    wheelColor: wizard.wheelColor
                    accentColor: wizard.accent
                }
                BodyText { Layout.alignment: Qt.AlignHCenter; text: "Live preview" }
            }
        }
    }

    Component {
        id: library
        RowLayout {
            spacing: Theme.settingsGap
            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                Layout.fillWidth: true
                spacing: Theme.largeGap
                LabelText { text: "Library folders"; font.pixelSize: Theme.statusSize }
                Repeater {
                    model: wizard.folders.rows
                    delegate: FolderRow {
                        id: folder
                        required property var modelData
                        Layout.fillWidth: true
                        entry: modelData
                        actions: ActionButton {
                            text: "Remove"
                            quiet: true
                            onClicked: wizard.folders.removeFolder(folder.modelData.id)
                        }
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.minimumWidth: adder.implicitWidth + 2 * Theme.pageBottom
                    implicitHeight: adder.implicitHeight + 2 * Theme.pageBottom
                    color: Theme.field
                    radius: Theme.buttonRadius
                    border.color: Theme.buttonLine
                    border.width: Theme.ruleWidth
                    ColumnLayout {
                        id: adder
                        anchors.fill: parent
                        anchors.margins: Theme.pageBottom
                        spacing: Theme.largeGap
                        BodyText {
                            Layout.fillWidth: true
                            text: wizard.folders.readError || (wizard.hasFolders ? "Add another folder" : "No Library folders yet.")
                            elide: Text.ElideRight
                        }
                        AddFolderControl { folders: wizard.folders }
                    }
                }
            }
            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: Theme.wizardFramingWidth
                Layout.maximumWidth: Theme.wizardFramingWidth
                spacing: Theme.largeGap
                LabelText { text: "Video framing"; font.pixelSize: Theme.statusSize }
                VideoFramingCards {
                    Layout.fillWidth: true
                    value: wizard.device?.videoFraming ?? ""
                    enabled: wizard.device?.settingsReady ?? false
                    onPicked: value => wizard.device?.setSetting("videoFraming", value)
                }
                BodyText {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 0
                    wrapMode: Text.WordWrap
                    text: "Fill crops the sides of wide videos. Show the whole picture adds black bars above and below."
                }
            }
        }
    }

    Component {
        id: plugIn
        RowLayout {
            spacing: Theme.settingsGap
            PlugActionPicker {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                value: wizard.plugAction
                detailed: true
                syncAllowed: wizard.hasFolders
                enabled: wizard.device?.settingsReady ?? false
                onPicked: value => wizard.device?.setSetting("plugAction", value)
            }
            Rectangle {
                Layout.preferredWidth: Theme.nameWidth + 2 * Theme.contentInset
                Layout.alignment: Qt.AlignTop
                implicitHeight: summary.implicitHeight + 2 * Theme.pageBottom
                radius: Theme.buttonRadius
                color: Theme.field
                border.color: Theme.buttonLine
                border.width: Theme.ruleWidth
                ColumnLayout {
                    id: summary
                    anchors.fill: parent
                    anchors.margins: Theme.pageBottom
                    spacing: Theme.largeGap
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.largeGap
                        IpodDrawing {
                            mini: true
                            bodyColor: wizard.bodyColor
                            wheelColor: wizard.wheelColor
                            accentColor: wizard.accent
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.tinyGap
                            LabelText { Layout.fillWidth: true; text: wizard.name; font.pixelSize: Theme.statusSize }
                            BodyText { Layout.fillWidth: true; text: wizard.device?.modelName ?? ""; elide: Text.ElideRight }
                        }
                    }
                    Rule {}
                    Repeater {
                        model: [
                            { label: "Device color", value: wizard.colorName(wizard.bodyColor, false), sample: wizard.bodyColor },
                            { label: "Click wheel color", value: wizard.colorName(wizard.wheelColor, true), sample: wizard.wheelColor },
                            { label: "Library folders", value: IputBus.librarySummary },
                            { label: "Video framing", value: Theme.videoFramingChoices.find(choice => choice.key === wizard.device?.videoFraming)?.name ?? "" },
                            { label: "When plugged in", value: Theme.plugActions.find(choice => choice.key === wizard.plugAction)?.name ?? "" }
                        ]
                        delegate: RowLayout {
                            id: entry
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: Theme.gap
                            BodyText { Layout.preferredWidth: Theme.folderTitleWidth; text: entry.modelData.label }
                            Rectangle {
                                visible: entry.modelData.sample !== undefined
                                implicitWidth: Theme.largeGap
                                implicitHeight: implicitWidth
                                radius: implicitWidth
                                color: entry.modelData.sample ?? Theme.clear
                                border.width: Theme.ruleWidth
                                border.color: Theme.swatchEdge(color)
                            }
                            LabelText { Layout.fillWidth: true; text: entry.modelData.value }
                        }
                    }
                }
            }
        }
    }

    BackgroundProgressStrip {
        Layout.fillWidth: true
        device: wizard.device
        accent: wizard.accent
        backupHint: "Safe to finish setup while this runs"
    }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: navigation.implicitHeight
        color: Theme.page
        ColumnLayout {
            id: navigation
            anchors.fill: parent
            spacing: Theme.zero
            Rule {}
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.contentInset
                Layout.rightMargin: Theme.contentInset
                Layout.topMargin: Theme.buttonPadding
                Layout.bottomMargin: Theme.buttonPadding
                spacing: Theme.largeGap
                ActionButton {
                    text: "Back"
                    visible: wizard.step > 0
                    enabled: !wizard.navigating && !PortalChooser.busy
                    onClicked: wizard.goTo(wizard.step - 1)
                }
                BodyText {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    text: wizard.device?.settingsError || (wizard.device?.runningJob?.kind === "backup"
                        ? "Keep your iPod plugged in until the backup finishes." : "")
                }
                ActionButton {
                    text: "Skip for now"
                    visible: wizard.step === 1
                    enabled: !wizard.navigating && !PortalChooser.busy && (wizard.device?.settingsReady ?? false)
                    onClicked: wizard.goTo(2)
                }
                ActionButton {
                    Layout.minimumWidth: Theme.folderTitleWidth
                    Layout.maximumWidth: Theme.nameWidth
                    text: wizard.step === 2 ? "Start using " + wizard.name : "Next"
                    surface: Theme.sky
                    foreground: Theme.skyInk
                    edge: Theme.accentLine
                    font.bold: true
                    enabled: !wizard.navigating && !PortalChooser.busy && (wizard.device?.settingsReady ?? false)
                        && (wizard.step !== 2 || wizard.folders.loaded)
                    onClicked: {
                        if (wizard.step === 2)
                            wizard.finish()
                        else
                            wizard.goTo(wizard.step + 1)
                    }
                }
            }
        }
    }
}
