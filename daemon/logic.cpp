// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic.h"
#include "device/device_failure.h"
#include "presentation.h"
#include "iput-dbus-contract.h"
#include "io/bounded-read.h"
#include "library/library_policy.h"

#include <QCollator>
#include <QDBusObjectPath>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>
#include <limits>

namespace iput::daemon {
using namespace Qt::StringLiterals;

Result queuedDeviceAdmission(qsizetype queued) {
    if (queued >= pendingJobsPerDevice)
        return {u"Busy"_s, u"This iPod's job queue is full"_s};
    return {};
}

namespace {
bool touchesFolder(const LibraryTaskKey &task, const QString &folder) {
    if (task.kind == LibraryTaskKind::Job)
        return false;
    if (task.kind == LibraryTaskKind::FolderSettings)
        return true; // May add, remove or reorder any folder.
    return task.folder == folder || (task.kind == LibraryTaskKind::Scan && task.folder.isEmpty());
}
} // namespace

Rows withProblemJobs(Rows rows, QHash<QString, QString> &jobs) {
    QSet<QString> listed;
    for (auto &row : rows) {
        const auto path = row.value(u"path"_s).toString();
        listed.insert(path);
        if (const auto job = jobs.value(path); !job.isEmpty())
            row.insert(u"job"_s, job);
    }
    jobs.removeIf([&](const auto &entry) { return !listed.contains(entry.key()); });
    return rows;
}

LibraryQueueDecision libraryQueueDecision(const QList<LibraryTaskKey> &queued,
                                          const std::optional<LibraryTaskKey> &running,
                                          const LibraryTaskKey &next) {
    LibraryQueueDecision decision;
    if (next.kind == LibraryTaskKind::SetFolder && running &&
        (running->kind == LibraryTaskKind::Scan || running->kind == LibraryTaskKind::SetFolder) &&
        running->folder == next.folder)
        decision.cancelRunning = true;
    if (next.kind != LibraryTaskKind::Scan && next.kind != LibraryTaskKind::SetFolder)
        return decision;
    // Only the latest queued task for the same folder may absorb the request,
    // so a later request never runs before an earlier one it follows.
    for (auto index = queued.size() - 1; index >= 0; --index) {
        const auto &task = queued.at(index);
        if (next.kind == LibraryTaskKind::Scan && next.folder.isEmpty()) {
            if (task.kind == LibraryTaskKind::Scan && task.folder.isEmpty())
                decision.join = index;
            if (task.kind != LibraryTaskKind::Job)
                break;
            continue;
        }
        if (!touchesFolder(task, next.folder))
            continue;
        const bool scanCovered =
            next.kind == LibraryTaskKind::Scan &&
            (task.kind == LibraryTaskKind::Scan || task.kind == LibraryTaskKind::SetFolder);
        if (scanCovered || task.kind == next.kind)
            decision.join = index;
        break;
    }
    return decision;
}

QJsonValue mergePatch(QJsonValue target, const QJsonValue &patch) {
    if (!patch.isObject())
        return patch;
    auto result = target.toObject();
    const auto changes = patch.toObject();
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        if (it.value().isNull())
            result.remove(it.key());
        else
            result.insert(it.key(), mergePatch(result.value(it.key()), it.value()));
    }
    return result;
}

bool revisionMatches(const QString &expected, const QString &actual) {
    return !actual.isEmpty() && expected == actual;
}

QVariantMap changedProperties(const QVariantMap &before, const QVariantMap &after) {
    QVariantMap changed;
    for (auto it = after.cbegin(); it != after.cend(); ++it) {
        if (before.value(it.key()) != it.value())
            changed.insert(it.key(), it.value());
    }
    return changed;
}

bool validGuid(const QString &guid) {
    static const QRegularExpression valid(u"\\A[0-9A-F]{16}\\z"_s);
    return valid.match(guid).hasMatch() && guid != u"0000000000000000"_s;
}

QString decodePath(QByteArray bytes) {
    if (bytes.endsWith('\0'))
        bytes.chop(1);
    return bytes.contains('\0') ? QString() : QFile::decodeName(bytes);
}

QString recognizeIpod(const QVariantMap &drive, const QList<QByteArray> &links) {
    // Drive.Vendor/Model are descriptive strings, not numeric USB IDs.
    if (drive.value(u"ConnectionBus"_s).toString() != u"usb"_s ||
        drive.value(u"UsbVendor"_s).toString() != u"05ac"_s ||
        drive.value(u"UsbProduct"_s).toString() != u"1261"_s)
        return {};
    static const QRegularExpression byId(
        u"\\A/dev/disk/by-id/usb-Apple_iPod_([0-9a-fA-F]{16})(?:-[0-9]+:[0-9]+)?\\z"_s);
    QString guid;
    for (const auto &link : links) {
        const auto match = byId.match(decodePath(link));
        if (!match.hasMatch())
            continue;
        const auto candidate = match.captured(1).toUpper();
        if (!validGuid(candidate) || (!guid.isEmpty() && candidate != guid))
            return {};
        guid = candidate;
    }
    const auto serial = drive.value(u"Serial"_s).toString().toUpper();
    return !serial.isEmpty() && serial != guid ? QString() : guid;
}

std::optional<DeviceRule> parseDeviceRule(const QString &text) {
    QMap<QString, QString> fields;
    for (const auto &raw : text.split(u'\n')) {
        const auto line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(u'#'))
            continue;
        const auto eq = line.indexOf(u'=');
        if (eq < 1)
            return std::nullopt;
        const auto key = line.left(eq).trimmed();
        const auto value = line.mid(eq + 1).trimmed();
        if ((key != u"vendor" && key != u"product" && key != u"serial" && key != u"identity") ||
            fields.contains(key) || value.isEmpty() || value.contains(u'\0'))
            return std::nullopt;
        fields.insert(key, value);
    }
    static const QRegularExpression id(u"\\A[0-9A-Fa-f]{4}\\z"_s);
    const auto vendor = fields.value(u"vendor"_s);
    const auto product = fields.value(u"product"_s);
    const auto identity = fields.value(u"identity"_s, u"scsi"_s);
    if (!id.match(vendor).hasMatch() || !id.match(product).hasMatch() ||
        (identity != u"scsi" && identity != u"device-files"))
        return std::nullopt;
    return DeviceRule{vendor.toLower(), product.toLower(), fields.value(u"serial"_s),
                      identity == u"scsi" ? IdentitySource::Scsi : IdentitySource::DeviceFiles};
}

QList<DeviceRule> loadDeviceRules(const QString &directory) {
    QList<DeviceRule> result;
    for (const auto &info :
         QDir(directory).entryInfoList({u"*.conf"_s}, QDir::Files | QDir::NoSymLinks)) {
        const auto input = core::readBounded(info.filePath(), core::InputBudget::deviceRule);
        if (input) {
            const auto rule = parseDeviceRule(QString::fromUtf8(input.bytes));
            if (rule) {
                result.append(*rule);
                continue;
            }
        }
        qWarning().noquote() << "Ignoring invalid device drop-in:" << info.filePath();
    }
    return result;
}

