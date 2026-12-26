// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import IPut.App

DeviceChoiceDialog {
    id: dialog
    objectName: "firstImportDialog"
    required property DeviceHandle device
    property bool permitted: true
    // Keep the action target stable while AppSession advances its pending queue.
    property DeviceHandle promptDevice: null
    readonly property var choice: promptDevice?.firstImportDialog ?? ({})
    title: choice.title ?? ""
    wrapTitle: true
    showText: true
    wanted: permitted && (device?.firstImportOpen ?? false)
    onAboutToShow: promptDevice = device
    function refreshDevice() {
        if (visible && promptDevice !== device)
            closeForUpdate()
    }
    onDeviceChanged: Qt.callLater(refreshDevice)
    lines: [
        {name: "firstImportSummary", glyph: Theme.assets + "i-arrow-down.svg", text: choice.summary},
        {name: "firstImportBackup", glyph: Theme.assets + "i-clock.svg", text: choice.backup},
        {name: "firstImportDetail", text: choice.detail, muted: true}
    ]
    actions: [
        {action: "eject", name: "firstImportEject", text: choice.ejectLabel, glyph: Theme.assets + "i-player-eject.svg"},
        {action: "later", name: "firstImportLater", text: choice.laterLabel, glyph: Theme.assets + "i-clock.svg"},
        {action: "start", name: "firstImportStart", text: choice.startLabel, glyph: Theme.assets + "i-arrow-down.svg", primary: true}
    ]
    onChosen: action => promptDevice?.chooseFirstImport(action)
    onDismissed: promptDevice?.dismissFirstImport()
}
