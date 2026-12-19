// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQml.Models
import DBus 1.0 as Bus
// Resolve the generated bus contract through the module, not through
// unqualified native QML lookup in a DBus proxy binding.
import IPut.App as App

Item {
    id: session
    required property string owner
    readonly property bool current: !retired && Bus.SessionBus.connected
    readonly property bool ready: current && inventory.ready && root.status === Bus.DBus.Ready
                                  && Number(rootSnapshot?.ApiVersion ?? 0) > 0
    readonly property Bus.DBus endpoint: root
    readonly property string librarySummary: ready ? rootSnapshot.LibrarySummary ?? "" : ""
    readonly property string appIconStyle: ready ? rootSnapshot.AppIconStyle ?? "" : ""
    readonly property string settingsRevision: ready ? rootSnapshot.SettingsRevision ?? "" : ""
    readonly property var activeJobPaths: ready ? (rootSnapshot.Jobs ?? []).map(path => String(path)) : []
    readonly property App.Job libraryScanJob: activeJobPaths.map(path => jobAt(path)).find(job =>
        job?.running && job.kind === "scan" && job.devicePath === "/") ?? null
    property var rootSnapshot: null
    property var devicePaths: []
    property var deviceInstances: ({})
    property var jobInstances: ({})
    property var pendingCalls: new Map()
    property var pendingJobs: new Map()
    property bool retired: false
    property bool transportLost: false
    signal operationNotice(string label, string message)
    signal listReloadRequested()

    // Keep existing delegates when other paths appear or disappear.
    function reconcile(model, paths) {
        for (let i = model.count - 1; i >= 0; --i) {
            const index = paths.indexOf(model.get(i).objectPath)
            if (index < 0)
                model.remove(i)
            else
                paths.splice(index, 1)
        }
        for (const path of paths)
            model.append({ objectPath: path })
    }

    function withoutInstance(instances, object) {
        const next = Object.assign({}, instances)
        if (next[object.objectPath] === object)
            delete next[object.objectPath]
        return next
    }

    function updateDevices() {
        const objects = ready ? inventory.managedObjects : {}
        const paths = Object.keys(objects).filter(path => objects[path][App.BusNames.device] !== undefined).sort()
        if (paths.length !== devicePaths.length || paths.some((path, index) => path !== devicePaths[index])) {
            devicePaths = paths
            reconcile(deviceModel, paths.slice())
        }
    }

    function updateJobs() {
        if (!current)
            return
        const paths = new Set(pendingJobs.keys())
        for (const path of activeJobPaths) {
            if (jobPath(path))
                paths.add(path)
        }
        for (const device of Object.values(deviceInstances)) {
            if (device.ready && jobPath(device.activeJob))
                paths.add(device.activeJob)
        }
        reconcile(jobModel, Array.from(paths))
    }

    function jobPath(path) {
        return typeof path === "string" && path.startsWith(App.BusNames.jobs) && path !== App.BusNames.jobs
    }

    function jobAt(path: string): App.Job {
        return current ? jobInstances[path] ?? null : null
    }

    function deviceAt(path: string): App.Device {
        return ready ? deviceInstances[path] ?? null : null
    }

    function refresh(target) {
        if (!current)
            return
        if (target === null) {
            refreshRoot()
            for (const device of Object.values(deviceInstances))
                device.refresh()
        } else if (target && deviceInstances[target.objectPath] === target) {
            target.refresh()
        }
        listReloadRequested()
    }

    function refreshRoot() {
        if (!current || root.status !== Bus.DBus.Ready)
            return
        const reply = Bus.SessionBus.asyncCall({ service: owner, path: App.BusNames.root,
            iface: App.BusNames.properties, member: "GetAll", arguments: [App.BusNames.rootInterface],
            autoStart: false })
        reply.finished.connect(() => {
            if (session?.current && !reply.isError)
                session.rootSnapshot = reply.value
        })
    }

    function unknown(operation) {
        operationNotice(operation.label, "Finished, result unknown.")
    }

    function retire() {
        const needsReload = transportLost || pendingCalls.size !== 0 || pendingJobs.size !== 0
                            || Object.values(deviceInstances).some(device => device.hasPendingSettings)
        for (const operation of pendingCalls.values())
            unknown(operation)
        for (const operation of pendingJobs.values())
            unknown(operation)
        pendingCalls.clear()
        pendingJobs.clear()
        retired = true
        return needsReload
    }

    function send(target, method, args, label, returnsJob) {
        if (!ready || (target !== null && (!target.ready
                      || deviceInstances[target.objectPath] !== target)))
            return
        const proxy = target ? target.endpoint : endpoint
        const reply = proxy.call(method, args)
        const operation = { target: target, label: label }
        pendingCalls.set(reply, operation)
        reply.finished.connect(() => {
            if (!session.current || (target && !target.current) || !session.pendingCalls.delete(reply))
                return
            // dbusqml 1.1.2 returns object paths as value types, not JS strings.
            const path = returnsJob && !reply.isError ? String(reply.value) : ""
            if (reply.isError) {
                if (session.unavailableReply(reply.error.name))
                    session.unknown(operation)
                else
                    session.operationNotice(label, reply.error.message || "Could not make that change. Try again.")
                session.refresh(target)
            } else if (!returnsJob) {
                session.refresh(target)
            } else if (!session.jobPath(path)) {
                session.unknown(operation)
                session.refresh(target)
            } else {
                if (!session.pendingJobs.has(path))
                    session.pendingJobs.set(path, operation)
                const watcher = session.jobAt(path)
                if (watcher)
                    session.settle(watcher)
                Qt.callLater(session.updateJobs)
            }
        })
    }

    function unavailableReply(name) {
        const prefix = App.BusNames.busDaemon + ".Error."
        if (["ServiceUnknown", "NameHasNoOwner", "Disconnected"].some(code => name === prefix + code)) {
            transportLost = true
            return true
        }
        return name === prefix + "NoReply"
    }

    function settle(watcher) {
        if (!current || jobInstances[watcher.objectPath] !== watcher)
            return
        const operation = pendingJobs.get(watcher.objectPath)
        const outcome = watcher.outcome
        if (!operation || outcome === null)
            return
        pendingJobs.delete(watcher.objectPath)
        if (outcome.state === "failed")
            operationNotice(operation.label, outcome.message || "Could not make that change. Try again.")
        else if (outcome.state === "unknown")
            unknown(operation)
        refresh(operation.target)
        Qt.callLater(updateJobs)
    }

    function interfacesRemoved(path, ifaces) {
        if (ifaces.includes(App.BusNames.job))
            jobAt(path)?.markMissing()
    }

    onReadyChanged: updateDevices()
    onActiveJobPathsChanged: Qt.callLater(updateJobs)
    Bus.DBusObjectManager {
        id: inventory
        connection: Bus.SessionBus
        service: session.owner
        path: App.BusNames.root
        onManagedObjectsChanged: session.updateDevices()
        onInterfacesRemoved: (objectPath, ifaces) => session.interfacesRemoved(objectPath, ifaces)
    }
    Bus.DBus {
        id: root
        connection: Bus.SessionBus
        service: session.owner
        path: App.BusNames.root
        iface: App.BusNames.rootInterface
        propertiesEnabled: false
    }
    Connections {
        target: root
        function onStatusChanged() { session.refreshRoot() }
        function onSignalReceived(name, args) {
            if (session.current && session.rootSnapshot && name === "PropertiesChanged"
                    && args[0] === App.BusNames.rootInterface)
                session.rootSnapshot = Object.assign({}, session.rootSnapshot, args[1])
        }
    }
    ListModel { id: deviceModel }
    Instantiator {
        model: deviceModel
        delegate: App.Device {
            id: knownDevice
            owner: session.owner
            current: session.ready && session.devicePaths.includes(objectPath)
                     && session.deviceInstances[objectPath] === knownDevice
            runningJob: session.jobAt(activeJob)
            onActiveJobChanged: Qt.callLater(session.updateJobs)
            onSettingsInterrupted: session.operationNotice("Settings", "Could not confirm all changes.")
        }
        onObjectAdded: (index, object) => {
            const next = Object.assign({}, session.deviceInstances)
            next[object.objectPath] = object
            session.deviceInstances = next
            Qt.callLater(session.updateJobs)
        }
        onObjectRemoved: (index, object) => {
            session.deviceInstances = session.withoutInstance(session.deviceInstances, object)
            for (const [reply, operation] of session.pendingCalls) {
                if (session.current && operation.target === object) {
                    session.pendingCalls.delete(reply)
                    session.unknown(operation)
                    session.listReloadRequested()
                }
            }
            Qt.callLater(session.updateJobs)
        }
    }
    ListModel { id: jobModel }
    Instantiator {
        model: jobModel
        delegate: App.Job {
            id: knownJob
            owner: session.owner
            onOutcomeChanged: session.settle(knownJob)
        }
        onObjectAdded: (index, object) => {
            const next = Object.assign({}, session.jobInstances)
            next[object.objectPath] = object
            session.jobInstances = next
            session.settle(object)
        }
        onObjectRemoved: (index, object) => {
            session.jobInstances = session.withoutInstance(session.jobInstances, object)
        }
    }
}
