// SPDX-License-Identifier: GPL-3.0-or-later
#include "sync.h"
#include "library/m3u8.h"
#include "planner/planner.h"

#include <QSet>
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

PlaylistStageDecision playlistStageDecision(bool existing, bool failedMembers) {
    if (!failedMembers)
        return PlaylistStageDecision::Write;
    return existing ? PlaylistStageDecision::Preserve : PlaylistStageDecision::WritePartial;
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

LastSyncRecord nextRecord(const SyncPlan &plan, const StagingSnapshot &staging,
                          const LastSyncRecord &previous) {
    auto record = previous;
    for (auto it = record.begin(); it != record.end();) {
        if (!staging.contains(it.key()) && !isUncertainStagingPath(it.key(), plan.uncertainRegions))
            it = record.erase(it);
        else
            ++it;
    }
    for (auto it = plan.unchanged.begin(); it != plan.unchanged.end(); ++it)
        record.insert(it.key(), {it.value(), staging.value(it.key()).fingerprint});
    return record;
}

QList<quint64> playlistTrackIds(const QStringList &members, const LastSyncRecord &record,
                                const StagingSnapshot &staging) {
    QList<quint64> ids;
    for (const auto &path : members) {
        const auto item = staging.constFind(path);
        const auto track = record.constFind(path);
        if (item != staging.cend() && track != record.cend() && track->dbid &&
            playableStagingTrack(*item) && track->fingerprint == item->fingerprint)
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
        const auto tracks = playlistTrackIds(it->members, record, staging);
        if (former.master || former.special)
            return {u"Failed"_s, u"Staging playlist ID refers to a protected iPod playlist"_s};
        auto id = former.id;
        if (!id || former.name != it->name || former.trackIds != tracks) {
            const auto changed = db.setPlaylist(id, it->name, tracks);
            if (!changed.error.isEmpty() || !changed.id)
                return {u"Failed"_s, changed.error};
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
            return {u"Failed"_s, error};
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
        return {u"Failed"_s, error};
    auto uncertain = ops.uncertainPlaylists;
    for (auto it = ops.playlists.cbegin(); it != ops.playlists.cend(); ++it) {
        if (!uncertainPlaylistMembers(it.value(), staging, plan.uncertainRegions).isEmpty())
            uncertain.insert(it.key());
    }
    auto record = nextRecord(plan, staging, previous);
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
            return {u"Failed"_s, change.error};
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
    for (const auto id : plan.removes) {
        const auto change = db.removeTrack(id); // Removes DB refs, not files.
        if (!change.error.isEmpty())
            return {u"Failed"_s, change.error};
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
    if (ops.publishing)
        ops.publishing();
    if (const auto error = db.write(); !error.isEmpty()) // 4. Publish the database.
        return {u"Failed"_s, error};
    db.close();
    ops.progress(4);

    // After publication, finish the consistency checks and record even if Cancel arrives.
    // Before unlinking, read the published DB, not the in-memory plan, for live references.
    if (ops.mountGuard) {
        if (auto result = ops.mountGuard(); !result.ok())
            return result;
    }
    if (const auto error = db.open(mount, DatabaseMode::ReadOnly); !error.isEmpty())
        return {u"VerifyFailed"_s, error};
    const auto published = db.tracks();
    QSet<QString> referenced;
    if (published.size() != expected)
        return {u"VerifyFailed"_s, u"Published database track count differs from plan"_s};
    if (!verifyPlaylists(db.playlists(), expectedLists, removedLists))
        return {u"VerifyFailed"_s, u"Published iPod playlists differ from the plan"_s};
    for (const auto &track : published) {
        if (!track.filePresent || track.durationMs <= 0 || track.sizeBytes <= 0)
            return {u"VerifyFailed"_s, u"Published database references missing or invalid media"_s};
        referenced.insert(track.mediaPath.toCaseFolded());
    }
    db.close();
    if (const auto result = commitVerifiedPublication(ops, expected); !result.ok())
        return result;
    if (auto result = ops.removeFiles(referenced, expected);
        !result.ok()) // 5. Unlink retired media.
        return result;
    ops.progress(5);
    if (auto result = ops.verify(expected); !result.ok()) // 6. Full M2 verification.
        return result;
    ops.progress(6);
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
