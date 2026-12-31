// SPDX-License-Identifier: GPL-3.0-or-later
#include "files/media_generation.h"
#include "media/conversion_cache.h"
#include "media/probe.h"
#include "planner/planner.h"
#include "staging/staging_folder.h"
#include "library/sqlite_store.h"
#include "staging/staging_path.h"
#include "../media/ffmpeg_fixture.h"

#include <QDir>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <limits>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

const StagingDevice device{u"000A270012345678"_s, u"MC297"_s, u"Synthetic9ZU"_s};

bool writeFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

TrackTags songTags() {
    TrackTags tags;
    tags.title = u"Song"_s;
    tags.artists = {u"Artist"_s};
    tags.albumArtists = {u"Album Artist"_s};
    tags.album = u"Album"_s;
    tags.trackNumber = 3;
    return tags;
}

ProbeResult fakeProbe(const QString &path) {
    ProbeResult result;
    result.inputPath = path;
    result.sizeBytes = QFileInfo(path).size();
    result.durationMs = result.sizeBytes > 0 ? 1000 : 0;
    const bool mp3 = path.endsWith(u".mp3"_s);
    result.container = mp3 ? Container::Mp3 : Container::Other;
    ProbeStream audio;
    audio.index = 0;
    audio.type = StreamType::Audio;
    audio.codec = mp3 ? u"mp3"_s : u"opus"_s;
    audio.channels = 2;
    audio.sampleRate = 44100;
    audio.bitRate = 128000;
    audio.mpegVersion = MpegVersion::V1;
    audio.mpegLayer = 3;
    result.streams.append(audio);
    if (!mp3) {
        ProbeStream video;
        video.type = StreamType::Video;
        video.index = 1;
        video.codec = u"vp9"_s;
        video.maxFrameRate = {25, 1};
        result.streams.append(video);
    }
    return result;
}

LibraryItem songItem(const QString &path) {
    LibraryItem item;
    item.path = path;
    item.tags = songTags();
    item.contentHash = sha256File(path);
    item.available = true;
    return item;
}

std::optional<ReadTagsResult> fakeTags(const QString &, Container) {
    return ReadTagsResult{songTags(), {}, 0};
}

// Work directories and files anywhere in staging except the published media.
QStringList leftovers(const QString &root) {
    QStringList found;
    QDirIterator it(root, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto name = QFileInfo(it.next()).fileName();
        if (name.startsWith(u"import-") || name.startsWith(u".iput-"))
            found.append(it.filePath());
    }
    return found;
}

} // namespace

class StagingFolderTest : public QObject {
    Q_OBJECT

private slots:
    void batchRetriesFailedRootListing() {
        int listings = 0;
        StagingNameAllocator names(u"/unavailable"_s,
                                   [&](const QString &, bool) -> std::optional<QStringList> {
                                       if (++listings == 1)
                                           return std::nullopt;
                                       return QStringList{};
                                   });
        QVERIFY(!names.load());
        QVERIFY(names.load());
        QVERIFY(names.load());
        QCOMPARE(listings, 2);
    }

    void unlistableSiblingDoesNotBlockDestination() {
        if (geteuid() == 0)
            QSKIP("Directory permissions cannot block root");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.filePath(u"stage"_s));
        const auto source = dir.filePath(u"source.mp3"_s);
        QVERIFY(writeFile(source, "music"));
        StagingFolder staging(root.path(), {{fakeProbe, fakeTags}, {}});
        QVERIFY(staging.initialize(device));
        const auto tags = songTags();
        const auto parent = QFileInfo(stagingPathFor(tags, MediaKind::Music)).path();
        QVERIFY(root.mkpath(parent));
        QVERIFY(root.mkdir(u"Private"_s));
        const auto privateDir = root.filePath(u"Private"_s);
        const auto dest = root.filePath(parent);
        const auto restore = qScopeGuard([&] {
            QFile::setPermissions(privateDir,
                                  QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            QFile::setPermissions(dest, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        });
        QVERIFY(QFile::setPermissions(privateDir, QFile::ExeOwner));
        StagingNameAllocator names(root.path());
        QVERIFY(QFile::setPermissions(dest, QFile::ExeOwner));
        QVERIFY(!staging.importDeviceTrack(source, tags, true, nullptr, &names));
        QVERIFY(
            QFile::setPermissions(dest, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QCOMPARE(staging.importDeviceTrack(source, tags, true, nullptr, &names),
                 std::optional{stagingPathFor(tags, MediaKind::Music)});
    }

    void stageReservationReleasedAfterTagFailure() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"source.mp3"_s);
        QVERIFY(writeFile(source, "music"));
        const auto root = dir.filePath(u"stage"_s);
        bool fail = true;
        StagingFolder staging(root,
                              {{fakeProbe, fakeTags},
                               [&](const auto &, const auto &, const auto &) { return !fail; }});
        QVERIFY(staging.initialize(device));
        StagingNameAllocator batch(root);
        const auto item = songItem(source);
        QVERIFY(!staging.stageFromLibrary(item, {}, nullptr, &batch));
        fail = false;
        const auto next = staging.stageFromLibrary(item, {}, nullptr, &batch);
        QVERIFY(next);
        QVERIFY(!next->contains(u" (2)"_s));
    }

    void stageConflictRechecksSourceAndCancellation_data() {
        QTest::addColumn<bool>("cancelInstead");
        QTest::newRow("changed source") << false;
        QTest::newRow("cancelled") << true;
    }

    void stageConflictRechecksSourceAndCancellation() {
        QFETCH(bool, cancelInstead);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"source.mp3"_s);
        QVERIFY(writeFile(source, "music"));
        const QDir root(dir.filePath(u"stage"_s));
        std::atomic_bool cancel{false};
        QString leaf;
        StagingFolder staging(
            root.path(),
            {{fakeProbe, fakeTags}, [&](const auto &working, const auto &tags, const auto &) {
                 leaf = QFileInfo(stagingPathFor(tags, MediaKind::Music)).fileName();
                 return writeFile(
                     QFileInfo(working).absoluteDir().absoluteFilePath(u"../"_s + leaf),
                     "competing copy");
             }});
        QVERIFY(staging.initialize(device));
        bool refreshed = false;
        StagingNameAllocator batch(
            root.path(), [&](const QString &, bool recursive) -> std::optional<QStringList> {
                if (recursive || leaf.isEmpty())
                    return QStringList{};
                refreshed = true;
                if (cancelInstead)
                    cancel = true;
                else if (!writeFile(source, "changed music"))
                    return std::nullopt;
                return QStringList{leaf};
            });
        StageOptions options;
        options.conversion.cancel = &cancel;
        const auto saved = staging.stageFromLibrary(songItem(source), options, nullptr, &batch);
        QVERIFY(refreshed);
        QVERIFY(!saved);
    }

