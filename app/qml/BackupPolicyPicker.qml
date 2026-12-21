// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

// Backup: Off / On connect / Before sync, set on the daemon.
ColumnLayout {
    id: choices
    required property DeviceHandle device
    enabled: device?.settingsReady ?? false
    spacing: Theme.hairGap

    Repeater {
        model: ChoiceCatalog.backupPolicies
        delegate: ChoiceRadio {
            required property int index
            required property var modelData
            text: modelData.name
            glyph: Theme.assets + ["i-database-off.svg", "i-plug-connected.svg", "i-refresh.svg"][index]
            checked: choices.device?.backupPolicy === modelData.key
            onClicked: choices.device?.setBackupPolicy(modelData.key)
        }
    }
}
