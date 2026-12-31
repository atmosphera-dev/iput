// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device/battery.h"
#include "job-object.h"

#include <optional>

using iput::daemon::BusObject;
using iput::daemon::DeviceState;
using iput::daemon::JobObject;
using iput::daemon::Result;
using iput::daemon::Rows;

class FakeService;

// --battery: a charge from 0 to 100, "charging" without a charge, or "unknown".
std::optional<iput::core::BatteryReading> parseBatteryOption(const QString &value);
// Raw fixture data; aggregation, sorting and display text belong to the service.
Rows seedFixturePlays(Rows tracks, bool none = false, qint64 addedAt = 0);

class FakeDevice : public BusObject {
    Q_OBJECT
public:
    FakeDevice(FakeService *service, const QDBusConnection &bus, bool blue, const QString &state);
    void setNoticeState(const QString &state, const QString &text) {
        publish({{"State", state}, {"StatusText", text}});
    }
    Rows ListStaging(const QString &view, const QVariantMap &query);
    Rows BrowseStaging(const QString &view, const QVariantMap &query, QString &summary);
    QVariantMap GetPlaylist(const QString &id);
    QDBusObjectPath SavePlaylist(const QString &id, const QString &revision, const QString &name,
                                 const QStringList &entries);
    void setPlaylistFixture(Rows tracks, QList<iput::core::LibraryPlaylist> playlists);
    // Keep BrowseStaging replies back, so a test decides when the client's list catches up.
    void holdStagingReads(bool hold);
    qsizetype heldStagingReads() const { return m_heldReads.size(); }
    QList<QVariantMap> playlistSaves;
    QString playlistReadFailure, playlistSaveFailure;
    QDBusObjectPath Stage(const QStringList &ids);
    QList<QStringList> stageRequests;
    QDBusObjectPath StagePaths(const QStringList &paths);
    QDBusObjectPath CleanUp(const QString &scope, const QStringList &ids);
    QDBusObjectPath EditItem(const QString &stagingId, const QVariantMap &fields);
    QDBusObjectPath Unstage(const QStringList &ids);
    void UndoUnstage(const QString &token);
    QDBusObjectPath SaveToLibrary(const QStringList &ids, const QString &folder);
    QDBusObjectPath Sync();
    QDBusObjectPath RenameIpod(const QString &name);
    void setIpodName(const QString &name, bool connected = true);
    void holdRename(bool hold);
    QList<QString> renameRequests;
    QString renameFailure;
    QDBusObjectPath SetClock();
    void setClockReading(const QString &state, const QString &seen);
    void holdClock(bool hold);
    int clockRequests = 0;
    QString clockFailure;
    QString settingsWriteFailure;
    QDBusObjectPath SyncAndEject();
    QDBusObjectPath ChooseFirstSync(const QString &choice);
    void SetBackupPolicy(const QString &policy);
    void StopSync();
    QDBusObjectPath Eject();
    QDBusObjectPath Backup();
    QDBusObjectPath Prepare();
    QDBusObjectPath StartFirstImport();
    void holdFirstImport(bool hold);
    QDBusObjectPath startBackupPreview(quint64 bytes = 4200000000ULL);
    Rows ListBackups();
    QDBusObjectPath Restore(const QString &);
    QString GetSettings(QString &revision);
    QString UpdateSettings(const QString &expected, const QString &patch);
    void Forget();
    Rows libraryRows(Rows rows) const;
    QList<QVariantMap> browseQueries;

signals:
    void StagingChanged();
    void LibraryTargetChanged();

private:
    struct Mutation {
        JobObject *object;
        std::function<Result(JobObject *)> run;
    };
    struct HeldRead {
        QDBusMessage call;
        QString view;
        QVariantMap query;
    };
    struct Removed {
        Rows tracks;
        QList<iput::core::LibraryPlaylist> playlists;
    };
    void updateSettings();
    void updateDisplay();
    void seedStaging(const QString &state);
    void changedStaging();
    QDBusObjectPath startSync(bool ejectAfter);
    void syncTick(JobObject *job, const QStringList &paths, uint done, bool ejectAfter);
    void finishSync(JobObject *job, const Result &result, bool ejectAfter);
    void finishRename();
    void finishClock();
    void backupPreviewTick(quint64 bytes);
    QDBusObjectPath startBackup();
    bool offerFirstSyncChoice();
    bool offerFirstImportChoice();
    QVariantMap firstImportChoice() const;
    void finishFirstImport(iput::daemon::JobObject *job);
    QVariantMap firstSyncChoice() const;
    Rows stagingPlaylists(const Rows &tracks) const;
    Rows stagingView(const QString &view, const QVariantMap &query, bool browse);
    QDBusObjectPath mutation(const QString &kind, std::function<Result(JobObject *)> run);
    void drainQueue();
    Result stageItems(const QStringList &ids, bool paths = false);
    Result unstageItems(const QStringList &ids, JobObject *job);
    Result saveItems(const QStringList &ids, const QString &folder);
    Result cleanUpItems(const QString &scope, const QStringList &ids, JobObject *job);
    Result editStagingItem(const QString &id, const iput::daemon::EditFields &edit);
    void rewriteTrack(QVariantMap &row, const iput::core::TrackTags &tags, const QString &cover);
    Result ejectNow();
    void unsupported();