std::optional<RecognizedDevice> recognizeDevice(const QVariantMap &drive,
                                                const QList<QByteArray> &links,
                                                const QList<DeviceRule> &rules) {
    if (drive.value(u"ConnectionBus"_s).toString() != u"usb")
        return std::nullopt;
    const auto vendor = drive.value(u"UsbVendor"_s).toString().toLower();
    const auto product = drive.value(u"UsbProduct"_s).toString().toLower();
    if (vendor == u"05ac" && product == u"1261") {
        const auto guid = recognizeIpod(drive, links);
        return guid.isEmpty() ? std::nullopt
                              : std::optional{RecognizedDevice{IdentitySource::Scsi, guid}};
    }
    const auto serial = drive.value(u"UsbSerial"_s).toString();
    std::optional<IdentitySource> source;
    for (const auto &rule : rules) {
        if (rule.vendor != vendor || rule.product != product ||
            (!rule.serial.isEmpty() && rule.serial != serial))
            continue;
        if (source && *source != rule.source)
            return std::nullopt;
        source = rule.source;
    }
    return source ? std::optional{RecognizedDevice{*source, {}}} : std::nullopt;
}

bool isBlockingProblem(core::SyncProblemKind kind) {
    return kind == core::SyncProblemKind::NotEnoughDeviceSpace;
}

bool isBlockingProblem(const QString &code) {
    using enum core::SyncProblemKind;
    if (code == u"DeviceIdentityMissing"_s ||
        code == core::deviceFailureKey(core::DeviceFailure::IdentityUnavailable) ||
        code == core::deviceFailureKey(core::DeviceFailure::VolumeCorrupt) ||
        code == core::deviceFailureKey(core::DeviceFailure::VolumeWrongFormat))
        return true;
    for (const auto kind : {MissingStagingFile, MissingDeviceTrack, MissingDeviceFile,
                            NeedsConversion, NotEnoughDeviceSpace, FileTooLarge}) {
        if (code == problemCode(kind))
            return isBlockingProblem(kind);
    }
    return false;
}

QString problemCode(core::SyncProblemKind kind) {
    using enum core::SyncProblemKind;
    switch (kind) {
    case MissingStagingFile:
        return u"MissingStagingFile"_s;
    case MissingDeviceTrack:
        return u"MissingDeviceTrack"_s;
    case MissingDeviceFile:
        return u"MissingDeviceFile"_s;
    case NeedsConversion:
        return u"NeedsConversion"_s;
    case NotEnoughDeviceSpace:
        return u"NotEnoughDeviceSpace"_s;
    case UncertainStagingPath:
        return u"UncertainStagingPath"_s;
    case FileTooLarge:
        return u"FileTooLarge"_s;
    }
    return {};
}

Rows problemRows(const core::SyncPlan &plan, bool hasIdentity) {
    QMap<QString, QVariantMap> grouped;
    for (const auto &problem : plan.problems) {
        if (problem.kind == core::SyncProblemKind::UncertainStagingPath)
            continue; // Staging scan owns these rows, even in jobs without a plan.
        const auto code = problemCode(problem.kind);
        auto &row = grouped[code];
        row[u"code"_s] = code;
        row[u"count"_s] = row.value(u"count"_s).toUInt() + 1;
        auto items = row.value(u"items"_s).toStringList();
        if (!problem.path.isEmpty() && !problem.path.startsWith(u'/'))
            items.append(problem.path);
        row[u"items"_s] = items;
        if (!row.contains(u"detail"_s) || !problem.detail.isEmpty())
            row[u"detail"_s] = deviceReasonText(problem.detail);
    }
    if (!hasIdentity) {
        const auto code = u"DeviceIdentityMissing"_s;
        grouped[code] = {{u"code"_s, code},
                         {u"count"_s, 1u},
                         {u"items"_s, QStringList{}},
                         {u"detail"_s, deviceReason(core::DeviceFailure::IdentityUnavailable)}};
    }
    return grouped.values();
}

Rows DeviceProblems::rows() const {
    Rows result = plan;
    result.append(staging);
    for (const auto &skips : jobSkips)
        result.append(skips);
    result.append(imports);
    result.append(stateRecovery);
    for (const auto &rows : failures)
        result.append(rows);
    return result;
}

void mergeDeviceProblems(DeviceProblems &current, const ProblemUpdate &update) {
    if (update.plan)
        current.plan = *update.plan;
    if (update.staging)
        current.staging = *update.staging;
    if (update.jobSkips) {
        if (update.jobSkips->rows.isEmpty())
            current.jobSkips.remove(update.jobSkips->code);
        else
            current.jobSkips.insert(update.jobSkips->code, update.jobSkips->rows);
    }
    if (update.imports)
        current.imports = *update.imports;
    if (update.stateRecovery)
        current.stateRecovery = *update.stateRecovery;
    if (update.failure) {
        const auto &[job, rows] = *update.failure;
        if (rows.isEmpty())
            current.failures.remove(job);
        else
            current.failures.insert(job, rows);
    }
}

core::PlugBehavior plannedPlugBehavior(core::PlugAction action, bool graphical,
                                       const Rows &problems, bool firstConnect) {
    const bool blocked = std::any_of(problems.cbegin(), problems.cend(), [](const auto &problem) {
        return isBlockingProblem(problem.value(u"code"_s).toString());
    });
    return core::decidePlugBehavior(action, graphical, blocked, firstConnect);
}

bool shouldOpenAppImmediately(core::PlugAction action, bool graphical,
                              bool alreadyOpenedForAttach) {
    return action == core::PlugAction::OpenIPut && graphical && !alreadyOpenedForAttach;
}

bool ejectsAfterSync(bool ejectRequested, bool cancelRequested, bool succeeded, bool current) {
    return ejectRequested && !cancelRequested && succeeded && current;
}

bool canTransition(JobState from, JobState to) {
    using enum JobState;
    return (from == Queued && (to == Running || to == Cancelled || to == Failed)) ||
           (from == Running && (to == Done || to == Failed || to == Cancelled));
}

QString jobStateName(JobState state) {
    using enum JobState;
    switch (state) {
    case Queued:
        return u"queued"_s;
    case Running:
        return u"running"_s;
    case Done:
        return u"done"_s;
    case Failed:
        return u"failed"_s;
    case Cancelled:
        return u"cancelled"_s;
    }
    return {};
}

DeviceState deviceTransition(DeviceState current, DeviceEvent event) {
    using S = DeviceState;
    using E = DeviceEvent;
    if (event == E::Detach)
        return S::Disconnected;
    if (event == E::Attach)
        return S::Connected;
    if (event == E::PoweredOff && current == S::Disconnected)
        return S::SafeToUnplug;
    if (current == S::Disconnected)
        return current;
    switch (event) {
    case E::FirstConnect:
        return S::FirstConnect;
    case E::Prepared:
        return S::Ready;
    case E::Sync:
        return S::Syncing;
    case E::Eject:
        return S::Ejecting;
    case E::Safe:
        return current == S::Ejecting ? S::SafeToUnplug : current;
    case E::Fail:
        return S::Problem;
    default:
        return current;
    }
}

QString deviceStateName(DeviceState state) {
    using enum DeviceState;
    switch (state) {
    case Disconnected:
        return u"disconnected"_s;
    case Connected:
        return u"connected"_s;
    case FirstConnect:
        return u"first-connect"_s;
    case Ready:
        return u"ready"_s;
    case Syncing:
        return u"syncing"_s;
    case Ejecting:
        return u"ejecting"_s;
    case SafeToUnplug:
        return u"safe-to-unplug"_s;
    case Problem:
        return u"problem"_s;
    }
    return {};
}

