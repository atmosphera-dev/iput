// SPDX-License-Identifier: GPL-3.0-or-later
#include "service.h"
#include "media-work-gate.h"
#include "memory-report.h"
#include "root_adaptor.h"
#include "presentation.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDBusConnectionInterface>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTemporaryFile>
#include <QtAlgorithms>
#include <algorithm>
#include <filesystem>
#include <utility>

namespace iput::daemon {
using namespace Qt::StringLiterals;
namespace {
constexpr int idleGraceMs = 5000;
using ObjectPaths = QList<QDBusObjectPath>;

QJsonArray withoutFolder(const QJsonArray &folders, const QString &path) {
    QJsonArray result;
    for (const auto &value : folders) {
        if (value.toObject().value(u"path"_s).toString() != path)
            result.append(value);
    }
    return result;
}

QString dataDirectoryError(const QString &path) {
    if (!QDir().mkpath(path))
        return u"Cannot create data directory %1"_s.arg(path);
    QTemporaryFile probe(QDir(path).filePath(u".iput-write-check-XXXXXX"_s));
    return probe.open() ? QString{}
                        : u"Cannot write data directory %1: %2"_s.arg(path, probe.errorString());
}

QString canonicalLibraryLocation(const QString &path) {
    std::error_code error;
    const auto canonical =
        std::filesystem::weakly_canonical(QFile::encodeName(path).constData(), error);
    return error ? QDir::cleanPath(path) : QFile::decodeName(canonical.c_str());
}

Result allowLibraryFolder(const QString &path, const QMap<QString, QString> &staging) {
    const auto canonical = canonicalLibraryLocation(path);
    for (auto entry = staging.cbegin(); entry != staging.cend(); ++entry) {
        const auto forbidden = canonicalLibraryLocation(entry.key());
        if (canonical == forbidden || canonical.startsWith(forbidden + u'/'))
            return {u"InvalidArgument"_s,
                    u"That folder is iPut's iPod folder for %1; choose another folder."_s.arg(
                        entry.value())};
    }
    return {};
}
} // namespace

Result removeLibraryFolderSetting(Settings &settings, const QString &folder) {
    auto next = settings.value;
    const auto previous = next.value(u"libraryFolders"_s).toArray();
    const auto folders = withoutFolder(previous, folder);
    if (previous == folders)
        return {};
    next.insert(u"libraryFolders"_s, folders);
    return settings.save(next);
}

Service::Service(Paths paths, const QDBusConnection &bus, core::LibraryReaders readers)
    : ManagedRoot(bus), m_paths(std::move(paths)), m_libraryReaders(std::move(readers)),
      m_settings(m_paths.config + u"/settings.json"_s, SettingsFile::AppSettings),
      m_mediaGate(std::make_shared<MediaWorkGate>(QThread::idealThreadCount())),
      m_library(std::make_unique<Worker>(
          m_mediaGate, [this](bool pending, bool changed) { artworkReady(pending, changed); })),
      m_playsWorker(std::make_unique<Worker>()) {
    m_exitDaemon = &QCoreApplication::quit;
    connect(&m_libraryPathWatcher, &QFileSystemWatcher::directoryChanged, this,
            &Service::libraryPathChanged);
    connect(&m_libraryPathWatcher, &QFileSystemWatcher::fileChanged, this,
            &Service::libraryPathChanged);
    m_exitFence = [this](auto done) { awaitIdleFence(std::move(done)); };
    qDBusRegisterMetaType<Rows>();
    qDBusRegisterMetaType<ObjectPaths>();
    new RootAdaptor(this);
    m_idle.setInterval(idleGraceMs);
    m_idle.setSingleShot(true);
    connect(&m_idle, &QTimer::timeout, this, &Service::idleTimeout);
    m_sessionPoll.setInterval(5000);
    connect(&m_sessionPoll, &QTimer::timeout, this, &Service::reconsiderDevices);
    connect(&m_watcher, &UdisksWatcher::inventory, this, &Service::updateInventory);
    connect(&m_watcher, &UdisksWatcher::availability, this, &Service::updateDiscovery);
    connect(&m_watcher, &UdisksWatcher::invalidated, this, &Service::invalidate);
    connect(&m_watcher, &UdisksWatcher::settled, this, &Service::inventorySettled);
    connect(&m_watcher, &UdisksWatcher::sessionChanged, this, &Service::reconsiderDevices);
    m_appWatcher.setConnection(bus);
    m_appWatcher.setWatchMode(QDBusServiceWatcher::WatchForOwnerChange);
    m_appWatcher.setWatchedServices({QString::fromLatin1(dbus::App)});
    connect(&m_appWatcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &, const QString &, const QString &owner) {
                m_appOpen = !owner.isEmpty();
                activity();
            });
}

Service::~Service() {
    for (auto *job : std::as_const(m_jobs))
        job->cancel->store(true);
    qDeleteAll(m_devices);
    m_libraryScanner.reset();
    m_playsWorker.reset();
    m_library.reset();
}

bool Service::start() {
    if (!m_bus.isConnected()) {
        qWarning().noquote() << u"Cannot connect to the session bus: %1"_s.arg(
            m_bus.lastError().message());
        return false;
    }
    if (const auto error = dataDirectoryError(m_paths.data); !error.isEmpty()) {
        qWarning().noquote() << error;
        return false;
    }
    m_settings.load();
    m_appOpen = m_bus.interface()->isServiceRegistered(dbus::App).value();
    publish({{u"ApiVersion"_s, 1u},
             {u"LibraryProblems"_s, QVariant::fromValue(Rows{})},
             {u"SortOrders"_s, sortOrders()}});
    updateDiscovery(false);
    const QDir dir(m_paths.config + u"/devices"_s);
    for (const auto &file : dir.entryInfoList({u"*.json"_s}, QDir::Files | QDir::NoSymLinks)) {
        if (validGuid(file.completeBaseName()))
            addDevice(file.completeBaseName());
    }
    publishSummary();
    if (!exportObject()) {
        qWarning().noquote() << u"Cannot export the root object: %1"_s.arg(
            m_bus.lastError().message());
        return false;
    }
    m_watcher.start();
    const auto registered = m_bus.interface()->registerService(
        QString::fromLatin1(dbus::Service), QDBusConnectionInterface::DontQueueService,
        QDBusConnectionInterface::DontAllowReplacement);
    if (!registered.isValid() ||
        registered.value() != QDBusConnectionInterface::ServiceRegistered) {
        qWarning().noquote() << u"Cannot acquire %1: %2"_s.arg(
            QString::fromLatin1(dbus::Service),
            registered.isValid() ? u"name already owned"_s : registered.error().message());
        return false;
    }
    QTimer::singleShot(0, this, [this] {
        reloadPlays();
        refreshLibraryViews();
        decideIdle();
    });
    return true;
}

