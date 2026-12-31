// SPDX-License-Identifier: GPL-3.0-or-later
#include "sync.h"
#include "../media/ffmpeg_fixture.h"
#include "device/device_identity.h"
#include "device/gpod_database.h"
#include "device/verify_device.h"
#include "media/conversion_cache.h"
#include "media/probe.h"
#include "presentation.h"
#include "planner/planner.h"
#include "staging/staging_folder.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QSet>
#include <QTemporaryDir>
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
        if (failOpen == calls.last())
            return u"open failed"_s;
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
    QString setDeviceName(const QString &name) override {
        calls.append(u"rename"_s);
        if (renameFails)
            return u"rename failed"_s;
        lists[10] = {10, name, {1, 2}, true};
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
        if (wrongName && publishedLists.contains(10))
            publishedLists[10].name = u"Wrong name"_s;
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
    bool renameFails = false;
    bool wrongName = false;
    QString failOpen;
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
    void renameOrder();
    void renameFailures_data();
    void renameFailures();
    void renameSameNameDoesNotWrite();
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
    void keepsRejectedUpdateInPlaylist();
    void omitsRejectedAddFromPlaylist();
    void rejectedCandidates_data();
    void rejectedCandidates();
    void rejectedAssociationsOnlyRemoveExistingMissingRows();
    void preservesUncertainPlaylistsExceptForPlannedRemovals();
    void preservesPlaylistOrderAcrossUncertainRegionAndOrdinaryRemoval();
    void stagesOnlyNewIncompletePlaylists();
};

void SyncTest::renameOrder() {
    Fixture f;
    f.db.lists[10] = {10, u"Old iPod"_s, {1, 2}, true};
    f.db.publishedLists = f.db.lists;
    f.ops.publishing = [&] {
        f.calls.append(u"publishing"_s);
        return true;
    };
    QVERIFY(executeRenameIpod(f.db, u"/mount"_s, u"guid"_s, u"Blue iPod"_s, f.ops).ok());
    QCOMPARE(f.calls, (QStringList{u"open-read"_s, u"backup"_s, u"identity"_s, u"open-write"_s,
                                   u"rename"_s, u"publishing"_s, u"write"_s, u"open-read"_s,
                                   u"commit-publication"_s, u"verify"_s}));
    QCOMPARE(f.expectedCount, 2);
    QCOMPARE(f.db.published.size(), 2);
    QCOMPARE(f.db.publishedLists.value(10).name, u"Blue iPod"_s);
    QVERIFY(f.saved.isEmpty());
    QVERIFY(f.deleted.isEmpty());
}

void SyncTest::renameFailures_data() {
    QTest::addColumn<QString>("boundary");
    for (const auto *key : {"guard", "open-read", "backup", "identity", "open-write", "rename",
                            "publishing", "write", "readback", "commit", "verify"})
        QTest::newRow(key) << QString::fromLatin1(key);
}

void SyncTest::renameFailures() {
    QFETCH(QString, boundary);
    Fixture f;
    f.db.lists[10] = {10, u"Old iPod"_s, {1, 2}, true};
    f.db.publishedLists = f.db.lists;
    const Result failure{u"Injected"_s, u"Stop here"_s};
    f.ops.guard = [&] { return boundary == u"guard" ? failure : Result{}; };
    f.ops.backup = [&] { return boundary == u"backup" ? failure : Result{}; };
    f.ops.identity = [&] { return boundary == u"identity" ? failure : Result{}; };
    f.ops.publishing = [&] { return boundary != u"publishing"; };
    f.ops.commitPublication = [&] { return boundary == u"commit" ? failure : Result{}; };
    f.ops.verify = [&](qsizetype) { return boundary == u"verify" ? failure : Result{}; };
    f.db.failOpen = boundary.startsWith(u"open-") ? boundary : QString{};
    f.db.renameFails = boundary == u"rename";
    f.db.writeFails = boundary == u"write";
    f.db.wrongName = boundary == u"readback";
    QVERIFY(!executeRenameIpod(f.db, u"/mount"_s, u"guid"_s, u"Blue iPod"_s, f.ops).ok());
    QVERIFY(!f.db.writable);
    QVERIFY(f.saved.isEmpty());
    QVERIFY(f.deleted.isEmpty());
}

