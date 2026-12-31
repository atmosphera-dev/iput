// SPDX-License-Identifier: GPL-3.0-or-later
#include "fixture.h"
#include "clock.h"
#include "fake_device_adaptor.h"
#include "fake_root_adaptor.h"
#include "device/battery.h"
#include "iput-dbus-contract.h"
#include "media/probe_cache.h"
#include "media/tag_writer.h"
#include "first-sync.h"
#include "presentation.h"
#include "staging/media_kind.h"
#include "staging/staging_path.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDBusVirtualObject>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;
using namespace iput::daemon;
using namespace iput::core;

namespace {
constexpr auto BlueGuid = "000A270021000001";
constexpr auto TestGuid = "000A270021000002";
constexpr auto WizardGuid = "000A270021397D25";
const auto music = QDir::home().filePath(u"Music"_s);
const auto nas = u"/mnt/NAS/Video/Music videos"_s;
const Result notSimulated{u"Failed"_s, u"not simulated"_s};

QString fakePlaylistRevision(const LibraryPlaylist &list) {
    QJsonArray entries;
    for (const auto &entry : list.content.entries) {
        QJsonObject value{{u"path"_s, entry.localPath},
                          {u"spelling"_s, entry.spelling},
                          {u"line"_s, qint64(entry.line)}};
        if (entry.hint) {
            value.insert(u"title"_s, entry.hint->title);
            value.insert(u"seconds"_s,
                         entry.hint->seconds ? QJsonValue(*entry.hint->seconds) : QJsonValue{});
        }
        entries.append(value);
    }
    const auto bytes = QJsonDocument(QJsonObject{{u"path"_s, list.path}, {u"entries"_s, entries}})
                           .toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

class RemovalProbe final : public QDBusVirtualObject {
public:
    RemovalProbe(const QString &order, JobObject *job, std::function<void()> remove)
        : QDBusVirtualObject(job), m_order(order), m_job(job), m_remove(std::move(remove)) {}

    QString introspect(const QString &) const override { return {}; }

    bool handleMessage(const QDBusMessage &request, const QDBusConnection &bus) override {
        if (request.interface() == u"org.freedesktop.DBus.Properties" &&
            request.member() == u"GetAll") {
            auto running = m_job->interfaces().value(QString::fromLatin1(iput::dbus::JobInterface));
            running.insert(u"ProgressText"_s, u"Waiting for removal"_s);
            if (m_order != u"after") {
                if (m_order == u"finished") {
                    auto finished = QDBusMessage::createSignal(
                        request.path(), QString::fromLatin1(iput::dbus::JobInterface),
                        u"Finished"_s);
                    finished << u"cancelled"_s << u"Cancelled"_s << u"Finished before removal"_s;
                    bus.send(finished);
                }
                m_remove();
            }
            // In the before/finished modes this is a successful but stale reply.
            return bus.send(request.createReply(QVariant::fromValue(running)));
        }
        if (m_order == u"after" && request.interface() == iput::dbus::JobRemovalProbe &&
            request.member() == u"Remove") {
            m_remove();
            return bus.send(request.createReply(QVariant::fromValue(true)));
        }
        return false;
    }

private:
    QString m_order;
    JobObject *m_job;
    std::function<void()> m_remove;
};

struct VideoSample {
    const char *title, *artist, *art, *state;
    uint seconds, bytes;
};

constexpr VideoSample previewVideos[] = {
    {"Renaissance Faire", "Blackmore's Night", "t1", "none", 203, 34600000},
    {"Shadow of the Moon", "Blackmore's Night", "t2", "will-be-added", 315, 42500000},
    {"Atemlos durch die Nacht", "Helene Fischer", "t4", "will-be-added", 218, 35900000},
    {"Herzbeben", "Helene Fischer", "t5", "will-be-added", 228, 37300000},
    {"Трасса Е95", "Алиса", "t6", "converting", 260, 39900000},
    {"Небо славян", "Алиса", "t7", "not-in-library", 302, 49000000},
    {"Under a Violet Moon", "Blackmore's Night", "t3", "none", 262, 43100000},
};

QString mockArt(const QString &name) {
    return QDir(IPUT_MOCK_ART).filePath(name + u".svg"_s);
}

QString json(const QJsonObject &object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

Result updateFixtureSettings(QJsonObject &settings, uint &revision, const QString &expected,
                             const QString &patch, bool (*valid)(const QJsonObject &),
                             QJsonObject (*normalize)(QJsonObject) = nullptr) {
    if (expected != QString::number(revision))
        return {u"Conflict"_s, u"Settings revision changed"_s};
    const auto document = QJsonDocument::fromJson(patch.toUtf8());
    if (!document.isObject())
        return {u"InvalidArgument"_s, u"Expected a JSON merge patch object"_s};
    auto next = mergePatch(settings, document.object()).toObject();
    if (!valid(next))
        return {u"InvalidArgument"_s, u"Invalid setting"_s};
    if (normalize)
        next = normalize(std::move(next));
    if (next != settings) {
        settings = next;
        ++revision;
    }
    return {};
}

QStringList rowIds(const Rows &rows, const QString &state) {
    QStringList ids;
    for (const auto &row : rows) {
        if (row.value(u"state"_s) == state)
            ids.append(row.value(u"id"_s).toString());
    }
    return ids;
}

uint filesFixtureFixCount(const Rows &rows) {
    uint count = 0;
    for (const auto &row : rows)
        count += row.value(u"kind"_s) == u"directory"_s ? row.value(u"needsFixCount"_s).toUInt()
                                                        : uint(row.value(u"needsFix"_s).toBool());
    return count;
}

TrackTags tagsFrom(const QVariantMap &row) {
    TrackTags tags;
    tags.title = row.value(u"title"_s).toString();
    tags.album = row.value(u"album"_s).toString();
    tags.artists = singleCredit(row.value(u"artist"_s).toString());
    tags.albumArtists = singleCredit(row.value(u"albumArtist"_s).toString());
    tags.trackNumber = row.value(u"trackNumber"_s).toInt();
    tags.discNumber = row.value(u"discNumber"_s).toInt();
    tags.kind = row.value(u"kind"_s) == u"music-video"_s ? MediaKind::MusicVideo : MediaKind::Music;
    return tags;
}

bool stagedMedia(const QVariantMap &row) {
    return row.value(u"state"_s) != u"converting"_s &&
           row.value(u"state"_s) != u"will-be-removed"_s;
}

CleanupProposal assessTrack(const QVariantMap &row, const ArtistAliases &aliases,
                            bool useFilename = false) {
    // Fixture artwork is SVG. Represent its presence without pretending to transcode it.
    const auto cover = row.value(u"artwork"_s).toString().isEmpty()
                           ? QByteArray()
                           : QByteArray::fromHex("ffd8ffffd9");
    return DeterministicCleanup().propose(
        {tagsFrom(row), useFilename ? row.value(u"id"_s).toString() : QString(), aliases, cover});
}

bool mounted(DeviceState state) {
    return state == DeviceState::Ready || state == DeviceState::Syncing ||
           state == DeviceState::Ejecting;
}
} // namespace

Rows seedFixturePlays(Rows tracks, bool none, qint64 addedAt) {
    const auto today = QDate::currentDate();
    const auto timestamp = [&today](int days) {
        return today.addDays(-days).startOfDay().toSecsSinceEpoch();
    };
    const QMap<QString, uint> counts{{u"Shadow of the Moon"_s, 42}, {u"Renaissance Faire"_s, 27},
                                     {u"Under a Violet Moon"_s, 1}, {u"Herzbeben"_s, 9},
                                     {u"Трасса Е95"_s, 9},          {u"Небо славян"_s, 10},
                                     {u"Город золотой"_s, 31},      {u"Я хочу быть с тобой"_s, 3}};
    for (qsizetype i = 0; i < tracks.size(); ++i) {
        auto &row = tracks[i];
        uint plays = 0;
        if (!none) {
            const auto title = row.value(u"title"_s).toString();
            for (auto count = counts.cbegin(); count != counts.cend(); ++count)
                if (title.contains(count.key()))
                    plays = count.value();
        }
        row.insert(u"plays"_s, plays);
        row.insert(u"lastPlayed"_s, plays ? timestamp(int(i % 9)) : 0LL);
        row.insert(u"added"_s, addedAt ? addedAt : timestamp(int((tracks.size() - i) % 28)));
    }
    return tracks;
}

namespace {
Rows fixtureFileView(Rows rows, const QString &view, const QVariantMap &query) {
    // These fixtures already describe a directory level. Use the production
    // order, then its members path for row finalization and paging.
    const auto sort = query.value(u"sort"_s).toString();
    sortItemRows(rows, view, sort, true);
    QVariantMap page;
    for (const auto &key : {u"offset"_s, u"limit"_s})
        if (query.contains(key))
            page.insert(key, query.value(key));
    return presentPlayRows(presentRows(itemView(rows, {}, {}, u"members"_s, page, true),
                                       RowSurface::Library),
                           sort, QDateTime::currentDateTime());
}
} // namespace

static bool wizardFixture(const QString &state) {
    return state == u"wizard"_s || state == u"wizard-checking"_s || state == u"scanning-library"_s;
}

static QString fixtureGuid(bool blue, const QString &state) {
    const bool wizard = wizardFixture(state);
    return QString::fromLatin1(wizard ? WizardGuid : blue ? BlueGuid : TestGuid);
}

std::optional<BatteryReading> parseBatteryOption(const QString &value) {
    if (value == u"unknown"_s)
        return BatteryReading{};
    if (value == u"charging"_s)
        return BatteryReading{-1, BatteryState::Charging};
    const auto reading = parsePowerSupplyValues(value.toLatin1(), "Discharging");
    if (reading.percent < 0)
        return std::nullopt;
    return reading;
}

FakeDevice::FakeDevice(FakeService *service, const QDBusConnection &bus, bool blue,
                       const QString &state)
    : BusObject(bus, QString::fromLatin1(iput::dbus::Devices) + fixtureGuid(blue, state),
                QString::fromLatin1(iput::dbus::DeviceInterface), service),
      m_service(service) {
    new FakeDeviceAdaptor(this);
    const auto guid = fixtureGuid(blue, state);
    m_firstImportPending = blue && state.startsWith(u"first-import"_s);
    if (m_firstImportPending && state.endsWith(u"-off"))
        m_backupPolicy = u"off"_s;
    const bool wizard = wizardFixture(state);
    m_settings = {{u"setupCompleted"_s, !wizard},
                  {u"setupStep"_s, state == u"scanning-library"_s ? 1 : 0},
                  {u"bodyColor"_s, blue ? u"#79C6EE"_s : u"#26272B"_s},
                  {u"wheelColor"_s, blue ? u"#F7F9FB"_s : u"#141517"_s},
                  {u"accent"_s, u"body"_s},
                  {u"plugAction"_s, u"open"_s},
                  {u"videoFraming"_s, u"fill"_s},
                  {u"audioFormat"_s, u"aac"_s}};
    if (!wizard)
        m_settings.insert(u"name"_s, blue ? u"Blue iPod"_s : u"Test iPod"_s);
    publish(
        {{u"Guid"_s, guid},
         {u"ModelNumber"_s, u"MC297"_s},
         {u"ModelName"_s, u"iPod Classic (7th generation)"_s},
         {u"Serial"_s, u"FAKE"_s},
         {u"CapacityBytes"_s, 476700000000ULL},
         {u"FreeBytes"_s, wizard ? 462100000000ULL : 161700000000ULL},
         {u"MusicBytes"_s, wizard ? 14600000000ULL : 229000000000ULL},
         {u"VideoBytes"_s, wizard ? 0ULL : 86000000000ULL},
         {u"StagingPath"_s, u"/mock/staging/"_s + guid},
         {u"Problems"_s, QVariant::fromValue(Rows{})},
         {u"LastSync"_s, 0LL},
         {u"HasInitialBackup"_s, blue && state != u"disconnected"_s && state != u"first-sync"_s},
         {u"BackupPolicy"_s, m_backupPolicy},
         {u"FirstSyncChoice"_s, QVariantMap{}}});
    publish({{u"SetupBlockedReason"_s,
              setupFinishBlockedReason(true, state != u"wizard-checking"_s, true, false)}});
    m_failedImport = blue && state == u"failed-import"_s;
    if (m_failedImport) {
        ItemOutcomes skipped;
        skipped.skip(u"1"_s, u"/iPod_Control/Music/F00/Track1.mp3"_s, u"The Book of Love"_s,
                     u"Cannot read device media for fingerprinting"_s);
        skipped.skip(u"2"_s, u"/iPod_Control/Music/F01/Track2.m4a"_s, u"Road to Nowhere"_s,
                     u"Device media fingerprint changed"_s);
        publish({{u"Problems"_s, QVariant::fromValue(outcomeRows(skipped, u"ImportSkipped"_s))}});
    }
    if (blue && state != u"disconnected"_s) {
        m_state =
            deviceTransition(deviceTransition(m_state, DeviceEvent::Attach), DeviceEvent::Prepared);
        m_mountedIdentity = true;
    }
    if (m_firstImportPending) {
        m_settings.insert(
            u"name"_s,
            state.contains(u"-long")
                ? u"Keepsake from Christmas - all the songs and videos from our family trips together"_s
                : u"Keepsake"_s);
        publish({{u"HasInitialBackup"_s, false}, {u"BackupPolicy"_s, m_backupPolicy}});
    }
    updateSettings();
    if (blue && !wizard && !m_firstImportPending)
        seedStaging(state);
    updateDisplay();
}

void FakeDevice::seedStaging(const QString &state) {
    const QDir root(property("StagingPath").toString());
    QSet<QString> occupied;
    for (const auto &sample : previewVideos) {
        TrackTags tags;
        tags.title = QString::fromUtf8(sample.title);
        const bool incomplete = m_tracks.isEmpty();
        if (incomplete)
            tags.title += u" [Official Video]"_s;
        tags.artists = tags.albumArtists = singleCredit(QString::fromUtf8(sample.artist));
        tags.kind = MediaKind::MusicVideo;
        const auto path = m_tracks.size() == 1 ? u"Music Videos/Blackmore's Night/VID_0427.m4v"_s
                                               : stagingPathFor(tags, tags.kind, occupied);
        occupied.insert(path);
        if (m_tracks.size() == 1)
            tags.title.clear();
        if (m_tracks.size() == 2)
            tags.artists.clear();
        if (m_tracks.size() == 3)
            tags.artists = {u"@HeleneOfficial"_s};
        auto row = trackRow(path, tags, sample.bytes, sample.seconds * 1000,
                            incomplete ? QString() : mockArt(QString::fromLatin1(sample.art)));
        if (m_tracks.size() == 1)
            m_service->applyPreviewFile(row, false);
        const auto itemState = QString::fromLatin1(sample.state);
        row.insert(u"state"_s, itemState);
        row.insert(u"synced"_s, itemState == u"none"_s);
        if (itemState == u"converting"_s)
            row.insert(u"progress"_s, state == u"syncing"_s ? 0.88 : 0.64);
        m_tracks.append(row);
    }
    for (const auto &item : m_service->library().items) {
        if (item.tags.album != u"Shadow of the Moon"_s)
            continue;
        const auto path = stagingPathFor(item.tags, item.tags.kind, occupied);
        occupied.insert(path);
        auto row =
            trackRow(path, item.tags, item.sizeBytes, item.durationMs, m_service->artwork(item.id));
        if (item.tags.title == u"Shadow of the Moon"_s)
            m_service->applyPreviewFile(row, true);
        row.insert(u"libraryIds"_s, QStringList{item.id});
        row.insert(u"synced"_s, true);
        row.insert(u"state"_s, u"none"_s);
        m_tracks.append(row);
    }
    const auto addPlaylist = [&](const QString &name, std::initializer_list<int> indices,
                                 bool synced) {
        LibraryPlaylist list{root.filePath(stagingPlaylistPath(name, occupied)), {}, true, {}};
        QStringList members;
        for (const int index : indices) {
            const auto path = m_tracks.at(index).value(u"id"_s).toString();
            members.append(path);
            list.content.entries.append(PlaylistEntry{{}, root.filePath(path), {}});
        }
        if (synced)
            m_syncedPlaylists.insert(root.relativeFilePath(list.path), members);
        m_playlists.append(list);
    };
    const auto firstSong = int(std::size(previewVideos));
    addPlaylist(u"for Athena"_s, {firstSong, firstSong + 1, firstSong, 1}, false);
    addPlaylist(u"Ролевые"_s, {0, 6}, true);
    addPlaylist(u"Дорожная"_s, {6, 0}, true);
    if (state == u"disconnected"_s) {
        const auto removed = m_playlists.takeLast();
        m_removedTitle = u"Дорожная"_s;
        m_undoToken = QString::number(++m_nextUndo);
        m_savedRows.insert(m_undoToken, {{}, {removed}});
    }
}

void FakeDevice::updateSettings() {
    publish(deviceSetupProperties(m_settings, property("Guid").toString()));
    const auto name =
        m_settings.value(u"name"_s).toString(u"iPod "_s + property("Guid").toString());
    const auto body = m_settings.value(u"bodyColor"_s).toString(u"#26272B"_s);
    const auto wheel = m_settings.value(u"wheelColor"_s).toString(u"#141517"_s);
    const auto choice = m_settings.value(u"accent"_s).toString(u"body"_s);
    const auto accent = accentColor(body, wheel, choice);
    publish({{u"Name"_s, name},
             {u"BodyColor"_s, body},
             {u"WheelColor"_s, wheel},
             {u"Accent"_s, choice},
             {u"AppearanceLabels"_s, appearanceLabels()},
             {u"PlugAction"_s, m_settings.value(u"plugAction"_s).toString(u"open"_s)},
             {u"VideoFraming"_s, m_settings.value(u"videoFraming"_s).toString(u"fill"_s)},
             {u"AudioFormat"_s, m_settings.value(u"audioFormat"_s).toString(u"aac"_s)},
             {u"SyncEjectLinked"_s, syncEjectLinked(m_settings)},
             {u"SettingsRevision"_s, QString::number(m_revision)},
             {u"AccentColor"_s, accent},
             {u"SecondaryAccentColor"_s, secondaryAccentColor(body, wheel, choice)},
             {u"LightAccentText"_s, useLightAccentText(accent)},
             {u"AddText"_s, addText(name)}});
    updateDisplay();
}

void FakeDevice::updateDisplay() {
    const auto state = deviceStateName(m_state);
    const bool attached =
        m_state != DeviceState::Disconnected && m_state != DeviceState::SafeToUnplug;
    publish(batteryProperties(attached ? m_service->battery() : BatteryReading{}));
    const auto active = m_active ? m_active->path() : noObject();
    const uint done = m_active ? m_active->property("ItemsDone").toUInt() : 0;
    const uint total = m_active ? m_active->property("ItemsTotal").toUInt() : 0;
    const auto onDisk = mounted(m_state) || m_mountedIdentity;
    const auto actions = deviceActions(m_state, onDisk,
                                       {.mountedIdentity = onDisk,
                                        .backupVerified = property("HasInitialBackup").toBool(),
                                        .importComplete = onDisk,
                                        .databaseReadable = onDisk,
                                        .needsSetup = property("NeedsSetup").toBool(),
                                        .firstSyncPlan = onDisk,
                                        .waitingForFirstImport = m_firstImportPending},
                                       m_active != nullptr, m_active && m_active->canStopSync(),
                                       {.imports = property("Problems").value<Rows>()},
                                       m_state == DeviceState::Syncing);
    const auto runningKind = m_active && m_active->property("State").toString() == u"running"_s
                                 ? m_active->property("Kind").toString()
                                 : QString();
    const auto adds = rowIds(m_tracks, u"will-be-added"_s).size();
    const auto updates = rowIds(m_tracks, u"will-be-updated"_s).size();
    const auto removes = rowIds(m_tracks, u"will-be-removed"_s).size();
    const auto playlistRemoves = rowIds(stagingPlaylists(m_tracks), u"will-be-removed"_s).size();
    const auto waiting = [&](const QString &value) {
        const auto ids = rowIds(m_tracks, value);
        return uint(std::count_if(ids.cbegin(), ids.cend(), [&](const auto &id) {
            return id != m_copying && !m_added.contains(id);
        }));
    };
    const auto aliases = m_service->aliases();
    const auto needsInfo = std::count_if(m_tracks.cbegin(), m_tracks.cend(), [&](const auto &row) {
        return stagedMedia(row) && assessTrack(row, aliases).needsInfo;
    });
    publish(
        {{u"State"_s, deviceLcdState(state, runningKind == u"backup"_s)},
         {u"FirstImportChoice"_s, firstImportChoice()},
         {u"ActiveJob"_s, QVariant::fromValue(active)},
         {u"CanSync"_s, actions.canSync},
         {u"CanRenameIpod"_s, actions.canSync && !m_active},
         {u"CanSetClock"_s, actions.canSync && !m_active},
         {u"RecoveryAction"_s, actions.recoveryAction},
         {u"NeedsInfoCount"_s, uint(needsInfo)},
         {u"FixAllLabel"_s, fixAllLabel(uint(needsInfo))},
         {u"CanCleanUp"_s, std::any_of(m_tracks.cbegin(), m_tracks.cend(), stagedMedia)},
         {u"CanEject"_s, actions.canEject},
         {u"CanBackup"_s, !m_firstImportPending && !m_active &&
                              (m_state == DeviceState::Ready || m_state == DeviceState::Problem)},
         {u"CanStopSync"_s, actions.canStopSync},
         {u"StatusText"_s,
          deviceStatus(state, done, total, false, formatBackgroundProgress(m_background))},
         {u"ShortStatusText"_s,
          deviceStatus(state, done, total, true, formatBackgroundProgress(m_background, true))},
         {u"UnplugWarning"_s, unplugWarning(runningKind, attached)},
         {u"PendingAdds"_s, uint(adds)},
         {u"PendingUpdates"_s, uint(updates)},
         {u"PendingRemoves"_s, uint(removes)},
         {u"PlanSummary"_s,
          m_state == DeviceState::Syncing
              ? deviceStatus(state, done, total, true)
              : planSummary(waiting(u"will-be-added"_s), waiting(u"will-be-updated"_s),
                            uint(removes + playlistRemoves),
                            uint(rowIds(m_tracks, u"converting"_s).size()), uint(m_added.size()),
                            !m_copying.isEmpty(), !mounted(m_state))},
         {u"ConversionProgress"_s, -1.0},
         {u"UndoToken"_s, m_service->cliFixture().enabled && !m_undoToken.isEmpty()
                              ? u"different-device-token"_s
                              : m_undoToken},
         {u"MusicText"_s, formatSize(property("MusicBytes").toULongLong())},
         {u"VideoText"_s, formatSize(property("VideoBytes").toULongLong())},
         {u"FreeText"_s, formatSize(property("FreeBytes").toULongLong())},
         {u"CapacityText"_s, formatSize(property("CapacityBytes").toULongLong())},
         {u"StorageHeadline"_s, storageHeadline(property("FreeBytes").toULongLong(),
                                                property("CapacityBytes").toULongLong())},
         {u"LastSyncText"_s, lastSyncText(property("LastSync").toLongLong())},
         {u"UndoText"_s, m_removedTitle.isEmpty()
                             ? QString()
                             : undoText(m_removedTitle, property("Name").toString())}});
}

void FakeDevice::changedStaging() {
    updateDisplay();
    emit StagingChanged();
    emit LibraryTargetChanged();
}

Rows FakeDevice::stagingPlaylists(const Rows &tracks) const {
    const QDir root(property("StagingPath").toString());
    QMap<QString, QVariantMap> byPath;
    for (const auto &track : tracks) {
        if (track.value(u"state"_s) != u"will-be-removed"_s)
            byPath.insert(root.filePath(track.value(u"id"_s).toString()), track);
    }
    auto lists = m_playlists;
    QMap<QString, QString> undoTokens;
    for (auto saved = m_savedRows.cbegin(); saved != m_savedRows.cend(); ++saved) {
        for (const auto &list : saved->playlists) {
            if (m_syncedPlaylists.contains(root.relativeFilePath(list.path)) &&
                std::none_of(lists.cbegin(), lists.cend(),
                             [&](const auto &other) { return other.path == list.path; })) {
                lists.append(list);
                undoTokens.insert(root.relativeFilePath(list.path), saved.key());
            }
        }
    }
    auto rows = playlistRows(lists, byPath, root, false);
    for (auto &row : rows) {
        const auto id = row.value(u"id"_s).toString();
        row.insert(u"libraryIds"_s, m_playlistLinks.keys(id));
        const auto title = row.value(u"title"_s).toString();
        if (title == u"for Athena"_s)
            row.insert(u"artwork"_s, mockArt(u"c8"_s));
        else if (title == u"Ролевые"_s)
            row.insert(u"artwork"_s, mockArt(u"c3"_s));
        else if (title == u"Дорожная"_s)
            row.insert(u"artwork"_s, mockArt(u"c6"_s));
        const auto members = row.value(u"itemIds"_s).toStringList();
        const auto removed =
            std::none_of(m_playlists.cbegin(), m_playlists.cend(),
                         [&](const auto &list) { return root.filePath(id) == list.path; });
        const bool synced =
            m_syncedPlaylists.contains(id) && m_syncedPlaylists.value(id) == members &&
            std::all_of(members.cbegin(), members.cend(), [&](const auto &member) {
                return byPath.value(root.filePath(member)).value(u"synced"_s).toBool();
            });
        row.insert(u"synced"_s, synced);
        if (removed) {
            row.insert(u"undoToken"_s, undoTokens.value(id));
            row.remove(u"itemIds"_s);
        }
        row.insert(u"state"_s, removed                          ? u"will-be-removed"_s
                               : synced                         ? u"none"_s
                               : m_syncedPlaylists.contains(id) ? u"will-be-updated"_s
                                                                : u"will-be-added"_s);
    }
    return rows;
}

Rows FakeDevice::ListStaging(const QString &view, const QVariantMap &query) {
    return stagingView(view, query, false);
}

void FakeDevice::setPlaylistFixture(Rows tracks, QList<LibraryPlaylist> playlists) {
    m_tracks = std::move(tracks);
    m_playlists = std::move(playlists);
    changedStaging();
}

QVariantMap FakeDevice::GetPlaylist(const QString &id) {
    if (!playlistReadFailure.isEmpty()) {
        sendError({u"Failed"_s, playlistReadFailure});
        return {};
    }
    const QDir root(property("StagingPath").toString());
    for (const auto &list : std::as_const(m_playlists)) {
        if (root.relativeFilePath(list.path) != id)
            continue;
        QStringList entries;
        for (const auto &entry : list.content.entries) {
            const auto member = root.relativeFilePath(entry.localPath);
            const bool exists =
                std::any_of(m_tracks.cbegin(), m_tracks.cend(), [&](const auto &row) {
                    return row.value(u"id"_s).toString() == member;
                });
            entries.append(exists ? member : u"missing:%1"_s.arg(entries.size()));
        }
        return {{u"id"_s, id},
                {u"name"_s, QFileInfo(id).completeBaseName()},
                {u"revision"_s, fakePlaylistRevision(list)},
                {u"entries"_s, entries}};
    }
    sendError({u"NotFound"_s, u"The staged playlist no longer exists."_s});
    return {};
}

QDBusObjectPath FakeDevice::SavePlaylist(const QString &id, const QString &revision,
                                         const QString &name, const QStringList &entries) {
    playlistSaves.append(
        {{u"id"_s, id}, {u"revision"_s, revision}, {u"name"_s, name}, {u"entries"_s, entries}});
    return mutation(u"save-playlist"_s, [this, id, revision, name, entries](JobObject *) -> Result {
        if (!playlistSaveFailure.isEmpty())
            return {u"Conflict"_s, playlistSaveFailure};
        const QDir root(property("StagingPath").toString());
        const auto target = root.filePath(u"Playlists/%1.m3u8"_s.arg(name));
        LibraryPlaylist list{target, {}, true, {}};
        const LibraryPlaylist *original = nullptr;
        for (const auto &old : std::as_const(m_playlists)) {
            if (root.relativeFilePath(old.path) == id)
                original = &old;
            else if (old.path == target)
                return {u"Conflict"_s, u"A playlist with that name already exists."_s};
        }
        if (!id.isEmpty() && !original)
            return {u"NotFound"_s, u"The staged playlist no longer exists."_s};
        if (original && revision != fakePlaylistRevision(*original))
            return {u"Conflict"_s, u"The playlist changed. Your draft has not been saved."_s};
        const auto previous = original ? original->content.entries : QList<PlaylistEntry>{};
        for (const auto &entry : entries) {
            if (entry.startsWith(u"missing:"_s)) {
                const int index = entry.mid(8).toInt();
                if (index >= 0 && index < previous.size())
                    list.content.entries.append(previous.at(index));
            } else {
                list.content.entries.append(PlaylistEntry{{}, root.filePath(entry), {}});
            }
        }
        m_playlists.removeIf(
            [&](const auto &old) { return root.relativeFilePath(old.path) == id; });
        m_playlists.append(list);
        changedStaging();
        return {};
    });
}

Rows FakeDevice::stagingView(const QString &view, const QVariantMap &query, bool browse) {
    browseQueries.append(query);
    if (!validItemRequest(view, query, false, browse)) {
        sendError({u"InvalidArgument"_s, u"Unknown staging view or invalid query"_s});
        return {};
    }
    auto tracks = withSyncRows(m_tracks, m_copying, m_added);
    const auto aliases = m_service->aliases();
    for (auto &row : tracks) {
        const bool actual = stagedMedia(row);
        const auto assessment = actual ? assessTrack(row, aliases) : CleanupProposal{};
        const auto previewPath = row.value(u"previewPath"_s).toString();
        row.insert(u"title"_s, stagingTitle(row.value(u"title"_s).toString(),
                                            previewPath.isEmpty() ? row.value(u"id"_s).toString()
                                                                  : previewPath));
        row.insert(u"canCleanUp"_s, actual);
        row.insert(u"needsFix"_s, actual && !assessment.changedFields.isEmpty());
        row.insert(u"canEdit"_s, actual);
        row.insert(u"needsInfo"_s, assessment.needsInfo);
        row.insert(u"needsInfoReason"_s, assessment.needsInfoReason);
        row.insert(u"needsInfoLabel"_s, needsInfoLabel(assessment.infoIssues));
        if (row.value(u"state"_s) == u"copying"_s && m_active) {
            row.insert(u"progress"_s, 0.4);
        }
    }
    if (m_service->playFixture())
        tracks = seedFixturePlays(std::move(tracks), m_service->noPlays());
    return presentPlayRows(
        presentStagingRows(itemView(tracks, stagingPlaylists(tracks), {}, view, query), view),
        query.value(u"sort"_s).toString(), QDateTime::currentDateTime());
}

void FakeDevice::holdStagingReads(bool hold) {
    m_holdStagingReads = hold;
    if (hold)
        return;
    for (const auto &read : std::exchange(m_heldReads, {})) {
        const auto rows = stagingView(read.view, read.query, true);
        sendReply(read.call, {}, {QVariant::fromValue(rows), itemSummary(read.view, rows)});
    }
}

Rows FakeDevice::BrowseStaging(const QString &view, const QVariantMap &query, QString &summary) {
    if (m_holdStagingReads && calledFromDBus()) {
        m_heldReads.append(HeldRead{deferReply(), view, query});
        return {};
    }
    const auto rows = stagingView(view, query, true);
    summary = itemSummary(view, rows);
    return rows;
}

Rows FakeDevice::libraryRows(Rows rows) const {
    auto target = m_tracks;
    target.removeIf([](const auto &row) { return row.value(u"state"_s) == u"will-be-removed"_s; });
    target.append(stagingPlaylists(m_tracks));
    return withLibraryTarget(std::move(rows), target, property("Name").toString());
}

void FakeDevice::setIpodName(const QString &name, bool connected) {
    publish({{u"IpodName"_s, name},
             {u"CanRenameIpod"_s, connected && property("CanSync").toBool() && !m_active}});
}

void FakeDevice::setClockReading(const QString &state, const QString &seen) {
    const auto now = QDateTime::currentDateTime();
    using iput::core::IpodClockState;
    const auto kind = state == u"set"_s         ? IpodClockState::Set
                      : state == u"matches"_s   ? IpodClockState::Matches
                      : state == u"different"_s ? IpodClockState::Different
                                                : IpodClockState::Unknown;
    auto values = iput::daemon::clockProperties({kind, {}, now}, now);
    if (state.isEmpty()) {
        values.insert(u"ClockState"_s, QString{});
        values.insert(u"ClockText"_s, QString{});
    }
    values.insert(u"ClockSeenText"_s, seen);
    values.insert(u"CanSetClock"_s, property("State") != u"disconnected"_s &&
                                        property("CanSync").toBool() && !m_active);
    publish(values);
}

void FakeDevice::holdClock(bool hold) {
    m_holdClock = hold;
    if (!hold && m_active && m_active->property("Kind") == u"set-clock"_s)
        finishClock();
}

QDBusObjectPath FakeDevice::SetClock() {
    if (!property("CanSetClock").toBool() || m_active) {
        sendError({u"Busy"_s, u"The iPod is not ready."_s});
        return noObject();
    }
    ++clockRequests;
    m_active = m_service->startJob(u"set-clock"_s, path());
    m_active->start();
    updateDisplay();
    const auto result = m_active->path();
    QTimer::singleShot(0, this, [this, job = QPointer<JobObject>(m_active)] {
        if (job && m_active == job && !m_holdClock)
            finishClock();
    });
    return result;
}

void FakeDevice::finishClock() {
    if (!m_active)
        return;
    auto *job = std::exchange(m_active, nullptr);
    if (clockFailure.isEmpty()) {
        const auto now = QDateTime::currentDateTime();
        publish(iput::daemon::clockProperties({iput::core::IpodClockState::Set, {}, now}, now));
    }
    updateDisplay();
    flushProperties();
    m_service->finishJob(job, clockFailure.isEmpty() ? Result{}
                                                     : Result{u"ClockFailed"_s, clockFailure});
    drainQueue();
}

void FakeDevice::holdRename(bool hold) {
    m_holdRename = hold;
    if (!hold && m_active && m_active->property("Kind") == u"rename-ipod"_s)
        finishRename();
}

QDBusObjectPath FakeDevice::RenameIpod(const QString &name) {
    if (!property("CanRenameIpod").toBool() || m_active) {
        sendError({u"Busy"_s, u"The iPod is not ready."_s});
        return noObject();
    }
    renameRequests.append(name);
    m_renameName = name;
    m_active = m_service->startJob(u"rename-ipod"_s, path());
    m_active->start();
    updateDisplay();
    const auto result = m_active->path();
    QTimer::singleShot(0, this, [this] {
        if (!m_holdRename)
            finishRename();
    });
    return result;
}

void FakeDevice::finishRename() {
    if (!m_active)
        return;
    auto *job = std::exchange(m_active, nullptr);
    if (renameFailure.isEmpty())
        publish({{u"IpodName"_s, m_renameName}});
    updateDisplay();
    // Match DeviceObject::jobFinished: publish the device before its terminal job result.
    flushProperties();
    m_service->finishJob(job,
                         renameFailure.isEmpty() ? Result{} : Result{u"Failed"_s, renameFailure});
}

QDBusObjectPath FakeDevice::mutation(const QString &kind, std::function<Result(JobObject *)> run) {
    auto *object = m_service->startJob(kind, path());
    if (!object) {
        sendError({u"Failed"_s, u"Cannot export job"_s});
        return noObject();
    }
    m_queue.enqueue({object, std::move(run)});
    updateDisplay();
    drainQueue();
    return object->path();
}

void FakeDevice::drainQueue() {
    advanceDeviceQueue(
        m_queue,
        [this](Mutation next) {
            m_active = next.object;
            m_active->start();
            updateDisplay();
            const auto result = next.run(m_active);
            m_active = nullptr;
            updateDisplay();
            m_service->finishJob(next.object, result);
        },
        [this](JobObject *job, const Result &result) { m_service->finishJob(job, result); },
        [this] { return m_active != nullptr; });
    if (m_queue.isEmpty())
        updateDisplay();
}

Result FakeDevice::stageItems(const QStringList &ids, bool paths) {
    ItemOutcomes skipped;
    const auto chosen = resolveStageSelection(m_service->library(), ids, paths, &skipped);
    if (!chosen)
        return {u"NotFound"_s, u"Select available, supported files indexed in a library folder"_s};
    QMap<QString, QString> staged;
    QSet<QString> occupied;
    for (const auto &row : std::as_const(m_tracks)) {
        const auto id = row.value(u"id"_s).toString();
        if (row.value(u"state"_s) != u"will-be-removed"_s) {
            occupied.insert(id);
            for (const auto &source : row.value(u"libraryIds"_s).toStringList())
                staged.insert(source, id);
        }
    }
    for (const auto &item : chosen->items) {
        if (staged.contains(item.id))
            continue;
        const auto id = stagingPathFor(item.tags, item.tags.kind, occupied);
        auto row = trackRow(id, item.tags, quint64(item.sizeBytes), quint64(item.durationMs),
                            m_service->artwork(item.id));
        row.insert(u"libraryIds"_s, QStringList{item.id});
        row.insert(u"state"_s, u"will-be-added"_s);
        m_tracks = withConvertingTrack(std::move(m_tracks), row);
        occupied.insert(id);
        staged.insert(item.id, id);
    }
    const QDir root(property("StagingPath").toString());
    for (const auto &list : std::as_const(m_playlists))
        occupied.insert(root.relativeFilePath(list.path));
    for (auto it = chosen->playlists.cbegin(); it != chosen->playlists.cend(); ++it) {
        auto id = m_playlistLinks.value(it.key());
        if (!occupied.contains(id))
            id = stagingPlaylistPath(it->name, occupied);
        LibraryPlaylist list{root.filePath(id), {}, true, {}};
        for (const auto &member : it->members)
            list.content.entries.append(PlaylistEntry{{}, root.filePath(staged.value(member)), {}});
        m_playlists.removeIf([&list](const auto &old) { return old.path == list.path; });
        m_playlists.append(list);
        m_playlistLinks.insert(it.key(), id);
        occupied.insert(id);
    }
    changedStaging();
    return outcomeResult(skipped, u"StageSkipped"_s,
                         chosen->items.size() + chosen->playlists.size(),
                         OutcomeDetailDestination::Message);
}

QDBusObjectPath FakeDevice::Stage(const QStringList &ids) {
    stageRequests.append(ids);
    if (!m_service->cliFixture().jobRemovalOrder.isEmpty())
        return m_service->startRemovalProbe(path());
    const auto terminal = m_service->cliFixture().stageTerminal;
    if (terminal == u"unknown") {
        auto *job = m_service->startJob(u"stage"_s, path());
        if (!job)
            return noObject();
        job->start();
        const auto result = job->path();
        m_service->loseJob(job);
        return result;
    }
    return mutation(u"stage"_s, [this, ids, terminal](JobObject *) {
        return terminal == u"cancelled" ? cancelled() : stageItems(ids);
    });
}

Result FakeDevice::unstageItems(const QStringList &ids, JobObject *job) {
    const QDir root(property("StagingPath").toString());
    const QSet<QString> requested(ids.cbegin(), ids.cend());
    Removed removed;
    for (const auto &row : std::as_const(m_tracks)) {
        if (requested.contains(row.value(u"id"_s).toString()) &&
            row.value(u"state"_s) != u"will-be-removed"_s)
            removed.tracks.append(row);
    }
    for (const auto &list : std::as_const(m_playlists)) {
        if (requested.contains(root.relativeFilePath(list.path)))
            removed.playlists.append(list);
    }
    if (removed.tracks.size() + removed.playlists.size() != requested.size())
        return {u"NotFound"_s, u"Staging item not found"_s};
    m_tracks.removeIf(
        [&](const auto &row) { return requested.contains(row.value(u"id"_s).toString()); });
    m_undoToken = QString::number(++m_nextUndo);
    for (auto row : std::as_const(removed.tracks)) {
        if (row.value(u"synced"_s).toBool()) {
            row.insert(u"state"_s, u"will-be-removed"_s);
            row.insert(u"undoToken"_s, m_undoToken);
            m_tracks.append(row);
        }
    }
    m_playlists.removeIf(
        [&](const auto &list) { return requested.contains(root.relativeFilePath(list.path)); });
    m_removedTitle = requested.size() != 1 ? u"%1 items"_s.arg(requested.size())
                     : removed.tracks.isEmpty()
                         ? QFileInfo(removed.playlists.first().path).completeBaseName()
                         : removed.tracks.first().value(u"title"_s).toString();
    m_savedRows.insert(m_undoToken, removed);
    job->setUndoToken(m_undoToken);
    changedStaging();
    return {};
}

QDBusObjectPath FakeDevice::Unstage(const QStringList &ids) {
    if (ids.isEmpty()) {
        sendError({u"InvalidArgument"_s, u"Select staging items to remove"_s});
        return noObject();
    }
    return mutation(u"unstage"_s, [this, ids](JobObject *job) { return unstageItems(ids, job); });
}

void FakeDevice::UndoUnstage(const QString &token) {
    if (m_active) {
        sendError({u"Busy"_s, u"This iPod already has work in progress"_s});
        return;
    }
    const auto found = m_savedRows.constFind(token);
    if (found == m_savedRows.cend()) {
        sendError({u"NotFound"_s, u"Undo token expired or not found"_s});
        return;
    }
    const auto inUse =
        std::any_of(found->tracks.cbegin(), found->tracks.cend(),
                    [&](const auto &old) {
                        return std::any_of(m_tracks.cbegin(), m_tracks.cend(),
                                           [&](const auto &row) {
                                               return row.value(u"id"_s) == old.value(u"id"_s) &&
                                                      row.value(u"state"_s) != u"will-be-removed"_s;
                                           });
                    }) ||
        std::any_of(found->playlists.cbegin(), found->playlists.cend(), [&](const auto &old) {
            return std::any_of(m_playlists.cbegin(), m_playlists.cend(),
                               [&](const auto &list) { return list.path == old.path; });
        });
    if (inUse) {
        sendError({u"NotFound"_s, u"A staging destination is already in use"_s});
        return;
    }
    const auto removed = m_savedRows.take(token);
    for (const auto &row : removed.tracks)
        m_tracks = withConvertingTrack(std::move(m_tracks), row);
    m_playlists.append(removed.playlists);
    if (token == m_undoToken) {
        m_removedTitle.clear();
        m_undoToken.clear();
    }
    changedStaging();
}

Result FakeDevice::saveItems(const QStringList &ids, const QString &folder) {
    for (const auto &id : ids) {
        const auto found = std::find_if(m_tracks.begin(), m_tracks.end(), [&](const auto &row) {
            return row.value(u"id"_s) == id && row.value(u"state"_s) != u"will-be-removed"_s;
        });
        if (found == m_tracks.end())
            return {u"NotFound"_s, u"Staging item not found"_s};
        const auto libraryId = m_service->saveTrack(*found, folder);
        if (libraryId.isEmpty())
            return {u"Failed"_s, u"Choose a connected and indexed library folder"_s};
        auto links = found->value(u"libraryIds"_s).toStringList();
        if (!links.contains(libraryId))
            links.append(libraryId);
        found->insert(u"libraryIds"_s, links);
        if (found->value(u"state"_s) == u"not-in-library"_s)
            found->insert(u"state"_s, u"none"_s);
        changedStaging();
    }
    return {};
}

QDBusObjectPath FakeDevice::SaveToLibrary(const QStringList &ids, const QString &folder) {
    if (!absolutePath(folder)) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute library folder path"_s});
        return noObject();
    }
    return mutation(u"save-to-library"_s, [this, ids, folder](JobObject *) {
        return saveItems(ids, QDir::cleanPath(folder));
    });
}

QDBusObjectPath FakeDevice::Sync() {
    return offerFirstImportChoice() || offerFirstSyncChoice() ? noObject() : startSync(false);
}

QDBusObjectPath FakeDevice::SyncAndEject() {
    return offerFirstImportChoice() || offerFirstSyncChoice() ? noObject() : startSync(true);
}

QVariantMap FakeDevice::firstImportChoice() const {
    if (!m_firstImportPending || m_active || property("NeedsSetup").toBool() ||
        m_state == DeviceState::Disconnected || m_state == DeviceState::SafeToUnplug)
        return {};
    return presentFirstImport(estimateFirstImport(1020, 12'600'000'000, 13'020'000'000),
                              property("Name").toString(), m_backupPolicy == u"connect");
}

bool FakeDevice::offerFirstImportChoice() {
    if (!m_firstImportPending || property("FirstImportChoice").toMap().isEmpty())
        return false;
    sendError({u"NeedsFirstImportChoice"_s, firstImportChoice().value(u"title"_s).toString()});
    return true;
}

QVariantMap FakeDevice::firstSyncChoice() const {
    // Fixture estimates for the mock iPod: 14.6 GB used, three tracks the sync replaces.
    return presentFirstSync({.backupBytes = 14600000000ULL,
                             .syncBytes = 1200000000ULL,
                             .backupSeconds = 1043,
                             .syncSeconds = 124,
                             .removesOrReplaces = 3});
}

// Sync with no verified backup offers the first-sync choice instead of starting.
bool FakeDevice::offerFirstSyncChoice() {
    if (m_backupPolicy == u"off"_s || property("HasInitialBackup").toBool() ||
        !property("CanSync").toBool())
        return false;
    publish({{u"FirstSyncChoice"_s, firstSyncChoice()}});
    sendError({u"NeedsFirstSyncChoice"_s, u"Choose whether to back up before the first sync"_s});
    return true;
}

QDBusObjectPath FakeDevice::ChooseFirstSync(const QString &choice) {
    if (choice != u"backup-first"_s && choice != u"sync-now"_s) {
        sendError({u"InvalidArgument"_s, u"Choose backup-first or sync-now"_s});
        return noObject();
    }
    if (property("FirstSyncChoice").toMap().isEmpty() || m_active) {
        sendError({u"Busy"_s, u"No first sync choice is waiting"_s});
        return noObject();
    }
    publish({{u"FirstSyncChoice"_s, QVariantMap{}}});
    if (choice == u"backup-first"_s) {
        m_syncAfterBackup = true;
        return startBackup();
    }
    m_backupAfterSync = true;
    return startSync(false);
}

void FakeDevice::SetBackupPolicy(const QString &policy) {
    if (policy != u"off"_s && policy != u"connect"_s && policy != u"sync"_s) {
        sendError({u"InvalidArgument"_s, u"Choose off, connect or sync"_s});
        return;
    }
    m_backupPolicy = policy;
    publish({{u"BackupPolicy"_s, policy}});
    updateDisplay();
}

QDBusObjectPath FakeDevice::startSync(bool ejectAfter) {
    if (!property("CanSync").toBool()) {
        sendError(m_active ? Result{u"Busy"_s, u"This iPod already has work in progress"_s}
                           : Result{u"NotConnected"_s, u"The iPod is not connected"_s});
        return noObject();
    }
    auto *job = m_service->startJob(u"sync"_s, path());
    if (!job) {
        sendError({u"Failed"_s, u"Cannot export sync job"_s});
        return noObject();
    }
    m_active = job;
    job->enableSyncCancellation();
    connect(job, &JobObject::cancelRequested, this, &FakeDevice::updateDisplay);
    job->start();
    m_state = deviceTransition(m_state, DeviceEvent::Sync);
    updateDisplay();
    const auto paths =
        rowIds(m_tracks, u"will-be-added"_s) + rowIds(m_tracks, u"will-be-updated"_s);
    QTimer::singleShot(400, this,
                       [this, job, paths, ejectAfter] { syncTick(job, paths, 0, ejectAfter); });
    return job->path();
}

void FakeDevice::syncTick(JobObject *job, const QStringList &paths, uint done, bool ejectAfter) {
    if (job->cancel->load()) {
        finishSync(job, cancelled(), ejectAfter);
        return;
    }
    if (!m_copying.isEmpty())
        m_added.insert(m_copying);
    if (done == uint(paths.size())) {
        if (!job->beginSyncPublication()) {
            finishSync(job, cancelled(), ejectAfter);
            return;
        }
        updateDisplay();
        QTimer::singleShot(350, this, [this, job, ejectAfter] { finishSync(job, {}, ejectAfter); });
        return;
    }
    m_copying = paths.at(done);
    const auto track = std::find_if(m_tracks.cbegin(), m_tracks.cend(), [&](const auto &row) {
        return row.value(u"id"_s) == m_copying;
    });
    job->update({track->value(u"title"_s).toString(), done, uint(paths.size()), 0, 0,
                 double(done) / paths.size()});
    updateDisplay();
    emit StagingChanged();
    if (m_service->holdsSync() && !job->cancel->load())
        return; // Layout sweeps keep the sync on its first item.
    QTimer::singleShot(650, this, [this, job, paths, done, ejectAfter] {
        syncTick(job, paths, done + 1, ejectAfter);
    });
}

void FakeDevice::finishSync(JobObject *job, const Result &result, bool ejectAfter) {
    m_copying.clear();
    m_added.clear();
    if (result.ok()) {
        m_tracks.removeIf(
            [](const auto &row) { return row.value(u"state"_s) == u"will-be-removed"_s; });
        for (auto &row : m_tracks) {
            if (row.value(u"state"_s) == u"will-be-added"_s ||
                row.value(u"state"_s) == u"will-be-updated"_s)
                row.insert(u"state"_s, u"none"_s);
            row.insert(u"synced"_s, true);
        }
        QMap<QString, QStringList> published;
        for (const auto &row : stagingPlaylists(m_tracks))
            published.insert(row.value(u"id"_s).toString(), row.value(u"itemIds"_s).toStringList());
        m_syncedPlaylists = std::move(published);
        m_savedRows.clear();
        m_undoToken.clear();
        m_removedTitle.clear();
        publish({{u"LastSync"_s, QDateTime::currentSecsSinceEpoch()}});
    }
    if (ejectsAfterSync(ejectAfter, job->cancel->load(), result.ok(), true)) {
        m_state = deviceTransition(m_state, DeviceEvent::Eject);
        job->update({.phase = BackgroundPhase::Eject});
        changedStaging();
        QTimer::singleShot(400, this, [this, job] {
            const auto ejected = ejectNow();
            if (!ejected.ok())
                m_state = DeviceState::Ready;
            m_active = nullptr;
            updateDisplay();
            m_service->finishJob(job, ejected);
            drainQueue();
        });
        return;
    }
    m_active = nullptr;
    m_state = deviceTransition(m_state, DeviceEvent::Prepared);
    changedStaging();
    m_service->finishJob(job, result);
    if (std::exchange(m_backupAfterSync, false) && result.ok())
        startBackup();
    drainQueue();
}

QDBusObjectPath FakeDevice::startBackupPreview(quint64 bytes) {
    m_active = m_service->startJob(u"backup"_s, path());
    if (!m_active)
        return noObject();
    m_manualBackup = false;
    // This legacy preview models the initial, not-yet-prepared connection.
    m_mountedIdentity = false;
    m_state = deviceTransition(DeviceState::Connected, DeviceEvent::FirstConnect);
    publish({{u"HasInitialBackup"_s, false}});
    m_active->start();
    const auto active = m_active->path();
    backupPreviewTick(bytes);
    return active;
}

// A backup of a ready iPod keeps its state; cancelling it leaves the iPod ready.
QDBusObjectPath FakeDevice::startBackup() {
    auto *job = m_service->startJob(u"backup"_s, path());
    if (!job) {
        sendError({u"Failed"_s, u"Cannot export backup job"_s});
        return noObject();
    }
    m_active = job;
    m_manualBackup = true;
    connect(job, &JobObject::cancelRequested, this, [this, job] {
        if (m_active == job)
            backupPreviewTick(0);
    });
    job->start();
    backupPreviewTick(0);
    return job->path();
}

void FakeDevice::backupPreviewTick(quint64 bytes) {
    constexpr quint64 totalBytes = 14600000000ULL;
    constexpr uint totalItems = 341;
    auto *job = m_active;
    if (!job)
        return;
    if (job->cancel->load() || bytes >= totalBytes) {
        const bool complete = !job->cancel->load();
        m_active = nullptr;
        m_background = {};
        if (!m_manualBackup)
            m_state =
                deviceTransition(m_state, complete ? DeviceEvent::Prepared : DeviceEvent::Fail);
        publish({{u"HasInitialBackup"_s, complete || property("HasInitialBackup").toBool()}});
        updateDisplay();
        m_service->finishJob(job, complete ? Result{} : cancelled());
        if (std::exchange(m_syncAfterBackup, false) && complete)
            startSync(false);
        else
            drainQueue(); // Like the daemon: work that waited for the backup.
        return;
    }
    m_background = backupJobProgress({u"copy"_s, uint(bytes * totalItems / totalBytes), totalItems,
                                      bytes, totalBytes, u"VID_0427.m4v"_s});
    job->update(m_background);
    updateDisplay();
    QTimer::singleShot(2500, this, [this, job, bytes] {
        if (m_active == job)
            backupPreviewTick(bytes + 500000000ULL);
    });
}

Result FakeDevice::ejectNow() {
    if (m_service->cliFixture().failEject)
        return {u"Failed"_s, u"Cannot power off the iPod"_s};
    m_state = deviceTransition(m_state, DeviceEvent::Eject);
    updateDisplay();
    m_state = deviceTransition(m_state, DeviceEvent::Safe);
    m_mountedIdentity = false;
    updateDisplay();
    return {};
}

void FakeDevice::StopSync() {
    if (!property("CanStopSync").toBool() || !m_active->requestCancel())
        sendError({u"Busy"_s, u"No sync can be stopped now"_s});
}

QDBusObjectPath FakeDevice::Eject() {
    if (m_active && m_active->property("Kind").toString() == u"sync"_s) {
        sendError({u"Busy"_s, u"Eject is unavailable while a sync is running"_s});
        return noObject();
    }
    if (!property("CanEject").toBool()) {
        sendError(m_active ? Result{u"Busy"_s, u"This iPod already has work in progress"_s}
                           : Result{u"NotConnected"_s, u"The iPod is not connected"_s});
        return noObject();
    }
    return mutation(u"eject"_s, [this](JobObject *) { return ejectNow(); });
}

void FakeDevice::unsupported() {
    sendError(notSimulated);
}
QDBusObjectPath FakeDevice::StagePaths(const QStringList &paths) {
    if (!validStagePaths(paths)) {
        sendError({u"InvalidArgument"_s, u"Select one or more absolute local paths"_s});
        return noObject();
    }
    return mutation(u"stage"_s, [this, paths](JobObject *) { return stageItems(paths, true); });
}
void FakeDevice::rewriteTrack(QVariantMap &row, const TrackTags &tags, const QString &cover) {
    const auto oldId = row.value(u"id"_s).toString();
    QSet<QString> occupied;
    for (const auto &track : std::as_const(m_tracks)) {
        const auto id = track.value(u"id"_s).toString();
        if (id != oldId)
            occupied.insert(id);
    }
    const auto id = stagingPathFor(tags, tags.kind, occupied);
    auto next = trackRow(id, tags, row.value(u"sizeBytes"_s).toULongLong(),
                         row.value(u"durationMs"_s).toULongLong(), cover);
    next.remove(u"state"_s);
    bool changed = false;
    for (auto it = next.cbegin(); it != next.cend(); ++it) {
        if (row.value(it.key()) != it.value()) {
            row.insert(it.key(), it.value());
            changed = true;
        }
    }
    if (changed && row.value(u"state"_s) == u"none"_s)
        row.insert(u"state"_s, u"will-be-updated"_s);
    if (id == oldId)
        return;

    const QDir root(property("StagingPath").toString());
    const auto oldPath = root.filePath(oldId);
    const auto newPath = root.filePath(id);
    const auto rewriteLists = [&](QList<LibraryPlaylist> &lists) {
        for (auto &list : lists) {
            for (auto &entry : list.content.entries) {
                if (entry.localPath == oldPath)
                    entry.localPath = newPath;
            }
        }
    };
    rewriteLists(m_playlists);
    for (auto &saved : m_savedRows)
        rewriteLists(saved.playlists);
    for (auto &members : m_syncedPlaylists)
        std::replace(members.begin(), members.end(), oldId, id);
}

Result FakeDevice::cleanUpItems(const QString &scope, const QStringList &ids, JobObject *job) {
    const auto selected = cleanupSelection(m_tracks, stagingPlaylists(m_tracks), scope, ids);
    if (!selected)
        return songsGone();
    const QSet<QString> paths(selected->cbegin(), selected->cend());
    const auto aliases = m_service->aliases();
    uint done = 0;
    for (auto &row : m_tracks) {
        if (!stagedMedia(row) || !paths.contains(row.value(u"id"_s).toString()))
            continue;
        const auto proposal = assessTrack(row, aliases, true);
        rewriteTrack(row, proposal.tags, row.value(u"artwork"_s).toString());
        job->update({proposal.tags.title, ++done, uint(paths.size())});
    }
    changedStaging();
    return {};
}

QDBusObjectPath FakeDevice::CleanUp(const QString &scope, const QStringList &ids) {
    if (!validCleanupRequest(scope, ids)) {
        sendError(
            {u"InvalidArgument"_s, u"Select all staging, a metadata category, or staging IDs"_s});
        return noObject();
    }
    return mutation(u"cleanup"_s,
                    [this, scope, ids](JobObject *job) { return cleanUpItems(scope, ids, job); });
}

Result FakeDevice::editStagingItem(const QString &id, const EditFields &edit) {
    const auto found = std::find_if(m_tracks.begin(), m_tracks.end(), [&](const auto &row) {
        return stagedMedia(row) && row.value(u"id"_s) == id;
    });
    if (found == m_tracks.end())
        return {u"NotFound"_s, u"Staging media item not found: "_s + id};
    auto tags = tagsFrom(*found);
    const auto oldArtist = tags.artist();
    auto cover = found->value(u"artwork"_s).toString();
    if (!edit.edits.coverPath.isEmpty()) {
        constexpr qint64 maxCover = 16 * 1024 * 1024;
        QFile image(edit.edits.coverPath);
        if (!QFileInfo(image).isFile() || !image.open(QIODevice::ReadOnly) ||
            image.size() > maxCover ||
            coverFormat(image.read(maxCover + 1)) == CoverFormat::Unknown)
            return {u"Failed"_s, u"Cover must be a readable local JPEG or PNG image"_s};
        cover = edit.edits.coverPath;
    }
    applyStagedItemEdits(tags, edit.edits);
    rewriteTrack(*found, tags, cover);
    if (edit.rememberArtistAlias)
        m_service->rememberAlias(oldArtist, tags.artist());
    changedStaging();
    return {};
}

QDBusObjectPath FakeDevice::EditItem(const QString &stagingId, const QVariantMap &fields) {
    const auto edit = parseEditFields(fields);
    if (!mediaKindForStagingPath(stagingId) || !edit) {
        sendError({u"InvalidArgument"_s, u"Expected a staged media ID and valid edit fields"_s});
        return noObject();
    }
    return mutation(u"edit"_s, [this, stagingId, edit](JobObject *) {
        return editStagingItem(stagingId, *edit);
    });
}
QDBusObjectPath FakeDevice::Backup() {
    if (!m_active && m_state == DeviceState::Problem && !property("HasInitialBackup").toBool())
        return startBackupPreview(1800000000ULL);
    if (!property("CanBackup").toBool()) {
        sendError(m_active ? Result{u"Busy"_s, u"This iPod already has work in progress"_s}
                           : Result{u"NotConnected"_s, u"The iPod is not connected"_s});
        return noObject();
    }
    return startBackup();
}

QDBusObjectPath FakeDevice::StartFirstImport() {
    if (m_active) {
        sendError({u"Busy"_s, u"This iPod already has work in progress"_s});
        return noObject();
    }
    if (!m_firstImportPending || property("FirstImportChoice").toMap().isEmpty()) {
        sendError({u"NotFound"_s, u"No first import choice is pending"_s});
        return noObject();
    }
    auto *job = m_service->startJob(u"prepare"_s, path());
    if (!job)
        return noObject();
    m_firstImportPending = false;
    m_active = job;
    m_state = deviceTransition(DeviceState::Connected, DeviceEvent::FirstConnect);
    m_background = {.current = u"Gift song.mp3"_s,
                    .total = 1020,
                    .totalBytes = 12'600'000'000,
                    .phase = BackgroundPhase::ImportDevice};
    connect(job, &JobObject::cancelRequested, this, [this, job] { finishFirstImport(job); });
    job->start();
    job->update(m_background);
    updateDisplay();
    QTimer::singleShot(400, this, [this, job] { finishFirstImport(job); });
    return job->path();
}

void FakeDevice::finishFirstImport(JobObject *job) {
    if (m_active != job)
        return;
    if (m_holdFirstImport && !job->cancel->load())
        return;
    const auto result = job->cancel->load() ? cancelled() : Result{};
    m_active = nullptr;
    m_background = {};
    m_state = DeviceState::Ready;
    updateDisplay();
    m_service->finishJob(job, result);
    drainQueue();
    if (result.ok() && m_state == DeviceState::Ready && !m_active && m_backupPolicy == u"connect")
        startBackup();
}

void FakeDevice::holdFirstImport(bool hold) {
    m_holdFirstImport = hold;
    if (!hold && m_active && m_active->property("Kind") == u"prepare"_s)
        finishFirstImport(m_active);
}

QDBusObjectPath FakeDevice::Prepare() {
    if (m_firstImportPending)
        return StartFirstImport();
    if (m_active) {
        sendError({u"Busy"_s, u"This iPod already has work in progress"_s});
        return noObject();
    }
    if (m_failedImport) {
        return mutation(u"backup"_s, [this](JobObject *) {
            m_failedImport = false;
            publish({{u"Problems"_s, QVariant::fromValue(Rows{})}});
            changedStaging();
            return Result{};
        });
    }
    unsupported();
    return noObject();
}
Rows FakeDevice::ListBackups() {
    unsupported();
    return {};
}
QDBusObjectPath FakeDevice::Restore(const QString &) {
    unsupported();
    return noObject();
}
void FakeDevice::Forget() {
    unsupported();
}

QString FakeDevice::GetSettings(QString &revision) {
    revision = QString::number(m_revision);
    return json(m_settings);
}

QString FakeDevice::UpdateSettings(const QString &expected, const QString &patch) {
    if (!settingsWriteFailure.isEmpty()) {
        sendError({u"DeviceRecordsWriteFailed"_s, settingsWriteFailure});
        return {};
    }
    if (QJsonDocument::fromJson(patch.toUtf8()).object().value(u"setupCompleted"_s).toBool() &&
        !property("SetupBlockedReason").toString().isEmpty()) {
        sendError({u"Busy"_s, property("SetupBlockedReason").toString()});
        return {};
    }
    const auto result = updateFixtureSettings(m_settings, m_revision, expected, patch,
                                              validDeviceSettings, normalizedDeviceSetup);
    if (!result.ok()) {
        sendError(result);
        return {};
    }
    const auto previous = property("Name");
    updateSettings();
    if (previous != property("Name"))
        emit LibraryTargetChanged();
    return QString::number(m_revision);
}

FakeService::FakeService(const QDBusConnection &bus, int retentionMs)
    : ManagedRoot(bus), m_retentionMs(retentionMs) {
    new FakeRootAdaptor(this);
    seedLibrary();
}

bool FakeService::setPreviewFiles(const QString &audio, const QString &video) {
    for (const auto &[kind, path] :
         {std::pair{u"song"_s, audio}, std::pair{u"music-video"_s, video}}) {
        if (path.isEmpty())
            continue;
        QVariantMap data{{u"kind"_s, kind}};
        setPreviewMedia(data, QFileInfo(path).absoluteFilePath());
        const auto source = data.value(u"previewPath"_s).toString();
        if (source.isEmpty())
            return false;
        const auto tags = readTags(source).value_or(ReadTagsResult{}).tags;
        data.insert(u"title"_s, tags.title.isEmpty() ? QFileInfo(source).fileName() : tags.title);
        data.insert(u"artist"_s, tags.artist());
        data.insert(u"sizeBytes"_s, quint64(QFileInfo(source).size()));
        data.insert(u"durationMs"_s,
                    quint64(qMax<qint64>(0, probeWithDefaultCache(source).durationMs)));
        m_previews.insert(kind, data);
    }
    return true;
}

void FakeService::applyPreviewFile(QVariantMap &row, bool useFileTitle) const {
    const auto data = m_previews.value(row.value(u"kind"_s).toString());
    for (auto it = data.cbegin(); it != data.cend(); ++it) {
        if (it.key() != u"title"_s || useFileTitle)
            row.insert(it.key(), it.value());
    }
}

void FakeService::seedLibrary() {
    m_settings.insert(u"libraryFolders"_s,
                      QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"all"_s}},
                                 QJsonObject{{u"path"_s, nas}, {u"kind"_s, u"music-videos"_s}}});
    applyFolderSettings();
    const auto add = [this](const QString &title, const QString &artist, const QString &album,
                            const QString &image, uint seconds, quint64 bytes,
                            const QString &folder, MediaKind kind) {
        return addLibraryItem(title, artist, album, image, seconds, bytes, folder, kind).path;
    };
    const auto blackmores = u"Blackmore's Night"_s;
    const auto helene = u"Helene Fischer"_s;
    const auto first = add(u"Renaissance Faire"_s, blackmores, u"Shadow of the Moon"_s, u"c2"_s,
                           203, 4300000, music, MediaKind::Music);
    const auto second = add(u"Shadow of the Moon"_s, blackmores, u"Shadow of the Moon"_s, u"c2"_s,
                            315, 6900000, music, MediaKind::Music);
    const auto album = [&](const QString &title, const QString &artist, const QString &art,
                           uint count, uint bytes) {
        for (uint i = 1; i <= count; ++i)
            add(title + u" - Track %1"_s.arg(i), artist, title, art, 210, bytes / count, music,
                MediaKind::Music);
    };
    album(u"Beyond The Sunset"_s, blackmores, {}, 15, 61800000);
    album(u"Under a Violet Moon"_s, blackmores, u"c3"_s, 14, 56900000);
    album(u"Farbenspiel"_s, helene, u"c4"_s, 15, 35900000);
    album(u"Rausch"_s, helene, u"c5"_s, 17, 63400000);
    album(u"Блок ада"_s, u"Алиса"_s, u"c6"_s, 11, 38400000);
    album(u"Лучшее. Часть 2"_s, u"Алиса"_s, u"c7"_s, 16, 68500000);
    for (const auto &sample : previewVideos) {
        if (QString::fromLatin1(sample.state) != u"not-in-library"_s)
            add(QString::fromUtf8(sample.title), QString::fromUtf8(sample.artist), {},
                QString::fromLatin1(sample.art), sample.seconds, sample.bytes, nas,
                MediaKind::MusicVideo);
    }
    const auto playlistVideo = add(u"Shadow of the Moon"_s, blackmores, {}, u"t2"_s, 315, 42500000,
                                   music, MediaKind::MusicVideo);
    LibraryPlaylist list{QDir(music).filePath(u"for Athena.m3u8"_s),
                         {},
                         true,
                         music,
                         false,
                         SourceStatus::Available};
    for (const auto &path : {second, first, second, playlistVideo})
        list.content.entries.append(PlaylistEntry{{}, path, {}});
    m_library.playlists.append(list);
}