DeviceObject *Service::addDevice(const QString &guid) {
    DeviceCallbacks callbacks;
    callbacks.activity = [this] { activity(); };
    callbacks.libraryChanged = [this] { refreshLibraryViews(); };
    callbacks.playsChanged = [this, guid] { reloadPlays(guid); };
    callbacks.playSnapshot = [this] { return m_playSnapshot; };
    callbacks.pendingCalls = [this](int delta) { pendingCalls(delta); };
    callbacks.beginSessionProbe = [this](auto *device) { beginSessionProbe(device); };
    callbacks.releaseSessionProbe = [this](auto *device) { return releaseSessionProbe(device); };
    callbacks.appSettings = [this] { return m_settings.value; };
    callbacks.rememberAlias = [this](const QString &oldArtist, const QString &artist) {
        const auto revision = m_settings.revision;
        const auto result = rememberArtistAlias(m_settings, oldArtist, artist);
        if (result.ok() && revision != m_settings.revision) {
            publishSummary();
            emit SettingsChanged(m_settings.revision);
        }
        return result;
    };
    callbacks.addJob = [this](const auto &kind, const auto &path) { return addJob(kind, path); };
    callbacks.finishJob = [this](auto *job, const auto &result) { finishJob(job, result); };
    callbacks.forgotten = [this](const auto &id, auto sequence) { removeDevice(id, sequence); };
    callbacks.libraryStagingRoots = [this] { return stagingLocations().keys(); };
    callbacks.stagingLibraryJob = [this] { return m_stagingLibraryJob; };
    callbacks.prepareLibrarySelection = [this](const DeviceRequest &request,
                                               std::function<void(Result)> done) {
        prepareLibrarySelection(request, std::move(done));
    };
    callbacks.indexSavedFile = [writer = m_library.get(), db = m_paths.library(),
                                readers = m_libraryReaders](
                                   const QString &folder, const QString &path,
                                   const DeviceRequest &request, QString *error) {
        std::optional<core::LibraryItem> item;
        writer->invoke([&] {
            item = core::LibraryIndex(db, readers, {.report = mediaDiagnostics(u"Save index"_s)},
                                      false, request.libraryStagingRoots.value_or(QStringList{}),
                                      configuredLibraryFolders(request.appSettings))
                       .indexFile(folder, path, error);
            return item.has_value();
        });
        return item;
    };
    auto *device = new DeviceObject(m_bus, m_paths, guid, std::move(callbacks), this,
                                    m_libraryReaders, m_mediaGate);
    device->setDiscoveryAvailable(m_watcher.available());
    if (!device->exportObject()) {
        delete device;
        return nullptr;
    }
    m_devices.insert(guid, device);
    connect(device, &DeviceObject::LibraryTargetChanged, this, &Service::LibraryChanged);
    addManaged(device);
    publishSummary();
    emit DeviceAdded(device->path());
    return device;
}

void Service::removeDevice(const QString &guid, quint64 sequence) {
    auto *device = m_devices.take(guid);
    if (!device)
        return;
    if (sequence != 0)
        m_forgotten.insert(guid, sequence);
    device->unexportObject();
    removeManaged(device);
    emit DeviceRemoved(device->path());
    releaseSessionProbe(device);
    device->retire();
    publishSummary();
}

void Service::beginSessionProbe(DeviceObject *device) {
    Q_ASSERT(!m_sessionProbes.contains(device));
    m_sessionProbes.insert(device);
    pendingCalls(1);
}

bool Service::releaseSessionProbe(DeviceObject *device) {
    if (!m_sessionProbes.remove(device))
        return false;
    pendingCalls(-1);
    return true;
}

void Service::updateInventory(const QList<Disk> &disks) {
    m_attached = disks.size();
    QMap<QString, int> counts;
    for (const auto &disk : disks)
        ++counts[disk.guid];
    for (auto it = m_devices.cbegin(); it != m_devices.cend(); ++it) {
        if (counts.value(it.key()) != 1)
            it.value()->detach();
    }
    for (const auto &disk : disks) {
        if (counts.value(disk.guid) != 1 ||
            (m_forgotten.contains(disk.guid) && m_forgotten.value(disk.guid) == disk.sequence))
            continue;
        m_forgotten.remove(disk.guid);
        auto *device = m_devices.value(disk.guid);
        const bool added = !device;
        if (!device) {
            Settings settings(m_paths.deviceSettings(disk.guid));
            const auto loaded = settings.load();
            if (!loaded.ok()) {
                qWarning().noquote() << loaded.message;
                continue;
            }
            if (!QFileInfo::exists(m_paths.deviceSettings(disk.guid))) {
                const auto result = settings.save(normalizedDeviceSetup({}));
                if (!result.ok()) {
                    qWarning().noquote() << result.message;
                    continue;
                }
            }
            device = addDevice(disk.guid);
        }
        if (device) {
            device->updateDisk(disk);
            if (m_loadedStaging && added)
                device->loadStaging();
        }
    }
    if (m_attached != 0) {
        if (!m_sessionPoll.isActive())
            m_sessionPoll.start();
        activity();
    } else {
        m_sessionPoll.stop();
    }
}

void Service::updateDiscovery(bool available) {
    publish({{u"DiscoveryState"_s, discoveryState(available)},
             {u"DiscoveryText"_s, discoveryText(available)}});
    for (auto *device : std::as_const(m_devices))
        device->setDiscoveryAvailable(available);
    if (!available)
        updateInventory({});
}

void Service::invalidate(const QString &objectPath) {
    if (objectPath.isEmpty())
        return;
    for (auto *device : std::as_const(m_devices))
        device->detach(objectPath);
}

void Service::reconsiderDevices() {
    for (auto *device : std::as_const(m_devices))
        device->reconsider();
}

JobObject *Service::addJob(const QString &kind, const QDBusObjectPath &device) {
    auto *job = new JobObject(m_bus, ++m_jobId, kind, device, [this] { activity(); }, this);
    if (!job->exportObject()) {
        delete job;
        return nullptr;
    }
    m_jobs.insert(job->path().path(), job);
    const auto retain = [this, job] {
        retireManaged(job, m_jobRetentionMs, [this, job] { m_jobs.remove(job->path().path()); });
    };
    connect(job, &JobObject::Finished, this, retain);
    connect(job, &JobObject::resultAcknowledged, this, retain);
    addManaged(job);
    publishSummary();
    activity();
    emit JobAdded(job->path());
    return job;
}

