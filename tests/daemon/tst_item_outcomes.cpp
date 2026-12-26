// SPDX-License-Identifier: GPL-3.0-or-later
#include "presentation.h"
#include "work.h"
#include "../media/ffmpeg_fixture.h"
#include "library/sqlite_store.h"
#include "planner/planner.h"

#include <QScopeGuard>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QtTest>
#include <unistd.h>

using namespace iput::core;
using namespace iput::daemon;
using namespace Qt::StringLiterals;

namespace {
const auto guid = u"000A27000000F00D"_s;

bool writeFile(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool song(const QString &path, const QString &title, int hz) {
    QByteArray error;
    return iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                               u"sine=frequency=%1:duration=0.4"_s.arg(hz), u"-c:a"_s,
                               u"libmp3lame"_s, u"-metadata"_s, u"title="_s + title, path},
                              error);
}

Paths pathsFor(const QTemporaryDir &dir) {
    return {dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
            dir.filePath(u"staging"_s)};
}
} // namespace

class ItemOutcomesTest : public QObject {
    Q_OBJECT

private slots:
    void successiveLibraryEditLinksReuseTheStageCopy() {
        const QTemporaryDir dir;
        const auto paths = pathsFor(dir);
        const auto root = dir.filePath(u"library"_s);
        QVERIFY(QDir().mkpath(root));
        const auto media = QDir(root).filePath(u"Track.mp3"_s);
        QVERIFY(song(media, u"Version one"_s, 300));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(root, FolderKind::Music));
        const auto a = index.items()->first();
        DeviceWork worker(paths, guid);
        DeviceRequest stage{Operation::Stage};
        stage.ids = {a.id};
        const auto initial = worker.run(stage, {}, [](const Progress &) {});
        QVERIFY2(initial.result.ok(), qPrintable(initial.result.message));
        QCOMPARE(initial.tracks.size(), 1);
        const auto stagedId = initial.tracks.first().value(u"id"_s).toString();
        const auto stagedRoot = initial.properties.value(u"StagingPath"_s).toString();
        const auto stagedBytes = readFile(QDir(stagedRoot).filePath(stagedId));
        QVERIFY(!stagedBytes.isEmpty());

