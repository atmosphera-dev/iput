// SPDX-License-Identifier: GPL-3.0-or-later
#include "client-types.h"

#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QtTest>

using namespace IPut::Client;

class ClientTypesTest : public QObject {
    Q_OBJECT

private slots:
    void unpackWireTypes();
    void mergePartialProperties();
    void decodeBattery();
    void restoreHintUsesGuid();
    void syncEjectFacts();
    void displayProblemReason();
    void decodeItemRows();
    void decodeCleanupRows();
    void typePaginationArguments();
    void sortDevicesByNameAndPath();
    void detectTerminalJobs();
    void decodeJobResultProperties();
    void missingJobIsNotAnError();
};

void ClientTypesTest::unpackWireTypes() {
    const QList<QDBusObjectPath> paths{QDBusObjectPath("/devices/A"),
                                       QDBusObjectPath("/devices/B")};
    const DictionaryList problems{
        {{"code", "NoSpace"}, {"count", 2u}, {"items", QStringList{"x", "y"}}}};
    const QVariantMap props{{"ActiveJob", QVariant::fromValue(QDBusVariant(
                                              QVariant::fromValue(QDBusObjectPath("/jobs/1"))))},
                            {"Devices", QVariant::fromValue(paths)},
                            {"Problems", QVariant::fromValue(problems)},
                            {"FreeBytes", 9000000000ULL}};
    const auto decoded = unpack(props).toMap();
    QCOMPARE(decoded.value("ActiveJob").toString(), QStringLiteral("/jobs/1"));
    QCOMPARE(decoded.value("Devices").toStringList(), (QStringList{"/devices/A", "/devices/B"}));
    QVERIFY(decoded.value("Problems").toList() == QVariantList{problems.first()});
    QCOMPARE(decoded.value("FreeBytes").toULongLong(), 9000000000ULL);
    QCOMPARE(unpack(QVariant::fromValue(DictionaryList())).toList().size(), 0);
}

void ClientTypesTest::mergePartialProperties() {
    QVariantMap snapshot{{"State", "idle"}, {"Revision", "old"}, {"ApiVersion", 1u}};
    mergeProperties(
        snapshot,
        {{"State", "busy"}, {"ActiveJob", QVariant::fromValue(QDBusObjectPath("/jobs/1"))}},
        {"Revision", "NotPresent"});
    const QVariantMap expected{{"State", "busy"}, {"ActiveJob", "/jobs/1"}, {"ApiVersion", 1u}};
    QCOMPARE(snapshot, expected);
    mergeProperties(snapshot, {}, {});
    QCOMPARE(snapshot, expected);
}

void ClientTypesTest::decodeBattery() {
    QVariantMap properties;
    QCOMPARE(decodeDeviceBattery(properties).percent, -1);
    QCOMPARE(decodeDeviceBattery(properties).state, QStringLiteral("unknown"));
    mergeProperties(properties,
                    {{"BatteryPercent", 82},
                     {"BatteryState", QStringLiteral("charging")},
                     {"BatteryText", QStringLiteral("82%")},
                     {"BatteryDetail", QStringLiteral("Charging (82%)")},
                     {"BatteryIcon", QStringLiteral("battery-charging")}},
                    {});
    const auto charged = decodeDeviceBattery(properties);
    QCOMPARE(charged.percent, 82);
    QCOMPARE(charged.state, QStringLiteral("charging"));
    QCOMPARE(charged.text, QStringLiteral("82%"));
    QCOMPARE(charged.detail, QStringLiteral("Charging (82%)"));
    QCOMPARE(charged.icon, QStringLiteral("battery-charging"));
    mergeProperties(properties, {{"BatteryPercent", -1}}, {});
    const auto detached = decodeDeviceBattery(properties);
    QCOMPARE(detached.percent, -1);
    QCOMPARE(detached.state, QStringLiteral("unknown"));
    QVERIFY(detached.text.isEmpty());
    QVERIFY(detached.detail.isEmpty());
    QVERIFY(detached.icon.isEmpty());
}

void ClientTypesTest::restoreHintUsesGuid() {
    QVariantMap device{
        {"Guid", "000A270021397D25"}, {"Name", "000A270021397D26"}, {"RecoveryAction", "restore"}};
    QCOMPARE(restoreHint(device),
             QStringLiteral("Restore from a backup with: iput backups 000A270021397D25, then "
                            "iput restore 000A270021397D25 <backup>"));
    device["RecoveryAction"] = "retry-prepare";
    QVERIFY(restoreHint(device).isEmpty());
    QVERIFY(restoreHint({}).isEmpty());
}

