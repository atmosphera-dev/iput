// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/sync_types.h"
#include "device/plug_action.h"
#include "history/play_history.h"

#include <QJsonValue>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QVariantMap>
#include <optional>

namespace iput::daemon {

using Rows = QList<QVariantMap>;

struct Result {
    QString code;
    QString message;
    uint skippedCount = 0;
    bool ok() const { return code.isEmpty(); }
};

inline constexpr qsizetype pendingJobsPerDevice = 8;
Result queuedDeviceAdmission(qsizetype queued);

// Library work runs one task at a time, in request order.
enum class LibraryTaskKind { Scan, SetFolder, RemoveFolder, FolderSettings, Job };
struct LibraryTaskKey {
    LibraryTaskKind kind;
    QString folder; // Empty for a scan of every folder and for item jobs.
};
struct LibraryQueueDecision {
    std::optional<qsizetype> join; // Index of the queued task that absorbs the request.
    bool cancelRunning = false;
};
// Tags Library problem rows with the job that skipped each path (`jobs`: path -> job path),
// and forgets paths that are no longer problems.
Rows withProblemJobs(Rows rows, QHash<QString, QString> &jobs);
LibraryQueueDecision libraryQueueDecision(const QList<LibraryTaskKey> &queued,
                                          const std::optional<LibraryTaskKey> &running,
                                          const LibraryTaskKey &next);
QJsonValue mergePatch(QJsonValue target, const QJsonValue &patch);
bool revisionMatches(const QString &expected, const QString &actual);
QVariantMap changedProperties(const QVariantMap &before, const QVariantMap &after);
bool validGuid(const QString &guid);
QString recognizeIpod(const QVariantMap &drive, const QList<QByteArray> &links);
enum class IdentitySource { Scsi, DeviceFiles };
struct DeviceRule {
    QString vendor, product, serial;
    IdentitySource source = IdentitySource::Scsi;
};
struct RecognizedDevice {
    IdentitySource source;
    QString guid; // Empty for configured devices that still need probing.
};
std::optional<DeviceRule> parseDeviceRule(const QString &text);
QList<DeviceRule> loadDeviceRules(const QString &directory);
std::optional<RecognizedDevice> recognizeDevice(const QVariantMap &drive,
                                                const QList<QByteArray> &links,
                                                const QList<DeviceRule> &rules);
QString decodePath(QByteArray bytes);
bool isBlockingProblem(core::SyncProblemKind kind);
bool isBlockingProblem(const QString &code);
QString problemCode(core::SyncProblemKind kind);
Rows problemRows(const core::SyncPlan &plan, bool hasIdentity);

enum class ProblemJob { Prepare, Sync, Restore, Backup };
struct JobProblemUpdate {
    ProblemJob job;
    Rows rows;
};
struct JobSkipUpdate {
    QString code;
    Rows rows; // Empty clears that operation's earlier skips.
};
struct ProblemUpdate {
    // Disengaged means uncomputed; an engaged, empty list clears that category.
    std::optional<Rows> plan, staging, imports;
    std::optional<JobProblemUpdate> failure;
    std::optional<Rows> stateRecovery;
    // Items a Stage, Save or Sync job skipped, by code; they last until that operation runs again.
    std::optional<JobSkipUpdate> jobSkips;
};
struct DeviceProblems {
    Rows plan, staging, imports;
    QMap<QString, Rows> jobSkips;
    QMap<ProblemJob, Rows> failures;
    Rows stateRecovery;
    Rows rows() const;
};
void mergeDeviceProblems(DeviceProblems &current, const ProblemUpdate &update);

core::PlugBehavior plannedPlugBehavior(core::PlugAction action, bool graphical,
                                       const Rows &problems, bool firstConnect);
bool shouldOpenAppImmediately(core::PlugAction action, bool graphical, bool alreadyOpenedForAttach);
// A sync started with eject-after (the plug action chain or SyncAndEject) ejects only when it
// succeeded on the current attachment without cancellation and no eject is already queued.
bool ejectsAfterSync(bool ejectRequested, bool cancelRequested, bool succeeded, bool current);

enum class JobState { Queued, Running, Done, Failed, Cancelled };
bool canTransition(JobState from, JobState to);
QString jobStateName(JobState state);

enum class DeviceState {
    Disconnected,
    Connected,
    FirstConnect,
    Ready,
    Syncing,
    Ejecting,
    SafeToUnplug,
    Problem
};
enum class DeviceEvent {
    Attach,
    Detach,
    FirstConnect,
    Prepared,
    Sync,
    Eject,
    Safe,
    PoweredOff,
    Fail
};
DeviceState deviceTransition(DeviceState current, DeviceEvent event);
QString deviceStateName(DeviceState state);

struct DeviceActions {
    bool canSync;
    bool canEject;
    bool canBackup = false;
    bool canRestore = false;
    bool canPrepare = false;
    QString recoveryAction;
    bool canStopSync = false;
};
struct DeviceReadiness {
    bool mountedIdentity = false;
    bool backupVerified = false;
    bool importComplete = false;
    bool databaseReadable = false;
    bool needsSetup = false;
    bool requiresRestore = false;
    bool recoveredStateCheckFailed = false;
    bool firstSyncPlan = false;
    bool initialBackupSkipped = false;
    bool newIpod = false;
    bool waitingForSetup = false;
    bool waitingForFirstImport = false;
    bool setupCheckRefused = false;
    // The automatic sync of this connection still has to start; whether it is a first connection.
    std::optional<bool> autoSyncRefused = {};
};
bool waitForSetupBeforeImport(const QJsonObject &settings);
// What comes after waiting for setup, by the setting as it is now. A Prepare started before
// Finish still answers for the older setting.
enum class SetupWait { None, Setup, Question, Check };
SetupWait setupWait(bool waiting, bool setupCompleted, bool hasImportEstimate);
QString setupFinishBlockedReason(bool attached, bool databaseKnown, bool busy, bool newIpod);
enum class PrepareMode { Unavailable, Resume, Full };
PrepareMode prepareMode(DeviceState state, bool attached, bool mountedIdentity, bool busy);
bool hasUnreadableStagingItems(const QList<QVariantMap> &problems);
DeviceActions deviceActions(DeviceState state, bool attached, const DeviceReadiness &readiness,
                            bool busy, bool cancellableSync, const DeviceProblems &problems = {},
                            bool ejectBlocked = false);

enum class IdleDecision { Wait, Grace, Confirm, Exit };
IdleDecision idleDecision(bool attached, bool hasActiveJobs, bool hasPendingCalls, bool discovering,
                          bool graceElapsed, bool confirmed);

bool validView(const QString &view, bool library);
bool validCleanupRequest(const QString &scope, const QStringList &ids);
std::optional<QStringList> cleanupSelection(const Rows &tracks, const Rows &playlists,
                                            const QString &scope, const QStringList &ids);
// What a job did to the files that were in staging when it started: their old ID to their new one,
// empty for a file that left. A name that was freed can belong to another file afterwards.
using StagingMoves = QMap<QString, QString>;
void recordMove(StagingMoves &moves, const QString &from, const QString &to);
// Takes back the removal of files that an undo restored.
void forgetRestored(StagingMoves &moves, const QStringList &restored);
// The same files after the moves, without those that left.
QStringList followMoves(const QStringList &ids, const StagingMoves &moves);
bool validQuery(const QVariantMap &query, bool library = false);
QStringList sortOrders();
Rows withPlayStats(Rows rows, const core::PlaySnapshot &snapshot, const QString &guid = {});
void sortItemRows(Rows &rows, const QString &view, const QString &sort, bool library);
bool validItemRequest(const QString &view, const QVariantMap &query, bool library, bool browse);
QString queryDeviceGuid(const QVariant &device);
Rows withLibraryTarget(Rows rows, const Rows &staged, const QString &deviceName);
Rows withSyncRows(Rows rows, const QString &copying, const QSet<QString> &added);
QString stagingGroupState(const Rows &members, const QString &fallback);
bool playableStagingTrack(const core::StagingItem &track);
// What a staged track is compared with: the connected plan, or the last-sync record offline.
struct StagingTrackTarget {
    bool add = false, update = false, unchanged = false;
};
QString stagingTrackState(bool protectedTrack, bool eligible, const StagingTrackTarget &target,
                          bool imported);
bool stagingTrackSynced(bool protectedTrack, bool eligible, const StagingTrackTarget &target);
Rows itemView(const Rows &tracks, const Rows &playlists, const Rows &folders, const QString &view,
              const QVariantMap &query, bool library = false, QStringList *fixIds = nullptr);
// True when `path` lies below directory `dir` (not `dir` itself).
bool insideDirectory(const QString &dir, const QString &path);
bool directoryObservationCurrent(bool observed, bool newWatches, bool dirty, bool needsScan);
// Natural, case-insensitive name order ("Track 2" before "track 10").
bool naturalLess(const QString &a, const QString &b);
// The Folders & Files view. Without `path` its rows are the library folders; otherwise the
// subfolders of `path` (with counts by type, size and needs-fix count of the files inside them),
// then its indexed files of every type, each group in natural name order. A path outside every
// library folder has no rows.
Rows directoryView(const Rows &tracks, const Rows &playlists, const Rows &folders,
                   const QString &path);
std::optional<QStringList> libraryFixSelection(const Rows &tracks, const Rows &playlists,
                                               const Rows &folders, const QString &scope,
                                               const QStringList &ids, QVariantMap context);

} // namespace iput::daemon