LibraryItem FakeService::addLibraryItem(const QString &title, const QString &artist,
                                        const QString &album, const QString &image, uint seconds,
                                        quint64 bytes, const QString &folder, MediaKind kind) {
    TrackTags tags;
    tags.title = title;
    tags.artists = tags.albumArtists = singleCredit(artist);
    tags.album = album;
    tags.kind = kind;
    tags.trackNumber = title == u"Renaissance Faire"_s ? 0 : 1;
    const auto video = kind == MediaKind::MusicVideo;
    const auto path = QDir(folder).filePath(title + (video ? u".m4v"_s : u".mp3"_s));
    const auto bytesKey = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256);
    const auto id = libraryItemId(bytesKey, path);
    m_library.items.append({id, path, bytesKey,
                            video ? LibraryKind::MusicVideo : LibraryKind::Music, tags,
                            qint64(seconds) * 1000, qint64(bytes), folder != nas, folder, false,
                            folder == nas ? SourceStatus::Offline : SourceStatus::Available});
    if (!image.isEmpty())
        m_artwork.insert(id, QDir(IPUT_MOCK_ART).filePath(image + u".svg"_s));
    return m_library.items.constLast();
}

QStringList FakeService::addLongTextContent() {
    const auto folder = QDir::home().filePath(
        u"Музыка/Оцифровка винила и кассет из домашней коллекции/東京の夜 シティポップ選集"_s);
    auto folders = m_settings.value(u"libraryFolders"_s).toArray();
    folders.append(QJsonObject{{u"path"_s, folder}, {u"kind"_s, u"all"_s}});
    m_settings.insert(u"libraryFolders"_s, folders);
    applyFolderSettings();
    const struct {
        QString title, artist, album, art;
        uint seconds;
        MediaKind kind;
    } samples[] = {
        {u"Поворот (концертная запись, СК «Олимпийский», 1999)"_s,
         u"Машина времени и Андрей Макаревич"_s, u"Пятьдесят лет на сцене: юбилейный концерт"_s,
         u"c6"_s, 412, MediaKind::Music},
        {u"真夜中のドア〜Stay With Me (2021 Remaster)"_s, u"松原みき"_s,
         u"Pocket Park (Deluxe Edition, 40th Anniversary)"_s, u"c4"_s, 327, MediaKind::Music},
        {u"Plastic Love (Extended Club Mix, Remastered 2023)"_s, u"竹内まりや"_s,
         u"Variety (30th Anniversary Edition)"_s, u"c5"_s, 474, MediaKind::Music},
        {u"Ночь короче дня (Live at Luzhniki Stadium, Moscow 1996)"_s,
         u"Агата Кристи и симфонический оркестр Мариинского театра"_s,
         u"Ураган: лучшие песни 1988-2008 (ремастеринг)"_s, u"c7"_s, 301, MediaKind::Music},
        {u"Группа крови (Official Music Video, 4K Remaster)"_s, u"Кино и Виктор Цой"_s,
         u"Группа крови (40th Anniversary Edition)"_s, u"t6"_s, 287, MediaKind::MusicVideo},
        {u"Lemon (Official Music Video, Live at Saitama Super Arena)"_s, u"米津玄師"_s,
         u"STRAY SHEEP (アートブック盤)"_s, u"t7"_s, 255, MediaKind::MusicVideo},
    };
    QStringList ids;
    for (const auto &sample : samples)
        ids.append(addLibraryItem(sample.title, sample.artist, sample.album, sample.art,
                                  sample.seconds, 9800000, folder, sample.kind)
                       .id);
    ++m_revision;
    emit SettingsChanged(QString::number(m_revision));
    emit LibraryChanged();
    return ids;
}

