// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpeg_fixture.h"
#include "media/artwork.h"
#include "media/probe.h"
#include "media/tag_writer.h"
#include "staging/staging_folder.h"
#include "media/conversion_cache.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class ArtworkResolverTest : public QObject {
    Q_OBJECT
private slots:
    void reconversionCompletesMissingStagedArtwork() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(u"Original.mp4"_s);
        QByteArray diagnostic;
        QVERIFY2(iput::test::videoFixture(source, diagnostic, u"high"_s), diagnostic.constData());
        TrackTags tags;
        tags.title = u"Original"_s;
        tags.artists = {u"Artist"_s};
        tags.kind = MediaKind::MusicVideo;
        QVERIFY(writeTags(source, tags));
        const auto root = dir.filePath(u"stage"_s);
        StagingFolder staging(root, StagingMedia{.artworkCache = dir.filePath(u"artwork"_s)});
        QVERIFY(staging.initialize({u"000A27000000F00D"_s, {}, {}}));
        LibraryItem item{.id = u"original"_s,
                         .path = source,
                         .contentHash = sha256File(source),
                         .kind = LibraryKind::MusicVideo,
                         .tags = tags,
                         .available = true};
        StageOptions options;
        options.cacheDirectory = dir.filePath(u"converted"_s);
        QString error;
        const auto relative = staging.stageFromLibrary(item, options, &error);
        QVERIFY2(relative, qPrintable(error));
        const auto staged = QDir(root).filePath(*relative);
        const auto read = readTags(staged);
        QVERIFY(read && !read->cover.isEmpty());
        QVERIFY(writeTagsReplacingCover(staged, read->tags, {}));
        QVERIFY(readTags(staged)->cover.isEmpty());
        QVERIFY2(staging.reconvertStagedItem(item, *relative, sha256File(staged), options, &error),
                 qPrintable(error));
        QVERIFY(!readTags(staged)->cover.isEmpty());
    }

    void frameIsDeferredCachedAndSupersededBySidecar() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(u"Original.mp4"_s);
        const auto cache = dir.filePath(u"artwork"_s);
        QByteArray error;
        QVERIFY2(iput::test::videoFixture(source, error), error.constData());
        auto probe = runProbe(source);
        int launches = 0;
        bool gated = false;
        const ProcessRunner runner(
            [&](QProcess &child, const QString &tool, const QStringList &args) {
                ++launches;
                QVERIFY(gated);
                child.start(tool, args);
            });
        const MediaChildScope gate([&](const ProcessRequest &request, const RunMediaChild &child) {
            gated = true;
            const auto result = child(request);
            gated = false;
            return result;
        });
        const MediaProcess media{nullptr, &runner};
        ArtworkLookupScope deferred;
        QVERIFY(
            readArtworkCover(source, MediaKind::MusicVideo, {}, media, cache, &probe).isEmpty());
        QVERIFY(deferred.hasPending());
        QCOMPARE(launches, 0); // The row can be published before any ffmpeg.
        QVERIFY(deferred.complete());
        QVERIFY(launches > 0);
        const auto first =
            readArtworkCover(source, MediaKind::MusicVideo, {}, media, cache, &probe);
        QCOMPARE(coverFormat(first), CoverFormat::Jpeg);
        const int before = launches;
        QCOMPARE(readArtworkCover(source, MediaKind::MusicVideo, {}, media, cache, &probe), first);
        QCOMPARE(launches, before);
        QVERIFY(!deferred.hasPending());

        const auto generation = sourceArtworkGeneration(source);
        const auto sidecar = dir.filePath(u"Original.WeBp"_s);
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=red:s=80x80"_s,
                                     u"-frames:v"_s, u"1"_s, sidecar},
                                    error),
                 error.constData());
        QVERIFY(sourceArtworkGeneration(source) != generation);
        const auto webp = readArtworkCover(source, MediaKind::MusicVideo, {}, media, cache, &probe);
        QCOMPARE(coverFormat(webp), CoverFormat::Jpeg);
        QVERIFY(webp != first);
        const int converted = launches;
        QCOMPARE(readArtworkCover(source, MediaKind::MusicVideo, {}, media, cache, &probe), webp);
        QCOMPARE(launches, converted);
        QCOMPARE(readArtworkCover(source, MediaKind::MusicVideo, first, media, cache, &probe),
                 first);
        QCOMPARE(launches, converted);
        QVERIFY(readArtworkCover(source, MediaKind::Music, {}, media, cache, &probe) == webp);
    }

    void stageEmbedsResolvedArtworkAndScanResolvesMissingCover() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(u"Original.mp4"_s);
        QByteArray diagnostic;
        QVERIFY2(iput::test::videoFixture(source, diagnostic), diagnostic.constData());
        TrackTags tags;
        tags.title = u"Original"_s;
        tags.artists = {u"Artist"_s};
        tags.kind = MediaKind::MusicVideo;
        QVERIFY(writeTags(source, tags));
        const auto root = dir.filePath(u"stage"_s);
        const auto cache = dir.filePath(u"artwork"_s);
        StagingFolder staging(root, StagingMedia{.artworkCache = cache});
        QVERIFY(staging.initialize({u"000A27000000F00D"_s, {}, {}}));
        QString error;
        LibraryItem item{.id = u"original"_s,
                         .path = source,
                         .contentHash = sha256File(source),
                         .kind = LibraryKind::MusicVideo,
                         .tags = tags,
                         .available = true};
        const auto staged = staging.stageFromLibrary(item, {}, &error);
        QVERIFY2(staged, qPrintable(error));
        const auto copied = readTags(QDir(root).filePath(*staged));
        QVERIFY(copied && !copied->cover.isEmpty());
        QCOMPARE(coverFormat(copied->cover), CoverFormat::Jpeg);
        const auto snapshot = staging.scan(&error);
        QVERIFY2(snapshot, qPrintable(error));
        QVERIFY(snapshot->value(*staged).hasUsableCover);
        QVERIFY(!snapshot->value(*staged).embeddedThumbnail.isEmpty());

        // A manually dropped video gains fallback art without modifying its media.
        const auto loose = u"Music Videos/Loose.m4v"_s;
        QVERIFY(QFile::copy(source, QDir(root).filePath(loose)));
        const auto before = sha256File(QDir(root).filePath(loose));
        ArtworkLookupScope deferred;
        const auto placeholder = staging.scan(&error);
        QVERIFY2(placeholder, qPrintable(error));
        QVERIFY(!placeholder->value(loose).hasUsableCover);
        QVERIFY(cleanTrackTags({tags, {}, {}, {}}, CleanupSurface::Staging,
                               placeholder->value(loose).hasUsableCover)
                    .needsInfo);
        QVERIFY(deferred.complete());
        const auto ready = staging.scan(&error);
        QVERIFY2(ready, qPrintable(error));
        QVERIFY(ready->value(loose).hasUsableCover);
        QVERIFY(!cleanTrackTags({tags, {}, {}, {}}, CleanupSurface::Staging,
                                ready->value(loose).hasUsableCover)
                     .needsInfo);
        QCOMPARE(sha256File(QDir(root).filePath(loose)), before);
    }
};
QTEST_GUILESS_MAIN(ArtworkResolverTest)
#include "tst_artwork_resolver.moc"
