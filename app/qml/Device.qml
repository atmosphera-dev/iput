// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import DBus 1.0 as Bus
import IPut.App as App

Item {
    id: device
    required property string owner
    required property string objectPath
    required property bool current
    property App.Job runningJob: null
    readonly property bool ready: current && remote.status === Bus.DBus.Ready && !!snapshot?.Guid
    readonly property Bus.DBus endpoint: ready ? remote : null
    readonly property var values: ready ? snapshot : null
    readonly property string name: values?.Name ?? ""
    readonly property bool needsSetup: values?.NeedsSetup === true
    readonly property int setupStep: values?.SetupStep ?? 0
    readonly property string suggestedName: values?.SuggestedName ?? name
    readonly property string modelName: values?.ModelName ?? ""
    readonly property string capacityText: values?.CapacityText ?? ""
    property int furthestSetupStep: 0
    onSetupStepChanged: furthestSetupStep = Math.max(furthestSetupStep, setupStep)
    readonly property string guid: values?.Guid ?? ""
    readonly property string connectionState: values?.State ?? "disconnected"
    readonly property string statusText: values?.StatusText ?? ""
    readonly property string unplugWarning: values?.UnplugWarning ?? ""
    readonly property string shortStatus: values?.ShortStatusText ?? ""
    readonly property int batteryPercent: values?.BatteryPercent ?? -1
    readonly property string batteryState: values?.BatteryState ?? "unknown"
    readonly property string batteryText: values?.BatteryText ?? ""
    readonly property string batteryDetail: values?.BatteryDetail ?? ""
    readonly property string batteryIcon: values?.BatteryIcon ?? ""
    readonly property string planSummary: values?.PlanSummary ?? ""
    readonly property string undoText: values?.UndoText ?? ""
    readonly property string undoToken: values?.UndoToken ?? ""
    readonly property real conversionProgress: values?.ConversionProgress ?? -1
    readonly property string musicText: values?.MusicText ?? ""
    readonly property string videoText: values?.VideoText ?? ""
    readonly property string storageHeadline: values?.StorageHeadline ?? ""
    readonly property real musicBytes: Number(values?.MusicBytes ?? 0)
    readonly property real videoBytes: Number(values?.VideoBytes ?? 0)
    readonly property real capacityBytes: Number(values?.CapacityBytes ?? 0)
    readonly property bool canSync: values?.CanSync === true
    readonly property bool canCleanUp: values?.CanCleanUp === true
    readonly property string fixAllLabel: values?.FixAllLabel ?? ""
    readonly property int needsInfoCount: values?.NeedsInfoCount ?? 0
    readonly property bool canEject: values?.CanEject === true
    readonly property string bodyColor: values?.BodyColor ?? ""
    readonly property string wheelColor: values?.WheelColor ?? ""
    readonly property string accentColor: values?.AccentColor ?? ""
    readonly property bool lightAccentText: values?.LightAccentText === true
    readonly property string addText: values?.AddText ?? ""
    readonly property string accent: values?.Accent ?? ""
    readonly property var appearanceLabels: values?.AppearanceLabels ?? ({})
    readonly property string plugAction: values?.PlugAction ?? ""
    readonly property string videoFraming: values?.VideoFraming ?? ""
    // dbusqml exposes object paths as value types, not JavaScript strings.
    readonly property string activeJob: String(values?.ActiveJob ?? "/")
    readonly property real syncProgress: connectionState === "syncing" ? runningJob?.progress ?? -1 : -1
    readonly property bool showBackgroundProgress: runningJob?.running === true
        && ["backup", "prepare", "scan", "sync", "restore"].includes(runningJob.kind)
    readonly property real backgroundProgress: showBackgroundProgress ? runningJob.progress : -1
    readonly property bool canRetryInitialBackup: ready && activeJob === "/"
        && connectionState === "problem" && values?.HasInitialBackup === false
    readonly property bool settingsReady: ready && !!snapshot.SettingsRevision
    readonly property bool hasPendingSettings: editingSettings
    signal settingsInterrupted()
    property string settingsError: ""
    property var snapshot: null
    property var settingsQueue: []
    property bool editingSettings: false
    property string editRevision: ""

    function cleanUp(scope: string, ids: var, label: string) {
        App.IputBus.send(device, "CleanUp", [scope, ids], label, true)
    }

    function retryInitialBackup() {
        if (canRetryInitialBackup)
            App.IputBus.send(device, "Backup", [], "Retry initial backup", true)
    }

    function editItem(stagingId: string, fields: var, label: string) {
        const wireFields = Object.assign({}, fields)
        if (wireFields.trackNumber !== undefined)
            wireFields.trackNumber = new Bus.uint32(wireFields.trackNumber)
        App.IputBus.send(device, "EditItem", [stagingId, wireFields], label, true)
    }

    // Ready on this proxy means signal subscription/introspection succeeded.
    // Publish an action-capable device only after our own GetAll has returned.
    // This same snapshot path is used to reload after uncertain jobs or edits.
    function refresh(finished) {
        if (!current || remote.status !== Bus.DBus.Ready)
            return
        const reply = Bus.SessionBus.asyncCall({ service: owner, path: objectPath,
                                           iface: App.BusNames.properties, member: "GetAll",
                                           arguments: [App.BusNames.device], autoStart: false })
        reply.finished.connect(() => {
            if (!device?.current)
                return
            const ok = !reply.isError && !!reply.value?.Guid
            if (ok)
                device.snapshot = reply.value
            if (finished)
                finished(ok)
        })
    }

    function setSetting(key, value) {
        setSettings({ [key]: value })
    }

    function setSettings(values: var) {
        if (!settingsReady)
            return
        settingsQueue.push(JSON.stringify(values))
        if (editingSettings)
            return
        settingsError = ""
        editingSettings = true
        editRevision = snapshot.SettingsRevision
        writeNextSetting()
    }

    function writeNextSetting() {
        if (!ready)
            return
        if (!settingsQueue.length) {
            refresh(ok => {
                if (!ok) {
                    device.failSettingsReload()
                } else if (device.settingsQueue.length) {
                    device.writeNextSetting()
                } else {
                    device.editingSettings = false
                }
            })
            return
        }
        const reply = remote.call("UpdateSettings", [editRevision, settingsQueue.shift()])
        reply.finished.connect(() => {
            if (!device?.current)
                return
            if (reply.isError || !reply.value) {
                device.settingsError = "Could not save that change."
                device.recoverSettings()
            } else {
                // Never take the next revision from debounced PropertiesChanged.
                device.editRevision = reply.value
                device.writeNextSetting()
            }
        })
    }

    function recoverSettings() {
        const reply = remote.call("GetSettings", [])
        reply.finished.connect(() => {
            if (!device?.current)
                return
            const revision = reply.isError ? "" : reply.values[1] ?? ""
            // GetSettings reloads the settings; GetAll also returns resolved
            // defaults and presentation properties not in the settings JSON.
            device.refresh(ok => {
                if (!ok || !revision) {
                    device.failSettingsReload()
                } else if (device.settingsQueue.length) {
                    device.editRevision = revision
                    device.writeNextSetting()
                } else {
                    device.editingSettings = false
                }
            })
        })
    }

    function failSettingsReload() {
        settingsError = settingsQueue.length ? "Could not reload settings. Remaining changes were not saved."
                                            : "Could not reload settings."
        settingsQueue = []
        editingSettings = false
    }

    function mergeProperties(name, args) {
        if (current && snapshot && name === "PropertiesChanged" && args[0] === App.BusNames.device)
            snapshot = Object.assign({}, snapshot, args[1])
    }

    onCurrentChanged: {
        if (current) {
            refresh()
        } else if (editingSettings) {
            settingsInterrupted()
            settingsQueue = []
            editingSettings = false
        }
    }
    Bus.DBus {
        id: remote
        connection: Bus.SessionBus
        service: device.owner
        path: device.objectPath
        iface: App.BusNames.device
        propertiesEnabled: false
    }
    Connections {
        target: remote
        function onStatusChanged() {
            if (remote.status === Bus.DBus.Ready)
                device.refresh()
        }
        function onSignalReceived(name, args) { device.mergeProperties(name, args) }
    }
}