void SyncTest::renameSameNameDoesNotWrite() {
    Fixture f;
    f.db.publishedLists[10] = {10, u"Blue iPod"_s, {1, 2}, true};
    QVERIFY(executeRenameIpod(f.db, u"/mount"_s, u"guid"_s, u"Blue iPod"_s, f.ops).ok());
    QCOMPARE(f.calls, QStringList{u"open-read"_s});
}

void SyncTest::stagesOnlyNewIncompletePlaylists() {
    QCOMPARE(playlistStageDecision(false, false, false), PlaylistStageDecision::Write);
    QCOMPARE(playlistStageDecision(true, false, true), PlaylistStageDecision::Write);
    QCOMPARE(playlistStageDecision(false, true, true), PlaylistStageDecision::WritePartial);
    QCOMPARE(playlistStageDecision(true, true, true), PlaylistStageDecision::Preserve);
    QCOMPARE(playlistStageDecision(true, true, false), PlaylistStageDecision::Preserve);
    QCOMPARE(playlistStageDecision(false, true, false), PlaylistStageDecision::Reject);
}

void SyncTest::keepsRejectedUpdateInPlaylist() {
    Fixture f;
    f.plan.updates.clear();
    f.inputs.remove(u"changed"_s);
    f.ops.rejectedUpdates.insert(u"changed"_s);
    f.ops.playlists.insert(u"playlist"_s, {u"Mix"_s, {u"changed"_s, u"new"_s, u"changed"_s}});
    QVERIFY(f.run().ok());
    QVERIFY(!f.calls.contains(u"copy-update"_s));
    QCOMPARE(f.db.published.value(1).mediaPath, u"/old"_s);
    QCOMPARE(f.saved.value(u"changed"_s).dbid, quint64(1));
    QCOMPARE(f.saved.value(u"changed"_s).fingerprint, QByteArray("old hash"));
    QCOMPARE(f.db.publishedLists.value(100).trackIds, (QList<quint64>{1, 3, 1}));
}

void SyncTest::omitsRejectedAddFromPlaylist() {
    Fixture f;
    f.plan.adds.clear();
    f.inputs.remove(u"new"_s);
    f.ops.playlists.insert(u"playlist"_s, {u"Mix"_s, {u"changed"_s, u"new"_s, u"changed"_s}});
    QVERIFY(f.run().ok());
    QVERIFY(!f.calls.contains(u"copy-add"_s));
    QVERIFY(!f.saved.contains(u"new"_s));
    QCOMPARE(f.db.publishedLists.value(100).trackIds, (QList<quint64>{1, 1}));
}

void SyncTest::rejectedCandidates_data() {
    QTest::addColumn<bool>("preflight");
    QTest::newRow("scan-known rejections") << false;
    QTest::newRow("prepared media rejections") << true;
}

void SyncTest::rejectedAssociationsOnlyRemoveExistingMissingRows() {
    const auto missing = u"Music/Missing.mp3"_s;
    const auto alias = u"Music/Alias.mp3"_s;
    const auto absent = u"Music/Absent.mp3"_s;
    const auto reason = u"Rejected artwork"_s;
    const StagingItem rejected{"new", 10, 100, true, reason, false, reason};
    StagingSnapshot staging{{missing, rejected}, {alias, rejected}, {absent, rejected}};
    const LastSyncRecord previous{{missing, {1, "old"}}, {alias, {1, "old"}}, {absent, {2, "new"}}};
    DatabaseTrack row;
    row.dbid = 1;
    row.filePresent = false;
    SyncPlan plan;
    PreparedSync prepared;
    QVERIFY(prepareSyncInputs(u"/staging"_s, u"/unused"_s, plan, staging, previous, {{1, row}}, {},
                              prepared)
                .ok());
    QCOMPARE(plan.removes, QList<quint64>{1});
    const auto record = nextRecord(plan, staging, previous);
    QVERIFY(!record.contains(missing) && !record.contains(alias));
    QVERIFY(playlistTrackIds({absent, missing, alias}, record, staging, prepared.rejectedUpdates)
                .isEmpty());
    QCOMPARE(prepared.skips.skipped.size(), 3);
    QCOMPARE(prepared.skips.skipped.first().id, absent);
    QCOMPARE(prepared.skips.skipped.first().reason, reason);
}