bool FakeService::start(const QString &state) {
    setSortOrders(state == u"legacy"_s ? QStringList{} : sortOrders());
    if (state == u"plays"_s || state == u"no-plays"_s)
        setPlayFixture(state == u"no-plays"_s);
    const auto addDevice = [&](bool blue) -> FakeDevice * {
        auto *device = new FakeDevice(this, m_bus, blue, state);
        if (!device->exportObject())
            return nullptr;
        m_devices.append(device->path());
        m_byGuid.insert(fixtureGuid(blue, state), device);
        connect(device, &FakeDevice::LibraryTargetChanged, this, &FakeService::LibraryChanged);
        addManaged(device);
        return device;
    };
    const bool scanning = state == u"scanning-library"_s;
    const bool wizard = wizardFixture(state);
    const bool empty = state == u"null"_s;
    if (wizard || empty) {
        m_library = {};
        m_settings.insert(u"libraryFolders"_s, QJsonArray{});
    } else if (m_cli.enabled) {
        const auto collisionPath = QDir(music).filePath(u"CLI:\tfile\\q.mp3"_s);
        const auto add = [&](const QString &path, const QString &title, const QString &artist,
                             const QString &album, const QString &folder) {
            TrackTags tags;
            tags.title = title;
            tags.artists = tags.albumArtists = singleCredit(artist);
            tags.album = album;
            tags.kind = MediaKind::Music;
            const auto hash = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256);
            m_library.items.append({libraryItemId(hash, path), path, hash, LibraryKind::Music, tags,
                                    30000, 1000, true, folder, false, SourceStatus::Available});
        };
        add(collisionPath, u"CLI file title"_s, u"CLI file artist"_s, u"CLI file title album"_s,
            music);
        add(QDir(music).filePath(u"CLI group.mp3"_s), u"CLI group title"_s, collisionPath,
            u"CLI group title album"_s, music);
        const auto other = QDir::home().filePath(u"Other Music"_s);
        auto folders = m_settings.value(u"libraryFolders"_s).toArray();
        folders.append(QJsonObject{{u"path"_s, other}, {u"kind"_s, u"music"_s}});
        m_settings.insert(u"libraryFolders"_s, folders);
        applyFolderSettings();
        add(QDir(music).filePath(u"Scoped local.mp3"_s), u"Scoped local"_s, u"Scope Band"_s,
            u"Shared Album"_s, music);
        add(QDir(other).filePath(u"Scoped remote.mp3"_s), u"Scoped remote"_s, u"Scope Band"_s,
            u"Shared Album"_s, other);
        add(QDir(other).filePath(u"Other only.mp3"_s), u"Other only"_s, u"Scope Band"_s,
            u"Other Album"_s, other);
    }
    auto *blue = empty ? nullptr : addDevice(true);
    if (!empty && (!blue || (!wizard && !addDevice(false))))
        return false;
    updateRoot();
    if (!exportObject())
        return false;
    if (state == u"syncing"_s)
        blue->Sync();
    else if (state == u"backup"_s)
        blue->startBackupPreview();
    else if (scanning)
        AddLibraryFolder(music, u"music"_s);
    return true;
}

