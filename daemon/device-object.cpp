// SPDX-License-Identifier: GPL-3.0-or-later
#include "device-object.h"
#include "staging/media_kind.h"
#include "presentation.h"
#include "device_adaptor.h"
#include "device/battery.h"
#include "device/device_look.h"
#include "device/plug_action.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTimer>
#include <algorithm>
#include <chrono>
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
    case Refresh:
        return u"scan"_s;
    case Stage:
    case StagePaths:
        return u"stage"_s;
    case Unstage:
        return u"unstage"_s;
    case CleanUp:
        return u"cleanup"_s;
    case Edit:
    case SavePlaylist:
        return u"edit"_s;
    case Sync:
        return u"sync"_s;
    case RenameIpod:
        return u"rename-ipod"_s;
    case SetClock:
        return u"set-clock"_s;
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
    return op == Operation::Sync || op == Operation::Restore || op == Operation::Backup ||
           op == Operation::FinishSetup || op == Operation::RenameIpod || op == Operation::SetClock;
}

std::optional<ProblemJob> problemJob(Operation op) {
    switch (op) {
    case Operation::Prepare:
        return ProblemJob::Prepare;
    case Operation::Sync:
        return ProblemJob::Sync;
    case Operation::Restore:
        return ProblemJob::Restore;
    case Operation::Backup:
        return ProblemJob::Backup;
    default:
        return std::nullopt;
    }
}

Rows jobFailureRows(const Result &result, const QString &job) {
    if (result.ok() || result.code == u"Cancelled"_s || result.code == u"ImportSkipped"_s)
        return {};
    return {{{u"code"_s, result.code},
             {u"job"_s, job},
             {u"count"_s, 1u},
             {u"items"_s, QStringList{}},
             {u"detail"_s, result.message}}};
}
} // namespace

DeviceObject::DeviceObject(const QDBusConnection &bus, const Paths &paths, const QString &guid,
                           DeviceCallbacks callbacks, QObject *parent, core::LibraryReaders readers,
                           std::shared_ptr<MediaWorkGate> mediaGate)
    : BusObject(bus, QString::fromLatin1(dbus::Devices) + guid,
                QString::fromLatin1(dbus::DeviceInterface), parent),
      m_guid(guid), m_callbacks(std::move(callbacks)), m_paths(paths),
      m_settings(paths.deviceSettings(guid)),
      m_plugJournal(QDir(paths.data).filePath(u"plug-actions/"_s + guid + u".json"_s)),
      m_boot(bootIdentity()), m_work(std::make_shared<DeviceWork>(paths, guid, std::move(readers),
                                                                  m_callbacks.indexSavedFile)),
      m_mediaGate(std::move(mediaGate)) {
    new DeviceAdaptor(this);
    Settings state(paths.deviceState(guid), SettingsFile::DeviceState);
    state.load();
    m_problems.stateRecovery = stateRecoveryRows(state.value);
    if (m_settings.load().ok()) {
        // InitialImport is only committed after the initial backup has been hash-verified.
        const auto initial = state.value.value(u"InitialBackup"_s).toString();
        const auto migrated =
            migrateDeviceSetup(m_settings.value, guid,
                               validBackupId(initial) && initial.endsWith(u"-initial"_s) &&
                                   state.value.value(u"InitialImport"_s).toBool());
        if (migrated != m_settings.value) {
            const auto result = m_settings.save(migrated);
            if (!result.ok())
                qWarning().noquote() << result.message;
        }
    }
    QVariantMap values{{u"Guid"_s, guid},
                       {u"State"_s, deviceStateName(m_state)},
                       {u"ActiveJob"_s, QVariant::fromValue(noObject())},
                       {u"PendingAdds"_s, 0u},
                       {u"PendingUpdates"_s, 0u},
                       {u"PendingRemoves"_s, 0u},
                       {u"NeedsInfoCount"_s, 0u},
                       {u"CanCleanUp"_s, false},
                       {u"Problems"_s, QVariant::fromValue(m_problems.rows())}};
    for (const auto &key : {u"ModelNumber"_s, u"ModelName"_s, u"Serial"_s, u"StagingPath"_s,
                            u"IpodName"_s, u"ClockState"_s, u"ClockText"_s, u"ClockSeenText"_s})
        values.insert(key, state.value.value(key).toString());
    for (const auto &key : {u"CapacityBytes"_s, u"FreeBytes"_s, u"MusicBytes"_s, u"VideoBytes"_s})
        values.insert(key, state.value.value(key).toString().toULongLong());
    values.insert(u"HasInitialBackup"_s, false);
    values.insert(u"FirstSyncChoice"_s, QVariantMap{});
    values.insert(u"LastSync"_s, state.value.value(u"LastSync"_s).toString().toLongLong());
    publish(values);
    clearBattery();
    m_batteryTimer.setInterval(std::chrono::seconds(60));
    connect(&m_batteryTimer, &QTimer::timeout, this, &DeviceObject::refreshBattery);
    applySettings();
}

DeviceObject::~DeviceObject() {
    if (m_live)
        m_live->store(false);
    for (const auto &cancel : {m_workCancel, m_stagingCancel, m_probeCancel}) {
        if (cancel)
            cancel->store(true);
    }
    m_worker.reset();
    m_deviceProbeWorker.reset();
}

void DeviceObject::artworkReady(bool pending, bool changed) {
    if (changed) {
        // Cached artwork changes the rows even though no staging media changed.
        m_stagingStamp.clear();
        scheduleStagingRefresh();
    }
    if (m_callbacks.pendingCalls)
        m_callbacks.pendingCalls(pending ? 1 : -1);
}

void DeviceObject::applySettings() {
    const auto look =
        core::defaultLook(property("ModelNumber").toString(), property("Serial").toString());
    const auto &settings = m_settings.value;
    const auto policy = settings.value(u"backupPolicy"_s).toString(u"connect"_s);
    if (policy != property("BackupPolicy").toString())
        clearFirstSyncChoice();
    publish(deviceSetupProperties(settings, m_guid));
    if (m_readiness.newIpod)
        publish({{u"NeedsSetup"_s, true}});
    publish({{u"Name"_s, settings.value(u"name"_s).toString(u"iPod "_s + m_guid)},
             {u"BodyColor"_s, settings.value(u"bodyColor"_s).toString(look.bodyColor)},
             {u"WheelColor"_s, settings.value(u"wheelColor"_s).toString(look.wheelColor)},
             {u"Accent"_s,
              settings.value(u"accent"_s)
                  .toString(look.accent == core::AccentChoice::Wheel ? u"wheel"_s : u"body"_s)},
             {u"AppearanceLabels"_s, appearanceLabels()},
             {u"PlugAction"_s, settings.value(u"plugAction"_s).toString(u"open"_s)},
             {u"BackupPolicy"_s, policy},
             {u"VideoFraming"_s, settings.value(u"videoFraming"_s).toString(u"fill"_s)},
             {u"AudioFormat"_s, settings.value(u"audioFormat"_s).toString(u"aac"_s)},
             {u"SyncEjectLinked"_s, syncEjectLinked(settings)},
             {u"SettingsRevision"_s, m_settings.revision}});
    const auto body = property("BodyColor").toString();
    const auto wheel = property("WheelColor").toString();
    const auto choice = property("Accent").toString();
    const auto accent = accentColor(body, wheel, choice);
    publish({{u"AccentColor"_s, accent},
             {u"SecondaryAccentColor"_s, secondaryAccentColor(body, wheel, choice)},
             {u"LightAccentText"_s, useLightAccentText(accent)},
             {u"AddText"_s, addText(property("Name").toString())}});
    publishActions();
    publishDisplay();
}

