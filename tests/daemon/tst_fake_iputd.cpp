// SPDX-License-Identifier: GPL-3.0-or-later
#include "fixture.h"

#include <QDBusMetaType>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>
#include <QtTest>
#include <algorithm>

using namespace iput::daemon;
using namespace Qt::StringLiterals;

namespace {
FakeDevice *blueDevice(const FakeService &service) {
    for (auto *device : service.findChildren<FakeDevice *>()) {
        if (device->property("Guid") == u"000A270021000001"_s)
            return device;
    }
    return nullptr;
}

QVariantMap jobProperties(const FakeService &service, const QDBusObjectPath &path) {
    return service.GetManagedObjects().value(path).value(
        QString::fromLatin1(iput::dbus::JobInterface));
}

QStringList jobKinds(const FakeService &service) {
    QStringList kinds;
    const auto objects = service.GetManagedObjects();
    for (auto it = objects.cbegin(); it != objects.cend(); ++it) {
        const auto job = it.value().value(QString::fromLatin1(iput::dbus::JobInterface));
        if (!job.isEmpty())
            kinds.append(job.value(u"Kind"_s).toString());
    }
    return kinds;
}
} // namespace

class FakeIputdTest : public QObject {
    Q_OBJECT
private slots:
    void firstImportFixtures_data() {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<bool>("backup");
        QTest::newRow("connect") << u"first-import"_s << true;
        QTest::newRow("off") << u"first-import-off"_s << false;
        QTest::newRow("long-connect") << u"first-import-long"_s << true;
        QTest::newRow("long-off") << u"first-import-long-off"_s << false;
    }

