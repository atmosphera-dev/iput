// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "settings.h"
#include "clock.h"
#include "staging-watcher.h"
#include "first-sync.h"
#include "backup/backup.h"
#include "udisks-watcher.h"
#include "device/device_database.h"
#include "device/device_identity.h"
#include "device/scsi_sysinfo.h"
#include "files/stored_copy.h"
#include "history/play_history.h"
#include "device/new_ipod.h"
#include "staging/staging_folder.h"
#include "sync.h"

#include <QElapsedTimer>
#include <QThread>
#include <QDir>
#include <QDateTime>

class LogicTest;
class ClockTest;

namespace iput::daemon {

Q_NAMESPACE

class MediaWorkGate;
class DeviceQueueTest;

enum class BackgroundPhase {
    None,
    Mount,
    CopyBackup,
    VerifyBackup,
    ScanStaging,
    CheckDevice,
    PreparePlan,
    ScanLibrary,
    UpdateLibrary,
    WaitingMedia,
    ImportDevice,
    Eject,
    ReadDevice,
    StageMedia,
    ConvertMedia,
    UpdateStaging,
    PrepareSync,
    CopyDevice,
    EditDevice,
    PublishDevice,
    VerifyDevice,
    CleanDevice,
    RecordSync,
    ListBackupFiles,
    PublishBackup,
    CheckRestore,
    CopyRestore,
    CleanRestore,
    FinishRestore,
    ListLibraryFiles,
    IndexLibrary,
    PowerOffDevice,
    InspectBackupSource,
    FindBackupBase,
    CompareBackupBase,
    EstimateFirstSync,
    FixMetadata,
    SaveChanges,
    SaveToLibrary
};
Q_ENUM_NS(BackgroundPhase)

QString backgroundPhaseKey(BackgroundPhase phase);

struct CopyProgressSnapshot {
    QString copying;
    QSet<QString> added;
    QMap<QString, QVariantMap> rows;
    bool operator==(const CopyProgressSnapshot &) const = default;
};

struct Progress {
    QString current;
    uint done = 0, total = 0;
    quint64 bytes = 0, totalBytes = 0;
    double fraction = -1;
    QVariantMap converting;
    double conversion = -1;
    std::optional<CopyProgressSnapshot> copies;
    BackgroundPhase phase = BackgroundPhase::None;
    QString folderName;
    QVariantMap observedProperties;
    bool syncPublication = false;
    quint64 bytesRead = 0; // Actual payload reads so far in this phase, for timing logs.
    std::optional<core::BackupWork> backupLeft;
    double diskBytesPerSecond = 0; // As measured by this backup; 0 when not known yet.
};
Progress backupJobProgress(const core::BackupProgress &backup);
Progress stagingJobProgress(const core::ScanProgress &scan);
void applyCopyProgress(Progress &progress, const QString &path, CopyEvent event, QVariantMap row,
                       const QString &title);

QVariantMap trackRow(const QString &id, const core::TrackTags &tags, quint64 bytes,
                     quint64 duration, const QString &artwork = {});
QVariantMap libraryTrackRow(const core::LibraryItem &item, const QString &artwork = {},
                            const core::MediaProcess &process = {});
void setPreviewMedia(QVariantMap &row, const QString &path, const QString &deviceMount = {},
                     const core::MediaProcess &process = {});
Rows libraryFolderRows(const core::LibrarySnapshot &snapshot);
QVariantMap libraryFolderRow(const core::LibraryFolder &folder, uint count = 0);
Progress conversionProgress(Progress progress, QVariantMap item, double fraction);
Rows withConvertingTrack(Rows tracks, const QVariantMap &item);
Rows playlistRows(const QList<core::LibraryPlaylist> &lists,
                  const QMap<QString, QVariantMap> &tracks, const QDir &root, bool library);

// The staging view against the last-sync record, kept with a connected (plan) view so a
// presence change can show it without reading staging files again.
struct OfflineStaging {
    Rows tracks, playlists;
    uint adds = 0, updates = 0, removes = 0, summaryRemovals = 0;
};

struct WorkResult {
    Result result;
    QVariantMap properties;
    QVariantMap playlist;
    Rows tracks, playlists, folders, backups;
    ProblemUpdate problems;
    core::ItemOutcomes imports, stageSkips, saveSkips, librarySkips, syncSkips;
    bool mountedIdentity = false;
    std::optional<core::DeviceDatabaseState> databaseState;
    bool initialBackupSkipped = false;
    bool requiresRestore = false;
    bool recoveredStateCheckFailed = false;
    std::optional<bool> databaseReadable;
    bool importComplete = false;
    bool explicitPrepare = false;
    std::optional<EjectOutcome> ejectOutcome;
    bool sameMountAfterEject = false;
    qsizetype importedCount = 0, processedCount = 0;
    bool stagingChanged = false;
    bool stagingInvalidated = false;
    bool libraryChanged = false;
    bool libraryLinksChanged = false;
    bool playsChanged = false;
    std::optional<core::PlaySnapshot> playSnapshot;
    bool hasPlan() const { return problems.plan.has_value(); }
    bool initialBackupChecked = false;
    bool firstConnect = false;
    bool waitingForSetup = false;
    bool waitingForFirstImport = false;
    std::optional<FirstImportEstimate> firstImportEstimate;
    std::optional<FirstSyncEstimate> firstSyncEstimate;
    std::optional<FirstSyncDecision> rememberedFirstSync;
    bool needsPostSyncBackup = false;
    bool undoExpired = false;
    bool active = false;
    bool graphical = false;
    uint summaryRemovals = 0;
    std::optional<OfflineStaging> offlineStaging;
    QString undo;
    StagingMoves stagingMoves;
    std::optional<std::pair<QString, QString>> unstageUndoDisplay;
    QString publicationNotice;
    QStringList pendingLibraryScans;
    QStringList convertibleFolders;
    QMap<QString, QStringList> libraryObservedPaths;
    QByteArray stagingStamp;
    std::optional<QPair<QString, QString>> rememberedAlias;
};

// Paths of the items this device job skipped, matching the `path` of their problem rows.
QStringList skippedDevicePaths(const WorkResult &out);
QByteArray stagingStamp(const QString &root, const std::atomic_bool *cancel = nullptr);
// A scan that outlived its attachment describes staging against the last-sync record.
void useOfflineStaging(WorkResult &out);
bool recoveredDeviceChecksOut(const QString &mount);
bool libraryAvailabilityChanged(const Rows &cached, const QList<core::LibraryFolder> &folders);
// The given folders that are available in `now` and were not in `before`.
QStringList returnedFolders(const QStringList &folders, const Rows &before, const Rows &now);

enum class Operation {
    Prepare,
    Refresh,
    Stage,
    StagePaths,
    Unstage,
    CleanUp,
    Edit,
    GetPlaylist,
    SavePlaylist,
    Undo,
    Save,
    Sync,
    RenameIpod,
    SetClock,
    Eject,
    Backup,
    Restore,
    Backups,
    FinishSetup,
    CheckSession
};
inline const auto explicitPrepareArgument = QStringLiteral("mounted-only");
inline const auto fullPrepareArgument = QStringLiteral("retry-full-prepare");
// Problems rows for the items a Stage, Save or Sync job skipped; nothing for other operations.
std::optional<JobSkipUpdate> jobSkipUpdate(Operation operation, const WorkResult &out);
bool queuesBehindSync(Operation operation);
// For work whose songs all left staging while it waited.
Result songsGone();
Progress initialBackgroundProgress(Operation operation);
WorkResult checkDeviceSession(const Disk &disk, const Attachment &live, bool checkGui);

struct EditFields {
    core::StagedItemEdits edits;
    bool rememberArtistAlias = false;
};
std::optional<EditFields> parseEditFields(const QVariantMap &fields);

struct DeviceRequest {
    Operation operation;
    Disk disk;
    Attachment live;
    QJsonObject settings;
    QJsonObject appSettings;
    QStringList ids;
    QString argument;
    std::optional<EditFields> edit;
    std::optional<QStringList> libraryStagingRoots;
    std::function<bool()> beginSyncPublication;
    std::function<bool()> beginRestorePublication;
};

using IndexSavedFile = std::function<std::optional<core::LibraryItem>(
    const QString &, const QString &, const DeviceRequest &, QString *)>;

using Report = std::function<void(const Progress &)>;

// Import records are saved after this many tracks, and whenever the import ends.
inline constexpr uint importRecordBatch = 50;
// Kept free on the disk, for records, backups and other programs.
inline constexpr qint64 stagingReserveBytes = 256LL * 1024 * 1024;
// Whether a file fits beside the reserve. Unknown free space never rules a file out.
bool fitsInStaging(qint64 availableBytes, qint64 size);
// The result of an import that stopped because staging can't be written.
Result importStorageResult(const QString &staging);

class DeviceImportProgress {
public:
    DeviceImportProgress(uint total, quint64 totalBytes, Report report);
    // Starts a track; the previous one counts as done, however it ended.
    void next(const QString &title, quint64 bytes = 0);
    void copied(quint64 bytes); // Read from the iPod for the current track.
    void finish();

private:
    void endItem();
    void publish();
    uint m_total;
    bool m_started = false;
    quint64 m_itemBytes = 0, m_itemRead = 0;
    Progress m_progress;
    QElapsedTimer m_reported;
    Report m_report;
};
using Work = std::function<WorkResult(const std::atomic_bool &, const Report &)>;
using Done = std::function<void(WorkResult)>;

class Worker {
public:
    using ArtworkChanged = std::function<void(bool pending, bool changed)>;
    explicit Worker(std::shared_ptr<MediaWorkGate> gate = {}, ArtworkChanged artworkChanged = {});
    ~Worker();
    bool invoke(const std::function<bool()> &work);
    void submit(QObject *context, Work work, Done done, std::shared_ptr<std::atomic_bool> cancel,
                Report report = {});

private:
    std::shared_ptr<MediaWorkGate> m_mediaGate;
    ArtworkChanged m_artworkChanged;
    QThread m_thread;
    QObject *m_runner;
};

// Whether a backup may take media from what the import read during this connection.
enum class BackupMedia { ImportedCopies, DeviceOnly };

class DeviceWork {
public:
    DeviceWork(Paths paths, QString guid, core::LibraryReaders readers = {},
               IndexSavedFile indexSavedFile = {}, Settings::Flush stateFlush = {},
               QString clockProgram = QStringLiteral("pkexec"));
    WorkResult run(const DeviceRequest &request, const std::atomic_bool &cancel,
                   const Report &report);

private:
    friend class ::LogicTest;
    friend class ::ClockTest;
    friend class DeviceQueueTest;
    Result readScsiIdentity(const DeviceRequest &request, QString &identityError);
    Result prepare(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel,
                   const Report &report);
    Result finishSetup(const DeviceRequest &request, WorkResult &out,
                       const std::atomic_bool &cancel, const Report &report);
    Result local(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel,
                 const Report &report);
    Result reconcileStaging(const DeviceRequest &request, WorkResult &out,
                            const std::atomic_bool &cancel, const Report &report);
    Result stage(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel,
                 const Report &report);
    std::optional<QString> refreshLinkedArtwork(const core::LibraryItem &item,
                                                const QString &relative,
                                                const core::StageOptions &options,
                                                const std::atomic_bool &cancel, StagingMoves &moves,
                                                QString *error);
    // Converts staged videos again whose recipe (framing, cropped picture) has changed.
    Result refreshStaleConversions(const DeviceRequest &request, const std::atomic_bool &cancel,
                                   const Report &report);
    QVariantMap libraryConversionRow(const core::LibraryItem &item, const QString &title,
                                     const QString &relative, const std::atomic_bool &cancel,
                                     const QString &operation) const;
    Result rewrite(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel,
                   const Report &report);
    Result plan(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel,
                bool import, const QString &backup = {}, const Report &report = {},
                std::optional<core::DeviceCatalog> catalog = {}, FirstSyncReadSample read = {});
    Result planMountedDevice(const DeviceRequest &request, WorkResult &out,
                             const std::atomic_bool &cancel, bool import, const QString &backup,
                             const Report &report, std::optional<core::DeviceCatalog> catalog = {},
                             FirstSyncReadSample read = {});
    void observeMountedPlays(WorkResult &out,
                             core::PlayObservationMode mode = core::PlayObservationMode::Count);
    bool shouldObserveBeforeRestore() const;
    // Observe after the database write, before fallible cleanup, guards and flush.
    QString
    restoreWithPlays(WorkResult &out, const std::function<QString()> &restore,
                     const std::function<QString()> &finish = {},
                     core::PlayObservationMode mode = core::PlayObservationMode::RestoreBaseline);
    Result sync(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel,
                const Report &report);
    Result renameIpod(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel,
                      const Report &report);
    Result rememberIpodName(const QList<core::DatabasePlaylist> &playlists, WorkResult &out);
    Result setClock(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel);
    Result rememberClock(const core::IpodClockEvidence &evidence,
                         const core::IpodClockMemory &memory, WorkResult &out);
    void refreshClock(WorkResult &out);
    Result backupPublication(const DeviceRequest &request, const MountHandle &mount,
                             const std::atomic_bool &cancel, const Report &report, QString &id);
    Result preparePublicationIdentity(const DeviceRequest &request, const MountHandle &mount,
                                      const std::atomic_bool &cancel, const Report &report);
    // Keep the journal until rename's final verification succeeds.
    Result commitPublication(const DeviceRequest &request, const MountHandle &mount,
                             bool finish = true);
    Result finishPublication();
    Result verifyPublication(const DeviceRequest &request, const MountHandle &mount,
                             qsizetype count);
    Result backup(const DeviceRequest &request, const std::atomic_bool &cancel, bool initial,
                  QString *dest = nullptr, const core::ReportBackup &report = {},
                  BackupMedia media = BackupMedia::ImportedCopies);
    // `mount` stays bound to the checked mount for the whole backup.
    Result backupMount(const QString &mount, const DeviceRequest &request,
                       const std::atomic_bool &cancel, bool initial, QString *dest,
                       const core::ReportBackup &report, const core::FindStoredCopy &storedCopy);
    Result restore(const DeviceRequest &request, WorkResult &out, const std::atomic_bool &cancel,
                   const Report &report);
    // Tracks read from the iPod by the import, for as long as it stays connected and mounted.
    struct DeviceRead {
        core::MountedFileGeneration source;
        QByteArray sha256;
        QString staged;
        qint64 readAt = 0;
        std::optional<core::FileGeneration> stagedFile = {}; // The copy as the import left it.
    };
    struct AttachmentReads {
        std::weak_ptr<std::atomic_bool> live;
        quint64 mountId = 0;
        QHash<QString, DeviceRead> tracks; // By path on the iPod.
    };
    void rememberRead(const DeviceRequest &request, DeviceRead read);
    // Staged files that a backup may copy instead of reading the iPod again.
    core::FindStoredCopy storedDeviceCopies(const DeviceRequest &request) const;
    // Of the iPod's tracks, what the next backup can take from those files.
    quint64 storedCopyBytes(const DeviceRequest &request) const;
    Result fullBackup(const DeviceRequest &request, const std::atomic_bool &cancel,
                      const Report &report);
    Result requireSyncBackup(const DeviceRequest &request, WorkResult &out,
                             const std::atomic_bool &cancel, const Report &report);
    Result checkSyncBackup(const DeviceRequest &request, const std::atomic_bool &cancel,
                           const Report &report);
    void updateFirstSyncEstimate(const DeviceRequest &request, WorkResult &out,
                                 const Report &report) const;
    void rememberRate(const QString &key, double rate);
    Result beginRestore(const DeviceRequest &request, const std::atomic_bool &cancel,
                        core::BackupScope scope);
    Result captureBackupState(core::BackupState &snapshot) const;
    Result applyRestoreRecords(const std::optional<core::BackupState> &snapshot);
    Result resumeRestore(const DeviceRequest &request, WorkResult &out,
                         const std::atomic_bool &cancel, const Report &report);
    Result recoverPublication(const DeviceRequest &request, WorkResult &out,
                              const Report &report = {});
    Result cleanCreatedMedia(const DeviceRequest &request, const MountHandle &mount,
                             QString &notice, const Report &report = {});
    Result completeRestoreJournal(const DeviceRequest &request, const MountHandle &mount,
                                  const std::optional<core::BackupState> &snapshot, WorkResult &out,
                                  const Report &report);
    Result ensureStaging(const DeviceRequest &request);
    struct StagingScan {
        core::StagingSnapshot tracks;
        core::StagingCoverage coverage;
        std::optional<QList<core::LibraryPlaylist>> playlists;
        QString playlistError;
        QSet<QString> uncertainPlaylists;
    };
    std::optional<StagingScan>
    scanStaging(WorkResult &out, QString &error, const Report &report = {},
                bool requireReadablePlaylists = false, const core::MediaProcess &process = {},
                const QSet<qint64> &dedupSizes = {}, const QSet<QString> &ownCopies = {});
    Result readStaging(WorkResult &out, const StagingScan &scan,
                       const core::MediaProcess &process = {});
    Result checkMount(const DeviceRequest &request, bool checkSeat = false) const;
    // Tests have no block device; empty checks the real one.
    std::function<Result(const DeviceRequest &)> m_mountCheck;
    std::function<qint64()> m_stagingAvailable; // Tests only; empty asks the filesystem.
    AttachmentReads m_reads;

