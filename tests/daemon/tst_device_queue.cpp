// SPDX-License-Identifier: GPL-3.0-or-later
#include "device-object.h"
#include "device/battery.h"
#include "device/gpod_database.h"
#include "files/media_generation.h"
#include "iput-dbus-contract.h"
#include "staging/staging_folder.h"
#include "presentation.h"
#include "service.h"
#include "notice-center.h"
#include "../media/ffmpeg_fixture.h"
#include "../support/play-counts.h"

#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDBusVariant>
#include <QDBusMetaType>
#include <QDBusVirtualObject>
#include <QDBusVariant>
#include <QDirIterator>
#include <QFile>
#include <QMutex>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <gpod/itdb.h>
#include <utility>

namespace {
QString libraryErrorMarker;
GFileError libraryErrorCode = G_FILE_ERROR_NOENT;
QStringList libraryDiagnostics;
std::function<void()> beforeParse;
void collectLibraryDiagnostic(QtMsgType, const QMessageLogContext &, const QString &message) {
    libraryDiagnostics.append(message);
}
} // namespace

extern "C" Itdb_iTunesDB *__real_itdb_parse(const gchar *, GError **);
extern "C" Itdb_iTunesDB *__wrap_itdb_parse(const gchar *mount, GError **error) {
    if (beforeParse)
        beforeParse();
    if (libraryErrorMarker.isEmpty())
        return __real_itdb_parse(mount, error);
    g_set_error_literal(error, G_FILE_ERROR, libraryErrorCode,
                        libraryErrorMarker.toUtf8().constData());
    return nullptr;
}

namespace iput::daemon {
using namespace Qt::StringLiterals;

class DeviceQueueTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { qDBusRegisterMetaType<Rows>(); }
    void sortOrdersPublished();
    void startupPlaysNotifyDevicesAddedWhileLoading();
    void playSnapshotReloadsAndListsNeverReload();
    void playSnapshotPublicationKeepsNewestAndLastGood();
    void savedLibraryKeyReachesOtherIpodList();
    void cachedArtworkInvalidatesTheStagingView();
    void rejectsPlayCountsChangedDuringRead_data();
    void rejectsPlayCountsChangedDuringRead();
    void invalidatesCommittedPlaylistProjection();
    void repairSurvivesCancelledQueuedSave_data();
    void repairSurvivesCancelledQueuedSave();
    void retirementClearsPendingRepair();
    void staleSessionProbeResumesPendingRepair();
    void keepsFilesUntilSyncFinishes();
    void rejectsExcessQueuedJobsWithBusy();
    void waitingJobsFollowRenames();
    void waitingJobsNeverHitAnotherSong();
    void suppressesDuplicateOpenAfterRestart();
    void activityFencesIdleExit_data();
    void activityFencesIdleExit();
    void ejectRejectedDuringSync();
    void renameAdmissionAndRetainedName();
    void retainsIpodPreferences();
    void ejectCancelsPrepare_data();
    void ejectCancelsPrepare();
    void cancelsWaitingFolderSelection_data();
    void cancelsWaitingFolderSelection();
    void syncAndEjectSharesSyncAdmission();
    void ejectCancelsBackup_data();
    void ejectCancelsBackup();
    void firstSyncChoice_data();
    void firstSyncChoice();
    void cliFirstSync_data();
    void cliFirstSync();
    void syncAndEjectEjectsOnlyAfterSuccessfulSync();
    void syncAndEjectCompletion_data();
    void syncAndEjectCompletion();
    void linkedSettingPublishesProperty();
    void udisksUnavailableBlocksMountedWork();
    void browsesCachedRowsDuringBackgroundWork();
    void tracksGuiOnTheAppId();
    void detachClearsBattery();
    void sessionProbeHold_data();
    void sessionProbeHold();
    void connectPlugActionOrder_data();
    void connectPlugActionOrder();
    void refusedCheckStaysPending_data();
    void refusedCheckStaysPending();
    void refusedAutoSyncStaysPending_data();
    void refusedAutoSyncStaysPending();
    void presenceNeverRescansStaging();
    void staleScanUsesOfflineStaging();
    void problemsSurviveUnrelatedJobs();
    void libraryErrorMarkerGuard_data();
    void libraryErrorMarkerGuard();
    void attachmentProblemsClear_data();
    void attachmentProblemsClear();
    void importSkipRowsRecordTheirJob();
    void successfulRestoreSupersedesJobFailures();
    void recoveryMatchesProblemCategories();
    void recoveredStateSurvivesStagingRefresh();
    void remountKeepsDeviceCachesOnMockDevice();
    void ejectReachesUdisksWithDamagedState();
    void prepareRecoveryOnMockDevice_data();
    void prepareRecoveryOnMockDevice();
    void volumeGateOnMockDevice_data();
    void volumeGateOnMockDevice();

private:
    static void makeReady(DeviceObject &device, JobObject &prepareJob);
};

void DeviceQueueTest::sortOrdersPublished() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    auto bus = QDBusConnection::sessionBus();
    Service service(paths, bus);
    QVERIFY(service.start());
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(dbus::Service)); });
    QCOMPARE(service.property("SortOrders").toStringList(), sortOrders());
}

void DeviceQueueTest::startupPlaysNotifyDevicesAddedWhileLoading() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    Service service(paths, QDBusConnection::sessionBus());
    service.reloadPlays();
    auto *device = service.addDevice(u"000A27000000F00D"_s);
    QVERIFY(device);
    QSignalSpy staging(device, &DeviceObject::StagingChanged);
    QTRY_COMPARE(service.m_pendingCalls, 0);
    QCOMPARE(staging.size(), 1);
}

void DeviceQueueTest::playSnapshotReloadsAndListsNeverReload() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    Service service(paths, QDBusConnection::sessionBus());
    auto *device = service.addDevice(u"000A27000000F00D"_s);
    QVERIFY(device);
    core::DatabaseTrack song;
    song.dbid = 123;
    song.tags = {.title = u"Song"_s, .artists = {u"Artist"_s}, .album = u"Album"_s};
    song.durationMs = 1000;
    song.plays = {5, 0, 200, 0, 100};
    Worker writer;
    QVERIFY(writer.invoke([&] {
        return core::PlayHistory(paths.data + u"/plays.db"_s)
            .observe(device->m_guid, {song}, {{123, {u"id"_s}}}, 300);
    }));
    auto row = trackRow(u"id"_s, song.tags, 1, 1000);
    row.insert(u"added"_s, qint64(80));
    service.m_tracks = {row};
    service.m_libraryVersion = 1;
    row.insert(u"dbid"_s, song.dbid);
    device->m_tracks = {row};
    device->m_stagingVersion = 1;
    QSignalSpy library(&service, &Service::LibraryChanged);
    QSignalSpy staging(device, &DeviceObject::StagingChanged);
    service.reloadPlays();
    QCOMPARE(service.ListLibrary(u"songs"_s, {}).first().value(u"plays"_s).toUInt(), 0u);
    QTRY_COMPARE(service.ListLibrary(u"songs"_s, {}).first().value(u"plays"_s).toUInt(), 5u);
    QCOMPARE(library.size(), 1);
    QCOMPARE(staging.size(), 1);
    QString summary;
    auto fromLibrary = service.BrowseLibrary(u"songs"_s, {}, summary).first();
    QCOMPARE(fromLibrary.value(u"plays"_s).toUInt(), 5u);
    QCOMPARE(fromLibrary.value(u"added"_s).toLongLong(), 80);
    auto fromDevice = device->BrowseStaging(u"songs"_s, {}, summary).first();
    QCOMPARE(fromDevice.value(u"plays"_s).toUInt(), 5u);
    QCOMPARE(fromDevice.value(u"added"_s).toLongLong(), 100);
    QVERIFY(!fromDevice.contains(u"dbid"_s));
    const auto version = service.m_playReloadVersion;
    for (int i = 0; i != 3; ++i) {
        service.ListLibrary(u"songs"_s, {});
        device->ListStaging(u"songs"_s, {});
    }
    QCOMPARE(service.m_playReloadVersion, version);
    QCOMPARE(library.size(), 1);
    QCOMPARE(staging.size(), 1);

    // A second unchanged connection has no playsChanged flag and no invalidation.
    bool changed = true;
    QVERIFY(writer.invoke([&] {
        return core::PlayHistory(paths.data + u"/plays.db"_s)
            .observe(device->m_guid, {song}, {{123, {u"id"_s}}}, 400, nullptr, &changed);
    }));
    QVERIFY(!changed);
    auto *unchanged = service.addJob(u"prepare"_s, device->path());
    bool unchangedFinished = false;
    device->m_callbacks.runWork = [](const auto &, const auto &, const auto &) {
        return WorkResult{};
    };
    device->submit(
        {Operation::Prepare}, unchanged, [device, unchanged, &unchangedFinished](WorkResult out) {
            device->jobFinished(Operation::Prepare, std::move(out), unchanged, false, false);
            unchangedFinished = true;
        });
    QTRY_VERIFY(unchangedFinished);
    QCOMPARE(service.m_playReloadVersion, version);
    QCOMPARE(library.size(), 1);
    QCOMPARE(staging.size(), 1);
    // The observation is committed before failure/cancellation and must still reach consumers.
    for (const auto &code : {u"Failed"_s, u"Cancelled"_s}) {
        ++song.plays.plays;
        QVERIFY(writer.invoke([&] {
            return core::PlayHistory(paths.data + u"/plays.db"_s)
                .observe(device->m_guid, {song}, {{123, {u"id"_s}}}, 500);
        }));
        auto *job = service.addJob(u"prepare"_s, device->path());
        WorkResult out;
        out.playsChanged = true;
        out.result = {code, code};
        const auto before = library.size();
        device->m_callbacks.runWork = [out](const auto &, const auto &, const auto &) {
            return out;
        };
        device->submit({Operation::Prepare}, job, [device, job](WorkResult completed) {
            device->jobFinished(Operation::Prepare, std::move(completed), job, false, false);
        });
        QCOMPARE(library.size(), before); // Never invalidate before the worker publishes.
        QTRY_COMPARE(service.ListLibrary(u"songs"_s, {}).first().value(u"plays"_s).toUInt(),
                     song.plays.plays);
        QCOMPARE(library.size(), before + 1);
        QCOMPARE(staging.size(), library.size());
        QCOMPARE(device->ListStaging(u"songs"_s, {}).first().value(u"plays"_s).toUInt(),
                 song.plays.plays);
        QCOMPARE(service.ListLibrary(u"songs"_s, {}).first().value(u"plays"_s).toUInt(),
                 song.plays.plays);
    }
    // Failed loading is not an empty successful replacement.
    QFile corrupt(paths.data + u"/plays.db"_s);
    QVERIFY(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(corrupt.write("not a database"), qint64(14));
    corrupt.close();
    const auto notifications = library.size();
    QTest::failOnWarning(QRegularExpression(u"^DeviceRecordsUnreadable"_s));
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"^Play history:"_s));
    service.reloadPlays();
    QTRY_COMPARE(service.m_pendingCalls, 0);
    QCOMPARE(library.size(), notifications);
    QCOMPARE(staging.size(), notifications);
    QCOMPARE(service.ListLibrary(u"songs"_s, {}).first().value(u"plays"_s).toUInt(), 7u);
}

void DeviceQueueTest::playSnapshotPublicationKeepsNewestAndLastGood() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    Service service(paths, QDBusConnection::sessionBus());
    auto *device = service.addDevice(u"000A27000000F00D"_s);
    QVERIFY(device);
    QSignalSpy library(&service, &Service::LibraryChanged);
    QSignalSpy staging(device, &DeviceObject::StagingChanged);
    service.m_playReloadVersion = 2;
    service.applyPlaySnapshot(1, core::PlaySnapshot{}, {});
    QCOMPARE(library.size(), 0);
    service.applyPlaySnapshot(2, core::PlaySnapshot{}, {});
    QCOMPARE(library.size(), 1);
    QCOMPARE(staging.size(), 1);
    service.m_playReloadVersion = 3;
    QTest::ignoreMessage(QtWarningMsg, "Play history: unreadable");
    service.applyPlaySnapshot(3, std::nullopt, u"unreadable"_s);
    QCOMPARE(library.size(), 1);
    QCOMPARE(staging.size(), 1);
    // A stale completion after the newer one is also ignored.
    service.applyPlaySnapshot(2, core::PlaySnapshot{}, {});
    QCOMPARE(library.size(), 1);
}

void DeviceQueueTest::savedLibraryKeyReachesOtherIpodList() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    Service service(paths, QDBusConnection::sessionBus());
    auto *first = service.addDevice(u"000A27000000F00D"_s);
    auto *second = service.addDevice(u"000A27000000BEEF"_s);
    QVERIFY(first);
    QVERIFY(second);
    core::DatabaseTrack song;
    song.dbid = 123;
    song.tags = {.title = u"Song"_s, .artists = {u"Artist"_s}, .album = u"Album"_s};
    song.durationMs = 1000;
    song.plays = {5, 0, 200, 0, 100};
    auto otherCopy = song;
    otherCopy.dbid = 456;
    otherCopy.plays.plays = 7;
    Worker writer;
    QVERIFY(writer.invoke([&] {
        const core::PlayHistory history(paths.data + u"/plays.db"_s);
        return history.observe(first->m_guid, {song}, {}, 300) &&
               history.observe(second->m_guid, {otherCopy}, {}, 300);
    }));
    auto row = trackRow(u"new-copy"_s, song.tags, 1, 1000);
    const auto libraryId = u"linked-library-id"_s;
    row.insert(u"libraryIds"_s, QStringList{libraryId});
    second->m_tracks = {row};
    second->m_stagingVersion = 1;
    service.reloadPlays();
    QTRY_COMPARE(service.m_pendingCalls, 0);
    QCOMPARE(second->ListStaging(u"songs"_s, {}).first().value(u"plays"_s).toUInt(), 0u);

    uint shown = 0;
    connect(second, &DeviceObject::StagingChanged, this, [&] {
        shown = second->ListStaging(u"songs"_s, {}).first().value(u"plays"_s).toUInt();
    });
    QSignalSpy firstChanged(first, &DeviceObject::StagingChanged);
    QSignalSpy secondChanged(second, &DeviceObject::StagingChanged);
    const auto before = service.m_playReloadVersion;
    bool changed = false;
    QVERIFY(writer.invoke([&] {
        return core::PlayHistory(paths.data + u"/plays.db"_s)
            .linkLibraryIds(first->m_guid, {{song.dbid, {libraryId}}}, nullptr, &changed);
    }));
    QVERIFY(changed);
    WorkResult saved;
    saved.playsChanged = changed;
    first->m_callbacks.runWork = [saved](const auto &, const auto &, const auto &) {
        return saved;
    };
    bool completed = false;
    first->submit({Operation::Refresh}, nullptr, [&](WorkResult) { completed = true; });
    QTRY_VERIFY(completed);
    QTRY_COMPARE(service.m_pendingCalls, 0);
    QCOMPARE(shown, 7u); // The other consumer rereads only when its signal arrives.
    QCOMPARE(firstChanged.size(), 1);
    QCOMPARE(secondChanged.size(), 1);
    QCOMPARE(service.m_playReloadVersion, before + 1);
}

void DeviceQueueTest::rejectsPlayCountsChangedDuringRead_data() {
    QTest::addColumn<bool>("present");
    QTest::newRow("created") << false;
    QTest::newRow("replaced") << true;
}