void Service::finishJob(JobObject *job, const Result &result) {
    if (!result.ok() && result.code != u"Cancelled"_s)
        qWarning().noquote() << job->path().path() << result.code << result.message;
    job->finish(result);
    publishSummary();
    decideIdle();
}

ObjectPaths Service::activeJobPaths() const {
    ObjectPaths jobs;
    for (auto *job : std::as_const(m_jobs)) {
        if (job->running())
            jobs.append(job->path());
    }
    return jobs;
}

void Service::publishSummary() {
    ObjectPaths devices;
    for (auto *device : std::as_const(m_devices))
        devices.append(device->path());
    const auto jobs = activeJobPaths();
    publish({{u"State"_s, jobs.isEmpty() ? u"idle"_s : u"busy"_s},
             {u"LibrarySummary"_s,
              librarySummary(m_settings.value.value(u"libraryFolders"_s).toArray().size())},
             {u"SettingsProblem"_s, m_settings.problem()},
             {u"SettingsRevision"_s, m_settings.revision},
             {u"AppIconStyle"_s, appIconStyle(m_settings.value)},
             {u"Devices"_s, QVariant::fromValue(devices)},
             {u"Jobs"_s, QVariant::fromValue(jobs)}});
}

void Service::activity() {
    ++m_activityEpoch;
    m_idle.stop();
    m_graceElapsed = false;
    m_confirmed = false;
    decideIdle();
}

void Service::pendingCalls(int delta) {
    m_pendingCalls += delta;
    activity();
}

void Service::idleTimeout() {
    m_graceElapsed = true;
    decideIdle();
}

IdleDecision Service::currentIdleDecision() const {
    // Finished jobs remain queryable only while the daemon is alive.
    return idleDecision(m_attached != 0 || m_appOpen || m_watcher.hasUnidentifiedDisks(),
                        !activeJobPaths().isEmpty(), m_pendingCalls > 0, m_watcher.discovering(),
                        m_graceElapsed, m_confirmed);
}

void Service::decideIdle() {
    switch (currentIdleDecision()) {
    case IdleDecision::Wait:
        m_idle.stop();
        break;
    case IdleDecision::Grace:
        if (!m_idle.isActive())
            m_idle.start();
        break;
    case IdleDecision::Confirm:
        if (!m_confirming) {
            m_confirming = true;
            m_confirmEpoch = m_activityEpoch;
            m_watcher.refresh();
        }
        break;
    case IdleDecision::Exit:
        beginIdleExit();
        break;
    }
}

void Service::beginIdleExit() {
    if (std::exchange(m_exitPending, true))
        return;
    const auto epoch = m_activityEpoch;
    m_exitFence([this, epoch] { finishIdleExit(epoch); });
}

void Service::awaitIdleFence(std::function<void()> done) {
    const auto fence =
        QDBusMessage::createMethodCall(u"org.freedesktop.DBus"_s, u"/org/freedesktop/DBus"_s,
                                       u"org.freedesktop.DBus"_s, u"GetId"_s);
    auto *pending = new QDBusPendingCallWatcher(m_bus.asyncCall(fence), this);
    const auto settled = [this, pending, done] {
        pending->deleteLater();
        // Dispatch requests already queued by the bus reader before the fence reply.
        QTimer::singleShot(0, this, done);
    };
    if (pending->isFinished())
        settled();
    else
        connect(pending, &QDBusPendingCallWatcher::finished, this, settled);
}

void Service::finishIdleExit(quint64 epoch) {
    m_exitPending = false;
    if (epoch != m_activityEpoch || currentIdleDecision() != IdleDecision::Exit) {
        decideIdle();
        return;
    }
    // Keep the well-known name through the final checks and release it with
    // the process, so a new owner cannot start while this one is still working.
    m_exitDaemon();
}

void Service::inventorySettled() {
    if (!std::exchange(m_loadedStaging, true)) {
        // Give disks present at startup the first chance to Prepare; it scans staging itself.
        for (auto *device : std::as_const(m_devices))
            device->loadStaging();
    }
    if (std::exchange(m_confirming, false)) {
        const auto epoch = m_confirmEpoch;
        QTimer::singleShot(0, this, [this, epoch] {
            m_confirmed = epoch == m_activityEpoch && !m_watcher.discovering();
            decideIdle();
        });
        return;
    }
    decideIdle();
}

QVariantMap Service::GetMemoryReport() {
    activity();
    return readMemoryReport();
}

QString Service::GetSettings(QString &revision) {
    activity();
    sendError(m_settings.load());
    revision = m_settings.revision;
    publishSummary();
    return QString::fromUtf8(
        QJsonDocument(effectiveAppSettings(m_settings.value)).toJson(QJsonDocument::Compact));
}

QString Service::UpdateSettings(const QString &expected, const QString &patch) {
    activity();
    if (const auto loaded = m_settings.load();
        loaded.ok() && patchChangesLibraryFolders(m_settings.value, patch)) {
        // Folder changes wait for earlier Library work; other settings apply at once.
        if (!revisionMatches(expected, m_settings.revision)) {
            sendError(
                {u"Conflict"_s, u"Settings changed; read the current revision before editing"_s});
            return {};
        }
        if (const auto next = patchedSettings(m_settings.value, patch);
            !next || !validAppSettings(*next)) {
            sendError({u"InvalidArgument"_s, u"Invalid settings values"_s});
            return {};
        }
        const auto before = m_settings.revision;
        const auto call = deferReply();
        pendingCalls(1);
        queueLibraryTask(
            {.key = {LibraryTaskKind::FolderSettings, {}}, .call = call, .patch = patch}, {});
        return m_settings.revision == before ? QString() : m_settings.revision;
    }
    const auto revision = m_settings.revision;
    const auto result = m_settings.update(expected, patch, validAppSettings);
    sendError(result);
    publishSummary();
    if (!result.ok())
        return {};
    if (revision != m_settings.revision)
        emit SettingsChanged(m_settings.revision);
    return m_settings.revision;
}

