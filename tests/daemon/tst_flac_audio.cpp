// SPDX-License-Identifier: GPL-3.0-or-later
#include "work.h"
#include "service.h"
#include "daemon-launch.h"
#include "iput-dbus-contract.h"
#include "../media/ffmpeg_fixture.h"
#include "library/sqlite_store.h"
#include "media/conversion_cache.h"
#include "media/probe.h"
#include "media/primary_stream.h"
#include "media/tag_writer.h"
#include "device/gpod_database.h"

#include <QDirIterator>
#include <QJsonArray>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace iput::daemon;
using namespace Qt::StringLiterals;
using iput::core::detail::SqliteStore;

namespace {
const auto guid = u"000A27000000F00D"_s;

bool writeFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

constexpr qint64 fixtureMs = 2000;

bool flacFixture(const QString &path, int rate = 44100, const QString &layout = u"stereo"_s,
                 bool highDepth = false, bool cover = false) {
    QByteArray error;
    // A non-silent test signal keeps AAC's average bitrate measurable.
    QStringList args{u"-f"_s, u"lavfi"_s, u"-i"_s,
                     u"anoisesrc=r=%1:d=%2:a=0.1, aformat=channel_layouts=%3"_s.arg(rate)
                         .arg(fixtureMs / 1000)
                         .arg(layout)};
    if (cover)
        args += {u"-f"_s,
                 u"lavfi"_s,
                 u"-i"_s,
                 u"color=red:s=32x32:r=1:d=1"_s,
                 u"-map"_s,
                 u"0:a"_s,
                 u"-map"_s,
                 u"1:v"_s,
                 u"-c:v"_s,
                 u"png"_s,
                 u"-threads:v"_s,
                 u"1"_s,
                 u"-disposition:v"_s,
                 u"attached_pic"_s};
    args += {u"-c:a"_s,
             u"flac"_s,
             u"-sample_fmt"_s,
             highDepth ? u"s32"_s : u"s16"_s,
             u"-metadata"_s,
             u"title=Song"_s,
             u"-metadata"_s,
             u"artist=Исполнитель"_s,
             u"-metadata"_s,
             u"album_artist=演奏者"_s,
             u"-metadata"_s,
             u"album=Album"_s,
             u"-metadata"_s,
             u"track=3"_s,
             u"-metadata"_s,
             u"disc=2"_s,
             u"-metadata"_s,
             u"genre=Jazz"_s,
             path};
    if (!iput::test::ffmpeg(args, error)) {
        qWarning() << error;
        return false;
    }
    // A cover stream must not cut the audio short.
    const auto duration = runProbe(path).durationMs;
    if (duration != fixtureMs)
        qWarning() << "FLAC fixture lasts" << duration << "ms, expected" << fixtureMs;
    return duration == fixtureMs;
}

Paths pathsFor(const QTemporaryDir &dir) {
    return {dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
            dir.filePath(u"stage"_s)};
}

QJsonObject linksFor(const Paths &paths) {
    Settings state(paths.deviceState(guid));
    return state.load().ok() ? state.value.value(u"LibraryLinks"_s).toObject() : QJsonObject{};
}

QString commandText(const QString &program, const QStringList &args) {
    QProcess child;
    child.start(program, args);
    if (!child.waitForFinished(30000) || child.exitStatus() != QProcess::NormalExit ||
        child.exitCode() != 0)
        return {};
    return QString::fromUtf8(child.readAllStandardOutput()).trimmed();
}

bool mirrorTree(const QString &source, const QString &destination) {
    QProcess child;
    child.start(u"rsync"_s, {u"-a"_s, u"--delete"_s, source + u'/', destination + u'/'});
    return child.waitForFinished(60000) && child.exitStatus() == QProcess::NormalExit &&
           child.exitCode() == 0;
}

QMap<QString, QByteArray> treeInventory(const QString &root) {
    QMap<QString, QByteArray> result;
    QDirIterator it(root, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto path = it.next();
        const auto relative = QDir(root).relativeFilePath(path);
        result.insert(relative, it.fileInfo().isDir() ? QByteArray("directory") : sha256File(path));
    }
    return result;
}

// What a version without FLAC support left behind for one file.
bool recordAsUnsupported(const Paths &paths, const QString &folder, const QString &source) {
    const SqliteStore db(paths.library());
    if (!db.exec("DELETE FROM items"))
        return false;
    auto issue = db.prepare("INSERT INTO scan_issues(folder,path,reason,uncertain,walk,unsupported,"
                            "generation) VALUES(?,?,'Unsupported audio format',0,0,1,0)");
    return issue && SqliteStore::bind(issue.get(), 1, folder) &&
           SqliteStore::bind(issue.get(), 2, source) && sqlite3_step(issue.get()) == SQLITE_DONE;
}

bool saveMusicFolders(const Paths &paths, const QStringList &folders) {
    QJsonArray rows;
    for (const auto &folder : folders)
        rows.append(QJsonObject{{u"path"_s, folder}, {u"kind"_s, u"music"_s}});
    return Settings(paths.config + u"/settings.json"_s).save({{u"libraryFolders"_s, rows}}).ok();
}

} // namespace