void DeviceQueueTest::rejectsPlayCountsChangedDuringRead() {
    QFETCH(bool, present);
    const QTemporaryDir root;
    const QDir mount(root.filePath(u"mount"_s));
    QVERIFY(mount.mkpath(u"iPod_Control/iTunes"_s));
    QVERIFY(mount.mkpath(u"iPod_Control/Music/F00"_s));
    QFile fixture(QFINDTESTDATA("../fixtures/SysInfoExtended"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto raw = fixture.readAll();
    const auto identity = core::parseIdentity(raw);
    QCOMPARE(core::writeIdentityFiles(mount.path(), raw, identity), QString{});
    core::GpodDatabase database;
    QCOMPARE(database.open(mount.path(), core::DatabaseMode::CreateNew, identity.guid), QString{});
    QCOMPARE(database.write(), QString{});
    database.close();
    if (present)
        QVERIFY(iput::test::writePlayCounts(mount.path(), {{1}}));
    bool changed = false;
    int parses = 0;
    beforeParse = [&] {
        // classifyDeviceDatabase parses first; mutate during the catalog's own read.
        if (++parses == 2)
            changed = iput::test::writePlayCounts(mount.path(), {{2}});
    };
    const auto cleanup = qScopeGuard([] { beforeParse = {}; });
    const Paths paths{root.filePath(u"config"_s), root.filePath(u"data"_s),
                      root.filePath(u"cache"_s), root.filePath(u"stage"_s)};
    DeviceWork work(paths, identity.guid);
    work.m_mount = mount.path();
    work.m_staging = std::make_unique<core::StagingFolder>(paths.staging);
    QVERIFY(work.m_staging->initialize({identity.guid, {}, {}}));
    WorkResult out;
    const std::atomic_bool cancel{false};
    const auto result = work.planMountedDevice({Operation::Refresh}, out, cancel, false, {},
                                               [](const Progress &) {});
    QVERIFY(changed);
    QVERIFY(!result.ok());
    QCOMPARE(result.message, u"The iPod database changed while being read"_s);
}

void DeviceQueueTest::invalidatesCommittedPlaylistProjection() {
    QTemporaryDir root;
    const Paths paths{root.path(), root.path(), root.path(), root.path()};
    const auto bus = QDBusConnection::sessionBus();
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(Settings(paths.deviceSettings(guid)).save({{u"setupCompleted"_s, true}}).ok());
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    callbacks.appSettings = [] { return QJsonObject{}; };
    callbacks.pendingCalls = [](int) {};
    callbacks.finishJob = [](JobObject *job, const Result &result) { job->finish(result); };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    JobObject prepare(bus, 900, u"backup"_s, device.path(), [] {}, &device);
    makeReady(device, prepare);
    QVERIFY(device.actions().canSync);
    device.m_stagingVersion = 3;
    device.m_stagingStamp = "old";
    device.m_tracks = {{{u"id"_s, u"Music/old.mp3"_s}}};
    device.m_playlists = {{{u"id"_s, u"Playlists/old.m3u8"_s}}};
    device.m_offlineStaging.emplace();
    device.setProperty("StagingPath", root.filePath(u"stage"_s));
    device.m_stagingLoadEnabled = true;
    WorkResult invalid;
    invalid.stagingInvalidated = true;
    invalid.problems.staging = Rows{{{u"code"_s, u"UnreadableStagingItem"_s}}};
    device.apply(invalid);
    QVERIFY(device.m_stagingInvalidated);
    QCOMPARE(device.m_stagingVersion, 4ULL);
    QVERIFY(device.m_stagingStamp.isEmpty());
    QVERIFY(device.m_tracks.isEmpty());
    QVERIFY(device.m_playlists.isEmpty());
    QVERIFY(!device.m_offlineStaging);
    QVERIFY(!device.property("CanSync").toBool());
    QVERIFY(device.m_refreshScheduled);
    device.m_stagingLoadEnabled = false; // Do not run a synthetic worker after this policy test.
    WorkResult fresh;
    fresh.stagingChanged = true;
    fresh.playlists = {{{u"id"_s, u"Playlists/new.m3u8"_s}}};
    fresh.problems.staging = Rows{};
    device.apply(fresh);
    QVERIFY(!device.m_stagingInvalidated);
    QVERIFY(device.actions().canSync);
    QCOMPARE(device.m_playlists.first().value(u"id"_s).toString(), u"Playlists/new.m3u8"_s);
}

void DeviceQueueTest::libraryErrorMarkerGuard_data() {
    QTest::addColumn<QString>("file");
    QTest::addColumn<int>("code");
    QTest::addColumn<int>("reason");
    QTest::newRow("missing") << QString{} << int(G_FILE_ERROR_NOENT)
                             << int(core::DeviceFailure::DatabaseMissing);
    QTest::newRow("unreadable") << u"iTunesDB"_s << int(G_FILE_ERROR_IO)
                                << int(core::DeviceFailure::DatabaseUnreadable);
    QTest::newRow("permission") << u"iTunesDB"_s << int(G_FILE_ERROR_ACCES)
                                << int(core::DeviceFailure::PermissionDenied);
    QTest::newRow("permission-operation")
        << u"iTunesDB"_s << int(G_FILE_ERROR_PERM) << int(core::DeviceFailure::PermissionDenied);
    QTest::newRow("read-only") << u"iTunesDB"_s << int(G_FILE_ERROR_ROFS)
                               << int(core::DeviceFailure::PermissionDenied);
    QTest::newRow("unsupported") << u"iTunesCDB"_s << int(G_FILE_ERROR_INVAL)
                                 << int(core::DeviceFailure::UnsupportedLayout);
}

void DeviceQueueTest::libraryErrorMarkerGuard() {
    QFETCH(QString, file);
    QFETCH(int, code);
    QFETCH(int, reason);
    const QTemporaryDir root;
    const auto mount = root.filePath(u"private-mount"_s);
    QVERIFY(QDir().mkpath(mount + u"/iPod_Control/iTunes"_s));
    if (!file.isEmpty()) {
        QFile input(mount + u"/iPod_Control/iTunes/"_s + file);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("corrupt database");
    }
    libraryErrorMarker = u"IPUT-LIBRARY-MARKER-secret-diagnostic"_s;
    libraryErrorCode = GFileError(code);
    libraryDiagnostics.clear();
    const auto previous = qInstallMessageHandler(collectLibraryDiagnostic);
    core::GpodDatabase database;
    const auto key = database.open(mount);
    qInstallMessageHandler(previous);
    const auto marker = std::exchange(libraryErrorMarker, {});
    QCOMPARE(key, core::deviceFailureKey(core::DeviceFailure(reason)));
    QVERIFY(libraryDiagnostics.join(u'\n').contains(marker));
    QVERIFY(libraryDiagnostics.join(u'\n').contains(mount));
    const auto result = deviceFailureResult(key, core::DeviceFailure::DatabaseUnreadable);
    QVERIFY(!result.message.contains(marker));
    QVERIFY(!result.message.contains(mount));

    auto bus = QDBusConnection::sessionBus();
    const Paths paths{root.filePath(u"config"_s), root.filePath(u"data"_s), root.path(),
                      root.path()};
    Service service(paths, bus);
    QVERIFY(service.start());
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(dbus::Service)); });
    auto *device = service.addDevice(u"000A27000000F00D"_s);
    device->m_live = std::make_shared<std::atomic_bool>(true);
    device->changeState(DeviceEvent::Attach);
    auto *job = service.addJob(u"backup"_s, device->path());
    WorkResult out;
    out.result = result;
    out.active = true;
    if (core::DeviceFailure(reason) == core::DeviceFailure::DatabaseMissing)
        out.databaseState = core::DeviceDatabaseState::DatabaseMissing;
    else if (core::DeviceFailure(reason) == core::DeviceFailure::DatabaseUnreadable)
        out.databaseState = core::DeviceDatabaseState::DatabaseUnreadable;
    device->jobFinished(Operation::Prepare, out, job, true, false);
    QCOMPARE(job->property("Message").toString(), result.message);
    const auto problems = device->property("Problems").value<Rows>();
    QCOMPARE(problems.size(), 1);
    QCOMPARE(problems.first().value(u"detail"_s).toString(), result.message);
    IPut::Client::NoticeCenter notices;
    notices.observeDeviceStates({{device->path().path(),
                                  {{u"State"_s, device->property("State")},
                                   {u"StatusText"_s, device->property("StatusText")}}}});
    notices.collect({job->path().path(), u"failed"_s, result.code, result.message},
                    {u"Prepare"_s, device->path().path(), u"backup"_s, false, true},
                    bus.baseService());
    QCOMPARE(notices.notices().size(), 1);
    const auto notice = notices.notices().first();
    QVERIFY(!notice.message.contains(marker));
    QVERIFY(!notice.message.contains(mount));
    QVERIFY(!notice.message.contains(result.message));
    QCOMPARE(notice.action, u"show-device"_s);
    QProcess cli;
    cli.setProcessChannelMode(QProcess::MergedChannels);
    cli.start(QStringLiteral(IPUT_TEST_CLI), {u"status"_s, u"--verbose"_s});
    QSignalSpy exited(&cli, &QProcess::finished);
    QVERIFY(exited.wait());
    const auto output = QString::fromUtf8(cli.readAll());
    QCOMPARE(cli.exitCode(), 0);
    QVERIFY2(output.contains(result.message), qPrintable(output));
    QVERIFY(!output.contains(marker));
    QVERIFY(!output.contains(mount));
}

void DeviceQueueTest::attachmentProblemsClear_data() {
    QTest::addColumn<bool>("eject");
    QTest::newRow("unplug") << false;
    QTest::newRow("eject") << true;
}

void DeviceQueueTest::attachmentProblemsClear() {
    QFETCH(bool, eject);
    const QTemporaryDir dir;
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    const QDBusConnection bus(u"attachment-problems"_s);
    DeviceCallbacks callbacks;
    callbacks.finishJob = [](JobObject *, const Result &) {};
    DeviceObject device(bus, paths, u"000A27000000F00D"_s, callbacks, nullptr);
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.changeState(DeviceEvent::Attach);
    JobObject job(bus, 1, u"backup"_s, device.path(), [] {}, nullptr);
    WorkResult prepare;
    prepare.result =
        deviceFailureResult(core::deviceFailureKey(core::DeviceFailure::DatabaseMissing),
                            core::DeviceFailure::DatabaseMissing);
    device.jobFinished(Operation::Prepare, prepare, &job, true, false);
    QVERIFY(!device.property("Problems").value<Rows>().isEmpty());
    QCOMPARE(device.property("Problems").value<Rows>().first().value(u"job"_s).toString(),
             job.path().path());
    const QVariantMap partial{{u"code"_s, u"StageSkipped"_s}, {u"path"_s, u"/host/song"_s}};
    device.m_problems.jobSkips.insert(u"StageSkipped"_s, Rows{partial});
    device.m_problemJobs.insert(u"/host/song"_s, u"/jobs/stage"_s);
    if (eject) {
        device.changeState(DeviceEvent::Eject);
        WorkResult ejected;
        ejected.ejectOutcome = EjectOutcome::PoweredOff;
        device.jobFinished(Operation::Eject, ejected, &job, true, false);
        QCOMPARE(device.property("State").toString(), u"safe-to-unplug"_s);
        QCOMPARE(device.property("StatusText").toString(), u"Safe to unplug"_s);
    } else {
        device.detach();
    }
    const auto retained = device.property("Problems").value<Rows>();
    QCOMPARE(retained.size(), 1);
    QCOMPARE(retained.first().value(u"code"_s).toString(), u"StageSkipped"_s);
    QCOMPARE(retained.first().value(u"job"_s).toString(), u"/jobs/stage"_s);
}

void DeviceQueueTest::cachedArtworkInvalidatesTheStagingView() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    int pending = 0;
    DeviceCallbacks callbacks;
    callbacks.pendingCalls = [&](int change) { pending += change; };
    const QDBusConnection bus(u"artwork-stamp"_s);
    DeviceObject device(bus, paths, u"000A27000000F00D"_s, callbacks, nullptr);
    device.m_stagingStamp = "unchanged media";
    device.artworkReady(true, false);
    QCOMPARE(pending, 1);
    QCOMPARE(device.m_stagingStamp, QByteArray("unchanged media"));
    device.artworkReady(false, true);
    QCOMPARE(pending, 0);
    QVERIFY(device.m_stagingStamp.isEmpty());
}

void DeviceQueueTest::problemsSurviveUnrelatedJobs() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    DeviceCallbacks callbacks;
    callbacks.finishJob = [](JobObject *, const Result &) {};
    const QDBusConnection bus(u"problem-lifetimes"_s);
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    JobObject job(bus, 1, u"backup"_s, device.path(), [] {}, nullptr);
    WorkResult failedPrepare;
    failedPrepare.result = {u"Failed"_s, u"Prepare failed"_s};
    device.jobFinished(Operation::Prepare, failedPrepare, &job, true, false);
    const Rows failure{{{u"code"_s, u"Failed"_s},
                        {u"job"_s, job.path().path()},
                        {u"count"_s, 1u},
                        {u"items"_s, QStringList{}},
                        {u"detail"_s, u"Prepare failed"_s}}};
    QCOMPARE(device.property("Problems").value<Rows>(), failure);
    WorkResult scan;
    scan.stagingChanged = true;
    scan.problems.staging = Rows{};
    device.jobFinished(Operation::Refresh, scan, &job, true, false);
    QCOMPARE(device.property("Problems").value<Rows>(), failure);
    device.jobFinished(Operation::Prepare, {}, &job, true, false);
    QVERIFY(device.property("Problems").value<Rows>().isEmpty());
}

void DeviceQueueTest::successfulRestoreSupersedesJobFailures() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    DeviceCallbacks callbacks;
    callbacks.finishJob = [](JobObject *, const Result &) {};
    const QDBusConnection bus(u"restore-problems"_s);
    DeviceObject device(bus, paths, u"000A27000000F00D"_s, callbacks, nullptr);
    JobObject job(bus, 1, u"restore"_s, device.path(), [] {}, nullptr);
    const Rows unrelated{{{u"code"_s, u"PlaylistEntrySkipped"_s}}};
    WorkResult refresh;
    refresh.problems.staging = unrelated;
    device.jobFinished(Operation::Refresh, refresh, &job, true, false);
    for (const auto op : {Operation::Prepare, Operation::Sync, Operation::Restore}) {
        WorkResult failed;
        failed.result = {u"Failed"_s, u"Job failed"_s};
        device.jobFinished(op, failed, &job, true, false);
    }
    QCOMPARE(device.property("Problems").value<Rows>().size(), 4);
    device.jobFinished(Operation::Restore, {}, &job, true, false);
    QCOMPARE(device.property("Problems").value<Rows>(), unrelated);
}

void DeviceQueueTest::recoveryMatchesProblemCategories() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    const auto path = u"/media/ipod/bad.mp3"_s;
    Settings state(paths.deviceState(guid));
    QJsonObject next;
    next.insert(u"ImportSkipped"_s,
                QJsonArray{QJsonObject{{u"id"_s, u"42"_s},
                                       {u"path"_s, path},
                                       {u"title"_s, u"Broken"_s},
                                       {u"artist"_s, u"Artist"_s},
                                       {u"reason"_s, u"IPUT-STDERR-MARKER-legacy-device"_s}}});
    QVERIFY(state.save(next).ok());
    DeviceCallbacks callbacks;
    callbacks.finishJob = [](JobObject *, const Result &) {};
    const QDBusConnection bus(u"recovery-facts"_s);
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    JobObject job(bus, 1, u"backup"_s, device.path(), [] {}, nullptr);
    const QVariantMap import{
        {u"code"_s, u"ImportSkipped"_s},
        {u"count"_s, 1u},
        {u"items"_s, QStringList{u"42"_s}},
        {u"title"_s, u"Broken / Artist"_s},
        {u"path"_s, path},
        {u"reason"_s, u"Could not read this track during preparation"_s},
        {u"detail"_s, u"Broken / Artist: Could not read this track during preparation"_s}};
    const QVariantMap unreadable{{u"code"_s, u"UnreadableStagingItem"_s}};
    const QVariantMap playlist{{u"code"_s, u"PlaylistEntrySkipped"_s}};
    QVERIFY(device.property("Problems").value<Rows>().isEmpty());
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.changeState(DeviceEvent::Attach);
    WorkResult prepare;
    prepare.properties.insert(u"HasInitialBackup"_s, true);
    prepare.mountedIdentity = prepare.importComplete = prepare.active = true;
    prepare.databaseReadable = true;
    prepare.problems.imports = Rows{import};
    device.jobFinished(Operation::Prepare, prepare, &job, true, false);
    const auto check = [&](const Rows &expected) {
        const auto rows = device.property("Problems").value<Rows>();
        QCOMPARE(rows, expected);
        const bool retry = hasUnreadableStagingItems(rows) ||
                           std::any_of(rows.cbegin(), rows.cend(), [](const auto &row) {
                               return row.value(u"code"_s) == u"ImportSkipped"_s;
                           });
        QCOMPARE(device.property("RecoveryAction").toString(), retry ? u"retry-prepare"_s : u""_s);
    };
    check({import});
    for (const auto op : {Operation::Refresh, Operation::Stage, Operation::StagePaths,
                          Operation::Unstage, Operation::CleanUp, Operation::Edit, Operation::Save,
                          Operation::Backup, Operation::Sync, Operation::Restore}) {
        WorkResult result;
        result.importComplete = true;
        result.problems.staging = Rows{unreadable, playlist};
        device.jobFinished(op, result, &job, true, false);
        check({unreadable, playlist, import});
        device.jobFinished(op, {}, &job, true, false);
        check({unreadable, playlist, import});
        result.problems.staging = Rows{playlist};
        device.jobFinished(op, result, &job, true, false);
        check({playlist, import});
    }
    prepare.problems.imports = Rows{};
    prepare.problems.staging = Rows{unreadable, playlist};
    device.jobFinished(Operation::Prepare, prepare, &job, true, false);
    check({unreadable, playlist});
    prepare.problems.staging = Rows{playlist};
    device.jobFinished(Operation::Prepare, prepare, &job, true, false);
    check({playlist});
    prepare.problems.staging = Rows{};
    device.jobFinished(Operation::Prepare, prepare, &job, true, false);
    check({});
}

void DeviceQueueTest::importSkipRowsRecordTheirJob() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    DeviceCallbacks callbacks;
    callbacks.finishJob = [](JobObject *, const Result &) {};
    const QDBusConnection bus(u"import-skip-jobs"_s);
    DeviceObject device(bus, paths, u"000A27000000F00D"_s, callbacks, nullptr);
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.changeState(DeviceEvent::Attach);
    JobObject first(bus, 1, u"backup"_s, device.path(), [] {}, nullptr);
    JobObject second(bus, 2, u"backup"_s, device.path(), [] {}, nullptr);
    // What Prepare's import returns: this run's skips, and the rows of every recorded skip.
    ImportSkips recorded;
    const auto prepare = [&](quint64 id, const QString &path) {
        WorkResult out;
        out.mountedIdentity = out.active = true;
        out.databaseReadable = true;
        out.imports.skip(QString::number(id), path, u"Track %1"_s.arg(id), u"Unreadable"_s);
        recorded.insert(id, out.imports.skipped.last());
        out.problems.imports = importSkipRows(recorded);
        out.result =
            outcomeResult(out.imports, u"ImportSkipped"_s, 1, OutcomeDetailDestination::Problems);
        return out;
    };
    const auto jobs = [&] {
        QMap<QString, QString> byPath;
        for (const auto &row : device.property("Problems").value<Rows>()) {
            if (row.value(u"code"_s) == u"ImportSkipped"_s)
                byPath.insert(row.value(u"path"_s).toString(), row.value(u"job"_s).toString());
        }
        return byPath;
    };
    device.jobFinished(Operation::Prepare, prepare(7, u"/ipod/F00/A.mp3"_s), &first, true, false);
    QCOMPARE(jobs(), (QMap<QString, QString>{{u"/ipod/F00/A.mp3"_s, first.path().path()}}));
    device.jobFinished(Operation::Prepare, prepare(8, u"/ipod/F01/B.mp3"_s), &second, true, false);
    QCOMPARE(jobs(), (QMap<QString, QString>{{u"/ipod/F00/A.mp3"_s, first.path().path()},
                                             {u"/ipod/F01/B.mp3"_s, second.path().path()}}));
}