    FakeService *m_service;
    QJsonObject m_settings;
    Rows m_tracks;
    QList<iput::core::LibraryPlaylist> m_playlists;
    QMap<QString, Removed> m_savedRows;
    QMap<QString, QString> m_playlistLinks;
    QMap<QString, QStringList> m_syncedPlaylists;
    QQueue<Mutation> m_queue;
    uint m_revision = 1, m_nextUndo = 0;
    DeviceState m_state = DeviceState::Disconnected;
    QString m_removedTitle, m_undoToken, m_copying;
    QSet<QString> m_added;
    JobObject *m_active = nullptr;
    iput::daemon::Progress m_background;
    bool m_failedImport = false;
    bool m_firstImportPending = false;
    bool m_mountedIdentity = false;
    bool m_holdFirstImport = false;
    bool m_holdStagingReads = false;
    bool m_holdRename = false;
    bool m_holdClock = false;
    QString m_renameName;
    QList<HeldRead> m_heldReads;
    QString m_backupPolicy = QStringLiteral("connect");
    bool m_manualBackup = false, m_syncAfterBackup = false, m_backupAfterSync = false;
};

class FakeService : public iput::daemon::ManagedRoot {
    Q_OBJECT
public:
    struct CliFixture {
        bool enabled = false, failFolderBrowse = false;
        QString stageTerminal;
        bool failEject = false;
        QString jobRemovalOrder;
    };
    explicit FakeService(const QDBusConnection &bus,
                         int retentionMs = iput::daemon::jobRetentionMs);
    bool setPreviewFiles(const QString &audio, const QString &video);
    void applyPreviewFile(QVariantMap &row, bool useFileTitle) const;
    bool start(const QString &state);
    void setCliFixture(CliFixture config) { m_cli = std::move(config); }
    const CliFixture &cliFixture() const { return m_cli; }
    void setBattery(iput::core::BatteryReading reading) { m_battery = reading; }
    iput::core::BatteryReading battery() const { return m_battery; }
    JobObject *startJob(const QString &kind, const QDBusObjectPath &device);
    void finishJob(JobObject *job, const Result &result = {});
    void loseJob(JobObject *job);
    QDBusObjectPath startRemovalProbe(const QDBusObjectPath &device);
    const iput::core::LibrarySnapshot &library() const { return m_library; }
    QString artwork(const QString &id) const { return m_artwork.value(id); }
    QString saveTrack(const QVariantMap &row, const QString &folder);
    // Long multilingual titles, credits and folder names for layout sweeps. Returns the new
    // library item ids. Only tst_no_truncation uses this content.
    QStringList addLongTextContent();
    // Deterministic files-view replies for GUI layout/action tests; no disk mutation.
    void setFilesFixture(QMap<QString, Rows> views) { m_filesFixture = std::move(views); }
    void setPlayFixture(bool none = false, qint64 addedAt = 0) {
        m_playFixture = true;
        m_noPlays = none;
        m_playAddedAt = addedAt;
    }
    bool playFixture() const { return m_playFixture; }
    bool noPlays() const { return m_noPlays; }
    void setSortOrders(const QStringList &orders) { publish({{"SortOrders", orders}}); }
    QList<QVariantMap> browseQueries;
    bool failSettingsRead = false;
    int settingsReadCalls = 0;
    void holdSettingsReads(bool hold) { m_holdSettingsReads = hold; }
    qsizetype heldSettingsReads() const { return m_settingsReads.size(); }
    bool releaseSettingsRead(bool fail = false);
    void setLibraryProblems(const Rows &rows) {
        publish({{"LibraryProblems", QVariant::fromValue(rows)}});
    }
    // Keep a started sync running on its first item. Only tst_no_truncation sets this.
    void holdSync(bool hold) { m_holdSync = hold; }
    bool holdsSync() const { return m_holdSync; }
    iput::core::ArtistAliases aliases() const;
    void rememberAlias(const QString &oldArtist, const QString &artist);

