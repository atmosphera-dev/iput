// SPDX-License-Identifier: GPL-3.0-or-later
#include "iput-dbus-contract.h"
#include "library/sqlite_store.h"
#include "library/local_scan.h"
#include "media/probe.h"
#include "service.h"
#include "work.h"
#include "../media/ffmpeg_fixture.h"

#include <QFile>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::daemon;
using namespace iput::core;
using iput::core::detail::SqliteStore;

namespace {
bool seedLegacy(const QString &dbPath, const QString &music, const QString &staging) {
    const SqliteStore db(dbPath);
    if (!db.exec("CREATE TABLE folders(path TEXT PRIMARY KEY, video_kind INTEGER NOT NULL, "
                 "available INTEGER NOT NULL, volume_root TEXT NOT NULL);"
                 "CREATE TABLE items(folder TEXT NOT NULL REFERENCES folders ON DELETE CASCADE, "
                 "path TEXT NOT NULL, id TEXT NOT NULL, hash BLOB NOT NULL, kind INTEGER NOT NULL, "
                 "tags BLOB NOT NULL, duration INTEGER NOT NULL, size INTEGER NOT NULL, "
                 "PRIMARY KEY(folder,path));"))
        return false;
    auto folder = db.prepare("INSERT INTO folders VALUES(?,1,1,'')");
    if (!folder || !SqliteStore::bind(folder.get(), 1, music) ||
        sqlite3_step(folder.get()) != SQLITE_DONE)
        return false;
    for (const auto &path : {music + u"/Original.mp3"_s, staging + u"/Copy.mp3"_s}) {
        auto item = db.prepare("INSERT INTO items VALUES(?,?,?,X'AA',1,?,200,1024)");
        if (!item || !SqliteStore::bind(item.get(), 1, music) ||
            !SqliteStore::bind(item.get(), 2, path) || !SqliteStore::bind(item.get(), 3, path) ||
            !SqliteStore::bind(item.get(), 4, QByteArray(R"({"title":"Original"})")) ||
            sqlite3_step(item.get()) != SQLITE_DONE)
            return false;
    }
    return true;
}
} // namespace

class LibraryUpgradeTest : public QObject {
    Q_OBJECT
private slots:
    void republishesBeforeAutomaticScan();
    void removedRootIssuesStayOutOfLibraryProblems_data();
    void removedRootIssuesStayOutOfLibraryProblems();
    void scanNeitherListsNorProbesStagingRoot();
};

void LibraryUpgradeTest::republishesBeforeAutomaticScan() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto music = temp.filePath(u"Music"_s);
    const auto staging = music + u"/iPut"_s;
    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), staging};
    QVERIFY(QDir().mkpath(paths.data));
    QVERIFY(QDir().mkpath(staging));
    const auto original = music + u"/Original.mp3"_s;
    const auto staged = staging + u"/Copy.mp3"_s;
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s, original}, error),
        error.constData());
    QVERIFY(QFile::copy(original, staged));
    QVERIFY(seedLegacy(paths.library(), music, staging));
    QVERIFY(Settings(paths.config + u"/settings.json"_s)
                .save({{u"libraryFolders"_s,
                        QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}}}}})
                .ok());
    auto bus = QDBusConnection::sessionBus();
    QSemaphore allowScan;
    Service service(paths, bus, {.afterEnumeration = [&] { allowScan.acquire(); }});
    const auto unblock = qScopeGuard([&] { allowScan.release(); });
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    QSignalSpy publications(&service, &Service::LibraryChanged);
    QSignalSpy jobs(&service, &Service::JobAdded);
    QVERIFY(service.start());
    QTRY_COMPARE(jobs.count(), 1);
    const auto legacy = service.ListLibrary(u"songs"_s, {});
    QCOMPARE(legacy.size(), 2);
    for (const auto &row : legacy) {
        QCOMPARE(row.value(u"state"_s).toString(), u"unverified"_s);
        QCOMPARE(row.value(u"reason"_s).toString(), u"Updating library"_s);
        QVERIFY(!row.value(u"add"_s).toBool());
        QVERIFY(!row.value(u"canPreview"_s).toBool());
        QVERIFY(!row.contains(u"stageIds"_s));
    }
    const LibraryIndex index(paths.library(), {}, {}, true, {staging});
    const auto before = index.snapshot();
    QVERIFY(before);
    QVERIFY(!resolveStageSelection(*before, {staged}, true));
    QVERIFY(!resolveStageSelection(*before, {staged}, false));
    const auto count = publications.count();
    allowScan.release();
    QTRY_VERIFY(publications.count() > count);
    const auto rows = service.ListLibrary(u"songs"_s, {});
    QCOMPARE(rows.size(), 1);
    QVERIFY(rows.first().value(u"add"_s).toBool());
    const auto current = index.snapshot();
    QVERIFY(current && current->items.size() == 1);
    QCOMPARE(current->items.front().path, original);
    QCOMPARE(current->folders.front().scanPolicyKey,
             LibraryPolicy({staging}).scanPolicyKey(FolderKind::Music));
    QVERIFY(QFile::exists(staged));
    const LibraryIndex changed(paths.library(), {}, {}, true, {staging, music + u"/Device"_s});
    const auto stale = changed.snapshot();
    QVERIFY(stale && stale->items.size() == 1);
    QVERIFY(stale->items.front().unverified);
    QVERIFY(!resolveStageSelection(*stale, {original}, true));
}

