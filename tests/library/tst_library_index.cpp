// SPDX-License-Identifier: GPL-3.0-or-later
#include "library/library_index.h"
#include "media/conversion_cache.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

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
    result.tags.artist = u"Artist"_s;
    result.tags.album = u"Album"_s;
    result.tags.albumArtist = u"Other artist"_s;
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

    void keepsRowsFromUnlistedDirectoriesUnavailable() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        QVERIFY(root.mkpath(u"media/Deep"_s));
        const auto folder = root.filePath(u"media"_s);
        const auto file = folder + u"/Deep/Track.mp3"_s;
        QVERIFY(writeFile(file, "track"));
        const LibraryIndex index(root.filePath(u"index.db"_s), {fakeProbe, fakeTags});
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        QCOMPARE(index.items()->size(), 1);
        QVERIFY(index.items()->first().available);
        QVERIFY(root.rename(u"media/Deep"_s, u"media/.hidden"_s));
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto retained = index.items();
        QVERIFY(retained && retained->size() == 1);
        QCOMPARE(retained->first().path, file);
        QVERIFY(!retained->first().available);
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
            QVERIFY(index.scanFolder(folder, kind, nullptr, [&](const auto &update) {
                progress.append(update);
                return true;
            }));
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
