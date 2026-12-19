// SPDX-License-Identifier: GPL-3.0-or-later
#include "sync.h"
#include "planner/planner.h"

#include <QSet>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::daemon;
using namespace iput::core;

namespace {
class FakeDatabase : public DeviceDatabase {
public:
    explicit FakeDatabase(QStringList &calls) : calls(calls) {
        rows = {{1, track(1, u"/old"_s)}, {2, track(2, u"/retired"_s)}};
        published = rows;
    }

    QString open(const QString &, DatabaseMode mode, const QString &) override {
        writable = mode == DatabaseMode::ReadWrite;
        calls.append(writable ? u"open-write"_s : u"open-read"_s);
        return {};
    }
    QList<DatabaseTrack> tracks() const override {
        return writable ? rows.values() : published.values();
    }
    QList<DatabasePlaylist> playlists() const override {
        return (writable ? lists : publishedLists).values();
    }
    PlaylistChange setPlaylist(quint64 id, const QString &name,
                               const QList<quint64> &tracks) override {
        if (!id)
            id = 100;
        lists.insert(id, {id, name, tracks});
        calls.append(u"set-playlist"_s);
        return {id, {}};
    }
    QString removePlaylist(quint64 id) override {
        lists.remove(id);
        calls.append(u"remove-playlist"_s);
        return {};
    }
    TrackChange addTrack(const TrackInput &) override {
        calls.append(u"copy-add"_s);
        rows.insert(3, track(3, u"/new"_s));
        return {3, {}, {}};
    }
    TrackChange updateTrack(quint64 id, const TrackInput &) override {
        calls.append(u"copy-update"_s);
        rows[id] = track(id, u"/replacement"_s);
        return {id, u"/old"_s, {}};
    }
    TrackChange removeTrack(quint64 id) override {
        calls.append(u"detach-row"_s);
        for (auto &list : lists)
            list.trackIds.removeAll(id);
        return {id, rows.take(id).mediaPath, {}};
    }
    QString write() override {
        calls.append(u"write"_s);
        if (writeFails)
            return u"write failed"_s;
        published = rows;
        publishedLists = lists;
        if (wrongPlaylistOrder && publishedLists.contains(100))
            publishedLists[100].trackIds = {1, 3};
        if (missingPublishedMedia)
            published[3].filePresent = false;
        return {};
    }
    void close() override { writable = false; }

    static DatabaseTrack track(quint64 id, const QString &path) {
        DatabaseTrack row;
        row.dbid = id;
        row.mediaPath = path;
        row.sizeBytes = 10;
        row.durationMs = 100;
        return row;
    }

    QStringList &calls;
    QMap<quint64, DatabaseTrack> rows, published;
    QMap<quint64, DatabasePlaylist> lists, publishedLists;
    bool writable = false;
    bool writeFails = false;
    bool missingPublishedMedia = false;
    bool wrongPlaylistOrder = false;
};

class Fixture {
public:
    Fixture() : db(calls) {
        plan.adds = {u"new"_s};
        plan.updates = {{u"changed"_s, 1}};
        plan.removes = {2};
        staging = {{u"new"_s, {"new hash", 10, 100}}, {u"changed"_s, {"changed hash", 10, 100}}};
        previous = {{u"removed"_s, {2, "removed hash"}}, {u"changed"_s, {1, "old hash"}}};
        inputs = {{u"new"_s, {}}, {u"changed"_s, {}}};
        ops.guard = [this] { return cancel ? cancelledResult() : Result{}; };
        ops.backup = [this] {
            calls.append(u"backup"_s);
            return backupFails ? Result{u"Failed"_s, u"backup failed"_s} : Result{};
        };
        ops.identity = [this] {
            calls.append(u"identity"_s);
            return Result{};
        };
        ops.journalRetired = [this](const QString &retired) {
            if (!retired.isEmpty())
                journal.insert(retired);
            return Result{};
        };
        ops.removeFiles = [this](const QSet<QString> &referenced, qsizetype) {
            calls.append(u"delete"_s);
            deleted = journal - referenced;
            return Result{};
        };
        ops.verify = [this](qsizetype count) {
            calls.append(u"verify"_s);
            expectedCount = count;
            return verifyFails ? Result{u"VerifyFailed"_s, u"bad cache"_s} : Result{};
        };
        ops.commitPublication = [this] {
            calls.append(u"commit-publication"_s);
            return Result{};
        };
        ops.record = [this](const LastSyncRecord &record) {
            calls.append(u"record"_s);
            saved = record;
            return Result{};
        };
        ops.progress = [this](uint step) { cancel |= step == cancelAfter; };
    }

