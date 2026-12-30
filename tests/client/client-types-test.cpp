// SPDX-License-Identifier: GPL-3.0-or-later
#include "client-types.h"
#include "iput-dbus-contract.h"

#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;

class ClientTypesTest : public QObject {
    Q_OBJECT

private slots:
    void playFieldsAndSortArguments() {
        const auto rows = decodeItems({QVariantMap{{"plays", 42u},
                                                   {"lastPlayed", 1700000000LL},
                                                   {"added", 1600000000LL},
                                                   {"playsText", "42 plays"},
                                                   {"playsDetail", "Yesterday"}}});
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().plays, 42u);
        QCOMPARE(rows.first().lastPlayed, 1700000000LL);
        QCOMPARE(rows.first().added, 1600000000LL);
        QCOMPARE(rows.first().playsText, u"42 plays"_s);
        QCOMPARE(rows.first().playsDetail, u"Yesterday"_s);
        const BrowseTarget target;
        QVERIFY(!browseArguments(target, {}).contains(u"sort"_s));
        BrowseQuery query;
        query.sort = u"most-played"_s;
        QCOMPARE(browseArguments(target, query).value(u"sort"_s).toString(), query.sort);
        const auto empty = decodeItems({QVariantMap{}}).first();
        QCOMPARE(empty.plays, 0u);
        QVERIFY(empty.playsText.isEmpty());
        QVERIFY(empty.playsDetail.isEmpty());
    }

    void firstImportPromptLifetime() {
        FirstImportPrompt prompt;
        QVariantMap device{{"State", "ready"},
                           {"NeedsSetup", true},
                           {"FirstImportChoice", QVariantMap{{"title", "Copy Gift?"}}}};
        prompt.observe(device);
        QVERIFY(!prompt.open());
        device.insert("NeedsSetup", false);
        prompt.observe(device);
        QVERIFY(prompt.open());
        prompt.dismiss();
        QVERIFY(!prompt.open());
        device.insert("Name", "Updated name");
        prompt.observe(device);
        QVERIFY(!prompt.open());
        auto busy = device;
        busy.insert("FirstImportChoice", QVariantMap{});
        prompt.observe(busy);
        QVERIFY(!prompt.open());
        prompt.observe(device);
        QVERIFY(!prompt.open()); // A hidden offer is not a new attachment.
        prompt.request();
        QVERIFY(prompt.open());
        prompt.dismiss();
        device.insert("State", "disconnected");
        prompt.observe(device);
        prompt.request();
        QVERIFY(!prompt.open());
        device.insert("State", "ready");
        prompt.observe(device);
        QVERIFY(prompt.open());
        device.insert("FirstImportChoice", QVariantMap{});
        prompt.observe(device);
        QVERIFY(!prompt.open());
        prompt.request();
        QVERIFY(!prompt.open());
        FirstImportPrompt reopenedApp;
        device.insert("FirstImportChoice", QVariantMap{{"title", "Copy Gift?"}});
        reopenedApp.observe(device);
        QVERIFY(reopenedApp.open());
        device.insert("State", "safe-to-unplug");
        reopenedApp.observe(device);
        QVERIFY(!reopenedApp.open());
        QVERIFY(offersFirstImportChoice(
            intentOutcome(QString::fromLatin1(iput::dbus::NeedsFirstImportChoice), {}, true)));
        QVERIFY(!offersFirstImportChoice(
            intentOutcome(QString::fromLatin1(iput::dbus::NeedsFirstSyncChoice), {}, true)));
    }
    void unpackWireTypes();
    void mergePartialProperties();
    void lcdBatteryPresentation();
    void lcdMapping_data();
    void lcdMapping();
    void lcdBatteryRule_data();
    void lcdBatteryRule();
    void rowMarkerIcons();
    void rowMarkerUsesCurrentWireState();
    void restoreHintUsesGuid();
    void syncEjectFacts();
    void backupFacts();
    void firstSyncDialogText();
    void firstSyncChoiceOutcome();
    void displayProblemReason();
    void decodeItemRows();
    void decodeCleanupRows();
    void typePaginationArguments();
    void sortDevicesByNameAndPath();
    void detectTerminalJobs();
    void decodeJobResultProperties();
    void missingJobIsNotAnError();
    void operationEffects();
    void recoveryReplyOwnership();
};