void DeviceQueueTest::recoveredStateSurvivesStagingRefresh() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"stage"_s)};
    const auto guid = u"000A27000000F00D"_s;
    const auto statePath = paths.deviceState(guid);
    const auto staging = dir.filePath(u"iPod"_s);
    QVERIFY(Settings(statePath + u".last-good"_s).save({{u"StagingPath"_s, staging}}).ok());
    QFile primary(statePath);
    QVERIFY(primary.open(QIODevice::WriteOnly));
    QCOMPARE(primary.write("{broken"), 7);
    primary.close();

    Rows recovery;
    {
        DeviceWork worker(paths, guid);
        const std::atomic_bool cancel{false};
        const auto refreshed = worker.run({Operation::Refresh}, cancel, [](const Progress &) {});
        QVERIFY2(refreshed.result.ok(), qPrintable(refreshed.result.message));
        QVERIFY(refreshed.problems.stateRecovery.has_value());
        recovery = *refreshed.problems.stateRecovery;
        QCOMPARE(recovery.size(), 1);
        QCOMPARE(recovery.first().value(u"code"_s).toString(), u"StateRecovered"_s);
    }
    Settings primaryAfterRefresh(statePath);
    QVERIFY(primaryAfterRefresh.load().ok());
    QCOMPARE(primaryAfterRefresh.value.value(u"StateRecovered"_s), QJsonValue(true));

    const QDBusConnection bus(u"recovered-state-restart"_s);
    DeviceObject restarted(bus, paths, guid, {}, nullptr);
    QCOMPARE(restarted.property("Problems").value<Rows>(), recovery);
    restarted.m_live = std::make_shared<std::atomic_bool>(true);
    restarted.changeState(DeviceEvent::Attach);
    QCOMPARE(restarted.property("RecoveryAction").toString(), u"retry-prepare"_s);
    QVERIFY(!restarted.property("CanSync").toBool());
    QVERIFY(!restarted.actions().canRestore);
}

void DeviceQueueTest::prepareRecoveryOnMockDevice_data() {
    QTest::addColumn<QString>("fault");
    QTest::newRow("mount") << u"mount"_s;
    QTest::newRow("identity") << u"identity"_s;
    QTest::newRow("unreadable staging item") << u"staging"_s;
}

namespace {
QString commandOutput(const QString &program, const QStringList &args) {
    QProcess process;
    process.start(program, args);
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return {};
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

QString mockPartitionMount() {
    return commandOutput(u"findmnt"_s, {u"-n"_s, u"-o"_s, u"TARGET"_s, u"/dev/sda1"_s});
}

bool udisks(const QString &verb) {
    QProcess process;
    process.start(u"udisksctl"_s, {verb, u"-b"_s, u"/dev/sda1"_s, u"--no-user-interaction"_s});
    return process.waitForFinished(30000) && process.exitStatus() == QProcess::NormalExit &&
           process.exitCode() == 0;
}
} // namespace

void DeviceQueueTest::volumeGateOnMockDevice_data() {
    QTest::addColumn<bool>("unplug");
    QTest::addColumn<QByteArray>("fields");
    QTest::addColumn<QString>("code");
    const QByteArray corrupt("<key>CorruptDataPartition</key><true/>");
    QTest::newRow("corrupt") << false << corrupt << u"DeviceVolumeCorrupt"_s;
    QTest::newRow("wrong-format") << false
                                  << QByteArray("<key>VolumeFormat</key><string>HFS+</string>")
                                  << u"DeviceVolumeWrongFormat"_s;
    QTest::newRow("unplugged-during-probe") << true << corrupt << u"NotConnected"_s;
}

void DeviceQueueTest::volumeGateOnMockDevice() {
    QFETCH(bool, unplug);
    QFETCH(QByteArray, fields);
    QFETCH(QString, code);
    QCOMPARE(QSysInfo::machineHostName(), u"arch-iput"_s);
    QCOMPARE(commandOutput(u"lsblk"_s, {u"-dn"_s, u"-o"_s, u"SERIAL"_s, u"/dev/sda"_s}),
             u"MOCKIPOD0001"_s);
    const bool wasMounted = !mockPartitionMount().isEmpty();
    const auto restoreMount = qScopeGuard([&] {
        if (wasMounted && mockPartitionMount().isEmpty())
            QVERIFY(udisks(u"mount"_s));
        else if (!wasMounted && !mockPartitionMount().isEmpty())
            QVERIFY(udisks(u"unmount"_s));
    });
    const auto guid = u"000A270021397D25"_s;
    Disk disk;
    UdisksWatcher watcher;
    connect(&watcher, &UdisksWatcher::inventory, this, [&](const auto &disks) {
        for (const auto &entry : disks) {
            if (entry.guid == guid && entry.node == u"/dev/sda"_s)
                disk = entry;
        }
    });
    QVERIFY(watcher.start());
    QTRY_VERIFY(!disk.guid.isEmpty());
    disk.identitySource = IdentitySource::Scsi;
    // The mock's DeviceFiles discovery may mount it to obtain the GUID. Start
    // the Prepare under test only after discovery, with the filesystem unmounted.
    if (!mockPartitionMount().isEmpty())
        QVERIFY(udisks(u"unmount"_s));
    QVERIFY(mockPartitionMount().isEmpty());
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    const Paths paths{root.path(), root.path(), root.path(), root.path()};
    const QDBusConnection bus(u"volume-gate-test"_s);
    QObject owner;
    QList<Result> results;
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    callbacks.appSettings = [] { return QJsonObject{}; };
    callbacks.addJob = [&](const QString &kind, const QDBusObjectPath &path) {
        return new JobObject(bus, 1, kind, path, [] {}, &owner);
    };
    callbacks.finishJob = [&](JobObject *job, const Result &result) {
        job->finish(result);
        results.append(result);
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.m_disk = disk;
    device.changeState(DeviceEvent::Attach);
    const auto live = device.m_live;
    device.m_work->m_readSysInfoExtended = [unplug, live, fields](const QString &) {
        if (unplug)
            live->store(false);
        return core::SysInfoReadResult{"<plist><dict>" + fields + "</dict></plist>", {}};
    };
    QVERIFY(device.job(Operation::Prepare) != noObject());
    QTRY_COMPARE(results.size(), 1);
    QCOMPARE(results.first().code, code);
    QVERIFY(mockPartitionMount().isEmpty());
    QVERIFY(device.m_work->m_mount.isEmpty());
    QVERIFY(!device.property("CanSync").toBool());
    if (!unplug) {
        QCOMPARE(results.first().message, deviceReasonText(code));
        const auto problems = device.property("Problems").value<Rows>();
        QCOMPARE(problems.size(), 1);
        QCOMPARE(problems.first().value(u"code"_s).toString(), code);
        QCOMPARE(problems.first().value(u"detail"_s).toString(), results.first().message);
        QVERIFY(!device.m_work->checkMount({Operation::Sync, disk, live}).ok());
    }
}

// A reconnect remounts the iPod's FAT filesystem: every file gets a new inode. Unchanged
// tracks and the iTunesDB catalog must stay cached; only a changed track is read again.
// Writes one test track into the emulator and removes it on every exit.
void DeviceQueueTest::remountKeepsDeviceCachesOnMockDevice() {
    const auto host = QSysInfo::machineHostName();
    if (host != u"arch-iput"_s && host != u"arch-iput-2"_s)
        QSKIP("Requires the project VM's MOCKIPOD0001 emulator");
    QCOMPARE(commandOutput(u"lsblk"_s, {u"-dn"_s, u"-o"_s, u"SERIAL"_s, u"/dev/sda"_s}),
             u"MOCKIPOD0001"_s);
    if (mockPartitionMount().isEmpty())
        QVERIFY(udisks(u"mount"_s));
    const QDir mount(mockPartitionMount());
    QVERIFY(mount.exists(u"iPod_Control/iTunes/iTunesDB"_s));
    const auto relative = u"iPod_Control/Music/F00/IPUTREMT.mp3"_s;
    const auto track = mount.filePath(relative);
    QVERIFY(!QFile::exists(track));
    const auto removeTrack = qScopeGuard([&] {
        if (mockPartitionMount().isEmpty())
            udisks(u"mount"_s);
        QFile::remove(track);
    });
    QFile file(track);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray bytes(64 * 1024, 'x');
    QCOMPARE(file.write(bytes), bytes.size());
    file.close();

    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    qint64 bytesRead = 0;
    const core::StagingMedia media{
        .fingerprint = [&](int fd, qint64 size, const core::FingerprintProgress &report) {
            qint64 last = 0;
            return core::scanFingerprint(fd, size, [&](qint64 total) {
                bytesRead += total - last;
                last = total;
                return report(total);
            });
        }};
    const core::StagingFolder stage(dir.path(), media);
    QVERIFY(stage.initialize({u"000A270021397D25"_s, {}, {}}));
    const auto scan = [&] {
        bytesRead = 0;
        const auto hashes = stage.scanDeviceFingerprints(mount.path(), {track}, {}, {});
        return hashes ? hashes->value(track) : QByteArray{};
    };
    const auto hash = scan();
    QVERIFY(!hash.isEmpty());
    QCOMPARE(bytesRead, bytes.size());
    const auto databaseIdentity =
        core::OpenMediaGeneration(core::classicDatabasePath(mount.path()), true)
            .deviceIdentity(mount.path()); // Closed again: the unmount below needs that.
    QVERIFY(databaseIdentity);
    core::DeviceCatalog catalog{core::deviceCatalogGeneration(mount.path())};
    core::DatabaseTrack row;
    row.mediaPath = track;
    row.dbid = 7;
    row.tags.title = u"Remount"_s;
    catalog.tracks.append(row);
    stage.saveDeviceCatalog(mount.path(), catalog);
    QVERIFY(stage.readDeviceCatalog(mount.path()));

    const auto before = core::FileGeneration::read(track);
    QVERIFY(udisks(u"unmount"_s));
    QVERIFY(mockPartitionMount().isEmpty());
    QVERIFY(udisks(u"mount"_s));
    QCOMPARE(mockPartitionMount(), mount.path());
    const auto after = core::FileGeneration::read(track);
    QVERIFY(before && after);
    // The reconnect really changed the old key: FAT gave the unchanged file a new inode.
    QVERIFY2(!(*before == *after), qPrintable(before->key() + u" == "_s + after->key()));
    QCOMPARE(after->size, before->size);

    const auto remounted = stage.readDeviceCatalog(mount.path());
    QVERIFY(remounted && !remounted->dirty);
    QCOMPARE(scan(), hash);
    QCOMPARE(bytesRead, 0);

    QFile changed(track);
    QVERIFY(changed.open(QIODevice::ReadWrite));
    QVERIFY(changed.setFileTime(QFileInfo(track).lastModified().addSecs(10),
                                QFileDevice::FileModificationTime));
    changed.close();
    QCOMPARE(scan(), hash);
    QCOMPARE(bytesRead, bytes.size());
}

void DeviceQueueTest::ejectReachesUdisksWithDamagedState() {
    const auto baseline = qEnvironmentVariable("IPUT_MOCK_CONTROL_SNAPSHOT");
    if (baseline.isEmpty())
        QSKIP("Requires the project VM's emulator and IPUT_MOCK_CONTROL_SNAPSHOT");
    QCOMPARE(QSysInfo::machineHostName(), u"arch-iput"_s);
    QVERIFY(QFileInfo(baseline + u"/Device/SysInfoExtended"_s).isFile());
    const auto guid = u"000A270021397D25"_s;
    Disk disk;
    UdisksWatcher watcher;
    connect(&watcher, &UdisksWatcher::inventory, this, [&](const auto &disks) {
        for (const auto &entry : disks) {
            if (entry.guid == guid && entry.node == u"/dev/sda"_s &&
                entry.identitySource == IdentitySource::DeviceFiles &&
                !entry.mounts.value(entry.filesystem).isEmpty())
                disk = entry;
        }
    });
    QVERIFY(watcher.start());
    QTRY_VERIFY(!disk.guid.isEmpty());
    const auto mount = disk.mounts.value(disk.filesystem).first();
    QVERIFY(mountId(mount));
    disk.canPowerOff = false; // Test UDisks Unmount without removing the emulator from the VM.
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    QFile primary(paths.deviceState(guid));
    QVERIFY(QDir().mkpath(QFileInfo(primary).absolutePath()));
    QVERIFY(primary.open(QIODevice::WriteOnly));
    QCOMPARE(primary.write("{broken"), 7);
    primary.close();
    DeviceWork worker(paths, guid);
    const std::atomic_bool cancel{false};
    const auto ejected =
        worker.run({Operation::Eject, disk, std::make_shared<std::atomic_bool>(true)}, cancel, {});
    QCOMPARE(ejected.ejectOutcome, std::optional(EjectOutcome::Unmounted));
    QVERIFY(!mountId(mount));
    QVERIFY(primary.open(QIODevice::ReadOnly));
    QCOMPARE(primary.readAll(), QByteArray("{broken"));
    QVERIFY(!QFileInfo::exists(primary.fileName() + u".last-good"_s));
}

// Opt in only on the project VM with the documented emulator and a verified
// disk-backed snapshot of its iPod_Control tree. The normal suite is disk-independent.
void DeviceQueueTest::prepareRecoveryOnMockDevice() {
    const auto baseline = qEnvironmentVariable("IPUT_MOCK_CONTROL_SNAPSHOT");
    if (baseline.isEmpty())
        QSKIP("Requires the project VM's emulator and IPUT_MOCK_CONTROL_SNAPSHOT");
    QFETCH(QString, fault);
    QCOMPARE(QSysInfo::machineHostName(), u"arch-iput"_s);
    QVERIFY(baseline.startsWith(u"/home/tester/iput/mock-baseline/"_s));
    const auto guid = u"000A270021397D25"_s;
    Disk disk;
    UdisksWatcher watcher;
    connect(&watcher, &UdisksWatcher::inventory, this, [&](const auto &disks) {
        for (const auto &entry : disks) {
            if (entry.guid == guid && entry.node == u"/dev/sda"_s &&
                entry.identitySource == IdentitySource::DeviceFiles &&
                !entry.mounts.value(entry.filesystem).isEmpty())
                disk = entry;
        }
    });
    QVERIFY(watcher.start());
    QTRY_VERIFY(!disk.guid.isEmpty());
    const auto identity = QDir(disk.mounts.value(disk.filesystem).first())
                              .filePath(u"iPod_Control/Device/SysInfoExtended"_s);
    const auto heldIdentity = identity + u".prepare-recovery-test"_s;
    QFile source(identity), saved(QDir(baseline).filePath(u"Device/SysInfoExtended"_s));
    QVERIFY(source.open(QIODevice::ReadOnly) && saved.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), saved.readAll());
    source.close();
    QVERIFY(!QFile::exists(heldIdentity));
    const auto restoreIdentity = qScopeGuard([&] {
        if (QFile::exists(heldIdentity))
            QVERIFY(QFile::rename(heldIdentity, identity));
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"stage"_s)};
    // An iPod that finished setup and has its staging folder: connecting it backs it up.
    const auto stagingRoot = QDir(paths.staging).filePath(u"iPod"_s);
    QVERIFY(QDir().mkpath(stagingRoot));
    QVERIFY(Settings(paths.deviceSettings(guid))
                .save({{u"setupCompleted"_s, true}, {u"setupStep"_s, 2}})
                .ok());
    QVERIFY(Settings(paths.deviceState(guid), SettingsFile::DeviceState)
                .save({{u"StagingPath"_s, stagingRoot}})
                .ok());
    const QDBusConnection bus(u"prepare-recovery-test"_s);
    QObject owner;
    QList<JobObject *> jobs;
    QHash<QString, Result> results; // By job path: other jobs may finish in between.
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    callbacks.appSettings = [] { return QJsonObject{}; };
    callbacks.addJob = [&](const QString &kind, const QDBusObjectPath &device) {
        auto *job = new JobObject(bus, quint64(jobs.size()) + 1, kind, device, [] {}, &owner);
        jobs.append(job);
        return job;
    };
    callbacks.finishJob = [&](JobObject *job, const Result &result) {
        job->finish(result);
        results.insert(job->path().path(), result);
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.m_disk = disk;
    device.changeState(DeviceEvent::Attach);
    if (fault == u"mount"_s)
        device.m_disk.filesystem.clear();
    if (fault == u"identity"_s)
        QVERIFY(QFile::rename(identity, heldIdentity));

    const auto prepare = device.job(Operation::Prepare);
    QVERIFY(prepare != noObject());
    QTRY_VERIFY(results.contains(prepare.path()));
    const auto prepared = results.value(prepare.path());
    if (fault != u"staging"_s) {
        QVERIFY(!prepared.ok());
        QCOMPARE(device.property("State").toString(), u"problem"_s);
        if (fault == u"identity"_s) {
            QCOMPARE(prepared.code,
                     core::deviceFailureKey(core::DeviceFailure::IdentityUnavailable));
            QVERIFY(QFile::rename(heldIdentity, identity));
        } else {
            QCOMPARE(prepared.message, deviceReason(core::DeviceFailure::MountNotReady));
        }
        device.m_disk = disk;
    } else {
        QVERIFY2(prepared.ok(), qPrintable(prepared.message));
        // The first successful Prepare starts the automatic backup as its own job.
        QCOMPARE(jobs.size(), 2);
        const auto backup = jobs.last()->path();
        QTRY_VERIFY(results.contains(backup.path()));
        const auto backedUp = results.value(backup.path());
        QVERIFY2(backedUp.ok(), qPrintable(backedUp.message));
        QCOMPARE(device.property("State").toString(), u"ready"_s);
        QVERIFY(device.property("HasInitialBackup").toBool());
        const QDir staging(device.property("StagingPath").toString());
        QVERIFY(staging.mkpath(u"Music"_s));
        const auto path = staging.filePath(u"Music/Prepare recovery.mp3"_s);
        QByteArray error;
        QVERIFY2(
            iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=frequency=600:duration=0.4"_s,
                                u"-c:a"_s, u"libmp3lame"_s, path},
                               error),
            error.constData());
        QVERIFY(QFile::setPermissions(path, {}));
        const auto refresh = device.job(Operation::Refresh);
        QVERIFY(refresh != noObject());
        QTRY_VERIFY(results.contains(refresh.path()));
        QVERIFY(hasUnreadableStagingItems(device.property("Problems").value<Rows>()));
        QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner));
    }

    QCOMPARE(device.property("RecoveryAction").toString(), u"retry-prepare"_s);
    const auto retry = device.Prepare();
    QVERIFY(retry != noObject());
    QTRY_VERIFY(results.contains(retry.path()));
    const auto retried = results.value(retry.path());
    QVERIFY2(retried.ok(), qPrintable(retried.message));
    QCOMPARE(device.property("State").toString(), u"ready"_s);
    QVERIFY(!hasUnreadableStagingItems(device.property("Problems").value<Rows>()));
    QVERIFY(device.property("RecoveryAction").toString().isEmpty());

    if (fault != u"staging"_s) {
        const auto backup = device.Backup();
        QVERIFY(backup != noObject());
        QTRY_VERIFY(results.contains(backup.path()));
        const auto backedUp = results.value(backup.path());
        QVERIFY2(backedUp.ok(), qPrintable(backedUp.message));
    }
    QVERIFY(device.property("HasInitialBackup").toBool());
}