void ClientTypesTest::syncEjectFacts() {
    QVERIFY(!syncEjectLinked({}));
    QVERIFY(!canSyncAndEject({}));
    QVERIFY(syncEjectLinked({{"SyncEjectLinked", true}}));
    QVERIFY(!syncEjectLinked({{"SyncEjectLinked", false}, {"CanSync", true}}));
    for (const bool canSync : {false, true}) {
        const QVariantMap device{{"CanSync", canSync}, {"SyncEjectLinked", !canSync}};
        QCOMPARE(canSyncAndEject(device), canSync);
    }
    const QVariantMap sync{{"Kind", "sync"}, {"State", "running"}};
    QVERIFY(deviceSyncing({{"State", "syncing"}, {"CanStopSync", true}}, {}));
    QVERIFY(deviceSyncing({{"State", "syncing"}}, sync));
    QVERIFY(!deviceSyncing({{"State", "ejecting"}}, sync));
    const QVariantMap restore{{"Kind", "restore"}, {"State", "running"}};
    QVERIFY(!deviceSyncing({{"State", "syncing"}}, restore));
}

void ClientTypesTest::displayProblemReason() {
    const auto detail = QStringLiteral("Track: Cannot read");
    const auto reason = QStringLiteral("Cannot read");
    QCOMPARE(problemDisplayReason({{"detail", detail}, {"reason", reason}}), reason);
    QCOMPARE(problemDisplayReason({{"detail", detail}}), detail);
    QCOMPARE(problemDisplayReason({{"detail", detail}, {"reason", QString()}}), QString());
}

void ClientTypesTest::decodeItemRows() {
    const DictionaryList wire{{{"id", "one"},
                               {"kind", "song"},
                               {"title", "Title"},
                               {"artist", "Artist"},
                               {"album", "Album"},
                               {"albumArtist", "Album artist"},
                               {"trackNumber", 4u},
                               {"discNumber", 2u},
                               {"durationMs", 180000ULL},
                               {"sizeBytes", 9000000000ULL},
                               {"count", 3u},
                               {"state", "converting"},
                               {"progress", 0.5},
                               {"artwork", "/art.png"},
                               {"available", false},
                               {"reason", "offline"}},
                              {{"id", "two"}, {"kind", "folder"}}};
    const auto items = decodeItems(unpack(QVariant::fromValue(wire)).toList());
    QCOMPARE(items.size(), 2);
    const auto &first = items.first();
    QCOMPARE(first.id, QStringLiteral("one"));
    QCOMPARE(first.kind, QStringLiteral("song"));
    QCOMPARE(first.title, QStringLiteral("Title"));
    QCOMPARE(first.artist, QStringLiteral("Artist"));
    QCOMPARE(first.album, QStringLiteral("Album"));
    QCOMPARE(first.albumArtist, QStringLiteral("Album artist"));
    QCOMPARE(first.trackNumber, 4u);
    QCOMPARE(first.discNumber, 2u);
    QCOMPARE(first.durationMs, 180000ULL);
    QCOMPARE(first.sizeBytes, 9000000000ULL);
    QCOMPARE(first.count, 3u);
    QCOMPARE(first.state, QStringLiteral("converting"));
    QCOMPARE(first.progress, 0.5);
    QCOMPARE(first.artwork, QStringLiteral("/art.png"));
    QVERIFY(!first.available);
    QCOMPARE(first.reason, QStringLiteral("offline"));
    QCOMPARE(items.last().id, QStringLiteral("two"));
    QVERIFY(items.last().available);
    QCOMPARE(items.last().progress, -1.0);
    QVERIFY(decodeItems({}).isEmpty());
}

void ClientTypesTest::decodeCleanupRows() {
    const DictionaryList wire{{{"id", "Music/track.mp3"},
                               {"kind", "song"},
                               {"needsInfo", true},
                               {"needsInfoReason", "Missing cover art"},
                               {"canCleanUp", true},
                               {"canEdit", true},
                               {"cleanUpLabel", "Fix Metadata"},
                               {"editLabel", "Edit..."},
                               {"categoryCleanUpLabel", "Fix Songs Metadata"}},
                              {{"id", "Playlists/Empty.m3u8"}, {"kind", "playlist"}}};
    const auto items = decodeItems(unpack(QVariant::fromValue(wire)).toList());
    QCOMPARE(items.size(), 2);
    QVERIFY(items[0].needsInfo && items[0].canCleanUp && items[0].canEdit);
    QCOMPARE(items[0].needsInfoReason, QStringLiteral("Missing cover art"));
    QCOMPARE(items[0].cleanUpLabel, QStringLiteral("Fix Metadata"));
    QCOMPARE(items[0].editLabel, QStringLiteral("Edit..."));
    QCOMPARE(items[0].categoryCleanUpLabel, QStringLiteral("Fix Songs Metadata"));
    QVERIFY(!items[1].needsInfo && !items[1].canCleanUp && !items[1].canEdit);
}