class FlacAudioTest : public QObject {
    Q_OBJECT
private slots:
    void convertibleFoldersOwnTheirRecords() {
        const QTemporaryDir dir;
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        const auto nested = music + u"/Nested"_s;
        const auto sibling = dir.filePath(u"Music 2"_s);
        const LibraryIndex index(paths.library());
        for (const auto &folder : {music, nested, sibling}) {
            QVERIFY(QDir().mkpath(folder));
            QVERIFY(index.scanFolder(folder, FolderKind::Music));
        }
        QVERIFY(index.snapshot()->convertibleFolders.isEmpty());
        QVERIFY(recordAsUnsupported(paths, music, music + u"/Old.ogg"_s));
        QVERIFY(recordAsUnsupported(paths, sibling, sibling + u"/Old.mp3"_s));
        QVERIFY(index.snapshot()->convertibleFolders.isEmpty());
        QVERIFY(recordAsUnsupported(paths, nested, nested + u"/One.FLAC"_s));
        QVERIFY(recordAsUnsupported(paths, nested, nested + u"/Two.flac"_s));
        QCOMPARE(index.snapshot()->convertibleFolders, QStringList{nested});
        QVERIFY(recordAsUnsupported(paths, music, music + u"/Three.flac"_s));
        QCOMPARE(index.snapshot()->convertibleFolders, QStringList({music, nested}));
        QVERIFY(index.scanFolder(nested, FolderKind::Music));
        QCOMPARE(index.snapshot()->convertibleFolders, QStringList{music});
    }

    void returnedFoldersBecameAvailable() {
        const auto row = [](const QString &path, bool available) {
            return QVariantMap{{u"id"_s, path}, {u"available"_s, available}};
        };
        const Rows before{row(u"/stays"_s, true), row(u"/returns"_s, false),
                          row(u"/offline"_s, false), row(u"/leaves"_s, true)};
        const Rows now{row(u"/stays"_s, true), row(u"/returns"_s, true), row(u"/offline"_s, false),
                       row(u"/leaves"_s, false), row(u"/new"_s, true)};
        const QStringList all{u"/stays"_s, u"/returns"_s, u"/offline"_s, u"/leaves"_s, u"/new"_s};
        QCOMPARE(returnedFolders(all, before, now), QStringList({u"/returns"_s, u"/new"_s}));
        QCOMPARE(returnedFolders({u"/stays"_s, u"/unknown"_s}, before, now), QStringList{});
        QCOMPARE(returnedFolders({}, before, now), QStringList{});
    }

    void settingsValidation() {
        QVERIFY(validDeviceSettings({}));
        for (const auto &value : {u"aac"_s, u"mp3"_s})
            QVERIFY(validDeviceSettings({{u"audioFormat"_s, value}}));
        for (const auto &value : {QJsonValue(u"flac"_s), QJsonValue(u"AAC"_s), QJsonValue(1),
                                  QJsonValue(true), QJsonValue(QJsonValue::Null)})
            QVERIFY(!validDeviceSettings({{u"audioFormat"_s, value}}));
    }