PrepareMode prepareMode(DeviceState state, bool attached, bool mountedIdentity, bool busy) {
    if (!attached || busy || (state != DeviceState::Ready && state != DeviceState::Problem))
        return PrepareMode::Unavailable;
    if (mountedIdentity)
        return PrepareMode::Resume;
    return state == DeviceState::Problem ? PrepareMode::Full : PrepareMode::Unavailable;
}

bool hasUnreadableStagingItems(const QList<QVariantMap> &problems) {
    return std::any_of(problems.cbegin(), problems.cend(), [](const auto &problem) {
        const auto code = problem.value(u"code"_s).toString();
        return code == u"UnreadableStagingItem"_s ||
               code == problemCode(core::SyncProblemKind::UncertainStagingPath);
    });
}

bool waitForSetupBeforeImport(const QJsonObject &settings) {
    return !settings.value(QStringLiteral("setupCompleted")).toBool();
}

SetupWait setupWait(bool waiting, bool setupCompleted, bool hasImportEstimate) {
    if (!waiting)
        return SetupWait::None;
    if (!setupCompleted)
        return SetupWait::Setup;
    return hasImportEstimate ? SetupWait::Question : SetupWait::Check;
}

QString setupFinishBlockedReason(bool attached, bool databaseKnown, bool busy, bool newIpod) {
    if (!attached)
        return {};
    if (!databaseKnown)
        return busy ? u"iPut is still checking this iPod. This takes a few seconds."_s
                    : u"iPut couldn't check this iPod yet. See the message above."_s;
    return newIpod && busy ? u"iPut is still checking this iPod. This takes a few seconds."_s
                           : QString();
}

DeviceActions deviceActions(DeviceState state, bool attached, const DeviceReadiness &facts,
                            bool busy, bool cancellableSync, const DeviceProblems &problems,
                            bool ejectBlocked) {
    using S = DeviceState;
    if (!attached || state == S::Disconnected || state == S::SafeToUnplug || state == S::Ejecting)
        return {false, false};
    if (state == S::Syncing)
        return {
            .canSync = false, .canEject = !ejectBlocked, .canStopSync = busy && cancellableSync};
    if (facts.waitingForSetup) {
        // Setup is done, but its check could not start. Nothing else may come to start it.
        const bool retry =
            !facts.needsSetup && facts.setupCheckRefused &&
            prepareMode(state, attached, facts.mountedIdentity, busy) != PrepareMode::Unavailable;
        return {.canSync = false,
                .canEject = !ejectBlocked,
                .canPrepare = retry,
                .recoveryAction = retry ? u"retry-prepare"_s : QString()};
    }
    if (facts.waitingForFirstImport)
        return {.canSync = !busy && !facts.needsSetup, .canEject = !ejectBlocked};
    const bool mounted = !busy && facts.mountedIdentity;
    const bool recoveryState = state == S::Ready || state == S::Problem;
    const auto prepare = prepareMode(state, attached, facts.mountedIdentity, busy);
    const bool recovered = !problems.stateRecovery.isEmpty();
    QString recovery;
    if (recovered && !facts.recoveredStateCheckFailed) {
        recovery = u"retry-prepare"_s;
    } else if (mounted && recoveryState &&
               (facts.requiresRestore || facts.recoveredStateCheckFailed)) {
        recovery = u"restore"_s;
    } else if (prepare == PrepareMode::Full) {
        recovery = u"retry-prepare"_s;
    } else if (prepare == PrepareMode::Resume && !facts.newIpod) {
        if (!facts.databaseReadable && facts.backupVerified)
            recovery = u"restore"_s;
        else if ((!facts.backupVerified && !facts.firstSyncPlan) || !facts.importComplete ||
                 !problems.imports.isEmpty() || hasUnreadableStagingItems(problems.staging))
            recovery = u"retry-prepare"_s;
    }
    return {mounted &&
                (facts.backupVerified || facts.firstSyncPlan || facts.initialBackupSkipped) &&
                facts.importComplete && facts.databaseReadable && recoveryState &&
                !facts.needsSetup && !facts.requiresRestore && !recovered,
            !ejectBlocked,
            mounted && !facts.newIpod,
            mounted && (!recovered || facts.recoveredStateCheckFailed),
            prepare != PrepareMode::Unavailable,
            recovery};
}

IdleDecision idleDecision(bool attached, bool hasActiveJobs, bool hasPendingCalls, bool discovering,
                          bool graceElapsed, bool confirmed) {
    if (attached || hasActiveJobs || hasPendingCalls || discovering)
        return IdleDecision::Wait;
    if (!graceElapsed)
        return IdleDecision::Grace;
    return confirmed ? IdleDecision::Exit : IdleDecision::Confirm;
}

void recordMove(StagingMoves &moves, const QString &from, const QString &to) {
    if (from == to)
        return;
    for (auto &now : moves) {
        if (now == from) { // Moved before in this job.
            now = to;
            return;
        }
    }
    if (!moves.contains(from)) // Otherwise a new file under a name that was freed.
        moves.insert(from, to);
}

void forgetRestored(StagingMoves &moves, const QStringList &restored) {
    moves.removeIf(
        [&](const auto &move) { return move.value().isEmpty() && restored.contains(move.key()); });
}

QStringList followMoves(const QStringList &ids, const StagingMoves &moves) {
    QStringList result;
    for (const auto &id : ids) {
        if (const auto now = moves.value(id, id); !now.isEmpty())
            result.append(now);
    }
    return result;
}

bool validView(const QString &view, bool library) {
    return (library && (view == u"folders"_s || view == u"files"_s)) || view == u"playlists"_s ||
           view == u"artists"_s || view == u"albums"_s || view == u"songs"_s ||
           view == u"music-videos"_s;
}

bool validCleanupRequest(const QString &scope, const QStringList &ids) {
    if (scope == u"all"_s)
        return ids.isEmpty();
    if (scope == u"items"_s)
        return !ids.isEmpty() && std::none_of(ids.cbegin(), ids.cend(), [](const QString &id) {
            return id.isEmpty() || id.contains(u'\0');
        });
    return scope == u"category"_s && ids.size() == 1 && validView(ids.first(), false) &&
           ids.first() != u"playlists"_s;
}

QString queryDeviceGuid(const QVariant &device) {
    QString guid;
    if (device.metaType() == QMetaType::fromType<QDBusObjectPath>()) {
        const auto path = device.value<QDBusObjectPath>().path();
        const auto prefix = QString::fromLatin1(dbus::Devices);
        if (path.startsWith(prefix))
            guid = path.mid(prefix.size());
    } else if (device.metaType().id() == QMetaType::QString) {
        guid = device.toString().toUpper();
    }
    return validGuid(guid) ? guid : QString();
}

namespace {
bool nonemptyString(const QVariant &value) {
    return value.metaType().id() == QMetaType::QString && !value.toString().isEmpty();
}

bool validGroupKind(const QVariant &value) {
    return nonemptyString(value) &&
           (value == u"album"_s || value == u"artist"_s || value == u"playlist"_s);
}

QString mediaKindForContentType(const QString &type) {
    if (type == u"music"_s)
        return u"song"_s;
    if (type == u"music-videos"_s)
        return u"music-video"_s;
    return {};
}
} // namespace

