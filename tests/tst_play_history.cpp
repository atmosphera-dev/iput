// SPDX-License-Identifier: GPL-3.0-or-later
#include "history/play_history.h"
#include "library/sqlite_store.h"
#include "support/play-history.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <limits>

using namespace iput::core;
using namespace Qt::StringLiterals;
using namespace iput::test;

namespace {
DatabaseTrack song(quint64 id, quint32 plays = 0, quint32 skips = 0) {
    DatabaseTrack track;
    track.dbid = id;
    track.tags = {.title = u"Song"_s, .artists = {u"Artist"_s}, .album = u"Album"_s};
    track.durationMs = 120000;
    track.plays = {plays, skips, 1700000000, 1699999990, 1600000000, 60};
    return track;
}

bool writeCountsBytes(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

} // namespace

class PlayHistoryTest : public QObject {
    Q_OBJECT
private slots:
    void immutableSnapshot() {
        const QTemporaryDir dir;
        PlayHistory history(dir.filePath(u"plays.db"_s));
        const auto empty = history.snapshot();
        QVERIFY(empty);
        QVERIFY(!QFile::exists(history.path()));
        auto first = song(1, 5, 2);
        QVERIFY(history.observe(u"one"_s, {first}, {{1, {u"id"_s}}}, 200));
        auto old = history.snapshot();
        QVERIFY(old);
        auto other = song(2, 7, 3);
        other.plays.lastPlayed += 50;
        other.plays.added += 10;
        QVERIFY(history.observe(u"two"_s, {other}, {{2, {u"id"_s}}}, 300));
        auto readded = song(3, 4, 1);
        QVERIFY(history.observe(u"one"_s, {readded}, {{3, {u"id"_s}}}, 400));
        auto current = history.snapshot();
        QVERIFY(current);
        QCOMPARE(old->libraryPlays(u"id"_s, {}, 0).plays, 5u);
        QCOMPARE(current->libraryPlays(u"id"_s, {}, 0).plays, 16u);
        QCOMPARE(current->libraryPlays({}, first.tags, first.durationMs).plays, 16u);
        QCOMPARE(current->devicePlays(u"one"_s, 1).plays, 9u);
        QCOMPARE(current->devicePlays(u"one"_s, 3).plays, 9u);
        QCOMPARE(current->devicePlays(u"two"_s, 0, {u"id"_s}).plays, 7u);
        QCOMPARE(current->devicePlays(u"two"_s, 2).added, other.plays.added);
        QCOMPARE(current->libraryPlays(u"id"_s, {}, 0).skips, 6u);
        QCOMPARE(current->libraryPlays(u"id"_s, {}, 0).lastPlayed, other.plays.lastPlayed);
        QVERIFY(QFile::remove(history.path()));
        QCOMPARE(current->devicePlays(u"one"_s, 1).plays, 9u); // No SQLite during lookup.
        QCOMPARE(current->libraryPlays(u"id"_s, {}, 0).plays, 16u);
        QCOMPARE(PlaySnapshot().libraryPlays({}, {}, 0).plays, 0u);
    }
    void snapshotRefusesInvalidStore() {
        const QTemporaryDir dir;
        const auto path = dir.filePath(u"plays.db"_s);
        {
            detail::SqliteStore db(path);
            QVERIFY(db.exec("PRAGMA user_version=2"));
        }
        QString error;
        QVERIFY(!PlayHistory(path).snapshot(&error));
        QVERIFY(!error.isEmpty());
        {
            detail::SqliteStore db(path);
            auto version = db.prepare("PRAGMA user_version");
            QCOMPARE(sqlite3_step(version.get()), SQLITE_ROW);
            QCOMPARE(sqlite3_column_int(version.get(), 0), 2);
            QVERIFY(db.exec("PRAGMA user_version=1")); // Tables missing: not an empty success.
        }
        QVERIFY(!PlayHistory(path).snapshot(&error));
        QVERIFY(!error.isEmpty());
    }
    void rollbackObservationDecision() {
        const QTemporaryDir dir;
        const auto current = dir.filePath(u"current"_s), backup = dir.filePath(u"backup"_s);
        QVERIFY(shouldObserveBeforeRollback(current, backup));
        QVERIFY(writeCountsBytes(current, "same"));
        QVERIFY(shouldObserveBeforeRollback(current, backup));
        QVERIFY(writeCountsBytes(backup, "same"));
        QVERIFY(!shouldObserveBeforeRollback(current, backup));
        QVERIFY(writeCountsBytes(backup, "different length"));
        QVERIFY(shouldObserveBeforeRollback(current, backup));
        QVERIFY(writeCountsBytes(backup, "some")); // Same length, different bytes.
        QVERIFY(shouldObserveBeforeRollback(current, backup));
        QVERIFY(writeCountsBytes(current, {}));
        QVERIFY(writeCountsBytes(backup, {}));
        QVERIFY(!shouldObserveBeforeRollback(current, backup));
        QByteArray bytes(8 * 1024 * 1024, 'x');
        QVERIFY(writeCountsBytes(current, bytes));
        QVERIFY(writeCountsBytes(backup, bytes));
        QVERIFY(!shouldObserveBeforeRollback(current, backup));
        bytes.back() = 'y';
        QVERIFY(writeCountsBytes(backup, bytes));
        QVERIFY(shouldObserveBeforeRollback(current, backup));
        QVERIFY(QFile::remove(current));
        QVERIFY(shouldObserveBeforeRollback(current, backup));
        QVERIFY(QFile::link(backup, current));
        QVERIFY(shouldObserveBeforeRollback(current, backup)); // Never follow unsafe inputs.
    }

