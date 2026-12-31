// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "job-object.h"
#include <QPointer>
#include <QQueue>

namespace iput::daemon {

class DeviceObject;

struct DeviceCallbacks {
    std::function<void()> activity, libraryChanged;
    std::function<void()> playsChanged;
    std::function<core::PlaySnapshot()> playSnapshot;
    std::function<void(int)> pendingCalls;
    std::function<void(DeviceObject *)> beginSessionProbe;
    std::function<bool(DeviceObject *)> releaseSessionProbe;
    std::function<QJsonObject()> appSettings;
    std::function<Result(const QString &, const QString &)> rememberAlias;
    std::function<JobObject *(const QString &, const QDBusObjectPath &)> addJob;
    std::function<void(JobObject *, const Result &)> finishJob;
    std::function<void(const QString &, quint64)> forgotten;
    IndexSavedFile indexSavedFile;
    std::function<QStringList()> libraryStagingRoots;
    std::function<JobObject *()> stagingLibraryJob;
    std::function<void(const DeviceRequest &, std::function<void(Result)>)> prepareLibrarySelection;
    std::function<WorkResult(const Disk &, const Attachment &, bool)> probeSession =
        checkDeviceSession;
    std::function<bool(const Disk &, const Attachment &)> attachmentIsPresent = attachmentPresent;
    std::function<void(const QString &, QObject *)> activate = activateApp;
    std::function<WorkResult(const DeviceRequest &, const std::atomic_bool &, const Report &)>
        runWork;
};

class DeviceObject : public BusObject {
    Q_OBJECT
public:
    DeviceObject(const QDBusConnection &bus, const Paths &paths, const QString &guid,
                 DeviceCallbacks callbacks, QObject *parent, core::LibraryReaders readers = {},
                 std::shared_ptr<MediaWorkGate> mediaGate = {});
    ~DeviceObject() override;
    void updateDisk(const Disk &disk);
    void detach(const QString &objectPath = {});
    void retire();
    void reconsider();
    void loadStaging();
    void scheduleStagingRefresh();
    void setDiscoveryAvailable(bool available);
    void notifyPlaysChanged();

    Rows ListStaging(const QString &view, const QVariantMap &query);
    Rows BrowseStaging(const QString &view, const QVariantMap &query, QString &summary);
    Rows libraryTargetRows() const;
    QDBusObjectPath Stage(const QStringList &ids);
    QDBusObjectPath StagePaths(const QStringList &paths);
    QDBusObjectPath Unstage(const QStringList &ids);
    QDBusObjectPath CleanUp(const QString &scope, const QStringList &ids);
    QDBusObjectPath EditItem(const QString &stagingId, const QVariantMap &fields);
    QVariantMap GetPlaylist(const QString &id);
    QDBusObjectPath SavePlaylist(const QString &id, const QString &revision, const QString &name,
                                 const QStringList &entries);
    void UndoUnstage(const QString &token);
    QDBusObjectPath SaveToLibrary(const QStringList &ids, const QString &folder);
    QDBusObjectPath Sync();
    QDBusObjectPath RenameIpod(const QString &name);
    QDBusObjectPath SetClock();
    QDBusObjectPath SyncAndEject();
    QDBusObjectPath ChooseFirstSync(const QString &choice);
    void SetBackupPolicy(const QString &policy);
    void StopSync();
    QDBusObjectPath Eject();
    QDBusObjectPath Backup();
    QDBusObjectPath Prepare();
    QDBusObjectPath StartFirstImport();
    Rows ListBackups();
    QDBusObjectPath Restore(const QString &backupId);
    QString GetSettings(QString &revision);
    QString UpdateSettings(const QString &expected, const QString &patch);
    void Forget();

signals:
    void StagingChanged();
    void LibraryTargetChanged();

private:
    friend class DeviceQueueTest;
    struct QueuedJob {
        Operation operation;
        QStringList ids;
        QString argument;
        JobObject *object;
        bool automatic;
        std::optional<EditFields> edit;
        bool combined = false;
    };
    DeviceRequest request(Operation operation, const QStringList &ids, const QString &argument);
    QStringList queuedSelection(Operation op, const QStringList &ids,
                                const QString &argument) const;
    struct Admission {
        Result result;
        QDBusObjectPath path = noObject();
    };
    // Starts or queues work and reports a refusal only to the caller, for work the daemon
    // starts itself. job() is for D-Bus methods: it also answers their call with the refusal.
    Admission admitJob(Operation operation, const QStringList &ids = {},
                       const QString &argument = {}, bool automatic = false,
                       const std::optional<EditFields> &edit = {}, bool combined = false);
    QDBusObjectPath job(Operation operation, const QStringList &ids = {},
                        const QString &argument = {}, bool automatic = false,
                        const std::optional<EditFields> &edit = {}, bool combined = false);
    void startJob(QueuedJob job);
    void startQueuedJob();
    void queueEject(QueuedJob eject);
    bool startPendingEject();
    bool ejectInProgress() const;
    void localCall(Operation operation, const QStringList &ids = {}, const QString &argument = {});
    void submit(DeviceRequest request, JobObject *job, Done done);
    void submitPreparedStage(DeviceRequest request, JobObject *job, Done done);
    void jobFinished(Operation operation, WorkResult result, JobObject *job, bool current,
                     bool automatic, bool combined = false);
    void apply(WorkResult &out);
    void invalidateStaging();
    void resumeStagingRepair();
    void applyProblems(const ProblemUpdate &update, QVariantMap values = {});
    void updateProgress(const Progress &progress);
    QString removalTitle(const QStringList &ids) const;
    void applySettings();
    void changeState(DeviceEvent event);
    DeviceActions actions(std::optional<bool> backupVerified = {}) const;
    void publishActions(QVariantMap values = {});
    void publishDisplay();
    void setBusy(bool busy);
    QString setupBlockedReason() const;
    SetupWait currentSetupWait() const;
    void setupFinished();
    void offerFirstImportAfterSetup();
    bool startCheckAfterSetup();
    void syncAndEjectAfterPrepare(const WorkResult &out);
    void startAutoSync(bool firstConnect);
    void dropRefusedAutoSync();
    void sessionChecked(const Attachment &live, const WorkResult &out);
    void openAppIfReady(const WorkResult &session);
    void showOfflineStaging();
    bool startPrepareIfReady();
    void refreshStaging();
    void artworkReady(bool pending, bool changed);
    void checkSession();
    void refreshBattery();
    void clearBattery();
    Result available(Operation operation) const;
    Rows browseStaging(const QString &view, const QVariantMap &query, QString *summary);
    Rows stagingView(const QString &view, const QVariantMap &query) const;