void Service::reloadPlays(const QString &guid) {
    if (!guid.isEmpty())
        m_pendingPlayDevices.insert(guid);
    else
        m_allPlayDevicesPending = true;
    const auto version = ++m_playReloadVersion;
    pendingCalls(1);
    m_playsWorker->submit(
        this,
        [path = m_paths.data + u"/plays.db"_s](const auto &, const auto &) {
            WorkResult out;
            out.playSnapshot = core::PlayHistory(path).snapshot(&out.result.message);
            return out;
        },
        [this, version](WorkResult out) {
            applyPlaySnapshot(version, out.playSnapshot, out.result.message);
            pendingCalls(-1);
        },
        std::make_shared<std::atomic_bool>(false));
}

void Service::applyPlaySnapshot(quint64 version, const std::optional<core::PlaySnapshot> &snapshot,
                                const QString &error) {
    if (version != m_playReloadVersion)
        return;
    if (!snapshot) {
        qWarning().noquote() << "Play history:" << error;
        return;
    }
    m_playSnapshot = *snapshot;
    auto devices = std::exchange(m_pendingPlayDevices, {});
    if (std::exchange(m_allPlayDevicesPending, false))
        for (auto it = m_devices.cbegin(); it != m_devices.cend(); ++it)
            devices.insert(it.key());
    emit LibraryChanged();
    for (const auto &guid : devices)
        if (auto *device = m_devices.value(guid))
            device->notifyPlaysChanged();
}

void Service::applyLibrary(WorkResult &out) {
    if (out.playsChanged)
        reloadPlays();
    if (const auto problems = out.properties.find(u"LibraryProblems"_s);
        problems != out.properties.end())
        *problems = QVariant::fromValue(withProblemJobs(problems->value<Rows>(), m_problemJobs));
    publish(out.properties);
    if (out.libraryChanged) {
        ++m_libraryVersion;
        // Every folder state passes here, so a returning folder is seen whatever noticed it.
        // A folder that stays available is not queued again, even if its scan failed.
        const auto returned = returnedFolders(out.convertibleFolders, m_folders, out.folders);
        m_startupScans.append(returned);
        m_startupScans.removeDuplicates();
        for (auto &folder : out.folders)
            if (returned.contains(folder.value(u"id"_s).toString()))
                folder.insert(u"covered"_s, false);
        m_tracks = std::move(out.tracks);
        m_playlists = std::move(out.playlists);
        for (const auto &folder : out.folders)
            if (!folder.value(u"available"_s).toBool())
                m_verifiedDirectoryRoots.remove(folder.value(u"id"_s).toString());
        m_folders = std::move(out.folders);
    }
    const bool reconciled = reconcileConfiguredFolders();
    if (out.libraryChanged || reconciled)
        emit LibraryChanged();
}

bool Service::reconcileConfiguredFolders() {
    QSet<QString> configured;
    for (const auto &value : m_settings.value.value(u"libraryFolders"_s).toArray())
        configured.insert(value.toObject().value(u"path"_s).toString());
    bool removedWatches = false;
    for (auto it = m_observedLibraryPaths.begin(); it != m_observedLibraryPaths.end();) {
        if (!configured.contains(it.key())) {
            m_verifiedDirectoryRoots.remove(it.key());
            m_pendingDirectoryChecks.remove(it.key());
            it = m_observedLibraryPaths.erase(it);
            removedWatches = true;
        } else
            ++it;
    }
    if (removedWatches)
        observeLibraryPaths({});
    const auto unconfigured = [&](const auto &row) {
        return !configured.contains(row.value(u"folder"_s).toString());
    };
    bool changed = m_tracks.removeIf(unconfigured) != 0;
    changed |= m_playlists.removeIf(unconfigured) != 0;
    changed |= m_folders.removeIf([&](const auto &row) {
        return !configured.contains(row.value(u"id"_s).toString());
    }) != 0;
    for (const auto &value : m_settings.value.value(u"libraryFolders"_s).toArray()) {
        const auto config = value.toObject();
        const auto path = config.value(u"path"_s).toString();
        const auto kind = configuredFolderKind(config);
        if (path.isEmpty() || !kind)
            continue;
        auto row = std::find_if(m_folders.begin(), m_folders.end(), [&](const auto &candidate) {
            return candidate.value(u"id"_s) == path;
        });
        if (row == m_folders.end() || row->value(u"reason"_s) == u"Scanning..."_s) {
            auto unindexed = libraryFolderRow({path, *kind, false});
            unindexed.insert(u"reason"_s, u"Not yet indexed"_s);
            unindexed.insert(u"unindexed"_s, true);
            if (row == m_folders.end())
                m_folders.append(unindexed);
            else
                *row = unindexed;
            changed = true;
        }
    }
    return changed;
}

QMap<QString, QString> Service::stagingLocations() const {
    QMap<QString, QString> staging;
    for (auto *device : m_devices) {
        const auto path = device->property("StagingPath").toString();
        if (!path.isEmpty())
            staging.insert(path, device->property("Name").toString());
    }
    if (!m_paths.staging.isEmpty() && !staging.contains(m_paths.staging))
        staging.insert(m_paths.staging, u"this iPod"_s);
    return staging;
}

void Service::refreshLibraryViews() {
    if (m_libraryBusy) {
        m_libraryDirty = true;
        return;
    }
    if (!m_library)
        m_library = std::make_unique<Worker>(
            m_mediaGate, [this](bool pending, bool changed) { artworkReady(pending, changed); });
    m_libraryBusy = true;
    pendingCalls(1);
    m_library->submit(
        this,
        [paths = m_paths, readers = m_libraryReaders, settings = m_settings.value,
         staging = stagingLocations().keys(),
         startup = m_libraryVersion == 0](const auto &cancel, const auto &report) {
            return refreshLibrary(paths, settings, false, cancel, report, {}, readers, staging, {},
                                  startup);
        },
        [this](WorkResult out) {
            m_libraryBusy = false;
            m_startupScans.append(out.pendingLibraryScans);
            applyLibrary(out);
            if (!out.result.ok())
                qWarning().noquote() << out.result.message;
            pendingCalls(-1);
            finishLibraryRefresh();
        },
        std::make_shared<std::atomic_bool>(false));
}

void Service::artworkReady(bool pending, bool changed) {
    if (changed)
        refreshLibraryViews();
    pendingCalls(pending ? 1 : -1);
}