bool validQuery(const QVariantMap &query, bool library) {
    const bool folder = query.contains(u"folder"_s), group = query.contains(u"groupKind"_s);
    if (group != query.contains(u"groupId"_s) || ((folder || group) && query.contains(u"parent"_s)))
        return false;
    if (query.contains(u"sort"_s) && (group || !query.value(u"parent"_s).toString().isEmpty()))
        return false;
    for (auto it = query.cbegin(); it != query.cend(); ++it) {
        if (it.key() == u"sort"_s && it.value().metaType().id() == QMetaType::QString &&
            sortOrders().contains(it.value().toString()))
            continue;
        if (it.key() == u"parent"_s && it.value().metaType().id() == QMetaType::QString)
            continue;
        if ((it.key() == u"offset"_s || it.key() == u"limit"_s) &&
            it.value().metaType().id() == QMetaType::UInt)
            continue;
        if (library && it.key() == u"device"_s && !queryDeviceGuid(it.value()).isEmpty())
            continue;
        if ((library && it.key() == u"path"_s && nonemptyString(it.value()) &&
             it.value().toString().startsWith(u'/') &&
             QDir::cleanPath(it.value().toString()) == it.value().toString()) ||
            (library && it.key() == u"folder"_s && nonemptyString(it.value())) ||
            (library && it.key() == u"contentType"_s && nonemptyString(it.value()) &&
             !mediaKindForContentType(it.value().toString()).isEmpty()) ||
            (it.key() == u"groupKind"_s && validGroupKind(it.value())) ||
            (it.key() == u"groupId"_s && nonemptyString(it.value())))
            continue;
        return false;
    }
    return true;
}

bool validItemRequest(const QString &view, const QVariantMap &query, bool library, bool browse) {
    const bool folder = query.contains(u"folder"_s), group = query.contains(u"groupKind"_s);
    const bool type = query.contains(u"contentType"_s);
    const bool files = view == u"files"_s;
    if (query.contains(u"sort"_s) &&
        (view == u"playlists"_s || view == u"folders"_s || view == u"members"_s))
        return false;
    if (!validQuery(query, library) || ((folder || type) && (!browse || view == u"folders"_s)) ||
        (group && (!browse || view != u"members"_s)) || (query.contains(u"path"_s) && !files) ||
        (files && (folder || type || query.contains(u"parent"_s))))
        return false;
    if (view == u"members"_s)
        return browse &&
               (folder || group || type || !query.value(u"parent"_s).toString().isEmpty());
    return validView(view, library);
}

QStringList sortOrders() {
    return {u"name"_s, u"added"_s, u"last-played"_s, u"most-played"_s};
}

Rows withPlayStats(Rows rows, const core::PlaySnapshot &snapshot, const QString &guid) {
    for (auto &row : rows) {
        core::PlayStats stats;
        if (guid.isEmpty()) {
            core::TrackTags tags;
            tags.title = row.value(u"title"_s).toString();
            tags.artists = {row.value(u"artist"_s).toString()};
            tags.album = row.value(u"album"_s).toString();
            tags.kind = row.value(u"kind"_s) == u"music-video"_s ? core::MediaKind::MusicVideo
                                                                 : core::MediaKind::Music;
            stats = snapshot.libraryPlays(row.value(u"id"_s).toString(), tags,
                                          row.value(u"durationMs"_s).toLongLong());
        } else {
            auto ids = row.value(u"libraryIds"_s).toStringList();
            const auto converting = row.value(u"libraryId"_s).toString();
            if (!converting.isEmpty())
                ids.append(converting);
            stats = snapshot.devicePlays(guid, row.value(u"dbid"_s).toULongLong(), ids);
            row.insert(u"added"_s, stats.added);
            row.insert(u"pendingAdded"_s, !row.value(u"dbid"_s).toULongLong() ||
                                              row.value(u"state"_s) == u"will-be-added"_s ||
                                              row.value(u"state"_s) == u"converting"_s ||
                                              row.value(u"state"_s) == u"copying"_s);
        }
        row.insert(u"plays"_s,
                   uint(std::min<quint64>(stats.plays, std::numeric_limits<uint>::max())));
        row.insert(u"lastPlayed"_s, stats.lastPlayed);
        if (!row.contains(u"added"_s))
            row.insert(u"added"_s, qint64(0));
    }
    return rows;
}

namespace {
const QCollator &naturalCollator() {
    static thread_local const auto collator = [] {
        QCollator result(QLocale(QLocale::English));
        result.setNumericMode(true);
        result.setCaseSensitivity(Qt::CaseInsensitive);
        return result;
    }();
    return collator;
}

struct ItemSortKey {
    qsizetype index;
    bool folder, pending;
    qint64 value;
    QString name;
    QCollatorSortKey collated;
};

ItemSortKey itemSortKey(const QVariantMap &row, qsizetype index, bool files, bool pendingFirst,
                        const QString &valueKey, const QCollator &collator) {
    const bool folder = files && row.value(u"kind"_s) == u"directory"_s;
    const auto nameKey =
        files && !folder && row.contains(u"fileName"_s) ? u"fileName"_s : u"title"_s;
    const auto name = row.value(nameKey).toString();
    bool pending = false;
    if (pendingFirst) {
        const auto state = row.value(u"state"_s).toString();
        pending = row.value(u"pendingAdded"_s).toBool() || state == u"will-be-added"_s ||
                  state == u"converting"_s || state == u"copying"_s;
    }
    return {index,   folder,
            pending, valueKey.isEmpty() ? 0 : row.value(valueKey).toLongLong(),
            name,    collator.sortKey(name)};
}

bool itemSortKeyLess(const ItemSortKey &a, const ItemSortKey &b) {
    if (a.folder != b.folder)
        return a.folder;
    if (a.pending != b.pending)
        return a.pending;
    if (a.value != b.value)
        return a.value > b.value;
    const auto order = a.collated.compare(b.collated);
    return order != 0 ? order < 0 : a.name < b.name;
}
} // namespace

void sortItemRows(Rows &rows, const QString &view, const QString &sort, bool library) {
    if (sort.isEmpty() || (view == u"albums"_s && sort == u"name"_s))
        return;
    const auto valueKey = sort == u"name"_s          ? QString()
                          : sort == u"added"_s       ? u"added"_s
                          : sort == u"last-played"_s ? u"lastPlayed"_s
                                                     : u"plays"_s;
    const auto &collator = naturalCollator();
    const bool files = view == u"files"_s, pendingFirst = sort == u"added"_s && !library;
    QList<ItemSortKey> keys;
    keys.reserve(rows.size());
    for (qsizetype index = 0; index < rows.size(); ++index)
        keys.append(itemSortKey(rows.at(index), index, files, pendingFirst, valueKey, collator));
    std::stable_sort(keys.begin(), keys.end(), itemSortKeyLess);
    Rows sorted;
    sorted.reserve(rows.size());
    for (const auto &key : keys)
        sorted.append(rows.at(key.index));
    rows = std::move(sorted);
}