void DeviceObject::changeState(DeviceEvent event) {
    m_state = deviceTransition(m_state, event);
    publish({{u"State"_s, deviceStateName(m_state)}});
    publishActions();
    publishDisplay();
}

DeviceActions DeviceObject::actions(std::optional<bool> backupVerified) const {
    auto readiness = m_readiness;
    readiness.backupVerified = backupVerified.value_or(property("HasInitialBackup").toBool());
    readiness.needsSetup = property("NeedsSetup").toBool();
    auto result =
        deviceActions(m_state, m_discoveryAvailable && m_live && m_live->load() && !m_ejected,
                      readiness, (m_busy && !m_backupRunning) || ejectInProgress(),
                      m_syncRunning && m_job && m_job->canStopSync(), m_problems,
                      m_syncRunning || ejectInProgress());
    if (m_backupRunning)
        result.canBackup = result.canRestore = result.canPrepare = false;
    if (m_stagingInvalidated)
        result.canSync = false;
    return result;
}

void DeviceObject::publishActions(QVariantMap values) {
    const auto backup = values.constFind(u"HasInitialBackup"_s);
    const auto current =
        actions(backup == values.cend() ? std::nullopt : std::optional(backup->toBool()));
    values.insert(u"CanSync"_s, current.canSync);
    values.insert(u"CanRenameIpod"_s, current.canSync && !m_busy);
    values.insert(u"CanSetClock"_s, current.canSync && !m_busy);
    values.insert(u"CanEject"_s, current.canEject);
    values.insert(u"CanBackup"_s, current.canBackup);
    values.insert(u"CanStopSync"_s, current.canStopSync);
    values.insert(u"RecoveryAction"_s, current.recoveryAction);
    values.insert(u"SetupBlockedReason"_s, setupBlockedReason());
    values.insert(u"FirstImportChoice"_s,
                  m_firstImportEstimate && m_readiness.waitingForFirstImport &&
                          !property("NeedsSetup").toBool() && m_live && m_live->load() &&
                          !m_ejected && !m_busy
                      ? presentFirstImport(*m_firstImportEstimate, property("Name").toString(),
                                           backupPolicy(m_settings.value) == BackupPolicy::Connect)
                      : QVariantMap{});
    publish(values);
}

QString DeviceObject::setupBlockedReason() const {
    return setupFinishBlockedReason(m_live && m_live->load() && !m_ejected,
                                    m_databaseState.has_value(), m_busy, m_readiness.newIpod);
}

SetupWait DeviceObject::currentSetupWait() const {
    // A new iPod finishes setup through its own job, which also creates the database.
    return setupWait(m_readiness.waitingForSetup,
                     !m_readiness.newIpod && !waitForSetupBeforeImport(m_settings.value),
                     m_firstImportEstimate.has_value());
}

void DeviceObject::setupFinished() {
    m_readiness.waitingForSetup = m_live && m_live->load() && !m_ejected;
    m_readiness.waitingForFirstImport = false;
    m_autoSyncOnAttachment = false;
    offerFirstImportAfterSetup();
    startCheckAfterSetup();
}

void DeviceObject::offerFirstImportAfterSetup() {
    if (currentSetupWait() == SetupWait::Question) {
        m_readiness.waitingForSetup = false;
        m_readiness.waitingForFirstImport = true;
    }
    publishActions();
}

// Without a question the import has nothing to ask, only to check. Other work comes first.
bool DeviceObject::startCheckAfterSetup() {
    if (m_busy || currentSetupWait() != SetupWait::Check)
        return false;
    const bool started = admitJob(Operation::Prepare, {}, explicitPrepareArgument).result.ok();
    // A refused check stays pending: finished work, a dropped eject or Retry starts it later.
    m_readiness.waitingForSetup = !started;
    m_readiness.setupCheckRefused = !started;
    publishActions();
    return started;
}

QDBusObjectPath DeviceObject::StartFirstImport() {
    m_callbacks.activity();
    if (m_busy) {
        sendError({u"Busy"_s, u"This iPod already has work in progress"_s});
        return noObject();
    }
    if (property("FirstImportChoice").toMap().isEmpty()) {
        sendError({u"NotFound"_s, u"No first import choice is pending"_s});
        return noObject();
    }
    if (const auto admitted = available(Operation::Prepare); !admitted.ok()) {
        sendError(admitted);
        return noObject();
    }
    Settings state(m_paths.deviceState(m_guid), SettingsFile::DeviceState);
    if (const auto loaded = state.load(); !loaded.ok()) {
        sendError(loaded);
        return noObject();
    }
    if (const auto saved = confirmFirstImport(state); !saved.ok()) {
        sendError(saved);
        return noObject();
    }
    m_autoSyncOnAttachment = false;
    const auto started = job(Operation::Prepare);
    if (started != noObject()) {
        m_readiness.waitingForFirstImport = false;
        m_firstImportEstimate.reset();
        publishActions();
    }
    return started;
}

void DeviceObject::setBusy(bool busy) {
    m_busy = busy;
    publishActions();
    if (!busy)
        resumeStagingRepair();
}

