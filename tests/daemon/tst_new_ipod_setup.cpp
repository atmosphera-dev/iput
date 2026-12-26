// SPDX-License-Identifier: GPL-3.0-or-later
#include "device-object.h"
#include "device/gpod_database.h"
#include "media/conversion_cache.h"
#include "notice-center.h"
#include "service-connection.h"
#include "presentation.h"
#include "service.h"
#include "settings-writer.h"
#include "setup.h"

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
#include <algorithm>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/inotify.h>
#include <unistd.h>

namespace iput::daemon {
using namespace Qt::StringLiterals;
using namespace core;

class DeviceQueueTest : public QObject {
    Q_OBJECT
private slots:
    void setupDefersExistingStagingScan() {
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        const auto guid = u"000A27000000F00D"_s;
        QVERIFY(StagingFolder(paths.staging).initialize({guid, {}, {}}));
        QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, paths.staging}}).ok());
        QVERIFY(Settings(paths.deviceSettings(guid)).save({{u"setupCompleted"_s, false}}).ok());
        Service service(paths, QDBusConnection::sessionBus());
        auto *device = service.addDevice(guid);
        QVERIFY(device);
        device->m_live = std::make_shared<std::atomic_bool>(true);
        device->loadStaging();
        QVERIFY(!device->m_checkingStaging);
        QCoreApplication::processEvents();
        QVERIFY(!device->m_busy);
        QVERIFY(!device->m_job);
        QCOMPARE(device->property("StagingPath").toString(), paths.staging);
        QVERIFY(QFileInfo::exists(paths.staging));
    }

    void setupImportFollowsAttachment_data() {
        QTest::addColumn<bool>("finishConnected");
        QTest::newRow("unplug-before-finish") << false;
        QTest::newRow("unplug-after-finish-before-import") << true;
    }

    void setupImportFollowsAttachment() {
        QFETCH(bool, finishConnected);
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        Service service(paths, QDBusConnection::sessionBus());
        service.m_attached = 1;
        auto *device = service.addDevice(u"000A27000000F00D"_s);
        QVERIFY(device);
        device->setDiscoveryAvailable(true);
        device->m_callbacks.probeSession = [](const auto &, const auto &, bool) {
            WorkResult out;
            out.active = true;
            return out;
        };
        std::atomic_int waiting = 0, asking = 0, full = 0;
        device->m_callbacks.runWork = [&](const DeviceRequest &request, const auto &,
                                          const auto &) {
            WorkResult out;
            if (request.operation == Operation::Eject) {
                out.ejectOutcome = EjectOutcome::PoweredOff;
                return out;
            }
            out.active = out.mountedIdentity = true;
            out.databaseState = DeviceDatabaseState::Ok;
            out.databaseReadable = true;
            out.waitingForSetup = !request.settings.value(u"setupCompleted"_s).toBool();
            Settings state(paths.deviceState(request.disk.guid));
            state.load();
            const bool started = state.value.value(u"FirstImportStarted"_s).toBool();
            if (out.waitingForSetup)
                ++waiting;
            else if (!started) {
                ++asking;
                out.waitingForFirstImport = true;
            } else {
                ++full;
                out.importComplete = out.initialBackupSkipped = true;
            }
            if (!started)
                out.firstImportEstimate = estimateFirstImport(1, 1000, 1000);
            return out;
        };
        const auto join = qScopeGuard([&] { device->m_worker.reset(); });
        Disk disk;
        disk.guid = u"000A27000000F00D"_s;
        disk.sequence = 1;
        disk.filesystem = u"/fixture/partition"_s;
        device->updateDisk(disk);
        QTRY_VERIFY(waiting.load() == 1 && !device->m_busy);
        QVERIFY(device->property("NeedsSetup").toBool());
        device->detach();
        device->updateDisk(disk);
        QTRY_VERIFY(waiting.load() == 2 && !device->m_busy);
        QVERIFY(device->property("NeedsSetup").toBool());
        QCOMPARE(full.load(), 0);
        if (!finishConnected)
            device->detach();
        QString revision;
        device->GetSettings(revision);
        QVERIFY(!device
                     ->UpdateSettings(
                         revision,
                         uR"({"name":"Gift","plugAction":"sync-eject","setupCompleted":true})"_s)
                     .isEmpty());
        if (finishConnected)
            device->detach();
        QCoreApplication::processEvents();
        QCOMPARE(full.load(), 0);
        QVERIFY(!device->property("NeedsSetup").toBool());
        device->updateDisk(disk);
        QTRY_VERIFY(asking.load() == 1 && !device->m_busy);
        QCOMPARE(waiting.load(), 2);
        QCOMPARE(full.load(), 0);
        QVERIFY(!device->property("NeedsSetup").toBool());
        QVERIFY(!device->property("FirstImportChoice").toMap().isEmpty());
        QVERIFY(device->Eject() != noObject());
        QTRY_VERIFY(!device->m_busy);
        QVERIFY(device->property("FirstImportChoice").toMap().isEmpty());
        device->detach();
        device->updateDisk(disk);
        QTRY_VERIFY(asking.load() == 2 && !device->m_busy);
        QCOMPARE(full.load(), 0);
        QVERIFY(device->StartFirstImport() != noObject());
        QTRY_VERIFY(full.load() == 1 && !device->m_busy);
        device->detach();
        device->updateDisk(disk);
        QTRY_VERIFY(full.load() == 2 && !device->m_busy);
        QCOMPARE(asking.load(), 2);
        QVERIFY(device->property("FirstImportChoice").toMap().isEmpty());
    }

    void setupReasonTracksPrepare_data() {
        QTest::addColumn<bool>("newIpod");
        QTest::newRow("existing-iPod") << false;
        QTest::newRow("new-iPod") << true;
    }

    void setupReasonTracksPrepare() {
        QFETCH(bool, newIpod);
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        auto bus = QDBusConnection::sessionBus();
        Service service(paths, bus);
        service.m_attached = 1;
        service.setProperty("ApiVersion", 1u);
        QVERIFY(service.exportObject());
        QVERIFY(bus.registerService(dbus::Service));
        const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
        auto *device = service.addDevice(u"000A27000000F00D"_s);
        QVERIFY(device);
        device->setDiscoveryAvailable(true);
        device->m_live = std::make_shared<std::atomic_bool>(true);
        device->changeState(DeviceEvent::Attach);
        QSemaphore entered, release;
        device->m_callbacks.runWork = [&](const auto &, const auto &, const auto &) {
            entered.release();
            release.acquire();
            WorkResult out;
            out.active = out.mountedIdentity = out.waitingForSetup = true;
            out.databaseState = newIpod ? DeviceDatabaseState::New : DeviceDatabaseState::Ok;
            out.databaseReadable = !newIpod;
            return out;
        };
        const auto unblock = qScopeGuard([&] {
            release.release();
            device->m_worker.reset();
        });
        IPut::Client::ServiceConnection client;
        client.start();
        QTRY_VERIFY(client.ready());
        IPut::Client::SettingsWriter writer(client, device->path().path());
        QTRY_VERIFY(writer.ready());
        QVERIFY(device->job(Operation::Prepare) != noObject());
        QTRY_VERIFY(entered.available());
        const auto path = device->path().path();
        const auto reason = u"iPut is still checking this iPod. This takes a few seconds."_s;
        QTRY_COMPARE(client.snapshot().devices.value(path).value("SetupBlockedReason").toString(),
                     reason);
        IPut::Client::SetupState state;
        state.context = {1, 1, path, true};
        state.progress.observe(2);
        state.foldersLoaded = true;
        state.setupBlockedReason =
            client.snapshot().devices.value(path).value("SetupBlockedReason").toString();
        IPut::Client::SetupDraft wizard;
        wizard.update(state);
        QVERIFY(!wizard.continueEnabled());
        QSignalSpy replies(&client, &IPut::Client::ServiceConnection::intentFinished);
        const auto request = client.updateDeviceSettings(path, client.settingsRevision(path),
                                                         uR"({"setupCompleted":true})"_s);
        QTRY_VERIFY(std::any_of(replies.cbegin(), replies.cend(), [request](const auto &row) {
            return row[0].toULongLong() == request;
        }));
        const auto reply =
            *std::find_if(replies.cbegin(), replies.cend(),
                          [request](const auto &row) { return row[0].toULongLong() == request; });
        QCOMPARE(reply[2].toString(), dbus::ErrorPrefix + u"Busy"_s);
        QCOMPARE(reply[3].toString(), reason);
        release.release();
        QTRY_VERIFY(!device->m_busy);
        QTRY_VERIFY(
            client.snapshot().devices.value(path).value("SetupBlockedReason").toString().isEmpty());
        state.setupBlockedReason =
            client.snapshot().devices.value(path).value("SetupBlockedReason").toString();
        wizard.update(state);
        QVERIFY(wizard.continueEnabled());
        QVERIFY(writer.ready());
    }

    void finishDuringWork_data() {
        QTest::addColumn<QString>("work");
        QTest::addColumn<bool>("estimate");
        QTest::addColumn<bool>("finish");
        QTest::addColumn<bool>("fail");
        QTest::newRow("question") << u"prepare"_s << true << true << false;
        QTest::newRow("no-question") << u"prepare"_s << false << true << false;
        QTest::newRow("still-incomplete") << u"prepare"_s << true << false << false;
        QTest::newRow("failed") << u"prepare"_s << true << true << true;
        QTest::newRow("failed-no-question") << u"prepare"_s << false << true << true;
        QTest::newRow("no-question-scan") << u"refresh"_s << false << true << false;
        QTest::newRow("no-question-backup-list") << u"backups"_s << false << true << false;
    }

    // Finish is allowed while other work runs on a known iPod. That work's result was made
    // with the older settings and must not bring the wait for setup back.
    void finishDuringWork() {
        QFETCH(QString, work);
        QFETCH(bool, estimate);
        QFETCH(bool, finish);
        QFETCH(bool, fail);
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        auto bus = QDBusConnection::sessionBus();
        Service service(paths, bus);
        service.m_attached = 1;
        service.setProperty("ApiVersion", 1u);
        QVERIFY(service.exportObject());
        QVERIFY(bus.registerService(dbus::Service));
        const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
        auto *device = service.addDevice(u"000A27000000F00D"_s);
        QVERIFY(device);
        device->setDiscoveryAvailable(true);
        device->m_live = std::make_shared<std::atomic_bool>(true);
        device->changeState(DeviceEvent::Attach);
        QSemaphore entered, release;
        std::atomic_bool hold = false;
        std::atomic_int prepares = 0, checks = 0;
        device->m_callbacks.runWork = [&](const DeviceRequest &request, const auto &,
                                          const auto &) {
            WorkResult out;
            const bool preparing = request.operation == Operation::Prepare;
            out.explicitPrepare = preparing && request.argument == explicitPrepareArgument;
            prepares += preparing;
            checks += out.explicitPrepare;
            const bool held = hold.exchange(false);
            if (held) {
                entered.release();
                release.acquire();
            }
            if (!preparing)
                return out;
            out.active = out.mountedIdentity = true;
            out.databaseState = DeviceDatabaseState::Ok;
            if (held && fail) {
                out.result = {u"Failed"_s, u"Injected check failure"_s};
                return out;
            }
            out.databaseReadable = true;
            out.waitingForSetup = waitForSetupBeforeImport(request.settings);
            out.importComplete = out.initialBackupSkipped = !out.waitingForSetup;
            if (!out.waitingForSetup)
                out.firstSyncEstimate.emplace(); // A full check also plans the first sync.
            else if (estimate)
                out.firstImportEstimate = estimateFirstImport(1, 1000, 1000);
            return out;
        };
        const auto unblock = qScopeGuard([&] {
            release.release();
            device->m_worker.reset();
        });
        QVERIFY(device->job(Operation::Prepare) != noObject());
        QTRY_VERIFY(prepares.load() == 1 && !device->m_busy);
        QVERIFY(device->property("NeedsSetup").toBool());
        IPut::Client::ServiceConnection client;
        client.start();
        const auto path = device->path().path();
        QTRY_VERIFY(client.ready() && !client.settingsRevision(path).isEmpty());
        hold = true;
        if (work == u"backups")
            device->ListBackups();
        else
            QVERIFY(device->job(work == u"prepare" ? Operation::Prepare : Operation::Refresh) !=
                    noObject());
        QTRY_VERIFY(entered.available());
        QVERIFY(device->m_busy);
        QSignalSpy replies(&client, &IPut::Client::ServiceConnection::intentFinished);
        client.updateDeviceSettings(path, client.settingsRevision(path),
                                    finish ? uR"({"setupCompleted":true})"_s
                                           : uR"({"name":"Gift"})"_s);
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(replies.first()[2].toString(), QString()); // Saved, so not an error.
        QCOMPARE(device->property("NeedsSetup").toBool(), !finish);
        release.release();
        const bool offered = finish && estimate && !fail, checked = finish && !estimate && !fail;
        QTRY_COMPARE(checks.load(), checked ? 1 : 0);
        QTRY_VERIFY(!device->m_busy);
        QCoreApplication::processEvents();
        QVERIFY(!device->m_busy);
        QCOMPARE(prepares.load(), 1 + (work == u"prepare") + checked);
        QCOMPARE(device->property("NeedsSetup").toBool(), !finish);
        QCOMPARE(!device->property("FirstImportChoice").toMap().isEmpty(), offered);
        QCOMPARE(device->property("CanSync").toBool(), offered || checked);
        QCOMPARE(device->property("RecoveryAction").toString(),
                 fail ? u"retry-prepare"_s : QString());
        QTRY_COMPARE(
            !client.snapshot().devices.value(path).value("FirstImportChoice").toMap().isEmpty(),
            offered);
    }

    void finishBeforeCheckCanStart_data() {
        QTest::addColumn<QString>("obstacle");
        QTest::newRow("no-job-object") << u"export"_s;
        QTest::newRow("eject-cancelled") << u"cancelled"_s;
        QTest::newRow("eject-failed") << u"failed"_s;
    }

    // The setting is saved either way, so Finish succeeds. The check starts as soon as it can.
    void finishBeforeCheckCanStart() {
        QFETCH(QString, obstacle);
        const bool exporting = obstacle == u"export";
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        auto bus = QDBusConnection::sessionBus();
        Service service(paths, bus);
        service.m_attached = 1;
        service.setProperty("ApiVersion", 1u);
        QVERIFY(service.exportObject());
        QVERIFY(bus.registerService(dbus::Service));
        const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
        auto *device = service.addDevice(u"000A27000000F00D"_s);
        QVERIFY(device);
        device->setDiscoveryAvailable(true);
        device->m_live = std::make_shared<std::atomic_bool>(true);
        device->changeState(DeviceEvent::Attach);
        std::atomic_int prepares = 0, checks = 0;
        device->m_callbacks.runWork = [&](const DeviceRequest &request, const auto &,
                                          const auto &) {
            WorkResult out;
            if (request.operation == Operation::Eject) {
                out.result = {u"Failed"_s, u"Injected eject failure"_s};
                out.sameMountAfterEject = true;
            }
            if (request.operation != Operation::Prepare)
                return out;
            ++prepares;
            out.explicitPrepare = request.argument == explicitPrepareArgument;
            checks += out.explicitPrepare;
            out.active = out.mountedIdentity = true;
            out.databaseState = DeviceDatabaseState::Ok;
            out.databaseReadable = true;
            out.waitingForSetup = waitForSetupBeforeImport(request.settings);
            out.importComplete = out.initialBackupSkipped = !out.waitingForSetup;
            if (!out.waitingForSetup)
                out.firstSyncEstimate.emplace();
            return out;
        };
        QSemaphore probing, probed;
        std::atomic_bool holdProbe = true;
        device->m_callbacks.probeSession = [&](const auto &, const auto &, bool) {
            if (holdProbe.exchange(false)) {
                probing.release();
                probed.acquire();
            }
            return WorkResult{};
        };
        const auto addJob = device->m_callbacks.addJob;
        bool refuse = false;
        device->m_callbacks.addJob = [&](const QString &kind,
                                         const QDBusObjectPath &path) -> JobObject * {
            return refuse ? nullptr : addJob(kind, path);
        };
        const auto unblock = qScopeGuard([&] {
            probed.release();
            device->m_worker.reset();
            device->m_deviceProbeWorker.reset();
        });
        QVERIFY(device->job(Operation::Prepare) != noObject());
        QTRY_VERIFY(prepares.load() == 1 && !device->m_busy);
        IPut::Client::ServiceConnection client;
        client.start();
        const auto path = device->path().path();
        QTRY_VERIFY(client.ready() && !client.settingsRevision(path).isEmpty());
        if (!exporting) {
            device->m_waitForGui = true;
            device->reconsider();
            QTRY_VERIFY(probing.available());
            QVERIFY(device->Eject() != noObject());
            QVERIFY(device->m_pendingEject && !device->m_busy);
        }
        refuse = exporting;
        QSignalSpy replies(&client, &IPut::Client::ServiceConnection::intentFinished);
        client.updateDeviceSettings(path, client.settingsRevision(path),
                                    uR"({"setupCompleted":true})"_s);
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(replies.first()[2].toString(), QString());
        QCOMPARE(replies.first()[1].toString(), device->m_settings.revision);
        QVERIFY(!device->property("NeedsSetup").toBool());
        QCOMPARE(checks.load(), 0);
        QVERIFY(!device->property("CanSync").toBool());
        // With nothing else to wait for, the user can start the check.
        QCOMPARE(device->property("RecoveryAction").toString(),
                 exporting ? u"retry-prepare"_s : QString());
        refuse = false;
        if (exporting)
            QVERIFY(device->job(Operation::Refresh) != noObject());
        if (obstacle == u"cancelled")
            device->m_pendingEject->object->requestCancel();
        probed.release();
        QTRY_COMPARE(checks.load(), 1);
        QTRY_VERIFY(!device->m_busy);
        QCOMPARE(prepares.load(), 2);
        QVERIFY(device->property("CanSync").toBool());
        QVERIFY(device->property("RecoveryAction").toString().isEmpty());
    }

    void firstImportAfterSetup_data() {
        QTest::addColumn<bool>("viaCli");
        QTest::addColumn<QString>("prior");
        QTest::newRow("dbus") << false << u"fresh"_s;
        QTest::newRow("cli") << true << u"fresh"_s;
        QTest::newRow("finished") << false << u"finished"_s;
        QTest::newRow("partial") << false << u"partial"_s;
        QTest::newRow("unconfirmed") << false << u"unconfirmed"_s;
        QTest::newRow("empty") << false << u"empty"_s;
        QTest::newRow("completed-new") << false << u"completed-new"_s;
        QTest::newRow("completed-damaged") << false << u"completed-damaged"_s;
    }

    void firstImportAfterSetup() {
        QFETCH(bool, viaCli);
        QFETCH(QString, prior);
        const bool seeded = prior == u"finished" || prior == u"partial" ||
                            prior == u"completed-damaged" || prior == u"unconfirmed";
        const bool noQuestion = prior == u"finished" || prior == u"empty";
        const bool completed = prior.startsWith(u"completed-");
        uint trackCount = prior == u"empty" || prior == u"completed-new" ? 0u : 1u;
        const auto mount = qEnvironmentVariable("IPUT_NEW_IPOD_MOUNT");
        const auto node = qEnvironmentVariable("IPUT_NEW_IPOD_LOOP");
        if (mount.isEmpty() || node.isEmpty())
            QSKIP("Dedicated scratch FAT image required");
        QVERIFY(node.startsWith(u"/dev/loop"_s));
        QVERIFY(QFileInfo(mount).fileName() != u"MOCKIPOD"_s);
        const auto identity = readDeviceFileIdentity(mount);
        QVERIFY2(identity.error.isEmpty(), qPrintable(identity.error));
        const auto guid = identity.identity.guid;
        if (prior != u"completed-new")
            QVERIFY(initializeNewIpod(mount, guid, u"Gift iPod"_s).ok());
        const QTemporaryDir profile;
        const Paths paths{profile.filePath(u"config"_s), profile.filePath(u"data"_s),
                          profile.filePath(u"cache"_s), profile.filePath(u"stage"_s)};
        const auto song = profile.filePath(u"Gift.mp3"_s);
        QProcess ffmpeg;
        ffmpeg.start(u"ffmpeg"_s, {u"-v"_s, u"error"_s, u"-f"_s, u"lavfi"_s, u"-i"_s,
                                   u"sine=duration=0.2"_s, song});
        QVERIFY(ffmpeg.waitForFinished(30000));
        QCOMPARE(ffmpeg.exitCode(), 0);
        GpodDatabase database;
        TrackInput input;
        input.tags.title = u"Gift song"_s;
        input.tags.artists = {u"Test performer"_s};
        input.mediaFile = song;
        input.durationMs = 200;
        QString media;
        if (trackCount) {
            QCOMPARE(database.open(mount, DatabaseMode::ReadWrite, guid), QString{});
            const auto added = database.addTrack(input);
            QVERIFY2(added.error.isEmpty(), qPrintable(added.error));
            QCOMPARE(database.write(), QString{});
            database.close();
            QCOMPARE(database.open(mount), QString{});
            QCOMPARE(database.tracks().size(), 1);
            media = database.tracks().first().mediaPath;
            database.close();
        }
        const int monitor = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        QVERIFY(monitor >= 0);
        const auto closeMonitor = qScopeGuard([&] { ::close(monitor); });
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
        QString priorStaging;
        QByteArray priorStagedHash;
        QString priorStagedFile;
        double priorReadRate = 0;
        if (seeded) {
            Settings seedState(paths.deviceState(guid), SettingsFile::DeviceState);
            QVERIFY(seedState.saveDurable({{u"FirstImportStarted"_s, true}}).ok());
            DeviceWork seed(paths, guid);
            DeviceRequest request{Operation::Prepare,
                                  disk,
                                  std::make_shared<std::atomic_bool>(true),
                                  {{u"setupCompleted"_s, true}, {u"name"_s, u"Legacy import"_s}}};
            const std::atomic_bool cancel{false};
            const auto imported = seed.run(request, cancel, [](const Progress &) {});
            QVERIFY2(imported.result.ok(), qPrintable(imported.result.message));
            QCOMPARE(imported.tracks.size(), 1);
            priorStaging = imported.properties.value(u"StagingPath"_s).toString();
            priorStagedFile =
                QDir(priorStaging).filePath(imported.tracks.first().value(u"id"_s).toString());
            priorStagedHash = sha256File(priorStagedFile);
            QVERIFY(!priorStagedHash.isEmpty());
            if (prior == u"completed-damaged") {
                request.operation = Operation::Backup;
                const auto backup = seed.run(request, cancel, [](const Progress &) {});
                QVERIFY2(backup.result.ok(), qPrintable(backup.result.message));
                QVERIFY(backup.properties.value(u"HasInitialBackup"_s).toBool());
            }
            QVERIFY(seedState.load().ok());
            auto legacy = seedState.value;
            legacy.remove(u"FirstImportStarted"_s); // The 0.1.17 on-disk shape.
            legacy.insert(u"InitialImport"_s, prior != u"partial");
            priorReadRate = legacy.value(u"ReadBytesPerSecond"_s).toDouble();
            QVERIFY(seedState.saveDurable(legacy).ok());
            if (prior == u"unconfirmed") {
                // The marker is in the file, but the flush that should have kept it failed.
                legacy.insert(u"FirstImportStarted"_s, true);
                legacy.insert(u"InitialImport"_s, false);
                QVERIFY(seedState.saveDurable(legacy).ok());
                QVERIFY(::inotify_add_watch(monitor, QFile::encodeName(media).constData(),
                                            IN_OPEN) >= 0);
                bool failFlush = true;
                int flushes = 0;
                DeviceWork resumed(paths, guid, {}, {}, [&](const QString &) -> Result {
                    ++flushes;
                    return failFlush ? Result{u"Failed"_s, u"Injected flush failure"_s} : Result{};
                });
                request.operation = Operation::Prepare;
                char opened[4096];
                const auto stopped = resumed.run(request, cancel, [](const Progress &) {});
                QCOMPARE(stopped.result.message, u"Injected flush failure"_s);
                QCOMPARE(flushes, 1);
                QCOMPARE(::read(monitor, opened, sizeof(opened)), ssize_t(-1));
                QCOMPARE(stopped.databaseState, DeviceDatabaseState::Ok);
                QVERIFY(stopped.databaseReadable.value_or(false)); // Offer Retry, not Restore.
                QVERIFY(!stopped.importComplete);
                failFlush = false;
                const auto finished = resumed.run(request, cancel, [](const Progress &) {});
                QVERIFY2(finished.result.ok(), qPrintable(finished.result.message));
                QVERIFY(finished.importComplete);
                QCOMPARE(sha256File(priorStagedFile), priorStagedHash);
                return;
            }
        }
        if (prior == u"partial") {
            const auto second = profile.filePath(u"Second.mp3"_s);
            ffmpeg.start(u"ffmpeg"_s, {u"-v"_s, u"error"_s, u"-f"_s, u"lavfi"_s, u"-i"_s,
                                       u"sine=frequency=880:duration=0.2"_s, second});
            QVERIFY(ffmpeg.waitForFinished(30000));
            QCOMPARE(ffmpeg.exitCode(), 0);
            QCOMPARE(database.open(mount, DatabaseMode::ReadWrite, guid), QString{});
            input.mediaFile = second;
            input.tags.title = u"Second gift song"_s;
            QVERIFY(database.addTrack(input).error.isEmpty());
            QCOMPARE(database.write(), QString{});
            database.close();
            trackCount = 2;
        }
        if (prior == u"completed-damaged") {
            QFile damaged(classicDatabasePath(mount));
            QVERIFY(damaged.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QVERIFY(damaged.write("unreadable database") > 0);
        }
        if (completed)
            QVERIFY(Settings(paths.deviceSettings(guid))
                        .save({{u"setupCompleted"_s, true}, {u"name"_s, u"Legacy import"_s}})
                        .ok());
        else
            QVERIFY(Settings(paths.deviceSettings(guid)).save({{u"setupCompleted"_s, false}}).ok());
        if (!media.isEmpty())
            QVERIFY(::inotify_add_watch(monitor, QFile::encodeName(media).constData(), IN_OPEN) >=
                    0);
        auto bus = QDBusConnection::sessionBus();
        Service service(paths, bus);
        service.m_attached = 1;
        service.m_libraryVersion = 1;
        service.setProperty("ApiVersion", 1u);
        QVERIFY(service.exportObject());
        QVERIFY(bus.registerService(dbus::Service));
        const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
        auto *device = service.addDevice(guid);
        QVERIFY(device);
        device->setDiscoveryAvailable(true);
        device->m_disk = disk;
        device->m_live = std::make_shared<std::atomic_bool>(true);
        device->changeState(DeviceEvent::Attach);
        IPut::Client::ServiceConnection client;
        client.start();
        QTRY_VERIFY(client.ready());
        IPut::Client::SettingsWriter writer(client, device->path().path());
        QTRY_VERIFY(writer.ready());
        QSemaphore release;
        std::atomic_bool checking = false;
        std::atomic_int prepares = 0;
        std::atomic_int explicitChecks = 0;
        std::atomic_bool imported = false, backupAfterImport = false;
        std::atomic_int backups = 0, syncs = 0, ejects = 0;
        QStringList events;
        const auto finish = device->m_callbacks.finishJob;
        device->m_callbacks.finishJob = [&](JobObject *job, const Result &result) {
            events.append(u"finished:"_s + job->property("Kind").toString());
            finish(job, result);
        };
        device->m_callbacks.runWork = [&](const DeviceRequest &request,
                                          const std::atomic_bool &cancel, const Report &report) {
            if (request.operation == Operation::Prepare) {
                ++prepares;
                if (request.argument == explicitPrepareArgument)
                    ++explicitChecks;
            }
            if (request.operation == Operation::Backup) {
                ++backups;
                backupAfterImport = imported.load();
            }
            if (request.operation == Operation::Sync)
                ++syncs;
            if (request.operation == Operation::Eject)
                ++ejects;
            auto out = device->m_work->run(request, cancel, [&](const Progress &progress) {
                report(progress);
                // The first phase that reads tracks: the check, or the import when nothing staged
                // could be a copy.
                const bool readsTracks = progress.phase == BackgroundPhase::CheckDevice ||
                                         progress.phase == BackgroundPhase::ImportDevice;
                if (!noQuestion && !completed && readsTracks && progress.total &&
                    !checking.exchange(true))
                    release.acquire();
            });
            if (out.importedCount)
                imported = true;
            return out;
        };
        const auto unblock = qScopeGuard([&] {
            release.release();
            device->m_worker.reset();
        });
        QVERIFY(device->job(Operation::Prepare) != noObject());
        QTRY_VERIFY_WITH_TIMEOUT(!device->m_busy || checking.load(), 30000);
        if (completed) {
            if (prior == u"completed-new") {
                Settings state(paths.deviceState(guid));
                QVERIFY(state.load().ok());
                QVERIFY2(state.value.value(u"InitialImport"_s).toBool(),
                         "Completed setup on a new empty iPod must preserve InitialImport");
            } else {
                QVERIFY2(device->property("HasInitialBackup").toBool(),
                         "Unreadable database must not hide the already verified backup");
                QCOMPARE(device->property("RecoveryAction").toString(), u"restore"_s);
                QCOMPARE(device->property("State").toString(), u"database-unreadable"_s);
                QVERIFY(!device->property("CanSync").toBool());
            }
            return;
        }
        QVERIFY2(!checking.load(), "The first track check started before setup finished");
        QVERIFY(!device->m_busy);
        QCOMPARE(QFileInfo::exists(paths.staging), seeded);
        char opened[4096];
        QCOMPARE(::read(monitor, opened, sizeof(opened)), ssize_t(-1));
        QVERIFY(device->property("NeedsSetup").toBool());
        QCOMPARE(device->property("State").toString(), u"ready"_s);
        QVERIFY(!device->property("CanSync").toBool());
        QVERIFY(device->property("CanEject").toBool());
        QVERIFY(device->property("RecoveryAction").toString().isEmpty());
        QCOMPARE(device->m_readiness.importComplete, prior == u"finished");
        QVERIFY(!device->m_firstSyncEstimate);
        QCOMPARE(device->property("TrackCount").toUInt(), trackCount);
        QCOMPARE(device->property("MusicBytes").toULongLong() > 0, trackCount != 0);
        QVERIFY(device->property("FirstSyncChoice").toMap().isEmpty());
        QCOMPARE(prepares.load(), 1);
        QCOMPARE(events.size(), 1);
        IPut::Client::SetupDraft wizard;
        IPut::Client::SetupState state;
        state.context = {1, 1, device->path().path(), true};
        state.suggestedName = u"Christmas gift"_s;
        state.plugAction = u"sync-eject"_s;
        state.hasFolders = state.foldersLoaded = true;
        const auto write = [&](const QJsonObject &patch) {
            QVERIFY(!patch.isEmpty());
            writer.enqueue(patch);
            QTRY_VERIFY(!writer.pending());
            QVERIFY2(writer.error().isEmpty(), qPrintable(writer.error()));
        };
        for (int step = 0; step != 2; ++step) {
            state.progress.observe(step);
            wizard.update(state);
            write(wizard.navigate(IPut::Client::SetupDraft::Action::Continue));
            state.pending = true;
            wizard.update(state);
            state.pending = false;
            QCOMPARE(prepares.load(), 1);
        }
        state.progress.observe(2);
        wizard.update(state);
        write(wizard.navigate(IPut::Client::SetupDraft::Action::Finish));
        QVERIFY(!device->property("NeedsSetup").toBool());
        if (noQuestion) {
            QTRY_COMPARE(prepares.load(), 2);
            QTRY_VERIFY_WITH_TIMEOUT(!device->m_busy, 30000);
            QCOMPARE(explicitChecks.load(), 1);
            QVERIFY(device->property("FirstImportChoice").toMap().isEmpty());
            QCOMPARE(device->property("State").toString(), u"ready"_s);
            QVERIFY(device->property("CanSync").toBool());
            QVERIFY(device->property("RecoveryAction").toString().isEmpty());
            QCOMPARE(device->m_tracks.size(), trackCount);
            QVERIFY(!imported.load());
            QCOMPARE(backups.load(), 0);
            QCOMPARE(syncs.load(), 0);
            QCOMPARE(ejects.load(), 0);
            if (seeded) {
                QCOMPARE(device->property("StagingPath").toString(), priorStaging);
                QCOMPARE(sha256File(priorStagedFile), priorStagedHash);
            }
            qInfo() << "Finish on one attachment ran an explicit check: ready, CanSync,"
                       " no Retry, no recopy, no automatic backup/sync/eject";
            return;
        }
        QCoreApplication::processEvents();
        QVERIFY(!device->m_busy);
        QVERIFY(!checking.load());
        QCOMPARE(prepares.load(), 1);
        QCOMPARE(::read(monitor, opened, sizeof(opened)), ssize_t(-1));
        QCOMPARE(QFileInfo::exists(paths.staging), seeded);
        QTRY_VERIFY(!client.snapshot()
                         .devices.value(device->path().path())
                         .value("FirstImportChoice")
                         .toMap()
                         .isEmpty());
        write({{u"backupPolicy"_s, u"off"_s}});
        QCOMPARE(device->property("FirstImportChoice").toMap().value("backupSeconds").toUInt(), 0u);
        write({{u"backupPolicy"_s, u"connect"_s}});
        QVERIFY(device->property("FirstImportChoice").toMap().value("backupSeconds").toUInt() > 0);
        QVERIFY(device->property("CanSync").toBool());
        QVERIFY(device->property("RecoveryAction").toString().isEmpty());
        QProcess status;
        status.setProcessChannelMode(QProcess::MergedChannels);
        status.start(QStringLiteral(IPUT_NEW_IPOD_CLI), {u"status"_s});
        QTRY_COMPARE(status.state(), QProcess::NotRunning);
        QCOMPARE(status.exitCode(), 0);
        QVERIFY(status.readAll().contains("Run iput prepare"));
        QProcess sync;
        sync.setProcessChannelMode(QProcess::MergedChannels);
        sync.start(QStringLiteral(IPUT_NEW_IPOD_CLI), {u"sync"_s, guid});
        QTRY_COMPARE(sync.state(), QProcess::NotRunning);
        QVERIFY(sync.exitCode() != 0);
        QVERIFY(sync.readAll().contains("Run iput prepare"));
        if (!seeded && !viaCli) {
            QProcess terminal;
            terminal.setProcessChannelMode(QProcess::MergedChannels);
            terminal.start(u"script"_s,
                           {u"-qec"_s,
                            u"'%1' sync %2"_s.arg(QStringLiteral(IPUT_NEW_IPOD_CLI), guid),
                            u"/dev/null"_s});
            QByteArray output;
            QTRY_VERIFY((output += terminal.readAll()).contains("Choose"));
            terminal.write("2\n");
            QTRY_COMPARE(terminal.state(), QProcess::NotRunning);
            output += terminal.readAll();
            QCOMPARE(terminal.exitCode(), 0);
            QVERIFY2(!output.contains("Run iput prepare"), output.constData());
            QVERIFY(output.contains("Start now"));
        }
        QCOMPARE(prepares.load(), 1);
        QCOMPARE(::read(monitor, opened, sizeof(opened)), ssize_t(-1));
        QProcess prepare;
        if (viaCli) {
            prepare.setProcessChannelMode(QProcess::MergedChannels);
            prepare.start(QStringLiteral(IPUT_NEW_IPOD_CLI), {u"prepare"_s, guid});
        } else {
            client.startFirstImport(device->path().path());
        }
        QTRY_VERIFY(checking.load());
        QVERIFY(device->m_busy);
        QCOMPARE(prepares.load(), 2);
        Settings consent(paths.deviceState(guid));
        QVERIFY(consent.load().ok());
        QVERIFY(consent.value.value(u"FirstImportStarted"_s).toBool());
        QCOMPARE(consent.value.value(u"ReadBytesPerSecond"_s).toDouble(), priorReadRate);
        const auto expectStartError = [&](const QString &code) {
            const auto request = QDBusMessage::createMethodCall(
                QString::fromLatin1(dbus::Service), device->path().path(),
                QString::fromLatin1(dbus::DeviceInterface), u"StartFirstImport"_s);
            QDBusPendingCallWatcher reply(bus.asyncCall(request));
            QTRY_VERIFY(reply.isFinished());
            QCOMPARE(reply.error().name(), dbus::ErrorPrefix + code);
        };
        expectStartError(u"Busy"_s);
        write({{u"setupCompleted"_s, true}, {u"bodyColor"_s, u"#123456"_s}});
        QCOMPARE(prepares.load(), 2);
        Settings saved(paths.deviceSettings(guid));
        QVERIFY(saved.load().ok());
        QVERIFY(saved.value.value(u"setupCompleted"_s).toBool());
        QCOMPARE(saved.value.value(u"name"_s).toString(), state.suggestedName);
        QCOMPARE(saved.value.value(u"plugAction"_s).toString(), state.plugAction);
        release.release();
        QTRY_VERIFY_WITH_TIMEOUT(events.size() >= 3, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!device->m_busy, 30000);
        QVERIFY(!device->property("NeedsSetup").toBool());
        QCOMPARE(prepares.load(), 2);
        QVERIFY(imported.load());
        QVERIFY(backupAfterImport.load());
        expectStartError(u"NotFound"_s);
        if (viaCli) {
            QTRY_COMPARE(prepare.state(), QProcess::NotRunning);
            QVERIFY2(prepare.exitCode() == 0, prepare.readAll().constData());
        }
        QVERIFY(device->property("HasInitialBackup").toBool());
        QCOMPARE(device->m_tracks.size(), trackCount);
        const auto staging = device->property("StagingPath").toString();
        if (seeded) {
            QCOMPARE(staging, priorStaging);
            QCOMPARE(sha256File(priorStagedFile), priorStagedHash);
        } else {
            QVERIFY(staging.contains(state.suggestedName));
        }
        QVERIFY(QFileInfo::exists(staging));
        QCOMPARE(syncs.load(), 0);
        QCOMPARE(ejects.load(), 0);
        qInfo() << "Setup idle with no media opens or staging; three wizard steps saved;"
                   " Finish saved without starting work; status and non-interactive sync offered"
                   " a choice without reading tracks; consent preceded held first track;"
                   " import then backup completed;"
                   " repeated finish did not restart Prepare; sync-eject did not run";
    }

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
