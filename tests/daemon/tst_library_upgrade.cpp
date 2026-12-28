// SPDX-License-Identifier: GPL-3.0-or-later
#include "iput-dbus-contract.h"
#include "daemon-launch.h"
#include "library/sqlite_store.h"
#include "library/local_scan.h"
#include "media/probe.h"
#include "service.h"
#include "work.h"
#include "../media/ffmpeg_fixture.h"

#include <QFile>
#include <QDBusPendingCallWatcher>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace iput::daemon;
using namespace iput::core;
using iput::core::detail::SqliteStore;

namespace {
QDBusMessage waitForOwnLibrary(const QDBusConnection &server) {
    const auto name = u"library-upgrade-client"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
    const auto close = qScopeGuard([&] { QDBusConnection::disconnectFromBus(name); });
    return iput::test::waitForLibrary(client, server.baseService());
}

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
    void readOnlySnapshotAndPlaylistsBeforeKindMigration();
    void republishesBeforeAutomaticScan();
    void removedRootIssuesStayOutOfLibraryProblems_data();
    void removedRootIssuesStayOutOfLibraryProblems();
    void scanNeitherListsNorProbesStagingRoot();
    void browseRefreshesLivenessWithoutPruning();
};

void LibraryUpgradeTest::readOnlySnapshotAndPlaylistsBeforeKindMigration() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(u"old.db"_s);
    const auto folder = dir.path();
    const auto playlist = dir.filePath(u"List.m3u"_s);
    QFile list(playlist);
    QVERIFY(list.open(QIODevice::WriteOnly));
    QCOMPARE(list.write("Broken.mp3\n"), 11);
    list.close();
    {
        const SqliteStore seed(path);
        QVERIFY(seed.exec(R"sql(
            CREATE TABLE folders(path TEXT PRIMARY KEY, video_kind INTEGER NOT NULL,
                available INTEGER NOT NULL, volume_root TEXT NOT NULL, scan_policy_key TEXT NOT NULL);
            CREATE TABLE items(folder TEXT NOT NULL, path TEXT NOT NULL, id TEXT NOT NULL,
                hash BLOB NOT NULL, kind INTEGER NOT NULL, tags BLOB NOT NULL, duration INTEGER NOT NULL,
                size INTEGER NOT NULL, generation INTEGER NOT NULL, scan_available INTEGER NOT NULL);
            CREATE TABLE playlists(folder TEXT NOT NULL, path TEXT NOT NULL, content BLOB NOT NULL,
                generation INTEGER NOT NULL, scan_available INTEGER NOT NULL);
            CREATE TABLE scan_issues(folder TEXT NOT NULL, path TEXT NOT NULL, reason TEXT NOT NULL,
                uncertain INTEGER NOT NULL, walk INTEGER NOT NULL, unsupported INTEGER NOT NULL,
                generation INTEGER NOT NULL);
        )sql"));
        auto row = seed.prepare("INSERT INTO folders VALUES(?, 1, 1, '', '2:legacy')");
        QVERIFY(row && SqliteStore::bind(row.get(), 1, folder));
        QCOMPARE(sqlite3_step(row.get()), SQLITE_DONE);
        row = seed.prepare("INSERT INTO playlists VALUES(?, ?, ?, 1, 1)");
        QVERIFY(row && SqliteStore::bind(row.get(), 1, folder) &&
                SqliteStore::bind(row.get(), 2, playlist) &&
                SqliteStore::bind(row.get(), 3, QByteArray("Broken.mp3\n")));
        QCOMPARE(sqlite3_step(row.get()), SQLITE_DONE);
        for (const bool unsupported : {false, true}) {
            row = seed.prepare("INSERT INTO scan_issues VALUES(?, ?, 'IPUT-STDERR-MARKER-legacy',"
                               "?, 0, ?, 1)");
            QVERIFY(
                row && SqliteStore::bind(row.get(), 1, folder) &&
                SqliteStore::bind(row.get(), 2,
                                  dir.filePath(unsupported ? u"Old.flac"_s : u"Broken.mp3"_s)) &&
                SqliteStore::bind(row.get(), 3, qint64(!unsupported)) &&
                SqliteStore::bind(row.get(), 4, qint64(unsupported)));
            QCOMPARE(sqlite3_step(row.get()), SQLITE_DONE);
        }
    }
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto original = file.readAll();
    const LibraryIndex index(path, {}, {}, true);
    QString error;
    const auto snapshot = index.snapshot(&error);
    QVERIFY2(snapshot, qPrintable(error));
    QCOMPARE(snapshot->outcomes.skipped.size(), 2);
    QCOMPARE(snapshot->outcomes.skipped.first().reason, u"Could not read this file"_s);
    QCOMPARE(snapshot->outcomes.skipped.last().reason, u"Unsupported audio format"_s);
    QCOMPARE(snapshot->unsupportedPaths, QSet<QString>{dir.filePath(u"Old.flac"_s)});
    const auto playlists = index.playlists(&error);
    QVERIFY2(playlists, qPrintable(error));
    QCOMPARE(playlists->size(), 1);
    QCOMPARE(playlists->first().path, playlist);
    QVERIFY(file.seek(0));
    QCOMPARE(file.readAll(), original); // Neither read migrated or modified the old DB.
}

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
    QSignalSpy jobs(&service, &Service::JobAdded);
    QVERIFY(service.start());
    QCOMPARE(waitForOwnLibrary(bus).type(), QDBusMessage::ReplyMessage);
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
    allowScan.release();
    QTRY_COMPARE(service.ListLibrary(u"songs"_s, {}).size(), 1);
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
            db.prepare("INSERT INTO scan_issues(folder,path,reason,uncertain,walk,unsupported,"
                       "generation) VALUES(?, ?, 'Unsupported format', 0, 0, 1, 0)");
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
    // Model an old writer that left an orphan issue after startup reconciliation. The automatic scan
    // waits: it drops the issue of a file that doesn't exist.
    QSemaphore allowScan;
    Service service(
        paths, bus,
        {.beginSnapshot =
             [&](QString *) {
                 const SqliteStore db(paths.library());
                 if (!db.exec("PRAGMA foreign_keys=OFF"))
                     return false;
                 auto stmt = db.prepare(
                     "INSERT INTO scan_issues(folder,path,reason,uncertain,walk,unsupported,"
                     "generation) VALUES(?, ?, 'Unsupported format', 0, 0, 1, 0)");
                 return stmt && SqliteStore::bind(stmt.get(), 1, old) &&
                        SqliteStore::bind(stmt.get(), 2, staleIssue) &&
                        sqlite3_step(stmt.get()) == SQLITE_DONE;
             },
         .afterEnumeration = [&] { allowScan.acquire(); }});
    const auto unblock = qScopeGuard([&] { allowScan.release(); });
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    QVERIFY(service.start());
    QCOMPARE(waitForOwnLibrary(bus).type(), QDBusMessage::ReplyMessage);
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