void FakeService::updateRoot() {
    publish({{u"ApiVersion"_s, 1u},
             {u"State"_s, m_jobs.isEmpty() ? u"idle"_s : u"busy"_s},
             {u"DiscoveryState"_s, discoveryState(true)},
             {u"DiscoveryText"_s, discoveryText(true)},
             {u"LibrarySummary"_s, librarySummary(m_library.folders.size())},
             {u"SettingsRevision"_s, QString::number(m_revision)},
             {u"AppIconStyle"_s, appIconStyle(m_settings)},
             {u"Devices"_s, QVariant::fromValue(m_devices)},
             {u"Jobs"_s, QVariant::fromValue(m_jobs)}});
}

JobObject *FakeService::startJob(const QString &kind, const QDBusObjectPath &device) {
    auto *job = new JobObject(m_bus, ++m_nextJob, kind, device, [] {}, this);
    if (!job->exportObject()) {
        delete job;
        return nullptr;
    }
    addManaged(job);
    m_jobs.append(job->path());
    updateRoot();
    emit JobAdded(job->path());
    return job;
}

void FakeService::finishJob(JobObject *job, const Result &result) {
    job->finish(result);
    m_jobs.removeOne(job->path());
    updateRoot();
    retireManaged(job, m_retentionMs);
}