void LibraryUpgradeTest::removedRootIssuesStayOutOfLibraryProblems_data() {
    QTest::addColumn<bool>("publish");
    QTest::newRow("snapshot") << false;
    QTest::newRow("publication") << true;
}

void LibraryUpgradeTest::removedRootIssuesStayOutOfLibraryProblems() {
    QFETCH(bool, publish);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"stage"_s)};
    const auto music = dir.filePath(u"music"_s);
    const auto old = dir.filePath(u"old"_s);
    QVERIFY(QDir().mkpath(music));
    QVERIFY(QDir().mkpath(old));
    const LibraryIndex index(paths.library(), {}, {}, false, {paths.staging});
    QVERIFY(index.scanFolder(music, FolderKind::Music));
    QVERIFY(index.scanFolder(old, FolderKind::Music));
    const auto currentIssue = music + u"/Current.flac"_s;
    const auto staleIssue = old + u"/Stale.flac"_s;
    const auto addIssue = [&](const QString &folder, const QString &path) {
        const SqliteStore db(paths.library());
        auto stmt =
            db.prepare("INSERT INTO scan_issues VALUES(?, ?, 'Unsupported format', 0, 0, 1, 0)");
        return stmt && SqliteStore::bind(stmt.get(), 1, folder) &&
               SqliteStore::bind(stmt.get(), 2, path) && sqlite3_step(stmt.get()) == SQLITE_DONE;
    };
    QVERIFY(addIssue(music, currentIssue));
    const auto settings =
        QJsonObject{{u"libraryFolders"_s,
                     QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}}}}};
    if (!publish) {
        QVERIFY(addIssue(old, staleIssue));
        const LibraryIndex view(paths.library(), {}, {}, true, {paths.staging},
                                configuredLibraryFolders(settings));
        const auto snapshot = view.snapshot();
        QVERIFY(snapshot);
        const bool onlyConfigured = snapshot->outcomes.skipped.size() == 1 &&
                                    snapshot->outcomes.skipped.front().path == currentIssue &&
                                    snapshot->unsupportedPaths == QSet<QString>{currentIssue};
        QVERIFY2(onlyConfigured, "Only the configured folder's issues belong in the snapshot");
        return;
    }
    QVERIFY(Settings(paths.config + u"/settings.json"_s).save(settings).ok());
    auto bus = QDBusConnection::sessionBus();
    // Model an old writer that left an orphan issue after startup reconciliation.
    Service service(
        paths, bus, {.beginSnapshot = [&](QString *) {
            const SqliteStore db(paths.library());
            if (!db.exec("PRAGMA foreign_keys=OFF"))
                return false;
            auto stmt = db.prepare(
                "INSERT INTO scan_issues VALUES(?, ?, 'Unsupported format', 0, 0, 1, 0)");
            return stmt && SqliteStore::bind(stmt.get(), 1, old) &&
                   SqliteStore::bind(stmt.get(), 2, staleIssue) &&
                   sqlite3_step(stmt.get()) == SQLITE_DONE;
        }});
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    QSignalSpy publications(&service, &Service::LibraryChanged);
    QVERIFY(service.start());
    QTRY_VERIFY(!publications.isEmpty());
    const auto root = service.interfaces().value(QString::fromLatin1(iput::dbus::RootInterface));
    const auto problems = root.value(u"LibraryProblems"_s).value<Rows>();
    QCOMPARE(problems.size(), 1);
    QCOMPARE(problems.first().value(u"items"_s).toStringList(), QStringList{currentIssue});
}

void LibraryUpgradeTest::scanNeitherListsNorProbesStagingRoot() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto library = dir.filePath(u"library"_s);
    const auto player = library + u"/Player"_s;
    const auto nested = player + u"/Nested"_s;
    const auto track = library + u"/Original.mp3"_s;
    QVERIFY(QDir().mkpath(nested));
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s, track}, error),
        error.constData());
    QVERIFY(QFile::copy(track, nested + u"/Clone.mp3"_s));
    ItemOutcomes walkIssues;
    QSet<QString> listed;
    QCOMPARE(iput::core::detail::scanLocalPaths(library, walkIssues, listed, FolderKind::Music,
                                                LibraryPolicy({player})),
             QStringList{track});
    QCOMPARE(listed, QSet<QString>{library});
    QVERIFY(walkIssues.isEmpty());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      player};
    const auto settings =
        QJsonObject{{u"libraryFolders"_s,
                     QJsonArray{QJsonObject{{u"path"_s, library}, {u"kind"_s, u"music"_s}}}}};
    QStringList probed;
    const auto scanned = refreshLibrary(paths, settings, true, {}, [](const auto &) {}, {},
                                        {.probe =
                                             [&](const QString &path) {
                                                 probed.append(path);
                                                 return runProbe(path);
                                             }},
                                        {player});
    QVERIFY2(scanned.result.ok(), qPrintable(scanned.result.message));
    QCOMPARE(probed, QStringList{track});
    QCOMPARE(scanned.tracks.size(), 1);
}

QTEST_GUILESS_MAIN(LibraryUpgradeTest)
#include "tst_library_upgrade.moc"