void DeviceQueueTest::detachClearsBattery() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    DeviceObject device(QDBusConnection::sessionBus(), paths, u"000A27000000F00D"_s, callbacks,
                        nullptr);
    QCOMPARE(device.property("BatteryPercent").toInt(), -1);
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.m_batteryPending = device.m_live;
    device.m_batteryTimer.start();
    device.publish(batteryProperties({82, core::BatteryState::Charging}));
    QCOMPARE(device.property("BatteryPercent").toInt(), 82);
    device.detach();
    QCOMPARE(device.property("BatteryPercent").toInt(), -1);
    QCOMPARE(device.property("BatteryState").toString(), u"unknown"_s);
    QVERIFY(device.property("BatteryText").toString().isEmpty());
    QVERIFY(device.property("BatteryDetail").toString().isEmpty());
    QVERIFY(device.property("BatteryIcon").toString().isEmpty());
    QVERIFY(!device.m_batteryPending);
    QVERIFY(!device.m_batteryTimer.isActive());
}

void DeviceQueueTest::tracksGuiOnTheAppId() {
    const auto appName = QString::fromLatin1(dbus::App);
    const auto daemonName = QString::fromLatin1(dbus::Service);
    QVERIFY(daemonName != appName);

    auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    const auto guiConnection = u"gui-presence-test"_s;
    auto gui = QDBusConnection::connectToBus(QDBusConnection::SessionBus, guiConnection);
    const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(guiConnection); });
    QVERIFY(gui.isConnected());
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    Service service(paths, bus);
    QCOMPARE(service.m_appWatcher.watchedServices(), QStringList{appName});
    QVERIFY(gui.registerService(appName));
    const auto releaseGui = qScopeGuard([&] { gui.unregisterService(appName); });
    QVERIFY(service.start());
    const auto releaseDaemon = qScopeGuard([&] { bus.unregisterService(daemonName); });
    QVERIFY(service.m_appOpen);
    QVERIFY(gui.unregisterService(appName));
    QTRY_VERIFY(!service.m_appOpen);
    QVERIFY(gui.registerService(appName));
    QTRY_VERIFY(service.m_appOpen);
}

void DeviceQueueTest::sessionProbeHold_data() {
    QTest::addColumn<QString>("first");
    QTest::newRow("forget first") << u"forget"_s;
    QTest::newRow("completion first") << u"complete"_s;
    QTest::newRow("detach first") << u"detach"_s;
}

void DeviceQueueTest::sessionProbeHold() {
    QFETCH(QString, first);
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    const auto clientName = u"session-probe-client"_s;
    const auto appName = QString::fromLatin1(dbus::App);
    auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, clientName);
    const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(clientName); });
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(Settings(paths.deviceSettings(guid)).save(normalizedDeviceSetup({})).ok());

    QSemaphore release;
    std::atomic_bool entered = false, completed = false;
    QString probedGuid;
    Service service(paths, bus);
    QVERIFY(client.registerService(appName));
    QTRY_VERIFY(service.m_appOpen);
    QPointer<DeviceObject> device = service.addDevice(guid);
    QVERIFY(device);
    device->m_callbacks.probeSession = [&](const Disk &request, const Attachment &, bool) {
        probedGuid = request.guid;
        entered.store(true);
        release.tryAcquire(1, 10000); // Unblock a broken retirement on the test's failure path.
        completed.store(true);
        return WorkResult{};
    };
    const auto unblock = qScopeGuard([&] { release.release(); });
    service.updateDiscovery(true);
    Disk disk;
    disk.guid = guid;
    disk.sequence = 1;
    service.updateInventory({disk});
    QTRY_VERIFY(entered.load());
    QCOMPARE(probedGuid, guid);
    QCOMPARE(service.m_pendingCalls, 1);
    const auto live = device->m_live;

    if (first == u"forget"_s) {
        device->Forget();
        QVERIFY(!completed.load());
        QVERIFY(!service.m_devices.contains(guid));
        QCOMPARE(service.m_pendingCalls, 0);
        QVERIFY(!live->load());
        // Processing deferred destruction must not wait for the probe's barrier.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!completed.load());
        release.release();
        QTRY_VERIFY(!device);
        service.updateInventory({});
    } else {
        if (first == u"detach"_s) {
            service.updateInventory({});
            QCOMPARE(service.m_devices.value(guid), device.data());
            QVERIFY(!live->load());
            QCOMPARE(service.m_pendingCalls, 1);
        }
        release.release();
        QTRY_VERIFY(!device->m_checkingSession);
        QCOMPARE(service.m_pendingCalls, 0);
        if (first == u"complete"_s) {
            device->Forget();
            QTRY_VERIFY(!device);
            service.updateInventory({});
        }
    }
    QVERIFY(completed.load());
    QCOMPARE(service.m_pendingCalls, 0);
    QVERIFY(client.unregisterService(appName));
    QTRY_VERIFY(!service.m_appOpen);
    QVERIFY(service.m_idle.isActive());
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, qApp, [] { QCoreApplication::exit(1); });
    watchdog.start(5000);
    QTimer::singleShot(0, &service, &Service::idleTimeout);
    QCOMPARE(QCoreApplication::exec(), 0);
    QVERIFY(service.m_confirmed);
}

void DeviceQueueTest::browsesCachedRowsDuringBackgroundWork() {
    const auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        QSKIP("Requires a private session bus");
    qDBusRegisterMetaType<Rows>();
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    Settings state(paths.deviceState(guid));
    QVERIFY(state.save({{u"StagingPath"_s, dir.path()}}).ok());
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    QVERIFY(device.exportObject());
    device.m_stagingLoadEnabled = true;
    device.m_playlists = {{{u"id"_s, u"Playlists/Stored.m3u8"_s}, {u"title"_s, u"Stored"_s}}};
    const auto clientName = u"browse-cache-client"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, clientName);
    const auto disconnect =
        qScopeGuard([clientName] { QDBusConnection::disconnectFromBus(clientName); });
    device.m_busy = true;
    auto first = QDBusMessage::createMethodCall(bus.baseService(), device.path().path(),
                                                dbus::DeviceInterface, u"BrowseStaging"_s);
    first.setArguments({u"playlists"_s, QVariantMap{}});
    QDBusPendingCallWatcher beforePublication(client.asyncCall(first));
    QTRY_VERIFY(beforePublication.isFinished());
    QCOMPARE(beforePublication.error().name(), QString(dbus::NotReady));
    QCOMPARE(beforePublication.error().message(), u"The iPod folder is still loading"_s);
    device.m_stagingVersion = 1;
    for (const auto refreshing : {false, true}) {
        // Hold Prepare or Refresh open until both wire replies arrive. A deferred reply
        // cannot complete because only this test releases the background job.
        device.m_busy = true;
        device.m_refreshing = refreshing;
        for (const auto &method : {u"ListStaging"_s, u"BrowseStaging"_s}) {
            auto call = QDBusMessage::createMethodCall(bus.baseService(), device.path().path(),
                                                       dbus::DeviceInterface, method);
            call.setArguments({u"playlists"_s, QVariantMap{}});
            QDBusPendingCallWatcher reply(client.asyncCall(call));
            QTRY_VERIFY(reply.isFinished());
            QVERIFY2(reply.reply().type() == QDBusMessage::ReplyMessage,
                     qPrintable(reply.reply().errorMessage()));
            const auto rows = qdbus_cast<Rows>(reply.reply().arguments().first());
            QCOMPARE(rows.size(), 1);
            QCOMPARE(rows.first().value(u"title"_s).toString(), u"Stored"_s);
            QCOMPARE(reply.reply().arguments().size(), method == u"BrowseStaging"_s ? 2 : 1);
            QVERIFY(device.m_busy);
        }
    }
}

void DeviceQueueTest::activityFencesIdleExit_data() {
    QTest::addColumn<bool>("plug");
    QTest::newRow("request") << false;
    QTest::newRow("plug") << true;
}

void DeviceQueueTest::activityFencesIdleExit() {
    QFETCH(bool, plug);
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto bus = QDBusConnection::sessionBus();
    Service service(paths, bus);
    QVERIFY(service.exportObject());
    std::function<void()> continueExit;
    int exits = 0;
    service.m_exitDaemon = [&] { ++exits; };
    service.m_exitFence = [&](auto done) { continueExit = std::move(done); };
    service.m_graceElapsed = service.m_confirmed = true;
    service.beginIdleExit();
    QVERIFY(continueExit);

    if (plug) {
        Disk disk;
        disk.guid = u"000A27000000F00D"_s;
        disk.sequence = 8;
        emit service.m_watcher.inventory({disk});
        QCOMPARE(service.m_attached, 1);
    } else {
        const auto name = u"idle-exit-client"_s;
        const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
        const auto disconnect = qScopeGuard([name] { QDBusConnection::disconnectFromBus(name); });
        auto message = QDBusMessage::createMethodCall(bus.baseService(), dbus::Root, dbus::Service,
                                                      u"GetSettings"_s);
        QDBusPendingCallWatcher reply(client.asyncCall(message));
        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
    }
    continueExit();
    QCOMPARE(exits, 0);
    QVERIFY(!service.m_exitPending);
}

class PlugApp final : public QDBusVirtualObject {
public:
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &bus) override {
        if (message.member() != u"ActivateAction"_s)
            return false;
        actions.append(message.arguments().at(0).toString());
        return bus.send(message.createReply());
    }
    QStringList actions;
};

void DeviceQueueTest::suppressesDuplicateOpenAfterRestart() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    auto bus = QDBusConnection::sessionBus();
    const auto app = QString::fromLatin1(dbus::App);
    const auto appPath = QString::fromLatin1(dbus::AppPath);
    PlugApp appObject;
    QVERIFY(bus.registerService(app));
    const auto releaseName = qScopeGuard([&] { bus.unregisterService(app); });
    QVERIFY(bus.registerVirtualObject(appPath, &appObject));
    const auto releaseObject = qScopeGuard([&] { bus.unregisterObject(appPath); });
    DeviceCallbacks callbacks;
    callbacks.releaseSessionProbe = [](DeviceObject *) { return true; };
    callbacks.attachmentIsPresent = [](const Disk &, const Attachment &) { return true; };
    const auto check = [&](quint64 sequence) {
        DeviceObject device(bus, paths, u"000A27000000F00D"_s, callbacks, nullptr);
        device.m_disk.sequence = sequence;
        device.m_live = std::make_shared<std::atomic_bool>(true);
        device.m_waitForGui = true;
        device.sessionChecked(device.m_live, WorkResult{.graphical = true});
    };
    check(7);
    QTRY_COMPARE(appObject.actions.size(), 1);
    check(7);
    check(8);
    QTRY_COMPARE(appObject.actions.size(), 2);
    QCoreApplication::processEvents();
    QCOMPARE(appObject.actions, (QStringList{u"show-device"_s, u"show-device"_s}));
}

void DeviceQueueTest::rejectsExcessQueuedJobsWithBusy() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto bus = QDBusConnection::sessionBus();
    QObject jobs;
    quint64 exported = 0;
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    callbacks.addJob = [&](const QString &kind, const QDBusObjectPath &device) {
        return new JobObject(bus, ++exported, kind, device, [] {}, &jobs);
    };
    DeviceObject device(bus, paths, u"000A27000000F00D"_s, callbacks, nullptr);
    QVERIFY(device.exportObject());
    device.m_syncRunning = true;
    for (qsizetype i = 0; i < pendingJobsPerDevice; ++i)
        QVERIFY(device.Stage({u"track"_s}).path() != u"/"_s);
    QCOMPARE(exported, quint64(pendingJobsPerDevice));

    const auto name = u"admission-test-client"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
    const auto disconnect = qScopeGuard([name] { QDBusConnection::disconnectFromBus(name); });
    auto call = QDBusMessage::createMethodCall(bus.baseService(), device.path().path(),
                                               dbus::DeviceInterface, u"Stage"_s);
    call.setArguments({QStringList{u"one-too-many"_s}});
    QDBusPendingCallWatcher reply(client.asyncCall(call));
    QTRY_VERIFY(reply.isFinished());
    QCOMPARE(reply.error().name(), dbus::ErrorPrefix + u"Busy"_s);
    QCOMPARE(exported, quint64(pendingJobsPerDevice));
}

void DeviceQueueTest::keepsFilesUntilSyncFinishes() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"stage"_s)};
    const auto restoreEnv = qScopeGuard([original = qgetenv("XDG_DATA_HOME")] {
        if (original.isNull())
            qunsetenv("XDG_DATA_HOME");
        else
            qputenv("XDG_DATA_HOME", original);
    });
    QVERIFY(QDir().mkpath(paths.data));
    QVERIFY(qputenv("XDG_DATA_HOME", QFile::encodeName(paths.data)));
    const auto guid = u"000A27000000F00D"_s;
    const auto root = dir.filePath(u"Device"_s);
    Settings state(paths.deviceState(guid));
    core::StagingFolder staging(root);
    QVERIFY(staging.initialize({guid, {}, {}}));
    const auto list = staging.stagePlaylist(u"Stay until sync ends"_s, {});
    QVERIFY(list);
    QVERIFY(state.save({{u"StagingPath"_s, root}, {u"PlaylistIds"_s, QJsonObject{{*list, u"7"_s}}}})
                .ok());
    const auto playlist = QDir(root).filePath(*list);

    const QDBusConnection bus(u"device-queue-test"_s);
    QObject owner;
    QList<JobObject *> jobs;
    QStringList finished;
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    callbacks.pendingCalls = [](int) {};
    callbacks.appSettings = [] { return QJsonObject{}; };
    callbacks.addJob = [&](const QString &kind, const QDBusObjectPath &device) {
        auto *job = new JobObject(bus, quint64(jobs.size()) + 1, kind, device, [] {}, &owner);
        jobs.append(job);
        return job;
    };
    bool presentAtSyncFinish = false;
    callbacks.finishJob = [&](JobObject *job, const Result &result) {
        const auto kind = job->property("Kind").toString();
        if (kind == u"sync"_s)
            presentAtSyncFinish = QFile::exists(playlist);
        finished.append(kind);
        job->finish(result);
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    auto *sync = callbacks.addJob(u"sync"_s, device.path());
    // Exercise scheduling, not mount admission: the worker fails safely at the backup gate.
    device.startJob({Operation::Sync, {}, {}, sync, false});
    const auto stage = device.Stage({u"missing-library-id"_s});
    const auto remove = device.Unstage({*list});
    const auto save = device.SaveToLibrary({*list}, dir.filePath(u"library"_s));
    const auto document = staging.getPlaylist(*list);
    QVERIFY(document);
    const auto edit = device.SavePlaylist(*list, document->revision, u"Cancelled rename"_s, {});
    QCOMPARE(jobs.size(), 5);
    QCOMPARE(stage.path(), jobs[1]->path().path());
    QCOMPARE(remove.path(), jobs[2]->path().path());
    QCOMPARE(save.path(), jobs[3]->path().path());
    QCOMPARE(edit.path(), jobs[4]->path().path());
    for (auto i : {1, 2, 3, 4})
        QCOMPARE(jobs[i]->property("State").toString(), u"queued"_s);
    jobs[1]->Cancel();
    jobs[3]->Cancel();
    jobs[4]->Cancel();
    QVERIFY(QFile::exists(playlist));
    QTRY_COMPARE(finished.size(), 5);
    QCOMPARE(finished,
             (QStringList{u"sync"_s, u"stage"_s, u"unstage"_s, u"save-to-library"_s, u"edit"_s}));
    QVERIFY(presentAtSyncFinish);
    QVERIFY(!QFile::exists(playlist));
    QCOMPARE(jobs[2]->property("State").toString(), u"done"_s);
    QCOMPARE(jobs[1]->property("State").toString(), u"cancelled"_s);
    QCOMPARE(jobs[3]->property("State").toString(), u"cancelled"_s);
    QCOMPARE(jobs[4]->property("State").toString(), u"cancelled"_s);
    QVERIFY(!QFile::exists(QDir(root).filePath(u"Playlists/Cancelled rename.m3u8"_s)));
    const auto token = jobs[2]->property("UndoToken").toString();
    QVERIFY(!token.isEmpty());
    QCOMPARE(device.property("UndoToken").toString(), token);
    const auto removed = device.ListStaging(u"playlists"_s, {});
    QCOMPARE(removed.size(), 1);
    QCOMPARE(removed.first().value(u"state"_s), u"will-be-removed"_s);
    QCOMPARE(removed.first().value(u"undoToken"_s), token);
    QVERIFY(removed.first().value(u"canUndo"_s).toBool());
    QSignalSpy stagingChanged(&device, &DeviceObject::StagingChanged);
    QSignalSpy targetChanged(&device, &DeviceObject::LibraryTargetChanged);
    QString revision;
    device.GetSettings(revision);
    QVERIFY(!device.UpdateSettings(revision, uR"({"name":"Renamed"})"_s).isEmpty());
    QVERIFY(device.property("UndoText").toString().contains(u"Renamed"_s));
    QCOMPARE(stagingChanged.size(), 0);
    QCOMPARE(targetChanged.size(), 1);
    device.UndoUnstage(token);
    QTRY_VERIFY(QFile::exists(playlist) && device.property("UndoToken").toString().isEmpty());
    const auto restored = device.ListStaging(u"playlists"_s, {});
    QCOMPARE(restored.size(), 1);
    QVERIFY(!restored.first().value(u"canUndo"_s).toBool());
}