void FakeService::loseJob(JobObject *job) {
    retireManaged(job, 0, [this, job] {
        m_jobs.removeOne(job->path());
        updateRoot();
    });
}

QDBusObjectPath FakeService::startRemovalProbe(const QDBusObjectPath &device) {
    auto *job = startJob(u"stage"_s, device);
    if (!job)
        return noObject();
    job->unexportObject();
    job->start();
    const auto path = job->path();
    const auto remove = [this, job] { removeJob(job); };
    if (!m_bus.registerVirtualObject(path.path(),
                                     new RemovalProbe(m_cli.jobRemovalOrder, job, remove))) {
        remove();
        return noObject();
    }
    return path;
}

void FakeService::removeJob(JobObject *job) {
    m_bus.unregisterObject(job->path().path());
    m_jobs.removeOne(job->path());
    updateRoot();
    removeManaged(job);
    job->deleteLater();
}

QString FakeService::saveTrack(const QVariantMap &row, const QString &folder) {
    const auto target =
        std::find_if(m_library.folders.cbegin(), m_library.folders.cend(),
                     [&](const auto &item) { return item.available && item.path == folder; });
    if (target == m_library.folders.cend())
        return {};
    auto tags = tagsFrom(row);
    if ((tags.kind == MediaKind::Music && target->kind == FolderKind::MusicVideos) ||
        (tags.kind == MediaKind::MusicVideo && target->kind == FolderKind::Music))
        return {};
    auto naming = tags;
    naming.albumArtists = tags.artists;
    const auto typed = stagingPathFor(naming, tags.kind);
    const auto prefix = typed.left(typed.indexOf(u'/') + 1);
    const auto path = QDir(folder).filePath(typed.mid(prefix.size()));
    const auto hash = QCryptographicHash::hash(row.value(u"id"_s).toString().toUtf8(),
                                               QCryptographicHash::Sha256);
    const auto id = libraryItemId(hash, path);
    if (std::none_of(m_library.items.cbegin(), m_library.items.cend(),
                     [&](const auto &item) { return item.id == id; })) {
        const auto kind = tags.kind == MediaKind::Music        ? LibraryKind::Music
                          : target->kind == FolderKind::Movies ? LibraryKind::Movie
                                                               : LibraryKind::MusicVideo;
        m_library.items.append({id, path, hash, kind, tags, row.value(u"durationMs"_s).toLongLong(),
                                row.value(u"sizeBytes"_s).toLongLong(), true, folder, false,
                                SourceStatus::Available});
        m_artwork.insert(id, row.value(u"artwork"_s).toString());
    }
    return id;
}

