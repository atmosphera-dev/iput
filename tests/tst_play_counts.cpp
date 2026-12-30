// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/device_identity.h"
#include "device/gpod_database.h"
#include "history/play_history.h"
#include "files/media_generation.h"
#include "staging/staging_folder.h"
#include "support/play-counts.h"
#include "support/play-history.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <gpod/itdb.h>
#include <memory>

using namespace iput::core;
using namespace Qt::StringLiterals;

class PlayCountsTest : public QObject {
    Q_OBJECT
private slots:
    void totalsSurviveFoldingAndInterruptions() {
        const QTemporaryDir temp;
        const QDir mount(temp.filePath(u"mount"_s));
        QVERIFY(mount.mkpath(u"iPod_Control/iTunes"_s));
        QVERIFY(mount.mkpath(u"iPod_Control/Music/F00"_s));
        QFile fixture(QFINDTESTDATA("fixtures/SysInfoExtended"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const auto raw = fixture.readAll();
        const auto identity = parseIdentity(raw);
        QCOMPARE(writeIdentityFiles(mount.path(), raw, identity), QString{});
        const auto source = temp.filePath(u"song.mp3"_s);
        QFile media(source);
        QVERIFY(media.open(QIODevice::WriteOnly));
        QCOMPARE(media.write("track bytes"), 11);
        media.close();
        GpodDatabase db;
        QCOMPARE(db.open(mount.path(), DatabaseMode::CreateNew, identity.guid), QString{});
        TrackInput input;
        input.mediaFile = source;
        input.durationMs = 120000;
        input.tags = {.title = u"Song"_s, .artists = {u"Artist"_s}};
        const auto trackId = db.addTrack(input).dbid;
        QVERIFY(trackId);
        QCOMPARE(db.write(), QString{});
        db.close();
        {
            std::unique_ptr<Itdb_iTunesDB, decltype(&itdb_free)> rawDb(
                itdb_parse(QFile::encodeName(mount.path()).constData(), nullptr), itdb_free);
            QVERIFY(rawDb);
            auto *track = static_cast<Itdb_Track *>(rawDb->tracks->data);
            track->playcount = 10;
            track->skipcount = 2;
            track->time_added = 1600000000;
            track->last_skipped = 1690000000;
            track->rating = 20;
            QVERIFY(itdb_write(rawDb.get(), nullptr));
        }
        const auto database = classicDatabasePath(mount.path());
        const auto generation = FileGeneration::read(database);
        QVERIFY(iput::test::writePlayCounts(mount.path(), {{3, 1, 1700000000, 1699999990, 80}}));
        QCOMPARE(FileGeneration::read(database), generation);
        QCOMPARE(db.open(mount.path()), QString{});
        auto tracks = db.tracks();
        QCOMPARE(tracks.size(), 1);
        QCOMPARE(tracks.first().plays.plays, 13u);
        QCOMPARE(tracks.first().plays.skips, 3u);
        QCOMPARE(tracks.first().plays.lastPlayed, 1700000000);
        // libgpod folds skips but does not apply Play Counts.last_skipped to the track.
        QCOMPARE(tracks.first().plays.lastSkipped, 1690000000);
        QCOMPARE(tracks.first().plays.added, 1600000000);
        QCOMPARE(tracks.first().plays.rating, 80);
        PlayHistory history(temp.filePath(u"plays.db"_s));
        QVERIFY(history.observe(identity.guid, tracks, {}, 100));
        QVERIFY(history.observe(identity.guid, tracks, {}, 200)); // Interrupted before write.
        db.close();
        QCOMPARE(db.open(mount.path(), DatabaseMode::ReadWrite, identity.guid), QString{});
        QCOMPARE(db.write(), QString{}); // libgpod folds the recent counts into iTunesDB.
        db.close();
        QCOMPARE(db.open(mount.path()), QString{});
        QCOMPARE(db.tracks().first().plays.plays, 13u);
        QVERIFY(history.observe(identity.guid, db.tracks(), {}, 300)); // Interrupted after write.
        QCOMPARE(iput::test::playValue(history.path(), identity.guid, trackId), 13);
        db.close();
        QVERIFY(iput::test::writePlayCounts(mount.path(), {{2, 0, 1700001000, 0, 80}}));
        QCOMPARE(db.open(mount.path()), QString{});
        QCOMPARE(db.tracks().first().plays.plays, 15u);
        QVERIFY(history.observe(identity.guid, db.tracks(), {}, 400));
        QCOMPARE(iput::test::playValue(history.path(), identity.guid, trackId), 15);
    }
};

QTEST_GUILESS_MAIN(PlayCountsTest)
#include "tst_play_counts.moc"