    QString m_guid;
    DeviceCallbacks m_callbacks;
    Paths m_paths;
    Settings m_settings;
    Settings m_plugJournal;
    const QString m_boot;
    std::shared_ptr<DeviceWork> m_work;
    std::shared_ptr<MediaWorkGate> m_mediaGate;
    std::unique_ptr<Worker> m_worker;
    std::unique_ptr<Worker> m_deviceProbeWorker;
    Disk m_disk;
    Attachment m_live;
    Attachment m_batteryPending;
    QTimer m_batteryTimer;
    DeviceState m_state = DeviceState::Disconnected;
    Rows m_tracks, m_playlists;
    uint m_summaryRemovals = 0;
    std::optional<OfflineStaging> m_offlineStaging;
    QByteArray m_stagingStamp;
    quint64 m_stagingVersion = 0;
    bool m_stagingInvalidated = false; // Pending repair until fresh rows or retirement.
    bool m_retiring = false;
    bool m_checkingStaging = false;
    bool m_refreshing = false, m_discoveryAvailable = true;
    bool m_stagingLoadEnabled = false, m_loadStaging = false, m_refreshScheduled = false;
    QVariantMap m_converting;
    double m_conversionProgress = -1;
    QString m_copying;
    QSet<QString> m_added;
    QQueue<QueuedJob> m_queue;
    std::optional<QueuedJob> m_pendingEject;
    Attachment m_ejectAttachment;
    QPointer<JobObject> m_ejectWaitsForLibrary;
    std::shared_ptr<std::atomic_bool> m_workCancel, m_stagingCancel, m_probeCancel;
    JobObject *m_job = nullptr;
    bool m_busy = false, m_waitForSeat = false, m_waitForGui = false;
    DeviceReadiness m_readiness;
    std::optional<core::DeviceDatabaseState> m_databaseState;
    DeviceProblems m_problems;
    void clearAttachmentProblems();
    QHash<QString, QString> m_problemJobs; // Skipped item path -> the job that skipped it.
    DeviceState m_beforeEject = DeviceState::Disconnected;
    bool m_autoSyncOnAttachment = false;
    bool m_checkingSession = false, m_seatReady = false, m_ejected = false;
    Progress m_progress;
    Attachment m_jobAttachment;
    bool m_syncRunning = false, m_ejectRunning = false;
    bool m_backupRunning = false, m_connectBackupStarted = false;
    std::optional<FirstSyncEstimate> m_firstSyncEstimate;
    std::optional<FirstImportEstimate> m_firstImportEstimate;
    FirstSyncDecision m_rememberedFirstSync = FirstSyncDecision::None;
    QHash<QString, bool> m_firstSyncRequests; // sender -> requested eject after sync
    void clearFirstSyncChoice();
    QDBusObjectPath requestSync(bool combined);
    QDBusObjectPath queueSync(FirstSyncDecision decision, bool combined);
    bool startConnectBackup();
    void resetBackupAttachment();
    void observeFirstSync(const WorkResult &out);
    Rows m_copyRows;
    QString m_removedTitle;
    QString m_undoToken;
};

} // namespace iput::daemon
