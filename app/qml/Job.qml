// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import DBus 1.0 as Bus
import IPut.App as App

Item {
    id: job
    required property string owner
    required property string objectPath
    property var outcome: null
    readonly property string kind: remote["kind"] ?? ""
    readonly property string devicePath: String(remote["device"] ?? "")
    readonly property bool running: remote["state"] === "running" && outcome === null
    readonly property real progress: remote["progress"] ?? -1
    readonly property string progressText: remote["progressText"] ?? ""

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
        function onIntrospectionCompleted() {
            // dbusqml has inserted GetAll's values before this signal.
            const state = remote["state"]
            if (!state)
                job.markMissing()
            else
                job.finish(state, remote["message"] ?? "")
        }
        function onSignalReceived(name, args) {
            if (name === "Finished")
                job.finish(args[0], args[2] ?? "")
        }
    }
}