void DeviceQueueTest::ejectRejectedDuringSync() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    QObject owner;
    QList<JobObject *> jobs;
    QStringList completed;
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    callbacks.appSettings = [] { return QJsonObject{}; };
    callbacks.addJob = [&](const QString &kind, const QDBusObjectPath &device) {
        auto *job = new JobObject(bus, quint64(jobs.size()) + 1, kind, device, [] {}, &owner);
        jobs.append(job);
        return job;
    };
    callbacks.finishJob = [&](JobObject *job, const Result &result) {
        completed.append(job->property("Kind").toString());
        job->finish(result);
    };
    QSemaphore finishSync;
    callbacks.runWork = [&](const auto &, const auto &cancel, const auto &) {
        finishSync.acquire();
        WorkResult out;
        if (cancel.load())
            out.result = cancelled();
        return out;
    };
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(Settings(paths.deviceSettings(guid)).save({{u"setupCompleted"_s, true}}).ok());
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] { finishSync.release(2); });
    QVERIFY(device.exportObject());
    JobObject prepare(bus, 100, u"backup"_s, device.path(), [] {}, nullptr);
    makeReady(device, prepare);
    completed.clear();
    QVERIFY(device.property("CanEject").toBool());
    QVERIFY(device.Sync() != noObject());
    const auto clientName = u"eject-during-sync"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, clientName);
    const auto disconnect =
        qScopeGuard([clientName] { QDBusConnection::disconnectFromBus(clientName); });
    QDBusPendingCallWatcher eject(client.asyncCall(QDBusMessage::createMethodCall(
        bus.baseService(), device.path().path(), dbus::DeviceInterface, u"Eject"_s)));
    QTRY_VERIFY(eject.isFinished());
    QCOMPARE(eject.error().name(), dbus::ErrorPrefix + u"Busy"_s);
    QCOMPARE(eject.error().message(), u"Eject is unavailable while a sync is running"_s);
    QVERIFY(!device.property("CanEject").toBool());
    QCOMPARE(jobs.size(), 1);
    QVERIFY(!jobs.first()->cancel->load());
    finishSync.release();
    QTRY_COMPARE(jobs.first()->property("State").toString(), u"done"_s);
    QCOMPARE(completed, QStringList{u"sync"_s});
    QVERIFY(device.property("CanEject").toBool());
}

namespace {
struct JobLog {
    QObject owner;
    QList<JobObject *> jobs;
    QStringList finished;
    DeviceCallbacks callbacks(const QDBusConnection &bus) {
        DeviceCallbacks out;
        out.activity = [] {};
        out.pendingCalls = [](int) {};
        out.appSettings = [] { return QJsonObject{}; };
        out.addJob = [this, bus](const QString &kind, const QDBusObjectPath &device) {
            auto *job = new JobObject(bus, quint64(jobs.size()) + 1, kind, device, [] {}, &owner);
            jobs.append(job);
            return job;
        };
        out.finishJob = [this](JobObject *job, const Result &result) {
            if (jobs.contains(job)) // Jobs the device exported, not test-made stand-ins.
                finished.append(job->property("Kind").toString());
            job->finish(result);
        };
        return out;
    }
    QStringList kinds() const {
        QStringList out;
        for (const auto *job : jobs)
            out.append(job->property("Kind").toString());
        return out;
    }
};

void saveCompletedSetup(const Paths &paths, const QString &guid) {
    QVERIFY(Settings(paths.deviceSettings(guid))
                .save({{u"setupCompleted"_s, true}, {u"setupStep"_s, 2}})
                .ok());
}
} // namespace

// Ready as after a successful attach preparation: mounted, verified, imported.
void DeviceQueueTest::makeReady(DeviceObject &device, JobObject &prepareJob) {
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.changeState(DeviceEvent::Attach);
    WorkResult prepare;
    prepare.properties.insert(u"HasInitialBackup"_s, true);
    prepare.mountedIdentity = prepare.importComplete = prepare.active = true;
    prepare.databaseReadable = true;
    prepare.explicitPrepare = true;
    device.jobFinished(Operation::Prepare, prepare, &prepareJob, true, false);
}

void DeviceQueueTest::retainsIpodPreferences() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"staging"_s)};
    const auto bus = QDBusConnection::sessionBus();
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(Settings(paths.deviceState(guid), SettingsFile::DeviceState)
                .save({{u"IpodTimeZone"_s, u"Los Angeles"_s}, {u"IpodLanguage"_s, u"English"_s}})
                .ok());
    JobLog log;
    DeviceObject device(bus, paths, guid, log.callbacks(bus), nullptr);
    QVERIFY(device.exportObject());
    QCOMPARE(device.property("IpodTimeZone").toString(), u"Los Angeles"_s);
    QCOMPARE(device.property("IpodLanguage").toString(), u"English"_s);
    const auto clientName = u"ipod-facts-client"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, clientName);
    const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(clientName); });
    auto call = QDBusMessage::createMethodCall(bus.baseService(), device.path().path(),
                                               u"org.freedesktop.DBus.Properties"_s, u"GetAll"_s);
    call.setArguments({QString::fromLatin1(dbus::DeviceInterface)});
    QDBusPendingCallWatcher reply(client.asyncCall(call));
    QTRY_VERIFY(reply.isFinished());
    QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
    const auto properties = qdbus_cast<QVariantMap>(reply.reply().arguments().first());
    QCOMPARE(properties.value(u"IpodTimeZone"_s).toString(), u"Los Angeles"_s);
    QCOMPARE(properties.value(u"IpodLanguage"_s).toString(), u"English"_s);
    JobObject prepare(bus, 100, u"prepare"_s, device.path(), [] {}, nullptr);
    WorkResult out;
    out.properties = {{u"IpodTimeZone"_s, u"California"_s}, {u"IpodLanguage"_s, QString()}};
    out.explicitPrepare = true;
    device.jobFinished(Operation::Prepare, out, &prepare, true, false);
    QCOMPARE(device.property("IpodTimeZone").toString(), u"California"_s);
    QCOMPARE(device.property("IpodLanguage").toString(), QString());
    device.detach();
    QCOMPARE(device.property("IpodTimeZone").toString(), u"California"_s);
    QCOMPARE(device.property("IpodLanguage").toString(), QString());
}

void DeviceQueueTest::renameAdmissionAndRetainedName() {
    const QTemporaryDir dir;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"staging"_s)};
    const auto bus = QDBusConnection::sessionBus();
    const auto guid = u"000A27000000F00D"_s;
    saveCompletedSetup(paths, guid);
    QVERIFY(Settings(paths.deviceState(guid), SettingsFile::DeviceState)
                .save({{u"IpodName"_s, u"Old iPod"_s}})
                .ok());
    JobLog log;
    auto callbacks = log.callbacks(bus);
    QSemaphore finish;
    std::atomic_bool entered = false;
    QString argument;
    callbacks.runWork = [&](const DeviceRequest &request, const auto &, const auto &) {
        argument = request.argument;
        entered = true;
        finish.acquire();
        WorkResult out;
        if (request.operation == Operation::RenameIpod)
            out.properties.insert(u"IpodName"_s, request.argument);
        return out;
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] { finish.release(3); });
    QCOMPARE(device.property("IpodName").toString(), u"Old iPod"_s);
    QVERIFY(!device.property("CanRenameIpod").toBool());
    JobObject prepare(bus, 100, u"backup"_s, device.path(), [] {}, nullptr);
    makeReady(device, prepare);
    QVERIFY(device.property("CanRenameIpod").toBool());
    QVERIFY(device.RenameIpod(u" \t "_s) == noObject());
    QVERIFY(device.RenameIpod(QString::fromUtf16(u"Bad\0name", 8)) == noObject());
    QVERIFY(log.jobs.isEmpty());
    QVERIFY(device.RenameIpod(u" Blue iPod "_s) != noObject());
    QTRY_VERIFY(entered.load());
    QCOMPARE(argument, u"Blue iPod"_s);
    QCOMPARE(log.jobs.last()->property("Kind").toString(), u"rename-ipod"_s);
    QVERIFY(!device.property("CanRenameIpod").toBool());
    QVERIFY(device.Sync() == noObject());
    QVERIFY(device.RenameIpod(u"Another"_s) == noObject());
    finish.release();
    QTRY_COMPARE(log.jobs.last()->property("State").toString(), u"done"_s);
    QCOMPARE(device.property("IpodName").toString(), u"Blue iPod"_s);
    QVERIFY(device.property("CanRenameIpod").toBool());
    entered = false;
    QVERIFY(device.Sync() != noObject());
    QTRY_VERIFY(entered.load());
    QVERIFY(device.RenameIpod(u"Another"_s) == noObject());
    QCOMPARE(log.jobs.size(), 2);
    finish.release();
    QTRY_COMPARE(log.jobs.last()->property("State").toString(), u"done"_s);
    device.detach();
    QVERIFY(!device.property("CanRenameIpod").toBool());
    QCOMPARE(device.property("IpodName").toString(), u"Blue iPod"_s);
}

// Real files: whatever waits behind a Fix that renames its song still finds that song.
void DeviceQueueTest::waitingJobsFollowRenames() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.path()};
    const QDir root(dir.filePath(u"staging"_s));
    QVERIFY(root.mkpath(u"Music/@Uploader/Unknown Album"_s));
    QVERIFY(core::StagingFolder(root.path()).initialize({guid, {}, {}}));
    const auto addSong = [&root](const QString &title) {
        const auto id = u"Music/@Uploader/Unknown Album/00 %1.mp3"_s.arg(title);
        const auto path = root.filePath(id);
        core::TrackTags tags;
        tags.artists = {u"@Uploader"_s};
        tags.title = title;
        QByteArray error;
        const bool added =
            iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s, path},
                               error) &&
            core::writeTags(path, tags);
        return added ? id : QString();
    };
    const auto old = addSong(u"TITLE GOES HERE!!!"_s), other = addSong(u"OTHER SONG!!!"_s);
    QVERIFY(!old.isEmpty() && !other.isEmpty());
    const auto library = dir.filePath(u"library"_s);
    QVERIFY(QDir().mkpath(library));
    QVERIFY(core::LibraryIndex(paths.library()).scanFolder(library, core::FolderKind::Music));
    QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, root.path()}}).ok());

    const auto bus = QDBusConnection::sessionBus();
    JobLog log;
    auto callbacks = log.callbacks(bus);
    callbacks.appSettings = [] {
        return QJsonObject{{u"artistAliases"_s, QJsonObject{{u"@uploader"_s, u"Known"_s}}}};
    };
    DeviceWork worker(paths, guid);
    QSemaphore entered, release;
    std::atomic_bool hold = true;
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &cancel,
                            const Report &report) {
        if (hold.exchange(false)) {
            entered.release();
            release.acquire();
        }
        return worker.run(request, cancel, report);
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] { release.release(); });
    const std::atomic_bool cancel{false};
    device.m_tracks = worker.run({Operation::Refresh}, cancel, [](const Progress &) {}).tracks;
    QCOMPARE(device.m_tracks.size(), 2);

    QVERIFY(device.CleanUp(u"items"_s, {old}) != noObject());
    QTRY_VERIFY(entered.available());
    QVERIFY(device.CleanUp(u"items"_s, {old}) != noObject());
    QVERIFY(device.EditItem(old, {{u"title"_s, u"Edited"_s}}) != noObject());
    QVERIFY(device.SaveToLibrary({old}, library) != noObject());
    QVERIFY(device.SavePlaylist({}, {}, u"Mix"_s, {old}) != noObject());
    QVERIFY(device.job(Operation::Unstage, {old}) != noObject());
    QVERIFY(device.CleanUp(u"items"_s, {u"@Uploader"_s}) != noObject()); // Only `other` is left.
    QVERIFY(device.job(Operation::Unstage, {old}) != noObject());        // Already done.
    release.release();
    const auto finished = [](const JobObject *job) {
        const auto state = job->property("State").toString();
        return state != u"queued"_s && state != u"running"_s;
    };
    QCOMPARE(log.jobs.size(), 8);
    for (const auto *job : std::as_const(log.jobs)) {
        QTRY_VERIFY(finished(job));
        QVERIFY2(job->property("State") == u"done"_s,
                 qPrintable(job->property("Kind").toString() + u": "_s +
                            job->property("Message").toString()));
    }
    const auto files = [](const QString &path) {
        QStringList names;
        for (QDirIterator it(path, {u"*.mp3"_s}, QDir::Files, QDirIterator::Subdirectories);
             it.hasNext();)
            names.append(it.next());
        return names;
    };
    QCOMPARE(files(library).size(), 1);
    QVERIFY(files(library).first().contains(u"Edited"_s));
    QCOMPARE(files(root.filePath(u"Music"_s)).size(), 1);
    QVERIFY(!root.exists(other)); // Fixed, and so renamed.
    QTRY_COMPARE(device.m_tracks.size(), 1);
    QCOMPARE(device.m_tracks.first().value(u"artist"_s).toString(), u"Known"_s);

    // Work whose only song left meanwhile says so.
    QTRY_VERIFY(!device.m_busy);
    hold = true;
    const auto last = device.m_tracks.first().value(u"id"_s).toString();
    QVERIFY(device.job(Operation::Unstage, {last}) != noObject());
    QTRY_COMPARE(entered.available(), 2);
    QVERIFY(device.CleanUp(u"items"_s, {last}) != noObject());
    QVERIFY(device.EditItem(last, {{u"title"_s, u"Late"_s}}) != noObject());
    QVERIFY(device.SaveToLibrary({last}, library) != noObject());
    release.release();
    for (const auto *job : log.jobs.last(3)) {
        QTRY_VERIFY(finished(job));
        QCOMPARE(job->property("Message").toString(), songsGone().message);
    }
}

// A removed song's name can be taken by another one. Waiting jobs mean the song, not the name.
void DeviceQueueTest::waitingJobsNeverHitAnotherSong() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto bus = QDBusConnection::sessionBus();
    const auto removed = u"Music/A/B/01 Removed.mp3"_s, other = u"Music/A/B/02 Other.mp3"_s,
               later = u"Music/A/B/03 Later.mp3"_s;
    JobLog log;
    auto callbacks = log.callbacks(bus);
    QSemaphore release;
    QMutex mutex;
    QList<QStringList> seen;
    const QList<StagingMoves> moves{
        {}, {}, {{removed, {}}}, {{other, removed}}, {{removed, later}}};
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &,
                            const Report &) {
        qsizetype index;
        {
            const QMutexLocker lock(&mutex);
            index = seen.size();
            seen.append(request.ids);
        }
        if (index == 0)
            release.acquire();
        WorkResult out;
        out.stagingMoves = moves.value(index);
        return out;
    };
    DeviceObject device(bus, paths, u"000A27000000F00D"_s, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] { release.release(); });
    const QVariantMap edit{{u"title"_s, u"Title"_s}};
    QVERIFY(device.EditItem(other, edit) != noObject());
    QVERIFY(device.EditItem(removed, edit) != noObject());
    QVERIFY(device.job(Operation::Unstage, {removed}) != noObject());
    QVERIFY(device.EditItem(other, edit) != noObject()); // Takes the removed song's name,
    QVERIFY(device.EditItem(other, edit) != noObject()); // then gets another one.
    QVERIFY(device.job(Operation::Unstage, {removed}) != noObject());
    release.release();
    QTRY_COMPARE(log.finished.size(), 6);
    const QMutexLocker lock(&mutex);
    QCOMPARE(seen, (QList<QStringList>{{other}, {removed}, {removed}, {other}, {removed}, {}}));
}

void DeviceQueueTest::repairSurvivesCancelledQueuedSave_data() {
    QTest::addColumn<bool>("repairSucceeds");
    QTest::newRow("fresh-projection") << true;
    QTest::newRow("failed-repair-does-not-loop") << false;
}

void DeviceQueueTest::repairSurvivesCancelledQueuedSave() {
    QFETCH(bool, repairSucceeds);
    QTemporaryDir root;
    const Paths paths{root.path(), root.path(), root.path(), root.path()};
    const auto guid = u"000A27000000F00D"_s;
    saveCompletedSetup(paths, guid);
    const auto bus = QDBusConnection::sessionBus();
    JobLog log;
    auto callbacks = log.callbacks(bus);
    QSemaphore firstEntered, releaseFirst, secondEntered, releaseSecond;
    std::atomic_int saves{0}, repairs{0};
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &cancel,
                            const Report &) {
        WorkResult result;
        if (request.operation == Operation::SavePlaylist) {
            if (++saves == 1) {
                firstEntered.release();
                releaseFirst.acquire();
                result.stagingInvalidated = true;
            } else {
                secondEntered.release();
                releaseSecond.acquire();
                result.result =
                    cancel.load() ? cancelled() : Result{u"Failed"_s, u"Expected cancellation"_s};
            }
        } else if (request.operation == Operation::Refresh) {
            ++repairs;
            if (repairSucceeds) {
                result.stagingChanged = true;
                result.playlists = {{{u"id"_s, u"Playlists/Committed.m3u8"_s}}};
            } else {
                result.result = {u"Failed"_s, u"Still unavailable"_s};
            }
        }
        return result;
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] {
        releaseFirst.release();
        releaseSecond.release();
    });
    JobObject prepare(bus, 900, u"backup"_s, device.path(), [] {}, &device);
    makeReady(device, prepare);
    device.setProperty("StagingPath", root.path());
    device.m_stagingLoadEnabled = true;
    QVERIFY(device.SavePlaylist({}, {}, u"First"_s, {}) != noObject());
    QTRY_VERIFY(firstEntered.available());
    QVERIFY(device.SavePlaylist({}, {}, u"Second"_s, {}) != noObject());
    releaseFirst.release();
    QTRY_VERIFY(secondEntered.available());
    QTRY_VERIFY(!device.m_refreshScheduled && device.m_busy);
    QVERIFY(device.m_stagingInvalidated);
    QCOMPARE(repairs.load(), 0);
    log.jobs.at(1)->Cancel();
    releaseSecond.release();
    QTRY_COMPARE(log.jobs.at(1)->property("State").toString(), u"cancelled"_s);
    QTRY_COMPARE(repairs.load(), 1);
    QTRY_VERIFY(!device.m_busy && !device.m_checkingStaging);
    QCOMPARE(device.m_stagingInvalidated, !repairSucceeds);
    QVERIFY(!device.m_refreshScheduled);
    if (repairSucceeds) {
        QCOMPARE(device.m_playlists.first().value(u"id"_s).toString(),
                 u"Playlists/Committed.m3u8"_s);
        QVERIFY(device.actions().canSync);
    }
    device.m_stagingLoadEnabled = false;
}