    void counters() {
        const TrackPlays initial{10, 3, 100, 90, 50, 80};
        auto first = countPlays(std::nullopt, initial);
        QCOMPARE(first.plays, 10u);
        QCOMPARE(first.skips, 3u);
        QCOMPARE(first.newPlays, 10u);
        QVERIFY(first.record && first.isStart);
        PlayCounters previous{initial, first.plays, first.skips, 200};
        auto same = countPlays(previous, initial);
        QVERIFY(!same.record && !same.isStart);
        auto higher = initial;
        higher.plays += 2;
        higher.skips += 1;
        auto next = countPlays(previous, higher);
        QCOMPARE(next.plays, 12u);
        QCOMPARE(next.skips, 4u);
        auto lower = initial;
        lower.plays = 1;
        lower.skips = 0;
        auto restored = countPlays(previous, lower);
        QCOMPARE(restored.plays, 10u);
        QCOMPARE(restored.skips, 3u);
        QVERIFY(!restored.record);
        previous = {lower, restored.plays, restored.skips, 300};
        lower.plays++;
        QCOMPARE(countPlays(previous, lower).plays, 11u);
        lower.rating = 100;
        QVERIFY(countPlays(previous, lower).record);
        QVERIFY(!countPlays(std::nullopt, {}).record);
        TrackPlays unplayed;
        unplayed.added = 100;
        QVERIFY(!countPlays(std::nullopt, unplayed).record);
    }