void Service::checkLibraryAvailability(const QStringList &roots) {
    for (const auto &root : roots)
        m_pendingDirectoryChecks.insert(root);
    if (m_libraryBusy || m_checkingLibraryAvailability)
        return;
    if (!m_libraryVersion) {
        refreshLibraryViews();
        return;
    }
    auto indexedRows = m_folders;
    indexedRows.removeIf([](const auto &row) { return row.value(u"unindexed"_s).toBool(); });
    m_checkingLibraryAvailability = true;
    const auto checking = std::exchange(m_pendingDirectoryChecks, {}).values();
    pendingCalls(1);
    m_library->submit(
        this,
        [paths = m_paths, readers = m_libraryReaders, settings = m_settings.value,
         staging = stagingLocations().keys(), checking,
         cached = LibraryBrowseCache{std::move(indexedRows), m_tracks, m_playlists}](
            const auto &cancel, const auto &report) {
            return refreshLibrary(paths, settings, false, cancel, report, {}, readers, staging, {},
                                  false, &cached, checking);
        },
        [this, version = m_libraryVersion, checking](WorkResult out) {
            m_checkingLibraryAvailability = false;
            bool verified = false;
            if (out.result.ok() && !m_libraryBusy && m_libraryVersion == version) {
                const auto addedWatches = observeLibraryPaths(out.libraryObservedPaths);
                for (const auto &root : checking)
                    if (directoryObservationCurrent(out.libraryObservedPaths.contains(root),
                                                    addedWatches.contains(root),
                                                    m_pendingDirectoryChecks.contains(root),
                                                    out.pendingLibraryScans.contains(root)) &&
                        !m_verifiedDirectoryRoots.contains(root)) {
                        m_verifiedDirectoryRoots.insert(root);
                        verified = true;
                    }
                m_pendingDirectoryChecks.unite(addedWatches);
            } else if (out.result.ok())
                for (const auto &root : checking)
                    m_pendingDirectoryChecks.insert(root);
            if (!m_libraryBusy && m_libraryVersion == version && out.libraryChanged) {
                m_startupScans.append(out.pendingLibraryScans);
                applyLibrary(out);
                finishLibraryRefresh();
            }
            if (verified && !out.libraryChanged)
                emit LibraryChanged();
            pendingCalls(-1);
            finishLibraryRefresh();
        },
        std::make_shared<std::atomic_bool>(false));
}

void Service::finishLibraryRefresh() {
    queueStartupScans();
    advanceLibraryQueue();
    if (!m_libraryBusy && std::exchange(m_libraryDirty, false))
        refreshLibraryViews();
    if (!m_libraryBusy && !m_checkingLibraryAvailability && !m_pendingDirectoryChecks.isEmpty())
        checkLibraryAvailability();
}

QStringList Service::directoryRoots(const QString &path) const {
    QStringList roots;
    for (const auto &folder : m_folders)
        roots.append(folder.value(u"id"_s).toString());
    if (path.isEmpty())
        return roots;
    const auto selected = core::libraryDirectorySelection(roots, path).first;
    return selected.isEmpty() ? QStringList{} : QStringList{selected};
}

QSet<QString> Service::observeLibraryPaths(const QMap<QString, QStringList> &paths) {
    const auto before = m_libraryPathWatcher.files() + m_libraryPathWatcher.directories();
    for (auto it = paths.cbegin(); it != paths.cend(); ++it)
        m_observedLibraryPaths.insert(it.key(), it.value());
    QSet<QString> wanted;
    for (auto it = m_observedLibraryPaths.cbegin(); it != m_observedLibraryPaths.cend(); ++it)
        for (const auto &path : it.value())
            wanted.insert(path);
    QStringList removed, added;
    for (const auto &path : before)
        if (!wanted.remove(path))
            removed.append(path);
    added = wanted.values();
    if (!removed.isEmpty())
        m_libraryPathWatcher.removePaths(removed);
    if (!added.isEmpty()) {
        const auto failed = m_libraryPathWatcher.addPaths(added);
        if (!failed.isEmpty())
            qInfo() << "Library paths not watchable:" << failed.size();
    }
    const auto after = m_libraryPathWatcher.files() + m_libraryPathWatcher.directories();
    const QSet<QString> previous(before.begin(), before.end());
    const QSet<QString> current(after.begin(), after.end());
    QSet<QString> changed;
    for (auto it = paths.cbegin(); it != paths.cend(); ++it)
        for (const auto &path : it.value())
            if (!previous.contains(path) && current.contains(path)) {
                changed.insert(it.key());
                break;
            }
    return changed;
}

void Service::libraryPathChanged(const QString &path) {
    QStringList roots;
    for (auto it = m_observedLibraryPaths.cbegin(); it != m_observedLibraryPaths.cend(); ++it)
        if (it.value().contains(path)) {
            m_verifiedDirectoryRoots.remove(it.key());
            roots.append(it.key());
        }
    checkLibraryAvailability(roots);
}

void Service::queueStartupScans() {
    for (const auto &folder : std::exchange(m_startupScans, {}))
        queueLibraryTask({.key = {LibraryTaskKind::Scan, folder}}, u"scan"_s);
}

JobObject *Service::queueLibraryTask(LibraryTask task, const QString &jobKind) {
    QList<LibraryTaskKey> queued;
    for (const auto &entry : std::as_const(m_libraryQueue))
        queued.append(entry.key);
    const auto decision = libraryQueueDecision(queued, m_runningLibraryTask, task.key);
    if (decision.cancelRunning && m_runningLibraryCancel)
        m_runningLibraryCancel->store(true);
    if (decision.join) {
        auto &joined = m_libraryQueue[*decision.join];
        if (task.key.kind == LibraryTaskKind::SetFolder)
            joined.folderKind = task.folderKind;
        return joined.job;
    }
    if (!jobKind.isEmpty()) {
        task.job = addJob(jobKind, noObject());
        if (!task.job)
            return nullptr;
    }
    auto *job = task.job;
    m_libraryQueue.append(std::move(task));
    advanceLibraryQueue();
    return job;
}

void Service::advanceLibraryQueue() {
    while (!m_libraryBusy && !m_libraryQueue.isEmpty()) {
        auto next = m_libraryQueue.takeFirst();
        if (next.job && next.job->cancel->load()) {
            finishJob(next.job, cancelled());
            continue;
        }
        runLibraryTask(std::move(next));
    }
}

void Service::libraryTaskDone() {
    m_libraryBusy = false;
    m_runningLibraryTask.reset();
    m_runningLibraryCancel.reset();
}

