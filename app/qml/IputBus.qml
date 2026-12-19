// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
pragma Singleton
import QtQuick
import QtQml.Models
import DBus 1.0 as Bus
import IPut.App as App

Item {
    id: bus
    property string owner: ""
    property int ownerGeneration: 0
    property App.IputSession session: null
    readonly property bool available: Bus.SessionBus.connected && owner !== ""
    readonly property bool ready: available && session?.owner === owner && session.ready
    readonly property Bus.DBus endpoint: ready ? session.endpoint : null
    readonly property string librarySummary: ready ? session.librarySummary : ""
    readonly property string appIconStyle: ready ? session.appIconStyle : ""
    readonly property bool appSettingsReady: ready && session.settingsRevision !== "" && appIconStyle !== ""
    readonly property var devices: ready ? session.devicePaths : []
    readonly property App.Job libraryScanJob: ready ? session.libraryScanJob : null
    readonly property ListModel notices: noticesModel
    signal reloadLists()

    function notify(label, message) {
        noticesModel.append({ message: label + ": " + message })
    }

    function activate() {
        if (Bus.SessionBus.connected && owner === "")
            Bus.SessionBus.asyncCall({ service: App.BusNames.service, path: App.BusNames.root,
                                   iface: App.BusNames.introspectable, member: "Introspect" })
    }

    function changeOwner(next) {
        ++ownerGeneration
        if (owner === next)
            return
        const needsReload = session?.retire() ?? false
        owner = next
        if (needsReload && next === "")
            Qt.callLater(activate)
    }

    function seedOwner() {
        const generation = ownerGeneration
        const reply = Bus.SessionBus.asyncCall({ service: App.BusNames.busDaemon, path: App.BusNames.busDaemonPath,
                                           iface: App.BusNames.busDaemon, member: "GetNameOwner",
                                           arguments: [App.BusNames.service], autoStart: false })
        reply.finished.connect(() => {
            if (generation !== bus.ownerGeneration || !Bus.SessionBus.connected)
                return
            if (!reply.isError && typeof reply.value === "string" && reply.value.startsWith(":"))
                bus.changeOwner(reply.value)
            else
                bus.activate()
        })
    }

    function devicePath(guid) {
        const path = App.BusNames.devices + guid
        return devices.includes(path) ? path : devices[0] ?? ""
    }

    function deviceAt(path: string): App.Device {
        return ready ? session.deviceAt(path) : null
    }

    function backgroundDevice(preferred: App.Device, retry: bool): App.Device {
        const eligible = device => device && (retry ? device.canRetryInitialBackup : device.showBackgroundProgress)
        if (eligible(preferred))
            return preferred
        return devices.map(path => deviceAt(path)).find(eligible) ?? null
    }

    function send(target, method, args, label, returnsJob) {
        if (ready)
            session.send(target, method, args, label, returnsJob)
    }

    function setAppIconStyle(style: string) {
        if (appSettingsReady)
            session.send(null, "UpdateSettings", [session.settingsRevision, JSON.stringify({appIconStyle: style})], "App icon", false)
    }

    Bus.DBusServiceWatcher {
        connection: Bus.SessionBus
        service: App.BusNames.service
        onOwnerChanged: (oldOwner, newOwner) => bus.changeOwner(newOwner)
    }
    Connections {
        target: Bus.SessionBus
        function onDisconnected() { bus.changeOwner("") }
    }
    ListModel { id: noticesModel }
    Instantiator {
        model: bus.available ? [bus.owner] : []
        delegate: App.IputSession {
            required property string modelData
            owner: modelData
            onOperationNotice: (label, message) => bus.notify(label, message)
            onListReloadRequested: bus.reloadLists()
        }
        onObjectAdded: (index, object) => bus.session = object
        onObjectRemoved: (index, object) => {
            if (bus.session === object)
                bus.session = null
        }
    }
    Component.onCompleted: seedOwner()
}