QString FakeService::GetSettings(QString &revision) {
    ++settingsReadCalls;
    if (failSettingsRead) {
        sendError({u"Failed"_s, u"Settings read failed"_s});
        return {};
    }
    revision = QString::number(m_revision);
    const auto value = json(effectiveAppSettings(m_settings));
    if (m_holdSettingsReads && calledFromDBus())
        m_settingsReads.append({deferReply(), value, revision});
    return value;
}

bool FakeService::releaseSettingsRead(bool fail) {
    if (m_settingsReads.isEmpty())
        return false;
    const auto read = m_settingsReads.takeFirst();
    sendReply(read.call, fail ? Result{u"Failed"_s, u"Settings read failed"_s} : Result{},
              {read.json, read.revision});
    return true;
}

QVariantMap FakeService::GetMemoryReport() {
    return {{u"children"_s, QVariant::fromValue(Rows{})}};
}

ArtistAliases FakeService::aliases() const {
    return artistAliases(m_settings);
}

void FakeService::rememberAlias(const QString &oldArtist, const QString &artist) {
    if (setArtistAlias(m_settings, oldArtist, artist)) {
        ++m_revision;
        updateRoot();
        emit SettingsChanged(QString::number(m_revision));
    }
}

void FakeService::applyFolderSettings() {
    m_library.folders.clear();
    const auto folders = m_settings.value(u"libraryFolders"_s).toArray();
    for (const auto &entry : folders) {
        const auto config = entry.toObject();
        const auto path = config.value(u"path"_s).toString();
        m_library.folders.append(
            {path, configuredFolderKind(config).value_or(FolderKind::All), path != nas});
    }
    const auto missing = [this](const auto &item) {
        return std::none_of(m_library.folders.cbegin(), m_library.folders.cend(),
                            [&](const auto &folder) { return folder.path == item.folder; });
    };
    m_library.items.removeIf(missing);
    m_library.playlists.removeIf(missing);
}