    Result run() {
        return executeSync(db, u"/mount"_s, u"guid"_s, plan, staging, previous, inputs, ops);
    }
    static Result cancelledResult() { return {u"Cancelled"_s, {}}; }

    QStringList calls;
    FakeDatabase db;
    SyncPlan plan;
    StagingSnapshot staging;
    LastSyncRecord previous, saved;
    Inputs inputs;
    SyncOperations ops;
    QSet<QString> journal, deleted;
    bool backupFails = false, verifyFails = false, cancel = false;
    uint cancelAfter = 0;
    qsizetype expectedCount = 0;
};
} // namespace

class SyncTest : public QObject {
    Q_OBJECT
private slots:
    void exactOrdering();
    void backupFailure();
    void writeFailure();
    void publishedMediaMissing();
    void verificationFailure();
    void failedVerificationDoesNotDeleteRetiredMedia();
    void publicationJournalTransitions();
    void cancelBeforeWrite();
    void cancelAfterWrite();
    void keepSkippedAssociations();
    void copiesReportRows();
    void syncsOrderedPlaylists();
    void rejectsPlaylistReadbackMismatch();
    void mountChangeStopsAtPhaseBoundary();
    void playlistProjectsPlayableConfirmedMembers();
    void preservesUncertainPlaylistsExceptForPlannedRemovals();
    void preservesPlaylistOrderAcrossUncertainRegionAndOrdinaryRemoval();
    void stagesOnlyNewIncompletePlaylists();
};

void SyncTest::stagesOnlyNewIncompletePlaylists() {
    QCOMPARE(playlistStageDecision(false, false), PlaylistStageDecision::Write);
    QCOMPARE(playlistStageDecision(true, false), PlaylistStageDecision::Write);
    QCOMPARE(playlistStageDecision(false, true), PlaylistStageDecision::WritePartial);
    QCOMPARE(playlistStageDecision(true, true), PlaylistStageDecision::Preserve);
}

void SyncTest::preservesUncertainPlaylistsExceptForPlannedRemovals() {
    Fixture f;
    const auto unreadable = u"Playlists/Unreadable.m3u8"_s;
    const auto member = u"Playlists/One unreadable member.m3u8"_s;
    f.db.rows.insert(4, FakeDatabase::track(4, u"/other"_s));
    f.db.rows.insert(5, FakeDatabase::track(5, u"/unrelated"_s));
    f.plan.removes.append(5);
    f.previous.insert(u"unrelated"_s, {5, "unrelated hash"});
    f.db.lists = {{91, {91, u"Unreadable"_s, {4, 2, 1, 4}}},
                  {92, {92, u"One unreadable member"_s, {1, 4, 2, 1}}}};
    f.ops.previousPlaylists = {{unreadable, 91}, {member, 92}};
    f.ops.uncertainPlaylists = {unreadable};
    f.ops.playlists.insert(member, {u"Replacement would shrink this"_s, {u"changed"_s, u"new"_s}});
    f.staging[u"changed"_s].uncertain = true;
    f.plan.updates.clear();
    QCOMPARE(uncertainPlaylistMembers(f.ops.playlists.value(member), f.staging),
             QStringList{u"changed"_s});
    PlaylistIds recorded;
    f.ops.recordPlaylists = [&](const PlaylistIds &ids) {
        recorded = ids;
        return Result{};
    };
    const auto result = f.run();
    QVERIFY2(result.ok(), qPrintable(result.message));
    QCOMPARE(f.db.publishedLists.value(91).trackIds, (QList<quint64>{4, 1, 4}));
    QCOMPARE(f.db.publishedLists.value(92).trackIds, (QList<quint64>{1, 4, 1}));
    QCOMPARE(f.db.publishedLists.value(92).name, u"One unreadable member"_s);
    QCOMPARE(recorded, f.ops.previousPlaylists);
    QVERIFY(f.db.published.contains(3));
    QVERIFY(!f.saved.contains(u"removed"_s));
    QVERIFY(!f.db.published.contains(2));
    QVERIFY(!f.db.published.contains(5));

    f.ops.uncertainPlaylists.clear();
    f.staging[u"changed"_s].uncertain = false;
    f.plan.unchanged = {{u"changed"_s, 1}, {u"new"_s, 3}};
    f.plan.adds.clear();
    f.plan.removes.clear();
    f.previous = f.saved;
    QVERIFY(f.run().ok());
    QCOMPARE(f.db.publishedLists.value(92).trackIds, (QList<quint64>{1, 3}));
    QVERIFY(!f.db.publishedLists.contains(91));
    QVERIFY(!f.db.published.contains(2));
}