Rows withLibraryTarget(Rows rows, const Rows &staged, const QString &deviceName) {
    QMap<QString, QVariantMap> byId;
    QMap<QString, QStringList> libraryIds;
    for (const auto &item : staged) {
        if (!item.value(u"stageEligible"_s, true).toBool() ||
            item.value(u"state"_s) == u"needs-conversion"_s)
            continue;
        auto ids = item.value(u"libraryIds"_s).toStringList();
        const auto converting = item.value(u"libraryId"_s).toString();
        if (!converting.isEmpty())
            ids.append(converting);
        for (const auto &id : ids)
            byId.insert(id, item);
        if (item.value(u"state"_s) != u"converting"_s)
            libraryIds.insert(item.value(u"id"_s).toString(), ids);
    }
    for (auto &row : rows) {
        if (!row.value(u"available"_s, true).toBool())
            continue;
        const auto found = byId.constFind(row.value(u"id"_s).toString());
        if (found == byId.cend())
            continue;
        if (row.value(u"kind"_s) == u"playlist"_s) {
            const auto source = row.value(u"stageMembers"_s).toStringList();
            const auto target = found->value(u"itemIds"_s).toStringList();
            if (source.size() != target.size())
                continue;
            bool matches = true;
            for (qsizetype i = 0; i < source.size(); ++i)
                matches &= libraryIds.value(target.at(i)).contains(source.at(i));
            if (!matches)
                continue;
        }
        if (found->value(u"state"_s) == u"converting"_s) {
            row.insert(u"state"_s, u"converting"_s);
            row.insert(u"progress"_s, found->value(u"progress"_s));
        } else {
            row.insert(u"state"_s,
                       found->value(u"synced"_s).toBool() ? u"on-device"_s : u"will-be-added"_s);
        }
        row.insert(u"deviceName"_s, deviceName);
    }
    return rows;
}

Rows withSyncRows(Rows rows, const QString &copying, const QSet<QString> &added) {
    for (auto &row : rows) {
        const auto id = row.value(u"id"_s).toString();
        if (!copying.isEmpty() && id == copying)
            row.insert(u"state"_s, u"copying"_s);
        else if (added.contains(id))
            row.insert(u"state"_s, u"added"_s);
    }
    return rows;
}

bool playableStagingTrack(const core::StagingItem &track) {
    return track.filePresent && track.conversionReason.isEmpty() && track.sizeBytes > 0 &&
           track.durationMs > 0;
}

QString stagingTrackState(bool protectedTrack, bool eligible, const StagingTrackTarget &target,
                          bool imported) {
    if (protectedTrack)
        return u"added"_s;
    if (!eligible)
        return u"needs-conversion"_s;
    if (target.add)
        return u"will-be-added"_s;
    if (target.update)
        return u"will-be-updated"_s;
    return imported ? u"not-in-library"_s : u"none"_s;
}

bool stagingTrackSynced(bool protectedTrack, bool eligible, const StagingTrackTarget &target) {
    return protectedTrack || (eligible && target.unchanged);
}

QString stagingGroupState(const Rows &members, const QString &fallback) {
    const auto has = [&members](const QString &state) {
        return std::any_of(members.cbegin(), members.cend(),
                           [&state](const auto &row) { return row.value(u"state"_s) == state; });
    };
    if (has(u"copying"_s))
        return u"copying"_s;
    if (!members.isEmpty() && std::all_of(members.cbegin(), members.cend(), [](const auto &row) {
            return row.value(u"state"_s) == u"added"_s;
        }))
        return u"added"_s;
    return has(u"will-be-added"_s) ? u"will-be-added"_s : fallback;
}

namespace {
QString albumId(const QVariantMap &row) {
    const auto album = row.value(u"album"_s).toString();
    if (album.isEmpty())
        return {};
    return QString::fromUtf8(
        QJsonDocument(QJsonArray{row.value(u"albumArtist"_s).toString(), album})
            .toJson(QJsonDocument::Compact));
}

Rows orderedMembers(const Rows &tracks, const QStringList &ids) {
    QMap<QString, QVariantMap> byId;
    for (const auto &row : tracks)
        byId.insert(row.value(u"id"_s).toString(), row);
    Rows result;
    for (const auto &id : ids) {
        if (byId.contains(id))
            result.append(byId.value(id));
    }
    return result;
}

Rows selectParent(const Rows &tracks, const Rows &playlists, const QString &parent,
                  bool exactArtist) {
    if (parent.isEmpty())
        return tracks;
    for (const auto &list : playlists) {
        if (list.value(u"id"_s) == parent)
            return orderedMembers(tracks, list.value(u"itemIds"_s).toStringList());
    }
    Rows selected;
    const auto hasArtistGroup =
        exactArtist && std::any_of(tracks.cbegin(), tracks.cend(), [&](const auto &row) {
            return row.value(u"artist"_s) == parent;
        });
    for (const auto &row : tracks) {
        if (parent == albumId(row) || row.value(u"artist"_s) == parent ||
            (!hasArtistGroup && row.value(u"albumArtist"_s) == parent) ||
            row.value(u"folder"_s) == parent)
            selected.append(row);
    }
    return selected;
}

Rows inFolder(const Rows &rows, const QString &folder) {
    if (folder.isEmpty())
        return rows;
    Rows selected;
    for (const auto &row : rows) {
        if (row.value(u"folder"_s) == folder)
            selected.append(row);
    }
    return selected;
}

Rows inContentType(const Rows &rows, const QString &type) {
    if (type.isEmpty())
        return rows;
    const auto kind = mediaKindForContentType(type);
    Rows selected;
    std::copy_if(rows.cbegin(), rows.cend(), std::back_inserter(selected),
                 [&](const auto &row) { return !kind.isEmpty() && row.value(u"kind"_s) == kind; });
    return selected;
}

Rows typedMembers(const Rows &tracks, const Rows &playlists, const QString &kind,
                  const QString &id) {
    if (kind.isEmpty())
        return tracks;
    if (kind == u"playlist"_s) {
        for (const auto &row : playlists) {
            if (row.value(u"id"_s) == id)
                return orderedMembers(tracks, row.value(u"itemIds"_s).toStringList());
        }
        return {};
    }
    Rows selected;
    for (const auto &row : tracks) {
        if ((kind == u"album"_s && albumId(row) == id) ||
            (kind == u"artist"_s && row.value(u"artist"_s) == id))
            selected.append(row);
    }
    return selected;
}

void mergeRowPlays(QVariantMap &total, const QVariantMap &row) {
    const auto plays = total.value(u"plays"_s).toULongLong() + row.value(u"plays"_s).toULongLong();
    total.insert(u"plays"_s, uint(std::min<quint64>(plays, std::numeric_limits<uint>::max())));
    for (const auto &key : {u"lastPlayed"_s, u"added"_s})
        total.insert(key, std::max(total.value(key).toLongLong(), row.value(key).toLongLong()));
    if (row.value(u"pendingAdded"_s).toBool())
        total.insert(u"pendingAdded"_s, true);
}

bool projectScopedPlaylist(QVariantMap &row, const Rows &tracks, const QStringList &ids) {
    const auto members = orderedMembers(tracks, ids);
    quint64 size = 0, duration = 0;
    for (const auto &member : members) {
        size += member.value(u"sizeBytes"_s).toULongLong();
        duration += member.value(u"durationMs"_s).toULongLong();
    }
    row.insert(u"count"_s, uint(members.size()));
    row.insert(u"sizeBytes"_s, size);
    row.insert(u"durationMs"_s, duration);
    if (members.size() != ids.size())
        row.insert(u"partialPlaylist"_s, true);
    return !members.isEmpty();
}

QString albumGroupArtwork(const Rows &members) {
    for (const auto &member : members) {
        const auto artwork = member.value(u"artwork"_s).toString();
        if (!artwork.isEmpty())
            return artwork;
    }
    return {};
}

Rows groups(const Rows &tracks, bool artists, bool library) {
    QMap<QString, QVariantMap> result;
    QMap<QString, Rows> members;
    for (const auto &row : tracks) {
        const auto artist = row.value(u"artist"_s).toString();
        const auto id = artists ? artist : albumId(row);
        if (id.isEmpty())
            continue;
        auto &entry = result[id];
        members[id].append(row);
        entry[u"id"_s] = id;
        entry[u"kind"_s] = artists ? u"artist"_s : u"album"_s;
        entry[u"title"_s] = artists ? artist : row.value(u"album"_s);
        if (!artists)
            entry[u"albumArtist"_s] = row.value(u"albumArtist"_s);
        entry[u"count"_s] = entry.value(u"count"_s).toUInt() + 1;
        entry[u"sizeBytes"_s] =
            entry.value(u"sizeBytes"_s).toULongLong() + row.value(u"sizeBytes"_s).toULongLong();
        entry[u"durationMs"_s] =
            entry.value(u"durationMs"_s).toULongLong() + row.value(u"durationMs"_s).toULongLong();
        mergeRowPlays(entry, row);
        if (library) {
            const bool available = entry.value(u"available"_s, true).toBool() &&
                                   row.value(u"available"_s, true).toBool();
            if (row.value(u"needsFix"_s).toBool()) {
                auto fixes = entry.value(u"fixIds"_s).toStringList();
                fixes.append(row.value(u"id"_s).toString());
                entry.insert(u"fixIds"_s, fixes);
            }
            auto ids = entry.value(u"stageIds"_s).toStringList();
            ids.append(row.value(u"id"_s).toString());
            entry.insert(u"stageIds"_s, ids);
            entry.insert(u"memberIds"_s, ids);
            entry.insert(u"canRemove"_s, true);
            entry.insert(u"available"_s, available);
            const auto state = row.value(u"state"_s).toString();
            if (state == u"on-device"_s || state == u"will-be-added"_s)
                entry[u"stagedCount"_s] = entry.value(u"stagedCount"_s).toUInt() + 1;
            if (state == u"on-device"_s)
                entry[u"syncedCount"_s] = entry.value(u"syncedCount"_s).toUInt() + 1;
            if (state == u"converting"_s)
                entry[u"progress"_s] = row.value(u"progress"_s);
            if (row.contains(u"deviceName"_s))
                entry[u"deviceName"_s] = row.value(u"deviceName"_s);
        }
    }
    auto rows = result.values();
    for (auto &row : rows) {
        const auto staged = row.take(u"stagedCount"_s).toUInt();
        const auto synced = row.take(u"syncedCount"_s).toUInt();
        const auto count = row.value(u"count"_s).toUInt();
        const auto &group = members.value(row.value(u"id"_s).toString());
        if (!artists)
            row.insert(u"artwork"_s, albumGroupArtwork(group));
        row.insert(u"needsFix"_s, std::any_of(group.cbegin(), group.cend(), [](const auto &member) {
                       return member.value(u"needsFix"_s).toBool();
                   }));
        if (library)
            row.insert(u"canFix"_s,
                       std::any_of(group.cbegin(), group.cend(), [](const auto &member) {
                           return member.value(u"canFix"_s).toBool();
                       }));
        if (!library) {
            QStringList ids, flagged;
            for (const auto &member : group) {
                const auto state = member.value(u"state"_s).toString();
                const auto id = member.value(u"id"_s).toString();
                if (state != u"will-be-removed"_s && state != u"converting"_s && !ids.contains(id))
                    ids.append(id);
                if (member.value(u"needsInfo"_s).toBool())
                    flagged.append(id);
            }
            row.insert(u"memberIds"_s, ids);
            row.insert(u"needsInfoMemberIds"_s, flagged);
            row.insert(u"canCleanUp"_s,
                       std::any_of(group.cbegin(), group.cend(), [](const auto &member) {
                           return member.value(u"canCleanUp"_s).toBool();
                       }));
            row.insert(u"state"_s, stagingGroupState(group, u"none"_s));
        } else if (!row.value(u"available"_s, true).toBool()) {
            row.remove(u"stageIds"_s);
            row.insert(u"state"_s, u"offline"_s);
        } else if (row.contains(u"progress"_s)) {
            row.insert(u"state"_s, u"converting"_s);
        } else if (count == synced && library) {
            row.insert(u"state"_s, u"on-device"_s);
        } else if (count == staged && library) {
            row.insert(u"state"_s, u"will-be-added"_s);
        } else {
            row.insert(u"state"_s, u"none"_s);
        }
    }
    return rows;
}
} // namespace

