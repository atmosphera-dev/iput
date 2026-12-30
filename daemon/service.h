// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device-object.h"

#include <QDBusServiceWatcher>
#include <QFileSystemWatcher>

namespace iput::daemon {

Result removeLibraryFolderSetting(Settings &settings, const QString &folder);

class Service : public ManagedRoot {
    Q_OBJECT
public:
    explicit Service(Paths paths, const QDBusConnection &bus, core::LibraryReaders readers = {});
    ~Service() override;
    bool start();

    QString GetSettings(QString &revision);
    QVariantMap GetMemoryReport();
    QString UpdateSettings(const QString &expected, const QString &patch);
    QDBusObjectPath AddLibraryFolder(const QString &path, const QString &kindKey);
    void RemoveLibraryFolder(const QString &path);
    Rows ListLibrary(const QString &view, const QVariantMap &query);
    Rows BrowseLibrary(const QString &view, const QVariantMap &query, QString &summary);
    QDBusObjectPath RescanLibrary();
    QDBusObjectPath RemoveLibraryItems(const QStringList &ids);
    QDBusObjectPath RestoreLibraryItems(const QStringList &paths);
    QDBusObjectPath TrashLibraryItems(const QStringList &ids);
    QDBusObjectPath TrashLibraryItemChecked(const QString &id, const QString &expectedPath);
    QDBusObjectPath UndoLibraryTrash(const QString &token);
    QDBusObjectPath EditLibraryItem(const QString &id, const QVariantMap &fields);
    QDBusObjectPath FixLibraryMetadata(const QString &scope, const QStringList &ids,
                                       const QVariantMap &context);
    QVariantMap GetLibraryFixCounts(const QVariantMap &context);

signals:
    void SettingsChanged(const QString &revision);
    void LibraryChanged();
    void DeviceAdded(const QDBusObjectPath &device);
    void DeviceRemoved(const QDBusObjectPath &device);
    void JobAdded(const QDBusObjectPath &job);

private:
    friend class DeviceQueueTest;
    DeviceObject *addDevice(const QString &guid);
    void removeDevice(const QString &guid, quint64 sequence);
    void beginSessionProbe(DeviceObject *device);
    bool releaseSessionProbe(DeviceObject *device);
    void updateInventory(const QList<Disk> &disks);
    void updateDiscovery(bool available);
    void invalidate(const QString &objectPath);
    void reconsiderDevices();
    JobObject *addJob(const QString &kind, const QDBusObjectPath &device);
    void finishJob(JobObject *job, const Result &result);
    void applyLibrary(WorkResult &out);
    void reloadPlays(const QString &guid = {});
    void applyPlaySnapshot(quint64 version, const std::optional<core::PlaySnapshot> &snapshot,
                           const QString &error);
    bool reconcileConfiguredFolders();
    QMap<QString, QString> stagingLocations() const;
    struct LibraryTask {
        LibraryTaskKey key;
        QString folderKind;
        JobObject *job = nullptr;
        std::function<Work()> work;
        QDBusMessage call;
        QString patch;
        bool changesStagingLinks = false;
    };
    JobObject *queueLibraryTask(LibraryTask task, const QString &jobKind);
    void advanceLibraryQueue();
    void runLibraryTask(LibraryTask task);
    void libraryTaskDone();
    void setLibraryFolder(const QString &clean, const QString &kindKey, JobObject *job);
    void removeLibraryFolder(const QString &clean, const QDBusMessage &call);
    void applyFolderSettings(const QString &patch, const QDBusMessage &call);
    void startScan(const QString &path, JobObject *job);
    void refreshLibraryViews();
    void artworkReady(bool pending, bool changed);
    void checkLibraryAvailability(const QStringList &roots = {});
    QStringList directoryRoots(const QString &path) const;
    QSet<QString> observeLibraryPaths(const QMap<QString, QStringList> &paths);
    void libraryPathChanged(const QString &path);
    void finishLibraryRefresh();
    Rows browseLibrary(const QString &view, const QVariantMap &query, QString *summary);
    Rows libraryView(const QString &view, const QVariantMap &query,
                     const DeviceObject *device) const;
    QDBusObjectPath scanLibrary(const QString &path = {});
    void queueStartupScans();
    void prepareLibrarySelection(const DeviceRequest &request, std::function<void(Result)> done);
    void scanSelectionRoots(QStringList roots, std::function<void(Result)> done);
    QDBusObjectPath libraryFileJob(const QString &kind, const QStringList &items,
                                   LibraryFileAction action, const QString &expectedPath = {});
    QDBusObjectPath libraryMetadataJob(const QString &kind, LibraryMetadataRequest request);
    QDBusObjectPath startLibraryJob(const QString &kind, std::function<Work()> work,
                                    bool changesStagingLinks = false);
    QList<QDBusObjectPath> activeJobPaths() const;
    void publishSummary();
    void activity();
    void pendingCalls(int delta);
    void decideIdle();
    IdleDecision currentIdleDecision() const;
    void beginIdleExit();
    void awaitIdleFence(std::function<void()> done);
    void finishIdleExit(quint64 epoch);
    void inventorySettled();
    bool m_loadedStaging = false;
    bool m_exitPending = false;
    std::function<void()> m_exitDaemon;
    std::function<void(std::function<void()>)> m_exitFence;
    void idleTimeout();

    Paths m_paths;
    core::LibraryReaders m_libraryReaders;
    Settings m_settings;
    UdisksWatcher m_watcher;
    QDBusServiceWatcher m_appWatcher;
    QMap<QString, DeviceObject *> m_devices;
    QSet<DeviceObject *> m_sessionProbes;
    QMap<QString, JobObject *> m_jobs;
    int m_jobRetentionMs = jobRetentionMs;
    QMap<QString, quint64> m_forgotten;
    Rows m_tracks, m_playlists, m_folders;
    quint64 m_libraryVersion = 0;
    core::PlaySnapshot m_playSnapshot;
    quint64 m_playReloadVersion = 0;
    QSet<QString> m_pendingPlayDevices;
    bool m_allPlayDevicesPending = false;
    std::shared_ptr<MediaWorkGate> m_mediaGate;
    std::unique_ptr<Worker> m_library, m_libraryScanner, m_playsWorker;
    QStringList m_startupScans;
    QList<LibraryTask> m_libraryQueue;
    std::optional<LibraryTaskKey> m_runningLibraryTask;
    std::shared_ptr<std::atomic_bool> m_runningLibraryCancel;
    QHash<QString, QString> m_problemJobs; // Skipped Library path -> scan job path.
    QTimer m_idle;
    QTimer m_sessionPoll;
    qsizetype m_attached = 0;
    int m_pendingCalls = 0;
    quint64 m_jobId = 0, m_activityEpoch = 0, m_confirmEpoch = 0;
    bool m_libraryBusy = false, m_libraryDirty = false;
    JobObject *m_stagingLibraryJob = nullptr;
    bool m_checkingLibraryAvailability = false;
    QFileSystemWatcher m_libraryPathWatcher;
    QMap<QString, QStringList> m_observedLibraryPaths;
    QSet<QString> m_verifiedDirectoryRoots, m_pendingDirectoryChecks;
    QString m_lastFileBrowsePath;
    bool m_haveFileBrowsePath = false;
    bool m_appOpen = false;
    bool m_graceElapsed = false, m_confirming = false, m_confirmed = false;
};

} // namespace iput::daemon
