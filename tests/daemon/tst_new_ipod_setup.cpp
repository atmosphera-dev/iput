// SPDX-License-Identifier: GPL-3.0-or-later
#include "device-object.h"
#include "device/gpod_database.h"
#include "notice-center.h"
#include "presentation.h"
#include "service.h"

#include <QDBusPendingCallWatcher>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>
#include <sys/sysmacros.h>

namespace iput::daemon {
using namespace Qt::StringLiterals;
using namespace core;

class DeviceQueueTest : public QObject {
    Q_OBJECT
private slots:
    void typedStates() {
        QCOMPARE(databaseStateKey(DeviceDatabaseState::New), u"new"_s);
        QCOMPARE(databaseStateKey(DeviceDatabaseState::DatabaseMissing), u"database-missing"_s);
        QCOMPARE(databaseStateKey(DeviceDatabaseState::DatabaseUnreadable),
                 u"database-unreadable"_s);
        QCOMPARE(databaseStateKey(DeviceDatabaseState::Ok), u"ok"_s);
        QVERIFY(databaseStateResult(DeviceDatabaseState::New).ok());
        QVERIFY(databaseStateResult(DeviceDatabaseState::New).message.isEmpty());
        QVERIFY(databaseStateResult(DeviceDatabaseState::Ok).ok());
        QVERIFY(!databaseStateResult(DeviceDatabaseState::DatabaseMissing).ok());
        QVERIFY(!databaseStateResult(DeviceDatabaseState::DatabaseUnreadable).ok());
        QCOMPARE(deviceStatus(u"new"_s, 0, 0), u"New iPod: finish setup to prepare it"_s);
    }

