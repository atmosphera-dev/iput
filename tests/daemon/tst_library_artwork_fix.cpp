// SPDX-License-Identifier: GPL-3.0-or-later
#include "work.h"
#include "logic.h"
#include "presentation.h"
#include "../media/ffmpeg_fixture.h"
#include "media/artwork.h"
#include "media/tag_preservation.h"
#include "media/conversion_cache.h"

#include <QFile>
#include <QProcess>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>

using namespace iput::core;
using namespace iput::daemon;
using namespace Qt::StringLiterals;

namespace {
Paths fixturePaths(const QTemporaryDir &dir) {
    return {dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
            dir.filePath(u"staging"_s)};
}

QJsonObject folderSettings(const QString &folder) {
    return {
        {u"libraryFolders"_s, QJsonArray{QJsonObject{{u"path"_s, folder}, {u"kind"_s, u"all"_s}}}}};
}

QByteArray fileBytes(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray mediaHash(const QString &path) {
    QProcess process;
    process.start(u"ffmpeg"_s, {u"-nostdin"_s, u"-v"_s, u"error"_s, u"-i"_s, path, u"-map"_s,
                                u"0:v:0"_s, u"-map"_s, u"0:a:0"_s, u"-c"_s, u"copy"_s, u"-f"_s,
                                u"hash"_s, u"-hash"_s, u"sha256"_s, u"-"_s});
    if (!process.waitForStarted() || !process.waitForFinished(30000) || process.exitCode())
        return {};
    return process.readAllStandardOutput();
}

bool audioFixture(const QString &path, QByteArray &error) {
    if (!iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.3"_s,
                             u"-id3v2_version"_s, u"0"_s, path},
                            error))
        return false;
    TrackTags tags;
    tags.title = QFileInfo(path).completeBaseName();
    tags.artists = {u"Band"_s};
    tags.album = u"Album"_s;
    tags.albumArtists = tags.artists;
    tags.trackNumber = 1;
    return writeTags(path, tags);
}
} // namespace

class LibraryArtworkFixTest : public QObject {
    Q_OBJECT
private slots:
    void videoFixOnlyChangesArtwork_data() {
        QTest::addColumn<bool>("sidecar");
        QTest::newRow("frame") << false;
        QTest::newRow("jpg-sidecar") << true;
    }