Result FakeService::applySettingsPatch(const QString &expected, const QString &patch) {
    const auto before = m_revision;
    const auto folders = m_settings.value(u"libraryFolders"_s);
    const auto result =
        updateFixtureSettings(m_settings, m_revision, expected, patch, validAppSettings);
    if (!result.ok())
        return result;
    applyFolderSettings();
    updateRoot();
    if (before != m_revision)
        emit SettingsChanged(QString::number(m_revision));
    if (folders != m_settings.value(u"libraryFolders"_s))
        emit LibraryChanged();
    return {};
}

QString FakeService::UpdateSettings(const QString &expected, const QString &patch) {
    if (patchChangesLibraryFolders(m_settings, patch)) {
        if (expected != QString::number(m_revision)) {
            sendError(
                {u"Conflict"_s, u"Settings changed; read the current revision before editing"_s});
            return {};
        }
        if (const auto next = patchedSettings(m_settings, patch);
            !next || !validAppSettings(*next)) {
            sendError({u"InvalidArgument"_s, u"Invalid settings values"_s});
            return {};
        }
        queueLibraryTask(
            {.key = {LibraryTaskKind::FolderSettings, {}}, .call = deferReply(), .patch = patch},
            false);
        return QString::number(m_revision);
    }
    const auto result = applySettingsPatch(expected, patch);
    sendError(result);
    return result.ok() ? QString::number(m_revision) : QString();
}