void Service::runLibraryTask(LibraryTask task) {
    switch (task.key.kind) {
    case LibraryTaskKind::Scan:
        startScan(task.key.folder, task.job);
        return;
    case LibraryTaskKind::SetFolder:
        setLibraryFolder(task.key.folder, task.folderKind, task.job);
        return;
    case LibraryTaskKind::RemoveFolder:
        removeLibraryFolder(task.key.folder, task.call);
        return;
    case LibraryTaskKind::FolderSettings:
        applyFolderSettings(task.patch, task.call);
        return;
    case LibraryTaskKind::Job:
        break;
    }
    auto *job = task.job;
    m_libraryBusy = true;
    m_runningLibraryTask = task.key;
    m_runningLibraryCancel = job->cancel;
    // Edits can change Library IDs referenced by staging, even when staging itself is excluded
    // from Library folders and scans. Eject waits for a running one.
    if (task.changesStagingLinks)
        m_stagingLibraryJob = job;
    job->start();
    m_library->submit(
        this, task.work(),
        [this, job](WorkResult out) {
            libraryTaskDone();
            applyLibrary(out);
            if (out.libraryLinksChanged) {
                for (auto *device : std::as_const(m_devices))
                    device->scheduleStagingRefresh();
            }
            if (!out.undo.isEmpty())
                job->setUndoToken(out.undo);
            if (m_stagingLibraryJob == job)
                m_stagingLibraryJob = nullptr;
            finishJob(job, out.result);
            finishLibraryRefresh();
        },
        job->cancel, [job](const Progress &progress) { job->update(progress); });
}

void Service::prepareLibrarySelection(const DeviceRequest &request,
                                      std::function<void(Result)> done) {
    QSet<QString> explicitIds;
    for (const auto &row : m_tracks + m_playlists)
        explicitIds.insert(row.value(u"id"_s).toString());
    if (request.operation == Operation::Stage) {
        QStringList configured, roots;
        for (const auto &value : request.appSettings.value(u"libraryFolders"_s).toArray())
            configured.append(value.toObject().value(u"path"_s).toString());
        for (const auto &id : request.ids) {
            if (!QDir::isAbsolutePath(id) || explicitIds.contains(id))
                continue;
            const auto root = core::libraryDirectorySelection(configured, id).first;
            if (!root.isEmpty())
                roots.append(root);
        }
        roots.removeDuplicates();
        scanSelectionRoots(std::move(roots), std::move(done));
        return;
    }
    if (request.operation == Operation::StagePaths) {
        QSet<QString> known;
        for (const auto &row : m_tracks + m_playlists)
            known.insert(row.value(u"path"_s).toString());
        bool current = true;
        QMap<QString, QString> aliases;
        for (const auto &value : request.appSettings.value(u"libraryFolders"_s).toArray()) {
            const auto root = value.toObject().value(u"path"_s).toString();
            aliases.insert(core::libraryCanonicalPath(root), root);
        }
        for (const auto &path : request.ids) {
            bool found = known.contains(path);
            for (auto it = aliases.cbegin(); it != aliases.cend(); ++it) {
                const auto relative = core::libraryDirectoryRelativePath(it.key(), path);
                found |= !relative.isEmpty() && known.contains(QDir(it.value()).filePath(relative));
            }
            current &= found;
        }
        if (current) {
            done({});
            return;
        }
    }
    QStringList roots;
    for (const auto &value : request.appSettings.value(u"libraryFolders"_s).toArray()) {
        const auto root = value.toObject().value(u"path"_s).toString();
        const auto canonical = core::libraryCanonicalPath(root);
        const bool selected =
            std::any_of(request.ids.cbegin(), request.ids.cend(), [&](const auto &id) {
                if (!QDir::isAbsolutePath(id))
                    return false;
                return insideDirectory(root, id) || insideDirectory(canonical, id);
            });
        if (selected)
            roots.append(root);
    }
    scanSelectionRoots(std::move(roots), std::move(done));
}

void Service::scanSelectionRoots(QStringList roots, std::function<void(Result)> done) {
    if (roots.isEmpty()) {
        done({});
        return;
    }
    const auto root = roots.takeFirst();
    // Membership must be current even if a covered root was copied into after its last scan.
    auto *job = queueLibraryTask({.key = {LibraryTaskKind::Scan, root}}, u"scan"_s);
    if (!job) {
        done({u"Failed"_s, u"Cannot refresh the library"_s});
        return;
    }
    connect(
        job, &JobObject::Finished, this,
        [this, roots = std::move(roots), done = std::move(done)](
            const QString &, const QString &code, const QString &message) mutable {
            // Scan skips remain explicit on the scan job; readable supported members can still stage.
            if (!code.isEmpty() && code != u"LibraryScanSkipped"_s)
                done({code, message});
            else
                scanSelectionRoots(std::move(roots), std::move(done));
        },
        Qt::SingleShotConnection);
}

QDBusObjectPath Service::scanLibrary(const QString &path) {
    auto *job = queueLibraryTask({.key = {LibraryTaskKind::Scan, path}}, u"scan"_s);
    if (!job) {
        sendError({u"Failed"_s, u"Cannot export scan job"_s});
        return noObject();
    }
    return job->path();
}

void Service::startScan(const QString &path, JobObject *job) {
    if (!m_libraryScanner)
        m_libraryScanner = std::make_unique<Worker>(
            m_mediaGate, [this](bool pending, bool changed) { artworkReady(pending, changed); });
    m_libraryBusy = true;
    m_runningLibraryTask = LibraryTaskKey{LibraryTaskKind::Scan, path};
    m_runningLibraryCancel = job->cancel;
    bool changed = false;
    for (auto &folder : m_folders)
        if (path.isEmpty() || folder.value(u"id"_s) == path) {
            changed |= folder.value(u"covered"_s).toBool();
            folder.insert(u"covered"_s, false);
            const auto root = folder.value(u"id"_s).toString();
            m_verifiedDirectoryRoots.remove(root);
            if (m_observedLibraryPaths.contains(root) ||
                (m_haveFileBrowsePath && directoryRoots(m_lastFileBrowsePath).contains(root)))
                m_pendingDirectoryChecks.insert(root);
        }
    if (changed)
        emit LibraryChanged();
    job->start();
    m_libraryScanner->submit(
        this,
        [paths = m_paths, settings = m_settings.value, path, staging = stagingLocations().keys(),
         readers = m_libraryReaders,
         writer = m_library.get()](const auto &cancel, const auto &report) {
            return refreshLibrary(paths, settings, true, cancel, report, path, readers, staging,
                                  [writer](const auto &write) { return writer->invoke(write); });
        },
        [this, job](WorkResult out) {
            libraryTaskDone();
            for (const auto &item : std::as_const(out.librarySkips.skipped))
                m_problemJobs.insert(item.path, job->path().path());
            applyLibrary(out);
            finishJob(job, out.result);
            finishLibraryRefresh();
        },
        job->cancel, [job](const Progress &p) { job->update(p); });
}

