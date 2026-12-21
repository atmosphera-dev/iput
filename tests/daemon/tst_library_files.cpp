// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic.h"
#include "presentation.h"
#include "service.h"
#include "work.h"
#include "../media/ffmpeg_fixture.h"
#include "files/trash.h"
#include "media/conversion_cache.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QDBusPendingReply>
#include <QSemaphore>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace iput::daemon;
using namespace Qt::StringLiterals;

namespace {
const auto guid = u"000A27000000F00D"_s;

QVariantMap track(const QString &path, const QString &kind = u"song"_s, bool needsFix = false,
                  bool available = true) {
    return {{u"id"_s, u"id:"_s + path},
            {u"kind"_s, kind},
            {u"path"_s, path},
            {u"title"_s, QFileInfo(path).completeBaseName()},
            {u"available"_s, available},
            {u"needsFix"_s, needsFix},
            {u"sizeBytes"_s, 100ULL},
            {u"durationMs"_s, 1000ULL},
            {u"state"_s, available ? u"none"_s : u"offline"_s}};
}

QVariantMap playlist(const QString &path) {
    return {{u"id"_s, path},
            {u"kind"_s, u"playlist"_s},
            {u"path"_s, path},
            {u"available"_s, true},
            {u"state"_s, u"none"_s}};
}

QStringList column(const Rows &rows, const QString &key) {
    QStringList values;
    for (const auto &row : rows)
        values.append(row.value(key).toString());
    return values;
}

bool song(const QString &path, const QString &title = {}) {
    QByteArray error;
    QStringList args{u"-f"_s,   u"lavfi"_s,     u"-i"_s, u"sine=frequency=440:duration=0.3"_s,
                     u"-c:a"_s, u"libmp3lame"_s};
    if (!title.isEmpty())
        args += {u"-metadata"_s, u"title="_s + title, u"-metadata"_s, u"artist=Band"_s};
    args.append(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && iput::test::ffmpeg(args, error);
}

bool writeFile(const QString &path, const QByteArray &data) {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
           file.write(data) == data.size();
}

QByteArray syncsafe(int size) {
    QByteArray bytes(4, '\0');
    for (int i = 0; i < 4; ++i)
        bytes[i] = char((size >> (21 - 7 * i)) & 0x7f);
    return bytes;
}

// A song whose title repeats its artist, which Fix Metadata cleans up. The ID3v2.4 frames carry
// no trailing NUL, so the preserving tag writer accepts the file.
bool songNeedingFix(const QString &path, const QString &title = u"Band - Sing"_s) {
    QByteArray error;
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) ||
        !iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=frequency=530:duration=0.3"_s,
                             u"-id3v2_version"_s, u"0"_s, path},
                            error))
        return false;
    QByteArray frames;
    for (const auto &[key, text] :
         {std::pair{"TIT2", title.toUtf8()}, std::pair{"TPE1", QByteArray("Band")},
          std::pair{"TALB", QByteArray("Album")}}) {
        const auto payload = QByteArray(1, '\x03') + text;
        frames += QByteArray(key) + syncsafe(payload.size()) + QByteArray(2, '\0') + payload;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const auto audio = file.readAll();
    file.close();
    return writeFile(path, QByteArray("ID3\x04\0\0", 6) + syncsafe(frames.size()) + frames + audio);
}

Paths pathsFor(const QTemporaryDir &dir) {
    return {dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
            dir.filePath(u"staging"_s)};
}

QJsonObject librarySettings(const QStringList &folders) {
    QJsonArray list;
    for (const auto &folder : folders)
        list.append(QJsonObject{{u"path"_s, folder}, {u"kind"_s, u"all"_s}});
    return {{u"libraryFolders"_s, list}};
}

// The Folders & Files rows the daemon publishes for the indexed library.
Rows browse(const Paths &paths, const QJsonObject &settings, const QString &path = {}) {
    const std::atomic_bool cancel{false};
    const auto out = refreshLibrary(paths, settings, false, cancel, {});
    QVariantMap query;
    if (!path.isEmpty())
        query.insert(u"path"_s, path);
    return presentRows(itemView(out.tracks, out.playlists, out.folders, u"files"_s, query, true),
                       RowSurface::Library);
}

QStringList indexedPaths(const Paths &paths) {
    QStringList result;
    const auto items = LibraryIndex(paths.library()).items();
    for (const auto &item : items.value_or(QList<LibraryItem>{}))
        result.append(item.path);
    result.sort();
    return result;
}
} // namespace