QDBusObjectPath FakeService::AddLibraryFolder(const QString &path, const QString &kind) {
    if (!absolutePath(path) || !parseFolderKind(kind)) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute path and a library folder kind"_s});
        return noObject();
    }
    auto *job = queueLibraryTask(
        {.key = {LibraryTaskKind::SetFolder, QDir::cleanPath(path)}, .folderKind = kind}, true);
    if (!job) {
        sendError({u"Failed"_s, u"Cannot export scan job"_s});
        return noObject();
    }
    return job->path();
}

void FakeService::RemoveLibraryFolder(const QString &path) {
    if (!absolutePath(path)) {
        sendError({u"InvalidArgument"_s, u"Expected an absolute path"_s});
        return;
    }
    queueLibraryTask(
        {.key = {LibraryTaskKind::RemoveFolder, QDir::cleanPath(path)}, .call = deferReply()},
        false);
}

QDBusObjectPath FakeService::RescanLibrary() {
    return scanLibrary({});
}

JobObject *FakeService::queueLibraryTask(LibraryTask task, bool withJob) {
    QList<LibraryTaskKey> queued;
    for (const auto &entry : std::as_const(m_libraryQueue))
        queued.append(entry.key);
    const auto decision = libraryQueueDecision(queued, m_runningLibraryTask, task.key);
    if (decision.cancelRunning && m_runningScan)
        m_runningScan->cancel->store(true);
    if (decision.join) {
        auto &joined = m_libraryQueue[*decision.join];
        if (task.key.kind == LibraryTaskKind::SetFolder)
            joined.folderKind = task.folderKind;
        return joined.job;
    }
    if (withJob && !(task.job = startJob(u"scan"_s, noObject())))
        return nullptr;
    auto *job = task.job;
    m_libraryQueue.append(std::move(task));
    advanceLibraryQueue();
    return job;
}

void FakeService::advanceLibraryQueue() {
    while (!m_libraryBusy && !m_libraryQueue.isEmpty()) {
        auto next = m_libraryQueue.takeFirst();
        if (next.job && next.job->cancel->load()) {
            finishJob(next.job, cancelled());
            continue;
        }
        runLibraryTask(std::move(next));
    }
}

void FakeService::runLibraryTask(LibraryTask task) {
    const auto &folder = task.key.folder;
    switch (task.key.kind) {
    case LibraryTaskKind::Scan:
        startScan(task.job, folder);
        break;
    case LibraryTaskKind::SetFolder: {
        auto folders = m_settings.value(u"libraryFolders"_s).toArray();
        for (qsizetype i = folders.size(); i > 0; --i) {
            if (folders.at(i - 1).toObject().value(u"path"_s) == folder)
                folders.removeAt(i - 1);
        }
        folders.append(QJsonObject{{u"path"_s, folder}, {u"kind"_s, task.folderKind}});
        m_pendingFolder = folder;
        applySettingsPatch(QString::number(m_revision), json({{u"libraryFolders"_s, folders}}));
        startScan(task.job, folder);
        m_runningLibraryTask = task.key;
        break;
    }
    case LibraryTaskKind::RemoveFolder: {
        QJsonArray folders;
        for (const auto &entry : m_settings.value(u"libraryFolders"_s).toArray()) {
            if (entry.toObject().value(u"path"_s) != folder)
                folders.append(entry);
        }
        sendReply(task.call, applySettingsPatch(QString::number(m_revision),
                                                json({{u"libraryFolders"_s, folders}})));
        break;
    }
    case LibraryTaskKind::FolderSettings: {
        const auto result = applySettingsPatch(QString::number(m_revision), task.patch);
        sendReply(task.call, result, {QString::number(m_revision)});
        if (result.ok())
            scanLibrary({});
        break;
    }
    case LibraryTaskKind::Job:
        break;
    }
}

QDBusObjectPath FakeService::simulatedLibraryJob(const QString &kind, const QStringList &ids,
                                                 bool playlists, bool undo) {
    if (ids.isEmpty() || ids.contains(QString{})) {
        sendError({u"InvalidArgument"_s, u"At least one library item is required"_s});
        return noObject();
    }
    auto *job = startJob(kind, noObject());
    if (!job) {
        sendError({u"Failed"_s, u"Cannot export library job"_s});
        return noObject();
    }
    libraryItemRequests.append({kind, ids});
    // Count the work as the daemon does: a folder stands for the files inside it.
    const auto items = uint(expandLibraryDirectories(m_library, ids, playlists).size());
    job->start();
    QTimer::singleShot(0, job, [this, job, items, undo] {
        Progress progress;
        progress.done = progress.total = items;
        job->update(progress);
        if (undo)
            job->setUndoToken(u"fake-undo-%1"_s.arg(m_nextJob));
        finishJob(job, {{}, items == 1 ? u"1 file"_s : u"%1 files"_s.arg(items)});
    });
    return job->path();
}

QDBusObjectPath FakeService::RemoveLibraryItems(const QStringList &ids) {
    return simulatedLibraryJob(u"remove-library-items"_s, ids, true, false);
}

QDBusObjectPath FakeService::RestoreLibraryItems(const QStringList &) {
    sendError({u"Failed"_s, u"not simulated"_s});
    return noObject();
}

QDBusObjectPath FakeService::TrashLibraryItems(const QStringList &ids) {
    return simulatedLibraryJob(u"trash-library-items"_s, ids, true, true);
}

QDBusObjectPath FakeService::TrashLibraryItemChecked(const QString &id, const QString &) {
    return simulatedLibraryJob(u"trash-library-items"_s, {id}, true, true);
}

QDBusObjectPath FakeService::UndoLibraryTrash(const QString &token) {
    return simulatedLibraryJob(u"undo-library-trash"_s, {token}, true, false);
}

QDBusObjectPath FakeService::EditLibraryItem(const QString &, const QVariantMap &) {
    sendError({u"Failed"_s, u"not simulated"_s});
    return noObject();
}

QDBusObjectPath FakeService::FixLibraryMetadata(const QString &scope, const QStringList &ids,
                                                const QVariantMap &context) {
    libraryFixRequests.append({{u"scope"_s, scope}, {u"ids"_s, ids}, {u"context"_s, context}});
    if (scope != u"items"_s) {
        sendError({u"Failed"_s, u"not simulated"_s});
        return noObject();
    }
    return simulatedLibraryJob(u"fix-library-metadata"_s, ids, false, false);
}

QVariantMap FakeService::GetLibraryFixCounts(const QVariantMap &context) {
    libraryFixCountQueries.append(context);
    if (!m_filesFixture.isEmpty() && context.value(u"view"_s) == u"files"_s)
        return {{u"view"_s,
                 filesFixtureFixCount(m_filesFixture.value(context.value(u"path"_s).toString()))},
                {u"all"_s, filesFixtureFixCount(m_filesFixture.value(QString{}))}};
    return {{u"view"_s, 0u}, {u"all"_s, 0u}};
}

QDBusObjectPath FakeService::scanLibrary(const QString &pendingFolder) {
    auto *job = queueLibraryTask({.key = {LibraryTaskKind::Scan, pendingFolder}}, true);
    if (!job) {
        sendError({u"Failed"_s, u"Cannot export scan job"_s});
        return noObject();
    }
    return job->path();
}

void FakeService::startScan(JobObject *job, const QString &pendingFolder) {
    m_libraryBusy = true;
    m_runningLibraryTask = LibraryTaskKey{LibraryTaskKind::Scan, pendingFolder};
    m_runningScan = job;
    job->start();
    if (!pendingFolder.isEmpty()) {
        Progress progress;
        progress.phase = BackgroundPhase::ScanLibrary;
        progress.folderName = QFileInfo(pendingFolder).fileName();
        progress.done = 30;
        progress.total = 100;
        job->update(progress);
        QTimer::singleShot(1200, job, [job, progress]() mutable {
            progress.done = 65;
            job->update(progress);
        });
    }
    QTimer::singleShot(pendingFolder.isEmpty() ? 0 : 3000, job, [this, job] {
        m_pendingFolder.clear();
        m_libraryBusy = false;
        m_runningLibraryTask.reset();
        m_runningScan = nullptr;
        emit LibraryChanged();
        finishJob(job, job->cancel->load() ? cancelled() : Result{});
        advanceLibraryQueue();
    });
}

Rows FakeService::ListLibrary(const QString &view, const QVariantMap &query) {
    return libraryView(view, query, false);
}

Rows FakeService::libraryView(const QString &view, const QVariantMap &query, bool browse) {
    browseQueries.append(query);
    if (!validItemRequest(view, query, true, browse)) {
        sendError({u"InvalidArgument"_s, u"Unknown library view or invalid query"_s});
        return {};
    }
    if (!m_filesFixture.isEmpty() && (view == u"files"_s || view == u"folders"_s)) {
        auto rows = m_filesFixture.value(view == u"files"_s ? query.value(u"path"_s).toString()
                                                            : QString());
        if (view == u"folders"_s) {
            for (auto &row : rows) {
                row.insert(u"kind"_s, u"folder"_s);
                row.insert(u"folderKind"_s, u"all"_s);
            }
        }
        return fixtureFileView(std::move(rows), view, query);
    }
    const auto *device = m_byGuid.value(queryDeviceGuid(query.value(u"device"_s)));
    if (query.contains(u"device"_s) && !device) {
        sendError({u"NotFound"_s, u"The selected iPod is not known"_s});
        return {};
    }
    Rows tracks;
    QMap<QString, QVariantMap> byPath;
    for (const auto &item : m_library.items) {
        if (item.kind == LibraryKind::Movie)
            continue;
        const auto folder = std::find_if(m_library.folders.cbegin(), m_library.folders.cend(),
                                         [&](const auto &row) { return row.path == item.folder; });
        if (folder == m_library.folders.cend() || !folderAllowsLibraryKind(folder->kind, item.kind))
            continue;
        auto row = libraryTrackRow(item, item.available ? artwork(item.id) : QString());
        if (item.available && item.tags.title == u"Shadow of the Moon"_s)
            applyPreviewFile(row, true);
        tracks.append(row);
        byPath.insert(item.path, row);
    }
    if (m_playFixture)
        tracks = seedFixturePlays(std::move(tracks), m_noPlays, m_playAddedAt);
    auto lists = playlistRows(m_library.playlists, byPath, QDir(), true);
    if (device) {
        tracks = device->libraryRows(std::move(tracks));
        lists = device->libraryRows(std::move(lists));
    }
    auto folders = libraryFolderRows(m_library);
    for (auto &folder : folders) {
        if (!m_pendingFolder.isEmpty() && folder.value(u"id"_s) == m_pendingFolder) {
            folder.insert(u"available"_s, false);
            folder.insert(u"reason"_s, u"Scanning..."_s);
            folder.insert(u"unindexed"_s, true);
        }
    }
    return presentPlayRows(
        presentRows(itemView(tracks, lists, folders, view, query, true), RowSurface::Library,
                    m_settings.value(u"libraryFolders"_s).toArray()),
        query.value(u"sort"_s).toString(), QDateTime::currentDateTime());
}

Rows FakeService::BrowseLibrary(const QString &view, const QVariantMap &query, QString &summary) {
    if (m_cli.failFolderBrowse && view == u"folders") {
        sendError({u"Failed"_s, u"Fixture folder read failed"_s});
        return {};
    }
    const auto rows = libraryView(view, query, true);
    summary = itemSummary(view, rows);
    return rows;
}