QDBusObjectPath Service::AddLibraryFolder(const QString &path, const QString &kindKey) {
    activity();
    const auto kind = core::parseFolderKind(kindKey);
    if (!absolutePath(path) || !kind) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute path and a library folder kind"_s});
        return noObject();
    }
    const auto clean = QDir::cleanPath(path);
    const auto queue = [this, clean, kindKey] {
        auto *job = queueLibraryTask(
            {.key = {LibraryTaskKind::SetFolder, clean}, .folderKind = kindKey}, u"scan"_s);
        return job ? job->path() : noObject();
    };
    if (calledFromDBus()) {
        const auto call = deferReply();
        pendingCalls(1);
        m_library->submit(
            this,
            [clean, staging = stagingLocations()](const auto &, const auto &) {
                WorkResult out;
                out.result = allowLibraryFolder(clean, staging);
                return out;
            },
            [this, call, queue](WorkResult out) {
                const auto job = out.result.ok() ? queue() : noObject();
                if (out.result.ok() && job == noObject())
                    out.result = {u"Failed"_s, u"Cannot add library folder"_s};
                sendReply(call, out.result, {QVariant::fromValue(job)});
                pendingCalls(-1);
            },
            std::make_shared<std::atomic_bool>(false));
        return noObject();
    }
    const auto allowed = allowLibraryFolder(clean, stagingLocations());
    if (!allowed.ok()) {
        sendError(allowed);
        return noObject();
    }
    const auto job = queue();
    if (job == noObject())
        sendError({u"Failed"_s, u"Cannot add library folder"_s});
    return job;
}

void Service::setLibraryFolder(const QString &clean, const QString &kindKey, JobObject *job) {
    const auto fail = [this, job](const Result &result) {
        finishJob(job, result);
        if (reconcileConfiguredFolders())
            emit LibraryChanged();
    };
    if (const auto loaded = m_settings.load(); !loaded.ok()) {
        fail(loaded);
        return;
    }
    auto next = m_settings.value;
    auto folders = withoutFolder(next.value(u"libraryFolders"_s).toArray(), clean);
    folders.append(QJsonObject{{u"path"_s, clean}, {u"kind"_s, kindKey}});
    next.insert(u"libraryFolders"_s, folders);
    if (const auto saved = m_settings.save(next); !saved.ok()) {
        fail(saved);
        return;
    }
    publishSummary();
    auto pending = libraryFolderRow({clean, *core::parseFolderKind(kindKey), false});
    pending.insert(u"reason"_s, u"Scanning..."_s);
    pending.insert(u"unindexed"_s, true);
    const auto current = std::find_if(m_folders.begin(), m_folders.end(),
                                      [&](const auto &row) { return row.value(u"id"_s) == clean; });
    if (current == m_folders.end())
        m_folders.append(pending);
    else
        *current = pending;
    emit SettingsChanged(m_settings.revision);
    emit LibraryChanged();
    startScan(clean, job);
    m_runningLibraryTask = LibraryTaskKey{LibraryTaskKind::SetFolder, clean};
}

void Service::RemoveLibraryFolder(const QString &path) {
    activity();
    if (!absolutePath(path)) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute library folder path"_s});
        return;
    }
    const auto call = deferReply();
    pendingCalls(1);
    queueLibraryTask({.key = {LibraryTaskKind::RemoveFolder, QDir::cleanPath(path)}, .call = call},
                     {});
}

void Service::applyFolderSettings(const QString &patch, const QDBusMessage &call) {
    const auto previous = m_settings.value.value(u"libraryFolders"_s);
    const auto revision = m_settings.revision;
    // The revision was checked when the change was requested.
    const auto result = m_settings.update(m_settings.revision, patch, validAppSettings);
    sendReply(call, result, {m_settings.revision});
    pendingCalls(-1);
    publishSummary();
    if (!result.ok())
        return;
    if (revision != m_settings.revision)
        emit SettingsChanged(m_settings.revision);
    if (previous != m_settings.value.value(u"libraryFolders"_s))
        scanLibrary();
}

void Service::removeLibraryFolder(const QString &clean, const QDBusMessage &call) {
    const auto reply = [this, call](const Result &result) {
        sendReply(call, result);
        pendingCalls(-1);
    };
    if (const auto result = m_settings.load(); !result.ok()) {
        reply(result);
        return;
    }
    const auto revision = m_settings.revision;
    if (const auto result = removeLibraryFolderSetting(m_settings, clean); !result.ok()) {
        reply(result);
        return;
    }
    if (revision != m_settings.revision)
        emit SettingsChanged(m_settings.revision);
    publishSummary();
    if (reconcileConfiguredFolders())
        emit LibraryChanged();
    if (!m_library)
        m_library = std::make_unique<Worker>(m_mediaGate);
    m_libraryBusy = true;
    m_runningLibraryTask = LibraryTaskKey{LibraryTaskKind::RemoveFolder, clean};
    m_library->submit(
        this,
        [paths = m_paths, clean, settings = m_settings.value,
         staging = stagingLocations().keys()](const auto &cancel, const auto &report) {
            return reconcileLibraryFolderRemoval(paths, clean, cancel, report, settings, staging);
        },
        [this, reply](WorkResult out) {
            libraryTaskDone();
            applyLibrary(out);
            reply(out.result);
            finishLibraryRefresh();
        },
        std::make_shared<std::atomic_bool>(false));
}

Rows Service::ListLibrary(const QString &view, const QVariantMap &query) {
    return browseLibrary(view, query, nullptr);
}