    void scratchSetupAndFirstSync() {
        const auto mount = qEnvironmentVariable("IPUT_NEW_IPOD_MOUNT");
        const auto node = qEnvironmentVariable("IPUT_NEW_IPOD_LOOP");
        if (mount.isEmpty() || node.isEmpty())
            QSKIP("Dedicated scratch FAT image required");
        QVERIFY(node.startsWith(u"/dev/loop"_s));
        QVERIFY(QFileInfo(mount).fileName() != u"MOCKIPOD"_s);
        QCOMPARE(classifyDeviceDatabase(mount), DeviceDatabaseState::New);
        const auto identity = readDeviceFileIdentity(mount);
        QVERIFY2(identity.error.isEmpty(), qPrintable(identity.error));
        const auto guid = identity.identity.guid;
        struct stat block{}, mounted{};
        QVERIFY(::stat(QFile::encodeName(node).constData(), &block) == 0);
        QVERIFY(::stat(QFile::encodeName(mount).constData(), &mounted) == 0);
        Disk disk;
        disk.guid = guid;
        disk.node = node;
        disk.owner = u"org.freedesktop.UDisks2"_s;
        disk.filesystem = u"/org/freedesktop/UDisks2/block_devices/"_s + QFileInfo(node).fileName();
        disk.block = disk.filesystem;
        disk.seat = u"seat0"_s;
        disk.number = block.st_rdev;
        disk.filesystemNumber = mounted.st_dev;
        disk.sysPath =
            QFileInfo(u"/sys/dev/block/%1:%2"_s.arg(major(block.st_rdev)).arg(minor(block.st_rdev)))
                .canonicalFilePath();
        QFile sequence(QDir(disk.sysPath).filePath(u"diskseq"_s));
        QVERIFY(sequence.open(QIODevice::ReadOnly));
        disk.sequence = sequence.readAll().trimmed().toULongLong();
        disk.identitySource = IdentitySource::DeviceFiles;
        disk.mounts.insert(disk.filesystem, {mount});
        const QTemporaryDir profile;
        QVERIFY(profile.isValid());
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        auto bus = QDBusConnection::sessionBus();
        QVERIFY(bus.isConnected());
        Service service(paths, bus);
        service.m_attached = 1;
        service.m_libraryVersion = 1; // This fixture has a loaded, empty Library.
        service.setProperty("ApiVersion", 1u);
        QVERIFY(service.exportObject());
        QVERIFY(bus.registerService(dbus::Service));
        const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
        auto *created = service.addDevice(guid);
        QVERIFY(created);
        auto &device = *created;
        device.setDiscoveryAvailable(true);
        QList<JobObject *> jobs;
        QList<Result> finished;
        const auto addJob = device.m_callbacks.addJob;
        const auto finishJob = device.m_callbacks.finishJob;
        device.m_callbacks.addJob = [&, addJob](const QString &kind, const QDBusObjectPath &path) {
            auto *job = addJob(kind, path);
            jobs.append(job);
            return job;
        };
        device.m_callbacks.finishJob = [&, finishJob](JobObject *job, const Result &result) {
            finishJob(job, result);
            finished.append(result);
        };
        device.m_disk = disk;
        device.m_live = std::make_shared<std::atomic_bool>(true);
        device.changeState(DeviceEvent::Attach);
        QVERIFY(device.job(Operation::Prepare) != noObject());
        QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty(), 30000);
        QVERIFY2(finished.first().ok(), qPrintable(finished.first().message));
        QVERIFY(finished.first().message.isEmpty());
        QCOMPARE(device.property("State").toString(), u"new"_s);
        QCOMPARE(device.property("StatusText").toString(),
                 databaseStateText(DeviceDatabaseState::New));
        QVERIFY(device.property("Problems").value<Rows>().isEmpty());
        const QStorageInfo storage(mount);
        QCOMPARE(device.property("CapacityBytes").toULongLong(), quint64(storage.bytesTotal()));
        QVERIFY(device.property("CapacityBytes").toULongLong() > 0);
        QCOMPARE(device.property("FreeBytes").toULongLong(), quint64(storage.bytesAvailable()));
        QVERIFY(!device.property("HasInitialBackup").toBool());
        QVERIFY(device.m_readiness.initialBackupSkipped);
        QCOMPARE(jobs.size(), 1); // No initial/connect backup was queued.
        IPut::Client::NoticeCenter notices;
        notices.observeDeviceStates(
            {{device.path().path(),
              device.interfaces().value(QString::fromLatin1(dbus::DeviceInterface))}});
        QCOMPARE(notices.notices().size(), 1);
        QVERIFY(!notices.notices().first().persistent);
        QString revision;
        device.GetSettings(revision);
        QVERIFY(!device.UpdateSettings(revision, uR"({"name":"Scratch new iPod","setupStep":2})"_s)
                     .isEmpty());
        QProcess setup;
        setup.setProcessChannelMode(QProcess::MergedChannels);
        setup.start(QStringLiteral(IPUT_NEW_IPOD_CLI), {u"setup"_s, guid, u"finish"_s});
        QTRY_COMPARE_WITH_TIMEOUT(setup.state(), QProcess::NotRunning, 30000);
        const auto setupOutput = setup.readAll();
        QVERIFY2(setup.exitCode() == 0, setupOutput.constData());
        QVERIFY(!device.property("NeedsSetup").toBool());
        QCOMPARE(device.property("State").toString(), u"ready"_s);
        QCOMPARE(device.property("StatusText").toString(), u"Ready"_s);
        QVERIFY(device.property("CanSync").toBool());
        notices.observeDeviceStates(
            {{device.path().path(),
              device.interfaces().value(QString::fromLatin1(dbus::DeviceInterface))}});
        QVERIFY(notices.notices().isEmpty());
        GpodDatabase database;
        QCOMPARE(database.open(mount), QString{});
        QVERIFY(database.tracks().isEmpty());
        QCOMPARE(database.playlists().first().name, u"Scratch new iPod"_s);
        database.close();
        const auto song =
            QDir(device.property("StagingPath").toString()).filePath(u"Music/First.mp3"_s);
        QVERIFY(QDir().mkpath(QFileInfo(song).absolutePath()));
        QProcess ffmpeg;
        ffmpeg.start(u"ffmpeg"_s,
                     {u"-v"_s, u"error"_s, u"-f"_s, u"lavfi"_s, u"-i"_s,
                      u"sine=frequency=440:duration=1"_s, u"-metadata"_s, u"title=First song"_s,
                      u"-metadata"_s, u"artist=Test performer"_s, song});
        QVERIFY(ffmpeg.waitForFinished(30000));
        QVERIFY2(ffmpeg.exitCode() == 0, ffmpeg.readAllStandardError().constData());
        QVERIFY(device.Sync() != noObject());
        QTRY_VERIFY_WITH_TIMEOUT(finished.size() >= 2, 30000);
        QVERIFY2(finished.at(1).ok(), qPrintable(finished.at(1).message));
        QCOMPARE(database.open(mount), QString{});
        QCOMPARE(database.tracks().size(), 1);
        QVERIFY(database.tracks().first().filePresent);
        QVERIFY(database.tracks().first().sizeBytes > 0);
        database.close();
        QTRY_VERIFY_WITH_TIMEOUT(!device.m_busy,
                                 30000); // Finish the post-sync backup before cleanup.
        qInfo() << "Scratch FAT: setup -> parseable empty database -> first Sync "
                   "of one track";
    }
};
} // namespace iput::daemon
QTEST_GUILESS_MAIN(iput::daemon::DeviceQueueTest)
#include "tst_new_ipod_setup.moc"