    void indexesFlacAndReportsDamagedAsUnreadable() {
        const QTemporaryDir dir;
        const auto folder = dir.filePath(u"music"_s);
        QVERIFY(QDir().mkpath(folder));
        const auto source = folder + u"/Good.FLAC"_s;
        QVERIFY(flacFixture(source, 44100, u"stereo"_s, false, true));
        QVERIFY(writeFile(folder + u"/Bad.flac"_s, "not FLAC"));
        QVERIFY(writeFile(folder + u"/Still.ogg"_s, "not supported"));
        const LibraryIndex index(dir.filePath(u"library.db"_s));
        ItemOutcomes issues;
        QVERIFY(index.scanFolder(folder, FolderKind::Music, nullptr, {}, &issues));
        const auto items = index.items();
        QVERIFY(items);
        QCOMPARE(items->size(), 1);
        QCOMPARE(items->first().kind, LibraryKind::Music);
        QCOMPARE(items->first().tags.title, u"Song"_s);
        QCOMPARE(patchableTagContainer(source), Container::Unknown);
        QCOMPARE(issues.skipped.size(), 2);
        for (const auto &issue : issues.skipped) {
            if (issue.path.endsWith(u"Bad.flac"_s))
                QVERIFY(!issue.reason.contains(u"Unsupported"_s));
            else
                QVERIFY(issue.reason.contains(u"Unsupported"_s));
        }
        const auto read = readTags(source);
        QVERIFY(read && !read->cover.isEmpty());
        QVERIFY(index.scanFolder(folder, FolderKind::MusicVideos));
        QVERIFY(index.items()->isEmpty());
    }

    void stagesEveryLayout_data() {
        QTest::addColumn<int>("rate");
        QTest::addColumn<QString>("layout");
        QTest::addColumn<bool>("highDepth");
        QTest::addColumn<bool>("cover");
        QTest::addColumn<bool>("mp3");
        for (const bool mp3 : {false, true}) {
            const auto name = mp3 ? QByteArray("mp3-") : QByteArray("aac-");
            QTest::newRow((name + "stereo").constData())
                << 44100 << u"stereo"_s << false << false << mp3;
            QTest::newRow((name + "high-res").constData())
                << 96000 << u"stereo"_s << true << false << mp3;
            QTest::newRow((name + "mono").constData())
                << 44100 << u"mono"_s << false << false << mp3;
            QTest::newRow((name + "surround").constData())
                << 48000 << u"5.1"_s << false << false << mp3;
            QTest::newRow((name + "cover").constData())
                << 44100 << u"stereo"_s << false << true << mp3;
        }
    }

    void stagesEveryLayout() {
        QFETCH(int, rate);
        QFETCH(QString, layout);
        QFETCH(bool, highDepth);
        QFETCH(bool, cover);
        QFETCH(bool, mp3);
        const QTemporaryDir dir;
        const auto source = dir.filePath(u"original.flac"_s);
        QVERIFY(flacFixture(source, rate, layout, highDepth, cover));
        const auto hash = sha256File(source);
        const LibraryIndex index(dir.filePath(u"library.db"_s));
        QVERIFY(index.scanFolder(dir.path(), FolderKind::Music));
        const auto items = index.items();
        QVERIFY(items && items->size() == 1);
        const auto root = dir.filePath(u"stage"_s);
        StagingFolder staging(root);
        QVERIFY(staging.initialize({guid, u"MC297"_s, {}}));
        StageOptions options;
        options.audioFormat = mp3 ? MusicAudioFormat::Mp3 : MusicAudioFormat::AacM4a;
        options.cacheDirectory = dir.filePath(u"cache"_s);
        int encodes = 0;
        options.conversion.progress = [&](const auto &) { ++encodes; };
        QString error, recipe;
        const auto staged =
            staging.stageFromLibrary(items->first(), options, &error, nullptr, &recipe);
        QVERIFY2(staged, qPrintable(error));
        QVERIFY(staged->endsWith(mp3 ? u".mp3"_s : u".m4a"_s));
        QCOMPARE(recipe, mp3 ? u"classic-audio-v1/mp3-256"_s : u"classic-audio-v1/aac-256"_s);
        QVERIFY(encodes > 0);
        const auto output = QDir(root).filePath(*staged);
        const auto probe = runProbe(output);
        const auto decision = musicAudioFormat(probe);
        QCOMPARE(decision.compatibility.status, CompatibilityStatus::Ready);
        QCOMPARE(decision.format, std::optional{options.audioFormat});
        const auto audio = selectPrimaryStream(probe, StreamType::Audio);
        QVERIFY(audio);
        QCOMPARE(audio->sampleRate, rate % 48000 == 0 ? 48000 : 44100);
        QCOMPARE(audio->channels, 2);
        QCOMPARE(items->first().durationMs, fixtureMs);
        QVERIFY(qAbs(probe.durationMs - fixtureMs) <= 100);
        const auto tags = readTags(output);
        QVERIFY(tags);
        QCOMPARE(tags->tags.title, u"Song"_s);
        QCOMPARE(tags->tags.artists, QStringList{u"Исполнитель"_s});
        QCOMPARE(tags->tags.albumArtists, QStringList{u"演奏者"_s});
        QCOMPARE(tags->tags.album, u"Album"_s);
        QCOMPARE(tags->tags.trackNumber, 3);
        QCOMPARE(tags->tags.discNumber, 2);
        QCOMPARE(tags->tags.genre, u"Jazz"_s);
        QCOMPARE(!tags->cover.isEmpty(), cover);
        QCOMPARE(sha256File(source), hash);
        encodes = 0;
        QVERIFY(staging.stageFromLibrary(items->first(), options, &error));
        QCOMPARE(encodes, 0);
        options.audioFormat = mp3 ? MusicAudioFormat::AacM4a : MusicAudioFormat::Mp3;
        QVERIFY2(staging.stageFromLibrary(items->first(), options, &error), qPrintable(error));
        QVERIFY(encodes > 0);
        QCOMPARE(sha256File(source), hash);
    }