Rows Service::browseLibrary(const QString &view, const QVariantMap &query, QString *summary) {
    activity();
    if (!validItemRequest(view, query, true, summary != nullptr)) {
        sendError({u"InvalidArgument"_s, u"Unknown library view or invalid query"_s});
        return {};
    }
    const auto key = u"device"_s;
    const auto device = m_devices.value(queryDeviceGuid(query.value(key)));
    if (query.contains(key) && !device) {
        sendError({u"NotFound"_s, u"The selected iPod is not known"_s});
        return {};
    }
    if (calledFromDBus()) {
        if (view == u"files"_s) {
            const auto path = query.value(u"path"_s).toString();
            const auto roots = directoryRoots(path);
            const bool moved = !m_haveFileBrowsePath || path != m_lastFileBrowsePath;
            m_haveFileBrowsePath = true;
            m_lastFileBrowsePath = path;
            QStringList check;
            for (const auto &root : roots)
                if (moved || !m_verifiedDirectoryRoots.contains(root))
                    check.append(root);
            checkLibraryAvailability(check);
        } else {
            checkLibraryAvailability();
        }
        if (device && view != u"folders"_s)
            device->scheduleStagingRefresh();
    }
    if (summary && !m_libraryVersion) {
        sendError({u"NotReady"_s, u"The library is still loading"_s});
        return {};
    }
    const auto rows = libraryView(view, query, device);
    if (summary)
        *summary = itemSummary(view, rows);
    return rows;
}

Rows Service::libraryView(const QString &view, const QVariantMap &query,
                          const DeviceObject *device) const {
    auto tracks = withPlayStats(m_tracks, m_playSnapshot);
    auto playlists = m_playlists;
    if (device && view != u"folders"_s) {
        const auto targets = device->libraryTargetRows();
        const auto name = device->property("Name").toString();
        tracks = withLibraryTarget(tracks, targets, name);
        playlists = withLibraryTarget(playlists, targets, name);
    }
    auto folders = m_folders;
    if (view == u"files"_s)
        for (auto &folder : folders)
            if (!m_verifiedDirectoryRoots.contains(folder.value(u"id"_s).toString()))
                folder.insert(u"covered"_s, false);
    return presentPlayRows(presentRows(itemView(tracks, playlists, folders, view, query, true),
                                       RowSurface::Library,
                                       m_settings.value.value(u"libraryFolders"_s).toArray()),
                           query.value(u"sort"_s).toString(), QDateTime::currentDateTime());
}

Rows Service::BrowseLibrary(const QString &view, const QVariantMap &query, QString &summary) {
    return browseLibrary(view, query, &summary);
}

QDBusObjectPath Service::RescanLibrary() {
    activity();
    if (const auto result = m_settings.load(); !result.ok()) {
        sendError(result);
        return noObject();
    }
    publishSummary();
    return scanLibrary();
}

QDBusObjectPath Service::RemoveLibraryItems(const QStringList &ids) {
    return libraryFileJob(u"remove-library-items"_s, ids, LibraryFileAction::Remove);
}

QDBusObjectPath Service::RestoreLibraryItems(const QStringList &paths) {
    return libraryFileJob(u"restore-library-items"_s, paths, LibraryFileAction::Restore);
}

QDBusObjectPath Service::TrashLibraryItems(const QStringList &ids) {
    return libraryFileJob(u"trash-library-items"_s, ids, LibraryFileAction::Trash);
}

QDBusObjectPath Service::TrashLibraryItemChecked(const QString &id, const QString &expectedPath) {
    if (!expectedPath.startsWith(u'/') || expectedPath.contains(u'\0')) {
        sendError({u"InvalidArgument"_s, u"An exact absolute Library path is required"_s});
        return noObject();
    }
    return libraryFileJob(u"trash-library-items"_s, {id}, LibraryFileAction::Trash, expectedPath);
}

QDBusObjectPath Service::UndoLibraryTrash(const QString &token) {
    return libraryFileJob(u"undo-library-trash"_s, {token}, LibraryFileAction::UndoTrash);
}

QDBusObjectPath Service::libraryFileJob(const QString &kind, const QStringList &items,
                                        LibraryFileAction action, const QString &expectedPath) {
    activity();
    if (items.isEmpty() || items.contains(QString{})) {
        sendError({u"InvalidArgument"_s, u"At least one library item is required"_s});
        return noObject();
    }
    return startLibraryJob(kind, [this, action, items, expectedPath]() -> Work {
        return [paths = m_paths, settings = m_settings.value, readers = m_libraryReaders,
                staging = stagingLocations().keys(), action, items,
                expectedPath](const auto &cancel, const auto &report) {
            return runLibraryFileAction(paths, settings, readers, staging, action, items, cancel,
                                        report, {}, expectedPath);
        };
    });
}

QDBusObjectPath Service::EditLibraryItem(const QString &id, const QVariantMap &fields) {
    if (id.isEmpty() || fields.isEmpty()) {
        sendError({u"InvalidArgument"_s, u"Expected a library track and edit fields"_s});
        return noObject();
    }
    return libraryMetadataJob(u"edit-library-item"_s, {.editId = id, .fields = fields});
}

QDBusObjectPath Service::FixLibraryMetadata(const QString &scope, const QStringList &ids,
                                            const QVariantMap &context) {
    return libraryMetadataJob(u"fix-library-metadata"_s,
                              {.scope = scope, .ids = ids, .context = context});
}

QVariantMap Service::GetLibraryFixCounts(const QVariantMap &context) {
    activity();
    if (calledFromDBus())
        checkLibraryAvailability();
    const auto all = libraryFixSelection(m_tracks, m_playlists, m_folders, u"all"_s, {}, {});
    const auto view = libraryFixSelection(m_tracks, m_playlists, m_folders, u"view"_s, {}, context);
    if (!view && !context.isEmpty()) {
        sendError({u"InvalidArgument"_s, u"Invalid library metadata view"_s});
        return {};
    }
    return {{u"all"_s, uint(all->size())}, {u"view"_s, view ? uint(view->size()) : 0u}};
}

QDBusObjectPath Service::libraryMetadataJob(const QString &kind, LibraryMetadataRequest request) {
    activity();
    return startLibraryJob(
        kind,
        [this, request]() -> Work {
            return [paths = m_paths, settings = m_settings.value, readers = m_libraryReaders,
                    staging = stagingLocations().keys(),
                    request](const auto &cancel, const auto &report) {
                return runLibraryMetadataAction(paths, settings, readers, staging, request, cancel,
                                                report);
            };
        },
        true);
}

QDBusObjectPath Service::startLibraryJob(const QString &kind, std::function<Work()> work,
                                         bool changesStagingLinks) {
    // The work reads settings and staging roots when it starts, not when it was queued.
    auto *job = queueLibraryTask({.key = {LibraryTaskKind::Job, {}},
                                  .work = std::move(work),
                                  .changesStagingLinks = changesStagingLinks},
                                 kind);
    if (!job) {
        sendError({u"Failed"_s, u"Cannot export library job"_s});
        return noObject();
    }
    return job->path();
}

} // namespace iput::daemon
