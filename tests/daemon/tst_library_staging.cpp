// SPDX-License-Identifier: GPL-3.0-or-later
#include "iput-dbus-contract.h"
#include "daemon-launch.h"
#include "device-object.h"
#include "job-object.h"
#include "library/sqlite_store.h"
#include "service.h"
#include "../media/ffmpeg_fixture.h"

#include <QDBusPendingCallWatcher>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace iput::core;
using namespace iput::daemon;

class LibraryStagingTest : public QObject {
    Q_OBJECT
private slots:
    void rejectsUnavailableSourcesOverDBus_data();
    void rejectsUnavailableSourcesOverDBus();
};

void LibraryStagingTest::rejectsUnavailableSourcesOverDBus_data() {
    QTest::addColumn<QString>("status");
    for (const auto *label : {"unverified", "missing", "offline", "unreadable"})
        QTest::newRow(label) << QString::fromLatin1(label);
}

void LibraryStagingTest::rejectsUnavailableSourcesOverDBus() {
    QFETCH(QString, status);
    if (status == u"unreadable" && geteuid() == 0)
        QSKIP("Requires an unprivileged test user");
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto music = dir.filePath(u"music"_s);
    const auto lists = dir.filePath(u"lists"_s);
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"stage"_s)};
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(QDir().mkpath(music));
    QVERIFY(QDir().mkpath(lists));
    QVERIFY(StagingFolder(paths.staging).initialize({guid, {}, {}}));
    QVERIFY(Settings(paths.deviceSettings(guid)).save({{u"name"_s, u"Library Test"_s}}).ok());
    QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, paths.staging}}).ok());
    const auto track = music + u"/Member.mp3"_s;
    const auto playlist = music + u"/Unavailable.m3u8"_s;
    const auto livePlaylist = lists + u"/UnavailableMember.m3u8"_s;
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s, track}, error),
        error.constData());
    for (const auto &path : {playlist, livePlaylist}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto line = QFile::encodeName(track) + '\n';
        QCOMPARE(file.write(line), line.size());
    }
    const QJsonArray folders{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}},
                             QJsonObject{{u"path"_s, lists}, {u"kind"_s, u"music"_s}}};
    const QJsonObject settings{{u"libraryFolders"_s, folders}};
    QVERIFY(Settings(paths.config + u"/settings.json"_s).save(settings).ok());
    const LibraryIndex index(paths.library(), {}, {}, false, {paths.staging},
                             configuredLibraryFolders(settings));
    QVERIFY(index.scanFolder(music, FolderKind::Music));
    QVERIFY(index.scanFolder(lists, FolderKind::Music));
    const auto original = index.snapshot();
    QVERIFY(original && original->items.size() == 1);
    const auto id = original->items.first().id;
    if (status == u"unverified") {
        const detail::SqliteStore db(paths.library());
        auto stmt = db.prepare("UPDATE folders SET scan_policy_key='' WHERE path=?");
        QVERIFY(stmt && detail::SqliteStore::bind(stmt.get(), 1, music));
        QCOMPARE(sqlite3_step(stmt.get()), SQLITE_DONE);
    } else if (status == u"missing") {
        QVERIFY(QFile::remove(track));
        QVERIFY(QFile::remove(playlist));
    } else if (status == u"offline") {
        QVERIFY(QDir().rename(music, music + u"-detached"_s));
    } else {
        QVERIFY(QFile::setPermissions(track, {}));
        QVERIFY(QFile::setPermissions(playlist, {}));
    }
    const auto snapshot = index.snapshot();
    QVERIFY(snapshot && snapshot->items.size() == 1 && snapshot->playlists.size() == 2);
    const auto expected = status == u"unverified" ? SourceStatus::Available
                          : status == u"missing"  ? SourceStatus::Missing
                          : status == u"offline"  ? SourceStatus::Offline
                                                  : SourceStatus::Unreadable;
    QVERIFY(!snapshot->items.first().available);
    QCOMPARE(snapshot->items.first().unverified, status == u"unverified");
    QCOMPARE(snapshot->items.first().sourceStatus, expected);
    for (const auto &list : snapshot->playlists) {
        QCOMPARE(list.available, list.path == livePlaylist);
        QCOMPARE(list.unverified, list.path == playlist && status == u"unverified");
        QCOMPARE(list.sourceStatus, list.path == playlist ? expected : SourceStatus::Available);
        QCOMPARE(list.content.entries.size(), 1);
        QCOMPARE(list.content.entries.first().localPath, track);
    }

    auto bus = QDBusConnection::sessionBus();
    const auto client =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"staging-test"_s);
    const auto close = qScopeGuard([] { QDBusConnection::disconnectFromBus(u"staging-test"_s); });
    QSemaphore scan;
    Service service(paths, bus, {.afterEnumeration = [&] { scan.acquire(); }});
    const auto release = qScopeGuard([&] { scan.release(); });
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    QVERIFY(service.start());
    const auto device = QString::fromLatin1(iput::dbus::Devices) + guid;
    auto *object = qobject_cast<DeviceObject *>(bus.objectRegisteredAt(device));
    QVERIFY(object);
    QCOMPARE(iput::test::waitForLibrary(client, bus.baseService()).type(),
             QDBusMessage::ReplyMessage);
    QCOMPARE(iput::test::waitForStaging(client, bus.baseService(), device).type(),
             QDBusMessage::ReplyMessage);
    QTRY_COMPARE(object->property("ActiveJob").value<QDBusObjectPath>(), noObject());
    for (const auto &request :
         {std::pair{u"Stage"_s, id}, std::pair{u"Stage"_s, playlist},
          std::pair{u"StagePaths"_s, track}, std::pair{u"StagePaths"_s, playlist},
          std::pair{u"Stage"_s, livePlaylist}}) {
        auto call = QDBusMessage::createMethodCall(bus.baseService(), device,
                                                   QString::fromLatin1(iput::dbus::DeviceInterface),
                                                   request.first);
        call << QStringList{request.second};
        QDBusPendingCallWatcher reply(client.asyncCall(call));
        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
        const auto path = qvariant_cast<QDBusObjectPath>(reply.reply().arguments().first()).path();
        auto *job = qobject_cast<JobObject *>(bus.objectRegisteredAt(path));
        QVERIFY(job);
        QTRY_VERIFY(!job->running());
        const auto message = job->property("Message").toString();
        QCOMPARE(job->property("State").toString(), u"failed"_s);
        QCOMPARE(job->property("ErrorCode").toString(), u"StageSkipped"_s);
        QVERIFY2(message.contains(u"available") || message.contains(u"no longer in the library"),
                 qPrintable(message));
        // Its skipped files are Problems rows that name this job.
        qsizetype tagged = 0;
        for (const auto &row : object->property("Problems").value<Rows>()) {
            if (row.value(u"code"_s) != u"StageSkipped"_s)
                continue;
            QCOMPARE(row.value(u"job"_s).toString(), path);
            ++tagged;
        }
        QCOMPARE(tagged, qsizetype(job->property("SkippedCount").toUInt()));
    }
    QVERIFY(QDir(paths.staging + u"/Playlists"_s).entryList(QDir::Files).isEmpty());
}

QTEST_GUILESS_MAIN(LibraryStagingTest)
#include "tst_library_staging.moc"
