// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: wizard
    required property DeviceHandle device
    required property BrowserModel folders
    readonly property int step: setup.step
    readonly property string name: setup.name
    readonly property color bodyColor: device?.bodyColor || Theme.defaultBody
    readonly property color wheelColor: device?.wheelColor || Theme.wheel
    readonly property bool hasFolders: folders.hasRows
    spacing: Theme.zero

    SetupWizard {
        id: setup
        device: wizard.device
        folders: wizard.folders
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

    DeviceProblems { Layout.fillWidth: true; device: wizard.device }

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
                enabled: setup.reachableTabs[index]
                checkable: false
                checked: selected
                text: modelData
                padding: Theme.headerPadding
                Accessible.name: text
                AppToolTip { text: tab.text; visible: tab.hovered || tab.visualFocus }
                contentItem: Item {
                    implicitWidth: Theme.tabIcon
                    implicitHeight: Theme.tabIcon
                    Impl.IconImage {
                        anchors.centerIn: parent
                        width: Theme.tabIcon
                        height: width
                        source: Theme.assets + ["i-device-mobile.svg", "i-folder.svg", "i-plug.svg"][tab.index]
                        color: tab.selected ? Theme.ink : Theme.muted
                    }
                }
                background: Rectangle {
                    color: tab.hovered && tab.enabled && !tab.selected ? Theme.hover : Theme.clear
                    border.color: AccentColors.mark(tab.palette.highlight, Theme.page)
                    border.width: tab.visualFocus ? Theme.ruleWidth : Theme.zero
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                        height: Theme.tabBar
                        color: AccentColors.mark(tab.palette.highlight, Theme.page)
                        visible: tab.selected
                    }
                }
                onClicked: setup.selectTab(index)
                Keys.onReturnPressed: tab.click()
                Keys.onEnterPressed: tab.click()
            }
        }
        Item { Layout.fillWidth: true }
        LabelText { text: "Step " + (wizard.step + 1) + " of 3" }
    }
    Rule {}

    AppScrollView {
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
                FormRow {
                    Layout.fillWidth: true
                    label: "Friendly name"
                    controls: AppTextField {
                        id: nameField
                        Layout.preferredWidth: Theme.nameWidth
                        text: setup.nameText
                        enabled: wizard.device?.settingsReady ?? false
                        Accessible.name: "Friendly name"
                        onTextEdited: setup.editName(text)
                        onEditingFinished: setup.finishNameEditing()
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "Device color"
                    verticalPadding: Theme.gap
                    controls: ColorPicker {
                        device: wizard.device
                        part: "body"
                        title: "Device color"
                        defaultName: "iPut Sky"
                        defaultColor: Theme.defaultBody
                        value: wizard.bodyColor
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "Click wheel color"
                    verticalPadding: Theme.gap
                    controls: ColorPicker {
                        device: wizard.device
                        part: "wheel"
                        title: "Click wheel color"
                        defaultName: "iPut White"
                        defaultColor: Theme.wheel
                        value: wizard.wheelColor
                    }
                }
                FormRow {
                    Layout.fillWidth: true
                    label: "Use color from"
                    divider: false
                    controls: AccentPicker {
                        device: wizard.device
                        bodyColor: wizard.bodyColor
                        wheelColor: wizard.wheelColor
                    }
                }
            }
            DevicePreviewColumn {
                bodyColor: wizard.bodyColor
                wheelColor: wizard.wheelColor
                accentColor: wizard.device?.accentColor || wizard.bodyColor
            }
        }
    }

    Component {
        id: library
        GridLayout {
            id: libraryForm
            columns: width >= Theme.wizardLibraryTwoColumnWidth ? 2 : 1
            columnSpacing: Theme.settingsGap
            rowSpacing: Theme.settingsGap
            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                Layout.fillWidth: true
                spacing: Theme.largeGap
                LabelText { text: "Library folders"; font.pixelSize: Theme.statusSize }
                Repeater {
                    model: wizard.folders
                    delegate: FolderRow {
                        id: folder
                        required property browserRow rowInfo
                        Layout.fillWidth: true
                        entry: rowInfo
                        actions: ActionButton {
                            text: "Remove"
                            glyph: Theme.assets + "i-folder-minus.svg"
                            quiet: true
                            onClicked: wizard.folders.removeFolder(folder.entry.id)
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
                    onPicked: value => wizard.device?.setVideoFraming(value)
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
                value: setup.plugAction
                detailed: true
                disabledIndex: setup.blockedPlugChoice
                disabledDetail: "Sync and eject needs a Library folder."
                enabled: wizard.device?.settingsReady ?? false
                onPicked: value => setup.pickPlugAction(value)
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
                            accentColor: wizard.device?.accentColor || wizard.bodyColor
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
                            { label: "Device color", value: setup.colorName("body", wizard.bodyColor, Theme.defaultBody, Palette.colors.body), sample: wizard.bodyColor },
                            { label: "Click wheel color", value: setup.colorName("wheel", wizard.wheelColor, Theme.wheel, Palette.colors.wheel), sample: wizard.wheelColor },
                            { label: "Library folders", value: AppSession.librarySummary },
                            { label: "Video framing", value: setup.framingLabel },
                            { label: "When plugged in", value: setup.plugActionLabel }
                        ]
                        delegate: RowLayout {
                            id: entry
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: Theme.gap
                            BodyText { Layout.preferredWidth: Theme.folderTitleWidth; text: entry.modelData.label }
                            Rectangle {
                                opacity: entry.modelData.sample !== undefined ? 1 : 0
                                implicitWidth: Theme.largeGap
                                implicitHeight: implicitWidth
                                radius: implicitWidth
                                color: entry.modelData.sample ?? Theme.clear
                                border.width: Theme.ruleWidth
                                border.color: AccentColors.swatchEdge(color, Theme.swatchOutlineTint)
                            }
                            LabelText { Layout.fillWidth: true; text: entry.modelData.value }
                        }
                    }
                }
            }
        }
    }

    ListFooterBar {
        Layout.fillWidth: true
        leadingContent: Component {
            RowLayout {
                spacing: Theme.largeGap
                ActionButton {
                    text: "Back"
                    glyph: Theme.assets + "i-arrow-left.svg"
                    visible: wizard.step > 0
                    enabled: setup.backEnabled
                    onClicked: setup.back()
                }
                BodyText {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    text: (wizard.device?.settingsError || (wizard.step === 2 ? wizard.folders.readError : "")) ?? ""
                }
                ActionButton {
                    visible: wizard.step === 2 && wizard.folders.readError !== ""
                    text: "Retry"
                    glyph: Theme.assets + "i-refresh.svg"
                    onClicked: wizard.folders.reload()
                }
            }
        }
        actions: [
                ActionButton {
                    text: "Skip for now"
                    glyph: Theme.assets + "i-player-track-next.svg"
                    visible: wizard.step === 1
                    enabled: setup.skipEnabled
                    onClicked: setup.skip()
                },
                ActionButton {
                    Layout.minimumWidth: Theme.folderTitleWidth
                    Layout.maximumWidth: Theme.nameWidth
                    text: wizard.step === 2 ? "Start using " + wizard.name : "Next"
                    glyph: Theme.assets + (wizard.step === 2 ? "i-check.svg" : "i-arrow-right.svg")
                    surface: palette.highlight
                    foreground: palette.highlightedText
                    edge: AccentColors.line(palette.highlight)
                    font.bold: true
                    enabled: setup.continueEnabled
                    onClicked: setup.advance()
                }
        ]
    }
}