void ClientTypesTest::typePaginationArguments() {
    const auto query = libraryQuery({{"parent", "artist"}, {"offset", 4}, {"limit", 10.0}});
    QCOMPARE(query.value("parent").toString(), QStringLiteral("artist"));
    QCOMPARE(query.value("offset").metaType().id(), static_cast<int>(QMetaType::UInt));
    QCOMPARE(query.value("offset").toUInt(), 4u);
    QCOMPARE(query.value("limit").metaType().id(), static_cast<int>(QMetaType::UInt));
    QCOMPARE(query.value("limit").toUInt(), 10u);
    const QVariantMap invalid{{"offset", -1}, {"limit", 1.5}};
    QCOMPARE(libraryQuery(invalid), invalid);
    const QVariantMap overflow{{"offset", 4294967296ULL}, {"limit", true}};
    QCOMPARE(libraryQuery(overflow), overflow);
    QVERIFY(libraryQuery({}).isEmpty());
}

void ClientTypesTest::sortDevicesByNameAndPath() {
    const ObjectProperties devices{
        {"/z", {{"Name", "aLPHa"}}}, {"/a", {{"Name", "Zulu"}}}, {"/m", {{"Name", "Alpha"}}}};
    QCOMPARE(sortedDevicePaths(devices), (QStringList{"/m", "/z", "/a"}));
    QVERIFY(sortedDevicePaths({}).isEmpty());
}

void ClientTypesTest::detectTerminalJobs() {
    QVERIFY(isTerminalJobState("done"));
    QVERIFY(isTerminalJobState("failed"));
    QVERIFY(isTerminalJobState("cancelled"));
    QVERIFY(!isTerminalJobState("queued"));
    QVERIFY(!isTerminalJobState("running"));
    QVERIFY(!isTerminalJobState({}));
}

void ClientTypesTest::decodeJobResultProperties() {
    const auto failed = jobResultFromProperties({{"State", "failed"},
                                                 {"ErrorCode", "org.iput.IPut1.Error.NoSpace"},
                                                 {"Message", "Not enough space"}});
    QCOMPARE(failed.state, QStringLiteral("failed"));
    QCOMPARE(failed.errorCode, QStringLiteral("org.iput.IPut1.Error.NoSpace"));
    QCOMPARE(failed.message, QStringLiteral("Not enough space"));

    const QVariantMap doneProperties{{"State", "done"}, {"ErrorCode", ""}, {"Message", ""}};
    const auto done = jobResultFromProperties(doneProperties);
    QCOMPARE(done.state, QStringLiteral("done"));
    QVERIFY(done.errorCode.isEmpty());
    QVERIFY(done.message.isEmpty());
    auto properties = doneProperties;
    properties["State"] = "running";
    QVERIFY(jobResultFromProperties(properties).state.isEmpty());

    properties["State"] = "cancelled";
    QCOMPARE(jobResultFromProperties(properties).state, QStringLiteral("cancelled"));
    properties.remove("Message");
    QVERIFY(jobResultFromProperties(properties).state.isEmpty());
}

void ClientTypesTest::missingJobIsNotAnError() {
    QVERIFY(isMissingJobReply("org.freedesktop.DBus.Error.UnknownObject", false));
    QVERIFY(isMissingJobReply("org.freedesktop.DBus.Error.UnknownInterface", false));
    QVERIFY(isMissingJobReply("org.freedesktop.DBus.Error.NameHasNoOwner", false));
    QVERIFY(isMissingJobReply({}, true));
    QVERIFY(!isMissingJobReply({}, false));
    QVERIFY(!isMissingJobReply("org.freedesktop.DBus.Error.NoReply", false));
    QVERIFY(!isMissingJobReply("org.freedesktop.DBus.Error.AccessDenied", false));
    const auto result = unknownJobResult();
    QCOMPARE(result.state, QStringLiteral("finished-unknown"));
    QVERIFY(result.errorCode.isEmpty());
    QVERIFY(result.message.isEmpty());
}

QTEST_APPLESS_MAIN(ClientTypesTest)
#include "client-types-test.moc"
