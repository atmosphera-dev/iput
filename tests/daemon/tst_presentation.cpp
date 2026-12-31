// SPDX-License-Identifier: GPL-3.0-or-later
#include "presentation.h"
#include "device/battery.h"
#include "library/sqlite_store.h"
#include "media/cleanup.h"
#include "work.h"

#include <QDir>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>
#include <tuple>

using namespace iput::daemon;
using namespace Qt::StringLiterals;

class PresentationTest : public QObject {
    Q_OBJECT
private slots:
    void volumeFailures_data() {
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("message");
        QTest::newRow("corrupt")
            << u"DeviceVolumeCorrupt"_s
            << u"This iPod reports that its storage is damaged or not recognized, so iPut won't write to it. Nothing was changed."_s;
        QTest::newRow("wrong-format")
            << u"DeviceVolumeWrongFormat"_s
            << u"This iPod isn't formatted as FAT32, so iPut can't sync it. Nothing was changed."_s;
    }
    void volumeFailures() {
        QFETCH(QString, code);
        QFETCH(QString, message);
        const auto result = deviceFailureResult(code, iput::core::DeviceFailure::WriteFailed);
        QCOMPARE(result.code, code);
        QCOMPARE(result.message, message);
    }
    void powerOffFailureKeepsUnmountOutcome() {
        using iput::core::DeviceFailure;
        const auto result =
            deviceFailureResult(iput::core::deviceFailureKey(DeviceFailure::PowerOffFailed),
                                DeviceFailure::EjectFailed);
        QVERIFY(result.message.contains(u"unmounted"));
        QVERIFY(result.message.contains(u"power it off"));
        QCOMPARE(result.code, iput::core::deviceFailureKey(DeviceFailure::PowerOffFailed));
    }
    void sqliteDiagnosticsArePrivate() {
        const QTemporaryDir root;
        const auto path = root.filePath(u"private-records.db"_s);
        const iput::core::detail::SqliteStore store(path);
        QVERIFY(store.isOpen());
        QVERIFY(!store.exec("SELECT * FROM \"RAW-SQLITE-MARKER\""));
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(u".*private-records.db.*RAW-SQLITE-MARKER.*"_s));
        const auto key = store.error();
        QCOMPARE(key, iput::core::deviceFailureKey(iput::core::DeviceFailure::RecordsWriteFailed));
        const auto result = deviceFailureResult(key, iput::core::DeviceFailure::RecordsWriteFailed);
        QVERIFY(!result.message.contains(u"RAW-SQLITE-MARKER"));
        QVERIFY(!result.message.contains(path));
        QCOMPARE(deviceReasonText(key), result.message);
        const auto retained = key + u"; file remains in Trash: /saved/media.mp3"_s;
        QCOMPARE(deviceReasonText(retained),
                 result.message + u"; file remains in Trash: /saved/media.mp3"_s);
        QCOMPARE(deviceFailureResult(retained, iput::core::DeviceFailure::FileUnavailable).message,
                 deviceReasonText(retained));
        QCOMPARE(deviceReasonText(u"A known user reason"_s), u"A known user reason"_s);
        iput::core::ItemOutcomes outcomes;
        outcomes.skip({}, {}, {}, key);
        QCOMPARE(outcomeRows(outcomes, u"Skipped"_s).first().value(u"reason"_s).toString(),
                 result.message);
        QCOMPARE(
            presentRow({{u"reason"_s, key}}, RowSurface::Staging).value(u"reason"_s).toString(),
            result.message);
    }
    void deviceFailures() {
        using namespace iput::core;
        for (int i = int(DeviceFailure::DatabaseMissing);
             i <= int(DeviceFailure::VolumeWrongFormat); ++i) {
            const auto reason = DeviceFailure(i);
            const auto key = deviceFailureKey(reason);
            QCOMPARE(deviceFailureFromKey(key), std::optional(reason));
            const auto result = deviceFailureResult(key, DeviceFailure::WriteFailed);
            QCOMPARE(result.code, key);
            QCOMPARE(result.message, deviceReason(reason));
            QVERIFY(!result.message.isEmpty());
        }
        QVERIFY(!deviceFailureFromKey(u"RAW-LIBRARY-MARKER"));
        QVERIFY(isBlockingProblem(deviceFailureKey(DeviceFailure::IdentityUnavailable)));
        QCOMPARE(deviceErrnoFailure(EACCES, DeviceFailure::WriteFailed),
                 DeviceFailure::PermissionDenied);
        QCOMPARE(deviceErrnoFailure(EPERM, DeviceFailure::WriteFailed),
                 DeviceFailure::PermissionDenied);
        QCOMPARE(deviceErrnoFailure(EROFS, DeviceFailure::WriteFailed),
                 DeviceFailure::PermissionDenied);
        QCOMPARE(deviceErrnoFailure(ENODEV, DeviceFailure::WriteFailed),
                 DeviceFailure::MountNotReady);
        QCOMPARE(deviceErrnoFailure(EIO, DeviceFailure::WriteFailed), DeviceFailure::WriteFailed);
        const auto fallback = deviceFailureResult(
            u"RAW-LIBRARY-MARKER"_s, DeviceFailure::DatabaseUnreadable, u"/private/path"_s);
        QVERIFY(!fallback.message.contains(u"RAW-LIBRARY-MARKER"));
        QVERIFY(!fallback.message.contains(u"/private/path"));
        QCOMPARE(
            deviceReason(DeviceFailure::DatabaseMissing),
            u"This iPod's music database wasn't found. Your music isn't affected; eject and reconnect, or restore from a backup."_s);
    }
    void skippedFiles() {
        QCOMPARE(skippedFilesText(1), u"1 file skipped"_s);
        QCOMPARE(skippedFilesText(7), u"7 files skipped"_s);
    }
    void size() {
        QCOMPARE(formatSize(0), u"0 B"_s);
        QCOMPARE(formatSize(999), u"999 B"_s);
        QCOMPARE(formatSize(1000), u"1 KB"_s);
        QCOMPARE(formatSize(999999), u"1 MB"_s);
        QCOMPARE(formatSize(34600000), u"34.6 MB"_s);
        QCOMPARE(formatSize(476700000000ULL), u"476.7 GB"_s);
    }

    void duration() {
        QCOMPARE(formatDuration(0), u"0:00"_s);
        QCOMPARE(formatDuration(203999), u"3:23"_s);
        QCOMPARE(formatDuration(3599999), u"59:59"_s);
        QCOMPARE(formatDuration(3661000), u"1:01:01"_s);
    }

    void status() {
        QCOMPARE(deviceStatus(u"ready"_s, 0, 0), u"Ready"_s);
        QCOMPARE(deviceStatus(u"connected"_s, 0, 0), u"Connected"_s);
        QCOMPARE(deviceStatus(u"syncing"_s, 12, 40), u"Syncing 12 of 40..."_s);
        QCOMPARE(deviceStatus(u"syncing"_s, 55, 40), u"Syncing 40 of 40..."_s);
        QCOMPARE(deviceStatus(u"syncing"_s, 0, 0), u"Syncing..."_s);
        QCOMPARE(deviceStatus(u"syncing"_s, 1, 3, true), u"Syncing 1 of 3"_s);
        QCOMPARE(deviceStatus(u"syncing"_s, 0, 0, true), u"Syncing"_s);
        QCOMPARE(deviceStatus(u"disconnected"_s, 0, 0),
                 u"Not connected - changes will sync next time"_s);
        QCOMPARE(deviceStatus(u"disconnected"_s, 0, 0, true), u"Not connected"_s);
        QCOMPARE(deviceStatus(u"safe-to-unplug"_s, 0, 0), u"Safe to unplug"_s);
        QCOMPARE(deviceStatus(u"ejecting"_s, 0, 0), u"Ejecting..."_s);
        QCOMPARE(deviceStatus(u"first-connect"_s, 0, 0), u"Backing up..."_s);
        QCOMPARE(deviceStatus(u"problem"_s, 0, 0), u"This iPod needs attention"_s);
        QVERIFY(deviceStatus({}, 0, 0).isEmpty());
    }

    void batteryPresentation() {
        using iput::core::BatteryState;
        QCOMPARE(batteryText({82, BatteryState::Charging}), u"82%"_s);
        QCOMPARE(batteryText({100, BatteryState::Charged}), u"100%"_s);
        QCOMPARE(batteryDetail({82, BatteryState::Charging}), u"Charging (82%)"_s);
        QCOMPARE(batteryDetail({100, BatteryState::Charged}), u"Charged (100%)"_s);
        QCOMPARE(batteryDetail({82, BatteryState::Discharging}), u"Battery 82%"_s);
        QCOMPARE(batteryDetail({0, BatteryState::Unknown}), u"Battery 0%"_s);
        QVERIFY(batteryText({}).isEmpty());
        QVERIFY(batteryDetail({}).isEmpty());
        QVERIFY(batteryIconName({}).isEmpty());
        QCOMPARE(batteryIconName({100, BatteryState::Charging}), u"battery-charging"_s);
        // Charging without a capacity reading.
        const iput::core::BatteryReading charging{-1, BatteryState::Charging};
        QVERIFY(batteryText(charging).isEmpty());
        QCOMPARE(batteryDetail(charging), u"Charging"_s);
        QCOMPARE(batteryIconName(charging), u"battery-charging"_s);
        QCOMPARE(batteryProperties(charging).value(u"BatteryPercent"_s), -1);
        QCOMPARE(batteryProperties(charging).value(u"BatteryState"_s), u"charging"_s);
        QVERIFY(batteryDetail({-1, BatteryState::Discharging}).isEmpty());
        for (const auto &[threshold, below, at] : {std::tuple{10, u"battery"_s, u"battery-1"_s},
                                                   {30, u"battery-1"_s, u"battery-2"_s},
                                                   {55, u"battery-2"_s, u"battery-3"_s},
                                                   {80, u"battery-3"_s, u"battery-4"_s}}) {
            QCOMPARE(batteryIconName({threshold - 1, BatteryState::Discharging}), below);
            QCOMPARE(batteryIconName({threshold, BatteryState::Discharging}), at);
        }
        QCOMPARE(batteryProperties({}).value(u"BatteryPercent"_s), -1);
        QCOMPARE(batteryProperties({}).value(u"BatteryState"_s), u"unknown"_s);
        QCOMPARE(batteryProperties({100, BatteryState::Charged}).value(u"BatteryState"_s),
                 u"charged"_s);
        QCOMPARE(batteryProperties({82, BatteryState::Discharging}).value(u"BatteryState"_s),
                 u"discharging"_s);
    }

    void polishLabels() {
        using iput::core::InfoIssue;
        QCOMPARE(needsInfoLabel({}), QString());
        QCOMPARE(needsInfoLabel({InfoIssue::Cover}), u"Missing cover"_s);
        QCOMPARE(needsInfoLabel({InfoIssue::Title}), u"Missing title"_s);
        QCOMPARE(needsInfoLabel({InfoIssue::Artist}), u"Missing artist"_s);
        QCOMPARE(needsInfoLabel({InfoIssue::SuspiciousArtist}), u"Check artist"_s);
        QCOMPARE(needsInfoLabel({InfoIssue::Artist, InfoIssue::Cover}), u"Needs info"_s);
        QCOMPARE(stagingTitle({}, u"Music Videos/Artist/VID.0427.mp4"_s), u"VID.0427"_s);
        QCOMPARE(stagingTitle(u"Real title"_s, u"unused.mp3"_s), u"Real title"_s);
        QCOMPARE(storageHeadline(4000000000ULL, 4300000000ULL), u"4 GB free of 4.3 GB"_s);
        QCOMPARE(storageHeadline(0, 4300000000ULL), u"0 B free of 4.3 GB"_s);
        QVERIFY(storageHeadline(0, 0).isEmpty());
        QCOMPARE(fixAllLabel(6), u"Fix All Metadata (6)"_s);
        QCOMPARE(fixAllLabel(0), u"Fix All Metadata"_s);
        QCOMPARE(categoryCleanUpLabel(u"music-videos"_s, 3), u"Fix Music Videos Metadata (3)"_s);
        QCOMPARE(categoryCleanUpLabel(u"songs"_s, 1), u"Fix Songs Metadata (1)"_s);
        QCOMPARE(categoryCleanUpLabel(u"artists"_s, 2), u"Fix Artists Metadata (2)"_s);
        QCOMPARE(categoryCleanUpLabel(u"albums"_s, 2), u"Fix Albums Metadata (2)"_s);
        QVERIFY(categoryCleanUpLabel(u"songs"_s, 0).isEmpty());
        QVERIFY(categoryCleanUpLabel(u"playlists"_s, 3).isEmpty());
        QCOMPARE(appearanceLabels().value(u"body"_s), u"Device color"_s);
        QCOMPARE(appearanceLabels().value(u"wheel"_s), u"Click wheel color"_s);
        QCOMPARE(appearanceLabels().value(u"accent"_s), u"Use color from"_s);
        QCOMPARE(appearanceLabels().value(u"credit"_s),
                 u"Hardware colors referenced from eoe.works"_s);
    }

    void groupedCategoryCount() {
        const QVariantMap first{{u"needsInfoMemberIds"_s, QStringList{u"a"_s, u"b"_s}}};
        const QVariantMap second{{u"needsInfoMemberIds"_s, QStringList{u"b"_s, u"c"_s}}};
        const auto page = presentStagingRows({first, second}, u"albums"_s);
        for (const auto &row : page) {
            QCOMPARE(row.value(u"needsInfoCount"_s).toUInt(), 3u);
            QCOMPARE(row.value(u"categoryCleanUpLabel"_s).toString(), u"Fix Albums Metadata (3)"_s);
            QVERIFY(!row.contains(u"needsInfoMemberIds"_s));
        }
    }

    void editorAndUndo() {
        const auto video = presentRow({{u"kind"_s, u"music-video"_s}, {u"canEdit"_s, true}});
        QCOMPARE(video.value(u"editDialogTitle"_s), u"Edit music video"_s);
        QVERIFY(!video.value(u"showTrackNumber"_s).toBool());
        QCOMPARE(video.value(u"emptyCoverLabel"_s), u"No cover yet"_s);
        QCOMPARE(video.value(u"chooseCoverLabel"_s), u"Choose cover..."_s);
        const auto song = presentRow({{u"kind"_s, u"song"_s}, {u"canEdit"_s, true}});
        QCOMPARE(song.value(u"editDialogTitle"_s), u"Edit song"_s);
        QVERIFY(song.value(u"showTrackNumber"_s).toBool());
        QCOMPARE(song.value(u"unsetTrackLabel"_s), u"Not set"_s);
        const QVariantMap pending{{u"state"_s, u"will-be-removed"_s}, {u"undoToken"_s, u"a"_s}};
        QVERIFY(presentRow(pending).value(u"canUndo"_s).toBool());
        QCOMPARE(presentRow(pending).value(u"undoLabel"_s), u"Undo"_s);
        QVERIFY(!presentRow({{u"state"_s, u"will-be-removed"_s}}).value(u"canUndo"_s).toBool());
        QVERIFY(!presentRow({{u"state"_s, u"none"_s}, {u"undoToken"_s, u"a"_s}})
                     .contains(u"undoToken"_s));
    }

    void plan() {
        QVERIFY(planSummary(0, 0, 0, 0, 0, 0, false).isEmpty());
        QCOMPARE(planSummary(3, 0, 0, 1, 0, 0, false), u"3 will be added, 1 is converting"_s);
        QCOMPARE(planSummary(1, 0, 0, 1, 1, 1, false),
                 u"1 added, 1 copying, 1 will be added, 1 is converting"_s);
        QCOMPARE(planSummary(0, 1, 2, 2, 0, 0, false),
                 u"1 will be updated, 2 will be removed, 2 are converting"_s);
        QCOMPARE(planSummary(1, 0, 0, 0, 0, 0, true), u"Changes wait for the next sync"_s);
        QCOMPARE(planSummary(1, 0, 1, 0, 0, 0, true), u"1 will be added, 1 will be removed"_s);
        QCOMPARE(planSummary(0, 0, 1, 0, 0, 0, true), u"1 will be removed"_s);
        QCOMPARE(planSummary(3, 0, 1, 1, 0, 0, true),
                 u"3 will be added, 1 will be removed, 1 is converting"_s);
        QCOMPARE(planSummary(1, 0, 0, 1, 1, 1, false, 0.33),
                 u"1 added, 1 copying, 1 will be added, 1 is converting (33%)"_s);
    }

    void accent() {
        QCOMPARE(accentColor(u"#79C6EE"_s, u"#F7F9FB"_s, u"body"_s), u"#79C6EE"_s);
        QCOMPARE(accentColor(u"#79C6EE"_s, u"#F7F9FB"_s, u"wheel"_s), u"#F7F9FB"_s);
        QCOMPARE(accentColor(u"#79C6EE"_s, {}, {}), u"#79C6EE"_s);
        QCOMPARE(secondaryAccentColor(u"#79C6EE"_s, u"#F7F9FB"_s, u"body"_s), u"#F7F9FB"_s);
        QCOMPARE(secondaryAccentColor(u"#79C6EE"_s, u"#F7F9FB"_s, u"wheel"_s), u"#79C6EE"_s);
        QCOMPARE(secondaryAccentColor(u"#79C6EE"_s, {}, {}), QString{});
    }

    void contrast() {
        QVERIFY(useLightAccentText(u"#000000"_s));
        QVERIFY(useLightAccentText(u"#757575"_s));
        QVERIFY(!useLightAccentText(u"#767676"_s));
        QVERIFY(!useLightAccentText(u"#79C6EE"_s));
        QVERIFY(!useLightAccentText(u"#FFFFFF"_s));
        QVERIFY(!useLightAccentText(u"broken"_s));
    }

    void rowActions_data() {
        QTest::addColumn<QString>("state");
        QTest::addColumn<bool>("add");
        QTest::addColumn<bool>("remove");
        QTest::addColumn<bool>("save");
        QTest::newRow("ordinary") << u"none"_s << true << true << false;
        QTest::newRow("already-on-device") << u"on-device"_s << false << false << false;
        QTest::newRow("offline") << u"offline"_s << false << false << false;
        QTest::newRow("device-only") << u"not-in-library"_s << false << true << true;
        QTest::newRow("removed") << u"will-be-removed"_s << false << false << false;
        QTest::newRow("queued") << u"will-be-added"_s << false << true << false;
        QTest::newRow("converting") << u"converting"_s << false << false << false;
        QTest::newRow("copying") << u"copying"_s << false << true << false;
        QTest::newRow("added") << u"added"_s << false << true << false;
        QTest::newRow("unspecified") << QString() << false << false << false;
    }

    void rowActions() {
        QFETCH(QString, state);
        QFETCH(bool, add);
        QFETCH(bool, remove);
        QFETCH(bool, save);
        const auto display = presentRow({{u"state"_s, state}});
        QCOMPARE(display.value(u"add"_s).toBool(), add);
        QCOMPARE(display.value(u"remove"_s).toBool(), remove);
        QCOMPARE(display.value(u"save"_s).toBool(), save);
    }

    void rowPresentation() {
        const auto playlistMarker = [](uint songs) {
            return presentRow({{u"state"_s, u"will-be-added"_s}, {u"pendingAdds"_s, songs}})
                .value(u"marker"_s)
                .toString();
        };
        QCOMPARE(playlistMarker(0), u"Will be added"_s);
        QCOMPARE(playlistMarker(1), u"1 song will be added"_s);
        QCOMPARE(playlistMarker(2), u"2 songs will be added"_s);
        const auto video = presentRow({{u"kind"_s, u"music-video"_s},
                                       {u"sizeBytes"_s, 34600000ULL},
                                       {u"durationMs"_s, 203000ULL}});
        QCOMPARE(video.value(u"sizeText"_s).toString(), u"34.6 MB"_s);
        QCOMPARE(video.value(u"durationText"_s).toString(), u"3:23"_s);
        QVERIFY(video.value(u"marker"_s).toString().isEmpty());
        const auto album = presentRow({{u"state"_s, u"converting"_s},
                                       {u"count"_s, 15u},
                                       {u"itemsDone"_s, 5u},
                                       {u"itemsTotal"_s, 15u}});
        QCOMPARE(album.value(u"countText"_s).toString(), u"15 songs"_s);
        QCOMPARE(album.value(u"marker"_s).toString(), u"Converting 5 of 15"_s);
        const auto member =
            presentRow({{u"state"_s, u"on-device"_s}, {u"deviceName"_s, u"Blue iPod"_s}});
        QCOMPARE(member.value(u"marker"_s).toString(), u"On Blue iPod"_s);
    }

    void libraryRowSizes() {
        const QList<QVariantMap> raw{{{u"title"_s, u"Shadow of the Moon"_s},
                                      {u"state"_s, u"on-device"_s},
                                      {u"deviceName"_s, u"Blue iPod"_s},
                                      {u"sizeBytes"_s, 8000000ULL}},
                                     {{u"state"_s, u"none"_s}, {u"sizeBytes"_s, 8000000ULL}},
                                     {{u"state"_s, u"none"_s}}};
        const auto library = presentRows(raw, RowSurface::Library);
        QCOMPARE(library.at(0).value(u"marker"_s).toString(), u"On iPod"_s);
        QCOMPARE(library.at(0).value(u"sizeText"_s).toString(), u"8 MB"_s);
        QVERIFY(library.at(0).value(u"showSize"_s).toBool());
        QVERIFY(library.at(1).value(u"showSize"_s).toBool());
        QVERIFY(!library.at(2).value(u"showSize"_s).toBool());

        const auto staging = presentRows(raw, RowSurface::Staging);
        QCOMPARE(staging.at(0).value(u"sizeText"_s).toString(), u"8 MB"_s);
        QVERIFY(!staging.at(0).value(u"showSize"_s).toBool());
        QVERIFY(staging.at(1).value(u"showSize"_s).toBool());
        QVERIFY(!staging.at(2).value(u"showSize"_s).toBool());
    }

    void listSummary() {
        QVERIFY(itemSummary(u"playlists"_s, {}).isEmpty());
        QCOMPARE(itemSummary(u"playlists"_s, {QVariantMap{}}), u"1 playlist"_s);
        QCOMPARE(itemSummary(u"albums"_s, {QVariantMap{}, QVariantMap{}}), u"2 albums"_s);
        QCOMPARE(itemSummary(u"members"_s, {QVariantMap{}, QVariantMap{}}), u"2 items"_s);
        QCOMPARE(itemSummary(u"music-videos"_s, {QVariantMap{{u"artist"_s, u"Artist"_s}}}),
                 u"1 music video by 1 artist"_s);
        const QVariantMap video{{u"artist"_s, u"Artist"_s}};
        QCOMPARE(itemSummary(u"music-videos"_s, {video, video}), u"2 music videos by 1 artist"_s);
    }

    void discoveryAndBackupText() {
        QCOMPARE(discoveryState(true), u"ok"_s);
        QVERIFY(discoveryText(true).isEmpty());
        QCOMPARE(discoveryState(false), u"udisks-unavailable"_s);
        QVERIFY(discoveryText(false).contains(u"UDisks2"_s));
        QCOMPARE(lastSyncText(0), u"never"_s);
        QCOMPARE(backupText(u"backup-id"_s, 0, true, 1000),
                 u"backup-id: initial backup, never (1 KB)"_s);
    }

    void folders() {
        const auto path = QDir::homePath() + u"/Music"_s;
        const auto online = QVariantMap{{u"id"_s, path},
                                        {u"title"_s, path},
                                        {u"kind"_s, u"folder"_s},
                                        {u"available"_s, true},
                                        {u"count"_s, 1u}};
        auto offline = online;
        offline.insert(u"available"_s, false);
        offline.insert(u"reason"_s, u"Offline - the NAS is turned off"_s);
        const auto rendered =
            presentRows({online, offline}, RowSurface::Library,
                        {QJsonObject{{u"path"_s, path}, {u"videoKind"_s, u"movies"_s}}});
        QCOMPARE(rendered.at(0).value(u"title"_s).toString(), u"Music"_s);
        QCOMPARE(rendered.at(0).value(u"path"_s).toString(), path);
        QCOMPARE(rendered.at(0).value(u"displayPath"_s).toString(), u"~/Music"_s);
        QCOMPARE(rendered.at(0).value(u"openLabel"_s).toString(), u"Open folder"_s);
        QCOMPARE(folderDisplayPath(QDir::homePath() + u"-other/Music"_s),
                 QDir::homePath() + u"-other/Music"_s);
        QCOMPARE(folderDisplayPath(QDir::homePath()), u"~"_s);
        QCOMPARE(rendered.at(0).value(u"videoKind"_s).toString(), u"movies"_s);
        QCOMPARE(rendered.at(0).value(u"detail"_s).toString(), u"1 item"_s);
        QCOMPARE(rendered.at(1).value(u"detail"_s).toString(),
                 u"Offline - the NAS is turned off"_s);
    }

    void library() {
        QCOMPARE(librarySummary(0), u"0 folders"_s);
        QCOMPARE(librarySummary(1), u"1 folder"_s);
        QCOMPARE(librarySummary(2), u"2 folders"_s);
    }

    void addButtonText() { QCOMPARE(addText(u"Blue iPod"_s), u"Add to Blue iPod"_s); }

    void jobProgress() {
        QCOMPARE(progressText({{u"State"_s, u"queued"_s}}), u"queued"_s);
        const QVariantMap job{{u"State"_s, u"running"_s},    {u"Progress"_s, 0.75},
                              {u"CurrentItem"_s, u"Song"_s}, {u"ItemsDone"_s, 3u},
                              {u"ItemsTotal"_s, 4u},         {u"BytesDone"_s, 6ULL},
                              {u"BytesTotal"_s, 8ULL}};
        QCOMPARE(progressText(job), u"running 75% - Song (3/4 items) (6 B/8 B)"_s);
    }

    void backgroundStatus() {
        using enum BackgroundPhase;
        QCOMPARE(formatBackgroundProgress(initialBackgroundProgress(Operation::Prepare)),
                 u"Mounting iPod..."_s);
        QCOMPARE(formatBackgroundProgress(initialBackgroundProgress(Operation::Refresh), true),
                 u"Checking staging files"_s);
        QCOMPARE(formatBackgroundProgress(initialBackgroundProgress(Operation::Backup)),
                 u"Listing backup files"_s);
        const auto copy =
            backupJobProgress({u"copy"_s, 120, 341, 4200000000ULL, 14600000000ULL, {}});
        const auto status = formatBackgroundProgress(copy);
        QCOMPARE(status, u"Backing up iPod (120 of 341) (4.2 GB of 14.6 GB)"_s);
        QCOMPARE(formatBackgroundProgress(copy, true), status);
        QCOMPARE(formatJobProgress(copy), status + u" -- do not unplug"_s);
        QCOMPARE(formatJobProgress(backupJobProgress({u"verify"_s, 120, 341})),
                 u"Verifying backup (120 of 341)..."_s);
        QCOMPARE(deviceStatus(u"first-connect"_s, 120, 341, false, status), status);
        QCOMPARE(formatBackgroundProgress(backupJobProgress({u"verify"_s, 120, 341})),
                 u"Verifying backup (120 of 341)..."_s);
        QCOMPARE(formatBackgroundProgress(stagingJobProgress({42, 337, u"clip.m4v"_s})),
                 u"Checking staging files: clip.m4v (42 of 337)..."_s);
        QVERIFY(formatBackgroundProgress({}).isEmpty());
        QCOMPARE(formatBackgroundProgress(initialBackgroundProgress(Operation::CleanUp)),
                 u"Fixing metadata"_s);
        for (const auto operation :
             {Operation::Edit, Operation::SavePlaylist, Operation::RenameIpod})
            QCOMPARE(formatBackgroundProgress(initialBackgroundProgress(operation)),
                     u"Saving changes"_s);
        QCOMPARE(formatBackgroundProgress(initialBackgroundProgress(Operation::Save)),
                 u"Saving to library"_s);
        QCOMPARE(formatBackgroundProgress(
                     {.current = u"song.mp3"_s, .done = 3, .total = 12, .phase = FixMetadata}),
                 u"Fixing metadata (3 of 12): song.mp3"_s);
    }

    void separateUnplugWarning() {
        for (const auto kind :
             {u"backup"_s, u"prepare"_s, u"sync"_s, u"restore"_s, u"rename-ipod"_s}) {
            QCOMPARE(unplugWarning(kind, true), u"Do not unplug"_s);
            // A disconnected or ejected iPod can't be harmed by unplugging it.
            QVERIFY(unplugWarning(kind, false).isEmpty());
        }
        for (const auto &kind : {u"scan"_s, QString()}) {
            QVERIFY(unplugWarning(kind, true).isEmpty());
            QVERIFY(unplugWarning(kind, false).isEmpty());
        }
    }

    void undo() {
        QCOMPARE(undoText(u"Song"_s, u"Blue iPod"_s),
                 u"\"Song\" moved to Trash. It comes off Blue iPod at the next sync."_s);
    }
};

QTEST_APPLESS_MAIN(PresentationTest)
#include "tst_presentation.moc"