    void mislabeledFlacIsAddedAsTheFormatItContains_data() {
        QTest::addColumn<QString>("format");
        QTest::newRow("MP3") << u"mp3"_s;
        QTest::newRow("M4A") << u"m4a"_s;
    }

    void mislabeledFlacIsAddedAsTheFormatItContains() {
        QFETCH(QString, format);
        const QTemporaryDir dir;
        const auto folder = dir.filePath(u"music"_s);
        QVERIFY(QDir().mkpath(folder));
        const auto encoded = dir.filePath(u"encoded."_s + format);
        const auto source = folder + u"/Song.flac"_s;
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=2"_s, u"-ac"_s,
                                     u"2"_s, u"-b:a"_s, u"128k"_s, encoded},
                                    error),
                 error.constData());
        QVERIFY(QFile::rename(encoded, source));
        const auto hash = sha256File(source);
        const LibraryIndex index(dir.filePath(u"library.db"_s));
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto items = index.items();
        QVERIFY(items && items->size() == 1);
        const auto root = dir.filePath(u"stage"_s);
        StagingFolder staging(root);
        QVERIFY(staging.initialize({guid, u"MC297"_s, {}}));
        StageOptions options;
        options.cacheDirectory = dir.filePath(u"cache"_s);
        int encodes = 0;
        options.conversion.progress = [&](const auto &) { ++encodes; };
        QString problem;
        const auto staged = staging.stageFromLibrary(items->first(), options, &problem);
        QVERIFY2(staged, qPrintable(problem));
        QVERIFY(staged->endsWith(u'.' + format));
        QCOMPARE(encodes, 0);
        const auto probe = runProbe(QDir(root).filePath(*staged));
        QCOMPARE(musicAudioFormat(probe).compatibility.status, CompatibilityStatus::Ready);
        QCOMPARE(sha256File(source), hash);
    }

    void stagingScanUsesTheFileNameForUnusableFlac() {
        const QTemporaryDir dir;
        const auto music = dir.filePath(u"stage/Music"_s);
        StagingFolder staging(dir.filePath(u"stage"_s));
        QVERIFY(staging.initialize({guid, u"MC297"_s, {}}));
        QVERIFY(QDir().mkpath(music));
        QVERIFY(flacFixture(music + u"/Whole.flac"_s));
        // ffprobe reads both copies, so only the name says that one should have been FLAC.
        const auto wave = dir.filePath(u"wave.wav"_s);
        QByteArray error;
        QVERIFY2(
            iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=1"_s, wave}, error),
            error.constData());
        QVERIFY(QFile::copy(wave, music + u"/Damaged.flac"_s));
        QVERIFY(QFile::copy(wave, music + u"/Other.wav"_s));
        QString problem;
        const auto snapshot = staging.scan(&problem);
        QVERIFY2(snapshot, qPrintable(problem));
        QCOMPARE(snapshot->size(), 3);
        const auto reason = [&](const QString &name) {
            return snapshot->value(u"Music/"_s + name).conversionReason;
        };
        QCOMPARE(reason(u"Damaged.flac"_s),
                 userReason(MediaFailure::Unreadable, MediaOperation::Inspect));
        const auto unsupported = u"Music requires MP3 or AAC-LC in M4A"_s;
        QCOMPARE(reason(u"Other.wav"_s), unsupported);
        QCOMPARE(reason(u"Whole.flac"_s), unsupported);
    }

    void settingAffectsNextSongOnlyAndKeepsVideoRate() {
        const QTemporaryDir dir;
        const auto paths = pathsFor(dir);
        const auto folder = dir.filePath(u"music"_s);
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(flacFixture(folder + u"/First.flac"_s));
        QVERIFY(flacFixture(folder + u"/Second.flac"_s));
        QVERIFY(writeFile(folder + u"/List.m3u8"_s, "First.flac\nSecond.flac\nFirst.flac\n"));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto snapshot = index.snapshot();
        QVERIFY(snapshot && snapshot->items.size() == 2 && snapshot->playlists.size() == 1);
        DeviceWork worker(paths, guid);
        DeviceRequest request{Operation::Stage};
        request.ids = {snapshot->items.first().id};
        const auto first = worker.run(request, {}, [](const Progress &) {});
        QVERIFY2(first.result.ok(), qPrintable(first.result.message));
        const auto root = first.properties.value(u"StagingPath"_s).toString();
        const auto firstLinks = linksFor(paths);
        QCOMPARE(firstLinks.size(), 1);
        const auto firstPath = firstLinks.begin().value().toObject().value(u"path"_s).toString();
        QVERIFY(firstPath.endsWith(u".m4a"_s));
        const auto firstHash = sha256File(QDir(root).filePath(firstPath));
        const auto list = StagingFolder(root).stagePlaylist(u"Existing"_s, {firstPath});
        QVERIFY(list);
        const auto listHash = sha256File(QDir(root).filePath(*list));
        const LastSyncRecord synced{{firstPath, {7, firstHash}}};
        QVERIFY(StagingFolder(root).writeLastSync(synced));
        Settings state(paths.deviceState(guid));
        QVERIFY(state.load().ok());
        auto next = state.value;
        next.insert(u"EncodeSecondsPerMediaSecond"_s, 0.75);
        QVERIFY(state.save(next).ok());
        request.settings.insert(u"audioFormat"_s, u"mp3"_s);
        request.ids = {snapshot->items.last().id};
        const auto second = worker.run(request, {}, [](const Progress &) {});
        QVERIFY2(second.result.ok(), qPrintable(second.result.message));
        QCOMPARE(second.stageSkips.skipped.size(), 0);
        const auto links = linksFor(paths);
        QCOMPARE(links.size(), 2);
        QCOMPARE(links.value(snapshot->items.first().id),
                 firstLinks.value(snapshot->items.first().id));
        const auto secondPath =
            links.value(snapshot->items.last().id).toObject().value(u"path"_s).toString();
        QVERIFY(secondPath.endsWith(u".mp3"_s));
        QCOMPARE(sha256File(QDir(root).filePath(firstPath)), firstHash);
        QCOMPARE(sha256File(QDir(root).filePath(*list)), listHash);
        const auto lastSync = StagingFolder(root).readLastSync();
        QVERIFY(lastSync);
        QCOMPARE(lastSync->keys(), synced.keys());
        QCOMPARE(lastSync->value(firstPath).dbid, quint64(7));
        QCOMPARE(lastSync->value(firstPath).fingerprint, firstHash);
        QVERIFY(state.load().ok());
        QCOMPARE(state.value.value(u"EncodeSecondsPerMediaSecond"_s).toDouble(), 0.75);
        request.ids = {snapshot->playlists.first().path};
        const auto playlist = worker.run(request, {}, [](const Progress &) {});
        QVERIFY2(playlist.result.ok(), qPrintable(playlist.result.message));
        const auto playlistLink =
            linksFor(paths).value(snapshot->playlists.first().path).toObject();
        const auto doc = StagingFolder(root).getPlaylist(playlistLink.value(u"path"_s).toString());
        QVERIFY(doc);
        QCOMPARE(doc->entries, QStringList({firstPath, secondPath, firstPath}));
    }

    void cancellationLeavesNoFileOrLink() {
        const QTemporaryDir dir;
        const auto paths = pathsFor(dir);
        const auto folder = dir.filePath(u"music"_s);
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(flacFixture(folder + u"/Song.flac"_s));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto items = index.items();
        QVERIFY(items && items->size() == 1);
        DeviceWork worker(paths, guid);
        DeviceRequest request{Operation::Stage};
        request.ids = {items->first().id};
        std::atomic_bool cancel{false};
        bool converting = false;
        const auto out = worker.run(request, cancel, [&](const Progress &progress) {
            if (progress.conversion > 0) {
                converting = true;
                cancel = true;
            }
        });
        QVERIFY(converting);
        QCOMPARE(out.result.code, u"Cancelled"_s);
        QVERIFY(linksFor(paths).isEmpty());
        const auto root = out.properties.value(u"StagingPath"_s).toString();
        QVERIFY(!root.isEmpty());
        QDirIterator it(root, {u"*.m4a"_s, u"*.mp3"_s, u".iput-stage-*"_s, u".iput-encode-*"_s},
                        QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        QVERIFY(!it.hasNext());
    }

    void folderSelectionSkipsDamagedFlacAndAddsOtherSongs() {
        const QTemporaryDir dir;
        const auto paths = pathsFor(dir);
        const auto folder = dir.filePath(u"music"_s);
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(flacFixture(folder + u"/Good.flac"_s));
        QVERIFY(writeFile(folder + u"/Bad.flac"_s, "damaged FLAC"));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        DeviceWork worker(paths, guid);
        DeviceRequest request{Operation::StagePaths};
        request.ids = {folder + u"/Good.flac"_s, folder + u"/Bad.flac"_s};
        const auto out = worker.run(request, {}, [](const Progress &) {});
        QVERIFY2(out.result.ok(), qPrintable(out.result.message));
        QCOMPARE(out.processedCount, qsizetype(1));
        QCOMPARE(out.stageSkips.skipped.size(), 1);
        QVERIFY(out.stageSkips.skipped.first().path.endsWith(u"Bad.flac"_s));
        QVERIFY(!out.stageSkips.skipped.first().reason.isEmpty());
        QCOMPARE(linksFor(paths).size(), 1);
    }

    void mockIpodSyncAndReadback() {
        QCOMPARE(commandText(u"uname"_s, {u"-n"_s}), u"arch-iput"_s);
        QCOMPARE(commandText(u"lsblk"_s, {u"-dn"_s, u"-o"_s, u"SERIAL"_s, u"/dev/sda"_s}),
                 u"MOCKIPOD0001"_s);
        const auto originalMount =
            commandText(u"findmnt"_s, {u"-n"_s, u"-o"_s, u"TARGET"_s, u"/dev/sda1"_s});
        QProcess mountProcess;
        if (originalMount.isEmpty()) {
            mountProcess.start(u"udisksctl"_s,
                               {u"mount"_s, u"-b"_s, u"/dev/sda1"_s, u"--no-user-interaction"_s});
            QVERIFY(mountProcess.waitForFinished(30000));
            QCOMPARE(mountProcess.exitCode(), 0);
        }
        const auto restoreMount = qScopeGuard([&] {
            if (originalMount.isEmpty()) {
                QProcess child;
                child.start(u"udisksctl"_s,
                            {u"unmount"_s, u"-b"_s, u"/dev/sda1"_s, u"--no-user-interaction"_s});
                QVERIFY(child.waitForFinished(30000));
                QCOMPARE(child.exitCode(), 0);
            }
        });
        const auto mount =
            commandText(u"findmnt"_s, {u"-n"_s, u"-o"_s, u"TARGET"_s, u"/dev/sda1"_s});
        QVERIFY(!mount.isEmpty());
        const auto control = QDir(mount).filePath(u"iPod_Control"_s);
        QVERIFY(QFileInfo(control + u"/iTunes/iTunesDB"_s).isFile());
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto saved = dir.filePath(u"saved-control"_s);
        QVERIFY(QDir().mkpath(saved));
        const auto before = treeInventory(control);
        QVERIFY(!before.isEmpty());
        QVERIFY(mirrorTree(control, saved));
        QCOMPARE(treeInventory(saved), before);
        const auto restoreControl = qScopeGuard([&] {
            QVERIFY(mirrorTree(saved, control));
            QCOMPARE(treeInventory(control), before);
        });
        const auto mockGuid = u"000A270021397D25"_s;
        GpodDatabase database;
        QCOMPARE(database.open(mount, DatabaseMode::ReadOnly, mockGuid), QString{});
        QSet<quint64> existing;
        for (const auto &track : database.tracks())
            existing.insert(track.dbid);
        database.close();
        Disk disk;
        UdisksWatcher watcher;
        connect(&watcher, &UdisksWatcher::inventory, this, [&](const auto &disks) {
            for (const auto &entry : disks)
                if (entry.guid == mockGuid && entry.node == u"/dev/sda"_s)
                    disk = entry;
        });
        QVERIFY(watcher.start());
        QTRY_COMPARE(disk.guid, mockGuid);
        const auto paths = pathsFor(dir);
        const auto folder = dir.filePath(u"library"_s);
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(flacFixture(folder + u"/Aac.flac"_s, 44100, u"stereo"_s, false, true));
        QVERIFY(flacFixture(folder + u"/Mp3.flac"_s, 96000, u"stereo"_s, true, true));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto items = index.items();
        QVERIFY(items && items->size() == 2);
        DeviceWork worker(paths, mockGuid);
        DeviceRequest request{Operation::Prepare, disk, std::make_shared<std::atomic_bool>(true)};
        const auto report = [](const Progress &) {};
        const auto prepared = worker.run(request, {}, report);
        QVERIFY2(prepared.result.ok(), qPrintable(prepared.result.message));
        request.operation = Operation::Stage;
        for (int i = 0; i < 2; ++i) {
            request.ids = {items->at(i).id};
            request.settings.insert(u"audioFormat"_s, i == 0 ? u"aac"_s : u"mp3"_s);
            const auto staged = worker.run(request, {}, report);
            QVERIFY2(staged.result.ok(), qPrintable(staged.result.message));
            QCOMPARE(staged.stageSkips.skipped.size(), 0);
        }
        request.operation = Operation::Sync;
        request.argument = firstSyncDecisionKey(FirstSyncDecision::BackupFirst);
        const auto synced = worker.run(request, {}, report);
        QVERIFY2(synced.result.ok(), qPrintable(synced.result.message));
        QCOMPARE(synced.syncSkips.skipped.size(), 0);
        QCOMPARE(database.open(mount, DatabaseMode::ReadOnly, mockGuid), QString{});
        QSet<QString> formats;
        int added = 0;
        for (const auto &track : database.tracks()) {
            if (existing.contains(track.dbid))
                continue;
            ++added;
            QCOMPARE(track.tags.title, u"Song"_s);
            QCOMPARE(track.tags.artists, QStringList{u"Исполнитель"_s});
            QCOMPARE(track.tags.albumArtists, QStringList{u"演奏者"_s});
            QCOMPARE(track.tags.album, u"Album"_s);
            QCOMPARE(track.tags.trackNumber, 3);
            QCOMPARE(track.tags.discNumber, 2);
            QCOMPARE(track.tags.genre, u"Jazz"_s);
            QVERIFY(track.hasArtwork);
            const auto probe = runProbe(track.mediaPath);
            QCOMPARE(musicAudioFormat(probe).compatibility.status, CompatibilityStatus::Ready);
            formats.insert(QFileInfo(track.mediaPath).suffix());
        }
        QCOMPARE(added, 2);
        QCOMPARE(formats, QSet<QString>({u"m4a"_s, u"mp3"_s}));
        database.close();
        for (const auto &item : *items)
            QCOMPARE(sha256File(item.path), item.contentHash);
    }

    void upgradeRescansOnlyFlacFoldersOnStartup_data() {
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<bool>("damaged");
        QTest::addColumn<bool>("rescan");
        QTest::newRow("good FLAC") << u"FLAC"_s << false << true;
        QTest::newRow("damaged FLAC") << u"flac"_s << true << true;
        QTest::newRow("unsupported MP3 record") << u"mp3"_s << true << false;
        QTest::newRow("unsupported OGG record") << u"ogg"_s << true << false;
    }

    void upgradeRescansOnlyFlacFoldersOnStartup() {
        QFETCH(QString, suffix);
        QFETCH(bool, damaged);
        QFETCH(bool, rescan);
        const QTemporaryDir dir;
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"music"_s);
        const auto empty = dir.filePath(u"empty"_s);
        QVERIFY(QDir().mkpath(music) && QDir().mkpath(empty));
        const auto source = music + u"/Song."_s + suffix;
        QVERIFY(damaged ? writeFile(source, "damaged media") : flacFixture(source));
        const LibraryIndex index(paths.library(), {}, {}, false, {paths.staging});
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        QVERIFY(index.scanFolder(empty, FolderKind::Music));
        QVERIFY(recordAsUnsupported(paths, music, source));
        QVERIFY(saveMusicFolders(paths, {music, empty}));
        for (int start = 0; start < 2; ++start) {
            auto bus = QDBusConnection::sessionBus();
            std::atomic_uint scans{0};
            Service service(paths, bus, {.afterEnumeration = [&] { ++scans; }});
            const auto unregister = qScopeGuard(
                [&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
            QSignalSpy jobs(&service, &Service::JobAdded);
            QVERIFY(service.start());
            const auto name = u"flac-upgrade-client"_s;
            const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
            const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(name); });
            QCOMPARE(iput::test::waitForLibrary(client, bus.baseService()).type(),
                     QDBusMessage::ReplyMessage);
            if (start == 0 && rescan) {
                QTRY_COMPARE(scans.load(), 1u);
                QTRY_VERIFY(!index.snapshot()->unsupportedPaths.contains(source));
                if (!damaged) {
                    QTRY_COMPARE(service.ListLibrary(u"songs"_s, {}).size(), 1);
                    const auto row = service.ListLibrary(u"songs"_s, {}).first();
                    QCOMPARE(row.value(u"path"_s).toString(), source);
                    QVERIFY(!row.value(u"canEdit"_s).toBool());
                    QVERIFY(!row.value(u"canFix"_s).toBool());
                } else {
                    const auto snapshot = index.snapshot();
                    QVERIFY(snapshot->items.isEmpty());
                    QCOMPARE(snapshot->outcomes.skipped.size(), 1);
                    QCOMPARE(snapshot->outcomes.skipped.first().reason,
                             u"Could not read this file"_s);
                }
            } else {
                QCOMPARE(scans.load(), 0u);
                QCOMPARE(jobs.count(), 0);
            }
        }
    }

    void upgradeWaitsForAnOfflineFolder_data() {
        QTest::addColumn<bool>("nested");
        QTest::addColumn<bool>("duringScan");
        QTest::newRow("inside an available folder") << true << false;
        QTest::newRow("noticed when browsing") << false << false;
        QTest::newRow("noticed by another folder's scan") << false << true;
    }

    void upgradeWaitsForAnOfflineFolder() {
        QFETCH(bool, nested);
        QFETCH(bool, duringScan);
        const QTemporaryDir dir;
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"music"_s);
        const auto external = nested ? music + u"/External"_s : dir.filePath(u"external"_s);
        const auto other = dir.filePath(u"other"_s);
        QVERIFY(QDir().mkpath(music) && QDir().mkpath(external) && QDir().mkpath(other));
        const auto source = external + u"/Song.flac"_s;
        QVERIFY(flacFixture(source));
        const LibraryIndex index(paths.library(), {}, {}, false, {paths.staging});
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        QVERIFY(index.scanFolder(external, FolderKind::Music));
        QVERIFY(recordAsUnsupported(paths, external, source));
        QVERIFY(saveMusicFolders(paths, {music, external}));
        std::atomic_bool online{false};
        std::atomic_uint scans{0};
        const LibraryReaders readers{
            .available = [&](const QString &path,
                             const QString &) { return path != external || online; },
            .afterEnumeration =
                [&] {
                    ++scans;
                    online = true;
                }};
        const auto name = u"flac-offline-client"_s;
        const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
        const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(name); });
        for (const bool returns : {false, true}) {
            auto bus = QDBusConnection::sessionBus();
            Service service(paths, bus, readers);
            const auto unregister = qScopeGuard(
                [&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
            QSignalSpy jobs(&service, &Service::JobAdded);
            QVERIFY(service.start());
            const auto browse = [&] {
                return iput::test::waitForLibrary(client, bus.baseService()).type();
            };
            // Wait in-process: a wire browse would start a check that can swallow the next one.
            QTRY_VERIFY(
                std::ranges::any_of(service.ListLibrary(u"folders"_s, {}), [&](const auto &row) {
                    return row.value(u"id"_s) == music && row.value(u"available"_s).toBool();
                }));
            QCOMPARE(jobs.count(), 0);
            QCOMPARE(scans.load(), 0u);
            if (!returns)
                continue;
            if (duringScan) {
                QVERIFY(service.AddLibraryFolder(other, u"music"_s) != noObject());
            } else {
                online = true;
                QCOMPARE(browse(), QDBusMessage::ReplyMessage);
            }
            QTRY_COMPARE(scans.load(), duringScan ? 2u : 1u);
            QTRY_VERIFY(!index.snapshot()->unsupportedPaths.contains(source));
            const auto listed = [&] {
                const auto rows = service.ListLibrary(u"songs"_s, {});
                return std::ranges::any_of(rows, [&](const auto &row) {
                    return row.value(u"path"_s) == source && row.value(u"available"_s).toBool();
                });
            };
            QTRY_VERIFY(listed());
            QCOMPARE(browse(), QDBusMessage::ReplyMessage);
            QCOMPARE(jobs.count(), duringScan ? 2 : 1);
        }
    }
};

QTEST_GUILESS_MAIN(FlacAudioTest)
#include "tst_flac_audio.moc"