class LibraryFilesTest : public QObject {
    Q_OBJECT

private slots:
    void cachedBrowseReturnsBeforeBlockedDiscovery() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        const auto other = dir.filePath(u"Unrelated"_s);
        QVERIFY(QDir().mkpath(music + u"/Empty"_s));
        QVERIFY(QDir().mkpath(other));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        QVERIFY(index.scanFolder(other, FolderKind::Music));
        auto settings = librarySettings({music, other});
        auto folders = settings.value(u"libraryFolders"_s).toArray();
        for (int i = 0; i < folders.size(); ++i) {
            auto folder = folders.at(i).toObject();
            folder.insert(u"kind"_s, u"music"_s);
            folders[i] = folder;
        }
        settings.insert(u"libraryFolders"_s, folders);
        QVERIFY(writeFile(paths.config + u"/settings.json"_s, QJsonDocument(settings).toJson()));
        QSemaphore entered, release;
        std::atomic_int observations{0};
        QString observedRoot;
        LibraryReaders readers;
        readers.beforeDiscovery = [&](const QString &root) {
            observedRoot = root;
            if (++observations == 1) {
                entered.release();
                release.acquire();
            }
        };
        auto server =
            QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"folder-browse"_s);
        Service service(paths, server, readers);
        const auto unblock = qScopeGuard([&] { release.release(100); });
        QVERIFY(service.start());
        QTRY_COMPARE(service.ListLibrary(u"folders"_s, {}).size(), 2);
        const QVariantMap query{{u"path"_s, music}};
        auto call = QDBusMessage::createMethodCall(
            QString::fromLatin1(iput::dbus::Service), rootPath(),
            QString::fromLatin1(iput::dbus::RootInterface), u"ListLibrary"_s);
        call << u"files"_s << query;
        QDBusPendingReply<Rows> reply = QDBusConnection::sessionBus().asyncCall(call);
        QTRY_VERIFY(entered.available() > 0);
        QCOMPARE(observedRoot, music);
        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
        QCOMPARE(reply.value().first().value(u"subtitle"_s).toString(), u"Scanning folder"_s);
        // The cached reply was delivered while discovery was still blocked, not after release.
        QStringList order{u"discovery blocked"_s, u"cached reply"_s};
        release.release();
        QTRY_COMPARE(service.ListLibrary(u"files"_s, query).first().value(u"subtitle"_s).toString(),
                     u"Empty folder"_s);
        order.append(u"confirmed empty published"_s);
        QCOMPARE(order, (QStringList{u"discovery blocked"_s, u"cached reply"_s,
                                     u"confirmed empty published"_s}));
        QDBusPendingReply<Rows> refreshed = QDBusConnection::sessionBus().asyncCall(call);
        QTRY_VERIFY(refreshed.isFinished());
        QCOMPARE(observations.load(), 2);
        server.unregisterService(QString::fromLatin1(iput::dbus::Service));
    }

    void naturalNameOrder() {
        QStringList names{u"track 10"_s, u"Track 2"_s, u"b"_s, u"A"_s, u"a2"_s};
        std::sort(names.begin(), names.end(), naturalLess);
        QCOMPARE(names, (QStringList{u"A"_s, u"a2"_s, u"b"_s, u"Track 2"_s, u"track 10"_s}));
        QVERIFY(insideDirectory(u"/lib"_s, u"/lib/a"_s));
        QVERIFY(!insideDirectory(u"/lib"_s, u"/lib"_s));
        QVERIFY(!insideDirectory(u"/lib"_s, u"/library/a"_s));
        QVERIFY(insideDirectory(u"/"_s, u"/a"_s));
    }

    void aliasFixMatchesTheBrowsedRoot() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto real = dir.filePath(u"real"_s);
        const auto alias = dir.filePath(u"long-library-alias"_s);
        QVERIFY(QDir().mkpath(real + u"/Album"_s));
        QVERIFY(QFile::link(real, alias));
        const Rows tracks{track(alias + u"/Album/song.mp3"_s, u"song"_s, true),
                          track(real + u"/Album/clip.mp4"_s, u"music-video"_s, true)};
        const Rows roots{{{u"id"_s, alias}, {u"available"_s, true}},
                         {{u"id"_s, real}, {u"available"_s, true}}};
        const auto rows = directoryView(tracks, {}, roots, alias);
        QCOMPARE(rows.first().value(u"musicCount"_s).toUInt(), 1u);
        QCOMPARE(rows.first().value(u"videoCount"_s).toUInt(), 0u);
        const auto fixes =
            libraryFixSelection(tracks, {}, roots, u"view"_s, {},
                                {{u"view"_s, u"files"_s}, {u"path"_s, alias + u"/Album"_s}});
        QVERIFY(fixes);
        QCOMPARE(*fixes, QStringList{tracks.first().value(u"id"_s).toString()});
        const auto realFixes =
            libraryFixSelection(tracks, {}, roots, u"view"_s, {},
                                {{u"view"_s, u"files"_s}, {u"path"_s, real + u"/Album"_s}});
        QVERIFY(realFixes);
        QCOMPARE(*realFixes, QStringList{tracks.last().value(u"id"_s).toString()});
    }

    void trashProtectsConfiguredRootThroughParentAlias() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto real = dir.filePath(u"real"_s);
        const auto nested = real + u"/Sub"_s;
        const auto alias = dir.filePath(u"long-library-alias"_s);
        QVERIFY(song(nested + u"/one.mp3"_s, u"One"_s));
        QVERIFY(QFile::link(real, alias));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(alias, FolderKind::All));
        QVERIFY(index.scanFolder(nested, FolderKind::All));
        const auto snapshot = index.snapshot();
        QVERIFY(snapshot);
        QCOMPARE(registeredLibraryDirectory(*snapshot, nested), nested);
        const std::atomic_bool cancel{false};
        const auto out = runLibraryFileAction(paths, librarySettings({alias, nested}), {}, {},
                                              LibraryFileAction::Trash, {nested}, cancel,
                                              [](const Progress &) {});
        QVERIFY(!out.result.ok());
        QVERIFY(out.undo.isEmpty());
        QVERIFY(QFileInfo::exists(nested + u"/one.mp3"_s));
    }

    void offlineUnverifiedDirectoryIsNotScanning() {
        const Rows roots{
            {{u"id"_s, u"/offline"_s}, {u"available"_s, false}, {u"covered"_s, false}}};
        const auto rows = presentRows(directoryView({}, {}, roots, {}), RowSurface::Library);
        QCOMPARE(rows.first().value(u"subtitle"_s).toString(), u"Offline"_s);
    }

    void onlyStableObservedDirectoriesAreCurrent() {
        QVERIFY(directoryObservationCurrent(true, false, false, false));
        QVERIFY(!directoryObservationCurrent(false, false, false, false));
        QVERIFY(!directoryObservationCurrent(true, true, false, false));
        QVERIFY(!directoryObservationCurrent(true, false, true, false));
        QVERIFY(!directoryObservationCurrent(true, false, false, true));
    }

    void foldersFirstWithAggregates() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto library = dir.filePath(u"lib"_s), offline = dir.filePath(u"off"_s);
        const Rows tracks{track(library + u"/b/Track 10.mp3"_s),
                          track(library + u"/b/track 2.mp3"_s, u"song"_s, true),
                          track(library + u"/b/clip.mp4"_s, u"music-video"_s),
                          track(library + u"/b/sub/z.mp3"_s),
                          track(library + u"/A/x.mp3"_s),
                          track(library + u"/a2/y.mp3"_s),
                          track(library + u"/top.mp3"_s),
                          track(offline + u"/gone.mp3"_s, u"song"_s, false, false)};
        const Rows playlists{playlist(library + u"/b/list.m3u8"_s)};
        const Rows folders{{{u"id"_s, offline}, {u"available"_s, false}},
                           {{u"id"_s, library}, {u"available"_s, true}}};
        const auto view = [&](const QString &path) {
            return itemView(tracks, playlists, folders, u"files"_s,
                            path.isEmpty() ? QVariantMap{} : QVariantMap{{u"path"_s, path}}, true);
        };

        const auto top = view({});
        QCOMPARE(column(top, u"id"_s), (QStringList{library, offline}));
        QCOMPARE(column(top, u"kind"_s), (QStringList{u"directory"_s, u"directory"_s}));
        QCOMPARE(top.at(0).value(u"musicCount"_s).toUInt(), 6u);
        QCOMPARE(top.at(0).value(u"videoCount"_s).toUInt(), 1u);
        QCOMPARE(top.at(0).value(u"playlistCount"_s).toUInt(), 1u);
        QCOMPARE(top.at(0).value(u"count"_s).toUInt(), 8u);
        QCOMPARE(top.at(0).value(u"sizeBytes"_s).toULongLong(), 700ULL);
        QCOMPARE(top.at(0).value(u"needsFixCount"_s).toUInt(), 1u);
        QVERIFY(top.at(0).value(u"root"_s).toBool());
        QVERIFY(!top.at(0).value(u"canTrash"_s).toBool());
        QVERIFY(top.at(0).value(u"canRemove"_s).toBool());
        QCOMPARE(top.at(0).value(u"stageIds"_s).toStringList(), QStringList{library});
        // An offline folder is listed, unavailable, and still browsable from the index.
        QVERIFY(!top.at(1).value(u"available"_s).toBool());
        QCOMPARE(top.at(1).value(u"state"_s).toString(), u"offline"_s);
        QVERIFY(!top.at(1).contains(u"stageIds"_s));
        QCOMPARE(column(view(offline), u"path"_s), QStringList{offline + u"/gone.mp3"_s});

        const auto lib = view(library);
        QCOMPARE(column(lib, u"title"_s), (QStringList{u"A"_s, u"a2"_s, u"b"_s, u"top"_s}));
        QCOMPARE(column(lib, u"kind"_s),
                 (QStringList{u"directory"_s, u"directory"_s, u"directory"_s, u"song"_s}));
        const auto &b = lib.at(2);
        QCOMPARE(b.value(u"musicCount"_s).toUInt(), 3u);
        QCOMPARE(b.value(u"videoCount"_s).toUInt(), 1u);
        QCOMPARE(b.value(u"playlistCount"_s).toUInt(), 1u);
        QVERIFY(b.value(u"needsFix"_s).toBool() && b.value(u"canFix"_s).toBool());
        QVERIFY(b.value(u"canTrash"_s).toBool() && !b.value(u"root"_s).toBool());
        QCOMPARE(b.value(u"memberIds"_s).toStringList(), QStringList{library + u"/b"_s});

        const auto inB = view(library + u"/b"_s);
        QCOMPARE(column(inB, u"path"_s),
                 (QStringList{library + u"/b/sub"_s, library + u"/b/clip.mp4"_s,
                              library + u"/b/list.m3u8"_s, library + u"/b/track 2.mp3"_s,
                              library + u"/b/Track 10.mp3"_s}));
        QCOMPARE(column(inB, u"kind"_s), (QStringList{u"directory"_s, u"music-video"_s,
                                                      u"playlist"_s, u"song"_s, u"song"_s}));
        QVERIFY(view(dir.filePath(u"elsewhere"_s)).isEmpty());
        QVERIFY(view(library + u"/b/sub/none"_s).isEmpty());

        const auto presented = presentRows(lib, RowSurface::Library);
        QCOMPARE(presented.at(2).value(u"countText"_s).toString(), u"5 items"_s);
        QCOMPARE(presented.at(2).value(u"subtitle"_s).toString(),
                 u"3 songs, 1 music video, 1 playlist"_s);
        QCOMPARE(itemSummary(u"files"_s, lib), u"3 folders, 1 file"_s);
    }

    void filesQueryValidation() {
        QVERIFY(validItemRequest(u"files"_s, {}, true, true));
        QVERIFY(validItemRequest(u"files"_s, {{u"path"_s, u"/lib/a"_s}}, true, true));
        QVERIFY(validItemRequest(u"files"_s, {{u"path"_s, u"/lib/a"_s}}, true, false));
        QVERIFY(!validItemRequest(u"files"_s, {}, false, true));
        QVERIFY(!validItemRequest(u"files"_s, {{u"path"_s, u"lib/a"_s}}, true, true));
        QVERIFY(!validItemRequest(u"files"_s, {{u"path"_s, u"/lib/../a"_s}}, true, true));
        QVERIFY(!validItemRequest(u"songs"_s, {{u"path"_s, u"/lib"_s}}, true, true));
        QVERIFY(!validItemRequest(u"files"_s, {{u"contentType"_s, u"music"_s}}, true, true));
        QVERIFY(!validItemRequest(u"files"_s, {{u"folder"_s, u"/lib"_s}}, true, true));
        QVERIFY(!validItemRequest(u"files"_s, {{u"parent"_s, u"/lib"_s}}, true, true));
        QVERIFY(libraryFixSelection({}, {}, {}, u"view"_s, {}, {{u"view"_s, u"files"_s}}));
    }

    void emptyDirectoriesAndRootActions() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        const auto empty = music + u"/Empty"_s;
        const auto nested = music + u"/No media/Nested"_s;
        QVERIFY(QDir().mkpath(empty));
        QVERIFY(QDir().mkpath(nested));
        QVERIFY(QDir().mkpath(music + u"/.hidden/Child"_s));
        QVERIFY(writeFile(music + u"/No media/notes.txt"_s, "not media"));
        QVERIFY(QFile::link(music, music + u"/Loop"_s));
        QVERIFY(QFile::link(dir.path(), music + u"/Outside"_s));
        QVERIFY(LibraryIndex(paths.library()).scanFolder(music, FolderKind::All));
        const auto settings = librarySettings({music});
        const auto top = browse(paths, settings);
        QCOMPARE(top.size(), 1);
        QVERIFY(top.first().value(u"canRemove"_s).toBool());
        QVERIFY(!top.first().value(u"canTrash"_s).toBool());
        const auto rows = browse(paths, settings, music);
        QCOMPARE(column(rows, u"path"_s), (QStringList{empty, music + u"/No media"_s}));
        for (const auto &row : rows) {
            QVERIFY(row.value(u"available"_s).toBool());
            QVERIFY(row.value(u"canTrash"_s).toBool());
            QCOMPARE(row.value(u"count"_s).toUInt(), 0u);
            QCOMPARE(row.value(u"needsFixCount"_s).toUInt(), 0u);
            QVERIFY(row.value(u"canFix"_s).toBool());
            QCOMPARE(row.value(u"subtitle"_s).toString(), u"Empty folder"_s);
        }
        QCOMPARE(column(browse(paths, settings, music + u"/No media"_s), u"path"_s),
                 QStringList{nested});
        QVERIFY(browse(paths, settings, music + u"/Loop"_s).isEmpty());
        QVERIFY(browse(paths, settings, music + u"/.hidden"_s).isEmpty());
        const std::atomic_bool cancel{false};
        const auto ignore = [](const Progress &) {};
        const auto trashed = runLibraryFileAction(paths, settings, {}, {}, LibraryFileAction::Trash,
                                                  {empty}, cancel, ignore, {}, empty);
        QVERIFY2(trashed.result.ok(), qPrintable(trashed.result.message));
        QVERIFY(!trashed.undo.isEmpty());
        QVERIFY(!QFileInfo::exists(empty));
        QVERIFY(QDir().mkpath(empty));
        const auto conflict = runLibraryFileAction(
            paths, settings, {}, {}, LibraryFileAction::UndoTrash, {trashed.undo}, cancel, ignore);
        QCOMPARE(conflict.result.code, u"RestoreConflict"_s);
        QVERIFY(QDir().rmdir(empty));
        const auto undone = runLibraryFileAction(
            paths, settings, {}, {}, LibraryFileAction::UndoTrash, {trashed.undo}, cancel, ignore);
        QVERIFY2(undone.result.ok(), qPrintable(undone.result.message));
        QVERIFY(QFileInfo(empty).isDir());
        QCOMPARE(column(browse(paths, settings, music), u"path"_s), column(rows, u"path"_s));
        // A configured root nested inside another root is protected too.
        QVERIFY(LibraryIndex(paths.library()).scanFolder(empty, FolderKind::All));
        const auto nestedSettings = librarySettings({music, empty});
        const auto refused = runLibraryFileAction(
            paths, nestedSettings, {}, {}, LibraryFileAction::Trash, {empty}, cancel, ignore);
        QVERIFY(!refused.result.ok());
        QVERIFY(refused.undo.isEmpty());
        QVERIFY(QFileInfo(empty).isDir());
    }

    void browsesTheRealTreeThroughASymlinkedRoot() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto real = dir.filePath(u"real/Music"_s);
        QVERIFY(song(real + u"/Rock/1980s/one.mp3"_s, u"One"_s));
        QVERIFY(song(real + u"/Rock/two.mp3"_s, u"Two"_s));
        QVERIFY(writeFile(real + u"/Rock/notes.txt"_s, "not media"));
        QVERIFY(writeFile(real + u"/Rock/list.m3u8"_s, "two.mp3\n"));
        const auto linked = dir.filePath(u"Music"_s);
        QVERIFY(QFile::link(real, linked));
        QVERIFY(LibraryIndex(paths.library()).scanFolder(linked, FolderKind::All));
        const auto settings = librarySettings({linked});

        const auto top = browse(paths, settings);
        QCOMPARE(column(top, u"id"_s), QStringList{linked});
        QCOMPARE(top.first().value(u"countText"_s).toString(), u"3 items"_s);
        QCOMPARE(top.first().value(u"subtitle"_s).toString(), u"2 songs, 1 playlist"_s);
        const auto rock = browse(paths, settings, linked + u"/Rock"_s);
        // Unsupported files are absent; supported ones keep the configured (symlink) path.
        QCOMPARE(column(rock, u"path"_s),
                 (QStringList{linked + u"/Rock/1980s"_s, linked + u"/Rock/list.m3u8"_s,
                              linked + u"/Rock/two.mp3"_s}));
        QCOMPARE(rock.at(0).value(u"title"_s).toString(), u"1980s"_s);
        QCOMPARE(rock.at(2).value(u"fileName"_s).toString(), u"two.mp3"_s);
        QCOMPARE(column(browse(paths, settings, linked + u"/Rock/1980s"_s), u"title"_s),
                 QStringList{u"One"_s});
    }

    void nestedOnlyFoldersKeepRecursiveActions() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto real = dir.filePath(u"real"_s);
        const auto relative =
            u"for_athena/Артист/Альбом й/日本の音楽"_s.normalized(QString::NormalizationForm_D);
        QVERIFY(song(real + u'/' + relative + u"/one.mp3"_s, u"One"_s));
        QVERIFY(song(real + u'/' + relative + u"/two.mp3"_s, u"Two"_s));
        QVERIFY(song(real + u"/for_athena_other/outside.mp3"_s, u"Outside"_s));
        const auto linked = dir.filePath(u"Music"_s);
        QVERIFY(QFile::link(real, linked));
        const auto settings = librarySettings({linked});
        QVERIFY(LibraryIndex(paths.library()).scanFolder(linked, FolderKind::All));
        const auto folder = linked + u"/for_athena"_s;
        const auto snapshot = LibraryIndex(paths.library()).snapshot();
        QVERIFY(snapshot);
        const auto direct =
            resolveStageSelection(*snapshot, {real + u'/' + relative + u"/one.mp3"_s}, true);
        QVERIFY(direct);
        QCOMPARE(direct->items.size(), 1);
        QCOMPARE(direct->items.first().path, linked + u'/' + relative + u"/one.mp3"_s);
        QVERIFY(QFile::link(real + u"/for_athena_other"_s, folder + u"/Interior link"_s));
        QVERIFY(!isLibraryDirectoryId(*snapshot, folder + u"/Interior link"_s));
        const auto rows = browse(paths, settings, linked);
        QCOMPARE(rows.first().value(u"path"_s).toString(), folder);
        QCOMPARE(rows.first().value(u"count"_s).toUInt(), 2u);
        QCOMPARE(rows.first().value(u"musicCount"_s).toUInt(), 2u);
        QCOMPARE(rows.first().value(u"subtitle"_s).toString(), u"2 songs"_s);
        const auto size = QFileInfo(real + u'/' + relative + u"/one.mp3"_s).size() +
                          QFileInfo(real + u'/' + relative + u"/two.mp3"_s).size();
        QCOMPARE(rows.first().value(u"sizeBytes"_s).toULongLong(), quint64(size));
        QCOMPARE(rows.first().value(u"stageIds"_s).toStringList(), QStringList{folder});
        DeviceRequest stage{Operation::Stage};
        stage.ids = {real + u"/for_athena"_s};
        const auto out = DeviceWork(paths, guid).run(stage, {}, [](const Progress &) {});
        QVERIFY2(out.result.ok(), qPrintable(out.result.message));
        QCOMPARE(out.tracks.size(), 2);
        auto titles = column(out.tracks, u"title"_s);
        titles.sort();
        QCOMPARE(titles, (QStringList{u"One"_s, u"Two"_s}));
    }

    void unscannedFolderIsNotEmpty() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto music = dir.filePath(u"Music"_s);
        QVERIFY(QDir().mkpath(music + u"/for_athena/Artist/Album"_s));
        const Rows folders{{{u"id"_s, music}, {u"available"_s, true}, {u"covered"_s, false}}};
        const auto rows = presentRows(directoryView({}, {}, folders, music), RowSurface::Library);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().value(u"stageIds"_s).toStringList(),
                 QStringList{music + u"/for_athena"_s});
        QVERIFY(rows.first().value(u"subtitle"_s).toString() != u"Empty folder"_s);
    }

    void completedScanCanBecomeStale() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        QVERIFY(QDir().mkpath(music));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        QCOMPARE(index.changedFolders().value(), QStringList{});
        QVERIFY(song(music + u"/for_athena/Artist/Album/one.mp3"_s, u"One"_s));
        QCOMPARE(index.changedFolders().value(), QStringList{music});
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        QCOMPARE(index.changedFolders().value(), QStringList{});
        QVERIFY(song(music + u"/for_athena/Artist/Album/two.mp3"_s, u"Two"_s));
        QCOMPARE(index.changedFolders().value(), QStringList{music});
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        QCOMPARE(index.changedFolders().value(), QStringList{});
        QVERIFY(writeFile(music + u"/unsupported.mp3"_s, "not audio"));
        QVERIFY(QDir().mkpath(music + u"/empty"_s));
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        QCOMPARE(index.changedFolders().value(), QStringList{});
        QCOMPARE(index.changedFolders().value(), QStringList{});
    }

    void addStagesExactlyTheFilesInside() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        QVERIFY(song(music + u"/Rock/a.mp3"_s, u"A"_s));
        QVERIFY(song(music + u"/Rock/deep/b.mp3"_s, u"B"_s));
        QVERIFY(writeFile(music + u"/Rock/list.m3u8"_s, "a.mp3\n../Pop/c.mp3\n"));
        QVERIFY(song(music + u"/Pop/c.mp3"_s, u"C"_s));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(music, FolderKind::All));
        const auto snapshot = index.snapshot();
        QVERIFY(snapshot);
        const auto rock = music + u"/Rock"_s;
        QVERIFY(isLibraryDirectoryId(*snapshot, rock));
        QVERIFY(isLibraryDirectoryId(*snapshot, music));
        QVERIFY(!isLibraryDirectoryId(*snapshot, rock + u"/list.m3u8"_s));
        QVERIFY(!isLibraryDirectoryId(*snapshot, dir.path()));
        QVERIFY(!isLibraryDirectoryId(*snapshot, rock + u"/missing.mp3"_s));
        QVERIFY(QDir().mkpath(rock + u"/empty"_s));
        QVERIFY(isLibraryDirectoryId(*snapshot, rock + u"/empty"_s));
        QVERIFY(expandLibraryDirectories(*snapshot, {rock + u"/empty"_s}, true).isEmpty());
        QCOMPARE(expandLibraryDirectories(*snapshot, {rock}, true).size(), 3);
        QCOMPARE(expandLibraryDirectories(*snapshot, {rock}, false).size(), 2);
        const auto explicitPlaylist =
            resolveStageSelection(*snapshot, {rock + u"/list.m3u8"_s}, false);
        QVERIFY(explicitPlaylist);
        QCOMPARE(explicitPlaylist->items.size(), 2);

        DeviceWork worker(paths, guid);
        DeviceRequest stage{Operation::Stage};
        stage.ids = {rock};
        const auto out = worker.run(stage, {}, [](const Progress &) {});
        QVERIFY2(out.result.ok(), qPrintable(out.result.message));
        QStringList titles;
        for (const auto &row : out.tracks)
            titles.append(row.value(u"title"_s).toString());
        titles.sort();
        QCOMPARE(titles, (QStringList{u"A"_s, u"B"_s}));
        QCOMPARE(out.playlists.size(), 1);
    }

    void removeAndFixCountTheFilesInside_data() {
        QTest::addColumn<QString>("scope");
        QTest::newRow("folder-row") << u"items"_s;
        QTest::newRow("files-view") << u"view"_s;
    }

    void fixesDownloadedTitlesForSongsAndMusicVideos_data() {
        QTest::addColumn<bool>("embeddedCover");
        QTest::newRow("title-and-cover") << false;
        QTest::newRow("title-only") << true;
    }

    void fixesDownloadedTitlesForSongsAndMusicVideos() {
        QFETCH(bool, embeddedCover);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        const auto clean = u"All I Want For Christmas is You - Mariah Carey "
                           u"(French_Française Version by Chloé - COVER )"_s;
        const auto raw = clean + u" [d9cdLIPERbs]"_s;
        const auto audio = music + u"/song.mp3"_s;
        const auto video = music + u"/video.mp4"_s;
        QVERIFY(songNeedingFix(audio, raw));
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=blue:s=160x120:d=0.3"_s,
                                     u"-c:v"_s, u"libx264"_s, u"-threads"_s, u"1"_s, u"-metadata"_s,
                                     u"title="_s + raw, u"-metadata"_s, u"artist=Band"_s, video},
                                    error),
                 error.constData());
        if (embeddedCover) {
            const auto image = dir.filePath(u"embedded.jpg"_s);
            QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=red:s=40x40"_s,
                                         u"-frames:v"_s, u"1"_s, image},
                                        error),
                     error.constData());
            QFile cover(image);
            QVERIFY(cover.open(QIODevice::ReadOnly));
            const auto bytes = cover.readAll();
            for (const auto &path : {audio, video}) {
                const auto failure = patchMediaTags(path, sha256File(path),
                                                    {.artwork = {ArtworkIntent::Replace, bytes}});
                QVERIFY2(!failure, qPrintable(path));
            }
        }
        QVERIFY(LibraryIndex(paths.library()).scanFolder(music, FolderKind::All));
        const auto settings = librarySettings({music});
        const std::atomic_bool cancel{false};
        const auto before = refreshLibrary(paths, settings, false, cancel, {});
        QCOMPARE(before.tracks.size(), 2);
        for (const auto &row : before.tracks) {
            QVERIFY(row.value(u"canFix"_s).toBool());
            QVERIFY(row.value(u"needsFix"_s).toBool());
            QCOMPARE(row.value(u"title"_s).toString(), raw);
        }
        const auto selection =
            libraryFixSelection(before.tracks, before.playlists, before.folders, u"all"_s, {}, {});
        QVERIFY(selection);
        QCOMPARE(selection->size(), 2);
        QCOMPARE(directoryView(before.tracks, before.playlists, before.folders, {})
                     .first()
                     .value(u"needsFixCount"_s)
                     .toUInt(),
                 2u);
        const auto fixed = runLibraryMetadataAction(paths, settings, {}, {}, {.scope = u"all"_s},
                                                    cancel, [](const Progress &) {});
        QVERIFY2(fixed.result.ok(), qPrintable(fixed.result.message));
        QVERIFY2(fixed.result.skippedCount == 0, qPrintable(fixed.result.message));
        QCOMPARE(fixed.processedCount, 2);
        for (const auto &path : {audio, video}) {
            const auto tags = readTags(path);
            QVERIFY(tags);
            QCOMPARE(tags->tags.title, clean);
            QCOMPARE(tags->tags.artist(), u"Band"_s);
            QCOMPARE(tags->cover.isEmpty(), path == audio && !embeddedCover);
        }
        const auto after = refreshLibrary(paths, settings, false, cancel, {});
        for (const auto &row : after.tracks) {
            QVERIFY(row.value(u"canFix"_s).toBool());
            QVERIFY(!row.value(u"needsFix"_s).toBool());
        }
        QCOMPARE(directoryView(after.tracks, after.playlists, after.folders, {})
                     .first()
                     .value(u"needsFixCount"_s)
                     .toUInt(),
                 0u);
    }

    void removeAndFixCountTheFilesInside() {
        QFETCH(QString, scope);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        const auto rock = music + u"/Rock"_s;
        QVERIFY(songNeedingFix(rock + u"/one.mp3"_s));
        QVERIFY(songNeedingFix(rock + u"/deep/two.mp3"_s));
        QVERIFY(song(rock + u"/tagged.mp3"_s, u"Tagged"_s));
        QVERIFY(writeFile(rock + u"/list.m3u8"_s, "tagged.mp3\n../elsewhere.mp3\n"));
        QVERIFY(songNeedingFix(music + u"/elsewhere.mp3"_s));
        QVERIFY(LibraryIndex(paths.library()).scanFolder(music, FolderKind::All));
        const auto settings = librarySettings({music});
        const auto ignore = [](const Progress &) {};
        const std::atomic_bool cancel{false};

        const auto rows = browse(paths, settings, music);
        QCOMPARE(rows.first().value(u"needsFixCount"_s).toUInt(), 2u);
        const auto before = refreshLibrary(paths, settings, false, cancel, {});
        const QVariantMap context{
            {u"view"_s, u"files"_s}, {u"path"_s, rock}, {u"offset"_s, 100u}, {u"limit"_s, 0u}};
        const auto selected = libraryFixSelection(before.tracks, before.playlists, before.folders,
                                                  u"view"_s, {}, context);
        QVERIFY(selected);
        QCOMPARE(selected->size(), 2);
        QCOMPARE(libraryFixSelection(before.tracks, before.playlists, before.folders, u"view"_s, {},
                                     {{u"view"_s, u"files"_s}})
                     ->size(),
                 3);
        uint completed = 0;
        const auto fixed = runLibraryMetadataAction(
            paths, settings, {}, {},
            {.scope = scope,
             .ids = scope == u"items"_s ? QStringList{rock} : QStringList{},
             .context = scope == u"view"_s ? context : QVariantMap{}},
            cancel, [&](const Progress &progress) { completed = progress.done; });
        QVERIFY2(fixed.result.ok(), qPrintable(fixed.result.message));
        QCOMPARE(completed, uint(selected->size()));
        QCOMPARE(browse(paths, settings, music).first().value(u"needsFixCount"_s).toUInt(), 0u);
        // The track outside the folder keeps its problem.
        QVERIFY(browse(paths, settings, music).last().value(u"needsFix"_s).toBool());

        const auto removed = runLibraryFileAction(
            paths, settings, {}, {}, LibraryFileAction::Remove, {rock}, cancel, ignore);
        QVERIFY2(removed.result.ok(), qPrintable(removed.result.message));
        QCOMPARE(indexedPaths(paths), QStringList{music + u"/elsewhere.mp3"_s});
        QCOMPARE(column(browse(paths, settings, music), u"path"_s),
                 (QStringList{rock, music + u"/elsewhere.mp3"_s}));
        // Hidden files stay on disk and come back with Restore.
        QVERIFY(QFileInfo::exists(rock + u"/tagged.mp3"_s));
        const auto restored =
            runLibraryFileAction(paths, settings, {}, {}, LibraryFileAction::Restore,
                                 {rock + u"/tagged.mp3"_s}, cancel, ignore);
        QVERIFY(restored.result.ok());
        QCOMPARE(indexedPaths(paths).size(), 2);
    }

    void trashFolderWithUndo() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        const auto rock = music + u"/Rock"_s;
        QVERIFY(song(rock + u"/a.mp3"_s, u"A"_s));
        QVERIFY(song(rock + u"/1980s/b.mp3"_s, u"B"_s));
        QVERIFY(writeFile(rock + u"/list.m3u8"_s, "a.mp3\n"));
        QVERIFY(writeFile(rock + u"/notes.txt"_s, "kept with the folder"));
        QVERIFY(song(music + u"/keep.mp3"_s, u"Keep"_s));
        QVERIFY(LibraryIndex(paths.library()).scanFolder(music, FolderKind::All));
        const auto settings = librarySettings({music});
        const auto ignore = [](const Progress &) {};
        const std::atomic_bool cancel{false};

        // A library folder itself is not moved to Trash.
        const auto root = runLibraryFileAction(paths, settings, {}, {}, LibraryFileAction::Trash,
                                               {music}, cancel, ignore);
        QVERIFY(!root.result.ok());
        QVERIFY(root.undo.isEmpty());
        QVERIFY(QFileInfo(rock).isDir());
        // A stale confirmation moves nothing.
        const auto stale = runLibraryFileAction(paths, settings, {}, {}, LibraryFileAction::Trash,
                                                {rock}, cancel, ignore, {}, music + u"/Pop"_s);
        QCOMPARE(stale.result.code, u"FileChanged"_s);

        const auto trashed = runLibraryFileAction(paths, settings, {}, {}, LibraryFileAction::Trash,
                                                  {rock}, cancel, ignore, {}, rock);
        QVERIFY2(trashed.result.ok(), qPrintable(trashed.result.message));
        QVERIFY(!trashed.undo.isEmpty());
        QVERIFY(!QFileInfo::exists(rock));
        QCOMPARE(indexedPaths(paths), QStringList{music + u"/keep.mp3"_s});
        const auto trash = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
                           u"/Trash/files/Rock"_s;
        QVERIFY(QFileInfo::exists(trash + u"/1980s/b.mp3"_s));

        const auto undone = runLibraryFileAction(
            paths, settings, {}, {}, LibraryFileAction::UndoTrash, {trashed.undo}, cancel, ignore);
        QVERIFY2(undone.result.ok(), qPrintable(undone.result.message));
        QVERIFY(QFileInfo::exists(rock + u"/1980s/b.mp3"_s));
        QVERIFY(QFileInfo::exists(rock + u"/notes.txt"_s));
        QVERIFY(!QFileInfo::exists(trash));
        QCOMPARE(indexedPaths(paths),
                 (QStringList{music + u"/Rock/1980s/b.mp3"_s, music + u"/Rock/a.mp3"_s,
                              music + u"/keep.mp3"_s}));
        QCOMPARE(column(browse(paths, settings, rock), u"path"_s),
                 (QStringList{rock + u"/1980s"_s, rock + u"/a.mp3"_s, rock + u"/list.m3u8"_s}));
        // The token is used up.
        const auto again = runLibraryFileAction(
            paths, settings, {}, {}, LibraryFileAction::UndoTrash, {trashed.undo}, cancel, ignore);
        QCOMPARE(again.result.code, u"NotFound"_s);
    }

    void undoConflictIsRefusedWithoutOverwriting() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"Music"_s);
        const auto rock = music + u"/Rock"_s;
        QVERIFY(song(rock + u"/a.mp3"_s, u"A"_s));
        QVERIFY(song(music + u"/keep.mp3"_s, u"Keep"_s));
        QVERIFY(LibraryIndex(paths.library()).scanFolder(music, FolderKind::All));
        const auto settings = librarySettings({music});
        const auto ignore = [](const Progress &) {};
        const std::atomic_bool cancel{false};
        const auto trashed = runLibraryFileAction(paths, settings, {}, {}, LibraryFileAction::Trash,
                                                  {rock}, cancel, ignore);
        QVERIFY2(trashed.result.ok(), qPrintable(trashed.result.message));
        QVERIFY(QDir().mkpath(rock));
        QVERIFY(writeFile(rock + u"/new.txt"_s, "made after the move"));

        const auto refused = runLibraryFileAction(
            paths, settings, {}, {}, LibraryFileAction::UndoTrash, {trashed.undo}, cancel, ignore);
        QCOMPARE(refused.result.code, u"RestoreConflict"_s);
        QCOMPARE(QDir(rock).entryList(QDir::Files), QStringList{u"new.txt"_s});
        // Clearing the conflict lets the same token finish.
        QVERIFY(QDir(rock).removeRecursively());
        const auto undone = runLibraryFileAction(
            paths, settings, {}, {}, LibraryFileAction::UndoTrash, {trashed.undo}, cancel, ignore);
        QVERIFY2(undone.result.ok(), qPrintable(undone.result.message));
        QVERIFY(QFileInfo::exists(rock + u"/a.mp3"_s));
        QCOMPARE(indexedPaths(paths).size(), 2);
    }

    void directoryTrashChecksIdentity() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto folder = dir.filePath(u"Folder"_s);
        QVERIFY(QDir().mkpath(folder));
        const auto identity = directoryIdentity(folder);
        QVERIFY(!identity.isEmpty());
        QVERIFY(directoryIdentity(dir.filePath(u"missing"_s)).isEmpty());
        QString trashPath;
        QVERIFY(trashVerifiedDirectory(folder, "0:0", trashPath));
        QVERIFY(QFileInfo(folder).isDir());
        QVERIFY(!trashVerifiedDirectory(folder, identity, trashPath));
        QVERIFY(QDir().mkpath(folder));
        QCOMPARE(restoreVerifiedTrashDirectory(trashPath, folder, identity)->kind,
                 MediaFailure::RestoreConflict);
        QVERIFY(QDir().rmdir(folder));
        QVERIFY(!restoreVerifiedTrashDirectory(trashPath, folder, identity));
        QCOMPARE(directoryIdentity(folder), identity);
    }
};

QTEST_GUILESS_MAIN(LibraryFilesTest)
#include "tst_library_files.moc"