    QString GetSettings(QString &revision);
    QVariantMap GetMemoryReport();
    QString UpdateSettings(const QString &expected, const QString &patch);
    QDBusObjectPath AddLibraryFolder(const QString &path, const QString &kind);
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
    QList<QVariantMap> libraryFixCountQueries;
    QList<QVariantMap> libraryFixRequests;
    // Library item jobs (kind, IDs) in request order. They change no rows.
    QList<QPair<QString, QStringList>> libraryItemRequests;

signals:
    void SettingsChanged(const QString &revision);
    void LibraryChanged();
    void DeviceAdded(const QDBusObjectPath &device);
    void DeviceRemoved(const QDBusObjectPath &device);
    void JobAdded(const QDBusObjectPath &job);

private:
    void updateRoot();
    void removeJob(JobObject *job);
    void seedLibrary();
    iput::core::LibraryItem addLibraryItem(const QString &title, const QString &artist,
                                           const QString &album, const QString &image, uint seconds,
                                           quint64 bytes, const QString &folder,
                                           iput::core::MediaKind kind);
    void applyFolderSettings();
    iput::daemon::Result applySettingsPatch(const QString &expected, const QString &patch);
    // Library work queues like the daemon's: one task at a time, in request order.
    struct LibraryTask {
        iput::daemon::LibraryTaskKey key;
        QString folderKind;
        JobObject *job = nullptr;
        QDBusMessage call;
        QString patch;
    };
    JobObject *queueLibraryTask(LibraryTask task, bool withJob);
    void advanceLibraryQueue();
    void runLibraryTask(LibraryTask task);
    void startScan(JobObject *job, const QString &pendingFolder);
    QDBusObjectPath scanLibrary(const QString &pendingFolder);
    Rows libraryView(const QString &view, const QVariantMap &query, bool browse);
    QDBusObjectPath simulatedLibraryJob(const QString &kind, const QStringList &ids, bool playlists,
                                        bool undo);

    QList<QDBusObjectPath> m_devices, m_jobs;
    QMap<QString, FakeDevice *> m_byGuid;
    iput::core::LibrarySnapshot m_library;
    QMap<QString, QString> m_artwork;
    QMap<QString, Rows> m_filesFixture;
    QMap<QString, QVariantMap> m_previews;
    QJsonObject m_settings;
    uint m_revision = 1, m_nextJob = 0;
    QString m_pendingFolder;
    bool m_libraryBusy = false;
    QList<LibraryTask> m_libraryQueue;
    std::optional<iput::daemon::LibraryTaskKey> m_runningLibraryTask;
    JobObject *m_runningScan = nullptr;
    bool m_holdSync = false;
    bool m_playFixture = false, m_noPlays = false;
    qint64 m_playAddedAt = 0;
    struct SettingsRead {
        QDBusMessage call;
        QString json, revision;
    };
    bool m_holdSettingsReads = false;
    QList<SettingsRead> m_settingsReads;
    int m_retentionMs;
    CliFixture m_cli;
    iput::core::BatteryReading m_battery{82, iput::core::BatteryState::Charging};
};
