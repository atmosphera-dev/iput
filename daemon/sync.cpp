// SPDX-License-Identifier: GPL-3.0-or-later
#include "sync.h"
#include "presentation.h"
#include "media/artwork.h"
#include "media/cleanup.h"
#include "library/m3u8.h"
#include "media/conversion_cache.h"
#include "media/device_admission.h"
#include "media/tag_writer.h"
#include "planner/planner.h"
#include "staging/media_kind.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QScopeGuard>
#include <algorithm>

namespace iput::daemon {
using namespace Qt::StringLiterals;
using namespace core;

QJsonObject beginPublicationJournal(QJsonObject state, const QString &snapshot) {
    state.insert(u"PendingPublication"_s,
                 QJsonObject{{u"snapshot"_s, snapshot}, {u"created"_s, QJsonObject{}}});
    return state;
}

std::optional<QJsonObject> updatePublicationCopy(QJsonObject state, CopyJournalUpdate update,
                                                 const QString &path, const QString &partial,
                                                 const QByteArray &hash) {
    auto journal = state.value(u"PendingPublication"_s).toObject();
    if (path.isEmpty() || journal.value(u"snapshot"_s).toString().isEmpty())
        return std::nullopt;
    auto created = journal.value(u"created"_s).toObject();
    auto row = created.value(path).toObject();
    if (update == CopyJournalUpdate::Intent) {
        if (created.contains(path) || partial.isEmpty() || hash.size() != 32)
            return std::nullopt;
        created.insert(path, QJsonObject{{u"path"_s, path},
                                         {u"partial"_s, partial},
                                         {u"sha256"_s, QString::fromLatin1(hash.toHex())},
                                         {u"state"_s, u"intent"_s}});
    } else {
        if (row.value(u"state"_s) != u"intent"_s)
            return std::nullopt;
        if (update == CopyJournalUpdate::Published) {
            row.insert(u"state"_s, u"published"_s);
            created.insert(path, row);
        } else {
            created.remove(path);
        }
    }
    journal.insert(u"created"_s, created);
    state.insert(u"PendingPublication"_s, journal);
    return state;
}

bool rollbackDeletesFinal(bool published, bool referenced, const QByteArray &actual,
                          const QByteArray &expected) {
    return published && !referenced && actual.size() == 32 && actual == expected;
}

namespace {
Result commitVerifiedPublication(const SyncOperations &ops, qsizetype count) {
    if (const auto verified = ops.verify(count); !verified.ok())
        return verified;
    return ops.commitPublication();
}
} // namespace

PlaylistStageDecision playlistStageDecision(bool existing, bool failedMembers, bool hasMembers) {
    if (!failedMembers)
        return PlaylistStageDecision::Write;
    if (existing)
        return PlaylistStageDecision::Preserve;
    return hasMembers ? PlaylistStageDecision::WritePartial : PlaylistStageDecision::Reject;
}

QStringList uncertainPlaylistMembers(const StagedPlaylist &playlist, const StagingSnapshot &staging,
                                     const UncertainStagingRegions &regions) {
    QStringList uncertain;
    for (const auto &path : playlist.members) {
        const auto item = staging.constFind(path);
        const auto evidence = isUncertainStagingPath(path, regions)
                                  ? PlaylistEntryEvidence::Unavailable
                              : item == staging.cend() ? PlaylistEntryEvidence::Unsupported
                              : item->uncertain        ? PlaylistEntryEvidence::Unreadable
                                                       : PlaylistEntryEvidence::ReadableMember;
        if (classifyPlaylistEntry(evidence) == PlaylistEntryClass::Uncertain)
            uncertain.append(path);
    }
    uncertain.removeDuplicates();
    return uncertain;
}

namespace {
void rejectSyncItem(const QString &relative, const QString &source, const QString &reason,
                    SyncPlan &plan, const LastSyncRecord &previous,
                    const QMap<quint64, DatabaseTrack> &tracks, PreparedSync &prepared) {
    auto outcome = reason;
    const auto id = previous.value(relative).dbid;
    const auto track = tracks.constFind(id);
    if (id && track != tracks.cend()) {
        if (track->filePresent) {
            prepared.rejectedUpdates.insert(relative);
        } else {
            if (!plan.removes.contains(id))
                plan.removes.append(id);
            outcome = u"removed from the iPod's list because its old copy was missing and the new "
                      "version can't be added: "_s +
                      reason;
        }
    }
    prepared.skips.skip(relative, source, QFileInfo(source).fileName(), outcome);
    plan.adds.removeAll(relative);
    plan.updates.remove(relative);
}
} // namespace

Result prepareSyncInputs(const QString &stagingRoot, const QString &workRoot, SyncPlan &plan,
                         StagingSnapshot &staging, const LastSyncRecord &previous,
                         const QMap<quint64, DatabaseTrack> &tracks, const std::atomic_bool &cancel,
                         PreparedSync &prepared, const ReportScan &report,
                         const QString &artworkCache) {
    const QDir root(stagingRoot), work(workRoot);
    for (auto it = staging.cbegin(); it != staging.cend(); ++it) {
        if (!it->admissionReason.isEmpty())
            rejectSyncItem(it.key(), root.filePath(it.key()), it->admissionReason, plan, previous,
                           tracks, prepared);
    }
    auto paths = plan.adds;
    paths.append(plan.updates.keys());
    qsizetype candidate = 0;
    for (const auto &relative : paths) {
        if (cancel.load())
            return {u"Cancelled"_s, u"Cancelled"_s};
        if (report && !report({quint32(candidate), quint32(paths.size()), relative}))
            return {u"Cancelled"_s, u"Cancelled"_s};
        const auto source = root.filePath(relative);
        const auto scratch = QString::number(candidate++);
        const auto file = work.filePath(scratch + u'.' + QFileInfo(source).suffix());
        auto &item = staging[relative];
        // Read from the copied generation, using the container observed for these same bytes.
        if (reflinkOrCopy(source, file) == CopyResult::Failed ||
            sha256File(file) != item.fingerprint)
            return {u"Failed"_s, u"Staging changed during sync preparation: "_s + relative};
        const auto kind = mediaKindForStagingPath(relative);
        if (!kind)
            return {u"Failed"_s, u"Unsupported staging media kind: "_s + relative};
        const auto tags = readTags(file, item.container);
        const MediaProcess media{&cancel};
        auto artwork = readArtworkCover(source, *kind, tags ? tags->cover : QByteArray{}, media,
                                        artworkCache, &item.probe, false);
        if (tags && tags->cover.isEmpty() && !artwork.isEmpty()) {
            std::optional<MediaError> error;
            artwork = normalizeCoverArtWithProcess(artwork, *kind == MediaKind::Music ? 600 : 400,
                                                   workRoot, media, source, error);
        }
        ProbeResult details;
        details.sizeBytes = QFileInfo(file).size();
        details.durationMs = item.durationMs;
        auto reason = deviceAdmission(file, details, *kind, artwork);
        if (reason.isEmpty() && !tags)
            reason = u"Cannot read staged track metadata: "_s + file;
        if (!reason.isEmpty()) {
            reason.replace(file, source);
            item.conversionReason = item.admissionReason = reason;
            rejectSyncItem(relative, source, reason, plan, previous, tracks, prepared);
            continue;
        }
        TrackInput input{tags->tags, item.durationMs, file, {}};
        input.tags.kind = *kind;
        if (!artwork.isEmpty()) {
            const auto format = coverFormat(artwork);
            QFile cover(
                work.filePath(scratch + (format == CoverFormat::Png ? u".png"_s : u".jpg"_s)));
            if (!cover.open(QIODevice::WriteOnly) || cover.write(artwork) != artwork.size() ||
                !cover.flush())
                return {u"Failed"_s, u"Cannot prepare embedded artwork"_s};
            input.artworkFile = cover.fileName();
        }
        prepared.inputs.insert(relative, input);
    }
    return {};
}

LastSyncRecord nextRecord(const SyncPlan &plan, const StagingSnapshot &staging,
                          const LastSyncRecord &previous) {
    const QSet<quint64> removed(plan.removes.cbegin(), plan.removes.cend());
    auto record = previous;
    for (auto it = record.begin(); it != record.end();) {
        if (removed.contains(it->dbid) ||
            (!staging.contains(it.key()) &&
             !isUncertainStagingPath(it.key(), plan.uncertainRegions)))
            it = record.erase(it);
        else
            ++it;
    }
    for (auto it = plan.unchanged.cbegin(); it != plan.unchanged.cend(); ++it) {
        if (!removed.contains(it.value()))
            record.insert(it.key(), {it.value(), staging.value(it.key()).fingerprint});
    }
    return record;
}

QList<quint64> playlistTrackIds(const QStringList &members, const LastSyncRecord &record,
                                const StagingSnapshot &staging,
                                const QSet<QString> &rejectedUpdates) {
    QList<quint64> ids;
    for (const auto &path : members) {
        const auto item = staging.constFind(path);
        const auto track = record.constFind(path);
        if (track != record.cend() && track->dbid &&
            (rejectedUpdates.contains(path) ||
             (item != staging.cend() && playableStagingTrack(*item) &&
              track->fingerprint == item->fingerprint)))
            ids.append(track->dbid);
    }
    return ids;
}

namespace {
Result applyPlaylists(DeviceDatabase &db, const SyncOperations &ops, const StagingSnapshot &staging,
                      const LastSyncRecord &record, PlaylistIds &current,
                      QList<DatabasePlaylist> &expected, QSet<quint64> &removed,
                      const QSet<QString> &uncertain) {
    QMap<quint64, DatabasePlaylist> device;
    for (const auto &list : db.playlists())
        device.insert(list.id, list);
    auto journal = ops.previousPlaylists;
    for (const auto &path : uncertain) {
        const auto id = ops.previousPlaylists.value(path);
        if (id) {
            current.insert(path, id);
            const auto former = device.value(id);
            if (former.id && !former.master && !former.special)
                expected.append(former);
        }
    }
    for (auto it = ops.playlists.cbegin(); it != ops.playlists.cend(); ++it) {
        if (uncertain.contains(it.key()))
            continue;
        const auto former = device.value(ops.previousPlaylists.value(it.key()));
        const auto tracks = playlistTrackIds(it->members, record, staging, ops.rejectedUpdates);
        if (former.master || former.special)
            return {u"Failed"_s, u"Staging playlist ID refers to a protected iPod playlist"_s};
        auto id = former.id;
        if (!id || former.name != it->name || former.trackIds != tracks) {
            const auto changed = db.setPlaylist(id, it->name, tracks);
            if (!changed.error.isEmpty() || !changed.id)
                return deviceFailureResult(changed.error, DeviceFailure::WriteFailed);
            id = changed.id;
        }
        current.insert(it.key(), id);
        journal.insert(it.key(), id);
        expected.append({id, it->name, tracks});
    }
    for (auto it = ops.previousPlaylists.cbegin(); it != ops.previousPlaylists.cend(); ++it) {
        if (current.contains(it.key()) || !device.contains(it.value()))
            continue;
        if (const auto error = db.removePlaylist(it.value()); !error.isEmpty())
            return deviceFailureResult(error, DeviceFailure::WriteFailed);
        removed.insert(it.value());
    }
    return ops.journalPlaylists ? ops.journalPlaylists(journal) : Result{};
}

bool verifyPlaylists(const QList<DatabasePlaylist> &published,
                     const QList<DatabasePlaylist> &expected, const QSet<quint64> &removed) {
    for (const auto &list : published) {
        if (removed.contains(list.id))
            return false;
    }
    return std::all_of(expected.cbegin(), expected.cend(), [&](const auto &wanted) {
        return std::any_of(published.cbegin(), published.cend(), [&](const auto &actual) {
            return actual.id == wanted.id && !actual.master && !actual.special &&
                   actual.name == wanted.name && actual.trackIds == wanted.trackIds;
        });
    });
}
} // namespace

Result executeRenameIpod(DeviceDatabase &db, const QString &mount, const QString &guid,
                         const QString &name, const SyncOperations &ops) {
    const auto close = qScopeGuard([&] { db.close(); });
    if (const auto guarded = ops.guard(); !guarded.ok())
        return guarded;
    if (const auto error = db.open(mount); !error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::DatabaseUnreadable, mount);
    if (deviceName(db.playlists()) == name)
        return {};
    const auto count = db.tracks().size();
    db.close();
    if (const auto result = ops.backup(); !result.ok())
        return result;
    if (const auto result = ops.guard(); !result.ok())
        return result;
    if (const auto result = ops.identity(); !result.ok())
        return result;
    if (const auto result = ops.guard(); !result.ok())
        return result;
    if (const auto error = db.open(mount, DatabaseMode::ReadWrite, guid); !error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::DatabaseUnreadable, mount);
    if (const auto error = db.setDeviceName(name); !error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::InvalidRequest, mount);
    if (const auto result = ops.guard(); !result.ok())
        return result;
    if (ops.publishing && !ops.publishing())
        return {u"Cancelled"_s, u"Cancelled"_s};
    if (const auto error = db.write(); !error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::WriteFailed, mount);
    db.close();
    if (const auto guarded = ops.mountGuard ? ops.mountGuard() : Result{}; !guarded.ok())
        return guarded;
    if (const auto error = db.open(mount); !error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::DatabaseUnreadable, mount);
    if (deviceName(db.playlists()) != name || db.tracks().size() != count)
        return {u"VerifyFailed"_s, u"The published iPod name or track count differs"_s};
    db.close();
    if (const auto result = ops.commitPublication(); !result.ok())
        return result;
    return ops.verify(count);
}

Result executeSync(DeviceDatabase &db, const QString &mount, const QString &guid,
                   const SyncPlan &plan, const StagingSnapshot &staging,
                   const LastSyncRecord &previous, const Inputs &inputs,
                   const SyncOperations &ops) {
    struct Close {
        DeviceDatabase &db;
        ~Close() { db.close(); }
    } close{db};
    if (auto result = ops.guard(); !result.ok())
        return result;
    if (auto result = ops.backup(); !result.ok()) // 1. Backup before any write.
        return result;
    ops.progress(1);
    if (auto result = ops.guard(); !result.ok())
        return result;
    if (auto result = ops.identity(); !result.ok()) // 2. Seed identity.
        return result;
    ops.progress(2);
    if (auto result = ops.guard(); !result.ok())
        return result;
    if (const auto error = db.open(mount, DatabaseMode::ReadWrite, guid); !error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::DatabaseUnreadable, mount);
    auto uncertain = ops.uncertainPlaylists;
    for (auto it = ops.playlists.cbegin(); it != ops.playlists.cend(); ++it) {
        if (!uncertainPlaylistMembers(it.value(), staging, plan.uncertainRegions).isEmpty())
            uncertain.insert(it.key());
    }
    auto record = nextRecord(plan, staging, previous);
    const auto activity = [&](SyncActivity phase, uint done = 0, uint total = 0,
                              const QString &current = {}) {
        if (ops.activity)
            ops.activity(phase, done, total, current);
    };
    activity(SyncActivity::CopyMedia, 0, uint(inputs.size()));
    const auto copy = [&](const QString &path, quint64 dbid) -> Result {
        if (auto result = ops.guard(); !result.ok())
            return result;
        if (!inputs.contains(path))
            return {u"Failed"_s, u"Missing prepared input: "_s + path};
        if (ops.copyProgress)
            ops.copyProgress(path, CopyEvent::Copying);
        const auto change =
            dbid ? db.updateTrack(dbid, inputs.value(path)) : db.addTrack(inputs.value(path));
        if (!change.error.isEmpty() || change.dbid == 0)
            return deviceFailureResult(change.error, DeviceFailure::WriteFailed, mount);
        if (auto result = ops.journalRetired(change.retiredMediaPath); !result.ok())
            return result;
        record.insert(path, {change.dbid, staging.value(path).fingerprint});
        if (ops.copyProgress)
            ops.copyProgress(path, CopyEvent::Added);
        return {};
    };
    for (const auto &path : plan.adds) { // 3. Copy all new media.
        if (auto result = copy(path, 0); !result.ok())
            return result;
    }
    for (auto it = plan.updates.begin(); it != plan.updates.end(); ++it) {
        if (auto result = copy(it.key(), it.value()); !result.ok())
            return result;
    }
    ops.progress(3);
    activity(SyncActivity::EditDatabase);
    uint removed = 0;
    for (const auto id : plan.removes) {
        activity(SyncActivity::EditDatabase, removed++, uint(plan.removes.size()),
                 QString::number(id));
        const auto change = db.removeTrack(id); // Removes DB refs, not files.
        if (!change.error.isEmpty())
            return deviceFailureResult(change.error, DeviceFailure::WriteFailed, mount);
        if (auto result = ops.journalRetired(change.retiredMediaPath); !result.ok())
            return result;
    }
    const auto expected = db.tracks().size();
    if (auto result = ops.guard(); !result.ok())
        return result;
    PlaylistIds playlistIds;
    QList<DatabasePlaylist> expectedLists;
    QSet<quint64> removedLists;
    if (auto result = applyPlaylists(db, ops, staging, record, playlistIds, expectedLists,
                                     removedLists, uncertain);
        !result.ok())
        return result;
    if (auto result = ops.guard(); !result.ok())
        return result;
    if (ops.publishing && !ops.publishing())
        return {u"Cancelled"_s, u"Cancelled"_s};
    activity(SyncActivity::PublishDatabase);
    if (const auto error = db.write(); !error.isEmpty()) // 4. Publish the database.
        return deviceFailureResult(error, DeviceFailure::WriteFailed, mount);
    db.close();
    ops.progress(4);

    // After publication, finish the consistency checks and record even if Cancel arrives.
    activity(SyncActivity::VerifyDatabase);
    // Before unlinking, read the published DB, not the in-memory plan, for live references.
    if (ops.mountGuard) {
        if (auto result = ops.mountGuard(); !result.ok())
            return result;
    }
    if (const auto error = db.open(mount, DatabaseMode::ReadOnly); !error.isEmpty())
        return deviceFailureResult(error, DeviceFailure::DatabaseUnreadable, mount);
    const auto published = db.tracks();
    QSet<QString> referenced;
    if (published.size() != expected)
        return {u"VerifyFailed"_s, u"Published database track count differs from plan"_s};
    if (!verifyPlaylists(db.playlists(), expectedLists, removedLists))
        return {u"VerifyFailed"_s, u"Published iPod playlists differ from the plan"_s};
    uint checked = 0;
    for (const auto &track : published) {
        activity(SyncActivity::VerifyDatabase, checked++, uint(published.size()), track.tags.title);
        if (!track.filePresent || track.durationMs <= 0 || track.sizeBytes <= 0)
            return {u"VerifyFailed"_s, u"Published database references missing or invalid media"_s};
        referenced.insert(track.mediaPath.toCaseFolded());
    }
    db.close();
    if (const auto result = commitVerifiedPublication(ops, expected); !result.ok())
        return result;
    activity(SyncActivity::Clean);
    if (auto result = ops.removeFiles(referenced, expected);
        !result.ok()) // 5. Unlink retired media.
        return result;
    ops.progress(5);
    activity(SyncActivity::VerifyDatabase);
    if (auto result = ops.verify(expected); !result.ok()) // 6. Full M2 verification.
        return result;
    ops.progress(6);
    activity(SyncActivity::Record);
    if (auto result = ops.record(record); !result.ok()) // 7. Commit last-sync and flush.
        return result;
    if (ops.recordPlaylists) {
        if (auto result = ops.recordPlaylists(playlistIds); !result.ok())
            return result;
    }
    ops.progress(7);
    return {};
}

} // namespace iput::daemon