void SyncTest::preservesPlaylistOrderAcrossUncertainRegionAndOrdinaryRemoval() {
    Fixture f;
    const auto a = u"Music/Album/A.mp3"_s;
    const auto b = u"Music/Readable/B.mp3"_s;
    const auto c = u"Music/Readable/C.mp3"_s;
    const auto path = u"Playlists/Test.m3u8"_s;
    f.previous = {{a, {1, "a"}}, {b, {2, "b"}}, {c, {4, "c"}}};
    f.staging = {{c, {"c", 10, 100}}};
    f.db.rows.insert(4, FakeDatabase::track(4, u"/unchanged"_s));
    f.db.lists.insert(93, {93, u"Original name"_s, {1, 2, 4}});
    f.ops.previousPlaylists = {{path, 93}};
    f.ops.playlists.insert(path, {u"Do not apply this name"_s, {c, a}});
    const DeviceSnapshot device{
        {{1, {u"/old"_s, "a"}}, {2, {u"/retired"_s, "b"}}, {4, {u"/unchanged"_s, "c"}}}, 100};
    const QList<UncertainStagingRegion> regions{{u"Music/Album"_s, u"Link"_s}};
    f.plan = planSync(f.previous, f.staging, device, regions);

    QCOMPARE(f.plan.removes, QList<quint64>{2});
    QVERIFY(f.run().ok());
    QCOMPARE(f.db.publishedLists.value(93).trackIds, (QList<quint64>{1, 4}));
    QCOMPARE(f.db.publishedLists.value(93).name, u"Original name"_s);
    QVERIFY(f.db.published.contains(1));
    QVERIFY(!f.db.published.contains(2));
    QCOMPARE(f.saved.value(a).dbid, 1u);
    QVERIFY(!f.saved.contains(b));
}

void SyncTest::exactOrdering() {
    Fixture f;
    QVERIFY(f.run().ok());
    const QStringList expected{
        u"backup"_s,     u"identity"_s, u"open-write"_s, u"copy-add"_s, u"copy-update"_s,
        u"detach-row"_s, u"write"_s,    u"open-read"_s,  u"verify"_s,   u"commit-publication"_s,
        u"delete"_s,     u"verify"_s,   u"record"_s};
    QCOMPARE(f.calls, expected);
    const QSet<QString> deleted{u"/old"_s, u"/retired"_s};
    QCOMPARE(f.deleted, deleted);
    QCOMPARE(f.expectedCount, 2);
    QCOMPARE(f.saved.value(u"changed"_s).fingerprint, QByteArray("changed hash"));
    QCOMPARE(f.saved.value(u"new"_s).dbid, 3u);
    QVERIFY(!f.saved.contains(u"removed"_s));
}

void SyncTest::backupFailure() {
    Fixture f;
    f.backupFails = true;
    QVERIFY(!f.run().ok());
    QCOMPARE(f.calls, QStringList{u"backup"_s});
}

void SyncTest::writeFailure() {
    Fixture f;
    f.db.writeFails = true;
    bool publishing = false;
    f.ops.publishing = [&] { publishing = true; };
    QVERIFY(!f.run().ok());
    QCOMPARE(f.calls.last(), u"write"_s);
    QVERIFY(publishing);
    QVERIFY(f.deleted.isEmpty());
    QVERIFY(f.saved.isEmpty());
}

