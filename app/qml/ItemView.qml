// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

// Bindings and intents for one browse context. Rows and wording come from iputd.
Item {
    id: items
    property DeviceHandle device: null
    property string view
    property bool library: false
    property ItemView destinations: null
    readonly property bool ready: AppSession.ready && (library ? !device || device.ready : !!device?.ready)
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
    property int pendingRead: 0
    property int readGeneration: 0
    property DeviceHandle readDevice: null
    property var saveSelection: null
    readonly property bool canSaveSelection: !!saveSelection && ready && hasDestination
        && saveSelection.generation === AppSession.generation && saveSelection.device === device
        && saveSelection.path === device?.objectPath
        && rows.some(row => row.id === saveSelection.id && row.save)
    property var editSelection: null
    readonly property bool canEditSelection: !!editSelection && ready
        && editSelection.generation === AppSession.generation && editSelection.device === device
        && editSelection.path === device?.objectPath
        && rows.some(row => row.id === editSelection.id && row.canEdit)

    function reset() {
        pendingRead = 0
        readDevice = null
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
        if (!ready || view === "")
            return
        readGeneration = AppSession.generation
        readDevice = device
        pendingRead = relay.request(library, device, group ? "members" : view, group?.id ?? "")
    }

    BrowseRelay {
        id: relay
        onCompleted: (requestId, entries, text, error) => {
            if (items.pendingRead !== requestId || items.readGeneration !== AppSession.generation
                    || items.device !== items.readDevice || !items.ready)
                return
            items.pendingRead = 0
            items.readDevice = null
            items.readError = error
            items.rows = entries
            items.summary = text
            items.loaded = error === ""
        }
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
        saveSelection = { generation: AppSession.generation, device: device, path: device.objectPath, id: id }
        if (canSaveSelection)
            return true
        clearSave()
        return false
    }

    function clearSave() { saveSelection = null }

    function saveTo(folder) {
        if (canSaveSelection && destinations.rows.some(row => row.id === folder && row.available))
            device.saveToLibrary(saveSelection.id, folder)
    }

    function startEdit(id) {
        const row = rows.find(entry => entry.id === id && entry.canEdit)
        if (!ready || library || !device || !row)
            return null
        editSelection = { generation: AppSession.generation, device: device, path: device.objectPath, id: id }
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

    function add(index, id) {
        const row = rows[index]
        if (ready && row?.id === id && row.add && row.stageIds?.length)
            device?.stage(row.stageIds)
    }

    function remove(index, id) {
        const row = rows[index]
        if (!ready || row?.id !== id || !row.remove || row.kind === "folder")
            return
        // A playlist's memberIds for removal contains just its .m3u8 path.
        const ids = isGroup(row) ? row.memberIds : [row.id]
        if (ids?.length)
            device?.unstage(ids)
    }

    function undo() {
        if (undoToken)
            device?.undo(undoToken, "Undo removal")
    }
    function undoRow(index, id) {
        const row = rows[index]
        if (ready && !library && row?.id === id && row.canUndo && row.undoToken)
            device?.undo(row.undoToken, row.undoLabel)
    }
    function dismissUndo() { dismissedUndoToken = undoToken }
    function sync() {
        if (device?.canSync)
            device.sync()
    }
    function eject() {
        if (device?.canEject)
            device.eject()
    }
    function addFolder(path, kind) {
        AppSession.addFolder(path, kind)
    }
    function removeFolder(path) {
        if (rows.some(row => row.id === path))
            AppSession.removeFolder(path)
    }
    function changeVideoKind(path, kind) {
        if (rows.some(row => row.id === path))
            AppSession.changeFolderKind(path, kind)
    }

    onReadyChanged: reset()
    onViewChanged: resetContext()
    onGroupChanged: reset()
    onDeviceChanged: {
        dismissedUndoToken = ""
        resetContext()
    }
    Connections {
        target: AppSession
        function onGenerationChanged() {
            items.dismissedUndoToken = ""
            items.resetContext()
        }
        function onListsInvalidated(devicePath) {
            if (devicePath === "" || (!items.library && devicePath === items.device?.objectPath))
                refreshSoon.restart()
        }
        function onFoldersInvalidated() {
            if (items.view === "folders")
                refreshSoon.restart()
        }
    }
    Timer { id: refreshSoon; interval: Theme.zero; onTriggered: items.reload() }
    Component.onCompleted: refreshSoon.restart()
}