void SyncTest::rejectedCandidates() {
    QFETCH(bool, preflight);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir mount(dir.filePath(u"device"_s)), root(dir.filePath(u"staging"_s));
    const auto scratch = dir.filePath(u"work"_s);
    QVERIFY(mount.mkpath(u"iPod_Control/iTunes"_s));
    QVERIFY(mount.mkpath(u"iPod_Control/Music/F00"_s));
    QVERIFY(mount.mkpath(u"iPod_Control/Artwork"_s));
    QVERIFY(QDir().mkpath(scratch));
    const auto guid = u"000A27000000F00D"_s;
    QFile identity(QFINDTESTDATA("../fixtures/SysInfoExtended"));
    QVERIFY(identity.open(QIODevice::ReadOnly));
    const auto raw = identity.readAll();
    QCOMPARE(writeIdentityFiles(mount.path(), raw, parseIdentity(raw, guid)), QString());

    const auto addedBad = preflight ? u"Music/A-Bad.mp3"_s : u"Music/A-Bad.mpga"_s;
    const auto good = u"Music/B-Good.mp3"_s;
    const auto old = u"Music/Old.mp3"_s;
    const auto repair = u"Music/Repair.mp3"_s;
    const auto unchanged = u"Music/Unchanged.mp3"_s;
    const auto playlist = u"Playlists/List.m3u8"_s;
    ProbeResult cleanProbe;
    StagingMedia media;
    if (preflight) {
        // Simulate a scan that did not observe the embedded art, including in ffprobe.
        media.readers.probe = [&](const QString &) { return cleanProbe; };
        media.readers.tags = [](const QString &path, Container container) {
            auto tags = readTags(path, container);
            if (tags)
                tags->cover.clear();
            return tags;
        };
    }
    StagingFolder staging(root.path(), media);
    QVERIFY(staging.initialize({guid, {}, {}}));
    QVERIFY(root.mkpath(u"Music"_s));
    const auto song = [&](const QString &path, const QString &title, int frequency) {
        QByteArray error;
        const auto ok = iput::test::ffmpeg(
            {u"-f"_s, u"lavfi"_s, u"-i"_s,
             u"sine=frequency=%1:sample_rate=44100:duration=0.4"_s.arg(frequency), u"-c:a"_s,
             u"libmp3lame"_s, u"-metadata"_s, u"title="_s + title, path},
            error);
        if (!ok)
            qWarning().noquote() << error;
        return ok;
    };
    const auto malformedJpeg = QByteArray::fromHex("ffd8ff00ffd9");
    const auto seed = dir.filePath(u"seed.mp3"_s);
    GpodDatabase db;
    QCOMPARE(db.open(mount.path(), DatabaseMode::CreateNew, guid), QString());
    LastSyncRecord previous;
    QMap<QString, QString> oldMedia;
    for (const auto &path : {old, repair, unchanged}) {
        const auto staged = root.filePath(path);
        QVERIFY(song(staged, path, 300 + previous.size() * 100));
        const auto tags = readTags(staged);
        QVERIFY(tags);
        const auto change = db.addTrack({tags->tags, 400, staged, {}});
        QCOMPARE(change.error, QString());
        QVERIFY(change.dbid);
        previous.insert(path, {change.dbid, sha256File(staged)});
        if (path != unchanged) {
            auto replacement = tags->tags;
            replacement.title = u"Rejected replacement"_s;
            QVERIFY(writeTagsReplacingCover(staged, replacement, malformedJpeg));
        }
    }
    const auto priorList = db.setPlaylist(
        0, u"List"_s,
        {previous.value(unchanged).dbid, previous.value(old).dbid, previous.value(repair).dbid});
    QCOMPARE(priorList.error, QString());
    QVERIFY(priorList.id);
    QCOMPARE(db.write(), QString());
    for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
        for (const auto &track : db.tracks()) {
            if (track.dbid == it->dbid)
                oldMedia.insert(it.key(), track.mediaPath);
        }
    }
    db.close();
    QCOMPARE(oldMedia.size(), 3);
    QVERIFY(QFile::remove(oldMedia.value(repair)));
    QVERIFY(staging.writeLastSync(previous));
    QVERIFY(song(seed, u"Rejected add"_s, 700));
    if (preflight) {
        const auto tags = readTags(seed);
        QVERIFY(tags);
        QVERIFY(writeTagsReplacingCover(seed, tags->tags, malformedJpeg));
    }
    QVERIFY(QFile::rename(seed, root.filePath(addedBad)));
    QVERIFY(song(root.filePath(good), u"Good add"_s, 800));

    QString error;
    if (preflight) {
        cleanProbe = runProbe(root.filePath(good), &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(cleanProbe.container, Container::Mp3);
    }
    auto snapshot = staging.scan(&error);
    QVERIFY2(snapshot, qPrintable(error));
    const auto artReason = u"Cover art could not be read"_s;
    const auto addReason =
        preflight ? artReason : u"Invalid iPod-ready media file: %1"_s.arg(root.filePath(addedBad));
    const QMap<QString, QString> reasons{
        {old, artReason}, {repair, artReason}, {addedBad, addReason}};
    for (auto it = reasons.cbegin(); it != reasons.cend(); ++it) {
        QVERIFY(snapshot->contains(it.key()));
        QCOMPARE(snapshot->value(it.key()).conversionReason, preflight ? QString() : it.value());
    }
    QVERIFY(playableStagingTrack(snapshot->value(good)));
    QVERIFY(playableStagingTrack(snapshot->value(unchanged)));

    QCOMPARE(db.open(mount.path(), DatabaseMode::ReadOnly), QString());
    QMap<quint64, DatabaseTrack> tracks;
    DeviceSnapshot device;
    device.freeBytes = 1'000'000;
    for (const auto &track : db.tracks()) {
        tracks.insert(track.dbid, track);
        device.tracks.insert(track.dbid, {track.mediaPath, {}, track.filePresent});
    }
    db.close();
    const auto repairId = previous.value(repair).dbid;
    QVERIFY(tracks.contains(repairId) && !tracks.value(repairId).filePresent);
    auto plan = planSync(previous, *snapshot, device);
    QCOMPARE(plan.updates.contains(repair), preflight);
    QCOMPARE(plan.updates.contains(old), preflight);
    QCOMPARE(plan.adds.contains(addedBad), preflight);
    QVERIFY(plan.adds.contains(good));

    PreparedSync prepared;
    const auto preparation =
        prepareSyncInputs(root.path(), scratch, plan, *snapshot, previous, tracks, {}, prepared);
    QVERIFY2(preparation.ok(), qPrintable(preparation.message));
    QCOMPARE(prepared.inputs.keys(), QStringList{good});
    const auto musicFiles = [&] {
        QSet<QString> paths;
        QDirIterator it(mount.filePath(u"iPod_Control/Music"_s), QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            paths.insert(it.next());
        return paths;
    };
    const auto before = musicFiles();
    QStringList retirements;
    QList<uint> steps;
    QList<qsizetype> verifiedCounts;
    SyncOperations ops;
    ops.backup = ops.identity = ops.guard = ops.commitPublication = [] { return Result{}; };
    ops.playlists = {{playlist, {u"List"_s, {unchanged, old, repair, addedBad, good}}}};
    ops.previousPlaylists = {{playlist, priorList.id}};
    ops.rejectedUpdates = prepared.rejectedUpdates;
    ops.journalRetired = [&](const QString &path) {
        retirements.append(path);
        return Result{};
    };
    ops.removeFiles = [&](const QSet<QString> &, qsizetype) {
        for (const auto &path : retirements) {
            if (!path.isEmpty() && !QFile::remove(path))
                return Result{u"Failed"_s, u"Unexpected retirement: "_s + path};
        }
        return Result{};
    };
    ops.verify = [&](qsizetype count) {
        verifiedCounts.append(count);
        return verifyDevice(mount.path(), count).ok()
                   ? Result{}
                   : Result{u"VerifyFailed"_s, u"Readback failed"_s};
    };
    ops.record = [&](const LastSyncRecord &record) {
        return staging.writeLastSync(record, &error) ? Result{} : Result{u"Failed"_s, error};
    };
    ops.progress = [&](uint step) { steps.append(step); };
    const auto run =
        executeSync(db, mount.path(), guid, plan, *snapshot, previous, prepared.inputs, ops);
    QVERIFY2(run.ok(), qPrintable(run.code + u": "_s + run.message));
    QCOMPARE(plan.removes, QList<quint64>{repairId});
    // Neither the good add nor the missing-file removal returned a path to unlink.
    QCOMPARE(retirements, (QStringList{QString(), QString()}));
    QCOMPARE(verifiedCounts, (QList<qsizetype>{3, 3}));
    QCOMPARE(steps, (QList<uint>{1, 2, 3, 4, 5, 6, 7}));
    const auto outcome = outcomeResult(prepared.skips, u"DeviceAdmissionSkipped"_s, 1,
                                       OutcomeDetailDestination::Message);
    QVERIFY(outcome.ok());
    QCOMPARE(outcome.skippedCount, 3u);
    for (auto it = reasons.cbegin(); it != reasons.cend(); ++it) {
        const auto prefix = it.key() == repair
                                ? u"removed from the iPod's list because its old copy was missing "
                                  "and the new version can't be added: "_s
                                : QString();
        QVERIFY2(outcome.message.contains(QFileInfo(it.key()).fileName() + u": "_s + prefix +
                                          it.value() + u" (%1)"_s.arg(root.filePath(it.key()))),
                 qPrintable(outcome.message));
    }

    const auto recorded = staging.readLastSync(&error);
    QVERIFY2(recorded, qPrintable(error));
    QCOMPARE(recorded->keys(), (QStringList{good, old, unchanged}));
    for (const auto &path : {old, unchanged}) {
        QCOMPARE(recorded->value(path).dbid, previous.value(path).dbid);
        QCOMPARE(recorded->value(path).fingerprint, previous.value(path).fingerprint);
        QCOMPARE(sha256File(oldMedia.value(path)), previous.value(path).fingerprint);
    }
    QVERIFY(!QFileInfo::exists(oldMedia.value(repair)));
    QVERIFY((before - musicFiles()).isEmpty());
    QCOMPARE((musicFiles() - before).size(), 1);
    QCOMPARE(recorded->value(good).fingerprint, sha256File(root.filePath(good)));
    QCOMPARE(db.open(mount.path(), DatabaseMode::ReadOnly), QString());
    QMap<quint64, DatabaseTrack> published;
    for (const auto &track : db.tracks())
        published.insert(track.dbid, track);
    QVERIFY(!published.contains(repairId));
    QCOMPARE(published.size(), 3);
    const auto goodId = recorded->value(good).dbid;
    QCOMPARE(sha256File(published.value(goodId).mediaPath), recorded->value(good).fingerprint);
    for (const auto &list : db.playlists()) {
        if (list.id == priorList.id) {
            QCOMPARE(list.trackIds, (QList<quint64>{previous.value(unchanged).dbid,
                                                    previous.value(old).dbid, goodId}));
            return;
        }
    }
    QFAIL("Published playlist not found");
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
    f.ops.publishing = [&] {
        publishing = true;
        return true;
    };
    const auto result = f.run();
    QVERIFY(!result.ok());
    QCOMPARE(result.code, deviceFailureKey(DeviceFailure::WriteFailed));
    QCOMPARE(result.message, deviceReason(DeviceFailure::WriteFailed));
    QVERIFY(!result.message.contains(u"write failed"));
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
