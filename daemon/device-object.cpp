// SPDX-License-Identifier: GPL-3.0-or-later
#include "device-object.h"
#include "staging/media_kind.h"
#include "presentation.h"
#include "device_adaptor.h"
#include "device/device_look.h"
#include "device/plug_action.h"

#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <utility>

namespace iput::daemon {
using namespace Qt::StringLiterals;
namespace {
QString jobKind(Operation op) {
    using enum Operation;
    switch (op) {
    case Prepare:
    case Backup:
        return u"backup"_s;
    case Stage:
    case StagePaths:
        return u"stage"_s;
    case Unstage:
        return u"unstage"_s;
    case CleanUp:
        return u"cleanup"_s;
    case Edit:
        return u"edit"_s;
    case Sync:
        return u"sync"_s;
    case Eject:
        return u"eject"_s;
    case Restore:
        return u"restore"_s;
    case Save:
        return u"save-to-library"_s;
    default:
        return {};
    }
}

bool mountedOperation(Operation op) {
    return op == Operation::Sync || op == Operation::Restore || op == Operation::Backup;
}
} // namespace

DeviceObject::DeviceObject(const QDBusConnection &bus, const Paths &paths, const QString &guid,
                           DeviceCallbacks callbacks, QObject *parent)
    : BusObject(bus, QString::fromLatin1(dbus::Devices) + guid,
                QString::fromLatin1(dbus::DeviceInterface), parent),
      m_guid(guid), m_callbacks(std::move(callbacks)), m_paths(paths),
      m_settings(paths.deviceSettings(guid)), m_work(std::make_shared<DeviceWork>(paths, guid)) {
    new DeviceAdaptor(this);
    m_settings.load();
    Settings state(paths.deviceState(guid));
    state.load();
    QVariantMap values{{u"Guid"_s, guid},
                       {u"State"_s, deviceStateName(m_state)},
                       {u"ActiveJob"_s, QVariant::fromValue(noObject())},
                       {u"PendingAdds"_s, 0u},
                       {u"PendingUpdates"_s, 0u},
                       {u"PendingRemoves"_s, 0u},
                       {u"NeedsInfoCount"_s, 0u},
                       {u"CanCleanUp"_s, false},
                       {u"Problems"_s, QVariant::fromValue(Rows{})}};
    for (const auto &key : {u"ModelNumber"_s, u"ModelName"_s, u"Serial"_s, u"StagingPath"_s})
        values.insert(key, state.value.value(key).toString());
    for (const auto &key : {u"CapacityBytes"_s, u"FreeBytes"_s, u"MusicBytes"_s, u"VideoBytes"_s})
        values.insert(key, state.value.value(key).toString().toULongLong());
    values.insert(u"HasInitialBackup"_s, false);
    values.insert(u"LastSync"_s, state.value.value(u"LastSync"_s).toString().toLongLong());
    publish(values);
    applySettings();
    publishActions();
    publishDisplay();
}

DeviceObject::~DeviceObject() {
    if (m_live)
        m_live->store(false);
    if (m_job)
        m_job->cancel->store(true);
    m_worker.reset();
}

void DeviceObject::applySettings() {
    const auto look =
        core::defaultLook(property("ModelNumber").toString(), property("Serial").toString());
    const auto &settings = m_settings.value;
    publish({{u"Name"_s, settings.value(u"name"_s).toString(u"iPod "_s + m_guid)},
             {u"BodyColor"_s, settings.value(u"bodyColor"_s).toString(look.bodyColor)},
             {u"WheelColor"_s, settings.value(u"wheelColor"_s).toString(look.wheelColor)},
             {u"Accent"_s,
              settings.value(u"accent"_s)
                  .toString(look.accent == core::AccentChoice::Wheel ? u"wheel"_s : u"body"_s)},
             {u"AppearanceLabels"_s, appearanceLabels()},
             {u"PlugAction"_s, settings.value(u"plugAction"_s).toString(u"open"_s)},
             {u"VideoFraming"_s, settings.value(u"videoFraming"_s).toString(u"fill"_s)},
             {u"SettingsRevision"_s, m_settings.revision}});
    const auto accent =
        accentColor(property("BodyColor").toString(), property("WheelColor").toString(),
                    property("Accent").toString());
    publish({{u"AccentColor"_s, accent},
             {u"LightAccentText"_s, useLightAccentText(accent)},
             {u"AddText"_s, addText(property("Name").toString())}});
    publishDisplay();
}

void DeviceObject::changeState(DeviceEvent event) {
    m_state = deviceTransition(m_state, event);
    publish({{u"State"_s, deviceStateName(m_state)}});
    publishActions();
    publishDisplay();
}

DeviceActions DeviceObject::actions() const {
    return deviceActions(m_state, m_discoveryAvailable && m_live && !m_ejected, m_ready,
                         property("HasInitialBackup").toBool(), m_busy,
                         m_syncRunning && !m_ejectQueued);
}

void DeviceObject::publishActions() {
    const auto current = actions();
    publish({{u"CanSync"_s, current.canSync}, {u"CanEject"_s, current.canEject}});
}

void DeviceObject::setBusy(bool busy) {
    m_busy = busy;
    publishActions();
}

void DeviceObject::publishDisplay() {
    const auto state = deviceStateName(m_state);
    const uint done = m_job ? m_job->property("ItemsDone").toUInt() : 0u;
    const uint total = m_job ? m_job->property("ItemsTotal").toUInt() : 0u;
    uint adds = property("PendingAdds").toUInt(), updates = property("PendingUpdates").toUInt();
    for (const auto &row : std::as_const(m_copyRows)) {
        const auto id = row.value(u"id"_s).toString();
        if (id != m_copying && !m_added.contains(id))
            continue;
        const auto pending = row.value(u"state"_s).toString();
        if (pending == u"will-be-added"_s && adds)
            --adds;
        if (pending == u"will-be-updated"_s && updates)
            --updates;
    }
    publish({{u"StatusText"_s, deviceStatus(state, done, total)},
             {u"ShortStatusText"_s, deviceStatus(state, done, total, true)},
             {u"PlanSummary"_s,
              m_state == DeviceState::Syncing
                  ? deviceStatus(state, done, total, true)
                  : planSummary(adds, updates, m_summaryRemovals, !m_converting.isEmpty(),
                                uint(m_added.size()), !m_copying.isEmpty(),
                                m_state == DeviceState::Disconnected, m_conversionProgress)},
             {u"ConversionProgress"_s, m_conversionProgress},
             {u"FixAllLabel"_s, fixAllLabel(property("NeedsInfoCount").toUInt())},
             {u"StorageHeadline"_s, storageHeadline(property("FreeBytes").toULongLong(),
                                                    property("CapacityBytes").toULongLong())},
             {u"CapacityText"_s, formatSize(property("CapacityBytes").toULongLong())},
             {u"FreeText"_s, formatSize(property("FreeBytes").toULongLong())},
             {u"MusicText"_s, formatSize(property("MusicBytes").toULongLong())},
             {u"VideoText"_s, formatSize(property("VideoBytes").toULongLong())},
             {u"LastSyncText"_s, lastSyncText(property("LastSync").toLongLong())},
             {u"UndoToken"_s, m_undoToken},
             {u"UndoText"_s, m_removedTitle.isEmpty()
                                 ? QString()
                                 : undoText(m_removedTitle, property("Name").toString())}});
}

void DeviceObject::updateDisk(const Disk &disk) {
    if (!m_live || !m_disk.sameAttachment(disk) ||
        (!m_disk.filesystem.isEmpty() && (m_disk.filesystem != disk.filesystem ||
                                          m_disk.filesystemNumber != disk.filesystemNumber))) {
        // During PowerOff, a disappearing partition is not a new connection.
        if (m_disk.sameAttachment(disk) && (m_state == DeviceState::Ejecting || m_ejected)) {
            m_disk = disk;
            return;
        }
        if (m_live)
            m_live->store(false);
        m_live = std::make_shared<std::atomic_bool>(true);
        m_ready = false;
        m_ejected = false;
        m_waitForSeat = true;
        m_waitForGui = false;
        publish({{u"HasInitialBackup"_s, false}});
        changeState(DeviceEvent::Attach);
    }
    const auto hadMount = !m_disk.mounts.value(m_disk.filesystem).isEmpty();
    m_disk = disk;
    if (hadMount && disk.mounts.value(disk.filesystem).isEmpty() && m_ready &&
        m_state != DeviceState::Ejecting && !m_ejected) {
        m_ready = false;
        m_waitForSeat = true;
        changeState(DeviceEvent::Attach);
    }
    if (m_waitForSeat && !m_busy)
        reconsider();
}

void DeviceObject::detach(const QString &objectPath) {
    if (!m_live || (!objectPath.isEmpty() && objectPath != m_disk.drive &&
                    objectPath != m_disk.block && objectPath != m_disk.filesystem))
        return;
    m_live->store(false);
    m_live.reset();
    m_disk = {};
    m_stagingStamp
        .clear(); // Offline target state comes from the last-sync record, not the connected plan.
    m_ready = m_waitForSeat = m_waitForGui = m_retrySession = m_ejected = false;
    publish({{u"HasInitialBackup"_s, false}});
    changeState(DeviceEvent::Detach);
}

DeviceRequest DeviceObject::request(Operation operation, const QStringList &ids,
                                    const QString &argument) {
    m_settings.load();
    applySettings();
    return {operation, m_disk, m_live, m_settings.value, m_callbacks.appSettings(), ids, argument};
}

void DeviceObject::submit(DeviceRequest req, JobObject *job, Done done) {
    if (!m_worker)
        m_worker = std::make_unique<Worker>();
    m_worker->submit(
        this,
        [worker = m_work, req](const auto &cancel, const auto &report) {
            return worker->run(req, cancel, report);
        },
        std::move(done), job ? job->cancel : std::make_shared<std::atomic_bool>(false),
        [this, job](const Progress &p) {
            if (job)
                job->update(p);
            updateProgress(p);
        });
}

void DeviceObject::updateProgress(const Progress &progress) {
    const bool conversionChanged = m_converting != progress.converting;
    m_converting = progress.converting;
    m_conversionProgress = progress.conversion;
    if (!progress.copyPath.isEmpty()) {
        if (progress.copyEvent == CopyEvent::Copying) {
            m_copying = progress.copyPath;
        } else {
            m_copying.clear();
            m_added.insert(progress.copyPath);
        }
        m_copyRows = withConvertingTrack(std::move(m_copyRows), progress.copyRow);
    }
    publishDisplay();
    if (conversionChanged || !progress.copyPath.isEmpty())
        emit StagingChanged();
    if (conversionChanged)
        emit LibraryTargetChanged();
}

void DeviceObject::apply(WorkResult &out) {
    if (out.stagingChanged)
        m_summaryRemovals = out.summaryRemovals;
    publish(out.properties);
    publishActions();
    applySettings();
    publishDisplay();
    if (out.stagingChanged) {
        m_stagingStamp = std::move(out.stagingStamp);
        m_tracks = std::move(out.tracks);
        m_playlists = std::move(out.playlists);
        emit StagingChanged();
        emit LibraryTargetChanged();
    }
    if (out.libraryChanged)
        m_callbacks.libraryChanged();
}

void DeviceObject::checkSession() {
    if (m_busy || !m_live)
        return;
    setBusy(true);
    const auto req =
        request(Operation::CheckSession, {}, m_waitForGui ? u"graphical"_s : QString());
    m_callbacks.pendingCalls(1);
    submit(req, nullptr, [this, live = req.live](WorkResult out) {
        setBusy(false);
        if (live == m_live && out.result.ok()) {
            if (m_waitForSeat && out.active) {
                m_waitForSeat = false;
                job(Operation::Prepare);
            } else if (m_waitForGui && out.graphical) {
                plugAction(out);
            }
        }
        m_callbacks.pendingCalls(-1);
        if (std::exchange(m_retrySession, false) || live != m_live)
            reconsider();
    });
}

void DeviceObject::reconsider() {
    if (!m_discoveryAvailable || !m_live || m_ejected || m_disk.filesystem.isEmpty() ||
        (!m_waitForSeat && !m_waitForGui))
        return;
    if (m_busy)
        m_retrySession = true;
    else
        checkSession();
}

void DeviceObject::loadStaging() {
    refreshStaging();
}

void DeviceObject::setDiscoveryAvailable(bool available) {
    m_discoveryAvailable = available;
    if (!available)
        detach();
    publishActions();
}

void DeviceObject::refreshStaging(std::function<void(Result)> done) {
    const auto root = property("StagingPath").toString();
    // During mutation, the worker owns the snapshot and publishes its refresh on completion.
    if ((!m_refreshing && m_busy) || root.isEmpty() ||
        (!m_refreshing && stagingStamp(root) == m_stagingStamp)) {
        if (done)
            done({});
        return;
    }
    if (done)
        m_browseWaiters.append(std::move(done));
    if (m_refreshing)
        return;
    m_refreshing = true;
    setBusy(true);
    m_callbacks.pendingCalls(1);
    const auto req = request(Operation::Refresh, {}, {});
    submit(req, nullptr, [this, live = req.live](WorkResult out) {
        auto waiters = std::exchange(m_browseWaiters, {});
        m_refreshing = false;
        setBusy(false);
        if (live == m_live) {
            apply(out);
            for (const auto &done : waiters)
                done(out.result);
        } else {
            for (auto &done : waiters)
                refreshStaging(std::move(done));
        }
        m_callbacks.pendingCalls(-1);
        reconsider();
    });
}

Result DeviceObject::available(Operation op) const {
    if (!m_discoveryAvailable &&
        (mountedOperation(op) || op == Operation::Eject || op == Operation::Prepare))
        return {u"Failed"_s, discoveryText(false)};
    if (m_busy)
        return {u"Busy"_s, u"This iPod already has work in progress"_s};
    if ((mountedOperation(op) || op == Operation::Eject) && (!m_live || m_ejected))
        return {u"NotConnected"_s, u"The iPod is not connected"_s};
    if (op == Operation::Sync && !property("HasInitialBackup").toBool())
        return {u"NeedsInitialBackup"_s, u"A verified initial backup is required"_s};
    if ((op == Operation::Sync && !actions().canSync) ||
        (op == Operation::Eject && !actions().canEject))
        return {u"NotConnected"_s, u"The iPod is not ready"_s};
    if (mountedOperation(op) && !m_ready)
        return {u"NotConnected"_s, u"The iPod is not mounted and ready"_s};
    return {};
}

QDBusObjectPath DeviceObject::job(Operation op, const QStringList &ids, const QString &argument,
                                  bool automatic, const std::optional<EditFields> &edit) {
    const bool queued =
        queuesBehindSync(op) && (m_syncRunning || !m_queue.isEmpty() ||
                                 (m_job && (op == Operation::CleanUp || op == Operation::Edit)));
    if (!queued) {
        if (const auto result = available(op); !result.ok()) {
            sendError(result);
            return noObject();
        }
    }
    auto *object = m_callbacks.addJob(jobKind(op), path());
    if (!object) {
        sendError({u"Failed"_s, u"Cannot export job"_s});
        return noObject();
    }
    QueuedJob next{op, ids, argument, object, automatic, edit};
    if (queued)
        m_queue.enqueue(std::move(next));
    else
        startJob(std::move(next));
    return object->path();
}

QString DeviceObject::removalTitle(const QStringList &ids) const {
    if (ids.size() != 1)
        return u"%1 items"_s.arg(ids.size());
    for (const auto *rows : {&m_tracks, &m_playlists}) {
        for (const auto &row : *rows) {
            if (row.value(u"id"_s) == ids.first())
                return row.value(u"title"_s).toString();
        }
    }
    return QFileInfo(ids.first()).completeBaseName();
}

void DeviceObject::startJob(QueuedJob queued) {
    const auto &[op, ids, argument, object, automatic, edit] = queued;
    m_syncRunning = op == Operation::Sync;
    setBusy(true);
    m_job = object;
    publish({{u"ActiveJob"_s, QVariant::fromValue(object->path())}});
    if (op == Operation::Prepare && !property("HasInitialBackup").toBool())
        changeState(DeviceEvent::FirstConnect);
    else if (op == Operation::Sync || op == Operation::Restore)
        changeState(DeviceEvent::Sync);
    else if (op == Operation::Eject)
        changeState(DeviceEvent::Eject);
    auto req = request(op, ids, argument);
    req.edit = edit;
    const auto title = op == Operation::Unstage ? removalTitle(ids) : QString();
    object->start();
    submit(req, object, [this, live = req.live, op, object, automatic, title](WorkResult out) {
        if (op == Operation::Unstage && out.result.ok()) {
            m_removedTitle = title;
            m_undoToken = out.undo;
            object->setUndoToken(out.undo);
        }
        jobFinished(op, std::move(out), object, live == m_live, automatic);
    });
}

void DeviceObject::startQueuedJob() {
    advanceDeviceQueue(
        m_queue,
        [this](QueuedJob next) {
            if (next.operation == Operation::Eject && m_ejectAttachment != m_live)
                m_callbacks.finishJob(next.object,
                                      {u"NotConnected"_s, u"The iPod connection changed"_s});
            else
                startJob(std::move(next));
        },
        m_callbacks.finishJob, [this] { return m_busy; });
    if (m_queue.isEmpty()) {
        m_ejectQueued = false;
        m_ejectAttachment.reset();
    }
}

void DeviceObject::jobFinished(Operation op, WorkResult out, JobObject *object, bool current,
                               bool automatic) {
    m_syncRunning = false;
    setBusy(false);
    m_job = nullptr;
    const bool hadLiveRows = !m_copying.isEmpty() || !m_added.isEmpty();
    m_copying.clear();
    m_added.clear();
    m_copyRows.clear();
    updateProgress({});
    if (hadLiveRows && (!out.stagingChanged || !current))
        emit StagingChanged();
    publish({{u"ActiveJob"_s, QVariant::fromValue(noObject())}});
    const auto automaticEject = automatic && op == Operation::Sync && !object->cancel->load();
    if (out.undoExpired) {
        m_removedTitle.clear();
        m_undoToken.clear();
    }
    if (current || (!mountedOperation(op) && op != Operation::Prepare && op != Operation::Eject))
        apply(out);
    if (out.rememberedAlias && m_callbacks.rememberAlias) {
        const auto &[oldArtist, artist] = *out.rememberedAlias;
        const auto result = m_callbacks.rememberAlias(oldArtist, artist);
        if (!result.ok() && out.result.ok())
            out.result = result;
    }
    if (current && !out.result.ok() && out.result.code != u"Cancelled"_s &&
        (op == Operation::Prepare || op == Operation::Sync || op == Operation::Restore)) {
        auto problems = out.properties.value(u"Problems"_s).value<Rows>();
        const auto code = out.result.code;
        problems.append({{u"code"_s, code},
                         {u"count"_s, 1u},
                         {u"items"_s, QStringList{}},
                         {u"detail"_s, out.result.message}});
        publish({{u"Problems"_s, QVariant::fromValue(problems)}});
    }
    if (!current && !m_live && op == Operation::Eject && out.result.ok()) {
        // PowerOff normally removes objects before its method reply is delivered.
        changeState(DeviceEvent::PoweredOff);
    } else if (current && op == Operation::Prepare) {
        m_ready = out.result.ok() || (out.hasPlan && out.result.code == u"NeedsInitialBackup"_s);
        m_waitForSeat = !out.active && out.result.code != u"Cancelled"_s;
        changeState(out.result.ok() ? DeviceEvent::Prepared : DeviceEvent::Fail);
    } else if (current && op == Operation::Eject) {
        m_ready = false;
        m_ejected = out.result.ok();
        changeState(m_ejected ? DeviceEvent::Safe : DeviceEvent::Fail);
    } else if (current && (op == Operation::Sync || op == Operation::Restore)) {
        if (out.result.ok())
            changeState(DeviceEvent::Prepared);
        else
            changeState(out.result.code == u"Cancelled"_s ? DeviceEvent::Prepared
                                                          : DeviceEvent::Fail);
    }
    m_callbacks.finishJob(object, out.result);
    if (current && out.result.ok() && op == Operation::Prepare)
        plugAction(out);
    else if (current && out.result.ok() && automaticEject && !m_ejectQueued)
        job(Operation::Eject);
    startQueuedJob();
    if (std::exchange(m_retrySession, false) || !current)
        reconsider();
}

void DeviceObject::plugAction(const WorkResult &out) {
    if (!m_live || m_disk.sequence == 0 || m_disk.sequence == m_actedSequence)
        return;
    const auto configured = property("PlugAction").toString();
    const auto action = configured == u"nothing"_s      ? core::PlugAction::DoNothing
                        : configured == u"sync-eject"_s ? core::PlugAction::SyncAndEject
                                                        : core::PlugAction::OpenIPut;
    const auto problems = property("Problems").value<Rows>();
    const auto behavior = plannedPlugBehavior(action, out.graphical, problems, out.firstConnect);
    m_waitForGui = action == core::PlugAction::OpenIPut && !out.graphical;
    if (m_waitForGui)
        return;
    m_actedSequence = m_disk.sequence;
    if (behavior == core::PlugBehavior::OpenIPut && attachmentPresent(m_disk, m_live))
        activateApp(m_guid, this);
    else if (behavior == core::PlugBehavior::SyncThenEject && out.hasPlan)
        job(Operation::Sync, {}, {}, true);
}

void DeviceObject::localCall(Operation operation, const QStringList &ids, const QString &argument) {
    if (const auto result = available(operation); !result.ok()) {
        sendError(result);
        return;
    }
    setBusy(true);
    const auto call = deferReply();
    m_callbacks.pendingCalls(1);
    submit(request(operation, ids, argument), nullptr,
           [this, call, operation, argument](WorkResult out) {
               if (operation == Operation::Undo && out.result.ok() && argument == m_undoToken) {
                   m_removedTitle.clear();
                   m_undoToken.clear();
               }
               apply(out);
               QVariantList args;
               if (operation == Operation::Backups)
                   args.append(QVariant::fromValue(out.backups));
               sendReply(call, out.result, args);
               setBusy(false);
               m_callbacks.pendingCalls(-1);
               if (std::exchange(m_retrySession, false) || m_waitForSeat)
                   reconsider();
           });
}

Rows DeviceObject::ListStaging(const QString &view, const QVariantMap &query) {
    return browseStaging(view, query, nullptr);
}

Rows DeviceObject::browseStaging(const QString &view, const QVariantMap &query, QString *summary) {
    m_callbacks.activity();
    if (!validItemRequest(view, query, false, summary != nullptr)) {
        sendError({u"InvalidArgument"_s, u"Unknown staging view or invalid query"_s});
        return {};
    }
    const auto root = property("StagingPath").toString();
    if (calledFromDBus() && !root.isEmpty() &&
        (m_refreshing || (!m_busy && stagingStamp(root) != m_stagingStamp))) {
        const auto call = deferReply();
        refreshStaging([this, call, view, query, withSummary = summary != nullptr](Result result) {
            const auto rows = stagingView(view, query);
            QVariantList args{QVariant::fromValue(rows)};
            if (withSummary)
                args.append(itemSummary(view, rows));
            sendReply(call, result, args);
        });
        return {};
    }
    const auto rows = stagingView(view, query);
    if (summary)
        *summary = itemSummary(view, rows);
    return rows;
}

Rows DeviceObject::stagingView(const QString &view, const QVariantMap &query) const {
    auto tracks = withConvertingTrack(m_tracks, m_converting);
    for (const auto &row : m_copyRows)
        tracks = withConvertingTrack(std::move(tracks), row);
    return presentStagingRows(
        itemView(withSyncRows(std::move(tracks), m_copying, m_added), m_playlists, {}, view, query),
        view);
}

Rows DeviceObject::libraryTargetRows() const {
    auto rows = withConvertingTrack(m_tracks, m_converting);
    rows.append(m_playlists);
    return rows;
}

Rows DeviceObject::BrowseStaging(const QString &view, const QVariantMap &query, QString &summary) {
    return browseStaging(view, query, &summary);
}

QDBusObjectPath DeviceObject::Stage(const QStringList &ids) {
    m_callbacks.activity();
    if (m_callbacks.refreshLibrary)
        m_callbacks.refreshLibrary();
    return job(Operation::Stage, ids);
}

QDBusObjectPath DeviceObject::StagePaths(const QStringList &paths) {
    m_callbacks.activity();
    if (m_callbacks.refreshLibrary)
        m_callbacks.refreshLibrary();
    if (!m_callbacks.indexedPaths(paths)) {
        sendError({u"InvalidArgument"_s, u"Paths must be indexed in a library folder"_s});
        return noObject();
    }
    return job(Operation::StagePaths, paths);
}

QDBusObjectPath DeviceObject::Unstage(const QStringList &ids) {
    m_callbacks.activity();
    if (ids.isEmpty())
        sendError({u"InvalidArgument"_s, u"Select staging items to remove"_s});
    else
        return job(Operation::Unstage, ids);
    return noObject();
}

void DeviceObject::UndoUnstage(const QString &token) {
    m_callbacks.activity();
    localCall(Operation::Undo, {}, token);
}

QDBusObjectPath DeviceObject::CleanUp(const QString &scope, const QStringList &ids) {
    m_callbacks.activity();
    if (!validCleanupRequest(scope, ids)) {
        sendError(
            {u"InvalidArgument"_s, u"Select all staging, a metadata category, or staging IDs"_s});
        return noObject();
    }
    return job(Operation::CleanUp, ids, scope);
}

QDBusObjectPath DeviceObject::EditItem(const QString &stagingId, const QVariantMap &fields) {
    m_callbacks.activity();
    const auto edit = parseEditFields(fields);
    if (!core::mediaKindForStagingPath(stagingId) || !edit) {
        sendError({u"InvalidArgument"_s, u"Expected a staged media ID and valid edit fields"_s});
        return noObject();
    }
    return job(Operation::Edit, {stagingId}, {}, false, edit);
}

QDBusObjectPath DeviceObject::SaveToLibrary(const QStringList &ids, const QString &folder) {
    m_callbacks.activity();
    if (!absolutePath(folder)) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute library folder path"_s});
        return noObject();
    }
    return job(Operation::Save, ids, QDir::cleanPath(folder));
}