void DeviceQueueTest::retirementClearsPendingRepair() {
    QTemporaryDir root;
    const Paths paths{root.path(), root.path(), root.path(), root.path()};
    const auto guid = u"000A27000000F00D"_s;
    saveCompletedSetup(paths, guid);
    JobLog log;
    const auto bus = QDBusConnection::sessionBus();
    QPointer<DeviceObject> device = new DeviceObject(bus, paths, guid, log.callbacks(bus), nullptr);
    device->m_stagingInvalidated = true;
    device->m_refreshScheduled = true;
    device->m_stagingLoadEnabled = true;
    device->retire();
    QVERIFY(!device->m_stagingInvalidated);
    QVERIFY(!device->m_refreshScheduled);
    WorkResult late;
    late.stagingInvalidated = true;
    device->apply(late);
    QVERIFY(!device->m_stagingInvalidated);
    QVERIFY(!device->m_refreshScheduled);
    QTRY_VERIFY(!device);
}

void DeviceQueueTest::staleSessionProbeResumesPendingRepair() {
    QTemporaryDir root;
    const Paths paths{root.path(), root.path(), root.path(), root.path()};
    const auto guid = u"000A27000000F00D"_s;
    saveCompletedSetup(paths, guid);
    JobLog log;
    const auto bus = QDBusConnection::sessionBus();
    auto callbacks = log.callbacks(bus);
    callbacks.releaseSessionProbe = [](DeviceObject *) { return true; };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    device.setProperty("StagingPath", root.path());
    device.m_stagingLoadEnabled = true;
    device.m_checkingSession = true;
    device.invalidateStaging();
    QVERIFY(!device.m_refreshScheduled);
    const auto version = device.m_stagingVersion;
    WorkResult stale;
    stale.stagingChanged = true;
    stale.playlists = {{{u"id"_s, u"Playlists/stale.m3u8"_s}}};
    device.sessionChecked(std::make_shared<std::atomic_bool>(true), stale);
    QVERIFY(device.m_stagingInvalidated);
    QVERIFY(device.m_refreshScheduled);
    QCOMPARE(device.m_stagingVersion, version);
    QVERIFY(device.m_playlists.isEmpty());
    device.m_stagingLoadEnabled = false;
}

void DeviceQueueTest::cancelsWaitingFolderSelection_data() {
    QTest::addColumn<bool>("eject");
    QTest::newRow("cancel") << false;
    QTest::newRow("eject") << true;
}

void DeviceQueueTest::cancelsWaitingFolderSelection() {
    QFETCH(bool, eject);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    const auto bus = QDBusConnection::sessionBus();
    const auto guid = u"000A27000000F00D"_s;
    saveCompletedSetup(paths, guid);
    JobLog log;
    auto callbacks = log.callbacks(bus);
    std::function<void(Result)> late;
    callbacks.prepareLibrarySelection = [&](const DeviceRequest &, auto done) {
        late = std::move(done);
    };
    std::atomic_int stages{0}, ejects{0};
    callbacks.runWork = [&](const DeviceRequest &request, const auto &, const auto &) {
        if (request.operation == Operation::Stage)
            ++stages;
        if (request.operation == Operation::Eject)
            ++ejects;
        return WorkResult{};
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    JobObject ready(bus, 100, u"backup"_s, device.path(), [] {}, nullptr);
    makeReady(device, ready);
    device.m_disk.filesystem = u"/fake/partition"_s;
    device.m_disk.mounts.insert(device.m_disk.filesystem, {dir.path()});
    QVERIFY(device.Stage({dir.filePath(u"Folder"_s)}) != noObject());
    QVERIFY(late);
    auto *stage = log.jobs.first();
    QSignalSpy finished(stage, &JobObject::Finished);
    if (eject)
        QVERIFY(device.Eject() != noObject());
    else
        stage->Cancel();
    QTRY_COMPARE(stage->property("State").toString(), u"cancelled"_s);
    QCOMPARE(finished.size(), 1);
    if (eject)
        QTRY_COMPARE(ejects.load(), 1);
    late({});
    late({});
    QCOMPARE(stages.load(), 0);
    QCOMPARE(finished.size(), 1);
}

void DeviceQueueTest::ejectCancelsPrepare_data() {
    QTest::addColumn<bool>("importing");
    QTest::newRow("staging-scan") << false;
    QTest::newRow("device-import") << true;
}

void DeviceQueueTest::ejectCancelsPrepare() {
    QFETCH(bool, importing);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    const auto root = dir.filePath(u"stage"_s);
    const auto source = dir.filePath(u"song.mp3"_s);
    QFile input(source);
    QVERIFY(input.open(QIODevice::WriteOnly));
    QCOMPARE(input.write("source audio"), 12);
    input.close();

    QSemaphore entered, stopWork, finishWork, finishEject;
    std::atomic_bool workerStopped = false, ejectEntered = false, importClean = false;
    const auto gate = [&] {
        entered.release();
        stopWork.acquire();
    };
    const core::StagingFolder staging(root, {{[&](const QString &) {
                                                  gate();
                                                  return core::ProbeResult{};
                                              },
                                              {}},
                                             {}});
    QVERIFY(staging.initialize({guid, {}, {}}));
    const auto originalRecord = staging.readLastSync();
    QVERIFY(originalRecord && originalRecord->isEmpty());
    JobLog log;
    auto callbacks = log.callbacks(bus);
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &cancel,
                            const Report &) {
        WorkResult out;
        if (request.operation == Operation::Eject) {
            ejectEntered = workerStopped.load();
            finishEject.acquire();
            out.ejectOutcome = EjectOutcome::PoweredOff;
        } else {
            if (importing) {
                QString failure;
                const auto file = staging.importDeviceTrack(source, {}, false, nullptr, nullptr,
                                                            {&cancel}, &failure);
                const auto record = staging.readLastSync();
                importClean = !file &&
                              failure == core::mediaFailureKey(core::MediaFailure::Cancelled) &&
                              record && record->isEmpty() &&
                              !QDirIterator(root + u"/Music"_s, QDir::Files | QDir::Hidden,
                                            QDirIterator::Subdirectories)
                                   .hasNext();
            } else {
                gate();
            }
            finishWork.acquire();
            if (cancel.load())
                out.result = cancelled();
            workerStopped = true;
        }
        return out;
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] {
        stopWork.release();
        finishWork.release();
        finishEject.release();
    });
    JobObject ready(bus, 100, u"backup"_s, device.path(), [] {}, nullptr);
    makeReady(device, ready);
    device.m_disk.filesystem = u"/fake/partition"_s;
    device.m_disk.mounts.insert(device.m_disk.filesystem, {dir.path()});
    QVERIFY(device.exportObject());
    const auto prepare = device.Prepare();
    QVERIFY(prepare != noObject());
    QVERIFY(entered.tryAcquire(1, 5000));
    const auto clientName = u"eject-cancels-work"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, clientName);
    const auto disconnect =
        qScopeGuard([clientName] { QDBusConnection::disconnectFromBus(clientName); });
    const auto call = [&](const QString &interface, const QString &method,
                          const QVariantList &args = {}) {
        auto msg = QDBusMessage::createMethodCall(bus.baseService(), device.path().path(),
                                                  interface, method);
        msg.setArguments(args);
        QDBusPendingCallWatcher pending(client.asyncCall(msg));
        if (!QTest::qWaitFor([&] { return pending.isFinished(); }, 5000))
            return QDBusMessage::createError(u"org.freedesktop.DBus.Error.Timeout"_s,
                                             u"No reply from test device"_s);
        return pending.reply();
    };
    const QDBusReply<QDBusVariant> canEject = call(u"org.freedesktop.DBus.Properties"_s, u"Get"_s,
                                                   {dbus::DeviceInterface, u"CanEject"_s});
    QVERIFY(canEject.isValid());
    QVERIFY(canEject.value().variant().toBool());
    const QDBusReply<QDBusObjectPath> eject = call(dbus::DeviceInterface, u"Eject"_s);
    QVERIFY2(eject.isValid(), qPrintable(eject.error().message()));
    QCOMPARE(log.jobs.size(), 2);
    auto *work = log.jobs[0];
    auto *unplug = log.jobs[1];
    QCOMPARE(unplug->path(), eject.value());
    QVERIFY(!device.property("CanEject").toBool());
    QCOMPARE(call(dbus::DeviceInterface, u"Eject"_s).errorName(), dbus::ErrorPrefix + u"Busy"_s);
    QVERIFY(work->cancel->load());
    QCOMPARE(work->property("State").toString(), u"running"_s);
    QCOMPARE(unplug->property("State").toString(), u"queued"_s);

    bool cancelledBeforeEject = false;
    connect(work, &JobObject::Finished, this,
            [&](const QString &state, const QString &, const QString &) {
                cancelledBeforeEject = state == u"cancelled"_s && workerStopped.load() &&
                                       !ejectEntered.load() &&
                                       unplug->property("State") == u"queued"_s;
            });
    stopWork.release();
    finishWork.release();
    QTRY_VERIFY(ejectEntered.load());
    QCOMPARE(work->property("State").toString(), u"cancelled"_s);
    QVERIFY(cancelledBeforeEject);
    if (importing) {
        QVERIFY(importClean.load());
        QVERIFY(input.open(QIODevice::ReadOnly));
        QCOMPARE(input.readAll(), QByteArray("source audio"));
    }
    finishEject.release();
    QTRY_COMPARE(unplug->property("State").toString(), u"done"_s);
    QCOMPARE(log.finished, (QStringList{u"backup"_s, u"eject"_s}));
    QCOMPARE(device.property("State").toString(), u"safe-to-unplug"_s);
}

void DeviceQueueTest::connectPlugActionOrder_data() {
    QTest::addColumn<QString>("action");
    QTest::addColumn<bool>("initialGraphical");
    QTest::addColumn<bool>("hasPlan");
    QTest::newRow("open-on-connect") << u"open"_s << true << true;
    QTest::newRow("open-during-prepare") << u"open"_s << false << true;
    QTest::newRow("sync-after-plan") << u"sync-eject"_s << true << true;
    QTest::newRow("no-plan-no-sync") << u"sync-eject"_s << true << false;
}

void DeviceQueueTest::connectPlugActionOrder() {
    QFETCH(QString, action);
    QFETCH(bool, initialGraphical);
    QFETCH(bool, hasPlan);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(Settings(paths.deviceSettings(guid))
                .save({{u"setupCompleted"_s, true}, {u"plugAction"_s, action}})
                .ok());
    std::atomic_bool graphical = initialGraphical, prepareEntered = false;
    bool openedBeforePrepare = false;
    QSemaphore releasePrepare;
    QStringList events;
    JobLog log;
    auto callbacks = log.callbacks(bus);
    auto add = callbacks.addJob;
    callbacks.addJob = [&](const QString &kind, const QDBusObjectPath &path) {
        events.append(kind + u" requested"_s);
        return add(kind, path);
    };
    auto finish = callbacks.finishJob;
    callbacks.finishJob = [&](JobObject *job, const Result &result) {
        events.append(job->property("Kind").toString() + u" finished"_s);
        finish(job, result);
    };
    callbacks.beginSessionProbe = [](DeviceObject *) {};
    callbacks.releaseSessionProbe = [](DeviceObject *) { return true; };
    callbacks.attachmentIsPresent = [](const Disk &, const Attachment &) { return true; };
    callbacks.probeSession = [&](const Disk &, const Attachment &, bool checkGui) {
        WorkResult out;
        out.active = true;
        out.graphical = checkGui && graphical.load();
        return out;
    };
    callbacks.activate = [&](const QString &id, QObject *) {
        QCOMPARE(id, guid);
        openedBeforePrepare = !prepareEntered.load();
        events.append(u"open"_s);
    };
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &,
                            const Report &) {
        WorkResult out;
        if (request.operation == Operation::Prepare) {
            prepareEntered = true;
            releasePrepare.acquire();
            out.active = out.mountedIdentity = out.importComplete = true;
            out.databaseReadable = true;
            out.properties.insert(u"HasInitialBackup"_s, true);
            if (hasPlan)
                out.problems.plan = Rows{};
        } else if (request.operation == Operation::Eject) {
            out.ejectOutcome = EjectOutcome::PoweredOff;
        }
        return out;
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] { releasePrepare.release(); });
    Disk disk;
    disk.guid = guid;
    disk.sequence = 1;
    disk.filesystem = u"/fake/partition"_s;
    device.updateDisk(disk);
    QTRY_VERIFY(prepareEntered.load());
    if (action == u"open"_s) {
        if (!initialGraphical) {
            QCOMPARE(events, QStringList{u"backup requested"_s});
            graphical = true;
            device.reconsider();
            QTRY_VERIFY(events.contains(u"open"_s));
        }
        QCOMPARE(openedBeforePrepare, initialGraphical);
        QVERIFY(!events.contains(u"backup finished"_s));
        QVERIFY(device.property("CanEject").toBool());
    } else {
        QCOMPARE(events, QStringList{u"backup requested"_s});
    }
    releasePrepare.release();
    if (action == u"sync-eject"_s && hasPlan) {
        QTRY_COMPARE(events,
                     (QStringList{u"backup requested"_s, u"backup finished"_s, u"sync requested"_s,
                                  u"sync finished"_s, u"eject requested"_s, u"eject finished"_s}));
    } else {
        QTRY_COMPARE(log.finished, QStringList{u"backup"_s});
        QCOMPARE(events.count(u"open"_s), action == u"open"_s ? 1 : 0);
        QCOMPARE(log.kinds(), QStringList{u"backup"_s});
    }
}

void DeviceQueueTest::refusedCheckStaysPending_data() {
    QTest::addColumn<int>("refusals");
    QTest::newRow("once") << 1;
    QTest::newRow("several times") << 5;
}

// The check after connecting must not be lost because its job could not be exported.
void DeviceQueueTest::refusedCheckStaysPending() {
    QFETCH(int, refusals);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto bus = QDBusConnection::sessionBus();
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"staging"_s)};
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(QDir().mkpath(dir.filePath(u"stage/Music"_s)));
    QVERIFY(Settings(paths.deviceSettings(guid))
                .save({{u"setupCompleted"_s, true}, {u"plugAction"_s, u"nothing"_s}})
                .ok());
    QVERIFY(Settings(paths.deviceState(guid))
                .save({{u"StagingPath"_s, dir.filePath(u"stage"_s)}})
                .ok());
    std::atomic_int checks = 0, scans = 0, probes = 0;
    int left = refusals;
    JobLog log;
    auto callbacks = log.callbacks(bus);
    callbacks.addJob = [&, add = callbacks.addJob](const QString &kind,
                                                   const QDBusObjectPath &path) -> JobObject * {
        return kind == u"backup" && left-- > 0 ? nullptr : add(kind, path);
    };
    callbacks.beginSessionProbe = [](DeviceObject *) {};
    callbacks.releaseSessionProbe = [](DeviceObject *) { return true; };
    callbacks.attachmentIsPresent = [](const Disk &, const Attachment &) { return true; };
    callbacks.probeSession = [&](const Disk &, const Attachment &, bool) {
        ++probes;
        return WorkResult{.active = true};
    };
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &,
                            const Report &) {
        WorkResult out;
        scans += request.operation == Operation::Refresh;
        if (request.operation == Operation::Prepare) {
            ++checks;
            out.databaseReadable = out.active = out.mountedIdentity = out.importComplete = true;
            out.properties.insert(u"HasInitialBackup"_s, true);
        }
        return out;
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    Disk disk;
    disk.guid = guid;
    disk.sequence = 1;
    disk.filesystem = u"/fake/partition"_s;
    device.updateDisk(disk);
    device.loadStaging();
    const auto settled = [&] {
        return !device.m_busy && !device.m_checkingSession && !device.m_checkingStaging;
    };
    QTRY_VERIFY(left < refusals && settled());
    // What the service does every five seconds. Each look asks at most once whether the user is
    // there, and the offline folder is loaded only the first time.
    for (int look = 0; look < refusals + 3; ++look) {
        const int before = probes;
        device.reconsider();
        QTRY_VERIFY(settled());
        QVERIFY(probes <= before + 1);
        QCOMPARE(checks.load(), left < 0 ? 1 : 0);
    }
    QCOMPARE(checks.load(), 1);
    QVERIFY(scans.load() <= 1);
    QVERIFY(!device.m_waitForSeat);
    QCOMPARE(device.property("State").toString(), u"ready"_s);
}

void DeviceQueueTest::refusedAutoSyncStaysPending_data() {
    QTest::addColumn<QString>("then");
    QTest::newRow("the next look starts it") << u"look"_s;
    QTest::newRow("a restarted daemon starts it") << u"restart"_s;
    QTest::newRow("the user syncs first") << u"sync"_s;
    QTest::newRow("the user restores first") << u"restore"_s;
    QTest::newRow("the user's eject fails") << u"eject"_s;
    QTest::newRow("other work comes first") << u"work"_s;
    QTest::newRow("the iPod leaves") << u"detach"_s;
    QTest::newRow("the user turns it off") << u"off"_s;
}

