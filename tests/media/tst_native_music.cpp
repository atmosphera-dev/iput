// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpeg_fixture.h"
#include "device/device_identity.h"
#include "device/gpod_database.h"
#include "media/cleanup.h"
#include "media/compatibility.h"
#include "media/conversion_cache.h"
#include "media/probe.h"
#include "staging/staging_folder.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class NativeMusicTest : public QObject {
    Q_OBJECT

private slots:
    void aacLibraryStagingAndDevice();
};

void NativeMusicTest::aacLibraryStagingAndDevice() {
    QTemporaryDir work;
    QVERIFY(work.isValid());
    const QDir root(work.path());
    const auto music = work.filePath(u"music"_s);
    const auto all = work.filePath(u"all"_s);
    const auto videos = work.filePath(u"videos"_s);
    const auto mounted = work.filePath(u"ipod"_s);
    for (const auto &path :
         {music, all, videos, work.filePath(u"stage"_s), mounted + u"/iPod_Control/Music/F00"_s,
          mounted + u"/iPod_Control/iTunes"_s, mounted + u"/iPod_Control/Artwork"_s})
        QVERIFY(root.mkpath(path));

    const auto source = music + u"/Original.m4a"_s;
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                                 u"sine=frequency=700:sample_rate=44100:duration=0.7"_s, u"-c:a"_s,
                                 u"aac"_s, u"-profile:a"_s, u"aac_low"_s, u"-metadata"_s,
                                 u"title=Original"_s, source},
                                error),
             error.constData());
    auto credits = readTags(source);
    QVERIFY(credits);
    const QStringList ordered{u"A"_s, u"B"_s};
    const QStringList literal{u"A & B"_s};
    credits->tags.artists = ordered;
    credits->tags.albumArtists = literal;
    QCOMPARE(joinCredits(ordered), u"A, B"_s);
    QCOMPARE(joinCredits(literal), u"A & B"_s);
    QVERIFY(writeTags(source, credits->tags, {}));
    QVERIFY(QFile::copy(source, all + u"/Original.m4a"_s));
    QVERIFY(QFile::copy(source, videos + u"/Original.m4a"_s));
    const LibraryIndex index(work.filePath(u"library.db"_s));
    QString problem;
    QVERIFY2(index.scanFolder(music, FolderKind::Music, &problem), qPrintable(problem));
    QVERIFY2(index.scanFolder(all, FolderKind::All, &problem), qPrintable(problem));
    QVERIFY2(index.scanFolder(videos, FolderKind::MusicVideos, &problem), qPrintable(problem));
    const auto items = index.items(&problem);
    QVERIFY2(items, qPrintable(problem));
    QCOMPARE(items->size(), 2);
    QCOMPARE(items->at(0).folder, all);
    QCOMPARE(items->at(1).folder, music);
    for (const auto &item : *items) {
        QCOMPARE(item.kind, LibraryKind::Music);
        QCOMPARE(item.tags.artists, ordered);
        QCOMPARE(item.tags.albumArtists, literal);
        QCOMPARE(item.tags.artist(), u"A, B"_s);
    }

    const auto stageRoot = work.filePath(u"stage"_s);
    const auto guid = u"000A27000000F00D"_s;
    const StagingFolder stage(stageRoot);
    QVERIFY2(stage.initialize({guid, u"MC297"_s, {}}, &problem), qPrintable(problem));
    const auto staged = stage.stageFromLibrary(items->first(), {}, &problem);
    QVERIFY2(staged, qPrintable(problem));
    QVERIFY(staged->startsWith(u"Music/"_s));
    QVERIFY(staged->endsWith(u".m4a"_s));
    auto originalStage = readTags(QDir(stageRoot).filePath(*staged));
    QVERIFY(originalStage);
    QCOMPARE(originalStage->tags.artists, ordered);
    QCOMPARE(originalStage->tags.albumArtists, literal);

    const auto coverPath = work.filePath(u"cover.png"_s);
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=red:s=32x32"_s, u"-frames:v"_s,
                            u"1"_s, u"-threads:v"_s, u"1"_s, u"-update"_s, u"1"_s, coverPath},
                           error),
        error.constData());
    StagedItemEdits edits;
    edits.title = u"Edited"_s;
    edits.album = u"Album"_s;
    edits.trackNumber = 9;
    edits.coverPath = coverPath;
    const auto changed = stage.editStagedItem(*staged, edits, normalizeCoverArt, &problem);
    QVERIFY2(changed, qPrintable(problem));
    const auto cleaned =
        stage.cleanUpStagedItem(changed->relativePath, {}, normalizeCoverArt, &problem);
    QVERIFY2(cleaned, qPrintable(problem));
    const auto editedPath = QDir(stageRoot).filePath(cleaned->relativePath);
    QVERIFY(editedPath.endsWith(u".m4a"_s));
    const auto read = readTags(editedPath);
    QVERIFY(read);
    QCOMPARE(read->mp4MediaType, 1);
    QCOMPARE(read->tags.kind, MediaKind::Music);
    QCOMPARE(read->tags.title, *edits.title);
    QCOMPARE(read->tags.artists, ordered);
    QCOMPARE(read->tags.albumArtists, literal);
    QCOMPARE(read->tags.album, *edits.album);
    QCOMPARE(read->tags.trackNumber, *edits.trackNumber);
    QCOMPARE(coverFormat(read->cover), CoverFormat::Jpeg);
    QVERIFY(isIpodReady(runProbe(editedPath)));
    const auto saved = stage.saveToLibrary(cleaned->relativePath, all, index, &problem);
    QVERIFY2(saved, qPrintable(problem));
    QVERIFY(saved->absolutePath.endsWith(u".m4a"_s));

    const auto imported = stage.importDeviceTrack(source, read->tags, false, &problem);
    QVERIFY2(imported, qPrintable(problem));
    QVERIFY(imported->endsWith(u".m4a"_s));
    QCOMPARE(sha256File(QDir(stageRoot).filePath(*imported)), sha256File(source));

    QFile fixture(QFINDTESTDATA("../fixtures/SysInfoExtended"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto raw = fixture.readAll();
    QCOMPARE(writeIdentityFiles(mounted, raw, parseIdentity(raw, guid)), QString());
    GpodDatabase db;
    QCOMPARE(db.open(mounted, DatabaseMode::CreateNew, guid), QString());
    auto input = TrackInput{read->tags, runProbe(editedPath).durationMs, editedPath, coverPath};
    const auto added = db.addTrack(input);
    QCOMPARE(added.error, QString());
    QVERIFY(added.dbid);
    QCOMPARE(db.write(), QString());
    db.close();
    QCOMPARE(db.open(mounted, DatabaseMode::ReadWrite, guid), QString());
    QCOMPARE(db.tracks().size(), 1);
    QCOMPARE(db.tracks().first().tags.title, u"Edited"_s);
    QCOMPARE(db.tracks().first().tags.artists, singleCredit(u"A, B"_s));
    QCOMPARE(db.tracks().first().tags.albumArtists, literal);
    QCOMPARE(db.tracks().first().dbid, added.dbid);
    QVERIFY(db.tracks().first().mediaPath.endsWith(u".m4a"_s));
    input.tags.title = u"Updated"_s;
    input.mediaFile = source;
    const auto updated = db.updateTrack(added.dbid, input);
    QCOMPARE(updated.error, QString());
    QCOMPARE(db.write(), QString());
    db.close();
    QCOMPARE(db.open(mounted), QString());
    QCOMPARE(db.tracks().size(), 1);
    QCOMPARE(db.tracks().first().dbid, added.dbid);
    QCOMPARE(db.tracks().first().tags.title, u"Updated"_s);
    QCOMPARE(db.tracks().first().mediaType, quint32(MediaKind::Music));
    QVERIFY(db.tracks().first().mediaPath.endsWith(u".m4a"_s));
    QCOMPARE(sha256File(db.tracks().first().mediaPath), sha256File(source));
}

QTEST_GUILESS_MAIN(NativeMusicTest)
#include "tst_native_music.moc"
