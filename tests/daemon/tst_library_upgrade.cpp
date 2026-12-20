// SPDX-License-Identifier: GPL-3.0-or-later
#include "iput-dbus-contract.h"
#include "library/sqlite_store.h"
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

QTEST_GUILESS_MAIN(LibraryUpgradeTest)
#include "tst_library_upgrade.moc"