void SyncTest::publishedMediaMissing() {
    Fixture f;
    f.db.missingPublishedMedia = true;
    QCOMPARE(f.run().code, u"VerifyFailed"_s);
    QCOMPARE(f.calls.last(), u"open-read"_s);
    QVERIFY(f.deleted.isEmpty());
    QVERIFY(f.saved.isEmpty());
}

void SyncTest::verificationFailure() {
    Fixture f;
    f.verifyFails = true;
    QCOMPARE(f.run().code, u"VerifyFailed"_s);
    QCOMPARE(f.calls.last(), u"verify"_s);
    QVERIFY(f.saved.isEmpty());
}

void SyncTest::failedVerificationDoesNotDeleteRetiredMedia() {
    Fixture f;
    f.verifyFails = true;
    QCOMPARE(f.run().code, u"VerifyFailed"_s);
    QVERIFY(!f.calls.contains(u"delete"_s));
    QVERIFY(f.deleted.isEmpty());
    QVERIFY(!f.calls.contains(u"commit-publication"_s));
}

void SyncTest::publicationJournalTransitions() {
    const auto final = u"iPod_Control/Music/F00/one.mp3"_s;
    const auto partial = final + u".iput-20261219T112233456-0123456789abcdef.partial"_s;
    const QByteArray bytes(32, 'a');
    const auto state = beginPublicationJournal({{u"Retired"_s, QJsonObject{{u"older"_s, true}}}},
                                               u"20261219T112233456"_s);
    const auto intent =
        updatePublicationCopy(state, CopyJournalUpdate::Intent, final, partial, bytes);
    QVERIFY(intent);
    const auto entry = [&](const QJsonObject &value) {
        return value.value(u"PendingPublication"_s)
            .toObject()
            .value(u"created"_s)
            .toObject()
            .value(final)
            .toObject();
    };
    QCOMPARE(entry(*intent).value(u"state"_s), u"intent"_s);
    QCOMPARE(entry(*intent).value(u"partial"_s), partial);
    QCOMPARE(entry(*intent).value(u"sha256"_s), QString::fromLatin1(bytes.toHex()));
    QVERIFY(!rollbackDeletesFinal(false, false, bytes, bytes));
    const auto published = updatePublicationCopy(*intent, CopyJournalUpdate::Published, final);
    QVERIFY(published);
    QCOMPARE(entry(*published).value(u"state"_s), u"published"_s);
    QVERIFY(rollbackDeletesFinal(true, false, bytes, bytes));
    QVERIFY(!rollbackDeletesFinal(true, true, bytes, bytes));
    QVERIFY(!rollbackDeletesFinal(true, false, QByteArray(32, 'b'), bytes));
    QCOMPARE(published->value(u"Retired"_s), state.value(u"Retired"_s));
    const auto rejected = updatePublicationCopy(*intent, CopyJournalUpdate::RejectedPartial, final);
    QVERIFY(rejected);
    QVERIFY(entry(*rejected).isEmpty());
    QVERIFY(!updatePublicationCopy(*published, CopyJournalUpdate::RejectedPartial, final));
}

void SyncTest::cancelBeforeWrite() {
    Fixture f;
    f.cancelAfter = 3;
    QCOMPARE(f.run().code, u"Cancelled"_s);
    QVERIFY(!f.calls.contains(u"write"_s));
    QVERIFY(f.deleted.isEmpty());
}

void SyncTest::cancelAfterWrite() {
    Fixture f;
    f.cancelAfter = 4;
    QVERIFY(f.run().ok());
    QCOMPARE(f.calls.last(), u"record"_s);
}

void SyncTest::keepSkippedAssociations() {
    const LastSyncRecord previous{{u"skip"_s, {8, "previous"}}, {u"remove"_s, {9, "old"}}};
    const StagingSnapshot staging{{u"skip"_s, {"incompatible"}}, {u"match"_s, {"matched"}}};
    SyncPlan plan;
    plan.unchanged.insert(u"match"_s, 10);
    const auto record = nextRecord(plan, staging, previous);
    QCOMPARE(record.value(u"skip"_s).fingerprint, QByteArray("previous"));
    QCOMPARE(record.value(u"match"_s).dbid, 10u);
    QVERIFY(!record.contains(u"remove"_s));
}