    Paths m_paths;
    core::LibraryReaders m_libraryReaders;
    IndexSavedFile m_indexSavedFile;
    QString m_guid;
    Settings m_state;
    std::unique_ptr<core::StagingFolder> m_staging;
    StagingWatcher m_stagingWatcher;
    QByteArray m_raw;
    std::function<core::SysInfoReadResult(const QString &)> m_readSysInfoExtended =
        core::readSysInfoExtended;
    QString m_mount;
    QString m_clockProgram;
    std::function<core::IpodClockEvidence(const QString &)> m_clockRead = [](const QString &mount) {
        return core::readIpodClockEvidence(mount);
    };
    quint64 m_mountId = 0;
    std::weak_ptr<std::atomic_bool> m_failedRecoveryAttachment;
    QString m_verifiedInitial;
    core::BackupSizes m_backupSizes;
    core::DeviceIdentity m_identity;
    core::SyncPlan m_plan;
    core::LastSyncRecord m_previous;
    core::StagingSnapshot m_snapshot;
    core::TypedFolderMounts m_observedMounts;
    QMap<quint64, core::DatabaseTrack> m_tracks;
    QMap<quint64, core::DatabasePlaylist> m_devicePlaylists;
    StagedPlaylists m_playlists;
    QSet<QString> m_uncertainPlaylists;
};

struct LibraryBrowseCache {
    Rows folders, tracks, playlists;
};
WorkResult refreshLibrary(const Paths &paths, const QJsonObject &settings, bool scan,
                          const std::atomic_bool &cancel, const Report &report,
                          const QString &onlyFolder = {}, core::LibraryReaders readers = {},
                          const QStringList &stagingRoots = {},
                          const core::LibraryWrite &write = {}, bool reconcile = false,
                          const LibraryBrowseCache *cached = nullptr,
                          const QStringList &verifyRoots = {});
core::LibraryFolderKinds configuredLibraryFolders(const QJsonObject &settings);
enum class LibraryFileAction { Remove, Restore, Trash, UndoTrash };
struct LibraryMetadataRequest {
    QString scope, editId;
    QStringList ids;
    QVariantMap context, fields;
};
WorkResult runLibraryMetadataAction(const Paths &paths, const QJsonObject &settings,
                                    const core::LibraryReaders &readers, const QStringList &staging,
                                    const LibraryMetadataRequest &request,
                                    const std::atomic_bool &cancel, const Report &report);
WorkResult runLibraryFileAction(const Paths &paths, const QJsonObject &settings,
                                const core::LibraryReaders &readers, const QStringList &staging,
                                LibraryFileAction action, QStringList items,
                                const std::atomic_bool &cancel, const Report &report,
                                Settings::Flush journalFlush = {},
                                const QString &expectedPath = {});
WorkResult reconcileLibraryFolderRemoval(const Paths &paths, const QString &folder,
                                         const std::atomic_bool &cancel, const Report &report,
                                         const QJsonObject &settings = {},
                                         const QStringList &stagingRoots = {});
// A folder ID (an absolute directory path in or equal to a library folder) stands for the indexed
// supported files below it, in path order, with its playlists when `playlists` is set; other IDs
// are kept. A folder that holds none of them expands to nothing.
QStringList expandLibraryDirectories(const core::LibrarySnapshot &snapshot, const QStringList &ids,
                                     bool playlists);
// Whether `id` names a folder in or equal to a library folder rather than an indexed file.
QString registeredLibraryDirectory(const core::LibrarySnapshot &snapshot, const QString &requested);
bool isLibraryDirectoryId(const core::LibrarySnapshot &snapshot, const QString &id);
std::optional<QList<core::LibraryItem>> resolveStageItems(const QList<core::LibraryItem> &items,
                                                          const QStringList &ids, bool paths);
bool validStagePaths(const QStringList &paths);
struct StageSelection {
    QList<core::LibraryItem> items;
    StagedPlaylists playlists; // library playlist path -> name and ordered library item IDs
    QSet<QString> incompletePlaylists;
};
std::optional<StageSelection> resolveStageSelection(const core::LibrarySnapshot &snapshot,
                                                    const QStringList &ids, bool paths,
                                                    core::ItemOutcomes *outcomes = nullptr);
QString linkedStagingPath(const QJsonObject &link, const QByteArray &fingerprint);

// Whether a staged derived copy still matches what its source converts to now.
// Record: made before recipes were kept, and the same as it would be now.
enum class StagedRecipeState { Current, Record, Stale };
StagedRecipeState stagedRecipeState(const QString &recorded, const core::DerivedRecipes &now);
bool validBackupId(const QString &id);
Result restoreJournalRemovalResult(const DurableSaveResult &saved, const QString &stateFile);
bool hasVerifiedInitialBackup(const QString &id, const QString &verifiedId);
bool initialImportAccounted(qsizetype candidates, qsizetype imported, qsizetype skipped);
Result initialBackupGate(const QString &root, const QString &id, QString &verifiedId,
                         core::BackupSizes &sizes, bool reverify, const std::atomic_bool &cancel,
                         const core::ReportBackup &report = {});
QString deviceFolderName(const QString &name, const QString &guid);
Result cancelled();

} // namespace iput::daemon
