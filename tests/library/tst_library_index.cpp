// SPDX-License-Identifier: GPL-3.0-or-later
#include "library/library_index.h"
#include "media/conversion_cache.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>
#include <unistd.h>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

bool writeFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

ProbeResult fakeProbe(const QString &path) {
    ProbeResult probe;
    probe.inputPath = path;
    probe.durationMs = 1200;
    const bool audio = path.endsWith(u".mp3"_s);
    probe.container = audio ? Container::Mp3 : Container::Other;
    ProbeStream stream;
    stream.index = 0;
    stream.type = audio ? StreamType::Audio : StreamType::Video;
    probe.streams.append(stream);
    return probe;
}

std::optional<ReadTagsResult> fakeTags(const QString &path, Container container) {
    if (container != Container::Mp3)
        return std::nullopt;
    ReadTagsResult result;
    result.tags.title = QFileInfo(path).completeBaseName();
    result.tags.artists = {u"Artist"_s};
    result.tags.album = u"Album"_s;
    result.tags.albumArtists = {u"Other artist"_s};
    result.tags.trackNumber = 5;
    result.tags.discNumber = 2;
    result.tags.sortTitle = u"Sort"_s;
    result.tags.compilation = true;
    return result;
}

} // namespace

class LibraryIndexTest : public QObject {
    Q_OBJECT

private slots:
    void flacUsesTheMusicFolderRules() {
        auto probe = fakeProbe(u"/Music/song.flac"_s);
        probe.container = Container::Other;
        probe.sizeBytes = 1000;
        probe.streams[0].type = StreamType::Audio;
        probe.streams[0].codec = u"flac"_s;
        probe.streams[0].index = 0;
        QCOMPARE(libraryKindFor(probe, FolderKind::Music), std::optional{LibraryKind::Music});
        QCOMPARE(libraryKindFor(probe, FolderKind::All), std::optional{LibraryKind::Music});
        QVERIFY(!libraryKindFor(probe, FolderKind::MusicVideos));
        QVERIFY(libraryMusicSuffix(u"FLAC"_s));
        QVERIFY(libraryMusicSuffix(u"MP3"_s));
        QVERIFY(libraryMusicSuffix(u"m4a"_s));
        QVERIFY(!libraryMusicSuffix(u"ogg"_s));
        QVERIFY(!unsupportedLibraryAudioSuffix(u"flac"_s));
        QVERIFY(unsupportedLibraryAudioSuffix(u"OGG"_s));
    }