std::optional<QStringList> cleanupSelection(const Rows &tracks, const Rows &playlists,
                                            const QString &scope, const QStringList &ids) {
    if (!validCleanupRequest(scope, ids))
        return std::nullopt;
    QSet<QString> selected;
    QMap<QString, QVariantMap> media;
    for (const auto &track : tracks) {
        if (const auto state = track.value(u"state"_s).toString();
            state != u"will-be-removed"_s && state != u"converting"_s)
            media.insert(track.value(u"id"_s).toString(), track);
    }
    const auto rows = media.values();
    if (scope == u"all"_s)
        return media.keys();
    const auto artists = groups(rows, true, false);
    const auto albums = groups(rows, false, false);
    const auto addMembers = [&](const Rows &groups, const QString &id, const QString &key) {
        bool found = false;
        for (const auto &row : groups) {
            if (!id.isEmpty() && row.value(u"id"_s) != id)
                continue;
            for (const auto &member : row.value(key).toStringList()) {
                if (media.contains(member)) {
                    selected.insert(member);
                    found = true;
                }
            }
        }
        return found;
    };
    if (scope == u"category"_s) {
        const auto cat = ids.first();
        if (cat == u"artists"_s || cat == u"albums"_s) {
            addMembers(cat == u"artists"_s ? artists : albums, {}, u"memberIds"_s);
        } else {
            const auto kind = cat == u"songs"_s ? u"song"_s : u"music-video"_s;
            for (const auto &row : rows) {
                if (row.value(u"kind"_s) == kind)
                    selected.insert(row.value(u"id"_s).toString());
            }
        }
    } else {
        for (const auto &id : ids) {
            if (media.contains(id))
                selected.insert(id);
            else if (!addMembers(artists, id, u"memberIds"_s) &&
                     !addMembers(albums, id, u"memberIds"_s))
                addMembers(playlists, id, u"itemIds"_s);
        }
        // Items that are gone don't stop the others.
        if (selected.isEmpty())
            return std::nullopt;
    }
    auto ordered = selected.values();
    ordered.sort();
    return ordered;
}

