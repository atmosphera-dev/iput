// SPDX-License-Identifier: GPL-3.0-or-later
#include "device-object.h"
#include "device/gpod_database.h"
#include "media/conversion_cache.h"
#include "notice-center.h"
#include "service-connection.h"
#include "presentation.h"
#include "service.h"

#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QPointer>
#include <QScopeGuard>
#include <QSemaphore>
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

    void managedRetirementResetsOneTimer() {
        auto bus = QDBusConnection::sessionBus();
        ManagedRoot root(bus);
        QPointer<JobObject> object = new JobObject(bus, 424, u"scan"_s, noObject(), [] {}, &root);
        QVERIFY(object->exportObject());
        root.addManaged(object);
        const auto path = object->path();
        QSignalSpy removed(&root, &ManagedRoot::InterfacesRemoved);
        int superseded = 0, final = 0;
        root.retireManaged(object, 0, [&] { ++superseded; });
        root.retireManaged(object, jobRetentionMs, [&] { ++final; });
        QCoreApplication::processEvents();
        QVERIFY(object);
        QCOMPARE(superseded, 0);
        QCOMPARE(final, 0);
        root.retireManaged(object, 0, [&] { ++final; });
        QTRY_VERIFY(!object);
        QCOMPARE(final, 1);
        QCOMPARE(superseded, 0);
        QCOMPARE(removed.size(), 1);
        QVERIFY(!root.GetManagedObjects().contains(path));
        auto request = QDBusMessage::createMethodCall(
            bus.baseService(), path.path(), u"org.freedesktop.DBus.Properties"_s, u"GetAll"_s);
        request << QString::fromLatin1(dbus::JobInterface);
        QDBusPendingCallWatcher pending(bus.asyncCall(request));
        QTRY_VERIFY(pending.isFinished());
        const QDBusPendingReply<QVariantMap> reply(pending);
        QVERIFY(reply.isError());
        QVERIFY(IPut::Client::isMissingJobReply(reply.error().name(), false));
        QCoreApplication::processEvents();
        QCOMPARE(final, 1);
        QCOMPARE(removed.size(), 1);
    }

    void jobLifetime() {
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        auto bus = QDBusConnection::sessionBus();
        Service service(paths, bus);
        QVERIFY(service.exportObject());
        QVERIFY(bus.registerService(dbus::Service));
        const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
        const auto guid = u"000A27000000F00D"_s;
        auto *device = service.addDevice(guid);
        QVERIFY(device);
        QPointer<JobObject> job = service.addJob(u"setup"_s, device->path());
        QVERIFY(job);
        QCOMPARE(job->parent(), &service);
        QSignalSpy acknowledged(job, &JobObject::resultAcknowledged);
        job->start();
        job->AcknowledgeResult(); // A running job cannot be acknowledged.
        QCOMPARE(acknowledged.size(), 0);
        service.removeDevice(guid, 0);
        QVERIFY(service.addDevice(guid));
        service.finishJob(job, {});
        QCoreApplication::processEvents();
        QVERIFY(job); // Device retirement preserves the terminal result's read window.
        QCOMPARE(acknowledged.size(), 0);
        auto request =
            QDBusMessage::createMethodCall(bus.baseService(), job->path().path(),
                                           u"org.freedesktop.DBus.Properties"_s, u"GetAll"_s);
        request << QString::fromLatin1(dbus::JobInterface);
        QDBusPendingCallWatcher read(bus.asyncCall(request));
        QTRY_VERIFY(read.isFinished());
        const QDBusPendingReply<QVariantMap> result(read);
        QVERIFY(!result.isError());
        QCOMPARE(result.value().value("State").toString(), u"done"_s);
        QVERIFY(result.value().value("ErrorCode").toString().isEmpty());
        service.m_jobRetentionMs = 0;
        job->AcknowledgeResult();
        job->AcknowledgeResult();
        QCOMPARE(acknowledged.size(), 1);
        QTRY_VERIFY(!job);
        QVERIFY(service.m_jobs.isEmpty());
    }

    void terminalReclamation_data() {
        QTest::addColumn<QString>("reader");
        QTest::newRow("no-ack") << u"absent"_s;
        QTest::newRow("ack") << u"ack"_s;
        QTest::newRow("client-exit") << u"exited"_s;
    }

    void terminalReclamation() {
        QFETCH(QString, reader);
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        auto bus = QDBusConnection::sessionBus();
        Service service(paths, bus);
        service.m_attached = 1;
        service.m_jobRetentionMs = 0;
        service.setProperty("ApiVersion", 1u);
        service.publishSummary();
        QVERIFY(service.exportObject());
        QVERIFY(bus.registerService(dbus::Service));
        const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
        std::unique_ptr<IPut::Client::ServiceConnection> client;
        if (reader == u"exited") {
            client = std::make_unique<IPut::Client::ServiceConnection>();
            client->start();
            QTRY_VERIFY(client->ready());
        }
        QPointer<JobObject> job = service.addJob(u"scan"_s, noObject());
        QVERIFY(job);
        const auto path = job->path();
        job->start();
        if (client) {
            QTRY_VERIFY(client->snapshot().jobs.contains(path.path()));
            client.reset(); // No terminal result reader remains to acknowledge this job.
        }
        QSignalSpy finished(job, &JobObject::Finished);
        QSignalSpy acknowledged(job, &JobObject::resultAcknowledged);
        QSignalSpy removed(&service, &ManagedRoot::InterfacesRemoved);
        service.finishJob(job, {});
        QCOMPARE(finished.size(), 1);
        QCOMPARE(job->property("State").toString(), u"done"_s);
        if (reader == u"ack") {
            job->AcknowledgeResult();
            job->AcknowledgeResult();
            QCOMPARE(acknowledged.size(), 1);
        }
        QTRY_VERIFY(!job);
        QCOMPARE(removed.size(), 1);
        QCOMPARE(removed.first().first().value<QDBusObjectPath>(), path);
        QVERIFY(service.m_jobs.isEmpty());
        QVERIFY(!service.GetManagedObjects().contains(path));
        QCoreApplication::processEvents();
        QCOMPARE(removed.size(), 1);
    }

    void acknowledgementExtendsOnlyOnce() {
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        Service service(paths, QDBusConnection::sessionBus());
        service.m_attached = 1;
        service.m_jobRetentionMs = 0;
        QPointer<JobObject> job = service.addJob(u"scan"_s, noObject());
        QVERIFY(job);
        QSignalSpy acknowledged(job, &JobObject::resultAcknowledged);
        job->start();
        service.finishJob(job, {});
        QCOMPARE(job->property("State").toString(), u"done"_s);
        service.m_jobRetentionMs = jobRetentionMs;
        job->AcknowledgeResult(); // Replace the already-scheduled zero-window expiry.
        QCoreApplication::processEvents();
        QVERIFY(job);
        service.m_jobRetentionMs = 0;
        job->AcknowledgeResult(); // Must not shorten or extend the window a second time.
        QCoreApplication::processEvents();
        QVERIFY(job);
        QCOMPARE(acknowledged.size(), 1);
    }

    void cachedResultSurvivesReclamationAndOwnerLoss() {
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        auto bus = QDBusConnection::sessionBus();
        Service service(paths, bus);
        service.m_attached = 1;
        service.m_jobRetentionMs = 0;
        service.setProperty("ApiVersion", 1u);
        service.publishSummary();
        QVERIFY(service.exportObject());
        QVERIFY(bus.registerService(dbus::Service));
        const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
        IPut::Client::ServiceConnection client;
        QSignalSpy outcomes(&client, &IPut::Client::ServiceConnection::operationFinished);
        client.start();
        QTRY_VERIFY(client.ready());
        const auto owner = client.owner();
        QPointer<JobObject> job = service.addJob(u"scan"_s, noObject());
        QVERIFY(job);
        const auto path = job->path().path();
        job->start();
        QTRY_VERIFY(client.snapshot().jobs.contains(path));
        service.finishJob(job, {{}, u"Actual success"_s});
        QTRY_VERIFY(!job);
        QTRY_COMPARE(client.jobResult(path, owner).state, u"done"_s);
        QCOMPARE(client.jobResult(path, owner).message, u"Actual success"_s);
        QVERIFY(bus.unregisterService(dbus::Service));
        QTRY_VERIFY(client.owner().isEmpty());
        QCOMPARE(client.jobResult(path, owner).state, u"done"_s);
        QCOMPARE(client.jobResult(path, owner).message, u"Actual success"_s);
        QCOMPARE(outcomes.size(), 1);
    }

    void runningJobSurvivesDeviceReplacement() {
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        Service service(paths, QDBusConnection::sessionBus());
        const auto guid = u"000A27000000F00D"_s;
        QPointer<DeviceObject> device = service.addDevice(guid);
        QVERIFY(device);
        QSemaphore started, release;
        device->m_callbacks.runWork = [&](const auto &, const auto &, const auto &) {
            started.release();
            release.acquire();
            return WorkResult{};
        };
        const auto unblock = qScopeGuard([&] { release.release(); });
        const auto path = device->job(Operation::Refresh);
        QVERIFY(path != noObject());
        QTRY_VERIFY(started.available() != 0);
        QPointer<JobObject> job = service.m_jobs.value(path.path());
        QVERIFY(job);
        service.removeDevice(guid, 0);
        QVERIFY(service.addDevice(guid));
        release.release();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTRY_VERIFY(!device);
        QVERIFY(job);
        QCOMPARE(job->property("State").toString(), u"done"_s);
        QVERIFY(job->property("ErrorCode").toString().isEmpty());
    }

    void setupAdvancesQueue_data() {
        QTest::addColumn<bool>("eject");
        QTest::newRow("metadata-after-setup") << false;
        QTest::newRow("eject-cancels-queued-metadata") << true;
    }

    void setupAdvancesQueue() {
        QFETCH(bool, eject);
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        Service service(paths, QDBusConnection::sessionBus());
        service.m_attached = 1;
        auto *device = service.addDevice(u"000A27000000F00D"_s);
        QVERIFY(device);
        device->setDiscoveryAvailable(true);
        device->m_live = std::make_shared<std::atomic_bool>(true);
        device->m_state = DeviceState::Ready;
        device->m_databaseState = DeviceDatabaseState::New;
        device->m_readiness.mountedIdentity = true;
        const auto entered = std::make_shared<QSemaphore>();
        const auto release = std::make_shared<QSemaphore>();
        const auto cleanups = std::make_shared<std::atomic_int>(0);
        const auto ejects = std::make_shared<std::atomic_int>(0);
        device->m_callbacks.runWork = [entered, release, cleanups,
                                       ejects](const DeviceRequest &request, const auto &,
                                               const auto &) {
            WorkResult out;
            if (request.operation == Operation::FinishSetup) {
                entered->release();
                release->acquire();
                out.databaseState = DeviceDatabaseState::Ok;
                out.databaseReadable = true;
                out.importComplete = true;
            } else if (request.operation == Operation::CleanUp) {
                ++*cleanups;
            } else if (request.operation == Operation::Eject) {
                ++*ejects;
                out.ejectOutcome = EjectOutcome::PoweredOff;
            }
            return out;
        };
        const auto unblock = qScopeGuard([release] { release->release(); });
        QString revision;
        device->GetSettings(revision);
        device->UpdateSettings(revision, uR"({"name":"Queue Test","setupCompleted":true})"_s);
        QTRY_VERIFY(entered->available() != 0);
        QPointer<JobObject> setup = device->m_job;
        QVERIFY(setup);
        const auto path = device->CleanUp(u"all"_s, {});
        QVERIFY(path != noObject());
        QPointer<JobObject> metadata = service.m_jobs.value(path.path());
        QVERIFY(metadata);
        QCOMPARE(metadata->property("State").toString(), u"queued"_s);
        QPointer<JobObject> ejectJob;
        if (eject) {
            const auto path = device->Eject();
            QVERIFY(path != noObject());
            ejectJob = service.m_jobs.value(path.path());
            QVERIFY(ejectJob);
        }
        release->release();
        QTRY_COMPARE(metadata->property("State").toString(), eject ? u"cancelled"_s : u"done"_s);
        QCOMPARE(cleanups->load(), eject ? 0 : 1);
        QCOMPARE(setup->property("State").toString(), u"done"_s);
        if (eject) {
            QTRY_COMPARE(ejectJob->property("State").toString(), u"done"_s);
            QCOMPARE(ejects->load(), 1);
        }
        QTRY_VERIFY(!device->m_busy);
        QVERIFY(device->m_queue.isEmpty());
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
        IPut::Client::ServiceConnection client;
        QSignalSpy outcomes(&client, &IPut::Client::ServiceConnection::operationFinished);
        client.start();
        QTRY_VERIFY(client.ready());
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
        QTRY_COMPARE(outcomes.size(), 1);
        QCOMPARE(outcomes.first()[1].value<IPut::Client::OperationOutcome>().state, u"done"_s);
        IPut::Client::NoticeCenter notices;
        notices.observeDeviceStates(
            {{device.path().path(),
              device.interfaces().value(QString::fromLatin1(dbus::DeviceInterface))}});
        QCOMPARE(notices.notices().size(), 1);
        QVERIFY(!notices.notices().first().persistent);
        connect(&client, &IPut::Client::ServiceConnection::operationFinished, &notices,
                [&](quint64, const IPut::Client::OperationOutcome &outcome, const QString &owner) {
                    notices.collect(outcome, {u"Set up iPod"_s, device.path().path(), u"setup"_s},
                                    owner);
                });
        QSignalSpy removed(&service, &Service::DeviceRemoved);
        QSignalSpy added(&service, &Service::DeviceAdded);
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
        QTRY_COMPARE(outcomes.size(), 2);
        const auto setupResult = outcomes.last()[1].value<IPut::Client::OperationOutcome>();
        QCOMPARE(setupResult.state, u"done"_s);
        QCOMPARE(setupResult.jobKind, u"setup"_s);
        QCOMPARE(setupResult.devicePath, device.path().path());
        QCOMPARE(setupResult.deviceName, u"Scratch new iPod"_s);
        QVERIFY(setupResult.errorCode.isEmpty());
        QVERIFY(!setupResult.jobPath.isEmpty());
        service.updateInventory({disk});
        QCOMPARE(service.m_devices.value(guid), &device);
        QCOMPARE(removed.size(), 0);
        QCOMPARE(added.size(), 0);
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
        const auto second =
            QDir(device.property("StagingPath").toString()).filePath(u"Music/Second.mp3"_s);
        ffmpeg.start(u"ffmpeg"_s,
                     {u"-v"_s, u"error"_s, u"-f"_s, u"lavfi"_s, u"-i"_s,
                      u"sine=frequency=880:duration=1"_s, u"-metadata"_s, u"title=Second song"_s,
                      u"-metadata"_s, u"artist=Test performer"_s, second});
        QVERIFY(ffmpeg.waitForFinished(30000));
        QVERIFY2(ffmpeg.exitCode() == 0, ffmpeg.readAllStandardError().constData());
        QByteArray cliOutput;
        const auto playlistCli = [&](const QStringList &arguments) {
            QProcess process;
            process.setProcessChannelMode(QProcess::MergedChannels);
            process.start(QStringLiteral(IPUT_NEW_IPOD_CLI), arguments);
            QTRY_COMPARE_WITH_TIMEOUT(process.state(), QProcess::NotRunning, 30000);
            cliOutput = process.readAll();
            QVERIFY2(process.exitCode() == 0, cliOutput.constData());
        };
        playlistCli({u"playlist"_s, u"create"_s, guid, u"First mix"_s, u"song:Music/First.mp3"_s,
                     u"song:Music/Second.mp3"_s, u"song:Music/First.mp3"_s});
        const auto beforeFirstSync = finished.size();
        QVERIFY(device.Sync() != noObject());
        QTRY_VERIFY_WITH_TIMEOUT(finished.size() > beforeFirstSync, 30000);
        QVERIFY2(finished.at(beforeFirstSync).ok(),
                 qPrintable(finished.at(beforeFirstSync).message));
        QCOMPARE(database.open(mount), QString{});
        QCOMPARE(database.tracks().size(), 2);
        QVERIFY(database.tracks().first().filePresent);
        QVERIFY(database.tracks().first().sizeBytes > 0);
        QMap<QString, quint64> ids;
        QMap<quint64, QByteArray> hashes;
        for (const auto &track : database.tracks()) {
            QVERIFY(track.filePresent);
            ids.insert(track.tags.title, track.dbid);
            const auto hash = sha256File(track.mediaPath);
            QCOMPARE(hash.size(), 32);
            hashes.insert(track.dbid, hash);
        }
        const auto firstId = ids.value(u"First song"_s), secondId = ids.value(u"Second song"_s);
        QVERIFY(firstId && secondId && firstId != secondId);
        const auto managed = [](const QList<DatabasePlaylist> &lists) {
            QList<DatabasePlaylist> result;
            for (const auto &list : lists) {
                if (!list.master && !list.special)
                    result.append(list);
            }
            return result;
        };
        auto lists = managed(database.playlists());
        QCOMPARE(lists.size(), 1);
        QCOMPARE(lists.first().name, u"First mix"_s);
        QCOMPARE(lists.first().trackIds, (QList<quint64>{firstId, secondId, firstId}));
        database.close();
        QTRY_VERIFY_WITH_TIMEOUT(!device.m_busy,
                                 30000); // Finish the post-sync backup before cleanup.
        playlistCli({u"playlist"_s, u"move"_s, guid, u"First mix"_s, u"2"_s, u"1"_s});
        const auto syncAndCheckMedia = [&] {
            const auto before = finished.size();
            QVERIFY(device.Sync() != noObject());
            QTRY_VERIFY_WITH_TIMEOUT(finished.size() > before, 30000);
            QVERIFY2(finished.at(before).ok(), qPrintable(finished.at(before).message));
            QTRY_VERIFY_WITH_TIMEOUT(!device.m_busy, 30000);
            QCOMPARE(database.open(mount), QString{});
            QCOMPARE(database.tracks().size(), 2);
            for (const auto &track : database.tracks()) {
                QVERIFY(hashes.contains(track.dbid));
                QCOMPARE(sha256File(track.mediaPath), hashes.value(track.dbid));
            }
        };
        syncAndCheckMedia();
        lists = managed(database.playlists());
        QCOMPARE(lists.size(), 1);
        QCOMPARE(lists.first().name, u"First mix"_s);
        QCOMPARE(lists.first().trackIds, (QList<quint64>{secondId, firstId, firstId}));
        database.close();
        playlistCli({u"playlist"_s, u"rename"_s, guid, u"First mix"_s, u"Renamed 日本語"_s});
        syncAndCheckMedia();
        lists = managed(database.playlists());
        QCOMPARE(lists.size(), 1);
        QCOMPARE(lists.first().name, u"Renamed 日本語"_s);
        QCOMPARE(lists.first().trackIds, (QList<quint64>{secondId, firstId, firstId}));
        database.close();
        playlistCli({u"playlist"_s, u"delete"_s, guid, u"Renamed 日本語"_s});
        QVERIFY(cliOutput.contains("undo-token\t"));
        syncAndCheckMedia();
        QVERIFY(managed(database.playlists()).isEmpty());
        database.close();
        qInfo() << "Scratch FAT: first Sync [first,second,first], membership-only Sync "
                   "[second,first,first], rename-only Sync, delete+Sync no list; both media IDs "
                   "and bytes unchanged";
    }
};
} // namespace iput::daemon
QTEST_GUILESS_MAIN(iput::daemon::DeviceQueueTest)
#include "tst_new_ipod_setup.moc"
