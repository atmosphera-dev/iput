// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

// Presentation only. The caller supplies text/actions and owns their effects.
OverlayDialog {
    id: dialog
    property bool wanted: false
    property var lines: []
    property var actions: []
    property bool showText: false
    property string closingAction: ""
    property bool modelClosing: false
    signal chosen(string action)
    signal dismissed()
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    implicitWidth: Theme.firstSyncDialogWidth
    titleSize: Theme.libraryTrashTitleSize
    titleInset: Theme.libraryTrashTitleInset
    titleLineHeight: Theme.libraryTrashTitleLineHeight
    cornerRadius: Theme.libraryTrashCornerRadius
    leftPadding: Theme.libraryTrashSideInset
    rightPadding: leftPadding
    topPadding: Theme.libraryTrashPathInset
    bottomPadding: Theme.pageBottom

    function syncVisibility() {
        if (wanted)
            open()
        else
            closeForUpdate()
    }
    function closeForUpdate() {
        if (!visible)
            return
        modelClosing = true
        close()
    }
    function chooseAction(action: string) {
        closingAction = action
        close()
    }
    function finishClose() {
        const action = closingAction
        const dismiss = !modelClosing && action === ""
        closingAction = ""
        modelClosing = false
        // Finish closing the old subject before its effect advances the queue.
        if (action !== "")
            chosen(action)
        else if (dismiss)
            dismissed()
        Qt.callLater(syncVisibility)
    }
    function focusPrimaryAction() {
        for (let index = 0; index < buttons.count; ++index) {
            if (actions[index]?.primary)
                buttons.itemAt(index)?.forceActiveFocus(Qt.PopupFocusReason)
        }
    }
    onWantedChanged: Qt.callLater(syncVisibility)
    Component.onCompleted: syncVisibility()
    onOpened: focusPrimaryAction()
    onClosed: finishClose()

    contentItem: ColumnLayout {
        spacing: Theme.libraryTrashPathInset
        Repeater {
            model: dialog.lines.length
            delegate: RowLayout {
                id: line
                required property int index
                readonly property var modelData: dialog.lines[index] ?? ({})
                readonly property color ink: modelData.danger ? Theme.dangerInk
                    : modelData.muted ? Theme.muted : Theme.ink
                visible: (modelData.text ?? "") !== ""
                Layout.fillWidth: true
                spacing: Theme.gap
                Impl.IconImage {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: Theme.icon
                    Layout.preferredHeight: Theme.icon
                    sourceSize: Qt.size(Theme.icon, Theme.icon)
                    source: line.modelData.glyph ?? ""
                    visible: (line.modelData.glyph ?? "") !== ""
                    color: line.ink
                }
                Text {
                    objectName: line.modelData.name ?? ""
                    Layout.fillWidth: true
                    text: line.modelData.text ?? ""
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: line.ink
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.bodySize
                }
            }
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            Layout.topMargin: Theme.rowPadding
            spacing: Theme.rowPadding
            Repeater {
                id: buttons
                model: dialog.actions.length
                delegate: ActionButton {
                    required property int index
                    readonly property var modelData: dialog.actions[index] ?? ({})
                    readonly property bool primary: modelData.primary ?? false
                    objectName: modelData.name ?? ""
                    implicitHeight: Theme.libraryTrashButtonSize
                    text: modelData.text ?? ""
                    glyph: modelData.glyph ?? ""
                    display: dialog.showText ? AbstractButton.TextBesideIcon
                        : AbstractButton.IconOnly
                    surface: primary ? palette.highlight : Theme.field
                    foreground: primary ? palette.highlightedText : Theme.ink
                    edge: primary ? AccentColors.line(palette.highlight) : Theme.buttonLine
                    onClicked: dialog.chooseAction(modelData.action)
                }
            }
        }
    }
}