Rows itemView(const Rows &tracks, const Rows &playlists, const Rows &folders, const QString &view,
              const QVariantMap &query, bool library, QStringList *fixIds) {
    const auto parent = query.value(u"parent"_s).toString();
    const auto folder = query.value(u"folder"_s).toString();
    const auto groupKind = query.value(u"groupKind"_s).toString();
    const auto type = query.value(u"contentType"_s).toString();
    if (!folder.isEmpty() && std::none_of(folders.cbegin(), folders.cend(), [&](const auto &row) {
            return row.value(u"id"_s) == folder;
        }))
        return {};
    const auto scopedPlaylists = inFolder(playlists, folder);
    const auto typedTracks = inContentType(tracks, type);
    const auto selected = folder.isEmpty() && groupKind.isEmpty()
                              ? selectParent(typedTracks, playlists, parent, view == u"members"_s)
                              : typedMembers(inFolder(typedTracks, folder), scopedPlaylists,
                                             groupKind, query.value(u"groupId"_s).toString());
    Rows rows;
    if (view == u"folders"_s || view == u"playlists"_s) {
        QSet<QString> ids, selectedFolders;
        for (const auto &row : selected) {
            ids.insert(row.value(u"id"_s).toString());
            selectedFolders.insert(row.value(u"folder"_s).toString());
        }
        for (auto row : view == u"folders"_s ? folders : scopedPlaylists) {
            const auto id = row.value(u"id"_s).toString();
            const auto members = row.value(u"itemIds"_s).toStringList();
            if (!parent.isEmpty() && id != parent && row.value(u"folder"_s) != parent &&
                !(view == u"folders"_s
                      ? selectedFolders.contains(id)
                      : std::any_of(members.cbegin(), members.cend(),
                                    [&](const auto &m) { return ids.contains(m); })))
                continue;
            if ((!folder.isEmpty() || !type.isEmpty()) && view == u"playlists"_s) {
                if (!projectScopedPlaylist(row, selected, members) && !type.isEmpty() &&
                    (library || !members.isEmpty()))
                    continue;
            }
            if (!library && view == u"playlists"_s) {
                const auto ordered = orderedMembers(selected, members);
                row.insert(u"needsFix"_s,
                           std::any_of(ordered.cbegin(), ordered.cend(), [](const auto &member) {
                               return member.value(u"needsFix"_s).toBool();
                           }));
                row.insert(u"canCleanUp"_s,
                           std::any_of(ordered.cbegin(), ordered.cend(), [](const auto &member) {
                               return member.value(u"canCleanUp"_s).toBool();
                           }));
                row.insert(u"memberIds"_s, QStringList{id});
                row.insert(u"state"_s,
                           stagingGroupState(ordered, row.value(u"state"_s).toString()));
                const auto pending =
                    std::count_if(ordered.cbegin(), ordered.cend(), [](const auto &member) {
                        return member.value(u"state"_s) == u"will-be-added"_s;
                    });
                row.insert(u"pendingAdds"_s, uint(pending));
            }
            if (library && view == u"playlists"_s) {
                QStringList fixes;
                bool canFix = false;
                for (const auto &member : orderedMembers(selected, members)) {
                    canFix = canFix || member.value(u"canFix"_s).toBool();
                    if (member.value(u"needsFix"_s).toBool())
                        fixes.append(member.value(u"id"_s).toString());
                }
                row.insert(u"canFix"_s, canFix);
                row.insert(u"fixIds"_s, fixes);
            }
            for (const auto &member : view == u"playlists"_s ? orderedMembers(selected, members)
                                                             : inFolder(selected, id))
                mergeRowPlays(row, member);
            rows.append(row);
        }
    } else if (view == u"files"_s) {
        rows = directoryView(tracks, playlists, folders, query.value(u"path"_s).toString());
    } else if (view == u"artists"_s || view == u"albums"_s)
        rows = groups(selected, view == u"artists"_s, library);
    else if (view == u"members"_s)
        rows = selected;
    else {
        const auto kind = view == u"songs"_s ? u"song"_s : u"music-video"_s;
        for (const auto &row : selected) {
            if (row.value(u"kind"_s) == kind)
                rows.append(row);
        }
    }
    sortItemRows(rows, view, query.value(u"sort"_s).toString(), library);
    for (auto &row : rows) {
        const auto fixes = row.take(u"fixIds"_s).toStringList();
        if (library) {
            if (!fixes.isEmpty()) {
                row.insert(u"needsFix"_s, true);
                row.insert(u"canFix"_s, true);
            }
            for (const auto &key :
                 {u"canEdit"_s, u"canFix"_s, u"canRemove"_s, u"canTrash"_s, u"needsFix"_s})
                if (!row.contains(key))
                    row.insert(key, false);
            if (fixIds) {
                fixIds->append(fixes);
                if (fixes.isEmpty() && row.value(u"needsFix"_s).toBool())
                    fixIds->append(row.value(u"id"_s).toString());
            }
        }
        row.remove(u"itemIds"_s);
        row.remove(u"folder"_s);
        row.remove(u"sourcePath"_s);
        row.remove(u"stageMembers"_s);
        row.remove(u"synced"_s);
        row.remove(u"dbid"_s);
        row.remove(u"pendingAdded"_s);
        row.remove(u"libraryId"_s);
        row.remove(u"libraryIds"_s);
        row.remove(u"stageEligible"_s);
    }
    const auto first = std::min<qsizetype>(rows.size(), query.value(u"offset"_s).toUInt());
    const auto count =
        std::min<qsizetype>(rows.size() - first, query.value(u"limit"_s, uint(-1)).toUInt());
    return rows.mid(first, count);
}

bool insideDirectory(const QString &dir, const QString &path) {
    return !core::libraryDirectoryRelativePath(dir, path).isEmpty();
}

bool directoryObservationCurrent(bool observed, bool newWatches, bool dirty, bool needsScan) {
    return observed && !newWatches && !dirty && !needsScan;
}

bool naturalLess(const QString &a, const QString &b) {
    const auto order = naturalCollator().compare(a, b);
    return order != 0 ? order < 0 : a < b;
}

namespace {
// The configured root may be a symlink, but browsing below it never follows links or hidden
// directories. Checking the whole relative path also guards direct CLI path requests.
bool visibleDirectoryPath(const QString &root, const QString &path) {
    if (path == root)
        return true;
    if (!insideDirectory(root, path))
        return false;
    auto parent = root;
    for (const auto &part : QDir(root).relativeFilePath(path).split(u'/')) {
        if (part.startsWith(u'.'))
            return false;
        parent = QDir(parent).filePath(part);
        if (QFileInfo(parent).isSymLink())
            return false;
    }
    return true;
}

struct DirectoryTotals {
    uint songs = 0, videos = 0, playlists = 0, needsFix = 0, tracks = 0, staged = 0, synced = 0;
    uint addable = 0;
    quint64 size = 0, duration = 0;
    bool available = false, converting = false;
    QVariantMap plays;

    void add(const QVariantMap &row) {
        const auto kind = row.value(u"kind"_s).toString();
        const bool online = row.value(u"available"_s, true).toBool();
        available |= online;
        const auto state = row.value(u"state"_s).toString();
        if (online && (state.isEmpty() || state == u"none"_s))
            ++addable;
        size +=
            row.value(kind == u"playlist"_s ? u"fileSizeBytes"_s : u"sizeBytes"_s).toULongLong();
        if (kind == u"playlist"_s) {
            ++playlists;
            return;
        }
        ++(kind == u"music-video"_s ? videos : songs);
        ++tracks;
        mergeRowPlays(plays, row);
        duration += row.value(u"durationMs"_s).toULongLong();
        needsFix += row.value(u"needsFix"_s).toBool() ? 1 : 0;
        staged += state == u"on-device"_s || state == u"will-be-added"_s ? 1 : 0;
        synced += state == u"on-device"_s ? 1 : 0;
        converting |= state == u"converting"_s;
    }
};

QVariantMap directoryRow(const QString &path, bool root, bool rootAvailable,
                         const DirectoryTotals &totals, bool covered) {
    const uint count = totals.songs + totals.videos + totals.playlists;
    const bool available = rootAvailable && (root || totals.available || QFileInfo(path).isDir());
    QString state = u"none"_s;
    if (!available)
        state = u"offline"_s;
    else if (!covered)
        state = u"none"_s;
    else if (totals.converting)
        state = u"converting"_s;
    else if (totals.tracks && totals.synced == totals.tracks)
        state = u"on-device"_s;
    else if (totals.tracks && totals.staged == totals.tracks)
        state = u"will-be-added"_s;
    const auto name = QFileInfo(path).fileName();
    QVariantMap row{{u"id"_s, path},
                    {u"kind"_s, u"directory"_s},
                    {u"title"_s, name.isEmpty() ? path : name},
                    {u"path"_s, path},
                    {u"root"_s, root},
                    {u"available"_s, available},
                    {u"state"_s, state},
                    {u"count"_s, count},
                    {u"covered"_s, covered},
                    {u"musicCount"_s, totals.songs},
                    {u"videoCount"_s, totals.videos},
                    {u"playlistCount"_s, totals.playlists},
                    {u"sizeBytes"_s, totals.size},
                    {u"durationMs"_s, totals.duration},
                    {u"needsFixCount"_s, totals.needsFix},
                    {u"needsFix"_s, totals.needsFix > 0},
                    {u"canFix"_s, available},
                    {u"canRemove"_s, root || count > 0},
                    // A library folder itself leaves through Remove folder, not Trash.
                    {u"canTrash"_s, !root && available},
                    {u"memberIds"_s, root || count > 0 ? QStringList{path} : QStringList{}}};
    // Folder actions name the folder; the daemon applies them to the files inside.
    if (available && (totals.addable > 0 || !covered))
        row.insert(u"stageIds"_s, QStringList{path});
    row.insert(totals.plays);
    return row;
}

Rows playlistPlayRows(Rows playlists, const Rows &tracks) {
    QHash<QString, const QVariantMap *> byId;
    for (const auto &track : tracks)
        byId.insert(track.value(u"id"_s).toString(), &track);
    for (auto &playlist : playlists) {
        for (const auto &id : playlist.value(u"itemIds"_s).toStringList())
            if (const auto *member = byId.value(id))
                mergeRowPlays(playlist, *member);
    }
    return playlists;
}
} // namespace