    void videoFixOnlyChangesArtwork() {
        QFETCH(bool, sidecar);
        const QTemporaryDir dir;
        const auto paths = fixturePaths(dir);
        const auto folder = dir.filePath(u"library"_s);
        QVERIFY(QDir().mkpath(folder));
        const auto video = QDir(folder).filePath(u"Original.mp4"_s);
        QByteArray error;
        QVERIFY2(iput::test::videoFixture(video, error), error.constData());
        TrackTags tags;
        tags.title = u"Original"_s;
        tags.artists = {u"Artist"_s};
        tags.albumArtists = tags.artists;
        tags.genre = u"A custom genre"_s;
        tags.sortTitle = u"Custom sort"_s;
        tags.kind = MediaKind::MusicVideo;
        QVERIFY(writeTags(video, tags));
        const auto before = dir.filePath(u"before.mp4"_s);
        QVERIFY(QFile::copy(video, before));
        const auto original = readTags(video);
        QVERIFY(original && original->cover.isEmpty());
        const auto hash = mediaHash(video);
        QVERIFY(!hash.isEmpty());
        QByteArray expected;
        if (sidecar) {
            const auto cover = QDir(folder).filePath(u"Original.jpg"_s);
            QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=red:s=40x40"_s,
                                         u"-frames:v"_s, u"1"_s, cover},
                                        error),
                     error.constData());
            expected = fileBytes(cover);
        }
        QVERIFY(LibraryIndex(paths.library()).scanFolder(folder, FolderKind::All));
        const auto settings = folderSettings(folder);
        const std::atomic_bool cancel{false};
        int ffmpegLaunches = 0;
        const MediaChildScope observedMedia(
            [&](const ProcessRequest &request, const RunMediaChild &child) {
                if (QFileInfo(request.tool).fileName() == u"ffmpeg"_s)
                    ++ffmpegLaunches;
                return child(request);
            });
        auto rows = refreshLibrary(paths, settings, false, cancel, {});
        QCOMPARE(rows.tracks.size(), 1);
        const auto row = rows.tracks.first();
        QVERIFY(row.value(u"available"_s).toBool());
        QVERIFY(row.value(u"needsFix"_s).toBool());
        QCOMPARE(row.value(u"needsInfoLabel"_s).toString(), u"Missing cover"_s);
        QVERIFY(!row.value(u"artwork"_s).toString().isEmpty());
        const auto firstBrowseLaunches = ffmpegLaunches;
        QVERIFY(firstBrowseLaunches > 0);
        const auto secondBrowse = refreshLibrary(paths, settings, false, cancel, {});
        QCOMPARE(secondBrowse.tracks.first().value(u"artwork"_s), row.value(u"artwork"_s));
        QCOMPARE(ffmpegLaunches, firstBrowseLaunches);
        const auto all =
            libraryFixSelection(rows.tracks, rows.playlists, rows.folders, u"all"_s, {}, {});
        const auto view = libraryFixSelection(rows.tracks, rows.playlists, rows.folders, u"view"_s,
                                              {}, {{u"view"_s, u"files"_s}, {u"path"_s, folder}});
        QVERIFY(all && view);
        QCOMPARE(all->size(), 1);
        QCOMPARE(view->size(), 1);
        QList<Progress> shown;
        const auto fixed =
            runLibraryMetadataAction(paths, settings, {}, {}, {.scope = u"all"_s}, cancel,
                                     [&](const Progress &p) { shown.append(p); });
        QVERIFY2(fixed.result.ok(), qPrintable(fixed.result.message));
        QCOMPARE(shown.last().done, uint(all->size()));
        QCOMPARE(shown.first().done, 0u); // Shown before the first file is read.
        for (const auto &progress : shown)
            QCOMPARE(progress.phase, BackgroundPhase::FixMetadata);
        QCOMPARE(fixed.processedCount, qsizetype(all->size()));
        const auto after = readTags(video);
        QVERIFY(after && !after->cover.isEmpty());
        if (sidecar)
            QCOMPARE(after->cover, expected);
        QVERIFY(tagsMatch(after->tags, original->tags));
        QCOMPARE(mediaHash(video), hash);
        QVERIFY(preservationDiff(before, video, Container::Mp4, {"covr"}));
        rows = refreshLibrary(paths, settings, false, cancel, {});
        QVERIFY(!rows.tracks.first().value(u"needsFix"_s).toBool());
        QVERIFY(!rows.tracks.first().value(u"needsInfo"_s).toBool());
        QCOMPARE(libraryFixSelection(rows.tracks, rows.playlists, rows.folders, u"all"_s, {}, {})
                     ->size(),
                 0);
    }

    void songWithoutSidecarIsNotCoverFixableAndWithSidecarIsPreserved() {
        const QTemporaryDir dir;
        const auto paths = fixturePaths(dir);
        const auto folder = dir.filePath(u"library"_s);
        QVERIFY(QDir().mkpath(folder));
        const auto song = QDir(folder).filePath(u"Song.mp3"_s);
        const auto withCover = QDir(folder).filePath(u"Other.mp3"_s);
        QByteArray error;
        QVERIFY2(audioFixture(song, error), error.constData());
        QVERIFY2(audioFixture(withCover, error), error.constData());
        const auto originalHash = sha256File(song);
        const auto original = dir.filePath(u"before.mp3"_s);
        QVERIFY(QFile::copy(withCover, original));
        const auto cover = QDir(folder).filePath(u"Other.jpg"_s);
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=blue:s=40x40"_s,
                                     u"-frames:v"_s, u"1"_s, cover},
                                    error),
                 error.constData());
        QVERIFY(LibraryIndex(paths.library()).scanFolder(folder, FolderKind::All));
        const auto settings = folderSettings(folder);
        const std::atomic_bool cancel{false};
        int frames = 0;
        const MediaChildScope media([&](const ProcessRequest &request, const RunMediaChild &child) {
            if (request.step == u"frame art"_s)
                ++frames;
            return child(request);
        });
        const auto rows = refreshLibrary(paths, settings, false, cancel, {});
        const auto missing =
            std::find_if(rows.tracks.cbegin(), rows.tracks.cend(),
                         [&](const auto &row) { return row.value(u"path"_s).toString() == song; });
        QVERIFY(missing != rows.tracks.cend());
        QVERIFY(!missing->value(u"needsFix"_s).toBool());
        QCOMPARE(missing->value(u"needsInfoLabel"_s).toString(), u"Missing cover"_s);
        const auto selected =
            libraryFixSelection(rows.tracks, rows.playlists, rows.folders, u"all"_s, {}, {});
        QVERIFY(selected);
        QCOMPARE(selected->size(), 1);
        uint done = 0;
        const auto fixed =
            runLibraryMetadataAction(paths, settings, {}, {}, {.scope = u"all"_s}, cancel,
                                     [&](const Progress &p) { done = p.done; });
        QVERIFY2(fixed.result.ok(), qPrintable(fixed.result.message));
        QCOMPARE(done, 1u);
        QCOMPARE(fixed.processedCount, 1);
        QCOMPARE(sha256File(song), originalHash);
        QVERIFY(readTags(song)->cover.isEmpty());
        QCOMPARE(readTags(withCover)->cover, fileBytes(cover));
        QVERIFY(preservationDiff(original, withCover, Container::Mp3, {"APIC"}));
        QCOMPARE(frames, 0);
        const auto after = refreshLibrary(paths, settings, false, cancel, {});
        QCOMPARE(libraryFixSelection(after.tracks, after.playlists, after.folders, u"all"_s, {}, {})
                     ->size(),
                 0);
    }
};
QTEST_GUILESS_MAIN(LibraryArtworkFixTest)
#include "tst_library_artwork_fix.moc"