// Sync and eject on connecting runs once per connection, also when its first job is refused.
void DeviceQueueTest::refusedAutoSyncStaysPending() {
    QFETCH(QString, then);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto bus = QDBusConnection::sessionBus();
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(Settings(paths.deviceSettings(guid))
                .save({{u"setupCompleted"_s, true}, {u"plugAction"_s, u"sync-eject"_s}})
                .ok());
    int refusals = 2;
    std::atomic_int syncs = 0, ejects = 0;
    JobLog log;
    auto callbacks = log.callbacks(bus);
    callbacks.addJob = [&, add = callbacks.addJob](const QString &kind,
                                                   const QDBusObjectPath &path) -> JobObject * {
        return kind == u"sync" && refusals-- > 0 ? nullptr : add(kind, path);
    };
    callbacks.beginSessionProbe = [](DeviceObject *) {};
    callbacks.releaseSessionProbe = [](DeviceObject *) { return true; };
    callbacks.attachmentIsPresent = [](const Disk &, const Attachment &) { return true; };
    callbacks.probeSession = [](const Disk &, const Attachment &, bool) {
        return WorkResult{.active = true};
    };
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &,
                            const Report &) {
        WorkResult out;
        if (request.operation == Operation::Prepare) {
            out.databaseReadable = out.active = out.mountedIdentity = out.importComplete = true;
            out.properties.insert(u"HasInitialBackup"_s, true);
            out.problems.plan = Rows{};
        }
        syncs += request.operation == Operation::Sync;
        if (request.operation == Operation::Eject) {
            ++ejects;
            if (then == u"eject") { // The iPod stays where it is.
                out.result = {u"Failed"_s, u"Injected eject failure"_s};
                out.sameMountAfterEject = true;
            } else {
                out.ejectOutcome = EjectOutcome::PoweredOff;
            }
        }
        return out;
    };
    auto device = std::make_unique<DeviceObject>(bus, paths, guid, callbacks, nullptr);
    Disk disk;
    disk.guid = guid;
    disk.sequence = 1;
    disk.filesystem = u"/fake/partition"_s;
    const auto claimed = [&] {
        return device->m_plugJournal.load().ok() &&
               device->m_plugJournal.value.value(u"synced"_s).toBool();
    };
    const auto settled = [&] { return !device->m_busy && !device->m_checkingSession; };
    device->updateDisk(disk);
    QTRY_VERIFY(refusals == 1 && settled());
    QVERIFY(!claimed());
    device->reconsider();
    QTRY_VERIFY(refusals == 0 && settled());
    QVERIFY(!claimed());
    QCOMPARE(syncs.load(), 0);

    int automatic = 1;
    if (then == u"restart") {
        device = std::make_unique<DeviceObject>(bus, paths, guid, callbacks, nullptr);
        device->updateDisk(disk);
    } else if (then == u"sync" || then == u"restore" || then == u"eject") {
        automatic = 0;
        const auto operation = then == u"sync"      ? Operation::Sync
                               : then == u"restore" ? Operation::Restore
                                                    : Operation::Eject;
        QVERIFY(device->job(operation) != noObject());
        QTRY_COMPARE(log.finished.last(), then);
        QTRY_VERIFY(settled());
        // Nobody asked for more, also not after a restart with the same iPod.
        QVERIFY(claimed());
        device = std::make_unique<DeviceObject>(bus, paths, guid, callbacks, nullptr);
        device->updateDisk(disk);
    } else if (then == u"work") {
        QVERIFY(device->job(Operation::Refresh) != noObject());
        device->reconsider(); // Too early: the iPod is busy.
        QCOMPARE(syncs.load(), 0);
    } else if (then == u"detach") {
        automatic = 0;
        device->detach();
    } else if (then == u"off") {
        automatic = 0;
        auto settings = device->m_settings.value;
        settings.insert(u"plugAction"_s, u"nothing"_s);
        QVERIFY(device->m_settings.save(settings).ok());
        device->applySettings();
    }
    for (int look = 0; look < 3; ++look) {
        QTRY_VERIFY(settled());
        device->reconsider();
    }
    QTRY_VERIFY(settled());
    QTRY_COMPARE(ejects.load(), then == u"eject" ? 1 : automatic);
    QCOMPARE(syncs.load(), then == u"sync" ? 1 : automatic);
    QCOMPARE(claimed(), then != u"detach" && then != u"off");
}

void DeviceQueueTest::presenceNeverRescansStaging() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"staging"_s)};
    const auto guid = u"000A27000000F00D"_s;
    saveCompletedSetup(paths, guid);
    const QDir root(dir.filePath(u"stage"_s));
    QVERIFY(root.mkpath(u"Music"_s));
    const auto addFile = [&](const QString &name) {
        QFile file(root.filePath(u"Music/"_s + name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("audio"), 5);
    };
    addFile(u"a.mp3"_s);
    QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, root.path()}}).ok());
    const auto rows = [](const QString &state) {
        return Rows{{{u"id"_s, u"Music/a.mp3"_s}, {u"kind"_s, u"track"_s}, {u"state"_s, state}}};
    };
    std::atomic_int scans = 0;
    QSemaphore refreshEntered, releaseRefresh;
    std::atomic_bool holdRefresh = false;
    JobLog log;
    auto callbacks = log.callbacks(bus);
    callbacks.beginSessionProbe = [](DeviceObject *) {};
    callbacks.releaseSessionProbe = [](DeviceObject *) { return true; };
    callbacks.attachmentIsPresent = [](const Disk &, const Attachment &) { return true; };
    callbacks.activate = [](const QString &, QObject *) {};
    callbacks.probeSession = [](const Disk &, const Attachment &, bool) {
        return WorkResult{.active = true};
    };
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &,
                            const Report &) {
        WorkResult out;
        if (request.operation == Operation::Eject) {
            out.ejectOutcome = EjectOutcome::PoweredOff;
        } else if (request.operation == Operation::Prepare) {
            out.active = out.mountedIdentity = out.importComplete = true;
            out.databaseReadable = true;
            out.properties.insert(u"HasInitialBackup"_s, true);
        } else if (request.operation == Operation::Refresh) {
            ++scans;
            if (holdRefresh) {
                refreshEntered.release();
                releaseRefresh.acquire();
            }
            out.stagingChanged = true;
            out.stagingStamp = stagingStamp(root.path());
            out.tracks = rows(u"will-be-added"_s);
        }
        return out;
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] { releaseRefresh.release(); });
    JobObject ready(bus, 100, u"backup"_s, device.path(), [] {}, nullptr);
    makeReady(device, ready);
    device.m_stagingLoadEnabled = true;
    // The connected scan carries the last-sync view alongside the plan view.
    WorkResult connected;
    connected.stagingChanged = true;
    connected.stagingStamp = stagingStamp(root.path());
    connected.tracks = rows(u"none"_s);
    connected.problems.plan = Rows{};
    connected.offlineStaging = OfflineStaging{.tracks = rows(u"will-be-added"_s), .adds = 1};
    device.jobFinished(Operation::Refresh, connected, &ready, true, false);
    QCOMPARE(device.m_tracks, rows(u"none"_s));
    const auto stampChecked = [&] {
        device.refreshStaging();
        return QTest::qWaitFor([&] { return !device.m_checkingStaging; }, 5000);
    };

    // Eject, then detach, then idle: the view moves offline without a scan.
    QVERIFY(device.job(Operation::Eject) != noObject());
    QTRY_COMPARE(device.property("State").toString(), u"safe-to-unplug"_s);
    QCOMPARE(device.m_tracks, rows(u"will-be-added"_s));
    QCOMPARE(device.property("PendingAdds").toUInt(), 1u);
    device.detach();
    QCOMPARE(device.property("State").toString(), u"disconnected"_s);
    QVERIFY(device.property("StatusText").toString().startsWith(u"Not connected"_s));
    QVERIFY(stampChecked());
    QCoreApplication::processEvents();
    QCOMPARE(scans.load(), 0);

    // Attach with an unchanged folder: Prepare runs, staging is not rescanned.
    Disk disk;
    disk.guid = guid;
    disk.sequence = 2;
    disk.filesystem = u"/fake/partition"_s;
    device.updateDisk(disk);
    QTRY_COMPARE(device.property("State").toString(), u"ready"_s);
    QVERIFY(stampChecked());
    QCoreApplication::processEvents();
    QCOMPARE(scans.load(), 0);

    // A real change in the folder starts exactly one Refresh.
    addFile(u"b.mp3"_s);
    QVERIFY(stampChecked());
    QTRY_COMPARE(log.finished.count(u"scan"_s), 1);
    QVERIFY(stampChecked());
    QCoreApplication::processEvents();
    QCOMPARE(scans.load(), 1);

    // A Refresh on a disconnected iPod never asks the user not to unplug it.
    device.detach();
    holdRefresh = true;
    addFile(u"c.mp3"_s);
    device.refreshStaging();
    QTRY_COMPARE(refreshEntered.available(), 1); // The stamp check completes on this thread.
    QTRY_VERIFY(device.property("StatusText").toString().startsWith(u"Checking staging files"_s));
    QCOMPARE(device.property("UnplugWarning").toString(), QString());
    releaseRefresh.release();
    QTRY_COMPARE(log.finished.count(u"scan"_s), 2);
    QCOMPARE(scans.load(), 2);
}

void DeviceQueueTest::staleScanUsesOfflineStaging() {
    const Rows plan{{{u"id"_s, u"a"_s}, {u"state"_s, u"none"_s}}};
    const Rows offline{{{u"id"_s, u"a"_s}, {u"state"_s, u"will-be-added"_s}}};
    WorkResult out;
    out.tracks = plan;
    out.problems.plan = Rows{};
    out.properties.insert(u"PendingAdds"_s, 0u);
    useOfflineStaging(out);
    QCOMPARE(out.tracks, plan); // Already offline: nothing to swap.
    out.offlineStaging = OfflineStaging{
        .tracks = offline, .adds = 1, .updates = 2, .removes = 3, .summaryRemovals = 4};
    useOfflineStaging(out);
    QCOMPARE(out.tracks, offline);
    QVERIFY(!out.hasPlan());
    QVERIFY(!out.offlineStaging);
    QCOMPARE(out.summaryRemovals, 4u);
    QCOMPARE(out.properties.value(u"PendingAdds"_s).toUInt(), 1u);
    QCOMPARE(out.properties.value(u"PendingUpdates"_s).toUInt(), 2u);
    QCOMPARE(out.properties.value(u"PendingRemoves"_s).toUInt(), 3u);
}

void DeviceQueueTest::syncAndEjectSharesSyncAdmission() {
    const auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        QSKIP("Requires a private session bus");
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    saveCompletedSetup(paths, guid);
    JobLog log;
    DeviceObject device(bus, paths, guid, log.callbacks(bus), nullptr);
    QVERIFY(device.exportObject());
    const auto clientName = u"sync-and-eject-admission"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, clientName);
    const auto disconnect =
        qScopeGuard([clientName] { QDBusConnection::disconnectFromBus(clientName); });
    const auto call = [&](const QString &method) {
        const auto message = QDBusMessage::createMethodCall(bus.baseService(), device.path().path(),
                                                            dbus::DeviceInterface, method);
        QDBusPendingCallWatcher reply(client.asyncCall(message));
        // The device answers on this thread, so keep its event loop running.
        QTest::qWaitFor([&] { return reply.isFinished(); }, 5000);
        return reply.reply();
    };
    const auto sameRejection = [&](const QString &code) {
        const auto sync = call(u"Sync"_s);
        const auto linked = call(u"SyncAndEject"_s);
        QCOMPARE(sync.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(sync.errorName(), dbus::ErrorPrefix + code);
        QCOMPARE(linked.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(linked.errorName(), sync.errorName());
        QCOMPARE(linked.errorMessage(), sync.errorMessage());
        QVERIFY(log.jobs.isEmpty());
    };
    sameRejection(u"NotConnected"_s);
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.changeState(DeviceEvent::Attach);
    sameRejection(u"NotConnected"_s);
    device.m_busy = true;
    sameRejection(u"Busy"_s);
    device.m_busy = false;
    device.setDiscoveryAvailable(false);
    sameRejection(u"Failed"_s);
}

void DeviceQueueTest::ejectCancelsBackup_data() {
    QTest::addColumn<QString>("work");
    QTest::newRow("connect-backup") << u"connect-backup"_s;
    QTest::newRow("manual-backup") << u"manual-backup"_s;
    QTest::newRow("first-sync-prompt") << u"first-sync-prompt"_s;
}

void DeviceQueueTest::ejectCancelsBackup() {
    QFETCH(QString, work);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    saveCompletedSetup(paths, guid);
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    const auto name = u"eject-cancels-backup-test"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
    const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(name); });
    JobLog log;
    auto callbacks = log.callbacks(bus);
    QSemaphore backupEntered, stopBackup;
    std::atomic_bool backupDone = false, ejectAfterBackup = false;
    callbacks.runWork = [&](const DeviceRequest &req, const std::atomic_bool &cancel,
                            const Report &) {
        WorkResult out;
        if (req.operation == Operation::Backup) {
            backupEntered.release();
            // A backup only reads the iPod; it stops at the next cancellation check.
            while (!cancel.load() && !stopBackup.tryAcquire(1, 5)) {
            }
            out.result = cancel.load() ? cancelled() : Result{};
            backupDone = true;
        } else if (req.operation == Operation::Eject) {
            ejectAfterBackup = backupDone.load();
            out.ejectOutcome = EjectOutcome::PoweredOff;
        }
        return out;
    };
    DeviceObject device(bus, paths, guid, std::move(callbacks), nullptr);
    const auto release = qScopeGuard([&] { stopBackup.release(); });
    QVERIFY(device.exportObject());
    const auto call = [&](const QString &method, const QVariantList &args = {},
                          const QString &interface = QString::fromLatin1(dbus::DeviceInterface)) {
        auto request = QDBusMessage::createMethodCall(bus.baseService(), device.path().path(),
                                                      interface, method);
        request.setArguments(args);
        QDBusPendingCallWatcher reply(client.asyncCall(request));
        QTest::qWaitFor([&] { return reply.isFinished(); }, 5000);
        return reply.reply();
    };
    const auto policy = work == u"connect-backup"_s ? u"connect"_s : u"sync"_s;
    QCOMPARE(call(u"SetBackupPolicy"_s, {policy}).type(), QDBusMessage::ReplyMessage);
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.changeState(DeviceEvent::Attach);
    JobObject prepareJob(bus, 100, u"prepare"_s, device.path(), [] {}, nullptr);
    WorkResult prepare{.mountedIdentity = true,
                       .databaseReadable = true,
                       .importComplete = true,
                       .firstSyncEstimate = FirstSyncEstimate{.backupBytes = 14'600'000'000,
                                                              .syncBytes = 1'200'000'000,
                                                              .backupSeconds = 1043,
                                                              .syncSeconds = 120,
                                                              .removesOrReplaces = 3},
                       .active = true};
    prepare.properties.insert(u"HasInitialBackup"_s, false);
    device.jobFinished(Operation::Prepare, prepare, &prepareJob, true, false);
    QStringList finished{u"eject"_s};
    if (work == u"first-sync-prompt"_s) {
        QCOMPARE(call(u"Sync"_s).errorName(), QString::fromLatin1(dbus::NeedsFirstSyncChoice));
        QVERIFY(!device.property("FirstSyncChoice").toMap().isEmpty());
    } else {
        if (work == u"manual-backup"_s)
            QCOMPARE(call(u"Backup"_s).type(), QDBusMessage::ReplyMessage);
        QVERIFY(backupEntered.tryAcquire(1, 5000));
        finished.prepend(u"backup"_s);
    }
    QVERIFY(device.property("CanEject").toBool());
    const auto eject = call(u"Eject"_s);
    QCOMPARE(eject.type(), QDBusMessage::ReplyMessage);
    QVERIFY(device.property("FirstSyncChoice").toMap().isEmpty());
    QTRY_COMPARE(device.property("State").toString(), u"safe-to-unplug"_s);
    QCOMPARE(log.finished, finished);
    if (work != u"first-sync-prompt"_s) {
        QVERIFY(ejectAfterBackup.load());
        QCOMPARE(log.jobs.first()->property("State").toString(), u"cancelled"_s);
    }
    QCOMPARE(log.jobs.last()->property("State").toString(), u"done"_s);
    QCOMPARE(call(u"ChooseFirstSync"_s, {u"backup-first"_s}).errorName(),
             dbus::ErrorPrefix + u"NotFound"_s);
}

void DeviceQueueTest::firstSyncChoice_data() {
    QTest::addColumn<QString>("policy");
    QTest::addColumn<QString>("choice");
    QTest::addColumn<bool>("verified");
    QTest::newRow("backup-first-behind-connect-backup")
        << u"connect"_s << u"backup-first"_s << false;
    QTest::newRow("sync-now-cancels-connect-backup") << u"connect"_s << u"sync-now"_s << false;
    QTest::newRow("remember-backup-first") << u"sync"_s << u"backup-first"_s << false;
    QTest::newRow("verified-sync-needs-no-choice") << u"sync"_s << QString() << true;
    QTest::newRow("policy-off-needs-no-choice") << u"off"_s << QString() << false;
}

