// SPDX-License-Identifier: GPL-3.0-or-later
#include "service.h"
#include "root_adaptor.h"
#include "presentation.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDBusConnectionInterface>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QtAlgorithms>
#include <algorithm>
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

Service::Service(Paths paths, const QDBusConnection &bus)
    : ManagedRoot(bus), m_paths(std::move(paths)),
      m_settings(m_paths.config + u"/settings.json"_s) {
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
    m_library.reset();
}

bool Service::start() {
    if (!m_bus.isConnected() || !QDir().mkpath(m_paths.data) || !m_settings.load().ok())
        return false;
    m_appOpen = m_bus.interface()->isServiceRegistered(dbus::App).value();
    publish({{u"ApiVersion"_s, 1u}});
    updateDiscovery(false);
    const QDir dir(m_paths.config + u"/devices"_s);
    for (const auto &file : dir.entryInfoList({u"*.json"_s}, QDir::Files | QDir::NoSymLinks)) {
        if (validGuid(file.completeBaseName()))
            addDevice(file.completeBaseName());
    }
    publishSummary();
    if (!exportObject())
        return false;
    m_watcher.start();
    const auto registered = m_bus.interface()->registerService(
        QString::fromLatin1(dbus::Service), QDBusConnectionInterface::DontQueueService,
        QDBusConnectionInterface::DontAllowReplacement);
    if (!registered.isValid() || registered.value() != QDBusConnectionInterface::ServiceRegistered)
        return false;
    QTimer::singleShot(0, this, [this] {
        refreshLibraryViews();
        decideIdle();
    });
    return true;
}