void ClientTypesTest::operationEffects() {
    const QVariantMap ready{{"State", "ready"}, {"NeedsSetup", false}};
    QVERIFY(operationEffectObserved(u"setup"_s, ready));
    QVERIFY(!operationEffectObserved(u"setup"_s, {{"State", "ready"}}));
    QVERIFY(!operationEffectObserved(u"setup"_s, {{"State", "ready"}, {"NeedsSetup", true}}));
    QVERIFY(!operationEffectObserved(u"setup"_s, {{"State", "new"}, {"NeedsSetup", true}}));
    QVERIFY(operationEffectObserved(u"prepare"_s, ready));
    QVERIFY(operationEffectObserved(u"prepare"_s, {{"State", "new"}}));
    QVERIFY(operationEffectObserved(u"eject"_s, {{"State", "safe-to-unplug"}}));
    QVERIFY(!operationEffectObserved(u"eject"_s, ready));
    QVERIFY(!operationEffectObserved(u"sync"_s, ready));
    QVERIFY(!operationEffectObserved(u"backup"_s, ready));
    QVERIFY(!operationEffectObserved(u"edit"_s, ready));
    QVERIFY(!operationEffectObserved(u"setup"_s, {}));
}

void ClientTypesTest::recoveryReplyOwnership() {
    QVERIFY(recoveryReplyMatches({}, u":1.2"_s, u":1.2"_s, 7, 7));
    QVERIFY(recoveryReplyMatches(u":1.2"_s, u":1.2"_s, u":1.2"_s, 7, 7));
    QVERIFY(!recoveryReplyMatches(u":1.3"_s, u":1.2"_s, u":1.2"_s, 7, 7));
    QVERIFY(!recoveryReplyMatches({}, u":1.2"_s, u":1.2"_s, 7, 8));
    QVERIFY(!recoveryReplyMatches({}, u":1.2"_s, u":1.3"_s, 7, 7));
    QVERIFY(!recoveryReplyMatches({}, u":1.2"_s, {}, 7, 7));
    QVERIFY(!recoveryReplyMatches({}, {}, {}, 7, 7));
}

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

