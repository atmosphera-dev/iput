// SPDX-License-Identifier: GPL-3.0-or-later
#include "work.h"
#include "media-work-gate.h"
#include "../media/ffmpeg_fixture.h"
#include "media/artwork.h"
#include "media/probe.h"
#include "media/conversion_cache.h"

#include <QFile>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace iput::daemon;
using namespace Qt::StringLiterals;

class VideoArtworkTest : public QObject {
    Q_OBJECT
private slots:
    void workerPublishesPlaceholderThenNormalArtworkNotification() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(u"Original.mp4"_s);
        QByteArray error;
        QVERIFY2(iput::test::videoFixture(source, error), error.constData());
        const auto probe = runProbe(source);
        const auto cache = dir.filePath(u"artwork"_s);
        QSemaphore permitFrame;
        std::atomic_int launches{0};
        const ProcessRunner runner(
            [&](QProcess &child, const QString &tool, const QStringList &args) {
                ++launches;
                permitFrame.acquire();
                child.start(tool, args);
            });
        bool placeholder = false, ready = false, pendingSeen = false;
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        Worker worker(std::make_shared<MediaWorkGate>(2), [&](bool pending, bool changed) {
            if (pending) {
                pendingSeen = true;
                return;
            }
            QVERIFY(placeholder);
            QVERIFY(changed);
            ready = true;
        });
        const auto browse = [&](const std::atomic_bool &stopped, const Report &) {
            WorkResult out;
            out.properties.insert(u"cover"_s, readArtworkCover(source, MediaKind::MusicVideo, {},
                                                               {&stopped, &runner}, cache, &probe));
            return out;
        };
        worker.submit(
            this, browse,
            [&](WorkResult out) {
                QVERIFY(pendingSeen);
                QVERIFY(out.properties.value(u"cover"_s).toByteArray().isEmpty());
                placeholder = true;
                permitFrame.release(20);
            },
            cancel);
        QTRY_VERIFY(ready);
        const auto firstLaunches = launches.load();
        QVERIFY(firstLaunches > 0);
        bool second = false;
        worker.submit(
            this, browse,
            [&](WorkResult out) {
                QCOMPARE(coverFormat(out.properties.value(u"cover"_s).toByteArray()),
                         CoverFormat::Jpeg);
                second = true;
            },
            cancel);
        QTRY_VERIFY(second);
        QCOMPARE(launches.load(), firstLaunches);
    }

    void needsFixCountDropsAfterDeferredArt() {
        const QTemporaryDir dir;
        const auto guid = u"000A27000000F00D"_s;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto root = dir.filePath(u"root"_s);
        StagingFolder staging(root);
        QVERIFY(staging.initialize({guid, {}, {}}));
        QVERIFY(QDir(root).mkpath(u"Music Videos"_s));
        const auto source = QDir(root).filePath(u"Music Videos/Original.m4v"_s);
        QByteArray error;
        QVERIFY2(iput::test::videoFixture(source, error), error.constData());
        TrackTags tags;
        tags.title = u"Original"_s;
        tags.artists = {u"Artist"_s};
        tags.kind = MediaKind::MusicVideo;
        QVERIFY(writeTags(source, tags));
        Settings state(paths.deviceState(guid));
        QVERIFY(state.save({{u"StagingPath"_s, root}}).ok());
        DeviceWork worker(paths, guid);
        const std::atomic_bool cancel{false};
        const auto ignore = [](const Progress &) {};
        int frames = 0;
        const MediaChildScope media([&](const ProcessRequest &request, const RunMediaChild &child) {
            if (request.step == u"frame art"_s)
                ++frames;
            return child(request);
        });
        ArtworkLookupScope deferred;
        const auto before = worker.run({Operation::Refresh}, cancel, ignore);
        QVERIFY2(before.result.ok(), qPrintable(before.result.message));
        QCOMPARE(before.properties.value(u"NeedsInfoCount"_s).toUInt(), 1u);
        QCOMPARE(frames, 0);
        QVERIFY(deferred.complete());
        const int extracted = frames;
        QVERIFY(extracted > 0);
        const auto after = worker.run({Operation::Refresh}, cancel, ignore);
        QVERIFY2(after.result.ok(), qPrintable(after.result.message));
        QCOMPARE(after.properties.value(u"NeedsInfoCount"_s).toUInt(), 0u);
        QVERIFY(!after.tracks.first().value(u"artwork"_s).toString().isEmpty());
        QCOMPARE(frames, extracted);
        // The iPod database receives the same fallback for a hand-dropped file.
        const auto snapshot = staging.scan();
        QVERIFY(snapshot);
        auto scanned = *snapshot;
        const auto relative = u"Music Videos/Original.m4v"_s;
        SyncPlan plan;
        plan.adds = {relative};
        const auto work = dir.filePath(u"sync"_s);
        QVERIFY(QDir().mkpath(work));
        PreparedSync prepared;
        const auto preparedResult =
            prepareSyncInputs(root, work, plan, scanned, {}, {}, cancel, prepared, {},
                              QDir(paths.cache).filePath(u"artwork"_s));
        QVERIFY2(preparedResult.ok(), qPrintable(preparedResult.message));
        QVERIFY(prepared.inputs.contains(relative));
        const auto input = prepared.inputs.value(relative);
        QVERIFY(!input.artworkFile.isEmpty());
        QVERIFY(QFileInfo(input.artworkFile).size() > 0);
        QVERIFY(readTags(source)->cover.isEmpty());
    }

    void restagingRefreshesSidecarWithoutDuplicatingOrDiscardingEdits() {
        const QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto library = dir.filePath(u"library"_s);
        QVERIFY(QDir().mkpath(library));
        const auto source = QDir(library).filePath(u"Original.mp4"_s);
        QByteArray error;
        QVERIFY2(iput::test::videoFixture(source, error), error.constData());
        TrackTags tags;
        tags.title = u"Original"_s;
        tags.artists = {u"Artist"_s};
        tags.kind = MediaKind::MusicVideo;
        QVERIFY(writeTags(source, tags));
        LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(library, FolderKind::MusicVideos));
        const auto items = index.snapshot();
        QVERIFY(items && items->items.size() == 1);
        const auto item = items->items.first();
        const auto guid = u"000A27000000F00D"_s;
        DeviceWork worker(paths, guid);
        const std::atomic_bool cancel{false};
        const auto ignore = [](const Progress &) {};
        DeviceRequest request{Operation::Stage};
        request.ids = {item.id};
        auto result = worker.run(request, cancel, ignore);
        QVERIFY2(result.result.ok(), qPrintable(result.result.message));
        QCOMPARE(result.tracks.size(), 1);
        const auto root = result.properties.value(u"StagingPath"_s).toString();
        DeviceRequest edit{Operation::Edit};
        edit.ids = {result.tracks.first().value(u"id"_s).toString()};
        edit.edit = parseEditFields({{u"title"_s, u"Personal title"_s}});
        result = worker.run(edit, cancel, ignore);
        QVERIFY2(result.result.ok(), qPrintable(result.result.message));
        const auto relative = result.tracks.first().value(u"id"_s).toString();
        const auto staged = QDir(root).filePath(relative);
        const auto original = readTags(staged);
        QVERIFY(original && !original->cover.isEmpty());
        QCOMPARE(original->tags.title, u"Personal title"_s);
        const auto sidecar = QDir(library).filePath(u"Original.webp"_s);
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=blue:s=80x80"_s,
                                     u"-frames:v"_s, u"1"_s, sidecar},
                                    error),
                 error.constData());
        result = worker.run(request, cancel, ignore);
        QVERIFY2(result.result.ok(), qPrintable(result.result.message));
        QCOMPARE(result.tracks.size(), 1);
        QCOMPARE(result.tracks.first().value(u"id"_s).toString(), relative);
        const auto refreshed = readTags(staged);
        QVERIFY(refreshed && !refreshed->cover.isEmpty());
        QVERIFY(refreshed->cover != original->cover);
        QCOMPARE(refreshed->tags.title, original->tags.title);
        QCOMPARE(refreshed->tags.artists, original->tags.artists);
        QVERIFY(worker.run(request, cancel, ignore).result.ok());
        QCOMPARE(readTags(staged)->cover, refreshed->cover);
    }
};
QTEST_GUILESS_MAIN(VideoArtworkTest)
#include "tst_video_artwork.moc"
