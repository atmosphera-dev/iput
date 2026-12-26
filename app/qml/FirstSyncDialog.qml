// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import IPut.App

DeviceChoiceDialog {
    id: dialog
    objectName: "firstSyncDialog"
    required property DeviceHandle device
    readonly property var choice: device?.firstSyncDialog ?? ({})
    title: choice.title ?? ""
    wanted: device?.firstSyncOpen ?? false
    lines: [
        {name: "firstSyncBackupText", glyph: Theme.assets + "i-arrow-down.svg", text: choice.backupText},
        {name: "firstSyncSyncText", glyph: Theme.assets + "i-refresh.svg", text: choice.syncText},
        {name: "firstSyncWarning", glyph: Theme.assets + "i-alert-triangle.svg", text: choice.warningText, danger: true}
    ]
    actions: [
        {action: "cancel", text: choice.cancelLabel, glyph: Theme.assets + "i-close.svg"},
        {action: "sync-now", name: "firstSyncNow", text: choice.syncNowLabel, glyph: Theme.assets + "i-refresh.svg"},
        {action: "backup-first", name: "firstSyncBackupFirst", text: choice.backupFirstLabel, glyph: Theme.assets + "i-arrow-down.svg", primary: true}
    ]
    function choose(action: string) {
        if (action === "cancel")
            device?.dismissFirstSync()
        else
            device?.chooseFirstSync(action)
    }
    onChosen: action => choose(action)
    onDismissed: device?.dismissFirstSync()
}