    void importCancellationAfterSuccessfulProbeKeepsKind() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        std::atomic_bool cancel{false};
        StagingFolder staging(dir.filePath(u"stage"_s), {{[&](const QString &file) {
                                                              cancel = true;
                                                              return fakeProbe(file);
                                                          },
                                                          fakeTags},
                                                         {}});
        QVERIFY(staging.initialize(device));
        const auto source = dir.filePath(u"song.mp3"_s);
        QVERIFY(writeFile(source, "music"));
        const auto sourceHash = sha256File(source);
        QString error, kind;
        QVERIFY(!staging.importDeviceTrack(source, songTags(), true, &error, nullptr, {&cancel},
                                           &kind));
        QCOMPARE(mediaFailureFromKey(kind), std::optional(MediaFailure::Cancelled));
        QCOMPARE(error, userReason(MediaFailure::Cancelled, MediaOperation::Inspect));
        const auto music = QDir(dir.filePath(u"stage/Music"_s));
        QVERIFY(!QDirIterator(music.path(), QDir::Files, QDirIterator::Subdirectories).hasNext());
        QCOMPARE(sha256File(source), sourceHash);
    }

    void scanCancellationAfterSuccessfulProbeHasMessage() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        std::atomic_bool cancel{false};
        StagingFolder staging(dir.path(), {{[&](const QString &file) {
                                                cancel = true;
                                                return fakeProbe(file);
                                            },
                                            fakeTags},
                                           {}});
        QVERIFY(staging.initialize(device));
        QVERIFY(QDir(dir.path()).mkdir(u"Music"_s));
        QVERIFY(writeFile(dir.filePath(u"Music/song.mp3"_s), "music"));
        QString error;
        QVERIFY(!staging.scan(&error, {}, nullptr, nullptr, {&cancel}));
        QCOMPARE(error, u"Staging scan cancelled"_s);
    }

    void libraryConflictReusesIdenticalAndSaveReturnsUnindexedPath_data() {
        QTest::addColumn<bool>("identical");
        QTest::newRow("identical") << true;
        QTest::newRow("different") << false;
    }

    void libraryConflictReusesIdenticalAndSaveReturnsUnindexedPath() {
        QFETCH(bool, identical);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir stagingDir(dir.filePath(u"stage"_s)), library(dir.filePath(u"library"_s));
        StagingFolder staging(stagingDir.path(), {{fakeProbe, fakeTags}, {}});
        QVERIFY(staging.initialize(device));
        QVERIFY(stagingDir.mkdir(u"Music"_s));
        QVERIFY(QDir().mkpath(library.filePath(u"Artist/Album"_s)));
        const auto track = u"Music/song.mp3"_s;
        QVERIFY(writeFile(stagingDir.filePath(track), "music"));
        const LibraryIndex index(dir.filePath(u"library.db"_s),
                                 {[](const QString &) { return ProbeResult{}; }});
        QVERIFY(index.scanFolder(library.path(), FolderKind::Music));
        const auto intended = library.filePath(u"Artist/Album/03 Song.mp3"_s);
        QVERIFY(writeFile(intended, identical ? "music" : "different"));
        int parentReads = 0;
        StagingNameAllocator batch(
            library.path(), [&](const QString &, bool recursive) -> std::optional<QStringList> {
                if (recursive)
                    return QStringList{};
                // The first conflict refresh observes the other publisher's file.
                return ++parentReads == 1 ? QStringList{} : QStringList{u"03 Song.mp3"_s};
            });
        const auto published =
            staging.publishToLibrary(track, library.path(), index, nullptr, &batch);
        QVERIFY(published);
        QVERIFY(parentReads > 0);
        QString error;
        const auto saved = staging.saveToLibrary(track, library.path(), index, &error);
        const auto expected =
            identical ? intended : library.filePath(u"Artist/Album/03 Song (2).mp3"_s);
        if (!identical)
            QVERIFY(saved);
        QCOMPARE(*published, expected);
        QVERIFY(saved);
        QCOMPARE(saved->absolutePath, expected);
        QVERIFY(saved->libraryItemId.isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void batchImportEnumeratesRootAndCachesDestinationParent() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto root = dir.filePath(u"staging"_s);
        const auto source = dir.filePath(u"source.mp3"_s);
        QVERIFY(writeFile(source, "media"));
        StagingFolder staging(root, {{fakeProbe, fakeTags}, {}});
        QVERIFY(staging.initialize(device));
        auto tags = songTags();
        tags.albumArtists = {u"Artist"_s};
        tags.title = u"Caf\u00e9"_s;
        const auto folded = u"Music/artist/Album/03 Cafe\u0301.mp3"_s;
        QVERIFY(QDir(root).mkpath(u"Music/artist/Album"_s));
        QVERIFY(writeFile(QDir(root).filePath(folded), "keep"));
        const auto listedRoot = QStringList{folded};
        QList<QPair<QString, bool>> listings;
        StagingNameAllocator names(
            root, [&](const QString &path, bool recursive) -> std::optional<QStringList> {
                listings.append({QDir::cleanPath(path), recursive});
                if (recursive)
                    return listedRoot;
                return QDir(path).entryList(QDir::AllEntries | QDir::System | QDir::Hidden |
                                            QDir::NoDotAndDotDot);
            });
        QCOMPARE(staging.importDeviceTrack(source, tags, true, nullptr, &names),
                 std::optional{u"Music/Artist/Album/03 Caf\u00e9 (2).mp3"_s});
        const auto destination = QDir(root).filePath(u"Music/Artist/Album"_s);
        const QDir dest(destination);
        for (const auto &name : {u"File"_s, u"Directory"_s, u"Symlink"_s}) {
            const auto leaf = u"03 %1.mp3"_s.arg(name);
            if (name == u"File"_s)
                QVERIFY(writeFile(dest.filePath(leaf), "outside"));
            else if (name == u"Directory"_s)
                QVERIFY(dest.mkdir(leaf));
            else
                QVERIFY(QFile::link(dest.filePath(u"missing"_s), dest.filePath(leaf)));
            tags.title = name;
            const auto imported = staging.importDeviceTrack(source, tags, true, nullptr, &names);
            QCOMPARE(imported, std::optional{u"Music/Artist/Album/03 %1 (2).mp3"_s.arg(name)});
        }
        for (int i = 4; i < 5000; ++i) {
            tags.title = u"Track %1"_s.arg(i);
            const auto imported = staging.importDeviceTrack(source, tags, true, nullptr, &names);
            QCOMPARE(imported, std::optional{stagingPathFor(tags, MediaKind::Music)});
        }
        QCOMPARE(listings, (QList<QPair<QString, bool>>{{root, true},
                                                        {destination, false},
                                                        {destination, false},
                                                        {destination, false},
                                                        {destination, false}}));
        QFile external(dest.filePath(u"03 File.mp3"_s));
        QVERIFY(external.open(QIODevice::ReadOnly));
        QCOMPARE(external.readAll(), QByteArray("outside"));
        QVERIFY(QFileInfo(dest.filePath(u"03 Directory.mp3"_s)).isDir());
        const QFileInfo link(dest.filePath(u"03 Symlink.mp3"_s));
        QVERIFY(link.isSymLink() && !link.exists());
    }

    void actionAndRecipe() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto song = dir.filePath(u"song.mp3"_s);
        const auto video = dir.filePath(u"video.webm"_s);
        QVERIFY(writeFile(song, "mp3"));
        QVERIFY(writeFile(video, "webm"));
        QCOMPARE(decideStagingAction(fakeProbe(song), MediaKind::Music), StageAction::Copy);
        QCOMPARE(decideStagingAction(fakeProbe(video), MediaKind::MusicVideo),
                 StageAction::Convert);
        QCOMPARE(decideStagingAction(fakeProbe(video), MediaKind::Music), StageAction::Reject);
        QCOMPARE(decideStagingAction({}, MediaKind::Music), StageAction::Reject);
        QVERIFY(conversionRecipeId(Framing::Crop, VideoEncoder::Libx264) !=
                conversionRecipeId(Framing::Pad, VideoEncoder::Libx264));
        QVERIFY(conversionRecipeId(Framing::Pad, VideoEncoder::Vaapi) !=
                conversionRecipeId(Framing::Pad, VideoEncoder::Libx264));
    }

    void deviceAndState() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StagingFolder stage(dir.path());
        QVERIFY(stage.initialize(device));
        QVERIFY(stage.initialize(device));
        QVERIFY(!stage.initialize({u"another"_s, {}, {}}));
        QVERIFY(stage.readDevice() == device);
        QVERIFY(stage.readLastSync()->isEmpty());
        const auto path = u"Music/a.mp3"_s;
        const LastSyncRecord record{{path, {std::numeric_limits<quint64>::max(), "fingerprint"}}};
        QVERIFY(stage.writeLastSync(record));
        QVERIFY(!stage.writeLastSync({{u"../bad"_s, {23, "bad"}}}));
        const StagingFolder reopened(dir.path());
        const auto read = reopened.readLastSync();
        QVERIFY(read && read->size() == 1 && read->contains(path));
        QCOMPARE(read->value(path).dbid, record.value(path).dbid);
        QCOMPARE(read->value(path).fingerprint, record.value(path).fingerprint);
        QVERIFY(QFile::remove(dir.filePath(u".iput/state.db"_s)));
        QVERIFY(reopened.readLastSync()->isEmpty());
    }

    void restoreReplacesLastSyncAndMountFlags() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StagingFolder stage(dir.path());
        QVERIFY(stage.initialize(device));
        QVERIFY(stage.writeLastSync({{u"Music/new.mp3"_s, {23, "new"}}}, nullptr,
                                    {{u"Music"_s, true}, {u"Music Videos"_s, true}}));
        const auto path = u"Music/old.mp3"_s;
        const LastSyncRecord records{{path, {11598758528483558779ull, "old"}}};
        const TypedFolderMounts mounts{{u"Music Videos"_s, false}};
        for (int i = 0; i < 2; ++i) {
            QVERIFY(stage.replaceLastSync(records, mounts));
            QCOMPARE(*stage.readLastSyncMounts(), mounts);
            const auto restored = stage.readLastSync();
            QVERIFY(restored && restored->size() == 1);
            QCOMPARE(restored->value(path).dbid, records.value(path).dbid);
            QCOMPARE(restored->value(path).fingerprint, records.value(path).fingerprint);
        }
        QVERIFY(stage.replaceLastSync({}, {}));
        QVERIFY(stage.readLastSync()->isEmpty());
        QVERIFY(stage.readLastSyncMounts()->isEmpty());
    }

    void scanAndPlaylists() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkdir(u"Music"_s));
        QVERIFY(root.mkdir(u"Music Videos"_s));
        QVERIFY(root.mkdir(u"Playlists"_s));
        QVERIFY(writeFile(dir.filePath(u"Music/Song.mp3"_s), "song"));
        QVERIFY(writeFile(dir.filePath(u"Music/cover.jpg"_s), "ignore"));
        QVERIFY(writeFile(dir.filePath(u"Music Videos/Wrong.webm"_s), "video"));
        QVERIFY(writeFile(dir.filePath(u"ignored.mp3"_s), "ignored"));
        QVERIFY(writeFile(dir.filePath(u"Playlists/Set.m3u8"_s), "../Music/Song.mp3\n"));
        QVERIFY(writeFile(dir.filePath(u"Playlists/Stream.m3u8"_s),
                          "#EXTM3U\n#EXT-X-VERSION:3\nstream.ts\n"));
        const StagingFolder stage(dir.path(), {{fakeProbe, fakeTags}, {}});
        QVERIFY(stage.initialize(device));
        const auto snapshot = stage.scan();
        QVERIFY(snapshot);
        QCOMPARE(snapshot->size(), 2);
        const auto song = snapshot->value(u"Music/Song.mp3"_s);
        QCOMPARE(song.fingerprint, sha256File(dir.filePath(u"Music/Song.mp3"_s)));
        QCOMPARE(song.durationMs, 1000);
        QVERIFY(song.conversionReason.isEmpty());
        QVERIFY(!snapshot->value(u"Music Videos/Wrong.webm"_s).conversionReason.isEmpty());
        const auto playlists = stage.scanPlaylists();
        QVERIFY(playlists && playlists->size() == 1);
        QCOMPARE(playlists->first().content.entries.first().spelling, u"../Music/Song.mp3"_s);
        QVERIFY(!StagingFolder(dir.filePath(u"gone"_s)).scan());
    }

    void scanProgress() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkpath(u"Music"_s));
        QVERIFY(writeFile(dir.filePath(u"Music/a.mp3"_s), "song"));
        QVERIFY(writeFile(dir.filePath(u"Music/b.mp3"_s), "song"));
        QVERIFY(writeFile(dir.filePath(u"Music/cover.jpg"_s), "not media"));
        QList<ScanProgress> progress;
        const StagingFolder stage(dir.path(), {{fakeProbe, fakeTags}, {}});
        QVERIFY(stage.initialize(device));
        const auto snapshot = stage.scan(nullptr, [&](const ScanProgress &p) {
            if (progress.isEmpty() || progress.last().itemsDone != p.itemsDone)
                progress << p;
            return true;
        });
        QVERIFY(snapshot);
        QCOMPARE(snapshot->size(), 2);
        QCOMPARE(progress.size(), 3);
        for (qsizetype i = 0; i < progress.size(); ++i) {
            QCOMPARE(progress[i].itemsDone, quint32(i));
            QCOMPARE(progress[i].itemsTotal, 2);
        }
        QCOMPARE(progress[0].currentItem, u"a.mp3"_s);
        QCOMPARE(progress[1].currentItem, u"b.mp3"_s);
        QVERIFY(progress.last().currentItem.isEmpty());
    }

    void lazyFingerprintIsComputedOnlyWhenRequested() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(u"Music"_s));
        const auto path = u"Music/a.mp3"_s;
        QVERIFY(writeFile(dir.filePath(path), "song"));
        int inspections = 0, bytesRead = 0;
        const StagingMedia media{
            .readers = {[&](const QString &file) {
                            ++inspections;
                            return fakeProbe(file);
                        },
                        fakeTags},
            .fingerprint = [&](int fd, qint64 size, const FingerprintProgress &) {
                return scanFingerprint(fd, size, [&](qint64 bytes) {
                    bytesRead += int(bytes);
                    return true;
                });
            }};
        const StagingFolder stage(dir.path(), media);
        QVERIFY(stage.initialize(device));
        const auto never = [](const QString &, qint64) { return false; };
        auto scan = [&] { return stage.scan(nullptr, {}, nullptr, nullptr, {}, never); };
        auto first = scan();
        QVERIFY(first && first->value(path).fingerprint.isEmpty());
        QCOMPARE(inspections, 1);
        QCOMPARE(bytesRead, 0);
        QVERIFY(writeFile(dir.filePath(path), "edit"));
        auto changed = scan();
        QVERIFY(changed && changed->value(path).fingerprint.isEmpty());
        QCOMPARE(inspections, 2);
        QCOMPARE(bytesRead, 0);
        QVERIFY(stage.fillFingerprints(*changed, {path}, {}));
        QCOMPARE(bytesRead, 4);
        StagingFolder restarted(dir.path(), media);
        const auto warm = restarted.scan(nullptr, {}, nullptr, nullptr, {}, never);
        QVERIFY(warm);
        QCOMPARE(*warm, *changed);
        QCOMPARE(inspections, 2);
        QCOMPARE(bytesRead, 4);
    }

    void forgetsOnlyTheDeviceCatalog() {
        const QTemporaryDir dir;
        const QDir mount(dir.filePath(u"mount"_s));
        QVERIFY(mount.mkpath(u"iPod_Control/iTunes"_s));
        QVERIFY(writeFile(mount.filePath(u"iPod_Control/iTunes/iTunesDB"_s), "database"));
        const StagingFolder stage(dir.filePath(u"stage"_s));
        QVERIFY(stage.initialize(device));
        DeviceCatalog catalog{deviceCatalogGeneration(mount.path())};
        stage.saveDeviceCatalog(mount.path(), catalog);
        QVERIFY(stage.readDeviceCatalog(mount.path()));
        const detail::SqliteStore db(dir.filePath(u"stage/.iput/state.db"_s));
        QVERIFY(db.exec("INSERT INTO media_scan_v1 VALUES"
                        "('device','song','generation',X'01',NULL),"
                        "('probe','song','generation',X'02',NULL),"
                        "('thumbnail','song','generation',X'03',NULL)"));
        stage.forgetDeviceCatalog();
        QVERIFY(!stage.readDeviceCatalog(mount.path()));
        const auto rows = db.prepare("SELECT count(*) FROM media_scan_v1");
        QVERIFY(rows);
        QCOMPARE(sqlite3_step(rows.get()), SQLITE_ROW);
        QCOMPARE(sqlite3_column_int(rows.get(), 0), 3);
        sqlite3_reset(rows.get());
        stage.forgetDeviceCatalog(); // Idempotent, including before the first catalog.
        stage.saveDeviceCatalog(mount.path(), catalog);
        QVERIFY(stage.readDeviceCatalog(mount.path()));
        QVERIFY(db.exec("CREATE TRIGGER fail_forget BEFORE DELETE ON media_scan_v1 "
                        "BEGIN SELECT RAISE(ABORT,'injected cache failure'); END"));
        stage.forgetDeviceCatalog(); // A cache failure is logged, never a device-write failure.
        QVERIFY(stage.readDeviceCatalog(mount.path()));
        const StagingFolder absent(dir.filePath(u"absent"_s));
        absent.forgetDeviceCatalog();
        QVERIFY(!QFileInfo::exists(dir.filePath(u"absent"_s)));
    }

    void catalogGenerationUsesPlayCountsContent() {
        const QTemporaryDir dir;
        const QDir mount(dir.filePath(u"mount"_s));
        QVERIFY(mount.mkpath(u"iPod_Control/iTunes"_s));
        QVERIFY(writeFile(mount.filePath(u"iPod_Control/iTunes/iTunesDB"_s), "database"));
        const auto counts = mount.filePath(u"iPod_Control/iTunes/Play Counts"_s);
        const auto missing = deviceCatalogGeneration(mount.path());
        QVERIFY(!missing.isEmpty());
        QVERIFY(missing.endsWith(u":plays:missing"_s));
        QVERIFY(writeFile(counts, "first"));
        const auto first = deviceCatalogGeneration(mount.path());
        QVERIFY(first.endsWith(
            u":plays:"_s + QString::fromLatin1(QCryptographicHash::hash(QByteArrayView("first"),
                                                                        QCryptographicHash::Sha256)
                                                   .toHex())));
        const auto before = FileGeneration::read(counts);
        QVERIFY(before);
        QVERIFY(writeFile(counts, "other"));
        const timespec times[]{{0, UTIME_OMIT}, {before->mtimeSeconds, before->mtimeNs}};
        QCOMPARE(::utimensat(AT_FDCWD, QFile::encodeName(counts).constData(), times, 0), 0);
        const auto changed = deviceCatalogGeneration(mount.path());
        QVERIFY(!changed.isEmpty());
        QVERIFY(changed != first);
        QVERIFY(changed != missing);
        QVERIFY(writeFile(counts, {}));
        const auto empty = deviceCatalogGeneration(mount.path());
        QVERIFY(empty.endsWith(
            u":plays:"_s +
            QString::fromLatin1(
                QCryptographicHash::hash(QByteArrayView{}, QCryptographicHash::Sha256).toHex())));
        QVERIFY(empty != missing);
        QVERIFY(geteuid() != 0); // The assigned test lane runs as tester.
        QVERIFY(QFile::setPermissions(counts, {}));
        const auto restore = qScopeGuard(
            [&] { QFile::setPermissions(counts, QFile::ReadOwner | QFile::WriteOwner); });
        QVERIFY(deviceCatalogGeneration(mount.path()).isEmpty());
        QVERIFY(QFile::setPermissions(counts, QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(QFile::remove(counts));
        QCOMPARE(deviceCatalogGeneration(mount.path()), missing);
        QVERIFY(QFile::link(mount.filePath(u"iPod_Control/iTunes/iTunesDB"_s), counts));
        QVERIFY(deviceCatalogGeneration(mount.path()).isEmpty());
    }

    // A FAT remount gives every iPod file a new inode and ctime, may change st_dev, the
    // mount point and the name case. Unchanged tracks and the catalog must stay cached;
    // a track with a new mtime is read again.
    void deviceCachesSurviveRemount() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto music = u"iPod_Control/Music/F00"_s, track = music + u"/ABCD.mp3"_s;
        const auto database = u"iPod_Control/iTunes/iTunesDB"_s;
        const QDir first(dir.filePath(u"IPOD"_s)), second(dir.filePath(u"IPOD1"_s));
        for (const auto &mount : {first, second})
            QVERIFY(mount.mkpath(music) && mount.mkpath(u"iPod_Control/iTunes"_s));
        QVERIFY(writeFile(first.filePath(track), "track bytes"));
        QVERIFY(writeFile(first.filePath(database), "database"));
        qint64 bytesRead = 0;
        const StagingMedia media{
            .fingerprint = [&](int fd, qint64 size, const FingerprintProgress &report) {
                qint64 last = 0;
                return scanFingerprint(fd, size, [&](qint64 total) {
                    bytesRead += total - last;
                    last = total;
                    return report(total);
                });
            }};
        const StagingFolder stage(dir.filePath(u"stage"_s), media);
        QVERIFY(stage.initialize(device));
        const auto scan = [&](const QDir &mount, const QString &relative) {
            bytesRead = 0;
            const auto path = mount.filePath(relative);
            const auto hashes = stage.scanDeviceFingerprints(mount.path(), {path}, {}, {});
            return hashes ? hashes->value(path) : QByteArray{};
        };
        const auto hash = sha256File(first.filePath(track));
        QCOMPARE(scan(first, track), hash);
        QCOMPARE(bytesRead, 11);

        const OpenMediaGeneration db(first.filePath(database), true);
        QVERIFY(db.deviceIdentity(first.path()));
        DeviceCatalog catalog{deviceCatalogGeneration(first.path())};
        DatabaseTrack row;
        row.mediaPath = first.filePath(track);
        row.dbid = 7;
        row.tags = songTags();
        catalog.tracks.append(row);
        stage.saveDeviceCatalog(first.path(), catalog);
        const auto cached = stage.readDeviceCatalog(first.path());
        QVERIFY(cached && !cached->dirty);

        // Remount: new inodes and ctimes under a new mount point; same names, sizes, mtimes.
        for (const auto &relative : {track, database}) {
            QVERIFY(QFile::copy(first.filePath(relative), second.filePath(relative)));
            QFile copy(second.filePath(relative));
            QVERIFY(copy.open(QIODevice::ReadWrite));
            QVERIFY(copy.setFileTime(QFileInfo(first.filePath(relative)).lastModified(),
                                     QFileDevice::FileModificationTime));
        }
        const auto before = FileGeneration::read(first.filePath(track));
        const auto after = FileGeneration::read(second.filePath(track));
        QVERIFY(before && after && before->inode != after->inode);
        QVERIFY(QDir(first).removeRecursively());
        const auto remounted = stage.readDeviceCatalog(second.path());
        QVERIFY(remounted && !remounted->dirty);
        QCOMPARE(remounted->tracks.value(0).mediaPath, second.filePath(track));
        QCOMPARE(scan(second, track), hash);
        QCOMPARE(bytesRead, 0);

        // FAT names are case-insensitive: another spelling of the same file is still cached.
        const auto renamed = music + u"/abcd.MP3"_s;
        QVERIFY(QFile::rename(second.filePath(track), second.filePath(renamed)));
        QCOMPARE(scan(second, renamed), hash);
        QCOMPARE(bytesRead, 0);

        // A changed track (new mtime) is read again.
        QFile changed(second.filePath(renamed));
        QVERIFY(changed.open(QIODevice::ReadWrite));
        QVERIFY(changed.setFileTime(QFileInfo(changed).lastModified().addSecs(10),
                                    QFileDevice::FileModificationTime));
        changed.close();
        QCOMPARE(scan(second, renamed), hash);
        QCOMPARE(bytesRead, 11);
        QCOMPARE(scan(second, renamed), hash);
        QCOMPARE(bytesRead, 0);
    }

    void watcherHintRevisitsOnlyTheNamedTrack() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(u"Music"_s));
        const auto track = u"Music/a.mp3"_s;
        const auto other = u"Music/b.mp3"_s;
        QVERIFY(writeFile(dir.filePath(track), "one"));
        QVERIFY(writeFile(dir.filePath(other), "two"));
        QStringList probes;
        const StagingMedia media{.readers = {[&](const QString &path) {
                                                 probes.append(QFileInfo(path).fileName());
                                                 return fakeProbe(path);
                                             },
                                             fakeTags}};
        const StagingFolder stage(dir.path(), media);
        QVERIFY(stage.initialize(device));
        quint64 bytesRead = 0;
        const auto scan = [&](const std::optional<QSet<QString>> &hint) {
            return stage.scan(
                nullptr,
                [&](const ScanProgress &p) {
                    bytesRead = p.bytesRead;
                    return true;
                },
                nullptr, nullptr, {}, {}, hint);
        };
        QVERIFY(scan(std::nullopt));
        QCOMPARE(probes, (QStringList{u"a.mp3"_s, u"b.mp3"_s}));
        QCOMPARE(bytesRead, 6u);
        probes.clear();
        QVERIFY(scan(QSet<QString>{track}));
        QCOMPARE(probes, QStringList{u"a.mp3"_s});
        QCOMPARE(bytesRead, 3u);
        probes.clear();
        QVERIFY(writeFile(dir.filePath(other), "replacement"));
        QVERIFY(scan(QSet<QString>{})); // Even without a watch event, identity mismatches count.
        QCOMPARE(probes, QStringList{u"b.mp3"_s});
        QCOMPARE(bytesRead, 11u);
        probes.clear();
        QVERIFY(scan(std::nullopt)); // Full identity pass after a failed watch still reuses hits.
        QVERIFY(probes.isEmpty());
        QCOMPARE(bytesRead, 0u);
    }

    void scanReusesFileInspection_data() {
        QTest::addColumn<QString>("change");
        QTest::newRow("unchanged") << u"unchanged"_s;
        QTest::newRow("new mtime and same size") << u"edit"_s;
        QTest::newRow("same mtime but new ctime") << u"ctime"_s;
        QTest::newRow("new inode") << u"replace"_s;
        QTest::newRow("restart") << u"restart"_s;
    }

    void scanReusesFileInspection() {
        QFETCH(QString, change);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(u"Music"_s));
        const auto a = u"Music/a.mp3"_s, b = u"Music/b.mp3"_s;
        const auto path = dir.filePath(a);
        QVERIFY(writeFile(path, "first"));
        QVERIFY(writeFile(dir.filePath(b), "other"));
        QStringList hashed, probed, tagged;
        const StagingMedia media{
            .readers = {[&](const QString &file) {
                            probed.append(file);
                            return fakeProbe(file);
                        },
                        [&](const QString &file, Container container) {
                            tagged.append(file);
                            return fakeTags(file, container);
                        }},
            .fingerprint = [&](int fd, qint64 size, const FingerprintProgress &report) {
                hashed.append(QFile::symLinkTarget(u"/proc/self/fd/%1"_s.arg(fd)));
                return scanFingerprint(fd, size, report);
            }};
        auto stage = std::make_unique<StagingFolder>(dir.path(), media);
        QVERIFY(stage->initialize(device));
        // This is also the pre-cache state layout: only the last-sync record is present.
        QVERIFY(stage->writeLastSync({{a, {9, sha256File(path)}}}));
        const auto first = stage->scan();
        QVERIFY(first && first->size() == 2);
        QCOMPARE(first->value(a).fingerprint, sha256File(path));
        QCOMPARE(first->value(a).durationMs, 1000);
        QCOMPARE(probed, (QStringList{path, dir.filePath(b)}));
        QCOMPARE(hashed, probed);
        QCOMPARE(tagged, probed);
        hashed.clear();
        probed.clear();
        tagged.clear();

        const bool changed = change == u"edit" || change == u"ctime" || change == u"replace";
        if (change == u"restart") {
            stage.reset();
            stage = std::make_unique<StagingFolder>(dir.path(), media);
        } else if (change == u"replace") {
            QVERIFY(QFile::rename(path, dir.filePath(u"old"_s)));
            QVERIFY(writeFile(path, "after"));
        } else if (changed) {
            const auto native = QFile::encodeName(path);
            struct stat old{};
            QVERIFY(::stat(native.constData(), &old) == 0);
            QVERIFY(writeFile(path, "after"));
            const timespec times[] = {
                old.st_atim,
                {old.st_mtim.tv_sec + (change == u"edit" ? 1 : 0), old.st_mtim.tv_nsec}};
            QVERIFY(::utimensat(AT_FDCWD, native.constData(), times, 0) == 0);
        }
        const auto second = stage->scan();
        QVERIFY(second && second->size() == 2);
        QCOMPARE(probed, changed ? QStringList{path} : QStringList{});
        QCOMPARE(hashed, probed);
        QCOMPARE(tagged, probed);
        if (!changed)
            QCOMPARE(*second, *first);
        QCOMPARE(second->value(a).fingerprint, sha256File(path));
        QCOMPARE(second->value(b).fingerprint, first->value(b).fingerprint);
        QCOMPARE(stage->readLastSync()->value(a).fingerprint, first->value(a).fingerprint);
    }

    void uncertainMediaPathsDoNotAuthorizeRemovals_data() {
        QTest::addColumn<QString>("scenario");
        QTest::newRow("album-link") << u"album-link"_s;
        QTest::newRow("link-loop") << u"link-loop"_s;
        QTest::newRow("missing-typed-folder") << u"missing-typed-folder"_s;
        QTest::newRow("unreadable-album") << u"unreadable-album"_s;
        QTest::newRow("readable-album") << u"readable-album"_s;
    }

    void uncertainMediaPathsDoNotAuthorizeRemovals() {
        QFETCH(QString, scenario);
        const QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.filePath(u"staging"_s));
        StagingFolder staging(root.path(), {{fakeProbe, fakeTags}, {}});
        QVERIFY(staging.initialize(device));
        const auto album = u"Music/Album"_s;
        const auto recorded = album + u"/Old.mp3"_s;
        const auto other =
            scenario == u"missing-typed-folder" ? u"Music Videos/New.mp4"_s : u"Music/New.mp3"_s;
        QVERIFY(root.mkpath(album));
        QVERIFY(root.mkpath(u"Music Videos"_s));
        QVERIFY(writeFile(root.filePath(recorded), "original"));
        QVERIFY(writeFile(root.filePath(other), "new"));
        const LastSyncRecord previous{{recorded, {1, sha256File(root.filePath(recorded))}}};
        QVERIFY(staging.writeLastSync(previous));
        const DeviceSnapshot snapshot{{{1, {u"/device/old"_s, "original"}}}, 1024};

        if (scenario == u"album-link") {
            const auto moved = temp.filePath(u"moved"_s);
            QVERIFY(root.rename(album, moved));
            QVERIFY(QFile::link(moved, root.filePath(album)));
        } else if (scenario == u"link-loop") {
            QVERIFY(QFile::remove(root.filePath(recorded)));
            QVERIFY(root.rmdir(album));
            QVERIFY(QFile::link(root.filePath(album), root.filePath(album)));
        } else if (scenario == u"missing-typed-folder") {
            QVERIFY(root.rename(u"Music"_s, temp.filePath(u"moved"_s)));
        } else if (scenario == u"unreadable-album") {
            QVERIFY(QFile::setPermissions(root.filePath(album), {}));
        } else {
            QVERIFY(QFile::remove(root.filePath(recorded)));
        }
        const auto restorePermissions = qScopeGuard([&] {
            if (scenario == u"unreadable-album")
                QFile::setPermissions(root.filePath(album),
                                      QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        });

        QString error;
        StagingCoverage coverage;
        const auto scanned = staging.scan(&error, {}, nullptr, &coverage);
        QVERIFY2(scanned, qPrintable(error));
        QVERIFY(scanned->contains(other));
        QVERIFY(!scanned->contains(recorded));
        const auto plan = planSync(previous, *scanned, snapshot, coverage.uncertain);
        if (scenario != u"missing-typed-folder")
            QCOMPARE(plan.adds, QList<QString>{other});
        if (scenario == u"readable-album") {
            QCOMPARE(plan.removes, QList<quint64>{1});
            QVERIFY(plan.problems.isEmpty());
            return;
        }
        QVERIFY(plan.removes.isEmpty());
        QCOMPARE(coverage.uncertain.size(), 1);
        QCOMPARE(coverage.uncertain.first().path,
                 scenario == u"missing-typed-folder" ? u"Music"_s : album);
        if (scenario == u"album-link" || scenario == u"link-loop")
            QCOMPARE(coverage.uncertain.first().reason,
                     u"Music/Album is a link; iPut does not follow links in the iPod folder"_s);
        else if (scenario == u"missing-typed-folder")
            QCOMPARE(coverage.uncertain.first().reason, u"The Music folder is missing"_s);
        else
            QVERIFY(!coverage.uncertain.first().reason.isEmpty());
        QCOMPARE(plan.problems.first().kind, SyncProblemKind::UncertainStagingPath);
        QCOMPARE(plan.problems.first().protectedTracks, 1);
    }

    void typedFolderDeviceChangeWithoutPriorObservation() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkdir(u"Music"_s));
        QVERIFY(root.mkdir(u"Music Videos"_s));
        bool changes = false;
        QMap<QString, int> reads;
        const auto observedDevice = [&](const QString &path, std::error_code &) {
            return std::optional<quint64>{++reads[path] == 1 && changes ? 1u : 2u};
        };
        StagingFolder staging(root.path(), {.filesystemDevice = observedDevice});
        QVERIFY(staging.initialize(device));
        const LastSyncRecord record{{u"Music/Old.mp3"_s, {1, "old"}},
                                    {u"Music Videos/Old.mp4"_s, {2, "old"}}};
        QVERIFY(staging.writeLastSync(record));
        for (const auto changed : {false, true}) {
            changes = changed;
            reads.clear();
            StagingCoverage coverage;
            QVERIFY(staging.scan(nullptr, {}, nullptr, &coverage));
            for (const auto &name : {u"Music"_s, u"Music Videos"_s}) {
                QCOMPARE(reads.value(root.filePath(name)), 2);
                QCOMPARE(isUncertainStagingPath(name, coverage.uncertain), changed);
                QCOMPARE(coverage.observedMounts.contains(name), !changed);
            }
        }
    }

    void successiveSyncsKeepMountProtection() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        StagingFolder staging(root.path());
        QVERIFY(staging.initialize(device));
        const auto music = u"Music"_s;
        const auto song = u"Music/Song.mp3"_s;
        QVERIFY(root.mkdir(music));
        const LastSyncRecord record{{song, {17, "old"}}};
        const DeviceSnapshot deviceSnapshot{{{17, {u"/device/Song.mp3"_s, "old"}}}, 1024};
        QVERIFY(staging.writeLastSync(record, nullptr, {{music, true}}));

        for (int sync = 0; sync < 2; ++sync) {
            StagingCoverage observed;
            const auto tracks = staging.scan(nullptr, {}, nullptr, &observed);
            QVERIFY(tracks);
            QCOMPARE(observed.uncertain.size(), 1);
            QCOMPARE(observed.uncertain.first().reason,
                     u"The Music folder was on another drive that is not mounted"_s);
            QVERIFY(!observed.observedMounts.contains(music));
            QVERIFY(
                planSync(record, *tracks, deviceSnapshot, observed.uncertain).removes.isEmpty());
            QVERIFY(staging.writeLastSync(record, nullptr, observed.observedMounts));
            QCOMPARE(staging.readLastSync()->value(song).dbid, 17u);
        }
    }

    void stageAndSaveWithoutSourceEdits() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"original.mp3"_s);
        const auto stageRoot = dir.filePath(u"staging"_s);
        const auto library = dir.filePath(u"library"_s);
        QVERIFY(QDir().mkpath(library));
        QVERIFY(writeFile(source, "original"));
        const auto sidecar = QByteArray::fromHex("ffd8ff00ffd9");
        QVERIFY(writeFile(dir.filePath(u"cover.jpg"_s), sidecar));
        const auto read = [&sidecar, &source](const QString &path, Container type) {
            auto result = fakeTags(path, type);
            if (path != source)
                result->cover = sidecar;
            return result;
        };
        const auto write = [&sidecar](const QString &path, const TrackTags &tags,
                                      const ArtworkIntent &artwork) {
            return tagsMatch(tags, songTags()) && artwork.mode == ArtworkIntent::Replace &&
                   artwork.bytes == sidecar && writeFile(path, "retagged");
        };
        const LibraryIndex index(dir.filePath(u"library.db"_s), {fakeProbe, read});
        QVERIFY(index.scanFolder(library, FolderKind::All));
        const StagingFolder stage(stageRoot, {{fakeProbe, read}, write});
        QVERIFY(stage.initialize(device));
        const auto item = songItem(source);
        StageOptions options;
        options.coverNormalizer = [](const QByteArray &bytes, int, const QString &) {
            return bytes;
        };
        QString error;
        const auto staged = stage.stageFromLibrary(item, options, &error);
        QVERIFY2(staged, qPrintable(error));
        QCOMPARE(*staged, u"Music/Album Artist/Album/03 Song.mp3"_s);
        QCOMPARE(sha256File(source), item.contentHash);
        QVERIFY(sha256File(QDir(stageRoot).filePath(*staged)) != item.contentHash);
        const auto second = stage.stageFromLibrary(item, options);
        QVERIFY(second && second->endsWith(u"03 Song (2).mp3"_s));
        const QDir libraryDir(library);
        QVERIFY(libraryDir.mkpath(u"Artist/Album"_s));
        const auto hidden = libraryDir.filePath(u"Artist/Album/.hidden.mp3"_s);
        QVERIFY(writeFile(hidden, "retagged"));
        const auto saved = stage.saveToLibrary(*staged, library, index, &error);
        QVERIFY2(saved && !saved->libraryItemId.isEmpty(), qPrintable(error));
        QCOMPARE(saved->absolutePath, QDir(library).filePath(u"Artist/Album/03 Song.mp3"_s));
        QCOMPARE(saved->libraryItemId, index.items()->first().id);
        const auto retry = stage.saveToLibrary(*staged, library, index, &error);
        QVERIFY2(retry, qPrintable(error));
        QCOMPARE(retry->absolutePath, saved->absolutePath);
        QCOMPARE(retry->libraryItemId, saved->libraryItemId);
        QVERIFY(QFileInfo::exists(hidden));
        QCOMPARE(index.items()->size(), 1);

        QVERIFY(writeFile(source, "replaced"));
        QVERIFY(!stage.stageFromLibrary(item, {}));
    }

    void cleansAndEditsStagingCopies() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.filePath(u"stage"_s));
        StagingFolder staging(root.path());
        QVERIFY(staging.initialize(device));
        const auto source = dir.filePath(u"07 - Old Artist - Filename title.mp3"_s);
        auto image = dir.filePath(u"wide.png"_s);
        QByteArray detail;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                                     u"sine=sample_rate=44100:duration=0.3"_s, source},
                                    detail),
                 detail.constData());
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=green:s=64x36"_s,
                                     u"-frames:v"_s, u"1"_s, u"-threads:v"_s, u"1"_s, u"-update"_s,
                                     u"1"_s, image},
                                    detail),
                 detail.constData());
        QFile file(image);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto png = file.readAll();
        file.close();
        TrackTags raw;
        raw.title = u"Old Artist - SHOUTING TITLE!!!"_s;
        raw.artists = {u"Old Artist"_s};
        raw.genre = u"People & Blogs"_s;
        raw.sortArtist = u"obsolete"_s;
        QVERIFY(writeTags(source, raw, png));
        auto item = songItem(source);
        item.tags = raw;
        StageOptions options;
        options.artistAliases.insert(u"old artist"_s, u"New Artist"_s);
        QString error;
        const auto staged = staging.stageFromLibrary(item, options, &error);
        QVERIFY2(staged, qPrintable(error));
        QCOMPARE(*staged, u"Music/New Artist/_/07 Shouting title.mp3"_s);
        QCOMPARE(sha256File(source), item.contentHash);
        const auto cleaned = readTags(root.filePath(*staged));
        QVERIFY(cleaned && cleaned->tags.genre.isEmpty() && cleaned->tags.sortArtist.isEmpty());
        QCOMPARE(coverFormat(cleaned->cover), CoverFormat::Jpeg);

        const auto old = u"Music/Loose.mp3"_s;
        QVERIFY(QFile::copy(source, root.filePath(old)));
        QVERIFY(staging.writeLastSync({{old, {17, "recorded-old-hash"}}}));
        QVERIFY(root.mkpath(u"Playlists/Nested"_s));
        const auto playlist = root.filePath(u"Playlists/Nested/Test.m3u8"_s);
        QVERIFY(writeFile(
            playlist,
            "\xef\xbb\xbf#EXTM3U\r\n#KEEP\r\n#EXTINF:12,Hint\r\n../../Music/Loose.mp3\r\n../../"
            "Music/./Loose.mp3\r\nhttps://example.test/unchanged\r\n"));
        const auto oldHash = sha256File(root.filePath(old));
        bool attemptedNormalization = false;
        const auto rejectCover = [&](const QByteArray &bytes, int, const QString &) {
            attemptedNormalization = bytes == png;
            return QByteArray();
        };
        QVERIFY(!staging.cleanUpStagedItem(old, options.artistAliases, rejectCover, &error));
        QCOMPARE(error, u"Cannot normalize cover art"_s);
        QVERIFY(attemptedNormalization);
        QCOMPARE(sha256File(root.filePath(old)), oldHash);
        QCOMPARE(staging.readLastSync()->value(old).dbid, 17);
        error.clear();
        const auto result =
            staging.cleanUpStagedItem(old, options.artistAliases, normalizeCoverArt, &error);
        QVERIFY2(result, qPrintable(error));
        QCOMPARE(result->relativePath, u"Music/New Artist/_/00 Shouting title.mp3"_s);
        QVERIFY(!staging.containsItem(old));
        auto lastSync = staging.readLastSync();
        QVERIFY(lastSync && !lastSync->contains(old));
        QCOMPARE(lastSync->value(result->relativePath).dbid, 17);
        QCOMPARE(lastSync->value(result->relativePath).fingerprint, "recorded-old-hash");
        QFile list(playlist);
        QVERIFY(list.open(QIODevice::ReadOnly));
        QCOMPARE(list.readAll(),
                 QByteArray("\xef\xbb\xbf#EXTM3U\r\n#KEEP\r\n#EXTINF:12,Hint\r\n../../Music/New "
                            "Artist/_/00 Shouting title.mp3\r\n../../Music/New Artist/_/00 "
                            "Shouting title.mp3\r\nhttps://example.test/unchanged\r\n"));
        list.close();

        StagedItemEdits edits;
        edits.title = u"User Title"_s;
        edits.artist = u"User Artist"_s;
        edits.album = u"User Album"_s;
        edits.trackNumber = 3;
        edits.discNumber = 2;
        edits.coverPath = image;
        const auto edited =
            staging.editStagedItem(result->relativePath, edits, normalizeCoverArt, &error);
        QVERIFY2(edited, qPrintable(error));
        QCOMPARE(edited->relativePath, u"Music/User Artist/User Album/03 User Title.mp3"_s);
        QCOMPARE(edited->oldArtist, u"New Artist"_s);
        QCOMPARE(edited->artist, u"User Artist"_s);
        QVERIFY(!staging.containsItem(result->relativePath));
        const auto saved = readTags(root.filePath(edited->relativePath));
        QVERIFY(saved);
        QCOMPARE(saved->tags.title, *edits.title);
        QCOMPARE(saved->tags.discNumber, 2);
        QCOMPARE(saved->cover, cleaned->cover);
        lastSync = staging.readLastSync();
        QVERIFY(lastSync && lastSync->size() == 1);
        QCOMPARE(lastSync->value(edited->relativePath).dbid, 17);
        QCOMPARE(lastSync->value(edited->relativePath).fingerprint, "recorded-old-hash");
        const auto contents = staging.scanPlaylists();
        QVERIFY(contents && contents->size() == 1);
        QCOMPARE(contents->first().content.entries.first().spelling,
                 u"../../Music/User Artist/User Album/03 User Title.mp3"_s);

        StagedItemEdits samePath;
        samePath.discNumber = 6;
        const auto inPlace =
            staging.editStagedItem(edited->relativePath, samePath, normalizeCoverArt, &error);
        QVERIFY2(inPlace, qPrintable(error));
        QCOMPARE(inPlace->relativePath, edited->relativePath);
        QCOMPARE(readTags(root.filePath(inPlace->relativePath))->tags.discNumber, 6);
        samePath.coverPath = dir.filePath(u"missing.jpg"_s);
        const auto hash = sha256File(root.filePath(inPlace->relativePath));
        QVERIFY(!staging.editStagedItem(inPlace->relativePath, samePath));
        QCOMPARE(sha256File(root.filePath(inPlace->relativePath)), hash);
    }

    void importAndRefuseTraversal() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"F01.mp3"_s);
        const auto root = dir.filePath(u"staging"_s);
        QVERIFY(writeFile(source, "device backup media"));
        StagingFolder stage(root, {{fakeProbe, fakeTags}, {}});
        QVERIFY(stage.initialize(device));
        const auto imported = stage.importDeviceTrack(source, songTags(), true);
        QVERIFY(imported);
        const auto backupCopy = sha256File(QDir(root).filePath(*imported));
        QCOMPARE(backupCopy, sha256File(source));
        const auto direct = stage.importDeviceTrack(source, songTags(), false);
        QVERIFY(direct && direct != imported);
        QCOMPARE(sha256File(QDir(root).filePath(*direct)), backupCopy);
        QVERIFY(!stage.unstage(u"Music/../../F01.mp3"_s));
        QVERIFY(!stage.undoUnstage(QUuid::createUuid()));
        QVERIFY(QFileInfo::exists(source));
    }

    void importReadsTheTrackOnceAndProbesTheCopy() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"iPod/F01.mp3"_s);
        const auto root = dir.filePath(u"staging"_s);
        QVERIFY(QDir(dir.path()).mkdir(u"iPod"_s));
        const QByteArray bytes(3 * 1024 * 1024 + 5, 'm');
        QVERIFY(writeFile(source, bytes));
        QStringList probed;
        int copies = 0;
        StagingMedia media{.readers = {[&](const QString &path) {
                                           probed.append(path);
                                           return fakeProbe(path);
                                       },
                                       fakeTags}};
        media.copy = [&](const OpenMediaGeneration &from, const QString &target,
                         const ConsumeChunk &consumed) {
            ++copies;
            return copyAndHash(from, target, consumed);
        };
        const StagingFolder stage(root, media);
        QVERIFY(stage.initialize(device));
        quint64 reported = 0;
        DeviceTrackCheck expected{.read = [&](quint64 chunk) { reported += chunk; }};
        expected.generation =
            MountedFileGeneration::of(dir.path(), source, *FileGeneration::read(source));
        ImportedCopy imported;
        const auto path = stage.importDeviceTrack(source, songTags(), false, nullptr, nullptr, {},
                                                  nullptr, expected, &imported);
        QCOMPARE(path, std::optional{stagingPathFor(songTags(), MediaKind::Music)});
        QCOMPARE(copies, 1);
        QCOMPARE(reported, quint64(bytes.size()));
        QCOMPARE(imported.bytesRead, quint64(bytes.size()));
        QCOMPARE(imported.fingerprint, sha256File(source));
        QCOMPARE(sha256File(QDir(root).filePath(*path)), imported.fingerprint);
        QCOMPARE(probed.size(), 1);
        QVERIFY2(probed.first().startsWith(root + u'/'), qPrintable(probed.first()));
        QVERIFY(probed.first().endsWith(u".mp3"_s));
        QCOMPARE(leftovers(root), QStringList{});
    }

    void importRejectsATrackThatIsNotTheOnePlanned_data() {
        QTest::addColumn<QString>("fault");
        QTest::addColumn<QString>("kind");
        const auto unreadable = u"fingerprint-unreadable"_s, changed = u"fingerprint-changed"_s;
        QTest::newRow("gone before") << u"gone"_s << unreadable;
        QTest::newRow("read error") << u"read"_s << unreadable;
        QTest::newRow("other size") << u"size"_s << changed;
        QTest::newRow("other time") << u"time"_s << changed;
        QTest::newRow("other bytes") << u"hash"_s << changed;
        QTest::newRow("grows while read") << u"grows"_s << changed;
        QTest::newRow("removed while read") << u"removed"_s << unreadable;
        QTest::newRow("local disk") << u"write"_s << mediaFailureKey(MediaFailure::Io);
        QTest::newRow("local disk is full") << u"space"_s << stagingFullKey();
        QTest::newRow("cancelled while read")
            << u"cancel"_s << mediaFailureKey(MediaFailure::Cancelled);
        QTest::newRow("not playable") << u"probe"_s << mediaFailureKey(MediaFailure::Unreadable);
    }

    void importRejectsATrackThatIsNotTheOnePlanned() {
        QFETCH(QString, fault);
        QFETCH(QString, kind);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"F01.mp3"_s);
        const auto root = dir.filePath(u"staging"_s);
        QVERIFY(writeFile(source, QByteArray(3 * 1024 * 1024, 'm')));
        std::atomic_bool cancel{false};
        StagingMedia media{.readers = {[&](const QString &path) {
                                           auto probe = fakeProbe(path);
                                           if (fault == u"probe")
                                               probe.durationMs = 0;
                                           return probe;
                                       },
                                       fakeTags}};
        media.copy = [&](const OpenMediaGeneration &from, const QString &target,
                         const ConsumeChunk &consumed) {
            if (fault == u"read")
                return HashedCopy{CopyFailure::Read, {}};
            if (fault == u"write" || fault == u"space")
                return HashedCopy{fault == u"write" ? CopyFailure::Write : CopyFailure::NoSpace,
                                  {}};
            return copyAndHash(from, target, [&](QByteArrayView chunk) {
                if (fault == u"grows") {
                    QFile file(source);
                    if (!file.open(QIODevice::Append) || file.write("x") != 1)
                        return false;
                } else if (fault == u"removed") {
                    QFile::remove(source);
                } else if (fault == u"cancel") {
                    cancel = true;
                }
                return consumed(chunk);
            });
        };
        const StagingFolder stage(root, media);
        QVERIFY(stage.initialize(device));
        DeviceTrackCheck expected{
            MountedFileGeneration::of(dir.path(), source, *FileGeneration::read(source)),
            sha256File(source),
            {}};
        if (fault == u"gone")
            QVERIFY(QFile::remove(source));
        else if (fault == u"size")
            ++expected.generation->size;
        else if (fault == u"time")
            expected.generation->mtimeSeconds -= 2;
        else if (fault == u"hash")
            expected.fingerprint = QByteArray(32, 'h');
        QString error, actual;
        ImportedCopy imported;
        QVERIFY(!stage.importDeviceTrack(source, songTags(), false, &error, nullptr, {&cancel},
                                         &actual, expected, &imported));
        QCOMPARE(actual, kind);
        QCOMPARE(error, importFailureReason(kind));
        QVERIFY(imported.fingerprint.isEmpty());
        // Only an error that every other track would meet too.
        QCOMPARE(imported.stagingFailed, fault == u"write");
        QCOMPARE(leftovers(root), QStringList{});
    }

    void importedFilesNeedNoFurtherReading_data() {
        QTest::addColumn<bool>("edited");
        QTest::newRow("untouched") << false;
        QTest::newRow("edited after the import") << true;
    }

    void importedFilesNeedNoFurtherReading() {
        QFETCH(bool, edited);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(u"iPod"_s));
        const auto mount = dir.filePath(u"iPod"_s), source = mount + u"/F01.mp3"_s;
        const auto root = dir.filePath(u"staging"_s);
        QVERIFY(writeFile(source, "from the iPod"));
        int probes = 0, tagReads = 0, hashes = 0;
        const StagingMedia media{
            .readers = {[&](const QString &path) {
                            ++probes;
                            return fakeProbe(path);
                        },
                        [&](const QString &path, Container container) {
                            ++tagReads;
                            return fakeTags(path, container);
                        }},
            .fingerprint = [&](int fd, qint64 size, const FingerprintProgress &report) {
                ++hashes;
                return scanFingerprint(fd, size, report);
            }};
        const StagingFolder stage(root, media);
        QVERIFY(stage.initialize(device));
        const auto planned = MountedFileGeneration::find(mount, source);
        QVERIFY(planned);
        ImportedCopy copy;
        const auto path = stage.importDeviceTrack(source, songTags(), false, nullptr, nullptr, {},
                                                  nullptr, {planned, {}, {}}, &copy);
        QVERIFY(path);
        QVERIFY(!copy.generation.isEmpty() && !copy.inspection.isEmpty());
        stage.rememberImports({{*path, copy, *planned}});
        QCOMPARE(probes, 1);
        QCOMPARE(tagReads, 1);
        if (edited)
            QVERIFY(writeFile(QDir(root).filePath(*path), "edited, by the user"));

        const StagingFolder later(root, media);
        const auto scan = later.scan();
        QVERIFY(scan && scan->contains(*path));
        const auto &item = scan->value(*path);
        QCOMPARE(item.fingerprint, sha256File(QDir(root).filePath(*path)));
        QCOMPARE(probes, edited ? 2 : 1);
        QCOMPARE(tagReads, edited ? 2 : 1);
        QCOMPARE(hashes, edited ? 1 : 0);
        // The remembered inspection is what a scan finds out by itself.
        const QTemporaryDir other;
        QVERIFY(QDir(other.path()).mkpath(QFileInfo(*path).path()));
        const StagingFolder fresh(other.path(), media);
        QVERIFY(fresh.initialize(device));
        QVERIFY(QFile::copy(QDir(root).filePath(*path), other.filePath(*path)));
        auto expected = fresh.scan()->value(*path);
        expected.generation = item.generation;
        expected.probe.inputPath = item.probe.inputPath;
        QCOMPARE(item, expected);

        // The iPod track's hash is known too.
        const auto before = hashes;
        const auto onDevice = later.scanDeviceFingerprints(mount, {source}, {}, {});
        QVERIFY(onDevice);
        QCOMPARE(onDevice->value(source), copy.fingerprint);
        QCOMPARE(hashes, before);
    }

    void flushesEachFilesystemOnce() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(u"Music/A"_s) && root.mkpath(u"Music/B"_s));
        QStringList flushed;
        bool works = true;
        const StagingFolder stage(root.path(), {.flush = [&](const QString &directory) {
                                      flushed.append(root.relativeFilePath(directory));
                                      return works;
                                  }});
        QVERIFY(stage.flushFiles({}));
        QVERIFY(flushed.isEmpty());
        QVERIFY(stage.flushFiles({u"Music/A/1.mp3"_s, u"Music/A/2.mp3"_s, u"Music/B/3.mp3"_s}));
        QCOMPARE(flushed, QStringList{u"Music/A"_s});
        works = false;
        QVERIFY(!stage.flushFiles({u"Music/A/1.mp3"_s}));
        QVERIFY(!stage.flushFiles({u"Music/Gone/1.mp3"_s}));
        QVERIFY(flushFilesystem(root.path()));
        QVERIFY(!flushFilesystem(root.filePath(u"missing"_s)));
        QVERIFY(stage.initialize(device));
        QVERIFY(stage.availableBytes(MediaKind::Music) > 0);
        QVERIFY(stage.availableBytes(MediaKind::MusicVideo) > 0); // No such folder yet.
        QCOMPARE(StagingFolder(root.filePath(u"missing"_s)).availableBytes(MediaKind::Music), -1);
    }

    void remembersRefusals() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StagingMedia media{{fakeProbe, fakeTags}, {}};
        const StagingFolder stage(dir.path(), media);
        QVERIFY(stage.initialize(device));
        const MountedFileGeneration source{u"ipod_control/music/f00/a.m4a"_s, 5000, 1000};
        DatabaseTrack track;
        track.dbid = 7;
        track.tags.kind = MediaKind::Music;
        const auto reason = [&](const StagingFolder &folder, const DatabaseTrack &row,
                                const MountedFileGeneration &file) {
            return folder.knownRefusals({row}, {{row.dbid, file}}).value(row.dbid).reason;
        };
        QCOMPARE(reason(stage, track, source), QString{});
        const QByteArray hash(32, 'h');
        stage.rememberRefusals(
            {{source, MediaKind::Music, hash, u"unsupported-codec"_s, u"injected reader"_s}});
        QCOMPARE(reason(stage, track, source), u"unsupported-codec"_s);
        QCOMPARE(stage.knownRefusals({track}, {{7, source}}).value(7).fingerprint, hash);
        QVERIFY(stage.knownRefusals({track}, {}).isEmpty());
        // Another file, or the same one as another kind of media.
        for (const auto &other :
             {MountedFileGeneration{source.path, 5001, 1000},
              MountedFileGeneration{source.path, 5000, 1002},
              MountedFileGeneration{u"ipod_control/music/f00/b.m4a"_s, 5000, 1000}})
            QCOMPARE(reason(stage, track, other), QString{});
        auto video = track;
        video.tags.kind = MediaKind::MusicVideo;
        QCOMPARE(reason(stage, video, source), QString{});
        // Other rules, and another tool.
        ++media.importRules;
        QCOMPARE(reason(StagingFolder(dir.path(), media), track, source), QString{});
        QCOMPARE(reason(StagingFolder(dir.path()), track, source), QString{});
        QCOMPARE(reason(stage, track, source), u"unsupported-codec"_s);
        // Once it is imported, nothing speaks of a refusal any more.
        stage.rememberImports({{u"Music/a.m4a"_s, {.fingerprint = hash}, source}});
        QCOMPARE(reason(stage, track, source), QString{});
    }

    void recognizesTheFileItScanned() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = u"Music/a.mp3"_s;
        const auto file = dir.filePath(path);
        QVERIFY(QDir(dir.path()).mkdir(u"Music"_s) && writeFile(file, "music"));
        const StagingFolder stage(dir.path(), {{fakeProbe, fakeTags}, {}});
        QVERIFY(stage.initialize(device));
        const auto item = stage.scan()->value(path);
        QVERIFY(stage.isScannedFile(path, item));
        QVERIFY(!stage.isScannedFile(u"Music/b.mp3"_s, item));
        QVERIFY(!stage.isScannedFile(path, {}));
        // Another file with the same bytes is not the one that was scanned.
        QVERIFY(QFile::rename(file, dir.filePath(u"old"_s)) && writeFile(file, "music"));
        QVERIFY(!stage.isScannedFile(path, item));
        QVERIFY(QFile::remove(file) && QFile::link(dir.filePath(u"old"_s), file));
        QVERIFY(!stage.isScannedFile(path, item));
    }

    void removesOnlyUnfinishedImports() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.filePath(u"staging"_s)), work(root.filePath(u".iput"_s));
        const StagingFolder stage(root.path());
        QVERIFY(stage.initialize(device));
        const auto outside = dir.filePath(u"outside"_s);
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(writeFile(outside + u"/keep.mp3"_s, "keep"));
        const auto put = [&](const QString &relative) {
            return QDir().mkpath(QFileInfo(root.filePath(relative)).path()) &&
                   writeFile(root.filePath(relative), "x");
        };
        QVERIFY(put(u".iput/import-AbCdEf/media.mp3"_s));
        QVERIFY(QFile::link(outside, work.filePath(u"import-AbCdEf/link"_s)));
        QVERIFY(QDir().mkpath(work.filePath(u"import-emptyX"_s)));
        const QStringList kept{
            u".iput/import-AbCdE/media.mp3"_s,  u".iput/import-AbCdEfG/media.mp3"_s,
            u".iput/import-AbCd1f/media.mp3"_s, u".iput/import/media.mp3"_s,
            u".iput/art-AbCdEf/cover.jpg"_s,    u".iput/import-FileAB"_s,
            u"import-AbCdEf/media.mp3"_s,       u"Music/import-AbCdEf/a.mp3"_s};
        for (const auto &path : kept)
            QVERIFY2(put(path), qPrintable(path));
        QVERIFY(QFile::link(outside, work.filePath(u"import-LinkAB"_s)));
        stage.removeUnfinishedImports();
        QVERIFY(!work.exists(u"import-AbCdEf"_s));
        QVERIFY(!work.exists(u"import-emptyX"_s));
        for (const auto &path : kept)
            QVERIFY2(QFileInfo(root.filePath(path)).isFile(), qPrintable(path));
        QVERIFY(QFileInfo(work.filePath(u"import-LinkAB"_s)).isSymLink());
        QVERIFY(QFile::exists(outside + u"/keep.mp3"_s));
        QVERIFY(stage.readDevice() && stage.readLastSync());

        // Never through a link in place of .iput itself.
        const QDir linked(dir.filePath(u"linked"_s));
        QVERIFY(QDir().mkpath(linked.path()));
        QVERIFY(QDir().mkpath(outside + u"/import-AbCdEf"_s));
        QVERIFY(QFile::link(outside, linked.filePath(u".iput"_s)));
        StagingFolder(linked.path()).removeUnfinishedImports();
        QVERIFY(QFileInfo(outside + u"/import-AbCdEf"_s).isDir());
    }

    void importNeverReplacesAFileThatAppears() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"F01.mp3"_s);
        const QDir root(dir.filePath(u"staging"_s));
        QVERIFY(writeFile(source, "from the iPod"));
        const auto intended = stagingPathFor(songTags(), MediaKind::Music);
        const StagingFolder stage(root.path(), {{fakeProbe, fakeTags}, {}});
        QVERIFY(stage.initialize(device));
        QVERIFY(root.mkpath(QFileInfo(intended).path()));
        bool appeared = false;
        StagingNameAllocator names(
            root.path(), [&](const QString &path, bool recursive) -> std::optional<QStringList> {
                const auto listed =
                    recursive ? QStringList{} : QDir(path).entryList(QDir::Files | QDir::Hidden);
                // Another program saves its file right after the folder was listed.
                if (!recursive && !std::exchange(appeared, true) &&
                    !writeFile(root.filePath(intended), "someone else's"))
                    return std::nullopt;
                return listed;
            });
        const auto path = stage.importDeviceTrack(source, songTags(), false, nullptr, &names);
        QVERIFY(path && *path != intended);
        QCOMPARE(sha256File(root.filePath(*path)), sha256File(source));
        QFile other(root.filePath(intended));
        QVERIFY(other.open(QIODevice::ReadOnly));
        QCOMPARE(other.readAll(), QByteArray("someone else's"));
    }

    void stagesTaggedVideoFromReusableCache() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty() ||
            QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty())
            QSKIP("ffmpeg and ffprobe are required for the staging conversion fixture");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"source.mp4"_s);
        QByteArray detail;
        QVERIFY2(iput::test::videoFixture(source, detail, u"high"_s), detail.constData());
        const auto root = dir.filePath(u"device"_s);
        StagingFolder stage(root);
        QVERIFY(stage.initialize(device));
        LibraryItem item;
        item.available = true;
        item.path = source;
        item.contentHash = sha256File(source);
        item.kind = LibraryKind::MusicVideo;
        item.tags.title = u"First title"_s;
        item.tags.artists = {u"Performer"_s};
        item.tags.album = u"Source album"_s;
        StageOptions options;
        options.cacheDirectory = dir.filePath(u"cache"_s);
        options.framing = FramingPreference::ShowWholePicture;
        options.conversion.renderNode.clear();
        int updates = 0;
        QString converting;
        options.converting = [&](const QString &relative) { converting = relative; };
        options.conversion.progress = [&](const EncodeProgress &) {
            QVERIFY(!converting.isEmpty());
            ++updates;
        };
        QString error;
        const auto first = stage.stageFromLibrary(item, options, &error);
        QVERIFY2(first, qPrintable(error));
        QCOMPARE(converting, *first);
        QVERIFY(updates > 0);
        const auto recipe =
            conversionRecipeId(Framing::Pad, VideoEncoder::Libx264) + u'\n' +
            effectiveEncodeRecipe(runProbe(source), Framing::Pad, VideoEncoder::Libx264, {},
                                  mediaToolVersion(u"ffmpeg"_s));
        const auto cached =
            QDir(options.cacheDirectory).filePath(cacheKey(item.contentHash, recipe) + u".m4v"_s);
        QVERIFY(QFileInfo::exists(cached));
        const auto cacheHash = sha256File(cached);
        item.tags.title = u"Different title"_s;
        updates = 0;
        converting.clear();
        const auto second = stage.stageFromLibrary(item, options, &error);
        QVERIFY2(second, qPrintable(error));
        QCOMPARE(converting, *second);
        QCOMPARE(updates, 0);
        QCOMPARE(sha256File(cached), cacheHash);
        QCOMPARE(sha256File(source), item.contentHash);
        const auto path = QDir(root).filePath(*second);
        const auto read = readTags(path);
        QVERIFY(read && !read->cover.isEmpty());
        QCOMPARE(read->tags.title, item.tags.title);
        QCOMPARE(read->tags.albumArtists, item.tags.artists);
        QVERIFY(read->tags.album.isEmpty());
        QCOMPARE(read->mp4MediaType, 6);
        const auto files = stage.scan(&error);
        QVERIFY2(files && files->size() == 2, qPrintable(error));
        QVERIFY(files->value(*second).conversionReason.isEmpty());

        const auto other = dir.filePath(u"compatible.mp4"_s);
        QVERIFY2(iput::test::videoFixture(other, detail), detail.constData());
        QVERIFY(isClassicVideoDerivative(runProbe(other)));
        const auto unrelatedHash = sha256File(other);
        QVERIFY(!unrelatedHash.isEmpty() && unrelatedHash != cacheHash);
        for (const bool unrelated : {false, true}) {
            QVERIFY(QFile::remove(cached));
            if (unrelated) {
                QVERIFY(QFile::copy(other, cached));
            } else {
                QFile truncated(cached);
                QVERIFY(truncated.open(QIODevice::WriteOnly));
                QCOMPARE(truncated.write("truncated"), 9);
            }
            const auto rejectedHash = sha256File(cached);
            updates = 0;
            item.tags.title += u" repair"_s;
            const auto rebuilt = stage.stageFromLibrary(item, options, &error);
            QVERIFY2(rebuilt, qPrintable(error));
            QVERIFY(updates > 0);
            QVERIFY(sha256File(cached) != rejectedHash);
            QDirIterator rejected(options.cacheDirectory + u"/quarantine"_s, {u"*.m4v"_s},
                                  QDir::Files, QDirIterator::Subdirectories);
            bool kept = false;
            while (rejected.hasNext())
                kept |= sha256File(rejected.next()) == rejectedHash;
            QVERIFY(kept);
            updates = 0;
            item.tags.title += u" hit"_s;
            QVERIFY2(stage.stageFromLibrary(item, options, &error), qPrintable(error));
            QCOMPARE(updates, 0);
        }
    }

    void trashUndo() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto restoreEnv = qScopeGuard([original = qgetenv("XDG_DATA_HOME")] {
            if (original.isNull())
                qunsetenv("XDG_DATA_HOME");
            else
                qputenv("XDG_DATA_HOME", original);
        });
        const auto data = dir.filePath(u"data"_s);
        QVERIFY(QDir().mkpath(data));
        QVERIFY(qputenv("XDG_DATA_HOME", QFile::encodeName(data)));
        const auto root = dir.filePath(u"staging"_s);
        StagingFolder stage(root);
        QVERIFY(stage.initialize(device));
        QVERIFY(QDir(root).mkdir(u"Music"_s));
        const auto relative = u"Music/Song.mp3"_s;
        const auto song = QDir(root).filePath(relative);
        QVERIFY(writeFile(song, "original"));
        QString error;
        const auto token = stage.unstage(relative, &error);
        QVERIFY2(token, qPrintable(error));
        QVERIFY(!QFileInfo::exists(song));
        QVERIFY(writeFile(song, "new"));
        QVERIFY(!stage.undoUnstage(*token));
        QVERIFY(QFile::remove(song));
        QVERIFY2(stage.undoUnstage(*token, &error), qPrintable(error));
        QVERIFY(error.isEmpty());
        QVERIFY(QDir(QDir(data).filePath(u"Trash/info"_s)).entryList(QDir::Files).isEmpty());
        QVERIFY(!stage.undoUnstage(*token));

        const auto expires = stage.unstage(relative, &error);
        QVERIFY2(expires, qPrintable(error));
        QVERIFY(stage.writeLastSync({}));
        QVERIFY(!stage.undoUnstage(*expires));

        // Another file under the name of one of two songs: only the other song is back.
        const auto second = u"Music/Second.mp3"_s;
        QVERIFY(writeFile(song, "original"));
        QVERIFY(writeFile(QDir(root).filePath(second), "second"));
        const auto batch = QUuid::createUuid();
        QVERIFY(stage.unstage(relative, &error, batch) && stage.unstage(second, &error, batch));
        QVERIFY(writeFile(song, "new"));
        QStringList restored;
        QVERIFY(!stage.undoUnstage(batch, nullptr, &restored));
        QCOMPARE(restored, QStringList{second});
        QVERIFY(QFileInfo::exists(QDir(root).filePath(second)));
        QVERIFY(QFile::remove(song));
        restored.clear();
        QVERIFY2(stage.undoUnstage(batch, &error, &restored), qPrintable(error));
        QCOMPARE(restored, QStringList{relative});
    }

    void orderedPlaylistAndTrash() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto restoreEnv = qScopeGuard([original = qgetenv("XDG_DATA_HOME")] {
            if (original.isNull())
                qunsetenv("XDG_DATA_HOME");
            else
                qputenv("XDG_DATA_HOME", original);
        });
        QVERIFY(QDir().mkpath(dir.filePath(u"data"_s)));
        QVERIFY(qputenv("XDG_DATA_HOME", QFile::encodeName(dir.filePath(u"data"_s))));
        const QDir root(dir.filePath(u"staging"_s));
        StagingFolder stage(root.path());
        QVERIFY(stage.initialize(device));
        QVERIFY(root.mkdir(u"Music"_s));
        const auto a = u"Music/A.mp3"_s, b = u"Music/B.mp3"_s;
        QVERIFY(writeFile(root.filePath(a), "one"));
        QVERIFY(writeFile(root.filePath(b), "two"));
        QString error;
        const auto first = stage.stagePlaylist(u"Favorites"_s, {b, a, b}, {}, &error);
        QVERIFY2(first, qPrintable(error));
        QCOMPARE(*first, u"Playlists/Favorites.m3u8"_s);
        const auto lists = stage.scanPlaylists(&error);
        QVERIFY2(lists && lists->size() == 1, qPrintable(error));
        QStringList spelling;
        for (const auto &entry : lists->first().content.entries)
            spelling.append(entry.spelling);
        QCOMPARE(spelling,
                 (QStringList{u"../Music/B.mp3"_s, u"../Music/A.mp3"_s, u"../Music/B.mp3"_s}));
        const auto second = stage.stagePlaylist(u"favorites"_s, {a});
        QVERIFY(second);
        QCOMPARE(*second, u"Playlists/favorites (2).m3u8"_s);
        QVERIFY(!stage.stagePlaylist(u"Invalid"_s, {u"Music/../outside.mp3"_s}));
        QCOMPARE(stage.stagePlaylist(u"Favorites"_s, {b}, *first).value_or(QString()), *first);
        const auto token = stage.unstage(*first, &error);
        QVERIFY2(token, qPrintable(error));
        QVERIFY(!stage.containsItem(*first));
        QVERIFY(stage.containsItem(a) && stage.containsItem(b) && stage.containsItem(*second));
        QVERIFY2(stage.undoUnstage(*token, &error), qPrintable(error));
        QVERIFY(stage.containsItem(*first));
    }
};

QTEST_GUILESS_MAIN(StagingFolderTest)
#include "tst_staging_folder.moc"