void SyncTest::copiesReportRows() {
    Fixture f;
    QStringList events;
    f.ops.copyProgress = [&](const QString &path, CopyEvent event) {
        events.append(path + (event == CopyEvent::Copying ? u":copying"_s : u":added"_s));
        QCOMPARE(f.calls.last(), event == CopyEvent::Copying
                                     ? (path == u"new"_s ? u"open-write"_s : u"copy-add"_s)
                                     : (path == u"new"_s ? u"copy-add"_s : u"copy-update"_s));
    };
    QVERIFY(f.run().ok());
    QCOMPARE(events, (QStringList{u"new:copying"_s, u"new:added"_s, u"changed:copying"_s,
                                  u"changed:added"_s}));
}

void SyncTest::syncsOrderedPlaylists() {
    Fixture f;
    const auto path = u"Playlists/Current.m3u8"_s;
    const auto removed = u"Playlists/Removed.m3u8"_s;
    f.ops.playlists.insert(path, {u"Current"_s, {u"new"_s, u"missing"_s, u"changed"_s, u"new"_s}});
    f.ops.previousPlaylists.insert(removed, 20);
    f.db.lists.insert(20, {20, u"Removed"_s, {1}});
    f.db.lists.insert(21, {21, u"Current"_s, {1}}); // Unmanaged, same title.
    PlaylistIds journal, recorded;
    bool beforeWrite = false, afterRecord = false;
    f.ops.journalPlaylists = [&](const PlaylistIds &ids) {
        journal = ids;
        beforeWrite = !f.calls.contains(u"write"_s);
        return Result{};
    };
    f.ops.recordPlaylists = [&](const PlaylistIds &ids) {
        recorded = ids;
        afterRecord = f.calls.last() == u"record"_s;
        return Result{};
    };
    QVERIFY(f.run().ok());
    QCOMPARE(journal, (PlaylistIds{{path, 100}, {removed, 20}}));
    QCOMPARE(recorded, (PlaylistIds{{path, 100}}));
    QVERIFY(beforeWrite && afterRecord);
    QCOMPARE(f.db.publishedLists.value(100).trackIds, (QList<quint64>{3, 1, 3}));
    QVERIFY(!f.db.publishedLists.contains(20));
    QCOMPARE(f.db.publishedLists.value(21).trackIds, (QList<quint64>{1}));
}

void SyncTest::rejectsPlaylistReadbackMismatch() {
    Fixture f;
    f.ops.playlists.insert(u"Playlists/Current.m3u8"_s, {u"Current"_s, {u"new"_s, u"changed"_s}});
    f.db.wrongPlaylistOrder = true;
    QCOMPARE(f.run().code, u"VerifyFailed"_s);
    QVERIFY(f.saved.isEmpty());
    QVERIFY(!f.calls.contains(u"delete"_s));
}

void SyncTest::mountChangeStopsAtPhaseBoundary() {
    for (uint phase : {1u, 2u, 3u, 4u}) {
        Fixture f;
        uint step = 0;
        f.ops.progress = [&](uint value) { step = value; };
        f.ops.mountGuard = [&] { return step == phase ? Result{u"NotConnected"_s, {}} : Result{}; };
        f.ops.guard = f.ops.mountGuard;
        QCOMPARE(f.run().code, u"NotConnected"_s);
        QCOMPARE(f.calls.contains(u"identity"_s), phase > 1);
        QCOMPARE(f.calls.contains(u"copy-add"_s), phase > 2);
        QCOMPARE(f.calls.contains(u"write"_s), phase > 3);
        QVERIFY(!f.calls.contains(u"delete"_s));
        QVERIFY(f.saved.isEmpty());
    }
}

void SyncTest::playlistProjectsPlayableConfirmedMembers() {
    const auto ready = u"ready"_s, skip = u"skip"_s, dirty = u"dirty"_s;
    const StagingSnapshot staged{{ready, {"match", 10, 100}},
                                 {skip, {"skip", 10, 100, true, u"codec"_s}},
                                 {dirty, {"new", 10, 100}}};
    const LastSyncRecord synced{{ready, {1, "match"}}, {skip, {2, "skip"}}, {dirty, {3, "old"}}};
    QCOMPARE(playlistTrackIds({ready, skip, dirty, ready}, synced, staged), (QList<quint64>{1, 1}));
}

QTEST_GUILESS_MAIN(SyncTest)
#include "tst_sync.moc"
