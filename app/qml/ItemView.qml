// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import DBus 1.0 as Bus
import IPut.App

// Bindings and intents for one browse context. Rows and wording come from iputd.
Item {
    id: items
    property Device device: null
    property string view
    property bool library: false
    property ItemView destinations: null
    readonly property Bus.DBus endpoint: library ? IputBus.endpoint : device?.endpoint ?? null
    readonly property bool ready: IputBus.ready && (library ? !device || device.ready : !!device?.ready)
    readonly property string targetGuid: library ? device?.guid ?? "" : ""
    property var group: null
    readonly property string groupTitle: group?.title ?? ""
    property var rows: []
    property string summary: ""
    property string readError: ""
    property bool loaded: false
    readonly property bool hasRows: rows.length > 0
    readonly property string categoryCleanUpLabel: library ? "" : rows[0]?.categoryCleanUpLabel ?? ""
    readonly property bool offline: hasRows && rows.every(row => row.available === false)
    readonly property bool hasDestination: destinations?.rows.some(row => row.available === true) ?? false
    readonly property string plan: device?.planSummary ?? ""
    readonly property string undoMessage: undoToken !== "" ? device?.undoText ?? "" : ""
    readonly property string undoToken: library || device?.undoToken === dismissedUndoToken
        ? "" : device?.undoToken ?? ""
    property string dismissedUndoToken: ""
    property var pendingRead: null
    property var saveSelection: null
    readonly property bool canSaveSelection: !!saveSelection && ready && hasDestination
        && saveSelection.owner === IputBus.owner && saveSelection.device === device
        && saveSelection.path === device?.objectPath
        && rows.some(row => row.id === saveSelection.id && row.save)
    property var editSelection: null
    readonly property bool canEditSelection: !!editSelection && ready
        && editSelection.owner === IputBus.owner && editSelection.device === device
        && editSelection.path === device?.objectPath
        && rows.some(row => row.id === editSelection.id && row.canEdit)

    function reset() {
        pendingRead = null
        rows = []
        summary = ""
        readError = ""
        loaded = false
        refreshSoon.restart()
    }

    function resetContext() {
        group = null
        saveSelection = null
        editSelection = null
        reset()
    }

    function reload() {
        if (!ready || view === "" || !endpoint)
            return
        const query = {}
        if (targetGuid)
            query.device = targetGuid
        if (group)
            query.parent = group.id
        const proxy = endpoint
        const target = device
        const owner = IputBus.owner
        const reply = proxy.call(library ? "BrowseLibrary" : "BrowseStaging",
                                 [group ? "members" : view, query])
        pendingRead = reply
        reply.finished.connect(() => {
            if (items.pendingRead !== reply || owner !== IputBus.owner
                    || items.endpoint !== proxy || items.device !== target || !items.ready)
                return
            items.pendingRead = null
            if (reply.isError) {
                items.readError = "Could not load this list."
                items.rows = []
                items.summary = ""
                items.loaded = false
                return
            }
            items.readError = ""
            items.rows = reply.values[0] ?? []
            items.summary = reply.values[1] ?? ""
            items.loaded = true
        })
    }

    function isGroup(row) {
        return row.kind === "album" || row.kind === "artist" || row.kind === "playlist" || row.kind === "folder"
    }

    function openGroup(index, id, source) {
        const row = (source ?? items).rows[index]
        if (ready && row?.id === id && isGroup(row))
            group = { id: row.id, title: row.title }
    }

    function back() { group = null }

    function startSave(id) {
        if (!device)
            return false
        saveSelection = { owner: IputBus.owner, device: device, path: device.objectPath, id: id }
        if (canSaveSelection)
            return true
        clearSave()
        return false
    }

    function clearSave() { saveSelection = null }

    function saveTo(folder) {
        if (canSaveSelection && destinations.rows.some(row => row.id === folder && row.available))
            sendDevice("SaveToLibrary", [[saveSelection.id], folder], "Save to library", true)
    }

    function startEdit(id) {
        const row = rows.find(entry => entry.id === id && entry.canEdit)
        if (!ready || library || !device || !row)
            return null
        editSelection = { owner: IputBus.owner, device: device, path: device.objectPath, id: id }
        return row
    }

    function clearEdit() { editSelection = null }

    function editItem(fields, label) {
        if (canEditSelection)
            device.editItem(editSelection.id, fields, label)
    }

    function cleanUpAll() {
        if (device?.canCleanUp)
            device.cleanUp("all", [], device.fixAllLabel)
    }

    function cleanUpCategory() {
        if (device?.canCleanUp && categoryCleanUpLabel)
            device.cleanUp("category", [view], categoryCleanUpLabel)
    }

    function cleanUpItem(index, id) {
        const row = rows[index]
        if (ready && !library && row?.id === id && row.canCleanUp)
            device.cleanUp("items", [id], row.cleanUpLabel)
    }

    function sendDevice(method, args, label, returnsJob) {
        if (device?.ready)
            IputBus.send(device, method, args, label, returnsJob)
    }

    function add(index, id) {
        const row = rows[index]
        if (ready && row?.id === id && row.add && row.stageIds?.length)
            sendDevice("Stage", [row.stageIds], "Add to iPod", true)
    }

    function remove(index, id) {
        const row = rows[index]
        if (!ready || row?.id !== id || !row.remove || row.kind === "folder")
            return
        // A playlist's memberIds for removal contains just its .m3u8 path.
        const ids = isGroup(row) ? row.memberIds : [row.id]
        if (ids?.length)
            sendDevice("Unstage", [ids], "Remove from iPod", true)
    }

    function undo() {
        if (undoToken)
            sendDevice("UndoUnstage", [undoToken], "Undo removal", false)
    }
    function undoRow(index, id) {
        const row = rows[index]
        if (ready && !library && row?.id === id && row.canUndo && row.undoToken)
            sendDevice("UndoUnstage", [row.undoToken], row.undoLabel, false)
    }
    function dismissUndo() { dismissedUndoToken = undoToken }
    function sync() {
        if (device?.canSync)
            sendDevice("Sync", [], "Sync", true)
    }
    function eject() {
        if (device?.canEject)
            sendDevice("Eject", [], "Eject", true)
    }
    function addFolder(path, kind) {
        IputBus.send(null, "AddLibraryFolder", [path, kind], "Add library folder", true)
    }
    function removeFolder(path) {
        if (rows.some(row => row.id === path))
            IputBus.send(null, "RemoveLibraryFolder", [path], "Remove library folder", false)
    }
    function changeVideoKind(path, kind) {
        if (rows.some(row => row.id === path))
            IputBus.send(null, "AddLibraryFolder", [path, kind], "Change folder kind", true)
    }

    onReadyChanged: reset()
    onViewChanged: resetContext()
    onEndpointChanged: reset()
    onTargetGuidChanged: reset()
    onGroupChanged: reset()
    onDeviceChanged: {
        dismissedUndoToken = ""
        resetContext()
    }
    Connections {
        target: IputBus
        function onOwnerChanged() {
            items.dismissedUndoToken = ""
            items.resetContext()
        }
        function onReloadLists() { refreshSoon.restart() }
    }
    Connections {
        target: items.endpoint
        function onSignalReceived(name, args) {
            if (name === "LibraryChanged" || name === "StagingChanged"
                    || (name === "SettingsChanged" && items.view === "folders"))
                refreshSoon.restart()
        }
    }
    Timer { id: refreshSoon; interval: Theme.zero; onTriggered: items.reload() }
    Component.onCompleted: refreshSoon.restart()
}