void DeviceObject::publishDisplay() {
    const bool databaseStatus = m_databaseState && m_state == DeviceState::Ready;
    const auto state = databaseStatus && *m_databaseState != core::DeviceDatabaseState::Ok
                           ? databaseStateKey(*m_databaseState)
                           : deviceStateName(m_state);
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
    const auto background = m_job && m_jobAttachment == m_live ? m_progress : Progress{};
    const auto runningKind = m_job && m_job->property("State").toString() == u"running"_s
                                 ? m_job->property("Kind").toString()
                                 : QString();
    const bool onMountedIpod =
        m_job && m_jobAttachment == m_live && m_live && m_live->load() && !m_ejected;
    const bool backingUp =
        runningKind == u"backup" || (m_job && (background.phase == BackgroundPhase::CopyBackup ||
                                               background.phase == BackgroundPhase::VerifyBackup));
    publish(
        {{u"State"_s, deviceLcdState(state, backingUp)},
         {u"StatusText"_s,
          databaseStatus && *m_databaseState != core::DeviceDatabaseState::Ok
              ? databaseStateText(*m_databaseState)
              : deviceStatus(state, done, total, false, formatBackgroundProgress(background))},
         {u"ShortStatusText"_s,
          databaseStatus && *m_databaseState != core::DeviceDatabaseState::Ok
              ? databaseStateText(*m_databaseState)
              : deviceStatus(state, done, total, true, formatBackgroundProgress(background, true))},
         {u"UnplugWarning"_s, unplugWarning(runningKind, onMountedIpod)},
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
    const bool attached =
        !m_live || !m_disk.sameAttachment(disk) ||
        (!m_disk.filesystem.isEmpty() && (m_disk.filesystem != disk.filesystem ||
                                          m_disk.filesystemNumber != disk.filesystemNumber));
    if (attached) {
        // During PowerOff, a disappearing partition is not a new connection.
        if (m_disk.sameAttachment(disk) && (m_state == DeviceState::Ejecting || m_ejected)) {
            m_disk = disk;
            return;
        }
        if (m_live)
            m_live->store(false);
        clearBattery();
        m_live = std::make_shared<std::atomic_bool>(true);
        m_readiness = {};
        m_firstImportEstimate.reset();
        m_databaseState.reset();
        resetBackupAttachment();
        m_ejected = false;
        m_waitForSeat = true;
        m_seatReady = false;
        m_autoSyncOnAttachment = !property("NeedsSetup").toBool() &&
                                 property("PlugAction").toString() == u"sync-eject"_s;
        m_waitForGui = property("PlugAction").toString() == u"open"_s;
        publish({{u"HasInitialBackup"_s, false}});
        changeState(DeviceEvent::Attach);
        clearAttachmentProblems();
        Settings state(m_paths.deviceState(m_guid), SettingsFile::DeviceState);
        if (state.load().ok())
            applyProblems({.imports = importSkipRows(loadImportSkips(state.value))});
    }
    const auto hadMount = !m_disk.mounts.value(m_disk.filesystem).isEmpty();
    m_disk = disk;
    if (hadMount && disk.mounts.value(disk.filesystem).isEmpty() && m_readiness.mountedIdentity &&
        m_state != DeviceState::Ejecting && !m_ejected) {
        m_readiness = {};
        resetBackupAttachment();
        m_waitForSeat = true;
        m_seatReady = false;
        changeState(DeviceEvent::Attach);
    }
    reconsider();
    if (attached) {
        m_batteryTimer.start();
        refreshBattery();
    }
}

void DeviceObject::detach(const QString &objectPath) {
    if (!m_live || (!objectPath.isEmpty() && objectPath != m_disk.drive &&
                    objectPath != m_disk.block && objectPath != m_disk.filesystem))
        return;
    m_live->store(false);
    m_live.reset();
    m_disk = {};
    clearAttachmentProblems();
    clearBattery();
    m_waitForSeat = m_waitForGui = m_seatReady = m_ejected = false;
    m_readiness = {};
    m_firstImportEstimate.reset();
    resetBackupAttachment();
    publish({{u"HasInitialBackup"_s, false}});
    changeState(DeviceEvent::Detach);
    showOfflineStaging();
}

void DeviceObject::clearAttachmentProblems() {
    m_problems.failures.clear();
    m_problems.plan.clear();
    m_problems.imports.clear();
    applyProblems({});
}

void DeviceObject::showOfflineStaging() {
    // Presence changes never rescan staging: the last scan already holds the last-sync view.
    auto offline = std::exchange(m_offlineStaging, std::nullopt);
    if (!offline)
        return;
    m_tracks = std::move(offline->tracks);
    m_playlists = std::move(offline->playlists);
    m_summaryRemovals = offline->summaryRemovals;
    publish({{u"PendingAdds"_s, offline->adds},
             {u"PendingUpdates"_s, offline->updates},
             {u"PendingRemoves"_s, offline->removes}});
    publishDisplay();
    emit StagingChanged();
    emit LibraryTargetChanged();
}

void DeviceObject::retire() {
    m_retiring = true;
    m_stagingInvalidated = false;
    m_refreshScheduled = false;
    if (m_live)
        m_live->store(false);
    m_live.reset();
    m_waitForSeat = m_waitForGui = m_loadStaging = m_autoSyncOnAttachment = false;
    if (m_workCancel)
        m_workCancel->store(true);
    while (!m_queue.isEmpty())
        m_callbacks.finishJob(m_queue.dequeue().object, cancelled());
    m_batteryTimer.stop();
    m_batteryPending.reset();
    m_stagingLoadEnabled = false;
    if (auto eject = std::exchange(m_pendingEject, std::nullopt))
        m_callbacks.finishJob(eject->object, {u"NotConnected"_s, u"The iPod connection changed"_s});
    const auto workers = {m_worker.get(), m_deviceProbeWorker.get()};
    const auto pending = std::make_shared<int>(std::count_if(
        workers.begin(), workers.end(), [](auto *worker) { return worker != nullptr; }));
    if (*pending == 0) {
        deleteLater();
        return;
    }
    // Jobs are service-owned, but their completion runs here. Drain both queues
    // before deleting this context so every admitted job publishes its result.
    for (auto *worker : workers) {
        if (worker)
            worker->submit(
                this, [](const auto &, const auto &) { return WorkResult{}; },
                [this, pending](WorkResult) {
                    if (--*pending == 0)
                        deleteLater();
                },
                std::make_shared<std::atomic_bool>(false));
    }
}

void DeviceObject::clearBattery() {
    m_batteryTimer.stop();
    m_batteryPending.reset();
    publish(batteryProperties({}));
}

void DeviceObject::refreshBattery() {
    if (!m_live || m_ejected || ejectInProgress() || m_disk.usbSysPath.isEmpty() ||
        m_batteryPending == m_live)
        return;
    if (!m_deviceProbeWorker)
        m_deviceProbeWorker = std::make_unique<Worker>(m_mediaGate);
    const auto live = m_live;
    m_batteryPending = live;
    m_deviceProbeWorker->submit(
        this,
        [disk = m_disk, live](const auto &, const auto &) {
            core::BatteryReading reading;
            if (attachmentPresent(disk, live)) {
                reading = core::readSysfsBattery(core::findDevicePowerSupply(disk.usbSysPath));
                if (!attachmentPresent(disk, live))
                    reading = {};
            }
            WorkResult out;
            out.properties = batteryProperties(reading);
            return out;
        },
        [this, live](WorkResult out) {
            if (m_batteryPending != live)
                return;
            m_batteryPending.reset();
            if (startPendingEject())
                return;
            if (m_live == live && !m_ejected)
                publish(out.properties);
        },
        live);
}

DeviceRequest DeviceObject::request(Operation operation, const QStringList &ids,
                                    const QString &argument) {
    m_settings.load();
    applySettings();
    DeviceRequest out{operation, m_disk,  m_live, m_settings.value, m_callbacks.appSettings(),
                      ids,       argument};
    if (m_callbacks.libraryStagingRoots)
        out.libraryStagingRoots = m_callbacks.libraryStagingRoots();
    return out;
}

void DeviceObject::submit(DeviceRequest req, JobObject *job, Done done) {
    if (!m_worker)
        m_worker = std::make_unique<Worker>(
            m_mediaGate, [this](bool pending, bool changed) { artworkReady(pending, changed); });
    m_workCancel = job ? job->cancel : std::make_shared<std::atomic_bool>(false);
    m_worker->submit(
        this,
        [worker = m_work, run = m_callbacks.runWork, req](const auto &cancel, const auto &report) {
            if (run)
                return run(req, cancel, report);
            return worker->run(req, cancel, report);
        },
        [this, job, done = std::move(done)](WorkResult out) {
            // Saved observations and key migrations survive failure, cancellation and detach.
            if (out.playsChanged && m_callbacks.playsChanged)
                m_callbacks.playsChanged();
            const auto cancel = std::exchange(m_workCancel, {});
            if (!job && cancel->load() && out.result.ok())
                out.result = cancelled();
            done(std::move(out));
        },
        m_workCancel,
        [this, job](const Progress &p) {
            if (p.syncPublication)
                publishActions();
            if (job)
                job->update(p);
            updateProgress(p);
        });
}

void DeviceObject::updateProgress(const Progress &progress) {
    const bool phaseChanged = m_progress.phase != progress.phase;
    m_progress = progress;
    if (!progress.observedProperties.isEmpty())
        publish(progress.observedProperties);
    const bool conversionChanged = m_converting != progress.converting;
    m_converting = progress.converting;
    m_conversionProgress = progress.conversion;
    const bool copyChanged = progress.copies && (m_copying != progress.copies->copying ||
                                                 m_added != progress.copies->added);
    if (copyChanged) {
        m_copying = progress.copies->copying;
        m_added = progress.copies->added;
        m_copyRows = progress.copies->rows.values();
    }
    publishDisplay();
    if (phaseChanged)
        flushProperties();
    if (conversionChanged || copyChanged)
        emit StagingChanged();
    if (conversionChanged)
        emit LibraryTargetChanged();
}

void DeviceObject::invalidateStaging() {
    if (m_retiring)
        return;
    m_stagingInvalidated = true;
    ++m_stagingVersion;
    m_stagingStamp.clear();
    m_tracks.clear();
    m_playlists.clear();
    m_offlineStaging.reset();
    m_summaryRemovals = 0;
    emit StagingChanged();
    emit LibraryTargetChanged();
    scheduleStagingRefresh();
}

void DeviceObject::resumeStagingRepair() {
    if (m_stagingInvalidated && !m_retiring)
        scheduleStagingRefresh();
}

void DeviceObject::apply(WorkResult &out) {
    if (out.stagingInvalidated)
        invalidateStaging();
    else if (out.stagingChanged)
        m_stagingInvalidated = false;
    if (out.databaseState) {
        m_databaseState = out.databaseState;
        m_readiness.newIpod = *out.databaseState == core::DeviceDatabaseState::New;
    }
    m_readiness.initialBackupSkipped = out.initialBackupSkipped;
    observeFirstSync(out);
    if (out.unstageUndoDisplay && out.unstageUndoDisplay->first != m_undoToken) {
        m_undoToken = out.unstageUndoDisplay->first;
        m_removedTitle = out.unstageUndoDisplay->second;
    }
    if (out.stagingChanged)
        m_summaryRemovals = out.summaryRemovals;
    applyProblems(out.problems, out.properties);
    applySettings();
    if (out.stagingChanged) {
        ++m_stagingVersion;
        m_stagingStamp = std::move(out.stagingStamp);
        m_tracks = std::move(out.tracks);
        m_playlists = std::move(out.playlists);
        m_offlineStaging = std::move(out.offlineStaging);
        emit StagingChanged();
        emit LibraryTargetChanged();
        if (!m_live || m_ejected)
            showOfflineStaging();
    }
    if (out.libraryChanged)
        m_callbacks.libraryChanged();
}

void DeviceObject::applyProblems(const ProblemUpdate &update, QVariantMap values) {
    mergeDeviceProblems(m_problems, update);
    values.insert(u"Problems"_s,
                  QVariant::fromValue(withProblemJobs(m_problems.rows(), m_problemJobs)));
    publishActions(std::move(values));
}

void DeviceObject::checkSession() {
    m_checkingSession = true;
    m_probeCancel = std::make_shared<std::atomic_bool>(false);
    if (!m_deviceProbeWorker)
        m_deviceProbeWorker = std::make_unique<Worker>(m_mediaGate);
    const auto live = m_live;
    m_callbacks.beginSessionProbe(this);
    m_deviceProbeWorker->submit(
        this,
        [disk = m_disk, live, checkGui = m_waitForGui,
         probe = m_callbacks.probeSession](const auto &cancel, const auto &) {
            return cancel.load() ? WorkResult{} : probe(disk, live, checkGui);
        },
        [this, live](WorkResult out) { sessionChecked(live, out); }, m_probeCancel);
}

void DeviceObject::sessionChecked(const Attachment &live, const WorkResult &out) {
    m_checkingSession = false;
    m_probeCancel.reset();
    resumeStagingRepair();
    if (!m_callbacks.releaseSessionProbe(this))
        return;
    if (startPendingEject())
        return;
    if (live != m_live) {
        reconsider();
        return;
    }
    openAppIfReady(out);
    m_seatReady = out.active;
    if (!startPrepareIfReady() && std::exchange(m_loadStaging, false))
        refreshStaging();
}

void DeviceObject::openAppIfReady(const WorkResult &session) {
    if (!m_waitForGui || !m_disk.sequence || property("PlugAction").toString() != u"open"_s ||
        !shouldOpenAppImmediately(core::PlugAction::OpenIPut, session.graphical, false) ||
        !m_callbacks.attachmentIsPresent(m_disk, m_live))
        return;
    m_waitForGui = false;
    if (claimPlugAction(m_plugJournal, m_boot, m_disk.sequence, core::PlugAction::OpenIPut))
        m_callbacks.activate(m_guid, this);
}

bool DeviceObject::startPrepareIfReady() {
    if (!m_waitForSeat || !m_seatReady || m_busy || ejectInProgress() || m_checkingSession ||
        m_disk.filesystem.isEmpty())
        return false;
    // A refused check stays pending; the service looks again every few seconds.
    const bool started = admitJob(Operation::Prepare).result.ok();
    m_waitForSeat = !started;
    if (started)
        m_loadStaging = false;
    return started;
}

void DeviceObject::reconsider() {
    if (!m_discoveryAvailable || !m_live || m_ejected || ejectInProgress() || m_checkingSession)
        return;
    if (m_readiness.autoSyncRefused && !m_busy && actions().canSync)
        startAutoSync(*m_readiness.autoSyncRefused);
    if (!m_waitForSeat && !m_waitForGui)
        return;
    // A pending activation uses the probe worker, never the Prepare/staging queue.
    if (m_waitForGui || !startPrepareIfReady())
        checkSession();
}

void DeviceObject::loadStaging() {
    if (std::exchange(m_stagingLoadEnabled, true))
        return;
    if (m_checkingSession)
        m_loadStaging = true;
    else
        refreshStaging();
}

void DeviceObject::setDiscoveryAvailable(bool available) {
    m_discoveryAvailable = available;
    if (!available)
        detach();
    publishActions();
}

void DeviceObject::refreshStaging() {
    const auto root = property("StagingPath").toString();
    if (!m_stagingLoadEnabled || m_busy || ejectInProgress() || m_checkingSession ||
        m_checkingStaging || root.isEmpty() ||
        (m_live && waitForSetupBeforeImport(m_settings.value)))
        return;
    m_checkingStaging = true;
    m_stagingCancel = std::make_shared<std::atomic_bool>(false);
    m_callbacks.pendingCalls(1);
    if (!m_worker)
        m_worker = std::make_unique<Worker>(
            m_mediaGate, [this](bool pending, bool changed) { artworkReady(pending, changed); });
    m_worker->submit(
        this,
        [root](const auto &cancel, const auto &) {
            WorkResult out;
            out.stagingStamp = stagingStamp(root, &cancel);
            return out;
        },
        [this, version = m_stagingVersion](WorkResult out) {
            m_checkingStaging = false;
            m_stagingCancel.reset();
            m_callbacks.pendingCalls(-1);
            if (m_retiring)
                return;
            if (startPendingEject())
                return;
            if (m_busy || m_checkingSession)
                return;
            if (version == m_stagingVersion &&
                (m_stagingInvalidated || !version || out.stagingStamp != m_stagingStamp))
                admitJob(Operation::Refresh);
            else
                resumeStagingRepair();
        },
        m_stagingCancel);
}

void DeviceObject::scheduleStagingRefresh() {
    if (m_retiring || !m_stagingLoadEnabled || m_busy || ejectInProgress() || m_refreshScheduled ||
        m_checkingSession || m_checkingStaging)
        return;
    m_refreshScheduled = true;
    QTimer::singleShot(0, this, [this] {
        m_refreshScheduled = false;
        refreshStaging();
    });
}

Result DeviceObject::available(Operation op) const {
    if (op == Operation::Eject && m_syncRunning)
        return {u"Busy"_s, u"Eject is unavailable while a sync is running"_s};
    if (ejectInProgress())
        return {u"Busy"_s, u"An eject is already in progress"_s};
    if (!m_discoveryAvailable &&
        (mountedOperation(op) || op == Operation::Eject || op == Operation::Prepare))
        return {u"Failed"_s, discoveryText(false)};
    if (m_busy && op != Operation::Eject)
        return {u"Busy"_s, u"This iPod already has work in progress"_s};
    if ((mountedOperation(op) || op == Operation::Eject) && (!m_live || m_ejected))
        return {u"NotConnected"_s, u"The iPod is not connected"_s};
    if (((op == Operation::Sync || op == Operation::RenameIpod || op == Operation::SetClock) &&
         !actions().canSync) ||
        (op == Operation::Eject && !actions().canEject))
        return {u"NotConnected"_s, u"The iPod is not ready"_s};
    if ((op == Operation::Backup && !actions().canBackup) ||
        (op == Operation::Restore && !actions().canRestore))
        return {u"NotConnected"_s, u"The iPod is not mounted and identity-verified"_s};
    return {};
}

QDBusObjectPath DeviceObject::job(Operation op, const QStringList &ids, const QString &argument,
                                  bool automatic, const std::optional<EditFields> &edit,
                                  bool combined) {
    const auto admission = admitJob(op, ids, argument, automatic, edit, combined);
    sendError(admission.result);
    return admission.path;
}

DeviceObject::Admission DeviceObject::admitJob(Operation op, const QStringList &ids,
                                               const QString &argument, bool automatic,
                                               const std::optional<EditFields> &edit,
                                               bool combined) {
    const bool queued = !ejectInProgress() && queuesBehindSync(op) &&
                        (m_syncRunning || !m_queue.isEmpty() ||
                         (m_job && (op == Operation::CleanUp || op == Operation::Edit ||
                                    op == Operation::SavePlaylist)));
    if (queued) {
        if (const auto result = queuedDeviceAdmission(m_queue.size()); !result.ok())
            return {result};
    }
    if (!queued) {
        if (const auto result = available(op); !result.ok())
            return {result};
    }
    auto *object = m_callbacks.addJob(jobKind(op), path());
    if (!object)
        return {{u"Failed"_s, u"Cannot export job"_s}};
    QueuedJob next{op,        queued ? queuedSelection(op, ids, argument) : ids,
                   argument,  object,
                   automatic, edit,
                   combined};
    if (op == Operation::Eject)
        queueEject(std::move(next));
    else if (queued)
        m_queue.enqueue(std::move(next));
    else
        startJob(std::move(next));
    return {{}, object->path()};
}

// Work ahead in the queue can change an artist or album, and with it the ID of the group. A waiting
// Fix keeps the files that were chosen; their own IDs follow the files, see jobFinished().
QStringList DeviceObject::queuedSelection(Operation op, const QStringList &ids,
                                          const QString &argument) const {
    if (op != Operation::CleanUp || argument != u"items"_s)
        return ids;
    return cleanupSelection(m_tracks, m_playlists, argument, ids).value_or(ids);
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
    const auto &[op, ids, argument, object, automatic, edit, combined] = queued;
    // Combined backups and ejects are not writing syncs; rename has its own publication gate.
    m_syncRunning = op == Operation::Sync;
    m_ejectRunning = op == Operation::Eject;
    m_backupRunning = op == Operation::Backup && !combined;
    if (op == Operation::Sync || op == Operation::Restore || op == Operation::Eject)
        dropRefusedAutoSync();
    if (!m_backupRunning)
        clearFirstSyncChoice();
    m_refreshing = op == Operation::Refresh;
    m_busy = true;
    if (const auto category = problemJob(op))
        applyProblems({.failure = JobProblemUpdate{*category, {}}});
    else
        publishActions();
    m_job = object;
    m_jobAttachment = m_live;
    if (op == Operation::Sync || op == Operation::Restore || op == Operation::SavePlaylist ||
        op == Operation::RenameIpod)
        object->enableSyncCancellation();
    if (op == Operation::Sync) {
        connect(object, &JobObject::cancelRequested, this, [this] { publishActions(); });
    }
    publish({{u"ActiveJob"_s, QVariant::fromValue(object->path())}});
    if (op == Operation::Prepare && !property("HasInitialBackup").toBool())
        changeState(DeviceEvent::FirstConnect);
    else if (op == Operation::Sync || op == Operation::Restore)
        changeState(DeviceEvent::Sync);
    else if (op == Operation::Eject) {
        m_beforeEject = m_state;
        changeState(DeviceEvent::Eject);
    }
    auto req = request(op, ids, argument);
    req.edit = edit;
    if (op == Operation::Sync || op == Operation::SavePlaylist || op == Operation::RenameIpod)
        req.beginSyncPublication = [object] { return object->beginSyncPublication(); };
    else if (op == Operation::Restore)
        req.beginRestorePublication = [object] { return object->beginSyncPublication(); };
    const auto title = op == Operation::Unstage ? removalTitle(ids) : QString();
    object->start();
    if (const auto initial = initialBackgroundProgress(op);
        initial.phase != BackgroundPhase::None) {
        object->update(initial);
        updateProgress(initial);
    } else if (op == Operation::Eject && combined) {
        const Progress ejecting{.phase = BackgroundPhase::Eject};
        object->update(ejecting);
        updateProgress(ejecting);
    } else {
        publishDisplay();
    }
    auto finished = [this, live = req.live, op, object, automatic, combined,
                     title](WorkResult out) {
        if (op == Operation::Unstage && !out.undo.isEmpty()) {
            m_removedTitle = out.result.ok() ? title : u"%1 item(s)"_s.arg(out.processedCount);
            m_undoToken = out.undo;
            object->setUndoToken(out.undo);
        }
        jobFinished(op, std::move(out), object, live == m_live, automatic, combined);
    };
    if ((op == Operation::Stage || op == Operation::StagePaths) &&
        m_callbacks.prepareLibrarySelection) {
        submitPreparedStage(req, object, std::move(finished));
    } else
        submit(req, object, std::move(finished));
}

void DeviceObject::submitPreparedStage(DeviceRequest request, JobObject *job, Done done) {
    auto waiting = std::make_shared<std::optional<Done>>(std::move(done));
    auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = connect(
        job, &JobObject::cancelRequested, this,
        [waiting] {
            if (!*waiting)
                return;
            auto finish = std::move(waiting->value());
            waiting->reset();
            WorkResult out;
            out.result = cancelled();
            finish(std::move(out));
        },
        Qt::QueuedConnection);
    m_callbacks.prepareLibrarySelection(
        request, [guard = QPointer<DeviceObject>(this), request, job, waiting, connection,
                  finishJob = m_callbacks.finishJob](Result result) mutable {
            QObject::disconnect(*connection);
            if (!*waiting)
                return;
            auto finish = std::move(waiting->value());
            waiting->reset();
            if (!guard) {
                finishJob(job, {u"NotConnected"_s, u"The iPod connection changed"_s});
                return;
            }
            if (job->cancel->load())
                result = cancelled();
            if (!result.ok()) {
                WorkResult out;
                out.result = std::move(result);
                finish(std::move(out));
            } else
                guard->submit(request, job, std::move(finish));
        });
}

void DeviceObject::startQueuedJob() {
    advanceDeviceQueue(
        m_queue, [this](QueuedJob next) { startJob(std::move(next)); }, m_callbacks.finishJob,
        [this] { return m_busy || ejectInProgress(); });
}

bool DeviceObject::ejectInProgress() const {
    return m_pendingEject.has_value() || m_ejectRunning;
}

void DeviceObject::queueEject(QueuedJob eject) {
    m_pendingEject = std::move(eject);
    m_ejectAttachment = m_live;
    clearFirstSyncChoice(); // A pending first-sync prompt never holds the iPod.
    publishActions();
    if (m_job)
        m_job->requestCancel();
    else if (m_workCancel)
        m_workCancel->store(true);
    for (const auto &cancel : {m_stagingCancel, m_probeCancel}) {
        if (cancel)
            cancel->store(true);
    }
    if (auto *library = m_callbacks.stagingLibraryJob ? m_callbacks.stagingLibraryJob() : nullptr) {
        m_ejectWaitsForLibrary = library;
        connect(library, &JobObject::Finished, this, [this] {
            m_ejectWaitsForLibrary.clear();
            startPendingEject();
        });
        library->requestCancel();
    }
    startPendingEject();
}

bool DeviceObject::startPendingEject() {
    if (!m_pendingEject)
        return false;
    // Run only after the last completion callback has applied state and finished its job.
    if (m_busy || m_checkingStaging || m_checkingSession || m_batteryPending ||
        m_ejectWaitsForLibrary)
        return true;
    while (!m_queue.isEmpty())
        m_callbacks.finishJob(m_queue.dequeue().object, cancelled());
    const auto sameAttachment = m_ejectAttachment && m_ejectAttachment == m_live && m_live->load();
    m_ejectAttachment.reset();
    auto eject = *std::exchange(m_pendingEject, std::nullopt);
    if (eject.object->cancel->load() || !sameAttachment) {
        m_callbacks.finishJob(eject.object,
                              sameAttachment
                                  ? cancelled()
                                  : Result{u"NotConnected"_s, u"The iPod connection changed"_s});
        publishActions();
        startCheckAfterSetup();
        reconsider();
    } else {
        m_waitForSeat = m_waitForGui = m_loadStaging = m_autoSyncOnAttachment = false;
        startJob(std::move(eject));
    }
    return true;
}

void DeviceObject::jobFinished(Operation op, WorkResult out, JobObject *object, bool current,
                               bool automatic, bool combined) {
    const bool cancelRequested = object->cancel->load();
    for (const auto &skipped : skippedDevicePaths(out))
        m_problemJobs.insert(skipped, object->path().path());
    if (m_pendingEject && cancelRequested && out.result.ok())
        out.result = cancelled();
    const bool combinedSync = combined && (op == Operation::Sync || op == Operation::Backup);
    const bool eject = ejectsAfterSync(combinedSync, cancelRequested, out.result.ok(), current) &&
                       m_live && m_discoveryAvailable;
    if (combinedSync && out.result.ok() && !eject) {
        if (cancelRequested)
            out.result = cancelled();
        else if (!current || !m_live)
            out.result = {u"NotConnected"_s, u"The iPod connection changed"_s};
        else
            out.result = {u"Failed"_s, discoveryText(false)};
    }
    m_syncRunning = m_ejectRunning = false;
    m_backupRunning = false;
    m_refreshing = false;
    m_busy = false;
    m_job = nullptr;
    m_jobAttachment.reset();
    // Waiting jobs name library items when they stage, and staged files otherwise.
    for (auto &waiting : m_queue) {
        if (waiting.operation != Operation::Stage && waiting.operation != Operation::StagePaths)
            waiting.ids = followMoves(waiting.ids, out.stagingMoves);
    }
    const bool hadLiveRows = !m_copying.isEmpty() || !m_added.isEmpty();
    m_copying.clear();
    m_added.clear();
    m_copyRows.clear();
    updateProgress({});
    if (hadLiveRows && (!out.stagingChanged || !current))
        emit StagingChanged();
    if (!eject)
        publish({{u"ActiveJob"_s, QVariant::fromValue(noObject())}});
    if (out.undoExpired) {
        m_removedTitle.clear();
        m_undoToken.clear();
    }
    if (out.rememberedAlias && m_callbacks.rememberAlias) {
        const auto &[oldArtist, artist] = *out.rememberedAlias;
        const auto result = m_callbacks.rememberAlias(oldArtist, artist);
        if (!result.ok() && out.result.ok())
            out.result = result;
    }
    if (current) {
        if (op == Operation::Prepare || op == Operation::Sync || op == Operation::Restore ||
            op == Operation::RenameIpod)
            m_readiness.requiresRestore = out.requiresRestore;
        if (op == Operation::Prepare || op == Operation::Restore)
            m_readiness.recoveredStateCheckFailed = out.recoveredStateCheckFailed;
        if (op == Operation::Restore && out.result.ok())
            m_problems.failures.clear();
        if (const auto category = problemJob(op))
            out.problems.failure =
                JobProblemUpdate{*category, jobFailureRows(out.result, object->path().path())};
        if (op == Operation::Prepare) {
            m_readiness.mountedIdentity = out.mountedIdentity;
            m_readiness.databaseReadable = out.databaseReadable.value_or(false);
            m_readiness.importComplete = out.importComplete;
            m_readiness.waitingForSetup = out.waitingForSetup;
            m_readiness.waitingForFirstImport = out.waitingForFirstImport;
            m_firstImportEstimate = out.firstImportEstimate;
        } else if (op == Operation::Sync || op == Operation::Restore) {
            if (out.databaseReadable)
                m_readiness.databaseReadable = *out.databaseReadable;
            if (out.hasPlan())
                m_readiness.importComplete = out.importComplete;
        }
    }
    // Staging contents still apply; the plan was made for another attachment.
    if (!current && op == Operation::Refresh)
        useOfflineStaging(out);
    if (current || (!mountedOperation(op) && op != Operation::Prepare && op != Operation::Eject))
        apply(out);
    else // Saved records persist, but a past attachment's errors must not reappear.
        applyProblems({.stateRecovery = out.problems.stateRecovery});
    if (current && op == Operation::Prepare)
        offerFirstImportAfterSetup();
    if (!current && !m_live && op == Operation::Eject && out.result.ok()) {
        // PowerOff normally removes objects before its method reply is delivered.
        changeState(DeviceEvent::PoweredOff);
    } else if (current && op == Operation::Prepare) {
        m_waitForSeat = !out.active && out.result.code != u"Cancelled"_s;
        m_seatReady = out.active;
        changeState(out.result.ok() || (out.databaseState &&
                                        *out.databaseState != core::DeviceDatabaseState::Ok)
                        ? DeviceEvent::Prepared
                        : DeviceEvent::Fail);
    } else if (current && op == Operation::Eject) {
        if (out.sameMountAfterEject) {
            m_state = m_beforeEject;
            publish({{u"State"_s, deviceStateName(m_state)}});
            publishActions();
            publishDisplay();
        } else {
            m_readiness = {};
            clearAttachmentProblems();
            m_ejected = out.ejectOutcome == EjectOutcome::PoweredOff;
            if (m_ejected) {
                clearBattery();
                showOfflineStaging();
            }
            publish({{u"HasInitialBackup"_s, false}});
            changeState(m_ejected ? DeviceEvent::Safe : DeviceEvent::Fail);
        }
    } else if (current && (op == Operation::Sync || op == Operation::Restore)) {
        if (out.result.ok())
            changeState(DeviceEvent::Prepared);
        else
            changeState(out.result.code == u"Cancelled"_s ? DeviceEvent::Prepared
                                                          : DeviceEvent::Fail);
    }
    if (current && op == Operation::Sync && out.result.ok() && out.needsPostSyncBackup &&
        m_discoveryAvailable && m_live) {
        if (eject) {
            startJob({Operation::Backup, {}, {}, object, false, {}, true});
            return;
        }
        flushProperties(); // Publish the owning Problems row before the terminal job result.
        m_callbacks.finishJob(object, out.result);
        if (!admitJob(Operation::Backup).result.ok())
            startQueuedJob();
        return;
    }
    if (eject) {
        startJob({Operation::Eject, {}, {}, object, false, {}, true});
        return;
    }
    flushProperties();
    m_callbacks.finishJob(object, out.result);
    if (startPendingEject())
        return;
    if (current && out.result.ok() && op == Operation::Prepare && !out.explicitPrepare &&
        !out.waitingForSetup && !out.waitingForFirstImport) {
        if (!out.firstSyncEstimate || !startConnectBackup())
            syncAndEjectAfterPrepare(out);
    } else if (current && out.result.ok() && op == Operation::Backup && automatic &&
               m_queue.isEmpty()) {
        syncAndEjectAfterPrepare(out);
    } else if (ejectsAfterSync(automatic && op == Operation::Sync, cancelRequested, out.result.ok(),
                               current))
        admitJob(Operation::Eject);
    if (!startPrepareIfReady() && !startCheckAfterSetup())
        startQueuedJob();
    // A completed repair must not retry itself on failure. Other work releasing
    // the device wakes a retained request that its earlier timer could not run.
    if (op != Operation::Refresh)
        resumeStagingRepair();
    if (!current)
        reconsider();
}

void DeviceObject::syncAndEjectAfterPrepare(const WorkResult &out) {
    if (out.hasPlan() || m_readiness.firstSyncPlan)
        startAutoSync(out.firstConnect);
}

// The user was faster, or wants something else. The claim says so after a restart, too.
void DeviceObject::dropRefusedAutoSync() {
    if (std::exchange(m_readiness.autoSyncRefused, std::nullopt) &&
        !claimPlugAction(m_plugJournal, m_boot, m_disk.sequence, core::PlugAction::SyncAndEject))
        qWarning().noquote() << "Cannot record that the automatic sync is done:" << m_guid;
}

void DeviceObject::startAutoSync(bool firstConnect) {
    m_readiness.autoSyncRefused.reset();
    if (!m_autoSyncOnAttachment || !m_live || m_disk.sequence == 0)
        return;
    if (property("PlugAction").toString() != u"sync-eject"_s ||
        (!property("HasInitialBackup").toBool() && property("BackupPolicy").toString() != u"off") ||
        !actions().canSync)
        return;
    const auto behavior =
        plannedPlugBehavior(core::PlugAction::SyncAndEject, false, m_problems.plan, firstConnect);
    // The claim is on the disk before the sync starts, so a crash can't make it run twice.
    if (!claimPlugAction(m_plugJournal, m_boot, m_disk.sequence, core::PlugAction::SyncAndEject) ||
        behavior != core::PlugBehavior::SyncThenEject ||
        admitJob(Operation::Sync, {}, {}, true).result.ok())
        return;
    // Nothing ran. If the claim can't be given back, this connection stays without the sync.
    if (releasePlugAction(m_plugJournal, m_boot, m_disk.sequence, core::PlugAction::SyncAndEject))
        m_readiness.autoSyncRefused = firstConnect;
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
               else if (operation == Operation::GetPlaylist)
                   args.append(out.playlist);
               sendReply(call, out.result, args);
               setBusy(false);
               m_callbacks.pendingCalls(-1);
               if (startPendingEject())
                   return;
               if (!startCheckAfterSetup() && m_waitForSeat)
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
    if (calledFromDBus())
        scheduleStagingRefresh();
    if (summary && (!m_stagingVersion || m_stagingInvalidated)) {
        sendError({u"NotReady"_s, u"The iPod folder is still loading"_s});
        return {};
    }
    const auto rows = stagingView(view, query);
    if (summary)
        *summary = itemSummary(view, rows);
    return rows;
}

void DeviceObject::notifyPlaysChanged() {
    emit StagingChanged();
}

Rows DeviceObject::stagingView(const QString &view, const QVariantMap &query) const {
    auto tracks = withConvertingTrack(m_tracks, m_converting);
    for (const auto &row : m_copyRows)
        tracks = withConvertingTrack(std::move(tracks), row);
    tracks = withPlayStats(
        std::move(tracks),
        m_callbacks.playSnapshot ? m_callbacks.playSnapshot() : core::PlaySnapshot{}, m_guid);
    return presentPlayRows(
        presentStagingRows(itemView(withSyncRows(std::move(tracks), m_copying, m_added),
                                    m_playlists, {}, view, query),
                           view),
        query.value(u"sort"_s).toString(), QDateTime::currentDateTime());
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
    if (ids.isEmpty()) {
        sendError({u"InvalidArgument"_s, u"Select library items to stage"_s});
        return noObject();
    }
    return job(Operation::Stage, ids);
}

QDBusObjectPath DeviceObject::StagePaths(const QStringList &paths) {
    m_callbacks.activity();
    if (!validStagePaths(paths)) {
        sendError({u"InvalidArgument"_s, u"Select one or more absolute local paths"_s});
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

QVariantMap DeviceObject::GetPlaylist(const QString &id) {
    m_callbacks.activity();
    localCall(Operation::GetPlaylist, {id});
    return {};
}

QDBusObjectPath DeviceObject::SavePlaylist(const QString &id, const QString &revision,
                                           const QString &name, const QStringList &entries) {
    m_callbacks.activity();
    const QJsonObject document{{u"id"_s, id}, {u"revision"_s, revision}, {u"name"_s, name}};
    return job(Operation::SavePlaylist, entries,
               QString::fromUtf8(QJsonDocument(document).toJson(QJsonDocument::Compact)));
}

QDBusObjectPath DeviceObject::SaveToLibrary(const QStringList &ids, const QString &folder) {
    m_callbacks.activity();
    if (!absolutePath(folder)) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute library folder path"_s});
        return noObject();
    }
    return job(Operation::Save, ids, QDir::cleanPath(folder));
}

QDBusObjectPath DeviceObject::RenameIpod(const QString &name) {
    m_callbacks.activity();
    const auto trimmed = name.trimmed();
    if (trimmed.isEmpty() || name.contains(u'\0') || !name.isValidUtf16()) {
        sendError({u"DeviceInvalidRequest"_s, u"Enter a name for the iPod."_s});
        return noObject();
    }
    return job(Operation::RenameIpod, {}, trimmed);
}

QDBusObjectPath DeviceObject::SetClock() {
    return job(Operation::SetClock);
}

QDBusObjectPath DeviceObject::Sync() {
    m_callbacks.activity();
    return requestSync(false);
}

QDBusObjectPath DeviceObject::SyncAndEject() {
    m_callbacks.activity();
    return requestSync(true);
}

void DeviceObject::StopSync() {
    m_callbacks.activity();
    if (!actions().canStopSync || !m_job->requestCancel())
        sendError({u"Busy"_s, u"No sync can be stopped now"_s});
}

QDBusObjectPath DeviceObject::Eject() {
    m_callbacks.activity();
    return job(Operation::Eject);
}

QDBusObjectPath DeviceObject::Backup() {
    m_callbacks.activity();
    return job(Operation::Backup);
}

QDBusObjectPath DeviceObject::Prepare() {
    m_callbacks.activity();
    if (!property("FirstImportChoice").toMap().isEmpty())
        return StartFirstImport();
    if (const auto result = available(Operation::Prepare); !result.ok()) {
        sendError(result);
        return noObject();
    }
    const auto mode = prepareMode(m_state, m_live && m_live->load() && !m_ejected,
                                  m_readiness.mountedIdentity, m_busy);
    if (mode == PrepareMode::Unavailable ||
        (mode == PrepareMode::Resume && m_disk.mounts.value(m_disk.filesystem).isEmpty())) {
        sendError(
            {u"NotConnected"_s,
             u"Prepare requires a mounted, identity-verified iPod or an attached iPod that needs recovery"_s});
        return noObject();
    }
    return job(Operation::Prepare, {},
               mode == PrepareMode::Resume ? explicitPrepareArgument : fullPrepareArgument);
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
    if (const auto loaded = m_settings.load(); !loaded.ok()) {
        sendError(loaded);
        return {};
    }
    const auto next = patchedSettings(m_settings.value, patch);
    const bool finishing =
        QJsonDocument::fromJson(patch.toUtf8()).object().value(u"setupCompleted"_s).toBool();
    const bool wasCompleted = m_settings.value.value(u"setupCompleted"_s).toBool();
    if (finishing) {
        if (const auto reason = setupBlockedReason(); !reason.isEmpty()) {
            sendError({u"Busy"_s, reason});
            return {};
        }
    }
    if (next &&
        QJsonDocument::fromJson(patch.toUtf8()).object().value(u"setupCompleted"_s).toBool() &&
        m_databaseState && *m_databaseState != core::DeviceDatabaseState::Ok) {
        if (!revisionMatches(expected, m_settings.revision) || !validDeviceSettings(*next)) {
            sendError(
                {u"Conflict"_s, u"Settings changed or setup values are invalid. Try again."_s});
            return {};
        }
        if (const auto admitted = available(Operation::FinishSetup); !admitted.ok()) {
            sendError(admitted);
            return {};
        }
        auto req = request(Operation::FinishSetup, {}, expected);
        req.settings = normalizedDeviceSetup(*next);
        const auto live = m_live;
        auto *object = m_callbacks.addJob(u"setup"_s, path());
        if (!object) {
            sendError({u"Failed"_s, u"Cannot export setup job"_s});
            return {};
        }
        m_job = object;
        m_jobAttachment = live;
        publish({{u"ActiveJob"_s, QVariant::fromValue(object->path())}});
        object->start();
        setBusy(true);
        const auto call = deferReply();
        m_callbacks.pendingCalls(1);
        submit(req, object, [this, call, live, object](WorkResult out) {
            if (live == m_live) {
                if (out.result.ok()) {
                    m_readiness.waitingForSetup = false;
                    m_readiness.waitingForFirstImport = false;
                    m_firstImportEstimate.reset();
                }
                if (out.databaseReadable)
                    m_readiness.databaseReadable = *out.databaseReadable;
                m_readiness.importComplete = out.importComplete;
                m_settings.load();
                apply(out);
            }
            m_job = nullptr;
            m_jobAttachment.reset();
            updateProgress({});
            publish({{u"ActiveJob"_s, QVariant::fromValue(noObject())}});
            setBusy(false);
            m_callbacks.finishJob(object, out.result);
            sendReply(call, out.result, {out.result.ok() ? m_settings.revision : QString()});
            m_callbacks.pendingCalls(-1);
            if (!startPendingEject())
                startQueuedJob();
        });
        return {};
    }
    const auto result =
        m_settings.update(expected, patch, validDeviceSettings, normalizedDeviceSetup);
    sendError(result);
    const auto previous = property("Name");
    applySettings();
    if (result.ok() && finishing && !wasCompleted)
        setupFinished();
    if (previous != property("Name"))
        emit LibraryTargetChanged();
    return result.ok() ? m_settings.revision : QString();
}

void DeviceObject::Forget() {
    m_callbacks.activity();
    if (m_busy || ejectInProgress() || m_checkingStaging) {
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