    void restoreBaselines() {
        const TrackPlays initial{10, 3, 100, 90, 50, 80};
        PlayCounters previous{initial, 10, 3, 200};
        auto lower = initial;
        lower.plays = 4;
        lower.skips = 1;
        lower.rating = 20;
        const auto down = countPlays(previous, lower, PlayObservationMode::RestoreBaseline);
        QCOMPARE(down.plays, 10u);
        QCOMPARE(down.skips, 3u);
        QVERIFY(!down.record && !down.isStart);
        previous.counter = lower;
        const auto up = countPlays(previous, initial, PlayObservationMode::RestoreBaseline);
        QCOMPARE(up.plays, 10u);
        QCOMPARE(up.skips, 3u);
        QCOMPARE(up.newPlays, 0u);
        QCOMPARE(up.newSkips, 0u);
        QVERIFY(!up.record && !up.isStart);
        const auto unknown =
            countPlays(std::nullopt, initial, PlayObservationMode::RestoreBaseline);
        QCOMPARE(unknown.plays, 10u);
        QVERIFY(unknown.record && unknown.isStart);
        previous.counter = initial;
        auto listened = initial;
        listened.plays += 3;
        QCOMPARE(countPlays(previous, listened).plays, 13u);

        const QTemporaryDir dir;
        const PlayHistory history(dir.filePath(u"plays.db"_s));
        auto track = song(1, 10, 3);
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 100));
        track.plays = lower;
        bool changed = false;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 200, nullptr, &changed,
                                PlayObservationMode::RestoreBaseline));
        QVERIFY(changed); // Dates and rating still change on a baseline observation.
        track.plays = initial;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 300, nullptr, &changed,
                                PlayObservationMode::RestoreBaseline));
        QCOMPARE(playValue(history.path(), u"ipod"_s, 1), 10);
        QCOMPARE(playValue(history.path(), u"ipod"_s, 1, "counter_plays"), 10);
        QCOMPARE(playValue(history.path(), u"ipod"_s, 1, "rating"), 80);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM history"), 1);
        track.plays.rating = 40; // A rating-only baseline update is visible but not an event.
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 350, nullptr, &changed,
                                PlayObservationMode::RestoreBaseline));
        QVERIFY(changed);
        QCOMPARE(playValue(history.path(), u"ipod"_s, 1, "rating"), 40);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM history"), 1);
        track.plays = listened;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 400));
        QCOMPARE(playValue(history.path(), u"ipod"_s, 1), 13);
        track.dbid = 2;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 500, nullptr, &changed,
                                PlayObservationMode::RestoreBaseline));
        QCOMPARE(playValue(history.path(), u"ipod"_s, 2), 13);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM history"), 3);
    }

    void cachedLibraryKeysDoNotObserveCounters() {
        const QTemporaryDir dir;
        const PlayHistory history(dir.filePath(u"plays.db"_s));
        QVERIFY(history.observe(u"ipod"_s, {song(1, 10)}, {}, 100));
        bool changed = false;
        const QMap<quint64, QStringList> links{{1, {u"saved"_s}}, {2, {u"unknown"_s}}};
        QVERIFY(history.linkLibraryIds(u"ipod"_s, links, nullptr, &changed));
        QVERIFY(changed);
        QCOMPARE(playValue(history.path(), u"ipod"_s, 1), 10);
        QCOMPARE(playValue(history.path(), u"ipod"_s, 1, "counter_plays"), 10);
        QCOMPARE(playValue(history.path(), u"ipod"_s, 1, "seen_at"), 100);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM history"), 1);
        QCOMPARE(
            historyScalar(history.path(), "SELECT count(*) FROM song_keys WHERE kind='library'"),
            1);
        {
            const detail::SqliteStore locked(history.path());
            QVERIFY(locked.exec("BEGIN IMMEDIATE"));
            QVERIFY(history.linkLibraryIds(u"ipod"_s, links, nullptr, &changed));
            QVERIFY(!changed); // No write transaction for a cached no-op.
        }
        QVERIFY(history.migrateLibraryIds({{u"saved"_s, u"renamed"_s}}));
        auto other = song(2, 2);
        other.tags = {}; // The persistent Library alias is the only identity.
        QVERIFY(history.observe(u"another"_s, {other}, {{2, {u"renamed"_s}}}, 200));
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM songs"), 1);
        QCOMPARE(historyScalar(history.path(), "SELECT sum(plays) FROM device_tracks"), 12);
        auto separate = song(3, 4);
        separate.tags = {};
        QVERIFY(history.observe(u"separate"_s, {separate}, {}, 300));
        QVERIFY(history.linkLibraryIds(u"separate"_s, {{3, {u"saved"_s}}}, nullptr, &changed));
        QVERIFY(!changed); // Existing aliases never change owners.
        QCOMPARE(historyScalar(
                     history.path(),
                     "SELECT sum(plays) FROM device_tracks WHERE song=(SELECT song FROM song_keys "
                     "WHERE kind='library' AND key='saved')"),
                 12);
        {
            const detail::SqliteStore db(history.path());
            QVERIFY(db.exec("CREATE TRIGGER fail_key BEFORE INSERT ON song_keys "
                            "BEGIN SELECT RAISE(ABORT,'injected key failure'); END"));
        }
        QString error;
        QVERIFY(!history.linkLibraryIds(u"ipod"_s, {{1, {u"failed"_s}}}, &error, &changed));
        QVERIFY(!error.isEmpty());
        QVERIFY(!changed);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM song_keys WHERE key='failed'"),
                 0);
        const PlayHistory missing(dir.filePath(u"missing.db"_s));
        QVERIFY(missing.linkLibraryIds(u"ipod"_s, links, nullptr, &changed));
        QVERIFY(!changed);
        QVERIFY(!QFile::exists(missing.path()));
    }

    void keysAndIdentity() {
        auto track = song(1);
        const auto key = playTagsKey(track.tags);
        track.tags.title = u"  SONG  "_s;
        track.tags.artists = {u"ARTIST"_s};
        QCOMPARE(playTagsKey(track.tags), key);
        auto decomposed = track.tags;
        decomposed.title = QString::fromUtf8("Cafe\xcc\x81");
        auto composed = decomposed;
        composed.title = QString::fromUtf8("Caf\xc3\xa9");
        QCOMPARE(playTagsKey(decomposed), playTagsKey(composed));
        PlaySongIndex keys;
        QVERIFY(rememberPlayKey(keys, {u"tags"_s, key, 120000, 1}));
        QVERIFY(rememberPlayKey(keys, {u"tags"_s, key, 122000, 2}));
        QVERIFY(rememberPlayKey(keys, {u"library"_s, u"id"_s, 0, 3}));
        QVERIFY(!rememberPlayKey(keys, {u"library"_s, u"id"_s, 0, 9}));
        QCOMPARE(resolvePlaySong(4, {u"id"_s}, track.tags, 120000, keys), 4);
        QCOMPARE(resolvePlaySong(0, {u"id"_s}, track.tags, 120000, keys), 3);
        QCOMPARE(resolvePlaySong(0, {}, track.tags, 121900, keys), 2);
        QCOMPARE(resolvePlaySong(0, {}, track.tags, 121000, keys), 1);
        QCOMPARE(resolvePlaySong(0, {}, track.tags, 123001, keys), 2);
        QCOMPARE(resolvePlaySong(0, {}, track.tags, 125000, keys), 2);
        QCOMPARE(resolvePlaySong(0, {}, track.tags, 125001, keys), 0);
        track.tags.artists.clear();
        QVERIFY(playTagsKey(track.tags).isEmpty());
        QCOMPARE(resolvePlaySong(0, {}, track.tags, 120000, keys), 0);
    }

    void connections() {
        const QTemporaryDir dir;
        const auto path = dir.filePath(u"plays.db"_s);
        PlayHistory history(path);
        QString error;
        auto track = song(17, 10, 2);
        QVERIFY2(history.observe(u"ipod"_s, {track}, {{17, {u"library-id"_s}}}, 100, &error),
                 qPrintable(error));
        QVERIFY(history.hasDevice(u"ipod"_s));
        QVERIFY(!history.hasDevice(u"another"_s));
        QCOMPARE(playValue(path, u"ipod"_s, 17), 10);
        QCOMPARE(playValue(path, u"ipod"_s, 17, "added"), track.plays.added);
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 200, &error));
        QCOMPARE(historyScalar(path, "SELECT count(*) FROM history"), 1);
        track.plays.plays = 13;
        track.plays.skips = 3;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 300, &error));
        QVERIFY(
            history.observe(u"ipod"_s, {track}, {}, 400, &error)); // Folded / interrupted write.
        QCOMPARE(playValue(path, u"ipod"_s, 17), 13);
        QCOMPARE(historyScalar(path, "SELECT count(*) FROM history"), 2);
        QCOMPARE(historyScalar(path, "SELECT from_time FROM history WHERE is_start=0"), 200);
        QCOMPARE(historyScalar(path, "SELECT from_time IS NULL FROM history WHERE is_start=1"), 1);
        track.plays.plays = 4; // Older backup: only move baseline.
        track.plays.skips = 0;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 500, &error));
        track.plays.plays = 5;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 600, &error));
        QCOMPARE(playValue(path, u"ipod"_s, 17), 14);
        QCOMPARE(historyScalar(path, "SELECT count(*) FROM history"), 3);
        QCOMPARE(QFile::permissions(path) &
                     (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther),
                 QFile::Permissions{});
        QCOMPARE(historyScalar(path, "PRAGMA user_version"), 1);
        track.plays.rating = 100;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 700, &error));
        QCOMPARE(historyScalar(path, "SELECT count(*) FROM history"), 4);
        QCOMPARE(historyScalar(path, "SELECT rating FROM history ORDER BY id DESC LIMIT 1"), 100);
        QCOMPARE(historyScalar(path, "SELECT plays FROM history ORDER BY id DESC LIMIT 1"), 0);
    }

    void removeReaddRenameFixAndDevices() {
        const QTemporaryDir dir;
        PlayHistory history(dir.filePath(u"plays.db"_s));
        auto track = song(1, 7);
        QVERIFY(history.observe(u"a"_s, {track}, {{1, {u"old"_s}}}, 100));
        QVERIFY(history.observe(u"a"_s, {}, {}, 200)); // Removal retains history.
        track.dbid = 2;
        track.plays.plays = 0;
        QVERIFY(history.observe(u"a"_s, {track}, {{2, {u"old"_s}}}, 300));
        track.tags.title = u"Renamed"_s;
        QVERIFY(history.observe(u"a"_s, {track}, {{2, {u"fixed"_s}}}, 400));
        QVERIFY(history.migrateLibraryIds({{u"old"_s, u"edited"_s}}));
        track.dbid = 1; // Different iPods may reuse the same dbid.
        track.plays.plays = 2;
        QVERIFY(history.observe(u"b"_s, {track}, {}, 500)); // Tags learned after rename.
        QCOMPARE(historyScalar(history.path(), "SELECT sum(plays) FROM device_tracks"), 9);
        QCOMPARE(playValue(history.path(), u"a"_s, 1), 7);
        QCOMPARE(playValue(history.path(), u"b"_s, 1), 2);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM songs"), 1);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM song_keys "
                                               "WHERE kind='library' AND key IN('fixed','edited')"),
                 2);
        track.dbid = 4;
        track.durationMs += 4000;
        track.plays.plays = 10;
        QVERIFY(history.observe(u"b"_s, {track}, {}, 600));
        QCOMPARE(playValue(history.path(), u"b"_s, 4), 10);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM songs"), 2);
        // A conflicting current key cannot steal another song.
        QVERIFY(history.observe(u"b"_s, {track}, {{4, {u"fixed"_s}}}, 700));
        QCOMPARE(historyScalar(history.path(), "SELECT sum(plays) FROM device_tracks WHERE "
                                               "song=(SELECT song FROM song_keys WHERE "
                                               "kind='library' AND key='fixed')"),
                 9);
    }

    void transactionsAndVersions() {
        const QTemporaryDir dir;
        const auto path = dir.filePath(u"plays.db"_s);
        PlayHistory history(path);
        auto track = song(1, 3);
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 100));
        {
            const detail::SqliteStore db(path);
            QVERIFY(db.exec("CREATE TRIGGER fail_history BEFORE INSERT ON history "
                            "BEGIN SELECT RAISE(ABORT,'injected save failure'); END"));
        }
        track.plays.plays = 5;
        QString error;
        QVERIFY(!history.observe(u"ipod"_s, {track}, {}, 200, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(playValue(path, u"ipod"_s, 1), 3);
        {
            const detail::SqliteStore db(path);
            QVERIFY(db.exec("DROP TRIGGER fail_history"));
        }
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 300));
        QCOMPARE(playValue(path, u"ipod"_s, 1), 5);
        {
            const detail::SqliteStore db(path);
            QVERIFY(db.exec("PRAGMA user_version=2"));
        }
        QVERIFY(!history.observe(u"ipod"_s, {track}, {}, 400, &error));
        QVERIFY(!history.hasDevice(u"ipod"_s));
        QCOMPARE(historyScalar(path, "PRAGMA user_version"), 2);
        PlayHistory missing(dir.filePath(u"missing/plays.db"_s));
        QVERIFY(!missing.hasDevice(u"ipod"_s));
        QVERIFY(!QFile::exists(missing.path()));
    }

    void changesAreIdempotent() {
        const QTemporaryDir dir;
        const PlayHistory history(dir.filePath(u"plays.db"_s));
        auto track = song(1, 3);
        bool changed = false;
        QVERIFY(history.observe(u"ipod"_s, {track}, {{1, {u"old"_s}}}, 100, nullptr, &changed));
        QVERIFY(changed);
        QVERIFY(history.observe(u"ipod"_s, {track}, {{1, {u"old"_s}}}, 200, nullptr, &changed));
        QVERIFY(!changed);
        QVERIFY(history.migrateLibraryIds({{u"old"_s, u"new"_s}}, nullptr, &changed));
        QVERIFY(changed);
        // Hold a writer lock: a no-op migration must stay read-only and still succeed.
        {
            const detail::SqliteStore locked(history.path());
            QVERIFY(locked.exec("BEGIN IMMEDIATE"));
            QVERIFY(history.migrateLibraryIds({{u"old"_s, u"new"_s}}, nullptr, &changed));
            QVERIFY(!changed);
        }
        QVERIFY(history.observe(u"ipod"_s, {track}, {{1, {u"new"_s}}}, 300, nullptr, &changed));
        QVERIFY(!changed);
        track.plays.lastPlayed++;
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 400, nullptr, &changed));
        QVERIFY(changed);
        track.plays.plays = 1; // Only a lower baseline, not a visible count change.
        QVERIFY(history.observe(u"ipod"_s, {track}, {}, 500, nullptr, &changed));
        QVERIFY(!changed);
    }

    void batchKeysAndRollback() {
        const QTemporaryDir dir;
        const PlayHistory history(dir.filePath(u"plays.db"_s));
        auto first = song(std::numeric_limits<quint64>::max(), 3), second = song(2, 5);
        second.durationMs += 1000;
        bool changed = false;
        QVERIFY(history.observe(u"ipod"_s, {first, second}, {}, 100, nullptr, &changed));
        QVERIFY(changed);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM songs"), 1);
        QCOMPARE(historyScalar(history.path(), "SELECT sum(plays) FROM device_tracks"), 8);
        QCOMPARE(playValue(history.path(), u"ipod"_s, first.dbid), 3);
        first.plays.plays = 6;
        second.dbid = first.dbid; // An invalid batch cannot partially advance a counter.
        QVERIFY(!history.observe(u"ipod"_s, {first, second}, {}, 200, nullptr, &changed));
        QVERIFY(!changed);
        QCOMPARE(playValue(history.path(), u"ipod"_s, first.dbid), 3);
        QCOMPARE(historyScalar(history.path(), "SELECT count(*) FROM history"), 2);
    }
};

QTEST_GUILESS_MAIN(PlayHistoryTest)
#include "tst_play_history.moc"