Rows directoryView(const Rows &tracks, const Rows &playlists, const Rows &folders,
                   const QString &requestedPath) {
    QMap<QString, bool> roots;
    QMap<QString, bool> coverage;
    for (const auto &folder : folders) {
        const auto id = folder.value(u"id"_s).toString();
        if (!id.isEmpty()) {
            roots.insert(id, folder.value(u"available"_s, true).toBool());
            coverage.insert(id, folder.value(u"covered"_s, true).toBool());
        }
    }
    const auto files = tracks + playlistPlayRows(playlists, tracks);
    Rows rows;
    if (requestedPath.isEmpty()) {
        for (auto root = roots.cbegin(); root != roots.cend(); ++root) {
            DirectoryTotals totals;
            for (const auto &file : files)
                if (insideDirectory(root.key(), file.value(u"path"_s).toString()))
                    totals.add(file);
            rows.append(
                directoryRow(root.key(), true, root.value(), totals, coverage.value(root.key())));
        }
        std::stable_sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
            return naturalLess(a.value(u"title"_s).toString(), b.value(u"title"_s).toString());
        });
        return rows;
    }
    // The innermost library folder holding the path decides its availability.
    const auto [root, path] = core::libraryDirectorySelection(roots.keys(), requestedPath);
    if (root.isEmpty() || !visibleDirectoryPath(root, path))
        return {};
    const auto prefix = path.endsWith(u'/') ? path : path + u'/';
    QMap<QString, DirectoryTotals> subfolders;
    if (roots.value(root)) {
        // Stream just this level: no recursive walk or materialized filesystem entry list.
        QDirIterator children(path, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        while (children.hasNext()) {
            const auto child = children.next();
            if (visibleDirectoryPath(root, child))
                subfolders.insert(child, {});
        }
    }
    Rows leaves;
    for (const auto &file : files) {
        const auto filePath = file.value(u"path"_s).toString();
        const auto relative = core::libraryDirectoryRelativePath(path, filePath);
        if (relative.isEmpty())
            continue;
        const auto slash = relative.indexOf(u'/');
        if (slash < 0) {
            auto row = file;
            row.insert(u"fileName"_s, relative);
            leaves.append(row);
        } else {
            const auto directory = prefix + relative.left(slash);
            if (visibleDirectoryPath(root, directory))
                subfolders[directory].add(file);
        }
    }
    for (auto it = subfolders.cbegin(); it != subfolders.cend(); ++it) {
        // A nested library folder keeps its own availability.
        const bool nestedRoot = roots.contains(it.key());
        rows.append(directoryRow(it.key(), nestedRoot, roots.value(nestedRoot ? it.key() : root),
                                 it.value(), coverage.value(nestedRoot ? it.key() : root)));
    }
    const auto byName = [](const QString &key) {
        return [key](const QVariantMap &a, const QVariantMap &b) {
            return naturalLess(a.value(key).toString(), b.value(key).toString());
        };
    };
    std::stable_sort(rows.begin(), rows.end(), byName(u"title"_s));
    std::stable_sort(leaves.begin(), leaves.end(), byName(u"fileName"_s));
    return rows + leaves;
}

std::optional<QStringList> libraryFixSelection(const Rows &tracks, const Rows &playlists,
                                               const Rows &folders, const QString &scope,
                                               const QStringList &ids, QVariantMap context) {
    QStringList result;
    if (scope == u"view"_s) {
        const auto view = context.take(u"view"_s);
        if (!ids.isEmpty() || view.metaType().id() != QMetaType::QString || view == u"folders"_s ||
            !validItemRequest(view.toString(), context, true, true))
            return std::nullopt;
        if (view == u"files"_s) {
            // Directory rows are aggregates, not track IDs. Select the recursive tracks directly
            // so counts and jobs share the same selection, independently of paging or playlists.
            const auto requested = context.value(u"path"_s).toString();
            QStringList roots;
            for (const auto &folder : folders)
                roots.append(folder.value(u"id"_s).toString());
            const auto path = core::libraryDirectorySelection(roots, requested).second;
            if (!requested.isEmpty() && path.isEmpty())
                return result;
            for (const auto &track : tracks) {
                const auto file = track.value(u"path"_s).toString();
                if (track.value(u"needsFix"_s).toBool() &&
                    (path.isEmpty() || insideDirectory(path, file)) &&
                    std::any_of(folders.cbegin(), folders.cend(), [&](const auto &folder) {
                        const auto root = folder.value(u"id"_s).toString();
                        return insideDirectory(root, file) &&
                               (path.isEmpty() || path == root || insideDirectory(root, path));
                    }))
                    result.append(track.value(u"id"_s).toString());
            }
        } else {
            // Select the full current Browse scope, not just a loaded page.
            itemView(tracks, playlists, folders, view.toString(), context, true, &result);
        }
    } else if ((scope == u"all"_s && ids.isEmpty() && context.isEmpty()) ||
               (scope == u"items"_s && !ids.isEmpty() && context.isEmpty())) {
        if (scope == u"items"_s) {
            for (const auto &id : ids) {
                if (std::any_of(tracks.cbegin(), tracks.cend(),
                                [&](const auto &row) { return row.value(u"id"_s) == id; }))
                    continue;
                for (const auto &kind : {u"album"_s, u"artist"_s, u"playlist"_s}) {
                    const QVariantMap group{{u"groupKind"_s, kind}, {u"groupId"_s, id}};
                    itemView(tracks, playlists, folders, u"members"_s, group, true, &result);
                }
            }
        }
        for (const auto &row : tracks) {
            const auto id = row.value(u"id"_s).toString();
            if (row.value(u"needsFix"_s).toBool() && (scope == u"all"_s || ids.contains(id)))
                result.append(id);
        }
    } else {
        return std::nullopt;
    }
    result.removeDuplicates();
    return result;
}

} // namespace iput::daemon