void LibraryUpgradeTest::browseRefreshesLivenessWithoutPruning() {
    if (geteuid() == 0)
        QSKIP("Requires an unprivileged test user");
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), temp.filePath(u"staging"_s)};
    const auto music = temp.filePath(u"music"_s);
    const auto track = music + u"/Present.mp3"_s;
    const auto gone = music + u"/Gone.mp3"_s;
    const auto list = music + u"/List.m3u8"_s;
    QVERIFY(QDir().mkdir(music));
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s, track}, error),
        error.constData());
    QVERIFY(QFile::copy(track, gone));
    QFile playlist(list);
    QVERIFY(playlist.open(QIODevice::WriteOnly));
    QCOMPARE(playlist.write("Present.mp3\n"), 12);
    playlist.close();
    QVERIFY(Settings(paths.config + u"/settings.json"_s)
                .save({{u"libraryFolders"_s,
                        QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}}}}})
                .ok());
    const LibraryIndex index(paths.library(), {}, {}, false, {paths.staging});
    QVERIFY(index.scanFolder(music, FolderKind::Music));
    auto bus = QDBusConnection::sessionBus();
    Service service(paths, bus);
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"liveness"_s);
    const auto close = qScopeGuard([] { QDBusConnection::disconnectFromBus(u"liveness"_s); });
    QVERIFY(service.start());
    const auto browse = [&] {
        auto call = QDBusMessage::createMethodCall(
            bus.baseService(), QString::fromLatin1(iput::dbus::Root),
            QString::fromLatin1(iput::dbus::RootInterface), u"BrowseLibrary"_s);
        call << u"songs"_s << QVariantMap{};
        return client.asyncCall(call);
    };
    const auto assertUnavailable = [](const QVariantMap &row, const QString &status) {
        QCOMPARE(row.value(u"sourceStatus"_s).toString(), status);
        QVERIFY(!row.value(u"add"_s).toBool());
        QVERIFY(!row.value(u"canPreview"_s).toBool());
        QVERIFY(!row.contains(u"stageIds"_s));
    };
    const auto songStatuses = [&] {
        QMap<QString, QString> statuses;
        for (const auto &row : service.ListLibrary(u"songs"_s, {}))
            statuses.insert(row.value(u"title"_s).toString(),
                            row.value(u"sourceStatus"_s).toString());
        return statuses;
    };
    const QMap<QString, QString> availableStatuses{{u"Gone"_s, u"available"_s},
                                                   {u"Present"_s, u"available"_s}};
    QTRY_COMPARE(songStatuses(), availableStatuses);
    QVERIFY(QDir().rename(music, music + u"-detached"_s));
    // The first wire browse must trigger the refresh after the rename, not race it.
    QCOMPARE(iput::test::waitForLibrary(client, bus.baseService(), u"songs"_s).type(),
             QDBusMessage::ReplyMessage);
    const QMap<QString, QString> offlineStatuses{{u"Gone"_s, u"offline"_s},
                                                 {u"Present"_s, u"offline"_s}};
    QTRY_COMPARE(songStatuses(), offlineStatuses);
    for (const auto &row : service.ListLibrary(u"songs"_s, {}))
        assertUnavailable(row, u"offline"_s);
    QVERIFY(QDir().rename(music + u"-detached"_s, music));
    QVERIFY(QFile::remove(gone));
    QVERIFY(QFile::remove(list));
    const auto perms = QFile::permissions(track);
    const auto restore = qScopeGuard([&] { QFile::setPermissions(track, perms); });
    QVERIFY(QFile::setPermissions(track, {}));
    QDBusPendingCallWatcher changed(browse());
    QTRY_VERIFY(changed.isFinished());
    QVERIFY(!changed.isError());
    const QMap<QString, QString> changedStatuses{{u"Gone"_s, u"missing"_s},
                                                 {u"Present"_s, u"unreadable"_s}};
    QTRY_COMPARE(songStatuses(), changedStatuses);
    const auto rows = service.ListLibrary(u"songs"_s, {});
    QCOMPARE(rows.size(), 2);
    for (const auto &row : rows) {
        const bool missing = row.value(u"title"_s) == u"Gone"_s;
        assertUnavailable(row, missing ? u"missing"_s : u"unreadable"_s);
        if (missing)
            QCOMPARE(row.value(u"marker"_s).toString(), u"Missing"_s);
        QCOMPARE(row.value(u"path"_s).toString(), missing ? gone : track);
        QVERIFY(!row.value(u"displayPath"_s).toString().isEmpty());
    }
    const auto playlists = service.ListLibrary(u"playlists"_s, {});
    QCOMPARE(playlists.size(), 1);
    assertUnavailable(playlists.first(), u"missing"_s);
    QCOMPARE(playlists.first().value(u"path"_s).toString(), list);
    QVERIFY(QFile::setPermissions(track, perms));
    QVERIFY(service.RescanLibrary() != noObject());
    QTRY_COMPARE(service.ListLibrary(u"songs"_s, {}).size(), 1);
    QTRY_VERIFY(service.ListLibrary(u"playlists"_s, {}).isEmpty());
}

QTEST_GUILESS_MAIN(LibraryUpgradeTest)
#include "tst_library_upgrade.moc"