    void firstImportFixtures() {
        QFETCH(QString, mode);
        QFETCH(bool, backup);
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(mode));
        auto *device = blueDevice(service);
        QVERIFY(device);
        const auto choice = device->property("FirstImportChoice").toMap();
        QCOMPARE(choice.value("summary").toString(),
                 u"1,020 songs and videos (12.6 GB). About 15 min."_s);
        QCOMPARE(!choice.value("backup").toString().isEmpty(), backup);
        QVERIFY(jobKinds(service).isEmpty());
        device->holdFirstImport(true);
        const auto job = device->StartFirstImport();
        QVERIFY(job != noObject());
        QCOMPARE(jobProperties(service, job).value("Kind").toString(), u"prepare"_s);
        QVERIFY(device->property("FirstImportChoice").toMap().isEmpty());
        QVERIFY(device->property("CanEject").toBool());
        device->holdFirstImport(false);
        QCOMPARE(jobProperties(service, job).value("State").toString(), u"done"_s);
        QCOMPARE(jobKinds(service).count(u"backup"_s), backup ? 1 : 0);
        QVERIFY(!jobKinds(service).contains(u"sync"_s));
        QVERIFY(!jobKinds(service).contains(u"eject"_s));
    }

    void playlistRevisionsAreIndependent() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"disconnected"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        const QDir root(device->property("StagingPath").toString());
        const auto first = u"Playlists/A.m3u8"_s, second = u"Playlists/B.m3u8"_s;
        device->setPlaylistFixture(
            {}, {{root.filePath(first), {}, true}, {root.filePath(second), {}, true}});
        const auto a = device->GetPlaylist(first), b = device->GetPlaylist(second);
        const auto saveA =
            device->SavePlaylist(first, a.value("revision").toString(), u"A edited"_s, {});
        QTRY_COMPARE(jobProperties(service, saveA).value("State").toString(), u"done"_s);
        const auto saveB =
            device->SavePlaylist(second, b.value("revision").toString(), u"B edited"_s, {});
        QTRY_COMPARE(jobProperties(service, saveB).value("State").toString(), u"done"_s);
        const auto editedId = u"Playlists/B edited.m3u8"_s;
        const auto edited = device->GetPlaylist(editedId);
        device->setPlaylistFixture(
            {}, {{root.filePath(editedId),
                  iput::core::parseM3u8("../Music/external.mp3\n", root.filePath(u"Playlists"_s)),
                  true}});
        const auto stale =
            device->SavePlaylist(editedId, edited.value("revision").toString(), u"Stale"_s, {});
        QTRY_COMPARE(jobProperties(service, stale).value("State").toString(), u"failed"_s);
        QCOMPARE(jobProperties(service, stale).value("ErrorCode").toString(), u"Conflict"_s);
    }
    void missingPlaylistCannotBeRecreatedByStaleSave() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"disconnected"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        const QDir root(device->property("StagingPath").toString());
        const auto id = u"Playlists/A.m3u8"_s;
        device->setPlaylistFixture({}, {{root.filePath(id), {}, true}});
        const auto document = device->GetPlaylist(id);
        const auto remove = device->Unstage({id});
        QTRY_COMPARE(jobProperties(service, remove).value("State").toString(), u"done"_s);
        const auto save =
            device->SavePlaylist(id, document.value("revision").toString(), u"A"_s, {});
        QTRY_COMPARE(jobProperties(service, save).value("State").toString(), u"failed"_s);
        const auto rows = device->ListStaging(u"playlists"_s, {});
        QVERIFY(std::none_of(rows.cbegin(), rows.cend(), [&](const auto &row) {
            return row.value("id").toString() == id && row.value("state") != u"will-be-removed"_s;
        }));
    }

    void initTestCase() {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
    }

    void batteryPropertiesByState_data() {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<bool>("attached");
        QTest::newRow("idle") << u"idle"_s << true;
        QTest::newRow("syncing") << u"syncing"_s << true;
        QTest::newRow("backup") << u"backup"_s << true;
        QTest::newRow("disconnected") << u"disconnected"_s << false;
    }

    void nullAndWizardFixtures() {
        const auto bus = QDBusConnection::sessionBus();
        {
            FakeService service(bus);
            QVERIFY(service.start(u"null"_s));
            QVERIFY(service.GetManagedObjects().isEmpty());
            QCOMPARE(service.property("LibrarySummary").toString(), u"0 folders"_s);
        }
        FakeService service(bus);
        QVERIFY(service.start(u"wizard"_s));
        const auto devices = service.findChildren<FakeDevice *>();
        QCOMPARE(devices.size(), 1);
        auto *device = devices.first();
        QCOMPARE(device->property("Name"), u"iPod 000A270021397D25"_s);
        const auto entries = service.GetManagedObjects();
        const auto setup = entries.value(device->path()).value(iput::dbus::DeviceInterface);
        QCOMPARE(setup.value(u"NeedsSetup"_s), true);
        QCOMPARE(setup.value(u"SetupStep"_s), 0u);
        QCOMPARE(setup.value(u"SuggestedName"_s), u"My iPod"_s);
        const auto active = device->property("ActiveJob").value<QDBusObjectPath>();
        QCOMPARE(active, noObject());
        QVERIFY(setup.value(u"SetupBlockedReason"_s).toString().isEmpty());
        QString revision;
        device->GetSettings(revision);
        QVERIFY(!device->UpdateSettings(revision, uR"({"setupStep":2,"setupCompleted":true})"_s)
                     .isEmpty());
        QCOMPARE(device->property("SetupStep"), 2u);
        QCOMPARE(device->property("NeedsSetup"), false);
        QCOMPARE(device->property("ActiveJob").value<QDBusObjectPath>(), active);
    }

    void checkingWizardHasAReason() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"wizard-checking"_s));
        const auto devices = service.findChildren<FakeDevice *>();
        QCOMPARE(devices.size(), 1);
        QVERIFY(devices.first()->property("NeedsSetup").toBool());
        QCOMPARE(devices.first()->property("SetupBlockedReason").toString(),
                 setupFinishBlockedReason(true, false, true, false));
    }

    void batteryPropertiesByState() {
        QFETCH(QString, mode);
        QFETCH(bool, attached);
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(mode));
        const auto *device = blueDevice(service);
        QVERIFY(device);
        const auto properties = service.GetManagedObjects()
                                    .value(device->path())
                                    .value(QString::fromLatin1(iput::dbus::DeviceInterface));
        QCOMPARE(properties.value(u"BatteryPercent"_s), attached ? 82 : -1);
        QCOMPARE(properties.value(u"BatteryState"_s), attached ? u"charging"_s : u"unknown"_s);
        QCOMPARE(properties.value(u"BatteryText"_s), attached ? u"82%"_s : QString());
        QCOMPARE(properties.value(u"BatteryDetail"_s), attached ? u"Charging (82%)"_s : QString());
        QCOMPARE(properties.value(u"BatteryIcon"_s), attached ? u"battery-charging"_s : QString());
    }

    void batteryOption() {
        using iput::core::BatteryReading;
        using iput::core::BatteryState;
        QCOMPARE(parseBatteryOption(u"unknown"_s), BatteryReading{});
        QCOMPARE(parseBatteryOption(u"charging"_s), (BatteryReading{-1, BatteryState::Charging}));
        QCOMPARE(parseBatteryOption(u"0"_s), (BatteryReading{0, BatteryState::Discharging}));
        QCOMPARE(parseBatteryOption(u"100"_s), (BatteryReading{100, BatteryState::Discharging}));
        for (const auto &bad : {u""_s, u"101"_s, u"-1"_s, u"50%"_s, u"full"_s})
            QVERIFY(!parseBatteryOption(bad));

        FakeService service(QDBusConnection::sessionBus());
        service.setBattery({});
        QVERIFY(service.start(u"idle"_s));
        const auto *device = blueDevice(service);
        QVERIFY(device);
        const auto properties = service.GetManagedObjects()
                                    .value(device->path())
                                    .value(QString::fromLatin1(iput::dbus::DeviceInterface));
        QCOMPARE(properties.value(u"BatteryPercent"_s), -1);
        QCOMPARE(properties.value(u"BatteryState"_s), u"unknown"_s);
    }

    void backupPreviewPublishesLiveProgress() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"backup"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        // Like the daemon, the published state is the LCD's backup state while a backup runs.
        QCOMPARE(device->property("State").toString(), u"backup"_s);
        QVERIFY(!device->property("CanEject").toBool());
        QVERIFY(!device->property("CanSync").toBool());
        const auto active = device->property("ActiveJob").value<QDBusObjectPath>();
        QVERIFY(active != noObject());
        const auto initial = jobProperties(service, active);
        QCOMPARE(initial.value(u"Kind"_s).toString(), u"backup"_s);
        QCOMPARE(initial.value(u"Progress"_s).toDouble(), 4.2 / 14.6);
        QCOMPARE(device->property("StatusText").toString(),
                 u"Backing up iPod (98 of 341) (4.2 GB of 14.6 GB): VID_0427.m4v"_s);
        QCOMPARE(device->property("UnplugWarning"), QVariant(u"Do not unplug"_s));
        QTRY_VERIFY(jobProperties(service, active).value(u"BytesDone"_s).toULongLong() >
                    4200000000ULL);
        const auto updated = jobProperties(service, active);
        QCOMPARE(device->property("StatusText").toString() + u" -- do not unplug"_s,
                 updated.value(u"ProgressText"_s).toString());
        QVERIFY(updated.value(u"ItemsDone"_s).toUInt() > initial.value(u"ItemsDone"_s).toUInt());
    }

    void syncAndSetupFacts() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"idle"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        QVERIFY(device->property("CanSync").toBool());
        QCOMPARE(device->property("UnplugWarning"), QVariant(QString()));
        QString revision;
        device->GetSettings(revision);
        revision = device->UpdateSettings(revision, uR"({"setupCompleted":false})"_s);
        QVERIFY(!revision.isEmpty());
        QVERIFY(device->property("NeedsSetup").toBool());
        QVERIFY(!device->property("CanSync").toBool());
        QVERIFY(device->property("CanEject").toBool());
        QVERIFY(!device->UpdateSettings(revision, uR"({"setupCompleted":true})"_s).isEmpty());
        QVERIFY(device->property("CanSync").toBool());
        QVERIFY(device->Sync() != noObject());
        QCOMPARE(device->property("UnplugWarning"), QVariant(u"Do not unplug"_s));
    }

    void syncAndEjectFollowsSync() {
        const auto bus = QDBusConnection::sessionBus();
        {
            FakeService service(bus);
            QVERIFY(service.start(u"idle"_s));
            auto *device = blueDevice(service);
            QVERIFY(device);
            const auto linked = device->SyncAndEject();
            QVERIFY(linked != noObject());
            QCOMPARE(jobProperties(service, linked).value(u"Kind"_s).toString(), u"sync"_s);
            QCOMPARE(device->property("State").toString(), u"syncing"_s);
            QTRY_COMPARE(device->property("State").toString(), u"ejecting"_s);
            QCOMPARE(jobProperties(service, linked).value(u"State"_s).toString(), u"running"_s);
            QVERIFY(jobProperties(service, linked)
                        .value(u"ProgressText"_s)
                        .toString()
                        .contains(u"Ejecting"_s));
            QTRY_COMPARE(device->property("State").toString(), u"safe-to-unplug"_s);
            QCOMPARE(jobProperties(service, linked).value(u"State"_s).toString(), u"done"_s);
            QCOMPARE(jobKinds(service), QStringList{u"sync"_s});
        }
        {
            FakeService service(bus);
            QVERIFY(service.start(u"idle"_s));
            auto *device = blueDevice(service);
            const auto sync = device->Sync();
            QTRY_COMPARE(jobProperties(service, sync).value(u"State"_s).toString(), u"done"_s);
            QCOMPARE(device->property("State").toString(), u"ready"_s);
            QCOMPARE(jobKinds(service), QStringList{u"sync"_s});
        }
        {
            FakeService service(bus);
            QVERIFY(service.start(u"idle"_s));
            auto *device = blueDevice(service);
            const auto stopped = device->SyncAndEject();
            QVERIFY(stopped != noObject());
            const auto jobs = service.findChildren<JobObject *>();
            QCOMPARE(jobs.size(), 1);
            jobs.first()->Cancel();
            QTRY_COMPARE(jobProperties(service, stopped).value(u"State"_s).toString(),
                         u"cancelled"_s);
            QCOMPARE(device->property("State").toString(), u"ready"_s);
            QCOMPARE(jobKinds(service), QStringList{u"sync"_s});
        }
        FakeService service(bus);
        QVERIFY(service.start(u"disconnected"_s));
        auto *device = blueDevice(service);
        QVERIFY(!device->property("CanSync").toBool());
        QCOMPARE(device->Sync(), noObject());
        QCOMPARE(device->SyncAndEject(), noObject());
        QVERIFY(jobKinds(service).isEmpty());
    }

    void linkedSyncEjectSetting() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"idle"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        QCOMPARE(device->property("SyncEjectLinked"), QVariant(false));
        QString revision;
        device->GetSettings(revision);
        const auto linked = device->UpdateSettings(revision, uR"({"linkSyncEject":true})"_s);
        QVERIFY(!linked.isEmpty());
        QCOMPARE(device->property("SyncEjectLinked"), QVariant(true));
        QCOMPARE(device->property("SettingsRevision").toString(), linked);
        QVERIFY(device->UpdateSettings(linked, uR"({"linkSyncEject":"on"})"_s).isEmpty());
        QCOMPARE(device->property("SyncEjectLinked"), QVariant(true));
        QString current;
        const auto json = QJsonDocument::fromJson(device->GetSettings(current).toUtf8()).object();
        QCOMPARE(current, linked);
        QCOMPARE(json.value(u"linkSyncEject"_s), QJsonValue(true));
    }

    void mixedPlaylistDrillDown() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"idle"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        QString summary;
        const auto lists = device->BrowseStaging(u"playlists"_s, {}, summary);
        QCOMPARE(summary, u"3 playlists"_s);
        QCOMPARE(lists.size(), 3);
        const auto playlist = std::find_if(lists.cbegin(), lists.cend(), [](const auto &list) {
            return list.value(u"title"_s) == u"for Athena"_s;
        });
        QVERIFY(playlist != lists.cend());
        const auto id = playlist->value(u"id"_s).toString();
        QVERIFY(id.startsWith(u"Playlists/"_s));
        const auto members = device->BrowseStaging(u"members"_s, {{u"parent"_s, id}}, summary);
        QCOMPARE(summary, u"4 items"_s);
        QCOMPARE(members.size(), 4);
        QCOMPARE(members.at(0), members.at(2));
        QCOMPARE(members.at(0).value(u"kind"_s).toString(), u"song"_s);
        QCOMPARE(members.at(3).value(u"kind"_s).toString(), u"music-video"_s);
        QVERIFY(members.at(3).value(u"id"_s).toString().startsWith(u"Music Videos/"_s));
        const auto sources = service.BrowseLibrary(u"playlists"_s, {}, summary);
        const auto source = sources.first().value(u"id"_s).toString();
        const auto libraryMembers =
            service.BrowseLibrary(u"members"_s, {{u"parent"_s, source}}, summary);
        QCOMPARE(summary, u"4 items"_s);
        QCOMPARE(libraryMembers.at(0), libraryMembers.at(2));
        QCOMPARE(libraryMembers.at(3).value(u"kind"_s).toString(), u"music-video"_s);
        QCOMPARE(device->BrowseStaging(
                     u"members"_s, {{u"groupKind"_s, u"playlist"_s}, {u"groupId"_s, id}}, summary),
                 members);
        QCOMPARE(service.BrowseLibrary(u"members"_s,
                                       {{u"groupKind"_s, u"playlist"_s},
                                        {u"groupId"_s, source},
                                        {u"folder"_s, QFileInfo(source).absolutePath()}},
                                       summary),
                 libraryMembers);
        QVERIFY(device->BrowseStaging(u"members"_s, {}, summary).isEmpty());
        const auto saved = device->SaveToLibrary({u"unknown"_s}, u"/home/demo/Music"_s);
        QCOMPARE(jobProperties(service, saved).value(u"ErrorCode"_s).toString(), u"NotFound"_s);
        const auto removed = device->Unstage(playlist->value(u"memberIds"_s).toStringList());
        const auto undo = jobProperties(service, removed).value(u"UndoToken"_s).toString();
        QVERIFY(!undo.isEmpty());
        QCOMPARE(device->ListStaging(u"songs"_s, {}).size(), 2);
        const auto stateOfList = [device, &id] {
            const auto playlists = device->ListStaging(u"playlists"_s, {});
            for (const auto &row : playlists) {
                if (row.value(u"id"_s) == id)
                    return row.value(u"state"_s).toString();
            }
            return QString();
        };
        QVERIFY(stateOfList().isEmpty());
        device->UndoUnstage(undo);
        QCOMPARE(stateOfList(), playlist->value(u"state"_s).toString());
    }

    void failedImportRetryClearsProblems() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"failed-import"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        QVERIFY(device->property("HasInitialBackup").toBool());
        QVERIFY(device->property("CapacityBytes").toULongLong() > 0);
        const auto problems = device->property("Problems").value<Rows>();
        QCOMPARE(problems.size(), 2);
        QVERIFY(!problems.first().value(u"title"_s).toString().isEmpty());
        QCOMPARE(problems.first().value(u"reason"_s).toString(),
                 u"Cannot read device media for fingerprinting"_s);
        QCOMPARE(problems.last().value(u"reason"_s).toString(),
                 u"Device media fingerprint changed"_s);
        QVERIFY(!problems.first().value(u"detail"_s).toString().isEmpty());
        QCOMPARE(device->property("RecoveryAction").toString(), u"retry-prepare"_s);
        const auto path = device->Prepare();
        QVERIFY(path != noObject());
        QCOMPARE(jobProperties(service, path).value(u"State"_s).toString(), u"done"_s);
        QVERIFY(device->property("Problems").value<Rows>().isEmpty());
        QVERIFY(device->property("RecoveryAction").toString().isEmpty());
    }

    void libraryViewFiltersItemsAfterFolderKindChange() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"idle"_s));
        QVERIFY(!service.ListLibrary(u"songs"_s, {}).isEmpty());
        const auto videos = service.ListLibrary(u"music-videos"_s, {});
        QVERIFY(!videos.isEmpty());

        QString revision;
        const auto settings = QJsonDocument::fromJson(service.GetSettings(revision).toUtf8());
        auto folders = settings.object().value(u"libraryFolders"_s).toArray();
        QCOMPARE(folders.size(), 2);
        auto mixed = folders.first().toObject();
        QCOMPARE(mixed.value(u"kind"_s).toString(), u"all"_s);
        mixed.insert(u"kind"_s, u"music-videos"_s);
        folders[0] = mixed;
        const QJsonDocument patch(QJsonObject{{u"libraryFolders"_s, folders}});
        QVERIFY(!service.UpdateSettings(revision, QString::fromUtf8(patch.toJson())).isEmpty());

        QString summary;
        QVERIFY(service.BrowseLibrary(u"songs"_s, {}, summary).isEmpty());
        QCOMPARE(service.ListLibrary(u"music-videos"_s, {}), videos);
    }

    void emptySettingsPatchPreservesCliFixtureFolders() {
        FakeService service(QDBusConnection::sessionBus());
        service.setCliFixture({true});
        QVERIFY(service.start(u"idle"_s));
        const auto music = QDir::home().filePath(u"Music"_s);
        const auto other = QDir::home().filePath(u"Other Music"_s);
        const auto folders = service.ListLibrary(u"folders"_s, {});
        for (const auto &id : {music, other}) {
            QVERIFY(std::any_of(folders.cbegin(), folders.cend(),
                                [&](const auto &row) { return row.value(u"id"_s) == id; }));
        }

        const auto scopedSongs = [&](const QString &folder) {
            QString summary;
            return service.BrowseLibrary(u"songs"_s, {{u"folder"_s, folder}}, summary);
        };
        const auto musicTracks = scopedSongs(music);
        const auto otherTracks = scopedSongs(other);
        QVERIFY(!musicTracks.isEmpty());
        QCOMPARE(otherTracks.size(), 2);

        QString revision;
        service.GetSettings(revision);
        QVERIFY(!service.UpdateSettings(revision, u"{}"_s).isEmpty());
        QCOMPARE(service.ListLibrary(u"folders"_s, {}), folders);
        QCOMPARE(scopedSongs(music), musicTracks);
        QCOMPARE(scopedSongs(other), otherTracks);
    }

    void libraryAlbumsUseMemberArtwork() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"idle"_s));
        const auto music = QDir::home().filePath(u"Music"_s);
        for (const auto &query : {QVariantMap{}, QVariantMap{{u"folder"_s, music}}}) {
            QString summary;
            const auto albums = service.BrowseLibrary(u"albums"_s, query, summary);
            const auto album = std::find_if(albums.cbegin(), albums.cend(), [](const auto &row) {
                return row.value(u"title"_s) == u"Shadow of the Moon"_s;
            });
            QVERIFY(album != albums.cend());
            const auto artwork = album->value(u"artwork"_s).toString();
            QCOMPARE(QFileInfo(artwork).fileName(), u"c2.svg"_s);
            QVERIFY(QFileInfo::exists(artwork));
            QCOMPARE(album->value(u"image"_s).toString(), QUrl::fromLocalFile(artwork).toString());
        }
    }

    void libraryScanPublishesPendingFolderAndQueuesSecondAdd() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"scanning-library"_s));
        const auto pending = service.ListLibrary(u"folders"_s, {});
        QCOMPARE(pending.size(), 1);
        QCOMPARE(pending.first().value(u"reason"_s).toString(), u"Scanning..."_s);
        QCOMPARE(service.AddLibraryFolder(u"relative"_s, u"music"_s), noObject());
        const auto first = service.property("Jobs").value<QList<QDBusObjectPath>>();
        QCOMPARE(first.size(), 1);
        // Like the daemon, Library work waits its turn instead of failing as busy.
        const auto second = service.AddLibraryFolder(u"/mock/second"_s, u"music"_s);
        QVERIFY(second != noObject() && second != first.first());
        QCOMPARE(service.AddLibraryFolder(u"/mock/second"_s, u"all"_s), second);
        const auto rescan = service.RescanLibrary();
        QVERIFY(rescan != noObject() && rescan != second);
        QCOMPARE(service.RescanLibrary(), rescan);
        QCOMPARE(jobProperties(service, first.first()).value(u"State"_s).toString(), u"running"_s);
        QVERIFY(jobProperties(service, first.first()).value(u"Progress"_s).toDouble() > 0);
        QCOMPARE(jobProperties(service, second).value(u"State"_s).toString(), u"queued"_s);
        QCOMPARE(service.ListLibrary(u"folders"_s, {}).size(), 1);
        QTRY_COMPARE(jobProperties(service, first.first()).value(u"State"_s).toString(), u"done"_s);
        QCOMPARE(jobProperties(service, second).value(u"State"_s).toString(), u"running"_s);
        QTRY_COMPARE_WITH_TIMEOUT(jobProperties(service, rescan).value(u"State"_s).toString(),
                                  u"done"_s, 10000);
        QCOMPARE(jobProperties(service, second).value(u"State"_s).toString(), u"done"_s);
        const auto folders = service.ListLibrary(u"folders"_s, {});
        QCOMPARE(folders.size(), 2);
        QCOMPARE(folders.last().value(u"id"_s).toString(), u"/mock/second"_s);
        QString revision;
        const auto settings = QJsonDocument::fromJson(service.GetSettings(revision).toUtf8());
        QCOMPARE(settings[u"libraryFolders"_s][1][u"kind"_s].toString(), u"all"_s);
    }

    void disconnectedPlaylistRemovalIsVisibleAndUndoable() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"disconnected"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        const auto removedRow = [device] {
            for (const auto &row : device->ListStaging(u"playlists"_s, {})) {
                if (row.value(u"title"_s) == u"Дорожная"_s)
                    return row;
            }
            return QVariantMap{};
        };
        QCOMPARE(removedRow().value(u"state"_s), u"will-be-removed"_s);
        QCOMPARE(device->property("PendingRemoves").toUInt(), 0u); // Tracks only.
        QCOMPARE(device->property("PlanSummary").toString(),
                 u"3 will be added, 1 will be removed, 1 is converting"_s);
        const auto token = device->property("UndoToken").toString();
        QVERIFY(!token.isEmpty());
        QCOMPARE(removedRow().value(u"undoToken"_s), token);
        QVERIFY(removedRow().value(u"canUndo"_s).toBool());
        device->UndoUnstage(token);
        QCOMPARE(removedRow().value(u"state"_s), u"none"_s);
        QVERIFY(!removedRow().value(u"canUndo"_s).toBool());
        QCOMPARE(device->property("PlanSummary").toString(), u"3 will be added, 1 is converting"_s);
        QVERIFY(device->property("UndoToken").toString().isEmpty());
    }

    void cleanupAndEditRewriteFixture() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"idle"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        QVERIFY(device->property("CanCleanUp").toBool());
        QCOMPARE(device->property("NeedsInfoCount").toUInt(), 4u);
        QCOMPARE(device->property("FixAllLabel").toString(), u"Fix All Metadata (4)"_s);
        QCOMPARE(device->property("StorageHeadline").toString(), u"161.7 GB free of 476.7 GB"_s);
        QString summary;
        const auto pageCount = [&](const QString &view, const QVariantMap &query = {}) {
            return device->BrowseStaging(view, query, summary)
                .value(0)
                .value(u"needsInfoCount"_s, -1)
                .toInt();
        };
        QCOMPARE(pageCount(u"music-videos"_s), 4);
        QCOMPARE(pageCount(u"music-videos"_s, {{u"limit"_s, 1u}}), 1);
        QCOMPARE(pageCount(u"music-videos"_s, {{u"offset"_s, 4u}}), 0);
        QCOMPARE(pageCount(u"songs"_s), 0);
        const auto videos = [&] { return device->ListStaging(u"music-videos"_s, {}); };
        const auto find = [](const Rows &rows, const QString &title) -> QVariantMap {
            for (const auto &row : rows) {
                if (row.value(u"title"_s) == title)
                    return row;
            }
            return {};
        };
        const auto dirtyTitle = u"Renaissance Faire [Official Video]"_s;
        const auto cleanTitle = u"Renaissance Faire"_s;
        const auto dirty = find(videos(), dirtyTitle);
        QVERIFY(dirty.value(u"canCleanUp"_s).toBool());
        QVERIFY(dirty.value(u"canEdit"_s).toBool());
        QVERIFY(dirty.value(u"needsInfo"_s).toBool());
        QCOMPARE(dirty.value(u"needsInfoReason"_s).toString(), u"Missing cover art"_s);
        QCOMPARE(dirty.value(u"cleanUpLabel"_s).toString(), u"Fix Metadata"_s);
        QCOMPARE(dirty.value(u"categoryCleanUpLabel"_s).toString(),
                 u"Fix Music Videos Metadata (4)"_s);
        QCOMPARE(dirty.value(u"needsInfoLabel"_s), u"Missing cover"_s);
        QCOMPARE(find(videos(), u"VID_0427"_s).value(u"needsInfoLabel"_s), u"Missing title"_s);
        const auto oldId = dirty.value(u"id"_s).toString();
        const auto done = [&](const QDBusObjectPath &job, const QString &kind) {
            const auto props = jobProperties(service, job);
            QCOMPARE(props.value(u"Kind"_s).toString(), kind);
            QCOMPARE(props.value(u"State"_s).toString(), u"done"_s);
        };
        done(device->CleanUp(u"category"_s, {u"songs"_s}), u"cleanup"_s);
        QVERIFY(!find(videos(), dirtyTitle).isEmpty());
        QSignalSpy staging(device, &FakeDevice::StagingChanged);
        done(device->CleanUp(u"items"_s, {oldId, oldId}), u"cleanup"_s);
        QCOMPARE(staging.size(), 1);
        const auto cleaned = find(videos(), cleanTitle);
        QVERIFY(cleaned.value(u"needsInfo"_s).toBool());
        const auto cleanedId = cleaned.value(u"id"_s).toString();
        QVERIFY(cleanedId != oldId);
        QVERIFY(find(videos(), dirtyTitle).isEmpty());
        QCOMPARE(device->property("PendingUpdates").toUInt(), 1u);

        const auto cover = QFINDTESTDATA("../../app/icons/plastic-light/64.png");
        QVERIFY(!cover.isEmpty());
        const auto artist = u"Canonical Artist"_s;
        const auto oldArtist = cleaned.value(u"artist"_s).toString();
        QSignalSpy settings(&service, &FakeService::SettingsChanged);
        done(device->EditItem(cleanedId, {{u"artist"_s, artist},
                                          {u"album"_s, u"Ignored for video"_s},
                                          {u"trackNumber"_s, 7u},
                                          {u"coverPath"_s, cover},
                                          {u"rememberArtistAlias"_s, true}}),
             u"edit"_s);
        QCOMPARE(settings.size(), 1);
        const auto edited = find(videos(), cleanTitle);
        QCOMPARE(edited.value(u"artist"_s).toString(), artist);
        QCOMPARE(edited.value(u"albumArtist"_s).toString(), artist);
        QVERIFY(edited.value(u"album"_s).toString().isEmpty());
        QCOMPARE(edited.value(u"trackNumber"_s).toUInt(), 7u);
        QCOMPARE(edited.value(u"artwork"_s).toString(), cover);
        QVERIFY(!edited.value(u"needsInfo"_s).toBool());
        QCOMPARE(device->property("NeedsInfoCount").toUInt(), 3u);
        QString revision;
        const auto app = QJsonDocument::fromJson(service.GetSettings(revision).toUtf8()).object();
        QCOMPARE(app.value(u"artistAliases"_s).toObject().value(oldArtist).toString(), artist);
        bool foundMember = false;
        for (const auto &group : device->ListStaging(u"playlists"_s, {})) {
            QString summary;
            const auto members =
                device->BrowseStaging(u"members"_s, {{u"parent"_s, group.value(u"id"_s)}}, summary);
            foundMember |= find(members, cleanTitle).value(u"id"_s) == edited.value(u"id"_s);
        }
        QVERIFY(foundMember);
        done(device->CleanUp(u"all"_s, {}), u"cleanup"_s);
        QCOMPARE(find(videos(), u"Under a Violet Moon"_s).value(u"artist"_s).toString(), artist);
    }

    void startupSyncRunsAndRetires() {
        FakeService service(QDBusConnection::sessionBus(), 300);
        QVERIFY(service.start(u"syncing"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        QCOMPARE(device->property("State").toString(), u"syncing"_s);
        const auto sync = device->property("ActiveJob").value<QDBusObjectPath>();
        const auto item = service.library().items.at(2).id;
        const auto queued = device->Stage({item});
        QCOMPARE(jobProperties(service, queued).value(u"State"_s).toString(), u"queued"_s);
        QTRY_COMPARE(device->property("State").toString(), u"ready"_s);
        QVERIFY(device->property("LastSync").toLongLong() > 0);
        QVERIFY(device->property("PendingAdds").toUInt() == 1);
        QTRY_VERIFY(!service.GetManagedObjects().contains(sync));
        QTRY_VERIFY(!service.GetManagedObjects().contains(queued));
    }

    void staleClockCompletionCannotFinishRename() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"idle"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        device->holdClock(true);
        const auto clock = device->SetClock();
        QVERIFY(clock != noObject());
        device->holdClock(false);
        QCOMPARE(jobProperties(service, clock).value("State").toString(), u"done"_s);
        device->holdRename(true);
        const auto rename = device->RenameIpod(u"New name"_s);
        QVERIFY(rename != noObject());
        QCoreApplication::processEvents();
        QCOMPARE(jobProperties(service, rename).value("State").toString(), u"running"_s);
        device->holdRename(false);
        QCOMPARE(jobProperties(service, rename).value("State").toString(), u"done"_s);
        QCOMPARE(device->property("IpodName").toString(), u"New name"_s);
    }

    void clockCompletionResumesQueuedStage_data() {
        QTest::addColumn<QString>("failure");
        QTest::newRow("success") << QString{};
        QTest::newRow("failure") << u"Clock refused"_s;
    }

    void clockCompletionResumesQueuedStage() {
        QFETCH(QString, failure);
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"idle"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        device->clockFailure = failure;
        device->holdClock(true);
        const auto clock = device->SetClock();
        QVERIFY(clock != noObject());
        QCoreApplication::processEvents(); // Consume its initial deferred callback while held.
        const auto before = device->property("PendingAdds").toUInt();
        const auto stage = device->Stage({service.library().items.at(2).id});
        QCOMPARE(jobProperties(service, stage).value("State").toString(), u"queued"_s);
        device->holdClock(false);
        QCOMPARE(jobProperties(service, clock).value("State").toString(),
                 failure.isEmpty() ? u"done"_s : u"failed"_s);
        QCOMPARE(jobProperties(service, stage).value("State").toString(), u"done"_s);
        QCOMPARE(device->property("PendingAdds").toUInt(), before + 1);
    }

    void ejectIsRejectedWithoutInterruptingQueuedStaging() {
        FakeService service(QDBusConnection::sessionBus());
        QVERIFY(service.start(u"syncing"_s));
        auto *device = blueDevice(service);
        QVERIFY(device);
        const auto sync = device->property("ActiveJob").value<QDBusObjectPath>();
        const auto remove = device->Unstage({u"Playlists/for Athena.m3u8"_s});
        QCOMPARE(device->Eject(), noObject());
        QVERIFY(!device->property("CanEject").toBool());
        QCOMPARE(device->property("State").toString(), u"syncing"_s);
        QString stateAtRemoval;
        connect(device, &FakeDevice::StagingChanged, this, [&] {
            if (!device->property("UndoToken").toString().isEmpty())
                stateAtRemoval = device->property("State").toString();
        });
        QTRY_COMPARE(jobProperties(service, remove).value(u"State"_s).toString(), u"done"_s);
        QCOMPARE(stateAtRemoval, u"ready"_s);
        QVERIFY(device->property("CanEject").toBool());
        QCOMPARE(jobProperties(service, sync).value(u"State"_s).toString(), u"done"_s);
        QSignalSpy staging(device, &FakeDevice::StagingChanged);
        QSignalSpy library(&service, &FakeService::LibraryChanged);
        QString revision;
        device->GetSettings(revision);
        QVERIFY(!device->UpdateSettings(revision, uR"({"name":"Renamed"})"_s).isEmpty());
        QVERIFY(device->property("UndoText").toString().contains(u"Renamed"_s));
        QCOMPARE(staging.size(), 0);
        QCOMPARE(library.size(), 1);
    }
};

QTEST_GUILESS_MAIN(FakeIputdTest)
#include "tst_fake_iputd.moc"