void ClientTypesTest::lcdBatteryPresentation() {
    QVariantMap properties{{"State", QStringLiteral("ready")}};
    QCOMPARE(deviceLcd(properties, {}).battery.percent, -1);
    QCOMPARE(deviceLcd(properties, {}).battery.state, QStringLiteral("unknown"));
    mergeProperties(properties,
                    {{"BatteryPercent", 82},
                     {"BatteryState", QStringLiteral("charging")},
                     {"BatteryText", QStringLiteral("82%")},
                     {"BatteryDetail", QStringLiteral("Charging (82%)")},
                     {"BatteryIcon", QStringLiteral("battery-charging")}},
                    {});
    const auto lcd = deviceLcd(properties, {});
    QCOMPARE(lcd.text, QStringLiteral("82%"));
    const auto charged = lcd.battery;
    QCOMPARE(charged.percent, 82);
    QCOMPARE(charged.state, QStringLiteral("charging"));
    QCOMPARE(charged.text, QStringLiteral("82%"));
    QCOMPARE(charged.detail, QStringLiteral("Charging (82%)"));
    QCOMPARE(charged.icon, QStringLiteral("battery-charging"));
    for (const auto level : {"battery-4", "battery-3", "battery-2", "battery-1", "battery"}) {
        mergeProperties(properties,
                        {{"BatteryState", QStringLiteral("discharging")},
                         {"BatteryIcon", QString::fromLatin1(level)}},
                        {});
        const auto discharging = deviceLcd(properties, {}).battery;
        QCOMPARE(discharging.state, QStringLiteral("discharging"));
        QCOMPARE(discharging.icon, QString::fromLatin1(level));
    }
    mergeProperties(properties, {{"BatteryPercent", -1}}, {});
    const auto detached = deviceLcd(properties, {}).battery;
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

void ClientTypesTest::lcdMapping_data() {
    QTest::addColumn<QVariantMap>("device");
    QTest::addColumn<QVariantMap>("job");
    QTest::addColumn<QString>("artwork");
    QTest::addColumn<QString>("icon");
    QTest::addColumn<QString>("text");
    QTest::addColumn<int>("charge");
    const auto row = [](const char *name, const char *state, const char *artwork, const char *icon,
                        const char *text = "", QVariantMap device = {}, QVariantMap job = {},
                        int charge = -1) {
        device.insert("State", QString::fromLatin1(state));
        QTest::newRow(name) << device << job << QString::fromLatin1(artwork)
                            << QString::fromLatin1(icon) << QString::fromLatin1(text) << charge;
    };
    const QVariantMap lowSpace{
        {"Problems", QVariantList{QVariantMap{{"code", QStringLiteral("NotEnoughDeviceSpace")}}}}};
    row("disconnected", "disconnected", "unplugged", "", "", lowSpace);
    row("connected", "connected", "lit", "plug-connected");
    row("ready", "ready", "lit", "battery", "82%", {{"BatteryPercent", 82}}, {}, 82);
    row("ready-2", "ready", "lit", "battery", "58%", {{"BatteryPercent", 58}}, {}, 58);
    row("empty-battery", "ready", "lit", "battery", "0%", {{"BatteryPercent", 0}}, {}, 0);
    row("unknown-battery", "ready", "lit", "plug-connected", "", {{"BatteryPercent", -1}});
    row("charging-without-charge", "ready", "lit", "battery-charging", "",
        {{"BatteryPercent", -1}, {"BatteryState", QStringLiteral("charging")}});
    row("first-connect", "first-connect", "lit", "database-export");
    const QVariantMap backup{{"Kind", QStringLiteral("backup")},
                             {"State", QStringLiteral("running")}};
    row("first-connect-backup", "first-connect", "lit", "backup", "", {}, backup);
    row("ready-backup", "ready", "lit", "backup", "", {{"BatteryPercent", 82}}, backup);
    row("backup-state", "backup", "lit", "backup");
    row("disconnected-backup", "disconnected", "unplugged", "", "", {}, backup);
    row("syncing", "syncing", "lit", "sync", "2 of 3", lowSpace,
        {{"ItemsDone", 2u}, {"ItemsTotal", 3u}});
    row("syncing-2", "syncing", "lit", "sync", "2 of 40", {},
        {{"ItemsDone", 2u}, {"ItemsTotal", 40u}});
    row("syncing-without-count", "syncing", "lit", "sync");
    row("ejecting", "ejecting", "lit", "player-eject");
    row("safe-to-unplug", "safe-to-unplug", "off", "", "", lowSpace);
    row("problem", "problem", "lit", "alert-triangle");
    row("ready-low-space", "ready", "lit", "database-off", "", lowSpace);
    row("problem-low-space", "problem", "lit", "database-off", "", lowSpace);
    row("unknown", "unknown", "unplugged", "");
}

void ClientTypesTest::lcdMapping() {
    QFETCH(QVariantMap, device);
    QFETCH(QVariantMap, job);
    QFETCH(QString, artwork);
    QFETCH(QString, icon);
    QFETCH(QString, text);
    QFETCH(int, charge);
    const auto actual = deviceLcd(device, job);
    QCOMPARE(actual.artwork, artwork);
    QCOMPARE(actual.icon, icon);
    QCOMPARE(actual.text, text);
    QCOMPARE(actual.battery.percent, charge);
}

void ClientTypesTest::lcdBatteryRule_data() {
    QTest::addColumn<QVariantMap>("battery");
    QTest::addColumn<QString>("icon");
    QTest::addColumn<QString>("text");
    QTest::addColumn<int>("charge");
    QTest::addColumn<QString>("detail");
    QTest::newRow("known") << QVariantMap{{"BatteryPercent", 82},
                                          {"BatteryState", QStringLiteral("discharging")},
                                          {"BatteryText", QStringLiteral("82%")},
                                          {"BatteryDetail", QStringLiteral("Battery 82%")}}
                           << QStringLiteral("battery") << QStringLiteral("82%") << 82
                           << QStringLiteral("Battery 82%");
    QTest::newRow("charging-unknown-level")
        << QVariantMap{{"BatteryPercent", -1},
                       {"BatteryState", QStringLiteral("charging")},
                       {"BatteryDetail", QStringLiteral("Charging")},
                       {"BatteryIcon", QStringLiteral("battery-charging")}}
        << QStringLiteral("battery-charging") << QString() << -1 << QStringLiteral("Charging");
    QTest::newRow("nothing-known")
        << QVariantMap{{"BatteryPercent", -1}, {"BatteryState", QStringLiteral("unknown")}}
        << QStringLiteral("plug-connected") << QString() << -1
        << QStringLiteral("Battery level isn't available over USB");
    QTest::newRow("no-battery-properties")
        << QVariantMap{} << QStringLiteral("plug-connected") << QString() << -1
        << QStringLiteral("Battery level isn't available over USB");
    QTest::newRow("charged-unknown-level")
        << QVariantMap{{"BatteryPercent", -1}, {"BatteryState", QStringLiteral("charged")}}
        << QStringLiteral("plug-connected") << QString() << -1
        << QStringLiteral("Battery level isn't available over USB");
    QTest::newRow("real-zero") << QVariantMap{{"BatteryPercent", 0},
                                              {"BatteryState", QStringLiteral("discharging")},
                                              {"BatteryText", QStringLiteral("0%")},
                                              {"BatteryDetail", QStringLiteral("Battery 0%")}}
                               << QStringLiteral("battery") << QStringLiteral("0%") << 0
                               << QStringLiteral("Battery 0%");
}

void ClientTypesTest::lcdBatteryRule() {
    QFETCH(QVariantMap, battery);
    QFETCH(QString, icon);
    QFETCH(QString, text);
    QFETCH(int, charge);
    QFETCH(QString, detail);
    battery.insert("State", QStringLiteral("ready"));
    const auto lcd = deviceLcd(battery, {});
    QCOMPARE(lcd.artwork, QStringLiteral("lit"));
    QCOMPARE(lcd.icon, icon);
    QCOMPARE(lcd.text, text);
    QCOMPARE(lcd.battery.percent, charge);
    QCOMPARE(lcd.detail, detail);
    // Only a known level may draw the battery outline.
    QCOMPARE(lcd.icon == QStringLiteral("battery"), charge >= 0);
    battery.remove("State");
    QCOMPARE(batteryLcd(decodeDeviceBattery(battery)).icon, icon);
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

void ClientTypesTest::backupFacts() {
    const QVariantMap running{{"Kind", "backup"}, {"State", "running"}};
    QVERIFY(deviceBackingUp({{"State", "ready"}}, running));
    QVERIFY(deviceBackingUp({{"State", "backup"}}, {}));
    QVERIFY(!deviceBackingUp({{"State", "ready"}}, {}));
    QVERIFY(!deviceBackingUp({{"State", "ready"}}, {{"Kind", "backup"}, {"State", "done"}}));
    QVERIFY(!deviceBackingUp({{"State", "syncing"}}, {{"Kind", "sync"}, {"State", "running"}}));
    QVERIFY(!deviceBackingUp({{"State", "safe-to-unplug"}}, running));
}

void ClientTypesTest::firstSyncChoiceOutcome() {
    QVERIFY(offersFirstSyncChoice(
        intentOutcome(QString::fromLatin1(iput::dbus::NeedsFirstSyncChoice), {}, true)));
    QVERIFY(
        !offersFirstSyncChoice(intentOutcome(QString::fromLatin1(iput::dbus::NotReady), {}, true)));
    QVERIFY(!offersFirstSyncChoice(intentOutcome({}, {}, true)));
}

void ClientTypesTest::firstSyncDialogText() {
    QVERIFY(firstSyncDialog({{"Name", "Blue iPod"}}).isEmpty());
    QVariantMap device{{"Name", "Blue iPod"},
                       {"FirstSyncChoice", QVariantMap{{"backupText", "Back up: about 17 min"},
                                                       {"syncText", "Sync: about 2 min"},
                                                       {"warningText", ""}}}};
    auto dialog = firstSyncDialog(device);
    QCOMPARE(dialog.value("title").toString(), QStringLiteral("First sync on Blue iPod"));
    QCOMPARE(dialog.value("backupText").toString(), QStringLiteral("Back up: about 17 min"));
    QCOMPARE(dialog.value("syncText").toString(), QStringLiteral("Sync: about 2 min"));
    QVERIFY(dialog.value("warningText").toString().isEmpty());
    QCOMPARE(dialog.value("backupFirstLabel").toString(), QStringLiteral("Back up first"));
    QCOMPARE(dialog.value("syncNowLabel").toString(), QStringLiteral("Sync now"));
    QCOMPARE(dialog.value("cancelLabel").toString(), QStringLiteral("Cancel"));
    device["FirstSyncChoice"] = QVariantMap{{"title", "Daemon title"},
                                            {"warningText", "Removes 3 tracks"},
                                            {"syncNowLabel", "Daemon sync"}};
    dialog = firstSyncDialog(device);
    QCOMPARE(dialog.value("title").toString(), QStringLiteral("Daemon title"));
    QCOMPARE(dialog.value("warningText").toString(), QStringLiteral("Removes 3 tracks"));
    QCOMPARE(dialog.value("syncNowLabel").toString(), QStringLiteral("Daemon sync"));
}

void ClientTypesTest::rowMarkerIcons() {
    const QList<QPair<QString, QString>> cases{
        {"will-be-added", "circle-plus"}, {"queued", "clock"},
        {"added", "circle-check"},        {"on-device", "device-tablet-check"},
        {"copying", "transfer"},          {"converting", "transform"},
        {"missing", "file-off"},          {"not-in-library", "folder-off"}};
    for (const auto &[state, icon] : cases) {
        Item row;
        row.state = state;
        row.markerIcon = "folder-off";
        row.progress = 0.42;
        const auto marker = presentRowMarker(row, false);
        QCOMPARE(marker.icon, icon);
        QCOMPARE(row.progress, 0.42);
    }
    Item waiting;
    waiting.state = "will-be-added";
    const auto marker = presentRowMarker(waiting, true);
    QCOMPARE(marker.text, QStringLiteral("Queued"));
    QCOMPARE(marker.icon, QStringLiteral("clock"));
}

void ClientTypesTest::rowMarkerUsesCurrentWireState() {
    Item row;
    row.id = u"album"_s;
    row.count = 12;
    row.countText = u"12 songs"_s;
    row.state = u"will-be-added"_s;
    row.marker = u"3 songs will be added"_s;
    row.markerIcon = u"plus"_s;
    const auto check = [&](bool syncing, const QString &text, const QString &icon) {
        const auto original = row;
        const auto result = presentRowMarker(row, syncing);
        QCOMPARE(result.text, text);
        QCOMPARE(result.icon, icon);
        QCOMPARE(row.count, 12u);
        QCOMPARE(row.countText, u"12 songs"_s);
        QVERIFY(row == original);
    };
    check(false, u"3 songs will be added"_s, u"circle-plus"_s);
    check(true, u"Queued"_s, u"clock"_s);
    check(false, u"3 songs will be added"_s, u"circle-plus"_s);

    row.state = u"converting"_s;
    row.marker = u"Converting 2 of 3"_s;
    row.markerIcon = u"convert"_s;
    check(true, u"Converting 2 of 3"_s, u"transform"_s);

    row.state = u"added"_s;
    row.marker = u"Added"_s;
    row.markerIcon = u"check"_s;
    check(true, u"Added"_s, u"circle-check"_s);

    row.state = u"missing"_s;
    row.marker = u"Missing"_s;
    row.markerIcon = u"folder-off"_s;
    check(false, u"File missing"_s, u"file-off"_s);

    row.state = u"will-be-updated"_s;
    row.marker = u"Will be updated"_s;
    row.markerIcon = u"sync"_s;
    check(false, u"Will be updated"_s, u"sync"_s);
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
    const auto failed =
        jobResultFromProperties({{"State", "failed"},
                                 {"ErrorCode", iput::dbus::ErrorPrefix + u"NoSpace"_s},
                                 {"Message", "Not enough space"}});
    QCOMPARE(failed.state, QStringLiteral("failed"));
    QCOMPARE(failed.errorCode, iput::dbus::ErrorPrefix + u"NoSpace"_s);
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