void DeviceQueueTest::firstSyncChoice() {
    QFETCH(QString, policy);
    QFETCH(QString, choice);
    QFETCH(bool, verified);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    saveCompletedSetup(paths, guid);
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    const auto name = u"first-sync-choice-test"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
    const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(name); });
    JobLog log;
    auto callbacks = log.callbacks(bus);
    QSemaphore firstBackupBarrier;
    bool connectBackup = policy == u"connect";
    std::atomic_uint backupCount = 0;
    const bool syncNow = choice == u"sync-now";
    callbacks.runWork = [&](const DeviceRequest &req, const std::atomic_bool &cancel,
                            const Report &report) {
        WorkResult out;
        if (req.operation == Operation::Backup) {
            if (backupCount.fetch_add(1) == 0 && connectBackup) {
                report({.phase = BackgroundPhase::VerifyBackup,
                        .backupLeft = core::BackupWork{700'000'000, 2'000'000'000},
                        .diskBytesPerSecond = 500'000'000});
                firstBackupBarrier.acquire();
            }
            if (cancel.load())
                out.result = cancelled();
            out.properties.insert(u"HasInitialBackup"_s, !cancel.load());
        } else if (req.operation == Operation::Sync) {
            if (req.argument != choice)
                out.result = {u"Failed"_s, u"First sync decision did not reach the worker"_s};
            out.needsPostSyncBackup = syncNow;
            out.rememberedFirstSync = parseFirstSyncDecision(req.argument);
        }
        return out;
    };
    DeviceObject device(bus, paths, guid, std::move(callbacks), nullptr);
    const auto release = qScopeGuard([&] { firstBackupBarrier.release(); });
    QVERIFY(device.exportObject());
    const auto call = [&](const QString &method, const QVariantList &args = {},
                          const QString &interface = QString::fromLatin1(dbus::DeviceInterface)) {
        auto request = QDBusMessage::createMethodCall(bus.baseService(), device.path().path(),
                                                      interface, method);
        request.setArguments(args);
        QDBusPendingCallWatcher reply(client.asyncCall(request));
        QTest::qWaitFor([&] { return reply.isFinished(); }, 5000);
        return reply.reply();
    };
    QCOMPARE(device.property("BackupPolicy").toString(), u"connect"_s);
    QCOMPARE(call(u"SetBackupPolicy"_s, {u"bogus"_s}).errorName(),
             dbus::ErrorPrefix + u"InvalidArgument"_s);
    QCOMPARE(call(u"SetBackupPolicy"_s, {policy}).type(), QDBusMessage::ReplyMessage);
    QCOMPARE(device.property("BackupPolicy").toString(), policy);
    device.m_live = std::make_shared<std::atomic_bool>(true);
    device.changeState(DeviceEvent::Attach);
    JobObject prepareJob(bus, 100, u"prepare"_s, device.path(), [] {}, nullptr);
    WorkResult prepare{.mountedIdentity = true,
                       .databaseReadable = true,
                       .importComplete = true,
                       .firstSyncEstimate = FirstSyncEstimate{.backupBytes = 14'600'000'000,
                                                              .syncBytes = 1'200'000'000,
                                                              .backupSeconds = 1043,
                                                              .syncSeconds = 120,
                                                              .removesOrReplaces = 3},
                       .active = true};
    prepare.properties.insert(u"HasInitialBackup"_s, verified);
    device.jobFinished(Operation::Prepare, prepare, &prepareJob, true, false);
    QVERIFY(device.property("CanSync").toBool());
    QCOMPARE(device.property("CanBackup").toBool(), !connectBackup);
    if (connectBackup)
        QTRY_VERIFY(device.m_progress.backupLeft);
    const auto sync = call(u"Sync"_s);
    if (choice.isEmpty()) {
        QCOMPARE(sync.type(), QDBusMessage::ReplyMessage);
        QVERIFY(device.property("FirstSyncChoice").toMap().isEmpty());
    } else {
        QCOMPARE(sync.errorName(), QString::fromLatin1(dbus::NeedsFirstSyncChoice));
        QCOMPARE(log.kinds(), connectBackup ? QStringList{u"backup"_s} : QStringList{});
        const auto offer =
            call(u"Get"_s, {QString::fromLatin1(dbus::DeviceInterface), u"FirstSyncChoice"_s},
                 u"org.freedesktop.DBus.Properties"_s);
        QCOMPARE(offer.type(), QDBusMessage::ReplyMessage);
        const auto fields =
            qdbus_cast<QVariantMap>(offer.arguments().first().value<QDBusVariant>().variant());
        QCOMPARE(fields.size(), 8);
        // While the backup runs, what is left counts instead: 700 MB of the iPod and 2 GB of disk.
        QCOMPARE(fields.value("backupSeconds").toUInt(), connectBackup ? 50u + 4u : 1043u);
        QVERIFY(fields.value("warningText").toString().contains(u"3 tracks"));
        QCOMPARE(call(u"ChooseFirstSync"_s, {u"bogus"_s}).errorName(),
                 dbus::ErrorPrefix + u"InvalidArgument"_s);
        const auto pick = call(u"ChooseFirstSync"_s, {choice});
        QCOMPARE(pick.type(), QDBusMessage::ReplyMessage);
        QVERIFY(pick.arguments().first().value<QDBusObjectPath>() != noObject());
        QVERIFY(device.property("FirstSyncChoice").toMap().isEmpty());
        if (connectBackup) {
            QCOMPARE(log.jobs.first()->cancel->load(), syncNow);
            QVERIFY(device.property("CanEject").toBool());
            firstBackupBarrier.release();
        }
    }
    QStringList order{u"sync"_s};
    if (connectBackup)
        order.prepend(u"backup"_s);
    if (syncNow)
        order.append(u"backup"_s);
    QTRY_COMPARE(log.finished, order);
    if (connectBackup) {
        QCOMPARE(log.jobs.first()->property("State").toString(),
                 syncNow ? u"cancelled"_s : u"done"_s);
        QVERIFY(device.property("HasInitialBackup").toBool());
    } else if (!verified && !choice.isEmpty()) {
        // The simulated worker has not created a backup, but returned its persisted decision.
        QCOMPARE(call(u"Sync"_s).type(), QDBusMessage::ReplyMessage);
        QTRY_COMPARE(log.finished, QStringList({u"sync"_s, u"sync"_s}));
    }
    for (const auto *job : log.jobs) {
        if (job->property("Kind") == u"sync"_s)
            QCOMPARE(job->property("State").toString(), u"done"_s);
    }
}

void DeviceQueueTest::cliFirstSync_data() {
    QTest::addColumn<QStringList>("options");
    QTest::addColumn<bool>("tty");
    QTest::addColumn<QString>("selected");
    QTest::newRow("pipe-no-choice") << QStringList{} << false << QString();
    QTest::newRow("pty-choice") << QStringList{} << true << u"backup-first"_s;
    QTest::newRow("pipe-backup-first")
        << QStringList{u"--backup-first"_s} << false << u"backup-first"_s;
    QTest::newRow("pipe-sync-now") << QStringList{u"--sync-now"_s} << false << u"sync-now"_s;
}

void DeviceQueueTest::cliFirstSync() {
    QFETCH(QStringList, options);
    QFETCH(bool, tty);
    QFETCH(QString, selected);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.path(), dir.path()};
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(Settings(paths.deviceSettings(guid))
                .save({{u"setupCompleted"_s, true},
                       {u"name"_s, u"Test iPod"_s},
                       {u"backupPolicy"_s, u"sync"_s}})
                .ok());
    auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    Service service(paths, bus);
    service.setProperty("ApiVersion", 1u);
    service.m_attached = 1;
    QVERIFY(service.exportObject());
    QVERIFY(bus.registerService(dbus::Service));
    const auto unregister = qScopeGuard([&] { bus.unregisterService(dbus::Service); });
    auto *device = service.addDevice(guid);
    QVERIFY(device);
    device->setDiscoveryAvailable(true);
    device->m_callbacks.runWork = [&](const DeviceRequest &req, const auto &, const auto &) {
        WorkResult out;
        if (req.operation == Operation::Sync && req.argument != selected)
            out.result = {u"Failed"_s, u"CLI sent the wrong decision"_s};
        return out;
    };
    device->m_live = std::make_shared<std::atomic_bool>(true);
    device->changeState(DeviceEvent::Attach);
    JobObject prepareJob(bus, 100, u"prepare"_s, device->path(), [] {}, nullptr);
    WorkResult prepare{.mountedIdentity = true,
                       .databaseReadable = true,
                       .importComplete = true,
                       .explicitPrepare = true,
                       .firstSyncEstimate = FirstSyncEstimate{.backupBytes = 14'600'000'000,
                                                              .syncBytes = 1'200'000'000,
                                                              .backupSeconds = 1043,
                                                              .syncSeconds = 120,
                                                              .removesOrReplaces = 3},
                       .active = true};
    device->jobFinished(Operation::Prepare, prepare, &prepareJob, true, false);
    QProcess cli;
    cli.setProcessChannelMode(QProcess::MergedChannels);
    QByteArray output;
    if (tty) {
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"IPUT_TEST_CLI_BINARY"_s, QStringLiteral(IPUT_TEST_CLI));
        env.insert(u"IPUT_TEST_CLI_DEVICE"_s, guid);
        cli.setProcessEnvironment(env);
        cli.start(u"script"_s,
                  {u"-qefc"_s, uR"(exec "$IPUT_TEST_CLI_BINARY" sync "$IPUT_TEST_CLI_DEVICE")"_s,
                   u"/dev/null"_s});
        QTRY_VERIFY(([&] {
            output += cli.readAll();
            return output.contains("Choose [1 (default), 2, c=Cancel]: ");
        })());
        cli.write("\n");
    } else {
        cli.start(QStringLiteral(IPUT_TEST_CLI), QStringList{u"sync"_s, guid} + options);
        cli.closeWriteChannel();
    }
    QTRY_COMPARE(cli.state(), QProcess::NotRunning);
    output += cli.readAll();
    QCOMPARE(cli.exitStatus(), QProcess::NormalExit);
    QCOMPARE(cli.exitCode(), selected.isEmpty() ? 1 : 0);
    if (tty || selected.isEmpty()) {
        QVERIFY(output.contains("First sync on Test iPod"));
        QVERIFY(output.contains("about 17 min"));
        QVERIFY(output.contains("about 2 min"));
        QVERIFY(output.contains("3 tracks on the iPod"));
        if (!tty)
            QVERIFY(output.contains("--backup-first or --sync-now"));
        qInfo().noquote() << output.trimmed();
    }
}

void DeviceQueueTest::syncAndEjectEjectsOnlyAfterSuccessfulSync() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"stage"_s)};
    saveCompletedSetup(paths, guid);
    const QDBusConnection bus(u"sync-and-eject"_s);
    JobLog log;
    DeviceObject device(bus, paths, guid, log.callbacks(bus), nullptr);
    JobObject prepare(bus, 100, u"backup"_s, device.path(), [] {}, nullptr);
    makeReady(device, prepare);
    QCOMPARE(device.property("State").toString(), u"ready"_s);
    QVERIFY(device.property("CanSync").toBool());

    // The worker cannot finish a sync without a mounted iPod: a failed sync does not eject.
    const auto failing = device.SyncAndEject();
    QVERIFY(failing != noObject());
    QCOMPARE(log.kinds(), QStringList{u"sync"_s});
    QCOMPARE(failing.path(), log.jobs.first()->path().path());
    QCOMPARE(device.property("State").toString(), u"syncing"_s);
    QTRY_COMPARE(log.finished, QStringList{u"sync"_s});
    QCOMPARE(log.jobs.first()->property("State").toString(), u"failed"_s);
    QTest::qWait(50);
    QCOMPARE(log.kinds(), QStringList{u"sync"_s});

    // A cancelled sync does not eject.
    makeReady(device, prepare);
    const auto cancelledSync = device.SyncAndEject();
    QVERIFY(cancelledSync != noObject());
    QCOMPARE(log.jobs.size(), 2);
    log.jobs.last()->Cancel();
    QTRY_COMPARE(log.finished.size(), 2);
    QTest::qWait(50);
    QCOMPARE(log.kinds(), (QStringList{u"sync"_s, u"sync"_s}));

    // A successful sync started with eject-after is followed by Eject; plain Sync is not.
    makeReady(device, prepare);
    JobObject plain(bus, 101, u"sync"_s, device.path(), [] {}, nullptr);
    device.jobFinished(Operation::Sync, {}, &plain, true, false);
    QCOMPARE(log.kinds(), (QStringList{u"sync"_s, u"sync"_s}));
    makeReady(device, prepare);
    JobObject linked(bus, 102, u"sync"_s, device.path(), [] {}, nullptr);
    device.jobFinished(Operation::Sync, {}, &linked, true, true);
    QCOMPARE(log.kinds(), (QStringList{u"sync"_s, u"sync"_s, u"eject"_s}));
    QCOMPARE(device.property("State").toString(), u"ejecting"_s);
    QTRY_COMPARE(log.finished.size(), 3);
}

void DeviceQueueTest::syncAndEjectCompletion_data() {
    QTest::addColumn<QString>("syncState");
    QTest::addColumn<bool>("ejectFails");
    QTest::newRow("both-succeed") << u"done"_s << false;
    QTest::newRow("eject-failure") << u"done"_s << true;
    QTest::newRow("sync-failure") << u"failed"_s << false;
    QTest::newRow("sync-cancelled") << u"cancelled"_s << false;
}

void DeviceQueueTest::syncAndEjectCompletion() {
    QFETCH(QString, syncState);
    QFETCH(bool, ejectFails);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    saveCompletedSetup(paths, guid);
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    JobLog log;
    auto callbacks = log.callbacks(bus);
    QSemaphore finishSync, finishPublication, finishEject;
    std::atomic_int ejectAttempts = 0;
    const auto syncError = u"Cannot verify sync"_s;
    const auto ejectError = u"Cannot power off the iPod"_s;
    callbacks.runWork = [&](const DeviceRequest &request, const std::atomic_bool &cancel,
                            const Report &report) {
        WorkResult out;
        if (request.operation == Operation::Sync) {
            finishSync.acquire();
            if (cancel.load())
                out.result = cancelled();
            else if (syncState == u"failed"_s)
                out.result = {u"VerifyFailed"_s, syncError};
            else if (request.beginSyncPublication()) {
                report({.syncPublication = true});
                finishPublication.acquire();
            } else {
                out.result = cancelled();
            }
        } else if (request.operation == Operation::Eject) {
            ++ejectAttempts;
            finishEject.acquire();
            if (ejectFails) {
                out.result = {u"Failed"_s, ejectError};
                out.sameMountAfterEject = true;
            } else {
                out.ejectOutcome = EjectOutcome::PoweredOff;
            }
        }
        return out;
    };
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    const auto unblock = qScopeGuard([&] {
        finishSync.release();
        finishPublication.release();
        finishEject.release(2);
    });
    JobObject prepare(bus, 100, u"backup"_s, device.path(), [] {}, nullptr);
    makeReady(device, prepare);
    QVERIFY(device.exportObject());
    const auto clientName = u"stop-sync-client"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, clientName);
    const auto disconnect =
        qScopeGuard([clientName] { QDBusConnection::disconnectFromBus(clientName); });
    const auto stop = [&] {
        QDBusPendingCallWatcher reply(client.asyncCall(QDBusMessage::createMethodCall(
            bus.baseService(), device.path().path(), dbus::DeviceInterface, u"StopSync"_s)));
        QTest::qWaitFor([&] { return reply.isFinished(); }, 5000);
        return reply.reply();
    };
    const auto idleStop = stop();
    QCOMPARE(idleStop.errorName(), dbus::ErrorPrefix + u"Busy"_s);
    QCOMPARE(idleStop.errorMessage(), u"No sync can be stopped now"_s);
    const auto path = device.SyncAndEject();
    QVERIFY(path != noObject());
    QCOMPARE(log.jobs.size(), 1);
    auto *combined = log.jobs.first();
    QCOMPARE(combined->path(), path);
    QVERIFY(device.property("CanStopSync").toBool());
    if (syncState == u"cancelled"_s)
        QCOMPARE(stop().type(), QDBusMessage::ReplyMessage);
    finishSync.release();
    if (syncState != u"done"_s) {
        QTRY_COMPARE(combined->property("State").toString(), syncState);
        QCOMPARE(combined->property("Message").toString(),
                 syncState == u"failed"_s ? syncError : u"Cancelled"_s);
        QCOMPARE(ejectAttempts.load(), 0);
        QCOMPARE(log.jobs.size(), 1);
        return;
    }
    QTRY_VERIFY(!device.property("CanStopSync").toBool());
    QCOMPARE(device.property("State").toString(), u"syncing"_s);
    QCOMPARE(stop().errorName(), dbus::ErrorPrefix + u"Busy"_s);
    QVERIFY(!combined->cancel->load());
    finishPublication.release();
    QTRY_COMPARE(ejectAttempts.load(), 1);
    QCOMPARE(combined->property("State").toString(), u"running"_s);
    QVERIFY(combined->property("ProgressText").toString().contains(u"Ejecting"_s));
    QCOMPARE(device.property("ActiveJob").value<QDBusObjectPath>(), path);
    QVERIFY(!device.property("CanEject").toBool());
    QVERIFY(!device.property("CanStopSync").toBool());
    QCOMPARE(stop().errorName(), dbus::ErrorPrefix + u"Busy"_s);
    QCOMPARE(device.Eject(), noObject());
    finishEject.release(2);
    const auto ejectState = ejectFails ? u"failed"_s : u"done"_s;
    const auto message = ejectFails ? ejectError : QString();
    QTRY_COMPARE(combined->property("State").toString(), ejectState);
    QCOMPARE(combined->property("Message").toString(), message);
    QCOMPARE(device.property("State").toString(), ejectFails ? u"ready"_s : u"safe-to-unplug"_s);
    QCOMPARE(ejectAttempts.load(), 1);
    QCOMPARE(log.jobs.size(), 1);
}

void DeviceQueueTest::linkedSettingPublishesProperty() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    const QDBusConnection bus(u"sync-eject-linked"_s);
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    DeviceObject device(bus, paths, guid, callbacks, nullptr);
    QCOMPARE(device.property("SyncEjectLinked"), QVariant(false));
    QString revision;
    device.GetSettings(revision);
    const auto linked = device.UpdateSettings(revision, uR"({"linkSyncEject":true})"_s);
    QVERIFY(!linked.isEmpty());
    QCOMPARE(device.property("SyncEjectLinked"), QVariant(true));
    QCOMPARE(device.property("SettingsRevision").toString(), linked);
    QVERIFY(device.UpdateSettings(linked, uR"({"linkSyncEject":1})"_s).isEmpty());
    QCOMPARE(device.property("SyncEjectLinked"), QVariant(true));
    DeviceObject restarted(bus, paths, guid, callbacks, nullptr);
    QCOMPARE(restarted.property("SyncEjectLinked"), QVariant(true));
}

void DeviceQueueTest::udisksUnavailableBlocksMountedWork() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDBusConnection bus(u"device-discovery-unavailable"_s);
    DeviceCallbacks callbacks;
    callbacks.activity = [] {};
    DeviceObject device(bus, {dir.path(), dir.path(), dir.path(), dir.path()},
                        u"000A27000000F00D"_s, callbacks, nullptr);
    device.setDiscoveryAvailable(false);
    for (const auto op : {Operation::Prepare, Operation::Sync, Operation::Eject, Operation::Backup,
                          Operation::Restore})
        QCOMPARE(device.available(op).code, u"Failed"_s);
    QVERIFY(device.available(Operation::Stage).ok());
    QVERIFY(!device.property("CanEject").toBool());
    QVERIFY(!device.property("CanSync").toBool());
}

} // namespace iput::daemon

QTEST_GUILESS_MAIN(iput::daemon::DeviceQueueTest)
#include "tst_device_queue.moc"