    void exclusionSurvivesDanglingAlias() {
        const QTemporaryDir dir;
        const auto physical = dir.filePath(u"physical"_s);
        const auto alias = dir.filePath(u"alias"_s);
        QVERIFY(QDir().mkpath(physical));
        QVERIFY(QFile::link(physical, alias));
        QVERIFY(writeFile(QDir(physical).filePath(u"song.mp3"_s), "original"));
        const LibraryIndex index(dir.filePath(u"library.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(alias, FolderKind::Music));
        const auto rows = index.items();
        QVERIFY(rows && rows->size() == 1);
        QVERIFY(index.excludeItem(rows->first()));
        QVERIFY(QDir(dir.path()).rename(u"physical"_s, u"away"_s));
        QVERIFY(QFileInfo(alias).isSymLink() && !QFileInfo(alias).exists());
        QCOMPARE(libraryCanonicalPath(rows->first().path), QDir(physical).filePath(u"song.mp3"_s));
        QVERIFY(index.items()->isEmpty());
        QVERIFY(QDir(dir.path()).rename(u"away"_s, u"physical"_s));
        QVERIFY(index.scanFolder(alias, FolderKind::Music));
        QVERIFY(index.items()->isEmpty());
    }

    void editRefreshesSymlinkSpellingsAndCollapsesIds() {
        const QTemporaryDir dir;
        const auto physical = dir.filePath(u"physical"_s);
        const auto alias = dir.filePath(u"alias"_s);
        QVERIFY(QDir().mkpath(physical));
        QVERIFY(QFile::link(physical, alias));
        const auto song = QDir(physical).filePath(u"song.mp3"_s);
        QVERIFY(writeFile(song, "A"));
        const LibraryIndex index(dir.filePath(u"library.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(physical, FolderKind::Music));
        QVERIFY(index.scanFolder(alias, FolderKind::Music));
        const auto a = index.items();
        QVERIFY(a && a->size() == 2);
        QVERIFY(writeFile(song, "B"));
        QVERIFY(index.reindexEditedFile(a->last()));
        const auto b = index.items();
        QVERIFY(b && b->size() == 2);
        QVERIFY(writeFile(song, "C"));
        QVERIFY(index.reindexEditedFile(b->first()));
        const auto c = index.items();
        QVERIFY(c && c->size() == 2);
        const auto redirects = index.editedIds();
        for (qsizetype i = 0; i < c->size(); ++i) {
            QCOMPARE(c->at(i).contentHash, sha256File(song));
            QCOMPARE(redirects.value(a->at(i).id), c->at(i).id);
            QCOMPARE(redirects.value(b->at(i).id), c->at(i).id);
        }
    }

    void editReindexesOverlappingRoots() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto outer = dir.filePath(u"music"_s);
        const auto inner = dir.filePath(u"music/album"_s);
        QVERIFY(QDir().mkpath(inner));
        const auto path = dir.filePath(u"music/album/Track.mp3"_s);
        const auto m3u = dir.filePath(u"music/album/Tracks.m3u8"_s);
        QVERIFY(writeFile(path, "original"));
        QVERIFY(writeFile(m3u, "Track.mp3\nTrack.mp3\n"));
        const LibraryIndex index(dir.filePath(u"library.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(outer, FolderKind::All));
        QVERIFY(index.scanFolder(inner, FolderKind::Music));
        const auto original = index.snapshot();
        QVERIFY(original && original->items.size() == 1);
        const auto previous = original->items.first();
        QVERIFY(writeFile(path, "edited"));
        QString error;
        const auto edited = index.reindexEditedFile(previous, &error);
        QVERIFY2(edited, qPrintable(error));
        QVERIFY(edited->id != previous.id);
        QCOMPARE(edited->id, libraryItemId(sha256File(path), path));
        const auto updated = index.snapshot();
        QVERIFY(updated && updated->items.size() == 1 && updated->playlists.size() == 1);
        QCOMPARE(updated->items.first().id, edited->id);
        const auto entries = updated->playlists.first().content.entries;
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries.first().localPath, path);
        QCOMPARE(entries.last().localPath, path);
        QVERIFY(!index.reindexEditedFile(previous, &error));
    }

    void identityAndKind() {
        const QByteArray hash(32, 'a');
        QVERIFY(libraryItemId(hash, u"/a.mp3"_s) != libraryItemId(hash, u"/b.mp3"_s));
        QVERIFY(libraryItemId(hash, u"a.mp3"_s).isEmpty());
        QVERIFY(!libraryKindFor({}, FolderKind::All));
        QCOMPARE(libraryKindFor(fakeProbe(u"a.mp3"_s), FolderKind::Movies).value(),
                 LibraryKind::Music);
        QCOMPARE(libraryKindFor(fakeProbe(u"a.webm"_s), FolderKind::Movies).value(),
                 LibraryKind::Movie);
    }

    void scanOfflineAndReconnect() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        QVERIFY(root.mkdir(u"media"_s));
        const auto folder = dir.filePath(u"media"_s);
        const auto db = dir.filePath(u"data/library.db"_s);
        const auto song = dir.filePath(u"media/Song.mp3"_s);
        const auto video = dir.filePath(u"media/Video.webm"_s);
        QVERIFY(writeFile(song, "bytes"));
        QVERIFY(writeFile(video, "bytes"));
        QVERIFY(writeFile(dir.filePath(u"media/list.m3u"_s),
                          "#EXTM3U\nSong.mp3\nVideo.webm\nSong.mp3\n"));
        QVERIFY(writeFile(dir.filePath(u"media/stream.m3u8"_s), "#EXT-X-VERSION:3\nSong.mp3\n"));
        QVERIFY(writeFile(dir.filePath(u"media/cover.jpg"_s), "ignore"));
        const LibraryIndex index(db, {fakeProbe, fakeTags});
        QString error;
        QVERIFY2(index.scanFolder(folder, FolderKind::Movies, &error), qPrintable(error));
        const LibraryIndex reopened(db, {fakeProbe, fakeTags});
        const auto items = reopened.items(&error);
        QVERIFY2(items, qPrintable(error));
        QCOMPARE(items->size(), 2);
        QCOMPARE(items->first().id, libraryItemId(sha256File(song), song));
        QVERIFY(items->first().id != items->last().id);
        QCOMPARE(items->first().durationMs, 1200);
        QCOMPARE(items->first().sizeBytes, 5);
        QVERIFY(tagsMatch(items->first().tags, fakeTags(song, Container::Mp3)->tags));
        QCOMPARE(items->first().tags.discNumber, 2);
        QCOMPARE(items->last().kind, LibraryKind::Movie);
        QCOMPARE(items->last().tags.title, u"Video"_s);
        const auto playlists = reopened.playlists(&error);
        QVERIFY2(playlists && playlists->size() == 1, qPrintable(error));
        QCOMPARE(playlists->first().content.entries.size(), 3);
        QCOMPARE(playlists->first().content.entries.first().localPath, song);
        QCOMPARE(playlists->first().content.entries.last().localPath, song);

        QVERIFY(root.rename(u"media"_s, u"offline"_s));
        const auto vanished = reopened.snapshot(&error);
        QVERIFY2(vanished, qPrintable(error));
        QCOMPARE(vanished->folders.size(), 1);
        QCOMPARE(vanished->items.size(), 2);
        QCOMPARE(vanished->playlists.size(), 1);
        QVERIFY(!vanished->folders.first().available);
        QVERIFY(!vanished->items.first().available);
        QVERIFY(!vanished->items.last().available);
        QVERIFY(!vanished->playlists.first().available);
        QVERIFY(!reopened.items()->first().available);
        QVERIFY(!reopened.playlists()->first().available);
        QVERIFY(index.scanFolder(folder, FolderKind::Movies));
        const auto offlineFolders = index.folders();
        QVERIFY(offlineFolders && offlineFolders->size() == 1);
        QVERIFY(!offlineFolders->first().available);
        const auto offline = index.items();
        QVERIFY(offline && offline->size() == 2);
        QVERIFY(!offline->first().available);
        const auto offlinePlaylists = index.playlists();
        QVERIFY(offlinePlaylists && !offlinePlaylists->first().available);

        QVERIFY(root.rename(u"offline"_s, u"media"_s));
        const auto reconnected = index.snapshot();
        QVERIFY(reconnected && reconnected->folders.first().available);
        QVERIFY(reconnected->items.first().available);
        QVERIFY(reconnected->playlists.first().available);
        QVERIFY(QFile::remove(song));
        QVERIFY(index.scanFolder(folder, FolderKind::All));
        const auto online = index.items();
        QVERIFY(online && online->size() == 1);
        QVERIFY(online->first().available);
        QCOMPARE(online->first().kind, LibraryKind::MusicVideo);
        QVERIFY(index.removeFolder(folder));
        QCOMPARE(index.items()->size(), 0);
        QCOMPARE(index.playlists()->size(), 0);
    }

    void offlineKindChangeRequiresRescanOnReconnect() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        QVERIFY(root.mkdir(u"media"_s));
        const auto folder = root.filePath(u"media"_s);
        const auto song = root.filePath(u"media/Song.mp3"_s);
        const auto video = root.filePath(u"media/Video.webm"_s);
        QVERIFY(writeFile(song, "song"));
        QVERIFY(writeFile(video, "video"));
        const LibraryIndex index(root.filePath(u"index.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(folder, FolderKind::All));
        const auto initial = index.snapshot();
        QVERIFY(initial && initial->items.size() == 2);
        QCOMPARE(initial->items.first().path, song);

        QVERIFY(root.rename(u"media"_s, u"offline"_s));
        QVERIFY(index.scanFolder(folder, FolderKind::MusicVideos));
        const auto offline = index.folders();
        QVERIFY(offline && offline->size() == 1 && !offline->first().available);
        QCOMPARE(offline->first().kind, FolderKind::MusicVideos);

        QVERIFY(root.rename(u"offline"_s, u"media"_s));
        const auto reconnected = index.snapshot();
        QVERIFY(reconnected && reconnected->folders.first().available);
        QCOMPARE(reconnected->items.size(), 2);
        QVERIFY(!reconnected->folders.first().covered);
        for (const auto &item : reconnected->items)
            QVERIFY(item.unverified && !item.available);
        QVERIFY(index.scanFolder(folder, FolderKind::MusicVideos));
        const auto items = index.items();
        QVERIFY(items);
        QCOMPARE(items->size(), 1);
        QCOMPARE(items->first().path, video);
        QVERIFY(items->first().available);
    }

    void distinguishesAbsentAndUnlistableDirectories() {
        if (geteuid() == 0)
            QSKIP("Directory permissions cannot block a root test process");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        QVERIFY(root.mkpath(u"media/Absent/Deep"_s));
        QVERIFY(root.mkpath(u"media/Unlistable/Deep"_s));
        const auto folder = root.filePath(u"media"_s);
        const auto absent = folder + u"/Absent"_s;
        const auto unlistable = folder + u"/Unlistable"_s;
        for (const auto &subtree : {absent, unlistable}) {
            QVERIFY(writeFile(subtree + u"/Deep/Track.mp3"_s, "track"));
            QVERIFY(writeFile(subtree + u"/Deep/List.m3u8"_s, "Track.mp3\n"));
        }
        const LibraryIndex index(root.filePath(u"index.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto initial = index.snapshot();
        QVERIFY(initial);
        QCOMPARE(initial->items.size(), 2);
        QCOMPARE(initial->playlists.size(), 2);
        QVERIFY(root.rename(u"media/Absent"_s, u"media/.hidden"_s));
        const auto permissions = QFile::permissions(unlistable);
        const auto restore = qScopeGuard([&] { QFile::setPermissions(unlistable, permissions); });
        QVERIFY(QFile::setPermissions(unlistable, QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto retained = index.snapshot();
        QVERIFY(retained);
        QCOMPARE(retained->items.size(), 1);
        QCOMPARE(retained->playlists.size(), 1);
        QCOMPARE(retained->items.first().path, unlistable + u"/Deep/Track.mp3"_s);
        QCOMPARE(retained->playlists.first().path, unlistable + u"/Deep/List.m3u8"_s);
        QVERIFY(!retained->items.first().available);
        QVERIFY(!retained->playlists.first().available);
    }

    void undecodablePlaylistKeepsPreviousMembers() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto folder = dir.filePath(u"media"_s);
        QVERIFY(QDir().mkdir(folder));
        const auto playlist = folder + u"/List.m3u"_s;
        QVERIFY(writeFile(playlist, "First.mp3\nSecond.mp3\n"));
        const LibraryIndex index(dir.filePath(u"index.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        QVERIFY(writeFile(playlist, "First.mp3\n\xff\nhttps://example.invalid/stream\n"));
        ItemOutcomes outcomes;
        QVERIFY(index.scanFolder(folder, FolderKind::Music, nullptr, {}, &outcomes));
        const auto rows = index.playlists();
        QVERIFY(rows && rows->size() == 1);
        const auto &retained = rows->first();
        QVERIFY(!retained.available);
        QCOMPARE(retained.content.entries.size(), 2);
        QCOMPARE(retained.content.entries.last().localPath, folder + u"/Second.mp3"_s);
        QCOMPARE(outcomes.skipped.size(), 2);
        QVERIFY(outcomes.skipped.last().reason.contains(u"https://example.invalid/stream"_s));
    }

    void unknownCompatibilityPreservesUnavailableTrack() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto folder = dir.filePath(u"media"_s);
        QVERIFY(QDir().mkdir(folder));
        const auto path = folder + u"/Track.m4a"_s;
        QVERIFY(writeFile(path, "track"));
        ProbeResult probe{
            .inputPath = path, .container = Container::Mp4, .sizeBytes = 5, .durationMs = 1200};
        probe.ordinaryUnencryptedMp4 = true;
        probe.streams.append({.index = 0,
                              .type = StreamType::Audio,
                              .codec = u"aac"_s,
                              .profile = u"LC"_s,
                              .bitRate = 128000,
                              .channels = 2,
                              .sampleRate = 44100});
        const LibraryIndex index(
            dir.filePath(u"index.db"_s),
            {.probe = [&](const QString &) { return probe; }, .tags = fakeTags});
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto first = index.items();
        QVERIFY(first && first->size() == 1 && first->first().available);
        probe.ordinaryUnencryptedMp4.reset();
        ItemOutcomes outcomes;
        QVERIFY(index.scanFolder(folder, FolderKind::Music, nullptr, {}, &outcomes));
        const auto retained = index.snapshot();
        QVERIFY(retained);
        QCOMPARE(retained->items.size(), 1);
        QCOMPARE(retained->items.first().id, first->first().id);
        QVERIFY(!retained->items.first().available);
        QCOMPARE(outcomes.skipped.size(), 1);
        QCOMPARE(outcomes.skipped.first().reason, u"MP4 layout or encryption is unverified"_s);
        QVERIFY(!retained->unsupportedPaths.contains(path));

        probe.ordinaryUnencryptedMp4 = false;
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto unsupported = index.snapshot();
        QVERIFY(unsupported && unsupported->items.isEmpty());
        QVERIFY(unsupported->unsupportedPaths.contains(path));
    }

    void scanIssueDoesNotHideNewerItem() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto folder = dir.filePath(u"media"_s);
        QVERIFY(QDir().mkdir(folder));
        const auto newer = folder + u"/Newer.mp3"_s;
        const auto older = folder + u"/Older.mp3"_s;
        QVERIFY(writeFile(newer, "original"));
        QVERIFY(writeFile(older, "original"));
        const LibraryIndex index(dir.filePath(u"index.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        std::optional<LibraryItem> updated;
        QString error;
        QVERIFY2(index.scanFolder(folder, FolderKind::Music, &error,
                                  [&](const auto &progress) {
                                      if (progress.activity !=
                                              LibraryScanProgress::Activity::Read ||
                                          progress.bytesDone)
                                          return true;
                                      if (progress.itemsDone == 0)
                                          return QFile::remove(newer) && QFile::remove(older);
                                      if (progress.currentItem.isEmpty()) {
                                          if (!writeFile(newer, "changed"))
                                              return false;
                                          updated = index.indexFile(folder, newer, &error);
                                          return updated.has_value();
                                      }
                                      return true;
                                  }),
                 qPrintable(error));
        QVERIFY(updated);
        const auto rows = index.items();
        QVERIFY(rows && rows->size() == 2);
        QCOMPARE(rows->first().id, updated->id);
        QVERIFY(rows->first().available);
        QCOMPARE(rows->last().path, older);
        QVERIFY(!rows->last().available);
    }

    void inspectionRetriesAChangedGeneration() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto media = dir.filePath(u"media"_s);
        QVERIFY(QDir().mkpath(media));
        const auto path = media + u"/Source.mp3"_s;
        QVERIFY(writeFile(path, "a"));
        int probes = 0;
        int changes = 1;
        bool writes = true;
        LibraryReaders readers;
        readers.probe = [&](const QString &file) {
            auto probe = fakeProbe(file);
            probe.durationMs = ++probes;
            if (changes > 0) {
                --changes;
                writes &= writeFile(path, QByteArray(probes + 8, char('a' + probes)));
            }
            return probe;
        };
        const LibraryIndex index(dir.filePath(u"index.db"_s), readers);
        QVERIFY(index.scanFolder(media, FolderKind::Music));
        QCOMPARE(probes, 2);
        QVERIFY(writes);
        const auto first = index.items();
        QVERIFY(first && first->size() == 1);
        QCOMPARE(first->first().durationMs, 2);
        QCOMPARE(first->first().contentHash, sha256File(path));

        changes = 2;
        ItemOutcomes outcomes;
        QVERIFY(index.scanFolder(media, FolderKind::Music, nullptr, {}, &outcomes));
        QVERIFY(writes);
        QCOMPARE(probes, 4);
        QCOMPARE(outcomes.skipped.size(), 1);
        QCOMPARE(outcomes.skipped.first().path, path);
        QCOMPARE(outcomes.skipped.first().reason, u"File changed during scan"_s);
        const auto latest = index.items();
        QVERIFY(latest && latest->size() == 1);
        QVERIFY(!latest->first().available);
        QCOMPARE(latest->first().contentHash, first->first().contentHash);
    }

    void saveAdmissionRejectsOutsidePathsBeforeProbing() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto music = dir.filePath(u"music"_s);
        const auto other = dir.filePath(u"other"_s);
        QVERIFY(QDir().mkpath(music));
        QVERIFY(QDir().mkpath(other));
        const auto inside = music + u"/track.mp3"_s;
        const auto outside = other + u"/track.mp3"_s;
        const auto link = music + u"/link.mp3"_s;
        QVERIFY(writeFile(outside, "outside"));
        QVERIFY(QFile::link(outside, link));
        const LibraryPolicy policy;
        QStringList probed;
        const LibraryIndex index(dir.filePath(u"library.db"_s), {.probe =
                                                                     [&](const QString &path) {
                                                                         probed.append(path);
                                                                         return fakeProbe(path);
                                                                     },
                                                                 .tags = fakeTags});
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        QVERIFY(writeFile(inside, "inside"));
        for (const auto &rejected : {outside, link}) {
            QVERIFY(!policy.admits(rejected, music, FolderKind::Music));
            QVERIFY(!policy.admits(rejected, music, FolderKind::Music, LibraryKind::Music));
            QString error;
            QVERIFY(!index.indexFile(music, rejected, &error));
            QVERIFY(!error.isEmpty());
        }
        QVERIFY(probed.isEmpty());
        QVERIFY(policy.admits(inside, music, FolderKind::Music));
        QVERIFY(policy.admits(inside, music, FolderKind::Music, LibraryKind::Music));
        QVERIFY(index.indexFile(music, inside));
        QCOMPARE(probed, QStringList{inside});
        const auto items = index.items();
        QVERIFY(items);
        QCOMPARE(items->size(), 1);
        QCOMPARE(items->first().path, inside);
    }

    void targetedIndexing() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto folder = dir.filePath(u"media"_s);
        QVERIFY(QDir().mkpath(folder));
        const LibraryIndex index(dir.filePath(u"library.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(folder, FolderKind::All));
        const auto external = dir.filePath(u"external.mp3"_s);
        const auto internal = QDir(folder).filePath(u"internal.mp3"_s);
        QVERIFY(writeFile(external, "source"));
        QVERIFY(!index.indexFile(folder, external));
        QVERIFY(writeFile(internal, "first"));
        const auto item = index.indexFile(folder, internal);
        QVERIFY(item);
        QVERIFY(writeFile(internal, "second"));
        const auto updated = index.indexFile(folder, internal);
        QVERIFY(updated && updated->id != item->id);
        const auto items = index.items();
        QVERIFY(items && items->size() == 1);
        QCOMPARE(items->first().id, updated->id);
    }

    void fileSourceStatus() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"Track.mp3"_s);
        QCOMPARE(sourceStatusFor(path, false), SourceStatus::Offline);
        QCOMPARE(sourceStatusFor(path, true), SourceStatus::Missing);
        QCOMPARE(sourceStatusFor(dir.path(), true), SourceStatus::Unreadable);
        QVERIFY(writeFile(path, "a track"));
        QCOMPARE(sourceStatusFor(path, true), SourceStatus::Available);
        if (geteuid() != 0) {
            QVERIFY(QFile::setPermissions(path, {}));
            QCOMPARE(sourceStatusFor(path, true), SourceStatus::Unreadable);
        }
    }

    void admissionAndCoverage() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto folder = dir.filePath(u"library"_s);
        const auto staging = folder + u"/iPut"_s;
        QVERIFY(QDir().mkpath(staging));
        const auto alias = dir.filePath(u"alias"_s);
        QVERIFY(QFile::link(staging, alias));
        const auto another = folder + u"/future-device"_s;
        const auto track = folder + u"/source.mp3"_s;
        const auto staged = staging + u"/staged.mp3"_s;
        QVERIFY(writeFile(track, "source"));
        QVERIFY(writeFile(staged, "staged"));
        const LibraryPolicy policy({staging, another});
        const auto key = policy.scanPolicyKey(FolderKind::Music);
        QCOMPARE(key, LibraryPolicy({another, alias, staging}).scanPolicyKey(FolderKind::Music));
        QVERIFY(folderCovered(key, policy, FolderKind::Music));
        QVERIFY(!folderCovered({}, policy, FolderKind::Music));
        QVERIFY(!folderCovered(key, policy, FolderKind::All));
        QVERIFY(!folderCovered(key, LibraryPolicy({staging}), FolderKind::Music));
        QVERIFY(policy.admits(track, folder, FolderKind::Music, LibraryKind::Music));
        QVERIFY(!policy.admits(track, folder, FolderKind::MusicVideos, LibraryKind::Music));
        QVERIFY(!policy.admits(staged, folder, FolderKind::Music));
        QVERIFY(!policy.admits(folder + u"-sibling/file.mp3"_s, folder, FolderKind::All));
        QVERIFY(QFile::link(staged, folder + u"/linked.mp3"_s));
        QVERIFY(!policy.admits(folder + u"/linked.mp3"_s, folder, FolderKind::All));
        const LibraryIndex index(dir.filePath(u"library.db"_s), {fakeProbe, fakeTags}, {}, false,
                                 {staging, another});
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        QVERIFY(!index.indexFile(folder, staged));
        const auto rows = index.items();
        QVERIFY(rows && rows->size() == 1 && rows->front().available);
    }

    void restrictedKindsAndProgress() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto folder = dir.filePath(u"media"_s);
        QVERIFY(QDir().mkpath(folder));
        const auto audio = dir.filePath(u"media/a.mp3"_s);
        const auto video = dir.filePath(u"media/b.webm"_s);
        QVERIFY(writeFile(audio, "audio"));
        QVERIFY(writeFile(video, "video"));
        QVERIFY(writeFile(dir.filePath(u"media/list.m3u8"_s), "#EXTM3U\na.mp3\nb.webm\n"));
        const LibraryIndex index(dir.filePath(u"library.db"_s), {fakeProbe, fakeTags});
        for (const auto kind : {FolderKind::Music, FolderKind::MusicVideos, FolderKind::All}) {
            QList<LibraryScanProgress> progress;
            QList<LibraryScanProgress::Activity> order;
            QVERIFY(index.scanFolder(folder, kind, nullptr, [&](const auto &update) {
                if (order.isEmpty() || order.last() != update.activity)
                    order.append(update.activity);
                if (update.activity == LibraryScanProgress::Activity::Read && !update.bytesDone)
                    progress.append(update);
                return true;
            }));
            using enum LibraryScanProgress::Activity;
            QCOMPARE(order, (QList{List, Read, Write}));
            const auto snapshot = index.snapshot();
            QVERIFY(snapshot);
            QCOMPARE(snapshot->folders.front().kind, kind);
            QCOMPARE(snapshot->playlists.size(), 1);
            QList<LibraryKind> expected;
            if (kind != FolderKind::MusicVideos)
                expected.append(LibraryKind::Music);
            if (kind != FolderKind::Music)
                expected.append(LibraryKind::MusicVideo);
            QCOMPARE(snapshot->items.size(), expected.size());
            for (qsizetype i = 0; i < expected.size(); ++i)
                QCOMPARE(snapshot->items[i].kind, expected[i]);
            QCOMPARE(index.indexFile(folder, audio).has_value(), kind != FolderKind::MusicVideos);
            QCOMPARE(index.indexFile(folder, video).has_value(), kind != FolderKind::Music);
            const auto total = kind == FolderKind::Music ? 2u : 3u;
            QCOMPARE(progress.size(), total + 1);
            for (uint i = 0; i <= total; ++i) {
                QCOMPARE(progress[i].itemsTotal, total);
                QCOMPARE(progress[i].itemsDone, i);
                QCOMPARE(progress[i].currentItem.isEmpty(), i == total);
            }
        }
        QVERIFY(!index.scanFolder(folder, FolderKind::Music, nullptr,
                                  [](const auto &p) { return p.itemsDone == 0; }));
        QCOMPARE(index.snapshot()->folders.front().kind, FolderKind::All);
        QCOMPARE(index.snapshot()->items.size(), 2);
    }
};

QTEST_GUILESS_MAIN(LibraryIndexTest)
#include "tst_library_index.moc"
