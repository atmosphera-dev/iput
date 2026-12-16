// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import DBus 1.0 as Bus
import IPut.App as App

Item {
    id: job
    required property string owner
    required property string objectPath
    property var outcome: null
    readonly property real progress: remote.status === Bus.DBus.Ready ? remote["progress"] ?? -1 : -1

    function finish(state, message) {
        if (outcome === null && ["done", "failed", "cancelled", "unknown"].includes(state))
            outcome = { state: state, message: message }
    }

    function markMissing() { finish("unknown", "") }

    Bus.DBus {
        id: remote
        connection: Bus.SessionBus
        service: job.owner
        path: job.objectPath
        iface: App.BusNames.job
    }
    Connections {
        target: remote
        function onStatusChanged() {
            if (remote.status === Bus.DBus.Ready) {
                const state = remote["state"]
                if (!state)
                    job.markMissing()
                else
                    job.finish(state, remote["message"] ?? "")
            } else if (remote.status === Bus.DBus.Error) {
                job.markMissing()
            }
        }
        function onSignalReceived(name, args) {
            if (name === "Finished")
                job.finish(args[0], args[2] ?? "")
        }
    }
}