        QVERIFY(QFile::remove(media) && song(media, u"Version two"_s, 300));
        const auto b = index.reindexEditedFile(a);
        QVERIFY(b);
        QVERIFY(QFile::remove(media) && song(media, u"Version three"_s, 300));
        const auto c = index.reindexEditedFile(*b);
        QVERIFY(c);
        Settings persisted(paths.deviceState(guid));
        QVERIFY(persisted.load().ok());
        QVERIFY(persisted.value.value(u"LibraryLinks"_s).toObject().contains(a.id));
        stage.ids = {c->id};
        const auto repeated = worker.run(stage, {}, [](const Progress &) {});
        QVERIFY2(repeated.result.ok(), qPrintable(repeated.result.message));
        QCOMPARE(repeated.tracks.size(), 1);
        QCOMPARE(repeated.tracks.first().value(u"id"_s).toString(), stagedId);
        QCOMPARE(readFile(QDir(stagedRoot).filePath(stagedId)), stagedBytes);
        QVERIFY(persisted.load().ok());
        const auto links = persisted.value.value(u"LibraryLinks"_s).toObject();
        QCOMPARE(links.keys(), QStringList{c->id});
        QCOMPARE(links.value(c->id).toObject().value(u"path"_s).toString(), stagedId);
    }

    void failedTrashJournalDoesNotAdvertiseUndo() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto music = dir.filePath(u"library"_s);
        QVERIFY(QDir().mkpath(music));
        const auto media = QDir(music).filePath(u"known.mp3"_s);
        QVERIFY(song(media, u"Known"_s, 300));
        const auto original = readFile(media);
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(music, FolderKind::Music));
        const auto rows = index.items();
        QVERIFY(rows && rows->size() == 1);
        const QJsonObject settings{
            {u"libraryFolders"_s,
             QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}}}}};
        bool fault = false;
        const auto out = runLibraryFileAction(
            paths, settings, {}, {}, LibraryFileAction::Trash, {rows->first().id}, {},
            [](const Progress &) {},
            [&](const QString &) {
                fault = !QFileInfo::exists(media) && writeFile(media, "replacement");
                return Result{u"Failed"_s, u"injected flush failure"_s};
            });
        QVERIFY(fault);
        QVERIFY(!out.result.ok());
        QVERIFY(out.undo.isEmpty());
        QCOMPARE(readFile(media), QByteArray("replacement"));
        const auto trash =
            QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
                 u"/Trash/files"_s);
        const auto names = trash.entryList({u"known*"_s}, QDir::Files);
        QCOMPARE(names.size(), 1);
        const auto retained = trash.filePath(names.first());
        QCOMPARE(readFile(retained), original);
        QVERIFY(out.result.message.contains(retained));
        QVERIFY(!out.result.message.contains(u"injected flush failure"_s));
    }

    void cancelRefreshAndTrashAtBoundaries() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const QDir root(paths.staging);
        StagingFolder stage(root.path());
        QVERIFY(stage.initialize({guid, {}, {}}));
        QVERIFY(root.mkpath(u"Music"_s));
        const QStringList ids{u"Music/One.mp3"_s, u"Music/Two.mp3"_s};
        for (const auto &id : ids)
            QVERIFY(song(root.filePath(id), id, 300));
        QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, root.path()}}).ok());
        DeviceWork worker(paths, guid);
        std::atomic_bool cancel{false};
        QList<uint> ticks;
        const auto refresh = worker.run({Operation::Refresh}, cancel, [&](const Progress &p) {
            if (p.phase == BackgroundPhase::ScanStaging) {
                if (ticks.isEmpty() || ticks.last() != p.done)
                    ticks.append(p.done);
                if (p.done == 1)
                    cancel.store(true);
            }
        });
        QCOMPARE(ticks, QList<uint>({0u, 1u}));
        QCOMPARE(refresh.result.code, u"Cancelled"_s);
        QVERIFY(!refresh.stagingChanged);
        cancel.store(false);
        QString moved;
        DeviceRequest remove{Operation::Unstage};
        remove.ids = ids;
        const auto trash = worker.run(remove, cancel, [&](const Progress &p) {
            if (p.phase == BackgroundPhase::UpdateStaging && !p.current.isEmpty()) {
                moved = p.current;
                QCOMPARE(p.done, 1u);
                cancel.store(true);
            }
        });
        QCOMPARE(trash.result.code, u"Cancelled"_s);
        QVERIFY(trash.result.message.contains(u"moving 1 item"_s));
        QVERIFY(!trash.undo.isEmpty());
        QVERIFY(ids.contains(moved));
        for (const auto &id : ids)
            QCOMPARE(QFileInfo::exists(root.filePath(id)), id != moved);
        cancel.store(false);
        DeviceRequest undo{Operation::Undo};
        undo.argument = trash.undo;
        const auto restored = worker.run(undo, cancel, [](const auto &) {});
        QVERIFY2(restored.result.ok(), qPrintable(restored.result.message));
        for (const auto &id : ids)
            QVERIFY(QFileInfo::exists(root.filePath(id)));
    }

    void trashWithMissingDataHome_data() {
        QTest::addColumn<bool>("blocked");
        QTest::newRow("missing parent") << false;
        QTest::newRow("blocked parent") << true;
    }

    void trashWithMissingDataHome() {
        QFETCH(bool, blocked);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto parent = dir.filePath(u"desktop"_s);
        const auto dataHome = parent + u"/data"_s;
        const auto restoreEnv = qScopeGuard([original = qgetenv("XDG_DATA_HOME")] {
            if (original.isNull())
                qunsetenv("XDG_DATA_HOME");
            else
                qputenv("XDG_DATA_HOME", original);
        });
        QVERIFY(qputenv("XDG_DATA_HOME", QFile::encodeName(dataHome)));
        if (blocked)
            QVERIFY(writeFile(parent, "not a directory"));
        const auto paths = pathsFor(dir);
        const QDir root(paths.staging);
        QVERIFY(StagingFolder(root.path()).initialize({guid, {}, {}}));
        QVERIFY(root.mkpath(u"Music"_s));
        const auto id = u"Music/Track.mp3"_s;
        const auto path = root.filePath(id);
        QVERIFY(song(path, u"Track"_s, 300));
        const auto original = readFile(path);
        QVERIFY(!original.isEmpty());
        QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, root.path()}}).ok());
        QVERIFY(!QFileInfo::exists(dataHome));

        DeviceWork worker(paths, guid);
        std::atomic_bool cancel{false};
        DeviceRequest remove{Operation::Unstage};
        remove.ids = {id};
        const auto trash = worker.run(remove, cancel, [](const auto &) {});
        if (blocked) {
            QCOMPARE(trash.result.code, u"Failed"_s);
            QVERIFY2(trash.result.message.contains(dataHome), qPrintable(trash.result.message));
            QVERIFY(trash.undo.isEmpty());
            QCOMPARE(trash.processedCount, 0u);
            QCOMPARE(readFile(path), original);
            return;
        }
        QVERIFY2(trash.result.ok(), qPrintable(trash.result.message));
        QVERIFY(!trash.undo.isEmpty());
        QVERIFY(!QFileInfo::exists(path));
        QCOMPARE(readFile(QDir(dataHome).filePath(u"Trash/files/Track.mp3"_s)), original);

        DeviceRequest undo{Operation::Undo};
        undo.argument = trash.undo;
        const auto restored = worker.run(undo, cancel, [](const auto &) {});
        QVERIFY2(restored.result.ok(), qPrintable(restored.result.message));
        QCOMPARE(readFile(path), original);
    }

    void cancelLibraryPublication() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const QDir root(dir.filePath(u"music"_s));
        QVERIFY(QDir().mkpath(root.path()));
        QVERIFY(song(root.filePath(u"old.mp3"_s), u"old"_s, 500));
        const QJsonObject settings{
            {u"libraryFolders"_s,
             QJsonArray{QJsonObject{{u"path"_s, root.path()}, {u"kind"_s, u"music"_s}}}}};
        std::atomic_bool cancel{false};
        const auto original = refreshLibrary(paths, settings, true, cancel, [](const auto &) {});
        QVERIFY2(original.result.ok(), qPrintable(original.result.message));
        QVERIFY(original.libraryChanged);
        QCOMPARE(original.tracks.size(), 1);
        QVERIFY(song(root.filePath(u"new.mp3"_s), u"new"_s, 700));
        QList<uint> updates;
        const auto stopped = refreshLibrary(paths, settings, true, cancel, [&](const Progress &p) {
            if (p.phase == BackgroundPhase::UpdateLibrary) {
                QCOMPARE(p.total, 2u);
                updates.append(p.done);
                if (p.done == 1)
                    cancel.store(true);
            }
        });
        QCOMPARE(updates, QList<uint>({0u, 1u}));
        QCOMPARE(stopped.result.code, u"Cancelled"_s);
        QVERIFY(!stopped.libraryChanged);
        QCOMPARE(original.tracks.first().value(u"title"_s).toString(), u"old"_s);
        const auto indexed = LibraryIndex(paths.library()).items();
        QVERIFY(indexed);
        QCOMPARE(indexed->size(), 2);
    }
    void importProgressKeepsCandidateOrder() {
        QList<Progress> events;
        const QStringList titles{u"First"_s, u"Second"_s, u"Third"_s};
        DeviceImportProgress import(uint(titles.size()), 0,
                                    [&](const Progress &progress) { events.append(progress); });
        for (const auto &title : titles)
            import.next(title);
        QCOMPARE(events.size(), titles.size());
        for (qsizetype i = 0; i < events.size(); ++i) {
            QCOMPARE(events[i].phase, BackgroundPhase::ImportDevice);
            QCOMPARE(events[i].done, uint(i));
            QCOMPARE(events[i].total, uint(titles.size()));
            QCOMPARE(events[i].current, titles[i]);
        }
    }
    void importProgressReportsBytesReadOnce() {
        QList<Progress> events;
        DeviceImportProgress import(3, 60,
                                    [&](const Progress &progress) { events.append(progress); });
        import.next(u"Copied"_s, 10);
        import.copied(4);
        import.copied(6);
        import.next(u"Already here"_s, 20); // Adopted: done, but nothing was read.
        import.next(u"Grew"_s, 30);
        import.copied(35); // More than planned never overruns the bar.
        import.finish();
        QVERIFY(events.size() >= 4);
        QCOMPARE(events.first().current, u"Copied"_s);
        QCOMPARE(events.first().totalBytes, 60ULL);
        const auto last = events.last();
        QCOMPARE(last.phase, BackgroundPhase::ImportDevice);
        QCOMPARE(last.done, 3u);
        QCOMPARE(last.total, 3u);
        QCOMPARE(last.bytes, 60ULL);
        QCOMPARE(last.bytesRead, 45ULL);
        QCOMPARE(last.fraction, 1.0);
        QVERIFY(last.current.isEmpty());
        quint64 bytes = 0;
        for (const auto &event : events) {
            QVERIFY(event.bytes >= bytes && event.bytes <= event.totalBytes);
            bytes = event.bytes;
        }
    }
    void classifiesPlaylistEvidence() {
        using enum PlaylistEntryEvidence;
        QCOMPARE(classifyPlaylistEntry(ReadableMember), PlaylistEntryClass::Member);
        QCOMPARE(classifyPlaylistEntry(Unsupported), PlaylistEntryClass::Skipped);
        QCOMPARE(classifyPlaylistEntry(Unreadable), PlaylistEntryClass::Uncertain);
        QCOMPARE(classifyPlaylistEntry(Unavailable), PlaylistEntryClass::Uncertain);
        QCOMPARE(classifyPlaylistEntry(playlistIssueEvidence(PlaylistIssueKind::InvalidText)),
                 PlaylistEntryClass::Uncertain);
        QCOMPARE(classifyPlaylistEntry(playlistIssueEvidence(PlaylistIssueKind::UnsupportedPath)),
                 PlaylistEntryClass::Skipped);
        QVERIFY(validStagePaths({u"/unindexed.mp3"_s}));
        QVERIFY(!validStagePaths({}));
        QVERIFY(!validStagePaths({u"relative.mp3"_s}));
        QVERIFY(!validStagePaths({u"/before\0after"_s}));
    }

    void opensLibraryDatabaseFrom013() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir().mkdir(dir.filePath(u"Music"_s)));
        const auto path = dir.filePath(u"library.db"_s);
        {
            detail::SqliteStore old(path);
            QVERIFY(old.exec(R"sql(
                CREATE TABLE folders (path TEXT PRIMARY KEY, video_kind INTEGER NOT NULL,
                    available INTEGER NOT NULL, volume_root TEXT NOT NULL);
                CREATE TABLE items (folder TEXT NOT NULL REFERENCES folders ON DELETE CASCADE,
                    path TEXT NOT NULL, id TEXT NOT NULL, hash BLOB NOT NULL, kind INTEGER NOT NULL,
                    tags BLOB NOT NULL, duration INTEGER NOT NULL, size INTEGER NOT NULL,
                    PRIMARY KEY(folder, path));
                CREATE TABLE playlists (folder TEXT NOT NULL REFERENCES folders ON DELETE CASCADE,
                    path TEXT NOT NULL, content BLOB NOT NULL, PRIMARY KEY(folder, path));
            )sql"));
            auto insert = old.prepare("INSERT INTO folders VALUES(?, 1, 1, '')");
            QVERIFY(insert && detail::SqliteStore::bind(insert.get(), 1, dir.filePath(u"Music"_s)));
            QCOMPARE(sqlite3_step(insert.get()), SQLITE_DONE);
        }
        const auto opened = LibraryIndex(path).snapshot();
        QVERIFY(opened);
        QCOMPARE(opened->folders.size(), 1);
        QCOMPARE(opened->folders.first().path, dir.filePath(u"Music"_s));
        QVERIFY(opened->folders.first().available);
        QVERIFY(!opened->folders.first().incomplete);
        QVERIFY(opened->outcomes.isEmpty());
    }

    void formatsOutcomes() {
        QCOMPARE(initialImportAccounted(3, 2, 1), true);
        QCOMPARE(initialImportAccounted(3, 1, 1), false);
        ItemOutcomes items;
        items.skip(u"123"_s, u"/music/Bad.mp3"_s, u"Bad title"_s, u"Cannot read"_s, u"Author"_s);
        const auto code = u"ImportSkipped"_s;
        constexpr auto problems = OutcomeDetailDestination::Problems;
        const auto row = outcomeRows(items, code).first();
        QCOMPARE(row.value(u"items"_s).toStringList(), QStringList{u"123"_s});
        QCOMPARE(row.value(u"title"_s).toString(), u"Bad title / Author"_s);
        QCOMPARE(row.value(u"reason"_s).toString(), items.skipped.first().reason);
        QCOMPARE(row.value(u"detail"_s).toString(), u"Bad title / Author: Cannot read"_s);
        QCOMPARE(outcomeResult(items, code, 1, problems).message,
                 u"Skipped 1: Bad title / Author: Cannot read (/music/Bad.mp3)"_s);
        QVERIFY(outcomeResult(items, code, 1, problems).ok());
        QVERIFY(!outcomeResult(items, code, 0, problems).ok());
        QVERIFY(!isBlockingProblem(code));
        QVERIFY(!isBlockingProblem(u"UnreadableStagingItem"_s));
        QVERIFY(!isBlockingProblem(u"StageSkipped"_s));
        items.skip(u"234"_s, u"/music/Other.mp3"_s, {}, u"Bad fingerprint"_s);
        QCOMPARE(outcomeResult(items, code, 1, problems).message, u"2 files skipped"_s);
        const auto prepare = outcomeResult(items, code, 1, problems, u"Imported 1 of 3 tracks"_s);
        QVERIFY(prepare.ok());
        QCOMPARE(prepare.skippedCount, 2u);
        QCOMPARE(prepare.message, u"Imported 1 of 3 tracks. 2 files skipped"_s);
        const auto partial =
            outcomeResult(items, u"StageSkipped"_s, 1, OutcomeDetailDestination::Message);
        QVERIFY(partial.ok());
        QCOMPARE(partial.skippedCount, 2u);
        QCOMPARE(partial.message,
                 u"Skipped 2 items:\nBad title / Author: Cannot read (/music/Bad.mp3)\n"
                 "Other.mp3: Bad fingerprint (/music/Other.mp3)"_s);
    }

    void describesMultipleJobOnlySkips_data() {
        QTest::addColumn<bool>("stage");
        QTest::newRow("Stage") << true;
        QTest::newRow("Save") << false;
    }

    void describesMultipleJobOnlySkips() {
        QFETCH(bool, stage);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        QVERIFY(LibraryIndex(paths.library()).prepare());
        DeviceWork work(paths, guid);
        DeviceRequest request{};
        request.operation = stage ? Operation::Stage : Operation::Save;
        const auto missing = dir.filePath(u"Missing song.mp3"_s);
        request.argument = dir.filePath(u"library"_s);
        request.ids = stage ? QStringList{missing, u"unknown-library-id"_s}
                            : QStringList{u"Music/Missing song.mp3"_s, u"Music/Other.mp3"_s};
        const auto out = work.run(request, {}, [](const auto &) {});
        QCOMPARE(out.result.code, stage ? u"StageSkipped"_s : u"SaveSkipped"_s);
        QCOMPARE(out.result.skippedCount, 2u);
        QVERIFY(out.problems.staging && out.problems.staging->isEmpty());
        QVERIFY(out.problems.jobSkips);
        QCOMPARE(out.problems.jobSkips->code, out.result.code);
        QCOMPARE(out.problems.jobSkips->rows.size(), 2);
        QVERIFY(!out.problems.plan && !out.problems.imports && !out.problems.failure);

        QString expected;
        if (stage) {
            expected = u"Skipped 2 items:\n%1: Item is no longer in the library index (%1)\n"
                       "unknown-library-id: Item is no longer in the library index"_s.arg(missing);
        } else {
            const QDir staging(out.properties.value(u"StagingPath"_s).toString());
            const auto reason = u"Not a regular file inside a staging media folder"_s;
            expected = u"Skipped 2 items:\nMissing song: %1 (%2)\nOther: %1 (%3)"_s.arg(
                reason, staging.filePath(request.ids.first()),
                staging.filePath(request.ids.last()));
        }
        QCOMPARE(out.result.message, expected);
    }

    void scansAroundUnreadableEntries() {
        if (::geteuid() == 0)
            QSKIP("Permission-denied fixture requires a non-root test user");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto library = dir.filePath(u"library"_s);
        const auto folder = library + u"/blocked"_s;
        const auto second = dir.filePath(u"second"_s);
        const auto good = library + u"/Good.mp3"_s;
        const auto hidden = folder + u"/Prior.mp3"_s;
        const auto playlist = library + u"/Prior.m3u8"_s;
        const auto flac = library + u"/Unsupported.flac"_s;
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(QDir().mkpath(second));
        QVERIFY(song(hidden, u"Prior"_s, 600));
        QVERIFY(song(good, u"Good"_s, 700));
        QVERIFY(song(second + u"/Other.mp3"_s, u"Other"_s, 800));
        QVERIFY(writeFile(playlist, "Good.mp3\n"));
        const auto paths = pathsFor(dir);
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(library, FolderKind::All));
        QVERIFY(writeFile(flac, "unsupported"));
        QVERIFY(QFile::setPermissions(folder, QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(playlist, {}));
        const auto restore = qScopeGuard([&] {
            QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            QFile::setPermissions(playlist, QFile::ReadOwner | QFile::WriteOwner);
        });
        const auto setting = [](const QString &path) {
            return QJsonObject{{u"path"_s, path}, {u"kind"_s, u"all"_s}};
        };
        const auto outcome = refreshLibrary(
            paths, {{u"libraryFolders"_s, QJsonArray{setting(library), setting(second)}}}, true, {},
            [](const auto &) {});
        QVERIFY(outcome.result.ok());
        QCOMPARE(outcome.result.skippedCount, 3u);
        QCOMPARE(outcome.librarySkips.skipped.size(), 3);
        const auto snapshot = index.snapshot();
        QVERIFY(snapshot);
        QCOMPARE(snapshot->folders.size(), 2);
        QVERIFY(snapshot->folders.first().incomplete);
        QVERIFY(snapshot->folders.first().available);
        QCOMPARE(snapshot->folders.first().issueCount, 3u);
        QVERIFY(snapshot->folders.last().available);
        QCOMPARE(snapshot->items.size(), 3);
        QVERIFY(snapshot->items.first().available);
        QVERIFY(!snapshot->items.at(1).available);
        QVERIFY(snapshot->items.last().available);
        QCOMPARE(snapshot->playlists.size(), 1);
        QVERIFY(!snapshot->playlists.first().available);

        const auto stagePath = dir.filePath(u"stage"_s);
        StagingFolder stage(stagePath);
        QVERIFY(stage.initialize({guid, {}, {}}));
        QVERIFY(QDir(stagePath).mkpath(u"Music"_s));
        QVERIFY(QDir(stagePath).mkpath(u"Playlists"_s));
        const auto path = u"Music/Bad.mp3"_s;
        const auto list = u"Playlists/Bad.m3u8"_s;
        QVERIFY(QFile::copy(good, QDir(stagePath).filePath(path)));
        QVERIFY(QFile::copy(good, QDir(stagePath).filePath(u"Music/Good.mp3"_s)));
        QVERIFY(writeFile(QDir(stagePath).filePath(list), "../Music/Bad.mp3\n"));
        QVERIFY(QFile::setPermissions(QDir(stagePath).filePath(path), {}));
        QVERIFY(QFile::setPermissions(QDir(stagePath).filePath(list), {}));
        ItemOutcomes staging, playlists;
        const auto scanned = stage.scan(nullptr, {}, &staging);
        QVERIFY(scanned);
        QCOMPARE(staging.skipped.size(), 1);
        QVERIFY(scanned->value(path).uncertain);
        const auto scannedLists = stage.scanPlaylists(nullptr, &playlists);
        QVERIFY(scannedLists && scannedLists->isEmpty());
        QCOMPARE(playlists.skipped.first().id, list);
        QVERIFY(!stage.scanPlaylists(nullptr, &playlists, nullptr, true));
        const auto plan = planSync({{path, {1, "old fingerprint"}}}, *scanned,
                                   {{{1, {u"/music"_s, {}, true}}}, 100000});
        QVERIFY(plan.removes.isEmpty());
        QVERIFY(plan.updates.isEmpty());
        QCOMPARE(plan.adds, QStringList{u"Music/Good.mp3"_s});
    }

    void skipDetailsSurviveCancellation_data() {
        QTest::addColumn<bool>("stage");
        QTest::newRow("Stage") << true;
        QTest::newRow("Save") << false;
    }

    void skipDetailsSurviveCancellation() {
        QFETCH(bool, stage);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto paths = pathsFor(dir);
        const auto folder = dir.filePath(u"library"_s);
        QVERIFY(QDir().mkdir(folder));
        const auto source = folder + u"/Song.mp3"_s;
        QVERIFY(song(source, u"Song"_s, 600));
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(folder, FolderKind::Music));
        const auto items = index.items();
        QVERIFY(items && items->size() == 1);
        const auto missing = stage ? folder + u"/Missing song.mp3"_s : u"Music/Missing song.mp3"_s;
        DeviceWork worker(paths, guid);
        DeviceRequest request{stage ? Operation::Stage : Operation::Save};
        request.argument = folder;
        request.ids = {missing, stage ? items->first().id : u"Music/Another.mp3"_s};
        std::atomic_bool cancel{false};
        const auto out = worker.run(request, cancel, [&](const auto &progress) {
            if (stage || progress.done == 1)
                cancel = true;
        });
        QCOMPARE(out.result.code, u"Cancelled"_s);
        QCOMPARE(out.result.skippedCount, 1u);
        QVERIFY(out.result.message.contains(u"Cancelled"_s));
        QVERIFY(out.result.message.contains(missing));
        QVERIFY(out.problems.jobSkips && out.problems.jobSkips->rows.size() == 1);
        QCOMPARE(out.problems.jobSkips->code, stage ? u"StageSkipped"_s : u"SaveSkipped"_s);
        const auto row = out.problems.jobSkips->rows.first();
        QVERIFY(row.value(u"path"_s).toString().endsWith(missing));
        const auto reason = row.value(u"reason"_s).toString();
        QVERIFY(!reason.isEmpty());
        QVERIFY(out.result.message.contains(reason));
    }

    void stagesIndependentFilesAndPreservesAnExistingPlaylist() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(u"music"_s);
        QVERIFY(QDir().mkpath(source));
        const auto good = source + u"/First.mp3"_s;
        const auto bad = source + u"/Middle.mp3"_s;
        const auto last = source + u"/Last.mp3"_s;
        const auto playlist = source + u"/List.m3u8"_s;
        QVERIFY(song(good, u"First"_s, 600));
        QVERIFY(song(bad, u"Middle"_s, 700));
        QVERIFY(song(last, u"Last"_s, 800));
        QVERIFY(writeFile(playlist, "First.mp3\nMiddle.mp3\nLast.mp3\n"));
        const auto original = readFile(bad);
        const auto paths = pathsFor(dir);
        const LibraryIndex index(paths.library());
        QVERIFY(index.scanFolder(source, FolderKind::Music));
        QVERIFY(writeFile(bad, "stale"));

        Worker writer;
        DeviceWork work(paths, guid, {},
                        [&](const auto &folder, const auto &path, const auto &, QString *error) {
                            std::optional<LibraryItem> item;
                            writer.invoke([&] {
                                item = index.indexFile(folder, path, error);
                                return item.has_value();
                            });
                            return item;
                        });
        DeviceRequest request{};
        request.operation = Operation::Stage;
        request.ids = {playlist};
        const auto stage = [&] { return work.run(request, {}, [](const auto &) {}); };
        const auto first = stage();
        QVERIFY(first.result.ok());
        QCOMPARE(first.result.skippedCount, 1u);
        QVERIFY(first.result.message.contains(u"Middle"_s));
        QVERIFY(!first.problems.plan && !first.problems.imports && !first.problems.failure);
        QVERIFY(first.problems.staging && first.problems.staging->isEmpty());
        QCOMPARE(first.tracks.size(), 2);
        QCOMPARE(first.playlists.size(), 1);
        const auto folder = first.properties.value(u"StagingPath"_s).toString();
        const auto rel = first.playlists.first().value(u"id"_s).toString();
        QVERIFY(!folder.isEmpty() && !rel.isEmpty());
        const auto stagedList = QDir(folder).filePath(rel);
        const auto partial = readFile(stagedList);
        QVERIFY(partial.contains("First") && partial.contains("Last") &&
                !partial.contains("Middle"));

        QVERIFY(writeFile(playlist, "Last.mp3\nMiddle.mp3\nFirst.mp3\n"));
        QVERIFY(writeFile(bad, original));
        QVERIFY(index.scanFolder(source, FolderKind::Music));
        QVERIFY(writeFile(bad, "still stale"));
        const auto again = stage();
        QVERIFY(again.result.ok());
        QCOMPARE(again.result.skippedCount, 1u);
        QCOMPARE(readFile(stagedList), partial);
        QVERIFY(writeFile(bad, original));
        const auto fixed = stage();
        QVERIFY2(fixed.result.ok(), qPrintable(fixed.result.message));
        const auto full = readFile(stagedList);
        const auto lastPosition = full.indexOf("Last");
        const auto middlePosition = full.indexOf("Middle");
        const auto firstPosition = full.indexOf("First");
        QVERIFY(lastPosition >= 0 && middlePosition >= 0 && firstPosition >= 0);
        QVERIFY(lastPosition < middlePosition);
        QVERIFY(middlePosition < firstPosition);

        const auto savedPath = dir.filePath(u"saved"_s);
        QVERIFY(QDir().mkdir(savedPath));
        QVERIFY(index.scanFolder(savedPath, FolderKind::Music));
        const auto firstId = fixed.tracks.first().value(u"id"_s).toString();
        const auto lastId = fixed.tracks.last().value(u"id"_s).toString();
        QVERIFY(!firstId.isEmpty() && !lastId.isEmpty() && firstId != lastId);
        request.operation = Operation::Save;
        request.argument = savedPath;
        request.ids = {firstId, u"Music/Missing middle.mp3"_s, lastId};
        const auto saved = stage();
        QVERIFY2(saved.result.ok(), qPrintable(saved.result.message));
        QCOMPARE(saved.result.skippedCount, 1u);
        QVERIFY(saved.result.message.contains(u"Missing middle.mp3"_s));
        QVERIFY(!saved.problems.plan && !saved.problems.imports && !saved.problems.failure);
        QVERIFY(saved.problems.staging && saved.problems.staging->isEmpty());
        const auto indexed = index.items();
        QVERIFY(indexed);
        QCOMPARE(std::count_if(
                     indexed->cbegin(), indexed->cend(),
                     [&](const auto &row) { return row.folder == savedPath && row.available; }),
                 0);
        QCOMPARE(saved.processedCount, 2);
    }
};

QTEST_GUILESS_MAIN(ItemOutcomesTest)
#include "tst_item_outcomes.moc"