DeviceObject *Service::addDevice(const QString &guid) {
    DeviceCallbacks callbacks;
    callbacks.activity = [this] { activity(); };
    callbacks.libraryChanged = [this] { refreshLibraryViews(); };
    callbacks.refreshLibrary = [this] {
        if (libraryNeedsRefresh() && !m_libraryBusy)
            refreshLibraryViews();
    };
    callbacks.pendingCalls = [this](int delta) { pendingCalls(delta); };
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
    callbacks.indexedPaths = [this](const QStringList &paths) {
        const auto snapshot = core::LibraryIndex(m_paths.library()).snapshot();
        return snapshot && resolveStageSelection(*snapshot, paths, true).has_value();
    };
    auto *device = new DeviceObject(m_bus, m_paths, guid, std::move(callbacks), this);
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
    device->deleteLater();
    publishSummary();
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
    retireManaged(job, jobRetentionMs, [this, job] { m_jobs.remove(job->path().path()); });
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

void Service::decideIdle() {
    // Finished jobs remain queryable only while the daemon is alive.
    switch (idleDecision(m_attached != 0 || m_appOpen || m_watcher.hasUnidentifiedDisks(),
                         !activeJobPaths().isEmpty(), m_pendingCalls > 0, m_watcher.discovering(),
                         m_graceElapsed, m_confirmed)) {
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
        // Do not release the name early. Let the bus disconnect with the process.
        QCoreApplication::quit();
        break;
    }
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
    const auto previous = m_settings.value;
    const auto revision = m_settings.revision;
    const auto result = m_settings.update(expected, patch, [this, &previous](const auto &next) {
        return validAppSettings(next) && (!m_libraryBusy || previous.value(u"libraryFolders"_s) ==
                                                                next.value(u"libraryFolders"_s));
    });
    sendError(result);
    publishSummary();
    if (!result.ok())
        return {};
    if (revision != m_settings.revision)
        emit SettingsChanged(m_settings.revision);
    if (previous.value(u"libraryFolders"_s) != m_settings.value.value(u"libraryFolders"_s))
        scanLibrary();
    return m_settings.revision;
}

void Service::applyLibrary(WorkResult &out) {
    if (out.libraryChanged) {
        m_tracks = std::move(out.tracks);
        m_playlists = std::move(out.playlists);
        m_folders = std::move(out.folders);
    }
    const bool reconciled = reconcileConfiguredFolders();
    if (out.libraryChanged || reconciled)
        emit LibraryChanged();
}

bool Service::reconcileConfiguredFolders() {
    bool changed = false;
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

void Service::refreshLibraryViews() {
    if (m_libraryBusy) {
        m_libraryDirty = true;
        return;
    }
    if (!m_library)
        m_library = std::make_unique<Worker>();
    m_libraryBusy = true;
    pendingCalls(1);
    m_library->submit(
        this,
        [paths = m_paths](const auto &cancel, const auto &report) {
            return refreshLibrary(paths, {}, false, cancel, report);
        },
        [this](WorkResult out) {
            m_libraryBusy = false;
            applyLibrary(out);
            if (!out.result.ok())
                qWarning().noquote() << out.result.message;
            pendingCalls(-1);
            finishLibraryRefresh(out.result);
        },
        std::make_shared<std::atomic_bool>(false));
}

bool Service::libraryNeedsRefresh() const {
    const auto folders = core::LibraryIndex(m_paths.library()).folders();
    auto indexedRows = m_folders;
    indexedRows.removeIf([](const auto &row) { return row.value(u"unindexed"_s).toBool(); });
    return !folders || libraryAvailabilityChanged(indexedRows, *folders);
}

void Service::finishLibraryRefresh(Result result) {
    if (std::exchange(m_libraryDirty, false)) {
        refreshLibraryViews();
        return;
    }
    for (const auto &done : std::exchange(m_libraryWaiters, {}))
        done(result);
}

QDBusObjectPath Service::scanLibrary(const QString &path) {
    if (m_libraryBusy) {
        sendError({u"Busy"_s, u"The library already has work in progress"_s});
        return noObject();
    }
    auto *job = addJob(u"scan"_s, noObject());
    if (!job) {
        sendError({u"Failed"_s, u"Cannot export scan job"_s});
        return noObject();
    }
    if (!m_library)
        m_library = std::make_unique<Worker>();
    m_libraryBusy = true;
    job->start();
    m_library->submit(
        this,
        [paths = m_paths, settings = m_settings.value, path](const auto &cancel,
                                                             const auto &report) {
            return refreshLibrary(paths, settings, true, cancel, report, path);
        },
        [this, job](WorkResult out) {
            m_libraryBusy = false;
            applyLibrary(out);
            finishJob(job, out.result);
            finishLibraryRefresh(out.result);
        },
        job->cancel, [job](const Progress &p) { job->update(p); });
    return job->path();
}

QDBusObjectPath Service::AddLibraryFolder(const QString &path, const QString &kindKey) {
    activity();
    const auto kind = core::parseFolderKind(kindKey);
    if (!absolutePath(path) || !kind) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute path and a library folder kind"_s});
        return noObject();
    }
    if (m_libraryBusy) {
        sendError({u"Busy"_s, u"The library already has work in progress"_s});
        return noObject();
    }
    if (const auto loaded = m_settings.load(); !loaded.ok()) {
        sendError(loaded);
        return noObject();
    }
    auto next = m_settings.value;
    const auto clean = QDir::cleanPath(path);
    auto folders = withoutFolder(next.value(u"libraryFolders"_s).toArray(), clean);
    folders.append(QJsonObject{{u"path"_s, clean}, {u"kind"_s, kindKey}});
    next.insert(u"libraryFolders"_s, folders);
    if (const auto saved = m_settings.save(next); !saved.ok()) {
        sendError(saved);
        return noObject();
    }
    publishSummary();
    auto pending = libraryFolderRow({clean, *kind, false});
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
    const auto job = scanLibrary(clean);
    if (job == noObject() && reconcileConfiguredFolders())
        emit LibraryChanged();
    return job;
}

void Service::RemoveLibraryFolder(const QString &path) {
    activity();
    if (!absolutePath(path)) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute library folder path"_s});
        return;
    }
    if (m_libraryBusy) {
        sendError({u"Busy"_s, u"The library already has work in progress"_s});
        return;
    }
    if (const auto result = m_settings.load(); !result.ok()) {
        sendError(result);
        return;
    }
    const auto clean = QDir::cleanPath(path);
    const auto revision = m_settings.revision;
    if (const auto result = removeLibraryFolderSetting(m_settings, clean); !result.ok()) {
        sendError(result);
        return;
    }
    if (revision != m_settings.revision)
        emit SettingsChanged(m_settings.revision);
    publishSummary();
    if (!m_library)
        m_library = std::make_unique<Worker>();
    m_libraryBusy = true;
    const auto call = deferReply();
    pendingCalls(1);
    m_library->submit(
        this,
        [paths = m_paths, clean](const auto &cancel, const auto &report) {
            return reconcileLibraryFolderRemoval(paths, clean, cancel, report);
        },
        [this, call](WorkResult out) {
            m_libraryBusy = false;
            applyLibrary(out);
            sendReply(call, out.result);
            pendingCalls(-1);
            finishLibraryRefresh(out.result);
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
    // A pending folder is already published, but cannot match the SQLite
    // snapshot until the scan commits. Never hold its folder list behind it.
    const auto needsRefresh = !(m_libraryBusy && view == u"folders"_s) && libraryNeedsRefresh();
    if (calledFromDBus() && (needsRefresh || (device && view != u"folders"_s))) {
        const auto call = deferReply();
        pendingCalls(1);
        const auto finish = [this, call, view, query,
                             withSummary = summary != nullptr](Result result) {
            const auto device =
                QPointer<DeviceObject>(m_devices.value(queryDeviceGuid(query.value(u"device"_s))));
            if (result.ok() && query.contains(u"device"_s) && !device)
                result = {u"NotFound"_s, u"The selected iPod is not known"_s};
            const auto reply = [this, call, view, query, device, withSummary](Result result) {
                if (result.ok() && query.contains(u"device"_s) && !device)
                    result = {u"NotFound"_s, u"The selected iPod is not known"_s};
                const auto rows = libraryView(view, query, device.data());
                QVariantList args{QVariant::fromValue(rows)};
                if (withSummary)
                    args.append(itemSummary(view, rows));
                sendReply(call, result, args);
                pendingCalls(-1);
            };
            if (result.ok() && device && view != u"folders"_s)
                device->refreshStaging(reply);
            else
                reply(result);
        };
        if (needsRefresh) {
            m_libraryWaiters.append(finish);
            if (!m_libraryBusy)
                refreshLibraryViews();
        } else {
            finish({});
        }
        return {};
    }
    const auto rows = libraryView(view, query, device);
    if (summary)
        *summary = itemSummary(view, rows);
    return rows;
}

Rows Service::libraryView(const QString &view, const QVariantMap &query,
                          const DeviceObject *device) const {
    auto tracks = m_tracks;
    auto playlists = m_playlists;
    if (device && view != u"folders"_s) {
        const auto targets = device->libraryTargetRows();
        const auto name = device->property("Name").toString();
        tracks = withLibraryTarget(tracks, targets, name);
        playlists = withLibraryTarget(playlists, targets, name);
    }
    return presentRows(itemView(tracks, playlists, m_folders, view, query, true),
                       RowSurface::Library, m_settings.value.value(u"libraryFolders"_s).toArray());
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

} // namespace iput::daemon