QDBusObjectPath DeviceObject::Sync() {
    m_callbacks.activity();
    return job(Operation::Sync);
}

QDBusObjectPath DeviceObject::Eject() {
    m_callbacks.activity();
    if (m_syncRunning && actions().canEject) {
        auto *object = m_callbacks.addJob(jobKind(Operation::Eject), path());
        if (!object) {
            sendError({u"Failed"_s, u"Cannot export eject job"_s});
            return noObject();
        }
        m_ejectQueued = true;
        m_ejectAttachment = m_live;
        enqueueEject(m_queue, {Operation::Eject, {}, {}, object, false}, m_job);
        publishActions();
        return object->path();
    }
    return job(Operation::Eject);
}

QDBusObjectPath DeviceObject::Backup() {
    m_callbacks.activity();
    return job(Operation::Backup);
}

Rows DeviceObject::ListBackups() {
    m_callbacks.activity();
    localCall(Operation::Backups);
    return {};
}

QDBusObjectPath DeviceObject::Restore(const QString &backupId) {
    m_callbacks.activity();
    if (!validBackupId(backupId)) {
        sendError({u"InvalidArgument"_s, u"Invalid backup ID"_s});
        return noObject();
    }
    if (!QFileInfo::exists(QDir(m_paths.backups(m_guid)).filePath(backupId))) {
        sendError({u"NotFound"_s, u"Backup not found"_s});
        return noObject();
    }
    return job(Operation::Restore, {}, backupId);
}

QString DeviceObject::GetSettings(QString &revision) {
    m_callbacks.activity();
    const auto result = m_settings.load();
    sendError(result);
    applySettings();
    revision = m_settings.revision;
    return m_settings.json();
}

QString DeviceObject::UpdateSettings(const QString &expected, const QString &patch) {
    m_callbacks.activity();
    const auto result = m_settings.update(expected, patch, validDeviceSettings);
    sendError(result);
    const auto previous = property("Name");
    applySettings();
    if (previous != property("Name"))
        emit LibraryTargetChanged();
    return result.ok() ? m_settings.revision : QString();
}

void DeviceObject::Forget() {
    m_callbacks.activity();
    if (m_busy) {
        sendError({u"Busy"_s, u"Wait for work on the iPod to finish"_s});
        return;
    }
    const auto result = m_settings.remove();
    if (!result.ok()) {
        sendError(result);
        return;
    }
    m_callbacks.forgotten(m_guid, m_disk.sequence);
}

} // namespace iput::daemon
